#include "../RhiViewportRenderer.h"
#include "../RhiViewport.h"
#include "core/rendering/AssemblyMeasureGeometry.h"
#include "core/rendering/GizmoCenter.h"
#include "core/rendering/GizmoGeometry.h"
#include "core/rendering/GizmoMath.h"

#include <QDebug>
#ifdef Q_OS_MACOS
#include <malloc/malloc.h>
#endif
#include <QFile>
#include <QHash>
#include <QPainter>
#include <QQuaternion>
#include <QSvgRenderer>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>

namespace {
bool rhiPreviewPerfEnabled()
{
  static const bool enabled = qEnvironmentVariableIsSet("OWZX_RHI_PREVIEW_PERF");
  return enabled;
}
} // namespace

bool RhiViewportRenderer::uploadSequentialClearanceBuffers(QRhiResourceUpdateBatch *updates)
{
  if (updates == nullptr || rhi() == nullptr)
    return false;
  auto upload = [&](const QByteArray &bytes, std::unique_ptr<QRhiBuffer> &buffer,
                    quint32 &capacity, quint32 &count) {
    count = 0;
    if (bytes.size() < int(sizeof(float) * 3) || bytes.size() % int(sizeof(float) * 3) != 0)
      return true;
    const quint32 size = quint32(bytes.size() / int(sizeof(float) * 3) * sizeof(GizmoVertex));
    if (!ensureBuffer(buffer, size, capacity, QRhiBuffer::VertexBuffer))
      return false;
    QVector<GizmoVertex> vertices;
    vertices.reserve(bytes.size() / int(sizeof(float) * 3));
    // P15.11: the drag-time preview renders the upstream NO_FILL gray
    // (SequentialPrintClearance::render NO_FILL_COLOR = 0.75, 0.75, 0.75,
    // 0.75) while the post-validate failure overlay keeps the blue tint.
    const bool previewMode = m_sequentialClearancePreviewMode;
    const float colorR = previewMode ? 0.75f : 0.8f;
    const float colorG = previewMode ? 0.75f : 0.8f;
    const float colorB = previewMode ? 0.75f : 1.0f;
    const float colorA = previewMode ? 0.75f : 0.5f;
    const float *p = reinterpret_cast<const float *>(bytes.constData());
    const int n = bytes.size() / int(sizeof(float) * 3);
    for (int i = 0; i < n; ++i)
      vertices.append({p[i * 3], p[i * 3 + 1], p[i * 3 + 2], colorR, colorG, colorB, colorA});
    updates->uploadStaticBuffer(buffer.get(), 0, quint32(vertices.size() * sizeof(GizmoVertex)), vertices.constData());
    count = quint32(vertices.size());
    return true;
  };
  if (!upload(m_sequentialClearanceOutline, m_sequentialClearanceOutlineBuffer,
              m_sequentialClearanceOutlineBytes, m_sequentialClearanceOutlineVertexCount)) return false;
  if (!upload(m_sequentialClearanceFill, m_sequentialClearanceFillBuffer,
              m_sequentialClearanceFillBytes, m_sequentialClearanceFillVertexCount)) return false;
  if (!upload(m_sequentialHeightFill, m_sequentialHeightFillBuffer,
              m_sequentialHeightFillBytes, m_sequentialHeightFillVertexCount)) return false;
  return true;
}

void RhiViewportRenderer::renderSequentialClearance(QRhiCommandBuffer *cb)
{
  if (!m_sequentialClearanceActive)
    return;
  // P15.11: the post-validate failure overlay stays hidden while a gizmo drag
  // moves the object; the drag-time preview (upstream update_sequential_
  // clearance, render_fill=false) is the overlay that IS live during the drag.
  // Upstream clears it at mouse_up (reset_sequential_print_clearance).
  if (m_gizmoDragging && !m_sequentialClearancePreviewMode)
    return;
  if (m_sequentialClearanceOutlineBuffer && m_sequentialClearanceOutlineVertexCount > 0) {
    setPipeline(cb, m_translucentLinePipeline.get());
    const QRhiCommandBuffer::VertexInput binding(m_sequentialClearanceOutlineBuffer.get(), 0);
    cb->setVertexInput(0, 1, &binding);
    cb->draw(m_sequentialClearanceOutlineVertexCount);
  }
  // render_fill=false during the preview: upstream never builds m_fill for
  // the drag hulls, so the collision fill fan only renders for the
  // post-validate overlay.
  if (!m_sequentialClearancePreviewMode && m_sequentialClearanceFillBuffer && m_sequentialClearanceFillVertexCount > 0) {
    setPipeline(cb, m_translucentFillPipeline.get());
    const QRhiCommandBuffer::VertexInput binding(m_sequentialClearanceFillBuffer.get(), 0);
    cb->setVertexInput(0, 1, &binding);
    cb->draw(m_sequentialClearanceFillVertexCount);
  }
  if (m_sequentialHeightFillBuffer && m_sequentialHeightFillVertexCount > 0) {
    setPipeline(cb, m_translucentFillPipeline.get());
    const QRhiCommandBuffer::VertexInput binding(m_sequentialHeightFillBuffer.get(), 0);
    cb->setVertexInput(0, 1, &binding);
    cb->draw(m_sequentialHeightFillVertexCount);
  }
}


bool RhiViewportRenderer::uploadWipeTowerBuffer(QRhiResourceUpdateBatch *updates)
{
  if (updates == nullptr || rhi() == nullptr)
    return false;

  if (!m_wipeTowerDirty && m_wipeTowerBufferUploaded)
    return true;

  QVector<Vertex> vertices;
  if (m_showWipeTower)
  {
    // Phase 109 (WTMESH-04/WM-04): Option B real-mesh branch. When
    // m_wipeTowerHasRealMesh is true, the worker captured the convex hull of
    // the merged real_wipe_tower_mesh + real_brim_mesh; build the vertex
    // buffer from that mesh. Otherwise fall back to the Option A dimensioned
    // box (Phase 99 Frozen Decision 2 baseline -- UNCHANGED). The dynamic-size
    // ensureBuffer + uploadStaticBuffer path below already handles variable
    // vertex counts, so no buffer resize changes are needed here.
    if (m_wipeTowerHasRealMesh && !m_wipeTowerMeshVertices.empty())
    {
      vertices = GizmoGeometry::buildWipeTowerMeshVertices(
          m_wipeTowerMeshVertices, m_wipeTowerX, m_wipeTowerZ);
      // Defensive: if the builder returned empty (malformed capture), fall
      // back to Option A so the wipe tower still renders. The capture
      // invariant guarantees non-empty, but this guards against a future
      // regression without silently dropping the tower.
      if (vertices.isEmpty())
      {
        vertices = GizmoGeometry::buildWipeTowerVertices(m_wipeTowerX,
                                                         m_wipeTowerZ,
                                                         m_wipeTowerWidth,
                                                         m_wipeTowerDepth,
                                                         m_wipeTowerHeight);
      }
    }
    else
    {
      // Option A (Phase 99 Frozen Decision 2 baseline): dimensioned box from
      // the real sliced width/depth/height/position. This is the v4.4 path,
      // unchanged. Single-material / pre-slice / mock paths land here because
      // wipe_tower_mesh_data is std::nullopt (hasRealMesh=false).
      vertices = GizmoGeometry::buildWipeTowerVertices(m_wipeTowerX,
                                                       m_wipeTowerZ,
                                                       m_wipeTowerWidth,
                                                       m_wipeTowerDepth,
                                                       m_wipeTowerHeight);
    }
  }

  const quint32 byteSize = quint32(vertices.size() * int(sizeof(Vertex)));
  if (!ensureBuffer(m_wipeTowerBuffer, byteSize, m_wipeTowerBufferBytes,
                    QRhiBuffer::VertexBuffer))
    return false;

  m_wipeTowerVertexCount = quint32(vertices.size());
  if (m_wipeTowerBuffer && byteSize > 0)
  {
    updates->uploadStaticBuffer(m_wipeTowerBuffer.get(), 0, byteSize,
                                vertices.constData());
  }

  m_wipeTowerBufferUploaded = true;
  m_wipeTowerDirty = false;
  return true;
}

