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
#include "core/rendering/SceneRenderStore.h"
#include "core/services/StepMeshPrompt.h"
#include "core/services/DynamicEnumCandidates.h"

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

bool ProjectService::objectPrintable(int index) const
{
  if (index < 0 || index >= objectPrintableStates_.size())
    return false;
  return objectPrintableStates_[index];
}

bool ProjectService::setObjectPrintable(int index, bool printable)
{
  if (loading_)
  {
    lastError_ = tr("加载中，无法更新对象打印状态");
    emit projectChanged();
    return false;
  }

  if (index < 0 || index >= objectPrintableStates_.size())
  {
    lastError_ = tr("更新失败：对象索引无效");
    emit projectChanged();
    return false;
  }

  if (!model_ || size_t(index) >= model_->objects.size() || !model_->objects[size_t(index)])
  {
    lastError_ = tr("更新失败：模型对象无效");
    emit projectChanged();
    return false;
  }

  auto *obj = model_->objects[size_t(index)];
  for (auto *inst : obj->instances)
  {
    if (inst)
      inst->printable = printable;
  }

  objectPrintableStates_[index] = printable;
  // R-P0.5: keep the visibility mirror in lockstep (both mirrors describe the
  // same ModelInstance::printable flag -- see setObjectVisible).
  if (index < objectVisibleStates_.size())
    objectVisibleStates_[index] = printable;
  lastError_.clear();
  emit projectChanged();
  return true;
}

bool ProjectService::instancePrintable(int objectIndex, int instanceIndex) const
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size() ||
      !model_->objects[size_t(objectIndex)])
    return false;
  const auto *obj = model_->objects[size_t(objectIndex)];
  if (instanceIndex < 0 || size_t(instanceIndex) >= obj->instances.size() || !obj->instances[size_t(instanceIndex)])
    return false;
  return obj->instances[size_t(instanceIndex)]->printable;
}

bool ProjectService::setInstancePrintable(int objectIndex, int instanceIndex, bool printable)
{
  if (loading_)
    return false;

  // P16.11: single ModelInstance::printable write — the itInstance row toggle
  // (upstream ObjectList::toggle_printable_state instance branch,
  // GUI_ObjectList.cpp:5843-5846).
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size() ||
      !model_->objects[size_t(objectIndex)])
  {
    lastError_ = tr("更新失败：模型对象无效");
    return false;
  }
  auto *obj = model_->objects[size_t(objectIndex)];
  if (instanceIndex < 0 || size_t(instanceIndex) >= obj->instances.size() || !obj->instances[size_t(instanceIndex)])
  {
    lastError_ = tr("更新失败：实例索引无效");
    return false;
  }
  obj->instances[size_t(instanceIndex)]->printable = printable;
  if (instanceIndex == 0)
  {
    // Keep the object-level mirror authoritative for instance 0 so existing
    // objectPrintable() consumers agree with the first instance.
    if (objectIndex < objectPrintableStates_.size())
      objectPrintableStates_[objectIndex] = printable;
    // R-P0.5: visibility mirror describes the same flag -- sync it too.
    if (objectIndex < objectVisibleStates_.size())
      objectVisibleStates_[objectIndex] = printable;
  }
  lastError_.clear();
  emit projectChanged();
  return true;
}

QVector3D ProjectService::objectMirror(int index) const
{
  if (model_ && index >= 0 && size_t(index) < model_->objects.size() &&
      model_->objects[size_t(index)] && !model_->objects[size_t(index)]->instances.empty())
  {
    const auto *inst = model_->objects[size_t(index)]->instances.front();
    if (inst)
      return QVector3D(static_cast<float>(inst->get_mirror(Slic3r::X)),
                       static_cast<float>(inst->get_mirror(Slic3r::Y)),
                       static_cast<float>(inst->get_mirror(Slic3r::Z)));
  }
  return QVector3D(1, 1, 1);
}

bool ProjectService::setObjectMirror(int index, float x, float y, float z)
{
  if (index < 0 || index >= objectNames_.size())
    return false;
  if (model_ && size_t(index) < model_->objects.size() &&
      model_->objects[size_t(index)] && !model_->objects[size_t(index)]->instances.empty())
  {
    auto *inst = model_->objects[size_t(index)]->instances.front();
    if (inst)
      inst->set_mirror(Slic3r::Vec3d(x, y, z));
  }
  emit projectChanged();
  return true;
}

