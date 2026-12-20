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
#include "core/services/project/HistoryIdentity.h"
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
#include <QScopeGuard>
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

// Full-object snapshot sidecar (UNDO-01a): the cereal binary archive
// round-trips (cut_connectors, cut_id) exactly like upstream
// ModelObject::save/load (Model.hpp:707-735). Only the archives are needed
// here: CutConnector::serialize (Model.hpp:346), CutConnectorAttributes::
// serialize (Model.hpp:313) and CutObjectBase::serialize (ObjectID.hpp:204)
// already exist in libslic3r, and the Eigen leaf types are covered by the
// cereal free serializers in libslic3r/Point.hpp.
#include <cereal/archives/binary.hpp>
#include <cereal/types/vector.hpp>
#include <sstream>

// Phase 97 (THUMBRT-01): forward declaration -- the definition (with full
// root-cause writeup) is below near qimageToThumbnailData. The model-load
// read blocks (loadFile/loadProject) call it before the definition site.

using namespace OWzx::ProjectInternal;

QByteArray ProjectService::captureObjectMeshSnapshot(int objectIndex) const
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
    return {};
  auto *obj = model_->objects[size_t(objectIndex)];
  if (!obj)
    return {};
  // Find the first model_part volume
  Slic3r::ModelVolume *srcVol = nullptr;
  for (auto *vol : obj->volumes)
  {
    if (vol && vol->is_model_part())
    {
      srcVol = vol;
      break;
    }
  }
  if (!srcVol)
    return {};
  const auto &its = srcVol->mesh().its;
  if (its.indices.empty())
    return {};

  // Serialize: vertex_count(int32) + index_count(int32) + vertices(float*3) + indices(int32*3)
  const int32_t vCount = int32_t(its.vertices.size());
  const int32_t iCount = int32_t(its.indices.size());
  const size_t dataBytes = 2 * sizeof(int32_t)
      + vCount * 3 * sizeof(float)
      + iCount * 3 * sizeof(int32_t);
  QByteArray ba;
  ba.resize(int(dataBytes));
  int offset = 0;
  std::memcpy(ba.data() + offset, &vCount, sizeof(int32_t)); offset += sizeof(int32_t);
  std::memcpy(ba.data() + offset, &iCount, sizeof(int32_t)); offset += sizeof(int32_t);
  if (vCount > 0)
  {
    std::memcpy(ba.data() + offset, its.vertices.data(), vCount * 3 * sizeof(float));
    offset += vCount * 3 * sizeof(float);
  }
  if (iCount > 0)
  {
    std::memcpy(ba.data() + offset, its.indices.data(), iCount * 3 * sizeof(int32_t));
  }
  return ba;
}

bool ProjectService::restoreObjectMeshSnapshot(int objectIndex, const QByteArray &snapshot)
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
    return false;
  if (snapshot.size() < int(2 * sizeof(int32_t)))
    return false;
  auto *obj = model_->objects[size_t(objectIndex)];
  if (!obj)
    return false;
  // Find the first model_part volume
  Slic3r::ModelVolume *srcVol = nullptr;
  for (auto *vol : obj->volumes)
  {
    if (vol && vol->is_model_part())
    {
      srcVol = vol;
      break;
    }
  }
  if (!srcVol)
    return false;

  int offset = 0;
  int32_t vCount = 0, iCount = 0;
  std::memcpy(&vCount, snapshot.constData() + offset, sizeof(int32_t)); offset += sizeof(int32_t);
  std::memcpy(&iCount, snapshot.constData() + offset, sizeof(int32_t)); offset += sizeof(int32_t);

  indexed_triangle_set restored;
  restored.vertices.resize(size_t(vCount));
  restored.indices.resize(size_t(iCount));
  if (vCount > 0)
  {
    std::memcpy(restored.vertices.data(), snapshot.constData() + offset, vCount * 3 * sizeof(float));
    offset += vCount * 3 * sizeof(float);
  }
  if (iCount > 0)
  {
    std::memcpy(restored.indices.data(), snapshot.constData() + offset, iCount * 3 * sizeof(int32_t));
  }

  srcVol->set_mesh(Slic3r::TriangleMesh(std::move(restored)));
  srcVol->set_new_unique_id();
  syncTransformsFromModel();
  emit projectChanged();
  return true;
}

// ── v5.16 UNDO-01/UNDO-05: 整对象快照（对齐上游 Plater::_take_snapshot）──

namespace {
// UNDO-01a: versioned full-object snapshot container. The proven 3MF blob
// keeps carrying meshes/volumes/config (P16.8a), but the 3MF format never
// persists ModelObject::cut_connectors / cut_id -- upstream 3mf.cpp has zero
// references to them, and upstream undo fidelity for those fields comes from
// the cereal binary undo stack (ModelObject::save/load, Model.hpp:707-735,
// tail pair "cut_connectors, cut_id"). A cut on an object with placed
// connector pins therefore restored pin-less objects through
// SceneSnapshotCommand. The container wraps the unchanged 3MF blob with a
// cereal sidecar carrying exactly the upstream (cut_connectors, cut_id)
// pair, so the fields ride every deep snapshot consumer (cut undo,
// delete-plate undo, duplicate-plate) in one place.
//
// Layout: 8 raw magic bytes, then a QDataStream (little endian, Qt_6_0)
// holding quint32 version + threeMf + connectorSidecar. The magic is
// deliberately distinct from the legacy bare-3MF zip magic "PK\x03\x04":
// restoreFullObjectSnapshot falls back to the old bare-blob path whenever
// the header does not match, so in-flight/recorded snapshots stay loadable.
constexpr char kFullObjectSnapshotMagic[8] = {'O', 'W', 'Z', 'X', 'O', 'B', 'J', '\0'};
constexpr quint32 kFullObjectSnapshotVersion = 1;
// Copies have independent identity. Older undo records carried only the host
// origin. Deep restores also need the volume IDs referenced by earlier edits
// and each instance's exact pose, printable bit and plate membership.
constexpr quint32 kHostOnlyVersion = 2;
constexpr quint32 kVolumeIdsVersion = 3;
constexpr quint32 kAssemblyVersion = 4;
constexpr quint32 kUndoSnapshotVersion = kAssemblyVersion;
struct UndoInstance {
  Slic3r::Transform3d pose = Slic3r::Transform3d::Identity();
  qint32 plate = -1;
  bool printable = true;
  bool outside = false;
  quint64 id = 0;
  bool assembled = false;
  Slic3r::Transform3d assembly = Slic3r::Transform3d::Identity();
  Slic3r::Vec3d offset = Slic3r::Vec3d::Zero();
};
}  // namespace

quint64 ProjectService::undoObjectId(int index) const
{
  const auto id = objectStableId(index);
  return restoredObjectOrigins_.value(id, id);
}