bool RhiViewportRenderer::uploadAssemblyConnectorBuffer(QRhiResourceUpdateBatch *updates,
                                                        quint32 dirtyFlags)
{
  // Phase 91 (ASMEXPLODE-02): yellow dashed connector guide lines between
  // originally-adjacent volumes of the same object, visible only when ratio > 1.0
  // on AssembleView (matches shotScreen/装配页_爆炸.png; CONTEXT.md decision 7).
  // Connectors join the ORIGINAL (pre-offset) volume centers — they stay anchored
  // where the volumes were touching and bridge the gap created by the explosion.
  if (updates == nullptr || rhi() == nullptr)
    return false;

  const bool reupload = !m_assemblyConnectorBufferUploaded
      || (dirtyFlags & (PrepareSceneData::DirtyMesh
                        | PrepareSceneData::DirtyPlate
                        | PrepareSceneData::DirtyGpu)) != 0;
  if (!reupload)
    return true;

  QVector<Vertex> vertices;
  // Connectors are meaningful only on AssembleView with ratio > 1.0. On any
  // other canvas or at ratio <= 1.0 the buffer is left empty (nothing drawn).
  if (m_canvasType == RhiViewport::CanvasAssembleView
      && m_explosionRatio > 1.0f + std::numeric_limits<float>::epsilon())
  {
    // Group volume batches by their parent object (sourceObjectIndex), keeping
    // the original modelBatches() order so "adjacent" = consecutive batches of
    // the same object (the simplest faithful definition of originally-touching
    // volumes — upstream connects volumes that were adjacent pre-explosion).
    struct VolumeCenter { int sourceObjectIndex; QVector3D center; };
    QList<VolumeCenter> centers;
    for (const PrepareSceneData::ModelBatch &batch : m_prepareScene.modelBatches())
    {
      if (batch.sourceObjectIndex < 0 || batch.vertexCount <= 0)
        continue;
      VolumeCenter vc;
      vc.sourceObjectIndex = batch.sourceObjectIndex;
      vc.center = QVector3D((batch.bounds.minX + batch.bounds.maxX) * 0.5f,
                            (batch.bounds.minY + batch.bounds.maxY) * 0.5f,
                            (batch.bounds.minZ + batch.bounds.maxZ) * 0.5f);
      centers.append(vc);
    }

    // Yellow RGBA (matches 装配页_爆炸.png). Dash effect: emit short alternating
    // dash/gap segments along each connector (avoids a new stipple shader while
    // matching the dashed visual). 6 dash segments per connector at this density.
    const float r = 1.0f;
    const float g = 0.85f;
    const float b = 0.0f;
    const float a = 1.0f;
    const int kDashCount = 6;
    for (int i = 1; i < centers.size(); ++i)
    {
      if (centers[i].sourceObjectIndex != centers[i - 1].sourceObjectIndex)
        continue;
      const QVector3D &p0 = centers[i - 1].center;
      const QVector3D &p1 = centers[i].center;
      for (int d = 0; d < kDashCount; ++d)
      {
        const float t0 = float(d) / float(kDashCount);
        const float t1 = float(d + 0.5f) / float(kDashCount);
        const QVector3D a0 = p0 + (p1 - p0) * t0;
        const QVector3D a1 = p0 + (p1 - p0) * t1;
        // Two vertices = one line segment (GL_LINES via m_linePipeline).
        vertices.append(Vertex{a0.x(), a0.y(), a0.z(), r, g, b, a});
        vertices.append(Vertex{a1.x(), a1.y(), a1.z(), r, g, b, a});
      }
    }
  }

  const quint32 byteSize = quint32(vertices.size() * int(sizeof(Vertex)));
  if (!ensureBuffer(m_assemblyConnectorBuffer, byteSize, m_assemblyConnectorBufferBytes,
                    QRhiBuffer::VertexBuffer))
    return false;

  m_assemblyConnectorVertexCount = quint32(vertices.size());
  if (m_assemblyConnectorBuffer && byteSize > 0)
  {
    updates->uploadStaticBuffer(m_assemblyConnectorBuffer.get(), 0, byteSize,
                                vertices.constData());
  }
  m_assemblyConnectorBufferUploaded = true;
  return true;
}

void RhiViewportRenderer::renderAssemblyConnectors(QRhiCommandBuffer *cb)
{
  // Phase 91 (ASMEXPLODE-02): draw the connector guide-line buffer with the
  // shared line pipeline (GL_LINES). Drawn after the mesh so connectors sit on
  // top of separated volumes (matches 装配页_爆炸.png).
  if (cb == nullptr || m_assemblyConnectorBuffer == nullptr
      || m_assemblyConnectorVertexCount == 0 || m_linePipeline == nullptr)
    return;

  setSrb(cb);
  setPipeline(cb, m_linePipeline.get());
  const QRhiCommandBuffer::VertexInput binding(m_assemblyConnectorBuffer.get(), 0);
  cb->setVertexInput(0, 1, &binding);
  cb->draw(m_assemblyConnectorVertexCount);
}

bool RhiViewportRenderer::uploadAssemblyMeasureBuffers(QRhiResourceUpdateBatch *updates,
                                                       quint32 dirtyFlags)
{
  // Phase 92 (ASMMEASURE-02) + ref restyle: Assembly measurement overlay — a
  // solid white leader line between the two selected anchors, a camera-facing
  // solid disc on each anchor (#009688 / #A437A4 per prepare_ref.png) and a
  // white rounded label plate at the midpoint (the value text itself renders
  // in the QML panel). The overlay is meaningful only
  // on AssembleView with the Assembly measure gizmo active (mode 19); on any
  // other canvas/gizmo the buffers are left empty (nothing drawn). Selection
  // deltas are handled by the dirty flags set in synchronize() (which clear
  // the *Uploaded flags); mesh/plate/gpu dirty also force a rebuild.
  if (updates == nullptr || rhi() == nullptr)
    return false;

  const bool reupload = !m_assemblyMeasureLineBufferUploaded
      || !m_assemblyMeasureTriBufferUploaded
      || !m_assemblyMeasureValueBufferUploaded
      || (dirtyFlags & (PrepareSceneData::DirtyMesh
                        | PrepareSceneData::DirtyPlate
                        | PrepareSceneData::DirtySelection
                        | PrepareSceneData::DirtyGpu)) != 0;
  if (!reupload)
    return true;

  // Start empty; only populate on AssembleView + gizmo mode 19 with two valid
  // selected volumes.
  QVector<Vertex> lineVerts;     // dimension line (GL_LINES)
  QVector<Vertex> triVerts;      // arrowheads (GL_TRIANGLES)
  QVector<Vertex> valueVerts;    // teal value-box quad (GL_TRIANGLES)

  const bool active = m_canvasType == RhiViewport::CanvasAssembleView
      && m_gizmoMode == 19 /*GizmoAssemblyMeasure*/;
  if (active)
  {
    // Locate the two selected volumes' first batches (mirrors uploadHighlightBuffer
    // / renderAssemblyConnectors). Use the first batch per sourceObjectIndex.
    bool foundA = false, foundB = false;
    PrepareSceneData::ModelBounds boundsA{}, boundsB{};
    for (const PrepareSceneData::ModelBatch &batch : m_prepareScene.modelBatches())
    {
      if (batch.vertexCount <= 0 || batch.sourceObjectIndex < 0)
        continue;
      if (!foundA && batch.sourceObjectIndex == m_assemblyMeasureSelectedA)
      {
        boundsA = batch.bounds;
        foundA = true;
        continue;
      }
      if (!foundB && batch.sourceObjectIndex == m_assemblyMeasureSelectedB)
      {
        boundsB = batch.bounds;
        foundB = true;
        continue;
      }
      if (foundA && foundB)
        break;
    }

    if (foundA && foundB)
    {
      const AssemblyMeasureResult result =
          AssemblyMeasureGeometry::measure(boundsA, boundsB);
      if (result.valid)
      {
        const QVector3D &p0 = result.centerA;
        const QVector3D &p1 = result.centerB;
        // ── Dimension line: one solid white segment (ref shows a thin solid
        // leader line between the two anchors; the old dashed line + arrowhead
        // triangles are gone).
        const float wr = 1.0f, wg = 1.0f, wb = 1.0f, wa = 1.0f;
        lineVerts.append(Vertex{p0.x(), p0.y(), p0.z(), wr, wg, wb, wa});
        lineVerts.append(Vertex{p1.x(), p1.y(), p1.z(), wr, wg, wb, wa});

        // ── Anchor discs + value label plate: camera-facing billboards built
        // from m_cameraEye (Phase 68) so they always read flat to the viewer.
        // Basis (right, up) is chosen so right x up points at the camera.
        const float kPi = 3.14159265358979f;
        auto billboardBasis = [&](const QVector3D &center, QVector3D &right,
                                  QVector3D &up) {
          QVector3D view = m_cameraEye - center;
          if (view.length() < 1e-5f)
            view = QVector3D(0, 0, 1);
          view.normalize();
          const QVector3D worldUp =
              (std::abs(view.y()) < 0.95f) ? QVector3D(0, 1, 0) : QVector3D(1, 0, 0);
          right = QVector3D::crossProduct(worldUp, view).normalized();
          up = QVector3D::crossProduct(view, right).normalized();
        };

        const float len = (p1 - p0).length();
        // Disc radius scales mildly with the anchor distance so the discs stay
        // visible without swamping small parts.
        const float discR = std::clamp(len * 0.06f, 2.5f, 10.0f);
        const int kDiscSegments = 20;
        auto appendDisc = [&](const QVector3D &center, float r,
                              float cr, float cg, float cb) {
          QVector3D right, up;
          billboardBasis(center, right, up);
          for (int s = 0; s < kDiscSegments; ++s) {
            const float a0 = float(s) * 2.0f * kPi / float(kDiscSegments);
            const float a1 = float(s + 1) * 2.0f * kPi / float(kDiscSegments);
            const QVector3D r0 =
                center + (right * std::cos(a0) + up * std::sin(a0)) * r;
            const QVector3D r1 =
                center + (right * std::cos(a1) + up * std::sin(a1)) * r;
            valueVerts.append(Vertex{center.x(), center.y(), center.z(), cr, cg, cb, wa});
            valueVerts.append(Vertex{r0.x(), r0.y(), r0.z(), cr, cg, cb, wa});
            valueVerts.append(Vertex{r1.x(), r1.y(), r1.z(), cr, cg, cb, wa});
          }
        };
        // Ref-measured anchor disc colors: teal #009688 for the first
        // selection, purple #A437A4 for the second (solid fills).
        appendDisc(p0, discR, 0.0f, 0.588f, 0.533f);
        appendDisc(p1, discR, 0.643f, 0.216f, 0.643f);

        // ── Value label plate: solid white rounded plate at the midpoint
        // (ref shows a white chip with dark text; the text itself stays in the
        // QML panel, the plate is the in-scene anchor). Corner rounding is
        // approximated with short arcs in the billboard plane.
        const QVector3D mid = (p0 + p1) * 0.5f;
        QVector3D right, up;
        billboardBasis(mid, right, up);
        const float hx = std::clamp(len * 0.10f, 5.0f, 14.0f);
        const float hy = hx * 0.45f;
        const float rr = std::min(hy * 0.5f, 2.0f);
        const int kArc = 4;
        const QVector3D corners[4] = {
            mid + right * (hx - rr) + up * (hy - rr),
            mid - right * (hx - rr) + up * (hy - rr),
            mid - right * (hx - rr) - up * (hy - rr),
            mid + right * (hx - rr) - up * (hy - rr),
        };
        QVector<QVector3D> rim;
        rim.reserve(4 * (kArc + 1));
        for (int c = 0; c < 4; ++c) {
          const float base = float(c) * kPi * 0.5f;
          for (int s = 0; s <= kArc; ++s) {
            const float ang = base + float(s) * (kPi * 0.5f) / float(kArc);
            rim.append(corners[c] + right * (std::cos(ang) * rr)
                       + up * (std::sin(ang) * rr));
          }
        }
        for (int s = 0; s < rim.size(); ++s) {
          const QVector3D &a = rim[s];
          const QVector3D &b = rim[(s + 1) % rim.size()];
          valueVerts.append(Vertex{mid.x(), mid.y(), mid.z(), 1.0f, 1.0f, 1.0f, wa});
          valueVerts.append(Vertex{a.x(), a.y(), a.z(), 1.0f, 1.0f, 1.0f, wa});
          valueVerts.append(Vertex{b.x(), b.y(), b.z(), 1.0f, 1.0f, 1.0f, wa});
        }
      }
    }
  }

  // Upload the three buffers (empty uploads are fine — vertex count stays 0).
  const quint32 lineBytes = quint32(lineVerts.size() * int(sizeof(Vertex)));
  const quint32 triBytes = quint32(triVerts.size() * int(sizeof(Vertex)));
  const quint32 valueBytes = quint32(valueVerts.size() * int(sizeof(Vertex)));
  if (!ensureBuffer(m_assemblyMeasureLineBuffer, lineBytes,
                    m_assemblyMeasureLineBufferBytes, QRhiBuffer::VertexBuffer)
      || !ensureBuffer(m_assemblyMeasureTriBuffer, triBytes,
                       m_assemblyMeasureTriBufferBytes, QRhiBuffer::VertexBuffer)
      || !ensureBuffer(m_assemblyMeasureValueBuffer, valueBytes,
                       m_assemblyMeasureValueBufferBytes, QRhiBuffer::VertexBuffer))
  {
    return false;
  }

  m_assemblyMeasureLineVertexCount = quint32(lineVerts.size());
  m_assemblyMeasureTriVertexCount = quint32(triVerts.size());
  m_assemblyMeasureValueVertexCount = quint32(valueVerts.size());
  if (m_assemblyMeasureLineBuffer && lineBytes > 0)
    updates->uploadStaticBuffer(m_assemblyMeasureLineBuffer.get(), 0, lineBytes,
                                lineVerts.constData());
  if (m_assemblyMeasureTriBuffer && triBytes > 0)
    updates->uploadStaticBuffer(m_assemblyMeasureTriBuffer.get(), 0, triBytes,
                                triVerts.constData());
  if (m_assemblyMeasureValueBuffer && valueBytes > 0)
    updates->uploadStaticBuffer(m_assemblyMeasureValueBuffer.get(), 0, valueBytes,
                                valueVerts.constData());
  m_assemblyMeasureLineBufferUploaded = true;
  m_assemblyMeasureTriBufferUploaded = true;
  m_assemblyMeasureValueBufferUploaded = true;
  return true;
}

