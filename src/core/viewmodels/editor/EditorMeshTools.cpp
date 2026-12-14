#include "core/viewmodels/editor/EditorViewModelInternal.h"
#include "core/services/project/CutContourSelection.h" // 5.2 B6: contour gates

#include "core/util/LocalPath.h"

using namespace OWzx::EditorInternal;


// Measure selection mode (对齐上游 GLGizmoMeasure)
int EditorViewModel::measureSelectionMode() const { return m_measureSelectionMode; }
void EditorViewModel::setMeasureSelectionMode(int mode)
{
  if (m_measureSelectionMode != mode)
  {
    m_measureSelectionMode = mode;
    // S1: the measure readouts re-derive from this mode -- the selection
    // cluster (which fans transformChanged) re-evaluates them.
    emitSelectionClusterChanged();
  }
}

// Support painting (对齐上游 GLGizmoFdmSupports)
int EditorViewModel::activePaintKind() const { return m_activePaintKind; }
void EditorViewModel::setActivePaintKind(int kind)
{
  if (m_activePaintKind != kind) {
    m_activePaintKind = kind;
    // S1: paint/flatten plane rides the paintDataChanged carrier.
    emitPaintClusterChanged();
    emit paintDataChanged();
  }
}
int EditorViewModel::supportPaintTool() const { return m_supportPaintTool; }
void EditorViewModel::setSupportPaintTool(int tool)
{
  if (m_supportPaintTool != tool)
  {
    m_supportPaintTool = tool;
    // S1: paint/flatten plane rides the paintDataChanged carrier.
  emitPaintClusterChanged();
  }
}

int EditorViewModel::supportPaintCursorType() const { return m_supportPaintCursorType; }
void EditorViewModel::setSupportPaintCursorType(int type)
{
  if (m_supportPaintCursorType != type)
  {
    m_supportPaintCursorType = type;
    // S1: paint/flatten plane rides the paintDataChanged carrier.
  emitPaintClusterChanged();
  }
}

int EditorViewModel::supportPaintToolType() const { return m_supportPaintToolType; }
void EditorViewModel::setSupportPaintToolType(int type)
{
  if (m_supportPaintToolType != type)
  {
    m_supportPaintToolType = type;
    // S1: paint/flatten plane rides the paintDataChanged carrier.
  emitPaintClusterChanged();
    // PAINT-GAPFILL-PORT: switching to/from the gap-fill tool changes the
    // paintOverlayData contents (the -3 fragment view), so the overlay
    // binding must re-evaluate (upstream tool click ->
    // request_update_render_data, GLGizmoPainterBase.cpp:377-386).
    emit paintDataChanged();
  }
}

float EditorViewModel::supportPaintCursorRadius() const { return m_supportPaintCursorRadius; }
void EditorViewModel::setSupportPaintCursorRadius(float radius)
{
  if (!qFuzzyCompare(m_supportPaintCursorRadius, radius))
  {
    m_supportPaintCursorRadius = radius;
    // S1: paint/flatten plane rides the paintDataChanged carrier.
  emitPaintClusterChanged();
  }
}

float EditorViewModel::supportPaintAngleThreshold() const { return m_supportPaintAngleThreshold; }
void EditorViewModel::setSupportPaintAngleThreshold(float angle)
{
  if (!qFuzzyCompare(m_supportPaintAngleThreshold, angle))
  {
    m_supportPaintAngleThreshold = angle;
    // S1: paint/flatten plane rides the paintDataChanged carrier.
  emitPaintClusterChanged();
  }
}

float EditorViewModel::supportPaintSmartFillAngle() const { return m_supportPaintSmartFillAngle; }
void EditorViewModel::setSupportPaintSmartFillAngle(float angle)
{
  if (!qFuzzyCompare(m_supportPaintSmartFillAngle, angle))
  {
    m_supportPaintSmartFillAngle = angle;
    // S1: paint/flatten plane rides the paintDataChanged carrier.
  emitPaintClusterChanged();
  }
}

float EditorViewModel::supportPaintGapArea() const { return m_supportPaintGapArea; }
void EditorViewModel::setSupportPaintGapArea(float area)
{
  if (!qFuzzyCompare(m_supportPaintGapArea, area))
  {
    m_supportPaintGapArea = area;
    // S1: paint/flatten plane rides the paintDataChanged carrier.
  emitPaintClusterChanged();
    // PAINT-GAPFILL-PORT: the threshold shapes the -3 fragment view in
    // paintOverlayData, so the overlay binding must re-evaluate (upstream
    // gap_area slider -> request_update_render_data,
    // GLGizmoFdmSupports.cpp:383-386).
    emit paintDataChanged();
  }
}

int EditorViewModel::mmuPaintTool() const { return m_mmuPaintTool; }
void EditorViewModel::setMmuPaintTool(int tool)
{
  if (m_mmuPaintTool != tool)
  {
    m_mmuPaintTool = tool;
    // S1: paint/flatten plane rides the paintDataChanged carrier.
  emitPaintClusterChanged();
    // PAINT-MMU-TOOLS: switching to/from the MMU gap-fill tool changes the
    // paintOverlayData contents (the -3 fragment view), so the overlay
    // binding must re-evaluate (upstream tool_changed ->
    // seed_fill_unselect_all_triangles + set_filter_state,
    // GLGizmoMmuSegmentation.cpp:536-541, 860-866).
    emit paintDataChanged();
  }
}

bool EditorViewModel::mmuBucketEdgeDetection() const
{
  return m_mmuBucketEdgeDetection;
}

void EditorViewModel::setMmuBucketEdgeDetection(bool on)
{
  if (m_mmuBucketEdgeDetection != on)
  {
    m_mmuBucketEdgeDetection = on;
    // S1: paint/flatten plane rides the paintDataChanged carrier.
  emitPaintClusterChanged();
  }
}

float EditorViewModel::paintHeightRange() const { return m_paintHeightRange; }
void EditorViewModel::setPaintHeightRange(float height)
{
  // PAINT-MMU-TOOLS: upstream clamps m_cursor_height to CursorHeightMin=0.1
  // / CursorHeightMax=8 (GLGizmoPainterBase.hpp:242-245) both on the slider
  // and on the Ctrl+wheel step (GLGizmoPainterBase.cpp:585-588).
  const float clamped = qBound(0.1f, height, 8.0f);
  if (!qFuzzyCompare(m_paintHeightRange, clamped))
  {
    m_paintHeightRange = clamped;
    // S1: paint/flatten plane rides the paintDataChanged carrier.
  emitPaintClusterChanged();
  }
}

double EditorViewModel::paintClippingPosition() const
{
  return m_paintClippingPosition;
}

void EditorViewModel::setPaintClippingPosition(double pos)
{
  const double clamped = qBound(0.0, pos, 1.0);
  if (qFuzzyCompare(m_paintClippingPosition, clamped))
    return;
  const bool activationChanged = (m_paintClippingPosition > 0.0) != (clamped > 0.0);
  m_paintClippingPosition = clamped;
  if (activationChanged)
    refreshPaintClipAnchor();
  emit paintClippingPositionChanged();
}

void EditorViewModel::resetPaintClippingPlane()
{
  setPaintClippingPosition(0.0);
}

bool EditorViewModel::supportPaintOnOverhangsOnly() const { return m_supportPaintOnOverhangsOnly; }
void EditorViewModel::setSupportPaintOnOverhangsOnly(bool on)
{
  if (m_supportPaintOnOverhangsOnly != on)
  {
    m_supportPaintOnOverhangsOnly = on;
    // S1: paint/flatten plane rides the paintDataChanged carrier.
  emitPaintClusterChanged();
  }
}

// Phase 240 (GIZ-02): overhang filter angle (upstream
// m_highlight_by_angle_threshold_deg, GLGizmoPainterBase.hpp:280).
float EditorViewModel::supportPaintOverhangAngle() const { return m_supportPaintOverhangAngle; }
void EditorViewModel::setSupportPaintOverhangAngle(float angle)
{
  if (!qFuzzyCompare(m_supportPaintOverhangAngle, angle))
  {
    m_supportPaintOverhangAngle = angle;
    // S1: paint/flatten plane rides the paintDataChanged carrier.
  emitPaintClusterChanged();
  }
}

bool EditorViewModel::supportEnable() const { return m_supportEnable; }
void EditorViewModel::setSupportEnable(bool enable)
{
  if (m_supportEnable != enable)
  {
    m_supportEnable = enable;
    // S1: paint/flatten plane rides the paintDataChanged carrier.
    emitPaintClusterChanged();
  }
}

int EditorViewModel::supportType() const { return m_supportType; }
void EditorViewModel::setSupportType(int type)
{
  if (m_supportType != type)
  {
    m_supportType = type;
    // S1: paint/flatten plane rides the paintDataChanged carrier.
    emitPaintClusterChanged();
  }
}

void EditorViewModel::setSupportPaintToolFromQml(int tool)
{
  // Map QML tool index to internal tool state
  // 0 = Enforcer, 1 = Blocker, 2 = Erase (None)
  int internalTool = (tool == 0) ? 1 : ((tool == 1) ? 2 : 0);
  setSupportPaintTool(internalTool);
}

void EditorViewModel::clearSupportPaintOnSelection()
{
  // Phase 122 (PAINT-04): clear Support paint on the selected object. Mirrors
  // upstream GLGizmoFdmSupports reset: PaintEngine.clearObject + reset the
  // ModelVolume supported_facets FacetsAnnotation + invalidate slice.
  const int obj = primarySelectedSourceIndex(this);
  if (obj >= 0) {
    if (OWzx::PaintEngine *engine = cachedPaintEngineForKind(int(PaintKind::Support)))
      engine->clearObject(obj);
    if (projectService_ && projectService_->rawModel() &&
        size_t(obj) < projectService_->rawModel()->objects.size()) {
      int vi = 0;
      for (auto *mv : projectService_->rawModel()->objects[size_t(obj)]->volumes) {
        if (mv) projectService_->clearPaintOnModelVolume(obj, vi, PaintKind::Support);
        ++vi;
      }
    }
  }
  // S1: paint/flatten plane rides the paintDataChanged carrier.
  emitPaintClusterChanged();
  emit paintDataChanged();
}

// ── Paint data management (对齐上游 TriangleSelector) ──────────────────────

int EditorViewModel::enforcedSupportCount() const
{
  int total = 0;
  for (const auto &obj : m_paintData)
    total += obj.enforcedCount();
  return total;
}

int EditorViewModel::blockedSupportCount() const
{
  int total = 0;
  for (const auto &obj : m_paintData)
    total += obj.blockedCount();
  return total;
}

int EditorViewModel::totalPaintedTriangleCount() const
{
  int total = 0;
  for (const auto &obj : m_paintData)
    for (const auto &tri : obj.triangles)
      if (tri.state != OWzx::SupportPaintState::None) ++total;
  return total;
}

