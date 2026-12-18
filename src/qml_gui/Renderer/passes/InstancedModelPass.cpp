#include "../RhiViewportRenderer.h"
#include "../RhiViewport.h"
#include "core/rendering/SceneRenderStore.h"

#include <QMatrix4x4>
#include <QSet>
#include <QVector3D>
#include <QVector4D>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <utility>

namespace
{

struct FrustumPlane
{
  float a = 0.0f;
  float b = 0.0f;
  float c = 0.0f;
  float d = 0.0f;
};

bool extractFrustumPlanes(const QMatrix4x4 &mvp, std::array<FrustumPlane, 6> &outPlanes)
{
  const QVector4D r0 = mvp.row(0);
  const QVector4D r1 = mvp.row(1);
  const QVector4D r2 = mvp.row(2);
  const QVector4D r3 = mvp.row(3);

  const QVector4D raw[6] = {
      r3 + r0, // Left
      r3 - r0, // Right
      r3 + r1, // Bottom
      r3 - r1, // Top
      r3 + r2, // Near
      r3 - r2, // Far
  };

  for (int i = 0; i < 6; ++i) {
    const float len = std::sqrt(raw[i].x() * raw[i].x()
                                + raw[i].y() * raw[i].y()
                                + raw[i].z() * raw[i].z());
    if (!(len > 1e-8f) || !std::isfinite(len))
      return false;
    const float inv = 1.0f / len;
    outPlanes[size_t(i)] = {
        raw[i].x() * inv,
        raw[i].y() * inv,
        raw[i].z() * inv,
        raw[i].w() * inv,
    };
  }
  return true;
}

bool aabbInFrustum(const std::array<FrustumPlane, 6> &planes,
                   const PrepareSceneData::ModelBounds &b,
                   float padMm = 0.5f)
{
  for (const FrustumPlane &p : planes) {
    const float px = (p.a >= 0.0f) ? (b.maxX + padMm) : (b.minX - padMm);
    const float py = (p.b >= 0.0f) ? (b.maxY + padMm) : (b.minY - padMm);
    const float pz = (p.c >= 0.0f) ? (b.maxZ + padMm) : (b.minZ - padMm);
    if (p.a * px + p.b * py + p.c * pz + p.d < 0.0f)
      return false;
  }
  return true;
}

quint32 align4(quint32 bytes)
{
  return (bytes + 3u) & ~3u;
}

bool ensureDynamicInstanceBuffer(QRhi *rhi,
                                 std::unique_ptr<QRhiBuffer> &buffer,
                                 quint32 &capacityBytes,
                                 quint32 requiredBytes)
{
  if (!rhi)
    return false;
  if (requiredBytes == 0)
    return true;
  if (buffer && capacityBytes >= requiredBytes)
    return true;

  quint32 nextCap = qMax(quint32(256), capacityBytes);
  while (nextCap < requiredBytes)
    nextCap *= 2u;
  nextCap = align4(nextCap);

  buffer.reset(rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer, nextCap));
  if (!buffer || !buffer->create()) {
    buffer.reset();
    capacityBytes = 0;
    return false;
  }
  capacityBytes = nextCap;
  return true;
}

QRhiVertexInputLayout instancedModelVertexInputLayout(quint32 instanceStride)
{
  // Batch 4B: binding 0 carries the interleaved crease-aware vertex stream
  // {pos.xyz, normal.xyz} (24-byte stride) built by syncChunkGpuCache; the
  // flat thumbnail/shadow pipelines declare the same layout but leave the
  // normal attribute unread in their shaders (legal in every QRhi backend).
  QRhiVertexInputLayout inputLayout;
  inputLayout.setBindings({
      QRhiVertexInputBinding(6 * sizeof(float), QRhiVertexInputBinding::PerVertex),
      QRhiVertexInputBinding(instanceStride, QRhiVertexInputBinding::PerInstance),
  });
  inputLayout.setAttributes({
      QRhiVertexInputAttribute(0, 0, QRhiVertexInputAttribute::Float3, 0),
      QRhiVertexInputAttribute(0, 7, QRhiVertexInputAttribute::Float3, 3 * sizeof(float)),
      QRhiVertexInputAttribute(1, 1, QRhiVertexInputAttribute::Float4, 0),
      QRhiVertexInputAttribute(1, 2, QRhiVertexInputAttribute::Float4, 16),
      QRhiVertexInputAttribute(1, 3, QRhiVertexInputAttribute::Float4, 32),
      QRhiVertexInputAttribute(1, 4, QRhiVertexInputAttribute::Float4, 48),
      QRhiVertexInputAttribute(1, 5, QRhiVertexInputAttribute::Float4, 64),
      QRhiVertexInputAttribute(1, 6, QRhiVertexInputAttribute::Float4, 80),
  });
  return inputLayout;
}

// 5.2 batch 3: upstream MODEL_HIDDEN_COL (3DScene.cpp:199) -- hidden assemble
// volumes render as this near-invisible dark translucent color rather than
// being culled, so they stay pickable and the Show label stays reachable.
constexpr float kAssembleHiddenColor[4] = {0.0f, 0.0f, 0.0f, 0.3f};

void resolveBatchColor(const OWzx::SceneBatchSnapshot &snapBatch,
                       const QList<QVector4D> &extruderColors,
                       float &outR, float &outG, float &outB, float &outA)
{
  float r = 0.8f;
  float g = 0.8f;
  float b = 0.8f;
  float a = 1.0f;
  switch (snapBatch.volumeType) {
  case 1: r = 0.3f; g = 0.3f; b = 0.3f; a = 0.4f; break;
  case 2: r = 1.0f; g = 1.0f; b = 0.0f; a = 0.6f; break;
  case 3: r = 1.0f; g = 0.3f; b = 0.3f; a = 0.4f; break;
  case 4: r = 0.3f; g = 0.3f; b = 1.0f; a = 0.4f; break;
  default: {
    if (!extruderColors.isEmpty()) {
      int colorIndex = snapBatch.extruderId - 1;
      if (colorIndex < 0 || colorIndex >= extruderColors.size())
        colorIndex = 0;
      const QVector4D color = extruderColors.at(colorIndex);
      r = color.x();
      g = color.y();
      b = color.z();
      a = color.w() > 0.0f ? color.w() : 1.0f;
    }
    if (!snapBatch.printable) {
      r = 0.0f; g = 0.0f; b = 0.0f; a = 0.5f;
    }
    break;
  }
  }
  if (a < 0.1f) {
    r = 1.0f; g = 1.0f; b = 1.0f; a = 0.3f;
  } else if (r < 0.2f && g < 0.2f && b < 0.2f) {
    r = 0.2f; g = 0.2f; b = 0.2f;
  }
  outR = r;
  outG = g;
  outB = b;
  outA = a;
}

void resolveGhostColor(const OWzx::SceneBatchSnapshot &snapBatch,
                       const QList<QVector4D> &extruderColors,
                       float &outR, float &outG, float &outB, float &outA)
{
  // Batch 3A: upstream shells alpha (GCodeViewer::set_shell_transparency
  // default 0.15, GCodeViewer.hpp:396) instead of the flat 0.5 tint.
  constexpr float kGhostAlpha = 0.15f;
  float r = 0.8f;
  float g = 0.8f;
  float b = 0.8f;
  if (!extruderColors.isEmpty()) {
    int colorIndex = snapBatch.extruderId - 1;
    if (colorIndex < 0 || colorIndex >= extruderColors.size())
      colorIndex = 0;
    const QVector4D &color = extruderColors.at(colorIndex);
    r = color.x();
    g = color.y();
    b = color.z();
  }
  outR = r;
  outG = g;
  outB = b;
  outA = kGhostAlpha;
}