std::array<double, 16> ProjectService::objectInstanceMatrix(int index) const
{
  std::array<double, 16> out{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
  if (model_ && index >= 0 && size_t(index) < model_->objects.size() &&
      model_->objects[size_t(index)] && !model_->objects[size_t(index)]->instances.empty())
  {
    if (const auto *inst = model_->objects[size_t(index)]->instances.front())
    {
      const Slic3r::Transform3d &m = inst->get_transformation().get_matrix();
      for (int row = 0; row < 4; ++row)
        for (int col = 0; col < 4; ++col)
          out[size_t(row * 4 + col)] = m.matrix()(row, col);
    }
  }
  return out;
}

bool ProjectService::setObjectInstanceMatrix(int index, const std::array<double, 16> &matrix)
{
  if (index < 0 || index >= objectNames_.size())
    return false;
  if (model_ && size_t(index) < model_->objects.size() &&
      model_->objects[size_t(index)] && !model_->objects[size_t(index)]->instances.empty())
  {
    if (auto *inst = model_->objects[size_t(index)]->instances.front())
    {
      Slic3r::Transform3d m = Slic3r::Transform3d::Identity();
      for (int row = 0; row < 4; ++row)
        for (int col = 0; col < 4; ++col)
          m.matrix()(row, col) = matrix[size_t(row * 4 + col)];
      inst->set_transformation(Slic3r::Geometry::Transformation(m));
    }
  }
  emit projectChanged();
  return true;
}

std::array<double, 16> ProjectService::objectInstanceMatrixAt(int objectIndex, int instanceIndex) const
{
  std::array<double, 16> out{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
  if (model_ && objectIndex >= 0 && size_t(objectIndex) < model_->objects.size()
      && model_->objects[size_t(objectIndex)] && instanceIndex >= 0
      && size_t(instanceIndex) < model_->objects[size_t(objectIndex)]->instances.size())
  {
    if (const auto *inst = model_->objects[size_t(objectIndex)]->instances[size_t(instanceIndex)])
    {
      const Slic3r::Transform3d &m = inst->get_transformation().get_matrix();
      for (int row = 0; row < 4; ++row)
        for (int col = 0; col < 4; ++col)
          out[size_t(row * 4 + col)] = m.matrix()(row, col);
    }
  }
  return out;
}

bool ProjectService::setObjectInstanceMatrixAt(int objectIndex, int instanceIndex,
                                               const std::array<double, 16> &matrix)
{
  if (objectIndex < 0 || objectIndex >= objectNames_.size() || instanceIndex < 0)
    return false;
  if (model_ && size_t(objectIndex) < model_->objects.size()
      && model_->objects[size_t(objectIndex)]
      && size_t(instanceIndex) < model_->objects[size_t(objectIndex)]->instances.size())
  {
    if (auto *inst = model_->objects[size_t(objectIndex)]->instances[size_t(instanceIndex)])
    {
      Slic3r::Transform3d m = Slic3r::Transform3d::Identity();
      for (int row = 0; row < 4; ++row)
        for (int col = 0; col < 4; ++col)
          m.matrix()(row, col) = matrix[size_t(row * 4 + col)];
      inst->set_transformation(Slic3r::Geometry::Transformation(m));
    }
  }
  emit projectChanged();
  return true;
}

bool ProjectService::objectVisible(int index) const
{
  if (index < 0 || index >= objectVisibleStates_.size())
    return true;
  return objectVisibleStates_[index];
}

bool ProjectService::setObjectVisible(int index, bool visible)
{
  // R-P0.5: in the locked upstream snapshot there is ONE object-level flag,
  // ModelInstance::printable -- the object-list "eye" IS the printable
  // indicator (GUI_ObjectList.cpp:5833-5853 toggle_instance_printable), and
  // unprintable instances are excluded from Print::apply. There is no
  // render-only ModelVolume::visible in this tree, so visibility must route
  // through the SAME write path as printable. Previously this wrote
  // inst->printable directly while updating only objectVisibleStates_, so the
  // printable mirror (object list eye column, P16.6 actions) silently drifted
  // out of sync with the engine flag.
  return setObjectPrintable(index, visible);
}

int ProjectService::objectVolumeCount(int index) const
{
  if (!model_ || index < 0 || size_t(index) >= model_->objects.size() || !model_->objects[size_t(index)])
    return 0;
  return int(model_->objects[size_t(index)]->volumes.size());
}

int ProjectService::objectInstanceCount(int index) const
{
  if (!model_ || index < 0 || size_t(index) >= model_->objects.size() || !model_->objects[size_t(index)])
    return 0;
  return int(model_->objects[size_t(index)]->instances.size());
}

int ProjectService::addObjectInstance(int objectIndex)
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size()
      || !model_->objects[size_t(objectIndex)]
      || model_->objects[size_t(objectIndex)]->instances.empty())
    return -1;
  Slic3r::ModelObject *obj = model_->objects[size_t(objectIndex)];
  Slic3r::ModelInstance *added = obj->add_instance(*obj->instances.front());
  if (!added)
    return -1;
  emit projectChanged();
  return int(obj->instances.size()) - 1;
}

bool ProjectService::removeObjectInstanceAt(int objectIndex, int instanceIndex)
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size()
      || !model_->objects[size_t(objectIndex)])
    return false;
  Slic3r::ModelObject *obj = model_->objects[size_t(objectIndex)];
  if (instanceIndex < 0 || size_t(instanceIndex) >= obj->instances.size()
      || obj->instances.size() <= 1)
    return false;
  obj->delete_instance(size_t(instanceIndex));
  emit projectChanged();
  return true;
}

QString ProjectService::objectVolumeName(int objectIndex, int volumeIndex) const
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
    return {};

  const auto *obj = model_->objects[size_t(objectIndex)];
  if (!obj || volumeIndex < 0 || size_t(volumeIndex) >= obj->volumes.size() || !obj->volumes[size_t(volumeIndex)])
    return {};

  const auto *volume = obj->volumes[size_t(volumeIndex)];
  if (!volume->name.empty())
    return QString::fromStdString(volume->name);
  return tr("体积 %1").arg(volumeIndex + 1);
}

static QString projectVolumeTypeLabel(ProjectVolumeType type)
{
  switch (type) {
  case ProjectVolumeType::ModelPart:         return QObject::tr("模型部件");
  case ProjectVolumeType::NegativeVolume:    return QObject::tr("负体积");
  case ProjectVolumeType::ParameterModifier: return QObject::tr("参数修改器");
  case ProjectVolumeType::SupportBlocker:    return QObject::tr("支撑屏蔽");
  case ProjectVolumeType::SupportEnforcer:   return QObject::tr("支撑增强");
  // v2.5.3 Precise Seam (upstream menu labels, GUI_Factories.cpp:1528-1533).
  case ProjectVolumeType::PreciseSeamCenter:  return QObject::tr("精确接缝-中心");
  case ProjectVolumeType::PreciseSeamLeft:    return QObject::tr("精确接缝-左");
  case ProjectVolumeType::PreciseSeamRight:   return QObject::tr("精确接缝-右");
  case ProjectVolumeType::PreciseSeamEnforced: return QObject::tr("精确接缝-强制");
  case ProjectVolumeType::PreciseSeamBlocked: return QObject::tr("精确接缝-屏蔽");
  case ProjectVolumeType::PreciseSeamNeutral: return QObject::tr("精确接缝-中性");
  case ProjectVolumeType::TextEmboss:        return QObject::tr("文字浮雕");
  case ProjectVolumeType::SvgEmboss:         return QObject::tr("SVG浮雕");
  }
  return QObject::tr("体积");
}

QString ProjectService::objectVolumeTypeLabel(int objectIndex, int volumeIndex) const
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
    return {};

  const auto *obj = model_->objects[size_t(objectIndex)];
  if (!obj || volumeIndex < 0 || size_t(volumeIndex) >= obj->volumes.size())
    return {};

  const auto *vol = obj->volumes[size_t(volumeIndex)];
  if (vol && vol->is_model_part()) {
    if (vol->text_configuration.has_value())
      return projectVolumeTypeLabel(ProjectVolumeType::TextEmboss);
    if (vol->is_svg())
      return projectVolumeTypeLabel(ProjectVolumeType::SvgEmboss);
  }
  return volumeTypeToLabel(vol);
}

int ProjectService::objectVolumeType(int objectIndex, int volumeIndex) const
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
    return 0;
  const auto *obj = model_->objects[size_t(objectIndex)];
  if (!obj || volumeIndex < 0 || size_t(volumeIndex) >= obj->volumes.size())
    return 0;
  const auto *vol = obj->volumes[size_t(volumeIndex)];
  if (!vol) return 0;
  if (vol->is_model_part()) {
    if (vol->text_configuration.has_value())
      return static_cast<int>(ProjectVolumeType::TextEmboss);
    if (vol->is_svg())
      return static_cast<int>(ProjectVolumeType::SvgEmboss);
    return static_cast<int>(ProjectVolumeType::ModelPart);
  }
  if (vol->is_negative_volume())  return static_cast<int>(ProjectVolumeType::NegativeVolume);
  if (vol->is_modifier())         return static_cast<int>(ProjectVolumeType::ParameterModifier);
  if (vol->is_support_blocker())  return static_cast<int>(ProjectVolumeType::SupportBlocker);
  if (vol->is_support_enforcer()) return static_cast<int>(ProjectVolumeType::SupportEnforcer);
  // v2.5.3 Precise Seam subtypes ride their raw engine enum ints (5..10).
  if (vol->is_precise_seam())     return int(vol->type());
  return static_cast<int>(ProjectVolumeType::ModelPart);
}

