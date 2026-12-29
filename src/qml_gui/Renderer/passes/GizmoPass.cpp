#include "../RhiViewportRenderer.h"
#include "../RhiViewport.h"
#include "core/rendering/AssemblyMeasureGeometry.h"
#include "core/rendering/CutPlaneFrame.h"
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

bool RhiViewportRenderer::uploadHighlightBuffer(QRhiResourceUpdateBatch *updates, quint32 dirtyFlags)
{
  if (updates == nullptr || rhi() == nullptr)
    return false;

  const bool uploadHighlight = !m_highlightVertexBufferUploaded
      || (dirtyFlags & (PrepareSceneData::DirtySelection
                        | PrepareSceneData::DirtyMesh
                        | PrepareSceneData::DirtyPlate
                        | PrepareSceneData::DirtyGpu)) != 0;
  if (!uploadHighlight)
    return true;

  const QVector<Vertex> highlightVertices = buildHighlightVertices();
  const quint32 highlightBytes = quint32(highlightVertices.size() * int(sizeof(Vertex)));
  if (!ensureBuffer(m_highlightVertexBuffer, highlightBytes, m_highlightVertexBufferBytes, QRhiBuffer::VertexBuffer))
    return false;

  m_highlightVertexCount = quint32(highlightVertices.size());
  if (m_highlightVertexBuffer && highlightBytes > 0) {
    updates->uploadStaticBuffer(m_highlightVertexBuffer.get(),
                                0,
                                highlightBytes,
                                highlightVertices.constData());
  }
  m_highlightVertexBufferUploaded = true;
  return true;
}

bool RhiViewportRenderer::uploadCutPlaneBuffers(QRhiResourceUpdateBatch *updates, quint32 dirtyFlags)
{
  if (updates == nullptr || rhi() == nullptr)
    return false;

  const bool uploadCut = m_cutPlaneDirty
      || !m_cutPlaneFillBufferUploaded
      || !m_cutPlaneOutlineBufferUploaded
      || (dirtyFlags & (PrepareSceneData::DirtyMesh
                        | PrepareSceneData::DirtySelection
                        | PrepareSceneData::DirtyGpu)) != 0;
  if (!uploadCut)
    return true;

  QVector<Vertex> fillVertices;
  QVector<Vertex> outlineVertices;
  const int selectedSourceObjectIndex = m_prepareScene.selectedSourceObjectIndex();
  if (m_gizmoMode == 5 /*GizmoCut*/ && selectedSourceObjectIndex >= 0)
  {
    bool found = false;
    PrepareSceneData::ModelBounds selectedBounds;
    for (const PrepareSceneData::ModelBatch &batch : m_prepareScene.modelBatches())
    {
      if (batch.sourceObjectIndex != selectedSourceObjectIndex)
        continue;

      if (!found)
      {
        selectedBounds = batch.bounds;
        found = true;
        continue;
      }

      selectedBounds.minX = std::min(selectedBounds.minX, batch.bounds.minX);
      selectedBounds.minY = std::min(selectedBounds.minY, batch.bounds.minY);
      selectedBounds.minZ = std::min(selectedBounds.minZ, batch.bounds.minZ);
      selectedBounds.maxX = std::max(selectedBounds.maxX, batch.bounds.maxX);
      selectedBounds.maxY = std::max(selectedBounds.maxY, batch.bounds.maxY);
      selectedBounds.maxZ = std::max(selectedBounds.maxZ, batch.bounds.maxZ);
    }

    if (found)
    {
      const QVector3D boundsMin(selectedBounds.minX, selectedBounds.minY, selectedBounds.minZ);
      const QVector3D boundsMax(selectedBounds.maxX, selectedBounds.maxY, selectedBounds.maxZ);
      fillVertices = GizmoGeometry::buildCutPlaneVertices(boundsMin, boundsMax,
                                                          m_cutAxis, m_cutPosition);
      outlineVertices = GizmoGeometry::buildCutPlaneOutlineVertices(boundsMin, boundsMax,
                                                                     m_cutAxis, m_cutPosition);

      // Single-source cut-plane frame (CutPlaneFrame.h): center/tangents the
      // tilt + grabbers below must share with the quad just built and with
      // the viewport's drag/pick/placement math. The upstream plane flip
      // inverts the frame normal/v (the symmetric quad itself is invariant).
      const OWzx::CutPlaneSceneFrame cutFrame =
          OWzx::cutPlaneSceneFrame(m_cutAxis, m_cutPosition, boundsMin, boundsMax,
                                   m_cutPlaneFlipped);

      // Phase 240 (GIZ-04): interactive plane tilt (upstream GLGizmoCut3D
      // m_rotation). Rotate the plane quad around its on-axis center point.
      // The world (libslic3r X,Y,Z) Euler maps to the scene frame as
      // X->X, Y->Z, Z->Y (shared cutPlaneTiltMatrix). The quad is
      // pre-expanded by sqrt(2) so the rotated plane still spans the
      // object's bounding box diagonal.
      if (!qFuzzyIsNull(m_cutRotationX) || !qFuzzyIsNull(m_cutRotationY)
          || !qFuzzyIsNull(m_cutRotationZ))
      {
        const QVector3D center = cutFrame.center;
        const QMatrix4x4 rot = OWzx::cutPlaneTiltMatrix(
            m_cutRotationX, m_cutRotationY, m_cutRotationZ);
        const float expand = 1.41421362f;            // sqrt(2) diagonal cover
        auto tiltVertex = [&, this](Vertex &v) {
          QVector3D p(v.x, v.y, v.z);
          p = center + (p - center) * expand;
          p = center + rot.mapVector(p - center);
          v.x = p.x();
          v.y = p.y();
          v.z = p.z();
        };
        for (Vertex &v : fillVertices)
          tiltVertex(v);
        for (Vertex &v : outlineVertices)
          tiltVertex(v);
      }

      // Phase 240 (GIZ-04): rotation grabbers (upstream GLGizmoCut3D renders
      // rotation grabbers on the plane border, GLGizmoCut.cpp render_grabber).
      // Two small spheres mark the tilt handles (world-X tilt / world-Y tilt);
      // pickCutPlaneAt hit-tests the SAME positions (+/- 14px). The tangents
      // ride the shared frame so the grabbers always lie IN the cut plane
      // (never sticking out along the normal).
      {
        const QVector3D center = cutFrame.center;
        const QMatrix4x4 grabRot = OWzx::cutPlaneTiltMatrix(
            m_cutRotationX, m_cutRotationY, m_cutRotationZ);
        const QVector3D u = cutFrame.u;
        const QVector3D v = cutFrame.v;
        const float grabberColor1[4] = {0.118f, 0.565f, 1.0f, 1.0f};  // X tilt: blue
        const float grabberColor2[4] = {0.2f, 0.8f, 0.4f, 1.0f};      // Y tilt: green
        const float grabRadius = std::max(
            1.2f, (boundsMax - boundsMin).length() * 0.012f);
        const QVector<GizmoVertex> g1 = GizmoGeometry::buildBrushSphereVertices(
            center + grabRot.mapVector(u * 6.f), grabRadius, grabberColor1);
        const QVector<GizmoVertex> g2 = GizmoGeometry::buildBrushSphereVertices(
            center + grabRot.mapVector(v * 6.f), grabRadius, grabberColor2);
        for (const GizmoVertex &gv : g1 + g2) {
          Vertex out;
          out.x = gv.x;
          out.y = gv.y;
          out.z = gv.z;
          out.r = gv.r;
          out.g = gv.g;
          out.b = gv.b;
          out.a = gv.a;
          fillVertices.append(out);
        }
      }
    }
  }

  const quint32 fillBytes = quint32(fillVertices.size() * int(sizeof(Vertex)));
  const quint32 outlineBytes = quint32(outlineVertices.size() * int(sizeof(Vertex)));
  if (!ensureBuffer(m_cutPlaneFillBuffer, fillBytes, m_cutPlaneFillBufferBytes,
                    QRhiBuffer::VertexBuffer)
      || !ensureBuffer(m_cutPlaneOutlineBuffer, outlineBytes, m_cutPlaneOutlineBufferBytes,
                       QRhiBuffer::VertexBuffer))
    return false;

  m_cutPlaneFillVertexCount = quint32(fillVertices.size());
  m_cutPlaneOutlineVertexCount = quint32(outlineVertices.size());
  if (m_cutPlaneFillBuffer && fillBytes > 0)
  {
    updates->uploadStaticBuffer(m_cutPlaneFillBuffer.get(), 0, fillBytes,
                                fillVertices.constData());
  }
  if (m_cutPlaneOutlineBuffer && outlineBytes > 0)
  {
    updates->uploadStaticBuffer(m_cutPlaneOutlineBuffer.get(), 0, outlineBytes,
                                outlineVertices.constData());
  }

  m_cutPlaneFillBufferUploaded = true;
  m_cutPlaneOutlineBufferUploaded = true;
  m_cutPlaneDirty = false;
  return true;
}


