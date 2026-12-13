#pragma once

#include <QByteArray>
#include <QList>
#include <QMatrix4x4>
#include <QMutex>
#include <QObject>
#include <QVector3D>
#include <QtGlobal>

#include "core/rendering/MeshBufferPool.h"
#include "core/rendering/ObjectPicking.h"
#include "core/rendering/PrepareSceneData.h"

#include <array>
#include <memory>

namespace OWzx
{

struct PreviewRenderPackage;

// Atomic per-batch render record inside an immutable SceneSnapshot.
// Holds a zero-copy reference to the shared volume-local MeshChunk plus the
// live instance->world transform and render-channel metadata so topology,
// metadata tables, and transforms can never drift out of sync across QML.
struct SceneBatchSnapshot final
{
  int renderObjectId = -1;
  int sourceObjectIndex = -1;
  int volumeIndex = -1;
  int instanceIndex = -1;
  int volumeType = 0;
  int extruderId = 0;
  bool printable = true;
  int blobIndex = -1;
  QMatrix4x4 worldTransform;
  PrepareSceneData::ModelBounds worldBounds;
  std::shared_ptr<const MeshChunk> chunk;
};

// Immutable snapshot of the 3D prepare/assemble/ghost scene published by
// EditorViewModel/ProjectService into SceneRenderStore and consumed in O(1)
// by RhiViewport, RhiViewportRenderer, and zero-copy picking.
struct SceneSnapshot final
{
  quint64 revision = 0;
  quint64 topologyRevision = 0;
  quint64 transformRevision = 0;
  QVector3D plateShift{0.0f, 0.0f, 0.0f};
  PrepareSceneData::ModelBounds worldBounds;
  bool hasWorldBounds = false;
  QList<SceneBatchSnapshot> batches;

  bool isEmpty() const { return batches.isEmpty(); }

  // Extracts the per-batch world transform vector aligned with batches.
  QList<QMatrix4x4> extractWorldTransforms() const;

  // Builds lightweight metadata-only ModelBatch entries (bounds + identities,
  // zero vertex/index storage). When filterByActiveSources is true, only
  // batches whose sourceObjectIndex appears in activeSourceObjectIndices are
  // included (an empty list yields zero batches, matching PrepareSceneData).
  QList<PrepareSceneData::ModelBatch> toMetadataBatches(
      const QList<int> &activeSourceObjectIndices = {},
      bool filterByActiveSources = false) const;

  // Zero-copy BVH ray pick directly against each batch's shared volume-local
  // MeshChunk BVH by transforming the world ray into volume-local space.
  // Reproduces ObjectPicking::pick nearest-hit semantics without expanding
  // vertices or rebuilding BVHs when objects move, rotate, scale, or mirror.
  // When allowAabbFallback is true (hover only), hits against chunks whose
  // BVH is still prewarming return the world-AABB entry hit instead of blocking
  // the GUI thread while triggering async BVH construction.
  ObjectPicking::Hit pick(
      const QVector3D &rayOrigin,
      const QVector3D &rayDirection,
      const QList<int> &activeSourceObjectIndices = {},
      bool filterByActiveSources = false,
      bool allowAabbFallback = false) const;