// Batch 4B: port of GLVolume::brighten_color (3DScene.cpp:242-290) — RGB ->
// HSL, lightness += 0.25, HSL -> RGB. Upstream applies exactly this to the
// base color of every selected volume (set_render_color, 3DScene.cpp:377-380),
// so the Qt instanced path brightens the resolved batch color with the same
// function rather than an ad-hoc multiply.
void brightenColorHsl(float &r, float &g, float &b, float multiplier)
{
  Q_UNUSED(multiplier); // upstream ignores the factor too (fixed +0.25 lightness)
  const float maxVal = std::max({r, g, b});
  const float minVal = std::min({r, g, b});
  float l = (maxVal + minVal) * 0.5f;
  float h = 0.0f;
  float s = 0.0f;
  if (maxVal != minVal) {
    const float delta = maxVal - minVal;
    s = l > 0.5f ? delta / (2.0f - maxVal - minVal) : delta / (maxVal + minVal);
    if (maxVal == r)
      h = (g - b) / delta + (g < b ? 6.0f : 0.0f);
    else if (maxVal == g)
      h = (b - r) / delta + 2.0f;
    else
      h = (r - g) / delta + 4.0f;
    h /= 6.0f;
  }
  l = std::min(l + 0.25f, 1.0f);
  const float q = l * (1.0f + s) - l * s;
  const float p = 2.0f * l - q;
  const auto hueToRgb = [p, q](float t) {
    if (t < 0.0f) t += 1.0f;
    if (t > 1.0f) t -= 1.0f;
    if (t < 1.0f / 6.0f) return p + (q - p) * 6.0f * t;
    if (t < 1.0f / 2.0f) return q;
    if (t < 2.0f / 3.0f) return p + (q - p) * (2.0f / 3.0f - t) * 6.0f;
    return p;
  };
  r = hueToRgb(h + 1.0f / 3.0f);
  g = hueToRgb(h);
  b = hueToRgb(h - 1.0f / 3.0f);
}

void computeAssembleTransforms(
    const OWzx::SceneSnapshot &snapshot,
    int canvasType,
    float explosionRatio,
    const QHash<int, QMatrix4x4> &assembleTransformBySource,
    const QHash<int, QVector3D> &assembleOffsetBySource,
    QVector<QMatrix4x4> &outMatrices)
{
  const int batchCount = int(snapshot.batches.size());
  outMatrices.resize(batchCount);
  const bool isAssemble = (canvasType == RhiViewport::CanvasAssembleView);
  const bool applyExplosion = isAssemble && !qFuzzyIsNull(explosionRatio - 1.0f);
  const bool applyAssemble = isAssemble
      && (!assembleTransformBySource.isEmpty() || !assembleOffsetBySource.isEmpty());

  QHash<int, PrepareSceneData::ModelBounds> objectBoundsBySource;
  if (applyExplosion) {
    objectBoundsBySource.reserve(batchCount * 2);
    for (const OWzx::SceneBatchSnapshot &b : snapshot.batches) {
      if (b.sourceObjectIndex < 0 || !b.chunk || b.chunk->isEmpty())
        continue;
      auto it = objectBoundsBySource.find(b.sourceObjectIndex);
      if (it == objectBoundsBySource.end()) {
        objectBoundsBySource.insert(b.sourceObjectIndex, b.worldBounds);
      } else {
        PrepareSceneData::ModelBounds &ub = it.value();
        ub.minX = std::min(ub.minX, b.worldBounds.minX);
        ub.minY = std::min(ub.minY, b.worldBounds.minY);
        ub.minZ = std::min(ub.minZ, b.worldBounds.minZ);
        ub.maxX = std::max(ub.maxX, b.worldBounds.maxX);
        ub.maxY = std::max(ub.maxY, b.worldBounds.maxY);
        ub.maxZ = std::max(ub.maxZ, b.worldBounds.maxZ);
      }
    }
  }

  const float t = explosionRatio - 1.0f;
  for (int i = 0; i < batchCount; ++i) {
    const OWzx::SceneBatchSnapshot &b = snapshot.batches.at(i);
    QMatrix4x4 mat = b.worldTransform;
    if (applyExplosion && b.sourceObjectIndex >= 0) {
      const auto obIt = objectBoundsBySource.constFind(b.sourceObjectIndex);
      if (obIt != objectBoundsBySource.constEnd()) {
        const PrepareSceneData::ModelBounds &ob = obIt.value();
        const float offX = ((b.worldBounds.minX + b.worldBounds.maxX) * 0.5f
                            - (ob.minX + ob.maxX) * 0.5f) * t;
        const float offY = ((b.worldBounds.minY + b.worldBounds.maxY) * 0.5f
                            - (ob.minY + ob.maxY) * 0.5f) * t;
        const float offZ = ((b.worldBounds.minZ + b.worldBounds.maxZ) * 0.5f
                            - (ob.minZ + ob.maxZ) * 0.5f) * t;
        if (!qFuzzyIsNull(offX) || !qFuzzyIsNull(offY) || !qFuzzyIsNull(offZ)) {
          QMatrix4x4 m;
          m.translate(offX, offY, offZ);
          mat = m * mat;
        }
      }
    }
    if (applyAssemble && b.sourceObjectIndex >= 0) {
      const auto tIt = assembleTransformBySource.constFind(b.sourceObjectIndex);
      if (tIt != assembleTransformBySource.constEnd()) {
        mat = tIt.value() * mat;
      } else {
        const auto oIt = assembleOffsetBySource.constFind(b.sourceObjectIndex);
        if (oIt != assembleOffsetBySource.constEnd()) {
          QMatrix4x4 m;
          m.translate(oIt.value());
          mat = m * mat;
        }
      }
    }
    outMatrices[i] = mat;
  }
}