QByteArray ProjectService::captureFullObjectSnapshot(int objectIndex, SnapshotPurpose purpose) const
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
    return {};
  Slic3r::ModelObject *obj = model_->objects[size_t(objectIndex)];
  if (!obj)
    return {};

  try
  {
    // 深拷贝进单对象 Model（Model::add_object(const ModelObject&) →
    // ModelObject::new_clone 深拷贝 volumes/instances/config，Model.cpp:435，
    // 与 duplicateObject 的深拷贝手法一致）。
    Slic3r::Model single;
    single.add_object(*obj);
    if (single.objects.empty() || !single.objects.front())
      return {};
    if (single.objects.front()->instances.empty())
      single.add_default_instances();

    // P16.8a fix: serialize through the BBS writer (store_bbs_3mf), the same
    // format load_bbs_3mf reads back with full per-volume fidelity (the
    // proven storeProject3mf path). The old Prusa-style store_3mf blob went
    // back through load_3mf, which flattened a multi-volume object into one
    // volume (a merged Assembly lost its second part through undo/redo).
    // The scratch model needs the same invariants storeProject3mf upholds:
    // one PlateData with the object membership, and one (invalid) thumbnail
    // placeholder per plate so the writer's thumbnail_status indexing stays
    // in bounds.
    // G-11: write the scratch 3mf into a dedicated QTemporaryDir instead of
    // next to the app binary -- Program Files installs are read-only (capture
    // failed -> delete-plate undo silently degraded), and the dir auto-removes
    // the file AND any writer ".tmp" leftover on scope exit.
    QTemporaryDir snapDir;
    if (!snapDir.isValid())
      return {};
    const QString snapPath = snapDir.filePath(QStringLiteral("owzx_obj_snap.3mf"));
    const QByteArray pathBytes = snapPath.toUtf8();
    Slic3r::StoreParams params;
    params.path = pathBytes.constData();
    params.model = &single;
    params.strategy = Slic3r::SaveStrategy::Zip64;
    // Wild-pointer hazard: StoreParams::config is uninitialized by the
    // StoreParams() constructor (see the storeProject3mf comment above) --
    // null it explicitly so the writer skips the project-config branch.
    params.config = nullptr;
    Slic3r::PlateData *scratchPlate = new Slic3r::PlateData();
    scratchPlate->plate_index = 0;
    const size_t instCount = std::max<size_t>(1, single.objects.front()->instances.size());
    for (size_t ii = 0; ii < instCount; ++ii)
      scratchPlate->objects_and_instances.emplace_back(0, int(ii));
    params.plate_data_list.push_back(scratchPlate);
    Slic3r::ThumbnailData *thumbPlaceholder = new Slic3r::ThumbnailData();
    params.thumbnail_data.push_back(thumbPlaceholder);

    // G-11 lesson: the bbs writer writes "<final>.tmp" and renames it into
    // place; under full-suite file churn (antivirus/indexer briefly holding
    // freshly created files) the rename can fail transiently -- this flaked
    // projectBackupWritesSnapshotFile in-suite while passing standalone.
    // Bounded retry with a short backoff.
    bool stored = false;
    const int backoffMs[] = {0, 200, 800};
    for (int attempt = 0; attempt < 3 && !stored; ++attempt)
    {
      if (attempt > 0)
        QThread::msleep(backoffMs[attempt]);
      stored = Slic3r::store_bbs_3mf(params);
    }
    delete scratchPlate;
    delete thumbPlaceholder;
    if (!stored)
      return {};

    QFile result(snapPath);
    if (!result.open(QIODevice::ReadOnly))
      return {};
    const QByteArray blob = result.readAll();
    result.close();
    QFile::remove(snapPath);

    // UNDO-01a sidecar: cereal-archive (cut_connectors, cut_id) off the
    // SOURCE object -- the identical field pair and order of
    // ModelObject::save/load (Model.hpp:727/:734). The scratch object is
    // NOT usable for this: ModelObject::assign_copy(Model.cpp:1279) copies
    // cut_id (cut_id.copy) but drops cut_connectors entirely, so reading
    // the pins off the deep copy would serialize an empty vector. A cereal
    // failure lands in the catch below and fails the capture outright -- a
    // silently pin-less snapshot is exactly the defect this sidecar exists
    // to prevent.
    std::ostringstream sidecarStream;
    cereal::BinaryOutputArchive sidecarArchive(sidecarStream);
    sidecarArchive(obj->cut_connectors, obj->cut_id);
    const std::string &sidecarData = sidecarStream.str();

    // Versioned container: magic + QDataStream(version, threeMf, sidecar).
    QByteArray container;
    container.reserve(int(8 + sidecarData.size()) + blob.size() + 16);
    container.append(kFullObjectSnapshotMagic, int(sizeof(kFullObjectSnapshotMagic)));
    {
      QDataStream ds(&container, QIODevice::WriteOnly | QIODevice::Append);
      ds.setByteOrder(QDataStream::LittleEndian);
      ds.setVersion(QDataStream::Qt_6_0);
      const bool undo = purpose == SnapshotPurpose::Undo;
      ds << (undo ? kUndoSnapshotVersion : kFullObjectSnapshotVersion) << blob
         << QByteArray(sidecarData.data(), int(sidecarData.size()));
      if (undo) {
        ds << undoObjectId(objectIndex) << quint64(model_->id().id) << quint32(obj->volumes.size());
        for (auto *volume : obj->volumes)
          ds << quint64(volume->id().id);
        ds << quint32(obj->instances.size());
        for (int ii = 0; ii < int(obj->instances.size()); ++ii) {
          auto *instance = obj->instances[ii];
          const auto &pose = instance->get_transformation().get_matrix();
          for (int row = 0; row < 3; ++row)
            for (int col = 0; col < 4; ++col)
              ds << pose(row, col);
          const OWzx::PartPlate *plate = nullptr;
          for (int pi = 0; pi < plateCount(); ++pi) {
            const auto *candidate = m_plateList->plate(pi);
            if (candidate->containsInstance(objectIndex, ii)) {
              plate = candidate;
              break;
            }
          }
          ds << (plate ? qint32(plate->printIndex()) : qint32(-1)) << instance->printable
             << bool(plate && plate->instanceOutsideSet().count({objectIndex, ii}));
          // Only undo records reuse live IDs. The intermediate 3MF may
          // round the transform and never carries the runtime instance ID.
          const bool assembled = instance->is_assemble_initialized();
          ds << quint64(instance->id().id) << assembled;
          if (assembled) {
            const auto &matrix = instance->get_assemble_transformation().get_matrix();
            for (int row = 0; row < 3; ++row)
              for (int col = 0; col < 4; ++col)
                ds << matrix(row, col);
          }
          const auto offset = instance->get_offset_to_assembly();
          ds << offset.x() << offset.y() << offset.z();
        }
      }
      if (ds.status() != QDataStream::Ok) return {};
    }
    return container;
  }
  catch (...)
  {
    return {};
  }
}

