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
#include "core/services/project/PrimitiveGeometry.h"
#include "core/services/project/ProjectServiceInternal.h"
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
#include <QUrl>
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


// S3 (2026-10-14): single-walk snapshot -- ONE collectMeshBatchIdentities
// walk fills all six per-batch lists plus the instance transform channel.
// The historical contract ran this walk once PER GETTER (a mesh refresh
// traversed the scene six times).
ProjectService::MeshBatchRenderTables ProjectService::meshBatchRenderTables() const
{
  MeshBatchRenderTables tables;
  const QVector3D shift = m_instanceChannelShiftValid ? m_instanceChannelPlateShift
                                                      : QVector3D(0.0f, 0.0f, 0.0f);
  const QList<MeshBatchIdentity> identities = collectMeshBatchIdentities(model_);
  const int count = identities.size();
  tables.sourceObjectIndices.reserve(count);
  tables.volumeIndices.reserve(count);
  tables.instanceIndices.reserve(count);
  tables.volumeTypes.reserve(count);
  tables.extruderIds.reserve(count);
  tables.printableFlags.reserve(count);
  tables.instanceTransforms.reserve(count);
  for (const MeshBatchIdentity &identity : identities)
  {
    tables.sourceObjectIndices.append(identity.objectIndex);
    tables.volumeIndices.append(identity.volumeIndex);
    tables.instanceIndices.append(identity.instanceIndex);
    tables.volumeTypes.append(identity.volumeType);
    tables.extruderIds.append(identity.extruderId);
    tables.printableFlags.append(identity.printable ? 1 : 0);
    // Same live-matrix + frozen-shift channel semantics as
    // meshBatchInstanceTransforms (index-aligned: batch i of the blob pairs
    // with entry i).
    Slic3r::Transform3d instMat = Slic3r::Transform3d::Identity();
    if (model_)
    {
      const Slic3r::ModelObject *object = model_->objects[size_t(identity.objectIndex)];
      if (object && !object->instances.empty()
          && identity.instanceIndex >= 0
          && identity.instanceIndex < int(object->instances.size()))
      {
        if (const Slic3r::ModelInstance *inst =
                object->instances[size_t(identity.instanceIndex)])
          instMat = inst->get_transformation().get_matrix();
      }
    }
    tables.instanceTransforms.append(glWorldInstanceMatrix(instMat, shift));
  }
  return tables;
}

QList<int> ProjectService::meshBatchSourceObjectIndices() const
{
  return meshBatchRenderTables().sourceObjectIndices;
}

QList<int> ProjectService::meshBatchVolumeIndices() const
{
  return meshBatchRenderTables().volumeIndices;
}

QList<int> ProjectService::meshBatchInstanceIndices() const
{
  return meshBatchRenderTables().instanceIndices;
}

// P15.1/15.2 (COLOR): per-batch render-channel metadata paralleling
// meshBatchSourceObjectIndices (same collectMeshBatchIdentities walk).
QList<int> ProjectService::meshBatchVolumeTypes() const
{
  return meshBatchRenderTables().volumeTypes;
}

QList<int> ProjectService::meshBatchExtruderIds() const
{
  return meshBatchRenderTables().extruderIds;
}

QList<int> ProjectService::meshBatchPrintableFlags() const
{
  return meshBatchRenderTables().printableFlags;
}


namespace
{
  // PLATE-PRINT-LIFECYCLE (batch 2): FNV-1a helpers for the plate geometry
  // fingerprint (ProjectService::currentPlateGeometrySignature).
  constexpr quint64 kFnvOffsetBasis = 0xcbf29ce484222325ULL;
  constexpr quint64 kFnvPrime = 0x00000100000001b3ULL;

  inline void fnvMix(quint64 &h, quint64 value)
  {
    h ^= value;
    h *= kFnvPrime;
  }

  inline void fnvMixDouble(quint64 &h, double value)
  {
    quint64 bits = 0;
    static_assert(sizeof(bits) == sizeof(value), "64-bit double expected");
    std::memcpy(&bits, &value, sizeof(bits));
    fnvMix(h, bits);
  }
} // namespace

quint64 ProjectService::currentPlateGeometrySignature() const
{
  return plateGeometrySignature(currentPlateIndex());
}

quint64 ProjectService::plateGeometrySignature(int plateIndex) const
{
  // Conservative fingerprint of everything that changes how the plate slices,
  // mirroring the upstream PrintObject identity inputs (Print.cpp:1852-1902
  // is_print_object_the_same) plus object/volume/instance config timestamps
  // and the supported/seam/mmu facet-annotation timestamps (paint edits can
  // change slicing without touching mesh sizes). Timestamps are process-wide
  // mutation counters, so ANY config/paint touch forces a full rebuild --
  // deliberate "prefer full reslice over wrong reuse".
  // Review P2-3 note: this intentionally does NOT hash mesh CONTENT -- it
  // relies on the Qt6 convention that any mesh mutation creates a new volume
  // (fresh volume/config timestamps land in the hash). An in-place same-size
  // mesh swap that also preserved every timestamp would defeat it; no code
  // path does that today.
  if (!model_ || plateIndex < 0)
    return 0;

  const QList<int> plateObjectIndices = this->plateObjectIndices(plateIndex);
  quint64 h = kFnvOffsetBasis;
  fnvMix(h, quint64(plateObjectIndices.size()));
  for (int objectIndex : plateObjectIndices)
  {
    if (objectIndex < 0 || objectIndex >= int(model_->objects.size()))
      continue;
    const Slic3r::ModelObject *obj = model_->objects[size_t(objectIndex)];
    if (!obj)
      continue;
    fnvMix(h, quint64(obj->id().id));
    fnvMix(h, quint64(obj->volumes.size()));
    fnvMix(h, quint64(obj->instances.size()));
    // AU-3: painted brim ears change slicing (Brim.cpp ear loops) without
    // touching mesh or config timestamps — hash them like the facet
    // annotations below so edits force a slot rebuild instead of reusing
    // stale G-code.
    fnvMix(h, quint64(obj->brim_points.size()));
    for (const Slic3r::BrimPoint &bp : obj->brim_points)
    {
      fnvMixDouble(h, double(bp.pos.x()));
      fnvMixDouble(h, double(bp.pos.y()));
      fnvMixDouble(h, double(bp.pos.z()));
      fnvMixDouble(h, double(bp.head_front_radius));
    }
    fnvMix(h, quint64(obj->printable ? 1 : 0));
    fnvMix(h, quint64(obj->config.ModelConfig::timestamp()));
    fnvMix(h, quint64(obj->layer_config_ranges.size()));
    for (const auto &range : obj->layer_config_ranges)
    {
      fnvMixDouble(h, double(range.first.first));
      fnvMixDouble(h, double(range.first.second));
      fnvMix(h, quint64(range.second.timestamp()));
    }
    for (const Slic3r::ModelVolume *vol : obj->volumes)
    {
      if (!vol)
        continue;
      const auto &its = vol->mesh().its;
      fnvMix(h, quint64(its.vertices.size()));
      fnvMix(h, quint64(its.indices.size()));
      // Review P2-3: hash the mesh CONTENT itself (raw vertex/index bytes),
      // closing the in-place same-size mesh-swap hole that metadata-only
      // inputs leave open. This makes the signature an O(vertices) walk;
      // startSlice already clones the plate model right after, so the extra
      // pass is noise next to the clone + Print::apply cost.
      {
        const unsigned char *vertexBytes =
            its.vertices.empty()
                ? nullptr
                : reinterpret_cast<const unsigned char *>(its.vertices.front().data());
        const size_t vertexByteCount = its.vertices.size() * sizeof(its.vertices.front());
        for (size_t b = 0; b < vertexByteCount; ++b)
          fnvMix(h, quint64(vertexBytes[b]));
        const unsigned char *indexBytes =
            its.indices.empty()
                ? nullptr
                : reinterpret_cast<const unsigned char *>(its.indices.front().data());
        const size_t indexByteCount = its.indices.size() * sizeof(its.indices.front());
        for (size_t b = 0; b < indexByteCount; ++b)
          fnvMix(h, quint64(indexBytes[b]));
      }
      fnvMix(h, quint64(int(vol->type())));
      fnvMix(h, quint64(vol->extruder_id()));
      fnvMix(h, quint64(vol->config.ModelConfig::timestamp()));
      fnvMix(h, quint64(vol->supported_facets.timestamp()));
      fnvMix(h, quint64(vol->seam_facets.timestamp()));
      fnvMix(h, quint64(vol->mmu_segmentation_facets.timestamp()));
      const Slic3r::Transform3d m = vol->get_transformation().get_matrix();
      for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
          fnvMixDouble(h, m(r, c));
    }
    for (const Slic3r::ModelInstance *inst : obj->instances)
    {
      if (!inst)
        continue;
      const Slic3r::Transform3d m = inst->get_transformation().get_matrix();
      for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
          fnvMixDouble(h, m(r, c));
      fnvMix(h, quint64(inst->printable ? 1 : 0));
    }
  }
  return h;
}


std::unique_ptr<Slic3r::Model> ProjectService::cloneCurrentPlateModel() const
{
  return clonePlateModel(currentPlateIndex());
}

