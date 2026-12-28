// X3 (ObjectList::boolean combine): the CSGMesh headers pull oneTBB, whose
// profiling.h uses `emit` as an identifier - Qt's empty `emit` macro (defined
// by ProjectService.h -> QObject and every Qt header after it) breaks it
// (C2059 inside tbb/profiling.h). This file cannot use the CameraStream.cpp-
// style `#undef emit` (it writes `emit projectChanged()` throughout), so the
// TBB-touching headers are included BEFORE any Qt-bearing header instead.
#include <libslic3r/Point.hpp>                          // Transform3f/Eigen aliases
#include <libslic3r/CSGMesh/ModelToCSGMesh.hpp>        // X3: model_to_csgmesh
#include <libslic3r/CSGMesh/PerformCSGMeshBooleans.hpp> // X3: mcut CSG union

#include "core/services/project/MeshBounds.h"
#include "core/services/ProjectService.h"
#include "core/services/project/ProjectServiceInternal.h"
#include "core/rendering/SceneRenderStore.h"
#include "core/services/MultipartPrompt.h"
#include "core/services/StepMeshPrompt.h"
#include "core/util/RuntimeResources.h"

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
#include <QCache>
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

ProjectService::ProjectService(QObject *parent)
    : QObject(parent)
    , m_plateList(std::make_unique<OWzx::PartPlateList>())
    , stepMeshPrompt_(new StepMeshPrompt(), [](StepMeshPrompt *p) { p->deleteLater(); })
    , multipartPrompt_(new MultipartPrompt(), [](MultipartPrompt *p) { p->deleteLater(); })
{
  OWzx::initializeEnginePaths();
  model_ = new Slic3r::Model();
  m_plateList->setModel(model_);
  attachPlateInstanceBounds();
}

ProjectService::~ProjectService()
{
  if (stepMeshPrompt_)
    stepMeshPrompt_->cancelPending();
  if (multipartPrompt_)
    multipartPrompt_->cancelPending();
  delete model_;
}

QString ProjectService::projectName() const
{
  return projectName_.isEmpty() ? tr("未命名项目") : projectName_;
}

int ProjectService::modelCount() const
{
  return modelCount_;
}

int ProjectService::plateCount() const
{
  return m_plateList ? m_plateList->plateCount() : 0;
}

int ProjectService::currentPlateIndex() const
{
  return m_plateList ? m_plateList->currentPlateIndex() : -1;
}

QString ProjectService::lastError() const
{
  return lastError_;
}

int ProjectService::loadProgress() const
{
  return loadProgress_;
}

bool ProjectService::loading() const
{
  return loading_;
}

QString ProjectService::sourceFilePath() const
{
  return sourceFilePath_;
}
void ProjectService::clearObjectMetadataMirrors()
{
  restoredObjectOrigins_.clear();
  objectNames_.clear();
  objectModuleNames_.clear();
  objectPrintableStates_.clear();
  objectVisibleStates_.clear();
  objectPositions_.clear();
  objectRotations_.clear();
  objectScales_.clear();
  modelCount_ = 0;
}

void ProjectService::syncObjectMetadataMirrors()
{
  QHash<quint64, quint64> origins;
  origins.swap(restoredObjectOrigins_);
  clearObjectMetadataMirrors();
  if (!model_)
    return;
  const int count = int(model_->objects.size());
  objectNames_.reserve(count);
  objectModuleNames_.reserve(count);
  objectPrintableStates_.reserve(count);
  objectVisibleStates_.reserve(count);
  objectPositions_.reserve(count);
  objectRotations_.reserve(count);
  objectScales_.reserve(count);
  for (size_t i = 0; i < model_->objects.size(); ++i)
  {
    const auto *obj = model_->objects[i];
    if (obj && !origins.isEmpty()) {
      const auto id = quint64(obj->id().id);
      if (const auto origin = origins.value(id))
        restoredObjectOrigins_.insert(id, origin);
    }
    objectNames_ << ((obj && !obj->name.empty()) ? QString::fromStdString(obj->name)
                                                 : tr("对象 %1").arg(int(i + 1)));
    objectModuleNames_ << ((obj && !obj->module_name.empty()) ? QString::fromStdString(obj->module_name)
                                                              : tr("默认模块"));
    // R-P0.5: both mirrors describe ModelInstance::printable -- seed them
    // from the SAME source.
    const bool printable = obj && !obj->instances.empty() ? obj->instances.front()->printable : true;
    objectPrintableStates_.append(printable);
    objectVisibleStates_.append(printable);

    // P0.5.1: instance transform (slic3r -> GL). The AXES-ROT position
    // mapping here (GL.x=slic3r.x, GL.y=slic3r.z, GL.z=-slic3r.y) is the
    // SAME one the objectPosition/objectRotation/objectScale accessors and
    // the async loaders use -- the pre-convergence copy-paste blocks wrote
    // +off.y here, a drift the accessors masked but the JSON project save
    // (which serializes these mirrors verbatim) persisted to disk.
    if (obj && !obj->instances.empty() && obj->instances.front())
    {
      const auto *inst = obj->instances.front();
      const auto off = inst->get_offset();
      objectPositions_.append(QVector3D(
          static_cast<float>(off.x()), static_cast<float>(off.z()), -static_cast<float>(off.y())));
      const auto rot = inst->get_rotation();
      objectRotations_.append(QVector3D(
          qRadiansToDegrees(static_cast<float>(rot.x())),
          qRadiansToDegrees(static_cast<float>(rot.y())),
          qRadiansToDegrees(static_cast<float>(rot.z()))));
      const auto sc = inst->get_scaling_factor();
      objectScales_.append(QVector3D(
          static_cast<float>(sc.x()), static_cast<float>(sc.y()), static_cast<float>(sc.z())));
    }
    else
    {
      objectPositions_.append(QVector3D(0, 0, 0));
      objectRotations_.append(QVector3D(0, 0, 0));
      objectScales_.append(QVector3D(1, 1, 1));
    }
  }
  // modelCount_ is the mirror-count summary; every consumer of the seven
  // lists above assumes it equals objectNames_.size() after a rebuild.
  modelCount_ = objectNames_.size();
}

// ── Mesh snapshot for undo/redo ──

bool ProjectService::deleteObject(int index)
{
  if (loading_)
  {
    lastError_ = tr("加载中，无法删除对象");
    emit projectChanged();
    return false;
  }

  if (index < 0 || index >= objectNames_.size())
  {
    lastError_ = tr("删除失败：对象索引无效");
    emit projectChanged();
    return false;
  }

  try
  {
    if (!model_)
    {
      lastError_ = tr("删除失败：模型未初始化");
      emit projectChanged();
      return false;
    }
    if (size_t(index) >= model_->objects.size())
    {
      lastError_ = tr("删除失败：模型索引无效");
      emit projectChanged();
      return false;
    }

    model_->delete_object(size_t(index));

    // Shift the remaining object and volume overrides after deletion.
    {
      QHash<int, QHash<QString, QVariant>> shiftedOverrides;
      for (auto it = m_mockObjectOverrides.constBegin(); it != m_mockObjectOverrides.constEnd(); ++it) {
        if (it.key() == index) continue;
        shiftedOverrides[(it.key() > index) ? it.key() - 1 : it.key()] = it.value();
      }
      m_mockObjectOverrides = shiftedOverrides;

      QHash<int, QHash<QString, QVariant>> shiftedVolOverrides;
      for (auto it = m_mockVolumeOverrides.constBegin(); it != m_mockVolumeOverrides.constEnd(); ++it) {
        const int obj = it.key() >> 16;
        if (obj == index) continue;
        const int adjusted = (obj > index) ? obj - 1 : obj;
        shiftedVolOverrides[(adjusted << 16) | (it.key() & 0xFFFF)] = it.value();
      }
      m_mockVolumeOverrides = shiftedVolOverrides;
    }

    syncObjectMetadataMirrors();

    // Deleting an object never deletes a plate. An empty bed still owns its
    // identity, configuration and layer instructions.
    if (m_plateList) {
      m_plateList->remapMembers([index](OWzx::PartPlateList::InstanceKey key) {
        if (key.first == index) key.first = -1;
        else if (key.first > index) --key.first;
        return key;
      });
    }

    lastError_.clear();
    emit projectChanged();
    emit plateDataLoaded(m_plateList ? m_plateList->plateCount() : 0);
    emit plateSelectionChanged();
    return true;
  }
  catch (const std::exception &ex)
  {
    lastError_ = QString::fromStdString(ex.what());
    emit projectChanged();
    return false;
  }
  catch (...)
  {
    lastError_ = tr("删除失败：未知错误");
    emit projectChanged();
    return false;
  }
}

void ProjectService::fixMeshForObject(int objectIndex)
{
  fixMesh(objectIndex);
}

bool ProjectService::renameObject(int index, const QString &newName)
{
  if (index < 0 || index >= objectNames_.size())
    return false;
  if (model_ && size_t(index) < model_->objects.size() && model_->objects[size_t(index)])
    model_->objects[size_t(index)]->name = newName.toStdString();
  objectNames_[index] = newName;
  emit projectChanged();
  return true;
}

