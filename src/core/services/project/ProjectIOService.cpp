// X3 (ObjectList::boolean combine): the CSGMesh headers pull oneTBB, whose
// profiling.h uses `emit` as an identifier - Qt's empty `emit` macro (defined
// by ProjectService.h -> QObject and every Qt header after it) breaks it
// (C2059 inside tbb/profiling.h). This file cannot use the CameraStream.cpp-
// style `#undef emit` (it writes `emit projectChanged()` throughout), so the
// TBB-touching headers are included BEFORE any Qt-bearing header instead.
#include <libslic3r/Point.hpp>                          // Transform3f/Eigen aliases
#include <libslic3r/CSGMesh/ModelToCSGMesh.hpp>        // X3: model_to_csgmesh
#include <libslic3r/CSGMesh/PerformCSGMeshBooleans.hpp> // X3: mcut CSG union

#include "core/services/MultipartPrompt.h"
#include "core/services/ProjectService.h"
#include "core/services/project/PrimitiveGeometry.h"
#include "core/services/project/ProjectServiceInternal.h"
#include "core/services/project/PlateArchiveMembers.h"
#include "core/services/project/BinaryStlFastReader.h"
#include "core/rendering/SceneRenderStore.h"
#include "core/services/StepMeshPrompt.h"

#include "core/util/PrintableArea.h"  // owzx::flatPointCoords (MP8 bed geometry parse)

#include "core/services/PresetService.h"  // G-13: project-embedded presets

#include <QFileInfo>
#include <QFile>
#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QDebug>
#include <QVariant>
#include <QSet>
#include <QRegularExpression>
#include <QStringDecoder>
#include "core/services/project/ObjColorImport.h"
#include <QTemporaryDir>
#include "core/util/LocalPath.h"
#include "core/util/RuntimeResources.h"
#include <QTemporaryFile>
#include <QDataStream>
#include <QImage>
#include <QPainter>
#include <QBuffer>
#include <QThread>
#include <algorithm>
#include <map>
#include <QMetaObject>
#include <QPointer>
#include <QCoreApplication>
#include <QDateTime>
#include <QFutureWatcher>
#include <QPromise>
#include <QtConcurrent/QtConcurrentRun>
#include <limits>
#include <cstdint>
#include <set>
#include <unordered_set>
#include <QtMath>
#include <cmath>

#include <libslic3r/Model.hpp>
#include <libslic3r/Preset.hpp>  // G-13: project-embedded presets
#include <libslic3r/Utils.hpp>
#include <libslic3r/TriangleMesh.hpp>
#include <libslic3r/TriangleMeshDeal.hpp>
#include <libslic3r/TriangleSelector.hpp>
#include <libslic3r/QuadricEdgeCollapse.hpp>
#include <libslic3r/Format/3mf.hpp>
#include <libslic3r/Format/bbs_3mf.hpp>
#include <libslic3r/Format/DRC.hpp>
#include <libslic3r/Format/STL.hpp>
#include <libslic3r/PrintConfig.hpp>
#include <libslic3r/Emboss.hpp>
#include <libslic3r/TextConfiguration.hpp>
#include <libslic3r/Orient.hpp>
#include <libslic3r/ModelArrange.hpp>
#include <libslic3r/Arrange.hpp>
#include <libslic3r/ClipperUtils.hpp>
#include <libslic3r/GCode/WipeTower.hpp>
#include <libslic3r/TriangleMeshSlicer.hpp>
#include <libslic3r/MeshBoolean.hpp>
#include <libslic3r/Geometry.hpp>
#include <libslic3r/CutUtils.hpp>
#include <libslic3r/Semver.hpp>
#include <libslic3r/SLA/Hollowing.hpp>   // Phase HOLLOW: sla::DrainHole for hollow gizmo
#include <libslic3r/miniz_extension.hpp>  // Phase 97: open_zip_reader/close_zip_reader for thumbnail extraction
#include <cstring> // memcpy
#ifdef Q_OS_WIN
#include <boost/nowide/filesystem.hpp>
#include <stdexcept>
#endif

// Phase 97 (THUMBRT-01): forward declaration -- the definition (with full
// root-cause writeup) is below near qimageToThumbnailData. The model-load
// read blocks (loadFile/loadProject) call it before the definition site.

using namespace OWzx::ProjectInternal;

#ifdef Q_OS_WIN
// Match OrcaSlicer.cpp before any project workers start. The 3MF writer
// opens its temporary file with Nowide, then renames it with Boost.Filesystem.
// Both must interpret the same path bytes as UTF-8.
static void initializeSlic3rFilesystem()
{
  try {
    boost::nowide::nowide_filesystem();
  } catch (const std::runtime_error &error) {
    qFatal("Cannot initialize UTF-8 filesystem paths for libslic3r: %s", error.what());
  }
}
Q_COREAPP_STARTUP_FUNCTION(initializeSlic3rFilesystem)
#endif

// Phase 236 (DLG-03): static helpers shared by the archive/3MF/mtl readers
// below. All read through the miniz wrapper already used for plate
// thumbnails (open_zip_reader/close_zip_reader).
namespace
{
  // ZIP entry names written by Chinese-Windows archivers carry GBK bytes
  // without the UTF-8 flag (bit 11); miniz hands back the raw bytes, so a
  // plain fromUtf8() mojibakes them and a later locate-by-name misses.
  // Valid UTF-8 (flagged or not) decodes as UTF-8; anything else goes
  // through GB18030, which covers the GBK/CP936 repertoire such archives use.
  bool isValidUtf8ForArchiveName(const QByteArray &bytes)
  {
    const auto *p = reinterpret_cast<const unsigned char *>(bytes.constData());
    const int n = bytes.size();
    for (int i = 0; i < n;)
    {
      const unsigned char c = p[i];
      if (c < 0x80)
      {
        ++i;
        continue;
      }
      int extra = 0;
      unsigned int codePoint = 0;
      unsigned int minimum = 0;
      if ((c & 0xE0) == 0xC0)
      {
        extra = 1;
        codePoint = c & 0x1F;
        minimum = 0x80;
      }
      else if ((c & 0xF0) == 0xE0)
      {
        extra = 2;
        codePoint = c & 0x0F;
        minimum = 0x800;
      }
      else if ((c & 0xF8) == 0xF0)
      {
        extra = 3;
        codePoint = c & 0x07;
        minimum = 0x10000;
      }
      else
      {
        return false;
      }
      if (i + extra >= n)
        return false;
      for (int k = 1; k <= extra; ++k)
      {
        if ((p[i + k] & 0xC0) != 0x80)
          return false;
        codePoint = (codePoint << 6) | (p[i + k] & 0x3F);
      }
      if (codePoint < minimum || codePoint > 0x10FFFF || (codePoint >= 0xD800 && codePoint <= 0xDFFF))
        return false;
      i += extra + 1;
    }
    return true;
  }

  QString decodeArchiveEntryName(const QByteArray &raw)
  {
    if (isValidUtf8ForArchiveName(raw))
      return QString::fromUtf8(raw);
    QStringDecoder gb18030(QStringLiteral("GB18030"));
    if (gb18030.isValid())
    {
      const QString decoded = gb18030(raw);
      if (!decoded.isEmpty())
        return decoded;
    }
    return QString::fromUtf8(raw);
  }

  // Extensions considered importable models inside an archive (upstream
  // FileArchiveDialog.cpp:218 regex ".*[.](stl|obj|amf|3mf|step|stp)",
  // std::regex::icase), extended for GLB geometry.
  bool isArchiveModelEntry(const QString &name)
  {
    const QString lowered = name.toLower();
    return lowered.endsWith(QStringLiteral(".stl")) || lowered.endsWith(QStringLiteral(".obj")) ||
           lowered.endsWith(QStringLiteral(".3mf")) || lowered.endsWith(QStringLiteral(".amf")) ||
           lowered.endsWith(QStringLiteral(".glb")) || lowered.endsWith(QStringLiteral(".step")) ||
           lowered.endsWith(QStringLiteral(".stp"));
  }

  QByteArray extractZipEntry(const QString &archivePath, const QString &entryName, qint64 maxSize)
  {
    mz_zip_archive archive;
    mz_zip_zero_struct(&archive);
    if (!Slic3r::open_zip_reader(&archive, QDir::toNativeSeparators(archivePath).toStdString()))
      return {};
    QByteArray payload;
    const int index = mz_zip_reader_locate_file(&archive, entryName.toStdString().c_str(), nullptr, 0);
    if (index >= 0)
    {
      mz_zip_archive_file_stat stat;
      if (mz_zip_reader_file_stat(&archive, static_cast<mz_uint>(index), &stat) &&
          stat.m_uncomp_size <= static_cast<mz_uint64>(maxSize))
      {
        payload.resize(int(stat.m_uncomp_size));
        if (!mz_zip_reader_extract_to_mem(&archive, static_cast<mz_uint>(index),
                                          payload.data(), payload.size(), 0))
          payload.clear();
      }
    }
    Slic3r::close_zip_reader(&archive);
    return payload;
  }

} // namespace

namespace OWzx::ProjectInternal
{
  // Reads the generator/application version recorded in a 3MF (upstream
  // bbs_3mf.cpp:3639 Application tag, value like "OrcaSlicer-2.2.0").
  QString read3mfGeneratorVersion(const QString &archivePath)
  {
    static const QRegularExpression appTag(
        QStringLiteral("<metadata[^>]*name\\s*=\\s*[\"']Application[\"'][^>]*>([^<]+)<"));
    for (const char *entry : {"3D/3dmodel.model", "Metadata/Slic3r_PE_model.config"})
    {
      const QByteArray xml = extractZipEntry(archivePath, QString::fromLatin1(entry), 8 * 1024 * 1024);
      if (xml.isEmpty())
        continue;
      const QRegularExpressionMatch match = appTag.match(QString::fromUtf8(xml));
      if (match.hasMatch())
        return match.captured(1).trimmed();
    }
    return {};
  }
} // namespace OWzx::ProjectInternal

// A desktop .3mf can also be a plain mesh. Inspect the directory only,
// without unpacking a preset or changing the user's current workspace.
bool ProjectService::hasProjectSettings(const QString &archivePath)
{
  if (!OWzx::isProjectArchivePath(archivePath))
    return false;
  mz_zip_archive archive;
  mz_zip_zero_struct(&archive);
  if (!Slic3r::open_zip_reader(&archive, QDir::toNativeSeparators(archivePath).toStdString()))
    return false;
  const bool project = mz_zip_reader_locate_file(&archive, "Metadata/project_settings.config",
                                                nullptr, 0) >= 0;
  Slic3r::close_zip_reader(&archive);
  return project;
}