void EditorViewModel::setTriangleSupportState(int objectIndex, int triangleIndex, int paintState)
{
  // 查找或创建 ObjectPaintData 条目
  for (auto &obj : m_paintData) {
    if (obj.objectIndex == objectIndex) {
      obj.setTriangleState(triangleIndex,
                           static_cast<OWzx::SupportPaintState>(paintState));
      emit paintDataChanged();
      return;
    }
  }
  // 新对象条目
  OWzx::ObjectPaintData newObj;
  newObj.objectIndex = objectIndex;
  newObj.setTriangleState(triangleIndex,
                           static_cast<OWzx::SupportPaintState>(paintState));
  m_paintData.push_back(newObj);
  emit paintDataChanged();
}

void EditorViewModel::clearAllPaintData()
{
  for (auto &obj : m_paintData)
    obj.clearAll();
  emit paintDataChanged();
}

// ── Seam painting (对齐上游 GLGizmoSeam) ──────────────────────────────────

int EditorViewModel::seamPaintTool() const { return m_seamPaintTool; }
void EditorViewModel::setSeamPaintTool(int tool)
{
  if (m_seamPaintTool != tool) { m_seamPaintTool = tool; // S1: paint/flatten plane rides the paintDataChanged carrier.
  emitPaintClusterChanged(); }
}
float EditorViewModel::seamPaintCursorRadius() const { return m_seamPaintCursorRadius; }
void EditorViewModel::setSeamPaintCursorRadius(float radius)
{
  if (!qFuzzyCompare(m_seamPaintCursorRadius, radius)) { m_seamPaintCursorRadius = radius; // S1: paint/flatten plane rides the paintDataChanged carrier.
  emitPaintClusterChanged(); }
}
bool EditorViewModel::seamPaintOnOverhangsOnly() const { return m_seamPaintOnOverhangsOnly; }
void EditorViewModel::setSeamPaintOnOverhangsOnly(bool on)
{
  if (m_seamPaintOnOverhangsOnly != on) { m_seamPaintOnOverhangsOnly = on; // S1: paint/flatten plane rides the paintDataChanged carrier.
  emitPaintClusterChanged(); }
}
int EditorViewModel::paintLockAxis() const { return m_paintLockAxis; }
void EditorViewModel::setPaintLockAxis(int axis)
{
  // 0=off, 1=Vertical, 2=Horizontal; out-of-range falls back to off.
  const int clamped = qBound(0, axis, 2);
  if (m_paintLockAxis != clamped) { m_paintLockAxis = clamped; // S1: paint/flatten plane rides the paintDataChanged carrier.
  emitPaintClusterChanged(); }
}
void EditorViewModel::clearSeamPaintOnSelection()
{
  // Phase 122 (PAINT-04): clear Seam paint on the selected object. Mirrors
  // upstream GLGizmoSeam reset: PaintEngine.clearObject + reset seam_facets.
  const int obj = primarySelectedSourceIndex(this);
  if (obj >= 0) {
    if (OWzx::PaintEngine *engine = cachedPaintEngineForKind(int(PaintKind::Seam)))
      engine->clearObject(obj);
    if (projectService_ && projectService_->rawModel() &&
        size_t(obj) < projectService_->rawModel()->objects.size()) {
      int vi = 0;
      for (auto *mv : projectService_->rawModel()->objects[size_t(obj)]->volumes) {
        if (mv) projectService_->clearPaintOnModelVolume(obj, vi, PaintKind::Seam);
        ++vi;
      }
    }
  }
  // S1: paint/flatten plane rides the paintDataChanged carrier.
  emitPaintClusterChanged();
  emit paintDataChanged();
}

// ── Hollow gizmo (对齐上游 GLGizmoHollow) ─────────────────────────────────

bool EditorViewModel::hollowEnabled() const { return m_hollowEnabled; }
void EditorViewModel::setHollowEnabled(bool on)
{
  if (m_hollowEnabled != on) { m_hollowEnabled = on; emit hollowToolChanged(); }
}
float EditorViewModel::hollowHoleRadius() const { return m_hollowHoleRadius; }
void EditorViewModel::setHollowHoleRadius(float r)
{
  if (!qFuzzyCompare(m_hollowHoleRadius, r)) { m_hollowHoleRadius = r; emit hollowToolChanged(); }
}
float EditorViewModel::hollowHoleHeight() const { return m_hollowHoleHeight; }
void EditorViewModel::setHollowHoleHeight(float h)
{
  if (!qFuzzyCompare(m_hollowHoleHeight, h)) { m_hollowHoleHeight = h; emit hollowToolChanged(); }
}
float EditorViewModel::hollowOffset() const { return m_hollowOffset; }
void EditorViewModel::setHollowOffset(float v)
{
  if (!qFuzzyCompare(m_hollowOffset, v)) { m_hollowOffset = v; emit hollowToolChanged(); }
}
float EditorViewModel::hollowQuality() const { return m_hollowQuality; }
void EditorViewModel::setHollowQuality(float v)
{
  if (!qFuzzyCompare(m_hollowQuality, v)) { m_hollowQuality = v; emit hollowToolChanged(); }
}
float EditorViewModel::hollowClosingDistance() const { return m_hollowClosingDistance; }
void EditorViewModel::setHollowClosingDistance(float v)
{
  if (!qFuzzyCompare(m_hollowClosingDistance, v)) { m_hollowClosingDistance = v; emit hollowToolChanged(); }
}
int EditorViewModel::hollowHoleCount() const { return m_hollowHoleCount; }
QByteArray EditorViewModel::hollowMarkerData() const { return m_hollowMarkerData; }

void EditorViewModel::deleteSelectedHollowPoints()
{
  // Phase HOLLOW: clear the selected object's drain holes (对齐上游
  // GLGizmoHollow delete selection). MVP clears all holes on the primary
  // selected object; per-point selection/selection-rect is a later refinement.
  const int obj = primarySelectedSourceIndex(this);
  if (obj >= 0 && projectService_) {
    projectService_->clearObjectDrainHoles(obj);
    rebuildHollowMarkerData();
  }
  m_hollowHoleCount = 0;
  emit stateChanged();
  emit hollowDataChanged();
}

void EditorViewModel::refreshHollowMarkers()
{
  // Phase 220 (HOLLOW-REFRESH): rebuild the marker stream + hole count for
  // the current selection. Called from QML on gizmo-mode change so drain
  // holes loaded from 3MF render when the user enters the Hollow gizmo,
  // without needing a place/delete first.
  rebuildHollowMarkerData();
  const int obj = primarySelectedSourceIndex(this);
  m_hollowHoleCount = (obj >= 0 && projectService_) ? projectService_->objectDrainHoleCount(obj) : 0;
  emit stateChanged();
  emit hollowDataChanged();
}

bool EditorViewModel::placeHollowPoint(int pickedSourceIndex, QVector3D rayOrigin, QVector3D rayDir)
{
  // Phase HOLLOW (对齐上游 GLGizmoHollow::on_mouse → unproject_on_mesh):
  // cast the world ray through the picked object's volumes, take the nearest
  // mesh-local intersection, and append a sla::DrainHole there. Reuses the
  // shared SceneRaycaster (same instance the measure/paint paths use) and,
  // since S4, the shared pick/render transform chain.
  if (!projectService_ || pickedSourceIndex < 0)
    return false;

  const VolumeRaycastResult pick = raycastObjectVolumes(
      projectService_, m_sceneRaycaster, pickedSourceIndex, rayOrigin, rayDir);
  if (!pick.hasHit)
    return false; // ray missed every volume -- no hole placed
  const OWzx::SceneRaycasterHit &hit = pick.hit;
  const Slic3r::Transform3d &worldTransform = pick.worldTransform;

  // SceneRaycasterHit exposes worldNormal but DrainHole::normal lives in
  // mesh-local space. Convert via the inverse of the world transform's
  // linear part (translation does not affect normals).
  Slic3r::Vec3d localNormalD = worldTransform.linear().inverse() * hit.worldNormal;
  Slic3r::Vec3f localNormal(float(localNormalD.x()), float(localNormalD.y()),
                            float(localNormalD.z()));

  // Append the hole. pos is already mesh-local (SceneRaycasterHit preserves it).
  const bool ok = projectService_->appendObjectDrainHole(
      hit.objectIndex,
      hit.meshLocalPosition.x(), hit.meshLocalPosition.y(), hit.meshLocalPosition.z(),
      localNormal.x(), localNormal.y(), localNormal.z(),
      m_hollowHoleRadius, m_hollowHoleHeight);
  if (!ok)
    return false;

  rebuildHollowMarkerData();
  m_hollowHoleCount =
      projectService_->objectDrainHoleCount(pickedSourceIndex);
  emit stateChanged();
  emit hollowDataChanged();
  return true;
}

