// Release update check service: pure parse/compare/choose semantics plus the
// real query path against an injected 127.0.0.1 response (no external
// network, no release download). The upstream contract under test is the
// pinned check_new_version_sf (GUI_App.cpp:6621-6760) with its semver
// helpers (deps_src/semver/semver.c) and the channel chooser
// (GUI_App.cpp:6676-6748).
#include <QtTest>

#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <optional>

#include "core/services/UpdateCheckService.h"

using OWzx::UpdateChannel;
using OWzx::UpdateReleaseInfo;
using OWzx::UpdateSemver;
using OWzx::chooseChannelRelease;
using OWzx::parseReleaseEntry;
using OWzx::parseUpdateSemver;
using OWzx::updateSemverLessThan;

namespace {

QJsonObject makeRelease(const QString &tag, bool prerelease, const QString &url = QString(),
                        const QString &body = QString())
{
  QJsonObject entry;
  entry.insert(QStringLiteral("tag_name"), tag);
  entry.insert(QStringLiteral("prerelease"), prerelease);
  entry.insert(QStringLiteral("html_url"), url);
  entry.insert(QStringLiteral("body"), body);
  return entry;
}

QByteArray feedJson(const QList<QJsonObject> &entries)
{
  QJsonArray array;
  for (const QJsonObject &entry : entries)
    array.append(entry);
  return QJsonDocument(array).toJson();
}

struct Finish
{
  bool done = false;
  bool ok = false;
  bool byUser = false;
  bool available = false;
  bool chosenPrerelease = false;
  QString version;
  QString url;
  QString error;
};

// 127.0.0.1 loopback feed: injects the canned release JSON so the real
// request path (QNetworkAccessManager -> finished -> parse -> channel
// choose) runs without external network access.
class FeedStub : public QObject
{
public:
  QByteArray body = QByteArrayLiteral("[]");
  int status = 200;
  int delayMs = 0;
  int hits = 0;

  bool start()
  {
    if (!server_.listen(QHostAddress::LocalHost))
      return false;
    QObject::connect(&server_, &QTcpServer::newConnection, this, [this]() {
      QTcpSocket *socket = server_.nextPendingConnection();
      QObject::connect(socket, &QTcpSocket::readyRead, this, [this, socket]() {
        buffer_ += socket->readAll();
        if (!buffer_.contains("\r\n\r\n"))
          return;
        ++hits;
        const QByteArray head = "HTTP/1.1 " + QByteArray::number(status)
            + " ST\r\nContent-Type: application/json\r\nContent-Length: "
            + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n";
        const QByteArray payload = head + body;
        if (delayMs > 0) {
          // Hold the response so the test can interleave a second request or
          // a channel switch before the late callback lands.
          QTimer::singleShot(delayMs, socket, [socket, payload]() {
            socket->write(payload);
            socket->disconnectFromHost();
          });
        } else {
          socket->write(payload);
          socket->disconnectFromHost();
        }
        buffer_.clear();
      });
      QObject::connect(socket, &QTcpSocket::disconnected, socket, &QTcpSocket::deleteLater);
    });
    return true;
  }

  QString url() const
  {
    return QStringLiteral("http://127.0.0.1:%1/releases").arg(server_.serverPort());
  }

private:
  QTcpServer server_;
  QByteArray buffer_;
};

}  // namespace

class UpdateCheckServiceTests : public QObject
{
  Q_OBJECT

private slots:
  //  Pure semantics: tag matching, ordering, feed choice