void RhiViewportRenderer::renderAssemblyMeasureOverlay(QRhiCommandBuffer *cb)
{
  // Phase 92 (ASMMEASURE-02): draw the three overlay buffers. The dimension
  // line uses the shared line pipeline (GL_LINES, solid white); the anchor
  // discs and the white label plate use the translucent fill pipeline
  // (source-alpha blend, no depth write). Drawn after the mesh + connectors
  // so the overlay sits on top (ref 装配页_测量.png restyle).
  if (cb == nullptr)
    return;

  setSrb(cb);
  // Dimension line (white dashes).
  if (m_assemblyMeasureLineBuffer && m_assemblyMeasureLineVertexCount > 0
      && m_linePipeline)
  {
    setPipeline(cb, m_linePipeline.get());
    const QRhiCommandBuffer::VertexInput binding(m_assemblyMeasureLineBuffer.get(), 0);
    cb->setVertexInput(0, 1, &binding);
    cb->draw(m_assemblyMeasureLineVertexCount);
  }
  // Arrowheads (white triangles). Uses m_fillPipeline (raw world-space
  // triangles) — NOT m_gizmoTriPipeline, which applies a gizmoCenter+scale
  // displacement in its vertex shader and would offset the arrowheads.
  if (m_assemblyMeasureTriBuffer && m_assemblyMeasureTriVertexCount > 0
      && m_fillPipeline)
  {
    setPipeline(cb, m_fillPipeline.get());
    const QRhiCommandBuffer::VertexInput binding(m_assemblyMeasureTriBuffer.get(), 0);
    cb->setVertexInput(0, 1, &binding);
    cb->draw(m_assemblyMeasureTriVertexCount);
  }
  // Teal value box (translucent fill).
  if (m_assemblyMeasureValueBuffer && m_assemblyMeasureValueVertexCount > 0
      && m_translucentFillPipeline)
  {
    setPipeline(cb, m_translucentFillPipeline.get());
    const QRhiCommandBuffer::VertexInput binding(m_assemblyMeasureValueBuffer.get(), 0);
    cb->setVertexInput(0, 1, &binding);
    cb->draw(m_assemblyMeasureValueVertexCount);
  }
}


void RhiViewportRenderer::renderWipeTower(QRhiCommandBuffer *cb)
{
  if (cb == nullptr)
    return;
  if (!m_prepareScene.showBed() || !m_showWipeTower)
    return;
  if (m_translucentFillPipeline == nullptr || m_wipeTowerBuffer == nullptr ||
      m_wipeTowerVertexCount == 0)
    return;

  setSrb(cb, m_srb.get());
  setPipeline(cb, m_translucentFillPipeline.get());
  const QRhiCommandBuffer::VertexInput wipeBinding(m_wipeTowerBuffer.get(), 0);
  cb->setVertexInput(0, 1, &wipeBinding);
  cb->draw(m_wipeTowerVertexCount);
}

// ===========================================================================
// Phase 121 (PAINT-02/OV-03): painted-facet overlay upload + render.
//
// uploadPaintOverlayBuffer parses the m_paintOverlayData byte stream (produced
// by EditorViewModel::paintOverlayData) into GizmoVertex records with a
// per-state color, then ensureBuffer + uploadStaticBuffer. The byte stream is
// ALREADY world-transformed (the ViewModel applies rebuildWorldTransform), so
// the renderer just copies the vertices and applies the upstream Y->Qt-Z axis
// swap (the scene uses X/Z as the bed plane, Y up -- same swap as the mesh-data
// path in parsePreviewSegments).
//
// Wire format (packed, little-endian):
//   header: [int32 modeLabel, int32 triangleCount]
//   body:   triangleCount * [int32 state, float vx,vy,vz (3 verts)] (40 B/ea)
//
// Color mapping (OV-04):
//   Support/Seam Enforcer(1) = light green (0.5,1,0.5,1)
//   Support/Seam Blocker(2)  = light red  (1,0.5,0.5,1)
//   MMU ExtruderN(N in 1..16) = extrudersColors[N-1] hex -> QColor
// ===========================================================================
namespace {
struct PaintOverlayHeader
{
  qint32 modeLabel;
  qint32 triangleCount;
};
struct PaintOverlayTri
{
  qint32 state;
  float verts[9]; // 3 verts x (x,y,z)
};
} // namespace

bool RhiViewportRenderer::uploadPaintOverlayBuffer(QRhiResourceUpdateBatch *updates)
{
  if (updates == nullptr || rhi() == nullptr)
    return false;
  if (m_paintOverlayBufferUploaded)
    return true;

  QVector<Vertex> vertices;
  m_paintOverlayModeLabel = 0;
  if (m_paintOverlayData.size() >= int(sizeof(PaintOverlayHeader)))
  {
    const auto *hdr = reinterpret_cast<const PaintOverlayHeader *>(
        m_paintOverlayData.constData());
    m_paintOverlayModeLabel = hdr->modeLabel;
    const bool mmuMode = (hdr->modeLabel == 3) || (m_gizmoMode == 10);
    const qint32 triCount = hdr->triangleCount;
    const qint64 expected = qint64(sizeof(PaintOverlayHeader))
                            + qint64(triCount) * qint64(sizeof(PaintOverlayTri));
    if (triCount > 0 && m_paintOverlayData.size() >= expected)
    {
      const auto *tris = reinterpret_cast<const PaintOverlayTri *>(
          m_paintOverlayData.constData() + sizeof(PaintOverlayHeader));
      vertices.reserve(int(triCount) * 3);
      for (qint32 t = 0; t < triCount; ++t)
      {
        float color[4];
        GizmoGeometry::resolvePaintStateColor(
            int(tris[t].state), m_extrudersColors, mmuMode, color);
        for (int v = 0; v < 3; ++v)
        {
          Vertex gv;
          gv.x = tris[t].verts[v * 3 + 0];
          gv.y = tris[t].verts[v * 3 + 1];
          gv.z = tris[t].verts[v * 3 + 2];
          gv.r = color[0];
          gv.g = color[1];
          gv.b = color[2];
          gv.a = color[3];
          vertices.append(gv);
        }
      }
    }
  }

  const quint32 byteSize = quint32(vertices.size() * int(sizeof(Vertex)));
  if (byteSize > 0
      && !ensureDynamicBuffer(m_paintOverlayBuffer, byteSize,
                              m_paintOverlayBufferBytes,
                              QRhiBuffer::VertexBuffer))
    return false;

  m_paintOverlayVertexCount = quint32(vertices.size());
  if (m_paintOverlayBuffer && byteSize > 0)
  {
    updates->updateDynamicBuffer(m_paintOverlayBuffer.get(), 0, byteSize,
                                 vertices.constData());
  }
  m_paintOverlayBufferUploaded = true;
  return true;
}

