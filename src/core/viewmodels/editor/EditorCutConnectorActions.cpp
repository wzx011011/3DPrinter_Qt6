// EditorCutConnectorActions.cpp -- 5.2 batches B4/B5 dedicated slice.
//
// PHASE-E-SIZE: EditorMeshTools.cpp / EditorTransformGizmo.cpp sit near the
// 2000-line PHASE-E-SIZE guard, so every connector-selection and
// non-manifold-repair view-model behavior lives here. The slice groups:
//   B4 (upstream GLGizmoCut.cpp m_selected machinery): marker rebuild with
//   selection highlight, per-pin select/delete/bulk edit, the connector
//   toggle gate (:2941), and the connector property setters that update the
//   placement defaults OR the selected pins (apply_selected_connectors,
//   :2413-2501).
//   B5 (upstream :3639-3682 non-manifold prompt): pending open-edge state
//   after a cut plus the real ModelVolume::repair CGAL repair / dismiss flow
//   (D3 = engine parity, zero admesh fallback).
#include "core/viewmodels/editor/EditorViewModelInternal.h"
#include "core/services/project/CutContourSelection.h" // 5.2 B6: contour gates

#include <algorithm>

using namespace OWzx::EditorInternal;

// ── v5.13 / 5.2 B4: marker rebuild with selection highlight ──────────────