// ── P16.9: Flush Options (对齐上游 append_menu_items_flush_options) ────────
// Upstream keys come from FREQ_SETTINGS_BUNDLE_FFF["Flush options"]
// (GUI_Factories.cpp:69): flush_into_infill / flush_into_objects /
// flush_into_support, stored on the OBJECT config. Reads fall back to the
// global print preset upstream; the Qt6 per-plate DynamicPrintConfig is the
// matching scope (ProjectService D-04).

static const char *kFlushOptionKeys[] = {
    "flush_into_infill", "flush_into_objects", "flush_into_support"};

bool ProjectService::objectFlushOption(int objectIndex, int optionIndex) const
{
  if (optionIndex < 0 || optionIndex > 2)
    return false;
  const QString key = QString::fromLatin1(kFlushOptionKeys[optionIndex]);
  const int plateIndex = plateIndexForObject(objectIndex);
  const QVariant fallback = plateScopedOptionValue(plateIndex, key, QVariant(false));
  return scopedOptionValue(objectIndex, -1, key, fallback).toBool();
}

bool ProjectService::setObjectFlushOption(int objectIndex, int optionIndex, bool value)
{
  if (optionIndex < 0 || optionIndex > 2)
  {
    lastError_ = tr("Flush Options：选项索引无效");
    return false;
  }
  // Upstream writes the flipped bool onto the object config
  // (GUI_Factories.cpp:966-975) — setScopedOptionValue(-1) targets the object.
  return setScopedOptionValue(objectIndex, -1,
                              QString::fromLatin1(kFlushOptionKeys[optionIndex]), value);
}

// ── P16.9: Invalidate cut info (对齐上游 has_selected_cut_object /
// invalidate_cut_info_for_selection, GUI_ObjectList.cpp:3033-3076) ──

bool ProjectService::objectHasCutInfo(int objectIndex) const
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size() ||
      !model_->objects[size_t(objectIndex)])
    return false;
  return model_->objects[size_t(objectIndex)]->is_cut();
}

bool ProjectService::invalidateCutInfo(int objectIndex)
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size() ||
      !model_->objects[size_t(objectIndex)])
  {
    lastError_ = tr("失效切割信息失败：对象索引无效");
    return false;
  }
  auto *initObj = model_->objects[size_t(objectIndex)];
  if (!initObj->is_cut())
    return false;
  // Invalidate cut info for every object sharing the cut id
  // (upstream invalidate_cut_info_for_object, GUI_ObjectList.cpp:3061-3076).
  // CutObjectBase::is_equal is a non-const member (ObjectID.hpp:178).
  Slic3r::CutObjectBase cutId = initObj->cut_id;
  bool anyInvalidated = false;
  for (auto *obj : model_->objects)
  {
    if (obj && obj->cut_id.is_equal(cutId))
    {
      obj->invalidate_cut();
      anyInvalidated = true;
    }
  }
  if (anyInvalidated)
  {
    lastError_.clear();
    emit projectChanged();
  }
  return anyInvalidated;
}

struct ProjectService::FilamentSlotRemap
{
  struct Assignment {
    size_t object;
    int volume;
    std::optional<Slic3r::t_layer_height_range> range;
    const char *key;
    int before;
    int after;
  };
  struct Paint {
    size_t object;
    size_t volume;
    Slic3r::TriangleSelector::TriangleSplittingData before;
    Slic3r::TriangleSelector::TriangleSplittingData after;
  };
  struct PlateState {
    int plateIndex;
    std::vector<int> filamentMaps;
    std::vector<int> filamentNozzleMap;
    std::vector<int> filamentVolumeMap;
    std::vector<int> firstLayerSeqOrder;
    std::vector<OWzx::LayerSeqEntry> otherLayersSeqEntries;
    std::vector<std::pair<const char *, int>> selectors;
  };
  OWzx::FilamentSlotEdit edit;
  std::vector<PlateState> plates;
  std::map<int, Slic3r::CustomGCode::Info> customGcodes;
  std::vector<Assignment> assignments;
  std::vector<Paint> paintedVolumes;
};

std::shared_ptr<const ProjectService::FilamentSlotRemap>
ProjectService::prepareFilamentSlotRemap(const OWzx::FilamentSlotEdit &edit) const
{
  using Edit = OWzx::FilamentSlotEdit;
  if (loading_ || edit.slot < 0 || edit.slot == edit.mergeTarget)
    return {};

  if (edit.kind == Edit::Insert
      && (edit.insertCount < 1 || edit.slot > edit.previousCount
          || edit.previousCount > int(MAXIMUM_EXTRUDER_NUMBER) - edit.insertCount))
    return {};
  auto changes = std::make_shared<FilamentSlotRemap>();
  changes->edit = edit;
  if (edit.kind == Edit::Update)
    return changes;
  if (m_plateList)
  {
    for (int pi = 0; pi < m_plateList->plateCount(); ++pi)
    {
      const OWzx::PartPlate *p = m_plateList->plate(pi);
      if (!p)
        continue;
      changes->plates.push_back({pi, p->filamentMaps(), p->filamentNozzleMap(),
                                 p->filamentVolumeMap(), p->firstLayerSeqOrder(),
                                 p->otherLayersSeqEntries(), {}});
      for (const auto &binding : DynamicEnumCandidates::bindings())
      {
        if (binding.source != DynamicEnumCandidates::Source::FilamentSlots
            && binding.source != DynamicEnumCandidates::Source::PhysicalFilamentSlots)
          continue;
        if (const auto *opt = p->config().option<Slic3r::ConfigOptionInt>(binding.key))
          if (edit.remapId(opt->value, -1) != opt->value)
            changes->plates.back().selectors.emplace_back(binding.key, opt->value);
      }
    }
  }
  // Appending a slot grows active maps but moves no pre-existing IDs.
  if (!model_ || (edit.kind == Edit::Insert && edit.slot == edit.previousCount))
    return changes;
  changes->customGcodes = model_->plates_custom_gcodes;

  for (size_t oi = 0; oi < model_->objects.size(); ++oi)
  {
    const auto *object = model_->objects[oi];
    const auto recordAssignments = [&](const Slic3r::ModelConfig &config, int volume,
                                       std::optional<Slic3r::t_layer_height_range> range = {}) {
      if (config.empty())
        return;
      const auto record = [&](const char *key, int removedValue) {
        if (!config.has(key))
          return;
        const int before = config.opt_int(key);
        const int after = edit.remapId(before, removedValue);
        if (before != after)
          changes->assignments.push_back({oi, volume, range, key, before, after});
      };
      // A deleted object/volume extruder falls back to 1, a layer to 0.
      // Scoped feature overrides must inherit again when their slot disappears.
      record("extruder", range ? edit.replacement() : std::max(1, edit.replacement()));
      for (const auto &binding : DynamicEnumCandidates::bindings())
        if (binding.source == DynamicEnumCandidates::Source::FilamentSlots
            || binding.source == DynamicEnumCandidates::Source::PhysicalFilamentSlots)
          record(binding.key, -1);
    };
    recordAssignments(object->config, -1);
    for (const auto &[range, config] : object->layer_config_ranges)
      recordAssignments(config, -1, range);
    for (size_t vi = 0; vi < object->volumes.size(); ++vi)
    {
      const auto &volume = *object->volumes[vi];
      recordAssignments(volume.config, int(vi));
      const auto &paint = volume.mmu_segmentation_facets;
      if (paint.empty())
        continue;
      using State = Slic3r::EnforcerBlockerType;
      const auto &before = paint.get_data();
      const auto states = Slic3r::TriangleSelector::extract_used_facet_states(before);
      bool affected = false;
      for (auto state : states)
      {
        const int after = edit.remapId(int(state), edit.replacement());
        if (after > int(State::ExtruderMax))
          return {}; // The painted state cannot be represented by TriangleSelector.
        affected |= after != int(state);
      }
      if (!affected)
        continue;
      Slic3r::TriangleSelector selector(volume.mesh());
      const auto threshold = static_cast<State>(edit.slot + 1);
      if (edit.kind == Edit::Insert)
      {
        selector.deserialize(before, false);
        selector.shift_states_above(threshold, edit.insertCount);
      }
      else
        selector.deserialize(before, false, State::ExtruderMax, threshold,
                             static_cast<State>(edit.replacement()));
      changes->paintedVolumes.push_back({oi, vi, before, selector.serialize()});
    }
  }
  return changes;
}

