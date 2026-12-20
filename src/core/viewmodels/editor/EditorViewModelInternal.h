#pragma once

#include "core/viewmodels/EditorViewModel.h"

#include "core/services/ProjectService.h"
#include "core/services/StepMeshPrompt.h"
#include "core/services/SliceService.h"
#include "core/services/SliceArtifactExtractor.h"  // Batch 4A slice_info hand-off
#include "core/services/UndoRedoManager.h"
#include "core/services/UndoCommands.h"
#include "core/services/project/ArrangeJob.h"  // AU-1: arrange snapshot/compute types
#include <QtConcurrent/QtConcurrentRun>
#include "core/model/PartPlateList.h"
// X6: the object-list panel scene-tree bridge lives in core/model (next to
// PartPlate); it reads this VM's service and signals, and routes mutations
// back through the undo-wired methods below.
#include "core/model/SceneTreeModel.h"
#include "core/rendering/AssemblyMeasureGeometry.h"
#include "core/rendering/SceneRenderStore.h"
#include "core/viewmodels/ConfigViewModel.h"
#include "core/services/PresetService.h" // Phase 222: activeFilamentColours()
// Multi-nozzle batch A: printer capability snapshot + assignment/validation.
#include "core/services/SliceConfigBuilder.h"
#include "core/services/MultiNozzleService.h"
// Multi-nozzle batch B: IDEX/IQEX parallel zone layout (Slic3r engine call,
// IMEXZones.cpp — links from the from-source libslic3r build).
#include <libslic3r/IMEXZones.hpp>
// Phase 114 (MEASURE-03): MeasureEngine instantiates Measure::Measuring per
// volume from ProjectService::volumeMeshIts (Phase 112 ITS accessor) and
// scrubs the SurfaceFeature back-pointers at the boundary (pitfall 6). The
// SceneRaycaster (Phase 113) produces the hit that feeds getFeature.
#include "core/rendering/MeasureEngine.h"
// Phase 115 (MEASURE-04): SceneRaycaster runs the two-stage pick stage-2
// (per-triangle ITS raycast over the stage-1 candidate volumes only --
// pitfall 7 mitigation). The candidate list handed to hitTest is the single
// stage-1 survivor (RhiViewport::pickSourceObjectAt), so the per-frame cost
// is O(hit volume), NOT O(all volumes) (the upstream perf bug).
#include "core/rendering/SceneRaycaster.h"
#include "core/rendering/GizmoVertex.h" // canonical 7-float vertex layout (shared with renderer)
// Phase 120 (PAINT-01): PaintEngine owns per-volume TriangleSelector instances
// (reused libslic3r code -- TriangleSelector.hpp, NOT reimplemented) and drives
// select_patch from the stage-2 hit. Built from the same ProjectService
// mesh source (volumeMeshTriangleMesh, the aliasing shared_ptr that keeps the
// TriangleMesh alive for the selector's reference).
#include "core/rendering/PaintEngine.h"
#include "core/util/PrintableArea.h" // owzx::flatPointCoords (XxY preset point normalization)
#include <libslic3r/Geometry.hpp>  // Geometry::assemble_transform (canonical TRS)
#include <libslic3r/Point.hpp>     // Vec3d / Transform3d for world-transform rebuild
#include <libslic3r/QuadricEdgeCollapse.hpp>
#include <libslic3r/TriangleSelector.hpp>  // EnforcerBlockerType + select_patch
#include <libslic3r/TriangleMesh.hpp>  // v5.16 bed_model STL loader (ReadSTLFile)
#include <libslic3r/Model.hpp>     // U13: export worker snapshot (Model deep copy)
#include <libslic3r/PrintConfig.hpp>  // P3: print_config_def fuzzy_skin default (config-channel fallback)
#include <QFileInfo>
#include <QFile>
#include <QDir>
#include <QUrl>
#include <QPointer> // U13: async export delivery guard
#include <QVector4D>
#include <QMatrix4x4> // Phase 240 (GIZ-03): flatten rotation math
#include <QQuaternion> // Phase 240 (GIZ-03): QQuaternion::rotationTo
#include <QSettings>
#include <QTemporaryDir>
#include <QScopeGuard> // refreshMeshCacheAndFitHint: transform-channel notify on every exit
#include <QCoreApplication>
#include <QtConcurrent/QtConcurrentRun> // Phase 240 (GIZ-06): simplify preview job / U13 export worker
#include <QFutureWatcher> // P15.11: drag-time clearance preview compute delivery
#include <algorithm>