  // Helper: computes conservative world AABB from a local box and matrix.
  static PrepareSceneData::ModelBounds transformBounds(
      const PrepareSceneData::ModelBounds &localBounds,
      const QMatrix4x4 &worldMatrix);
};

// Lightweight view-state parameters for GPU-side toolpath coloring/filtering.
// Changing any of these bumps SceneRenderStore::previewRevision without touching
// geometryRevision or rebuilding GPU instance buffers.
struct PreviewViewState final
{
  int viewMode = 0; // PreviewVT_LineType
  float minValue = 0.0f;
  float maxValue = 1.0f;
  bool showTravelMoves = false;
  bool showRetractMoves = false;
  bool showUnretractMoves = false;
  bool showWipeMoves = false;
  bool showSeamMarks = true;
  bool showToolChanges = true;
  bool topLayerOnly = true;
  bool dimPreviousLayers = false;
  bool fullColor = true;
  int currentMove = -1;
  int currentTopLayer = -1;
  /// Total parsed move count (package moveCount) so the UBO packer can
  /// reproduce the renderer's isScrubbed gate (moveEnd < moveCount) without
  /// reaching into renderer-side staging.
  int moveCount = 0;
  /// Quiet/silent time mode (upstream ETimeMode::Silent): switches the
  /// layer-time dataset the shader colors with (ViewerImpl set_time_mode).
  bool stealthTime = false;
  quint32 extruderVisibilityMask = 0xFFFFFFFFu;
  std::array<std::array<float, 4>, 16> extruderColors{};
  /// ColorPrint (upstream EViewType::ColorPrint) band palette AFTER the
  /// extruder colors: one entry per ColorChange band resolved to rgb, so
  /// the shader can recolor by band id without a texture. The gray DUMMY
  /// band (pause/custom/option layers) is implicit (kColorPrintGrayId).
  std::array<std::array<float, 4>, 24> colorPrintBands{};
  int colorPrintBandBase = 0; // first band index that maps into colorPrintBands
  int colorPrintBandCount = 0; // total bands incl. extruder colors + gray
};

// Immutable preview payload snapshot published by PreviewViewModel into
// SceneRenderStore and consumed directly in C++ by viewports/renderers
// (breaking the multi-megabyte GCV1 QByteArray QML binding channel).
struct PreviewPayloadSnapshot final
{
  quint64 revision = 0;
  quint64 geometryRevision = 0;
  std::shared_ptr<const PreviewRenderPackage> package;
  PreviewViewState viewState;
  QByteArray packedGcv1Data;

  bool isEmpty() const;
};

// Shared C++ render data bus owned by BackendContext and passed as a single
// lightweight QObject* reference (renderStore) to viewports. All heavy mesh
// and G-code preview payloads flow through immutable shared_ptr snapshots
// with monotonic O(1) revision counters instead of QML QByteArray bindings.
class SceneRenderStore final : public QObject
{
  Q_OBJECT
public:
  explicit SceneRenderStore(QObject *parent = nullptr);
  ~SceneRenderStore() override = default;

  std::shared_ptr<const SceneSnapshot> sceneSnapshot() const;
  quint64 sceneRevision() const;
  quint64 sceneTopologyRevision() const;
  quint64 sceneTransformRevision() const;

  // Publishes a new topology snapshot (bumps revision, topologyRevision, and
  // transformRevision). Takes ownership of the mutable builder snapshot and
  // seals it as immutable shared_ptr<const SceneSnapshot>.
  void publishSceneSnapshot(std::shared_ptr<SceneSnapshot> snapshot);

  // Fast-path transform-only update: clones the lightweight batch metadata
  // vector while reusing every std::shared_ptr<const MeshChunk> and preserving
  // topologyRevision. No-op if transforms already match.
  bool updateSceneTransforms(const QList<QMatrix4x4> &worldTransforms);

  void clearSceneSnapshot();

  std::shared_ptr<const PreviewPayloadSnapshot> previewSnapshot() const;
  quint64 previewRevision() const;

  void publishPreviewSnapshot(
      std::shared_ptr<const PreviewRenderPackage> package,
      const QByteArray &packedGcv1Data);

  void publishPreviewSnapshot(
      std::shared_ptr<const PreviewRenderPackage> package,
      const PreviewViewState &viewState,
      const QByteArray &packedGcv1Data = {});

  // Zero-copy view-state update (mode/scrub/toggles): preserves geometryRevision
  // and immutable package while bumping revision so the renderer only updates its UBO.
  void updatePreviewViewState(const PreviewViewState &viewState);

  void clearPreviewSnapshot();

signals:
  void sceneSnapshotChanged(quint64 revision,
                            quint64 topologyRevision,
                            quint64 transformRevision);
  void previewSnapshotChanged(quint64 revision);

private:
  mutable QMutex mutex_;
  std::shared_ptr<const SceneSnapshot> sceneSnapshot_;
  std::shared_ptr<const PreviewPayloadSnapshot> previewSnapshot_;
  quint64 nextSceneRevision_ = 0;
  quint64 nextTopologyRevision_ = 0;
  quint64 nextTransformRevision_ = 0;
  quint64 nextPreviewRevision_ = 0;
  quint64 nextPreviewGeometryRevision_ = 0;
};

} // namespace OWzx