  void semverParseMirrorsUpstreamMatcher()
  {
    const UpdateSemver plain = parseUpdateSemver(QStringLiteral("5.16.2"));
    QVERIFY(plain.valid);
    QCOMPARE(plain.major, 5);
    QCOMPARE(plain.minor, 16);
    QCOMPARE(plain.patch, 2);
    QVERIFY(plain.prerelease.isEmpty());

    const UpdateSemver vTag = parseUpdateSemver(QStringLiteral("v5.16.2"));
    QVERIFY(vTag.valid);
    QCOMPARE(vTag.major, 5);
    // Upstream strips exactly one LOWERCASE 'v'; "V5..." misses the full
    // match and stays invalid.
    QVERIFY(!parseUpdateSemver(QStringLiteral("V5.16.2")).valid);

    const UpdateSemver twoGroups = parseUpdateSemver(QStringLiteral("5.10"));
    QVERIFY(twoGroups.valid);
    QCOMPARE(twoGroups.minor, 10);
    QCOMPARE(twoGroups.patch, 0);

    const UpdateSemver pre = parseUpdateSemver(QStringLiteral("5.17.0-beta1"));
    QVERIFY(pre.valid);
    QCOMPARE(pre.prerelease, QStringLiteral("beta1"));

    // Upstream get_version full-matches "[0-9]+\.[0-9]+(\.[0-9]+)*
    // (-[A-Za-z0-9]+)?(\+[A-Za-z0-9]+)?": dotted prerelease tokens and
    // trailing text never parse.
    QVERIFY(!parseUpdateSemver(QStringLiteral("5.17.0-beta.1")).valid);
    QVERIFY(!parseUpdateSemver(QStringLiteral("5.16.2-dev build")).valid);
    const UpdateSemver meta = parseUpdateSemver(QStringLiteral("5.16.2+build1"));
    QVERIFY(meta.valid);
    QVERIFY(meta.prerelease.isEmpty());

    // semver_parse_version accepts 2-4 groups; the BBS 4-group conversion
    // folds into the patch (patch*100+value).
    QCOMPARE(parseUpdateSemver(QStringLiteral("5.16.2.1")).patch, 201);
    QVERIFY(!parseUpdateSemver(QStringLiteral("5.16.2147483647.1")).valid);
    QVERIFY(!parseUpdateSemver(QStringLiteral("5.16.2.1.1")).valid);
    QVERIFY(!parseUpdateSemver(QStringLiteral("5")).valid);
    QVERIFY(!parseUpdateSemver(QStringLiteral("abc")).valid);
    QVERIFY(!parseUpdateSemver(QStringLiteral("5.x")).valid);
  }

  void semverOrderingMirrorsUpstreamSemverC()
  {
    // Numeric components compare numerically, not lexically.
    QVERIFY(updateSemverLessThan(parseUpdateSemver(QStringLiteral("5.9")),
                                 parseUpdateSemver(QStringLiteral("5.10"))));
    QVERIFY(!updateSemverLessThan(parseUpdateSemver(QStringLiteral("5.10")),
                                  parseUpdateSemver(QStringLiteral("5.9"))));
    // A prerelease ranks below the final release.
    QVERIFY(updateSemverLessThan(parseUpdateSemver(QStringLiteral("5.16.2-beta1")),
                                 parseUpdateSemver(QStringLiteral("5.16.2"))));
    // Two prereleases compare by token (byte-wise; numeric identifiers rank
    // below alphanumeric ones).
    QVERIFY(updateSemverLessThan(parseUpdateSemver(QStringLiteral("5.16.2-beta1")),
                                 parseUpdateSemver(QStringLiteral("5.16.2-rc1"))));
    QVERIFY(updateSemverLessThan(parseUpdateSemver(QStringLiteral("5.16.2-1")),
                                 parseUpdateSemver(QStringLiteral("5.16.2-alpha"))));
    // Orca dev special case: "dev" outranks every other prerelease and stays
    // below the release (semver.c:224-231).
    QVERIFY(updateSemverLessThan(parseUpdateSemver(QStringLiteral("5.17.0-beta1")),
                                 parseUpdateSemver(QStringLiteral("5.17.0-dev"))));
    QVERIFY(!updateSemverLessThan(parseUpdateSemver(QStringLiteral("5.17.0-dev")),
                                  parseUpdateSemver(QStringLiteral("5.17.0-alpha"))));
    QVERIFY(updateSemverLessThan(parseUpdateSemver(QStringLiteral("5.17.0-dev")),
                                 parseUpdateSemver(QStringLiteral("5.17.0"))));
    // Build metadata never affects ordering.
    QVERIFY(!updateSemverLessThan(parseUpdateSemver(QStringLiteral("5.16.2+build2")),
                                  parseUpdateSemver(QStringLiteral("5.16.2+build1"))));
    QVERIFY(!updateSemverLessThan(parseUpdateSemver(QStringLiteral("5.16.2")),
                                  parseUpdateSemver(QStringLiteral("5.16.2"))));
  }