QStringList ProjectService::listArchiveEntries(const QString &archivePath)
{
  // Phase 236 (DLG-03): upstream FileArchiveDialog enumerates the archive's
  // importable models for its tree view. Central-directory only — no
  // extraction happens here.
  QStringList entries;
  mz_zip_archive archive;
  mz_zip_zero_struct(&archive);
  if (!Slic3r::open_zip_reader(&archive, QDir::toNativeSeparators(archivePath).toStdString()))
    return entries;
  const mz_uint count = mz_zip_reader_get_num_files(&archive);
  for (mz_uint i = 0; i < count; ++i)
  {
    mz_zip_archive_file_stat stat;
    if (!mz_zip_reader_file_stat(&archive, i, &stat))
      continue;
    // Directory entries end with '/' and carry the directory attribute.
    if (stat.m_is_directory)
      continue;
    const QString name = decodeArchiveEntryName(QByteArray(stat.m_filename));
    // Filter out macOS resource-fork entries (upstream FileArchiveDialog.cpp:228-230
    // skips every path starting with "__MACOSX").
    if (name.startsWith(QStringLiteral("__MACOSX")))
      continue;
    if (isArchiveModelEntry(name))
      entries.append(name);
  }
  Slic3r::close_zip_reader(&archive);
  return entries;
}

QString ProjectService::extractArchiveEntry(const QString &archivePath, const QString &entryName,
                                                const QString &destDir)
{
  // Phase 236 (DLG-03): extract one selected model file so loadFile() can
  // import it through the normal path (upstream FileArchiveDialog imports
  // the checked entries).
  if (archivePath.isEmpty() || entryName.isEmpty() || destDir.isEmpty())
    return {};
  QDir dir(destDir);
  if (!dir.mkpath(QStringLiteral(".")))
    return {};
  const QFileInfo info(entryName);
  const QString baseName = info.fileName().isEmpty() ? QStringLiteral("entry") : info.fileName();
  const QString destPath = dir.filePath(baseName);
  mz_zip_archive archive;
  mz_zip_zero_struct(&archive);
  if (!Slic3r::open_zip_reader(&archive, QDir::toNativeSeparators(archivePath).toStdString()))
    return {};
  QString result;
  // Match on the decoded display name: a GBK-encoded entry's raw bytes
  // never equal the UTF-8 bytes of its decoded QString name, so
  // mz_zip_reader_locate_file() would miss it. Fall back to the raw locate
  // for callers that pass an already-raw name.
  int index = -1;
  const mz_uint count = mz_zip_reader_get_num_files(&archive);
  for (mz_uint i = 0; i < count; ++i)
  {
    mz_zip_archive_file_stat stat;
    if (!mz_zip_reader_file_stat(&archive, i, &stat))
      continue;
    if (decodeArchiveEntryName(QByteArray(stat.m_filename)) == entryName)
    {
      index = int(i);
      break;
    }
  }
  if (index < 0)
    index = mz_zip_reader_locate_file(&archive, entryName.toStdString().c_str(), nullptr, 0);
  if (index >= 0)
  {
    if (Slic3r::extract_zip_entry_to_file(&archive, static_cast<mz_uint>(index),
                                          QDir::toNativeSeparators(destPath).toStdString()))
      result = destPath;
  }
  Slic3r::close_zip_reader(&archive);
  return result;
}

bool ProjectService::loadFile(const QString &filePath)
{
  return loadFileImpl(filePath, false);
}

bool ProjectService::loadFileForEditor(const QString &filePath)
{
  return loadFileImpl(filePath, true);
}

QString ProjectService::calibrationSource() const
{
  if (calibrationSource_.isEmpty() || !sourceFilePath_.isEmpty() || !currentProjectPath_.isEmpty()
      || !modelCount() || calibrationFingerprint_ != projectStateFingerprint())
    return {};
  return calibrationSource_;
}

bool ProjectService::loadCalibrationModel(const QString &filePath, const QString &expectedSource)
{
  if (!currentProjectPath_.isEmpty() || plateCount() > 1
      || (modelCount() == 0 && (hasPlateEdits() || !sourceFilePath_.isEmpty()))
      || (modelCount() > 0 && (expectedSource.isEmpty() || expectedSource != calibrationSource())))
    return false;
  return loadFileImpl(filePath, true, CalibrationImport{expectedSource, projectStateFingerprint()});
}

void ProjectService::cancelCalibrationLoad()
{
  // Completion slots can start another import before the calibration
  // controller sees loadFinished. Never cancel that replacement.
  if (const auto candidate = calibrationCancelFlag_.lock(); candidate && candidate == activeCancelFlag_)
    candidate->store(true);
}

