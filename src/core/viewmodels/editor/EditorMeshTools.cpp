#include "core/viewmodels/editor/EditorViewModelInternal.h"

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
  // PAINT-ALT-WHEEL-CLIP (upstream ObjectClipper::set_position_by_ratio,
  // GLGizmosCommon.cpp:354 -- the callers clamp the ratio; the setter keeps
  // the property in [0, 1] so QML cannot push it out of range). 0 = off.
  const double clamped = qBound(0.0, pos, 1.0);
  if (qFuzzyCompare(m_paintClippingPosition, clamped))
    return;
  m_paintClippingPosition = clamped;
  // S1: paint/flatten plane rides the paintDataChanged carrier.
  emitPaintClusterChanged();
}

void EditorViewModel::resetPaintClippingPlane()
{
  // Upstream ResetClippingPlane turns the section plane off
  // (GLGizmoPainterBase.cpp:643-646); the Qt6 port models "off" as ratio 0.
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
    if (m_paintEngine)
      m_paintEngine->clearObject(obj);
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
    if (m_paintEngine)
      m_paintEngine->clearObject(obj);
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

// --- AU-3 Brim Ears (对齐上游 GLGizmoBrimEars) ----------------------------
// Painted ear points live on ModelObject::brim_points (object space, the
// volume-0 chain frame — the same frame the hollow markers lift through).
// Mutations capture before/after lists and push one BrimPointsCommand, so
// place/select/delete/auto-generate all ride the undo stack; slicing reads
// the points through the engine (Brim.cpp) when brim_type == painted.

float EditorViewModel::brimEarRadius() const { return m_brimEarRadius; }
void EditorViewModel::setBrimEarRadius(float r)
{
  const float clamped = std::clamp(r, 0.1f, 100.f);
  if (!qFuzzyCompare(m_brimEarRadius, clamped)) { m_brimEarRadius = clamped; emit brimEarsToolChanged(); }
}
float EditorViewModel::brimEarsMaxAngle() const { return m_brimEarsMaxAngle; }
void EditorViewModel::setBrimEarsMaxAngle(float v)
{
  const float clamped = std::clamp(v, 0.f, 180.f);
  if (!qFuzzyCompare(m_brimEarsMaxAngle, clamped)) { m_brimEarsMaxAngle = clamped; emit brimEarsToolChanged(); }
}
float EditorViewModel::brimEarsDetectionLength() const { return m_brimEarsDetectionLength; }
void EditorViewModel::setBrimEarsDetectionLength(float v)
{
  const float clamped = std::max(v, 0.f);
  if (!qFuzzyCompare(m_brimEarsDetectionLength, clamped)) { m_brimEarsDetectionLength = clamped; emit brimEarsToolChanged(); }
}
bool EditorViewModel::brimEarsOuterOnly() const { return m_brimEarsOuterOnly; }
void EditorViewModel::setBrimEarsOuterOnly(bool on)
{
  if (m_brimEarsOuterOnly != on) { m_brimEarsOuterOnly = on; emit brimEarsToolChanged(); }
}
int EditorViewModel::brimEarPointCount() const { return m_brimEarPointCount; }
int EditorViewModel::brimEarsInvalidCount() const { return m_brimEarsInvalidCount; }
QByteArray EditorViewModel::brimEarsMarkerData() const { return m_brimEarsMarkerData; }

bool EditorViewModel::brimEarsPainted() const
{
  const int obj = primarySelectedSourceIndex(this);
  if (!projectService_ || obj < 0)
    return false;
  if (projectService_->objectBrimTypeIsPainted(obj))
    return true;
  if (configViewModel_)
  {
    const QVariant v = configViewModel_->mergedConfigValues().value(QStringLiteral("brim_type"));
    return v.toString() == QStringLiteral("painted");
  }
  return false;
}

void EditorViewModel::finishBrimPointsEdit(int obj, const QVariantList &before)
{
  const QVariantList after = projectService_->objectBrimPoints(obj);
  if (after != before && m_undoManager)
    m_undoManager->push(new BrimPointsCommand(obj, before, after, projectService_));
  const int plate = projectService_->plateIndexForObject(obj);
  if (plate >= 0)
    invalidateSliceResultsForPlate(plate);
  else
    invalidateAllSliceResults();
}

bool EditorViewModel::placeBrimEarPoint(int pickedSourceIndex, QVector3D rayOrigin, QVector3D rayDir)
{
  if (!projectService_ || pickedSourceIndex < 0)
    return false;

  const VolumeRaycastResult pick = raycastObjectVolumes(
      projectService_, m_sceneRaycaster, pickedSourceIndex, rayOrigin, rayDir);
  if (!pick.hasHit)
    return false;
  const OWzx::SceneRaycasterHit &hit = pick.hit;
  const int obj = hit.objectIndex >= 0 ? hit.objectIndex : pickedSourceIndex;

  // World hit -> stored object space (volume-0 chain frame, the frame the
  // engine transforms from via the first instance — see header note).
  const Slic3r::Transform3d chain0 =
      volumeChainFor(loadVolumeChainSource(projectService_), obj, 0);
  const Slic3r::Vec3d worldD = pick.worldTransform * hit.meshLocalPosition.cast<double>();
  const Slic3r::Vec3d storedD = chain0.inverse() * worldD;
  const Slic3r::Vec3f stored(float(storedD.x()), float(storedD.y()), float(storedD.z()));

  const QVariantList points = projectService_->objectBrimPoints(obj);
  // Click near an existing point toggles its selection (upstream hover-id
  // selection); anywhere else appends a new ear.
  for (int i = 0; i < points.size(); ++i)
  {
    const QVariantMap pm = points.at(i).toMap();
    const float dx = stored.x() - pm.value(QStringLiteral("x")).toFloat();
    const float dy = stored.y() - pm.value(QStringLiteral("y")).toFloat();
    const float dz = stored.z() - pm.value(QStringLiteral("z")).toFloat();
    const float thresh = std::max(pm.value(QStringLiteral("r")).toFloat(), m_brimEarRadius) * 1.5f;
    if (dx * dx + dy * dy + dz * dz <= thresh * thresh)
    {
      if (m_brimSelectedPoints.contains(i))
        m_brimSelectedPoints.remove(i);
      else
        m_brimSelectedPoints.insert(i);
      rebuildBrimEarMarkerData();
      emit brimEarsToolChanged();
      emit brimEarsDataChanged();
      return true;
    }
  }

  const QVariantList before = points;
  if (!projectService_->appendObjectBrimPoint(obj, stored.x(), stored.y(), stored.z(),
                                              m_brimEarRadius))
    return false;
  m_brimSelectedPoints.clear();
  finishBrimPointsEdit(obj, before);
  rebuildBrimEarMarkerData();
  emit brimEarsToolChanged();
  emit brimEarsDataChanged();
  emit stateChanged();
  return true;
}

void EditorViewModel::deleteSelectedBrimEarPoints()
{
  const int obj = primarySelectedSourceIndex(this);
  if (!projectService_ || obj < 0 || m_brimSelectedPoints.isEmpty())
    return;
  const QVariantList before = projectService_->objectBrimPoints(obj);
  QVariantList after;
  for (int i = 0; i < before.size(); ++i)
    if (!m_brimSelectedPoints.contains(i))
      after.append(before.at(i));
  if (after == before)
    return;
  const QVariantList beforeCopy = before;
  projectService_->setObjectBrimPoints(obj, after);
  m_brimSelectedPoints.clear();
  finishBrimPointsEdit(obj, beforeCopy);
  rebuildBrimEarMarkerData();
  emit brimEarsToolChanged();
  emit brimEarsDataChanged();
  emit stateChanged();
}

void EditorViewModel::clearBrimEarPoints()
{
  const int obj = primarySelectedSourceIndex(this);
  if (!projectService_ || obj < 0)
    return;
  const QVariantList before = projectService_->objectBrimPoints(obj);
  if (before.isEmpty())
    return;
  projectService_->clearObjectBrimPoints(obj);
  m_brimSelectedPoints.clear();
  finishBrimPointsEdit(obj, before);
  rebuildBrimEarMarkerData();
  emit brimEarsToolChanged();
  emit brimEarsDataChanged();
  emit stateChanged();
}

void EditorViewModel::autoGenerateBrimEars()
{
  const int obj = primarySelectedSourceIndex(this);
  if (!projectService_ || obj < 0)
    return;
  const QVariantList before = projectService_->objectBrimPoints(obj);
  const int added = projectService_->autoGenerateObjectBrimPoints(
      obj, m_brimEarsMaxAngle, m_brimEarsDetectionLength, m_brimEarRadius, m_brimEarsOuterOnly);
  if (added <= 0)
  {
    if (projectService_->lastError() != QString())
      statusText_ = projectService_->lastError();
    emit stateChanged();
    return;
  }
  m_brimSelectedPoints.clear();
  finishBrimPointsEdit(obj, before);
  rebuildBrimEarMarkerData();
  emit brimEarsToolChanged();
  emit brimEarsDataChanged();
  emit stateChanged();
}

void EditorViewModel::setBrimTypePainted()
{
  const int obj = primarySelectedSourceIndex(this);
  if (!projectService_ || obj < 0)
    return;
  if (projectService_->setObjectBrimTypePainted(obj))
  {
    const int plate = projectService_->plateIndexForObject(obj);
    if (plate >= 0)
      invalidateSliceResultsForPlate(plate);
    else
      invalidateAllSliceResults();
    emit brimEarsToolChanged();
    emit stateChanged();
  }
}

void EditorViewModel::refreshBrimEarMarkers()
{
  // Seed the new-point radius like upstream get_brim_default_radius():
  // clamp(initial_layer_line_width * 8, 0.1, 100), with nozzle_diameter
  // as the line-width fallback (upstream's own fallback).
  if (configViewModel_)
  {
    const auto merged = configViewModel_->mergedConfigValues();
    double lineWidth = merged.value(QStringLiteral("initial_layer_line_width")).toDouble();
    if (lineWidth <= 0.0)
      lineWidth = merged.value(QStringLiteral("nozzle_diameter"), 0.4).toDouble();
    if (lineWidth > 0.0)
      m_brimEarRadius = std::clamp(float(lineWidth * 8.0), 0.1f, 100.f);
  }
  m_brimSelectedPoints.clear();
  rebuildBrimEarMarkerData();
  emit brimEarsToolChanged();
  emit brimEarsDataChanged();
}

void EditorViewModel::rebuildBrimEarMarkerData()
{
  // Packed format mirrors hollowMarkerData: [uint32 count] + N*GizmoVertex
  // world-space discs (12-segment fans) lifted through the volume-0 chain.
  // Selected = orange, normal = blue, invalid (world z > 0: the engine
  // skips those) = red — upstream renders invalid ears distinctly too.
  m_brimEarsMarkerData.clear();
  m_brimEarPointCount = 0;
  m_brimEarsInvalidCount = 0;
  const int obj = primarySelectedSourceIndex(this);
  if (!projectService_ || obj < 0)
    return;
  const QVariantList points = projectService_->objectBrimPoints(obj);
  if (points.isEmpty())
    return;

  const Slic3r::Transform3d chain0 =
      volumeChainFor(loadVolumeChainSource(projectService_), obj, 0);
  std::vector<GizmoVertex> verts;
  constexpr int kSegs = 12;
  for (int i = 0; i < points.size(); ++i)
  {
    const QVariantMap pm = points.at(i).toMap();
    const Slic3r::Vec3f local(pm.value(QStringLiteral("x")).toFloat(),
                              pm.value(QStringLiteral("y")).toFloat(),
                              pm.value(QStringLiteral("z")).toFloat());
    const float radius = std::max(pm.value(QStringLiteral("r")).toFloat(), 0.5f);
    const Slic3r::Vec3d worldD = chain0 * local.cast<double>();
    const Slic3r::Vec3f center(float(worldD.x()), float(worldD.y()), float(worldD.z()));
    const bool invalid = worldD.z() > 0.05;
    if (invalid)
      ++m_brimEarsInvalidCount;
    static constexpr std::array<float, 4> kInvalidColor{0.95f, 0.3f, 0.3f, 0.9f};
    static constexpr std::array<float, 4> kSelectedColor{1.0f, 0.55f, 0.1f, 0.95f};
    static constexpr std::array<float, 4> kNormalColor{0.25f, 0.55f, 1.0f, 0.85f};
    const std::array<float, 4> &color = invalid             ? kInvalidColor
                                        : m_brimSelectedPoints.contains(i) ? kSelectedColor
                                                                           : kNormalColor;
    auto W = [&chain0](const Slic3r::Vec3f &p) {
      const Slic3r::Vec3d wp = chain0 * p.cast<double>();
      return Slic3r::Vec3f(float(wp.x()), float(wp.y()), float(wp.z()));
    };
    std::vector<Slic3r::Vec3f> ring(kSegs);
    for (int s = 0; s < kSegs; ++s)
    {
      const float ang = float(s) * 2.f * float(M_PI) / float(kSegs);
      ring[size_t(s)] = local + Slic3r::Vec3f(std::cos(ang) * radius, std::sin(ang) * radius, 0.f);
    }
    for (int s = 0; s < kSegs; ++s)
    {
      const Slic3r::Vec3f &a = W(ring[size_t(s)]);
      const Slic3r::Vec3f &b = W(ring[size_t((s + 1) % kSegs)]);
      verts.push_back({center.x(), center.y(), center.z(), color[0], color[1], color[2], color[3]});
      verts.push_back({a.x(), a.y(), a.z(), color[0], color[1], color[2], color[3]});
      verts.push_back({b.x(), b.y(), b.z(), color[0], color[1], color[2], color[3]});
    }
  }
  m_brimEarPointCount = points.size();

  const uint32_t count = uint32_t(verts.size());
  const int totalBytes = 4 + int(verts.size()) * int(sizeof(GizmoVertex));
  m_brimEarsMarkerData.resize(totalBytes);
  char *out = m_brimEarsMarkerData.data();
  std::memcpy(out, &count, 4);
  std::memcpy(out + 4, verts.data(), verts.size() * sizeof(GizmoVertex));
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

void EditorViewModel::rebuildAdvancedCutConnectorMarkers()
{
  // v5.13: connector-pin 标记（同 hollow 圆柱标记的打包格式，供
  // renderAdvancedCutMarkers 消费）。每个 pin 是一根沿其轴向的 16 段圆柱，
  // 以 pos 为底、沿 normal 延伸 height（mesh-local → world）。
  m_advancedCutMarkerData.clear();
  const int obj = primarySelectedSourceIndex(this);
  if (!projectService_ || obj < 0)
    return;
  const QVariantList connectors = projectService_->objectCutConnectors(obj);
  if (connectors.isEmpty())
    return;

  // S4: shared pick/render chain for the mesh-local -> world lift (volume 0,
  // the body volume the pins are seeded from) -- same freshness contract as
  // the hollow markers above.
  const Slic3r::Transform3d worldTransform =
      volumeChainFor(loadVolumeChainSource(projectService_), obj, 0);

  std::vector<GizmoVertex> verts;
  constexpr float kColor[4] = {0.30f, 0.65f, 0.95f, 0.85f}; // blue-ish pins
  constexpr int kSegs = 16;
  verts.reserve(int(connectors.size()) * 96 * 3);
  // kColor is constexpr so odr-use inside the lambda would need a capture on
  // gcc (MSVC tolerates it); pass it through the capture list explicitly.
  auto pushTri = [&verts, &kColor](const Slic3r::Vec3f &a, const Slic3r::Vec3f &b, const Slic3r::Vec3f &c) {
    verts.push_back({a.x(), a.y(), a.z(), kColor[0], kColor[1], kColor[2], kColor[3]});
    verts.push_back({b.x(), b.y(), b.z(), kColor[0], kColor[1], kColor[2], kColor[3]});
    verts.push_back({c.x(), c.y(), c.z(), kColor[0], kColor[1], kColor[2], kColor[3]});
  };
  for (const QVariant &cv : connectors) {
    const QVariantMap cm = cv.toMap();
    const Slic3r::Vec3f pos(cm.value(QStringLiteral("px")).toFloat(),
                            cm.value(QStringLiteral("py")).toFloat(),
                            cm.value(QStringLiteral("pz")).toFloat());
    const Slic3r::Vec3f n(cm.value(QStringLiteral("nx")).toFloat(),
                          cm.value(QStringLiteral("ny")).toFloat(),
                          cm.value(QStringLiteral("nz")).toFloat());
    const float radius = cm.value(QStringLiteral("radius")).toFloat();
    const float height = cm.value(QStringLiteral("height")).toFloat();
    Slic3r::Vec3f nn = (n.norm() > 1e-6f) ? n.normalized() : Slic3r::Vec3f::UnitZ();
    Slic3r::Vec3f axis = std::abs(nn.x()) > 0.9f ? Slic3r::Vec3f::UnitY()
                                                 : Slic3r::Vec3f::UnitX();
    Slic3r::Vec3f u = nn.cross(axis).normalized();
    Slic3r::Vec3f v = nn.cross(u).normalized();
    const Slic3r::Vec3f top = pos + nn * height;
    std::vector<Slic3r::Vec3f> baseRing(kSegs), topRing(kSegs);
    for (int s = 0; s < kSegs; ++s) {
      const float ang = float(s) * 2.f * float(M_PI) / float(kSegs);
      const Slic3r::Vec3f off = (u * std::cos(ang) + v * std::sin(ang)) * radius;
      baseRing[s] = pos + off;
      topRing[s] = top + off;
    }
    for (int s = 0; s < kSegs; ++s) {
      const int s2 = (s + 1) % kSegs;
      auto W = [&](const Slic3r::Vec3f &p) {
        const Slic3r::Vec3d wp = worldTransform * p.cast<double>();
        return Slic3r::Vec3f(float(wp.x()), float(wp.y()), float(wp.z()));
      };
      pushTri(W(baseRing[s]), W(baseRing[s2]), W(topRing[s]));
      pushTri(W(baseRing[s2]), W(topRing[s2]), W(topRing[s]));
    }
  }
  const uint32_t cnt = uint32_t(verts.size());
  const int bytes = 4 + int(verts.size()) * int(sizeof(GizmoVertex));
  m_advancedCutMarkerData.resize(bytes);
  char *out = m_advancedCutMarkerData.data();
  std::memcpy(out, &cnt, 4);
  std::memcpy(out + 4, verts.data(), verts.size() * sizeof(GizmoVertex));
  emit advancedCutConnectorDataChanged();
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
    if (m_paintEngine)
      m_paintEngine->clearObject(obj);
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

  // Snapshot every volume ITS and all apply parameters on the GUI thread.
  // The worker receives value copies only: no QObject, Model, or raw `this`
  // crosses threads (upstream GLGizmoSimplify processes detached mesh data).
  std::vector<indexed_triangle_set> meshCopies;
  const int volumeCount = std::max(1, projectService_->objectVolumeCount(objectIndex));
  meshCopies.reserve(size_t(volumeCount));
  for (int volumeIndex = 0; volumeIndex < volumeCount; ++volumeIndex)
  {
    const auto mesh = projectService_->volumeMeshIts(objectIndex, volumeIndex);
    if (mesh && !mesh->vertices.empty())
      meshCopies.push_back(*mesh);
  }
  if (meshCopies.empty())
    return;

  const int wantedCount = m_simplifyWantedCount;
  const float maxError = m_simplifyMaxError;
  const quint64 generation = ++m_simplifyPreviewGeneration;
  m_simplifyPreviewRunning = true;
  m_simplifyPreviewTriangleCount = -1;
  m_simplifyPreviewObjectIndex = -1;
  emit meshToolChanged();

  (void)QtConcurrent::run(
      [meshCopies = std::move(meshCopies), wantedCount, maxError]() mutable {
        try
        {
          int totalAfter = 0;
          for (indexed_triangle_set &mesh : meshCopies)
          {
            const uint32_t targetCount = wantedCount > 0
                ? uint32_t(wantedCount) : 0;
            float errorValue = maxError > 0.f
                ? maxError : std::numeric_limits<float>::max();
            Slic3r::its_quadric_edge_collapse(mesh, targetCount, &errorValue);
            totalAfter += int(mesh.indices.size());
          }
          return totalAfter;
        }
        catch (const std::exception &)
        {
          return -1;
        }
      }).then(this, [this, generation, objectIndex, wantedCount, maxError](int result) {
        if (generation != m_simplifyPreviewGeneration)
          return;
        m_simplifyPreviewRunning = false;
        if (selectedSourceObjectIndex() != objectIndex)
        {
          m_simplifyPreviewTriangleCount = -1;
          return;
        }
        m_simplifyPreviewTriangleCount = result;
        m_simplifyPreviewObjectIndex = result >= 0 ? objectIndex : -1;
        m_simplifyPreviewWantedCount = wantedCount;
        m_simplifyPreviewMaxError = maxError;
        statusText_ = result >= 0
                          ? tr("Simplify preview: %1 triangles").arg(result)
                          : tr("Simplify preview failed");
        emit meshToolChanged();
      });
}

void EditorViewModel::simplifyPreviewApply()
{
  const int objectIndex = m_simplifyPreviewObjectIndex;
  const int wantedCount = m_simplifyPreviewWantedCount;
  const float maxError = m_simplifyPreviewMaxError;
  if (!projectService_ || !simplifyPreviewValid() || objectIndex < 0
      || selectedSourceObjectIndex() != objectIndex)
    return;

  auto *cmd = new SimplifyCommand(objectIndex, wantedCount, maxError,
                                  projectService_, this);
  const bool ok = projectService_->simplifyObject(objectIndex, wantedCount,
                                                  maxError);
  if (!ok)
  {
    delete cmd;
    return;
  }
  if (m_undoManager)
    m_undoManager->push(cmd);
  else
    delete cmd;
  simplifyPreviewCancel();
  refreshMeshCacheAndFitHint();
  rebuildObjectEntriesFromService();
  emit stateChanged();
}

void EditorViewModel::simplifyPreviewCancel()
{
  // Generation invalidation makes late worker completions no-ops. The preview
  // never mutated the model, so no mesh restoration is required.
  ++m_simplifyPreviewGeneration;
  const bool changed = m_simplifyPreviewTriangleCount >= 0
      || m_simplifyPreviewRunning || m_simplifyPreviewObjectIndex >= 0;
  m_simplifyPreviewTriangleCount = -1;
  m_simplifyPreviewRunning = false;
  m_simplifyPreviewObjectIndex = -1;
  if (changed)
    emit meshToolChanged();
}

// ── MeshBoolean gizmo (对齐上游 GLGizmoMeshBoolean) ──

int EditorViewModel::booleanOperation() const { return m_booleanOperation; }
void EditorViewModel::setBooleanOperation(int op) { m_booleanOperation = op; emit meshToolChanged(); }
bool EditorViewModel::booleanExecute()
{
  if (!projectService_)
    return false;

  // Need exactly 2 selected objects: primary = source (A), secondary = tool (B)
  // (对齐上游: select source volume, then tool volume)
  if (m_selectedSourceIndices.size() != 2)
  {
    statusText_ = QStringLiteral("需选中 2 个对象");
    emit stateChanged();
    return false;
  }

  // Primary selected = source, other = tool
  int srcIndex = m_primarySelectedSourceIndex;
  int toolIndex = -1;
  for (int idx : m_selectedSourceIndices)
  {
    if (idx != srcIndex)
    {
      toolIndex = idx;
      break;
    }
  }
  if (srcIndex < 0 || toolIndex < 0)
    return false;

  // Capture undo snapshot before boolean operation
  auto *cmd = new BooleanCommand(srcIndex, toolIndex, m_booleanOperation, projectService_, this);

  // Delegate to real MeshBoolean API (对齐上游 Slic3r::MeshBoolean::cgal)
  bool ok = projectService_->meshBoolean(srcIndex, toolIndex, m_booleanOperation);
  if (ok)
  {
    if (m_undoManager)
      m_undoManager->push(cmd);
    // Source object was updated and tool was deleted
    // Update srcIndex if toolIndex < srcIndex (tool removed before source, shifting source index down)
    if (toolIndex < srcIndex)
      --srcIndex;
    m_selectedSourceIndices = {srcIndex};
    m_primarySelectedSourceIndex = srcIndex;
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

// ── AdvancedCut gizmo (对齐上游 GLGizmoAdvancedCut) ──

int EditorViewModel::advCutAxis() const { return m_advCutAxis; }
void EditorViewModel::setAdvCutAxis(int a) { m_advCutAxis = a; emit cutToolChanged(); }
float EditorViewModel::advCutPosition() const { return m_advCutPosition; }
void EditorViewModel::setAdvCutPosition(float p) { m_advCutPosition = p; emit cutToolChanged(); }
bool EditorViewModel::advCutKeepBoth() const { return m_advCutKeepBoth; }
void EditorViewModel::setAdvCutKeepBoth(bool v) { m_advCutKeepBoth = v; emit cutToolChanged(); }
bool EditorViewModel::advCutConnectors() const { return m_advCutConnectors; }
void EditorViewModel::setAdvCutConnectors(bool v) { m_advCutConnectors = v; emit cutToolChanged(); }
bool EditorViewModel::advCutSelected()
{
  if (!projectService_ || m_selectedSourceIndices.isEmpty())
    return false;

  if (m_selectedSourceIndices.size() != 1)
  {
    statusText_ = tr("切割操作仅支持选中单个对象");
    emit stateChanged();
    return false;
  }

  const int srcIdx = *m_selectedSourceIndices.constBegin();
  const int keepMode = m_advCutKeepBoth ? 0 : 1; // 0=all, 1=upper only

  statusText_ = tr("正在执行切割...");
  emit stateChanged();

  return runCutOperation(
      [&]() -> int {
    if (m_cutMode == 1)
    {
      // Tongue and Groove mode (对齐上游 CutMode::cutTongueAndGroove).
      // v5.12 gap-closure: use independent groove params if set (>0), else fall
      // back to the connectorSize-derived defaults (对齐上游 Cut::Groove struct).
      const float grooveDepth = m_grooveDepth > 0.f ? m_grooveDepth : m_connectorSize;
      const float grooveWidth = m_grooveWidth > 0.f ? m_grooveWidth : m_connectorSize * 4.0f;
      // grooveFlapsAngle stored in degrees from QML; convert to radians. 0 = default 60°.
      const float grooveFlapsAngleDeg = m_grooveFlapsAngle > 0.f ? m_grooveFlapsAngle : 60.0f;
      const float grooveFlapsAngle = grooveFlapsAngleDeg * float(M_PI) / 180.0f;
      const float grooveAngle = 0.0f;

      return projectService_->cutObjectWithGroove(
          srcIdx, m_advCutAxis, m_advCutPosition, keepMode,
          grooveDepth, grooveWidth, grooveFlapsAngle, grooveAngle);
    }
    else if (m_advCutConnectors)
    {
      // v5.13 gap-closure: discrete connector-pin mode（对齐上游
      // GLGizmoAdvancedCut connectors 分支）。若有已放置连接器，先物化为负
      // 体积再走 perform_with_plane（process_connector_cut 消费）。
      return projectService_->cutObjectWithConnectors(
          srcIdx, m_advCutAxis, m_advCutPosition, keepMode);
    }
    else
    {
      // Planar cut mode (对齐上游 CutMode::cutPlanar)
      return projectService_->cutObject(srcIdx, m_advCutAxis, m_advCutPosition, keepMode);
    }
      },
      srcIdx, keepMode);

  statusText_ = tr("切割失败");
  emit stateChanged();
  return false;
}

// ── v5.13 gap-closure: discrete AdvancedCut connector pins ────────────────

int EditorViewModel::advancedCutConnectorCount() const
{
  const int obj = primarySelectedSourceIndex(this);
  return (obj >= 0 && projectService_) ? projectService_->objectCutConnectorCount(obj) : 0;
}

QByteArray EditorViewModel::advancedCutMarkerData() const { return m_advancedCutMarkerData; }
void EditorViewModel::refreshAdvancedCutConnectors()
{
  // v5.13: rebuild pin markers + count for the current selection (gizmo entry).
  rebuildAdvancedCutConnectorMarkers();
  emit stateChanged();
}

bool EditorViewModel::clearAdvancedCutConnectors()
{
  const int obj = primarySelectedSourceIndex(this);
  if (obj < 0 || !projectService_)
    return false;
  const bool ok = projectService_->clearCutConnectors(obj);
  if (ok) {
    rebuildAdvancedCutConnectorMarkers();
    emit cutToolChanged();
  }
  return ok;
}

bool EditorViewModel::placeAdvancedCutConnector(int pickedSourceIndex,
                                                QVector3D rayOrigin, QVector3D rayDir)
{
  // 对齐上游 GLGizmoAdvancedCut::add_connector：世界射线 → 网格表面命中 →
  // 以 mesh-local 命中点放置连接器（Z 轴对齐当前切割轴）。复用共享的
  // SceneRaycaster（measure/paint/hollow 同一实例）与 S4 共享变换链。
  if (!projectService_ || pickedSourceIndex < 0 || !m_advCutConnectors)
    return false;

  const VolumeRaycastResult pick = raycastObjectVolumes(
      projectService_, m_sceneRaycaster, pickedSourceIndex, rayOrigin, rayDir);
  if (!pick.hasHit)
    return false;
  const OWzx::SceneRaycasterHit &hit = pick.hit;

  // Pin dimensions (对齐上游 add_connector 的量纲)：radius = size/2（size 是
  // 直径语义的滑块值），height = size × depth 比例。
  const float pinRadius = m_connectorSize * 0.5f;
  const float pinHeight = std::max(0.5f, m_connectorSize * m_connectorDepth);
  const bool ok = projectService_->addCutConnector(
      hit.objectIndex,
      double(hit.meshLocalPosition.x()), double(hit.meshLocalPosition.y()),
      double(hit.meshLocalPosition.z()),
      pinRadius, pinHeight,
      int(m_connectorType), int(m_connectorStyle), int(m_connectorShape),
      m_advCutAxis);
  if (!ok) {
    statusText_ = projectService_->lastError();
    emit stateChanged();
    return false;
  }
  rebuildAdvancedCutConnectorMarkers();
  emit stateChanged();
  return true;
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
  if (!projectService_ || filePath.isEmpty())
    return false;
  if (m_contextPlateIndex < 0)
    m_contextPlateIndex = currentPlateIndex();
  setSvgFilePath(filePath);
  const int before = projectService_->modelCount();
  if (!addFilesToContextPlate(QStringList{filePath}))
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

// Phase 240 (GIZ-04): cut execution carrying the interactive plane rotation
// (upstream GLGizmoCut3D rotated plane -> Cut::perform_with_plane with
// get_cut_matrix's rotated m_rotation_m, GLGizmoCut.cpp:3234-3253).
bool EditorViewModel::cutSelectedWithRotation()
{
  if (!projectService_ || m_selectedSourceIndices.isEmpty())
    return false;
  if (m_selectedSourceIndices.size() != 1)
  {
    statusText_ = tr("Cut requires exactly one selected object");
    emit stateChanged();
    return false;
  }
  const int srcIdx = *m_selectedSourceIndices.constBegin();
  return runCutOperation(
      [&]() {
        return projectService_->cutObjectWithRotation(srcIdx, m_cutAxis, m_cutPosition,
                                                      m_cutRotationX, m_cutRotationY, m_cutRotationZ,
                                                      m_cutKeepMode, m_cutPlaceOnCut, m_cutToParts);
      },
      srcIdx, m_cutKeepMode);
}
void EditorViewModel::flipCutPlane()
{
  // 翻转切割位置到对称侧 (对齐上游 GLGizmoCut::flip_cut_plane)
  m_cutPosition = -m_cutPosition;
  emit stateChanged();
}
