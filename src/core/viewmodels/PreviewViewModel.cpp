// Include libslic3r headers BEFORE Qt to prevent Qt's `emit` macro from
// colliding with libslic3r identifiers.
#include <libslic3r/CustomGCode.hpp>
#include <libslic3r/GCode/GCodeProcessor.hpp>
#include <libslic3r/Model.hpp>

#include "PreviewViewModel.h"

#include "ConfigViewModel.h"
#include "core/rendering/SceneRenderStore.h"
#include "core/services/ExportDestination.h"
#include "core/services/SliceArtifactExtractor.h"
#include "core/services/ProjectService.h"
#include "core/services/UndoRedoManager.h"
#include "core/services/project/LayerInstructionsCommand.h"
#include "core/services/SliceService.h"

#include <QColor>
#include <QCoreApplication>
#include <QDebug>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QDir>
#include <QSaveFile>
#include <QRandomGenerator>
#include <QTextStream>
#include <QMetaObject>
#include <QPointer>
#include <QRegularExpression>
#include <limits>
#include <QSettings>
#include <QTimer>
#include "core/util/LocalPath.h"
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <cfloat>
#include <cmath>

namespace
{
using namespace OWzx;

static_assert(int(PreviewViewModel::KindExtrude) == int(PreviewKindExtrude), "MoveKind enum mismatch");
static_assert(int(PreviewViewModel::KindTravel) == int(PreviewKindTravel), "MoveKind enum mismatch");
static_assert(int(PreviewViewModel::KindRetract) == int(PreviewKindRetract), "MoveKind enum mismatch");
static_assert(int(PreviewViewModel::KindUnretract) == int(PreviewKindUnretract), "MoveKind enum mismatch");
static_assert(int(PreviewViewModel::KindWipe) == int(PreviewKindWipe), "MoveKind enum mismatch");
static_assert(int(PreviewViewModel::KindSeam) == int(PreviewKindSeam), "MoveKind enum mismatch");
static_assert(int(PreviewViewModel::KindToolChange) == int(PreviewKindToolChange), "MoveKind enum mismatch");
static_assert(int(PreviewViewModel::VT_ModeCount) == int(PreviewVT_ModeCount), "EViewType enum mismatch");

constexpr int kPlaybackBaseIntervalMs = 24;
constexpr double kPlaybackSpeedMin = 0.25;
constexpr double kPlaybackSpeedMax = 8.0;

const char *kFilamentSplitKeys[4] = {"model", "support", "flushed", "tower"};
constexpr const char *kFilamentSplitLabels[] = {
    QT_TRANSLATE_NOOP("PreviewMotion", "Model"),
    QT_TRANSLATE_NOOP("PreviewMotion", "Support"),
    QT_TRANSLATE_NOOP("PreviewMotion", "Flushed"),
    QT_TRANSLATE_NOOP("PreviewMotion", "Tower")};

QString formatTime(float totalSecs)
{
  if (!std::isfinite(totalSecs) || totalSecs >= float(std::numeric_limits<int>::max()))
    return QStringLiteral("--:--:--");
  if (totalSecs < 0.f)
    totalSecs = 0.f;
  if (totalSecs < 60.f)
    return QStringLiteral("%1s").arg(totalSecs, 0, 'f', 1);
  if (totalSecs < 3600.f)
    return QStringLiteral("%1m%2s").arg(int(totalSecs / 60.f)).arg(int(totalSecs) % 60, 2, 10, QChar('0'));
  const int h = int(totalSecs / 3600.f);
  const int m = int((totalSecs - h * 3600.f) / 60.f);
  return QStringLiteral("%1h%2m").arg(h).arg(m, 2, 10, QChar('0'));
}

float parseTimeSecs(const QString &time)
{
  const auto parts = time.split(QLatin1Char(':'));
  if (parts.size() == 3)
    return parts[0].toFloat() * 3600.f + parts[1].toFloat() * 60.f + parts[2].toFloat();
  static const QRegularExpression re(QStringLiteral("(\\d+)h(\\d+)m"));
  const QRegularExpressionMatch match = re.match(time);
  if (match.hasMatch())
    return match.captured(1).toFloat() * 3600.f + match.captured(2).toFloat() * 60.f;
  if (time.endsWith(QLatin1Char('s')))
    return time.left(time.size() - 1).toFloat();
  return 0.f;
}

QString displayTotalTime(const QString &normal, const OWzx::PreviewRenderPackage *pkg, bool silent)
{
  if (!silent)
    return normal;
  if (pkg && pkg->stealthTimeSecs > 0.f)
    return formatTime(pkg->stealthTimeSecs);
  // A formatted label may omit seconds or use a different separator.
  // Use the numeric source for the existing silent-mode estimate.
  const float seconds = pkg && pkg->normalTimeSecs > 0.f ? pkg->normalTimeSecs : parseTimeSecs(normal);
  return seconds > 0.f ? formatTime(seconds * 1.4f) : normal;
}

QString motionText(const char *source)
{
  return QCoreApplication::translate("PreviewMotion", source);
}

QString moveTypeToString(int kind)
{
  switch (kind)
  {
    case PreviewKindExtrude: return motionText(QT_TRANSLATE_NOOP("PreviewMotion", "Extrude"));
    case PreviewKindTravel: return motionText(QT_TRANSLATE_NOOP("PreviewMotion", "Travel"));
    case PreviewKindRetract: return motionText(QT_TRANSLATE_NOOP("PreviewMotion", "Retract"));
    case PreviewKindUnretract: return motionText(QT_TRANSLATE_NOOP("PreviewMotion", "Unretract"));
    case PreviewKindWipe: return motionText(QT_TRANSLATE_NOOP("PreviewMotion", "Wipe"));
    case PreviewKindSeam: return motionText(QT_TRANSLATE_NOOP("PreviewMotion", "Seam"));
    case PreviewKindToolChange: return motionText(QT_TRANSLATE_NOOP("PreviewMotion", "Tool Change"));
    default: return motionText(QT_TRANSLATE_NOOP("PreviewMotion", "Unknown"));
  }
}

// Indexed by the renderer's canonical role. Never use translated text as a
// parser key: e.g. upstream displays "Internal bridge" for "Internal Bridge".
QString moveRoleToString(int role)
{
  static constexpr const char *labels[] = {
      QT_TRANSLATE_NOOP("PreviewMotion", "Unknown"),
      QT_TRANSLATE_NOOP("PreviewMotion", "Inner wall"),
      QT_TRANSLATE_NOOP("PreviewMotion", "Outer wall"),
      QT_TRANSLATE_NOOP("PreviewMotion", "Overhang wall"),
      QT_TRANSLATE_NOOP("PreviewMotion", "Sparse infill"),
      QT_TRANSLATE_NOOP("PreviewMotion", "Internal solid infill"),
      QT_TRANSLATE_NOOP("PreviewMotion", "Top surface"),
      QT_TRANSLATE_NOOP("PreviewMotion", "Ironing"),
      QT_TRANSLATE_NOOP("PreviewMotion", "Bridge"),
      QT_TRANSLATE_NOOP("PreviewMotion", "Gap infill"),
      QT_TRANSLATE_NOOP("PreviewMotion", "Skirt"),
      QT_TRANSLATE_NOOP("PreviewMotion", "Support"),
      QT_TRANSLATE_NOOP("PreviewMotion", "Support interface"),
      QT_TRANSLATE_NOOP("PreviewMotion", "Prime tower"),
      QT_TRANSLATE_NOOP("PreviewMotion", "Custom"),
      QT_TRANSLATE_NOOP("PreviewMotion", "Bottom surface"),
      QT_TRANSLATE_NOOP("PreviewMotion", "Internal bridge"),
      QT_TRANSLATE_NOOP("PreviewMotion", "Brim"),
      QT_TRANSLATE_NOOP("PreviewMotion", "Support transition"),
      QT_TRANSLATE_NOOP("PreviewMotion", "Mixed")};
  static_assert(std::size(labels) == PreviewStyle::kRoleCount);
  return motionText(labels[role >= 0 && role < PreviewStyle::kRoleCount ? role : 0]);
}

int roleIndexForKey(const QString &key)
{
  const int role = PreviewStyle::roleForType(key);
  return PreviewStyle::roleLabel(role) == key ? role : -1;
}

QString formatTimeDhms(float secs)
{
  if (!std::isfinite(secs) || secs >= float(std::numeric_limits<int>::max()))
    return QStringLiteral("--:--:--");
  if (secs < 0.f)
    secs = 0.f;
  const int days = int(secs / 86400.f);
  secs -= float(days) * 86400.f;
  const int hours = int(secs / 3600.f);
  secs -= float(hours) * 3600.f;
  const int minutes = int(secs / 60.f);
  secs -= float(minutes) * 60.f;
  if (days > 0)
    return QStringLiteral("%1d %2h %3m %4s").arg(days).arg(hours).arg(minutes).arg(int(secs));
  if (hours > 0)
    return QStringLiteral("%1h %2m %3s").arg(hours).arg(minutes).arg(int(secs));
  if (minutes > 0)
    return QStringLiteral("%1m %2s").arg(minutes).arg(int(secs));
  if (secs > 1.f)
    return QStringLiteral("%1s").arg(int(secs));
  return QStringLiteral("%1s").arg(double(secs), 0, 'f', 6);
}

QString formatFilamentLength(double lengthMm)
{
  return QStringLiteral("%1 m").arg(lengthMm / 1000.0, 0, 'f', 2);
}

QString formatFilamentWeight(double grams)
{
  return QStringLiteral("%1 g").arg(grams, 0, 'f', 1);
}

QStringList fileToolColors(const QVariantMap &config)
{
  // Preserve empty slots. A missing middle color must not shift all later IDs.
  QString colors = config.value(QStringLiteral("filament_colour")).toString();
  if (colors.isEmpty())
    colors = config.value(QStringLiteral("extruder_colour")).toString();
  if (colors.isEmpty())
    return {};
  QStringList palette = colors.replace(',', ';').split(';');
  for (QString &color : palette)
    color = color.trimmed().remove('"');
  return palette;
}

bool viewModeUsesUnavailableData(int mode)
{
  Q_UNUSED(mode);
  return false;
}

Slic3r::CustomGCode::Info convertTicksToCustomGcodeInfo(const QList<OWzx::TickCode> &ticks,
                                                        const QVector<float> &layerZs)
{
  Slic3r::CustomGCode::Info info;
  info.gcodes.reserve(static_cast<size_t>(ticks.size()));
  for (const auto &tick : ticks)
  {
    if (tick.tick < 0 || tick.tick >= layerZs.size())
      continue;
    const float printZ = layerZs[tick.tick];
    if (printZ <= 0.f)
      continue;

    Slic3r::CustomGCode::Type type = Slic3r::CustomGCode::Unknown;
    switch (tick.type)
    {
      case OWzx::TickType::PausePrint:  type = Slic3r::CustomGCode::PausePrint;  break;
      case OWzx::TickType::CustomGcode: type = Slic3r::CustomGCode::Custom;      break;
      case OWzx::TickType::Template:    type = Slic3r::CustomGCode::Template;    break;
      case OWzx::TickType::ToolChange:  type = Slic3r::CustomGCode::ToolChange;  break;
      case OWzx::TickType::ColorChange: type = Slic3r::CustomGCode::ColorChange; break;
    }
    if (type == Slic3r::CustomGCode::Unknown)
      continue;

    Slic3r::CustomGCode::Item item;
    item.print_z = static_cast<double>(printZ);
    item.type = type;
    // Upstream CustomGCode::Item::extruder is 1-based for ColorChange and
    // ToolChange (CustomGCode.hpp:42-44, IMSlider.cpp:1567/1617); Qt6 tick
    // storage is 0-based (matching PreviewRenderPackage.cpp readback).
    if (type == Slic3r::CustomGCode::ToolChange || type == Slic3r::CustomGCode::ColorChange)
      item.extruder = qMax(0, tick.extruder) + 1;
    else
      item.extruder = 0;
    item.color = tick.color.toStdString();
    item.extra = tick.extra.toStdString();
    info.gcodes.push_back(item);
  }
  std::sort(info.gcodes.begin(), info.gcodes.end());
  Slic3r::CustomGCode::check_mode_for_custom_gcode_per_print_z(info);
  return info;
}

QVector<OWzx::TickCode> ticksFromCustomGcodeInfo(const Slic3r::CustomGCode::Info &info,
                                                 const QVector<float> &layerZs)
{
  QVector<OWzx::TickCode> ticks;
  if (layerZs.isEmpty() || info.gcodes.empty())
    return ticks;
  ticks.reserve(static_cast<int>(info.gcodes.size()));
  for (const Slic3r::CustomGCode::Item &item : info.gcodes)
  {
    int layerIdx = -1;
    for (int i = 0; i < layerZs.size(); ++i)
    {
      if (PreviewStyle::isSameZ(layerZs[i], float(item.print_z)))
      {
        layerIdx = i;
        break;
      }
    }
    if (layerIdx < 0)
    {
      for (int i = 0; i < layerZs.size(); ++i)
      {
        if (layerZs[i] >= float(item.print_z) - 0.0001f)
        {
          layerIdx = i;
          break;
        }
      }
    }
    if (layerIdx < 0)
      continue;

    OWzx::TickType type = OWzx::TickType::CustomGcode;
    switch (item.type)
    {
      case Slic3r::CustomGCode::ColorChange: type = OWzx::TickType::ColorChange; break;
      case Slic3r::CustomGCode::PausePrint:  type = OWzx::TickType::PausePrint;  break;
      case Slic3r::CustomGCode::Custom:      type = OWzx::TickType::CustomGcode; break;
      case Slic3r::CustomGCode::ToolChange:  type = OWzx::TickType::ToolChange;  break;
      case Slic3r::CustomGCode::Template:    type = OWzx::TickType::Template;    break;
      default: continue;
    }
    OWzx::TickCode tick;
    tick.tick = layerIdx;
    tick.type = type;
    tick.extruder = (type == OWzx::TickType::ToolChange || type == OWzx::TickType::ColorChange)
                        ? qMax(0, int(item.extruder) - 1)
                        : 0;
    tick.color = QString::fromStdString(item.color);
    tick.extra = QString::fromStdString(item.extra);
    ticks.append(tick);
  }
  if (!ticks.isEmpty())
    std::stable_sort(ticks.begin(), ticks.end());
  return ticks;
}

} // namespace

// Keep the package's implicitly shared vector, even for long tool sequences.
// Scrubbing changes only the clipping window in MoveSlider.
class PreviewViewModel::ToolChangeBands final : public QAbstractListModel
{
public:
  explicit ToolChangeBands(PreviewViewModel *preview) : QAbstractListModel(preview), preview_(preview) {}

  enum Role { StartMove = Qt::UserRole, EndMove, ExtruderId, ToolColor };
  QHash<int, QByteArray> roleNames() const override
  {
    return {{StartMove, "startMove"}, {EndMove, "endMove"}, {ExtruderId, "extruderId"}, {ToolColor, "toolColor"}};
  }
  int rowCount(const QModelIndex &parent = {}) const override
  {
    return parent.isValid() ? 0 : int(positions_.size());
  }
  QVariant data(const QModelIndex &index, int role) const override
  {
    const int i = index.row();
    if (i < 0 || i >= positions_.size())
      return {};
    const auto &change = positions_.at(i);
    switch (role)
    {
      case StartMove: return change.moveIndex;
      case EndMove: return i + 1 < positions_.size() ? positions_.at(i + 1).moveIndex : moveCount_;
      case ExtruderId: return change.extruderId;
      case ToolColor: return preview_->extruderColor(change.extruderId);
      default: return {};
    }
  }
  void setPackage(const OWzx::PreviewRenderPackage *pkg)
  {
    beginResetModel();
    positions_ = pkg ? pkg->toolChangePositions : QVector<OWzx::PreviewToolChangePos>{};
    moveCount_ = pkg ? pkg->moveCount : 0;
    endResetModel();
  }
  void refreshColors()
  {
    if (!positions_.isEmpty())
      emit dataChanged(index(0), index(rowCount() - 1), {ToolColor});
  }

private:
  PreviewViewModel *preview_;
  QVector<OWzx::PreviewToolChangePos> positions_;
  int moveCount_ = 0;
};

QAbstractItemModel *PreviewViewModel::toolChangeBands() const
{
  return toolChangeBands_;
}

PreviewViewModel::PreviewViewModel(ProjectService *projectService, SliceService *sliceService, QObject *parent)
    : QObject(parent), projectService_(projectService), sliceService_(sliceService)
{
  m_roleVisibility.fill(true);
  toolChangeBands_ = new ToolChangeBands(this);
  connect(this, &PreviewViewModel::tickMarksChanged, this, &PreviewViewModel::layerRailBandsChanged);
  if (projectService_) {
    connect(projectService_, &ProjectService::activeFilamentColoursChanged, this, [this] {
      if (!configViewModel_)
        refreshConfiguredTools();
    });
  }
  refreshConfiguredTools();

  QSettings settings;
  showGcodeWindow_ = settings.value(QStringLiteral("preview/showGcodeWindow"), true).toBool();
  showTravelMoves_ = settings.value(QStringLiteral("preview/showTravelMoves"), showTravelMoves_).toBool();
  showRetractMoves_ = settings.value(QStringLiteral("preview/showRetractMoves"), showRetractMoves_).toBool();
  showUnretractMoves_ = settings.value(QStringLiteral("preview/showUnretractMoves"), showUnretractMoves_).toBool();
  showWipeMoves_ = settings.value(QStringLiteral("preview/showWipeMoves"), showWipeMoves_).toBool();
  showSeamMarks_ = settings.value(QStringLiteral("preview/showSeamMarks"), showSeamMarks_).toBool();
  showToolChanges_ = settings.value(QStringLiteral("preview/showToolChanges"), showToolChanges_).toBool();

  syncPreferredPackOptionsToService();

  playTimer_ = new QTimer(this);
  applyPlaybackInterval();
  connect(playTimer_, &QTimer::timeout, this, [this]() {
    if (moveCount_ <= 0)
      return;
    const int end = playbackRangeLastPlayable();
    if (currentMove_ >= end)
    {
      playTimer_->stop();
      recolorAndPackSegments(true);
      emit previewGeometryChanged();
      emit playbackChanged();
      return;
    }
    currentMove_ = qMin(currentMove_ + 12, end);
    updateToolPositionData();
    rebuildGcodeLineWindow();
    emit cursorChanged();
    emit gcodeWindowChanged();
  });

  if (sliceService_)
  {
    connect(sliceService_, &SliceService::progressChanged, this, &PreviewViewModel::progressChanged);
    connect(sliceService_, &SliceService::slicingChanged, this, &PreviewViewModel::sliceLifecycleChanged);
    connect(sliceService_, &SliceService::resultChanged, this, [this]() {
      syncPreviewWithActiveResult();
      emitAllPreviewSignals();
    });
    connect(sliceService_, &SliceService::sliceFinished, this, [this](const QString &time) {
      if (sliceService_->slicing())
        return; // Per-plate completion inside a batch, not the selected result.
      if (!time.isEmpty())
      {
        estimatedTime_ = time;
        totalTime_ = displayTotalTime(time, activePackage_.get(), stealthMode_);
      }
      syncPreviewWithActiveResult();
      emitAllPreviewSignals();
    });
    connect(sliceService_, &SliceService::sliceResultCleared, this, [this]() {
      resetPreviewState();
      emitAllPreviewSignals();
    });
    connect(sliceService_, &SliceService::sliceFailed, this, [this](const QString &) {
      resetPreviewState();
      emitAllPreviewSignals();
    });
  }
}