std::unique_ptr<Slic3r::Model> ProjectService::clonePlateModel(int plateIndex) const
{
  if (!model_ || !m_plateList || plateIndex < 0 ||
      plateIndex >= m_plateList->plateCount())
    return {};

  const QList<int> plateObjectIndices = this->plateObjectIndices(plateIndex);
  QSet<int> allowedObjectIndices;
  allowedObjectIndices.reserve(plateObjectIndices.size());
  for (int objectIndex : plateObjectIndices)
  {
    if (objectIndex >= 0 && objectIndex < objectPrintableStates_.size() && objectPrintableStates_[objectIndex])
      allowedObjectIndices.insert(objectIndex);
  }

  // Phase B: avoid cloning objects that belong to other plates. ModelVolume
  // already stores its TriangleMesh inside std::shared_ptr<const TriangleMesh>,
  // so copying only the current plate's ModelObjects shares all mesh buffers
  // with O(1) refcount increments, preserves exact ObjectIDs for Print::apply
  // incremental diffing, and skips copying non-plate metadata/annotations.
  if (size_t(allowedObjectIndices.size()) == model_->objects.size())
    return std::make_unique<Slic3r::Model>(*model_);

  // GUI-thread-only RAII filter guard: temporarily narrow model_->objects to
  // the current plate's printable objects during Slic3r::Model copy construction
  // so Model::assign_copy preserves exact ObjectIDs and m_model parent links
  // while touching zero objects from other plates.
  struct ScopedObjectListFilter
  {
    Slic3r::Model *model;
    Slic3r::ModelObjectPtrs saved;
    ScopedObjectListFilter(Slic3r::Model *m, const QSet<int> &allowed)
        : model(m), saved(std::move(m->objects))
    {
      model->objects.reserve(size_t(allowed.size()));
      for (int i = 0; i < int(saved.size()); ++i)
      {
        if (allowed.contains(i))
          model->objects.push_back(saved[size_t(i)]);
      }
    }
    ~ScopedObjectListFilter()
    {
      model->objects = std::move(saved);
    }
  };

  ScopedObjectListFilter guard(model_, allowedObjectIndices);
  return std::make_unique<Slic3r::Model>(*model_);
}

bool ProjectService::deleteObjectVolume(int objectIndex, int volumeIndex)
{
  if (loading_)
  {
    lastError_ = tr("加载中，无法删除部件");
    emit projectChanged();
    return false;
  }

  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
  {
    lastError_ = tr("删除失败：对象索引无效");
    emit projectChanged();
    return false;
  }

  auto *obj = model_->objects[size_t(objectIndex)];
  if (!obj || volumeIndex < 0 || size_t(volumeIndex) >= obj->volumes.size())
  {
    lastError_ = tr("删除失败：部件索引无效");
    emit projectChanged();
    return false;
  }

  auto *volume = obj->volumes[size_t(volumeIndex)];
  if (!volume)
  {
    lastError_ = tr("删除失败：部件无效");
    emit projectChanged();
    return false;
  }

  int solidPartCount = 0;
  for (const auto *candidate : obj->volumes)
  {
    if (candidate && candidate->is_model_part())
      ++solidPartCount;
  }

  if (volume->is_model_part() && solidPartCount <= 1)
  {
    lastError_ = tr("不能删除最后一个实体部件");
    emit projectChanged();
    return false;
  }

  if (obj->is_cut() && (volume->is_model_part() || volume->is_negative_volume()))
  {
    lastError_ = tr("当前切割对象暂不支持删除该部件");
    emit projectChanged();
    return false;
  }

  obj->delete_volume(size_t(volumeIndex));
  lastError_.clear();
  emit projectChanged();
  return true;
}

bool ProjectService::addVolume(int objectIndex, int volumeType)
{
  if (loading_)
  {
    lastError_ = tr("加载中，无法添加部件");
    emit projectChanged();
    return false;
  }

  if (objectIndex < 0 || objectIndex >= objectNames_.size())
  {
    lastError_ = tr("添加失败：对象索引无效");
    emit projectChanged();
    return false;
  }

  if (volumeType < 0 || volumeType > 4)
  {
    lastError_ = tr("添加失败：部件类型无效");
    emit projectChanged();
    return false;
  }

  // Aligns with upstream GUI_ObjectList::load_generic_subobject.
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size() || !model_->objects[size_t(objectIndex)])
  {
    lastError_ = tr("添加失败：模型对象无效");
    emit projectChanged();
    return false;
  }

  auto *obj = model_->objects[size_t(objectIndex)];

  try
  {
    Slic3r::TriangleMesh mesh;
    for (const auto *vol : obj->volumes)
    {
      if (vol && vol->is_model_part())
      {
        mesh = vol->mesh();
        break;
      }
    }

    static const char *typeNames[] = {
      "Part", "Negative Volume", "Modifier", "Support Blocker", "Support Enforcer"};
    int count = 0;
    for (const auto *v : obj->volumes)
    {
      if (v && v->type() == static_cast<Slic3r::ModelVolumeType>(volumeType))
        ++count;
    }

    auto *newVol = obj->add_volume(std::move(mesh), static_cast<Slic3r::ModelVolumeType>(volumeType));
    newVol->name = std::string(typeNames[volumeType]) + " " + std::to_string(count + 1);

    lastError_.clear();
    emit projectChanged();
    return true;
  }
  catch (const std::exception &ex)
  {
    lastError_ = tr("添加失败：%1").arg(QString::fromStdString(ex.what()));
    emit projectChanged();
    return false;
  }
}

bool ProjectService::changeVolumeType(int objectIndex, int volumeIndex, int newVolumeType)
{
  if (objectIndex < 0 || objectIndex >= objectNames_.size())
  {
    lastError_ = tr("类型转换失败：对象索引无效");
    return false;
  }
  if (newVolumeType < 0 || newVolumeType > 6)
  {
    lastError_ = tr("类型转换失败：目标类型无效");
    return false;
  }

  const bool hasRealVolume =
      model_ && size_t(objectIndex) < model_->objects.size() &&
      model_->objects[size_t(objectIndex)] &&
      volumeIndex >= 0 &&
      size_t(volumeIndex) < model_->objects[size_t(objectIndex)]->volumes.size();
  if (!hasRealVolume)
  {
    lastError_ = tr("类型转换失败：部件索引无效");
    return false;
  }

  // Only 0-4 map onto Slic3r::ModelVolumeType; 5/6 are emboss identity tags
  // derived from text_configuration/emboss_shape and leave ModelVolumeType untouched.
  if (newVolumeType <= 4)
  {
    auto *vol = model_->objects[size_t(objectIndex)]->volumes[size_t(volumeIndex)];
    if (vol)
      vol->set_type(static_cast<Slic3r::ModelVolumeType>(newVolumeType));
  }

  lastError_.clear();
  emit projectChanged();
  return true;
}

int ProjectService::volumeExtruderId(int objectIndex, int volumeIndex) const
{
  if (model_ && objectIndex >= 0 && size_t(objectIndex) < model_->objects.size() &&
      model_->objects[size_t(objectIndex)] &&
      volumeIndex >= 0 && size_t(volumeIndex) < model_->objects[size_t(objectIndex)]->volumes.size())
  {
    const auto *vol = model_->objects[size_t(objectIndex)]->volumes[size_t(volumeIndex)];
    if (vol)
      return vol->extruder_id();
  }
  return -1;
}

bool ProjectService::setVolumeExtruderId(int objectIndex, int volumeIndex, int extruderId)
{
  if (objectIndex < 0 || objectIndex >= objectNames_.size())
  {
    lastError_ = tr("设置耗材失败：对象索引无效");
    return false;
  }

  if (extruderId < -1)
  {
    lastError_ = tr("设置耗材失败：耗材索引无效");
    return false;
  }

  const bool hasRealVolume =
      model_ && size_t(objectIndex) < model_->objects.size() &&
      model_->objects[size_t(objectIndex)] &&
      volumeIndex >= 0 &&
      size_t(volumeIndex) < model_->objects[size_t(objectIndex)]->volumes.size();
  if (!hasRealVolume)
  {
    lastError_ = tr("设置耗材失败：部件索引无效");
    return false;
  }

  auto *vol = model_->objects[size_t(objectIndex)]->volumes[size_t(volumeIndex)];
  if (vol)
  {
    if (extruderId >= 0)
    {
      if (vol->config.has("extruder"))
        vol->config.set("extruder", extruderId);
      else
        vol->config.set_key_value("extruder", new Slic3r::ConfigOptionInt(extruderId));
    }
    else if (vol->config.has("extruder"))
    {
      vol->config.erase("extruder");
    }
  }

  lastError_.clear();
  emit projectChanged();
  return true;
}

// ── Volume 外部文件导入（对齐上游 GUI_ObjectList::load_generic_subobject 文件加载）──

