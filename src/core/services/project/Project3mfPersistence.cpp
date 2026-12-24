// X3 (ObjectList::boolean combine): the CSGMesh headers pull oneTBB, whose
// profiling.h uses `emit` as an identifier - Qt's empty `emit` macro (defined
// by ProjectService.h -> QObject and every Qt header after it) breaks it
// (C2059 inside tbb/profiling.h). This file cannot use the CameraStream.cpp-
// style `#undef emit` (it writes `emit projectChanged()` throughout), so the
// TBB-touching headers are included BEFORE any Qt-bearing header instead.
#include <libslic3r/Point.hpp>                          // Transform3f/Eigen aliases
#include <libslic3r/CSGMesh/ModelToCSGMesh.hpp>        // X3: model_to_csgmesh
#include <libslic3r/CSGMesh/PerformCSGMeshBooleans.hpp> // X3: mcut CSG union

#include "core/services/ProjectService.h"
#include "core/services/project/MeshExport.h"
#include "core/services/project/ProjectServiceInternal.h"
#include "core/services/project/PlateArchiveMembers.h"
#include "core/services/SliceArtifactExtractor.h"  // Batch 4A slice_info fill
#include "core/rendering/SceneRenderStore.h"
#include "core/services/StepMeshPrompt.h"

#include "core/util/PrintableArea.h"  // owzx::flatPointCoords (MP8 bed geometry parse)

#include "core/services/PresetService.h"  // G-13: project-embedded presets

#include "core/util/ExportFile.h"
#include "core/services/project/ArchiveTarget.h"
#include <filesystem>
#include <QFileInfo>
#include <QFile>
#include <QSaveFile>
#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QDebug>
#include <QVariant>
#include <QSet>
#include <QRegularExpression>
#include <QTextStream>
#include <QTemporaryDir>
#include "core/util/LocalPath.h"
#include <QDataStream>
#include <QImage>
#include <QPainter>
#include <QBuffer>
#include <QThread>
#include <algorithm>
#include <map>
#include <QMetaObject>
#include <QPointer>
#include <QFutureWatcher>
#include <QPromise>
#include <QScopeGuard>
#include <QCoreApplication>
#include <QDateTime>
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
#include <libslic3r_version.h>
#include <libslic3r/SLA/Hollowing.hpp>   // Phase HOLLOW: sla::DrainHole for hollow gizmo
#include <libslic3r/miniz_extension.hpp>  // Phase 97: open_zip_reader/close_zip_reader for thumbnail extraction
#include <cstring> // memcpy

// Phase 97 (THUMBRT-01): forward declaration -- the definition (with full
// root-cause writeup) is below near qimageToThumbnailData. The model-load
// read blocks (loadFile/loadProject) call it before the definition site.

using namespace OWzx::ProjectInternal;