void EditorViewModel::rebuildAdvancedCutConnectorMarkers()
{
  // v5.13: connector-pin markers (same packed format as the hollow cylinder
  // markers, consumed by renderAdvancedCutMarkers). Each pin is a 16-segment
  // cylinder from pos along its normal for height (mesh-local -> world).
  // 5.2 batch B4: selected pins bake an amber highlight color, and the pin
  // base world positions ride along for the viewport hit test / rect
  // selection (upstream colors the selected connector bodies, :2205).
  m_advancedCutMarkerData.clear();
  m_advancedCutConnectorWorldPositions.clear();
  const int obj = primarySelectedSourceIndex(this);
  if (!projectService_ || obj < 0) {
    emit advancedCutConnectorDataChanged();
    return;
  }
  const QVariantList connectors = projectService_->objectCutConnectors(obj);
  if (connectors.isEmpty()) {
    emit advancedCutConnectorDataChanged();
    return;
  }

  // Clamp stale selection entries (pins deleted / object switched) so the
  // highlight can never point outside the live pin list.
  for (int i = m_advancedCutSelectedConnectors.size() - 1; i >= 0; --i) {
    const int idx = m_advancedCutSelectedConnectors.at(i);
    if (idx < 0 || idx >= connectors.size())
      m_advancedCutSelectedConnectors.removeAt(i);
  }

  // S4: shared pick/render chain for the mesh-local -> world lift (volume 0,
  // the body volume the pins are seeded from) -- same freshness contract as
  // the hollow markers above.
  const Slic3r::Transform3d worldTransform =
      volumeChainFor(loadVolumeChainSource(projectService_), obj, 0);

  std::vector<GizmoVertex> verts;
  constexpr float kUnselected[4] = {0.30f, 0.65f, 0.95f, 0.85f}; // blue-ish pins
  constexpr float kSelected[4] = {1.00f, 0.72f, 0.15f, 0.95f};   // amber highlight
  constexpr int kSegs = 16;
  verts.reserve(int(connectors.size()) * 96 * 3);
  auto pushTri = [&verts](const Slic3r::Vec3f &a, const Slic3r::Vec3f &b,
                          const Slic3r::Vec3f &c, const float color[4]) {
    verts.push_back({a.x(), a.y(), a.z(), color[0], color[1], color[2], color[3]});
    verts.push_back({b.x(), b.y(), b.z(), color[0], color[1], color[2], color[3]});
    verts.push_back({c.x(), c.y(), c.z(), color[0], color[1], color[2], color[3]});
  };
  for (int pinIndex = 0; pinIndex < connectors.size(); ++pinIndex) {
    const QVariantMap cm = connectors.at(pinIndex).toMap();
    const Slic3r::Vec3f pos(cm.value(QStringLiteral("px")).toFloat(),
                            cm.value(QStringLiteral("py")).toFloat(),
                            cm.value(QStringLiteral("pz")).toFloat());
    const Slic3r::Vec3f n(cm.value(QStringLiteral("nx")).toFloat(),
                          cm.value(QStringLiteral("ny")).toFloat(),
                          cm.value(QStringLiteral("nz")).toFloat());
    const float radius = cm.value(QStringLiteral("radius")).toFloat();
    const float height = cm.value(QStringLiteral("height")).toFloat();
    const float *color = m_advancedCutSelectedConnectors.contains(pinIndex)
                             ? kSelected
                             : kUnselected;
    // World-space pin base for the viewport picking list (pin order).
    const Slic3r::Vec3d worldPos = worldTransform * pos.cast<double>();
    m_advancedCutConnectorWorldPositions.append(
        QVector3D(float(worldPos.x()), float(worldPos.y()), float(worldPos.z())));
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
      pushTri(W(baseRing[s]), W(baseRing[s2]), W(topRing[s]), color);
      pushTri(W(baseRing[s2]), W(topRing[s2]), W(topRing[s]), color);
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

QByteArray EditorViewModel::advancedCutMarkerData() const { return m_advancedCutMarkerData; }
QVariantList EditorViewModel::advancedCutConnectorWorldPositions() const
{
  return m_advancedCutConnectorWorldPositions;
}
void EditorViewModel::refreshAdvancedCutConnectors()
{
  rebuildAdvancedCutConnectorMarkers();
  emit stateChanged();
}

// ── 5.2 B4: connector toggle gate + selection lifecycle ──────────────────

bool EditorViewModel::advCutConnectors() const { return m_advCutConnectors; }

// Upstream GLGizmoCut.cpp:2941 renders the connector entry only in planar
// mode with both halves kept and no "Cut to parts"; 5.2 batch B6 adds the
// contour clause of the same line -- a contour selection collapsed to one
// object also disables the entry (:2941
// `part_selection.valid() && is_one_object()`). Turning the toggle ON is
// refused outside that state (turning OFF always works and drops the
// selection, matching unselect_all_connectors on leaving editing).
bool EditorViewModel::advCutConnectorsAvailable() const
{
  return m_cutMode == 0 && m_cutKeepMode == 0 && !m_cutToParts
      && !(m_cutContourSelection && m_cutContourSelection->valid()
           && m_cutContourSelection->isOneObject());
}

void EditorViewModel::setAdvCutConnectors(bool v)
{
  const bool on = v && advCutConnectorsAvailable();
  if (m_advCutConnectors == on)
    return;
  m_advCutConnectors = on;
  if (!on)
    unselectAllCutConnectors();
  // 5.2 batch B6: connector editing and contour toggling are mutually
  // exclusive gestures (upstream RightDown refuses contour toggles while
  // m_connectors_editing, GLGizmoCut.cpp:438); entering editing drops any
  // live contour selection.
  if (on)
    resetCutContourState();
  emit cutToolChanged();
}

// Upstream is_selection_changed (GLGizmoCut.cpp:3945-3957): plain click
// resets the selection to the hovered pin, Shift adds without clearing, Alt
// deselects. A Shift-click on an already-selected pin keeps it selected
// (upstream never toggles).
void EditorViewModel::selectCutConnector(int index, bool additive, bool remove)
{
  const int total = advancedCutConnectorCount();
  if (index < 0 || index >= total)
    return;
  if (remove)
    m_advancedCutSelectedConnectors.removeAll(index);
  else if (!additive)
    m_advancedCutSelectedConnectors = {index};
  else if (!m_advancedCutSelectedConnectors.contains(index))
    m_advancedCutSelectedConnectors.append(index);
  rebuildAdvancedCutConnectorMarkers();
  emit cutToolChanged();
}

void EditorViewModel::selectCutConnectorsInList(const QList<int> &indices, bool additive)
{
  if (!additive)
    m_advancedCutSelectedConnectors.clear();
  for (int idx : indices) {
    if (idx >= 0 && idx < advancedCutConnectorCount()
        && !m_advancedCutSelectedConnectors.contains(idx))
      m_advancedCutSelectedConnectors.append(idx);
  }
  rebuildAdvancedCutConnectorMarkers();
  emit cutToolChanged();
}

void EditorViewModel::unselectAllCutConnectors()
{
  if (m_advancedCutSelectedConnectors.isEmpty())
    return;
  m_advancedCutSelectedConnectors.clear();
  rebuildAdvancedCutConnectorMarkers();
  emit cutToolChanged();
}

// Upstream delete_selected_connectors (GLGizmoCut.cpp:3910-3931): snapshot
// ("Delete connector") BEFORE erasing; the OWZXOBJ cereal sidecar carries
// cut_connectors so undo restores the deleted pins verbatim. Clears the
// selection, rebuilds the markers and refreshes the panel gates.
bool EditorViewModel::deleteSelectedCutConnectors()
{
  const int obj = primarySelectedSourceIndex(this);
  if (obj < 0 || !projectService_ || m_advancedCutSelectedConnectors.isEmpty())
    return false;
  auto *cmd = m_undoManager ? new ObjectSnapshotCommand(obj, tr("Delete connector"),
                                                        projectService_)
                            : nullptr;
  const QList<int> doomed = m_advancedCutSelectedConnectors;
  const bool ok = projectService_->removeCutConnectors(obj, doomed);
  if (!ok) {
    delete cmd;
    statusText_ = projectService_->lastError();
    emit stateChanged();
    return false;
  }
  if (cmd) {
    cmd->setAfterState();
    m_undoManager->push(cmd);
  }
  m_advancedCutSelectedConnectors.clear();
  rebuildAdvancedCutConnectorMarkers();
  emit cutToolChanged();
  emit stateChanged();
  return true;
}

// ── 5.2 B4: bulk edit over the selected pins ─────────────────────────────

// Shared tail of the connector property setters (upstream
// apply_selected_connectors, GLGizmoCut.cpp:2413-2501): with connector
// editing on and at least one pin selected, a property change lands on every
// selected pin inside an undoable in-object snapshot and rebuilds the
// markers. With zero pins selected the setters only update the next-pin
// placement defaults as before. Returns true when a pin changed.
bool EditorViewModel::applySelectedConnectorPatch(const OWzx::CutConnectorPatch &patch,
                                                  const QString &undoText)
{
  const int obj = primarySelectedSourceIndex(this);
  if (obj < 0 || !projectService_ || !m_advCutConnectors
      || m_advancedCutSelectedConnectors.isEmpty())
    return false;
  auto *cmd = m_undoManager ? new ObjectSnapshotCommand(obj, undoText, projectService_)
                            : nullptr;
  const bool ok = projectService_->updateCutConnectors(obj, m_advancedCutSelectedConnectors,
                                                       patch);
  if (!ok) {
    // Nothing actually changed on any selected pin: no undo entry, matching
    // upstream's change-only snapshots.
    delete cmd;
    return false;
  }
  if (cmd) {
    cmd->setAfterState();
    m_undoManager->push(cmd);
  }
  rebuildAdvancedCutConnectorMarkers();
  return true;
}

// ── Cut connector settings (upstream GLGizmoCut connector); moved here from
// EditorTransformGizmo.cpp in 5.2 B4 with the selected-pin bulk edit ──

int EditorViewModel::cutMode() const { return m_cutMode; }
void EditorViewModel::setCutMode(int mode)
{
  // Upstream GLGizmoCut.cpp:2917: the mode selector is locked while placed
  // connector pins exist -- a tongue-and-groove switch would orphan them
  // (the groove path never consumes pins).
  if (advancedCutConnectorCount() > 0)
    return;
  if (m_cutMode != mode)
  {
    m_cutMode = mode;
    // 5.2 batch B6: a mode switch invalidates the contour selection
    // (upstream reset_cut_by_contours re-runs per mode, :2588-2599).
    resetCutContourState();
    emit cutToolChanged();
  }
}
int EditorViewModel::connectorType() const { return m_connectorType; }
void EditorViewModel::setConnectorType(int v)
{
  if (m_connectorType == v)
    return;

  const int previous = m_connectorType;
  m_connectorType = v;

  // Upstream GLGizmoCut: Dowel pins force the Prism style, Snap pins force
  // the Circle shape (render_connect_type_radio_button branches, :2432-2451).
  if (m_connectorType == 1)
    m_connectorStyle = 0;
  else if (m_connectorType == 2)
    m_connectorShape = 3;

  emit cutToolChanged();

  // Bulk edit: the type change lands on every selected pin; the coerced
  // style/shape ride along exactly like the upstream type branch.
  if (m_advCutConnectors && !m_advancedCutSelectedConnectors.isEmpty()) {
    OWzx::CutConnectorPatch patch;
    patch.type = v;
    if (v == 1)
      patch.style = 0;
    else if (v == 2)
      patch.shape = 3;
    if (previous == 2 && v != 2)
      patch.shape = m_connectorShape; // leaving Snap restores the picked shape
    applySelectedConnectorPatch(patch, tr("Edit connector"));
  }
}
int EditorViewModel::connectorStyle() const { return m_connectorStyle; }
void EditorViewModel::setConnectorStyle(int v)
{
  if (m_connectorType != 0)
    v = 0;
  if (m_connectorStyle != v)
  {
    m_connectorStyle = v;
    emit cutToolChanged();
    OWzx::CutConnectorPatch patch;
    patch.style = v;
    applySelectedConnectorPatch(patch, tr("Edit connector"));
  }
}
int EditorViewModel::connectorShape() const { return m_connectorShape; }
void EditorViewModel::setConnectorShape(int v)
{
  if (m_connectorType == 2)
    v = 3;
  if (m_connectorShape != v)
  {
    m_connectorShape = v;
    emit cutToolChanged();
    OWzx::CutConnectorPatch patch;
    patch.shape = v;
    applySelectedConnectorPatch(patch, tr("Edit connector"));
  }
}
float EditorViewModel::connectorSize() const { return m_connectorSize; }
void EditorViewModel::setConnectorSize(float v)
{
  if (!qFuzzyCompare(m_connectorSize, v))
  {
    m_connectorSize = v;
    emit cutToolChanged();
    // Upstream stores radius = size / 2 (the Size slider is a diameter,
    // GLGizmoCut.cpp:2484-2489).
    OWzx::CutConnectorPatch patch;
    patch.radius = v * 0.5f;
    applySelectedConnectorPatch(patch, tr("Edit connector"));
  }
}

// ── v5.13 placement / clear (moved from EditorMeshTools.cpp in 5.2 B4) ──

bool EditorViewModel::clearAdvancedCutConnectors()
{
  const int obj = primarySelectedSourceIndex(this);
  if (obj < 0 || !projectService_)
    return false;
  const bool ok = projectService_->clearCutConnectors(obj);
  if (ok) {
    m_advancedCutSelectedConnectors.clear();
    rebuildAdvancedCutConnectorMarkers();
    emit cutToolChanged();
  }
  return ok;
}

bool EditorViewModel::placeCutConnector(int pickedSourceIndex, QVector3D worldPlaneHit)
{
  // Upstream add_connector (GLGizmoCut.cpp:3880-3911): the viewport has
  // already intersected the pick ray with the real cut plane
  // (unproject_on_cut_plane, :3694) and hands over that world hit. Convert
  // it back to the pin's mesh-local frame through the shared S4 volume chain
  // (the same chain the marker rebuild lifts the stored pins with).
  if (!projectService_ || pickedSourceIndex < 0 || !m_advCutConnectors)
    return false;

  const Slic3r::Transform3d worldTransform =
      volumeChainFor(loadVolumeChainSource(projectService_), pickedSourceIndex, 0);
  const Slic3r::Vec3d meshLocal =
      worldTransform.inverse()
      * Slic3r::Vec3d(double(worldPlaneHit.x()), double(worldPlaneHit.y()),
                      double(worldPlaneHit.z()));

  // Pin dimensions (upstream add_connector dimensioning): radius = size / 2
  // (the size slider is a diameter), height = the Depth slider value in mm
  // (GLGizmoCut.cpp:3891-3894 stores the slider value directly).
  const float pinRadius = m_connectorSize * 0.5f;
  const float pinHeight = m_connectorDepth;
  const bool ok = projectService_->addCutConnector(
      pickedSourceIndex,
      double(meshLocal.x()), double(meshLocal.y()), double(meshLocal.z()),
      pinRadius, pinHeight,
      int(m_connectorType), int(m_connectorStyle), int(m_connectorShape),
      m_cutAxis);
  if (!ok) {
    statusText_ = projectService_->lastError();
    emit stateChanged();
    return false;
  }
  // A fresh placement starts a new selection context (5.2 B4: placing on
  // empty plane space clears the pin selection).
  m_advancedCutSelectedConnectors.clear();
  rebuildAdvancedCutConnectorMarkers();
  // The placed-pin count and the mode-chip lock ride cutToolChanged (upstream
  // re-renders the connector state after add_connector, GLGizmoCut.cpp:3901).
  emit cutToolChanged();
  emit stateChanged();
  return true;
}

// ── 5.2 B5: non-manifold prompt + real ModelVolume::repair (D3) ──────────

// Tail of a successful cut (upstream GLGizmoCut.cpp:3639-3682 walks
// its_num_open_edges over EVERY result volume and shows the prompt once per
// cut): scan the new objects for open edges; a non-empty pending list emits
// cutNonManifoldDetected exactly once.
void EditorViewModel::raiseNonManifoldIfNeeded(int firstNewObjectIndex)
{
  m_pendingNonManifoldVolumes.clear();
  emit cutNonManifoldStateChanged();
  if (!projectService_ || firstNewObjectIndex < 0)
    return;
  QList<int> range;
  for (int i = firstNewObjectIndex; i < projectService_->modelCount(); ++i)
    range.append(i);
  m_pendingNonManifoldVolumes = projectService_->findOpenEdgeVolumes(range);
  if (m_pendingNonManifoldVolumes.isEmpty())
    return;
  emit cutNonManifoldStateChanged();
  emit cutNonManifoldDetected(int(m_pendingNonManifoldVolumes.size()));
}

bool EditorViewModel::repairPendingNonManifoldCutResults()
{
  if (m_pendingNonManifoldVolumes.isEmpty() || !projectService_)
    return false;
  // Same keep-painting preference the connector cut reads for KeepPaint.
  const bool keepPainting =
      QSettings(QStringLiteral("OWzx"), QStringLiteral("UI"))
          .value(QStringLiteral("keep_painting"), false).toBool();
  // Upstream repairs the cut results IN PLACE after the user confirms; one
  // undo step wraps the whole repair. The undo carrier is the per-object
  // ObjectSnapshotCommand (delete + restore-at-index from the OWZXOBJ blob)
  // -- the same carrier the in-place mesh replacements (unit conversion,
  // simplify) use, because the whole-scene SceneSnapshotCommand only
  // re-imports blobs for MISSING objects and would leave a repaired mesh
  // untouched on undo. One command per repaired OBJECT, pushed in ascending
  // index order so the macro's LIFO undo deletes the highest index first.
  QList<int> repairedObjects;
  for (const QPair<int, int> &pair : m_pendingNonManifoldVolumes) {
    if (!repairedObjects.contains(pair.first))
      repairedObjects.append(pair.first);
  }
  std::sort(repairedObjects.begin(), repairedObjects.end());
  if (m_undoManager)
    m_undoManager->beginMacro(tr("Repair non-manifold cut edges"));
  QList<ObjectSnapshotCommand *> commands;
  for (int objectIndex : repairedObjects)
    commands.append(m_undoManager
                        ? new ObjectSnapshotCommand(objectIndex,
                                                    tr("Repair non-manifold cut edges"),
                                                    projectService_)
                        : nullptr);
  QString error;
  const bool ok = projectService_->repairObjectVolumesWithCgal(
      m_pendingNonManifoldVolumes, keepPainting, &error);
  if (!ok) {
    // Volumes repaired before the failure keep their mesh (upstream); the
    // pending list stays so the user can retry or dismiss.
    for (ObjectSnapshotCommand *cmd : commands)
      delete cmd;
    if (m_undoManager)
      m_undoManager->endMacro();
    statusText_ = error;
    emit stateChanged();
    return false;
  }
  for (ObjectSnapshotCommand *cmd : commands) {
    if (cmd) {
      cmd->setAfterState();
      m_undoManager->push(cmd);
    }
  }
  if (m_undoManager)
    m_undoManager->endMacro();
  m_pendingNonManifoldVolumes.clear();
  emit cutNonManifoldStateChanged();
  rebuildObjectEntriesFromService();
  refreshMeshCacheAndFitHint();
  invalidateSliceResultsForCurrentPlate();
  statusText_ = tr("Non-manifold edges repaired");
  emit stateChanged();
  return true;
}

void EditorViewModel::dismissPendingNonManifoldCutResults()
{
  // Upstream NO branch: the geometry stays untouched, only the prompt goes
  // away (GLGizmoCut.cpp:3661-3664 breaks out of the repair loop).
  if (m_pendingNonManifoldVolumes.isEmpty())
    return;
  m_pendingNonManifoldVolumes.clear();
  emit cutNonManifoldStateChanged();
}