bool ProjectService::addVolumeFromFile(int objectIndex, const QString &filePath, int volumeType)
{
  if (objectIndex < 0 || objectIndex >= objectNames_.size())
  {
    lastError_ = tr("导入失败：对象索引无效");
    return false;
  }
  if (volumeType < 0 || volumeType > 6)
  {
    lastError_ = tr("导入失败：部件类型无效");
    return false;
  }

  // 从文件名生成部件名
  QFileInfo fi(filePath);
  const QString baseName = fi.completeBaseName();

  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size() || !model_->objects[size_t(objectIndex)])
  {
    lastError_ = tr("导入失败：模型对象无效");
    return false;
  }

  auto *obj = model_->objects[size_t(objectIndex)];

  try
  {
    bool stepCancelled = false;
    Slic3r::Model loaded = isStepModelPath(filePath)
        ? readStepModel(filePath, Slic3r::LoadStrategy::Default, stepMeshPrompt_, &stepCancelled)
        : Slic3r::Model::read_from_file(filePath.toStdString());
    if (stepCancelled) {
      lastError_.clear();
      return false;
    }
    Slic3r::TriangleMesh mesh;

    for (const auto *loadedObj : loaded.objects)
    {
      if (!loadedObj) continue;
      for (const auto *vol : loadedObj->volumes)
      {
        if (vol && !vol->mesh().its.vertices.empty())
        {
          mesh = vol->mesh();
          break;
        }
      }
      if (!mesh.its.vertices.empty()) break;
    }

    if (mesh.its.vertices.empty())
    {
      lastError_ = tr("导入失败：文件中未找到有效网格");
      return false;
    }

    auto *newVol = obj->add_volume(std::move(mesh), static_cast<Slic3r::ModelVolumeType>(volumeType));
    newVol->name = baseName.toStdString();

    lastError_.clear();
    emit projectChanged();
    return true;
  }
  catch (const std::exception &ex)
  {
    lastError_ = tr("导入失败：%1").arg(QString::fromStdString(ex.what()));
    return false;
  }
}

bool ProjectService::addPrimitive(int objectIndex, int primitiveType, int volumeType,
                                   const std::vector<double> &size)
{
  if (objectIndex < 0 || objectIndex >= objectNames_.size())
  {
    lastError_ = tr("创建原始体失败：对象索引无效");
    return false;
  }

  // Canonical primitive enum shared with addPrimitiveToPlate
  // (OWzx::Primitives::Type); an unhandled type must never fall through to
  // another shape.
  if (!OWzx::Primitives::isValidType(primitiveType))
  {
    lastError_ = tr("创建原始体失败：原始体类型无效");
    return false;
  }
  if (volumeType < 0 || volumeType > 4)
  {
    lastError_ = tr("创建原始体失败：部件类型无效");
    return false;
  }

  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size() || !model_->objects[size_t(objectIndex)])
  {
    lastError_ = tr("创建原始体失败：模型对象无效");
    return false;
  }

  auto *obj = model_->objects[size_t(objectIndex)];
  if (obj->instances.empty())
  {
    lastError_ = tr("创建原始体失败：对象没有实例");
    return false;
  }
  try
  {
    // Upstream load_generic_subobject (GUI_ObjectList.cpp:2644-2673), the
    // in-object Add Part/Negative/Modifier path:
    // - mesh from create_mesh with the dialog's size vector ({} -> built-in
    //   20 mm reference defaults, the non-interactive compat path);
    // - volume transform = instance matrix without offset, inverted, so the
    //   new volume aligns with the print bed inside the object frame;
    // - placement at the instance bounding box left-front corner lifted to
    //   the bed (the Slab special case has no canonical type here and never
    //   applies);
    // - name "Generic-<Type>" (AD-2: was the bare type name);
    // - default extruder from the object config for parts (0 otherwise,
    //   :2669-2672 -- the key is always written so the UI can edit it);
    // - source.is_from_builtin_objects = true (:2673).
    Slic3r::ModelObject &host = *obj;
    // Bounding box of the first instance in world coordinates including the
    // translation (upstream uses the selected instance; this entry carries
    // only the object index, so instance 0 is the analogue).
    const int instanceIdx = 0;
    const Slic3r::BoundingBoxf3 instanceBb = host.instance_bounding_box(instanceIdx);
    Slic3r::TriangleMesh mesh(OWzx::Primitives::makeIndexedMesh(primitiveType, size));
    Slic3r::ModelVolume *newVol = host.add_volume(std::move(mesh),
                                                  static_cast<Slic3r::ModelVolumeType>(volumeType));
    if (!newVol)
    {
      lastError_ = tr("创建原始体失败：无法添加部件");
      return false;
    }
    const Slic3r::Transform3d instanceNoOffset =
        host.instances[size_t(instanceIdx)]->get_transformation().get_matrix_no_offset();
    newVol->set_transformation(instanceNoOffset.inverse());
    // Raw mesh bounding box (volume-local frame, transformation not applied).
    const Slic3r::BoundingBoxf3 meshBb = newVol->mesh().bounding_box();
    // Translate the new volume to be pickable: the left front corner of the
    // instance's bounding box, lifted to the print bed (:2650-2657).
    const Slic3r::Vec3d instanceOffset = host.instances[size_t(instanceIdx)]->get_offset();
    const Slic3r::Vec3d offset =
        Slic3r::Vec3d(instanceBb.max.x(), instanceBb.min.y(), instanceBb.min.z())
        + 0.5 * meshBb.size() - instanceOffset;
    newVol->set_offset(instanceNoOffset.inverse() * offset);

    const char *typeName = OWzx::Primitives::displayName(primitiveType);
    newVol->name = std::string("Generic-") + (typeName ? typeName : "");

    // Default extruder value, since the user can't add it manually (:2669-2672).
    int extruderId = 0;
    if (newVol->type() == Slic3r::ModelVolumeType::MODEL_PART && host.config.has("extruder"))
      extruderId = host.config.opt_int("extruder");
    newVol->config.set_key_value("extruder", new Slic3r::ConfigOptionInt(extruderId));
    newVol->source.is_from_builtin_objects = true;

    lastError_.clear();
    emit projectChanged();
    return true;
  }
  catch (const std::exception &ex)
  {
    lastError_ = tr("创建原始体失败：%1").arg(QString::fromStdString(ex.what()));
    emit projectChanged();
    return false;
  }
}
bool ProjectService::convertObjectUnits(int objectIndex, int conversionType)
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size()
      || !model_->objects[size_t(objectIndex)] || conversionType < 0 || conversionType > 3) {
    lastError_ = tr("Invalid unit conversion target");
    return false;
  }

  Slic3r::ModelObject *object = model_->objects[size_t(objectIndex)];
  try {
    const auto conversion = static_cast<Slic3r::ConversionType>(conversionType);
    Slic3r::ModelObjectPtrs convertedObjects;
    object->convert_units(convertedObjects, conversion, {});
    if (convertedObjects.size() != 1 || !convertedObjects.front()) {
      lastError_ = tr("Unit conversion did not produce a model object");
      return false;
    }

    Slic3r::ModelObject *converted = convertedObjects.front();
    Slic3r::Model convertedOwner;
    convertedOwner.objects.push_back(converted);
    Slic3r::ModelObject *replacement = model_->add_object(*converted);
    std::swap(model_->objects[size_t(objectIndex)], model_->objects.back());
    model_->delete_object(model_->objects.size() - 1);
    replacement->invalidate_bounding_box();
    replacement->ensure_on_bed();
    syncTransformsFromModel();
    lastError_.clear();
    emit projectChanged();
    return true;
  } catch (const std::exception &exception) {
    lastError_ = QString::fromLatin1(exception.what());
    return false;
  }
}

bool ProjectService::assembleObjects(const QList<int> &objIndices)
{
  return assembleObjectsReturningIndex(objIndices) >= 0;
}