// P15.4 (SELBOX): the upstream selection highlight — a white 2px corner-box
// outline around the cumulative bounding box of the selected volumes
// (Selection::render, Selection.cpp:1939-1949, built by render_bounding_box
// :2558-2637: 48 line vertices, 3 inside-pointing corner ticks of length
// 0.2 * box.size() per corner). Replaces the previous OWzx-invented
// yellow/cyan full-volume tint. Suppressed while a gizmo drag runs
// (if (!m_gizmos.is_running()), GLCanvas3D.cpp:7367). Upstream renders the
// world-axis-aligned box in the world reference system; the QRhi mesh bake
// already stores world coordinates, so the union of the selected batches'
// bounds is that same box.
QVector<RhiViewportRenderer::Vertex> RhiViewportRenderer::buildHighlightVertices() const
{
  QVector<Vertex> vertices;
  if (m_gizmoDragging)
    return vertices;
  // P15.11 (MULTICENTER): the white corner-tick box wraps the union AABB of
  // ALL selected objects (upstream Selection::render_bounding_box draws the
  // box of the whole multi-selection, Selection.cpp:2567).
  // PER-INSTANCE-SEL: an instance-scoped selection wraps only that instance
  // row (upstream renders the bbox of the selected instance).
  const QList<int> selectedIndices = effectiveSelectedSourceIndices();
  if (selectedIndices.isEmpty())
    return vertices;
  const int selectedInstance = m_prepareScene.selectedInstanceIndex();

  // Cumulative bounds of every batch of every selected object.
  PrepareSceneData::ModelBounds box;
  bool hasBox = false;
  for (const PrepareSceneData::ModelBatch &batch : m_prepareScene.modelBatches()) {
    if (!selectedIndices.contains(batch.sourceObjectIndex) || batch.vertexCount <= 0)
      continue;
    if (!GizmoCenter::matchesInstance(m_selectedInstances, selectedInstance, batch.sourceObjectIndex, batch.instanceIndex))
      continue;
    if (!hasBox) {
      box = batch.bounds;
      hasBox = true;
      continue;
    }
    box.minX = std::min(box.minX, batch.bounds.minX);
    box.minY = std::min(box.minY, batch.bounds.minY);
    box.minZ = std::min(box.minZ, batch.bounds.minZ);
    box.maxX = std::max(box.maxX, batch.bounds.maxX);
    box.maxY = std::max(box.maxY, batch.bounds.maxY);
    box.maxZ = std::max(box.maxZ, batch.bounds.maxZ);
  }
  if (!hasBox)
    return vertices;

  // Corner ticks: length 0.2 * box size (Selection.cpp:2567).
  const float sx = 0.2f * (box.maxX - box.minX);
  const float sy = 0.2f * (box.maxY - box.minY);
  const float sz = 0.2f * (box.maxZ - box.minZ);
  struct CornerDirs
  {
    float x, y, z;   // corner position
    float dx, dy, dz; // tick directions (sign per axis)
  };
  const CornerDirs corners[8] = {
      {box.minX, box.minY, box.minZ, +1.0f, +1.0f, +1.0f},
      {box.maxX, box.minY, box.minZ, -1.0f, +1.0f, +1.0f},
      {box.maxX, box.maxY, box.minZ, -1.0f, -1.0f, +1.0f},
      {box.minX, box.maxY, box.minZ, +1.0f, -1.0f, +1.0f},
      {box.minX, box.minY, box.maxZ, +1.0f, +1.0f, -1.0f},
      {box.maxX, box.minY, box.maxZ, -1.0f, +1.0f, -1.0f},
      {box.maxX, box.maxY, box.maxZ, -1.0f, -1.0f, -1.0f},
      {box.minX, box.maxY, box.maxZ, +1.0f, -1.0f, -1.0f},
  };
  // Upstream line color: ColorRGB::WHITE() (Selection.cpp:1947).
  constexpr float kWhiteR = 1.0f;
  constexpr float kWhiteG = 1.0f;
  constexpr float kWhiteB = 1.0f;
  constexpr float kWhiteA = 1.0f;
  vertices.reserve(8 * 6);
  for (const CornerDirs &corner : corners) {
    const float ticks[3][2] = {
        {corner.x, corner.x + corner.dx * sx},
        {corner.y, corner.y + corner.dy * sy},
        {corner.z, corner.z + corner.dz * sz},
    };
    for (int axis = 0; axis < 3; ++axis) {
      float ax = corner.x, ay = corner.y, az = corner.z;
      float bx = corner.x, by = corner.y, bz = corner.z;
      if (axis == 0) { ax = ticks[0][0]; bx = ticks[0][1]; }
      else if (axis == 1) { ay = ticks[1][0]; by = ticks[1][1]; }
      else { az = ticks[2][0]; bz = ticks[2][1]; }
      vertices.append(Vertex{ax, ay, az, kWhiteR, kWhiteG, kWhiteB, kWhiteA});
      vertices.append(Vertex{bx, by, bz, kWhiteR, kWhiteG, kWhiteB, kWhiteA});
    }
  }

  return vertices;
}