void EditorViewModel::rebuildHollowMarkerData()
{
  // Flatten the selected object's drain holes into a packed world-space
  // vertex byte stream for RhiViewportRenderer. Each hole is rendered as a
  // small disc oriented along its mesh-local normal, lifted to world space by
  // the object transform. Packed format (consumed by uploadHollowMarkerBuffer,
  // RhiViewportRenderer.cpp): [uint32 vertex count] + N * GizmoVertex
  // (7 floats: x,y,z, r,g,b,a). NOTE: NOT the paintOverlayData layout.
  m_hollowMarkerData.clear();
  const int obj = primarySelectedSourceIndex(this);
  if (!projectService_ || obj < 0)
    return;

  const QVariantList holes = projectService_->objectDrainHoles(obj);
  if (holes.isEmpty())
    return;

  // Object world transform (to lift mesh-local hole positions to world space).
  // S4: the shared pick/render chain instead of the retired decomposed
  // rebuild -- the markers must sit on the rendered mesh under any instance
  // rotation. Volume 0 (the body volume the holes are seeded from).
  const Slic3r::Transform3d worldTransform =
      volumeChainFor(loadVolumeChainSource(projectService_), obj, 0);

  // Build a cylinder per hole (对齐上游 GLGizmoHollow::render_points which
  // renders a cylinder along the hole normal). We generate the cylinder
  // inline (mesh-local, along -Z offset by height, then rotated to the hole
  // normal) rather than calling DrainHole::to_mesh() so the link does not
  // pull OpenVDB symbols (Hollowing.cpp's other code depends on VDB; the SLA
  // slice path is permanently out of scope). Each cylinder is 16 segments,
  // two end caps + side wall, lifted to world space by the object transform.
  // Reuse the canonical GizmoVertex layout (7 floats) shared with renderer.
  std::vector<GizmoVertex> verts;
  constexpr float kMarkerColor[4] = {0.95f, 0.35f, 0.35f, 0.85f}; // red-ish, semi-transparent
  constexpr int kSegs = 16;
  // ~96 triangles per cylinder (2 caps*16 + side 16*2) * 3 verts.
  verts.reserve(int(holes.size()) * 96 * 3);

  auto pushTri = [&verts, &kMarkerColor](const Slic3r::Vec3f &a, const Slic3r::Vec3f &b,
                                         const Slic3r::Vec3f &c) {
    verts.push_back({a.x(), a.y(), a.z(), kMarkerColor[0], kMarkerColor[1], kMarkerColor[2], kMarkerColor[3]});
    verts.push_back({b.x(), b.y(), b.z(), kMarkerColor[0], kMarkerColor[1], kMarkerColor[2], kMarkerColor[3]});
    verts.push_back({c.x(), c.y(), c.z(), kMarkerColor[0], kMarkerColor[1], kMarkerColor[2], kMarkerColor[3]});
  };

  for (const QVariant &hv : holes) {
    const QVariantMap hm = hv.toMap();
    const Slic3r::Vec3f pos(hm.value(QStringLiteral("px")).toFloat(),
                            hm.value(QStringLiteral("py")).toFloat(),
                            hm.value(QStringLiteral("pz")).toFloat());
    const Slic3r::Vec3f n(hm.value(QStringLiteral("nx")).toFloat(),
                          hm.value(QStringLiteral("ny")).toFloat(),
                          hm.value(QStringLiteral("nz")).toFloat());
    const float radius = hm.value(QStringLiteral("radius")).toFloat();
    const float height = hm.value(QStringLiteral("height")).toFloat();
    // Build the cylinder in mesh-local space. Base ring at pos (on the
    // surface), top ring along +normal by height. Two perpendicular axes
    // tangent to the normal orient the rings.
    Slic3r::Vec3f axis = std::abs(n.x()) > 0.9f ? Slic3r::Vec3f::UnitY()
                                                 : Slic3r::Vec3f::UnitX();
    Slic3r::Vec3f u = n.cross(axis).normalized();
    Slic3r::Vec3f v = n.cross(u).normalized();
    const Slic3r::Vec3f top = pos + n * height;
    // Ring points (base + top).
    std::vector<Slic3r::Vec3f> baseRing(kSegs), topRing(kSegs);
    for (int s = 0; s < kSegs; ++s) {
      const float ang = float(s) * 2.f * float(M_PI) / float(kSegs);
      const Slic3r::Vec3f off = (u * std::cos(ang) + v * std::sin(ang)) * radius;
      baseRing[s] = pos + off;
      topRing[s] = top + off;
    }
    // Side wall (quads = 2 tris each).
    for (int s = 0; s < kSegs; ++s) {
      const int s2 = (s + 1) % kSegs;
      // Lift each mesh-local vertex to world space via worldTransform.
      auto W = [&](const Slic3r::Vec3f &p) {
        const Slic3r::Vec3d wp = worldTransform * p.cast<double>();
        return Slic3r::Vec3f(float(wp.x()), float(wp.y()), float(wp.z()));
      };
      pushTri(W(baseRing[s]), W(baseRing[s2]), W(topRing[s]));
      pushTri(W(baseRing[s2]), W(topRing[s2]), W(topRing[s]));
    }
  }

  // Pack: 4-byte vertex count (uint32 LE) + raw vertex bytes.
  const uint32_t count = uint32_t(verts.size());
  const int totalBytes = 4 + int(verts.size()) * int(sizeof(GizmoVertex));
  m_hollowMarkerData.resize(totalBytes);
  char *out = m_hollowMarkerData.data();
  std::memcpy(out, &count, 4);
  std::memcpy(out + 4, verts.data(), verts.size() * sizeof(GizmoVertex));
}

// ── Simplify gizmo (对齐上游 GLGizmoSimplify) ──

int EditorViewModel::simplifyWantedCount() const { return m_simplifyWantedCount; }
void EditorViewModel::setSimplifyWantedCount(int count)
{
  if (m_simplifyWantedCount == count)
    return;
  m_simplifyWantedCount = count;
  simplifyPreviewCancel();
  emit meshToolChanged();
}
float EditorViewModel::simplifyMaxError() const { return m_simplifyMaxError; }
void EditorViewModel::setSimplifyMaxError(float error)
{
  if (qFuzzyCompare(m_simplifyMaxError, error))
    return;
  m_simplifyMaxError = error;
  simplifyPreviewCancel();
  emit meshToolChanged();
}

bool EditorViewModel::simplifySelected()
{
  if (!projectService_)
    return false;
  const int idx = selectedSourceObjectIndex();
  if (idx < 0)
    return false;

  // Capture undo snapshot before simplification
  auto *cmd = new SimplifyCommand(idx, m_simplifyWantedCount, m_simplifyMaxError, projectService_, this);

  bool ok = projectService_->simplifyObject(idx, m_simplifyWantedCount, m_simplifyMaxError);
  if (ok)
  {
    if (m_undoManager)
      m_undoManager->push(cmd);
    refreshMeshCacheAndFitHint();
    rebuildObjectEntriesFromService();
    emit stateChanged();
  }
  else
  {
    delete cmd;
  }
  return ok;
}

int EditorViewModel::selectedObjectTriangleCount() const
{
  if (!projectService_)
    return 0;
  const int idx = selectedSourceObjectIndex();
  if (idx < 0)
    return 0;
  return projectService_->objectTriangleCount(idx);
}

// ── Object info (对齐上游 Plater::show_object_info) ──

QString EditorViewModel::selectedObjectInfoText() const
{
  const int idx = selectedSourceObjectIndex();
  if (idx < 0 || !projectService_)
    return {};

  const QString name = projectService_->objectNames().value(idx);
  // Q8(1): read through the memoized getter so the info text tracks the
  // selected object's bbox, not a stale whole-plate value.
  const QVector4D dims = measureDimensions();

  if (dims.x() <= 0)
    return name;

  // 对齐上游格式: "Object name" + "Size: X x Y x Z mm" + "Volume: V mm3" + "Triangles: N"
  QString info = QStringLiteral("%1 | %2 x %3 x %4 mm")
      .arg(name)
      .arg(dims.x(), 0, 'f', 2)
      .arg(dims.y(), 0, 'f', 2)
      .arg(dims.z(), 0, 'f', 2);

  const int triangles = selectedObjectTriangles();
  if (triangles > 0)
    info += QStringLiteral(" | %1 triangles").arg(triangles);

  const float vol = projectService_->objectVolume(idx);
  if (vol > 0.f)
    info += QStringLiteral(" | %1 mm\u00B3").arg(QLocale().toString(vol, 'f', 1));

  return info;
}

int EditorViewModel::selectedObjectTriangles() const
{
  return selectedObjectTriangleCount();
}

int EditorViewModel::selectedObjectOpenEdges() const
{
  const int idx = selectedSourceObjectIndex();
  if (idx < 0 || !projectService_)
    return 0;
  return projectService_->objectOpenEdges(idx);
}

int EditorViewModel::selectedObjectRepairedErrors() const
{
  const int idx = selectedSourceObjectIndex();
  if (idx < 0 || !projectService_)
    return 0;
  return projectService_->objectRepairedErrors(idx);
}

bool EditorViewModel::selectedObjectIsManifold() const
{
  return selectedObjectOpenEdges() == 0;
}

bool EditorViewModel::repairSelectedObject()
{
  if (!projectService_)
    return false;
  const int obj = selectedSourceObjectIndex();
  if (obj < 0) {
    const QString message = tr("请先选择一个对象");
    emit objectRepairFinished(false, 0, 0, message);
    return false;
  }
  const int openEdgesBefore = projectService_->objectOpenEdges(obj);
  if (openEdgesBefore == 0) {
    // Upstream FixModelByCgal skips a mesh that is already manifold; report
    // the no-op (the context-menu action stays visible so the readout is
    // honest) without touching undo, slice results or the mesh cache.
    emit objectRepairFinished(true, 0, 0,
                              tr("模型已是完整流形，无需修复"));
    return true;
  }
  // Repair every model-part volume of the object in one undo step. Non-model
  // parts (negative/modifier/support volumes) are left untouched, exactly
  // like the upstream fix_mesh loop (FixModelByCgal.cpp).
  QList<QPair<int, int>> pairs;
  const int volumeCount = projectService_->objectVolumeCount(obj);
  for (int volumeIndex = 0; volumeIndex < volumeCount; ++volumeIndex) {
    if (projectService_->objectVolumeType(obj, volumeIndex) == 0)
      pairs.append({obj, volumeIndex});
  }
  if (pairs.isEmpty()) {
    const QString message = tr("选中对象没有可修复的模型体积");
    emit objectRepairFinished(false, openEdgesBefore, openEdgesBefore, message);
    return false;
  }
  const bool keepPainting =
      QSettings(QStringLiteral("OWzx"), QStringLiteral("UI"))
          .value(QStringLiteral("keep_painting"), false).toBool();
  ObjectSnapshotCommand *command =
      m_undoManager
          ? new ObjectSnapshotCommand(obj, tr("Fix model"), projectService_)
          : nullptr;
  QString error;
  const bool ok =
      projectService_->repairObjectVolumesWithCgal(pairs, keepPainting, &error);
  if (!ok) {
    // Volumes repaired before a failure keep their new mesh (upstream); do
    // not push the half-applied state so undo cannot cross the failure.
    delete command;
    statusText_ = error.isEmpty() ? tr("模型修复失败") : error;
    emit stateChanged();
    emit objectRepairFinished(false, openEdgesBefore, openEdgesBefore,
                              statusText_);
    return false;
  }
  if (command) {
    command->setAfterState();
    m_undoManager->push(command);
  }
  rebuildObjectEntriesFromService();
  refreshMeshCacheAndFitHint();
  invalidateSliceResultsForCurrentPlate();
  const int openEdgesAfter = projectService_->objectOpenEdges(obj);
  const int repairedEdges = qMax(0, openEdgesBefore - openEdgesAfter);
  statusText_ = tr("模型已修复");
  emit stateChanged();
  const QString message =
      openEdgesAfter == 0
          ? tr("模型已修复：已修复 %1 条开放边").arg(repairedEdges)
          : tr("模型修复完成：仍有 %1 条开放边未修复").arg(openEdgesAfter);
  emit objectRepairFinished(true, openEdgesBefore, openEdgesAfter, message);
  return true;
}

// ── MMU segmentation gizmo (对齐上游 GLGizmoMmuSegmentation) ──

int EditorViewModel::mmuSelectedExtruder() const { return m_mmuSelectedExtruder; }
void EditorViewModel::setMmuSelectedExtruder(int idx) { m_mmuSelectedExtruder = idx; // S1: paint/flatten plane rides the paintDataChanged carrier.
  emitPaintClusterChanged(); }
int EditorViewModel::mmuExtruderCount() const
{
  // Bind to the configured filament count (对齐上游 extruders count) instead
  // of a hard-coded 4. Falls back to the legacy constant when no project is
  // loaded, so the gizmo stays usable pre-load.
  if (projectService_)
    if (int n = projectService_->filamentCount(); n > 0)
      return n;
  return m_mmuExtruderCount;
}
QStringList EditorViewModel::mmuExtruderColors() const
{
  if (projectService_)
    return projectService_->plateFilamentColours();
  return {};
}