int ProjectService::restoreFullObjectSnapshot(const QByteArray &snapshot, int insertAt,
                                                  const QString &name, bool printable,
                                                  bool visible, int plateIndex)
{
  if (loading_)
  {
    lastError_ = tr("加载中，无法恢复对象");
    emit projectChanged();
    return -1;
  }
  if (snapshot.isEmpty())
    return -1;

  try
  {
    if (!model_)
    {
      model_ = new Slic3r::Model();
      model_->add_default_instances();
    }

    // UNDO-01a: unpack the versioned container, or fall back to the legacy
    // bare-3MF blob ("PK..." zip magic) for every snapshot captured before
    // the sidecar existed -- those stay loadable, pin-less exactly as when
    // they were recorded. An unknown container version fails the restore
    // outright instead of misreading the payload.
    QByteArray threeMfData;
    QByteArray connectorSidecar;
    quint64 origin = 0;
    std::vector<quint64> volumeIds;
    std::vector<UndoInstance> instances;
    bool exact = false;
    if (snapshot.size() >= int(sizeof(kFullObjectSnapshotMagic))
        && std::memcmp(snapshot.constData(), kFullObjectSnapshotMagic,
                       sizeof(kFullObjectSnapshotMagic)) == 0)
    {
      QDataStream ds(snapshot);
      ds.setByteOrder(QDataStream::LittleEndian);
      ds.setVersion(QDataStream::Qt_6_0);
      if (ds.skipRawData(int(sizeof(kFullObjectSnapshotMagic)))
              != int(sizeof(kFullObjectSnapshotMagic)))
        return -1;
      quint32 version = 0;
      ds >> version;
      if (version < kFullObjectSnapshotVersion || version > kUndoSnapshotVersion)
        return -1;
      ds >> threeMfData >> connectorSidecar;
      if (version >= kHostOnlyVersion) {
        ds >> origin;
        if (!origin) return -1;
        // An undo restore must not assign a second live object the same history.
        for (int i = 0; i < int(model_->objects.size()); ++i)
          if (undoObjectId(i) == origin) return -1;
      }
      if (version >= kVolumeIdsVersion) {
        exact = true;
        quint64 document = 0;
        quint32 count = 0;
        ds >> document >> count;
        if (document != model_->id().id || count > ds.device()->bytesAvailable() / 8) return -1;
        volumeIds.resize(count);
        QSet<quint64> seen;
        for (auto &id : volumeIds) {
          ds >> id;
          if (!id || seen.contains(id)) return -1;
          seen.insert(id);
        }
        ds >> count;
        const bool withAssembly = version >= kAssemblyVersion;
        const int minSize = 12 * 8 + 4 + 2 + (withAssembly ? 8 + 1 + 3 * 8 : 0);
        if (count > ds.device()->bytesAvailable() / minSize) return -1;
        instances.resize(count);
        for (auto &instance : instances) {
          for (int row = 0; row < 3; ++row)
            for (int col = 0; col < 4; ++col)
              ds >> instance.pose(row, col);
          ds >> instance.plate >> instance.printable >> instance.outside;
          if (!instance.pose.matrix().allFinite()) return -1;
          if (!withAssembly) continue;
          ds >> instance.id >> instance.assembled;
          if (!instance.id || seen.contains(instance.id)) return -1;
          seen.insert(instance.id);
          if (instance.assembled) {
            for (int row = 0; row < 3; ++row)
              for (int col = 0; col < 4; ++col)
                ds >> instance.assembly(row, col);
          }
          ds >> instance.offset.x() >> instance.offset.y() >> instance.offset.z();
          if (!instance.assembly.matrix().allFinite() || !instance.offset.allFinite()) return -1;
        }
        for (const auto *object : model_->objects) {
          if (seen.contains(object->id().id)) return -1;
          for (const auto *volume : object->volumes)
            if (seen.contains(volume->id().id)) return -1;
          for (const auto *instance : object->instances)
            if (seen.contains(instance->id().id)) return -1;
        }
        if (!ds.atEnd()) return -1;
      }
      if (ds.status() != QDataStream::Ok)
        return -1;
      if (threeMfData.isEmpty())
        return -1;
    }
    else
    {
      threeMfData = snapshot;
    }

    // 写临时文件 → read_from_file（.3mf 分发到 load_bbs_3mf，Model.cpp:259）
    QTemporaryFile temp(QDir::temp().absoluteFilePath(
        QStringLiteral("owzx_obj_restore_XXXXXX.3mf")));
    temp.setAutoRemove(true);
    if (!temp.open())
      return -1;
    if (temp.write(threeMfData) != threeMfData.size() || !temp.flush())
      return -1;
    temp.close();

    Slic3r::Model loaded = Slic3r::Model::read_from_file(
        QDir::toNativeSeparators(temp.fileName()).toStdString(), nullptr, nullptr,
        Slic3r::LoadStrategy::AddDefaultInstances | Slic3r::LoadStrategy::LoadModel);
    if (loaded.objects.empty() || !loaded.objects.front())
      return -1;

    // 深拷贝进 model_（add_object(const ModelObject&) 走 new_clone，
    // Model.cpp:435——与 captureFullObjectSnapshot/duplicateObject 同手法；
    // ModelObject::set_model 是 private（friend Print），不能直接移交所有权）。
    // P16.8a: the Prusa store_3mf writes a multi-volume object as a
    // components object and _create_object_instance (3mf.cpp:1873-1910)
    // expands components into one single-volume ModelObject per component.
    // The snapshot contract is ONE object carrying the original volume list,
    // so re-merge the exploded components: each component's placement (the
    // loader baked it into its instance transform) becomes the volume matrix
    // relative to the merged object's single instance.
    const auto oldSize = model_->objects.size();
    auto rollback = qScopeGuard([&] {
      while (model_->objects.size() > oldSize)
        model_->delete_object(model_->objects.size() - 1);
    });
    Slic3r::ModelObject *restored = nullptr;
    if (loaded.objects.size() == 1)
    {
      restored = model_->add_object(*loaded.objects.front());
    }
    else
    {
      Slic3r::ModelObject *merged = model_->add_object();
      for (Slic3r::ModelObject *comp : loaded.objects)
      {
        if (!comp || comp->instances.empty())
          continue;
        const Slic3r::Transform3d instMat =
            comp->instances.front()->get_transformation().get_matrix();
        for (const Slic3r::ModelVolume *vol : comp->volumes)
        {
          if (!vol)
            continue;
          Slic3r::ModelVolume *newVol = merged->add_volume(*vol);
          newVol->set_transformation(instMat * vol->get_matrix());
        }
      }
      if (merged->volumes.empty())
        return -1;
      merged->add_instance();
      restored = merged;
    }
    if (!restored)
      return -1;
    if (exact && (restored->volumes.size() != volumeIds.size()
                  || (!instances.empty() && restored->instances.size() != instances.size())))
      return -1;
    for (size_t vi = 0; vi < volumeIds.size(); ++vi)
      OWzx::HistoryIdentity(Slic3r::ObjectID(volumeIds[vi])).restore(*restored->volumes[vi]);

    // UNDO-01a: reinstate (cut_connectors, cut_id) from the cereal sidecar
    // after the object joined model_ -- the same deserialization route
    // upstream's undo stack takes (ModelObject::load restores both, and the
    // Cut gizmo re-reads them on data_changed so the pins reappear). The
    // archived ids describe cut lineage only; the ModelObject keeps the
    // fresh id add_object assigned, so the G-06 stable-id reconciliation of
    // the enclosing plate snapshot is untouched. An empty sidecar (legacy
    // snapshots) leaves the restored object pin-less as recorded; a
    // malformed sidecar throws cereal::Exception and fails the restore in
    // the catch below.
    if (!connectorSidecar.isEmpty())
    {
      std::istringstream sidecarStream(
          std::string(connectorSidecar.constData(), size_t(connectorSidecar.size())));
      cereal::BinaryInputArchive sidecarArchive(sidecarStream);
      sidecarArchive(restored->cut_connectors, restored->cut_id);
    }

    restored->name = name.toStdString();
    if (instances.empty()) {
      if (restored->instances.empty())
        restored->add_instance();
      for (auto *instance : restored->instances)
        instance->printable = printable;
    } else {
      for (size_t ii = 0; ii < instances.size(); ++ii) {
        const auto &saved = instances[ii];
        auto *instance = restored->instances[ii];
        instance->printable = saved.printable;
        instance->set_transformation(Slic3r::Geometry::Transformation(saved.pose));
        if (saved.id) {
          OWzx::HistoryIdentity(Slic3r::ObjectID(saved.id)).restore(*instance);
          if (saved.assembled)
            instance->set_assemble_from_transform(saved.assembly);
          else
            instance->clear_assemble_transformation();
          instance->set_offset_to_assembly(saved.offset);
        }
      }
      restored->invalidate_bounding_box();
    }

    rollback.dismiss();
    // Move the new object into the recorded slot after validating all data.
    const bool insertValid = insertAt >= 0 && insertAt < int(model_->objects.size());
    if (insertValid)
      std::rotate(model_->objects.begin() + insertAt, model_->objects.end() - 1,
                  model_->objects.end());
    const int newIdx = insertValid ? insertAt : int(model_->objects.size()) - 1;

    if (origin)
      restoredObjectOrigins_.insert(objectStableId(newIdx), origin);

    // S5: single converged mirror rebuild (was a copy-paste of the
    // addObject/duplicateObject sync block).
    syncObjectMetadataMirrors();

    // visibility 是 GL 侧概念（Qt6 镜像数组），不属于 slic3r 实例状态
    if (newIdx >= 0 && newIdx < objectVisibleStates_.size())
      objectVisibleStates_[newIdx] = visible;

    if (m_plateList) {
      m_plateList->remapMembers([newIdx](OWzx::PartPlateList::InstanceKey key) {
        if (key.first >= newIdx) ++key.first;
        return key;
      });
      for (int ii = 0; ii < int(restored->instances.size()); ++ii) {
        // A surrounding plate snapshot restores resurrected beds and their
        // memberships after the objects have been put back.
        const int pi = instances.empty() ? plateIndex : plateIndexForPrintIndex(instances[ii].plate);
        if (auto *plate = pi < 0 ? nullptr : m_plateList->plate(pi)) {
          plate->addInstance(newIdx, ii);
          if (!instances.empty() && instances[ii].outside)
            plate->setInstanceOutside(newIdx, ii, true);
        }
      }
    }
    lastError_.clear();
    emit projectChanged();
    emit plateDataLoaded(m_plateList ? m_plateList->plateCount() : 0);

    return newIdx;
  }
  catch (const std::exception &ex)
  {
    lastError_ = QString::fromStdString(ex.what());
    emit projectChanged();
    return -1;
  }
  catch (...)
  {
    lastError_ = tr("恢复对象快照失败：未知错误");
    emit projectChanged();
    return -1;
  }
}

// ── v5.16 UNDO-02: volume 级网格快照 ──

QByteArray ProjectService::captureVolumeMeshSnapshot(int objectIndex, int volumeIndex) const
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
    return {};
  const auto *obj = model_->objects[size_t(objectIndex)];
  if (!obj || volumeIndex < 0 || size_t(volumeIndex) >= obj->volumes.size())
    return {};
  const auto *vol = obj->volumes[size_t(volumeIndex)];
  if (!vol)
    return {};
  const auto &its = vol->mesh().its;
  if (its.indices.empty())
    return {};

  // Serialize: vCount/iCount/volType/extruderId (int32 x4) + transform matrix
  // (double x16) + vertices (float*3) + indices (int32*3)
  const int32_t vCount = int32_t(its.vertices.size());
  const int32_t iCount = int32_t(its.indices.size());
  const int32_t volType = int32_t(vol->type());
  const int32_t extruderId = int32_t(vol->extruder_id());
  const auto &matrix = vol->get_transformation().get_matrix();

  const size_t dataBytes = 4 * sizeof(int32_t) + 16 * sizeof(double)
      + size_t(vCount) * 3 * sizeof(float)
      + size_t(iCount) * 3 * sizeof(int32_t);
  QByteArray ba;
  ba.resize(int(dataBytes));
  int offset = 0;
  std::memcpy(ba.data() + offset, &vCount, sizeof(int32_t)); offset += sizeof(int32_t);
  std::memcpy(ba.data() + offset, &iCount, sizeof(int32_t)); offset += sizeof(int32_t);
  std::memcpy(ba.data() + offset, &volType, sizeof(int32_t)); offset += sizeof(int32_t);
  std::memcpy(ba.data() + offset, &extruderId, sizeof(int32_t)); offset += sizeof(int32_t);
  for (int r = 0; r < 4; ++r)
  {
    for (int c = 0; c < 4; ++c)
    {
      const double v = matrix(r, c);
      std::memcpy(ba.data() + offset, &v, sizeof(double));
      offset += sizeof(double);
    }
  }
  if (vCount > 0)
  {
    std::memcpy(ba.data() + offset, its.vertices.data(), vCount * 3 * sizeof(float));
    offset += vCount * 3 * sizeof(float);
  }
  if (iCount > 0)
  {
    std::memcpy(ba.data() + offset, its.indices.data(), iCount * 3 * sizeof(int32_t));
  }
  return ba;
}