bool ProjectService::loadFileImpl(const QString &filePath, bool prepareScene,
                                  std::optional<CalibrationImport> calibration)
{
  if (loading_ || activeCancelFlag_)
  {
    lastError_ = tr("已有任务正在加载");
    emit projectChanged();
    return false;
  }
  // U8 复核（阻塞 1）: 与 saving_ 单槽对称——保存 worker 在飞时拒绝导入。
  // loadFile 的交付会把 sourceFilePath_ 盖成导入路径；若这发生在保存交付
  // 之前，保存交付再把旧路径盖回来，正好复现忙拒绝要消灭的『陈旧状态覆盖
  // 新状态』。U8 前该交织被同步保存的 GUI 阻塞排除。
  if (saving_)
  {
    lastError_ = saveBusyReason();
    emit projectChanged();
    return false;
  }

  QFileInfo fi(filePath);
  if (!fi.exists())
  {
    lastError_ = tr("文件不存在: %1").arg(filePath);
    qWarning() << lastError_;
    emit projectChanged();
    return false;
  }

  qInfo("[ProjectService] import start path=%s ext=%s",
        fi.absoluteFilePath().toUtf8().constData(),
        fi.suffix().toUtf8().constData());

  loading_ = true;
  lastLoadCanceled_ = false;
  loadProgress_ = 0;
  activeCancelFlag_ = std::make_shared<std::atomic_bool>(false);
  const auto cancelFlag = activeCancelFlag_;
  // Plate metadata is outside the model fingerprint. Watch document edits
  // through the last synchronous progress notification, before adoption.
  QMetaObject::Connection editGuard;
  if (calibration) {
    calibrationCancelFlag_ = cancelFlag;
    editGuard = connect(this, &ProjectService::projectChanged, this,
                        [cancelFlag] { cancelFlag->store(true); }, Qt::SingleShotConnection);
  }
  emit loadingChanged();
  emit loadProgressChanged();

  const QString localPath = fi.absoluteFilePath();
  const QPointer<ProjectService> receiver(this);

  const std::shared_ptr<StepMeshPrompt> stepPrompt = stepMeshPrompt_;
  const std::shared_ptr<MultipartPrompt> multipartPrompt = multipartPrompt_;

  struct FileLoadResult {
    std::unique_ptr<Slic3r::Model> loadedModel;
    std::shared_ptr<const OWzx::ObjColor::Import> objColors;
    std::vector<std::shared_ptr<const OWzx::MeshChunk>> prepared;
    int removedZeroVolume = 0;
    bool ok = false;
    QString errorText;
    QString loadedProjectName;
    int loadedPlateCount = 0;
    QStringList loadedPlateNames;
    QList<QList<int>> loadedPlateObjectIndices;
    QList<QList<std::pair<int, int>>> loadedPlateInstancePairs;
    bool loadedRealPlateData = false;
    int loadedBedWidthMm = 0;
    int loadedBedDepthMm = 0;
    QVariantList embeddedPayload;
    QVariantMap selectionPayload;
    OwzxPlateFilamentStates persistedFilamentStates;
    QList<bool> pendingLocked;
    QList<int> pendingBedType;
    QList<int> pendingPrintSeq;
    QList<int> pendingSpiral;
    QList<QList<int>> pendingFirstLayerSeq;
    QList<QList<int>> pendingOtherLayersSeq;
    QList<int> pendingOtherLayersSeqNums;
    QList<QImage> pendingThumbnails;
    QList<QList<int>> pendingFilamentMaps;
    QList<int> pendingFilamentMapMode;
    QList<QList<int>> pendingFilamentNozzleMaps;
    QList<QList<int>> pendingFilamentVolumeMaps;
    QList<QString> pendingImexModes;
    QList<QString> pendingImexHeadMaps;
  };

  auto *watcher = new QFutureWatcher<FileLoadResult>(this);
  connect(this, &QObject::destroyed, watcher, [cancelFlag] {
    if (cancelFlag)
      cancelFlag->store(true);
  });
  connect(watcher, &QFutureWatcherBase::progressValueChanged, this,
          [receiver, watcher, cancelFlag](int percent) {
            const auto current = [&] {
              return receiver && receiver->loading_ && receiver->activeCancelFlag_ == cancelFlag && !cancelFlag->load();
            };
            if (!current())
              return;
            const int value = qBound(receiver->loadProgress_, percent, 99);
            const QString stage = watcher->progressText();
            if (receiver->loadProgress_ != value) {
              receiver->loadProgress_ = value;
              emit receiver->loadProgressChanged();
            }
            if (current())
              emit receiver->loadProgressUpdated(value, stage);
          }, Qt::QueuedConnection);

  auto readWork = [localPath, cancelFlag, stepPrompt, multipartPrompt, prepareScene, calibration](QPromise<FileLoadResult> &promise) {
    promise.setProgressRange(0, 100);
    auto loadedModel = std::make_unique<Slic3r::Model>();
    OWzx::ObjColor::Sources objSources;
    std::shared_ptr<const OWzx::ObjColor::Import> objColors;
    std::vector<std::shared_ptr<const OWzx::MeshChunk>> prepared;
    std::string err;
    int loadedPlateCount = 0;
    Slic3r::PlateDataPtrs plateDataList;
    QStringList loadedPlateNames;
    QList<QList<int>> loadedPlateObjectIndices;
    // MP8 (dev plan 多盘 2026-10-20): true instance-level membership
    // (PlateData::objects_and_instances pairs) -- the object-index list
    // above collapses an object that spans several plates onto whichever
    // plate was read first (upstream reload_all_objects rebuilds from the
    // full per-instance set, PartPlate.cpp:6532-6689).
    QList<QList<std::pair<int, int>>> loadedPlateInstancePairs;
    // MP8: true only when the archive carried a real <plate> list -- the
    // single-plate FALLBACK below also sets loadedPlateCount=1, and treating
    // that as "has plate data" skips the plain-import auto-arrange (which is
    // also what ever set the plate-list bed size, so the size stayed 0 and
    // every position decode collapsed onto plate 0).
    bool loadedRealPlateData = false;
    int removedZeroVolume = 0;
    // MP8: the embedded bed geometry (upstream load_project ->
    // set_bed_shape, Plater.cpp:12996-12998) -- without it the imported
    // plate list keeps a zero size and every position decode collapses
    // onto plate 0, wiping the restored multi-plate membership.
    int loadedBedWidthMm = 0;
    int loadedBedDepthMm = 0;
    // G-11: per-plate state is collected into WORKER-LOCAL containers and
    // handed to the GUI thread through the delivery-lambda capture. The
    // receiver's pendingPlate* members are plain QList/QImage (non-atomic);
    // writing them directly from this thread raced any concurrent GUI read
    // (e.g. cancelLoad path).
    OwzxPlateFilamentStates persistedFilamentStates;
    QList<bool> pendingLocked;
    QList<int> pendingBedType;
    QList<int> pendingPrintSeq;
    QList<int> pendingSpiral;
    QList<QList<int>> pendingFirstLayerSeq;
    QList<QList<int>> pendingOtherLayersSeq;
    QList<int> pendingOtherLayersSeqNums;
    QList<QImage> pendingThumbnails;
    QList<QList<int>> pendingFilamentMaps;
    QList<int> pendingFilamentMapMode;
    QList<QList<int>> pendingFilamentNozzleMaps;
    QList<QList<int>> pendingFilamentVolumeMaps;
    QList<QString> pendingImexModes;
    QList<QString> pendingImexHeadMaps;
    QVariantList embeddedPayload;  // G-13: filled in the plate-data block below
    QVariantMap selectionPayload;  // C6: project preset selection + slot colours

    // Report progress via QPromise so QFutureWatcher delivers updates on the
    // GUI thread without dereferencing receiver from this worker thread.
    const auto report = [&promise, cancelFlag](int percent, const QString &stage) {
      if (cancelFlag->load())
        return;
      promise.setProgressValueAndText(qBound(0, percent, 99), stage);
    };
    Slic3r::Import3mfProgressFn progressFn = [report, cancelFlag](int import_stage, int current, int total, bool &cancel) {
      cancel = cancelFlag->load();
      int progress = 0;
      if (total > 0)
      {
        progress = int((double(current) * 100.0) / double(total));
      }
      report(archiveReadProgress(import_stage, progress), importStageToText(import_stage));
    };

    bool ok = false;
    try
    {
      report(10, QObject::tr("读取数据"));

      const Slic3r::LoadStrategy loadStrategy =
          Slic3r::LoadStrategy::AddDefaultInstances | Slic3r::LoadStrategy::LoadModel;
      // TEMP-PROF (import breakdown): remove after the 27s-import investigation
      const auto prof_t0 = std::chrono::steady_clock::now();
      auto prof_mark = [&prof_t0](const char *what) {
        const double ms = std::chrono::duration<double, std::milli>(
                              std::chrono::steady_clock::now() - prof_t0)
                              .count();
        qInfo("[import-prof] %-42s %10.0f ms", what, ms);
      };
      prof_mark("start");
      bool stepCancelled = false;
      Slic3r::Model loaded;
      if (isStepModelPath(localPath)) {
        // Upstream Plater::load_files wires the STEP progress dialog the
        // same way: stage bases 5/30/60 interpolated by current/total
        // within the stage (Plater.cpp step_percent), and the dialog's
        // Cancel answers through the callback's cancel flag.
        const Slic3r::ImportStepProgressFn stepProgressFn =
            [report, cancelFlag](int stage, int current, int total, bool &cancel) {
          cancel = cancelFlag && cancelFlag->load();
          static const int stageBase[] = {5, 30, 60, 100};
          const int clampedStage = qBound(0, stage, 2);
          int progress = stageBase[clampedStage];
          if (total > 0)
            progress += (stageBase[clampedStage + 1] - stageBase[clampedStage]) * current / total;
          const QString stageText = clampedStage == 0 ? QObject::tr("读取 STEP 文件")
                                    : clampedStage == 1 ? QObject::tr("构建实体")
                                                        : QObject::tr("生成网格");
          report(progress * 7 / 10, stageText);
        };
        loaded = readStepModel(localPath, loadStrategy, stepPrompt, &stepCancelled, stepProgressFn);
      } else if (prepareScene && !calibration
                 && QFileInfo(localPath).suffix().compare(QStringLiteral("obj"), Qt::CaseInsensitive) == 0) {
        loaded = OWzx::ObjColor::read(localPath, objSources, *cancelFlag);
      } else if (!tryReadBinaryStlFast(localPath, loadStrategy, loaded, cancelFlag)) {
        if (cancelFlag && cancelFlag->load()) {
          loaded = Slic3r::Model();
        } else {
          // STL, OBJ and DRC readers split object names on DIR_SEPARATOR.
          // A Qt "/" on Windows would leak the absolute path into M486.
          loaded = Slic3r::Model::read_from_file(QDir::toNativeSeparators(localPath).toStdString(),
                                                 nullptr,
                                                 nullptr,
                                                 loadStrategy,
                                                 &plateDataList,
                                                 nullptr,
                                                 nullptr,
                                                 nullptr,
                                                 progressFn);
        }
      }
      prof_mark("read_from_file done");
      // StepMeshDialog Cancel rides the existing cancel delivery.
      if (stepCancelled && cancelFlag)
        cancelFlag->store(true);
      *loadedModel = std::move(loaded);
      // Plater::open_3mf_file (LoadGeometry): the editor import entry
      // adds objects, even when the reader also returned the source plates.
      // Only loadProject may install another document in the live editor.
      const bool geometryOnly = prepareScene && !calibration;
      if (geometryOnly && !plateDataList.empty())
        Slic3r::release_PlateData_list(plateDataList);
      prof_mark("model moved");
      // Upstream add_model multi-part confirm: asked once here, on the
      // already-parsed model (no reparse), before plate post-processing
      // walks the objects. The prompt blocks this worker thread until
      // answered, like the STEP mesh prompt. Skipped only when the file
      // loaded as a project (plate data present), mirroring upstream
      // is_project_file (set only on the type_3mf load_config path) — a
      // plain model file (.amf, model .3mf) still asks.
      if (plateDataList.empty()
          && loadedModel->looks_like_multipart_object()
          && multipartPrompt->ask(QFileInfo(localPath).fileName(), int(loadedModel->objects.size())))
      {
        loadedModel->convert_multipart_object(1);
        if (!objSources.empty())
          loadedModel->add_default_instances();
      }
      // Clean the candidate before indexing plates or adopting any geometry.
      // A file with no printable objects must leave the live document intact.
      if (prepareScene && !calibration && plateDataList.empty())
        removedZeroVolume = loadedModel->removed_objects_with_zero_volume();
      // MP8: the bed geometry comes from the archive's project_settings
      // overlay (narrow miniz read), not a LoadConfig parse.
      if (!plateDataList.empty())
        extractBedGeometryFrom3mf(localPath, loadedBedWidthMm, loadedBedDepthMm);
      prof_mark("bed geometry done");

      if (!loadedModel->objects.empty())
      {
        bool hasGeometry = false;
        for (const auto *obj : loadedModel->objects)
        {
          if (!obj)
            continue;
          for (const auto *vol : obj->volumes)
          {
            if (!vol)
              continue;
            const auto &its = vol->mesh().its;
            if (!its.vertices.empty() && !its.indices.empty())
            {
              hasGeometry = true;
              break;
            }
          }
          if (hasGeometry)
            break;
        }

        if (!hasGeometry)
        {
          err = "model has no renderable mesh data";
          ok = false;
        }
        else
        {
          ok = true;
          loadedPlateCount = int(plateDataList.size());
          loadedRealPlateData = !plateDataList.empty();

          // v3.0 Phase 18 (D-12): capture locked + bed-type + print-seq + spiral from
          // PlateData onto the receiver so the later rebuild lambda can restore them.
          pendingLocked.clear();
          pendingBedType.clear();
          pendingPrintSeq.clear();
          pendingSpiral.clear();
          pendingFirstLayerSeq.clear();   // v5.16 (PLATE-03)
          pendingOtherLayersSeq.clear();  // v5.16 (PLATE-03)
          pendingOtherLayersSeqNums.clear(); // v5.16 (PLATE-03)
          pendingThumbnails.clear();  // v3.2 Phase 30 (THUMB-02)
      pendingFilamentMaps.clear();   // v3.2 Phase 31 (FMAP-02)
      pendingFilamentMapMode.clear(); // v3.2 Phase 31 (FMAP-02)
          pendingFilamentMaps.clear();   // v3.2 Phase 31 (FMAP-02)
          pendingFilamentMapMode.clear(); // v3.2 Phase 31 (FMAP-02)

          if (!geometryOnly) {
            persistedFilamentStates = readOwzxPlateFilamentStates(localPath);
            embeddedPayload = readProjectEmbeddedPresets(localPath);
            selectionPayload = readProjectPresetSelection(localPath);
          }
          if (!plateDataList.empty())
          {
            loadedPlateNames.reserve(loadedPlateCount);
            loadedPlateObjectIndices.reserve(loadedPlateCount);
            loadedPlateInstancePairs = plateArchiveMembers(*loadedModel, plateDataList);
            for (int plateIdx = 0; plateIdx < loadedPlateCount; ++plateIdx)
            {
              const auto *plate = plateDataList[size_t(plateIdx)];
              const QString plateName = (plate && !plate->plate_name.empty())
                                            ? QString::fromStdString(plate->plate_name)
                                            : QObject::tr("平板 %1").arg(plateIdx + 1);
              loadedPlateNames << plateName;

              pendingLocked.append(plate ? plate->locked : false);
              int bedType = 0, printSeq = 0, spiral = 0;
              if (plate) {
                if (auto *opt = plate->config.option("curr_bed_type"))
                  bedType = int(opt->getInt());
                if (auto *opt = plate->config.option("print_sequence"))
                  printSeq = uiPrintSequenceIndexForUpstream(int(opt->getInt()));
                spiral = int(OWzx::PartPlate::spiralModeFromConfig(plate->config));
              }
              pendingBedType.append(bedType);
              pendingPrintSeq.append(printSeq);
              pendingSpiral.append(spiral);
              // v5.16 (PLATE-03): filament print sequences (coInts keys).
              {
                QList<int> firstSeq;
                QList<int> otherSeq;
                int otherNums = 0;
                if (plate) {
                  if (auto *opt = plate->config.option<Slic3r::ConfigOptionInts>("first_layer_print_sequence"))
                    for (int v : opt->values) firstSeq.append(v);
                  if (auto *opt = plate->config.option<Slic3r::ConfigOptionInts>("other_layers_print_sequence"))
                    for (int v : opt->values) otherSeq.append(v);
                  if (auto *opt = plate->config.option("other_layers_print_sequence_nums"))
                    otherNums = int(opt->getInt());
                }
                pendingFirstLayerSeq.append(firstSeq);
                pendingOtherLayersSeq.append(otherSeq);
                pendingOtherLayersSeqNums.append(otherNums);
              }

              // v3.2 Phase 31 (FMAP-02) + v4.5 Phase 107 (FMAP-02): extract
              // filament maps + mode. The mode read applies the Pitfall 2 /
              // FM-03 migration so pre-v4.5 "Manual"=1 plates do NOT silently
              // reload as the new fmmAutoForMatch=1. Mirrors the loadProject
              // read block (see ~5445); the coEnum-vs-legacy discriminator and
              // the legacy raw-int-1 -> fmmManual mapping are identical.
              QList<int> fmap;
              if (plate) {
                if (auto *opt = plate->config.option<Slic3r::ConfigOptionInts>("filament_map")) {
                  for (int m : opt->values) fmap.append(m);
                }
              }
              int fmapMode = int(OWzx::FilamentMapMode::fmmAutoForFlush);
              if (plate) {
                if (auto *opt = plate->config.option("filament_map_mode")) {
                  // Typed coEnum (deserialized from the upstream string by
                  // bbs_3mf.cpp:4443-4448) is trusted directly; a legacy raw
                  // int is migrated: 0->fmmAutoForFlush, 1->fmmManual (the
                  // pre-v4.5 "Manual" preservation), else->fmmDefault.
                  if (opt->type() == Slic3r::coEnum) {
                    fmapMode = int(opt->getInt());
                  } else {
                    // Legacy raw-int path (pre-v4.5 Qt6 files that bypassed enum
                    // typing). Apply the FM-03 migration preserving pre-v4.5
                    // intent: raw 0 (old "Auto") -> fmmAutoForFlush (0); raw 1
                    // (old "Manual") -> fmmManual (2) -- the headline FMAP-02 fix
                    // (NOT fmmAutoForMatch=1); else -> fmmDefault (3) safe
                    // fallback. Phase 111 (FMAP-04 / R-01): factored into
                    // OWzx::migrateLegacyFilamentMapMode so the legacy branch is
                    // unit-tested in isolation (PartPlateTests).
                    fmapMode = int(OWzx::migrateLegacyFilamentMapMode(int(opt->getInt())));
                  }
                }
              }
              if (persistedFilamentStates.contains(plateIdx)) {
                const OwzxPlateFilamentState state = persistedFilamentStates.value(plateIdx);
                fmap = state.maps;
                fmapMode = state.mode;
              }
              pendingFilamentMaps.append(fmap);
              pendingFilamentMapMode.append(fmapMode);

              // Multi-nozzle batch A: per-plate nozzle/volume map restore
              // (engine channel = the upstream "filament_volume_maps" attr,
              // Hybrid-clamped; nozzle map = Qt6 sidecar only). Sidecar wins
              // when present. Mirrors the loadProject read block.
              QList<int> fNozzleMap;
              QList<int> fVolumeMap;
              if (plate) {
                if (auto *opt = plate->config.option<Slic3r::ConfigOptionInts>("filament_volume_map"))
                  for (int m : opt->values) fVolumeMap.append(m);
              }
              if (persistedFilamentStates.contains(plateIdx)) {
                const OwzxPlateFilamentState state = persistedFilamentStates.value(plateIdx);
                if (!state.nozzleMap.isEmpty())
                  fNozzleMap = state.nozzleMap;
                if (!state.volumeMap.isEmpty())
                  fVolumeMap = state.volumeMap;
              }
              pendingFilamentNozzleMaps.append(fNozzleMap);
              pendingFilamentVolumeMaps.append(fVolumeMap);

              // Multi-nozzle batch B: per-plate IDEX/IQEX parallel mode + head
              // filament map from plate->config (engine reader restores both,
              // bbs_3mf.cpp:4676-4683). Absent key = primary. Mirrors the
              // loadProject read block.
              QString imexMode = QStringLiteral("primary");
              QString imexHeadMap;
              if (plate) {
                if (const auto *opt = plate->config.option<Slic3r::ConfigOptionString>("imex_parallel_mode");
                    opt && !opt->value.empty())
                  imexMode = QString::fromStdString(opt->value);
                if (const auto *opt = plate->config.option<Slic3r::ConfigOptionString>("imex_head_filament_map"))
                  imexHeadMap = QString::fromStdString(opt->value);
              }
              pendingImexModes.append(imexMode);
              pendingImexHeadMaps.append(imexHeadMap);

              // Phase 97 fix (THUMBRT-01): restore the persisted per-plate
              // thumbnail so it survives save->reload. The normal model-load
              // path (_BBS_3MF_Importer::_load_model_from_file) does NOT extract
              // the per-plate thumbnail bytes into plate_thumbnail.pixels -- it
              // only copies the thumbnail_file STRING (bbs_3mf.cpp:2299). The
              // byte extraction (_extract_from_archive at bbs_3mf.cpp:1640) lives
              // only in load_gcode_3mf_from_stream, not the model-load path. So
              // read the PNG straight out of the archive (Metadata/plate_N.png,
              // matching the writer at bbs_3mf.cpp:6550) and decode it. tdefl PNG
              // is lossless, so the decoded pixels are the exact saved pixels
              // (Phase 96 format symmetry). See extractPlateThumbnailFrom3mf for
              // the full root-cause writeup. (Mirrors the loadProject block.)
              QImage loadedThumb;
              if (plate)
                loadedThumb = extractPlateThumbnailFrom3mf(localPath, plate->plate_index);
              pendingThumbnails.append(loadedThumb);

              QList<int> objList;
              for (const auto &pair : std::as_const(loadedPlateInstancePairs[plateIdx]))
                if (objList.isEmpty() || objList.constLast() != pair.first)
                  objList.append(pair.first);
              loadedPlateObjectIndices.append(objList);
            }
          }
          else
          {
            loadedPlateCount = 1;
            loadedPlateNames << QObject::tr("平板 1");
            pendingLocked.append(false);
            pendingBedType.append(0);
            pendingPrintSeq.append(0);
            pendingSpiral.append(0);

            QList<int> allObjects;
            QList<std::pair<int, int>> allPairs;
            allObjects.reserve(int(loadedModel->objects.size()));
            for (int i = 0; i < int(loadedModel->objects.size()); ++i) {
              allObjects.append(i);
              // MP8: instance-complete membership for the no-plate-data
              // fallback (upstream reload_all_objects adds every instance).
              const int instCount = int(loadedModel->objects[size_t(i)]->instances.size());
              for (int k = 0; k < instCount; ++k)
                allPairs.append({i, k});
            }
            loadedPlateObjectIndices.append(allObjects);
            loadedPlateInstancePairs.append(allPairs);
          }

          report(90, QObject::tr("加载模型"));
        }
      }
      else
      {
        err = "no model objects parsed";
      }
      if (ok && prepareScene && !cancelFlag->load()) {
        if (!objSources.empty())
          objColors = OWzx::ObjColor::prepare(std::move(objSources), {loadedModel.get()}, *cancelFlag);
        prepared = prepareImportedChunks(*loadedModel, *cancelFlag);
        prof_mark("scene geometry ready");
      }
    }
    catch (const std::exception &ex)
    {
      err = ex.what();
      ok = false;
    }
    catch (...)
    {
      err = "unknown error";
      ok = false;
    }

    if (!plateDataList.empty())
      Slic3r::release_PlateData_list(plateDataList);

    const bool canceled = cancelFlag && cancelFlag->load();

    // S5: the object mirrors are rebuilt on the GUI thread by the converged
    // syncObjectMetadataMirrors(); the worker no longer pre-builds
    // name/module/printable/visible lists for the delivery.
    QString errorText;
    QString loadedProjectName;
    if (ok && !canceled)
    {
      loadedProjectName = QFileInfo(localPath).completeBaseName();
    }
    else
    {
      errorText = canceled ? QObject::tr("已取消加载") : (err.empty() ? QObject::tr("加载失败") : QString::fromStdString(err));
      qWarning() << "[ProjectService] load failed:" << localPath << errorText;
    }

    FileLoadResult result;
    result.loadedModel = std::move(loadedModel);
    result.objColors = std::move(objColors);
    result.prepared = std::move(prepared);
    result.removedZeroVolume = removedZeroVolume;
    result.ok = ok;
    result.errorText = std::move(errorText);
    result.loadedProjectName = std::move(loadedProjectName);
    result.loadedPlateCount = loadedPlateCount;
    result.loadedPlateNames = std::move(loadedPlateNames);
    result.loadedPlateObjectIndices = std::move(loadedPlateObjectIndices);
    result.loadedPlateInstancePairs = std::move(loadedPlateInstancePairs);
    result.loadedRealPlateData = loadedRealPlateData;
    result.loadedBedWidthMm = loadedBedWidthMm;
    result.loadedBedDepthMm = loadedBedDepthMm;
    result.embeddedPayload = std::move(embeddedPayload);
    result.selectionPayload = std::move(selectionPayload);
    result.persistedFilamentStates = std::move(persistedFilamentStates);
    result.pendingLocked = std::move(pendingLocked);
    result.pendingBedType = std::move(pendingBedType);
    result.pendingPrintSeq = std::move(pendingPrintSeq);
    result.pendingSpiral = std::move(pendingSpiral);
    result.pendingFirstLayerSeq = std::move(pendingFirstLayerSeq);
    result.pendingOtherLayersSeq = std::move(pendingOtherLayersSeq);
    result.pendingOtherLayersSeqNums = std::move(pendingOtherLayersSeqNums);
    result.pendingThumbnails = std::move(pendingThumbnails);
    result.pendingFilamentMaps = std::move(pendingFilamentMaps);
    result.pendingFilamentMapMode = std::move(pendingFilamentMapMode);
    result.pendingFilamentNozzleMaps = std::move(pendingFilamentNozzleMaps);
    result.pendingFilamentVolumeMaps = std::move(pendingFilamentVolumeMaps);
    result.pendingImexModes = std::move(pendingImexModes);
    result.pendingImexHeadMaps = std::move(pendingImexHeadMaps);
    promise.addResult(std::move(result));
  };

  connect(watcher, &QFutureWatcherBase::finished, this,
          [receiver, watcher, localPath, cancelFlag, prepareScene, calibration, editGuard]() mutable {
      watcher->deleteLater();
      if (!receiver || receiver->activeCancelFlag_ != cancelFlag) {
        QObject::disconnect(editGuard);
        return;
      }
      auto future = watcher->future();
      FileLoadResult res = (!future.isCanceled() && future.resultCount() > 0)
          ? future.takeResult()
          : FileLoadResult{};
      auto loadedModel = std::move(res.loadedModel);
      auto objColors = std::move(res.objColors);
      auto prepared = std::move(res.prepared);
      const int removedZeroVolume = res.removedZeroVolume;
      const bool ok = res.ok;
      QString errorText = std::move(res.errorText);
      const QString loadedProjectName = std::move(res.loadedProjectName);
      const int loadedPlateCount = res.loadedPlateCount;
      const QStringList loadedPlateNames = std::move(res.loadedPlateNames);
      const QList<QList<int>> loadedPlateObjectIndices = std::move(res.loadedPlateObjectIndices);
      const QList<QList<std::pair<int, int>>> loadedPlateInstancePairs = std::move(res.loadedPlateInstancePairs);
      const bool loadedRealPlateData = res.loadedRealPlateData;
      const int loadedBedWidthMm = res.loadedBedWidthMm;
      const int loadedBedDepthMm = res.loadedBedDepthMm;
      const QVariantList embeddedPayload = std::move(res.embeddedPayload);
      const QVariantMap selectionPayload = std::move(res.selectionPayload);
      const OwzxPlateFilamentStates persistedFilamentStates = std::move(res.persistedFilamentStates);
      const QList<bool> pendingLocked = std::move(res.pendingLocked);
      const QList<int> pendingBedType = std::move(res.pendingBedType);
      const QList<int> pendingPrintSeq = std::move(res.pendingPrintSeq);
      const QList<int> pendingSpiral = std::move(res.pendingSpiral);
      const QList<QList<int>> pendingFirstLayerSeq = std::move(res.pendingFirstLayerSeq);
      const QList<QList<int>> pendingOtherLayersSeq = std::move(res.pendingOtherLayersSeq);
      const QList<int> pendingOtherLayersSeqNums = std::move(res.pendingOtherLayersSeqNums);
      const QList<QImage> pendingThumbnails = std::move(res.pendingThumbnails);
      const QList<QList<int>> pendingFilamentMaps = std::move(res.pendingFilamentMaps);
      const QList<int> pendingFilamentMapMode = std::move(res.pendingFilamentMapMode);
      const QList<QList<int>> pendingFilamentNozzleMaps = std::move(res.pendingFilamentNozzleMaps);
      const QList<QList<int>> pendingFilamentVolumeMaps = std::move(res.pendingFilamentVolumeMaps);
      const QList<QString> pendingImexModes = std::move(res.pendingImexModes);
      const QList<QString> pendingImexHeadMaps = std::move(res.pendingImexHeadMaps);
      const bool canceled = cancelFlag->load();
      if (canceled)
        errorText = QObject::tr("已取消加载");
      receiver->loading_ = false;
      receiver->lastLoadCanceled_ = canceled;
      // The candidate is still cancellable from the final synchronous
      // notifications. Do not detach its token until they have all returned.
      const bool editorArchive = prepareScene && !calibration && OWzx::isProjectArchivePath(localPath);
      const bool guardedImport = editorArchive
          || (prepareScene && QFileInfo(localPath).suffix().compare(QStringLiteral("obj"), Qt::CaseInsensitive) == 0);
      if (!calibration && !guardedImport)
        receiver->activeCancelFlag_.reset();
      emit receiver->loadingChanged();
      if (!receiver || (guardedImport && receiver->activeCancelFlag_ != cancelFlag)) {
        QObject::disconnect(editGuard);
        return;
      }

      receiver->loadProgress_ = (ok && !canceled) ? 100 : 0;
      emit receiver->loadProgressChanged();
      if (!receiver || (guardedImport && receiver->activeCancelFlag_ != cancelFlag)) {
        QObject::disconnect(editGuard);
        return;
      }
      if (ok && !canceled)
      {
        emit receiver->loadProgressUpdated(100, QObject::tr("完成导入"));
      }

      // The reader runs off-thread. A document edit or switch during the read
      // invalidates permission to replace the previous calibration geometry.
      QObject::disconnect(editGuard);
      if (calibration || guardedImport) {
        if (!receiver || receiver->activeCancelFlag_ != cancelFlag)
          return;
        if (!editorArchive)
          receiver->activeCancelFlag_.reset();
      }
      const bool changed = (guardedImport && (cancelFlag->load() || receiver->loading_ || receiver->saving_))
          || (calibration && (cancelFlag->load() || receiver->loading_ || receiver->saving_
          || !receiver->currentProjectPath_.isEmpty() || receiver->plateCount() > 1
          || receiver->calibrationSource() != calibration->source
          || receiver->projectStateFingerprint() != calibration->fingerprint));
      if (changed) {
        receiver->lastLoadCanceled_ = true;
        errorText = QObject::tr("已取消加载");
      }
      if (ok && !canceled && !changed)
      {
        // findReusable validates the mesh address and exact volume transform
        // again on the first snapshot, including after a merge assigns new IDs.
        for (const auto &chunk : prepared)
          receiver->m_meshBufferPool.store(chunk);

        // G-11: publish the worker-collected per-plate state to the receiver
        // HERE, on the GUI thread -- the worker no longer writes these
        // non-atomic members directly (data-race fix).
        receiver->pendingPlateLocked_ = pendingLocked;
        receiver->pendingPlateBedType_ = pendingBedType;
        receiver->pendingPlatePrintSeq_ = pendingPrintSeq;
        receiver->pendingPlateSpiral_ = pendingSpiral;
        receiver->pendingPlateFirstLayerSeq_ = pendingFirstLayerSeq;
        receiver->pendingPlateOtherLayersSeq_ = pendingOtherLayersSeq;
        receiver->pendingPlateOtherLayersSeqNums_ = pendingOtherLayersSeqNums;
        receiver->pendingPlateThumbnails_ = pendingThumbnails;
        receiver->pendingPlateFilamentMaps_ = pendingFilamentMaps;
        receiver->pendingPlateFilamentMapMode_ = pendingFilamentMapMode;
        receiver->pendingPlateFilamentNozzleMaps_ = pendingFilamentNozzleMaps;
        receiver->pendingPlateFilamentVolumeMaps_ = pendingFilamentVolumeMaps;
        receiver->pendingPlateImexModes_ = pendingImexModes;
        receiver->pendingPlateImexHeadFilamentMaps_ = pendingImexHeadMaps;
        receiver->m_projectEmbeddedPresetsFromLoad.clear();
        receiver->m_projectPresetSelectionFromLoad.clear();

        // Plater::load_files keeps a configured plate grid even when the
        // first object is imported. Only a pristine document needs initial
        // auto-arrangement. A project archive owns its embedded plate data.
        const bool firstObject = receiver->model_ && receiver->model_->objects.empty();
        const bool namedDocument = !receiver->currentProjectPath_.isEmpty() || !receiver->sourceFilePath_.isEmpty();
        const bool keepLayout = firstObject && embeddedPayload.isEmpty() && selectionPayload.isEmpty()
            && (namedDocument || receiver->hasPlateEdits());
        if (prepareScene && !calibration && !loadedRealPlateData
            && embeddedPayload.isEmpty() && selectionPayload.isEmpty())
          emit receiver->editorImportCommitting(firstObject && !keepLayout);
        const bool append = !calibration && !loadedRealPlateData && receiver->model_
            && (!firstObject || keepLayout);
        const bool mergeIntoProject = append && receiver->mergeImportedModelIntoCurrentPlate(loadedModel.get());
        if (append && !mergeIntoProject) {
          // An invalid target plate cannot turn an append into replacement.
          receiver->lastError_ = QObject::tr("导入失败");
          if (editorArchive && receiver->activeCancelFlag_ == cancelFlag)
            receiver->activeCancelFlag_.reset();
          emit receiver->loadFinished(false, receiver->lastError_);
          return;
        }
        if (mergeIntoProject)
        {
          loadedModel.reset();
          receiver->lastError_.clear();
          receiver->m_lastImportMergedIntoScene = true;
          if (firstObject && !namedDocument) {
            receiver->projectName_ = loadedProjectName;
            receiver->sourceFilePath_ = localPath;
          }
          qInfo("[ProjectService] import merged path=%s objects=%d plates=%d",
                localPath.toUtf8().constData(),
                receiver->modelCount_,
                receiver->m_plateList->plateCount());
        }
        else
        {
          receiver->m_lastImportMergedIntoScene = false;
          // A successful mesh replacement has no CAD sidecar. Failed or
          // appended imports must keep the current document's CAD records.
          if (receiver->m_parametricCadDeserializer)
            receiver->m_parametricCadDeserializer({});
        if (receiver->model_)
        {
          receiver->m_grooveRaycastCache.clear();
          delete receiver->model_;
        }
        receiver->model_ = loadedModel.release();
        receiver->projectName_ = calibration ? QString{} : loadedProjectName;
        receiver->sourceFilePath_ = calibration ? QString{} : localPath;
        receiver->currentProjectPath_.clear();
        // S5: the converged single mirror rebuild replaces both the
        // worker-built name/module/printable/visible lists and the inline
        // AXES-ROT transform loop that used to follow the assignment.
        receiver->syncObjectMetadataMirrors();

        // v3.0 Phase 16 (D-05): rebuild m_plateList from the loaded plate data.
        // loadedPlateNames / loadedPlateObjectIndices are local QStringLists / QList<QList<int>>
        // built earlier in this callback from the 3MF plate list (or model objects).
        {
          QStringList plateNames = loadedPlateNames;
          QList<QList<int>> plateObjs = loadedPlateObjectIndices;

          if (plateObjs.isEmpty())
          {
            plateNames.clear();
            plateNames << QObject::tr("平板 1");
            QList<int> all;
            all.reserve(receiver->modelCount_);
            for (int i = 0; i < receiver->modelCount_; ++i)
              all.append(i);
            plateObjs.append(all);
          }

          // Reconstruct the PartPlateList from the per-plate membership.
          // MP8 (dev plan 多盘 2026-10-20): the true (object, instance)
          // pairs from PlateData::objects_and_instances restore instance-
          // level membership (upstream load_from_3mf_structure +
          // reload_all_objects, PartPlate.cpp:6532-6689); the legacy
          // object-index list stays as the fallback for paths that never
          // carried pairs (each object joins as instance 0).
          receiver->m_plateList->resetForProject();
          // MP8: apply the embedded bed geometry BEFORE any decode -- the
          // position-based membership rebuild below depends on the stride.
          if (loadedBedWidthMm > 0 && loadedBedDepthMm > 0)
            receiver->m_plateList->setPlateSize(loadedBedWidthMm, loadedBedDepthMm, 0);
          const bool havePairs = loadedPlateInstancePairs.size() == plateObjs.size();
          for (int pi = 0; pi < plateObjs.size(); ++pi) {
            OWzx::PartPlate *p = (pi == 0) ? receiver->m_plateList->plate(0)
                                           : receiver->m_plateList->createPlate();
            if (!p) continue;
            if (pi < plateNames.size())
              p->setName(plateNames[pi].toStdString());
            if (auto it = persistedFilamentStates.constFind(pi); it != persistedFilamentStates.cend())
              applyOwzxPlateSettings(*p, it.value());
            p->clearInstances();
            if (havePairs) {
              for (const auto &pair : loadedPlateInstancePairs[pi])
                p->addInstance(pair.first, pair.second);
            } else {
              for (int objIdx : plateObjs[pi])
                p->addInstance(objIdx, 0);
            }
            receiver->restorePlateOptions(*p, pi);
            // v3.2 Phase 31 (FMAP-02) + v4.5 Phase 107 (FMAP-02): restore
            // filament maps + mode (the mode was migrated in the read block).
            if (pi < receiver->pendingPlateFilamentMaps_.size()) {
              const QList<int> &fm = receiver->pendingPlateFilamentMaps_[pi];
              p->setFilamentMaps(std::vector<int>(fm.begin(), fm.end()));
            }
            if (pi < receiver->pendingPlateFilamentMapMode_.size())
              p->setFilamentMapMode(receiver->pendingPlateFilamentMapMode_[pi]);
            // Multi-nozzle batch A: restore the per-filament nozzle/volume
            // maps into the plate's DynamicPrintConfig (the storage). Mirrors
            // the loadProject restore block.
            if (pi < receiver->pendingPlateFilamentNozzleMaps_.size()) {
              const QList<int> &nm = receiver->pendingPlateFilamentNozzleMaps_[pi];
              if (nm.isEmpty())
                p->clearFilamentNozzleMap();
              else
                p->setFilamentNozzleMap(std::vector<int>(nm.begin(), nm.end()));
            }
            if (pi < receiver->pendingPlateFilamentVolumeMaps_.size()) {
              const QList<int> &vm = receiver->pendingPlateFilamentVolumeMaps_[pi];
              if (vm.isEmpty())
                p->clearFilamentVolumeMap();
              else
                p->setFilamentVolumeMap(std::vector<int>(vm.begin(), vm.end()));
            }
            // Multi-nozzle batch B: restore the per-plate IDEX/IQEX parallel
            // mode + head filament map (engine channel). "primary" erases the
            // stored key (upstream set_imex_mode semantics). Mirrors the
            // loadProject restore block.
            if (pi < receiver->pendingPlateImexModes_.size())
              p->setImexMode(receiver->pendingPlateImexModes_[pi].toStdString());
            if (pi < receiver->pendingPlateImexHeadFilamentMaps_.size())
              p->setImexHeadFilamentMap(
                  receiver->pendingPlateImexHeadFilamentMaps_[pi].toStdString());
            // NOTE: thumbnail restoration is applied AFTER arrangeObjects below.
            // The in-loop setThumbnail would be wiped by arrangeObjects ->
            // rebuildPlatesAfterArrangement (clearInstances + addInstance each
            // invalidate m_thumbnail per PartPlate.h D-30-10). See the
            // post-arrange restore pass at ~907.
          }
          // loadedPlateCount may exceed the reconstructed list (multi-plate 3MF whose
          // object membership wasn't fully parsed) — pad with empty plates to match.
          const int reconstructed = receiver->m_plateList->plateCount();
          const int target = std::max(reconstructed, loadedPlateCount);
          for (int pi = reconstructed; pi < target; ++pi)
            receiver->m_plateList->createPlate();

          receiver->m_plateList->setCurrentPlateIndex(
              receiver->m_plateList->plateCount() > 0 ? 0 : -1);
          if (receiver->m_plateList->currentPlateIndex() < 0 &&
              receiver->m_plateList->plateCount() > 0)
            receiver->m_plateList->setCurrentPlateIndex(0);
        }
        receiver->lastError_.clear();
        qInfo("[ProjectService] import success path=%s ext=%s objects=%d plates=%d",
              localPath.toUtf8().constData(),
              QFileInfo(localPath).suffix().toUtf8().constData(),
              receiver->modelCount_,
              receiver->m_plateList ? receiver->m_plateList->plateCount() : 0);

        // v5.16 (PLATE-04): upstream arranges only NEW model imports
        // (arrange_loaded_object_to_new_position) — a 3MF that carries plate
        // data restores exact membership instead of re-arranging (which
        // collapsed non-locked plates to plate 0 and recycled empty tail
        // plates). Plain imports (STL/OBJ/STEP) keep the auto-arrange.
        // MP8: gate on the REAL plate-data flag — the single-plate fallback
        // also reports loadedPlateCount 1 and must keep the auto-arrange
        // (it is what sizes the plate list). The position rebuild also
        // needs a known bed size; without one the archive's own
        // (object, instance) pairs are the truth and the geometry pass
        // would only wipe them.
        const bool hadPlateData = loadedRealPlateData;
        if (hadPlateData)
        {
          receiver->m_plateList->completeLoadedMembership(receiver->model_);
        }
        else if (calibration && receiver->model_->objects.size() == 1
                 && receiver->model_->objects.front()->instances.size() == 1)
        {
          // Single towers are resized to the target bed by the calibration
          // overlay. Packing the raw asset can create a spurious overflow
          // plate before that resize. Keep the imported plate membership.
          receiver->m_plateList->setPlateSize(receiver->m_bedWidthMm, receiver->m_bedDepthMm, 0);
          auto *object = receiver->model_->objects.front();
          receiver->centerInstanceOnCurrentPlate(object, object->instances.front());
          object->invalidate_bounding_box();
        }
        else
          // FB-R2-06: arrange on the preset bed (was a hard-coded 220 rect,
          // which parked the object at (110,110) on a 450 bed and re-sized
          // the plate list to 220).
          receiver->arrangeObjects(5.0f, false, false,
                                   receiver->bedPrintableAreaString());
        }  // FB-R7-01: end of the full-replace branch (merge path skips it)

        // Phase 97 fix (THUMBRT-01): restore persisted thumbnails AFTER
        // arrangeObjects. arrangeObjects -> rebuildPlatesAfterArrangement
        // invalidates m_thumbnail via clearInstances()/addInstance()
        // (PartPlate.h D-30-10), so an in-loop setThumbnail (pre-arrange) would
        // be wiped before loadFinished fires. This post-arrange pass is the
        // last writer of m_thumbnail before the load completes, so the
        // restored thumbnail survives save->reload. (Mirrors loadProject below.)
        if (receiver->m_plateList) {
          for (int pi = 0; pi < receiver->m_plateList->plateCount(); ++pi) {
            if (pi >= receiver->pendingPlateThumbnails_.size()) break;
            const QImage &thumb = receiver->pendingPlateThumbnails_[pi];
            if (!thumb.isNull())
              receiver->m_plateList->plate(pi)->setThumbnail(thumb);
          }
        }

        receiver->calibrationSource_ = calibration ? localPath : QString{};
        if (calibration)
          receiver->calibrationFingerprint_ = receiver->projectStateFingerprint();
        emit receiver->projectChanged();
        emit receiver->plateDataLoaded(receiver->m_plateList ? receiver->m_plateList->plateCount() : 0);
        emit receiver->plateSelectionChanged();
        if (!mergeIntoProject && (loadedRealPlateData || !embeddedPayload.isEmpty() || !selectionPayload.isEmpty()))
        {
          receiver->m_projectEmbeddedPresetsFromLoad = embeddedPayload;
          receiver->m_projectPresetSelectionFromLoad = selectionPayload;
          emit receiver->projectPresetsLoaded();
        }
        if (removedZeroVolume)
          emit receiver->importZeroVolumeObjectsRemoved(removedZeroVolume);
        receiver->importedObjColors_ = std::move(objColors);
        if (editorArchive && receiver->activeCancelFlag_ == cancelFlag)
          receiver->activeCancelFlag_.reset();
        emit receiver->loadFinished(true, QObject::tr("加载完成"));
        if (receiver)
          receiver->importedObjColors_.reset();
      }
      else
      {
        // Only the candidate was discarded. Keep the live model, plates,
        // source and metadata together, including when the user cancelled.
        receiver->m_lastImportMergedIntoScene = false;
        receiver->lastError_ = errorText;
        qWarning("[ProjectService] import failed path=%s reason=%s",
                 localPath.toUtf8().constData(),
                 errorText.toUtf8().constData());
        emit receiver->projectChanged();
        if (!canceled && removedZeroVolume)
          emit receiver->importZeroVolumeObjectsRemoved(removedZeroVolume);
        if (editorArchive && receiver->activeCancelFlag_ == cancelFlag)
          receiver->activeCancelFlag_.reset();
        emit receiver->loadFinished(false, errorText);
      }
    }, Qt::QueuedConnection);

  watcher->setFuture(QtConcurrent::run(std::move(readWork)));

  return true;

}