// ===========================================================================
// Phase 67: Gizmo center computation (delegates to the free function so it
// can be unit-tested without linking the full renderer).
// ===========================================================================
QList<int> RhiViewportRenderer::effectiveSelectedSourceIndices() const
{
  // P15.11 (MULTICENTER): prefer the mirrored multi-selection list; fall back
  // to the back-compat single index when only that legacy property is bound
  // (e.g. the Assemble canvas).
  QList<int> indices = m_prepareScene.selectedSourceObjectIndices();
  if (indices.isEmpty() && m_prepareScene.selectedSourceObjectIndex() >= 0)
    indices.append(m_prepareScene.selectedSourceObjectIndex());
  return indices;
}

bool RhiViewportRenderer::hasSelectedModelBatch() const
{
  const QList<int> selected = effectiveSelectedSourceIndices();
  if (selected.isEmpty())
    return false;
  for (const PrepareSceneData::ModelBatch &batch : m_prepareScene.modelBatches()) {
    if (batch.vertexCount > 0 && selected.contains(batch.sourceObjectIndex)
        && GizmoCenter::matchesInstance(m_selectedInstances, m_prepareScene.selectedInstanceIndex(),
                                        batch.sourceObjectIndex, batch.instanceIndex))
      return true;
  }
  return false;
}

QVector3D RhiViewportRenderer::computeGizmoCenter() const
{
  // P15.11 (MULTICENTER): union AABB center of ALL selected objects (upstream
  // Selection::get_bounding_box().center()) -- the gizmo pivot and the white
  // selection-center sphere both anchor here.
  // PER-INSTANCE-SEL: an instance-scoped selection pivots on that instance's
  // own world bbox, NOT instance 0's (or the object union's).
  return GizmoCenter::fromSelectedIndices(
      effectiveSelectedSourceIndices(),
      m_prepareScene.modelBatches(),
      m_prepareScene.selectedInstanceIndex(), m_selectedInstances);
}

// ===========================================================================
// Phase 68: Move gizmo RHI rendering
// ===========================================================================
bool RhiViewportRenderer::uploadGizmoBuffer(QRhiResourceUpdateBatch *updates)
{
  if (updates == nullptr || rhi() == nullptr)
    return false;
  if (m_gizmoVertexBufferUploaded)
    return true;

  GizmoGeometryOffsets moveOffsets;
  GizmoGeometryOffsets rotateOffsets;
  GizmoGeometryOffsets scaleOffsets;
  QVector<GizmoVertex> moveVerts = GizmoGeometry::buildMoveGizmoVertices(&moveOffsets);
  QVector<GizmoVertex> rotateVerts = GizmoGeometry::buildRotateGizmoVertices(&rotateOffsets);
  QVector<GizmoVertex> scaleVerts = GizmoGeometry::buildScaleGizmoVertices(&scaleOffsets);
  if (m_coordinatesType != 0 && !m_hintLocalRotationDegrees.isNull())
  {
    const QQuaternion gizmoRot = GizmoMath::slic3rEulerToGlQuaternion(m_hintLocalRotationDegrees);
    auto rotateVertList = [&gizmoRot](QVector<GizmoVertex> &list) {
      for (GizmoVertex &v : list)
      {
        const QVector3D p = gizmoRot.rotatedVector(QVector3D(v.x, v.y, v.z));
        v.x = p.x();
        v.y = p.y();
        v.z = p.z();
      }
    };
    rotateVertList(moveVerts);
    rotateVertList(rotateVerts);
    rotateVertList(scaleVerts);
  }

  auto adjustOffsets = [](GizmoGeometryOffsets offsets, int base) {
    for (int ax = 0; ax < 3; ++ax)
    {
      if (offsets.shaftVertCount > 0)
        offsets.shaftBase[ax] += base;
      if (offsets.coneVertCount > 0)
        offsets.coneBase[ax] += base;
      if (offsets.boxVertCount > 0)
        offsets.boxBase[ax] += base;
      if (offsets.negBoxVertCount > 0)
        offsets.negBoxBase[ax] += base;
      if (offsets.ringVertCount > 0)
        offsets.ringBase[ax] += base;
    }
    for (int cIdx = 0; cIdx < 4; ++cIdx)
    {
      if (offsets.cornerVertCount > 0)
        offsets.cornerBase[cIdx] += base;
    }
    return offsets;
  };

  const int moveBase = 0;
  const int rotateBase = moveVerts.size();
  const int scaleBase = rotateBase + rotateVerts.size();
  m_moveGizmoOffsets = adjustOffsets(moveOffsets, moveBase);
  m_rotateGizmoOffsets = adjustOffsets(rotateOffsets, rotateBase);
  m_scaleGizmoOffsets = adjustOffsets(scaleOffsets, scaleBase);
  // P15.11 (SIDEBAR-LOCAL-AXES): orient the sidebar hint arrows on the
  // selected object's local axes. Upstream composes the hint model matrix as
  // bbox-center translation * orient_matrix taken from the selection's
  // instance (+ volume) rotation (Selection.cpp:2003-2020), so the arrows
  // rotate with the object around the bbox center. The baked mesh batches
  // already carry that rotation, so the renderer mirrors it as an extra
  // vertex rotation about the builder origin (= m_gizmoCenter via the gizmo
  // shader). The mirrored degrees are the slic3r-frame triple
  // R = Rz(rz)*Ry(ry)*Rx(rx); conjugating through the slic3r(X,Y,Z) ->
  // scene(X,Z,Y) swap relabels the Y/Z axes and flips each principal-axis
  // sign, giving the scene quaternion qY(-rz)*qZ(-ry)*qX(-rx) (Qt's
  // operator* applies the rightmost factor first, matching the slic3r
  // X-first application order).
  const QQuaternion hintSceneRotation =
      QQuaternion::fromAxisAndAngle(0.f, 1.f, 0.f, -m_hintLocalRotationDegrees.z()) *
      QQuaternion::fromAxisAndAngle(0.f, 0.f, 1.f, -m_hintLocalRotationDegrees.y()) *
      QQuaternion::fromAxisAndAngle(1.f, 0.f, 0.f, -m_hintLocalRotationDegrees.x());
  const QVector<GizmoVertex> sidebarHintVerts =
      GizmoGeometry::buildSidebarHintVertices(m_sidebarField, m_uniformScale,
                                              hintSceneRotation);
  m_sidebarHintVertexBase = quint32(scaleBase + scaleVerts.size());
  m_sidebarHintVertexCount = quint32(sidebarHintVerts.size());

  QVector<GizmoVertex> verts;
  verts.reserve(moveVerts.size() + rotateVerts.size() + scaleVerts.size()
                + sidebarHintVerts.size());
  verts += moveVerts;
  verts += rotateVerts;
  verts += scaleVerts;
  verts += sidebarHintVerts;

  const quint32 byteSize = quint32(verts.size() * sizeof(GizmoVertex));
  if (!ensureBuffer(m_gizmoVertexBuffer, byteSize, m_gizmoVertexBufferBytes,
                    QRhiBuffer::VertexBuffer))
    return false;

  updates->uploadStaticBuffer(m_gizmoVertexBuffer.get(), 0, byteSize, verts.constData());

  // Batch 4B: parallel per-vertex handle-id Float4 stream for the lit
  // grabber-body pipeline. Solid triangle sections carry their handle id
  // (move cones 1..3, rotate rings 1..3, scale boxes 1..3/4..6/7..10); line
  // sections and the sidebar hints carry 0 (never hovered). This stream is
  // STATIC -- hover changes flow through the CameraBlock gizmoFx uniform,
  // not through buffer rebuilds.
  QVector<float> handleIds(int(verts.size()) * 4, 0.0f);
  auto fillIds = [&handleIds](int base, int count, float id) {
    for (int i = 0; i < count; ++i)
      handleIds[(base + i) * 4] = id;
  };
  for (int ax = 0; ax < 3; ++ax) {
    if (m_moveGizmoOffsets.coneVertCount > 0)
      fillIds(m_moveGizmoOffsets.coneBase[ax], m_moveGizmoOffsets.coneVertCount,
              float(ax + 1));
    if (m_rotateGizmoOffsets.ringVertCount > 0)
      fillIds(m_rotateGizmoOffsets.ringBase[ax], m_rotateGizmoOffsets.ringVertCount,
              float(ax + 1));
    if (m_scaleGizmoOffsets.boxVertCount > 0)
      fillIds(m_scaleGizmoOffsets.boxBase[ax], m_scaleGizmoOffsets.boxVertCount,
              float(ax + 1));
    if (m_scaleGizmoOffsets.negBoxVertCount > 0)
      fillIds(m_scaleGizmoOffsets.negBoxBase[ax], m_scaleGizmoOffsets.negBoxVertCount,
              float(ax + 4));
  }
  for (int cIdx = 0; cIdx < 4; ++cIdx) {
    if (m_scaleGizmoOffsets.cornerVertCount > 0)
      fillIds(m_scaleGizmoOffsets.cornerBase[cIdx], m_scaleGizmoOffsets.cornerVertCount,
              float(cIdx + 7));
  }
  const quint32 idBytes = quint32(handleIds.size() * sizeof(float));
  if (!ensureBuffer(m_gizmoHandleIdBuffer, idBytes, m_gizmoHandleIdBytes,
                    QRhiBuffer::VertexBuffer))
    return false;
  updates->uploadStaticBuffer(m_gizmoHandleIdBuffer.get(), 0, idBytes, handleIds.constData());
  m_gizmoHandleIdVerts = quint32(verts.size());

  m_gizmoVertexBufferUploaded = true;
  qInfo("[RHI] gizmo vertex buffer uploaded: %u verts (move=%d rotate=%d scale=%d)",
        quint32(verts.size()), int(moveVerts.size()), int(rotateVerts.size()),
        int(scaleVerts.size()));
  return true;
}

