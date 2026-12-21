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
#include <utility>

// Generated at configure time (cmake/BuildLibslic3rFromSource.cmake from the
// OWZX_VERSION / SoftFever_VERSION cmake variables). Upstream compares its
// feed against exactly this constant (GUI_App.cpp:6651), so the reuse keeps
// the compared build version with the build instead of a third hardcoded
// copy of it.
#include <libslic3r_version.h>

namespace OWzx {
namespace {

// Scan this repository's GitHub Releases, excluding internal CI artifacts.
// One page of releases is scanned, newest first as the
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

const QRegularExpression &assetTokenSeparator()
{
  static const QRegularExpression separator(QStringLiteral("[^a-z0-9]+"));
  return separator;
}

enum class AssetPackageKind
{
  Unsupported = 0,
  WindowsInstaller,  // .exe, .msi, .msix
  MacPackage,        // .dmg, .pkg
  LinuxPackage,      // .appimage, .deb, .rpm, .flatpak
  ZipArchive,        // .zip, .7z
  TarArchive,        // .tar.gz, .tar.xz, .tgz
};

AssetPackageKind classifyAssetPackage(const QString &lowerName, QString *stemOut)
{
  struct SuffixRule
  {
    const char *suffix;
    int length;
    AssetPackageKind kind;
  };
  static constexpr SuffixRule kRules[] = {
      {".tar.gz", 7, AssetPackageKind::TarArchive},
      {".tar.xz", 7, AssetPackageKind::TarArchive},
      {".appimage", 9, AssetPackageKind::LinuxPackage},
      {".flatpak", 8, AssetPackageKind::LinuxPackage},
      {".msix", 5, AssetPackageKind::WindowsInstaller},
      {".tgz", 4, AssetPackageKind::TarArchive},
      {".zip", 4, AssetPackageKind::ZipArchive},
      {".exe", 4, AssetPackageKind::WindowsInstaller},
      {".msi", 4, AssetPackageKind::WindowsInstaller},
      {".dmg", 4, AssetPackageKind::MacPackage},
      {".pkg", 4, AssetPackageKind::MacPackage},
      {".deb", 4, AssetPackageKind::LinuxPackage},
      {".rpm", 4, AssetPackageKind::LinuxPackage},
      {".7z", 3, AssetPackageKind::ZipArchive},
  };
  for (const SuffixRule &rule : kRules) {
    if (lowerName.endsWith(QLatin1String(rule.suffix))) {
      if (stemOut)
        *stemOut = lowerName.chopped(rule.length);
      return rule.kind;
    }
  }
  return AssetPackageKind::Unsupported;
}

}  // namespace

UpdateTargetPlatform currentUpdateTarget()
{
  UpdateTargetPlatform target;
#if defined(Q_OS_WIN)
  target.os = UpdateTargetOs::Windows;
#elif defined(Q_OS_MACOS)
  target.os = UpdateTargetOs::MacOS;
#elif defined(Q_OS_LINUX)
  target.os = UpdateTargetOs::Linux;
#else
  target.os = UpdateTargetOs::Unknown;
#endif

#if defined(Q_PROCESSOR_ARM_64) || defined(__aarch64__) || defined(_M_ARM64)
  target.arch = UpdateTargetArch::Arm64;
#elif defined(Q_PROCESSOR_X86_64) || defined(__x86_64__) || defined(_M_X64)
  target.arch = UpdateTargetArch::X64;
#else
  target.arch = UpdateTargetArch::Unknown;
#endif
  return target;
}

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
  // The feed's own flags decide draft exclusion and the release/prerelease
  // bucket; the tag suffix never overrides them (upstream consider_release,
  // GUI_App.cpp:6684-6695).
  release.draft = entry.value(QStringLiteral("draft")).toBool(false);
  release.prerelease = entry.value(QStringLiteral("prerelease")).toBool(false);
  release.url = entry.value(QStringLiteral("html_url")).toString();
  release.notes = entry.value(QStringLiteral("body")).toString();
  release.tag = entry.value(QStringLiteral("tag_name")).toString();
  release.valid = parseUpdateSemver(release.tag).valid;
  if (release.tag.startsWith(QLatin1Char('v')))
    release.tag.remove(0, 1);