bool EditorViewModel::clearMmuSegmentation()
{
  // Phase 123 (PAINT-05): clear MMU segmentation paint on the selected object.
  // Mirrors upstream GLGizmoMmuSegmentation reset: PaintEngine.clearObject +
  // reset mmu_segmentation_facets.
  const int obj = primarySelectedSourceIndex(this);
  if (obj >= 0) {
    if (OWzx::PaintEngine *engine = cachedPaintEngineForKind(int(PaintKind::Mmu)))
      engine->clearObject(obj);
    if (projectService_ && projectService_->rawModel() &&
        size_t(obj) < projectService_->rawModel()->objects.size()) {
      int vi = 0;
      for (auto *mv : projectService_->rawModel()->objects[size_t(obj)]->volumes) {
        if (mv) projectService_->clearPaintOnModelVolume(obj, vi, PaintKind::Mmu);
        ++vi;
      }
    }
  }
  emit stateChanged();
  emit paintDataChanged();
  return true;
}

// ── Drill gizmo (对齐上游 GLGizmoDrill) ──

float EditorViewModel::drillRadius() const { return m_drillRadius; }
void EditorViewModel::setDrillRadius(float r) { m_drillRadius = r; emit meshToolChanged(); }
float EditorViewModel::drillDepth() const { return m_drillDepth; }
void EditorViewModel::setDrillDepth(float d) { m_drillDepth = d; emit meshToolChanged(); }
int EditorViewModel::drillShape() const { return m_drillShape; }
void EditorViewModel::setDrillShape(int s) { m_drillShape = s; emit meshToolChanged(); }
int EditorViewModel::drillDirection() const { return m_drillDirection; }
void EditorViewModel::setDrillDirection(int d) { m_drillDirection = d; emit meshToolChanged(); }
bool EditorViewModel::drillOneLayerOnly() const { return m_drillOneLayerOnly; }
void EditorViewModel::setDrillOneLayerOnly(bool v) { m_drillOneLayerOnly = v; emit meshToolChanged(); }
bool EditorViewModel::drillSelected()
{
  if (!projectService_)
    return false;
  const int idx = selectedSourceObjectIndex();
  if (idx < 0)
    return false;

  // Capture undo snapshot before drilling
  auto *cmd = new DrillCommand(idx, m_drillRadius, m_drillDepth, m_drillShape, m_drillDirection, m_drillOneLayerOnly, projectService_, this);

  // Delegate to real drillObject API (对齐上游 GLGizmoDrill → sla::hollow_mesh_and_drill)
  bool ok = projectService_->drillObject(idx, m_drillRadius, m_drillDepth, m_drillShape, m_drillDirection, m_drillOneLayerOnly);
  if (ok)
  {
    if (m_undoManager)
      m_undoManager->push(cmd);
    refreshMeshCacheAndFitHint();
    rebuildObjectEntriesFromService();
    emit stateChanged();
  }
  else
  {
    delete cmd;
  }
  return ok;
}

// ── Emboss gizmo (对齐上游 GLGizmoEmboss) ──

QString EditorViewModel::embossText() const { return m_embossText; }
void EditorViewModel::setEmbossText(const QString &t) { m_embossText = t; emit meshToolChanged(); }
float EditorViewModel::embossHeight() const { return m_embossHeight; }
void EditorViewModel::setEmbossHeight(float h) { m_embossHeight = h; emit meshToolChanged(); }
float EditorViewModel::embossDepth() const { return m_embossDepth; }
void EditorViewModel::setEmbossDepth(float d) { m_embossDepth = d; emit meshToolChanged(); }
// Phase 144 (EMB-01): font path accessor + font list proxy.
QString EditorViewModel::embossFontPath() const { return m_embossFontPath; }
void EditorViewModel::setEmbossFontPath(const QString &path) { m_embossFontPath = path; emit meshToolChanged(); }

// Phase 158 (EMBO-F01): style axes accessors. boldness + italic map to
// upstream FontProp fields; use-surface + curve-projection are projection
// concepts (geometry deformation deferred — see header note).
float EditorViewModel::embossBoldness() const { return m_embossBoldness; }
void EditorViewModel::setEmbossBoldness(float b) { m_embossBoldness = b; emit meshToolChanged(); }
bool EditorViewModel::embossItalic() const { return m_embossItalic; }
void EditorViewModel::setEmbossItalic(bool i) { m_embossItalic = i; emit meshToolChanged(); }
bool EditorViewModel::embossUseSurface() const { return m_embossUseSurface; }
void EditorViewModel::setEmbossUseSurface(bool u) { m_embossUseSurface = u; emit meshToolChanged(); }
bool EditorViewModel::embossCurveProjection() const { return m_embossCurveProjection; }
void EditorViewModel::setEmbossCurveProjection(bool c) { m_embossCurveProjection = c; emit meshToolChanged(); }
// Phase 158 (EMBO-F02): SVG depth-modifier accessor.
float EditorViewModel::svgDepthModifier() const { return m_svgDepthModifier; }
void EditorViewModel::setSvgDepthModifier(float m) { m_svgDepthModifier = m; emit meshToolChanged(); }
QVariantList EditorViewModel::embossFontList() const
{
  return projectService_ ? projectService_->embossFontList() : QVariantList{};
}
bool EditorViewModel::embossSelected()
{
  if (!projectService_)
    return false;
  // Phase 146 (EMB-05): first-object fallback (parallel to addTextObject).
  int idx = selectedSourceObjectIndex();
  if (idx < 0)
  {
    const QList<int> plateObjs = projectService_->currentPlateObjectIndices();
    if (!plateObjs.isEmpty())
      idx = plateObjs.first();
  }
  if (idx < 0 || m_embossText.isEmpty())
    return false;

  // Capture undo command before adding emboss volume
  auto *cmd = new AddVolumeCommand(idx, 2 /* emboss */, m_embossText, projectService_, this);

  // Phase 144 (EMB-01/02): forward the user-selected font path + embossHeight/
  // embossDepth to the service before invoking addTextVolume. The service uses
  // these to drive Emboss::create_font_file + FontProp.size_in_mm + ProjectZ depth.
  // Pre-Phase-144 these were hardcoded (arial.ttf / 10mm / 2mm) inside the service.
  projectService_->setEmbossFont(m_embossFontPath);
  projectService_->setEmbossHeight(m_embossHeight);
  projectService_->setEmbossDepth(m_embossDepth);
  // Phase 158 (EMBO-F01): forward the style axes so the service has a
  // consistent snapshot before addTextVolume runs (mirrors the
  // font/height/depth forwarding above).
  projectService_->setEmbossBoldness(m_embossBoldness);
  projectService_->setEmbossItalic(m_embossItalic);
  projectService_->setEmbossUseSurface(m_embossUseSurface);
  projectService_->setEmbossCurveProjection(m_embossCurveProjection);

  // Delegate to the real addTextVolume API (对齐上游 GLGizmoEmboss → Emboss::text2shapes)
  bool ok = projectService_->addTextVolume(idx, m_embossText);
  if (ok)
  {
    if (m_undoManager)
      m_undoManager->push(cmd);
    rebuildObjectEntriesFromService();
    refreshMeshCacheAndFitHint();
    emit stateChanged();
  }
  else
  {
    delete cmd;
  }
  return ok;
}

// Phase 145 (EMB-03): async emboss. Forwards the font path + height + depth
// to the service then dispatches addTextVolumeAsync. The result arrives later
// via the embossVolumeAdded/Failed signals (which we re-emit from the service's
// signals — connection is wired here idempotently). Cancels any in-flight
// async emboss before starting this one.
void EditorViewModel::embossSelectedAsync()
{
  if (!projectService_)
    return;
  // Phase 146 (EMB-05): first-object fallback (parallel to sync path).
  int idx = selectedSourceObjectIndex();
  if (idx < 0)
  {
    const QList<int> plateObjs = projectService_->currentPlateObjectIndices();
    if (!plateObjs.isEmpty())
      idx = plateObjs.first();
  }
  if (idx < 0 || m_embossText.isEmpty())
    return;
  // Forward the current Q_PROPERTY inputs (parallel to the sync path).
  projectService_->setEmbossFont(m_embossFontPath);
  projectService_->setEmbossHeight(m_embossHeight);
  projectService_->setEmbossDepth(m_embossDepth);
  // Phase 158 (EMBO-F01): forward the style axes so the service has a
  // consistent snapshot before addTextVolume runs (mirrors the
  // font/height/depth forwarding above).
  projectService_->setEmbossBoldness(m_embossBoldness);
  projectService_->setEmbossItalic(m_embossItalic);
  projectService_->setEmbossUseSurface(m_embossUseSurface);
  projectService_->setEmbossCurveProjection(m_embossCurveProjection);
  // Wire service signals → viewmodel signals (idempotent — UniqueConnection).
  connect(projectService_, &ProjectService::embossVolumeAdded,
          this, [this](int objectIndex, const QString &volumeName) {
            // Refresh the volume entries + mesh cache so the new volume shows
            // up in the UI, then re-emit the signal for QML.
            rebuildObjectEntriesFromService();
            refreshMeshCacheAndFitHint();
            emit stateChanged();
            emit embossVolumeAdded(objectIndex, volumeName);
            if (m_embossRunning)
            {
              m_embossRunning = false;
              emit embossRunningChanged();
            }
          }, Qt::UniqueConnection);
  connect(projectService_, &ProjectService::embossVolumeFailed,
          this, [this](const QString &reason) {
            qWarning("[EditorViewModel] async emboss failed: %s", qUtf8Printable(reason));
            emit embossVolumeFailed(reason);
            if (m_embossRunning)
            {
              m_embossRunning = false;
              emit embossRunningChanged();
            }
          }, Qt::UniqueConnection);
  // Phase 196 (FEAT-01): mark running so QML shows the spinner (CxBusyIndicator)
  // during the async text generation.
  if (!m_embossRunning)
  {
    m_embossRunning = true;
    emit embossRunningChanged();
  }
  projectService_->addTextVolumeAsync(idx, m_embossText);
}

void EditorViewModel::cancelEmboss()
{
  if (projectService_)
    projectService_->cancelEmbossVolume();
  if (m_embossRunning)
  {
    m_embossRunning = false;
    emit embossRunningChanged();
  }
}

// Phase 196 (FEAT-01): true while an async emboss job is in flight.
bool EditorViewModel::embossRunning() const
{
  return m_embossRunning;
}

// ===========================================================================
// Phase 240 (GIZ-06): emboss in-place editing (upstream GLGizmoEmboss edits
// the SELECTED text volume's TextConfiguration and re-generates its mesh in
// place instead of appending a new volume).
// ===========================================================================
bool EditorViewModel::embossEditingExistingVolume() const
{
  if (!projectService_ || m_selectedVolumeObjectSourceIndex < 0 || m_selectedVolumeIndex < 0)
    return false;
  const QVariantMap cfg = projectService_->volumeTextConfiguration(
      m_selectedVolumeObjectSourceIndex, m_selectedVolumeIndex);
  return cfg.value(QStringLiteral("valid")).toBool();
}