void RhiViewportRenderer::renderPaintOverlay(QRhiCommandBuffer *cb)
{
  if (cb == nullptr)
    return;
  // Support (6) / Seam (7) / MMU (10) / FuzzySkin (20, Batch 4B) /
  // TextureDisplacement (22, the B5-A mask overlay
  // rides modeLabel 5) draw only in their gizmo modes; persistent MMU
  // overlays (modeLabel == 3) remain visible across all objects in normal
  // view.
  const bool paintGizmoActive = RhiViewport::isPaintGizmoMode(m_gizmoMode);
  if (!paintGizmoActive && m_paintOverlayModeLabel != 3)
    return;
  if (m_paintOverlayBuffer == nullptr || m_paintOverlayVertexCount == 0)
    return;

  if (ensurePaintOverlayPipeline() && m_paintOverlayPipeline != nullptr)
  {
    QRhiShaderResourceBindings *srb =
        m_paintOverlaySrb ? m_paintOverlaySrb.get() : m_srb.get();
    setPipeline(cb, m_paintOverlayPipeline.get(), srb);
  }
  else if (m_fillPipeline != nullptr)
  {
    setSrb(cb, m_srb.get());
    setPipeline(cb, m_fillPipeline.get());
  }
  else
  {
    return;
  }
  const QRhiCommandBuffer::VertexInput binding(m_paintOverlayBuffer.get(), 0);
  cb->setVertexInput(0, 1, &binding);
  cb->draw(m_paintOverlayVertexCount);
}

// ===========================================================================
// Phase HOLLOW: drain-hole marker disc upload + render.
//
// EditorViewModel::hollowMarkerData packs: a 4-byte uint32 vertex count
// followed by N GizmoVertex (7 floats: x,y,z,r,g,b,a) in libslic3r world
// space. The renderer swaps Y/Z to scene space (same as paint overlay) and
// uploads into m_hollowMarkerBuffer. Render uses the translucent fill pipeline
// (depth test, no depth write) so the semi-transparent red discs do not
// occlude the mesh beneath. Gated to GizmoHollow (mode 8).
// ===========================================================================
bool RhiViewportRenderer::uploadHollowMarkerBuffer(QRhiResourceUpdateBatch *updates)
{
  if (updates == nullptr || rhi() == nullptr)
    return false;
  if (m_hollowMarkerBufferUploaded)
    return true;

  QVector<Vertex> vertices;
  // Header: uint32 vertex count (little-endian), then raw GizmoVertex stream.
  if (m_hollowMarkerData.size() >= 4) {
    quint32 count = 0;
    std::memcpy(&count, m_hollowMarkerData.constData(), 4);
    const qint64 expected = 4 + qint64(count) * qint64(sizeof(GizmoVertex));
    if (count > 0 && m_hollowMarkerData.size() >= expected) {
      const auto *gv = reinterpret_cast<const GizmoVertex *>(
          m_hollowMarkerData.constData() + 4);
      vertices.reserve(int(count));
      for (quint32 i = 0; i < count; ++i) {
        Vertex v;
        // S4 re-review fix: the marker stream is already in the rendered
        // world frame (shared pick/render chain lift in
        // EditorViewModel::rebuildHollowMarkerData) -- upload verbatim, same
        // as buildModelVertices. The retired (X,Y,Z)->(X,Z,Y) swap drew the
        // markers off the mesh.
        v.x = gv[i].x;
        v.y = gv[i].y;
        v.z = gv[i].z;
        v.r = gv[i].r;
        v.g = gv[i].g;
        v.b = gv[i].b;
        v.a = gv[i].a;
        vertices.append(v);
      }
    }
  }

  const quint32 byteSize = quint32(vertices.size() * int(sizeof(Vertex)));
  if (!ensureBuffer(m_hollowMarkerBuffer, byteSize, m_hollowMarkerBufferBytes,
                    QRhiBuffer::VertexBuffer))
    return false;

  m_hollowMarkerVertexCount = quint32(vertices.size());
  if (m_hollowMarkerBuffer && byteSize > 0) {
    updates->uploadStaticBuffer(m_hollowMarkerBuffer.get(), 0, byteSize,
                                vertices.constData());
  }
  m_hollowMarkerBufferUploaded = true;
  return true;
}

void RhiViewportRenderer::renderHollowMarkers(QRhiCommandBuffer *cb)
{
  if (cb == nullptr)
    return;
  // Gate to the hollow gizmo only (对齐上游 GLGizmoHollow active render).
  if (m_gizmoMode != 8)
    return;
  if (m_translucentFillPipeline == nullptr || m_hollowMarkerBuffer == nullptr ||
      m_hollowMarkerVertexCount == 0)
    return;

  setSrb(cb, m_srb.get());
  // Translucent fill: depth-tested, no depth write (discs don't occlude mesh).
  setPipeline(cb, m_translucentFillPipeline.get());
  const QRhiCommandBuffer::VertexInput binding(m_hollowMarkerBuffer.get(), 0);
  cb->setVertexInput(0, 1, &binding);
  cb->draw(m_hollowMarkerVertexCount);
}

// AU-3: brim-ear marker upload + render (mirror of hollow markers above).
bool RhiViewportRenderer::uploadBrimEarsMarkerBuffer(QRhiResourceUpdateBatch *updates)
{
  if (updates == nullptr || rhi() == nullptr)
    return false;
  if (m_brimEarsMarkerBufferUploaded)
    return true;

  QVector<Vertex> vertices;
  // Header: uint32 vertex count (little-endian), then raw GizmoVertex stream.
  if (m_brimEarsMarkerData.size() >= 4) {
    quint32 count = 0;
    std::memcpy(&count, m_brimEarsMarkerData.constData(), 4);
    const qint64 expected = 4 + qint64(count) * qint64(sizeof(GizmoVertex));
    if (count > 0 && m_brimEarsMarkerData.size() >= expected) {
      const auto *gv = reinterpret_cast<const GizmoVertex *>(
          m_brimEarsMarkerData.constData() + 4);
      vertices.reserve(int(count));
      for (quint32 i = 0; i < count; ++i) {
        Vertex v;
        // S4 re-review fix: the marker stream is already in the rendered
        // world frame (shared pick/render chain lift in
        // EditorViewModel::rebuildHollowMarkerData) -- upload verbatim, same
        // as buildModelVertices. The retired (X,Y,Z)->(X,Z,Y) swap drew the
        // markers off the mesh.
        v.x = gv[i].x;
        v.y = gv[i].y;
        v.z = gv[i].z;
        v.r = gv[i].r;
        v.g = gv[i].g;
        v.b = gv[i].b;
        v.a = gv[i].a;
        vertices.append(v);
      }
    }
  }

  const quint32 byteSize = quint32(vertices.size() * int(sizeof(Vertex)));
  if (!ensureBuffer(m_brimEarsMarkerBuffer, byteSize, m_brimEarsMarkerBufferBytes,
                    QRhiBuffer::VertexBuffer))
    return false;

  m_brimEarsMarkerVertexCount = quint32(vertices.size());
  if (m_brimEarsMarkerBuffer && byteSize > 0) {
    updates->uploadStaticBuffer(m_brimEarsMarkerBuffer.get(), 0, byteSize,
                                vertices.constData());
  }
  m_brimEarsMarkerBufferUploaded = true;
  return true;
}

void RhiViewportRenderer::renderBrimEarsMarkers(QRhiCommandBuffer *cb)
{
  if (cb == nullptr)
    return;
  // Gate to the BrimEars gizmo only (对齐上游 GLGizmoBrimEars active render).
  if (m_gizmoMode != 21)
    return;
  if (m_translucentFillPipeline == nullptr || m_brimEarsMarkerBuffer == nullptr ||
      m_brimEarsMarkerVertexCount == 0)
    return;

  setSrb(cb, m_srb.get());
  // Translucent fill: depth-tested, no depth write (discs don't occlude mesh).
  setPipeline(cb, m_translucentFillPipeline.get());
  const QRhiCommandBuffer::VertexInput binding(m_brimEarsMarkerBuffer.get(), 0);
  cb->setVertexInput(0, 1, &binding);
  cb->draw(m_brimEarsMarkerVertexCount);
}