bool ProjectService::applyFilamentSlotRemap(const FilamentSlotRemap &remap, bool forward)
{
  using Edit = OWzx::FilamentSlotEdit;
  if (loading_)
    return false;
  const auto &edit = remap.edit;
  if (edit.kind == Edit::Update)
    return true;
  const auto valid = [this](size_t object, int volume) {
    return model_ && object < model_->objects.size() && model_->objects[object]
        && (volume < 0 || (size_t(volume) < model_->objects[object]->volumes.size()
            && model_->objects[object]->volumes[size_t(volume)]));
  };
  for (const auto &entry : remap.assignments)
    if (!valid(entry.object, entry.volume)
        || (entry.range && !model_->objects[entry.object]->layer_config_ranges.count(*entry.range)))
      return false;
  for (const auto &entry : remap.paintedVolumes)
    if (!valid(entry.object, int(entry.volume)))
      return false;
  for (const auto &entry : remap.plates)
    if (!m_plateList || !m_plateList->plate(entry.plateIndex))
      return false;

  const auto remapOrder = [&edit](std::vector<int> &order) {
    // Print orders drop the source even when merging. Retargeting would
    // duplicate the destination (PartPlate.cpp:5758).
    if (edit.kind == Edit::Remove)
      order.erase(std::remove(order.begin(), order.end(), edit.slot + 1), order.end());
    for (int &id : order)
      id = edit.remapId(id);
  };
  const auto updateMap = [&edit](std::vector<int> &map, int initial) {
    if (map.empty())
      return; // Preserve automatic assignment.
    if (edit.kind == Edit::Insert)
    {
      if (int(map.size()) < edit.slot)
        map.resize(size_t(edit.slot), initial);
      map.insert(map.begin() + edit.slot, size_t(edit.insertCount), initial);
    }
    else if (edit.slot < int(map.size()))
      map.erase(map.begin() + edit.slot);
  };
  for (auto state : remap.plates)
  {
    auto *plate = m_plateList->plate(state.plateIndex);
    for (const auto &[key, before] : state.selectors)
    {
      const int value = forward ? edit.remapId(before, -1) : before;
      if (value < 0)
        plate->config().erase(key);
      else
        plate->config().set_key_value(key, new Slic3r::ConfigOptionInt(value));
    }
    if (forward)
    {
      updateMap(state.filamentMaps, 1);
      updateMap(state.filamentNozzleMap, 0);
      updateMap(state.filamentVolumeMap, edit.defaultVolume);
      remapOrder(state.firstLayerSeqOrder);
      for (auto &entry : state.otherLayersSeqEntries)
        remapOrder(entry.extruderOrder);
    }
    plate->setFilamentMaps(state.filamentMaps);
    if (state.filamentMaps.empty())
      plate->config().erase("filament_map");
    else
      plate->config().set_key_value("filament_map", new Slic3r::ConfigOptionInts(state.filamentMaps));
    if (state.filamentNozzleMap.empty())
      plate->clearFilamentNozzleMap();
    else
      plate->setFilamentNozzleMap(state.filamentNozzleMap);
    if (state.filamentVolumeMap.empty())
      plate->clearFilamentVolumeMap();
    else
      plate->setFilamentVolumeMap(state.filamentVolumeMap);
    plate->setFirstLayerSeqOrder(std::move(state.firstLayerSeqOrder));
    plate->setOtherLayersSeqEntries(std::move(state.otherLayersSeqEntries));
    if (plate->firstLayerSeqChoice() != 0)
      if (auto *order = plate->config().option<Slic3r::ConfigOptionInts>("first_layer_print_sequence", true))
        order->values = plate->firstLayerSeqOrder();
    syncPlateOtherLayersSeqConfig(plate);
  }

  if (model_ && !remap.customGcodes.empty())
  {
    model_->plates_custom_gcodes = remap.customGcodes;
    if (forward)
    {
      for (auto &plateEntry : model_->plates_custom_gcodes)
      {
        auto &items = plateEntry.second.gcodes;
        if (edit.kind == Edit::Remove && edit.mergeTarget < 0)
          items.erase(std::remove_if(items.begin(), items.end(), [&edit](const auto &item) {
            return item.type == Slic3r::CustomGCode::Type::ToolChange && item.extruder == edit.slot + 1;
          }), items.end());
        for (auto &item : items)
          if (item.type == Slic3r::CustomGCode::Type::ToolChange)
            item.extruder = edit.remapId(item.extruder, edit.replacement());
      }
    }
  }

  for (const auto &entry : remap.assignments)
  {
    auto &object = *model_->objects[entry.object];
    Slic3r::ModelConfig &config = entry.range ? object.layer_config_ranges.at(*entry.range)
        : entry.volume < 0 ? object.config : object.volumes[size_t(entry.volume)]->config;
    if (forward && entry.after < 0)
      config.erase(entry.key);
    else
      config.set_key_value(entry.key, new Slic3r::ConfigOptionInt(forward ? entry.after : entry.before));
  }
  for (const auto &entry : remap.paintedVolumes)
  {
    auto data = forward ? entry.after : entry.before;
    model_->objects[entry.object]->volumes[entry.volume]->mmu_segmentation_facets.set_data(std::move(data));
  }

  emit projectChanged();
  return true;
}