int ProjectService::assembleObjectsReturningIndex(const QList<int> &objIndices)
{
  if (objIndices.size() < 2)
  {
    lastError_ = tr("合并失败：至少需要选中两个对象");
    return -1;
  }

  if (!model_)
  {
    lastError_ = tr("合并失败：模型无效");
    return -1;
  }

  // Validate all indices
  for (int idx : objIndices)
  {
    if (idx < 0 || size_t(idx) >= model_->objects.size() || !model_->objects[size_t(idx)])
    {
      lastError_ = tr("合并失败：对象索引无效 (%1)").arg(idx);
      return -1;
    }
  }

  try
  {
    // P16.1: multi-instance sources participate as separate single-instance
    // objects (upstream get_object_idxs -> instances_to_separated_objects,
    // GUI_ObjectList.cpp:2593-2669 + :5212-5240: for each instance i>0 a copy
    // of the object keeps only instance i, and the original keeps instance 0).
    QList<int> mergeIdxs = objIndices;
    const int declaredCount = mergeIdxs.size();
    for (int n = 0; n < declaredCount; ++n)
    {
      const int idx = mergeIdxs[n];
      auto *obj = model_->objects[size_t(idx)];
      const int instCnt = int(obj->instances.size());
      if (instCnt <= 1)
        continue;
      for (int i = instCnt - 1; i > 0; --i)
      {
        auto *copy = model_->add_object(*obj);
        for (int instIdx = int(copy->instances.size()) - 1; instIdx >= 0; --instIdx)
        {
          if (instIdx != i)
            copy->delete_instance(instIdx);
        }
        mergeIdxs.append(int(model_->objects.size()) - 1);
      }
      while (int(obj->instances.size()) > 1)
        obj->delete_instance(int(obj->instances.size()) - 1);
    }

    // P16.1: merge into a NEW object named "Assembly" like the upstream
    // merge(true) (GUI_ObjectList.cpp:2681-2684), not into the first source.
    auto *newObject = model_->add_object();
    newObject->name = "Assembly";
    auto *firstObject = model_->objects[size_t(mergeIdxs.front())];

    // Membership plate must be read before any index shifts (the assembly
    // lands on the first source's plate).
    const int targetPlate = plateIndexForObject(mergeIdxs.front());

    for (int objIdx : mergeIdxs)
    {
      auto *object = model_->objects[size_t(objIdx)];
      if (object->id() == firstObject->id())
        newObject->add_instance(); // upstream GUI_ObjectList.cpp:2698-2700

      // P16.1 core transform fix: bake instance_matrix * volume_matrix so
      // merged volumes keep their world placement
      // (upstream GUI_ObjectList.cpp:2701-2712).
      const Slic3r::Transform3d transformationMatrix =
          object->instances[0]->get_transformation().get_matrix();

      for (const Slic3r::ModelVolume *volume : object->volumes)
      {
        Slic3r::ModelVolume *newVolume = newObject->add_volume(*volume);
        const Slic3r::Transform3d &volumeMatrix = newVolume->get_matrix();
        newVolume->set_transformation(transformationMatrix * volumeMatrix);

        // Multi-volume sources keep their per-volume config; single-volume
        // sources only sink the object extruder below
        // (upstream comment + branch, GUI_ObjectList.cpp:2719-2729).
        if (object->volumes.size() > 1)
          newVolume->config.assign_config(volume->config);

        newVolume->mmu_segmentation_facets.assign(volume->mmu_segmentation_facets);
      }
      newObject->sort_volumes(true); // upstream GUI_ObjectList.cpp:2733

      // Merge object config key-by-key, falling back to defaults for keys
      // the new config has never seen (upstream GUI_ObjectList.cpp:2735-2760).
      auto &config = newObject->config;
      auto newOptKeys = config.keys();
      const auto &fromConfig = object->config;
      auto optKeys = fromConfig.keys();
      for (const auto &optKey : optKeys)
      {
        if (std::find(newOptKeys.begin(), newOptKeys.end(), optKey) == newOptKeys.end())
        {
          const Slic3r::ConfigOption *option = fromConfig.option(optKey);
          if (!option)
            option = Slic3r::DynamicPrintConfig::new_from_defaults_keys({optKey})->option(optKey);
          if (option)
            config.set_key_value(optKey, option->clone());
        }
      }
      // Save the extruder value of a single-volume source into its volume
      // config (upstream GUI_ObjectList.cpp:2761-2767).
      if (object->volumes.size() == 1 &&
          std::find(optKeys.begin(), optKeys.end(), "extruder") != optKeys.end())
      {
        Slic3r::ModelVolume *volume = newObject->volumes.back();
        const Slic3r::ConfigOption *option = fromConfig.option("extruder");
        if (option)
          volume->config.set_key_value("extruder", option->clone());
      }
      // Merge layer height ranges (upstream GUI_ObjectList.cpp:2769-2770).
      for (const auto &range : object->layer_config_ranges)
        newObject->layer_config_ranges.emplace(range);
    }

    // Upstream tail: ensure on bed, re-center around origin, zero the
    // translation and initialize the assemble transformation
    // (GUI_ObjectList.cpp:2772-2781).
    newObject->ensure_on_bed();
    newObject->center_around_origin();
    newObject->translate_instances(-newObject->origin_translation);
    newObject->origin_translation = Slic3r::Vec3d::Zero();
    Slic3r::Geometry::Transformation assembleT = newObject->instances[0]->get_transformation();
    newObject->instances[0]->set_assemble_transformation(assembleT);

    // Locate the merged object before the sources are removed; the index is
    // re-based after the deletion below (delete_object shifts survivors).
    const auto mergedIt = std::find(model_->objects.begin(), model_->objects.end(), newObject);
    const int newIndex = int(mergedIt - model_->objects.begin());

    // Remove the merged sources (descending so lower indices stay valid).
    QList<int> sorted = mergeIdxs;
    std::sort(sorted.begin(), sorted.end(), std::greater<int>());
    QSet<int> removedSet(sorted.begin(), sorted.end());
    for (int index : sorted)
      model_->delete_object(size_t(index));

    // Rebuild the metadata mirrors from the real model (same contract as
    // deleteObject / splitObject — the old assemble skipped this and left
    // modelCount_/objectNames_ stale). S5: the converged single helper.
    syncObjectMetadataMirrors();

    // Rebuild plate membership: drop the merged sources, shift survivors and
    // register the assembly on the first source's plate.
    auto adjustedIndex = [&removedSet](int oldIndex) {
      int shift = 0;
      for (int removed : removedSet)
      {
        if (removed < oldIndex)
          ++shift;
      }
      return oldIndex - shift;
    };
    if (m_plateList && m_plateList->plateCount() > 0)
    {
      for (int pi = 0; pi < m_plateList->plateCount(); ++pi)
      {
        auto *p = m_plateList->plate(pi);
        if (!p)
          continue;
        std::set<std::pair<int, int>> rebuilt;
        for (const auto &pair : p->objToInstanceSet())
        {
          if (removedSet.contains(pair.first))
            continue;
          const int ni = adjustedIndex(pair.first);
          if (ni >= 0 && ni < modelCount_)
            rebuilt.insert({ni, pair.second});
        }
        p->clearInstances();
        for (const auto &pair : rebuilt)
          p->addInstance(pair.first, pair.second);
      }
      auto *target = m_plateList->plate(qBound(0, targetPlate, m_plateList->plateCount() - 1));
      if (target)
        target->addInstance(adjustedIndex(newIndex), 0);
    }

    // R-P1.C: the scoped-config stores are keyed by object index -- the
    // merged sources' entries die with them and the survivors shift exactly
    // like the plate membership above (same adjustedIndex semantics). The
    // new assembly starts fresh (no layer ranges / overrides), matching the
    // upstream fresh merged object.
    {
      QHash<int, QList<MockLayerRange>> shiftedRanges;
      for (auto it = m_mockLayerRanges.constBegin(); it != m_mockLayerRanges.constEnd(); ++it) {
        if (removedSet.contains(it.key()))
          continue;
        shiftedRanges[adjustedIndex(it.key())] = it.value();
      }
      m_mockLayerRanges = shiftedRanges;

      QHash<int, QHash<QString, QVariant>> shiftedOverrides;
      for (auto it = m_mockObjectOverrides.constBegin(); it != m_mockObjectOverrides.constEnd(); ++it) {
        if (removedSet.contains(it.key()))
          continue;
        shiftedOverrides[adjustedIndex(it.key())] = it.value();
      }
      m_mockObjectOverrides = shiftedOverrides;
    }

    syncTransformsFromModel();
    lastError_.clear();
    emit projectChanged();
    if (m_plateList)
      emit plateDataLoaded(m_plateList->plateCount());
    // Re-based merged-object index after the source deletions.
    return adjustedIndex(newIndex);
  }
  catch (const std::exception &ex)
  {
    lastError_ = tr("合并失败：%1").arg(QString::fromLatin1(ex.what()));
    return -1;
  }
}

bool ProjectService::mergeObjectVolumes(int objectIndex)
{
  if (objectIndex < 0 || objectIndex >= objectNames_.size())
  {
    lastError_ = tr("合并部件失败：对象索引无效");
    return false;
  }

  if (!model_ || size_t(objectIndex) >= model_->objects.size() || !model_->objects[size_t(objectIndex)])
  {
    lastError_ = tr("合并部件失败：模型对象无效");
    return false;
  }

  auto *obj = model_->objects[size_t(objectIndex)];
  if (obj->volumes.size() <= 1)
  {
    // Upstream ModelObject::merge() no-ops with a single volume
    // (Model.cpp:2012-2016); surface that honestly.
    lastError_ = tr("合并部件失败：对象只有一个部件");
    return false;
  }

  try
  {
    // P16.2: merge(false) — union all part meshes into one volume, per-part
    // configs are dropped by the upstream merge itself
    // (GUI_ObjectList.cpp:2792-2810 -> Model.cpp:2010-2028).
    obj->merge();
    obj->invalidate_bounding_box();
    syncTransformsFromModel();
    modelCount_ = objectNames_.size();
    lastError_.clear();
    emit projectChanged();
    return true;
  }
  catch (const std::exception &ex)
  {
    lastError_ = tr("合并部件失败：%1").arg(QString::fromLatin1(ex.what()));
    return false;
  }
}

bool ProjectService::duplicateInstanceAsObject(int objectIndex, int instanceIndex)
{
  if (objectIndex < 0 || objectIndex >= objectNames_.size())
  {
    lastError_ = tr("复制实例失败：对象索引无效");
    return false;
  }

  if (!model_ || size_t(objectIndex) >= model_->objects.size() || !model_->objects[size_t(objectIndex)])
  {
    lastError_ = tr("复制实例失败：模型对象无效");
    return false;
  }
  auto *srcObj = model_->objects[size_t(objectIndex)];
  if (instanceIndex < 0 || size_t(instanceIndex) >= srcObj->instances.size() || !srcObj->instances[size_t(instanceIndex)])
  {
    lastError_ = tr("复制实例失败：实例索引无效");
    return false;
  }

  try
  {
    auto *inst = srcObj->instances[size_t(instanceIndex)];
    auto *newObj = model_->add_object(*srcObj);
    newObj->name = srcObj->name + " instance";
    // Set the new object's single instance to the original instance's offset
    newObj->instances.clear();
    auto *newInst = newObj->add_instance(*inst);
    (void)newInst;

    lastError_.clear();
    emit projectChanged();
    return true;
  }
  catch (const std::exception &ex)
  {
    lastError_ = tr("复制实例失败：%1").arg(QString::fromLatin1(ex.what()));
    return false;
  }
}