bool RhiViewportRenderer::uploadVariableLayerHeightOverlay(QRhiResourceUpdateBatch *updates)
{
  if (updates == nullptr || rhi() == nullptr)
    return false;
  if (m_variableLayerHeightOverlayUploaded)
    return true;
  QVector<Vertex> vertices;
  if (m_gizmoMode == 23 && !m_variableLayerHeightOverlayData.isEmpty()) {
    const int selectedSourceObjectIndex = m_prepareScene.selectedSourceObjectIndex();
    PrepareSceneData::ModelBounds b;
    bool found = false;
    for (const PrepareSceneData::ModelBatch &batch : m_prepareScene.modelBatches()) {
      if (batch.sourceObjectIndex != selectedSourceObjectIndex) continue;
      if (!found) { b = batch.bounds; found = true; }
      else {
        b.minX = std::min(b.minX, batch.bounds.minX); b.minY = std::min(b.minY, batch.bounds.minY); b.minZ = std::min(b.minZ, batch.bounds.minZ);
        b.maxX = std::max(b.maxX, batch.bounds.maxX); b.maxY = std::max(b.maxY, batch.bounds.maxY); b.maxZ = std::max(b.maxZ, batch.bounds.maxZ);
      }
    }
    if (found) {
      const float pad = 1.2f;
      const float x0=b.minX-pad, x1=b.maxX+pad, z0=b.minY-pad, z1=b.maxY+pad;
      auto quad=[&](float ax,float ay,float az,float bx,float by,float bz,float cx,float cy,float cz,float dx,float dy,float dz,float r,float g,float bl,float a){
        Vertex v1{ax,ay,az,r,g,bl,a}; Vertex v2{bx,by,bz,r,g,bl,a}; Vertex v3{cx,cy,cz,r,g,bl,a}; Vertex v4{dx,dy,dz,r,g,bl,a};
        vertices.append(v1); vertices.append(v2); vertices.append(v3); vertices.append(v1); vertices.append(v3); vertices.append(v4);
      };
      for (const QVariant &v : m_variableLayerHeightOverlayData) {
        const QVariantMap m = v.toMap();
        const float y = float(m.value("z").toDouble()); // object Z -> GL Y
        QColor c(m.value("color").toString());
        float r=c.redF(), g=c.greenF(), bl=c.blueF(), a=0.22f;
        const float y0b = y - 0.03f, y1b = y + 0.03f;
        quad(x0,y0b,z0, x1,y0b,z0, x1,y0b,z1, x0,y0b,z1, r,g,bl,a);
        quad(x0,y1b,z0, x1,y1b,z0, x1,y1b,z1, x0,y1b,z1, r,g,bl,a);
      }
    }
  }
  const quint32 byteSize = quint32(vertices.size() * int(sizeof(Vertex)));
  if (!ensureBuffer(m_variableLayerHeightOverlayBuffer, byteSize, m_variableLayerHeightOverlayBufferBytes, QRhiBuffer::VertexBuffer))
    return false;
  m_variableLayerHeightOverlayVertexCount = quint32(vertices.size());
  if (m_variableLayerHeightOverlayBuffer && byteSize > 0)
    updates->uploadStaticBuffer(m_variableLayerHeightOverlayBuffer.get(), 0, byteSize, vertices.constData());
  m_variableLayerHeightOverlayUploaded = true;
  return true;
}

void RhiViewportRenderer::renderVariableLayerHeightOverlay(QRhiCommandBuffer *cb)
{
  if (cb == nullptr || m_gizmoMode != 23) return;
  if (m_translucentFillPipeline == nullptr || m_variableLayerHeightOverlayBuffer == nullptr || m_variableLayerHeightOverlayVertexCount == 0)
    return;
  setSrb(cb, m_srb.get());
  setPipeline(cb, m_translucentFillPipeline.get());
  const QRhiCommandBuffer::VertexInput binding(m_variableLayerHeightOverlayBuffer.get(), 0);
  cb->setVertexInput(0, 1, &binding);
  cb->draw(m_variableLayerHeightOverlayVertexCount);
}


// ===========================================================================
// v5.13: cut connector-pin marker upload + render.
// Same packed format as the hollow markers ([uint32 count][GizmoVertex...]);
// since S4 the stream is already in the rendered world frame and uploads
// verbatim (re-review fix). Gated to GizmoCut (mode 5); translucent fill so
// pins don't occlude the mesh.
// ===========================================================================
bool RhiViewportRenderer::uploadAdvancedCutMarkerBuffer(QRhiResourceUpdateBatch *updates)
{
  if (updates == nullptr || rhi() == nullptr)
    return false;
  if (m_advancedCutMarkerBufferUploaded)
    return true;

  QVector<Vertex> vertices;
  if (m_advancedCutMarkerData.size() >= 4) {
    quint32 count = 0;
    std::memcpy(&count, m_advancedCutMarkerData.constData(), 4);
    const qint64 expected = 4 + qint64(count) * qint64(sizeof(GizmoVertex));
    if (count > 0 && m_advancedCutMarkerData.size() >= expected) {
      const auto *gv = reinterpret_cast<const GizmoVertex *>(
          m_advancedCutMarkerData.constData() + 4);
      vertices.reserve(int(count));
      for (quint32 i = 0; i < count; ++i) {
        Vertex v;
        // S4 re-review fix: already in the rendered world frame (shared chain
        // lift in EditorViewModel::rebuildAdvancedCutConnectorMarkers) --
        // upload verbatim, same as buildModelVertices.
        v.x = gv[i].x;
        v.y = gv[i].y;
        v.z = gv[i].z;
        v.r = gv[i].r;
        v.g = gv[i].g;
        v.b = gv[i].b;
        v.a = gv[i].a;
        vertices.append(v);
      }
    }
  }

  const quint32 byteSize = quint32(vertices.size() * int(sizeof(Vertex)));
  if (!ensureBuffer(m_advancedCutMarkerBuffer, byteSize, m_advancedCutMarkerBufferBytes,
                    QRhiBuffer::VertexBuffer))
    return false;

  m_advancedCutMarkerVertexCount = quint32(vertices.size());
  if (m_advancedCutMarkerBuffer && byteSize > 0) {
    updates->uploadStaticBuffer(m_advancedCutMarkerBuffer.get(), 0, byteSize,
                                vertices.constData());
  }
  m_advancedCutMarkerBufferUploaded = true;
  return true;
}

void RhiViewportRenderer::renderAdvancedCutMarkers(QRhiCommandBuffer *cb)
{
  if (cb == nullptr)
    return;
  // Gate to the unified cut gizmo (mode 5); the marker stream is only
  // populated while connector pins exist.
  if (m_gizmoMode != 5)
    return;
  if (m_translucentFillPipeline == nullptr || m_advancedCutMarkerBuffer == nullptr ||
      m_advancedCutMarkerVertexCount == 0)
    return;

  setSrb(cb, m_srb.get());
  setPipeline(cb, m_translucentFillPipeline.get());
  const QRhiCommandBuffer::VertexInput binding(m_advancedCutMarkerBuffer.get(), 0);
  cb->setVertexInput(0, 1, &binding);
  cb->draw(m_advancedCutMarkerVertexCount);
}

// ===========================================================================
// 5.2 batch B6: contour part overlay upload + render. Same packed format as
// the marker streams ([uint32 count][GizmoVertex...]); the VM emits the
// split parts already in the rendered scene frame (AXES-ROT lift), so the
// upload is verbatim. Translucent fill so the overlay tints the mesh
// without occluding it (the upstream gizmo draws the colored parts the
// same way, GLGizmoCut.cpp PartSelection::render).
// ===========================================================================
bool RhiViewportRenderer::uploadCutContourOverlayBuffer(QRhiResourceUpdateBatch *updates)
{
  if (updates == nullptr || rhi() == nullptr)
    return false;
  if (m_cutContourOverlayBufferUploaded)
    return true;

  QVector<Vertex> vertices;
  if (m_cutContourOverlayData.size() >= 4) {
    quint32 count = 0;
    std::memcpy(&count, m_cutContourOverlayData.constData(), 4);
    const qint64 expected = 4 + qint64(count) * qint64(sizeof(GizmoVertex));
    if (count > 0 && m_cutContourOverlayData.size() >= expected) {
      const auto *gv = reinterpret_cast<const GizmoVertex *>(
          m_cutContourOverlayData.constData() + 4);
      vertices.reserve(int(count));
      for (quint32 i = 0; i < count; ++i) {
        Vertex v;
        v.x = gv[i].x;
        v.y = gv[i].y;
        v.z = gv[i].z;
        v.r = gv[i].r;
        v.g = gv[i].g;
        v.b = gv[i].b;
        v.a = gv[i].a;
        vertices.append(v);
      }
    }
  }

  const quint32 byteSize = quint32(vertices.size() * int(sizeof(Vertex)));
  if (!ensureBuffer(m_cutContourOverlayBuffer, byteSize, m_cutContourOverlayBufferBytes,
                    QRhiBuffer::VertexBuffer))
    return false;

  m_cutContourOverlayVertexCount = quint32(vertices.size());
  if (m_cutContourOverlayBuffer && byteSize > 0) {
    updates->uploadStaticBuffer(m_cutContourOverlayBuffer.get(), 0, byteSize,
                                vertices.constData());
  }
  m_cutContourOverlayBufferUploaded = true;
  return true;
}

void RhiViewportRenderer::renderCutContourOverlay(QRhiCommandBuffer *cb)
{
  if (cb == nullptr)
    return;
  // Gate to the unified cut gizmo (mode 5); the stream is only populated
  // while a contour selection is live.
  if (m_gizmoMode != 5)
    return;
  if (m_translucentFillPipeline == nullptr || m_cutContourOverlayBuffer == nullptr ||
      m_cutContourOverlayVertexCount == 0)
    return;

  setSrb(cb, m_srb.get());
  setPipeline(cb, m_translucentFillPipeline.get());
  const QRhiCommandBuffer::VertexInput binding(m_cutContourOverlayBuffer.get(), 0);
  cb->setVertexInput(0, 1, &binding);
  cb->draw(m_cutContourOverlayVertexCount);
}

