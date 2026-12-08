#include "core/viewmodels/editor/EditorViewModelInternal.h"

using namespace OWzx::EditorInternal;

// AU-3: Brim Ears gizmo VM layer (extracted from EditorMeshTools.cpp for
// the file-size gate). See EditorMeshTools.cpp hollow section for the
// mirrored pattern.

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
  if (qFuzzyCompare(m_brimEarRadius, clamped))
    return;
  m_brimEarRadius = clamped;
  // AU-3 review (upstream update_cache_radius): the slider/wheel live-applies
  // the new radius to selected points; one undo entry per burst is pushed by
  // commitBrimEarRadiusChange (idle timer or the next brim mutation).
  const int obj = primarySelectedSourceIndex(this);
  if (projectService_ && obj >= 0 && !m_brimSelectedPoints.isEmpty())
  {
    if (!m_brimRadiusPending)
    {
      m_brimRadiusBefore = projectService_->objectBrimPoints(obj);
      m_brimRadiusPending = true;
    }
    QVariantList points = projectService_->objectBrimPoints(obj);
    for (int idx : m_brimSelectedPoints)
    {
      if (idx < 0 || idx >= points.size())
        continue;
      QVariantMap pm = points.at(idx).toMap();
      pm.insert(QStringLiteral("r"), clamped);
      points[idx] = pm;
    }
    projectService_->setObjectBrimPoints(obj, points);
    rebuildBrimEarMarkerData();
    if (!m_brimRadiusCommitTimer)
    {
      m_brimRadiusCommitTimer = new QTimer(this);
      m_brimRadiusCommitTimer->setSingleShot(true);
      connect(m_brimRadiusCommitTimer, &QTimer::timeout, this,
              &EditorViewModel::commitBrimEarRadiusChange);
    }
    m_brimRadiusCommitTimer->start(700);
  }
  if (m_brimHoverValid)
    rebuildBrimEarMarkerData();
  emit brimEarsToolChanged();
}

void EditorViewModel::adjustBrimEarRadiusByWheel(int steps)
{
  if (steps == 0)
    return;
  setBrimEarRadius(m_brimEarRadius + float(steps) * 0.1f);
}

void EditorViewModel::commitBrimEarRadiusChange()
{
  if (!m_brimRadiusPending)
    return;
  m_brimRadiusPending = false;
  if (m_brimRadiusCommitTimer)
    m_brimRadiusCommitTimer->stop();
  const int obj = primarySelectedSourceIndex(this);
  const QVariantList before = m_brimRadiusBefore;
  m_brimRadiusBefore = {};
  if (projectService_ && obj >= 0)
  {
    finishBrimPointsEdit(obj, before);
    rebuildBrimEarMarkerData();
  }
  emit brimEarsToolChanged();
  emit brimEarsDataChanged();
}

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

namespace {

// AU-3 review: stored brim-point frame is the upstream engine frame —
// ModelObject::brim_points are transformed by the instance matrix only
// (Brim.cpp instances[0] path, GLGizmoBrimEars cache = instance-inverse of
// world). meshLocalPosition is raw ITS coordinates, so the stored point is
// volMatrix * meshLocal (slic3r coords), with world z forced to the bed
// plane exactly like upstream ("BBS brim ear position is placed on the
// bottom side": world_pos.z = -0.0001 before the inverse transform).
QVector3D brimStoredPointFromHit(ProjectService *service, int obj, int volumeIndex,
                                 const Slic3r::Vec3f &meshLocal)
{
  const QMatrix4x4 volMat = service->objectVolumeMatrix(obj, volumeIndex);
  QVector3D stored = volMat.map(QVector3D(meshLocal.x(), meshLocal.y(), meshLocal.z()));
  const QMatrix4x4 instMat = service->objectInstanceMatrix(obj, 0);
  QVector3D world = instMat.map(stored);
  world.setZ(-0.0001f);
  const QMatrix4x4 inv = instMat.inverted();
  if (!inv.isIdentity())
    stored = inv.map(world);
  return stored;
}

}  // namespace