bool RhiViewportRenderer::uploadSelectionCenterBuffer(QRhiResourceUpdateBatch *updates)
{
  if (updates == nullptr || rhi() == nullptr)
    return false;
  if (m_selectionCenterBufferUploaded)
    return true;

  // Selection::render_center draws a fixed 0.75 mm white sphere in world space
  // with depth testing disabled. Keeping it in a dedicated tiny buffer avoids
  // rebuilding the entire static gizmo vertex buffer on every camera zoom.
  constexpr float kSelectionCenterRadius = 0.75f;
  constexpr float kSelectionCenterColor[4] = {1.f, 1.f, 1.f, 1.f};
  const QVector<GizmoVertex> sphereVerts = GizmoGeometry::buildBrushSphereVertices(
      m_gizmoCenter, kSelectionCenterRadius, kSelectionCenterColor);
  const quint32 byteSize = quint32(sphereVerts.size() * sizeof(GizmoVertex));
  if (!ensureBuffer(m_selectionCenterBuffer, byteSize, m_selectionCenterBufferBytes,
                    QRhiBuffer::VertexBuffer))
    return false;
  if (m_selectionCenterBuffer && byteSize > 0)
    updates->uploadStaticBuffer(m_selectionCenterBuffer.get(), 0, byteSize, sphereVerts.constData());
  m_selectionCenterVertexCount = quint32(sphereVerts.size());
  m_selectionCenterBufferUploaded = true;
  return true;
}