void syncChunkGpuCache(
    QRhi *rhi,
    QRhiResourceUpdateBatch *updates,
    const OWzx::SceneSnapshot &snapshot,
    std::unordered_map<quint64, RhiViewportRenderer::ChunkGpuEntry> &cache)
{
  if (!rhi || !updates)
    return;

  QSet<quint64> liveChunkIds;
  liveChunkIds.reserve(snapshot.batches.size());
  for (const OWzx::SceneBatchSnapshot &b : snapshot.batches) {
    if (b.chunk && !b.chunk->isEmpty())
      liveChunkIds.insert(b.chunk->chunkId);
  }

  for (auto it = cache.begin(); it != cache.end();) {
    if (!liveChunkIds.contains(it->first))
      it = cache.erase(it);
    else
      ++it;
  }

  for (const OWzx::SceneBatchSnapshot &b : snapshot.batches) {
    if (!b.chunk || b.chunk->isEmpty())
      continue;
    const OWzx::MeshChunk &chunk = *b.chunk;
    auto it = cache.find(chunk.chunkId);
    if (it == cache.end()) {
      RhiViewportRenderer::ChunkGpuEntry entry;
      entry.watertight = chunk.watertight;

      // Batch 4B: interleave {pos.xyz, normal.xyz} once per chunk (24 B/vertex).
      // The chunk carries a parallel normal stream when the crease-aware
      // generator produced one; a legacy/empty stream uploads zero normals so
      // the fragment stage falls back to the derivative face normals.
      const quint32 vertexCount = quint32(chunk.vertexCount());
      const bool haveNormals = chunk.normals.size() >= size_t(vertexCount) * 3;
      std::vector<float> interleaved(size_t(vertexCount) * 6);
      for (quint32 v = 0; v < vertexCount; ++v) {
        interleaved[size_t(v) * 6 + 0] = chunk.positions[size_t(v) * 3 + 0];
        interleaved[size_t(v) * 6 + 1] = chunk.positions[size_t(v) * 3 + 1];
        interleaved[size_t(v) * 6 + 2] = chunk.positions[size_t(v) * 3 + 2];
        if (haveNormals) {
          interleaved[size_t(v) * 6 + 3] = chunk.normals[size_t(v) * 3 + 0];
          interleaved[size_t(v) * 6 + 4] = chunk.normals[size_t(v) * 3 + 1];
          interleaved[size_t(v) * 6 + 5] = chunk.normals[size_t(v) * 3 + 2];
        }
      }
      const quint32 posBytes = quint32(interleaved.size() * sizeof(float));
      const quint32 posAlloc = align4(posBytes);
      entry.posVb.reset(rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, posAlloc));
      if (!entry.posVb || !entry.posVb->create())
        continue;
      entry.posVbBytes = posAlloc;
      updates->uploadStaticBuffer(entry.posVb.get(), 0, posBytes, interleaved.data());

      const quint32 idxBytes = quint32(chunk.indices.size() * sizeof(quint32));
      const quint32 idxAlloc = align4(idxBytes);
      entry.lod0Ib.reset(rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::IndexBuffer, idxAlloc));
      if (!entry.lod0Ib || !entry.lod0Ib->create())
        continue;
      entry.lod0IbBytes = idxAlloc;
      entry.lod0IndexCount = quint32(chunk.indices.size());
      updates->uploadStaticBuffer(entry.lod0Ib.get(), 0, idxBytes, chunk.indices.data());

      it = cache.emplace(chunk.chunkId, std::move(entry)).first;
    }

    RhiViewportRenderer::ChunkGpuEntry &entry = it->second;
    if (!entry.lod1Ib && chunk.hasLod1()) {
      const std::vector<quint32> *lod1 = chunk.lod1Indices();
      if (lod1 && lod1->size() >= 3) {
        const quint32 lod1Bytes = quint32(lod1->size() * sizeof(quint32));
        const quint32 lod1Alloc = align4(lod1Bytes);
        entry.lod1Ib.reset(rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::IndexBuffer, lod1Alloc));
        if (entry.lod1Ib && entry.lod1Ib->create()) {
          entry.lod1IbBytes = lod1Alloc;
          entry.lod1IndexCount = quint32(lod1->size());
          updates->uploadStaticBuffer(entry.lod1Ib.get(), 0, lod1Bytes, lod1->data());
        } else {
          entry.lod1Ib.reset();
        }
      }
    }
  }
}

struct SortedModelCandidate
{
  quint64 chunkId = 0;
  bool useLod1 = false;
  bool backfaceCull = false;
  float sortKey = 0.0f;
  RhiViewportRenderer::ModelGpuInstance instance{};
};

void appendGroupedDraws(const QVector<SortedModelCandidate> &sorted,
                        QVector<RhiViewportRenderer::ModelGpuInstance> &outInstances,
                        QVector<RhiViewportRenderer::InstancedDrawGroup> &outGroups)
{
  outGroups.clear();
  for (int i = 0; i < sorted.size();) {
    const SortedModelCandidate &head = sorted.at(i);
    const quint32 firstInstance = quint32(outInstances.size());
    int j = i;
    while (j < sorted.size()) {
      const SortedModelCandidate &cur = sorted.at(j);
      if (cur.chunkId != head.chunkId
          || cur.useLod1 != head.useLod1
          || cur.backfaceCull != head.backfaceCull)
        break;
      outInstances.append(cur.instance);
      ++j;
    }
    RhiViewportRenderer::InstancedDrawGroup group;
    group.chunkId = head.chunkId;
    group.firstInstance = firstInstance;
    group.instanceCount = quint32(j - i);
    group.useLod1 = head.useLod1;
    group.backfaceCull = head.backfaceCull;
    outGroups.append(group);
    i = j;
  }
}

} // namespace

bool RhiViewportRenderer::instancedChunkPathActive() const
{
  return m_indexedPathArmed && m_sceneSnapshot && !m_sceneSnapshot->isEmpty();
}

void RhiViewportRenderer::releaseInstancedModelPipelines()
{
  m_modelInstancedCullPipeline.reset();
  m_modelInstancedNoCullPipeline.reset();
  m_modelInstancedBlendPipeline.reset();
  m_modelInstancedGhostPipeline.reset();
}

void RhiViewportRenderer::releaseInstancedModelResources()
{
  releaseInstancedModelPipelines();
  m_thumbnailInstancedPipeline.reset();
  m_shadowCasterInstancedPipeline.reset();
  m_shadowCasterInstancedSrb.reset();
  m_modelInstanceBuffer.reset();
  m_modelInstanceBufferBytes = 0;
  m_thumbnailInstanceBuffer.reset();
  m_thumbnailInstanceBufferBytes = 0;
  m_shadowInstanceBuffer.reset();
  m_shadowInstanceBufferBytes = 0;
  m_chunkGpuCache.clear();
  m_frameModelInstances.clear();
  m_thumbnailInstances.clear();
  m_shadowInstances.clear();
  m_opaqueDrawGroups.clear();
  m_translucentDraws.clear();
  m_ghostDrawGroups.clear();
  m_thumbnailDrawGroups.clear();
  m_shadowDrawGroups.clear();
  m_chunkCacheDirty = true;
  m_instancedModelFrameDirty = true;
  m_instancedLastSnapshotPtr = nullptr;
}

