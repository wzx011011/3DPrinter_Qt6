#pragma once

// ===========================================================================
// Phase 120 (PAINT-01): per-volume TriangleSelector owner + select_patch
// driver + get_facets reader. This is the Qt6 equivalent of upstream
// GLGizmoPainterBase::m_triangle_selectors (GLGizmoPainterBase.hpp:250), but
// pure C++ (no GL / wx / Qt widget dependency) so it is unit-testable.
//
// Upstream reference:
//   third_party/OrcaSlicer/src/libslic3r/TriangleSelector.hpp -- the
//   TriangleSelector class is PURE libslic3r (no GL/wx coupling) and is
//   already compiled into the project (CMakeLists.txt:457-458). It is REUSED
//   byte-for-byte. This class owns the Qt6 lifetime + wiring, NOT a
//   reimplementation of the selector or the cursor math.
//
//   TriangleSelector.hpp:299     ctor (const TriangleMesh&, edge_limit)
//   TriangleSelector.hpp:306-312 select_patch (facet_start, cursor, state,
//                                          trafo_no_translate, splitting)
//   TriangleSelector.hpp:114/123 cursor_factory (Sphere/Circle + HeightRange)
//   TriangleSelector.hpp:333     get_facets (EnforcerBlockerType) -> ITS
//   TriangleSelector.hpp:357/360 serialize / deserialize (TriangleSplittingData)
//   TriangleSelector.hpp:13-38   EnforcerBlockerType enum (None/Enforcer/
//                                Blocker + Extruder1..16 for MMU)
//
// REUSE, NOT REIMPLEMENT (TS-03):
//   This class wraps `Slic3r::TriangleSelector` directly. It does NOT
//   reimplement the adaptive subdivision, the cursor containment tests, or
//   the serialize/deserialize bitstream. The selector is constructed lazily
//   per (objectIndex, volumeIndex) from the Phase 120 TriangleMesh source
//   (ProjectService::volumeMeshTriangleMesh), cached, and invalidated on
//   model change. The TriangleMesh shared_ptr is held alongside the selector
//   so the reference TriangleSelector stores (TriangleSelector.hpp:477 m_mesh)
//   stays valid for the selector's whole lifetime (TS-01 ownership contract).
//
//   The cached instance is a PaintSelector (defined in the .cpp), a read-only
//   subclass that only exposes the protected m_vertices/m_triangles for the
//   gap-fragment reader (PAINT-GAPFILL-PORT). No behavior is overridden --
//   the same justification as upstream TriangleSelectorGUI, which subclasses
//   TriangleSelector to read leaf state for rendering
//   (GLGizmoPainterBase.cpp:1123-1157).
//
// THREE STRUCTURAL GAPS THIS CLASS BRIDGES (Phase 120 CONTEXT.md):
//   1. TriangleSelector ctor takes `const TriangleMesh&` -- the mesh source
//      here returns shared_ptr<const TriangleMesh> (aliasing shallow-share,
//      TS-01). The shared_ptr is stashed on the cache entry so the refcount
//      keeps the TriangleMesh alive.
//   2. select_patch needs mesh-local hit -- PaintEngine.paintAt takes the
//      meshLocalHit (Vec3f, from SceneRaycasterHit.meshLocalPosition, TS-02)
//      and feeds it to cursor_factory as the cursor center.
//   3. m_paintData was a flat placeholder -- PaintEngine is the real
//      per-volume owner (replaces the QList<ObjectPaintData> stub).
//
// UNIT-TESTABLE BOUNDARY (TS-08):
//   The cursor-construction + select_patch invocation is extracted as a free
//   helper (applyPaintToSelector) so a unit test can drive it with a
//   synthesized TriangleMesh + a known facet, WITHOUT a Model/renderer. The
//   ViewModelSmokeTests case exercises it directly.
//
// The whole class is #ifdef HAS_LIBSLIC3R -- the TriangleSelector /
// TriangleMesh / indexed_triangle_set types only exist when libslic3r is
// built (same guard as SceneRaycaster / MeasureEngine). A non-lib stub is
// provided so EditorViewModel can compile unconditionally.
// ===========================================================================

#include <array>
#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <utility>

#include <libslic3r/Point.hpp>  // Vec3f, Vec3d, Transform3d (via Point.hpp -> Eigen)
#include <libslic3r/TriangleSelector.hpp>
#include <libslic3r/TriangleMesh.hpp>  // TriangleMesh, indexed_triangle_set