bool RhiViewportRenderer::ensureGizmoPipeline()
{
  if (m_gizmoPipelineCreated)
    return true;
  if (m_pipelineFailed || rhi() == nullptr || renderTarget() == nullptr)
    return false;

  // Gizmo shader reads the extended CameraBlock { mat4 mvp; vec3 gizmoCenter;
  // float gizmoScale; } at binding 0 - same binding as the mesh SRB, so reuse
  // m_srb (the uniform buffer now carries gizmoCenter+gizmoScale packed after
  // the MVP, see uploadCameraUniform).
  if (m_srb == nullptr)
    return false;

  QShader vertexShader = loadShader(QStringLiteral(":/rhi_viewport/shaders/rhi_gizmo.vert.qsb"));
  QShader fragmentShader = loadShader(QStringLiteral(":/rhi_viewport/shaders/rhi_gizmo.frag.qsb"));
  if (!vertexShader.isValid() || !fragmentShader.isValid())
  {
    m_pipelineFailed = true;
    return false;
  }

  // Same vertex input layout as meshes: position (float3) + color (float4).
  QRhiVertexInputLayout inputLayout;
  inputLayout.setBindings({QRhiVertexInputBinding(sizeof(GizmoVertex))});
  inputLayout.setAttributes({
      QRhiVertexInputAttribute(0, 0, QRhiVertexInputAttribute::Float3, offsetof(GizmoVertex, x)),
      QRhiVertexInputAttribute(0, 1, QRhiVertexInputAttribute::Float4, offsetof(GizmoVertex, r)),
  });

  m_renderPassDescriptor = renderTarget()->renderPassDescriptor();

  auto buildOne = [&](std::unique_ptr<QRhiGraphicsPipeline> &pipe,
                      QRhiGraphicsPipeline::Topology topology,
                      bool blended = false) -> bool
  {
    pipe.reset(rhi()->newGraphicsPipeline());
    pipe->setSampleCount(renderTarget()->sampleCount());
    pipe->setTopology(topology);
    pipe->setShaderStages({
        QRhiShaderStage(QRhiShaderStage::Vertex, vertexShader),
        QRhiShaderStage(QRhiShaderStage::Fragment, fragmentShader),
    });
    pipe->setShaderResourceBindings(m_srb.get());
    pipe->setVertexInputLayout(inputLayout);
    pipe->setRenderPassDescriptor(m_renderPassDescriptor);
    // Gizmos are overlays. The model has already populated the depth buffer
    // in this pass, so testing depth here would hide axes inside the selected
    // object instead of matching the legacy GL depth-clear behavior.
    pipe->setDepthTest(false);
    pipe->setDepthWrite(false);
    if (blended) {
      QRhiGraphicsPipeline::TargetBlend blend;
      blend.enable = true;
      blend.srcColor = QRhiGraphicsPipeline::SrcAlpha;
      blend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
      blend.srcAlpha = QRhiGraphicsPipeline::One;
      blend.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
      pipe->setTargetBlends({blend});
    } else {
      pipe->setTargetBlends({});
    }
    if (!pipe->create())
    {
      pipe.reset();
      m_pipelineFailed = true;
      return false;
    }
    return true;
  };

  if (!buildOne(m_gizmoLinePipeline, QRhiGraphicsPipeline::Lines))
    return false;
  if (!buildOne(m_gizmoTriPipeline, QRhiGraphicsPipeline::Triangles))
    return false;
  // Single-binding translucent pipeline for the rotate sweep sector (slot 0
  // only: GizmoVertex position + RGBA, no handleId stream).
  if (!buildOne(m_gizmoSweepPipeline, QRhiGraphicsPipeline::Triangles, true))
    return false;

  // Batch 4B: lit grabber-body pipeline. Two vertex bindings -- 0: the
  // shared GizmoVertex buffer, 1: the parallel handle-id Float4 stream.
  const QShader litVert = loadShader(QStringLiteral(":/rhi_viewport/shaders/rhi_gizmo_lit.vert.qsb"));
  const QShader litFrag = loadShader(QStringLiteral(":/rhi_viewport/shaders/rhi_gizmo_lit.frag.qsb"));
  if (!litVert.isValid() || !litFrag.isValid())
  {
    m_pipelineFailed = true;
    return false;
  }
  QRhiVertexInputLayout litLayout;
  litLayout.setBindings({
      QRhiVertexInputBinding(sizeof(GizmoVertex)),
      QRhiVertexInputBinding(4 * sizeof(float)),
  });
  litLayout.setAttributes({
      QRhiVertexInputAttribute(0, 0, QRhiVertexInputAttribute::Float3, offsetof(GizmoVertex, x)),
      QRhiVertexInputAttribute(0, 1, QRhiVertexInputAttribute::Float4, offsetof(GizmoVertex, r)),
      QRhiVertexInputAttribute(1, 2, QRhiVertexInputAttribute::Float4, 0),
  });
  auto buildLit = [&](std::unique_ptr<QRhiGraphicsPipeline> &pipe,
                      bool blended) -> bool
  {
    pipe.reset(rhi()->newGraphicsPipeline());
    pipe->setSampleCount(renderTarget()->sampleCount());
    pipe->setTopology(QRhiGraphicsPipeline::Triangles);
    pipe->setShaderStages({
        QRhiShaderStage(QRhiShaderStage::Vertex, litVert),
        QRhiShaderStage(QRhiShaderStage::Fragment, litFrag),
    });
    pipe->setShaderResourceBindings(m_srb.get());
    pipe->setVertexInputLayout(litLayout);
    pipe->setRenderPassDescriptor(m_renderPassDescriptor);
    pipe->setDepthTest(false);
    pipe->setDepthWrite(false);
    if (blended) {
      QRhiGraphicsPipeline::TargetBlend blend;
      blend.enable = true;
      blend.srcColor = QRhiGraphicsPipeline::SrcAlpha;
      blend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
      blend.srcAlpha = QRhiGraphicsPipeline::One;
      blend.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
      pipe->setTargetBlends({blend});
    } else {
      pipe->setTargetBlends({});
    }
    if (!pipe->create())
    {
      pipe.reset();
      m_pipelineFailed = true;
      return false;
    }
    return true;
  };
  if (!buildLit(m_gizmoLitTriPipeline, false))
    return false;

  m_gizmoPipelineCreated = true;
  qInfo("[RHI] gizmo pipelines created (lines + triangles + lit handles, depth-independent overlay)");
  return true;
}

void RhiViewportRenderer::renderSelectionCenter(QRhiCommandBuffer *cb)
{
  // The depth-independent selection pivot would cover the paint surface
  // even when the entire instance is clipped away.
  if (m_paintScene || cb == nullptr || m_selectionCenterBuffer == nullptr
      || m_selectionCenterVertexCount == 0
      || !hasSelectedModelBatch())
    return;
  if (m_sinkingAlwaysPipeline == nullptr)
    return;

  // Draw the world-space 0.75 mm sphere using the depth-test-disabled fill
  // pipeline (rhi_viewport.vert, no camera-distance scaling).
  const QRhiCommandBuffer::VertexInput binding(m_selectionCenterBuffer.get(), 0);
  setSrb(cb, m_srb.get());
  setPipeline(cb, m_sinkingAlwaysPipeline.get());
  cb->setVertexInput(0, 1, &binding);
  cb->draw(m_selectionCenterVertexCount);
}

void RhiViewportRenderer::renderSidebarHints(QRhiCommandBuffer *cb)
{
  if (cb == nullptr || m_gizmoVertexBuffer == nullptr
      || m_sidebarHintVertexCount == 0
      || !hasSelectedModelBatch())
    return;
  if (!ensureGizmoPipeline())
    return;

  const QRhiCommandBuffer::VertexInput binding(m_gizmoVertexBuffer.get(), 0);
  setSrb(cb);
  setPipeline(cb, m_gizmoTriPipeline.get());
  cb->setVertexInput(0, 1, &binding);
  cb->draw(m_sidebarHintVertexCount, 1, m_sidebarHintVertexBase);
}