namespace {

// AU-3 review: per-instance GL transforms for marker/rect lifting, taken
// from the render-batch channel exactly like volumeChainFor (first batch
// per volume) but enumerated over every instance of the object.
std::vector<Slic3r::Transform3d> brimInstanceGlTransforms(ProjectService *service, int obj)
{
  std::vector<Slic3r::Transform3d> out;
  const VolumeChainSource src = loadVolumeChainSource(service);
  if (src.valid)
  {
    for (int b = 0; b < src.objects.size(); ++b)
      if (src.objects.at(b) == obj && src.volumes.at(b) == 0)
        out.push_back(OWzx::volumeWorldTransform(src.channel.at(b)));
  }
  if (out.empty())
    out.push_back(volumeChainFor(src, obj, 0));
  return out;
}

}  // namespace

bool EditorViewModel::placeBrimEarPoint(int pickedSourceIndex, QVector3D rayOrigin, QVector3D rayDir,
                                        int modifiers)
{
  commitBrimEarRadiusChange();
  if (!projectService_ || pickedSourceIndex < 0)
    return false;

  const VolumeRaycastResult pick = raycastObjectVolumes(
      projectService_, m_sceneRaycaster, pickedSourceIndex, rayOrigin, rayDir);
  if (!pick.hasHit)
    return false;
  const OWzx::SceneRaycasterHit &hit = pick.hit;
  const int obj = hit.objectIndex >= 0 ? hit.objectIndex : pickedSourceIndex;
  const QVector3D stored =
      brimStoredPointFromHit(projectService_, obj, hit.volumeIndex, hit.meshLocalPosition);

  const QVariantList points = projectService_->objectBrimPoints(obj);
  const bool shiftDown = (modifiers & int(Qt::ShiftModifier)) != 0;
  const bool altDown = (modifiers & int(Qt::AltModifier)) != 0;

  // Near an existing point (upstream hover-id semantics): Shift toggles its
  // selection, Alt only deselects, plain press begins a point drag.
  for (int i = 0; i < points.size(); ++i)
  {
    const QVariantMap pm = points.at(i).toMap();
    const float dx = stored.x() - pm.value(QStringLiteral("x")).toFloat();
    const float dy = stored.y() - pm.value(QStringLiteral("y")).toFloat();
    const float dz = stored.z() - pm.value(QStringLiteral("z")).toFloat();
    const float thresh = std::max(pm.value(QStringLiteral("r")).toFloat(), m_brimEarRadius) * 1.5f;
    if (dx * dx + dy * dy + dz * dz > thresh * thresh)
      continue;
    if (shiftDown || altDown)
    {
      if (m_brimSelectedPoints.contains(i))
        m_brimSelectedPoints.remove(i);
      else if (!altDown)
        m_brimSelectedPoints.insert(i);
      rebuildBrimEarMarkerData();
      emit brimEarsToolChanged();
      emit brimEarsDataChanged();
      return true;
    }
    // Plain press on a point: begin drag (upstream returns false to the
    // canvas drag, on_dragging moves the hover point). Undo is captured at
    // drag end from m_brimDragBefore.
    m_brimDragIndex = i;
    m_brimDragObject = obj;
    m_brimDragBefore = points;
    return true;
  }

  if (shiftDown || altDown)
    return false;  // rectangle stream owns modifier presses (no placement)

  // Plain click on empty mesh with a live selection deselects all instead
  // of adding (upstream select_point(NoPoints) branch).
  if (!m_brimSelectedPoints.isEmpty())
  {
    m_brimSelectedPoints.clear();
    rebuildBrimEarMarkerData();
    emit brimEarsToolChanged();
    emit brimEarsDataChanged();
    return true;
  }

  const QVariantList before = points;
  if (!projectService_->appendObjectBrimPoint(obj, stored.x(), stored.y(), stored.z(),
                                              m_brimEarRadius))
    return false;
  finishBrimPointsEdit(obj, before);
  rebuildBrimEarMarkerData();
  emit brimEarsToolChanged();
  emit brimEarsDataChanged();
  emit stateChanged();
  return true;
}