// ===========================================================================
// Phase 240 (GIZ-05): measure overlay lines. Parses the
// [int32 segmentCount][x,y,z pair]* stream from
// EditorViewModel::measureOverlayData into a GizmoVertex line soup (white,
// matching the assembly-measure dimension line color) and renders it with the
// shared line pipeline while gizmoMode == GizmoMeasure (3).
// ===========================================================================
bool RhiViewportRenderer::uploadMeasureOverlayBuffer(QRhiResourceUpdateBatch *updates)
{
  if (updates == nullptr || rhi() == nullptr)
    return false;
  if (m_measureOverlayBufferUploaded)
    return true;

  QVector<Vertex> vertices;
  if (m_measureOverlayData.size() >= 4) {
    qint32 segmentCount = 0;
    std::memcpy(&segmentCount, m_measureOverlayData.constData(), 4);
    const qint64 expected = 4 + qint64(segmentCount) * 6 * qint64(sizeof(float));
    if (segmentCount > 0 && m_measureOverlayData.size() >= expected) {
      const auto *coords = reinterpret_cast<const float *>(
          m_measureOverlayData.constData() + 4);
      vertices.reserve(segmentCount * 2);
      for (qint32 s = 0; s < segmentCount; ++s) {
        for (int e = 0; e < 2; ++e) {
          const float *c = coords + (qint64(s) * 2 + e) * 3;
          Vertex v;
          // libslic3r world (X,Y,Z) -> scene (X,Z,Y).
          v.x = c[0];
          v.y = c[2];
          v.z = c[1];
          v.r = 1.f;
          v.g = 1.f;
          v.b = 1.f;
          v.a = 1.f;
          vertices.append(v);
        }
      }
    }
  }

  const quint32 byteSize = quint32(vertices.size() * int(sizeof(Vertex)));
  if (!ensureBuffer(m_measureOverlayBuffer, byteSize, m_measureOverlayBufferBytes,
                    QRhiBuffer::VertexBuffer))
    return false;

  m_measureOverlayVertexCount = quint32(vertices.size());
  if (m_measureOverlayBuffer && byteSize > 0) {
    updates->uploadStaticBuffer(m_measureOverlayBuffer.get(), 0, byteSize,
                                vertices.constData());
  }
  m_measureOverlayBufferUploaded = true;
  return true;
}

void RhiViewportRenderer::renderMeasureOverlay(QRhiCommandBuffer *cb)
{
  if (cb == nullptr)
    return;
  // Gate to the Measure gizmo only (mode 3).
  if (m_gizmoMode != 3)
    return;
  if (m_linePipeline == nullptr || m_measureOverlayBuffer == nullptr ||
      m_measureOverlayVertexCount == 0)
    return;

  setSrb(cb, m_srb.get());
  setPipeline(cb, m_linePipeline.get());
  const QRhiCommandBuffer::VertexInput binding(m_measureOverlayBuffer.get(), 0);
  cb->setVertexInput(0, 1, &binding);
  cb->draw(m_measureOverlayVertexCount);
}


// ===========================================================================
// Phase 121 (PAINT-03/OV-05): brush sphere cursor.
//
// Use the same mesh hit as the painter. Screen coordinates alone cannot
// distinguish the visible surface from clipped geometry or empty space.
//
// Color (OV-05): left-button blue (0,0,1,0.25), right-button red (1,0,0,0.25),
// hover black (0,0,0,0.25). brushButtonState < 0 hides the cursor entirely.
// ===========================================================================
bool RhiViewportRenderer::uploadBrushCursorBuffer(QRhiResourceUpdateBatch *updates)
{
  if (updates == nullptr || rhi() == nullptr)
    return false;

  // Determine the cursor color from the button state.
  float color[4] = {0.f, 0.f, 0.f, 0.25f}; // hover black (default)
  if (m_brushButtonState == 1)             // left -> blue
  {
    color[2] = 1.0f;
  }
  else if (m_brushButtonState == 2)        // right -> red
  {
    color[0] = 1.0f;
  }

  // The sync pass already keyed this upload on the live mesh hit. As in
  // GLGizmoPainterBase::render_cursor, a miss must leave no cursor.
  QVector<Vertex> vertices;
  const bool heightRangeMode = (m_gizmoMode == 10 && m_mmuPaintTool == 4);
  if (m_brushCursorHasHit && m_brushButtonState >= 0
      && (heightRangeMode || (m_brushRadius > 0.f && m_brushCursorType >= 0 && m_brushCursorType <= 1)))
  {
    const QVector3D &center = m_brushCursorWorldHit;
    const QVector3D &normal = m_brushCursorWorldNormal;
    if (heightRangeMode)
    {
      const QList<int> sel = effectiveSelectedSourceIndices();
      bool hasBox = false;
      QVector3D bMin, bMax;
      for (const PrepareSceneData::ModelBatch &batch : m_prepareScene.modelBatches())
      {
        if (!sel.isEmpty() && !sel.contains(batch.sourceObjectIndex))
          continue;
        const QVector3D lo(batch.bounds.minX, batch.bounds.minY, batch.bounds.minZ);
        const QVector3D hi(batch.bounds.maxX, batch.bounds.maxY, batch.bounds.maxZ);
        if (!hasBox) {
          bMin = lo; bMax = hi; hasBox = true;
        } else {
          bMin.setX(std::min(bMin.x(), lo.x()));
          bMin.setY(std::min(bMin.y(), lo.y()));
          bMin.setZ(std::min(bMin.z(), lo.z()));
          bMax.setX(std::max(bMax.x(), hi.x()));
          bMax.setY(std::max(bMax.y(), hi.y()));
          bMax.setZ(std::max(bMax.z(), hi.z()));
        }
      }
      if (hasBox)
      {
        vertices = GizmoGeometry::buildHeightRangeBandVertices(
            bMin, bMax, center.y(), float(m_brushHeightRange), color);
      }
    }
    else if (m_brushCursorType == 0)
    {
      vertices = GizmoGeometry::buildBrushCircleVertices(
          center, normal, m_brushRadius, color);
    }
    else
    {
      vertices = GizmoGeometry::buildBrushSphereVertices(
          center, m_brushRadius, color);
    }
  }

  const quint32 byteSize = quint32(vertices.size() * int(sizeof(Vertex)));
  if (byteSize > 0
      && !ensureDynamicBuffer(m_brushCursorBuffer, byteSize,
                              m_brushCursorBufferBytes,
                              QRhiBuffer::VertexBuffer))
    return false;

  m_brushCursorVertexCount = quint32(vertices.size());
  if (m_brushCursorBuffer && byteSize > 0)
  {
    updates->updateDynamicBuffer(m_brushCursorBuffer.get(), 0, byteSize,
                                 vertices.constData());
  }
  return true;
}

// ── v5.16 (NAVIGATOR): bottom-left 3D navigator cube pass ──
// Upstream GLCanvas3D::_render_3d_navigator (GLCanvas3D.cpp:5669-5733) hosts
// ImGuizmo::ViewManipulate (ImGuizmo.cpp:2779-3140). This port draws the cube
// in overlay pixel space: a dedicated ortho uniform replaces the scene camera
// MVP, depth testing is off, faces are blended, and only the 3 camera-facing
// cube faces are emitted (upstream back-face culling, ImGuizmo.cpp:2878-2880).

