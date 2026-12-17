// EditorCutContourActions.cpp -- 5.2 batch B6 dedicated slice.
//
// PHASE-E-SIZE: EditorMeshTools.cpp / EditorTransformGizmo.cpp /
// EditorCutConnectorActions.cpp all sit near the 2000-line PHASE-E-SIZE
// guard, so the Cut-by-contour view-model behavior lives in its own TU
// (mirroring the B4/B5 connector slice split).
//
// Ported behavior (upstream GLGizmoCut3D m_part_selection + the contour
// branch of perform_cut):
//   - The part classification lives in the core CutContourSelection service
//     (the PartSelection port); the VM owns the instance, builds it lazily
//     through ProjectService::buildCutContourSelection and resets it on any
//     cut-plane-frame / mode / selection change (upstream
//     reset_cut_by_contours, GLGizmoCut.cpp:2588-2599).
//   - toggle entries flip a part's side flag (upstream toggle_selection);
//     the ray entry mirrors the :438-446 RightDown behavior and reports a
//     miss so the context menu keeps its legacy behavior.
//   - The overlay byte stream (packed [uint32 count][GizmoVertex...] like
//     the marker streams) carries the split parts in scene coordinates,
//     colored by side, so the viewport renders the selection feedback the
//     upstream gizmo draws with UPPER_PART_COLOR / LOWER_PART_COLOR.
#include "core/viewmodels/editor/EditorViewModelInternal.h"

#include "core/services/project/CutContourSelection.h"
#include "core/rendering/SceneTransforms.h"
#include "core/rendering/SceneRaycaster.h"

using namespace OWzx::EditorInternal;

// ── property reads ────────────────────────────────────────────────────────

// Upstream tracks m_was_contour_selected for the toggle feedback; "active"
// means a valid selection with at least one part flipped away from the
// default above/below classification.
bool EditorViewModel::cutContourActive() const
{
  return m_cutContourSelection && m_cutContourSelection->valid()
      && m_cutContourToggled;
}

bool EditorViewModel::cutContourIsOneObject() const
{
  return m_cutContourSelection && m_cutContourSelection->valid()
      && m_cutContourSelection->isOneObject();
}

int EditorViewModel::cutContourPartCount() const
{
  return (m_cutContourSelection && m_cutContourSelection->valid())
             ? m_cutContourSelection->partCount()
             : 0;
}

int EditorViewModel::cutContourSelectedCount() const
{
  return (m_cutContourSelection && m_cutContourSelection->valid())
             ? m_cutContourSelection->selectedPartCount()
             : 0;
}

QByteArray EditorViewModel::cutContourOverlayData() const
{
  return m_cutContourOverlayData;
}

bool EditorViewModel::cutContourPartSelected(int partIdx) const
{
  return m_cutContourSelection && m_cutContourSelection->valid()
      && m_cutContourSelection->isPartSelected(partIdx);
}

// ── selection lifecycle ───────────────────────────────────────────────────

void EditorViewModel::resetCutContourState()
{
  m_cutContourSelection.reset();
  m_cutContourToggled = false;
  m_cutContourOverlayData.clear();
  m_cutContourObjectIndex = -1;
  m_cutContourFrameAxis = -1;
  m_cutContourFramePosition = 0.0;
  m_cutContourFrameRotX = m_cutContourFrameRotY = m_cutContourFrameRotZ = 0.f;
  m_cutContourFrameFlipped = false;
}

void EditorViewModel::resetCutContourSelection()
{
  if (!m_cutContourSelection && !m_cutContourToggled
      && m_cutContourOverlayData.isEmpty())
    return;
  resetCutContourState();
  // The gates (canPerformCut / advCutConnectorsAvailable) and the panel
  // status line all ride cutToolChanged.
  emit cutToolChanged();
}

// The selection is keyed to (object, cut-plane frame): any drift between
// the stored signature and the live panel state rebuilds from scratch, so
// a stale classification can never feed the gates or the cut (upstream
// resets on every plane drag/rotate/mode change, GLGizmoCut.cpp:2546 and
// :2588-2599; the signature check is the structural equivalent that cannot
// miss a path).
bool EditorViewModel::cutContourStateCurrent(int obj, bool ignorePlaneFlip) const
{
  return m_cutContourSelection && m_cutContourSelection->valid()
      && m_cutContourObjectIndex == obj
      && m_cutContourFrameAxis == m_cutAxis
      && qFuzzyCompare(m_cutContourFramePosition, m_cutPosition)
      && qFuzzyCompare(m_cutContourFrameRotX, m_cutRotationX)
      && qFuzzyCompare(m_cutContourFrameRotY, m_cutRotationY)
      && qFuzzyCompare(m_cutContourFrameRotZ, m_cutRotationZ)
      && (ignorePlaneFlip || m_cutContourFrameFlipped == m_cutPlaneFlipped);
}