#include <limits>
#include <QSet>
#include <QTimer>
#include <set>
#include <cstring> // memcpy
#include <cmath>
#include <QDebug>
#include <QMap>


namespace OWzx::EditorInternal
{
constexpr float kRadiansToDegrees = 180.0f / float(M_PI);

// U4: RAII scope for the synchronous GUI-blocking operation flags
// (m_importing / m_arranging / m_exporting). The constructor flips the flag
// and emits stateChanged -- BackendContext's direct-connection busy-cursor
// slot runs inline and applies the override cursor BEFORE the blocking call
// starts; the destructor resets and re-emits, so EVERY path out of the run
// (normal return, early return, a Slic3r exception) releases the cursor.
// No cursor code here: the pairing policy lives in BackendContext's central
// manager; this scope only makes the state observable and exception-safe.
// S1 (2026-10-15): the flips also emit the busyStateChanged cluster signal
// (U4's states ride the named cluster now; the umbrella emission stays for
// unmigrated consumers until the S1 umbrella deletion).
class SyncBusyScope
{
public:
  SyncBusyScope(EditorViewModel *vm, bool EditorViewModel::*flag)
      : vm_(vm), flag_(flag)
  {
    vm_->*flag_ = true;
    emit vm_->busyStateChanged();
    emit vm_->stateChanged();
  }
  ~SyncBusyScope()
  {
    vm_->*flag_ = false;
    emit vm_->busyStateChanged();
    emit vm_->stateChanged();
  }
  SyncBusyScope(const SyncBusyScope &) = delete;
  SyncBusyScope &operator=(const SyncBusyScope &) = delete;
private:
  EditorViewModel *vm_;
  bool EditorViewModel::*flag_;
};

// Phase 129 (POLISH-01): flipped to true. Phase 121-123 shipped real PaintEngine
// + SceneRaycaster + renderPaintOverlay; the Support/Seam/MMU paint gizmos now
// have real triangle picking. The stale false caused gizmoStatusText to falsely
// report "viewport triangle picking unavailable".
constexpr bool kViewportTrianglePickingAvailable = true;
// Phase 137 (CGAL-02/03): flipped to true. Phase 136 patched MeshBoolean.cpp
// for CGAL 5.4 compat (corefinement.h is available in 5.4); MeshBoolean +
// Drill are now compilable and activatable without upgrading CGAL.
constexpr bool kCgalMeshBooleanAvailable = true;

// ── P3: FuzzySkin gizmo backend helpers ─────────────────────────────────────
// Upstream FuzzySkinType representation tables, mirrored verbatim from
// PrintConfig.cpp:3906-3916 (enum_values / enum_labels; index == enum int).
// The Qt config channel represents coEnum options as their upstream label
// string (readConfigValue coEnum branch, ProjectService.cpp:322-331;
// writeConfigValue maps the label back to the int, :390-406), so the
// resolver below must accept the label, the upstream value token, and a
// plain int (mock-mode overrides store raw values).
constexpr int kFuzzySkinEnumCount = 6;
constexpr const char *kFuzzySkinEnumValues[kFuzzySkinEnumCount] = {
    "none", "external", "hole", "all", "allwalls", "disabled_fuzzy"};
constexpr const char *kFuzzySkinEnumLabels[kFuzzySkinEnumCount] = {
    "Painted only", "Contour", "Hole", "Contour and hole", "All walls",
    "Disabled"};

// Resolve any stored representation of a FuzzySkinType into the enum int.
// Returns -1 for an invalid/unknown representation (the callers surface that
// as "unknown mode" instead of guessing).
inline int fuzzySkinStateFromVariant(const QVariant &value)
{
  if (!value.isValid())
    return -1;
  if (value.typeId() == QMetaType::Int || value.typeId() == QMetaType::LongLong)
  {
    bool ok = false;
    const int v = value.toInt(&ok);
    return (ok && v >= 0 && v < kFuzzySkinEnumCount) ? v : -1;
  }
  const QString text = value.toString();
  for (int i = 0; i < kFuzzySkinEnumCount; ++i)
  {
    if (text.compare(QLatin1String(kFuzzySkinEnumValues[i]), Qt::CaseInsensitive) == 0
        || text.compare(QLatin1String(kFuzzySkinEnumLabels[i]), Qt::CaseInsensitive) == 0)
      return i;
  }
  return -1;
}

// Phase 93 (ASMROUTE-02): parse the cached mesh blob into a map of
// sourceObjectIndex -> unioned AABB. Consumed by
// refreshAssembleViewDataPool() (feeds the pool's ModelObjectsInfo).
// X3: the former second consumer selectedVolumeBoundsForAssemblyMeasure()
// (Phase 92's two-selected-bounds read for the AABB measure approximation)
// was removed with the approximation — the assembly measure readouts come
// from the picked-feature flow (MeasureEngine). Returns an empty map on a
// malformed blob (same early-return contract as the Phase 92 inline parse).
// The blob
// format mirrors PrepareSceneData::setModelMeshData: [objectCount int32] then
// per-batch [renderObjectId int32][triangleCount int32][verts...], followed by
// a 6-float global bbox trailer (skipped here).
// S3 (2026-10-14): decomposed blobs (magic 'MDS2') carry VOLUME-LOCAL
// vertices -- batchWorldTransforms (ProjectService::
// meshBatchInstanceTransforms, one entry per blob batch) composes them into
// world coordinates here so every consumer keeps its world-bounds contract.
// Collects per-source-object world AABBs directly from an immutable
// SceneSnapshot + live per-batch world transforms. Translate-only batches
// resolve in O(1) from chunk->localBounds; rotated/scaled batches evaluate
// exact vertex bounds from chunk->positions (zero MDS3 blob parsing).
inline QMap<int, PrepareSceneData::ModelBounds>
collectSourceObjectBoundsFromSnapshot(const OWzx::SceneSnapshot &snapshot,
                                      const QList<QMatrix4x4> &liveTransforms)
{
  QMap<int, PrepareSceneData::ModelBounds> result;
  const int batchCount = int(snapshot.batches.size());
  const bool useLive = (liveTransforms.size() == batchCount);

  auto isTranslateOnly = [](const QMatrix4x4 &m) -> bool {
    const float *d = m.constData();
    constexpr float kEps = 1e-6f;
    return std::abs(d[0] - 1.0f) <= kEps && std::abs(d[1]) <= kEps && std::abs(d[2]) <= kEps
        && std::abs(d[4]) <= kEps && std::abs(d[5] - 1.0f) <= kEps && std::abs(d[6]) <= kEps
        && std::abs(d[8]) <= kEps && std::abs(d[9]) <= kEps && std::abs(d[10] - 1.0f) <= kEps
        && std::abs(d[3]) <= kEps && std::abs(d[7]) <= kEps && std::abs(d[11]) <= kEps
        && std::abs(d[15] - 1.0f) <= kEps;
  };

  for (int i = 0; i < batchCount; ++i)
  {
    const OWzx::SceneBatchSnapshot &batch = snapshot.batches.at(i);
    if (batch.sourceObjectIndex < 0 || !batch.chunk || batch.chunk->isEmpty())
      continue;

    const QMatrix4x4 &worldMat = useLive ? liveTransforms.at(i) : batch.worldTransform;
    PrepareSceneData::ModelBounds batchBounds{};
    if (isTranslateOnly(worldMat))
    {
      const float tx = worldMat.constData()[12];
      const float ty = worldMat.constData()[13];
      const float tz = worldMat.constData()[14];
      batchBounds = PrepareSceneData::ModelBounds{
          batch.chunk->localBounds.minX + tx,
          batch.chunk->localBounds.minY + ty,
          batch.chunk->localBounds.minZ + tz,
          batch.chunk->localBounds.maxX + tx,
          batch.chunk->localBounds.maxY + ty,
          batch.chunk->localBounds.maxZ + tz};
    }
    else
    {
      const float *pos = batch.chunk->positions.data();
      const int vcount = batch.chunk->vertexCount();
      bool first = true;
      for (int vi = 0; vi < vcount; ++vi)
      {
        const QVector3D w = worldMat.map(QVector3D(
            pos[size_t(vi) * 3 + 0],
            pos[size_t(vi) * 3 + 1],
            pos[size_t(vi) * 3 + 2]));
        if (first)
        {
          batchBounds = PrepareSceneData::ModelBounds{w.x(), w.y(), w.z(), w.x(), w.y(), w.z()};
          first = false;
        }
        else
        {
          batchBounds.minX = std::min(batchBounds.minX, w.x());
          batchBounds.minY = std::min(batchBounds.minY, w.y());
          batchBounds.minZ = std::min(batchBounds.minZ, w.z());
          batchBounds.maxX = std::max(batchBounds.maxX, w.x());
          batchBounds.maxY = std::max(batchBounds.maxY, w.y());
          batchBounds.maxZ = std::max(batchBounds.maxZ, w.z());
        }
      }
      if (first)
        continue;
    }

    auto it = result.find(batch.sourceObjectIndex);
    if (it == result.end())
    {
      result.insert(batch.sourceObjectIndex, batchBounds);
    }
    else
    {
      it.value().minX = std::min(it.value().minX, batchBounds.minX);
      it.value().minY = std::min(it.value().minY, batchBounds.minY);
      it.value().minZ = std::min(it.value().minZ, batchBounds.minZ);
      it.value().maxX = std::max(it.value().maxX, batchBounds.maxX);
      it.value().maxY = std::max(it.value().maxY, batchBounds.maxY);
      it.value().maxZ = std::max(it.value().maxZ, batchBounds.maxZ);
    }
  }
  return result;
}

// S3: the shared whole-plate fit-hint formula (center + bounding-sphere
// radius, 10mm floor) -- identical numbers to the trailer-derived path in
// refreshMeshCacheAndFitHint, expressed over a bounds struct.
inline QVector4D fitHintFromBounds(const PrepareSceneData::ModelBounds &bounds)
{
  const float cx = (bounds.minX + bounds.maxX) * 0.5f;
  const float cy = (bounds.minY + bounds.maxY) * 0.5f;
  const float cz = (bounds.minZ + bounds.maxZ) * 0.5f;
  const float dx = bounds.maxX - bounds.minX;
  const float dy = bounds.maxY - bounds.minY;
  const float dz = bounds.maxZ - bounds.minZ;
  const float radius = std::sqrt(dx * dx + dy * dy + dz * dz) * 0.5f;
  return QVector4D(cx, cy, cz, std::max(radius, 10.f));
}
} // namespace OWzx::EditorInternal