namespace
{
using PreviewCancel = std::shared_ptr<std::atomic_bool>;
using FilePackage = std::shared_ptr<OWzx::PreviewRenderPackage>;

void cancelPreviewTask(PreviewCancel &token)
{
  if (token)
    token->store(true, std::memory_order_release);
  token.reset();
}

// The watcher owns the GUI-thread continuation. Neither a worker nor a
// queued pool task touches a QObject, even while its receiver is closing.
template<class Result, class Work, class Done>
void runPreviewTask(QObject *receiver, Work work, Done done)
{
  auto *watcher = new QFutureWatcher<Result>(receiver);
  QObject::connect(watcher, &QFutureWatcherBase::finished, receiver,
                   [watcher, done = std::move(done)]() mutable {
    watcher->deleteLater();
    Result result;
    try {
      result = watcher->future().takeResult();
    } catch (...) {
      qWarning("[Preview] Background preparation failed");
    }
    done(std::move(result));
  });
  watcher->setFuture(QtConcurrent::run(std::move(work)));
}
} // namespace

void PreviewViewModel::startFileLoad(
    const QString &path, QPointF origin, const PreviewCancel &cancel,
    std::function<void(FilePackage)> done)
{
  const auto version = OWzx::ExportDestination::fileVersion(path);
  auto owner = sliceService_ ? sliceService_->retainOutput(path) : nullptr;
  auto options = currentPackOptions(true, configuredPalette_);
  const bool cold = cancel == coldCancel_;
  auto work = [path, origin, options = std::move(options), cancel, owner = std::move(owner)] {
    QElapsedTimer timer;
    const bool measure = qEnvironmentVariableIsSet("OWZX_RHI_PREVIEW_PERF");
    if (measure)
      timer.start();
    auto pkg = OWzx::PreviewGeometryBuilder::buildFromGCodeFile(path, options, origin, cancel);
    if (measure)
      qInfo("[PREVIEW_FF] parse_ms=%lld cancelled=%d", static_cast<long long>(timer.elapsed()),
            int(cancel->load()));
    if (pkg)
      pkg->outputOwner = owner;
    return pkg;
  };
  auto finish = [this, cold, path, version, cancel, done = std::move(done)](FilePackage pkg) {
    if (cancel->load() || version.size < 0 || !(OWzx::ExportDestination::fileVersion(path) == version))
      pkg.reset();
    if (cold) {
      coldReadRunning_ = false;
      auto next = std::move(nextColdRead_);
      nextColdRead_ = {};
      if (next)
        next();
    }
    done(std::move(pkg));
  };
  auto launch = [this, cold, work = std::move(work), finish = std::move(finish)]() mutable {
    if (cold)
      coldReadRunning_ = true;
    ++gcodeTextParseCount_;
    runPreviewTask<FilePackage>(this, std::move(work), std::move(finish));
  };
  // During a burst of switches let the cancelled read drain before allocating
  // another arena. External requests have their own completion and busy scope.
  if (cold && coldReadRunning_)
    nextColdRead_ = std::move(launch);
  else
    launch();
}

void PreviewViewModel::prepareExternalGcodeAsync(const QString &filePath, ExternalGcodeDone done)
{
  cancelPreviewTask(externalCancel_);
  externalCancel_ = std::make_shared<std::atomic_bool>(false);
  startFileLoad(QFileInfo(filePath).absoluteFilePath(), {}, externalCancel_,
                [this, token = externalCancel_, done = std::move(done)](FilePackage pkg) {
    if (externalCancel_ == token)
      externalCancel_.reset();
    if (done)
      done(std::move(pkg));
  });
}

PreviewViewModel::~PreviewViewModel()
{
  cancelPreviewTask(coldCancel_);
  cancelPreviewTask(externalCancel_);
  cancelPreviewTask(sourceIndexCancelFlag_);
}

void PreviewViewModel::emitAllPreviewSignals()
{
  emit sliceLifecycleChanged();
  emit previewGeometryChanged();
  emit layerRangeChanged();
  emit cursorChanged();
  emit playbackChanged();
  emit statisticsAndLegendChanged();
  emit viewOptionsChanged();
  emit gcodeWindowChanged();
}

const OWzx::PreviewRenderPackage::Segments &PreviewViewModel::activeSegments() const
{
  static const OWzx::PreviewRenderPackage::Segments kEmpty;
  return activePackage_ ? activePackage_->segments : kEmpty;
}

const std::vector<float> &PreviewViewModel::activeMoveAccumulatedTime() const
{
  static const std::vector<float> kEmpty;
  if (!activePackage_)
    return kEmpty;
  // Quiet/silent mode with a parsed silent dataset switches the per-move
  // time table (upstream m_viewer time mode, ViewerImpl set_time_mode).
  if (stealthMode_ && activePackage_->moveAccumulatedTimeStealth.size()
      == activePackage_->moveAccumulatedTime.size())
    return activePackage_->moveAccumulatedTimeStealth;
  return activePackage_->moveAccumulatedTime;
}

QVector<float> PreviewViewModel::activeLayerTimes() const
{
  if (!activePackage_)
    return {};
  if (stealthMode_ && !activePackage_->layerTimesStealth.isEmpty()
      && activePackage_->layerTimesStealth.size() == activePackage_->layerTimes.size())
    return activePackage_->layerTimesStealth;
  return activePackage_->layerTimes;
}

QHash<int, double> PreviewViewModel::activeRoleTimeByIndex() const
{
  if (!activePackage_)
    return {};
  if (stealthMode_ && !activePackage_->roleTimeByIndexStealth.isEmpty())
    return activePackage_->roleTimeByIndexStealth;
  return activePackage_->roleTimeByIndex;
}

int PreviewViewModel::progress() const
{
  return sliceService_ ? sliceService_->progress() : 0;
}

bool PreviewViewModel::slicing() const
{
  return sliceService_ ? sliceService_->slicing() : false;
}

bool PreviewViewModel::isPlaying() const
{
  return playTimer_ && playTimer_->isActive();
}

double PreviewViewModel::playbackSpeed() const
{
  return playbackSpeed_;
}

QString PreviewViewModel::estimatedTime() const
{
  return estimatedTime_;
}

bool PreviewViewModel::previewReady() const
{
  return hasRenderablePreview_ && moveCount_ > 0;
}

QString PreviewViewModel::previewStatusText() const
{
  if (slicing())
    return tr("正在切片，预览将在切片完成后更新");
  if (coldCancel_)
    return tr("正在加载预览");
  if (previewReady())
    return tr("预览已就绪");
  return tr("请先切片或载入 G-code");
}

QString PreviewViewModel::currentLayerLabel() const
{
  if (layerCount_ <= 0)
    return tr("-- / --");
  return tr("%1-%2 / %3")
      .arg(currentLayerMin_ + 1)
      .arg(currentLayerMax_ + 1)
      .arg(layerCount_);
}

QString PreviewViewModel::currentMoveLabel() const
{
  if (moveCount_ <= 0)
    return tr("-- / --");
  return tr("%1 / %2").arg(currentMove_).arg(moveCount_);
}

QString PreviewViewModel::plateSummary() const
{
  if (!sliceService_ || sliceService_->resultPlateIndex() < 0)
    return tr("当前盘");

  const QString label = sliceService_->resultPlateLabel();
  if (!label.isEmpty())
    return label;
  return tr("盘 %1").arg(sliceService_->resultPlateIndex() + 1);
}

QString PreviewViewModel::warningSummary() const
{
  if (!previewReady())
    return previewStatusText();
  if (hasConflict_)
    return conflictMessage();
  if (travelMoveCount_ <= 0)
    return tr("未检测到空驶移动");
  return tr("空驶 %1，挤出 %2").arg(travelMoveCount_).arg(extrudeMoveCount_);
}

QString PreviewViewModel::conflictMessage() const
{
  if (!hasConflict_)
    return {};
  const QString name1 = conflictObjectName1_.isEmpty() ? tr("擦拭塔") : conflictObjectName1_;
  const QString name2 = conflictObjectName2_.isEmpty() ? tr("模型") : conflictObjectName2_;
  // Upstream facts + remediation hint in one string
  // (GLCanvas3D.cpp:12370-12390: "... Please separate the conflicted
  // objects farther (%s <-> %s).").
  return tr("检测到打印冲突：%1 与 %2 在 Z=%3 mm（第 %4 层）处碰撞，请将冲突对象进一步分开")
      .arg(name1, name2)
      .arg(conflictHeightMm_, 0, 'f', 2)
      .arg(qMax(1, conflictLayer_ + 1));
}

void PreviewViewModel::jumpToConflictLayer()
{
  if (!hasConflict_ || layerCount_ <= 0)
    return;
  const int target = qBound(0, conflictLayer_ >= 0 ? conflictLayer_ : 0, layerCount_ - 1);
  setLayerRange(singleLayer_ ? target : 0, target);
}

// Upstream "Jump to" affordance (NotificationManager.cpp:2717-2762): the
// notification callback switches to the Prepare tab and selects the two
// conflicted ModelObjects. OWzx keeps the pure-VM contract: the banner
// button calls this, the signal carries both names (name1 stays empty for
// the wipe-tower case), and the page shell owns the tab switch + selection
// resolution.
void PreviewViewModel::locateConflict()
{
  if (!hasConflict_)
    return;
  emit conflictLocateRequested(conflictObjectName1_, conflictObjectName2_);
}

QString PreviewViewModel::currentTime() const
{
  return timeAtMove(currentMove_);
}

QString PreviewViewModel::timeAtMove(int moveIndex) const
{
  const auto &acc = activeMoveAccumulatedTime();
  if (acc.empty() || moveIndex < 0)
    return QStringLiteral("0s");
  if (moveIndex == 0)
  {
    const double pause0 = activePackage_ ? activePackage_->eventSecondsAt(0, stealthMode_) : 0.0;
    if (pause0 <= 0.0)
      return QStringLiteral("0s");
    const bool estimateSilent = externalGcodeReadOnly_ && stealthMode_ && activePackage_->stealthTimeSecs <= 0.f;
    return formatTime(float(estimateSilent ? pause0 * 1.4 : pause0));
  }
  // The whole-job end cursor is one past the visible moves. Processor
  // statistics also include time without a corresponding drawable move.
  if (moveCount_ > 0 && moveIndex >= moveCount_ && !totalTime_.isEmpty()
      && !totalTime_.contains(QStringLiteral("--")))
    return totalTime_;
  const int idx = qMin(moveIndex, int(acc.size()) - 1);
  const bool estimateSilent = externalGcodeReadOnly_ && stealthMode_ && activePackage_->stealthTimeSecs <= 0.f;
  const double elapsed = acc[idx] + activePackage_->eventSecondsAt(idx, stealthMode_);
  return formatTime(float(estimateSilent ? elapsed * 1.4 : elapsed));
}

QStringList PreviewViewModel::viewModes() const
{
  return {
      QStringLiteral("Line Type"),
      QStringLiteral("Filament"),
      QStringLiteral("Speed"),
      QStringLiteral("Layer Height"),
      QStringLiteral("Line Width"),
      QStringLiteral("Flow"),
      QStringLiteral("Layer Time"),
      QStringLiteral("Layer Time (log)"),
      QStringLiteral("Fan Speed"),
      QStringLiteral("Temperature"),
      QStringLiteral("Summary"),
      QStringLiteral("Actual Speed"),
      QStringLiteral("Acceleration"),
      QStringLiteral("Jerk"),
      QStringLiteral("Actual Flow"),
      QStringLiteral("Pressure Advance")};
}

bool PreviewViewModel::currentViewModeAvailable() const
{
  return viewModeAvailable(viewModeIndex_);
}

QString PreviewViewModel::currentViewModeStatus() const
{
  return viewModeStatusText(viewModeIndex_);
}

bool PreviewViewModel::roleVisibilityAvailable() const
{
  return viewModeIndex_ == VT_LineType;
}

bool PreviewViewModel::extruderVisibilityAvailable() const
{
  return viewModeIndex_ == VT_Filament;
}

bool PreviewViewModel::moveVisibilityAvailable() const
{
  return viewModeIndex_ == VT_LineType;
}

bool PreviewViewModel::travelVisibilityAvailable() const
{
  return viewModeIndex_ == VT_LineType || viewModeIndex_ == VT_Speed;
}

bool PreviewViewModel::viewModeAvailable(int index) const
{
  if (index < 0 || index >= viewModes().size())
    return false;
  return !viewModeUsesUnavailableData(index);
}

QString PreviewViewModel::viewModeStatusText(int index) const
{
  const QStringList modes = viewModes();
  if (index < 0 || index >= modes.size())
    return tr("View mode unavailable");
  if (!viewModeUsesUnavailableData(index))
    return {};
  return tr("%1 data is not available in the current Preview payload").arg(modes.at(index));
}

OWzx::PreviewPackOptions PreviewViewModel::currentPackOptions(bool fullColor, const QStringList &palette) const
{
  OWzx::PreviewPackOptions opt;
  opt.viewMode = viewModeIndex_;
  opt.showTravelMoves = showTravelMoves_;
  opt.showRetractMoves = showRetractMoves_;
  opt.showUnretractMoves = showUnretractMoves_;
  opt.showWipeMoves = showWipeMoves_;
  opt.showSeamMarks = showSeamMarks_;
  opt.showToolChanges = showToolChanges_;
  opt.topLayerOnly = m_topLayerOnly;
  opt.dimPreviousLayers = m_dimPreviousLayers;
  opt.stealthTime = stealthMode_;
  opt.fullColor = fullColor;
  opt.currentMove = currentMove_;
  opt.currentTopLayer = hasToolPosition_ ? toolLayer_ : currentLayerMax_;
  opt.configuredExtruderColors = palette;
  opt.extruderVisibility = m_extruderVisibility;
  return opt;
}

void PreviewViewModel::syncPreferredPackOptionsToService()
{
  if (sliceService_)
    sliceService_->setPreferredPreviewPackOptions(currentPackOptions(true, configuredPalette_));
}

bool PreviewViewModel::packageIsPreviewable(const std::shared_ptr<const OWzx::PreviewRenderPackage> &pkg) const
{
  if (!pkg || pkg->segments.empty() || pkg->moveCount <= 0)
    return false;
  // Match applyPreviewPackage after resetPreviewState has cleared the
  // old file's tool filters. Travel-only documents need travel visible.
  auto options = currentPackOptions(true, configuredPalette_);
  options.extruderVisibility.clear();
  if (!pkg->extrudeMoveCount && pkg->travelMoveCount > 0)
    options.showTravelMoves = true;
  return OWzx::PreviewGeometryBuilder::hasAnyVisibleSegment(pkg->segments, options);
}

std::shared_ptr<OWzx::PreviewRenderPackage> PreviewViewModel::buildFilePackage(
    const QString &path, QPointF plateOrigin) const
{
  auto owner = sliceService_ ? sliceService_->retainOutput(path) : nullptr;
  auto pkg = OWzx::PreviewGeometryBuilder::buildFromGCodeFile(path, currentPackOptions(true, configuredPalette_), plateOrigin);
  if (pkg)
    pkg->outputOwner = std::move(owner);
  return pkg;
}

std::shared_ptr<const OWzx::PreviewRenderPackage> PreviewViewModel::prepareExternalGcode(const QString &filePath)
{
  const QFileInfo info(filePath);
  if (!info.exists() || !info.isFile())
    return nullptr;
  ++gcodeTextParseCount_;
  auto pkg = buildFilePackage(info.absoluteFilePath());
  if (!pkg)
    return nullptr;
  qInfo("[PreviewViewModel] prepared external file=%s bytes=%lld layers=%d moves=%d",
        info.absoluteFilePath().toUtf8().constData(), static_cast<long long>(info.size()),
        pkg->layerCount, int(pkg->segments.size()));
  return pkg;
}

bool PreviewViewModel::applyPreparedExternalGcode(
    const std::shared_ptr<const OWzx::PreviewRenderPackage> &pkg, const QString &filePath)
{
  if (!pkg || (!pkg->sourceGcodePath.isEmpty() && pkg->sourceGcodePath != QFileInfo(filePath).absoluteFilePath()))
    return false;
  const bool ready = applyPreviewPackage(pkg, pkg->sourceIndex, {}, true);
  if (!ready)
    return false;
  emitAllPreviewSignals();
  return true;
}

bool PreviewViewModel::loadGCodeForPreview(const QString &filePath)
{
  const QFileInfo info(filePath);
  if (!info.exists() || !info.isFile())
  {
    resetPreviewState();
    emitAllPreviewSignals();
    return false;
  }

  const QString absPath = info.absoluteFilePath();
  ++gcodeTextParseCount_;
  // Opt-in parse timing (same OWZX_RHI_PREVIEW_PERF gate as the renderer
  // pass diagnostics): separates G-code parse from first presented frame.
  static const bool perfDiag = qEnvironmentVariableIsSet("OWZX_RHI_PREVIEW_PERF");
  QElapsedTimer parseTimer;
  if (perfDiag)
    parseTimer.start();
  auto pkg = buildFilePackage(absPath);
  if (perfDiag)
    qInfo("[PREVIEW_FF] parse_ms=%lld", static_cast<long long>(parseTimer.elapsed()));
  if (!pkg)
  {
    resetPreviewState();
    emitAllPreviewSignals();
    return false;
  }

  applyPreviewPackage(pkg, pkg->sourceIndex, {}, true);
  qInfo("[PreviewViewModel] payload file=%s bytes=%lld layers=%d moves=%d segments=%d travelVisible=%d",
        absPath.toUtf8().constData(),
        static_cast<long long>(info.size()),
        layerCount_,
        moveCount_,
        int(pkg->segments.size()),
        showTravelMoves_ ? 1 : 0);
  emitAllPreviewSignals();
  return hasRenderablePreview_;
}

