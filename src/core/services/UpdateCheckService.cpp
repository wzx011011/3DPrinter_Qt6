#include "core/services/UpdateCheckService.h"

#include <QDebug>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QUrl>

#include <limits>

// Generated at configure time (cmake/BuildLibslic3rFromSource.cmake from the
// OWZX_VERSION / SoftFever_VERSION cmake variables). Upstream compares its
// feed against exactly this constant (GUI_App.cpp:6651), so the reuse keeps
// the compared build version with the build instead of a third hardcoded
// copy of it.
#include <libslic3r_version.h>

namespace OWzx {
namespace {

// The project's real release source: the GitHub Releases of this repository
// (both release workflows publish there; see .github/workflows/tag-build.yml
// and mac-release.yml). One page of releases is scanned, newest first as the
// API returns them; the feed chooser keeps the semver-maximum per bucket, so
// the page bound only matters when more than 50 releases exist.
constexpr const char *kReleaseFeedUrl =
    "https://api.github.com/repos/wzx011011/3DPrinter_Qt6/releases?per_page=50";

// Upstream get_version matcher (GUI_App.cpp:6380): a FULL match of
// major.minor[.more]( -singletoken)?(+singletoken)?. Anchored here to match
// std::regex_match semantics.
const QRegularExpression &tagMatcher()
{
  static const QRegularExpression matcher(QRegularExpression::anchoredPattern(
      QStringLiteral("([0-9]+(?:\\.[0-9]+)*)(?:-([A-Za-z0-9]+))?(?:\\+([A-Za-z0-9]+))?")));
  return matcher;
}

}  // namespace

UpdateSemver parseUpdateSemver(const QString &tag)
{
  // Upstream consider_release strips one leading lowercase 'v'
  // (GUI_App.cpp:6680-6682) before get_version; get_version itself never
  // sees a 'V' prefix (such a tag then fails the full match, as here). No
  // whitespace tolerance either: std::regex_match full-matches the raw tag.
  QString stripped = tag;
  if (stripped.startsWith(QLatin1Char('v')))
    stripped.remove(0, 1);

  UpdateSemver semver;
  const QRegularExpressionMatch match = tagMatcher().match(stripped);
  if (!match.hasMatch())
    return semver;

  // deps_src/semver/semver.c semver_parse_version: 2-4 dot groups (index
  // 2/3/4 accepted); a 4th group folds into the patch (BBS AA.BB.CC.DD
  // conversion, semver.c:200-204).
  const QStringList groups = match.captured(1).split(QLatin1Char('.'));
  if (groups.size() < 2 || groups.size() > 4)
    return semver;
  bool ok = true;
  const int major = groups[0].toInt(&ok);
  if (!ok)
    return semver;
  const int minor = groups[1].toInt(&ok);
  if (!ok)
    return semver;
  int patch = 0;
  if (groups.size() >= 3) {
    patch = groups[2].toInt(&ok);
    if (!ok)
      return semver;
  }
  if (groups.size() == 4) {
    const int extra = groups[3].toInt(&ok);
    if (!ok || patch > (std::numeric_limits<int>::max() - extra) / 100)
      return semver;
    patch = patch * 100 + extra;
  }
  semver.major = major;
  semver.minor = minor;
  semver.patch = patch;
  semver.prerelease = match.captured(2);
  semver.valid = true;
  return semver;
}

bool updateSemverLessThan(const UpdateSemver &a, const UpdateSemver &b)
{
  if (a.major != b.major)
    return a.major < b.major;
  if (a.minor != b.minor)
    return a.minor < b.minor;
  if (a.patch != b.patch)
    return a.patch < b.patch;

  // deps_src/semver/semver.c compare_prerelease (semver.c:217-280):
  // a final release outranks any prerelease.
  const bool aPre = !a.prerelease.isEmpty();
  const bool bPre = !b.prerelease.isEmpty();
  if (!aPre && !bPre)
    return false;
  if (aPre != bPre)
    return aPre;  // a is the prerelease -> a is smaller

  // Orca special case: the bare "dev" prerelease outranks every other
  // prerelease and stays below a final release (semver.c:224-231).
  if (a.prerelease == QLatin1String("dev") || b.prerelease == QLatin1String("dev"))
    return a.prerelease != QLatin1String("dev");

  // Dot-separated identifiers: numeric ranks below alphanumeric; two
  // numeric identifiers compare numerically; two alphanumeric identifiers
  // compare byte-wise, then the shorter one is smaller. An identifier list
  // that runs out first is smaller.
  const QStringList aIds = a.prerelease.split(QLatin1Char('.'));
  const QStringList bIds = b.prerelease.split(QLatin1Char('.'));
  for (int i = 0; i < qMin(aIds.size(), bIds.size()); ++i) {
    bool aNum = false;
    bool bNum = false;
    const int aVal = aIds[i].toInt(&aNum);
    const int bVal = bIds[i].toInt(&bNum);
    if (aNum && bNum) {
      if (aVal != bVal)
        return aVal < bVal;
      continue;
    }
    if (aNum != bNum)
      return aNum;  // numeric identifier is the smaller one
    const int cmp = QString::compare(aIds[i], bIds[i], Qt::CaseSensitive);
    if (cmp != 0)
      return cmp < 0;
    // Equal identifiers: keep walking.
  }
  return aIds.size() < bIds.size();
}

UpdateReleaseInfo parseReleaseEntry(const QJsonObject &entry)
{
  UpdateReleaseInfo release;
  // The feed's own flag decides the bucket; the tag suffix never does
  // (upstream consider_release, GUI_App.cpp:6684-6695).
  release.prerelease = entry.value(QStringLiteral("prerelease")).toBool(false);
  release.url = entry.value(QStringLiteral("html_url")).toString();
  release.notes = entry.value(QStringLiteral("body")).toString();
  release.tag = entry.value(QStringLiteral("tag_name")).toString();
  release.valid = parseUpdateSemver(release.tag).valid;
  if (release.tag.startsWith(QLatin1Char('v')))
    release.tag.remove(0, 1);
  return release;
}

std::optional<UpdateReleaseInfo> chooseChannelRelease(const QList<UpdateReleaseInfo> &feed,
                                                      UpdateChannel channel)
{
  std::optional<UpdateReleaseInfo> bestRelease;
  std::optional<UpdateReleaseInfo> bestPre;
  UpdateSemver bestReleaseSemver;
  UpdateSemver bestPreSemver;
  for (const UpdateReleaseInfo &entry : feed) {
    if (!entry.valid)
      continue;
    const UpdateSemver semver = parseUpdateSemver(entry.tag);
    if (entry.prerelease) {
      if (!bestPre || updateSemverLessThan(bestPreSemver, semver)) {
        bestPre = entry;
        bestPreSemver = semver;
      }
    } else if (!bestRelease || updateSemverLessThan(bestReleaseSemver, semver)) {
      bestRelease = entry;
      bestReleaseSemver = semver;
    }
  }
  if (!bestRelease && !bestPre)
    return std::nullopt;
  // A newer full release folds the prerelease choice back onto the release
  // (upstream GUI_App.cpp:6728-6734).
  if (bestPre && bestRelease && updateSemverLessThan(bestPreSemver, bestReleaseSemver))
    bestPre = bestRelease;
  // Upstream prefer_release (GUI_App.cpp:6736-6737): the stable channel and
  // a feed without any comparable prerelease both fold the choice onto the
  // newest full release, so beta/dev never report "no release" while a full
  // release exists.
  if (channel == UpdateChannel::Stable || !bestPre.has_value())
    return bestRelease;
  return bestPre;
}

UpdateCheckService::UpdateCheckService(QObject *parent)
    : QObject(parent),
      requestUrl_(QString::fromLatin1(kReleaseFeedUrl)),
      localVersion_(QString::fromLatin1(SoftFever_VERSION))
{
}

QNetworkAccessManager *UpdateCheckService::nam()
{
  if (!nam_)
    nam_ = new QNetworkAccessManager(this);
  return nam_;
}

void UpdateCheckService::checkForUpdates(bool byUser)
{
  // Startup/manual dedup: one in-flight query; a manual request upgrades the
  // pending result's visibility so the user still gets their answer.
  if (running_) {
    pendingByUser_ = pendingByUser_ || byUser;
    return;
  }
  pendingByUser_ = byUser;
  // The channel is captured at request time; a setting change while the
  // query is in flight cannot re-map the late callback (upstream captures
  // check_stable_update_only in the completion lambda, GUI_App.cpp:6648).
  pendingChannel_ = channelProvider_ ? channelProvider_() : UpdateChannel::Stable;
  running_ = true;
  emit checkStarted();
  emit checkRunningChanged();

  // Upstream query surface (GUI_App.cpp:6645-6650): GET with the GitHub
  // accept header; timeouts fold into Qt's 10 s transfer timeout (upstream
  // TIMEOUT_CONNECT 5 / TIMEOUT_RESPONSE 10 in check_new_version_sf).
  const QUrl requestQUrl(requestUrl_);
  QNetworkRequest request(requestQUrl);
  request.setRawHeader("User-Agent", "OWzxSlicer");
  request.setRawHeader("Accept", "application/vnd.github.v3+json");
  request.setTransferTimeout(10000);
  QNetworkReply *reply = nam()->get(request);
  connect(reply, &QNetworkReply::finished, this, [this, reply] {
    reply->deleteLater();
    const bool byUser = pendingByUser_;
    const auto channel = pendingChannel_;
    pendingByUser_ = false;
    running_ = false;
    emit checkRunningChanged();
    if (reply->error() != QNetworkReply::NoError) {
      qWarning("[UpdateCheck] query failed: %s",
               reply->errorString().toUtf8().constData());
      emit checkFinished(false, byUser, false, false, QString(), QString(),
                         reply->errorString());
      return;
    }
    const QJsonDocument doc = QJsonDocument::fromJson(reply->readAll());
    QList<UpdateReleaseInfo> feed;
    if (doc.isArray()) {
      const QJsonArray array = doc.array();
      feed.reserve(array.size());
      for (const QJsonValue &value : array)
        feed.append(parseReleaseEntry(value.toObject()));
    } else if (doc.isObject()
               && doc.object().contains(QStringLiteral("tag_name"))) {
      // Single-object feeds (the shape upstream's redirector returns) are
      // accepted as a one-entry feed (GUI_App.cpp:6721-6726).
      feed.append(parseReleaseEntry(doc.object()));
    } else {
      // Upstream swallows malformed bodies silently (catch-and-return,
      // GUI_App.cpp:6760); OWzx reports the unparseable body to the by-user
      // surface instead (existing visible-result contract).
      emit checkFinished(false, byUser, false, false, QString(), QString(),
                         QLatin1String(kUnparseableFeedError));
      return;
    }

    const std::optional<UpdateReleaseInfo> chosen = chooseChannelRelease(feed, channel);
    if (!chosen) {
      // No comparable release for the channel at all (no valid tags in the
      // feed, or stable-only feed member on a stable channel with the feed
      // holding only prereleases). Upstream answers the by-user path with
      // its no-new-version flow and stays silent on the startup path
      // (GUI_App.cpp:6728 and 6739-6741).
      emit checkFinished(true, byUser, false, false, QString(), QString(), QString());
      return;
    }
    const UpdateSemver chosenSemver = parseUpdateSemver(chosen->tag);
    const UpdateSemver localSemver = parseUpdateSemver(localVersion_);
    // An invalid local build version never suppresses the announcement
    // (upstream guards the comparison with current_version.valid(),
    // GUI_App.cpp:6745).
    const bool available =
        !localSemver.valid || updateSemverLessThan(localSemver, chosenSemver);
    // The prerelease flag of the CHOSEN release is the result-derived hint:
    // a beta/dev channel that fell back to a full release reports it with
    // chosenPrerelease=false, so the presentation never has to assert a
    // static feed state.
    emit checkFinished(true, byUser, available, chosen->prerelease, chosen->tag,
                       chosen->url, QString());
  });
}

}  // namespace OWzx