void RhiViewportRenderer::renderMoveGizmo(QRhiCommandBuffer *cb)
{
  if (cb == nullptr || m_gizmoVertexBuffer == nullptr)
    return;
  // Only draw when move mode is active AND a live model batch is selected.
  if (m_gizmoMode != 0 /*GizmoMove*/ || !hasSelectedModelBatch())
    return;
  if (!ensureGizmoPipeline())
    return;

  const QRhiCommandBuffer::VertexInput gizmoBinding(m_gizmoVertexBuffer.get(), 0);
  setSrb(cb);

  // Shafts (GL_LINES).
  if (m_gizmoLinePipeline)
  {
    setPipeline(cb, m_gizmoLinePipeline.get());
    cb->setVertexInput(0, 1, &gizmoBinding);
    for (int ax = 0; ax < 3; ++ax)
      cb->draw(m_moveGizmoOffsets.shaftVertCount, 1, m_moveGizmoOffsets.shaftBase[ax]);
  }
  // Cones (GL_TRIANGLES) -- Batch 4B: lit bodies with per-handle hover.
  if (m_gizmoLitTriPipeline && m_gizmoHandleIdBuffer)
  {
    const QRhiCommandBuffer::VertexInput litBindings[2] = {
        QRhiCommandBuffer::VertexInput(m_gizmoVertexBuffer.get(), 0),
        QRhiCommandBuffer::VertexInput(m_gizmoHandleIdBuffer.get(), 0),
    };
    setPipeline(cb, m_gizmoLitTriPipeline.get());
    cb->setVertexInput(0, 2, litBindings);
    for (int ax = 0; ax < 3; ++ax)
      cb->draw(m_moveGizmoOffsets.coneVertCount, 1, m_moveGizmoOffsets.coneBase[ax]);
  }
}

void RhiViewportRenderer::renderRotateGizmo(QRhiCommandBuffer *cb)
{
  if (cb == nullptr || m_gizmoVertexBuffer == nullptr)
    return;
  if (m_gizmoMode != 1 /*GizmoRotate*/ || !hasSelectedModelBatch())
    return;
  if (!ensureGizmoPipeline())
    return;

  // Rings (GL_TRIANGLES) -- Batch 4B: lit bodies with per-handle hover.
  if (m_gizmoLitTriPipeline && m_gizmoHandleIdBuffer)
  {
    const QRhiCommandBuffer::VertexInput litBindings[2] = {
        QRhiCommandBuffer::VertexInput(m_gizmoVertexBuffer.get(), 0),
        QRhiCommandBuffer::VertexInput(m_gizmoHandleIdBuffer.get(), 0),
    };
    setSrb(cb);
    setPipeline(cb, m_gizmoLitTriPipeline.get());
    cb->setVertexInput(0, 2, litBindings);
    for (int ax = 0; ax < 3; ++ax)
      cb->draw(m_rotateGizmoOffsets.ringVertCount, 1, m_rotateGizmoOffsets.ringBase[ax]);
  }

  // Batch 4B: graduated 5-degree/45-degree dial + swept-angle sector while a
  // rotation drag runs (upstream render_scale / render_angle_arc).
  renderRotateDial(cb);
}

// Rebuild the dynamic dial batches when a dial input changed (activity,
// axis, sector start, or the current drag angle). Runs in the GizmoPass
// prepare stage (owns the resource-update batch); render() only draws.
void RhiViewportRenderer::updateRotateDialBuffers(QRhiResourceUpdateBatch *updates)
{
  if (updates == nullptr || rhi() == nullptr)
    return;
  const bool active = m_gizmoRotateDialActive
      && m_gizmoRotateDialAxis >= 1 && m_gizmoRotateDialAxis <= 3;
  const bool inputsChanged = m_dialLastActive != active
      || m_dialLastAxis != m_gizmoRotateDialAxis
      || m_dialLastSectorStart != m_gizmoRotateSectorStart
      || m_dialLastAngle != m_gizmoRotateDialAngle;
  if (!inputsChanged)
    return;
  m_dialLastActive = active;
  m_dialLastAxis = m_gizmoRotateDialAxis;
  m_dialLastSectorStart = m_gizmoRotateSectorStart;
  m_dialLastAngle = m_gizmoRotateDialAngle;

  if (!active) {
    m_gizmoDialLineCount = 0;
    m_gizmoDialSectorCount = 0;
    return;
  }

  // The batches are tiny (72 tick line pairs + the 17-segment trailing arc +
  // the <=64-fan sector) and only exist while a rotate drag runs. Dynamic
  // buffers + updateDynamicBuffer (the synchronous in-batch copy) -- the
  // per-drag-move rebuild rate makes Static re-creation wasteful.
  const QVector<GizmoVertex> dial =
      GizmoGeometry::buildRotateDialVertices(m_gizmoRotateDialAxis);
  const QVector<GizmoVertex> spoke = GizmoGeometry::buildRotateSpokeVertices(
      m_gizmoRotateDialAxis, m_gizmoRotateDialAngle, m_gizmoRotateSectorStart,
      /*radius=*/0.7f);
  QVector<GizmoVertex> lines = dial;
  lines += spoke;
  const quint32 lineBytes = quint32(lines.size() * int(sizeof(GizmoVertex)));
  if (ensureDynamicBuffer(m_gizmoDialLineBuffer, lineBytes, m_gizmoDialLineBytes,
                          QRhiBuffer::VertexBuffer)
      && m_gizmoDialLineBuffer && lineBytes > 0) {
    updates->updateDynamicBuffer(m_gizmoDialLineBuffer.get(), 0, lineBytes,
                                 lines.constData());
    m_gizmoDialLineCount = quint32(lines.size());
  }

  const QVector<GizmoVertex> sector = GizmoGeometry::buildRotateSweepSectorVertices(
      m_gizmoRotateDialAxis, m_gizmoRotateSectorStart, m_gizmoRotateDialAngle,
      /*radius=*/0.7f, /*segments=*/64);
  const quint32 sectorBytes = quint32(sector.size() * int(sizeof(GizmoVertex)));
  if (sectorBytes == 0) {
    m_gizmoDialSectorCount = 0;
  } else if (ensureDynamicBuffer(m_gizmoDialSectorBuffer, sectorBytes, m_gizmoDialSectorBytes,
                          QRhiBuffer::VertexBuffer)
      && m_gizmoDialSectorBuffer) {
    updates->updateDynamicBuffer(m_gizmoDialSectorBuffer.get(), 0, sectorBytes,
                                 sector.constData());
    m_gizmoDialSectorCount = quint32(sector.size());
  }
}

void RhiViewportRenderer::renderRotateDial(QRhiCommandBuffer *cb)
{
  if (cb == nullptr || !m_gizmoRotateDialActive)
    return;
  if (m_gizmoRotateDialAxis < 1 || m_gizmoRotateDialAxis > 3)
    return;

  setSrb(cb);
  if (m_gizmoLinePipeline && m_gizmoDialLineBuffer && m_gizmoDialLineCount > 0) {
    setPipeline(cb, m_gizmoLinePipeline.get());
    const QRhiCommandBuffer::VertexInput binding(m_gizmoDialLineBuffer.get(), 0);
    cb->setVertexInput(0, 1, &binding);
    cb->draw(m_gizmoDialLineCount);
  }
  if (m_gizmoSweepPipeline && m_gizmoDialSectorBuffer && m_gizmoDialSectorCount > 0) {
    setPipeline(cb, m_gizmoSweepPipeline.get());
    const QRhiCommandBuffer::VertexInput binding(m_gizmoDialSectorBuffer.get(), 0);
    cb->setVertexInput(0, 1, &binding);
    cb->draw(m_gizmoDialSectorCount);
  }
}