bool RhiViewportRenderer::uploadNavigatorBuffer(QRhiResourceUpdateBatch *updates)
{
  if (updates == nullptr || rhi() == nullptr)
    return false;
  if (!m_navigatorEnabled) {
    m_navigatorFillVertexCount = 0;
    return true;
  }
  if (renderTarget() == nullptr)
    return false;

  const QSize px = renderTarget()->pixelSize();
  const NavigatorCube::CameraBasis basis = NavigatorCube::cameraBasis(m_cameraView);
  // S2: the DirtyNavigator bit is the rebuild key, armed from two sources —
  // synchronize() compares the mirrored local inputs (rect/hover/enabled),
  // and uploadChannelsForCanvas projects the camera feed (kCameraFeedMask:
  // view/MVP/eye changes) onto the bit on BOTH canvases, because this
  // function consumes m_cameraView (cameraBasis) and m_cameraMvp (the
  // inverse projection below). A dispatched upload always rebuilds. The
  // former m_navigatorLast* per-frame cache is retired with it.

  const NavigatorCube::RectF rect = m_navigatorRect;

  // v5.16 (NAVIGATOR): project the overlay pixel positions into world space
  // through the inverse scene MVP and draw through the verified translucent
  // scene pipeline (m_srb camera uniform). This mirrors how upstream ImGui
  // feeds ImGuizmo positions through the same canvas the scene uses.
  // The matrix MUST match the render-side camera UBO pack exactly (including
  // the QQuickRhiItem presentation flip folded into uploadCameraUniform), so
  // the unproject -> re-render round trip lands the cube at the requested
  // pixels with its world-anchored face orientation.
  static const QMatrix4x4 kPresentationFlipY = QMatrix4x4(1.0f, 0.0f, 0.0f, 0.0f,
                                                          0.0f, -1.0f, 0.0f, 0.0f,
                                                          0.0f, 0.0f, 1.0f, 0.0f,
                                                          0.0f, 0.0f, 0.0f, 1.0f);
  const QMatrix4x4 full = kPresentationFlipY * rhi()->clipSpaceCorrMatrix() * m_cameraMvp;
  const QMatrix4x4 inv = full.inverted();
  // Pixel -> clip: the unproject/re-render round trip is exactly
  // self-consistent under whatever row convention this uses (the same `full`
  // is bound for the draw), so the cube always lands on the requested rect.
  const auto toWorld = [&inv, &px](const QPointF &p) {
    QVector4D clip(float(p.x()) / float(std::max(1, px.width())) * 2.0f - 1.0f,
                   float(p.y()) / float(std::max(1, px.height())) * 2.0f - 1.0f,
                   0.5f, 1.0f);
    const QVector4D w = inv * clip;
    return QVector3D(w.x() / w.w(), w.y() / w.w(), w.z() / w.w());
  };

  QVector<Vertex> fill;
  const auto push = [&toWorld, &fill](const QPointF &p, float r, float g, float b, float a) {
    const QVector3D wp = toWorld(p);
    fill.append(Vertex{wp.x(), wp.y(), wp.z(), r, g, b, a});
  };

  // Background quad (upstream AddRectFilled with 0x00101010, effectively
  // invisible -- kept for parity).
  push(QPointF(rect.x, rect.y),
       NavigatorCube::kBackgroundR, NavigatorCube::kBackgroundG,
       NavigatorCube::kBackgroundB, NavigatorCube::kBackgroundA);
  push(QPointF(rect.x + rect.w, rect.y),
       NavigatorCube::kBackgroundR, NavigatorCube::kBackgroundG,
       NavigatorCube::kBackgroundB, NavigatorCube::kBackgroundA);
  push(QPointF(rect.x + rect.w, rect.y + rect.h),
       NavigatorCube::kBackgroundR, NavigatorCube::kBackgroundG,
       NavigatorCube::kBackgroundB, NavigatorCube::kBackgroundA);
  push(QPointF(rect.x, rect.y),
       NavigatorCube::kBackgroundR, NavigatorCube::kBackgroundG,
       NavigatorCube::kBackgroundB, NavigatorCube::kBackgroundA);
  push(QPointF(rect.x + rect.w, rect.y + rect.h),
       NavigatorCube::kBackgroundR, NavigatorCube::kBackgroundG,
       NavigatorCube::kBackgroundB, NavigatorCube::kBackgroundA);
  push(QPointF(rect.x, rect.y + rect.h),
       NavigatorCube::kBackgroundR, NavigatorCube::kBackgroundG,
       NavigatorCube::kBackgroundB, NavigatorCube::kBackgroundA);

  // Modern studio-matte ViewCube palette adapting to Light/Dark app theme.
  const bool darkCanvas = ThemeState::instance().isDark();
  const QVector3D normals[6] = {
      QVector3D(1, 0, 0), QVector3D(-1, 0, 0), QVector3D(0, 1, 0),
      QVector3D(0, -1, 0), QVector3D(0, 0, 1), QVector3D(0, 0, -1)};
  const QVector3D axes[3] = {
      QVector3D(1, 0, 0), QVector3D(0, 1, 0), QVector3D(0, 0, 1)};
  const float baseR = darkCanvas ? 0.39f : 0.96f;
  const float baseG = darkCanvas ? 0.41f : 0.97f;
  const float baseB = darkCanvas ? 0.45f : 0.99f;
  const float faceAlpha = 0.96f;
  const float edgeR = darkCanvas ? 0.74f : 0.65f;
  const float edgeG = darkCanvas ? 0.78f : 0.69f;
  const float edgeB = darkCanvas ? 0.84f : 0.75f;
  const float edgeA = darkCanvas ? 0.28f : 0.72f;
  const float hoverR = 0.14f;
  const float hoverG = 0.78f;
  const float hoverB = 0.44f;
  const float hoverA = 0.92f;

  // Slic3r-convention axes originating from front-bottom-left corner (-0.5,-0.5,+0.5):
  //   X (+1, 0, 0) -> modern coral red (#E04F54)
  //   Y ( 0, 0,-1) -> modern emerald green (#2EB86E, slic3r +Y = scene -Z)
  //   Z ( 0,+1, 0) -> modern azure blue (#3D85EB, slic3r +Z = scene +Y)
  struct NavAxisDef {
    QVector3D dir;
    QVector3D faceA;
    QVector3D faceB;
    float r, g, b;
  };
  const QVector3D corner(-0.5f, -0.5f, 0.5f);
  const NavAxisDef navAxes[3] = {
      {QVector3D(1, 0, 0), QVector3D(0, -1, 0), QVector3D(0, 0, 1), 0.88f, 0.31f, 0.33f},
      {QVector3D(0, 0, -1), QVector3D(-1, 0, 0), QVector3D(0, -1, 0), 0.18f, 0.72f, 0.43f},
      {QVector3D(0, 1, 0), QVector3D(-1, 0, 0), QVector3D(0, 0, 1), 0.24f, 0.52f, 0.92f},
  };
  auto isAxisVisible = [&](const NavAxisDef &a) {
    return QVector3D::dotProduct(a.faceA, basis.forward) < 0.0f
        || QVector3D::dotProduct(a.faceB, basis.forward) < 0.0f;
  };
  auto emitAxis = [&](const NavAxisDef &a, float alpha) {
    const QPointF basePx = NavigatorCube::projectToRect(corner, basis, rect);
    const QPointF tipPx = NavigatorCube::projectToRect(corner + a.dir * 1.08f, basis, rect);
    const QPointF dir(basePx - tipPx);
    const float len = float(std::hypot(dir.x(), dir.y()));
    if (len <= 1.0f)
      return;
    const float scale = rect.w / NavigatorCube::kRectSizePx;
    const float thickness = 1.9f * scale;
    const float headLen = 5.6f * scale;
    const float headHalfW = 2.8f * scale;
    const QPointF unit(-dir.x() / len, -dir.y() / len);
    const QPointF shaftOrt(-unit.y(), unit.x());
    const QPointF o0(shaftOrt.x() * (thickness * 0.5f), shaftOrt.y() * (thickness * 0.5f));
    const QPointF shaftEnd(tipPx.x() - unit.x() * headLen,
                           tipPx.y() - unit.y() * headLen);
    push(QPointF(basePx.x() + o0.x(), basePx.y() + o0.y()), a.r, a.g, a.b, alpha);
    push(QPointF(basePx.x() - o0.x(), basePx.y() - o0.y()), a.r, a.g, a.b, alpha);
    push(QPointF(shaftEnd.x() + o0.x(), shaftEnd.y() + o0.y()), a.r, a.g, a.b, alpha);
    push(QPointF(basePx.x() + o0.x(), basePx.y() + o0.y()), a.r, a.g, a.b, alpha);
    push(QPointF(shaftEnd.x() + o0.x(), shaftEnd.y() + o0.y()), a.r, a.g, a.b, alpha);
    push(QPointF(shaftEnd.x() - o0.x(), shaftEnd.y() - o0.y()), a.r, a.g, a.b, alpha);
    const QPointF headBase(tipPx.x() - unit.x() * headLen,
                           tipPx.y() - unit.y() * headLen);
    const QPointF hOrt(shaftOrt.x() * headHalfW, shaftOrt.y() * headHalfW);
    push(tipPx, a.r, a.g, a.b, alpha);
    push(QPointF(headBase.x() + hOrt.x(), headBase.y() + hOrt.y()), a.r, a.g, a.b, alpha);
    push(QPointF(headBase.x() - hOrt.x(), headBase.y() - hOrt.y()), a.r, a.g, a.b, alpha);
  };

  // Draw occluded back-side axes BEFORE the cube so opaque cube faces hide them cleanly.
  for (const NavAxisDef &a : navAxes) {
    if (!isAxisVisible(a))
      emitAxis(a, 0.22f);
  }

  // Soft directional key light giving crisp 3-tone matte separation across visible faces.
  const QVector3D lightDir = QVector3D(0.28f, 0.86f, 0.42f).normalized();
  for (const QVector3D &n : normals) {
    if (QVector3D::dotProduct(n, basis.forward) >= 0.0f)
      continue;
    int axisIdx = 0;
    if (qAbs(n.y()) > 0.5f) axisIdx = 1;
    else if (qAbs(n.z()) > 0.5f) axisIdx = 2;
    const QVector3D u = axes[(axisIdx + 1) % 3];
    const QVector3D v = axes[(axisIdx + 2) % 3];
    const bool hovered = m_navigatorHoverBox >= 0
        && QVector3D::dotProduct(n, m_navigatorHoverFaceNormal) > 0.9f;
    const float ndl = std::max(0.0f, QVector3D::dotProduct(n, lightDir));
    const float shade = darkCanvas ? (0.64f + 0.36f * ndl) : (0.79f + 0.21f * ndl);
    const float fr = hovered ? hoverR : std::min(1.0f, baseR * shade);
    const float fg = hovered ? hoverG : std::min(1.0f, baseG * shade);
    const float fb = hovered ? hoverB : std::min(1.0f, baseB * shade);
    const float fa = hovered ? hoverA : faceAlpha;
    const QPointF c00 = NavigatorCube::projectToRect(n * 0.5f - u * 0.5f - v * 0.5f, basis, rect);
    const QPointF c10 = NavigatorCube::projectToRect(n * 0.5f + u * 0.5f - v * 0.5f, basis, rect);
    const QPointF c11 = NavigatorCube::projectToRect(n * 0.5f + u * 0.5f + v * 0.5f, basis, rect);
    const QPointF c01 = NavigatorCube::projectToRect(n * 0.5f - u * 0.5f + v * 0.5f, basis, rect);
    push(c00, fr, fg, fb, fa);
    push(c10, fr, fg, fb, fa);
    push(c11, fr, fg, fb, fa);
    push(c00, fr, fg, fb, fa);
    push(c11, fr, fg, fb, fa);
    push(c01, fr, fg, fb, fa);
    // Crisp 1px hairline seam separating the cube faces (replaces heavy 2px black wireframe).
    const float edge = 1.0f * rect.w / NavigatorCube::kRectSizePx;
    const QPointF pts[4] = {c00, c10, c11, c01};
    for (int e = 0; e < 4; ++e) {
      const QPointF &a = pts[e];
      const QPointF &b = pts[(e + 1) % 4];
      QPointF d(b - a);
      const float len = float(std::hypot(d.x(), d.y()));
      if (len < 1.0f)
        continue;
      const QPointF orth(-d.y() / len * edge, d.x() / len * edge);
      push(QPointF(a.x() - orth.x() * 0.5f, a.y() - orth.y() * 0.5f), edgeR, edgeG, edgeB, edgeA);
      push(QPointF(a.x() + orth.x() * 0.5f, a.y() + orth.y() * 0.5f), edgeR, edgeG, edgeB, edgeA);
      push(QPointF(b.x() - orth.x() * 0.5f, b.y() - orth.y() * 0.5f), edgeR, edgeG, edgeB, edgeA);
      push(QPointF(a.x() - orth.x() * 0.5f, a.y() - orth.y() * 0.5f), edgeR, edgeG, edgeB, edgeA);
      push(QPointF(b.x() - orth.x() * 0.5f, b.y() - orth.y() * 0.5f), edgeR, edgeG, edgeB, edgeA);
      push(QPointF(b.x() + orth.x() * 0.5f, b.y() + orth.y() * 0.5f), edgeR, edgeG, edgeB, edgeA);
    }
  }

  // Draw visible foreground axes cleanly on top of the cube edges.
  for (const NavAxisDef &a : navAxes) {
    if (isAxisVisible(a))
      emitAxis(a, 0.96f);
  }

  const quint32 fillBytes = quint32(fill.size() * int(sizeof(Vertex)));
  if (!ensureBuffer(m_navigatorFillBuffer, fillBytes, m_navigatorFillBufferBytes,
                    QRhiBuffer::VertexBuffer))
    return false;
  m_navigatorFillVertexCount = quint32(fill.size());
  if (m_navigatorFillBuffer && fillBytes > 0)
    updates->uploadStaticBuffer(m_navigatorFillBuffer.get(), 0, fillBytes, fill.constData());
  return true;
}