namespace {

// Match export_stl(as_one): include each model part once per instance,
// applying volume and instance transforms in that order.
void appendExportMesh(Slic3r::TriangleMesh &combined, const Slic3r::ModelObject &object)
{
  for (const auto *volume : object.volumes) {
    if (!volume || !volume->is_model_part())
      continue;
    Slic3r::TriangleMesh volumeMesh(volume->mesh());
    volumeMesh.transform(volume->get_transformation().get_matrix(), true);
    if (object.instances.empty()) {
      combined.merge(volumeMesh);
      continue;
    }
    for (const auto *instance : object.instances) {
      if (!instance)
        continue;
      Slic3r::TriangleMesh instanceMesh(volumeMesh);
      instanceMesh.transform(instance->get_transformation().get_matrix(), true);
      combined.merge(instanceMesh);
    }
  }
}

Slic3r::TriangleMesh mergedExportMesh(const Slic3r::Model &model)
{
  Slic3r::TriangleMesh mesh;
  for (const auto *object : model.objects)
    if (object)
      appendExportMesh(mesh, *object);
  return mesh;
}

// The upstream writers take a path, and some ignore fclose errors. Check
// the encoded result before publishing it on the destination filesystem.
bool encodeMesh(Slic3r::TriangleMesh &mesh, const QString &path, QStringView format)
{
  const QByteArray utf8Path = path.toUtf8();
  if (format == u"stl")
    return mesh.write_binary(utf8Path.constData())
        && QFileInfo(path).size() == 84 + 50 * qint64(mesh.its.indices.size());
  if (format == u"obj") {
    if (!its_write_obj(mesh.its, utf8Path.constData()))
      return false;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
      return false;
    qint64 lines = 0;
    QByteArray block;
    do {
      block = file.read(256 * 1024);
      if (file.error() != QFileDevice::NoError || block.isEmpty())
        return false;
      lines += block.count('\n');
    } while (!file.atEnd());
    return block.endsWith('\n') && lines == qint64(mesh.its.vertices.size() + mesh.its.indices.size());
  }
  if (format == u"drc") {
    Slic3r::TriangleMesh decoded;
    return Slic3r::store_drc(utf8Path.constData(), &mesh, DRC_BITS_DEFAULT)
        && Slic3r::load_drc(utf8Path.constData(), &decoded)
        && decoded.its.indices.size() == mesh.its.indices.size();
  }
  return false;
}

bool writeMesh(Slic3r::TriangleMesh &mesh, const OWzx::ExportDestination &target, QStringView format,
               const std::function<bool()> &canPublish = {})
{
  if (target.parent.isEmpty())
    return false;
  // Give the path-based encoder a private name without retaining a second
  // open handle that prevents publication on Windows.
  QTemporaryDir stage(QDir(target.parent).filePath(QStringLiteral(".owzx-mesh-XXXXXX")));
  if (!stage.isValid())
    return false;
  const QString staged = stage.filePath(QStringLiteral("mesh.") + format.toString());
  return encodeMesh(mesh, staged, format) && (!canPublish || canPublish()) && target.publish(staged);
}

QString meshFileStem(QString name)
{
  // Plater.cpp get_save_file strips repeated model extensions, longest first.
  static const QRegularExpression extension(
      QStringLiteral(R"(\.(gcode\.3mf|zip\.amf|stl|3mf|obj|step|stp|amf|xml|drc|ply|svg|oltp|gltf|glb|fbx|usd|usda|usdc|usdz|abc)$)"),
      QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression edges(QStringLiteral("^[. ]+|[. ]+$"));
  static const QRegularExpression invalid(QStringLiteral(R"([\\/:*?"<>|\x00-\x1f])"));
  name.replace(invalid, QStringLiteral("_"));
  for (;;) {
    name.remove(edges);
    const auto match = extension.match(name);
    if (!match.hasMatch())
      break;
    name.truncate(match.capturedStart());
  }
  if (name.isEmpty())
    name = QStringLiteral("object");
  return name;
}

QList<int> allObjects(const ProjectService &project)
{
  QList<int> indices;
  for (int i = 0; i < project.modelCount(); ++i)
    indices.append(i);
  return indices;
}

} // namespace

bool OWzx::prepareMeshExport(const ProjectService &project, QList<int> indices, const QString &path,
                             const QString &format, bool separateFiles, bool allowReplacement,
                             MeshExportPlan &plan, QString &error)
{
  if (indices.isEmpty() || path.trimmed().isEmpty() || path.contains(QChar::Null)
      || (format != "stl" && format != "obj" && format != "drc")) {
    error = ProjectService::tr("No export target was supplied");
    return false;
  }
  const auto *model = project.rawModel();
  if (!model || project.loading()) {
    error = ProjectService::tr("No model is loaded");
    return false;
  }
  std::sort(indices.begin(), indices.end());
  indices.erase(std::unique(indices.begin(), indices.end()), indices.end());
  for (int index : std::as_const(indices)) {
    if (index < 0 || size_t(index) >= model->objects.size() || !model->objects[size_t(index)]) {
      error = ProjectService::tr("Invalid export object");
      return false;
    }
  }

  const QDir directory = separateFiles ? QDir(path) : QFileInfo(path).absoluteDir();
  if (!directory.exists()) {
    error = ProjectService::tr("Export directory does not exist");
    return false;
  }
  plan = {};
  plan.format = format;
  plan.indices = std::move(indices);
  plan.separateFiles = separateFiles;
  const auto protectedPaths = ExportDestination::protectedPaths(&project);
  if (!separateFiles) {
    ExportDestination target;
    if (!ExportDestination::prepare(path, protectedPaths, allowReplacement, target, error)) {
      error = ProjectService::tr("Export failed");
      return false;
    }
    plan.targets.append(std::move(target));
    return true;
  }

  const auto names = project.objectNames();
  QSet<QString> reserved;
  for (const auto &source : protectedPaths)
    reserved.insert(ExportDestination::comparablePath(QFileInfo(source)));
  QHash<QString, int> nextNumber;
  for (int index : std::as_const(plan.indices)) {
    const auto stem = meshFileStem(names.value(index));
    int &number = nextNumber[stem];
    for (;;) {
      const QString tag = number ? QStringLiteral("(%1)").arg(number) : QString();
      ++number;
      const QFileInfo candidate(directory, stem + tag + QLatin1Char('.') + format);
      const QString key = ExportDestination::comparablePath(candidate);
      if (reserved.contains(key) || candidate.exists() || candidate.isSymLink())
        continue;
      ExportDestination target;
      if (!ExportDestination::prepare(candidate.absoluteFilePath(), {}, false, target, error)) {
        error = ProjectService::tr("Export failed");
        return false;
      }
      reserved.insert(key);
      plan.targets.append(std::move(target));
      break;
    }
  }
  return true;
}

OWzx::MeshExportOutcome OWzx::exportModelMesh(const Slic3r::Model &model, const MeshExportPlan &plan)
{
  MeshExportOutcome outcome;
  try {
    for (qsizetype n = 0; n < plan.targets.size(); ++n) {
      Slic3r::TriangleMesh mesh;
      if (plan.separateFiles)
        appendExportMesh(mesh, *model.objects.at(size_t(plan.indices.at(n))));
      else
        for (int index : plan.indices)
          appendExportMesh(mesh, *model.objects.at(size_t(index)));
      if (mesh.empty()) {
        outcome.result = MeshExportResult::Empty;
        return outcome;
      }
      const auto &target = plan.targets.at(n);
      if (!writeMesh(mesh, target, plan.format, plan.canPublish))
        return outcome;
      outcome.paths.append(target.path);
    }
  } catch (const std::exception &) {
    return outcome;
  }
  if (!outcome.paths.isEmpty())
    outcome.result = MeshExportResult::Written;
  return outcome;
}

QString ProjectService::exportStlToDirectory(const QString &directory, const QString &baseName)
{
  if (!model_ || directory.isEmpty() || !QDir(directory).exists()) {
    lastError_ = tr("Export failed");
    return {};
  }
  auto mesh = mergedExportMesh(*model_);
  if (mesh.empty()) {
    lastError_ = tr("No printable mesh to export");
    return {};
  }
  const QString path = OWzx::availableExportPath(QDir(directory), meshFileStem(baseName), QStringLiteral(".stl"));
  OWzx::ExportDestination target;
  if (!OWzx::ExportDestination::prepare(path, OWzx::ExportDestination::protectedPaths(this),
                                        false, target, lastError_) || !writeMesh(mesh, target, u"stl")) {
    lastError_ = tr("Export failed");
    return {};
  }
  lastError_.clear();
  return path;
}

bool ProjectService::exportModel(const QString &filePath, const QString &format)
{
  if (!model_) {
    qWarning("[Project] exportModel: no model loaded");
    return false;
  }
  const auto ext = format.toLower();
  if (ext == "stl" || ext == "obj") {
    OWzx::MeshExportPlan plan;
    if (!OWzx::prepareMeshExport(*this, allObjects(*this), OWzx::urlToLocalPath(filePath),
                                  ext, false, true, plan, lastError_))
      return false;
    const auto result = OWzx::exportModelMesh(*model_, plan).result;
    if (result == OWzx::MeshExportResult::Written) {
      lastError_.clear();
      return true;
    }
    lastError_ = result == OWzx::MeshExportResult::Empty
        ? tr("No printable mesh to export") : tr("Export failed");
    return false;
  }
  // Export a full archive without changing the current project's identity.
  if (ext == "3mf") {
    ArchiveTarget target;
    const auto path = OWzx::urlToLocalPath(filePath);
    QString error;
    if (loadInFlight() || saving_ || !OWzx::isProjectArchivePath(path)
        || !target.prepare(this, path, {}, true, error)) {
      lastError_ = tr("无法导出工程副本，请选择其他 3MF 文件名。");
      return false;
    }
    ProjectSavePayload payload;
    return capture3mfPayload(target.destination.path, payload) && target.publish(payload, lastError_);
  }
  qWarning("[Project] exportModel: unsupported format %s", format.toUtf8().constData());
  return false;
}

QVariantMap ProjectService::takeProjectPresetSelection()
{
  QVariantMap out = m_projectPresetSelectionFromLoad;
  m_projectPresetSelectionFromLoad.clear();
  return out;
}

QVariantList ProjectService::takeProjectEmbeddedPresets()
{
  QVariantList out;
  out.swap(m_projectEmbeddedPresetsFromLoad);
  return out;
}

void ProjectService::cancelLoad()
{
  if (!activeCancelFlag_)
    return;
  activeCancelFlag_->store(true);
}



// Phase 112 (MEASURE-01): per-volume ITS accessor. See the ownership contract
// in ProjectService.h (MI-02/MI-03/MI-04/MI-05/MI-06). Shallow-share via
// the shared_ptr aliasing constructor: the returned shared_ptr shares the
// ModelVolume's m_mesh refcount and points at &mesh.its, so the TriangleMesh
// (and its ITS) stays alive as long as ANY caller holds the result.
std::shared_ptr<const indexed_triangle_set>
ProjectService::volumeMeshIts(int objectIndex, int volumeIndex) const
{
  // MI-05: defensive null return. No model, no object, no volume -> nullptr.
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
    return nullptr;

  const auto *obj = model_->objects[size_t(objectIndex)];
  if (!obj || volumeIndex < 0 || size_t(volumeIndex) >= obj->volumes.size())
    return nullptr;

  const Slic3r::ModelVolume *volume = obj->volumes[size_t(volumeIndex)];
  if (!volume)
    return nullptr;

  // ModelVolume::mesh_ptr() returns the internal std::shared_ptr<const
  // TriangleMesh> (Model.hpp:856). Grab it so the aliasing pointer keeps the
  // TriangleMesh alive.
  const std::shared_ptr<const Slic3r::TriangleMesh> meshPtr = volume->mesh_ptr();
  if (!meshPtr)
    return nullptr;

  // MI-05: also guard against an empty mesh (no geometry) so callers do not
  // receive an ITS they would immediately reject. its.vertices + its.indices
  // are the same fields meshData()/meshBatchSourceObjectIndices() check at
  // :339 and :563.
  const indexed_triangle_set &its = meshPtr->its;
  if (its.vertices.empty() || its.indices.empty())
    return nullptr;

  // MI-03 shallow-share: alias meshPtr's refcount onto &its. Zero copy. The
  // returned shared_ptr owns one ref on the TriangleMesh; when the last holder
  // releases it, the TriangleMesh (and its `its` member) is destroyed.
  return std::shared_ptr<const indexed_triangle_set>(meshPtr, &its);
}

// Phase 120 (PAINT-01): per-volume TriangleMesh accessor. See the ownership
// contract in ProjectService.h (mirrors volumeMeshIts MI-02..MI-06). The
// aliasing target is the TriangleMesh itself (not &its like volumeMeshIts) so
// TriangleSelector::TriangleSelector(const TriangleMesh&, ...) can bind a
// stable reference whose lifetime is refcount-tied to ModelVolume::m_mesh.
//
// ModelVolume::mesh_ptr() returns the internal std::shared_ptr<const
// TriangleMesh> m_mesh (Model.hpp:856). Returning it directly (no aliasing
// constructor needed -- the target IS the TriangleMesh) keeps the refcount and
// therefore the TriangleMesh alive for as long as any PaintEngine selector
// holds the result.
std::shared_ptr<const Slic3r::TriangleMesh>
ProjectService::volumeMeshTriangleMesh(int objectIndex, int volumeIndex) const
{
  // MI-05: defensive null return. No model, no object, no volume -> nullptr.
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
    return nullptr;

  const auto *obj = model_->objects[size_t(objectIndex)];
  if (!obj || volumeIndex < 0 || size_t(volumeIndex) >= obj->volumes.size())
    return nullptr;

  const Slic3r::ModelVolume *volume = obj->volumes[size_t(volumeIndex)];
  if (!volume)
    return nullptr;

  // mesh_ptr() returns the internal shared_ptr<const TriangleMesh>
  // (Model.hpp:856). Grab it so the TriangleMesh stays alive for any
  // TriangleSelector that references it. nullptr guard: a freshly-reset
  // volume can have an empty mesh.
  std::shared_ptr<const Slic3r::TriangleMesh> meshPtr = volume->mesh_ptr();
  if (!meshPtr)
    return nullptr;

  // MI-05: guard against an empty mesh (no geometry) so callers do not receive
  // a TriangleMesh TriangleSelector would reject. its.vertices + its.indices
  // mirror the volumeMeshIts empty-mesh check above.
  const indexed_triangle_set &its = meshPtr->its;
  if (its.vertices.empty() || its.indices.empty())
    return nullptr;

  // Return the shared_ptr directly (the aliasing target IS the TriangleMesh,
  // so no aliasing constructor needed -- this differs from volumeMeshIts
  // which aliases onto &its). The refcount keeps the TriangleMesh alive.
  return meshPtr;
}

// ── Layer range support (对齐上游 ModelObject::layer_config_ranges) ──


bool ProjectService::exportObjects(const QList<int> &objectIndices,
                                       const QString &outputPath,
                                       bool separateFiles,
                                       bool drcFormat)
{
  OWzx::MeshExportPlan plan;
  const auto format = drcFormat ? QStringLiteral("drc") : QStringLiteral("stl");
  if (!OWzx::prepareMeshExport(*this, objectIndices, OWzx::urlToLocalPath(outputPath),
                                format, separateFiles, true, plan, lastError_))
    return false;
  const auto result = OWzx::exportModelMesh(*model_, plan).result;
  if (result != OWzx::MeshExportResult::Written) {
    lastError_ = result == OWzx::MeshExportResult::Empty
        ? tr("Selected object has no printable mesh") : tr("Export failed");
    return false;
  }
  lastError_.clear();
  return true;
}

bool ProjectService::capture3mfPayload(const QString &path, ProjectSavePayload &payload,
                                       bool includePlateState)
{
  Q_ASSERT(QThread::currentThread() == thread());
  if (m_capturing3mf) {
    lastError_ = saveBusyReason();
    return false;
  }
  m_capturing3mf = true;
  const QPointer<ProjectService> receiver(this);
  const auto release = qScopeGuard([receiver] {
    if (receiver)
      receiver->m_capturing3mf = false;
  });
  emit projectPresetSnapshotRequested();
  if (!receiver)
    return false;
  if (!buildProjectSavePayload(model_, m_plateList.get(), m_projectConfigOverlay,
                               m_projectEmbeddedPresets, path, payload)) {
    lastError_ = tr("3MF 保存失败");
    return false;
  }
  if (includePlateState) {
    payload.sidecarBytes = buildOwzxPlateFilamentStateBytes(m_plateList.get());
    if (const auto serialize = m_parametricCadSerializer)
      payload.parametricCadBytes = serialize();
  }
  return !receiver.isNull();
}

bool ProjectService::storeProject3mf(const QString &filePath)
{
  if (!model_)
    return false;

  // U8: the entire writer input set (deep Model copy, PlateData list,
  // thumbnail bytes, embedded-preset objects, overlay config) is snapshotted
  // by buildProjectSavePayload into a payload that the store call below
  // borrows; the async save path hands the SAME payload to its QtConcurrent
  // worker, so the sync and async writers cannot drift. Retry/diagnostics/
  // error mapping live in runStoreBbs3mf.
  ProjectSavePayload payload;
  if (!capture3mfPayload(filePath, payload))
    return false;
  QString storeErr;
  if (!runStoreBbs3mf(payload, storeErr))
  {
    lastError_ = storeErr;
    emit projectChanged();
    return false;
  }
  return true;

}

// ── U8 (保存/自动备份移 worker): async entries ─────────────────────────────
// A service-owned watcher observes the job. The GUI builds the writer
// snapshot, the QtConcurrent worker runs store_bbs_3mf (+ the OWzx sidecar
// rewrite for project saves), and the terminal outcome is delivered on the
// GUI thread where the bookkeeping + signals fire. The busy gate (saving_)
// serializes jobs: one write at a time, mid-flight requests rejected — a
// queued STALE snapshot would overwrite newer project state, which is the
// one re-entrancy mode a save must never have.

bool ProjectService::saveProjectAsync(const QString &filePath)
{
  return startAsyncSave(filePath, AsyncSaveKind::Project);
}

bool ProjectService::saveProjectAsAsync(const QString &filePath)
{
  return startAsyncSave(filePath, AsyncSaveKind::ProjectAs);
}

bool ProjectService::saveProjectAsGuarded(const QString &path, bool replace,
                                          std::function<bool()> authorized)
{
  return authorized
      && startAsyncSave(path, AsyncSaveKind::ProjectAs, std::move(authorized), replace);
}

bool ProjectService::exportNew3mfAsync(const QString &path, std::function<bool()> authorized,
                                      std::function<void(bool)> finished)
{
  return authorized && finished
      && startAsyncSave(path, AsyncSaveKind::Export3mf, std::move(authorized), false, std::move(finished));
}

bool ProjectService::writeProjectSnapshotAsync(const QString &filePath)
{
  return startAsyncSave(filePath, AsyncSaveKind::Snapshot);
}

bool ProjectService::export3mfAsync(const QString &filePath)
{
  return startAsyncSave(filePath, AsyncSaveKind::Export3mf);
}

// U8 复核（中 3）: the ONE success-bookkeeping body behind saveProject
// (archive branch), saveProjectAs and the async delivery lambda — a
// future field lands on all of them or none (the byte-level sync/async
// unification extends to the bookkeeping layer).
void ProjectService::applyProjectSaveBookkeeping(AsyncSaveKind kind,
                                                     const QString &filePath)
{
  sourceFilePath_ = filePath;
  if (kind == AsyncSaveKind::ProjectAs)
    currentProjectPath_ = filePath;
  projectName_ = QFileInfo(filePath).completeBaseName();
  lastError_.clear();
  emit projectChanged();
}

bool ProjectService::startAsyncSave(const QString &filePath, AsyncSaveKind kind,
                                    std::function<bool()> authorized, bool replace,
                                    std::function<void(bool)> finished)
{
  const QPointer<ProjectService> receiver(this);
  if (authorized && (!authorized() || !receiver))
    return false;
  // Snapshots have a private staging suffix (.3mf.tmp).
  if (kind != AsyncSaveKind::Snapshot && !OWzx::isProjectArchivePath(filePath))
  {
    lastError_ = tr("请将项目保存为 .3mf 或 .cxprj 文件");
    return false;
  }

  if (loadInFlight())
  {
    lastError_ = tr("加载中，无法保存");
    if (kind != AsyncSaveKind::Snapshot && kind != AsyncSaveKind::Export3mf)
      emit projectChanged();  // saveProject/saveProjectAs parity
    return false;
  }
  if (saving_)
  {
    lastError_ = saveBusyReason();
    if (kind != AsyncSaveKind::Snapshot && kind != AsyncSaveKind::Export3mf)
      emit projectChanged();
    return false;
  }

  if (kind == AsyncSaveKind::Snapshot || kind == AsyncSaveKind::Export3mf)
  {
    // writeProjectSnapshot parity: no Model → no backup (qWarning, false).
    if (!model_)
    {
      qWarning("[Project] writeProjectSnapshotAsync: no model loaded");
      return false;
    }
  }
  else
  {
    // saveProject parity (Q10-1): a plate-only 3MF still needs a Model
    // carrier; a JSON-format load resets model_ to null, so a fresh empty
    // Model matches the upstream emptied-project payload exactly.
    if (!model_)
      model_ = new Slic3r::Model();
  }

  ArchiveTarget target;
  {
    QString reason;
    const bool inPlace = kind != AsyncSaveKind::Export3mf && replace
        && !currentProjectPath_.isEmpty() && filePath == currentProjectPath_;
    const bool allowReplace = replace || kind == AsyncSaveKind::Snapshot;
    if (!(inPlace ? OWzx::ExportDestination::prepare(filePath, {}, true, target.destination, reason)
                  : target.prepare(this, filePath, {}, allowReplace, reason))) {
      lastError_ = reason.isEmpty() ? tr("3MF 保存失败") : reason;
      return false;
    }
    if (authorized)
      authorized = OWzx::ExportDestination::workerGuard(this, std::move(authorized));
  }

  auto payload = std::make_shared<ProjectSavePayload>();
  saving_ = true;
  if (!capture3mfPayload(filePath, *payload)) {
    if (receiver) saving_ = false;
    return false;
  }
  emit savingChanged();
  if (!receiver) return false;

  struct SaveResult { bool ok; QString error; };
  auto write = [payload = std::move(payload), target = std::move(target),
                authorized = std::move(authorized)]() mutable {
    QString errText;
    bool ok = false;
    try
    {
      ok = target.destination.path.isEmpty() ? runStoreBbs3mf(*payload, errText)
                                           : target.publish(*payload, errText, nullptr, authorized);
    }
    catch (const std::exception &ex)
    {
      ok = false;
      errText = ProjectService::tr("3MF 保存异常: %1").arg(QString::fromStdString(ex.what()));
    }
    catch (...)
    {
      ok = false;
      errText = ProjectService::tr("3MF 保存异常");
    }
    return SaveResult{ok, std::move(errText)};
  };

  auto *watcher = new QFutureWatcher<SaveResult>(this);
  connect(watcher, &QFutureWatcherBase::finished, this,
          [receiver, watcher, filePath, kind, finished = std::move(finished)] {
      watcher->deleteLater();
      const auto [ok, errText] = watcher->isCanceled()
          ? SaveResult{false, ProjectService::tr("3MF 保存失败")} : watcher->result();
      receiver->saving_ = false;
      emit receiver->savingChanged();
      if (!receiver) return;
      if (ok) {
        if (kind == AsyncSaveKind::Snapshot || kind == AsyncSaveKind::Export3mf)
          qDebug("[Project] async project snapshot written: %s", filePath.toUtf8().constData());
        else
          receiver->applyProjectSaveBookkeeping(kind, filePath);
      } else {
        receiver->lastError_ = errText;
        if (kind != AsyncSaveKind::Snapshot && kind != AsyncSaveKind::Export3mf)
          emit receiver->projectChanged();
      }
      if (!receiver) return;
      if (finished)
        finished(ok);
      else if (kind == AsyncSaveKind::Snapshot || kind == AsyncSaveKind::Export3mf)
        emit receiver->snapshotFinished(ok, filePath, errText);
      else
        emit receiver->saveFinished(ok, filePath, errText);
  }, Qt::QueuedConnection);
  watcher->setFuture(QtConcurrent::run(std::move(write)));
  return true;
}

// v2.4 IO-01: 项目保存（调用 libslic3r store_3mf 真实导出 .3mf）
// 对齐上游 Plater::save_project → export_3mf (Plater.cpp:12165)
void ProjectService::setProjectConfigOverlay(const QVariantMap &overlay)
{
  // v5.16 (PSET2-06): stored verbatim; saveProjectAs applies it into the
  // DynamicPrintConfig handed to store_3mf so a reload restores the preset
  // selection state (ConfigViewModel::applyProjectConfig consumes the keys).
  m_projectConfigOverlay = overlay;
}

bool ProjectService::saveProjectAs(const QString &filePath)
{
    if (!OWzx::isProjectArchivePath(filePath)) {
        lastError_ = tr("请将项目保存为 .3mf 或 .cxprj 文件");
        return false;
    }
    // R-P0.4: "Save As" must produce the SAME archive as "Save" -- the full
    // storeProject3mf writer (plate_data_list + per-plate thumbnails, upstream
    // Plater::save_project -> export_3mf, Plater.cpp:12165) plus the OWzx
    // plate filament-state sidecar. The previous inline Prusa-style
    // store_3mf silently dropped ALL multi-plate state, so reloading a
    // multi-plate project collapsed every object onto plate 1 with names /
    // locks / thumbnails / filament maps lost (silent data loss).
    if (loading_) {
        lastError_ = tr("加载中，无法保存");
        emit projectChanged();
        return false;
    }
    // U8: see saveProject — serialize against an in-flight async save job.
    if (saving_) {
        lastError_ = saveBusyReason();
        emit projectChanged();
        return false;
    }
    if (!model_) {
        qWarning("[Project] saveProjectAs: no model loaded");
        return false;
    }
    if (!storeProject3mf(filePath))
        return false;
    applyProjectSaveBookkeeping(AsyncSaveKind::ProjectAs, filePath);
    return true;
}

bool ProjectService::writeProjectSnapshot(const QString &filePath)
{
    // Phase 241 (PAGE-04): backup primitive. Same FULL writer as saveProject
    // (R-P0.4: the previous Prusa-style store_3mf dropped plate_data_list /
    // thumbnails, so restoring a backup collapsed the project onto plate 1),
    // but currentProjectPath_ / sourceFilePath_ stay untouched so a backup
    // never hijacks the user's current project (upstream backup_switch also
    // writes to a separate cache copy, not the project file).
    if (loading_) {
        lastError_ = tr("加载中，无法保存");
        return false;
    }
    // U8: see saveProject — serialize against an in-flight async save job
    // (snapshot parity: this primitive does not emit projectChanged).
    if (saving_) {
        lastError_ = saveBusyReason();
        return false;
    }
    if (!model_) {
        qWarning("[Project] writeProjectSnapshot: no model loaded");
        return false;
    }
    const bool ok = storeProject3mf(filePath);
    if (!ok)
        qWarning("[Project] snapshot store failed for: %s", filePath.toUtf8().constData());
    else
        qDebug("[Project] project snapshot written: %s", filePath.toUtf8().constData());
    return ok;
}

bool ProjectService::saveProject(const QString &filePath)
{
  if (loading_)
  {
    lastError_ = tr("加载中，无法保存");
    emit projectChanged();
    return false;
  }
  // U8: an in-flight async save owns the writer state; a concurrent sync save
  // would interleave bookkeeping with the worker's GUI-thread delivery.
  if (saving_)
  {
    lastError_ = saveBusyReason();
    emit projectChanged();
    return false;
  }

  // Q10-1: the target suffix decides the container, never the object count.
  // Upstream Plater::save_project (Plater.cpp:15359) exports a real 3MF for
  // EVERY project including an empty one (no objects.empty() gate), so a
  // user-picked .3mf destination must always receive a genuine 3MF container
  // -- the previous "empty model -> JSON fallback" path wrote JSON text into
  // a .3mf file, a fake 3MF only this app could reopen (parse-fail fallback).
  if (OWzx::isProjectArchivePath(filePath))
  {
    // A JSON-format project load resets model_ to null (see the JSON loader's
    // state reset); a plate-only 3MF still needs a Model carrier, and a fresh
    // empty Model matches that payload exactly (upstream writes the same
    // plate-only archive for an emptied project).
    if (!model_)
      model_ = new Slic3r::Model();

    // Phase 237 (VIEW-06): the writer block lives in storeProject3mf now.
    if (!storeProject3mf(filePath))
      return false;

    applyProjectSaveBookkeeping(AsyncSaveKind::Project, filePath);
    return true;
  }
  // Only explicit legacy JSON requests may write metadata.
  if (!filePath.endsWith(QStringLiteral(".json"), Qt::CaseInsensitive))
  {
    lastError_ = tr("请将项目保存为 .3mf 或 .cxprj 文件");
    return false;
  }
  return exportProjectMetadata(filePath);
}

bool ProjectService::exportProjectMetadata(const QString &filePath)
{
  if (loading_ || saving_ || !filePath.endsWith(QStringLiteral(".json"), Qt::CaseInsensitive))
    return false;

  QJsonDocument doc;
  QJsonObject root;

  root[QStringLiteral("name")] = projectName_;
  root[QStringLiteral("source")] = sourceFilePath_;
  root[QStringLiteral("currentPlate")] = m_plateList ? m_plateList->currentPlateIndex() : -1;
  // Persist list geometry; absent fields retain PartPlateList defaults on load.
  if (m_plateList)
  {
    root[QStringLiteral("plateWidth")] = m_plateList->plateWidth();
    root[QStringLiteral("plateDepth")] = m_plateList->plateDepth();
    root[QStringLiteral("plateHeight")] = m_plateList->plateHeight();
    // PLATE-PRINT-LIFECYCLE (batch 4): list-level raw exclude areas, the JSON
    // mirror of the 3MF bed_exclude_area round-trip.
    QJsonArray excludeArr;
    for (const auto &pt : m_plateList->excludeAreas())
      excludeArr.append(QJsonArray{pt.x(), pt.y()});
    if (!excludeArr.isEmpty())
      root[QStringLiteral("bedExcludeArea")] = excludeArr;
  }

  // Save plates
  QJsonArray platesArr;
  const int plateCount = m_plateList ? m_plateList->plateCount() : 0;
  for (int p = 0; p < plateCount; ++p)
  {
    const OWzx::PartPlate *pp = m_plateList->plate(p);
    QJsonObject plateObj;
    plateObj[QStringLiteral("name")] = pp
        ? QString::fromStdString(pp->name().empty() ? std::string() : pp->name())
        : QStringLiteral("Plate %1").arg(p + 1);
    if (pp && pp->name().empty())
      plateObj[QStringLiteral("name")] = QStringLiteral("Plate %1").arg(p + 1);
    plateObj[QStringLiteral("locked")] = pp ? pp->isLocked() : false;
    plateObj[QStringLiteral("bedType")] = pp ? pp->bedType() : 0;
    plateObj[QStringLiteral("printSequence")] = pp ? pp->printSequence() : 0;
    plateObj[QStringLiteral("spiralMode")] = pp ? pp->spiralMode() : 0;
    plateObj[QStringLiteral("firstLayerSeqChoice")] = pp ? pp->firstLayerSeqChoice() : 0;
    // Save first layer extruder order
    {
      QJsonArray seqArr;
      if (pp)
        for (int v : pp->firstLayerSeqOrder()) seqArr.append(v);
      plateObj[QStringLiteral("firstLayerSeqOrder")] = seqArr;
    }
    plateObj[QStringLiteral("otherLayersSeqChoice")] = pp ? pp->otherLayersSeqChoice() : 0;
    // Save other layers sequence entries
    {
      QJsonArray seqEntriesArr;
      if (pp)
      {
        for (const auto &entry : pp->otherLayersSeqEntries())
        {
          QJsonObject entryObj;
          entryObj[QStringLiteral("beginLayer")] = entry.beginLayer;
          entryObj[QStringLiteral("endLayer")] = entry.endLayer;
          QJsonArray orderArr;
          for (int v : entry.extruderOrder) orderArr.append(v);
          entryObj[QStringLiteral("order")] = orderArr;
          seqEntriesArr.append(entryObj);
        }
      }
      plateObj[QStringLiteral("otherLayersSeqEntries")] = seqEntriesArr;
    }

    QJsonArray objsArr;
    const QList<int> plateObjs = pp ? m_plateList->objectIndicesOnPlate(p) : QList<int>{};
    for (int oi : plateObjs)
    {
      QJsonObject objObj;
      objObj[QStringLiteral("name")] = objectNames_.value(oi, QString());
      objObj[QStringLiteral("module")] = objectModuleNames_.value(oi, QString());
      objObj[QStringLiteral("printable")] = objectPrintableStates_.value(oi, true);
      objObj[QStringLiteral("visible")] = objectVisibleStates_.value(oi, true);

      // Save transforms
      const QVector3D pos = objectPositions_.value(oi, QVector3D(0, 0, 0));
      const QVector3D rot = objectRotations_.value(oi, QVector3D(0, 0, 0));
      const QVector3D scl = objectScales_.value(oi, QVector3D(1, 1, 1));
      objObj[QStringLiteral("position")] = QJsonArray{pos.x(), pos.y(), pos.z()};
      objObj[QStringLiteral("rotation")] = QJsonArray{rot.x(), rot.y(), rot.z()};
      objObj[QStringLiteral("scale")] = QJsonArray{scl.x(), scl.y(), scl.z()};

      // Save per-object overrides
      const auto oit = m_mockObjectOverrides.constFind(oi);
      if (oit != m_mockObjectOverrides.constEnd() && !oit->isEmpty())
      {
        QJsonObject overrides;
        for (auto kvIt = oit->constBegin(); kvIt != oit->constEnd(); ++kvIt)
          overrides[kvIt.key()] = QJsonValue::fromVariant(kvIt.value());
        objObj[QStringLiteral("overrides")] = overrides;
      }

      objsArr.append(objObj);
    }
    plateObj[QStringLiteral("objects")] = objsArr;
    // Persist the existing per-instance outside-area state. No new geometry
    // container is introduced because PartPlate already owns this set.
    QJsonArray outsideArr;
    if (pp)
    {
      for (const auto &key : pp->instanceOutsideSet())
      {
        outsideArr.append(QJsonArray{key.first, key.second});
      }
    }
    plateObj[QStringLiteral("outsideInstances")] = outsideArr;
    platesArr.append(plateObj);
  }
  root[QStringLiteral("plates")] = platesArr;

  doc.setObject(root);

  QSaveFile file(filePath);
  if (!file.open(QIODevice::WriteOnly))
  {
    lastError_ = tr("无法打开文件: %1").arg(filePath);
    return false;
  }
  const QByteArray data = doc.toJson(QJsonDocument::Indented);
  if (file.write(data) != data.size() || !file.commit())
  {
    lastError_ = tr("写入文件失败");
    return false;
  }
  lastError_.clear();
  return true;
}

QList<QList<std::pair<int, int>>> OWzx::ProjectInternal::plateArchiveMembers(
    const Slic3r::Model &model, const Slic3r::PlateDataPtrs &plates)
{
  // bbs_3mf.cpp:2496-2528 resolves archive object IDs via m_index_paths.
  // The importer can leave objects_and_instances empty and only set loaded_id.
  using Member = std::pair<int, int>;
  std::map<size_t, Member> byLoadedId;
  for (int oi = 0; oi < int(model.objects.size()); ++oi) {
    const auto *obj = model.objects[size_t(oi)];
    if (!obj) continue;
    for (int ii = 0; ii < int(obj->instances.size()); ++ii) {
      const auto *inst = obj->instances[size_t(ii)];
      if (!inst || !inst->loaded_id) continue;
      auto [it, inserted] = byLoadedId.emplace(inst->loaded_id, Member{oi, ii});
      if (!inserted) it->second = {-1, -1};
    }
  }
  QList<QList<Member>> result;
  result.reserve(qsizetype(plates.size()));
  std::set<Member> assigned;
  for (const auto *plate : plates) {
    auto &members = result.emplaceBack();
    if (!plate) continue;
    for (const auto &[oi, ii] : plate->objects_and_instances) {
      if (size_t(oi) >= model.objects.size()) continue;
      const auto *obj = model.objects[size_t(oi)];
      if (obj && size_t(ii) < obj->instances.size() && obj->instances[size_t(ii)]
          && assigned.emplace(oi, ii).second)
        members.emplaceBack(oi, ii);
    }
    for (const auto &item : plate->obj_inst_map) {
      const auto [instanceIndex, identifyId] = item.second;
      const auto match = byLoadedId.find(size_t(identifyId));
      if (match != byLoadedId.end() && match->second.first >= 0
          && match->second.second == instanceIndex && assigned.insert(match->second).second)
        members.append(match->second);
    }
    std::sort(members.begin(), members.end());
  }
  return result;
}

namespace {
// Workers build a detached candidate. The GUI takes it only after finished,
// so a failed parse or a retired request never publishes partial plate data.
struct ArchiveReadResult {
  std::unique_ptr<Slic3r::Model> loadedModel;
  bool ok = false;
  QString errorText;
  QString loadedProjectName;
  QString loadedProjectVersion;
  QStringList loadedPlateNames;
  QList<QList<std::pair<int, int>>> loadedMembers;
  QHash<QString, QVariant> loadedConfigMap;
  QVariantList embeddedPayload;
  OwzxPlateFilamentStates persistedFilamentStates;
  QByteArray loadedParametricCadBytes;
  QList<bool> pendingLocked;
  QList<int> pendingBedType;
  QList<int> pendingPrintSeq;
  QList<int> pendingSpiral;
  QList<QList<int>> pendingFirstLayerSeq;
  QList<QList<int>> pendingOtherLayersSeq;
  QList<int> pendingOtherLayersSeqNums;
  QList<QList<int>> pendingFilamentMaps;
  QList<int> pendingFilamentMapMode;
  QList<QList<int>> pendingFilamentNozzleMaps;
  QList<QList<int>> pendingFilamentVolumeMaps;
  QList<QString> pendingImexModes;
  QList<QString> pendingImexHeadMaps;
  QList<QImage> pendingThumbnails;
  // Absent bed dimensions retain the current plate defaults.
  int loadedBedWidthMm = -1;
  int loadedBedDepthMm = -1;
  int loadedBedHeightMm = -1;
  std::vector<Slic3r::Vec2d> loadedBedExcludeArea;
};

// Each upstream import stage restarts its percentage at zero. Give every
// stage its own inclusive 0..100 span in QPromise's monotonic progress range.
constexpr int stageSpan = 101;
} // namespace

bool ProjectService::loadProject(const QString &filePath)
{
  return loadProjectGuarded(filePath, false, {}, {});
}

bool ProjectService::loadProjectGuarded(const QString &filePath, bool recovery,
                                        std::function<bool()> canCommit,
                                        std::function<void(bool)> finished)
{
  // U8 复核（阻塞 1）: 与 saving_ 单槽对称——保存 worker 在飞时拒绝换工程。
  // 换工程替换 model_/sourceFilePath_/currentProjectPath_/projectName_，而在
  // 飞保存的交付会把派发时工程的记账（ProjectAs 含 currentProjectPath_）盖
  // 到新工程上，之后对新工程 Ctrl+S 会把新内容写进旧工程文件。U8 前该交织
  // 被同步保存的 GUI 阻塞排除。置于入口处，3MF 与 JSON 分支共用。
  if (loading_ || activeCancelFlag_) {
    lastError_ = tr("已有任务正在加载");
    return false;
  }
  if (saving_)
  {
    lastError_ = saveBusyReason();
    return false;
  }
  if (filePath.isEmpty())
  {
    lastError_ = tr("加载路径为空");
    return false;
  }

  QFileInfo fi(filePath);
  if (!fi.exists())
  {
    lastError_ = tr("文件不存在: %1").arg(filePath);
    return false;
  }

  // 3MF project load (对齐上游 Plater::load_project → Model::read_from_archive)
  if (OWzx::isProjectArchivePath(filePath))
  {
    loading_ = true;
    loadProgress_ = 0;
    lastLoadCanceled_ = false;
    activeCancelFlag_ = std::make_shared<std::atomic_bool>(false);
    const auto cancelFlag = activeCancelFlag_;
    const QPointer<ProjectService> receiver(this);
    const auto current = [receiver, cancelFlag] {
      return receiver && receiver->activeCancelFlag_ == cancelFlag;
    };
    emit loadingChanged();
    if (!current())
      return false;
    emit loadProgressChanged();
    if (!current())
      return false;

    const QString localPath = fi.absoluteFilePath();
    auto read = [localPath, cancelFlag](QPromise<ArchiveReadResult> &promise) {
      if (cancelFlag->load())
        return;
      promise.setProgressRange(0, stageSpan * Slic3r::IMPORT_STAGE_MAX);
      ArchiveReadResult result;
      result.loadedModel = std::make_unique<Slic3r::Model>();
      std::string err;
      Slic3r::PlateDataPtrs plateDataList;
      Slic3r::DynamicPrintConfig loadedConfig;
      Slic3r::ConfigSubstitutionContext configSubstCtx(Slic3r::ForwardCompatibilitySubstitutionRule::Enable);
      Slic3r::En3mfType fileType = Slic3r::En3mfType::From_Other;
      Slic3r::Semver fileVersion;

      const auto releasePlates = qScopeGuard([&] {
        if (!plateDataList.empty())
          Slic3r::release_PlateData_list(plateDataList);
      });
      Slic3r::Import3mfProgressFn progressFn = [&promise, cancelFlag](int stage, int completed, int total, bool &cancel) {
        cancel = cancelFlag->load();
        if (cancel)
          return;
        const int percent = total > 0 ? qBound(0, int(double(completed) * 100.0 / double(total)), 100) : 0;
        promise.setProgressValue(1 + stage * stageSpan + percent);
      };

      try
      {
        // load_bbs_3mf binds `*project_presets` to a reference without a null
        // check (bbs_3mf.cpp load_bbs_3mf) and, under LoadConfig, push_back()s
        // one heap Preset per Metadata/{process,filament,machine}_settings_N
        // entry into it. Passing nullptr made every project this app itself
        // writes (G-13 embedded presets) segfault on load. The embedded presets
        // are read separately via readProjectEmbeddedPresets(), so the importer's
        // copies are only an out-parameter we must own and free here.
        std::vector<Slic3r::Preset *> importerPresets;
        struct ImporterPresetsGuard
        {
          std::vector<Slic3r::Preset *> &presets;
          ~ImporterPresetsGuard()
          {
            for (Slic3r::Preset *preset : presets)
              delete preset;
            presets.clear();
          }
        } importerPresetsGuard{importerPresets};
        // .cxprj is this app's own project extension: saveProject writes a
        // regular 3MF (zip) container under it, but the upstream reader
        // dispatches on the file-name suffix and only knows .3mf/.zip.amf.
        // Hand it a .3mf-named copy of the container and point the objects'
        // input_file back at the real project path afterwards.
        std::unique_ptr<QTemporaryDir> archiveAliasDir;
        std::string archivePath = localPath.toStdString();
        if (QFileInfo(localPath).suffix().compare(QStringLiteral("cxprj"), Qt::CaseInsensitive) == 0)
        {
          archiveAliasDir = std::make_unique<QTemporaryDir>();
          const QString aliasPath = archiveAliasDir->isValid()
              ? archiveAliasDir->filePath(QFileInfo(localPath).completeBaseName() + QStringLiteral(".3mf"))
              : QString();
          if (aliasPath.isEmpty() || !QFile::copy(localPath, aliasPath))
            throw std::runtime_error("cannot stage the .cxprj container for reading");
          archivePath = aliasPath.toStdString();
        }
        Slic3r::Model loaded = Slic3r::Model::read_from_archive(
            archivePath,
            &loadedConfig,
            &configSubstCtx,
            fileType,
            Slic3r::LoadStrategy::AddDefaultInstances | Slic3r::LoadStrategy::LoadModel | Slic3r::LoadStrategy::LoadConfig,
            &plateDataList,
            &importerPresets,
            &fileVersion,
            progressFn);
        if (archiveAliasDir)
          for (Slic3r::ModelObject *object : loaded.objects)
            object->input_file = localPath.toStdString();
        *result.loadedModel = std::move(loaded);

        // PLATE-PRINT-LIFECYCLE (batch 4): parse the embedded bed geometry
        // (upstream Plater::load_project -> set_bed_shape,
        // Plater.cpp:12996-12998) on the worker. The values are handed to the
        // GUI publish step, which applies them to the rebuilt PartPlateList.
        if (const auto *areaOpt = loadedConfig.option<Slic3r::ConfigOptionPoints>("printable_area"))
        {
          if (areaOpt->values.size() >= 3)
          {
            // Pointfs extents are 2D (BoundingBoxf, Point.hpp:311) -- the bed
            // shape is a plane polygon, so only x/y sizes matter here.
            const Slic3r::BoundingBoxf bedBox(Slic3r::get_extents(areaOpt->values));
            result.loadedBedWidthMm = int(bedBox.size().x() + 0.5);
            result.loadedBedDepthMm = int(bedBox.size().y() + 0.5);
          }
        }
        if (const auto *heightOpt = loadedConfig.option<Slic3r::ConfigOptionFloat>("printable_height"))
          result.loadedBedHeightMm = int(heightOpt->value + 0.5);
        if (const auto *excludeOpt = loadedConfig.option<Slic3r::ConfigOptionPoints>("bed_exclude_area"))
          result.loadedBedExcludeArea = excludeOpt->values;

        // Q10-1: a plate-only project (zero objects) is a legitimate archive
        // -- it is exactly what saveProject writes for an empty model and
        // what upstream store_bbs_3mf produces for emptied projects (the
        // writer's "This happens for empty projects" empty-<build/> branch,
        // bbs_3mf.cpp:7535). The parse above already validated the container,
        // so accept the object-less project instead of rejecting the very
        // file this app writes.
        result.ok = true;
      }
      catch (const std::exception &ex)
      {
        err = ex.what();
        result.ok = false;
      }
      catch (...)
      {
        err = "unknown error";
        result.ok = false;
      }

      if (cancelFlag->load())
        return;
      result.persistedFilamentStates =
          readOwzxPlateFilamentStates(localPath);
      result.loadedParametricCadBytes =
          readOwzxParametricCadBytes(localPath);
      if (result.ok && !plateDataList.empty())
      {
        const int loadedPlateCount = int(plateDataList.size());
        result.loadedPlateNames.reserve(loadedPlateCount);
        result.loadedMembers = plateArchiveMembers(*result.loadedModel, plateDataList);
        for (int plateIdx = 0; plateIdx < loadedPlateCount; ++plateIdx)
        {
          const auto *plate = plateDataList[size_t(plateIdx)];
          const QString plateName = (plate && !plate->plate_name.empty())
                                        ? QString::fromStdString(plate->plate_name)
                                        : QObject::tr("平板 %1").arg(plateIdx + 1);
          result.loadedPlateNames << plateName;

          result.pendingLocked.append(plate ? plate->locked : false);
          int bedType = 0, printSeq = 0, spiral = 0;
          if (plate) {
            if (auto *opt = plate->config.option("curr_bed_type"))
              bedType = int(opt->getInt());
            if (auto *opt = plate->config.option("print_sequence"))
              printSeq = uiPrintSequenceIndexForUpstream(int(opt->getInt()));
            // Phase 97 fix (THUMBRT-01): spiral_mode is coBool; getInt() throws on
            // ConfigOptionBool (it does NOT override getInt). Read via the typed
            // Bool accessor instead. (Mirrors the loadFile read at ~608 and the
            // write-side fix at ~5159.)
            if (auto *opt = plate->config.option<Slic3r::ConfigOptionBool>("spiral_mode"))
              spiral = (opt->value ? 1 : 0);
          }
          result.pendingBedType.append(bedType);
          result.pendingPrintSeq.append(printSeq);
          result.pendingSpiral.append(spiral);

          QList<int> firstSeq;
          QList<int> otherSeq;
          int otherNums = 0;
          if (plate) {
            if (auto *opt = plate->config.option<Slic3r::ConfigOptionInts>("first_layer_print_sequence"))
              for (int value : opt->values) firstSeq.append(value);
            if (auto *opt = plate->config.option<Slic3r::ConfigOptionInts>("other_layers_print_sequence"))
              for (int value : opt->values) otherSeq.append(value);
            if (auto *opt = plate->config.option("other_layers_print_sequence_nums"))
              otherNums = int(opt->getInt());
          }
          result.pendingFirstLayerSeq.append(firstSeq);
          result.pendingOtherLayersSeq.append(otherSeq);
          result.pendingOtherLayersSeqNums.append(otherNums);

          // v3.2 Phase 31 (FMAP-02) + v4.5 Phase 107 (FMAP-02): extract
          // filament maps + mode. The mode read applies the Pitfall 2 / FM-03
          // migration so pre-v4.5 "Manual"=1 plates do NOT silently reload as
          // the new fmmAutoForMatch=1.
          QList<int> fmap;
          if (plate) {
            if (auto *opt = plate->config.option<Slic3r::ConfigOptionInts>("filament_map")) {
              for (int m : opt->values) fmap.append(m);
            }
          }
          int fmapMode = int(OWzx::FilamentMapMode::fmmAutoForFlush);
          if (plate) {
            if (auto *opt = plate->config.option("filament_map_mode")) {
              // The upstream 3MF reader (bbs_3mf.cpp:4443-4448) deserializes the
              // enum-name string ("Auto For Flush"/"Auto For Match"/"Manual")
              // via ConfigOptionEnum<FilamentMapMode>::from_string and stores a
              // TYPED ConfigOptionEnum (type()==coEnum) whose getInt() already
              // holds the correct 0/1/2 value. Trust those ints directly.
              if (opt->type() == Slic3r::coEnum) {
                fmapMode = int(opt->getInt());
              } else {
                // Legacy raw-int path (pre-v4.5 Qt6 files that bypassed enum
                // typing). Apply the FM-03 migration preserving pre-v4.5 intent
                // (raw 1 -> fmmManual, NOT fmmAutoForMatch). Phase 111 (FMAP-04
                // / R-01): factored into OWzx::migrateLegacyFilamentMapMode so
                // the legacy branch is unit-tested in isolation (PartPlateTests).
                fmapMode = int(OWzx::migrateLegacyFilamentMapMode(int(opt->getInt())));
              }
            }
          }
          if (result.persistedFilamentStates.contains(plateIdx)) {
            const OwzxPlateFilamentState state = result.persistedFilamentStates.value(plateIdx);
            fmap = state.maps;
            fmapMode = state.mode;
          }
          result.pendingFilamentMaps.append(fmap);
          result.pendingFilamentMapMode.append(fmapMode);

          // Multi-nozzle batch A: per-plate nozzle/volume map restore. The
          // engine channel gives the volume map (the upstream model.config
          // reader bbs_3mf.cpp:4700-4716 parses "filament_volume_maps" into
          // plate->config with the Hybrid clamp >1 -> 0); there is no
          // upstream attr for the nozzle map, so that one comes solely from
          // the Qt6 sidecar. The sidecar (when present) wins for BOTH, since
          // it is the lossless write-side snapshot.
          QList<int> fNozzleMap;
          QList<int> fVolumeMap;
          if (plate) {
            if (auto *opt = plate->config.option<Slic3r::ConfigOptionInts>("filament_volume_map"))
              for (int m : opt->values) fVolumeMap.append(m);
          }
          if (result.persistedFilamentStates.contains(plateIdx)) {
            const OwzxPlateFilamentState state = result.persistedFilamentStates.value(plateIdx);
            if (!state.nozzleMap.isEmpty())
              fNozzleMap = state.nozzleMap;
            if (!state.volumeMap.isEmpty())
              fVolumeMap = state.volumeMap;
          }
          result.pendingFilamentNozzleMaps.append(fNozzleMap);
          result.pendingFilamentVolumeMaps.append(fVolumeMap);

          // Multi-nozzle batch B: the engine reader restores the per-plate
          // IDEX/IQEX parallel mode + head filament map into plate->config
          // (bbs_3mf.cpp:4676-4683); the writer emits them from the same
          // config (bbs_3mf.cpp:8517-8530, only when non-empty / non-primary),
          // so an absent key means primary. Extract for the plate rebuild.
          QString imexMode = QStringLiteral("primary");
          QString imexHeadMap;
          if (plate) {
            if (const auto *opt = plate->config.option<Slic3r::ConfigOptionString>("imex_parallel_mode");
                opt && !opt->value.empty())
              imexMode = QString::fromStdString(opt->value);
            if (const auto *opt = plate->config.option<Slic3r::ConfigOptionString>("imex_head_filament_map"))
              imexHeadMap = QString::fromStdString(opt->value);
          }
          result.pendingImexModes.append(imexMode);
          result.pendingImexHeadMaps.append(imexHeadMap);

          // v3.2 Phase 30 (THUMB-02) + Phase 97 fix (THUMBRT-01): restore the
          // persisted per-plate thumbnail so it survives save->reload. The
          // normal model-load path (_BBS_3MF_Importer::_load_model_from_file)
          // does NOT extract the per-plate thumbnail bytes into
          // plate_thumbnail.pixels -- it only copies the thumbnail_file STRING
          // (bbs_3mf.cpp:2299); the byte extraction lives only in
          // load_gcode_3mf_from_stream. So read the PNG straight out of the
          // archive (Metadata/plate_N.png) and decode it. tdefl PNG is lossless,
          // so the decoded pixels are the exact saved pixels (Phase 96 format
          // symmetry). See extractPlateThumbnailFrom3mf for the full root-cause
          // writeup. (Mirrors the loadFile block.)
          QImage loadedThumb;
          if (plate)
            loadedThumb = extractPlateThumbnailFrom3mf(localPath, plate->plate_index);
          result.pendingThumbnails.append(loadedThumb);
        }
      }

      if (cancelFlag->load())
        return;

      // Collect object/plate data from loaded model. S5: the object mirrors
      // are rebuilt on the GUI thread by the converged
      // syncObjectMetadataMirrors(); the worker no longer pre-builds
      // name/module/printable/visible lists for the delivery.
      if (result.ok)
      {
        // Orca's writer also emits a BambuStudio compatibility tag. The
        // importer has already selected the authoritative producer version.
        if (fileType == Slic3r::En3mfType::From_Orca) {
          const QString version = QString::fromStdString(fileVersion.to_string_sf());
          const bool local = !result.persistedFilamentStates.isEmpty()
              && version == QString::fromLatin1(SoftFever_VERSION);
          result.loadedProjectVersion = (local ? QStringLiteral("OWzx / OrcaSlicer-")
                                               : QStringLiteral("OrcaSlicer-")) + version;
        } else {
          result.loadedProjectVersion = read3mfGeneratorVersion(localPath);
        }
        result.loadedProjectName = QFileInfo(localPath).completeBaseName();

        if (result.loadedPlateNames.isEmpty())
        {
          result.loadedPlateNames << QObject::tr("平板 1");
          QList<std::pair<int, int>> all;
          for (int oi = 0; oi < int(result.loadedModel->objects.size()); ++oi) {
            const auto *obj = result.loadedModel->objects[size_t(oi)];
            if (obj)
              for (int ii = 0; ii < int(obj->instances.size()); ++ii)
                all.emplaceBack(oi, ii);
          }
          result.loadedMembers.append(std::move(all));
        }
      }
      else
      {
        result.errorText = err.empty() ? QObject::tr("加载失败") : QString::fromStdString(err);
        qWarning() << "[ProjectService] project load failed:" << localPath << result.errorText;
      }

      if (result.ok) {
        result.embeddedPayload = readProjectEmbeddedPresets(localPath);
        result.loadedConfigMap = projectConfigForRestore(loadedConfig, localPath);
      }

      promise.addResult(std::move(result));
    };

    auto *watcher = new QFutureWatcher<ArchiveReadResult>(this);
    connect(this, &QObject::destroyed, watcher, [cancelFlag] { cancelFlag->store(true); });
    const auto progress = [receiver, cancelFlag, current](int percent, const QString &stage) {
      if (!current() || cancelFlag->load())
        return;
      percent = qBound(receiver->loadProgress_, percent, 99);
      if (receiver->loadProgress_ != percent) {
        receiver->loadProgress_ = percent;
        emit receiver->loadProgressChanged();
      }
      if (current() && !cancelFlag->load())
        emit receiver->loadProgressUpdated(percent, stage);
    };
    connect(watcher, &QFutureWatcherBase::started, this,
            [progress] { progress(10, QObject::tr("读取项目")); }, Qt::QueuedConnection);
    connect(watcher, &QFutureWatcherBase::progressValueChanged, this, [progress](int value) {
      if (value > 0) {
        const int stage = (value - 1) / stageSpan;
        progress(archiveReadProgress(stage, (value - 1) % stageSpan), importStageToText(stage));
      }
    }, Qt::QueuedConnection);

    // Queued slots run after the watcher's event returns. Synchronous signal
    // listeners may now destroy the entire service, including its watcher.
    connect(watcher, &QFutureWatcherBase::finished, this,
            [receiver, watcher, current, cancelFlag, recovery, localPath,
             canCommit = std::move(canCommit), finished = std::move(finished)] {
        watcher->deleteLater();
        // The per-request callback belongs to this reader even after a clear
        // and restart. Only the current reader may emit untagged signals.
        bool committed = false;
        const auto complete = qScopeGuard([&] {
          if (receiver && finished)
            finished(committed);
        });
        if (!current())
          return;
        auto future = watcher->future();
        auto result = !future.isCanceled() && future.resultCount() > 0
            ? future.takeResult() : ArchiveReadResult{};
        receiver->loadProgress_ = (result.ok && !cancelFlag->load()) ? 100 : 0;
        emit receiver->loadProgressChanged();
        if (!current())
          return;

        // Authorization itself can cancel, retire this reader or delete the owner.
        const bool denied = result.ok && !cancelFlag->load() && canCommit && !canCommit();
        if (!current())
          return;
        const bool canceled = cancelFlag->load() || denied;
        receiver->lastLoadCanceled_ = canceled;
        const auto finish = [&](bool success, const QString &message) {
          receiver->loading_ = false;
          emit receiver->loadingChanged();
          if (!current())
            return;
          receiver->activeCancelFlag_.reset();
          committed = success;
          emit receiver->loadFinished(success, message);
        };
        if (!result.ok || canceled) {
          // A direct listener or the authorization may have canceled at 100%.
          if (receiver->loadProgress_ != 0) {
            receiver->loadProgress_ = 0;
            emit receiver->loadProgressChanged();
            if (!current())
              return;
          }
          if (canceled)
            result.errorText = QObject::tr("已取消加载");
          else if (result.errorText.isEmpty())
            result.errorText = QObject::tr("加载失败");
          receiver->lastError_ = result.errorText;
          finish(false, result.errorText);
          return;
        }

        // No document state, including pending plate data, changes before this point.
        receiver->pendingPlateLocked_ = result.pendingLocked;
        receiver->pendingPlateBedType_ = result.pendingBedType;
        receiver->pendingPlatePrintSeq_ = result.pendingPrintSeq;
        receiver->pendingPlateSpiral_ = result.pendingSpiral;
        receiver->pendingPlateFirstLayerSeq_ = result.pendingFirstLayerSeq;
        receiver->pendingPlateOtherLayersSeq_ = result.pendingOtherLayersSeq;
        receiver->pendingPlateOtherLayersSeqNums_ = result.pendingOtherLayersSeqNums;
        receiver->pendingPlateThumbnails_ = result.pendingThumbnails;
        receiver->pendingPlateFilamentMaps_ = result.pendingFilamentMaps;
        receiver->pendingPlateFilamentMapMode_ = result.pendingFilamentMapMode;
        receiver->pendingPlateFilamentNozzleMaps_ = result.pendingFilamentNozzleMaps;
        receiver->pendingPlateFilamentVolumeMaps_ = result.pendingFilamentVolumeMaps;
        receiver->pendingPlateImexModes_ = result.pendingImexModes;
        receiver->pendingPlateImexHeadFilamentMaps_ = result.pendingImexHeadMaps;

        {
          if (receiver->model_) delete receiver->model_;
          receiver->model_ = result.loadedModel.release();
          receiver->projectName_ = result.loadedProjectName;
          receiver->sourceFilePath_ = localPath;
          receiver->currentProjectPath_ = recovery ? QString{} : localPath;
          // S5: the converged single mirror rebuild replaces both the
          // worker-built name/module/printable/visible lists and the inline
          // transform loop (whose copy wrote +off.y for GL.z -- the AXES-ROT
          // sign drift the loader path did not have).
          receiver->syncObjectMetadataMirrors();

          // v3.0 Phase 16 (D-05): rebuild m_plateList from loaded plate data.
          {
            receiver->m_plateList->resetForProject();
            // PLATE-PRINT-LIFECYCLE (batch 4): restore the bed geometry from
            // the project's embedded machine config BEFORE creating plates, so
            // createPlate/updatePlateOrigins build the grid with the saved
            // size (upstream load_project -> set_bed_shape ->
            // PartPlateList::set_shapes, Plater.cpp:12996-12998/:8169).
            // Sentinel -1 = key absent -> keep constructor defaults.
            if (result.loadedBedWidthMm > 0 && result.loadedBedDepthMm > 0)
              receiver->m_plateList->setPlateSize(
                  result.loadedBedWidthMm, result.loadedBedDepthMm,
                  result.loadedBedHeightMm > 0 ? result.loadedBedHeightMm : 0);
            if (!result.loadedBedExcludeArea.empty())
              receiver->m_plateList->setExcludeAreas(result.loadedBedExcludeArea);
            for (int pi = 0; pi < result.loadedMembers.size(); ++pi) {
              OWzx::PartPlate *p = (pi == 0) ? receiver->m_plateList->plate(0)
                                             : receiver->m_plateList->createPlate();
              if (!p) continue;
              if (pi < result.loadedPlateNames.size())
                p->setName(result.loadedPlateNames[pi].toStdString());
              if (auto it = result.persistedFilamentStates.constFind(pi); it != result.persistedFilamentStates.cend())
                applyOwzxPlateSettings(*p, it.value());
              p->clearInstances();
              for (const auto &[oi, ii] : result.loadedMembers[pi])
                p->addInstance(oi, ii);
              // v3.0 Phase 18 (D-12): restore locked + bed-type/print-seq/spiral.
              if (pi < receiver->pendingPlateLocked_.size()) p->setLocked(receiver->pendingPlateLocked_[pi]);
              if (pi < receiver->pendingPlateBedType_.size()) {
                p->setBedType(receiver->pendingPlateBedType_[pi]);
                // v5.16 (PLATE-01) + BT-DEFAULT-01: this rebuilt plate starts
                // with an empty config - sync the key so slicing consumes the
                // bed type. Upstream set_bed_type(btDefault) ERASES the key
                // (PartPlate.cpp:314-317): btDefault means "unset" and the
                // slice falls back to the preset default (btPC). Writing the
                // raw 0 made every restored project carry
                // curr_bed_type=btDefault, which GCode::get_bed_temp_key
                // cannot resolve ("" -> null-deref SIGSEGV at export).
                const int restoredBedType = receiver->pendingPlateBedType_[pi];
                if (restoredBedType == int(Slic3r::BedType::btDefault))
                  p->config().erase("curr_bed_type");
                else if (auto *opt = p->config().option("curr_bed_type", true))
                  opt->setInt(restoredBedType);
              }
              if (pi < receiver->pendingPlatePrintSeq_.size()) {
                const int printSequence = receiver->pendingPlatePrintSeq_[pi];
                p->setPrintSequence(printSequence);
                syncPlatePrintSequenceConfig(p->config(), printSequence);
              }
              if (pi < receiver->pendingPlateSpiral_.size()) {
                p->setSpiralMode(receiver->pendingPlateSpiral_[pi]);
                // v5.16 (PLATE-02): mirror the spiral field into config
                // (typed Bool accessor — setInt throws on coBool).
                if (auto *opt = p->config().option<Slic3r::ConfigOptionBool>("spiral_mode", true))
                  opt->value = (receiver->pendingPlateSpiral_[pi] != 0);
              }
              // v5.16 (PLATE-03): restore filament print sequences (field +
              // config; upstream reconstructs other-layers by splitting the
              // flattened ints into N equal per-range orders).
              if (pi < receiver->pendingPlateFirstLayerSeq_.size()) {
                const QList<int> &firstSeq = receiver->pendingPlateFirstLayerSeq_[pi];
                p->setFirstLayerSeqChoice(firstSeq.isEmpty() ? 0 : 1);
                p->setFirstLayerSeqOrder(std::vector<int>(firstSeq.begin(), firstSeq.end()));
                if (firstSeq.isEmpty()) {
                  p->config().erase("first_layer_print_sequence");
                } else if (auto *opt = p->config().option<Slic3r::ConfigOptionInts>("first_layer_print_sequence", true)) {
                  const auto &o = p->firstLayerSeqOrder();
                  opt->values.assign(o.begin(), o.end());
                }
              }
              if (pi < receiver->pendingPlateOtherLayersSeq_.size()) {
                const QList<int> &otherSeq = receiver->pendingPlateOtherLayersSeq_[pi];
                const int nums = (pi < receiver->pendingPlateOtherLayersSeqNums_.size())
                                     ? receiver->pendingPlateOtherLayersSeqNums_[pi] : 0;
                if (otherSeq.isEmpty() || nums <= 0) {
                  p->setOtherLayersSeqChoice(0);
                  p->setOtherLayersSeqEntries({});
                  p->config().erase("other_layers_print_sequence");
                  p->config().erase("other_layers_print_sequence_nums");
                } else {
                  p->setOtherLayersSeqChoice(1);
                  std::vector<OWzx::LayerSeqEntry> entries;
                  const int perEntry = qMax(1, int(otherSeq.size()) / nums);
                  for (int e = 0; e < nums; ++e) {
                    OWzx::LayerSeqEntry entry;
                    entry.beginLayer = 2;
                    entry.endLayer = 100;
                    for (int k = 0; k < perEntry; ++k) {
                      const int idx = e * perEntry + k;
                      if (idx < otherSeq.size())
                        entry.extruderOrder.push_back(otherSeq[idx]);
                    }
                    entries.push_back(std::move(entry));
                  }
                  p->setOtherLayersSeqEntries(std::move(entries));
                  syncPlateOtherLayersSeqConfig(p);
                }
              }
              // v3.2 Phase 31 (FMAP-02): restore filament maps + mode (Manual).
              if (pi < receiver->pendingPlateFilamentMaps_.size()) {
                const QList<int> &fm = receiver->pendingPlateFilamentMaps_[pi];
                p->setFilamentMaps(std::vector<int>(fm.begin(), fm.end()));
              }
              if (pi < receiver->pendingPlateFilamentMapMode_.size())
                p->setFilamentMapMode(receiver->pendingPlateFilamentMapMode_[pi]);
              // Multi-nozzle batch A: restore the per-filament nozzle/volume
              // maps into the plate's DynamicPrintConfig (the storage). An
              // empty restored list clears the key (fresh plate default).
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
              // mode + head filament map from the engine's plate->config
              // channel. "primary" erases the stored key (upstream
              // set_imex_mode semantics); an empty head map erases its key.
              if (pi < receiver->pendingPlateImexModes_.size())
                p->setImexMode(receiver->pendingPlateImexModes_[pi].toStdString());
              if (pi < receiver->pendingPlateImexHeadFilamentMaps_.size())
                p->setImexHeadFilamentMap(
                    receiver->pendingPlateImexHeadFilamentMaps_[pi].toStdString());
              // Set thumbnails only after completing missing instance pairs.
            }
            receiver->m_plateList->refreshPlateOrigins();
            receiver->m_plateList->setCurrentPlateIndex(0);
          }
          receiver->lastError_.clear();

          // Phase 236 (DLG-03): publish the worker-parsed generator version
          // on the GUI thread together with the rest of the loaded state.
          if (result.loadedProjectVersion != receiver->m_projectVersionInfo)
          {
            receiver->m_projectVersionInfo = result.loadedProjectVersion;
            emit receiver->projectVersionInfoChanged();
            if (!current())
              return;
          }

          receiver->m_plateList->completeLoadedMembership(receiver->model_);
          if (const auto restore = receiver->m_parametricCadDeserializer) {
            restore(result.loadedParametricCadBytes);
            if (!current())
              return;
          }

          // Adding instances invalidates thumbnail caches. Restore them last.
          if (receiver->m_plateList) {
            for (int pi = 0; pi < receiver->m_plateList->plateCount(); ++pi) {
              if (pi >= receiver->pendingPlateThumbnails_.size()) break;
              const QImage &thumb = receiver->pendingPlateThumbnails_[pi];
              if (!thumb.isNull())
                receiver->m_plateList->plate(pi)->setThumbnail(thumb);
            }
          }

          emit receiver->projectChanged();
          if (!current())
            return;
          emit receiver->plateDataLoaded(receiver->m_plateList ? receiver->m_plateList->plateCount() : 0);
          if (!current())
            return;
          emit receiver->plateSelectionChanged();
          if (!current())
            return;
          receiver->m_projectEmbeddedPresetsFromLoad = result.embeddedPayload;
          receiver->m_projectPresetSelectionFromLoad.clear();
          emit receiver->projectPresetsLoaded();
          if (!current())
            return;
          if (!result.loadedConfigMap.isEmpty()) {
            emit receiver->projectConfigLoaded(result.loadedConfigMap);
          }
          if (current())
            finish(true, QObject::tr("项目加载完成"));
        }
    }, Qt::QueuedConnection);
    watcher->setFuture(QtConcurrent::run(std::move(read)));

    return true;
  }

  if (fi.suffix().compare(QStringLiteral("json"), Qt::CaseInsensitive) != 0) {
    lastError_ = tr("加载失败");
    return false;
  }
  QFile file(filePath);
  if (!file.open(QIODevice::ReadOnly))
  {
    lastError_ = tr("无法打开文件: %1").arg(filePath);
    return false;
  }

  const QByteArray raw = file.readAll();
  file.close();

  QJsonParseError parseErr;
  const QJsonDocument doc = QJsonDocument::fromJson(raw, &parseErr);
  if (doc.isNull())
  {
    lastError_ = tr("JSON 解析失败: %1").arg(parseErr.errorString());
    return false;
  }

  const QJsonObject root = doc.object();

  if (!root.value(QStringLiteral("plates")).isArray()) {
    lastError_ = tr("加载失败");
    return false;
  }

  // Clear existing state -- S5: one clear helper for the seven per-object
  // metadata mirrors.
  clearObjectMetadataMirrors();
  m_mockObjectOverrides.clear();
  m_mockVolumeOverrides.clear();
  m_mockPlateOverrides.clear();

  // JSON 项目加载不包含真实 3D 数据，重置 model_ 避免读取过期对象
  if (model_)
  {
    delete model_;
    model_ = nullptr;
  }

  // Restore project name
  projectName_ = root.value(QStringLiteral("name")).toString(fi.completeBaseName());
  sourceFilePath_ = root.value(QStringLiteral("source")).toString(filePath);
  currentProjectPath_.clear();

  // v3.0 Phase 16 (D-05): rebuild m_plateList from the JSON plates array.
  m_plateList->resetForProject();
  // Older JSON files omit geometry and continue using constructor defaults.
  // Review P3: handle partial geometry objects per-field so a file carrying
  // only plateDepth does not zero the width (and vice versa).
  const bool savedHasWidth = root.contains(QStringLiteral("plateWidth"));
  const bool savedHasDepth = root.contains(QStringLiteral("plateDepth"));
  const bool savedHasHeight = root.contains(QStringLiteral("plateHeight"));
  if (savedHasWidth || savedHasDepth || savedHasHeight)
  {
    const int width = savedHasWidth ? root.value(QStringLiteral("plateWidth")).toInt(0)
                                    : m_plateList->plateWidth();
    const int depth = savedHasDepth ? root.value(QStringLiteral("plateDepth")).toInt(0)
                                    : m_plateList->plateDepth();
    const int height = savedHasHeight ? root.value(QStringLiteral("plateHeight")).toInt(0)
                                      : m_plateList->plateHeight();
    m_plateList->setPlateSize(width, depth, height);
  }
  // PLATE-PRINT-LIFECYCLE (batch 4): restore list-level exclude areas.
  if (root.contains(QStringLiteral("bedExcludeArea")))
  {
    std::vector<Slic3r::Vec2d> areas;
    const QJsonArray excludeArr = root.value(QStringLiteral("bedExcludeArea")).toArray();
    areas.reserve(size_t(excludeArr.size()));
    for (const auto &value : excludeArr)
    {
      const QJsonArray pt = value.toArray();
      if (pt.size() == 2)
        areas.emplace_back(pt[0].toDouble(), pt[1].toDouble());
    }
    m_plateList->setExcludeAreas(std::move(areas));
  }

  // Restore plates and objects
  const QJsonArray platesArr = root.value(QStringLiteral("plates")).toArray();
  int globalObjectIdx = 0;
  for (int p = 0; p < platesArr.size(); ++p)
  {
    const QJsonObject plateObj = platesArr[p].toObject();
    OWzx::PartPlate *pp = (p == 0) ? m_plateList->plate(0) : m_plateList->createPlate();
    if (!pp) continue;  // kMaxPlateCount exceeded
    pp->setName(plateObj.value(QStringLiteral("name")).toString(
                  QStringLiteral("Plate %1").arg(p + 1)).toStdString());
    pp->setLocked(plateObj.value(QStringLiteral("locked")).toBool(false));
    pp->setBedType(plateObj.value(QStringLiteral("bedType")).toInt(0));
    pp->setPrintSequence(plateObj.value(QStringLiteral("printSequence")).toInt(0));
    pp->setSpiralMode(plateObj.value(QStringLiteral("spiralMode")).toInt(0));
    pp->setFirstLayerSeqChoice(plateObj.value(QStringLiteral("firstLayerSeqChoice")).toInt(0));
    // Restore first layer extruder order
    {
      std::vector<int> order;
      const QJsonArray orderArr = plateObj.value(QStringLiteral("firstLayerSeqOrder")).toArray();
      order.reserve(orderArr.size());
      for (const auto &v : orderArr) order.push_back(v.toInt());
      pp->setFirstLayerSeqOrder(std::move(order));
    }
    pp->setOtherLayersSeqChoice(plateObj.value(QStringLiteral("otherLayersSeqChoice")).toInt(0));
    // Restore other layers sequence entries
    {
      std::vector<OWzx::LayerSeqEntry> entries;
      const QJsonArray entriesArr = plateObj.value(QStringLiteral("otherLayersSeqEntries")).toArray();
      for (const auto &entryVal : entriesArr)
      {
        const QJsonObject entryObj = entryVal.toObject();
        OWzx::LayerSeqEntry entry;
        entry.beginLayer = entryObj.value(QStringLiteral("beginLayer")).toInt(2);
        entry.endLayer = entryObj.value(QStringLiteral("endLayer")).toInt(100);
        const QJsonArray orderArr = entryObj.value(QStringLiteral("order")).toArray();
        for (const auto &v : orderArr) entry.extruderOrder.push_back(v.toInt());
        entries.push_back(std::move(entry));
      }
      pp->setOtherLayersSeqEntries(std::move(entries));
    }
    // v5.16 (PLATE-01/02/03): this JSON restore path writes the plate fields
    // directly, bypassing the service setters — mirror their config syncs so
    // the restored bed type / spiral / filament sequences reach slicing.
    {
      auto &cfg = pp->config();
      // BT-DEFAULT-01: mirror upstream set_bed_type -- btDefault erases the
      // key ("unset"; slicing falls back to the preset default btPC) instead
      // of persisting a curr_bed_type=0 the G-code export cannot resolve.
      if (pp->bedType() == int(Slic3r::BedType::btDefault))
        cfg.erase("curr_bed_type");
      else if (auto *opt = cfg.option("curr_bed_type", true))
        opt->setInt(pp->bedType());
      syncPlatePrintSequenceConfig(cfg, pp->printSequence());
      if (auto *opt = cfg.option<Slic3r::ConfigOptionBool>("spiral_mode", true))
        opt->value = (pp->spiralMode() != 0);
      if (pp->firstLayerSeqChoice() == 0) {
        cfg.erase("first_layer_print_sequence");
      } else if (auto *opt = cfg.option<Slic3r::ConfigOptionInts>("first_layer_print_sequence", true)) {
        const auto &o = pp->firstLayerSeqOrder();
        opt->values.assign(o.begin(), o.end());
      }
      syncPlateOtherLayersSeqConfig(pp);
    }
    pp->clearInstances();

    QList<int> objIndices;
    const QJsonArray objsArr = plateObj.value(QStringLiteral("objects")).toArray();
    for (int oi = 0; oi < objsArr.size(); ++oi)
    {
      const QJsonObject objObj = objsArr[oi].toObject();
      const int idx = globalObjectIdx++;

      objectNames_.append(objObj.value(QStringLiteral("name")).toString(
                            QStringLiteral("Object %1").arg(idx + 1)));
      objectModuleNames_.append(objObj.value(QStringLiteral("module")).toString());
      objectPrintableStates_.append(objObj.value(QStringLiteral("printable")).toBool(true));
      objectVisibleStates_.append(objObj.value(QStringLiteral("visible")).toBool(true));

      // Restore transforms
      const QJsonArray posArr = objObj.value(QStringLiteral("position")).toArray();
      objectPositions_.append(posArr.size() == 3
        ? QVector3D(float(posArr[0].toDouble()), float(posArr[1].toDouble()), float(posArr[2].toDouble()))
        : QVector3D(0, 0, 0));
      const QJsonArray rotArr = objObj.value(QStringLiteral("rotation")).toArray();
      objectRotations_.append(rotArr.size() == 3
        ? QVector3D(float(rotArr[0].toDouble()), float(rotArr[1].toDouble()), float(rotArr[2].toDouble()))
        : QVector3D(0, 0, 0));
      const QJsonArray sclArr = objObj.value(QStringLiteral("scale")).toArray();
      objectScales_.append(sclArr.size() == 3
        ? QVector3D(float(sclArr[0].toDouble()), float(sclArr[1].toDouble()), float(sclArr[2].toDouble()))
        : QVector3D(1, 1, 1));

      // Restore per-object overrides
      const QJsonObject overrides = objObj.value(QStringLiteral("overrides")).toObject();
      if (!overrides.isEmpty())
      {
        QHash<QString, QVariant> overrideMap;
        for (auto it = overrides.constBegin(); it != overrides.constEnd(); ++it)
          overrideMap[it.key()] = it.value().toVariant();
        m_mockObjectOverrides[idx] = overrideMap;
      }

      objIndices.append(idx);
      pp->addInstance(idx, 0);  // instance-level membership (single instance per object)
    }

    // Restore existing outside-area membership after object indices are known.
    const QJsonArray outsideArr = plateObj.value(QStringLiteral("outsideInstances")).toArray();
    for (const auto &value : outsideArr)
    {
      const QJsonArray pair = value.toArray();
      if (pair.size() == 2)
        pp->setInstanceOutside(pair[0].toInt(), pair[1].toInt(), true);
    }
  }

  modelCount_ = objectNames_.size();
  m_plateList->setCurrentPlateIndex(
      qBound(0, root.value(QStringLiteral("currentPlate")).toInt(0),
             qMax(0, m_plateList->plateCount() - 1)));
  loadProgress_ = 100;
  loading_ = false;
  lastError_.clear();

  const QPointer<ProjectService> receiver(this);
  emit projectChanged();
  if (!receiver)
    return false;
  emit plateDataLoaded(m_plateList ? m_plateList->plateCount() : 0);
  if (!receiver)
    return false;
  emit plateSelectionChanged();
  if (!receiver)
    return false;
  emit loadProgressChanged();
  if (!receiver)
    return false;
  emit loadingChanged();
  if (!receiver)
    return false;
  m_projectEmbeddedPresetsFromLoad.clear();
  m_projectPresetSelectionFromLoad.clear();
  emit projectPresetsLoaded();
  if (!receiver)
    return false;
  emit loadFinished(true, filePath);
  return true;
}