bool PreviewViewModel::loadFromProcessorResult(const Slic3r::GCodeProcessorResult &result,
                                               const QString &gcodePath)
{
  const QString preservedTime = sliceService_ && !gcodePath.isEmpty() && gcodePath == sliceService_->outputPath()
      ? sliceService_->estimatedTimeLabel() : QStringLiteral("--:--:--");
  auto pkg = OWzx::PreviewGeometryBuilder::buildFromProcessorResult(
      result, gcodePath, currentPackOptions(true, configuredPalette_));
  if (!pkg)
  {
    resetPreviewState();
    return false;
  }

  if (sliceService_)
    pkg->outputOwner = sliceService_->retainOutput(gcodePath);
  if (sliceService_ && !gcodePath.isEmpty() && gcodePath == sliceService_->outputPath()) {
    const int plate = sliceService_->resultPlateIndex();
    pkg->plateResultKey = projectService_ ? projectService_->platePrintIndex(plate) : plate;
    pkg->resultId = sliceService_->plateResultId(plate);
  }
  externalGcodeReadOnly_ = false;
  const bool ready = applyPreviewPackage(pkg, {}, preservedTime);
  qInfo("[PreviewViewModel] payload direct moves=%zu layers=%d segments=%zu travelVisible=%d",
        result.moves.size(),
        layerCount_,
        pkg->segments.size(),
        showTravelMoves_ ? 1 : 0);
  return ready;
}

void PreviewViewModel::syncPreviewWithActiveResult()
{
  const QString activePath = sliceService_ ? sliceService_->outputPath() : QString{};
  if (activePath.isEmpty())
  {
    resetPreviewState();
    return;
  }

  if (sliceService_->slicing())
    return; // A batch publishes each job, then activates the selected plate.
  const int plateIdx = sliceService_->resultPlateIndex();
  const int plateKey = projectService_ && plateIdx >= 0
      ? projectService_->platePrintIndex(plateIdx) : plateIdx;
  const quint64 resultId = sliceService_->plateResultId(plateIdx);
  const auto info = sliceService_->plateSliceInfo(plateIdx);
  const auto version = OWzx::ExportDestination::fileVersion(activePath);
  const bool changed = info && !(version == info->outputVersion);
  // A user-supplied file may have been edited while another plate was
  // active. Show its current contents read-only, without inheriting the
  // validated job's estimates, editable events, cache key or result ID.
  if (changed && (version.size <= 0 ||
                  sliceService_->plateResultSource(plateIdx) != int(SliceService::ResultSource::PreviousGCode))) {
    resetPreviewState();
    return;
  }
  // A replacement during a pending read invalidates that activation. A
  // duplicate signal cannot turn a rejected read into an external preview.
  if (resultId && coldResultId_ == resultId && (coldCancel_ || changed))
    return;
  if (!changed && activePackage_ && activePackage_->plateResultKey == plateKey
      && activePackage_->resultId == resultId && activePath == activePackage_->sourceGcodePath)
    return;

  // Only the explicit diagnostic override disables worker-built packages.
  if (const auto processor = sliceService_->activeProcessorResult(); !changed && processor)
  {
    sliceService_->releaseProcessorResult();
    estimatedTime_ = sliceService_->estimatedTimeLabel();
    loadFromProcessorResult(*processor, activePath);
    return;
  }

  const auto time = sliceService_->estimatedTimeLabel();
  const auto estimate = time.isEmpty() ? QStringLiteral("--:--:--") : time;
  const auto cached = sliceService_->cachedPreviewPackage(activePath);
  if (!changed && cached.package && cached.package->resultId == resultId
      && cached.package->plateResultKey == plateKey)
  {
    applyPreviewPackage(cached.package, cached.sourceIndex, estimate);
    return;
  }

  // Remove the outgoing plate immediately. A cold parse must not keep
  // displaying or allowing edits to it while the active result has changed.
  resetPreviewState();
  if (!resultId || !sliceService_ || sliceService_->slicing()
      || sliceService_->plateResultId(sliceService_->resultPlateIndex()) != resultId)
    return;
  QPointF origin;
  if (projectService_ && plateIdx >= 0) {
    const auto point = projectService_->plateOrigin(plateIdx);
    origin = QPointF(point.x(), point.y());
  }
  coldResultId_ = resultId;
  coldCancel_ = std::make_shared<std::atomic_bool>(false);
  const QPointer<SliceService> service(sliceService_);
  const QPointer<ProjectService> project(projectService_);
  startFileLoad(activePath, origin, coldCancel_,
                [this, token = coldCancel_, service, project, activePath, plateKey, resultId,
                 origin, estimate, version, changed](FilePackage pkg) {
    if (token != coldCancel_)
      return;
    coldCancel_.reset();
    const int plate = service ? service->resultPlateIndex() : -1;
    if (!pkg || !service || service->slicing() || service->outputPath() != activePath
        || service->plateResultId(plate) != resultId
        || (project && plate >= 0 ? project->platePrintIndex(plate) : plate) != plateKey
        || !(OWzx::ExportDestination::fileVersion(activePath) == version)) {
      emit sliceLifecycleChanged();
      return;
    }
    if (project && plate >= 0) {
      const auto point = project->plateOrigin(plate);
      if (origin != QPointF(point.x(), point.y())) {
        emit sliceLifecycleChanged();
        return;
      }
    }
    if (changed) {
      applyPreviewPackage(pkg, pkg->sourceIndex, {}, true);
    } else {
      pkg->plateResultKey = plateKey;
      pkg->resultId = resultId;
      service->cachePreviewPackage(activePath, plateKey, pkg);
      applyPreviewPackage(pkg, pkg->sourceIndex, estimate);
    }
    emitAllPreviewSignals();
  });
}

bool PreviewViewModel::applyPreviewPackage(
    const std::shared_ptr<const OWzx::PreviewRenderPackage> &pkg,
    const std::shared_ptr<const OWzx::PreviewSourceIndex> &cachedSourceIndex,
    const QString &overrideEstimatedTime, bool external)
{
  ++previewPackageApplyCount_;
  const bool hadTicks = !tickMarks_.isEmpty();
  resetPreviewState(bool(pkg));
  if (!pkg)
    return false;

  if (!configViewModel_)
    refreshConfiguredTools();
  externalGcodeReadOnly_ = external;
  if (external && !pkg->extrudeMoveCount && pkg->travelMoveCount > 0)
    showTravelMoves_ = true;
  activePackage_ = pkg;
  activeSourceIndex_ = cachedSourceIndex ? cachedSourceIndex : pkg->sourceIndex;
  if (external && activeSourceIndex_)
    externalPalette_ = fileToolColors(activeSourceIndex_->fullConfig);

  estimatedTime_ = overrideEstimatedTime.isEmpty() ? QStringLiteral("--:--:--") : overrideEstimatedTime;
  if (pkg->normalTimeSecs > 0.f && estimatedTime_.contains(QStringLiteral("--")))
    estimatedTime_ = formatTime(pkg->normalTimeSecs);
  totalTime_ = displayTotalTime(estimatedTime_, pkg.get(), stealthMode_);

  layerCount_ = pkg->layerCount;
  moveCount_ = pkg->moveCount;
  currentLayerMin_ = 0;
  currentLayerMax_ = qMax(0, layerCount_ - 1);
  currentMove_ = moveCount_;
  extrudeMoveCount_ = pkg->extrudeMoveCount;
  travelMoveCount_ = pkg->travelMoveCount;
  toolChangeCount_ = pkg->toolChangeCount;
  avgSpeed_ = pkg->avgSpeed;
  filamentUsed_ = pkg->filamentUsed;
  filamentWeight_ = pkg->filamentWeight;
  estimatedCost_ = pkg->estimatedCost;
  // Upstream GUI_Preview.cpp:567-572: in editor mode, hydrate layer-rail ticks
  // from model->plates_custom_gcodes[plate] (which preserves ToolChange,
  // ColorChange hex colors, Template vs Custom distinction, and extra text);
  // fall back to GCodeProcessorResult ticks for external read-only G-code.
  bool hydratedFromModel = false;
  if (!externalGcodeReadOnly_ && projectService_)
  {
    if (const Slic3r::Model *model = projectService_->rawModel())
    {
      const int plate = pkg->plateResultKey < 0 ? projectService_->currentPlateIndex()
          : projectService_->plateIndexForPrintIndex(pkg->plateResultKey);
      if (const auto it = model->plates_custom_gcodes.find(plate);
          it != model->plates_custom_gcodes.end())
      {
        tickMarks_ = ticksFromCustomGcodeInfo(it->second, pkg->layerZs);
        hydratedFromModel = true;
      }
    }
  }
  if (!hydratedFromModel)
    tickMarks_ = pkg->tickMarks;
  hasConflict_ = pkg->conflictInfo.valid;
  conflictObjectName1_ = pkg->conflictInfo.objName1;
  conflictObjectName2_ = pkg->conflictInfo.objName2;
  conflictHeightMm_ = double(pkg->conflictInfo.heightMm);
  conflictLayer_ = pkg->conflictInfo.layer;
  // Upstream GCodeViewer.cpp:1688 m_contained_in_bed -- computed off-thread
  // in the package builder (empty bed shape keeps the default true).
  toolpathsContainedInBed_ = pkg->toolpathsContainedInBed;

  buildRoleTimeBreakdown(pkg->roleTimeAccum);
  updateToolPositionData();
  rebuildGcodeLineWindow();

  const auto opt = currentPackOptions(true, previewExtruderColors());
  hasRenderablePreview_ = !pkg->segments.empty()
      && OWzx::PreviewGeometryBuilder::hasAnyVisibleSegment(pkg->segments, opt);
  m_lastPackFullColor = true;
  gcv1Dirty_ = true;
  gcodePreviewData_.clear();

  if (!hasRenderablePreview_)
  {
    legendItems_.clear();
    m_lastViewState = {};
    if (m_sceneRenderStore)
      m_sceneRenderStore->clearPreviewSnapshot();
  }
  else
  {
    float minV = FLT_MAX;
    float maxV = -FLT_MAX;
    if (!pkg->prepackedOutput.gcv1Data.isEmpty()
        && opt.matchesStaticRestOptions(pkg->prepackedOptions))
    {
      gcodePreviewData_ = pkg->prepackedOutput.gcv1Data;
      gcv1Dirty_ = false;
      minV = pkg->prepackedOutput.minValue;
      maxV = pkg->prepackedOutput.maxValue;
    }
    else
    {
      const auto range = OWzx::PreviewGeometryBuilder::computeValueRange(*pkg, opt);
      minV = range.first;
      maxV = range.second;
    }
    refreshLegend(viewModeIndex_, minV, maxV);
    m_lastViewState = buildPreviewViewState(true, minV, maxV);
    if (m_sceneRenderStore)
      m_sceneRenderStore->publishPreviewSnapshot(activePackage_, m_lastViewState, gcodePreviewData_);
  }

  // Launch off-thread source-line indexing if the cached package does not yet
  // carry a scanned source index. Once finished, the index is attached back to
  // PlatePreviewCache so subsequent plate switches perform zero file I/O.
  if (!activeSourceIndex_ && !pkg->sourceGcodePath.isEmpty())
    startAsyncSourceIndex(pkg);

  // Even two unticked plates may have different base tools and layer spans.
  toolChangeBands_->setPackage(pkg.get());
  emit layerTimesChanged();
  emit extruderRowsChanged();
  if (hadTicks || !tickMarks_.isEmpty())
    emit tickMarksChanged();
  else
    emit layerRailBandsChanged();

  return hasRenderablePreview_;
}

void PreviewViewModel::startAsyncSourceIndex(const std::shared_ptr<const OWzx::PreviewRenderPackage> &pkg)
{
  cancelPreviewTask(sourceIndexCancelFlag_);
  sourceIndexCancelFlag_ = std::make_shared<std::atomic_bool>(false);
  const auto &path = pkg->sourceGcodePath;
  const auto version = OWzx::ExportDestination::fileVersion(path);
  const QPointer<SliceService> service(sliceService_);
  const std::weak_ptr<const OWzx::PreviewRenderPackage> package = pkg;
  using Index = std::shared_ptr<const OWzx::PreviewSourceIndex>;
  // The implicitly shared line map and file lease outlive eviction. No copy
  // of the per-move map or reference to all the segments is needed here.
  runPreviewTask<Index>(this,
      [path, owner = pkg->outputOwner, lines = pkg->directMoveLineIndex,
       token = sourceIndexCancelFlag_] {
        return OWzx::PreviewGeometryBuilder::buildSourceIndex(path, lines, token);
      },
      [this, service, package, version, token = sourceIndexCancelFlag_](Index index) {
        if (token != sourceIndexCancelFlag_)
          return;
        sourceIndexCancelFlag_.reset();
        const auto scanned = package.lock();
        if (!index || !scanned || activePackage_ != scanned
            || !(OWzx::ExportDestination::fileVersion(scanned->sourceGcodePath) == version))
          return;
        if (service)
          service->cachePreviewSourceIndex(scanned, index);
        activeSourceIndex_ = std::move(index);
        rebuildGcodeLineWindow();
        if (viewModeIndex_ == VT_Filament || viewModeIndex_ == VT_Tool)
          buildLegendItems(viewModeIndex_, 0.f, 0.f);
        emit gcodeWindowChanged();
        emit statisticsAndLegendChanged();
      });
}

void PreviewViewModel::setLayerRange(int minLayer, int maxLayer)
{
  if (layerCount_ <= 0)
    return;
  const int lo = qBound(0, minLayer, layerCount_ - 1);
  const int hi = singleLayer_ ? lo : qBound(lo, maxLayer, layerCount_ - 1);
  if (lo == currentLayerMin_ && hi == currentLayerMax_)
    return;
  const bool wasScrubbed = currentMove_ < moveCount_;
  const int prevTopLayer = hasToolPosition_ ? toolLayer_ : currentLayerMax_;
  // Upstream keep_min (update_moves_slider): a cursor parked exactly at the
  // range start stays at the start after the range change; every other
  // cursor (including the parked-at-end state) lands on the new range end.
  const bool wasAtRangeMin = wasScrubbed && currentMove_ <= playbackRangeStart();
  currentLayerMin_ = lo;
  currentLayerMax_ = hi;
  const int snapped = wasAtRangeMin ? playbackRangeStart() : playbackRangeLastPlayable();
  if (snapped != currentMove_)
  {
    currentMove_ = snapped;
    updateToolPositionData();
  }
  rebuildGcodeLineWindow();
  const bool isScrubbed = currentMove_ < moveCount_;
  const int newTopLayer = hasToolPosition_ ? toolLayer_ : currentLayerMax_;
  bool repacked = false;
  if (m_topLayerOnly && !activeSegments().empty()
      && (wasScrubbed != isScrubbed || (isScrubbed && newTopLayer != prevTopLayer)))
  {
    recolorAndPackSegments();
    repacked = true;
  }
  emit layerRangeChanged();
  emit cursorChanged();
  emit gcodeWindowChanged();
  if (repacked)
    emit previewGeometryChanged();
}

void PreviewViewModel::setTopLayerOnly(bool on)
{
  if (m_topLayerOnly == on)
    return;
  m_topLayerOnly = on;
  syncPreferredPackOptionsToService();
  recolorAndPackSegments();
  emit viewOptionsChanged();
  emit previewGeometryChanged();
}

void PreviewViewModel::setDimPreviousLayers(bool on)
{
  if (m_dimPreviousLayers == on)
    return;
  m_dimPreviousLayers = on;
  syncPreferredPackOptionsToService();
  recolorAndPackSegments();
  emit viewOptionsChanged();
  emit previewGeometryChanged();
}

QString PreviewViewModel::fullConfigValue(const QString &key) const
{
  return activeSourceIndex_ ? activeSourceIndex_->fullConfig.value(key).toString() : QString{};
}

QVariantMap PreviewViewModel::fullConfig() const
{
  return activeSourceIndex_ ? activeSourceIndex_->fullConfig : QVariantMap{};
}

void PreviewViewModel::setSingleLayer(bool enabled)
{
  if (singleLayer_ == enabled)
    return;
  singleLayer_ = enabled;
  if (singleLayer_)
  {
    const int anchor = hasToolPosition_ ? toolLayer_ : currentLayerMax_;
    setLayerRange(anchor, anchor);
  }
  else
  {
    setLayerRange(0, layerCount_ - 1);
  }
  emit layerRangeChanged();
}

void PreviewViewModel::wheelLayer(int delta, bool accelerated, bool lowerHandle)
{
  if (layerCount_ <= 0 || delta == 0)
    return;
  const int step = delta * (accelerated ? 5 : 1);
  if (singleLayer_)
  {
    setLayerRange(currentLayerMax_ + step, currentLayerMax_ + step);
    return;
  }
  if (lowerHandle)
    setLayerRange(currentLayerMin_ + step, currentLayerMax_);
  else
    setLayerRange(currentLayerMin_, currentLayerMax_ + step);
}

void PreviewViewModel::jumpToLayer(int oneIndexedLayer)
{
  if (layerCount_ <= 0)
    return;
  const int zeroBased = qBound(0, oneIndexedLayer - 1, layerCount_ - 1);
  setLayerRange(zeroBased, zeroBased);
}

void PreviewViewModel::moveLayerRange(int delta)
{
  if (layerCount_ <= 0)
    return;
  const int span = currentLayerMax_ - currentLayerMin_;
  int newMin = currentLayerMin_ + delta;
  int newMax = currentLayerMax_ + delta;
  if (newMin < 0)
  {
    newMin = 0;
    newMax = qMin(span, layerCount_ - 1);
  }
  if (newMax >= layerCount_)
  {
    newMax = layerCount_ - 1;
    newMin = qMax(0, newMax - span);
  }
  setLayerRange(newMin, newMax);
}

void PreviewViewModel::setCurrentMove(int move)
{
  const int clamped = qBound(playbackRangeStart(), move, playbackRangeLastPlayable());
  if (clamped == currentMove_)
    return;
  const bool wasScrubbed = currentMove_ < moveCount_;
  const int prevTopLayer = hasToolPosition_ ? toolLayer_ : currentLayerMax_;
  currentMove_ = clamped;
  updateToolPositionData();
  rebuildGcodeLineWindow();
  const bool isScrubbed = currentMove_ < moveCount_;
  const int newTopLayer = hasToolPosition_ ? toolLayer_ : currentLayerMax_;
  bool repacked = false;
  if (m_topLayerOnly && !m_suppressTopLayerRecolor
      && (wasScrubbed != isScrubbed || (isScrubbed && newTopLayer != prevTopLayer)))
  {
    recolorAndPackSegments();
    repacked = true;
  }
  emit cursorChanged();
  emit gcodeWindowChanged();
  if (repacked)
    emit previewGeometryChanged();
}

bool PreviewViewModel::seekGcodeMove(int line, int move)
{
  const auto &segments = activeSegments();
  if (line <= 0 || move < 0 || size_t(move) >= segments.size()
      || segments[move].gcodeLine != line || move < playbackRangeStart()
      || move > playbackRangeLastPlayable())
    return false;
  if (isPlaying())
    pauseAnimation();
  setCurrentMove(move);
  return true;
}

void PreviewViewModel::stepCurrentMove(int delta)
{
  if (delta == 0)
    return;
  setCurrentMove(currentMove_ + delta);
}