bool ProjectService::restoreVolumeSnapshot(int objectIndex, int volumeIndex,
                                               const QByteArray &snapshot,
                                               const QString &volName, int volType)
{
  if (loading_)
  {
    lastError_ = tr("加载中，无法恢复部件");
    emit projectChanged();
    return false;
  }
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
    return false;
  auto *obj = model_->objects[size_t(objectIndex)];
  if (!obj || snapshot.isEmpty())
    return false;

  const int kHeaderBytes = int(4 * sizeof(int32_t) + 16 * sizeof(double));
  if (snapshot.size() < kHeaderBytes)
    return false;

  int offset = 0;
  int32_t vCount = 0, iCount = 0, snapType = 0, snapExtruder = -1;
  std::memcpy(&vCount, snapshot.constData() + offset, sizeof(int32_t)); offset += sizeof(int32_t);
  std::memcpy(&iCount, snapshot.constData() + offset, sizeof(int32_t)); offset += sizeof(int32_t);
  std::memcpy(&snapType, snapshot.constData() + offset, sizeof(int32_t)); offset += sizeof(int32_t);
  std::memcpy(&snapExtruder, snapshot.constData() + offset, sizeof(int32_t)); offset += sizeof(int32_t);
  if (vCount <= 0 || iCount <= 0)
    return false;
  if (offset + vCount * 3 * int(sizeof(float)) + iCount * 3 * int(sizeof(int32_t)) > snapshot.size())
    return false;

  Slic3r::Transform3d trafo = Slic3r::Transform3d::Identity();
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c)
    {
      double v = 0.0;
      std::memcpy(&v, snapshot.constData() + offset, sizeof(double));
      offset += sizeof(double);
      trafo(r, c) = v;
    }

  indexed_triangle_set restored;
  restored.vertices.resize(size_t(vCount));
  restored.indices.resize(size_t(iCount));
  std::memcpy(restored.vertices.data(), snapshot.constData() + offset, vCount * 3 * sizeof(float));
  offset += vCount * 3 * sizeof(float);
  std::memcpy(restored.indices.data(), snapshot.constData() + offset, iCount * 3 * sizeof(int32_t));

  try
  {
    // 快照里带真实的 ModelVolumeType（0..4）；volType 仅作越界兜底
    const int effectiveType = (snapType >= 0 && snapType <= 4) ? snapType : volType;
    auto *vol = obj->add_volume(Slic3r::TriangleMesh(std::move(restored)),
                                static_cast<Slic3r::ModelVolumeType>(effectiveType),
                                /*modify_to_center_geometry=*/false);
    if (!vol)
      return false;
    vol->set_transformation(trafo);
    obj->invalidate_bounding_box();
    vol->name = volName.toStdString();
    if (volType == int(ProjectVolumeType::SvgEmboss))
      vol->emboss_shape.emplace();
    if (snapExtruder >= 0)
      vol->config.set_key_value("extruder", new Slic3r::ConfigOptionInt(snapExtruder));
    vol->set_new_unique_id();

    // add_volume 追加到末尾——挪回 volumeIndex 位置保持顺序（越界则保持追加）
    if (volumeIndex >= 0 && volumeIndex < int(obj->volumes.size()) - 1)
    {
      Slic3r::ModelVolume *moved = obj->volumes.back();
      obj->volumes.pop_back();
      obj->volumes.insert(obj->volumes.begin() + volumeIndex, moved);
    }

    lastError_.clear();
    emit projectChanged();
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
    lastError_ = tr("恢复部件快照失败：未知错误");
    emit projectChanged();
    return false;
  }
}

bool ProjectService::replaceVolumeMeshSnapshot(int objectIndex, int volumeIndex,
                                               const QByteArray &snapshot,
                                               const QString &volName,
                                               const QVariantMap &textConfig)
{
  if (loading_ || !model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
    return false;
  auto *obj = model_->objects[size_t(objectIndex)];
  if (!obj || volumeIndex < 0 || size_t(volumeIndex) >= obj->volumes.size()
      || !obj->volumes[size_t(volumeIndex)] || snapshot.isEmpty())
    return false;

  const int kHeaderBytes = int(4 * sizeof(int32_t) + 16 * sizeof(double));
  if (snapshot.size() < kHeaderBytes)
    return false;

  int offset = 0;
  int32_t vCount = 0, iCount = 0, snapType = 0, snapExtruder = -1;
  std::memcpy(&vCount, snapshot.constData() + offset, sizeof(int32_t)); offset += sizeof(int32_t);
  std::memcpy(&iCount, snapshot.constData() + offset, sizeof(int32_t)); offset += sizeof(int32_t);
  std::memcpy(&snapType, snapshot.constData() + offset, sizeof(int32_t)); offset += sizeof(int32_t);
  std::memcpy(&snapExtruder, snapshot.constData() + offset, sizeof(int32_t)); offset += sizeof(int32_t);
  Q_UNUSED(snapType)
  if (vCount <= 0 || iCount <= 0
      || offset + vCount * 3 * int(sizeof(float)) + iCount * 3 * int(sizeof(int32_t)) > snapshot.size())
    return false;

  Slic3r::Transform3d trafo = Slic3r::Transform3d::Identity();
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c)
    {
      double v = 0.0;
      std::memcpy(&v, snapshot.constData() + offset, sizeof(double));
      offset += sizeof(double);
      trafo(r, c) = v;
    }

  indexed_triangle_set restored;
  restored.vertices.resize(size_t(vCount));
  restored.indices.resize(size_t(iCount));
  std::memcpy(restored.vertices.data(), snapshot.constData() + offset, vCount * 3 * sizeof(float));
  offset += vCount * 3 * sizeof(float);
  std::memcpy(restored.indices.data(), snapshot.constData() + offset, iCount * 3 * sizeof(int32_t));

  auto *vol = obj->volumes[size_t(volumeIndex)];
  vol->set_mesh(Slic3r::TriangleMesh(std::move(restored)));
  vol->set_transformation(trafo);
  if (!volName.isEmpty())
    vol->name = volName.toStdString();
  if (snapExtruder >= 0)
    vol->config.set_key_value("extruder", new Slic3r::ConfigOptionInt(snapExtruder));
  if (textConfig.value(QStringLiteral("valid")).toBool())
  {
    Slic3r::TextConfiguration tc = vol->text_configuration.value_or(Slic3r::TextConfiguration{});
    tc.text = textConfig.value(QStringLiteral("text")).toString().toStdString();
    tc.style.path = textConfig.value(QStringLiteral("fontPath")).toString().toStdString();
    tc.style.prop.size_in_mm = float(textConfig.value(QStringLiteral("height"), 10.0).toDouble());
    const float bold = float(textConfig.value(QStringLiteral("boldness"), 0.0).toDouble());
    if (std::abs(bold) > 1e-6f)
      tc.style.prop.boldness = bold;
    else
      tc.style.prop.boldness.reset();
    if (textConfig.value(QStringLiteral("italic")).toBool())
      tc.style.prop.skew = 0.25f;
    else
      tc.style.prop.skew.reset();
    vol->text_configuration = std::move(tc);
  }
  obj->invalidate_bounding_box();
  lastError_.clear();
  emit projectChanged();
  return true;
}

// ── v5.16 UNDO-03: whole plate-list snapshot ───────────────────────────────
// Upstream truth: plate ops enter the undo stack through Plater::
// _take_snapshot (PartPlate.cpp:7060 "add partplate", :13993 "lock partplate",
// :14033 "move plate", :14074 "delete partplate"). The Qt6 per-command
// equivalent snapshots the whole PartPlateList state into one QByteArray.

namespace {
// "OWPS" plate snapshot header; bumped on any format change.
constexpr quint32 kPlateSnapshotMagic = 0x4F575053u;
// G-06: v2 adds stable per-object ids (Slic3r::ObjectID) parallel to the
// name list and inside each deep object snapshot, so undo reconciliation
// is exact even when several objects share a name (same STL imported on
// different plates). v1 (name-only) snapshots remain readable.
// v3 restores by print identity and records exact per-instance transforms,
// including objects parked off the printable grid.
constexpr quint32 kPlateSnapshotVersion = 3;

struct PlateSnapshotEntry {
  qint32 printIndex = -1;
  std::optional<Slic3r::CustomGCode::Info> codes;
  std::set<std::pair<int, int>> outside;
  bool valid = false;
  QString name;
  bool locked = false;
  bool printable = true;
  qint32 bedType = 0;
  qint32 printSequence = 0;
  qint32 spiralMode = 0;
  qint32 firstLayerSeqChoice = 0;
  QList<qint32> firstLayerSeqOrder;
  qint32 otherLayersSeqChoice = 0;
  struct SeqEntry {
    qint32 beginLayer = 2;
    qint32 endLayer = 100;
    QList<qint32> extruderOrder;
  };
  QList<SeqEntry> otherLayersSeqEntries;
  QList<qint32> filamentMaps;
  qint32 filamentMapMode = 0;
  QList<QPair<qint32, qint32>> members;  ///< (objectIndex, instanceIndex)
  QList<QPair<QString, QString>> configOptions;  ///< (key, serialized value)
};

struct PlateObjectSnapshot {
  struct Instance {
    Slic3r::Transform3d transform = Slic3r::Transform3d::Identity();
    bool printable = true;
  };
  std::vector<Instance> instances;
  qint32 objectIndex = -1;
  quint64 stableId = 0;  ///< G-06 (v2): undo identity of the captured object; 0 = unknown (v1).
  QByteArray full3mf;
  QString name;
  double pos[3] = {0, 0, 0};
  double rot[3] = {0, 0, 0};
  double scale[3] = {1, 1, 1};
  bool printable = true;
  bool visible = true;
  qint32 plateIndex = -1;
};
}  // namespace