bool EditorViewModel::loadEmbossFromSelectedVolume()
{
  if (!projectService_ || m_selectedVolumeObjectSourceIndex < 0 || m_selectedVolumeIndex < 0)
    return false;
  const QVariantMap cfg = projectService_->volumeTextConfiguration(
      m_selectedVolumeObjectSourceIndex, m_selectedVolumeIndex);
  if (!cfg.value(QStringLiteral("valid")).toBool())
    return false;

  // Populate the emboss panel from the stored TextConfiguration (upstream
  // GLGizmoEmboss on_activate loads the volume's text configuration).
  m_embossText = cfg.value(QStringLiteral("text")).toString();
  m_embossFontPath = cfg.value(QStringLiteral("fontPath")).toString();
  m_embossHeight = float(cfg.value(QStringLiteral("height")).toDouble());
  m_embossDepth = float(cfg.value(QStringLiteral("depth")).toDouble());
  m_embossBoldness = float(cfg.value(QStringLiteral("boldness")).toDouble());
  m_embossItalic = cfg.value(QStringLiteral("italic")).toBool();
  emit stateChanged();
  return true;
}

bool EditorViewModel::updateEmbossVolume()
{
  if (!projectService_)
    return false;

  // Create-mode fallback: when the selected volume is not a text volume,
  // keep the legacy add-volume behavior (the panel button works in both
  // modes).
  if (!embossEditingExistingVolume())
    return embossSelected();

  const int obj = m_selectedVolumeObjectSourceIndex;
  const int vol = m_selectedVolumeIndex;
  if (obj < 0 || vol < 0 || m_embossText.isEmpty())
    return false;

  // Forward the current panel state to the service (same snapshot the
  // create path takes).
  projectService_->setEmbossFont(m_embossFontPath);
  projectService_->setEmbossHeight(m_embossHeight);
  projectService_->setEmbossDepth(m_embossDepth);
  projectService_->setEmbossBoldness(m_embossBoldness);
  projectService_->setEmbossItalic(m_embossItalic);
  projectService_->setEmbossUseSurface(m_embossUseSurface);
  projectService_->setEmbossCurveProjection(m_embossCurveProjection);

  const bool ok = projectService_->updateTextVolume(obj, vol, m_embossText);
  if (ok)
  {
    // v5.16 undo pattern (Phase 240 GIZ-06): the BEFORE snapshot was captured
    // in the command constructor; record the AFTER snapshot so redo
    // reproduces the regenerated mesh (upstream takes an UndoRedo snapshot
    // per emboss edit).
    if (m_undoManager)
    {
      const QString volName = projectService_->objectVolumeName(obj, vol);
      auto *cmd = new UpdateVolumeMeshCommand(obj, vol, volName,
                                              projectService_, this);
      cmd->setVolumeType(projectService_->objectVolumeType(obj, vol));
      cmd->setAfterSnapshot(projectService_->captureVolumeMeshSnapshot(obj, vol));
      m_undoManager->push(cmd);
    }
    rebuildObjectEntriesFromService();
    refreshMeshCacheAndFitHint();
    invalidateSliceResultsForCurrentPlate();
    statusText_ = tr("Text volume updated");
  }
  else
  {
    statusText_ = projectService_->lastError();
  }
  emit stateChanged();
  return ok;
}

// ===========================================================================
// Phase 240 (GIZ-06): simplify three-stage preview (upstream GLGizmoSimplify
// start/preview/apply + cancel). The preview runs the decimation on a mesh
// COPY (no model mutation); Apply commits through simplifySelected() (which
// pushes the SimplifyCommand undo entry); Cancel just drops the count.
// ===========================================================================
void EditorViewModel::simplifyPreviewStart()
{
  if (!projectService_ || m_simplifyPreviewRunning)
    return;
  const int objectIndex = selectedSourceObjectIndex();
  if (objectIndex < 0)
    return;
  // Pin scope (on_is_activable/get_model_volume): exactly one selected
  // volume; a full-object selection resolves to its sole primitive? No:
  // upstream requires a single volume selection, else it refuses. Our
  // selection model exposes selectedVolumeIndex (-1 = whole object);
  // whole-object resolves only when the object has exactly one printable
  // model-part volume (matches the single-volume selection upstream
  // creates when a whole object is picked).
  int volumeIndex = selectedVolumeIndex();
  if (volumeIndex < 0)
  {
    int found = -1;
    int count = 0;
    for (int v = 0; v < projectService_->objectVolumeCount(objectIndex); ++v)
    {
      if (projectService_->objectVolumeType(objectIndex, v) == 0) { found = v; ++count; }
    }
    if (count != 1)
      return;
    volumeIndex = found;
  }
  if (projectService_->objectVolumeType(objectIndex, volumeIndex) != 0)
    return;
  const auto source = projectService_->volumeMeshIts(objectIndex, volumeIndex);
  if (!source || source->vertices.empty())
    return;
  const quint64 objectId = projectService_->objectStableId(objectIndex);
  const quint64 volumeId = projectService_->volumeStableId(objectIndex, volumeIndex);
  const void *sourcePtr = projectService_->volumeSourceMeshPtr(objectIndex, volumeIndex);
  const int wantedCount = m_simplifyWantedCount;
  const float maxError = m_simplifyMaxError;
  const quint64 generation = ++m_simplifyPreviewGeneration;
  m_simplifyPreviewRunning = true;
  m_simplifyPreviewTriangleCount = -1;
  m_simplifyPreviewObjectIndex = -1;
  m_simplifyPreviewMeshes.clear();
  emit meshToolChanged();

  auto cancel = std::make_shared<std::atomic_bool>(false);
  m_simplifyPreviewCancelFlag = cancel;
  const auto volMatrix = projectService_->volumeLocalMatrix(objectIndex, volumeIndex);
  (void)QtConcurrent::run(
      [source, wantedCount, maxError, cancel, volMatrix, volumeId]()
          -> std::tuple<int, std::shared_ptr<const indexed_triangle_set>, std::shared_ptr<const OWzx::MeshChunk>> {
        try
        {
          auto mesh = std::make_shared<indexed_triangle_set>(*source);
          const uint32_t targetCount = wantedCount > 0 ? uint32_t(wantedCount) : 0;
          float errorValue = maxError > 0.f ? maxError : std::numeric_limits<float>::max();
          Slic3r::its_quadric_edge_collapse(
              *mesh, targetCount, &errorValue,
              [cancel]() { if (cancel->load()) throw std::runtime_error("simplify cancelled"); });
          // Build the immutable render chunk here (worker), GUI only publishes.
          std::vector<float> positions; positions.reserve(mesh->vertices.size() * 3);
          PrepareSceneData::ModelBounds bounds{}; bool boundsInit = false;
          for (const auto &v : mesh->vertices) {
            const Slic3r::Vec3d local(volMatrix[0]*v.x()+volMatrix[4]*v.y()+volMatrix[8]*v.z()+volMatrix[12],
                                      volMatrix[1]*v.x()+volMatrix[5]*v.y()+volMatrix[9]*v.z()+volMatrix[13],
                                      volMatrix[2]*v.x()+volMatrix[6]*v.y()+volMatrix[10]*v.z()+volMatrix[14]);
            const float gx = float(local.x()), gy = float(local.z()), gz = -float(local.y());
            positions.push_back(gx); positions.push_back(gy); positions.push_back(gz);
            if (!boundsInit) { bounds = {gx, gy, gz, gx, gy, gz}; boundsInit = true; }
            else { bounds.minX = std::min(bounds.minX, gx); bounds.maxX = std::max(bounds.maxX, gx); bounds.minY = std::min(bounds.minY, gy); bounds.maxY = std::max(bounds.maxY, gy); bounds.minZ = std::min(bounds.minZ, gz); bounds.maxZ = std::max(bounds.maxZ, gz); }
          }
          std::vector<quint32> indices; indices.reserve(mesh->indices.size() * 3);
          for (const auto &f : mesh->indices) { indices.push_back(quint32(f(0))); indices.push_back(quint32(f(1))); indices.push_back(quint32(f(2))); }
          auto chunk = OWzx::MeshChunk::create(volumeId, mesh, volMatrix, false, std::move(positions), std::move(indices), bounds, false);
          return {int(mesh->indices.size()), mesh, chunk};
        }
        catch (const std::exception &)
        {
          return {-1, nullptr, nullptr};
        }
      }).then(this, [this, generation, objectIndex, volumeIndex, objectId, volumeId, sourcePtr, wantedCount, maxError](
                        std::tuple<int, std::shared_ptr<const indexed_triangle_set>, std::shared_ptr<const OWzx::MeshChunk>> result) mutable {
        if (generation != m_simplifyPreviewGeneration)
          return;
        m_simplifyPreviewRunning = false;
        const bool stale = selectedSourceObjectIndex() != objectIndex
            || projectService_->objectStableId(objectIndex) != objectId
            || projectService_->volumeStableId(objectIndex, volumeIndex) != volumeId
            || projectService_->volumeSourceMeshPtr(objectIndex, volumeIndex) != sourcePtr;
        if (stale || std::get<0>(result) < 0 || !std::get<1>(result))
        {
          m_simplifyPreviewMeshes.clear();
          m_simplifyPreviewTriangleCount = -1;
          return;
        }
        m_simplifyPreviewTriangleCount = std::get<0>(result);
        m_simplifyPreviewMeshes = {std::get<1>(result)};
        m_simplifyPreviewChunk = std::get<2>(result);
        m_simplifyPreviewObjectIndex = objectIndex;
        m_simplifyPreviewVolumeIndex = volumeIndex;
        m_simplifyPreviewObjectId = objectId;
        m_simplifyPreviewVolumeId = volumeId;
        m_simplifyPreviewSourcePtr = sourcePtr;
        m_simplifyPreviewWantedCount = wantedCount;
        m_simplifyPreviewMaxError = maxError;
        statusText_ = tr("Simplify preview: %1 triangles").arg(std::get<0>(result));
        publishSimplifyPreviewSnapshot();
        emit meshToolChanged();
      });
}

void EditorViewModel::publishSimplifyPreviewSnapshot()
{
  if (!m_sceneRenderStore || m_simplifyPreviewMeshes.empty() || !m_simplifyPreviewChunk
      || m_simplifyPreviewVolumeIndex < 0)
    return;
  const auto base = m_sceneRenderStore->sceneSnapshot();
  if (!base)
    return;
  m_simplifyPreviewBase = base;
  auto copy = std::make_shared<OWzx::SceneSnapshot>(*base);
  m_simplifyPreviewOrigChunks.clear();
  for (auto &batch : copy->batches)
  {
    if (batch.sourceObjectIndex == m_simplifyPreviewObjectIndex && batch.volumeIndex == m_simplifyPreviewVolumeIndex)
    {
      const quint64 key = (quint64(uint32_t(batch.sourceObjectIndex)) << 32) | (uint32_t(batch.volumeIndex) << 16) | uint32_t(batch.instanceIndex);
      m_simplifyPreviewOrigChunks.insert(key, batch.chunk);
      batch.chunk = m_simplifyPreviewChunk;
    }
  }
  m_sceneRenderStore->publishSceneSnapshot(std::move(copy));
}