void RhiViewportRenderer::renderScaleGizmo(QRhiCommandBuffer *cb)
{
  if (cb == nullptr || m_gizmoVertexBuffer == nullptr)
    return;
  if (m_gizmoMode != 2 /*GizmoScale*/ || !hasSelectedModelBatch())
    return;
  if (!ensureGizmoPipeline())
    return;

  const QRhiCommandBuffer::VertexInput gizmoBinding(m_gizmoVertexBuffer.get(), 0);
  setSrb(cb);

  if (m_gizmoLinePipeline)
  {
    setPipeline(cb, m_gizmoLinePipeline.get());
    cb->setVertexInput(0, 1, &gizmoBinding);
    for (int ax = 0; ax < 3; ++ax)
      cb->draw(m_scaleGizmoOffsets.shaftVertCount, 1, m_scaleGizmoOffsets.shaftBase[ax]);
  }

  // Box handles -- Batch 4B: lit bodies; +axis (1..3), -axis (4..6) and the
  // 4 uniform corner handles (7..10, GRABBER_UNIFORM cyan).
  if (m_gizmoLitTriPipeline && m_gizmoHandleIdBuffer)
  {
    const QRhiCommandBuffer::VertexInput litBindings[2] = {
        QRhiCommandBuffer::VertexInput(m_gizmoVertexBuffer.get(), 0),
        QRhiCommandBuffer::VertexInput(m_gizmoHandleIdBuffer.get(), 0),
    };
    setPipeline(cb, m_gizmoLitTriPipeline.get());
    cb->setVertexInput(0, 2, litBindings);
    for (int ax = 0; ax < 3; ++ax) {
      cb->draw(m_scaleGizmoOffsets.boxVertCount, 1, m_scaleGizmoOffsets.boxBase[ax]);
      cb->draw(m_scaleGizmoOffsets.negBoxVertCount, 1, m_scaleGizmoOffsets.negBoxBase[ax]);
    }
    for (int cIdx = 0; cIdx < 4; ++cIdx)
      cb->draw(m_scaleGizmoOffsets.cornerVertCount, 1, m_scaleGizmoOffsets.cornerBase[cIdx]);
  }
}

// ── Batch 4B: Emboss placement frame (upstream GLGizmoEmboss draws the
// active text volume's 3D bounding frame). 12 white edges around the
// selected volume's bounds, blended line pipeline, gated to GizmoEmboss (12).
bool RhiViewportRenderer::uploadEmbossFrameBuffer(QRhiResourceUpdateBatch *updates)
{
  if (updates == nullptr || rhi() == nullptr)
    return false;
  if (m_embossFrameBufferUploaded && !m_embossFrameDirty)
    return true;

  QVector<Vertex> frameVertices;
  if (m_gizmoMode == 12 /*GizmoEmboss*/) {
    const QList<int> selectedIndices = effectiveSelectedSourceIndices();
    PrepareSceneData::ModelBounds box;
    bool hasBox = false;
    for (const PrepareSceneData::ModelBatch &batch : m_prepareScene.modelBatches()) {
      if (!selectedIndices.contains(batch.sourceObjectIndex) || batch.vertexCount <= 0)
        continue;
      if (!hasBox) {
        box = batch.bounds;
        hasBox = true;
        continue;
      }
      box.minX = std::min(box.minX, batch.bounds.minX);
      box.minY = std::min(box.minY, batch.bounds.minY);
      box.minZ = std::min(box.minZ, batch.bounds.minZ);
      box.maxX = std::max(box.maxX, batch.bounds.maxX);
      box.maxY = std::max(box.maxY, batch.bounds.maxY);
      box.maxZ = std::max(box.maxZ, batch.bounds.maxZ);
    }
    if (hasBox) {
      const QVector<GizmoVertex> frame = GizmoGeometry::buildEmbossFrameVertices(
          QVector3D(box.minX, box.minY, box.minZ),
          QVector3D(box.maxX, box.maxY, box.maxZ));
      frameVertices.reserve(frame.size());
      for (const GizmoVertex &gv : frame)
        frameVertices.append(Vertex{gv.x, gv.y, gv.z, gv.r, gv.g, gv.b, gv.a});
    }
  }

  const quint32 bytes = quint32(frameVertices.size() * int(sizeof(Vertex)));
  if (!ensureBuffer(m_embossFrameBuffer, bytes, m_embossFrameBytes,
                    QRhiBuffer::VertexBuffer))
    return false;
  m_embossFrameVertexCount = quint32(frameVertices.size());
  if (m_embossFrameBuffer && bytes > 0)
    updates->uploadStaticBuffer(m_embossFrameBuffer.get(), 0, bytes, frameVertices.constData());
  m_embossFrameBufferUploaded = true;
  m_embossFrameDirty = false;
  return true;
}

void RhiViewportRenderer::renderEmbossFrame(QRhiCommandBuffer *cb)
{
  if (cb == nullptr || m_gizmoMode != 12 /*GizmoEmboss*/)
    return;
  if (!m_embossFrameBuffer || m_embossFrameVertexCount == 0
      || !m_translucentLinePipeline)
    return;
  setSrb(cb, m_srb.get());
  setPipeline(cb, m_translucentLinePipeline.get());
  const QRhiCommandBuffer::VertexInput binding(m_embossFrameBuffer.get(), 0);
  cb->setVertexInput(0, 1, &binding);
  cb->draw(m_embossFrameVertexCount);
}

// ── Phase 26: Preview segment pipeline ──────────────────────────────────────
// GCV1 wire format from PreviewViewModel: "GCV1" magic + int count +
// count * PackedSegment (76 bytes each). Each segment → 2 Line vertices
// (start xyz + end xyz, sharing RGBA), with GCode y↔z axis swap to GL space.
// Layer ranges are indexed per-layer for GPU draw-range filtering (D-26-02).
// Color is CPU-pre-baked by PreviewViewModel (D-26-03); renderer is opaque RGBA.