QVariant ProjectService::scopedOptionValue(int objectIndex, int volumeIndex, const QString &key, const QVariant &fallbackValue) const
{
  return readConfigValue(scopedConfigForRead(model_, objectIndex, volumeIndex), key, fallbackValue);
}

bool ProjectService::setScopedOptionValue(int objectIndex, int volumeIndex, const QString &key, const QVariant &value)
{
  if (loading_)
  {
    lastError_ = tr("加载中，无法更新参数");
    emit projectChanged();
    return false;
  }

  auto *config = scopedConfigForWrite(model_, objectIndex, volumeIndex);
  if (!config)
  {
    lastError_ = tr("更新失败：配置目标无效");
    emit projectChanged();
    return false;
  }

  if (!writeConfigValue(config, key, value))
  {
    lastError_ = tr("更新失败：参数 %1 当前未支持写入").arg(key);
    emit projectChanged();
    return false;
  }

  lastError_.clear();
  emit projectChanged();
  return true;
}

QVariant ProjectService::plateScopedOptionValue(int plateIndex, const QString &key, const QVariant &fallbackValue) const
{
  // v3.0 Phase 19 (D-16): read from PartPlate::config() (replaces the TODO stub).
  const OWzx::PartPlate *p = m_plateList ? m_plateList->plate(plateIndex) : nullptr;
  if (!p) return fallbackValue;
  const Slic3r::DynamicPrintConfig &cfg = p->config();
  const auto *opt = cfg.option(key.toUtf8().constData());
  if (!opt) return fallbackValue;
  return configOptionToVariant(key, opt, fallbackValue);
}

bool ProjectService::setPlateScopedOptionValue(int plateIndex, const QString &key, const QVariant &value)
{
  // v3.0 Phase 19 (D-16): write into PartPlate::config() (replaces the TODO stub).
  OWzx::PartPlate *p = m_plateList ? m_plateList->plate(plateIndex) : nullptr;
  if (!p) return false;
  Slic3r::DynamicPrintConfig &cfg = p->config();
  const std::string k = key.toUtf8().constData();
  auto *opt = cfg.option(k, true);  // create=true so missing keys are created
  if (!opt) {
    // DynamicPrintConfig can only instantiate options registered in the config
    // schema; unknown keys (typo, upstream-unregistered) return null. Warn so
    // the dropped override is diagnosable rather than silent.
    qWarning("[PartPlate] unknown config key '%s' for plate %d; override dropped",
             k.c_str(), plateIndex);
    return false;
  }
  if (!writeVariantToConfigOption(key, opt, value))
    return false;
  emit projectChanged();
  return true;
}

const Slic3r::DynamicPrintConfig *ProjectService::plateDynamicConfig(int plateIndex) const
{
  const OWzx::PartPlate *p = m_plateList ? m_plateList->plate(plateIndex) : nullptr;
  return p ? &p->config() : nullptr;
}

int ProjectService::scopedOverrideCount(int objectIndex, int volumeIndex) const
{
  const auto *config = scopedConfigForRead(model_, objectIndex, volumeIndex);
  return config ? int(config->keys().size()) : 0;
}

QString ProjectService::scopedOverriddenKey(int objectIndex, int volumeIndex, int index) const
{
  const auto *config = scopedConfigForRead(model_, objectIndex, volumeIndex);
  if (!config || index < 0 || index >= int(config->keys().size()))
    return {};
  const auto &keys = config->keys();
  auto it = keys.begin();
  std::advance(it, index);
  return QString::fromStdString(*it);
}

bool ProjectService::resetScopedOptionValue(int objectIndex, int volumeIndex, const QString &key)
{
  auto *config = scopedConfigForWrite(model_, objectIndex, volumeIndex);
  if (!config)
    return false;
  const std::string stdKey = key.toUtf8().constData();
  if (!config->option(stdKey))
    return false;
  config->erase(stdKey);
  emit projectChanged();
  return true;
}

int ProjectService::plateScopedOverrideCount(int plateIndex) const
{
  const OWzx::PartPlate *p = m_plateList ? m_plateList->plate(plateIndex) : nullptr;
  return p ? int(p->config().keys().size()) : 0;
}

QString ProjectService::plateScopedOverriddenKey(int plateIndex, int index) const
{
  const OWzx::PartPlate *p = m_plateList ? m_plateList->plate(plateIndex) : nullptr;
  if (!p || index < 0 || index >= int(p->config().keys().size()))
    return {};
  const auto &keys = p->config().keys();
  auto it = keys.begin();
  std::advance(it, index);
  return QString::fromStdString(*it);
}

bool ProjectService::resetPlateScopedOptionValue(int plateIndex, const QString &key)
{
  OWzx::PartPlate *p = m_plateList ? m_plateList->plate(plateIndex) : nullptr;
  if (!p)
    return false;
  const std::string stdKey = key.toUtf8().constData();
  if (!p->config().option(stdKey))
    return false;
  p->config().erase(stdKey);
  emit projectChanged();
  return true;
}

namespace {
Slic3r::ModelObject *rangeObject(Slic3r::Model *model, int index)
{
  return model && size_t(index) < model->objects.size() ? model->objects[index] : nullptr;
}

bool validBounds(double lo, double hi)
{
  return std::isfinite(lo) && std::isfinite(hi) && lo >= 0. && lo < hi;
}

// A new interval owns its overlap. Preserve both remaining pieces of a
// split interval with their native typed options, including unknown UI keys.
void placeRange(Slic3r::t_layer_config_ranges &ranges, double lo, double hi, Slic3r::ModelConfig config)
{
  for (auto it = ranges.begin(); it != ranges.end() && it->first.first < hi; ) {
    const auto [start, end] = it->first;
    if (end <= lo) { ++it; continue; }
    auto old = ranges.extract(it++);
    if (start < lo)
      ranges.emplace(std::make_pair(start, lo), old.mapped());
    if (end > hi)
      ranges.emplace(std::make_pair(hi, end), std::move(old.mapped()));
  }
  ranges.emplace(std::make_pair(lo, hi), std::move(config));
}
}

struct ProjectService::LayerRangeSnapshot {
  quint64 origin;
  Slic3r::t_layer_config_ranges ranges;
};

std::shared_ptr<ProjectService::LayerRangeSnapshot> ProjectService::snapshotLayerRanges(int index) const
{
  auto *obj = rangeObject(model_, index);
  if (!obj) return {};
  return std::make_shared<LayerRangeSnapshot>(LayerRangeSnapshot{undoObjectId(index), obj->layer_config_ranges});
}