bool RhiViewportRenderer::prepareInstancedModelFrame(QRhiResourceUpdateBatch *updates)
{
  if (!updates || !rhi() || !instancedChunkPathActive())
    return false;

  const OWzx::SceneSnapshot &snapshot = m_paintScene ? *m_paintScene : *m_sceneSnapshot;
  syncChunkGpuCache(rhi(), updates, *m_sceneSnapshot, m_chunkGpuCache);
  m_chunkCacheDirty = false;

  QVector<QMatrix4x4> worldMatrices;
  computeAssembleTransforms(snapshot,
                            m_canvasType,
                            m_explosionRatio,
                            m_assembleTransformBySource,
                            m_assembleOffsetBySource,
                            worldMatrices);

  std::array<FrustumPlane, 6> frustumPlanes{};
  const bool haveFrustum = extractFrustumPlanes(m_cameraMvp, frustumPlanes);

  const bool interactiveLod = (m_cameraInteracting || m_gizmoDragging);
  const bool filterActive = (m_canvasType == RhiViewport::CanvasPreview);
  const QList<int> &activeSources = m_prepareScene.activeObjectIndices();

  m_frameModelInstances.clear();
  m_opaqueDrawGroups.clear();
  m_translucentDraws.clear();
  m_ghostDrawGroups.clear();
  m_shadowDrawGroups.clear();

  const int batchCount = int(snapshot.batches.size());
  QVector<SortedModelCandidate> opaqueCandidates;
  QVector<SortedModelCandidate> translucentCandidates;
  QVector<SortedModelCandidate> ghostCandidates;
  if (m_canvasType == RhiViewport::CanvasPreview)
    ghostCandidates.reserve(batchCount);
  else
    opaqueCandidates.reserve(batchCount);

  const bool useAssembleBounds = (m_canvasType == RhiViewport::CanvasAssembleView)
      && (!qFuzzyIsNull(m_explosionRatio - 1.0f)
          || !m_assembleTransformBySource.isEmpty()
          || !m_assembleOffsetBySource.isEmpty());

  for (int i = 0; i < batchCount; ++i) {
    const OWzx::SceneBatchSnapshot &b = snapshot.batches.at(i);
    if (!b.chunk || b.chunk->isEmpty())
      continue;
    if (b.sourceObjectIndex < 0 || b.volumeIndex < 0 || b.instanceIndex < 0)
      continue;
    if (filterActive && !activeSources.contains(b.sourceObjectIndex))
      continue;

    const auto cacheIt = m_chunkGpuCache.find(b.chunk->chunkId);
    if (cacheIt == m_chunkGpuCache.end()
        || !cacheIt->second.posVb || !cacheIt->second.lod0Ib
        || cacheIt->second.lod0IndexCount < 3)
      continue;

    const ChunkGpuEntry &gpuEntry = cacheIt->second;
    const QMatrix4x4 &worldMat = worldMatrices.at(i);

    if (m_canvasType == RhiViewport::CanvasPreview) {
      if (b.volumeType != 0)
        continue;
      const PrepareSceneData::ModelBounds bounds = b.worldBounds;
      if (haveFrustum && !aabbInFrustum(frustumPlanes, bounds))
        continue;

      SortedModelCandidate cand;
      cand.chunkId = b.chunk->chunkId;
      cand.useLod1 = interactiveLod && gpuEntry.lod1Ib && gpuEntry.lod1IndexCount >= 3;
      cand.backfaceCull = false;
      // Batch 3A: ghost shells ride the raft offset (upstream load_shells
      // "adjust shells' z if raft is present" -- SlicingParameters::
      // object_print_z_min, GCodeViewer.cpp:3146-3155) so the un-sliced
      // outline hugs the toolpath from below when raft layers are active.
      QMatrix4x4 ghostMat = worldMat;
      if (m_shellZOffsetMm != 0.f) {
        QMatrix4x4 lift;
        lift.translate(0.f, m_shellZOffsetMm, 0.f);
        ghostMat = lift * ghostMat;
      }
      std::memcpy(cand.instance.world, ghostMat.constData(), 16 * sizeof(float));
      resolveGhostColor(b, m_extrudersColorsParsed,
                        cand.instance.color[0], cand.instance.color[1],
                        cand.instance.color[2], cand.instance.color[3]);
      ghostCandidates.append(cand);
      continue;
    }

    float r = 0.8f, g = 0.8f, bcol = 0.8f, a = 1.0f;
    resolveBatchColor(b, m_extrudersColorsParsed, r, g, bcol, a);
    // 5.2 batch 3 (upstream GLCanvas3D.cpp:3107-3117 + 3DScene.cpp:199/405):
    // hidden assemble volumes render with MODEL_HIDDEN_COL {0,0,0,0.3} --
    // near-invisible dark translucent, NOT culled, so they stay reachable
    // for the Show label (upstream hidden volumes remain pickable; the
    // picking pass ignores GLVolume::visible). Strictly gated to the
    // assemble canvas: Prepare/Preview never read the hidden set.
    if (RhiViewport::assembleBatchShouldTint(m_assembleHiddenPairs, m_canvasType,
                                             b.sourceObjectIndex, b.volumeIndex)) {
      r = kAssembleHiddenColor[0];
      g = kAssembleHiddenColor[1];
      bcol = kAssembleHiddenColor[2];
      a = kAssembleHiddenColor[3];
    }
    // Batch 4B: upstream selection emphasis (GLVolume::set_render_color,
    // 3DScene.cpp:377-380 -- selected && !disabled =>
    // brighten_color(base, 1.25f)) PLUS the crisp Fresnel rim contour the
    // fragment stage derives from instance params.x. Strictly gated to the
    // Prepare/Assemble canvases: the pick thumbnail keeps its flat palette
    // and the preview ghost shells keep resolveGhostColor. Hidden assemble
    // volumes stay hidden (upstream !visible wins, 3DScene.cpp:404-406).
    float selectionParam = 0.0f;
    // PER-INSTANCE-SEL: an instance-scoped selection brightens ONLY the
    // selected instance's batches (upstream GLVolume::render_color carries
    // the (object, instance) pair); -1 keeps the object-level brighten.
    if (b.volumeType == 0
        && effectiveSelectedSourceIndices().contains(b.sourceObjectIndex)
        && (m_prepareScene.selectedInstanceIndex() < 0
            || b.instanceIndex == m_prepareScene.selectedInstanceIndex())
        && !(a < 0.1f && r > 0.9f && g > 0.9f && bcol > 0.9f)) {
      brightenColorHsl(r, g, bcol, 1.25f);
      // Keep the alpha untouched (upstream brightens RGB only).
      selectionParam = 1.0f;
    }
    const bool translucent = (a < 0.999f);
    if (!translucent) {
      InstancedDrawGroup shadowStub;
      shadowStub.chunkId = b.chunk->chunkId;
      m_shadowDrawGroups.append(shadowStub);
    }

    const PrepareSceneData::ModelBounds bounds = useAssembleBounds
        ? OWzx::SceneSnapshot::transformBounds(b.chunk->localBounds, worldMat)
        : b.worldBounds;
    if (haveFrustum && !aabbInFrustum(frustumPlanes, bounds))
      continue;

    SortedModelCandidate cand;
    cand.chunkId = b.chunk->chunkId;
    cand.useLod1 = interactiveLod && gpuEntry.lod1Ib && gpuEntry.lod1IndexCount >= 3;
    std::memcpy(cand.instance.world, worldMat.constData(), 16 * sizeof(float));
    cand.instance.color[0] = r;
    cand.instance.color[1] = g;
    cand.instance.color[2] = bcol;
    cand.instance.color[3] = a;
    cand.instance.params[0] = selectionParam;

    if (translucent) {
      const QVector3D center((bounds.minX + bounds.maxX) * 0.5f,
                             (bounds.minY + bounds.maxY) * 0.5f,
                             (bounds.minZ + bounds.maxZ) * 0.5f);
      cand.sortKey = (m_cameraView * center).z();
      translucentCandidates.append(cand);
    } else {
      cand.backfaceCull = gpuEntry.watertight && (worldMat.determinant() > 0.0f);
      opaqueCandidates.append(cand);
    }
  }

  m_frameModelInstances.reserve(opaqueCandidates.size()
                                + translucentCandidates.size()
                                + ghostCandidates.size());

  if (!opaqueCandidates.isEmpty()) {
    std::sort(opaqueCandidates.begin(), opaqueCandidates.end(),
              [](const SortedModelCandidate &lhs, const SortedModelCandidate &rhs) {
                if (lhs.backfaceCull != rhs.backfaceCull)
                  return lhs.backfaceCull < rhs.backfaceCull;
                if (lhs.useLod1 != rhs.useLod1)
                  return lhs.useLod1 < rhs.useLod1;
                return lhs.chunkId < rhs.chunkId;
              });
    appendGroupedDraws(opaqueCandidates, m_frameModelInstances, m_opaqueDrawGroups);
  }

  if (!translucentCandidates.isEmpty()) {
    std::sort(translucentCandidates.begin(), translucentCandidates.end(),
              [](const SortedModelCandidate &lhs, const SortedModelCandidate &rhs) {
                return lhs.sortKey < rhs.sortKey;
              });
    m_translucentDraws.reserve(translucentCandidates.size());
    for (const SortedModelCandidate &cand : translucentCandidates) {
      TranslucentInstancedDraw draw;
      draw.chunkId = cand.chunkId;
      draw.instanceIndex = quint32(m_frameModelInstances.size());
      draw.useLod1 = cand.useLod1;
      draw.viewDepth = cand.sortKey;
      m_frameModelInstances.append(cand.instance);
      m_translucentDraws.append(draw);
    }
  }

  if (!ghostCandidates.isEmpty()) {
    std::sort(ghostCandidates.begin(), ghostCandidates.end(),
              [](const SortedModelCandidate &lhs, const SortedModelCandidate &rhs) {
                if (lhs.useLod1 != rhs.useLod1)
                  return lhs.useLod1 < rhs.useLod1;
                return lhs.chunkId < rhs.chunkId;
              });
    appendGroupedDraws(ghostCandidates, m_frameModelInstances, m_ghostDrawGroups);
  }

  if (!m_frameModelInstances.isEmpty()) {
    const quint32 uploadBytes = quint32(m_frameModelInstances.size()) * sizeof(ModelGpuInstance);
    if (!ensureDynamicInstanceBuffer(rhi(), m_modelInstanceBuffer,
                                     m_modelInstanceBufferBytes, uploadBytes))
      return false;
    updates->updateDynamicBuffer(m_modelInstanceBuffer.get(), 0,
                                 uploadBytes, m_frameModelInstances.constData());
  }
  return true;
}