// Upstream process_contours planar branch (:2601-2627): build the
// classification through the service so the frame math is the exact one the
// cut consumes. An existing matching selection is kept.
bool EditorViewModel::ensureCutContourSelection()
{
  const int obj = primarySelectedSourceIndex(this);
  if (!projectService_ || obj < 0)
    return false;
  if (cutContourStateCurrent(obj))
    return true;
  m_cutContourSelection = std::make_unique<OWzx::CutContourSelection>();
  const bool ok = projectService_->buildCutContourSelection(
      obj, m_cutAxis, m_cutPosition,
      m_cutRotationX, m_cutRotationY, m_cutRotationZ,
      *m_cutContourSelection, m_cutPlaneFlipped);
  if (!ok) {
    resetCutContourState();
    return false;
  }
  m_cutContourObjectIndex = obj;
  m_cutContourFrameAxis = m_cutAxis;
  m_cutContourFramePosition = m_cutPosition;
  m_cutContourFrameRotX = m_cutRotationX;
  m_cutContourFrameRotY = m_cutRotationY;
  m_cutContourFrameRotZ = m_cutRotationZ;
  m_cutContourFrameFlipped = m_cutPlaneFlipped;
  return true;
}

bool EditorViewModel::toggleCutContourAtPart(int partIdx)
{
  if (!ensureCutContourSelection())
    return false;
  if (!m_cutContourSelection->togglePartSelection(partIdx))
    return false;
  m_cutContourToggled = true;
  rebuildCutContourOverlay();
  emit cutToolChanged();
  return true;
}

// Upstream toggle_selection (:2284-2321) raycast + flip of the nearest hit.
// The ray arrives in scene coordinates (the viewport's camera ray); the
// service parts are world-oriented, so the ray is mapped back through the
// AXES-ROT inverse before picking.
bool EditorViewModel::toggleCutContourByRay(QVector3D rayOriginScene,
                                            QVector3D rayDirScene,
                                            int objectIndex)
{
  const int obj = primarySelectedSourceIndex(this);
  // The cut gizmo acts on the selection only: a click on another object is
  // a miss for the contour parts (upstream raycasts the selection's parts).
  if (!projectService_ || obj < 0
      || (objectIndex >= 0 && objectIndex != obj))
    return false;
  if (!ensureCutContourSelection())
    return false;

  const Slic3r::Transform3d sceneToBed = OWzx::glToSlic3rAxes();
  const Slic3r::Vec3d origin =
      sceneToBed * Slic3r::Vec3d(double(rayOriginScene.x()),
                                 double(rayOriginScene.y()),
                                 double(rayOriginScene.z()));
  const Slic3r::Vec3d dir =
      sceneToBed.linear() * Slic3r::Vec3d(double(rayDirScene.x()),
                                          double(rayDirScene.y()),
                                          double(rayDirScene.z()));
  const int hit = m_cutContourSelection->pickPartByRay(origin, dir);
  if (hit < 0)
    return false; // miss: the caller keeps the context-menu behavior
  if (!m_cutContourSelection->togglePartSelection(hit))
    return false;
  m_cutContourToggled = true;
  rebuildCutContourOverlay();
  emit cutToolChanged();
  return true;
}

// Upstream PartSelection::render (:2177-2256) draws every part with
// UPPER_PART_COLOR / LOWER_PART_COLOR / translucent MODIFIER_COLOR. The
// port bakes one triangle soup per state into the shared marker wire
// format; the panel markers reuse the same two side colors.
void EditorViewModel::rebuildCutContourOverlay()
{
  m_cutContourOverlayData.clear();
  if (!m_cutContourSelection || !m_cutContourSelection->valid()) {
    emit cutToolChanged();
    return;
  }

  // The part meshes are world-oriented (translation-only lift), so the
  // AXES-ROT permutation alone maps them into the rendered scene frame.
  const QMatrix4x4 axes = OWzx::SceneTransforms::slic3rToGlAxes();
  constexpr float kUpper[4] = {0.00f, 0.71f, 0.85f, 0.45f}; // #00B4D8 panel marker
  constexpr float kLower[4] = {0.78f, 0.14f, 0.71f, 0.45f}; // #C724B4 panel marker
  constexpr float kModifier[4] = {0.55f, 0.55f, 0.55f, 0.22f};

  std::vector<Slic3r::Vec3f> tris;
  std::vector<GizmoVertex> verts;
  const int parts = m_cutContourSelection->partCount();
  for (int p = 0; p < parts; ++p) {
    tris.clear();
    m_cutContourSelection->appendPartTriangles(p, tris);
    const float *color = m_cutContourSelection->isModifierPart(p)
                             ? kModifier
                             : (m_cutContourSelection->isPartSelected(p) ? kUpper
                                                                         : kLower);
    verts.reserve(verts.size() + tris.size());
    for (const Slic3r::Vec3f &world : tris) {
      const QVector3D scene = axes.map(QVector3D(world.x(), world.y(), world.z()));
      verts.push_back({scene.x(), scene.y(), scene.z(),
                       color[0], color[1], color[2], color[3]});
    }
  }
  const uint32_t cnt = uint32_t(verts.size());
  const int bytes = 4 + int(verts.size()) * int(sizeof(GizmoVertex));
  m_cutContourOverlayData.resize(bytes);
  char *out = m_cutContourOverlayData.data();
  std::memcpy(out, &cnt, 4);
  if (!verts.empty())
    std::memcpy(out + 4, verts.data(), verts.size() * sizeof(GizmoVertex));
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