// ── X6 补全（2026-11-11）：体（volume）行服务面 ────────────────────────────
// 上游 GUI_ObjectList 体拖拽约束（:1952-1953）：SUPPORT_BLOCKER 及以上类型
// 不可移动；单一 MODEL_PART 不可移动（首 part 承载对象变换）。逐对 swap 与
// moveObject 的相邻走位语义一致。
bool ProjectService::moveVolume(int objectIndex, int fromIndex, int toIndex)
{
  if (objectIndex < 0 || objectIndex >= objectNames_.size()) {
    lastError_ = QStringLiteral("对象索引无效");
    return false;
  }
  if (fromIndex < 0 || toIndex < 0) {
    lastError_ = QStringLiteral("体索引无效");
    return false;
  }
  if (model_ && size_t(objectIndex) < model_->objects.size() &&
      model_->objects[size_t(objectIndex)])
  {
    auto *obj = model_->objects[size_t(objectIndex)];
    if (size_t(fromIndex) >= obj->volumes.size() ||
        size_t(toIndex) >= obj->volumes.size()) {
      lastError_ = QStringLiteral("体索引超出范围");
      return false;
    }
    if (fromIndex == toIndex)
      return true;
    // 上游类型约束：仅 MODEL_PART 可移动（:1952-1953）。
    const auto typeOf = [](const Slic3r::ModelVolume *v) {
      return v ? v->type() : Slic3r::ModelVolumeType::MODEL_PART;
    };
    if (typeOf(obj->volumes[size_t(fromIndex)]) != Slic3r::ModelVolumeType::MODEL_PART) {
      lastError_ = QStringLiteral("仅模型部件可重排");
      return false;
    }
    if (typeOf(obj->volumes[size_t(toIndex)]) != Slic3r::ModelVolumeType::MODEL_PART &&
        size_t(toIndex) != obj->volumes.size() - 1) {
      // 目标位非 MODEL_PART：仅当目标是相邻的修正器/阻挡器时允许（上游
      // 允许 part 穿过 modifiers；这里保守对齐 :1952 的源类型约束即可，
      // 目标类型不限制——swap 只交换次序不改类型）。
    }
    // 单一 MODEL_PART 不可移动（对象变换承载）。
    int modelParts = 0;
    for (const auto &v : obj->volumes)
      if (v->type() == Slic3r::ModelVolumeType::MODEL_PART)
        ++modelParts;
    if (modelParts <= 1) {
      lastError_ = QStringLiteral("对象只有一个模型部件，无法重排");
      return false;
    }
    const int delta = fromIndex < toIndex ? 1 : -1;
    for (int id = fromIndex; id != toIndex; id += delta)
      std::swap(obj->volumes[size_t(id)], obj->volumes[size_t(id + delta)]);
    emit projectChanged();
    return true;
  }
  lastError_ = QStringLiteral("无可用模型");
  return false;
}

bool ProjectService::renameVolume(int objectIndex, int volumeIndex,
                                  const QString &newName)
{
  if (objectIndex < 0 || objectIndex >= objectNames_.size()) {
    lastError_ = QStringLiteral("对象索引无效");
    return false;
  }
  if (newName.trimmed().isEmpty()) {
    lastError_ = QStringLiteral("名称不能为空");
    return false;
  }
  // 上游 has_illegal_filename_characters（Plater.cpp:428-433）等价。
  static const QString kIllegal = QStringLiteral("<>:/\\|?*\"");
  for (const QChar c : newName) {
    if (kIllegal.contains(c)) {
      lastError_ = QStringLiteral("名称包含非法字符: %1").arg(c);
      return false;
    }
  }
  if (model_ && size_t(objectIndex) < model_->objects.size() &&
      model_->objects[size_t(objectIndex)])
  {
    auto *obj = model_->objects[size_t(objectIndex)];
    if (size_t(volumeIndex) >= obj->volumes.size()) {
      lastError_ = QStringLiteral("体索引超出范围");
      return false;
    }
    obj->volumes[size_t(volumeIndex)]->name = newName.toStdString();
    emit projectChanged();
    return true;
  }
  lastError_ = QStringLiteral("无可用模型");
  return false;
}

bool ProjectService::moveObject(int fromIndex, int toIndex)
{
  if (fromIndex < 0 || fromIndex >= objectNames_.size())
    return false;
  if (toIndex < 0 || toIndex >= objectNames_.size())
    return false;
  if (fromIndex == toIndex)
    return true;

  // P0.5.3: 对齐上游 GUI_ObjectList::OnDrop 迭代 std::swap 实现对象重排序
  if (model_ && size_t(fromIndex) < model_->objects.size() && size_t(toIndex) < model_->objects.size())
  {
    const int delta = fromIndex < toIndex ? 1 : -1;
    for (int id = fromIndex; id != toIndex; id += delta)
      std::swap(model_->objects[size_t(id)], model_->objects[size_t(id + delta)]);
  }

  // Swap all parallel arrays at fromIndex ↔ toIndex
  std::swap(objectNames_[fromIndex], objectNames_[toIndex]);
  std::swap(objectModuleNames_[fromIndex], objectModuleNames_[toIndex]);
  std::swap(objectPrintableStates_[fromIndex], objectPrintableStates_[toIndex]);
  std::swap(objectVisibleStates_[fromIndex], objectVisibleStates_[toIndex]);
  if (fromIndex < objectPositions_.size() && toIndex < objectPositions_.size()) {
    std::swap(objectPositions_[fromIndex], objectPositions_[toIndex]);
    std::swap(objectRotations_[fromIndex], objectRotations_[toIndex]);
    std::swap(objectScales_[fromIndex], objectScales_[toIndex]);
  }

  // Update per-plate instance membership: swap fromIndex ↔ toIndex in every plate.
  if (m_plateList) {
    for (int pi = 0; pi < m_plateList->plateCount(); ++pi) {
      OWzx::PartPlate *p = m_plateList->plate(pi);
      if (!p) continue;
      // Snapshot then rebuild the swapped membership (cannot mutate set in place).
      std::set<std::pair<int,int>> rebuilt;
      for (const auto &pair : p->objToInstanceSet()) {
        std::pair<int,int> swapped = pair;
        if (pair.first == fromIndex) swapped.first = toIndex;
        else if (pair.first == toIndex) swapped.first = fromIndex;
        rebuilt.insert(swapped);
      }
      p->clearInstances();
      for (const auto &pair : rebuilt)
        p->addInstance(pair.first, pair.second);
    }
  }

  // Swap per-object scoped overrides
  if (m_mockObjectOverrides.contains(fromIndex) || m_mockObjectOverrides.contains(toIndex)) {
    auto fromOverrides = m_mockObjectOverrides.take(fromIndex);
    auto toOverrides = m_mockObjectOverrides.take(toIndex);
    if (!fromOverrides.isEmpty()) m_mockObjectOverrides[toIndex] = fromOverrides;
    if (!toOverrides.isEmpty()) m_mockObjectOverrides[fromIndex] = toOverrides;
  }

  emit projectChanged();
  return true;
}

// ── v3.0 Phase 16 (D-05): per-plate settings re-backed on PartPlate ──

int ProjectService::plateBedType(int plateIndex) const
{
  const OWzx::PartPlate *p = m_plateList ? m_plateList->plate(plateIndex) : nullptr;
  return p ? p->bedType() : 0;
}

bool ProjectService::setPlateBedType(int plateIndex, int bedType)
{
  OWzx::PartPlate *p = m_plateList ? m_plateList->plate(plateIndex) : nullptr;
  if (!p) return false;
  // Q11-④ rework: bed type is a real libslic3r BedType consumed by slicing
  // (get_bed_temp_key selects the bed-temperature key from it) and written
  // to 3MF via ConfigOptionEnum<BedType>::serialize(), which indexes the
  // 6-entry enum_names array with the raw value under only a debug assert
  // (Config.hpp:2049-2054). btCount=7 is a sentinel, not a legal value
  // (PrintConfig.hpp:404-412) — reject anything outside [0, btCount]
  // instead of writing an out-of-bounds enum.
  if (bedType < 0 || bedType >= int(Slic3r::BedType::btCount))
    return false;
  p->setBedType(bedType);
  // v5.16 (PLATE-01): sync the plate's DynamicPrintConfig so slicing consumes
  // the bed type (SliceService merges plate config; upstream applies
  // plate->config() in BackgroundSlicingProcess). Mirrors the 3MF write side
  // (buildPlateDataList) — curr_bed_type is a coEnum so setInt is valid.
  if (auto *opt = p->config().option("curr_bed_type", true))
    opt->setInt(bedType);
  emit projectChanged();
  return true;
}

QVariant ProjectService::plateConfigValue(int plateIndex, const QString &key) const
{
  const OWzx::PartPlate *p = m_plateList ? m_plateList->plate(plateIndex) : nullptr;
  if (!p) return {};
  const std::string k = key.toStdString();
  if (const auto *opt = p->config().option<Slic3r::ConfigOptionInts>(k.c_str())) {
    QVariantList list;
    for (int v : opt->values) list.append(v);
    return list;
  }
  if (const auto *opt = p->config().option<Slic3r::ConfigOptionBool>(k.c_str()))
    return opt->value;
  if (const auto *opt = p->config().option(k.c_str())) {
    try { return opt->getInt(); } catch (...) { return opt->serialize().c_str(); }
  }
  return {};
}

int ProjectService::platePrintSequence(int plateIndex) const
{
  const OWzx::PartPlate *p = m_plateList ? m_plateList->plate(plateIndex) : nullptr;
  return p ? p->printSequence() : 0;
}

bool ProjectService::setPlatePrintSequence(int plateIndex, int seq)
{
  OWzx::PartPlate *p = m_plateList ? m_plateList->plate(plateIndex) : nullptr;
  if (!p || seq < 0 || seq > 2) return false;
  p->setPrintSequence(seq);
  syncPlatePrintSequenceConfig(p->config(), seq);
  emit projectChanged();
  return true;
}

int ProjectService::plateSpiralMode(int plateIndex) const
{
  const OWzx::PartPlate *p = m_plateList ? m_plateList->plate(plateIndex) : nullptr;
  return p ? p->spiralMode() : 0;
}

bool ProjectService::setPlateSpiralMode(int plateIndex, int mode)
{
  OWzx::PartPlate *p = m_plateList ? m_plateList->plate(plateIndex) : nullptr;
  if (!p || mode < int(OWzx::PlateSpiralMode::Default) || mode > int(OWzx::PlateSpiralMode::Off))
    return false;
  p->setSpiralMode(mode);
  emit projectChanged();
  return true;
}