QByteArray ProjectService::capturePlateListSnapshot(bool deepObjects) const
{
  if (!m_plateList)
    return {};

  QByteArray buffer;
  QDataStream ds(&buffer, QIODevice::WriteOnly);
  ds << kPlateSnapshotMagic << kPlateSnapshotVersion;

  const int count = m_plateList->plateCount();
  ds << qint32(count) << qint32(m_plateList->currentPlateIndex());

  for (int i = 0; i < count; ++i)
  {
    const OWzx::PartPlate *p = m_plateList->plate(i);
    if (!p)
    {
      ds << false;
      continue;
    }
    ds << true << qint32(p->printIndex());
    const bool hasCodes = model_ && model_->plates_custom_gcodes.count(i);
    ds << hasCodes;
    if (hasCodes) {
      const auto &info = model_->plates_custom_gcodes.at(i);
      ds << qint32(info.mode) << qint32(info.gcodes.size());
      for (const auto &item : info.gcodes)
        ds << item.print_z << qint32(item.type) << qint32(item.extruder)
           << QByteArray::fromStdString(item.color) << QByteArray::fromStdString(item.extra);
    }
    ds << QString::fromStdString(p->name());
    ds << p->isLocked() << p->isPrintable();
    ds << qint32(p->bedType()) << qint32(p->printSequence()) << qint32(p->spiralMode());
    ds << qint32(p->firstLayerSeqChoice());
    const QList<qint32> firstOrder(p->firstLayerSeqOrder().begin(),
                                   p->firstLayerSeqOrder().end());
    ds << qint32(firstOrder.size());
    for (qint32 v : firstOrder) ds << v;
    ds << qint32(p->otherLayersSeqChoice());
    const auto &entries = p->otherLayersSeqEntries();
    ds << qint32(entries.size());
    for (const auto &e : entries)
    {
      ds << qint32(e.beginLayer) << qint32(e.endLayer);
      const QList<qint32> order(e.extruderOrder.begin(), e.extruderOrder.end());
      ds << qint32(order.size());
      for (qint32 v : order) ds << v;
    }
    const auto maps = p->filamentMaps();
    ds << qint32(maps.size());
    for (qint32 v : maps) ds << v;
    ds << qint32(int(p->filamentMapMode()));
    const auto &members = p->objToInstanceSet();
    ds << qint32(members.size());
    for (const auto &pair : members)
      ds << qint32(pair.first) << qint32(pair.second)
         << bool(p->instanceOutsideSet().count(pair));
    // Per-plate DynamicPrintConfig (D-04): key -> ConfigOption::serialize()
    // string; restored via set_deserialize_strict (Config.hpp:2170).
    const std::vector<std::string> keys = p->config().keys();
    ds << qint32(keys.size());
    for (const std::string &k : keys)
    {
      const Slic3r::ConfigOption *opt = p->config().option(k);
      ds << QString::fromStdString(k)
         << QString::fromStdString(opt ? opt->serialize() : std::string());
    }
  }

  const QStringList names = objectNames();
  ds << qint32(names.size());
  for (const QString &n : names) ds << n;

  // Stable undo identities parallel to names survive a previous delete undo.
  // Restore reconciles by history ID first and only
  // falls back to name matching, so duplicate object names can no longer
  // mismatch during undo (delete-plate/clone-plate undo with the same STL on
  // several plates).
  QList<quint64> stableIds;
  if (model_)
  {
    stableIds.reserve(int(model_->objects.size()));
    for (int i = 0; i < int(model_->objects.size()); ++i)
      stableIds << undoObjectId(i);
  }
  ds << qint32(stableIds.size());
  for (quint64 id : stableIds) ds << id;

  ds << qint32(stableIds.size());
  for (int idx = 0; idx < stableIds.size(); ++idx) {
    const auto *object = model_->objects[size_t(idx)];
    if (!object) return {};
    const auto mesh = deepObjects ? captureFullObjectSnapshot(idx, SnapshotPurpose::Undo) : QByteArray{};
    ds << qint32(idx) << stableIds[idx] << mesh << names.value(idx);
    ds << qint32(object->instances.size());
    for (const auto *instance : object->instances) {
      if (!instance) return {};
      const auto &matrix = instance->get_transformation().get_matrix();
      for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 4; ++col)
          ds << matrix(row, col);
      ds << instance->printable;
    }
    ds << objectPrintable(idx) << objectVisible(idx) << qint32(plateIndexForObject(idx));
  }
  return buffer;
}

OWzx::ArrangeSnapshotInput ProjectService::captureArrangeSnapshotInput() const
{
  OWzx::ArrangeSnapshotInput input;
  input.allObjectNames = objectNames();
  if (model_)
  {
    input.stableIds.reserve(int(model_->objects.size()));
    for (int i = 0; i < int(model_->objects.size()); ++i)
      input.stableIds.append(undoObjectId(i));
  }
  if (!m_plateList)
    return input;
  input.currentPlateIndex = m_plateList->currentPlateIndex();
  const int count = m_plateList->plateCount();
  input.plates.reserve(count);
  for (int i = 0; i < count; ++i)
  {
    const OWzx::PartPlate *p = m_plateList->plate(i);
    OWzx::ArrangePlateMeta meta;
    if (!p)
    {
      input.plates.append(meta);
      continue;
    }
    meta.present = true;
    meta.printIndex = p->printIndex();
    if (model_) {
      const auto it = model_->plates_custom_gcodes.find(i);
      if (it != model_->plates_custom_gcodes.end()) meta.codes = it->second;
    }
    meta.name = QString::fromStdString(p->name());
    meta.locked = p->isLocked();
    meta.printable = p->isPrintable();
    meta.bedType = p->bedType();
    meta.printSequence = p->printSequence();
    meta.spiralMode = p->spiralMode();
    meta.firstLayerSeqChoice = p->firstLayerSeqChoice();
    for (int v : p->firstLayerSeqOrder())
      meta.firstLayerSeqOrder.append(v);
    meta.otherLayersSeqChoice = p->otherLayersSeqChoice();
    for (const auto &e : p->otherLayersSeqEntries())
      meta.otherEntries.append({e.beginLayer, e.endLayer, QList<int>(e.extruderOrder.begin(), e.extruderOrder.end())});
    for (int v : p->filamentMaps())
      meta.filamentMaps.append(v);
    meta.filamentMapMode = int(p->filamentMapMode());
    for (const auto &pair : p->objToInstanceSet())
      meta.members.append(pair);
    for (const std::string &k : p->config().keys())
    {
      const Slic3r::ConfigOption *opt = p->config().option(k);
      meta.configSerialized.append({QString::fromStdString(k),
                                    QString::fromStdString(opt ? opt->serialize() : std::string())});
    }
    input.plates.append(meta);
  }
  QSet<qint32> plateObjects;
  for (const auto &meta : input.plates)
    for (const auto &pair : meta.members)
      plateObjects.insert(qint32(pair.first));
  QList<qint32> sorted = plateObjects.values();
  std::sort(sorted.begin(), sorted.end());
  for (qint32 idx : sorted)
  {
    OWzx::ArrangeSnapshotObjectMeta e;
    e.index = int(idx);
    e.stableId = undoObjectId(idx);
    e.name = objectNames().value(int(idx));
    e.pos = objectPosition(int(idx));
    e.rot = objectRotation(int(idx));
    e.scl = objectScale(int(idx));
    e.printable = objectPrintable(int(idx));
    e.visible = objectVisible(int(idx));
    e.plateIndex = plateIndexForObject(int(idx));
    input.objects.append(e);
  }
  return input;
}

void ProjectService::restoreArrangePlateMetas(const QList<OWzx::ArrangePlateMeta> &plates,
                                              int currentPlateIndex)
{
  if (!m_plateList)
    return;
  // Arrange undo already wrote each instance matrix. Reconcile plate
  // identities without running another reflow or parking instances twice.
  const auto previous = m_plateList->printOrder();
  QList<int> order;
  for (const auto &meta : plates) {
    if (!meta.present || meta.printIndex < 0 || order.contains(meta.printIndex)) return;
    order.append(meta.printIndex);
  }
  const int count = int(order.size());
  if (count < 1 || count > OWzx::kMaxPlateCount) return;
  m_plateList->setModel(model_);
  m_plateList->restorePrintOrder(order);
  for (int i = 0; i < count; ++i)
    if (model_ && !previous.contains(order[i]) && plates[i].codes)
      model_->plates_custom_gcodes[i] = *plates[i].codes;
  // Plates whose live state already equals the target meta are left
  // completely untouched (identity, slice validity and any state the
  // meta does not model survive); only changed plates are rewritten.
  const QList<OWzx::ArrangePlateMeta> currentPlates = captureArrangeSnapshotInput().plates;
  for (int i = 0; i < count; ++i)
  {
    OWzx::PartPlate *plate = m_plateList->plate(i);
    if (!plate)
      continue;
    if (i < int(currentPlates.size()) && i < int(plates.size())
        && currentPlates[size_t(i)] == plates[size_t(i)])
      continue;
    plate->clearInstances();
    try {
      plate->config().clear();
    } catch (...) {}
    if (i >= int(plates.size()) || !plates[size_t(i)].present)
      continue;
    const OWzx::ArrangePlateMeta &meta = plates[size_t(i)];
    plate->setName(meta.name.toStdString());
    plate->setLocked(meta.locked);
    plate->setPrintable(meta.printable);
    plate->setBedType(meta.bedType);
    plate->setPrintSequence(meta.printSequence);
    plate->setSpiralMode(meta.spiralMode);
    plate->setFirstLayerSeqChoice(meta.firstLayerSeqChoice);
    plate->setFirstLayerSeqOrder(
        std::vector<int>(meta.firstLayerSeqOrder.begin(), meta.firstLayerSeqOrder.end()));
    plate->setOtherLayersSeqChoice(meta.otherLayersSeqChoice);
    std::vector<OWzx::LayerSeqEntry> entries;
    for (const auto &e : meta.otherEntries)
      entries.push_back({e.beginLayer, e.endLayer, std::vector<int>(e.order.begin(), e.order.end())});
    plate->setOtherLayersSeqEntries(entries);
    plate->setFilamentMaps(std::vector<int>(meta.filamentMaps.begin(), meta.filamentMaps.end()));
    plate->setFilamentMapMode(OWzx::FilamentMapMode(meta.filamentMapMode));
    for (const auto &pair : meta.members)
      plate->addInstance(pair.first, pair.second);
    for (const auto &kv : meta.configSerialized)
    {
      try {
        plate->config().set_deserialize_strict(kv.first.toStdString(), kv.second.toStdString(), false);
      } catch (...) {}
    }
  }
  for (int id : previous)
    if (!order.contains(id)) emit plateRemoved(id);
  const int clamped = std::clamp(currentPlateIndex, 0, count - 1);
  m_plateList->setCurrentPlateIndex(clamped);
  emit plateDataLoaded(m_plateList->plateCount());
}