void PreviewViewModel::updateToolPositionData()
{
  const auto &segments = activeSegments();
  if (segments.empty() || currentMove_ < 0)
  {
    hasToolPosition_ = false;
    return;
  }

  int idx = qMin(currentMove_, static_cast<int>(segments.size()) - 1);
  const int lastPrinting = activePackage_ ? activePackage_->lastPrintingMoveIndex : -1;
  if (currentMove_ >= moveCount_ && lastPrinting >= 0)
    idx = qMin(lastPrinting, static_cast<int>(segments.size()) - 1);
  const auto &seg = segments[idx];

  hasToolPosition_ = true;
  toolX_ = seg.x2;
  toolY_ = seg.y2;
  toolZ_ = seg.z2;
  toolFeedrate_ = seg.feedrate; // mm/s (upstream vertex.feedrate)
  toolFanSpeed_ = seg.fan_speed;
  toolTemperature_ = seg.temperature;
  toolWidth_ = seg.width;
  toolAcceleration_ = seg.acceleration;
  toolExtruderId_ = seg.extruder_id;
  toolLayer_ = seg.layer;
  toolMoveIndex_ = seg.move;
  toolIsExtrusion_ = !seg.isTravel;
  {
    // Layer time follows the ACTIVE time mode (upstream
    // v.layer_duration refresh on set_time_mode).
    const QVector<float> times = activeLayerTimes();
    toolLayerTime_ = times.isEmpty() ? 0.f : times.at(qBound(0, seg.layer, int(times.size()) - 1));
  }

  toolKind_ = seg.kind;
  toolTypeText_ = moveTypeToString(seg.kind);
  const bool isExtrusion = seg.kind == KindExtrude;
  const bool isTravel = seg.kind == KindTravel;
  const bool isWipe = seg.kind == KindWipe;
  toolLineTypeText_ = isExtrusion ? moveRoleToString(seg.role) : QStringLiteral("N/A");
  toolHeight_ = seg.height;
  toolFlowRate_ = seg.volumetric_rate;
  toolJerk_ = seg.jerk;
  toolPressureAdvance_ = seg.pressure_advance;

  toolLength_ = -1.0;
  int runFirst = idx;
  int runLast = idx;
  if (idx > 0 && (isExtrusion || isTravel || isWipe))
  {
    const int lineId = seg.gcodeLine;
    if (lineId >= 0)
    {
      while (runFirst > 0 && segments[runFirst - 1].gcodeLine == lineId)
        --runFirst;
      while (runLast + 1 < static_cast<int>(segments.size()) && segments[runLast + 1].gcodeLine == lineId)
        ++runLast;
    }
    double length = 0.0;
    for (int i = qMax(runFirst, 1); i <= runLast; ++i)
    {
      const auto &prev = segments[i - 1];
      const auto &curr = segments[i];
      const double dx = double(curr.x2) - double(prev.x2);
      const double dy = double(curr.y2) - double(prev.y2);
      const double dz = double(curr.z2) - double(prev.z2);
      length += std::sqrt(dx * dx + dy * dy + dz * dz);
    }
    toolLength_ = length;
  }

  const auto &acc = activeMoveAccumulatedTime();
  const int accSize = static_cast<int>(acc.size());
  double cumulative = 0.0;
  double moveDuration = 0.0;
  if (accSize > 0)
  {
    const int accIdx = qMin(idx, accSize - 1);
    cumulative = acc[accIdx];
    moveDuration = (idx > 0 && idx - 1 < accSize) ? cumulative - acc[idx - 1] : cumulative;
    if (moveDuration < 0.0)
      moveDuration = 0.0;
  }
  if (activePackage_)
  {
    const bool estimateSilent = externalGcodeReadOnly_ && stealthMode_ && activePackage_->stealthTimeSecs <= 0.f;
    cumulative += activePackage_->eventSecondsAt(idx, stealthMode_);
    if (estimateSilent)
      cumulative *= 1.4;
  }
  toolEstimatedTime_ = formatTimeDhms(float(cumulative));
  toolMoveTimeSecs_ = moveDuration;

  const QString naText = QStringLiteral("N/A");
  QString detail;
  switch (viewModeIndex_)
  {
    case VT_LineType:
      detail = isExtrusion ? toolLineTypeText_ : toolTypeText_;
      break;
    case VT_Height:
      detail = tr("Height: ") + (isExtrusion ? QString::number(seg.height, 'f', 2) : naText);
      break;
    case VT_Width:
      detail = tr("Width: ") + (isExtrusion ? QString::number(seg.width, 'f', 2) : naText);
      break;
    case VT_Flow:
      detail = tr("Flow: ") + (isExtrusion ? QString::number(seg.volumetric_rate, 'f', 2) : naText);
      break;
    case VT_FanSpeed:
      detail = tr("Fan: ") + QString::number(seg.fan_speed, 'f', 0);
      break;
    case VT_Temperature:
      detail = tr("Temperature: ") + QString::number(seg.temperature, 'f', 0);
      break;
    case VT_LayerTime:
    case VT_LayerTimeLog:
      detail = tr("Layer Time: ") + QString::number(toolLayerTime_, 'f', 1);
      break;
    case VT_Tool:
      detail = tr("Tool: ") + QString::number(seg.extruder_id + 1);
      break;
    case VT_Filament:
      detail = tr("Color: ") + QString::number(seg.extruder_id + 1);
      break;
    case VT_Acceleration:
      detail = tr("Acceleration: ") + QString::number(seg.acceleration, 'f', 0);
      break;
    case VT_Jerk:
      detail = tr("Jerk: ") + QString::number(seg.jerk, 'f', 1);
      break;
    case VT_PressureAdvance:
      detail = tr("PA: ") + QString::number(seg.pressure_advance, 'f', 4);
      break;
    default:
      break;
  }
  toolDetailText_ = detail;

  toolActualSpeedExist_ = isExtrusion || isTravel || isWipe;
  toolActualSpeedProfile_.clear();
  const float actualSpeedMin = activePackage_ ? activePackage_->actualSpeedMin : std::numeric_limits<float>::max();
  const float actualSpeedMax = activePackage_ ? activePackage_->actualSpeedMax : 0.f;
  // Segment speeds are already mm/s (upstream actual_feedrate).
  toolActualSpeedYMin_ = actualSpeedMin <= actualSpeedMax ? double(actualSpeedMin) : 0.0;
  toolActualSpeedYMax_ = double(actualSpeedMax);

  if (toolActualSpeedExist_)
  {
    int endId = runLast;
    if (endId > runFirst && segments[endId].kind == KindSeam)
      --endId;

    struct ProfilePoint
    {
      float pos;
      float speed;
      bool internal;
    };
    std::vector<ProfilePoint> data;
    float totalLen = 0.f;
    for (int i = runFirst; i <= endId; ++i)
    {
      const auto &v = segments[i];
      float len = 0.f;
      if (i > runFirst)
      {
        const auto &prev = segments[i - 1];
        const float dx = v.x2 - prev.x2;
        const float dy = v.y2 - prev.y2;
        const float dz = v.z2 - prev.z2;
        len = std::sqrt(dx * dx + dy * dy + dz * dz);
      }
      totalLen += len;
      if (i == runFirst || len > 1e-6f)
      {
        float duration = 0.f;
        if (accSize > 0)
        {
          const int ai = qMin(i, accSize - 1);
          duration = (i > 0 && i - 1 < accSize) ? acc[ai] - acc[i - 1] : acc[ai];
        }
        data.push_back({totalLen, v.actual_speed, duration <= 0.f});
      }
    }

    auto sameSpeed = [](float a, float b) {
      return int(std::round(a * 10.f)) == int(std::round(b * 10.f));
    };
    std::vector<ProfilePoint> compressed;
    if (!data.empty())
    {
      compressed.push_back(data[0]);
      for (int i = 1; i < static_cast<int>(data.size()); ++i)
      {
        const bool sameAsPrev = sameSpeed(data[i].speed, data[i - 1].speed);
        const bool sameAsNext = (i + 1 < static_cast<int>(data.size()))
            && sameSpeed(data[i].speed, data[i + 1].speed);
        if (!sameAsPrev)
        {
          if (!sameSpeed(compressed.back().speed, data[i - 1].speed))
            compressed.push_back(data[i - 1]);
          compressed.push_back(data[i]);
        }
        else if (!sameAsNext)
        {
          compressed.push_back(data[i]);
        }
      }
      if (compressed.back().pos != data.back().pos)
        compressed.push_back(data.back());
    }

    toolActualSpeedProfile_.reserve(static_cast<qsizetype>(compressed.size()));
    for (const ProfilePoint &p : compressed)
    {
      QVariantMap row;
      row.insert(QStringLiteral("pos"), double(p.pos));
      row.insert(QStringLiteral("speed"), double(p.speed)); // mm/s
      row.insert(QStringLiteral("internal"), p.internal);
      toolActualSpeedProfile_.append(row);
    }
  }
}

void PreviewViewModel::rebuildGcodeLineWindow()
{
  gcodeLines_.clear();
  gcodeLineCount_ = 0;
  currentGcodeLine_ = 0;
  currentGcodeRowIndex_ = -1;

  if (!activeSourceIndex_ || activeSourceIndex_->isEmpty())
    return;

  const auto &srcIdx = *activeSourceIndex_;
  const int count = srcIdx.lineCount();
  gcodeLineCount_ = srcIdx.lineNumberAt(count - 1);
  const auto &segments = activeSegments();
  // Match the tool overlay's actual source line, including arc subdivisions
  // and the parked last printing move. Comments can share the next move ID.
  const int line = hasToolPosition_ && size_t(toolMoveIndex_) < segments.size()
      ? segments[toolMoveIndex_].gcodeLine : 0;
  int lo = 0, hi = count;
  while (lo < hi)
  {
    const int mid = lo + ((hi - lo) >> 1);
    if (line > 0 ? srcIdx.lineNumberAt(mid) < line : srcIdx.moveIndexAt(mid) < currentMove_)
      lo = mid + 1;
    else
      hi = mid;
  }
  const int anchor = qMin(lo, count - 1);
  const int firstMove = playbackRangeStart();
  const int lastMove = playbackRangeLastPlayable();

  currentGcodeLine_ = srcIdx.lineNumberAt(anchor);
  const int start = qMax(0, anchor - 24);
  const int end = qMin(count - 1, anchor + 28);
  currentGcodeRowIndex_ = anchor - start;

  for (int i = start; i <= end; ++i)
  {
    QVariantMap row;
    row.insert(QStringLiteral("line"), srcIdx.lineNumberAt(i));
    row.insert(QStringLiteral("move"), srcIdx.moveIndexAt(i));
    // Select the end of the complete command (e.g. all tessellated arc
    // segments). Never offer a comment, a stale mapping or an excluded layer.
    const int next = i + 1 < count ? srcIdx.moveIndexAt(i + 1) : moveCount_;
    const int target = qMin(next - 1, lastMove);
    if (target >= firstMove && target >= srcIdx.moveIndexAt(i) && size_t(target) < segments.size()
        && segments[target].gcodeLine == srcIdx.lineNumberAt(i))
      row.insert(QStringLiteral("targetMove"), target);
    QString gline = srcIdx.lineTextAt(i);
    if (gline.size() > 55)
      gline = gline.left(52) + QStringLiteral("...");
    QString command = gline;
    QString comment;
    const int semicolon = gline.indexOf(QLatin1Char(';'));
    if (semicolon >= 0)
    {
      command = gline.left(semicolon);
      comment = gline.mid(semicolon);
    }
    QString parameters;
    if (!command.isEmpty())
    {
      const int space = command.indexOf(QLatin1Char(' '));
      if (space >= 0)
      {
        parameters = command.mid(space + 1);
        command = command.left(space);
      }
    }
    row.insert(QStringLiteral("text"), gline);
    row.insert(QStringLiteral("command"), command);
    row.insert(QStringLiteral("parameters"), parameters);
    row.insert(QStringLiteral("comment"), comment);
    row.insert(QStringLiteral("current"), i == anchor);
    gcodeLines_.append(row);
  }
}

void PreviewViewModel::playAnimation()
{
  if (moveCount_ <= 0)
    return;
  const int start = playbackRangeStart();
  const int last = playbackRangeLastPlayable();
  bool repacked = false;
  if (currentMove_ >= last || currentMove_ < start)
  {
    m_suppressTopLayerRecolor = true;
    setCurrentMove(start);
    m_suppressTopLayerRecolor = false;
    recolorAndPackSegments(true);
    repacked = true;
  }
  playTimer_->start();
  if (repacked)
    emit previewGeometryChanged();
  emit playbackChanged();
}

void PreviewViewModel::pauseAnimation()
{
  playTimer_->stop();
  emit playbackChanged();
}

void PreviewViewModel::togglePlayPause()
{
  if (isPlaying())
    pauseAnimation();
  else
    playAnimation();
}

void PreviewViewModel::setPlaybackSpeed(double speed)
{
  const double clamped = qBound(kPlaybackSpeedMin, speed, kPlaybackSpeedMax);
  if (qFuzzyCompare(playbackSpeed_, clamped))
    return;
  playbackSpeed_ = clamped;
  applyPlaybackInterval();
  emit playbackChanged();
}

void PreviewViewModel::applyPlaybackInterval()
{
  if (!playTimer_)
    return;
  const int interval = qMax(1, qRound(kPlaybackBaseIntervalMs / playbackSpeed_));
  if (playTimer_->isActive())
    playTimer_->start(interval);
  else
    playTimer_->setInterval(interval);
}

int PreviewViewModel::playbackRangeStart() const
{
  if (!activePackage_ || activePackage_->layerFirstMove.isEmpty())
    return 0;
  const auto &firstMove = activePackage_->layerFirstMove;
  const int lastLayer = qMin(currentLayerMax_, firstMove.size() - 1);
  for (int l = qMax(0, currentLayerMin_); l <= lastLayer; ++l)
  {
    if (firstMove[l] >= 0)
      return firstMove[l];
  }
  return 0;
}

int PreviewViewModel::playbackRangeEndExclusive() const
{
  if (!activePackage_ || activePackage_->layerLastMove.isEmpty())
    return moveCount_;
  const auto &lastMove = activePackage_->layerLastMove;
  const int firstLayer = qMax(0, currentLayerMin_);
  for (int l = qMin(currentLayerMax_, lastMove.size() - 1); l >= firstLayer; --l)
  {
    if (lastMove[l] >= 0)
      return lastMove[l] + 1;
  }
  return moveCount_;
}

int PreviewViewModel::playbackRangeLastPlayable() const
{
  const int start = playbackRangeStart();
  const int end = playbackRangeEndExclusive();
  if (start == 0 && end == moveCount_)
    return moveCount_;
  return qMax(start, end - 1);
}

void PreviewViewModel::clampMoveToPlaybackRange()
{
  const int clamped = qBound(playbackRangeStart(), currentMove_, playbackRangeLastPlayable());
  if (clamped == currentMove_)
    return;
  currentMove_ = clamped;
  updateToolPositionData();
  rebuildGcodeLineWindow();
}

// Upstream SequentialSlider window (update_moves_slider values span
// get_view_enabled_range; top_layer_only_view_range narrows it to
// [top-layer first vertex .. layer-range last vertex],
// ViewerImpl.cpp:2107-2120). With topLayerOnly on, the QML slider therefore
// scrubs the CURRENT TOP layer's moves only; with it off it spans the whole
// selected layer window. Both bounds are inclusive.
int PreviewViewModel::moveWindowStart() const
{
  if (!activePackage_ || moveCount_ <= 0)
    return 0;
  const auto &firstMove = activePackage_->layerFirstMove;
  if (m_topLayerOnly && !firstMove.isEmpty())
  {
    const int topLayer = qBound(0, currentLayerMax_, firstMove.size() - 1);
    if (firstMove[topLayer] >= 0)
      return firstMove[topLayer];
  }
  return playbackRangeStart();
}

int PreviewViewModel::moveWindowEnd() const
{
  if (!activePackage_ || moveCount_ <= 0)
    return 0;
  // Dragging to the right edge must reach the same cursor as playback.
  return playbackRangeLastPlayable();
}

void PreviewViewModel::setViewModeIndex(int index)
{
  const int clamped = qBound(0, index, VT_ModeCount - 1);
  if (clamped == viewModeIndex_)
    return;
  viewModeIndex_ = clamped;
  syncPreferredPackOptionsToService();
  recolorAndPackSegments();
  emit viewOptionsChanged();
  emit statisticsAndLegendChanged();
  emit previewGeometryChanged();
}

void PreviewViewModel::setStealthMode(bool enabled)
{
  if (stealthMode_ == enabled)
    return;
  stealthMode_ = enabled;
  emit extruderRowsChanged();
  totalTime_ = displayTotalTime(estimatedTime_, activePackage_.get(), stealthMode_);
  emit layerTimesChanged();
  // The active time mode drives the whole dataset upstream (set_time_mode
  // recolors every vertex): re-derive tool data, per-role/layer tables, the
  // legend range for the LayerTime views, and the packed payload.
  if (activePackage_ && !activeSegments().empty())
  {
    updateToolPositionData();
    rebuildGcodeLineWindow();
    recolorAndPackSegments();
    emit previewGeometryChanged();
  }
  emit cursorChanged();
  emit gcodeWindowChanged();
  emit viewOptionsChanged();
  emit statisticsAndLegendChanged();
}

void PreviewViewModel::setShowTravelMoves(bool enabled)
{
  if (showTravelMoves_ == enabled)
    return;
  showTravelMoves_ = enabled;
  QSettings settings;
  settings.setValue(QStringLiteral("preview/showTravelMoves"), enabled);
  syncPreferredPackOptionsToService();
  recolorAndPackSegments();
  emit viewOptionsChanged();
  emit previewGeometryChanged();
}

void PreviewViewModel::setShowGcodeWindow(bool enabled)
{
  if (showGcodeWindow_ == enabled)
    return;
  showGcodeWindow_ = enabled;
  QSettings settings;
  settings.setValue(QStringLiteral("preview/showGcodeWindow"), enabled);
  emit viewOptionsChanged();
}

void PreviewViewModel::setShowBed(bool enabled)
{
  if (showBed_ == enabled)
    return;
  showBed_ = enabled;
  emit viewOptionsChanged();
}

// Batch 3A: ghost-shell visibility (upstream GCodeViewer::Shells). Render-side
// only: the toggle flips the preview ghost draw gate, never the geometry.
void PreviewViewModel::setShowShells(bool enabled)
{
  if (showShells_ == enabled)
    return;
  showShells_ = enabled;
  emit viewOptionsChanged();
}

void PreviewViewModel::setShowMarker(bool enabled)
{
  if (showMarker_ == enabled)
    return;
  showMarker_ = enabled;
  emit viewOptionsChanged();
}

void PreviewViewModel::setShowRetractMoves(bool enabled)
{
  if (showRetractMoves_ == enabled)
    return;
  showRetractMoves_ = enabled;
  QSettings settings;
  settings.setValue(QStringLiteral("preview/showRetractMoves"), enabled);
  syncPreferredPackOptionsToService();
  recolorAndPackSegments();
  emit viewOptionsChanged();
  emit previewGeometryChanged();
}