  void releaseEntryParsesFeedFields()
  {
    const UpdateReleaseInfo stable =
        parseReleaseEntry(makeRelease(QStringLiteral("v5.16.2"), false,
                                      QStringLiteral("https://example.org/r5"),
                                      QStringLiteral("notes")));
    QVERIFY(stable.valid);
    QCOMPARE(stable.tag, QStringLiteral("5.16.2"));
    QCOMPARE(stable.url, QStringLiteral("https://example.org/r5"));
    QCOMPARE(stable.notes, QStringLiteral("notes"));
    QVERIFY(!stable.prerelease);

    // The feed's own flag decides the bucket; an unparseable tag marks the
    // entry invalid but keeps the flag visible to the chooser's skip path.
    const UpdateReleaseInfo bad =
        parseReleaseEntry(makeRelease(QStringLiteral("nightly-build"), true));
    QVERIFY(!bad.valid);
    QVERIFY(bad.prerelease);
  }

  void channelChoiceMirrorsUpstreamChooser()
  {
    const UpdateReleaseInfo stable =
        parseReleaseEntry(makeRelease(QStringLiteral("v5.16.2"), false));
    const UpdateReleaseInfo pre =
        parseReleaseEntry(makeRelease(QStringLiteral("v5.17.0-beta1"), true));
    const UpdateReleaseInfo olderPre =
        parseReleaseEntry(makeRelease(QStringLiteral("v5.15.0-beta1"), true));

    // Stable ignores prereleases; beta/dev take the newest prerelease.
    QList<UpdateReleaseInfo> feed{pre, stable, olderPre};
    const std::optional<UpdateReleaseInfo> stablePick =
        chooseChannelRelease(feed, UpdateChannel::Stable);
    QVERIFY(stablePick.has_value());
    QCOMPARE(stablePick->tag, QStringLiteral("5.16.2"));
    const std::optional<UpdateReleaseInfo> betaPick =
        chooseChannelRelease(feed, UpdateChannel::Beta);
    QVERIFY(betaPick.has_value());
    QCOMPARE(betaPick->tag, QStringLiteral("5.17.0-beta1"));
    QVERIFY(betaPick->prerelease);
    const std::optional<UpdateReleaseInfo> devPick =
        chooseChannelRelease(feed, UpdateChannel::Dev);
    QVERIFY(devPick.has_value());
    QCOMPARE(devPick->tag, QStringLiteral("5.17.0-beta1"));

    // A feed with ONLY full releases must not leave beta/dev empty: upstream
    // prefer_release = check_stable_only || !best_pre_valid folds the choice
    // onto the newest full release (GUI_App.cpp:6736-6737).
    QList<UpdateReleaseInfo> stableOnlyFeed{stable};
    QVERIFY(chooseChannelRelease(stableOnlyFeed, UpdateChannel::Stable).has_value());
    const std::optional<UpdateReleaseInfo> betaFallback =
        chooseChannelRelease(stableOnlyFeed, UpdateChannel::Beta);
    QVERIFY(betaFallback.has_value());
    QCOMPARE(betaFallback->tag, QStringLiteral("5.16.2"));
    QVERIFY(!betaFallback->prerelease);
    const std::optional<UpdateReleaseInfo> devFallback =
        chooseChannelRelease(stableOnlyFeed, UpdateChannel::Dev);
    QVERIFY(devFallback.has_value());
    QCOMPARE(devFallback->tag, QStringLiteral("5.16.2"));

    // A newer full release folds the prerelease choice back onto the release
    // (upstream best_pre < best_release replacement, GUI_App.cpp:6728-6734).
    const UpdateReleaseInfo newerStable =
        parseReleaseEntry(makeRelease(QStringLiteral("v5.18.0"), false));
    QList<UpdateReleaseInfo> behindPreFeed{pre, newerStable};
    const std::optional<UpdateReleaseInfo> folded =
        chooseChannelRelease(behindPreFeed, UpdateChannel::Beta);
    QVERIFY(folded.has_value());
    QCOMPARE(folded->tag, QStringLiteral("5.18.0"));
    QVERIFY(!folded->prerelease);

    // A prerelease at or below the latest stable likewise yields the stable.
    QList<UpdateReleaseInfo> equalPreFeed{olderPre, stable};
    const std::optional<UpdateReleaseInfo> foldedDown =
        chooseChannelRelease(equalPreFeed, UpdateChannel::Beta);
    QVERIFY(foldedDown.has_value());
    QCOMPARE(foldedDown->tag, QStringLiteral("5.16.2"));

    // Stable sees nothing when the feed only holds prereleases; beta/dev do.
    QList<UpdateReleaseInfo> preOnlyFeed{pre};
    QVERIFY(!chooseChannelRelease(preOnlyFeed, UpdateChannel::Stable).has_value());
    QVERIFY(chooseChannelRelease(preOnlyFeed, UpdateChannel::Dev).has_value());

    // Invalid tags are skipped entirely; an all-invalid feed has no
    // comparable release for any channel.
    QList<UpdateReleaseInfo> invalidFeed{parseReleaseEntry(makeRelease(QStringLiteral("nightly-build"), false))};
    QVERIFY(!chooseChannelRelease(invalidFeed, UpdateChannel::Stable).has_value());
    QVERIFY(!chooseChannelRelease(invalidFeed, UpdateChannel::Beta).has_value());
    QVERIFY(!chooseChannelRelease(QList<UpdateReleaseInfo>{}, UpdateChannel::Beta).has_value());
  }