  const QJsonValue assetsValue = entry.value(QStringLiteral("assets"));
  if (assetsValue.isArray()) {
    const QJsonArray assetsArray = assetsValue.toArray();
    release.assets.reserve(assetsArray.size());
    for (const QJsonValue &assetValue : assetsArray) {
      if (!assetValue.isObject())
        continue;
      const QJsonObject assetObj = assetValue.toObject();
      UpdateAssetInfo asset;
      asset.name = assetObj.value(QStringLiteral("name")).toString();
      asset.state = assetObj.value(QStringLiteral("state")).toString();
      asset.size = assetObj.value(QStringLiteral("size")).toInteger();
      release.assets.append(std::move(asset));
    }
  }
  return release;
}

bool assetMatchesTarget(const UpdateAssetInfo &asset,
                        const UpdateTargetPlatform &target)
{
  if (target.os == UpdateTargetOs::Unknown)
    return false;
  const QString trimmedName = asset.name.trimmed();
  if (trimmedName.isEmpty())
    return false;
  if (asset.state != QLatin1String("uploaded") || asset.size <= 0)
    return false;
  // package_mac_bundle.sh reserves this suffix for internal trial images.
  if (trimmedName.endsWith(QLatin1String("-adhoc.dmg"), Qt::CaseInsensitive))
    return false;

  QString stem;
  const AssetPackageKind kind = classifyAssetPackage(trimmedName.toLower(), &stem);
  if (kind == AssetPackageKind::Unsupported)
    return false;

  const QStringList tokens = stem.split(assetTokenSeparator(), Qt::SkipEmptyParts);
  bool mentionsWindows = false;
  bool mentionsMac = false;
  bool mentionsLinux = false;
  bool hasX64 = false;
  bool hasArm64 = false;
  bool hasUniversal = false;
  bool hasOtherArch = false;

  for (int i = 0; i < tokens.size(); ++i) {
    const QString &tok = tokens[i];
    if (tok == QLatin1String("dsym") || tok == QLatin1String("pdb")
        || tok == QLatin1String("symbols") || tok == QLatin1String("debuginfo")
        || tok == QLatin1String("checksum") || tok == QLatin1String("checksums")
        || tok == QLatin1String("sha256") || tok == QLatin1String("sha512")
        || tok == QLatin1String("sha256sums")) {
      return false;
    }

    if (tok == QLatin1String("windows") || tok == QLatin1String("win")
        || tok == QLatin1String("win64") || tok == QLatin1String("win32")
        || tok == QLatin1String("msvc") || tok == QLatin1String("mingw")) {
      mentionsWindows = true;
      if (tok == QLatin1String("win64"))
        hasX64 = true;
      else if (tok == QLatin1String("win32"))
        hasOtherArch = true;
    } else if (tok == QLatin1String("macos") || tok == QLatin1String("darwin")
               || tok == QLatin1String("osx") || tok == QLatin1String("mac")) {
      mentionsMac = true;
    } else if (tok == QLatin1String("apple") && i + 1 < tokens.size()
               && tokens[i + 1] == QLatin1String("silicon")) {
      mentionsMac = true;
      hasArm64 = true;
      ++i;
      continue;
    } else if (tok == QLatin1String("linux") || tok == QLatin1String("ubuntu")
               || tok == QLatin1String("debian") || tok == QLatin1String("fedora")
               || tok == QLatin1String("appimage")) {
      mentionsLinux = true;
    }

    if (tok == QLatin1String("arm64") || tok == QLatin1String("aarch64")) {
      hasArm64 = true;
    } else if (tok == QLatin1String("x64") || tok == QLatin1String("amd64")
               || tok == QLatin1String("x8664") || tok == QLatin1String("intel")) {
      hasX64 = true;
    } else if (tok == QLatin1String("x86")) {
      if (i + 1 < tokens.size() && tokens[i + 1] == QLatin1String("64")) {
        hasX64 = true;
        ++i;
      } else {
        hasOtherArch = true;
      }
    } else if (tok == QLatin1String("universal") || tok == QLatin1String("universal2")) {
      hasUniversal = true;
    } else if (tok == QLatin1String("i386") || tok == QLatin1String("i686")
               || tok == QLatin1String("armv7") || tok == QLatin1String("armhf")) {
      hasOtherArch = true;
    }
  }

  bool osMatches = false;
  switch (target.os) {
    case UpdateTargetOs::Windows:
      osMatches = (kind == AssetPackageKind::WindowsInstaller
                   && !mentionsMac && !mentionsLinux)
          || (kind == AssetPackageKind::ZipArchive
              && mentionsWindows && !mentionsMac && !mentionsLinux);
      break;
    case UpdateTargetOs::MacOS:
      osMatches = (kind == AssetPackageKind::MacPackage
                   && !mentionsWindows && !mentionsLinux)
          || ((kind == AssetPackageKind::ZipArchive || kind == AssetPackageKind::TarArchive)
              && mentionsMac && !mentionsWindows && !mentionsLinux);
      break;
    case UpdateTargetOs::Linux:
      osMatches = (kind == AssetPackageKind::LinuxPackage
                   && !mentionsWindows && !mentionsMac)
          || ((kind == AssetPackageKind::ZipArchive || kind == AssetPackageKind::TarArchive)
              && mentionsLinux && !mentionsWindows && !mentionsMac);
      break;
    case UpdateTargetOs::Unknown:
      return false;
  }
  if (!osMatches)
    return false;

  if (target.arch == UpdateTargetArch::Unknown || hasUniversal)
    return true;
  if (hasArm64 || hasX64 || hasOtherArch) {
    return target.arch == UpdateTargetArch::Arm64 ? hasArm64 : hasX64;
  }
  return true;
}