QVariantList ProjectService::objectInstanceTransforms(int objectIndex) const
{
  QVariantList out;
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
    return out;
  for (const Slic3r::ModelInstance *instance : model_->objects[size_t(objectIndex)]->instances)
  {
    const Slic3r::Transform3d m = instance->get_transformation().get_matrix();
    QVariantList cells;
    cells.reserve(16);
    for (int r = 0; r < 4; ++r)
      for (int c = 0; c < 4; ++c)
        cells.append(m(r, c));
    out.append(QVariant(cells));
  }
  return out;
}

bool ProjectService::setObjectInstanceTransforms(int objectIndex, const QVariantList &transforms)
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size()
      || transforms.isEmpty())
    return false;
  if (!setObjectInstanceCount(objectIndex, int(transforms.size())))
    return false;
  Slic3r::ModelObject *object = model_->objects[size_t(objectIndex)];
  for (int i = 0; i < transforms.size() && size_t(i) < object->instances.size(); ++i)
  {
    const QVariantList cells = transforms.at(i).toList();
    if (cells.size() != 16)
      return false;
    Slic3r::Transform3d m = Slic3r::Transform3d::Identity();
    for (int r = 0; r < 4; ++r)
      for (int c = 0; c < 4; ++c)
        m(r, c) = cells.at(r * 4 + c).toDouble();
    object->instances[size_t(i)]->set_transformation(Slic3r::Geometry::Transformation(m));
  }
  object->invalidate_bounding_box();
  syncTransformsFromModel();
  emit projectChanged();
  return true;
}

bool ProjectService::setObjectInstanceCount(int objectIndex, int count)
{
  if (objectIndex < 0 || objectIndex >= objectNames_.size() || count < 1 || count > 1000) {
    lastError_ = tr("Invalid instance count target");
    return false;
  }

  if (!model_ || size_t(objectIndex) >= model_->objects.size() || !model_->objects[size_t(objectIndex)]) {
    lastError_ = tr("Invalid model object");
    return false;
  }

  Slic3r::ModelObject *object = model_->objects[size_t(objectIndex)];
  try {
    while (int(object->instances.size()) < count) {
      if (object->instances.empty())
        object->add_instance();
      else
        object->add_instance(*object->instances.front());
    }
    while (int(object->instances.size()) > count)
      object->delete_last_instance();

    if (m_plateList) {
      for (int plateIndex = 0; plateIndex < m_plateList->plateCount(); ++plateIndex) {
        OWzx::PartPlate *plate = m_plateList->plate(plateIndex);
        if (!plate)
          continue;
        QList<int> staleInstances;
        for (const auto &entry : plate->objToInstanceSet()) {
          if (entry.first == objectIndex && entry.second >= count)
            staleInstances.append(entry.second);
        }
        for (int instanceIndex : staleInstances)
          plate->removeInstance(objectIndex, instanceIndex);
      }
      const int targetPlate = plateIndexForObject(objectIndex);
      OWzx::PartPlate *plate = m_plateList->plate(targetPlate);
      if (plate) {
        for (int instanceIndex = 0; instanceIndex < count; ++instanceIndex)
          plate->addInstance(objectIndex, instanceIndex);
      }
    }
    lastError_.clear();
    emit projectChanged();
    if (m_plateList)
      emit plateDataLoaded(m_plateList->plateCount());
    return true;
  } catch (const std::exception &exception) {
    lastError_ = QString::fromLatin1(exception.what());
    return false;
  }
}

bool ProjectService::arrayObject(int objectIndex, int rows, int cols, float spacingX, float spacingY)
{
  // v5.11 gap-closure: rectangular array (对齐上游 instance-based array).
  // Generates rows*cols instances on a grid. The first instance keeps its
  // current offset (anchor); each subsequent instance gets a grid offset
  // (col*spacingX, row*spacingY) relative to the anchor.
  if (objectIndex < 0 || objectIndex >= objectNames_.size()
      || rows < 1 || cols < 1 || rows * cols > 1000) {
    lastError_ = tr("Invalid array parameters");
    return false;
  }
  if (!model_ || size_t(objectIndex) >= model_->objects.size()
      || !model_->objects[size_t(objectIndex)]) {
    lastError_ = tr("Invalid model object");
    return false;
  }
  Slic3r::ModelObject *object = model_->objects[size_t(objectIndex)];
  try {
    // Ensure at least one instance (the anchor).
    if (object->instances.empty())
      object->add_instance();
    const Slic3r::Vec3d anchorOffset = object->instances.front()->get_offset();
    const int target = rows * cols;
    // Grow instances to target count (cloning the anchor).
    while (int(object->instances.size()) < target)
      object->add_instance(*object->instances.front());
    // Trim excess.
    while (int(object->instances.size()) > target)
      object->delete_last_instance();
    // Assign grid offsets: row-major (row 0 = front of bed / +Y).
    for (int r = 0; r < rows; ++r) {
      for (int c = 0; c < cols; ++c) {
        const int idx = r * cols + c;
        if (idx < int(object->instances.size()) && object->instances[size_t(idx)]) {
          object->instances[size_t(idx)]->set_offset(
              anchorOffset + Slic3r::Vec3d(double(c) * spacingX, double(r) * spacingY, 0.0));
        }
      }
    }
    object->ensure_on_bed();
    if (m_plateList)
    {
      for (int pi = 0; pi < m_plateList->plateCount(); ++pi)
      {
        OWzx::PartPlate *plate = m_plateList->plate(pi);
        if (!plate)
          continue;
        bool ownsObject = false;
        std::vector<std::pair<int, int>> toErase;
        for (const auto &pair : plate->objToInstanceSet())
        {
          if (pair.first == objectIndex)
          {
            ownsObject = true;
            if (pair.second >= target)
              toErase.push_back(pair);
          }
        }
        for (const auto &pair : toErase)
          plate->removeInstance(pair.first, pair.second);
        if (ownsObject)
        {
          for (int ii = 0; ii < target; ++ii)
            plate->addInstance(objectIndex, ii);
        }
      }
    }
    lastError_.clear();
    emit projectChanged();
    if (m_plateList)
      emit plateDataLoaded(m_plateList->plateCount());
    return true;
  } catch (const std::exception &exception) {
    lastError_ = QString::fromLatin1(exception.what());
    return false;
  }
}