  //  Loopback integration: the real query with injected responses

  void loopbackReportsFoundUpdate()
  {
    FeedStub stub;
    QVERIFY(stub.start());
    stub.body = feedJson({makeRelease(QStringLiteral("v5.16.2"), false,
                                      QStringLiteral("https://example.org/rel"))});
    OWzx::UpdateCheckService service;
    service.setRequestUrl(stub.url());
    service.setLocalVersion(QStringLiteral("2.4.0-dev"));
    Finish finish;
    connect(&service, &OWzx::UpdateCheckService::checkFinished,
            [&](bool ok, bool byUser, bool available, bool chosenPrerelease,
                const QString &version, const QString &url, const QString &error) {
              finish = Finish{true, ok, byUser, available, chosenPrerelease, version, url, error};
            });
    QVERIFY(!service.checkRunning());
    service.checkForUpdates(true);
    QVERIFY(service.checkRunning());
    QTRY_VERIFY(finish.done);
    QVERIFY(!service.checkRunning());
    QVERIFY(finish.ok);
    QVERIFY(finish.byUser);
    QVERIFY(finish.available);
    QVERIFY(!finish.chosenPrerelease);
    QCOMPARE(finish.version, QStringLiteral("5.16.2"));
    QCOMPARE(finish.url, QStringLiteral("https://example.org/rel"));
    QVERIFY(finish.error.isEmpty());
    QCOMPARE(stub.hits, 1);
  }

