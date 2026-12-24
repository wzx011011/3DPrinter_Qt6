#pragma once

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QMap>
#include <QMatrix4x4>
#include <QMutex>
#include <QObject>
#include <QStringList>
#include <QVector3D>
#include <QtGlobal>

#include "core/rendering/MeshBufferPool.h"
#include "core/rendering/ObjectPicking.h"
#include "core/rendering/PrepareSceneData.h"

#include <array>
#include <memory>
#include <optional>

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

  // Prepare owns a plate per (object, instance). An absent key in a published
  // layout is parked outside all beds. A scene without a layout uses the
  // source filter (e.g. standalone mesh previews).
  using InstancePlates = PrepareSceneData::InstancePlates;
  std::optional<InstancePlates> instancePlates;

  bool isEmpty() const { return batches.isEmpty(); }

  // Extracts the per-batch world transform vector aligned with batches.
  QList<QMatrix4x4> extractWorldTransforms() const;

  // Builds lightweight metadata-only ModelBatch entries (bounds + identities,
  // zero vertex/index storage). Prepare includes current and parked instances.
  // Preview keeps its strict active-source filter. Assembly sees all batches.
  QList<PrepareSceneData::ModelBatch> toMetadataBatches(
      const QList<int> &activeSourceObjectIndices = {},
      bool filterByActiveSources = false,
      int preparePlate = -1) const;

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
      bool allowAabbFallback = false,
      int preparePlate = -1) const;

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

  // GCodeProcessor::process_T accepts T0..T254. Project and paint slot
  // limits do not apply to external files. Alpha is the visibility flag
  // for this tool, independent of the color selected by a layer event.
  static constexpr int kToolCount = 255;
  using ToolColors = std::array<std::array<float, 4>, kToolCount>;
  void configureTools(const QStringList &colors, const QMap<int, bool> &visibility);
  const ToolColors &toolColors() const;

private:
  struct ToolPalette;
  std::shared_ptr<const ToolPalette> tools_;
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

// Indexed painted surfaces live in the same local GL frame as a MeshChunk.
// A range is shared across instances. Only matrices and color change on drag.
struct PaintOverlay final
{
  struct Range {
    int source, volume, state;
    quint32 firstIndex, indexCount;
  };
  int modeLabel = 0;
  quint64 topologyRevision = 0;
  QVector<QVector3D> positions;
  QVector<quint32> indices;
  QVector<Range> ranges;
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
  std::shared_ptr<const PaintOverlay> paintOverlay() const;
  void publishPaintOverlay(std::shared_ptr<const PaintOverlay> overlay);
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

  // Membership may change at drag end without a new mesh or transform.
  bool updateInstancePlates(SceneSnapshot::InstancePlates plates);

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
  void paintOverlayChanged();
  void previewSnapshotChanged(quint64 revision);

private:
  mutable QMutex mutex_;
  std::shared_ptr<const PaintOverlay> paintOverlay_;
  std::shared_ptr<const SceneSnapshot> sceneSnapshot_;
  std::shared_ptr<const PreviewPayloadSnapshot> previewSnapshot_;
  quint64 nextSceneRevision_ = 0;
  quint64 nextTopologyRevision_ = 0;
  quint64 nextTransformRevision_ = 0;
  quint64 nextPreviewRevision_ = 0;
  quint64 nextPreviewGeometryRevision_ = 0;
};

} // namespace OWzx
