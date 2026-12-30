#include "SceneRenderStore.h"
#include "MeshLodBuilder.h"

#include "PickingPrimitives.h"
#include "PickingRaycaster.h"
#include "core/services/PreviewRenderPackage.h"

#include <QMutexLocker>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace OWzx
{

struct PreviewViewState::ToolPalette
{
  QStringList colors;
  QMap<int, bool> visibility;
  ToolColors rgba;

  ToolPalette(const QStringList &configured, const QMap<int, bool> &visible)
      : colors(configured), visibility(visible)
  {
    for (int id = 0; id < kToolCount; ++id)
    {
      const auto c = PreviewStyle::effectiveExtruderColor(id, configured);
      rgba[size_t(id)] = {c.r, c.g, c.b, visible.value(id, true) ? 1.f : 0.f};
    }
  }
};

void PreviewViewState::configureTools(const QStringList &colors, const QMap<int, bool> &visibility)
{
  // Both input containers are implicitly shared across slider changes.
  if (colors.isEmpty() && visibility.isEmpty())
    tools_.reset();
  else if (!tools_ || tools_->colors != colors || tools_->visibility != visibility)
    tools_ = std::make_shared<const ToolPalette>(colors, visibility);
}

const PreviewViewState::ToolColors &PreviewViewState::toolColors() const
{
  static const ToolPalette defaults({}, {});
  return tools_ ? tools_->rgba : defaults.rgba;
}

PrepareSceneData::ModelBounds SceneSnapshot::transformBounds(
    const PrepareSceneData::ModelBounds &localBounds,
    const QMatrix4x4 &worldMatrix)
{
  PrepareSceneData::ModelBounds world{};
  for (int corner = 0; corner < 8; ++corner) {
    const QVector3D pt = worldMatrix.map(QVector3D(
        (corner & 1) ? localBounds.maxX : localBounds.minX,
        (corner & 2) ? localBounds.maxY : localBounds.minY,
        (corner & 4) ? localBounds.maxZ : localBounds.minZ));
    if (corner == 0) {
      world = PrepareSceneData::ModelBounds{
          pt.x(), pt.y(), pt.z(), pt.x(), pt.y(), pt.z()};
    } else {
      world.minX = std::min(world.minX, pt.x());
      world.minY = std::min(world.minY, pt.y());
      world.minZ = std::min(world.minZ, pt.z());
      world.maxX = std::max(world.maxX, pt.x());
      world.maxY = std::max(world.maxY, pt.y());
      world.maxZ = std::max(world.maxZ, pt.z());
    }
  }
  return world;
}

QList<QMatrix4x4> SceneSnapshot::extractWorldTransforms() const
{
  QList<QMatrix4x4> result;
  result.reserve(batches.size());
  for (const SceneBatchSnapshot &batch : batches)
    result.append(batch.worldTransform);
  return result;
}

static bool acceptsPickBatch(const SceneSnapshot &scene, const SceneBatchSnapshot &batch,
                             const QList<int> &activeSources, bool filterSources, int preparePlate)
{
  if (preparePlate >= 0 && scene.instancePlates) {
    const int owner = scene.instancePlates->value({batch.sourceObjectIndex, batch.instanceIndex}, -1);
    return owner < 0 || owner == preparePlate;
  }
  return !filterSources || activeSources.contains(batch.sourceObjectIndex);
}

QList<PrepareSceneData::ModelBatch> SceneSnapshot::toMetadataBatches(
    const QList<int> &activeSourceObjectIndices,
    bool filterByActiveSources,
    int preparePlate) const
{
  QList<PrepareSceneData::ModelBatch> result;
  result.reserve(batches.size());
  for (const SceneBatchSnapshot &batch : batches) {
    if (!acceptsPickBatch(*this, batch, activeSourceObjectIndices, filterByActiveSources, preparePlate))
      continue;
    PrepareSceneData::ModelBatch meta;
    meta.renderObjectId = batch.renderObjectId;
    meta.sourceObjectIndex = batch.sourceObjectIndex;
    meta.volumeIndex = batch.volumeIndex;
    meta.instanceIndex = batch.instanceIndex;
    meta.vertexCount = batch.chunk ? batch.chunk->vertexCount() : 0;
    meta.indexCount = batch.chunk ? batch.chunk->indexCount() : 0;
    meta.bounds = batch.worldBounds;
    meta.volumeType = batch.volumeType;
    meta.extruderId = batch.extruderId;
    meta.blobIndex = batch.blobIndex;
    result.append(meta);
  }
  return result;
}

ObjectPicking::Hit SceneSnapshot::pick(
    const QVector3D &rayOrigin,
    const QVector3D &rayDirection,
    const QList<int> &activeSourceObjectIndices,
    bool filterByActiveSources,
    bool allowAabbFallback,
    int preparePlate) const
{
  if (batches.isEmpty())
    return {};
  if (!PickingPrimitives::isFiniteVec(rayOrigin)
      || !PickingPrimitives::isFiniteVec(rayDirection)
      || rayDirection.lengthSquared() <= 1e-12f)
    return {};

  const QVector3D worldDir = rayDirection.normalized();

  // Coarse world-AABB prefilter sorted front-to-back so the nearest hit prunes
  // farther batches early.
  struct Candidate
  {
    int batchIndex = -1;
    float boxT = 0.0f;
  };
  QList<Candidate> candidates;
  candidates.reserve(batches.size());
  for (int i = 0; i < batches.size(); ++i) {
    const SceneBatchSnapshot &batch = batches.at(i);
    if (!batch.chunk || batch.chunk->isEmpty())
      continue;
    if (batch.sourceObjectIndex < 0 || batch.volumeIndex < 0 || batch.instanceIndex < 0)
      continue;
    if (!acceptsPickBatch(*this, batch, activeSourceObjectIndices, filterByActiveSources, preparePlate))
      continue;
    float boxT = 0.0f;
    if (!PickingPrimitives::rayAABB(rayOrigin, worldDir, batch.worldBounds, boxT))
      continue;
    candidates.append(Candidate{i, boxT});
  }
  if (candidates.isEmpty())
    return {};

  std::sort(candidates.begin(), candidates.end(),
            [](const Candidate &lhs, const Candidate &rhs) {
              return lhs.boxT < rhs.boxT;
            });

  float bestWorldT = std::numeric_limits<float>::max();
  ObjectPicking::Hit bestHit;

  for (const Candidate &cand : candidates) {
    if (cand.boxT > bestWorldT)
      break;
    const SceneBatchSnapshot &batch = batches.at(cand.batchIndex);
    if (allowAabbFallback && !batch.chunk->hasBuiltRaycaster()) {
      MeshChunk::prewarmRaycasterAsync(batch.chunk);
      const float approxWorldT = std::max(cand.boxT, 1e-4f);
      if (std::isfinite(approxWorldT) && approxWorldT < bestWorldT) {
        bestWorldT = approxWorldT;
        bestHit.sourceObjectIndex = batch.sourceObjectIndex;
        bestHit.volumeIndex = batch.volumeIndex;
        bestHit.instanceIndex = batch.instanceIndex;
        bestHit.distance = approxWorldT;
        bestHit.normal = {};
        bestHit.position = rayOrigin + worldDir * approxWorldT;
      }
      continue;
    }

    bool invertible = false;
    const QMatrix4x4 invWorld = batch.worldTransform.inverted(&invertible);
    if (!invertible)
      continue;

    const QVector3D localOrigin = invWorld.map(rayOrigin);
    const QVector3D localDirRaw = invWorld.mapVector(worldDir);
    const float localDirLen = localDirRaw.length();
    if (!(localDirLen > 1e-8f) || !std::isfinite(localDirLen))
      continue;

    const QVector3D localDir = localDirRaw / localDirLen;
    const float maxLocalT = (bestWorldT < std::numeric_limits<float>::max() * 0.5f)
        ? (bestWorldT * localDirLen)
        : std::numeric_limits<float>::max();

    const PickingRaycaster *bvh = batch.chunk->localRaycaster();
    if (!bvh || !bvh->isValid())
      continue;

    float localHitT = 0.0f;
    QVector3D localNormal;
    if (!bvh->pickPositions(localOrigin, localDir,
                            batch.chunk->positions, batch.chunk->indices,
                            maxLocalT, localHitT, &localNormal))
      continue;

    const float worldT = localHitT / localDirLen;
    if (worldT >= 1e-4f && std::isfinite(worldT) && worldT < bestWorldT) {
      bestWorldT = worldT;
      bestHit.sourceObjectIndex = batch.sourceObjectIndex;
      bestHit.volumeIndex = batch.volumeIndex;
      bestHit.instanceIndex = batch.instanceIndex;
      bestHit.distance = worldT;
      bestHit.position = rayOrigin + worldDir * worldT;
      // Normals use the inverse transpose, including for nonuniform scale.
      auto worldNormal = invWorld.transposed().mapVector(localNormal).normalized();
      if (QVector3D::dotProduct(worldNormal, worldDir) > 0.f)
        worldNormal = -worldNormal;
      bestHit.normal = worldNormal;
    }
  }

  return bestHit;
}

SceneRenderStore::SceneRenderStore(QObject *parent)
    : QObject(parent)
{
}

std::shared_ptr<const SceneSnapshot> SceneRenderStore::sceneSnapshot() const
{
  QMutexLocker lock(&mutex_);
  return sceneSnapshot_;
}

std::shared_ptr<const PaintOverlay> SceneRenderStore::paintOverlay() const
{
  QMutexLocker lock(&mutex_);
  return paintOverlay_;
}

void SceneRenderStore::publishPaintOverlay(std::shared_ptr<const PaintOverlay> overlay)
{
  {
    QMutexLocker lock(&mutex_);
    if (paintOverlay_ == overlay)
      return;
    paintOverlay_.swap(overlay);
  }
  emit paintOverlayChanged();
}

quint64 SceneRenderStore::sceneRevision() const
{
  QMutexLocker lock(&mutex_);
  return sceneSnapshot_ ? sceneSnapshot_->revision : 0;
}

quint64 SceneRenderStore::sceneTopologyRevision() const
{
  QMutexLocker lock(&mutex_);
  return sceneSnapshot_ ? sceneSnapshot_->topologyRevision : 0;
}

quint64 SceneRenderStore::sceneTransformRevision() const
{
  QMutexLocker lock(&mutex_);
  return sceneSnapshot_ ? sceneSnapshot_->transformRevision : 0;
}

void SceneRenderStore::publishSceneSnapshot(std::shared_ptr<SceneSnapshot> snapshot)
{
  quint64 rev = 0;
  quint64 topoRev = 0;
  quint64 xformRev = 0;
  std::shared_ptr<const SceneSnapshot> published;
  {
    QMutexLocker lock(&mutex_);
    if (!snapshot)
      snapshot = std::make_shared<SceneSnapshot>();
    rev = ++nextSceneRevision_;
    topoRev = ++nextTopologyRevision_;
    xformRev = ++nextTransformRevision_;
    snapshot->revision = rev;
    snapshot->topologyRevision = topoRev;
    snapshot->transformRevision = xformRev;
    sceneSnapshot_ = std::move(snapshot);
    published = sceneSnapshot_;
  }
  if (published) {
    for (const SceneBatchSnapshot &batch : published->batches) {
      if (!batch.chunk)
        continue;
      if (batch.chunk->indexCount() >= 30000)
        MeshChunk::prewarmRaycasterAsync(batch.chunk);
      if (size_t(batch.chunk->indexCount()) >= kInteractiveLodMinIndexCount)
        MeshChunk::prewarmLod1Async(batch.chunk);
    }
  }
  emit sceneSnapshotChanged(rev, topoRev, xformRev);
}

bool SceneRenderStore::updateSceneTransforms(const QList<QMatrix4x4> &worldTransforms)
{
  quint64 rev = 0;
  quint64 topoRev = 0;
  quint64 xformRev = 0;
  {
    QMutexLocker lock(&mutex_);
    if (!sceneSnapshot_ || sceneSnapshot_->batches.size() != worldTransforms.size())
      return false;

    bool anyChanged = false;
    for (int i = 0; i < worldTransforms.size(); ++i) {
      if (sceneSnapshot_->batches.at(i).worldTransform != worldTransforms.at(i)) {
        anyChanged = true;
        break;
      }
    }
    if (!anyChanged)
      return false;

    auto next = std::make_shared<SceneSnapshot>(*sceneSnapshot_);
    bool hasWorld = false;
    PrepareSceneData::ModelBounds unionBounds{};
    for (int i = 0; i < next->batches.size(); ++i) {
      SceneBatchSnapshot &batch = next->batches[i];
      batch.worldTransform = worldTransforms.at(i);
      if (batch.chunk && !batch.chunk->isEmpty()) {
        batch.worldBounds = SceneSnapshot::transformBounds(
            batch.chunk->localBounds, batch.worldTransform);
        if (!hasWorld) {
          unionBounds = batch.worldBounds;
          hasWorld = true;
        } else {
          unionBounds.minX = std::min(unionBounds.minX, batch.worldBounds.minX);
          unionBounds.minY = std::min(unionBounds.minY, batch.worldBounds.minY);
          unionBounds.minZ = std::min(unionBounds.minZ, batch.worldBounds.minZ);
          unionBounds.maxX = std::max(unionBounds.maxX, batch.worldBounds.maxX);
          unionBounds.maxY = std::max(unionBounds.maxY, batch.worldBounds.maxY);
          unionBounds.maxZ = std::max(unionBounds.maxZ, batch.worldBounds.maxZ);
        }
      }
    }
    next->worldBounds = unionBounds;
    next->hasWorldBounds = hasWorld;
    rev = ++nextSceneRevision_;
    topoRev = sceneSnapshot_->topologyRevision;
    xformRev = ++nextTransformRevision_;
    next->revision = rev;
    next->topologyRevision = topoRev;
    next->transformRevision = xformRev;
    sceneSnapshot_ = std::move(next);
  }
  emit sceneSnapshotChanged(rev, topoRev, xformRev);
  return true;
}

bool SceneRenderStore::updateInstancePlates(SceneSnapshot::InstancePlates plates)
{
  std::shared_ptr<SceneSnapshot> next;
  {
    QMutexLocker lock(&mutex_);
    if (!sceneSnapshot_ || sceneSnapshot_->isEmpty() || sceneSnapshot_->instancePlates == plates)
      return false;
    next = std::make_shared<SceneSnapshot>(*sceneSnapshot_);
    next->instancePlates = std::move(plates);
    next->revision = ++nextSceneRevision_;
    sceneSnapshot_ = next;
  }
  emit sceneSnapshotChanged(next->revision, next->topologyRevision, next->transformRevision);
  return true;
}

void SceneRenderStore::clearSceneSnapshot()
{
  quint64 rev = 0;
  quint64 topoRev = 0;
  quint64 xformRev = 0;
  {
    QMutexLocker lock(&mutex_);
    if (!sceneSnapshot_ || sceneSnapshot_->batches.isEmpty()) {
      if (sceneSnapshot_)
        return;
    }
    auto emptySnap = std::make_shared<SceneSnapshot>();
    rev = ++nextSceneRevision_;
    topoRev = ++nextTopologyRevision_;
    xformRev = ++nextTransformRevision_;
    emptySnap->revision = rev;
    emptySnap->topologyRevision = topoRev;
    emptySnap->transformRevision = xformRev;
    sceneSnapshot_ = std::move(emptySnap);
  }
  emit sceneSnapshotChanged(rev, topoRev, xformRev);
}

std::shared_ptr<const PreviewPayloadSnapshot> SceneRenderStore::previewSnapshot() const
{
  QMutexLocker lock(&mutex_);
  return previewSnapshot_;
}

quint64 SceneRenderStore::previewRevision() const
{
  QMutexLocker lock(&mutex_);
  return previewSnapshot_ ? previewSnapshot_->revision : 0;
}

bool PreviewPayloadSnapshot::isEmpty() const
{
  return (!package || package->segments.empty()) && packedGcv1Data.isEmpty();
}

void SceneRenderStore::publishPreviewSnapshot(
    std::shared_ptr<const PreviewRenderPackage> package,
    const QByteArray &packedGcv1Data)
{
  quint64 rev = 0;
  {
    QMutexLocker lock(&mutex_);
    auto next = std::make_shared<PreviewPayloadSnapshot>();
    rev = ++nextPreviewRevision_;
    next->revision = rev;
    next->geometryRevision = ++nextPreviewGeometryRevision_;
    next->package = std::move(package);
    next->packedGcv1Data = packedGcv1Data;
    previewSnapshot_ = std::move(next);
  }
  emit previewSnapshotChanged(rev);
}

void SceneRenderStore::publishPreviewSnapshot(
    std::shared_ptr<const PreviewRenderPackage> package,
    const PreviewViewState &viewState,
    const QByteArray &packedGcv1Data)
{
  quint64 rev = 0;
  {
    QMutexLocker lock(&mutex_);
    auto next = std::make_shared<PreviewPayloadSnapshot>();
    rev = ++nextPreviewRevision_;
    next->revision = rev;
    next->geometryRevision = ++nextPreviewGeometryRevision_;
    next->package = std::move(package);
    next->viewState = viewState;
    next->packedGcv1Data = packedGcv1Data;
    previewSnapshot_ = std::move(next);
  }
  emit previewSnapshotChanged(rev);
}

void SceneRenderStore::updatePreviewViewState(const PreviewViewState &viewState)
{
  quint64 rev = 0;
  {
    QMutexLocker lock(&mutex_);
    if (!previewSnapshot_ || !previewSnapshot_->package)
      return;
    auto next = std::make_shared<PreviewPayloadSnapshot>();
    rev = ++nextPreviewRevision_;
    next->revision = rev;
    next->geometryRevision = previewSnapshot_->geometryRevision;
    next->package = previewSnapshot_->package;
    next->viewState = viewState;
    next->packedGcv1Data = previewSnapshot_->packedGcv1Data;
    previewSnapshot_ = std::move(next);
  }
  emit previewSnapshotChanged(rev);
}

void SceneRenderStore::clearPreviewSnapshot()
{
  quint64 rev = 0;
  {
    QMutexLocker lock(&mutex_);
    if (!previewSnapshot_ || previewSnapshot_->isEmpty())
      return;
    auto emptySnap = std::make_shared<PreviewPayloadSnapshot>();
    rev = ++nextPreviewRevision_;
    emptySnap->revision = rev;
    emptySnap->geometryRevision = ++nextPreviewGeometryRevision_;
    previewSnapshot_ = std::move(emptySnap);
  }
  emit previewSnapshotChanged(rev);
}

} // namespace OWzx