bool ProjectService::swapLayerRanges(int index, LayerRangeSnapshot &snapshot)
{
  auto *obj = rangeObject(model_, index);
  if (!obj || undoObjectId(index) != snapshot.origin) return false;
  obj->layer_config_ranges.swap(snapshot.ranges);
  emit projectChanged();
  return true;
}

QVariantList ProjectService::layerRangeBounds(int index) const
{
  QVariantList bounds;
  if (auto *obj = rangeObject(model_, index))
    for (const auto &entry : obj->layer_config_ranges)
      bounds.append(QVariantMap{{"minZ", entry.first.first}, {"maxZ", entry.first.second}});
  return bounds;
}

QList<ObjectLayerRange> ProjectService::objectLayerRanges(int index) const
{
  QList<ObjectLayerRange> ranges;
  if (auto *obj = rangeObject(model_, index)) {
    for (const auto &[bounds, config] : obj->layer_config_ranges) {
      ObjectLayerRange range{bounds.first, bounds.second, {}};
      for (const auto &key : config.keys()) {
        const auto name = QString::fromStdString(key);
        const auto value = configOptionToVariant(name, config.option(key), {});
        if (value.isValid()) range.overrides.insert(name, value);
      }
      ranges.append(range);
    }
  }
  return ranges;
}

bool ProjectService::addObjectLayerRange(int index, double lo, double hi)
{
  return insertObjectLayerRange(index, lo, hi, {}, {});
}

bool ProjectService::insertObjectLayerRange(int index, double lo, double hi,
                                            const QVariant &height, const QVariant &presetHeight)
{
  auto *obj = rangeObject(model_, index);
  if (!obj || !validBounds(lo, hi)) return false;
  // GUI_ObjectList::get_default_layer_config. The slicer requires a height
  // even when the optional field was left blank.
  QVariant value = height;
  if (!value.isValid()) {
    value = presetHeight;
    if (auto *opt = obj->config.option("layer_height"))
      value = opt->getFloat();
    if (!value.isValid()) {
      const auto defaults = defaultConfigForKey("layer_height");
      if (!defaults) return false;
      value = defaults->opt_float("layer_height");
    }
  }
  const double h = value.toDouble();
  if (!std::isfinite(h) || h <= 0.) return false;
  Slic3r::ModelConfig config;
  config.set_key_value("layer_height", new Slic3r::ConfigOptionFloat(h));
  config.set_key_value("extruder", new Slic3r::ConfigOptionInt(0));
  placeRange(obj->layer_config_ranges, lo, hi, std::move(config));
  emit projectChanged();
  return true;
}

bool ProjectService::editObjectLayerRange(int index, int row, double lo, double hi)
{
  auto *obj = rangeObject(model_, index);
  if (!obj || !validBounds(lo, hi) || size_t(row) >= obj->layer_config_ranges.size()) return false;
  auto &ranges = obj->layer_config_ranges;
  auto it = std::next(ranges.begin(), row);
  if (it->first == std::make_pair(lo, hi)) return false;
  auto old = ranges.extract(it);
  placeRange(ranges, lo, hi, std::move(old.mapped()));
  emit projectChanged();
  return true;
}

bool ProjectService::removeObjectLayerRange(int index, int row)
{
  auto *obj = rangeObject(model_, index);
  if (!obj || size_t(row) >= obj->layer_config_ranges.size()) return false;
  obj->layer_config_ranges.erase(std::next(obj->layer_config_ranges.begin(), row));
  emit projectChanged();
  return true;
}

bool ProjectService::setLayerRangeValue(int index, int row, const QString &key, const QVariant &value)
{
  auto *obj = rangeObject(model_, index);
  if (!obj || size_t(row) >= obj->layer_config_ranges.size()) return false;
  if (key == "layer_height" && (!std::isfinite(value.toDouble()) || value.toDouble() <= 0.)) return false;
  auto &config = std::next(obj->layer_config_ranges.begin(), row)->second;
  if (!writeConfigValue(&config, key, value)) return false;
  emit projectChanged();
  return true;
}

QVariant ProjectService::layerRangeValue(int index, int row, const QString &key, const QVariant &fallback) const
{
  auto *obj = rangeObject(model_, index);
  if (!obj || size_t(row) >= obj->layer_config_ranges.size()) return fallback;
  const auto &config = std::next(obj->layer_config_ranges.begin(), row)->second;
  return configOptionToVariant(key, config.option(key.toStdString()), fallback);
}

void ProjectService::setGlobalFilamentMap(const std::vector<int> &map, int mode, bool isBbl)
{
  m_globalFilamentMap = map;
  m_globalFilamentMapMode = mode;
  m_globalFilamentMapIsBbl = isBbl;
  m_globalFilamentMapKnown = true;
}

std::vector<int> ProjectService::physicalExtrudersForFilament(int plateIndex, int filamentId1Based) const
{
  std::vector<int> out;
  if (filamentId1Based < 1)
    return out;
  const int areaCount = m_plateList ? int(m_plateList->extruderAreas().size()) : 0;
  const int extruderCount = areaCount > 0 ? areaCount : 1;
  const OWzx::PartPlate *p = plateIndex >= 0 && m_plateList ? m_plateList->plate(plateIndex) : nullptr;
  const int plateMode = p ? int(p->filamentMapMode()) : int(OWzx::FilamentMapMode::fmmDefault);
  const bool manual = plateMode == int(OWzx::FilamentMapMode::fmmManual)
      || (plateMode == int(OWzx::FilamentMapMode::fmmDefault)
          && m_globalFilamentMapMode == int(OWzx::FilamentMapMode::fmmManual));
  const size_t idx = size_t(filamentId1Based - 1);
  const auto fromMap = [&](const std::vector<int> &map) -> int {
    if (idx < map.size() && map[idx] > 0 && map[idx] <= extruderCount)
      return map[idx] - 1;
    return -1;
  };
  int resolved = -1;
  if (manual)
  {
    if (p)
      resolved = fromMap(p->filamentMaps());
    if (resolved < 0 && m_globalFilamentMapKnown)
      resolved = fromMap(m_globalFilamentMap);
  }
  else
  {
    // Pin auto semantics: BBL regrouping is out of scope (no vendor API);
    // otherwise the configured map wins, else identity (filament = tool).
    if (p)
      resolved = fromMap(p->filamentMaps());
    if (resolved < 0 && m_globalFilamentMapKnown)
      resolved = fromMap(m_globalFilamentMap);
  }
  if (resolved < 0)
    resolved = (filamentId1Based - 1 < extruderCount) ? filamentId1Based - 1 : -1;
  if (resolved >= 0)
    out.push_back(resolved);
  // Mixed filaments expand to their component filaments (pin
  // expand_mixed_filament_ids) before mapping; resolve each component too.
  if (p)
  {
    if (const Slic3r::DynamicPrintConfig *cfg = plateDynamicConfig(plateIndex))
    {
      const auto *isMixed = cfg->option<Slic3r::ConfigOptionBools>("filament_is_mixed");
      const auto *comps = cfg->option<Slic3r::ConfigOptionStrings>("filament_mixed_components");
      if (isMixed && idx < isMixed->values.size() && isMixed->values[idx] && comps
          && idx < comps->values.size())
      {
        const std::string &spec = comps->values[idx];
        size_t pos = 0;
        while (pos <= spec.size())
        {
          const size_t comma = spec.find(',', pos);
          const std::string tok = spec.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
          if (!tok.empty())
          {
            const int comp = std::atoi(tok.c_str());
            if (comp >= 1 && comp != filamentId1Based)
            {
              if (int r = fromMap(p->filamentMaps()); r >= 0 && std::find(out.begin(), out.end(), r) == out.end())
                out.push_back(r);
              else if (m_globalFilamentMapKnown)
              {
                if (int r2 = fromMap(m_globalFilamentMap); r2 >= 0 && std::find(out.begin(), out.end(), r2) == out.end())
                  out.push_back(r2);
              }
            }
          }
          if (comma == std::string::npos)
            break;
          pos = comma + 1;
        }
      }
    }
  }
  return out;
}