void PreviewViewModel::setShowUnretractMoves(bool enabled)
{
  if (showUnretractMoves_ == enabled)
    return;
  showUnretractMoves_ = enabled;
  QSettings settings;
  settings.setValue(QStringLiteral("preview/showUnretractMoves"), enabled);
  syncPreferredPackOptionsToService();
  recolorAndPackSegments();
  emit viewOptionsChanged();
  emit previewGeometryChanged();
}

void PreviewViewModel::setShowWipeMoves(bool enabled)
{
  if (showWipeMoves_ == enabled)
    return;
  showWipeMoves_ = enabled;
  QSettings settings;
  settings.setValue(QStringLiteral("preview/showWipeMoves"), enabled);
  syncPreferredPackOptionsToService();
  recolorAndPackSegments();
  emit viewOptionsChanged();
  emit previewGeometryChanged();
}

void PreviewViewModel::setShowSeamMarks(bool enabled)
{
  if (showSeamMarks_ == enabled)
    return;
  showSeamMarks_ = enabled;
  QSettings settings;
  settings.setValue(QStringLiteral("preview/showSeamMarks"), enabled);
  syncPreferredPackOptionsToService();
  recolorAndPackSegments();
  emit viewOptionsChanged();
  emit previewGeometryChanged();
}

void PreviewViewModel::setShowToolChanges(bool enabled)
{
  if (showToolChanges_ == enabled)
    return;
  showToolChanges_ = enabled;
  QSettings settings;
  settings.setValue(QStringLiteral("preview/showToolChanges"), enabled);
  syncPreferredPackOptionsToService();
  recolorAndPackSegments();
  emit viewOptionsChanged();
  emit previewGeometryChanged();
}

int PreviewViewModel::moveCountOfKind(int kind) const
{
  if (!activePackage_ || kind < 0 || kind >= PreviewKindCount)
    return 0;
  return activePackage_->kindCounts[size_t(kind)];
}

QVariantList PreviewViewModel::filamentSplit() const
{
  QVariantList rows;
  for (int i = 0; i < 4; ++i)
  {
    double lengthMm = 0.0;
    double grams = 0.0;
    if (activePackage_)
    {
      // Per-extruder split lengths convert with each slot's own density /
      // diameter (upstream model_volumes_per_extruder ->
      // get_used_filament_from_volume); the aggregate table stays the
      // single-extruder fallback.
      if (!activePackage_->filamentSplitLengthByExtruder.isEmpty())
      {
        for (auto it = activePackage_->filamentSplitLengthByExtruder.constBegin();
             it != activePackage_->filamentSplitLengthByExtruder.constEnd(); ++it)
        {
          const double len = it.value()[size_t(i)];
          lengthMm += len;
          grams += len * PreviewStyle::filamentCrossAreaMm2(activePackage_->slotDiameterMm(it.key()))
              * activePackage_->slotDensityGcm3(it.key()) * 0.001;
        }
      }
      else
      {
        lengthMm = activePackage_->filamentSplitLength[size_t(i)];
        const float area = PreviewStyle::filamentCrossAreaMm2(activePackage_->slotDiameterMm(0));
        grams = lengthMm * area * activePackage_->slotDensityGcm3(0) * 0.001;
      }
    }
    QVariantMap row;
    row.insert(QStringLiteral("key"), QString::fromLatin1(kFilamentSplitKeys[i]));
    row.insert(QStringLiteral("label"), motionText(kFilamentSplitLabels[i]));
    row.insert(QStringLiteral("lengthM"), lengthMm / 1000.0);
    row.insert(QStringLiteral("weightG"), grams);
    row.insert(QStringLiteral("lengthText"), formatFilamentLength(lengthMm));
    row.insert(QStringLiteral("weightText"), formatFilamentWeight(grams));
    rows.append(row);
  }
  return rows;
}

double PreviewViewModel::filamentUsedGrams() const
{
  return activePackage_ ? activePackage_->totalFilamentGrams : 0.0;
}

bool PreviewViewModel::stealthTimeEstimated() const
{
  const float stealthSecs = activePackage_ ? activePackage_->stealthTimeSecs : 0.f;
  return stealthMode_ && stealthSecs <= 0.f;
}

double PreviewViewModel::filamentPricePerKg() const
{
  if (!activePackage_)
    return 0.0;
  if (!activePackage_->filamentPrices.isEmpty())
    return activePackage_->filamentPrices.first();
  return !activePackage_->segments.empty() ? 29.99 : 0.0;
}

// Keep the physical toolpath palette intact. Two recipes may consume
// the same tool and one of those tools can also print a solid part.
QVariantList PreviewViewModel::mixedRecipeRows() const
{
  QVariantList rows;
  if (!activePackage_ || !projectService_ || !sliceService_ || externalGcodeReadOnly_
      || !activePackage_->resultId || activePackage_->plateResultKey < 0)
    return rows;
  const int plate = projectService_->plateIndexForPrintIndex(activePackage_->plateResultKey);
  if (plate < 0 || sliceService_->plateResultId(plate) != activePackage_->resultId)
    return rows;
  const auto info = sliceService_->plateSliceInfo(plate);
  if (!info || !info->valid) return rows;
  for (auto it=info->usedMixedFilaments.cbegin(); it!=info->usedMixedFilaments.cend(); ++it) {
    const QColor color(QString::fromStdString(it->color));
    if (!color.isValid()) continue;
    QStringList tools;
    const auto ids = QString::fromStdString(it->components).split(',');
    for (const auto &id : ids)
      if (id.toInt() > 0) tools.append("T"+QString::number(id.toInt()-1));
    rows.append(QVariantMap{{"slot",it.key()+1},{"color",color.name().toUpper()},
                            {"tools",tools.join(" + ")}});
  }
  return rows;
}

QVariantList PreviewViewModel::extruderVisibilities() const
{
  QVariantList rows;
  if (!activePackage_)
    return rows;
  const auto &lengths = activePackage_->extruderUsedLength;
  const auto &times = stealthMode_ && !activePackage_->toolMotionSecondsStealth.isEmpty()
      ? activePackage_->toolMotionSecondsStealth : activePackage_->toolMotionSeconds;
  rows.reserve(lengths.size());
  for (auto it = lengths.cbegin(); it != lengths.cend(); ++it)
  {
    const int id = it.key();
    QVariantMap row;
    row.insert(QStringLiteral("extruderId"), id);
    row.insert(QStringLiteral("label"), motionText(QT_TRANSLATE_NOOP("PreviewMotion", "Extruder %1")).arg(id + 1));
    row.insert(QStringLiteral("color"), extruderColor(id));
    row.insert(QStringLiteral("visible"), isExtruderVisible(id));
    row.insert(QStringLiteral("lengthText"), formatFilamentLength(it.value()));
    row.insert(QStringLiteral("weightText"), formatFilamentWeight(extruderUsedWeight(id)));
    const auto split = activePackage_->filamentSplitLengthByExtruder.value(id);
    const double gramsPerMm = PreviewStyle::filamentCrossAreaMm2(activePackage_->slotDiameterMm(id))
        * activePackage_->slotDensityGcm3(id) * 0.001;
    row.insert(QStringLiteral("modelG"), split[0] * gramsPerMm);
    row.insert(QStringLiteral("supportG"), split[1] * gramsPerMm);
    row.insert(QStringLiteral("flushG"), split[2] * gramsPerMm);
    row.insert(QStringLiteral("towerG"), split[3] * gramsPerMm);
    row.insert(QStringLiteral("materialCost"), extruderUsedWeight(id) * activePackage_->slotPricePerKg(id) * 0.001);
    row.insert(QStringLiteral("changes"), activePackage_->toolSelections.value(id));
    row.insert(QStringLiteral("motionSeconds"), times.value(id));
    rows.append(row);
  }
  return rows;
}

bool PreviewViewModel::isExtruderVisible(int extruderId) const
{
  return m_extruderVisibility.value(extruderId, true);
}

void PreviewViewModel::toggleExtruderVisibility(int extruderId)
{
  m_extruderVisibility[extruderId] = !isExtruderVisible(extruderId);
  // The legend rows carry per-extruder visible flags but the cache key
  // (mode + scalar range) cannot see a visibility flip -- invalidate so
  // the Filament/Tool legend rebuilds with fresh flags.
  m_lastLegendKey = 0;
  syncPreferredPackOptionsToService();
  recolorAndPackSegments();
  emit extruderRowsChanged();
  emit viewOptionsChanged();
  emit statisticsAndLegendChanged();
  emit previewGeometryChanged();
}

int PreviewViewModel::roleForType(const QString &type) const
{
  return PreviewStyle::roleForType(type);
}

QColor PreviewViewModel::roleColor(int roleIndex) const
{
  if (roleIndex < 0 || roleIndex >= PreviewStyle::kRoleCount)
    roleIndex = 0;
  const auto &c = PreviewStyle::kRoleColors[roleIndex];
  return QColor::fromRgbF(c[0], c[1], c[2]);
}

bool PreviewViewModel::isRoleVisible(int roleIndex) const
{
  if (roleIndex < 0 || roleIndex >= int(m_roleVisibility.size()))
    return true;
  return m_roleVisibility[size_t(roleIndex)];
}

void PreviewViewModel::toggleRoleVisibility(int roleIndex)
{
  if (roleIndex < 0 || roleIndex >= int(m_roleVisibility.size()))
    return;
  m_roleVisibility[size_t(roleIndex)] = !m_roleVisibility[size_t(roleIndex)];
  emit viewOptionsChanged();
}

QVariantList PreviewViewModel::roleVisibilities() const
{
  QVariantList rows;
  static const int kExcludedRoles[] = {0, 14};
  const bool filterByContent = !activeSegments().empty();
  const float diameter = activePackage_ ? activePackage_->filamentDiameter : PreviewStyle::kDefaultFilamentDiameter;
  const float density = activePackage_ ? activePackage_->filamentDensity : PreviewStyle::kDefaultFilamentDensity;
  const double area = double(PreviewStyle::filamentCrossAreaMm2(diameter));

  const QHash<int, double> roleTimes = activeRoleTimeByIndex();
  double roleTimeTotal = 0.0;
  for (auto it = roleTimes.cbegin(); it != roleTimes.cend(); ++it)
    roleTimeTotal += it.value();

  for (int role = 1; role < PreviewStyle::kRoleCount; ++role)
  {
    bool excluded = false;
    for (int ex : kExcludedRoles)
    {
      if (role == ex) { excluded = true; break; }
    }
    if (excluded)
      continue;
    if (filterByContent && (!activePackage_ || !activePackage_->roleFilamentLength.contains(role)))
      continue;

    const auto &c = PreviewStyle::kRoleColors[role];
    const QString color = PreviewStyle::colorHex({c[0], c[1], c[2]});
    QVariantMap row;
    row.insert(QStringLiteral("roleIndex"), role);
    row.insert(QStringLiteral("label"), moveRoleToString(role));
    row.insert(QStringLiteral("color"), color);
    row.insert(QStringLiteral("visible"), m_roleVisibility[size_t(role)]);
    const double secs = roleTimes.value(role, 0.0);
    row.insert(QStringLiteral("time"), secs > 0.0 ? formatTime(float(secs)) : QString());
    row.insert(QStringLiteral("percent"),
               roleTimeTotal > 0.0
                   ? QString::number(secs / roleTimeTotal * 100.0, 'f', 1)
                   : QStringLiteral("0.0"));
    const double lengthMm = activePackage_ ? activePackage_->roleFilamentLength.value(role, 0.0) : 0.0;
    row.insert(QStringLiteral("usageLength"),
               lengthMm > 0.0 ? formatFilamentLength(lengthMm) : QString());
    const double grams = lengthMm * area * density * 0.001;
    row.insert(QStringLiteral("usageWeight"),
               grams > 0.0 ? formatFilamentWeight(grams) : QString());
    rows.append(row);
  }
  return rows;
}

QVariantList PreviewViewModel::roleVisibilityMask() const
{
  QVariantList mask;
  mask.reserve(PreviewStyle::kRoleCount);
  for (int i = 0; i < PreviewStyle::kRoleCount; ++i)
    mask.append(m_roleVisibility[size_t(i)]);
  return mask;
}

QVariantList PreviewViewModel::legendGradientStops() const { return m_legendGradientStops; }
QVariantList PreviewViewModel::legendRoleColumns() const { return m_legendRoleColumns; }

int PreviewViewModel::colorChangeCount() const
{
  int count = 0;
  for (const auto &tc : tickMarks_)
  {
    if (tc.type == OWzx::TickType::ColorChange)
      ++count;
  }
  return count;
}

QVariantList PreviewViewModel::customGcodeRows() const
{
  QVariantList rows;
  for (const auto &tc : tickMarks_)
  {
    QVariantMap row;
    row.insert(QStringLiteral("type"), [tc]() {
      switch (tc.type)
      {
        case OWzx::TickType::PausePrint:  return motionText(QT_TRANSLATE_NOOP("PreviewMotion", "Pause"));
        case OWzx::TickType::CustomGcode: return motionText(QT_TRANSLATE_NOOP("PreviewMotion", "Custom"));
        case OWzx::TickType::Template:    return motionText(QT_TRANSLATE_NOOP("PreviewMotion", "Template"));
        case OWzx::TickType::ToolChange:  return motionText(QT_TRANSLATE_NOOP("PreviewMotion", "Tool Change"));
        case OWzx::TickType::ColorChange: return motionText(QT_TRANSLATE_NOOP("PreviewMotion", "Color Change"));
        default:                          return motionText(QT_TRANSLATE_NOOP("PreviewMotion", "Custom"));
      }
    }());
    row.insert(QStringLiteral("layer"), tc.tick);
    row.insert(QStringLiteral("color"), tc.color);
    row.insert(QStringLiteral("extra"), tc.extra);
    row.insert(QStringLiteral("time"),
               (activePackage_ && tc.tick >= 0 && tc.tick < int(activePackage_->layerTimes.size()))
                   ? formatTime(activePackage_->layerTimes.at(tc.tick))
                   : QStringLiteral("--"));
    rows.append(row);
  }
  return rows;
}

QString PreviewViewModel::prepareTime() const
{
  return (activePackage_ && activePackage_->prepareTimeCaptured)
      ? formatTime(activePackage_->prepareTimeSeconds)
      : QStringLiteral("--:--:--");
}

QVariantMap PreviewViewModel::legendItem(const QString &label, const QString &color, int count) const
{
  QVariantMap item;
  item.insert(QStringLiteral("label"), label);
  item.insert(QStringLiteral("color"), color);
  item.insert(QStringLiteral("count"), count);
  return item;
}

void PreviewViewModel::resetPreviewState(bool replacingPackage)
{
  const bool hadPackage = bool(activePackage_);
  externalGcodeReadOnly_ = false;
  externalPalette_.clear();
  if (!replacingPackage)
    cancelPreviewTask(externalCancel_);
  nextColdRead_ = {};
  cancelPreviewTask(coldCancel_);
  coldResultId_ = 0;
  cancelPreviewTask(sourceIndexCancelFlag_);
  if (playTimer_)
    playTimer_->stop();

  activePackage_.reset();
  activeSourceIndex_.reset();
  gcodePreviewData_.clear();
  gcv1Dirty_ = false;
  m_lastLegendKey = 0;
  m_lastPackFullColor = true;
  hasRenderablePreview_ = false;
  m_lastViewState = {};
  if (m_sceneRenderStore)
    m_sceneRenderStore->clearPreviewSnapshot();
  legendItems_.clear();
  m_roleTimes.clear();
  m_roleTimesStealth.clear();
  m_legendRoleColumns.clear();
  m_legendGradientStops.clear();

  const bool hadTicks = !tickMarks_.isEmpty();
  tickMarks_.clear();
  m_extruderVisibility.clear();

  layerCount_ = 0;
  moveCount_ = 0;
  currentMove_ = 0;
  currentLayerMin_ = 0;
  currentLayerMax_ = 0;
  singleLayer_ = false;
  estimatedTime_ = QStringLiteral("--:--:--");
  totalTime_ = QStringLiteral("--:--:--");
  filamentUsed_ = QStringLiteral("--");
  filamentWeight_ = QStringLiteral("--");
  extrudeMoveCount_ = 0;
  travelMoveCount_ = 0;
  toolChangeCount_ = 0;
  avgSpeed_ = QStringLiteral("--");
  estimatedCost_ = QStringLiteral("--");
  hasConflict_ = false;
  conflictObjectName1_.clear();
  conflictObjectName2_.clear();
  conflictHeightMm_ = 0.0;
  conflictLayer_ = -1;
  toolpathsContainedInBed_ = true;
  gcodeLineCount_ = 0;
  currentGcodeLine_ = 0;
  currentGcodeRowIndex_ = -1;
  gcodeLines_.clear();
  m_legendType = 0;
  m_legendGradMinLabel.clear();
  m_legendGradMaxLabel.clear();
  m_legendGradMinColor.clear();
  m_legendGradMaxColor.clear();

  hasToolPosition_ = false;
  toolX_ = 0;
  toolY_ = 0;
  toolZ_ = 0;
  toolFeedrate_ = 0;
  toolFanSpeed_ = 0;
  toolTemperature_ = 0;
  toolWidth_ = 0;
  toolLayerTime_ = 0;
  toolAcceleration_ = 0;
  toolExtruderId_ = 0;
  toolLayer_ = 0;
  toolMoveIndex_ = 0;
  toolIsExtrusion_ = false;
  toolKind_ = 0;
  toolTypeText_.clear();
  toolLineTypeText_.clear();
  toolHeight_ = 0;
  toolLength_ = 0;
  toolFlowRate_ = 0;
  toolJerk_ = 0;
  toolPressureAdvance_ = 0;
  toolEstimatedTime_.clear();
  toolMoveTimeSecs_ = 0;
  toolDetailText_.clear();
  toolActualSpeedExist_ = false;
  toolActualSpeedProfile_.clear();
  toolActualSpeedYMin_ = 0;
  toolActualSpeedYMax_ = 0;

  if (!replacingPackage && hadPackage)
  {
    toolChangeBands_->setPackage(nullptr);
    emit layerTimesChanged();
    emit extruderRowsChanged();
    if (hadTicks)
      emit tickMarksChanged();
    else
      emit layerRailBandsChanged();
  }
}