namespace OWzx {

// Brush cursor shape. Mirrors TriangleSelector::CursorType
// (TriangleSelector.hpp:50-56). Phase 120 wires Sphere + Circle (the two
// SinglePointCursor brush shapes). Pointer + HeightRange are the PAINT-MMU-TOOLS
// additions: Pointer is the MMU triangle brush (a single-facet click routed
// through the bucket-fill channel, GLGizmoMmuSegmentation.cpp:594-595) and
// HeightRange is the MMU height-range brush (a world-Z band cursor,
// GLGizmoMmuSegmentation.cpp:667-668). Neither value reaches
// applyPaintToSelector -- the pick routing dispatches them to bucketFillAt /
// paintHeightRangeAt instead.
enum class PaintCursorType : int
{
  Circle = 0,      // TriangleSelector::CursorType::CIRCLE
  Sphere = 1,      // TriangleSelector::CursorType::SPHERE
  Pointer = 2,     // TriangleSelector::CursorType::POINTER (MMU tool)
  HeightRange = 3  // TriangleSelector::CursorType::HEIGHT_RANGE (MMU tool)
};

// PaintEngine -- per-volume TriangleSelector owner + select_patch driver.
//
// The TriangleMesh source is an injected callable (VolumeMeshFn) so this class
// has no hard dependency on ProjectService -- it just needs something that
// returns shared_ptr<const TriangleMesh> for (object, volume). In production
// this is ProjectService::volumeMeshTriangleMesh (Phase 120 TS-01). The
// callable is the SAME mesh the ModelVolume owns (aliasing shared_ptr), so the
// TriangleMesh outlives every selector that references it.
//
// CACHE (TS-03): one TriangleSelector per (objectIndex, volumeIndex), built
// lazily on the first paintAt() call and reconstructed ONLY when
// invalidate()/invalidateVolume()/clearObject() is called (the model change
// signal). No reconstruction happens on cursor move (pitfall 7 -- the
// TriangleSelector ctor indexes the mesh; rebuilding per-frame melts the
// framerate).
class PaintEngine
{
public:
  // Callable: (objectIndex, volumeIndex) -> shared_ptr<const TriangleMesh>
  // (nullptr if invalid / no mesh). The Phase 120 accessor
  // ProjectService::volumeMeshTriangleMesh returns exactly this type.
  using VolumeMeshFn =
      std::function<std::shared_ptr<const Slic3r::TriangleMesh>(int, int)>;

  explicit PaintEngine(VolumeMeshFn meshSource)
      : m_meshSource(std::move(meshSource))
  {}

  // Cannot be defaulted in the header: the cache holds unique_ptr to an
  // incomplete-in-other-TUs type when this header is included without
  // HAS_LIBSLIC3R. Defined out-of-line in the .cpp where the selector type
  // is complete.
  ~PaintEngine();

  // Lazily fetch-or-build the TriangleSelector for one volume. Returns a raw
  // pointer (non-owning) to the cached selector, or nullptr if the mesh source
  // has no mesh for that (object, volume) pair. The selector stays owned by
  // this engine; callers MUST NOT delete it.
  Slic3r::TriangleSelector *ensureSelector(
      int objectIndex, int volumeIndex,
      const std::shared_ptr<const Slic3r::TriangleMesh> &meshSharedPtr);

  // Convenience overload: pulls the mesh from the injected source then calls
  // the overload above. Used by paintAt + the ViewModel.
  Slic3r::TriangleSelector *ensureSelector(int objectIndex, int volumeIndex);