int ProjectService::indexOfUndoObject(quint64 stableId) const
{
  // This lookup is specific to plate history, not asynchronous job IDs.
  if (!model_ || stableId == 0)
    return -1;
  for (size_t i = 0; i < model_->objects.size(); ++i)
  {
    if (undoObjectId(int(i)) == stableId)
      return int(i);
  }
  return -1;
}

bool ProjectService::restorePlateListSnapshot(const QByteArray &snapshot)
{
  if (loading_ || !m_plateList || snapshot.isEmpty())
    return false;

  // ── Phase 1: parse everything first; state stays untouched on failure ──
  QDataStream ds(snapshot);
  quint32 magic = 0, version = 0;
  ds >> magic >> version;
  // G-06: v2 carries stable object ids; v1 (name-only) stays readable.
  if (magic != kPlateSnapshotMagic || version < 1 || version > kPlateSnapshotVersion)
    return false;

  qint32 count = 0, currentIdx = 0;
  ds >> count >> currentIdx;
  if (count < 1 || count > OWzx::kMaxPlateCount)
    return false;

  QList<int> printOrder;
  QList<PlateSnapshotEntry> plates;
  plates.reserve(count);
  for (qint32 i = 0; i < count; ++i)
  {
    PlateSnapshotEntry e;
    ds >> e.valid;
    if (version >= 3) {
      bool hasCodes = false;
      ds >> e.printIndex >> hasCodes;
      if (!e.valid || e.printIndex < 0 || e.printIndex == std::numeric_limits<int>::max()
          || printOrder.contains(e.printIndex))
        return false;
      printOrder.append(e.printIndex);
      if (hasCodes) {
        auto &info = e.codes.emplace();
        qint32 mode = 0, items = 0;
        ds >> mode >> items;
        if (mode < 0 || mode > Slic3r::CustomGCode::MultiExtruder || items < 0)
          return false;
        info.mode = Slic3r::CustomGCode::Mode(mode);
        for (int k = 0; k < items; ++k) {
          double z = 0.;
          qint32 type = 0, extruder = 0;
          QByteArray color, extra;
          ds >> z >> type >> extruder >> color >> extra;
          if (ds.status() != QDataStream::Ok || type < 0 || type > Slic3r::CustomGCode::Unknown)
            return false;
          info.gcodes.push_back({z, Slic3r::CustomGCode::Type(type), extruder,
                                 color.toStdString(), extra.toStdString()});
        }
      }
    }
    if (e.valid)
    {
      ds >> e.name >> e.locked >> e.printable;
      ds >> e.bedType >> e.printSequence >> e.spiralMode;
      ds >> e.firstLayerSeqChoice;
      qint32 n = 0;
      ds >> n;
      for (qint32 k = 0; k < n; ++k) { qint32 v = 0; ds >> v; e.firstLayerSeqOrder.append(v); }
      ds >> e.otherLayersSeqChoice;
      ds >> n;
      for (qint32 k = 0; k < n; ++k)
      {
        PlateSnapshotEntry::SeqEntry se;
        qint32 m = 0;
        ds >> se.beginLayer >> se.endLayer >> m;
        for (qint32 j = 0; j < m; ++j) { qint32 v = 0; ds >> v; se.extruderOrder.append(v); }
        e.otherLayersSeqEntries.append(se);
      }
      ds >> n;
      for (qint32 k = 0; k < n; ++k) { qint32 v = 0; ds >> v; e.filamentMaps.append(v); }
      ds >> e.filamentMapMode;
      ds >> n;
      for (qint32 k = 0; k < n; ++k)
      {
        qint32 obj = 0, inst = 0;
        ds >> obj >> inst;
        e.members.append(qMakePair(obj, inst));
        if (version >= 3) {
          bool outside = false;
          ds >> outside;
          if (outside) e.outside.emplace(obj, inst);
        }
      }
      ds >> n;
      for (qint32 k = 0; k < n; ++k)
      {
        QString key, value;
        ds >> key >> value;
        e.configOptions.append(qMakePair(key, value));
      }
    }
    plates.append(e);
  }

  qint32 nameCount = 0;
  ds >> nameCount;
  QStringList targetNames;
  targetNames.reserve(nameCount);
  for (qint32 i = 0; i < nameCount; ++i)
  {
    QString n;
    ds >> n;
    targetNames.append(n);
  }

  // G-06 (v2): stable ids parallel to targetNames. Empty for v1 snapshots,
  // which keep the legacy by-name reconciliation below.
  QList<quint64> targetIds;
  if (version >= 2)
  {
    qint32 idCount = 0;
    ds >> idCount;
    targetIds.reserve(idCount);
    for (qint32 i = 0; i < idCount; ++i)
    {
      quint64 id = 0;
      ds >> id;
      targetIds.append(id);
    }
  }

  qint32 deepCount = 0;
  ds >> deepCount;
  QList<PlateObjectSnapshot> deepObjects;
  deepObjects.reserve(deepCount);
  for (qint32 i = 0; i < deepCount; ++i)
  {
    PlateObjectSnapshot o;
    double posx = 0, posy = 0, posz = 0, rotx = 0, roty = 0, rotz = 0;
    double sclx = 1, scly = 1, sclz = 1;
    ds >> o.objectIndex;
    if (version >= 2)
      ds >> o.stableId;
    ds >> o.full3mf >> o.name;
    if (version >= 3) {
      qint32 instances = 0;
      ds >> instances;
      constexpr int instanceBytes = 12 * sizeof(double) + sizeof(quint8);
      if (instances < 0 || instances > ds.device()->bytesAvailable() / instanceBytes)
        return false;
      o.instances.resize(size_t(instances));
      for (auto &instance : o.instances) {
        for (int row = 0; row < 3; ++row)
          for (int col = 0; col < 4; ++col)
            ds >> instance.transform(row, col);
        ds >> instance.printable;
      }
    } else {
      ds >> posx >> posy >> posz >> rotx >> roty >> rotz >> sclx >> scly >> sclz;
    }
    ds >> o.printable >> o.visible >> o.plateIndex;
    o.pos[0] = posx; o.pos[1] = posy; o.pos[2] = posz;
    o.rot[0] = rotx; o.rot[1] = roty; o.rot[2] = rotz;
    o.scale[0] = sclx; o.scale[1] = scly; o.scale[2] = sclz;
    deepObjects.append(std::move(o));
  }
  if (ds.status() != QDataStream::Ok)
    return false;

  const int prevCurrent = m_plateList->currentPlateIndex();
  const auto previousOrder = m_plateList->printOrder();
  if (version >= 3) {
    QHash<quint64, int> current;
    if (model_)
      for (int i = 0; i < int(model_->objects.size()); ++i)
        current.insert(undoObjectId(i), i);
    if (targetIds.size() != deepObjects.size()) return false;
    for (int i = 0; i < deepObjects.size(); ++i) {
      const auto &entry = deepObjects.at(i);
      if (entry.objectIndex != i || entry.stableId != targetIds[i]) return false;
      const int live = current.value(entry.stableId, -1);
      if (live < 0 && entry.full3mf.isEmpty()) return false;
      if (live >= 0 && model_->objects[size_t(live)]->instances.size() != entry.instances.size())
        return false;
    }
    for (const auto &plate : plates)
      for (const auto &member : plate.members)
        if (model_ && (member.first < 0 || member.first >= deepObjects.size()
            || size_t(member.second) >= deepObjects.at(member.first).instances.size()))
          return false;
  }

  // ── Phase 2: reconcile the object list ──
  // 2a. Remove objects that were not in the snapshot (clone-plate undo). The
  // mock duplicateObject branch can insert mid-list, so re-scan after each
  // delete instead of assuming the extras sit at the tail.
  // G-06: v2 snapshots reconcile by STABLE object id — exact even when
  // several objects share a name (same STL on different plates). v1
  // snapshots (empty id list) keep the legacy by-name multiset match.
  bool removedAny = true;
  while (removedAny)
  {
    removedAny = false;
    if (!targetIds.isEmpty())
    {
      if (!model_)
        break;
      QSet<quint64> remaining(targetIds.cbegin(), targetIds.cend());
      for (size_t i = 0; i < model_->objects.size(); ++i)
      {
        const quint64 sid = undoObjectId(int(i));
        if (remaining.remove(sid))
          continue;
        if (!deleteObject(int(i))) return false;
        removedAny = true;
        break;
      }
    }
    else
    {
      const QStringList current = objectNames();
      QStringList remaining = targetNames;
      for (int i = 0; i < current.size(); ++i)
      {
        const int pos = remaining.indexOf(current[i]);
        if (pos < 0)
        {
          if (!deleteObject(i)) return false;
          removedAny = true;
          break;
        }
        remaining.removeAt(pos);
      }
    }
  }

  // 2b. Re-insert missing deep-snapshot objects at their original indices
  // (delete-plate undo: members that died with the plate come back with full
  // mesh/volumes/config — UNDO-01 captureFullObjectSnapshot fidelity).
  // G-06: survivors are resolved by stable id first (exact under duplicate
  // names); v1 snapshots without ids fall back to the index+name check.
  for (const PlateObjectSnapshot &o : deepObjects)
  {
    int existingIdx = -1;
    if (o.stableId != 0)
    {
      existingIdx = o.objectIndex >= 0 && o.objectIndex < modelCount_ &&
                    undoObjectId(o.objectIndex) == o.stableId
          ? o.objectIndex : indexOfUndoObject(o.stableId);
    }
    else if (o.objectIndex >= 0 && o.objectIndex < objectNames().size()
             && objectNames().value(o.objectIndex) == o.name)
    {
      existingIdx = o.objectIndex;
    }
    if (existingIdx < 0 && !o.full3mf.isEmpty())
      existingIdx = restoreFullObjectSnapshot(
          o.full3mf, o.objectIndex, o.name, o.printable, o.visible, o.plateIndex);
    if (existingIdx < 0) {
      if (version >= 3) return false;
      continue;
    }
    if (version >= 3) {
      auto *object = model_->objects[size_t(existingIdx)];
      if (object->instances.size() != o.instances.size()) return false;
      bool moved = false;
      for (size_t ii = 0; ii < o.instances.size(); ++ii) {
        auto *instance = object->instances[ii];
        instance->printable = o.instances[ii].printable;
        if (instance->get_transformation().get_matrix().matrix() == o.instances[ii].transform.matrix())
          continue;
        Slic3r::Geometry::Transformation pose;
        pose.set_matrix(o.instances[ii].transform);
        instance->set_transformation(pose);
        moved = true;
      }
      if (moved) object->invalidate_bounding_box();
    } else {
      setObjectPosition(existingIdx, float(o.pos[0]), float(o.pos[1]), float(o.pos[2]));
      setObjectRotation(existingIdx, float(o.rot[0]), float(o.rot[1]), float(o.rot[2]));
      setObjectScale(existingIdx, float(o.scale[0]), float(o.scale[1]), float(o.scale[2]));
    }
  }

  if (version >= 3) {
    if (model_) syncObjectMetadataMirrors();
    m_plateList->setModel(model_);
    m_plateList->restorePrintOrder(printOrder);
    // Live edits to a surviving plate follow its identity. Only resurrected
    // plates need the codes carried by the snapshot.
    if (model_) {
      for (int i = 0; i < count; ++i)
        if (!previousOrder.contains(printOrder[i]) && plates.at(i).codes)
          model_->plates_custom_gcodes[i] = std::move(*plates[i].codes);
    }
  } else {
    while (m_plateList->plateCount() > count)
      m_plateList->deletePlate(m_plateList->plateCount() - 1);
    while (m_plateList->plateCount() < count)
      m_plateList->createPlate(false);
  }

  for (qint32 i = 0; i < count; ++i)
  {
    OWzx::PartPlate *p = m_plateList->plate(int(i));
    const PlateSnapshotEntry &e = plates[int(i)];
    if (!p || !e.valid)
      continue;
    p->setName(e.name.toStdString());
    p->setLocked(e.locked);
    p->setPrintable(e.printable);
    p->setBedType(int(e.bedType));
    p->setPrintSequence(int(e.printSequence));
    p->setSpiralMode(int(e.spiralMode));
    p->setFirstLayerSeqChoice(int(e.firstLayerSeqChoice));
    p->setFirstLayerSeqOrder(std::vector<int>(e.firstLayerSeqOrder.begin(),
                                              e.firstLayerSeqOrder.end()));
    p->setOtherLayersSeqChoice(int(e.otherLayersSeqChoice));
    std::vector<OWzx::LayerSeqEntry> entries;
    entries.reserve(size_t(e.otherLayersSeqEntries.size()));
    for (const auto &se : e.otherLayersSeqEntries)
    {
      OWzx::LayerSeqEntry le;
      le.beginLayer = int(se.beginLayer);
      le.endLayer = int(se.endLayer);
      le.extruderOrder.assign(se.extruderOrder.begin(), se.extruderOrder.end());
      entries.push_back(std::move(le));
    }
    p->setOtherLayersSeqEntries(std::move(entries));
    p->setFilamentMaps(std::vector<int>(e.filamentMaps.begin(), e.filamentMaps.end()));
    p->setFilamentMapMode(int(e.filamentMapMode));
    const auto &members = p->objToInstanceSet();
    if (members.size() != size_t(e.members.size()) ||
        !std::equal(members.begin(), members.end(), e.members.cbegin()) ||
        p->instanceOutsideSet() != e.outside) {
      p->clearInstances();
      for (const auto &pair : e.members)
        p->addInstance(pair.first, pair.second);
      for (auto [oi, ii] : e.outside)
        p->setInstanceOutside(oi, ii, true);
    }
    p->config().clear();
    for (const auto &kv : e.configOptions)
    {
      try
      {
        p->config().set_deserialize_strict(kv.first.toStdString(),
                                           kv.second.toStdString());
      }
      catch (...)
      {
        // Unknown key / bad value for this build's config schema — skip it
        // (the scalar plate fields above already carry the visible state).
      }
    }
  }

  m_plateList->setCurrentPlateIndex(int(qBound<qint32>(0, currentIdx, count - 1)));
  m_plateList->refreshPlateOrigins();
  const auto restoredOrder = m_plateList->printOrder();
  for (int old : previousOrder)
    if (!restoredOrder.contains(old))
      emit plateRemoved(old);

  emit projectChanged();
  emit plateDataLoaded(m_plateList->plateCount());
  if (currentPlateIndex() != prevCurrent ||
      previousOrder.value(prevCurrent, -1) != platePrintIndex(currentPlateIndex()))
    emit plateSelectionChanged();
  return true;
}