// Both Open Project and ordinary 3MF import rebuild plates. Restore the
// presentation fields and the config consumed by SliceConfigBuilder together.
void ProjectService::restorePlateOptions(OWzx::PartPlate &plate, int index) const
{
  auto &config = plate.config();
  if (index < pendingPlateLocked_.size())
    plate.setLocked(pendingPlateLocked_[index]);
  if (index < pendingPlateBedType_.size()) {
    const int bed = pendingPlateBedType_[index];
    plate.setBedType(bed);
    // btDefault is an absent override. Writing 0 would mask the preset bed.
    if (bed == int(Slic3r::BedType::btDefault))
      config.erase("curr_bed_type");
    else if (auto *opt = config.option("curr_bed_type", true))
      opt->setInt(bed);
  }
  if (index < pendingPlatePrintSeq_.size()) {
    plate.setPrintSequence(pendingPlatePrintSeq_[index]);
    syncPlatePrintSequenceConfig(config, plate.printSequence());
  }
  if (index < pendingPlateSpiral_.size())
    plate.setSpiralMode(pendingPlateSpiral_[index]);
  if (index < pendingPlateFirstLayerSeq_.size() || index < pendingPlateOtherLayersSeq_.size())
    restorePlateLayerSequences(plate, pendingPlateFirstLayerSeq_.value(index),
                               pendingPlateOtherLayersSeq_.value(index),
                               pendingPlateOtherLayersSeqNums_.value(index));
}

namespace {
std::vector<int> defaultFilamentOrder(int count)
{
  std::vector<int> order;
  order.reserve(size_t(count));
  for (int i = 1; i <= count; ++i)
    order.push_back(i);
  return order;
}

bool readFilamentOrder(const QVariantList &values, std::vector<int> &order)
{
  if (values.isEmpty())
    return false;
  order.reserve(values.size());
  for (const QVariant &value : values) {
    bool ok = false;
    const int id = value.toInt(&ok);
    if (!ok || id < 1 || std::find(order.begin(), order.end(), id) != order.end())
      return false;
    order.push_back(id);
  }
  return true;
}
} // namespace

// ── 首层耗材顺序（对齐上游 first_layer_print_sequence）──

int ProjectService::plateFirstLayerSeqChoice(int plateIndex) const
{
  const OWzx::PartPlate *p = m_plateList ? m_plateList->plate(plateIndex) : nullptr;
  return p ? p->firstLayerSeqChoice() : 0;
}

bool ProjectService::setPlateFirstLayerSeqChoice(int plateIndex, int choice)
{
  OWzx::PartPlate *p = m_plateList ? m_plateList->plate(plateIndex) : nullptr;
  if (!p || (choice != 0 && choice != 1)) return false;
  p->setFirstLayerSeqChoice(choice);
  if (choice == 1 && p->firstLayerSeqOrder().empty())
    p->setFirstLayerSeqOrder(defaultFilamentOrder(plateExtruderCount(plateIndex)));
  writePlateLayerSequences(p->config(), *p);
  emit projectChanged();
  return true;
}

QVariantList ProjectService::plateFirstLayerSeqOrder(int plateIndex) const
{
  QVariantList result;
  const OWzx::PartPlate *p = m_plateList ? m_plateList->plate(plateIndex) : nullptr;
  if (p)
    for (int v : p->firstLayerSeqOrder())
      result.append(v);
  return result;
}

bool ProjectService::setPlateFirstLayerSeqOrder(int plateIndex, const QVariantList &order)
{
  OWzx::PartPlate *p = m_plateList ? m_plateList->plate(plateIndex) : nullptr;
  if (!p) return false;
  std::vector<int> intOrder;
  if (!readFilamentOrder(order, intOrder))
    return false;
  p->setFirstLayerSeqOrder(std::move(intOrder));
  writePlateLayerSequences(p->config(), *p);
  emit projectChanged();
  return true;
}

// ── 其他层耗材顺序（对齐上游 other_layers_print_sequence + LayerPrintSequence）──

int ProjectService::plateOtherLayersSeqChoice(int plateIndex) const
{
  const OWzx::PartPlate *p = m_plateList ? m_plateList->plate(plateIndex) : nullptr;
  return p ? p->otherLayersSeqChoice() : 0;
}

bool ProjectService::setPlateOtherLayersSeqChoice(int plateIndex, int choice)
{
  OWzx::PartPlate *p = m_plateList ? m_plateList->plate(plateIndex) : nullptr;
  if (!p || (choice != 0 && choice != 1)) return false;
  p->setOtherLayersSeqChoice(choice);
  writePlateLayerSequences(p->config(), *p);
  emit projectChanged();
  return true;
}

int ProjectService::plateOtherLayersSeqCount(int plateIndex) const
{
  const OWzx::PartPlate *p = m_plateList ? m_plateList->plate(plateIndex) : nullptr;
  return p ? int(p->otherLayersSeqEntries().size()) : 0;
}

int ProjectService::plateOtherLayersSeqBegin(int plateIndex, int entryIndex) const
{
  const OWzx::PartPlate *p = m_plateList ? m_plateList->plate(plateIndex) : nullptr;
  if (!p) return 2;
  const auto &entries = p->otherLayersSeqEntries();
  if (entryIndex < 0 || entryIndex >= int(entries.size())) return 2;
  return entries[size_t(entryIndex)].beginLayer;
}

int ProjectService::plateOtherLayersSeqEnd(int plateIndex, int entryIndex) const
{
  const OWzx::PartPlate *p = m_plateList ? m_plateList->plate(plateIndex) : nullptr;
  if (!p) return 100;
  const auto &entries = p->otherLayersSeqEntries();
  if (entryIndex < 0 || entryIndex >= int(entries.size())) return 100;
  return entries[size_t(entryIndex)].endLayer;
}

QVariantList ProjectService::plateOtherLayersSeqOrder(int plateIndex, int entryIndex) const
{
  QVariantList result;
  const OWzx::PartPlate *p = m_plateList ? m_plateList->plate(plateIndex) : nullptr;
  if (!p) return result;
  const auto &entries = p->otherLayersSeqEntries();
  if (entryIndex >= 0 && entryIndex < int(entries.size()))
    for (int v : entries[size_t(entryIndex)].extruderOrder)
      result.append(v);
  return result;
}

bool ProjectService::addPlateOtherLayersSeqEntry(int plateIndex, int beginLayer, int endLayer)
{
  OWzx::PartPlate *p = m_plateList ? m_plateList->plate(plateIndex) : nullptr;
  if (!p) return false;
  if (beginLayer < 2) beginLayer = 2; // 对齐上游：begin_layer 必须 >= 2
  if (endLayer < beginLayer) endLayer = beginLayer;
  OWzx::LayerSeqEntry entry;
  entry.beginLayer = beginLayer;
  entry.endLayer = endLayer;
  auto entries = p->otherLayersSeqEntries();
  // All groups must have equal lengths for ParameterUtils. Imported plates
  // may carry non-contiguous IDs after a virtual-filament remap.
  entry.extruderOrder = entries.empty() ? defaultFilamentOrder(plateExtruderCount(plateIndex))
                                        : entries.back().extruderOrder;
  std::sort(entry.extruderOrder.begin(), entry.extruderOrder.end());
  entries.push_back(std::move(entry));
  // 自动排序（对齐上游 auto-sort）
  std::sort(entries.begin(), entries.end(),
            [](const OWzx::LayerSeqEntry &a, const OWzx::LayerSeqEntry &b) {
              return a.beginLayer < b.beginLayer;
            });
  p->setOtherLayersSeqEntries(std::move(entries));
  writePlateLayerSequences(p->config(), *p);
  emit projectChanged();
  return true;
}

bool ProjectService::removePlateOtherLayersSeqEntry(int plateIndex, int entryIndex)
{
  OWzx::PartPlate *p = m_plateList ? m_plateList->plate(plateIndex) : nullptr;
  if (!p) return false;
  auto entries = p->otherLayersSeqEntries();
  if (entryIndex < 0 || entryIndex >= int(entries.size())) return false;
  entries.erase(entries.begin() + entryIndex);
  p->setOtherLayersSeqEntries(std::move(entries));
  writePlateLayerSequences(p->config(), *p);
  emit projectChanged();
  return true;
}

bool ProjectService::setPlateOtherLayersSeqRange(int plateIndex, int entryIndex, int beginLayer, int endLayer)
{
  OWzx::PartPlate *p = m_plateList ? m_plateList->plate(plateIndex) : nullptr;
  if (!p) return false;
  auto entries = p->otherLayersSeqEntries();
  if (entryIndex < 0 || entryIndex >= int(entries.size())) return false;
  if (beginLayer < 2) beginLayer = 2;
  if (endLayer < beginLayer) endLayer = beginLayer;
  entries[size_t(entryIndex)].beginLayer = beginLayer;
  entries[size_t(entryIndex)].endLayer = endLayer;
  // 自动排序
  std::sort(entries.begin(), entries.end(),
            [](const OWzx::LayerSeqEntry &a, const OWzx::LayerSeqEntry &b) {
              return a.beginLayer < b.beginLayer;
            });
  p->setOtherLayersSeqEntries(std::move(entries));
  writePlateLayerSequences(p->config(), *p);
  emit projectChanged();
  return true;
}

bool ProjectService::setPlateOtherLayersSeqOrder(int plateIndex, int entryIndex, const QVariantList &order)
{
  OWzx::PartPlate *p = m_plateList ? m_plateList->plate(plateIndex) : nullptr;
  if (!p) return false;
  auto entries = p->otherLayersSeqEntries();
  if (entryIndex < 0 || entryIndex >= int(entries.size())) return false;
  std::vector<int> intOrder;
  if (!readFilamentOrder(order, intOrder) ||
      (entries.size() > 1 && intOrder.size() != entries[size_t(entryIndex)].extruderOrder.size()))
    return false;
  entries[size_t(entryIndex)].extruderOrder = std::move(intOrder);
  p->setOtherLayersSeqEntries(std::move(entries));
  writePlateLayerSequences(p->config(), *p);
  emit projectChanged();
  return true;
}