void RhiViewportRenderer::renderInstancedOpaqueModels(QRhiCommandBuffer *cb)
{
  if (!cb || !rhi() || !renderTarget() || !m_srb || m_opaqueDrawGroups.isEmpty()
      || !m_modelInstanceBuffer)
    return;

  auto ensureInstancedPipeline = [this](std::unique_ptr<QRhiGraphicsPipeline> &pipeline,
                                        bool cullBackfaces,
                                        bool blendTranslucent,
                                        bool flatGhost) -> bool {
    if (pipeline)
      return true;
    const QShader vs = loadShader(QStringLiteral(":/rhi_viewport/shaders/model_instanced.vert.qsb"));
    const QShader fs = loadShader(flatGhost
        ? QStringLiteral(":/rhi_viewport/shaders/model_instanced_flat.frag.qsb")
        : QStringLiteral(":/rhi_viewport/shaders/model_instanced.frag.qsb"));
    if (!vs.isValid() || !fs.isValid())
      return false;

    m_renderPassDescriptor = renderTarget()->renderPassDescriptor();
    pipeline.reset(rhi()->newGraphicsPipeline());
    pipeline->setSampleCount(renderTarget()->sampleCount());
    pipeline->setTopology(QRhiGraphicsPipeline::Triangles);
    pipeline->setShaderStages({
        QRhiShaderStage(QRhiShaderStage::Vertex, vs),
        QRhiShaderStage(QRhiShaderStage::Fragment, fs),
    });
    pipeline->setShaderResourceBindings(m_srb.get());
    pipeline->setVertexInputLayout(instancedModelVertexInputLayout(sizeof(ModelGpuInstance)));
    pipeline->setRenderPassDescriptor(m_renderPassDescriptor);
    pipeline->setDepthTest(true);
    pipeline->setDepthWrite(!blendTranslucent);
    if (cullBackfaces) {
      pipeline->setCullMode(QRhiGraphicsPipeline::Back);
      // uploadCameraUniform applies flipY on top of clipSpaceCorrMatrix(),
      // inverting standard right-handed outward CCW winding into CW in clip space.
      pipeline->setFrontFace(QRhiGraphicsPipeline::CW);
    } else {
      pipeline->setCullMode(QRhiGraphicsPipeline::None);
    }
    if (blendTranslucent) {
      QRhiGraphicsPipeline::TargetBlend blend;
      blend.enable = true;
      blend.srcColor = QRhiGraphicsPipeline::SrcAlpha;
      blend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
      blend.srcAlpha = QRhiGraphicsPipeline::One;
      blend.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
      pipeline->setTargetBlends({blend});
    } else {
      pipeline->setTargetBlends({});
    }
    if (!pipeline->create()) {
      pipeline.reset();
      return false;
    }
    return true;
  };

  int activeCullMode = -1;
  for (const InstancedDrawGroup &group : m_opaqueDrawGroups) {
    const auto it = m_chunkGpuCache.find(group.chunkId);
    if (it == m_chunkGpuCache.end())
      continue;
    const ChunkGpuEntry &entry = it->second;
    const bool useLod1 = group.useLod1 && entry.lod1Ib && entry.lod1IndexCount >= 3;
    QRhiBuffer *ib = useLod1 ? entry.lod1Ib.get() : entry.lod0Ib.get();
    const quint32 idxCount = useLod1 ? entry.lod1IndexCount : entry.lod0IndexCount;
    if (!entry.posVb || !ib || idxCount < 3 || group.instanceCount == 0)
      continue;

    const int wantCull = group.backfaceCull ? 1 : 0;
    if (wantCull != activeCullMode) {
      std::unique_ptr<QRhiGraphicsPipeline> &pipe = group.backfaceCull
          ? m_modelInstancedCullPipeline
          : m_modelInstancedNoCullPipeline;
      if (!ensureInstancedPipeline(pipe, group.backfaceCull, false, false))
        continue;
      setPipeline(cb, pipe.get(), m_srb.get());
      activeCullMode = wantCull;
    }

    const quint32 instOffset = group.firstInstance * quint32(sizeof(ModelGpuInstance));
    const QRhiCommandBuffer::VertexInput vbs[2] = {
        QRhiCommandBuffer::VertexInput(entry.posVb.get(), 0),
        QRhiCommandBuffer::VertexInput(m_modelInstanceBuffer.get(), instOffset),
    };
    cb->setVertexInput(0, 2, vbs, ib, 0, QRhiCommandBuffer::IndexUInt32);
    cb->drawIndexed(idxCount, group.instanceCount);
  }
}

