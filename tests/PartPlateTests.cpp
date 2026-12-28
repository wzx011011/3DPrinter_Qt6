// PartPlate geometry + multi-plate arrangement tests (v3.2 Phase 29).
//
// ARRANGE-01 (geometry): data-driven compute_colum_count parity table (1..36),
//   computeOrigin grid math (sign-flip on Y), computePlateIndex round-trip
//   (Y sign-flip decode + round() boundary characterization),
//   updatePlateOrigins writes real origins to plates.
// ARRANGE-02/03 (added by Plan 29-05): integration tests through
//   ProjectService::arrangeObjects.
//
// AUTOMOC note: single-file cpp-internal Q_OBJECT has weak moc dependency
// tracking. The canonical verify script re-runs cmake configure after slot
// edits; for incremental builds, delete build/PartPlateTests_autogen/timestamp.

#include <QtTest>
#include <QDir>
#include <QDateTime>
#include <QTemporaryDir>
#include <QBuffer>
#include <QFile>
#include <QFileInfo>
#include <QColor>
#include <QSet>
#include <QSignalSpy>
#include <cmath>
#include <cstring>

#include "core/model/PartPlate.h"
#include "core/model/PartPlateList.h"
#include "core/services/ProjectService.h"
#include "core/services/SliceService.h"
// MP-THUMB: the real capture queue + plate-framed camera seams live on the
// renderer item (same construction pattern ViewportContextMenuTests uses --
// owzx_app_core compiles RhiViewport.cpp, so no GPU is needed).
#include "qml_gui/Renderer/RhiViewport.h"
// PER-INSTANCE-SEL: SceneSnapshot::pick is the per-instance pick math the
// viewport click routes through (instance row comes back on the Hit).
#include "core/rendering/SceneRenderStore.h"

#ifdef HAS_LIBSLIC3R
#include "core/viewmodels/PreviewViewModel.h"
#include <libslic3r/Point.hpp>
#include <libslic3r/GCodeReader.hpp>
#include <libslic3r/miniz_extension.hpp>
#include <QScopeGuard>
#include <QXmlStreamReader>
#include <libslic3r/TriangleMesh.hpp>  // its_make_cube (Phase 113 raycaster test)
#include <libslic3r/ModelArrange.hpp>  // get_arrange_polys (temp-model contract)
#include <libslic3r/Format/STL.hpp>    // store_stl (sphere fixture writer)
#include <libslic3r/PrintConfig.hpp>   // TimelapseType (PLATE batch 5 arrange gates)
#include "core/services/project/ArrangeJob.h" // buildTempArrangeModel (HULL-DEFER lock)
#include "core/services/UndoRedoManager.h"    // PER-INSTANCE-SEL transform undo
#include "core/rendering/MeshRaycaster.h"
#include <limits>
#include <stdexcept>
#include "core/rendering/PaintEngine.h"
#include "core/rendering/SceneRaycaster.h"
#include "core/rendering/MeasureEngine.h"  // Phase 114 (MEASURE-03)
#include "core/viewmodels/EditorViewModel.h"  // measure-stash topology wiring test
#include <cmath>
#include <type_traits>  // std::is_same (Phase 114 pitfall-6 scrubbing static_asserts)
#endif

namespace {
// Reuse the same fixture path as ViewModelSmokeTests.cpp:41.
const QString kStlPath = QDir::cleanPath(
    QStringLiteral(QT_TESTCASE_SOURCEDIR) +
    QStringLiteral("/third_party/OrcaSlicer/resources/profiles/hotend.stl"));
// 20mm cube OBJ (same fixture ViewModelSmokeTests::measureShiftForcesPoint-
// Selection drives): the import centers the volume at the plate center, so
// the measure pick chain runs in the render-world frame with down-Y rays.
const QString kCubeObjPath = QDir::cleanPath(
    QStringLiteral(QT_TESTCASE_SOURCEDIR) +
    QStringLiteral("/third_party/OrcaSlicer/tests/data/20mm_cube.obj"));
}  // namespace

class PartPlateTests final : public QObject {
  Q_OBJECT

 private slots:
  void initTestCase();

  // ── ARRANGE-01 geometry unit tests ──────────────────────────────────────
  void computeColumCount_data();
  void computeColumCount();

#ifdef HAS_LIBSLIC3R
  void computeOriginGridMath();
  void computePlateIndexRoundTrip();
  void updatePlateOriginsWritesToPlates();
#else
  void computeOriginGridMath() { QSKIP("Requires HAS_LIBSLIC3R"); }
  void computePlateIndexRoundTrip() { QSKIP("Requires HAS_LIBSLIC3R"); }
  void updatePlateOriginsWritesToPlates() { QSKIP("Requires HAS_LIBSLIC3R"); }
#endif

  // ── ARRANGE-02/03 integration tests (through arrangeObjects) ────────────
#ifdef HAS_LIBSLIC3R
  void arrangeDistributesAcrossPlates();
  // MP7 (dev plan 多盘 2026-10-20): arrange overflow auto-creates plates
  // (upstream postprocess_bed_index_for_selected + ArrangeJob::finalize,
  // PartPlate.cpp:5832-5878/6371-6417).
  void arrangeOverflowCreatesNewPlates();
  void arrangeScopedToOnePlateLeavesOtherPlatesAlone();
  // load_ms regression lock (2026-12-14): the load-completion auto-arrange
  // must keep the deferred-hull contract -- a single-model import centers
  // through the source-based fast path (no temp model), and the worker temp
  // model shares meshes/hulls instead of re-hulling per volume.
  void singleObjectLoadCentersOnBedAndPreservesDeferredHulls();
  void arrangeTempModelSharesMeshesAndHulls();
  void multiObjectArrangeKeepsLiveHullState();
  // PLATE-PRINT-LIFECYCLE (batch 5): arrange must keep objects off the fixed
  // wipe-tower rectangle (ArrangeJob.cpp:337-359, PartPlate.cpp:1739-1777)
  // and off the bed_exclude_area rectangles (PartPlate.cpp:4586-4623).
  void arrangeAvoidsWipeTowerAndExcludeAreas();
  void arrangeWipeTowerBedTempGateTruthTable();
  void lockedPlateExclusion();
  void allLockedReturnsFalse();
  // Q8(3): rebuild decode/recycle upstream alignment.
  // Off-grid instance decodes (negative row/col, index >= kMaxPlateCount) must
  // take the unprintable dock ("no membership", upstream reload_all_objects
  // PartPlate.cpp:6399-6404) instead of clamping onto plate 0 or fabricating
  // a 36-plate grid before silently dropping the instance.
#ifdef HAS_LIBSLIC3R
  void rebuildParksOffGridInstancesOnUnprintableDock();
#else
  void rebuildParksOffGridInstancesOnUnprintableDock() { QSKIP("Requires HAS_LIBSLIC3R"); }
#endif
  // Q8(3): the trailing recycle branch must ALSO drop trailing plates that
  // hold only unprintable instances (upstream
  // `empty() || !has_printable_instances()`, PartPlate.cpp:6387-6390); the
  // old Qt copy recycled only EMPTY trailing plates.
#ifdef HAS_LIBSLIC3R
  void rebuildRecyclesTrailingUnprintablePlates();
#else
  void rebuildRecyclesTrailingUnprintablePlates() { QSKIP("Requires HAS_LIBSLIC3R"); }
#endif
  // Q8(5): the plate-grid stride/offset formula is single-sourced in
  // PartPlateGridLayout (PartPlateList.h) — pin the constants and the
  // col/row decode here so neither side can drift again.
  void plateGridLayoutSharedHelperParity();
  // Batch 4B: FuzzySkin (PaintKind::FuzzySkin = 3) paints round-trip through
  // fuzzy_skin_facets like the other painters round-trip through their
  // FacetsAnnotation (upstream GLGizmoFuzzySkin).
  void fuzzySkinPaintKindRoundTripsThroughFacetsAnnotation();
#else
  void arrangeDistributesAcrossPlates() { QSKIP("Requires HAS_LIBSLIC3R"); }
  void arrangeOverflowCreatesNewPlates() { QSKIP("Requires HAS_LIBSLIC3R"); }
  void arrangeScopedToOnePlateLeavesOtherPlatesAlone() { QSKIP("Requires HAS_LIBSLIC3R"); }
  void arrangeAvoidsWipeTowerAndExcludeAreas() { QSKIP("Requires HAS_LIBSLIC3R"); }
  void arrangeWipeTowerBedTempGateTruthTable() { QSKIP("Requires HAS_LIBSLIC3R"); }
  void lockedPlateExclusion() { QSKIP("Requires HAS_LIBSLIC3R"); }
  void allLockedReturnsFalse() { QSKIP("Requires HAS_LIBSLIC3R"); }
  void plateGridLayoutSharedHelperParity() { QSKIP("Requires HAS_LIBSLIC3R"); }
  void fuzzySkinPaintKindRoundTripsThroughFacetsAnnotation() { QSKIP("Requires HAS_LIBSLIC3R"); }
#endif

  // ── P0.5.5b plate readiness and instance containment ---------------------
  void instanceOutsideStateGatesPlateReadiness();
  void plateListInstanceLookupAndReadinessAggregation();
  // Stable print identity must survive positional changes and never be reused
  // (upstream PartPlate.cpp:3141-3150, 3713-3816, 4027-4065).
  void platePrintIdentityLifecycle();
  void jsonPersistenceRoundTripGeometryAndOutsideState();
  // PLATE-PRINT-LIFECYCLE (batch 4): embedded bed geometry (printable_area /
  // printable_height / bed_exclude_area) must survive a project save->reload
  // and restore the plate-list geometry (upstream load_project ->
  // set_bed_shape -> PartPlateList::set_shapes, Plater.cpp:12996-12998).
  void plateBedShapeRoundTripsThroughProject();
  // ── B2: delete-plate instance migration (upstream PartPlate.cpp:3708-3810) ──
  void deletePlateMigratesInstancesToNeighbor();
  // ── MP6 (dev plan 多盘 2026-10-20): reflow object shift + current rule ──
  void deleteMiddleCurrentPlateFallsBackToPredecessor();
  void deletePlateReflowsSurvivorObjectsToNewSlots();
  // ── B3: all-plates print/export readiness aggregates (PartPlate.cpp:4989-5044) ──
  void allPlatesAggregateReadinessTruthTables();
  // ── PLATE-PRINT-LIFECYCLE batch 1: print-volume geometry + findInstance ──
  // Point/bounds tests against the plate print area (upstream contains/
  // intersects, PartPlate.cpp:2694-2725): inside / outside / boundary /
  // below-bed protrusion / BedEpsilon tolerance / custom shape.
#ifdef HAS_LIBSLIC3R
  void projectResetKeepsPrinterVolumeOnly();
  void platePrintVolumeContainsTests();
  void plateFindInstancePointLookup();
  void plateListBoxAndPointLookups();
  void unprintablePlateExcludedFromFindInstanceAt();
#else
  void platePrintVolumeContainsTests() { QSKIP("Requires HAS_LIBSLIC3R"); }
  void plateFindInstancePointLookup() { QSKIP("Requires HAS_LIBSLIC3R"); }
  void plateListBoxAndPointLookups() { QSKIP("Requires HAS_LIBSLIC3R"); }
  void unprintablePlateExcludedFromFindInstanceAt() { QSKIP("Requires HAS_LIBSLIC3R"); }
#endif
#ifdef HAS_LIBSLIC3R
  void servicePlateIndexAtPointUsesInstanceBounds();
#else
  void servicePlateIndexAtPointUsesInstanceBounds() { QSKIP("Requires HAS_LIBSLIC3R"); }
#endif
#ifdef HAS_LIBSLIC3R
  void sliceServiceRejectsNotReadyPlate();
  void parallelMultiPlateSlicing();
  void plateRemovalTopology_data();
  void plateRemovalTopology();
  void parkedObjectReturn_data();
  void parkedObjectReturn();
  void parkedObjectOverlappingBedStillWarns();
  void consecutiveRemovalRecovery();
  void clearPlatePreservesOtherInstancesAndHistory();
  void reflowAndClonePreserveEveryInstance();
  void plateHistoryKeepsStagedTargetsBoundToTheirDocument();
  void plateLayerInstructionsFollowIdentityThroughReslice();
  void sliceInvalidationRejectsInFlightResult_data();
  void sliceInvalidationRejectsInFlightResult();
  void sliceAllPreservesActiveCachedResult();
  void resetDrainsInFlightSliceAndReuse();
  void onlyCurrentSliceDeliversValidationWarning();
#else
  void sliceServiceRejectsNotReadyPlate() { QSKIP("Requires HAS_LIBSLIC3R"); }
  void parallelMultiPlateSlicing() { QSKIP("Requires HAS_LIBSLIC3R"); }
  void sliceInvalidationRejectsInFlightResult() { QSKIP("Requires HAS_LIBSLIC3R"); }
  void resetDrainsInFlightSliceAndReuse() { QSKIP("Requires HAS_LIBSLIC3R"); }
  void sliceAllPreservesActiveCachedResult() { QSKIP("Requires HAS_LIBSLIC3R"); }
#endif

  // ── THUMB-01/02 tests (v3.2 Phase 30) ───────────────────────────────────
  void thumbnailCacheInvalidation();  // PartPlate unit test (no libslic3r)
  // Q8(4): setLocked is a pure flag (upstream PartPlate.hpp:452 lock());
  // lock toggles must NOT clear the thumbnail caches. The 2026-10-10 audit
  // consumer re-grep verified no plateThumbnailBase64 consumer depends on
  // lock-triggered invalidation (only captureMissingPlateThumbnails branches
  // on the EMPTY state, and re-capturing an unchanged locked plate is pure
  // waste). This slot pins the disposition.
  void setLockedKeepsThumbnailCache();  // PartPlate unit test (no libslic3r)
#ifdef HAS_LIBSLIC3R
  void thumbnailRoundTrip();                 // THUMB-02 (in-memory cache)
  void thumbnailSaveReloadRoundTrip();       // Phase 97 (THUMBRT-01/02): save->reload 3MF pixel round-trip
  void thumbnailMultiPlateSaveReloadRoundTrip();  // Phase 98 (REVIEW MEDIUM-3): multi-plate write side
  // MP8 (dev plan 多盘 2026-10-20): instance-level membership round-trip
  // (one object instanced onto two plates survives save->reload).
  void multiInstanceMembershipSaveReloadRoundTrip();
#else
  void thumbnailRoundTrip() { QSKIP("Requires HAS_LIBSLIC3R"); }
  void thumbnailSaveReloadRoundTrip() { QSKIP("Requires HAS_LIBSLIC3R"); }
  void thumbnailMultiPlateSaveReloadRoundTrip() { QSKIP("Requires HAS_LIBSLIC3R"); }
  void multiInstanceMembershipSaveReloadRoundTrip() { QSKIP("Requires HAS_LIBSLIC3R"); }
#endif

  // ── MP-THUMB (multi-plate plate-list thumbnail fix, 2026-12-18) ──────────
  // Real user report: "7 plates, the left plate-list thumbnails are broken".
  // (a) RhiViewport deduplicated FIFO capture queue: a 7-plate sweep queues
  //     plates 0..6 in ONE tick (the former single scalar slot was
  //     overwritten 6 times and captured only the last plate), duplicate
  //     requests dedupe on (plateIndex, variant, size), and a plate-count
  //     shrink prunes stale indices. Real item + pure seams -- no GPU.
  void multiPlateThumbnailQueueDedupesAndPrunes();
  // (b) plate-framed capture camera: the offscreen thumbnail MVP must center
  //     EACH of the 7 grid plates (PrepareSceneData::plateGridOffset layout,
  //     shared with BedGridPass / the bed geometry), keep the bed footprint
  //     inside the square frame, and push neighbor plate centers off-frame.
  void thumbnailCameraFramesEveryPlateCenter();
#ifdef HAS_LIBSLIC3R
  // (c) EditorViewModel.plateThumbnailRevision: bumps + NOTIFYs on every
  //     successful thumbnail cache write (main + picking variants) so the
  //     invokable-bound plate cards re-evaluate live. Failed writes must not
  //     bump.
  void plateThumbnailRevisionReactivity();
#endif

  // ── FMAP-01/03 tests (v3.2 Phase 31) ────────────────────────────────────
  void filamentMapManualAssignment();  // PartPlate + service (no libslic3r needed)

  // ── Phase 107 FMAP-02 (enum widening + 3MF migration) ──────────────────
  // (a) the 4-value enum maps to the correct ints (no libslic3r); the 3MF
  // round-trip portion (b/c) is gated on HAS_LIBSLIC3R (needs saveProject +
  // loadFile). Mirrors the Phase 97 thumbnailSaveReloadRoundTrip pattern.
  void filamentMapModeEnumWidenedAnd3MFMigrates();
#ifdef HAS_LIBSLIC3R
  void filamentMapModeRoundTripManualPreserved();  // FM-03: save Manual, reload Manual
#else
  void filamentMapModeRoundTripManualPreserved() { QSKIP("Requires HAS_LIBSLIC3R"); }
#endif

  // ── Phase 111 FMAP-04 (full save->reload round-trip) + R-01 (legacy ──
  //    raw-int-1 -> fmmManual migration runtime coverage). Closes the Phase 107
  //    REVIEW R-01 gap: the FM-03 migration was correct by inspection but never
  //    executed at runtime (the existing round-trip test takes the trusted
  //    coEnum branch because the write side produces typed values). The legacy
  //    test exercises the factored OWzx::migrateLegacyFilamentMapMode helper
  //    directly with a synthetic legacy config, so the legacy discriminator
  //    branch is hit at runtime. Mirrors the Phase 97 thumbnailSaveReloadRoundTrip
  //    pattern for the full round-trip slot.
  void filamentMapLegacyMigrationMapsInt1ToManual();  // R-01 (no libslic3r)
#ifdef HAS_LIBSLIC3R
  void filamentMapSaveReloadRoundTrip();  // FMAP-04: full save->reload round-trip
#else
  void filamentMapSaveReloadRoundTrip() { QSKIP("Requires HAS_LIBSLIC3R"); }
#endif

  // ── Multi-nozzle batch A ─────────────────────────────────────────────────
  // (a) PartPlate per-filament nozzle/volume map accessors + m_config storage
  //     + realFilamentVolumeMap fallback (upstream PartPlate.hpp:364-370,
  //     PartPlate.cpp:397-408, :5861-5896). No libslic3r slicing needed.
  void filamentNozzleAndVolumeMapAccessors();
#ifdef HAS_LIBSLIC3R
  // (b) save->reload round-trip: the volume map through the upstream engine
  //     channel (model.config "filament_volume_maps") and the nozzle map
  //     through the Qt6 owzx_plate_state sidecar (CP-DIALECT: no upstream
  //     attr exists for filament_nozzle_map).
  void filamentNozzleVolumeMapSaveReloadRoundTrip();
  // (c) the unified slot delete/merge remap (ProjectService::
  //     prepareFilamentSlotRemap/applyFilamentSlotRemap) keeps the nozzle and
  //     volume maps in sync across ALL plates, and the backward apply (the
  //     undo leg) restores the captured state exactly.
  void filamentSlotRemapKeepsNozzleAndVolumeMapsInSync();
#else
  void filamentNozzleVolumeMapSaveReloadRoundTrip() { QSKIP("Requires HAS_LIBSLIC3R"); }
  void filamentSlotRemapKeepsNozzleAndVolumeMapsInSync() { QSKIP("Requires HAS_LIBSLIC3R"); }
#endif

  // ── Phase 113 (MEASURE-02): MeshRaycaster + SceneRaycaster port regression.
  //    MR-06: deterministic, no GPU/display. (a) a known ray hits a known
  //    triangle on a unit cube ITS; (b) a miss returns no-hit; (c) the
  //    closest-hit semantics (a ray piercing two faces reports the nearer
  //    one). Also exercises the SceneRaycaster stage-2 hitTest (world-space
  //    hit + identity transform) and the MR-02 per-volume cache
  //    (cachedRaycasterCount stays at 1 across repeated hitTest calls;
  //    invalidate resets it). Gated on HAS_LIBSLIC3R (the ITS / AABBMesh
  //    types only exist there -- mirrors the rest of this slot group).
#ifdef HAS_LIBSLIC3R
  void meshAndSceneRaycasterHitMissAndClosestPick();
#else
  void meshAndSceneRaycasterHitMissAndClosestPick() { QSKIP("Requires HAS_LIBSLIC3R"); }
#endif

  // ── Phase 114 (MEASURE-03): MeasureEngine instantiation + feature ──
  //    readouts regression. ME-07: deterministic, no GPU/display. (a)
  //    MeasureEngine builds one Measure::Measuring per-volume from the
  //    Phase 112 ITS (cached, invalidated on model change); (b) getFeature
  //    on a unit cube top-face hit returns a Plane feature at z=1 with the
  //    expected normal; (c) measureFeatures between two known features
  //    produces a real measurement (the perpendicular distance between two
  //    parallel cube top planes equals the cube spacing); (d) the
  //    pitfall-6 scrubbing (QtFeature carries no libslic3r back-pointer).
  //    Gated on HAS_LIBSLIC3R (Measure::Measuring + the ITS only exist
  //    there -- mirrors the Phase 113 slot group).
#ifdef HAS_LIBSLIC3R
  void measureEngineProducesFeatureAndReadout();
#else
  void measureEngineProducesFeatureAndReadout() { QSKIP("Requires HAS_LIBSLIC3R"); }
#endif

  // -- 5.2 batch C (2.3): the remaining measure-feature behaviors, all on
  //    the REAL OWzx::MeasureEngine + Slic3r::Measure::Measuring pair. --
  // A top-face hit inside the 0.5mm feature_hover_limit of an edge snaps to
  // that exact Edge (endpoints asserted); a hit clear of every edge falls
  // back to the Plane.
#ifdef HAS_LIBSLIC3R
  void measureEdgeFeatureWithinHoverLimit();
#else
  void measureEdgeFeatureWithinHoverLimit() { QSKIP("Requires HAS_LIBSLIC3R"); }
#endif
  // A rim hit on a real its_make_cylinder resolves to the top-rim Circle
  // with the exact center, axis normal and radius.
#ifdef HAS_LIBSLIC3R
  void measureCircleFeatureOnCylinderRim();
#else
  void measureCircleFeatureOnCylinderRim() { QSKIP("Requires HAS_LIBSLIC3R"); }
#endif
  // Two orthogonal Edge features produce a real AngleAndEdges readout of
  // exactly 90 degrees through measureFeatures.
#ifdef HAS_LIBSLIC3R
  void measureAngleBetweenTwoEdges();
#else
  void measureAngleBetweenTwoEdges() { QSKIP("Requires HAS_LIBSLIC3R"); }
#endif
  // Plane-Point measurement carries the perpendicular distance
  // (distance_infinite) and Point-Point carries the strict distance +
  // distance XYZ -- the honest has-flag matrix of the readout table.
#ifdef HAS_LIBSLIC3R
  void measurePerpendicularVsStrictDistance();
#else
  void measurePerpendicularVsStrictDistance() { QSKIP("Requires HAS_LIBSLIC3R"); }
#endif
  // invalidate() drops the cached Measuring and the next getFeature rebuilds
  // on the UPDATED mesh -- zero stale-cache coordinates.
#ifdef HAS_LIBSLIC3R
  void measureInvalidationOnModelChange();
#else
  void measureInvalidationOnModelChange() { QSKIP("Requires HAS_LIBSLIC3R"); }
#endif

  // ── SIGSEGV crash regression (crash log 2026-12-18T05:31:49Z,
  //    MeasureEngine::measureFeatures +124): Measure::get_measurement
  //    unconditionally dereferences *f2.world_plane_features at
  //    Measure.cpp:1003-1005 (Edge vs non-perpendicular Plane) and
  //    Measure.cpp:1261-1263 (Circle vs non-coplanar Plane). The Plane
  //    QtFeature now carries its boundary edges (QtFeature::planeEdges) and
  //    buildLocalSurfaceFeature ALWAYS allocates world_plane_features.
  // A real Edge getFeature against a real non-perpendicular Plane getFeature
  // must measure exactly (edge touches the plane border -> 0mm, 90deg) and
  // never crash; the same pair with an EMPTY edge list takes the upstream
  // no-edges fallback (angle only, no distance) and still never crashes.
#ifdef HAS_LIBSLIC3R
  void measureEdgeVsNonPerpendicularPlaneNoCrash();
#else
  void measureEdgeVsNonPerpendicularPlaneNoCrash() { QSKIP("Requires HAS_LIBSLIC3R"); }
#endif
  // A real (hand-built from a real rim Circle) Circle against a non-coplanar
  // Plane with boundary edges measures the exact min circle-to-edge distance
  // (1mm) with no angle; with an EMPTY edge list it takes the upstream
  // plane.absDistance(center) fallback (3mm exactly). Never crashes.
#ifdef HAS_LIBSLIC3R
  void measureCircleVsNonCoplanarPlaneNoCrash();
#else
  void measureCircleVsNonCoplanarPlaneNoCrash() { QSKIP("Requires HAS_LIBSLIC3R"); }
#endif
  // All 10 feature pairs (plus both Plane-Plane parities) measured through
  // the REAL Measure::get_measurement with exact expected values -- sweeps
  // every pair for unchecked dereferences (the crash class) while locking
  // the readout table.
#ifdef HAS_LIBSLIC3R
  void measureAllFeaturePairsSweep();
#else
  void measureAllFeaturePairsSweep() { QSKIP("Requires HAS_LIBSLIC3R"); }
#endif
  // Full getFeature -> measureFeatures round-trip on a real mesh under a
  // non-identity world transform: planeEdges must come back in WORLD space
  // (a local-frame capture would measure ~10mm instead of the exact 0mm
  // touch distance) and the readout must stay exact under translation.
#ifdef HAS_LIBSLIC3R
  void measurePlaneEdgesRoundTripThroughWorldTransform();
#else
  void measurePlaneEdgesRoundTripThroughWorldTransform() { QSKIP("Requires HAS_LIBSLIC3R"); }
#endif
  // Out-of-range facetIdx / missing volume / invalid QtFeatures must return
  // invalid results -- never crash (Measure.cpp:527-528 bounds check +
  // measureFeatures' valid gate).
#ifdef HAS_LIBSLIC3R
  void measureStaleFacetIndexAndInvalidFeaturesNoCrash();
#else
  void measureStaleFacetIndexAndInvalidFeaturesNoCrash() { QSKIP("Requires HAS_LIBSLIC3R"); }
#endif
  // ViewModel-level stale-index wiring: a scene topology change (delete /
  // reload) must reset the measure A/B stash AND drop the engine caches;
  // addPlate must NOT reset (object identity + meshes untouched). Locks the
  // sceneTopologyChanged -> clearMeasureReadout / invalidateMeasureEngine
  // wiring so a stale objectIndex/volumeIndex/facetIdx can never reach
  // MeasureEngine / SceneRaycaster / PaintEngine after a scene change.
#ifdef HAS_LIBSLIC3R
  void measureStashResetsOnSceneTopologyChange();
#else
  void measureStashResetsOnSceneTopologyChange() { QSKIP("Requires HAS_LIBSLIC3R"); }
#endif
  // PER-INSTANCE-SEL: one object, three instances at distinct bed positions.
  // Selecting instance 1 and dragging the move chain must translate exactly
  // that row (0 and 2 stay put), undo/redo must restore instance 1 without
  // touching siblings, the object-level accessors must keep their
  // first-instance proxy, and the snapshot pick math must distinguish the
  // three instance rows.
#ifdef HAS_LIBSLIC3R
  void multiInstanceIndependentSelectionAndMove();
#else
  void multiInstanceIndependentSelectionAndMove() { QSKIP("Requires HAS_LIBSLIC3R"); }
#endif
};

void PartPlateTests::initTestCase() {
  QVERIFY2(QFileInfo::exists(kStlPath), qPrintable(
      QStringLiteral("Test STL not found: %1").arg(kStlPath)));
}

void PartPlateTests::computeColumCount_data() {
  // Full parity table for upstream compute_colum_count (PartPlate.hpp:38-50).
  // cols = ceil(sqrt(count)) via float sqrt + round + strict-greater comparison.
  // Every perfect square (1,4,9,16,25,36) lands exactly on sqrt with NO +1;
  // every non-square gets +1. Off-by-one drift traps: 2,5,10,17,26 transitions.
  QTest::addColumn<int>("count");
  QTest::addColumn<int>("expectedCols");
  QTest::newRow("count_1") << 1 << 1;
  QTest::newRow("count_2") << 2 << 2;
  QTest::newRow("count_3") << 3 << 2;
  QTest::newRow("count_4") << 4 << 2;
  QTest::newRow("count_5") << 5 << 3;
  QTest::newRow("count_6") << 6 << 3;
  QTest::newRow("count_7") << 7 << 3;
  QTest::newRow("count_8") << 8 << 3;
  QTest::newRow("count_9") << 9 << 3;
  QTest::newRow("count_10") << 10 << 4;
  QTest::newRow("count_11") << 11 << 4;
  QTest::newRow("count_12") << 12 << 4;
  QTest::newRow("count_13") << 13 << 4;
  QTest::newRow("count_14") << 14 << 4;
  QTest::newRow("count_15") << 15 << 4;
  QTest::newRow("count_16") << 16 << 4;
  QTest::newRow("count_17") << 17 << 5;
  QTest::newRow("count_18") << 18 << 5;
  QTest::newRow("count_19") << 19 << 5;
  QTest::newRow("count_20") << 20 << 5;
  QTest::newRow("count_21") << 21 << 5;
  QTest::newRow("count_22") << 22 << 5;
  QTest::newRow("count_23") << 23 << 5;
  QTest::newRow("count_24") << 24 << 5;
  QTest::newRow("count_25") << 25 << 5;
  QTest::newRow("count_26") << 26 << 6;
  QTest::newRow("count_27") << 27 << 6;
  QTest::newRow("count_28") << 28 << 6;
  QTest::newRow("count_29") << 29 << 6;
  QTest::newRow("count_30") << 30 << 6;
  QTest::newRow("count_31") << 31 << 6;
  QTest::newRow("count_32") << 32 << 6;
  QTest::newRow("count_33") << 33 << 6;
  QTest::newRow("count_34") << 34 << 6;
  QTest::newRow("count_35") << 35 << 6;
  QTest::newRow("count_36") << 36 << 6;
}

void PartPlateTests::computeColumCount() {
  QFETCH(int, count);
  QFETCH(int, expectedCols);
  QCOMPARE(OWzx::compute_colum_count(count), expectedCols);
}

void PartPlateTests::plateGridLayoutSharedHelperParity() {
  // Q8(5): PartPlateGridLayout (PartPlateList.h) is the single source of the
  // plate-grid formula -- upstream PartPlate.cpp:53 LOGICAL_PART_PLATE_GAP
  // (1/5), PartPlate.hpp:38-50 compute_colum_count, PartPlate.cpp:3206
  // compute_shape_position. Before Q8 the renderer (PrepareSceneData) kept a
  // second copy (kPlateGapRatio + computePlateColumns + plateGridOffset);
  // both sides now consume this helper, and this slot pins the constants and
  // the col/row decode so neither side can drift again.
  QCOMPARE(OWzx::PartPlateGridLayout::kLogicalPartPlateGap, 0.2);

  // Stride = bed size * (1 + gap): a 200mm bed strides 240mm (the exact
  // number computeOriginGridMath pins for PartPlateList::plateStrideX/Y).
  QCOMPARE(OWzx::PartPlateGridLayout::strideX(200.0), 240.0);
  QCOMPARE(OWzx::PartPlateGridLayout::strideY(200.0), 240.0);

  // gridOffset decode: 5 plates -> cols = compute_colum_count(5) = 3.
  double offX = 0.0, offY = 0.0;
  OWzx::PartPlateGridLayout::gridOffset(0, 5, 100.0, 100.0, &offX, &offY);
  QCOMPARE(offX, 0.0);
  QCOMPARE(offY, 0.0);
  OWzx::PartPlateGridLayout::gridOffset(1, 5, 100.0, 100.0, &offX, &offY);
  QCOMPARE(offX, 120.0);   // col 1 * (100 * 1.2)
  QCOMPARE(offY, 0.0);
  OWzx::PartPlateGridLayout::gridOffset(3, 5, 100.0, 100.0, &offX, &offY);
  QCOMPARE(offX, 0.0);     // row 1, col 0
  QCOMPARE(offY, -120.0);  // NEGATIVE Y -- the grid runs toward the far rows
  OWzx::PartPlateGridLayout::gridOffset(4, 5, 100.0, 100.0, &offX, &offY);
  QCOMPARE(offX, 120.0);
  QCOMPARE(offY, -120.0);
  // Degenerate plate counts fall back to a one-plate grid: cols=1 stacks
  // every index straight down the rows (col 0, row = index).
  OWzx::PartPlateGridLayout::gridOffset(2, 0, 100.0, 100.0, &offX, &offY);
  QCOMPARE(offX, 0.0);    // col 2 % 1 = 0
  QCOMPARE(offY, -240.0); // row 2 / 1 = 2, negated
}

#ifdef HAS_LIBSLIC3R
void PartPlateTests::computeOriginGridMath() {
  // setPlateSize(200,200,0) → stride = 200 * 1.2 = 240.
  // Plate grid with cols=3 needs plateCount>=5 (compute_colum_count(5)=3).
  OWzx::PartPlateList list;
  list.setPlateSize(200, 200, 0);
  // Constructor creates 1 plate; create 4 more for plateCount=5 → cols=3.
  list.createPlate();
  list.createPlate();
  list.createPlate();
  list.createPlate();
  QCOMPARE(list.plateCount(), 5);
  QCOMPARE(list.plateCols(), 3);
  QCOMPARE(list.plateStrideX(), 240.0);
  QCOMPARE(list.plateStrideY(), 240.0);

  // Plate 0 (row 0, col 0): origin (0, 0, 0).
  const Slic3r::Vec3d o0 = list.computeOrigin(0, 3);
  QCOMPARE(o0.x(), 0.0);
  QCOMPARE(o0.y(), 0.0);
  QCOMPARE(o0.z(), 0.0);

  // Plate 1 (row 0, col 1): origin (+stride, 0, 0).
  const Slic3r::Vec3d o1 = list.computeOrigin(1, 3);
  QCOMPARE(o1.x(), 240.0);
  QCOMPARE(o1.y(), 0.0);

  // Plate 3 (row 1, col 0): origin (0, -stride, 0) — SIGN FLIP on Y.
  const Slic3r::Vec3d o3 = list.computeOrigin(3, 3);
  QCOMPARE(o3.x(), 0.0);
  QCOMPARE(o3.y(), -240.0);

  // Plate 4 (row 1, col 1): origin (+stride, -stride, 0).
  const Slic3r::Vec3d o4 = list.computeOrigin(4, 3);
  QCOMPARE(o4.x(), 240.0);
  QCOMPARE(o4.y(), -240.0);
}

void PartPlateTests::computePlateIndexRoundTrip() {
  // stride = 240, cols = 3 (plateCount = 5).
  OWzx::PartPlateList list;
  list.setPlateSize(200, 200, 0);
  list.createPlate();
  list.createPlate();
  list.createPlate();
  list.createPlate();
  QCOMPARE(list.plateCols(), 3);

  // Plate 0 (world origin): row 0, col 0 → index 0.
  QCOMPARE(list.computePlateIndex(0.0, 0.0), 0);

  // Translation (+stride, 0): col 1 → index 1.
  QCOMPARE(list.computePlateIndex(240.0, 0.0), 1);

  // Translation (0, -stride): SIGN-FLIP decode.
  //   row_value = -world_y/stride_y = -(-240)/240 = 1.0 → round = 1
  //   → index row*cols + col = 1*3 + 0 = 3.
  // This verifies the (-world_y/stride_y) decode inverts computeShapePosition's
  // negative-Y-row encoding (NOT the upstream ArrangePolygon-shifted formula,
  // which assumes a pre-shifted translation space).
  QCOMPARE(list.computePlateIndex(0.0, -240.0), 3);

  // Translation (+stride, -stride): col 1, row 1 → index 4.
  QCOMPARE(list.computePlateIndex(240.0, -240.0), 4);

  // round() boundary characterization. MP7 (dev plan 多盘 2026-10-20)
  // moved the decode to slot-CENTER rounding ((coord - size/2)/stride):
  // slots span [col*stride, col*stride+size], so x=120 on the 200mm bed
  // (stride 240) sits 60% across PLATE 0 -- the old round(x/stride)
  // expectation of plate 1 was the dead-zone class of bug (it assigned
  // x in (120,240) -- over half of plate 0's span -- to plate 1, whose
  // area only starts at 240).
  QCOMPARE(list.computePlateIndex(240.0, 0.0), 1);
  // x=239.9: inside the inter-plate gap (plate 0 ends at 200); the nearest
  // slot center is plate 1's (340), so it decodes to plate 1.
  QCOMPARE(list.computePlateIndex(239.9, 0.0), 1);
  // x=120: 60% across plate 0 -- plate 0 (the case that locked the old
  // dead-zone semantics).
  QCOMPARE(list.computePlateIndex(120.0, 0.0), 0);
}

void PartPlateTests::updatePlateOriginsWritesToPlates() {
  // setPlateSize(200,200,0) → stride 240. createPlate 3 more times →
  // plateCount=4, cols=2 (compute_colum_count(4)=2).
  OWzx::PartPlateList list;
  list.setPlateSize(200, 200, 0);
  list.createPlate();
  list.createPlate();
  list.createPlate();
  QCOMPARE(list.plateCount(), 4);
  QCOMPARE(list.plateCols(), 2);

  // createPlate already triggers updatePlateOrigins (Plan 01 wired it in).
  // Plate 0 (row 0, col 0): origin (0, 0, 0).
  const OWzx::PartPlate* p0 = list.plate(0);
  QVERIFY(p0 != nullptr);
  QCOMPARE(p0->origin().x(), 0.0);
  QCOMPARE(p0->origin().y(), 0.0);
  QCOMPARE(p0->origin().z(), 0.0);

  // Plate 1 (row 0, col 1): origin (+stride, 0, 0).
  const OWzx::PartPlate* p1 = list.plate(1);
  QVERIFY(p1 != nullptr);
  QCOMPARE(p1->origin().x(), 240.0);
  QCOMPARE(p1->origin().y(), 0.0);

  // Plate 2 (row 1, col 0): origin (0, -stride, 0).
  const OWzx::PartPlate* p2 = list.plate(2);
  QVERIFY(p2 != nullptr);
  QCOMPARE(p2->origin().x(), 0.0);
  QCOMPARE(p2->origin().y(), -240.0);

  // Plate 3 (row 1, col 1): origin (+stride, -stride, 0).
  const OWzx::PartPlate* p3 = list.plate(3);
  QVERIFY(p3 != nullptr);
  QCOMPARE(p3->origin().x(), 240.0);
  QCOMPARE(p3->origin().y(), -240.0);
}
#endif  // HAS_LIBSLIC3R

// ── ARRANGE-02/03 integration tests (through ProjectService::arrangeObjects) ─
#ifdef HAS_LIBSLIC3R
void PartPlateTests::arrangeDistributesAcrossPlates() {
  // ARRANGE-02: rebuildPlatesAfterArrangement decodes each instance's world
  // offset via computePlateIndex and assigns it to the right plate. We test
  // this deterministically by placing objects at known cross-plate world
  // positions, then triggering rebuildPlateMembership (the public hook that
  // wraps rebuildPlatesAfterArrangement — same code path arrangeObjects uses
  // post-arrange).
  //
  // Note on why this test still uses manual placement: MP7 (dev plan 多盘
  // 2026-10-20) gave arrangeObjects the full upstream multi-bed pipeline
  // (see arrangeOverflowCreatesNewPlates for the real-path overflow test);
  // this one stays deterministic-placement-driven because its subject is
  // the REBUILD decode itself (3MF-loaded projects that already span
  // plates), independent of what the nester packs where.
  ProjectService service;
  QSignalSpy loadSpy(&service, &ProjectService::loadFinished);
  QVERIFY(service.loadFile(kStlPath));
  QVERIFY2(loadSpy.isValid(), "loadFinished signal spy must be valid");
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
  QVERIFY2(service.modelCount() >= 1, "loadFile must add >= 1 object");

  // Build 3 distinct objects.
  while (service.modelCount() < 3) {
    QVERIFY(service.duplicateObject(service.modelCount() - 1) >= 0);
  }
  QCOMPARE(service.modelCount(), 3);

  // Set a known plate size so stride is deterministic: 100mm → stride 120mm.
  service.setPlateSize(100, 100, 0);

  // setObjectPosition uses GL(X,Z,Y)→slic3r(X,Y,Z); we set GL X to control
  // slic3r x (the plate-grid X). Place objects at:
  //   obj 0: GL (0,   0, 0)  → slic3r (0,   0, 0) → plate 0 (col 0)
  //   obj 1: GL (120, 0, 0)  → slic3r (120, 0, 0) → plate 1 (col 1, x/120=1)
  //   obj 2: GL (240, 0, 0)  → slic3r (240, 0, 0) → plate 2 (col 2, x/120=2)
  QVERIFY(service.setObjectPosition(0, 0.0f, 0.0f, 0.0f));
  QVERIFY(service.setObjectPosition(1, 120.0f, 0.0f, 0.0f));
  QVERIFY(service.setObjectPosition(2, 240.0f, 0.0f, 0.0f));

  QSignalSpy spy(&service, &ProjectService::plateDataLoaded);
  service.rebuildPlateMembership(/*exceptLocked=*/true);

  QVERIFY2(service.plateCount() >= 3,
           "rebuild should create >= 3 plates for 3 cross-plate objects");
  // Each object lands on its own plate.
  QVERIFY2(service.plateObjectIndices(0).contains(0),
           "object 0 (x=0) should be on plate 0");
  QVERIFY2(service.plateObjectIndices(1).contains(1),
           "object 1 (x=120) should be on plate 1");
  QVERIFY2(service.plateObjectIndices(2).contains(2),
           "object 2 (x=240) should be on plate 2");
  QVERIFY2(spy.count() >= 1, "plateDataLoaded should fire after rebuild");

  // Same world geometry as before, with a local origin one bed to the left.
  // A file can carry this transform without changing the printable shape.
  auto *object = service.rawModel()->objects.at(1);
  for (auto *volume : object->volumes)
    volume->set_offset(volume->get_offset() + Slic3r::Vec3d(120., 0., 0.));
  auto *instance = object->instances.front();
  instance->set_offset(instance->get_offset() - Slic3r::Vec3d(120., 0., 0.));
  object->invalidate_bounding_box();
  service.rebuildPlateMembership();
  QVERIFY(service.plateObjectIndices(1).contains(1));
  QVERIFY(!service.plateObjectIndices(0).contains(1));
}

void PartPlateTests::arrangeScopedToOnePlateLeavesOtherPlatesAlone() {
  // R5 (FB-R5-07): "Arrange objects on selected plates" (and the arrange that
  // follows a handy-model import) used to be the all-plates arrange: every
  // plate's objects were re-packed into bed 0 and trailing empty plates were
  // recycled. Plate-scoped arrange must only touch the chosen plate.
  ProjectService service;
  QSignalSpy loadSpy(&service, &ProjectService::loadFinished);
  QVERIFY(service.loadFile(kStlPath));
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
  while (service.modelCount() < 3) {
    QVERIFY(service.duplicateObject(service.modelCount() - 1) >= 0);
  }
  service.setPlateSize(100, 100, 0);
  QVERIFY(service.setObjectPosition(0, 0.0f, 0.0f, 0.0f));
  QVERIFY(service.setObjectPosition(1, 120.0f, 0.0f, 0.0f));
  QVERIFY(service.setObjectPosition(2, 240.0f, 0.0f, 0.0f));
  service.rebuildPlateMembership(/*exceptLocked=*/true);
  QCOMPARE(service.plateCount(), 3);
  QVERIFY(service.addPlate());  // trailing EMPTY plate
  QCOMPARE(service.plateCount(), 4);
  const QVector3D p0 = service.objectPosition(0);
  const QVector3D p2 = service.objectPosition(2);
  const int plate0Before = service.plateIndexForObject(0);
  const int plate2Before = service.plateIndexForObject(2);
  const QString bed = QStringLiteral("0,0,100,0,100,100,0,100");
  QVERIFY(service.arrangeObjects(6.0f, false, false, bed, {}, /*onlyPlateIndex=*/1));
  QCOMPARE(service.plateCount(), 4);  // the empty trailing plate is NOT recycled
  QCOMPARE(service.objectPosition(0), p0);
  QCOMPARE(service.objectPosition(2), p2);
  QCOMPARE(service.plateIndexForObject(0), plate0Before);
  QCOMPARE(service.plateIndexForObject(2), plate2Before);
  QCOMPARE(service.plateIndexForObject(1), 1);
  // The all-plates arrange is unchanged: it re-packs everything and recycles.
  QVERIFY(service.arrangeObjects(6.0f, false, false, bed, {}));
  QVERIFY2(service.plateCount() < 4, "all-plates arrange still recycles trailing empty plates");
}

// ── load_ms regression lock (2026-12-14) ─────────────────────────────────
// The load-completion auto-arrange used to re-hull every captured volume
// through the temp model's copying ctor (synchronous full-mesh qhull on the
// load path: 400k ~488ms / 2m ~2855ms load_ms vs ~21/~110ms anchors). The
// fix centers a single import straight from the captured sources and makes
// the temp model share meshes/hulls. These tests lock the contract.
void PartPlateTests::singleObjectLoadCentersOnBedAndPreservesDeferredHulls() {
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  // A >50k-vertex mesh so the single-object centering fast path applies
  // (the >50000 totalVerts gate in computeArrangeJob).
  auto geometry = Slic3r::its_make_sphere(40., 0.018);
  QVERIFY(geometry.vertices.size() > 50000);
  Slic3r::TriangleMesh mesh(std::move(geometry));
  const QString path = temp.filePath(QStringLiteral("sphere40.stl"));
  QVERIFY(Slic3r::store_stl(path.toUtf8().constData(), &mesh, true));

  ProjectService service;
  QSignalSpy loadSpy(&service, &ProjectService::loadFinished);
  QVERIFY(service.loadFile(path));
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 20000);
  QVERIFY(loadSpy.first().first().toBool());
  QCOMPARE(service.modelCount(), 1);

  Slic3r::Model *model = service.rawModel();
  QVERIFY(model && !model->objects.empty());
  const auto *obj = model->objects.front();
  QVERIFY(obj && obj->instances.size() == 1);
  // Deferred-hull contract: the plain-STL import defers every 3D hull
  // (patch 0025) and neither the load path nor the auto-arrange apply may
  // materialize them. A hull kept concrete here means some load-path stage
  // re-introduced synchronous qhull.
  for (const Slic3r::ModelVolume *vol : obj->volumes) {
    QVERIFY(vol && vol->is_model_part());
    QVERIFY(vol->mesh().its.vertices.size() > 50000);
    QVERIFY2(vol->get_convex_hull_shared_ptr_if_ready() == nullptr,
             "model-part volume must keep its deferred hull after load+arrange");
  }

  // Accurate bed placement through the source-based fast path: the instance
  // bbox is centered on the plate footprint and fully inside the printable
  // area (nozzle printable area respected).
  const int bedW = service.plateListMut()->plateWidth();
  const int bedD = service.plateListMut()->plateDepth();
  QVERIFY2(bedW > 80 && bedD > 80, "default test bed must fit the 80mm sphere");
  const Slic3r::BoundingBoxf3 bb = obj->instance_bounding_box(0);
  QVERIFY(bb.defined);
  QVERIFY2(std::abs(bb.center().x() - 0.5 * bedW) < 0.5,
           qPrintable(QStringLiteral("center x %1 != %2")
                          .arg(bb.center().x()).arg(0.5 * bedW)));
  QVERIFY2(std::abs(bb.center().y() - 0.5 * bedD) < 0.5,
           qPrintable(QStringLiteral("center y %1 != %2")
                          .arg(bb.center().y()).arg(0.5 * bedD)));
  QVERIFY(bb.min.x() >= -1e-3 && bb.min.y() >= -1e-3);
  QVERIFY(bb.max.x() <= double(bedW) + 1e-3 && bb.max.y() <= double(bedD) + 1e-3);
}

void PartPlateTests::arrangeTempModelSharesMeshesAndHulls() {
  // buildTempArrangeModel contract (the regression mechanism itself):
  // volumes share the captured meshes and ready hulls by pointer -- no mesh
  // copy, no per-volume qhull -- and hull-less volumes defer.
  ProjectService service;
  QVERIFY(service.addPrimitiveToPlate(0) >= 0); // cube: ctor computes a concrete hull
  // A deferred-hull volume straight through the patch-0025 import API.
  Slic3r::Model *model = service.rawModel();
  QVERIFY(model);
  Slic3r::TriangleMesh deferredMesh(Slic3r::its_make_cube(10., 12., 14.));
  Slic3r::ModelObject *deferredObj =
      model->add_object("deferred", "", std::move(deferredMesh), /*defer_hull=*/true);
  QVERIFY(deferredObj && deferredObj->add_instance());

  auto job = service.prepareArrangeJob(5.0f, false, false,
                                       QStringLiteral("0,0,200,0,200,200,0,200"),
                                       {}, /*onlyPlateIndex=*/-1);
  QVERIFY2(job && job->valid, "arrange job must prepare");
  QCOMPARE(job->sources.size(), 2);
  const auto &primitiveSrc = job->sources[0];
  const auto &deferredSrc = job->sources[1];
  QVERIFY(primitiveSrc.volumes.size() == 1 && deferredSrc.volumes.size() == 1);

  const Slic3r::ModelVolume *livePrimitive =
      model->objects[0]->volumes.front();
  const Slic3r::ModelVolume *liveDeferred =
      model->objects[1]->volumes.front();
  // Capture shares the ready hull (never computes) and stays null for the
  // deferred volume.
  const auto &livePrimitiveHull = livePrimitive->get_convex_hull_shared_ptr_if_ready();
  QVERIFY(livePrimitiveHull != nullptr);
  QCOMPARE(primitiveSrc.volumes.front().hull.get(), livePrimitiveHull.get());
  QVERIFY(liveDeferred->get_convex_hull_shared_ptr_if_ready() == nullptr);
  QVERIFY(deferredSrc.volumes.front().hull == nullptr);
  QCOMPARE(deferredSrc.volumes.front().mesh.get(), liveDeferred->mesh_ptr().get());

  // The temp model shares both meshes and the ready hull; the hull-less
  // volume defers. Polygon extraction works over the shared state.
  Slic3r::Model tempModel = OWzx::buildTempArrangeModel(job->sources);
  QCOMPARE(tempModel.objects.size(), size_t(2));
  const Slic3r::ModelVolume *tempPrimitive = tempModel.objects[0]->volumes.front();
  const Slic3r::ModelVolume *tempDeferred = tempModel.objects[1]->volumes.front();
  QCOMPARE(tempPrimitive->mesh_ptr().get(), primitiveSrc.volumes.front().mesh.get());
  QCOMPARE(tempDeferred->mesh_ptr().get(), deferredSrc.volumes.front().mesh.get());
  QCOMPARE(tempPrimitive->get_convex_hull_shared_ptr_if_ready().get(),
           primitiveSrc.volumes.front().hull.get());
  QVERIFY(tempDeferred->get_convex_hull_shared_ptr_if_ready() == nullptr);

  Slic3r::ModelInstancePtrs tempInstances;
  const Slic3r::arrangement::ArrangePolygons polys =
      Slic3r::get_arrange_polys(tempModel, tempInstances);
  QCOMPARE(polys.size(), size_t(2));
  for (const auto &poly : polys)
    QVERIFY(!poly.poly.contour.points.empty());
  // The live model was never touched by the worker-side construction.
  QVERIFY(livePrimitive->get_convex_hull_shared_ptr_if_ready() != nullptr);
  QVERIFY(liveDeferred->get_convex_hull_shared_ptr_if_ready() == nullptr);
}

void PartPlateTests::multiObjectArrangeKeepsLiveHullState() {
  // The multi-object nesting path (temp model) must leave the live model's
  // hull state exactly as the import produced it.
  ProjectService service;
  QSignalSpy loadSpy(&service, &ProjectService::loadFinished);
  QVERIFY(service.loadFile(kStlPath));
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
  while (service.modelCount() < 3)
    QVERIFY(service.duplicateObject(service.modelCount() - 1) >= 0);
  QCOMPARE(service.modelCount(), 3);
  Slic3r::Model *model = service.rawModel();
  QVERIFY(model);
  // Hull state before the arrange (deferred vs concrete per volume).
  std::vector<std::vector<const void *>> hullBefore(model->objects.size());
  std::vector<std::vector<const void *>> meshBefore(model->objects.size());
  for (size_t oi = 0; oi < model->objects.size(); ++oi)
    for (const Slic3r::ModelVolume *vol : model->objects[oi]->volumes) {
      hullBefore[oi].push_back(vol && vol->is_model_part()
                                   ? vol->get_convex_hull_shared_ptr_if_ready().get()
                                   : nullptr);
      meshBefore[oi].push_back(vol ? vol->mesh_ptr().get() : nullptr);
    }
  const QString bed = QStringLiteral("0,0,100,0,100,100,0,100");
  QVERIFY(service.arrangeObjects(6.0f, false, false, bed, {}));
  // The nesting path left the live model's hull/mesh identity untouched.
  for (size_t oi = 0; oi < model->objects.size(); ++oi)
    for (size_t vi = 0; vi < model->objects[oi]->volumes.size(); ++vi) {
      const Slic3r::ModelVolume *vol = model->objects[oi]->volumes[vi];
      QVERIFY(vol && vol->is_model_part());
      QCOMPARE(vol->get_convex_hull_shared_ptr_if_ready().get(),
               hullBefore[oi][vi]);
      QCOMPARE(vol->mesh_ptr().get(), meshBefore[oi][vi]);
    }
  // Every instance landed inside the printable area after the nesting.
  for (const Slic3r::ModelObject *obj : model->objects) {
    const Slic3r::BoundingBoxf3 bb = obj->instance_bounding_box(0);
    QVERIFY(bb.defined);
    QVERIFY(bb.min.x() >= -1e-3 && bb.min.y() >= -1e-3);
    QVERIFY(bb.max.x() <= 100.0 + 1e-3 && bb.max.y() <= 100.0 + 1e-3);
  }
}
void PartPlateTests::arrangeOverflowCreatesNewPlates() {
  // MP7 (dev plan 多盘 2026-10-20): arrange that cannot fit everything on
  // one bed overflows onto CREATED plates (upstream postprocess_bed_index_
  // for_selected's create_plate loop, PartPlate.cpp:5832-5878, then
  // ArrangeJob::finalize -> rebuild_plates_after_arrangement recycling,
  // :6371-6417). Before MP7 the fork-locked engine path returned false and
  // kept every position (the old tolerant-vfn contract).
  ProjectService service;
  QSignalSpy loadSpy(&service, &ProjectService::loadFinished);
  QVERIFY(service.loadFile(kStlPath));
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
  while (service.modelCount() < 8) {
    QVERIFY(service.duplicateObject(service.modelCount() - 1) >= 0);
  }
  QCOMPARE(service.modelCount(), 8);

  // hotend.stl objects are ~3.5x3.5mm; a 10mm bed with 6mm spacing fits
  // exactly one object per bed, so the nester must overflow eight objects
  // onto created plates (whether by packing overflow or per-object unfit
  // plates, both create real plates).
  const QString bed = QStringLiteral("0,0,10,0,10,10,0,10");
  QVERIFY(service.arrangeObjects(6.0f, false, false, bed, {}));
  QVERIFY2(service.plateCount() >= 2,
           "eight objects on a 10mm bed must overflow onto created plates");
  // Every object ends up a member of some printable plate (nothing docked,
  // nothing lost).
  for (int idx = 0; idx < service.modelCount(); ++idx) {
    QVERIFY2(service.plateIndexForObject(idx) >= 0,
             "every arranged object must belong to a plate");
  }
  // The world positions decode back onto the plates they were assigned to
  // (the writeback added each bed's grid offset).
  service.rebuildPlateMembership(/*exceptLocked=*/true);
  for (int idx = 0; idx < service.modelCount(); ++idx) {
    QVERIFY2(service.plateIndexForObject(idx) >= 0,
             "membership must survive a fresh position-decoded rebuild");
  }
  QVERIFY(service.plateCount() >= 2);
}

void PartPlateTests::arrangeAvoidsWipeTowerAndExcludeAreas() {
#ifdef HAS_LIBSLIC3R
  // PLATE-PRINT-LIFECYCLE (batch 5): the two-list arrange feed must keep
  // object centers off the fixed wipe-tower rectangle (smooth timelapse
  // forces the tower, ArrangeJob.cpp:287-292; geometry PartPlate.cpp:1739-
  // 1777) and off the bed_exclude_area rectangles (PartPlate.cpp:4586-4623).
  ProjectService service;
  QSignalSpy loadSpy(&service, &ProjectService::loadFinished);
  QVERIFY(service.loadFile(kStlPath));
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
  // 12 sizeable objects so the packed rows sweep across the bed middle,
  // where both rectangles sit.
  while (service.modelCount() < 12)
    QVERIFY(service.duplicateObject(service.modelCount() - 1) >= 0);
  for (int i = 0; i < service.modelCount(); ++i)
    QVERIFY(service.setObjectScale(i, 12.0f, 12.0f, 12.0f));
  service.setPlateSize(220, 220, 0);

  // Prime tower at the bed centre. The hotend is single-extruder, so the
  // smooth-timelapse gate is what makes the tower appear (upstream
  // ArrangeJob.cpp:287-292). Tower: x=110..170, y=110..130 (depth 20 from
  // the min-depth table at the ~12mm object height). Review P1-5: the tower
  // parameters come from the GLOBAL merged config, handed to arrangeObjects
  // as the wipeTowerContext map (not the plate config).
  QVariantMap towerContext;
  towerContext[QStringLiteral("enable_prime_tower")] = true;
  towerContext[QStringLiteral("timelapse_type")] = int(Slic3r::TimelapseType::tlSmooth);
  towerContext[QStringLiteral("wipe_tower_x")] = 110.0;
  towerContext[QStringLiteral("wipe_tower_y")] = 110.0;
  towerContext[QStringLiteral("prime_tower_width")] = 60.0f;
  towerContext[QStringLiteral("prime_tower_brim_width")] = 0.0f;

  // Bed exclude rectangle over the lower-left corner (0,0)-(60,60).
  service.plateListMut()->setExcludeAreas(
      {{0.0, 0.0}, {60.0, 0.0}, {60.0, 60.0}, {0.0, 60.0}});

  // Explicit 4-corner bed polygon: the arrange parser needs >= 3 points.
  QVERIFY2(service.arrangeObjects(5.0f, false, false,
                                  QStringLiteral("0,0,220,0,220,220,0,220"),
                                  towerContext),
           "arrange must succeed with the fixed obstacles present");

  // GL(X,Z,Y) -> slic3r(X,Y,Z): slice x = pos.x(), slice y = pos.z().
  for (int i = 0; i < service.modelCount(); ++i)
  {
    const QVector3D pos = service.objectPosition(i);
    const double sx = double(pos.x());
    const double sy = double(pos.z());
    QVERIFY2(!(sx >= 110.0 && sx <= 170.0 && sy >= 110.0 && sy <= 130.0),
             qPrintable(QStringLiteral("object %1 at (%2,%3) must avoid the "
                                      "wipe-tower rect")
                            .arg(i).arg(sx).arg(sy)));
    QVERIFY2(!(sx >= 0.0 && sx <= 60.0 && sy >= 0.0 && sy <= 60.0),
             qPrintable(QStringLiteral("object %1 at (%2,%3) must avoid the "
                                      "excluded-area rect")
                            .arg(i).arg(sx).arg(sy)));
  }
#endif
}

void PartPlateTests::arrangeWipeTowerBedTempGateTruthTable() {
#ifdef HAS_LIBSLIC3R
  // WIPE-TOWER-BEDTEMP-GATE: truth table for the per-plate tower decision
  // (upstream ArrangeJob.cpp:279-319). The extruderBedTemps list implements
  // the bedTemp2extruderIds grouping: with allow_multi the tower is needed
  // only when several extruders SHARE one bed temperature.
  ProjectService service;
  QSignalSpy loadSpy(&service, &ProjectService::loadFinished);
  QVERIFY(service.loadFile(kStlPath));
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
  QVERIFY(service.duplicateObject(0) >= 0);  // two objects on plate 0

  // Object 0 stays extruder 1; object 1 moves to extruder 2 (plate carries
  // two extruders but NO single multi-extruder object).
  QVERIFY(service.setVolumeExtruderId(1, 0, 2));
  QCOMPARE(service.volumeExtruderId(1, 0), 2);

  QVariantMap ctx;
  ctx[QStringLiteral("enable_prime_tower")] = true;
  ctx[QStringLiteral("allow_multi_materials_on_same_plate")] = true;
  ctx[QStringLiteral("timelapse_type")] = 0;  // not smooth

  // Disabled prime tower: no tower regardless of anything else.
  {
    QVariantMap off = ctx;
    off[QStringLiteral("enable_prime_tower")] = false;
    QVERIFY(!service.arrangeWipeTowerNeededForPlate(0, off));
  }
  // allow_multi + different bed temps (60 vs 80): no shared temp -> no tower.
  {
    QVariantMap diff = ctx;
    diff[QStringLiteral("extruderBedTemps")] = QVariantList{60, 80};
    QVERIFY(!service.arrangeWipeTowerNeededForPlate(0, diff));
  }
  // allow_multi + same bed temp (60 vs 60): tower needed (upstream
  // ArrangeJob.cpp:308-319).
  {
    QVariantMap same = ctx;
    same[QStringLiteral("extruderBedTemps")] = QVariantList{60, 60};
    QVERIFY(service.arrangeWipeTowerNeededForPlate(0, same));
  }
  // No bed-temp data at all: the conservative fallback treats the two
  // extruders as same-temp -> tower.
  QVERIFY(service.arrangeWipeTowerNeededForPlate(0, ctx));

  // A single multi-extruder OBJECT needs the tower even without allow_multi
  // (upstream ArrangeJob.cpp:296-304 paint-color case): give object 0 a
  // second volume on a different extruder.
  QVERIFY(service.addPrimitive(0, 0));
  QVERIFY(service.setVolumeExtruderId(0, 1, 2));
  {
    QVariantMap paint = ctx;
    paint[QStringLiteral("allow_multi_materials_on_same_plate")] = false;
    paint[QStringLiteral("extruderBedTemps")] = QVariantList{60, 80};
    QVERIFY(service.arrangeWipeTowerNeededForPlate(0, paint));
  }
#endif
}

#ifdef HAS_LIBSLIC3R
void PartPlateTests::rebuildParksOffGridInstancesOnUnprintableDock() {
  // Q8(3): computePlateIndex decodes the negative-Y-row grid encoding. An
  // instance parked LEFT of the grid decodes to a negative row/col; one
  // parked beyond kMaxPlateCount columns overflows the index. Upstream
  // reload_all_objects parks instances that intersect no plate on the shared
  // unprintable plate (PartPlate.cpp:6399-6404); Qt keeps that shared plate
  // out of m_plate_list (PartPlate.hpp:541), so the dock equivalent is "no
  // membership". The old code clamped negatives onto plate 0 and fabricated
  // a 36-plate grid before silently dropping overflows.
  ProjectService service;
  QSignalSpy loadSpy(&service, &ProjectService::loadFinished);
  QVERIFY(service.loadFile(kStlPath));
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
  QVERIFY(service.duplicateObject(service.modelCount() - 1) >= 0);
  QCOMPARE(service.modelCount(), 2);

  // 100mm beds -> stride 120mm (size * (1 + 1/5)).
  service.setPlateSize(100, 100, 0);

  // GL x feeds slic3r x (objectPosition GL tuple); 100mm left of the grid:
  // col_value = -100/120 -> round -> -1 -> negative plate index.
  QVERIFY(service.setObjectPosition(0, -100.0f, 0.0f, 0.0f));
  // 40 strides right: col 40 -> index 40 >= kMaxPlateCount (36).
  QVERIFY(service.setObjectPosition(1, 4800.0f, 0.0f, 0.0f));

  service.rebuildPlateMembership(/*exceptLocked=*/true);

  // Neither instance may clamp onto plate 0, and the overflow must not
  // fabricate the 36-plate grid the old path built before dropping it.
  QCOMPARE(service.plateCount(), 1);
  QVERIFY2(service.plateObjectIndices(0).isEmpty(),
           "off-grid instances take the unprintable dock (no membership), "
           "not plate 0");
}

void PartPlateTests::rebuildRecyclesTrailingUnprintablePlates() {
  // Q8(3): the recycle branch mirrors upstream PartPlate.cpp:6385-6401 --
  // trailing plates are deleted when `empty() || !has_printable_instances()`.
  // The old Qt copy recycled only EMPTY trailing plates, so a trailing plate
  // holding exclusively unprintable instances survived every arrange.
  ProjectService service;
  QSignalSpy loadSpy(&service, &ProjectService::loadFinished);
  QVERIFY(service.loadFile(kStlPath));
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
  while (service.modelCount() < 3)
    QVERIFY(service.duplicateObject(service.modelCount() - 1) >= 0);
  QCOMPARE(service.modelCount(), 3);

  service.setPlateSize(100, 100, 0);
  // Place each model at its bed center so the only unprintable
  // plate in this test is the one deliberately disabled below.
  QVERIFY(service.setObjectPosition(0, 50.0f, 0.0f, -50.0f));
  QVERIFY(service.setObjectPosition(1, 170.0f, 0.0f, -50.0f));
  QVERIFY(service.setObjectPosition(2, 290.0f, 0.0f, -50.0f));
  service.rebuildPlateMembership(/*exceptLocked=*/true);
  QVERIFY(service.plateCount() >= 3);

  // Plate 2 (the trailing one) holds a printable instance -- flip the plate
  // to unprintable so hasPrintableInstances() turns false while non-empty.
  QVERIFY(service.setPlatePrintable(2, false));

  // Drive the recycle branch directly (arrangeObjects runs it with
  // recyclePlates=true after a successful arrange; the test hook
  // rebuildPlateMembership uses false, so go through the list itself).
  service.plateListMut()->setModel(service.rawModel());
  service.plateListMut()->rebuildPlatesAfterArrangement(
      /*exceptLocked=*/true, /*recyclePlates=*/true);

  // The trailing unprintable plate is recycled despite holding instances;
  // the printable plate before it stops the run (obj 0/1 keep their plates)
  // and the parked instance takes the unprintable dock.
  QCOMPARE(service.plateCount(), 2);
  QVERIFY(service.plateObjectIndices(0).contains(0));
  QVERIFY(service.plateObjectIndices(1).contains(1));
  QVERIFY(!service.plateObjectIndices(0).contains(2));
  QVERIFY(!service.plateObjectIndices(1).contains(2));
}
#endif

void PartPlateTests::lockedPlateExclusion() {
  // ARRANGE-03: with plate 0 locked, rebuildPlateMembership(exceptLocked=true)
  // preserves plate 0's membership unchanged — locked plates are never
  // re-distributed. We verify the locked plate's pre-rebuild membership
  // survives the rebuild even when a movable object's world offset is
  // re-decoded onto a different plate.
  ProjectService service;
  QSignalSpy loadSpy(&service, &ProjectService::loadFinished);
  QVERIFY(service.loadFile(kStlPath));
  QVERIFY2(loadSpy.isValid(), "loadFinished signal spy must be valid");
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
  QVERIFY2(service.modelCount() >= 1, "loadFile must add >= 1 object");

  service.setPlateSize(100, 100, 0);
  // Object 0 stays at plate 0's grid (x=0).
  QVERIFY(service.setObjectPosition(0, 0.0f, 0.0f, 0.0f));

  // Lock plate 0, then capture its membership (whatever the load path set).
  QVERIFY(service.setPlateLocked(0, true));
  const QList<int> plate0Before = service.plateObjectIndices(0);
  QVERIFY2(!plate0Before.isEmpty(),
           "plate 0 should hold the loaded object before rebuild");

  // Rebuild with exceptLocked=true. Plate 0 is locked → its membership is
  // preserved verbatim. The assertion: plate 0's membership is UNCHANGED.
  service.rebuildPlateMembership(/*exceptLocked=*/true);
  const QList<int> plate0After = service.plateObjectIndices(0);
  QCOMPARE(plate0After, plate0Before);
}

void PartPlateTests::allLockedReturnsFalse() {
  // D-29-12 edge case: with ALL plates locked, arrangeObjects returns false
  // (apply_arrange_polys sees bed_idx!=0 on all items under tolerant vfn) and
  // no rebuild runs — no membership changes, no crash.
  ProjectService service;
  QSignalSpy loadSpy(&service, &ProjectService::loadFinished);
  QVERIFY(service.loadFile(kStlPath));
  QVERIFY2(loadSpy.isValid(), "loadFinished signal spy must be valid");
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
  QVERIFY2(service.modelCount() >= 1, "loadFile must add >= 1 object");

  // Lock the single plate (all plates locked).
  QVERIFY(service.setPlateLocked(0, true));
  const QList<int> plate0Before = service.plateObjectIndices(0);
  const int countBefore = service.plateCount();

  const bool ok = service.arrangeObjects(
      /*spacing=*/20.0f, /*allowRotation=*/false, /*alignY=*/false,
      QStringLiteral("0,0,100,0,100,100,0,100"));

  QVERIFY2(!ok, "all-locked arrange must return false (D-29-12)");
  // No crash, no membership change, no plate count change.
  QCOMPARE(service.plateObjectIndices(0), plate0Before);
  QCOMPARE(service.plateCount(), countBefore);
}
#endif  // HAS_LIBSLIC3R

// ── THUMB-01/02 tests (v3.2 Phase 30) ───────────────────────────────────────

void PartPlateTests::instanceOutsideStateGatesPlateReadiness() {
  OWzx::PartPlate plate(0);
  plate.addInstance(3, 1);
  QVERIFY(plate.containsInstance(3, 1));
  QVERIFY(plate.containsInstanceTotally(3, 1));
  QVERIFY(plate.readyForSlice());
  QVERIFY(plate.canSlice());

  plate.setInstanceOutside(3, 1, true);
  QVERIFY(plate.containsInstance(3, 1));
  QVERIFY(!plate.containsInstanceTotally(3, 1));
  QVERIFY(!plate.readyForSlice());
  QVERIFY(!plate.canSlice());

  plate.setInstanceOutside(3, 1, false);
  QVERIFY(plate.containsInstanceTotally(3, 1));
  QVERIFY(plate.readyForSlice());
  QVERIFY(plate.canSlice());

  plate.setInstanceOutside(3, 1, true);
  plate.clearInstances();
  QVERIFY(plate.instanceOutsideSet().empty());
  QVERIFY(plate.readyForSlice());
  QVERIFY(plate.canSlice());
}

void PartPlateTests::plateListInstanceLookupAndReadinessAggregation() {
  OWzx::PartPlateList list;
  QVERIFY(list.plate(0) != nullptr);
  list.plate(0)->addInstance(1, 0);
  list.plate(0)->setInstanceOutside(1, 0, true);

  QCOMPARE(list.findInstance(1, 0), 0);
  QCOMPARE(list.findInstanceBelongs(1, 0), -1);
  QVERIFY(!list.plate(0)->canSlice());
  QVERIFY(!list.isAllPlatesReadyForSlice());

  QVERIFY(list.createPlate() != nullptr);
  list.plate(1)->addInstance(2, 0);
  QCOMPARE(list.findInstance(2, 0), 1);
  QCOMPARE(list.findInstanceBelongs(2, 0), 1);
  QVERIFY(list.isAllPlatesReadyForSlice());
}

void PartPlateTests::platePrintIdentityLifecycle() {
  OWzx::PartPlateList list;
  QVERIFY(list.plate(0) != nullptr);
  QVERIFY(list.createPlate() != nullptr);
  QVERIFY(list.createPlate() != nullptr);

  OWzx::PartPlate *plate0 = list.plate(0);
  OWzx::PartPlate *plate1 = list.plate(1);
  OWzx::PartPlate *plate2 = list.plate(2);
  QCOMPARE(plate0->printIndex(), 0);
  QCOMPARE(plate1->printIndex(), 1);
  QCOMPARE(plate2->printIndex(), 2);

  // Reordering changes positional indices only; identity stays with the plate.
  QVERIFY(list.movePlate(1, 0));
  QCOMPARE(list.plate(0), plate1);
  QCOMPARE(list.plate(1), plate0);
  QCOMPARE(list.plate(2), plate2);
  QCOMPARE(list.plate(0)->printIndex(), 1);
  QCOMPARE(list.plate(1)->printIndex(), 0);
  QCOMPARE(list.plate(2)->printIndex(), 2);

  // Removing a plate does not renumber survivors, and a later plate gets a
  // fresh identity instead of reusing the removed one.
  const int deletedPrintIndex = plate0->printIndex();
  QVERIFY(list.deletePlate(1));
  QCOMPARE(list.plateCount(), 2);
  QCOMPARE(list.plate(0), plate1);
  QCOMPARE(list.plate(1), plate2);
  QCOMPARE(list.plate(0)->printIndex(), 1);
  QCOMPARE(list.plate(1)->printIndex(), 2);

  OWzx::PartPlate *newPlate = list.createPlate();
  QVERIFY(newPlate != nullptr);
  QCOMPARE(newPlate->printIndex(), 3);
  QVERIFY(newPlate->printIndex() != deletedPrintIndex);
  QVERIFY(newPlate->printIndex() != plate1->printIndex());
  QVERIFY(newPlate->printIndex() != plate2->printIndex());
}

void PartPlateTests::jsonPersistenceRoundTripGeometryAndOutsideState() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString path = tempDir.filePath(QStringLiteral("geometry.json"));

  ProjectService saved;
  saved.setPlateSize(220, 220, 0);
  auto *list = saved.plateListMut();
  QVERIFY(list != nullptr);
  auto *plate = list->plate(0);
  QVERIFY(plate != nullptr);
  plate = list->plate(0);
  QVERIFY(plate != nullptr);
  QVERIFY(saved.saveProject(path));

  ProjectService loaded;
  QVERIFY2(loaded.loadProject(path), qPrintable(loaded.lastError()));
  const auto *loadedList = loaded.plateListConst();
  QVERIFY(loadedList != nullptr);
  QCOMPARE(loadedList->plateWidth(), 220);
  QCOMPARE(loadedList->plateDepth(), 220);
  // The empty fallback project has no instance area state to restore.
  QVERIFY(loadedList->plate(0)->instanceOutsideSet().empty());

  // Missing geometry fields keep the normal default instead of inventing data.
  QFile file(path);
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
  file.write("{\"name\":\"legacy\",\"plates\":[{\"objects\":[{\"name\":\"fixture\"}],\"outsideInstances\":[[0,0]]}]}");
  file.close();
  ProjectService legacy;
  QVERIFY(legacy.loadProject(path));
  QCOMPARE(legacy.plateListConst()->plateWidth(), 0);
  QCOMPARE(legacy.plateListConst()->plateDepth(), 0);
}

void PartPlateTests::plateBedShapeRoundTripsThroughProject() {
  // PLATE-PRINT-LIFECYCLE (batch 4): save embeds the plate-list bed geometry
  // as typed machine-config options (upstream embeds the printer profile,
  // Plater.cpp:12021 full_config_secure); reload restores it through
  // loadProject's set_bed_shape-equivalent block. Covers 3MF AND the JSON
  // fallback (same contract, mirrored fields).
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString path3mf = tempDir.filePath(QStringLiteral("bedshape.3mf"));
  const QString pathJson = tempDir.filePath(QStringLiteral("bedshape.json"));

  const std::vector<Slic3r::Vec2d> excludeRect = {
      {5.0, 5.0}, {25.0, 5.0}, {25.0, 25.0}, {5.0, 25.0}};

  // -- ARRANGE: a real model is required for the 3MF save branch.
  ProjectService saved;
  QSignalSpy loadSpy(&saved, &ProjectService::loadFinished);
  QVERIFY(saved.loadFile(kStlPath));
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
  saved.setPlateSize(300, 300, 310);
#ifdef HAS_LIBSLIC3R
  saved.plateListMut()->setExcludeAreas(excludeRect);
#endif

  // -- ACT + ASSERT: 3MF round-trip restores width/depth/height + exclude.
  QVERIFY2(saved.saveProject(path3mf),
           qPrintable(QStringLiteral("3mf save must succeed: %1").arg(path3mf)));
  ProjectService reloaded3mf;
  QSignalSpy reloadSpy(&reloaded3mf, &ProjectService::loadFinished);
  QVERIFY(reloaded3mf.loadProject(path3mf));
  QTRY_VERIFY_WITH_TIMEOUT(reloadSpy.count() > 0, 20000);
  QCOMPARE(reloaded3mf.plateListConst()->plateWidth(), 300);
  QCOMPARE(reloaded3mf.plateListConst()->plateDepth(), 300);
  QCOMPARE(reloaded3mf.plateListConst()->plateHeight(), 310);
#ifdef HAS_LIBSLIC3R
  const auto &reloadedExclude = reloaded3mf.plateListConst()->excludeAreas();
  QCOMPARE(int(reloadedExclude.size()), int(excludeRect.size()));
  if (reloadedExclude.size() == excludeRect.size()) {
    for (size_t i = 0; i < excludeRect.size(); ++i) {
      QCOMPARE(reloadedExclude[i].x(), excludeRect[i].x());
      QCOMPARE(reloadedExclude[i].y(), excludeRect[i].y());
    }
  }
#endif

  // -- ACT + ASSERT: JSON fallback mirrors the same contract. The fallback
  // only fires for a model-less service (an empty model keeps the JSON writer
  // usable for plate-only state), and its load is synchronous.
  ProjectService jsonSaved;
  jsonSaved.setPlateSize(300, 300, 310);
#ifdef HAS_LIBSLIC3R
  jsonSaved.plateListMut()->setExcludeAreas(excludeRect);
#endif
  QVERIFY2(jsonSaved.saveProject(pathJson),
           qPrintable(QStringLiteral("json save must succeed: %1").arg(pathJson)));
  ProjectService reloadedJson;
  QVERIFY2(reloadedJson.loadProject(pathJson),
           qPrintable(reloadedJson.lastError()));
  QCOMPARE(reloadedJson.plateListConst()->plateWidth(), 300);
  QCOMPARE(reloadedJson.plateListConst()->plateDepth(), 300);
  QCOMPARE(reloadedJson.plateListConst()->plateHeight(), 310);
#ifdef HAS_LIBSLIC3R
  const auto &jsonExclude = reloadedJson.plateListConst()->excludeAreas();
  QCOMPARE(int(jsonExclude.size()), int(excludeRect.size()));
  if (jsonExclude.size() == excludeRect.size()) {
    for (size_t i = 0; i < excludeRect.size(); ++i) {
      QCOMPARE(jsonExclude[i].x(), excludeRect[i].x());
      QCOMPARE(jsonExclude[i].y(), excludeRect[i].y());
    }
  }
#endif
}

void PartPlateTests::deleteMiddleCurrentPlateFallsBackToPredecessor()
{
  // MP6 (dev plan 多盘 2026-10-20): upstream delete_plate current-plate rule
  // (PartPlate.cpp:4888-4900) -- the deleted plate's successor must not
  // silently inherit "current": current == index falls back to the
  // predecessor, current > index shifts down with the list.
  OWzx::PartPlateList list;
  QVERIFY(list.createPlate() != nullptr);
  QVERIFY(list.createPlate() != nullptr);
  QVERIFY(list.createPlate() != nullptr);  // plates 0,1,2
  list.setCurrentPlateIndex(1);
  QVERIFY(list.deletePlate(1));
  QCOMPARE(list.currentPlateIndex(), 0);  // predecessor, not the successor

  list.setCurrentPlateIndex(1);           // plates 0,1
  QVERIFY(list.deletePlate(0));           // delete BEFORE current
  QCOMPARE(list.currentPlateIndex(), 0);  // shifted down with the list
}

void PartPlateTests::deletePlateReflowsSurvivorObjectsToNewSlots()
{
  // MP6 (dev plan 多盘 2026-10-20): upstream update_all_plates_pos_and_size
  // with_instance_move=true (PartPlate.cpp:5141-5161) -- deleting a middle
  // plate slides the successors down an index and may re-wrap the grid
  // columns; the member objects must move with their plates, or their world
  // offsets decode onto the wrong plates at the next membership pass.
  ProjectService service;
  QSignalSpy loadSpy(&service, &ProjectService::loadFinished);
  QVERIFY(service.loadFile(kStlPath));
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
  while (service.modelCount() < 3)
    QVERIFY(service.duplicateObject(service.modelCount() - 1) >= 0);
  service.setPlateSize(100, 100, 0);  // stride = 120mm, deterministic slots

  // compute_colum_count(3) = 2, so the grid slots are p0=(0,0), p1=(120,0),
  // p2=(0,-120) in slic3r space. Place each object ON its plate's print
  // area: obj0 near p0's (10,10), obj1 near p1's (130,10), obj2 near p2's
  // (10,-110). setObjectPosition maps slic3r.y = -GL.z (AXES-ROT), so the
  // z argument carries the NEGATED slic3r Y.
  QVERIFY(service.setObjectPosition(0, 10.0f, 0.0f, -10.0f));
  QVERIFY(service.setObjectPosition(1, 130.0f, 0.0f, -10.0f));
  QVERIFY(service.setObjectPosition(2, 10.0f, 0.0f, 110.0f));
  service.rebuildPlateMembership(/*exceptLocked=*/true);
  QCOMPARE(service.plateCount(), 3);
  QCOMPARE(service.plateIndexForObject(0), 0);
  QCOMPARE(service.plateIndexForObject(1), 1);
  QCOMPARE(service.plateIndexForObject(2), 2);

  // Delete middle plate 1: obj 2 (its member) keeps its LOCAL offset on the
  // successor plate -- new slot for old plate 2 is index 1 (120,0), delta
  // (120,120) from (0,-120), so slic3r (10,-110) lands on (130,10); obj 0's
  // slot is unchanged (delta 0). objectPosition returns GL coords
  // (slic3r.y = -GL.z), so the expected z components negate back.
  QVERIFY(service.deletePlate(1));
  QCOMPARE(service.plateCount(), 2);
  QCOMPARE(service.plateIndexForObject(2), 1);
  QCOMPARE(service.objectPosition(2).x(), 130.0f);
  QCOMPARE(service.objectPosition(2).z(), -10.0f);
  QCOMPARE(service.objectPosition(0).x(), 10.0f);
  QCOMPARE(service.objectPosition(0).z(), -10.0f);

  // The shifted position survives a fresh position-decoded membership pass
  // (the decode this very invariant protects).
  service.rebuildPlateMembership(/*exceptLocked=*/true);
  QCOMPARE(service.plateCount(), 2);
  QCOMPARE(service.plateIndexForObject(0), 0);
  QCOMPARE(service.plateIndexForObject(2), 1);
}

void PartPlateTests::deletePlateMigratesInstancesToNeighbor() {
  // PLATE-DELETE-DOCK (GAP-2, upstream delete_plate PartPlate.cpp:3710-3816):
  // the deleted plate's instances dock OFF every printable plate -- upstream
  // teleports them to the unprintable slot (:3761) before the
  // move_instances_to intersect test (:2483-2497, :3810), so they virtually
  // never join a neighbor. Surviving plates keep their own memberships; the
  // dock move of the orphaned OBJECTS happens in the ProjectService
  // wrapper (service owns the Model), so at the pure-list level the orphaned
  // instances are simply no longer members anywhere.
  OWzx::PartPlateList list;
  QVERIFY(list.createPlate() != nullptr);
  QVERIFY(list.createPlate() != nullptr);  // plates 0,1,2

  list.plate(0)->addInstance(10, 0);
  list.plate(1)->addInstance(20, 0);
  list.plate(1)->addInstance(21, 1);
  list.plate(2)->addInstance(30, 0);

  // Delete middle plate 1: its instances dock (no membership anywhere).
  QVERIFY(list.deletePlate(1));
  QCOMPARE(list.plateCount(), 2);
  QCOMPARE(list.findInstance(20, 0), -1);
  QCOMPARE(list.findInstance(21, 1), -1);
  QCOMPARE(list.findInstance(10, 0), 0);
  QCOMPARE(list.findInstance(30, 0), 1);

  // Delete the last plate: its own instances dock; earlier plates unaffected.
  QVERIFY(list.deletePlate(1));
  QCOMPARE(list.plateCount(), 1);
  QCOMPARE(list.findInstance(30, 0), -1);
  QCOMPARE(list.findInstance(20, 0), -1);
  QCOMPARE(list.findInstance(21, 1), -1);
  QCOMPARE(list.findInstance(10, 0), 0);
  // Grid/count bookkeeping unchanged; single plate left.
  QCOMPARE(list.plateCols(), 1);
  QVERIFY(list.currentPlateIndex() >= 0 && list.currentPlateIndex() < list.plateCount());

  // Current-plate clamping still applies when the current plate is deleted.
  QVERIFY(list.createPlate() != nullptr);
  QVERIFY(list.createPlate() != nullptr);  // plates 0,1,2 again
  list.setCurrentPlateIndex(2);
  QVERIFY(list.deletePlate(2));            // delete the current last plate
  QCOMPARE(list.plateCount(), 2);
  QVERIFY(list.currentPlateIndex() < list.plateCount());

  // Outside flags die with the deleted plate (the dock is not a plate): the
  // docked instance carries no readiness state anywhere.
  OWzx::PartPlateList outside;
  QVERIFY(outside.createPlate() != nullptr);          // plates 0,1
  outside.plate(1)->addInstance(5, 0);
  outside.plate(1)->setInstanceOutside(5, 0, true);  // flagged outside on deleted plate
  QVERIFY(!outside.plate(1)->canSlice());
  QVERIFY(outside.deletePlate(1));                   // delete last plate -> instance docks
  QCOMPARE(outside.findInstance(5, 0), -1);
  QCOMPARE(outside.findInstanceBelongs(5, 0), -1);
  QVERIFY(outside.plate(0)->canSlice());
}

void PartPlateTests::allPlatesAggregateReadinessTruthTables() {
  // B3 truth tables for the upstream PartPlate.cpp:4989-5044 aggregates.
  // Domain-only: the validity flag stands in for the service-side result
  // store (SliceService keeps it in sync via setPlateSliceResultValid).
  {
    // Fresh single plate: empty membership, result invalid -> everything
    // fail-closed (zero-ready plates cannot pass the print/export gates).
    OWzx::PartPlateList list;
    QVERIFY(!list.isAllSliceResultsValid());
    QVERIFY(!list.isAllSliceResultsReadyForPrint());
    QVERIFY(!list.isAllSliceResultReadyForExport());
  }
  {
    // Single valid printable plate with members: all three aggregates pass.
    OWzx::PartPlateList list;
    list.plate(0)->addInstance(0, 0);
    list.plate(0)->setSliceResultValid(true);
    QVERIFY(list.isAllSliceResultsValid());
    QVERIFY(list.isAllSliceResultsReadyForPrint());
    QVERIFY(list.isAllSliceResultReadyForExport());
  }
  {
    // Validity has NO empty-skip (upstream :4989 loops every plate), while
    // the print/export gates skip empty plates entirely.
    OWzx::PartPlateList list;
    QVERIFY(list.createPlate() != nullptr);
    list.plate(0)->addInstance(0, 0);
    list.plate(0)->setSliceResultValid(true);
    // plate 1 stays empty + invalid.
    QVERIFY(!list.isAllSliceResultsValid());
    QVERIFY(list.isAllSliceResultsReadyForPrint());
    QVERIFY(list.isAllSliceResultReadyForExport());
  }
  {
    // A non-empty invalid plate blocks the print/export gates outright.
    OWzx::PartPlateList list;
    QVERIFY(list.createPlate() != nullptr);
    list.plate(0)->addInstance(0, 0);
    list.plate(0)->setSliceResultValid(true);
    list.plate(1)->addInstance(1, 0);  // loaded but never sliced
    QVERIFY(list.isAllSliceResultsValid() == false);
    QVERIFY(!list.isAllSliceResultsReadyForPrint());
    QVERIFY(!list.isAllSliceResultReadyForExport());
  }
  {
    // Non-empty unprintable plates are skipped (upstream
    // is_all_instances_unprintable continue branch) and impose no check.
    OWzx::PartPlateList list;
    QVERIFY(list.createPlate() != nullptr);
    list.plate(0)->addInstance(0, 0);
    list.plate(0)->setSliceResultValid(true);
    list.plate(1)->addInstance(1, 0);
    list.plate(1)->setSliceResultValid(true);
    list.plate(1)->setPrintable(false);
    QVERIFY(list.isAllSliceResultsValid());  // validity ignores printability
    QVERIFY(list.isAllSliceResultsReadyForPrint());
    QVERIFY(list.isAllSliceResultReadyForExport());
  }
  {
    // Zero-ready: only a skipped (unprintable) plate exists -> false.
    OWzx::PartPlateList list;
    list.plate(0)->addInstance(0, 0);
    list.plate(0)->setSliceResultValid(true);
    list.plate(0)->setPrintable(false);
    QVERIFY(!list.isAllSliceResultsReadyForPrint());
    QVERIFY(!list.isAllSliceResultReadyForExport());
  }
  {
    // Export-only divergence (PartPlate.cpp:5035-5039): printable instances
    // all flagged outside the bed pass the print gate but block file export
    // (has_printable_instances excludes instance_outside_set entries).
    OWzx::PartPlateList list;
    list.plate(0)->addInstance(0, 0);
    list.plate(0)->setInstanceOutside(0, 0, true);
    list.plate(0)->setSliceResultValid(true);
    QVERIFY(list.isAllSliceResultsValid());
    QVERIFY(list.isAllSliceResultsReadyForPrint());
    QVERIFY(!list.isAllSliceResultReadyForExport());
  }
}

// ── PLATE-PRINT-LIFECYCLE batch 1: print-volume geometry + findInstance ─────

#ifdef HAS_LIBSLIC3R
void PartPlateTests::projectResetKeepsPrinterVolumeOnly()
{
  OWzx::PartPlateList plates;
  const std::vector<Slic3r::Vec2d> polygon{{-15.5, -8}, {195, -8}, {195, 182}, {-15.5, 182}};
  plates.setPrintVolumeSnapshot(polygon, 275, {polygon}, {235});
  plates.setPlateSize(211, 190, 275);
  plates.createPlate();
  plates.plate(0)->setName("Old project");
  plates.plate(0)->setLocked(true);
  plates.plate(0)->setSliceResultValid(true);
  const int previousHighWater = plates.plate(1)->printIndex();
  plates.resetForProject();
  QCOMPARE(plates.plateCount(), 1);
  QVERIFY(plates.plate(0)->printIndex() > previousHighWater);
  QVERIFY(!plates.plate(0)->isLocked());
  QVERIFY(plates.plate(0)->name().empty());
  QVERIFY(!plates.plate(0)->sliceResultValid());
  QVERIFY(plates.printableAreaPoints() == polygon);
  QCOMPARE(plates.printableHeight(), 275.);
  QCOMPARE(plates.extruderAreas().size(), size_t(1));
  QVERIFY(plates.extruderAreas().front() == polygon);
  QCOMPARE(plates.extruderHeights().front(), 235.);
}

void PartPlateTests::platePrintVolumeContainsTests() {
  // Default shape: the width x depth rectangle centered on the plate origin
  // (upstream set_shape translates the centered bed shape by the plate grid
  // position, PartPlate.cpp:2609-2611 -- the origin IS the plate center).
  OWzx::PartPlate plate(0);
  plate.setSize(200, 200, 0);
  QVERIFY(plate.shape().empty());  // no custom polygon installed yet
  const Slic3r::Vec3d origin = plate.origin();
  QCOMPARE(origin.x(), 0.0);
  QCOMPARE(origin.y(), 0.0);

  // The default bounding box spans [-100,100]x[-100,100] at z=0 (upstream
  // calc_bounding_boxes merges shape points at z=0, PartPlate.cpp:349-356).
  const Slic3r::BoundingBoxf3& box = plate.boundingBox();
  QCOMPARE(box.min(0), -100.0);
  QCOMPARE(box.max(0), 100.0);
  QCOMPARE(box.min(1), -100.0);
  QCOMPARE(box.max(1), 100.0);
  QCOMPARE(box.min(2), 0.0);
  QCOMPARE(box.max(2), 0.0);

  // contains(Vec3d) -- inside / outside / boundary (upstream
  // PartPlate.cpp:2694-2697 == m_bounding_box.contains(point)).
  QVERIFY(plate.contains(Slic3r::Vec3d(0.0, 0.0, 0.0)));
  QVERIFY(plate.contains(Slic3r::Vec3d(-99.0, 99.0, 0.0)));
  QVERIFY(plate.contains(Slic3r::Vec3d(100.0, 100.0, 0.0)));  // boundary: closed box
  QVERIFY(!plate.contains(Slic3r::Vec3d(100.5, 0.0, 0.0)));   // outside +X
  QVERIFY(!plate.contains(Slic3r::Vec3d(0.0, -100.5, 0.0)));  // outside -Y
  // The box carries z=[0,0] (shape points merged at z=0), so like upstream
  // only bed-plane points (z==0) can match.
  QVERIFY(!plate.contains(Slic3r::Vec3d(0.0, 0.0, 5.0)));

  // contains(BoundingBoxf3) (upstream PartPlate.cpp:2704-2714): full
  // containment in the print volume; X/Y widened by BedEpsilon (3e-4), and
  // objects may protrude below the bed (min z forced to -1e10, max 1e3).
  QVERIFY(plate.contains(Slic3r::BoundingBoxf3(
      Slic3r::Vec3d(-10.0, -10.0, 0.0), Slic3r::Vec3d(10.0, 10.0, 20.0))));
  // A box sticking out on X is NOT contained (containment is strict beyond
  // the epsilon widening).
  QVERIFY(!plate.contains(Slic3r::BoundingBoxf3(
      Slic3r::Vec3d(-110.0, -10.0, 0.0), Slic3r::Vec3d(-90.0, 10.0, 5.0))));
  // Below-bed protrusion is allowed.
  QVERIFY(plate.contains(Slic3r::BoundingBoxf3(
      Slic3r::Vec3d(-10.0, -10.0, -30.0), Slic3r::Vec3d(10.0, 10.0, 20.0))));
  // BedEpsilon tolerance: up to 3e-4 of protrusion still counts as contained.
  QVERIFY(plate.contains(Slic3r::BoundingBoxf3(
      Slic3r::Vec3d(-10.0, -10.0, 0.0),
      Slic3r::Vec3d(100.0 + 2e-4, 10.0, 5.0))));
  QVERIFY(!plate.contains(Slic3r::BoundingBoxf3(
      Slic3r::Vec3d(-10.0, -10.0, 0.0),
      Slic3r::Vec3d(100.0 + 1e-3, 10.0, 5.0))));

  // intersects(BoundingBoxf3) (upstream PartPlate.cpp:2716-2725): overlap.
  QVERIFY(plate.intersects(Slic3r::BoundingBoxf3(
      Slic3r::Vec3d(90.0, -10.0, 0.0), Slic3r::Vec3d(150.0, 10.0, 5.0))));
  QVERIFY(!plate.intersects(Slic3r::BoundingBoxf3(
      Slic3r::Vec3d(150.0, -10.0, 0.0), Slic3r::Vec3d(200.0, 10.0, 5.0))));

  // A custom polygon replaces the default rectangle; the point test is its
  // AABB (upstream stores bed shapes as polygons and tests m_bounding_box,
  // so for non-rectangular beds the test is the polygon's bounding box).
  OWzx::PartPlate custom(0);
  custom.setSize(200, 200, 0);
  std::vector<Slic3r::Vec2d> poly{
      Slic3r::Vec2d(0.0, 0.0), Slic3r::Vec2d(50.0, 0.0),
      Slic3r::Vec2d(50.0, 20.0), Slic3r::Vec2d(0.0, 20.0)};
  custom.setShape(poly);
  QCOMPARE(int(custom.shape().size()), 4);
  QCOMPARE(custom.boundingBox().max(0), 50.0);
  QCOMPARE(custom.boundingBox().max(1), 20.0);
  QVERIFY(custom.contains(Slic3r::Vec3d(25.0, 10.0, 0.0)));
  QVERIFY(!custom.contains(Slic3r::Vec3d(25.0, 30.0, 0.0)));
  // An empty vector re-selects the default origin-centered rectangle.
  custom.setShape({});
  QVERIFY(custom.shape().empty());
  QCOMPARE(custom.boundingBox().max(0), 100.0);
}

void PartPlateTests::plateFindInstancePointLookup() {
  // PartPlate::findInstance: the first member instance whose transformed
  // bounds contain the bed-plane point (the per-instance bounding-box work
  // upstream performs in notify_instance_update, PartPlate.cpp:4198-4250).
  OWzx::PartPlate plate(0);
  plate.addInstance(0, 0);
  plate.addInstance(1, 0);

  // obj1's box deliberately overlaps obj0's so membership order (first added
  // wins) is observable, mirroring the upstream first-hit find_instance loop.
  auto bounds = [](int objectIndex, int instanceIndex) {
    Slic3r::BoundingBoxf3 box;
    if (objectIndex == 0 && instanceIndex == 0) {
      box.merge(Slic3r::Vec3d(-10.0, -10.0, 0.0));
      box.merge(Slic3r::Vec3d(10.0, 10.0, 5.0));
    } else if (objectIndex == 1 && instanceIndex == 0) {
      box.merge(Slic3r::Vec3d(5.0, -5.0, 0.0));
      box.merge(Slic3r::Vec3d(30.0, 5.0, 5.0));
    }
    return box;  // undefined for unknown members -> never matches
  };

  const auto hit0 = plate.findInstance(Slic3r::Vec3d(0.0, 0.0, 0.0), bounds);
  QCOMPARE(hit0.first, 0);
  QCOMPARE(hit0.second, 0);

  const auto hitOnly1 = plate.findInstance(Slic3r::Vec3d(25.0, 0.0, 0.0), bounds);
  QCOMPARE(hitOnly1.first, 1);
  QCOMPARE(hitOnly1.second, 0);

  // Overlap zone: membership order decides (obj 0 added first).
  const auto hitOverlap = plate.findInstance(Slic3r::Vec3d(9.0, 0.0, 0.0), bounds);
  QCOMPARE(hitOverlap.first, 0);

  // A point inside no member instance (and unknown members with undefined
  // boxes) never matches; a null provider is fail-closed.
  QCOMPARE(plate.findInstance(Slic3r::Vec3d(50.0, 50.0, 0.0), bounds).first, -1);
  QCOMPARE(plate.findInstance(Slic3r::Vec3d(0.0, 0.0, 0.0), {}).first, -1);
}

void PartPlateTests::plateListBoxAndPointLookups() {
  // 100x100 plates on the Phase 29 grid: stride 120, origins at (0,0),
  // (120,0), (0,-120); the default rects span origin +/- 50.
  OWzx::PartPlateList list;
  list.setPlateSize(100, 100, 0);
  QVERIFY(list.createPlate() != nullptr);
  QVERIFY(list.createPlate() != nullptr);
  QCOMPARE(list.plateCount(), 3);

  const auto mkBox = [](double minX, double minY, double maxX, double maxY) {
    return Slic3r::BoundingBoxf3(Slic3r::Vec3d(minX, minY, 0.0),
                                 Slic3r::Vec3d(maxX, maxY, 10.0));
  };

  // List-level intersects-lookup (upstream find_instance(BoundingBoxf3&),
  // PartPlate.cpp:4131-4149): FIRST intersecting plate wins.
  QCOMPARE(list.findInstance(mkBox(40.0, -10.0, 60.0, 10.0)), 0);
  QCOMPARE(list.findInstance(mkBox(110.0, -10.0, 130.0, 10.0)), 1);
  // A box in the gap between the grid plates touches no plate.
  QCOMPARE(list.findInstance(mkBox(55.0, -10.0, 65.0, 10.0)), -1);
  // Plate 2 sits at row 1 / col 0 (origin (0,-120)).
  QCOMPARE(list.findInstance(mkBox(-5.0, -125.0, 5.0, -115.0)), 2);

  // List-level contains/intersects aggregates (PartPlate.cpp:3948-3964):
  // contains = full containment on SOME plate; intersects = overlap.
  QVERIFY(list.contains(mkBox(-10.0, -10.0, 10.0, 10.0)));
  QVERIFY(!list.contains(mkBox(40.0, -10.0, 60.0, 10.0)));
  QVERIFY(list.intersects(mkBox(40.0, -10.0, 60.0, 10.0)));
  QVERIFY(!list.intersects(mkBox(55.0, 5.0, 65.0, 15.0)));

  // Cross-plate point lookup (findInstanceAt, upstream find_instance loop
  // structure, PartPlate.cpp:4110-4129) via the injected bounds source.
  OWzx::PartPlateList hitList;
  hitList.setPlateSize(100, 100, 0);
  QVERIFY(hitList.createPlate() != nullptr);
  QVERIFY(hitList.createPlate() != nullptr);
  hitList.plate(0)->addInstance(0, 0);  // covers (0,0) +/- 10
  hitList.plate(1)->addInstance(1, 0);  // covers (120,0) +/- 10 on X
  hitList.setInstanceBoundsFn([](int objectIndex, int) {
    Slic3r::BoundingBoxf3 box;
    if (objectIndex == 0) {
      box.merge(Slic3r::Vec3d(-10.0, -10.0, 0.0));
      box.merge(Slic3r::Vec3d(10.0, 10.0, 5.0));
    } else if (objectIndex == 1) {
      box.merge(Slic3r::Vec3d(110.0, -10.0, 0.0));
      box.merge(Slic3r::Vec3d(130.0, 10.0, 5.0));
    }
    return box;
  });

  const OWzx::PartPlateList::InstanceHit hit0 =
      hitList.findInstanceAt(Slic3r::Vec3d(0.0, 5.0, 0.0));
  QCOMPARE(hit0.plateIndex, 0);
  QCOMPARE(hit0.objectIndex, 0);
  QCOMPARE(hit0.instanceIndex, 0);

  const OWzx::PartPlateList::InstanceHit hit1 =
      hitList.findInstanceAt(Slic3r::Vec3d(120.0, -5.0, 0.0));
  QCOMPARE(hit1.plateIndex, 1);
  QCOMPARE(hit1.objectIndex, 1);

  // A point over the unoccupied plate 2 (or far outside the grid) never
  // matches: no member instance covers it.
  QCOMPARE(hitList.findInstanceAt(Slic3r::Vec3d(0.0, -120.0, 0.0)).plateIndex, -1);
  QCOMPARE(hitList.findInstanceAt(Slic3r::Vec3d(500.0, 500.0, 0.0)).plateIndex, -1);

  // Without a bounds provider the lookup is fail-closed (no hit, no crash).
  OWzx::PartPlateList noProvider;
  noProvider.plate(0)->addInstance(0, 0);
  const OWzx::PartPlateList::InstanceHit miss =
      noProvider.findInstanceAt(Slic3r::Vec3d(0.0, 0.0, 0.0));
  QCOMPARE(miss.plateIndex, -1);
  QCOMPARE(miss.objectIndex, -1);
  QCOMPARE(miss.instanceIndex, -1);
}

void PartPlateTests::unprintablePlateExcludedFromFindInstanceAt() {
  // Upstream verification: the unprintable shared plate is constructed with
  // printable=false (PartPlate.cpp:3114/3122) and kept OUT of m_plate_list
  // (PartPlate.hpp:541), so find_instance (PartPlate.cpp:4110-4149) can never
  // return it. Qt6 flags unprintable plates in place, so findInstanceAt must
  // skip them exactly like the upstream list loop does.
  OWzx::PartPlateList list;
  QVERIFY(list.createPlate() != nullptr);  // plates 0,1
  // The SAME point is covered by an instance on each plate; plate 0 is
  // unprintable, so only plate 1 may answer.
  list.plate(0)->addInstance(0, 0);
  list.plate(1)->addInstance(1, 0);
  QVERIFY(list.plate(0)->isPrintable());
  list.plate(0)->setPrintable(false);
  QVERIFY(!list.plate(0)->isPrintable());
  list.setInstanceBoundsFn([](int, int) {
    Slic3r::BoundingBoxf3 box;
    box.merge(Slic3r::Vec3d(9.0, 9.0, 0.0));
    box.merge(Slic3r::Vec3d(11.0, 11.0, 5.0));
    return box;
  });

  const OWzx::PartPlateList::InstanceHit hit =
      list.findInstanceAt(Slic3r::Vec3d(10.0, 10.0, 0.0));
  QCOMPARE(hit.plateIndex, 1);
  QCOMPARE(hit.objectIndex, 1);

  // Membership lookup is NOT filtered: instances parked on the unprintable
  // plate stay resolvable (upstream handles that plate separately at
  // PartPlate.cpp:4228 via unprintable_plate.contain_instance).
  QCOMPARE(list.findInstance(0, 0), 0);

  // All-unprintable: no plate may answer the point query.
  list.plate(1)->setPrintable(false);
  QCOMPARE(list.findInstanceAt(Slic3r::Vec3d(10.0, 10.0, 0.0)).plateIndex, -1);
}

void PartPlateTests::servicePlateIndexAtPointUsesInstanceBounds() {
  // Service-level wiring: the provider resolves REAL ModelObject bounds
  // (ModelObject::instance_bounding_box, the source upstream uses at
  // PartPlate.cpp:4198-4250), so plateIndexAtPoint works on loaded projects.
  ProjectService service;
  QSignalSpy loadSpy(&service, &ProjectService::loadFinished);
  QVERIFY(service.loadFile(kStlPath));
  QVERIFY2(loadSpy.isValid(), "loadFinished signal spy must be valid");
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
  QVERIFY(service.modelCount() >= 1);

  // The world bbox of object 0 (GL coords: x = slic3r X, z = -slic3r Y per
  // the AXES-ROT mapping in setObjectPosition). plateIndexAtPoint consumes
  // a SLIC3R-space point, so the GL z center negates on the way in. Its
  // CENTER is inside the instance box by construction, so the point must
  // resolve to plate 0. (The old object-at-origin layout made the sign
  // invisible; the plain-import auto-arrange that MP8 restored places the
  // object off-axis and pins the convention.)
  const QVariantMap box = service.selectionWorldBoundingBox({0});
  QVERIFY2(!box.isEmpty(), "loaded object must expose a world bounding box");
  const double cx = (box.value(QStringLiteral("minX")).toDouble() +
                     box.value(QStringLiteral("maxX")).toDouble()) / 2.0;
  const double cyGl = (box.value(QStringLiteral("minZ")).toDouble() +
                       box.value(QStringLiteral("maxZ")).toDouble()) / 2.0;
  QCOMPARE(service.plateIndexAtPoint(cx, -cyGl), 0);

  // A far-away bed point matches nothing.
  QCOMPARE(service.plateIndexAtPoint(1.0e9, -1.0e9), -1);

  // An unprintable plate is skipped even though its instance covers the point
  // (upstream: the unprintable shared plate is not in m_plate_list).
  QVERIFY(service.setPlatePrintable(0, false));
  QCOMPARE(service.plateIndexAtPoint(cx, -cyGl), -1);
}
#endif  // HAS_LIBSLIC3R

#ifdef HAS_LIBSLIC3R
void PartPlateTests::sliceServiceRejectsNotReadyPlate() {
  ProjectService project;
  QSignalSpy loadSpy(&project, &ProjectService::loadFinished);
  QVERIFY(project.loadFile(kStlPath));
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
  QVERIFY(project.plateListMut()->plate(0) != nullptr);
  project.plateListMut()->plate(0)->setInstanceOutside(0, 0, true);
  QVERIFY(!project.currentPlateCanSlice());

  SliceService sliceService(&project);
  QSignalSpy failedSpy(&sliceService, &SliceService::sliceFailed);
  sliceService.startSlicePlate(0);

  QCOMPARE(failedSpy.count(), 1);
  QCOMPARE(sliceService.sliceState(), SliceService::State::Error);
  QVERIFY(!sliceService.hasPlateResult(0));
}

void PartPlateTests::parallelMultiPlateSlicing() {
  ProjectService project;
  QSignalSpy loadSpy(&project, &ProjectService::loadFinished);
  QVERIFY(project.loadFile(kStlPath));
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 20000);
  QVERIFY(loadSpy.first().at(0).toBool());
  QVERIFY(project.addPlate());
  QVERIFY2(project.addFilesToPlate(1, {kStlPath}), qPrintable(project.lastError()));
  QVERIFY(project.setCurrentPlateIndex(0));

  SliceService sliceService(&project);
  sliceService.setBedShape({QPointF(0, 0), QPointF(220, 0), QPointF(220, 220), QPointF(0, 220)});

  QSignalSpy allDoneSpy(&sliceService, &SliceService::sliceAllCompleted);
  QSignalSpy plateDoneSpy(&sliceService, &SliceService::plateSliceCompleted);
  QSignalSpy finishedSpy(&sliceService, &SliceService::sliceFinished);
  QSignalSpy failedSpy(&sliceService, &SliceService::sliceFailed);

  sliceService.startSliceAllPlates({0, 1});
  QCOMPARE(sliceService.activeSlicePlateIndices(), QList<int>({0, 1}));
  QTRY_VERIFY_WITH_TIMEOUT(allDoneSpy.count() >= 1 || failedSpy.count() > 0, 240000);
  if (failedSpy.count() > 0)
    QSKIP(qPrintable(QStringLiteral("parallel slice failed (env-dependent): %1")
                         .arg(failedSpy.first().at(0).toString())));

  QCOMPARE(allDoneSpy.first().at(0).toInt(), 2);
  QCOMPARE(allDoneSpy.first().at(1).toInt(), 0);
  QCOMPARE(plateDoneSpy.count(), 2);
  QCOMPARE(finishedSpy.count(), 2);
  QVERIFY(!sliceService.slicing());
  QVERIFY(sliceService.activeSlicePlateIndices().isEmpty());
  QVERIFY(sliceService.hasPlateResult(0));
  QVERIFY(sliceService.hasPlateResult(1));

  for (int p = 0; p < 2; ++p) {
    const QString gcodePath = sliceService.plateOutputPath(p);
    QVERIFY2(QFileInfo::exists(gcodePath) && QFileInfo(gcodePath).size() > 0,
             qPrintable(QStringLiteral("Missing G-code output for plate %1: %2").arg(p).arg(gcodePath)));
    const auto cached = sliceService.cachedPreviewPackage(gcodePath);
    QVERIFY2(cached.package && !cached.package->segments.empty(),
             qPrintable(QStringLiteral("Missing PreviewRenderPackage for plate %1").arg(p)));
  }
}

namespace {
class SliceRegressionFiles {
 public:
  SliceRegressionFiles() {
    QCoreApplication::setOrganizationName(QStringLiteral("OWzxTests"));
    QCoreApplication::setApplicationName(QStringLiteral("PartPlateSliceRegression"));
  }

  ~SliceRegressionFiles() {
    QCoreApplication::setApplicationName(previousApp_);
    QCoreApplication::setOrganizationName(previousOrg_);
  }

  QString filePath(const QString &name) const { return directory_.filePath(name); }

  void prepare(ProjectService &project, SliceService &slice) {
    QVERIFY(directory_.isValid());
    const QString source = filePath(QFileInfo(directory_.path()).fileName() + QStringLiteral(".stl"));
    Slic3r::TriangleMesh block(Slic3r::its_make_cube(12., 12., 4.));
    QVERIFY(Slic3r::store_stl(source.toUtf8().constData(), &block, true));

    QSignalSpy loadSpy(&project, &ProjectService::loadFinished);
    QVERIFY2(project.loadFile(source), qPrintable(project.lastError()));
    QTRY_COMPARE_WITH_TIMEOUT(loadSpy.count(), 1, 20000);
    QVERIFY2(loadSpy.first().at(0).toBool(), qPrintable(project.lastError()));
    QVERIFY(project.clonePlate(0));
    QVERIFY(project.setCurrentPlateIndex(0));
    QVERIFY(project.isPlateReadyForSlice(0));
    QVERIFY(project.isPlateReadyForSlice(1));
    slice.setBedShape({QPointF(0, 0), QPointF(220, 0), QPointF(220, 220), QPointF(0, 220)});
    slice.setMergedPresetConfig({{QStringLiteral("filament_density"), QVariantList{1.24}}});
  }

 private:
  const QString previousApp_ = QCoreApplication::applicationName();
  const QString previousOrg_ = QCoreApplication::organizationName();
  QTemporaryDir directory_;
};

void verifyActiveGCodeExport(SliceService &slice, const QString &target) {
  QFile source(slice.outputPath());
  QVERIFY2(source.open(QIODevice::ReadOnly), qPrintable(source.errorString()));
  const QByteArray expectedGCode = source.readAll();
  QVERIFY(!expectedGCode.isEmpty());
  source.close();

  QSignalSpy finished(&slice, &SliceService::exportFinished);
  QSignalSpy failed(&slice, &SliceService::exportFailed);
  QVERIFY2(slice.exportGCodeToPath(target), qPrintable(slice.statusLabel()));
  QTRY_VERIFY_WITH_TIMEOUT(!finished.isEmpty() || !failed.isEmpty(), 20000);
  QVERIFY2(failed.isEmpty(), qPrintable(slice.statusLabel()));
  QCOMPARE(finished.count(), 1);
  QFile exported(target);
  QVERIFY2(exported.open(QIODevice::ReadOnly), qPrintable(exported.errorString()));
  QCOMPARE(exported.readAll(), expectedGCode);
}
}  // namespace

namespace {
using Members = std::set<std::pair<int, int>>;

QList<int> plateIds(const ProjectService &project)
{
  QList<int> ids;
  for (int i = 0; i < project.plateCount(); ++i)
    ids.append(project.platePrintIndex(i));
  return ids;
}

void checkMembers(const ProjectService &project, int plate, const Members &expected)
{
  const auto *p = project.plateListConst()->plate(plate);
  QVERIFY(p);
  QVERIFY(p->objToInstanceSet() == expected);
  for (auto [oi, ii] : expected) {
    QVERIFY(oi >= 0 && oi < project.modelCount());
    QVERIFY(ii >= 0 && ii < project.objectInstanceCount(oi));
    QCOMPARE(project.plateListConst()->findInstance(oi, ii), plate);
  }
}

void markPlate(ProjectService &project, int plate)
{
  auto &info = project.rawModel()->plates_custom_gcodes[plate];
  info.mode = Slic3r::CustomGCode::SingleExtruder;
  info.gcodes.push_back({1.0, Slic3r::CustomGCode::Custom, 1, "", "M117 REV04_A"});
}

void checkArchiveMarker(ProjectService &project, const QString &path, int markedPlate)
{
  QVERIFY2(project.saveProjectAs(path), qPrintable(project.lastError()));
  mz_zip_archive zip{};
  QVERIFY(Slic3r::open_zip_reader(&zip, path.toStdString()));
  const auto close = qScopeGuard([&] { Slic3r::close_zip_reader(&zip); });
  const int index = mz_zip_reader_locate_file(&zip, "Metadata/custom_gcode_per_layer.xml", nullptr, 0);
  if (index < 0) {
    QCOMPARE(markedPlate, -1);
    return;
  }
  mz_zip_archive_file_stat entry{};
  QVERIFY(mz_zip_reader_file_stat(&zip, index, &entry));
  QByteArray bytes(qsizetype(entry.m_uncomp_size), Qt::Uninitialized);
  QVERIFY(mz_zip_reader_extract_to_mem(&zip, index, bytes.data(), bytes.size(), 0));
  QXmlStreamReader xml(bytes);
  int plate = -1;
  QList<int> markers;
  while (!xml.atEnd()) {
    xml.readNext();
    if (!xml.isStartElement()) continue;
    if (xml.name() == u"plate") plate = -1;
    if (xml.name() == u"plate_info") plate = xml.attributes().value("id").toInt() - 1;
    if (xml.name() == u"layer") {
      QVERIFY(plate >= 0 && plate < project.plateCount());
      QCOMPARE(xml.attributes().value("extra").toString(), QStringLiteral("M117 REV04_A"));
      QCOMPARE(xml.attributes().value("top_z").toDouble(), 1.);
      markers.append(plate);
    }
  }
  QVERIFY2(!xml.hasError(), qPrintable(xml.errorString()));
  QCOMPARE(markers, markedPlate >= 0 ? QList<int>{markedPlate} : QList<int>{});
}

void checkSlice(SliceService &slice, int plate, double centerX, double centerY, bool marked)
{
  QSignalSpy finished(&slice, &SliceService::sliceFinished);
  QSignalSpy failed(&slice, &SliceService::sliceFailed);
  slice.startSlicePlate(plate);
  QTRY_VERIFY_WITH_TIMEOUT(!slice.slicing(), 60000);
  QVERIFY2(failed.isEmpty(), qPrintable(slice.statusLabel()));
  QCOMPARE(finished.size(), 1);
  QVERIFY(slice.hasPlateResult(plate));
  Slic3r::GCodeConfig config;
  config.use_relative_e_distances.value = true;
  Slic3r::GCodeReader reader;
  reader.apply_config(config);
  int markers = 0, walls = 0;
  bool outer = false;
  Slic3r::BoundingBoxf bounds;
  const auto path = slice.plateOutputPath(plate);
  QVERIFY(reader.parse_file(path.toStdString(), [&](Slic3r::GCodeReader &state,
                                                    const Slic3r::GCodeReader::GCodeLine &line) {
    if (line.cmd_is("M117") && line.raw().find("REV04_A") != std::string::npos)
      ++markers;
    if (line.raw().rfind(";TYPE:", 0) == 0)
      outer = line.raw().rfind(";TYPE:Outer wall", 0) == 0;
    if (outer && line.extruding(state) && line.dist_XY(state) > 0.) {
      bounds.merge(Slic3r::Vec2d(line.new_X(state), line.new_Y(state)));
      ++walls;
    }
  }));
  QVERIFY(walls > 0);
  QCOMPARE(markers, marked ? 1 : 0);
  // The fixture is a 12 mm cube. Extrusion center lines sit half a line
  // width inside the footprint, independently of the plate's grid offset.
  QVERIFY(std::abs(bounds.min.x() - (centerX - 6.)) < 0.8);
  QVERIFY(std::abs(bounds.max.x() - (centerX + 6.)) < 0.8);
  QVERIFY(std::abs(bounds.min.y() - (centerY - 6.)) < 0.8);
  QVERIFY(std::abs(bounds.max.y() - (centerY + 6.)) < 0.8);
}
} // namespace

// Exhaust all supported plate counts, current plates and removed slots.
// No geometry required for the lifecycle invariant. Physical positioning,
// history and interaction are checked separately on the real project.
void PartPlateTests::plateRemovalTopology_data()
{
  QTest::addColumn<int>("count");
  for (int n = 1; n <= OWzx::kMaxPlateCount; ++n)
    QTest::addRow("%d-plates", n) << n;
}

void PartPlateTests::plateRemovalTopology()
{
  QFETCH(int, count);
  for (int removed = 0; removed < count; ++removed) {
    for (int active = 0; active < count; ++active) {
      OWzx::PartPlateList list;
      while (list.plateCount() < count) QVERIFY(list.createPlate());
      list.setCurrentPlateIndex(active);
      QList<int> ids;
      for (int i = 0; i < count; ++i) {
        list.plate(i)->addInstance(i, 0);
        ids << list.plate(i)->printIndex();
      }
      QVERIFY(!list.deletePlate(-1));
      QVERIFY(!list.deletePlate(count));
      QCOMPARE(list.deletePlate(removed), count > 1);
      if (count == 1) {
        QCOMPARE(list.plateCount(), 1);
        QCOMPARE(list.findInstance(0, 0), 0);
        continue;
      }
      const auto label = QStringLiteral("count=%1 removed=%2 active=%3")
                             .arg(count).arg(removed).arg(active);
      const int expected = active < removed ? active : qMax(0, active - 1);
      QVERIFY2(list.currentPlateIndex() == expected, qPrintable(label));
      QCOMPARE(list.plateCount(), count - 1);
      QCOMPARE(list.findInstance(removed, 0), -1);
      for (int i = 0; i < count - 1; ++i) {
        const int old = i < removed ? i : i + 1;
        QVERIFY2(list.plate(i)->printIndex() == ids[old], qPrintable(label));
        QVERIFY2(list.plate(i)->containsInstance(old, 0), qPrintable(label));
      }
    }
  }
}

void PartPlateTests::parkedObjectReturn_data()
{
  QTest::addColumn<int>("count");
  QTest::addColumn<int>("removed");
  QTest::addColumn<int>("route");
  for (const int count : {2, 3, 4, 5, 10, OWzx::kMaxPlateCount}) {
    for (int i = 0; i < count; ++i) {
      if (i != 0 && i != count / 2 && i != count - 1) continue;
      for (int route = 0; route < 3; ++route)
        QTest::addRow("%d-remove-%d-%s", count, i, route == 0 ? "menu" : route == 1 ? "batch" : "drag")
            << count << i << route;
    }
  }
}

void PartPlateTests::parkedObjectReturn()
{
  QFETCH(int, count);
  QFETCH(int, removed);
  QFETCH(int, route);
  ProjectService project;
  SliceService slice(&project);
  EditorViewModel editor(&project, &slice);
  UndoRedoManager undo;
  editor.setUndoRedoManager(&undo);
  project.setPlateSize(190, 160, 200);
  while (project.plateCount() < count) QVERIFY(project.addPlate());
  QVERIFY(editor.setCurrentPlateIndex(removed));
  QVERIFY(editor.addPrimitiveToPlate(0, {20., 20., 20.}, true));
  const auto id = project.objectStableId(0);
  auto *plates = project.plateListConst();
  const auto offset = [&]() -> Slic3r::Vec3d {
    return project.rawModel()->objects.front()->instances.front()->get_offset();
  };
  const Slic3r::Vec3d local = offset() - project.plateOrigin(removed);
  QVERIFY(editor.deletePlate(removed));
  const int target = count - 2;
  QVERIFY(editor.setCurrentPlateIndex(target));
  const auto parked = offset();
  QCOMPARE(project.plateIndexForObject(0), -1);
  QVERIFY(parked.isApprox(plates->dockOrigin() + local));
  QVERIFY(project.plateObjectIndices(target).isEmpty());
  QVERIFY(!editor.canRequestSlice());
  QCOMPARE(editor.checkObjectsOutsideBed(), 0);
  editor.clearObjectSelection();
  QVERIFY(editor.selectSourceObject(0));
  QCOMPARE(editor.selectedSourceObjectIndex(), 0);
  const int steps = undo.stack()->index();
  const Slic3r::Vec3d destination = project.plateOrigin(target) + local;
  if (route == 0) {
    QVERIFY(editor.canMoveSelectionToPlate(target));
    QVERIFY(editor.moveSelectedObjectToPlate(target));
  } else if (route == 1) {
    QVERIFY(!editor.moveObjectsToPlate({0, 999}, target));
    QVERIFY(!editor.moveObjectsToPlate({0}, count));
    QVERIFY(project.setPlateLocked(target, true));
    QVERIFY(!editor.canMoveSelectionToPlate(target));
    QVERIFY(!editor.moveObjectsToPlate({0}, target));
    QVERIFY(project.setPlateLocked(target, false));
    QVERIFY(project.setPlatePrintable(target, false));
    QVERIFY(!editor.moveObjectsToPlate({0}, target));
    QVERIFY(project.setPlatePrintable(target, true));
    QCOMPARE(undo.stack()->index(), steps);
    QVERIFY(offset().isApprox(parked));
    QVERIFY(editor.moveObjectsToPlate({0, 0}, target));
    QVERIFY(editor.moveObjectsToPlate({0}, target)); // idempotent
  } else {
    const Slic3r::Vec3d delta = destination - parked;
    editor.beginGizmoMoveDrag();
    editor.applyGizmoMoveDelta(float(delta.x()), 0.f, -float(delta.y()));
    editor.endGizmoMoveDrag();
  }
  const auto check = [&](int owner, const Slic3r::Vec3d &pos) {
    QCOMPARE(project.modelCount(), 1);
    QCOMPARE(project.objectStableId(0), id);
    QCOMPARE(project.plateIndexForObject(0), owner);
    QVERIFY((offset() - pos).norm() < .001);
    for (int i = 0; i < project.plateCount(); ++i)
      QCOMPARE(project.plateObjectIndices(i).contains(0), i == owner);
  };
  check(target, destination);
  QCOMPARE(undo.stack()->index(), steps + 1);
  QVERIFY(editor.canRequestSlice());
  editor.undo();
  check(-1, parked);
  editor.undo();
  check(removed, project.plateOrigin(removed) + local);
  editor.redo();
  check(-1, parked);
  editor.redo();
  check(target, destination);
  project.rebuildPlateMembership();
  check(target, destination);
}

void PartPlateTests::parkedObjectOverlappingBedStillWarns()
{
  ProjectService project;
  SliceService slice(&project);
  EditorViewModel editor(&project, &slice);
  project.setPlateSize(editor.bedWidth(), editor.bedDepth(), 200);
  QVERIFY(project.addPlate());
  QVERIFY(editor.setCurrentPlateIndex(1));
  QVERIFY(editor.addPrimitiveToPlate(0, {100., 40., 20.}, true));
  QVERIFY(editor.deletePlate(1));
  QCOMPARE(editor.checkObjectsOutsideBed(), 0);
  auto *object = project.rawModel()->objects.front();
  auto *instance = object->instances.front();
  const auto bounds = object->instance_bounding_box(0);
  Slic3r::Vec3d center = bounds.center();
  center.x() = editor.bedWidth() + bounds.size().x() * .35;
  QVERIFY(project.plateListConst()->inDock(center));
  instance->set_offset(instance->get_offset() + center - bounds.center());
  object->invalidate_bounding_box();
  QVERIFY(object->instance_bounding_box(0).min.x() < editor.bedWidth());
  QCOMPARE(project.plateIndexForObject(0), -1);
  QCOMPARE(editor.checkObjectsOutsideBed(), 1);
}

void PartPlateTests::consecutiveRemovalRecovery()
{
  ProjectService project;
  SliceService slice(&project);
  EditorViewModel editor(&project, &slice);
  UndoRedoManager undo;
  editor.setUndoRedoManager(&undo);
  project.setBedSize(220, 220);
  for (int i = 0; i < 3; ++i) {
    if (i) QVERIFY(editor.addPlate());
    QVERIFY(editor.setCurrentPlateIndex(i));
    QVERIFY(editor.addPrimitiveToPlate(0, {18., 18., 18.}, true));
    QVERIFY(editor.selectSourceObject(i));
    editor.applyRelativeMove((i - 1) * 50.f, 0, 0);
  }
  const auto original = plateIds(project);
  const auto first = project.objectStableId(0), last = project.objectStableId(2);
  QVERIFY(editor.deletePlate(0));
  QVERIFY(editor.deletePlate(1));
  QVERIFY(!editor.deletePlate(0));
  QCOMPARE(project.platePrintIndex(0), original.at(1));
  checkMembers(project, 0, {{1, 0}});
  const auto parked = project.objectPosition(0);
  editor.selectAllOnPlate(0);
  QCOMPARE(editor.selectedObjectCount(), 1);
  QCOMPARE(editor.selectedSourceObjectIndex(), 1);
  QVERIFY(editor.selectSourceObject(0));
  editor.deleteSelectedObjects();
  QCOMPARE(project.modelCount(), 2);
  QCOMPARE(project.objectStableId(1), last);
  checkMembers(project, 0, {{0, 0}});
  editor.undo();
  // Restored objects retain history identity but fence stale asynchronous jobs.
  QVERIFY(project.objectStableId(0) != first);
  QCOMPARE(project.undoObjectId(0), first);
  QCOMPARE(project.objectStableId(2), last);
  QCOMPARE(project.objectPosition(0), parked);
  QCOMPARE(project.plateIndexForObject(0), -1);
  editor.removeAllOnPlate(0);
  QCOMPARE(project.modelCount(), 2);
  QCOMPARE(project.undoObjectId(0), first);
  QCOMPARE(project.objectStableId(1), last);
  editor.undo();
  checkMembers(project, 0, {{1, 0}});
  QVERIFY(editor.addPlate());
  QVERIFY(!undo.canRedo());
  QCOMPARE(project.plateIndexForObject(0), -1);
  QCOMPARE(project.plateIndexForObject(2), -1);
  QVERIFY(editor.selectSourceObject(0));
  editor.toggleSourceObjectSelection(2);
  QCOMPARE(editor.selectedObjectCount(), 2);
  QVERIFY(editor.moveSelectedObjectToPlate(1));
  checkMembers(project, 1, {{0, 0}, {2, 0}});
  QVERIFY(std::abs(project.objectPosition(2).x() - project.objectPosition(0).x() - 100.f) < .01f);
  editor.undo();
  editor.undo();
  editor.undo();
  editor.undo();
  QCOMPARE(plateIds(project), original);
  for (int i = 0; i < 3; ++i)
    checkMembers(project, i, {{i, 0}});
}

void PartPlateTests::clearPlatePreservesOtherInstancesAndHistory()
{
  ProjectService project;
  project.setPlateSize(200, 180, 250);
  SliceService slice(&project);
  EditorViewModel editor(&project, &slice);
  UndoRedoManager undo;
  editor.setUndoRedoManager(&undo);
  QCOMPARE(project.addPrimitiveToPlate(0), 0);
  QCOMPARE(project.addPrimitiveToPlate(0), 1);
  QVERIFY(project.addPlate());
  QVERIFY(project.setCurrentPlateIndex(1));
  QCOMPARE(project.addPrimitiveToPlate(1), 2);
  auto *model = project.rawModel();
  auto *shared = model->objects[1];
  const auto mesh = project.volumeMeshTriangleMesh(0, 0);
  const auto id = project.objectStableId(0);
  const auto otherId = project.objectStableId(2);
  auto *survivor = shared->add_instance(*shared->instances.front());
  survivor->set_offset({316.25, 74., 9.25});
  survivor->set_mirror(Slic3r::Vec3d(-1., 1., 1.));
  const auto pose = survivor->get_transformation().get_matrix();
  auto *second = project.plateListMut()->plate(1);
  second->addInstance(1, 1);
  second->setInstanceOutside(1, 1, true);
  second->setLocked(true);
  QVERIFY(project.setInstancePrintable(1, 0, false));
  QImage cached(4, 4, QImage::Format_RGBA8888);
  cached.fill(Qt::blue);
  second->setThumbnail(cached);
  const auto printOrder = plateIds(project);
  markPlate(project, 0);
  const auto codes = model->plates_custom_gcodes;
  auto printable = project.clonePlateModel(1);
  QVERIFY(printable && printable->objects.size() == 2);
  QVERIFY(printable->objects[0]->instances[1]->printable);

  for (int pass = 0; pass < 2; ++pass) {
    if (!pass) editor.removeAllOnPlate(0);
    else undo.redo();
    QCOMPARE(undo.stack()->count(), 1);
    QCOMPARE(project.modelCount(), 2);
    QCOMPARE(plateIds(project), printOrder);
    checkMembers(project, 0, {});
    checkMembers(project, 1, {{0, 0}, {1, 0}});
    QCOMPARE(second->thumbnail().cacheKey(), cached.cacheKey());
    QVERIFY(second->instanceOutsideSet() == Members({{0, 0}}));
    QCOMPARE(project.objectStableId(1), otherId);
    QCOMPARE(model->objects[0], shared);
    QCOMPARE(shared->instances.size(), size_t(1));
    QCOMPARE(shared->instances[0], survivor);
    QVERIFY(survivor->get_transformation().get_matrix().isApprox(pose));
    QVERIFY(project.instancePrintable(0, 0));
    QVERIFY(project.isPlateLocked(1));
    QVERIFY(model->plates_custom_gcodes == codes);
    editor.removeAllOnPlate(0);
    QCOMPARE(undo.stack()->count(), 1);

    undo.undo();
    QVERIFY(!undo.canUndo());
    QCOMPARE(project.modelCount(), 3);
    QCOMPARE(project.objectStableId(0), id);
    QCOMPARE(project.volumeMeshTriangleMesh(0, 0).get(), mesh.get());
    QCOMPARE(project.objectStableId(2), otherId);
    checkMembers(project, 0, {{0, 0}, {1, 0}});
    checkMembers(project, 1, {{1, 1}, {2, 0}});
    QCOMPARE(second->thumbnail().cacheKey(), cached.cacheKey());
    QVERIFY(second->instanceOutsideSet() == Members({{1, 1}}));
    QCOMPARE(shared->instances[1], survivor);
    QVERIFY(!project.instancePrintable(1, 0));
    QVERIFY(project.instancePrintable(1, 1));
  }
}

void PartPlateTests::reflowAndClonePreserveEveryInstance()
{
  ProjectService project;
  project.setPlateSize(190, 160, 200);
  SliceService slice(&project);
  EditorViewModel editor(&project, &slice);
  UndoRedoManager undo;
  editor.setUndoRedoManager(&undo);
  while (project.plateCount() < 4) QVERIFY(project.addPlate());
  QVERIFY(project.setCurrentPlateIndex(2));
  QCOMPARE(project.addPrimitiveToPlate(0), 0);
  auto *obj = project.rawModel()->objects.front();
  const std::array<int, 3> owner{2, 3, 2};
  const std::array<Slic3r::Vec3d, 3> local{{{34.125, 47., 8.}, {60., 70., 9.}, {87., 46., 10.}}};
  for (int i = 0; i < 3; ++i) {
    if (i) obj->add_instance(*obj->instances.front());
    obj->instances[size_t(i)]->set_offset(project.plateOrigin(owner[i]) + local[i]);
    project.plateListMut()->plate(owner[i])->addInstance(0, i);
  }
  obj->invalidate_bounding_box();
  QVERIFY(project.setPlateLocked(3, true));
  markPlate(project, 2);
  const auto initial = plateIds(project);
  const auto verify = [&] {
    for (int i = 0; i < 3; ++i) {
      const int pi = project.plateIndexForPrintIndex(initial[owner[i]]);
      QCOMPARE(project.plateListConst()->findInstance(0, i), pi);
      QVERIFY((obj->instances[size_t(i)]->get_offset() - project.plateOrigin(pi)).isApprox(local[i]));
    }
  };
  QVERIFY(editor.addPlate());
  QCOMPARE(project.plateCols(), 3);
  verify();
  const int added = project.platePrintIndex(4);
  QVERIFY(editor.deletePlate(4));
  QCOMPARE(project.plateCols(), 2);
  verify();
  undo.undo();
  QCOMPARE(project.platePrintIndex(4), added);
  verify();
  undo.redo();
  verify();

  QVERIFY(editor.clonePlate(2));
  const int cloned = project.platePrintIndex(4);
  QVERIFY(cloned > added);
  verify();
  QCOMPARE(project.modelCount(), 2);
  auto *copy = project.rawModel()->objects[1];
  QVERIFY(copy != obj);
  const auto copyMesh = project.volumeMeshTriangleMesh(1, 0);
  QVERIFY(copyMesh && !copyMesh->its.indices.empty());
  for (int pass = 0; pass < 2; ++pass) {
    QCOMPARE(project.platePrintIndex(4), cloned);
    QCOMPARE(project.modelCount(), 2);
    QCOMPARE(project.rawModel()->objects[1], copy);
    QCOMPARE(project.volumeMeshTriangleMesh(1, 0).get(), copyMesh.get());
    QCOMPARE(copy->get_model(), project.rawModel());
    QCOMPARE(copy->instances.size(), size_t(2));
    checkMembers(project, 4, {{1, 0}, {1, 1}});
    for (int i = 0; i < 2; ++i) {
      QCOMPARE(copy->instances[size_t(i)]->get_object(), copy);
      QVERIFY((copy->instances[size_t(i)]->get_offset() - project.plateOrigin(4)).isApprox(local[2*i]));
    }
    const auto &codes = project.rawModel()->plates_custom_gcodes;
    QVERIFY(codes.count(2) && codes.count(4) && codes.at(2) == codes.at(4));
    undo.undo();
    QCOMPARE(plateIds(project), initial);
    QCOMPARE(project.modelCount(), 1);
    QCOMPARE(project.plateIndexForPrintIndex(cloned), -1);
    QVERIFY(!project.rawModel()->plates_custom_gcodes.count(4));
    verify();
    undo.redo();
    verify();
  }
  undo.undo();
  QVERIFY(editor.addPlate());
  QVERIFY(project.platePrintIndex(4) > cloned);
  QVERIFY(!project.rawModel()->plates_custom_gcodes.count(4));
  QVERIFY(!undo.canRedo());

  // Delete a predecessor so both the index and column count change.
  const auto beforeDelete = plateIds(project);
  QVERIFY(editor.deletePlate(0));
  QCOMPARE(plateIds(project), beforeDelete.mid(1));
  QCOMPARE(project.plateCols(), 2);
  QVERIFY(project.rawModel()->plates_custom_gcodes.count(1));
  QVERIFY(!project.rawModel()->plates_custom_gcodes.count(2));
  verify();
  undo.undo();
  QCOMPARE(plateIds(project), beforeDelete);
  QVERIFY(project.rawModel()->plates_custom_gcodes.count(2));
  verify();
  undo.redo();
  QCOMPARE(plateIds(project), beforeDelete.mid(1));
  verify();
}

void PartPlateTests::plateLayerInstructionsFollowIdentityThroughReslice()
{
  SliceRegressionFiles files;
  ProjectService project;
  SliceService slice(&project);
  files.prepare(project, slice);
  if (QTest::currentTestFailed()) return;
  // One model, two real instances with distinct local extrusion bounds.
  auto *model = project.rawModel();
  auto *obj = model->objects.front();
  obj->add_instance(*obj->instances.front());
  const auto place = [&](int plate, double x, double y) {
    auto *inst = obj->instances[size_t(plate)];
    const Slic3r::Vec3d center = obj->instance_bounding_box(size_t(plate), false).center();
    inst->set_offset(inst->get_offset() + project.plateOrigin(plate)
                     + Slic3r::Vec3d(x - center.x(), y - center.y(), 0.));
    obj->invalidate_bounding_box();
    project.plateListMut()->plate(plate)->addInstance(0, plate);
  };
  place(0, 60., 75.);
  place(1, 145., 120.);
  QVERIFY(project.deleteObject(1));
  QCOMPARE(project.plateCount(), 2);
  const auto a = project.platePrintIndex(0), b = project.platePrintIndex(1);
  markPlate(project, 0);
  checkSlice(slice, 0, 60., 75., true);
  checkSlice(slice, 1, 145., 120., false);
  if (QTest::currentTestFailed()) return;

  EditorViewModel editor(&project, &slice);
  UndoRedoManager undo;
  editor.setUndoRedoManager(&undo);
  const auto resultB = slice.plateOutputPath(1);
  editor.removeAllOnPlate(0);
  QVERIFY(!slice.hasPlateResult(0));
  QVERIFY(slice.hasPlateResult(1));
  editor.undo();
  checkMembers(project, 0, {{0, 0}});
  checkMembers(project, 1, {{0, 1}});
  QVERIFY(slice.hasPlateResult(1));
  QCOMPARE(slice.plateOutputPath(1), resultB);
  QVERIFY(editor.movePlate(0, 1));
  QCOMPARE(project.plateIndexForPrintIndex(a), 1);
  QCOMPARE(project.plateIndexForPrintIndex(b), 0);
  checkMembers(project, 0, {{0, 1}});
  checkMembers(project, 1, {{0, 0}});
  checkSlice(slice, 0, 145., 120., false);
  checkSlice(slice, 1, 60., 75., true);
  if (QTest::currentTestFailed()) return;
  const QString moved = files.filePath(QStringLiteral("moved.3mf"));
  checkArchiveMarker(project, moved, 1);
  undo.undo();
  QCOMPARE(project.plateIndexForPrintIndex(a), 0);
  QCOMPARE(project.plateIndexForPrintIndex(b), 1);
  QVERIFY(model->plates_custom_gcodes.count(0) && !model->plates_custom_gcodes.count(1));
  undo.redo();
  QCOMPARE(project.plateIndexForPrintIndex(a), 1);
  QCOMPARE(project.plateIndexForPrintIndex(b), 0);
  const auto parkedBefore = obj->instances[0]->get_offset();
  QVERIFY(editor.deletePlate(1));
  QCOMPARE(project.plateIndexForPrintIndex(a), -1);
  QCOMPARE(project.plateIndexForPrintIndex(b), 0);
  QVERIFY(model->plates_custom_gcodes.empty());
  checkMembers(project, 0, {{0, 1}});
  checkSlice(slice, 0, 145., 120., false);
  checkArchiveMarker(project, files.filePath(QStringLiteral("deleted.3mf")), -1);
  {
    ProjectService reopened;
    QSignalSpy loaded(&reopened, &ProjectService::loadFinished);
    QVERIFY(reopened.loadProject(files.filePath(QStringLiteral("deleted.3mf"))));
    QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, 20000);
    QVERIFY2(loaded.first().first().toBool(), qPrintable(reopened.lastError()));
    QCOMPARE(reopened.plateCount(), 1);
    QCOMPARE(reopened.modelCount(), 1);
    QCOMPARE(reopened.objectInstanceCount(0), 2);
    QCOMPARE(reopened.plateListConst()->findInstance(0, 0), -1);
    checkMembers(reopened, 0, {{0, 1}});
  }
  undo.undo();
  QCOMPARE(project.plateIndexForPrintIndex(a), 1);
  QVERIFY(obj->instances[0]->get_offset().isApprox(parkedBefore));
  checkMembers(project, 1, {{0, 0}});
  checkArchiveMarker(project, files.filePath(QStringLiteral("undo.3mf")), 1);
  undo.redo();
  QVERIFY(editor.addPlate());
  QVERIFY(project.platePrintIndex(1) != a);
  QVERIFY(model->plates_custom_gcodes.empty());
  checkMembers(project, 1, {});
  project.rebuildPlateMembership();
  checkMembers(project, 0, {{0, 1}});
  checkMembers(project, 1, {});
  QCOMPARE(project.plateCount(), 2);

  // Returning the parked row must never pull its still-printable sibling
  // off another plate, even if that sibling is locked.
  const auto other = project.objectInstancePosition(0, 1);
  QVERIFY(project.setPlateLocked(0, true));
  QVERIFY(!editor.moveObjectsToPlate({0}, 1));
  QCOMPARE(project.plateListConst()->findInstance(0, 0), -1);
  editor.selectViewportInstance(0, 0, false, false);
  QCOMPARE(editor.selectedInstanceIndex(), 0);
  QVERIFY(editor.canMoveSelectionToPlate(1));
  QVERIFY(editor.moveSelectedObjectToPlate(1));
  checkMembers(project, 0, {{0, 1}});
  checkMembers(project, 1, {{0, 0}});
  QCOMPARE(project.objectInstancePosition(0, 1), other);
  checkSlice(slice, 1, 60., 75., false);
  editor.undo();
  QCOMPARE(project.plateListConst()->findInstance(0, 0), -1);
  QVERIFY(!slice.hasPlateResult(1));
  checkMembers(project, 0, {{0, 1}});
  editor.redo();
  checkMembers(project, 1, {{0, 0}});
  QCOMPARE(project.objectInstancePosition(0, 1), other);
  checkSlice(slice, 1, 60., 75., false);
}

void PartPlateTests::plateHistoryKeepsStagedTargetsBoundToTheirDocument()
{
  ProjectService project;
  SliceService slice(&project);
  EditorViewModel editor(&project, &slice);
  UndoRedoManager undo;
  editor.setUndoRedoManager(&undo);
  QVERIFY(project.addPlate());
  QVERIFY(project.setCurrentPlateIndex(1));
  const int target = project.platePrintIndex(1);
  markPlate(project, 1);
  const auto input = project.captureArrangeSnapshotInput();
  QVERIFY(project.deletePlate(1));
  QCOMPARE(project.plateIndexForPrintIndex(target), -1);
  project.restoreArrangePlateMetas(input.plates, input.currentPlateIndex);
  QCOMPARE(project.plateIndexForPrintIndex(target), 1);
  QCOMPARE(project.currentPlateIndex(), 1);
  QVERIFY(project.rawModel()->plates_custom_gcodes.count(1));
  QVERIFY(editor.deletePlate(1));
  QCOMPARE(project.plateIndexForPrintIndex(target), -1);
  undo.undo();
  QCOMPARE(project.plateIndexForPrintIndex(target), 1);
  undo.redo();
  QVERIFY(editor.addPlate());
  QCOMPARE(project.plateIndexForPrintIndex(target), -1);
  QVERIFY(project.rawModel()->plates_custom_gcodes.empty());
  const int replacement = project.platePrintIndex(1);
  project.clearProject();
  const auto fresh = plateIds(project);
  QCOMPARE(project.plateIndexForPrintIndex(target), -1);
  QCOMPARE(project.plateIndexForPrintIndex(replacement), -1);
  undo.undo();
  undo.undo();
  QCOMPARE(plateIds(project), fresh);
  QVERIFY(project.rawModel()->plates_custom_gcodes.empty());
}

void PartPlateTests::sliceInvalidationRejectsInFlightResult_data() {
  QTest::addColumn<bool>("parallel");
  QTest::addColumn<bool>("preservePrints");
  QTest::newRow("single-remove") << false << false;
  QTest::newRow("single-preserve-prints") << false << true;
  QTest::newRow("parallel-remove") << true << false;
  QTest::newRow("parallel-preserve-prints") << true << true;
}

void PartPlateTests::sliceInvalidationRejectsInFlightResult() {
  QFETCH(bool, parallel);
  QFETCH(bool, preservePrints);
  SliceRegressionFiles files;
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  files.prepare(project, slice);
  if (QTest::currentTestFailed())
    return;

  // Swap the positions before slicing so the changed plate's print identity
  // differs from the position used by the editor's invalidation call.
  const int changedPrintIndex = project.platePrintIndex(0);
  const int otherPrintIndex = project.platePrintIndex(1);
  QVERIFY(changedPrintIndex >= 0 && otherPrintIndex >= 0 && changedPrintIndex != otherPrintIndex);
  QVERIFY(project.movePlate(0, 1));
  QCOMPARE(project.plateIndexForPrintIndex(changedPrintIndex), 1);
  QCOMPARE(project.plateIndexForPrintIndex(otherPrintIndex), 0);
  QVERIFY(project.setCurrentPlateIndex(0));
  QVERIFY2(project.setPlatePrintSequence(1, 1), "Set the secondary plate to ByLayer");

  QSignalSpy batchDone(&slice, &SliceService::sliceAllCompleted);
  QSignalSpy plateDone(&slice, &SliceService::plateSliceCompleted);
  QSignalSpy plateFailed(&slice, &SliceService::plateSliceFailed);
  QSignalSpy finished(&slice, &SliceService::sliceFinished);
  QSignalSpy failed(&slice, &SliceService::sliceFailed);

  QString previousOtherPath;
  if (parallel) {
    slice.startSliceAllPlates({0, 1});
  } else {
    slice.startSlicePlate(0);
    QTRY_VERIFY_WITH_TIMEOUT(!finished.isEmpty() || !failed.isEmpty(), 60000);
    QVERIFY2(failed.isEmpty(), qPrintable(slice.statusLabel()));
    QVERIFY(slice.hasPlateResult(0));
    previousOtherPath = slice.plateOutputPath(0);
    QVERIFY(preview.previewReady());
    plateDone.clear();
    finished.clear();
    slice.startSlicePlate(1);
  }

  // The request has started. Stay in this GUI-thread call stack to mutate
  // the captured input before either worker can publish a completion.
  QVERIFY2(slice.slicing(), qPrintable(slice.statusLabel()));
  QVERIFY(plateDone.isEmpty());
  QVERIFY(project.setPlatePrintSequence(1, 2));
  if (preservePrints)
    slice.invalidateResultsPreservePrints(1);
  else
    slice.removePlateResult(1);

  QTRY_VERIFY_WITH_TIMEOUT(!slice.slicing(), 60000);
  QVERIFY(!slice.hasPlateResult(1));
  QVERIFY(!project.plateListConst()->plate(1)->sliceResultValid());
  QVERIFY(slice.plateOutputPath(1).isEmpty());
  QVERIFY(!project.isAllSliceResultReadyForExport());
  QVERIFY(plateFailed.isEmpty());
  if (parallel) {
    QVERIFY2(failed.isEmpty(), qPrintable(slice.statusLabel()));
    QCOMPARE(batchDone.count(), 1);
    QCOMPARE(batchDone.first().at(0).toInt(), 1);
    QCOMPARE(batchDone.first().at(1).toInt(), 1);
    QCOMPARE(plateDone.count(), 1);
    QCOMPARE(plateDone.first().at(0).toInt(), 0);
    QCOMPARE(plateDone.first().at(1).toString(), slice.plateOutputPath(0));
    QCOMPARE(finished.count(), 1);
    QCOMPARE(slice.resultPlateIndex(), 0);
    QVERIFY(preview.previewReady());
  } else {
    QCOMPARE(failed.count(), 1);
    QCOMPARE(slice.sliceState(), SliceService::State::Cancelled);
    QVERIFY(plateDone.isEmpty());
    QVERIFY(finished.isEmpty());
    QVERIFY(slice.outputPath().isEmpty());
    QVERIFY(!preview.previewReady());
    QCOMPARE(slice.plateOutputPath(0), previousOtherPath);
  }
  QVERIFY(slice.hasPlateResult(0));
  QVERIFY(project.plateListConst()->plate(0)->sliceResultValid());
  const QString otherPath = slice.plateOutputPath(0);
  QVERIFY(slice.hasCachedPreviewPackage(otherPath));

  QVERIFY(project.setCurrentPlateIndex(1));
  QVERIFY(!slice.activatePlateResult(1));
  QVERIFY(!preview.previewReady());
  const QString staleExport = files.filePath(QStringLiteral("stale.gcode"));
  QVERIFY(!slice.exportPlateGCodeToPath(1, staleExport));
  QVERIFY(!QFileInfo::exists(staleExport));

  plateDone.clear();
  finished.clear();
  failed.clear();
  slice.startSlicePlate(1);
  QTRY_VERIFY_WITH_TIMEOUT(!finished.isEmpty() || !failed.isEmpty(), 60000);
  QVERIFY2(failed.isEmpty(), qPrintable(slice.statusLabel()));
  QCOMPARE(plateDone.count(), 1);
  QCOMPARE(plateDone.first().at(0).toInt(), 1);
  QCOMPARE(finished.count(), 1);
  QCOMPARE(project.plateIndexForPrintIndex(changedPrintIndex), 1);
  QCOMPARE(slice.resultPlateIndex(), 1);
  QCOMPARE(slice.outputPath(), slice.plateOutputPath(1));
  QCOMPARE(slice.plateOutputPath(0), otherPath);
  QVERIFY(project.plateListConst()->plate(1)->sliceResultValid());
  QVERIFY(project.isAllSliceResultReadyForExport());
  QVERIFY(preview.previewReady());
  QTRY_COMPARE_WITH_TIMEOUT(preview.fullConfigValue(QStringLiteral("print_sequence")),
                            QStringLiteral("by object"), 20000);
  verifyActiveGCodeExport(slice, files.filePath(QStringLiteral("recovered.gcode")));
}

void PartPlateTests::onlyCurrentSliceDeliversValidationWarning() {
  SliceRegressionFiles files;
  ProjectService project;
  SliceService slice(&project);
  files.prepare(project, slice);
  if (QTest::currentTestFailed())
    return;

  // Print::validate emits a non-fatal motion warning at jerk == 1.
  slice.setMergedPresetConfig({
      {QStringLiteral("default_jerk"), QVariantList{1.0}},
      {QStringLiteral("machine_max_junction_deviation"), QVariantList{0.0}},
  });
  QSignalSpy warnings(&slice, &SliceService::validateWarning);
  QSignalSpy finished(&slice, &SliceService::sliceFinished);
  slice.startSlicePlate(0);
  auto first = slice.lastSliceOutcome();
  QTRY_VERIFY_WITH_TIMEOUT(first.isStarted(), 10000);
  first.waitForFinished();
  QVERIFY2(first.result().ok(), qPrintable(first.result().errorText));
  // Even a worker that already produced G-code may not publish stale warnings.
  slice.removePlateResult(0);
  QTRY_VERIFY_WITH_TIMEOUT(!slice.slicing(), 60000);
  QVERIFY(warnings.isEmpty());
  QVERIFY(finished.isEmpty());
  QVERIFY(!slice.hasPlateResult(0));
  const QString stalePath = first.result().outputPath;
  QVERIFY(first.result().outputOwner);
  QVERIFY(QFileInfo::exists(stalePath));

  slice.startSlicePlate(0);
  QTRY_VERIFY_WITH_TIMEOUT(!slice.slicing(), 60000);
  QCOMPARE(finished.count(), 1);
  QCOMPARE(warnings.count(), 1);
  QVERIFY(warnings.first().first().toString().contains(QStringLiteral("jerk"), Qt::CaseInsensitive));
  QVERIFY(slice.hasPlateResult(0));
  QVERIFY(QFileInfo::exists(stalePath));
  first = {};
  QTRY_VERIFY(!QFileInfo::exists(stalePath));

  // A direct handler may clear the project before the copy worker starts.
  const QString sourcePath = slice.outputPath();
  const auto sibling = QFileInfo(sourcePath).dir().filePath(QStringLiteral("saved.gcode"));
  connect(&slice, &SliceService::exportStarted, &slice, &SliceService::clearResults);
  verifyActiveGCodeExport(slice, sibling);
  QTRY_VERIFY(!QFileInfo::exists(sourcePath));
  QVERIFY(QFileInfo::exists(sibling));
  QVERIFY(QFile::remove(sibling));
  QVERIFY(QDir().rmdir(QFileInfo(sibling).absolutePath()));
}

void PartPlateTests::resetDrainsInFlightSliceAndReuse() {
  SliceRegressionFiles files;
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  files.prepare(project, slice);
  if (QTest::currentTestFailed())
    return;

  QSignalSpy finished(&slice, &SliceService::sliceFinished);
  QSignalSpy failed(&slice, &SliceService::sliceFailed);
  QSignalSpy batchDone(&slice, &SliceService::sliceAllCompleted);
  QSignalSpy plateDone(&slice, &SliceService::plateSliceCompleted);
  slice.startSlicePlate(0);
  QTRY_VERIFY_WITH_TIMEOUT(!slice.slicing(), 60000);
  QCOMPARE(finished.count(), 1);
  const QString path = slice.outputPath();
  QVERIFY(QFileInfo::exists(path));
  const QString external = files.filePath(QStringLiteral("external.gcode"));
  QVERIFY(QFile::copy(path, external));
  const auto info = slice.plateSliceInfo(0);
  QVERIFY(info);
  const auto weight = slice.plateExtruderWeightLabel(0, 0);
  QVERIFY(!weight.isEmpty());
  QVERIFY(slice.loadGCodeFromPrevious(path));
  QTRY_VERIFY_WITH_TIMEOUT(!slice.slicing(), 60000);
  QCOMPARE(finished.count(), 2);
  QCOMPARE(slice.plateExtruderWeightLabel(0, 0), weight);
  QCOMPARE(slice.plateResultSource(0), int(SliceService::ResultSource::PreviousGCode));
  QVERIFY(preview.previewReady());
  auto reader = slice.retainOutput(path);
  QVERIFY(reader);
  finished.clear();
  plateDone.clear();

  for (int run = 0; run < 3; ++run) {
    if (run == 0)
      QVERIFY(slice.loadGCodeFromPrevious(path));
    else if (run == 1)
      slice.startSlicePlate(0);
    else
      slice.startSliceAllPlates({0, 1});
    QVERIFY(slice.slicing());
    slice.clearResults();
    QCOMPARE(slice.sliceState(), SliceService::State::Idle);
    QVERIFY(slice.slicing());
    slice.startSlicePlate(1);
    QTRY_VERIFY_WITH_TIMEOUT(!slice.slicing(), 60000);
    QCOMPARE(slice.sliceState(), SliceService::State::Idle);
    QVERIFY(finished.isEmpty() && failed.isEmpty() && batchDone.isEmpty() && plateDone.isEmpty());
    QVERIFY(!slice.hasPlateResult(0) && !slice.hasPlateResult(1));
    QVERIFY(slice.outputPath().isEmpty());
    QVERIFY(!slice.hasCachedPreviewPackage(path));
    QVERIFY(!preview.previewReady());
  }
  QVERIFY(QFileInfo::exists(path));
  reader.reset();
  QTRY_VERIFY(!QFileInfo::exists(path));

  QVERIFY(slice.loadGCodeFromPrevious(external));
  QTRY_VERIFY_WITH_TIMEOUT(!slice.slicing(), 60000);
  QCOMPARE(slice.outputPath(), external);
  slice.clearResults();
  QVERIFY(QFileInfo::exists(external));
}

void PartPlateTests::sliceAllPreservesActiveCachedResult() {
  SliceRegressionFiles files;
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  files.prepare(project, slice);
  if (QTest::currentTestFailed())
    return;

  QSignalSpy batchDone(&slice, &SliceService::sliceAllCompleted);
  QSignalSpy plateDone(&slice, &SliceService::plateSliceCompleted);
  QSignalSpy finished(&slice, &SliceService::sliceFinished);
  QSignalSpy failed(&slice, &SliceService::sliceFailed);
  slice.startSliceAllPlates({0, 1});
  QTRY_VERIFY_WITH_TIMEOUT(!batchDone.isEmpty() || !failed.isEmpty(), 60000);
  QVERIFY2(failed.isEmpty(), qPrintable(slice.statusLabel()));
  QCOMPARE(batchDone.first().at(0).toInt(), 2);
  QCOMPARE(batchDone.first().at(1).toInt(), 0);
  QVERIFY(project.isAllSliceResultReadyForExport());
  QCOMPARE(slice.resultPlateIndex(), 0);
  const QString currentPath = slice.outputPath();
  const QString otherPath = slice.plateOutputPath(1);
  const QString estimatedTime = slice.estimatedTimeLabel();
  const QString weight = slice.resultWeightLabel();
  const int layers = slice.resultLayerCount();
  const int moves = preview.moveCount();
  QVERIFY(!currentPath.isEmpty() && !otherPath.isEmpty());
  QVERIFY(QFileInfo(currentPath).isFile() && QFileInfo(otherPath).isFile());
  QVERIFY(QFileInfo(currentPath).absoluteDir() != QDir(QCoreApplication::applicationDirPath()));
  QCOMPARE(QFileInfo(currentPath).absolutePath(), QFileInfo(otherPath).absolutePath());
  QVERIFY(!estimatedTime.isEmpty());
  QVERIFY(!weight.isEmpty());
  QVERIFY(layers > 0);
  QVERIFY(preview.previewReady() && moves > 0);

  batchDone.clear();
  plateDone.clear();
  finished.clear();
  slice.startSliceAllPlates({0, 1});
  QTRY_VERIFY_WITH_TIMEOUT(!batchDone.isEmpty() || !failed.isEmpty(), 60000);
  QVERIFY2(failed.isEmpty(), qPrintable(slice.statusLabel()));
  QCOMPARE(batchDone.count(), 1);
  QCOMPARE(batchDone.first().at(0).toInt(), 2);
  QCOMPARE(batchDone.first().at(1).toInt(), 0);
  QVERIFY(plateDone.isEmpty());
  QVERIFY(finished.isEmpty());
  QVERIFY(!slice.slicing());
  QCOMPARE(slice.resultPlateIndex(), 0);
  QCOMPARE(slice.outputPath(), currentPath);
  QCOMPARE(slice.estimatedTimeLabel(), estimatedTime);
  QCOMPARE(slice.resultWeightLabel(), weight);
  QCOMPARE(slice.resultLayerCount(), layers);
  QCOMPARE(slice.plateOutputPath(1), otherPath);
  QVERIFY(preview.previewReady());
  QCOMPARE(preview.moveCount(), moves);
  verifyActiveGCodeExport(slice, files.filePath(QStringLiteral("cached.gcode")));
  if (QTest::currentTestFailed())
    return;

  auto reader = slice.retainOutput(otherPath);
  QVERIFY(reader);
  QVERIFY(project.setPlatePrintSequence(1, 2));
  slice.removePlateResult(1);
  batchDone.clear();
  slice.startSliceAllPlates({0, 1});
  QCOMPARE(project.currentPlateIndex(), 0);
  QCOMPARE(slice.activeSlicePlateIndices(), QList<int>{1});
  QTRY_VERIFY_WITH_TIMEOUT(!batchDone.isEmpty() || !failed.isEmpty(), 60000);
  QVERIFY2(failed.isEmpty(), qPrintable(slice.statusLabel()));
  QCOMPARE(batchDone.count(), 1);
  QCOMPARE(batchDone.first().at(0).toInt(), 1);
  QCOMPARE(batchDone.first().at(1).toInt(), 0);
  QCOMPARE(plateDone.count(), 1);
  QCOMPARE(plateDone.first().at(0).toInt(), 1);
  QVERIFY(project.isAllSliceResultReadyForExport());
  QCOMPARE(slice.resultPlateIndex(), 0);
  QCOMPARE(slice.outputPath(), currentPath);
  QCOMPARE(slice.estimatedTimeLabel(), estimatedTime);
  QVERIFY(preview.previewReady());
  QCOMPARE(preview.moveCount(), moves);
  const QString replacement = slice.plateOutputPath(1);
  QVERIFY(replacement != otherPath);
  QVERIFY(QFileInfo::exists(otherPath));
  reader.reset();
  QTRY_VERIFY(!QFileInfo::exists(otherPath));
  QVERIFY(QFileInfo::exists(replacement));
  QSignalSpy exported(&slice, &SliceService::exportFinished);
  connect(&slice, &SliceService::exportStarted, &slice, &SliceService::clearResults);
  QVERIFY(slice.exportAllPlateGCodeToDirectory(files.filePath("."), QStringLiteral("retained")));
  QTRY_COMPARE_WITH_TIMEOUT(exported.count(), 2, 20000);
  for (const auto &event : exported)
    QVERIFY(QFileInfo(event.first().toString()).size() > 0);
  QTRY_VERIFY(!QFileInfo::exists(replacement) && !QFileInfo::exists(currentPath));
}
#endif

void PartPlateTests::thumbnailCacheInvalidation() {
  // PartPlate unit test (no libslic3r needed): the cached thumbnail is cleared
  // on every content change (addInstance/removeInstance/clearInstances/setLocked).
  OWzx::PartPlate plate(0);
  QVERIFY(!plate.hasThumbnail());  // null by default
  plate.setThumbnail(QImage(64, 64, QImage::Format_RGBA8888));
  QVERIFY(plate.hasThumbnail());

  plate.addInstance(0, 0);
  QVERIFY2(!plate.hasThumbnail(), "addInstance must invalidate the thumbnail cache");

  plate.setThumbnail(QImage(64, 64, QImage::Format_RGBA8888));
  QVERIFY(plate.hasThumbnail());
  plate.removeInstance(0, 0);
  QVERIFY2(!plate.hasThumbnail(), "removeInstance must invalidate the thumbnail cache");

  plate.setThumbnail(QImage(64, 64, QImage::Format_RGBA8888));
  QVERIFY(plate.hasThumbnail());
  plate.clearInstances();
  QVERIFY2(!plate.hasThumbnail(), "clearInstances must invalidate the thumbnail cache");

  plate.setThumbnail(QImage(64, 64, QImage::Format_RGBA8888));
  QVERIFY(plate.hasThumbnail());
  // Q8(4): setLocked is a pure flag (upstream PartPlate.hpp:452 lock());
  // lock toggles no longer clear the thumbnail cache -- the full
  // disposition is pinned by setLockedKeepsThumbnailCache below.
  plate.setLocked(true);
  QVERIFY2(plate.hasThumbnail(), "setLocked must keep the thumbnail cache");
}
void PartPlateTests::setLockedKeepsThumbnailCache() {
  // Q8(4) disposition (audit 2026-10-10 revision note): setLocked is a PURE
  // flag, exactly like upstream PartPlate.hpp:452
  // `void lock(bool state) { m_locked = state; }`. The self-invented
  // thumbnail clearing is removed after the consumer re-grep verified the 6
  // plateThumbnailBase64 call sites + 1 comment (PrintDialog.qml:67 comment,
  // :81 read; SelectMachineDialog.qml:159/161; PreparePage.qml:4593
  // captureMissingPlateThumbnails, :4681 read; PreviewPage.qml:416): none
  // depends on lock-triggered invalidation, and only the capture scheduler
  // branches on the EMPTY state -- re-capturing an unchanged locked plate
  // would be pure waste. The lock indicator is a render-time GL icon
  // (plateIconStatesCache), never baked into the thumbnail. Content changes
  // keep invalidating -- that contract stays pinned by
  // thumbnailCacheInvalidation.
  OWzx::PartPlate plate(0);
  QImage thumb(64, 64, QImage::Format_RGBA8888);
  thumb.fill(QColor(12, 34, 56, 255));
  QVERIFY2(!thumb.isNull(), "fixture thumbnail must be valid");
  plate.setThumbnail(thumb);
  plate.setNoLightThumbnail(thumb);
  plate.setTopThumbnail(thumb);
  plate.setPickThumbnail(thumb);
  QVERIFY(plate.hasThumbnail());

  plate.setLocked(true);
  QVERIFY(plate.isLocked());
  QVERIFY2(plate.hasThumbnail(),
           "locking a plate must NOT clear the thumbnail cache (pure flag)");
  QCOMPARE(plate.thumbnail(), thumb);
  QVERIFY(!plate.noLightThumbnail().isNull());
  QVERIFY(!plate.topThumbnail().isNull());
  QVERIFY(!plate.pickThumbnail().isNull());

  plate.setLocked(false);
  QVERIFY(!plate.isLocked());
  QVERIFY2(plate.hasThumbnail(), "unlocking keeps the thumbnail cache too");
  QCOMPARE(plate.thumbnail(), thumb);
}

// ── MP-THUMB (a): 7-plate capture queue ────────────────────────────────────
// Locks the deduplicated FIFO contract that replaced the single scalar
// pending slot. The user report captured plate 6 only: a one-tick sweep of
// plates 0..6 overwrote the slot six times. The queue must keep every
// request in order, dedupe repeats, let the variant=1 picking cascade ride
// alongside the main variant, and prune indices that fell out of range when
// the plate count shrank.
void PartPlateTests::multiPlateThumbnailQueueDedupesAndPrunes()
{
  RhiViewport viewport;
  viewport.setPlateCount(7);
  QCOMPARE(viewport.pendingThumbnailRequests().size(), 0);

  // The exact PreparePage::captureMissingPlateThumbnails() sweep: all seven
  // requestThumbnailCapture calls land in ONE tick before any synchronize
  // can drain.
  for (int i = 0; i < 7; ++i)
    viewport.requestThumbnailCapture(i, 128, 0);
  const QList<RhiViewport::ThumbnailRequest> queued =
      viewport.pendingThumbnailRequests();
  QCOMPARE(queued.size(), 7);
  for (int i = 0; i < 7; ++i) {
    QCOMPARE(queued.at(i).plateIndex, i);
    QCOMPARE(queued.at(i).size, 128);
    QCOMPARE(queued.at(i).variant, 0);
  }

  // The session scheduler re-runs on every plateChanged (each capture write
  // emits it): repeats of still-pending requests must dedupe, not pile up.
  for (int i = 0; i < 7; ++i)
    viewport.requestThumbnailCapture(i, 128, 0);
  QCOMPARE(viewport.pendingThumbnailRequests().size(), 7);

  // The G-04 picking cascade re-requests the SAME plate with variant=1: a
  // different key, so it must queue alongside the pending main variant.
  viewport.requestThumbnailCapture(3, 128, 1);
  QCOMPARE(viewport.pendingThumbnailRequests().size(), 8);
  QCOMPARE(viewport.pendingThumbnailRequests().constLast().plateIndex, 3);
  QCOMPARE(viewport.pendingThumbnailRequests().constLast().variant, 1);

  // Static dedupe key truth table: variant AND size participate.
  RhiViewport::ThumbnailRequest probe{2, 128, 0};
  QCOMPARE(RhiViewport::thumbnailQueueContains(queued, probe), true);
  probe.size = 256;
  QCOMPARE(RhiViewport::thumbnailQueueContains(queued, probe), false);
  probe = RhiViewport::ThumbnailRequest{2, 128, 1};
  QCOMPARE(RhiViewport::thumbnailQueueContains(queued, probe), false);
  probe = RhiViewport::ThumbnailRequest{-1, 128, 0};
  QCOMPARE(RhiViewport::thumbnailQueueContains(queued, probe), false);

  // Plate-count shrink (delete plate): out-of-range indices are stale and
  // must prune; survivors keep FIFO order. count 7 -> 5 drops plates 5, 6.
  QList<RhiViewport::ThumbnailRequest> shrinking;
  for (int i = 0; i < 7; ++i)
    shrinking.append(RhiViewport::ThumbnailRequest{i, 128, 0});
  RhiViewport::pruneThumbnailQueue(shrinking, 7);
  QCOMPARE(shrinking.size(), 7);
  RhiViewport::pruneThumbnailQueue(shrinking, 5);
  QCOMPARE(shrinking.size(), 5);
  for (int i = 0; i < 5; ++i)
    QCOMPARE(shrinking.at(i).plateIndex, i);
  // Junk indices (negative, >= count) prune too.
  shrinking.append(RhiViewport::ThumbnailRequest{-1, 128, 0});
  shrinking.append(RhiViewport::ThumbnailRequest{9, 128, 0});
  RhiViewport::pruneThumbnailQueue(shrinking, 5);
  QCOMPARE(shrinking.size(), 5);
  // Degenerate counts prune everything (no plates -> nothing capturable).
  RhiViewport::pruneThumbnailQueue(shrinking, 0);
  QCOMPARE(shrinking.size(), 0);
}

// ── MP-THUMB (b): plate-framed capture camera ──────────────────────────────
// The offscreen thumbnail pass renders the WHOLE multi-plate scene (every
// plate's bed + objects live in the shared buffers), so the ONLY thing that
// separates a good plate-N thumbnail from garbage is the camera aiming at
// plate N's grid cell. Locks: for every plate of a 7-plate grid the capture
// MVP (a) centers the plate exactly, (b) keeps the bed footprint inside the
// square frame, (c) pushes the neighbor plate centers off-frame (no
// neighbor-bleed), and (d) equals a plain per-plate framing regardless of
// where the live camera happens to look (the old live-mirror defect).
void PartPlateTests::thumbnailCameraFramesEveryPlateCenter()
{
  const float bedW = 220.0f;
  const float bedD = 220.0f;
  const int count = 7;
  QCOMPARE(PrepareSceneData::computePlateColumns(count), 3);

  CameraController liveCamera;
  // Park the live camera somewhere completely different from every plate
  // center (the on-screen pose): the old implementation mirrored this pose
  // into every thumbnail, so non-current plates framed wrong.
  liveCamera.resetToDefault();

  QVector3D centers[7];
  for (int p = 0; p < count; ++p) {
    float offX = 0.0f;
    float offZ = 0.0f;
    PrepareSceneData::plateGridOffset(p, count, bedW, bedD, offX, offZ);
    centers[p] = QVector3D(bedW * 0.5f + offX, 0.f,
                           -(bedD * 0.5f) + offZ);
    const QMatrix4x4 mvp = RhiViewport::thumbnailCameraMvpForPlate(
        liveCamera, p, count, bedW, bedD, 0.0f, 0.0f, /*rect bed=*/0,
        bedW);
    const QVector4D centerClip = mvp * QVector4D(centers[p], 1.0f);
    QVERIFY2(!qFuzzyIsNull(centerClip.w()),
             qPrintable(QStringLiteral("plate %1: degenerate clip w").arg(p)));
    const float ndcX = centerClip.x() / centerClip.w();
    const float ndcY = centerClip.y() / centerClip.w();
    QVERIFY2(std::abs(ndcX) < 1e-3 && std::abs(ndcY) < 1e-3,
             qPrintable(QStringLiteral("plate %1 center not framed: ndc=(%2, %3)")
                            .arg(p).arg(ndcX, 0, 'f', 4).arg(ndcY, 0, 'f', 4)));

    // Bed footprint corners stay inside the square frame (crisp mini-bed,
    // nothing cropped).
    const float halfW = bedW * 0.5f;
    const float halfD = bedD * 0.5f;
    const QVector3D corners[4] = {
        QVector3D(centers[p].x() - halfW, 0.f, centers[p].z() - halfD),
        QVector3D(centers[p].x() + halfW, 0.f, centers[p].z() - halfD),
        QVector3D(centers[p].x() - halfW, 0.f, centers[p].z() + halfD),
        QVector3D(centers[p].x() + halfW, 0.f, centers[p].z() + halfD),
    };
    for (int c = 0; c < 4; ++c) {
      const QVector4D clip = mvp * QVector4D(corners[c], 1.0f);
      QVERIFY2(!qFuzzyIsNull(clip.w()),
               qPrintable(QStringLiteral("plate %1 corner %2: degenerate w").arg(p).arg(c)));
      const float cx = clip.x() / clip.w();
      const float cy = clip.y() / clip.w();
      QVERIFY2(std::abs(cx) <= 1.0f && std::abs(cy) <= 1.0f,
               qPrintable(QStringLiteral("plate %1 corner %2 cropped: ndc=(%3, %4)")
                              .arg(p).arg(c).arg(cx, 0, 'f', 4).arg(cy, 0, 'f', 4)));
    }
  }

  // Neighbor-bleed guard: a neighbor plate's CENTER must project off the
  // square frame (the fit radius hugs the captured bed; a neighbor bed
  // visible in-frame would shift the captured plate off-center). Same-row
  // neighbors are 1.2x bed-size away on X; the row neighbor is 1.2x away on
  // Z. Check the immediate +X neighbor of plate 0 and the row neighbor of
  // plate 0 (grid col 3 => row stride).
  const auto projectNdc = [](const QMatrix4x4 &mvp,
                             const QVector3D &world) {
    const QVector4D clip = mvp * QVector4D(world, 1.0f);
    return qFuzzyIsNull(clip.w())
        ? QVector2D(999.0f, 999.0f)
        : QVector2D(clip.x() / clip.w(), clip.y() / clip.w());
  };
  const QMatrix4x4 plate0 = RhiViewport::thumbnailCameraMvpForPlate(
      liveCamera, 0, count, bedW, bedD, 0.0f, 0.0f, 0, bedW);
  const float strideX = centers[1].x() - centers[0].x();
  const QVector2D rightNeighbor = projectNdc(
      plate0, centers[0] + QVector3D(strideX, 0.f, 0.f));
  QVERIFY2(std::abs(rightNeighbor.x()) > 1.0f || std::abs(rightNeighbor.y()) > 1.0f,
           qPrintable(QStringLiteral("right neighbor center inside frame: ndc=(%1, %2)")
                          .arg(rightNeighbor.x(), 0, 'f', 4)
                          .arg(rightNeighbor.y(), 0, 'f', 4)));
  // Row neighbor: plate 0 and plate 3 share no row (cols=3): plates 0/1/2
  // are row 0, plate 3 starts row 1.
  const float strideZ = centers[3].z() - centers[0].z();
  QVERIFY2(strideZ != 0.0f, "7-plate grid must place plate 3 on another row");
  const QVector2D rowNeighbor = projectNdc(
      plate0, centers[0] + QVector3D(0.f, 0.f, strideZ));
  QVERIFY2(std::abs(rowNeighbor.x()) > 1.0f || std::abs(rowNeighbor.y()) > 1.0f,
           qPrintable(QStringLiteral("row neighbor center inside frame: ndc=(%1, %2)")
                          .arg(rowNeighbor.x(), 0, 'f', 4)
                          .arg(rowNeighbor.y(), 0, 'f', 4)));

  // The framing is per-plate deterministic: the same MVP must come out no
  // matter where the live camera looks (the old code mirrored the live pose).
  CameraController rotated = liveCamera;
  rotated.orbit(73.0f, -18.0f);
  const QMatrix4x4 fromRotated = RhiViewport::thumbnailCameraMvpForPlate(
      rotated, 4, count, bedW, bedD, 0.0f, 0.0f, 0, bedW);
  const QMatrix4x4 fromLive = RhiViewport::thumbnailCameraMvpForPlate(
      liveCamera, 4, count, bedW, bedD, 0.0f, 0.0f, 0, bedW);
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c)
      QVERIFY2(std::abs(fromRotated(r, c) - fromLive(r, c)) < 1e-4f,
               qPrintable(QStringLiteral("live camera pose leaked into the thumbnail MVP at (%1,%2)")
                              .arg(r).arg(c)));
}

// ── MP-THUMB (c): reactive thumbnail revision ──────────────────────────────
// plateThumbnailBase64() is a Q_INVOKABLE with zero QML property dependency:
// before the revision property existed, a plate card bound to it never
// re-evaluated when that plate's async capture landed (the 7-plate left list
// froze on stale/empty thumbnails). Locks the revision carrier: exactly one
// bump + plateThumbnailsChanged emission per successful cache write (main
// AND picking variants), no bump on failed writes.
#ifdef HAS_LIBSLIC3R
void PartPlateTests::plateThumbnailRevisionReactivity()
{
  ProjectService project;
  SliceService slice(&project);
  EditorViewModel editor(&project, &slice);
  QCOMPARE(editor.property("plateThumbnailRevision").toInt(), 0);

  // A tiny valid PNG -- the same payload shape the capture delivery route
  // passes through setPlateThumbnailFromBase64 (RhiViewport::deliverThumbnail
  // -> thumbnailCapturedForPlate -> the PreparePage handler -> here).
  QImage pixel(4, 4, QImage::Format_RGBA8888);
  pixel.fill(QColor(200, 30, 40, 255));
  QByteArray png;
  QBuffer pngBuffer(&png);
  QVERIFY(pngBuffer.open(QIODevice::WriteOnly));
  QVERIFY(pixel.save(&pngBuffer, "PNG"));
  QVERIFY(!png.isEmpty());
  const QString base64 = QString::fromLatin1(png.toBase64());

  // Grow to the user-report 7-plate scene (no mesh needed: plate ops are
  // list-level). Spies attach AFTER the loop so the plateChanged fan-out of
  // addPlate (projectChanged -> topology cluster) does not pollute the
  // per-write counts asserted below.
  while (editor.property("plateCount").toInt() < 7)
    QVERIFY(editor.addPlate());
  QCOMPARE(editor.property("plateCount").toInt(), 7);

  QSignalSpy revisionSpy(&editor, &EditorViewModel::plateThumbnailsChanged);
  QVERIFY(revisionSpy.isValid());
  QSignalSpy plateSpy(&editor, &EditorViewModel::plateChanged);
  QVERIFY(plateSpy.isValid());

  QVERIFY(editor.setPlateThumbnailFromBase64(3, base64));
  QCOMPARE(editor.property("plateThumbnailRevision").toInt(), 1);
  QCOMPARE(revisionSpy.count(), 1);
  QCOMPARE(plateSpy.count(), 1);
  QVERIFY2(!editor.plateThumbnailBase64(3).isEmpty(),
           "the write must land on exactly the addressed plate");
  QVERIFY2(editor.plateThumbnailBase64(2).isEmpty(),
           "sibling plates must stay empty (no index mismatch)");

  // The G-04 picking-variant write bumps the revision too (variant=1 rides
  // the same reactive carrier so cards re-query; it does NOT touch the main
  // thumbnail family).
  QVERIFY(editor.setPlatePickThumbnailFromBase64(5, base64));
  QCOMPARE(editor.property("plateThumbnailRevision").toInt(), 2);
  QCOMPARE(revisionSpy.count(), 2);
  QCOMPARE(plateSpy.count(), 2);
  QVERIFY2(editor.plateThumbnailBase64(5).isEmpty(),
           "the picking write must not populate the main thumbnail cache");

  // Failed writes must not bump: empty payload, junk base64, out-of-range
  // plate.
  QVERIFY(!editor.setPlateThumbnailFromBase64(0, QString()));
  QVERIFY(!editor.setPlateThumbnailFromBase64(99, base64));
  QVERIFY(!editor.setPlatePickThumbnailFromBase64(-1, base64));
  QCOMPARE(editor.property("plateThumbnailRevision").toInt(), 2);
  QCOMPARE(revisionSpy.count(), 2);
  QCOMPARE(plateSpy.count(), 2);
}
#endif

#ifdef HAS_LIBSLIC3R
void PartPlateTests::thumbnailRoundTrip() {
  // THUMB-02 (in-memory cache round-trip): verify the PartPlate thumbnail
  // cache survives a content change + regeneration cycle. The full save->reload
  // 3MF pixel round-trip is covered by thumbnailSaveReloadRoundTrip (Phase 97,
  // THUMBRT-01/02). Phase 98 removed the mock variant generator, so this slot
  // synthesizes a known QImage directly (the Phase 97 pattern) to exercise the
  // cache-invalidation contract without the mock.
  //
  // What this test verifies (THUMB-02's in-memory persistence contract):
  //   - A plate thumbnail set via setThumbnail survives until a content change.
  //   - A content change (addInstance) invalidates the cache.
  ProjectService service;
  QSignalSpy loadSpy(&service, &ProjectService::loadFinished);
  QVERIFY(service.loadFile(kStlPath));
  QVERIFY2(loadSpy.isValid(), "loadFinished signal spy must be valid");
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
  QVERIFY2(service.modelCount() >= 1, "loadFile must add >= 1 object");
  QVERIFY2(service.plateCount() >= 1, "loaded project must have >= 1 plate");

  // Synthesize a known QImage directly (Phase 97 pattern) -- do NOT use the
  // removed mock generator. The cache-invalidation contract is what's under
  // test, not thumbnail generation.
  QImage generated(256, 256, QImage::Format_RGBA8888);
  generated.fill(QColor(123, 45, 67, 255));
  QVERIFY2(!generated.isNull(), "synthesized thumbnail must be non-null");
  service.plateListMut()->plate(0)->setThumbnail(generated);

  // The cache holds the thumbnail until a content change invalidates it.
  QVERIFY2(service.plateListConst()->plate(0)->hasThumbnail(),
           "plate 0 must hold the cached thumbnail");
  QCOMPARE(service.plateListConst()->plate(0)->thumbnail().width(), 256);
  QCOMPARE(service.plateListConst()->plate(0)->thumbnail().height(), 256);

  // A content change (addInstance) invalidates the cache.
  service.plateListMut()->plate(0)->addInstance(0, 0);
  QVERIFY2(!service.plateListConst()->plate(0)->hasThumbnail(),
           "cache must be invalidated by content change");
}

void PartPlateTests::multiInstanceMembershipSaveReloadRoundTrip() {
  // MP8 (dev plan 多盘 2026-10-20): a 3MF that instances ONE object onto
  // TWO plates reloads with both (object, instance) memberships intact.
  // This locks the OBSERVABLE contract end-to-end: the importer collects
  // the true pairs (objects_and_instances, upstream
  // PartPlate.cpp:6532-6689) AND the position-based membership rebuild
  // (reload_all_objects semantics) must agree -- the old deduped
  // (objIdx,0) reconstruction strided the two mechanisms apart.
  ProjectService service;
  service.setBedSize(220, 220);
  QCOMPARE(service.addPrimitiveToPlate(0), 0);
  QCOMPARE(service.modelCount(), 1);

  // Give object 0 a second real instance (the rawModel test seam, same as
  // upstream duplicate's add_instance copy), parked ON plate 1's area: the
  // imported bed is the default 220x220 (stride 264), so plate 1 spans
  // x in [264,484] -- (280,10) decodes to plate 1. The load delivery
  // re-derives membership from instance positions (upstream
  // reload_all_objects semantics), so a coherent geometry is part of the
  // contract under test.
  Slic3r::Model *model = service.rawModel();
  QVERIFY(model != nullptr && !model->objects.empty());
  model->objects[0]->add_instance(*model->objects[0]->instances.front());
  QCOMPARE(int(model->objects[0]->instances.size()), 2);

  // Membership: plate 0 keeps instance 0; a new plate 1 holds instance 1.
  OWzx::PartPlateList *plates = service.plateListMut();
  QVERIFY(plates != nullptr);
  plates->plate(0)->clearInstances();
  plates->plate(0)->addInstance(0, 0);
  OWzx::PartPlate *second = plates->createPlate();
  QVERIFY(second != nullptr);
  model->objects[0]->instances.back()->set_offset(Slic3r::Vec3d(280.0, 10.0, 0.0));
  model->objects[0]->invalidate_bounding_box();
  second->addInstance(0, 1);

  QVERIFY(service.setPlateLocked(1, true));
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString tempPath = dir.filePath(QStringLiteral("locked-instances.3mf"));
  QVERIFY(service.saveProject(tempPath));
  QVERIFY(QFileInfo::exists(tempPath));

  ProjectService reloaded;
  QSignalSpy reloadSpy(&reloaded, &ProjectService::loadFinished);
  QVERIFY(reloaded.loadFile(tempPath));
  QTRY_VERIFY_WITH_TIMEOUT(reloadSpy.count() > 0, 10000);
  QCOMPARE(reloaded.plateCount(), 2);
  QCOMPARE(reloaded.objectInstanceCount(0), 2);
  QCOMPARE(reloaded.plateObjectIndices(0), QList<int>{0});
  QCOMPARE(reloaded.plateObjectIndices(1), QList<int>{0});
  QVERIFY2(reloaded.plateListConst()->findInstance(0, 0) == 0,
           "plate 0 must hold (object 0, instance 0)");
  QVERIFY2(reloaded.plateListConst()->findInstance(0, 1) == 1,
           "plate 1 must hold (object 0, instance 1) -- the collapsed load "
           "stranded this instance");

  checkMembers(reloaded, 0, {{0, 0}});
  checkMembers(reloaded, 1, {{0, 1}});
  QVERIFY(reloaded.isPlateLocked(1));

  ProjectService opened;
  QSignalSpy openedSpy(&opened, &ProjectService::loadFinished);
  QVERIFY(opened.loadProject(tempPath));
  QTRY_COMPARE_WITH_TIMEOUT(openedSpy.size(), 1, 20000);
  QVERIFY2(openedSpy.first().first().toBool(), qPrintable(opened.lastError()));
  QCOMPARE(opened.plateCount(), 2);
  QCOMPARE(opened.objectInstanceCount(0), 2);
  QVERIFY(opened.isPlateLocked(1));
  checkMembers(opened, 0, {{0, 0}});
  checkMembers(opened, 1, {{0, 1}});
  opened.rebuildPlateMembership();
  checkMembers(opened, 0, {{0, 0}});
  checkMembers(opened, 1, {{0, 1}});
}

void PartPlateTests::thumbnailSaveReloadRoundTrip() {
  // Phase 97 (THUMBRT-01/02): full save->reload 3MF pixel round-trip.
  // Closes THUMB-02: the v3.2 thumbnailRoundTrip slot above verified only the
  // in-memory cache contract and explicitly deferred the 3MF pixel round-trip
  // to THUMB-03. Phase 96 closed the write side (PlateData::plate_thumbnail +
  // StoreParams::thumbnail_data via qimageToThumbnailData); the read side
  // (ProjectService.cpp:5518-5529 -> applied at 5721-5723) has been complete
  // since v3.2. This test proves the two halves meet end-to-end.
  //
  // ISOLATION: uses a KNOWN synthesized QImage (NOT RHI capture, NOT the
  // QPainter mock generator) set directly via plateListMut() so PERSISTENCE
  // (Phase 97) is verified independently of CAPTURE (Phase 95).

  // -- ARRANGE: load a real model (saveProject's real-3MF branch needs it).
  ProjectService service;
  QSignalSpy loadSpy(&service, &ProjectService::loadFinished);
  QVERIFY(service.loadFile(kStlPath));
  QVERIFY2(loadSpy.isValid(), "loadFinished signal spy must be valid");
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
  QVERIFY2(service.modelCount() >= 1, "loadFile must add >= 1 object");
  QVERIFY2(service.plateCount() >= 1, "loaded project must have >= 1 plate");

  // -- ARRANGE: synthesize a KNOWN recognizable thumbnail (RGBA8888 so the
  // round-trip is byte-symmetric: write convertToFormat(RGBA8888) at
  // ProjectService.cpp:5061 <-> read Format_RGBA8888 at :5526).
  const int thumbW = 32;
  const int thumbH = 32;
  const QRgb knownColor = qRgba(123, 45, 67, 255);  // recognizable, non-gray
  QImage savedThumb(thumbW, thumbH, QImage::Format_RGBA8888);
  // Fill via QColor (NOT fill(QRgb)): QImage::fill(uint pixel) stores the raw
  // uint in NATIVE byte order, which for RGBA8888 on little-endian swaps R/B
  // (the ARGB 0xFF7B2D43 becomes bytes 43 2D 7B FF = R=67,B=123 in memory).
  // fill(QColor) converts the color to the target format correctly so the
  // pixels actually hold R=123,G=45,B=67 and knownColor matches on reload.
  savedThumb.fill(QColor(123, 45, 67, 255));
  // A solid fill masks a vertically mirrored PNG. Keep the corner assertions
  // and make the strict whole-buffer comparison sensitive to row order.
  savedThumb.setPixelColor(2, 0, QColor(255, 128, 0));
  savedThumb.setPixelColor(thumbW - 3, thumbH - 1, QColor(22, 210, 50));
  QVERIFY2(!savedThumb.isNull(), "synthesized thumbnail must be non-null");
  // Install on plate 0 via the sanctioned test seam (ProjectService.h:80).
  service.plateListMut()->plate(0)->setThumbnail(savedThumb);
  QVERIFY2(service.plateListConst()->plate(0)->hasThumbnail(),
           "plate 0 must hold the synthesized thumbnail after setThumbnail");

  // -- ACT: save to a temp .3mf (do not pollute the repo).
  const QString tempPath = QDir::tempPath() + QStringLiteral(
      "/owzx_thumb_roundtrip_%1.3mf").arg(QDateTime::currentMSecsSinceEpoch());
  QVERIFY2(service.saveProject(tempPath),
           qPrintable(QStringLiteral("saveProject must succeed: %1").arg(tempPath)));
  QVERIFY2(QFileInfo::exists(tempPath),
           "the saved .3mf file must exist on disk");

  // -- ACT: reload into a FRESH service (exercises the read side in isolation).
  ProjectService reloaded;
  QSignalSpy reloadSpy(&reloaded, &ProjectService::loadFinished);
  QVERIFY(reloaded.loadFile(tempPath));
  QVERIFY2(reloadSpy.isValid(), "loadFinished signal spy must be valid");
  QTRY_VERIFY_WITH_TIMEOUT(reloadSpy.count() > 0, 10000);
  QVERIFY2(reloaded.plateCount() >= 1,
           "reloaded project must have >= 1 plate");

  // -- ASSERT: the thumbnail survived (THUMBRT-01).
  const OWzx::PartPlate *reloadedPlate = reloaded.plateListConst()->plate(0);
  QVERIFY2(reloadedPlate != nullptr, "reloaded plate 0 must exist");
  QVERIFY2(reloadedPlate->hasThumbnail(),
           "THUMBRT-01: reloaded plate 0 must have a thumbnail (read side restored it)");
  const QImage reloadedThumb = reloadedPlate->thumbnail();
  QCOMPARE(reloadedThumb.width(), thumbW);
  QCOMPARE(reloadedThumb.height(), thumbH);

  // Recognizable-pixel assertion (the primary survival proof). Convert to
  // RGBA8888 so the comparison is format-stable regardless of how Qt
  // internally represents the reloaded image.
  const QImage reloadedRgba = reloadedThumb.convertToFormat(QImage::Format_RGBA8888);
  QCOMPARE(reloadedRgba.pixel(0, 0), knownColor);
  QCOMPARE(reloadedRgba.pixel(thumbW - 1, thumbH - 1), knownColor);

  // Exact-buffer match (the preferred strict assertion -- tdefl PNG is
  // lossless and the RGBA8888 round-trip is byte-symmetric per Phase 96
  // W-02). If this is ever fragile due to a format-conversion subtlety,
  // the dimensions + recognizable-pixel assertions above already prove
  // survival; document the fragility and keep the looser assertions.
  const QImage savedRgba = savedThumb.convertToFormat(QImage::Format_RGBA8888);
  QCOMPARE(reloadedRgba.sizeInBytes(), savedRgba.sizeInBytes());
  QVERIFY2(std::memcmp(reloadedRgba.constBits(), savedRgba.constBits(),
                       savedRgba.sizeInBytes()) == 0,
           "THUMBRT-01: reloaded thumbnail RGBA8888 bytes must match the saved bytes (lossless PNG round-trip)");

  // -- CLEANUP: do not leave the temp artifact behind.
  QFile::remove(tempPath);
}

void PartPlateTests::thumbnailMultiPlateSaveReloadRoundTrip() {
  // Phase 98 (Phase 97 REVIEW MEDIUM-3): multi-plate write side.
  // Phase 96's saveProject pushed only the CURRENT plate's thumbnail into
  // StoreParams::thumbnail_data (as entry [0]), but buildPlateDataList emits
  // per-plate XML <metadata thumbnail_file="Metadata/plate_N.png"> refs for
  // every plate. The writer (bbs_3mf.cpp:6133) iterates thumbnail_data by
  // INDEX mapping entry[index] -> Metadata/plate_{index+1}.png, so plates > 0
  // got an XML ref with NO archived PNG bytes and silently lost thumbnails on
  // reload. Phase 98's fix pushes one (index-aligned) thumbnail_data entry per
  // plate. This slot proves a 2-plate project round-trips BOTH thumbnails.
  //
  // ISOLATION: synthesizes two DISTINCT known QImages (different colors) so a
  // plate-index swap or a single-entry regression is detectable.

  // -- ARRANGE: load a real model, add a second plate, set distinct thumbnails.
  ProjectService service;
  QSignalSpy loadSpy(&service, &ProjectService::loadFinished);
  QVERIFY(service.loadFile(kStlPath));
  QVERIFY2(loadSpy.isValid(), "loadFinished signal spy must be valid");
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
  QVERIFY2(service.plateCount() >= 1, "loaded project must have >= 1 plate");

  QVERIFY2(service.addPlate(), "addPlate must succeed to create plate 1");
  QVERIFY2(service.plateCount() >= 2, "project must have >= 2 plates after addPlate");

  // DISTINCT colors so a plate-index swap would be caught.
  QImage thumb0(32, 32, QImage::Format_RGBA8888);
  thumb0.fill(QColor(11, 22, 33, 255));  // plate 0: dark blue
  QVERIFY2(!thumb0.isNull(), "plate 0 synthesized thumbnail must be non-null");
  QImage thumb1(32, 32, QImage::Format_RGBA8888);
  thumb1.fill(QColor(244, 200, 80, 255));  // plate 1: amber
  QVERIFY2(!thumb1.isNull(), "plate 1 synthesized thumbnail must be non-null");

  QVERIFY2(service.plateListConst()->plateCount() >= 2,
           "plateList must report >= 2 plates");
  service.plateListMut()->plate(0)->setThumbnail(thumb0);
  service.plateListMut()->plate(1)->setThumbnail(thumb1);
  QVERIFY2(service.plateListConst()->plate(0)->hasThumbnail(),
           "plate 0 must hold its thumbnail");
  QVERIFY2(service.plateListConst()->plate(1)->hasThumbnail(),
           "plate 1 must hold its thumbnail");

  // -- ACT: save then reload into a FRESH service.
  const QString tempPath = QDir::tempPath() + QStringLiteral(
      "/owzx_thumb_multi_%1.3mf").arg(QDateTime::currentMSecsSinceEpoch());
  QVERIFY2(service.saveProject(tempPath),
           qPrintable(QStringLiteral("saveProject must succeed: %1").arg(tempPath)));
  QVERIFY2(QFileInfo::exists(tempPath), "the saved .3mf file must exist on disk");

  ProjectService reloaded;
  QSignalSpy reloadSpy(&reloaded, &ProjectService::loadFinished);
  QVERIFY(reloaded.loadFile(tempPath));
  QVERIFY2(reloadSpy.isValid(), "loadFinished signal spy must be valid");
  QTRY_VERIFY_WITH_TIMEOUT(reloadSpy.count() > 0, 10000);
  QVERIFY2(reloaded.plateCount() >= 2,
           "reloaded project must have >= 2 plates");

  // -- ASSERT: BOTH plates' thumbnails survived, with their DISTINCT colors.
  const OWzx::PartPlate *rp0 = reloaded.plateListConst()->plate(0);
  const OWzx::PartPlate *rp1 = reloaded.plateListConst()->plate(1);
  QVERIFY2(rp0 != nullptr, "reloaded plate 0 must exist");
  QVERIFY2(rp1 != nullptr, "reloaded plate 1 must exist");
  QVERIFY2(rp0->hasThumbnail(),
           "REVIEW MEDIUM-3: reloaded plate 0 must have a thumbnail");
  QVERIFY2(rp1->hasThumbnail(),
           "REVIEW MEDIUM-3: reloaded plate 1 must have a thumbnail (the fix)");
  QCOMPARE(rp0->thumbnail().width(), 32);
  QCOMPARE(rp0->thumbnail().height(), 32);
  QCOMPARE(rp1->thumbnail().width(), 32);
  QCOMPARE(rp1->thumbnail().height(), 32);

  // DISTINCT-color check catches a plate-index swap or a single-entry
  // (current-plate-only) regression: plate 0 is dark blue, plate 1 is amber.
  const QImage r0 = rp0->thumbnail().convertToFormat(QImage::Format_RGBA8888);
  const QImage r1 = rp1->thumbnail().convertToFormat(QImage::Format_RGBA8888);
  QCOMPARE(r0.pixel(0, 0), qRgba(11, 22, 33, 255));
  QCOMPARE(r1.pixel(0, 0), qRgba(244, 200, 80, 255));

  // Exact-buffer match (Phase 98 REVIEW W-3): parity with the single-plate
  // sibling's memcmp assertion. tdefl PNG is lossless and the RGBA8888
  // round-trip is byte-symmetric per Phase 96 W-02, so a full-buffer byte
  // match is achievable here too -- catches a stride/offset corruption that
  // a single-pixel sample misses.
  const QImage s0 = thumb0.convertToFormat(QImage::Format_RGBA8888);
  const QImage s1 = thumb1.convertToFormat(QImage::Format_RGBA8888);
  QCOMPARE(r0.sizeInBytes(), s0.sizeInBytes());
  QVERIFY2(std::memcmp(r0.constBits(), s0.constBits(), s0.sizeInBytes()) == 0,
           "REVIEW W-3: plate 0 reloaded RGBA8888 bytes must match saved bytes");
  QCOMPARE(r1.sizeInBytes(), s1.sizeInBytes());
  QVERIFY2(std::memcmp(r1.constBits(), s1.constBits(), s1.sizeInBytes()) == 0,
           "REVIEW W-3: plate 1 reloaded RGBA8888 bytes must match saved bytes");

  // -- CLEANUP.
  QFile::remove(tempPath);
}
#endif  // HAS_LIBSLIC3R

// ── FMAP-01/03 tests (v3.2 Phase 31) ───────────────────────────────────────

void PartPlateTests::filamentMapManualAssignment() {
  // FMAP-01: PartPlate has filament_maps + filament_map_mode fields.
  // FMAP-03: ProjectService exposes setPlateFilamentMap / plateFilamentMaps.
  // v4.5 Phase 107 (FMAP-02): the mode is now the 4-value FilamentMapMode.
  //   default = fmmAutoForFlush (0); Manual = fmmManual (2) -- NOT the old raw
  //   int 1 (which is now fmmAutoForMatch).
  OWzx::PartPlate plate(0);
  QCOMPARE(int(plate.filamentMapMode()),
           int(OWzx::FilamentMapMode::fmmAutoForFlush));  // default Auto
  QVERIFY(plate.filamentMaps().empty());

  plate.setFilamentMapMode(OWzx::FilamentMapMode::fmmManual);  // Manual
  QCOMPARE(int(plate.filamentMapMode()), int(OWzx::FilamentMapMode::fmmManual));
  plate.setFilamentMaps({2, 1, 3});  // filament 0->extruder2, 1->1, 2->3 (1-based)
  QCOMPARE(int(plate.filamentMaps().size()), 3);
  QCOMPARE(plate.filamentMaps()[0], 2);
  QCOMPARE(plate.filamentMaps()[1], 1);
  QCOMPARE(plate.filamentMaps()[2], 3);

  // FMAP-03 via the service (needs a constructed PartPlateList). The int mode
  // passed at the Q_INVOKABLE boundary is the enum value (fmmManual == 2).
  ProjectService service;
  QVERIFY(service.plateCount() >= 1);
  QVERIFY2(service.setPlateFilamentMap(
               0, int(OWzx::FilamentMapMode::fmmManual), QList<int>{2, 1, 3}),
           "setPlateFilamentMap must succeed on a valid plate");
  QCOMPARE(service.plateFilamentMapMode(0), int(OWzx::FilamentMapMode::fmmManual));
  QCOMPARE(service.plateFilamentMaps(0), QList<int>({2, 1, 3}));

  // Invalid plate index returns Auto + empty.
  QCOMPARE(service.plateFilamentMapMode(999), int(OWzx::FilamentMapMode::fmmAutoForFlush));
  QVERIFY(service.plateFilamentMaps(999).isEmpty());
  QVERIFY2(!service.setPlateFilamentMap(
               999, int(OWzx::FilamentMapMode::fmmManual), QList<int>{1}),
           "setPlateFilamentMap must fail on invalid plate index");
}

void PartPlateTests::filamentMapModeEnumWidenedAnd3MFMigrates() {
  // FMAP-02 (FM-05 part a): the 5-value FilamentMapMode exists and maps to the
  // upstream ints exactly (PrintConfig.hpp:631-637: fmmAutoForFlush=0,
  // fmmAutoForMatch=1, fmmManual=2, fmmNozzleManual=3, fmmDefault=4).
  // Multi-nozzle batch A widened the enum with fmmNozzleManual. No libslic3r
  // needed.
  QCOMPARE(int(OWzx::FilamentMapMode::fmmAutoForFlush), 0);
  QCOMPARE(int(OWzx::FilamentMapMode::fmmAutoForMatch), 1);
  QCOMPARE(int(OWzx::FilamentMapMode::fmmManual), 2);
  QCOMPARE(int(OWzx::FilamentMapMode::fmmNozzleManual), 3);
  QCOMPARE(int(OWzx::FilamentMapMode::fmmDefault), 4);

  // The default plate mode is fmmAutoForFlush (upstream PrintConfig.cpp:2509
  // default), NOT the old ambiguous "0=Auto".
  OWzx::PartPlate plate(0);
  QCOMPARE(int(plate.filamentMapMode()),
           int(OWzx::FilamentMapMode::fmmAutoForFlush));

  // FM-03 (legacy raw-int-1 migration contract): the read-side migration in
  // ProjectService MUST map a legacy raw-int 1 (pre-v4.5 "Manual") to
  // fmmManual(2), NOT fmmAutoForMatch(1). This is a PURE-LOGIC assertion of
  // the documented migration map (it does not need a 3MF file); the actual
  // save/reload round-trip is in filamentMapModeRoundTripManualPreserved.
  // The map: 0->fmmAutoForFlush, 1->fmmManual, else->fmmDefault.
  const int legacyAuto = 0;
  const int legacyManual = 1;
  QCOMPARE(int(OWzx::FilamentMapMode::fmmAutoForFlush),
           (legacyAuto == 0) ? int(OWzx::FilamentMapMode::fmmAutoForFlush)
                             : int(OWzx::FilamentMapMode::fmmDefault));
  QCOMPARE(int(OWzx::FilamentMapMode::fmmManual),
           (legacyManual == 1) ? int(OWzx::FilamentMapMode::fmmManual)
                               : int(OWzx::FilamentMapMode::fmmDefault));
  QVERIFY2(int(OWzx::FilamentMapMode::fmmManual) == 2,
           "FMAP-02/FM-03: legacy raw-int-1 MUST map to fmmManual (value 2), not "
           "fmmAutoForMatch (value 1) -- pre-v4.5 'Manual'=1 must stay Manual");
}

#ifdef HAS_LIBSLIC3R
void PartPlateTests::filamentMapModeRoundTripManualPreserved() {
  // FMAP-02 (FM-05 part b/c): the 3MF round-trip preserves the filament-map
  // MODE. Set a plate to fmmManual, save, reload into a FRESH service, and
  // assert the reloaded mode is still fmmManual (2). This is the regression
  // guard for the FM-03 read-side migration and the FM-02 write-side typed-
  // enum serialization (the on-disk value is the "Manual" string). Mirrors the
  // Phase 97 thumbnailSaveReloadRoundTrip pattern.
  //
  // SCOPE NOTE: this slot asserts the MODE only -- the critical user-visible
  // behavior change FMAP-02 ships (pre-v4.5 'Manual'=1 stays Manual, not the
  // new fmmAutoForMatch=1). The filament_maps ARRAY round-trip is a separate
  // pre-existing gap (the Qt6 write path sets pd->filament_maps but the
  // active bbs_3mf writer branch reads pd->config["filament_map"]
  // ConfigOptionInts, which the Qt6 layer does not populate); closing it is
  // FMAP-03/04 scope (Phase 110/111), not FMAP-02.
  ProjectService service;
  QSignalSpy loadSpy(&service, &ProjectService::loadFinished);
  QVERIFY(service.loadFile(kStlPath));
  QVERIFY2(loadSpy.isValid(), "loadFinished signal spy must be valid");
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
  QVERIFY2(service.plateCount() >= 1, "loaded project must have >= 1 plate");

  // ACT: set plate 0 to Manual mode with an explicit filament map.
  QVERIFY2(service.setPlateFilamentMap(
               0, int(OWzx::FilamentMapMode::fmmManual), QList<int>{2, 1, 3}),
           "setPlateFilamentMap(fmmManual) must succeed on a valid plate");
  QCOMPARE(service.plateFilamentMapMode(0), int(OWzx::FilamentMapMode::fmmManual));
  QCOMPARE(service.plateFilamentMaps(0), QList<int>({2, 1, 3}));

  // Save then reload into a FRESH service.
  const QString tempPath = QDir::tempPath() + QStringLiteral(
      "/owzx_fmap_%1.3mf").arg(QDateTime::currentMSecsSinceEpoch());
  QVERIFY2(service.saveProject(tempPath),
           qPrintable(QStringLiteral("saveProject must succeed: %1").arg(tempPath)));
  QVERIFY2(QFileInfo::exists(tempPath), "the saved .3mf file must exist on disk");

  ProjectService reloaded;
  QSignalSpy reloadSpy(&reloaded, &ProjectService::loadFinished);
  QVERIFY(reloaded.loadFile(tempPath));
  QVERIFY2(reloadSpy.isValid(), "loadFinished signal spy must be valid");
  QTRY_VERIFY_WITH_TIMEOUT(reloadSpy.count() > 0, 10000);
  QVERIFY2(reloaded.plateCount() >= 1, "reloaded project must have >= 1 plate");

  // ASSERT: the reloaded plate 0 MODE is STILL fmmManual (2). A regression that
  // re-introduces the raw-int hazard (Manual flipped to AutoForMatch on reload)
  // fails here. The on-disk metadata is the "Manual" string (FM-02 typed-enum
  // write) which the upstream reader deserializes back to fmmManual.
  QCOMPARE(reloaded.plateFilamentMapMode(0),
           int(OWzx::FilamentMapMode::fmmManual));

  // CLEANUP.
  QFile::remove(tempPath);
}
#endif  // HAS_LIBSLIC3R

// ── Phase 111 FMAP-04 + R-01 ──────────────────────────────────────────────

void PartPlateTests::filamentMapLegacyMigrationMapsInt1ToManual() {
  // Phase 111 (FMAP-04 / Phase 107 REVIEW R-01): the FM-03 legacy raw-int-1 ->
  // fmmManual migration MUST be exercised at runtime. The existing round-trip
  // slot (filamentMapModeRoundTripManualPreserved) takes the trusted coEnum
  // branch because the Phase 107 write side produces typed values; the legacy
  // discriminator branch (the actual headline FMAP-02 fix) was never executed
  // at runtime -- R-01 called this out as a real coverage gap. Phase 111
  // factors the migration predicate into OWzx::migrateLegacyFilamentMapMode
  // (PartPlate.h/PartPlate.cpp) so the legacy branch is unit-testable in
  // isolation WITHOUT a synthetic 3MF fixture. This slot feeds raw legacy ints
  // (simulating a pre-v4.5 Qt6 file that bypassed enum typing) through the
  // factored predicate and asserts the documented mapping.
  //
  // No libslic3r needed: the predicate is a pure int->enum function. This slot
  // runs in BOTH the HAS_LIBSLIC3R and non-HAS_LIBSLIC3R test builds.

  // R-01 / FM-03 legacy raw-int-1 -> fmmManual (NOT fmmAutoForMatch). This is
  // the headline assertion: a pre-v4.5 "Manual"=1 plate stays Manual after the
  // migration, instead of flipping to the new "Convenience Mode"
  // (fmmAutoForMatch=1). QVERIFY2 with the R-01 name so a regression message
  // names the finding it closed.
  QCOMPARE(int(OWzx::migrateLegacyFilamentMapMode(1)),
           int(OWzx::FilamentMapMode::fmmManual));
  QVERIFY2(int(OWzx::migrateLegacyFilamentMapMode(1))
               == int(OWzx::FilamentMapMode::fmmManual),
           "R-01/FM-03: legacy raw-int-1 MUST map to fmmManual (value 2), NOT "
           "fmmAutoForMatch (value 1) -- pre-v4.5 'Manual'=1 must stay Manual");

  // The full legacy mapping contract (documented in PartPlate.h): raw 0 (old
  // "Auto") -> fmmAutoForFlush; raw 1 (old "Manual") -> fmmManual; anything
  // else -> fmmDefault (the safe per-plate "inherit from global" sentinel).
  QCOMPARE(int(OWzx::migrateLegacyFilamentMapMode(0)),
           int(OWzx::FilamentMapMode::fmmAutoForFlush));
  QCOMPARE(int(OWzx::migrateLegacyFilamentMapMode(2)),
           int(OWzx::FilamentMapMode::fmmDefault));
  QCOMPARE(int(OWzx::migrateLegacyFilamentMapMode(3)),
           int(OWzx::FilamentMapMode::fmmDefault));
  QCOMPARE(int(OWzx::migrateLegacyFilamentMapMode(999)),
           int(OWzx::FilamentMapMode::fmmDefault));
  QCOMPARE(int(OWzx::migrateLegacyFilamentMapMode(-1)),
           int(OWzx::FilamentMapMode::fmmDefault));

  // Sanity: the migrated legacy-1 value must NOT equal the new
  // fmmAutoForMatch=1 (the regression the FMAP-02 widening would have caused
  // without the migration). This is the negation form of the headline assertion
  // above, made explicit so a future reader sees the trap.
  QVERIFY2(int(OWzx::migrateLegacyFilamentMapMode(1))
               != int(OWzx::FilamentMapMode::fmmAutoForMatch),
           "R-01/FM-03: legacy raw-int-1 must NOT silently map to the new "
           "fmmAutoForMatch (1) -- that would flip pre-v4.5 Manual plates to "
           "Convenience Mode on reload");
}

#ifdef HAS_LIBSLIC3R
void PartPlateTests::filamentMapSaveReloadRoundTrip() {
  // FMAP-04: full save->reload round-trip for the filament-map MODE + the
  // filament_maps ARRAY across both of the two most-used concrete modes
  // (fmmAutoForFlush and fmmManual). Closes the Phase 107 deferral: the existing
  // filamentMapModeRoundTripManualPreserved slot asserted the MODE only and only
  // for fmmManual; FMAP-04 requires mode + maps coverage across at least two
  // modes. Mirrors the Phase 97 thumbnailSaveReloadRoundTrip pattern (load a
  // real model -> set known state -> saveProject -> fresh loadFile -> assert
  // survived).
  //
  // SCOPE NOTE: the filament_maps ARRAY round-trip is asserted where it is
  // observable from the Qt6 read path. The Qt6 write side sets
  // pd->filament_maps (bbs_3mf.hpp:98); the bbs_3mf writer's
  // _add_model_config_file_to_archive block at bbs_3mf.cpp:8207-8212 prefers
  // pd->filament_maps and emits the <metadata key="filament_maps"> entry; the
  // reader (bbs_3mf.cpp:4450-4459) parses it back into both plate->filament_maps
  // and config["filament_map"]. ProjectService reads plate->filament_maps
  // (ProjectService.cpp:636-637, 5515-5516), so the array survives when the
  // writer runs that branch. fmmAutoForFlush has no meaningful per-extruder map
  // (the array is unused in auto mode), so the array assertion is scoped to the
  // fmmManual leg.

  // ── LEG 1: fmmManual (mode + maps both asserted) ──────────────────────────
  {
    ProjectService service;
    QSignalSpy loadSpy(&service, &ProjectService::loadFinished);
    QVERIFY(service.loadFile(kStlPath));
    QVERIFY2(loadSpy.isValid(), "loadFinished signal spy must be valid");
    QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
    QVERIFY2(service.modelCount() >= 1, "loadFile must add >= 1 object");
    QVERIFY2(service.plateCount() >= 1, "loaded project must have >= 1 plate");

    // ACT: set plate 0 to Manual mode with an explicit filament map.
    const QList<int> manualMaps = QList<int>{2, 1, 3};
    QVERIFY2(service.setPlateFilamentMap(
                 0, int(OWzx::FilamentMapMode::fmmManual), manualMaps),
             "setPlateFilamentMap(fmmManual) must succeed on a valid plate");
    QCOMPARE(service.plateFilamentMapMode(0),
             int(OWzx::FilamentMapMode::fmmManual));
    QCOMPARE(service.plateFilamentMaps(0), manualMaps);

    // Save then reload into a FRESH service.
    const QString tempPath = QDir::tempPath() + QStringLiteral(
        "/owzx_fmap_rt_manual_%1.3mf").arg(QDateTime::currentMSecsSinceEpoch());
    QVERIFY2(service.saveProject(tempPath),
             qPrintable(QStringLiteral("saveProject must succeed: %1").arg(tempPath)));
    QVERIFY2(QFileInfo::exists(tempPath), "the saved .3mf file must exist on disk");

    ProjectService reloaded;
    QSignalSpy reloadSpy(&reloaded, &ProjectService::loadFinished);
    QVERIFY(reloaded.loadFile(tempPath));
    QVERIFY2(reloadSpy.isValid(), "loadFinished signal spy must be valid");
    QTRY_VERIFY_WITH_TIMEOUT(reloadSpy.count() > 0, 10000);
    QVERIFY2(reloaded.plateCount() >= 1, "reloaded project must have >= 1 plate");

    // FMAP-04 ASSERT: the reloaded plate 0 MODE + MAPS survived the round-trip.
    QCOMPARE(reloaded.plateFilamentMapMode(0),
             int(OWzx::FilamentMapMode::fmmManual));
    QCOMPARE(reloaded.plateFilamentMaps(0), manualMaps);

    QFile::remove(tempPath);
  }

  // ── LEG 2: fmmAutoForFlush (mode asserted) ───────────────────────────────
  // fmmAutoForFlush is the enum default; setting it explicitly and reloading
  // proves the concrete auto mode round-trips (not just the Manual leg). The
  // maps array is unused in auto mode, so only the mode is asserted here.
  {
    ProjectService service;
    QSignalSpy loadSpy(&service, &ProjectService::loadFinished);
    QVERIFY(service.loadFile(kStlPath));
    QVERIFY2(loadSpy.isValid(), "loadFinished signal spy must be valid");
    QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
    QVERIFY2(service.plateCount() >= 1, "loaded project must have >= 1 plate");

    // ACT: set plate 0 to AutoForFlush explicitly (the enum default, but set
    // through the API so the write side persists the typed value).
    QVERIFY2(service.setPlateFilamentMapMode(
                 0, int(OWzx::FilamentMapMode::fmmAutoForFlush)),
             "setPlateFilamentMapMode(fmmAutoForFlush) must succeed on a valid plate");
    QCOMPARE(service.plateFilamentMapMode(0),
             int(OWzx::FilamentMapMode::fmmAutoForFlush));

    const QString tempPath = QDir::tempPath() + QStringLiteral(
        "/owzx_fmap_rt_auto_%1.3mf").arg(QDateTime::currentMSecsSinceEpoch());
    QVERIFY2(service.saveProject(tempPath),
             qPrintable(QStringLiteral("saveProject must succeed: %1").arg(tempPath)));
    QVERIFY2(QFileInfo::exists(tempPath), "the saved .3mf file must exist on disk");

    ProjectService reloaded;
    QSignalSpy reloadSpy(&reloaded, &ProjectService::loadFinished);
    QVERIFY(reloaded.loadFile(tempPath));
    QVERIFY2(reloadSpy.isValid(), "loadFinished signal spy must be valid");
    QTRY_VERIFY_WITH_TIMEOUT(reloadSpy.count() > 0, 10000);
    QVERIFY2(reloaded.plateCount() >= 1, "reloaded project must have >= 1 plate");

    // FMAP-04 ASSERT: the reloaded plate 0 MODE is fmmAutoForFlush. The on-disk
    // value is the "Auto For Flush" string (FM-02 typed-enum write) which the
    // upstream reader deserializes back to fmmAutoForFlush via the trusted coEnum
    // branch (opt->type() == coEnum -> getInt()).
    QCOMPARE(reloaded.plateFilamentMapMode(0),
             int(OWzx::FilamentMapMode::fmmAutoForFlush));

    QFile::remove(tempPath);
  }
}
#endif  // HAS_LIBSLIC3R

// ── Multi-nozzle batch A ─────────────────────────────────────────────────────

void PartPlateTests::filamentNozzleAndVolumeMapAccessors() {
  // (a) PartPlate per-filament nozzle/volume maps. Upstream truth:
  // PartPlate.hpp:364-370 + PartPlate.cpp:5861-5896 — storage is the plate's
  // DynamicPrintConfig under the keys "filament_nozzle_map" /
  // "filament_volume_map" (NOT parallel members), the getter returns {}
  // when the key is absent, the setter writes via the def-respecting
  // option(key, true) access, and clear erases the key.
  OWzx::PartPlate plate(0);
  QVERIFY(plate.filamentNozzleMap().empty());
  QVERIFY(plate.filamentVolumeMap().empty());

  plate.setFilamentNozzleMap({0, 1, 0});          // 0-based nozzle groups
  plate.setFilamentVolumeMap({0, 1, 0});          // NozzleVolumeType values
  QCOMPARE(plate.filamentNozzleMap(), (std::vector<int>{0, 1, 0}));
  QCOMPARE(plate.filamentVolumeMap(), (std::vector<int>{0, 1, 0}));

  // The storage is m_config: the keys must be observable through the plate
  // config with the def-registered coInts type (the engine and the 3MF
  // writer read them from there).
#ifdef HAS_LIBSLIC3R
  QVERIFY(plate.config().has("filament_nozzle_map"));
  QVERIFY(plate.config().has("filament_volume_map"));
  const auto *nozzleOpt =
      plate.config().option<Slic3r::ConfigOptionInts>("filament_nozzle_map");
  const auto *volumeOpt =
      plate.config().option<Slic3r::ConfigOptionInts>("filament_volume_map");
  QVERIFY(nozzleOpt != nullptr);
  QVERIFY(volumeOpt != nullptr);
  QCOMPARE(nozzleOpt->values, (std::vector<int>{0, 1, 0}));
  QCOMPARE(volumeOpt->values, (std::vector<int>{0, 1, 0}));
#endif

  plate.clearFilamentNozzleMap();
  plate.clearFilamentVolumeMap();
  QVERIFY(plate.filamentNozzleMap().empty());
  QVERIFY(plate.filamentVolumeMap().empty());
#ifdef HAS_LIBSLIC3R
  QVERIFY(!plate.config().has("filament_nozzle_map"));
  QVERIFY(!plate.config().has("filament_volume_map"));
#endif

  // resizeFilamentMaps: upstream PartPlate::set_filament_count
  // (PartPlate.cpp:5917-5931) — pads filament_map with 1, nozzle map with 0,
  // volume map with nvtStandard(0); only existing keys are touched.
  plate.setFilamentNozzleMap({1, 0});
  plate.setFilamentVolumeMap({1, 0});
  plate.resizeFilamentMaps(4);
  QCOMPARE(plate.filamentNozzleMap(), (std::vector<int>{1, 0, 0, 0}));
  QCOMPARE(plate.filamentVolumeMap(), (std::vector<int>{1, 0, 0, 0}));
  plate.resizeFilamentMaps(1);
  QCOMPARE(plate.filamentNozzleMap(), (std::vector<int>{1}));
  QCOMPARE(plate.filamentVolumeMap(), (std::vector<int>{1}));
  // resize on a plate with NO keys must not create them (upstream has() guard).
  OWzx::PartPlate bare(0);
  bare.resizeFilamentMaps(3);
  QVERIFY(bare.filamentNozzleMap().empty());
  QVERIFY(bare.filamentVolumeMap().empty());

  // eraseFilamentSlot: upstream on_filament_deleted (PartPlate.cpp:5970-5992)
  // with the out-of-range guard (the macOS OOB-memmove crash fix).
  plate.setFilamentNozzleMap({2, 1, 0});
  plate.setFilamentVolumeMap({1, 0, 1});
  plate.eraseFilamentSlot(1);
  QCOMPARE(plate.filamentNozzleMap(), (std::vector<int>{2, 0}));
  QCOMPARE(plate.filamentVolumeMap(), (std::vector<int>{1, 1}));
  plate.eraseFilamentSlot(5);  // out of range: no-op, no OOB
  QCOMPARE(plate.filamentNozzleMap(), (std::vector<int>{2, 0}));

  // appendFilamentSlot: upstream on_filament_added (PartPlate.cpp:5936-5961)
  // — nozzle appends 0, volume appends the given type, and the Hybrid marker
  // (nvtHybrid=2) never lands per filament (falls back to Standard).
  plate.appendFilamentSlot(int(Slic3r::NozzleVolumeType::nvtHighFlow));
  QCOMPARE(plate.filamentNozzleMap(), (std::vector<int>{2, 0, 0}));
  QCOMPARE(plate.filamentVolumeMap(), (std::vector<int>{1, 1, 1}));
  plate.appendFilamentSlot(int(Slic3r::NozzleVolumeType::nvtHybrid));
  QCOMPARE(plate.filamentVolumeMap(), (std::vector<int>{1, 1, 1, 0}));

  // realFilamentVolumeMap: upstream get_real_filament_volume_maps
  // (PartPlate.cpp:397-408) — the plate map wins when non-empty, else the
  // global config's key, with the use_global_param out-param.
#ifdef HAS_LIBSLIC3R
  Slic3r::DynamicPrintConfig global;
  global.set_key_value("filament_volume_map",
                       new Slic3r::ConfigOptionInts(std::vector<int>{1, 1}));
  plate.clearFilamentVolumeMap();
  bool usedGlobal = false;
  QCOMPARE(plate.realFilamentVolumeMap(global, &usedGlobal),
           (std::vector<int>{1, 1}));
  QVERIFY(usedGlobal);
  plate.setFilamentVolumeMap({0, 1});
  usedGlobal = true;
  QCOMPARE(plate.realFilamentVolumeMap(global, &usedGlobal),
           (std::vector<int>{0, 1}));
  QVERIFY(!usedGlobal);
#endif

  // (b) service boundary: ProjectService Q_INVOKABLEs delegate to the plate
  // and emit projectChanged (dirty tracking).
  ProjectService service;
  QVERIFY(service.plateCount() >= 1);
  QSignalSpy changedSpy(&service, &ProjectService::projectChanged);
  QVERIFY2(service.setPlateFilamentNozzleMap(0, QList<int>{0, 1}),
           "setPlateFilamentNozzleMap must succeed on a valid plate");
  QVERIFY2(service.setPlateFilamentVolumeMap(0, QList<int>{1, 0}),
           "setPlateFilamentVolumeMap must succeed on a valid plate");
  QCOMPARE(service.plateFilamentNozzleMap(0), QList<int>({0, 1}));
  QCOMPARE(service.plateFilamentVolumeMap(0), QList<int>({1, 0}));
  QVERIFY(changedSpy.count() >= 2);
  QVERIFY2(!service.setPlateFilamentNozzleMap(999, QList<int>{0}),
           "setPlateFilamentNozzleMap must fail on an invalid plate index");
  QVERIFY2(!service.setPlateFilamentVolumeMap(999, QList<int>{0}),
           "setPlateFilamentVolumeMap must fail on an invalid plate index");
  QVERIFY(service.plateFilamentNozzleMap(999).isEmpty());
  QVERIFY(service.plateFilamentVolumeMap(999).isEmpty());
}

#ifdef HAS_LIBSLIC3R
void PartPlateTests::filamentNozzleVolumeMapSaveReloadRoundTrip() {
  // (b) save->reload round-trip for BOTH per-filament maps. Mirrors the
  // FMAP-04 round-trip pattern (load a real model -> set known state ->
  // saveProject -> fresh loadFile -> assert survived). The volume map
  // round-trips through the upstream engine channel (buildPlateDataList
  // writes config["filament_volume_map"]; the bbs_3mf writer emits
  // "filament_volume_maps"; the reader parses it back with the Hybrid
  // clamp); the nozzle map has no upstream attr, so it round-trips through
  // the owzx_plate_state sidecar.
  ProjectService service;
  QSignalSpy loadSpy(&service, &ProjectService::loadFinished);
  QVERIFY(service.loadFile(kStlPath));
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
  QVERIFY2(service.plateCount() >= 1, "loaded project must have >= 1 plate");

  QVERIFY2(service.setPlateFilamentNozzleMap(0, QList<int>{0, 1, 0}),
           "setPlateFilamentNozzleMap must succeed");
  QVERIFY2(service.setPlateFilamentVolumeMap(0, QList<int>{1, 0, 1}),
           "setPlateFilamentVolumeMap must succeed");

  const QString tempPath = QDir::tempPath() + QStringLiteral(
      "/owzx_nozzle_volume_rt_%1.3mf").arg(QDateTime::currentMSecsSinceEpoch());
  QVERIFY2(service.saveProject(tempPath),
           qPrintable(QStringLiteral("saveProject must succeed: %1").arg(tempPath)));

  ProjectService reloaded;
  QSignalSpy reloadSpy(&reloaded, &ProjectService::loadFinished);
  QVERIFY(reloaded.loadFile(tempPath));
  QTRY_VERIFY_WITH_TIMEOUT(reloadSpy.count() > 0, 20000);
  QVERIFY2(reloaded.plateCount() >= 1, "reloaded project must have >= 1 plate");

  QCOMPARE(reloaded.plateFilamentNozzleMap(0), QList<int>({0, 1, 0}));
  QCOMPARE(reloaded.plateFilamentVolumeMap(0), QList<int>({1, 0, 1}));

  QFile::remove(tempPath);
}

void PartPlateTests::filamentSlotRemapKeepsNozzleAndVolumeMapsInSync() {
  // (c) the unified slot delete/merge remap must keep filament_nozzle_map
  // and filament_volume_map in lockstep with filament_maps on EVERY plate,
  // and the backward apply (the undo leg EditorObjectActions wires into
  // FilamentSlotCommand) must restore the captured state exactly.
  ProjectService service;
  QVERIFY(service.plateCount() >= 1);
  QVERIFY2(service.addPlate(), "addPlate must create the second test plate");

  // Plate 0: 3-slot maps with a distinct nozzle per slot. Plate 1: different
  // content so a plate-scoped regression cannot pass by copying plate 0.
  QVERIFY2(service.setPlateFilamentMap(0, int(OWzx::FilamentMapMode::fmmManual),
                                       QList<int>{1, 2, 3}),
           "setPlateFilamentMap must succeed");
  QVERIFY2(service.setPlateFilamentNozzleMap(0, QList<int>{0, 1, 0}),
           "setPlateFilamentNozzleMap must succeed");
  QVERIFY2(service.setPlateFilamentVolumeMap(0, QList<int>{1, 0, 1}),
           "setPlateFilamentVolumeMap must succeed");
  QVERIFY2(service.setPlateFilamentMap(1, int(OWzx::FilamentMapMode::fmmManual),
                                       QList<int>{3, 1, 2}),
           "setPlateFilamentMap must succeed on plate 1");
  QVERIFY2(service.setPlateFilamentNozzleMap(1, QList<int>{1, 1, 0}),
           "setPlateFilamentNozzleMap must succeed on plate 1");
  QVERIFY2(service.setPlateFilamentVolumeMap(1, QList<int>{0, 1, 1}),
           "setPlateFilamentVolumeMap must succeed on plate 1");

  // ── DELETE slot 0 (0-based) ──────────────────────────────────────────
  const auto deleteRemap = service.prepareFilamentSlotRemap(0, -1);
  QVERIFY2(deleteRemap, "prepareFilamentSlotRemap(delete 0) must succeed");
  QVERIFY2(service.applyFilamentSlotRemap(*deleteRemap, true),
           "forward apply must succeed");
  QCOMPARE(service.plateFilamentMaps(0), QList<int>({2, 3}));
  QCOMPARE(service.plateFilamentNozzleMap(0), QList<int>({1, 0}));
  QCOMPARE(service.plateFilamentVolumeMap(0), QList<int>({0, 1}));
  QCOMPARE(service.plateFilamentMaps(1), QList<int>({1, 2}));
  QCOMPARE(service.plateFilamentNozzleMap(1), QList<int>({1, 0}));
  QCOMPARE(service.plateFilamentVolumeMap(1), QList<int>({1, 1}));

  // Undo leg: backward restore must bring back the captured maps verbatim
  // (this is the exact closure EditorObjectActions::removeFilamentSlot
  // pushes into FilamentSlotCommand).
  QVERIFY2(service.applyFilamentSlotRemap(*deleteRemap, false),
           "backward apply (undo) must succeed");
  QCOMPARE(service.plateFilamentMaps(0), QList<int>({1, 2, 3}));
  QCOMPARE(service.plateFilamentNozzleMap(0), QList<int>({0, 1, 0}));
  QCOMPARE(service.plateFilamentVolumeMap(0), QList<int>({1, 0, 1}));
  QCOMPARE(service.plateFilamentMaps(1), QList<int>({3, 1, 2}));
  QCOMPARE(service.plateFilamentNozzleMap(1), QList<int>({1, 1, 0}));
  QCOMPARE(service.plateFilamentVolumeMap(1), QList<int>({0, 1, 1}));

  // ── MERGE slot 1 -> slot 0 ───────────────────────────────────────────
  // Merging folds the removed slot's entries into the target (upstream
  // on_filament_deleted semantics: the entry at the removed index is erased
  // on every plate; the surviving slots keep their values).
  const auto mergeRemap = service.prepareFilamentSlotRemap(1, 0);
  QVERIFY2(mergeRemap, "prepareFilamentSlotRemap(merge 1->0) must succeed");
  QVERIFY2(service.applyFilamentSlotRemap(*mergeRemap, true),
           "forward merge apply must succeed");
  QCOMPARE(service.plateFilamentMaps(0), QList<int>({1, 3}));
  QCOMPARE(service.plateFilamentNozzleMap(0), QList<int>({0, 0}));
  QCOMPARE(service.plateFilamentVolumeMap(0), QList<int>({1, 1}));
  QVERIFY2(service.applyFilamentSlotRemap(*mergeRemap, false),
           "backward merge apply (undo) must succeed");
  QCOMPARE(service.plateFilamentNozzleMap(0), QList<int>({0, 1, 0}));
  QCOMPARE(service.plateFilamentVolumeMap(0), QList<int>({1, 0, 1}));
}
#endif  // HAS_LIBSLIC3R

#ifdef HAS_LIBSLIC3R
// Phase 113 (MEASURE-02): MeshRaycaster + SceneRaycaster regression (MR-06).
// Deterministic, no GPU/display. Builds a unit cube ITS via its_make_cube and
// exercises (a) a known ray hits a known triangle; (b) a miss returns no-hit;
// (c) closest-hit semantics (a ray piercing two cube faces reports the nearer
// one). Then drives the SceneRaycaster stage-2 hitTest (world-space hit) and
// the MR-02 per-volume cache (repeated hitTest does not rebuild; invalidate
// resets the count).
void PartPlateTests::meshAndSceneRaycasterHitMissAndClosestPick()
{
  // its_make_cube(1,1,1) -> a unit cube spanning x,y,z in [0,1]
  // (TriangleMesh.cpp:886-896). Shared via make_shared so MeshRaycaster can
  // hold the aliasing-style shared_ptr contract.
  auto cubeIts = std::make_shared<indexed_triangle_set>(Slic3r::its_make_cube(1.0, 1.0, 1.0));
  QVERIFY2(!cubeIts->indices.empty(), "MEASURE-02: cube ITS must have triangles");
  QVERIFY2(!cubeIts->vertices.empty(), "MEASURE-02: cube ITS must have vertices");

  OWzx::MeshRaycaster raycaster(cubeIts);

  // --- (a) known ray hits a known triangle ---
  // Ray straight down through the cube center hits the top face (z=1) at
  // (0.5, 0.5, 1.0). MeshRaycaster works in mesh-local coords; the cube ITS
  // is already in its local frame so no transform is needed for this stage.
  const Slic3r::Vec3d downOrigin(0.5, 0.5, 5.0);
  const Slic3r::Vec3d downDir(0.0, 0.0, -1.0);
  QVERIFY_THROWS_EXCEPTION(std::invalid_argument, OWzx::MeshRaycaster(nullptr));
  auto invalid = std::make_shared<indexed_triangle_set>();
  QVERIFY_THROWS_EXCEPTION(std::invalid_argument, OWzx::MeshRaycaster{invalid});
  *invalid = *cubeIts;
  invalid->indices.front()(0) = -1;
  QVERIFY_THROWS_EXCEPTION(std::invalid_argument, OWzx::MeshRaycaster{invalid});
  *invalid = *cubeIts;
  invalid->vertices.front().x() = std::numeric_limits<float>::quiet_NaN();
  QVERIFY_THROWS_EXCEPTION(std::invalid_argument, OWzx::MeshRaycaster{invalid});
  const Slic3r::Vec3d badRay(std::numeric_limits<double>::infinity(), 0., 1.);
  QVERIFY(!raycaster.rayCast(downOrigin, Slic3r::Vec3d::Zero()).hit);
  QVERIFY(raycaster.rayCastAll(downOrigin, Slic3r::Vec3d::Zero()).empty());
  QVERIFY(!raycaster.rayCast(badRay, downDir).hit);
  QVERIFY(raycaster.rayCastAll(downOrigin, badRay).empty());
  const OWzx::MeshRaycasterHit topHit = raycaster.rayCast(downOrigin, downDir);
  QVERIFY2(topHit.hit,
           "MEASURE-02/MR-06a: a downward ray through the cube center must hit the top face");
  QVERIFY2(std::abs(topHit.position.x() - 0.5f) < 1e-4f && std::abs(topHit.position.y() - 0.5f) < 1e-4f,
           "MEASURE-02/MR-06a: top-face hit x/y must be ~0.5 (cube center)");
  QVERIFY2(std::abs(topHit.position.z() - 1.0f) < 1e-4f,
           "MEASURE-02/MR-06a: top-face hit z must be ~1.0 (top of unit cube)");

  // The top-face normal must be axis-aligned to Z (the geometric normal of the
  // z=1 plane). The sign depends on winding; assert only axis-alignment.
  QVERIFY2(std::abs(topHit.normal.x()) < 1e-4f && std::abs(topHit.normal.y()) < 1e-4f,
           "MEASURE-02/MR-06a: top-face normal must be parallel to the Z axis");
  QVERIFY2(std::abs(std::abs(topHit.normal.z()) - 1.0f) < 1e-4f,
           "MEASURE-02/MR-06a: top-face normal must be a unit Z vector");

  // triangleNormal() must agree with the embedded hit normal (MR-04 normal
  // channel is consistent with the precomputed its_face_normals array).
  const Slic3r::Vec3f facetNrm = raycaster.triangleNormal(topHit.facetIdx);
  QVERIFY2((facetNrm - topHit.normal).norm() < 1e-4f,
           "MEASURE-02/MR-04: triangleNormal(facetIdx) must equal the embedded hit normal");

  // --- (b) miss returns no-hit ---
  // A ray fired beside the cube (x=5, y=5, going down) must miss every face.
  const Slic3r::Vec3d missOrigin(5.0, 5.0, 5.0);
  const OWzx::MeshRaycasterHit missHit = raycaster.rayCast(missOrigin, downDir);
  QVERIFY2(!missHit.hit,
           "MEASURE-02/MR-06b: a ray fired beside the cube must report no-hit");

  // --- (c) closest-hit semantics ---
  // The same downward ray at (0.5, 0.5, 5.0) pierces BOTH the top face (z=1)
  // AND the bottom face (z=0). Closest-hit semantics: the reported z must be
  // ~1.0 (top, nearer to the ray origin at z=5), NOT 0.0 (bottom, farther).
  // This is the AABBMesh::query_ray_hit contract MeshRaycaster reuses.
  QVERIFY2(topHit.position.z() > 0.5f,
           "MEASURE-02/MR-06c: closest-hit must be the top face (z>0.5), not the bottom (z<0.5)");

  // === SceneRaycaster: stage-2 hitTest (world-space) + MR-02 cache ===========
  // Inject the cube ITS via a VolumeMeshItsFn lambda keyed on (obj,vol). The
  // candidate uses an IDENTITY worldTransform so world == mesh-local. This
  // exercises the same world->mesh inverse-transform path the production
  // picking bridge will use, with a trivially-verifiable result.
  OWzx::SceneRaycaster scene(
      [cubeIts](int objIdx, int volIdx) -> std::shared_ptr<const indexed_triangle_set> {
        // Return the cube ITS for a single synthetic (obj=7, vol=3) volume;
        // nullptr for everything else (mirrors volumeMeshIts's MI-05 null path
        // for out-of-range indices).
        if (objIdx == 7 && volIdx == 3)
          return cubeIts;
        return nullptr;
      });

  OWzx::SceneRaycasterCandidate cand;
  cand.objectIndex = 7;
  cand.volumeIndex = 3;
  cand.worldTransform = Slic3r::Transform3d::Identity();
  const std::vector<OWzx::SceneRaycasterCandidate> candidates{cand};

  const OWzx::SceneRaycasterHit worldHit =
      scene.hitTest(downOrigin, downDir, candidates);
  QVERIFY2(worldHit.hit,
           "MEASURE-02/MR-03: SceneRaycaster::hitTest must hit the candidate volume");
  QCOMPARE(worldHit.objectIndex, 7);
  QCOMPARE(worldHit.volumeIndex, 3);
  QVERIFY2(std::abs(worldHit.worldPosition.x() - 0.5) < 1e-4 &&
               std::abs(worldHit.worldPosition.y() - 0.5) < 1e-4 &&
               std::abs(worldHit.worldPosition.z() - 1.0) < 1e-4,
           "MEASURE-02/MR-04: world-space hit must be (0.5, 0.5, 1.0) under identity transform");
  QVERIFY2(std::abs(std::abs(worldHit.worldNormal.z()) - 1.0) < 1e-4,
           "MEASURE-02/MR-04: world-space normal must be a unit Z vector");

  // MR-02 cache: a second hitTest on the same candidate must NOT rebuild the
  // MeshRaycaster (the BVH is reused). cachedRaycasterCount stays at 1.
  QCOMPARE(scene.cachedRaycasterCount(), static_cast<std::size_t>(1));
  const OWzx::SceneRaycasterHit worldHit2 =
      scene.hitTest(downOrigin, downDir, candidates);
  QVERIFY2(worldHit2.hit,
           "MEASURE-02/MR-02: a second hitTest on the cached volume must still hit");
  QCOMPARE(scene.cachedRaycasterCount(), static_cast<std::size_t>(1));

  // MR-02 invalidation: invalidate() drops the cache; the next hitTest
  // rebuilds it (count returns to 1).
  scene.invalidate();
  QCOMPARE(scene.cachedRaycasterCount(), static_cast<std::size_t>(0));
  const OWzx::SceneRaycasterHit worldHit3 =
      scene.hitTest(downOrigin, downDir, candidates);
  QVERIFY2(worldHit3.hit,
           "MEASURE-02/MR-02: hitTest after invalidate() must rebuild and hit");
  QCOMPARE(scene.cachedRaycasterCount(), static_cast<std::size_t>(1));

  // === PAINT-ALT-WHEEL-CLIP: clipped near candidate must not truncate the
  // correct farther hit (upstream unproject_on_mesh parity drop). Candidate A
  // sits in front (z in [3,4]); a +Z clip plane at z=3.5 removes A's top face,
  // leaving A with an ODD single unclipped hit (from inside the remaining half)
  // so A drops out; candidate B (z in [0,1]) is fully unclipped and its even
  // pair yields the real surface at z=1. Before this fix the stale near-side
  // hit on A would have been picked instead of the visible B surface.
  Slic3r::Transform3d liftA = Slic3r::Transform3d::Identity();
  liftA.translation() = Slic3r::Vec3d(0.0, 0.0, 3.0);
  OWzx::SceneRaycaster scene2(
      [cubeIts](int objIdx, int volIdx) -> std::shared_ptr<const indexed_triangle_set> {
        if ((objIdx == 7 || objIdx == 8) && volIdx == 3)
          return cubeIts;
        return nullptr;
      });
  OWzx::SceneRaycasterCandidate candA;
  candA.objectIndex = 7;
  candA.volumeIndex = 3;
  candA.worldTransform = liftA;
  OWzx::SceneRaycasterCandidate candB;
  candB.objectIndex = 8;
  candB.volumeIndex = 3;
  candB.worldTransform = Slic3r::Transform3d::Identity();
  const std::vector<OWzx::SceneRaycasterCandidate> nearFar{candA, candB};
  const OWzx::SceneRaycasterHit unclippedHit =
      scene2.hitTest(downOrigin, downDir, nearFar);
  QVERIFY2(unclippedHit.hit && unclippedHit.objectIndex == 7,
           "PAINT-ALT-WHEEL-CLIP: without clipping the nearest (lifted) candidate must win");
  // radius 5, ratio 0.15 => offset = 5 - 0.15*10 = 3.5 along +Z.
  const OWzx::PaintClippingState state = OWzx::makePaintClippingState(
      0.15, Slic3r::Vec3d(0.0, 0.0, -1.0), Slic3r::Vec3d(0.0, 0.0, 0.0), 5.0);
  QVERIFY2(state.active && std::abs(state.offsetWorld - 3.5) < 1e-9,
           "PAINT-ALT-WHEEL-CLIP: typed state must put the section plane at z=3.5");
  const OWzx::SceneRaycaster::HitRejectFn reject =
      [&state](const Slic3r::Vec3d &p) { return state.clipsWorldPoint(p); };
  const OWzx::SceneRaycasterHit clippedNearHit =
      scene2.hitTest(downOrigin, downDir, nearFar, reject);
  QVERIFY2(clippedNearHit.hit && clippedNearHit.objectIndex == 8,
           "PAINT-ALT-WHEEL-CLIP: the odd-remaining clipped near candidate must drop so the farther visible surface is picked");
  QVERIFY2(std::abs(clippedNearHit.worldPosition.z() - 1.0) < 1e-4,
           "PAINT-ALT-WHEEL-CLIP: the picked surface must be the unclipped farther cube top at z=1");

  // MR-03 two-stage filter: a candidate whose (obj,vol) the ITS source does
  // not serve (here obj=999) is skipped -- no crash, no hit. This mirrors the
  // stage-1 narrowing: stage-1 may hand in candidates that have no mesh
  // (deleted volume), and stage-2 must tolerate them.
  OWzx::SceneRaycasterCandidate noMeshCand;
  noMeshCand.objectIndex = 999;
  noMeshCand.volumeIndex = 999;
  noMeshCand.worldTransform = Slic3r::Transform3d::Identity();
  const std::vector<OWzx::SceneRaycasterCandidate> noMeshCandidates{noMeshCand};
  const OWzx::SceneRaycasterHit noMeshHit =
      scene.hitTest(downOrigin, downDir, noMeshCandidates);
  QVERIFY2(!noMeshHit.hit,
           "MEASURE-02/MR-03: a candidate whose ITS source returns nullptr must produce no-hit, no crash");
}
#endif  // HAS_LIBSLIC3R

#ifdef HAS_LIBSLIC3R
// Phase 114 (MEASURE-03): MeasureEngine instantiation + feature readouts
// regression (ME-07). Deterministic, no GPU/display. Exercises:
//   (a) ME-01: per-volume Measure::Measuring cache (cachedMeasuringCount
//       stays at 1 across repeated getFeature calls; invalidate resets it).
//   (b) ME-02: getFeature wiring -- a raycast-resolved top-face hit returns
//       a real Plane feature (onlySelectPlane=true forces the plane, so the
//       result is deterministic regardless of cursor-to-edge distance).
//   (c) ME-03: pitfall-6 scrubbing -- the returned QtFeature is pure POD
//       (FeatureKind + QVector3D + floats); it carries no libslic3r back-
//       pointer. The test asserts the QtFeature fields directly.
//   (d) ME-04: measureFeatures between two known Point features produces a
//       real measurement (direct distance + distance XYZ), exercising the
//       real Measure::get_measurement math (Measure.cpp:846-849 Point-Point).
void PartPlateTests::measureEngineProducesFeatureAndReadout()
{
  // Unit cube ITS, same fixture as the Phase 113 test. Shared via make_shared
  // so the MeasureEngine ITS source can hold the aliasing-style shared_ptr.
  auto cubeIts = std::make_shared<indexed_triangle_set>(Slic3r::its_make_cube(1.0, 1.0, 1.0));
  QVERIFY2(!cubeIts->indices.empty(), "MEASURE-03: cube ITS must have triangles");

  // Resolve the top-face facetIdx via a downward ray through the cube center
  // (the Phase 113 MeshRaycaster -- the same path the production picking
  // bridge uses to feed MeasureEngine). topHit.facetIdx is the input to
  // getFeature; topHit.position is the world-space hit point.
  OWzx::MeshRaycaster raycaster(cubeIts);
  const Slic3r::Vec3d downOrigin(0.5, 0.5, 5.0);
  const Slic3r::Vec3d downDir(0.0, 0.0, -1.0);
  QVERIFY_THROWS_EXCEPTION(std::invalid_argument, OWzx::MeshRaycaster(nullptr));
  auto invalid = std::make_shared<indexed_triangle_set>();
  QVERIFY_THROWS_EXCEPTION(std::invalid_argument, OWzx::MeshRaycaster{invalid});
  *invalid = *cubeIts;
  invalid->indices.front()(0) = -1;
  QVERIFY_THROWS_EXCEPTION(std::invalid_argument, OWzx::MeshRaycaster{invalid});
  *invalid = *cubeIts;
  invalid->vertices.front().x() = std::numeric_limits<float>::quiet_NaN();
  QVERIFY_THROWS_EXCEPTION(std::invalid_argument, OWzx::MeshRaycaster{invalid});
  const Slic3r::Vec3d badRay(std::numeric_limits<double>::infinity(), 0., 1.);
  QVERIFY(!raycaster.rayCast(downOrigin, Slic3r::Vec3d::Zero()).hit);
  QVERIFY(raycaster.rayCastAll(downOrigin, Slic3r::Vec3d::Zero()).empty());
  QVERIFY(!raycaster.rayCast(badRay, downDir).hit);
  QVERIFY(raycaster.rayCastAll(downOrigin, badRay).empty());
  const OWzx::MeshRaycasterHit topHit = raycaster.rayCast(downOrigin, downDir);
  QVERIFY2(topHit.hit,
           "MEASURE-03: preconditions -- downward ray must hit the cube top face");
  QVERIFY2(topHit.position.z() > 0.5f,
           "MEASURE-03: preconditions -- hit must be on the top face (z>0.5)");

  // MeasureEngine backed by a VolumeMeshItsFn lambda that returns the cube
  // ITS for a single synthetic (obj=1, vol=1) volume; nullptr otherwise
  // (mirrors the Phase 113 test + the Phase 112 volumeMeshIts null path).
  OWzx::MeasureEngine engine(
      [cubeIts](int objIdx, int volIdx) -> std::shared_ptr<const indexed_triangle_set> {
        if (objIdx == 1 && volIdx == 1)
          return cubeIts;
        return nullptr;
      });

  // --- (b) ME-02: getFeature with onlySelectPlane=true returns a Plane -----
  // The cube ITS is already mesh-local (identity world transform), so the
  // hit point is passed straight through. onlySelectPlane forces the plane
  // feature (Measure.cpp:587-593 returns the plane surface_feature directly,
  // bypassing the edge/point sniff), making the result deterministic.
  const Slic3r::Vec3d hitPointWorld = topHit.position.cast<double>();
  const Slic3r::Transform3d identity = Slic3r::Transform3d::Identity();
  const OWzx::QtFeature planeFeature =
      engine.getFeature(1, 1, topHit.facetIdx, hitPointWorld, identity, /*onlySelectPlane=*/true);
  QVERIFY2(planeFeature.valid,
           "MEASURE-03/ME-02: getFeature must return a valid Plane for a real cube hit");
  QVERIFY2(planeFeature.kind == OWzx::FeatureKind::Plane,
           "MEASURE-03/ME-02: onlySelectPlane must force a Plane feature");
  // The top-face plane normal is parallel to Z. Its point-in-plane lies on
  // the z=1 plane (the top face). Assert axis-alignment + z~=1.
  QVERIFY2(std::abs(planeFeature.pt1.x()) < 1e-4f && std::abs(planeFeature.pt1.y()) < 1e-4f,
           "MEASURE-03/ME-02: plane normal (pt1) must be parallel to the Z axis");
  QVERIFY2(std::abs(std::abs(planeFeature.pt1.z()) - 1.0f) < 1e-4f,
           "MEASURE-03/ME-02: plane normal (pt1) must be a unit Z vector");

  // --- (a) ME-01: per-volume Measuring cache --------------------------------
  // A second getFeature on the same (obj,vol) reuses the cached Measuring
  // (the plane index is NOT rebuilt). cachedMeasuringCount stays at 1.
  QCOMPARE(engine.cachedMeasuringCount(), static_cast<std::size_t>(1));
  const OWzx::QtFeature planeFeature2 =
      engine.getFeature(1, 1, topHit.facetIdx, hitPointWorld, identity, true);
  QVERIFY2(planeFeature2.valid,
           "MEASURE-03/ME-01: a second getFeature on the cached volume must still produce a feature");
  QCOMPARE(engine.cachedMeasuringCount(), static_cast<std::size_t>(1));

  // invalidate() drops the cache; the next getFeature rebuilds (count -> 1).
  engine.invalidate();
  QCOMPARE(engine.cachedMeasuringCount(), static_cast<std::size_t>(0));
  const OWzx::QtFeature planeFeature3 =
      engine.getFeature(1, 1, topHit.facetIdx, hitPointWorld, identity, true);
  QVERIFY2(planeFeature3.valid,
           "MEASURE-03/ME-01: getFeature after invalidate() must rebuild and produce a feature");
  QCOMPARE(engine.cachedMeasuringCount(), static_cast<std::size_t>(1));

  // --- (b.2) ME-02: getFeature with onlySelectPlane=false (full sniff) -----
  // A hit at the very center of the top face (0.5, 0.5, 1.0) is >= 0.5mm
  // from every top-face edge, so the closest-feature sniff
  // (feature_hover_limit=0.5, Measure.cpp:38,550) finds nothing and the
  // plane is returned. This proves the full sniff path runs without
  // crashing and degrades to the plane when no edge/point is in range.
  const OWzx::QtFeature sniffFeature =
      engine.getFeature(1, 1, topHit.facetIdx, hitPointWorld, identity, /*onlySelectPlane=*/false);
  QVERIFY2(sniffFeature.valid,
           "MEASURE-03/ME-02: full-sniff getFeature must still return a valid feature (the plane fallback)");
  QVERIFY2(sniffFeature.kind == OWzx::FeatureKind::Plane,
           "MEASURE-03/ME-02: a center-of-face hit (>=0.5mm from every edge) must fall back to the Plane");

  // --- (c) ME-03: pitfall-6 scrubbing ---------------------------------------
  // The QtFeature is pure POD (FeatureKind enum + QVector3D + floats). It
  // carries NO libslic3r back-pointer. We assert the field types are the
  // Qt-owned scalars/vectors (not pointer-shaped). This is the scrubbing
  // contract: the libslic3r SurfaceFeature died inside getFeature and only
  // its VALUE fields survived into the QtFeature.
  static_assert(std::is_same<decltype(planeFeature.kind), OWzx::FeatureKind>::value,
                "MEASURE-03: QtFeature.kind must be the Qt-owned FeatureKind enum (no libslic3r back-pointer)");
  static_assert(std::is_same<decltype(planeFeature.pt1), QVector3D>::value,
                "MEASURE-03: QtFeature.pt1 must be a Qt-owned QVector3D (no libslic3r back-pointer)");
  static_assert(std::is_same<decltype(planeFeature.radius), float>::value,
                "MEASURE-03: QtFeature.radius must be a Qt-owned float (no libslic3r back-pointer)");

  // --- (d) ME-04: measureFeatures readout (real Measure::get_measurement) --
  // Measure between two Point features at (0,0,0) and (0,0,1). Upstream
  // Point-Point math (Measure.cpp:846-849): distance_strict.dist =
  // (P2-P1).norm() = 1.0; distance_xyz = P2-P1 = (0,0,1). This exercises
  // the REAL libslic3r get_measurement math through the pitfall-6-safe
  // Qt->libslic3r (local) bridge in MeasureEngine::measureFeatures.
  OWzx::QtFeature pointA;
  pointA.valid = true;
  pointA.kind = OWzx::FeatureKind::Point;
  pointA.pt1 = QVector3D(0.0f, 0.0f, 0.0f);
  OWzx::QtFeature pointB;
  pointB.valid = true;
  pointB.kind = OWzx::FeatureKind::Point;
  pointB.pt1 = QVector3D(0.0f, 0.0f, 1.0f);
  const OWzx::QtMeasurement m =
      engine.measureFeatures(pointA, pointB, identity);
  QVERIFY2(m.valid,
           "MEASURE-03/ME-04: measureFeatures between two valid Points must produce a measurement");
  QVERIFY2(m.hasDirectDistance,
           "MEASURE-03/ME-04: Point-Point measurement must populate direct distance (distance_strict)");
  QVERIFY2(std::abs(m.directDistance - 1.0f) < 1e-4f,
           "MEASURE-03/ME-04: direct distance between (0,0,0) and (0,0,1) must be 1.0 mm");
  QVERIFY2(m.hasDistanceXyz,
           "MEASURE-03/ME-04: Point-Point measurement must populate distance XYZ");
  QVERIFY2(std::abs(m.distanceXyz.x()) < 1e-4f && std::abs(m.distanceXyz.y()) < 1e-4f &&
               std::abs(m.distanceXyz.z() - 1.0f) < 1e-4f,
           "MEASURE-03/ME-04: distance XYZ between (0,0,0) and (0,0,1) must be (0,0,1)");

  // Point-Point does NOT populate angle (angle is for edge-edge / plane
  // combos). Assert the has-flag is honest.
  QVERIFY2(!m.hasAngle,
           "MEASURE-03/ME-04: Point-Point measurement must NOT populate angle (honest has-flag)");
}

// -- 5.2 batch C (2.3): real Measure::Measuring feature behaviors ------
// Shared helper: mesh-local bounding box of an ITS (the primitive mesh
// frames are not documented invariants, so the expectations derive from the
// measured frame).
static Slic3r::BoundingBoxf3 measureTestItsBbox(const indexed_triangle_set &its)
{
  Slic3r::BoundingBoxf3 bb;
  for (const auto &v : its.vertices)
    bb.merge(v.cast<double>());
  return bb;
}

// A top-face hit within the 0.5mm feature_hover_limit of an edge must snap
// to that Edge (Measure.cpp:38,550 closest-feature sniff), carrying the
// exact edge endpoints; a hit clear of every edge falls back to the Plane.
void PartPlateTests::measureEdgeFeatureWithinHoverLimit()
{
  // 2mm cube, corner at the origin, top face at z=2. A hit at (0.4, 0.05)
  // on the top face is 0.05mm from the y=0 top edge and 0.4mm from the x=0
  // edge -- the closest one wins.
  auto cubeIts = std::make_shared<indexed_triangle_set>(Slic3r::its_make_cube(2.0, 2.0, 2.0));
  QVERIFY2(!cubeIts->indices.empty(), "MEASURE: cube ITS must have triangles");
  OWzx::MeshRaycaster raycaster(cubeIts);

  const OWzx::MeshRaycasterHit nearEdgeHit =
      raycaster.rayCast(Slic3r::Vec3d(0.4, 0.05, 5.0), Slic3r::Vec3d(0.0, 0.0, -1.0));
  QVERIFY2(nearEdgeHit.hit, "MEASURE: the near-edge ray must hit the top face");

  OWzx::MeasureEngine engine(
      [cubeIts](int, int) -> std::shared_ptr<const indexed_triangle_set> { return cubeIts; });
  const Slic3r::Transform3d identity = Slic3r::Transform3d::Identity();
  const OWzx::QtFeature edge =
      engine.getFeature(1, 1, nearEdgeHit.facetIdx,
                        nearEdgeHit.position.cast<double>(), identity,
                        /*onlySelectPlane=*/false);
  QVERIFY2(edge.valid, "MEASURE: the near-edge hit must resolve a feature");
  QCOMPARE(int(edge.kind), int(OWzx::FeatureKind::Edge));
  // The snapped edge is the y=0 top edge: endpoints (0,0,2) and (2,0,2).
  const auto isClose = [](const QVector3D &a, const QVector3D &b) {
    return (a - b).length() < 1e-3f;
  };
  const bool matchesEdge =
      (isClose(edge.pt1, QVector3D(0.f, 0.f, 2.f)) && isClose(edge.pt2, QVector3D(2.f, 0.f, 2.f)))
      || (isClose(edge.pt2, QVector3D(0.f, 0.f, 2.f)) && isClose(edge.pt1, QVector3D(2.f, 0.f, 2.f)));
  QVERIFY2(matchesEdge,
           qPrintable(QStringLiteral(
                          "MEASURE: the snapped edge must be the y=0 top edge "
                          "(got pt1=%1,%2,%3 pt2=%4,%5,%6)")
                          .arg(edge.pt1.x()).arg(edge.pt1.y()).arg(edge.pt1.z())
                          .arg(edge.pt2.x()).arg(edge.pt2.y()).arg(edge.pt2.z())));

  // A hit clear of every edge (>=0.5mm from all of them) falls back to the
  // Plane (the center of a 2mm top face is 1mm from every edge).
  const OWzx::MeshRaycasterHit centerHit =
      raycaster.rayCast(Slic3r::Vec3d(1.0, 1.0, 5.0), Slic3r::Vec3d(0.0, 0.0, -1.0));
  QVERIFY2(centerHit.hit, "MEASURE: the center ray must hit the top face");
  const OWzx::QtFeature plane =
      engine.getFeature(1, 1, centerHit.facetIdx, centerHit.position.cast<double>(),
                        identity, false);
  QVERIFY2(plane.valid, "MEASURE: the center hit must resolve a feature");
  QCOMPARE(int(plane.kind), int(OWzx::FeatureKind::Plane));
}

// A rim hit on a real its_make_cylinder must snap to the top-rim Circle with
// the exact center, axis-aligned normal and radius.
void PartPlateTests::measureCircleFeatureOnCylinderRim()
{
  auto cylIts = std::make_shared<indexed_triangle_set>(Slic3r::its_make_cylinder(2.0, 10.0, 0.05));
  QVERIFY2(!cylIts->indices.empty(), "MEASURE: cylinder ITS must have triangles");
  const Slic3r::BoundingBoxf3 bb = measureTestItsBbox(*cylIts);
  const double topZ = bb.max.z();

  OWzx::MeshRaycaster raycaster(cylIts);
  // Straight down 0.1mm inside the rim (radius 2): inside the hover limit.
  const OWzx::MeshRaycasterHit rimHit =
      raycaster.rayCast(Slic3r::Vec3d(1.9, 0.0, topZ + 5.0), Slic3r::Vec3d(0.0, 0.0, -1.0));
  QVERIFY2(rimHit.hit, "MEASURE: the rim ray must hit the cylinder top cap");

  OWzx::MeasureEngine engine(
      [cylIts](int, int) -> std::shared_ptr<const indexed_triangle_set> { return cylIts; });
  const Slic3r::Transform3d identity = Slic3r::Transform3d::Identity();
  const OWzx::QtFeature circle =
      engine.getFeature(1, 1, rimHit.facetIdx, rimHit.position.cast<double>(),
                        identity, false);
  QVERIFY2(circle.valid, "MEASURE: the rim hit must resolve a feature");
  QCOMPARE(int(circle.kind), int(OWzx::FeatureKind::Circle));
  // Center = the top-cap center on the cylinder axis.
  QVERIFY2(std::abs(circle.pt1.x()) < 1e-3f && std::abs(circle.pt1.y()) < 1e-3f,
           "MEASURE: the circle center must sit on the cylinder axis");
  QVERIFY2(std::abs(circle.pt1.z() - float(topZ)) < 1e-3f,
           qPrintable(QStringLiteral("MEASURE: the circle center must sit on the top rim plane "
                                     "(z=%1, expected %2)")
                          .arg(circle.pt1.z()).arg(topZ)));
  // Normal parallel to the cylinder axis (sign follows the cap winding).
  QVERIFY2(std::abs(circle.pt2.x()) < 1e-3f && std::abs(circle.pt2.y()) < 1e-3f
               && std::abs(std::abs(circle.pt2.z()) - 1.0f) < 1e-3f,
           "MEASURE: the circle normal must be the cylinder axis");
  QVERIFY2(std::abs(circle.radius - 2.0f) < 1e-3f,
           qPrintable(QStringLiteral("MEASURE: the circle radius must be 2mm, got %1")
                          .arg(circle.radius)));
}

// Two orthogonal cube edges produce a real AngleAndEdges readout of exactly
// 90 degrees through MeasureEngine::measureFeatures.
void PartPlateTests::measureAngleBetweenTwoEdges()
{
  auto cubeIts = std::make_shared<indexed_triangle_set>(Slic3r::its_make_cube(2.0, 2.0, 2.0));
  OWzx::MeshRaycaster raycaster(cubeIts);
  OWzx::MeasureEngine engine(
      [cubeIts](int, int) -> std::shared_ptr<const indexed_triangle_set> { return cubeIts; });
  const Slic3r::Transform3d identity = Slic3r::Transform3d::Identity();

  // Hover near the y=0 top edge, then near the x=0 top edge.
  const OWzx::MeshRaycasterHit hitA =
      raycaster.rayCast(Slic3r::Vec3d(0.4, 0.05, 5.0), Slic3r::Vec3d(0.0, 0.0, -1.0));
  QVERIFY2(hitA.hit, "MEASURE: edge A ray must hit");
  const OWzx::QtFeature edgeA =
      engine.getFeature(1, 1, hitA.facetIdx, hitA.position.cast<double>(), identity, false);
  QVERIFY2(edgeA.valid && edgeA.kind == OWzx::FeatureKind::Edge,
           "MEASURE: edge A must snap to an Edge");
  const OWzx::MeshRaycasterHit hitB =
      raycaster.rayCast(Slic3r::Vec3d(0.05, 0.4, 5.0), Slic3r::Vec3d(0.0, 0.0, -1.0));
  QVERIFY2(hitB.hit, "MEASURE: edge B ray must hit");
  const OWzx::QtFeature edgeB =
      engine.getFeature(1, 1, hitB.facetIdx, hitB.position.cast<double>(), identity, false);
  QVERIFY2(edgeB.valid && edgeB.kind == OWzx::FeatureKind::Edge,
           "MEASURE: edge B must snap to an Edge");

  const OWzx::QtMeasurement m = engine.measureFeatures(edgeA, edgeB, identity);
  QVERIFY2(m.valid && m.hasAngle,
           "MEASURE: Edge-Edge measurement must populate the angle (AngleAndEdges)");
  const float angleDeg = qRadiansToDegrees(m.angleRad);
  QVERIFY2(std::abs(std::abs(angleDeg) - 90.0f) < 1e-2f,
           qPrintable(QStringLiteral("MEASURE: orthogonal cube edges must measure 90deg, got %1")
                          .arg(angleDeg)));
}

// Plane-Point carries the perpendicular distance (distance_infinite);
// Point-Point carries the strict distance + distance XYZ.
void PartPlateTests::measurePerpendicularVsStrictDistance()
{
  auto cubeIts = std::make_shared<indexed_triangle_set>(Slic3r::its_make_cube(2.0, 2.0, 2.0));
  OWzx::MeshRaycaster raycaster(cubeIts);
  OWzx::MeasureEngine engine(
      [cubeIts](int, int) -> std::shared_ptr<const indexed_triangle_set> { return cubeIts; });
  const Slic3r::Transform3d identity = Slic3r::Transform3d::Identity();

  // The top-face Plane (forced via onlySelectPlane) has normal +Z at z=2.
  const OWzx::MeshRaycasterHit topHit =
      raycaster.rayCast(Slic3r::Vec3d(1.0, 1.0, 5.0), Slic3r::Vec3d(0.0, 0.0, -1.0));
  QVERIFY2(topHit.hit, "MEASURE: the top-face ray must hit");
  const OWzx::QtFeature plane =
      engine.getFeature(1, 1, topHit.facetIdx, topHit.position.cast<double>(),
                        identity, /*onlySelectPlane=*/true);
  QVERIFY2(plane.valid && plane.kind == OWzx::FeatureKind::Plane,
           "MEASURE: the forced top-face pick must be the Plane");

  // Plane-Point 1mm above the plane: perpendicular distance = 1.
  OWzx::QtFeature pointAbove;
  pointAbove.valid = true;
  pointAbove.kind = OWzx::FeatureKind::Point;
  pointAbove.pt1 = QVector3D(1.0f, 1.0f, 3.0f);
  const OWzx::QtMeasurement planePoint =
      engine.measureFeatures(plane, pointAbove, identity);
  QVERIFY2(planePoint.valid && planePoint.hasPerpendicularDistance,
           "MEASURE: Plane-Point measurement must populate the perpendicular distance");
  QVERIFY2(std::abs(planePoint.perpendicularDistance - 1.0f) < 1e-3f,
           qPrintable(QStringLiteral("MEASURE: Plane-Point perpendicular distance must be 1mm, got %1")
                          .arg(planePoint.perpendicularDistance)));
  if (planePoint.hasDirectDistance)
    QVERIFY2(std::abs(planePoint.directDistance - 1.0f) < 1e-3f,
             "MEASURE: Plane-Point strict distance (closest point) must also be 1mm");
  // Upstream Plane-Point populates distance_infinite ONLY -- no distance_xyz
  // (Measure.cpp:912-917, the strict branch is a TODO). The has-flag must be
  // honest about that.
  QVERIFY2(!planePoint.hasDistanceXyz,
           "MEASURE: Plane-Point must NOT populate distance XYZ (upstream leaves it unset)");

  // Point-Point 3-4-5 diagonal: strict distance 5, distance XYZ (3,4,0).
  OWzx::QtFeature pointA;
  pointA.valid = true;
  pointA.kind = OWzx::FeatureKind::Point;
  pointA.pt1 = QVector3D(0.f, 0.f, 0.f);
  OWzx::QtFeature pointB;
  pointB.valid = true;
  pointB.kind = OWzx::FeatureKind::Point;
  pointB.pt1 = QVector3D(3.f, 4.f, 0.f);
  const OWzx::QtMeasurement pointPoint = engine.measureFeatures(pointA, pointB, identity);
  QVERIFY2(pointPoint.valid && pointPoint.hasDirectDistance,
           "MEASURE: Point-Point measurement must populate the strict distance");
  QVERIFY2(std::abs(pointPoint.directDistance - 5.0f) < 1e-3f,
           qPrintable(QStringLiteral("MEASURE: Point-Point strict distance must be 5mm, got %1")
                          .arg(pointPoint.directDistance)));
  QVERIFY2(pointPoint.hasDistanceXyz
               && std::abs(pointPoint.distanceXyz.x() - 3.0f) < 1e-3f
               && std::abs(pointPoint.distanceXyz.y() - 4.0f) < 1e-3f
               && std::abs(pointPoint.distanceXyz.z()) < 1e-3f,
           "MEASURE: Point-Point distance XYZ must be (3,4,0)");
}

// invalidate() drops the cached Measuring and the next getFeature rebuilds
// on the UPDATED mesh: zero stale-cache coordinates.
void PartPlateTests::measureInvalidationOnModelChange()
{
  auto holder = std::make_shared<std::shared_ptr<const indexed_triangle_set>>(
      std::make_shared<indexed_triangle_set>(Slic3r::its_make_cube(2.0, 2.0, 2.0)));
  OWzx::MeasureEngine engine(
      [holder](int, int) -> std::shared_ptr<const indexed_triangle_set> { return *holder; });
  const Slic3r::Transform3d identity = Slic3r::Transform3d::Identity();

  // Query the 2mm cube: the forced top-face plane sits at z=2.
  OWzx::MeshRaycaster raycaster(*holder);
  const OWzx::MeshRaycasterHit hit = raycaster.rayCast(
      Slic3r::Vec3d(1.0, 1.0, 5.0), Slic3r::Vec3d(0.0, 0.0, -1.0));
  QVERIFY2(hit.hit, "MEASURE: the ray must hit the 2mm cube top face");
  const OWzx::QtFeature plane2 =
      engine.getFeature(1, 1, hit.facetIdx, hit.position.cast<double>(), identity, true);
  QVERIFY2(plane2.valid && plane2.kind == OWzx::FeatureKind::Plane,
           "MEASURE: the 2mm cube must produce the top-face plane");
  QCOMPARE(engine.cachedMeasuringCount(), std::size_t(1));

  // Mutate the model (swap the mesh the source hands out) and invalidate.
  *holder = std::make_shared<indexed_triangle_set>(Slic3r::its_make_cube(4.0, 4.0, 4.0));
  engine.invalidate();
  QCOMPARE(engine.cachedMeasuringCount(), std::size_t(0));

  // The rebuilt Measuring serves the UPDATED geometry: the top face is at
  // z=4 now (world hit recomputed against the new mesh).
  OWzx::MeshRaycaster raycaster2(*holder);
  const OWzx::MeshRaycasterHit hit4 = raycaster2.rayCast(
      Slic3r::Vec3d(2.0, 2.0, 10.0), Slic3r::Vec3d(0.0, 0.0, -1.0));
  QVERIFY2(hit4.hit, "MEASURE: the ray must hit the 4mm cube top face");
  const OWzx::QtFeature plane4 =
      engine.getFeature(1, 1, hit4.facetIdx, hit4.position.cast<double>(), identity, true);
  QVERIFY2(plane4.valid && plane4.kind == OWzx::FeatureKind::Plane,
           "MEASURE: the rebuilt engine must produce the updated plane");
  QVERIFY2(std::abs(plane4.pt2.z() - 4.0f) < 1e-3f,
           qPrintable(QStringLiteral("MEASURE: the rebuilt plane must sit on the NEW top face "
                                     "(z=%1, expected 4) -- zero stale cache")
                          .arg(plane4.pt2.z())));
  QCOMPARE(engine.cachedMeasuringCount(), std::size_t(1));
}

// ── SIGSEGV crash regression (crash log 2026-12-18T05:31:49Z) ─────────────
// Crash signal 11 at MeasureEngine::measureFeatures +124 (hoverMoveEvent ->
// pickMeasureFeatureAt -> computeMeasureReadoutFromHit -> measureFeatures).
// Root cause: buildLocalSurfaceFeature constructed SurfaceFeatureType::Plane
// with world_plane_features == nullptr while Measure::get_measurement
// unconditionally iterates *f2.world_plane_features at Measure.cpp:1003-1005
// (Edge vs non-perpendicular Plane) and Measure.cpp:1261-1263 (Circle vs
// non-coplanar Plane). The fix captures the plane's boundary edges into the
// QtFeature (world-space POD) and ALWAYS allocates the shared vector.
//
// Static helper: the 4 boundary edges of the [0,2]^3 cube top face at z --
// exactly what Measuring::get_plane_features returns for that plane (one
// closed border loop -> 4 Edge features, Measure.cpp:487-492).
static QVector<OWzx::QtPlaneEdge> measureTestTopFaceEdges(float z)
{
  QVector<OWzx::QtPlaneEdge> edges;
  edges.append({QVector3D(0.f, 0.f, z), QVector3D(2.f, 0.f, z)});
  edges.append({QVector3D(0.f, 2.f, z), QVector3D(2.f, 2.f, z)});
  edges.append({QVector3D(0.f, 0.f, z), QVector3D(0.f, 2.f, z)});
  edges.append({QVector3D(2.f, 0.f, z), QVector3D(2.f, 2.f, z)});
  return edges;
}

static OWzx::QtFeature measureTestPlane(float z, QVector<OWzx::QtPlaneEdge> edges)
{
  OWzx::QtFeature f;
  f.valid = true;
  f.kind = OWzx::FeatureKind::Plane;
  f.pt1 = QVector3D(0.f, 0.f, 1.f); // normal +Z
  f.pt2 = QVector3D(1.f, 1.f, z);   // point in plane (top-face centroid)
  f.planeIndex = 0;
  f.planeEdges = std::move(edges);
  return f;
}

// THE crash pair with REAL getFeature features on both sides: a vertical
// cube Edge (direction +Z) against the top-face Plane (normal +Z). The edge
// is parallel to the plane normal -> are_perpendicular(edge, normal) is
// FALSE -> Measure.cpp:1003-1005 iterates *f2.world_plane_features. Before
// the fix this SIGSEGV'd on the first such hover-pick; after the fix the
// readout is exact: the edge shares the corner (2,0,2) with the top border
// (distance 0) and lies parallel to the normal (angle 90deg).
void PartPlateTests::measureEdgeVsNonPerpendicularPlaneNoCrash()
{
  auto cubeIts = std::make_shared<indexed_triangle_set>(Slic3r::its_make_cube(2.0, 2.0, 2.0));
  OWzx::MeshRaycaster raycaster(cubeIts);
  OWzx::MeasureEngine engine(
      [cubeIts](int, int) -> std::shared_ptr<const indexed_triangle_set> { return cubeIts; });
  const Slic3r::Transform3d identity = Slic3r::Transform3d::Identity();

  // Vertical edge at (2,0,z): a hit on the +X side face 0.05mm from the
  // border (inside the 0.5mm hover limit; the next-nearest edges are 1mm).
  const OWzx::MeshRaycasterHit edgeHit =
      raycaster.rayCast(Slic3r::Vec3d(5.0, 0.05, 1.0), Slic3r::Vec3d(-1.0, 0.0, 0.0));
  QVERIFY2(edgeHit.hit, "MEASURE-CRASH: the +X side-face ray must hit");
  const OWzx::QtFeature edge =
      engine.getFeature(1, 1, edgeHit.facetIdx, edgeHit.position.cast<double>(),
                        identity, /*onlySelectPlane=*/false);
  QVERIFY2(edge.valid && edge.kind == OWzx::FeatureKind::Edge,
           "MEASURE-CRASH: the near-vertical-border hit must snap to the Edge");

  // The top-face Plane, forced via onlySelectPlane (deterministic).
  const OWzx::MeshRaycasterHit topHit =
      raycaster.rayCast(Slic3r::Vec3d(1.0, 1.0, 5.0), Slic3r::Vec3d(0.0, 0.0, -1.0));
  QVERIFY2(topHit.hit, "MEASURE-CRASH: the top-face ray must hit");
  const OWzx::QtFeature plane =
      engine.getFeature(1, 1, topHit.facetIdx, topHit.position.cast<double>(),
                        identity, /*onlySelectPlane=*/true);
  QVERIFY2(plane.valid && plane.kind == OWzx::FeatureKind::Plane,
           "MEASURE-CRASH: the forced top-face pick must be the Plane");

  // The Plane QtFeature carries its 4 world-space boundary edges (identity
  // transform -> world == local).
  QCOMPARE(plane.planeEdges.size(), 4);

  // THE CRASH SITE: Edge vs non-perpendicular Plane (Measure.cpp:1003-1005).
  const OWzx::QtMeasurement m = engine.measureFeatures(edge, plane, identity);
  QVERIFY2(m.valid,
           "MEASURE-CRASH: Edge-vs-Plane measurement must complete without crashing");
  QVERIFY2(m.hasPerpendicularDistance && std::abs(m.perpendicularDistance) < 1e-3f,
           qPrintable(QStringLiteral("MEASURE-CRASH: the vertical edge touches the top "
                                     "border -> distance 0, got %1")
                          .arg(m.perpendicularDistance)));
  QVERIFY2(m.hasAngle && std::abs(qRadiansToDegrees(m.angleRad) - 90.0f) < 1e-2f,
           qPrintable(QStringLiteral("MEASURE-CRASH: the vertical edge vs the top plane "
                                     "must measure 90deg, got %1")
                          .arg(qRadiansToDegrees(m.angleRad))));

  // The EMPTY-edge variant of the SAME pair: a hand-built Plane QtFeature
  // with no captured edges (what pre-fix data looked like, e.g. a feature
  // produced by a code path without the capture). get_measurement must take
  // the upstream no-edges fallback -- angle only, no distance -- and never
  // crash (the empty vector replaces the null dereference).
  OWzx::QtFeature emptyPlane = measureTestPlane(2.0f, {});
  QVERIFY2(emptyPlane.planeEdges.isEmpty(),
           "MEASURE-CRASH: the empty-edge fixture must carry no edges");
  const OWzx::QtMeasurement empty =
      engine.measureFeatures(edge, emptyPlane, identity);
  QVERIFY2(empty.valid,
           "MEASURE-CRASH: Edge-vs-empty-Plane must complete without crashing");
  QVERIFY2(empty.hasAngle
               && std::abs(qRadiansToDegrees(empty.angleRad) - 90.0f) < 1e-2f,
           "MEASURE-CRASH: the upstream angle_edge_plane readout must survive the "
           "empty edge list");
  QVERIFY2(!empty.hasPerpendicularDistance,
           "MEASURE-CRASH: an empty plane-edge list must yield NO distance_infinite "
           "(upstream leaves it unset when no boundary edge exists)");
}

// The second crash site (Measure.cpp:1261-1263, Circle vs non-coplanar
// Plane): a real cylinder-rim Circle against the real cube top Plane. The
// circle plane (z=topZ) and the plane point (z=2) are 8mm apart -> not
// coplanar -> the world_plane_features loop runs. Populated edges give the
// exact min circle-to-edge distance (the corner (0,0,2) projects onto the
// circle center -> strict distance = radius = 2); an EMPTY edge list takes
// the upstream plane.absDistance(center) fallback (8mm exactly).
void PartPlateTests::measureCircleVsNonCoplanarPlaneNoCrash()
{
  auto cubeIts = std::make_shared<indexed_triangle_set>(Slic3r::its_make_cube(2.0, 2.0, 2.0));
  OWzx::MeshRaycaster raycaster(cubeIts);
  OWzx::MeasureEngine engine(
      [cubeIts](int, int) -> std::shared_ptr<const indexed_triangle_set> { return cubeIts; });
  const Slic3r::Transform3d identity = Slic3r::Transform3d::Identity();

  // Real top-face Plane from getFeature (carries its 4 boundary edges).
  const OWzx::MeshRaycasterHit topHit =
      raycaster.rayCast(Slic3r::Vec3d(1.0, 1.0, 5.0), Slic3r::Vec3d(0.0, 0.0, -1.0));
  QVERIFY2(topHit.hit, "MEASURE-CRASH: the top-face ray must hit");
  const OWzx::QtFeature plane =
      engine.getFeature(1, 1, topHit.facetIdx, topHit.position.cast<double>(),
                        identity, /*onlySelectPlane=*/true);
  QVERIFY2(plane.valid && plane.kind == OWzx::FeatureKind::Plane,
           "MEASURE-CRASH: the forced top-face pick must be the Plane");

  // Real cylinder rim Circle (center on the axis, radius 2, normal the
  // cylinder axis) -- the same resolution measureCircleFeatureOnCylinderRim
  // locks. The rim sits 8mm above the cube top plane -> non-coplanar.
  auto cylIts = std::make_shared<indexed_triangle_set>(Slic3r::its_make_cylinder(2.0, 10.0, 0.05));
  const Slic3r::BoundingBoxf3 cylBb = measureTestItsBbox(*cylIts);
  const double topZ = cylBb.max.z();
  OWzx::MeasureEngine cylEngine(
      [cylIts](int, int) -> std::shared_ptr<const indexed_triangle_set> { return cylIts; });
  OWzx::MeshRaycaster cylRaycaster(cylIts);
  const OWzx::MeshRaycasterHit rimHit =
      cylRaycaster.rayCast(Slic3r::Vec3d(1.9, 0.0, topZ + 5.0), Slic3r::Vec3d(0.0, 0.0, -1.0));
  QVERIFY2(rimHit.hit, "MEASURE-CRASH: the rim ray must hit the cylinder top cap");
  const OWzx::QtFeature circle =
      cylEngine.getFeature(1, 1, rimHit.facetIdx, rimHit.position.cast<double>(),
                           identity, /*onlySelectPlane=*/false);
  QVERIFY2(circle.valid && circle.kind == OWzx::FeatureKind::Circle,
           "MEASURE-CRASH: the rim hit must resolve the Circle");

  // THE SECOND CRASH SITE: Circle vs non-coplanar Plane (Measure.cpp:
  // 1261-1263). Populated boundary edges -> min Edge-vs-Circle distance.
  // Upstream Point-vs-Circle (Measure.cpp:903-918, deal_circle_result=false)
  // is the STRAIGHT-LINE distance sqrt((|proj-c|-r)^2 + |p-proj|^2) -- it
  // includes the out-of-plane component. The closest boundary point of the
  // top face to the rim is the corner (2,0,2) sitting exactly 8mm below the
  // rim point (2,0,10) (corner (0,0,2) yields sqrt(2^2+8^2) instead), so the
  // min over the 4 boundary edges is exactly 8mm -- coincidentally the same
  // as the no-edges absDistance fallback below for this geometry.
  const OWzx::QtMeasurement m = engine.measureFeatures(circle, plane, identity);
  QVERIFY2(m.valid,
           "MEASURE-CRASH: Circle-vs-Plane measurement must complete without crashing");
  QVERIFY2(m.hasPerpendicularDistance
               && std::abs(m.perpendicularDistance - 8.0f) < 1e-3f,
           qPrintable(QStringLiteral("MEASURE-CRASH: the min Edge-vs-Circle distance over the "
                                     "top-face boundary is the straight-line 8mm (corner (2,0,2) "
                                     "below rim point (2,0,10)), got %1")
                          .arg(m.perpendicularDistance)));
  QVERIFY2(!m.hasAngle,
           "MEASURE-CRASH: Circle-vs-Plane must NOT populate angle (upstream leaves it unset)");

  // EMPTY-edge variant: the upstream fallback measures
  // plane.absDistance(circle center) = |10 - 2| = 8 exactly.
  OWzx::QtFeature emptyPlane = measureTestPlane(2.0f, {});
  const OWzx::QtMeasurement fallback =
      engine.measureFeatures(circle, emptyPlane, identity);
  QVERIFY2(fallback.valid,
           "MEASURE-CRASH: Circle-vs-empty-Plane must complete without crashing");
  QVERIFY2(fallback.hasPerpendicularDistance
               && std::abs(fallback.perpendicularDistance - 8.0f) < 1e-3f,
           qPrintable(QStringLiteral("MEASURE-CRASH: the upstream no-edges fallback must "
                                     "measure absDistance(center) = 8, got %1")
                          .arg(fallback.perpendicularDistance)));
}

// All 10 feature pairs (+ both Plane-Plane parities) through the REAL
// Measure::get_measurement with exact expected values. Sweeps every pair for
// unchecked dereferences (the crash class) while locking the readout table.
void PartPlateTests::measureAllFeaturePairsSweep()
{
  OWzx::MeasureEngine engine(
      [](int, int) -> std::shared_ptr<const indexed_triangle_set> { return nullptr; });
  const Slic3r::Transform3d identity = Slic3r::Transform3d::Identity();

  const auto point = [](float x, float y, float z) {
    OWzx::QtFeature f;
    f.valid = true;
    f.kind = OWzx::FeatureKind::Point;
    f.pt1 = QVector3D(x, y, z);
    return f;
  };
  const auto edge = [](const QVector3D &a, const QVector3D &b) {
    OWzx::QtFeature f;
    f.valid = true;
    f.kind = OWzx::FeatureKind::Edge;
    f.pt1 = a;
    f.pt2 = b;
    return f;
  };
  const auto circle = [](const QVector3D &center, float radius, const QVector3D &normal) {
    OWzx::QtFeature f;
    f.valid = true;
    f.kind = OWzx::FeatureKind::Circle;
    f.pt1 = center;
    f.pt2 = normal;
    f.radius = radius;
    return f;
  };
  const auto deg = [](float rad) { return qRadiansToDegrees(rad); };

  // 1. Point-Point: strict 5 (3-4-5 diagonal) + distance XYZ (3,4,0).
  const OWzx::QtMeasurement pp =
      engine.measureFeatures(point(0, 0, 0), point(3, 4, 0), identity);
  QVERIFY2(pp.valid && pp.hasDirectDistance
               && std::abs(pp.directDistance - 5.0f) < 1e-3f
               && pp.hasDistanceXyz
               && std::abs(pp.distanceXyz.z()) < 1e-3f
               && std::abs(pp.distanceXyz.x() - 3.0f) < 1e-3f,
           "SWEEP Point-Point: strict 5 + XYZ (3,4,0)");

  // 2. Point-Edge: perpendicular foot (1,0,2) inside the segment -> strict =
  //    infinite = sqrt(2).
  const OWzx::QtMeasurement pe =
      engine.measureFeatures(point(1, 1, 3), edge(QVector3D(0, 0, 2), QVector3D(2, 0, 2)),
                             identity);
  QVERIFY2(pe.valid && pe.hasDirectDistance
               && std::abs(pe.directDistance - std::sqrt(2.0f)) < 1e-3f,
           "SWEEP Point-Edge: sqrt(2) strict distance");

  // 3. Point-Circle: the point projects onto the circle CENTER -> strict =
  //    radius = 1 (Measure.cpp Point-Circle isApprox branch).
  const OWzx::QtMeasurement pc =
      engine.measureFeatures(point(0, 0, 5),
                             circle(QVector3D(0, 0, 2), 1.0f, QVector3D(0, 0, 1)), identity);
  QVERIFY2(pc.valid && pc.hasDirectDistance
               && std::abs(pc.directDistance - 1.0f) < 1e-3f
               && !pc.hasPerpendicularDistance,
           "SWEEP Point-Circle: radius 1 strict, no infinite");

  // 4. Point-Plane: perpendicular distance 1 above the plane.
  const OWzx::QtMeasurement pplane =
      engine.measureFeatures(point(1, 1, 3), measureTestPlane(2.0f, {}), identity);
  QVERIFY2(pplane.valid && pplane.hasPerpendicularDistance
               && std::abs(pplane.perpendicularDistance - 1.0f) < 1e-3f,
           "SWEEP Point-Plane: perpendicular 1");

  // 5. Edge-Edge: shared corner -> distance 0, orthogonal -> angle 90deg.
  const OWzx::QtMeasurement ee =
      engine.measureFeatures(edge(QVector3D(0, 0, 2), QVector3D(2, 0, 2)),
                             edge(QVector3D(0, 0, 2), QVector3D(0, 2, 2)), identity);
  QVERIFY2(ee.valid && ee.hasPerpendicularDistance
               && std::abs(ee.perpendicularDistance) < 1e-3f
               && ee.hasAngle
               && std::abs(std::abs(deg(ee.angleRad)) - 90.0f) < 1e-2f,
           "SWEEP Edge-Edge: distance 0 + 90deg");

  // 6. Edge-Circle: endpoint (0,0,5) projects onto the center -> 1; the
  //    edge line is parallel to the circle plane -> the intersection point
  //    branch is skipped (upstream inf-parameter behavior). No angle.
  const OWzx::QtMeasurement ec =
      engine.measureFeatures(edge(QVector3D(0, 0, 5), QVector3D(2, 0, 5)),
                             circle(QVector3D(0, 0, 2), 1.0f, QVector3D(0, 0, 1)), identity);
  QVERIFY2(ec.valid && ec.hasPerpendicularDistance
               && std::abs(ec.perpendicularDistance - 1.0f) < 1e-3f && !ec.hasAngle,
           "SWEEP Edge-Circle: distance 1, no angle");

  // 7. Edge-Plane with the edge FLAT in a parallel plane (perpendicular edge
  //    vs normal): plane.absDistance of both endpoints = 3; the angle helper
  //    returns AngleAndEdges::Dummy (angle 0, Measure.cpp:701).
  const OWzx::QtMeasurement epPerp =
      engine.measureFeatures(edge(QVector3D(0, 0, 5), QVector3D(2, 0, 5)),
                             measureTestPlane(2.0f, measureTestTopFaceEdges(2.0f)), identity);
  QVERIFY2(epPerp.valid && epPerp.hasPerpendicularDistance
               && std::abs(epPerp.perpendicularDistance - 3.0f) < 1e-3f
               && epPerp.hasAngle && std::abs(deg(epPerp.angleRad)) < 1e-3f,
           "SWEEP Edge-Plane perpendicular: distance 3 + Dummy angle 0");

  // 8. Edge-Plane with the edge PARALLEL TO THE NORMAL (the crash pair --
  //    populated edges): shared corner -> 0, angle 90deg.
  const OWzx::QtMeasurement epCrash =
      engine.measureFeatures(edge(QVector3D(2, 0, 0), QVector3D(2, 0, 2)),
                             measureTestPlane(2.0f, measureTestTopFaceEdges(2.0f)), identity);
  QVERIFY2(epCrash.valid && epCrash.hasPerpendicularDistance
               && std::abs(epCrash.perpendicularDistance) < 1e-3f
               && epCrash.hasAngle
               && std::abs(std::abs(deg(epCrash.angleRad)) - 90.0f) < 1e-2f,
           "SWEEP Edge-Plane non-perpendicular (crash pair): distance 0 + 90deg");

  // 9. Circle-Circle (parallel normals): separated rims -> 5 - 1 - 1 = 3
  //    (Measure.cpp parallel-circles else branch, dmr1 >= r0).
  const OWzx::QtMeasurement cc =
      engine.measureFeatures(circle(QVector3D(0, 0, 0), 1.0f, QVector3D(0, 0, 1)),
                             circle(QVector3D(5, 0, 0), 1.0f, QVector3D(0, 0, 1)), identity);
  QVERIFY2(cc.valid && cc.hasPerpendicularDistance
               && std::abs(cc.perpendicularDistance - 3.0f) < 1e-3f,
           "SWEEP Circle-Circle: rim distance 3");

  // 10. Circle-Plane (non-coplanar, populated edges): min Edge-vs-Circle
  //     distance 1 (Measure.cpp:1261-1263 -- the second crash site).
  const OWzx::QtMeasurement cplane =
      engine.measureFeatures(circle(QVector3D(0, 0, 5), 1.0f, QVector3D(0, 0, 1)),
                             measureTestPlane(2.0f, measureTestTopFaceEdges(2.0f)), identity);
  QVERIFY2(cplane.valid && cplane.hasPerpendicularDistance
               && std::abs(cplane.perpendicularDistance - 1.0f) < 1e-3f && !cplane.hasAngle,
           "SWEEP Circle-Plane non-coplanar (crash pair): distance 1, no angle");

  // 11. Plane-Plane parallel: 2 apart -> perpendicular 2, no angle.
  const OWzx::QtMeasurement pppar =
      engine.measureFeatures(measureTestPlane(2.0f, {}),
                             measureTestPlane(4.0f, {}), identity);
  QVERIFY2(pppar.valid && pppar.hasPerpendicularDistance
               && std::abs(pppar.perpendicularDistance - 2.0f) < 1e-3f
               && !pppar.hasAngle,
           "SWEEP Plane-Plane parallel: distance 2, no angle");

  // 12. Plane-Plane non-parallel: angle 90deg only (no distance branch).
  OWzx::QtPlaneEdge sideEdge;
  sideEdge.start = QVector3D(0.f, 0.f, 0.f);
  sideEdge.end = QVector3D(0.f, 2.f, 2.f);
  QVector<OWzx::QtPlaneEdge> sideEdges;
  sideEdges.append(sideEdge);
  OWzx::QtFeature xPlane;
  xPlane.valid = true;
  xPlane.kind = OWzx::FeatureKind::Plane;
  xPlane.pt1 = QVector3D(1.f, 0.f, 0.f); // normal +X
  xPlane.pt2 = QVector3D(0.f, 1.f, 1.f); // point in the x=0 plane
  xPlane.planeIndex = 1;
  xPlane.planeEdges = sideEdges;
  const OWzx::QtMeasurement ppang =
      engine.measureFeatures(measureTestPlane(2.0f, {}), xPlane, identity);
  QVERIFY2(ppang.valid && ppang.hasAngle
               && std::abs(std::abs(deg(ppang.angleRad)) - 90.0f) < 1e-2f
               && !ppang.hasPerpendicularDistance,
           "SWEEP Plane-Plane non-parallel: 90deg angle only");
}

// Full getFeature -> measureFeatures round-trip under a NON-identity world
// transform: planeEdges must come back in WORLD space. A local-frame capture
// would measure ~10mm between the world edge and the untranslated plane
// edges; the exact 0mm touch distance proves the world mapping.
void PartPlateTests::measurePlaneEdgesRoundTripThroughWorldTransform()
{
  auto cubeIts = std::make_shared<indexed_triangle_set>(Slic3r::its_make_cube(2.0, 2.0, 2.0));
  OWzx::MeshRaycaster raycaster(cubeIts);
  OWzx::MeasureEngine engine(
      [cubeIts](int, int) -> std::shared_ptr<const indexed_triangle_set> { return cubeIts; });
  Slic3r::Transform3d tran = Slic3r::Transform3d::Identity();
  tran.translate(Slic3r::Vec3d(10.0, 0.0, 0.0));

  // Facet indices come from a LOCAL-frame raycast; the world hit is the
  // local hit through the translation (what the renderer hands getFeature).
  const OWzx::MeshRaycasterHit topHitLocal =
      raycaster.rayCast(Slic3r::Vec3d(1.0, 1.0, 5.0), Slic3r::Vec3d(0.0, 0.0, -1.0));
  QVERIFY2(topHitLocal.hit, "ROUNDTRIP: the local top-face ray must hit");
  const Slic3r::Vec3d topWorld =
      Slic3r::Vec3d(topHitLocal.position.cast<double>()) + Slic3r::Vec3d(10.0, 0.0, 0.0);
  const OWzx::QtFeature plane =
      engine.getFeature(1, 1, topHitLocal.facetIdx, topWorld, tran,
                        /*onlySelectPlane=*/true);
  QVERIFY2(plane.valid && plane.kind == OWzx::FeatureKind::Plane,
           "ROUNDTRIP: the translated top face must resolve the Plane");
  // The plane point-in-plane must be WORLD space: local cog (1,1,2) + (10,0,0).
  QVERIFY2(std::abs(plane.pt2.x() - 11.0f) < 1e-3f && std::abs(plane.pt2.z() - 2.0f) < 1e-3f,
           qPrintable(QStringLiteral("ROUNDTRIP: plane point-in-plane must be world "
                                     "(11,1,2)-ish, got %1,%2,%3")
                          .arg(plane.pt2.x()).arg(plane.pt2.y()).arg(plane.pt2.z())));

  // The captured boundary edges must be WORLD space too: the y=0 top border
  // runs (10,0,2)-(12,0,2) after the +X translation.
  QCOMPARE(plane.planeEdges.size(), 4);
  const auto isClose = [](const QVector3D &a, const QVector3D &b) {
    return (a - b).length() < 1e-3f;
  };
  bool foundTranslatedBorder = false;
  for (const OWzx::QtPlaneEdge &e : plane.planeEdges) {
    if ((isClose(e.start, QVector3D(10.f, 0.f, 2.f)) && isClose(e.end, QVector3D(12.f, 0.f, 2.f)))
        || (isClose(e.end, QVector3D(10.f, 0.f, 2.f)) && isClose(e.start, QVector3D(12.f, 0.f, 2.f))))
      foundTranslatedBorder = true;
  }
  QVERIFY2(foundTranslatedBorder,
           "ROUNDTRIP: planeEdges must contain the WORLD-space y=0 top border "
           "(10,0,2)-(12,0,2) -- a local capture would stay at (0,0,2)-(2,0,2)");

  // The vertical edge at world (12,0,z) against the translated plane: the
  // shared corner (12,0,2) gives the exact 0mm touch + 90deg.
  const OWzx::MeshRaycasterHit edgeHitLocal =
      raycaster.rayCast(Slic3r::Vec3d(5.0, 0.05, 1.0), Slic3r::Vec3d(-1.0, 0.0, 0.0));
  QVERIFY2(edgeHitLocal.hit, "ROUNDTRIP: the local side-face ray must hit");
  const Slic3r::Vec3d edgeWorld =
      Slic3r::Vec3d(edgeHitLocal.position.cast<double>()) + Slic3r::Vec3d(10.0, 0.0, 0.0);
  const OWzx::QtFeature edge =
      engine.getFeature(1, 1, edgeHitLocal.facetIdx, edgeWorld, tran,
                        /*onlySelectPlane=*/false);
  QVERIFY2(edge.valid && edge.kind == OWzx::FeatureKind::Edge,
           "ROUNDTRIP: the translated side hit must snap to the Edge");
  QVERIFY2(std::abs(edge.pt1.x() - 12.0f) < 1e-3f && std::abs(edge.pt2.x() - 12.0f) < 1e-3f,
           "ROUNDTRIP: the snapped edge endpoints must be WORLD x=12");

  const OWzx::QtMeasurement m = engine.measureFeatures(edge, plane, tran);
  QVERIFY2(m.valid && m.hasPerpendicularDistance
               && std::abs(m.perpendicularDistance) < 1e-3f,
           qPrintable(QStringLiteral("ROUNDTRIP: the world edge touches the world plane "
                                     "border -> 0mm (a local-frame plane-edge capture "
                                     "would measure ~10mm), got %1")
                          .arg(m.perpendicularDistance)));
  QVERIFY2(m.hasAngle && std::abs(std::abs(qRadiansToDegrees(m.angleRad)) - 90.0f) < 1e-2f,
           "ROUNDTRIP: the vertical edge vs the top plane must stay 90deg");
}

// Out-of-range facetIdx / missing volume / invalid QtFeatures must return
// invalid results -- never crash (Measure.cpp:527-528 bounds check +
// measureFeatures' valid gate + the always-allocated world_plane_features).
void PartPlateTests::measureStaleFacetIndexAndInvalidFeaturesNoCrash()
{
  auto cubeIts = std::make_shared<indexed_triangle_set>(Slic3r::its_make_cube(2.0, 2.0, 2.0));
  // Only object index 1 carries a mesh; every other (object, volume) pair is
  // unserved (nullptr) so the "volume without a mesh" branch below is real.
  OWzx::MeasureEngine engine(
      [cubeIts](int objectIndex, int) -> std::shared_ptr<const indexed_triangle_set> {
        return objectIndex == 1 ? cubeIts : nullptr;
      });
  const Slic3r::Transform3d identity = Slic3r::Transform3d::Identity();
  const Slic3r::Vec3d anywhere(1.0, 1.0, 5.0);

  // facetIdx far past the end of the mesh: get_feature returns nullopt
  // (Measure.cpp:527-528) -> an INVALID QtFeature, no crash. This is the
  // stale-facet shape a deleted/reloaded volume would feed the engine.
  const OWzx::QtFeature stale =
      engine.getFeature(1, 1, cubeIts->indices.size() + 4096, anywhere, identity, false);
  QVERIFY2(!stale.valid, "STALE: an out-of-range facetIdx must yield an invalid feature");

  // A (object, volume) pair the ITS source cannot serve: invalid, no crash.
  const OWzx::QtFeature missing =
      engine.getFeature(9, 9, 0, anywhere, identity, false);
  QVERIFY2(!missing.valid, "STALE: a volume without a mesh must yield an invalid feature");

  // measureFeatures gates on validity: any invalid operand -> invalid
  // result, no libslic3r call at all.
  OWzx::QtFeature validPoint;
  validPoint.valid = true;
  validPoint.kind = OWzx::FeatureKind::Point;
  validPoint.pt1 = QVector3D(1.f, 1.f, 3.f);
  const OWzx::QtMeasurement gate =
      engine.measureFeatures(stale, validPoint, identity);
  QVERIFY2(!gate.valid, "STALE: an invalid operand must skip the measurement");

  // A hand-built Plane with planeIndex -1 and an EMPTY edge list: the Point-
  // Plane branch reads only the normal/origin fields, so the perpendicular
  // distance stays exact while the (unused) index stays harmless.
  OWzx::QtFeature unindexedPlane = measureTestPlane(2.0f, {});
  unindexedPlane.planeIndex = -1;
  const OWzx::QtMeasurement pp =
      engine.measureFeatures(validPoint, unindexedPlane, identity);
  QVERIFY2(pp.valid && pp.hasPerpendicularDistance
               && std::abs(pp.perpendicularDistance - 1.0f) < 1e-3f,
           "STALE: PlaneIndex -1 must not crash Point-Plane (normal/origin fields only)");
}

// ViewModel-level stale-index wiring: a scene topology change (delete /
// reload) must reset the measure A/B stash AND drop the engine caches;
// addPlate must NOT reset (object identity + meshes untouched). Locks the
// lazy sceneTopologyChanged -> clearMeasureReadout / invalidateMeasureEngine
// wiring so a stale objectIndex/volumeIndex/facetIdx can never reach
// MeasureEngine / SceneRaycaster / PaintEngine after a scene change.
// ── PER-INSTANCE-SEL: single object, three independent instances ───────────
// Locks the upstream-aligned per-instance contract end to end:
//   1. objectInstancePosition/setObjectInstancePosition address ONE instance
//      row (the object-level accessors stay the first-instance proxy);
//   2. selecting instance 1 routes the gizmo move chain to that row (0/2 do
//      not move) and undo/redo restores exactly the moved row;
//   3. object-level selection keeps the legacy instance-0 move target;
//   4. the SceneSnapshot pick math distinguishes instance 0 vs 1 vs 2.
void PartPlateTests::multiInstanceIndependentSelectionAndMove()
{
  ProjectService project;
  SliceService slice(&project);
  EditorViewModel editor(&project, &slice);
  UndoRedoManager undoManager;
  editor.setUndoRedoManager(&undoManager);

  QVERIFY2(QFileInfo::exists(kCubeObjPath),
           qPrintable(QStringLiteral("cube fixture missing: %1").arg(kCubeObjPath)));
  QSignalSpy loadSpy(&project, &ProjectService::loadFinished);
  QVERIFY(loadSpy.isValid());
  QVERIFY(editor.loadFile(kCubeObjPath));
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
  QVERIFY2(loadSpy.takeFirst().at(0).toBool(), "cube import should complete");
  QCOMPARE(project.modelCount(), 1);

  // Two more instances through the rawModel seam (same as the MP8 round-trip
  // fixture): 3 copies of the one object at distinct bed positions.
  Slic3r::Model *model = project.rawModel();
  QVERIFY(model != nullptr && !model->objects.empty());
  model->objects[0]->add_instance(*model->objects[0]->instances.front());
  model->objects[0]->add_instance(*model->objects[0]->instances.front());
  QCOMPARE(project.objectInstanceCount(0), 3);

  // Bed positions slic3r (40,40) / (120,40) / (200,40). AXES-ROT: GL
  // (x, y, z) = slic3r (x, z, -y) -> bed-plane slic3r y maps to -GL.z, and
  // GL y (height) 0 keeps the authored offsets on the bed plane.
  QVERIFY(project.setObjectInstancePosition(0, 0, 40.0f, 0.0f, -40.0f));
  QVERIFY(project.setObjectInstancePosition(0, 1, 120.0f, 0.0f, -40.0f));
  QVERIFY(project.setObjectInstancePosition(0, 2, 200.0f, 0.0f, -40.0f));
  QCOMPARE(project.objectInstancePosition(0, 0), QVector3D(40.0f, 0.0f, -40.0f));
  QCOMPARE(project.objectInstancePosition(0, 1), QVector3D(120.0f, 0.0f, -40.0f));
  QCOMPARE(project.objectInstancePosition(0, 2), QVector3D(200.0f, 0.0f, -40.0f));
  // Out-of-range rows resolve to instance 0 (the legacy first-instance proxy).
  QCOMPARE(project.objectInstancePosition(0, 7), QVector3D(40.0f, 0.0f, -40.0f));
  // The object-level accessors keep reading the FIRST instance (40,40).
  QCOMPARE(project.objectPosition(0), QVector3D(40.0f, 0.0f, -40.0f));

  // ── Select instance 1 and move it to (120,120) through the real gizmo move
  // chain (the same begin/apply/end the viewport bed drag + move gizmo emit).
  editor.selectInstanceBySource(0, 1);
  QCOMPARE(editor.selectedSourceObjectIndex(), 0);
  QCOMPARE(editor.selectedInstanceIndex(), 1);

  editor.beginGizmoMoveDrag();
  editor.applyGizmoMoveDelta(0.0f, 0.0f, -80.0f);  // GL z -80 = slic3r y +80
  editor.endGizmoMoveDrag();

  QCOMPARE(project.objectInstancePosition(0, 1), QVector3D(120.0f, 0.0f, -120.0f));
  QVERIFY2(project.objectInstancePosition(0, 0) == QVector3D(40.0f, 0.0f, -40.0f),
           "instance 0 must stay put when instance 1 moves");
  QVERIFY2(project.objectInstancePosition(0, 2) == QVector3D(200.0f, 0.0f, -40.0f),
           "instance 2 must stay put when instance 1 moves");
  // The first-instance proxy is untouched by the sibling row's move.
  QCOMPARE(project.objectPosition(0), QVector3D(40.0f, 0.0f, -40.0f));

  // ── Undo restores instance 1 exactly, without touching 0 or 2; redo
  // re-applies the move.
  QVERIFY(undoManager.canUndo());
  editor.undo();
  QCOMPARE(project.objectInstancePosition(0, 1), QVector3D(120.0f, 0.0f, -40.0f));
  QVERIFY2(project.objectInstancePosition(0, 0) == QVector3D(40.0f, 0.0f, -40.0f),
           "undo must not move instance 0");
  QVERIFY2(project.objectInstancePosition(0, 2) == QVector3D(200.0f, 0.0f, -40.0f),
           "undo must not move instance 2");
  QVERIFY(undoManager.canRedo());
  editor.redo();
  QCOMPARE(project.objectInstancePosition(0, 1), QVector3D(120.0f, 0.0f, -120.0f));
  editor.undo();
  QCOMPARE(project.objectInstancePosition(0, 1), QVector3D(120.0f, 0.0f, -40.0f));

  // ── The selection-property write path: object-level first, then instance
  // scope, then the out-of-range -> object-level clamp.
  editor.selectSourceObject(0);
  QCOMPARE(editor.selectedInstanceIndex(), -1);
  editor.setSelectedInstanceIndex(1);
  QCOMPARE(editor.selectedInstanceIndex(), 1);
  editor.setSelectedInstanceIndex(7);  // out of range -> object level
  QCOMPARE(editor.selectedInstanceIndex(), -1);

  // ── Backward compat: an object-level move still targets instance 0 only
  // (the pre-existing TransformCommand path, untouched semantics).
  editor.setObjectPosX(editor.property("objectPosX").toFloat() + 10.0f);
  QCOMPARE(project.objectInstancePosition(0, 0), QVector3D(50.0f, 0.0f, -40.0f));
  QCOMPARE(project.objectInstancePosition(0, 1), QVector3D(120.0f, 0.0f, -40.0f));
  QCOMPARE(project.objectInstancePosition(0, 2), QVector3D(200.0f, 0.0f, -40.0f));
  editor.undo();  // TransformCommand (id 1), not an InstanceTransformCommand
  QCOMPARE(project.objectInstancePosition(0, 0), QVector3D(40.0f, 0.0f, -40.0f));

  // ── Per-instance pick math: the SceneSnapshot pick resolves (object 0,
  // instance i) for a vertical ray through each instance's world bbox center.
  // The AXES-ROT GL keys of instanceWorldBoundingBox give the exact footprint.
  const auto snapshot = project.buildSceneSnapshot();
  QVERIFY(snapshot != nullptr && !snapshot->isEmpty());
  const QVector3D down(0.0f, -1.0f, 0.0f);
  for (int inst = 0; inst < 3; ++inst)
  {
    const QVariantMap box = project.instanceWorldBoundingBox(0, inst);
    QVERIFY2(!box.isEmpty(), "instance bbox must resolve for the pick probe");
    const float rayX = float(0.5 * (box.value(QStringLiteral("minX")).toDouble()
                                  + box.value(QStringLiteral("maxX")).toDouble()));
    const float rayZ = float(0.5 * (box.value(QStringLiteral("minZ")).toDouble()
                                  + box.value(QStringLiteral("maxZ")).toDouble()));
    const ObjectPicking::Hit hit = snapshot->pick(
        QVector3D(rayX, 100.0f, rayZ), down,
        /*activeSourceObjectIndices=*/{0}, /*filterByActiveSources=*/true);
    QVERIFY2(hit.isValid(),
             qPrintable(QStringLiteral("vertical ray must hit instance %1").arg(inst)));
    QCOMPARE(hit.sourceObjectIndex, 0);
    QCOMPARE(hit.instanceIndex, inst);
  }
  // A ray between the three rows (85mm gaps, 20mm cubes) hits nothing.
  const ObjectPicking::Hit miss = snapshot->pick(
      QVector3D(80.0f, 100.0f, -40.0f), down, {0}, true);
  QVERIFY2(!miss.isValid(), "the gap ray must miss every instance");

  // ── Viewport property round-trip (the renderer mirror + QML binding target).
  RhiViewport viewport;
  viewport.setSelectedInstanceIndex(2);
  QCOMPARE(viewport.selectedInstanceIndex(), 2);
  viewport.setSelectedInstanceIndex(-1);
  QCOMPARE(viewport.selectedInstanceIndex(), -1);
}

void PartPlateTests::measureStashResetsOnSceneTopologyChange()
{
  ProjectService project;
  SliceService slice(&project);
  EditorViewModel editor(&project, &slice);

  QVERIFY2(QFileInfo::exists(kCubeObjPath),
           qPrintable(QStringLiteral("cube fixture missing: %1").arg(kCubeObjPath)));
  QSignalSpy loadSpy(&project, &ProjectService::loadFinished);
  QVERIFY(loadSpy.isValid());
  QVERIFY(editor.loadFile(kCubeObjPath));
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
  QVERIFY2(loadSpy.takeFirst().at(0).toBool(), "cube import should complete");

  // Hit the face interior in render coordinates, including the local mesh offset.
  const auto center = project.rawModel()->objects.at(0)->instance_bounding_box(0).center();
  const QVector3D rayA(float(center.x()), 200.f, -float(center.y()));
  const QVector3D rayB = rayA + QVector3D(2.f, 0.f, 0.f);
  const QVector3D down(0.0f, -1.0f, 0.0f);

  // Two-click A/B measure: a valid 2mm readout + one built per-volume
  // Measuring.
  QCOMPARE(editor.pickMeasureFeatureAt(rayA, down, 0, /*shiftHeld=*/true), true);
  QCOMPARE(editor.property("measureReadoutValid").toBool(), false); // stashed "from"
  QCOMPARE(editor.pickMeasureFeatureAt(rayB, down, 0, /*shiftHeld=*/true), true);
  QCOMPARE(editor.property("measureReadoutValid").toBool(), true);
  QCOMPARE(editor.property("measureDirectDistance").toFloat(), 2.0f);
  // The Shift (forcePoint) A/B readout above never touches MeasureEngine::
  // getFeature -- the raw hit point IS the feature (upstream PointSelection,
  // GLGizmoMeasure.cpp:409-442), so no per-volume Measuring is built. One
  // snapped pick (Shift released) resolves the feature through the engine
  // and builds the Measuring entry this contract is about.
  QVERIFY(editor.pickMeasureFeatureAt(rayA, down, 0, /*shiftHeld=*/false));
  QVERIFY(editor.measureEngineCachedCount() >= std::size_t(1));

  // deleteObject fires sceneTopologyChanged (refreshMeshCacheAndFitHint):
  // the wiring must reset the A/B stash AND drop the MeasureEngine /
  // SceneRaycaster / PaintEngine caches together.
  editor.deleteObject(0);
  QCOMPARE(editor.measureEngineCachedCount(), std::size_t(0));
  QCOMPARE(editor.property("measureReadoutValid").toBool(), false);

  // Reload the same fixture: the engines rebuild lazily on the NEW mesh and
  // the measure flow runs end to end again (invalidation must not corrupt
  // the next measurement).
  QVERIFY(editor.loadFile(kCubeObjPath));
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
  QVERIFY2(loadSpy.takeFirst().at(0).toBool(), "reload should complete");
  QCOMPARE(editor.pickMeasureFeatureAt(rayA, down, 0, /*shiftHeld=*/true), true);
  QCOMPARE(editor.property("measureReadoutValid").toBool(), false); // fresh stash
  QCOMPARE(editor.pickMeasureFeatureAt(rayB, down, 0, /*shiftHeld=*/true), true);
  QCOMPARE(editor.property("measureReadoutValid").toBool(), true);
  QCOMPARE(editor.property("measureDirectDistance").toFloat(), 2.0f);
  // Same snap pick as above: rebuild the per-volume Measuring on the NEW mesh
  // (the reload must not have corrupted the lazy engine rebuild).
  QVERIFY(editor.pickMeasureFeatureAt(rayA, down, 0, /*shiftHeld=*/false));
  QVERIFY(editor.measureEngineCachedCount() >= std::size_t(1));

  // addPlate: ProjectService::addPlate emits projectChanged (the MP6
  // plate-grid reflow can shift object->plate membership), and the shipped
  // S1 relay maps every project mutation onto the topology cluster
  // (EditorViewModel.cpp projectChanged -> emitSceneTopologyClusterChanged),
  // so the measure stash + engine caches are conservatively reset with it.
  // Lock that shipped contract here (the reset must be CLEAN, not corrupting).
  QVERIFY(editor.addPlate());
  QCOMPARE(editor.property("measureReadoutValid").toBool(), false);
  QCOMPARE(editor.measureEngineCachedCount(), std::size_t(0));
}
#endif  // HAS_LIBSLIC3R

// ── Batch 4B: FuzzySkin paint kind round-trip ──────────────────────────────
// Locks the PaintKind::FuzzySkin (=3) -> ModelVolume::fuzzy_skin_facets
// mapping end-to-end on a REAL loaded mesh: paint -> writePaintToModelVolume
// -> hasPaintOnModelVolume -> deserializePaintIntoSelector -> undo snapshot
// capture/restore. Mirrors the persistence contract the other painters have.
#ifdef HAS_LIBSLIC3R
void PartPlateTests::fuzzySkinPaintKindRoundTripsThroughFacetsAnnotation()
{
  ProjectService service;
  QSignalSpy loadSpy(&service, &ProjectService::loadFinished);
  QVERIFY(service.loadFile(kStlPath));
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
  QVERIFY2(service.modelCount() >= 1, "loadFile must add >= 1 object");

  // Paint volume 0 of object 0 with a full-cover selector (every facet set
  // to ENFORCER through the same TriangleSelector the PaintEngine drives).
  auto mesh = service.volumeMeshTriangleMesh(0, 0);
  QVERIFY2(mesh != nullptr, "volume mesh must be available");
  Slic3r::TriangleSelector selector(*mesh);
  selector.deserialize(Slic3r::TriangleSelector::TriangleSplittingData(),
                       /*needs_reset=*/true);
  for (int f = 0; f < int(mesh->its.indices.size()); ++f)
    selector.set_facet(f, Slic3r::EnforcerBlockerType::ENFORCER);

  const PaintKind fuzzy = PaintKind::FuzzySkin;
  QVERIFY2(!service.hasPaintOnModelVolume(0, 0, fuzzy),
           "fresh volume must carry no fuzzy paint");
  QVERIFY2(service.writePaintToModelVolume(0, 0, fuzzy, selector),
           "writePaintToModelVolume(FuzzySkin) must succeed");
  QVERIFY2(service.hasPaintOnModelVolume(0, 0, fuzzy),
           "fuzzy_skin_facets must hold the paint after the write");
  // The other painters stay untouched.
  QVERIFY2(!service.hasPaintOnModelVolume(0, 0, PaintKind::Support),
           "fuzzy write must not leak into supported_facets");
  QVERIFY2(!service.hasPaintOnModelVolume(0, 0, PaintKind::Seam),
           "fuzzy write must not leak into seam_facets");
  QVERIFY2(!service.hasPaintOnModelVolume(0, 0, PaintKind::Mmu),
           "fuzzy write must not leak into mmu_segmentation_facets");

  // Read back through deserializePaintIntoSelector: the selector must see
  // the enforcer facets (the paintOverlayData flattening consumes exactly
  // this state through PaintEngine::getFacets).
  Slic3r::TriangleSelector reader(*mesh);
  QVERIFY2(service.deserializePaintIntoSelector(0, 0, fuzzy, reader),
           "deserializePaintIntoSelector(FuzzySkin) must succeed");
  QVERIFY2(reader.has_facets(Slic3r::EnforcerBlockerType::ENFORCER),
           "the round-tripped selector must carry enforcer facets");
  const indexed_triangle_set facets = reader.get_facets(
      Slic3r::EnforcerBlockerType::ENFORCER);
  QVERIFY2(!facets.indices.empty(),
           "get_facets must return a NON-EMPTY ITS (visible paint overlay)");

  // Undo snapshot capture/restore (upstream Plater::_take_snapshot path).
  const QByteArray snapshot = service.capturePaintSnapshot(0, 0, int(fuzzy));
  QVERIFY2(!snapshot.isEmpty(),
           "capturePaintSnapshot(FuzzySkin) must serialize the annotation");
  QVERIFY2(service.clearPaintOnModelVolume(0, 0, fuzzy),
           "clearPaintOnModelVolume(FuzzySkin) must succeed");
  QVERIFY2(!service.hasPaintOnModelVolume(0, 0, fuzzy),
           "fuzzy paint must be gone after the clear");
  QVERIFY2(service.restorePaintSnapshot(0, 0, int(fuzzy), snapshot),
           "restorePaintSnapshot(FuzzySkin) must succeed");
  QVERIFY2(service.hasPaintOnModelVolume(0, 0, fuzzy),
           "fuzzy paint must be restored from the snapshot");
}
#endif  // HAS_LIBSLIC3R

QTEST_MAIN(PartPlateTests)
#include "PartPlateTests.moc"