int ProjectService::plateExtruderCount(int plateIndex) const
{
  if (!m_activeFilamentColours.isEmpty())
    return int(m_activeFilamentColours.size());
  if (const auto *config = plateDynamicConfig(plateIndex))
    if (const auto *colors = config->option<Slic3r::ConfigOptionStrings>("filament_colour"))
      return std::max(1, int(colors->values.size()));
  return 1;
}

QString ProjectService::plateThumbnailBase64(int plateIndex) const
{
  if (!m_plateList) return {};
  const OWzx::PartPlate *p = m_plateList->plate(plateIndex);
  if (!p || !p->hasThumbnail()) return {};  // empty -- no fake placeholder
  const QImage img = p->thumbnail();
  if (img.isNull()) return {};
  // Rail and preview bindings often request the same PNG several times
  // per frame. The image key follows the pixels across plate reorders and
  // changes on mutation. Keep only bounded, encoded values on this thread.
  static thread_local QCache<qint64, QString> encoded(4 * 1024 * 1024);
  const auto key = img.cacheKey();
  if (const auto *cached = encoded.object(key))
    return *cached;
  QByteArray ba;
  QBuffer buf(&ba);
  buf.open(QIODevice::WriteOnly);
  // Phase 98 REVIEW W-1: guard the encode return so a failed PNG save returns
  // empty (no fake/broken base64 placeholder) -- honors the phase contract.
  if (!img.save(&buf, "PNG")) return {};
  const QString payload = QString::fromLatin1(ba.toBase64());
  encoded.insert(key, new QString(payload), payload.size() * sizeof(QChar));
  return payload;
}

QImage ProjectService::plateThumbnailImage(int plateIndex) const
{
  if (!m_plateList) return {};
  const OWzx::PartPlate *p = m_plateList->plate(plateIndex);
  if (!p) return {};
  const QImage img = p->thumbnail();
  return img.isNull() ? QImage() : img;
}

// Phase 156 (CLOS-03): runtime thumbnail WRITE path — the inverse of
// plateThumbnailBase64 above. Decodes a base64 PNG (with or without the
// `data:image/png;base64,` prefix) into a QImage and routes it into
// PartPlate::setThumbnail for the given plate. This is what the QML capture
// handler calls to persist captured bytes for non-current plates (the gap
// that forced Phase 151 to ship persisted-only).
bool ProjectService::setPlateThumbnailFromBase64(int plateIndex, const QString &base64)
{
  if (!m_plateList || base64.isEmpty()) return false;
  OWzx::PartPlate *p = m_plateList->plate(plateIndex);
  if (!p) return false;

  // Strip the optional `data:image/png;base64,` prefix that QML thumbnail
  // sources typically carry (and that our own deliverThumbnail emits).
  QByteArray raw = base64.toUtf8();
  const int comma = raw.indexOf(',');
  if (comma >= 0 && comma < 64) raw = raw.mid(comma + 1);

  const QByteArray pngBytes = QByteArray::fromBase64(raw);
  if (pngBytes.isEmpty()) return false;
  QImage img;
  if (!img.loadFromData(pngBytes, "PNG") || img.isNull()) return false;

  p->setThumbnail(img);
  // G-04: the no_light variant is the SAME image by construction -- the Qt6
  // RHI pipeline is unlit end to end (rhi_viewport.frag passes vertex color
  // straight through, no lighting term), so the regular capture already IS
  // the "no scene lighting" rendering upstream generates as a separate pass
  // (Plater.cpp:12051-12063). Persisting it here keeps the no_light family
  // populated in the saved 3MF without a second render pass. The picking
  // variant needs per-object flat colors and stays unimplemented (see
  // 15.7) -- it is saved as an invalid placeholder the writer skips.
  p->setNoLightThumbnail(img);
  // NOTE: no projectChanged() here — this is a high-frequency capture-result
  // write; the caller (PreparePage.qml capture handler) is responsible for
  // triggering any UI refresh (plate cards re-bind on the next paint).
  return true;
}

bool ProjectService::setPlatePickThumbnailFromBase64(int plateIndex, const QString &base64)
{
  if (!m_plateList || base64.isEmpty()) return false;
  OWzx::PartPlate *p = m_plateList->plate(plateIndex);
  if (!p) return false;

  // Strip the optional `data:image/png;base64,` prefix that QML thumbnail
  // sources typically carry (and that our own deliverThumbnail emits).
  QByteArray raw = base64.toUtf8();
  const int comma = raw.indexOf(',');
  if (comma >= 0 && comma < 64) raw = raw.mid(comma + 1);

  const QByteArray pngBytes = QByteArray::fromBase64(raw);
  if (pngBytes.isEmpty()) return false;
  QImage img;
  if (!img.loadFromData(pngBytes, "PNG") || img.isNull()) return false;

    p->setPickThumbnail(img);
  // G-04: the no_light variant is the SAME image by construction -- the Qt6
  // RHI pipeline is unlit end to end (rhi_viewport.frag passes vertex color
  // straight through, no lighting term), so the regular capture already IS
  // the "no scene lighting" rendering upstream generates as a separate pass
  // (Plater.cpp:12051-12063). Persisting it here keeps the no_light family
  // populated in the saved 3MF without a second render pass. The picking
  // variant needs per-object flat colors and stays unimplemented (see
  // 15.7) -- it is saved as an invalid placeholder the writer skips.
  p->setNoLightThumbnail(img);
  // NOTE: no projectChanged() here — this is a high-frequency capture-result
  // write; the caller (PreparePage.qml capture handler) is responsible for
  // triggering any UI refresh (plate cards re-bind on the next paint).
  return true;
}

int ProjectService::duplicateObject(int sourceIndex)
{
  if (loading_)
  {
    lastError_ = tr("加载中，无法复制对象");
    emit projectChanged();
    return -1;
  }

  if (sourceIndex < 0 || sourceIndex >= objectNames_.size())
  {
    lastError_ = tr("复制失败：对象索引无效");
    emit projectChanged();
    return -1;
  }

  try
  {
    if (!model_ || size_t(sourceIndex) >= model_->objects.size() || !model_->objects[size_t(sourceIndex)])
    {
      lastError_ = tr("复制失败：模型对象无效");
      emit projectChanged();
      return -1;
    }

    auto *srcObj = model_->objects[size_t(sourceIndex)];

    // 对齐上游 Plater::clone_selection → Selection::paste_objects_from_clipboard
    // 深拷贝 ModelObject（含所有 volumes、config），并偏移新实例位置
    auto *newObj = model_->add_object(*srcObj);
    newObj->name = srcObj->name + " " + QObject::tr("(副本)").toStdString();

    // 给新对象的所有实例增加 X 偏移（匹配上游 find_displacements 的 20mm 间距）
    const double cloneOffset = 20.0;
    for (auto *inst : newObj->instances)
    {
      if (!inst)
        continue;
      inst->set_offset(Slic3r::Vec3d(
          inst->get_offset(Slic3r::X) + cloneOffset,
          inst->get_offset(Slic3r::Y),
          inst->get_offset(Slic3r::Z)));
    }

    // 重建元数据 -- S5: single converged mirror rebuild.
    syncObjectMetadataMirrors();

    // Register the clone's instances on the current plate. Mirrors the
    // non-lib branch below and upstream paste_objects_from_clipboard: a
    // duplicated object lands on the plate it was duplicated from. Without
    // this, plate membership drifts (selectSourceObject/plate views lose the
    // clone until the next full membership rebuild).
    if (m_plateList) {
      OWzx::PartPlate *cur = m_plateList->currentPlate();
      if (cur) {
        const int cloneIndex = int(model_->objects.size()) - 1;
        for (size_t j = 0; j < newObj->instances.size(); ++j)
          cur->addInstance(cloneIndex, int(j));
      }
    }

    const int newIndex = int(model_->objects.size()) - 1;

    modelCount_ = objectNames_.size();
    lastError_.clear();
    emit projectChanged();
    emit plateDataLoaded(m_plateList ? m_plateList->plateCount() : 0);
    return newIndex;
  }
  catch (const std::exception &ex)
  {
    lastError_ = QString::fromStdString(ex.what());
    emit projectChanged();
    return -1;
  }
  catch (...)
  {
    lastError_ = tr("复制失败：未知错误");
    emit projectChanged();
    return -1;
  }
}

