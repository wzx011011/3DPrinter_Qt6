// ===========================================================================
// B5-B: the texture-displacement preview-surface extraction, split out of
// PrepareSceneData.cpp so the Qt-only consumers of that file (the standalone
// PrepareSceneDataTests / ObjectPickingTests / GizmoStateWiringTests targets)
// stay engine-free: both this TU and the payload header are Qt-POD only
// (TextureDisplacementService converts the engine types into the DTO once per
// preview -- see TexturePreviewRenderData.h).
// ===========================================================================
#include "core/rendering/PrepareSceneData.h"
#include "core/rendering/TexturePreviewRenderData.h"

#include <algorithm>
#include <cstring>

// Heavy payload arrives C++-only (TexturePreviewBus -> RhiViewportSync -> the
// attach below); the light knobs (mode / uniforms / target) arrive through
// setTexturePreviewSurface from the viewport's small Q_PROPERTYs. Extraction
// composes the flat GL-world vertex stream (pos3 + uv2 + weight1) and the
// std140 PreviewBlock the TextureDisplacementPass binds. Zero vertices while
// the mode is Off/PaintMask or no payload matches the requested
// (object, volume).

void PrepareSceneData::attachTexturePreviewPayload(
    const std::shared_ptr<const OWzx::TexturePreviewRenderData> &payload,
    quint64 revision)
{
  if (m_texturePreviewRevision == revision && m_texturePreviewPayload == payload)
    return;
  m_texturePreviewPayload = payload;
  m_texturePreviewRevision = revision;
  extractTexturePreviewSurface(true);
  markDirty(DirtyGpu);
}

void PrepareSceneData::setTexturePreviewSurface(int mode, const QVector<float> &uniforms,
                                                int objectIndex, int volumeIndex)
{
  const int normalizedMode = mode >= 0 && mode <= 3 ? mode : 0;
  if (m_texturePreviewMode == normalizedMode && m_texturePreviewUniforms == uniforms &&
      m_texturePreviewObject == objectIndex && m_texturePreviewVolume == volumeIndex)
    return;
  const bool geometryChanged = normalizedMode != m_texturePreviewMode;
  m_texturePreviewMode = normalizedMode;
  m_texturePreviewUniforms = uniforms;
  m_texturePreviewObject = objectIndex;
  m_texturePreviewVolume = volumeIndex;
  extractTexturePreviewSurface(geometryChanged);
  markDirty(DirtyGpu);
}

namespace {
// Flatten the payload soup into the pass vertex stream. Weight is 0/1 per
// triangle (flat expansion: every corner of a painted triangle gets 1 -- the
// upstream rebuild_shaded_preview_mesh rule: a coarse mesh has no
// strictly-interior vertex, per-vertex weighting would bleed across the patch
// boundary). GL world positions come through the payload's stamped chain;
// uv/weight are carried verbatim. 6 floats per vertex.
// UVCheck mode emits painted triangles only (upstream draws the checker over
// the patch, never the untouched surface); Shaded emits everything.
void extractTexturePreviewVertices(
    const OWzx::TexturePreviewRenderData &payload, int mode, QVector<float> &out)
{
  out.clear();
  if (payload.triangles.isEmpty())
    return;
  const int floatsPerTri = 9; // 3 corners x xyz
  const int triCount = payload.triangles.size() / floatsPerTri;
  if (triCount == 0 || payload.triangles.size() % floatsPerTri != 0)
    return;
  const bool paintedOnly = mode == int(OWzx::TexturePreviewMode::UVCheck);
  QMatrix4x4 world;
  if (payload.hasWorldGl)
    world = QMatrix4x4(payload.worldGl[0], payload.worldGl[1], payload.worldGl[2], payload.worldGl[3],
                       payload.worldGl[4], payload.worldGl[5], payload.worldGl[6], payload.worldGl[7],
                       payload.worldGl[8], payload.worldGl[9], payload.worldGl[10], payload.worldGl[11],
                       payload.worldGl[12], payload.worldGl[13], payload.worldGl[14], payload.worldGl[15]);
  const float *corners = payload.triangles.constData();
  const uint8_t *painted = payload.paintedPerTriangle.size() < triCount
                               ? nullptr
                               : payload.paintedPerTriangle.constData();
  const bool hasCornerUv = payload.cornerUv.size() == payload.triangles.size() / 3 * 2;
  const float *cornerUv = hasCornerUv ? payload.cornerUv.constData() : nullptr;
  out.reserve(int(triCount) * 18);
  for (int f = 0; f < triCount; ++f) {
    const bool isPainted = painted ? painted[f] != 0 : false;
    if (paintedOnly && !isPainted)
      continue;
    const float weight = isPainted ? 1.0f : 0.0f;
    for (int k = 0; k < 3; ++k) {
      const float *v = corners + size_t(f) * 9 + size_t(k) * 3;
      const QVector4D worldPos = world.map(QVector4D(v[0], v[1], v[2], 1.0f));
      const float u = cornerUv ? cornerUv[size_t(f) * 6 + size_t(k) * 2] : 0.0f;
      const float vTex = cornerUv ? cornerUv[size_t(f) * 6 + size_t(k) * 2 + 1] : 0.0f;
      out.append(worldPos.x());
      out.append(worldPos.y());
      out.append(worldPos.z());
      out.append(u);
      out.append(vTex);
      out.append(weight);
    }
  }
}
} // namespace