void RhiViewportRenderer::renderInstancedTranslucentModels(QRhiCommandBuffer *cb)
{
  if (!cb || !rhi() || !renderTarget() || !m_srb || m_translucentDraws.isEmpty()
      || !m_modelInstanceBuffer)
    return;

  if (!m_modelInstancedBlendPipeline) {
    const QShader vs = loadShader(QStringLiteral(":/rhi_viewport/shaders/model_instanced.vert.qsb"));
    const QShader fs = loadShader(QStringLiteral(":/rhi_viewport/shaders/model_instanced.frag.qsb"));
    if (!vs.isValid() || !fs.isValid())
      return;

    m_renderPassDescriptor = renderTarget()->renderPassDescriptor();
    m_modelInstancedBlendPipeline.reset(rhi()->newGraphicsPipeline());
    m_modelInstancedBlendPipeline->setSampleCount(renderTarget()->sampleCount());
    m_modelInstancedBlendPipeline->setTopology(QRhiGraphicsPipeline::Triangles);
    m_modelInstancedBlendPipeline->setShaderStages({
        QRhiShaderStage(QRhiShaderStage::Vertex, vs),
        QRhiShaderStage(QRhiShaderStage::Fragment, fs),
    });
    m_modelInstancedBlendPipeline->setShaderResourceBindings(m_srb.get());
    m_modelInstancedBlendPipeline->setVertexInputLayout(
        instancedModelVertexInputLayout(sizeof(ModelGpuInstance)));
    m_modelInstancedBlendPipeline->setRenderPassDescriptor(m_renderPassDescriptor);
    m_modelInstancedBlendPipeline->setDepthTest(true);
    m_modelInstancedBlendPipeline->setDepthWrite(false);
    m_modelInstancedBlendPipeline->setCullMode(QRhiGraphicsPipeline::None);
    QRhiGraphicsPipeline::TargetBlend blend;
    blend.enable = true;
    blend.srcColor = QRhiGraphicsPipeline::SrcAlpha;
    blend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    blend.srcAlpha = QRhiGraphicsPipeline::One;
    blend.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    m_modelInstancedBlendPipeline->setTargetBlends({blend});
    if (!m_modelInstancedBlendPipeline->create()) {
      m_modelInstancedBlendPipeline.reset();
      return;
    }
  }

  setPipeline(cb, m_modelInstancedBlendPipeline.get(), m_srb.get());
  for (const TranslucentInstancedDraw &draw : m_translucentDraws) {
    const auto it = m_chunkGpuCache.find(draw.chunkId);
    if (it == m_chunkGpuCache.end())
      continue;
    const ChunkGpuEntry &entry = it->second;
    const bool useLod1 = draw.useLod1 && entry.lod1Ib && entry.lod1IndexCount >= 3;
    QRhiBuffer *ib = useLod1 ? entry.lod1Ib.get() : entry.lod0Ib.get();
    const quint32 idxCount = useLod1 ? entry.lod1IndexCount : entry.lod0IndexCount;
    if (!entry.posVb || !ib || idxCount < 3)
      continue;

    const quint32 instOffset = draw.instanceIndex * quint32(sizeof(ModelGpuInstance));
    const QRhiCommandBuffer::VertexInput vbs[2] = {
        QRhiCommandBuffer::VertexInput(entry.posVb.get(), 0),
        QRhiCommandBuffer::VertexInput(m_modelInstanceBuffer.get(), instOffset),
    };
    cb->setVertexInput(0, 2, vbs, ib, 0, QRhiCommandBuffer::IndexUInt32);
    cb->drawIndexed(idxCount, 1);
  }
}

void RhiViewportRenderer::renderInstancedGhostModels(QRhiCommandBuffer *cb)
{
  // Batch 3A: the preview options "show shells" toggle gates the un-sliced
  // model outline (upstream GCodeViewer::Shells visibility).
  if (!m_showShells)
    return;
  if (!cb || !rhi() || !renderTarget() || !m_srb || m_ghostDrawGroups.isEmpty()
      || !m_modelInstanceBuffer)
    return;

  if (!m_modelInstancedGhostPipeline) {
    const QShader vs = loadShader(QStringLiteral(":/rhi_viewport/shaders/model_instanced.vert.qsb"));
    // Batch 3A: lit translucent shading (upstream render_shells draws the
    // shells through gouraud_light with emission 0.1 and depth write off,
    // GCodeViewer.cpp:3411-3435) instead of the flat unlit tint; the frag
    // derives face normals from position derivatives and honors the
    // per-instance alpha (0.15) the ghost color carries.
    const QShader fs = loadShader(QStringLiteral(":/rhi_viewport/shaders/model_instanced.frag.qsb"));
    if (!vs.isValid() || !fs.isValid())
      return;

    m_renderPassDescriptor = renderTarget()->renderPassDescriptor();
    m_modelInstancedGhostPipeline.reset(rhi()->newGraphicsPipeline());
    m_modelInstancedGhostPipeline->setSampleCount(renderTarget()->sampleCount());
    m_modelInstancedGhostPipeline->setTopology(QRhiGraphicsPipeline::Triangles);
    m_modelInstancedGhostPipeline->setShaderStages({
        QRhiShaderStage(QRhiShaderStage::Vertex, vs),
        QRhiShaderStage(QRhiShaderStage::Fragment, fs),
    });
    m_modelInstancedGhostPipeline->setShaderResourceBindings(m_srb.get());
    m_modelInstancedGhostPipeline->setVertexInputLayout(
        instancedModelVertexInputLayout(sizeof(ModelGpuInstance)));
    m_modelInstancedGhostPipeline->setRenderPassDescriptor(m_renderPassDescriptor);
    m_modelInstancedGhostPipeline->setDepthTest(true);
    m_modelInstancedGhostPipeline->setDepthWrite(false);
    m_modelInstancedGhostPipeline->setCullMode(QRhiGraphicsPipeline::None);
    QRhiGraphicsPipeline::TargetBlend blend;
    blend.enable = true;
    blend.srcColor = QRhiGraphicsPipeline::SrcAlpha;
    blend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    blend.srcAlpha = QRhiGraphicsPipeline::One;
    blend.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    m_modelInstancedGhostPipeline->setTargetBlends({blend});
    if (!m_modelInstancedGhostPipeline->create()) {
      m_modelInstancedGhostPipeline.reset();
      return;
    }
  }

  setPipeline(cb, m_modelInstancedGhostPipeline.get(), m_srb.get());
  for (const InstancedDrawGroup &group : m_ghostDrawGroups) {
    const auto it = m_chunkGpuCache.find(group.chunkId);
    if (it == m_chunkGpuCache.end())
      continue;
    const ChunkGpuEntry &entry = it->second;
    const bool useLod1 = group.useLod1 && entry.lod1Ib && entry.lod1IndexCount >= 3;
    QRhiBuffer *ib = useLod1 ? entry.lod1Ib.get() : entry.lod0Ib.get();
    const quint32 idxCount = useLod1 ? entry.lod1IndexCount : entry.lod0IndexCount;
    if (!entry.posVb || !ib || idxCount < 3 || group.instanceCount == 0)
      continue;

    const quint32 instOffset = group.firstInstance * quint32(sizeof(ModelGpuInstance));
    const QRhiCommandBuffer::VertexInput vbs[2] = {
        QRhiCommandBuffer::VertexInput(entry.posVb.get(), 0),
        QRhiCommandBuffer::VertexInput(m_modelInstanceBuffer.get(), instOffset),
    };
    cb->setVertexInput(0, 2, vbs, ib, 0, QRhiCommandBuffer::IndexUInt32);
    cb->drawIndexed(idxCount, group.instanceCount);
  }
}

