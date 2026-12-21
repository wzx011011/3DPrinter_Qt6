#pragma once

#include <QList>
#include <QObject>
#include <QString>
#include <QtGlobal>
#include <functional>
#include <optional>

class QNetworkAccessManager;
class QJsonObject;

namespace OWzx {

// Error payload of checkFinished(ok=false) when the feed answered HTTP 200
// with a body that is neither a release array nor a release object; the
// adapter maps it to the dedicated unparseable-data message.
inline constexpr char kUnparseableFeedError[] = "unparseable feed";

// Preferences update channel (SettingsViewModel::updateChannel). The values
// mirror the persisted preference; the selection semantics port the pinned
// upstream feed chooser (check_new_version_sf, GUI_App.cpp:6621-6758 at
// 40c05129).
enum class UpdateChannel
{
  Stable = 0,
  Beta = 1,
  Dev = 2,
};

// Semantic version used for release comparison. Mirrors the pinned upstream
// stack: GUI_App.cpp get_version (GUI_App.cpp:6378-6387) full-matches
// "[0-9]+\.[0-9]+(\.[0-9]+)*(-[A-Za-z0-9]+)?(\+[A-Za-z0-9]+)?" against the
// tag after stripping one leading lowercase 'v', then deps_src/semver/
// semver.c supplies the parse (2-4 numeric groups with the BBS 4-group patch
// fold) and the ordering (build metadata ignored).
struct UpdateSemver
{
  int major = 0;
  int minor = 0;
  int patch = 0;
  QString prerelease;  // single token; empty means a final release
  bool valid = false;
};

// Parses a release tag with the upstream matcher rules. Returns valid=false
// for everything the upstream get_version path rejects (dotted prerelease
// tokens, trailing text, more than 4 numeric groups, ...).
UpdateSemver parseUpdateSemver(const QString &tag);

// deps_src/semver/semver.c compare_prerelease ordering, including the Orca
// special case that ranks the bare "dev" prerelease above every other
// prerelease and below a final release (semver.c:224-231).
bool updateSemverLessThan(const UpdateSemver &a, const UpdateSemver &b);

// Target OS and CPU architecture used to verify that a GitHub release carries
// at least one uploaded installable package for this build. Upstream sends
// os/arch query parameters to its redirector; because OWzx queries the raw
// GitHub Releases feed directly, platform filtering happens client-side.
enum class UpdateTargetOs
{
  Unknown = 0,
  Windows,
  MacOS,
  Linux,
};

enum class UpdateTargetArch
{
  Unknown = 0,
  X64,
  Arm64,
};

struct UpdateTargetPlatform
{
  UpdateTargetOs os = UpdateTargetOs::Unknown;
  UpdateTargetArch arch = UpdateTargetArch::Unknown;
};

// Target platform compiled into the running binary.
UpdateTargetPlatform currentUpdateTarget();

// One downloadable asset attached to a GitHub release entry.
struct UpdateAssetInfo
{
  QString name;
  QString state;
  qint64 size = 0;
};

// One release entry of the update feed. In addition to the upstream fields
// (tag_name / prerelease / html_url / body, GUI_App.cpp:6676-6695), OWzx
// parses draft and assets so unpublished drafts and releases without an
// applicable package for the target platform are never announced.
struct UpdateReleaseInfo
{
  QString tag;        // tag_name with one leading 'v' stripped
  QString url;        // html_url
  QString notes;      // release body
  QList<UpdateAssetInfo> assets;
  bool draft = false;       // the feed's own "draft" flag
  bool prerelease = false;  // the feed's own "prerelease" flag
  bool valid = false;       // tag parsed as a comparable semver
};

// Parses one JSON release object. An entry whose tag cannot be parsed is
// returned with valid=false; every chooser skips it (upstream get_version ->
// Semver::invalid()).
UpdateReleaseInfo parseReleaseEntry(const QJsonObject &entry);

// Returns true when |asset| is an uploaded, non-empty installable package
// whose OS and architecture tokens match |target|.
bool assetMatchesTarget(const UpdateAssetInfo &asset,
                        const UpdateTargetPlatform &target);

// Returns true when |release| carries at least one asset matching |target|.
bool releaseHasApplicableAsset(const UpdateReleaseInfo &release,
                               const UpdateTargetPlatform &target);

// Feed selection ported from GUI_App.cpp:6728-6748, plus draft exclusion and
// target-platform asset filtering: draft releases and releases with no
// applicable package for |target| are skipped for every channel. Among
// remaining releases, the stable channel only considers the newest full
// release; the beta/dev channels consider the newest prerelease unless a
// newer full release exists (best_pre < best_release folds the choice back
// onto the full release), and a feed without any applicable prerelease folds
// beta/dev onto the newest applicable full release too (upstream
// prefer_release = check_stable_only || !best_pre_valid,
// GUI_App.cpp:6736-6737). Returns nullopt when no comparable, applicable
// release exists for the channel.
std::optional<UpdateReleaseInfo> chooseChannelRelease(
    const QList<UpdateReleaseInfo> &feed, UpdateChannel channel,
    const UpdateTargetPlatform &target = currentUpdateTarget());

// The real release query shared by the startup probe and every manual entry
// point (Help > Check for Updates, Preferences "check now", AI tools):
//   - One in-flight query at a time. A by-user request arriving mid-flight
//     upgrades the pending result's visibility instead of firing a second
//     request (startup/manual dedup; upstream fires unconditional requests
//     with per-call by_user, the dedup is the OWzx single-query contract).
//   - The channel is captured when the request is issued, so changing the
//     setting while the query runs cannot re-map the late callback (upstream
//     captures check_stable_update_only in the completion lambda,
//     GUI_App.cpp:6648).
class UpdateCheckService : public QObject
{
  Q_OBJECT
public:
  explicit UpdateCheckService(QObject *parent = nullptr);