// ── v5.16 UNDO-04: FacetsAnnotation snapshot ───────────────────────────────
// Upstream truth: painter gizmos commit through Plater::_take_snapshot(
// GizmoAction) so every stroke is undoable. The Qt6 equivalent serializes the
// FacetsAnnotation's TriangleSplittingData (TriangleSelector.hpp:253) — the
// same data the 3MF writer persists (Model.cpp:3336 get_triangle_as_string
// reads exactly these vectors).

namespace {
// "OWPT" paint snapshot header; bumped on any format change.
constexpr quint32 kPaintSnapshotMagic = 0x4F575054u;
constexpr quint32 kPaintSnapshotVersion = 1;
}  // namespace

QByteArray ProjectService::capturePaintSnapshot(int objectIndex, int volumeIndex,
                                                    int kind, int textureSlot) const
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
    return {};
  const Slic3r::ModelObject *mo = model_->objects[size_t(objectIndex)];
  if (!mo || volumeIndex < 0 || size_t(volumeIndex) >= mo->volumes.size())
    return {};
  const Slic3r::ModelVolume *mv = mo->volumes[size_t(volumeIndex)];
  if (!mv || kind < 0 || kind > 4)
    return {};
  // B5-A: kind 4 (TextureDisplacement) reads one of the 8 per-layer masks.
  const Slic3r::FacetsAnnotation &fa =
      kind == 0 ? mv->supported_facets
                : (kind == 1 ? mv->seam_facets
                             : (kind == 2 ? mv->mmu_segmentation_facets
                                          : (kind == 3 ? mv->fuzzy_skin_facets
                                                       : mv->texture_displacement_facet(
                                                             clampedTextureSlot(textureSlot)))));
  const auto &data = fa.get_data();

  // used_states is written verbatim for a painted annotation, but a
  // FacetsAnnotation that was clear()ed/reset()ed keeps a STALE used_states
  // array behind an empty triangles_to_split (upstream FacetsAnnotation::reset
  // clears only triangles_to_split/bitstream, Model.cpp:4221 — the 3MF writer
  // recomputes used_states on its own path, so a reload of the same state
  // serializes none). Capture what a 3mf round-trip would produce: an empty
  // annotation captures header-only, byte-stable.
  const bool annotationEmpty = data.triangles_to_split.empty();

  QByteArray buffer;
  QDataStream ds(&buffer, QIODevice::WriteOnly);
  ds << kPaintSnapshotMagic << kPaintSnapshotVersion;
  ds << qint32(data.triangles_to_split.size());
  for (const auto &m : data.triangles_to_split)
    ds << qint32(m.triangle_idx) << qint32(m.bitstream_start_idx);
  ds << qint32(data.bitstream.size());
  for (bool b : data.bitstream) ds << quint8(b ? 1 : 0);
  ds << qint32(annotationEmpty ? 0 : qint32(data.used_states.size()));
  if (!annotationEmpty)
    for (bool b : data.used_states) ds << quint8(b ? 1 : 0);
  return buffer;
}