  void loopbackStableOnlyFeedKeepsBetaDevAnswered()
  {
    // Realistic GitHub releases array with only full releases (the shape the
    // project's release workflows publish today): beta/dev must stay
    // answered by falling back to the newest full release instead of
    // reporting "no comparable version".
    FeedStub stub;
    QVERIFY(stub.start());
    stub.body = QByteArrayLiteral(
        "[{"
        "\"url\":\"https://api.example.org/repos/wzx011011/3DPrinter_Qt6/releases/1\","
        "\"html_url\":\"https://example.org/releases/v5.15.9\","
        "\"tag_name\":\"v5.15.9\","
        "\"prerelease\":false,"
        "\"body\":\"v5.15.9 notes\"},"
        "{"
        "\"url\":\"https://api.example.org/repos/wzx011011/3DPrinter_Qt6/releases/2\","
        "\"html_url\":\"https://example.org/releases/v5.16.2\","
        "\"tag_name\":\"v5.16.2\","
        "\"prerelease\":false,"
        "\"body\":\"v5.16.2 notes\"}]");
    OWzx::UpdateCheckService service;
    service.setRequestUrl(stub.url());
    service.setLocalVersion(QStringLiteral("2.4.0-dev"));
    service.setChannelProvider([]() { return UpdateChannel::Beta; });
    Finish finish;
    connect(&service, &OWzx::UpdateCheckService::checkFinished,
            [&](bool ok, bool byUser, bool available, bool chosenPrerelease,
                const QString &version, const QString &url, const QString &error) {
              finish = Finish{true, ok, byUser, available, chosenPrerelease, version, url, error};
            });
    service.checkForUpdates(false);
    QTRY_VERIFY(finish.done);
    QVERIFY(finish.ok);
    QVERIFY(finish.available);
    // The startup probe fell back to the newest full release of the feed and
    // reports it as a full release (chosenPrerelease=false), not as "no
    // comparable version".
    QVERIFY(!finish.chosenPrerelease);
    QCOMPARE(finish.version, QStringLiteral("5.16.2"));
    QCOMPARE(finish.url, QStringLiteral("https://example.org/releases/v5.16.2"));
    QVERIFY(finish.error.isEmpty());
    QCOMPARE(stub.hits, 1);
  }

  void loopbackSameVersionIsUpToDate()
  {
    // A release build injected with its own tag (mac-release.yml derives
    // OWZX_VERSION from the tag, and the update comparison reads the
    // generated SoftFever_VERSION) must not be re-prompted for the feed's
    // identical latest release - the same-version repeat-reminder defect.
    FeedStub stub;
    QVERIFY(stub.start());
    stub.body = feedJson({makeRelease(QStringLiteral("v5.16.2"), false,
                                      QStringLiteral("https://example.org/releases/v5.16.2"))});
    OWzx::UpdateCheckService service;
    service.setRequestUrl(stub.url());
    service.setLocalVersion(QStringLiteral("5.16.2"));
    service.setChannelProvider([]() { return UpdateChannel::Stable; });
    Finish finish;
    connect(&service, &OWzx::UpdateCheckService::checkFinished,
            [&](bool ok, bool byUser, bool available, bool chosenPrerelease,
                const QString &version, const QString &url, const QString &error) {
              finish = Finish{true, ok, byUser, available, chosenPrerelease, version, url, error};
            });
    service.checkForUpdates(true);
    QTRY_VERIFY(finish.done);
    QVERIFY(finish.ok);
    QVERIFY(!finish.available);
    QVERIFY(!finish.chosenPrerelease);
    QCOMPARE(finish.version, QStringLiteral("5.16.2"));
    QVERIFY(finish.error.isEmpty());
  }