void EditorViewModel::restoreSceneSnapshotAfterSimplifyPreview()
{
  if (!m_sceneRenderStore)
    return;
  const auto current = m_sceneRenderStore->sceneSnapshot();
  if (!current || m_simplifyPreviewOrigChunks.isEmpty())
    return;
  auto copy = std::make_shared<OWzx::SceneSnapshot>(*current);
  for (auto &batch : copy->batches)
  {
    const quint64 key = (quint64(uint32_t(batch.sourceObjectIndex)) << 32) | (uint32_t(batch.volumeIndex) << 16) | uint32_t(batch.instanceIndex);
    const auto it = m_simplifyPreviewOrigChunks.constFind(key);
    if (it != m_simplifyPreviewOrigChunks.constEnd() && it.value())
      batch.chunk = it.value();
  }
  m_sceneRenderStore->publishSceneSnapshot(std::move(copy));
}

void EditorViewModel::simplifyPreviewApply()
{
  const int objectIndex = m_simplifyPreviewObjectIndex;
  const int volumeIndex = m_simplifyPreviewVolumeIndex;
  const int wantedCount = m_simplifyPreviewWantedCount;
  const float maxError = m_simplifyPreviewMaxError;
  if (!projectService_ || !simplifyPreviewValid() || objectIndex < 0 || volumeIndex < 0
      || selectedSourceObjectIndex() != objectIndex
      || projectService_->objectStableId(objectIndex) != m_simplifyPreviewObjectId
      || projectService_->volumeStableId(objectIndex, volumeIndex) != m_simplifyPreviewVolumeId
      || projectService_->volumeSourceMeshPtr(objectIndex, volumeIndex) != m_simplifyPreviewSourcePtr
      || m_simplifyPreviewMeshes.empty())
    return;
  const bool keepPainting =
      QSettings(QStringLiteral("OWzx"), QStringLiteral("UI")).value(QStringLiteral("keep_painting"), false).toBool();
  const auto beforeMesh = projectService_->volumeMeshTriangleMesh(objectIndex, volumeIndex);
  const auto stateBefore = projectService_->captureSimplifyUndoState(objectIndex, volumeIndex);
  auto *cmd = new SimplifyCommand(objectIndex, wantedCount, maxError, projectService_, this);
  const bool ok = projectService_->applySimplifiedMeshes(objectIndex, volumeIndex,
                                                        m_simplifyPreviewMeshes.front(), keepPainting);
  if (!ok)
  {
    delete cmd;
    return;
  }
  {
    const auto afterMesh = projectService_->volumeMeshTriangleMesh(objectIndex, volumeIndex);
    cmd->setMeshHandles(volumeIndex, beforeMesh, afterMesh);
    cmd->setExactStates(stateBefore, projectService_->captureSimplifyUndoState(objectIndex, volumeIndex));
  }
  if (m_undoManager)
    m_undoManager->push(cmd);
  else
    delete cmd;
  simplifyPreviewCancel();
  refreshMeshCacheAndFitHint();
  rebuildObjectEntriesFromService();
  for (int p : projectService_->platesForObjectInstances(objectIndex))
    invalidateSliceResultsForPlate(p);
  emit stateChanged();
}

void EditorViewModel::simplifyPreviewCancel()
{
  // Generation invalidation makes late worker completions no-ops. The preview
  // never mutated the model, so no mesh restoration is required.
  ++m_simplifyPreviewGeneration;
  if (m_simplifyPreviewCancelFlag)
    m_simplifyPreviewCancelFlag->store(true);
  const bool hadPreview = simplifyPreviewHasGeometry();
  if (hadPreview)
    restoreSceneSnapshotAfterSimplifyPreview();
  const bool changed = m_simplifyPreviewTriangleCount >= 0
      || m_simplifyPreviewRunning || m_simplifyPreviewObjectIndex >= 0;
  m_simplifyPreviewTriangleCount = -1;
  m_simplifyPreviewRunning = false;
  m_simplifyPreviewObjectIndex = -1;
  m_simplifyPreviewMeshes.clear();
  m_simplifyPreviewChunk.reset();
  m_simplifyPreviewBase.reset();
  m_simplifyPreviewOrigChunks.clear();
  m_simplifyPreviewObjectId = 0;
  m_simplifyPreviewVolumeId = 0;
  m_simplifyPreviewVolumeIndex = -1;
  m_simplifyPreviewSourcePtr = nullptr;
  if (changed)
    emit meshToolChanged();
}

// ── MeshBoolean gizmo (对齐上游 GLGizmoMeshBoolean) ──

int EditorViewModel::booleanOperation() const { return m_booleanOperation; }
void EditorViewModel::setBooleanOperation(int op) { m_booleanOperation = op; emit meshToolChanged(); }
void EditorViewModel::setBooleanDeleteInputDiff(bool v)
{
  if (m_booleanDeleteInputDiff == v)
    return;
  m_booleanDeleteInputDiff = v;
  emit meshToolChanged();
}

void EditorViewModel::setBooleanDeleteInputInter(bool v)
{
  if (m_booleanDeleteInputInter == v)
    return;
  m_booleanDeleteInputInter = v;
  emit meshToolChanged();
}

bool EditorViewModel::booleanPickVolume(int objectIndex, int volumeIndex)
{
  if (!projectService_ || objectIndex < 0)
    return false;
  const Slic3r::ModelObject *obj =
      (projectService_->rawModel() && size_t(objectIndex) < projectService_->rawModel()->objects.size())
      ? projectService_->rawModel()->objects[size_t(objectIndex)] : nullptr;
  if (!obj)
    return false;
  // Caller (viewport pick) may pass -1 for unknown volume: resolve to the
  // first model-part volume, mirroring the legacy fallback.
  int vol = volumeIndex;
  if (vol < 0 || size_t(vol) >= obj->volumes.size() || !obj->volumes[size_t(vol)]
      || !obj->volumes[size_t(vol)]->is_model_part())
  {
    vol = -1;
    for (int i = 0; i < int(obj->volumes.size()); ++i)
      if (obj->volumes[size_t(i)] && obj->volumes[size_t(i)]->is_model_part())
      {
        vol = i;
        break;
      }
  }
  if (vol < 0)
    return false;

  if (m_booleanSrcObjectIndex < 0)
  {
    m_booleanSrcObjectIndex = objectIndex;
    m_booleanSrcVolumeIndex = vol;
    m_booleanToolObjectIndex = -1;
    m_booleanToolVolumeIndex = -1;
    statusText_ = tr("再选择工具部件");
  }
  else if (m_booleanToolObjectIndex < 0)
  {
    if (objectIndex == m_booleanSrcObjectIndex && vol == m_booleanSrcVolumeIndex)
    {
      // Pin picking can re-hit the source volume; the same volume must
      // never become both operands.
      statusText_ = tr("源与工具不能为同一部件");
      emit stateChanged();
      emit meshToolChanged();
      return false;
    }
    m_booleanToolObjectIndex = objectIndex;
    m_booleanToolVolumeIndex = vol;
    statusText_ = tr("布尔运算就绪");
  }
  else
  {
    // Both picked: pin stays in SelectTool, a new click replaces the tool.
    if (objectIndex == m_booleanSrcObjectIndex && vol == m_booleanSrcVolumeIndex)
    {
      statusText_ = tr("源与工具不能为同一部件");
      emit stateChanged();
      emit meshToolChanged();
      return false;
    }
    m_booleanToolObjectIndex = objectIndex;
    m_booleanToolVolumeIndex = vol;
  }
  emit stateChanged();
  emit meshToolChanged();
  return true;
}

void EditorViewModel::cancelBooleanSelection()
{
  if (m_booleanSrcObjectIndex < 0 && m_booleanToolObjectIndex < 0)
    return;
  m_booleanSrcObjectIndex = -1;
  m_booleanSrcVolumeIndex = -1;
  m_booleanToolObjectIndex = -1;
  m_booleanToolVolumeIndex = -1;
  emit meshToolChanged();
}

bool EditorViewModel::booleanExecute()
{
  if (!projectService_)
    return false;

  const auto firstModelPartVolume = [](ProjectService *svc, int objIdx) {
    const Slic3r::ModelObject *obj =
        (svc && svc->rawModel() && objIdx >= 0 && size_t(objIdx) < svc->rawModel()->objects.size())
        ? svc->rawModel()->objects[size_t(objIdx)] : nullptr;
    if (!obj)
      return -1;
    for (int i = 0; i < int(obj->volumes.size()); ++i)
      if (obj->volumes[size_t(i)] && obj->volumes[size_t(i)]->is_model_part())
        return i;
    return -1;
  };

  int srcIndex = -1, srcVolume = -1, toolIndex = -1, toolVolume = -1;
  const bool pickedMode = m_booleanSrcObjectIndex >= 0 && m_booleanToolObjectIndex >= 0;
  if (pickedMode)
  {
    srcIndex = m_booleanSrcObjectIndex;
    srcVolume = m_booleanSrcVolumeIndex;
    toolIndex = m_booleanToolObjectIndex;
    toolVolume = m_booleanToolVolumeIndex;
  }
  else
  {
    // Legacy two-object selection fallback (panel/button path).
    if (m_selectedSourceIndices.size() != 2)
    {
      statusText_ = QStringLiteral("需选中 2 个对象");
      emit stateChanged();
      return false;
    }
    srcIndex = m_primarySelectedSourceIndex;
    for (int idx : m_selectedSourceIndices)
      if (idx != srcIndex)
        toolIndex = idx;
    if (srcIndex < 0 || toolIndex < 0)
      return false;
    srcVolume = (m_selectedVolumeObjectSourceIndex == srcIndex && m_selectedVolumeIndex >= 0)
        ? m_selectedVolumeIndex : firstModelPartVolume(projectService_, srcIndex);
    toolVolume = firstModelPartVolume(projectService_, toolIndex);
  }
  if (srcIndex < 0 || toolIndex < 0 || srcVolume < 0 || toolVolume < 0
      || (srcIndex == toolIndex && srcVolume == toolVolume))
  {
    statusText_ = QStringLiteral("布尔运算失败");
    emit stateChanged();
    return false;
  }

  // Pin delete-input defaults: union always consumes the tool volume;
  // difference/intersection only when their checkbox is set.
  const bool deleteTool = m_booleanOperation == 0
      || (m_booleanOperation == 1 ? m_booleanDeleteInputDiff : m_booleanDeleteInputInter);
  // Pin keep_painting preference (Preferences.cpp:2368, default false),
  // read live from the same OWzx/UI store the checkbox writes.
  const bool keepPainting =
      QSettings(QStringLiteral("OWzx"), QStringLiteral("UI")).value(QStringLiteral("keep_painting"), false).toBool();

  auto *cmd = new BooleanCommand(srcIndex, srcVolume, toolIndex, toolVolume,
                                   m_booleanOperation, deleteTool, keepPainting, projectService_, this);

  const int countBefore = projectService_->modelCount();
  const bool ok = projectService_->meshBooleanVolumes(srcIndex, srcVolume, toolIndex, toolVolume,
                                                      m_booleanOperation, deleteTool, keepPainting);
  if (ok)
  {
    const bool toolObjectDeleted = projectService_->modelCount() < countBefore;
    const int srcAfter = srcIndex - (toolObjectDeleted && toolIndex < srcIndex ? 1 : 0);
    const int toolAfter = toolObjectDeleted ? -1 : toolIndex;
    cmd->setPostOpIndices(srcAfter, toolAfter);
    if (m_undoManager)
      m_undoManager->push(cmd);
    else
      delete cmd;
    if (pickedMode)
      cancelBooleanSelection();
    if (toolObjectDeleted)
    {
      m_selectedSourceIndices = {srcAfter};
      m_primarySelectedSourceIndex = srcAfter;
    }
    rebuildObjectEntriesFromService();
    refreshMeshCacheAndFitHint();
    statusText_ = QStringLiteral("布尔运算完成");
    emit stateChanged();
  }
  else
  {
    delete cmd;
    statusText_ = QStringLiteral("布尔运算失败");
    emit stateChanged();
  }
  return ok;
}