bool ProjectService::reloadFromDisk(int objectIndex)
{
  if (objectIndex < 0 || objectIndex >= objectNames_.size())
  {
    lastError_ = tr("重新加载失败：对象索引无效");
    return false;
  }

  if (!model_ || size_t(objectIndex) >= model_->objects.size() || !model_->objects[size_t(objectIndex)])
  {
    lastError_ = tr("重新加载失败：模型对象无效");
    return false;
  }
  auto *obj = model_->objects[size_t(objectIndex)];
  if (obj->input_file.empty())
  {
    lastError_ = tr("重新加载失败：对象无源文件路径");
    return false;
  }
  // Resolve the actual source path to re-read. After a 3MF save+reload cycle,
  // obj->input_file may hold only a bare filename (store_bbs_3mf's default does
  // not preserve the full source path), so ReadSTLFile on it fails. Mirror
  // upstream OrcaSlicer #14591 (commit 5ba5c6672d): try the exact path first,
  // then fall back to a path resolved relative to the current project directory
  // (same-folder lookup). This is a Qt6-side adaptation — upstream does the
  // fallback in Plater::reload_from_disk via a same-folder source lookup.
  auto resolveSourcePath = [](const std::string &inputFile,
                              const QString &projectPath) -> std::string {
    if (inputFile.empty())
      return std::string();
    // Try the stored path as-is (covers absolute paths and same-cwd files).
    Slic3r::TriangleMesh probe;
    if (probe.ReadSTLFile(inputFile.c_str()))
      return inputFile;
    // Fall back: treat inputFile as a bare filename and resolve it next to the
    // current project file (covers the 3MF save/reload case).
    if (!projectPath.isEmpty())
    {
      const QFileInfo projInfo(projectPath);
      const QString dir = projInfo.absolutePath();
      // Extract the filename portion of inputFile (handles both bare filenames
      // and full paths consistently; avoids a boost::filesystem dependency here).
      const QString inputQ = QString::fromStdString(inputFile);
      const QString leaf = QFileInfo(inputQ).fileName();
      if (!leaf.isEmpty())
      {
        const QString resolved = QDir(dir).absoluteFilePath(leaf);
        const std::string resolvedStd = QDir::toNativeSeparators(resolved).toStdString();
        Slic3r::TriangleMesh probe2;
        if (probe2.ReadSTLFile(resolvedStd.c_str()))
          return resolvedStd;
      }
    }
    return std::string(); // unreachable → caller falls back to existing mesh
  };
  const QString &projectPath = currentProjectPath_.isEmpty() ? sourceFilePath_ : currentProjectPath_;
  const std::string sourcePath = resolveSourcePath(obj->input_file, projectPath);
  // Reload from disk: re-read the source file, then repair the mesh. If re-read
  // fails (file moved/deleted), fall back to repairing the existing mesh.
  // Phase 129 (POLISH-03): real mesh repair via its_merge_vertices +
  // its_remove_degenerate_faces (was a no-op copy before).
  for (auto *vol : obj->volumes)
  {
    if (vol)
    {
      Slic3r::TriangleMesh m = vol->mesh();
      // Best-effort re-read from disk (replaces the mesh if the resolved source
      // file still exists and is readable). v5.4 CRASH-03 (A7): sourcePath is
      // resolved with a project-relative fallback so reload works even after a
      // 3MF save/reload cycle stripped the path to a bare filename.
      if (!sourcePath.empty()) {
        Slic3r::TriangleMesh reloaded;
        if (reloaded.ReadSTLFile(sourcePath.c_str()))
          m = std::move(reloaded);
      }
      Slic3r::its_merge_vertices(m.its);
      Slic3r::its_remove_degenerate_faces(m.its);
      vol->set_mesh(std::move(m));
    }
  }
  emit projectChanged();
  return true;
}