  // Drive select_patch on the (lazily-built) selector for (object, volume).
  //
  // facetIdx:    the ITS triangle index the ray hit (SceneRaycasterHit::
  //              facetIdx) -- select_patch's facet_start.
  // meshLocalHit: the mesh-local hit point (SceneRaycasterHit::
  //              meshLocalPosition, TS-02) -- the cursor center.
  // cursor:      brush shape (Circle/Sphere) + radius.
  // state:       EnforcerBlockerType (None/Enforcer/Blocker/ExtruderN).
  // trafo:       mesh->world transform WITHOUT translation (select_patch's
  //              trafo_no_translate, TriangleSelector.hpp:309). The caller
  //              strips translation upstream.
  // highlightByAngleDeg: Phase 240 (GIZ-02) overhang filter. Upstream
  //              GLGizmoPainterBase threads
  //              m_paint_on_overhangs_only ? m_highlight_by_angle_threshold_deg : 0.f
  //              into every select_patch call (GLGizmoPainterBase.cpp:800-805);
  //              a non-zero value restricts painting to facets whose slope
  //              exceeds the threshold.
  //
  // Returns true if the selector exists (or was built) AND select_patch ran.
  // Returns false if the mesh source had no mesh for the (object, volume).
  bool paintAt(int objectIndex, int volumeIndex, int facetIdx,
               const Slic3r::Vec3f &meshLocalHit,
               float brushRadius, PaintCursorType cursor,
               Slic3r::EnforcerBlockerType state,
               const Slic3r::Transform3d &trafo,
               const Slic3r::Vec3f &cameraPosMeshLocal,
               float highlightByAngleDeg = 0.f,
               const Slic3r::TriangleSelector::ClippingPlane &clippingPlane = {});

  // Phase 240 (GIZ-02): smart (seed) fill. Mirrors the upstream SMART_FILL
  // tool click path (GLGizmoPainterBase.cpp:773-781): seed_fill_select_
  // triangles grows a selection from the hit facet bounded by
  // seedFillAngle (the maximal angle between two facets painted by the same
  // color) + the optional overhang filter, then seed_fill_apply_on_
  // triangles commits the selected region with `state`.
  //
  // seedFillAngle:      region-growth angle threshold in degrees
  //                     (upstream m_smart_fill_angle).
  // highlightByAngleDeg: overhang filter angle in degrees, 0 = off
  //                     (upstream m_paint_on_overhangs_only ?
  //                     m_highlight_by_angle_threshold_deg : 0.f).
  bool smartFillAt(int objectIndex, int volumeIndex, int facetIdx,
                   const Slic3r::Vec3f &meshLocalHit,
                   float seedFillAngle, float highlightByAngleDeg,
                   Slic3r::EnforcerBlockerType state,
                   const Slic3r::Transform3d &trafo,
                   const Slic3r::TriangleSelector::ClippingPlane &clippingPlane = {});

  // PAINT-MMU-TOOLS: bucket (connected-region) fill. Mirrors the upstream
  // POINTER brush + BUCKET_FILL tool click path
  // (GLGizmoPainterBase.cpp:778-787, 1005-1024). Select and commit the
  // region under this hit, even when Qt did not send a hover first.
  //
  // seedFillAngle: maximal angle between neighbouring facets filled by the
  //                same click (upstream m_smart_fill_angle). A NEGATIVE value
  //                disables edge detection so the fill propagates through
  //                every same-state neighbour (upstream sets -1.f when the
  //                edge_detection checkbox is off and for the POINTER brush).
  // propagate:     true = BUCKET_FILL (flood across connected same-state
  //                facets), false = POINTER brush (only the hit facet is
  //                staged, upstream passes propagate=false).
  bool bucketFillAt(int objectIndex, int volumeIndex, int facetIdx,
                    const Slic3r::Vec3f &meshLocalHit,
                    float seedFillAngle, Slic3r::EnforcerBlockerType state,
                    const Slic3r::Transform3d &trafo, bool propagate,
                    const Slic3r::TriangleSelector::ClippingPlane &clippingPlane = {});

  // PAINT-MMU-TOOLS: height-range paint. Mirrors the upstream HEIGHT_RANGE
  // brush (GLGizmoPainterBase.cpp:703-733 + GLGizmoMmuSegmentation.cpp:
  // 667-668): the SinglePointCursor::cursor_factory overload taking a WORLD Z
  // anchor builds a TriangleSelector::HeightRange cursor; select_patch's
  // hr_cursor branch then scans ALL original facets for the band
  // [hitWorldZ, hitWorldZ + height] (TriangleSelector.cpp:259-269 sweeps
  // every original facet, so facetStart is carried for contract symmetry but
  // not consumed).
  //
  // hitWorldZ:         the WORLD Z of the ray hit (the band bottom anchor,
  //                    upstream z_bot_world, GLGizmoPainterBase.cpp:532).
  // height:            the band span in mm (upstream m_cursor_height,
  //                    0.1..8 step 0.2).
  // trafoWorld:        the FULL mesh->world transform (WITH translation) --
  //                    the HeightRange cursor transforms mesh points by it and
  //                    compares against the world Z band (upstream passes
  //                    trafo_matrix here, GLGizmoPainterBase.cpp:729).
  // trafoNoTranslate:  mesh->world without translation -- select_patch's
  //                    trafo_no_translate (normal transforms only).
  bool paintHeightRangeAt(int objectIndex, int volumeIndex, float hitWorldZ,
                          float height, Slic3r::EnforcerBlockerType state,
                          const Slic3r::Transform3d &trafoWorld,
                          const Slic3r::Transform3d &trafoNoTranslate,
                          const Slic3r::Vec3f &cameraPosMeshLocal,
                          int facetStart,
                          const Slic3r::TriangleSelector::ClippingPlane &clippingPlane = {});