  void loopbackReportsUpToDate()
  {
    FeedStub stub;
    QVERIFY(stub.start());
    stub.body = feedJson({makeRelease(QStringLiteral("v2.3.9"), false)});
    OWzx::UpdateCheckService service;
    service.setRequestUrl(stub.url());
    service.setLocalVersion(QStringLiteral("2.4.0-dev"));
    Finish finish;
    connect(&service, &OWzx::UpdateCheckService::checkFinished,
            [&](bool ok, bool byUser, bool available, bool chosenPrerelease,
                const QString &version, const QString &url, const QString &error) {
              finish = Finish{true, ok, byUser, available, chosenPrerelease, version, url, error};
            });
    service.checkForUpdates(true);
    QTRY_VERIFY(finish.done);
    QVERIFY(finish.ok);
    QVERIFY(!finish.available);
    // The not-newer comparable release is still reported so the by-user
    // surface can answer "already up to date".
    QCOMPARE(finish.version, QStringLiteral("2.3.9"));
    QVERIFY(finish.error.isEmpty());
  }

  void loopbackReportsNoComparableRelease()
  {
    FeedStub stub;
    QVERIFY(stub.start());
    stub.body = feedJson({});
    OWzx::UpdateCheckService service;
    service.setRequestUrl(stub.url());
    service.setLocalVersion(QStringLiteral("2.4.0-dev"));
    Finish finish;
    connect(&service, &OWzx::UpdateCheckService::checkFinished,
            [&](bool ok, bool byUser, bool available, bool chosenPrerelease,
                const QString &version, const QString &url, const QString &error) {
              finish = Finish{true, ok, byUser, available, chosenPrerelease, version, url, error};
            });
    service.checkForUpdates(true);
    QTRY_VERIFY(finish.done);
    QVERIFY(finish.ok);
    QVERIFY(!finish.available);
    QVERIFY(finish.version.isEmpty());
    QVERIFY(finish.error.isEmpty());
  }

  void loopbackReportsTransportFailure()
  {
    FeedStub stub;
    QVERIFY(stub.start());
    stub.status = 500;
    OWzx::UpdateCheckService service;
    service.setRequestUrl(stub.url());
    service.setLocalVersion(QStringLiteral("2.4.0-dev"));
    Finish finish;
    connect(&service, &OWzx::UpdateCheckService::checkFinished,
            [&](bool ok, bool byUser, bool available, bool chosenPrerelease,
                const QString &version, const QString &url, const QString &error) {
              finish = Finish{true, ok, byUser, available, chosenPrerelease, version, url, error};
            });
    service.checkForUpdates(true);
    QTRY_VERIFY(finish.done);
    QVERIFY(!finish.ok);
    QVERIFY(!finish.error.isEmpty());
    QVERIFY(!service.checkRunning());
    // A failed query releases the slot: the next check fires a new request.
    stub.status = 200;
    Finish second;
    connect(&service, &OWzx::UpdateCheckService::checkFinished,
            [&](bool ok, bool byUser, bool available, bool chosenPrerelease,
                const QString &version, const QString &url, const QString &error) {
              second = Finish{true, ok, byUser, available, chosenPrerelease, version, url, error};
            });
    service.checkForUpdates(false);
    QTRY_VERIFY(second.done);
    QCOMPARE(stub.hits, 2);
    QVERIFY(!second.byUser);
  }

  void loopbackReportsUnparseableFeed()
  {
    FeedStub stub;
    QVERIFY(stub.start());
    stub.body = QByteArrayLiteral("<html>not json</html>");
    OWzx::UpdateCheckService service;
    service.setRequestUrl(stub.url());
    service.setLocalVersion(QStringLiteral("2.4.0-dev"));
    Finish finish;
    connect(&service, &OWzx::UpdateCheckService::checkFinished,
            [&](bool ok, bool byUser, bool available, bool chosenPrerelease,
                const QString &version, const QString &url, const QString &error) {
              finish = Finish{true, ok, byUser, available, chosenPrerelease, version, url, error};
            });
    service.checkForUpdates(true);
    QTRY_VERIFY(finish.done);
    QVERIFY(!finish.ok);
    QCOMPARE(finish.error, QLatin1String(OWzx::kUnparseableFeedError));
  }