void RhiViewportRenderer::prepareInstancedThumbnailInstances(QRhiResourceUpdateBatch *updates,
                                                           bool picking)
{
  m_thumbnailInstances.clear();
  m_thumbnailDrawGroups.clear();
  if (!updates || !rhi() || !instancedChunkPathActive() || !m_thumbnailRenderPassDescriptor
      || !m_thumbnailSrb)
    return;

  const OWzx::SceneSnapshot &snapshot = *m_sceneSnapshot;
  syncChunkGpuCache(rhi(), updates, snapshot, m_chunkGpuCache);

  if (!m_thumbnailInstancedPipeline) {
    const QShader vs = loadShader(QStringLiteral(":/rhi_viewport/shaders/model_instanced.vert.qsb"));
    const QShader fs = loadShader(QStringLiteral(":/rhi_viewport/shaders/model_instanced_flat.frag.qsb"));
    if (!vs.isValid() || !fs.isValid())
      return;

    m_thumbnailInstancedPipeline.reset(rhi()->newGraphicsPipeline());
    m_thumbnailInstancedPipeline->setSampleCount(1);
    m_thumbnailInstancedPipeline->setTopology(QRhiGraphicsPipeline::Triangles);
    m_thumbnailInstancedPipeline->setShaderStages({
        QRhiShaderStage(QRhiShaderStage::Vertex, vs),
        QRhiShaderStage(QRhiShaderStage::Fragment, fs),
    });
    m_thumbnailInstancedPipeline->setShaderResourceBindings(m_thumbnailSrb.get());
    m_thumbnailInstancedPipeline->setVertexInputLayout(
        instancedModelVertexInputLayout(sizeof(ModelGpuInstance)));
    m_thumbnailInstancedPipeline->setRenderPassDescriptor(m_thumbnailRenderPassDescriptor);
    m_thumbnailInstancedPipeline->setDepthTest(true);
    m_thumbnailInstancedPipeline->setDepthWrite(true);
    m_thumbnailInstancedPipeline->setCullMode(QRhiGraphicsPipeline::None);
    m_thumbnailInstancedPipeline->setTargetBlends({});
    if (!m_thumbnailInstancedPipeline->create()) {
      m_thumbnailInstancedPipeline.reset();
      return;
    }
  }

  QVector<QMatrix4x4> worldMatrices;
  computeAssembleTransforms(snapshot,
                            m_canvasType,
                            m_explosionRatio,
                            m_assembleTransformBySource,
                            m_assembleOffsetBySource,
                            worldMatrices);

  const int batchCount = int(snapshot.batches.size());
  QVector<SortedModelCandidate> candidates;
  candidates.reserve(batchCount);

  for (int i = 0; i < batchCount; ++i) {
    const OWzx::SceneBatchSnapshot &b = snapshot.batches.at(i);
    if (!b.chunk || b.chunk->isEmpty() || b.sourceObjectIndex < 0
        || b.volumeIndex < 0 || b.instanceIndex < 0)
      continue;
    const auto cacheIt = m_chunkGpuCache.find(b.chunk->chunkId);
    if (cacheIt == m_chunkGpuCache.end()
        || !cacheIt->second.posVb || !cacheIt->second.lod0Ib
        || cacheIt->second.lod0IndexCount < 3)
      continue;

    float r = 0.8f, g = 0.8f, bcol = 0.8f, a = 1.0f;
    resolveBatchColor(b, m_extrudersColorsParsed, r, g, bcol, a);
    if (a < 0.999f)
      continue;

    SortedModelCandidate cand;
    cand.chunkId = b.chunk->chunkId;
    std::memcpy(cand.instance.world, worldMatrices.at(i).constData(), 16 * sizeof(float));
    if (picking) {
      const quint32 h = quint32(b.sourceObjectIndex) * 2654435761u;
      cand.instance.color[0] = float((h >> 16) & 0xFF) / 255.0f;
      cand.instance.color[1] = float((h >> 8) & 0xFF) / 255.0f;
      cand.instance.color[2] = float(h & 0xFF) / 255.0f;
      cand.instance.color[3] = 1.0f;
    } else {
      cand.instance.color[0] = r;
      cand.instance.color[1] = g;
      cand.instance.color[2] = bcol;
      cand.instance.color[3] = 1.0f;
    }
    candidates.append(cand);
  }

  if (candidates.isEmpty())
    return;

  std::sort(candidates.begin(), candidates.end(),
            [](const SortedModelCandidate &lhs, const SortedModelCandidate &rhs) {
              return lhs.chunkId < rhs.chunkId;
            });
  appendGroupedDraws(candidates, m_thumbnailInstances, m_thumbnailDrawGroups);

  const quint32 uploadBytes = quint32(m_thumbnailInstances.size()) * sizeof(ModelGpuInstance);
  if (!ensureDynamicInstanceBuffer(rhi(), m_thumbnailInstanceBuffer,
                                   m_thumbnailInstanceBufferBytes, uploadBytes)) {
    m_thumbnailDrawGroups.clear();
    return;
  }
  updates->updateDynamicBuffer(m_thumbnailInstanceBuffer.get(), 0,
                               uploadBytes, m_thumbnailInstances.constData());
}

void RhiViewportRenderer::renderInstancedThumbnailModels(QRhiCommandBuffer *cb)
{
  if (!cb || !m_thumbnailInstancedPipeline || !m_thumbnailSrb || !m_thumbnailInstanceBuffer
      || m_thumbnailDrawGroups.isEmpty())
    return;

  setPipeline(cb, m_thumbnailInstancedPipeline.get(), m_thumbnailSrb.get());
  for (const InstancedDrawGroup &group : m_thumbnailDrawGroups) {
    const auto it = m_chunkGpuCache.find(group.chunkId);
    if (it == m_chunkGpuCache.end())
      continue;
    const ChunkGpuEntry &entry = it->second;
    if (!entry.posVb || !entry.lod0Ib || entry.lod0IndexCount < 3 || group.instanceCount == 0)
      continue;

    const quint32 instOffset = group.firstInstance * quint32(sizeof(ModelGpuInstance));
    const QRhiCommandBuffer::VertexInput vbs[2] = {
        QRhiCommandBuffer::VertexInput(entry.posVb.get(), 0),
        QRhiCommandBuffer::VertexInput(m_thumbnailInstanceBuffer.get(), instOffset),
    };
    cb->setVertexInput(0, 2, vbs, entry.lod0Ib.get(), 0, QRhiCommandBuffer::IndexUInt32);
    cb->drawIndexed(entry.lod0IndexCount, group.instanceCount);
  }
}