  // Read the facets currently marked with `state` as an indexed_triangle_set.
  // Wraps TriangleSelector::get_facets (TriangleSelector.hpp:333). Returns a
  // shared_ptr so the caller can hand it to the overlay renderer (Phase 121)
  // without copying. Returns nullptr if no selector exists for the pair.
  std::shared_ptr<indexed_triangle_set>
  getFacets(int objectIndex, int volumeIndex,
            Slic3r::EnforcerBlockerType state);

  // PAINT-GAPFILL-PORT (gap-area tool): facets whose leaf area is below
  // gapAreaMm2 (upstream TrianglePatch::is_fragment,
  // GLGizmoPainterBase.cpp:1234-1236 -- `area < TriangleSelectorPatch::
  // gap_area`; slider range GapAreaMin=0 / GapAreaMax=5 / GapAreaStep=0.2,
  // GLGizmoPainterBase.hpp:117-119). Unlike get_facets (which merges leaves
  // per state and loses the sub-triangle identity), this reads the selector's
  // leaf triangles directly, so the gap-fill tool can preview the small
  // patches the upstream patch renderer brightens. Returns the compact ITS of
  // fragment leaves (vertex-compacted like get_facets), or nullptr when no
  // selector exists for the pair. A threshold <= 0 disables the view (empty
  // ITS), matching GapAreaMin.
  std::shared_ptr<indexed_triangle_set>
  getGapFragments(int objectIndex, int volumeIndex, float gapAreaMm2);

  // Does any facet carry `state`? Wraps TriangleSelector::has_facets
  // (TriangleSelector.hpp:329). Returns false if no selector exists.
  bool hasFacets(int objectIndex, int volumeIndex,
                 Slic3r::EnforcerBlockerType state) const;

  // Drop every cached selector. Call on model change (load / cut / boolean /
  // simplify / drill / orient / arrange / delete-object). The next paintAt()
  // lazily rebuilds only the volumes it touches.
  void invalidate();

  // Drop every cached selector for one object (all its volumes). Used on
  // gizmo-exit cleanup (clearPaintOnObject) so a re-enter rebuilds fresh.
  void clearObject(int objectIndex);

  // Drop the cache entry for a single volume (granular invalidation).
  void invalidateVolume(int objectIndex, int volumeIndex);

  // Serialize the per-volume paint state (TriangleSelector.hpp:357). Returns
  // nullopt if no selector exists for the pair. The wiring to 3MF save/load
  // is Phase 122/123; this just exposes the upstream API.
  std::optional<Slic3r::TriangleSelector::TriangleSplittingData>
  serialize(int objectIndex, int volumeIndex) const;

  // Deserialize into the (lazily-built) selector for (object, volume).
  // Wraps TriangleSelector::deserialize (TriangleSelector.hpp:360). Returns
  // false if the mesh source had no mesh for the pair (cannot build selector).
  bool deserialize(int objectIndex, int volumeIndex,
                   const Slic3r::TriangleSelector::TriangleSplittingData &data);

  // Number of currently-cached selectors (diagnostic / test hook).
  std::size_t cachedSelectorCount() const { return m_cache.size(); }

  // Read-only access to the cached selector for one volume, WITHOUT building.
  // Returns nullptr if no selector has been built for the (object, volume) pair
  // (e.g. nothing painted yet). Used by the Phase 122/123 write-back that feeds
  // ModelVolume::supported_facets / seam_facets / mmu_segmentation_facets
  // (FacetsAnnotation::set takes a const TriangleSelector&). The pointer stays
  // owned by this engine; callers MUST NOT delete it.
  const Slic3r::TriangleSelector *cachedSelectorForVolume(
      int objectIndex, int volumeIndex) const;

private:
  class PaintSelector;
  using Key = std::pair<int, int>;