void PreviewViewModel::buildRoleTimeBreakdown(const QHash<QString, double> &roleTimeAccum)
{
  m_roleTimes.clear();
  m_roleTimesStealth.clear();
  const QHash<QString, QString> roleLabels = {
      {QStringLiteral("WALL-INNER"),        tr("内壁")},
      {QStringLiteral("WALL-OUTER"),        tr("外壁")},
      {QStringLiteral("WALL"),              tr("墙壁")},
      {QStringLiteral("SKIN"),              tr("顶面/底面")},
      {QStringLiteral("FILL"),              tr("填充")},
      {QStringLiteral("SUPPORT"),           tr("支撑")},
      {QStringLiteral("SUPPORT-INTERFACE"), tr("支撑面")},
      {QStringLiteral("BRIDGE"),            tr("桥接")},
      {QStringLiteral("PERIMETER"),         tr("轮廓")},
      {QStringLiteral("EXTERNAL"),          tr("外壁")},
      {QStringLiteral("INTERNAL"),          tr("内壁")},
      {QStringLiteral("OVERHANG"),          tr("悬空")},
      {QStringLiteral("IRONING"),           tr("熨烫")},
      {QStringLiteral("SKIRT"),             tr("裙边")},
      {QStringLiteral("BRIM"),              tr("底座")},
      {QStringLiteral("WIPE"),              tr("擦料")},
      {QStringLiteral("PRIME-TOWER"),       tr("擦料塔")},
      {QStringLiteral("CUSTOM"),            tr("自定义")},
      {QStringLiteral("TRAVEL"),            tr("空驶")},
  };
  for (auto it = roleTimeAccum.cbegin(); it != roleTimeAccum.cend(); ++it)
  {
    RoleTimeEntry entry;
    entry.roleIndex = roleIndexForKey(it.key());
    entry.name = entry.roleIndex >= 0 ? moveRoleToString(entry.roleIndex)
                                      : roleLabels.value(it.key(), it.key());
    entry.timeSecs = it.value();
    m_roleTimes.append(entry);
  }
  std::sort(m_roleTimes.begin(), m_roleTimes.end(),
            [](const RoleTimeEntry &a, const RoleTimeEntry &b) { return a.timeSecs > b.timeSecs; });

  // Silent-mode per-role breakdown (upstream roles times per ETimeMode);
  // kept empty when the package carries no silent dataset.
  if (activePackage_ && !activePackage_->roleTimeByIndexStealth.isEmpty())
  {
    for (auto it = activePackage_->roleTimeByIndexStealth.cbegin();
         it != activePackage_->roleTimeByIndexStealth.cend(); ++it)
    {
      if (it.value() <= 0.0)
        continue;
      RoleTimeEntry entry;
      entry.roleIndex = qBound(0, it.key(), int(PreviewStyle::kRoleCount) - 1);
      entry.name = moveRoleToString(entry.roleIndex);
      entry.timeSecs = it.value();
      m_roleTimesStealth.append(entry);
    }
    std::sort(m_roleTimesStealth.begin(), m_roleTimesStealth.end(),
              [](const RoleTimeEntry &a, const RoleTimeEntry &b) { return a.timeSecs > b.timeSecs; });
  }
}

const QList<PreviewViewModel::RoleTimeEntry> &PreviewViewModel::activeRoleTimes() const
{
  if (stealthMode_ && !m_roleTimesStealth.isEmpty())
    return m_roleTimesStealth;
  return m_roleTimes;
}

QVariantList PreviewViewModel::roleTimeRows() const
{
  QVariantList rows;
  const int count = std::min(8, roleTimeCount());
  rows.reserve(count);
  for (int i = 0; i < count; ++i)
    rows.append(QVariantMap{{QStringLiteral("name"), roleTimeName(i)},
                            {QStringLiteral("value"), roleTimeValue(i)},
                            {QStringLiteral("percent"), roleTimePercent(i)}});
  return rows;
}

int PreviewViewModel::roleTimeCount() const { return activeRoleTimes().size(); }

QString PreviewViewModel::roleTimeName(int i) const
{
  const auto &times = activeRoleTimes();
  return (i >= 0 && i < times.size()) ? times[i].name : QString{};
}

QString PreviewViewModel::roleTimeValue(int i) const
{
  const auto &times = activeRoleTimes();
  if (i < 0 || i >= times.size())
    return {};
  const double secs = times[i].timeSecs;
  if (secs < 60.0)
    return QStringLiteral("%1s").arg(secs, 0, 'f', 1);
  if (secs < 3600.0)
    return QStringLiteral("%1m %2s").arg(int(secs / 60.0)).arg(int(secs) % 60, 2, 10, QChar('0'));
  const int h = int(secs / 3600.0);
  const int m = int((secs - h * 3600.0) / 60.0);
  return QStringLiteral("%1h %2m").arg(h).arg(m, 2, 10, QChar('0'));
}

double PreviewViewModel::roleTimePercent(int i) const
{
  const auto &times = activeRoleTimes();
  if (i < 0 || i >= times.size())
    return 0.0;
  double totalSecs = 0.0;
  for (const auto &rt : times)
    totalSecs += rt.timeSecs;
  return totalSecs > 0.0 ? (times[i].timeSecs / totalSecs * 100.0) : 0.0;
}

int PreviewViewModel::layerTimeCount() const
{
  return activeLayerTimes().size();
}

float PreviewViewModel::layerTimeAt(int layer) const
{
  const QVector<float> times = activeLayerTimes();
  if (layer < 0 || layer >= times.size())
    return 0.f;
  return times[layer];
}

float PreviewViewModel::maxLayerTime() const
{
  if (!activePackage_)
    return 0.f;
  if (stealthMode_ && !activePackage_->layerTimesStealth.isEmpty())
    return activePackage_->maxLayerTimeStealth;
  return activePackage_->maxLayerTime;
}

float PreviewViewModel::minLayerTime() const
{
  const QVector<float> times = activeLayerTimes();
  if (times.isEmpty())
    return 0.f;
  float minT = times[0];
  for (float t : times)
  {
    if (t < minT)
      minT = t;
  }
  return minT;
}

float PreviewViewModel::avgLayerTime() const
{
  const QVector<float> times = activeLayerTimes();
  if (times.isEmpty())
    return 0.f;
  double sum = 0.0;
  for (float t : times)
    sum += t;
  return float(sum / times.size());
}

float PreviewViewModel::layerZAt(int layer) const
{
  if (!activePackage_ || layer < 0 || layer >= activePackage_->layerZs.size())
    return 0.f;
  return activePackage_->layerZs[layer];
}

int PreviewViewModel::toolChangePositionCount() const
{
  return activePackage_ ? activePackage_->toolChangePositions.size() : 0;
}

int PreviewViewModel::toolChangePositionAt(int i) const
{
  if (!activePackage_ || i < 0 || i >= activePackage_->toolChangePositions.size())
    return 0;
  return activePackage_->toolChangePositions[i].moveIndex;
}

int PreviewViewModel::toolChangeExtruderIdAt(int i) const
{
  if (!activePackage_ || i < 0 || i >= activePackage_->toolChangePositions.size())
    return 0;
  return activePackage_->toolChangePositions[i].extruderId;
}

QString PreviewViewModel::extruderColor(int extruderId) const
{
  return PreviewStyle::colorHex(
      PreviewStyle::effectiveExtruderColor(extruderId, previewExtruderColors()));
}

void PreviewViewModel::setConfigViewModel(ConfigViewModel *config)
{
  if (configViewModel_ == config)
    return;
  if (configViewModel_)
  {
    disconnect(configViewModel_, &ConfigViewModel::stateChanged, this, &PreviewViewModel::refreshConfiguredTools);
    disconnect(configViewModel_, &QObject::destroyed, this, &PreviewViewModel::refreshConfiguredTools);
  }
  configViewModel_ = config;
  if (config)
  {
    connect(config, &ConfigViewModel::stateChanged, this, &PreviewViewModel::refreshConfiguredTools);
    connect(config, &QObject::destroyed, this, &PreviewViewModel::refreshConfiguredTools);
  }
  refreshConfiguredTools();
}

void PreviewViewModel::refreshConfiguredTools()
{
  QStringList palette = configViewModel_ ? configViewModel_->slotFilamentColours()
                                        : projectService_ ? projectService_->plateFilamentColours() : QStringList{};
  QList<int> ids;
  ids.reserve(palette.size());
  for (int id = 0; id < palette.size(); ++id)
  {
    if (configViewModel_ && configViewModel_->isMixedFilamentSlot(id))
      palette[id].clear();
    else
      ids.append(id);
  }
  if (ids == configuredToolIds_ && palette == configuredPalette_)
    return;
  configuredToolIds_ = std::move(ids);
  configuredPalette_ = std::move(palette);
  emit configuredToolsChanged();
  syncPreferredPackOptionsToService();
  if (!activePackage_ || !externalPalette_.isEmpty())
    return;
  m_lastLegendKey = 0;
  recolorAndPackSegments(m_lastPackFullColor);
  toolChangeBands_->refreshColors();
  emit layerRailBandsChanged();
  emit extruderRowsChanged();
  emit statisticsAndLegendChanged();
  emit previewGeometryChanged();
}

QVariantList PreviewViewModel::configuredTools() const
{
  QVariantList rows;
  rows.reserve(configuredToolIds_.size());
  for (int id : configuredToolIds_)
  {
    const QString color = PreviewStyle::colorHex(PreviewStyle::effectiveExtruderColor(id, configuredPalette_));
    rows.append(QVariantMap{{QStringLiteral("extruderId"), id}, {QStringLiteral("color"), color}});
  }
  return rows;
}

const QStringList &PreviewViewModel::previewExtruderColors() const
{
  return externalPalette_.isEmpty() ? configuredPalette_ : externalPalette_;
}

QStringList PreviewViewModel::configuredExtruderColors() const
{
  return configuredPalette_;
}

int PreviewViewModel::configuredExtruderCount() const
{
  return configuredToolIds_.size();
}

bool PreviewViewModel::sequentialPrint() const
{
  if (!projectService_ || !projectService_->plateListConst())
    return false;
  const OWzx::PartPlate *plate = projectService_->plateListConst()->currentPlate();
  return plate && plate->printSequence() == static_cast<int>(OWzx::PlatePrintSequence::ByObject);
}

bool PreviewViewModel::canChangeColor() const
{
  if (sequentialPrint())
    return false;
  if (!projectService_ || !projectService_->plateListConst())
    return true;
  const OWzx::PartPlate *plate = projectService_->plateListConst()->currentPlate();
  if (plate && plate->spiralMode() == static_cast<int>(OWzx::PlateSpiralMode::On))
    return false;
  if (configuredExtruderCount() <= 1 || !activePackage_)
    return true;
  // Travel and change markers can still carry T0 before a T1-only print.
  // Use the model bucket, excluding support, tower and flushed material.
  int modelTools = 0;
  for (const auto &split : activePackage_->filamentSplitLengthByExtruder)
  {
    if (split[0] > 0.0 && ++modelTools > 1)
      return false;
  }
  return true;
}

QStringList PreviewViewModel::defaultColorChangePalette() const
{
  return {
      QStringLiteral("#0B2C7A"),
      QStringLiteral("#1C8891"),
      QStringLiteral("#AAF200"),
      QStringLiteral("#F5CE0A"),
      QStringLiteral("#D16830"),
      QStringLiteral("#942616"),
  };
}

float PreviewViewModel::layerTimeCumulative(int layer) const
{
  const QVector<float> times = activeLayerTimes();
  if (layer < 0)
    return 0.f;
  double total = 0.0;
  const int last = qMin(layer, times.size() - 1);
  for (int i = 0; i <= last; ++i)
    total += times[i];
  return float(total);
}

QString PreviewViewModel::layerTimeLabel(int layer) const
{
  return formatTime(layerTimeCumulative(layer));
}

int PreviewViewModel::extruderCount() const
{
  return activePackage_ ? activePackage_->extruderUsedLength.size() : 0;
}

double PreviewViewModel::extruderUsedLength(int extruderId) const
{
  return activePackage_ ? activePackage_->extruderUsedLength.value(extruderId, 0.0) / 1000.0 : 0.0;
}

double PreviewViewModel::extruderUsedWeight(int extruderId) const
{
  return activePackage_ ? activePackage_->extruderUsedWeight.value(extruderId, 0.0) : 0.0;
}

const QByteArray &PreviewViewModel::gcodePreviewData() const
{
  if (gcv1Dirty_ && activePackage_ && !activePackage_->segments.empty())
  {
    const auto opt = currentPackOptions(m_lastPackFullColor, previewExtruderColors());
    gcodePreviewData_ = OWzx::PreviewGeometryBuilder::packSegments(*activePackage_, opt).gcv1Data;
    gcv1Dirty_ = false;
  }
  return gcodePreviewData_;
}

OWzx::PreviewViewState PreviewViewModel::buildPreviewViewState(
    bool fullColor, float minV, float maxV) const
{
  OWzx::PreviewViewState vs = m_lastViewState;
  vs.viewMode = viewModeIndex_;
  vs.minValue = minV;
  vs.maxValue = maxV;
  vs.showTravelMoves = showTravelMoves_;
  vs.showRetractMoves = showRetractMoves_;
  vs.showUnretractMoves = showUnretractMoves_;
  vs.showWipeMoves = showWipeMoves_;
  vs.showSeamMarks = showSeamMarks_;
  vs.showToolChanges = showToolChanges_;
  vs.topLayerOnly = m_topLayerOnly;
  vs.dimPreviousLayers = m_dimPreviousLayers;
  vs.fullColor = fullColor;
  vs.stealthTime = stealthMode_;
  vs.currentMove = currentMove_;
  vs.currentTopLayer = hasToolPosition_ ? toolLayer_ : currentLayerMax_;
  vs.moveCount = activePackage_ ? activePackage_->moveCount : 0;
  vs.configureTools(previewExtruderColors(), m_extruderVisibility);
  return vs;
}

void PreviewViewModel::setSceneRenderStore(OWzx::SceneRenderStore *store)
{
  m_sceneRenderStore = store;
  publishCurrentPreviewToStore();
}

void PreviewViewModel::publishCurrentPreviewToStore()
{
  if (!m_sceneRenderStore)
    return;
  if (!hasRenderablePreview_ || !activePackage_)
    m_sceneRenderStore->clearPreviewSnapshot();
  else
    m_sceneRenderStore->publishPreviewSnapshot(activePackage_, m_lastViewState, gcodePreviewData_);
}

// The color legend ranges are print-wide (upstream update_color_ranges
// recalculates only when the visibility settings change and caches
// otherwise, ViewerImpl.cpp:2122-2129), so scrubbing the layer slider must
// not rebuild an unchanged legend on every tick. The cache key folds the
// mode, the range values and a legend-content revision (role times change
// only with the package); a collision risk of the float-hash is acceptable
// for a pure presentation cache -- the worst case rebuilds once.
quint64 PreviewViewModel::legendCacheKey(int mode, float minV, float maxV) const
{
  const auto bits = [](float f) {
    quint32 u;
    std::memcpy(&u, &f, sizeof(u));
    return quint64(u);
  };
  quint64 key = 0x9E3779B97F4A7C15ULL;
  key ^= bits(minV) + (key << 6) + (key >> 2);
  key ^= bits(maxV) + (key << 6) + (key >> 2);
  key ^= quint64(mode) + 0x9E3779B9ULL + (key << 6) + (key >> 2);
  if (mode == VT_LineType)
  {
    key ^= quint64(stealthMode_ ? 1 : 0) * 0xBF58476D1CE4E5B9ULL;
    key ^= quint64(activePackage_ ? quintptr(activePackage_.get()) : 0);
  }
  else if (mode == VT_Filament || mode == VT_Tool)
    key ^= quint64(activePackage_ ? quintptr(activePackage_.get()) : 0);
  else if (mode == VT_Summary)
  {
    key ^= quint64(stealthMode_ ? 1 : 0) * 0xBF58476D1CE4E5B9ULL;
    key ^= qHash(totalTime_);
    key ^= quint64(activePackage_ ? quintptr(activePackage_.get()) : 0);
  }
  return key;
}

void PreviewViewModel::retranslatePreview()
{
  // Refresh presentation data only. Keep the package, view state and filters.
  if (activePackage_)
  {
    buildRoleTimeBreakdown(activePackage_->roleTimeAccum);
    updateToolPositionData();
    if (hasRenderablePreview_)
      buildLegendItems(viewModeIndex_, m_lastViewState.minValue, m_lastViewState.maxValue);
    emit cursorChanged();
    emit gcodeWindowChanged();
  }
  emit statisticsAndLegendChanged();
  emit extruderRowsChanged();
  emit viewOptionsChanged();
}

void PreviewViewModel::refreshLegend(int mode, float minV, float maxV)
{
  const quint64 key = legendCacheKey(mode, minV, maxV);
  if (key == m_lastLegendKey && !legendItems_.isEmpty())
    return;
  m_lastLegendKey = key;
  buildLegendItems(mode, minV, maxV);
}

void PreviewViewModel::recolorAndPackSegments(bool fullColor)
{
  m_lastPackFullColor = fullColor;
  gcv1Dirty_ = true;
  gcodePreviewData_.clear();

  const auto &segments = activeSegments();
  if (segments.empty() || !activePackage_)
  {
    hasRenderablePreview_ = false;
    m_lastViewState = {};
    legendItems_.clear();
    if (m_sceneRenderStore)
      m_sceneRenderStore->clearPreviewSnapshot();
    return;
  }

  const auto opt = currentPackOptions(fullColor, previewExtruderColors());
  // A fully filtered print must keep its legend available to show tools again.
  hasRenderablePreview_ = (viewModeIndex_ == VT_Filament && activePackage_->extrudeMoveCount > 0)
      || OWzx::PreviewGeometryBuilder::hasAnyVisibleSegment(segments, opt);
  if (!hasRenderablePreview_)
  {
    m_lastViewState = {};
    legendItems_.clear();
    if (m_sceneRenderStore)
      m_sceneRenderStore->clearPreviewSnapshot();
    return;
  }

  // The color scale is computed for the whole job. Cursor and layer-window
  // changes reuse it. A new package clears m_lastViewState before activation.
  const bool sameRangeInputs = m_lastViewState.moveCount > 0
      && m_lastViewState.viewMode == opt.viewMode
      && m_lastViewState.showTravelMoves == opt.showTravelMoves
      && m_lastViewState.showWipeMoves == opt.showWipeMoves
      && m_lastViewState.stealthTime == opt.stealthTime;
  const auto range = sameRangeInputs
      ? std::pair{m_lastViewState.minValue, m_lastViewState.maxValue}
      : OWzx::PreviewGeometryBuilder::computeValueRange(*activePackage_, opt);
  refreshLegend(viewModeIndex_, range.first, range.second);
  m_lastViewState = buildPreviewViewState(fullColor, range.first, range.second);
  if (m_sceneRenderStore)
  {
    const auto existing = m_sceneRenderStore->previewSnapshot();
    if (existing && existing->package == activePackage_)
      m_sceneRenderStore->updatePreviewViewState(m_lastViewState);
    else
      m_sceneRenderStore->publishPreviewSnapshot(activePackage_, m_lastViewState);
  }
}