// ── Cut connector editing moved to EditorCutConnectorActions.cpp (5.2 B4) ──

// Effective tongue-and-groove parameters for performCut / canPerformCut:
// independent groove params when set (>0), else the connectorSize-derived
// defaults (upstream Cut::Groove; flaps angle defaults to 60 degrees and the
// panel clamps it to 30..120, GLGizmoCut.cpp:2955/:1982).
void EditorViewModel::effectiveGrooveParams(float *depthOut, float *widthOut,
                                            float *flapsAngleRadOut) const
{
  *depthOut = m_grooveDepth > 0.f ? m_grooveDepth : m_connectorSize;
  *widthOut = m_grooveWidth > 0.f ? m_grooveWidth : m_connectorSize * 4.0f;
  const float flapsAngleDeg = m_grooveFlapsAngle > 0.f ? m_grooveFlapsAngle : 60.0f;
  *flapsAngleRadOut = flapsAngleDeg * float(M_PI) / 180.0f;
}

// Unified execute gate (upstream can_perform_cut, GLGizmoCut.cpp:3422-3434):
// exactly one selected object, no connector editing in progress, and a valid
// groove when tongue-and-groove mode is active. 5.2 batch B6: a valid
// contour selection additionally requires !is_one_object (:3430-3431) --
// toggling every part onto one side leaves nothing to split.
bool EditorViewModel::canPerformCut() const
{
  if (!projectService_ || m_selectedSourceIndices.size() != 1)
    return false;
  if (m_advCutConnectors)
    return false;
  if (m_cutMode != 1) {
    if (m_cutContourSelection && m_cutContourSelection->valid()
        && m_cutContourSelection->isOneObject())
      return false;
    return true;
  }
  // Full upstream has_valid_groove (GLGizmoCut.cpp:3448-3472), service-side:
  // the numeric flaps-width fit AND the profile-segments-reach-the-model
  // probe -- the honest disabled state when the T&G groove misses the model
  // or cannot form a valid interlock (the volume raycasters are cached in
  // the service, so panel refreshes pay one BVH build per mesh edit at
  // most).
  const int srcIdx = *m_selectedSourceIndices.constBegin();
  float depth = 0.f, width = 0.f, flapsAngle = 0.f;
  effectiveGrooveParams(&depth, &width, &flapsAngle);
  return projectService_->hasValidGroove(
      srcIdx, m_cutAxis, m_cutPosition,
      depth, width, flapsAngle,
      float(m_cutGrooveAngle) * float(M_PI) / 180.0f,
      m_cutGrooveCount, float(m_cutGrooveGap));
}

// Unified cut execution (upstream perform_cut, GLGizmoCut.cpp:3579-3675).
// Dispatch order mirrors upstream: groove mode first (connectors are skipped
// there), placed connector pins next, otherwise the plane cut carrying the
// interactive tilt when one is set.
bool EditorViewModel::performCut()
{
  if (!canPerformCut())
  {
    statusText_ = m_selectedSourceIndices.isEmpty()
                      ? tr("请先选中一个对象")
                      : (m_selectedSourceIndices.size() != 1
                             ? tr("切割操作仅支持选中单个对象")
                             : tr("切割条件不满足"));
    emit stateChanged();
    return false;
  }

  const int srcIdx = *m_selectedSourceIndices.constBegin();

  statusText_ = tr("正在执行切割...");
  emit stateChanged();

  if (m_cutMode == 1)
  {
    // Tongue and Groove mode (upstream CutMode::cutTongueAndGroove).
    float grooveDepth = 0.f, grooveWidth = 0.f, grooveFlapsAngle = 0.f;
    effectiveGrooveParams(&grooveDepth, &grooveWidth, &grooveFlapsAngle);
    // The Groove Angle panel input is degrees; the engine Groove field is
    // radians (upstream feeds m_groove.angle straight into the rotation
    // transforms, CutUtils.cpp).
    const float grooveAngleRad = float(m_cutGrooveAngle) * float(M_PI) / 180.0f;
    int firstNewObjectIndex = -1;
    const bool ok = runCutOperation(
        [&]() -> int {
          firstNewObjectIndex = projectService_->cutObjectWithGroove(
              srcIdx, m_cutAxis, m_cutPosition, m_cutKeepMode,
              grooveDepth, grooveWidth, grooveFlapsAngle, grooveAngleRad,
              m_cutGrooveCount, float(m_cutGrooveGap),
              m_cutPlaceOnCutUpper, m_cutPlaceOnCutLower,
              m_cutFlipUpper, m_cutFlipLower,
              m_cutPlaneFlipped);
          return firstNewObjectIndex;
        },
        srcIdx, m_cutKeepMode);
    if (!ok)
      statusText_ = tr("切割失败");
    else
      raiseNonManifoldIfNeeded(firstNewObjectIndex);
    return ok;
  }

  // 5.2 batch B6 (upstream :3604 cut_by_contour = !cut_with_groove &&
  // m_part_selection.valid()): a valid contour selection routes the contour
  // path, pins included -- the service copies them onto the contour source
  // (:3600-3601) and forces keep-both. The selection dies with the cut
  // (upstream part_selection_killer :3601). A classification stale against
  // the live (object, plane frame) drops to the ordinary path instead of
  // cutting with mismatched parts.
  if (m_cutMode != 1 && m_cutContourSelection && m_cutContourSelection->valid())
  {
    if (!cutContourStateCurrent(srcIdx))
    {
      resetCutContourState();
      emit cutToolChanged();
    }
    else
    {
      const bool keepPaint =
          QSettings(QStringLiteral("OWzx"), QStringLiteral("UI"))
              .value(QStringLiteral("keep_painting"), false).toBool();
      int firstNewObjectIndex = -1;
      const bool ok = runCutOperation(
          [&]() -> int {
            firstNewObjectIndex = projectService_->cutObjectByContour(
                srcIdx, m_cutAxis, m_cutPosition,
                m_cutRotationX, m_cutRotationY, m_cutRotationZ,
                m_cutKeepMode,
                m_cutPlaceOnCutUpper, m_cutPlaceOnCutLower,
                m_cutFlipUpper, m_cutFlipLower, m_cutToParts,
                *m_cutContourSelection, keepPaint, m_cutPlaneFlipped);
            return firstNewObjectIndex;
          },
          srcIdx, m_cutKeepMode);
      resetCutContourState();
      emit cutToolChanged();
      if (!ok)
        statusText_ = tr("切割失败");
      else
        raiseNonManifoldIfNeeded(firstNewObjectIndex);
      return ok;
    }
  }

  if (m_advCutConnectors || advancedCutConnectorCount() > 0)
  {
    // Discrete connector-pin cut: materialized pins ride perform_with_plane
    // (process_connector_cut). keepPaint follows the shared keep-painting
    // preference (upstream reads the same preference in perform_cut,
    // GLGizmoCut.cpp:3591).
    const bool keepPaint =
        QSettings(QStringLiteral("OWzx"), QStringLiteral("UI"))
            .value(QStringLiteral("keep_painting"), false).toBool();
    int firstNewObjectIndex = -1;
    const bool ok = runCutOperation(
        [&]() -> int {
          firstNewObjectIndex = projectService_->cutObjectWithConnectors(
              srcIdx, m_cutAxis, m_cutPosition, m_cutKeepMode, keepPaint,
              m_cutPlaneFlipped);
          return firstNewObjectIndex;
        },
        srcIdx, m_cutKeepMode);
    if (!ok)
      statusText_ = tr("切割失败");
    else
      raiseNonManifoldIfNeeded(firstNewObjectIndex);
    return ok;
  }

  // Planar cut; any non-zero tilt routes the rotated-plane path (0/0/0 keeps
  // the axis-aligned path byte-for-byte). 5.2 batch B2: the per-half
  // After-cut flags ride both dispatches (upstream perform_cut passes the
  // attributes to every cut path, GLGizmoCut.cpp:3604-3611).
  const bool tilted = !qFuzzyIsNull(m_cutRotationX) || !qFuzzyIsNull(m_cutRotationY)
                      || !qFuzzyIsNull(m_cutRotationZ);
  int firstNewObjectIndex = -1;
  const bool ok = runCutOperation(
      [&]() -> int {
        if (tilted)
        {
          firstNewObjectIndex = projectService_->cutObjectWithRotationPerHalf(
              srcIdx, m_cutAxis, m_cutPosition,
              m_cutRotationX, m_cutRotationY, m_cutRotationZ,
              m_cutKeepMode,
              m_cutPlaceOnCutUpper, m_cutPlaceOnCutLower,
              m_cutFlipUpper, m_cutFlipLower, m_cutToParts,
              m_cutPlaneFlipped);
        }
        else
        {
          firstNewObjectIndex = projectService_->cutObjectPerHalf(
              srcIdx, m_cutAxis, m_cutPosition, m_cutKeepMode,
              m_cutPlaceOnCutUpper, m_cutPlaceOnCutLower,
              m_cutFlipUpper, m_cutFlipLower, m_cutToParts,
              m_cutPlaneFlipped);
        }
        return firstNewObjectIndex;
      },
      srcIdx, m_cutKeepMode);
  if (!ok)
    statusText_ = tr("切割失败");
  else
    raiseNonManifoldIfNeeded(firstNewObjectIndex);
  return ok;
}

// ── v5.13 gap-closure: discrete cut connector pins ────────────────

int EditorViewModel::advancedCutConnectorCount() const
{
  const int obj = primarySelectedSourceIndex(this);
  return (obj >= 0 && projectService_) ? projectService_->objectCutConnectorCount(obj) : 0;
}

// ── FaceDetector gizmo (对齐上游 GLGizmoFaceDetector) ──


float EditorViewModel::faceDetectorAngle() const { return m_faceDetectorAngle; }
void EditorViewModel::setFaceDetectorAngle(float a) { m_faceDetectorAngle = a; // S1: paint/flatten plane rides the paintDataChanged carrier.
  emitPaintClusterChanged(); }