  static bool facetStartInSelectorRange(const Slic3r::TriangleSelector &selector,
                                        int facetStart);

  static Key volumeKey(int objectIndex, int volumeIndex)
  {
    return std::make_pair(objectIndex, volumeIndex);
  }

  // One cache entry bundles the PaintSelector with the shared_ptr that
  // keeps its TriangleMesh reference alive. The shared_ptr MUST be held for
  // the selector's whole lifetime (TriangleSelector.hpp:477 stores a const
  // TriangleMesh& -- if the TriangleMesh is destroyed first, the reference
  // dangles). Storing unique_ptr<PaintSelector> avoids deleting the derived
  // type through Slic3r::TriangleSelector's non-virtual destructor.
  struct CacheEntry
  {
    CacheEntry();
    ~CacheEntry();
    CacheEntry(CacheEntry &&) noexcept;
    CacheEntry &operator=(CacheEntry &&) noexcept;

    std::shared_ptr<const Slic3r::TriangleMesh> mesh;  // keeps mesh alive
    std::unique_ptr<PaintSelector>              selector;
  };

  VolumeMeshFn m_meshSource;
  // std::map (not unordered_map) so we don't need a std::hash<std::pair>
  // specialization. Cache size is bounded by the touched-volume count.
  std::map<Key, CacheEntry> m_cache;
};

// applyPaintToSelector -- pure helper extracted for unit testing (TS-08).
//
// Builds a TriangleSelector::Cursor via cursor_factory (Sphere/Circle,
// TriangleSelector.hpp:114) from the brush params + trafo, then drives
// select_patch on the given selector. This is the entire "given a hit + facet
// + brush params -> the selector state change" step, isolated from the
// Model/renderer so a unit test can call it with a synthesized mesh.
//
// trafo is the mesh->world transform WITHOUT translation (select_patch's
// trafo_no_translate). The cursor center (meshLocalHit) + camera source are
// in mesh-local coords. triangle_splitting=true mirrors upstream painting
// (TriangleSelector.hpp:310-311 -- the brush subdivides triangles inside the
// cursor so the paint edge follows the brush outline).
void applyPaintToSelector(Slic3r::TriangleSelector &selector,
                          int facetIdx,
                          const Slic3r::Vec3f &meshLocalHit,
                          float brushRadius, PaintCursorType cursor,
                          Slic3r::EnforcerBlockerType state,
                          const Slic3r::Transform3d &trafo,
                          const Slic3r::Vec3f &cameraPosMeshLocal,
                          float highlightByAngleDeg = 0.f,
                          const Slic3r::TriangleSelector::ClippingPlane &clippingPlane = {});

// Phase 240 (GIZ-02): pure smart-fill helper extracted for unit testing
// (same TS-08 pattern as applyPaintToSelector). Drives the upstream
// seed_fill_select_triangles + seed_fill_apply_on_triangles pair exactly as
// PaintEngine::smartFillAt does in production. No Model / renderer needed.
void applySmartFillToSelector(Slic3r::TriangleSelector &selector,
                              int facetIdx,
                              const Slic3r::Vec3f &meshLocalHit,
                              float seedFillAngle, float highlightByAngleDeg,
                              Slic3r::EnforcerBlockerType state,
                              const Slic3r::Transform3d &trafo,
                              const Slic3r::TriangleSelector::ClippingPlane &clippingPlane = {});

// PAINT-MMU-TOOLS: pure bucket-fill helper extracted for unit testing
// (same TS-08 pattern). Drives the upstream seed_fill_apply_on_triangles +
// bucket_fill_select_triangles pair exactly as PaintEngine::bucketFillAt does
// in production. No Model / renderer needed.
void applyBucketFillToSelector(Slic3r::TriangleSelector &selector,
                               int facetIdx,
                               const Slic3r::Vec3f &meshLocalHit,
                               float seedFillAngle,
                               Slic3r::EnforcerBlockerType state,
                               const Slic3r::Transform3d &trafo,
                               bool propagate,
                               const Slic3r::TriangleSelector::ClippingPlane &clippingPlane = {});

// PAINT-MMU-TOOLS: pure height-range helper extracted for unit testing.
// Builds the TriangleSelector::HeightRange cursor via the world-Z
// cursor_factory overload and drives select_patch exactly as
// PaintEngine::paintHeightRangeAt does in production. trafoWorld carries the
// translation (the band is anchored in world Z); trafoNoTranslate feeds
// select_patch.
void applyHeightRangeToSelector(Slic3r::TriangleSelector &selector,
                                float hitWorldZ, float height,
                                Slic3r::EnforcerBlockerType state,
                                const Slic3r::Transform3d &trafoWorld,
                                const Slic3r::Transform3d &trafoNoTranslate,
                                const Slic3r::Vec3f &cameraPosMeshLocal,
                                int facetStart,
                                const Slic3r::TriangleSelector::ClippingPlane &clippingPlane = {});

// PAINT-ALT-WHEEL-CLIP: typed native cross-section (clipping) state shared by
// the fragment shaders, the hover/brush cursor and the actual paint/fill
// calls. This is the single source of truth for the section plane -- there is
// no second, parallel plane rule. It mirrors the upstream chain:
//   1. ObjectClipper::set_position_by_ratio (GLGizmosCommon.cpp:381-414):
//      center = active instance offset + plate shift, normal = -camera
//      forward, world offset = normal.dot(center) + radius
//      - ratio * 2 * radius (radius = active instance bounding-sphere radius).
//   2. is_mesh_point_clipped (GLGizmoPainterBase.cpp:533-541): a world point
//      is clipped when normal.dot(point) - offset > 0.
//   3. get_clipping_plane_in_volume_coordinates (GLGizmoPainterBase.cpp:
//      1249-1265): toVolumeLocal() carries the same world plane into a
//      volume's mesh-local frame via inverse/transpose.
// The world plane is expressed in the Qt GL scene frame (Y up), the same
// frame the renderer's vWorldPos and the instance transform channel use.
struct PaintClippingState
{
  bool active = false;
  double ratio = 0.0;
  Slic3r::Vec3d normalWorld{0.0, 0.0, 1.0};
  double offsetWorld = 0.0;
  Slic3r::Vec3d centerWorld{0.0, 0.0, 0.0};
  double boundingRadius = 0.0;