QList<int> ProjectService::splitObject(int objectIndex)
{
  QList<int> newIndices;

  if (loading_)
  {
    lastError_ = tr("加载中，无法拆分对象");
    emit projectChanged();
    return newIndices;
  }

  if (objectIndex < 0 || objectIndex >= objectNames_.size())
  {
    lastError_ = tr("拆分失败：对象索引无效");
    emit projectChanged();
    return newIndices;
  }

  try
  {
    if (!model_ || size_t(objectIndex) >= model_->objects.size() || !model_->objects[size_t(objectIndex)])
    {
      lastError_ = tr("拆分失败：模型对象无效");
      emit projectChanged();
      return newIndices;
    }

    auto *obj = model_->objects[size_t(objectIndex)];

    // Clone only the target object (shares mesh via shared_ptr) rather than
    // deep-cloning the entire Model with every other object on the plate.
    Slic3r::Model tempModel;
    auto *tempObj = tempModel.add_object(*obj);

    Slic3r::ModelObjectPtrs newObjects;
    // 8b93cc5df: split takes remap_paint (upstream Plater.cpp:8583 passes
    // the "keep_painting" preference, which defaults to false when unset;
    // our integration exposes no such preference, so the unset default
    // applies).
    tempObj->split(&newObjects, /*remap_paint=*/false);

    // 对齐上游：如果只有一个结果，表示无法拆分
    if (newObjects.size() <= 1)
    {
      // G-05: the object cannot be split -- surface it to the user instead of
      // silently succeeding (upstream warning_catcher, Plater.cpp:5107
      // "The selected object couldn't be split.").
      lastError_ = tr("无法拆分：所选对象没有可分割的多个部分");
      emit projectChanged();
      return newIndices;
    }

    // 对齐上游：移除原对象
    model_->delete_object(size_t(objectIndex));

    // R-P1.C: rebuild per-plate membership exactly like deleteObject -- the
    // removed index must drop and every higher index shift down (upstream
    // Plater::priv::remove() does this; without it every object after the
    // split one stayed a member of the WRONG plates).
    if (m_plateList && m_plateList->plateCount() > 0) {
      for (int pi = 0; pi < m_plateList->plateCount(); ++pi) {
        OWzx::PartPlate *p = m_plateList->plate(pi);
        if (!p) continue;
        std::set<std::pair<int,int>> rebuilt;
        for (const auto &pair : p->objToInstanceSet()) {
          if (pair.first == objectIndex) continue;
          int adjusted = pair.first > objectIndex ? pair.first - 1 : pair.first;
          rebuilt.insert({adjusted, pair.second});
        }
        p->clearInstances();
        for (const auto &pair : rebuilt)
          p->addInstance(pair.first, pair.second);
      }
    }

    // R-P1.C: shift the scoped stores with the mirrors (the split object's
    // entries are dropped; its parts start fresh).
    {
      QHash<int, QHash<QString, QVariant>> shiftedOverrides;
      for (auto it = m_mockObjectOverrides.constBegin(); it != m_mockObjectOverrides.constEnd(); ++it) {
        if (it.key() == objectIndex) continue;
        shiftedOverrides[(it.key() > objectIndex) ? it.key() - 1 : it.key()] = it.value();
      }
      m_mockObjectOverrides = shiftedOverrides;

      QHash<int, QHash<QString, QVariant>> shiftedVolOverrides;
      for (auto it = m_mockVolumeOverrides.constBegin(); it != m_mockVolumeOverrides.constEnd(); ++it) {
        const int obj = it.key() >> 16;
        if (obj == objectIndex) continue;
        const int adjusted = (obj > objectIndex) ? obj - 1 : obj;
        shiftedVolOverrides[(adjusted << 16) | (it.key() & 0xFFFF)] = it.value();
      }
      m_mockVolumeOverrides = shiftedVolOverrides;
    }

    // 将拆分后的新对象添加到真实 model_
    int addedParts = 0;
    for (auto *newObj : newObjects)
    {
      if (!newObj)
        continue;
      model_->add_object(*newObj);
      ++addedParts;

      // 将新对象加入当前 plate
      if (m_plateList) {
        OWzx::PartPlate *cur = m_plateList->currentPlate();
        if (cur) cur->addInstance(int(model_->objects.size()) - 1, 0);
      }
    }
    // R-P1.C (review followup): the split() outputs are OWNED by tempModel --
    // ModelObject's destructor is private and the copy-constructed tempModel
    // registered them via Model::add_object during split (Model.cpp:1952), so
    // tempModel's destructor frees them. Do NOT delete them here (C2248 /
    // double-free); upstream relies on the clone's destructor the same way.

    // 重建元数据 -- S5: single converged mirror rebuild (also seeds the
    // transform mirrors; the old split copy never did and needed a
    // syncTransformsFromModel() patch-up).
    syncObjectMetadataMirrors();

    // R-P1.C: the split parts are APPENDED (upstream load_model_objects) --
    // they are the LAST `addedParts` objects, not everything from
    // objectIndex on.
    const int firstNew = int(model_->objects.size()) - addedParts;
    for (int i = firstNew; i < int(model_->objects.size()); ++i)
      newIndices.append(i);

    lastError_.clear();
    emit projectChanged();
    return newIndices;
  }
  catch (const std::exception &ex)
  {
    lastError_ = QString::fromStdString(ex.what());
    emit projectChanged();
    return newIndices;
  }
  catch (...)
  {
    lastError_ = tr("拆分失败：未知错误");
    emit projectChanged();
    return newIndices;
  }
}

int ProjectService::addObject(const QString &name)
{
  if (loading_)
  {
    lastError_ = tr("加载中，无法添加对象");
    emit projectChanged();
    return -1;
  }

  // 真实模式：通过 libslic3r Model 添加空对象
  try
  {
    if (!model_)
    {
      model_ = new Slic3r::Model();
      model_->add_default_instances();
    }
    auto *obj = model_->add_object();
    obj->name = name.toStdString();
    obj->module_name = "default";
    auto *inst = obj->add_instance();
    inst->set_offset(Slic3r::Vec3d(0, 0, 0));

    // 重建元数据 -- S5: single converged mirror rebuild (this copy drifted:
    // empty object names became "" instead of the "对象 %1" fallback, and
    // the visible mirror was hardcoded true instead of tracking printable).
    syncObjectMetadataMirrors();

    const int newIndex = int(model_->objects.size()) - 1;
    if (m_plateList)
    {
      if (OWzx::PartPlate *cur = m_plateList->currentPlate())
        cur->addInstance(newIndex, 0);
      emit plateDataLoaded(m_plateList->plateCount());
    }
    modelCount_ = objectNames_.size();
    emit projectChanged();
    return newIndex;
  }
  catch (const std::exception &ex)
  {
    lastError_ = QString::fromStdString(ex.what());
    emit projectChanged();
    return -1;
  }
}

QVector3D ProjectService::objectPosition(int index) const
{
  if (model_ && index >= 0 && size_t(index) < model_->objects.size() &&
      model_->objects[size_t(index)] && !model_->objects[size_t(index)]->instances.empty())
  {
    const auto *inst = model_->objects[size_t(index)]->instances.front();
    if (inst)
    {
    const auto off = inst->get_offset();
    // slic3r(X,Y,Z) → GL(AXES-ROT 旋转映射): GL.x=slic3r.x, GL.y=slic3r.z, GL.z=-slic3r.y
    return QVector3D(static_cast<float>(off.x()), static_cast<float>(off.z()), -static_cast<float>(off.y()));
    }
  }
  return (index >= 0 && index < objectPositions_.size()) ? objectPositions_[index] : QVector3D(0, 0, 0);
}

QVector3D ProjectService::objectRotation(int index) const
{
  if (model_ && index >= 0 && size_t(index) < model_->objects.size() &&
      model_->objects[size_t(index)] && !model_->objects[size_t(index)]->instances.empty())
  {
    const auto *inst = model_->objects[size_t(index)]->instances.front();
    if (inst)
    {
      const auto rot = inst->get_rotation(); // radians in slic3r space
      return QVector3D(
        qRadiansToDegrees(static_cast<float>(rot.x())),
        qRadiansToDegrees(static_cast<float>(rot.y())),
        qRadiansToDegrees(static_cast<float>(rot.z())));
    }
  }
  return (index >= 0 && index < objectRotations_.size()) ? objectRotations_[index] : QVector3D(0, 0, 0);
}

QVector3D ProjectService::objectScale(int index) const
{
  if (model_ && index >= 0 && size_t(index) < model_->objects.size() &&
      model_->objects[size_t(index)] && !model_->objects[size_t(index)]->instances.empty())
  {
    const auto *inst = model_->objects[size_t(index)]->instances.front();
    if (inst)
    {
      const auto sc = inst->get_scaling_factor();
      return QVector3D(static_cast<float>(sc.x()), static_cast<float>(sc.y()), static_cast<float>(sc.z()));
    }
  }
  return (index >= 0 && index < objectScales_.size()) ? objectScales_[index] : QVector3D(1, 1, 1);
}

bool ProjectService::setObjectPosition(int index, float x, float y, float z)
{
  if (index < 0 || index >= objectNames_.size())
    return false;
  // P0.5.1: 写入真实 ModelInstance 并同步 Mock 数组
  if (model_ && size_t(index) < model_->objects.size() &&
      model_->objects[size_t(index)] && !model_->objects[size_t(index)]->instances.empty())
  {
    auto *inst = model_->objects[size_t(index)]->instances.front();
    if (inst)
    {
      // GL(AXES-ROT 旋转映射) → slic3r(X,Y,Z): slic3r.x=GL.x, slic3r.y=-GL.z, slic3r.z=GL.y
      inst->set_offset(Slic3r::Vec3d(x, -z, y));
      model_->objects[size_t(index)]->invalidate_bounding_box();
    }
  }
  while (objectPositions_.size() <= index)
    objectPositions_.append(QVector3D(0, 0, 0));
  objectPositions_[index] = QVector3D(x, y, z);
  emit projectChanged();
  return true;
}

bool ProjectService::setObjectRotation(int index, float x, float y, float z)
{
  if (index < 0 || index >= objectNames_.size())
    return false;
  if (model_ && size_t(index) < model_->objects.size() &&
      model_->objects[size_t(index)] && !model_->objects[size_t(index)]->instances.empty())
  {
    auto *inst = model_->objects[size_t(index)]->instances.front();
    if (inst)
    {
      // 角度 → 弧度
      inst->set_rotation(Slic3r::Vec3d(
        qDegreesToRadians(x), qDegreesToRadians(y), qDegreesToRadians(z)));
      model_->objects[size_t(index)]->invalidate_bounding_box();
    }
  }
  while (objectRotations_.size() <= index)
    objectRotations_.append(QVector3D(0, 0, 0));
  objectRotations_[index] = QVector3D(x, y, z);
  emit projectChanged();
  return true;
}