void RhiViewportRenderer::renderNavigator(QRhiCommandBuffer *cb)
{
  if (cb == nullptr || !m_navigatorEnabled)
    return;
  if (m_navigatorFillVertexCount == 0)
    return;
  QRhiGraphicsPipeline *pipeline = m_overlayTranslucentFillPipeline
      ? m_overlayTranslucentFillPipeline.get()
      : m_translucentFillPipeline.get();
  if (pipeline == nullptr || m_navigatorFillBuffer == nullptr)
    return;
  setSrb(cb, m_srb.get());
  setPipeline(cb, pipeline);
  const QRhiCommandBuffer::VertexInput binding(m_navigatorFillBuffer.get(), 0);
  cb->setVertexInput(0, 1, &binding);
  cb->draw(m_navigatorFillVertexCount);
}

void RhiViewportRenderer::renderBrushCursor(QRhiCommandBuffer *cb)
{
  if (cb == nullptr)
    return;
  // OV-05: gate to the three paint gizmos; hide when buttonState < 0.
  if (m_gizmoMode != 6 && m_gizmoMode != 7 && m_gizmoMode != 10)
    return;
  if (m_brushButtonState < 0)
    return;
  if (m_translucentFillPipeline == nullptr || m_brushCursorBuffer == nullptr ||
      m_brushCursorVertexCount == 0)
    return;

  setSrb(cb, m_srb.get());
  setPipeline(cb, m_translucentFillPipeline.get());
  const QRhiCommandBuffer::VertexInput binding(m_brushCursorBuffer.get(), 0);
  cb->setVertexInput(0, 1, &binding);
  cb->draw(m_brushCursorVertexCount);
}

#include "RenderPasses.h"

namespace OWzx
{

class OverlayPass final : public IRenderPass
{
public:
  explicit OverlayPass(RhiViewportRenderer &renderer) : m_renderer(renderer) {}

  const char *name() const override { return "OverlayPass"; }

  quint32 prepare(RhiFrameContext &frame, QRhiResourceUpdateBatch *updates) override
  {
    quint32 handled = 0;
    const quint32 channels = frame.pendingChannels;
    if (frame.canvasType != RhiViewport::CanvasPreview) {
      if ((channels & PrepareSceneData::DirtyWipeTower)
          && m_renderer.uploadWipeTowerBuffer(updates)) {
        handled |= PrepareSceneData::DirtyWipeTower;
      }
      if (channels & PrepareSceneData::DirtyPaintSection) {
        const auto &fill = m_renderer.m_sectionFill;
        if (!fill || fill->size() > std::numeric_limits<int>::max() / sizeof(GizmoVertex)) {
          handled |= PrepareSceneData::DirtyPaintSection;
        } else {
          const quint32 bytes = quint32(fill->size() * sizeof(GizmoVertex));
          if (m_renderer.ensureDynamicBuffer(m_renderer.m_sectionBuffer, bytes,
                                             m_renderer.m_sectionBytes, QRhiBuffer::VertexBuffer)) {
            updates->updateDynamicBuffer(m_renderer.m_sectionBuffer.get(), 0, bytes, fill->data());
            m_renderer.m_sectionCount = quint32(fill->size());
            handled |= PrepareSceneData::DirtyPaintSection;
          }
        }
      }
      if ((channels & PrepareSceneData::DirtyPaintOverlay)
          && m_renderer.uploadPaintOverlayBuffer(updates)) {
        handled |= PrepareSceneData::DirtyPaintOverlay;
      }
      if ((channels & PrepareSceneData::DirtyHollowMarker)
          && m_renderer.uploadHollowMarkerBuffer(updates)) {
        handled |= PrepareSceneData::DirtyHollowMarker;
      }
      if ((channels & PrepareSceneData::DirtyBrimEarsMarker)
          && m_renderer.uploadBrimEarsMarkerBuffer(updates)) {
        handled |= PrepareSceneData::DirtyBrimEarsMarker;
      }
      if ((channels & PrepareSceneData::DirtyAdvancedCutMarker)
          && m_renderer.uploadAdvancedCutMarkerBuffer(updates)) {
        handled |= PrepareSceneData::DirtyAdvancedCutMarker;
      }
      if ((channels & PrepareSceneData::DirtyCutContourOverlay)
          && m_renderer.uploadCutContourOverlayBuffer(updates)) {
        handled |= PrepareSceneData::DirtyCutContourOverlay;
      }
      if ((channels & PrepareSceneData::DirtyMeasureOverlay)
          && m_renderer.uploadMeasureOverlayBuffer(updates)) {
        handled |= PrepareSceneData::DirtyMeasureOverlay;
      }
      if ((channels & PrepareSceneData::DirtyFlattenHover)
          && m_renderer.uploadFlattenHoverBuffer(updates)) {
        handled |= PrepareSceneData::DirtyFlattenHover;
      }
      if ((channels & PrepareSceneData::DirtySequentialClearance)
          && m_renderer.uploadSequentialClearanceBuffers(updates)) {
        handled |= PrepareSceneData::DirtySequentialClearance;
      }
      if (m_renderer.m_gizmoMode == 23 && m_renderer.uploadVariableLayerHeightOverlay(updates)) {
        // no dedicated dirty bit; upload is idempotent via uploaded flag
      }
    }
    if ((channels & PrepareSceneData::DirtyNavigator)
        && m_renderer.uploadNavigatorBuffer(updates)) {
      handled |= PrepareSceneData::DirtyNavigator;
    }
    return handled;
  }

  void render(RhiFrameContext &frame, QRhiCommandBuffer *cb) override
  {
    if (!frame.pipelinesReady || frame.canvasType == RhiViewport::CanvasPreview)
      return;

    m_renderer.renderPaintOverlay(cb);
    if (m_renderer.m_sectionCount && m_renderer.m_fillPipeline) {
      m_renderer.setPipeline(cb, m_renderer.m_fillPipeline.get());
      const QRhiCommandBuffer::VertexInput binding(m_renderer.m_sectionBuffer.get(), 0);
      cb->setVertexInput(0, 1, &binding);
      cb->draw(m_renderer.m_sectionCount);
    }
    m_renderer.renderHollowMarkers(cb);
    m_renderer.renderBrimEarsMarkers(cb);
    m_renderer.renderVariableLayerHeightOverlay(cb);
    m_renderer.renderAdvancedCutMarkers(cb);
    m_renderer.renderCutContourOverlay(cb);
    m_renderer.renderMeasureOverlay(cb);
    m_renderer.renderFlattenHover(cb);
    if (m_renderer.m_showSelectedOutline && m_renderer.m_highlightVertexBuffer
        && m_renderer.m_highlightVertexCount > 0) {
      m_renderer.setPipeline(cb, m_renderer.m_linePipeline.get());
      const QRhiCommandBuffer::VertexInput highlightBinding(
          m_renderer.m_highlightVertexBuffer.get(), 0);
      cb->setVertexInput(0, 1, &highlightBinding);
      cb->draw(m_renderer.m_highlightVertexCount);
    }
    m_renderer.renderSequentialClearance(cb);
    m_renderer.renderWipeTower(cb);
    if (frame.canvasType == RhiViewport::CanvasAssembleView
        && m_renderer.m_explosionRatio > 1.0f + std::numeric_limits<float>::epsilon()
        && m_renderer.m_assemblyConnectorBuffer
        && m_renderer.m_assemblyConnectorVertexCount > 0) {
      m_renderer.renderAssemblyConnectors(cb);
    }
    if (frame.canvasType == RhiViewport::CanvasAssembleView
        && m_renderer.m_gizmoMode == 19 /*GizmoAssemblyMeasure*/) {
      m_renderer.renderAssemblyMeasureOverlay(cb);
    }
  }

private:
  RhiViewportRenderer &m_renderer;
};

std::unique_ptr<IRenderPass> createOverlayPass(RhiViewportRenderer &renderer)
{
  return std::make_unique<OverlayPass>(renderer);
}

} // namespace OWzx