bool ProjectService::replaceVolume(int objectIndex, int volumeIndex, const QString &stlPath)
{
  if (objectIndex < 0 || objectIndex >= objectNames_.size())
  {
    lastError_ = tr("替换失败：对象索引无效");
    return false;
  }
  if (stlPath.isEmpty())
  {
    lastError_ = tr("替换失败：STL 路径为空");
    return false;
  }

  if (!model_ || size_t(objectIndex) >= model_->objects.size() || !model_->objects[size_t(objectIndex)])
  {
    lastError_ = tr("替换失败：模型对象无效");
    return false;
  }
  auto *obj = model_->objects[size_t(objectIndex)];
  if (volumeIndex < 0 || size_t(volumeIndex) >= obj->volumes.size() || !obj->volumes[size_t(volumeIndex)])
  {
    lastError_ = tr("替换失败：部件索引无效");
    return false;
  }

  QFileInfo fi(stlPath);
  if (!fi.exists())
  {
    lastError_ = tr("替换失败：STL 文件不存在");
    return false;
  }

  try
  {
    Slic3r::Model loaded = Slic3r::Model::read_from_file(QDir::toNativeSeparators(stlPath).toStdString());
    if (loaded.objects.empty() || !loaded.objects.front() || loaded.objects.front()->volumes.empty())
    {
      lastError_ = tr("替换失败：STL 文件为空或格式错误");
      return false;
    }
    auto *srcVol = loaded.objects.front()->volumes.front();
    obj->volumes[size_t(volumeIndex)]->set_mesh(srcVol->mesh());
    obj->volumes[size_t(volumeIndex)]->name = fi.baseName().toStdString();
    lastError_.clear();
    emit projectChanged();
    return true;
  }
  catch (const std::exception &ex)
  {
    lastError_ = tr("替换失败：%1").arg(QString::fromLatin1(ex.what()));
    return false;
  }
}