bool ProjectService::setObjectScale(int index, float x, float y, float z)
{
  if (index < 0 || index >= objectNames_.size())
    return false;
  if (model_ && size_t(index) < model_->objects.size() &&
      model_->objects[size_t(index)] && !model_->objects[size_t(index)]->instances.empty())
  {
    auto *inst = model_->objects[size_t(index)]->instances.front();
    if (inst)
    {
      inst->set_scaling_factor(Slic3r::Vec3d(x, y, z));
      model_->objects[size_t(index)]->invalidate_bounding_box();
    }
  }
  while (objectScales_.size() <= index)
    objectScales_.append(QVector3D(1, 1, 1));
  objectScales_[index] = QVector3D(x, y, z);
  emit projectChanged();
  return true;
}

bool ProjectService::setObjectScaleUniform(int index, float s)
{
  return setObjectScale(index, s, s, s);
}

// P15.11 (SIDEBAR-LOCAL-AXES): first-instance rotation as slic3r-frame Euler
// XYZ degrees. Upstream builds the sidebar hint orientation from the first
// selected volume's instance rotation matrix (Selection.cpp:2010-2013), so
// the query reads instances.front() like the other transform accessors.
QVector3D ProjectService::objectInstanceRotationDegrees(int objectIndex) const
{
  if (model_ && objectIndex >= 0 && size_t(objectIndex) < model_->objects.size() &&
      model_->objects[size_t(objectIndex)] &&
      !model_->objects[size_t(objectIndex)]->instances.empty())
  {
    const auto *inst = model_->objects[size_t(objectIndex)]->instances.front();
    if (inst)
    {
      const auto rot = inst->get_rotation(); // radians in slic3r space
      return QVector3D(
        qRadiansToDegrees(static_cast<float>(rot.x())),
        qRadiansToDegrees(static_cast<float>(rot.y())),
        qRadiansToDegrees(static_cast<float>(rot.z())));
    }
  }
  return (objectIndex >= 0 && objectIndex < objectRotations_.size())
             ? objectRotations_[objectIndex] : QVector3D(0, 0, 0);
}

// P15.11 (SIDEBAR-LOCAL-AXES): combined instance * volume rotation for a
// selected volume. Upstream composes instance then volume rotation matrices
// for the single-volume / single-modifier branch (Selection.cpp:2017-2020)
// and the composite is what the hint arrows orient on. Re-extracting the
// Euler angles keeps the same degrees representation as
// objectInstanceRotationDegrees. Mock mode stores no volume rotations, so it
// degrades to the instance rotation (identity volume = world axes preserved).
QVector3D ProjectService::objectVolumeRotationDegrees(int objectIndex, int volumeIndex) const
{
  if (model_ && objectIndex >= 0 && size_t(objectIndex) < model_->objects.size())
  {
    const auto *obj = model_->objects[size_t(objectIndex)];
    if (obj && !obj->instances.empty() && volumeIndex >= 0 &&
        size_t(volumeIndex) < obj->volumes.size() && obj->volumes[size_t(volumeIndex)])
    {
      const Slic3r::Transform3d orient =
          obj->instances.front()->get_transformation().get_rotation_matrix() *
          obj->volumes[size_t(volumeIndex)]->get_transformation().get_rotation_matrix();
      const auto rot = Slic3r::Geometry::extract_euler_angles(orient); // radians, slic3r frame
      return QVector3D(
        qRadiansToDegrees(static_cast<float>(rot.x())),
        qRadiansToDegrees(static_cast<float>(rot.y())),
        qRadiansToDegrees(static_cast<float>(rot.z())));
    }
  }
  return objectInstanceRotationDegrees(objectIndex);
}

QVector3D ProjectService::volumePosition(int objectIndex, int volumeIndex) const
{
  if (model_ && objectIndex >= 0 && size_t(objectIndex) < model_->objects.size())
  {
    const auto *obj = model_->objects[size_t(objectIndex)];
    if (obj && volumeIndex >= 0 && size_t(volumeIndex) < obj->volumes.size() &&
        obj->volumes[size_t(volumeIndex)])
    {
      const auto off = obj->volumes[size_t(volumeIndex)]->get_transformation().get_offset();
      return QVector3D(static_cast<float>(off.x()),
                       static_cast<float>(off.z()),
                       -static_cast<float>(off.y()));
    }
  }
  const int key = (objectIndex << 16) | (volumeIndex & 0xFFFF);
  const auto &ov = m_mockVolumeOverrides.value(key);
  return QVector3D(ov.value(QStringLiteral("__posX"), 0.0f).toFloat(),
                   ov.value(QStringLiteral("__posY"), 0.0f).toFloat(),
                   ov.value(QStringLiteral("__posZ"), 0.0f).toFloat());
}

QVector3D ProjectService::volumeRotation(int objectIndex, int volumeIndex) const
{
  if (model_ && objectIndex >= 0 && size_t(objectIndex) < model_->objects.size())
  {
    const auto *obj = model_->objects[size_t(objectIndex)];
    if (obj && volumeIndex >= 0 && size_t(volumeIndex) < obj->volumes.size() &&
        obj->volumes[size_t(volumeIndex)])
    {
      const auto rot = obj->volumes[size_t(volumeIndex)]->get_transformation().get_rotation();
      return QVector3D(qRadiansToDegrees(static_cast<float>(rot.x())),
                       qRadiansToDegrees(static_cast<float>(rot.y())),
                       qRadiansToDegrees(static_cast<float>(rot.z())));
    }
  }
  const int key = (objectIndex << 16) | (volumeIndex & 0xFFFF);
  const auto &ov = m_mockVolumeOverrides.value(key);
  return QVector3D(ov.value(QStringLiteral("__rotX"), 0.0f).toFloat(),
                   ov.value(QStringLiteral("__rotY"), 0.0f).toFloat(),
                   ov.value(QStringLiteral("__rotZ"), 0.0f).toFloat());
}

QVector3D ProjectService::volumeScale(int objectIndex, int volumeIndex) const
{
  if (model_ && objectIndex >= 0 && size_t(objectIndex) < model_->objects.size())
  {
    const auto *obj = model_->objects[size_t(objectIndex)];
    if (obj && volumeIndex >= 0 && size_t(volumeIndex) < obj->volumes.size() &&
        obj->volumes[size_t(volumeIndex)])
    {
      const auto sc = obj->volumes[size_t(volumeIndex)]->get_transformation().get_scaling_factor();
      return QVector3D(static_cast<float>(sc.x()),
                       static_cast<float>(sc.y()),
                       static_cast<float>(sc.z()));
    }
  }
  const int key = (objectIndex << 16) | (volumeIndex & 0xFFFF);
  const auto &ov = m_mockVolumeOverrides.value(key);
  return QVector3D(ov.value(QStringLiteral("__scaleX"), 1.0f).toFloat(),
                   ov.value(QStringLiteral("__scaleY"), 1.0f).toFloat(),
                   ov.value(QStringLiteral("__scaleZ"), 1.0f).toFloat());
}

bool ProjectService::setVolumePosition(int objectIndex, int volumeIndex, float x, float y, float z)
{
  if (objectIndex < 0 || objectIndex >= objectNames_.size() || volumeIndex < 0)
    return false;
  if (model_ && size_t(objectIndex) < model_->objects.size())
  {
    auto *obj = model_->objects[size_t(objectIndex)];
    if (!obj || size_t(volumeIndex) >= obj->volumes.size() || !obj->volumes[size_t(volumeIndex)])
      return false;
    obj->volumes[size_t(volumeIndex)]->set_offset(Slic3r::Vec3d(x, -z, y));
    obj->invalidate_bounding_box();
  }
  const int key = (objectIndex << 16) | (volumeIndex & 0xFFFF);
  auto &ov = m_mockVolumeOverrides[key];
  ov[QStringLiteral("__posX")] = x;
  ov[QStringLiteral("__posY")] = y;
  ov[QStringLiteral("__posZ")] = z;
  emit projectChanged();
  return true;
}

bool ProjectService::setVolumeRotation(int objectIndex, int volumeIndex, float x, float y, float z)
{
  if (objectIndex < 0 || objectIndex >= objectNames_.size() || volumeIndex < 0)
    return false;
  if (model_ && size_t(objectIndex) < model_->objects.size())
  {
    auto *obj = model_->objects[size_t(objectIndex)];
    if (!obj || size_t(volumeIndex) >= obj->volumes.size() || !obj->volumes[size_t(volumeIndex)])
      return false;
    obj->volumes[size_t(volumeIndex)]->set_rotation(Slic3r::Vec3d(
        qDegreesToRadians(x), qDegreesToRadians(y), qDegreesToRadians(z)));
    obj->invalidate_bounding_box();
  }
  const int key = (objectIndex << 16) | (volumeIndex & 0xFFFF);
  auto &ov = m_mockVolumeOverrides[key];
  ov[QStringLiteral("__rotX")] = x;
  ov[QStringLiteral("__rotY")] = y;
  ov[QStringLiteral("__rotZ")] = z;
  emit projectChanged();
  return true;
}

bool ProjectService::setVolumeScale(int objectIndex, int volumeIndex, float x, float y, float z)
{
  if (objectIndex < 0 || objectIndex >= objectNames_.size() || volumeIndex < 0)
    return false;
  if (model_ && size_t(objectIndex) < model_->objects.size())
  {
    auto *obj = model_->objects[size_t(objectIndex)];
    if (!obj || size_t(volumeIndex) >= obj->volumes.size() || !obj->volumes[size_t(volumeIndex)])
      return false;
    obj->volumes[size_t(volumeIndex)]->set_scaling_factor(Slic3r::Vec3d(x, y, z));
    obj->invalidate_bounding_box();
  }
  const int key = (objectIndex << 16) | (volumeIndex & 0xFFFF);
  auto &ov = m_mockVolumeOverrides[key];
  ov[QStringLiteral("__scaleX")] = x;
  ov[QStringLiteral("__scaleY")] = y;
  ov[QStringLiteral("__scaleZ")] = z;
  emit projectChanged();
  return true;
}