  // Upstream is_mesh_point_clipped in world/GL coordinates.
  bool clipsWorldPoint(const Slic3r::Vec3d &worldPoint) const
  {
    return active && (normalWorld.dot(worldPoint) - offsetWorld > 0.0);
  }

  // Upstream get_clipping_plane_in_volume_coordinates: the same world plane
  // expressed in one volume's mesh-local frame for TriangleSelector.
  Slic3r::TriangleSelector::ClippingPlane
  toVolumeLocal(const Slic3r::Transform3d &worldTransform) const;

  // GPU uniform {nx, ny, nz, -offset}: the shader discards when
  // dot(vec4(worldPos, 1), plane) > 0. {0,0,0,0} when inactive.
  std::array<float, 4> worldUniform() const;
};

// Build the typed clipping state from the cross-section ratio, the camera
// forward (world/GL frame) and the active instance bounding sphere
// (center + radius, both world/GL frame, plate shift already applied).
// ratio <= 0 (or a degenerate sphere) yields the inactive state, so callers
// keep the unclipped fast path.
PaintClippingState makePaintClippingState(
    double ratio, const Slic3r::Vec3d &cameraForwardWorld,
    const Slic3r::Vec3d &instanceCenterWorld, double instanceBoundingRadius);

// Convenience wrapper: build the state then carry it into the volume frame.
// Retained so the historical helper name/contract (and its unit tests) keep
// working; production call sites share the typed state instead.
Slic3r::TriangleSelector::ClippingPlane buildPaintClippingPlane(
    double ratio, const Slic3r::Vec3d &cameraForwardWorld,
    const Slic3r::Vec3d &objectCenterWorld, double boundingRadius,
    const Slic3r::Transform3d &worldTransform);

// Compute upstream slope.normal_z threshold (-cos(rad(angleDeg))) for overhang
// shading (GLGizmoFdmSupports.cpp:445 + GLCanvas3D.hpp:581).
float computeOverhangNormalYThreshold(float overhangAngleDeg);

} // namespace OWzx