// Both setters already compare their inputs. Track payload/mode changes
// separately so a knob edit updates only the small uniform block.
void PrepareSceneData::extractTexturePreviewSurface(bool geometryChanged)
{
  ++m_texturePreviewExtractedRevision;
  if (geometryChanged)
    ++m_texturePreviewGeometryGeneration;
  const bool active = m_texturePreviewMode != 0 &&
                      m_texturePreviewMode != int(OWzx::TexturePreviewMode::PaintMask) &&
                      m_texturePreviewPayload && !m_texturePreviewPayload->isEmpty();
  if (!active) {
    // Off / PaintMask / cleared / payload-void: the pass draws zero vertices
    // and a zeroed uniform block (the "no active preview" contract).
    m_texturePreviewVertices.clear();
    m_texturePreviewUniformBlock = TexturePreviewUniformBlock{};
    m_texturePaletteBlock = TexturePaletteBlock{};
    return;
  }

  const auto &payload = *m_texturePreviewPayload;
  if (geometryChanged)
    extractTexturePreviewVertices(payload, m_texturePreviewMode, m_texturePreviewVertices);

  // Uniform block. The payload's patch frame + the volume's world origin are
  // already in the GL frame the vertices were carried into; the layer knobs
  // come from the VM's uniform vector (order fixed by contract, see the VM
  // side): [depthMm, tilingScale, rotationRad, offsetX, offsetY, invert,
  //         midlevel, projectionMode, uvCheckMode, checkerFreq, texAspect]
  TexturePreviewUniformBlock block;
  const auto u = [this](int i, float fallback) {
    return m_texturePreviewUniforms.size() > i ? m_texturePreviewUniforms.at(i) : fallback;
  };
  if (payload.hasWorldGl) {
    // World anchor = the chain's translation column (the volume origin in
    // GL world; the shader's tex_pos = world_pos - tex_anchor).
    block.texAnchor[0] = payload.worldGl[3];
    block.texAnchor[1] = payload.worldGl[7];
    block.texAnchor[2] = payload.worldGl[11];
  }
  block.texAnchor[3] = payload.hasPatchFrame ? 1.0f : 0.0f;
  int projectionMode = int(u(7, 0.0f));
  const bool useVertexUv =
      !payload.cornerUv.isEmpty() &&
      payload.cornerUv.size() == payload.triangles.size() / 3 * 2;
  // Vertex-uv projections arrive with per-corner UVs; the shader projects
  // in-shader otherwise (the upstream use_vertex_uv dispatch).
  if (useVertexUv)
    projectionMode = -1;
  block.patchCenter[0] = payload.patchCenter[0];
  block.patchCenter[1] = payload.patchCenter[1];
  block.patchCenter[2] = payload.patchCenter[2];
  block.patchCenter[3] = float(projectionMode);
  block.patchAxis[0] = payload.patchAxis[0];
  block.patchAxis[1] = payload.patchAxis[1];
  block.patchAxis[2] = payload.patchAxis[2];
  block.patchAxis[3] = useVertexUv ? 1.0f : 0.0f;
  block.heightParams[0] = u(0, 0.4f);      // depth_mm
  block.heightParams[1] = u(1, 12.5f);     // tiling_scale
  block.heightParams[2] = u(2, 0.0f);      // rotation_rad
  block.heightParams[3] = u(10, 1.0f);     // tex_aspect
  block.shadingParams[0] = u(5, 0.0f);     // invert (0/1)
  block.shadingParams[1] = u(6, 0.0f);     // midlevel
  block.shadingParams[2] = u(8, 0.0f);     // uvCheckMode (0 checker, 1 distortion)
  block.shadingParams[3] = u(9, 8.0f);     // checker_freq
  block.misc[0] = float(payload.heightWidth);
  block.misc[1] = float(payload.heightHeight);
  m_texturePreviewUniformBlock = block;

  // Palette block: mirror upstream palette_count > 0 so the shaded shader
  // quantizes the source colour into the active filament albedo.
  TexturePaletteBlock palette;
  const int count = std::min(64, std::max(0, payload.paletteCount));
  for (int i = 0; i < count; ++i) {
    palette.colors[i][0] = payload.paletteRgba.size() > i * 4 + 0
                               ? payload.paletteRgba.at(i * 4 + 0) : 0.0f;
    palette.colors[i][1] = payload.paletteRgba.size() > i * 4 + 1
                               ? payload.paletteRgba.at(i * 4 + 1) : 0.0f;
    palette.colors[i][2] = payload.paletteRgba.size() > i * 4 + 2
                               ? payload.paletteRgba.at(i * 4 + 2) : 0.0f;
    palette.colors[i][3] = 0.0f;
  }
  palette.count = float(count);
  m_texturePaletteBlock = palette;
}