QVector3D ProjectService::objectRotationByQuaternion(int objectIndex) const
{
  if (model_ && objectIndex >= 0 && size_t(objectIndex) < model_->objects.size() &&
      model_->objects[size_t(objectIndex)] && !model_->objects[size_t(objectIndex)]->instances.empty())
  {
    const auto *inst = model_->objects[size_t(objectIndex)]->instances.front();
    if (inst)
    {
      const Slic3r::Vec3d rot = inst->get_transformation().get_rotation_by_quaternion();
      return QVector3D(qRadiansToDegrees(static_cast<float>(rot.x())),
                       qRadiansToDegrees(static_cast<float>(rot.y())),
                       qRadiansToDegrees(static_cast<float>(rot.z())));
    }
  }
  return objectRotation(objectIndex);
}

QVector3D ProjectService::volumeRotationByQuaternion(int objectIndex, int volumeIndex) const
{
  if (model_ && objectIndex >= 0 && size_t(objectIndex) < model_->objects.size())
  {
    const auto *obj = model_->objects[size_t(objectIndex)];
    if (obj && volumeIndex >= 0 && size_t(volumeIndex) < obj->volumes.size() &&
        obj->volumes[size_t(volumeIndex)])
    {
      const Slic3r::Vec3d rot = obj->volumes[size_t(volumeIndex)]->get_transformation().get_rotation_by_quaternion();
      return QVector3D(qRadiansToDegrees(static_cast<float>(rot.x())),
                       qRadiansToDegrees(static_cast<float>(rot.y())),
                       qRadiansToDegrees(static_cast<float>(rot.z())));
    }
  }
  return volumeRotation(objectIndex, volumeIndex);
}

QVector3D ProjectService::boundingBoxSizeInCS(int objectIndex, int volumeIndex,
                                              int coordSystem, bool unscaled) const
{
  if (objectIndex < 0 || objectIndex >= objectNames_.size())
    return QVector3D(0.0f, 0.0f, 0.0f);

  if (model_ && size_t(objectIndex) < model_->objects.size())
  {
    const auto *obj = model_->objects[size_t(objectIndex)];
    if (obj && !obj->instances.empty() && obj->instances.front())
    {
      const auto *inst = obj->instances.front();
      Slic3r::Geometry::Transformation instTrafo = inst->get_transformation();
      if (unscaled && volumeIndex < 0)
        instTrafo.reset_scaling_factor();

      Slic3r::Transform3d basisTrafo = Slic3r::Transform3d::Identity();
      if (coordSystem == 1)
      {
        basisTrafo = instTrafo.get_rotation_matrix();
      }
      else if (coordSystem == 2)
      {
        if (volumeIndex >= 0 && size_t(volumeIndex) < obj->volumes.size() && obj->volumes[size_t(volumeIndex)])
        {
          Slic3r::Geometry::Transformation combined(instTrafo.get_matrix() *
              obj->volumes[size_t(volumeIndex)]->get_transformation().get_matrix());
          combined.reset_scaling_factor();
          basisTrafo = combined.get_matrix_no_offset();
        }
        else
        {
          basisTrafo = instTrafo.get_rotation_matrix();
        }
      }
      const std::array<Slic3r::Vec3d, 3> axes = {
          basisTrafo * Slic3r::Vec3d::UnitX(),
          basisTrafo * Slic3r::Vec3d::UnitY(),
          basisTrafo * Slic3r::Vec3d::UnitZ()
      };

      const Slic3r::Transform3d instMat = instTrafo.get_matrix_no_offset();
      Slic3r::BoundingBoxf3 bounds;
      auto accumulateVolume = [&](const Slic3r::ModelVolume *vol) {
        if (!vol)
          return;
        Slic3r::Geometry::Transformation volTrafo = vol->get_transformation();
        if (unscaled && volumeIndex >= 0)
          volTrafo.reset_scaling_factor();
        const Slic3r::Transform3d worldMat = instMat * volTrafo.get_matrix();
        if (coordSystem == 0) {
          bounds.merge(OWzx::transformedMeshBounds(vol->mesh(), worldMat));
          return;
        }
        for (const auto &v : vol->mesh().its.vertices) {
          const Slic3r::Vec3d wp = worldMat * v.cast<double>();
          bounds.merge(Slic3r::Vec3d(wp.dot(axes[0]), wp.dot(axes[1]), wp.dot(axes[2])));
        }
      };

      if (volumeIndex >= 0 && size_t(volumeIndex) < obj->volumes.size())
      {
        accumulateVolume(obj->volumes[size_t(volumeIndex)]);
      }
      else
      {
        for (const auto *vol : obj->volumes)
          accumulateVolume(vol);
      }

      if (bounds.defined)
      {
        const Slic3r::Vec3d sz = bounds.size();
        return QVector3D(static_cast<float>(sz.x()),
                         static_cast<float>(sz.y()),
                         static_cast<float>(sz.z()));
      }
    }
  }

  // Mock / empty-mesh fallback consistent with objectBedFootprint's 10mm unit base.
  const QVector3D scl = (volumeIndex >= 0)
      ? volumeScale(objectIndex, volumeIndex)
      : objectScale(objectIndex);
  if (unscaled)
    return QVector3D(10.0f, 10.0f, 10.0f);
  return QVector3D(10.0f * scl.x(), 10.0f * scl.y(), 10.0f * scl.z());
}

QVector3D ProjectService::objectLocalBoundingBoxSize(int objectIndex) const
{
  return boundingBoxSizeInCS(objectIndex, -1, 1, false);
}

QVector3D ProjectService::volumeLocalBoundingBoxSize(int objectIndex, int volumeIndex) const
{
  return boundingBoxSizeInCS(objectIndex, volumeIndex, 2, false);
}

QVector3D ProjectService::composeAxisRotation(int objectIndex, int volumeIndex,
                                              float deltaDegX, float deltaDegY, float deltaDegZ,
                                              int coordSystem, int instanceIndex) const
{
  const Slic3r::Transform3d deltaMat = Slic3r::Geometry::rotation_transform(Slic3r::Vec3d(
      qDegreesToRadians(deltaDegX), qDegreesToRadians(deltaDegY), qDegreesToRadians(deltaDegZ)));

  auto eulerFromDeg = [](const QVector3D &deg) {
    return Slic3r::Geometry::rotation_transform(Slic3r::Vec3d(
        qDegreesToRadians(deg.x()), qDegreesToRadians(deg.y()), qDegreesToRadians(deg.z())));
  };

  // PER-INSTANCE-SEL: the compose base is the SELECTED instance row's live
  // rotation (upstream composes per selected instance); instanceIndex < 0 or
  // out-of-range keeps the legacy first-instance-proxy base.
  const int instCount =
      (model_ && objectIndex >= 0 && size_t(objectIndex) < model_->objects.size() &&
       model_->objects[size_t(objectIndex)])
          ? int(model_->objects[size_t(objectIndex)]->instances.size()) : 0;
  const int instRow = (instCount > 0 && instanceIndex >= 0 && instanceIndex < instCount)
                          ? instanceIndex : (instCount > 0 ? 0 : -1);
  Slic3r::Transform3d instRotMat = Slic3r::Transform3d::Identity();
  if (instRow >= 0)
  {
    instRotMat = model_->objects[size_t(objectIndex)]->instances[size_t(instRow)]
                     ->get_transformation().get_rotation_matrix();
  }
  else
  {
    instRotMat = eulerFromDeg(objectRotation(objectIndex));
  }

  Slic3r::Transform3d resultMat = Slic3r::Transform3d::Identity();
  if (volumeIndex >= 0)
  {
    Slic3r::Transform3d volRotMat = Slic3r::Transform3d::Identity();
    if (model_ && objectIndex >= 0 && size_t(objectIndex) < model_->objects.size() &&
        model_->objects[size_t(objectIndex)] && size_t(volumeIndex) < model_->objects[size_t(objectIndex)]->volumes.size() &&
        model_->objects[size_t(objectIndex)]->volumes[size_t(volumeIndex)])
    {
      volRotMat = model_->objects[size_t(objectIndex)]->volumes[size_t(volumeIndex)]->get_transformation().get_rotation_matrix();
    }
    else
    {
      volRotMat = eulerFromDeg(volumeRotation(objectIndex, volumeIndex));
    }

    if (coordSystem == 0)
      resultMat = instRotMat.inverse() * deltaMat * instRotMat * volRotMat;
    else if (coordSystem == 1)
      resultMat = deltaMat * volRotMat;
    else
      resultMat = volRotMat * deltaMat;
  }
  else
  {
    if (coordSystem == 0)
      resultMat = deltaMat * instRotMat;
    else
      resultMat = instRotMat * deltaMat;
  }

  const Slic3r::Vec3d euler = Slic3r::Geometry::extract_euler_angles(resultMat);
  return QVector3D(qRadiansToDegrees(static_cast<float>(euler.x())),
                   qRadiansToDegrees(static_cast<float>(euler.y())),
                   qRadiansToDegrees(static_cast<float>(euler.z())));
}

QVector3D ProjectService::worldGlDeltaToVolumeGlDelta(int objectIndex, const QVector3D &glDelta) const
{
  const Slic3r::Vec3d worldSlic3r(glDelta.x(), -glDelta.z(), glDelta.y());
  if (model_ && objectIndex >= 0 && size_t(objectIndex) < model_->objects.size())
  {
    const auto *obj = model_->objects[size_t(objectIndex)];
    if (obj && !obj->instances.empty() && obj->instances.front())
    {
      const Slic3r::Transform3d instMat = obj->instances.front()->get_transformation().get_matrix_no_offset();
      const Slic3r::Vec3d localSlic3r = instMat.linear().inverse() * worldSlic3r;
      return QVector3D(static_cast<float>(localSlic3r.x()),
                       static_cast<float>(localSlic3r.z()),
                       -static_cast<float>(localSlic3r.y()));
    }
  }
  const QVector3D instRot = objectRotation(objectIndex);
  const QVector3D instScale = objectScale(objectIndex);
  if (instRot.isNull() && qFuzzyCompare(instScale, QVector3D(1.0f, 1.0f, 1.0f)))
    return glDelta;
  const Slic3r::Transform3d rotMat = Slic3r::Geometry::rotation_transform(Slic3r::Vec3d(
      qDegreesToRadians(instRot.x()), qDegreesToRadians(instRot.y()), qDegreesToRadians(instRot.z())));
  Slic3r::Vec3d localSlic3r = rotMat.linear().transpose() * worldSlic3r;
  localSlic3r.x() /= std::max(1e-4, double(instScale.x()));
  localSlic3r.y() /= std::max(1e-4, double(instScale.y()));
  localSlic3r.z() /= std::max(1e-4, double(instScale.z()));
  return QVector3D(static_cast<float>(localSlic3r.x()),
                   static_cast<float>(localSlic3r.z()),
                   -static_cast<float>(localSlic3r.y()));
}

