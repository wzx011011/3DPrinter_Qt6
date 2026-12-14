#pragma once

// ===========================================================================
// B5-B (v2.5.3 texture displacement): the C++-only preview payload bus.
//
// The displaced preview mesh, its per-triangle paint flags, per-corner UVs
// and the decoded height field are MEGABYTE-scale data. Per the architecture
// rules they must NEVER cross the QML binding layer, so they travel from
// TextureDisplacementService to the renderer through this process-wide C++
// bus keyed by (object, volume) and revision-stamped:
//
//   TextureDisplacementService (preview finished, GUI thread)
//     -> TexturePreviewBus::publish(payload, revision)
//     -> RhiViewportSync::synchronize (render thread, pulls the bus C++-side)
//     -> PrepareSceneData::attachTexturePreview (diff-guarded extraction)
//     -> TextureDisplacementPass (GPU buffers + height texture)
//
// Only the LIGHT knobs cross QML as plain values: preview mode, the resolved
// (object, volume) target and the ~12 uniform floats (RhiViewport
// texturePreview* properties) -- the same pattern the collision-volume and
// imex-zone channels already use for their small payloads.
//
// Qt-POD ONLY (QVector/QByteArray, no libslic3r headers): the payload is
// consumed by PrepareSceneData.cpp, which the standalone engine-free test
// targets compile directly. TextureDisplacementService converts the engine's
// indexed_triangle_set / DecodedHeightTexture into this DTO exactly once per
// preview (the engine types stay in the service's own preview cache).
//
// Upstream reference: GLGizmoTextureDisplacement::rebuild_shaded_preview_mesh
// (flat patch+rest mesh, weight per corner, per-corner uv for the
// vertex-uv projections) + render_shaded_preview_mesh / render_uvcheck
// (uniform sets).
// ===========================================================================

#include <QByteArray>
#include <QHash>
#include <QMutex>
#include <QPair>
#include <QVector>
#include <memory>

class QMutex;

namespace OWzx {

/// Preview render mode (the QML selector writes the int straight through).
enum class TexturePreviewMode : int
{
  Off = 0,
  Shaded = 1,    // lit displaced surface (upstream texture_displacement_shaded)
  UVCheck = 2,   // procedural UV checker / distortion heatmap (upstream uvcheck)
  PaintMask = 3, // no displaced-surface overlay; the paint gizmo's own
                 // mask overlay (B5-A kind-4 paintOverlayData) shows the mask
};

/// Everything the GPU pass needs, owned by C++ shared_ptrs. The geometry is
/// the TRUE displaced preview (build_texture_displacement output) already
/// flattened to a triangle soup in VOLUME-LOCAL slic3r millimetres -- the
/// engine's shared vertex array carried once into the GPU-facing soup, not
/// a second live mirror (the service's preview cache keeps the ITS).
struct TexturePreviewRenderData
{
  int objectIndex = -1;
  int volumeIndex = -1;
  quint64 volumeId = 0;       // staleness guard (mesh replaced -> drop)
  quint64 maskTimestamp = 0;  // the active slot mask's FacetsAnnotation stamp

  // Flat triangle soup, volume-local slic3r mm: 9 floats per triangle
  // (3 corners x xyz), triangle-major (3 corners of triangle f at f*9).
  QVector<float> triangles;
  // 1 per triangle painted (ENFORCER) in the ACTIVE layer's slot, 0
  // otherwise -- the paint mask carried onto the displaced topology via
  // transfer_facet_paint (the same foot-point transfer the bake uses).
  QVector<uint8_t> paintedPerTriangle;
  // 3 UVs per triangle, in the layer's final sampling space (island
  // placement + tiling/rotation/offset folded in), when the topology matches
  // the base mesh so per-corner UVs are exact (vertex-uv projections:
  // LSCM/ModelUV/ViewProjected). Empty -> the pass reconstructs the uv
  // in-shader (triplanar family), the same fallback upstream's
  // use_vertex_uv=0 path takes. Same layout as `triangles` (uv2 per corner).
  QVector<float> cornerUv;

  // Decoded height field for the sampler: grayscale, row-major top-down,
  // one byte per pixel. C++-internal bytes (never a QML binding payload).
  QByteArray heightPixels;
  int heightWidth = 0;
  int heightHeight = 0;

  // RGB888 colour source (same grid as heightPixels, empty for grayscale
  // sources). The shaded pass quantizes it into the active filament palette
  // so the preview shows the colours the bake will print.
  QByteArray colorPixels;
  // Palette colours (linear RGB + alpha), at most 64 entries; count>0 enables
  // the shader's palette lookup (upstream palette_count > 0).
  QVector<float> paletteRgba;
  int paletteCount = 0;

  // The wrapping projections' patch frame (texture_displacement_patch_frame
  // over the painted patch), already carried into the GL world frame the
  // shader projects in (see the service's buildPreviewPayload).
  float patchCenter[3] = {0, 0, 0};
  float patchAxis[3] = {0, 0, 1};
  bool hasPatchFrame = false;

  // Volume-local -> rendered GL world (SceneTransforms::volumeWorldMatrix of
  // the active chain: batch instance channel * axes swap * volume matrix),
  // stamped by the EditorViewModel when it requests the preview. Identity
  // until stamped (tests / headless use).
  float worldGl[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
  bool hasWorldGl = false;

  bool isEmpty() const { return triangles.isEmpty(); }
};

/// Process-wide C++ bus (see the header comment). publish/clear happen on the
/// GUI thread; latest() is read on the render thread under the same mutex.
class TexturePreviewBus
{
public:
  struct Sample
  {
    std::shared_ptr<const TexturePreviewRenderData> data;
    quint64 revision = 0; // 0 == nothing published
  };

  static TexturePreviewBus &instance();

  void publish(int objectIndex, int volumeIndex,
               const std::shared_ptr<const TexturePreviewRenderData> &data,
               quint64 revision);
  /// Drops the sample for one volume (bake committed / volume replaced).
  void clear(int objectIndex, int volumeIndex);
  void clearAll();
  Sample latest(int objectIndex, int volumeIndex) const;

private:
  TexturePreviewBus() = default;
  mutable QMutex m_mutex;
  QHash<QPair<int, int>, Sample> m_samples;
};

} // namespace OWzx
