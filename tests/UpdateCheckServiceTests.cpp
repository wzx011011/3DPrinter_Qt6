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

using OWzx::UpdateAssetInfo;
using OWzx::UpdateChannel;
using OWzx::UpdateReleaseInfo;
using OWzx::UpdateSemver;
using OWzx::UpdateTargetArch;
using OWzx::UpdateTargetOs;
using OWzx::UpdateTargetPlatform;
using OWzx::assetMatchesTarget;
using OWzx::chooseChannelRelease;
using OWzx::currentUpdateTarget;
using OWzx::parseReleaseEntry;
using OWzx::parseUpdateSemver;
using OWzx::releaseHasApplicableAsset;
using OWzx::updateSemverLessThan;

namespace {

constexpr UpdateTargetPlatform kMacArm64{UpdateTargetOs::MacOS, UpdateTargetArch::Arm64};
constexpr UpdateTargetPlatform kMacX64{UpdateTargetOs::MacOS, UpdateTargetArch::X64};
constexpr UpdateTargetPlatform kWinX64{UpdateTargetOs::Windows, UpdateTargetArch::X64};
constexpr UpdateTargetPlatform kWinArm64{UpdateTargetOs::Windows, UpdateTargetArch::Arm64};
constexpr UpdateTargetPlatform kLinuxX64{UpdateTargetOs::Linux, UpdateTargetArch::X64};
constexpr UpdateTargetPlatform kLinuxArm64{UpdateTargetOs::Linux, UpdateTargetArch::Arm64};

QJsonObject makeAsset(const QString &name, const QString &state = QStringLiteral("uploaded"),
                      qint64 size = 64 * 1024 * 1024, const QString &downloadUrl = QString())
{
  QJsonObject asset;
  asset.insert(QStringLiteral("name"), name);
  if (!state.isNull())
    asset.insert(QStringLiteral("state"), state);
  if (size >= 0)
    asset.insert(QStringLiteral("size"), size);
  asset.insert(QStringLiteral("browser_download_url"),
               downloadUrl.isEmpty()
                   ? QStringLiteral("https://example.org/download/%1").arg(name)
                   : downloadUrl);
  return asset;
}

QJsonArray defaultCrossPlatformAssets(const QString &tag)
{
  QJsonArray assets;
  assets.append(makeAsset(QStringLiteral("OWzxSlicer-%1-windows.zip").arg(tag)));
  assets.append(makeAsset(QStringLiteral("EmberSlice-%1-macos-arm64.dmg").arg(tag)));
  assets.append(makeAsset(QStringLiteral("EmberSlice-%1-macos-x86_64.dmg").arg(tag)));
  assets.append(makeAsset(QStringLiteral("EmberSlice-%1-linux-x86_64.AppImage").arg(tag)));
  return assets;
}

QJsonObject makeReleaseWithAssets(const QString &tag, bool prerelease, const QJsonArray &assets,
                                  const QString &url = QString(), const QString &body = QString(),
                                  bool draft = false)
{
  QJsonObject entry;
  entry.insert(QStringLiteral("tag_name"), tag);
  entry.insert(QStringLiteral("draft"), draft);
  entry.insert(QStringLiteral("prerelease"), prerelease);
  entry.insert(QStringLiteral("html_url"), url);
  entry.insert(QStringLiteral("body"), body);
  entry.insert(QStringLiteral("assets"), assets);
  return entry;
}

QJsonObject makeRelease(const QString &tag, bool prerelease, const QString &url = QString(),
                        const QString &body = QString(), bool draft = false)
{
  return makeReleaseWithAssets(tag, prerelease, defaultCrossPlatformAssets(tag), url, body, draft);
}

QByteArray realWindowsOnlyReleasesFixture()
{
  // Mirrors the actual public GitHub Releases API payload returned by
  // api.github.com/repos/wzx011011/3DPrinter_Qt6/releases (Windows-only zip
  // assets, zero macOS packages).
  return QByteArrayLiteral(
      "["
      "{"
      "\"url\":\"https://api.github.com/repos/wzx011011/3DPrinter_Qt6/releases/385477196\","
      "\"html_url\":\"https://github.com/wzx011011/3DPrinter_Qt6/releases/tag/v5.16.2\","
      "\"tag_name\":\"v5.16.2\","
      "\"target_commitish\":\"main\","
      "\"name\":\"Release v5.16.2\","
      "\"draft\":false,"
      "\"prerelease\":false,"
      "\"published_at\":\"2026-08-16T16:58:47Z\","
      "\"body\":\"\","
      "\"assets\":[{"
      "\"name\":\"OWzxSlicer-v5.16.2-windows.zip\","
      "\"state\":\"uploaded\","
      "\"size\":88869555,"
      "\"content_type\":\"application/zip\","
      "\"browser_download_url\":\"https://github.com/wzx011011/3DPrinter_Qt6/releases/download/v5.16.2/OWzxSlicer-v5.16.2-windows.zip\""
      "}]},"
      "{"
      "\"url\":\"https://api.github.com/repos/wzx011011/3DPrinter_Qt6/releases/384900001\","
      "\"html_url\":\"https://github.com/wzx011011/3DPrinter_Qt6/releases/tag/v5.16.1\","
      "\"tag_name\":\"v5.16.1\","
      "\"target_commitish\":\"main\","
      "\"name\":\"Release v5.16.1\","
      "\"draft\":false,"
      "\"prerelease\":false,"
      "\"published_at\":\"2026-08-15T05:55:01Z\","
      "\"body\":\"\","
      "\"assets\":[{"
      "\"name\":\"OWzxSlicer-v5.16.1-windows.zip\","
      "\"state\":\"uploaded\","
      "\"size\":88669865,"
      "\"content_type\":\"application/zip\","
      "\"browser_download_url\":\"https://github.com/wzx011011/3DPrinter_Qt6/releases/download/v5.16.1/OWzxSlicer-v5.16.1-windows.zip\""
      "}]},"
      "{"
      "\"url\":\"https://api.github.com/repos/wzx011011/3DPrinter_Qt6/releases/384800001\","
      "\"html_url\":\"https://github.com/wzx011011/3DPrinter_Qt6/releases/tag/v5.15.9\","
      "\"tag_name\":\"v5.15.9\","
      "\"target_commitish\":\"main\","
      "\"name\":\"Release v5.15.9\","
      "\"draft\":false,"
      "\"prerelease\":false,"
      "\"published_at\":\"2026-08-15T02:33:31Z\","
      "\"body\":\"\","
      "\"assets\":[{"
      "\"name\":\"OWzxSlicer-v5.15.9-windows.zip\","
      "\"state\":\"uploaded\","
      "\"size\":88619270,"
      "\"content_type\":\"application/zip\","
      "\"browser_download_url\":\"https://github.com/wzx011011/3DPrinter_Qt6/releases/download/v5.15.9/OWzxSlicer-v5.15.9-windows.zip\""
      "}]"
      "}"
      "]");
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
      QObject::connect(socket, &QTcpSocket::readyRead, socket, [this, socket, buffer = QByteArray{}]() mutable {
        buffer += socket->readAll();
        if (!buffer.contains("\r\n\r\n"))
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
        buffer.clear();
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
    const QJsonDocument realDoc = QJsonDocument::fromJson(realWindowsOnlyReleasesFixture());
    QVERIFY(realDoc.isArray());
    QCOMPARE(realDoc.array().size(), 3);
    const UpdateReleaseInfo realTop = parseReleaseEntry(realDoc.array().first().toObject());
    QVERIFY(realTop.valid);
    QVERIFY(!realTop.draft);
    QVERIFY(!realTop.prerelease);
    QCOMPARE(realTop.tag, QStringLiteral("5.16.2"));
    QCOMPARE(realTop.url,
             QStringLiteral("https://github.com/wzx011011/3DPrinter_Qt6/releases/tag/v5.16.2"));
    QCOMPARE(realTop.assets.size(), 1);
    QCOMPARE(realTop.assets[0].name, QStringLiteral("OWzxSlicer-v5.16.2-windows.zip"));
    QCOMPARE(realTop.assets[0].state, QStringLiteral("uploaded"));
    QCOMPARE(realTop.assets[0].size, qint64(88869555));

    const UpdateReleaseInfo stable =
        parseReleaseEntry(makeRelease(QStringLiteral("v5.16.2"), false,
                                      QStringLiteral("https://example.org/r5"),
                                      QStringLiteral("notes")));
    QVERIFY(stable.valid);
    QVERIFY(!stable.draft);
    QCOMPARE(stable.tag, QStringLiteral("5.16.2"));
    QCOMPARE(stable.url, QStringLiteral("https://example.org/r5"));
    QCOMPARE(stable.notes, QStringLiteral("notes"));
    QVERIFY(!stable.prerelease);
    QCOMPARE(stable.assets.size(), 4);

    // Draft flag and non-object asset items are preserved/filtered cleanly.
    QJsonArray mixedAssets;
    mixedAssets.append(QJsonValue::Null);
    mixedAssets.append(42);
    mixedAssets.append(makeAsset(QStringLiteral("EmberSlice-v5.17.0-macos-arm64.dmg")));
    const UpdateReleaseInfo draftRel = parseReleaseEntry(makeReleaseWithAssets(
        QStringLiteral("v5.17.0"), false, mixedAssets, QStringLiteral("https://example.org/d"),
        QStringLiteral("draft"), true));
    QVERIFY(draftRel.valid);
    QVERIFY(draftRel.draft);
    QCOMPARE(draftRel.assets.size(), 1);

    // Missing assets field produces an empty asset list.
    QJsonObject noAssets;
    noAssets.insert(QStringLiteral("tag_name"), QStringLiteral("v5.16.2"));
    const UpdateReleaseInfo missingAssetsRel = parseReleaseEntry(noAssets);
    QVERIFY(missingAssetsRel.valid);
    QVERIFY(missingAssetsRel.assets.isEmpty());

    // The feed's own flag decides the bucket; an unparseable tag marks the
    // entry invalid but keeps the flag visible to the chooser's skip path.
    const UpdateReleaseInfo bad =
        parseReleaseEntry(makeRelease(QStringLiteral("nightly-build"), true));
    QVERIFY(!bad.valid);
    QVERIFY(bad.prerelease);
  }

  void assetMatchingCoversPlatformsArchitecturesAndNonPackages()
  {
    auto info = [](const QString &name, const QString &state = QStringLiteral("uploaded"),
                   qint64 size = 1024) {
      UpdateAssetInfo a;
      a.name = name;
      a.state = state;
      a.size = size;
      return a;
    };

    // Real repo Windows assets match Windows x64 and never match macOS/Linux.
    const UpdateAssetInfo winZip = info(QStringLiteral("OWzxSlicer-v5.16.2-windows.zip"));
    QVERIFY(assetMatchesTarget(winZip, kWinX64));
    QVERIFY(!assetMatchesTarget(winZip, kMacArm64));
    QVERIFY(!assetMatchesTarget(winZip, kMacX64));
    QVERIFY(!assetMatchesTarget(winZip, kLinuxX64));

    const UpdateAssetInfo winExe = info(QStringLiteral("OWzxSlicer-v5.17.0-windows-setup.exe"));
    QVERIFY(assetMatchesTarget(winExe, kWinX64));
    QVERIFY(!assetMatchesTarget(winExe, kMacArm64));
    QVERIFY(!assetMatchesTarget(winExe, kLinuxX64));

    const UpdateAssetInfo winArm = info(QStringLiteral("OWzxSlicer-v5.17.0-windows-arm64.zip"));
    QVERIFY(assetMatchesTarget(winArm, kWinArm64));
    QVERIFY(!assetMatchesTarget(winArm, kWinX64));

    const UpdateAssetInfo win64 = info(QStringLiteral("OWzxSlicer-v5.17.0-win64.zip"));
    QVERIFY(assetMatchesTarget(win64, kWinX64));
    QVERIFY(!assetMatchesTarget(win64, kWinArm64));

    const UpdateAssetInfo winX86 = info(QStringLiteral("OWzxSlicer-v5.17.0-windows-x86.zip"));
    QVERIFY(!assetMatchesTarget(winX86, kWinX64));

    // macOS packages distinguish arm64, x86_64, universal, and darwin zips
    // (ensuring "darwin" never triggers Windows "win" substring matching).
    const UpdateAssetInfo macArmDmg = info(QStringLiteral("EmberSlice-macos-arm64.dmg"));
    QVERIFY(assetMatchesTarget(macArmDmg, kMacArm64));
    QVERIFY(!assetMatchesTarget(macArmDmg, kMacX64));
    QVERIFY(!assetMatchesTarget(macArmDmg, kWinX64));

    const UpdateAssetInfo macX64Dmg = info(QStringLiteral("EmberSlice-v5.17.0-macos-x86_64.dmg"));
    QVERIFY(assetMatchesTarget(macX64Dmg, kMacX64));
    QVERIFY(!assetMatchesTarget(macX64Dmg, kMacArm64));

    const UpdateAssetInfo macUniDmg =
        info(QStringLiteral("EmberSlice-v5.17.0-macos-universal.dmg"));
    QVERIFY(assetMatchesTarget(macUniDmg, kMacArm64));
    QVERIFY(assetMatchesTarget(macUniDmg, kMacX64));
    QVERIFY(!assetMatchesTarget(macUniDmg, kWinX64));

    const UpdateAssetInfo macGenericDmg = info(QStringLiteral("EmberSlice-v5.17.0-macos.dmg"));
    QVERIFY(assetMatchesTarget(macGenericDmg, kMacArm64));
    QVERIFY(assetMatchesTarget(macGenericDmg, kMacX64));

    const UpdateAssetInfo darwinZip = info(QStringLiteral("EmberSlice-v5.17.0-darwin-arm64.zip"));
    QVERIFY(assetMatchesTarget(darwinZip, kMacArm64));
    QVERIFY(!assetMatchesTarget(darwinZip, kWinX64));
    QVERIFY(!assetMatchesTarget(darwinZip, kMacX64));

    // Linux packages stay scoped to Linux + architecture.
    const UpdateAssetInfo linuxAppImage =
        info(QStringLiteral("EmberSlice-v5.17.0-linux-x86_64.AppImage"));
    QVERIFY(assetMatchesTarget(linuxAppImage, kLinuxX64));
    QVERIFY(!assetMatchesTarget(linuxAppImage, kLinuxArm64));
    QVERIFY(!assetMatchesTarget(linuxAppImage, kMacArm64));
    QVERIFY(!assetMatchesTarget(linuxAppImage, kWinX64));

    // Incomplete uploads, zero-byte files, checksums, symbols, bare zips,
    // and unknown target platforms are never considered applicable packages.
    QVERIFY(!assetMatchesTarget(
        info(QStringLiteral("EmberSlice-v5.17.0-macos-arm64.dmg"), QStringLiteral("starter")),
        kMacArm64));
    QVERIFY(!assetMatchesTarget(
        info(QStringLiteral("EmberSlice-v5.17.0-macos-arm64.dmg"), QStringLiteral("uploaded"),
             qint64(0)),
        kMacArm64));
    QVERIFY(!assetMatchesTarget(
        info(QStringLiteral("EmberSlice-v5.17.0-macos-arm64.dmg.sha256")), kMacArm64));
    QVERIFY(!assetMatchesTarget(info(QStringLiteral("SHA256SUMS.txt")), kWinX64));
    QVERIFY(!assetMatchesTarget(
        info(QStringLiteral("EmberSlice-v5.17.0-macos-arm64-dSYM.zip")), kMacArm64));
    QVERIFY(!assetMatchesTarget(
        info(QStringLiteral("OWzxSlicer-v5.17.0-windows-symbols.zip")), kWinX64));
    QVERIFY(!assetMatchesTarget(info(QStringLiteral("EmberSlice-v5.17.0.zip")), kMacArm64));
    QVERIFY(!assetMatchesTarget(info(QStringLiteral("EmberSlice-v5.17.0.zip")), kWinX64));
    QVERIFY(!assetMatchesTarget(macArmDmg, UpdateTargetPlatform{}));
  }

  void macUpdateSkipsInternalAndIncompletePackages_data()
  {
    QTest::addColumn<QJsonObject>("asset");
    const QString name = QStringLiteral("EmberSlice-macos-arm64.dmg");
    QTest::newRow("internal-trial")
        << makeAsset(QStringLiteral("EmberSlice-macos-arm64-adhoc.dmg"));
    QTest::newRow("missing-state") << makeAsset(name, QString());
    QTest::newRow("missing-size") << makeAsset(name, QStringLiteral("uploaded"), -1);
  }

  void macUpdateSkipsInternalAndIncompletePackages()
  {
    QFETCH(QJsonObject, asset);
    const auto newer = parseReleaseEntry(makeReleaseWithAssets(
        QStringLiteral("v5.18.0"), false, QJsonArray{asset}));
    const auto usable = parseReleaseEntry(makeReleaseWithAssets(
        QStringLiteral("v5.17.0"), false,
        QJsonArray{makeAsset(QStringLiteral("EmberSlice-macos-arm64.dmg"))}));
    const auto selected = chooseChannelRelease({newer, usable}, UpdateChannel::Stable, kMacArm64);
    QVERIFY(selected.has_value());
    QCOMPARE(selected->tag, QStringLiteral("5.17.0"));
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
        chooseChannelRelease(feed, UpdateChannel::Stable, kMacArm64);
    QVERIFY(stablePick.has_value());
    QCOMPARE(stablePick->tag, QStringLiteral("5.16.2"));
    const std::optional<UpdateReleaseInfo> betaPick =
        chooseChannelRelease(feed, UpdateChannel::Beta, kMacArm64);
    QVERIFY(betaPick.has_value());
    QCOMPARE(betaPick->tag, QStringLiteral("5.17.0-beta1"));
    QVERIFY(betaPick->prerelease);
    const std::optional<UpdateReleaseInfo> devPick =
        chooseChannelRelease(feed, UpdateChannel::Dev, kMacArm64);
    QVERIFY(devPick.has_value());
    QCOMPARE(devPick->tag, QStringLiteral("5.17.0-beta1"));

    // A feed with ONLY full releases must not leave beta/dev empty: upstream
    // prefer_release = check_stable_only || !best_pre_valid folds the choice
    // onto the newest full release (GUI_App.cpp:6736-6737).
    QList<UpdateReleaseInfo> stableOnlyFeed{stable};
    QVERIFY(chooseChannelRelease(stableOnlyFeed, UpdateChannel::Stable, kMacArm64).has_value());
    const std::optional<UpdateReleaseInfo> betaFallback =
        chooseChannelRelease(stableOnlyFeed, UpdateChannel::Beta, kMacArm64);
    QVERIFY(betaFallback.has_value());
    QCOMPARE(betaFallback->tag, QStringLiteral("5.16.2"));
    QVERIFY(!betaFallback->prerelease);
    const std::optional<UpdateReleaseInfo> devFallback =
        chooseChannelRelease(stableOnlyFeed, UpdateChannel::Dev, kMacArm64);
    QVERIFY(devFallback.has_value());
    QCOMPARE(devFallback->tag, QStringLiteral("5.16.2"));

    // A newer full release folds the prerelease choice back onto the release
    // (upstream best_pre < best_release replacement, GUI_App.cpp:6728-6734).
    const UpdateReleaseInfo newerStable =
        parseReleaseEntry(makeRelease(QStringLiteral("v5.18.0"), false));
    QList<UpdateReleaseInfo> behindPreFeed{pre, newerStable};
    const std::optional<UpdateReleaseInfo> folded =
        chooseChannelRelease(behindPreFeed, UpdateChannel::Beta, kMacArm64);
    QVERIFY(folded.has_value());
    QCOMPARE(folded->tag, QStringLiteral("5.18.0"));
    QVERIFY(!folded->prerelease);

    // A prerelease at or below the latest stable likewise yields the stable.
    QList<UpdateReleaseInfo> equalPreFeed{olderPre, stable};
    const std::optional<UpdateReleaseInfo> foldedDown =
        chooseChannelRelease(equalPreFeed, UpdateChannel::Beta, kMacArm64);
    QVERIFY(foldedDown.has_value());
    QCOMPARE(foldedDown->tag, QStringLiteral("5.16.2"));

    // Stable sees nothing when the feed only holds prereleases; beta/dev do.
    QList<UpdateReleaseInfo> preOnlyFeed{pre};
    QVERIFY(!chooseChannelRelease(preOnlyFeed, UpdateChannel::Stable, kMacArm64).has_value());
    QVERIFY(chooseChannelRelease(preOnlyFeed, UpdateChannel::Dev, kMacArm64).has_value());

    // Draft releases are skipped by every channel even when their semver is
    // highest and their assets match the target platform.
    const UpdateReleaseInfo draftStable = parseReleaseEntry(
        makeRelease(QStringLiteral("v5.19.0"), false, QString(), QString(), true));
    const UpdateReleaseInfo draftPre = parseReleaseEntry(
        makeRelease(QStringLiteral("v5.19.0-beta1"), true, QString(), QString(), true));
    QList<UpdateReleaseInfo> draftFeed{draftStable, draftPre, stable};
    QCOMPARE(chooseChannelRelease(draftFeed, UpdateChannel::Stable, kMacArm64)->tag,
             QStringLiteral("5.16.2"));
    QCOMPARE(chooseChannelRelease(draftFeed, UpdateChannel::Beta, kMacArm64)->tag,
             QStringLiteral("5.16.2"));
    QCOMPARE(chooseChannelRelease(draftFeed, UpdateChannel::Dev, kMacArm64)->tag,
             QStringLiteral("5.16.2"));
    QList<UpdateReleaseInfo> draftOnlyFeed{draftStable, draftPre};
    QVERIFY(!chooseChannelRelease(draftOnlyFeed, UpdateChannel::Stable, kMacArm64).has_value());
    QVERIFY(!chooseChannelRelease(draftOnlyFeed, UpdateChannel::Beta, kMacArm64).has_value());
    QVERIFY(!chooseChannelRelease(draftOnlyFeed, UpdateChannel::Dev, kMacArm64).has_value());

    // Releases without an applicable package for the target platform are
    // skipped before channel folding: a Windows-only newer release never
    // hides an older macOS-capable release, and a Windows-only prerelease
    // lets beta/dev on macOS fall back to the applicable full release.
    QJsonArray winOnlyAssets;
    winOnlyAssets.append(makeAsset(QStringLiteral("OWzxSlicer-v5.18.0-windows.zip")));
    const UpdateReleaseInfo winOnlyNewer =
        parseReleaseEntry(makeReleaseWithAssets(QStringLiteral("v5.18.0"), false, winOnlyAssets));
    const UpdateReleaseInfo winOnlyPre = parseReleaseEntry(
        makeReleaseWithAssets(QStringLiteral("v5.19.0-beta1"), true, winOnlyAssets));
    const UpdateReleaseInfo noAssetRelease =
        parseReleaseEntry(makeReleaseWithAssets(QStringLiteral("v5.20.0"), false, QJsonArray()));
    QVERIFY(!releaseHasApplicableAsset(winOnlyNewer, kMacArm64));
    QVERIFY(releaseHasApplicableAsset(winOnlyNewer, kWinX64));
    QVERIFY(!releaseHasApplicableAsset(noAssetRelease, kWinX64));

    QList<UpdateReleaseInfo> mixedPlatformFeed{noAssetRelease, winOnlyPre, winOnlyNewer, stable};
    const std::optional<UpdateReleaseInfo> macStablePick =
        chooseChannelRelease(mixedPlatformFeed, UpdateChannel::Stable, kMacArm64);
    QVERIFY(macStablePick.has_value());
    QCOMPARE(macStablePick->tag, QStringLiteral("5.16.2"));
    const std::optional<UpdateReleaseInfo> macBetaPick =
        chooseChannelRelease(mixedPlatformFeed, UpdateChannel::Beta, kMacArm64);
    QVERIFY(macBetaPick.has_value());
    QCOMPARE(macBetaPick->tag, QStringLiteral("5.16.2"));
    QVERIFY(!macBetaPick->prerelease);

    const std::optional<UpdateReleaseInfo> winStablePick =
        chooseChannelRelease(mixedPlatformFeed, UpdateChannel::Stable, kWinX64);
    QVERIFY(winStablePick.has_value());
    QCOMPARE(winStablePick->tag, QStringLiteral("5.18.0"));
    const std::optional<UpdateReleaseInfo> winBetaPick =
        chooseChannelRelease(mixedPlatformFeed, UpdateChannel::Beta, kWinX64);
    QVERIFY(winBetaPick.has_value());
    QCOMPARE(winBetaPick->tag, QStringLiteral("5.19.0-beta1"));
    QVERIFY(winBetaPick->prerelease);

    // Invalid tags are skipped entirely; an all-invalid feed has no
    // comparable release for any channel.
    QList<UpdateReleaseInfo> invalidFeed{
        parseReleaseEntry(makeRelease(QStringLiteral("nightly-build"), false))};
    QVERIFY(!chooseChannelRelease(invalidFeed, UpdateChannel::Stable, kMacArm64).has_value());
    QVERIFY(!chooseChannelRelease(invalidFeed, UpdateChannel::Beta, kMacArm64).has_value());
    QVERIFY(!chooseChannelRelease(QList<UpdateReleaseInfo>{}, UpdateChannel::Beta, kMacArm64)
                 .has_value());
  }

  //  Loopback integration: the real query with injected responses

  void loopbackRealWindowsOnlyFeedDoesNotPromptMacOs()
  {
    // Regression for the RC-07 macOS ad-hoc trial finding: the live GitHub
    // feed currently holds only Windows zips (v5.16.2..v0.1.12). A macOS
    // arm64 build running 2.4.0-dev must not announce 5.16.2 on either
    // startup or manual checks across any channel, while a Windows x64 build
    // against the exact same feed keeps its real update detection intact.
    FeedStub stub;
    QVERIFY(stub.start());
    stub.body = realWindowsOnlyReleasesFixture();

    auto runCheck = [&](const UpdateTargetPlatform &target, UpdateChannel channel,
                        const QString &localVersion, bool byUser, Finish *out) {
      *out = Finish{};
      OWzx::UpdateCheckService service;
      service.setRequestUrl(stub.url());
      service.setTargetPlatform(target);
      service.setLocalVersion(localVersion);
      service.setChannelProvider([channel]() { return channel; });
      connect(&service, &OWzx::UpdateCheckService::checkFinished,
              [&](bool ok, bool finishedByUser, bool available, bool chosenPrerelease,
                  const QString &version, const QString &url, const QString &error) {
                *out = Finish{true, ok, finishedByUser, available, chosenPrerelease,
                              version, url, error};
              });
      service.checkForUpdates(byUser);
      QTRY_VERIFY_WITH_TIMEOUT(out->done, 5000);
    };

    // macOS arm64 startup probe (silent path) -> no applicable release.
    Finish macStartup;
    runCheck(kMacArm64, UpdateChannel::Stable, QStringLiteral("2.4.0-dev"), false, &macStartup);
    QVERIFY(macStartup.done);
    QVERIFY(macStartup.ok);
    QVERIFY(!macStartup.byUser);
    QVERIFY(!macStartup.available);
    QVERIFY(!macStartup.chosenPrerelease);
    QVERIFY(macStartup.version.isEmpty());
    QVERIFY(macStartup.url.isEmpty());
    QVERIFY(macStartup.error.isEmpty());

    // macOS arm64 manual checks on Stable, Beta, and Dev -> no applicable
    // package rather than falsely announcing Windows-only 5.16.2.
    const UpdateChannel channels[] = {
        UpdateChannel::Stable,
        UpdateChannel::Beta,
        UpdateChannel::Dev,
    };
    for (UpdateChannel ch : channels) {
      Finish macManual;
      runCheck(kMacArm64, ch, QStringLiteral("2.4.0-dev"), true, &macManual);
      QVERIFY(macManual.done);
      QVERIFY(macManual.ok);
      QVERIFY(macManual.byUser);
      QVERIFY(!macManual.available);
      QVERIFY(macManual.version.isEmpty());
      QVERIFY(macManual.error.isEmpty());
    }

    // Windows x64 against the exact same real feed still finds 5.16.2 when
    // running an older semver, and reports up-to-date when on 5.16.2.
    Finish winStartup;
    runCheck(kWinX64, UpdateChannel::Stable, QStringLiteral("2.4.0-dev"), false, &winStartup);
    QVERIFY(winStartup.done);
    QVERIFY(winStartup.ok);
    QVERIFY(!winStartup.byUser);
    QVERIFY(winStartup.available);
    QVERIFY(!winStartup.chosenPrerelease);
    QCOMPARE(winStartup.version, QStringLiteral("5.16.2"));
    QCOMPARE(winStartup.url,
             QStringLiteral("https://github.com/wzx011011/3DPrinter_Qt6/releases/tag/v5.16.2"));

    Finish winUpToDate;
    runCheck(kWinX64, UpdateChannel::Stable, QStringLiteral("5.16.2"), true, &winUpToDate);
    QVERIFY(winUpToDate.done);
    QVERIFY(winUpToDate.ok);
    QVERIFY(winUpToDate.byUser);
    QVERIFY(!winUpToDate.available);
    QCOMPARE(winUpToDate.version, QStringLiteral("5.16.2"));
  }

  void loopbackDraftAndInapplicableReleasesAreSkipped()
  {
    FeedStub stub;
    QVERIFY(stub.start());

    QJsonArray starterMac;
    starterMac.append(
        makeAsset(QStringLiteral("EmberSlice-v5.17.5-macos-arm64.dmg"), QStringLiteral("starter")));
    QJsonArray checksumOnly;
    checksumOnly.append(makeAsset(QStringLiteral("EmberSlice-v5.17.2-macos-arm64.dmg.sha256")));
    QJsonArray wrongArchMac;
    wrongArchMac.append(makeAsset(QStringLiteral("EmberSlice-v5.17.1-macos-x86_64.dmg")));
    QJsonArray validMac;
    validMac.append(makeAsset(QStringLiteral("EmberSlice-v5.16.5-macos-arm64.dmg")));

    stub.body = feedJson({
        makeRelease(QStringLiteral("v5.19.0"), false, QStringLiteral("https://example.org/draft"),
                    QString(), true),
        makeReleaseWithAssets(QStringLiteral("v5.18.0"), false, QJsonArray(),
                              QStringLiteral("https://example.org/empty")),
        makeReleaseWithAssets(QStringLiteral("v5.17.5"), false, starterMac,
                              QStringLiteral("https://example.org/starter")),
        makeReleaseWithAssets(QStringLiteral("v5.17.2"), false, checksumOnly,
                              QStringLiteral("https://example.org/sha")),
        makeReleaseWithAssets(QStringLiteral("v5.17.1"), false, wrongArchMac,
                              QStringLiteral("https://example.org/intel")),
        makeReleaseWithAssets(QStringLiteral("v5.16.5"), false, validMac,
                              QStringLiteral("https://example.org/valid")),
    });

    OWzx::UpdateCheckService service;
    service.setRequestUrl(stub.url());
    service.setTargetPlatform(kMacArm64);
    service.setLocalVersion(QStringLiteral("2.4.0-dev"));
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
    QVERIFY(finish.byUser);
    QVERIFY(finish.available);
    QVERIFY(!finish.chosenPrerelease);
    QCOMPARE(finish.version, QStringLiteral("5.16.5"));
    QCOMPARE(finish.url, QStringLiteral("https://example.org/valid"));

    // Single-object draft release (e.g. /releases/latest shape) is never
    // announced on startup or manual checks.
    stub.body = QJsonDocument(
                    makeRelease(QStringLiteral("v5.20.0"), false,
                                QStringLiteral("https://example.org/single-draft"), QString(), true))
                    .toJson();
    finish = Finish{};
    service.checkForUpdates(false);
    QTRY_VERIFY(finish.done);
    QVERIFY(finish.ok);
    QVERIFY(!finish.byUser);
    QVERIFY(!finish.available);
    QVERIFY(finish.version.isEmpty());
  }

  void loopbackReportsFoundUpdate()
  {
    FeedStub stub;
    QVERIFY(stub.start());
    stub.body = feedJson({makeRelease(QStringLiteral("v5.16.2"), false,
                                      QStringLiteral("https://example.org/rel"))});
    OWzx::UpdateCheckService service;
    service.setRequestUrl(stub.url());
    service.setTargetPlatform(kMacArm64);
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
    // Realistic GitHub releases array with only full releases and matching
    // platform assets: beta/dev must stay answered by falling back to the
    // newest full release instead of reporting "no comparable version".
    FeedStub stub;
    QVERIFY(stub.start());
    stub.body = QByteArrayLiteral(
        "[{"
        "\"url\":\"https://api.example.org/repos/wzx011011/3DPrinter_Qt6/releases/1\","
        "\"html_url\":\"https://example.org/releases/v5.15.9\","
        "\"tag_name\":\"v5.15.9\","
        "\"draft\":false,"
        "\"prerelease\":false,"
        "\"assets\":[{\"name\":\"OWzxSlicer-v5.15.9-windows.zip\",\"state\":\"uploaded\",\"size\":88619270}],"
        "\"body\":\"v5.15.9 notes\"},"
        "{"
        "\"url\":\"https://api.example.org/repos/wzx011011/3DPrinter_Qt6/releases/2\","
        "\"html_url\":\"https://example.org/releases/v5.16.2\","
        "\"tag_name\":\"v5.16.2\","
        "\"draft\":false,"
        "\"prerelease\":false,"
        "\"assets\":[{\"name\":\"OWzxSlicer-v5.16.2-windows.zip\",\"state\":\"uploaded\",\"size\":88869555}],"
        "\"body\":\"v5.16.2 notes\"}]");
    OWzx::UpdateCheckService service;
    service.setRequestUrl(stub.url());
    service.setTargetPlatform(kWinX64);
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
    service.setTargetPlatform(kMacArm64);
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
    service.setTargetPlatform(kMacArm64);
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
    service.setTargetPlatform(kMacArm64);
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
    service.setTargetPlatform(kMacArm64);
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
    service.setTargetPlatform(kMacArm64);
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

    // HTTP 200 JSON object without tag_name (e.g. a proxy error payload) is
    // also rejected as unparseable rather than silently treated as empty.
    stub.body = QByteArrayLiteral("{\"message\":\"API rate limit exceeded\"}");
    finish = Finish{};
    service.checkForUpdates(true);
    QTRY_VERIFY(finish.done);
    QVERIFY(!finish.ok);
    QCOMPARE(finish.error, QLatin1String(OWzx::kUnparseableFeedError));

    // Non-object entries inside a release array are ignored while valid
    // entries still parse cleanly.
    QJsonArray mixedFeed;
    mixedFeed.append(QJsonValue::Null);
    mixedFeed.append(QStringLiteral("unexpected"));
    mixedFeed.append(makeRelease(QStringLiteral("v5.16.2"), false,
                                 QStringLiteral("https://example.org/mixed")));
    stub.body = QJsonDocument(mixedFeed).toJson();
    finish = Finish{};
    service.checkForUpdates(true);
    QTRY_VERIFY(finish.done);
    QVERIFY(finish.ok);
    QVERIFY(finish.available);
    QCOMPARE(finish.version, QStringLiteral("5.16.2"));
  }

  void defaultVersionComesFromGeneratedBuildVersion()
  {
    // The default comparison target must be the generated build version
    // (SoftFever_VERSION), not a locally hardcoded copy: it always parses as
    // a semver the checker can compare against, and the default target
    // platform resolves on supported desktop builds.
    OWzx::UpdateCheckService service;
    QVERIFY(!service.localVersion().isEmpty());
    const OWzx::UpdateSemver local = parseUpdateSemver(service.localVersion());
    QVERIFY(local.valid);
    QVERIFY(service.targetPlatform().os == currentUpdateTarget().os);
    QVERIFY(service.targetPlatform().arch == currentUpdateTarget().arch);
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN) || defined(Q_OS_LINUX)
    QVERIFY(service.targetPlatform().os != UpdateTargetOs::Unknown);
#endif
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
    service.setTargetPlatform(kMacArm64);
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
    QJsonArray macOnlyPreAssets;
    macOnlyPreAssets.append(makeAsset(QStringLiteral("EmberSlice-v5.17.0-beta1-macos-arm64.dmg")));
    QJsonArray winOnlyNewerAssets;
    winOnlyNewerAssets.append(makeAsset(QStringLiteral("OWzxSlicer-v5.18.0-windows.zip")));
    stub.body = feedJson({
        makeRelease(QStringLiteral("v5.16.2"), false),
        makeReleaseWithAssets(QStringLiteral("v5.17.0-beta1"), true, macOnlyPreAssets),
        makeReleaseWithAssets(QStringLiteral("v5.18.0"), false, winOnlyNewerAssets),
    });
    OWzx::UpdateCheckService service;
    service.setRequestUrl(stub.url());
    service.setTargetPlatform(kMacArm64);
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
    // The user switches channels and target platform mid-flight, then starts
    // a manual check as soon as the busy state clears. Request 1 keeps
    // Beta + MacArm64 (picking 5.17.0-beta1 and skipping Windows-only 5.18.0);
    // Request 2 uses Stable + WinX64 (picking 5.18.0).
    channel = UpdateChannel::Stable;
    service.setTargetPlatform(kWinX64);
    QTRY_COMPARE(finishes.size(), 2);
    QCOMPARE(stub.hits, 2);
    QVERIFY(finishes[0].ok && finishes[0].available && finishes[0].chosenPrerelease);
    QVERIFY(!finishes[0].byUser);
    QCOMPARE(finishes[0].version, QStringLiteral("5.17.0-beta1"));
    QVERIFY(finishes[1].ok && finishes[1].available && !finishes[1].chosenPrerelease);
    QVERIFY(finishes[1].byUser);
    QCOMPARE(finishes[1].version, QStringLiteral("5.18.0"));
  }
};

QTEST_MAIN(UpdateCheckServiceTests)
#include "UpdateCheckServiceTests.moc"