  void defaultVersionComesFromGeneratedBuildVersion()
  {
    // The default comparison target must be the generated build version
    // (SoftFever_VERSION), not a locally hardcoded copy: it always parses as
    // a semver the checker can compare against.
    OWzx::UpdateCheckService service;
    QVERIFY(!service.localVersion().isEmpty());
    const OWzx::UpdateSemver local = parseUpdateSemver(service.localVersion());
    QVERIFY(local.valid);
  }

  void dedupUpgradesPendingByUser()
  {
    FeedStub stub;
    QVERIFY(stub.start());
    stub.delayMs = 200;
    stub.body = feedJson({makeRelease(QStringLiteral("v5.16.2"), false),
                          makeRelease(QStringLiteral("v5.17.0-beta1"), true)});
    OWzx::UpdateCheckService service;
    service.setRequestUrl(stub.url());
    service.setLocalVersion(QStringLiteral("2.4.0-dev"));
    service.setChannelProvider([]() { return UpdateChannel::Stable; });
    Finish finish;
    connect(&service, &OWzx::UpdateCheckService::checkFinished,
            [&](bool ok, bool byUser, bool available, bool chosenPrerelease,
                const QString &version, const QString &url, const QString &error) {
              finish = Finish{true, ok, byUser, available, chosenPrerelease, version, url, error};
            });
    // Startup probe first; the manual click arrives while it is in flight
    // and must reuse the same query instead of firing a second one, yet the
    // finished result reports the manual visibility.
    service.checkForUpdates(false);
    service.checkForUpdates(true);
    QTRY_VERIFY(finish.done);
    QCOMPARE(stub.hits, 1);
    QVERIFY(finish.byUser);
    QVERIFY(finish.available);
    QCOMPARE(finish.version, QStringLiteral("5.16.2"));
  }

  void lateCallbackKeepsRequestChannel()
  {
    FeedStub stub;
    QVERIFY(stub.start());
    stub.delayMs = 200;
    stub.body = feedJson({makeRelease(QStringLiteral("v5.16.2"), false),
                          makeRelease(QStringLiteral("v5.17.0-beta1"), true)});
    OWzx::UpdateCheckService service;
    service.setRequestUrl(stub.url());
    service.setLocalVersion(QStringLiteral("2.4.0-dev"));
    UpdateChannel channel = UpdateChannel::Beta;
    service.setChannelProvider([&channel]() { return channel; });
    QList<Finish> finishes;
    connect(&service, &OWzx::UpdateCheckService::checkFinished,
            [&](bool ok, bool byUser, bool available, bool chosenPrerelease,
                const QString &version, const QString &url, const QString &error) {
              finishes.append(Finish{true, ok, byUser, available, chosenPrerelease, version, url, error});
            });
    bool manualCheckStarted = false;
    connect(&service, &OWzx::UpdateCheckService::checkRunningChanged, [&] {
      if (service.checkRunning() || manualCheckStarted)
        return;
      manualCheckStarted = true;
      service.checkForUpdates(true);
    });
    service.checkForUpdates(false);
    // The user switches channels, then starts a manual check as soon as the
    // busy state clears. Both replies retain their own channel and visibility.
    channel = UpdateChannel::Stable;
    QTRY_COMPARE(finishes.size(), 2);
    QCOMPARE(stub.hits, 2);
    QVERIFY(finishes[0].ok && finishes[0].available && finishes[0].chosenPrerelease);
    QVERIFY(!finishes[0].byUser);
    QCOMPARE(finishes[0].version, QStringLiteral("5.17.0-beta1"));
    QVERIFY(finishes[1].ok && finishes[1].available && !finishes[1].chosenPrerelease);
    QVERIFY(finishes[1].byUser);
    QCOMPARE(finishes[1].version, QStringLiteral("5.16.2"));
  }
};

QTEST_MAIN(UpdateCheckServiceTests)
#include "UpdateCheckServiceTests.moc"