bool EditorViewModel::rightClickBrimEarPoint(int pickedSourceIndex, QVector3D rayOrigin,
                                             QVector3D rayDir)
{
  commitBrimEarRadiusChange();
  if (!projectService_ || pickedSourceIndex < 0)
    return false;
  const VolumeRaycastResult pick = raycastObjectVolumes(
      projectService_, m_sceneRaycaster, pickedSourceIndex, rayOrigin, rayDir);
  if (!pick.hasHit)
    return false;
  const OWzx::SceneRaycasterHit &hit = pick.hit;
  const int obj = hit.objectIndex >= 0 ? hit.objectIndex : pickedSourceIndex;
  const QVector3D stored =
      brimStoredPointFromHit(projectService_, obj, hit.volumeIndex, hit.meshLocalPosition);
  const QVariantList points = projectService_->objectBrimPoints(obj);
  for (int i = 0; i < points.size(); ++i)
  {
    const QVariantMap pm = points.at(i).toMap();
    const float dx = stored.x() - pm.value(QStringLiteral("x")).toFloat();
    const float dy = stored.y() - pm.value(QStringLiteral("y")).toFloat();
    const float dz = stored.z() - pm.value(QStringLiteral("z")).toFloat();
    const float thresh = std::max(pm.value(QStringLiteral("r")).toFloat(), m_brimEarRadius) * 1.5f;
    if (dx * dx + dy * dy + dz * dz <= thresh * thresh)
    {
      // Upstream RightDown: select only this point, then delete selected.
      m_brimSelectedPoints = {i};
      deleteSelectedBrimEarPoints();
      return true;
    }
  }
  return false;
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

void EditorViewModel::moveBrimEarPointDrag(QVector3D rayOrigin, QVector3D rayDir)
{
  if (!projectService_ || m_brimDragIndex < 0 || m_brimDragObject < 0)
    return;
  const VolumeRaycastResult pick = raycastObjectVolumes(
      projectService_, m_sceneRaycaster, m_brimDragObject, rayOrigin, rayDir);
  if (!pick.hasHit)
    return;
  const OWzx::SceneRaycasterHit &hit = pick.hit;
  const QVector3D stored =
      brimStoredPointFromHit(projectService_, m_brimDragObject, hit.volumeIndex, hit.meshLocalPosition);
  QVariantList points = projectService_->objectBrimPoints(m_brimDragObject);
  if (m_brimDragIndex >= points.size())
    return;
  QVariantMap pm = points.at(m_brimDragIndex).toMap();
  pm.insert(QStringLiteral("x"), stored.x());
  pm.insert(QStringLiteral("y"), stored.y());
  // z kept (upstream on_dragging only rewrites x/y).
  points[m_brimDragIndex] = pm;
  projectService_->setObjectBrimPoints(m_brimDragObject, points);
  rebuildBrimEarMarkerData();
  emit brimEarsDataChanged();
}

void EditorViewModel::endBrimEarPointDrag()
{
  commitBrimEarRadiusChange();
  if (m_brimDragIndex < 0 || m_brimDragObject < 0 || !projectService_)
  {
    m_brimDragIndex = -1;
    return;
  }
  const int obj = m_brimDragObject;
  const QVariantList before = m_brimDragBefore;
  m_brimDragIndex = -1;
  m_brimDragObject = -1;
  m_brimDragBefore = {};
  finishBrimPointsEdit(obj, before);
  rebuildBrimEarMarkerData();
  emit brimEarsToolChanged();
  emit brimEarsDataChanged();
  emit stateChanged();
}

void EditorViewModel::selectAllBrimEarPoints()
{
  const int obj = primarySelectedSourceIndex(this);
  if (!projectService_ || obj < 0)
    return;
  const int n = projectService_->objectBrimPointCount(obj);
  m_brimSelectedPoints.clear();
  for (int i = 0; i < n; ++i)
    m_brimSelectedPoints.insert(i);
  rebuildBrimEarMarkerData();
  emit brimEarsToolChanged();
  emit brimEarsDataChanged();
}

void EditorViewModel::applyBrimEarRectSelection(QRectF rect, QSize viewportSize,
                                                QMatrix4x4 view, QMatrix4x4 projection,
                                                int modifiers)
{
  const int obj = primarySelectedSourceIndex(this);
  if (!projectService_ || obj < 0 || viewportSize.width() <= 0 || viewportSize.height() <= 0)
    return;
  const QVariantList points = projectService_->objectBrimPoints(obj);
  if (points.isEmpty())
    return;
  m_brimHoverValid = false;
  const bool deselect = (modifiers & int(Qt::AltModifier)) != 0;
  const QMatrix4x4 viewProj = projection * view;
  const QVector3D camPos = view.inverted().map(QVector3D(0.0f, 0.0f, 0.0f));
  const QRectF normRect = rect.normalized();

  const std::vector<Slic3r::Transform3d> instGLs = brimInstanceGlTransforms(projectService_, obj);
  for (int i = 0; i < points.size(); ++i)
  {
    const QVariantMap pm = points.at(i).toMap();
    const QVector3D stored(pm.value(QStringLiteral("x")).toFloat(),
                           pm.value(QStringLiteral("y")).toFloat(),
                           pm.value(QStringLiteral("z")).toFloat());
    bool visibleAny = false;
    for (size_t inst = 0; inst < instGLs.size() && !visibleAny; ++inst)
    {
      const Slic3r::Transform3d &instGL = instGLs[inst];
      const Slic3r::Vec3d worldD = instGL * Slic3r::Vec3d(double(stored.x()), double(stored.y()), double(stored.z()));
      const QVector4D world4(float(worldD.x()), float(worldD.y()), float(worldD.z()), 1.0f);
      const QVector4D clipPos = viewProj * world4;
      if (clipPos.w() <= 0.0f)
        continue;
      const float ndcX = clipPos.x() / clipPos.w();
      const float ndcY = clipPos.y() / clipPos.w();
      if (ndcX < -1.0f || ndcX > 1.0f || ndcY < -1.0f || ndcY > 1.0f)
        continue;
      const QPointF screen((ndcX + 1.0f) * 0.5f * float(viewportSize.width()),
                           (1.0f - ndcY) * 0.5f * float(viewportSize.height()));
      if (!normRect.contains(screen))
        continue;
      // Occlusion (upstream get_unobscured_idxs): the point is visible when
      // the camera ray toward it — or toward its cone base (point + normal,
      // normal up in object space) — reaches it unobscured.
      const QVector3D worldGL(float(worldD.x()), float(worldD.y()), float(worldD.z()));
      const auto unobscured = [&](const QVector3D &targetGL) {
        const QVector3D dir = targetGL - camPos;
        const float dist = dir.length();
        if (dist < 1e-6f)
          return true;
        const VolumeRaycastResult rp = raycastObjectVolumes(
            projectService_, m_sceneRaycaster, obj, camPos, dir.normalized());
        if (!rp.hasHit)
          return true;
        const Slic3r::Vec3d hitWorldD =
            rp.worldTransform * rp.hit.meshLocalPosition.cast<double>();
        const QVector3D hitGL(float(hitWorldD.x()), float(hitWorldD.y()), float(hitWorldD.z()));
        return (hitGL - camPos).length() >= dist - 1.0f;
      };
      if (unobscured(worldGL))
      {
        visibleAny = true;
      }
      else
      {
        const Slic3r::Vec3d baseStored = Slic3r::Vec3d(double(stored.x()), double(stored.y()), double(stored.z())) + Slic3r::Vec3d(0, 0, 1);
        const Slic3r::Vec3d baseWorldD = instGL * baseStored;
        const QVector3D baseGL(float(baseWorldD.x()), float(baseWorldD.y()), float(baseWorldD.z()));
        visibleAny = unobscured(baseGL);
      }
    }
    if (!visibleAny)
      continue;
    if (deselect)
      m_brimSelectedPoints.remove(i);
    else
      m_brimSelectedPoints.insert(i);
  }
  rebuildBrimEarMarkerData();
  emit brimEarsToolChanged();
  emit brimEarsDataChanged();
}

void EditorViewModel::deleteSelectedBrimEarPoints()
{
  commitBrimEarRadiusChange();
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
  commitBrimEarRadiusChange();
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
  commitBrimEarRadiusChange();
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

bool EditorViewModel::brimEarsHoverActive() const { return m_brimHoverValid; }

void EditorViewModel::clearBrimEarHover()
{
  if (!m_brimHoverValid)
    return;
  m_brimHoverValid = false;
  m_brimHoverObject = -1;
  rebuildBrimEarMarkerData();
  emit brimEarsToolChanged();
  emit brimEarsDataChanged();
}

void EditorViewModel::updateBrimEarHover(int pickedSourceIndex, QVector3D rayOrigin, QVector3D rayDir)
{
  if (!projectService_ || pickedSourceIndex < 0)
  {
    clearBrimEarHover();
    return;
  }
  const VolumeRaycastResult pick = raycastObjectVolumes(
      projectService_, m_sceneRaycaster, pickedSourceIndex, rayOrigin, rayDir);
  if (!pick.hasHit)
  {
    clearBrimEarHover();
    return;
  }
  const OWzx::SceneRaycasterHit &hit = pick.hit;
  const int obj = hit.objectIndex >= 0 ? hit.objectIndex : pickedSourceIndex;
  const QVector3D stored =
      brimStoredPointFromHit(projectService_, obj, hit.volumeIndex, hit.meshLocalPosition);
  const bool wasValid = m_brimHoverValid;
  const bool sameSpot = wasValid && m_brimHoverObject == obj
      && (stored - m_brimHoverStored).length() < 0.05f;
  m_brimHoverObject = obj;
  m_brimHoverStored = stored;
  m_brimHoverValid = true;
  if (sameSpot)
    return;
  rebuildBrimEarMarkerData();
  if (!wasValid)
    emit brimEarsToolChanged();
  emit brimEarsDataChanged();
}

void EditorViewModel::rebuildBrimEarMarkerData()
{
  // Packed format mirrors hollowMarkerData: [uint32 count] + N*GizmoVertex
  // world-space discs. Unlike the previous AU-3 pass, discs are emitted for
  // EVERY instance (upstream renders the object-level points through each
  // instance transform; the engine generates ears per instance too).
  // Selected = orange, normal = blue, invalid (world z > 0 for that
  // instance: the engine skips those) = red.
  m_brimEarsMarkerData.clear();
  m_brimEarPointCount = 0;
  m_brimEarsInvalidCount = 0;
  const int obj = primarySelectedSourceIndex(this);
  if (!projectService_ || obj < 0)
    return;
  const QVariantList points = projectService_->objectBrimPoints(obj);
  if (points.isEmpty())
    return;
  m_brimEarPointCount = points.size();

  std::vector<GizmoVertex> verts;
  constexpr int kSegs = 12;
  static constexpr std::array<float, 4> kInvalidColor{1.0f, 0.3f, 0.3f, 0.5f};  // ERR_COLOR
  static constexpr std::array<float, 4> kSelectedColor{0.0f, 0.5f, 0.5f, 1.0f};  // SELECTED_COLOR
  static constexpr std::array<float, 4> kNormalColor{0.7f, 0.7f, 0.7f, 1.0f};  // DEF_COLOR

  const std::vector<Slic3r::Transform3d> instGLs = brimInstanceGlTransforms(projectService_, obj);
  for (size_t inst = 0; inst < instGLs.size(); ++inst)
  {
    const QMatrix4x4 instMat = projectService_->objectInstanceMatrix(obj, int(inst));
    const Slic3r::Transform3d &instGL = instGLs[inst];
    for (int i = 0; i < points.size(); ++i)
    {
      const QVariantMap pm = points.at(i).toMap();
      const QVector3D stored(pm.value(QStringLiteral("x")).toFloat(),
                             pm.value(QStringLiteral("y")).toFloat(),
                             pm.value(QStringLiteral("z")).toFloat());
      const float radius = std::max(pm.value(QStringLiteral("r")).toFloat(), 0.5f);
      const QVector3D worldSlicer = instMat.map(stored);
      const bool invalid = worldSlicer.z() > 0.05f;
      if (inst == 0 && invalid)
        ++m_brimEarsInvalidCount;
      const std::array<float, 4> &color = invalid             ? kInvalidColor
                                          : m_brimSelectedPoints.contains(i) ? kSelectedColor
                                                                             : kNormalColor;
      const Slic3r::Vec3d centerD = instGL * Slic3r::Vec3d(double(stored.x()), double(stored.y()), double(stored.z()));
      const Slic3r::Vec3f center(float(centerD.x()), float(centerD.y()), float(centerD.z()));
      std::vector<Slic3r::Vec3f> ring(kSegs);
      for (int s = 0; s < kSegs; ++s)
      {
        const float ang = float(s) * 2.f * float(M_PI) / float(kSegs);
        const QVector3D ringStored = stored + QVector3D(std::cos(ang) * radius,
                                                        std::sin(ang) * radius, 0.0f);
        const Slic3r::Vec3d w = instGL * Slic3r::Vec3d(double(ringStored.x()), double(ringStored.y()), double(ringStored.z()));
        ring[size_t(s)] = Slic3r::Vec3f(float(w.x()), float(w.y()), float(w.z()));
      }
      for (int s = 0; s < kSegs; ++s)
      {
        const Slic3r::Vec3f &a = ring[size_t(s)];
        const Slic3r::Vec3f &b = ring[size_t((s + 1) % kSegs)];
        verts.push_back({center.x(), center.y(), center.z(), color[0], color[1], color[2], color[3]});
        verts.push_back({a.x(), a.y(), a.z(), color[0], color[1], color[2], color[3]});
        verts.push_back({b.x(), b.y(), b.z(), color[0], color[1], color[2], color[3]});
      }
    }
  }

  // AU-3 review: hover ghost disc (upstream render_hover_point appended to
  // the render cache) — first instance only, current new-point radius,
  // HOVER_COLOR = DEF grey at 50% alpha.
  if (m_brimHoverValid && m_brimHoverObject == obj && !instGLs.empty())
  {
    static constexpr std::array<float, 4> kHoverColor{0.7f, 0.7f, 0.7f, 0.5f};
    const Slic3r::Transform3d &instGL = instGLs.front();
    const float hr = std::max(m_brimEarRadius, 0.5f);
    const Slic3r::Vec3d centerD = instGL * Slic3r::Vec3d(double(m_brimHoverStored.x()),
                                                         double(m_brimHoverStored.y()),
                                                         double(m_brimHoverStored.z()));
    const Slic3r::Vec3f center(float(centerD.x()), float(centerD.y()), float(centerD.z()));
    for (int sg = 0; sg < kSegs; ++sg)
    {
      const float a0 = float(sg) * 2.f * float(M_PI) / float(kSegs);
      const float a1 = float(sg + 1) * 2.f * float(M_PI) / float(kSegs);
      const QVector3D hoverStored = m_brimHoverStored;
      const auto ringPt = [&instGL, &hoverStored, hr](float ang) {
        const Slic3r::Vec3d local(double(hoverStored.x()) + hr * std::cos(ang),
                                  double(hoverStored.y()) + hr * std::sin(ang),
                                  double(hoverStored.z()));
        const Slic3r::Vec3d w = instGL * local;
        return Slic3r::Vec3f(float(w.x()), float(w.y()), float(w.z()));
      };
      const Slic3r::Vec3f pa = ringPt(a0);
      const Slic3r::Vec3f pb = ringPt(a1);
      verts.push_back({center.x(), center.y(), center.z(), kHoverColor[0], kHoverColor[1], kHoverColor[2], kHoverColor[3]});
      verts.push_back({pa.x(), pa.y(), pa.z(), kHoverColor[0], kHoverColor[1], kHoverColor[2], kHoverColor[3]});
      verts.push_back({pb.x(), pb.y(), pb.z(), kHoverColor[0], kHoverColor[1], kHoverColor[2], kHoverColor[3]});
    }
  }

  const uint32_t count = uint32_t(verts.size());
  const int totalBytes = 4 + int(verts.size()) * int(sizeof(GizmoVertex));
  m_brimEarsMarkerData.resize(totalBytes);
  char *out = m_brimEarsMarkerData.data();
  std::memcpy(out, &count, 4);
  std::memcpy(out + 4, verts.data(), verts.size() * sizeof(GizmoVertex));
}