bool ProjectService::restorePaintSnapshot(int objectIndex, int volumeIndex,
                                              int kind, const QByteArray &snapshot,
                                              int textureSlot)
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
    return false;
  if (snapshot.isEmpty())
    return false;
  QDataStream ds(snapshot);
  quint32 magic = 0, version = 0;
  ds >> magic >> version;
  if (magic != kPaintSnapshotMagic || version != kPaintSnapshotVersion)
    return false;

  Slic3r::TriangleSelector::TriangleSplittingData data;
  qint32 n = 0;
  ds >> n;
  if (n < 0)
    return false;
  data.triangles_to_split.reserve(size_t(n));
  for (qint32 i = 0; i < n; ++i)
  {
    qint32 triangleIdx = -1, bitStart = -1;
    ds >> triangleIdx >> bitStart;
    data.triangles_to_split.emplace_back(int(triangleIdx), int(bitStart));
  }
  ds >> n;
  if (n < 0)
    return false;
  data.bitstream.reserve(size_t(n));
  for (qint32 i = 0; i < n; ++i)
  {
    quint8 bit = 0;
    ds >> bit;
    data.bitstream.push_back(bit != 0);
  }
  ds >> n;
  if (n > 0)
  {
    data.used_states.reserve(size_t(n));
    for (qint32 i = 0; i < n; ++i)
    {
      quint8 bit = 0;
      ds >> bit;
      data.used_states.push_back(bit != 0);
    }
  }
  if (ds.status() != QDataStream::Ok)
    return false;

  const PaintKind pk = static_cast<PaintKind>(kind);

  // Rebuild a selector over the live volume mesh, deserialize the snapshot
  // into it (the same route upstream's 3MF paint load takes) and write it
  // back through FacetsAnnotation::set (serialize + touch -> re-slice). An
  // empty snapshot takes the same path: deserializing empty data leaves the
  // selector pristine and serialize() re-emits an empty TriangleSplittingData
  // (FacetsAnnotation::reset would leave used_states dirty from the previous
  // paint — serialize() recomputes it, Model.cpp:3315-3324).
  auto mesh = volumeMeshTriangleMesh(objectIndex, volumeIndex);
  if (!mesh)
    return false;
  Slic3r::TriangleSelector selector(*mesh);
  selector.deserialize(data, /*needs_reset=*/true);
  // B5-A: the texture-displacement write routes to the captured slot (the
  // other kinds ignore the slot argument).
  return writePaintToModelVolume(objectIndex, volumeIndex, pk, selector,
                                 pk == PaintKind::TextureDisplacement
                                     ? clampedTextureSlot(textureSlot)
                                     : 0);
}

namespace {
// Batch 4B: single source for the PaintKind -> FacetsAnnotation mapping
// (Support/Seam/Mmu/FuzzySkin), so every reader sees fuzzy_skin_facets.
// B5-A: TextureDisplacement routes to one of the 8 per-layer masks via slot.
const Slic3r::FacetsAnnotation &facetAnnotationForKind(
    const Slic3r::ModelVolume &mv, PaintKind kind, int textureSlot = 0)
{
  switch (kind) {
    case PaintKind::Support: return mv.supported_facets;
    case PaintKind::Seam:    return mv.seam_facets;
    case PaintKind::Mmu:     return mv.mmu_segmentation_facets;
    case PaintKind::FuzzySkin: return mv.fuzzy_skin_facets;
    case PaintKind::TextureDisplacement:
      return mv.texture_displacement_facet(clampedTextureSlot(textureSlot));
  }
  return mv.supported_facets;
}
} // namespace

bool ProjectService::deserializePaintIntoSelector(int objectIndex, int volumeIndex,
                                                      PaintKind kind,
                                                      Slic3r::TriangleSelector &selector,
                                                      int textureSlot) const
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
    return false;
  const Slic3r::ModelObject *mo = model_->objects[size_t(objectIndex)];
  if (!mo || volumeIndex < 0 || size_t(volumeIndex) >= mo->volumes.size())
    return false;
  const Slic3r::ModelVolume *mv = mo->volumes[size_t(volumeIndex)];
  if (!mv)
    return false;
  const Slic3r::FacetsAnnotation &fa = facetAnnotationForKind(*mv, kind, textureSlot);
  if (fa.get_data().triangles_to_split.empty())
    selector.reset();
  else
    selector.deserialize(fa.get_data(), /*needs_reset=*/true);
  return true;
}

bool ProjectService::hasPaintOnModelVolume(int objectIndex, int volumeIndex,
                                           PaintKind kind, int textureSlot) const
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
    return false;
  const Slic3r::ModelObject *mo = model_->objects[size_t(objectIndex)];
  if (!mo || volumeIndex < 0 || size_t(volumeIndex) >= mo->volumes.size())
    return false;
  const Slic3r::ModelVolume *mv = mo->volumes[size_t(volumeIndex)];
  if (!mv)
    return false;
  const Slic3r::FacetsAnnotation &fa = facetAnnotationForKind(*mv, kind, textureSlot);
  return !fa.empty();
}

int ProjectService::objectTriangleCount(int objectIndex) const
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size() || !model_->objects[size_t(objectIndex)])
    return 0;

  int total = 0;
  for (const auto *vol : model_->objects[size_t(objectIndex)]->volumes)
  {
    if (vol)
      total += int(vol->mesh().its.indices.size());
  }
  return total;
}

int ProjectService::objectOpenEdges(int objectIndex) const
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size() || !model_->objects[size_t(objectIndex)])
    return 0;
  return model_->objects[size_t(objectIndex)]->get_object_stl_stats().open_edges;
}

int ProjectService::objectRepairedErrors(int objectIndex) const
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size() || !model_->objects[size_t(objectIndex)])
    return 0;
  return model_->objects[size_t(objectIndex)]->get_repaired_errors_count();
}

float ProjectService::objectVolume(int objectIndex) const
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size() || !model_->objects[size_t(objectIndex)])
    return 0.f;
  return model_->objects[size_t(objectIndex)]->get_object_stl_stats().volume;
}

// Phase 237 (VIEW-04): per-object unit inference, porting the upstream
// saved-unit heuristics (Model.cpp:763-815 volume thresholds + the else-if
// order Plater.cpp:4237-4253 applies them in). The raw STL volume is the
// exact metric Model::looks_like_saved_in_meters / looks_like_imperial_units
// read, and objectVolume() already exposes get_object_stl_stats().volume.
int ProjectService::loadedObjectUnitHint(int objectIndex) const
{
  static constexpr double kVolumeThresholdMeters = 0.008;   // Model.cpp:803 (0.2*0.2*0.2)
  static constexpr double kVolumeThresholdInches = 8.0;    // Model.cpp:763 (2*2*2)

  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size()
      || !model_->objects[size_t(objectIndex)])
    return 0;
  const double volume = double(model_->objects[size_t(objectIndex)]->get_object_stl_stats().volume);
  if (volume < kVolumeThresholdMeters)
    return 1; // looks_like_saved_in_meters: offer x1000 (m -> mm)
  if (volume < kVolumeThresholdInches)
    return 2; // looks_like_imperial_units: offer x25.4 (in -> mm)
  return 0;
}

// Phase 237 (VIEW-04): port of Model::removed_objects_with_zero_volume
// (Model.cpp:830-844, called from Plater.cpp:4231 after every non-project
// model load). Deletes objects whose raw STL volume is below the 1e-10
// epsilon and refreshes the mirror arrays so the UI list stays consistent.
int ProjectService::removeObjectsWithZeroVolume()
{
  static constexpr double kZeroVolume = 0.0000000001; // Model.cpp:830

  if (!model_ || model_->objects.empty())
    return 0;

  int removed = 0;
  for (int i = int(model_->objects.size()) - 1; i >= 0; --i)
  {
    const auto *obj = model_->objects[size_t(i)];
    if (obj && double(obj->get_object_stl_stats().volume) < kZeroVolume)
    {
      deleteObject(i);
      ++removed;
    }
  }
  if (removed > 0)
    syncTransformsFromModel();
  return removed;
}

// Phase 237 (VIEW-06): world-space union bbox of the given objects across
// their instances, in GL coords (x=sx, y=sz, z=sy — the same swap
// objectPosition applies). Backs EditorViewModel::scaleSelectionToFitBed,
// which ports upstream Selection::scale_to_fit_print_volume
// (Selection.cpp:1419-1508, rectangle branch at :1449-1462).