bool releaseHasApplicableAsset(const UpdateReleaseInfo &release,
                               const UpdateTargetPlatform &target)
{
  for (const UpdateAssetInfo &asset : release.assets) {
    if (assetMatchesTarget(asset, target))
      return true;
  }
  return false;
}

std::optional<UpdateReleaseInfo> chooseChannelRelease(
    const QList<UpdateReleaseInfo> &feed, UpdateChannel channel,
    const UpdateTargetPlatform &target)
{
  std::optional<UpdateReleaseInfo> bestRelease;
  std::optional<UpdateReleaseInfo> bestPre;
  UpdateSemver bestReleaseSemver;
  UpdateSemver bestPreSemver;
  for (const UpdateReleaseInfo &entry : feed) {
    if (!entry.valid || entry.draft)
      continue;
    if (!releaseHasApplicableAsset(entry, target))
      continue;
    const UpdateSemver semver = parseUpdateSemver(entry.tag);
    if (!semver.valid)
      continue;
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
      localVersion_(QString::fromLatin1(SoftFever_VERSION)),
      targetPlatform_(currentUpdateTarget())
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
  // The channel, target platform, and local version are captured at request
  // time so changes while the query is in flight cannot re-map the late
  // callback (upstream captures check_stable_update_only in the completion
  // lambda, GUI_App.cpp:6648).
  pendingChannel_ = channelProvider_ ? channelProvider_() : UpdateChannel::Stable;
  pendingTarget_ = targetPlatform_;
  pendingLocalVersion_ = localVersion_;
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
    const UpdateTargetPlatform target = pendingTarget_;
    const QString localVersion = pendingLocalVersion_;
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
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(reply->readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError) {
      emit checkFinished(false, byUser, false, false, QString(), QString(),
                         QLatin1String(kUnparseableFeedError));
      return;
    }
    QList<UpdateReleaseInfo> feed;
    if (doc.isArray()) {
      const QJsonArray array = doc.array();
      feed.reserve(array.size());
      for (const QJsonValue &value : array) {
        if (!value.isObject())
          continue;
        feed.append(parseReleaseEntry(value.toObject()));
      }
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

    const std::optional<UpdateReleaseInfo> chosen =
        chooseChannelRelease(feed, channel, target);
    if (!chosen) {
      // No comparable, applicable release for the channel and target
      // platform (no valid tags, only drafts, no matching package asset, or
      // stable channel with only prereleases). Upstream answers the by-user
      // path with its no-new-version flow and stays silent on the startup
      // path (GUI_App.cpp:6728 and 6739-6741).
      emit checkFinished(true, byUser, false, false, QString(), QString(), QString());
      return;
    }
    const UpdateSemver chosenSemver = parseUpdateSemver(chosen->tag);
    const UpdateSemver localSemver = parseUpdateSemver(localVersion);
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
