#pragma once

// 5.2 batch B6: Cut by contour -- the split/part classification service.
//
// Upstream anchor: GLGizmoCut.hpp:180-217 (class PartSelection) +
// GLGizmoCut.cpp:2068-2327 (ctor / render / is_one_object / get_cut_parts /
// toggle_selection / turn_over_selection). The upstream class is welded to
// the wx GUI (GLModel rendering, Camera, ObjectClipper); this port keeps the
// behavior contract and replaces the GUI plumbing with pure libslic3r:
//   - The upstream ctor runs Cut::perform_with_plane() with the default
//     KeepUpper|KeepLower|KeepAsParts attributes, keeps the merged result as
//     a temporary ModelObject and splits every splittable volume, so each
//     connected component above/below the plane becomes one part
//     (GLGizmoCut.cpp:2082-2093).
//   - Above/below classification walks the part vertices and takes the first
//     vertex whose signed distance from the cut plane exceeds EPSILON
//     (:2102-2112). The port evaluates the signed distance in the exact
//     world frame (see partWorldOffset) instead of the upstream's
//     per-volume inverse composition, which mixes frames for rotated
//     instances; for the identity-instance case both reduce to the same
//     value.
//   - The contour-to-parts map is built by raycasting +/- the plane normal
//     from one interior point per section contour (:2119-2149). The upstream
//     contour points come from ObjectClipper::point_per_contour; the port
//     slices the whole object at the cut plane with libslic3r's slice_mesh
//     and derives one interior point per polygon.
//   - toggle_selection raycasts every part and flips the nearest hit, then
//     recomputes the ignored contours (:2284-2321). The port takes an
//     explicit world-space ray (the viewport unprojects the click) and keeps
//     the AABBMesh::query_ray_hit math of the upstream MeshRaycaster.
// Zero wxWidgets / zero GL / zero Qt: only libslic3r headers.

#include <libslic3r/AABBMesh.hpp>
#include <libslic3r/CutUtils.hpp>
#include <libslic3r/Model.hpp>
#include <libslic3r/Point.hpp>

#include <cstddef>
#include <memory>
#include <utility>
#include <vector>

namespace OWzx
{

class CutContourSelection
{
public:
  CutContourSelection() = default;
  ~CutContourSelection();
  CutContourSelection(const CutContourSelection &) = delete;
  CutContourSelection &operator=(const CutContourSelection &) = delete;

  // Build the part classification for `srcObject` cut by the plane encoded
  // in `cutMatrix` (the same translation(centerRel + position) * rotation
  // matrix MeshEditService::buildCutPlaneFrame produces, GLGizmoCut.cpp
  // get_cut_matrix). The plane center and normal are derived from the
  // matrix and the object's instance offset, so the classification can never
  // drift from the matrix the eventual cut consumes. Returns false (and
  // resets) for an invalid object / instance / empty volumes.
  bool build(const Slic3r::ModelObject *srcObject, int instanceIdx,
             const Slic3r::Transform3d &cutMatrix);
  void reset();

  bool valid() const { return m_valid; }
  int partCount() const { return int(m_parts.size()); }
  bool isPartSelected(int partIdx) const;
  // Flips a part's selected flag (upstream toggle_selection's flip on the
  // nearest hit) and recomputes the ignored contours. Returns whether the
  // state changed (false for an out-of-range index).
  bool togglePartSelection(int partIdx);

  // Upstream PartSelection::turn_over_selection (GLGizmoCut.cpp:2352-2356),
  // the flip_cut_plane tail: every selected flag turns over (the plane
  // geometry is invariant under the local half-turn, so the parts survive)
  // and the ignored contours recompute. No-op while invalid.
  void turnOverSelection();

  // Ray-pick against the part meshes (upstream toggle_selection picks the
  // nearest hit across all part raycasters, :2293-2304). The ray is in
  // WORLD (bed, z-up) coordinates; returns the hit part index or -1.
  int pickPartByRay(const Slic3r::Vec3d &rayOrigin,
                    const Slic3r::Vec3d &rayDir) const;

  // Upstream is_one_object (:2259-2271): fewer than two parts, or every
  // non-modifier part shares the first part's selected state -- i.e. the
  // toggles merged everything onto one side so no split can happen.
  bool isOneObject() const;

  // Upstream get_cut_parts (:2273-2281): the flags Cut::perform_by_contour
  // consumes for the volume distribution.
  std::vector<Slic3r::Cut::Part> cutParts() const;

  // The temporary KeepAsParts split object (upstream model_object); its
  // volumes line up 1:1 with the part indices. The Cut engine clones it in
  // its constructor, so the pointer only needs to stay valid for the
  // cutObjectByContour call.
  Slic3r::ModelObject *modelObject()
  {
    return (m_valid && !m_model.objects.empty()) ? m_model.objects.front()
                                                 : nullptr;
  }
  const Slic3r::ModelObject *modelObject() const
  {
    return (m_valid && !m_model.objects.empty()) ? m_model.objects.front()
                                                 : nullptr;
  }
  int instanceIndex() const { return m_instanceIdx; }

  bool isModifierPart(int partIdx) const;
  // Number of parts currently flagged selected (above the plane by default).
  int selectedPartCount() const;
  // Per-part triangle soup in WORLD (bed) coordinates: world =
  // worldOffset(part) + v. Appends 3 vertices per triangle.
  void appendPartTriangles(int partIdx,
                           std::vector<Slic3r::Vec3f> &out) const;

  // Contours whose parts on both sides share a selected state (upstream
  // m_ignored_contours, recomputed on every toggle): the joined regions the
  // split will NOT separate. Empty while valid with default selection.
  const std::vector<std::size_t> &ignoredContours() const
  {
    return m_ignoredContours;
  }
  // One interior point per section contour, world coordinates (the
  // ObjectClipper::point_per_contour equivalent the upstream ctor consumes).
  const std::vector<Slic3r::Vec3d> &contourPoints() const
  {
    return m_contourPoints;
  }

private:
  struct PartEntry
  {
    bool selected = true;
    bool is_modifier = false;
    // Pure-translation lift: world = worldOffset + v. The cut engine bakes
    // the instance linear part into the mesh (CutUtils.cpp:90) and the
    // split() centering lands in the volume offset (Model.cpp:3079-3081),
    // so world assembly is exactly instance offset + volume offset.
    Slic3r::Vec3d worldOffset = Slic3r::Vec3d::Zero();
    std::shared_ptr<const indexed_triangle_set> mesh;
    std::unique_ptr<Slic3r::AABBMesh> emesh;
  };

  void buildContourMap(const Slic3r::Vec3d &center, const Slic3r::Vec3d &normal);
  void recomputeIgnoredContours();

  Slic3r::Model m_model; // owns the temporary KeepAsParts split object
  int m_instanceIdx = 0;
  bool m_valid = false;
  std::vector<PartEntry> m_parts;
  // For each contour: parts above and parts below the plane whose interior
  // contains the contour point (upstream m_contour_to_parts).
  std::vector<std::pair<std::vector<std::size_t>, std::vector<std::size_t>>>
      m_contourToParts;
  std::vector<std::size_t> m_ignoredContours;
  std::vector<Slic3r::Vec3d> m_contourPoints;
};

} // namespace OWzx