// ── S3 (2026-10-14): decomposed mesh production (the only path) ─────────────
// Blob v2 (magic 'MDS2'): meshData() bakes ONLY volume-local geometry
// (volMat applied, slic3r->GL AXES-ROT mapped, per-volume winding swap when
// det(volMat)<0) -- the instance matrix is NOT baked. The instance/world part
// of the retired world-bake's combined matrix travels through
// meshBatchInstanceTransforms() instead, so pure transform edits change only
// that small channel and the multi-megabyte blob (and the whole
// refreshMeshCacheAndFitHint whitelist) drops out of the transform path
// entirely. The legacy world-bake body was deleted after the S3 parallel
// double-run verified render parity (legacy env=0 vs decomposed env=1,
// tests/data/test_model.stl + multi_material_fixture.3mf, diff at
// run-to-run noise level); the hand-built legacy v1 blobs in tests/PerfBench
// still parse through the v1 reader in PrepareSceneData.
//
// Trailer: the WORLD bbox at production time (exact -- composed per vertex),
// so the format tail stays parse-compatible with v1 and the production-time
// fitHint numbers match the retired bake. The plate-normalization shift is
// derived from that box and FROZEN in m_instanceChannelPlateShift: the
// channel matrices apply it, later transform edits do not re-center the
// scene (upstream objects stay where placed).
QByteArray ProjectService::meshData() const
{
  // Blob v3 layout (indexed — the FIX-5M memory rewrite):
  // [int32 magic 0x3353444D ('MDS3')][int32 batchCount]
  // per batch: [int32 renderObjectId][int32 vertexCount][int32 indexCount]
  //            [float xyz * vertexCount]  (volume-LOCAL GL vertices,
  //                                        axes-rot mapped, volMat applied)
  //            [uint32 * indexCount]      (triangle corners into the batch's
  //                                        vertex range, indexCount % 3 == 0)
  // trailer:   [float * 6] world bbox at production (GL frame)
  //
  // v2 expanded every triangle into 3 soup vertices (36B/face). v3 keeps the
  // source's shared vertices: a 5M-face sphere costs ~90MB instead of 180MB
  // at the blob, and the downstream scene/pick vertex tables shrink ~6x
  // (2.5M unique vertices vs 15M corners). Consumers branch on the magic;
  // the v2 parser path stays for legacy synthetic test blobs.
  constexpr qint32 kMeshBlobMagicV3 = 0x3353444D; // 'MDS3' little-endian

  if (!model_ || model_->objects.empty())
    return {};

  try
  {
    struct VolumeJob
    {
      int32_t objectId;
      const ::indexed_triangle_set *its;
      const Slic3r::Transform3d *volMat;   // volume-local bake matrix
      Slic3r::Transform3d worldMat;        // instMat * volMat (slic3r frame) --
                                           // world-bbox only; see the bake pass
      Slic3r::Vec3d instTranslation;       // valid when instTranslateOnly
      bool instTranslateOnly;              // instMat is a pure translation:
                                           // world box = local box + t (O(1)
                                           // after the bake, no per-vertex
                                           // second mat-vec)
      bool localLeftHanded;                // det(volMat) < 0: winding swap at bake
      int32_t faceCount;
    };

    std::vector<VolumeJob> jobs;
    jobs.reserve(8);

    std::unordered_set<int32_t> usedObjectIds;
    usedObjectIds.reserve(model_->objects.size() * 2 + 1);

    auto makeStableObjectId = [&usedObjectIds](const Slic3r::ModelObject *obj,
                                               const Slic3r::ModelInstance *inst) -> int32_t
    {
      const auto objAddr = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(obj));
      const auto instAddr = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(inst));
      uint64_t mixed = objAddr ^ (instAddr + 0x9e3779b97f4a7c15ULL + (objAddr << 6) + (objAddr >> 2));

      int32_t id = int32_t(mixed & 0x7fffffffULL);
      if (id == 0)
        id = 1;

      while (usedObjectIds.find(id) != usedObjectIds.end())
        id = (id == std::numeric_limits<int32_t>::max()) ? 1 : (id + 1);

      usedObjectIds.insert(id);
      return id;
    };

    // PERF (meshdata): the conjGl conjugate (A * instMat * A^-1) moved into
    // the fused worldMat = instMat * volMat in the bake pass -- the axes map
    // cancelled out of the per-vertex world box entirely.
    for (const auto *obj : model_->objects)
    {
      if (!obj)
        continue;

      auto appendObjectByInstance = [&](const Slic3r::Transform3d &instMat,
                                        const Slic3r::ModelInstance *inst)
      {
        // Same one-batch-per-volume identity scheme as the legacy bake (Phase
        // 91 ASMEXPLODE-02 note there): siblings share the parent instance's
        // stable objectId, so selection/highlight/picking keys are unchanged.
        const int32_t instanceObjectId = makeStableObjectId(obj, inst);

        for (const auto *vol : obj->volumes)
        {
          if (!vol)
            continue;

          // Only the volume's own transform is baked; the instance matrix is
          // conjugated into the GL frame and handed to the transform channel.
          const Slic3r::Transform3d &volMat = vol->get_transformation().get_matrix();
          // PERF (meshdata): the world bbox needs A * instMat * volMat * v --
          // the conjugation cancels exactly (A is the +-1 permutation axes map,
          // so A^-1 * A == I in floating point), leaving the plain world-bake
          // product. One mat-vec per vertex for the box instead of two
          // (conjGl * (A * volMat * v)), which is what regressed meshdata_ms
          // +60% on the 400k stage-bench anchor.
          const Slic3r::Transform3d worldMat = instMat * volMat;
          // Pure-translation instances (plate placement, gizmo drags -- the
          // common case) keep the world box exact at O(1): world box =
          // local box shifted by the translation, tracked during the bake.
          const Slic3r::Vec3d instTranslation = instMat.translation();
          const bool instTranslateOnly =
              (instMat.matrix().block<3, 3>(0, 0) - Slic3r::Transform3d::Identity().linear())
                  .cwiseAbs().maxCoeff() < 1e-12;
          const bool localLeftHanded =
              volMat.matrix().block<3, 3>(0, 0).determinant() < 0.0;

          const auto &its = vol->mesh().its; // const ref — 零拷贝
          if (its.vertices.empty() || its.indices.empty())
            continue;

          const int vcount = int(its.vertices.size());
          int32_t validFaces = 0;
          for (const auto &face : its.indices)
          {
            const int idx0 = face(0);
            const int idx1 = face(1);
            const int idx2 = face(2);
            if (idx0 >= 0 && idx0 < vcount &&
                idx1 >= 0 && idx1 < vcount &&
                idx2 >= 0 && idx2 < vcount)
            {
              ++validFaces;
            }
          }
          if (validFaces == 0)
            continue;

          jobs.push_back(VolumeJob{instanceObjectId, &its, &volMat,
                                   worldMat, instTranslation,
                                   instTranslateOnly, localLeftHanded,
                                   validFaces});
        }
      };

      if (!obj->instances.empty())
      {
        for (const auto *inst : obj->instances)
        {
          if (!inst)
            continue;
          appendObjectByInstance(inst->get_transformation().get_matrix(), inst);
        }
      }
      else
      {
        appendObjectByInstance(Slic3r::Transform3d::Identity(), nullptr);
      }
    }

    if (jobs.empty())
    {
      m_instanceChannelShiftValid = false;
      return {};
    }

    if (jobs.size() > size_t(std::numeric_limits<int32_t>::max()))
    {
      qWarning("[ProjectService] meshData aborted: too many batches (%zu)", jobs.size());
      return {};
    }

    int32_t batchCount = static_cast<int32_t>(jobs.size());
    qsizetype totalBytes = static_cast<qsizetype>(2 * sizeof(int32_t)); // magic + batchCount
    for (const auto &job : jobs)
    {
      const qsizetype vertexBytes = static_cast<qsizetype>(job.its->vertices.size())
          * 3 * static_cast<qsizetype>(sizeof(float));
      const qsizetype indexBytes = static_cast<qsizetype>(job.faceCount) * 3
          * static_cast<qsizetype>(sizeof(uint32_t));
      const qsizetype perObjBytes = static_cast<qsizetype>(3 * sizeof(int32_t));
      if (vertexBytes < 0 || indexBytes < 0
          || perObjBytes > (std::numeric_limits<qsizetype>::max)() - totalBytes - vertexBytes - indexBytes)
      {
        qWarning("[ProjectService] meshData aborted: size overflow while packing batch header");
        return {};
      }
      totalBytes += perObjBytes + vertexBytes + indexBytes;
    }
    const qsizetype trailerBytes = static_cast<qsizetype>(6 * sizeof(float));
    if (trailerBytes > (std::numeric_limits<qsizetype>::max)() - totalBytes)
    {
      qWarning("[ProjectService] meshData aborted: size overflow while packing bbox");
      return {};
    }
    totalBytes += trailerBytes;

    if (totalBytes <= 0 || totalBytes > (std::numeric_limits<int>::max)())
    {
      qWarning("[ProjectService] meshData aborted: invalid total buffer size (%lld)", static_cast<long long>(totalBytes));
      return {};
    }

    QByteArray buf;
    buf.resize(static_cast<int>(totalBytes));
    char *p = buf.data();

    memcpy(p, &kMeshBlobMagicV3, sizeof(int32_t));
    p += sizeof(int32_t);
    memcpy(p, &batchCount, sizeof(int32_t));
    p += sizeof(int32_t);

    // Bake pass: volume-LOCAL GL vertices written once per source vertex
    // (shared vertices stay shared — the memory point of v3), indices carry
    // the triangles with invalid faces filtered and the left-handed winding
    // swap folded in. World bbox through the conjugated instance matrix
    // (unshifted — the shift is a pure translation applied to the finished
    // box below), exactly like the v2 bake.
    float bminX = 1e30f, bminY = 1e30f, bminZ = 1e30f;
    float bmaxX = -1e30f, bmaxY = -1e30f, bmaxZ = -1e30f;
    for (const auto &job : jobs)
    {
      const auto &its = *job.its;
      const int vcount = int(its.vertices.size());
      const int32_t vertexCount = int32_t(vcount);
      const int32_t indexCount = job.faceCount * 3;
      memcpy(p, &job.objectId, sizeof(int32_t));
      p += sizeof(int32_t);
      memcpy(p, &vertexCount, sizeof(int32_t));
      p += sizeof(int32_t);
      memcpy(p, &indexCount, sizeof(int32_t));
      p += sizeof(int32_t);

      float *outVerts = reinterpret_cast<float *>(p);
      p += static_cast<ptrdiff_t>(vcount) * 3 * static_cast<ptrdiff_t>(sizeof(float));
      uint32_t *outIndices = reinterpret_cast<uint32_t *>(p);
      p += static_cast<ptrdiff_t>(job.faceCount) * 3 * static_cast<ptrdiff_t>(sizeof(uint32_t));

      // Translate-only instance: exact world box from the slic3r-frame local
      // box + translation (two corner points, no per-vertex second transform).
      Slic3r::Vec3d lmin = Slic3r::Vec3d::Constant(std::numeric_limits<double>::max());
      Slic3r::Vec3d lmax = Slic3r::Vec3d::Constant(-std::numeric_limits<double>::max());

      for (int vi = 0; vi < vcount; ++vi)
      {
        const Slic3r::Vec3f &lv = its.vertices[vi];
        // Volume-local transform only (slic3r frame)...
        const Slic3r::Vec3d local = (*job.volMat) * Slic3r::Vec3d(
            (double)lv.x(), (double)lv.y(), (double)lv.z());
        // ...then the slic3r->GL AXES-ROT (same mapping as the legacy bake).
        outVerts[vi * 3 + 0] = (float)local.x();
        outVerts[vi * 3 + 1] = (float)local.z();
        outVerts[vi * 3 + 2] = -(float)local.y();

        if (job.instTranslateOnly)
        {
          lmin = lmin.cwiseMin(local);
          lmax = lmax.cwiseMax(local);
        }
        else
        {
          // Exact world box, fused form: world_gl = conjGl * g with
          // g = A * (volMat * v) and conjGl = A * instMat * A^-1 collapses
          // to A * (instMat * volMat * v) (A^-1 * A == I exactly for the
          // +-1 permutation axes map), so one double mat-vec on the raw
          // vertex plus the free component swap keeps the per-vertex box
          // cost at the retired v1 bake's level.
          const Slic3r::Vec3d world = job.worldMat * Slic3r::Vec3d(
              (double)lv.x(), (double)lv.y(), (double)lv.z());
          bminX = std::min(bminX, (float)world.x());
          bmaxX = std::max(bmaxX, (float)world.x());
          bminY = std::min(bminY, (float)world.z());
          bmaxY = std::max(bmaxY, (float)world.z());
          bminZ = std::min(bminZ, (float)-world.y());
          bmaxZ = std::max(bmaxZ, (float)-world.y());
        }
      }

      if (job.instTranslateOnly)
      {
        // A(x, y, z) = (x, z, -y) applied to (local + t); min/max commute
        // with the pure +-1 permutation, so the two shifted box corners
        // suffice and the box stays exact.
        const double wx0 = lmin.x() + job.instTranslation.x();
        const double wx1 = lmax.x() + job.instTranslation.x();
        const double wy0 = lmin.z() + job.instTranslation.z();
        const double wy1 = lmax.z() + job.instTranslation.z();
        const double wz0 = -(lmax.y() + job.instTranslation.y());
        const double wz1 = -(lmin.y() + job.instTranslation.y());
        bminX = std::min(bminX, (float)wx0);
        bmaxX = std::max(bmaxX, (float)wx1);
        bminY = std::min(bminY, (float)wy0);
        bmaxY = std::max(bmaxY, (float)wy1);
        bminZ = std::min(bminZ, (float)wz0);
        bmaxZ = std::max(bmaxZ, (float)wz1);
      }

      // Indices: filter invalid faces, swap winding for left-handed volume
      // transforms (v2 swapped the soup vertex ORDER; v3 swaps the corner
      // order of the emitted triple — same triangle orientation).
      uint32_t *out = outIndices;
      for (const auto &face : its.indices)
      {
        const int idx0 = face(0);
        const int idx1 = face(1);
        const int idx2 = face(2);
        if (idx0 < 0 || idx0 >= vcount ||
            idx1 < 0 || idx1 >= vcount ||
            idx2 < 0 || idx2 >= vcount)
        {
          continue;
        }
        if (job.localLeftHanded)
        {
          *out++ = uint32_t(idx0);
          *out++ = uint32_t(idx2);
          *out++ = uint32_t(idx1);
        }
        else
        {
          *out++ = uint32_t(idx0);
          *out++ = uint32_t(idx1);
          *out++ = uint32_t(idx2);
        }
      }
    }

    // Plate normalization (FB-R5-06): ONLY the lowest-Y-on-the-bed lift remains.
    // Instance offsets are absolute coordinates in the plate-grid world frame
    // (arrange / addFilesToPlate / movePlate / 3MF load all place objects at
    // their plate's grid slot, and the renderer draws plate N at
    // gridOffset(N) in that very frame), so X/Z must be an identity.
    // The legacy bake re-centred the UNION of all objects on the grid centre:
    // harmless while every object sat symmetrically around it, but it drew a
    // plate-2-only object in the gap between the plates (red "outside bed"
    // canvas, panel X=755 vs drawn ~495) and re-centred a lone object on
    // every re-production regardless of its real position.
    const float offsetX = 0.0f;
    const float offsetZ = 0.0f;
    const float offsetY = (bminY < 0.0f) ? (-bminY) : 0.0f;

    m_instanceChannelPlateShift = QVector3D(offsetX, offsetY, offsetZ);
    m_instanceChannelShiftValid = true;

    bminX += offsetX;
    bmaxX += offsetX;
    bminY += offsetY;
    bmaxY += offsetY;
    bminZ += offsetZ;
    bmaxZ += offsetZ;

    const float bbox[6] = {bminX, bminY, bminZ, bmaxX, bmaxY, bmaxZ};
    memcpy(p, bbox, 6 * sizeof(float));

    qInfo("[ProjectService] meshData: %d batches, plateShift=(%.1f, %.1f, %.1f), bbox=[%.1f..%.1f, %.1f..%.1f, %.1f..%.1f]",
          batchCount, offsetX, offsetY, offsetZ,
          bminX, bmaxX, bminY, bmaxY, bminZ, bmaxZ);
    return buf;
  }
  catch (const std::exception &ex)
  {
    qWarning("[ProjectService] meshData exception: %s", ex.what());
    return {};
  }
  catch (...)
  {
    qWarning("[ProjectService] meshData exception: unknown");
    return {};
  }
}

