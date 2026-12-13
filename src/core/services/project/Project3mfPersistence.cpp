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
#include "core/services/project/ProjectServiceInternal.h"
#include "core/services/SliceArtifactExtractor.h"  // Batch 4A slice_info fill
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
#include <QTextStream>
#include <QTemporaryDir>
#include "core/util/LocalPath.h"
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

// Phase 97 (THUMBRT-01): forward declaration -- the definition (with full
// root-cause writeup) is below near qimageToThumbnailData. The model-load
// read blocks (loadFile/loadProject) call it before the definition site.

using namespace OWzx::ProjectInternal;


// v2.4 IO-02: 导出模型（STL/3MF/OBJ）
bool ProjectService::exportModel(const QString &filePath, const QString &format)
{
    if (!model_) {
        qWarning("[Project] exportModel: no model loaded");
        return false;
    }
    auto ext = format.toLower().toStdString();
    if (ext == "stl" || ext == "obj") {
        // v5.16 (CIRC-05): upstream export_stl(as_one) merges every object's
        // instance meshes. The old branch exported only objects.front() and
        // ignored instance transforms. Mirrors exportObjects' meshForObject.
        Slic3r::TriangleMesh combined;
        for (const Slic3r::ModelObject *object : model_->objects) {
            if (!object)
                continue;
            for (const Slic3r::ModelVolume *volume : object->volumes) {
                if (!volume || !volume->is_model_part())
                    continue;
                Slic3r::TriangleMesh volumeMesh(volume->mesh());
                volumeMesh.transform(volume->get_transformation().get_matrix(), true);
                if (object->instances.empty()) {
                    combined.merge(volumeMesh);
                    continue;
                }
                for (const Slic3r::ModelInstance *instance : object->instances) {
                    if (!instance)
                        continue;
                    Slic3r::TriangleMesh instanceMesh(volumeMesh);
                    instanceMesh.transform(instance->get_transformation().get_matrix(), true);
                    combined.merge(instanceMesh);
                }
            }
        }
        if (combined.empty()) {
            lastError_ = tr("No printable mesh to export");
            return false;
        }
        const QByteArray nativePath = QFile::encodeName(filePath);
        if (ext == "stl")
            return combined.write_binary(nativePath.constData());
        combined.WriteOBJFile(nativePath.constData());
        return true;
    } else if (ext == "3mf") {
        // R-P0.4: export the FULL project archive (plate_data_list +
        // thumbnails + overlay config) via writeProjectSnapshot -- the same
        // writer as Save but WITHOUT project bookkeeping, so exporting a copy
        // never hijacks currentProjectPath_/sourceFilePath_ (upstream
        // "Export as 3MF" keeps the current project, Plater.cpp:12165 saves,
        // export stays side-effect free).
        return writeProjectSnapshot(filePath);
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
  // G-13: handed to BackendContext on loadFinished so the embedded presets
  // are adopted into the PresetService (see readProjectEmbeddedPresets).
  QVariantList out = m_projectEmbeddedPresetsFromLoad;
  m_projectEmbeddedPresetsFromLoad.clear();
  return out;
}

void ProjectService::cancelLoad()
{
  if (!loading_ || !activeCancelFlag_)
    return;
  activeCancelFlag_->store(true);
}

// Builds the export payload on the GUI thread: shared writer snapshot plus
// the upstream sliced-file strategy (Silence|SplitModel|WithGcode|
// SkipModel, Plater::export_gcode_3mf) and per-plate gcode assignments.
// plateIndex -2 (PLATE_ALL_IDX, PartPlate.hpp:57) exports every ready plate
// present in gcodeByPlate; a single index exports exactly that plate.
// Mirrors upstream readiness: a plate contributes gcode only when its
// sliced file exists (the engine then also emits plate_N.gcode.md5).
// Batch 4A (slice_info): sliceInfoByPlate carries the per-plate slice
// metadata captured in the slice worker (SliceService::plateSliceInfos);
// it populates PlateData exactly like upstream PartPlateList::
// store_to_3mf_structure (PartPlate.cpp:8466-8510) + Plater::export_3mf's
// type/color fill (Plater.cpp:20640-20655) before store_bbs_3mf runs.
bool ProjectService::prepareGcode3mfPayload(int plateIndex,
                            const QMap<int, QString> &gcodeByPlate, const QString &destPath,
                            const std::shared_ptr<std::atomic_bool> &cancel,
                            std::shared_ptr<OWzx::ProjectInternal::ProjectSavePayload> &out, QString &error,
                            const QMap<int, OWzx::PlateSliceExportInfo> &sliceInfoByPlate)
{
  if (!model_)
  {
    error = tr("No model to export");
    return false;
  }
  if (destPath.isEmpty())
  {
    error = tr("Export path is empty");
    return false;
  }
  const auto plateReadyWithGcode = [&](int idx) {
    const OWzx::PartPlate *plate = m_plateList ? m_plateList->plate(idx) : nullptr;
    if (!plate || !plate->isSliceResultReadyForExport())
      return false;
    const QString src = gcodeByPlate.value(idx);
    QFileInfo fi(src);
    return !src.isEmpty() && fi.exists() && fi.size() > 0;
  };
  QSet<int> exportedPlates;
  if (plateIndex >= 0)
  {
    if (!plateReadyWithGcode(plateIndex))
    {
      error = tr("Plate %1 has no export-ready sliced result").arg(plateIndex + 1);
      return false;
    }
    exportedPlates.insert(plateIndex);
  }
  else
  {
    const int count = m_plateList ? m_plateList->plateCount() : 0;
    for (int i = 0; i < count; ++i)
      if (plateReadyWithGcode(i))
        exportedPlates.insert(i);
    if (exportedPlates.isEmpty())
    {
      error = tr("No export-ready sliced plate");
      return false;
    }
  }

  out = std::make_shared<ProjectSavePayload>();
  if (!buildProjectSavePayload(model_, m_plateList.get(), m_projectConfigOverlay,
                               m_projectEmbeddedPresets, destPath, *out))
  {
    error = tr("Unable to prepare the sliced-file archive");
    return false;
  }
  // The slice-info writer dereferences these keys unconditionally
  // (bbs_3mf.cpp _add_slice_info_config_file_to_archive); a bare overlay
  // (no ConfigViewModel merged preset) would null-deref. Fill defaults.
  for (const char *key : {"extruder_type", "nozzle_volume_type", "filament_map",
                          "gcode_flavor", "timelapse_type", "nozzle_diameter"})
  {
    if (!out->overlayConfig.has(key))
    {
      if (const Slic3r::ConfigOptionDef *def = Slic3r::print_config_def.get(key))
        out->overlayConfig.set_key_value(key, def->create_default_option());
    }
  }
  out->params.strategy = static_cast<Slic3r::SaveStrategy>(
      static_cast<unsigned int>(Slic3r::SaveStrategy::Silence)
      | static_cast<unsigned int>(Slic3r::SaveStrategy::SplitModel)
      | static_cast<unsigned int>(Slic3r::SaveStrategy::WithGcode)
      | static_cast<unsigned int>(Slic3r::SaveStrategy::SkipModel));
  out->params.export_plate_idx = plateIndex;
  // printer_model_id: upstream Plater::export_3mf takes the preset bundle's
  // printer type (Plater.cpp:20644); CP-DIALECT: our printer_model config
  // value already carries the CP model id, and it wins over the slice-time
  // capture when the overlay was edited after slicing.
  QString overlayPrinterModel;
  if (const Slic3r::ConfigOption *opt = out->overlayConfig.option("printer_model"))
    overlayPrinterModel = QString::fromStdString(opt->serialize());
  for (Slic3r::PlateData *pd : out->plateData)
  {
    if (!pd || !exportedPlates.contains(pd->plate_index))
      continue;
    pd->gcode_file = gcodeByPlate.value(pd->plate_index).toStdString();
    pd->is_sliced_valid = true;
    // ── slice_info.config metadata (upstream store_to_3mf_structure) ──
    const auto infoIt = sliceInfoByPlate.constFind(pd->plate_index);
    if (infoIt != sliceInfoByPlate.constEnd() && infoIt->valid)
    {
      const OWzx::PlateSliceExportInfo &info = infoIt.value();
      // prediction / weight / first_layer_time (upstream writes the plain
      // numbers; the writer formats weight "%.2f" at the XML level through
      // get_gcode_weight_str which returns the stored string, so the "%.2f"
      // format here mirrors upstream PartPlate.cpp:8488).
      pd->gcode_prediction = std::to_string(int(info.predictionSeconds));
      pd->gcode_weight = QString::number(info.weightGrams, 'f', 2).toStdString();
      pd->first_layer_time = std::to_string(int(info.firstLayerTimeSeconds));
      pd->is_support_used = info.supportUsed;
      pd->is_label_object_enabled = info.labelObjectEnabled;
      pd->toolpath_outside = info.toolpathOutside;
      pd->printer_model_id = (overlayPrinterModel.isEmpty()
                                  ? info.printerModelId
                                  : overlayPrinterModel)
                                 .toStdString();
      // <filament/> rows: every actually-used extruder slot (upstream
      // parse_filament_info + Plater::export_3mf type/color fill).
      pd->slice_filaments_info.clear();
      pd->slice_filaments_info.reserve(size_t(info.filaments.size()));
      for (const OWzx::SliceFilamentUsage &usage : info.filaments)
      {
        Slic3r::FilamentInfo fi;
        fi.id = usage.id;
        fi.type = usage.type.toStdString();
        fi.color = usage.color.toStdString();
        fi.filament_id = usage.filamentId.toStdString();
        fi.used_m = float(usage.usedM);
        fi.used_g = float(usage.usedG);
        fi.used_for_object = usage.usedForObject;
        fi.used_for_support = usage.usedForSupport;
        pd->slice_filaments_info.push_back(std::move(fi));
      }
      // warnings (upstream parse_filament_info copies result->warnings).
      pd->warnings.clear();
      for (const OWzx::SliceExportWarning &warning : info.warnings)
      {
        Slic3r::GCodeProcessorResult::SliceWarning sw;
        sw.msg = warning.msg.toStdString();
        sw.level = warning.level;
        sw.error_code = warning.errorCode.toStdString();
        pd->warnings.push_back(std::move(sw));
      }
      // layer_filaments -> <layer_filament_lists/> (writer sorts nothing,
      // we captured a stable order in the extractor).
      pd->layer_filaments.clear();
      for (const auto &entry : info.layerFilaments)
      {
        std::vector<unsigned int> sequence;
        sequence.reserve(size_t(entry.first.size()));
        for (int id : entry.first)
          sequence.push_back(unsigned(id));
        std::vector<std::pair<int, int>> ranges;
        ranges.reserve(size_t(entry.second.size()));
        for (const auto &range : entry.second)
          ranges.emplace_back(range.first, range.second);
        pd->layer_filaments.emplace(std::move(sequence), std::move(ranges));
      }
    }
  }
  if (cancel)
  {
    out->params.proFn = [cancel](int /*stage*/, int /*current*/, int /*total*/, bool &cbCancel) {
      if (cancel->load())
        cbCancel = true;
    };
  }
  return true;
}

bool ProjectService::exportGcode3mf(int plateIndex, const QString &destPath,
                                    const QString &gcodeSourcePath,
                                    const QMap<int, OWzx::PlateSliceExportInfo> &sliceInfoByPlate)
{
  QMap<int, QString> byPlate;
  byPlate.insert(plateIndex, gcodeSourcePath);
  auto payload = std::make_shared<ProjectSavePayload>();
  QString error;
  if (!prepareGcode3mfPayload(plateIndex, byPlate, destPath,
                              nullptr, payload, error, sliceInfoByPlate))
  {
    lastError_ = error;
    return false;
  }
  QString errText;
  bool ok = false;
  try
  {
    ok = runStoreBbs3mf(*payload, errText);
  }
  catch (const std::exception &ex)
  {
    errText = tr("3MF 保存异常: %1").arg(QString::fromLatin1(ex.what()));
  }
  catch (...)
  {
    errText = tr("3MF 保存异常");
  }
  if (!ok)
  {
    QFile::remove(destPath + QStringLiteral(".tmp"));
    lastError_ = errText.isEmpty() ? tr("Unable to assemble the sliced-file archive") : errText;
    return false;
  }
  lastError_.clear();
  return true;
}

bool ProjectService::exportGcode3mfAsync(int plateIndex, const QString &destPath,
                                         const QMap<int, QString> &gcodeByPlate,
                                         const QMap<int, OWzx::PlateSliceExportInfo> &sliceInfoByPlate)
{
  if (m_exportingGcode3mf || m_exportingProject3mf)
  {
    lastError_ = tr("3MF export already in progress");
    return false;
  }
  auto payload = std::make_shared<ProjectSavePayload>();
  auto cancel = std::make_shared<std::atomic_bool>(false);
  QString error;
  if (!prepareGcode3mfPayload(plateIndex, gcodeByPlate, destPath,
                              cancel, payload, error, sliceInfoByPlate))
  {
    lastError_ = error;
    return false;
  }
  m_gcode3mfCancel = cancel;
  m_exportingGcode3mf = true;
  emit gcode3mfExportingChanged();

  const QPointer<ProjectService> receiver(this);
  (void)QtConcurrent::run([receiver, payload, destPath, cancel]() {
    QString errText;
    bool ok = false;
    try
    {
      ok = runStoreBbs3mf(*payload, errText);
    }
    catch (const std::exception &ex)
    {
      ok = false;
      errText = ProjectService::tr("3MF 保存异常: %1").arg(QString::fromLatin1(ex.what()));
    }
    catch (...)
    {
      ok = false;
      errText = ProjectService::tr("3MF 保存异常");
    }
    if (cancel->load())
    {
      ok = false;
      errText = ProjectService::tr("Sliced-file export cancelled");
    }
    if (!ok)
      QFile::remove(destPath + QStringLiteral(".tmp"));  // engine tmp staging
    if (!receiver)
      return;
    QMetaObject::invokeMethod(receiver, [receiver, ok, destPath, errText]() {
      if (!receiver)
        return;
      receiver->m_exportingGcode3mf = false;
      receiver->m_gcode3mfCancel.reset();
      emit receiver->gcode3mfExportingChanged();
      if (!ok)
        receiver->lastError_ = errText;
      else
        receiver->lastError_.clear();
      emit receiver->gcode3mfExportFinished(ok, destPath, errText);
    }, Qt::QueuedConnection);
  });
  return true;
}

void ProjectService::cancelGcode3mfExport()
{
  if (m_gcode3mfCancel)
    m_gcode3mfCancel->store(true);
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
  if (objectIndices.isEmpty() || outputPath.isEmpty()) {
    lastError_ = tr("No export target was supplied");
    return false;
  }

  if (!model_) {
    lastError_ = tr("No model is loaded");
    return false;
  }

  QList<int> uniqueIndices = objectIndices;
  std::sort(uniqueIndices.begin(), uniqueIndices.end());
  uniqueIndices.erase(std::unique(uniqueIndices.begin(), uniqueIndices.end()), uniqueIndices.end());
  for (int objectIndex : uniqueIndices) {
    if (objectIndex < 0 || size_t(objectIndex) >= model_->objects.size()
        || !model_->objects[size_t(objectIndex)]) {
      lastError_ = tr("Invalid export object");
      return false;
    }
  }

  const QString localOutputPath = OWzx::urlToLocalPath(outputPath);
  const QFileInfo outputInfo(localOutputPath);
  QDir outputDirectory = separateFiles ? QDir(localOutputPath) : outputInfo.absoluteDir();
  if (!outputDirectory.exists()) {
    lastError_ = tr("Export directory does not exist");
    return false;
  }

  auto meshForObject = [](const Slic3r::ModelObject &object) {
    Slic3r::TriangleMesh combined;
    for (const Slic3r::ModelVolume *volume : object.volumes) {
      if (!volume || !volume->is_model_part())
        continue;
      Slic3r::TriangleMesh volumeMesh(volume->mesh());
      volumeMesh.transform(volume->get_transformation().get_matrix(), true);
      if (object.instances.empty()) {
        combined.merge(volumeMesh);
        continue;
      }
      for (const Slic3r::ModelInstance *instance : object.instances) {
        if (!instance)
          continue;
        Slic3r::TriangleMesh instanceMesh(volumeMesh);
        instanceMesh.transform(instance->get_transformation().get_matrix(), true);
        combined.merge(instanceMesh);
      }
    }
    return combined;
  };

  const QString extension = drcFormat ? QStringLiteral("drc") : QStringLiteral("stl");
  auto store = [&](const QString &path, Slic3r::TriangleMesh &mesh) {
    const QByteArray nativePath = QFile::encodeName(path);
    return drcFormat ? Slic3r::store_drc(nativePath.constData(), &mesh, DRC_BITS_DEFAULT)
                     : Slic3r::store_stl(nativePath.constData(), &mesh, true);
  };

  if (separateFiles) {
    for (int objectIndex : uniqueIndices) {
      Slic3r::TriangleMesh mesh = meshForObject(*model_->objects[size_t(objectIndex)]);
      if (mesh.empty()) {
        lastError_ = tr("Selected object has no printable mesh");
        return false;
      }
      QString baseName = objectNames_.value(objectIndex, QStringLiteral("object"));
      baseName.replace(QRegularExpression(QStringLiteral("[\\\\/:*?\"<>|]")), QStringLiteral("_"));
      if (!store(outputDirectory.filePath(baseName + QLatin1Char('.') + extension), mesh)) {
        lastError_ = tr("Export failed");
        return false;
      }
    }
  } else {
    Slic3r::TriangleMesh combined;
    for (int objectIndex : uniqueIndices)
      combined.merge(meshForObject(*model_->objects[size_t(objectIndex)]));
    if (combined.empty() || !store(localOutputPath, combined)) {
      lastError_ = tr("Export failed");
      return false;
    }
  }

  lastError_.clear();
  return true;
}

// Phase 237 (VIEW-06): shared store_bbs_3mf writer extracted from saveProject
// (same body; saveProject keeps the plate-state JSON + bookkeeping on top).
// Mirrors upstream Plater::export_3mf -> store_bbs_3mf with plate_data_list
// populated (Plater.cpp:11462 for the sliced-file variant).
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
  if (!buildProjectSavePayload(model_, m_plateList.get(), m_projectConfigOverlay,
                               m_projectEmbeddedPresets, filePath, payload))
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
// Structure mirrors the loadFile worker (QPointer receiver + shared worker
// payload + QueuedConnection GUI delivery): the GUI thread builds the writer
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

bool ProjectService::writeProjectSnapshotAsync(const QString &filePath)
{
  return startAsyncSave(filePath, AsyncSaveKind::Snapshot);
}

bool ProjectService::export3mfAsync(const QString &filePath)
{
  return startAsyncSave(filePath, AsyncSaveKind::Export3mf);
}

// U8 复核（中 3）: the ONE success-bookkeeping body behind saveProject
// (3MF + JSON branches), saveProjectAs and the async delivery lambda — a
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

bool ProjectService::startAsyncSave(const QString &filePath, AsyncSaveKind kind)
{
  const QString saveSuffix = QFileInfo(filePath).suffix().toLower();
  const bool as3mfProject = saveSuffix == QStringLiteral("3mf")
                         || saveSuffix == QStringLiteral("cxprj");

  // Cheap JSON project save: no 3MF serialization / zip / sidecar rewrite, so
  // it completes synchronously on the calling thread and reports through the
  // same async signal contract (the GUI never froze on this branch). U8 复核:
  // ProjectAs delegates to saveProjectAs so the JSON branch keeps the exact
  // pre-U8 semantics (currentProjectPath_ bookkeeping + the no-model gate),
  // not a plain saveProject.
  if (!as3mfProject && kind != AsyncSaveKind::Snapshot)
  {
    const bool ok = (kind == AsyncSaveKind::ProjectAs)
                        ? saveProjectAs(filePath)
                        : saveProject(filePath);
    emit saveFinished(ok, filePath, ok ? QString() : lastError_);
    return ok;
  }

  if (loading_)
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

  // GUI-thread snapshot — the only section that touches live state. Bounded
  // by memory copies (deep Model copy + PlateData configs + thumbnail bytes),
  // orders of magnitude below the XML serialization + zip deflate that used
  // to run here.
  auto payload = std::make_shared<ProjectSavePayload>();
  if (!buildProjectSavePayload(model_, m_plateList.get(), m_projectConfigOverlay,
                               m_projectEmbeddedPresets, filePath, *payload))
    return false;  // no Model — silent, matching storeProject3mf
  // Project saves carry the OWzx plate-state sidecar; auto-backup snapshots
  // keep their historical archive shape (no sidecar rewrite).
  if (kind != AsyncSaveKind::Snapshot)
    payload->sidecarBytes = buildOwzxPlateFilamentStateBytes(m_plateList.get());

  saving_ = true;
  emit savingChanged();

  const QPointer<ProjectService> receiver(this);
  // (void) keeps QtConcurrent's exception-swallow future semantics -- see the
  // full rationale at the import lambda (G2 Qt 6.12 [[nodiscard]] review).
  (void)QtConcurrent::run([receiver, payload, filePath, kind]()
  {
    QString errText;
    bool ok = false;
    // U8: on the worker a thrown writer exception cannot propagate to a
    // caller — it must become the delivered failure reason (the sync path
    // keeps its throw-through contract via runStoreBbs3mf's own catch).
    try
    {
      ok = runStoreBbs3mf(*payload, errText);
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
    if (ok && kind != AsyncSaveKind::Snapshot && !payload->sidecarBytes.isEmpty())
    {
      // R-P0.4 sidecar: pure disk rewrite of the fresh archive (reads/writes
      // only the payload bytes rendered on the GUI thread at dispatch).
      if (!writeOwzxPlateFilamentStates(filePath, payload->sidecarBytes))
      {
        ok = false;
        errText = ProjectService::tr("Unable to write OWzx plate state");
      }
    }
    // The payload (Model copy, PlateData, presets, staging dir) dies with the
    // lambda — after the writer released every borrowed pointer, off the GUI
    // thread.

    if (!receiver)
      return;
    QMetaObject::invokeMethod(receiver, [receiver, ok, filePath, kind, errText]()
    {
      if (!receiver)
        return;
      receiver->saving_ = false;
      emit receiver->savingChanged();
      if (ok)
      {
        if (kind == AsyncSaveKind::Snapshot || kind == AsyncSaveKind::Export3mf)
        {
          // writeProjectSnapshot parity: bookkeeping-free, log only
          // (FB-R11-02: the Export-3MF save carries the plate-state sidecar
          // but — like a snapshot — must not rename/re-point the project).
          qDebug("[Project] async project snapshot written: %s",
                 filePath.toUtf8().constData());
        }
        else
        {
          // saveProject / saveProjectAs bookkeeping, applied at delivery so a
          // failed write never hijacks the current project identity. U8 复核:
          // one shared body with the sync branches (applyProjectSaveBook-
          // keeping) — the byte-level sync/async unification extends to the
          // bookkeeping layer.
          receiver->applyProjectSaveBookkeeping(kind, filePath);
        }
      }
      else
      {
        receiver->lastError_ = errText;
        if (kind != AsyncSaveKind::Snapshot && kind != AsyncSaveKind::Export3mf)
          emit receiver->projectChanged();  // sync-failure parity
      }
      if (kind == AsyncSaveKind::Snapshot || kind == AsyncSaveKind::Export3mf)
        emit receiver->snapshotFinished(ok, filePath, errText);
      else
        emit receiver->saveFinished(ok, filePath, errText);
    }, Qt::QueuedConnection);
  });
  return true;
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
  const QString saveSuffix = QFileInfo(filePath).suffix().toLower();
  const bool saveAs3mfProject = saveSuffix == QStringLiteral("3mf")
                             || saveSuffix == QStringLiteral("cxprj");
  if (saveAs3mfProject)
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

    if (!writePlateFilamentStateSidecar(filePath))
    {
      emit projectChanged();
      return false;
    }

    applyProjectSaveBookkeeping(AsyncSaveKind::Project, filePath);
    return true;
  }
  // JSON mock save (explicit .json project format; HAS_LIBSLIC3R builds never
  // reach here with a .3mf/.cxprj destination because the branch above takes it).
  if (filePath.isEmpty())
  {
    lastError_ = tr("保存路径为空");
    emit projectChanged();
    return false;
  }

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

  QFile file(filePath);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
  {
    lastError_ = tr("无法打开文件: %1").arg(filePath);
    emit projectChanged();
    return false;
  }

  const QByteArray data = doc.toJson(QJsonDocument::Indented);
  if (file.write(data) != data.size())
  {
    lastError_ = tr("写入文件失败");
    file.close();
    emit projectChanged();
    return false;
  }

  file.close();
  applyProjectSaveBookkeeping(AsyncSaveKind::Project, filePath);
  return true;
}

bool ProjectService::loadProject(const QString &filePath)
{
  // U8 复核（阻塞 1）: 与 saving_ 单槽对称——保存 worker 在飞时拒绝换工程。
  // 换工程替换 model_/sourceFilePath_/currentProjectPath_/projectName_，而在
  // 飞保存的交付会把派发时工程的记账（ProjectAs 含 currentProjectPath_）盖
  // 到新工程上，之后对新工程 Ctrl+S 会把新内容写进旧工程文件。U8 前该交织
  // 被同步保存的 GUI 阻塞排除。置于入口处，3MF 与 JSON 分支共用。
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
  const QString suffix = fi.suffix().toLower();
  if (suffix == QStringLiteral("3mf") || suffix == QStringLiteral("cxprj"))
  {
    if (loading_)
    {
      lastError_ = tr("已有任务正在加载");
      emit projectChanged();
      return false;
    }

    loading_ = true;
    loadProgress_ = 0;
    activeCancelFlag_ = std::make_shared<std::atomic_bool>(false);
    emit loadingChanged();
    emit loadProgressChanged();

    const QString localPath = fi.absoluteFilePath();
    const QPointer<ProjectService> receiver(this);
    const auto cancelFlag = activeCancelFlag_;

    // (void) keeps QtConcurrent's exception-swallow future semantics -- see the
    // full rationale at the import lambda (G2 Qt 6.12 [[nodiscard]] review).
    (void)QtConcurrent::run([receiver, localPath, cancelFlag]()
    {
      auto *loadedModel = new Slic3r::Model();
      std::string err;
      int loadedPlateCount = 0;
      // PLATE-PRINT-LIFECYCLE (batch 4): embedded bed geometry parsed from the
      // project config (upstream set_bed_shape inputs). -1 sentinel = absent.
      int loadedBedWidthMm = -1;
      int loadedBedDepthMm = -1;
      int loadedBedHeightMm = -1;
      std::vector<Slic3r::Vec2d> loadedBedExcludeArea;
      Slic3r::PlateDataPtrs plateDataList;
      Slic3r::DynamicPrintConfig loadedConfig;
      Slic3r::ConfigSubstitutionContext configSubstCtx(Slic3r::ForwardCompatibilitySubstitutionRule::Enable);
      bool isBbl3mf = false;
      Slic3r::Semver fileVersion;

      Slic3r::Import3mfProgressFn progressFn = [receiver, cancelFlag](int import_stage, int current, int total, bool &cancel) {
        cancel = cancelFlag && cancelFlag->load();
        int progress = (total > 0) ? qBound(0, int(double(current) * 100.0 / double(total)), 100) : 0;
        if (!receiver) return;
        const QString stageText = importStageToText(import_stage);
        QMetaObject::invokeMethod(receiver, [receiver, progress, stageText]() {
          if (!receiver) return;
          if (receiver->loadProgress_ != progress)
          {
            receiver->loadProgress_ = progress;
            emit receiver->loadProgressChanged();
          }
          emit receiver->loadProgressUpdated(progress, stageText);
        }, Qt::QueuedConnection);
      };

      bool ok = false;
      try
      {
        QMetaObject::invokeMethod(receiver, [receiver]() {
          if (!receiver) return;
          receiver->loadProgress_ = 10;
          emit receiver->loadProgressChanged();
          emit receiver->loadProgressUpdated(10, QObject::tr("读取项目"));
        }, Qt::QueuedConnection);

        Slic3r::En3mfType fileType = Slic3r::En3mfType::From_Other;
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
        *loadedModel = std::move(loaded);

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
            loadedBedWidthMm = int(bedBox.size().x() + 0.5);
            loadedBedDepthMm = int(bedBox.size().y() + 0.5);
          }
        }
        if (const auto *heightOpt = loadedConfig.option<Slic3r::ConfigOptionFloat>("printable_height"))
          loadedBedHeightMm = int(heightOpt->value + 0.5);
        if (const auto *excludeOpt = loadedConfig.option<Slic3r::ConfigOptionPoints>("bed_exclude_area"))
          loadedBedExcludeArea = excludeOpt->values;

        // Q10-1: a plate-only project (zero objects) is a legitimate archive
        // -- it is exactly what saveProject writes for an empty model and
        // what upstream store_bbs_3mf produces for emptied projects (the
        // writer's "This happens for empty projects" empty-<build/> branch,
        // bbs_3mf.cpp:7535). The parse above already validated the container,
        // so accept the object-less project instead of rejecting the very
        // file this app writes.
        ok = true;
        loadedPlateCount = int(plateDataList.size());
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

      // Extract plate data BEFORE releasing (matching loadFile() pattern)
      QStringList loadedPlateNames;
      QList<QList<int>> loadedPlateObjectIndices;
      // Keep all pending plate state worker-local until the queued GUI delivery.
      // These containers are plain QList/QImage and must not be shared with QML
      // reads while the archive is being parsed.
      QList<bool> pendingLocked;
      QList<int> pendingBedType;
      QList<int> pendingPrintSeq;
      QList<int> pendingSpiral;
      QList<QList<int>> pendingFirstLayerSeq;
      QList<QList<int>> pendingOtherLayersSeq;
      QList<int> pendingOtherLayersSeqNums;
      QList<QList<int>> pendingFilamentMaps;
      QList<int> pendingFilamentMapMode;
      QList<QImage> pendingThumbnails;

      // v3.0 Phase 18 (D-12): capture locked + bed-type/print-seq/spiral onto
      // worker-local state; the GUI delivery lambda restores ALL plate state.

      const OwzxPlateFilamentStates persistedFilamentStates =
          readOwzxPlateFilamentStates(localPath);
      if (ok && !plateDataList.empty())
      {
        loadedPlateCount = int(plateDataList.size());
        loadedPlateNames.reserve(loadedPlateCount);
        loadedPlateObjectIndices.reserve(loadedPlateCount);

        const int modelObjCount = int(loadedModel->objects.size());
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
            // Phase 97 fix (THUMBRT-01): spiral_mode is coBool; getInt() throws on
            // ConfigOptionBool (it does NOT override getInt). Read via the typed
            // Bool accessor instead. (Mirrors the loadFile read at ~608 and the
            // write-side fix at ~5159.)
            if (auto *opt = plate->config.option<Slic3r::ConfigOptionBool>("spiral_mode"))
              spiral = (opt->value ? 1 : 0);
          }
          pendingBedType.append(bedType);
          pendingPrintSeq.append(printSeq);
          pendingSpiral.append(spiral);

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
          pendingFirstLayerSeq.append(firstSeq);
          pendingOtherLayersSeq.append(otherSeq);
          pendingOtherLayersSeqNums.append(otherNums);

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
          if (persistedFilamentStates.contains(plateIdx)) {
            const OwzxPlateFilamentState state = persistedFilamentStates.value(plateIdx);
            fmap = state.maps;
            fmapMode = state.mode;
          }
          pendingFilamentMaps.append(fmap);
          pendingFilamentMapMode.append(fmapMode);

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
          pendingThumbnails.append(loadedThumb);

          QSet<int> uniq;
          QList<int> objList;
          if (plate)
          {
            for (const auto &pair : plate->objects_and_instances)
            {
              const int objIndex = pair.first;
              if (objIndex >= 0 && objIndex < modelObjCount && !uniq.contains(objIndex))
              {
                uniq.insert(objIndex);
                objList.append(objIndex);
              }
            }
          }
          std::sort(objList.begin(), objList.end());
          loadedPlateObjectIndices.append(objList);
        }
      }

      if (!plateDataList.empty())
        Slic3r::release_PlateData_list(plateDataList);

      const bool canceled = cancelFlag && cancelFlag->load();

      // Collect object/plate data from loaded model. S5: the object mirrors
      // are rebuilt on the GUI thread by the converged
      // syncObjectMetadataMirrors(); the worker no longer pre-builds
      // name/module/printable/visible lists for the delivery.
      QString errorText;
      QString loadedProjectName;
      const QString loadedProjectVersion =
          (ok && !canceled) ? read3mfGeneratorVersion(localPath) : QString{};

      if (ok && !canceled)
      {
        loadedProjectName = QFileInfo(localPath).completeBaseName();

        if (loadedPlateNames.isEmpty())
        {
          loadedPlateCount = 1;
          loadedPlateNames << QObject::tr("平板 1");
          QList<int> allObjects;
          allObjects.reserve(int(loadedModel->objects.size()));
          for (int i = 0; i < int(loadedModel->objects.size()); ++i)
            allObjects.append(i);
          loadedPlateObjectIndices.append(allObjects);
        }
      }
      else
      {
        errorText = canceled ? QObject::tr("已取消加载") : (err.empty() ? QObject::tr("加载失败") : QString::fromStdString(err));
        qWarning() << "[ProjectService] project load failed:" << localPath << errorText;
      }

      if (!receiver)
      {
        delete loadedModel;
        return;
      }

      // Convert loadedConfig to QHash for main-thread emission
      QHash<QString, QVariant> loadedConfigMap;
      if (ok && !canceled)
      {
        // Review P1-4: the bed-geometry keys are machine-profile data. They
        // are consumed by the plate-list restore above; letting them flow
        // into the preset-value channel (projectConfigLoaded ->
        // printPresetValues_ -> slice injection) would override the CURRENT
        // bed with the bed baked into the project on every later slice.
        const std::set<std::string> bedKeysSkip = {
            "printable_area", "printable_height", "bed_exclude_area"};
        for (const auto &key_str : loadedConfig.keys())
        {
          if (bedKeysSkip.count(key_str) > 0)
            continue;
          const QString key = QString::fromStdString(key_str);
          const auto *opt = loadedConfig.option(key_str);
          if (!opt) continue;

          if (dynamic_cast<const Slic3r::ConfigOptionFloat*>(opt))
            loadedConfigMap[key] = dynamic_cast<const Slic3r::ConfigOptionFloat*>(opt)->value;
          else if (dynamic_cast<const Slic3r::ConfigOptionInt*>(opt))
            loadedConfigMap[key] = dynamic_cast<const Slic3r::ConfigOptionInt*>(opt)->value;
          else if (dynamic_cast<const Slic3r::ConfigOptionBool*>(opt))
            loadedConfigMap[key] = dynamic_cast<const Slic3r::ConfigOptionBool*>(opt)->value != 0;
          else
          {
            try { loadedConfigMap[key] = QString::fromStdString(opt->serialize()); }
            catch (...) {}
          }
        }
      }

      QMetaObject::invokeMethod(receiver, [receiver, loadedModel, ok, canceled, errorText, loadedProjectName, loadedProjectVersion, loadedPlateCount, localPath, loadedPlateNames, loadedPlateObjectIndices, loadedConfigMap, pendingLocked, pendingBedType, pendingPrintSeq, pendingSpiral, pendingFirstLayerSeq, pendingOtherLayersSeq, pendingOtherLayersSeqNums, pendingThumbnails, pendingFilamentMaps, pendingFilamentMapMode, loadedBedWidthMm, loadedBedDepthMm, loadedBedHeightMm, loadedBedExcludeArea]() {
        if (!receiver) { delete loadedModel; return; }

        // Publish worker-local plate state only on the GUI thread. This also
        // clears vectors that may have belonged to an earlier project load.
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

        receiver->loading_ = false;
        receiver->activeCancelFlag_.reset();
        emit receiver->loadingChanged();
        receiver->loadProgress_ = (ok && !canceled) ? 100 : 0;
        emit receiver->loadProgressChanged();

        if (ok && !canceled)
        {
          if (receiver->model_) delete receiver->model_;
          receiver->model_ = loadedModel;
          receiver->projectName_ = loadedProjectName;
          receiver->sourceFilePath_ = localPath;
          // S5: the converged single mirror rebuild replaces both the
          // worker-built name/module/printable/visible lists and the inline
          // transform loop (whose copy wrote +off.y for GL.z -- the AXES-ROT
          // sign drift the loader path did not have).
          receiver->syncObjectMetadataMirrors();

          // v3.0 Phase 16 (D-05): rebuild m_plateList from loaded plate data.
          {
            QStringList plateNames = loadedPlateNames;
            QList<QList<int>> plateObjs = loadedPlateObjectIndices;
            if (plateObjs.isEmpty())
            {
              plateNames.clear();
              plateNames << QObject::tr("平板 1");
              QList<int> all;
              all.reserve(receiver->modelCount_);
              for (int i = 0; i < receiver->modelCount_; ++i) all.append(i);
              plateObjs.append(all);
            }
            receiver->m_plateList = std::make_unique<OWzx::PartPlateList>();
            receiver->attachPlateInstanceBounds();
            receiver->m_plateList->resetToSinglePlate();
            // PLATE-PRINT-LIFECYCLE (batch 4): restore the bed geometry from
            // the project's embedded machine config BEFORE creating plates, so
            // createPlate/updatePlateOrigins build the grid with the saved
            // size (upstream load_project -> set_bed_shape ->
            // PartPlateList::set_shapes, Plater.cpp:12996-12998/:8169).
            // Sentinel -1 = key absent -> keep constructor defaults.
            if (loadedBedWidthMm > 0 && loadedBedDepthMm > 0)
              receiver->m_plateList->setPlateSize(
                  loadedBedWidthMm, loadedBedDepthMm,
                  loadedBedHeightMm > 0 ? loadedBedHeightMm : 0);
            if (!loadedBedExcludeArea.empty())
              receiver->m_plateList->setExcludeAreas(loadedBedExcludeArea);
            for (int pi = 0; pi < plateObjs.size(); ++pi) {
              OWzx::PartPlate *p = (pi == 0) ? receiver->m_plateList->plate(0)
                                             : receiver->m_plateList->createPlate();
              if (!p) continue;
              if (pi < plateNames.size())
                p->setName(plateNames[pi].toStdString());
              p->clearInstances();
              for (int objIdx : plateObjs[pi])
                p->addInstance(objIdx, 0);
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
              // NOTE: thumbnail restoration is applied AFTER arrangeObjects below.
              // The in-loop setThumbnail would be wiped by arrangeObjects ->
              // rebuildPlatesAfterArrangement (clearInstances + addInstance each
              // invalidate m_thumbnail per PartPlate.h D-30-10). See the
              // post-arrange restore pass at ~5863.
            }
            const int reconstructed = receiver->m_plateList->plateCount();
            const int target = std::max(reconstructed, loadedPlateCount);
            for (int pi = reconstructed; pi < target; ++pi)
              receiver->m_plateList->createPlate();
            // v3.2 Phase 29 (RESEARCH §6): defensive origin recompute so plate
            // origins are consistent even if the auto-arrange-on-load below is
            // later conditioned out. The width/depth come from the embedded
            // bed geometry restored at the top of this block (batch 4); a
            // project without embedded printable_area keeps the constructor
            // defaults, and computeOrigin then yields (0,0,0) for 1 plate.
            receiver->m_plateList->refreshPlateOrigins();
            receiver->m_plateList->setCurrentPlateIndex(
                receiver->m_plateList->plateCount() > 0 ? 0 : -1);
            if (receiver->m_plateList->currentPlateIndex() < 0 &&
                receiver->m_plateList->plateCount() > 0)
              receiver->m_plateList->setCurrentPlateIndex(0);
          }
          receiver->lastError_.clear();

          // Phase 236 (DLG-03): publish the worker-parsed generator version
          // on the GUI thread together with the rest of the loaded state.
          if (loadedProjectVersion != receiver->m_projectVersionInfo)
          {
            receiver->m_projectVersionInfo = loadedProjectVersion;
            emit receiver->projectVersionInfoChanged();
          }

          // v5.16 (PLATE-04): project restore keeps the exact saved plate
          // membership — upstream load_project never re-arranges. Re-derive
          // membership from the restored instance offsets only (no object
          // moves, no empty-plate recycling).
          receiver->rebuildPlateMembership(/*exceptLocked=*/true);

          // Phase 97 fix (THUMBRT-01): restore persisted thumbnails AFTER
          // arrangeObjects. arrangeObjects -> rebuildPlatesAfterArrangement
          // invalidates m_thumbnail via clearInstances()/addInstance()
          // (PartPlate.h D-30-10), so an in-loop setThumbnail (pre-arrange) would
          // be wiped before loadFinished fires. This post-arrange pass is the
          // last writer of m_thumbnail before the load completes, so the
          // restored thumbnail survives save->reload. (Mirrors loadFile above.)
          if (receiver->m_plateList) {
            for (int pi = 0; pi < receiver->m_plateList->plateCount(); ++pi) {
              if (pi >= receiver->pendingPlateThumbnails_.size()) break;
              const QImage &thumb = receiver->pendingPlateThumbnails_[pi];
              if (!thumb.isNull())
                receiver->m_plateList->plate(pi)->setThumbnail(thumb);
            }
          }

          emit receiver->projectChanged();
          emit receiver->plateDataLoaded(receiver->m_plateList ? receiver->m_plateList->plateCount() : 0);
          emit receiver->plateSelectionChanged();
          emit receiver->loadFinished(true, QObject::tr("项目加载完成"));
          if (!loadedConfigMap.isEmpty())
            emit receiver->projectConfigLoaded(loadedConfigMap);
        }
        else
        {
          delete loadedModel;
          // A failed or cancelled load must leave the CURRENT project exactly
          // as it was: the new model was only ever built in the worker-local
          // loadedModel, receiver->model_ was never replaced. The old branch
          // still zeroed modelCount_, reset the plate list and cleared the
          // metadata mirrors while model_ kept its objects -- the scene
          // vanished, the title kept the old project name and the project
          // read as modified. Only report the error.
          receiver->lastError_ = errorText;
          emit receiver->projectChanged();
          emit receiver->loadFinished(false, errorText);
        }
      }, Qt::QueuedConnection);
    });

    return true;
  }

  // JSON mock project load (fallback for non-3MF files)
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

  // v3.0 Phase 16 (D-05): rebuild m_plateList from the JSON plates array.
  m_plateList = std::make_unique<OWzx::PartPlateList>();
  attachPlateInstanceBounds();
  m_plateList->resetToSinglePlate();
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

  emit projectChanged();
  emit plateDataLoaded(m_plateList ? m_plateList->plateCount() : 0);
  emit plateSelectionChanged();
  emit loadProgressChanged();
  emit loadingChanged();
  emit loadFinished(true, filePath);
  return true;
}