int EditorViewModel::faceDetectorResultCount() const { return m_faceDetectorResultCount; }
bool EditorViewModel::detectFlatFaces()
{
  // v5.12 gap-closure: real flat-face detection (对齐 UI "检测与 Z 轴平行的平面").
  // Iterates the selected object's volume meshes, computes each triangle face
  // normal's angle to ±Z, and counts faces within the angle threshold as
  // "flat/near-horizontal". Uses the shared volumeMeshIts (Phase 112 ITS source).
  m_faceDetectorResultCount = 0;
  const int obj = primarySelectedSourceIndex(this);
  if (!projectService_ || obj < 0) {
    // S1: paint/flatten plane rides the paintDataChanged carrier.
  emitPaintClusterChanged();
    return false;
  }
  const float thresholdRad = m_faceDetectorAngle * float(M_PI) / 180.0f;
  const float cosThreshold = std::cos(thresholdRad);
  const int volCount = projectService_->objectVolumeCount(obj);
  int foundFaces = 0;
  for (int v = 0; v < std::max(1, volCount); ++v) {
    const auto its = projectService_->volumeMeshIts(obj, v);
    if (!its || its->indices.empty())
      continue;
    // Precompute face normals (mesh-local space).
    for (size_t fi = 0; fi < its->indices.size(); ++fi) {
      const auto &face = its->indices[fi];
      const Slic3r::Vec3f &v0 = its->vertices[size_t(face[0])];
      const Slic3r::Vec3f &v1 = its->vertices[size_t(face[1])];
      const Slic3r::Vec3f &v2 = its->vertices[size_t(face[2])];
      // Face normal = (v1-v0) × (v2-v0), normalized.
      Slic3r::Vec3f n = (v1 - v0).cross(v2 - v0);
      const float nlen = n.norm();
      if (nlen < 1e-8f)
        continue; // degenerate
      n /= nlen;
      // Angle to ±Z: |n·Z| > cos(threshold) means the face is within threshold
      // of horizontal (perpendicular to Z = "flat face facing up/down").
      if (std::abs(n.z()) >= cosThreshold)
        ++foundFaces;
    }
  }
  m_faceDetectorResultCount = foundFaces;
  // S1: paint/flatten plane rides the paintDataChanged carrier.
  emitPaintClusterChanged();
  return foundFaces > 0;
}

// ── Text gizmo (对齐上游 GLGizmoText) ──

QString EditorViewModel::textContent() const { return m_textContent; }
void EditorViewModel::setTextContent(const QString &t) { m_textContent = t; emit meshToolChanged(); }
float EditorViewModel::textSize() const { return m_textSize; }
void EditorViewModel::setTextSize(float s) { m_textSize = s; emit meshToolChanged(); }
bool EditorViewModel::addTextObject()
{
  if (!projectService_)
    return false;
  // Phase 146 (EMB-05): if no object is selected, fall back to the first object
  // on the current plate (对齐上游 GLGizmoEmboss "create new at center" — we
  // approximate by attaching to the first available object rather than creating
  // a brand-new standalone object, which would require a wider object-creation
  // API). Returns false only if there is no object at all.
  int idx = selectedSourceObjectIndex();
  if (idx < 0)
  {
    const QList<int> plateObjs = projectService_->currentPlateObjectIndices();
    if (!plateObjs.isEmpty())
      idx = plateObjs.first();
  }
  if (idx < 0 || m_textContent.isEmpty())
    return false;

  // Capture undo command before adding text volume
  auto *cmd = new AddVolumeCommand(idx, 0 /* text */, m_textContent, projectService_, this);

  // Phase 144 (EMB-01/02): forward the emboss font + height + depth to the
  // service (parallel to the embossSelected path).
  projectService_->setEmbossFont(m_embossFontPath);
  projectService_->setEmbossHeight(m_embossHeight);
  projectService_->setEmbossDepth(m_embossDepth);
  // Phase 158 (EMBO-F01): forward the style axes so the service has a
  // consistent snapshot before addTextVolume runs (mirrors the
  // font/height/depth forwarding above).
  projectService_->setEmbossBoldness(m_embossBoldness);
  projectService_->setEmbossItalic(m_embossItalic);
  projectService_->setEmbossUseSurface(m_embossUseSurface);
  projectService_->setEmbossCurveProjection(m_embossCurveProjection);

  // Delegate to the real addTextVolume API (对齐上游 GLGizmoText → Emboss::text2shapes)
  bool ok = projectService_->addTextVolume(idx, m_textContent);
  if (ok)
  {
    if (m_undoManager)
      m_undoManager->push(cmd);
    rebuildObjectEntriesFromService();
    refreshMeshCacheAndFitHint();
    emit stateChanged();
  }
  else
  {
    delete cmd;
  }
  return ok;
}

bool EditorViewModel::addTextObjectToContextPlate()
{
  if (!projectService_)
    return false;
  const int plate = m_contextPlateIndex >= 0 ? m_contextPlateIndex : currentPlateIndex();
  if (plate < 0 || !projectService_->setCurrentPlateIndex(plate))
    return false;
  // GLGizmoEmboss::init_create: the new text starts as "Embossed text".
  const QString text = tr("浮雕文字");
  m_textContent = text;
  projectService_->setEmbossFont(m_embossFontPath);
  projectService_->setEmbossHeight(m_embossHeight);
  projectService_->setEmbossDepth(m_embossDepth);
  projectService_->setEmbossBoldness(m_embossBoldness);
  projectService_->setEmbossItalic(m_embossItalic);
  projectService_->setEmbossUseSurface(m_embossUseSurface);
  projectService_->setEmbossCurveProjection(m_embossCurveProjection);
  // Upstream snapshot "Add Emboss text object" (EmbossJob.cpp:352).
  auto *cmd = m_undoManager ? new SceneSnapshotCommand(tr("添加浮雕文字对象"), projectService_) : nullptr;
  const int newIdx = projectService_->addTextObjectToPlate(text);
  if (newIdx < 0)
  {
    delete cmd;
    statusText_ = projectService_->lastError();
    emit stateChanged();
    return false;
  }
  if (cmd)
  {
    cmd->setAfterState();
    m_undoManager->push(cmd);
  }
  rebuildObjectEntriesFromService();
  refreshMeshCacheAndFitHint();
  invalidateSliceResultsForPlate(plate);
  selectSourceObject(newIdx);
  emit stateChanged();
  return true;
}

bool EditorViewModel::addSvgObjectToContextPlate(const QString &filePath)
{
  // A dialog pick arrives as a local path or a file:// URL string.
  const QString localPath = OWzx::urlToLocalPath(filePath);
  if (!projectService_ || localPath.isEmpty())
    return false;
  if (m_contextPlateIndex < 0)
    m_contextPlateIndex = currentPlateIndex();
  setSvgFilePath(localPath);
  const int before = projectService_->modelCount();
  if (!addFilesToContextPlate(QStringList{localPath}))
    return false;
  if (projectService_->modelCount() > before)
    selectSourceObject(projectService_->modelCount() - 1);
  return true;
}

// ── SVG gizmo (对齐上游 GLGizmoSVG) ──

QString EditorViewModel::svgFilePath() const { return m_svgFilePath; }
void EditorViewModel::setSvgFilePath(const QString &p) { m_svgFilePath = p; emit meshToolChanged(); }
float EditorViewModel::svgScale() const { return m_svgScale; }
void EditorViewModel::setSvgScale(float s) { m_svgScale = s; emit meshToolChanged(); }
bool EditorViewModel::importSVG()
{
  if (!projectService_)
    return false;
  const int idx = selectedSourceObjectIndex();
  if (idx < 0 || m_svgFilePath.isEmpty())
    return false;

  // Capture undo command before adding SVG volume
  auto *cmd = new AddVolumeCommand(idx, 1 /* svg */, m_svgFilePath, projectService_, this);

  // Delegate to the real addSvgVolume API (对齐上游 GLGizmoSVG → Model::read_from_file).
  // Phase 158 (EMBO-F02): forward the depth-modifier so the imported mesh's Z
  // extent is scaled (1.0 = no change; backward compatible).
  bool ok = projectService_->addSvgVolume(idx, m_svgFilePath, m_svgDepthModifier);
  if (ok)
  {
    if (m_undoManager)
      m_undoManager->push(cmd);
    rebuildObjectEntriesFromService();
    refreshMeshCacheAndFitHint();
    emit stateChanged();
  }
  else
  {
    delete cmd;
  }
  return ok;
}

// Phase 240 (GIZ-06): SVG drop workbench (minimal port of upstream
// GLGizmoSVG). A dropped .svg creates a NEW object placed at the bed point
// (QML resolved the drop position via the viewport's screen->bed
// intersection; upstream drops at the exact ray hit -- documented delta).
// Undo: one AddObjectCommand (create + SVG volume). Returns the new object
// index or -1.
int EditorViewModel::placeSvgAtBedPoint(const QString &svgPath, float bedX, float bedY)
{
  if (!projectService_ || svgPath.isEmpty())
    return -1;

  const int newIdx = projectService_->addObject(QStringLiteral("SVG"));
  if (newIdx < 0)
    return -1;

  auto *cmd = new AddObjectCommand(newIdx, QStringLiteral("SVG"),
                                   projectService_);
  if (!projectService_->addSvgVolume(newIdx, svgPath, m_svgDepthModifier))
  {
    // Roll the shell object back off the model so a failed SVG read leaves
    // no empty object behind (upstream load failure drops the object).
    projectService_->deleteObject(newIdx);
    delete cmd;
    statusText_ = tr("SVG import failed");
    emit stateChanged();
    return -1;
  }
  projectService_->setObjectPosition(newIdx, bedX, bedY, 0.f);
  if (m_undoManager)
    m_undoManager->push(cmd);
  m_selectedSourceIndices.clear();
  m_selectedSourceIndices.insert(newIdx);
  m_primarySelectedSourceIndex = newIdx;
  m_svgFilePath = svgPath;
  statusText_ = tr("SVG placed on bed");
  rebuildObjectEntriesFromService();
  refreshMeshCacheAndFitHint();
  emit stateChanged();
  return newIdx;
}

void EditorViewModel::flipCutPlane()
{
  // Upstream GLGizmoCut3D::flip_cut_plane (GLGizmoCut.cpp:2602-2617): the
  // plane frame takes a LOCAL half-turn (m_rotation_m *= rotation_transform(
  // PI * UnitX)) -- the plane POSITION is invariant, the normal (and the
  // local Y tangent) invert, so keep_upper/keep_lower classify the opposite
  // halves. The former "negate cutPosition" semantics MOVED the plane to
  // the mirrored side, which upstream never does (and which double-locks
  // the interlock after a groove cut, since the plane would no longer sit
  // on the model's cross-section).
  m_cutPlaneFlipped = !m_cutPlaneFlipped;
  // Contour selection (upstream flip tail: m_part_selection.turn_over_
  //_selection(); T&G mode resets the contours): the plane geometry is
  // invariant, so the physical parts survive -- only the selected-side
  // flags turn over. A stale/invalid selection rebuilds lazily against the
  // flipped frame instead.
  if (m_cutContourSelection && m_cutContourSelection->valid()
      && cutContourStateCurrent(primarySelectedSourceIndex(this),
                                /*ignorePlaneFlip=*/true))
  {
    m_cutContourSelection->turnOverSelection();
    m_cutContourFrameFlipped = m_cutPlaneFlipped;
    rebuildCutContourOverlay();
  }
  emit cutToolChanged();
  emit stateChanged();
}