bool ProjectService::splitVolumeIntoParts(int objectIndex, int volumeIndex)
{
  if (objectIndex < 0 || objectIndex >= objectNames_.size() || volumeIndex < 0) {
    lastError_ = tr("Invalid part split target");
    return false;
  }

  if (!model_ || size_t(objectIndex) >= model_->objects.size()
      || !model_->objects[size_t(objectIndex)]) {
    lastError_ = tr("Invalid model object");
    return false;
  }

  Slic3r::ModelObject *object = model_->objects[size_t(objectIndex)];
  if (size_t(volumeIndex) >= object->volumes.size() || !object->volumes[size_t(volumeIndex)]) {
    lastError_ = tr("Invalid model part");
    return false;
  }

  try {
    // 8b93cc5df baseline: ModelVolume::split takes (max_extruders,
    // remap_paint). Upstream passes the "keep_painting" preference
    // (GUI_ObjectList.cpp:2910) which defaults to false when unset; our
    // integration exposes no such preference, so the unset default applies.
    const size_t partCount = object->volumes[size_t(volumeIndex)]->split(1, /*remap_paint=*/false);
    if (partCount <= 1) {
      lastError_ = tr("Selected part cannot be split");
      return false;
    }
    syncTransformsFromModel();
    lastError_.clear();
    emit projectChanged();
    return true;
  } catch (const std::exception &exception) {
    lastError_ = QString::fromLatin1(exception.what());
    return false;
  }
}