namespace OWzx::EditorInternal
{
inline int primarySelectedSourceIndex(const EditorViewModel *vm)
{
  // Use single object selection for manipulation; fall back to primary
  if (!vm)
    return -1;
  if (vm->selectedObjectCount() == 1)
    return vm->selectedSourceObjectIndex();
  return -1; // Multi-select: no numeric editing
}

// ── S4 (audit 2026-10-10 ch.4): the shared pick/render transform chain ─────
// Every stage-2 hitTest entry (hollow / cut connector / flatten / measure /
// the four paint fills) used to re-assemble its own candidate worldTransform
// from the decomposed object accessors: GL-mapped translation
// (objectPosition) + slic3r-frame rotation/scale (objectRotation/objectScale
// via assemble_transform), no volume matrix, no plate shift. That frame-mixed
// transform diverges from the rendered frame exactly when the instance is
// rotated -- the "90° ghost": stage-2 hits land on geometry the render never
// drew, so measure/paint/hollow/flatten facetIdx + worldPosition miss. The
// chain below instead consumes the S3 per-batch render channel
// (ProjectService::meshBatchInstanceTransforms -- the very matrices the
// renderer submits) corrected by AXES-ROT for the raw-ITS input (see
// SceneRaycaster.h SceneTransforms), so pick and render cannot disagree.
struct VolumeRaycastResult
{
  OWzx::SceneRaycasterHit hit{};
  // Winning volume's full chain (identity when !hasHit).
  Slic3r::Transform3d worldTransform = Slic3r::Transform3d::Identity();
  bool hasHit = false;
};

// Snapshot of the S3 render channel + its batch identities (index-aligned:
// channel[i] belongs to (objects[i], volumes[i])). Read live every call so
// transform edits are visible on the next pick without any refresh -- the
// same freshness contract the renderer's synchronize() path has.
struct VolumeChainSource
{
  QList<QMatrix4x4> channel;
  QList<int> objects;
  QList<int> volumes;
  QList<int> instances;
  QList<int> volumeTypes;
  bool valid = false;
};

inline VolumeChainSource loadVolumeChainSource(ProjectService *service,
                                               bool matchInstance = false,
                                               const EditorViewModel *editor = nullptr)
{
  VolumeChainSource src;
  if (!service)
    return src;
  if (editor && editor->activeCanvasType() == 2) {
    const auto *store = editor->sceneRenderStore();
    const auto snapshot = store ? store->sceneSnapshot() : nullptr;
    if (!snapshot)
      return src;
    for (const auto &batch : snapshot->batches) {
      src.channel.append(batch.worldTransform);
      src.objects.append(batch.sourceObjectIndex);
      src.volumes.append(batch.volumeIndex);
      src.instances.append(batch.instanceIndex);
      src.volumeTypes.append(batch.volumeType);
    }
    src.valid = true;
    return src;
  }
  auto tables = service->meshBatchRenderTables();
  src.channel = std::move(tables.instanceTransforms);
  src.objects = std::move(tables.sourceObjectIndices);
  src.volumes = std::move(tables.volumeIndices);
  if (matchInstance) {
    src.instances = std::move(tables.instanceIndices);
    src.volumeTypes = std::move(tables.volumeTypes);
  }
  src.valid = (src.channel.size() == src.objects.size())
              && (src.channel.size() == src.volumes.size());
  return src;
}

// Full chain for one volume: the first render batch of (object, volume)
// (first match = first instance, the same instance-0 convention
// objectPosition() has always used). Returns identity when the volume has no
// render batch (not renderable / blob not produced) -- unrendered geometry is
// not pickable and not liftable.
inline int volumeChainBatch(const VolumeChainSource &src, int objectIndex,
                            int volumeIndex, int instanceIndex)
{
  if (!src.valid)
    return -1;
  for (int b = 0; b < src.objects.size(); ++b) {
    if (src.objects.at(b) == objectIndex && src.volumes.at(b) == volumeIndex &&
        (instanceIndex < 0 || (src.instances.value(b, -1) == instanceIndex && src.volumeTypes.value(b) == 0)))
      return b;
  }
  return -1;
}

inline Slic3r::Transform3d volumeChainFor(const VolumeChainSource &src,
                                          int objectIndex, int volumeIndex,
                                          int instanceIndex = -1)
{
  const int batch = volumeChainBatch(src, objectIndex, volumeIndex, instanceIndex);
  return batch >= 0 ? OWzx::volumeWorldTransform(src.channel.at(batch))
                    : Slic3r::Transform3d::Identity();
}

inline bool volumeChainResolves(const VolumeChainSource &src,
                                int objectIndex, int volumeIndex,
                                int instanceIndex = -1)
{
  return volumeChainBatch(src, objectIndex, volumeIndex, instanceIndex) >= 0;
}

inline Slic3r::Transform3d rawVolumeChainFor(const ProjectService &service,
                                            const VolumeChainSource &src,
                                            int objectIndex, int volumeIndex,
                                            int instanceIndex)
{
  // The scene chunk already contains the volume transform. Paint selectors
  // and the raycaster consume the raw instance-independent triangle mesh.
  const auto matrix = service.volumeLocalMatrix(objectIndex, volumeIndex);
  const Eigen::Map<const Eigen::Matrix4d> volumeMatrix(matrix.data());
  return volumeChainFor(src, objectIndex, volumeIndex, instanceIndex)
         * Slic3r::Transform3d(volumeMatrix);
}

// The single stage-2 pick entry: lazily constructs the shared SceneRaycaster
// (one ITS-source lambda instead of one per call site) and hitTests the
// picked object's renderable volumes through the shared chain. Set
// onlyVolumeIndex >= 0 to narrow to one volume (paintAtFacet's concrete
// (obj, vol) form); candidateObjectIndex defaults to pickedSourceIndex and
// is what the hit reports back (paintAtFacet passes the QML-supplied obj).
inline VolumeRaycastResult raycastObjectVolumes(
    ProjectService *service,
    std::unique_ptr<OWzx::SceneRaycaster> &raycaster,
    int pickedSourceIndex,
    const QVector3D &rayOrigin, const QVector3D &rayDir,
    int candidateObjectIndex = -1, int onlyVolumeIndex = -1,
    const OWzx::PaintClippingState *clipping = nullptr, int instanceIndex = -1,
    const EditorViewModel *editor = nullptr)
{
  VolumeRaycastResult out;
  if (!service || pickedSourceIndex < 0)
    return out;

  if (!raycaster) {
    raycaster = std::make_unique<OWzx::SceneRaycaster>(
        [svc = service](int objIdx, int volIdx)
            -> std::shared_ptr<const indexed_triangle_set> {
          return svc ? svc->volumeMeshIts(objIdx, volIdx) : nullptr;
        });
  }

  const VolumeChainSource chain = loadVolumeChainSource(service, instanceIndex >= 0, editor);
  const int reportObjectIndex =
      (candidateObjectIndex >= 0) ? candidateObjectIndex : pickedSourceIndex;

  const auto pickTransform = [&](int volumeIndex) {
    return instanceIndex >= 0
        ? rawVolumeChainFor(*service, chain, pickedSourceIndex, volumeIndex, instanceIndex)
        : volumeChainFor(chain, pickedSourceIndex, volumeIndex);
  };

  std::vector<OWzx::SceneRaycasterCandidate> candidates;
  const int volumeCount = service->objectVolumeCount(pickedSourceIndex);
  if (onlyVolumeIndex >= 0) {
    // Same unrendered-volume skip as the enumerate path: an identity chain
    // would raycast raw mesh coordinates (the ghost class).
    if (!volumeChainResolves(chain, pickedSourceIndex, onlyVolumeIndex, instanceIndex))
      return out;
    OWzx::SceneRaycasterCandidate cand;
    cand.objectIndex = reportObjectIndex;
    cand.volumeIndex = onlyVolumeIndex;
    cand.worldTransform = pickTransform(onlyVolumeIndex);
    candidates.push_back(cand);
  } else {
    candidates.reserve(std::max(1, volumeCount));
    for (int v = 0; v < std::max(1, volumeCount); ++v) {
      // Volumes without a render batch are not in the rendered frame -- the
      // identity chain would raycast them at raw mesh coordinates, exactly
      // the ghost class this migration removes. Skip them.
      if (!volumeChainResolves(chain, pickedSourceIndex, v, instanceIndex))
        continue;
      OWzx::SceneRaycasterCandidate cand;
      cand.objectIndex = reportObjectIndex;
      cand.volumeIndex = v;
      cand.worldTransform = pickTransform(v);
      candidates.push_back(cand);
    }
  }
  if (candidates.empty())
    return out;

  const Slic3r::Vec3d origin(double(rayOrigin.x()), double(rayOrigin.y()),
                             double(rayOrigin.z()));
  const Slic3r::Vec3d dir(double(rayDir.x()), double(rayDir.y()),
                          double(rayDir.z()));
  // PAINT-ALT-WHEEL-CLIP: when a clipping state is supplied, hand its world
  // predicate to the shared pick so clipped near hits are dropped before the
  // closest-hit reduction (upstream unproject_on_mesh + update_raycast_cache).
  OWzx::SceneRaycaster::HitRejectFn reject;
  if (clipping != nullptr && clipping->active) {
    reject = [clipping](const Slic3r::Vec3d &worldPos) {
      return clipping->clipsWorldPoint(worldPos);
    };
  }
  out.hit = raycaster->hitTest(origin, dir, candidates, reject);
  out.hasHit = out.hit.hit;
  if (out.hasHit) {
    // The winning volume's chain, for the consumers that lift mesh-local
    // results (normals, markers, clipping planes) with the same math.
    const auto chosen = std::find_if(candidates.begin(), candidates.end(),
        [&out](const auto &candidate) { return candidate.volumeIndex == out.hit.volumeIndex; });
    if (chosen != candidates.end())
      out.worldTransform = chosen->worldTransform;
  }
  return out;
}


// ── Plate filament-map undo carrier (multi-nozzle batch A/B) ────────────────
// One plate's per-filament map snapshot: the apply lambda restores the lists
// verbatim through the ProjectService setters (the storage is the plate's
// DynamicPrintConfig, so the restore is exact); mirrors the FilamentSlotCommand
// first-redo pattern (EditorObjectActions.cpp:1358). Shared by
// EditorPlateCoordinator.cpp (batch A setters + auto-assign) and
// EditorMultiNozzleSurface.cpp (the batch B per-slot extruder write).
class PlateFilamentMapCommand final : public QUndoCommand
{
 public:
  PlateFilamentMapCommand(const QString &text, std::function<void(bool)> apply)
      : QUndoCommand(text), m_apply(std::move(apply))
  {
  }
  void undo() override { m_apply(false); }
  void redo() override
  {
    if (m_firstRedo)
      m_firstRedo = false;
    else
      m_apply(true);
  }

 private:
  std::function<void(bool)> m_apply;
  bool m_firstRedo = true;
};

// ── Size-dialog value conversion (primitive size flow, 5.2 batch 2) ────────
// QVariantList <-> double-vector bridges shared by the EditorViewModel
// slices; non-numeric or non-finite entries map to 0 and let the mesh
// builder fall back to the built-in defaults.
inline std::vector<double> variantListToSizes(const QVariantList &values)
{
  std::vector<double> out;
  out.reserve(size_t(values.size()));
  for (const QVariant &v : values)
    out.push_back(v.toDouble());
  return out;
}

inline QVariantList sizesToVariantList(const std::vector<double> &values)
{
  QVariantList out;
  out.reserve(qsizetype(values.size()));
  for (double v : values)
    out.append(v);
  return out;
}

} // namespace OWzx::EditorInternal