void RhiViewportRenderer::renderCutPlane(QRhiCommandBuffer *cb)
{
  if (cb == nullptr)
    return;
  if (m_gizmoMode != 5 /*GizmoCut*/)
    return;
  if (m_prepareScene.selectedSourceObjectIndex() < 0)
    return;

  if (m_translucentFillPipeline && m_cutPlaneFillBuffer && m_cutPlaneFillVertexCount > 0)
  {
    setSrb(cb, m_srb.get());
    setPipeline(cb, m_translucentFillPipeline.get());
    const QRhiCommandBuffer::VertexInput fillBinding(m_cutPlaneFillBuffer.get(), 0);
    cb->setVertexInput(0, 1, &fillBinding);
    cb->draw(m_cutPlaneFillVertexCount);
  }

  if (m_translucentLinePipeline && m_cutPlaneOutlineBuffer && m_cutPlaneOutlineVertexCount > 0)
  {
    setSrb(cb, m_srb.get());
    setPipeline(cb, m_translucentLinePipeline.get());
    const QRhiCommandBuffer::VertexInput outlineBinding(m_cutPlaneOutlineBuffer.get(), 0);
    cb->setVertexInput(0, 1, &outlineBinding);
    cb->draw(m_cutPlaneOutlineVertexCount);
  }
}


// ===========================================================================
// Phase 240 (GIZ-03): flatten hovered-facet highlight. Parses the
// [int32 vertexCount][x,y,z triple]* stream from
// EditorViewModel::flattenHoverData and renders the hovered facet as a
// translucent highlight (upstream recolors the hovered flatten plane,
// GLGizmoFlatten.cpp:107) while gizmoMode == GizmoFlatten (4).
// ===========================================================================
bool RhiViewportRenderer::uploadFlattenHoverBuffer(QRhiResourceUpdateBatch *updates)
{
  if (updates == nullptr || rhi() == nullptr)
    return false;
  if (m_flattenHoverBufferUploaded)
    return true;

  QVector<Vertex> vertices;
  if (m_flattenHoverData.size() >= 4) {
    qint32 vertexCount = 0;
    std::memcpy(&vertexCount, m_flattenHoverData.constData(), 4);
    const qint64 expected = 4 + qint64(vertexCount) * 3 * qint64(sizeof(float));
    if (vertexCount > 0 && m_flattenHoverData.size() >= expected) {
      const auto *coords = reinterpret_cast<const float *>(
          m_flattenHoverData.constData() + 4);
      vertices.reserve(vertexCount);
      for (qint32 i = 0; i < vertexCount; ++i) {
        const float *c = coords + qint64(i) * 3;
        Vertex v;
        // S4 re-review fix: the hover stream is already in the rendered
        // world frame (shared chain lift in EditorViewModel::flattenHoverPick)
        // -- upload verbatim, same as buildModelVertices.
        v.x = c[0];
        v.y = c[1];
        v.z = c[2];
        // Hover color: upstream FLATTEN_HOVER_COLOR is a strong cyan/blue.
        v.r = 0.118f;
        v.g = 0.565f;
        v.b = 1.0f;
        v.a = 0.55f;
        vertices.append(v);
      }
    }
  }

  const quint32 byteSize = quint32(vertices.size() * int(sizeof(Vertex)));
  if (!ensureBuffer(m_flattenHoverBuffer, byteSize, m_flattenHoverBufferBytes,
                    QRhiBuffer::VertexBuffer))
    return false;

  m_flattenHoverVertexCount = quint32(vertices.size());
  if (m_flattenHoverBuffer && byteSize > 0) {
    updates->uploadStaticBuffer(m_flattenHoverBuffer.get(), 0, byteSize,
                                vertices.constData());
  }
  m_flattenHoverBufferUploaded = true;
  return true;
}

void RhiViewportRenderer::renderFlattenHover(QRhiCommandBuffer *cb)
{
  if (cb == nullptr)
    return;
  // Gate to the Flatten gizmo only (mode 4).
  if (m_gizmoMode != 4)
    return;
  if (m_translucentFillPipeline == nullptr || m_flattenHoverBuffer == nullptr ||
      m_flattenHoverVertexCount == 0)
    return;

  setSrb(cb, m_srb.get());
  setPipeline(cb, m_translucentFillPipeline.get());
  const QRhiCommandBuffer::VertexInput binding(m_flattenHoverBuffer.get(), 0);
  cb->setVertexInput(0, 1, &binding);
  cb->draw(m_flattenHoverVertexCount);
}


#include "RenderPasses.h"

namespace OWzx
{

class GizmoPass final : public IRenderPass
{
public:
  explicit GizmoPass(RhiViewportRenderer &renderer) : m_renderer(renderer) {}

  const char *name() const override { return "GizmoPass"; }

  quint32 prepare(RhiFrameContext &frame, QRhiResourceUpdateBatch *updates) override
  {
    quint32 handled = 0;
    const quint32 channels = frame.pendingChannels;
    if (frame.canvasType == RhiViewport::CanvasPreview)
      return handled;

    if (channels & PrepareSceneData::DirtyGizmoBuffer) {
      bool ok = true;
      if (!m_renderer.m_gizmoVertexBufferUploaded)
        ok = m_renderer.uploadGizmoBuffer(updates) && ok;
      if (!m_renderer.m_selectionCenterBufferUploaded)
        ok = m_renderer.uploadSelectionCenterBuffer(updates) && ok;
      if (ok)
        handled |= PrepareSceneData::DirtyGizmoBuffer;
    }
    // Batch 4B: the rotate dial + emboss frame are content-gated by compare
    // (not registry bits) because their inputs change at drag-move rate and
    // rebuild only on a real change.
    m_renderer.updateRotateDialBuffers(updates);
    m_renderer.uploadEmbossFrameBuffer(updates);
    if ((channels & PrepareSceneData::DirtyCutPlane)
        && m_renderer.uploadCutPlaneBuffers(updates, frame.dirtyFlags)) {
      handled |= PrepareSceneData::DirtyCutPlane;
    }
    if ((channels & PrepareSceneData::DirtyBrushCursor)
        && m_renderer.uploadBrushCursorBuffer(updates)) {
      handled |= PrepareSceneData::DirtyBrushCursor;
    }
    return handled;
  }

  void render(RhiFrameContext &frame, QRhiCommandBuffer *cb) override
  {
    if (!frame.pipelinesReady || frame.canvasType == RhiViewport::CanvasPreview)
      return;

    m_renderer.renderCutPlane(cb);
    m_renderer.renderSelectionCenter(cb);
    m_renderer.renderSidebarHints(cb);
    m_renderer.renderMoveGizmo(cb);
    m_renderer.renderRotateGizmo(cb);
    m_renderer.renderScaleGizmo(cb);
    m_renderer.renderEmbossFrame(cb);
    m_renderer.renderBrushCursor(cb);
  }

private:
  RhiViewportRenderer &m_renderer;
};

std::unique_ptr<IRenderPass> createGizmoPass(RhiViewportRenderer &renderer)
{
  return std::make_unique<GizmoPass>(renderer);
}

} // namespace OWzx