namespace OWzx::ProjectInternal {
// Exact inside test (pin check_object_state_with_extruder_areas): convex
// hull vertices through the engine. Called only when the cheap AABB cannot
// prove fully-inside (pin's rectangle exact-bbox path is subsumed: the hull
// vertex test is exact for convex areas and conservative-safe here).
bool volumeInsideExtruderExact(const Slic3r::BuildVolume &buildVolume,
                               const Slic3r::ModelVolume *vol,
                               const Slic3r::Transform3d &trafo,
                               int extruder0Based)
{
  const indexed_triangle_set &its = vol->get_convex_hull().its;
  std::vector<bool> inside;
  buildVolume.check_object_state_with_extruder_areas(its, trafo.cast<float>(), inside);

  return extruder0Based < int(inside.size()) && inside[size_t(extruder0Based)];
}
}

bool ProjectService::setObjectInstanceRotationAt(int objectIndex, int instanceIndex,
                                                   float xDeg, float yDeg, float zDeg)
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
    return false;
  auto *obj = model_->objects[size_t(objectIndex)];
  if (!obj || instanceIndex < 0 || size_t(instanceIndex) >= obj->instances.size()
      || !obj->instances[size_t(instanceIndex)])
    return false;
  obj->instances[size_t(instanceIndex)]->set_rotation(Slic3r::Vec3d(
      qDegreesToRadians(xDeg), qDegreesToRadians(yDeg), qDegreesToRadians(zDeg)));
  obj->invalidate_bounding_box();
  emit projectChanged();
  return true;
}

std::array<double, 9> ProjectService::instanceRotationBasis(int objectIndex, int instanceIndex) const
{
  std::array<double, 9> basis{1, 0, 0, 0, 1, 0, 0, 0, 1};
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
    return basis;
  const auto *obj = model_->objects[size_t(objectIndex)];
  if (!obj || instanceIndex < 0 || size_t(instanceIndex) >= obj->instances.size()
      || !obj->instances[size_t(instanceIndex)])
    return basis;
  const auto &m = obj->instances[size_t(instanceIndex)]->get_transformation().get_matrix();
  for (int c = 0; c < 3; ++c)
  {
    const double x = m(0, c), y = m(1, c), z = m(2, c);
    const double len = std::sqrt(x * x + y * y + z * z);
    if (len < 1e-12)
      continue;
    basis[size_t(c * 3 + 0)] = x / len;
    basis[size_t(c * 3 + 1)] = y / len;
    basis[size_t(c * 3 + 2)] = z / len;
  }
  return basis;
}

QVariantMap ProjectService::instanceBoundingBoxInFrame(int objectIndex, int instanceIndex,
                                                       int volumeIndex,
                                                       const std::array<double, 16> &toFrameRowMajor) const
{
  QVariantMap out;
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
    return out;
  const auto *obj = model_->objects[size_t(objectIndex)];
  if (!obj || instanceIndex < 0 || size_t(instanceIndex) >= obj->instances.size()
      || !obj->instances[size_t(instanceIndex)])
    return out;
  Eigen::Matrix<double, 4, 4> fm;
  for (size_t k = 0; k < 16; ++k)
    fm.data()[k] = toFrameRowMajor[k];
  // toFrameRowMajor is logically row-major; Eigen data is column-major, so
  // build via coefficients accessors instead.
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c)
      fm(r, c) = toFrameRowMajor[size_t(r * 4 + c)];
  const Slic3r::Transform3d toFrame(fm);
  const auto *inst = obj->instances[size_t(instanceIndex)];
  Slic3r::BoundingBoxf3 sb;
  const auto addVol = [&](const Slic3r::ModelVolume *vol) {
    if (!vol || !vol->is_model_part())
      return;
    const Slic3r::Transform3d matrix = toFrame * inst->get_transformation().get_matrix() * vol->get_matrix();
    sb.merge(vol->mesh_for_extents().transformed_bounding_box(matrix));
  };
  if (volumeIndex >= 0)
  {
    if (size_t(volumeIndex) < obj->volumes.size())
      addVol(obj->volumes[size_t(volumeIndex)]);
  }
  else
  {
    for (const auto *vol : obj->volumes)
      addVol(vol);
  }
  if (!sb.defined)
    return out;
  out.insert(QStringLiteral("minX"), sb.min.x()); out.insert(QStringLiteral("maxX"), sb.max.x());
  out.insert(QStringLiteral("minY"), sb.min.z()); out.insert(QStringLiteral("maxY"), sb.max.z());
  out.insert(QStringLiteral("minZ"), -sb.max.y()); out.insert(QStringLiteral("maxZ"), -sb.min.y());
  return out;
}

QVariantMap ProjectService::instanceWorldBoundingBox(int objectIndex, int instanceIndex, int volumeIndex) const
{
  QVariantMap box;
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
    return box;
  const auto *obj = model_->objects[size_t(objectIndex)];
  if (!obj || instanceIndex < 0 || size_t(instanceIndex) >= obj->instances.size())
    return box;
  const auto *inst = obj->instances[size_t(instanceIndex)];
  if (!inst)
    return box;
  Slic3r::BoundingBoxf3 sb;
  if (volumeIndex >= 0)
  {
    if (size_t(volumeIndex) >= obj->volumes.size() || !obj->volumes[size_t(volumeIndex)])
      return box;
    const auto *vol = obj->volumes[size_t(volumeIndex)];
    sb = vol->mesh_for_extents().transformed_bounding_box(inst->get_transformation().get_matrix() * vol->get_matrix());
  }
  else
    sb = obj->instance_bounding_box(size_t(instanceIndex));
  if (!sb.defined)
    return box;
  box.insert(QStringLiteral("minX"), sb.min.x()); box.insert(QStringLiteral("maxX"), sb.max.x());
  box.insert(QStringLiteral("minY"), sb.min.z()); box.insert(QStringLiteral("maxY"), sb.max.z());
  box.insert(QStringLiteral("minZ"), -sb.max.y()); box.insert(QStringLiteral("maxZ"), -sb.min.y());
  return box;
}