// Shared per-file temp-model loader for plate imports. failFast preserves
// the legacy addFilesToPlate contract (first bad file aborts everything,
// nothing appended); tolerant mode (grouped import) collects per-file
// errors and keeps the good files, mirroring upstream load_files which
// reports failures per file and continues. STEP-dialog cancellations are
// counted separately and never count as errors (upstream skips silently).
bool ProjectService::addFilesToPlate(int plateIndex, const QStringList &filePaths)
{
  return importFilesToPlate(plateIndex, filePaths, true);
}

bool ProjectService::importFilesToPlate(int plateIndex, const QStringList &filePaths, bool updateSource)
{
  if (!m_plateList || plateIndex < 0 || plateIndex >= m_plateList->plateCount()
      || filePaths.isEmpty()) {
    lastError_ = tr("Invalid plate import request");
    return false;
  }
  // An import changes the scene and may update the document source.
  if (saving_) {
    lastError_ = saveBusyReason();
    return false;
  }

  QList<Slic3r::Model> importedModels;
  QStringList loadedPaths;
  QStringList errors;
  int cancelledCount = 0;
  if (!loadImportModels(filePaths, true, importedModels, loadedPaths, errors, cancelledCount))
  {
    if (errors.isEmpty())
      lastError_.clear();  // every file was cancelled in StepMeshDialog
    return false;
  }

  return appendImportedModels(plateIndex, importedModels,
                              updateSource && !loadedPaths.isEmpty() ? loadedPaths.first() : QString(),
                              false, false);
}

// FB-R7-01 (P0, 2026-10-22): a plain-model import into a NON-EMPTY project
// used to go through loadFile's full-replace path, which swapped in a fresh
// Model + PartPlateList and wiped every other plate with its objects and
// slice results. Upstream Plater::load_files ADDS the file's objects to the
// current scene instead (load_model; the batch is centred on the target
// plate). Mirror that here with addFilesToPlate's append + centring
// semantics; the caller keeps ownership of loadedModel.
bool ProjectService::mergeImportedModelIntoCurrentPlate(Slic3r::Model *loadedModel)
{
  if (!loadedModel || loadedModel->objects.empty() || !model_ || !m_plateList
      || m_plateList->plateCount() <= 0)
    return false;

  int targetPlateIndex = m_plateList->currentPlateIndex();
  if (targetPlateIndex < 0 || targetPlateIndex >= m_plateList->plateCount())
    targetPlateIndex = 0;
  OWzx::PartPlate *targetPlate = m_plateList->plate(targetPlateIndex);
  if (!targetPlate)
    return false;

  if (m_plateList->plateWidth() <= 0 || m_plateList->plateDepth() <= 0)
    m_plateList->setPlateSize(m_bedWidthMm, m_bedDepthMm, m_plateList->plateHeight());
  m_plateList->setModel(model_);

  // Every instance this call adds, so the batch can be centred on the
  // target plate once the loop is done (same shape as addFilesToPlate).
  std::vector<std::pair<Slic3r::ModelObject *, size_t>> addedInstances;
  for (const Slic3r::ModelObject *importedObject : loadedModel->objects) {
    if (!importedObject)
      continue;
    Slic3r::ModelObject *addedObject = model_->add_object(*importedObject);
    if (!addedObject)
      continue;
    if (addedObject->instances.empty())
      addedObject->add_instance();
    for (size_t instanceIdx = 0; instanceIdx < addedObject->instances.size(); ++instanceIdx)
      addedInstances.emplace_back(addedObject, instanceIdx);

    const int objectIndex = int(model_->objects.size()) - 1;
    for (int instanceIndex = 0;
         instanceIndex < int(addedObject->instances.size()); ++instanceIndex) {
      if (addedObject->instances[size_t(instanceIndex)])
        targetPlate->addInstance(objectIndex, instanceIndex);
    }
  }
  if (addedInstances.empty())
    return false;

  // Plate membership is derived from world position, so the batch keeps the
  // coordinates it was authored with unless it is centred on the target
  // plate's grid cell (upstream center_instances_around_point, mirrored from
  // addFilesToPlate -- see the long rationale there).
  const double plateW = m_plateList->plateWidth();
  const double plateD = m_plateList->plateDepth();
  if (plateW > 0.0 && plateD > 0.0) {
    Slic3r::BoundingBoxf3 batchBox;
    for (const auto &entry : addedInstances)
      batchBox.merge(entry.first->instance_bounding_box(entry.second, false));
    if (batchBox.defined) {
      const auto target = platePlacementCenter(m_plateList.get(), targetPlateIndex, plateW, plateD);
      const Slic3r::Vec3d batchCenter = batchBox.center();
      const Slic3r::Vec3d delta(target.x() - batchCenter.x(), target.y() - batchCenter.y(), 0.0);
      for (const auto &entry : addedInstances) {
        Slic3r::ModelInstance *instance = entry.first->instances[entry.second];
        instance->set_offset(instance->get_offset() + delta);
      }
    }
  }

  syncObjectMetadataMirrors();
  modelCount_ = objectNames_.size();
  return true;
}

bool ProjectService::addHandyModelToPlate(int plateIndex, const QString &modelId)
{
  if (loading_) {
    lastError_ = tr("已有任务正在加载");
    return false;
  }
  struct HandyModelDefinition {
    const char *id;
    const char *files[3];
  };
  static const HandyModelDefinition handyModels[] = {
      {"orca-cube", {"OrcaCube_v2.drc", "OrcaPlug_v2.drc", nullptr}},
      {"orca-sliced-combo", {"OrcaSliced.3mf", "OrcaCube_v2.drc", "OrcaPlug_v2.drc"}},
      {"orca-badge", {"OrcaBadge.3mf", nullptr, nullptr}},
      {"orca-tolerance-test", {"OrcaToleranceTest.drc", nullptr, nullptr}},
      {"3dbenchy", {"3DBenchy.drc", nullptr, nullptr}},
      {"cali-cat", {"calicat.drc", nullptr, nullptr}},
      {"autodesk-fdm-test", {"ksr_fdmtest_v4.drc", nullptr, nullptr}},
      {"voron-cube", {"Voron_Design_Cube_v7.drc", nullptr, nullptr}},
      {"stanford-bunny", {"Stanford_Bunny.drc", nullptr, nullptr}},
      {"orca-string-hell", {"Orca_stringhell.drc", nullptr, nullptr}},
  };

  const HandyModelDefinition *definition = nullptr;
  for (const HandyModelDefinition &candidate : handyModels) {
    if (modelId == QLatin1String(candidate.id)) {
      definition = &candidate;
      break;
    }
  }
  if (!definition) {
    lastError_ = tr("Unknown handy model");
    return false;
  }

  const QDir resourceDirectory(OWzx::runtimeResources().filePath(QStringLiteral("handy_models")));
  QStringList filePaths;
  for (const char *fileName : definition->files) {
    if (!fileName)
      break;
    const QString path = resourceDirectory.filePath(QLatin1String(fileName));
    if (!QFileInfo(path).isFile()) {
      lastError_ = tr("Handy model resource is unavailable");
      return false;
    }
    filePaths.append(path);
  }
  // A bundled model is an edit, never the source of the open project.
  return importFilesToPlate(plateIndex, filePaths, false);
}