  using ChannelProvider = std::function<UpdateChannel()>;
  void setChannelProvider(ChannelProvider provider) { channelProvider_ = std::move(provider); }

  bool checkRunning() const { return running_; }

  // Default: the project's GitHub release feed (the same repo the release
  // workflows publish to, one page). Tests point this at a loopback fixture.
  void setRequestUrl(const QString &url) { requestUrl_ = url; }
  // Running build version compared against the feed. Defaults to the
  // generated SoftFever_VERSION (libslic3r_version.h) - the same constant
  // upstream feeds into get_version for this comparison
  // (GUI_App.cpp:6651); the GUI process never sets applicationVersion().
  // Tests override it to stay independent of the build tree's version.
  void setLocalVersion(const QString &version) { localVersion_ = version; }
  QString localVersion() const { return localVersion_; }
  // Target platform used to filter release assets. Defaults to
  // currentUpdateTarget(); tests override it to cover every platform on any
  // host.
  void setTargetPlatform(const UpdateTargetPlatform &target) { targetPlatform_ = target; }
  UpdateTargetPlatform targetPlatform() const { return targetPlatform_; }

  // Shared entry: startup probe uses byUser=false, manual entries use
  // byUser=true (upstream check_new_version_sf(show_tips, by_user)).
  void checkForUpdates(bool byUser);

signals:
  void checkStarted();
  void checkRunningChanged();
  // ok=false carries a transport failure in |error|. ok=true with
  // available=false and an empty |version| means the feed had no comparable
  // release for the captured channel; available=false with a version means
  // the newest comparable release is not newer than the running build.
  // |chosenPrerelease| reports whether the release the channel chooser
  // picked is a prerelease of the feed - the result-derived hint surface
  // (the beta/dev fallback presents a full release with this flag false).
  // |byUser| reports the visibility the finished check accumulated (a
  // manual request upgrades the pending startup probe).
  void checkFinished(bool ok, bool byUser, bool updateAvailable, bool chosenPrerelease,
                     const QString &version, const QString &url, const QString &error);

private:
  QNetworkAccessManager *nam();

  QNetworkAccessManager *nam_ = nullptr;
  ChannelProvider channelProvider_;
  QString requestUrl_;
  QString localVersion_;
  UpdateTargetPlatform targetPlatform_;
  bool running_ = false;
  bool pendingByUser_ = false;
  UpdateChannel pendingChannel_ = UpdateChannel::Stable;
  UpdateTargetPlatform pendingTarget_;
  QString pendingLocalVersion_;
};

}  // namespace OWzx