// AU-gcode3mf follow-up: ordinary project 3MF pure export
// (Plater::export_3mf_copy, Plater.cpp:19742): Silence|SplitModel|ShareMesh
// (never FullPathSources — a copy is for sharing, those are paths on this
// machine), design-info normalized on the payload copy only, and NO
// project bookkeeping (identity, dirty baseline and recents untouched).
bool ProjectService::exportProject3mfCopyAsync(const QString &destPath)
{
  if (destPath.isEmpty())
  {
    lastError_ = tr("Export path is empty");
    return false;
  }
  if (!model_)
  {
    lastError_ = tr("No model to export");
    return false;
  }
  if (m_exportingGcode3mf || m_exportingProject3mf)
  {
    lastError_ = tr("3MF export already in progress");
    return false;
  }
  auto payload = std::make_shared<OWzx::ProjectInternal::ProjectSavePayload>();
  if (!buildProjectSavePayload(model_, m_plateList.get(), m_projectConfigOverlay,
                               m_projectEmbeddedPresets, destPath, *payload))
    return false;
  payload->params.strategy = static_cast<Slic3r::SaveStrategy>(
      static_cast<unsigned int>(Slic3r::SaveStrategy::Silence)
      | static_cast<unsigned int>(Slic3r::SaveStrategy::SplitModel)
      | static_cast<unsigned int>(Slic3r::SaveStrategy::ShareMesh));
  if (payload->modelCopy && !payload->modelCopy->design_info)
    payload->modelCopy->design_info = std::make_shared<Slic3r::ModelDesignInfo>();
  auto cancel = std::make_shared<std::atomic_bool>(false);
  payload->params.proFn = [cancel](int /*stage*/, int /*current*/, int /*total*/, bool &cbCancel) {
    if (cancel->load())
      cbCancel = true;
  };
  m_project3mfCancel = cancel;
  m_exportingProject3mf = true;
  emit project3mfExportingChanged();

  const QPointer<ProjectService> receiver(this);
  (void)QtConcurrent::run([receiver, payload, destPath, cancel]() {
    QString errText;
    bool ok = false;
    try
    {
      ok = runStoreBbs3mf(*payload, errText);
    }
    catch (const std::exception &ex)
    {
      ok = false;
      errText = ProjectService::tr("3MF 保存异常: %1").arg(QString::fromLatin1(ex.what()));
    }
    catch (...)
    {
      ok = false;
      errText = ProjectService::tr("3MF 保存异常");
    }
    if (cancel->load())
    {
      ok = false;
      errText = ProjectService::tr("Project 3MF export cancelled");
    }
    if (!ok)
      QFile::remove(destPath + QStringLiteral(".tmp"));
    if (!receiver)
      return;
    QMetaObject::invokeMethod(receiver, [receiver, ok, destPath, errText]() {
      if (!receiver)
        return;
      receiver->m_exportingProject3mf = false;
      receiver->m_project3mfCancel.reset();
      emit receiver->project3mfExportingChanged();
      if (!ok)
        receiver->lastError_ = errText;
      else
        receiver->lastError_.clear();
      emit receiver->project3mfExportFinished(ok, destPath, errText);
    }, Qt::QueuedConnection);
  });
  return true;
}

void ProjectService::cancelProject3mfExport()
{
  if (m_project3mfCancel)
    m_project3mfCancel->store(true);
}