void PreviewViewModel::buildLegendItems(int mode, float minV, float maxV)
{
  legendItems_.clear();
  m_legendType = 0;
  m_legendGradTitle.clear();
  m_legendGradMinLabel.clear();
  m_legendGradMaxLabel.clear();
  m_legendGradMinColor.clear();
  m_legendGradMaxColor.clear();
  m_legendGradientStops.clear();

  if (mode == VT_Summary)
  {
    // Upstream Summary legend (GCodeViewer.cpp:4930-4949): the print totals
    // as plain text rows -- never an empty legend, never a gradient.
    legendItems_.append(legendItem(
        tr("总耗材: %1  %2").arg(filamentUsed_, filamentWeight_), QStringLiteral("#8A8A8A"), 0));
    legendItems_.append(legendItem(
        tr("成本: %1").arg(estimatedCost_), QStringLiteral("#8A8A8A"), 0));
    legendItems_.append(legendItem(
        tr("总时间: %1").arg(stealthMode_ && activePackage_ && activePackage_->stealthTimeSecs > 0.f
                                 ? formatTime(activePackage_->stealthTimeSecs)
                                 : totalTime_),
        QStringLiteral("#8A8A8A"), 0));
    return;
  }

  if (mode == VT_LineType)
  {
    m_legendRoleColumns.clear();
    const auto &roles = activeRoleTimes();
    double roleTimeTotal = 0.0;
    for (const auto &entry : roles)
      roleTimeTotal += entry.timeSecs;
    for (const auto &entry : roles)
    {
      const int roleIdx = entry.roleIndex;
      QString colorHex = QStringLiteral("#53D890");
      if (roleIdx >= 0 && roleIdx < PreviewStyle::kRoleCount)
      {
        const auto &c = PreviewStyle::kRoleColors[roleIdx];
        colorHex = PreviewStyle::colorHex({c[0], c[1], c[2]});
      }
      QVariantMap row;
      row.insert(QStringLiteral("label"), entry.name);
      row.insert(QStringLiteral("roleIndex"), roleIdx);
      row.insert(QStringLiteral("color"), colorHex);
      row.insert(QStringLiteral("time"), formatTime(float(entry.timeSecs)));
      row.insert(QStringLiteral("percent"),
                 roleTimeTotal > 0.0
                     ? QString::number(entry.timeSecs / roleTimeTotal * 100.0, 'f', 1)
                     : QStringLiteral("0.0"));
      const double lengthMm = activePackage_
          ? activePackage_->roleFilamentLength.value(roleIdx, 0.0)
          : 0.0;
      row.insert(QStringLiteral("filament"),
                 lengthMm >= 1000.0
                     ? QStringLiteral("%1 m").arg(lengthMm / 1000.0, 0, 'f', 2)
                     : (lengthMm > 0.0
                            ? QStringLiteral("%1 mm").arg(lengthMm, 0, 'f', 0)
                            : QStringLiteral("--")));
      m_legendRoleColumns.append(row);
    }

    if (activePackage_)
    {
      for (auto it = activePackage_->featureCount.cbegin(); it != activePackage_->featureCount.cend(); ++it)
      {
        QString color = QStringLiteral("#53D890");
        QString label = it.key();
        const int role = roleIndexForKey(it.key());
        if (role >= 0)
        {
          const auto &c = PreviewStyle::kRoleColors[role];
          color = PreviewStyle::colorHex({c[0], c[1], c[2]});
          label = moveRoleToString(role);
        }
        else
        {
          for (int k = PreviewKindTravel; k <= PreviewKindToolChange; ++k)
          {
            if (it.key() != PreviewStyle::kindFeatureLabel(k))
              continue;
            const float *kc = PreviewStyle::kindBaseColor(k);
            color = PreviewStyle::colorHex({kc[0], kc[1], kc[2]});
            label = moveTypeToString(k);
            break;
          }
        }
        legendItems_.append(legendItem(label, color, it.value()));
      }
    }
  }
  else if (mode == VT_Filament || mode == VT_Tool)
  {
    m_legendType = 2;
    if (!activePackage_)
      return;
    const QStringList presetNames = fullConfigValue(QStringLiteral("filament_settings_id"))
                                        .split(QRegularExpression(QStringLiteral("[;,]")));
    // ViewerImpl::get_used_extruders_ids excludes travel and marker-only tools.
    const auto &usage = activePackage_->extruderUsedLength;
    for (auto it = usage.cbegin(); it != usage.cend(); ++it)
    {
      const int id = it.key();
      QString label = motionText(QT_TRANSLATE_NOOP("PreviewMotion", "Extruder %1")).arg(id + 1);
      const QString preset = presetNames.value(id).trimmed();
      if (!preset.isEmpty())
        label += QStringLiteral(" (%1)").arg(preset);
      QVariantMap row = legendItem(label, extruderColor(id), activePackage_->extruderSegmentCounts.value(id));
      row.insert(QStringLiteral("extruderId"), id);
      row.insert(QStringLiteral("visible"), isExtruderVisible(id));
      legendItems_.append(row);
    }
  }
  else
  {
    m_legendType = 1;
    // Gradient legend titles carry the upstream unit suffix
    // (GCodeViewer.cpp:4615-4641). Speed values are mm/s (segment storage
    // is upstream mm/s), so the legend can never show the 60x mm/min scale.
    switch (mode)
    {
      case VT_Height:          m_legendGradTitle = tr("层高 (mm)"); break;
      case VT_Width:           m_legendGradTitle = tr("线宽 (mm)"); break;
      case VT_Speed:           m_legendGradTitle = tr("速度 (mm/s)"); break;
      case VT_Acceleration:    m_legendGradTitle = tr("加速度 (mm/s²)"); break;
      case VT_Flow:            m_legendGradTitle = tr("流量 (mm³/s)"); break;
      case VT_LayerTime:       m_legendGradTitle = tr("层耗时 (s)"); break;
      case VT_LayerTimeLog:    m_legendGradTitle = tr("层耗时 (log) (s)"); break;
      case VT_FanSpeed:        m_legendGradTitle = tr("风扇转速 (%)"); break;
      case VT_Temperature:     m_legendGradTitle = tr("温度 (℃)"); break;
      case VT_ActualSpeed:     m_legendGradTitle = tr("实际速度 (mm/s)"); break;
      case VT_Jerk:            m_legendGradTitle = tr("抖动 (mm/s)"); break;
      case VT_ActualFlow:      m_legendGradTitle = tr("实际流量 (mm³/s)"); break;
      case VT_PressureAdvance: m_legendGradTitle = tr("压力前进"); break;
      default:                 m_legendGradTitle = viewModes().value(mode); break;
    }

    int decimals = 0;
    switch (mode)
    {
      case VT_Height:
      case VT_Width:
      case VT_Flow:
      case VT_LayerTime:
      case VT_LayerTimeLog:
        decimals = 2;
        break;
      default:
        decimals = 0;
        break;
    }

    const QString minStr = (minV <= FLT_MAX) ? QString::number(minV, 'f', decimals) : QStringLiteral("--");
    const QString maxStr = (maxV >= -FLT_MAX) ? QString::number(maxV, 'f', decimals) : QStringLiteral("--");

    static const QColor kGradStart(11, 44, 122);
    static const QColor kGradEnd(148, 38, 22);

    m_legendGradMinLabel = minStr;
    m_legendGradMaxLabel = maxStr;
    m_legendGradMinColor = QStringLiteral("#%1%2%3")
        .arg(kGradStart.red(), 2, 16, QLatin1Char('0'))
        .arg(kGradStart.green(), 2, 16, QLatin1Char('0'))
        .arg(kGradStart.blue(), 2, 16, QLatin1Char('0'));
    m_legendGradMaxColor = QStringLiteral("#%1%2%3")
        .arg(kGradEnd.red(), 2, 16, QLatin1Char('0'))
        .arg(kGradEnd.green(), 2, 16, QLatin1Char('0'))
        .arg(kGradEnd.blue(), 2, 16, QLatin1Char('0'));

    m_legendGradientStops.clear();
    for (int step = 0; step < PreviewStyle::kRangeColorCount; ++step)
    {
      const float t = float(step) / float(PreviewStyle::kRangeColorCount - 1);
      const float value = minV + (maxV - minV) * t;
      QVariantMap stop;
      stop.insert(QStringLiteral("position"), t);
      stop.insert(QStringLiteral("color"),
                  PreviewStyle::colorHex({PreviewStyle::kRangeColors[step][0],
                                          PreviewStyle::kRangeColors[step][1],
                                          PreviewStyle::kRangeColors[step][2]}));
      stop.insert(QStringLiteral("value"), QString::number(value, 'f', decimals));
      m_legendGradientStops.append(stop);
    }

    legendItems_.append(legendItem(minStr, m_legendGradMinColor, 0));
    legendItems_.append(legendItem(maxStr, m_legendGradMaxColor, 0));
  }
}

QVariantList PreviewViewModel::tickMarks() const
{
  QVariantList result;
  for (const auto &tc : tickMarks_)
  {
    QVariantMap m;
    m[QStringLiteral("tick")] = tc.tick;
    m[QStringLiteral("type")] = static_cast<int>(tc.type);
    m[QStringLiteral("extruder")] = tc.extruder;
    m[QStringLiteral("color")] = tc.color;
    m[QStringLiteral("extra")] = tc.extra;
    result.append(m);
  }
  return result;
}

int PreviewViewModel::tickMarkCount() const { return tickMarks_.size(); }

int PreviewViewModel::initialExtruderId() const
{
  // IMSlider::draw_colored_band starts with the model's actual tool, which
  // need not be T0 even when only one spool was used.
  if (!activePackage_ || activePackage_->extruderUsedLength.isEmpty())
    return configuredToolIds_.value(0);
  const auto &usage = activePackage_->extruderUsedLength;
  if (usage.size() > 1)
  {
    for (const auto &segment : activeSegments())
    {
      if (segment.kind == PreviewKindExtrude && PreviewStyle::filamentSplitBucketForRole(segment.role) == 0)
        return segment.extruder_id;
    }
  }
  return usage.firstKey();
}

QVariantList PreviewViewModel::layerRailBands() const
{
  QVariantList out;
  if (!activePackage_ || layerCount_ <= 0)
    return out;

  int start = 0;
  QString color = extruderColor(initialExtruderId());
  const auto appendBand = [&](int end) {
    out.append(QVariantMap{{QStringLiteral("startLayer"), start},
                           {QStringLiteral("endLayer"), end},
                           {QStringLiteral("color"), color}});
  };
  QHash<int, QString> changedColors;
  for (const auto &tick : tickMarks_)
  {
    if (tick.tick < start || tick.tick >= layerCount_)
      continue;
    QString next;
    if (tick.type == OWzx::TickType::ColorChange && !tick.color.isEmpty())
    {
      next = tick.color;
      changedColors.insert(tick.extruder, next);
    }
    else if (tick.type == OWzx::TickType::ToolChange)
    {
      // TickCode is already zero-based. IMSlider::get_color_for_tool_change_tick
      // restores a previous color change on returning to that spool.
      next = changedColors.value(tick.extruder);
      if (next.isEmpty())
        next = !tick.color.isEmpty() && previewExtruderColors().size() <= 1
                   ? tick.color : extruderColor(tick.extruder);
    }
    else
      continue;
    if (tick.tick > start)
      appendBand(tick.tick - 1);
    start = tick.tick;
    color = next;
  }
  appendBand(layerCount_ - 1);
  return out;
}

QString PreviewViewModel::layerRailBadgeText(int layer, int units) const
{
  // Batch 4A (rail polish): the persistent handle callout — upstream renders
  // "layer / Z" beside each handle (get_label ltHeightWithLayer,
  // IMSlider.cpp:1773-1781); this badge carries the same two values as one
  // compact line that survives without hover.
  if (layer < 0 || layer >= layerCount_ || !activePackage_)
    return QString();
  const double zMm = double(layerZAt(layer));
  if (units == 1)
  {
    // Imperial: Z in inches, 2 decimals (m_label_koef inch conversion,
    // IMSlider inch mode).
    return QStringLiteral("L%1 · %2 in").arg(layer + 1).arg(zMm / 25.4, 0, 'f', 2);
  }
  return QStringLiteral("L%1 · %2 mm").arg(layer + 1).arg(zMm, 0, 'f', 2);
}

bool PreviewViewModel::canEditLayerInstructions() const
{
  if (externalGcodeReadOnly_ || !activePackage_ || !projectService_ || !sliceService_
      || projectService_->loadInFlight() || sliceService_->slicing() || sliceService_->exportBusy())
    return false;
  // An unbound processor payload has no plate result to race. A cached
  // package must still belong to this bed and this exact output.
  const int plate = projectService_->currentPlateIndex();
  return activePackage_->plateResultKey < 0
      || (projectService_->platePrintIndex(plate) == activePackage_->plateResultKey
          && sliceService_->resultPlateIndex() == plate
          && sliceService_->outputPath() == activePackage_->sourceGcodePath);
}

void PreviewViewModel::addPauseAtLayer(int layer)
{
  if (!canEditLayerInstructions()) return;
  for (const auto &tc : tickMarks_)
  {
    if (tc.tick == layer)
    {
      qWarning("addPauseAtLayer: tick already exists at layer %d", layer);
      return;
    }
  }
  OWzx::TickCode tc;
  tc.tick = layer;
  tc.type = OWzx::TickType::PausePrint;
  tickMarks_.append(tc);
  std::sort(tickMarks_.begin(), tickMarks_.end());
  writeTicksToModel();
  emit tickMarksChanged();
}

void PreviewViewModel::addCustomGcodeAtLayer(int layer, const QString &gcode)
{
  if (!canEditLayerInstructions()) return;
  for (const auto &tc : tickMarks_)
  {
    if (tc.tick == layer)
    {
      qWarning("addCustomGcodeAtLayer: tick already exists at layer %d", layer);
      return;
    }
  }
  OWzx::TickCode tc;
  tc.tick = layer;
  tc.type = OWzx::TickType::CustomGcode;
  tc.extra = gcode;
  tickMarks_.append(tc);
  std::sort(tickMarks_.begin(), tickMarks_.end());
  writeTicksToModel();
  emit tickMarksChanged();
}

void PreviewViewModel::removeTickAtLayer(int layer)
{
  if (!canEditLayerInstructions()) return;
  for (int i = 0; i < tickMarks_.size(); ++i)
  {
    if (tickMarks_[i].tick == layer)
    {
      tickMarks_.removeAt(i);
      writeTicksToModel();
      emit tickMarksChanged();
      return;
    }
  }
}

void PreviewViewModel::editCustomGcodeAtLayer(int layer, const QString &newGcode)
{
  if (!canEditLayerInstructions()) return;
  for (int i = 0; i < tickMarks_.size(); ++i)
  {
    if (tickMarks_[i].tick == layer)
    {
      tickMarks_[i].extra = newGcode;
      writeTicksToModel();
      emit tickMarksChanged();
      return;
    }
  }
  qWarning("editCustomGcodeAtLayer: no tick at layer %d", layer);
}

void PreviewViewModel::addFilamentChangeAtLayer(int layer, int extruderId)
{
  if (!canEditLayerInstructions()) return;
  for (const auto &tc : tickMarks_)
  {
    if (tc.tick == layer)
    {
      qWarning("addFilamentChangeAtLayer: tick already exists at layer %d", layer);
      return;
    }
  }
  OWzx::TickCode tc;
  tc.tick = layer;
  tc.type = OWzx::TickType::ToolChange;
  tc.extruder = extruderId;
  tickMarks_.append(tc);
  std::sort(tickMarks_.begin(), tickMarks_.end());
  writeTicksToModel();
  emit tickMarksChanged();
}

void PreviewViewModel::editFilamentChangeAtLayer(int layer, int extruderId)
{
  if (!canEditLayerInstructions()) return;
  for (auto &tc : tickMarks_)
  {
    if (tc.tick == layer && tc.type == OWzx::TickType::ToolChange)
    {
      if (tc.extruder == extruderId)
        return;
      tc.extruder = extruderId;
      writeTicksToModel();
      emit tickMarksChanged();
      return;
    }
  }
  qWarning("editFilamentChangeAtLayer: no ToolChange tick at layer %d", layer);
}

void PreviewViewModel::addColorChangeAtLayer(int layer, int extruder, const QString &color)
{
  if (!canEditLayerInstructions()) return;
  for (const auto &tc : tickMarks_)
  {
    if (tc.tick == layer)
    {
      qWarning("addColorChangeAtLayer: tick already exists at layer %d", layer);
      return;
    }
  }
  OWzx::TickCode tc;
  tc.tick = layer;
  tc.type = OWzx::TickType::ColorChange;
  tc.extruder = extruder;
  tc.color = color;
  tickMarks_.append(tc);
  std::sort(tickMarks_.begin(), tickMarks_.end());
  writeTicksToModel();
  emit tickMarksChanged();
}

void PreviewViewModel::editColorChangeAtLayer(int layer, int extruder, const QString &color)
{
  if (!canEditLayerInstructions()) return;
  for (auto &tc : tickMarks_)
  {
    if (tc.tick == layer && tc.type == OWzx::TickType::ColorChange)
    {
      if (tc.extruder == extruder && tc.color == color)
        return;
      tc.extruder = extruder;
      tc.color = color;
      writeTicksToModel();
      emit tickMarksChanged();
      return;
    }
  }
  qWarning("editColorChangeAtLayer: no ColorChange tick at layer %d", layer);
}

void PreviewViewModel::addTemplateAtLayer(int layer)
{
  if (!canEditLayerInstructions()) return;
  for (const auto &tc : tickMarks_)
  {
    if (tc.tick == layer)
    {
      qWarning("addTemplateAtLayer: tick already exists at layer %d", layer);
      return;
    }
  }
  OWzx::TickCode tc;
  tc.tick = layer;
  tc.type = OWzx::TickType::Template;
  tickMarks_.append(tc);
  std::sort(tickMarks_.begin(), tickMarks_.end());
  writeTicksToModel();
  emit tickMarksChanged();
}

bool PreviewViewModel::moveTick(int fromLayer, int toLayer)
{
  if (!canEditLayerInstructions()) return false;
  if (toLayer < 0 || toLayer >= layerCount_)
  {
    qWarning("moveTick: target layer %d out of range [0, %d)", toLayer, layerCount_);
    return false;
  }
  if (fromLayer == toLayer)
    return true;
  int fromIndex = -1;
  for (int i = 0; i < tickMarks_.size(); ++i)
  {
    if (tickMarks_[i].tick == fromLayer)
    {
      fromIndex = i;
      break;
    }
  }
  if (fromIndex < 0)
  {
    qWarning("moveTick: no tick at source layer %d", fromLayer);
    return false;
  }
  for (const auto &tc : tickMarks_)
  {
    if (tc.tick == toLayer)
    {
      qWarning("moveTick: target layer %d already occupied", toLayer);
      return false;
    }
  }
  tickMarks_[fromIndex].tick = toLayer;
  std::sort(tickMarks_.begin(), tickMarks_.end());
  writeTicksToModel();
  emit tickMarksChanged();
  return true;
}

QVariantMap PreviewViewModel::tickAtLayer(int layer) const
{
  for (const auto &tc : tickMarks_)
  {
    if (tc.tick == layer)
    {
      QVariantMap m;
      m[QStringLiteral("tick")] = tc.tick;
      m[QStringLiteral("type")] = static_cast<int>(tc.type);
      m[QStringLiteral("extruder")] = tc.extruder;
      m[QStringLiteral("color")] = tc.color;
      m[QStringLiteral("extra")] = tc.extra;
      return m;
    }
  }
  return QVariantMap();
}