bool ProjectService::replaceAllOnPlateWithFiles(int plateIndex, const QStringList &filePaths)
{
  if (!m_plateList || plateIndex < 0 || plateIndex >= m_plateList->plateCount()
      || filePaths.isEmpty()) {
    lastError_ = tr("Invalid plate replacement request");
    return false;
  }

  if (!model_) {
    lastError_ = tr("No model is loaded");
    return false;
  }

  const QSet<QString> supportedSuffixes = {
      QStringLiteral("3mf"), QStringLiteral("stl"), QStringLiteral("obj"),
      QStringLiteral("step"), QStringLiteral("stp"), QStringLiteral("amf"),
      QStringLiteral("drc"), QStringLiteral("glb"), QStringLiteral("svg")};  // upstream pattern_drop (Plater.cpp:17321)
  QList<Slic3r::Model> importedModels;
  importedModels.reserve(filePaths.size());
  for (const QString &pathValue : filePaths) {
    const QString localPath = OWzx::urlToLocalPath(pathValue);
    const QFileInfo fileInfo(localPath);
    if (!fileInfo.isFile() || !supportedSuffixes.contains(fileInfo.suffix().toLower())) {
      lastError_ = tr("Invalid replacement model file");
      return false;
    }
    try {
      const Slic3r::LoadStrategy loadStrategy =
          Slic3r::LoadStrategy::AddDefaultInstances | Slic3r::LoadStrategy::LoadModel;
      bool stepCancelled = false;
      Slic3r::Model imported;
      if (isStepModelPath(localPath)) {
        imported = readStepModel(fileInfo.absoluteFilePath(), loadStrategy, stepMeshPrompt_, &stepCancelled);
      } else if (!tryReadBinaryStlFast(fileInfo.absoluteFilePath(), loadStrategy, imported, {})) {
        imported = Slic3r::Model::read_from_file(
            QDir::toNativeSeparators(fileInfo.absoluteFilePath()).toStdString(), nullptr, nullptr, loadStrategy);
      }
      if (stepCancelled)
        continue;  // upstream skips a cancelled STEP file without an error
      const bool hasImportableObject = std::any_of(imported.objects.cbegin(), imported.objects.cend(),
          [](const Slic3r::ModelObject *object) { return object != nullptr; });
      if (!hasImportableObject) {
        lastError_ = tr("Replacement model has no objects");
        return false;
      }
      importedModels.append(std::move(imported));
    } catch (const std::exception &exception) {
      lastError_ = QString::fromLatin1(exception.what());
      return false;
    }
  }

  if (importedModels.isEmpty()) {
    lastError_.clear();  // every file was cancelled in StepMeshDialog
    return false;
  }

  OWzx::PartPlate *targetPlate = m_plateList->plate(plateIndex);
  if (!targetPlate) {
    lastError_ = tr("Target plate is unavailable");
    return false;
  }

  const QList<int> targetObjects = m_plateList->objectIndicesOnPlate(plateIndex);
  QSet<int> removedObjectIndices;
  removedObjectIndices.reserve(targetObjects.size());
  for (int objectIndex : targetObjects) {
    if (objectIndex < 0 || size_t(objectIndex) >= model_->objects.size()
        || !model_->objects[size_t(objectIndex)]) {
      lastError_ = tr("Target plate contains an invalid object");
      return false;
    }
    for (int otherPlateIndex = 0; otherPlateIndex < m_plateList->plateCount(); ++otherPlateIndex) {
      if (otherPlateIndex != plateIndex
          && m_plateList->objectIndicesOnPlate(otherPlateIndex).contains(objectIndex)) {
        lastError_ = tr("Replacement model belongs to more than one plate");
        return false;
      }
    }
    removedObjectIndices.insert(objectIndex);
  }

  // Keep the target PartPlate in place while remapping model-object indices.
  QList<int> objectsToDelete = targetObjects;
  std::sort(objectsToDelete.begin(), objectsToDelete.end(), std::greater<int>());
  for (int objectIndex : objectsToDelete)
    model_->delete_object(size_t(objectIndex));

  auto remappedObjectIndex = [&removedObjectIndices](int objectIndex) {
    if (removedObjectIndices.contains(objectIndex))
      return -1;
    int removedBefore = 0;
    for (int removedIndex : removedObjectIndices) {
      if (removedIndex < objectIndex)
        ++removedBefore;
    }
    return objectIndex - removedBefore;
  };
  for (int existingPlateIndex = 0; existingPlateIndex < m_plateList->plateCount(); ++existingPlateIndex) {
    OWzx::PartPlate *plate = m_plateList->plate(existingPlateIndex);
    if (!plate)
      continue;
    std::set<std::pair<int, int>> remappedInstances;
    for (const auto &entry : plate->objToInstanceSet()) {
      const int remappedIndex = remappedObjectIndex(entry.first);
      if (remappedIndex >= 0)
        remappedInstances.insert({remappedIndex, entry.second});
    }
    plate->clearInstances();
    for (const auto &entry : remappedInstances)
      plate->addInstance(entry.first, entry.second);
  }

  targetPlate = m_plateList->plate(plateIndex);
  if (!targetPlate) {
    lastError_ = tr("Target plate was removed during replacement");
    return false;
  }

  for (const Slic3r::Model &imported : importedModels) {
    for (const Slic3r::ModelObject *importedObject : imported.objects) {
      if (!importedObject)
        continue;
      Slic3r::ModelObject *addedObject = model_->add_object(*importedObject);
      if (!addedObject)
        continue;
      const int objectIndex = int(model_->objects.size()) - 1;
      if (addedObject->instances.empty())
        addedObject->add_instance();
      for (int instanceIndex = 0; instanceIndex < int(addedObject->instances.size()); ++instanceIndex) {
        if (addedObject->instances[size_t(instanceIndex)])
          targetPlate->addInstance(objectIndex, instanceIndex);
      }
    }
  }

  // S5: single converged mirror rebuild over the FINAL model (this site's
  // old copy-paste variants used untranslated English fallback names
  // ("Object %1"/"default"), defaulted printable to false for
  // instance-less objects, and never seeded the transform mirrors -- the
  // old syncTransformsFromModel() patched that up afterwards).
  syncObjectMetadataMirrors();
  lastError_.clear();
  emit projectChanged();
  emit plateDataLoaded(m_plateList->plateCount());
  return true;
}

void ProjectService::centerInstanceOnCurrentPlate(void *object, void *instance)
{
  auto *obj = static_cast<Slic3r::ModelObject *>(object);
  auto *inst = static_cast<Slic3r::ModelInstance *>(instance);
  if (!obj || !inst)
    return;
  const int plateTotal = m_plateList ? std::max(1, m_plateList->plateCount()) : 1;
  const int plateIdx = m_plateList ? std::clamp(m_plateList->currentPlateIndex(), 0, plateTotal - 1) : 0;
  const double plateW = (m_plateList && m_plateList->plateWidth() > 0)
                            ? double(m_plateList->plateWidth()) : double(m_bedWidthMm);
  const double plateD = (m_plateList && m_plateList->plateDepth() > 0)
                            ? double(m_plateList->plateDepth()) : double(m_bedDepthMm);
  const auto target = platePlacementCenter(m_plateList.get(), plateIdx, plateW, plateD);
  const Slic3r::Vec3d c = obj->instance_bounding_box(0, false).center();
  inst->set_offset(inst->get_offset() + Slic3r::Vec3d(target.x() - c.x(), target.y() - c.y(), 0.0));
}

int ProjectService::addTextObjectToPlate(const QString &text)
{
  if (text.trimmed().isEmpty())
  {
    lastError_ = tr("添加文字失败：文字内容为空");
    return -1;
  }
  try
  {
    if (!model_)
    {
      model_ = new Slic3r::Model();
      model_->add_default_instances();
    }
    // EmbossJob CreateObjectJob::finalize: object named after the text,
    // one instance, the text volume, placed on the plate and on the bed.
    auto *obj = model_->add_object();
    const QString name = text.length() > 12 ? text.left(12) + QStringLiteral("...") : text;
    obj->name = name.toStdString();
    const int newIdx = int(model_->objects.size()) - 1;
    objectNames_.push_back(name);
    objectModuleNames_.push_back("default");
    objectPrintableStates_.push_back(true);
    objectVisibleStates_.push_back(true);
    objectPositions_.push_back(QVector3D(0, 0, 0));
    objectRotations_.push_back(QVector3D(0, 0, 0));
    objectScales_.push_back(QVector3D(1, 1, 1));
    modelCount_ = objectNames_.size();

    QString errMsg;
    if (!performEmbossVolumeAdd(newIdx, text, errMsg))
    {
      model_->delete_object(size_t(newIdx));
      objectNames_.pop_back();
      objectModuleNames_.pop_back();
      objectPrintableStates_.pop_back();
      objectVisibleStates_.pop_back();
      objectPositions_.pop_back();
      objectRotations_.pop_back();
      objectScales_.pop_back();
      modelCount_ = objectNames_.size();
      lastError_ = errMsg;
      return -1;
    }

    Slic3r::ModelInstance *instance = obj->add_instance();
    obj->ensure_on_bed();
    centerInstanceOnCurrentPlate(obj, instance);
    if (m_plateList)
    {
      OWzx::PartPlate *cur = m_plateList->currentPlate();
      if (cur)
        cur->addInstance(newIdx, 0);
    }
    lastError_.clear();
    emit projectChanged();
    return newIdx;
  }
  catch (const std::exception &ex)
  {
    lastError_ = tr("添加文字失败：%1").arg(QString::fromUtf8(ex.what()));
    return -1;
  }
}

// Only translate untouched generated names. Imported names and user edits
// are project data, even when they happen to match a primitive label.
QString ProjectService::objectDisplayName(int index) const
{
  const QString name = objectNames_.value(index);
  if (!name.isEmpty() && primitiveNameKeys_.value(objectStableId(index)) == name)
    return QCoreApplication::translate("ProjectService", name.toUtf8().constData());
  return name;
}

int ProjectService::addPrimitiveToPlate(int type, const std::vector<double> &size)
{
  // Object display names in OWzx::Primitives::Type order
  // (cube/sphere/cylinder/cone/torus/disc); upstream names each new
  // primitive after its type as well (GUI_ObjectList.cpp load_generic_subobject).
  static const char *primNames[] = {
      QT_TRANSLATE_NOOP("ProjectService", "立方体"),
      QT_TRANSLATE_NOOP("ProjectService", "球体"),
      QT_TRANSLATE_NOOP("ProjectService", "圆柱体"),
      QT_TRANSLATE_NOOP("ProjectService", "圆锥体"),
      QT_TRANSLATE_NOOP("ProjectService", "圆环体"),
      QT_TRANSLATE_NOOP("ProjectService", "圆盘"),
  };
  static_assert(sizeof(primNames) / sizeof(primNames[0]) == OWzx::Primitives::kTypeCount,
                "primitive name table must match the canonical primitive enum");
  if (!OWzx::Primitives::isValidType(type))
  {
    lastError_ = tr("创建原始体失败：类型无效");
    return -1;
  }

  try
  {
    if (!model_)
    {
      model_ = new Slic3r::Model();
      model_->add_default_instances();
    }

    auto *obj = model_->add_object();
    obj->name = primNames[type];

    // Same geometry source as addPrimitive: upstream create_mesh
    // (GUI_ObjectList.cpp:2581-2604) via OWzx::Primitives::makeIndexedMesh,
    // now honoring the size dialog's per-type dimensions ({} -> the
    // built-in 20 mm reference defaults).
    obj->add_volume(Slic3r::TriangleMesh(OWzx::Primitives::makeIndexedMesh(type, size)));
    Slic3r::ModelInstance *primInstance = obj->add_instance();
    // FB-R5-06: instance offsets are absolute plate-grid coordinates (the
    // render path no longer re-centres the scene), so a new primitive must be
    // placed on the CURRENT plate's centre like every other creation path
    // (upstream adds new objects at the plate centre). It used to stay at the
    // world origin and rely on the render-side union re-centring.
    centerInstanceOnCurrentPlate(obj, primInstance);
    int newIdx = int(model_->objects.size()) - 1;
    objectNames_.push_back(QString::fromUtf8(primNames[type]));
    primitiveNameKeys_.insert(objectStableId(newIdx), objectNames_.last());
    objectModuleNames_.push_back("default");
    objectPrintableStates_.push_back(true);
    objectVisibleStates_.push_back(true);
    objectPositions_.push_back(QVector3D(0, 0, 0));
    objectRotations_.push_back(QVector3D(0, 0, 0));
    objectScales_.push_back(QVector3D(1, 1, 1));
    modelCount_ = objectNames_.size();

    // Add to current plate
    if (m_plateList) {
      OWzx::PartPlate *cur = m_plateList->currentPlate();
      if (cur) cur->addInstance(newIdx, 0);
    }

    lastError_.clear();
    emit projectChanged();
    return newIdx;
  }
  catch (const std::exception &ex)
  {
    lastError_ = tr("创建原始体失败：%1").arg(QString::fromLatin1(ex.what()));
    return -1;
  }
}