QVector3D ProjectService::instancePosition(int objectIndex, int instanceIndex) const
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
    return {};
  const auto *obj = model_->objects[size_t(objectIndex)];
  if (!obj || instanceIndex < 0 || size_t(instanceIndex) >= obj->instances.size() || !obj->instances[size_t(instanceIndex)])
    return {};
  const auto off = obj->instances[size_t(instanceIndex)]->get_offset();
  return QVector3D(float(off.x()), float(off.z()), float(-off.y()));
}

bool ProjectService::setInstancePosition(int objectIndex, int instanceIndex, float x, float y, float z)
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
    return false;
  auto *obj = model_->objects[size_t(objectIndex)];
  if (!obj || instanceIndex < 0 || size_t(instanceIndex) >= obj->instances.size() || !obj->instances[size_t(instanceIndex)])
    return false;
  obj->instances[size_t(instanceIndex)]->set_offset(Slic3r::Vec3d(x, -z, y));
  obj->invalidate_bounding_box();
  emit projectChanged();
  return true;
}

QVariantMap ProjectService::plateWorldBoundingBox(int plateIndex) const
{
  QVariantMap box;
  if (!m_plateList || plateIndex < 0)
    return box;
  const auto origin = m_plateList->computeOrigin(plateIndex, m_plateList->plateCols());
  const double w = m_bedWidthMm, d = m_bedDepthMm;
  box.insert(QStringLiteral("minX"), origin.x()); box.insert(QStringLiteral("maxX"), origin.x() + w);
  box.insert(QStringLiteral("minY"), 0.0); box.insert(QStringLiteral("maxY"), 0.0);
  box.insert(QStringLiteral("minZ"), -(origin.y() + d)); box.insert(QStringLiteral("maxZ"), -origin.y());
  return box;
}

bool ProjectService::objectAutoDrop(int objectIndex) const
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size() || !model_->objects[size_t(objectIndex)])
    return false;
  return model_->objects[size_t(objectIndex)]->auto_drop;
}

bool ProjectService::objectIsCut(int objectIndex) const
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size() || !model_->objects[size_t(objectIndex)])
    return false;
  return model_->objects[size_t(objectIndex)]->is_cut();
}

namespace {

// Cached stats-bbox corners (O(8)); avoids vertex iteration (same helper as
// PlateLayoutService.cpp — the reachability scan walks cached mesh bounds
// only, never raw vertices).
Slic3r::BoundingBoxf3 transformedVolumeBoundingBox(const Slic3r::ModelVolume *vol,
                                                   const Slic3r::Transform3d &trafo)
{
  const Slic3r::BoundingBoxf3 &bb = vol->mesh_for_extents().bounding_box();
  Slic3r::BoundingBoxf3 out;
  for (int i = 0; i < 8; ++i) {
    const Slic3r::Vec3d c((i & 1) ? bb.max.x() : bb.min.x(), (i & 2) ? bb.max.y() : bb.min.y(), (i & 4) ? bb.max.z() : bb.min.z());
    out.merge(trafo * c);
  }
  return out;
}
} // namespace

std::vector<OWzx::FilamentRequirement> ProjectService::filamentRequirementsForPlate(
    int plateIndex) const
{
  // Multi-nozzle batch A: per-filament reachability constraints (task 2).
  // Walks the plate's member instances, reads each volume's extruder
  // assignment (ModelVolume::get_extruders, 1-based) and merges the
  // transformed volume bounds into the per-filament tallest-height +
  // bed-local footprint requirements the assignment engine consumes. Objects
  // without an explicit extruder assignment fold into slot 0 (the upstream
  // "default filament" contribution — a single-filament object prints with
  // filament 1 unless overridden).
  std::vector<OWzx::FilamentRequirement> out;
  if (!m_plateList || !model_ || plateIndex < 0 || plateIndex >= m_plateList->plateCount())
    return out;
  const OWzx::PartPlate *plate = m_plateList->plate(plateIndex);
  if (!plate)
    return out;
  const Slic3r::Vec3d origin = m_plateList->computeOrigin(plateIndex, m_plateList->plateCols());
  std::map<int, OWzx::FilamentRequirement> byFilament;
  for (const auto &key : plate->objToInstanceSet())
  {
    const size_t oi = size_t(key.first);
    if (oi >= model_->objects.size() || !model_->objects[oi])
      continue;
    const Slic3r::ModelObject *obj = model_->objects[oi];
    if (key.second < 0 || size_t(key.second) >= obj->instances.size())
      continue;
    const Slic3r::ModelInstance *inst = obj->instances[size_t(key.second)];
    if (!inst)
      continue;
    const Slic3r::Transform3d instMatrix = inst->get_transformation().get_matrix();
    for (const Slic3r::ModelVolume *vol : obj->volumes)
    {
      if (!vol || !vol->is_model_part() || vol->is_modifier())
        continue;
      // 1-based filament ids carrying this volume (empty = default slot 0).
      std::vector<int> filaments = vol->get_extruders();
      if (filaments.empty())
        filaments.push_back(1);
      const Slic3r::BoundingBoxf3 world =
          transformedVolumeBoundingBox(vol, instMatrix * vol->get_matrix());
      for (int filament1 : filaments)
      {
        const int slot = std::max(1, filament1) - 1;
        OWzx::FilamentRequirement &req = byFilament[slot];
        req.filamentId = slot;
        req.requiredHeight = std::max(req.requiredHeight, world.max.z());
        const double minX = world.min.x() - origin.x();
        const double minY = world.min.y() - origin.y();
        const double maxX = world.max.x() - origin.x();
        const double maxY = world.max.y() - origin.y();
        if (!req.hasFootprint)
        {
          req.minX = minX;
          req.minY = minY;
          req.maxX = maxX;
          req.maxY = maxY;
          req.hasFootprint = true;
        }
        else
        {
          req.minX = std::min(req.minX, minX);
          req.minY = std::min(req.minY, minY);
          req.maxX = std::max(req.maxX, maxX);
          req.maxY = std::max(req.maxY, maxY);
        }
      }
    }
  }
  out.reserve(byFilament.size());
  for (auto &kv : byFilament)
    out.push_back(kv.second);
  return out;
}