void PreviewViewModel::clearAllTicks()
{
  if (!canEditLayerInstructions()) return;
  if (tickMarks_.isEmpty())
    return;
  tickMarks_.clear();
  writeTicksToModel();
  emit tickMarksChanged();
}

void PreviewViewModel::setUndoRedoManager(UndoRedoManager *manager)
{
  undoManager_ = manager;
}

void PreviewViewModel::writeTicksToModel()
{
  if (!projectService_ || !sliceService_)
    return;
  if (sliceService_->slicing())
    return;
  Slic3r::Model *model = projectService_->rawModel();
  if (!model)
    return;

  const int plate = projectService_->currentPlateIndex();
  const QVector<float> layerZs = activePackage_ ? activePackage_->layerZs : QVector<float>{};
  auto info = convertTicksToCustomGcodeInfo(tickMarks_, layerZs);
  const auto reconciled = ticksFromCustomGcodeInfo(info, layerZs);
  const auto previous = model->plates_custom_gcodes.find(plate);
  if (previous == model->plates_custom_gcodes.end() ? info.gcodes.empty() : previous->second == info)
  {
    tickMarks_ = reconciled;
    return;
  }

  tickMarks_ = reconciled;
  model->curr_plate_index = plate;
  const int printIndex = projectService_->platePrintIndex(plate);
  if (undoManager_ && printIndex >= 0) {
    auto refresh = [self = QPointer<PreviewViewModel>(this)](int changedPlate) {
      if (!self || !self->projectService_ || self->externalGcodeReadOnly_ || !self->activePackage_
          || self->projectService_->currentPlateIndex() != changedPlate)
        return;
      auto *rawModel = self->projectService_->rawModel();
      if (!rawModel)
        return;
      const auto &codes = rawModel->plates_custom_gcodes;
      const auto it = codes.find(changedPlate);
      self->tickMarks_ = it == codes.end() ? QList<OWzx::TickCode>{}
          : ticksFromCustomGcodeInfo(it->second, self->activePackage_->layerZs);
      emit self->tickMarksChanged();
    };
    undoManager_->push(new OWzx::LayerInstructionsCommand(
        projectService_, sliceService_, printIndex, std::move(info), std::move(refresh),
        tr("Edit layer instructions")));
  } else {
    model->plates_custom_gcodes[plate] = std::move(info);
  }

  // Retire the previous output even when a new dispatch is impossible.
  // Source-less primitives slice from the in-memory plate snapshot too.
  const int target = projectService_->plateIndexForPrintIndex(printIndex);
  if (target < 0)
    return;
  sliceService_->removePlateResult(target);
  if (projectService_->currentPlateIndex() != target || !projectService_->currentPlateCanSlice()
      || projectService_->plateObjectCount(target) == 0
      || projectService_->platePrintIndex(target) != printIndex)
    return;
  sliceService_->startSlice(projectService_->projectName());
}

bool PreviewViewModel::canExportToolpathsObj() const
{
  return activePackage_ && hasRenderablePreview_;
}

bool PreviewViewModel::exportToolpathsToObj(const QString &objPath)
{
  // The QML FileDialog hands over its selectedFile as a file:// URL string
  // (PreviewPage.qml; QML url values expose no toLocalFile()). Accept that
  // and a plain local path alike, decoding the URL to its local path once
  // here (same normalization as BackendDialogRouter), so CJK/space names
  // resolve for every caller.
  const QString resolved = OWzx::urlToLocalPath(objPath);
  if (!canExportToolpathsObj() || resolved.isEmpty() || toolpathsExportRunning_)
    return false;
  const QFileInfo info(resolved);
  if (info.suffix().compare(QStringLiteral("obj"), Qt::CaseInsensitive) != 0)
    return false;
  const QString mtlPath = info.dir().filePath(info.completeBaseName() + QStringLiteral(".mtl"));
  if (QFileInfo::exists(resolved) || QFileInfo::exists(mtlPath))
    return false;
  if (QFileInfo(resolved).absoluteFilePath() == QFileInfo(mtlPath).absoluteFilePath())
    return false;
  const auto pkg = activePackage_;
  const int loLayer = m_topLayerOnly ? 0 : currentLayerMin_;
  const int hiLayer = currentLayerMax_;
  const int cursorMove = currentMove_;
  toolpathsExportCancel_ = std::make_shared<std::atomic_bool>(false);
  const auto cancel = toolpathsExportCancel_;
  toolpathsExportRunning_ = true;
  toolpathsExportProgress_ = 0.0;
  emit toolpathsExportChanged();
  const QString tmpObj = resolved + QStringLiteral(".") + QString::number(quint64(QRandomGenerator::global()->generate64())) + QStringLiteral(".tmp");
  const QString tmpMtl = mtlPath + QStringLiteral(".") + QString::number(quint64(QRandomGenerator::global()->generate64())) + QStringLiteral(".tmp");
  toolpathsExportFuture_ = QtConcurrent::run(
      [pkg, loLayer, hiLayer, cursorMove, objPath = resolved, mtlPath, tmpObj, tmpMtl, cancel]() -> bool {
        std::vector<const OWzx::PreviewSegment *> segs;
        for (const auto &s : pkg->segments)
        {
          if (s.kind != 0 || s.isTravel || s.layer < loLayer || s.layer > hiLayer)
            continue;
          if (s.move > cursorMove)
            continue;
          const QVector3D d(s.x2 - s.x1, s.y2 - s.y1, s.z2 - s.z1);
          if (d.lengthSquared() < 1e-12f)
            continue;
          segs.push_back(&s);
        }
        if (segs.empty())
          return false;
        std::vector<std::array<float, 3>> colors;
        auto colorId = [&](float r, float g, float b) -> size_t {
          for (size_t i = 0; i < colors.size(); ++i)
            if (colors[i][0] == r && colors[i][1] == g && colors[i][2] == b) return i;
          colors.push_back({r, g, b});
          return colors.size() - 1;
        };
        QSaveFile objFile(tmpObj);
        if (!objFile.open(QIODevice::WriteOnly))
          return false;
        bool ok = true;
        {
        QTextStream os(&objFile);
        os << "# G-Code Toolpaths\n\nmtllib ./" << QFileInfo(mtlPath).fileName() << "\n";
        size_t vcount = 0;
        auto vert = [&](float x, float y, float z, float nx, float ny, float nz) {
          os << "v " << QString::number(x, 'g', 6) << ' ' << QString::number(y, 'g', 6) << ' '
             << QString::number(z, 'g', 6) << "\n";
          os << "vn " << QString::number(nx, 'g', 6) << ' ' << QString::number(ny, 'g', 6) << ' '
             << QString::number(nz, 'g', 6) << "\n";
          ++vcount;
          return vcount;
        };
        auto tri = [&](size_t a, size_t b, size_t c) {
          os << "f " << a << "//" << a << ' ' << b << "//" << b << ' ' << c << "//" << c << "\n";
        };
        const float capF = 0.25f;
        struct Axes { QVector3D fwd, right, up; };
        // Unit vector along v, or the null vector when v has no direction.
        // This is the pin's Eigen normalized(): every non-zero vector is
        // normalized. QVector3D::normalized()/normalize() also nulls (or
        // leaves unscaled) vectors below their fuzzy-zero length, which
        // would collapse the section of very short segments and of
        // near-reversal bisectors; above it the result is bit-identical.
        auto unit = [](const QVector3D &v) {
          const float len = std::sqrt(v.lengthSquared());
          return len > 0.0f ? v / len : QVector3D();
        };
        // segment_local_axes (GCodeViewer.cpp:2853-2860): right = forward x Z,
        // up = right x forward. A vertical forward has no right axis at the
        // pin (zero section); fall back to the Y axis so such a move still
        // exports a tube.
        auto axesOf = [unit](const QVector3D &a, const QVector3D &b) {
          Axes ax;
          ax.fwd = unit(b - a);
          ax.right = QVector3D::crossProduct(ax.fwd, QVector3D(0, 0, 1));
          if (ax.right.lengthSquared() < 1e-12f)
            ax.right = QVector3D::crossProduct(ax.fwd, QVector3D(0, 1, 0));
          ax.right = unit(ax.right);
          ax.up = unit(QVector3D::crossProduct(ax.right, ax.fwd));
          return ax;
        };
        struct CS { size_t right, top, left, bottom; };
        // Upstream cross_section() (GCodeViewer.cpp:2875-2887): one of the
        // four section corners right/top/left/bottom (a diamond with half
        // diagonals width/2 and height/2), c +/- dir * extent/2, carrying
        // its own outward face normal.
        auto vertAt = [&](const QVector3D &c, const QVector3D &dir, float extent) {
          const QVector3D p = c + dir * (extent * 0.5f);
          return vert(p.x(), p.y(), p.z(), dir.x(), dir.y(), dir.z());
        };
        // Ring order right/top/left/bottom is the winding every table below
        // (walls, caps, corner fan) is written against at the pin.
        auto ringAt = [&](const QVector3D &c, const QVector3D &right, const QVector3D &up, float w, float h) {
          CS cs;
          cs.right = vertAt(c, right, w);
          cs.top = vertAt(c, up, h);
          cs.left = vertAt(c, -right, w);
          cs.bottom = vertAt(c, -up, h);
          return cs;
        };
        auto connected = [](const OWzx::PreviewSegment *a, const OWzx::PreviewSegment *b) {
          const float dx = b->x1 - a->x2, dy = b->y1 - a->y2, dz = b->z1 - a->z2;
          return dx * dx + dy * dy + dz * dz < 1e-6f && b->kind == 0 && !b->isTravel;
        };
        // Pin chain semantics (ToolpathsObjExporter::export_segment,
        // GCodeViewer.cpp:2913-3033): a path start emits its start cap, a
        // joint emits the incoming segment's end ring (straight) or the
        // six-vertex corner (turn), and that ring is the next segment's start
        // ring; caps only at path ends. Vertex order per joint follows the
        // pin's export_vertex sequence.
        std::array<size_t, 4> prevEndRing{};
        bool havePrev = false;
        auto emitWalls = [&](const std::array<size_t, 4> &a, const std::array<size_t, 4> &b) {
          for (int k = 0; k < 4; ++k)
          {
            tri(a[size_t(k)], b[size_t(k)], b[size_t((k + 1) & 3)]);
            tri(a[size_t(k)], b[size_t((k + 1) & 3)], a[size_t((k + 1) & 3)]);
          }
        };
        for (size_t i = 0; i < segs.size() && ok; ++i)
        {
          if (cancel && cancel->load(std::memory_order_acquire)) { ok = false; break; }
          const auto &s = *segs[i];
          const QVector3D p1(s.x1, s.y1, s.z1), p2(s.x2, s.y2, s.z2);
          const Axes a12 = axesOf(p1, p2);
          const float w = s.width > 0 ? s.width : 0.4f;
          const float h = s.height > 0 ? s.height : 0.2f;
          const bool firstSeg = !havePrev;
          const bool last = i + 1 == segs.size() || !connected(&s, segs[i + 1]);
          const float *base = PreviewStyle::segmentBaseColor(s);
          os << "\nusemtl material_" << (colorId(base[0], base[1], base[2]) + 1) << "\n";
          std::array<size_t, 4> startRing;
          if (firstSeg)
          {
            // Starting cap (GCodeViewer.cpp:2920-2934): apex behind the start
            // ring, then the ring; the fan faces backwards, away from the
            // tube: (apex, ring[k], ring[k+1]).
            const QVector3D apex = p1 - a12.fwd * (capF * w);
            const size_t aid = vert(apex.x(), apex.y(), apex.z(), -a12.fwd.x(), -a12.fwd.y(), -a12.fwd.z());
            const CS r1 = ringAt(p1, a12.right, a12.up, w, h);
            startRing = {r1.right, r1.top, r1.left, r1.bottom};
            for (int k = 0; k < 4; ++k)
              tri(aid, startRing[size_t(k)], startRing[size_t((k + 1) & 3)]);
          }
          else
          {
            startRing = prevEndRing;
          }
          // Joint / end ring for this segment.
          std::array<size_t, 4> endRing;
          if (last)
          {
            // Ending cap (GCodeViewer.cpp:2936-2960): apex beyond the end
            // ring; the fan faces forward, (apex, ring[k+1], ring[k]), in the
            // pin's triangle order (left-top, top-right, right-bottom,
            // bottom-left).
            const QVector3D apex = p2 + a12.fwd * (capF * w);
            const size_t aid = vert(apex.x(), apex.y(), apex.z(), a12.fwd.x(), a12.fwd.y(), a12.fwd.z());
            const CS r2 = ringAt(p2, a12.right, a12.up, w, h);
            endRing = {r2.right, r2.top, r2.left, r2.bottom};
            emitWalls(startRing, endRing);
            for (const int k : {1, 0, 3, 2})
              tri(aid, endRing[size_t((k + 1) & 3)], endRing[size_t(k)]);
            havePrev = false;
          }
          else
          {
            const auto &nx = *segs[i + 1];
            const QVector3D np2(nx.x2, nx.y2, nx.z2);
            const Axes a23 = axesOf(p2, np2);
            const float dot = QVector3D::dotProduct(a12.fwd, a23.fwd);
            // corner_cross_section() (GCodeViewer.cpp:2901-2911): collinear
            // (within epsilon, which also covers the 180-degree reversal) is
            // Straight; otherwise the side is read off the turn direction.
            enum Corner { Straight, RightTurn, LeftTurn };
            Corner corner = Corner::Straight;
            if (std::abs(std::abs(dot) - 1.0f) >= 1e-4f)
            {
              const QVector3D cross = QVector3D::crossProduct(a12.fwd, a23.fwd);
              corner = QVector3D::dotProduct(a12.up, cross) < 0.0f ? Corner::RightTurn : Corner::LeftTurn;
            }
            if (corner == Corner::Straight)
            {
              // GCodeViewer.cpp:2967-2982: the plain incoming ring closes the
              // walls and is reused as the outgoing start ring.
              const CS ncs12 = ringAt(p2, a12.right, a12.up, w, h);
              endRing = {ncs12.right, ncs12.top, ncs12.left, ncs12.bottom};
              emitWalls(startRing, endRing);
            }
            else
            {
              // Turn joint: exactly the pin's six vertices, in its
              // export_vertex order (GCodeViewer.cpp:2984-3031). Left turn:
              // incoming outer wall corner, outer bisector apex (center of
              // the four-triangle outer fan), outgoing outer wall corner,
              // top, inner bisector (shared with the next ring), bottom.
              // Right turn: incoming outer wall corner, outer bisector apex,
              // inner bisector, top, outgoing outer wall corner, bottom.
              // The bisector of the two right axes (a degenerate sum falls
              // back to the incoming right axis) is taken around the incoming
              // up axis, as corner_cross_section().
              const QVector3D rbSum = a12.right + a23.right;
              const QVector3D rb = rbSum.lengthSquared() > 1e-12f ? unit(rbSum) : a12.right;
              if (corner == Corner::RightTurn)
              {
                const size_t v0 = vertAt(p2, -a12.right, w); // ncs12.left
                const size_t v1 = vertAt(p2, -rb, w); // ccs.left
                const size_t v2 = vertAt(p2, rb, w); // ccs.right
                const size_t v3 = vertAt(p2, a12.up, h); // ncs12.top
                const size_t v4 = vertAt(p2, -a23.right, w); // ncs23.left
                const size_t v5 = vertAt(p2, -a12.up, h); // ncs12.bottom
                emitWalls(startRing, {v2, v3, v0, v5});
                tri(v1, v0, v3);
                tri(v1, v3, v4);
                tri(v1, v4, v5);
                tri(v1, v5, v0);
                endRing = {v2, v3, v4, v5};
              }
              else
              {
                const size_t v0 = vertAt(p2, a12.right, w); // ncs12.right
                const size_t v1 = vertAt(p2, rb, w); // ccs.right
                const size_t v2 = vertAt(p2, a23.right, w); // ncs23.right
                const size_t v3 = vertAt(p2, a12.up, h); // ncs12.top
                const size_t v4 = vertAt(p2, -rb, w); // ccs.left
                const size_t v5 = vertAt(p2, -a12.up, h); // ncs12.bottom
                emitWalls(startRing, {v0, v3, v4, v5});
                tri(v1, v2, v3);
                tri(v1, v3, v0);
                tri(v1, v0, v5);
                tri(v1, v5, v2);
                endRing = {v2, v3, v4, v5};
              }
            }
            prevEndRing = endRing;
            havePrev = true;
          }
          if (os.status() != QTextStream::Ok) { ok = false; }
        }
        if (!ok || cancel->load(std::memory_order_acquire))
        {
          objFile.cancelWriting();
          return false;
        }
        if (os.status() != QTextStream::Ok) { objFile.cancelWriting(); return false; }
        os.flush();
        if (os.status() != QTextStream::Ok) { objFile.cancelWriting(); return false; }
        } // stream scope: flushes tail before commit
        QSaveFile mtlFile(tmpMtl);
        if (!mtlFile.open(QIODevice::WriteOnly))
        {
          objFile.cancelWriting();
          return false;
        }
        {
          QTextStream ms(&mtlFile);
          ms << "# G-Code Toolpaths Materials\n";
          for (size_t i = 0; i < colors.size(); ++i)
          {
            ms << "\nnewmtl material_" << (i + 1) << "\nKa 1 1 1\n";
            ms << "Kd " << QString::number(colors[i][0], 'g', 6) << ' ' << QString::number(colors[i][1], 'g', 6) << ' '
               << QString::number(colors[i][2], 'g', 6) << "\nKs 0 0 0\n";
            if (cancel && cancel->load(std::memory_order_acquire)) { mtlFile.cancelWriting(); objFile.cancelWriting(); return false; }
          }
        }
        if (!mtlFile.commit())
        {
          objFile.cancelWriting();
          QFile::remove(tmpMtl);
          return false;
        }
        if (!objFile.commit())
        {
          QFile::remove(tmpMtl);
          return false;
        }
        // Publish owned pair only: rename obj first; on failure remove ONLY tmp files.
        if (QFileInfo::exists(objPath) || QFileInfo::exists(mtlPath))
        {
          QFile::remove(tmpObj);
          QFile::remove(tmpMtl);
          return false;
        }
        if (!QFile::rename(tmpObj, objPath))
        {
          QFile::remove(tmpObj);
          QFile::remove(tmpMtl);
          return false;
        }
        if (!QFile::rename(tmpMtl, mtlPath))
        {
          QFile::remove(tmpMtl);
          QFile::remove(objPath);
          return false;
        }
        return true;
      });
  (void)toolpathsExportFuture_.then(this, [this](bool ok) {
    toolpathsExportRunning_ = false;
    toolpathsExportProgress_ = ok ? 1.0 : 0.0;
    emit toolpathsExportChanged();
  });
  return true;
}

void PreviewViewModel::cancelToolpathsExport()
{
  if (toolpathsExportCancel_)
    toolpathsExportCancel_->store(true, std::memory_order_release);
}