std::shared_ptr<OWzx::SceneSnapshot> ProjectService::buildSceneSnapshot() const
{
  auto snapshot = std::make_shared<OWzx::SceneSnapshot>();
  if (!model_ || model_->objects.empty())
  {
    m_instanceChannelShiftValid = false;
    m_meshBufferPool.clear();
    return snapshot;
  }

  try
  {
    struct PendingBatch
    {
      int renderObjectId = -1;
      int sourceObjectIndex = -1;
      int volumeIndex = -1;
      int instanceIndex = -1;
      int volumeType = 0;
      int extruderId = 0;
      bool printable = true;
      Slic3r::Transform3d instMat = Slic3r::Transform3d::Identity();
      std::shared_ptr<const OWzx::MeshChunk> chunk;
    };

    std::vector<PendingBatch> pending;
    pending.reserve(model_->objects.size() * 2 + 1);
    QSet<quint64> liveVolumeIds;

    std::unordered_set<int32_t> usedObjectIds;
    usedObjectIds.reserve(model_->objects.size() * 2 + 1);
    auto makeStableObjectId = [&usedObjectIds](const Slic3r::ModelObject *obj,
                                               const Slic3r::ModelInstance *inst) -> int32_t
    {
      const auto objAddr = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(obj));
      const auto instAddr = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(inst));
      uint64_t mixed = objAddr ^ (instAddr + 0x9e3779b97f4a7c15ULL + (objAddr << 6) + (objAddr >> 2));
      int32_t id = int32_t(mixed & 0x7fffffffULL);
      if (id == 0)
        id = 1;
      while (usedObjectIds.find(id) != usedObjectIds.end())
        id = (id == std::numeric_limits<int32_t>::max()) ? 1 : (id + 1);
      usedObjectIds.insert(id);
      return id;
    };

    // Per-volume chunk cache for this walk so multi-instance objects resolve
    // each volume chunk once and reuse it in O(1) across instances.
    QHash<const Slic3r::ModelVolume *, std::shared_ptr<const OWzx::MeshChunk>> volumeChunks;

    float bminX = 1e30f, bminY = 1e30f, bminZ = 1e30f;
    float bmaxX = -1e30f, bmaxY = -1e30f, bmaxZ = -1e30f;
    bool hasAnyVertex = false;

    for (int objectIndex = 0; objectIndex < int(model_->objects.size()); ++objectIndex)
    {
      const Slic3r::ModelObject *obj = model_->objects[size_t(objectIndex)];
      if (!obj)
        continue;

      const int instanceCount = obj->instances.empty() ? 1 : int(obj->instances.size());
      for (int instanceIndex = 0; instanceIndex < instanceCount; ++instanceIndex)
      {
        const Slic3r::ModelInstance *inst = nullptr;
        Slic3r::Transform3d instMat = Slic3r::Transform3d::Identity();
        bool printable = true;
        if (!obj->instances.empty())
        {
          inst = obj->instances[size_t(instanceIndex)];
          if (!inst)
            continue;
          instMat = inst->get_transformation().get_matrix();
          printable = inst->printable;
        }

        const int32_t instanceObjectId = makeStableObjectId(obj, inst);
        const bool instTranslateOnly =
            (instMat.matrix().block<3, 3>(0, 0) - Slic3r::Transform3d::Identity().linear())
                .cwiseAbs().maxCoeff() < 1e-12;
        const QMatrix4x4 unshiftedWorld =
            glWorldInstanceMatrix(instMat, QVector3D(0.0f, 0.0f, 0.0f));

        for (int volumeIndex = 0; volumeIndex < int(obj->volumes.size()); ++volumeIndex)
        {
          const Slic3r::ModelVolume *vol = obj->volumes[size_t(volumeIndex)];
          if (!vol)
            continue;

          std::shared_ptr<const OWzx::MeshChunk> chunk;
          const auto localIt = volumeChunks.constFind(vol);
          if (localIt != volumeChunks.constEnd())
          {
            chunk = localIt.value();
          }
          else
          {
            const auto &its = vol->mesh().its;
            if (its.vertices.empty() || its.indices.empty())
            {
              volumeChunks.insert(vol, {});
              continue;
            }
            const quint64 volId = quint64(vol->id().id);
            const void *meshPtr = vol->mesh_ptr().get();
            const Slic3r::Transform3d &volMat = vol->get_transformation().get_matrix();
            std::array<double, 16> volMatArr{};
            const double *matData = volMat.matrix().data();
            for (size_t k = 0; k < 16; ++k)
              volMatArr[k] = matData[k];

            chunk = m_meshBufferPool.findReusable(volId, meshPtr, volMatArr);
            if (!chunk)
            {
              const int vcount = int(its.vertices.size());
              const bool localLeftHanded =
                  volMat.matrix().block<3, 3>(0, 0).determinant() < 0.0;

              std::vector<quint32> indices;
              indices.reserve(its.indices.size() * 3);
              for (const auto &face : its.indices)
              {
                const int idx0 = face(0);
                const int idx1 = face(1);
                const int idx2 = face(2);
                if (idx0 < 0 || idx0 >= vcount || idx1 < 0 || idx1 >= vcount || idx2 < 0 || idx2 >= vcount)
                  continue;
                if (localLeftHanded)
                {
                  indices.push_back(quint32(idx0));
                  indices.push_back(quint32(idx2));
                  indices.push_back(quint32(idx1));
                }
                else
                {
                  indices.push_back(quint32(idx0));
                  indices.push_back(quint32(idx1));
                  indices.push_back(quint32(idx2));
                }
              }

              if (!indices.empty())
              {
                std::vector<float> positions(size_t(vcount) * 3);
                PrepareSceneData::ModelBounds localBounds{};
                bool localBoundsInit = false;
                for (int vi = 0; vi < vcount; ++vi)
                {
                  const Slic3r::Vec3f &lv = its.vertices[size_t(vi)];
                  const Slic3r::Vec3d local = volMat * Slic3r::Vec3d(
                      double(lv.x()), double(lv.y()), double(lv.z()));
                  const float gx = float(local.x());
                  const float gy = float(local.z());
                  const float gz = -float(local.y());
                  positions[size_t(vi) * 3 + 0] = gx;
                  positions[size_t(vi) * 3 + 1] = gy;
                  positions[size_t(vi) * 3 + 2] = gz;
                  if (!localBoundsInit)
                  {
                    localBounds = PrepareSceneData::ModelBounds{gx, gy, gz, gx, gy, gz};
                    localBoundsInit = true;
                  }
                  else
                  {
                    localBounds.minX = std::min(localBounds.minX, gx);
                    localBounds.minY = std::min(localBounds.minY, gy);
                    localBounds.minZ = std::min(localBounds.minZ, gz);
                    localBounds.maxX = std::max(localBounds.maxX, gx);
                    localBounds.maxY = std::max(localBounds.maxY, gy);
                    localBounds.maxZ = std::max(localBounds.maxZ, gz);
                  }
                }
                const bool watertight =
                    (vol->mesh().stats().open_edges == 0
                     && vol->mesh().stats().volume > 0.0f);
                chunk = OWzx::MeshChunk::create(
                    volId, meshPtr, volMatArr, localLeftHanded,
                    std::move(positions), std::move(indices), localBounds,
                    watertight);
                m_meshBufferPool.store(chunk);
              }
            }
            if (chunk && chunk->volumeId != 0)
              liveVolumeIds.insert(chunk->volumeId);
            volumeChunks.insert(vol, chunk);
          }

          if (!chunk || chunk->isEmpty())
            continue;

          if (instTranslateOnly)
          {
            const float tx = unshiftedWorld.constData()[12];
            const float ty = unshiftedWorld.constData()[13];
            const float tz = unshiftedWorld.constData()[14];
            bminX = std::min(bminX, chunk->localBounds.minX + tx);
            bmaxX = std::max(bmaxX, chunk->localBounds.maxX + tx);
            bminY = std::min(bminY, chunk->localBounds.minY + ty);
            bmaxY = std::max(bmaxY, chunk->localBounds.maxY + ty);
            bminZ = std::min(bminZ, chunk->localBounds.minZ + tz);
            bmaxZ = std::max(bmaxZ, chunk->localBounds.maxZ + tz);
            hasAnyVertex = true;
          }
          else
          {
            const float *pos = chunk->positions.data();
            const int vcount = chunk->vertexCount();
            for (int vi = 0; vi < vcount; ++vi)
            {
              const QVector3D w = unshiftedWorld.map(QVector3D(
                  pos[size_t(vi) * 3 + 0],
                  pos[size_t(vi) * 3 + 1],
                  pos[size_t(vi) * 3 + 2]));
              bminX = std::min(bminX, w.x());
              bmaxX = std::max(bmaxX, w.x());
              bminY = std::min(bminY, w.y());
              bmaxY = std::max(bmaxY, w.y());
              bminZ = std::min(bminZ, w.z());
              bmaxZ = std::max(bmaxZ, w.z());
              hasAnyVertex = true;
            }
          }

          PendingBatch pb;
          pb.renderObjectId = instanceObjectId;
          pb.sourceObjectIndex = objectIndex;
          pb.volumeIndex = volumeIndex;
          pb.instanceIndex = instanceIndex;
          pb.volumeType = int(vol->type());
          pb.extruderId = vol->extruder_id();
          pb.printable = printable;
          pb.instMat = instMat;
          pb.chunk = chunk;
          pending.push_back(std::move(pb));
        }
      }
    }

    m_meshBufferPool.pruneExcept(liveVolumeIds);

    if (pending.empty() || !hasAnyVertex)
    {
      m_instanceChannelShiftValid = false;
      return snapshot;
    }

    const float offsetY = (bminY < 0.0f) ? (-bminY) : 0.0f;
    const QVector3D shift(0.0f, offsetY, 0.0f);
    m_instanceChannelPlateShift = shift;
    m_instanceChannelShiftValid = true;

    snapshot->plateShift = shift;
    snapshot->worldBounds = PrepareSceneData::ModelBounds{
        bminX, bminY + offsetY, bminZ,
        bmaxX, bmaxY + offsetY, bmaxZ};
    snapshot->hasWorldBounds = true;
    snapshot->batches.reserve(int(pending.size()));

    for (int i = 0; i < int(pending.size()); ++i)
    {
      const PendingBatch &pb = pending[size_t(i)];
      OWzx::SceneBatchSnapshot batch;
      batch.renderObjectId = pb.renderObjectId;
      batch.sourceObjectIndex = pb.sourceObjectIndex;
      batch.volumeIndex = pb.volumeIndex;
      batch.instanceIndex = pb.instanceIndex;
      batch.volumeType = pb.volumeType;
      batch.extruderId = pb.extruderId;
      batch.printable = pb.printable;
      batch.blobIndex = i;
      batch.worldTransform = glWorldInstanceMatrix(pb.instMat, shift);
      batch.worldBounds = OWzx::SceneSnapshot::transformBounds(
          pb.chunk->localBounds, batch.worldTransform);
      batch.chunk = pb.chunk;
      snapshot->batches.append(std::move(batch));
    }

    return snapshot;
  }
  catch (const std::exception &ex)
  {
    qWarning("[ProjectService] buildSceneSnapshot exception: %s", ex.what());
    return snapshot;
  }
  catch (...)
  {
    qWarning("[ProjectService] buildSceneSnapshot exception: unknown");
    return snapshot;
  }
}