void RhiViewportRenderer::renderInstancedGroundShadowMapPass(QRhiCommandBuffer *cb,
                                                             QRhiResourceUpdateBatch *updates)
{
  if (!cb || !rhi() || !m_groundShadowTarget || !m_groundShadowRpDesc || !m_shadowCameraUbo
      || !instancedChunkPathActive()) {
    if (cb && m_groundShadowTarget) {
      cb->beginPass(m_groundShadowTarget.get(), QColor(0, 255, 0, 0), {1.0f, 0}, updates);
      cb->endPass();
      resetPassBindings();
    }
    return;
  }

  auto finishEmptyShadowPass = [&]() {
    cb->beginPass(m_groundShadowTarget.get(), QColor(0, 255, 0, 0), {1.0f, 0}, updates);
    cb->endPass();
    resetPassBindings();
  };

  if (!m_shadowCasterInstancedSrb) {
    m_shadowCasterInstancedSrb.reset(rhi()->newShaderResourceBindings());
    m_shadowCasterInstancedSrb->setBindings({
        QRhiShaderResourceBinding::uniformBuffer(
            0, QRhiShaderResourceBinding::VertexStage, m_shadowCameraUbo.get()),
    });
    if (!m_shadowCasterInstancedSrb->create()) {
      m_shadowCasterInstancedSrb.reset();
      finishEmptyShadowPass();
      return;
    }
  }

  if (!m_shadowCasterInstancedPipeline) {
    const QShader vs = loadShader(QStringLiteral(":/rhi_viewport/shaders/shadow_caster_instanced.vert.qsb"));
    const QShader fs = loadShader(QStringLiteral(":/rhi_viewport/shaders/shadow_caster.frag.qsb"));
    if (!vs.isValid() || !fs.isValid()) {
      finishEmptyShadowPass();
      return;
    }

    m_shadowCasterInstancedPipeline.reset(rhi()->newGraphicsPipeline());
    m_shadowCasterInstancedPipeline->setSampleCount(1);
    m_shadowCasterInstancedPipeline->setTopology(QRhiGraphicsPipeline::Triangles);
    m_shadowCasterInstancedPipeline->setShaderStages({
        QRhiShaderStage(QRhiShaderStage::Vertex, vs),
        QRhiShaderStage(QRhiShaderStage::Fragment, fs),
    });
    m_shadowCasterInstancedPipeline->setShaderResourceBindings(m_shadowCasterInstancedSrb.get());
    m_shadowCasterInstancedPipeline->setVertexInputLayout(
        instancedModelVertexInputLayout(sizeof(ModelGpuInstance)));
    m_shadowCasterInstancedPipeline->setRenderPassDescriptor(m_groundShadowRpDesc);
    m_shadowCasterInstancedPipeline->setDepthTest(true);
    m_shadowCasterInstancedPipeline->setDepthWrite(true);
    m_shadowCasterInstancedPipeline->setCullMode(QRhiGraphicsPipeline::None);
    m_shadowCasterInstancedPipeline->setTargetBlends({});
    if (!m_shadowCasterInstancedPipeline->create()) {
      m_shadowCasterInstancedPipeline.reset();
      finishEmptyShadowPass();
      return;
    }
  }

  const OWzx::SceneSnapshot &snapshot = m_paintScene ? *m_paintScene : *m_sceneSnapshot;
  if (updates)
    syncChunkGpuCache(rhi(), updates, *m_sceneSnapshot, m_chunkGpuCache);

  QVector<QMatrix4x4> worldMatrices;
  computeAssembleTransforms(snapshot,
                            m_canvasType,
                            m_explosionRatio,
                            m_assembleTransformBySource,
                            m_assembleOffsetBySource,
                            worldMatrices);

  m_shadowInstances.clear();
  m_shadowDrawGroups.clear();

  const int batchCount = int(snapshot.batches.size());
  QVector<SortedModelCandidate> shadowCandidates;
  shadowCandidates.reserve(batchCount);
  for (int i = 0; i < batchCount; ++i) {
    const OWzx::SceneBatchSnapshot &b = snapshot.batches.at(i);
    if (!b.chunk || b.chunk->isEmpty() || b.sourceObjectIndex < 0
        || b.volumeIndex < 0 || b.instanceIndex < 0)
      continue;
    // Batch 4B: the cached shadow map covers the ACTIVE plate's rect only
    // (uploadGroundShadowSetup); batches entirely outside it cannot land in
    // the map, so skip their draw instead of rasterizing every plate's
    // geometry through the 512px frustum on multi-plate layouts.
    const PrepareSceneData::ModelBounds &wb = b.worldBounds;
    if (wb.maxX < m_shadowRectMinX || wb.minX > m_shadowRectMaxX
        || wb.maxZ < m_shadowRectMinZ || wb.minZ > m_shadowRectMaxZ)
      continue;
    const auto cacheIt = m_chunkGpuCache.find(b.chunk->chunkId);
    if (cacheIt == m_chunkGpuCache.end()
        || !cacheIt->second.posVb || !cacheIt->second.lod0Ib
        || cacheIt->second.lod0IndexCount < 3)
      continue;

    float r = 0.8f, g = 0.8f, bcol = 0.8f, a = 1.0f;
    resolveBatchColor(b, m_extrudersColorsParsed, r, g, bcol, a);
    if (a < 0.999f)
      continue;

    SortedModelCandidate cand;
    cand.chunkId = b.chunk->chunkId;
    std::memcpy(cand.instance.world, worldMatrices.at(i).constData(), 16 * sizeof(float));
    cand.instance.color[0] = r;
    cand.instance.color[1] = g;
    cand.instance.color[2] = bcol;
    cand.instance.color[3] = a;
    shadowCandidates.append(cand);
  }

  if (!shadowCandidates.isEmpty()) {
    std::sort(shadowCandidates.begin(), shadowCandidates.end(),
              [](const SortedModelCandidate &lhs, const SortedModelCandidate &rhs) {
                return lhs.chunkId < rhs.chunkId;
              });
    appendGroupedDraws(shadowCandidates, m_shadowInstances, m_shadowDrawGroups);

    const quint32 uploadBytes = quint32(m_shadowInstances.size()) * sizeof(ModelGpuInstance);
    if (updates == nullptr)
      updates = rhi()->nextResourceUpdateBatch();
    if (ensureDynamicInstanceBuffer(rhi(), m_shadowInstanceBuffer,
                                    m_shadowInstanceBufferBytes, uploadBytes)) {
      updates->updateDynamicBuffer(m_shadowInstanceBuffer.get(), 0,
                                   uploadBytes, m_shadowInstances.constData());
    } else {
      m_shadowDrawGroups.clear();
    }
  }

  constexpr int kGroundShadowMapSize = 512;
  cb->beginPass(m_groundShadowTarget.get(), QColor(0, 255, 0, 0), {1.0f, 0}, updates);
  resetPassBindings();
  cb->setViewport(QRhiViewport(0, 0, float(kGroundShadowMapSize), float(kGroundShadowMapSize)));
  setPipeline(cb, m_shadowCasterInstancedPipeline.get(), m_shadowCasterInstancedSrb.get());

  if (m_shadowInstanceBuffer) {
    for (const InstancedDrawGroup &group : m_shadowDrawGroups) {
      const auto it = m_chunkGpuCache.find(group.chunkId);
      if (it == m_chunkGpuCache.end())
        continue;
      const ChunkGpuEntry &entry = it->second;
      if (!entry.posVb || !entry.lod0Ib || entry.lod0IndexCount < 3 || group.instanceCount == 0)
        continue;
      const quint32 instOffset = group.firstInstance * quint32(sizeof(ModelGpuInstance));
      const QRhiCommandBuffer::VertexInput vbs[2] = {
          QRhiCommandBuffer::VertexInput(entry.posVb.get(), 0),
          QRhiCommandBuffer::VertexInput(m_shadowInstanceBuffer.get(), instOffset),
      };
      cb->setVertexInput(0, 2, vbs, entry.lod0Ib.get(), 0, QRhiCommandBuffer::IndexUInt32);
      cb->drawIndexed(entry.lod0IndexCount, group.instanceCount);
    }
  }

  cb->endPass();
  resetPassBindings();
  m_groundShadowDirty = false;
  m_groundShadowValid = true;
}