QVector3D ProjectService::localDeltaToWorldGl(int objectIndex, int volumeIndex,
                                              float dxMm, float dyMm, float dzMm,
                                              int coordSystem) const
{
  Slic3r::Vec3d deltaSlic3r(dxMm, dyMm, dzMm);
  if (coordSystem != 0 && objectIndex >= 0)
  {
    auto eulerMat = [](const QVector3D &deg) {
      return Slic3r::Geometry::rotation_transform(Slic3r::Vec3d(
          qDegreesToRadians(deg.x()), qDegreesToRadians(deg.y()), qDegreesToRadians(deg.z()))).linear();
    };
    Eigen::Matrix3d basisRot = Eigen::Matrix3d::Identity();
    if (model_ && size_t(objectIndex) < model_->objects.size() &&
        model_->objects[size_t(objectIndex)] && !model_->objects[size_t(objectIndex)]->instances.empty() &&
        model_->objects[size_t(objectIndex)]->instances.front())
    {
      const auto *obj = model_->objects[size_t(objectIndex)];
      basisRot = obj->instances.front()->get_transformation().get_rotation_matrix().linear();
      if (coordSystem == 2 && volumeIndex >= 0 && size_t(volumeIndex) < obj->volumes.size() &&
          obj->volumes[size_t(volumeIndex)])
      {
        basisRot = basisRot * obj->volumes[size_t(volumeIndex)]->get_transformation().get_rotation_matrix().linear();
      }
    }
    else
    {
      basisRot = eulerMat(objectRotation(objectIndex));
      if (coordSystem == 2 && volumeIndex >= 0)
        basisRot = basisRot * eulerMat(volumeRotation(objectIndex, volumeIndex));
    }
    deltaSlic3r = basisRot * deltaSlic3r;
  }
  return QVector3D(static_cast<float>(deltaSlic3r.x()),
                   static_cast<float>(deltaSlic3r.z()),
                   -static_cast<float>(deltaSlic3r.y()));
}

void ProjectService::applyCachedBedExcludeAreas()
{
  if (!m_plateList)
    return;
  std::vector<Slic3r::Vec2d> areas;
  const int usable = (m_cachedBedExcludeAreas.size() / 8) * 8;
  areas.reserve(size_t(usable / 2));
  for (int i = 0; i + 1 < usable; i += 2)
  {
    bool okX = false, okY = false;
    const double x = m_cachedBedExcludeAreas.at(i).toDouble(&okX);
    const double y = m_cachedBedExcludeAreas.at(i + 1).toDouble(&okY);
    if (okX && okY && std::isfinite(x) && std::isfinite(y))
      areas.emplace_back(x, y);
  }
  if (areas.size() % 4 != 0)
    areas.resize((areas.size() / 4) * 4);
  m_plateList->setExcludeAreas(std::move(areas));
}

void ProjectService::setBedExcludeAreas(const QVariantList &flatAreas)
{
  m_cachedBedExcludeAreas = flatAreas;
  applyCachedBedExcludeAreas();
}

namespace {
Slic3r::ModelInstance *assemblyInstance(Slic3r::Model *model, int index, int row)
{
  if (!model || index < 0 || size_t(index) >= model->objects.size())
    return nullptr;
  const auto *obj = model->objects[size_t(index)];
  return obj && row >= 0 && size_t(row) < obj->instances.size() ? obj->instances[size_t(row)] : nullptr;
}

const Slic3r::Geometry::Transformation &effectiveAssembly(Slic3r::ModelInstance &instance)
{
  return instance.is_assemble_initialized() ? instance.get_assemble_transformation()
                                            : instance.get_transformation();
}
} // namespace

std::optional<OWzx::AssemblyTransform> ProjectService::assemblyTransform(int index, int row) const
{
  auto *instance = assemblyInstance(model_, index, row);
  if (!instance)
    return std::nullopt;
  return OWzx::AssemblyTransform{index, row, quint64(model_->id().id), undoObjectId(index),
                                 quint64(instance->id().id), effectiveAssembly(*instance).get_matrix(),
                                 instance->get_offset_to_assembly(), instance->is_assemble_initialized()};
}

bool ProjectService::setAssemblyTransform(const OWzx::AssemblyTransform &pose)
{
  auto *instance = assemblyInstance(model_, pose.objectIndex, pose.instanceIndex);
  if (!instance || model_->id().id != pose.modelId || undoObjectId(pose.objectIndex) != pose.objectOrigin
      || instance->id().id != pose.instanceId || !pose.offsetToAssembly.allFinite()
      || (pose.initialized && !pose.matrix.matrix().allFinite()))
    return false;

  // Publish only after both independent 3MF fields and the write gate agree.
  if (pose.initialized)
    instance->set_assemble_from_transform(pose.matrix);
  else
    instance->clear_assemble_transformation();
  instance->set_offset_to_assembly(pose.offsetToAssembly);
  emit projectChanged();
  return true;
}

QVector3D ProjectService::assembleOffset(int index, int row) const
{
  auto *instance = assemblyInstance(model_, index, row);
  if (!instance)
    return {};
  const auto off = effectiveAssembly(*instance).get_offset();
  return QVector3D(float(off.x()), float(off.z()), -float(off.y()));
}

QVector3D ProjectService::assembleRotation(int index, int row) const
{
  auto *instance = assemblyInstance(model_, index, row);
  if (!instance)
    return {};
  const auto rot = effectiveAssembly(*instance).get_rotation();
  return QVector3D(float(qRadiansToDegrees(rot.x())), float(qRadiansToDegrees(rot.y())),
                   float(qRadiansToDegrees(rot.z())));
}

QVector3D ProjectService::assembleScale(int index, int row) const
{
  auto *instance = assemblyInstance(model_, index, row);
  if (!instance)
    return {1, 1, 1};
  const auto scale = effectiveAssembly(*instance).get_scaling_factor();
  return QVector3D(float(scale.x()), float(scale.y()), float(scale.z()));
}

bool ProjectService::setAssembleOffset(int index, float x, float y, float z, int row)
{
  auto pose = assemblyTransform(index, row);
  if (!pose)
    return false;
  pose->matrix.translation() = Slic3r::Vec3d(x, -z, y);
  pose->initialized = true;
  return setAssemblyTransform(*pose);
}

bool ProjectService::setAssembleRotation(int index, float x, float y, float z, int row)
{
  auto pose = assemblyTransform(index, row);
  if (!pose || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z))
    return false;
  Slic3r::Geometry::Transformation transform(pose->matrix);
  transform.set_rotation(Slic3r::Vec3d(qDegreesToRadians(double(x)), qDegreesToRadians(double(y)),
                                         qDegreesToRadians(double(z))));
  pose->matrix = transform.get_matrix();
  pose->initialized = true;
  return setAssemblyTransform(*pose);
}

bool ProjectService::setAssembleScale(int index, float x, float y, float z, int row)
{
  auto pose = assemblyTransform(index, row);
  const Slic3r::Vec3d scale(x, y, z);
  if (!pose || !scale.allFinite() || scale.minCoeff() <= 0.0)
    return false;
  Slic3r::Geometry::Transformation transform(pose->matrix);
  transform.set_scaling_factor(scale);
  pose->matrix = transform.get_matrix();
  pose->initialized = true;
  return setAssemblyTransform(*pose);
}

bool ProjectService::isAssembleInitialized(int index, int row) const
{
  auto *instance = assemblyInstance(model_, index, row);
  return instance && instance->is_assemble_initialized();
}

void ProjectService::clearProject()
{
  primitiveNameKeys_.clear();
  if (loading_)
    cancelLoad();
  if (m_parametricCadDeserializer)
    m_parametricCadDeserializer({});

  projectName_.clear();
  modelCount_ = 0;
  // Reset plate storage to a fresh single-plate list (current unset), matching the
  // previous "no project loaded" state (plateCount=0, currentPlateIndex=-1).
  m_plateList->resetForProject();
  if (m_bedSizeKnown)
    m_plateList->setPlateSize(m_bedWidthMm, m_bedDepthMm, 0);
  applyCachedBedExcludeAreas();
  m_plateList->setCurrentPlateIndex(-1);
  sourceFilePath_.clear();
  calibrationSource_.clear();
  currentProjectPath_.clear();
  // S5: one clear helper for the seven per-object metadata mirrors.
  clearObjectMetadataMirrors();
  // Phase 236 (DLG-03): a cleared workspace carries no project version.
  if (!m_projectVersionInfo.isEmpty())
  {
    m_projectVersionInfo.clear();
    emit projectVersionInfoChanged();
  }
  lastError_.clear();
  loadProgress_ = 0;
  loading_ = false;
  activeCancelFlag_.reset();

  if (model_)
  {
    delete model_;
    model_ = new Slic3r::Model();
    m_plateList->setModel(model_);
  }

  emit loadingChanged();
  emit loadProgressChanged();
  emit projectChanged();
  emit plateDataLoaded(0);
  emit plateSelectionChanged();
}