QList<QMatrix4x4> ProjectService::meshBatchInstanceTransforms() const
{
  QList<QMatrix4x4> transforms;
  if (!model_)
    return transforms;
  // The plate shift is frozen by the last decomposed production so the
  // channel pairs with the resident blob. Before the first production the
  // resident blob is empty anyway, so a zero shift cannot misplace anything
  // that renders.
  const QVector3D shift = m_instanceChannelShiftValid ? m_instanceChannelPlateShift
                                                      : QVector3D(0.0f, 0.0f, 0.0f);
  // Same walk and order as the meshData() production (collectMeshBatchIdentities:
  // object -> instance -> volume, renderable volumes only), so batch i of the
  // blob pairs with entry i here. LIVE instance matrices: transform edits are
  // visible on the next channel read without any mesh re-production.
  for (int objectIndex = 0; objectIndex < int(model_->objects.size()); ++objectIndex)
  {
    const Slic3r::ModelObject *object = model_->objects[size_t(objectIndex)];
    if (!object)
      continue;
    const int instanceCount = object->instances.empty() ? 1 : int(object->instances.size());
    for (int instanceIndex = 0; instanceIndex < instanceCount; ++instanceIndex)
    {
      Slic3r::Transform3d instMat = Slic3r::Transform3d::Identity();
      if (!object->instances.empty())
      {
        const Slic3r::ModelInstance *inst = object->instances[size_t(instanceIndex)];
        if (!inst)
          continue;
        instMat = inst->get_transformation().get_matrix();
      }
      for (int volumeIndex = 0; volumeIndex < int(object->volumes.size()); ++volumeIndex)
      {
        if (hasRenderableTriangle(object->volumes[size_t(volumeIndex)]))
          transforms.append(glWorldInstanceMatrix(instMat, shift));
      }
    }
  }
  return transforms;
}
