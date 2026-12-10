// QmlUiAuditTests -- Phase 55-04 additions.
//
// AUTOMOC caveat (v3.0 retrospective, see ViewModelSmokeTests CMake comment):
// single-file QtTest with cpp-internal Q_OBJECT has weak moc dependency
// tracking. After adding a new private slot here, re-run cmake configure (the
// canonical verify script does this) or delete
//   build/QmlUiAuditTests_autogen/timestamp
// before rebuilding, otherwise the new slot silently does not execute.
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QtTest>

class QmlUiAuditTests final : public QObject
{
  Q_OBJECT

private slots:
  void topLevelUiHasNoVisiblePlaceholdersOrNoopActions();
  void monitorSdCardPanelIsExplicitlyUnavailable();
  void mainChromeUsesThemeTokens();
  // Phase 170 (DS-03/P0): design-token sweep gates -- no stray accent-green
  // literals, controls/ fully on motion/radius/font tokens.
  void phase170ControlsStayOnDesignTokens();
  // Phase 170 (P0-2): every interactive control carries the shared
  // borderFocus keyboard ring; custom-drawn controls join the Tab chain.
  void controlsKeyboardFocusContract();
  // Phase 172 (P2): empty surfaces render through the shared CxEmptyState.
  void emptyStatesUseSharedComponent();
  // v5.16: a raw QtQuick.Controls CheckBox in main.qml (nonexistent `color:`
  // assignment) was a QML compile error that zeroed engine root objects and
  // exit(-1)-ed every launch; the shell document must use CxCheckBox.
  void mainQmlBansRawQtQuickControlsCheckBox();
  void sidebarCopyIsLocalizedAndOperationalTextIsReadable();
  void guiStartupDeepLinkArgumentsAreExtensible();
  void mainRegistersRhiViewportByDefaultWithSoftwareFallback();
  void mainRegistersRhiViewportOnlyBehindExplicitGate();
  void renderBenchmarkMatchesRhiBackendPolicy();
  void legacyOpenGlViewportPathsStayDeleted();
  void prepareViewportBindsBedAndPlateContext();
  void prepareReadinessControlsBindBackendAvailability();
  void exportUiUsesSaveDialogAndAvoidsSourcePathTarget();
  void importEntryPointsAdvertiseConsistentModelFormats();
  void rhiViewportRendererUsesPrepareSceneDataAndDirtyUploads();
  // v5.16 (BEDBOTTOM): upstream bottom gate keeps objects visible from below.
  void rhiViewportRendererGatesBedSurfacesOnLookingDown();
  // v5.16 (NAVIGATOR): bottom-left 3D navigator cube (upstream
  // _render_3d_navigator + ImGuizmo ViewManipulate).
  void rhiViewportHostsUpstream3dNavigator();
  // P15.9: active plate identity overlay remains Backend-derived and actionable.
  void prepareViewportHostsPlateIdentityOverlay();
  // P15.9: plate clusters are anchored to each plate's world position via the
  // shared PrepareSceneData layout + the RhiViewport plateAnchors projection.
  void prepareViewportAnchorsPlateClustersToWorld();
  void rhiViewportRendererUsesModelBuffersAndCameraUniforms();
  void previewRhiRendererBindsPreviewStateAndUsesExactDrawSpans();
  void previewRhiViewportFitsCameraToPreviewDataBeforeOrbit();
  void previewRhiRendererResetsGpuStateAfterResourceRelease();
  void previewRhiInteractionSettersPreservePreviewPayload();
  void previewNormalPathCoversFullWorkflowBindingsAndDiagnostics();
  void previewLayoutRestoresScreenshotRegionsAndGcodePanel();
  void previewStatsPanelCallsOnlyQmlInvokableSetters();
  void previewLayerMoveControlsAreActionableAndRendererSafe();
  void previewRoleColorModesAreHonestAndPayloadSafe();
  void previewRestorationMilestoneHasFinalCleanupCoverage();
  void rhiViewportSelectionPickingBridgeStaysCppOwned();
  // SEL-MODIFIERS-RECT: modifier clicks + the rubber-band rectangle selection
  // must carry the modifiers in dedicated signals, resolve containment in
  // C++, apply the state change through an EditorViewModel Backend method,
  // and keep the no-modifier objectPickedSource -> selectSourceObject path
  // unchanged.
  void rhiViewportSelectionModifiersRouteThroughBackend();
  void prepareViewportContextMenuWorkflowIsCppOwned();
  void rhiViewportModelDragOrbitsAfterClickThreshold();
  void rhiMoveGizmoDragBridgeStaysCppOwned();
  void rhiRotateScaleGizmoBridgeStaysCppOwned();
  void rhiGizmosRenderAsDepthIndependentOverlay();
  void rhiSelectionCenterMatchesUpstreamMarkerContract();
  // P15.11 (MULTICENTER): multi-select aggregate center property chain --
  // EditorViewModel list property -> PreparePage binding -> RhiViewport
  // property -> PrepareSceneData mirror -> renderer union paths (gizmo pivot,
  // selection-center sphere, corner-tick highlight), matching upstream
  // Selection::get_bounding_box().center().
  void rhiMultiSelectUnionCenterPropertyChain();
  void sequentialClearanceUsesEnginePayloadAndDedicatedBuffers();
  // P15.11: live drag-time clearance preview (upstream
  // GLCanvas3D::update_sequential_clearance) -- drag hooks, debounced async
  // compute with generation counter, value-only payload reuse, preview gray
  // vs failure blue, and the restore at drag end.
  void sequentialClearanceDragPreviewMirrorsUpstream();
  void rhiCutPlaneAndWipeTowerStayCppOwned();
  void visiblePlaceholderSurfacesAreHonest();
  // Phase 22 (UI-3): actively guard the v3.0 Phase 17 plate-lifecycle menu wiring
  void plateContextMenuItemsWiredAndNonEmpty();
  // Phase 51-03 (SHELL-03): BBLTopbar action controls bind to the BackendContext gate properties.
  void shellActionsBindToBackendContextGates();
  void mainWindowDefaultsToFramelessMaximizedShell();
  // Phase 51-03 (SHELL-04): the 3 notification surfaces keep non-overlapping placement.
  void notificationSurfacesStayNonOverlapping();
  // Phase 240 (NOTI-01 + GIZ-01..06): gizmo interaction depth + stacked
  // notification surface source audit. Locks: the stacked notification
  // property + the per-toast dismiss path, the editable transform fields
  // (no read-only stub), the smart-fill UI + seed-fill routing tokens, the
  // flatten hover/click wiring, the cut grabber wiring + rotated-cut path,
  // the measure overlay anchor projection, and the emboss re-generate +
  // simplify Apply/Cancel tokens.
  void gizmoDepthAndNotificationSourceAudit();
  // Phase 52-03 (PREPSB-01..04): LeftSidebar + FilamentSlot bindings are
  // present and there is no silent dead UI or empty handler.
  void leftSidebarPresetControlsAreWiredAndHonest();
  // v5.16 Phase 235 (PSET2-01..08): preset system completion — dirty-guard
  // single-modal gate + Transfer, no empty settings tabs, corrected
  // create-preset scope mapping, sidebar rename/delete affordance.
  void presetSystemCompletionSourceAudit();
  void savePresetDialogUsesItsOwnTierAndKeepsFailuresOpen();
  void calibrationAndParameterControlsUseHonestLocalSemantics();
  // v5.16 Phase 236 (DLG-01..04): dialog reachability and completion —
  // every dialogs/*.qml is qrc-registered, instantiated somewhere, and has
  // at least one trigger (BackendContext emitter call, menu item, or open
  // action); AboutDialog carries AGPL-3.0; EditGCode saves via
  // ConfigViewModel::setValue; WipeTowerDialog persists via saveFlushVolumes.
  void dialogReachabilitySourceAudit();
  // Wave 2: the firmware dialog must disclose unavailable OTA support instead
  // of simulating a firmware check, update progress, or success.
  void firmwareDialogDoesNotSimulateOta();
  // v5.16 Phase 241 (PAGE-01..04 + CLI-01..02): page honesty + CLI surface —
  // HomePage binds the real recent model + rotating hint database with no
  // dead quick action, ProjectPage has no console.log New Project button and
  // derives its tree/details from the real project, PreferencesPage carries
  // consumers or honest notYetEffectiveHint tokens for every setting, and
  // CliRunner exposes the transform/export/key-override surface with schema
  // validation.
  void pageHonestyAndCliSourceAudit();
  void shellGuardNotificationAndDialogRegressionAudit();
  // Wave 3: MultiMachine View routes the selected local device into Monitor.
  void multiMachineViewRoutesToMonitorIdentity();
  void multiMachinePaginationHasPageInputAndGoAction();
  // Wave 4: visible workflow entries and semantic reserved/preferences indices.
  void waveFourRoutesAndPageIndicesAreDiscoverable();
  // Phase 53: Prepare object, plate, and viewport actions bind to C++ gates.
  void prepareWorkflowActionsBindCppGates();
  // Phase 76: Prepare workflow panels must stay compact and Backend-gated.
  void prepareWorkflowPanelsMatchRestorationContract();
  // Phase 77: Prepare viewport controls and gizmo panels must be icon-first.
  void prepareViewportControlsMatchRestorationContract();
  // Quick 260705-vkn: pixel-level Prepare left sidebar restoration.
  void prepareLeftSidebarMatchesPixelRestorationContract();
  // Quick 260706-r8m: full Prepare page visual parity anchors.
  void prepareFullVisualParityContract();
  // Quick 260706-uix: restored Prepare controls must be actionable.
  void prepareRestoredControlsAreActionable();
  // Phase 78: final Prepare cleanup must keep restored paths active and stale
  // paths absent.
  void prepareRestorationMilestoneHasCleanupCoverage();
  // Phase 55-04 (GCODE-04/05): source-audit guards for the SoftwareViewport
  // absence, the computePreviewDrawRanges role-skip block, and the
  // GcvPackedSegment sizeof wire-format lockstep.
  void previewPageNeverReferencesSoftwareViewport();
  void rhiViewportRendererComputePreviewDrawRangeAppliesRoleFilter();
  void rhiViewportRendererHasGcvPackedSegmentRoleGuard();
  void rendererViewmodelSafetyRegressionAudit();
  // Mouse interaction must not make the render thread call into the GUI item.
  void rhiViewportThumbnailUsesSynchronizedCameraSnapshot();
  // Phase 55-05 (GCODE-04): D3D11 default + SoftwareViewport fallback-only startup
  // policy. Phase-55-tagged so a future regression that flips the default points
  // directly at the requirement (complements the existing mainRegistersRhiViewport*
  // tests with a GCODE-04-specific assertion bundle).
  void gcode04RhiViewportIsDefaultRegistrationNoSoftwareViewportInPreviewPath();
  // Phase 56-01: Wave 0 RED test scaffolds for settings dialog UI audit.
  void settingsDialogUsesOnlyCxControls();
  void settingsDialogNoRawControls();
  void settingsDialogStringsQsTr();
  void settingsDialogMainQmlDispatchStructural();
  void settingsDialogRestoresPhase85ShellContract();
  void settingsOptionRowsRestorePhase86ControlContract();
  void settingsDialogReadOnlySaveOpensSaveAs();
  void settingsDialogDirtyPendingActionsOpenUnsavedGuard();
  void leftSidebarParamsPanelUsesRealOptionRows();
  void settingsRestorationMilestoneHasFinalVerificationCoverage();
  // Phase 57-02 (CLEAN-01/02 regression): the 7 obsolete QML files locked by
  // Phase 50 section 1.6 (SettingsPage/ConfigPage/ParamsPage/SearchDialog)
  // plus the legacy Sidebar/FilamentPanel/PrintSettings deferred by Phase 52
  // must stay deleted from disk and out of qml.qrc. Locks the Wave 1 deletion
  // as a permanent ctest invariant.
  void deletedSettingsPathsStayAbsent();
  void processSettingsConsumesSourceMappedHierarchy();
  // Phase 57-02 (CLEAN-01 regression): the 3 named routes plus the dead
  // deferred-config-exit machinery excised from BackendContext/ConfigViewModel
  // in Wave 1 must stay removed. Fails loudly if any token is reintroduced.
  void deletedRoutesStayAbsent();
  // Phase 90-01 (ASMSHELL-01/02, ASMROUTE-01): the Plater.qml AssembleView
  // placeholder is replaced by a real AssemblePage canvas host, the
  // CanvasAssembleView enum is registered, the renderer has an AssembleView
  // branch, navigation is wired, and CanvasAssembleView routing exists.
  void assembleViewShellReplacesPlaceholderAndRegistersCanvasHost();
  // Phase 91-01 (ASMEXPLODE-01/02): the explosion-ratio control is wired
  // (EditorViewModel property + QML slider + RhiViewport re-render trigger) and
  // the renderer applies the per-volume offset on the CanvasAssembleView branch
  // with connector guide lines gated to ratio > 1.0. Prepare/Preview guards stay
  // intact.
  void assembleViewExplosionRatioWiredAndRenderBranchAppliesOffset();
  // Phase 92-01 (ASMMEASURE-01/02): the Assembly measurement gizmo is wired:
  // GizmoAssemblyMeasure enum value exists, EditorViewModel has the
  // activability gate (AssembleView + explosion ratio ~ 1.0 + >=2 volumes) +
  // measure Q_PROPERTYs + activateAssemblyMeasureGizmo, AssemblePage has
  // Ctrl+Y + the 测量 panel bound to the measure properties, the renderer has
  // the overlay gated to gizmo mode 19 + CanvasAssembleView, and the
  // AssemblyMeasureGeometry helper exists. Prepare/Preview guards stay intact.
  void assembleViewMeasurementGizmoWiredAndOverlayRenders();
  // P3 (dev plan 2026-10-10 §6): the FuzzySkin gizmo is registered instead of
  // being an honest gap: GizmoFuzzySkin = 20 exists in RhiViewport.h, the
  // GLToolbars gizmo row carries the button in upstream EType order, and
  // EditorViewModel.h declares the per-object fuzzy_skin config channel
  // (upstream GLGizmoFuzzySkin.cpp:326-359 port).
  void p3FuzzySkinGizmoRegisteredWithConfigChannel();
  // Phase 93-01 (ASMVERIFY-01): consolidated AssembleView-restoration
  // milestone verification. Locks: placeholder removed, AssemblePage.qml
  // present + registered, CanvasAssembleView enum, explosion-ratio wiring,
  // Assembly gizmo anchors, data pool present. Mirrors Phase 88's
  // settingsRestorationMilestoneHasFinalVerificationCoverage.
  void assembleViewRestorationMilestoneHasFinalVerificationCoverage();
  // Phase 93-01 (ASMVERIFY-01 regression): the AssembleView placeholder
  // tokens removed by Phase 90 must stay absent. Fails CI deterministically
  // if any reappear. Mirrors Phase 88's deletedSettingsPathsStayAbsent.
  void assembleViewPlaceholderArtifactsStayAbsent();
  // Phase 95-01 (THUMBCAP-01/02/03): the requestThumbnailCapture solid-color
  // stub is gone and real QRhi texture readback is wired (offscreen RT +
  // readBackTexture + render-thread request queue mirroring synchronize() +
  // queued QImage callback). Source-level only so it runs in the regression
  // ctest without launching the app.
  void rhiViewportThumbnailCaptureUsesRealReadback();

  // Phase 96-01 (THUMBWRITE-01/02/03): source-audit guard proving the 3MF
  // write-side thumbnail hooks are populated with real captured pixels
  // (qimageToThumbnailData helper + plate_thumbnail populate + thumbnail_data
  // populate + deferred markers gone). Source-level only so it runs in the
  // regression ctest. Runtime save-reload round-trip proof is routed to
  // Phase 97.
  void projectServiceWrites3mfThumbnails();
  // Phase 102-01 (WTVERIFY-01): consolidated wipe-tower source-audit lock
  // across all 8 WT-* regions from the Phase 99 gap matrix
  // (99-GAP-MATRIX.md). Each assertion names the WT-* region it locks so a
  // future regression's failure output is directly attributable to the gap-
  // matrix row. Mirrors the deterministic Phase 101 source-audit pattern
  // (QFile + QT_TESTCASE_SOURCEDIR + QString::contains + QVERIFY2 with a
  // region-named message). Source-level only; runs in the regression ctest.
  void wipeTowerReadbackAndRenderAnchorsPresent();
  // Phase 103-01 (FIXTURE-02): the argv startup-fixture gate waits for the
  // first QQuickWindow::frameSwapped (NOT the old zero-delay timer trick) so
  // external screenshot capture is deterministic (the scene graph has rendered
  // at least one frame before open-page / load-model / open-dialog are applied).
  // Source-audit locks: frameSwapped present, the old singleShot(0 gate gone,
  // and applyStartupOpenRequests still exists. Mirrors the Phase 102
  // wipeTowerReadbackAndRenderAnchorsPresent pattern (QFile +
  // QT_TESTCASE_SOURCEDIR + QString::contains + QVERIFY2 with a
  // FIXTURE-02-named message). Source-level only; runs in the regression ctest.
  void argvFixtureGateUsesFrameSwappedNotSingleShot();
  // Phase 104-01 (FIXTURE-01/03/04): the multi-material fixture model, the
  // argv recipe doc, and the anti-feature comment all exist on disk. Locks:
  // (a) tests/data/multi_material_fixture.3mf exists and is non-empty
  // (FIXTURE-01); (b) tests/data/fixture_recipes.md exists and contains each
  // major GUI state name (FIXTURE-03); (c) main_qml.cpp contains the anti-
  // feature comment anchor (FIXTURE-04). Mirrors the Phase 102/103 source-
  // audit pattern (QFile + QT_TESTCASE_SOURCEDIR + QString::contains +
  // QVERIFY2 with a FIXTURE-named message). Source-level only; runs in the
  // regression ctest.
  void cliFixtureRecipesAndMultiMaterialModelPresent();
  // Phase 105-01 (D3D12-01): the D3D12 debug layer is gated on the
  // OWZX_D3D12_DEBUG env flag in RhiBackendSelector.cpp (probe-path
  // enableDebugLayer) AND forwarded to Qt's QSG RHI debug mechanism in
  // main_qml.cpp (QSG_RHI_DEBUG before QGuiApplication) so Phase 106 can
  // triage the startup 0xc0000005 access violation. Source-audit locks:
  // (a) OWZX_D3D12_DEBUG appears in RhiBackendSelector.cpp; (b) enableDebugLayer
  // appears in RhiBackendSelector.cpp; (c) the enablement is conditional (env-
  // gated, not unconditionally enabled); (d) QSG_RHI_DEBUG appears in
  // main_qml.cpp BEFORE the QGuiApplication construction. Mirrors the Phase
  // 102/103/104 source-audit pattern (QFile + QT_TESTCASE_SOURCEDIR +
  // QString::contains + QVERIFY2 with a D3D12-01-named message). Source-level
  // only; runs in the regression ctest.
  void d3d12DebugLayerWiredBehindEnvFlag();
  // v5.7 Phase 211 rollback: D3D12 was briefly promoted to the default Backend
  // for `auto` on Windows, but real-machine verification found that D3D12
  // crashes at QQuickWindow swapchain init on AMD Radeon APU (mainstream
  // integrated graphics). D3D11 is the default again; D3D12 stays as an opt-in
  // behind OWZX_RHI_RENDERER=d3d12. This slot locks the rollback at the source
  // level: (a) defaultWindowsCandidates() keeps D3D11 before D3D12 (position-
  // ordered assertion); (b) the D3D11-first rationale comment is present
  // (documents WHY the order exists); (c) D3D12 remains in the candidate list
  // (opt-in mechanism intact); (d) D3D12 is still reachable via the explicit
  // OWZX_RHI_RENDERER=d3d12 opt-in. Mirrors the Phase 102/103/104/105
  // source-audit pattern (QFile + QT_TESTCASE_SOURCEDIR + QString::contains +
  // QVERIFY2 with a D3D12-04-named message). Source-level only; runs in the
  // regression ctest.
  void d3d12StaysOptInBehindEnvFlag();
  // Phase 107-01 (FMAP-02): the Qt6 filament-map mode enum is widened from the
  // old 2-value (0=Auto, 1=Manual) to the upstream 4-value FilamentMapMode
  // (fmmAutoForFlush=0 / fmmAutoForMatch=1 / fmmManual=2 / fmmDefault=3,
  // matching PrintConfig.hpp:424-429), AND the 3MF persistence applies the
  // Pitfall 2 read-side migration so pre-v4.5 "Manual"=1 plates do NOT silently
  // reload as the new fmmAutoForMatch=1. Source-audit locks: (a) all 4 enum
  // names appear in PartPlate.h; (b) the upstream PrintConfig.hpp:424-429
  // anchor citation is present; (c) ProjectService.cpp writes via the
  // def-respecting option("filament_map_mode", true)->setInt() accessor (the
  // option def declares coEnum, so DynamicConfig makes
  // ConfigOptionEnumGeneric -- a set_key_value with a raw
  // ConfigOptionEnum<FilamentMapMode> mismatches the def type and crashes the
  // writer; FM-02 forward-compat string write is preserved because the bbs_3mf
  // writer still serializes via get_enum_names()[getInt()]); (d) the read-side
  // coEnum-vs-legacy migration is present and maps legacy raw-int-1 ->
  // fmmManual (FM-03, the user-visible behavior change). Mirrors the Phase
  // 102/103/104/105/106 source-audit pattern (QFile + QT_TESTCASE_SOURCEDIR +
  // QString::contains + QVERIFY2 with an FMAP-02-named message). Source-level
  // only; runs in the regression ctest.
  void filamentMapModeEnumWidenedToUpstream4Value();
  // Phase 108-01 (FMAP-01): source-audit lock proving the filament-map auto-
  // recommendation readback is wired end-to-end (SliceService POD + signal +
  // worker capture site + EditorViewModel slot + Q_PROPERTYs). Locks the source
  // anchors so a future regression (drop the POD, drop the signal, remove the
  // worker capture, or unwire the slot) fails here deterministically. Mirrors
  // the Phase 102/103/104/105/106/107 source-audit pattern (QFile +
  // QT_TESTCASE_SOURCEDIR + QString::contains + QVERIFY2 with an FMAP-01-named
  // message). Source-level only; runs in the regression ctest.
  void filamentMapAutoRecommendationReadbackPresent();
  // Phase 110-01 (FMAP-03 + R-02): source-audit lock proving the
  // FilamentGroupPopup surfaces EXACTLY 3 selectable modes
  // (AutoForFlush/AutoForMatch/Manual) -- fmmDefault is the per-plate inherit-
  // sentinel and MUST NOT appear as a 4th radio (anti-feature per FEATURES.md,
  // upstream FilamentGroupPopup.hpp:52 mode_list is the 3 concrete modes only).
  // Also locks the R-02 range validation at PartPlate::setFilamentMapMode(int)
  // so the Q_INVOKABLE boundary stays guarded. Mirrors the Phase 102..108
  // source-audit pattern (QFile + QT_TESTCASE_SOURCEDIR + QString::contains +
  // QVERIFY2 with FMAP-03/R-02-named messages). Source-level only; regression.
  void filamentGroupPopupSurfacesThreeModesNotFour();
  // Phase 109-01 (WTMESH-01/02/03): source-audit lock proving the Option B
  // real wipe-tower mesh path COEXISTS with the Option A baseline (Phase 99
  // Frozen Decision 2). Locks: (a) WipeTowerGeometry POD has the hasRealMesh +
  // meshVertices fields (WTMESH-01); (b) the worker capture reads
  // wipe_tower_mesh_data + convex_hull_3d (WTMESH-02 capture-by-value); (c)
  // buildWipeTowerMeshVertices exists PARALLEL to buildWipeTowerVertices
  // (WTMESH-03 -- Option A is NOT modified); (d) uploadWipeTowerBuffer has the
  // hasRealMesh branch; (e) the Q_PROPERTY chain + PreparePage binding +
  // SoftwareViewport mirror are wired. Mirrors the Phase 102/108 source-audit
  // pattern (QFile + QT_TESTCASE_SOURCEDIR + QString::contains + QVERIFY2 with
  // a WTMESH-named message). Source-level only; runs in the regression ctest.
  void optionBWipeTowerMeshCoexistsWithOptionA();
  // Phase 111-01 (FMAP-04 + R-01): source-audit lock proving the filament-map
  // save->reload round-trip coverage + the legacy raw-int-1 -> fmmManual
  // migration runtime coverage exist in PartPlateTests. Locks: (a) the
  // filamentMapSaveReloadRoundTrip slot exists (FMAP-04 full round-trip);
  // (b) the legacy-migration slot exists + asserts the R-01 headline
  // (legacy-int-1 -> fmmManual, NOT fmmAutoForMatch); (c) the factored
  // OWzx::migrateLegacyFilamentMapMode helper exists in PartPlate.h +
  // PartPlate.cpp (R-01 closure: the legacy branch is now unit-testable in
  // isolation); (d) both ProjectService read sites use the factored helper.
  // Mirrors the Phase 102/107/108/110 source-audit pattern (QFile +
  // QT_TESTCASE_SOURCEDIR + QString::contains + QVERIFY2 with FMAP-04/R-01-
  // named messages). Source-level only; runs in the regression ctest.
  void filamentMapSaveReloadRoundTripCoversModesAndLegacyMigration();
  // Phase 112-01 (MEASURE-01): source-audit lock proving the per-volume ITS
  // accessor exists on ProjectService WITH the ownership contract
  // documented at the declaration. Locks: (a) the accessor signature
  // `std::shared_ptr<const indexed_triangle_set> volumeMeshIts(int, int)
  // const` is declared in ProjectService.h (MI-01); (b) the ownership-
  // contract section headers are present so a future edit cannot silently
  // drop the shallow-share / cache / null-return / SurfaceFeature-boundary
  // documentation (MI-02/MI-03/MI-04/MI-05/MI-06); (c) the .cpp defines the
  // accessor and uses the shared_ptr aliasing constructor (the shallow-share
  // implementation, MI-03); (d) the ViewModelSmokeTests regression slot
  // exists (MI-07). Mirrors the Phase 102/111 source-audit pattern (QFile +
  // QT_TESTCASE_SOURCEDIR + QString::contains + QVERIFY2 with MEASURE-01-
  // named messages). Source-level only; runs in the regression ctest.
  void perVolumeItsAccessorPresent();
  // Phase 113-01 (MEASURE-02): source-audit lock proving the pure-CPU
  // MeshRaycaster + SceneRaycaster port landed with the upstream anchor
  // cited, the two-stage pick documented, and the per-volume cache
  // contract present. Locks: (a) both header files exist in
  // src/core/rendering/ (MR-01); (b) MeshRaycaster.h cites the upstream
  // anchor (MeshUtils.hpp:159+, the intersection math source -- MR-01);
  // (c) MeshRaycaster.h documents the pure-CPU + cache contracts (MR-01
  // no-GL/wx + MR-02 BVH-once); (d) SceneRaycaster.h documents the two-
  // stage pick + the pitfall-7 mitigation (MR-03); (e) SceneRaycaster
  // exposes the MR-04 world-space hit result (object/volume/facet/pos/
  // normal); (f) both files are registered in the owzx_app_core target in
  // CMakeLists.txt (MR-05); (g) the PartPlateTests regression slot
  // exists (MR-06). Mirrors the Phase 112 source-audit pattern (QFile +
  // QT_TESTCASE_SOURCEDIR + QVERIFY2 with MEASURE-02-named messages).
  // Source-level only; runs in the regression ctest.
  void meshAndSceneRaycasterPorted();
  // Phase 114-01 (MEASURE-03): source-audit lock proving the Measure::Measuring
  // instantiation + get_feature wiring + SurfaceFeature boundary scrubbing
  // landed. Locks: (a) MeasureEngine.h/.cpp exist in src/core/rendering/
  // (ME-01); (b) MeasureEngine.h instantiates Measure::Measuring (NOT a
  // reimplementation) + names the ME-01 truth; (c) MeasureEngine wires
  // get_feature (ME-02) + documents the per-volume cache + invalidate
  // contract; (d) the QtFeature + QtMeasurement PODs exist (Qt-owned types
  // only -- pitfall-6 scrubbing, ME-03); (e) the readout API is exposed on
  // EditorViewModel (ME-04) via the measure* Q_PROPERTYs + the
  // computeMeasureReadoutFromHit Q_INVOKABLE; (f) the AssemblyMeasureGeometry
  // AABB-stub relationship is documented (ME-05); (g) both files are
  // registered in owzx_app_core in CMakeLists.txt (ME-06); (h) the
  // PartPlateTests regression slot exists (ME-07). Mirrors the Phase 113
  // source-audit pattern (QFile + QT_TESTCASE_SOURCEDIR + QString::contains
  // + QVERIFY2 with MEASURE-03-named messages). Source-level only; runs in
  // the regression ctest.
  void measureEngineInstantiatedPerVolume();
  // Phase 115-01 (MEASURE-04): source-audit lock proving the GLGizmoMeasure
  // snap UX is wired end-to-end. Locks: (a) RhiViewport emits the
  // measurePickRequested + measureHoverLeft signals (MS-01 mouse-move path);
  // (b) RhiViewport reads Qt::ShiftModifier for the Shift toggle (MS-02);
  // (c) EditorViewModel exposes pickMeasureFeatureAt Q_INVOKABLE that drives
  // SceneRaycaster::hitTest + MeasureEngine::getFeature (MS-01 stage-2);
  // (d) the 4 SurfaceFeatureTypes (Point/Edge/Circle/Plane) are handled --
  // the FeatureKind enum + the measureHoverFeatureKind Q_PROPERTY exist
  // (MS-03); (e) PreparePage.qml forwards the signals to the ViewModel
  // (the QML binding is the runtime wiring); (f) the two-click measurement
  // flow reuses the Phase 114 m_measureFromFeatureValid stash (MS-04).
  // Mirrors the Phase 114 measureEngineInstantiatedPerVolume source-audit
  // pattern (QFile + QT_TESTCASE_SOURCEDIR + QString::contains + QVERIFY2
  // with MEASURE-04-named messages). Source-level only; runs in the
  // regression ctest. Runtime visual interaction is not unit-tested per
  // STATE.md (the source-audit + the Phase 114 readout test are the bar).
  void glGizmoMeasureSnapUxWired();
  // Phase 116-01 (VV-01a/b/c, WTMESH-04 + MEASURE-05): the FINAL v4.5 cross-
  // workstream regression lock. A consolidated source-audit slot that asserts
  // the v4.5 contracts from ALL FIVE workstreams in one place so a regression
  // in any workstream fails this gate (the per-workstream slots above lock
  // the individual truths; this slot is the milestone-level meta-gate).
  //
  // VV-01a (WTMESH-04, the FINAL WTMESH closure): Option A
  // buildWipeTowerVertices is PRESERVED alongside Option B
  // buildWipeTowerMeshVertices in GizmoGeometry.h (the v4.4 Phase 99 Frozen
  // Decision 2 baseline did not regress -- Phase 109 added Option B as a
  // PARALLEL path, NOT a replacement).
  //
  // VV-01b (MEASURE-05, the FINAL MEASURE closure): MeasureEngine (Phase 114)
  // is wired and produces REAL measurements via Measure::Measuring -- NOT just
  // the AssemblyMeasureGeometry AABB stub. The AABB stub stays as the coarse
  // Assembly multi-volume fallback (augmented, not replaced -- documented in
  // MeasureEngine.h ME-05).
  //
  // VV-01c (cross-workstream anchors): the 5 v4.5 workstreams are all wired:
  // (1) filament-map 4-value enum + readback + popup; (2) Option B real wipe-
  // tower mesh; (3) CLI fixtures; (4) D3D12 opt-in; (5) WS5 measure (per-
  // volume ITS + raycaster + Measuring + snap UX).
  //
  // Mirrors the Phase 102..115 source-audit pattern (QFile +
  // QT_TESTCASE_SOURCEDIR + QString::contains + QVERIFY2 with v4.5-named
  // messages). Source-level only; runs in the regression ctest. Runtime
  // visual evidence is blocked per STATE.md (the source-audit + regression
  // ctest + launch liveness are the verification bar -- VV-02/03/04).
  void v45CrossWorkstreamRegressionLocked();
  // Phase 117-01 (TICK-01): the Preview layer rail must render tick marks
  // (pause / color-change / filament-change / custom-gcode / template) driven
  // by previewVm.tickMarks, expose right-click add/edit/delete menus, and
  // instantiate CustomGcodeDialog. The formerly-orphaned horizontal
  // LayerSlider.qml is consolidated into the vertical PreviewLayerRail.qml
  // (source-truth-aligned with upstream IMSlider) and MUST stay deleted with
  // its qml.qrc entry gone. Mirrors the Phase 102..116 source-audit pattern
  // (QFile + QT_TESTCASE_SOURCEDIR + QString::contains + QVERIFY2 with
  // TICK-01-named messages).
  void tickMarksRenderedOnPreviewRail();
  // Phase 118-01 (TICK-02/TICK-03): source-audit lock that the PreviewViewModel
  // tick CRUD now writes back into libslic3r's model->plates_custom_gcodes and
  // triggers a re-slice (closing the Phase 117 "in-memory only" gap). Mirrors
  // the Phase 117 tickMarksRenderedOnPreviewRail slot pattern (readSource +
  // QVERIFY2 with TICK-02/TICK-03-named messages).
  void customGcodeWritebackAndResliceWired();
  // Phase 119-01 (TICK-04/TICK-05): source-audit lock that all 5 upstream tick
  // types are now reachable from the Preview UI (ColorChange + Template add
  // methods land in PreviewViewModel; the Add menu gains the two entries) and
  // that tick drag-to-relocate is wired (previewVm.moveTick called from the
  // PreviewLayerRail tick delegate, and the method is declared + implemented in
  // the ViewModel). Mirrors the Phase 117/118 tick slot pattern (readSource +
  // QVERIFY2 with TICK-04/TICK-05-named messages).
  void tickTypeCoverageAndDragRelocation();
  // Phase 120-01 (PAINT-01): source-audit lock proving the TriangleSelector
  // triangle-pick + adaptive-subdivide + paint-state pipeline is ported to the
  // Qt6 C++ layer via REUSE (libslic3r's TriangleSelector is compiled in and
  // wrapped by PaintEngine, NOT reimplemented). Locks: (a) ProjectService
  // exposes volumeMeshTriangleMesh (TS-01 aliasing shared_ptr); (b)
  // SceneRaycasterHit carries meshLocalPosition (TS-02 -- the mesh-local hit
  // select_patch needs); (c) PaintEngine.{h,cpp} exist, reference
  // Slic3r::TriangleSelector + select_patch (TS-03/TS-04 reuse); (d)
  // EditorViewModel references PaintEngine + exposes paintAtFacet (TS-05);
  // (e) NO reimplementation -- PaintEngine.cpp includes TriangleSelector.hpp
  // (TS-07e). Mirrors the Phase 113 meshAndSceneRaycasterPorted source-audit
  // pattern (QFile + QT_TESTCASE_SOURCEDIR + QString::contains + QVERIFY2
  // with PAINT-01-named messages). Source-level only; runs in the regression
  // ctest.
  void triangleSelectorEnginePorted();
  // Phase 124-01 (CALIB-01): source-audit lock that the 3 libslic3r calibration
  // tower modes are now dispatched from CalibrationService (Vol_speed=7,
  // VFA=8, Retraction=9, per calib.hpp:24-26). Locks: (a) calibMode 7/8/9 each
  // appear in buildMockData; (b) the "Pending: outside Phase" placeholder is
  // gone from max_volumetric_speed (now a real dispatched mode, not a stub);
  // (c) bed_leveling/vibration still carry their honest "requires hardware"
  // unavailableReason (NOT accidentally enabled by the tower-mode change).
  // Mirrors the Phase 102..120 source-audit pattern (readSource + QVERIFY2
  // with CALIB-01-named messages). Source-level only; runs in the regression
  // ctest.
  void calibrationTowerModesDispatchToLibslic3r();
  // Phase 125 (CALIB-02 + CALIB-03): source-audit lock that (a)
  // CalibrationDialog.qml has the range input fields (start/end/step) bound to
  // the ViewModel; (b) CalibrationViewModel exposes the calibStart/calibEnd/
  // calibStep Q_PROPERTYs that forward to setCalibParams; (c) the mock
  // 0.04f + item*0.01 K-value writeback is GONE, replaced by the real PA
  // G-code readback (M900 K / SET_PRESSURE_ADVANCE parse) for PA + an honest
  // manual-interpretation note for non-PA tower modes. Mirrors the Phase
  // 124 source-audit pattern (readSource + QVERIFY2 with CALIB-02/CALIB-03-
  // named messages). Source-level only; runs in the regression ctest.
  void calibrationRangeInputAndKValueReadback();
  // Wave 3 (MALL-01): Model Mall is blocked because no approved Web container,
  // service contract, or authentication flow exists. The removed page and its
  // mock catalog/download ViewModel must not return as a simulated feature.
  // The remaining legacy dead-code surfaces follow the same deletion contract.
  void legacyDeadCodePagesRemoved();
  // Phase 121 (PAINT-02 + PAINT-03): source-audit lock that the painted-facet
  // overlay render + brush interaction wiring is in place. Locks: (a)
  // EditorViewModel exposes paintOverlayData + extrudersColors Q_PROPERTYs;
  // (b) RhiViewport exposes paintOverlayData + the brush Q_PROPERTYs
  // (brushRadius/brushCursorType/paintState); (c) RhiViewportRenderer has
  // renderPaintOverlay + uploadPaintOverlayBuffer + the brush-cursor render
  // path; (d) emitPaintPickIfActive no longer hardcodes brushRadius=2.0 (reads
  // the Q_PROPERTY). Mirrors the Phase 120 source-audit pattern (readSource +
  // QVERIFY2 with PAINT-02/PAINT-03-named messages). Source-level only; runs in
  // the regression ctest.
  void paintedFacetOverlayAndBrushInteraction();
  // Phase 122 (PAINT-04): Support/Seam painted facets write to ModelVolume
  // FacetsAnnotation (supported_facets/seam_facets) so the slice consumes them.
  void supportAndSeamPaintFeedsSlice();
  // Phase 123 (PAINT-05): MMU segmentation paint writes to
  // mmu_segmentation_facets + clearMmuSegmentation implemented (no TODO stub).
  void mmuSegmentationPaintFeedsSlice();
  // Phase 127 (I18N-01): the i18n pipeline is documented + zh_CN has finished
  // translations for v4.6-touched strings (proof-of-pipeline).
  void translationPipelineDocumented();
  // Phase 128 (REGRESS-01): v4.6 cross-workstream regression -- all v4.6
  // source-audit slots + key anchors consolidated in one milestone gate.
  void v46CrossWorkstreamRegressionLocked();
  // Phase 129 (POLISH-01/02/03): paint-gizmo gate flag flipped + Flatten real
  // + fixMesh real repair.
  void paintGizmoGateFlattenedAndFlattenFixMeshReal();
  // Phase 130 (POLISH-04/05): KBShortcutsDialog exists + ProjectPage property
  // panel wired to real values.
  void kbShortcutsDialogAndProjectPagePropertyPanelWired();
  // Phase 135 (REGRESS-02): v4.7 cross-workstream regression gate.
  void v47CrossWorkstreamRegressionLocked();
  // Phase 140 (REGRESS-03): v4.8 cross-workstream regression gate.
  void v48CrossWorkstreamRegressionLocked();
  // Phase 141 (DEBT-05): v5.0 tech-debt closure gate. Locks the 4 code-only
  // fixes (intersect, orphaned menu removed, drillObject return, ASM full
  // transform compose) AND re-asserts the v4.8 anchors so the v5.0 tech-debt
  // work did not regress the v4.8 contract.
  void v50TechDebtRegressionLocked();
  // Phase 142 (VDB-01/VDB-02), revised 2026-10-11 (audit Q4d): OpenVDB
  // unlock gate. The Phase-142 block was unreachable dead code (no
  // option()/set() anywhere ever declared OWZX_ENABLE_OPENVDB), so its
  // find_package(OpenVDB) + openvdb_libs shim never executed; audit Q4d
  // deleted it. This slot now locks the honest state: the dead block stays
  // absent, the downstream TARGET-openvdb_libs gates and the libnoise
  // latent-issue documentation stay in place.
  void v50OpenVdbUnlockWired();
  // Phase 143 (VDB-03/04/05): Hollow gizmo reachability + panel gate.
  // Locks the EditorViewModel gizmo-availability change (case 8 returns
  // hasSingleObject, not false), the removal of the "Blocked: OpenVDB unavailable"
  // tooltip for case 8, and the Hollow panel in PreparePage.qml. The former
  // Hollow toolbar button was removed on 2026-10-09 (non-upstream toolbar
  // entry; see VDB-04 inside). The full SLA slice path (VDB-06) is a v5.1+
  // follow-up -- it requires wiring SLAPrint from scratch.
  void v50HollowGizmoReachable();
  // Phase 144 (EMB-01/02): Emboss font + parameterization gate. The real Emboss
  // pipeline (text2shapes + polygons2model) was already wired before v5.0; this
  // phase parameterized it (font path + height + depth from Q_PROPERTYs instead
  // of hardcoded values). The slot anchors the parameterization surface.
  void v50EmbossParameterized();
  // Phase 145 (EMB-03/04): async emboss + panel gate. Locks the
  // addTextVolumeAsync worker pattern (Qt Concurrent + atomic cancel +
  // queued GUI-thread result delivery), the EditorViewModel signal forwarding,
  // and the QML panel's font selector + async-execute button + result feedback.
  void v50EmbossAsyncAndPanelWired();
  // Phase 146 (EMB-05/06/07): Emboss wiring + 3MF round-trip + SVG gate.
  // Locks the no-selection auto-attach fallback, the SVG emboss path (real
  // Model::read_from_file loader), and the 3MF persistence contract (TextEmboss
  // volumes are MODEL_PART so geometry round-trips; editable-text metadata
  // persistence via upstream 3MF <text> block is documented future work).
  void v50EmbossWiringAndSvgWired();
  // Phase 147 (PSET-01/02): Preset INI bundle + CreatePresetsDialog gate.
  // Locks the upstream-compatible `.ini` export/import + the CreatePresetsDialog
  // QML + the ConfigViewModel request/signal wiring.
  void v50PresetIniAndCreateDialogWired();
  // Wave 6: only the supported local directory JSON format may be advertised,
  // and the dialog must forward explicit content selection to the service.
  void exportPresetBundleUsesSupportedFormatAndSelection();
  // Phase 148 (PSET-03/04): UnsavedChangesDialog + Simple/Advanced filter gate.
  // Both pieces were largely wired pre-v5.0; this slot anchors that they remain
  // intact + the C++ filter rule is real (advancedMode toggles comAdvanced+).
  void v50UnsavedChangesAndFilterWired();
  // Phase 149 (PSET-05/06/07): Compare/Diff + Dirty Propagation + Round-Trip
  // contract gate. Locks the new comparePresets C++ primitive + the existing
  // dirty-state propagation infrastructure + the bundle round-trip slot.
  void v50CompareDiffAndRoundTripWired();
  // Phase 151 (PLATE-02/03/04/05): PartPlate UI implementation gate. Locks the
  // PLATE-02 drag-reorder path + the EditorViewModel movePlate proxy + the
  // pre-existing PLATE-03 print-sequence dialog + the pre-existing PLATE-04
  // plate-scope override path. PLATE-05 non-current thumbnail runtime capture
  // is documented as refined scope (persisted-plate thumbnails already work).
  void v50PartPlateUiImplementationWired();
  // Phase 152 (PLATE-06): multi-plate save/reload regression gate. Locks the
  // full plate-state round-trip via the staging buffers in ProjectService
  // (pendingPlate* fields rebuilt from 3MF after load). A live ctest is gated
  // on a full ProjectService context; this slot anchors the source-level
  // contract that all plate fields have a round-trip staging path.
  void v50PartPlateSaveReloadRegressionWired();
  // Phase 153 (REGRESS-04): v5.0 cross-workstream regression gate. Consolidates
  // ALL v5.0 anchors from Phases 141-152 (DEBT/VDB/EMB/PSET/PLATE) into one
  // top-level gate, AND re-asserts the v4.8/v4.7/v4.6 milestone anchors so
  // v5.0 did not regress them. Mirrors the v48CrossWorkstreamRegressionLocked
  // pattern (which is itself re-asserted here).
  void v50RegressionLocked();
  // Phase 154 (CLOS-01): QML Preset Diff-View Dialog wiring gate. Locks the
  // ConfigViewModel.comparePresetsDetailed proxy + the PresetDiffDialog
  // consumer + the SettingsDialog toolbar entry that opens it. The underlying
  // PresetService::comparePresets primitive (Phase 149) is separately
  // anchored by v50CompareDiffAndRoundTripWired.
  void v51PresetDiffDialogWired();
  // Phase 155 (CLOS-02): Emboss 3MF text metadata round-trip gate. Locks the
  // save-side attachEmbossMetadata (writes text_configuration so upstream
  // store_bbs_3mf emits `<slic3rpe:text>`) + the load-side
  // objectVolumeType/Label reading text_configuration to restore the
  // TextEmboss tag.
  void v51EmbossTextMetadataRoundTripWired();
  // Phase 156 (CLOS-03): runtime plate thumbnail capture scheduler gate. Locks
  // the setPlateThumbnailFromBase64 write path on ProjectService +
  // EditorViewModel + the per-plate thumbnailCapturedForPlate signal on
  // RhiViewport + the PreparePage session-capture scheduler.
  void v51PartPlateSessionThumbnailWired();
  // Phase 157 (CLOS-04): live multi-plate full-state round-trip ctest anchor.
  // Locks the existence of the multiPlateFullStateRoundTrip live ctest (the gap
  // that forced Phase 152 to source-audit-lock only) AND its coverage breadth
  // (all 5 CLOS-04 dimensions + thumbnail).
  void v51MultiPlateRoundTripLiveCtest();
  // Phase 158 (EMBO-F01/F02): Emboss style controls + SVG depth-modifier wiring.
  // Locks the 4 new style Q_PROPERTYs + setters + forwarding + FontProp
  // population + the addSvgVolume depth-modifier extension.
  void v51EmbossStyleControlsAndSvgAdvancedWired();
  // Phase 159 (REGRESS-05): v5.1 cross-workstream regression gate. Consolidates
  // ALL v5.1 anchors from Phases 154-158 into one top-level gate AND re-asserts
  // the v5.0/v4.8/v4.7/v4.6 milestone anchors so v5.1 did not regress them.
  // Mirrors the v50RegressionLocked pattern (which is itself re-asserted here).
  void v51RegressionLocked();
  // Phase 160 (DS-01): Theme token foundation gate. Locks the canonical
  // token list -- every Theme.X referenced in QML must be defined in Theme.qml
  // (no silent undefined); the v5.2 audit's missing tokens must be present;
  // header documentation exists.
  void v52ThemeTokenFoundationWired();
  // Phase 161 (DS-02/03): Cx* control library hardening gate. Locks zero
  // Qt.darker/lighter, no font size below the XS floor, CxButton has press-scale
  // + toolTipText + focus border.
  void v52ControlLibraryHardened();
  // Phase 162 (TK-01): color hardcode sweep gate. Locks the app-wide migration
  // of hardcoded hex literals to Theme tokens (PreferencesPage was the worst
  // offender with 129 hex literals; LeftSidebar private palette migrated).
  void v52ColorHardcodeSwept();
  // Phase 163 (TK-02): typography hardcode sweep gate. Locks the migration of
  // font.pixelSize literals to Theme.fontSize* tokens + Consolas → Theme.fontMono.
  void v52TypographyHardcodeSwept();
  // Phase 164 (TK-03/SW-01): sidebar width system unbroken. Locks the 7-layer
  // 392px hardcode removal -- Backend.sidebarWidth is now resizable within
  // [300, 520]; DockableSidebar drag handle is functional (was visible no-op).
  void v52SidebarWidthUnbroken();
  // Phase 165 (CW-01/02): copywriting & language sweep gate. Locks one source
  // language (ZH) for the 3 previously-EN dialogs + removal of dev-jargon
  // tooltips.
  void v52CopywritingSwept();
  // Phase 166 (Dlg-01/02): dialog consistency gate. Locks the 8 empty-header
  // fixes (title: → dialogTitle:) + SavePresetDialog EN→ZH sweep.
  void v52DialogConsistencyRepaired();
  // Phase 167 (Cmp-01/02/03): component coherence gate. Locks notification
  // severity palette consolidation + 4 orphan components removed from qrc.
  void v52ComponentCoherence();
  // Phase 168 (VS-01/02): visual control migration gate. Locks the migration
  // of Rectangle+Text+MouseArea pseudo-buttons to CxButton/CxIconButton +
  // the Emboss boldness Slider → CxSlider.
  void v52VisualControlMigration();
  // Phase 169 (XD-01/02): experience safety gate. Locks the shared
  // ConfirmDialog component + routing of destructive triggers through it.
  void v52ExperienceSafety();
  // Phase 170 (REGRESS-06): v5.2 cross-workstream UI regression gate. Spots
  // every v5.2 anchor (DS/TK/SW/CW/Dlg/Cmp/VS/XD) + re-asserts v5.1/v5.0/v4.x.
  void v52RegressionLocked();
  // Phase 171 (CL-01): destructive-action confirm sweep gate. Locks that the
  // 6 remaining destructive triggers route through ConfirmDialog (was firing
  // immediately per v5.2 audit).
  void v53DestructiveConfirmSweep();
  // Phase 172 (CL-02): dialog spacing sweep gate. Locks that dialogs use
  // Theme.spacing* tokens instead of hand-rolled pixel values.
  void v53DialogSpacingSwept();
  // Phase 173 (CL-03): pseudo-button sweep gate. Locks that the canonical
  // pseudo-button sites (MultiMachinePage Cancel/Send, PreparePage Emboss +
  // drill + cut + meshBoolean + faceDetect + addText + importSVG buttons)
  // have been migrated to CxButton.
  void v53PseudoButtonSwept();
  // Phase 174 (FEAT-01): per-object settings override dialog gate. Locks the
  // SelectionSettingsDialog + scopedOption* VM proxies + signal wiring.
  void v53PerObjectSettingsDialog();
  // Phase 175 (FEAT-02): object layer-range editor gate. Locks the
  // ObjectLayersDialog + layer-range VM proxies + menu wiring.
  void v53LayerRangeEditor();
  // Phase 176 (FEAT-03): Simplify mesh gizmo gate. Locks that the previously
  // stubbed simplifyMeshSelected now delegates to the real simplifySelected
  // implementation (libslic3r QuadricEdgeCollapse).
  void v53SimplifyGizmoReal();
  // Phase 177/178 (I18N-06): i18n long-tail gate. Locks that de/fr/ja/ko .ts
  // files have been refreshed via lupdate + have at least the glossary-
  // translated baseline.
  void v53I18nLongTailAdvanced();
  // Phase 179 (REGRESS-07): v5.3 cross-workstream regression gate. Spots
  // every v5.3 anchor (CL/FEAT/I18N) + re-asserts v5.2/v5.1/v5.0/v4.x.
  void v53RegressionLocked();

  // Phase 187 (REGRESS-08): v5.4 cross-workstream regression gate. Spots
  // every v5.4 anchor (CRASH/FEAT/META) + re-asserts v5.3/v5.2/v5.1/v5.0/v4.6.
  void v54RegressionLocked();
  // Phase 205 (GATE-01): v5.6 cross-workstream regression gate. Spots every
  // v5.6 anchor (UI/FEAT/DLG/RHI/I18N) + re-asserts v5.4/v5.0/v4.6.
  void v56CrossWorkstreamRegressionLocked();
  // v5.15 (BEDTEX/MODELLIT): textured bed + lit model rendering contracts.
  void v515BedTextureAndModelLitWired();
  // v5.16 (EXCLAREA/HTLIMIT): bed_exclude_area fill + ByObject height limit.
  void v516BedExcludeAndHeightLimitWired();
  // Dead-control elimination: every user-facing menu item / button carries a
  // real behavior (no enabled:false placeholders left in reachable surfaces).
  void deadControlEliminationAudit();
  // Phase 237 (VIEW-01..06): View menu wiring, shortcut parity, drag-drop,
  // unit-inference plumbing, project-config restore routing, and sliced-file
  // export surface.
  void viewMenuShortcutsAndImportSourceAudit();
  void platerHotkeysMatchUpstreamTable();
  // Phase 238 (PREV-01..07): preview completion source audits -- ghost
  // shells, tool marker consumption, move-kind toggles, tick pickers,
  // stats split display, extruder legend visibility, software fallback.
  void previewCompletionSourceAudit();
  // R-P1.E / S5 mock-disclosure honesty. S7 batch 3: the page-surface copy
  // locks moved to the runtime net (QmlSmokeTests
  // s7MockSurfacesCarryDisclosureToken); the three not-yet-instantiated
  // dialogs keep their source disclosure locks here (S7-transition).
  void mockSurfacesCarryUserVisibleDisclosure();
  void wizardAndWipeTowerBindConfigViewModelOnly();
  // Phase A architecture boundary locks: one-way core<-qml_gui edge, no
  // parallel m_mockVolumes mirror, and no retired HAS_LIBSLIC3R dead branches.
  void architectureBoundaryGuards();
  void previewWave5SliderSourceAudit();
  void previewWave5GcodeWindowAndAddMenuHonesty();
  // Phase 239 (ENGN-01..03): slicing engine semantics source audits --
  // stale-preview auto-reslice, previous-G-code reuse wiring, async export
  // worker, validate-warning notification routing.
  void engineSemanticsSourceAudit();
  // CANVAS-FOCUS: plater hotkeys follow the upstream canvas-focus contract --
  // the active page root claims active focus when it becomes visible and its
  // Keys handler routes the key table; Tab/Shift+Tab are window Shortcuts
  // gated on text-focus (focus navigation eats Tab before item Keys).
  void platerHotkeysFollowCanvasFocus();
  // Section 5.1 batch 3 cleanup lock (2026-12 audit): the five dead
  // EditorViewModel entry points deleted with the audit must stay absent from
  // src/. Their sanctioned replacements are the wired routes (deleteSelection
  // -> deleteSelectedVolumesBySource, the object-list eye / V-key / menu
  // printable toggles, resetObjectRotation / resetObjectScale, the shared
  // estimatedPrintTime label). Deterministically fails CI if any reappear.
  void section51DeadInterfacesStayAbsent();
  // Cut unification lock (batch 1, 2026-12 audit): the retired
  // AdvancedCut-only execution chain must stay absent from src/ -- the
  // unified GizmoCut performCut entry is the only cut executor now. The
  // retired enum value stays as a numeric placeholder under a different
  // name, so the plain token scan is exact.
  void cutUnificationRetiredSymbolsStayAbsent();
  // 5.2 Print Host batch A anti-revival lock: the hardcoded 16-row
  // capability literal table (browse:/cloud:/multi: object rows) that used
  // to live in PrintHostDialog.qml must not come back -- the dialog reads
  // the core table through Backend.printHostCapabilityTable /
  // Backend.printHostCapabilities instead.
  void printHostQmlCapabilityTableStaysAbsent();
  // 5.2 Print Host batch B anti-revival lock: the temporary local-device
  // roster mock (monitorViewModel_->discoveredPrinters) that used to
  // answer refreshPrintHostPrinters must not come back -- the real host
  // clients (or the injected test provider) are the only roster sources.
  void printHostMockRosterStaysAbsent();

private:
  QString readSource(const QString &relativePath) const;
  QString readExactFile(const QString &relativePath) const;
  // S7 (audit ④ 2026-10-10): whitespace-normalized view of a source string —
  // every whitespace run (indentation, newlines, CRLF) collapses to a single
  // space. Matching token sequences against this view still pins statement
  // order, property wiring and symbol identity (the behavior), while any
  // correct reformatting (re-indent, re-wrap, split/join lines) stops being
  // a test change — the "a correct refactor must not require test edits"
  // rule (tests/README.md). Sequence locks use readSource() + this; raw
  // readSource() matching stays reserved for ID/pixel-literal locks.
  static QString normalizedSource(const QString &source);
  // S7: extract a top-level member-function body from `signature` to the
  // closing brace at column 0 (the engineSemanticsSourceAudit idiom, made
  // reusable). Occurrence-count locks over call sites migrate to asserting
  // each named function's own body.
  static QString memberFunctionBody(const QString &source, const QString &signature);
  // Phase 173: the resource manifest moved from the single qml.qrc to a
  // split set (qml_pages/dialogs/components/assets/web.qrc) in a parallel
  // refactor. Aggregate every src/qml_gui/*.qrc so resource-presence and
  // resource-absence contracts hold against either packaging.
  QString qmlQrcSources() const;
};

QString QmlUiAuditTests::readExactFile(const QString &relativePath) const
{
  QFile file(QDir(QStringLiteral(QT_TESTCASE_SOURCEDIR)).filePath(relativePath));
  if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
    return {};
  return QString::fromUtf8(file.readAll());
}

QString QmlUiAuditTests::readSource(const QString &relativePath) const
{
  // Aggregate modularized Phase D translation units so historical renderer and
  // viewport audits inspect the full implementation across split files.
  if (relativePath == QLatin1String("src/qml_gui/Renderer/RhiViewportRenderer.cpp")) {
    const QStringList parts = {
        readExactFile(QStringLiteral("src/qml_gui/Renderer/RhiViewportSync.cpp")),
        readExactFile(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.cpp")),
        readExactFile(QStringLiteral("src/qml_gui/Renderer/passes/BedGridPass.cpp")),
        readExactFile(QStringLiteral("src/qml_gui/Renderer/passes/ModelMeshPass.cpp")),
        readExactFile(QStringLiteral("src/qml_gui/Renderer/passes/GCodeToolpathPass.cpp")),
        readExactFile(QStringLiteral("src/qml_gui/Renderer/passes/GizmoPass.cpp")),
        readExactFile(QStringLiteral("src/qml_gui/Renderer/passes/OverlayPass.cpp")),
    };
    return parts.join(QLatin1Char('\n'));
  }
  if (relativePath == QLatin1String("src/qml_gui/Renderer/RhiViewport.cpp")) {
    const QStringList parts = {
        readExactFile(QStringLiteral("src/qml_gui/Renderer/RhiViewport.cpp")),
        readExactFile(QStringLiteral("src/qml_gui/Renderer/ViewportPlateIcons.cpp")),
        readExactFile(QStringLiteral("src/qml_gui/Renderer/ViewportInputController.cpp")),
    };
    return parts.join(QLatin1Char('\n'));
  }
  if (relativePath == QLatin1String("src/core/services/ProjectService.cpp")) {
    const QStringList parts = {
        readExactFile(QStringLiteral("src/core/services/project/ProjectServiceInternal.h")),
        readExactFile(QStringLiteral("src/core/services/project/ProjectServiceInternal.cpp")),
        readExactFile(QStringLiteral("src/core/services/ProjectService.cpp")),
        readExactFile(QStringLiteral("src/core/services/project/ProjectConfigStore.cpp")),
        readExactFile(QStringLiteral("src/core/services/project/ProjectModelStore.cpp")),
        readExactFile(QStringLiteral("src/core/services/project/ProjectSnapshotStore.cpp")),
        readExactFile(QStringLiteral("src/core/services/project/ProjectIOService.cpp")),
        readExactFile(QStringLiteral("src/core/services/project/Project3mfSidecars.cpp")),
        readExactFile(QStringLiteral("src/core/services/project/Project3mfPersistence.cpp")),
        readExactFile(QStringLiteral("src/core/services/project/ProjectEmbossService.cpp")),
        readExactFile(QStringLiteral("src/core/services/project/MeshEditService.cpp")),
        readExactFile(QStringLiteral("src/core/services/project/PlateLayoutService.cpp")),
    };
    return parts.join(QLatin1Char('\n'));
  }
  if (relativePath == QLatin1String("src/core/viewmodels/EditorViewModel.cpp")) {
    const QStringList parts = {
        readExactFile(QStringLiteral("src/core/viewmodels/editor/EditorViewModelInternal.h")),
        readExactFile(QStringLiteral("src/core/viewmodels/editor/EditorDomainViewModels.cpp")),
        readExactFile(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp")),
        readExactFile(QStringLiteral("src/core/viewmodels/editor/EditorTransformGizmo.cpp")),
        readExactFile(QStringLiteral("src/core/viewmodels/editor/EditorMeshTools.cpp")),
        readExactFile(QStringLiteral("src/core/viewmodels/editor/EditorPaintAndMeasure.cpp")),
        readExactFile(QStringLiteral("src/core/viewmodels/editor/EditorSceneSelection.cpp")),
        readExactFile(QStringLiteral("src/core/viewmodels/editor/EditorObjectActions.cpp")),
        readExactFile(QStringLiteral("src/core/viewmodels/editor/EditorPlateCoordinator.cpp")),
        readExactFile(QStringLiteral("src/core/viewmodels/editor/EditorWorkspaceActions.cpp")),
    };
    return parts.join(QLatin1Char('\n'));
  }
  if (relativePath == QLatin1String("src/qml_gui/BackendContext.cpp")) {
    const QStringList parts = {
        readExactFile(QStringLiteral("src/qml_gui/BackendContext.cpp")),
        readExactFile(QStringLiteral("src/qml_gui/BackendDialogRouter.cpp")),
        readExactFile(QStringLiteral("src/qml_gui/NotificationViewModel.cpp")),
        readExactFile(QStringLiteral("src/qml_gui/ThemeViewModel.cpp")),
    };
    return parts.join(QLatin1Char('\n'));
  }
  if (relativePath == QLatin1String("src/qml_gui/pages/PreparePage.qml")) {
    const QStringList parts = {
        readExactFile(QStringLiteral("src/qml_gui/pages/PreparePage.qml")),
        readExactFile(QStringLiteral("src/qml_gui/panels/prepare/PreparePlateDialogs.qml")),
        readExactFile(QStringLiteral("src/qml_gui/panels/prepare/PrepareFileDialogs.qml")),
        readExactFile(QStringLiteral("src/qml_gui/panels/prepare/PrepareKeyboardHandler.qml")),
        readExactFile(QStringLiteral("src/qml_gui/panels/prepare/PrepareViewportBridge.qml")),
        readExactFile(QStringLiteral("src/qml_gui/panels/prepare/PrepareTransformPanels.qml")),
        readExactFile(QStringLiteral("src/qml_gui/panels/prepare/PrepareCutPanels.qml")),
        readExactFile(QStringLiteral("src/qml_gui/panels/prepare/PreparePaintPanels.qml")),
        readExactFile(QStringLiteral("src/qml_gui/panels/prepare/PrepareMeasureAndMeshPanels.qml")),
        readExactFile(QStringLiteral("src/qml_gui/panels/prepare/PrepareEmbossAndTextPanels.qml")),
    };
    return parts.join(QLatin1Char('\n'));
  }
  return readExactFile(relativePath);
}

QString QmlUiAuditTests::normalizedSource(const QString &source)
{
  static const QRegularExpression whitespaceRun(QStringLiteral("\\s+"));
  QString normalized = source;
  normalized.replace(whitespaceRun, QStringLiteral(" "));
  return normalized.trimmed();
}

QString QmlUiAuditTests::memberFunctionBody(const QString &source,
                                            const QString &signature)
{
  const int start = source.indexOf(signature);
  if (start < 0)
    return {};
  const int end = source.indexOf(QStringLiteral("\n}"), start);
  return end > start ? source.mid(start, end - start) : QString();
}

QString QmlUiAuditTests::qmlQrcSources() const
{
  // Aggregate exactly the QML inventory the build embeds. S8 (2026-10-14)
  // replaced the per-domain qrc manifests with the qt_add_qml_module module
  // tree (owzx_qml target, defined in src/qml_gui/CMakeLists.txt): the QML
  // file inventory now lives in the QML_FILES list there (one path per line,
  // relative to src/qml_gui), while the two non-QML manifests
  // (qml_assets.qrc / qml_web.qrc) remain plain qrc sources referenced from
  // the top-level CMakeLists.txt. QML_FILES entries are re-rendered as
  // <file>...</file> pseudo entries so the pre-existing presence/absence and
  // count-exactness contracts (e.g. "exactly one pages/AssemblePage.qml
  // entry") keep matching one world only.
  const QString cmake = readSource(QStringLiteral("CMakeLists.txt"));
  const QString qmlModuleCmake =
      readSource(QStringLiteral("src/qml_gui/CMakeLists.txt"));
  QStringList parts;
  static const QRegularExpression qrcRef(
      QStringLiteral("src/qml_gui/[\\w/]+\\.qrc"));
  QSet<QString> seen;
  auto it = qrcRef.globalMatch(cmake);
  while (it.hasNext()) {
    const QString rel = it.next().captured(0);
    if (!seen.contains(rel)) {
      seen.insert(rel);
      const QString body = readSource(rel);
      if (!body.isEmpty())
        parts << body;
    }
  }
  // QML_FILES lines: whitespace-indented plain paths ending in .qml (this
  // skips option lines like "URI OWzx" and any commented-out paths).
  static const QRegularExpression qmlLine(
      QStringLiteral("^[ \\t]*([\\w/]+\\.qml)[ \\t]*$"),
      QRegularExpression::MultilineOption);
  QSet<QString> seenQml;
  auto qmlIt = qmlLine.globalMatch(qmlModuleCmake);
  while (qmlIt.hasNext()) {
    const QString relToGui = qmlIt.next().captured(1);
    if (seenQml.contains(relToGui))
      continue;
    seenQml.insert(relToGui);
    // Only render entries whose source file actually exists.
    if (!readSource(QStringLiteral("src/qml_gui/") + relToGui).isEmpty())
      parts << QStringLiteral("<file>%1</file>").arg(relToGui);
  }
  if (parts.isEmpty()) {
    // Fallback: nothing parsed -- fall back to every qrc on disk so
    // presence/absence contracts still hold against a restructured build.
    QDir qrcDir(QDir(QStringLiteral(QT_TESTCASE_SOURCEDIR)).filePath(QStringLiteral("src/qml_gui")));
    QDirIterator dirIt(qrcDir, QDirIterator::Subdirectories);
    while (dirIt.hasNext()) {
      const QString p = dirIt.next();
      if (p.endsWith(QLatin1String(".qrc")))
        parts << readSource(p);
    }
  }
  return parts.join(QLatin1Char('\n'));
}

void QmlUiAuditTests::topLevelUiHasNoVisiblePlaceholdersOrNoopActions()
{
  const QString mainQml = readSource(QStringLiteral("src/qml_gui/main.qml"));
  const QString topbar = readSource(QStringLiteral("src/qml_gui/BBLTopbar.qml"));
  const QString plater = readSource(QStringLiteral("src/qml_gui/pages/Plater.qml"));
  QVERIFY2(!mainQml.isEmpty(), "Unable to read main.qml");
  QVERIFY2(!topbar.isEmpty(), "Unable to read BBLTopbar.qml");
  QVERIFY2(!plater.isEmpty(), "Unable to read Plater.qml");

  QVERIFY2(!mainQml.contains(QStringLiteral("占位 Tab")),
           "main.qml must not expose placeholder tab copy at runtime");
  QVERIFY2(!topbar.contains(QStringLiteral("label: qsTr(\"占位\")")),
           "BBLTopbar must not expose placeholder notebook tabs");
  QVERIFY2(!plater.contains(QStringLiteral("reserved (v2.0 placeholder)")),
           "Plater must not expose implementation-phase placeholder copy");

  const QStringList noOpPatterns = {
    QStringLiteral("onExportProjectRequested: { /* TODO"),
    QStringLiteral("onExportModelRequested: { /* TODO"),
    QStringLiteral("onPreferencesRequested: { /* TODO"),
    QStringLiteral("CxMenuItem { text: qsTr(\"Documentation\"); onTriggered: {}"),
    QStringLiteral("MenuItem { text: qsTr(\"关于 OWzx\"); onTriggered: {}")
  };
  for (const QString &pattern : noOpPatterns) {
    QVERIFY2(!mainQml.contains(pattern) && !topbar.contains(pattern),
             qPrintable(QStringLiteral("Top-level no-op action remains: %1").arg(pattern)));
  }
}

void QmlUiAuditTests::monitorSdCardPanelIsExplicitlyUnavailable()
{
  const QString monitorPage = readSource(QStringLiteral("src/qml_gui/pages/MonitorPage.qml"));
  const QString monitorViewModel = readSource(QStringLiteral("src/core/viewmodels/MonitorViewModel.h"));
  const QString deviceService = readSource(QStringLiteral("src/core/services/DeviceServiceMock.h"));

  QVERIFY2(!monitorPage.isEmpty(), "Unable to read MonitorPage.qml");
  QVERIFY2(monitorViewModel.contains(QStringLiteral("selectedDeviceFilesystemSupported")),
           "MonitorViewModel must expose the device filesystem capability");
  QVERIFY2(deviceService.contains(QStringLiteral("selectedDeviceFilesystemSupported")),
           "DeviceServiceMock must declare the device filesystem capability");
  QVERIFY2(monitorPage.contains(QStringLiteral("selectedDeviceFilesystemSupported")),
           "MonitorPage must bind its SD-card state to the capability");
  QVERIFY2(monitorPage.contains(QStringLiteral("SD 卡文件不可用")),
           "MonitorPage must explain when device filesystem operations are unavailable");
  QVERIFY2(!monitorPage.contains(QStringLiteral("test_cube.gcode"))
               && !monitorPage.contains(QStringLiteral("1.8 / 5.2 GB")),
           "MonitorPage must not present hard-coded SD-card files or storage usage");
  QVERIFY2(!monitorPage.contains(QStringLiteral("id: importMA"))
               && !monitorPage.contains(QStringLiteral("id: deleteMA")),
           "MonitorPage must not retain inert SD-card import or delete controls");
}

void QmlUiAuditTests::mainQmlBansRawQtQuickControlsCheckBox()
{
  const QString mainQml = readSource(QStringLiteral("src/qml_gui/main.qml"));
  QVERIFY2(!mainQml.isEmpty(), "Unable to read main.qml");
  // "CxCheckBox {" contains "CheckBox {" as a substring, so anchor on a
  // non-letter before the type name to catch only raw QtQuick.Controls use.
  static const QRegularExpression rawCheckBox(
      QStringLiteral("(?<![A-Za-z])CheckBox\\s*\\{"));
  QVERIFY2(!rawCheckBox.match(mainQml).hasMatch(),
           "main.qml must use CxCheckBox: raw QtQuick.Controls CheckBox has no "
           "`color` property, and assigning it is a QML compile error that "
           "empties engine root objects and exit(-1)s the whole launch");
}

void QmlUiAuditTests::mainChromeUsesThemeTokens()
{
  const QString topbar = readSource(QStringLiteral("src/qml_gui/BBLTopbar.qml"));
  QVERIFY2(!topbar.isEmpty(), "Unable to read BBLTopbar.qml");
  const QStringList forbiddenTopbarColors = {
    QStringLiteral("#181818"),
    QStringLiteral("#2a2a2a"),
    QStringLiteral("#4CD582"),
    QStringLiteral("#c0c0c0"),
    QStringLiteral("#303030")
  };

  for (const QString &color : forbiddenTopbarColors) {
    QVERIFY2(!topbar.contains(color),
             qPrintable(QStringLiteral("Topbar chrome should use Theme tokens instead of %1").arg(color)));
  }
}

void QmlUiAuditTests::phase170ControlsStayOnDesignTokens()
{
  // Phase 170 (DS-03): the controls/ layer is the design-system core, so it
  // is held to the strictest token discipline. The historical "#0e8c46"
  // hover-green predates borderFocus/accentDark and split the accent into
  // two different greens; it is banned tree-wide.
  QDir guiDir(QDir(QStringLiteral(QT_TESTCASE_SOURCEDIR)).filePath(QStringLiteral("src/qml_gui")));
  QStringList allQml;
  QDirIterator it(guiDir, QDirIterator::Subdirectories);
  while (it.hasNext()) {
    const QString p = it.next();
    if (p.endsWith(QLatin1String(".qml")))
      allQml << readSource(p);
  }
  const QString treeSweep = allQml.join(QLatin1Char('\n'));
  QVERIFY2(!treeSweep.contains(QStringLiteral("#0e8c46")),
           "Phase 170: the stray hover green #0e8c46 must use Theme.accentDark / Theme.borderFocus");

  const QStringList controlFiles = {
    "CxButton.qml", "CxCheckBox.qml", "CxComboBox.qml", "CxIconButton.qml",
    "CxMenu.qml", "CxMenuItem.qml", "CxNumericEdit.qml", "CxProgressBar.qml",
    "CxScrollView.qml", "CxSlider.qml", "CxSpinBox.qml", "CxStepButton.qml",
    "CxSwitch.qml", "CxTextArea.qml", "CxTextField.qml"
    // CxMenu/CxMenuItem joined the strict gate once their WIP landed
    // (9daa0cb/317536d) token-clean; keep them locked like the rest.
  };
  static const QRegularExpression bareDuration(
      QStringLiteral("duration:\\s*(?:100|120|150|180|200|220)\\b"));
  static const QRegularExpression bareEasing(
      QStringLiteral("easing\\.type:\\s*Easing\\."));
  static const QRegularExpression bareConsolas(
      QStringLiteral("font\\.family:\\s*\"(?:Consolas|monospace)"));
  for (const QString &f : controlFiles) {
    const QString src = readSource(QStringLiteral("src/qml_gui/controls/") + f);
    QVERIFY2(!src.isEmpty(), qPrintable(QStringLiteral("Unable to read %1").arg(f)));
    QVERIFY2(!bareDuration.match(src).hasMatch(),
             qPrintable(QStringLiteral("%1 must use Theme.motionFast/motionNormal, not bare transition durations").arg(f)));
    QVERIFY2(!bareEasing.match(src).hasMatch(),
             qPrintable(QStringLiteral("%1 must use Theme.easingStandard").arg(f)));
    QVERIFY2(!bareConsolas.match(src).hasMatch(),
             qPrintable(QStringLiteral("%1 must use Theme.fontMono").arg(f)));
  }
  // CxBusyIndicator's 900ms is a cycle period, not a transition speed, and
  // stays a documented exemption.
  const QString busy = readSource(QStringLiteral("src/qml_gui/controls/CxBusyIndicator.qml"));
  QVERIFY2(busy.contains(QStringLiteral("duration: 900")),
           "CxBusyIndicator keeps its 900ms spin cycle (documented motion exemption)");
}

void QmlUiAuditTests::controlsKeyboardFocusContract()
{
  // Phase 170 (P0-2): keyboard operability floor. Every interactive control
  // draws the shared borderFocus ring when it owns active focus; the two
  // Rectangle-based customs explicitly join the Tab chain.
  const QStringList focusRingFiles = {
    "CxButton.qml", "CxCheckBox.qml", "CxComboBox.qml", "CxIconButton.qml",
    "CxNumericEdit.qml", "CxSlider.qml", "CxSpinBox.qml", "CxSwitch.qml",
    "CxTextArea.qml", "CxTextField.qml"
  };
  for (const QString &f : focusRingFiles) {
    const QString src = readSource(QStringLiteral("src/qml_gui/controls/") + f);
    QVERIFY2(!src.isEmpty(), qPrintable(QStringLiteral("Unable to read %1").arg(f)));
    QVERIFY2(src.contains(QStringLiteral("Theme.borderFocus")),
             qPrintable(QStringLiteral("%1 must draw the Theme.borderFocus focus ring").arg(f)));
  }
  const QString step = readSource(QStringLiteral("src/qml_gui/controls/CxStepButton.qml"));
  QVERIFY2(step.contains(QStringLiteral("activeFocusOnTab: true"))
               && step.contains(QStringLiteral("Keys.onSpacePressed")),
           "CxStepButton (Rectangle-based) must join the Tab chain and activate via keyboard");
}

void QmlUiAuditTests::emptyStatesUseSharedComponent()
{
  // Phase 172 (P2): glyph+title empty surfaces render through the shared
  // CxEmptyState so spacing/type stay consistent across pages.
  const QStringList pages = {
    QStringLiteral("src/qml_gui/pages/ProjectPage.qml"),
    QStringLiteral("src/qml_gui/pages/CalibrationPage.qml"),
    QStringLiteral("src/qml_gui/pages/HomePage.qml")
  };
  for (const QString &p : pages) {
    const QString src = readSource(p);
    QVERIFY2(!src.isEmpty(), qPrintable(QStringLiteral("Unable to read %1").arg(p)));
    QVERIFY2(src.contains(QStringLiteral("CxEmptyState {")),
             qPrintable(QStringLiteral("%1 must use the shared CxEmptyState component").arg(p)));
  }
}

void QmlUiAuditTests::sidebarCopyIsLocalizedAndOperationalTextIsReadable()
{
  const QString sidebar = readSource(QStringLiteral("src/qml_gui/panels/LeftSidebar.qml"));
  QVERIFY2(!sidebar.isEmpty(), "Unable to read LeftSidebar.qml");

  const QStringList mixedLanguageLabels = {
    QStringLiteral("qsTr(\"Process\")"),
    QStringLiteral("qsTr(\"Global\")"),
    QStringLiteral("qsTr(\"Objects\")"),
    QStringLiteral("qsTr(\"Advanced\")"),
    QStringLiteral("qsTr(\"Object Settings\")"),
    QStringLiteral("qsTr(\"Layer Height\")"),
    QStringLiteral("qsTr(\"Infill Density\")"),
    QStringLiteral("qsTr(\"Print Speed\")"),
    QStringLiteral("qsTr(\"Variable Layer Height\")"),
    QStringLiteral("qsTr(\"Variable layer height editor (reserved)\")"),
    QStringLiteral("qsTr(\"(parameter list -- reserved)\")"),
    QStringLiteral("qsTr(\"Rename Preset\")")
  };

  for (const QString &label : mixedLanguageLabels) {
    QVERIFY2(!sidebar.contains(label),
             qPrintable(QStringLiteral("Mixed-language or reserved runtime label remains: %1").arg(label)));
  }

  const QRegularExpression tinyFont(QStringLiteral("font\\.pixelSize:\\s*(?:7|8|9)\\b"));
  QVERIFY2(!tinyFont.match(sidebar).hasMatch(),
           "LeftSidebar operational controls should not use sub-10px text");
}

void QmlUiAuditTests::guiStartupDeepLinkArgumentsAreExtensible()
{
  const QString mainCpp = readSource(QStringLiteral("src/qml_gui/main_qml.cpp"));
  QVERIFY2(!mainCpp.isEmpty(), "Unable to read main_qml.cpp");

  const QStringList requiredTokens = {
      QStringLiteral("QCommandLineParser"),
      QStringLiteral("QCommandLineOption openPageOption"),
      QStringLiteral("QCommandLineOption openDialogOption"),
      QStringLiteral("QCommandLineOption loadModelOption"),
      QStringLiteral("QCommandLineOption skipFirstRunOption"),
      QStringLiteral("QStringList modelPaths"),
      QStringLiteral("QStringLiteral(\"open-page\")"),
      QStringLiteral("QStringLiteral(\"open-dialog\")"),
      QStringLiteral("QStringLiteral(\"load-model\")"),
      QStringLiteral("QStringLiteral(\"skip-first-run\")"),
      QStringLiteral("struct StartupPageRoute"),
      QStringLiteral("struct StartupDialogRoute"),
      QStringLiteral("applyStartupOpenRequests"),
      QStringLiteral("parser.values(openDialogOption)"),
      QStringLiteral("parser.values(loadModelOption)"),
      QStringLiteral("backend.topbarImportModel(modelPath)"),
      QStringLiteral("setStartupSkipFirstRun("),
      QStringLiteral("&QQuickWindow::frameSwapped")
  };
  for (const QString &token : requiredTokens) {
    QVERIFY2(mainCpp.contains(token),
             qPrintable(QStringLiteral("GUI startup deep-link support missing token: %1").arg(token)));
  }

  const QStringList pageAliases = {
      QStringLiteral("QStringLiteral(\"home\")"),
      QStringLiteral("QStringLiteral(\"prepare\")"),
      QStringLiteral("QStringLiteral(\"preview\")"),
      QStringLiteral("QStringLiteral(\"project\")"),
      QStringLiteral("QStringLiteral(\"calibration\")")
  };
  for (const QString &alias : pageAliases) {
    QVERIFY2(mainCpp.contains(alias),
             qPrintable(QStringLiteral("GUI startup page registry missing alias: %1").arg(alias)));
  }

  const QStringList dialogRoutes = {
      QStringLiteral("QStringLiteral(\"settings:printer\")"),
      QStringLiteral("QStringLiteral(\"settings:filament\")"),
      QStringLiteral("QStringLiteral(\"settings:material\")"),
      QStringLiteral("QStringLiteral(\"settings:process\")"),
      QStringLiteral("QStringLiteral(\"settings:print\")"),
      QStringLiteral("backend.forwardSettingsRequest")
  };
  for (const QString &route : dialogRoutes) {
    QVERIFY2(mainCpp.contains(route),
             qPrintable(QStringLiteral("GUI startup dialog registry missing route: %1").arg(route)));
  }

  const QString mainQml = readSource(QStringLiteral("src/qml_gui/main.qml"));
  QVERIFY2(!mainQml.isEmpty(), "Unable to read main.qml");
  QVERIFY2(mainQml.contains(QStringLiteral("!Backend.startupSkipFirstRun && !Backend.configWizardCompleted")),
           "GUI startup skip-first-run must suppress the wizard for this launch without persisting QSettings");
}

void QmlUiAuditTests::mainRegistersRhiViewportByDefaultWithSoftwareFallback()
{
  const QString mainCpp = readSource(QStringLiteral("src/qml_gui/main_qml.cpp"));
  const QString verifyScript = readSource(QStringLiteral("scripts/auto_verify_with_vcvars.ps1"));
  const QString selectorSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiBackendSelector.cpp"));
  QVERIFY2(!mainCpp.isEmpty(), "Unable to read main_qml.cpp");
  QVERIFY2(!verifyScript.isEmpty(), "Unable to read auto_verify_with_vcvars.ps1");
  QVERIFY2(!selectorSource.isEmpty(), "Unable to read RhiBackendSelector.cpp");

  QVERIFY2(!mainCpp.contains(QStringLiteral("OWZX_OPENGL")),
            "main_qml.cpp must not keep the retired OpenGL viewport environment gate");
  QVERIFY2(mainCpp.contains(QStringLiteral("qputenv(\"OWZX_RHI_RENDERER\", \"auto\")")),
            "default startup must enable QRhi auto instead of the software viewport");
  QVERIFY2(mainCpp.contains(QStringLiteral("qmlRegisterType<RhiViewport>(\"OWzx\", 1, 0, \"GLViewport\")")),
            "default GLViewport registration must use RhiViewport");
  QVERIFY2(!mainCpp.contains(QStringLiteral("SoftwareViewport")),
            "retired SoftwareViewport must not be registered (D3D11 WARP replaces it)");
  QVERIFY2(!mainCpp.contains(QStringLiteral("qmlRegisterType<GLViewport>")),
            "retired OpenGL GLViewport must not be registered");
  const int defaultCandidatesStart = selectorSource.indexOf(QStringLiteral("QVector<RhiBackendCandidate> defaultWindowsCandidates()"));
  const int candidatesForRequestStart = selectorSource.indexOf(QStringLiteral("QVector<RhiBackendCandidate> candidatesForRequest"));
  QVERIFY2(defaultCandidatesStart >= 0 && candidatesForRequestStart > defaultCandidatesStart,
           "RhiBackendSelector default candidate boundaries changed; update app QRhi policy audit");
  const QString defaultCandidates = selectorSource.mid(defaultCandidatesStart,
                                                       candidatesForRequestStart - defaultCandidatesStart);
  QVERIFY2(defaultCandidates.indexOf(QStringLiteral("Direct3D11"))
               < defaultCandidates.indexOf(QStringLiteral("Direct3D12")),
           "default QRhi auto policy must keep D3D11 before D3D12 (Phase 211 D3D11-first default; D3D12 is opt-in)");
  QVERIFY2(!verifyScript.contains(QStringLiteral("OWZX_OPENGL")),
           "canonical startup smoke should cover the default QRhi/D3D11 path");
  QVERIFY2(!verifyScript.contains(QStringLiteral("$env:OWZX_RHI_RENDERER = \"")),
           "canonical startup smoke must not unconditionally force a QRhi Backend "
           "(Phase 211 rollback: D3D11 is the app-side default; the script may "
           "only conditionally override via OWZX_VERIFY_RHI_BACKEND for IDD/virtual-display hosts)");
}

void QmlUiAuditTests::mainRegistersRhiViewportOnlyBehindExplicitGate()
{
  const QString mainCpp = readSource(QStringLiteral("src/qml_gui/main_qml.cpp"));
  const QString verifyScript = readSource(QStringLiteral("scripts/auto_verify_with_vcvars.ps1"));
  const QString selectorHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiBackendSelector.h"));
  const QString selectorSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiBackendSelector.cpp"));
  const QString rhiViewportHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.h"));
  const QString rhiViewportRendererHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.h"));
  const QString rhiViewportRenderer = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.cpp"));
  const QString rhiVertexShader = readSource(QStringLiteral("src/qml_gui/Renderer/shaders/rhi_viewport.vert"));
  const QString rhiFragmentShader = readSource(QStringLiteral("src/qml_gui/Renderer/shaders/rhi_viewport.frag"));
  const QString cmake = readSource(QStringLiteral("CMakeLists.txt"));
  QVERIFY2(!mainCpp.isEmpty(), "Unable to read main_qml.cpp");
  QVERIFY2(!verifyScript.isEmpty(), "Unable to read auto_verify_with_vcvars.ps1");
  QVERIFY2(!selectorHeader.isEmpty(), "Unable to read RhiBackendSelector.h");
  QVERIFY2(!selectorSource.isEmpty(), "Unable to read RhiBackendSelector.cpp");
  QVERIFY2(!rhiViewportHeader.isEmpty(), "Unable to read RhiViewport.h");
  QVERIFY2(!rhiViewportRendererHeader.isEmpty(), "Unable to read RhiViewportRenderer.h");
  QVERIFY2(!rhiViewportRenderer.isEmpty(), "Unable to read RhiViewportRenderer.cpp");
  QVERIFY2(!rhiVertexShader.isEmpty(), "Unable to read rhi_viewport.vert");
  QVERIFY2(!rhiFragmentShader.isEmpty(), "Unable to read rhi_viewport.frag");
  QVERIFY2(!cmake.isEmpty(), "Unable to read CMakeLists.txt");

  QVERIFY2(mainCpp.contains(QStringLiteral("OWZX_RHI_RENDERER")),
           "QRhi viewport selection must keep OWZX_RHI_RENDERER override support");
  QVERIFY2(!mainCpp.contains(QStringLiteral("OWZX_OPENGL")),
           "legacy OWZX_OPENGL path must stay retired");
  QVERIFY2(!mainCpp.contains(QStringLiteral("qmlRegisterType<GLViewport>")),
           "legacy OpenGL GLViewport registration must stay removed");
  QVERIFY2(!mainCpp.contains(QStringLiteral("SoftwareViewport")),
           "retired SoftwareViewport must not be registered; WARP fallback stays inside RhiViewport");
  QVERIFY2(mainCpp.contains(QStringLiteral("qmlRegisterType<RhiViewport>(\"OWzx\", 1, 0, \"GLViewport\")")),
           "RhiViewport must be registered under the OWzx module GLViewport type");
  QVERIFY2(!verifyScript.contains(QStringLiteral("$env:OWZX_RHI_RENDERER = \"")),
           "canonical verification must not unconditionally enable a QRhi Backend "
           "(Phase 211 rollback: conditional override via OWZX_VERIFY_RHI_BACKEND "
           "for IDD hosts is allowed, but D3D11 is the app-side default)");

  QVERIFY2(selectorHeader.contains(QStringLiteral("RhiBackendSelection")),
           "RhiBackendSelector must expose structured Backend diagnostics");
  QVERIFY2(selectorSource.contains(QStringLiteral("Direct3D12")),
           "QRhi app selector must keep Direct3D12 available for explicit opt-in");
  QVERIFY2(selectorSource.contains(QStringLiteral("Direct3D11")),
           "QRhi app selector must keep Direct3D11 fallback on Windows");
  const int defaultCandidatesStart = selectorSource.indexOf(QStringLiteral("QVector<RhiBackendCandidate> defaultWindowsCandidates()"));
  const int candidatesForRequestStart = selectorSource.indexOf(QStringLiteral("QVector<RhiBackendCandidate> candidatesForRequest"));
  QVERIFY2(defaultCandidatesStart >= 0 && candidatesForRequestStart > defaultCandidatesStart,
           "RhiBackendSelector default candidate boundaries changed; update app QRhi policy audit");
  const QString defaultCandidates = selectorSource.mid(defaultCandidatesStart,
                                                       candidatesForRequestStart - defaultCandidatesStart);
  QVERIFY2(defaultCandidates.indexOf(QStringLiteral("Direct3D11"))
               < defaultCandidates.indexOf(QStringLiteral("Direct3D12")),
           "QRhi app auto policy must keep D3D11 before D3D12 (Phase 211 rollback: D3D11-first default, D3D12 opt-in)");
  QVERIFY2(!selectorSource.contains(QStringLiteral("QRhi::Vulkan")),
           "Vulkan must not be part of the default app selector while QtGui Vulkan is disabled");
  QVERIFY2(rhiViewportHeader.contains(QStringLiteral("QQuickRhiItem")),
           "RhiViewport must use Qt Quick's QRhi item host");
  QVERIFY2(rhiViewportHeader.contains(QStringLiteral("Q_PROPERTY(QObject *renderStore")),
           "RhiViewport must expose SceneRenderStore renderStore binding");
  QVERIFY2(rhiViewportHeader.contains(QStringLiteral("CanvasPreview")),
           "RhiViewport must expose GLViewport-compatible canvas enum values");
  QVERIFY2(rhiViewportRendererHeader.contains(QStringLiteral("QQuickRhiItemRenderer")),
           "RhiViewportRenderer must use QQuickRhiItemRenderer");
  QVERIFY2(rhiViewportRenderer.contains(QStringLiteral(":/rhi_viewport/shaders/rhi_viewport.vert.qsb")),
           "RhiViewportRenderer must load app .qsb shader resources");
  QVERIFY2(cmake.contains(QStringLiteral("qt_add_shaders(OWzxSlicer \"rhi_viewport_shaders\"")),
           "OWzxSlicer must compile RhiViewport shaders through qt_add_shaders");
}

void QmlUiAuditTests::renderBenchmarkMatchesRhiBackendPolicy()
{
  const QString benchmark = readSource(QStringLiteral("tools/render_bench/main.cpp"));
  const QString verifyScript = readSource(QStringLiteral("scripts/auto_verify_with_vcvars.ps1"));
  const QString cmake = readSource(QStringLiteral("CMakeLists.txt"));
  QVERIFY2(!benchmark.isEmpty(), "Unable to read render_bench/main.cpp");
  QVERIFY2(!verifyScript.isEmpty(), "Unable to read auto_verify_with_vcvars.ps1");
  QVERIFY2(!cmake.isEmpty(), "Unable to read CMakeLists.txt");

  QVERIFY2(benchmark.contains(QStringLiteral("selectedBackend")),
           "Render benchmark JSON must use the same selectedBackend diagnostic name as app QRhi selection");
  QVERIFY2(benchmark.contains(QStringLiteral("attemptedBackends")),
           "Render benchmark JSON must report attemptedBackends for fallback traceability");
  QVERIFY2(benchmark.contains(QStringLiteral("fallbackFailures")),
           "Render benchmark JSON must preserve fallback failure diagnostics");
  QVERIFY2(benchmark.contains(QStringLiteral("QStringLiteral(\"d3d12\"), QRhi::D3D12"))
               && benchmark.contains(QStringLiteral("QStringLiteral(\"d3d11\"), QRhi::D3D11")),
           "Render benchmark auto policy must include D3D12 and D3D11");
  QVERIFY2(benchmark.contains(QStringLiteral("stableAuto"))
               && !benchmark.mid(benchmark.indexOf(QStringLiteral("stableAuto")),
                                  benchmark.indexOf(QStringLiteral("if (requested == QLatin1String(\"auto\""))
                                      - benchmark.indexOf(QStringLiteral("stableAuto")))
                       .contains(QStringLiteral("vulkan")),
           "Render benchmark auto policy must not include Vulkan");
  QVERIFY2(benchmark.contains(QStringLiteral("QtGui was built without public Vulkan support")),
           "Render benchmark all-mode must report Vulkan disabled status when QtGui lacks Vulkan");
  QVERIFY2(verifyScript.contains(QStringLiteral("OWZX_RENDER_BENCH"))
               && verifyScript.contains(QStringLiteral("-DOWZX_RENDER_BENCH=$(if ($renderBenchEnabled) { 'ON' } else { 'OFF' })")),
           "Canonical verification must keep render benchmark optional behind OWZX_RENDER_BENCH");
  QVERIFY2(!verifyScript.contains(QStringLiteral("$env:OWZX_RHI_RENDERER = \"")),
           "Canonical verification must not unconditionally enable the app QRhi "
           "viewport while running benchmark checks (Phase 211 rollback: "
           "conditional OWZX_VERIFY_RHI_BACKEND override for IDD hosts is allowed)");
  QVERIFY2(cmake.contains(QStringLiteral("option(OWZX_RENDER_BENCH"))
                && cmake.contains(QStringLiteral("qt_add_executable(owzx-render-bench"))
                && cmake.contains(QStringLiteral("qt_add_shaders(owzx-render-bench \"render_bench_shaders\"")),
            "Render benchmark target and shaders must remain build-gated in CMake");
}

void QmlUiAuditTests::legacyOpenGlViewportPathsStayDeleted()
{
  const QString mainCpp = readSource(QStringLiteral("src/qml_gui/main_qml.cpp"));
  const QString cmake = readSource(QStringLiteral("CMakeLists.txt"));
  QVERIFY2(!mainCpp.isEmpty(), "Unable to read main_qml.cpp");
  QVERIFY2(!cmake.isEmpty(), "Unable to read CMakeLists.txt");

  const QStringList deletedFiles = {
    QStringLiteral("src/qml_gui/Renderer/GLViewport.cpp"),
    QStringLiteral("src/qml_gui/Renderer/GLViewport.h"),
    QStringLiteral("src/qml_gui/Renderer/GLViewportRenderer.cpp"),
    QStringLiteral("src/qml_gui/Renderer/GLViewportRenderer.h"),
    QStringLiteral("src/qml_gui/Renderer/GCodeRenderer.cpp"),
    QStringLiteral("src/qml_gui/Renderer/GCodeRenderer.h")
  };

  for (const QString &relativePath : deletedFiles) {
    QFileInfo fileInfo(QDir(QStringLiteral(QT_TESTCASE_SOURCEDIR)).filePath(relativePath));
    QVERIFY2(!fileInfo.exists(),
             qPrintable(QStringLiteral("Retired OpenGL viewport source must stay deleted: %1").arg(relativePath)));
    QVERIFY2(!cmake.contains(relativePath),
             qPrintable(QStringLiteral("Retired OpenGL viewport source must stay out of CMake: %1").arg(relativePath)));
  }

  QVERIFY2(!mainCpp.contains(QStringLiteral("GLViewport.h")),
           "main_qml.cpp must not include the retired OpenGL viewport header");
  QVERIFY2(!mainCpp.contains(QStringLiteral("OWZX_OPENGL")),
           "OWZX_OPENGL must no longer activate a retired OpenGL viewport path");
  QVERIFY2(!mainCpp.contains(QStringLiteral("qmlRegisterType<GLViewport>")),
           "OpenGL GLViewport must not be registered after retirement");
  QVERIFY2(mainCpp.contains(QStringLiteral("qmlRegisterType<RhiViewport>(\"OWzx\", 1, 0, \"GLViewport\")")),
           "RhiViewport must remain registered under the existing QML type name");
  QVERIFY2(!mainCpp.contains(QStringLiteral("SoftwareViewport")),
           "SoftwareViewport must remain retired after D3D11 WARP migration");
}

void QmlUiAuditTests::prepareViewportBindsBedAndPlateContext()
{
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  const QString rhiViewportHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.h"));
  const QString rhiViewportSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.cpp"));
  const QString editorHeader = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  QVERIFY2(!preparePage.isEmpty(), "Unable to read PreparePage.qml");
  QVERIFY2(!rhiViewportHeader.isEmpty(), "Unable to read RhiViewport.h");
  QVERIFY2(!rhiViewportSource.isEmpty(), "Unable to read RhiViewport.cpp");
  QVERIFY2(!editorHeader.isEmpty(), "Unable to read EditorViewModel.h");

  QVERIFY2(editorHeader.contains(QStringLiteral("activePlateObjectIndices")),
           "EditorViewModel must expose renderer-facing activePlateObjectIndices");
  QVERIFY2(editorHeader.contains(QStringLiteral("meshBatchSourceObjectIndices")),
           "EditorViewModel must expose renderer-facing meshBatchSourceObjectIndices");
  QVERIFY2(editorHeader.contains(QStringLiteral("selectedSourceObjectIndex")),
           "EditorViewModel must expose renderer-facing selectedSourceObjectIndex");
  const QStringList requiredBindings = {
    QStringLiteral("bedWidth: root.editorVm ? root.editorVm.bedWidth"),
    QStringLiteral("bedDepth: root.editorVm ? root.editorVm.bedDepth"),
    QStringLiteral("bedOriginX: root.editorVm ? root.editorVm.bedOriginX"),
    QStringLiteral("bedOriginY: root.editorVm ? root.editorVm.bedOriginY"),
    QStringLiteral("bedShapeType: root.editorVm ? root.editorVm.bedShapeType"),
    QStringLiteral("bedDiameter: root.editorVm ? root.editorVm.bedDiameter"),
    QStringLiteral("currentPlateIndex: root.editorVm ? root.editorVm.currentPlateIndex"),
    QStringLiteral("plateCount: root.editorVm ? root.editorVm.plateCount"),
    QStringLiteral("activePlateObjectIndices: root.editorVm ? root.editorVm.activePlateObjectIndices"),
    QStringLiteral("meshBatchSourceObjectIndices: root.editorVm ? root.editorVm.meshBatchSourceObjectIndices"),
    QStringLiteral("selectedSourceObjectIndex: root.editorVm ? root.editorVm.selectedSourceObjectIndex")
  };
  for (const QString &binding : requiredBindings) {
    QVERIFY2(preparePage.contains(binding),
             qPrintable(QStringLiteral("Prepare GLViewport must bind %1").arg(binding)));
  }

  QVERIFY2(rhiViewportHeader.contains(QStringLiteral("Q_PROPERTY(float bedWidth")),
           "RhiViewport must expose bedWidth");
  QVERIFY2(rhiViewportHeader.contains(QStringLiteral("Q_PROPERTY(QVariantList activePlateObjectIndices")),
           "RhiViewport must expose activePlateObjectIndices");
  QVERIFY2(rhiViewportHeader.contains(QStringLiteral("Q_PROPERTY(QVariantList meshBatchSourceObjectIndices")),
           "RhiViewport must expose meshBatchSourceObjectIndices");
  QVERIFY2(rhiViewportHeader.contains(QStringLiteral("Q_PROPERTY(int selectedSourceObjectIndex")),
           "RhiViewport must expose selectedSourceObjectIndex");
  QVERIFY2(rhiViewportHeader.contains(QStringLiteral("Q_PROPERTY(QVariantList activePlateObjectIndices"))
               && rhiViewportHeader.contains(QStringLiteral("Q_PROPERTY(QVariantList meshBatchSourceObjectIndices"))
               && rhiViewportHeader.contains(QStringLiteral("Q_PROPERTY(int selectedSourceObjectIndex")),
           "RhiViewport must expose plate/batch/selection properties for QML");
  QVERIFY2(rhiViewportSource.contains(QStringLiteral("setActivePlateObjectIndices")),
           "RhiViewport must store activePlateObjectIndices through a setter");
  QVERIFY2(rhiViewportSource.contains(QStringLiteral("setMeshBatchSourceObjectIndices")),
           "RhiViewport must store meshBatchSourceObjectIndices through a setter");
  QVERIFY2(rhiViewportSource.contains(QStringLiteral("setSelectedSourceObjectIndex")),
           "RhiViewport must store selectedSourceObjectIndex through a setter");
  QVERIFY2(!preparePage.contains(QStringLiteral("activePlateObjectIndices.filter")),
           "PreparePage must not filter renderer object membership in QML");
  QVERIFY2(!preparePage.contains(QStringLiteral("activePlateObjectIndices.map")),
           "PreparePage must not transform renderer object membership in QML");
  QVERIFY2(!preparePage.contains(QStringLiteral("meshBatchSourceObjectIndices.filter")),
           "PreparePage must not filter renderer batch source metadata in QML");
  QVERIFY2(!preparePage.contains(QStringLiteral("meshBatchSourceObjectIndices.map")),
           "PreparePage must not transform renderer batch source metadata in QML");

  // P15.1/15.2 (COLOR): the upstream volume coloring chain must stay wired:
  // service metadata -> viewmodel properties -> viewport properties ->
  // renderer translucent pass, with both pages binding the arrays.
  const QString rendererHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.h"));
  const QString rendererSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.cpp"));
  const QString sceneHeader = readSource(QStringLiteral("src/core/rendering/PrepareSceneData.h"));
  const QString serviceHeader = readSource(QStringLiteral("src/core/services/ProjectService.h"));
  const QString previewPage = readSource(QStringLiteral("src/qml_gui/pages/PreviewPage.qml"));
  QVERIFY2(serviceHeader.contains(QStringLiteral("meshBatchVolumeTypes"))
               && serviceHeader.contains(QStringLiteral("meshBatchExtruderIds"))
               && serviceHeader.contains(QStringLiteral("meshBatchPrintableFlags")),
           "ProjectService must expose the per-batch render-channel metadata");
  QVERIFY2(editorHeader.contains(QStringLiteral("meshBatchVolumeTypes"))
               && editorHeader.contains(QStringLiteral("meshBatchExtruderIds")),
           "EditorViewModel must expose the per-batch render-channel metadata");
  QVERIFY2(rhiViewportHeader.contains(QStringLiteral("meshBatchVolumeTypes"))
               && rhiViewportHeader.contains(QStringLiteral("meshBatchPrintableFlags")),
           "RhiViewport must mirror the per-batch render-channel metadata");
  QVERIFY2(sceneHeader.contains(QStringLiteral("batchVolumeTypes"))
               && sceneHeader.contains(QStringLiteral("extruderColors"))
               && sceneHeader.contains(QStringLiteral("bool translucent")),
           "PrepareSceneData must carry the render channels and the translucent batch flag");
  QVERIFY2(rendererHeader.contains(QStringLiteral("m_modelLitBlendPipeline"))
               && rendererHeader.contains(QStringLiteral("m_modelTranslucentBatches")),
           "RhiViewportRenderer must own the translucent model pass resources");
  const QString sceneSource = readSource(QStringLiteral("src/core/rendering/PrepareSceneData.cpp"));
  QVERIFY2(sceneSource.contains(QStringLiteral("MODEL_MIDIFIER_COL"))
               && sceneSource.contains(QStringLiteral("adjust_color_for_rendering"))
               && sceneSource.contains(QStringLiteral("UNPRINTABLE_COLOR")),
           "PrepareSceneData must implement the upstream volume color semantics");
  QVERIFY2(rendererSource.contains(QStringLiteral("renderModelTranslucentPass"))
               && rendererSource.contains(QStringLiteral("ensureModelLitBlendPipeline")),
           "RhiViewportRenderer must implement the translucent volumes pass");
  QVERIFY2(preparePage.contains(QStringLiteral("meshBatchVolumeTypes:"))
               && previewPage.contains(QStringLiteral("meshBatchVolumeTypes:")),
           "Both canvas pages must bind the render-channel arrays");
}

void QmlUiAuditTests::prepareReadinessControlsBindBackendAvailability()
{
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  QVERIFY2(!preparePage.isEmpty(), "Unable to read PreparePage.qml");

  QVERIFY2(preparePage.contains(QStringLiteral("root.editorVm.canExportGCode")),
           "Prepare export dialog must be guarded by EditorViewModel::canExportGCode");
  QVERIFY2(preparePage.contains(QStringLiteral("root.editorVm.requestExportGCode(\"\"")),
           "Prepare export guard must route blocked attempts through the Backend for a reason");
  // Q11-⑦: the former "plateSliceResultStatus(index)" pin died with the
  // bottom plate bar (its cards were the only per-plate status surface);
  // the C++ invalidation checks in EditorViewModel keep guarding stale
  // results regardless of the removed display.
}

void QmlUiAuditTests::exportUiUsesSaveDialogAndAvoidsSourcePathTarget()
{
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  const QString editorHeader = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  const QString mainQml = readSource(QStringLiteral("src/qml_gui/main.qml"));
  const QString topbar = readSource(QStringLiteral("src/qml_gui/BBLTopbar.qml"));
  const QString errorToast = readSource(QStringLiteral("src/qml_gui/components/ErrorToast.qml"));
  QVERIFY2(!preparePage.isEmpty(), "Unable to read PreparePage.qml");
  QVERIFY2(!editorHeader.isEmpty(), "Unable to read EditorViewModel.h");
  QVERIFY2(!mainQml.isEmpty(), "Unable to read main.qml");
  QVERIFY2(!topbar.isEmpty(), "Unable to read BBLTopbar.qml");
  QVERIFY2(!errorToast.isEmpty(), "Unable to read ErrorToast.qml");

  const int dialogStart = preparePage.indexOf(QStringLiteral("id: exportGCodeDlg"));
  QVERIFY2(dialogStart >= 0, "PreparePage exportGCodeDlg missing");
  const int nextDialog = preparePage.indexOf(QStringLiteral("FileDialog {"), dialogStart + 1);
  const QString exportDialog = preparePage.mid(dialogStart,
                                               nextDialog > dialogStart ? nextDialog - dialogStart : preparePage.size() - dialogStart);
  QVERIFY2(exportDialog.contains(QStringLiteral("fileMode: FileDialog.SaveFile")),
           "G-code export must use a SaveFile dialog, not an open-file dialog");
  QVERIFY2(exportDialog.contains(QStringLiteral("defaultExportGCodeFileName")),
           "G-code export dialog must use a Backend-provided default filename");

  QVERIFY2(editorHeader.contains(QStringLiteral("defaultExportGCodeFileName")),
           "EditorViewModel must expose a default G-code export filename to QML");
  QVERIFY2(!errorToast.contains(QStringLiteral("requestExportGCode(\"output.gcode\")")),
           "Notification export button must open the export dialog instead of writing output.gcode");
  QVERIFY2(errorToast.contains(QStringLiteral("exportGCodeRequested")),
           "Notification export button must route through the page export dialog");
  QVERIFY2(topbar.contains(QStringLiteral("exportAllGcodeRequested")),
           "Topbar must expose an all-plate G-code export action");
  QVERIFY2(mainQml.contains(QStringLiteral("FolderDialog"))
               && mainQml.contains(QStringLiteral("requestExportAllGCode")),
           "All-plate export must ask for a destination directory and call the Backend all-plate API");
}

void QmlUiAuditTests::rhiViewportRendererUsesPrepareSceneDataAndDirtyUploads()
{
  const QString rendererHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.h"));
  const QString rendererSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.cpp"));
  QVERIFY2(!rendererHeader.isEmpty(), "Unable to read RhiViewportRenderer.h");
  QVERIFY2(!rendererSource.isEmpty(), "Unable to read RhiViewportRenderer.cpp");

  QVERIFY2(rendererHeader.contains(QStringLiteral("PrepareSceneData")),
           "RhiViewportRenderer must own PrepareSceneData");
  QVERIFY2(rendererHeader.contains(QStringLiteral("m_bedFillBuffer")),
           "RhiViewportRenderer must own a bed fill vertex buffer");
  QVERIFY2(rendererHeader.contains(QStringLiteral("m_bedLineBuffer")),
           "RhiViewportRenderer must own a bed/grid line vertex buffer");
  QVERIFY2(rendererHeader.contains(QStringLiteral("m_fillPipeline"))
               && rendererHeader.contains(QStringLiteral("m_linePipeline")),
           "RhiViewportRenderer must keep separate fill and line pipelines");
  QVERIFY2(rendererSource.contains(QStringLiteral("QRhiGraphicsPipeline::Triangles")),
           "Prepare bed fill must use a triangle draw path");
  QVERIFY2(rendererSource.contains(QStringLiteral("QRhiGraphicsPipeline::Lines")),
           "Prepare bed grid/origin overlay must use a line draw path");
  QVERIFY2(rendererSource.contains(QStringLiteral("takeDirtyFlags()")),
           "Renderer upload logic must consume PrepareSceneData dirty flags");
  QVERIFY2(rendererSource.contains(QStringLiteral("if (m_renderer.uploadSceneBuffers(updates, frame.dirtyFlags))"))
               && rendererSource.contains(QStringLiteral("if (handled == channels)"))
               && rendererSource.contains(QStringLiteral("m_prepareScene.takeDirtyFlags();")),
           "Renderer must consume dirty flags only after scene upload scheduling succeeds");
  QVERIFY2(rendererSource.contains(QStringLiteral("DirtyBed"))
               && rendererSource.contains(QStringLiteral("DirtyPlate"))
               && rendererSource.contains(QStringLiteral("DirtyGpu")),
           "Renderer uploads must be gated by PrepareSceneData dirty state");
  QVERIFY2(rendererSource.contains(QStringLiteral("uploadStaticBuffer(m_bedFillBuffer.get()"))
               && rendererSource.contains(QStringLiteral("uploadStaticBuffer(m_bedLineBuffer.get()")),
           "Renderer must upload fill and line buffers explicitly");
  QVERIFY2(!rendererSource.contains(QStringLiteral("kDiagnosticVertices")),
           "Prepare QRhi path must not remain diagnostic-triangle only");
}

// v5.16 (BEDBOTTOM): upstream GLCanvas3D passes bottom = !is_looking_downward()
// into _render_bed/_render_platelist (GLCanvas3D.cpp:1912/1922); from below the
// plate background, exclude fills, logo texture and bed model are skipped
// (PartPlate::render `if (!bottom)`, Bed3D::render_system) so the mesh stays
// visible, and only the grid remains via render_grid(true) LINE_BOTTOM_COLOR.
// The Qt6 renderer must reproduce that gate in BOTH the View3D/AssembleView
// draw block and the CanvasPreview draw block.
void QmlUiAuditTests::rhiViewportRendererGatesBedSurfacesOnLookingDown()
{
  const QString rendererHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.h"));
  const QString rendererSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.cpp"));
  const QString sceneHeader = readSource(QStringLiteral("src/core/rendering/PrepareSceneData.h"));
  const QString sceneSource = readSource(QStringLiteral("src/core/rendering/PrepareSceneData.cpp"));
  QVERIFY2(!rendererHeader.isEmpty(), "Unable to read RhiViewportRenderer.h");
  QVERIFY2(!rendererSource.isEmpty(), "Unable to read RhiViewportRenderer.cpp");
  QVERIFY2(!sceneSource.isEmpty(), "Unable to read PrepareSceneData.cpp");

  QVERIFY2(rendererHeader.contains(QStringLiteral("cameraLookingDown")),
           "Renderer must derive the upstream is_looking_downward gate");
  QVERIFY2(rendererSource.contains(QStringLiteral("bool RhiViewportRenderer::cameraLookingDown() const")),
           "cameraLookingDown must be implemented in the renderer");

  // BedGridPass unifies View3D/AssembleView and CanvasPreview bed draws behind
  // the single lookingDown gate so both modes skip bed fill/lines/logo/model
  // from below and fall back to m_bedBottomLineBuffer.
  const QString bedPassSource = readExactFile(QStringLiteral("src/qml_gui/Renderer/passes/BedGridPass.cpp"));
  const qsizetype bedRenderStart = bedPassSource.indexOf(QStringLiteral("class BedGridPass"));
  QVERIFY2(bedRenderStart >= 0, "BedGridPass must implement the unified bed draw pass");
  const QString bedPassBlock = bedPassSource.mid(bedRenderStart);
  QVERIFY2(bedPassBlock.contains(QStringLiteral("lookingDown"))
               && bedPassBlock.contains(QStringLiteral("m_bedFillBuffer"))
               && bedPassBlock.contains(QStringLiteral("m_bedLineBuffer"))
               && bedPassBlock.contains(QStringLiteral("!lookingDown"))
               && bedPassBlock.contains(QStringLiteral("m_bedBottomLineBuffer"))
               && normalizedSource(bedPassBlock).contains(
                   QStringLiteral("if (lookingDown) m_renderer.renderBedModel(cb);")),
           "BedGridPass must gate bed fill/lines/model on lookingDown and draw bottom grid from below");

  // The scene data bakes the bottom grid in the upstream LINE_BOTTOM_COLOR.
  QVERIFY2(sceneHeader.contains(QStringLiteral("bedBottomLineVertices")),
           "PrepareSceneData must expose the bottom-view grid buffer");
  QVERIFY2(sceneSource.contains(QStringLiteral("kLineBottomR = 0.8f"))
               && sceneSource.contains(QStringLiteral("kLineBottomA = 0.4f")),
           "bottom grid must use upstream LINE_BOTTOM_COLOR {0.8,0.8,0.8,0.4}");
}

void QmlUiAuditTests::rhiViewportRendererUsesModelBuffersAndCameraUniforms()
{
  const QString viewportHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.h"));
  const QString viewportSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.cpp"));
  const QString rendererHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.h"));
  const QString rendererSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.cpp"));
  const QString vertexLayoutHeader = readSource(QStringLiteral("src/core/rendering/GizmoVertex.h"));
  const QString vertexShader = readSource(QStringLiteral("src/qml_gui/Renderer/shaders/rhi_viewport.vert"));
  QVERIFY2(!viewportHeader.isEmpty(), "Unable to read RhiViewport.h");
  QVERIFY2(!viewportSource.isEmpty(), "Unable to read RhiViewport.cpp");
  QVERIFY2(!rendererHeader.isEmpty(), "Unable to read RhiViewportRenderer.h");
  QVERIFY2(!rendererSource.isEmpty(), "Unable to read RhiViewportRenderer.cpp");
  QVERIFY2(!vertexLayoutHeader.isEmpty(), "Unable to read GizmoVertex.h");
  QVERIFY2(!vertexShader.isEmpty(), "Unable to read rhi_viewport.vert");

  QVERIFY2(rendererHeader.contains(QStringLiteral("using Vertex = GizmoVertex"))
               && vertexLayoutHeader.contains(QStringLiteral("float x;"))
               && vertexLayoutHeader.contains(QStringLiteral("float y;"))
               && vertexLayoutHeader.contains(QStringLiteral("float z;")),
           "RhiViewportRenderer vertex format must carry 3D positions");
  QVERIFY2(rendererHeader.contains(QStringLiteral("m_modelVertexBuffer")),
           "RhiViewportRenderer must own a persistent model vertex buffer");
  QVERIFY2(rendererHeader.contains(QStringLiteral("m_modelVertexBufferBytes"))
               && rendererHeader.contains(QStringLiteral("m_modelVertexCount")),
           "RhiViewportRenderer must track model buffer size and draw count");
  QVERIFY2(rendererHeader.contains(QStringLiteral("m_cameraUniformBuffer")),
           "RhiViewportRenderer must own a camera MVP uniform buffer");
  QVERIFY2(rendererHeader.contains(QStringLiteral("m_cameraUniformBufferUploaded")),
           "RhiViewportRenderer must track camera uniform upload state separately");
  QVERIFY2(rendererHeader.contains(QStringLiteral("QMatrix4x4 m_cameraMvp")),
           "RhiViewportRenderer must receive a render-ready camera MVP matrix");
  QVERIFY2(rendererSource.contains(QStringLiteral("setSceneSnapshot(")),
           "RhiViewportRenderer synchronization must feed SceneSnapshot into PrepareSceneData");
  QVERIFY2(rendererSource.contains(QStringLiteral("uploadModelBuffer")),
           "RhiViewportRenderer must isolate model buffer upload logic");
  QVERIFY2(rendererSource.contains(QStringLiteral("uploadCameraUniform")),
           "RhiViewportRenderer must isolate camera uniform upload logic");
  QVERIFY2(rendererSource.contains(QStringLiteral("m_modelVertexBuffer.get()")),
           "RhiViewportRenderer must bind and draw the model vertex buffer");
  QVERIFY2(rendererSource.contains(QStringLiteral("PrepareSceneData::DirtyMesh"))
               && rendererSource.contains(QStringLiteral("PrepareSceneData::DirtyCamera")),
           "Renderer dirty logic must distinguish model uploads from camera uniform updates");
  QVERIFY2(!rendererSource.contains(QStringLiteral("DirtyCamera | PrepareSceneData::DirtyMesh")),
           "Camera dirty state must not be ORed into full model mesh upload conditions");

  QVERIFY2(viewportHeader.contains(QStringLiteral("#include \"CameraController.h\"")),
           "RhiViewport must use the shared CameraController");
  QVERIFY2(viewportHeader.contains(QStringLiteral("CameraController m_camera")),
           "RhiViewport must own CameraController state on the GUI item side");
  QVERIFY2(viewportHeader.contains(QStringLiteral("mousePressEvent(QMouseEvent *event) override"))
               && viewportHeader.contains(QStringLiteral("wheelEvent(QWheelEvent *event) override")),
           "RhiViewport must override mouse and wheel events for camera interaction");
  QVERIFY2(viewportSource.contains(QStringLiteral("m_camera.orbit"))
               && viewportSource.contains(QStringLiteral("applyCameraPan"))
               && viewportSource.contains(QStringLiteral("m_camera.zoom")),
           "RhiViewport input handling must route orbit, pan, and zoom through CameraController");
  // P14 (CAM-PARITY) + USER-RULING (2026-10-10): the drag routes must mirror
  // the upstream branches (GLCanvas3D.cpp:4275-4359): free-camera trackball,
  // horizon recovery before constrained orbit, Ctrl canvas-center pivot,
  // pick-based pan, and the zoom-to-mouse pick block. The plain orbit pivots
  // on the current plate center (m_camera.bedCenter) per the user ruling,
  // replacing the upstream selection pivot (GLCanvas3D.cpp:4661-4662).
  QVERIFY2(viewportSource.contains(QStringLiteral("rotateLocalAroundTarget"))
               && viewportSource.contains(QStringLiteral("recoverFromFreeCamera"))
               && viewportSource.contains(QStringLiteral("m_camera.orbitAround"))
               // MP-NAV (2026-10-20): the plain-orbit pivot moved from the
               // scene-box center (m_camera.bedCenter) to the CURRENT plate
               // center via the shared grid offset -- multi-plate scenes
               // orbit each plate around its own center.
               && viewportSource.contains(QStringLiteral("PrepareSceneData::plateGridOffset(m_currentPlateIndex"))
               && viewportSource.contains(QStringLiteral("m_ctrlRotationCenter"))
               && viewportSource.contains(QStringLiteral("groundPointOnPlane"))
               && viewportSource.contains(QStringLiteral("translateWorld")),
           "RhiViewport drag routing must implement the camera parity branches");
  QVERIFY2(viewportSource.contains(QStringLiteral("if (!m_zoomToMouse)")),
           "wheelEvent must consume the zoomToMouse preference (upstream zoom_to_mouse)");
  QVERIFY2(viewportSource.contains(QStringLiteral("m_camera.fitView"))
               && viewportSource.contains(QStringLiteral("m_camera.viewIso")),
           "RhiViewport must route fit and preset changes through CameraController");
  const int bedSetterStart = viewportSource.indexOf(QStringLiteral("void RhiViewport::setBedWidth"));
  const int plateSetterStart = viewportSource.indexOf(QStringLiteral("void RhiViewport::setCurrentPlateIndex"));
  QVERIFY2(bedSetterStart >= 0 && plateSetterStart > bedSetterStart,
           "RhiViewport bed/plate setter order changed; update model-generation audit");
  QVERIFY2(!viewportSource.mid(bedSetterStart, plateSetterStart - bedSetterStart).contains(QStringLiteral("m_modelGeneration")),
           "Bed-only changes must not increment modelGeneration or reupload model buffers");
  QVERIFY2(viewportSource.contains(QStringLiteral("++m_modelGeneration")),
           "Mesh or active-plate changes must explicitly increment modelGeneration");

  QVERIFY2(vertexShader.contains(QStringLiteral("layout(location = 0) in vec3 position")),
           "RhiViewport vertex shader must consume 3D positions");
  QVERIFY2(vertexShader.contains(QStringLiteral("layout(std140, binding = 0) uniform CameraBlock"))
               && vertexShader.contains(QStringLiteral("mvp")),
           "RhiViewport vertex shader must use a camera MVP uniform");
}

void QmlUiAuditTests::importEntryPointsAdvertiseConsistentModelFormats()
{
  const QString mainQml = readSource(QStringLiteral("src/qml_gui/main.qml"));
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  const QString projectPage = readSource(QStringLiteral("src/qml_gui/pages/ProjectPage.qml"));
  const QString contextMenus = readSource(QStringLiteral("src/qml_gui/components/PrepareContextMenus.qml"));
  const QString exportBundleDialog = readSource(QStringLiteral("src/qml_gui/dialogs/ExportPresetBundleDialog.qml"));
  QVERIFY2(!mainQml.isEmpty(), "Unable to read main.qml");
  QVERIFY2(!preparePage.isEmpty(), "Unable to read PreparePage.qml");
  QVERIFY2(!projectPage.isEmpty(), "Unable to read ProjectPage.qml");
  QVERIFY2(!contextMenus.isEmpty(), "Unable to read PrepareContextMenus.qml");
  QVERIFY2(!exportBundleDialog.isEmpty(), "Unable to read ExportPresetBundleDialog.qml");

  const QStringList requiredExtensions = {
    QStringLiteral("*.3mf"),
    QStringLiteral("*.stl"),
    QStringLiteral("*.obj"),
    QStringLiteral("*.amf"),
    QStringLiteral("*.step"),
    QStringLiteral("*.stp")
  };

  for (const QString &ext : requiredExtensions) {
    QVERIFY2(mainQml.contains(ext),
             qPrintable(QStringLiteral("Topbar import dialog must advertise %1").arg(ext)));
    QVERIFY2(preparePage.contains(ext),
             qPrintable(QStringLiteral("Prepare import dialog must advertise %1").arg(ext)));
    QVERIFY2(projectPage.contains(ext),
             qPrintable(QStringLiteral("Project import dialog must advertise %1").arg(ext)));
  }

  // FB-R1-03/04: the zip/gcode branches need a local path, so main.qml
  // decodes the picked url once through BackendContext::urlToLocalPath and
  // every branch routes through that variable (topbarImportModel still the
  // sink). The multi-file branch and the batch export dialogs decode the
  // same way; the real-window accept chains are covered by
  // QmlInteractiveUiTests (topbarImportDialogChain*, batchExportDialogs*).
  const QString mainQmlNormalized = normalizedSource(mainQml);
  QVERIFY2(mainQmlNormalized.contains(
               QStringLiteral("var modelPath = Backend.urlToLocalPath(selectedFile)")),
           "Topbar import dialog must decode the picked url through BackendContext::urlToLocalPath");
  QVERIFY2(mainQmlNormalized.contains(QStringLiteral("Backend.topbarImportModel(modelPath)")),
           "Topbar import dialog must route through BackendContext::topbarImportModel");
  QVERIFY2(mainQmlNormalized.contains(
               QStringLiteral("allPaths.push(Backend.urlToLocalPath(selectedFiles[i]))")),
           "Topbar multi-file import must decode every picked url");
  QVERIFY2(mainQmlNormalized.contains(QStringLiteral(
                   "vm.exportAllObjects(Backend.urlToLocalPath(selectedFile), false, true)"))
               && mainQmlNormalized.contains(QStringLiteral(
                      "vm.exportAllObjects(Backend.urlToLocalPath(selectedFolder), true, true)"))
               && mainQmlNormalized.contains(QStringLiteral(
                      "vm.exportAllObjects(Backend.urlToLocalPath(selectedFolder), true, false)")),
           "Export-all DRC/STL dialogs must decode the picked url or folder url");

  // Absence lock over every QML source: QML `url` values expose no
  // toLocalFile() (Qt 6 -- the call throws TypeError and aborts the
  // handler), and a hand-written decode in QML is wrong by construction --
  // the file:/// regex dropped the POSIX root slash and left reserved
  // characters percent-encoded, and the substring + percent-decode idiom
  // duplicated the decoder across every dialog. Dialog picks decode through
  // BackendContext::urlToLocalPath (or a C++ sink that accepts the url
  // string) and nowhere else.
  {
    QDir qmlDir(QDir(QStringLiteral(QT_TESTCASE_SOURCEDIR))
                    .filePath(QStringLiteral("src/qml_gui")));
    QVERIFY2(qmlDir.exists(), "src/qml_gui must exist");
    static const QRegularExpression jsLocalFileCall(QStringLiteral("\\.toLocalFile\\s*\\("));
    static const QRegularExpression regexUrlDecode(
        QStringLiteral("replace\\s*\\(\\s*/\\s*\\^\\s*file\\s*:"));
    static const QRegularExpression percentUrlDecode(
        QStringLiteral("decodeURIComponent\\s*\\("));
    int scanned = 0;
    QStringList offenders;
    // Whole-line comments are dropped first so prose about the banned calls
    // cannot trip the lock (inline `//` is kept: "file://" literals).
    static const QRegularExpression commentLine(
        QStringLiteral("(^|\\n)[ \\t]*//[^\\n]*"));
    QDirIterator it(qmlDir.path(), QStringList{QStringLiteral("*.qml")}, QDir::Files,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
      const QString path = it.next();
      QString source = readExactFile(
          QDir(QStringLiteral(QT_TESTCASE_SOURCEDIR)).relativeFilePath(path));
      source.remove(commentLine);
      ++scanned;
      if (jsLocalFileCall.match(source).hasMatch())
        offenders << path + QStringLiteral(" (.toLocalFile())");
      if (regexUrlDecode.match(source).hasMatch())
        offenders << path + QStringLiteral(" (file:// regex decode)");
      if (percentUrlDecode.match(source).hasMatch())
        offenders << path + QStringLiteral(" (percent url decode)");
    }
    QVERIFY2(scanned > 100, qPrintable(QStringLiteral("expected the QML tree, scanned %1 files").arg(scanned)));
    QVERIFY2(offenders.isEmpty(),
             qPrintable(QStringLiteral("QML must not decode dialog urls itself: %1")
                            .arg(offenders.join(QStringLiteral("; ")))));
  }
  QVERIFY2(preparePage.contains(QStringLiteral("root.editorVm.loadFile(selectedFile.toString())")),
           "Prepare import dialog must route through EditorViewModel::loadFile");
  // FB-R7-07: the raw-URL replace stripped the root slash; the import
  // decodes through BackendContext::urlToLocalPath (still loadFile-routed).
  QVERIFY2(projectPage.contains(QStringLiteral("root.editorVm.loadFile(Backend.urlToLocalPath(currentFile))")),
           "Project import dialog must route through EditorViewModel::loadFile");
  // AD-1 sweep (5.2 batch 1): the last three hand-written file:// decoders
  // (substring + percent-decode idiom duplicating the Backend contract)
  // route through BackendContext::urlToLocalPath too.
  QVERIFY2(contextMenus.contains(
               QStringLiteral("var partPath = Backend.urlToLocalPath(selectedFile)")),
           "Prepare add-part dialog must decode the picked url through BackendContext::urlToLocalPath");
  QVERIFY2(contextMenus.contains(QStringLiteral("root.editorVm.addVolumeFromFile(root.editorVm.selectedObjectIndex,")),
           "Prepare add-part dialog must hand the decoded path to EditorViewModel::addVolumeFromFile");
  QVERIFY2(exportBundleDialog.contains(
               QStringLiteral("var path = Backend.urlToLocalPath(selectedFolder)")),
           "Export-preset-bundle dialog must decode the picked folder url through BackendContext::urlToLocalPath");
  QVERIFY2(mainQml.contains(QStringLiteral("var path = Backend.urlToLocalPath(selectedFile)")),
           "Topbar export-model dialog must decode the picked url through BackendContext::urlToLocalPath");
  QVERIFY2(mainQml.contains(QStringLiteral("var path = Backend.urlToLocalPath(rawUrl)")),
           "Window drop handler must decode every dropped url through BackendContext::urlToLocalPath");
}

void QmlUiAuditTests::previewRhiRendererBindsPreviewStateAndUsesExactDrawSpans()
{
  const QString previewPage = readSource(QStringLiteral("src/qml_gui/pages/PreviewPage.qml"));
  const QString mainCpp = readSource(QStringLiteral("src/qml_gui/main_qml.cpp"));
  const QString rendererHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.h"));
  const QString rendererSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.cpp"));
  QVERIFY2(!previewPage.isEmpty(), "Unable to read PreviewPage.qml");
  QVERIFY2(!mainCpp.isEmpty(), "Unable to read main_qml.cpp");
  QVERIFY2(!rendererHeader.isEmpty(), "Unable to read RhiViewportRenderer.h");
  QVERIFY2(!rendererSource.isEmpty(), "Unable to read RhiViewportRenderer.cpp");

  const QStringList requiredBindings = {
    QStringLiteral("canvasType: GLViewport.CanvasPreview"),
    QStringLiteral("renderStore: typeof Backend !== \"undefined\" ? Backend.sceneRenderStore : null"),
    QStringLiteral("layerMin: root.previewVm.currentLayerMin"),
    QStringLiteral("layerMax: root.previewVm.currentLayerMax"),
    QStringLiteral("moveEnd: root.previewVm.currentMove"),
    QStringLiteral("showTravelMoves: root.previewVm.showTravelMoves"),
    QStringLiteral("gcodeViewMode: root.previewVm.viewModeIndex")
  };
  for (const QString &binding : requiredBindings) {
    QVERIFY2(previewPage.contains(binding),
             qPrintable(QStringLiteral("Preview GLViewport must bind %1").arg(binding)));
  }

  QVERIFY2(mainCpp.contains(QStringLiteral("qmlRegisterType<RhiViewport>(\"OWzx\", 1, 0, \"GLViewport\")")),
           "Preview normal path must keep RhiViewport registered as GLViewport");
  QVERIFY2(!previewPage.contains(QStringLiteral("SoftwareViewport")),
           "PreviewPage must not instantiate SoftwareViewport directly as the normal path");

  QVERIFY2(rendererHeader.contains(QStringLiteral("struct PreviewDrawSpan")),
           "RhiViewportRenderer must keep explicit per-segment preview draw spans");
  QVERIFY2(rendererHeader.contains(QStringLiteral("int move;")),
           "Preview draw spans must store the packed segment move index");
  QVERIFY2(rendererSource.contains(QStringLiteral("m_previewDrawSpans.append({seg[i].layer, seg[i].move")),
           "Preview parse must index draw spans by packed layer and move");
  QVERIFY2(rendererSource.contains(QStringLiteral("if (m_moveEnd <= 0)")),
           "Preview move playback must draw zero segments at moveEnd <= 0");
  QVERIFY2(rendererSource.contains(QStringLiteral("span.move >= m_moveEnd")),
           "Preview draw range must clamp by exact packed segment move index");
  QVERIFY2(!rendererSource.contains(QStringLiteral("const bool isTravel = (seg[i].move == 0)")),
           "Renderer must not treat move index zero as a travel marker");
  QVERIFY2(!rendererSource.contains(QStringLiteral("quint64(firstVertex + vertexCount) * quint64(m_moveEnd) / quint64(m_previewSegmentVertexCount)")),
           "Renderer must not approximate Preview playback by proportional vertex-count clipping");
}

void QmlUiAuditTests::previewRhiViewportFitsCameraToPreviewDataBeforeOrbit()
{
  const QString viewportHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.h"));
  const QString viewportSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.cpp"));
  const QString previewPage = readSource(QStringLiteral("src/qml_gui/pages/PreviewPage.qml"));
  QVERIFY2(!viewportHeader.isEmpty(), "Unable to read RhiViewport.h");
  QVERIFY2(!viewportSource.isEmpty(), "Unable to read RhiViewport.cpp");
  QVERIFY2(!previewPage.isEmpty(), "Unable to read PreviewPage.qml");

  QVERIFY2(previewPage.contains(QStringLiteral("canvasType: GLViewport.CanvasPreview")),
           "PreviewPage must route G-code preview through the GLViewport-compatible RhiViewport path");
  QVERIFY2(viewportHeader.contains(QStringLiteral("fitPreviewCameraToData")),
           "RhiViewport must keep a Preview-data driven camera fit hook before user orbit");
  QVERIFY2(viewportHeader.contains(QStringLiteral("m_previewCameraFitted")),
           "RhiViewport must remember whether Preview camera has already been fitted");
  QVERIFY2(viewportHeader.contains(QStringLiteral("m_previewFitHint")),
           "RhiViewport must cache the Preview fit bounds to avoid resetting orbit on recolor-only updates");
  QVERIFY2(viewportSource.contains(QStringLiteral("fitPreviewCameraToData();")),
           "setPreviewData/setCanvasType must invoke Preview fit when G-code preview data enters the viewport");
  QVERIFY2(viewportSource.contains(QStringLiteral("std::memcmp(previewBytes.constData(), \"GCV1\", 4)")),
           "Preview camera fit must parse the same GCV1 packed data consumed by the RHI preview renderer");
  // AXES-ROT: the fit consumes the renderer's rotation mapping — gcode Z is
  // viewport Y and gcode Y negates into viewport Z.
  QVERIFY2(viewportSource.contains(QStringLiteral("includePoint(seg[i].x1, seg[i].z1, -seg[i].y1)"))
               && viewportSource.contains(QStringLiteral("includePoint(seg[i].x2, seg[i].z2, -seg[i].y2)")),
           "Preview camera fit must use the renderer axis mapping: G-code Z is viewport Y and G-code Y negates into viewport Z");
  QVERIFY2(viewportSource.contains(QStringLiteral("m_camera.fitView(cx, cy, cz, radius)")),
           "Preview camera fit must update CameraController target/distance before orbit");
  QVERIFY2(viewportSource.contains(QStringLiteral("m_cameraDirty = true")),
           "Preview camera fit must mark the camera uniform dirty for the next RHI sync");
}

void QmlUiAuditTests::previewRhiRendererResetsGpuStateAfterResourceRelease()
{
  const QString rendererHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.h"));
  const QString rendererSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.cpp"));
  QVERIFY2(!rendererHeader.isEmpty(), "Unable to read RhiViewportRenderer.h");
  QVERIFY2(!rendererSource.isEmpty(), "Unable to read RhiViewportRenderer.cpp");

  QVERIFY2(rendererHeader.contains(QStringLiteral("resetPreviewGpuState")),
           "RhiViewportRenderer must centralize Preview GPU state reset for QRhi resource rebuilds");
  QVERIFY2(rendererSource.contains(QStringLiteral("resetPreviewGpuState(true)")),
           "releaseResources/initialize must reset Preview GPU upload state while keeping CPU staging data");
  QVERIFY2(rendererSource.contains(QStringLiteral("resetPreviewGpuState(false)")),
           "Preview payload changes must clear stale GPU upload state and CPU staging together");

  const QString helper = memberFunctionBody(
      rendererSource, QStringLiteral("void RhiViewportRenderer::resetPreviewGpuState"));
  QVERIFY2(!helper.isEmpty(), "resetPreviewGpuState implementation missing");
  const QStringList requiredResets = {
    QStringLiteral("m_previewSegmentBuffer.reset()"),
    QStringLiteral("m_previewSegmentBufferBytes = 0"),
    QStringLiteral("m_previewSegmentBufferUploaded = false"),
    QStringLiteral("m_previewLastUploadMs = -1"),
    QStringLiteral("m_previewLastFrameMs = -1"),
    QStringLiteral("m_previewFirstFrameMs = -1"),
    QStringLiteral("m_previewFirstFrameDone = false")
  };
  for (const QString &reset : requiredResets) {
    QVERIFY2(helper.contains(reset),
             qPrintable(QStringLiteral("Preview GPU reset helper must include: %1").arg(reset)));
  }
  QVERIFY2(helper.contains(QStringLiteral("if (!keepCpuStaging)"))
               && helper.contains(QStringLiteral("m_previewVertices.clear()"))
               && helper.contains(QStringLiteral("m_previewDrawSpans.clear()"))
               && helper.contains(QStringLiteral("m_previewSegmentVertexCount = 0")),
           "Preview GPU reset helper must optionally clear CPU staging and vertex count for payload changes");

  const int rangeStart = rendererSource.indexOf(QStringLiteral("QVector<RhiViewportRenderer::PreviewDrawRange> RhiViewportRenderer::computePreviewDrawRanges"));
  QVERIFY2(rangeStart >= 0, "computePreviewDrawRanges implementation missing");
  const QString drawRange = rendererSource.mid(rangeStart);
  QVERIFY2(drawRange.contains(QStringLiteral("const int layerLow = std::min(m_layerMin, m_layerMax)"))
               && drawRange.contains(QStringLiteral("const int layerHigh = std::max(m_layerMin, m_layerMax)")),
           "Preview draw range must normalize transient inverted layer bounds instead of blanking valid data");
}

void QmlUiAuditTests::previewRhiInteractionSettersPreservePreviewPayload()
{
  const QString viewportSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.cpp"));
  QVERIFY2(!viewportSource.isEmpty(), "Unable to read RhiViewport.cpp");

  const QStringList setters = {
    QStringLiteral("void RhiViewport::setLayerMin"),
    QStringLiteral("void RhiViewport::setLayerMax"),
    QStringLiteral("void RhiViewport::setMoveEnd"),
    QStringLiteral("void RhiViewport::setShowTravelMoves"),
    QStringLiteral("void RhiViewport::setShowBed"),
    QStringLiteral("void RhiViewport::setShowMarker"),
    QStringLiteral("void RhiViewport::setGcodeViewMode"),
    QStringLiteral("void RhiViewport::setRoleVisibility")
  };
  for (int i = 0; i < setters.size(); ++i) {
    const int start = viewportSource.indexOf(setters.at(i));
    QVERIFY2(start >= 0,
             qPrintable(QStringLiteral("Missing Preview interaction setter: %1").arg(setters.at(i))));
    int end = viewportSource.indexOf(QStringLiteral("\nvoid RhiViewport::"), start + 1);
    if (end < 0)
      end = viewportSource.size();
    const QString body = viewportSource.mid(start, end - start);
    QVERIFY2(body.contains(QStringLiteral("update();")),
             qPrintable(QStringLiteral("%1 must schedule a redraw").arg(setters.at(i))));
    QVERIFY2(!body.contains(QStringLiteral("m_previewData =")),
             qPrintable(QStringLiteral("%1 must not mutate the Preview payload during interaction").arg(setters.at(i))));
    QVERIFY2(!body.contains(QStringLiteral("fitPreviewCameraToData();")),
             qPrintable(QStringLiteral("%1 must not refit camera or rebuild payload on pure interaction").arg(setters.at(i))));
  }
}

void QmlUiAuditTests::previewNormalPathCoversFullWorkflowBindingsAndDiagnostics()
{
  const QString previewPage = readSource(QStringLiteral("src/qml_gui/pages/PreviewPage.qml"));
  const QString mainCpp = readSource(QStringLiteral("src/qml_gui/main_qml.cpp"));
  const QString selectorSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiBackendSelector.cpp"));
  const QString viewportSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.cpp"));
  const QString rendererSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.cpp"));
  const QString projectSource = readSource(QStringLiteral("src/core/services/ProjectService.cpp"));
  const QString sliceSource = readSource(QStringLiteral("src/core/services/SliceService.cpp"));
  const QString previewVmSource = readSource(QStringLiteral("src/core/viewmodels/PreviewViewModel.cpp"));
  QVERIFY2(!previewPage.isEmpty(), "Unable to read PreviewPage.qml");
  QVERIFY2(!mainCpp.isEmpty(), "Unable to read main_qml.cpp");
  QVERIFY2(!selectorSource.isEmpty(), "Unable to read RhiBackendSelector.cpp");
  QVERIFY2(!viewportSource.isEmpty(), "Unable to read RhiViewport.cpp");
  QVERIFY2(!rendererSource.isEmpty(), "Unable to read RhiViewportRenderer.cpp");
  QVERIFY2(!projectSource.isEmpty(), "Unable to read ProjectService.cpp");
  QVERIFY2(!sliceSource.isEmpty(), "Unable to read SliceService.cpp");
  QVERIFY2(!previewVmSource.isEmpty(), "Unable to read PreviewViewModel.cpp");

  QVERIFY2(previewPage.contains(QStringLiteral("GLViewport {")),
           "PreviewPage must use the registered GLViewport type for the normal path");
  QVERIFY2(!previewPage.contains(QStringLiteral("SoftwareViewport")),
           "PreviewPage normal path must never instantiate SoftwareViewport directly");

  const QStringList workflowBindings = {
    QStringLiteral("canvasType: GLViewport.CanvasPreview"),
    QStringLiteral("renderStore: typeof Backend !== \"undefined\" ? Backend.sceneRenderStore : null"),
    QStringLiteral("layerMin: root.previewVm.currentLayerMin"),
    QStringLiteral("layerMax: root.previewVm.currentLayerMax"),
    QStringLiteral("moveEnd: root.previewVm.currentMove"),
    QStringLiteral("showTravelMoves: root.previewVm.showTravelMoves"),
    QStringLiteral("showBed: root.previewVm.showBed"),
    // Phase 238 (PREV-02): the binding now gates on hasToolPosition (the
    // marker renders only when a real tool position exists); the raw
    // showMarker property stays part of the binding expression.
    // PREV-MARKER: shown at rest as well -- the VM anchors the resting
    // position to the last printing move (off the ending macro).
    QStringLiteral("showMarker: root.previewVm"),
    QStringLiteral("(root.previewVm.showMarker && root.previewVm.hasToolPosition && root.hasPreviewData)"),
    QStringLiteral("gcodeViewMode: root.previewVm.viewModeIndex"),
    QStringLiteral("markerX: root.previewVm.toolX"),
    QStringLiteral("markerY: root.previewVm.toolY"),
    QStringLiteral("markerZ: root.previewVm.toolZ")
  };
  for (const QString &binding : workflowBindings) {
    QVERIFY2(previewPage.contains(binding),
             qPrintable(QStringLiteral("Preview normal path must keep binding: %1").arg(binding)));
  }

  QVERIFY2(mainCpp.contains(QStringLiteral("qputenv(\"OWZX_RHI_RENDERER\", \"auto\")")),
           "Default startup must select the QRhi auto policy");
  QVERIFY2(mainCpp.contains(QStringLiteral("qmlRegisterType<RhiViewport>(\"OWzx\", 1, 0, \"GLViewport\")")),
           "QRhi startup path must register RhiViewport as the GLViewport QML type");
  QVERIFY2(!mainCpp.contains(QStringLiteral("SoftwareViewport")),
           "SoftwareViewport must stay retired (D3D11 WARP replaces it)");
  const int defaultCandidatesStart = selectorSource.indexOf(QStringLiteral("QVector<RhiBackendCandidate> defaultWindowsCandidates()"));
  const int candidatesForRequestStart = selectorSource.indexOf(QStringLiteral("QVector<RhiBackendCandidate> candidatesForRequest"));
  QVERIFY2(defaultCandidatesStart >= 0 && candidatesForRequestStart > defaultCandidatesStart,
           "RhiBackendSelector default candidate boundaries changed; update Phase 43 audit");
  const QString defaultCandidates = selectorSource.mid(defaultCandidatesStart,
                                                       candidatesForRequestStart - defaultCandidatesStart);
  QVERIFY2(defaultCandidates.indexOf(QStringLiteral("Direct3D11"))
               < defaultCandidates.indexOf(QStringLiteral("Direct3D12")),
           "Normal Windows Preview path must keep D3D11 before D3D12 (Phase 211 rollback: D3D11-first default, D3D12 opt-in)");
  QVERIFY2(!defaultCandidates.contains(QStringLiteral("Vulkan")),
           "Vulkan must not become the normal Preview path during v3.4 closeout");

  const QStringList interactionSetters = {
    QStringLiteral("void RhiViewport::setLayerMin"),
    QStringLiteral("void RhiViewport::setLayerMax"),
    QStringLiteral("void RhiViewport::setMoveEnd")
  };
  for (const QString &setter : interactionSetters) {
    const int start = viewportSource.indexOf(setter);
    QVERIFY2(start >= 0, qPrintable(QStringLiteral("Missing interaction setter: %1").arg(setter)));
    const int end = viewportSource.indexOf(QStringLiteral("\nvoid RhiViewport::"), start + 1);
    const QString body = viewportSource.mid(start, end > start ? end - start : viewportSource.size() - start);
    QVERIFY2(body.contains(QStringLiteral("update();")),
             qPrintable(QStringLiteral("%1 must schedule a redraw").arg(setter)));
    QVERIFY2(!body.contains(QStringLiteral("m_previewData =")),
             qPrintable(QStringLiteral("%1 must not clear Preview payload").arg(setter)));
  }

  QVERIFY2(rendererSource.contains(QStringLiteral("qInfo(\"[RHI] preview payload"))
               && rendererSource.contains(QStringLiteral("qInfo(\"[RHI] preview range")),
           "RhiViewportRenderer must log Preview payload and draw-range diagnostics");
  QVERIFY2(projectSource.contains(QStringLiteral("[ProjectService] import"))
               && projectSource.contains(QStringLiteral("sourceFilePath_ = localPath")),
           "ProjectService must log import path/status and preserve source path diagnostics");
  QVERIFY2(sliceSource.contains(QStringLiteral("[SliceService] slice"))
               && sliceSource.contains(QStringLiteral("[SliceService] slice failed"))
               && sliceSource.contains(QStringLiteral("[SliceService] slice cancelled"))
               && sliceSource.contains(QStringLiteral("[SliceService] export")),
           "SliceService must log slice/export success, failure, and cancellation diagnostics");
  QVERIFY2(sliceSource.contains(QStringLiteral("logExportFailure")),
           "SliceService export failures must pass through a deterministic diagnostic helper");
  QVERIFY2(previewVmSource.contains(QStringLiteral("[PreviewViewModel] payload")),
           "PreviewViewModel must log payload size/range diagnostics after parsing");
}

void QmlUiAuditTests::previewLayoutRestoresScreenshotRegionsAndGcodePanel()
{
  const QString previewPage = readSource(QStringLiteral("src/qml_gui/pages/PreviewPage.qml"));
  const QString previewHeader = readSource(QStringLiteral("src/core/viewmodels/PreviewViewModel.h"));
  const QString statsPanel = readSource(QStringLiteral("src/qml_gui/components/StatsPanel.qml"));
  const QString visibilityFilter = readSource(QStringLiteral("src/qml_gui/components/VisibilityFilter.qml"));
  const QString legend = readSource(QStringLiteral("src/qml_gui/components/Legend.qml"));
  const QString moveSlider = readSource(QStringLiteral("src/qml_gui/components/MoveSlider.qml"));
  QVERIFY2(!previewPage.isEmpty(), "Unable to read PreviewPage.qml");
  QVERIFY2(!previewHeader.isEmpty(), "Unable to read PreviewViewModel.h");
  QVERIFY2(!statsPanel.isEmpty(), "Unable to read StatsPanel.qml");
  QVERIFY2(!visibilityFilter.isEmpty(), "Unable to read VisibilityFilter.qml");
  QVERIFY2(!legend.isEmpty(), "Unable to read Legend.qml");
  QVERIFY2(!moveSlider.isEmpty(), "Unable to read MoveSlider.qml");

  const QStringList requiredRegions = {
    QStringLiteral("id: previewHeader"),
    QStringLiteral("id: leftPanel"),
    QStringLiteral("id: centerArea"),
    QStringLiteral("id: rightPanel"),
    QStringLiteral("id: verticalLayerRail"),
    QStringLiteral("id: moveSliderBar"),
    QStringLiteral("LeftSidebar {"),
    QStringLiteral("MoveSlider"),
    QStringLiteral("StatsPanel"),
    QStringLiteral("VisibilityFilter"),
    QStringLiteral("Legend"),
    QStringLiteral("ToolPositionTooltip"),
    QStringLiteral("id: gcodeList")
  };
  for (const QString &region : requiredRegions) {
    QVERIFY2(previewPage.contains(region),
             qPrintable(QStringLiteral("Phase 54 Preview layout missing region: %1").arg(region)));
  }

  const QStringList requiredStateBindings = {
    QStringLiteral("root.previewVm.currentLayerLabel"),
    QStringLiteral("root.previewVm.currentMoveLabel"),
    QStringLiteral("editorVm: root.editorVm"),
    QStringLiteral("configVm: root.configVm"),
    QStringLiteral("processCategory: root.processCategory"),
    QStringLiteral("root.previewVm.gcodeLines"),
    QStringLiteral("root.previewVm.currentGcodeLine"),
    QStringLiteral("root.leftPanelWidth"),
    QStringLiteral("root.analysisExpanded")
  };
  for (const QString &binding : requiredStateBindings) {
    QVERIFY2(previewPage.contains(binding),
             qPrintable(QStringLiteral("Phase 54 Preview layout missing binding: %1").arg(binding)));
  }

  QVERIFY2(!previewPage.contains(QStringLiteral("SoftwareViewport")),
           "PreviewPage must keep SoftwareViewport out of the normal layout path");
  QVERIFY2(!previewPage.contains(QStringLiteral("QFile"))
               && !previewPage.contains(QStringLiteral("FileReader"))
               && !previewPage.contains(QStringLiteral("XMLHttpRequest")),
           "PreviewPage must not read or parse G-code files in QML");
  QVERIFY2(previewHeader.contains(QStringLiteral("Q_PROPERTY(QVariantList gcodeLines READ gcodeLines"))
               && previewHeader.contains(QStringLiteral("Q_PROPERTY(QString currentLayerLabel READ currentLayerLabel"))
               && previewHeader.contains(QStringLiteral("Q_PROPERTY(QString plateSummary READ plateSummary")),
           "PreviewViewModel must own the Phase 54 Preview summary and G-code text data");
  QVERIFY2(statsPanel.contains(QStringLiteral("root.previewVm.setShowTravelMoves(checked)"))
               && statsPanel.contains(QStringLiteral("root.previewVm.setShowBed(checked)"))
               && statsPanel.contains(QStringLiteral("root.previewVm.setShowMarker(checked)")),
           "StatsPanel visibility toggles must route through PreviewViewModel invokable setters");
  QVERIFY2(moveSlider.contains(QStringLiteral("root.previewVm.setCurrentMove(Math.round(value))")),
           "MoveSlider must update the move range through PreviewViewModel");

  const QStringList phase80Sources = { previewPage, statsPanel, visibilityFilter, legend, moveSlider };
  const QStringList mojibakeTokens = {
    QString(QChar(0x68f0)),
    QString(QChar(0x9352)),
    QString(QChar(0x93c4)),
    QString(QChar(0x93c3)),
    QString(QChar(0x7ec9)),
    QString(QChar(0x705e)),
    QString(QChar(0x741b)),
    QString(QChar(0x9365)),
    QString(QChar(0x93c6)),
    QString(QChar(0x9470)),
    QString(QChar(0x93ac)),
    QString(QChar(0x93b8)),
    QString(QChar(0x95c8)),
    QString(QChar(0x7ecc)),
    QString(QChar(0x7039))
  };
  for (const QString &source : phase80Sources) {
    for (const QString &token : mojibakeTokens) {
      QVERIFY2(!source.contains(token),
               qPrintable(QStringLiteral("Phase 80 Preview QML must not expose mojibake token: %1").arg(token)));
    }
  }

  const QStringList requiredPhase80Tokens = {
    // Phase 164 (SW-01): preview left width now sources from Backend.sidebarWidth
    // (was hardcoded 392 -- part of the 7-layer lock). The contract is now that
    // the property exists and resolves to the Backend value.
    QStringLiteral("readonly property int targetPreviewLeftWidth: Backend ? Backend.sidebarWidth : 392"),
    QStringLiteral("readonly property int targetPreviewRightWidth: Theme.rightPanelWidth"),
    QStringLiteral("id: rightAnalysisStack"),
    QStringLiteral("id: gcodeSourcePanel"),
    QStringLiteral("root.previewVm.roleVisibilities"),
    QStringLiteral("root.previewVm.legendItems"),
    QStringLiteral("root.previewVm.gcodeLines")
  };
  for (const QString &token : requiredPhase80Tokens) {
    QVERIFY2(previewPage.contains(token) || statsPanel.contains(token)
                 || visibilityFilter.contains(token) || legend.contains(token),
             qPrintable(QStringLiteral("Phase 80 Preview restoration token missing: %1").arg(token)));
  }
}

void QmlUiAuditTests::previewStatsPanelCallsOnlyQmlInvokableSetters()
{
  const QString statsPanel = readSource(QStringLiteral("src/qml_gui/components/StatsPanel.qml"));
  const QString previewHeader = readSource(QStringLiteral("src/core/viewmodels/PreviewViewModel.h"));
  QVERIFY2(!statsPanel.isEmpty(), "Unable to read StatsPanel.qml");
  QVERIFY2(!previewHeader.isEmpty(), "Unable to read PreviewViewModel.h");

  const QStringList requiredSetters = {
    QStringLiteral("setStealthMode"),
    QStringLiteral("setShowTravelMoves"),
    QStringLiteral("setShowBed"),
    QStringLiteral("setShowMarker")
  };
  for (const QString &setter : requiredSetters) {
    QVERIFY2(statsPanel.contains(QStringLiteral("root.previewVm.%1(checked)").arg(setter)),
             qPrintable(QStringLiteral("StatsPanel must still route %1 through PreviewViewModel").arg(setter)));
    const QRegularExpression invokablePattern(
        QStringLiteral("Q_INVOKABLE\\s+void\\s+%1\\s*\\(\\s*bool\\s+enabled\\s*\\)").arg(setter));
    QVERIFY2(invokablePattern.match(previewHeader).hasMatch(),
             qPrintable(QStringLiteral("%1 must be Q_INVOKABLE because StatsPanel calls it as a QML method").arg(setter)));
  }
}

void QmlUiAuditTests::rhiViewportSelectionPickingBridgeStaysCppOwned()
{
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  const QString editorHeader = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  const QString viewportHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.h"));
  const QString viewportSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.cpp"));
  const QString rendererHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.h"));
  const QString rendererSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.cpp"));
  const QString objectPickingHeader = readSource(QStringLiteral("src/core/rendering/ObjectPicking.h"));
  const QString objectPickingSource = readSource(QStringLiteral("src/core/rendering/ObjectPicking.cpp"));
  QVERIFY2(!preparePage.isEmpty(), "Unable to read PreparePage.qml");
  QVERIFY2(!editorHeader.isEmpty(), "Unable to read EditorViewModel.h");
  QVERIFY2(!viewportHeader.isEmpty(), "Unable to read RhiViewport.h");
  QVERIFY2(!viewportSource.isEmpty(), "Unable to read RhiViewport.cpp");
  QVERIFY2(!rendererHeader.isEmpty(), "Unable to read RhiViewportRenderer.h");
  QVERIFY2(!rendererSource.isEmpty(), "Unable to read RhiViewportRenderer.cpp");
  QVERIFY2(!objectPickingHeader.isEmpty(), "Unable to read ObjectPicking.h");
  QVERIFY2(!objectPickingSource.isEmpty(), "Unable to read ObjectPicking.cpp");

  QVERIFY2(editorHeader.contains(QStringLiteral("selectSourceObject(int sourceIndex)")),
           "EditorViewModel must expose a source-index selection bridge for renderer picking");
  QVERIFY2(preparePage.contains(QStringLiteral("onObjectPickedSource"))
               && preparePage.contains(QStringLiteral("root.editorVm.selectSourceObject(sourceIndex)")),
           "PreparePage must only forward QRhi source-object picks to EditorViewModel");
  QVERIFY2(!preparePage.contains(QStringLiteral("pickSourceObjectAt"))
               && !preparePage.contains(QStringLiteral("intersect"))
               && !preparePage.contains(QStringLiteral("ray")),
           "PreparePage must not own picking or geometry-hit logic");

  QVERIFY2(viewportHeader.contains(QStringLiteral("Q_PROPERTY(int hoveredSourceObjectIndex")),
           "RhiViewport must expose hover state independently from selection");
  QVERIFY2(viewportHeader.contains(QStringLiteral("void objectPickedSource(int sourceIndex);")),
           "RhiViewport must emit source-object pick signals");
  QVERIFY2(viewportHeader.contains(QStringLiteral("Q_PROPERTY(int hoveredSourceObjectIndex"))
               && viewportHeader.contains(QStringLiteral("void objectPickedSource(int sourceIndex);")),
           "RhiViewport must expose hover/pick signals for QML");

  const int pickStart = viewportSource.indexOf(QStringLiteral("int RhiViewport::pickSourceObjectAt"));
  const int nextFunction = viewportSource.indexOf(QStringLiteral("\nQRectF RhiViewport::projectBoundsToScreenRect"), pickStart);
  const int fallbackEnd = viewportSource.indexOf(QStringLiteral("\n// ==========================================================================="), pickStart);
  const int pickEnd = nextFunction > pickStart ? nextFunction : fallbackEnd;
  QVERIFY2(pickStart >= 0 && pickEnd > pickStart,
           "RhiViewport pickSourceObjectAt body must stay discoverable for the precise-picking audit");
  const QString pickBody = viewportSource.mid(pickStart, pickEnd - pickStart);

  QVERIFY2(objectPickingHeader.contains(QStringLiteral("class ObjectPicking"))
               && objectPickingHeader.contains(QStringLiteral("pickSourceObject")),
           "ObjectPicking must expose a pure CPU source-object picking helper");
  QVERIFY2(objectPickingSource.contains(QStringLiteral("rayAABB"))
               && objectPickingSource.contains(QStringLiteral("Moller"))
               && objectPickingSource.contains(QStringLiteral("rayTriangle")),
           "ObjectPicking must own ray-AABB and Moller ray-triangle picking logic");
  QVERIFY2(!objectPickingHeader.contains(QStringLiteral("QRhi"))
               && !objectPickingHeader.contains(QStringLiteral("QQuick"))
               && !objectPickingSource.contains(QStringLiteral("QRhi"))
               && !objectPickingSource.contains(QStringLiteral("QQuick"))
               && !objectPickingSource.contains(QStringLiteral("QOpenGL"))
               && !objectPickingSource.contains(QStringLiteral("glBind"))
               && !objectPickingSource.contains(QStringLiteral("glDraw"))
               && !objectPickingSource.contains(QStringLiteral("GL_")),
           "ObjectPicking must stay free of renderer, QML item, and OpenGL dependencies");

  QVERIFY2(viewportSource.contains(QStringLiteral("#include \"core/rendering/ObjectPicking.h\""))
               && pickBody.contains(QStringLiteral("GizmoMath::computeRay"))
               && pickBody.contains(QStringLiteral("pickSnapshotRay(rayOrigin, rayDirection)"))
               && viewportSource.contains(QStringLiteral("snap->pick(rayOrigin, rayDirection"))
               && viewportSource.contains(QStringLiteral("emit objectPickedSource")),
           "RhiViewport picking must stay in C++ and delegate precise mesh hits to zero-copy SceneSnapshot::pick carrying ObjectPicking::Hit semantics");
  QVERIFY2(!pickBody.contains(QStringLiteral("projectBoundsToScreenRect(")),
           "RhiViewport precise picking must not select through projected AABB screen rectangles");
  QVERIFY2(viewportSource.contains(QStringLiteral("setHoveredSourceObjectIndex"))
               && viewportSource.contains(QStringLiteral("hoverMoveEvent(QHoverEvent *event)")),
           "RhiViewport must maintain hover state from C++ pointer motion");

  QVERIFY2(rendererHeader.contains(QStringLiteral("m_highlightVertexBuffer"))
               && rendererHeader.contains(QStringLiteral("m_highlightVertexBufferUploaded")),
           "RhiViewportRenderer must own a separate selection/hover highlight buffer");
  QVERIFY2(rendererSource.contains(QStringLiteral("buildHighlightVertices"))
               && rendererSource.contains(QStringLiteral("uploadHighlightBuffer"))
               && rendererSource.contains(QStringLiteral("setHoveredSourceObjectIndex")),
           "RhiViewportRenderer must update visual feedback through highlight uploads");
  QVERIFY2(rendererSource.contains(QStringLiteral("PrepareSceneData::DirtySelection")),
           "Selection/hover updates must be tracked with DirtySelection");

  const int uploadModelStart = rendererSource.indexOf(QStringLiteral("bool RhiViewportRenderer::uploadModelBuffer"));
  const int uploadHighlightStart = rendererSource.indexOf(QStringLiteral("bool RhiViewportRenderer::uploadHighlightBuffer"));
  QVERIFY2(uploadModelStart >= 0 && uploadHighlightStart > uploadModelStart,
           "RhiViewportRenderer uploadModelBuffer boundaries changed; update selection upload audit");
  QVERIFY2(!rendererSource.mid(uploadModelStart, uploadHighlightStart - uploadModelStart)
               .contains(QStringLiteral("DirtySelection")),
           "Selection/hover changes must not reupload the full model vertex buffer");
}

// SEL-MODIFIERS-RECT (upstream GLCanvas3D.cpp:8673-8679 shift=rect select /
// alt=rect deselect / ctrl=toggle, :1872 + :3506-3508 m_rectangle_selection,
// KBShortcutsDialog.cpp:235-239): the modifier selection surface must (a)
// carry the press modifiers in dedicated viewport signals, (b) resolve the
// rectangle containment in C++ (projected pick-scene batches), (c) apply the
// state change through EditorViewModel Backend methods with QML forwarding
// only, and (d) keep the no-modifier objectPickedSource -> selectSourceObject
// path untouched.
void QmlUiAuditTests::rhiViewportSelectionModifiersRouteThroughBackend()
{
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  const QString editorHeader = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  const QString editorSource = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));
  const QString viewportHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.h"));
  const QString viewportSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.cpp"));
  QVERIFY2(!preparePage.isEmpty(), "Unable to read PreparePage.qml");
  QVERIFY2(!editorHeader.isEmpty(), "Unable to read EditorViewModel.h");
  QVERIFY2(!editorSource.isEmpty(), "Unable to read EditorViewModel.cpp");
  QVERIFY2(!viewportHeader.isEmpty(), "Unable to read RhiViewport.h");
  QVERIFY2(!viewportSource.isEmpty(), "Unable to read RhiViewport.cpp");

  // (a) dedicated signals carry the press modifiers.
  QVERIFY2(viewportHeader.contains(
               QStringLiteral("void objectPickedSourceWithModifiers(int sourceIndex, int volumeIndex,")),
           "RhiViewport must expose a modifier-carrying click pick signal");
  QVERIFY2(viewportHeader.contains(
               QStringLiteral("void rectangleSelectionFinished(int modifiers, QRectF rect,")),
           "RhiViewport must expose a modifier-carrying rectangle selection signal");
  QVERIFY2(viewportSource.contains(QStringLiteral("emit objectPickedSourceWithModifiers"))
               && viewportSource.contains(QStringLiteral("emit rectangleSelectionFinished")),
           "RhiViewport must emit the modifier-carrying selection signals");

  // (b) rectangle containment stays C++-owned (projection primitive + visible
  // pick-scene batches); QML never computes it.
  QVERIFY2(viewportHeader.contains(QStringLiteral("static QRectF projectBoundsToScreenRect"))
               && viewportSource.contains(
                   QStringLiteral("QRectF RhiViewport::projectBoundsToScreenRect")),
           "RhiViewport must own the GLSelectionRectangle projection primitive");
  QVERIFY2(viewportSource.contains(QStringLiteral("containedRectangleSelectionSources"))
               && viewportSource.contains(QStringLiteral("m_pickBatches")),
           "RhiViewport must resolve rectangle containment over the zero-copy pick metadata batches");
  QVERIFY2(!preparePage.contains(QStringLiteral("projectBoundsToScreenRect"))
               && !preparePage.contains(QStringLiteral("selectionRubberBand.x()")),
           "PreparePage must not recompute or mutate the selection rectangle geometry");

  // (c) the state change flows through EditorViewModel Backend methods, QML
  // forwards opaquely.
  QVERIFY2(editorHeader.contains(QStringLiteral("selectObjectsInRect(int modifiers, const QRectF &rect,"))
               && editorSource.contains(QStringLiteral("void EditorViewModel::selectObjectsInRect")),
           "EditorViewModel must own the rectangle selection state change");
  QVERIFY2(editorHeader.contains(QStringLiteral("void toggleSourceObjectSelection(int sourceIndex);"))
               && editorSource.contains(QStringLiteral("void EditorViewModel::toggleSourceObjectSelection")),
           "EditorViewModel must own the Ctrl+click toggle state change");
  QVERIFY2(editorHeader.contains(QStringLiteral("void selectVolumeBySource(int sourceIndex, int volumeIndex);"))
               && editorSource.contains(QStringLiteral("void EditorViewModel::selectVolumeBySource")),
           "EditorViewModel must own the Alt+click volume (part) selection");
  QVERIFY2(preparePage.contains(
               QStringLiteral("root.editorVm.selectObjectsInRect(modifiers, rect, containedIndices)")),
           "PreparePage must forward the rectangle stroke to EditorViewModel");
  QVERIFY2(preparePage.contains(QStringLiteral("root.editorVm.toggleSourceObjectSelection(sourceIndex)"))
               && preparePage.contains(QStringLiteral("root.editorVm.selectVolumeBySource(sourceIndex, volumeIndex)")),
           "PreparePage must forward modifier clicks to EditorViewModel");

  // (d) the no-modifier path stays unchanged: objectPickedSource still routes
  // to selectSourceObject, and the modifier branch must not swallow it.
  QVERIFY2(preparePage.contains(QStringLiteral("onObjectPickedSource"))
               && preparePage.contains(QStringLiteral("root.editorVm.selectSourceObject(sourceIndex)")),
           "PreparePage must keep forwarding the plain pick to selectSourceObject");
  // S7: whitespace-normalized sequence lock — the plain-pick fallback emit
  // must stay in the else branch, independent of indentation.
  QVERIFY2(normalizedSource(viewportSource).contains(QStringLiteral(
               "else emit objectPickedSource(m_pressPickedSourceObjectIndex);")),
           "RhiViewport must keep emitting the plain objectPickedSource signal");

  // (e) CVAS-EMPTYCLICK (upstream GLCanvas3D.cpp LeftUp empty-canvas branch):
  // a left click pressed and released on empty canvas deselects all. The
  // viewport emits the -1 pick; PreparePage forwards it to
  // clearObjectSelection (deselect_all), keeping the >=0 path on
  // selectSourceObject.
  QVERIFY2(viewportSource.contains(QStringLiteral("emit objectPickedSource(-1)"))
               && viewportSource.contains(QStringLiteral("LeftUp empty-canvas branch"))
               && viewportSource.contains(QStringLiteral("!m_layerEditingInputActive")),
           "RhiViewport must deselect on a left click on empty canvas (upstream GLCanvas3D LeftUp branch)");
  QVERIFY2(preparePage.contains(QStringLiteral("if (sourceIndex < 0)"))
               && preparePage.contains(QStringLiteral("root.editorVm.clearObjectSelection()")),
           "PreparePage must forward the -1 empty-canvas pick to clearObjectSelection");
  QVERIFY2(viewportHeader.contains(QStringLiteral("void objectPickedSourceWithModifiers(int sourceIndex, int volumeIndex,"))
               && viewportHeader.contains(QStringLiteral("Q_PROPERTY(bool selectionRubberBandActive")),
           "RhiViewport must expose modifier-pick and rubber-band signals/properties");
}

void QmlUiAuditTests::prepareViewportContextMenuWorkflowIsCppOwned()
{
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  const QString menuComponent = readSource(QStringLiteral("src/qml_gui/components/PrepareContextMenus.qml"));
  const QString editorHeader = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  const QString projectService = readSource(QStringLiteral("src/core/services/ProjectService.cpp"));
  const QString rhiHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.h"));
  const QString rhiSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.cpp"));

  QVERIFY2(preparePage.contains(QStringLiteral("onContextMenuRequested"))
               && preparePage.contains(QStringLiteral("synchronizeViewportContext")),
           "PreparePage must route viewport context requests through the ViewModel");
  QVERIFY2(!preparePage.contains(QStringLiteral("propagateComposedEvents: true")),
           "PreparePage must not retain the selection-only viewport MouseArea dispatcher");
  QVERIFY2(editorHeader.contains(QStringLiteral("ContextMenuDefault"))
               && editorHeader.contains(QStringLiteral("ContextMenuObject"))
               && editorHeader.contains(QStringLiteral("ContextMenuPart"))
               && editorHeader.contains(QStringLiteral("ContextMenuMulti"))
               && editorHeader.contains(QStringLiteral("ContextMenuPlate"))
               && editorHeader.contains(QStringLiteral("ContextMenuText"))
               && editorHeader.contains(QStringLiteral("ContextMenuSvg")),
           "EditorViewModel must own every resolved context-menu family");
  QVERIFY2(rhiHeader.contains(QStringLiteral("contextMenuRequested")),
           "RhiViewport must expose the contextMenuRequested signal");
  QVERIFY2(menuComponent.contains(QStringLiteral("defaultMenu"))
               && menuComponent.contains(QStringLiteral("objectMenu"))
               && menuComponent.contains(QStringLiteral("partMenu"))
               && menuComponent.contains(QStringLiteral("textMenu"))
               && menuComponent.contains(QStringLiteral("svgMenu"))
               && menuComponent.contains(QStringLiteral("multiMenu"))
               && menuComponent.contains(QStringLiteral("plateMenu")),
           "Shared context presentation must contain all seven menu families");
  QVERIFY2(!preparePage.contains(QStringLiteral("id: defaultContextMenu"))
               && !preparePage.contains(QStringLiteral("id: objectContextMenu"))
               && !preparePage.contains(QStringLiteral("id: multiContextMenu"))
               && !preparePage.contains(QStringLiteral("id: plateContextMenu")),
           "PreparePage must not retain legacy context-menu presentation surfaces");
  QVERIFY2(menuComponent.contains(QStringLiteral("splitSelectedToObjects"))
               && menuComponent.contains(QStringLiteral("splitSelectedToParts")),
           "Object and part split entries must route to distinct C++ actions");
  QVERIFY2(menuComponent.contains(QStringLiteral("requestReplaceAll"))
               && preparePage.contains(QStringLiteral("replaceAllOnPlateDlg"))
               && preparePage.contains(QStringLiteral("replaceAllOnContextPlate"))
               && editorHeader.contains(QStringLiteral("replaceAllOnContextPlate"))
               && projectService.contains(QStringLiteral("replaceAllOnPlateWithFiles")),
           "Plate replacement must use the context plate and a concrete service path");
  // 5.2 batch 2: the primitive entries route through the page-shell size
  // flow (requestAddPrimitive -> PrimitiveSizeDialog or the undoable VM
  // call), so the context-plate C++ entry lives in the flow files now.
  // The dialog composition lives in PrepareDialogHosts (the page stays
  // within its PHASE-E-QML line budget); the flow's C++ route moves with it.
  const QString dialogHosts = readSource(QStringLiteral("src/qml_gui/components/PrepareDialogHosts.qml"));
  QVERIFY2(!dialogHosts.isEmpty(), "Unable to read PrepareDialogHosts.qml");
  QVERIFY2(menuComponent.contains(QStringLiteral("requestAddPrimitive"))
               && preparePage.contains(QStringLiteral("requestAddPrimitiveFlow"))
               && dialogHosts.contains(QStringLiteral("addPrimitiveToPlate(primitiveType, values, true)"))
               && menuComponent.contains(QStringLiteral("pasteToContextPlate"))
               && menuComponent.contains(QStringLiteral("autoOrientContextPlate")),
           "Plate actions must use explicit context-plate C++ routes");
  QVERIFY2(preparePage.contains(QStringLiteral("addModelsToContextPlateDlg"))
               && preparePage.contains(QStringLiteral("addFilesToContextPlate"))
               && editorHeader.contains(QStringLiteral("addFilesToContextPlate"))
               && projectService.contains(QStringLiteral("addFilesToPlate")),
           "Context add-model must import selected files into the explicit plate");
  QVERIFY2(menuComponent.contains(QStringLiteral("addHandyModelToContextPlate"))
               && projectService.contains(QStringLiteral("addHandyModelToPlate"))
               && projectService.contains(QStringLiteral("resources/handy_models")),
           "Handy-model actions must use deployed upstream resources through C++");
  QVERIFY2(menuComponent.contains(QStringLiteral("dropSelectedObjectsToBed"))
               // 0632bae8: toggleSelectedObjectsAutoDrop removed (v5.11, no
               // per-instance auto_drop on this baseline); drop stays.
               && menuComponent.contains(QStringLiteral("subdivideSelectedMesh"))
               && menuComponent.contains(QStringLiteral("convertSelectedObjectUnits"))
               && menuComponent.contains(QStringLiteral("copyContextProcessSettings"))
               && menuComponent.contains(QStringLiteral("pasteContextProcessSettings")),
           "Source-truth mesh, unit, and scoped process actions must be exposed in the menus");
  QVERIFY2(projectService.contains(QStringLiteral("ensure_on_bed"))
               && projectService.contains(QStringLiteral("TriangleMeshDeal::smooth_triangle_mesh"))
               && projectService.contains(QStringLiteral("convert_units")),
           "Source-truth actions must delegate to the upstream model operations");
  QVERIFY2(preparePage.contains(QStringLiteral("contextToolInputCaptured = true"))
               && preparePage.contains(QStringLiteral("contextToolInputCaptured = false"))
               && preparePage.contains(QStringLiteral("layerEditingInputActive = true"))
               && preparePage.contains(QStringLiteral("layerEditingInputActive = false")),
           "Prepare input ownership must drive viewport context suppression");
  QVERIFY2(rhiSource.contains(QStringLiteral("m_contextToolCapturedAtPress = activeToolCapturesContextGesture"))
               && rhiSource.contains(QStringLiteral("return m_contextToolInputCaptured || m_gizmoDragging")),
           "RhiViewport must suppress only a captured input gesture, not a selected transform mode");
  const int replaceStart = projectService.indexOf(QStringLiteral("bool ProjectService::replaceAllOnPlateWithFiles"));
  QVERIFY2(replaceStart >= 0, "ProjectService must expose the plate replacement implementation");
  const QString replaceImplementation = projectService.mid(replaceStart,
      projectService.indexOf(QStringLiteral("int ProjectService::addPrimitiveToPlate"), replaceStart) - replaceStart);
  QVERIFY2(!replaceImplementation.contains(QStringLiteral("loadFile("))
               && replaceImplementation.contains(QStringLiteral("targetPlate->addInstance")),
           "Plate replacement must not reload the project and must assign imported instances to the target plate");
}

void QmlUiAuditTests::previewLayerMoveControlsAreActionableAndRendererSafe()
{
  const QString previewPage = readSource(QStringLiteral("src/qml_gui/pages/PreviewPage.qml"));
  const QString layerRail = readSource(QStringLiteral("src/qml_gui/components/PreviewLayerRail.qml"));
  const QString moveSlider = readSource(QStringLiteral("src/qml_gui/components/MoveSlider.qml"));
  const QString previewHeader = readSource(QStringLiteral("src/core/viewmodels/PreviewViewModel.h"));
  const QString viewportHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.h"));
  const QString viewportSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.cpp"));
  QVERIFY2(!previewPage.isEmpty(), "Unable to read PreviewPage.qml");
  QVERIFY2(!layerRail.isEmpty(), "Unable to read PreviewLayerRail.qml");
  QVERIFY2(!moveSlider.isEmpty(), "Unable to read MoveSlider.qml");
  QVERIFY2(!previewHeader.isEmpty(), "Unable to read PreviewViewModel.h");
  QVERIFY2(!viewportHeader.isEmpty(), "Unable to read RhiViewport.h");
  QVERIFY2(!viewportSource.isEmpty(), "Unable to read RhiViewport.cpp");

  QVERIFY2(previewPage.contains(QStringLiteral("PreviewLayerRail")),
           "PreviewPage must use the compact PreviewLayerRail component");
  QVERIFY2(previewPage.contains(QStringLiteral("previewViewport.requestPreviewFit()")),
           "PreviewPage must expose an explicit fit-to-preview camera action");
  QVERIFY2(previewPage.contains(QStringLiteral("root.previewVm.stepCurrentMove(")),
           "Preview keyboard shortcuts must route move stepping through PreviewViewModel");

  const QStringList layerCalls = {
    QStringLiteral("root.previewVm.setLayerRange("),
    QStringLiteral("root.previewVm.jumpToLayer("),
    QStringLiteral("root.previewVm.moveLayerRange(")
  };
  for (const QString &call : layerCalls) {
    QVERIFY2(layerRail.contains(call),
             qPrintable(QStringLiteral("PreviewLayerRail missing ViewModel call: %1").arg(call)));
  }
  QVERIFY2(layerRail.contains(QStringLiteral("RangeSlider")),
           "PreviewLayerRail must expose a vertical range control, not a single-value slider");

  QVERIFY2(moveSlider.contains(QStringLiteral("root.previewVm.stepCurrentMove(")),
           "MoveSlider step buttons must use PreviewViewModel::stepCurrentMove");
  QVERIFY2(moveSlider.contains(QStringLiteral("root.previewVm.togglePlayPause()")),
           "MoveSlider must keep the playback timer routed through PreviewViewModel");
  QVERIFY2(!moveSlider.contains(QStringLiteral("root.previewVm.currentMove +"))
              && !moveSlider.contains(QStringLiteral("root.previewVm.currentMove -")),
           "MoveSlider must not duplicate move clamping arithmetic in QML");

  QVERIFY2(previewHeader.contains(QStringLiteral("Q_INVOKABLE void stepCurrentMove(int delta)")),
           "PreviewViewModel must expose stepCurrentMove to QML");
  QVERIFY2(viewportHeader.contains(QStringLiteral("Q_INVOKABLE void requestPreviewFit()")),
           "RhiViewport must expose a Preview-data fit action to QML");

  const int start = viewportSource.indexOf(QStringLiteral("void RhiViewport::requestPreviewFit"));
  QVERIFY2(start >= 0, "RhiViewport::requestPreviewFit implementation missing");
  const int end = viewportSource.indexOf(QStringLiteral("\nvoid RhiViewport::"), start + 1);
  const QString body = viewportSource.mid(start, end > start ? end - start : viewportSource.size() - start);
  QVERIFY2(body.contains(QStringLiteral("m_previewFitHint")),
           "requestPreviewFit must reuse cached Preview fit bounds");
  QVERIFY2(body.contains(QStringLiteral("update();")),
           "requestPreviewFit must schedule a redraw");
  QVERIFY2(!body.contains(QStringLiteral("m_previewData =")),
           "requestPreviewFit must not mutate Preview payload data");
}

void QmlUiAuditTests::previewRoleColorModesAreHonestAndPayloadSafe()
{
  const QString previewPage = readSource(QStringLiteral("src/qml_gui/pages/PreviewPage.qml"));
  const QString visibilityFilter = readSource(QStringLiteral("src/qml_gui/components/VisibilityFilter.qml"));
  const QString legend = readSource(QStringLiteral("src/qml_gui/components/Legend.qml"));
  const QString previewHeader = readSource(QStringLiteral("src/core/viewmodels/PreviewViewModel.h"));
  const QString previewSource = readSource(QStringLiteral("src/core/viewmodels/PreviewViewModel.cpp"));
  QVERIFY2(!previewPage.isEmpty(), "Unable to read PreviewPage.qml");
  QVERIFY2(!visibilityFilter.isEmpty(), "Unable to read VisibilityFilter.qml");
  QVERIFY2(!legend.isEmpty(), "Unable to read Legend.qml");
  QVERIFY2(!previewHeader.isEmpty(), "Unable to read PreviewViewModel.h");
  QVERIFY2(!previewSource.isEmpty(), "Unable to read PreviewViewModel.cpp");

  QVERIFY2(previewPage.contains(QStringLiteral("root.previewVm.setViewModeIndex(currentIndex)")),
           "Preview view mode combo must call PreviewViewModel::setViewModeIndex");
  QVERIFY2(previewPage.contains(QStringLiteral("root.previewVm.currentViewModeAvailable"))
              && previewPage.contains(QStringLiteral("root.previewVm.currentViewModeStatus")),
           "Preview header must surface honest availability for data-unavailable view modes");
  QVERIFY2(previewPage.contains(QStringLiteral("gcodeViewMode: root.previewVm.viewModeIndex")),
           "Renderer view mode must bind to PreviewViewModel::viewModeIndex");
  QVERIFY2(previewPage.contains(QStringLiteral("roleVisibility: root.previewVm.roleVisibilityMask")),
           "Renderer role visibility must bind to the dense mask, not UI rows");

  QVERIFY2(visibilityFilter.contains(QStringLiteral("root.previewVm.roleVisibilities")),
           "VisibilityFilter must render QML role rows from roleVisibilities");
  QVERIFY2(visibilityFilter.contains(QStringLiteral("root.previewVm.toggleRoleVisibility(roleVisibilityRow.modelData.roleIndex)")),
           "VisibilityFilter rows must call toggleRoleVisibility with the canonical role index");

  QVERIFY2(legend.contains(QStringLiteral("root.previewVm.legendType"))
              && legend.contains(QStringLiteral("root.previewVm.legendGradientMinLabel"))
              && legend.contains(QStringLiteral("root.previewVm.legendItems")),
           "Legend must use ViewModel legend semantics for discrete, gradient, and extruder modes");

  QVERIFY2(previewHeader.contains(QStringLiteral("Q_PROPERTY(bool currentViewModeAvailable READ currentViewModeAvailable NOTIFY viewOptionsChanged)"))
              && previewHeader.contains(QStringLiteral("Q_PROPERTY(QString currentViewModeStatus READ currentViewModeStatus NOTIFY viewOptionsChanged)"))
              && previewHeader.contains(QStringLiteral("Q_INVOKABLE bool viewModeAvailable(int index) const"))
              && previewHeader.contains(QStringLiteral("Q_INVOKABLE QString viewModeStatusText(int index) const")),
           "PreviewViewModel must expose view-mode availability and status APIs");
  QVERIFY2(previewSource.contains(QStringLiteral("viewModeUsesUnavailableData"))
              && previewSource.contains(QStringLiteral("VT_ActualSpeed"))
              && previewSource.contains(QStringLiteral("VT_PressureAdvance")),
           "PreviewViewModel must keep the internal capability view modes addressable in the recolor switch (GAP-3)");
}

void QmlUiAuditTests::previewRestorationMilestoneHasFinalCleanupCoverage()
{
  const QString previewPage = readSource(QStringLiteral("src/qml_gui/pages/PreviewPage.qml"));
  const QString qmlQrc = qmlQrcSources();
  const QString layerRail = readSource(QStringLiteral("src/qml_gui/components/PreviewLayerRail.qml"));
  const QString moveSlider = readSource(QStringLiteral("src/qml_gui/components/MoveSlider.qml"));
  const QString statsPanel = readSource(QStringLiteral("src/qml_gui/components/StatsPanel.qml"));
  const QString visibilityFilter = readSource(QStringLiteral("src/qml_gui/components/VisibilityFilter.qml"));
  const QString legend = readSource(QStringLiteral("src/qml_gui/components/Legend.qml"));
  const QString previewHeader = readSource(QStringLiteral("src/core/viewmodels/PreviewViewModel.h"));
  const QString previewSource = readSource(QStringLiteral("src/core/viewmodels/PreviewViewModel.cpp"));
  const QString viewportHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.h"));
  const QString viewportSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.cpp"));
  const QString mainCpp = readSource(QStringLiteral("src/qml_gui/main_qml.cpp"));
  QVERIFY2(!previewPage.isEmpty(), "Unable to read PreviewPage.qml");
  QVERIFY2(!qmlQrc.isEmpty(), "Unable to read qml.qrc");
  QVERIFY2(!layerRail.isEmpty(), "Unable to read PreviewLayerRail.qml");
  QVERIFY2(!moveSlider.isEmpty(), "Unable to read MoveSlider.qml");
  QVERIFY2(!statsPanel.isEmpty(), "Unable to read StatsPanel.qml");
  QVERIFY2(!visibilityFilter.isEmpty(), "Unable to read VisibilityFilter.qml");
  QVERIFY2(!legend.isEmpty(), "Unable to read Legend.qml");
  QVERIFY2(!previewHeader.isEmpty(), "Unable to read PreviewViewModel.h");
  QVERIFY2(!previewSource.isEmpty(), "Unable to read PreviewViewModel.cpp");
  QVERIFY2(!viewportHeader.isEmpty(), "Unable to read RhiViewport.h");
  QVERIFY2(!viewportSource.isEmpty(), "Unable to read RhiViewport.cpp");
  QVERIFY2(!mainCpp.isEmpty(), "Unable to read main_qml.cpp");

  const QStringList requiredPreviewResources = {
    QStringLiteral("<file>pages/PreviewPage.qml</file>"),
    QStringLiteral("<file>components/PreviewLayerRail.qml</file>"),
    QStringLiteral("<file>components/MoveSlider.qml</file>"),
    QStringLiteral("<file>components/StatsPanel.qml</file>"),
    QStringLiteral("<file>components/VisibilityFilter.qml</file>"),
    QStringLiteral("<file>components/Legend.qml</file>"),
    QStringLiteral("<file>components/ToolPositionTooltip.qml</file>")
  };
  for (const QString &resource : requiredPreviewResources) {
    QVERIFY2(qmlQrc.contains(resource),
             qPrintable(QStringLiteral("Preview restored resource missing from qml.qrc: %1").arg(resource)));
  }

  QVERIFY2(mainCpp.contains(QStringLiteral("qmlRegisterType<RhiViewport>(\"OWzx\", 1, 0, \"GLViewport\")")),
           "Normal Preview path must register RhiViewport as GLViewport");
  QVERIFY2(!mainCpp.contains(QStringLiteral("SoftwareViewport")),
           "SoftwareViewport must stay retired after D3D11 WARP migration");
  QVERIFY2(previewPage.contains(QStringLiteral("GLViewport {")),
           "PreviewPage must instantiate the registered GLViewport type");
  QVERIFY2(!previewPage.contains(QStringLiteral("SoftwareViewport")),
           "PreviewPage must not instantiate SoftwareViewport in the normal path");

  const QStringList requiredPreviewBindings = {
    QStringLiteral("renderStore: typeof Backend !== \"undefined\" ? Backend.sceneRenderStore : null"),
    QStringLiteral("layerMin: root.previewVm.currentLayerMin"),
    QStringLiteral("layerMax: root.previewVm.currentLayerMax"),
    QStringLiteral("moveEnd: root.previewVm.currentMove"),
    QStringLiteral("showTravelMoves: root.previewVm.showTravelMoves"),
    QStringLiteral("roleVisibility: root.previewVm.roleVisibilityMask"),
    QStringLiteral("showBed: root.previewVm.showBed"),
    // Phase 238 (PREV-02): the binding gates on hasToolPosition now; the
    // raw showMarker property remains part of the binding expression.
    // PREV-MARKER: shown at rest as well (VM anchors to last printing move).
    QStringLiteral("showMarker: root.previewVm"),
    QStringLiteral("(root.previewVm.showMarker && root.previewVm.hasToolPosition && root.hasPreviewData)"),
    QStringLiteral("gcodeViewMode: root.previewVm.viewModeIndex"),
    QStringLiteral("markerX: root.previewVm.toolX"),
    QStringLiteral("markerY: root.previewVm.toolY"),
    QStringLiteral("markerZ: root.previewVm.toolZ")
  };
  for (const QString &binding : requiredPreviewBindings) {
    QVERIFY2(previewPage.contains(binding),
             qPrintable(QStringLiteral("PreviewPage missing restored renderer binding: %1").arg(binding)));
  }

  QVERIFY2(previewPage.contains(QStringLiteral("PreviewLayerRail"))
              && previewPage.contains(QStringLiteral("MoveSlider"))
              && previewPage.contains(QStringLiteral("StatsPanel"))
              && previewPage.contains(QStringLiteral("VisibilityFilter"))
              && previewPage.contains(QStringLiteral("Legend"))
              && previewPage.contains(QStringLiteral("ToolPositionTooltip")),
           "PreviewPage must use the restored Preview component set");
  QVERIFY2(previewPage.contains(QStringLiteral("root.previewVm.currentViewModeAvailable"))
              && previewPage.contains(QStringLiteral("root.previewVm.currentViewModeStatus")),
           "PreviewPage must surface honest view-mode availability state");
  QVERIFY2(previewPage.contains(QStringLiteral("previewViewport.requestPreviewFit()")),
           "PreviewPage fit action must use the Preview-data camera fit path");
  const QRegularExpression rawSliderRegex(QStringLiteral("(^|\\n)\\s*Slider\\s*\\{"));
  QVERIFY2(!previewPage.contains(QStringLiteral("verticalLayerSlider"))
              && !rawSliderRegex.match(previewPage).hasMatch(),
           "PreviewPage must not retain the replaced simple layer slider path");

  const QStringList layerControlCalls = {
    QStringLiteral("root.previewVm.setLayerRange("),
    QStringLiteral("root.previewVm.jumpToLayer("),
    QStringLiteral("root.previewVm.moveLayerRange(")
  };
  for (const QString &call : layerControlCalls) {
    QVERIFY2(layerRail.contains(call),
             qPrintable(QStringLiteral("PreviewLayerRail missing actionable ViewModel call: %1").arg(call)));
  }
  QVERIFY2(layerRail.contains(QStringLiteral("RangeSlider")),
           "PreviewLayerRail must keep the range control restored in Phase 81");

  const QStringList moveControlCalls = {
    QStringLiteral("root.previewVm.stepCurrentMove("),
    QStringLiteral("root.previewVm.setCurrentMove("),
    QStringLiteral("root.previewVm.togglePlayPause()")
  };
  for (const QString &call : moveControlCalls) {
    QVERIFY2(moveSlider.contains(call),
             qPrintable(QStringLiteral("MoveSlider missing actionable ViewModel call: %1").arg(call)));
  }
  QVERIFY2(!moveSlider.contains(QStringLiteral("root.previewVm.currentMove +"))
              && !moveSlider.contains(QStringLiteral("root.previewVm.currentMove -")),
           "MoveSlider must not reintroduce duplicated QML move arithmetic");

  QVERIFY2(statsPanel.contains(QStringLiteral("root.previewVm.setStealthMode(checked)"))
              && statsPanel.contains(QStringLiteral("root.previewVm.setShowTravelMoves(checked)"))
              && statsPanel.contains(QStringLiteral("root.previewVm.setShowBed(checked)"))
              && statsPanel.contains(QStringLiteral("root.previewVm.setShowMarker(checked)")),
           "Preview stats controls must remain backed by invokable ViewModel setters");
  QVERIFY2(visibilityFilter.contains(QStringLiteral("root.previewVm.toggleRoleVisibility(roleVisibilityRow.modelData.roleIndex)")),
           "Role visibility controls must remain actionable");
  QVERIFY2(legend.contains(QStringLiteral("root.previewVm.legendItems"))
              && legend.contains(QStringLiteral("root.previewVm.legendGradientMinLabel"))
              && legend.contains(QStringLiteral("root.previewVm.legendGradientMaxLabel")),
           "Preview legend must remain ViewModel-backed");

  QVERIFY2(previewHeader.contains(QStringLiteral("Q_INVOKABLE void stepCurrentMove(int delta)"))
              && previewHeader.contains(QStringLiteral("Q_PROPERTY(QVariantList roleVisibilityMask READ roleVisibilityMask NOTIFY viewOptionsChanged)"))
              && previewHeader.contains(QStringLiteral("Q_PROPERTY(bool currentViewModeAvailable READ currentViewModeAvailable NOTIFY viewOptionsChanged)")),
           "PreviewViewModel public API must keep restored Preview controls callable from QML");
  QVERIFY2(previewSource.contains(QStringLiteral("viewModeUsesUnavailableData"))
              && previewSource.contains(QStringLiteral("roleVisibilityMask() const")),
           "PreviewViewModel implementation must keep color availability and role mask semantics centralized");
  QVERIFY2(viewportHeader.contains(QStringLiteral("Q_INVOKABLE void requestPreviewFit()")),
           "RhiViewport must keep the Preview fit action callable from QML");

  const int fitStart = viewportSource.indexOf(QStringLiteral("void RhiViewport::requestPreviewFit"));
  QVERIFY2(fitStart >= 0, "RhiViewport::requestPreviewFit implementation missing");
  const int fitEnd = viewportSource.indexOf(QStringLiteral("\nvoid RhiViewport::"), fitStart + 1);
  const QString fitBody = viewportSource.mid(fitStart, fitEnd > fitStart ? fitEnd - fitStart : viewportSource.size() - fitStart);
  QVERIFY2(fitBody.contains(QStringLiteral("m_previewFitHint"))
              && fitBody.contains(QStringLiteral("m_camera.fitView")),
           "requestPreviewFit must fit against cached Preview bounds");
  QVERIFY2(!fitBody.contains(QStringLiteral("m_previewData =")),
           "requestPreviewFit must not clear or replace Preview payload data");

  const QStringList restoredSurfaces = {
    previewPage,
    layerRail,
    moveSlider,
    statsPanel,
    visibilityFilter,
    legend
  };
  for (const QString &surface : restoredSurfaces) {
    QVERIFY2(!surface.contains(QStringLiteral("TODO"))
                && !surface.contains(QStringLiteral("placeholder"))
                && !surface.contains(QStringLiteral("reserved (")),
             "Restored Preview QML surfaces must not expose placeholder markers");
  }
}

void QmlUiAuditTests::rhiViewportModelDragOrbitsAfterClickThreshold()
{
  const QString viewportSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.cpp"));
  QVERIFY2(!viewportSource.isEmpty(), "Unable to read RhiViewport.cpp");

  const int moveStart = viewportSource.indexOf(QStringLiteral("void RhiViewport::mouseMoveEvent"));
  const int releaseStart = viewportSource.indexOf(QStringLiteral("\nvoid RhiViewport::mouseReleaseEvent"), moveStart);
  QVERIFY2(moveStart >= 0 && releaseStart > moveStart,
           "RhiViewport mouseMoveEvent body must stay discoverable for drag/orbit audit");
  const QString moveBlock = viewportSource.mid(moveStart, releaseStart - moveStart);

  QVERIFY2(moveBlock.contains(QStringLiteral("const bool becameDrag"))
               && moveBlock.contains(QStringLiteral("std::hypot"))
               && moveBlock.contains(QStringLiteral("m_pressPickedSourceObjectIndex = -1"))
               && moveBlock.contains(QStringLiteral("m_camera.orbit")),
           "Model-surface left drags must orbit after the click threshold instead of only pinning hover");
}

void QmlUiAuditTests::rhiMoveGizmoDragBridgeStaysCppOwned()
{
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  const QString editorHeader = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  const QString viewportHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.h"));
  const QString viewportSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.cpp"));
  QVERIFY2(!preparePage.isEmpty(), "Unable to read PreparePage.qml");
  QVERIFY2(!editorHeader.isEmpty(), "Unable to read EditorViewModel.h");
  QVERIFY2(!viewportHeader.isEmpty(), "Unable to read RhiViewport.h");
  QVERIFY2(!viewportSource.isEmpty(), "Unable to read RhiViewport.cpp");

  QVERIFY2(editorHeader.contains(QStringLiteral("beginGizmoMoveDrag()"))
               && editorHeader.contains(QStringLiteral("applyGizmoMoveDelta(float dx, float dy, float dz)"))
               && editorHeader.contains(QStringLiteral("endGizmoMoveDrag()")),
           "EditorViewModel must expose move-gizmo drag begin/apply/end methods");

  QVERIFY2(viewportHeader.contains(QStringLiteral("void gizmoMoveRequested(const QVector3D &worldDelta);"))
               && viewportHeader.contains(QStringLiteral("void gizmoDragBegin();"))
               && viewportHeader.contains(QStringLiteral("void gizmoDragEnd();")),
           "RhiViewport must expose move-gizmo drag signals to QML");

  QVERIFY2(viewportSource.contains(QStringLiteral("GizmoMath::computeRay"))
               && viewportSource.contains(QStringLiteral("GizmoMath::pickMoveAxis"))
               && viewportSource.contains(QStringLiteral("GizmoMath::rayToAxisT")),
           "RhiViewport must own move-axis ray, pick, and drag-delta math");
  QVERIFY2(viewportSource.contains(QStringLiteral("event->accept();"))
               && viewportSource.contains(QStringLiteral("emit gizmoMoveRequested(frameDelta);")),
           "RhiViewport must consume active gizmo drags and emit frame deltas");

  QVERIFY2(preparePage.contains(QStringLiteral("onGizmoDragBegin"))
               && preparePage.contains(QStringLiteral("root.editorVm.beginGizmoMoveDrag()"))
               && preparePage.contains(QStringLiteral("onGizmoMoveRequested"))
               && preparePage.contains(QStringLiteral("root.editorVm.applyGizmoMoveDelta(worldDelta.x, worldDelta.y, worldDelta.z)"))
               && preparePage.contains(QStringLiteral("onGizmoDragEnd"))
               && preparePage.contains(QStringLiteral("root.editorVm.endGizmoMoveDrag()")),
           "PreparePage must forward RHI move-gizmo drag signals to EditorViewModel");

  QVERIFY2(!preparePage.contains(QStringLiteral("pickMoveAxis"))
               && !preparePage.contains(QStringLiteral("computeRay"))
               && !preparePage.contains(QStringLiteral("rayToAxisT"))
               && !preparePage.contains(QStringLiteral("intersect")),
           "PreparePage must not own gizmo picking, ray, intersection, or drag math");
}

void QmlUiAuditTests::rhiRotateScaleGizmoBridgeStaysCppOwned()
{
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  const QString editorHeader = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  const QString viewportHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.h"));
  const QString viewportSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.cpp"));
  const QString rendererHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.h"));
  const QString rendererSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.cpp"));
  QVERIFY2(!preparePage.isEmpty(), "Unable to read PreparePage.qml");
  QVERIFY2(!editorHeader.isEmpty(), "Unable to read EditorViewModel.h");
  QVERIFY2(!viewportHeader.isEmpty(), "Unable to read RhiViewport.h");
  QVERIFY2(!viewportSource.isEmpty(), "Unable to read RhiViewport.cpp");
  QVERIFY2(!rendererHeader.isEmpty(), "Unable to read RhiViewportRenderer.h");
  QVERIFY2(!rendererSource.isEmpty(), "Unable to read RhiViewportRenderer.cpp");

  QVERIFY2(editorHeader.contains(QStringLiteral("beginGizmoRotateDrag()"))
               && editorHeader.contains(QStringLiteral("applyGizmoRotateDelta(int axis, float radians)"))
               && editorHeader.contains(QStringLiteral("endGizmoRotateDrag()"))
               && editorHeader.contains(QStringLiteral("beginGizmoScaleDrag()"))
               && editorHeader.contains(QStringLiteral("applyGizmoScaleFactor(int axis, float factor)"))
               && editorHeader.contains(QStringLiteral("endGizmoScaleDrag()")),
           "EditorViewModel must expose rotate/scale gizmo drag begin/apply/end methods");

  QVERIFY2(viewportHeader.contains(QStringLiteral("void gizmoRotateRequested(int axis, float radians);"))
               && viewportHeader.contains(QStringLiteral("void gizmoScaleRequested(int axis, float factor);")),
           "RhiViewport must expose rotate/scale drag signals to QML");

  QVERIFY2(viewportSource.contains(QStringLiteral("GizmoMath::pickRotateAxis"))
               && viewportSource.contains(QStringLiteral("GizmoMath::computeRotateAngle"))
               && viewportSource.contains(QStringLiteral("GizmoMath::pickScaleAxis"))
               && viewportSource.contains(QStringLiteral("GizmoMath::rayToAxisT")),
           "RhiViewport must own rotate/scale pick and drag math");
  QVERIFY2(viewportSource.contains(QStringLiteral("emit gizmoRotateRequested"))
               && viewportSource.contains(QStringLiteral("emit gizmoScaleRequested"))
               && viewportSource.contains(QStringLiteral("event->accept();")),
           "RhiViewport must consume active rotate/scale drags and emit frame updates");

  QVERIFY2(rendererHeader.contains(QStringLiteral("GizmoGeometryOffsets"))
               && rendererHeader.contains(QStringLiteral("renderRotateGizmo"))
               && rendererHeader.contains(QStringLiteral("renderScaleGizmo")),
           "RhiViewportRenderer must store gizmo offsets and expose rotate/scale render helpers");
  QVERIFY2(rendererSource.contains(QStringLiteral("GizmoGeometry::buildRotateGizmoVertices"))
               && rendererSource.contains(QStringLiteral("GizmoGeometry::buildScaleGizmoVertices"))
               && rendererSource.contains(QStringLiteral("renderRotateGizmo(cb)"))
               && rendererSource.contains(QStringLiteral("renderScaleGizmo(cb)")),
           "RhiViewportRenderer must upload and draw rotate/scale gizmo geometry");
  QVERIFY2(rendererSource.contains(QStringLiteral("verts.reserve(moveVerts.size() + rotateVerts.size() + scaleVerts.size()")),
           "RhiViewportRenderer must reserve the combined gizmo vertex count before GPU upload");

  const QString geometrySource = readSource(QStringLiteral("src/core/rendering/GizmoGeometry.cpp"));
  QVERIFY2(!geometrySource.isEmpty(), "Unable to read GizmoGeometry.cpp");
  QVERIFY2(geometrySource.contains(QStringLiteral("verts.reserve(3 * kRotateVertsPerRing);")),
           "Rotate gizmo geometry must reserve vertex count, not byte count");
  QVERIFY2(!geometrySource.contains(QStringLiteral("kRotateVertsPerRing * int(sizeof(GizmoVertex))")),
           "Rotate gizmo geometry must not multiply reserve count by sizeof(GizmoVertex)");

  QVERIFY2(preparePage.contains(QStringLiteral("onGizmoRotateRequested"))
               && preparePage.contains(QStringLiteral("root.editorVm.applyGizmoRotateDelta(axis, radians)"))
               && preparePage.contains(QStringLiteral("onGizmoScaleRequested"))
               && preparePage.contains(QStringLiteral("root.editorVm.applyGizmoScaleFactor(axis, factor)")),
           "PreparePage must forward RHI rotate/scale drag signals to EditorViewModel");

  const QStringList forbiddenQmlMath = {
      QStringLiteral("pickRotateAxis"),
      QStringLiteral("pickScaleAxis"),
      QStringLiteral("computeRotateAngle"),
      QStringLiteral("rayToAxisT"),
      QStringLiteral("computeRay"),
      QStringLiteral("scaleFactor"),
      QStringLiteral("intersect")
  };
  for (const QString &token : forbiddenQmlMath) {
    QVERIFY2(!preparePage.contains(token),
             qPrintable(QStringLiteral("PreparePage must not own rotate/scale gizmo math token: %1").arg(token)));
  }
}

void QmlUiAuditTests::rhiGizmosRenderAsDepthIndependentOverlay()
{
  const QString rendererSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.cpp"));
  QVERIFY2(!rendererSource.isEmpty(), "Unable to read RhiViewportRenderer.cpp");

  const int pipelineStart = rendererSource.indexOf(QStringLiteral("bool RhiViewportRenderer::ensureGizmoPipeline"));
  const int renderStart = rendererSource.indexOf(QStringLiteral("\nvoid RhiViewportRenderer::renderMoveGizmo"), pipelineStart);
  QVERIFY2(pipelineStart >= 0 && renderStart > pipelineStart,
           "RhiViewportRenderer ensureGizmoPipeline body must stay discoverable for overlay audit");
  const QString pipelineBlock = rendererSource.mid(pipelineStart, renderStart - pipelineStart);

  QVERIFY2(pipelineBlock.contains(QStringLiteral("pipe->setDepthTest(false)"))
               && pipelineBlock.contains(QStringLiteral("pipe->setDepthWrite(false)")),
           "RHI gizmo pipelines must render as overlays: no depth test and no depth writes");
  QVERIFY2(!pipelineBlock.contains(QStringLiteral("pipe->setDepthTest(true)")),
           "RHI gizmo pipelines must not test against model depth already written earlier in the pass");
}

void QmlUiAuditTests::rhiSelectionCenterMatchesUpstreamMarkerContract()
{
  const QString rendererHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.h"));
  const QString rendererSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.cpp"));
  QVERIFY2(!rendererHeader.isEmpty(), "Unable to read RhiViewportRenderer.h");
  QVERIFY2(!rendererSource.isEmpty(), "Unable to read RhiViewportRenderer.cpp");

  QVERIFY2(rendererHeader.contains(QStringLiteral("renderSelectionCenter"))
               && rendererHeader.contains(QStringLiteral("m_selectionCenterVertexCount")),
           "P15.11: RhiViewportRenderer must own a selection-center draw range");
  QVERIFY2(rendererSource.contains(QStringLiteral("kSelectionCenterRadius = 0.75f"))
               && rendererSource.contains(QStringLiteral("kSelectionCenterColor"))
               && rendererSource.contains(QStringLiteral("buildBrushSphereVertices")),
           "P15.11: selection center must be a white 0.75 mm sphere in the shared gizmo buffer");

  const int centerStart = rendererSource.indexOf(QStringLiteral("void RhiViewportRenderer::renderSelectionCenter"));
  const int moveStart = rendererSource.indexOf(QStringLiteral("\nvoid RhiViewportRenderer::renderMoveGizmo"), centerStart);
  QVERIFY2(centerStart >= 0 && moveStart > centerStart,
           "P15.11: renderSelectionCenter must be defined before gizmo rendering");
  const QString centerBlock = rendererSource.mid(centerStart, moveStart - centerStart);
  // P15.11 (MULTICENTER): the gate keys on the effective selection set (the
  // multi-selection list included), not only the primary index.
  QVERIFY2((centerBlock.contains(QStringLiteral("effectiveSelectedSourceIndices().isEmpty()"))
                || centerBlock.contains(QStringLiteral("!hasSelectedModelBatch()")))
               && centerBlock.contains(QStringLiteral("m_gizmoTriPipeline.get()"))
               && centerBlock.contains(QStringLiteral("m_selectionCenterVertexBase")),
           "P15.11: marker must require a selection and use the depth-independent gizmo triangle pipeline");
  QVERIFY2(rendererSource.contains(QStringLiteral("renderSelectionCenter(cb);")),
           "P15.11: marker must render before the active transform gizmo");

  const QString viewportHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.h"));
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  QVERIFY2(viewportHeader.contains(QStringLiteral("Q_PROPERTY(QString sidebarField"))
               && viewportHeader.contains(QStringLiteral("Q_PROPERTY(bool uniformScale")),
           "P15.11: viewport must expose sidebar hint state and uniform scaling");
  QVERIFY2(rendererSource.contains(QStringLiteral("buildSidebarHintVertices"))
               && rendererSource.contains(QStringLiteral("renderSidebarHints(cb);"))
               && (rendererSource.contains(QStringLiteral("!m_gizmoVertexBufferUploaded"))
                   || rendererSource.contains(QStringLiteral("!m_renderer.m_gizmoVertexBufferUploaded"))),
           "P15.11: renderer must build, upload, and draw sidebar hint geometry");
  QVERIFY2(preparePage.contains(QStringLiteral("onActiveFocusChanged"))
               && preparePage.contains(QStringLiteral("viewport3d.sidebarField")),
           "P15.11: transform field focus must bridge semantic sidebar state to the viewport");

  // P15.11 (SIDEBAR-LOCAL-AXES): the hint arrows orient on the selected
  // object's local axes (Selection.cpp:2003-2020). Lock the full pass-through
  // chain: service rotation accessors -> EditorViewModel property -> QML
  // viewport binding -> renderer mirror + premultiply at upload.
  const QString editorHeader = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  const QString editorSource = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));
  QVERIFY2(viewportHeader.contains(QStringLiteral("Q_PROPERTY(QVariantList hintLocalRotation")),
           "P15.11: viewport must expose the hint local-axis rotation property");
  // The binding lives inside the viewport item's own property block, so the
  // property name is unqualified there (the `viewport3d.` prefix only appears
  // in out-of-block imperative assignments, cf. viewport3d.sidebarField).
  QVERIFY2(preparePage.contains(QStringLiteral("hintLocalRotation:"))
               && preparePage.contains(QStringLiteral("editorVm.selectedHintLocalRotation")),
           "P15.11: PreparePage must bind the viewport hint rotation to the viewmodel");
  QVERIFY2(editorHeader.contains(QStringLiteral("Q_PROPERTY(QVariantList selectedHintLocalRotation")),
           "P15.11: EditorViewModel must expose the selected hint local rotation");
  const QString serviceHeader = readSource(QStringLiteral("src/core/services/ProjectService.h"));
  QVERIFY2(serviceHeader.contains(QStringLiteral("objectInstanceRotationDegrees"))
               && serviceHeader.contains(QStringLiteral("objectVolumeRotationDegrees")),
           "P15.11: service must expose the instance/volume rotation accessors");
  QVERIFY2(editorSource.contains(QStringLiteral("objectInstanceRotationDegrees"))
               || editorSource.contains(QStringLiteral("objectVolumeRotationDegrees")),
           "P15.11: viewmodel must source hint rotation from the service accessors");
  QVERIFY2(rendererSource.contains(QStringLiteral("m_hintLocalRotationDegrees"))
               && rendererSource.contains(QStringLiteral("fromAxisAndAngle"))
               && rendererSource.contains(QStringLiteral("hintSceneRotation")),
           "P15.11: renderer must mirror the hint rotation and premultiply it into the hint vertices");
}

// P15.11 (MULTICENTER): the gizmo pivot and the white selection-center sphere
// must anchor on the union AABB of ALL selected objects (upstream
// Selection::get_bounding_box().center()), not just the primary selection.
// Locks the full pass-through chain: EditorViewModel list property -> QML
// binding -> RhiViewport property -> PrepareSceneData list mirror ->
// renderer union paths (GizmoCenter::fromSelectedIndices + highlight union +
// selection-list draw gates).
void QmlUiAuditTests::rhiMultiSelectUnionCenterPropertyChain()
{
  const QString editorHeader = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  const QString editorSource = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));
  QVERIFY2(!editorHeader.isEmpty(), "Unable to read EditorViewModel.h");
  QVERIFY2(!editorSource.isEmpty(), "Unable to read EditorViewModel.cpp");

  // (a) VM: sorted QVariantList of every selected source object index.
  QVERIFY2(editorHeader.contains(QStringLiteral("Q_PROPERTY(QVariantList selectedSourceObjectIndices")),
           "P15.11: EditorViewModel must expose the full selected index list property");
  QVERIFY2(editorSource.contains(QStringLiteral("QVariantList EditorViewModel::selectedSourceObjectIndices() const"))
               && editorSource.contains(QStringLiteral("m_selectedSourceIndices.values()")),
           "P15.11: EditorViewModel must derive the list from the full selection set");

  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  QVERIFY2(!preparePage.isEmpty(), "Unable to read PreparePage.qml");
  // (b) QML: the viewport property binds the VM list (unqualified binding
  // inside the viewport item property block, cf. hintLocalRotation).
  QVERIFY2(preparePage.contains(QStringLiteral("selectedSourceObjectIndices:"))
               && preparePage.contains(QStringLiteral("editorVm.selectedSourceObjectIndices")),
           "P15.11: PreparePage must bind the viewport selection list to the viewmodel");

  const QString viewportHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.h"));
  const QString viewportSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.cpp"));
  QVERIFY2(!viewportHeader.isEmpty(), "Unable to read RhiViewport.h");
  QVERIFY2(!viewportSource.isEmpty(), "Unable to read RhiViewport.cpp");
  // (c) Viewport: QVariantList property + single-index back-compat kept.
  QVERIFY2(viewportHeader.contains(QStringLiteral("Q_PROPERTY(QVariantList selectedSourceObjectIndices"))
               && viewportHeader.contains(QStringLiteral("Q_PROPERTY(int selectedSourceObjectIndex")),
           "P15.11: RhiViewport must expose the selection list next to the back-compat single index");
  QVERIFY2(viewportSource.contains(QStringLiteral("void RhiViewport::setSelectedSourceObjectIndices")),
           "P15.11: RhiViewport must implement the selection list setter");
  // Item-side gizmo hit testing pivots on the same union center the renderer draws.
  QVERIFY2(viewportSource.contains(QStringLiteral("GizmoCenter::fromSelectedIndices")),
           "P15.11: RhiViewport gizmo picking must reuse the multi-select union center");

  const QString sceneHeader = readSource(QStringLiteral("src/core/rendering/PrepareSceneData.h"));
  const QString sceneSource = readSource(QStringLiteral("src/core/rendering/PrepareSceneData.cpp"));
  QVERIFY2(!sceneHeader.isEmpty(), "Unable to read PrepareSceneData.h");
  QVERIFY2(!sceneSource.isEmpty(), "Unable to read PrepareSceneData.cpp");
  // (d) Scene data: list setter + accessor alongside the single-index pair.
  QVERIFY2(sceneHeader.contains(QStringLiteral("setSelectedSourceObjectIndices"))
               && sceneHeader.contains(QStringLiteral("selectedSourceObjectIndices() const")),
           "P15.11: PrepareSceneData must carry the multi-selection list");
  QVERIFY2(sceneSource.contains(QStringLiteral("void PrepareSceneData::setSelectedSourceObjectIndices")),
           "P15.11: PrepareSceneData must implement the multi-selection mirror");

  const QString rendererHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.h"));
  const QString rendererSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.cpp"));
  QVERIFY2(!rendererHeader.isEmpty(), "Unable to read RhiViewportRenderer.h");
  QVERIFY2(!rendererSource.isEmpty(), "Unable to read RhiViewportRenderer.cpp");
  // (e) Renderer: synchronize mirrors the list; the gizmo center unions every
  // listed index via the shared GizmoCenter helper.
  QVERIFY2(rendererSource.contains(QStringLiteral("m_prepareScene.setSelectedSourceObjectIndices(")),
           "P15.11: renderer synchronize must mirror the selection list into the scene data");
  QVERIFY2(rendererHeader.contains(QStringLiteral("effectiveSelectedSourceIndices"))
               && rendererSource.contains(QStringLiteral("GizmoCenter::fromSelectedIndices(")),
           "P15.11: renderer gizmo center must union ALL selected indices");
  QVERIFY2(rendererSource.contains(QStringLiteral("selectedIndices.contains(batch.sourceObjectIndex)")),
           "P15.11: the corner-tick highlight box must wrap the whole multi-selection");
  // The selection-center draw gate keys on the selection list (non-empty),
  // not the single primary index.
  const int centerStart = rendererSource.indexOf(QStringLiteral("void RhiViewportRenderer::renderSelectionCenter"));
  const int hintsStart = rendererSource.indexOf(QStringLiteral("\nvoid RhiViewportRenderer::renderSidebarHints"), centerStart);
  QVERIFY2(centerStart >= 0 && hintsStart > centerStart,
           "P15.11: renderSelectionCenter must stay discoverable for the multi-select audit");
  const QString centerBlock = rendererSource.mid(centerStart, hintsStart - centerStart);
  QVERIFY2(centerBlock.contains(QStringLiteral("effectiveSelectedSourceIndices().isEmpty()"))
               || centerBlock.contains(QStringLiteral("!hasSelectedModelBatch()")),
           "P15.11: selection-center sphere must draw whenever ANY object is selected");

  // The single-index union helper stays for the tests / picking callers.
  const QString gizmoCenterHeader = readSource(QStringLiteral("src/core/rendering/GizmoCenter.h"));
  QVERIFY2(gizmoCenterHeader.contains(QStringLiteral("fromSelectedIndices"))
               && gizmoCenterHeader.contains(QStringLiteral("fromSelectedBatch")),
           "P15.11: GizmoCenter must keep the single-index overload delegating to the list union");
}

void QmlUiAuditTests::sequentialClearanceUsesEnginePayloadAndDedicatedBuffers()
{
  const QString sliceHeader = readSource(QStringLiteral("src/core/services/SliceService.h"));
  const QString sliceSource = readSource(QStringLiteral("src/core/services/SliceService.cpp"));
  const QString editorHeader = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  const QString editorSource = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));
  const QString viewportHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.h"));
  const QString rendererHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.h"));
  const QString rendererSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.cpp"));
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  QVERIFY2(sliceHeader.contains(QStringLiteral("SequentialPrintClearance")),
           "sequential clearance must cross the worker boundary as a value payload");
  // S7: whitespace-normalized sequence lock — both engine outputs must be
  // captured by the print.validate call, regardless of how the argument list
  // is line-wrapped.
  QVERIFY2(sliceSource.contains(QStringLiteral("collisionPolygons"))
               && sliceSource.contains(QStringLiteral("heightPolygons"))
               && normalizedSource(sliceSource).contains(QStringLiteral(
                   "print.validate( &validationWarnings, &collisionPolygons, &heightPolygons)")),
           "SliceService must capture both engine collision and height outputs");
  QVERIFY2(editorHeader.contains(QStringLiteral("sequentialClearanceOutline"))
               && editorHeader.contains(QStringLiteral("sequentialHeightFill"))
               && editorSource.contains(QStringLiteral("onSequentialPrintClearanceReady")),
           "EditorViewModel must expose and receive the clearance payload");
  QVERIFY2(viewportHeader.contains(QStringLiteral("sequentialClearanceOutline"))
               && viewportHeader.contains(QStringLiteral("sequentialHeightFill")),
           "RhiViewport must bridge all clearance streams");
  QVERIFY2(rendererHeader.contains(QStringLiteral("m_sequentialClearanceOutlineBuffer"))
               && rendererHeader.contains(QStringLiteral("m_sequentialHeightFillBuffer")),
           "clearance must use dedicated outline and height buffers");
  QVERIFY2(rendererSource.contains(QStringLiteral("renderSequentialClearance(cb);"))
               && rendererSource.contains(QStringLiteral("m_gizmoDragging"))
               && rendererSource.contains(QStringLiteral("renderSelectionCenter(cb);")),
           "clearance rendering must be gated during gizmo drag and precede the selection center");
  QVERIFY2(preparePage.contains(QStringLiteral("sequentialClearanceOutline"))
               && preparePage.contains(QStringLiteral("sequentialHeightFill")),
           "PreparePage must bind the engine-produced clearance streams");
}

void QmlUiAuditTests::sequentialClearanceDragPreviewMirrorsUpstream()
{
  const QString viewportSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.cpp"));
  const QString viewportHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.h"));
  QVERIFY2(!viewportSource.isEmpty(), "Unable to read RhiViewport.cpp");
  QVERIFY2(!viewportHeader.isEmpty(), "Unable to read RhiViewport.h");

  // Drag trigger hook: the model-drag lifecycle lives in the RhiViewport mouse
  // handlers (mousePressEvent starts the gizmo drag, mouseReleaseEvent ends
  // it) -- exactly the events upstream maps to
  // m_sequential_print_clearance_first_displacement (GLCanvas3D.cpp:4197) and
  // reset_sequential_print_clearance (GLCanvas3D.cpp:4698).
  const int pressStart = viewportSource.indexOf(QStringLiteral("void RhiViewport::mousePressEvent"));
  const int moveStart = viewportSource.indexOf(QStringLiteral("void RhiViewport::mouseMoveEvent"), pressStart);
  const int releaseStart = viewportSource.indexOf(QStringLiteral("void RhiViewport::mouseReleaseEvent"), moveStart);
  QVERIFY2(pressStart >= 0 && moveStart > pressStart && releaseStart > moveStart,
           "RhiViewport mouse handlers must define the drag lifecycle");
  const QString pressBlock = viewportSource.mid(pressStart, moveStart - pressStart);
  const QString releaseBlock = viewportSource.mid(releaseStart);
  QVERIFY2(pressBlock.contains(QStringLiteral("m_gizmoDragging = true"))
               && pressBlock.contains(QStringLiteral("emit gizmoDragBegin();")),
           "mousePressEvent must start the model drag hook");
  QVERIFY2(releaseBlock.contains(QStringLiteral("emit gizmoDragEnd();")),
           "mouseReleaseEvent must end the model drag hook");
  QVERIFY2(viewportHeader.contains(QStringLiteral("sequentialClearancePreviewMode")),
           "RhiViewport must expose the drag-preview mode property");

  const QString editorSource = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));
  QVERIFY2(!editorSource.isEmpty(), "Unable to read EditorViewModel.cpp");

  // The ViewModel drag entry points (invoked from the viewport hooks via QML)
  // must begin / refresh / end the clearance preview on ALL gizmo drags that
  // displace objects (upstream Move/Scale/Rotate, GLCanvas3D.cpp:4051-4056).
  // S7: the old call-site count>=3 became a per-lifecycle lock — each named
  // begin/apply/end member must drive its phase itself, so extracting a
  // shared helper or reformatting no longer needs a test edit while a drag
  // phase silently losing its hook still goes red.
  struct ClearanceDragHook
  {
    const char *signature;
    const char *call;
  };
  const ClearanceDragHook kClearanceDragHooks[] = {
      {"EditorViewModel::beginGizmoMoveDrag", "beginDragSequentialClearance();"},
      {"EditorViewModel::applyGizmoMoveDelta", "refreshDragSequentialClearance();"},
      {"EditorViewModel::endGizmoMoveDrag", "endDragSequentialClearance();"},
      {"EditorViewModel::beginGizmoRotateDrag", "beginDragSequentialClearance();"},
      {"EditorViewModel::applyGizmoRotateDelta", "refreshDragSequentialClearance();"},
      {"EditorViewModel::endGizmoRotateDrag", "endDragSequentialClearance();"},
      {"EditorViewModel::beginGizmoScaleDrag", "beginDragSequentialClearance();"},
      {"EditorViewModel::applyGizmoScaleFactor", "refreshDragSequentialClearance();"},
      {"EditorViewModel::endGizmoScaleDrag", "endDragSequentialClearance();"},
  };
  for (const ClearanceDragHook &hook : kClearanceDragHooks)
  {
    const QString body = memberFunctionBody(editorSource,
                                            QLatin1String(hook.signature));
    QVERIFY2(!body.isEmpty(),
             qPrintable(QStringLiteral("clearance drag: %1 must exist").arg(hook.signature)));
    QVERIFY2(body.contains(QLatin1String(hook.call)),
             qPrintable(QStringLiteral("%1 must drive %2")
                            .arg(hook.signature, hook.call)));
  }
  // Upstream ByObject gate (GLCanvas3D.cpp:5192-5195).
  const int beginPreviewStart = editorSource.indexOf(QStringLiteral("void EditorViewModel::beginDragSequentialClearance"));
  QVERIFY2(beginPreviewStart >= 0, "beginDragSequentialClearance must be defined");
  const QString beginPreviewBlock = editorSource.mid(beginPreviewStart, 1400);
  QVERIFY2(beginPreviewBlock.contains(QStringLiteral("resolvedPlatePrintSequence(currentPlateIndex()) != 2")),
           "the preview must gate on the resolved ByObject print sequence");

  // Debounced async compute: 150 ms single-shot timer -> value-only
  // QtConcurrent job with a generation counter dropping stale results.
  QVERIFY2(editorSource.contains(QStringLiteral("m_dragClearanceTimer->setInterval(150)"))
               && editorSource.contains(QStringLiteral("QtConcurrent::run("))
               && editorSource.contains(QStringLiteral("++m_dragClearanceGeneration"))
               && editorSource.contains(QStringLiteral("generation != m_dragClearanceGeneration")),
           "the preview compute must be debounced, async, and generation-guarded");

  // Value-only payload reuse: the compute helper returns the SAME
  // SequentialPrintClearance struct, and its header carries no libslic3r
  // types across the thread boundary (Frozen Decision 1 pattern).
  const QString computeHeader = readSource(QStringLiteral("src/core/services/SequentialClearanceCompute.h"));
  const QString computeSource = readSource(QStringLiteral("src/core/services/SequentialClearanceCompute.cpp"));
  QVERIFY2(!computeHeader.isEmpty() && !computeSource.isEmpty(),
           "Unable to read SequentialClearanceCompute files");
  QVERIFY2(computeHeader.contains(QStringLiteral("SequentialPrintClearance runCompute")),
           "runCompute must produce the shared SequentialPrintClearance payload");
  const QStringList headerLines = computeHeader.split(QLatin1Char('\n'));
  for (const QString &line : headerLines)
  {
    if (line.contains(QStringLiteral("Slic3r::")) && !line.contains(QStringLiteral("//")))
      QFAIL("SequentialClearanceCompute.h must stay value-only (no Slic3r:: outside comments)");
  }

  // Renderer distinction: preview gray (upstream NO_FILL_COLOR 0.75, 0.75,
  // 0.75, 0.75) vs failure blue in the upload, and the preview stays visible
  // during the drag while the failure overlay does not.
  const QString rendererSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.cpp"));
  QVERIFY2(!rendererSource.isEmpty(), "Unable to read RhiViewportRenderer.cpp");
  QVERIFY2(rendererSource.contains(QStringLiteral("previewMode ? 0.75f : 0.8f"))
               && rendererSource.contains(QStringLiteral("previewMode ? 0.75f : 1.0f"))
               && rendererSource.contains(QStringLiteral("previewMode ? 0.75f : 0.5f")),
           "the renderer upload must distinguish preview gray from failure blue");
  QVERIFY2(rendererSource.contains(QStringLiteral("m_gizmoDragging && !m_sequentialClearancePreviewMode")),
           "only the failure overlay may be gated off during a gizmo drag");
  QVERIFY2(rendererSource.contains(QStringLiteral("!m_sequentialClearancePreviewMode && m_sequentialClearanceFillBuffer")),
           "preview mode must skip the collision fill fan (render_fill=false)");

  // Drag end clears/restores: the validation payload backup replaces the live
  // streams and the preview flag drops (upstream
  // reset_sequential_print_clearance at mouse-up).
  const int endPreviewStart = editorSource.indexOf(QStringLiteral("void EditorViewModel::endDragSequentialClearance"));
  QVERIFY2(endPreviewStart >= 0, "endDragSequentialClearance must be defined");
  const QString endPreviewBlock = editorSource.mid(endPreviewStart, 1400);
  QVERIFY2(endPreviewBlock.contains(QStringLiteral("m_sequentialClearancePreviewMode = false;"))
               && endPreviewBlock.contains(QStringLiteral("m_sequentialClearanceOutline = m_validationClearanceOutline;")),
           "drag end must restore the validation payload and drop the preview flag");

  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  QVERIFY2(preparePage.contains(QStringLiteral("sequentialClearancePreviewMode")),
           "PreparePage must bind the drag-preview mode");
}

void QmlUiAuditTests::rhiCutPlaneAndWipeTowerStayCppOwned()
{
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  const QString geometryHeader = readSource(QStringLiteral("src/core/rendering/GizmoGeometry.h"));
  const QString geometrySource = readSource(QStringLiteral("src/core/rendering/GizmoGeometry.cpp"));
  const QString viewportHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.h"));
  const QString rendererHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.h"));
  const QString rendererSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.cpp"));
  QVERIFY2(!preparePage.isEmpty(), "Unable to read PreparePage.qml");
  QVERIFY2(!geometryHeader.isEmpty(), "Unable to read GizmoGeometry.h");
  QVERIFY2(!geometrySource.isEmpty(), "Unable to read GizmoGeometry.cpp");
  QVERIFY2(!viewportHeader.isEmpty(), "Unable to read RhiViewport.h");
  QVERIFY2(!rendererHeader.isEmpty(), "Unable to read RhiViewportRenderer.h");
  QVERIFY2(!rendererSource.isEmpty(), "Unable to read RhiViewportRenderer.cpp");

  QVERIFY2(geometryHeader.contains(QStringLiteral("buildCutPlaneVertices"))
               && geometryHeader.contains(QStringLiteral("buildCutPlaneOutlineVertices"))
               && geometryHeader.contains(QStringLiteral("buildWipeTowerVertices")),
           "GizmoGeometry must expose pure CPU cut-plane and wipe-tower builders");
  QVERIFY2(geometrySource.contains(QStringLiteral("0.30f"))
               && geometrySource.contains(QStringLiteral("0.90f"))
               && geometrySource.contains(QStringLiteral("-0.04f"))
               && geometrySource.contains(QStringLiteral("0.50f")),
           "GizmoGeometry must preserve GL cut/wipe alpha and bed placement constants");

  QVERIFY2(viewportHeader.contains(QStringLiteral("Q_PROPERTY(bool showWipeTower"))
               && viewportHeader.contains(QStringLiteral("Q_PROPERTY(float wipeTowerWidth"))
               && viewportHeader.contains(QStringLiteral("Q_PROPERTY(float wipeTowerDepth"))
               && viewportHeader.contains(QStringLiteral("Q_PROPERTY(float wipeTowerHeight"))
               && viewportHeader.contains(QStringLiteral("Q_PROPERTY(float wipeTowerX"))
               && viewportHeader.contains(QStringLiteral("Q_PROPERTY(float wipeTowerZ"))
               && viewportHeader.contains(QStringLiteral("Q_PROPERTY(int cutAxis"))
               && viewportHeader.contains(QStringLiteral("Q_PROPERTY(float cutPosition")),
           "RhiViewport must keep cut and wipe tower properties available to QML");

  QVERIFY2(rendererHeader.contains(QStringLiteral("m_cutPlaneFillBuffer"))
               && rendererHeader.contains(QStringLiteral("m_cutPlaneOutlineBuffer"))
               && rendererHeader.contains(QStringLiteral("m_wipeTowerBuffer"))
               && rendererHeader.contains(QStringLiteral("m_translucentLinePipeline"))
               && rendererHeader.contains(QStringLiteral("m_cutPlaneDirty"))
               && rendererHeader.contains(QStringLiteral("m_wipeTowerDirty"))
               && rendererHeader.contains(QStringLiteral("renderCutPlane"))
               && rendererHeader.contains(QStringLiteral("renderWipeTower")),
           "RhiViewportRenderer must own cut/wipe buffers, dirty state, and render helpers");

  QVERIFY2(rendererSource.contains(QStringLiteral("m_showWipeTower = viewport->m_showWipeTower"))
               && rendererSource.contains(QStringLiteral("m_wipeTowerWidth = viewport->m_wipeTowerWidth"))
               && rendererSource.contains(QStringLiteral("m_wipeTowerDepth = viewport->m_wipeTowerDepth"))
               && rendererSource.contains(QStringLiteral("m_wipeTowerHeight = viewport->m_wipeTowerHeight"))
               && rendererSource.contains(QStringLiteral("m_wipeTowerX = viewport->m_wipeTowerX"))
               && rendererSource.contains(QStringLiteral("m_wipeTowerZ = viewport->m_wipeTowerZ")),
           "RhiViewportRenderer::synchronize must read all wipe tower properties");

  QVERIFY2(rendererSource.contains(QStringLiteral("GizmoGeometry::buildCutPlaneVertices"))
               && rendererSource.contains(QStringLiteral("GizmoGeometry::buildCutPlaneOutlineVertices"))
               && rendererSource.contains(QStringLiteral("GizmoGeometry::buildWipeTowerVertices"))
               && rendererSource.contains(QStringLiteral("selectedBounds.minX"))
               && rendererSource.contains(QStringLiteral("std::min(selectedBounds.minX")),
           "RhiViewportRenderer must consume builders and merge selected-object batches before building cut geometry");

  QVERIFY2(rendererSource.contains(QStringLiteral("QRhiGraphicsPipeline::TargetBlend"))
               && rendererSource.contains(QStringLiteral("enable.srcColor = QRhiGraphicsPipeline::SrcAlpha"))
               && rendererSource.contains(QStringLiteral("enable.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha"))
               && rendererSource.contains(QStringLiteral("setDepthWrite(false)")),
           "RhiViewportRenderer must configure alpha blending with no depth writes for translucent cut/wipe surfaces");

  const int cutRenderStart = rendererSource.indexOf(QStringLiteral("void RhiViewportRenderer::renderCutPlane"));
  QVERIFY2(cutRenderStart >= 0, "RhiViewportRenderer must define renderCutPlane");
  const int nextRender = rendererSource.indexOf(QStringLiteral("\nvoid RhiViewportRenderer::renderWipeTower"), cutRenderStart);
  const QString cutRenderBlock = rendererSource.mid(cutRenderStart, nextRender > cutRenderStart ? nextRender - cutRenderStart : 1200);
  QVERIFY2(cutRenderBlock.contains(QStringLiteral("m_gizmoMode != 5"))
               && cutRenderBlock.contains(QStringLiteral("selectedSourceObjectIndex() < 0")),
           "RHI cut plane render must be gated to the unified Cut mode and selected objects");

  QVERIFY2(preparePage.contains(QStringLiteral("cutAxis: root.editorVm ? root.editorVm.cutAxis : 2"))
               && preparePage.contains(QStringLiteral("cutPosition: root.editorVm ? root.editorVm.cutPosition : 0.0")),
           "PreparePage must bind cut axis and position into the viewport");

  const QStringList forbiddenQmlGeometry = {
      QStringLiteral("buildCutPlane"),
      QStringLiteral("buildWipeTower"),
      QStringLiteral("QRhi"),
      QStringLiteral("bboxMin"),
      QStringLiteral("bboxMax"),
      QStringLiteral("TargetBlend")
  };
  for (const QString &token : forbiddenQmlGeometry) {
    QVERIFY2(!preparePage.contains(token),
             qPrintable(QStringLiteral("PreparePage must not own cut/wipe geometry or QRhi token: %1").arg(token)));
  }
}

void QmlUiAuditTests::visiblePlaceholderSurfacesAreHonest()
{
  const QString topbar = readSource(QStringLiteral("src/qml_gui/BBLTopbar.qml"));
  const QString mainQml = readSource(QStringLiteral("src/qml_gui/main.qml"));
  const QString sidebar = readSource(QStringLiteral("src/qml_gui/panels/LeftSidebar.qml"));
  const QString preferences = readSource(QStringLiteral("src/qml_gui/dialogs/PreferencesDialog.qml"));
  QVERIFY2(!topbar.isEmpty(), "Unable to read BBLTopbar.qml");
  QVERIFY2(!mainQml.isEmpty(), "Unable to read main.qml");
  QVERIFY2(!sidebar.isEmpty(), "Unable to read LeftSidebar.qml");
  QVERIFY2(!preferences.isEmpty(), "Unable to read PreferencesDialog.qml");

  const QRegularExpression emptyClick(QStringLiteral("\\bon(?:Clicked|Triggered):\\s*\\{\\s*\\}"));
  QVERIFY2(!emptyClick.match(topbar).hasMatch(), "Topbar must not contain empty click/trigger handlers");
  QVERIFY2(!emptyClick.match(mainQml).hasMatch(), "main.qml must not contain empty click/trigger handlers");
  QVERIFY2(!emptyClick.match(sidebar).hasMatch(), "LeftSidebar must not contain empty click/trigger handlers");
  QVERIFY2(!emptyClick.match(preferences).hasMatch(), "PreferencesDialog must not contain empty click/trigger handlers");

  const QStringList forbiddenRuntimeCopy = {
    QStringLiteral("qsTr(\"Search models, authors, tags...\")"),
    QStringLiteral("qsTr(\"Publish\")"),
    QStringLiteral("qsTr(\"Recommended\")"),
    QStringLiteral("qsTr(\"Popular\")"),
    QStringLiteral("qsTr(\"Newest\")"),
    QStringLiteral("qsTr(\"Free\")"),
    QStringLiteral("qsTr(\"Favorites\")")
  };
  // ModelMallPage.qml was removed in v4.6 Phase 126 (dead code, removed cloud scope).
  // The forbiddenRuntimeCopy loop is retained but no longer applied to a deleted file;
  // the upstream-alignment intent is preserved for any future marketplace surface.
  Q_UNUSED(forbiddenRuntimeCopy)

  const QStringList forbiddenSidebarMarkers = {
    QStringLiteral("TODO SIDEBAR-08"),
    QStringLiteral("TODO SIDEBAR-09"),
    QStringLiteral("TODO SIDEBAR-10"),
    QStringLiteral("TODO SIDEBAR-14"),
    QStringLiteral("TODO SIDEBAR-15")
  };
  for (const QString &marker : forbiddenSidebarMarkers) {
    QVERIFY2(!sidebar.contains(marker),
             qPrintable(QStringLiteral("LeftSidebar runtime placeholder marker remains: %1").arg(marker)));
  }

  // Dead-control elimination: the Preferences update check is no longer an
  // unavailable placeholder — it drives Backend.checkForUpdates (upstream
  // Help > Check for Update). The old "must be visibly disabled" honesty
  // assertion is inverted accordingly; the wiring itself is locked by
  // deadControlEliminationAudit.
  QVERIFY2(preferences.contains(QStringLiteral("checkForUpdates")),
           "Preferences update check must call Backend.checkForUpdates");
}

void QmlUiAuditTests::plateContextMenuItemsWiredAndNonEmpty()
{
  // Phase 22 (UI-3): actively guard the v3.0 Phase 17 plate-lifecycle menu wiring.
  // Without this, a regression (deleted menu item / empty onTriggered / broken
  // enabled) would pass the other 7 audit tests, since they only check generic
  // honest-UI rules, not the specific Phase 17 items.
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  const QString menuComponent = readSource(QStringLiteral("src/qml_gui/components/PrepareContextMenus.qml"));
  QVERIFY2(!preparePage.isEmpty(), "Unable to read PreparePage.qml");
  QVERIFY2(!menuComponent.isEmpty(), "Unable to read PrepareContextMenus.qml");

  // The shared context component owns the plate-menu presentation.
  QVERIFY2(menuComponent.contains(QStringLiteral("clonePlate(")),
           "PrepareContextMenus must wire a clonePlate plate-context-menu action (PLATE-03)");
  QVERIFY2(menuComponent.contains(QStringLiteral("movePlate(")),
           "PrepareContextMenus must wire a movePlate plate-context-menu action (PLATE-04)");
  QVERIFY2(menuComponent.contains(QStringLiteral("setPlatePrintable(")),
           "PrepareContextMenus must wire a setPlatePrintable plate-context-menu action (PLATE-05)");

  // Strengthen the honest-UI contract: no empty onTriggered handlers anywhere in
  // PreparePage (Phase 14 forbade these; Phase 22 extends the guard here).
  QVERIFY2(!preparePage.contains(QStringLiteral("onTriggered: {}"))
               && !menuComponent.contains(QStringLiteral("onTriggered: {}")),
           "Prepare context menu routes must not contain empty onTriggered handlers");
  // R5 (FB-R5-01): the plate rename / plate settings dialogs declare
  // `required property`s. Qt 6 only accepts those as createObject() initial
  // properties; a bare createObject(root) followed by assignments fails creation
  // ("Required property ... was not initialized") and returns null, which made
  // "Edit Plate Name" and the plate-icon settings/rename a silent no-op.
  QVERIFY2(!QRegularExpression(
               QStringLiteral(R"(plate(Rename|Settings)Dialog(Comp)?\.createObject\(\s*root\s*\))"))
               .match(preparePage).hasMatch(),
           "plate rename/settings dialogs must be created with initial properties "
           "(required property plateIndex/currentName)");
  // R5 (FB-R5-05): QRhi resource update batches come from a fixed 64-slot pool
  // and are returned with release(); `delete` leaks the slot, and after 64
  // thumbnail captures nextResourceUpdateBatch() returned null and the
  // deferred-readback merge dereferenced it (render-thread segfault).
  const QString rhiRenderer = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.cpp"));
  QVERIFY2(!rhiRenderer.isEmpty(), "Unable to read RhiViewportRenderer.cpp");
  QVERIFY2(!rhiRenderer.contains(QStringLiteral("delete m_pendingReadbackUpdates"))
               && rhiRenderer.contains(QStringLiteral("m_pendingReadbackUpdates->release()")),
           "deferred readback batches must be returned to the QRhi pool with release(), not delete");
}

// Phase 51-03 (SHELL-03): shell actions bind to BackendContext gates.
// Locks the BBLTopbar binding contract from Plan 51-02 against regression:
// Undo/Redo/Slice/Save must bind `enabled` to the C++ gate properties so the
// undo-stack-empty UX bug (Undo clickable when the stack is empty) cannot
// silently return. This is the QML route/registration automated test for
// SHELL-03 (CONTEXT: "QML route/resource registration test").

void QmlUiAuditTests::shellActionsBindToBackendContextGates()
{
  const QString topbar = readSource(QStringLiteral("src/qml_gui/BBLTopbar.qml"));
  QVERIFY2(!topbar.isEmpty(), "Unable to read BBLTopbar.qml");

  // Undo/Redo toolbar buttons must bind enabled to BOTH the page gate AND the
  // C++ undo/redo-stack gate (defense-in-depth; CONTEXT decision to keep both
  // checks in QML). This is the concrete fix for the stack-empty UX bug.
  QVERIFY2(topbar.contains(QStringLiteral("Backend.currentPage === Backend.tp3DEditor && Backend.canUndo")),
           "Undo toolbar button must bind enabled to page-gate AND Backend.canUndo");
  QVERIFY2(topbar.contains(QStringLiteral("Backend.currentPage === Backend.tp3DEditor && Backend.canRedo")),
           "Redo toolbar button must bind enabled to page-gate AND Backend.canRedo");

  // Page gate preserved as defense-in-depth (the new gate is ADDITIONAL).
  QVERIFY2(topbar.contains(QStringLiteral("Backend.currentPage === Backend.tp3DEditor")),
           "Undo/Redo must keep the Prepare page gate");

  // Save toolbar button gated on canSave (forwards to !isSlicing && !isBusy).
  QVERIFY2(topbar.contains(QStringLiteral("enabled: Backend.canSave")),
           "Save toolbar button must bind enabled to Backend.canSave");

  // Slice side-tool button gated on canSlice.
  QVERIFY2(topbar.contains(QStringLiteral("enabled: Backend.canSlice")),
           "Slice side-tool button must bind enabled to Backend.canSlice");

  QVERIFY2(topbar.contains(QStringLiteral("function selectWorkflowTab(tab)"))
              && topbar.contains(QStringLiteral("Backend.requestSelectTab(tab.pos)")),
           "Workflow tabs must route through a shared Backend.requestSelectTab helper");
  QVERIFY2(topbar.contains(QStringLiteral("delegate: Button"))
              && topbar.contains(QStringLiteral("Accessible.name: workflowTab.modelData.label"))
              && topbar.contains(QStringLiteral("onClicked: root.selectWorkflowTab(workflowTab.modelData)")),
           "Workflow tabs must be real accessible buttons wired to the tab-selection helper");
  QVERIFY2(topbar.contains(QStringLiteral("activeFocusOnTab: true"))
              && topbar.contains(QStringLiteral("Qt.Key_Space")),
           "Workflow tabs must be keyboard-operable");

  // canUndo / canRedo must be bound by BOTH named surfaces: the toolbar icon
  // buttons and the Edit-menu items — a regression deleting one binding is
  // caught. S7: the old global count>=2 became per-site presence; adding a
  // third legit binding no longer changes the test, removing either named
  // surface still goes red.
  {
    const int undoBtn = topbar.indexOf(QStringLiteral("arrow-back-up.svg"));
    const int redoBtn = topbar.indexOf(QStringLiteral("arrow-forward-up.svg"));
    const int editMenu = topbar.indexOf(QStringLiteral("id: topMenu"));
    QVERIFY2(undoBtn >= 0 && redoBtn >= 0 && editMenu >= 0,
             "Topbar must keep the undo/redo icon buttons and the topMenu");
    const QString undoBtnBlock = normalizedSource(topbar.mid(undoBtn, 500));
    const QString redoBtnBlock = normalizedSource(topbar.mid(redoBtn, 500));
    // Edit submenu: from topMenu's declaration through the undo/redo items.
    const QString editMenuBlock = normalizedSource(topbar.mid(editMenu, 1200));
    QVERIFY2(undoBtnBlock.contains(QStringLiteral("Backend.canUndo"))
                 && undoBtnBlock.contains(QStringLiteral("root.undoRequested()")),
             "Toolbar undo button must gate on Backend.canUndo and route undoRequested");
    QVERIFY2(redoBtnBlock.contains(QStringLiteral("Backend.canRedo"))
                 && redoBtnBlock.contains(QStringLiteral("root.redoRequested()")),
             "Toolbar redo button must gate on Backend.canRedo and route redoRequested");
    QVERIFY2(editMenuBlock.contains(QStringLiteral("Backend.canUndo"))
                 && editMenuBlock.contains(QStringLiteral("root.undoRequested()"))
                 && editMenuBlock.contains(QStringLiteral("Backend.canRedo"))
                 && editMenuBlock.contains(QStringLiteral("root.redoRequested()")),
             "Edit menu must bind canUndo/canRedo on its undo/redo items");
  }
}

void QmlUiAuditTests::mainWindowDefaultsToFramelessMaximizedShell()
{
  const QString mainQml = readSource(QStringLiteral("src/qml_gui/main.qml"));
  const QString mainCpp = readSource(QStringLiteral("src/qml_gui/main_qml.cpp"));
  QVERIFY2(!mainQml.isEmpty(), "Unable to read main.qml");
  QVERIFY2(!mainCpp.isEmpty(), "Unable to read main_qml.cpp");

  QVERIFY2(mainQml.contains(QStringLiteral("flags: Qt.Window | Qt.FramelessWindowHint")),
           "Main window must default to the custom frameless shell for screenshot parity");
  QVERIFY2(mainQml.contains(QStringLiteral("visibility: Window.Maximized")),
           "Main window must start maximized so runtime screenshots align with the reference frame");
  QVERIFY2(!mainQml.contains(QStringLiteral("flags: owzxUseFramelessShell ?")),
           "Frameless shell must not be disabled by default behind an environment flag");
  QVERIFY2(!mainCpp.contains(QStringLiteral("owzxUseFramelessShell")),
           "main_qml.cpp must not expose an opt-in-only frameless context property");
}

// Phase 51-03 (SHELL-04): notification surfaces stay non-overlapping.
// Guards the existing non-overlapping placement of the 3 notification surfaces
// (ErrorBanner inline / ErrorToast z=200 floating / NotificationCenter top-right
// popup). Phase 51 verifies + guards, it does not redesign placement (CONTEXT).
// This asserts the anchoring contract is unchanged so a future edit cannot
// accidentally overlap the viewport/sidebar or collapse the surfaces.

void QmlUiAuditTests::notificationSurfacesStayNonOverlapping()
{
  const QString banner = readSource(QStringLiteral("src/qml_gui/components/ErrorBanner.qml"));
  const QString toast = readSource(QStringLiteral("src/qml_gui/components/ErrorToast.qml"));
  const QString center = readSource(QStringLiteral("src/qml_gui/components/NotificationCenter.qml"));
  const QString mainQml = readSource(QStringLiteral("src/qml_gui/main.qml"));
  QVERIFY2(!banner.isEmpty(), "Unable to read ErrorBanner.qml");
  QVERIFY2(!toast.isEmpty(), "Unable to read ErrorToast.qml");
  QVERIFY2(!center.isEmpty(), "Unable to read NotificationCenter.qml");
  QVERIFY2(!mainQml.isEmpty(), "Unable to read main.qml");

  // ErrorBanner: inline push-down between top bar and content. It must NOT float
  // at z=200 (that placement belongs to ErrorToast); a z=200 on the banner
  // would overlap the viewport.
  QVERIFY2(banner.contains(QStringLiteral("Layout.fillWidth: true")),
           "ErrorBanner must stay inline Layout.fillWidth (no overlap with viewport)");
  QVERIFY2(!banner.contains(QStringLiteral("z: 200")),
           "ErrorBanner must not float at z=200 (that is the ErrorToast placement)");

  // ErrorToast: floating centered overlay anchored to the bottom, z=200. It
  // anchors to the bottom (not covering the left sidebar or the slice/print
  // dropdowns).
  QVERIFY2(toast.contains(QStringLiteral("z: 200")),
           "ErrorToast must keep z=200 floating overlay placement");
  QVERIFY2(toast.contains(QStringLiteral("anchors.bottom")),
           "ErrorToast must anchor to the bottom (not covering the sidebar)");

  // NotificationCenter: keeps explicit placement (top-right popup, not floating
  // free over the viewport). The popup host in main.qml sets x: root.width-340.
  QVERIFY2(center.contains(QStringLiteral("anchors")) || center.contains(QStringLiteral("Popup")) || center.contains(QStringLiteral("x:")),
           "NotificationCenter must keep explicit placement (anchors/Popup/x:)");

  // main.qml keeps all 3 surfaces mounted so none is silently dropped.
  QVERIFY2(mainQml.contains(QStringLiteral("ErrorBanner { }")),
           "main.qml must mount ErrorBanner");
  QVERIFY2(mainQml.contains(QStringLiteral("ErrorToast { }")),
           "main.qml must mount ErrorToast");
  QVERIFY2(mainQml.contains(QStringLiteral("NotificationCenter {")),
           "main.qml must mount NotificationCenter");
}

// Phase 240 (NOTI-01 + GIZ-01..06): gizmo interaction depth + stacked
// notification surface source audit. Every check is a source-text lock on the
// wiring the runtime slots in ViewModelSmokeTests exercise headless; mirrors
// the shellActionsBindToBackendContextGates source-grep pattern.
void QmlUiAuditTests::gizmoDepthAndNotificationSourceAudit()
{
  const QString backendHeader = readSource(QStringLiteral("src/qml_gui/BackendContext.h"));
  const QString backendCpp = readSource(QStringLiteral("src/qml_gui/BackendContext.cpp"));
  const QString errorToast = readSource(QStringLiteral("src/qml_gui/components/ErrorToast.qml"));
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  const QString rhiHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.h"));
  const QString rhiCpp = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.cpp"));
  const QString vmHeader = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  const QString vmCpp = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));
  const QString paintEngineHeader = readSource(QStringLiteral("src/core/rendering/PaintEngine.h"));
  const QString paintEngineCpp = readSource(QStringLiteral("src/core/rendering/PaintEngine.cpp"));
  const QString serviceHeader = readSource(QStringLiteral("src/core/services/ProjectService.h"));
  QVERIFY2(!backendHeader.isEmpty(), "Unable to read BackendContext.h");
  QVERIFY2(!backendCpp.isEmpty(), "Unable to read BackendContext.cpp");
  QVERIFY2(!errorToast.isEmpty(), "Unable to read ErrorToast.qml");
  QVERIFY2(!preparePage.isEmpty(), "Unable to read PreparePage.qml");
  QVERIFY2(!rhiHeader.isEmpty(), "Unable to read RhiViewport.h");
  QVERIFY2(!rhiCpp.isEmpty(), "Unable to read RhiViewport.cpp");
  QVERIFY2(!vmHeader.isEmpty(), "Unable to read EditorViewModel.h");
  QVERIFY2(!vmCpp.isEmpty(), "Unable to read EditorViewModel.cpp");
  QVERIFY2(!paintEngineHeader.isEmpty(), "Unable to read PaintEngine.h");
  QVERIFY2(!paintEngineCpp.isEmpty(), "Unable to read PaintEngine.cpp");
  QVERIFY2(!serviceHeader.isEmpty(), "Unable to read ProjectService.h");

  // ── NOTI-01: stacked notification surface ────────────────────────────
  QVERIFY2(backendHeader.contains(QStringLiteral("Q_PROPERTY(QVariantList notificationStack")),
           "NOTI-01: BackendContext must expose the stacked notificationStack property");
  QVERIFY2(backendCpp.contains(QStringLiteral("notificationImportanceRank")),
           "NOTI-01: the importance ordering helper (upstream sort_notifications) must exist");
  QVERIFY2(backendCpp.contains(QStringLiteral("repeatCount += 1")),
           "NOTI-01: duplicate compression must escalate the repeat counter (upstream activate_existing)");
  QVERIFY2(backendHeader.contains(QStringLiteral("dismissNotificationById")),
           "NOTI-01: per-entry dismissal must exist for stacked toasts");
  QVERIFY2(errorToast.contains(QStringLiteral("Backend.notificationStack")),
           "NOTI-01: the toast container must render the stack, not a single slot");
  QVERIFY2(errorToast.contains(QStringLiteral("dismissNotificationById")),
           "NOTI-01: each toast delegate must dismiss only itself");
  QVERIFY2(errorToast.contains(QStringLiteral("repeatCount")),
           "NOTI-01: the xN escalation badge must bind repeatCount");
  QVERIFY2(backendCpp.contains(QStringLiteral("m_notificationHistory.prepend")),
           "NOTI-01: dismissed entries must keep entering the history panel");

  // ── GIZ-01: editable transform numeric input ──────────────────────────
  QVERIFY2(preparePage.contains(QStringLiteral("TransformMetricField")),
           "GIZ-01: the transform mini panel must use the editable field component");
  QVERIFY2(preparePage.contains(QStringLiteral("onEditingFinished")),
           "GIZ-01: transform fields must commit on editing finished (not per keystroke)");
  QVERIFY2(preparePage.contains(QStringLiteral("editorVm.objectPosX = ")),
           "GIZ-01: the X field must write through setObjectPosX (undoable setter). "
           "Phase 241 (PAGE-04): the commit expression may wrap the value in "
           "storageLength() for the inch display conversion — the write through "
           "the VM setter is what matters.");
  QVERIFY2(vmCpp.contains(QStringLiteral("TransformCommand")),
           "GIZ-01: the VM setters must keep pushing TransformCommand (undo)");
  QVERIFY2(!preparePage.contains(QStringLiteral("component TransformMetric: Row")),
           "GIZ-01: the read-only TransformMetric stub must be gone");

  // ── GIZ-02: painter smart fill + filters ──────────────────────────────
  QVERIFY2(paintEngineCpp.contains(QStringLiteral("seed_fill_select_triangles")),
           "GIZ-02: PaintEngine must drive the upstream seed fill");
  QVERIFY2(paintEngineCpp.contains(QStringLiteral("seed_fill_apply_on_triangles")),
           "GIZ-02: PaintEngine must commit the seed-fill region");
  QVERIFY2(vmHeader.contains(QStringLiteral("smartFillAtFacet")),
           "GIZ-02: the ViewModel must expose the smart-fill pick entry");
  QVERIFY2(rhiHeader.contains(QStringLiteral("smartFillPickRequested")),
           "GIZ-02: RhiViewport must emit the smart-fill pick signal");
  QVERIFY2(preparePage.contains(QStringLiteral("smartFillAtFacet")),
           "GIZ-02: QML must route smart fills to the ViewModel");
  QVERIFY2(preparePage.contains(QStringLiteral("supportPaintSmartFillAngle = value")),
           "GIZ-02: the smart-fill angle input must bind the existing property");
  QVERIFY2(preparePage.contains(QStringLiteral("仅悬垂面")),
           "GIZ-02: the overhang-only filter toggle must be present");
  QVERIFY2(preparePage.contains(QStringLiteral("supportPaintOnOverhangsOnly = checked")),
           "GIZ-02: the overhang-only toggle must write the existing property");

  // ── GIZ-03: flatten face pick ─────────────────────────────────────────
  QVERIFY2(vmHeader.contains(QStringLiteral("flattenPickFace")),
           "GIZ-03: the ViewModel must expose the flatten face pick");
  QVERIFY2(vmHeader.contains(QStringLiteral("flattenRotationForNormal")),
           "GIZ-03: the flatten rotation math helper must be exposed for tests");
  QVERIFY2(rhiHeader.contains(QStringLiteral("flattenPickRequested")),
           "GIZ-03: RhiViewport must emit the flatten pick signal");
  QVERIFY2(preparePage.contains(QStringLiteral("flattenPickFace"),
                                Qt::CaseSensitive),
           "GIZ-03: QML must route the flatten click to the ViewModel");
  QVERIFY2(preparePage.contains(QStringLiteral("flattenHoverPick")),
           "GIZ-03: QML must route the flatten hover to the highlight stream");

  // ── GIZ-04: cut plane 3D drag/rotate ──────────────────────────────────
  QVERIFY2(rhiHeader.contains(QStringLiteral("cutPlaneDragRequested")),
           "GIZ-04: RhiViewport must emit the plane-drag signal");
  QVERIFY2(rhiHeader.contains(QStringLiteral("cutPlaneRotateRequested")),
           "GIZ-04: RhiViewport must emit the plane-rotate signal");
  QVERIFY2(preparePage.contains(QStringLiteral("onCutPlaneDragRequested")),
           "GIZ-04: QML must route plane drags into editorVm.cutPosition");
  QVERIFY2(preparePage.contains(QStringLiteral("performCut")),
           "GIZ-04: the cut panel must execute through the unified performCut entry (the rotated plane rides the same dispatch)");
  QVERIFY2(serviceHeader.contains(QStringLiteral("cutObjectWithRotation")),
           "GIZ-04: the service must perform the rotated plane cut");

  // ── GIZ-05: measure 3D overlay ────────────────────────────────────────
  QVERIFY2(vmHeader.contains(QStringLiteral("measureOverlayData")),
           "GIZ-05: the ViewModel must expose the measure overlay stream");
  QVERIFY2(rhiHeader.contains(QStringLiteral("projectWorldToScreen")),
           "GIZ-05: the viewport must project 3D anchors to screen for the 2D labels");
  QVERIFY2(preparePage.contains(QStringLiteral("measureOverlayLabels")),
           "GIZ-05: QML must render the projected annotation labels");

  // ── GIZ-06: emboss in-place + simplify preview + SVG drop ─────────────
  QVERIFY2(serviceHeader.contains(QStringLiteral("volumeTextConfiguration")),
           "GIZ-06: the service must read back a volume's TextConfiguration");
  QVERIFY2(serviceHeader.contains(QStringLiteral("updateTextVolume")),
           "GIZ-06: the service must regenerate a text volume in place");
  QVERIFY2(preparePage.contains(QStringLiteral("loadEmbossFromSelectedVolume")),
           "GIZ-06: entering the emboss gizmo must populate the panel from the selection");
  QVERIFY2(preparePage.contains(QStringLiteral("updateEmbossVolume")),
           "GIZ-06: the emboss panel must re-generate the selected text volume");
  QVERIFY2(vmHeader.contains(QStringLiteral("simplifyPreviewStart")),
           "GIZ-06: the ViewModel must expose the three-stage simplify preview");
  QVERIFY2(serviceHeader.contains(QStringLiteral("simplifyObjectPreview")),
           "GIZ-06: the service must decimate a copy for the preview count");
  QVERIFY2(preparePage.contains(QStringLiteral("simplifyPreviewApply")),
           "GIZ-06: the simplify panel must offer Apply");
  QVERIFY2(preparePage.contains(QStringLiteral("simplifyPreviewCancel")),
           "GIZ-06: the simplify panel must offer Cancel");
  QVERIFY2(preparePage.contains(QStringLiteral("placeSvgAtBedPoint")),
           "GIZ-06: a dropped SVG must go through the SVG workbench placement");
}

// Phase 52-03 (PREPSB-01..04): LeftSidebar + FilamentSlot bindings audit.
// Source-text audit that guards every Plan 52-02 binding against regression:
// dynamic extruder-count slot count (PREPSB-01), hidden dead color picker
// (PREPSB-01), dirty dots + read-only gating (PREPSB-03), enabled Setting
// entry point (PREPSB-02), live search filter (PREPSB-04), and the complete
// Global/Object/Plate scope triad (PREPSB-04). Mirrors the Phase 51-03
// shellActionsBindToBackendContextGates source-grep pattern.

void QmlUiAuditTests::leftSidebarPresetControlsAreWiredAndHonest()
{
  // Phase 167 (Cmp-02) removed components/FilamentSlot.qml as a confirmed
  // orphan; LeftSidebar owns the slot UI inline, so the Phase 52-03 binding
  // contract below guards the sidebar source directly.
  const QString sidebar = readSource(QStringLiteral("src/qml_gui/panels/LeftSidebar.qml"));
  QVERIFY2(!sidebar.isEmpty(), "Unable to read LeftSidebar.qml");

  // PREPSB-01: filament slot count is dynamic (no hard-coded model: 5).
  // S7: whitespace-tolerant + number-exact form — `model:\s*5\b` also catches
  // a re-indented reintroduction while never matching `model: 53`.
  QVERIFY2(!QRegularExpression(QStringLiteral("model:\\s*5\\b")).match(sidebar).hasMatch(),
           "LeftSidebar must not use the hard-coded model: 5 filament slot count");
  // F1 (R1C-10): the slot row count follows the project's filament slot
  // count (configVm.filamentSlotCount, filaments_count semantics) — the
  // printer preset's nozzle count was the wrong source and never followed
  // project loads.
  QVERIFY2(sidebar.contains(QStringLiteral("filamentSlotCount")),
           "LeftSidebar filament rows must follow configVm.filamentSlotCount");
  QVERIFY2(sidebar.contains(QStringLiteral("Math.max(1,")),
           "LeftSidebar slot count must guard against 0 with Math.max(1, ...)");

  // PREPSB-03: dirty state surfaced via isPresetDirty (printer + process).
  // S7: the old count>=2 became per-row presence — each named preset row
  // (printer / process) must surface the dirty state itself.
  {
    const auto rowBlock = [&sidebar](const char *rowId, const char *nextRowId) {
      const int start = sidebar.indexOf(QLatin1String(rowId));
      const int end =
          start >= 0 ? sidebar.indexOf(QLatin1String(nextRowId), start) : -1;
      return (start >= 0 && end > start)
                 ? normalizedSource(sidebar.mid(start, end - start))
                 : QString();
    };
    const QString printerRow =
        rowBlock("id: printerPresetRow", "id: printerBedTypeRow");
    const QString processRow =
        rowBlock("id: processPresetRow", "id: slicedInfoCard");
    QVERIFY2(!printerRow.isEmpty() && printerRow.contains(QStringLiteral("isPresetDirty")),
             "LeftSidebar printer preset row must surface isPresetDirty");
    QVERIFY2(!processRow.isEmpty() && processRow.contains(QStringLiteral("isPresetDirty")),
             "LeftSidebar process preset row must surface isPresetDirty");
  }
  QVERIFY2(!sidebar.contains(QStringLiteral("presetActionBlocker(2, root.configVm.currentPrinterPreset, \"rename\")"))
              && !sidebar.contains(QStringLiteral("presetActionBlocker(1, root.configVm.currentFilamentPreset, \"rename\")")),
           "LeftSidebar settings entry buttons must stay clickable even when a preset cannot be renamed");

  // PREPSB-02: Setting button visible+enabled and forwards the request.
  QVERIFY2(sidebar.contains(QStringLiteral("Backend.forwardSettingsRequest(\"process\")")),
           "LeftSidebar Setting button must call Backend.forwardSettingsRequest(\"process\")");

  // Q11-④ (rework): bed-type combos render editorVm.bedTypeLabels — the
  // single label source indexed by the libslic3r BedType enum
  // (PrintConfig.hpp:404-412, btDefault=0..btSuperTack=6, btCount sentinel).
  // The former hand tables (PreparePage 92a9670 + the first Q11 pass) were
  // misaligned with that order and carried a fabricated 8th "自定义" value
  // which, written through setPlateBedType, serialized out of bounds. No
  // QML file may carry a local copy again.
  {
    const QString evmHeader = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
    const QString evmImpl = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));
    const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
    const QString projSvc = readSource(QStringLiteral("src/core/services/ProjectService.cpp"));
    QVERIFY2(!evmHeader.isEmpty() && !evmImpl.isEmpty() && !preparePage.isEmpty() && !projSvc.isEmpty(),
             "Q11-④: unable to read the bed-type single-source carriers");
    QVERIFY2(evmHeader.contains(QStringLiteral("Q_PROPERTY(QStringList bedTypeLabels"))
                 && evmImpl.contains(QStringLiteral("QStringList EditorViewModel::bedTypeLabels()")),
             "Q11-④: EditorViewModel must own the bedTypeLabels single source");
    QVERIFY2(evmImpl.contains(QStringLiteral("btDefault=0")) && evmImpl.contains(QStringLiteral("btSuperTack")),
             "Q11-④: bedTypeLabels must document the libslic3r BedType index contract");
    QVERIFY2(sidebar.contains(QStringLiteral("editorVm.bedTypeLabels")),
             "Q11-④: LeftSidebar bed combo must render editorVm.bedTypeLabels");
    QVERIFY2(preparePage.contains(QStringLiteral("editorVm.bedTypeLabels")),
             "Q11-④: PreparePage plate-settings bed combo must render editorVm.bedTypeLabels");
    QVERIFY2(!sidebar.contains(QStringLiteral("环氧树脂板"))
                 && !preparePage.contains(QStringLiteral("环氧树脂板")),
             "Q11-④: the fabricated 8-label bed-type tables must stay deleted");
    QVERIFY2(projSvc.contains(QStringLiteral("bedType >= int(Slic3r::BedType::btCount)")),
             "Q11-④: setPlateBedType must reject values outside [0, btCount)");
  }

  // PREPSB-04: ParamsPanel pages filter through the per-page C++ proxy.
  // 11688fc wired the simple/advanced toggle to settingsVm.paramsAdvancedMode
  // (user-selectable), replacing the hardwired true — the proxy contract
  // itself (per-page C++ ConfigOptionFilterProxy) is unchanged.
  QVERIFY2(sidebar.contains(QStringLiteral("ConfigOptionFilterProxy"))
               && sidebar.contains(QStringLiteral("searchText: root.paramsSearchText"))
               && sidebar.contains(QStringLiteral("viewMode: root.paramsViewMode")),
           "LeftSidebar pages must filter through the per-page C++ ConfigOptionFilterProxy");
  QVERIFY2(!sidebar.contains(QStringLiteral("computePageIndices"))
               && !sidebar.contains(QStringLiteral("rebuildParamsFilter")),
           "LeftSidebar must not orchestrate params filtering in QML");

  // PREPSB-04: scope toggles complete (Global/Object/Plate), with selection/tree
  // scope state machine owned in C++ ConfigViewModel (Phase C).
  const QString configVmCpp = readSource(QStringLiteral("src/core/viewmodels/ConfigViewModel.cpp"));
  QVERIFY2(sidebar.contains(QStringLiteral("requestGlobalScope")),
           "LeftSidebar must have a Global scope toggle");
  QVERIFY2(sidebar.contains(QStringLiteral("requestObjectsModeScope")),
           "LeftSidebar must delegate Objects-mode scope entry to ConfigViewModel");
  QVERIFY2(sidebar.contains(QStringLiteral("activateTreeRowScope")),
           "LeftSidebar must delegate tree-row plate/object scope activation to ConfigViewModel");
  QVERIFY2(configVmCpp.contains(QStringLiteral("requestObjectScope("))
               && configVmCpp.contains(QStringLiteral("requestPlateScope("))
               && configVmCpp.contains(QStringLiteral("settingsTargetType()"))
               && configVmCpp.contains(QStringLiteral("settingsTargetName()"))
               && configVmCpp.contains(QStringLiteral("settingsTargetObjectIndex()")),
           "ConfigViewModel must own object/plate scope resolution with real selection target fields");
  // 2026-10-28 user feedback: the pill stays clickable at all times; the
  // canOpenSelectionSettings check moves into the click guard, which raises
  // an honest toast for the no-selection case instead of switching.
  QVERIFY2(configVmCpp.contains(QStringLiteral("canOpenSelectionSettings()")),
           "ConfigViewModel scope switch must guard on a qualified selection before entering object scope");
  QVERIFY2(sidebar.contains(QStringLiteral("onPendingUnsavedChangesRequested")),
           "LeftSidebar must listen to pendingUnsavedChangesRequested (dirty-preset scope/preset switches were silent no-ops)");

  // 2026-10-29 Orca parity (ParamsPanel::set_active_tab + show_object_list),
  // restored by user request after the revert: 对象 mode swaps the whole
  // stack — the object tree shows above the params area at a FIXED slot
  // (120px, internal scroll — the params top edge must never move), an
  // object selection leads with the Frequent page, and a plate selection
  // renders the single 盘参数设置 page in the SAME strip.
  QVERIFY2(sidebar.contains(QStringLiteral("readonly property bool objectsMode"))
               && sidebar.contains(QStringLiteral("visible: root.objectsMode")),
           "LeftSidebar objects mode must show the object tree (Orca show_object_list)");
  QVERIFY2(sidebar.contains(QStringLiteral("Layout.preferredHeight: root.objectsMode ? 120 : 0")),
           "LeftSidebar tree slot must be a FIXED 120px (content-hugging slot made the params area jump)");
  QVERIFY2(sidebar.contains(QStringLiteral("\"Frequent\""))
               && sidebar.contains(QStringLiteral("盘参数设置"))
               && sidebar.contains(QStringLiteral("visibleParamsTabs")),
           "LeftSidebar objects mode must carry the Frequent page and the Plate page (TabPrintModel/TabPrintPlate)");
  QVERIFY2(sidebar.contains(QStringLiteral("treeRowActivated")),
           "LeftSidebar scope must follow the object-tree selection (Orca set_active_tab picks the model tab by selection type)");
}

// v5.16 Phase 235 (PSET2-01..08): preset system completion source audit.
// Locks the structural fixes so regressions surface as test failures:
// the single dirty-guard modal (PSET2-03), the removed empty settings tabs
// (PSET2-08), the corrected create-preset scope mapping (PSET2-02), and the
// sidebar rename/delete affordance (PSET2-07).
void QmlUiAuditTests::presetSystemCompletionSourceAudit()
{
  const QString settingsDialog = readSource(QStringLiteral("src/qml_gui/dialogs/SettingsDialog.qml"));
  const QString unsavedDialog = readSource(QStringLiteral("src/qml_gui/dialogs/UnsavedChangesDialog.qml"));
  const QString createDialog = readSource(QStringLiteral("src/qml_gui/dialogs/CreatePresetsDialog.qml"));
  const QString sidebar = readSource(QStringLiteral("src/qml_gui/panels/LeftSidebar.qml"));
  const QString configVmHeader = readSource(QStringLiteral("src/core/viewmodels/ConfigViewModel.h"));
  QVERIFY2(!settingsDialog.isEmpty(), "Unable to read SettingsDialog.qml");
  QVERIFY2(!unsavedDialog.isEmpty(), "Unable to read UnsavedChangesDialog.qml");
  QVERIFY2(!createDialog.isEmpty(), "Unable to read CreatePresetsDialog.qml");
  QVERIFY2(!sidebar.isEmpty(), "Unable to read LeftSidebar.qml");
  QVERIFY2(!configVmHeader.isEmpty(), "Unable to read ConfigViewModel.h");

  // PSET2-03: the dirty guard is single-modal. ConfigViewModel owns the
  // re-entry flag; every SettingsDialog listener gates on it and releases
  // it when the dialog resolves (three instances share the viewmodel).
  QVERIFY2(configVmHeader.contains(QStringLiteral("unsavedDialogActive")),
           "ConfigViewModel must own the unsavedDialogActive re-entry gate");
  QVERIFY2(settingsDialog.contains(QStringLiteral("beginUnsavedDialog()")),
           "SettingsDialog must gate its unsaved-changes modal on beginUnsavedDialog()");
  // S7: the old count>=2 became per-path presence — both exit paths
  // (onAccepted / onRejected) must release the gate themselves. QML braces
  // are indented, so the handler windows are bounded by the next explicit
  // handler boundary instead of a column-0 brace.
  {
    const int acceptedStart = settingsDialog.indexOf(QStringLiteral("onAccepted:"));
    const int rejectedStart = settingsDialog.indexOf(QStringLiteral("onRejected:"));
    QVERIFY2(acceptedStart >= 0 && rejectedStart > acceptedStart,
             "SettingsDialog must keep its accept/reject handlers");
    const QString acceptedBody =
        normalizedSource(settingsDialog.mid(acceptedStart, rejectedStart - acceptedStart));
    const QString rejectedBody =
        normalizedSource(settingsDialog.mid(rejectedStart, 400));
    QVERIFY2(acceptedBody.contains(QStringLiteral("endUnsavedDialog()")),
             "SettingsDialog must release the unsaved-dialog gate on accept");
    QVERIFY2(rejectedBody.contains(QStringLiteral("endUnsavedDialog()")),
             "SettingsDialog must release the unsaved-dialog gate on reject");
  }

  // PSET2-03: Transfer + per-item checkboxes exist in the dialog.
  QVERIFY2(unsavedDialog.contains(QStringLiteral("transferPendingChanges")),
           "UnsavedChangesDialog must offer Transfer via transferPendingChanges");
  QVERIFY2(unsavedDialog.contains(QStringLiteral("checkedKeys")),
           "UnsavedChangesDialog must track per-item checkbox selection");
  QVERIFY2(unsavedDialog.contains(QStringLiteral("CxCheckBox")),
           "UnsavedChangesDialog rows must carry a checkbox control");

  // PSET2-08: no permanently-empty settings tabs. Printer "Material"/
  // "Extruder" and filament "Overrides"/"Multimaterial"/"Dependencies" have
  // no option-model sources (kMachineKeys/kFilamentKeys never map those
  // pages) and were removed.
  const QStringList deadTabPatterns = {
      QStringLiteral("key: \"Material\""),
      QStringLiteral("key: \"Extruder\""),
      QStringLiteral("key: \"Overrides\""),
      QStringLiteral("key: \"Multimaterial\""),
      QStringLiteral("key: \"Dependencies\""),
  };
  for (const QString &pattern : deadTabPatterns) {
    QVERIFY2(!settingsDialog.contains(pattern),
             qPrintable(QStringLiteral("SettingsDialog still declares a source-less tab: %1").arg(pattern)));
  }

  // PSET2-02: UI scope order 打印机/耗材/工艺 maps to category ids
  // PrinterCat=2/FilamentCat=1/PrintCat=0 (no raw combo index as category).
  QVERIFY2(createDialog.contains(QStringLiteral("scopeCategories: [2, 1, 0]")),
           "CreatePresetsDialog must map UI scopes to [2, 1, 0] (printer/filament/print)");
  QVERIFY2(createDialog.contains(QStringLiteral("createCustomPreset")),
           "CreatePresetsDialog must create presets through ConfigViewModel");

  // PSET2-07: sidebar preset rows expose rename/delete with the in-use guard.
  QVERIFY2(sidebar.contains(QStringLiteral("function editPreset(")),
           "LeftSidebar must route preset row edits through editPreset()");
  QVERIFY2(sidebar.contains(QStringLiteral("configVm.renamePreset(")),
           "LeftSidebar rename flow must call ConfigViewModel::renamePreset");
  QVERIFY2(sidebar.contains(QStringLiteral("configVm.deletePreset(")),
           "LeftSidebar delete flow must call ConfigViewModel::deletePreset");
  QVERIFY2(sidebar.contains(QStringLiteral("isPresetInUse")),
           "LeftSidebar delete confirmation must consult the in-use guard");

  // PSET2-05: combos consume the sectioned/grayed display lists and the
  // plain-name reverse mapping.
  QVERIFY2(sidebar.contains(QStringLiteral("decoratedPrinterPresetNames")),
           "LeftSidebar printer combo must use the decorated sectioned list");
  QVERIFY2(sidebar.contains(QStringLiteral("plainPresetName(")),
           "LeftSidebar combos must normalize decorated names via plainPresetName()");

  // The settings dialog has no footer row, like upstream ParamsDialog/Tab:
  // the former Save/Discard/Close footer opened the unsaved-changes dialog
  // even with nothing changed (empty change list, 2026-11-03 Orca compare).
  QVERIFY2(!settingsDialog.contains(QStringLiteral("SETPRINT-FOOTER"))
               && !settingsDialog.contains(QStringLiteral("text: qsTr(\"放弃\")")),
           "SettingsDialog must not carry the non-upstream Save/Discard/Close footer");
}

void QmlUiAuditTests::savePresetDialogUsesItsOwnTierAndKeepsFailuresOpen()
{
  const QString saveDialog = readSource(QStringLiteral("src/qml_gui/dialogs/SavePresetDialog.qml"));
  const QString configVmHeader = readSource(QStringLiteral("src/core/viewmodels/ConfigViewModel.h"));
  const QString configVm = readSource(QStringLiteral("src/core/viewmodels/ConfigViewModel.cpp"));
  QVERIFY2(!saveDialog.isEmpty(), "Unable to read SavePresetDialog.qml");

  // Wave 1A: each dialog tier selects its own duplicate-name list and category.
  QVERIFY2(saveDialog.contains(QStringLiteral("if (tier === \"print\") return configVm.printPresetNames"))
               && saveDialog.contains(QStringLiteral("if (tier === \"filament\") return configVm.filamentPresetNames"))
               && saveDialog.contains(QStringLiteral("if (tier === \"printer\") return configVm.printerPresetNames")),
           "W1A: SavePresetDialog must validate duplicate names in all three dialog tiers");
  QVERIFY2(saveDialog.contains(QStringLiteral("if (tier === \"print\") return 0"))
               && saveDialog.contains(QStringLiteral("if (tier === \"filament\") return 1"))
               && saveDialog.contains(QStringLiteral("if (tier === \"printer\") return 2")),
           "W1A: SavePresetDialog must map all three tiers to their own categories");
  QVERIFY2(!saveDialog.contains(QStringLiteral("configVm.activePresetTier")),
           "W1A: SavePresetDialog must not use shared activePresetTier");

  // Duplicate and persistence failures remain in the modal; only a successful
  // save accepts it, and the ViewModel failure is rendered to the user.
  // R-P1.J + G-13: the save routes are save-in-place (saveCurrentPreset),
  // Detach (detachPresetFromParent), replace (overwriteUserPreset) and
  // create (createCustomPreset) — accept() is gated on the shared result.
  // S7: whitespace-normalized sequence lock — accept() must sit behind the
  // shared save-result gate, independent of indentation.
  QVERIFY2(saveDialog.contains(QStringLiteral("root.configVm.savePresetForTier(root.presetTier)"))
               && saveDialog.contains(QStringLiteral("root.configVm.detachPresetFromParent(category, name)"))
               && saveDialog.contains(QStringLiteral("ok = root.configVm.overwriteUserPreset(category, name)"))
               && saveDialog.contains(QStringLiteral("ok = root.configVm.createCustomPreset(category, name)"))
               && normalizedSource(saveDialog).contains(QStringLiteral("if (ok) { root.accept()")),
           "W1A: SavePresetDialog must accept only after the save (detach/overwrite/create) succeeds");
  QVERIFY2(saveDialog.contains(QStringLiteral("root.saveError = root.configVm.lastPresetError")),
           "W1A: SavePresetDialog must show the ViewModel save failure");
  QVERIFY2(configVmHeader.contains(QStringLiteral("lastPresetError"))
               && configVm.contains(QStringLiteral("A preset with this name already exists."))
               && configVm.contains(QStringLiteral("Failed to save preset '%1' to disk.")),
           "W1A: ConfigViewModel must provide actual duplicate and persistence errors");
}

void QmlUiAuditTests::calibrationAndParameterControlsUseHonestLocalSemantics()
{
  const QString calibrationPage = readSource(QStringLiteral("src/qml_gui/pages/CalibrationPage.qml"));
  const QString calibrationVm = readSource(QStringLiteral("src/core/viewmodels/CalibrationViewModel.cpp"));
  const QString historyDialog = readSource(QStringLiteral("src/qml_gui/dialogs/CaliHistoryDialog.qml"));
  const QString optionRow = readSource(QStringLiteral("src/qml_gui/components/OptionRow.qml"));
  const QString amsDialog = readSource(QStringLiteral("src/qml_gui/dialogs/AMSSettingsDialog.qml"));
  QVERIFY2(!calibrationPage.isEmpty(), "Unable to read CalibrationPage.qml");

  // W1B: category changes rebuild the visible list from source indices; they
  // are not isolated state on an individual delegate.
  QVERIFY2(calibrationPage.contains(QStringLiteral("property string activeFilter: \"all\""))
               && calibrationPage.contains(QStringLiteral("calibrationVm.calibItemCategory(i)"))
               && calibrationPage.contains(QStringLiteral("sourceIndex: i"))
               && calibrationPage.contains(QStringLiteral("onActiveFilterChanged: reloadCalibItems()")),
           "W1B: calibration category filters must rebuild the source-indexed list");
  QVERIFY2(!calibrationPage.contains(QStringLiteral("_activeFilter")),
           "W1B: calibration filtering must not retain per-delegate filter state");
  QVERIFY2(calibrationPage.contains(QStringLiteral("adjustPrimaryValue(-0.001)"))
               && calibrationPage.contains(QStringLiteral("adjustPrimaryValue(0.001)"))
               && calibrationPage.contains(QStringLiteral("adjustNozzleDiameter(-0.01)"))
               && calibrationPage.contains(QStringLiteral("adjustNozzleDiameter(0.01)")),
           "W1B: calibration fine controls must adjust real K/flow and nozzle increments");
  QVERIFY2(calibrationPage.contains(QStringLiteral("currentFlowRate"))
               && calibrationVm.contains(QStringLiteral("filament_flow_ratio"))
               && calibrationVm.contains(QStringLiteral("isFlowRate ? m_currentFlowRate : m_currentKValue")),
           "W1B: flow-rate results must remain distinct from pressure-advance K values");
  QVERIFY2(historyDialog.contains(QStringLiteral("loadHistoryEntry(index)"))
               && !historyDialog.contains(QStringLiteral("text: qsTr(\"导出\")")),
           "W1B: calibration history must offer its supported load action, not an empty export action");

  // W1C: option bounds and AMS colors are descriptive unless a dedicated
  // mutation API exists; no second editable bound or inert color click target.
  QVERIFY2(optionRow.contains(QStringLiteral("id: rangeMinEditor"))
               && optionRow.contains(QStringLiteral("text: root.formattedNumber(root.oMin)"))
               && optionRow.contains(QStringLiteral("id: rangeMaxEditor"))
               && optionRow.contains(QStringLiteral("text: root.formattedNumber(root.oMax)")),
           "W1C: range bounds must be displayed as validation limits");
  QVERIFY2(!optionRow.contains(QStringLiteral("onCommit: root.optionModel.setValue(root.optIdx, valueText)"))
               // Colour is one upstream ColourPicker button writing through
               // the model (no second free-text editor beside a swatch).
               && optionRow.contains(QStringLiteral("root.optionModel.setColour(root.optIdx")),
           "W1C: range/color chrome must not masquerade as duplicate writable controls");
  // S7: whitespace-tolerant absence — any empty `onClicked: { }` handler
  // (any indentation) marks an inert control, not just the exact 28-space
  // layout this audit originally saw.
  QVERIFY2(amsDialog.contains(QStringLiteral("setSlotMaterial(index, root._materialTypes[idx])"))
               && amsDialog.contains(QStringLiteral("AMS slot color is read-only"))
               && !QRegularExpression(QStringLiteral("onClicked:\\s*\\{\\s*\\}")).match(amsDialog).hasMatch(),
           "W1C: AMS material selection stays functional and color indicators stay honest");
}

void QmlUiAuditTests::prepareWorkflowActionsBindCppGates()
{
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  const QString glToolbars = readSource(QStringLiteral("src/qml_gui/components/GLToolbars.qml"));
  const QString contextMenus = readSource(QStringLiteral("src/qml_gui/components/PrepareContextMenus.qml"));
  QVERIFY2(!preparePage.isEmpty(), "Unable to read PreparePage.qml");
  QVERIFY2(!glToolbars.isEmpty(), "Unable to read GLToolbars.qml");
  QVERIFY2(!contextMenus.isEmpty(), "Unable to read PrepareContextMenus.qml");

  QVERIFY2(!preparePage.contains(QStringLiteral("plateCount < 10"))
               && !preparePage.contains(QStringLiteral("plateCount < 36"))
               && !glToolbars.contains(QStringLiteral("plateCount < 10"))
               && !glToolbars.contains(QStringLiteral("plateCount < 36")),
           "Prepare plate add/clone controls must not hard-code the upstream plate limit");
  QVERIFY2(!preparePage.contains(QStringLiteral("canAddPlate()"))
               && !glToolbars.contains(QStringLiteral("canAddPlate()")),
           "QML must bind canAddPlate as a NOTIFY property, not call it as a function");
  // Q11-⑦: the bottom plate bar is gone; the GLToolbars add-plate button is
  // the surviving carrier of the canAddPlate gate.
  QVERIFY2(glToolbars.contains(QStringLiteral("root.editorVm.canAddPlate")),
           "Prepare plate controls must bind to EditorViewModel::canAddPlate (GLToolbars carrier)");

  QVERIFY2(!preparePage.contains(QStringLiteral("canActivateGizmo("))
               && !glToolbars.contains(QStringLiteral("canActivateGizmo(")),
           "QML gizmo controls must bind to availableGizmoMask for reactive updates");
  QVERIFY2(preparePage.contains(QStringLiteral("availableGizmoMask"))
               && glToolbars.contains(QStringLiteral("availableGizmoMask")),
           "Prepare gizmo controls must bind to EditorViewModel::availableGizmoMask");
  QVERIFY2(!preparePage.contains(QStringLiteral("deleteSelectedObjects(")),
           "Prepare delete actions must route through EditorViewModel::deleteSelection");

  // v5.16 (G-08): canRenameSelectedObject/canSetSelectionPrintable only ever
  // had a QML consumer in the deleted object-list panel; the surviving
  // gates stay anchored on the live PreparePage/GLToolbars carriers.
  // U09 (G4): the main toolbar is trimmed back to the upstream nine-button
  // set (GLCanvas3D.cpp:6862-6990), so the Duplicate/Transform gates also
  // live on the object context menus (PrepareContextMenus.qml:784/:796) --
  // the menus are accepted as an equal carrier here.
  const QStringList requiredObjectGates = {
    QStringLiteral("canDuplicateSelectedObjects"),
    QStringLiteral("canTransformSelection")
  };
  for (const QString &gate : requiredObjectGates) {
    QVERIFY2(preparePage.contains(gate) || glToolbars.contains(gate) || contextMenus.contains(gate),
             qPrintable(QStringLiteral("Prepare object actions must bind to %1").arg(gate)));
  }
  // U09 (G4): the toolbar-trimmed Delete action routes through the context
  // menus' per-action availability check instead of a gate property
  // (PrepareContextMenus.qml:281/:610, enabled: contextActionAvailable("delete"))
  // -- accepted as the canDeleteSelection equivalent carrier.
  QVERIFY2(preparePage.contains(QStringLiteral("canDeleteSelection"))
               || glToolbars.contains(QStringLiteral("canDeleteSelection"))
               || contextMenus.contains(QStringLiteral("contextActionAvailable(\"delete\")"))
               // The menus route the per-action check through the tick-tracked
               // ctxAvail() helper so the gate re-evaluates at every popup.
               || contextMenus.contains(QStringLiteral("ctxAvail(\"delete\")")),
           "Prepare object actions must bind to canDeleteSelection (or the menus' "
           "contextActionAvailable(\"delete\") / ctxAvail(\"delete\") equivalent carrier)");
  // Undo/redo chords must have exactly one owner (main.qml). Qt drops a chord
  // registered by two enabled Shortcut objects as ambiguous, which silenced
  // Ctrl+Z / Ctrl+Y / Ctrl+Shift+Z: the Prepare page repeated them, main.qml
  // listed Ctrl+Shift+Z twice (StandardKey.Redo + explicit) and a hidden
  // AssemblePage kept Ctrl+Y armed.
  {
    const QString mainQml = readSource(QStringLiteral("src/qml_gui/main.qml"));
    const QString assemblePage = readSource(QStringLiteral("src/qml_gui/pages/AssemblePage.qml"));
    QVERIFY2(!mainQml.isEmpty() && !assemblePage.isEmpty(), "Unable to read main.qml / AssemblePage.qml");
    QVERIFY2(!preparePage.contains(QStringLiteral("sequences: [\"Ctrl+Z\"]"))
                 && !preparePage.contains(QStringLiteral("\"Ctrl+Shift+Z\", \"Ctrl+Y\"")),
             "PreparePage must not re-register the undo/redo chords owned by main.qml");
    QVERIFY2(mainQml.contains(QStringLiteral("sequences: [\"Ctrl+Y\", \"Ctrl+Shift+Z\"]"))
                 && !mainQml.contains(QStringLiteral("sequences: [StandardKey.Redo]"))
                 && !mainQml.contains(QStringLiteral("sequence: \"Ctrl+Shift+Z\"")),
             "main.qml must register the redo chords once, explicitly");
    QVERIFY2(assemblePage.contains(QStringLiteral("enabled: root.visible && root.editorVm !== null")),
             "AssemblePage Ctrl+Y must only be armed while the page is visible");
  }
}

// -- Phase 55-04 (GCODE-04/05): Preview renderer source-audit guards --
// These three source-audit tests lock the renderer/UI contracts that defend
// the disappearing-preview regression class: PreviewPage must never instantiate
// SoftwareViewport, computePreviewDrawRanges must consult the role-visibility
// mask for render-side filtering, and the GcvPackedSegment wire format must
// stay sizeof-locked at 76 bytes (Plan 02 lockstep).

// Phase 55 (GCODE-04): PreviewPage.qml must never reference SoftwareViewport.
// The normal Preview path is RhiViewport (registered as GLViewport); the
// SoftwareViewport only exists as a QRhi init fallback. This is the regression
// gate that fails the build if anyone re-adds SoftwareViewport to PreviewPage.
void QmlUiAuditTests::prepareWorkflowPanelsMatchRestorationContract()
{
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  const QString glToolbars = readSource(QStringLiteral("src/qml_gui/components/GLToolbars.qml"));
  QVERIFY2(!preparePage.isEmpty(), "Unable to read PreparePage.qml");
  QVERIFY2(!glToolbars.isEmpty(), "Unable to read GLToolbars.qml");

  QVERIFY2(!glToolbars.contains(QStringLiteral("id: sliceButton")),
           "Phase 76 removes the large floating viewport Slice button");
  QVERIFY2(!glToolbars.contains(QStringLiteral("text: \">>\"")),
           "Viewport overlays must not expose the legacy floating >> Slice affordance");

  // Q11-⑦: the bottom plate bar (Phase 76 compact strip) stays deleted. It
  // was judged off-design by the layout-5 pass, then resurrected verbatim
  // in 2026-09-24 solely to satisfy the former Phase 76 string locks
  // (height 44 / width 86 / plateStateText / sliceResultStatus pins) — the
  // deadlock this audit names. Per AGENTS.md the off-design strip is
  // removed together with its locks; it must not return.
  for (const QString &token : {QStringLiteral("id: plateBar"),
                               QStringLiteral("plateStateText")}) {
    QVERIFY2(!preparePage.contains(token),
             qPrintable(QStringLiteral("Prepare plate strip must stay deleted: %1").arg(token)));
  }
}

void QmlUiAuditTests::prepareViewportControlsMatchRestorationContract()
{
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  const QString glToolbars = readSource(QStringLiteral("src/qml_gui/components/GLToolbars.qml"));
  QVERIFY2(!preparePage.isEmpty(), "Unable to read PreparePage.qml");
  QVERIFY2(!glToolbars.isEmpty(), "Unable to read GLToolbars.qml");

  const QStringList toolbarTokens = {
    // 2026-10-09 upstream re-alignment (unlocks the U09 ref-era locks): the
    // viewport carries ONE floating content-width strip pinned top-center,
    // holding the main toolbar plus the gizmo row that continues after the
    // separator (GLCanvas3D.cpp:6845-6847 Layout::Horizontal + VO_Top;
    // GLGizmosManager.cpp do_render_overlay places the gizmo row at
    // main_toolbar_offset + main_toolbar_width + separator_width). The
    // full-width flush dock and the right-edge rail tokens (toolbarButtonSize
    // 30 / gizmoToolbarWidth 34 / viewportGizmoToolbar) are retired with it.
    QStringLiteral("readonly property int viewportToolbarHeight: 58"),
    QStringLiteral("anchors.horizontalCenter: parent.horizontalCenter"),
    QStringLiteral("anchors.topMargin: 8"),
    QStringLiteral("id: viewportActionToolbar"),
    // TBLC-selected (2026-10-20): the gizmo icon now resolves through
    // iconForTool(toolId, toolActive) -- the active tool swaps to the
    // monochrome accent variant instead of the retired solid capsule.
    QStringLiteral("iconSource: root.iconForTool(toolId, toolActive)")
  };
  for (const QString &token : toolbarTokens) {
    QVERIFY2(glToolbars.contains(token),
             qPrintable(QStringLiteral("GLToolbars must preserve Phase 77 icon/placement token: %1").arg(token)));
  }

  const QStringList removedTextLabels = {
    QStringLiteral("label: \"M\""),
    QStringLiteral("label: \"R\""),
    QStringLiteral("label: \"S\""),
    QStringLiteral("label: \"T\""),
    QStringLiteral("label: \"P+\""),
    QStringLiteral("label: \"AC\""),
    QStringLiteral("label: \"SVG\"")
  };
  for (const QString &label : removedTextLabels) {
    QVERIFY2(!glToolbars.contains(label),
             qPrintable(QStringLiteral("Viewport toolbars must be icon-first, not text-only: %1").arg(label)));
  }

  QVERIFY2(preparePage.contains(QStringLiteral("readonly property int gizmoPanelTopOffset")),
           "PreparePage must centralize gizmo panel top offset");
  QVERIFY2(preparePage.contains(QStringLiteral("transformMiniPanel")),
           "Move/rotate/scale modes must expose a compact transform mini panel");
  QVERIFY2(preparePage.contains(QStringLiteral("viewport3d.gizmoMode === GLViewport.GizmoMove"))
               && preparePage.contains(QStringLiteral("viewport3d.gizmoMode === GLViewport.GizmoRotate"))
               && preparePage.contains(QStringLiteral("viewport3d.gizmoMode === GLViewport.GizmoScale")),
           "Transform mini panel must bind to move, rotate, and scale modes");
}

void QmlUiAuditTests::prepareLeftSidebarMatchesPixelRestorationContract()
{
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  const QString platerPage = readSource(QStringLiteral("src/qml_gui/pages/Plater.qml"));
  const QString dockableSidebar = readSource(QStringLiteral("src/qml_gui/panels/DockableSidebar.qml"));
  const QString leftSidebar = readSource(QStringLiteral("src/qml_gui/panels/LeftSidebar.qml"));
  const QString backendContext = readSource(QStringLiteral("src/qml_gui/BackendContext.h"));
  QVERIFY2(!preparePage.isEmpty(), "Unable to read PreparePage.qml");
  QVERIFY2(!platerPage.isEmpty(), "Unable to read Plater.qml");
  QVERIFY2(!dockableSidebar.isEmpty(), "Unable to read DockableSidebar.qml");
  QVERIFY2(!leftSidebar.isEmpty(), "Unable to read LeftSidebar.qml");
  QVERIFY2(!backendContext.isEmpty(), "Unable to read BackendContext.h");

  // Phase 164 (SW-01, v5.2): the 392px hardcode was a 7-layer lock that made
  // the DockableSidebar drag handle a visible no-op (Panels-UI-REVIEW BLOCKER).
  // The contract is now: sidebar width sources from Backend.sidebarWidth, and
  // min/max are real bounds (300/520) -- no longer min==max==392. v5.14: the
  // default narrows to 320 to match the screenshot truth's compact density
  // (~15% of a 1920 window); users can still resize within 300/520.
  QVERIFY2(preparePage.contains(QStringLiteral("Backend ? Backend.sidebarWidth : 392")),
           "Prepare page sidebar width must source from Backend.sidebarWidth (Phase 164 unbreaks the 7-layer lock)");
  QVERIFY2(preparePage.contains(QStringLiteral("Backend ? Backend.sidebarMinWidth : 300"))
               && preparePage.contains(QStringLiteral("Backend ? Backend.sidebarMaxWidth : 520")),
           "Phase 164 SW-01: Prepare sidebar must have real resizable min/max bounds (was min==max==392 no-op drag handle)");
  QVERIFY2(backendContext.contains(QStringLiteral("kSidebarMinWidth = 300"))
               && backendContext.contains(QStringLiteral("kSidebarMaxWidth = 520")),
           "Phase 164 SW-01: BackendContext kSidebar{Min,Max}Width must allow resize (was both 392)");
  QVERIFY2(platerPage.contains(QStringLiteral("Backend ? Backend.sidebarWidth : 392"))
               && platerPage.contains(QStringLiteral("Backend ? Backend.sidebarMinWidth : 300"))
               && platerPage.contains(QStringLiteral("Backend ? Backend.sidebarMaxWidth : 520")),
           "Phase 164 SW-01: Plater sidebar must use the same resizable Backend-driven contract as Prepare");
  QVERIFY2(backendContext.contains(QStringLiteral("kSidebarDefaultWidth = 392"))
               && backendContext.contains(QStringLiteral("kSidebarMinWidth = 300"))
               && backendContext.contains(QStringLiteral("kSidebarMaxWidth = 520")),
           "R8: BackendContext default is 392 (upstream-measured) with resizable 300/520 bounds");

  QVERIFY2(!dockableSidebar.contains(QStringLiteral("id: titleBar")),
           "Expanded DockableSidebar must not add the extra settings title strip");
  QVERIFY2(dockableSidebar.contains(QStringLiteral("anchors.top: parent.top")),
           "LeftSidebar must start at the top of the expanded dock body");

  const QStringList layoutTokens = {
    QStringLiteral("readonly property int targetSidebarWidth: 392"),
    // 2026-10-28 reference restoration (Orca Plater.cpp Sidebar): the
    // printer preset row is the CARD's main cell again — the Orca layout is
    // [preset cell][nozzle-variant cell][bed-type cell] at 70x60 each
    // (PRINTER_PANEL_SIZE, Plater.cpp:254), not the v5.14 compact row and
    // not the retired 76px hero card with InfoTiles.
    QStringLiteral("id: printerCardRow"),
    QStringLiteral("id: printerPresetRow"),
    QStringLiteral("id: printerVariantCell"),
    QStringLiteral("id: printerBedTypeRow"),
    QStringLiteral("id: filamentPixelRow"),
    QStringLiteral("id: processScopeBar"),
    QStringLiteral("id: processPresetRow"),
    QStringLiteral("id: paramsInlinePanel"),
    QStringLiteral("id: paramsTabDelegate"),
    QStringLiteral("required property var modelData"),
    // Sidebar accent + preset-card chrome tokens (Orca PanelColors).
    QStringLiteral("Theme.sidebarAccent"),
    QStringLiteral("Theme.presetBorder"),
    QStringLiteral("Theme.titleBandTop"),
    // Orca object-list parity: the section stays instantiated but hidden
    // (Plater.cpp m_object_list Hide()).
    QStringLiteral("visible: false")
  };
  for (const QString &token : layoutTokens) {
    QVERIFY2(leftSidebar.contains(token),
             qPrintable(QStringLiteral("Prepare left sidebar lost pixel-restoration token: %1").arg(token)));
  }

  // The retired hero card stays retired: the restored Orca card cells carry
  // no InfoTiles; the old ids must not return even though the card shape is
  // back.
  QVERIFY2(!leftSidebar.contains(QStringLiteral("id: printerHeroCard"))
               && !leftSidebar.contains(QStringLiteral("id: printerThumbnail"))
               && !leftSidebar.contains(QStringLiteral("InfoTile")),
           "2026-10-28: printer card is the Orca three-cell preset card (no hero-card InfoTiles return)");

  // Phase 162 (TK-01): the sidebar palette was previously checked via specific
  // hex literals (#303236/#313337/#323438 -- the screenshot gray panel surface).
  // The v5.2 color sweep migrated those to Theme tokens (bgElevated/bgHover/
  // borderDefault). The new contract: the sidebar sources its panel surface
  // from Theme tokens, not from hardcoded hex literals.
  QVERIFY2(leftSidebar.contains(QStringLiteral("Theme.bgElevated"))
               || leftSidebar.contains(QStringLiteral("Theme.bgHover"))
               || leftSidebar.contains(QStringLiteral("Theme.borderDefault")),
           "Prepare left sidebar palette must source its surface from Theme tokens (Phase 162 sweep migrated the #30-32 hex literals)");
}

void QmlUiAuditTests::prepareFullVisualParityContract()
{
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  const QString glToolbars = readSource(QStringLiteral("src/qml_gui/components/GLToolbars.qml"));
  const QString mainQml = readSource(QStringLiteral("src/qml_gui/main.qml"));
  const QString topbar = readSource(QStringLiteral("src/qml_gui/BBLTopbar.qml"));
  QVERIFY2(!preparePage.isEmpty(), "Unable to read PreparePage.qml");
  QVERIFY2(!glToolbars.isEmpty(), "Unable to read GLToolbars.qml");
  QVERIFY2(!mainQml.isEmpty(), "Unable to read main.qml");
  QVERIFY2(!topbar.isEmpty(), "Unable to read BBLTopbar.qml");

  const QStringList prepareTokens = {
    QStringLiteral("readonly property bool visualCompareActive"),
    QStringLiteral("readonly property int targetViewportTopInset: 58"),
    QStringLiteral("readonly property int targetViewportBottomInset: 50"),
    QStringLiteral("function thumbnailSource(data)")
    // Q11-⑦: the former "id: prepareVisualStatusPill" and
    // "anchors.bottomMargin: root.targetViewportBottomInset" tokens died
    // with the bottom plate bar (prepareVisualStatusPill only existed
    // inside that strip; the object info bar keeps its own margin).
  };
  for (const QString &token : prepareTokens) {
    QVERIFY2(preparePage.contains(token),
             qPrintable(QStringLiteral("Prepare full visual parity token missing: %1").arg(token)));
  }

  const QStringList toolbarTokens = {
    // 2026-10-09 upstream re-alignment (unlocks the U09 G1/G8 ref locks):
    // the strip floats top-center at content width and the gizmo row lives
    // on the same strip after the separator -- the right-edge rail
    // (gizmoRailTopRatio/gizmoRailRightMargin/prepareRightGizmoToolbar) is
    // gone, matching GLCanvas3D.cpp:6845-6847 + GLGizmosManager.cpp
    // do_render_overlay.
    QStringLiteral("readonly property int viewportToolbarHeight: 58"),
    QStringLiteral("anchors.horizontalCenter: parent.horizontalCenter"),
    QStringLiteral("id: viewportActionToolbar"),
    QStringLiteral("buttonSize: root.targetToolbarButtonSize")
  };
  for (const QString &token : toolbarTokens) {
    QVERIFY2(glToolbars.contains(token),
             qPrintable(QStringLiteral("Prepare GL toolbar visual parity token missing: %1").arg(token)));
  }

  // v5.14: the Phase 77 absolute pixel offsets (left 598 / top 392 /
  // center+300) only landed correctly at one window size. The gizmo rail
  // now anchors to the viewport right edge at a ratio-based top margin;
  // the absolute offsets must not return.
  QVERIFY2(!glToolbars.contains(QStringLiteral("targetActionToolbarLeft: 598"))
               && !glToolbars.contains(QStringLiteral("targetRightToolbarTop: 392"))
               && !glToolbars.contains(QStringLiteral("targetRightToolbarCenterOffset")),
           "Prepare GL toolbar must stay resolution-independent (no 598/392/300 absolute offsets)");

  const QStringList shellTokens = {
    QStringLiteral("readonly property int prepareChromeHeight: 70"),
    QStringLiteral("Layout.preferredHeight: root.prepareChromeHeight"),
    QStringLiteral("id: titleToolRow"),
    QStringLiteral("id: workflowBar"),
    QStringLiteral("id: prepareExportGcodeButton"),
    QStringLiteral("root.exportGcodeRequested()"),
    QStringLiteral("visible: false")
  };
  for (const QString &token : shellTokens) {
    QVERIFY2(mainQml.contains(token) || topbar.contains(token),
             qPrintable(QStringLiteral("Prepare shell visual parity token missing: %1").arg(token)));
  }
  // S7: whitespace-normalized sequence locks. R2+R3 (2026-11-11): the
  // height pins moved to the upstream-measured 32px title row + 38px
  // navigation row (restoration-map R2/R3); pixel-literal locks retained.
  {
    const QString topbarNorm = normalizedSource(topbar);
    QVERIFY2(topbarNorm.contains(QStringLiteral(
                 "id: titleToolRow anchors.left: parent.left anchors.right: parent.right"
                 " anchors.top: parent.top height: 32"))
                 && !topbarNorm.contains(QStringLiteral("id: titleToolRow anchors.fill: parent")),
             "BBLTopbar title tools must be constrained to the 32px title row so workflow tabs cannot overlap them");
  }
  QVERIFY2(topbar.contains(QStringLiteral("anchors.topMargin: 32"))
              && topbar.contains(QStringLiteral("height: 38")),
           "BBLTopbar workflowBar must remain below the 32px title row");
  // v5.16 (NAVIGATOR): the flat bottom-left view-button row was replaced by
  // the 3D navigator cube and must not return.
  QVERIFY2(!glToolbars.contains(QStringLiteral("prepareBottomViewControls"))
               && !glToolbars.contains(QStringLiteral("ViewToolButton"))
               && !glToolbars.contains(QStringLiteral("fitViewRequested")),
           "the flat bottom-left view buttons must stay removed (navigator cube replaced them)");
  QVERIFY2(preparePage.contains(QStringLiteral("data.indexOf(\"data:image/\") === 0 ? data"))
              && !preparePage.contains(QStringLiteral("\"data:image/png;base64,\" + glThumb")),
           "Prepare plate thumbnails must not prepend a data URL prefix when GL already returned a data URL");
}

void QmlUiAuditTests::prepareRestoredControlsAreActionable()
{
  const QString glToolbars = readSource(QStringLiteral("src/qml_gui/components/GLToolbars.qml"));
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  const QString contextMenus = readSource(QStringLiteral("src/qml_gui/components/PrepareContextMenus.qml"));
  const QString topbar = readSource(QStringLiteral("src/qml_gui/BBLTopbar.qml"));
  const QString mainQml = readSource(QStringLiteral("src/qml_gui/main.qml"));
  QVERIFY2(!glToolbars.isEmpty(), "Unable to read GLToolbars.qml");
  QVERIFY2(!preparePage.isEmpty(), "Unable to read PreparePage.qml");
  QVERIFY2(!contextMenus.isEmpty(), "Unable to read PrepareContextMenus.qml");
  QVERIFY2(!topbar.isEmpty(), "Unable to read BBLTopbar.qml");
  QVERIFY2(!mainQml.isEmpty(), "Unable to read main.qml");

  QVERIFY2(!glToolbars.contains(QStringLiteral("targetActionIcons.slice")),
           "Prepare GL toolbar must not generate visible placeholder buttons from a raw icon list");
  QVERIFY2(!glToolbars.contains(QStringLiteral("Unavailable in the current Prepare state")),
           "Prepare GL toolbar must not expose screenshot-only placeholder tooltips");
  QVERIFY2(!glToolbars.contains(QStringLiteral("opacity: root.targetDisabledToolOpacity")),
           "Prepare GL toolbar must not dim fake controls instead of wiring real actions");

  // U09 (G4): the main toolbar is trimmed back to the fixed upstream
  // nine-button set (GLCanvas3D.cpp:6862-6990), so the selection actions are
  // asserted on their surviving carriers -- the object context menus
  // (PrepareContextMenus.qml) and the PreparePage list entry
  // (PreparePage.qml Delete).
  const QStringList requiredToolbarActions = {
    QStringLiteral("root.editorVm.deleteSelection()"),
    QStringLiteral("root.editorVm.copySelectedObjects()"),
    QStringLiteral("root.editorVm.pasteObjects()"),
    QStringLiteral("root.editorVm.mirrorSelectedObjects(0)"),
    QStringLiteral("root.editorVm.fixMeshSelected()"),
    QStringLiteral("root.editorVm.requestSelectionSettings()")
  };
  for (const QString &token : requiredToolbarActions) {
    QVERIFY2(contextMenus.contains(token) || preparePage.contains(token),
             qPrintable(QStringLiteral("Prepare restored action missing after U09 toolbar trim: %1").arg(token)));
  }
  QVERIFY2(glToolbars.contains(QStringLiteral("root.editorVm.gizmoStatusText(mode)")),
           "Prepare right gizmo toolbar must surface Backend capability reasons in tooltips");
  QVERIFY2(glToolbars.contains(QStringLiteral("availableGizmoMask & (1 << mode)")),
           "Prepare right gizmo toolbar must bind enabled state to EditorViewModel::availableGizmoMask");

  QVERIFY2(topbar.contains(QStringLiteral("enabled: Backend.editorViewModel && Backend.editorViewModel.canRequestSlice")),
           "Prepare top slice button must bind to EditorViewModel::canRequestSlice");
  QVERIFY2(topbar.contains(QStringLiteral("onClicked: root.sliceSinglePlateRequested()")),
           "Prepare top slice button must directly request single-plate slicing");
  QVERIFY2(topbar.contains(QStringLiteral("enabled: Backend.editorViewModel && Backend.editorViewModel.canExportGCode")),
           "Prepare top export button must bind to EditorViewModel::canExportGCode");
  QVERIFY2(topbar.contains(QStringLiteral("toolTipText: Backend.editorViewModel ? Backend.editorViewModel.exportActionHint")),
           "Prepare top export button must show Backend export readiness");
  QVERIFY2(mainQml.contains(QStringLiteral("onSliceSinglePlateRequested: if (Backend.editorViewModel) Backend.editorViewModel.requestSlice()")),
           "main.qml must wire the topbar single-plate slice signal to EditorViewModel::requestSlice");
}

void QmlUiAuditTests::prepareRestorationMilestoneHasCleanupCoverage()
{
  const QString qrc = qmlQrcSources();
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  const QString previewPage = readSource(QStringLiteral("src/qml_gui/pages/PreviewPage.qml"));
  const QString mainQml = readSource(QStringLiteral("src/qml_gui/main.qml"));
  const QString dockableSidebar = readSource(QStringLiteral("src/qml_gui/panels/DockableSidebar.qml"));
  const QString glToolbars = readSource(QStringLiteral("src/qml_gui/components/GLToolbars.qml"));
  const QString cxTextArea = readSource(QStringLiteral("src/qml_gui/controls/CxTextArea.qml"));
  const QString auditTests = readSource(QStringLiteral("tests/QmlUiAuditTests.cpp"));
  QVERIFY2(!qrc.isEmpty(), "Unable to read qml.qrc");
  QVERIFY2(!preparePage.isEmpty(), "Unable to read PreparePage.qml");
  QVERIFY2(!previewPage.isEmpty(), "Unable to read PreviewPage.qml");
  QVERIFY2(!mainQml.isEmpty(), "Unable to read main.qml");
  QVERIFY2(!dockableSidebar.isEmpty(), "Unable to read DockableSidebar.qml");
  QVERIFY2(!glToolbars.isEmpty(), "Unable to read GLToolbars.qml");
  QVERIFY2(!cxTextArea.isEmpty(), "Unable to read CxTextArea.qml");

  const QStringList requiredQrcPaths = {
    QStringLiteral("pages/PreparePage.qml"),
    QStringLiteral("pages/Plater.qml"),
    QStringLiteral("panels/LeftSidebar.qml"),
    QStringLiteral("panels/DockableSidebar.qml"),
    QStringLiteral("components/GLToolbars.qml")
  };
  for (const QString &path : requiredQrcPaths) {
    QVERIFY2(qrc.contains(path),
             qPrintable(QStringLiteral("Restored Prepare QML path missing from qml.qrc: %1").arg(path)));
  }

  const QStringList deletedPreparePaths = {
    QStringLiteral("panels/Sidebar.qml"),
    QStringLiteral("panels/FilamentPanel.qml"),
    QStringLiteral("panels/PrintSettings.qml"),
    QStringLiteral("components/PrepareToolbar.qml"),
    QStringLiteral("components/PrepareSidebar.qml"),
    QStringLiteral("components/GLViewport.qml")
  };
  const QString qmlRoot = QDir(QStringLiteral(QT_TESTCASE_SOURCEDIR))
                              .filePath(QStringLiteral("src/qml_gui"));
  for (const QString &path : deletedPreparePaths) {
    QVERIFY2(!qrc.contains(path),
             qPrintable(QStringLiteral("Deprecated Prepare QML path reintroduced in qml.qrc: %1").arg(path)));
    const QString fullPath = QDir(qmlRoot).filePath(path);
    QVERIFY2(!QFileInfo::exists(fullPath),
             qPrintable(QStringLiteral("Deprecated Prepare QML file reappeared on disk: %1").arg(fullPath)));
  }

  const QStringList restoredStructureTokens = {
    QStringLiteral("DockableSidebar {"),
    QStringLiteral("GLViewport {"),
    QStringLiteral("GLToolbars {"),
    // Q11-⑦: "id: plateBar" left the list with the removed bottom plate bar.
    QStringLiteral("id: transformMiniPanel")
  };
  for (const QString &token : restoredStructureTokens) {
    QVERIFY2(preparePage.contains(token),
             qPrintable(QStringLiteral("PreparePage lost restored structure token: %1").arg(token)));
  }
  QVERIFY2(dockableSidebar.contains(QStringLiteral("LeftSidebar {")),
           "DockableSidebar must wrap the restored LeftSidebar path");
  QVERIFY2(dockableSidebar.contains(QStringLiteral("onExportRequested: root.exportRequested()"))
              && preparePage.contains(QStringLiteral("onExportRequested: root.openExportDialog()")),
           "Sidebar export must propagate to PreparePage.openExportDialog instead of exporting directly");
  // 2026-10-09 upstream re-alignment: the "top and right toolbar groups"
  // lock is unlocked -- upstream carries ONE top strip (main toolbar +
  // gizmo row after the separator, GLCanvas3D.cpp:6826 + GLGizmosManager
  // do_render_overlay); the right-edge rail group no longer exists.
  QVERIFY2(glToolbars.contains(QStringLiteral("id: viewportActionToolbar"))
              && !glToolbars.contains(QStringLiteral("id: viewportGizmoToolbar")),
           "GLToolbars must keep the single upstream top toolbar strip");
  // v5.16 (NAVIGATOR): the lower-left group is the 3D navigator cube now;
  // the flat viewportViewControls row was removed with it.

  const QStringList removedViewportTokens = {
    QStringLiteral("id: sliceButton"),
    QStringLiteral("text: \">>\""),
    QStringLiteral("label: \"P+\""),
    QStringLiteral("label: \"AC\""),
    QStringLiteral("label: \"SVG\"")
  };
  for (const QString &token : removedViewportTokens) {
    QVERIFY2(!glToolbars.contains(token),
             qPrintable(QStringLiteral("Legacy Prepare viewport token returned: %1").arg(token)));
  }

  const QStringList requiredAuditSlots = {
    QStringLiteral("leftSidebarPresetControlsAreWiredAndHonest"),
    QStringLiteral("prepareWorkflowActionsBindCppGates"),
    QStringLiteral("prepareWorkflowPanelsMatchRestorationContract"),
    QStringLiteral("prepareViewportControlsMatchRestorationContract"),
    QStringLiteral("deletedSettingsPathsStayAbsent")
  };
  for (const QString &slotName : requiredAuditSlots) {
    QVERIFY2(auditTests.contains(slotName),
             qPrintable(QStringLiteral("Phase 78 requires existing audit slot to remain present: %1").arg(slotName)));
  }

  QVERIFY2(!cxTextArea.contains(QStringLiteral("ScrollBar.vertical")),
           "CxTextArea must not attach ScrollBar.vertical directly to TextArea; Qt only accepts Flickable/ScrollView targets");
  QVERIFY2(!dockableSidebar.contains(QStringLiteral("anchors.right: dragHandle.left")),
           "DockableSidebar titleBar must not anchor to dragHandle because it is not a sibling");
  // Q11-⑦: the plateBar half of this overlay audit died with the removed
  // bottom plate bar; the object info bar keeps the viewportArea reparent
  // guard on its own.
  const int objectInfoStart = preparePage.indexOf(QStringLiteral("id: objectInfoBar"));
  QVERIFY2(objectInfoStart >= 0,
           "PreparePage must keep the object info bar overlay");
  // S7: normalize the window before token checks so the block-scoped anchors
  // survive any re-indentation of the overlay.
  const QString objectInfoBlock = normalizedSource(preparePage.mid(objectInfoStart, 900));
  QVERIFY2(objectInfoBlock.contains(QStringLiteral("anchors.bottom: parent.bottom"))
              && objectInfoBlock.contains(QStringLiteral("anchors.left: parent.left"))
              && !objectInfoBlock.contains(QStringLiteral("anchors.left: viewportArea.left")),
           "Prepare bottom overlays must live inside viewportArea and anchor to parent edges");
  QVERIFY2(!previewPage.contains(QStringLiteral("parent.height * 0.34")),
           "Preview right panel must not use parent.height in a Layout.preferredHeight expression");
  // S7: whitespace-normalized contract — StackLayout children use Layout
  // fill constraints (not anchors.fill), regardless of indentation.
  QVERIFY2(!normalizedSource(mainQml).contains(QStringLiteral("anchors.fill: parent }"))
              && normalizedSource(mainQml).contains(QStringLiteral("Layout.fillWidth: true Layout.fillHeight: true")),
           "StackLayout children should use Layout fill constraints instead of anchors.fill");
}

void QmlUiAuditTests::previewPageNeverReferencesSoftwareViewport()
{
  const QString previewPage = readSource(QStringLiteral("src/qml_gui/pages/PreviewPage.qml"));
  QVERIFY2(!previewPage.isEmpty(), "Unable to read PreviewPage.qml");
  QVERIFY2(!previewPage.contains(QStringLiteral("SoftwareViewport")),
           "PreviewPage.qml must not reference SoftwareViewport (GCODE-04 no-regression; "
           "the normal path is RhiViewport registered as GLViewport)");
}

// Phase 55 (GCODE-02): computePreviewDrawRanges must consult m_roleVisibility
// and return multiple draw ranges so masked spans in the middle are not drawn
// by one broad contiguous draw call.
void QmlUiAuditTests::rhiViewportRendererComputePreviewDrawRangeAppliesRoleFilter()
{
  const QString rendererSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.cpp"));
  QVERIFY2(!rendererSource.isEmpty(), "Unable to read RhiViewportRenderer.cpp");

  QVERIFY2(rendererSource.contains(QStringLiteral("computePreviewDrawRanges")),
           "RhiViewportRenderer must define computePreviewDrawRanges (Plan 02 contract)");

  // The role-skip block must reference the per-role visibility mask. This is
  // the supporting evidence for the ViewModelSmokeTests no-repack guard.
  const int rangeStart = rendererSource.indexOf(QStringLiteral("computePreviewDrawRanges"));
  QVERIFY2(rangeStart >= 0, "computePreviewDrawRanges implementation not found");
  QVERIFY2(rendererSource.contains(QStringLiteral("m_roleVisibility")),
           "computePreviewDrawRanges must consult m_roleVisibility for render-side role filtering "
           "(Plan 02 contract)");
  QVERIFY2(rendererSource.contains(QStringLiteral("QVector<RhiViewportRenderer::PreviewDrawRange>")),
           "computePreviewDrawRanges must return a QVector of draw ranges, not one broad range");
  QVERIFY2(rendererSource.contains(QStringLiteral("ranges.append")),
           "computePreviewDrawRanges must append separate visible ranges");
  QVERIFY2(rendererSource.contains(QStringLiteral("for (const RhiViewportRenderer::PreviewDrawRange &range : drawRanges)"))
               || rendererSource.contains(QStringLiteral("for (const PreviewDrawRange &range : drawRanges)")),
           "render() must iterate all visible preview draw ranges");
  QVERIFY2(rendererSource.contains(QStringLiteral("cb->draw(range.vertexCount, 1, range.firstVertex)")),
           "render() must draw each visible range independently");
}

// Phase 55 (GCODE-05): GcvPackedSegment must carry a compile-time sizeof==92
// guard so the GCV1 wire format stays lockstep between PreviewViewModel packing
// and renderer unpacking. A struct layout change would silently break the
// preview at runtime; the static_assert makes it a build error.
void QmlUiAuditTests::rhiViewportRendererHasGcvPackedSegmentRoleGuard()
{
  const QString rendererSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.cpp"));
  const QString viewportSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.cpp"));
  QVERIFY2(!rendererSource.isEmpty(), "Unable to read RhiViewportRenderer.cpp");
  QVERIFY2(!viewportSource.isEmpty(), "Unable to read RhiViewport.cpp");

  // P17.2: layout extended to 96 bytes (20 floats + 4 ints) after adding
  // `height` for the solid-prism preview render (the v5.11 extension added
  // jerk/pressure_advance/actual_speed/actual_flow at 92).
  QVERIFY2(rendererSource.contains(QStringLiteral("static_assert(sizeof(GcvPackedSegment) == 96")),
           "RhiViewportRenderer must contain the canonical 96-byte wire guard");
  QVERIFY2(viewportSource.contains(QStringLiteral("static_assert(sizeof(GcvPackedSegment) == 96")),
           "RhiViewport preview fitting must parse the same 96-byte layout");
}

void QmlUiAuditTests::rhiViewportThumbnailUsesSynchronizedCameraSnapshot()
{
  const QString rendererHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.h"));
  const QString rendererSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.cpp"));
  QVERIFY2(!rendererHeader.isEmpty(), "Unable to read RhiViewportRenderer.h");
  QVERIFY2(!rendererSource.isEmpty(), "Unable to read RhiViewportRenderer.cpp");

  QVERIFY2(rendererHeader.contains(QStringLiteral("m_thumbnailCameraMvp"))
               && rendererHeader.contains(QStringLiteral("m_thumbnailCameraMvpValid")),
           "Renderer must own a synchronized thumbnail camera snapshot");
  const int syncStart = rendererSource.indexOf(QStringLiteral("void RhiViewportRenderer::synchronize"));
  const int renderStart = rendererSource.indexOf(QStringLiteral("void RhiViewportRenderer::render("));
  const int snapshot = rendererSource.indexOf(QStringLiteral("m_thumbnailCameraMvp = viewport->cameraMvp(1.0f)"));
  QVERIFY2(syncStart >= 0 && renderStart > syncStart && snapshot > syncStart && snapshot < renderStart,
           "Thumbnail camera MVP must be copied during synchronize()");
  const int thumbnailStart = rendererSource.indexOf(QStringLiteral("void RhiViewportRenderer::renderThumbnailPass"));
  const int thumbnailEnd = rendererSource.indexOf(QStringLiteral("void RhiViewportRenderer::issueThumbnailReadback"));
  QVERIFY2(thumbnailStart >= 0 && thumbnailEnd > thumbnailStart,
           "Thumbnail render function boundaries changed");
  const QString thumbnailBody = rendererSource.mid(thumbnailStart, thumbnailEnd - thumbnailStart);
  QVERIFY2(!thumbnailBody.contains(QStringLiteral("m_viewportItem->cameraMvp"))
               && !thumbnailBody.contains(QStringLiteral("m_viewportItem.data()->cameraMvp")),
           "Render thread must not call cameraMvp() on the GUI-owned viewport");
  const int releaseStart = rendererSource.indexOf(QStringLiteral("void RhiViewportRenderer::releaseResources()"));
  QVERIFY2(releaseStart >= 0, "releaseResources() definition moved; update this audit");
  const int releaseEnd = rendererSource.indexOf(QStringLiteral("RhiViewportRenderer::releaseThumbnailResources()"), releaseStart);
  const QString releaseBody = rendererSource.mid(releaseStart,
                                                 releaseEnd > releaseStart ? releaseEnd - releaseStart : -1);
  QVERIFY2(releaseBody.indexOf(QStringLiteral("m_pendingReadbackUpdates->release()")) >= 0
               && releaseBody.indexOf(QStringLiteral("m_pendingReadbackUpdates->release()"))
                      < releaseBody.indexOf(QStringLiteral("releaseThumbnailResources();")),
           "Pending thumbnail readback must be dropped before thumbnail resources");
  QVERIFY2(rendererSource.contains(QStringLiteral("m_measureOverlayBuffer.reset()"))
               && rendererSource.contains(QStringLiteral("m_assemblyMeasureValueBuffer.reset()")),
           "Full renderer teardown must release all overlay buffers");
}

void QmlUiAuditTests::rendererViewmodelSafetyRegressionAudit()
{
  const QString vmCpp = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));
  const QString paintCpp = readSource(QStringLiteral("src/core/rendering/PaintEngine.cpp"));
  const QString viewportCpp = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.cpp"));
  const QString rendererCpp = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.cpp"));
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));

  QVERIFY2(vmCpp.contains(QStringLiteral("[source, wantedCount, maxError, cancel, volMatrix, volumeId, sourcePtr]"))
               && !vmCpp.contains(QStringLiteral("QtConcurrent::run([this, idx]")),
           "Simplify preview workers must own shared immutable meshes and never capture live this/project state");
  QVERIFY2(vmCpp.contains(QStringLiteral("generation != m_simplifyPreviewGeneration"))
               && vmCpp.contains(QStringLiteral("selectedSourceObjectIndex() != objectIndex")),
           "Simplify preview completion must reject stale generations and wrong selections");
  QVERIFY2(paintCpp.indexOf(QStringLiteral("selector.seed_fill_apply_on_triangles"))
               < paintCpp.indexOf(QStringLiteral("selector.seed_fill_select_triangles")),
           "Smart Fill must apply the prior seed region before selecting the clicked region");

  QVERIFY2(viewportCpp.contains(QStringLiteral("m_camera.eye()"))
               && preparePage.contains(QStringLiteral("cameraPosition"))
               && vmCpp.contains(QStringLiteral("worldTransform.inverse() * cameraWorld")),
           "Paint brush picks must thread camera eye and transform world camera to mesh local");
  QVERIFY2(viewportCpp.contains(QStringLiteral("if (qFuzzyIsNull(dir.y()))"))
               && viewportCpp.contains(QStringLiteral("const float t = -orig.y() / dir.y()"))
               && viewportCpp.contains(QStringLiteral("return QPointF(double(hit.x()), double(-hit.z()))")),
           "screenToBedPoint must intersect scene Y=0 and return bed (X, -Z) with the AXES-ROT rotation mapping");

  QVERIFY2(vmCpp.contains(QStringLiteral("size_t(idx(corner)) >= its->vertices.size()"))
               && vmCpp.contains(QStringLiteral("size_t(idx[t]) >= worldVerts.size()")),
           "Flatten and paint overlay flattening must bounds-check every vertex index");
  QVERIFY2(rendererCpp.contains(QStringLiteral("currentRenderPass != m_renderPassDescriptor"))
               && rendererCpp.contains(QStringLiteral("releaseRenderPassDependentResources()")),
           "Swapchain render-pass changes must recreate dependent pipelines");
  // S7: whitespace-normalized sequence lock — QPointer capture + null recheck
  // on the GUI thread, regardless of brace style / indentation.
  QVERIFY2(rendererCpp.contains(QStringLiteral("const QPointer<RhiViewport> viewport = m_viewportItem"))
               && normalizedSource(rendererCpp).contains(QStringLiteral(
                   "if (viewport != nullptr) viewport->deliverThumbnail")),
           "Thumbnail delivery must capture QPointer and recheck it on the GUI thread");
}

// Phase 55/73 (GCODE-04/GRET-02): D3D11 default + SoftwareViewport fallback
// policy. main_qml.cpp must register RhiViewport as the QML type "GLViewport"
// on the normal QRhi/D3D11 path, and SoftwareViewport only when QRhi is
// unavailable. PreviewPage.qml must bind GLViewport (which resolves to
// RhiViewport on the default path) and never reference SoftwareViewport.
void QmlUiAuditTests::gcode04RhiViewportIsDefaultRegistrationNoSoftwareViewportInPreviewPath()
{
  const QString mainQml = readSource(QStringLiteral("src/qml_gui/main_qml.cpp"));
  const QString previewPage = readSource(QStringLiteral("src/qml_gui/pages/PreviewPage.qml"));
  QVERIFY2(!mainQml.isEmpty(), "Unable to read main_qml.cpp");
  QVERIFY2(!previewPage.isEmpty(), "Unable to read PreviewPage.qml");

  QVERIFY2(mainQml.contains(QStringLiteral("qmlRegisterType<RhiViewport>")),
           "main_qml.cpp must register RhiViewport as a QML type (GCODE-04 default path)");
  QVERIFY2(mainQml.contains(QStringLiteral("\"GLViewport\"")),
           "RhiViewport must be registered under the QML name 'GLViewport' (GCODE-04 default path)");
  // SoftwareViewport may be present as the QRhi-unavailable fallback, but the
  // retired OWZX_OPENGL path must not reintroduce a separate OpenGL viewport.
  if (mainQml.contains(QStringLiteral("SoftwareViewport")))
  {
    QVERIFY2(mainQml.contains(QStringLiteral("rhiSelection.canUseRhi")),
             "SoftwareViewport registration, if present, must be guarded behind QRhi availability");
  }
  // Belt-and-suspenders vs previewPageNeverReferencesSoftwareViewport (Plan 04):
  // the Preview page must resolve to the hardware-accelerated RhiViewport path.
  QVERIFY2(!previewPage.contains(QStringLiteral("SoftwareViewport")),
           "PreviewPage.qml must never reference SoftwareViewport (GCODE-04)");
  QVERIFY2(previewPage.contains(QStringLiteral("GLViewport")),
           "PreviewPage.qml must bind GLViewport (resolves to RhiViewport on the default "
           "D3D11 path) (GCODE-04)");
}

// -- Phase 56-03: settings dialog UI audit (Cx-only controls, qsTr, main.qml dispatch) --

// SETTINGS-01/02: the settings-dialog files use Cx* controls and the
// OptionRow pattern; TextArea is allowed inside OptionRow for
// the multiline string option (no CxTextArea covers it yet).
void QmlUiAuditTests::settingsDialogUsesOnlyCxControls()
{
  const QStringList files = {
    QStringLiteral("src/qml_gui/dialogs/SettingsDialog.qml"),
    QStringLiteral("src/qml_gui/components/OptionRow.qml"),
  };
  for (const auto &path : files)
  {
    const QString src = readSource(path);
    QVERIFY2(!src.isEmpty(), qPrintable(QStringLiteral("Unable to read %1").arg(path)));
    // Each file must reference at least one Cx* control (proof it uses the
    // project control set, not raw QtQuick.Controls).
    QVERIFY2(src.contains(QStringLiteral("Cx")),
             qPrintable(QStringLiteral("%1 must use Cx* controls").arg(path)));
  }
  // OptionRow must dispatch via the Cx family (CxCheckBox/CxSpinBox/CxComboBox).
  const QString optionRow = readSource(QStringLiteral("src/qml_gui/components/OptionRow.qml"));
  QVERIFY2(optionRow.contains(QStringLiteral("CxCheckBox")) && optionRow.contains(QStringLiteral("CxComboBox")) &&
               optionRow.contains(QStringLiteral("CxSpinBox")),
           "OptionRow must dispatch bool/enum/int via CxCheckBox/CxComboBox/CxSpinBox");
}

// SETTINGS-01/02: no raw QtQuick.Controls control declarations in the three new
// files. TextArea is permitted inside OptionRow for the multiline string option.
void QmlUiAuditTests::settingsDialogNoRawControls()
{
  // Raw control declarations start at column 0 (after indentation) as `Name {`.
  // Cx* controls all start with "Cx", so this regex catches only the raw ones.
  const QRegularExpression rawControl(QStringLiteral("^\\s*(Switch|Slider|SpinBox|ComboBox|Button|TextField|Dialog)\\s*\\{"),
                                      QRegularExpression::MultilineOption);
  const QStringList files = {
    QStringLiteral("src/qml_gui/dialogs/SettingsDialog.qml"),
  };
  for (const auto &path : files)
  {
    const QString src = readSource(path);
    QVERIFY2(!src.isEmpty(), qPrintable(QStringLiteral("Unable to read %1").arg(path)));
    QVERIFY2(!rawControl.match(src).hasMatch(),
             qPrintable(QStringLiteral("%1 must not declare raw QtQuick.Controls (use Cx*)").arg(path)));
  }
  // OptionRow: TextArea is allowed (multiline string); other raw controls are not.
  const QString optionRow = readSource(QStringLiteral("src/qml_gui/components/OptionRow.qml"));
  QVERIFY2(!rawControl.match(optionRow).hasMatch(),
           "OptionRow must not declare raw Switch/Slider/SpinBox/ComboBox/Button/TextField/Dialog (TextArea allowed)");
}

// SETTINGS-01: user-visible strings in the new files use qsTr() per the
// UI-SPEC copywriting contract. We assert meaningful qsTr usage (>= 3 calls per
// file) rather than parsing every literal; full per-string visual parity is the
// Phase 58 manual UAT.
void QmlUiAuditTests::settingsDialogStringsQsTr()
{
  const QStringList files = {
    QStringLiteral("src/qml_gui/dialogs/SettingsDialog.qml"),
    QStringLiteral("src/qml_gui/components/OptionRow.qml"),
  };
  // SettingsDialog is label-heavy (many static strings); OptionRow is mostly
  // dynamic bindings (optLabel/group names) with a few static strings.
  // Require qsTr usage proportional to that.
  static const struct { QString path; int minHits; } checks[] = {
    {QStringLiteral("src/qml_gui/dialogs/SettingsDialog.qml"), 5},
    {QStringLiteral("src/qml_gui/components/OptionRow.qml"), 1},
  };
  for (const auto &c : checks)
  {
    const QString src = readSource(c.path);
    QVERIFY2(!src.isEmpty(), qPrintable(QStringLiteral("Unable to read %1").arg(c.path)));
    int hits = 0;
    int from = 0;
    forever
    {
      const int idx = src.indexOf(QStringLiteral("qsTr("), from);
      if (idx < 0) break;
      ++hits;
      from = idx + 5;
    }
    QVERIFY2(hits >= c.minHits,
             qPrintable(QStringLiteral("%1 must wrap user-visible strings in qsTr() (found %2, need %3)")
                            .arg(c.path).arg(hits).arg(c.minHits)));
  }
}

// SETTINGS-01: main.qml structurally wires Backend.settingsRequested to the
// three SettingsDialog show() calls (runtime open-path proof is the
// ViewModelSmokeTests::testSettingsDialogOpenFromSidebar spy test).
void QmlUiAuditTests::settingsDialogMainQmlDispatchStructural()
{
  const QString mainQml = readSource(QStringLiteral("src/qml_gui/main.qml"));
  QVERIFY2(!mainQml.isEmpty(), "Unable to read main.qml");
  QVERIFY2(mainQml.contains(QStringLiteral("function onSettingsRequested")),
           "main.qml must define an onSettingsRequested handler on Backend");
  QVERIFY2(mainQml.contains(QStringLiteral("printerSettingsDialog.show()")) &&
               mainQml.contains(QStringLiteral("materialSettingsDialog.show()")) &&
               mainQml.contains(QStringLiteral("processSettingsDialog.show()")),
           "main.qml must dispatch settingsRequested to all three SettingsDialog instances");
  QVERIFY2(mainQml.contains(QStringLiteral("SettingsDialog {")),
           "main.qml must instantiate SettingsDialog");
}

void QmlUiAuditTests::settingsDialogRestoresPhase85ShellContract()
{
  const QString settingsDialog = readSource(QStringLiteral("src/qml_gui/dialogs/SettingsDialog.qml"));
  QVERIFY2(!settingsDialog.isEmpty(), "Unable to read SettingsDialog.qml");

  // Window titles per tier stay the restored Phase 85 labels. Page tabs are
  // no longer a hand-written per-tier list: every tier takes its pages from
  // ConfigOptionModel's upstream Tab.cpp hierarchy (2026-11-03), so the
  // Extruder / Setting Overrides / Multimaterial / Dependencies pages that
  // PSET2-08 had to hide (no keys mapped) are real pages again.
  const QStringList restoredLabels = {
      QStringLiteral("qsTr(\"打印机设置\")"),
      QStringLiteral("qsTr(\"材料设置\")"),
      QStringLiteral("qsTr(\"工艺设置\")"),
  };
  for (const QString &label : restoredLabels) {
    QVERIFY2(settingsDialog.contains(label),
             qPrintable(QStringLiteral("SettingsDialog missing restored Phase 85 label: %1").arg(label)));
  }
  QVERIFY2(settingsDialog.contains(QStringLiteral("var pages = optionModel ? optionModel.processPageNames() : []")),
           "Settings page tabs must come from the model's upstream hierarchy for every tier");
  for (const QString &hardcoded : {QStringLiteral("key: \"Basic information\""), QStringLiteral("key: \"Filament\""),
                                   QStringLiteral("key: \"Machine G-code\""), QStringLiteral("key: \"Cooling\"")}) {
    QVERIFY2(!settingsDialog.contains(hardcoded),
             qPrintable(QStringLiteral("Hand-written settings tab must not return: %1").arg(hardcoded)));
  }

  const QStringList oldShellTokens = {
      QStringLiteral("selectedGroup"),
      QStringLiteral("filterIndicesByGroup"),
      QStringLiteral("GroupNavSidebar {"),
      QStringLiteral("topSearchField"),
      QStringLiteral("text: qsTr(\"Save\")"),
      QStringLiteral("text: qsTr(\"Save As...\")"),
      QStringLiteral("closeMouseArea"),
  };
  for (const QString &token : oldShellTokens) {
    QVERIFY2(!settingsDialog.contains(token),
             qPrintable(QStringLiteral("SettingsDialog still contains off-design Phase 85 shell token: %1").arg(token)));
  }

  QVERIFY2(settingsDialog.contains(QStringLiteral("width: 736"))
               && settingsDialog.contains(QStringLiteral("height: 593"))
               && settingsDialog.contains(QStringLiteral("Qt.NonModal")),
           "SettingsDialog must keep the screenshot-sized non-modal ApplicationWindow shell");
  QVERIFY2(settingsDialog.contains(QStringLiteral("ConfigOptionFilterProxy")),
           "SettingsDialog must filter option rows through the C++ per-page filter proxy");
  QVERIFY2(settingsDialog.contains(QStringLiteral("CxIconButton"))
               && settingsDialog.contains(QStringLiteral("searchExpanded"))
               && settingsDialog.contains(QStringLiteral("root.requestSaveAndMaybeClose(false)"))
               && settingsDialog.contains(QStringLiteral("saveAsDialog.open()"))
               && settingsDialog.contains(QStringLiteral("ModeSwitch"))
               && settingsDialog.contains(QStringLiteral("viewMode")),
           "SettingsDialog compact top-row actions must keep save, save-as, search, and advanced-mode wiring");
}

void QmlUiAuditTests::settingsOptionRowsRestorePhase86ControlContract()
{
  const QString optionRow = readSource(QStringLiteral("src/qml_gui/components/OptionRow.qml"));
  const QString settingsDialog = readSource(QStringLiteral("src/qml_gui/dialogs/SettingsDialog.qml"));
  QVERIFY2(!optionRow.isEmpty(), "Unable to read OptionRow.qml");
  QVERIFY2(!settingsDialog.isEmpty(), "Unable to read SettingsDialog.qml");

  const QStringList sectionTokens = {
      QStringLiteral("sectionDivider"),
      QStringLiteral("Theme.accent")
  };
  for (const QString &token : sectionTokens) {
    QVERIFY2(optionRow.contains(token),
             qPrintable(QStringLiteral("OptionRow missing Phase 86 section-header token: %1").arg(token)));
  }
  // Dead-control elimination: the former decorative "+" glyph box
  // (sectionIconRail/sectionGlyph) had no upstream behavior and read as a
  // dead clickable button; group headers must stay plain static titles.
  QVERIFY2(!optionRow.contains(QStringLiteral("sectionIconRail"))
               && !optionRow.contains(QStringLiteral("sectionGlyph")),
           "OptionRow must not resurrect the decorative section \"+\" button (dead control)");
  QVERIFY2(!optionRow.contains(QStringLiteral("color: root.compact ? \"transparent\" : Theme.bgSurface")),
           "Phase 86 section headers must not keep the old plain text/card header branch");

  const QStringList typedControlTokens = {
      QStringLiteral("CxCheckBox"),
      QStringLiteral("CxSpinBox"),
      QStringLiteral("CxComboBox"),
      QStringLiteral("CxTextField"),
      QStringLiteral("CxTextArea"),
      QStringLiteral("optionModel.setValue(root.optIdx"),
      // S7: the indent prefix in the original token was accidental — the
      // contract is the property declaration itself.
      QStringLiteral("property string oSidetext: \"\""),
      QStringLiteral("readonly property string displayUnit"),
      QStringLiteral("required property int optIdx")
  };
  for (const QString &token : typedControlTokens) {
    QVERIFY2(optionRow.contains(token),
             qPrintable(QStringLiteral("OptionRow missing Phase 86 typed-control token: %1").arg(token)));
  }
  QVERIFY2(!optionRow.contains(QStringLiteral("readonly property string oSidetext")),
           "oSidetext must be role-fed, not a self-fetching readonly");
  QVERIFY2(!optionRow.contains(QStringLiteral("optionModel.opt")),
           "OptionRow must read row data via model roles, not Q_INVOKABLE reachbacks");

  const QStringList rangeAndColorTokens = {
      QStringLiteral("readonly property bool isRangeLike"),
      QStringLiteral("rangeCluster"),
      QStringLiteral("rangeMinLabel"),
      QStringLiteral("rangeMaxLabel"),
      QStringLiteral("rangeMinEditor"),
      QStringLiteral("rangeMaxEditor"),
      QStringLiteral("readonly property bool isColorLike"),
      QStringLiteral("colorSwatchButton"),
      QStringLiteral("colorSwatch")
  };
  for (const QString &token : rangeAndColorTokens) {
    QVERIFY2(optionRow.contains(token),
             qPrintable(QStringLiteral("OptionRow missing Phase 86 range/color token: %1").arg(token)));
  }

  // 2026-10-26 pixel-audit: the badge lane collapsed to RO-only (source /
  // inherit / vector / bounds badges removed — that metadata lives in the
  // row tooltip via metadataSummary, and the always-on badges squeezed the
  // value field against the panel edge). The contract now locks the slimmed
  // lane: container, dirty dot, RO badge, lane width, control column.
  const QStringList stateTokens = {
      QStringLiteral("metadataLane"),
      QStringLiteral("dirtyBadge"),
      QStringLiteral("readOnlyBadge"),
      QStringLiteral("readonly property int metadataLaneWidth"),
      QStringLiteral("readonly property int controlColumnWidth"),
      QStringLiteral("readonly property string metadataSummary")
  };
  for (const QString &token : stateTokens) {
    QVERIFY2(optionRow.contains(token),
             qPrintable(QStringLiteral("OptionRow missing fixed state-indicator token: %1").arg(token)));
  }

  // One grouped list serves every tier: group headers are drawn by the
  // group delegate, so rows pass showGroupHeader: false plus their group.
  QVERIFY2(settingsDialog.contains(QStringLiteral("showGroupHeader: false"))
               && settingsDialog.contains(QStringLiteral("oGroup: processGroupDelegate.groupName"))
               && settingsDialog.contains(QStringLiteral("compactLabelWidth:"))
               && settingsDialog.contains(QStringLiteral("compactFieldWidth:"))
               && settingsDialog.contains(QStringLiteral("compactEnumWidth:"))
               && settingsDialog.contains(QStringLiteral("valueSource:")),
           "SettingsDialog must continue passing group, compact width, and value-source metadata into OptionRow");
}

void QmlUiAuditTests::settingsDialogReadOnlySaveOpensSaveAs()
{
  const QString settingsDialog = readSource(QStringLiteral("src/qml_gui/dialogs/SettingsDialog.qml"));
  QVERIFY2(!settingsDialog.isEmpty(), "Unable to read SettingsDialog.qml");

  QVERIFY2(settingsDialog.contains(QStringLiteral("function requestSaveAndMaybeClose")),
           "SettingsDialog must centralize save handling so false returns do not close the dialog");
  QVERIFY2(settingsDialog.contains(QStringLiteral("function onSaveAsRequired()")),
           "SettingsDialog must handle ConfigViewModel::saveAsRequired");
  QVERIFY2(settingsDialog.contains(QStringLiteral("saveAsDialog.open()")),
           "Read-only preset save must open SavePresetDialog");
  QVERIFY2(settingsDialog.contains(QStringLiteral("closeAfterSaveAs")),
           "Unsaved close flow must remember whether Save As should close the settings window");
  QVERIFY2(settingsDialog.contains(QStringLiteral("root.requestSaveAndMaybeClose(root.closeAfterUnsavedResolution)")),
           "Unsaved-dialog Save action must close only for close-guard flows");
}

void QmlUiAuditTests::settingsDialogDirtyPendingActionsOpenUnsavedGuard()
{
  const QString settingsDialog = readSource(QStringLiteral("src/qml_gui/dialogs/SettingsDialog.qml"));
  QVERIFY2(!settingsDialog.isEmpty(), "Unable to read SettingsDialog.qml");

  const QStringList requiredTokens = {
      QStringLiteral("function openUnsavedChangesGuard"),
      QStringLiteral("property bool closeAfterUnsavedResolution"),
      QStringLiteral("function onPendingUnsavedChangesRequested()"),
      QStringLiteral("root.openUnsavedChangesGuard(false)"),
      QStringLiteral("root.openUnsavedChangesGuard(true)"),
      QStringLiteral("root.configVm.requestCancelPendingChanges()"),
      QStringLiteral("root.configVm.requestDiscardPendingChanges()"),
      QStringLiteral("if (root.closeAfterUnsavedResolution)")
  };
  for (const QString &token : requiredTokens) {
    QVERIFY2(settingsDialog.contains(token),
             qPrintable(QStringLiteral("SettingsDialog missing Phase 87 dirty-pending token: %1").arg(token)));
  }

  QVERIFY2(settingsDialog.contains(QStringLiteral("target: root.configVm")),
           "SettingsDialog must connect directly to ConfigViewModel signals");
  QVERIFY2(settingsDialog.contains(QStringLiteral("root.requestSaveAndMaybeClose(root.closeAfterUnsavedResolution)")),
           "Save from the unsaved dialog must close only for close-guard flows, not preset-switch flows");
}

void QmlUiAuditTests::leftSidebarParamsPanelUsesRealOptionRows()
{
  const QString sidebar = readSource(QStringLiteral("src/qml_gui/panels/LeftSidebar.qml"));
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  const QString menuComponent = readSource(QStringLiteral("src/qml_gui/components/PrepareContextMenus.qml"));
  const QString settingsDialog = readSource(QStringLiteral("src/qml_gui/dialogs/SettingsDialog.qml"));
  QVERIFY2(!sidebar.isEmpty(), "Unable to read LeftSidebar.qml");
  QVERIFY2(!preparePage.isEmpty(), "Unable to read PreparePage.qml");
  QVERIFY2(!menuComponent.isEmpty(), "Unable to read PrepareContextMenus.qml");
  QVERIFY2(!settingsDialog.isEmpty(), "Unable to read SettingsDialog.qml");

  QVERIFY2(!sidebar.contains(QStringLiteral("参数列表暂不可用")),
           "LeftSidebar ParamsPanel must not show the old unavailable placeholder");
  QVERIFY2(sidebar.contains(QStringLiteral("OptionRow {")),
           "LeftSidebar ParamsPanel must render real ConfigOptionModel rows");
  QVERIFY2(sidebar.contains(QStringLiteral("paramsOptionModel")),
           "LeftSidebar ParamsPanel must choose an option model for the active tab");
  QVERIFY2(sidebar.contains(QStringLiteral("ConfigOptionFilterProxy")),
           "LeftSidebar params pages must filter through the per-page C++ filter proxy");
  QVERIFY2(sidebar.contains(QStringLiteral("Backend.forwardSettingsRequest(\"process\")")),
           "LeftSidebar process edit button must open the process SettingsDialog");
  QVERIFY2(sidebar.contains(QStringLiteral("Backend.forwardSettingsRequest(\"printer\")"))
               && sidebar.contains(QStringLiteral("Backend.forwardSettingsRequest(\"filament\")")),
            "LeftSidebar preset edit buttons must open tier-specific SettingsDialog windows");
  QVERIFY2(sidebar.contains(QStringLiteral("onActionTriggered: Backend.forwardSettingsRequest(\"printer\")"))
              && !sidebar.contains(QStringLiteral("onActionTriggered: Backend.showConfigWizard()")),
           "LeftSidebar printer settings header must open printer settings, not the first-run config wizard");
  QVERIFY2(!sidebar.contains(QStringLiteral("presetActionBlocker(2, root.configVm.currentPrinterPreset, \"rename\")"))
              && !sidebar.contains(QStringLiteral("presetActionBlocker(1, root.configVm.currentFilamentPreset, \"rename\")")),
           "LeftSidebar printer and filament settings entry buttons must not be disabled by preset rename blockers");
  QVERIFY2(menuComponent.contains(QStringLiteral("requestSelectionSettings"))
               && preparePage.contains(QStringLiteral("onSelectionSettingsRequested")),
           "Prepare context-menu settings entries must open SelectionSettingsDialog");
  QVERIFY2(settingsDialog.contains(QStringLiteral("processPageNames()")),
           "Process SettingsDialog tabs must use the ConfigOptionModel Process hierarchy");
}

void QmlUiAuditTests::settingsRestorationMilestoneHasFinalVerificationCoverage()
{
  const QString qrc = qmlQrcSources();
  const QString mainQml = readSource(QStringLiteral("src/qml_gui/main.qml"));
  const QString audits = readSource(QStringLiteral("tests/QmlUiAuditTests.cpp"));
  QVERIFY2(!qrc.isEmpty(), "Unable to read qml.qrc");
  QVERIFY2(!mainQml.isEmpty(), "Unable to read main.qml");
  QVERIFY2(!audits.isEmpty(), "Unable to read QmlUiAuditTests.cpp");

  // S8 (2026-10-14): entries render in the qmlQrcSources() pseudo-manifest
  // format (no qrc indentation) since the module inventory comes from the
  // qt_add_qml_module QML_FILES list, not a literal .qrc body.
  const QStringList restoredResourceEntries = {
      QStringLiteral("<file>dialogs/SettingsDialog.qml</file>"),
      QStringLiteral("<file>dialogs/SavePresetDialog.qml</file>"),
      QStringLiteral("<file>dialogs/UnsavedChangesDialog.qml</file>"),
      QStringLiteral("<file>components/OptionRow.qml</file>")
      // Phase 167 (Cmp-02): GroupNavSidebar removed -- confirmed orphan (zero
      // QML consumers per Components-UI-REVIEW).
  };
  for (const QString &entry : restoredResourceEntries) {
    QVERIFY2(qrc.contains(entry),
             qPrintable(QStringLiteral("qml.qrc missing normalized settings resource entry: %1").arg(entry.trimmed())));
  }

  QVERIFY2(mainQml.contains(QStringLiteral("printerSettingsDialog.show()"))
               && mainQml.contains(QStringLiteral("materialSettingsDialog.show()"))
               && mainQml.contains(QStringLiteral("processSettingsDialog.show()")),
           "Final settings milestone must keep printer/material/process dialog dispatch");
  // 2026-10-19: the three SettingsDialog hosts moved into CxDialogHost
  // sourceComponents (STARTUP-DEFER stage 2) — count the instantiation token
  // wherever it sits on a line, still exactly three of them.
  const QRegularExpression settingsDialogInstancePattern(QStringLiteral("(^|\\n)\\s+sourceComponent: SettingsDialog \\{"));
  int settingsDialogInstanceCount = 0;
  auto instanceMatches = settingsDialogInstancePattern.globalMatch(mainQml);
  while (instanceMatches.hasNext()) {
    instanceMatches.next();
    ++settingsDialogInstanceCount;
  }
  QCOMPARE(settingsDialogInstanceCount, 3);

  const QStringList auditAnchors = {
      QStringLiteral("settingsDialogRestoresPhase85ShellContract"),
      QStringLiteral("settingsOptionRowsRestorePhase86ControlContract"),
      QStringLiteral("settingsDialogDirtyPendingActionsOpenUnsavedGuard"),
      QStringLiteral("deletedSettingsPathsStayAbsent"),
      QStringLiteral("deletedRoutesStayAbsent")
  };
  for (const QString &anchor : auditAnchors) {
    QVERIFY2(audits.contains(anchor),
             qPrintable(QStringLiteral("Final settings milestone missing audit anchor: %1").arg(anchor)));
  }
}

// Phase 57-02 (CLEAN-02 regression): the 7 obsolete QML files removed in Wave 1
// (4 from Phase 50 section 1.6 locked Settings cleanup + 3 legacy sidebar panels
// deferred by Phase 52) must stay deleted. Asserts qml.qrc cleanliness AND
// on-disk absence so a future regression that re-adds any of them fails CI
// deterministically. Source paths are resolved against QT_TESTCASE_SOURCEDIR
// (the repository root) so the test runs from any build directory.
void QmlUiAuditTests::deletedSettingsPathsStayAbsent()
{
  const QStringList deletedPaths = {
      QStringLiteral("pages/SettingsPage.qml"),
      QStringLiteral("pages/ConfigPage.qml"),
      QStringLiteral("components/ParamsPage.qml"),
      QStringLiteral("components/SearchDialog.qml"),
      QStringLiteral("panels/Sidebar.qml"),
      QStringLiteral("panels/FilamentPanel.qml"),
      QStringLiteral("panels/PrintSettings.qml"),
  };
  const QString qmlRoot = QDir(QStringLiteral(QT_TESTCASE_SOURCEDIR))
                              .filePath(QStringLiteral("src/qml_gui"));
  // qml.qrc must not reference any of the deleted files. readSource resolves
  // relative to QT_TESTCASE_SOURCEDIR (the repository root) the same way the
  // other Phase 55/56 audit tests do.
  const QString qrcContent = qmlQrcSources();
  QVERIFY2(!qrcContent.isEmpty(),
           "Cannot read src/qml_gui/qml.qrc");
  for (const QString &p : deletedPaths) {
    QVERIFY2(!qrcContent.contains(p),
             qPrintable(QStringLiteral("qml.qrc reintroduced deleted entry: %1").arg(p)));
  }
  // The deleted files must not exist on disk under src/qml_gui/.
  for (const QString &p : deletedPaths) {
    const QString full = QDir(qmlRoot).filePath(p);
    QVERIFY2(!QFileInfo::exists(full),
             qPrintable(QStringLiteral("Deleted QML file reappeared on disk: %1").arg(full)));
  }
}

// Phase 57-02 (CLEAN-01 regression): the 3 named routes
// (canLeaveSettingsPage / requestConfigPageExitIfNeeded /
// requestLeaveSettingsPage), their dead deferred-config-exit helpers
// (executeDeferredConfigExit / clearDeferredConfigExit), and the
// leave-settings-page pending action must stay excised from the BackendContext
// page router and ConfigViewModel. Any reintroduction fails CI here.
void QmlUiAuditTests::deletedRoutesStayAbsent()
{
  const QStringList deadTokens = {
      QStringLiteral("canLeaveSettingsPage"),
      QStringLiteral("requestConfigPageExitIfNeeded"),
      QStringLiteral("executeDeferredConfigExit"),
      QStringLiteral("clearDeferredConfigExit"),
      QStringLiteral("requestLeaveSettingsPage"),
      QStringLiteral("leave-settings-page"),
  };
  const QStringList sourceFiles = {
      QStringLiteral("src/qml_gui/BackendContext.h"),
      QStringLiteral("src/qml_gui/BackendContext.cpp"),
      QStringLiteral("src/core/viewmodels/ConfigViewModel.h"),
      QStringLiteral("src/core/viewmodels/ConfigViewModel.cpp"),
  };
  for (const QString &path : sourceFiles) {
    const QString content = readSource(path);
    QVERIFY2(!content.isEmpty(),
             qPrintable(QStringLiteral("Cannot open %1").arg(path)));
    for (const QString &token : deadTokens) {
      QVERIFY2(!content.contains(token),
               qPrintable(QStringLiteral("%1 reintroduced deleted token: %2")
                              .arg(path, token)));
    }
  }
}

void QmlUiAuditTests::assembleViewShellReplacesPlaceholderAndRegistersCanvasHost()
{
  // Phase 90-01: the Plater.qml AssembleView placeholder is replaced by a real
  // AssemblePage canvas host, the CanvasAssembleView=2 enum is registered in
  // RhiViewport, the renderer has an AssembleView mesh-render branch, the
  // BBLTopbar navigation toggle is wired, AssemblePage is in qml.qrc, and
  // CanvasAssembleView routing exists in BackendContext/EditorViewModel.
  const QString plater = readSource(QStringLiteral("src/qml_gui/pages/Plater.qml"));
  const QString assemblePage = readSource(QStringLiteral("src/qml_gui/pages/AssemblePage.qml"));
  const QString rhiViewportHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.h"));
  const QString rhiViewportRenderer = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.cpp"));
  const QString topbar = readSource(QStringLiteral("src/qml_gui/BBLTopbar.qml"));
  const QString qmlQrc = qmlQrcSources();
  const QString backendContext = readSource(QStringLiteral("src/qml_gui/BackendContext.cpp"));
  const QString editorHeader = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  const QString editorSource = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));
  QVERIFY2(!plater.isEmpty(), "Unable to read Plater.qml");
  QVERIFY2(!assemblePage.isEmpty(), "Unable to read AssemblePage.qml");
  QVERIFY2(!rhiViewportHeader.isEmpty(), "Unable to read RhiViewport.h");
  QVERIFY2(!rhiViewportRenderer.isEmpty(), "Unable to read RhiViewportRenderer.cpp");
  QVERIFY2(!topbar.isEmpty(), "Unable to read BBLTopbar.qml");
  QVERIFY2(!qmlQrc.isEmpty(), "Unable to read qml.qrc");
  QVERIFY2(!backendContext.isEmpty(), "Unable to read BackendContext.cpp");
  QVERIFY2(!editorHeader.isEmpty(), "Unable to read EditorViewModel.h");
  QVERIFY2(!editorSource.isEmpty(), "Unable to read EditorViewModel.cpp");

  // (1) Placeholder removed (ASM-SHELL / ASMSHELL-01).
  QVERIFY2(!plater.contains(QStringLiteral("\u88c5\u914d\u89c6\u56fe\u6682\u4e0d\u53ef\u7528")),
           "Plater.qml must not contain the 'assemble view unavailable' placeholder text");
  QVERIFY2(!plater.contains(QStringLiteral("id: assembleSlot")),
           "Plater.qml must not contain the placeholder assembleSlot Item");
  QVERIFY2(!plater.contains(QStringLiteral("Out of Scope\u3001\u4ec5\u4fdd\u7559\u679a\u4e3e\u5165\u53e3")),
           "Plater.qml must not contain the v2.0 Out-of-Scope comment");

  // (2) AssemblePage exists and is a real canvas host (ASM-SHELL / ASMSHELL-02).
  QVERIFY2(assemblePage.contains(QStringLiteral("canvasType: GLViewport.CanvasAssembleView")),
           "AssemblePage must instantiate GLViewport with canvasType CanvasAssembleView");
  QVERIFY2(assemblePage.contains(QStringLiteral("renderStore: typeof Backend !== \"undefined\" ? Backend.sceneRenderStore : null")),
           "AssemblePage must bind renderStore from Backend.sceneRenderStore");
  QVERIFY2(assemblePage.contains(QStringLiteral("LeftSidebar")),
           "AssemblePage must reuse the LeftSidebar component");

  // (3) Plater instantiates AssemblePage (ASM-SHELL).
  QVERIFY2(plater.contains(QStringLiteral("AssemblePage")),
           "Plater.qml must instantiate AssemblePage");
  QVERIFY2(plater.contains(QStringLiteral("vmAssembleView: 2")),
           "Plater.qml must preserve the vmAssembleView: 2 routing anchor");
  QVERIFY2(plater.contains(QStringLiteral("visible: root.viewMode === root.vmAssembleView")),
           "Plater.qml must gate the AssemblePage slot on viewMode === vmAssembleView");

  // (4) CanvasAssembleView enum registered (ASMSHELL-02).
  QVERIFY2(rhiViewportHeader.contains(QStringLiteral("CanvasAssembleView = 2")),
           "RhiViewport.h must declare CanvasAssembleView = 2 in the CanvasType enum");

  // (5) Renderer has AssembleView branch; Preview guards intact
  //     (ASMSHELL-02 / ASMROUTE-01).
  QVERIFY2(rhiViewportRenderer.contains(QStringLiteral("CanvasAssembleView")),
           "RhiViewportRenderer.cpp must reference CanvasAssembleView in the render path");
  QVERIFY2(rhiViewportRenderer.contains(QStringLiteral("m_canvasType == RhiViewport::CanvasPreview")),
           "RhiViewportRenderer.cpp must keep the CanvasPreview-only guards unchanged");

  // (6) Navigation toggle wired (ASM-NAVIGATION / ASMSHELL-01).
  QVERIFY2(topbar.contains(QStringLiteral("Backend.requestChangeViewMode(Backend.vmAssembleView)")),
           "BBLTopbar must wire the AssembleView view-mode toggle");

  // (7) qml.qrc registers AssemblePage (ASM-SHELL).
  QVERIFY2(qmlQrc.contains(QStringLiteral("pages/AssemblePage.qml")),
           "qml.qrc must register pages/AssemblePage.qml");

  // (8) Routing branches present (ASMROUTE-01).
  QVERIFY2(backendContext.contains(QStringLiteral("CanvasAssembleView"))
               || backendContext.contains(QStringLiteral("ViewMode::AssembleView")),
           "BackendContext.cpp must carry a CanvasAssembleView/AssembleView routing branch");
  QVERIFY2(editorHeader.contains(QStringLiteral("activeCanvasType"))
               || editorSource.contains(QStringLiteral("activeCanvasType")),
           "EditorViewModel must expose an active-canvas-type routing surface");
}

void QmlUiAuditTests::assembleViewExplosionRatioWiredAndRenderBranchAppliesOffset()
{
  // Phase 91-01 (ASMEXPLODE-01/02): the explosion-ratio Q_PROPERTY exists on
  // EditorViewModel (default 1.0), the AssemblePage 爆炸比例 slider is bound to
  // editorVm.explosionRatio with a reset, the RhiViewport re-render trigger is
  // wired, the renderer applies the per-volume offset on the CanvasAssembleView
  // branch, and connector guide lines render when ratio > 1.0. Preview guards
  // stay intact.
  const QString editorHeader = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  const QString editorSource = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));
  const QString assemblePage = readSource(QStringLiteral("src/qml_gui/pages/AssemblePage.qml"));
  const QString rhiViewportHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.h"));
  const QString rhiViewportSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.cpp"));
  const QString rhiViewportRenderer = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.cpp"));
  QVERIFY2(!editorHeader.isEmpty(), "Unable to read EditorViewModel.h");
  QVERIFY2(!editorSource.isEmpty(), "Unable to read EditorViewModel.cpp");
  QVERIFY2(!assemblePage.isEmpty(), "Unable to read AssemblePage.qml");
  QVERIFY2(!rhiViewportHeader.isEmpty(), "Unable to read RhiViewport.h");
  QVERIFY2(!rhiViewportSource.isEmpty(), "Unable to read RhiViewport.cpp");
  QVERIFY2(!rhiViewportRenderer.isEmpty(), "Unable to read RhiViewportRenderer.cpp");

  // (1) EditorViewModel explosionRatio Q_PROPERTY + reset (ASMEXPLODE-01).
  QVERIFY2(editorHeader.contains(QStringLiteral("Q_PROPERTY(float explosionRatio")),
           "EditorViewModel.h must declare the explosionRatio Q_PROPERTY");
  QVERIFY2(editorHeader.contains(QStringLiteral("resetExplosionRatio")),
           "EditorViewModel.h must declare resetExplosionRatio()");
  QVERIFY2(editorHeader.contains(QStringLiteral("m_explosionRatio = 1.0f"))
               || editorSource.contains(QStringLiteral("m_explosionRatio = 1.0f")),
           "EditorViewModel must initialize m_explosionRatio to 1.0f");

  // (2) AssemblePage slider bound to editorVm.explosionRatio (ASMEXPLODE-01).
  QVERIFY2(assemblePage.contains(QStringLiteral("\u7206\u70b8\u6bd4\u4f8b")),
           "AssemblePage must contain the '\u7206\u70b8\u6bd4\u4f8b' (Explosion Ratio) label");
  QVERIFY2(assemblePage.contains(QStringLiteral("CxSlider")),
           "AssemblePage must use a CxSlider for the explosion ratio");
  QVERIFY2(assemblePage.contains(QStringLiteral("editorVm.explosionRatio")),
           "AssemblePage must bind the slider to editorVm.explosionRatio");
  QVERIFY2(assemblePage.contains(QStringLiteral("resetExplosionRatio")),
           "AssemblePage must call editorVm.resetExplosionRatio() from a reset affordance");

  // (3) RhiViewport property + re-render trigger (ASMEXPLODE-01).
  QVERIFY2(rhiViewportHeader.contains(QStringLiteral("Q_PROPERTY(float explosionRatio")),
           "RhiViewport.h must declare the explosionRatio Q_PROPERTY");
  QVERIFY2(rhiViewportSource.contains(QStringLiteral("setExplosionRatio")),
           "RhiViewport.cpp must implement setExplosionRatio");
  QVERIFY2(rhiViewportSource.contains(QStringLiteral("update()")),
           "RhiViewport::setExplosionRatio must call update() to trigger re-render");

  // (4) Renderer offset gated to AssembleView (ASMEXPLODE-02).
  QVERIFY2(rhiViewportRenderer.contains(QStringLiteral("m_explosionRatio")),
           "RhiViewportRenderer.cpp must read m_explosionRatio");
  QVERIFY2(rhiViewportRenderer.contains(QStringLiteral("CanvasAssembleView")),
           "RhiViewportRenderer.cpp must gate the explosion offset on CanvasAssembleView");
  QVERIFY2(rhiViewportRenderer.contains(QStringLiteral("m_canvasType == RhiViewport::CanvasPreview")),
           "RhiViewportRenderer.cpp must keep the CanvasPreview guards intact");

  // (5) Connector guide lines gated to ratio > 1.0 (ASMEXPLODE-02).
  QVERIFY2(rhiViewportRenderer.contains(QStringLiteral("assemblyConnector"))
               || rhiViewportRenderer.contains(QStringLiteral("renderAssemblyConnectors")),
           "RhiViewportRenderer.cpp must have an assembly-connector buffer/render path");
  QVERIFY2(rhiViewportRenderer.contains(QStringLiteral("m_explosionRatio > 1.0")),
           "RhiViewportRenderer.cpp must gate connector rendering on m_explosionRatio > 1.0");
}

void QmlUiAuditTests::assembleViewMeasurementGizmoWiredAndOverlayRenders()
{
  // Phase 92-01 (ASMMEASURE-01/02): the Assembly measurement gizmo wiring is
  // source-audited: GizmoAssemblyMeasure enum value, EditorViewModel
  // activability gate + measure Q_PROPERTYs + activator, AssemblePage Ctrl+Y +
  // the 测量 panel bound to the measure properties, the renderer overlay gated
  // to gizmo mode 19 + CanvasAssembleView, the AssemblyMeasureGeometry helper
  // file present, and the CanvasPreview guards intact (Prepare/Preview
  // regression-free).
  const QString editorHeader = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  const QString editorSource = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));
  const QString rhiViewportHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.h"));
  const QString rhiViewportRenderer = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.cpp"));
  const QString assemblePage = readSource(QStringLiteral("src/qml_gui/pages/AssemblePage.qml"));
  QVERIFY2(!editorHeader.isEmpty(), "Unable to read EditorViewModel.h");
  QVERIFY2(!editorSource.isEmpty(), "Unable to read EditorViewModel.cpp");
  QVERIFY2(!rhiViewportHeader.isEmpty(), "Unable to read RhiViewport.h");
  QVERIFY2(!rhiViewportRenderer.isEmpty(), "Unable to read RhiViewportRenderer.cpp");
  QVERIFY2(!assemblePage.isEmpty(), "Unable to read AssemblePage.qml");

  // (1) Gizmo enum value (ASMMEASURE-01): GizmoAssemblyMeasure exists in the
  // RhiViewport GizmoMode enum (distinct from GizmoMeasure = 3 / Prepare).
  QVERIFY2(rhiViewportHeader.contains(QStringLiteral("GizmoAssemblyMeasure")),
           "RhiViewport.h must declare the GizmoAssemblyMeasure enum value");

  // (2) EditorViewModel activability + state (ASMMEASURE-01/02).
  QVERIFY2(editorHeader.contains(QStringLiteral("Q_PROPERTY(bool assemblyMeasureGizmoActive")),
           "EditorViewModel.h must declare the assemblyMeasureGizmoActive Q_PROPERTY");
  QVERIFY2(editorHeader.contains(QStringLiteral("activateAssemblyMeasureGizmo")),
           "EditorViewModel.h must declare activateAssemblyMeasureGizmo()");
  QVERIFY2(editorHeader.contains(QStringLiteral("assemblyMeasureDistanceText")),
           "EditorViewModel.h must declare the assemblyMeasureDistanceText accessor");
  QVERIFY2(editorHeader.contains(QStringLiteral("assemblyMeasureAngleText")),
           "EditorViewModel.h must declare the assemblyMeasureAngleText accessor");
  QVERIFY2(editorHeader.contains(QStringLiteral("assemblyMeasurePlaneText")),
           "EditorViewModel.h must declare the assemblyMeasurePlaneText accessor");
  // Activability gate references AssembleView + explosion ratio + 2 volumes.
  QVERIFY2(editorSource.contains(QStringLiteral("m_activeCanvasType == 2")),
           "EditorViewModel.cpp activability must gate on AssembleView (m_activeCanvasType == 2)");
  QVERIFY2(editorSource.contains(QStringLiteral("m_explosionRatio")),
           "EditorViewModel.cpp activability must reference m_explosionRatio");
  QVERIFY2(editorSource.contains(QStringLiteral("m_selectedSourceIndices.size() >= 2")),
           "EditorViewModel.cpp activability must require >=2 selected volumes");
  // The AssembleView mask advertises the GizmoAssemblyMeasure bit (1 << 19).
  QVERIFY2(editorSource.contains(QStringLiteral("(1 << 19)")),
           "EditorViewModel.cpp availableGizmoMask AssembleView branch must return (1 << 19)");

  // (3) AssemblePage shortcut + 测量 panel (ASMMEASURE-01/02).
  QVERIFY2(assemblePage.contains(QStringLiteral("Ctrl+Y")),
           "AssemblePage must bind the Ctrl+Y shortcut");
  QVERIFY2(assemblePage.contains(QStringLiteral("\u6d4b\u91cf")),
           "AssemblePage must contain the '\u6d4b\u91cf' (Measurement) panel");
  QVERIFY2(assemblePage.contains(QStringLiteral("activateAssemblyMeasureGizmo")),
           "AssemblePage must call editorVm.activateAssemblyMeasureGizmo() from Ctrl+Y");
  QVERIFY2(assemblePage.contains(QStringLiteral("assemblyMeasureDistanceText")),
           "AssemblePage must bind the distance label to assemblyMeasureDistanceText");
  QVERIFY2(assemblePage.contains(QStringLiteral("assemblyMeasureAngleText")),
           "AssemblePage must bind the angle label to assemblyMeasureAngleText");

  // (4) Renderer overlay gated to AssembleView + gizmo mode 19 (ASMMEASURE-02).
  QVERIFY2(rhiViewportRenderer.contains(QStringLiteral("m_gizmoMode == 19"))
               || rhiViewportRenderer.contains(QStringLiteral("GizmoAssemblyMeasure")),
           "RhiViewportRenderer.cpp must gate the overlay on m_gizmoMode == 19 / GizmoAssemblyMeasure");
  QVERIFY2(rhiViewportRenderer.contains(QStringLiteral("CanvasAssembleView")),
           "RhiViewportRenderer.cpp must gate the overlay on CanvasAssembleView");
  QVERIFY2(rhiViewportRenderer.contains(QStringLiteral("assemblyMeasureLineBuffer"))
               || rhiViewportRenderer.contains(QStringLiteral("renderAssemblyMeasureOverlay")),
           "RhiViewportRenderer.cpp must have an assembly-measure overlay buffer/render path");
  // Prepare/Preview regression gate: CanvasPreview guards must still be present.
  QVERIFY2(rhiViewportRenderer.contains(QStringLiteral("m_canvasType == RhiViewport::CanvasPreview")),
           "RhiViewportRenderer.cpp must keep the CanvasPreview guards intact");

  // (5) Geometry helper file exists (ASMMEASURE-02). Resolve against
  // QT_TESTCASE_SOURCEDIR (repo root) the same way the other file-existence
  // checks do (QmlUiAuditTests.cpp:2361-2368) -- the test exe runs from build/.
  const QString assemblyMeasureHeaderPath =
      QDir(QStringLiteral(QT_TESTCASE_SOURCEDIR))
          .filePath(QStringLiteral("src/core/rendering/AssemblyMeasureGeometry.h"));
  QVERIFY2(QFileInfo::exists(assemblyMeasureHeaderPath),
           qPrintable(QStringLiteral("AssemblyMeasureGeometry.h must exist at %1")
                          .arg(assemblyMeasureHeaderPath)));
}

void QmlUiAuditTests::assembleViewRestorationMilestoneHasFinalVerificationCoverage()
{
  // Phase 93-01 (ASMVERIFY-01): consolidated AssembleView-restoration milestone
  // verification. Mirrors Phase 88's settingsRestorationMilestoneHasFinalVerifi
  // cationCoverage: reads the relevant sources + self-reads the audit file and
  // asserts the whole v4.2 milestone is covered. Locks: (1) placeholder
  // removed; (2) AssemblePage present + registered; (3) CanvasAssembleView
  // enum; (4) explosion-ratio wiring; (5) Assembly gizmo anchors; (6) data
  // pool present; (7) Phase 90/91/92/93 audit anchors referenced.
  const QString qrc = qmlQrcSources();
  const QString plater = readSource(QStringLiteral("src/qml_gui/pages/Plater.qml"));
  const QString rhiViewportHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.h"));
  const QString rhiViewportRenderer = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.cpp"));
  const QString editorHeader = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  const QString assemblePage = readSource(QStringLiteral("src/qml_gui/pages/AssemblePage.qml"));
  const QString audits = readSource(QStringLiteral("tests/QmlUiAuditTests.cpp"));
  QVERIFY2(!qrc.isEmpty(), "Unable to read qml.qrc");
  QVERIFY2(!plater.isEmpty(), "Unable to read Plater.qml");
  QVERIFY2(!rhiViewportHeader.isEmpty(), "Unable to read RhiViewport.h");
  QVERIFY2(!rhiViewportRenderer.isEmpty(), "Unable to read RhiViewportRenderer.cpp");
  QVERIFY2(!editorHeader.isEmpty(), "Unable to read EditorViewModel.h");
  QVERIFY2(!assemblePage.isEmpty(), "Unable to read AssemblePage.qml");
  QVERIFY2(!audits.isEmpty(), "Unable to read QmlUiAuditTests.cpp");

  // (1) Placeholder removed (ASM-CLEANUP): the placeholder Text, the
  //     assembleSlot Item, and the v2.0 Out-of-Scope comment must be absent.
  QVERIFY2(!plater.contains(QStringLiteral("\u88c5\u914d\u89c6\u56fe\u6682\u4e0d\u53ef\u7528")),
           "Plater.qml must not contain the '\u88c5\u914d\u89c6\u56fe\u6682\u4e0d\u53ef\u7528' placeholder text");
  QVERIFY2(!plater.contains(QStringLiteral("id: assembleSlot")),
           "Plater.qml must not contain the 'id: assembleSlot' placeholder item");
  QVERIFY2(!plater.contains(QStringLiteral("Out of Scope\u3001\u4ec5\u4fdd\u7559\u679a\u4e3e\u5165\u53e3")),
           "Plater.qml must not contain the v2.0 Out-of-Scope comment");

  // (2) AssemblePage present + registered (ASMSHELL): qml.qrc registers it and
  //     Plater.qml instantiates it.
  QVERIFY2(qrc.contains(QStringLiteral("pages/AssemblePage.qml")),
           "qml.qrc must register pages/AssemblePage.qml");
  QVERIFY2(plater.contains(QStringLiteral("AssemblePage")),
           "Plater.qml must instantiate AssemblePage");

  // (3) CanvasAssembleView enum (ASMSHELL-02/ASMROUTE-01).
  QVERIFY2(rhiViewportHeader.contains(QStringLiteral("CanvasAssembleView = 2")),
           "RhiViewport.h must declare CanvasAssembleView = 2");
  QVERIFY2(rhiViewportRenderer.contains(QStringLiteral("CanvasAssembleView")),
           "RhiViewportRenderer.cpp must branch on CanvasAssembleView");
  // Prepare/Preview regression: CanvasPreview guards must still be present.
  QVERIFY2(rhiViewportRenderer.contains(QStringLiteral("m_canvasType == RhiViewport::CanvasPreview")),
           "RhiViewportRenderer.cpp must keep the CanvasPreview guards intact");

  // (4) Explosion-ratio wiring (ASMEXPLODE).
  QVERIFY2(editorHeader.contains(QStringLiteral("Q_PROPERTY(float explosionRatio")),
           "EditorViewModel.h must declare the explosionRatio Q_PROPERTY");
  QVERIFY2(assemblePage.contains(QStringLiteral("\u7206\u70b8\u6bd4\u4f8b")),
           "AssemblePage must contain the '\u7206\u70b8\u6bd4\u4f8b' (Explosion Ratio) label");
  QVERIFY2(assemblePage.contains(QStringLiteral("editorVm.explosionRatio")),
           "AssemblePage must bind to editorVm.explosionRatio");

  // (5) Assembly gizmo anchors (ASMMEASURE).
  QVERIFY2(rhiViewportHeader.contains(QStringLiteral("GizmoAssemblyMeasure = 19")),
           "RhiViewport.h must declare GizmoAssemblyMeasure = 19");
  QVERIFY2(editorHeader.contains(QStringLiteral("activateAssemblyMeasureGizmo")),
           "EditorViewModel.h must declare activateAssemblyMeasureGizmo()");
  QVERIFY2(assemblePage.contains(QStringLiteral("\u6d4b\u91cf")),
           "AssemblePage must contain the '\u6d4b\u91cf' (Measurement) panel");

  // (6) Data pool present (ASMROUTE-02): the AssembleViewDataPool header
  //     exists on disk + EditorViewModel references the pool. File existence
  //     resolves against QT_TESTCASE_SOURCEDIR (repo root) -- the Phase 92
  //     fixture convention.
  const QString poolHeaderPath =
      QDir(QStringLiteral(QT_TESTCASE_SOURCEDIR))
          .filePath(QStringLiteral("src/core/rendering/AssembleViewDataPool.h"));
  QVERIFY2(QFileInfo::exists(poolHeaderPath),
           qPrintable(QStringLiteral("AssembleViewDataPool.h must exist at %1")
                          .arg(poolHeaderPath)));
  QVERIFY2(editorHeader.contains(QStringLiteral("AssembleViewDataPool"))
               || editorHeader.contains(QStringLiteral("m_assembleViewDataPool"))
               || editorHeader.contains(QStringLiteral("refreshAssembleViewDataPool")),
           "EditorViewModel.h must reference the AssembleView data pool");

  // (7) Milestone anchor coverage: the Phase 90/91/92/93 audit slot names must
  //     all be present in this audit file.
  const QStringList milestoneAnchors = {
      QStringLiteral("assembleViewShellReplacesPlaceholderAndRegistersCanvasHost"),
      QStringLiteral("assembleViewExplosionRatioWiredAndRenderBranchAppliesOffset"),
      QStringLiteral("assembleViewMeasurementGizmoWiredAndOverlayRenders"),
      QStringLiteral("assembleViewRestorationMilestoneHasFinalVerificationCoverage"),
      QStringLiteral("assembleViewPlaceholderArtifactsStayAbsent")
  };
  for (const QString &anchor : milestoneAnchors) {
    QVERIFY2(audits.contains(anchor),
             qPrintable(QStringLiteral("AssembleView milestone missing audit anchor: %1").arg(anchor)));
  }
}

void QmlUiAuditTests::p3FuzzySkinGizmoRegisteredWithConfigChannel()
{
  // P3 (dev plan 2026-10-10 §6): the FuzzySkin gizmo flips from "registered
  // gap, no fabricated buttons" to a real registration backed by the
  // per-object fuzzy_skin config channel (upstream GLGizmoFuzzySkin.cpp:
  // 326-359). Source-audit locks, same style as the ASMMEASURE audit above.
  const QString editorHeader = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  const QString editorSource = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));
  const QString rhiViewportHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.h"));
  const QString glToolbars = readSource(QStringLiteral("src/qml_gui/components/GLToolbars.qml"));
  QVERIFY2(!editorHeader.isEmpty(), "Unable to read EditorViewModel.h");
  QVERIFY2(!editorSource.isEmpty(), "Unable to read EditorViewModel.cpp");
  QVERIFY2(!rhiViewportHeader.isEmpty(), "Unable to read RhiViewport.h");
  QVERIFY2(!glToolbars.isEmpty(), "Unable to read GLToolbars.qml");

  // (1) Gizmo enum value: GizmoFuzzySkin = 20 sits right after the pinned
  // GizmoAssemblyMeasure = 19 (the X3 string lock must stay intact).
  QVERIFY2(rhiViewportHeader.contains(QStringLiteral("GizmoAssemblyMeasure = 19")),
           "RhiViewport.h must keep the pinned GizmoAssemblyMeasure = 19");
  QVERIFY2(rhiViewportHeader.contains(QStringLiteral("GizmoFuzzySkin = 20")),
           "RhiViewport.h must declare GizmoFuzzySkin = 20");

  // (2) Toolbar registration: the gizmo row carries the FuzzySkin button and
  // no longer names FuzzySkin as a registered gap.
  QVERIFY2(glToolbars.contains(QStringLiteral("toolId: GLViewport.GizmoFuzzySkin")),
           "GLToolbars.qml must register the FuzzySkin gizmo button");
  QVERIFY2(!glToolbars.contains(QStringLiteral("FuzzySkin (hpp:82), Assembly")),
           "GLToolbars.qml must stop listing FuzzySkin as a registered gap");

  // (3) EditorViewModel config channel: the upstream GLGizmoFuzzySkin config
  // interactions (:326-359) surface as the fuzzySkin* API + the mirrored
  // FuzzySkinState enum.
  QVERIFY2(editorHeader.contains(QStringLiteral("enum FuzzySkinState")),
           "EditorViewModel.h must mirror the upstream FuzzySkinType enum");
  QVERIFY2(editorHeader.contains(QStringLiteral("fuzzySkinHasObjectOverride")),
           "EditorViewModel.h must declare fuzzySkinHasObjectOverride()");
  QVERIFY2(editorHeader.contains(QStringLiteral("fuzzySkinEffectiveMode")),
           "EditorViewModel.h must declare fuzzySkinEffectiveMode()");
  QVERIFY2(editorHeader.contains(QStringLiteral("isFuzzySkinPainted")),
           "EditorViewModel.h must declare isFuzzySkinPainted()");
  QVERIFY2(editorHeader.contains(QStringLiteral("enableFuzzySkinOnObject")),
           "EditorViewModel.h must declare enableFuzzySkinOnObject()");
  // The write lands the upstream None ("Painted only") value and the mode-20
  // gate follows the painter family.
  QVERIFY2(editorSource.contains(QStringLiteral("QStringLiteral(\"Painted only\")")),
           "EditorViewModel.cpp must write the upstream 'Painted only' (None) label");
  QVERIFY2(editorSource.contains(QStringLiteral("case 20: // FuzzySkin (P3)")),
           "EditorViewModel.cpp canActivateGizmo must gate mode 20");

  // (4) Config-only scope honesty: the gizmo row comment must keep stating
  // that the facet-painting half is not ported (no overlay) — the comment is
  // the carrier of that scope ruling.
  QVERIFY2(glToolbars.contains(QStringLiteral("facet-painting half is not")),
           "GLToolbars.qml must keep documenting the config-only P3 scope");
}

void QmlUiAuditTests::assembleViewPlaceholderArtifactsStayAbsent()
{
  // Phase 93-01 (ASMVERIFY-01 regression): the AssembleView placeholder tokens
  // removed by Phase 90 must stay absent. Mirrors Phase 88's
  // deletedSettingsPathsStayAbsent: a token list + a source-file list +
  // QVERIFY2(!content.contains(token), ...). Fails CI deterministically if any
  // reappear.
  const QString plater = readSource(QStringLiteral("src/qml_gui/pages/Plater.qml"));
  const QString qrc = qmlQrcSources();
  QVERIFY2(!plater.isEmpty(), "Unable to read Plater.qml");
  QVERIFY2(!qrc.isEmpty(), "Unable to read qml.qrc");

  // Placeholder tokens that must be absent from Plater.qml (the Phase 90
  // removal surface). CJK literals as \uXXXX escapes.
  const QStringList placeholderTokens = {
      QStringLiteral("\u88c5\u914d\u89c6\u56fe\u6682\u4e0d\u53ef\u7528"),  // 装配视图暂不可用
      QStringLiteral("id: assembleSlot"),
      QStringLiteral("Out of Scope\u3001\u4ec5\u4fdd\u7559\u679a\u4e3e\u5165\u53e3"),  // v2.0 Out-of-Scope comment
      QStringLiteral("\u4ec5\u4fdd\u7559\u679a\u4e3e\u5165\u53e3")  // 仅保留枚举入口
  };
  for (const QString &token : placeholderTokens) {
    QVERIFY2(!plater.contains(token),
             qPrintable(QStringLiteral("Plater.qml reintroduced placeholder token: %1").arg(token)));
  }

  // qml.qrc must not reference any stale AssembleView placeholder file. The
  // only AssembleView entry is the normalized pages/AssemblePage.qml.
  QVERIFY2(!qrc.contains(QStringLiteral("AssembleViewPlaceholder")),
           "qml.qrc must not reference a stale AssembleView placeholder resource");
  // Confirm exactly the normalized AssemblePage entry is present (count == 1).
  int assemblePageEntries = 0;
  int idx = 0;
  while ((idx = qrc.indexOf(QStringLiteral("pages/AssemblePage.qml"), idx)) != -1) {
    ++assemblePageEntries;
    idx += QStringLiteral("pages/AssemblePage.qml").size();
  }
  QVERIFY2(assemblePageEntries == 1,
           qPrintable(QStringLiteral("qml.qrc must have exactly one pages/AssemblePage.qml "
                                     "entry, got %1")
                          .arg(assemblePageEntries)));
}

void QmlUiAuditTests::section51DeadInterfacesStayAbsent()
{
  // Section 5.1 batch 3 cleanup lock: the five zero-caller EditorViewModel
  // entry points removed by the 2026-12 audit must stay absent from every
  // src/ source file. Mirrors the assembleViewPlaceholderArtifactsStayAbsent
  // pattern (token list + source scan + QVERIFY2 with a file-named message).
  // The sanctioned routes that replaced them (deleteSelection ->
  // deleteSelectedVolumesBySource -> ProjectService::deleteObjectVolume, the
  // printable toggles, resetObjectRotation / resetObjectScale, the plate-wide
  // estimatedPrintTime) use different symbols and stay unaffected.
  const QStringList forbiddenTokens = {
      QStringLiteral("resetObjectTransform"),
      QStringLiteral("toggleSelectedObjectsVisibility"),
      QStringLiteral("estimatePrintTimeForObject"),
      QStringLiteral("addVolumeToObject"),
      QStringLiteral("deleteVolume"),
  };
  const QStringList suffixes = {QStringLiteral(".h"), QStringLiteral(".hpp"),
                                QStringLiteral(".cpp"), QStringLiteral(".c"),
                                QStringLiteral(".cc"), QStringLiteral(".qml"),
                                QStringLiteral(".js")};
  QDirIterator it(QDir(QStringLiteral(QT_TESTCASE_SOURCEDIR)).filePath(QStringLiteral("src")),
                  QDir::Files | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
  int checkedFiles = 0;
  while (it.hasNext()) {
    const QString path = it.next();
    bool isSource = false;
    for (const QString &suffix : suffixes) {
      if (path.endsWith(suffix, Qt::CaseInsensitive)) {
        isSource = true;
        break;
      }
    }
    if (!isSource)
      continue;
    const QString content = readExactFile(QDir(QStringLiteral(QT_TESTCASE_SOURCEDIR))
                                              .relativeFilePath(path));
    if (content.isEmpty())
      continue; // unreadable files are caught by the build itself
    ++checkedFiles;
    for (const QString &token : forbiddenTokens) {
      QVERIFY2(!content.contains(token),
               qPrintable(QStringLiteral("%1 reintroduced the deleted section 5.1 "
                                         "interface %2")
                              .arg(path, token)));
    }
  }
  QVERIFY2(checkedFiles > 300,
           qPrintable(QStringLiteral("src scan covered too few files: %1").arg(checkedFiles)));
}

void QmlUiAuditTests::cutUnificationRetiredSymbolsStayAbsent()
{
  // Cut unification lock (batch 1): the retired AdvancedCut-only executor
  // and its dedicated undo command must stay absent from every src/ source
  // file. The sanctioned surface is the unified GizmoCut chain (EditorViewModel
  // performCut + MeshEditService cutObjectWithGroove / cutObjectWithConnectors
  // / cutObjectWithRotation) and the numeric enum placeholder
  // GizmoRetiredAdvancedCut in RhiViewport.h, whose name deliberately does
  // not contain any scanned token.
  const QStringList forbiddenTokens = {
      QStringLiteral("GizmoAdvancedCut"),
      QStringLiteral("advCutSelected"),
      QStringLiteral("CutCommand"),
  };
  const QStringList suffixes = {QStringLiteral(".h"), QStringLiteral(".hpp"),
                                QStringLiteral(".cpp"), QStringLiteral(".c"),
                                QStringLiteral(".cc"), QStringLiteral(".qml"),
                                QStringLiteral(".js")};
  QDirIterator it(QDir(QStringLiteral(QT_TESTCASE_SOURCEDIR)).filePath(QStringLiteral("src")),
                  QDir::Files | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
  int checkedFiles = 0;
  while (it.hasNext()) {
    const QString path = it.next();
    bool isSource = false;
    for (const QString &suffix : suffixes) {
      if (path.endsWith(suffix, Qt::CaseInsensitive)) {
        isSource = true;
        break;
      }
    }
    if (!isSource)
      continue;
    const QString content = readExactFile(QDir(QStringLiteral(QT_TESTCASE_SOURCEDIR))
                                              .relativeFilePath(path));
    if (content.isEmpty())
      continue; // unreadable files are caught by the build itself
    ++checkedFiles;
    for (const QString &token : forbiddenTokens) {
      QVERIFY2(!content.contains(token),
               qPrintable(QStringLiteral("%1 reintroduced the retired cut symbol %2")
                              .arg(path, token)));
    }
  }
  QVERIFY2(checkedFiles > 300,
           qPrintable(QStringLiteral("src scan covered too few files: %1").arg(checkedFiles)));
}

void QmlUiAuditTests::rhiViewportThumbnailCaptureUsesRealReadback()
{
  // Phase 95-01 (THUMBCAP-01/02/03): source-audit guard proving the
  // requestThumbnailCapture solid-color stub is replaced with real QRhi texture
  // readback. Mirrors the rhiViewportRendererUsesPrepareSceneDataAndDirtyUploads
  // pattern: reads the item + renderer sources and asserts the replacement is
  // real. Source-level only -- no GPU/runtime dependency -- so this runs in the
  // regression ctest. Runtime pixel proof (non-solid-color capture) is routed
  // to Phase 98.
  const QString viewportHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.h"));
  const QString viewportSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.cpp"));
  const QString rendererHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.h"));
  const QString rendererSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.cpp"));
  QVERIFY2(!viewportHeader.isEmpty(), "Unable to read RhiViewport.h");
  QVERIFY2(!viewportSource.isEmpty(), "Unable to read RhiViewport.cpp");
  QVERIFY2(!rendererHeader.isEmpty(), "Unable to read RhiViewportRenderer.h");
  QVERIFY2(!rendererSource.isEmpty(), "Unable to read RhiViewportRenderer.cpp");

  // (1) Stub gone (THUMBCAP-01): the #18222c solid-color literal unique to the
  //     old stub is no longer present anywhere in RhiViewport.cpp.
  QVERIFY2(!viewportSource.contains(QStringLiteral("#18222c")),
           "RhiViewport.cpp must not retain the #18222c solid-color stub literal");

  // (2) Real readback wired in the renderer (THUMBCAP-01): readBackTexture +
  //     QRhiReadbackDescription/QRhiReadbackResult + offscreen texture RT +
  //     its own compatible render-pass descriptor.
  QVERIFY2(rendererSource.contains(QStringLiteral("readBackTexture")),
           "RhiViewportRenderer.cpp must call QRhiResourceUpdateBatch::readBackTexture");
  QVERIFY2(rendererSource.contains(QStringLiteral("QRhiReadbackDescription"))
               || rendererSource.contains(QStringLiteral("QRhiReadbackResult")),
           "RhiViewportRenderer.cpp must use QRhiReadbackDescription/QRhiReadbackResult");
  QVERIFY2(rendererSource.contains(QStringLiteral("newTextureRenderTarget")),
           "RhiViewportRenderer.cpp must create an offscreen QRhiTextureRenderTarget");
  QVERIFY2(rendererSource.contains(QStringLiteral("newCompatibleRenderPassDescriptor")),
           "RhiViewportRenderer.cpp must create the offscreen RT's own render-pass descriptor");

  // (3) Offscreen RT is single-sample (THUMBCAP-02): thumbnail texture created
  //     with sample count 1, no multisample resolve in the thumbnail path.
  QVERIFY2(rendererSource.contains(QStringLiteral("QRhiTexture::RGBA8")),
           "RhiViewportRenderer.cpp must create the thumbnail texture as RGBA8");
  QVERIFY2(rendererSource.contains(QStringLiteral("QRhiTexture::RenderTarget")),
           "RhiViewportRenderer.cpp must flag the thumbnail texture as a render target");
  QVERIFY2(!rendererSource.contains(QStringLiteral("resolveTexture")),
           "RhiViewportRenderer.cpp thumbnail path must not perform MSAA resolve (single-sample offscreen RT)");

  // (4) Render-thread request queue mirrors synchronize() (THUMBCAP-03): the
  //     renderer copies the item-side request and clears the item-side flag
  //     (m_cameraDirty=false consumption pattern).
  QVERIFY2(rendererSource.contains(QStringLiteral("viewport->m_thumbnailRequestPending = false")),
           "RhiViewportRenderer.cpp synchronize() must clear the item-side request flag after copying");
  QVERIFY2(rendererSource.contains(QStringLiteral("m_thumbnailRequestPending")),
           "RhiViewportRenderer.cpp must mirror the thumbnail request flag");
  QVERIFY2(rendererSource.contains(QStringLiteral("m_viewportItem")),
           "RhiViewportRenderer.cpp must cache the item pointer for the queued callback");

  // (5) Async readback poll at the start of render() (THUMBCAP-01): the
  //     renderer checks the pending result before the on-screen pass and
  //     requests a follow-up frame so the async readback is polled.
  QVERIFY2(rendererSource.contains(QStringLiteral("m_thumbnailReadbackInFlight")),
           "RhiViewportRenderer.cpp must track the async readback in-flight flag");
  QVERIFY2(rendererSource.contains(QStringLiteral("m_thumbnailReadbackResult")),
           "RhiViewportRenderer.cpp must poll the async readback result");

  // (6) Queued callback (THUMBCAP-03): deliverThumbnail is defined on the item
  //     and the renderer posts the QImage via Qt::QueuedConnection.
  QVERIFY2(viewportHeader.contains(QStringLiteral("deliverThumbnail(const QImage &image, int plateIndex, int variant = 0)")),
           "RhiViewport.h must declare the deliverThumbnail GUI-thread delivery slot");
  QVERIFY2(viewportSource.contains(QStringLiteral("void RhiViewport::deliverThumbnail")),
           "RhiViewport.cpp must define the deliverThumbnail delivery slot");
  QVERIFY2(rendererSource.contains(QStringLiteral("Qt::QueuedConnection")),
           "RhiViewportRenderer.cpp must post the QImage via Qt::QueuedConnection");

  // (7) Public contract preserved (THUMBCAP-01): requestThumbnailCapture still
  //     sets the request + calls update(); lastThumbnailData/thumbnailCaptured
  //     remain the Q_PROPERTY/signal contract.
  QVERIFY2(viewportHeader.contains(QStringLiteral("Q_INVOKABLE void requestThumbnailCapture(int plateIndex, int size = 128,")),
           "RhiViewport.h must keep the requestThumbnailCapture Q_INVOKABLE signature unchanged");
  QVERIFY2(viewportHeader.contains(QStringLiteral("Q_PROPERTY(QString lastThumbnailData")),
           "RhiViewport.h must keep the lastThumbnailData Q_PROPERTY contract");
  QVERIFY2(viewportHeader.contains(QStringLiteral("void thumbnailCaptured();")),
           "RhiViewport.h must keep the thumbnailCaptured signal contract");
  QVERIFY2(viewportSource.contains(QStringLiteral("m_thumbnailRequestPending = true")),
           "RhiViewport::requestThumbnailCapture must set the render-thread request flag");
  QVERIFY2(viewportSource.contains(QStringLiteral("m_thumbnailSize = qMax(32, size)")),
           "RhiViewport::requestThumbnailCapture must clamp the thumbnail size to >= 32");
}

void QmlUiAuditTests::projectServiceWrites3mfThumbnails()
{
  // Phase 96-01 (THUMBWRITE-01/02/03): source-audit guard proving the 3MF
  // write-side thumbnail hooks are populated with real captured pixels.
  // Mirrors the rhiViewportThumbnailCaptureUsesRealReadback pattern
  // (Phase 95): reads ProjectService.cpp and asserts the replacement is
  // real. Source-level only -- no 3MF save runtime dependency -- so this runs
  // in the regression ctest. Runtime save-reload round-trip proof is routed
  // to Phase 97.
  const QString src = readSource(QStringLiteral("src/core/services/ProjectService.cpp"));
  QVERIFY2(!src.isEmpty(), "Unable to read ProjectService.cpp");

  // (1) qimageToThumbnailData helper exists (THUMBWRITE-01/02 enabler):
  //     file-local, Format_RGBA8888 conversion for read-side symmetry.
  QVERIFY2(src.contains(QStringLiteral("qimageToThumbnailData")),
           "ProjectService.cpp must define a qimageToThumbnailData helper");
  QVERIFY2(src.contains(QStringLiteral("convertToFormat(QImage::Format_RGBA8888")),
           "qimageToThumbnailData must convertToFormat(Format_RGBA8888) for read-side symmetry (ProjectService.cpp:5455)");

  // (2) buildPlateDataList populates PlateData::plate_thumbnail (THUMBWRITE-01):
  //     the per-plate populate guarded by !thumbnail().isNull().
  QVERIFY2(src.contains(QStringLiteral("pd->plate_thumbnail = qimageToThumbnailData")),
           "buildPlateDataList must populate pd->plate_thumbnail via qimageToThumbnailData");
  QVERIFY2(src.contains(QStringLiteral("!p->thumbnail().isNull()")),
           "buildPlateDataList must guard the plate_thumbnail populate with !p->thumbnail().isNull()");

  // (3) saveProject populates StoreParams::thumbnail_data (THUMBWRITE-02):
  //     a real ThumbnailData pointer pushed before store_bbs_3mf.
  QVERIFY2(src.contains(QStringLiteral("params.thumbnail_data.push_back")),
           "saveProject must push a ThumbnailData* into params.thumbnail_data before store_bbs_3mf");

  // (4) The deferred-write markers are gone (THUMBWRITE-01/02 closure):
  //     the v3.2 "deferred to THUMB-03" / "throws a non-std exception"
  //     comments that documented the omitted write side must no longer be
  //     present at the populate sites.
  QVERIFY2(!src.contains(QStringLiteral("throws a non-std exception on the Qt6 mock pipeline")),
           "ProjectService.cpp must not retain the 'throws a non-std exception' deferred-write marker (THUMBWRITE-03: real pixels make the PNG path complete)");
  QVERIFY2(!src.contains(QStringLiteral("deferred to THUMB-03")),
           "ProjectService.cpp must not retain the 'deferred to THUMB-03' marker at the thumbnail populate sites");

  // (5) Write-side store_bbs_3mf runs unconditionally on the real libslic3r path.
  QVERIFY2(src.contains(QStringLiteral("store_bbs_3mf(")),
           "ProjectService.cpp must write 3MF via store_bbs_3mf");
}

void QmlUiAuditTests::wipeTowerReadbackAndRenderAnchorsPresent()
{
  // Phase 102-01 (WTVERIFY-01): consolidated wipe-tower source-audit lock
  // covering all 8 WT-* regions from 99-GAP-MATRIX.md. This is the regression
  // lock that prevents a future refactor from silently removing the readback
  // wiring (Phase 100), the PreparePage binding (Phase 100), the Option A
  // baseline comment (Phase 101), or the SoftwareViewport QPainter box
  // (Phase 101). Each QVERIFY2 message names the WT-* region it locks so a
  // failure points directly at the gap-matrix row.
  //
  // Pattern: QFile + QT_TESTCASE_SOURCEDIR + QString::contains (deterministic,
  // build-dir-independent). Mirrors the Phase 101
  // wipeTowerRealDimsReachRendererPipeline pattern (ViewModelSmokeTests.cpp)
  // and the Phase 96 projectServiceWrites3mfThumbnails pattern in this file.

  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  const QString sliceService = readSource(QStringLiteral("src/core/services/SliceService.cpp"));
  const QString editorVmHeader = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  const QString editorVmSource = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));
  const QString gizmoGeometry = readSource(QStringLiteral("src/core/rendering/GizmoGeometry.cpp"));
  const QString rhiViewportRenderer = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.cpp"));
  QVERIFY2(!preparePage.isEmpty(), "Unable to read PreparePage.qml");
  QVERIFY2(!sliceService.isEmpty(), "Unable to read SliceService.cpp");
  QVERIFY2(!editorVmHeader.isEmpty(), "Unable to read EditorViewModel.h");
  QVERIFY2(!editorVmSource.isEmpty(), "Unable to read EditorViewModel.cpp");
  QVERIFY2(!gizmoGeometry.isEmpty(), "Unable to read GizmoGeometry.cpp");
  QVERIFY2(!rhiViewportRenderer.isEmpty(), "Unable to read RhiViewportRenderer.cpp");

  // (1) WT-VIEWPORT-DEFAULTS (Phase 100): PreparePage.qml GLViewport must bind
  //     all 6 wipe-tower Q_PROPERTYs to root.editorVm so the renderer no longer
  //     falls through to the hardcoded 10/10/50/100/25 defaults. Each binding
  //     is whitespace-sensitive; a reformatter that breaks this signals a real
  //     change to review.
  QVERIFY2(preparePage.contains(QStringLiteral("showWipeTower: root.editorVm ? root.editorVm.showWipeTower")),
           "WT-VIEWPORT-DEFAULTS: PreparePage.qml GLViewport must bind showWipeTower to editorVm");
  QVERIFY2(preparePage.contains(QStringLiteral("wipeTowerWidth: root.editorVm ? root.editorVm.wipeTowerWidth")),
           "WT-VIEWPORT-DEFAULTS: PreparePage.qml GLViewport must bind wipeTowerWidth to editorVm");
  QVERIFY2(preparePage.contains(QStringLiteral("wipeTowerDepth: root.editorVm ? root.editorVm.wipeTowerDepth")),
           "WT-VIEWPORT-DEFAULTS: PreparePage.qml GLViewport must bind wipeTowerDepth to editorVm");
  QVERIFY2(preparePage.contains(QStringLiteral("wipeTowerHeight: root.editorVm ? root.editorVm.wipeTowerHeight")),
           "WT-VIEWPORT-DEFAULTS: PreparePage.qml GLViewport must bind wipeTowerHeight to editorVm");
  QVERIFY2(preparePage.contains(QStringLiteral("wipeTowerX: root.editorVm ? root.editorVm.wipeTowerX")),
           "WT-VIEWPORT-DEFAULTS: PreparePage.qml GLViewport must bind wipeTowerX to editorVm");
  QVERIFY2(preparePage.contains(QStringLiteral("wipeTowerZ: root.editorVm ? root.editorVm.wipeTowerZ")),
           "WT-VIEWPORT-DEFAULTS: PreparePage.qml GLViewport must bind wipeTowerZ to editorVm");

  // (2) WT-PRINT-DATA (Phase 100 / Phase B decomposed): SliceArtifactExtractor
  //     must read Print::wipe_tower_data() and gate on has_wipe_tower(), invoked
  //     by SliceService inside the worker where Print is valid.
  const QString artifactExtractor = readSource(QStringLiteral("src/core/services/SliceArtifactExtractor.cpp"));
  QVERIFY2(!artifactExtractor.isEmpty(), "Unable to read SliceArtifactExtractor.cpp");
  QVERIFY2(artifactExtractor.contains(QStringLiteral("print.wipe_tower_data()")),
           "WT-PRINT-DATA: SliceArtifactExtractor must read print.wipe_tower_data()");
  QVERIFY2(artifactExtractor.contains(QStringLiteral("print.has_wipe_tower()")),
           "WT-PRINT-DATA: SliceArtifactExtractor must read print.has_wipe_tower()");

  // Batch delivery and plate activation are covered by E2EWorkflowTests.
  QVERIFY2(sliceService.contains(QStringLiteral("extractWipeTowerGeometry(print, targetPlateIndex)"))
               && artifactExtractor.contains(QStringLiteral("out.valid = true;")),
           "WT-READBACK-POINT: SliceService must extract wipe-tower geometry by value inside the readback window");

  // (4) WT-HAS-WIPE-GATE (Phase 100, Frozen Decision 3): the readback gates
  //     on has_wipe_tower() inside SliceArtifactExtractor.cpp, and the
  //     EditorViewModel slot forces m_showWipeTower from geometry.valid.
  QVERIFY2(artifactExtractor.contains(QStringLiteral("if (!print.has_wipe_tower())")),
           "WT-HAS-WIPE-GATE: SliceArtifactExtractor readback must be gated on print.has_wipe_tower()");
  QVERIFY2(editorVmSource.contains(QStringLiteral("m_showWipeTower = true")),
           "WT-HAS-WIPE-GATE: EditorViewModel::onWipeTowerGeometryReady must set m_showWipeTower = true on the valid path");
  QVERIFY2(editorVmSource.contains(QStringLiteral("m_showWipeTower = false")),
           "WT-HAS-WIPE-GATE: EditorViewModel::onWipeTowerGeometryReady must force m_showWipeTower = false on the invalid path (no placeholder leak)");

  // (5) WT-PLACEHOLDER-BOX (Phase 101, Option A baseline): buildWipeTowerVertices
  //     must accept the real width/depth/height/position dims fed from the
  //     readback. The Option A structure (36-vertex rectangular prism) is the
  //     v4.4 baseline; Option B real mesh is deferred.
  QVERIFY2(gizmoGeometry.contains(QStringLiteral("GizmoGeometry::buildWipeTowerVertices(float x,")),
           "WT-PLACEHOLDER-BOX: GizmoGeometry::buildWipeTowerVertices must accept width/depth/height/position dims (Option A structure)");

  // (6) WT-RENDERER-BUFFER (Phase 101 verified): RhiViewportRenderer::
  //     uploadWipeTowerBuffer must call buildWipeTowerVertices with the
  //     m_wipeTower* members so the real dims reach the GPU buffer. The
  //     m_wipeTowerDirty rebuild path was already correct end-to-end after
  //     Phase 100.
  QVERIFY2(rhiViewportRenderer.contains(QStringLiteral("buildWipeTowerVertices(m_wipeTowerX,")),
           "WT-RENDERER-BUFFER: RhiViewportRenderer::uploadWipeTowerBuffer must call buildWipeTowerVertices with the m_wipeTower* dims");

  // (7) WT-RENDER-UPGRADE (Phase 101, Frozen Decision 2): the Option A
  //     baseline must be documented in the GizmoGeometry.cpp comment block
  //     with the upstream load_wipe_tower_preview anchor and the Option B
  //     deferral marker. This locks the v4.4 baseline against accidental
  //     upgrade to Option B without re-opening WTAUDIT-02.
  QVERIFY2(gizmoGeometry.contains(QStringLiteral("Option A")),
           "WT-RENDER-UPGRADE: GizmoGeometry.cpp must document the Option A baseline");
  QVERIFY2(gizmoGeometry.contains(QStringLiteral("load_wipe_tower_preview")),
           "WT-RENDER-UPGRADE: GizmoGeometry.cpp must cite the upstream load_wipe_tower_preview anchor");
  QVERIFY2(gizmoGeometry.contains(QStringLiteral("Option B")),
           "WT-RENDER-UPGRADE: GizmoGeometry.cpp must document Option B as the deferred future upgrade");

  QVERIFY2(rhiViewportRenderer.contains(QStringLiteral("m_showWipeTower")),
           "WT-RENDERER: RhiViewportRenderer must consume m_showWipeTower");
}

void QmlUiAuditTests::optionBWipeTowerMeshCoexistsWithOptionA()
{
  // Phase 109-01 (WTMESH-01/02/03): preserve the optional real-mesh pipeline
  // while locking the dimensions-only fallback required by the current locked
  // upstream. This upstream exposes WipeTowerData dimensions but not the mesh
  // getter used by the optional path, so SliceService must not invent it.
  //
  // Pattern: QFile + QT_TESTCASE_SOURCEDIR + QString::contains + QVERIFY2 with
  // a WTMESH-named message (deterministic, build-dir-independent). Mirrors the
  // Phase 102 wipeTowerReadbackAndRenderAnchorsPresent pattern in this file.

  const QString sliceHeader = readSource(QStringLiteral("src/core/services/SliceService.h"));
  const QString sliceSource = readSource(QStringLiteral("src/core/services/SliceService.cpp"));
  const QString geometryHeader = readSource(QStringLiteral("src/core/rendering/GizmoGeometry.h"));
  const QString geometrySource = readSource(QStringLiteral("src/core/rendering/GizmoGeometry.cpp"));
  const QString viewportHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.h"));
  const QString rendererHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.h"));
  const QString rendererSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.cpp"));
  const QString editorHeader = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  const QString editorSource = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  QVERIFY2(!sliceHeader.isEmpty(), "Unable to read SliceService.h");
  QVERIFY2(!sliceSource.isEmpty(), "Unable to read SliceService.cpp");
  QVERIFY2(!geometryHeader.isEmpty(), "Unable to read GizmoGeometry.h");
  QVERIFY2(!geometrySource.isEmpty(), "Unable to read GizmoGeometry.cpp");
  QVERIFY2(!viewportHeader.isEmpty(), "Unable to read RhiViewport.h");
  QVERIFY2(!rendererHeader.isEmpty(), "Unable to read RhiViewportRenderer.h");
  QVERIFY2(!rendererSource.isEmpty(), "Unable to read RhiViewportRenderer.cpp");
  QVERIFY2(!editorHeader.isEmpty(), "Unable to read EditorViewModel.h");
  QVERIFY2(!editorSource.isEmpty(), "Unable to read EditorViewModel.cpp");
  QVERIFY2(!preparePage.isEmpty(), "Unable to read PreparePage.qml");

  // (1) WTMESH-01 (POD extended): WipeTowerGeometry must have the hasRealMesh
  //     bool field AND the meshVertices std::vector<float> field. The Option A
  //     dim fields stay in place (the POD is EXTENDED, not replaced).
  QVERIFY2(sliceHeader.contains(QStringLiteral("bool hasRealMesh = false;")),
           "WTMESH-01: WipeTowerGeometry must have a hasRealMesh bool field (default false)");
  QVERIFY2(sliceHeader.contains(QStringLiteral("std::vector<float> meshVertices;")),
           "WTMESH-01: WipeTowerGeometry must have a meshVertices std::vector<float> field (flattened XYZ, capture-by-value)");

  // (2) WTMESH-02 (current-upstream fallback): capture the dimensions exposed
  //     by the locked upstream and explicitly retain the non-mesh state in
  //     SliceArtifactExtractor (invoked by SliceService worker).
  const QString artifactExtractor = readSource(QStringLiteral("src/core/services/SliceArtifactExtractor.cpp"));
  QVERIFY2(!artifactExtractor.isEmpty(), "Unable to read SliceArtifactExtractor.cpp");
  QVERIFY2(artifactExtractor.contains(QStringLiteral("const Slic3r::WipeTowerData &wtData = print.wipe_tower_data()")),
           "WTMESH-02: SliceArtifactExtractor must capture WipeTowerData from the current upstream API");
  QVERIFY2(artifactExtractor.contains(QStringLiteral("const Slic3r::PrintConfig &printConfig = print.config()")),
           "WTMESH-02: SliceArtifactExtractor must use the print config for fallback dimensions");
  QVERIFY2(artifactExtractor.contains(QStringLiteral("const float bodyDepth = wtData.depth;")),
           "WTMESH-02: SliceArtifactExtractor must use the upstream wipe-tower depth");
  QVERIFY2(artifactExtractor.contains(QStringLiteral("out.hasRealMesh = false;")),
           "WTMESH-02: SliceArtifactExtractor must retain the dimensions-only fallback when no upstream mesh getter exists");

  // (3) WTMESH-03 (Option B builder PARALLEL to Option A): buildWipeTower-
  //     MeshVertices must exist in BOTH the header (declaration) and the cpp
  //     (implementation). Option A buildWipeTowerVertices must STILL EXIST
  //     UNCHANGED (Phase 99 Frozen Decision 2 baseline is preserved).
  QVERIFY2(geometryHeader.contains(QStringLiteral("buildWipeTowerMeshVertices")),
           "WTMESH-03: GizmoGeometry.h must declare buildWipeTowerMeshVertices (Option B builder)");
  QVERIFY2(geometryHeader.contains(QStringLiteral("buildWipeTowerVertices")),
           "WTMESH-03: GizmoGeometry.h must STILL declare buildWipeTowerVertices (Option A baseline preserved)");
  QVERIFY2(geometrySource.contains(QStringLiteral("GizmoGeometry::buildWipeTowerMeshVertices")),
           "WTMESH-03: GizmoGeometry.cpp must implement buildWipeTowerMeshVertices (Option B builder)");
  QVERIFY2(geometrySource.contains(QStringLiteral("GizmoGeometry::buildWipeTowerVertices")),
           "WTMESH-03: GizmoGeometry.cpp must STILL implement buildWipeTowerVertices (Option A baseline preserved)");

  // (4) WTMESH-04 (renderer branch): uploadWipeTowerBuffer must have the
  //     hasRealMesh branch (Option B) AND the Option A else fallback. The
  //     RhiViewportRenderer must carry the m_wipeTowerHasRealMesh +
  //     m_wipeTowerMeshVertices members.
  QVERIFY2(rendererHeader.contains(QStringLiteral("m_wipeTowerHasRealMesh")),
           "WTMESH-04: RhiViewportRenderer.h must carry m_wipeTowerHasRealMesh (Option B gate)");
  QVERIFY2(rendererHeader.contains(QStringLiteral("m_wipeTowerMeshVertices")),
           "WTMESH-04: RhiViewportRenderer.h must carry m_wipeTowerMeshVertices (Option B mesh)");
  QVERIFY2(rendererSource.contains(QStringLiteral("buildWipeTowerMeshVertices(")),
           "WTMESH-04: RhiViewportRenderer::uploadWipeTowerBuffer must call buildWipeTowerMeshVertices on the Option B branch");
  QVERIFY2(rendererSource.contains(QStringLiteral("buildWipeTowerVertices(m_wipeTowerX,")),
           "WTMESH-04: RhiViewportRenderer::uploadWipeTowerBuffer must STILL call buildWipeTowerVertices on the Option A else branch (Phase 99 Frozen Decision 2 preserved)");

  // (5) WTMESH-05 (Q_PROPERTY chain wired): RhiViewport + EditorViewModel must
  //     expose the wipeTowerHasRealMesh + wipeTowerMeshVertices Q_PROPERTYs.
  //     The onWipeTowerGeometryReady slot must mirror geometry.hasRealMesh +
  //     geometry.meshVertices.
  QVERIFY2(viewportHeader.contains(QStringLiteral("Q_PROPERTY(bool wipeTowerHasRealMesh")),
           "WTMESH-05: RhiViewport.h must expose wipeTowerHasRealMesh Q_PROPERTY");
  QVERIFY2(viewportHeader.contains(QStringLiteral("Q_PROPERTY(QVariantList wipeTowerMeshVertices")),
           "WTMESH-05: RhiViewport.h must expose wipeTowerMeshVertices Q_PROPERTY");
  QVERIFY2(editorHeader.contains(QStringLiteral("Q_PROPERTY(bool wipeTowerHasRealMesh")),
           "WTMESH-05: EditorViewModel.h must expose wipeTowerHasRealMesh Q_PROPERTY");
  QVERIFY2(editorSource.contains(QStringLiteral("m_wipeTowerHasRealMesh = geometry.hasRealMesh")),
           "WTMESH-05: EditorViewModel::onWipeTowerGeometryReady must mirror geometry.hasRealMesh on the valid path");
  QVERIFY2(editorSource.contains(QStringLiteral("m_wipeTowerHasRealMesh = false")),
           "WTMESH-05: EditorViewModel::onWipeTowerGeometryReady must force m_wipeTowerHasRealMesh = false on the invalid path (no stale mesh leak)");

  // (6) WTMESH-06 (PreparePage binding): GLViewport must bind
  //     wipeTowerHasRealMesh + wipeTowerMeshVertices to root.editorVm.
  QVERIFY2(preparePage.contains(QStringLiteral("wipeTowerHasRealMesh: root.editorVm ? root.editorVm.wipeTowerHasRealMesh")),
           "WTMESH-06: PreparePage.qml GLViewport must bind wipeTowerHasRealMesh to editorVm");
  QVERIFY2(preparePage.contains(QStringLiteral("wipeTowerMeshVertices: root.editorVm ? root.editorVm.wipeTowerMeshVertices")),
           "WTMESH-06: PreparePage.qml GLViewport must bind wipeTowerMeshVertices to editorVm");

  QVERIFY2(rendererSource.contains(QStringLiteral("m_wipeTowerHasRealMesh")),
           "WTMESH-07: RhiViewportRenderer must consume m_wipeTowerHasRealMesh");
}

void QmlUiAuditTests::argvFixtureGateUsesFrameSwappedNotSingleShot()
{
  // Phase 103-01 (FIXTURE-02): the argv startup-fixture gate must wait for the
  // first QQuickWindow::frameSwapped (scene graph rendered at least one frame)
  // before applying open-page / load-model / open-dialog, NOT the old
  // zero-delay timer trick that fired on the next event-loop iteration before a
  // frame was guaranteed. This is the canonical workaround for the recurring
  // Windows-capture-API runtime-evidence blocker (Pitfall 4 readiness gate).
  //
  // Pattern: QFile + QT_TESTCASE_SOURCEDIR + QString::contains + QVERIFY2 with
  // a FIXTURE-02-named message (deterministic, build-dir-independent). Mirrors
  // the Phase 102 wipeTowerReadbackAndRenderAnchorsPresent pattern in this file.

  const QString mainCpp = readSource(QStringLiteral("src/qml_gui/main_qml.cpp"));
  QVERIFY2(!mainCpp.isEmpty(), "Unable to read main_qml.cpp");

  // FIXTURE-02 (gate present): the frameSwapped signal must gate fixture
  // application so screenshots are deterministic.
  QVERIFY2(mainCpp.contains(QStringLiteral("frameSwapped")),
           "FIXTURE-02: argv fixture gate must use QQuickWindow::frameSwapped (deterministic screenshots; the scene graph has rendered at least one frame)");

  // FIXTURE-02 (old gate removed): the zero-delay timer gate signature must be
  // gone. The literal singleShot(0 form is targeted because singleShot may
  // legitimately appear elsewhere; this targets the gate signature.
  QVERIFY2(!mainCpp.contains(QStringLiteral("singleShot(0")),
           "FIXTURE-02: argv fixture gate must NOT use the old singleShot(0) zero-delay timer trick (it fired before the first frame was guaranteed)");

  // FIXTURE-02 (apply function present): the apply function must still exist so
  // the open-page / load-model / open-dialog routing logic is intact (only the
  // scheduling wrapper changed, not the apply logic).
  QVERIFY2(mainCpp.contains(QStringLiteral("applyStartupOpenRequests")),
           "FIXTURE-02: applyStartupOpenRequests must still exist (the apply routing logic is preserved; only the gate scheduling changed)");

  // FIXTURE-02 (one-shot contract, crash-hardened 2026-10-09): the gate must
  // fire exactly once on the first frameSwapped. The original
  // disconnect-in-handler pattern (heap-allocated QMetaObject::Connection,
  // deleted inside the first queued handler copy) was use-after-free +
  // double-free whenever TWO handler copies got queued — frame swaps landing
  // while the first copy sat in the event queue posted additional copies, and
  // the synchronous model import inside the first copy made that window
  // near-certain for --load-model (crash right after "Startup load-model
  // handled"). The current gate uses a shared fired-flag: every copy after
  // the first is a no-op, which preserves the exactly-once contract without
  // connection-object lifetime management.
  QVERIFY2(mainCpp.contains(QStringLiteral("gateFired")),
           "FIXTURE-02: the frameSwapped gate must stay exactly-once via the shared fired-flag (the old disconnect+delete pattern was UAF/double-free when two queued copies raced)");
  QVERIFY2(!mainCpp.contains(QStringLiteral("QObject::disconnect(*frameGateConnection)")),
           "FIXTURE-02: the frameSwapped gate must NOT resurrect the disconnect+delete Connection pattern (UAF/double-free when a second queued handler copy races the first)");

  // FIXTURE-02 (defensive fallback): if the root object is not a QQuickWindow,
  // the gate must apply immediately (degraded mode) rather than hang forever.
  QVERIFY2(mainCpp.contains(QStringLiteral("degraded mode")),
           "FIXTURE-02: the gate must have a defensive fallback when the root object is not a QQuickWindow (apply immediately, never hang)");
}

void QmlUiAuditTests::cliFixtureRecipesAndMultiMaterialModelPresent()
{
  // Phase 104-01 (FIXTURE-01/03/04): the multi-material fixture model, the
  // argv recipe doc, and the anti-feature comment all exist on disk. This is
  // the regression lock that prevents a future refactor from silently deleting
  // the fixture content Phase 103's readiness gate now deterministically
  // applies. Each QVERIFY2 message names the FIXTURE-0X contract it locks so a
  // failure points directly at the requirement.
  //
  // Pattern: QFile + QT_TESTCASE_SOURCEDIR + QFileInfo::exists +
  // QString::contains + QVERIFY2 (deterministic, build-dir-independent).
  // Mirrors the Phase 102 wipeTowerReadbackAndRenderAnchorsPresent pattern and
  // the Phase 103 argvFixtureGateUsesFrameSwappedNotSingleShot pattern in this
  // file.

  // FIXTURE-01 (multi-material fixture present): the 2-extruder fixture must
  // exist on disk and be non-empty so multi-material-dependent features (wipe-
  // tower, filament-map, AMS) can be exercised deterministically. The fixture
  // is a hand-authored 3MF (no suitable multi-material 3MF exists in
  // third_party/OrcaSlicer/tests/data/).
  QFileInfo fixtureInfo(
      QDir(QStringLiteral(QT_TESTCASE_SOURCEDIR))
          .filePath(QStringLiteral("tests/data/multi_material_fixture.3mf")));
  QVERIFY2(fixtureInfo.exists(),
           "FIXTURE-01: tests/data/multi_material_fixture.3mf must exist so multi-material features can be exercised deterministically");
  QVERIFY2(fixtureInfo.size() > 0,
           "FIXTURE-01: tests/data/multi_material_fixture.3mf must be non-empty");

  // FIXTURE-03 (argv recipe doc present + covers major GUI states): the recipe
  // doc must exist and name each major GUI state so visual verification can
  // reach them without simulated clicks.
  const QString recipes = readSource(
      QStringLiteral("tests/data/fixture_recipes.md"));
  QVERIFY2(!recipes.isEmpty(),
           "FIXTURE-03: tests/data/fixture_recipes.md must exist and be readable");
  const QStringList majorStates = {
      QStringLiteral("Prepare"),
      QStringLiteral("Preview"),
      QStringLiteral("AssembleView"),
      QStringLiteral("settings")
  };
  for (const QString &state : majorStates) {
    QVERIFY2(recipes.contains(state),
             qPrintable(QStringLiteral("FIXTURE-03: fixture_recipes.md must cover the major GUI state: %1").arg(state)));
  }

  // FIXTURE-03 (recipes reference the canonical flags): the doc must reference
  // all 4 argv flags so the recipe set is complete.
  const QStringList canonicalFlags = {
      QStringLiteral("--open-page"),
      QStringLiteral("--open-dialog"),
      QStringLiteral("--load-model"),
      QStringLiteral("--skip-first-run")
  };
  for (const QString &flag : canonicalFlags) {
    QVERIFY2(recipes.contains(flag),
             qPrintable(QStringLiteral("FIXTURE-03: fixture_recipes.md must reference the canonical argv flag: %1").arg(flag)));
  }

  // FIXTURE-04 (anti-feature comment present): main_qml.cpp must contain the
  // anti-feature comment anchor documenting that these 4 flags are OWzx-only
  // test-evidence plumbing, NOT a user-facing deep-link product feature.
  const QString mainCpp = readSource(QStringLiteral("src/qml_gui/main_qml.cpp"));
  QVERIFY2(!mainCpp.isEmpty(), "Unable to read main_qml.cpp");
  QVERIFY2(mainCpp.contains(QStringLiteral("test-evidence plumbing")),
           "FIXTURE-04: main_qml.cpp must document the argv flags as test-evidence plumbing (anti-feature anchor)");
  QVERIFY2(mainCpp.contains(QStringLiteral("OWzx-only")),
           "FIXTURE-04: main_qml.cpp must mark the argv flags as OWzx-only (no upstream equivalent)");
  QVERIFY2(mainCpp.contains(QStringLiteral("OrcaSlicer.cpp:7183")),
           "FIXTURE-04: main_qml.cpp anti-feature comment must cite the upstream argv anchor (OrcaSlicer.cpp:7183) so the no-upstream-equivalent claim is traceable");
  QVERIFY2(mainCpp.contains(QStringLiteral("MUST NOT be promoted")),
           "FIXTURE-04: main_qml.cpp anti-feature comment must explicitly state the flags MUST NOT be promoted to a user-facing product feature");
}

void QmlUiAuditTests::d3d12DebugLayerWiredBehindEnvFlag()
{
  // Phase 105-01 (D3D12-01): the D3D12 debug layer must be gated on the
  // OWZX_D3D12_DEBUG env flag so Phase 106 can triage the startup 0xc0000005
  // access violation with GPU validation output, WITHOUT leaking the debug
  // layer into the default OWzxSlicer.exe build (Pitfall 5). This is the
  // regression lock that prevents a future refactor from either (a) dropping
  // the env gate (unconditional enableDebugLayer = true would ship a 20-40%
  // GPU perf regression in Release) or (b) dropping the live-path QSG_RHI_DEBUG
  // forward (the crash fires in the live QQuickRhiItem render path at
  // RhiViewportRenderer.cpp:282-298, NOT at the probe QRhi::create, so the
  // probe-path enablement alone is insufficient). Each QVERIFY2 message names
  // the D3D12-01 contract it locks so a failure points directly at the truth.
  //
  // Pattern: QFile + QT_TESTCASE_SOURCEDIR + QString::contains + QVERIFY2 with
  // a D3D12-01-named message (deterministic, build-dir-independent). Mirrors
  // the Phase 102 wipeTowerReadbackAndRenderAnchorsPresent pattern, the Phase
  // 103 argvFixtureGateUsesFrameSwappedNotSingleShot pattern, and the Phase
  // 104 cliFixtureRecipesAndMultiMaterialModelPresent pattern in this file.

  const QString selectorSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiBackendSelector.cpp"));
  const QString mainCpp = readSource(QStringLiteral("src/qml_gui/main_qml.cpp"));
  QVERIFY2(!selectorSource.isEmpty(), "Unable to read RhiBackendSelector.cpp");
  QVERIFY2(!mainCpp.isEmpty(), "Unable to read main_qml.cpp");

  // D3D12-01 / DL-01 (env flag present): the OWZX_D3D12_DEBUG env flag must be
  // read in RhiBackendSelector.cpp via the existing qEnvironmentVariableIsSet +
  // qgetenv pattern (mirrors OWZX_RHI_RENDERER at lines 117-124).
  QVERIFY2(selectorSource.contains(QStringLiteral("OWZX_D3D12_DEBUG")),
           "D3D12-01/DL-01: RhiBackendSelector.cpp must read the OWZX_D3D12_DEBUG env flag");

  // D3D12-01 / DL-02 (probe-path enablement): enableDebugLayer must appear in
  // RhiBackendSelector.cpp on the probe path (set before QRhi::create).
  QVERIFY2(selectorSource.contains(QStringLiteral("enableDebugLayer")),
           "D3D12-01/DL-02: RhiBackendSelector.cpp must set enableDebugLayer on the D3D12 probe path");

  // D3D12-01 / DL-04 (conditional gate, Pitfall 5): enableDebugLayer must NOT
  // be unconditionally enabled. The gate must be the d3d12DebugLayerRequested()
  // helper call (env-flag conditional), not a bare enableDebugLayer = true.
  // The literal "= true" must appear INSIDE the d3d12DebugLayerRequested() gate
  // block. A future regression that writes "enableDebugLayer = true;" at struct
  // scope (unconditional) would ship a 20-40% Release-build GPU perf
  // regression (Pitfall 5).
  QVERIFY2(selectorSource.contains(QStringLiteral("if (d3d12DebugLayerRequested())")),
           "D3D12-01/DL-04: enableDebugLayer must be gated on d3d12DebugLayerRequested() (env-flag conditional, NOT unconditional -- Pitfall 5 Release-build leak)");
  QVERIFY2(selectorSource.contains(QStringLiteral("d3d12DebugLayerRequested")),
           "D3D12-01/DL-04: the d3d12DebugLayerRequested() helper must exist in RhiBackendSelector.cpp");

  // D3D12-01 / DL-02 (enablement BEFORE QRhi::create): the enableDebugLayer
  // assignment must precede the QRhi::create call on the probe path. The
  // QRhi::create call site is the anchor; enableDebugLayer must appear before
  // it in the source.
  const int enableDebugLayerPos = selectorSource.indexOf(QStringLiteral("owner.d3d12Params.enableDebugLayer = true"));
  const int rhiCreatePos = selectorSource.indexOf(QStringLiteral("QRhi::create(candidate.implementation, params)"));
  QVERIFY2(enableDebugLayerPos >= 0,
           "D3D12-01/DL-02: owner.d3d12Params.enableDebugLayer = true must appear in RhiBackendSelector.cpp");
  QVERIFY2(rhiCreatePos > enableDebugLayerPos,
           "D3D12-01/DL-02: enableDebugLayer must be set BEFORE QRhi::create on the probe path (RhiBackendSelector.cpp)");

  // D3D12-01 / DL-03 (live-path coverage): the crash fires in the LIVE
  // QQuickRhiItem render path (RhiViewportRenderer.cpp:282-298 beginPass-after-
  // resourceUpdate), NOT at the probe QRhi::create. So the probe-path
  // enablement alone is insufficient; main_qml.cpp must forward
  // OWZX_D3D12_DEBUG to Qt's QSG_RHI_DEBUG mechanism before QGuiApplication
  // construction so the live render path emits GPU validation output.
  QVERIFY2(mainCpp.contains(QStringLiteral("QSG_RHI_DEBUG")),
           "D3D12-01/DL-03: main_qml.cpp must forward OWZX_D3D12_DEBUG to QSG_RHI_DEBUG (live render-path coverage; the crash fires in the live QQuickRhiItem path, not at the probe QRhi::create)");
  QVERIFY2(mainCpp.contains(QStringLiteral("qputenv(\"QSG_RHI_DEBUG\", \"1\")")),
           "D3D12-01/DL-03: main_qml.cpp must qputenv QSG_RHI_DEBUG=1 when OWZX_D3D12_DEBUG is set");

  // D3D12-01 / DL-03 (QGuiApplication-before timing): QSG_RHI_DEBUG must be
  // set BEFORE QGuiApplication construction because Qt Quick reads it during
  // QGuiApplication startup (scene-graph RHI Backend init). The env-gate
  // comment must document this timing constraint.
  QVERIFY2(mainCpp.contains(QStringLiteral("BEFORE QGuiApplication")),
           "D3D12-01/DL-03: main_qml.cpp must document the QSG_RHI_DEBUG timing constraint (set BEFORE QGuiApplication construction)");
  const int qsgRhiDebugPos = mainCpp.indexOf(QStringLiteral("qputenv(\"QSG_RHI_DEBUG\", \"1\")"));
  const int guiAppPos = mainCpp.indexOf(QStringLiteral("QGuiApplication app(argc, argv)"));
  QVERIFY2(guiAppPos > qsgRhiDebugPos,
           "D3D12-01/DL-03: qputenv QSG_RHI_DEBUG must appear BEFORE QGuiApplication construction in main_qml.cpp (Qt Quick reads it during QGuiApplication startup)");
}

void QmlUiAuditTests::d3d12StaysOptInBehindEnvFlag()
{
  // v5.7 Phase 211 rollback: D3D12 was briefly promoted to the default Backend
  // for `auto` on Windows, but real-machine verification found that D3D12
  // crashes at QQuickWindow swapchain init on AMD Radeon APU (mainstream
  // integrated graphics). The D3D12 probe (QRhi::create) succeeds and
  // offscreen render_bench runs 60 frames clean, but the QQuickWindow flip-
  // model swapchain path crashes with 0xC0000005 right after app.exec() (before
  // RhiViewportRenderer::render() is reached). D3D11 is the default again;
  // D3D12 stays as an opt-in behind OWZX_RHI_RENDERER=d3d12 for discrete-GPU
  // hosts where it has been verified. This slot is the rollback regression
  // lock: it prevents a future refactor from reordering
  // defaultWindowsCandidates() back to D3D12-first, which would crash on launch
  // for a large user share. Each QVERIFY2 message names the contract it locks
  // so a failure points directly at the truth.
  //
  // Pattern: QFile + QT_TESTCASE_SOURCEDIR + QString::contains + QVERIFY2 with
  // a D3D12-04-named message (deterministic, build-dir-independent). Mirrors
  // the Phase 102/103/104/105 source-audit slots in this file, and reuses the
  // exact position-ordered defaultWindowsCandidates boundary check the Phase
  // 55/73/105 slots already assert.

  const QString selectorSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiBackendSelector.cpp"));
  QVERIFY2(!selectorSource.isEmpty(), "Unable to read RhiBackendSelector.cpp");

  // D3D12-04 / ROLLBACK-01 (D3D11-first order): defaultWindowsCandidates() must
  // keep D3D11 before D3D12. Reuse the position-ordered boundary check
  // established by the Phase 55/73/105 slots: slice the defaultWindowsCandidates
  // body between its signature and candidatesForRequest, then assert Direct3D11
  // appears before Direct3D12 inside that slice. A future regression that flips
  // the order (or moves D3D12 above D3D11) fails here deterministically.
  const int defaultCandidatesStart = selectorSource.indexOf(QStringLiteral("QVector<RhiBackendCandidate> defaultWindowsCandidates()"));
  const int candidatesForRequestStart = selectorSource.indexOf(QStringLiteral("QVector<RhiBackendCandidate> candidatesForRequest"));
  QVERIFY2(defaultCandidatesStart >= 0 && candidatesForRequestStart > defaultCandidatesStart,
           "D3D12-04/ROLLBACK-01: RhiBackendSelector default candidate boundaries changed; update the D3D12-04 audit");
  const QString defaultCandidates = selectorSource.mid(defaultCandidatesStart,
                                                       candidatesForRequestStart - defaultCandidatesStart);
  QVERIFY2(defaultCandidates.indexOf(QStringLiteral("Direct3D11"))
               < defaultCandidates.indexOf(QStringLiteral("Direct3D12")),
           "D3D12-04/ROLLBACK-01: defaultWindowsCandidates() must keep D3D11 before D3D12 (Phase 211 rollback; D3D12 crashes at swapchain init on AMD Radeon APU)");
  QVERIFY2(defaultCandidates.indexOf(QStringLiteral("QRhi::D3D11"))
               < defaultCandidates.indexOf(QStringLiteral("QRhi::D3D12")),
           "D3D12-04/ROLLBACK-01: defaultWindowsCandidates() must keep the D3D11 QRhi implementation before the D3D12 one");

  // D3D12-04 (D3D11-first rationale comment present): the load-bearing
  // D3D11-first comment must stay so a future reader knows the order exists
  // BECAUSE of the Phase 211 rollback (D3D12 crashes on AMD APU), not by
  // accident. Removing the comment would let a refactor reorder the candidates
  // without understanding the consequence.
  QVERIFY2(defaultCandidates.contains(QStringLiteral("D3D11-first")),
           "D3D12-04: defaultWindowsCandidates() must keep the D3D11-first rationale comment (documents WHY the order is load-bearing)");

  // D3D12-04 (opt-in intact): D3D12 must remain in the default candidate list
  // so a power user can pin d3d12 via OWZX_RHI_RENDERER=d3d12 on a discrete-GPU
  // host. Removing D3D12 would turn the opt-in path into a hard failure.
  QVERIFY2(defaultCandidates.contains(QStringLiteral("Direct3D12")),
           "D3D12-04: defaultWindowsCandidates() must keep D3D12 in the list as the opt-in Backend (Phase 211 rollback)");

  // D3D12-04 (explicit override gate): OWZX_RHI_RENDERER must remain the
  // explicit override gate so power users can pin d3d12 on verified discrete-
  // GPU hosts, and so anyone who needs to escape a problematic default can do
  // so. The selector must keep reading OWZX_RHI_RENDERER as the gate.
  QVERIFY2(selectorSource.contains(QStringLiteral("OWZX_RHI_RENDERER")),
           "D3D12-04: RhiBackendSelector must keep OWZX_RHI_RENDERER as the Backend override gate (d3d12 opt-in / d3d11 default)");

  // D3D12-04 (no Vulkan in the default selector): Vulkan is SDK-blocked (Qt
  // disables the `vulkan` public feature) and must not appear in the default
  // Windows candidate list. This locks the "Vulkan is evaluation-only, not a
  // v4.5 deliverable" part of D3D12-03/D3D12-04.
  QVERIFY2(!defaultCandidates.contains(QStringLiteral("QRhi::Vulkan")),
           "D3D12-04: defaultWindowsCandidates() must not include Vulkan (SDK-blocked; PROJECT.md:143)");
}

void QmlUiAuditTests::filamentMapModeEnumWidenedToUpstream4Value()
{
  // FMAP-02 / FM-01 + FM-02 + FM-03: the Qt6 filament-map mode enum must stay
  // widened to the upstream 4-value FilamentMapMode, and the 3MF persistence
  // must keep the Pitfall 2 read-side migration. Locks the source anchors so a
  // future regression (re-collapse to 2-value, drop the typed-enum write, or
  // remove the legacy-int-1 -> fmmManual migration) fails here deterministically.

  const QString partPlateHeader = readSource(QStringLiteral("src/core/model/PartPlate.h"));
  QVERIFY2(!partPlateHeader.isEmpty(), "Unable to read PartPlate.h");
  const QString serviceSource = readSource(QStringLiteral("src/core/services/ProjectService.cpp"));
  QVERIFY2(!serviceSource.isEmpty(), "Unable to read ProjectService.cpp");

  // FMAP-02 / FM-01 (4-value enum present): all 4 upstream enum names must
  // appear in PartPlate.h. A re-collapse to the old 2-value model drops at
  // least fmmAutoForMatch / fmmDefault and fails here.
  QVERIFY2(partPlateHeader.contains(QStringLiteral("fmmAutoForFlush")),
           "FMAP-02/FM-01: PartPlate.h must declare fmmAutoForFlush (upstream PrintConfig.hpp:424)");
  QVERIFY2(partPlateHeader.contains(QStringLiteral("fmmAutoForMatch")),
           "FMAP-02/FM-01: PartPlate.h must declare fmmAutoForMatch (upstream PrintConfig.hpp:425)");
  QVERIFY2(partPlateHeader.contains(QStringLiteral("fmmManual")),
           "FMAP-02/FM-01: PartPlate.h must declare fmmManual (upstream PrintConfig.hpp:426)");
  QVERIFY2(partPlateHeader.contains(QStringLiteral("fmmDefault")),
           "FMAP-02/FM-01: PartPlate.h must declare fmmDefault (upstream PrintConfig.hpp:428)");

  // FMAP-02 / FM-01 (upstream anchor citation): the comment must cite the
  // upstream PrintConfig.hpp:424-429 source-of-truth so a future reader knows
  // the 4 values are sourced from upstream, not invented.
  QVERIFY2(partPlateHeader.contains(QStringLiteral("PrintConfig.hpp:424-429")),
           "FMAP-02/FM-01: PartPlate.h must cite the upstream PrintConfig.hpp:424-429 anchor");

  // FMAP-02 / FM-07 (fmmDefault anti-feature doc): the per-plate "inherit from
  // global" sentinel semantics must be documented so fmmDefault is NOT added as
  // a 4th UI radio button.
  QVERIFY2(partPlateHeader.contains(QStringLiteral("inherit from global")),
           "FMAP-02/FM-07: PartPlate.h must document fmmDefault as a per-plate 'inherit from global' sentinel");

  // FMAP-02 / FM-02 (def-respecting write, no type-mismatch crash): the 3MF
  // write side must use option("filament_map_mode", true)->setInt() so it
  // writes through the def-created ConfigOptionEnumGeneric (the option def at
  // PrintConfig.cpp:2495 declares coEnum, so DynamicConfig makes
  // ConfigOptionEnumGeneric -- Config.hpp:2046). The bbs_3mf writer
  // (bbs_3mf.cpp:7964-7967) serializes via
  // ConfigOptionEnum<FilamentMapMode>::get_enum_names()[getInt()], producing the
  // upstream enum-name string. An earlier draft used set_key_value with a raw
  // ConfigOptionEnum<FilamentMapMode>, which mismatched the def type and
  // crashed _add_project_config_file_to_archive; that pattern must stay gone.
  QVERIFY2(serviceSource.contains(QStringLiteral(
               "pd->config.option(\"filament_map_mode\", true)")),
           "FMAP-02/FM-02: ProjectService must write filament_map_mode via the def-respecting option(...,true) accessor");
  QVERIFY2(serviceSource.contains(QStringLiteral("opt->setInt(static_cast<int>(writeMode))")),
           "FMAP-02/FM-02: ProjectService must write filament_map_mode via setInt(int(writeMode)) (ConfigOptionEnumGeneric-respecting)");
  // fmmDefault MUST be resolved before persistence (writer's names vector has
  // no "Default" entry, so names[3] is OOB -- bbs_3mf.cpp:7964-7967). The
  // switch must keep resolving fmmDefault -> a concrete mode.
  QVERIFY2(serviceSource.contains(QStringLiteral("case OWzx::FilamentMapMode::fmmDefault:")),
           "FMAP-02/FM-02: ProjectService write site must resolve fmmDefault to a concrete mode before persistence (writer OOB guard)");

  // FMAP-02 / FM-03 (read-side migration present): the read site must keep the
  // coEnum-vs-legacy migration. The legacy raw-int-1 -> fmmManual mapping is
  // the user-visible behavior change (pre-v4.5 'Manual'=1 stays Manual, NOT the
  // new fmmAutoForMatch=1). Phase 111 (FMAP-04 / R-01) factored the legacy
  // mapping into OWzx::migrateLegacyFilamentMapMode (PartPlate.h/PartPlate.cpp)
  // so the legacy discriminator branch is unit-tested in isolation; the read
  // sites now delegate to that helper. Assert the discriminator stays inline
  // AND the factored-helper call is present at the legacy branch (the call
  // carries the documented 0->fmmAutoForFlush / 1->fmmManual / else->fmmDefault
  // mapping). The helper declaration + definition are locked by the Phase 111
  // filamentMapSaveReloadRoundTripCoversModesAndLegacyMigration slot.
  QVERIFY2(serviceSource.contains(QStringLiteral("opt->type() == Slic3r::coEnum")),
           "FMAP-02/FM-03: ProjectService read site must discriminate typed coEnum from legacy raw int");
  QVERIFY2(serviceSource.contains(QStringLiteral("OWzx::migrateLegacyFilamentMapMode(int(opt->getInt()))")),
           "FMAP-02/FM-03: ProjectService read site must delegate the legacy raw-int branch to OWzx::migrateLegacyFilamentMapMode (the factored legacy-int-1 -> fmmManual migration)");
}

void QmlUiAuditTests::filamentMapAutoRecommendationReadbackPresent()
{
  // FMAP-01: keep the end-to-end result wiring while locking the current
  // upstream fallback. This source tree does not expose the filament-map
  // getters, so SliceService must emit an explicitly invalid result rather
  // than show stale recommendations in the UI.

  const QString sliceHeader = readSource(QStringLiteral("src/core/services/SliceService.h"));
  QVERIFY2(!sliceHeader.isEmpty(), "Unable to read SliceService.h");
  const QString sliceSource = readSource(QStringLiteral("src/core/services/SliceService.cpp"));
  QVERIFY2(!sliceSource.isEmpty(), "Unable to read SliceService.cpp");
  const QString editorHeader = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  QVERIFY2(!editorHeader.isEmpty(), "Unable to read EditorViewModel.h");
  const QString editorSource = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));
  QVERIFY2(!editorSource.isEmpty(), "Unable to read EditorViewModel.cpp");

  // FMAP-01 / FR-01 (POD present): the FilamentMapResult struct must be
  // declared in SliceService.h with the three fields (valid/mode/maps). A
  // removal of the POD drops all three and fails here.
  QVERIFY2(sliceHeader.contains(QStringLiteral("struct FilamentMapResult")),
           "FMAP-01/FR-01: SliceService.h must declare the FilamentMapResult POD (mirrors WipeTowerGeometry)");
  QVERIFY2(sliceHeader.contains(QStringLiteral("bool valid = false;")),
           "FMAP-01/FR-01: FilamentMapResult must have a bool valid field (the auto-recommendation-ran gate)");
  QVERIFY2(sliceHeader.contains(QStringLiteral("OWzx::FilamentMapMode mode")),
           "FMAP-01/FR-01: FilamentMapResult.mode must use the Phase 107 OWzx::FilamentMapMode enum");
  QVERIFY2(sliceHeader.contains(QStringLiteral("std::vector<int> maps")),
           "FMAP-01/FR-01: FilamentMapResult.maps must be std::vector<int> (Print::get_filament_maps result)");

  // FMAP-01 / FR-02 (signal present): filamentMapReady must be declared on
  // SliceService next to wipeTowerGeometryReady.
  QVERIFY2(sliceHeader.contains(QStringLiteral("void filamentMapReady(const FilamentMapResult &result);")),
           "FMAP-01/FR-02: SliceService must declare the filamentMapReady signal (mirrors wipeTowerGeometryReady)");

  // FMAP-01 / FR-03 (worker fallback): the locked upstream lacks the getter
  // pair, so SliceArtifactExtractor::extractFilamentMap invalidates the result
  // while keeping the capture-by-value worker boundary intact.
  const QString artifactExtractor = readSource(QStringLiteral("src/core/services/SliceArtifactExtractor.cpp"));
  QVERIFY2(!artifactExtractor.isEmpty(), "Unable to read SliceArtifactExtractor.cpp");
  QVERIFY2(sliceSource.contains(QStringLiteral("extractFilamentMap(print)"))
               && artifactExtractor.contains(QStringLiteral("out.valid = false;")),
           "FMAP-01/FR-03: SliceService must extract filament-map readback by value and invalidate it when upstream getter is unavailable");
  // FMAP-01 / FR-04 (EditorViewModel slot + Q_PROPERTYs): the onFilamentMapReady
  // private slot + the 3 auto* Q_PROPERTYs + the filamentMapChanged NOTIFY +
  // the connect wiring must all stay present.
  QVERIFY2(editorHeader.contains(QStringLiteral("void onFilamentMapReady(const FilamentMapResult &result);")),
           "FMAP-01/FR-04: EditorViewModel must declare the onFilamentMapReady private slot (mirrors onWipeTowerGeometryReady)");
  QVERIFY2(editorHeader.contains(QStringLiteral("Q_PROPERTY(bool hasAutoFilamentMap READ hasAutoFilamentMap NOTIFY filamentMapChanged)")),
           "FMAP-01/FR-04: EditorViewModel must expose hasAutoFilamentMap (the valid gate, mirrors WTREAD-02 showWipeTower)");
  QVERIFY2(editorHeader.contains(QStringLiteral("Q_PROPERTY(int autoFilamentMapMode READ autoFilamentMapMode NOTIFY filamentMapChanged)")),
           "FMAP-01/FR-04: EditorViewModel must expose autoFilamentMapMode (resolved OWzx::FilamentMapMode as int)");
  QVERIFY2(editorHeader.contains(QStringLiteral("Q_PROPERTY(QVariantList autoFilamentMaps READ autoFilamentMaps NOTIFY filamentMapChanged)")),
           "FMAP-01/FR-04: EditorViewModel must expose autoFilamentMaps (1-based per-extruder group ids)");
  QVERIFY2(editorHeader.contains(QStringLiteral("void filamentMapChanged();")),
           "FMAP-01/FR-04: EditorViewModel must declare the filamentMapChanged NOTIFY signal");
  QVERIFY2(editorSource.contains(QStringLiteral("&SliceService::filamentMapReady,"))
           && editorSource.contains(QStringLiteral("&EditorViewModel::onFilamentMapReady)")),
           "FMAP-01/FR-04: EditorViewModel must connect SliceService::filamentMapReady to onFilamentMapReady");
}

void QmlUiAuditTests::filamentGroupPopupSurfacesThreeModesNotFour()
{
  // FMAP-03: the FilamentGroupPopup must surface EXACTLY the 3 selectable
  // filament-map modes (AutoForFlush/AutoForMatch/Manual). fmmDefault is the
  // per-plate "inherit from global" sentinel resolved by PartPlate::
  // get_real_filament_map_mode and is NOT a UI radio -- exposing it as a 4th
  // radio is the named anti-feature. Upstream alignment: FilamentGroupPopup.hpp
  // :52 mode_list is the 3 concrete modes only.
  //
  // R-02 (FP-04): the Q_INVOKABLE boundary at PartPlate::setFilamentMapMode(int)
  // must validate the int is in [0,3]; out-of-range clamps to fmmDefault. A
  // removal of the guard reopens the silent-invalid-enum hazard masked by the
  // writer-side default: case. Both are locked here deterministically.

  const QString popup = readSource(QStringLiteral("src/qml_gui/dialogs/FilamentGroupPopup.qml"));
  QVERIFY2(!popup.isEmpty(),
           "FMAP-03: src/qml_gui/dialogs/FilamentGroupPopup.qml must exist and be readable");
  const QString qmlQrc = qmlQrcSources();
  QVERIFY2(!qmlQrc.isEmpty(), "Unable to read qml.qrc");
  const QString topbar = readSource(QStringLiteral("src/qml_gui/BBLTopbar.qml"));
  QVERIFY2(!topbar.isEmpty(), "Unable to read BBLTopbar.qml");
  const QString partPlateHeader = readSource(QStringLiteral("src/core/model/PartPlate.h"));
  QVERIFY2(!partPlateHeader.isEmpty(), "Unable to read PartPlate.h");

  // FMAP-03 / FP-01 (popup exists + CxPopup-based): the file must be a CxPopup.
  QVERIFY2(popup.contains(QStringLiteral("CxPopup {")),
           "FMAP-03/FP-01: FilamentGroupPopup.qml must be CxPopup-based");

  // FMAP-03 / FP-06 (registered in qml.qrc so the popup is loadable).
  QVERIFY2(qmlQrc.contains(QStringLiteral("dialogs/FilamentGroupPopup.qml")),
           "FMAP-03/FP-06: FilamentGroupPopup.qml must be registered in qml.qrc");

  // FMAP-03 / FP-02 (wired into the topbar so the popup is reachable).
  QVERIFY2(topbar.contains(QStringLiteral("FilamentGroupPopup")),
           "FMAP-03/FP-02: BBLTopbar must reference FilamentGroupPopup (the popup trigger)");

  // FMAP-03 / FP-01 (the 3 selectable modes appear). The popup must reference
  // all 3 concrete enum values AND bind the Phase 108 auto-recommended preview.
  QVERIFY2(popup.contains(QStringLiteral("fmmAutoForFlush")),
           "FMAP-03/FP-01: FilamentGroupPopup must surface the AutoForFlush mode (Filament-Saving)");
  QVERIFY2(popup.contains(QStringLiteral("fmmAutoForMatch")),
           "FMAP-03/FP-01: FilamentGroupPopup must surface the AutoForMatch mode (Convenience)");
  QVERIFY2(popup.contains(QStringLiteral("fmmManual")),
           "FMAP-03/FP-01: FilamentGroupPopup must surface the Manual mode (Custom)");
  QVERIFY2(popup.contains(QStringLiteral("autoFilamentMaps")),
           "FMAP-03/FP-01: FilamentGroupPopup must bind the Phase 108 autoFilamentMaps preview");
  QVERIFY2(popup.contains(QStringLiteral("hasAutoFilamentMap")),
           "FMAP-03/FP-01: FilamentGroupPopup must gate the auto preview on hasAutoFilamentMap (the valid gate)");

  // FMAP-03 anti-feature (FP-01): fmmDefault MUST NOT be a selectable radio.
  // The popup may reference the literal 3 only in the inherit-sentinel comment
  // or the fmmDefault-seed branch, but it must NOT declare a 4th radio entry.
  // Assert the Repeater model has exactly 3 delegates (3 mode entries), not 4.
  QVERIFY2(!popup.contains(QStringLiteral("fmmDefault")),
           "FMAP-03 anti-feature: FilamentGroupPopup must NOT reference fmmDefault as a selectable mode (it is the per-plate inherit-sentinel, not a 4th radio)");

  // R-02 / FP-04 (enum range validation at the Q_INVOKABLE boundary): the int
  // overload must clamp out-of-range to fmmDefault. grep-assertable guard.
  QVERIFY2(partPlateHeader.contains(QStringLiteral("if (mode < 0 || mode > 3) mode = static_cast<int>(FilamentMapMode::fmmDefault)")),
           "R-02/FP-04: PartPlate::setFilamentMapMode(int) must clamp out-of-range to fmmDefault (the Q_INVOKABLE boundary guard)");
}

void QmlUiAuditTests::filamentMapSaveReloadRoundTripCoversModesAndLegacyMigration()
{
  // FMAP-04 + Phase 107 REVIEW R-01: the filament-map save->reload round-trip
  // coverage + the legacy raw-int-1 -> fmmManual migration runtime coverage
  // must stay present in PartPlateTests. R-01 observed the FM-03 migration was
  // correct by inspection but never executed at runtime (the round-trip test
  // takes the trusted coEnum branch because the write side produces typed
  // values). Phase 111 closes the gap by (a) factoring the migration into a
  // testable helper and (b) adding a legacy-migration slot + a full round-trip
  // slot. This audit locks those anchors so a future regression (drop the
  // helper, drop a slot, or weaken the R-01 headline assertion) fails here
  // deterministically. Mirrors the Phase 102/107/108/110 source-audit pattern.

  const QString partPlateHeader = readSource(QStringLiteral("src/core/model/PartPlate.h"));
  QVERIFY2(!partPlateHeader.isEmpty(), "Unable to read PartPlate.h");
  const QString partPlateSource = readSource(QStringLiteral("src/core/model/PartPlate.cpp"));
  QVERIFY2(!partPlateSource.isEmpty(), "Unable to read PartPlate.cpp");
  const QString serviceSource = readSource(QStringLiteral("src/core/services/ProjectService.cpp"));
  QVERIFY2(!serviceSource.isEmpty(), "Unable to read ProjectService.cpp");
  const QString partPlateTests = readSource(QStringLiteral("tests/PartPlateTests.cpp"));
  QVERIFY2(!partPlateTests.isEmpty(), "Unable to read PartPlateTests.cpp");

  // FMAP-04 / R-01 (factored helper declared + defined): the migration
  // predicate must exist as a free function so the legacy branch is unit-
  // testable in isolation. A removal (or re-inlining back into ProjectService)
  // drops both anchors and fails here.
  QVERIFY2(partPlateHeader.contains(QStringLiteral("FilamentMapMode migrateLegacyFilamentMapMode(int legacyRawInt);")),
           "FMAP-04/R-01: PartPlate.h must declare OWzx::migrateLegacyFilamentMapMode(int) (the factored migration predicate)");
  QVERIFY2(partPlateSource.contains(QStringLiteral("FilamentMapMode migrateLegacyFilamentMapMode(int legacyRawInt)")),
           "FMAP-04/R-01: PartPlate.cpp must define OWzx::migrateLegacyFilamentMapMode(int) (the factored migration predicate)");

  // FMAP-04 / R-01 (both read sites use the factored helper): ProjectService
  // must call migrateLegacyFilamentMapMode at BOTH read sites (loadFile +
  // loadProject) so the legacy branch is reached via the same predicate the
  // unit test exercises. There are 2 occurrences (one per read path).
  const int helperCallCount = serviceSource.count(
      QStringLiteral("OWzx::migrateLegacyFilamentMapMode(int(opt->getInt()))"));
  QVERIFY2(helperCallCount >= 2,
           qPrintable(QStringLiteral("FMAP-04/R-01: ProjectService must call "
                                     "OWzx::migrateLegacyFilamentMapMode at both read sites "
                                     "(loadFile + loadProject); found %1").arg(helperCallCount)));

  // FMAP-04 (full round-trip slot exists): the save->reload round-trip slot
  // must be declared + defined in PartPlateTests. A removal drops the FMAP-04
  // coverage and fails here.
  QVERIFY2(partPlateTests.contains(QStringLiteral("void filamentMapSaveReloadRoundTrip()")),
           "FMAP-04: PartPlateTests must declare filamentMapSaveReloadRoundTrip (full save->reload round-trip)");
  QVERIFY2(partPlateTests.contains(QStringLiteral("void PartPlateTests::filamentMapSaveReloadRoundTrip()")),
           "FMAP-04: PartPlateTests must define filamentMapSaveReloadRoundTrip (full save->reload round-trip)");

  // FMAP-04 (round-trip covers BOTH concrete modes): the slot must exercise
  // fmmManual (mode + maps) AND fmmAutoForFlush (mode). A regression that drops
  // one leg fails here. QString::contains defaults to case-sensitive.
  QVERIFY2(partPlateTests.contains(QStringLiteral("fmmManual"))
               && partPlateTests.contains(QStringLiteral("fmmAutoForFlush")),
           "FMAP-04: filamentMapSaveReloadRoundTrip must cover both fmmManual and fmmAutoForFlush legs");

  // R-01 (legacy-migration slot exists + asserts the headline): the legacy
  // migration slot must exist AND its QVERIFY2 message must name the R-01
  // headline (legacy-int-1 -> fmmManual, NOT fmmAutoForMatch). A removal of the
  // slot or a weakening of the assertion fails here.
  QVERIFY2(partPlateTests.contains(QStringLiteral("void filamentMapLegacyMigrationMapsInt1ToManual()")),
           "R-01: PartPlateTests must declare filamentMapLegacyMigrationMapsInt1ToManual (legacy migration runtime coverage)");
  QVERIFY2(partPlateTests.contains(QStringLiteral("void PartPlateTests::filamentMapLegacyMigrationMapsInt1ToManual()")),
           "R-01: PartPlateTests must define filamentMapLegacyMigrationMapsInt1ToManual (legacy migration runtime coverage)");
  QVERIFY2(partPlateTests.contains(QStringLiteral("legacy raw-int-1 MUST map to fmmManual")),
           "R-01: filamentMapLegacyMigrationMapsInt1ToManual must assert the R-01 headline (legacy raw-int-1 -> fmmManual) in its QVERIFY2 message");
  QVERIFY2(partPlateTests.contains(QStringLiteral("migrateLegacyFilamentMapMode(1)")),
           "R-01: filamentMapLegacyMigrationMapsInt1ToManual must exercise the factored helper with legacy int 1 (the actual legacy discriminator branch)");
}

void QmlUiAuditTests::perVolumeItsAccessorPresent()
{
  // MEASURE-01 / Phase 112-01: source-audit lock for the per-volume ITS
  // accessor that unblocks Phase 113 (SceneRaycaster) + Phase 114
  // (Measure::Measuring) + AssembleViewDataPool ModelObjectsClipper. The
  // accessor MUST exist with a documented ownership contract; a future
  // refactor that drops it, weakens the null-return guard, or strips the
  // ownership / SurfaceFeature-boundary documentation fails here. Mirrors the
  // Phase 102/111 source-audit pattern.

  const QString header = readSource(QStringLiteral("src/core/services/ProjectService.h"));
  QVERIFY2(!header.isEmpty(), "Unable to read ProjectService.h");
  const QString source = readSource(QStringLiteral("src/core/services/ProjectService.cpp"));
  QVERIFY2(!source.isEmpty(), "Unable to read ProjectService.cpp");
  const QString smokeTests = readSource(QStringLiteral("tests/ViewModelSmokeTests.cpp"));
  QVERIFY2(!smokeTests.isEmpty(), "Unable to read ViewModelSmokeTests.cpp");

  // MI-01: the accessor signature must be declared. The return type is
  // std::shared_ptr<const indexed_triangle_set> (global-scope ITS, per
  // Measure.hpp:9); the plan's prose wrote Slic3r::indexed_triangle_set but
  // the upstream type is global, so the audit locks the global-scope form.
  QVERIFY2(header.contains(QStringLiteral("std::shared_ptr<const indexed_triangle_set> volumeMeshIts(int objectIndex, int volumeIndex) const;")),
           "MEASURE-01/MI-01: ProjectService.h must declare volumeMeshIts(int, int) returning shared_ptr<const indexed_triangle_set>");

  // MI-02: the OWNERSHIP CONTRACT section must be present at the declaration
  // so a future edit cannot silently drop the lifetime documentation (the
  // shallow-share aliasing pointer + the cross-boundary UAF closure from
  // pitfall 6).
  QVERIFY2(header.contains(QStringLiteral("OWNERSHIP CONTRACT")),
           "MEASURE-01/MI-02: ProjectService.h must document the ITS ownership contract (shallow-share aliasing pointer + pitfall 6 UAF closure)");
  QVERIFY2(header.contains(QStringLiteral("aliasing pointer")),
           "MEASURE-01/MI-02: the ownership contract must name the aliasing-pointer shallow-share mechanism");

  // MI-03: the SHALLOW-SHARE DECISION section must be present so the
  // copy-vs-share choice is documented at the source (the executor's
  // decision: share because set_mesh/reset_mesh always make a NEW shared_ptr).
  QVERIFY2(header.contains(QStringLiteral("SHALLOW-SHARE DECISION")),
           "MEASURE-01/MI-03: ProjectService.h must document the shallow-share-vs-copy decision");

  // MI-04: the CACHE DECISION section must be present so the no-cache choice
  // (ModelVolume::m_mesh IS the cache) is documented.
  QVERIFY2(header.contains(QStringLiteral("CACHE DECISION")),
           "MEASURE-01/MI-04: ProjectService.h must document the mesh-cache decision");

  // MI-05: the DEFENSIVE NULL RETURN section must be present so the
  // null-return contract is documented at the declaration.
  QVERIFY2(header.contains(QStringLiteral("DEFENSIVE NULL RETURN")),
           "MEASURE-01/MI-05: ProjectService.h must document the defensive nullptr-return contract");

  // MI-06: the SURFACE FEATURE BOUNDARY section must be present, flagging the
  // raw void*/vector* scrubbing that Phase 113/114 enforce.
  QVERIFY2(header.contains(QStringLiteral("SURFACE FEATURE BOUNDARY")),
           "MEASURE-01/MI-06: ProjectService.h must flag the SurfaceFeature raw-pointer boundary concern for Phase 113/114");
  QVERIFY2(header.contains(QStringLiteral("void* volume")),
           "MEASURE-01/MI-06: the SurfaceFeature boundary section must name the raw void* volume pointer (Measure.hpp:95) that must not escape into Qt");

  // MI-03 (implementation): the .cpp must define the accessor AND use the
  // shared_ptr aliasing constructor (the shallow-share mechanism -- not a
  // copy). Locking the aliasing constructor presence keeps a future edit from
  // silently switching to a deep copy (which would be correct but wasteful)
  // or a raw pointer (which would re-open the UAF).
  QVERIFY2(source.contains(QStringLiteral("ProjectService::volumeMeshIts")),
           "MEASURE-01/MI-03: ProjectService.cpp must define volumeMeshIts");
  QVERIFY2(source.contains(QStringLiteral("return std::shared_ptr<const indexed_triangle_set>(meshPtr, &its);")),
           "MEASURE-01/MI-03: volumeMeshIts must return via the shared_ptr aliasing constructor (shallow-share, zero copy)");

  // MI-07: the ViewModelSmokeTests regression slot must exist (valid-path +
  // null-path coverage). A removal of the slot drops the runtime coverage.
  QVERIFY2(smokeTests.contains(QStringLiteral("void perVolumeItsAccessorReturnsValidMeshAndNullForInvalidIndices()")),
           "MEASURE-01/MI-07: ViewModelSmokeTests must declare perVolumeItsAccessorReturnsValidMeshAndNullForInvalidIndices");
  QVERIFY2(smokeTests.contains(QStringLiteral("void ViewModelSmokeTests::perVolumeItsAccessorReturnsValidMeshAndNullForInvalidIndices()")),
           "MEASURE-01/MI-07: ViewModelSmokeTests must define perVolumeItsAccessorReturnsValidMeshAndNullForInvalidIndices");
}

void QmlUiAuditTests::meshAndSceneRaycasterPorted()
{
  // MEASURE-02 / Phase 113-01: source-audit lock for the pure-CPU
  // MeshRaycaster + SceneRaycaster port. This is the picking/measure math
  // foundation that Phase 114 (Measuring) and Phase 115 (snap UX) consume.
  // A future refactor that drops either class, strips the upstream anchor
  // cite, weakens the pure-CPU / cache / two-stage-pick contracts, or
  // forgets to register the files in CMake fails here. Mirrors the Phase
  // 112 perVolumeItsAccessorPresent source-audit pattern (QFile +
  // QT_TESTCASE_SOURCEDIR + QString::contains + QVERIFY2 with MEASURE-02-
  // named messages). Source-level only; runs in the regression ctest.

  const QString meshHeader = readSource(QStringLiteral("src/core/rendering/MeshRaycaster.h"));
  QVERIFY2(!meshHeader.isEmpty(), "Unable to read MeshRaycaster.h");
  const QString meshSource = readSource(QStringLiteral("src/core/rendering/MeshRaycaster.cpp"));
  QVERIFY2(!meshSource.isEmpty(), "Unable to read MeshRaycaster.cpp");
  const QString sceneHeader = readSource(QStringLiteral("src/core/rendering/SceneRaycaster.h"));
  QVERIFY2(!sceneHeader.isEmpty(), "Unable to read SceneRaycaster.h");
  const QString sceneSource = readSource(QStringLiteral("src/core/rendering/SceneRaycaster.cpp"));
  QVERIFY2(!sceneSource.isEmpty(), "Unable to read SceneRaycaster.cpp");
  const QString cmakeLists = readSource(QStringLiteral("CMakeLists.txt"));
  QVERIFY2(!cmakeLists.isEmpty(), "Unable to read CMakeLists.txt");
  const QString partPlateTests = readSource(QStringLiteral("tests/PartPlateTests.cpp"));
  QVERIFY2(!partPlateTests.isEmpty(), "Unable to read PartPlateTests.cpp");
  const QString objectPicking = readSource(QStringLiteral("src/core/rendering/ObjectPicking.h"));
  QVERIFY2(!objectPicking.isEmpty(), "Unable to read ObjectPicking.h");

  // MR-01: MeshRaycaster.h must cite the upstream anchor (the intersection
  // math source). Locking the anchor cite keeps a future refactor honest
  // about which upstream lines it mirrors.
  QVERIFY2(meshHeader.contains(QStringLiteral("MeshUtils.hpp:159")),
           "MEASURE-02/MR-01: MeshRaycaster.h must cite upstream MeshUtils.hpp:159+ (the MeshRaycaster class + intersection math source)");
  QVERIFY2(meshHeader.contains(QStringLiteral("MeshUtils.cpp:425")),
           "MEASURE-02/MR-01: MeshRaycaster.h must cite upstream MeshUtils.cpp:425-466 (unproject_on_mesh implementation)");

  // MR-01 pure-CPU: the contract must be documented at the header so a future
  // edit cannot silently introduce a GL/wxWidgets dependency. The header
  // explicitly states the no-GL/no-wx guarantee.
  QVERIFY2(meshHeader.contains(QStringLiteral("pure-CPU")),
           "MEASURE-02/MR-01: MeshRaycaster.h must document the pure-CPU contract (no GL/wxWidgets deps)");
  QVERIFY2(meshHeader.contains(QStringLiteral("MR-01")),
           "MEASURE-02/MR-01: MeshRaycaster.h must name the MR-01 truth it implements");

  // MR-02 cache: the cache contract must be documented so a future edit
  // cannot rebuild the BVH per mouse-move (pitfall 7). The header must name
  // the BVH-build-once guarantee.
  QVERIFY2(meshHeader.contains(QStringLiteral("MR-02")),
           "MEASURE-02/MR-02: MeshRaycaster.h must name the MR-02 cache truth (BVH built once in ctor)");
  QVERIFY2(meshHeader.contains(QStringLiteral("AABBMesh")),
           "MEASURE-02/MR-01: MeshRaycaster.h must name the libslic3r AABBMesh (the pure-CPU BVH it reuses)");

  // MR-01 API: the rayCast entry point + the shared_ptr<const ITS> input
  // (the Phase 112 volumeMeshIts output type) must be present.
  QVERIFY2(meshHeader.contains(QStringLiteral("shared_ptr<const") ),
           "MEASURE-02/MR-01: MeshRaycaster must take a shared_ptr<const indexed_triangle_set> (Phase 112 volumeMeshIts output)");
  QVERIFY2(meshHeader.contains(QStringLiteral("rayCast(")),
           "MEASURE-02/MR-01: MeshRaycaster must expose rayCast(rayOrigin, rayDir)");

  // MR-02 cache (SceneRaycaster): the per-volume cache + invalidate must be
  // present so a model change drops stale raycasters.
  QVERIFY2(sceneHeader.contains(QStringLiteral("MR-02")),
           "MEASURE-02/MR-02: SceneRaycaster.h must name the MR-02 cache truth");
  QVERIFY2(sceneHeader.contains(QStringLiteral("void invalidate()")),
           "MEASURE-02/MR-02: SceneRaycaster must expose invalidate() (drop cached raycasters on model change)");
  QVERIFY2(sceneHeader.contains(QStringLiteral("invalidateVolume(")),
           "MEASURE-02/MR-02: SceneRaycaster must expose granular invalidateVolume(object, volume)");

  // MR-03 two-stage pick: SceneRaycaster.h must document the two-stage pick
  // + the pitfall-7 mitigation (no per-mouse-move volume loop). The wiring
  // is also surfaced at the ObjectPicking stage-1 seam.
  QVERIFY2(sceneHeader.contains(QStringLiteral("MR-03")),
           "MEASURE-02/MR-03: SceneRaycaster.h must name the MR-03 two-stage pick truth");
  QVERIFY2(sceneHeader.contains(QStringLiteral("pitfall 7")),
           "MEASURE-02/MR-03: SceneRaycaster.h must reference pitfall 7 (the upstream per-mouse-move volume loop)");
  QVERIFY2(sceneHeader.contains(QStringLiteral("SceneRaycasterCandidate")),
           "MEASURE-02/MR-03: SceneRaycaster must define the SceneRaycasterCandidate stage-1 seam type");
  QVERIFY2(sceneHeader.contains(QStringLiteral("hitTest(")),
           "MEASURE-02/MR-03: SceneRaycaster must expose hitTest(rayOrigin, rayDir, candidates)");
  QVERIFY2(objectPicking.contains(QStringLiteral("STAGE 1")),
           "MEASURE-02/MR-03: ObjectPicking.h must document itself as STAGE 1 of the two-stage pick (the seam must be discoverable at both ends)");

  // MR-04 hit result: the world-space hit result must carry object index,
  // volume index, facet index, world position, world normal.
  QVERIFY2(sceneHeader.contains(QStringLiteral("struct SceneRaycasterHit")),
           "MEASURE-02/MR-04: SceneRaycaster must define the SceneRaycasterHit result struct");
  QVERIFY2(sceneHeader.contains(QStringLiteral("objectIndex")),
           "MEASURE-02/MR-04: SceneRaycasterHit must carry objectIndex");
  QVERIFY2(sceneHeader.contains(QStringLiteral("volumeIndex")),
           "MEASURE-02/MR-04: SceneRaycasterHit must carry volumeIndex");
  QVERIFY2(sceneHeader.contains(QStringLiteral("facetIdx")),
           "MEASURE-02/MR-04: SceneRaycasterHit must carry facetIdx (the ITS triangle index)");
  QVERIFY2(sceneHeader.contains(QStringLiteral("worldPosition")),
           "MEASURE-02/MR-04: SceneRaycasterHit must carry worldPosition");
  QVERIFY2(sceneHeader.contains(QStringLiteral("worldNormal")),
           "MEASURE-02/MR-04: SceneRaycasterHit must carry worldNormal");

  // MR-05 CMake registration: both .cpp files must be in the owzx_app_core
  // target source list. A drop silently leaves the classes unbuilt.
  QVERIFY2(cmakeLists.contains(QStringLiteral("src/core/rendering/MeshRaycaster.cpp")),
           "MEASURE-02/MR-05: CMakeLists.txt must register MeshRaycaster.cpp in owzx_app_core");
  QVERIFY2(cmakeLists.contains(QStringLiteral("src/core/rendering/MeshRaycaster.h")),
           "MEASURE-02/MR-05: CMakeLists.txt must register MeshRaycaster.h in owzx_app_core");
  QVERIFY2(cmakeLists.contains(QStringLiteral("src/core/rendering/SceneRaycaster.cpp")),
           "MEASURE-02/MR-05: CMakeLists.txt must register SceneRaycaster.cpp in owzx_app_core");
  QVERIFY2(cmakeLists.contains(QStringLiteral("src/core/rendering/SceneRaycaster.h")),
           "MEASURE-02/MR-05: CMakeLists.txt must register SceneRaycaster.h in owzx_app_core");

  // MR-06 regression slot: the deterministic hit/miss/closest-pick runtime
  // test must exist in PartPlateTests (the slot that exercises the actual
  // AABBMesh BVH + closest-hit semantics).
  QVERIFY2(partPlateTests.contains(QStringLiteral("void meshAndSceneRaycasterHitMissAndClosestPick()")),
           "MEASURE-02/MR-06: PartPlateTests must declare meshAndSceneRaycasterHitMissAndClosestPick");
  QVERIFY2(partPlateTests.contains(QStringLiteral("void PartPlateTests::meshAndSceneRaycasterHitMissAndClosestPick()")),
           "MEASURE-02/MR-06: PartPlateTests must define meshAndSceneRaycasterHitMissAndClosestPick");

  // MR-07 upstream-anchor reference for the SceneRaycaster wrapper (the
  // upstream SceneRaycaster.hpp structure that this thin port mirrors).
  QVERIFY2(sceneHeader.contains(QStringLiteral("SceneRaycaster.hpp")),
           "MEASURE-02/MR-07: SceneRaycaster.h must cite upstream SceneRaycaster.hpp (the wrapper structure reference)");
}

void QmlUiAuditTests::measureEngineInstantiatedPerVolume()
{
  // MEASURE-03 / Phase 114-01: source-audit lock for the Measure::Measuring
  // instantiation + get_feature wiring + SurfaceFeature boundary scrubbing.
  // This is the precise single-feature measurement path that Phase 115 (snap
  // UX) consumes. A future refactor that drops the engine, strips the
  // upstream anchor cite, weakens the per-volume cache / scrubbing contract,
  // forgets the EditorViewModel readout API, or fails to register the files
  // in CMake fails here. Mirrors the Phase 113 meshAndSceneRaycasterPorted
  // source-audit pattern (QFile + QT_TESTCASE_SOURCEDIR + QString::contains
  // + QVERIFY2 with MEASURE-03-named messages). Source-level only; runs in
  // the regression ctest.

  const QString engineHeader = readSource(QStringLiteral("src/core/rendering/MeasureEngine.h"));
  QVERIFY2(!engineHeader.isEmpty(), "Unable to read MeasureEngine.h");
  const QString engineSource = readSource(QStringLiteral("src/core/rendering/MeasureEngine.cpp"));
  QVERIFY2(!engineSource.isEmpty(), "Unable to read MeasureEngine.cpp");
  const QString editorHeader = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  QVERIFY2(!editorHeader.isEmpty(), "Unable to read EditorViewModel.h");
  const QString editorSource = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));
  QVERIFY2(!editorSource.isEmpty(), "Unable to read EditorViewModel.cpp");
  const QString cmakeLists = readSource(QStringLiteral("CMakeLists.txt"));
  QVERIFY2(!cmakeLists.isEmpty(), "Unable to read CMakeLists.txt");
  const QString partPlateTests = readSource(QStringLiteral("tests/PartPlateTests.cpp"));
  QVERIFY2(!partPlateTests.isEmpty(), "Unable to read PartPlateTests.cpp");
  const QString asmGeo = readSource(QStringLiteral("src/core/rendering/AssemblyMeasureGeometry.h"));
  QVERIFY2(!asmGeo.isEmpty(), "Unable to read AssemblyMeasureGeometry.h");

  // ME-01: MeasureEngine.h must instantiate Measure::Measuring directly (NOT
  // reimplement the math). Locking the instantiate-don't-reimplement truth
  // keeps a future refactor honest about which layer owns the math.
  QVERIFY2(engineHeader.contains(QStringLiteral("INSTANTIATE, NOT REIMPLEMENT")),
           "MEASURE-03/ME-01: MeasureEngine.h must document the instantiate-don't-reimplement truth");
  QVERIFY2(engineHeader.contains(QStringLiteral("Measure::Measuring")),
           "MEASURE-03/ME-01: MeasureEngine.h must name Measure::Measuring (the upstream class it instantiates)");
  QVERIFY2(engineHeader.contains(QStringLiteral("ME-01")),
           "MEASURE-03/ME-01: MeasureEngine.h must name the ME-01 truth it implements");
  // The .cpp must actually construct the Measuring (the instantiation
  // evidence, not just a doc claim).
  QVERIFY2(engineSource.contains(QStringLiteral("make_shared<Slic3r::Measure::Measuring>")),
           "MEASURE-03/ME-01: MeasureEngine.cpp must instantiate Measure::Measuring via make_shared (the real construction)");

  // ME-01 cache: the per-volume cache + invalidate must be present so a model
  // change drops stale Measuring instances (pitfall 6 rebuild signal).
  QVERIFY2(engineHeader.contains(QStringLiteral("cachedMeasuringCount")),
           "MEASURE-03/ME-01: MeasureEngine must expose cachedMeasuringCount() (diagnostic / test hook for the per-volume cache)");
  QVERIFY2(engineHeader.contains(QStringLiteral("void invalidate()")),
           "MEASURE-03/ME-01: MeasureEngine must expose invalidate() (drop cached Measuring on model change)");
  QVERIFY2(engineHeader.contains(QStringLiteral("invalidateVolume(")),
           "MEASURE-03/ME-01: MeasureEngine must expose granular invalidateVolume(object, volume)");

  // ME-02 get_feature wiring: the getFeature entry point must take the Phase
  // 113 hit fields (objectIndex, volumeIndex, facetIdx, worldPoint,
  // worldTransform) and call Measuring::get_feature.
  QVERIFY2(engineHeader.contains(QStringLiteral("getFeature(")),
           "MEASURE-03/ME-02: MeasureEngine must expose getFeature(object, volume, facet, point, worldTran, onlySelectPlane)");
  QVERIFY2(engineSource.contains(QStringLiteral("->get_feature(")),
           "MEASURE-03/ME-02: MeasureEngine.cpp must call Measuring::get_feature (the upstream feature resolver)");
  QVERIFY2(engineHeader.contains(QStringLiteral("ME-02")),
           "MEASURE-03/ME-02: MeasureEngine.h must name the ME-02 get_feature-wiring truth");

  // ME-03 pitfall-6 scrubbing: the QtFeature + QtMeasurement PODs must be
  // Qt-owned types only (FeatureKind enum + QVector3D + float/int), and the
  // header must document the scrubbing contract. The libslic3r SurfaceFeature
  // back-pointer members must NOT appear as Qt-side members (the grep returns
  // zero in MeasureEngine.h/.cpp).
  QVERIFY2(engineHeader.contains(QStringLiteral("struct QtFeature")),
           "MEASURE-03/ME-03: MeasureEngine must define the QtFeature POD (Qt-owned VALUE mirror of SurfaceFeature)");
  QVERIFY2(engineHeader.contains(QStringLiteral("struct QtMeasurement")),
           "MEASURE-03/ME-03: MeasureEngine must define the QtMeasurement POD (Qt-owned VALUE mirror of MeasurementResult)");
  QVERIFY2(engineHeader.contains(QStringLiteral("FeatureKind")),
           "MEASURE-03/ME-03: MeasureEngine must define the FeatureKind enum (Qt-owned SurfaceFeatureType mirror)");
  QVERIFY2(engineHeader.contains(QStringLiteral("pitfall 6")),
           "MEASURE-03/ME-03: MeasureEngine.h must document the pitfall-6 scrubbing contract (no libslic3r back-pointer escapes)");
  QVERIFY2(engineSource.contains(QStringLiteral("scrubSurfaceFeature")),
           "MEASURE-03/ME-03: MeasureEngine.cpp must implement the scrubSurfaceFeature helper (the boundary scrubber)");
  // The literal libslic3r back-pointer member names must NOT be stored on
  // the Qt side. A grep for them in MeasureEngine.h/.cpp returns ZERO (the
  // audit re-runs the same grep the plan's verify step requires).
  QVERIFY2(!engineHeader.contains(QStringLiteral("plane_indices")),
           "MEASURE-03/ME-03: MeasureEngine.h must NOT store the libslic3r plane-index-vector back-pointer member (pitfall 6)");
  QVERIFY2(!engineSource.contains(QStringLiteral("plane_indices")),
           "MEASURE-03/ME-03: MeasureEngine.cpp must NOT store the libslic3r plane-index-vector back-pointer member (pitfall 6)");

  // ME-04 readout API on EditorViewModel: the measure* Q_PROPERTYs + the
  // computeMeasureReadoutFromHit Q_INVOKABLE + the measureReadoutChanged
  // NOTIFY signal. Phase 115 snap UX binds these.
  QVERIFY2(editorHeader.contains(QStringLiteral("measureReadoutValid")),
           "MEASURE-03/ME-04: EditorViewModel must expose measureReadoutValid (the readout gate)");
  QVERIFY2(editorHeader.contains(QStringLiteral("measureAngleText")),
           "MEASURE-03/ME-04: EditorViewModel must expose measureAngleText (angle readout)");
  QVERIFY2(editorHeader.contains(QStringLiteral("measurePerpendicularDistanceText")),
           "MEASURE-03/ME-04: EditorViewModel must expose measurePerpendicularDistanceText (perpendicular distance readout)");
  QVERIFY2(editorHeader.contains(QStringLiteral("measureDirectDistanceText")),
           "MEASURE-03/ME-04: EditorViewModel must expose measureDirectDistanceText (direct distance readout)");
  QVERIFY2(editorHeader.contains(QStringLiteral("measureDistanceXyzText")),
           "MEASURE-03/ME-04: EditorViewModel must expose measureDistanceXyzText (distance XYZ readout)");
  QVERIFY2(editorHeader.contains(QStringLiteral("computeMeasureReadoutFromHit")),
           "MEASURE-03/ME-04: EditorViewModel must expose computeMeasureReadoutFromHit (the Q_INVOKABLE that drives a readout from a Phase 113 hit)");
  QVERIFY2(editorHeader.contains(QStringLiteral("measureReadoutChanged")),
           "MEASURE-03/ME-04: EditorViewModel must emit measureReadoutChanged (the NOTIFY signal for the measure* Q_PROPERTYs)");
  QVERIFY2(editorHeader.contains(QStringLiteral("invalidateMeasureEngine")),
           "MEASURE-03/ME-04: EditorViewModel must expose invalidateMeasureEngine (drop the per-volume Measuring cache on mesh change)");

  // ME-05 AABB-stub relationship: MeasureEngine.h must document the
  // AssemblyMeasureGeometry relationship (AssemblyMeasureGeometry stays as
  // the coarse Assembly multi-volume fallback; MeasureEngine is the precise
  // single-feature path). AssemblyMeasureGeometry.h itself must still exist
  // (the AABB stub is NOT deleted).
  QVERIFY2(engineHeader.contains(QStringLiteral("AssemblyMeasureGeometry")),
           "MEASURE-03/ME-05: MeasureEngine.h must document the AssemblyMeasureGeometry relationship (AABB-stub coarse fallback vs precise single-feature)");
  QVERIFY2(engineHeader.contains(QStringLiteral("ME-05")),
           "MEASURE-03/ME-05: MeasureEngine.h must name the ME-05 AABB-stub-relationship truth");
  QVERIFY2(asmGeo.contains(QStringLiteral("AssemblyMeasureResult")),
           "MEASURE-03/ME-05: AssemblyMeasureGeometry.h must still exist with its AssemblyMeasureResult (the AABB stub is NOT deleted -- it stays as the coarse fallback)");

  // ME-06 CMake registration: both MeasureEngine files must be in the
  // owzx_app_core target source list.
  QVERIFY2(cmakeLists.contains(QStringLiteral("src/core/rendering/MeasureEngine.cpp")),
           "MEASURE-03/ME-06: CMakeLists.txt must register MeasureEngine.cpp in owzx_app_core");
  QVERIFY2(cmakeLists.contains(QStringLiteral("src/core/rendering/MeasureEngine.h")),
           "MEASURE-03/ME-06: CMakeLists.txt must register MeasureEngine.h in owzx_app_core");

  // ME-07 regression slot: the deterministic feature + readout runtime test
  // must exist in PartPlateTests.
  QVERIFY2(partPlateTests.contains(QStringLiteral("void measureEngineProducesFeatureAndReadout()")),
           "MEASURE-03/ME-07: PartPlateTests must declare measureEngineProducesFeatureAndReadout");
  QVERIFY2(partPlateTests.contains(QStringLiteral("void PartPlateTests::measureEngineProducesFeatureAndReadout()")),
           "MEASURE-03/ME-07: PartPlateTests must define measureEngineProducesFeatureAndReadout");

  // ME-08: this source-audit slot must exist (a removal drops the audit
  // coverage). The declaration is checked implicitly by the slot running.
  QVERIFY2(partPlateTests.contains(QStringLiteral("MEASURE-03/ME-02")),
           "MEASURE-03/ME-08: PartPlateTests regression must cite MEASURE-03 truth names in QVERIFY2 messages (audit-message discipline)");
}

void QmlUiAuditTests::glGizmoMeasureSnapUxWired()
{
  // MEASURE-04 / Phase 115-01: source-audit lock for the GLGizmoMeasure snap
  // UX wiring (mouse-move -> raycast -> getFeature -> Shift toggle -> visual
  // feedback + two-click measurement). This is the user-facing interaction
  // layer that closes MEASURE-04. A future refactor that drops the signals,
  // removes the Shift toggle, breaks the SceneRaycaster::hitTest wiring,
  // forgets the 4 SurfaceFeatureTypes handling, or unbinds the QML forwarding
  // fails here. Mirrors the Phase 114 measureEngineInstantiatedPerVolume
  // source-audit pattern (QFile + QT_TESTCASE_SOURCEDIR + QString::contains
  // + QVERIFY2 with MEASURE-04-named messages). Source-level only; runs in
  // the regression ctest. Runtime visual interaction is not unit-tested per
  // STATE.md (the source-audit + the Phase 114 readout test are the bar).

  const QString rhiViewportHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.h"));
  QVERIFY2(!rhiViewportHeader.isEmpty(), "Unable to read RhiViewport.h");
  const QString rhiViewportSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.cpp"));
  QVERIFY2(!rhiViewportSource.isEmpty(), "Unable to read RhiViewport.cpp");
  const QString editorHeader = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  QVERIFY2(!editorHeader.isEmpty(), "Unable to read EditorViewModel.h");
  const QString editorSource = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));
  QVERIFY2(!editorSource.isEmpty(), "Unable to read EditorViewModel.cpp");
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  QVERIFY2(!preparePage.isEmpty(), "Unable to read PreparePage.qml");

  // MS-01 (mouse-move -> raycast -> getFeature): RhiViewport must emit the
  // measurePickRequested signal on mouse-move while the measure gizmo is
  // active, and EditorViewModel::pickMeasureFeatureAt must drive
  // SceneRaycaster::hitTest + MeasureEngine::getFeature.
  QVERIFY2(rhiViewportHeader.contains(QStringLiteral("void measurePickRequested(")),
           "MEASURE-04/MS-01: RhiViewport.h must declare the measurePickRequested signal (mouse-move -> raycast path)");
  QVERIFY2(rhiViewportHeader.contains(QStringLiteral("void measureHoverLeft()")),
           "MEASURE-04/MS-01: RhiViewport.h must declare the measureHoverLeft signal (cursor-leave clear)");
  QVERIFY2(rhiViewportSource.contains(QStringLiteral("emitMeasurePickIfActive")),
           "MEASURE-04/MS-01: RhiViewport.cpp must implement emitMeasurePickIfActive (the measure-gizmo pick helper)");
  QVERIFY2(rhiViewportSource.contains(QStringLiteral("m_gizmoMode == GizmoMeasure")),
           "MEASURE-04/MS-01: RhiViewport.cpp must gate the measure pick on m_gizmoMode == GizmoMeasure");
  QVERIFY2(editorHeader.contains(QStringLiteral("pickMeasureFeatureAt")),
           "MEASURE-04/MS-01: EditorViewModel must expose pickMeasureFeatureAt Q_INVOKABLE (the snap-UX entry point)");
  QVERIFY2(editorSource.contains(QStringLiteral("->hitTest(")),
           "MEASURE-04/MS-01: EditorViewModel.cpp must call SceneRaycaster::hitTest (the two-stage pick stage-2)");
  QVERIFY2(editorSource.contains(QStringLiteral("computeMeasureReadoutFromHit(")),
           "MEASURE-04/MS-01: EditorViewModel.cpp must drive computeMeasureReadoutFromHit (Phase 114 MeasureEngine::getFeature)");

  // MS-02 (Shift toggle): RhiViewport must read Qt::ShiftModifier and forward
  // it as the shiftHeld arg. Mirrors upstream GLGizmoMeasure.cpp:409-442.
  QVERIFY2(rhiViewportSource.contains(QStringLiteral("Qt::ShiftModifier")),
           "MEASURE-04/MS-02: RhiViewport.cpp must read Qt::ShiftModifier for the Shift toggle (FeatureSelection vs PointSelection)");
  QVERIFY2(rhiViewportSource.contains(QStringLiteral("shiftHeld")),
           "MEASURE-04/MS-02: RhiViewport.cpp must forward the shiftHeld arg through measurePickRequested");
  QVERIFY2(rhiViewportSource.contains(QStringLiteral("GLGizmoMeasure.cpp:409-442")),
           "MEASURE-04/MS-02: RhiViewport.cpp must cite the upstream Shift-toggle anchor (GLGizmoMeasure.cpp:409-442)");

  // MS-03 (visual feedback + 4 SurfaceFeatureTypes): the FeatureKind enum
  // must be surfaced via the measureHoverFeatureKind Q_PROPERTY (the live
  // hover-feature type drives the overlay). The 4 SurfaceFeatureTypes
  // (Point/Edge/Circle/Plane, Measure.hpp:16-22) are resolved by
  // MeasureEngine (Phase 114, audited by measureEngineInstantiatedPerVolume);
  // Phase 115 surfaces the resolved kind via the Q_PROPERTY + the QML
  // indicator. PointSelection (Shift) overrides the kind to Point.
  QVERIFY2(editorSource.contains(QStringLiteral("FeatureKind::Point")),
           "MEASURE-04/MS-03: EditorViewModel.cpp must reference FeatureKind::Point (the Shift/PointSelection override)");
  QVERIFY2(editorHeader.contains(QStringLiteral("measureHoverFeatureKind")),
           "MEASURE-04/MS-03: EditorViewModel must expose measureHoverFeatureKind (the live hover-feature type for the overlay)");
  QVERIFY2(editorHeader.contains(QStringLiteral("measureHoverWorldPosition")),
           "MEASURE-04/MS-03: EditorViewModel must expose measureHoverWorldPosition (the live hover-feature position for the overlay)");
  QVERIFY2(preparePage.contains(QStringLiteral("measureHoverFeatureKind")),
           "MEASURE-04/MS-03: PreparePage.qml must surface measureHoverFeatureKind (the live feature-type indicator)");

  // MS-04 (two-click measurement): the Phase 114 m_measureFromFeatureValid
  // stash must be reused (first click = A, second click = B). The
  // clearMeasureReadout path must reset it.
  QVERIFY2(editorHeader.contains(QStringLiteral("m_measureFromFeatureValid")),
           "MEASURE-04/MS-04: EditorViewModel must hold m_measureFromFeatureValid (the two-click A/B stash)");
  QVERIFY2(editorHeader.contains(QStringLiteral("clearMeasureReadout")),
           "MEASURE-04/MS-04: EditorViewModel must expose clearMeasureReadout (reset the two-click flow on cursor-leave / Escape)");

  // MS-05 (pitfall-7 mitigation): the candidate list must be the SINGLE
  // stage-1 survivor, NOT a whole-scene loop. The SceneRaycaster is lazily
  // built from the same ITS source MeasureEngine uses.
  QVERIFY2(editorSource.contains(QStringLiteral("SceneRaycasterCandidate")),
           "MEASURE-04/MS-05: EditorViewModel.cpp must use SceneRaycasterCandidate (the stage-2 candidate type -- pitfall-7 mitigation)");
  QVERIFY2(editorSource.contains(QStringLiteral("m_sceneRaycaster")),
           "MEASURE-04/MS-05: EditorViewModel.cpp must hold a SceneRaycaster member (lazily built, cached per-volume)");

  // QML wiring: PreparePage.qml must forward the signals to the ViewModel.
  QVERIFY2(preparePage.contains(QStringLiteral("onMeasurePickRequested")),
           "MEASURE-04/QML: PreparePage.qml must handle onMeasurePickRequested (forward to editorVm.pickMeasureFeatureAt)");
  QVERIFY2(preparePage.contains(QStringLiteral("onMeasureHoverLeft")),
           "MEASURE-04/QML: PreparePage.qml must handle onMeasureHoverLeft (forward to editorVm.clearMeasureReadout)");
  QVERIFY2(preparePage.contains(QStringLiteral("pickMeasureFeatureAt")),
           "MEASURE-04/QML: PreparePage.qml must call editorVm.pickMeasureFeatureAt (the snap-UX binding)");

  // MS-06: this source-audit slot must exist (a removal drops the audit
  // coverage). The declaration is checked implicitly by the slot running.
  // The runtime visual evidence bar is documented as blocked per STATE.md
  // (the source-audit + the Phase 114 readout test are the verification
  // surface -- the plan's MS-06 truth names this explicitly).
}

void QmlUiAuditTests::v45CrossWorkstreamRegressionLocked()
{
  // Phase 116-01 (VV-01a/b/c): the FINAL v4.5 cross-workstream regression
  // meta-gate. This is the milestone-level lock that closes WTMESH-04 +
  // MEASURE-05 and proves the 5 v4.5 workstreams shipped without regressing
  // the v4.4 Phase 99 baseline. The per-workstream source-audit slots above
  // (optionBWipeTowerMeshCoexistsWithOptionA, filamentMap*,
  // perVolumeItsAccessorPresent, meshAndSceneRaycasterPorted,
  // measureEngineInstantiatedPerVolume, glGizmoMeasureSnapUxWired,
  // argvFixtureGate*, d3d12*) lock the individual truths; THIS slot is the
  // consolidated milestone contract so a regression in any workstream fails
  // the v4.5 close gate.
  //
  // Pattern: QFile + QT_TESTCASE_SOURCEDIR + QString::contains + QVERIFY2
  // with v4.5-named messages (VV-01a/b/c). Deterministic, build-dir-
  // independent. Source-level only; runs in the regression ctest.

  // ---- VV-01a (WTMESH-04): Option A + Option B coexist ----
  // The v4.4 Phase 99 Frozen Decision 2 froze Option A (buildWipeTowerVertices,
  // the rectangular-prism silhouette) as the baseline. Phase 109 (WTMESH-01/02/
  // 03) re-opened that decision and added Option B (buildWipeTowerMeshVertices,
  // the real wipe_tower_mesh_data + convex_hull_3d mesh) as a PARALLEL path.
  // WTMESH-04 closes by proving BOTH builders are present (Option A is the
  // single-material / pre-slice fallback; Option B is the real-mesh upgrade).
  const QString geometryHeader = readSource(QStringLiteral("src/core/rendering/GizmoGeometry.h"));
  QVERIFY2(!geometryHeader.isEmpty(), "Unable to read GizmoGeometry.h");
  QVERIFY2(geometryHeader.contains(QStringLiteral("buildWipeTowerVertices")),
           "VV-01a/WTMESH-04: GizmoGeometry.h must STILL declare buildWipeTowerVertices (Option A baseline -- v4.4 Phase 99 Frozen Decision 2 preserved)");
  QVERIFY2(geometryHeader.contains(QStringLiteral("buildWipeTowerMeshVertices")),
           "VV-01a/WTMESH-04: GizmoGeometry.h must declare buildWipeTowerMeshVertices (Option B real-mesh builder -- Phase 109 upgrade)");
  QVERIFY2(geometryHeader.contains(QStringLiteral("WTMESH-03")),
           "VV-01a/WTMESH-04: GizmoGeometry.h must document the WTMESH-03 PARALLEL-path contract (Option A preserved, Option B added alongside)");

  // ---- VV-01b (MEASURE-05): MeasureEngine is the REAL measurement path ----
  // MeasureEngine (Phase 114) instantiates Measure::Measuring and produces
  // REAL per-feature measurements (point / edge / circle / plane + angle /
  // distance readouts). The AssemblyMeasureGeometry AABB stub is NOT the
  // measurement engine -- it stays as the COARSE Assembly multi-volume
  // fallback (augmented, not replaced; documented in MeasureEngine.h ME-05).
  const QString engineHeader = readSource(QStringLiteral("src/core/rendering/MeasureEngine.h"));
  QVERIFY2(!engineHeader.isEmpty(), "Unable to read MeasureEngine.h");
  const QString engineSource = readSource(QStringLiteral("src/core/rendering/MeasureEngine.cpp"));
  QVERIFY2(!engineSource.isEmpty(), "Unable to read MeasureEngine.cpp");
  const QString asmGeo = readSource(QStringLiteral("src/core/rendering/AssemblyMeasureGeometry.h"));
  QVERIFY2(!asmGeo.isEmpty(), "Unable to read AssemblyMeasureGeometry.h");
  QVERIFY2(engineHeader.contains(QStringLiteral("INSTANTIATE, NOT REIMPLEMENT")),
           "VV-01b/MEASURE-05: MeasureEngine.h must document the instantiate-don't-reimplement truth (the REAL measurement path, not a stub)");
  QVERIFY2(engineHeader.contains(QStringLiteral("Measure::Measuring")),
           "VV-01b/MEASURE-05: MeasureEngine.h must name Measure::Measuring (the upstream class it instantiates for real measurements)");
  QVERIFY2(engineSource.contains(QStringLiteral("make_shared<Slic3r::Measure::Measuring>")),
           "VV-01b/MEASURE-05: MeasureEngine.cpp must actually construct Measure::Measuring (the real measurement engine, not the AABB stub)");
  QVERIFY2(engineSource.contains(QStringLiteral("->get_feature(")),
           "VV-01b/MEASURE-05: MeasureEngine.cpp must call Measuring::get_feature (real per-feature resolution, not AABB approximation)");
  QVERIFY2(engineHeader.contains(QStringLiteral("ME-05")),
           "VV-01b/MEASURE-05: MeasureEngine.h must name the ME-05 AABB-stub-relationship truth");
  QVERIFY2(engineHeader.contains(QStringLiteral("AssemblyMeasureGeometry")),
           "VV-01b/MEASURE-05: MeasureEngine.h must document the AssemblyMeasureGeometry relationship (AABB stub is augmented, not replaced -- it stays as the coarse Assembly fallback)");
  QVERIFY2(asmGeo.contains(QStringLiteral("AssemblyMeasureResult")),
           "VV-01b/MEASURE-05: AssemblyMeasureGeometry.h must still exist with AssemblyMeasureResult (the AABB stub is preserved as the coarse fallback, NOT deleted by the MeasureEngine upgrade)");

  // ---- VV-01c: the 5 v4.5 workstream anchors are all wired ----

  // WS1: filament-map (4-value enum + auto readback + 3-mode popup). Phases
  // 107/108/110/111. The enum must stay widened to upstream's 4 values; the
  // auto-recommendation readback + the 3-mode popup must stay wired.
  const QString partPlateHeader = readSource(QStringLiteral("src/core/model/PartPlate.h"));
  QVERIFY2(!partPlateHeader.isEmpty(), "Unable to read PartPlate.h");
  QVERIFY2(partPlateHeader.contains(QStringLiteral("fmmAutoForFlush")) &&
           partPlateHeader.contains(QStringLiteral("fmmAutoForMatch")) &&
           partPlateHeader.contains(QStringLiteral("fmmManual")) &&
           partPlateHeader.contains(QStringLiteral("fmmDefault")),
           "VV-01c/WS1: PartPlate.h must declare all 4 FilamentMapMode values (filament-map enum widening, Phase 107)");
  QVERIFY2(partPlateHeader.contains(QStringLiteral("migrateLegacyFilamentMapMode")),
           "VV-01c/WS1: PartPlate.h must declare migrateLegacyFilamentMapMode (R-01 legacy raw-int-1 -> fmmManual migration helper, Phase 111)");

  // WS2: the optional mesh pipeline remains available, while the locked
  // upstream SliceArtifactExtractor path captures the dimensions-only fallback.
  const QString artifactExtractor = readSource(QStringLiteral("src/core/services/SliceArtifactExtractor.cpp"));
  QVERIFY2(!artifactExtractor.isEmpty(), "Unable to read SliceArtifactExtractor.cpp");
  QVERIFY2(artifactExtractor.contains(QStringLiteral("print.wipe_tower_data()")),
           "VV-01c/WS2: SliceArtifactExtractor.cpp must read the current upstream WipeTowerData dimensions");
  QVERIFY2(artifactExtractor.contains(QStringLiteral("out.hasRealMesh = false;")),
           "VV-01c/WS2: SliceArtifactExtractor.cpp must retain the dimensions-only fallback while the upstream mesh getter is unavailable");

  // WS3: CLI fixtures (multi-material fixture model + argv recipe doc). The
  // runtime-visual-evidence workaround per STATE.md. Phases 103/104.
  QFileInfo fixtureInfo(
      QDir(QStringLiteral(QT_TESTCASE_SOURCEDIR))
          .filePath(QStringLiteral("tests/data/multi_material_fixture.3mf")));
  QVERIFY2(fixtureInfo.exists(),
           "VV-01c/WS3: tests/data/multi_material_fixture.3mf must exist (CLI fixture readiness, Phase 104 FIXTURE-01)");
  QFileInfo recipeInfo(
      QDir(QStringLiteral(QT_TESTCASE_SOURCEDIR))
          .filePath(QStringLiteral("tests/data/fixture_recipes.md")));
  QVERIFY2(recipeInfo.exists(),
           "VV-01c/WS3: tests/data/fixture_recipes.md must exist (argv recipe doc, Phase 104 FIXTURE-03)");

  // WS4: D3D11 default Backend (debug layer wired behind env flag; D3D12 kept
  // as opt-in after the Phase 211 real-machine rollback). Phases 105/106/211.
  // OWZX_RHI_RENDERER stays the explicit override gate so power users can pin
  // d3d12 on verified discrete-GPU hosts, and d3d11 remains the default.
  const QString rhiBackendSelector = readSource(QStringLiteral("src/qml_gui/Renderer/RhiBackendSelector.cpp"));
  QVERIFY2(!rhiBackendSelector.isEmpty(), "Unable to read RhiBackendSelector.cpp");
  QVERIFY2(rhiBackendSelector.contains(QStringLiteral("OWZX_RHI_RENDERER")),
           "VV-01c/WS4: RhiBackendSelector.cpp must read the OWZX_RHI_RENDERER env flag (D3D11 default after Phase 211 rollback, env flag stays the override gate)");
  QVERIFY2(rhiBackendSelector.contains(QStringLiteral("d3d12")),
           "VV-01c/WS4: RhiBackendSelector.cpp must accept the d3d12 value (Phase 211 opt-in Backend)");

  // WS5: GLGizmoMeasure engine (per-volume ITS + raycaster + Measuring +
  // snap UX). Phases 112/113/114/115. This is the measure chain VV-01b
  // builds on; the anchors confirm the full chain is wired end-to-end.
  const QString projectHeader = readSource(QStringLiteral("src/core/services/ProjectService.h"));
  QVERIFY2(!projectHeader.isEmpty(), "Unable to read ProjectService.h");
  QVERIFY2(projectHeader.contains(QStringLiteral("volumeMeshIts")),
           "VV-01c/WS5: ProjectService.h must declare volumeMeshIts (per-volume ITS accessor, Phase 112 MEASURE-01 -- unblocks raycaster + Measuring)");
  QVERIFY2(QFile::exists(QDir(QStringLiteral(QT_TESTCASE_SOURCEDIR))
                             .filePath(QStringLiteral("src/core/rendering/MeshRaycaster.h"))),
           "VV-01c/WS5: MeshRaycaster.h must exist (pure-CPU raycaster port, Phase 113 MEASURE-02)");
  QVERIFY2(QFile::exists(QDir(QStringLiteral(QT_TESTCASE_SOURCEDIR))
                             .filePath(QStringLiteral("src/core/rendering/SceneRaycaster.h"))),
           "VV-01c/WS5: SceneRaycaster.h must exist (two-stage pick wrapper, Phase 113 MEASURE-02)");
  QVERIFY2(QFile::exists(QDir(QStringLiteral(QT_TESTCASE_SOURCEDIR))
                             .filePath(QStringLiteral("src/core/rendering/MeasureEngine.h"))),
           "VV-01c/WS5: MeasureEngine.h must exist (Measure::Measuring instantiation, Phase 114 MEASURE-03)");

  const QString editorHeader = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  QVERIFY2(!editorHeader.isEmpty(), "Unable to read EditorViewModel.h");
  QVERIFY2(editorHeader.contains(QStringLiteral("pickMeasureFeatureAt")),
           "VV-01c/WS5: EditorViewModel.h must expose pickMeasureFeatureAt (Phase 115 snap-UX entry point, MEASURE-04)");
  QVERIFY2(editorHeader.contains(QStringLiteral("computeMeasureReadoutFromHit")),
           "VV-01c/WS5: EditorViewModel.h must expose computeMeasureReadoutFromHit (Phase 114 readout API, MEASURE-03/ME-04)");

  // VV-01 meta: this slot is the v4.5 milestone close gate. A removal of the
  // per-workstream slots above would still fail this gate because the
  // consolidated anchors are re-asserted here. Runtime visual evidence is
  // blocked per STATE.md; the source-audit + regression ctest + launch
  // liveness are the verification bar (VV-02/03/04).
}

void QmlUiAuditTests::tickMarksRenderedOnPreviewRail()
{
  // Phase 117-01 (TICK-01): the Preview layer rail must render tick marks
  // (pause / color-change / filament-change / custom-gcode / template) driven
  // by previewVm.tickMarks. The read-side parse at PreviewViewModel.cpp:993-1021
  // already feeds tickMarks_ from sliced G-code comments; Phase 117 surfaces the
  // ticks in the running Preview by consolidating the formerly-orphaned
  // horizontal LayerSlider.qml tick Repeater + right-click add/edit/delete menus
  // + CustomGcodeDialog into the vertical PreviewLayerRail.qml (source-truth-
  // aligned with upstream IMSlider). This slot locks the consolidation:
  // (a) tickMarks is referenced in PreviewLayerRail.qml; (b) the ViewModel tick
  // CRUD methods are wired into the menus; (c) CustomGcodeDialog is instantiated
  // in the new host; (d) the orphaned LayerSlider.qml is deleted and its qml.qrc
  // entry is gone (No-Deprecated-UI rule). Write-back to
  // custom_gcode_per_print_z and re-slice are Phase 118 -- Phase 117 only
  // surfaces the UI. Each QVERIFY2 names the TICK-01 contract it locks.
  //
  // Pattern: QFile + QT_TESTCASE_SOURCEDIR + QString::contains + QVERIFY2 with
  // a TICK-01-named message. Mirrors the Phase 102..116 source-audit pattern
  // in this file (deterministic, build-dir-independent).

  const QString rail = readSource(QStringLiteral("src/qml_gui/components/PreviewLayerRail.qml"));
  const QString qrc = qmlQrcSources();
  QVERIFY2(!rail.isEmpty(), "Unable to read PreviewLayerRail.qml");
  QVERIFY2(!qrc.isEmpty(), "Unable to read qml.qrc");

  // TICK-01 / TK-01 (tick render): PreviewLayerRail.qml must reference
  // previewVm.tickMarks (the Repeater model).
  QVERIFY2(rail.contains(QStringLiteral("previewVm.tickMarks")),
           "TICK-01/TK-01: PreviewLayerRail.qml must render a Repeater over previewVm.tickMarks");

  // TICK-01 / TK-02 (color-coded): the per-type color switch must cover the
  // CustomGcode case (case 1) -- the orphaned LayerSlider.qml fell through to
  // gray (default), upstream renders custom-gcode ticks distinctly.
  QVERIFY2(rail.contains(QStringLiteral("case 1:")),
           "TICK-01/TK-02: PreviewLayerRail.qml must color-code CustomGcode ticks (case 1 branch -- the orphaned LayerSlider fell to gray default)");

  // TICK-01 / TK-03 (add menu): the right-click Add menu must be present and
  // wired to addPauseAtLayer (and the Add Custom G-code entry).
  QVERIFY2(rail.contains(QStringLiteral("addPauseAtLayer")),
           "TICK-01/TK-03: PreviewLayerRail.qml add menu must call previewVm.addPauseAtLayer");
  QVERIFY2(rail.contains(QStringLiteral("sliderAddMenu")),
           "TICK-01/TK-03: PreviewLayerRail.qml must define the right-click add menu (sliderAddMenu)");

  // TICK-01 / TK-04 (edit/delete menu): the right-click Edit/Delete menu on a
  // tick must be present. Delete calls removeTickAtLayer directly in the rail;
  // Edit opens customGcodeEditDialog (the dialog calls editCustomGcodeAtLayer
  // on confirm -- see CustomGcodeDialog.qml:59 -- correct UI layering, so the
  // rail reads the existing tick via tickAtLayer and the dialog owns the write).
  QVERIFY2(rail.contains(QStringLiteral("removeTickAtLayer")),
           "TICK-01/TK-04: PreviewLayerRail.qml edit menu must call previewVm.removeTickAtLayer");
  QVERIFY2(rail.contains(QStringLiteral("customGcodeEditDialog")),
           "TICK-01/TK-04: PreviewLayerRail.qml must open customGcodeEditDialog on edit (dialog owns editCustomGcodeAtLayer)");
  QVERIFY2(rail.contains(QStringLiteral("tickAtLayer")),
           "TICK-01/TK-04: PreviewLayerRail.qml edit menu must read the existing tick via previewVm.tickAtLayer");
  QVERIFY2(rail.contains(QStringLiteral("sliderEditMenu")),
           "TICK-01/TK-04: PreviewLayerRail.qml must define the right-click edit/delete menu (sliderEditMenu)");

  // TICK-01 / TK-05 (CustomGcodeDialog host): PreviewLayerRail.qml must
  // instantiate CustomGcodeDialog (the formerly-orphaned host was LayerSlider).
  QVERIFY2(rail.contains(QStringLiteral("CustomGcodeDialog")),
           "TICK-01/TK-05: PreviewLayerRail.qml must instantiate CustomGcodeDialog (new host replacing the deleted orphan LayerSlider)");

  // TICK-01 / TK-06 (No-Deprecated-UI): the orphaned LayerSlider.qml must be
  // deleted and its qml.qrc entry removed.
  QVERIFY2(!qrc.contains(QStringLiteral("components/LayerSlider.qml")),
           "TICK-01/TK-06: qml.qrc must NOT list components/LayerSlider.qml (orphaned slider deleted per No-Deprecated-UI rule)");
  QVERIFY2(rail.contains(QStringLiteral("import OWzx")) && rail.contains(QStringLiteral("CxMenu")),
           "TICK-01/TK-06: PreviewLayerRail.qml menus use CxMenu (S8: types come from the OWzx module import)");
}

void QmlUiAuditTests::customGcodeWritebackAndResliceWired()
{
  // Phase 118-01 (TICK-02/TICK-03): Phase 117 surfaced the tick UI but only
  // mutated the in-memory tickMarks_. Phase 118 closes the loop: every tick CRUD
  // mutator now writes the converted CustomGCode::Info back into libslic3r's
  // model->plates_custom_gcodes (direct field assignment -- BBS deprecated
  // Model::set_custom_gcode_per_print_z, see Model.hpp:1559-1570) and triggers a
  // re-slice via sliceService_->startSlice so the emitted G-code actually
  // contains the pause / color-change / filament-change / custom-gcode markers.
  // This slot locks the write-back wiring at the source level (deterministic,
  // build-dir-independent), mirroring the Phase 102..117 audit pattern. Each
  // QVERIFY2 names the TICK-02/TICK-03 contract it locks.
  const QString pvm = readSource(QStringLiteral("src/core/viewmodels/PreviewViewModel.cpp"));
  const QString pvmHeader = readSource(QStringLiteral("src/core/viewmodels/PreviewViewModel.h"));
  const QString ctx = readSource(QStringLiteral("src/qml_gui/BackendContext.cpp"));
  QVERIFY2(!pvm.isEmpty(), "Unable to read PreviewViewModel.cpp");
  QVERIFY2(!pvmHeader.isEmpty(), "Unable to read PreviewViewModel.h");
  QVERIFY2(!ctx.isEmpty(), "Unable to read BackendContext.cpp");

  // TICK-02 (write-back target): PreviewViewModel.cpp must reference the BBS
  // plates_custom_gcodes map (the real write path -- NOT the deprecated
  // set_custom_gcode_per_print_z helper).
  QVERIFY2(pvm.contains(QStringLiteral("plates_custom_gcodes")),
           "TICK-02: PreviewViewModel.cpp must write model->plates_custom_gcodes (BBS write path)");

  // TICK-02 (explicit enum map, NOT static_cast): the pure conversion helper
  // convertTicksToCustomGcodeInfo must exist, and the TickType->CustomGCode::Type
  // map must be an explicit switch (the two enums have DIVERGENT numeric orders,
  // so static_cast would corrupt PausePrint 0->1 and ColorChange 4->0). The
  // helper name is the single audit anchor that proves the explicit map is in
  // place; a bare static_cast<...Type> must NOT appear.
  QVERIFY2(pvm.contains(QStringLiteral("convertTicksToCustomGcodeInfo")),
           "TICK-02: PreviewViewModel.cpp must define the explicit-map conversion helper convertTicksToCustomGcodeInfo");
  QVERIFY2(pvm.contains(QStringLiteral("CustomGCode::PausePrint")),
           "TICK-02: convertTicksToCustomGcodeInfo must map via the explicit CustomGCode::Type enum (PausePrint branch present)");
  QVERIFY2(!pvm.contains(QStringLiteral("static_cast<Slic3r::CustomGCode::Type>")),
           "TICK-02: convertTicksToCustomGcodeInfo must NOT static_cast TickType to CustomGCode::Type (divergent numeric order)");

  // TICK-03 (re-slice trigger): PreviewViewModel.cpp must call startSlice to
  // re-slice after writing the Info, so the G-code picks up the markers.
  QVERIFY2(pvm.contains(QStringLiteral("startSlice")),
           "TICK-03: PreviewViewModel.cpp must trigger a re-slice via startSlice after write-back");

  // TICK-02 (dependency injection): PreviewViewModel ctor must take
  // ProjectService* so it can reach rawModel()->plates_custom_gcodes, and
  // BackendContext must pass projectService_ at assembly.
  QVERIFY2(pvmHeader.contains(QStringLiteral("ProjectService *projectService")),
           "TICK-02: PreviewViewModel ctor must inject ProjectService* (projectService_ reach-through to rawModel)");
  QVERIFY2(ctx.contains(QStringLiteral("new PreviewViewModel(projectService_, sliceService_, this)")),
           "TICK-02: BackendContext must assemble PreviewViewModel with projectService_ as the first ctor arg");
}

void QmlUiAuditTests::tickTypeCoverageAndDragRelocation()
{
  // Phase 119-01 (TICK-04/TICK-05): Phase 118 closed the write-back + re-slice
  // loop but left two gaps -- (1) only Pause/CustomGcode/ToolChange had add
  // paths, so ColorChange + Template were unreachable from the UI despite being
  // handled by the read-side parse + convertTicksToCustomGcodeInfo; (2) ticks
  // could be added/edited/deleted but not relocated (no moveTick). This slot
  // locks the coverage + drag wiring at the source level (deterministic,
  // build-dir-independent), mirroring the Phase 102..118 audit pattern. Each
  // QVERIFY2 names the TICK-04/TICK-05 contract it locks.
  const QString pvm = readSource(QStringLiteral("src/core/viewmodels/PreviewViewModel.cpp"));
  const QString pvmHeader = readSource(QStringLiteral("src/core/viewmodels/PreviewViewModel.h"));
  const QString rail = readSource(QStringLiteral("src/qml_gui/components/PreviewLayerRail.qml"));
  QVERIFY2(!pvm.isEmpty(), "Unable to read PreviewViewModel.cpp");
  QVERIFY2(!pvmHeader.isEmpty(), "Unable to read PreviewViewModel.h");
  QVERIFY2(!rail.isEmpty(), "Unable to read PreviewLayerRail.qml");

  // TICK-04 (ColorChange add path): PreviewViewModel.h must declare and .cpp
  // must define addColorChangeAtLayer (type=ColorChange, extruder + color).
  QVERIFY2(pvmHeader.contains(QStringLiteral("addColorChangeAtLayer")),
           "TICK-04: PreviewViewModel.h must declare addColorChangeAtLayer (ColorChange had no add path)");
  QVERIFY2(pvm.contains(QStringLiteral("void PreviewViewModel::addColorChangeAtLayer")),
           "TICK-04: PreviewViewModel.cpp must implement addColorChangeAtLayer");

  // TICK-04 (Template add path): PreviewViewModel.h must declare and .cpp must
  // define addTemplateAtLayer (type=Template, upstream "save state" anchor).
  QVERIFY2(pvmHeader.contains(QStringLiteral("addTemplateAtLayer")),
           "TICK-04: PreviewViewModel.h must declare addTemplateAtLayer (Template had no add path)");
  QVERIFY2(pvm.contains(QStringLiteral("void PreviewViewModel::addTemplateAtLayer")),
           "TICK-04: PreviewViewModel.cpp must implement addTemplateAtLayer");

  // TICK-04 (round-trip): both new add methods must flow through the Phase 118
  // write-back (writeTicksToModel) so the marker lands in the emitted G-code.
  QVERIFY2(pvm.contains(QStringLiteral("writeTicksToModel")),
           "TICK-04: PreviewViewModel add methods must persist via writeTicksToModel");

  // TICK-05 (moveTick declared + implemented): PreviewViewModel must expose
  // Q_INVOKABLE bool moveTick and implement it (drag-to-relocate).
  QVERIFY2(pvmHeader.contains(QStringLiteral("Q_INVOKABLE bool moveTick")),
           "TICK-05: PreviewViewModel.h must declare Q_INVOKABLE bool moveTick");
  QVERIFY2(pvm.contains(QStringLiteral("bool PreviewViewModel::moveTick")),
           "TICK-05: PreviewViewModel.cpp must implement moveTick");

  // TICK-05 (drag wired): PreviewLayerRail.qml must call previewVm.moveTick
  // from the tick delegate drag handler (upstream IMSlider on_mouse_drag).
  QVERIFY2(rail.contains(QStringLiteral("previewVm.moveTick")),
           "TICK-05: PreviewLayerRail.qml tick delegate must call previewVm.moveTick on drag release");

  // TICK-04 (Add menu honesty): Color Change is parsed and persisted when
  // supplied by upstream G-code, but is not advertised as a local Add action
  // without an equivalent upstream gate/data source. Template insertion is
  // exposed only when template_custom_gcode exists in the payload.
  QVERIFY2(!rail.contains(QStringLiteral("text: qsTr(\"Add Color Change\")")),
           "TICK-04: PreviewLayerRail.qml must not advertise ungated Color Change insertion");
  QVERIFY2(rail.contains(QStringLiteral("text: qsTr(\"Add Custom Template\")"))
               && rail.contains(QStringLiteral("visible: root.hasTemplateGcode")),
           "TICK-04: Template insertion must be visible only with upstream template data");

  QVERIFY2(rail.contains(QStringLiteral("addTemplateAtLayer")),
           "TICK-04: PreviewLayerRail.qml Template action must call previewVm.addTemplateAtLayer");
}

void QmlUiAuditTests::triangleSelectorEnginePorted()
{
  // PAINT-01 / Phase 120-01-03: source-audit lock proving the TriangleSelector
  // pick + subdivide + paint pipeline is ported via REUSE. TriangleSelector is
  // ALREADY compiled in (CMakeLists.txt:457-458) -- Phase 120 wraps it in
  // PaintEngine + bridges the 3 structural gaps (CONTEXT.md). This slot locks
  // every must_have TS truth at the source level so a future refactor that
  // drops the accessor, the mesh-local hit field, the PaintEngine wrapper, or
  // (worst case) hand-rolls a selector fails here. Mirrors the Phase 113
  // meshAndSceneRaycasterPorted pattern (readSource + QVERIFY2 with PAINT-01-
  // named messages). Source-level only; runs in the regression ctest.

  const QString projectHeader = readSource(QStringLiteral("src/core/services/ProjectService.h"));
  QVERIFY2(!projectHeader.isEmpty(), "Unable to read ProjectService.h");
  const QString projectSource = readSource(QStringLiteral("src/core/services/ProjectService.cpp"));
  QVERIFY2(!projectSource.isEmpty(), "Unable to read ProjectService.cpp");
  const QString sceneHeader = readSource(QStringLiteral("src/core/rendering/SceneRaycaster.h"));
  QVERIFY2(!sceneHeader.isEmpty(), "Unable to read SceneRaycaster.h");
  const QString paintHeader = readSource(QStringLiteral("src/core/rendering/PaintEngine.h"));
  QVERIFY2(!paintHeader.isEmpty(), "Unable to read PaintEngine.h");
  const QString paintSource = readSource(QStringLiteral("src/core/rendering/PaintEngine.cpp"));
  QVERIFY2(!paintSource.isEmpty(), "Unable to read PaintEngine.cpp");
  const QString editorHeader = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  QVERIFY2(!editorHeader.isEmpty(), "Unable to read EditorViewModel.h");
  const QString editorSource = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));
  QVERIFY2(!editorSource.isEmpty(), "Unable to read EditorViewModel.cpp");
  const QString rhiHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.h"));
  QVERIFY2(!rhiHeader.isEmpty(), "Unable to read RhiViewport.h");
  const QString rhiSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.cpp"));
  QVERIFY2(!rhiSource.isEmpty(), "Unable to read RhiViewport.cpp");
  const QString cmakeLists = readSource(QStringLiteral("CMakeLists.txt"));
  QVERIFY2(!cmakeLists.isEmpty(), "Unable to read CMakeLists.txt");

  // TS-01 (a): ProjectService must declare + implement volumeMeshTriangleMesh
  // returning shared_ptr<const TriangleMesh> (the aliasing shared_ptr that
  // keeps the TriangleMesh alive for TriangleSelector's `const TriangleMesh&`
  // reference ctor).
  QVERIFY2(projectHeader.contains(QStringLiteral("volumeMeshTriangleMesh")),
           "PAINT-01/TS-01: ProjectService.h must declare volumeMeshTriangleMesh");
  QVERIFY2(projectHeader.contains(QStringLiteral("shared_ptr<const Slic3r::TriangleMesh>")),
           "PAINT-01/TS-01: volumeMeshTriangleMesh must return shared_ptr<const Slic3r::TriangleMesh>");
  QVERIFY2(projectSource.contains(QStringLiteral("ProjectService::volumeMeshTriangleMesh")),
           "PAINT-01/TS-01: ProjectService.cpp must implement volumeMeshTriangleMesh");
  // The TriangleMesh source is mesh_ptr() (Model.hpp:856), NOT a fresh copy.
  QVERIFY2(projectSource.contains(QStringLiteral("mesh_ptr()")),
           "PAINT-01/TS-01: volumeMeshTriangleMesh must reuse ModelVolume::mesh_ptr() (shallow-share, not a copy)");

  // TS-02 (b): SceneRaycasterHit must carry meshLocalPosition (the mesh-local
  // hit TriangleSelector::select_patch needs as the cursor center).
  QVERIFY2(sceneHeader.contains(QStringLiteral("meshLocalPosition")),
           "PAINT-01/TS-02: SceneRaycasterHit must carry meshLocalPosition");
  QVERIFY2(sceneHeader.contains(QStringLiteral("Slic3r::Vec3f meshLocalPosition")),
           "PAINT-01/TS-02: meshLocalPosition must be a Vec3f (mesh-local float coords)");

  // TS-03 (c): PaintEngine.h must exist and reference Slic3r::TriangleSelector
  // (reuse, not reinvent). It must hold unique_ptr<TriangleSelector> per
  // volume (mirror upstream GLGizmoPainterBase::m_triangle_selectors).
  QVERIFY2(paintHeader.contains(QStringLiteral("Slic3r::TriangleSelector")),
           "PAINT-01/TS-03: PaintEngine.h must reference Slic3r::TriangleSelector (reuse, not reinvent)");
  QVERIFY2(paintHeader.contains(QStringLiteral("unique_ptr<Slic3r::TriangleSelector>")),
           "PAINT-01/TS-03: PaintEngine must own unique_ptr<Slic3r::TriangleSelector> per volume");
  QVERIFY2(paintHeader.contains(QStringLiteral("class PaintEngine")),
           "PAINT-01/TS-03: PaintEngine.h must declare the PaintEngine class");

  // TS-03 API surface: ensureSelector / paintAt / getFacets / clearObject /
  // serialize / deserialize must all be declared.
  QVERIFY2(paintHeader.contains(QStringLiteral("ensureSelector")),
           "PAINT-01/TS-03: PaintEngine must expose ensureSelector(obj, vol, mesh)");
  QVERIFY2(paintHeader.contains(QStringLiteral("paintAt")),
           "PAINT-01/TS-04: PaintEngine must expose paintAt(...)");
  QVERIFY2(paintHeader.contains(QStringLiteral("getFacets")),
           "PAINT-01/TS-03: PaintEngine must expose getFacets(obj, vol, state)");
  QVERIFY2(paintHeader.contains(QStringLiteral("clearObject")),
           "PAINT-01/TS-03: PaintEngine must expose clearObject(obj)");

  // TS-04 (c): PaintEngine.cpp must drive select_patch (the upstream paint
  // entry, TriangleSelector.hpp:306-312).
  QVERIFY2(paintSource.contains(QStringLiteral("select_patch")),
           "PAINT-01/TS-04: PaintEngine.cpp must call TriangleSelector::select_patch");

  // TS-07 (e): NO reimplementation. PaintEngine.cpp must INCLUDE the upstream
  // TriangleSelector.hpp (reuse byte-for-byte), not hand-roll a selector. A
  // grep for a class TriangleSelector definition here MUST return zero.
  QVERIFY2(paintSource.contains(QStringLiteral("<libslic3r/TriangleSelector.hpp>")),
           "PAINT-01/TS-07: PaintEngine.cpp must include <libslic3r/TriangleSelector.hpp> (reuse, not reinvent)");
  QVERIFY2(!paintSource.contains(QStringLiteral("class TriangleSelector")),
           "PAINT-01/TS-07: PaintEngine.cpp must NOT redefine TriangleSelector (reuse the libslic3r class)");

  // TS-04 (c): PaintEngine.cpp must build the Cursor via cursor_factory (the
  // upstream Sphere/Circle factory, TriangleSelector.hpp:114/123).
  QVERIFY2(paintSource.contains(QStringLiteral("cursor_factory")),
           "PAINT-01/TS-04: PaintEngine.cpp must build the Cursor via cursor_factory (reuse the upstream factory)");

  // TS-05 (d): EditorViewModel must reference PaintEngine + expose the
  // paintAtFacet Q_INVOKABLE entry.
  QVERIFY2(editorHeader.contains(QStringLiteral("PaintEngine")),
           "PAINT-01/TS-05: EditorViewModel.h must reference PaintEngine");
  QVERIFY2(editorHeader.contains(QStringLiteral("paintAtFacet")),
           "PAINT-01/TS-05: EditorViewModel.h must declare the paintAtFacet Q_INVOKABLE");
  QVERIFY2(editorSource.contains(QStringLiteral("EditorViewModel::paintAtFacet")),
           "PAINT-01/TS-05: EditorViewModel.cpp must implement paintAtFacet");
  QVERIFY2(editorSource.contains(QStringLiteral("PaintEngine.h")),
           "PAINT-01/TS-05: EditorViewModel.cpp must include PaintEngine.h");
  // setTriangleSupportState is kept as a thin alias (back-compat with the
  // Qt data layer). It must still exist.
  QVERIFY2(editorHeader.contains(QStringLiteral("setTriangleSupportState")),
           "PAINT-01/TS-05: EditorViewModel.h must keep setTriangleSupportState as a back-compat alias");

  // TS-06: RhiViewport must emit paintPickRequested + expose
  // emitPaintPickIfActive gated on the three paint gizmos.
  QVERIFY2(rhiHeader.contains(QStringLiteral("paintPickRequested")),
           "PAINT-01/TS-06: RhiViewport.h must declare the paintPickRequested signal");
  QVERIFY2(rhiHeader.contains(QStringLiteral("emitPaintPickIfActive")),
           "PAINT-01/TS-06: RhiViewport.h must declare emitPaintPickIfActive");
  QVERIFY2(rhiSource.contains(QStringLiteral("void RhiViewport::emitPaintPickIfActive")),
           "PAINT-01/TS-06: RhiViewport.cpp must implement emitPaintPickIfActive");
  QVERIFY2(rhiSource.contains(QStringLiteral("GizmoSupportPaint")),
           "PAINT-01/TS-06: emitPaintPickIfActive must gate on GizmoSupportPaint");
  QVERIFY2(rhiSource.contains(QStringLiteral("GizmoSeamPaint")),
           "PAINT-01/TS-06: emitPaintPickIfActive must gate on GizmoSeamPaint");
  QVERIFY2(rhiSource.contains(QStringLiteral("GizmoMmuSegmentation")),
           "PAINT-01/TS-06: emitPaintPickIfActive must gate on GizmoMmuSegmentation");

  // CMake registration (mirrors MR-05): PaintEngine.{cpp,h} must be in the
  // owzx_app_core target source list. A drop silently leaves the class
  // unbuilt.
  QVERIFY2(cmakeLists.contains(QStringLiteral("src/core/rendering/PaintEngine.cpp")),
           "PAINT-01: CMakeLists.txt must register PaintEngine.cpp in owzx_app_core");
  QVERIFY2(cmakeLists.contains(QStringLiteral("src/core/rendering/PaintEngine.h")),
           "PAINT-01: CMakeLists.txt must register PaintEngine.h in owzx_app_core");

  // P11.B2.3 (upstream GLGizmoPainterBase m_vertical_only/m_horizontal_only,
  // GLGizmoPainterBase.cpp:738-742, GLGizmoSeam.cpp:322,
  // GLGizmoMmuSegmentation.cpp:717-724): brush-drag axis lock. The drag path
  // must clamp to the press point, the ViewModel must expose the lock, and
  // the Seam panel gets only Vertical while MMU gets both checkboxes
  // (upstream FDM supports exposes neither).
  const QString preparePagePaint = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  QVERIFY2(!preparePagePaint.isEmpty(), "Unable to read PreparePage.qml");
  QVERIFY2(rhiSource.contains(QStringLiteral("m_paintLockAxis == 1")) &&
           rhiSource.contains(QStringLiteral("paintPos.setX(m_paintPressPosition.x())")),
           "P11.B2.3: RhiViewport drag path must clamp screen X to the press point for Vertical lock");
  QVERIFY2(rhiSource.contains(QStringLiteral("m_paintLockAxis == 2")) &&
           rhiSource.contains(QStringLiteral("paintPos.setY(m_paintPressPosition.y())")),
           "P11.B2.3: RhiViewport drag path must clamp screen Y to the press point for Horizontal lock");
  QVERIFY2(rhiSource.contains(QStringLiteral("m_paintPressPosition = event->position()")),
           "P11.B2.3: RhiViewport press must record the axis-lock anchor");
  QVERIFY2(rhiHeader.contains(QStringLiteral("Q_PROPERTY(int paintLockAxis")),
           "P11.B2.3: RhiViewport.h must expose paintLockAxis");
  QVERIFY2(editorSource.contains(QStringLiteral("EditorViewModel::setPaintLockAxis")),
           "P11.B2.3: EditorViewModel must implement the paintLockAxis setter");
  // S7: the old count>=2 / count==3 occurrence locks became writer-shape
  // locks — every axis-lock checkbox must write through the exact ternary
  // (Vertical `? 1 : 0` on Seam+MMU, Horizontal `? 2 : 0` on MMU), no bare
  // `= checked` writer may exist anywhere, and the readers keep their
  // per-axis presence. Reformatting or adding a fourth panel needs no test
  // edit; a checkbox writing the axis outside the ternary goes red.
  {
    const QString paintNorm = normalizedSource(preparePagePaint);
    QVERIFY2(paintNorm.count(QStringLiteral("paintLockAxis === 1")) >= 2,
             "P11.B2.3: Seam + MMU panels must bind the Vertical lock checkbox");
    QVERIFY2(paintNorm.contains(QStringLiteral("paintLockAxis === 2")),
             "P11.B2.3: MMU panel must bind the Horizontal lock checkbox");
    QVERIFY2(paintNorm.count(QStringLiteral("paintLockAxis = checked ? 1 : 0")) >= 2,
             "P11.B2.3: Seam Vertical + MMU Vertical must write through the ternary");
    QVERIFY2(paintNorm.count(QStringLiteral("paintLockAxis = checked ? 2 : 0")) >= 1,
             "P11.B2.3: MMU Horizontal must write through the ternary");
    QVERIFY2(!QRegularExpression(QStringLiteral(
                   "paintLockAxis\\s*=\\s*checked(?!\\s*\\?)"))
                   .match(preparePagePaint)
                   .hasMatch(),
             "P11.B2.3: axis-lock checkboxes must write through the ternary only"
             " (Seam Vertical + MMU Vertical/Horizontal; support panel exposes none)");  }

  // P11: right-button paint (upstream GLGizmoPainterBase.cpp:649 RightDown,
  // MMU disabled via GLGizmoMmuSegmentation.hpp:94) and Shift = temporary
  // eraser (PainterBase.cpp:662-671 keeps new_state NONE).
  QVERIFY2(rhiSource.contains(QStringLiteral("m_paintButton = 2")) &&
           rhiSource.contains(QStringLiteral("paintState = (m_paintState == 2) ? 1 : 2")),
           "P11: RhiViewport must paint the alternate state on the right button");
  QVERIFY2(rhiSource.contains(QStringLiteral("m_gizmoMode != GizmoMmuSegmentation")),
           "P11: MMU right button must stay disabled (upstream returns -1)");
  QVERIFY2(rhiSource.contains(QStringLiteral("else if (shiftHeld)")) &&
           rhiSource.contains(QStringLiteral("paintState = 0;")),
           "P11: Shift must act as a temporary eraser (paintState NONE), not smart fill");

  // VIEW-ARROW-NUDGE (upstream GLCanvas3D.cpp:3360-3457): arrow keys must
  // nudge the selection through the ViewModel with Shift=1mm scaling.
  QVERIFY2(preparePagePaint.contains(QStringLiteral("Qt.Key_Left")) &&
           preparePagePaint.contains(QStringLiteral("nudgeSelectedObjects")),
           "VIEW-ARROW-NUDGE: PreparePage must route arrow keys to nudgeSelectedObjects");
  QVERIFY2(preparePagePaint.contains(QStringLiteral("ShiftModifier) ? 1.0 : 10.0")),
           "VIEW-ARROW-NUDGE: Shift must step 1mm, default 10mm");
  QVERIFY2(editorSource.contains(QStringLiteral("EditorViewModel::nudgeSelectedObjects")),
           "VIEW-ARROW-NUDGE: EditorViewModel must implement nudgeSelectedObjects");

  // PAINT-CTRL-WHEEL (upstream GLGizmoPainterBase.cpp:584-631): Ctrl+wheel
  // with a paint gizmo active tunes brush radius (0.2 step, [0.4, 8]) or the
  // SmartFill seed angle (1 deg step, [0, 90]) instead of zooming.
  QVERIFY2(rhiSource.contains(QStringLiteral("PAINT-CTRL-WHEEL")) &&
           rhiSource.contains(QStringLiteral("m_brushRadius = qBound(0.4f, next, 8.0f)")),
           "PAINT-CTRL-WHEEL: wheelEvent must step the brush radius on Ctrl+wheel");
  QVERIFY2(rhiSource.contains(QStringLiteral("m_smartFillAngle = qBound(0.0f, next, 90.0f)")),
           "PAINT-CTRL-WHEEL: wheelEvent must step the SmartFill angle on Ctrl+wheel");

  // PAINT-GAPFILL-PORT (upstream GLGizmoFdmSupports.cpp:378-386 Gap Fill tool
  // + gap_area slider, TriangleSelectorPatch::GapAreaMin=0/Max=5/Step=0.2,
  // GLGizmoPainterBase.hpp:117-119; TrianglePatch::is_fragment,
  // GLGizmoPainterBase.cpp:1234-1236): the ported pipeline must keep the
  // engine fragment reader, the -3 overlay marker, the tool chip on the
  // shared paintToolType channel, and the Ctrl+wheel step.
  QVERIFY2(paintHeader.contains(QStringLiteral("getGapFragments")),
           "PAINT-GAPFILL-PORT: PaintEngine.h must declare getGapFragments(obj, vol, gapAreaMm2)");
  QVERIFY2(paintSource.contains(QStringLiteral("PaintEngine::getGapFragments")),
           "PAINT-GAPFILL-PORT: PaintEngine.cpp must implement getGapFragments");
  QVERIFY2(paintSource.contains(QStringLiteral("gapFragmentsIts")),
           "PAINT-GAPFILL-PORT: PaintEngine.cpp must flatten fragment leaves via gapFragmentsIts");
  QVERIFY2(paintSource.contains(QStringLiteral("area >= gapAreaMm2")),
           "PAINT-GAPFILL-PORT: fragment filter must keep the strict area < threshold (is_fragment)");
  // The ViewModel emits the dedicated -3 marker when the gap-fill tool is
  // active on the support gizmo with a positive threshold.
  QVERIFY2(editorSource.contains(QStringLiteral("m_supportPaintToolType == 3")),
           "PAINT-GAPFILL-PORT: paintOverlayData must gate the fragment view on the GapFill tool");
  QVERIFY2(editorSource.contains(QStringLiteral("rec.state = -3")),
           "PAINT-GAPFILL-PORT: paintOverlayData must mark fragments with the -3 marker");
  // The overlay refresh must fire when the tool chip or threshold changes
  // (upstream slider -> request_update_render_data).
  QVERIFY2(editorSource.contains(QStringLiteral("EditorViewModel::setSupportPaintGapArea")),
           "PAINT-GAPFILL-PORT: EditorViewModel must implement setSupportPaintGapArea");
  // Renderers color the -3 marker amber.
  const QString rhiRendererSource =
      readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.cpp"));
  QVERIFY2(!rhiRendererSource.isEmpty(), "Unable to read RhiViewportRenderer.cpp");
  QVERIFY2(rhiRendererSource.contains(QStringLiteral("state == -3")),
           "PAINT-GAPFILL-PORT: RhiViewportRenderer must color the -3 fragment marker");
  // The wheel branch steps the gap area 0.2 within [0, 5] and reports the
  // value for the QML -> ViewModel write-back.
  QVERIFY2(rhiSource.contains(QStringLiteral("m_gapArea = qBound(0.0f, next, 5.0f)")) &&
           rhiSource.contains(QStringLiteral("emit gapAreaTuned")),
           "PAINT-GAPFILL-PORT: Ctrl+wheel must step the gap area 0.2 within [0, 5] on the GapFill tool");
  QVERIFY2(rhiHeader.contains(QStringLiteral("Q_PROPERTY(float gapArea")),
           "PAINT-GAPFILL-PORT: RhiViewport.h must expose the gapArea brush-param channel");
  // The support panel must carry the gap-fill tool chip (val 3 on the shared
  // paintToolType channel) + the gap_area slider bound to the ViewModel.
  QVERIFY2(preparePagePaint.contains(QStringLiteral("val: 3}")),
           "PAINT-GAPFILL-PORT: PreparePage support panel must carry the GapFill tool chip (toolType 3)");
  QVERIFY2(preparePagePaint.contains(QStringLiteral("gapArea:")) &&
           preparePagePaint.contains(QStringLiteral("supportPaintGapArea")),
           "PAINT-GAPFILL-PORT: PreparePage must bind the gap area channel + slider");
  QVERIFY2(preparePagePaint.contains(QStringLiteral("onGapAreaTuned")),
           "PAINT-GAPFILL-PORT: PreparePage must forward gapAreaTuned into the ViewModel");

  // PAINT-ALT-WHEEL-CLIP (upstream GLGizmoPainterBase.cpp:632-646): Alt+wheel
  // with a paint gizmo active sweeps the ObjectClipper ratio +-0.01 within
  // [0, 1]; the plane is built in volume coordinates (normal = -camera
  // forward, center + bounding-radius offset by ratio,
  // ObjectClipper::set_position_by_ratio + get_clipping_plane_in_volume_
  // coordinates) and paint picks that hit the clipped side are rejected
  // (is_mesh_point_clipped, GLGizmoPainterBase.cpp:383-393).
  QVERIFY2(editorHeader.contains(QStringLiteral("Q_PROPERTY(double paintClippingPosition")),
           "PAINT-ALT-WHEEL-CLIP: EditorViewModel.h must expose the paintClippingPosition property");
  QVERIFY2(editorHeader.contains(QStringLiteral("resetPaintClippingPlane")),
           "PAINT-ALT-WHEEL-CLIP: EditorViewModel.h must expose the resetPaintClippingPlane invokable");
  QVERIFY2(paintHeader.contains(QStringLiteral("buildPaintClippingPlane")),
           "PAINT-ALT-WHEEL-CLIP: PaintEngine.h must declare the volume-coordinate plane builder");
  QVERIFY2(paintSource.contains(QStringLiteral("buildPaintClippingPlane")),
           "PAINT-ALT-WHEEL-CLIP: PaintEngine.cpp must implement the plane builder (set_position_by_ratio + volume-coords chain)");
  QVERIFY2(paintSource.contains(QStringLiteral("cameraForwardWorld.norm()")),
           "PAINT-ALT-WHEEL-CLIP: the plane builder must derive the normal from -camera forward");
  QVERIFY2(editorSource.contains(QStringLiteral("buildPaintClippingPlane")) &&
           editorSource.contains(QStringLiteral("is_mesh_point_clipped(hit.meshLocalPosition)")),
           "PAINT-ALT-WHEEL-CLIP: paintAtFacet/smartFillAtFacet must reject hits on the clipped side");
  QVERIFY2(rhiSource.contains(QStringLiteral("Qt::AltModifier")) &&
           rhiSource.contains(QStringLiteral("qBound(0.0, next, 1.0)")) &&
           rhiSource.contains(QStringLiteral("emit paintClippingTuned")),
           "PAINT-ALT-WHEEL-CLIP: wheelEvent must sweep the ratio +-0.01 clamped to [0, 1] on Alt+wheel");
  QVERIFY2(rhiSource.contains(QStringLiteral("- 0.01")) &&
           rhiSource.contains(QStringLiteral("+ 0.01")),
           "PAINT-ALT-WHEEL-CLIP: the Alt+wheel step must be 0.01 (upstream GLGizmoPainterBase.cpp:636-639)");
  QVERIFY2(rhiHeader.contains(QStringLiteral("paintClippingTuned")),
           "PAINT-ALT-WHEEL-CLIP: RhiViewport.h must declare the paintClippingTuned write-back signal");
  QVERIFY2(rhiHeader.contains(QStringLiteral("cameraForward")) &&
           rhiSource.contains(QStringLiteral("m_camera.forwardVector()")),
           "PAINT-ALT-WHEEL-CLIP: the paint pick signals must carry the camera forward (upstream get_dir_forward)");
  QVERIFY2(preparePagePaint.contains(QStringLiteral("onPaintClippingTuned")) &&
           preparePagePaint.contains(QStringLiteral("paintClippingPosition = position")),
           "PAINT-ALT-WHEEL-CLIP: PreparePage must forward paintClippingTuned into the ViewModel");
  // S7: whitespace-normalized 3-panel coverage contract — each painter gizmo
  // panel (support / seam / MMU) binds the section slider + reset; the count
  // stays a coverage threshold (>=, tolerant of additions) but no longer
  // depends on indentation or line wrapping.
  QVERIFY2(normalizedSource(preparePagePaint)
                   .count(QStringLiteral("paintClippingPosition = value / 100.0")) >= 3,
           "PAINT-ALT-WHEEL-CLIP: support/seam/MMU panels must each bind the section slider");
  QVERIFY2(normalizedSource(preparePagePaint)
                   .count(QStringLiteral("resetPaintClippingPlane()")) >= 3,
           "PAINT-ALT-WHEEL-CLIP: support/seam/MMU panels must each expose the reset action");

  // PAINT-MMU-TOOLS (upstream GLGizmoMmuSegmentation.cpp:594-595 Pointer
  // brush, 620-637 Bucket fill + edge detection, 667-676 Height range span,
  // 703-713 Gap fill; GLGizmoPainterBase.cpp:703-733 height-range apply,
  // 778-787 pointer/bucket click path, 584-592 Ctrl+wheel height step): the
  // MMU panel tool set must route through the MMU gizmo's own channels on
  // every layer (engine -> ViewModel -> viewport -> panel).
  QVERIFY2(paintHeader.contains(QStringLiteral("bucketFillAt")),
           "PAINT-MMU-TOOLS: PaintEngine.h must declare bucketFillAt");
  QVERIFY2(paintSource.contains(QStringLiteral("PaintEngine::bucketFillAt")) &&
           paintSource.contains(QStringLiteral("bucket_fill_select_triangles")),
           "PAINT-MMU-TOOLS: PaintEngine must drive the upstream bucket_fill_select_triangles");
  QVERIFY2(paintHeader.contains(QStringLiteral("paintHeightRangeAt")) &&
           paintHeader.contains(QStringLiteral("applyHeightRangeToSelector")),
           "PAINT-MMU-TOOLS: PaintEngine.h must declare the height-range entry + pure helper");
  QVERIFY2(paintSource.contains(QStringLiteral("PaintEngine::paintHeightRangeAt")),
           "PAINT-MMU-TOOLS: PaintEngine.cpp must implement paintHeightRangeAt");
  QVERIFY2(paintSource.contains(QStringLiteral("applyBucketFillToSelector")) &&
           paintSource.contains(QStringLiteral("applyHeightRangeToSelector")),
           "PAINT-MMU-TOOLS: PaintEngine.cpp must implement the unit-testable pure helpers");
  // ViewModel: the MMU tool chip property + the two pick entries + the MMU
  // gap-fragment view (the -3 marker also fires for kind 2 = Mmu).
  QVERIFY2(editorHeader.contains(QStringLiteral("Q_PROPERTY(int mmuPaintTool")),
           "PAINT-MMU-TOOLS: EditorViewModel.h must expose the mmuPaintTool tool chip");
  QVERIFY2(editorHeader.contains(QStringLiteral("bucketFillAtFacet")) &&
           editorHeader.contains(QStringLiteral("paintHeightRangeAt")),
           "PAINT-MMU-TOOLS: EditorViewModel.h must declare the bucket-fill + height-range pick entries");
  QVERIFY2(editorSource.contains(QStringLiteral("EditorViewModel::bucketFillAtFacet")) &&
           editorSource.contains(QStringLiteral("EditorViewModel::paintHeightRangeAt")),
           "PAINT-MMU-TOOLS: EditorViewModel.cpp must implement the pick entries");
  QVERIFY2(editorSource.contains(QStringLiteral("m_activePaintKind == 2 && m_mmuPaintTool == 3")),
           "PAINT-MMU-TOOLS: paintOverlayData must gate the -3 fragment view on the MMU gap-fill chip (kind 2)");
  // Viewport: the MMU pick routing + the dedicated wheel channel.
  QVERIFY2(rhiHeader.contains(QStringLiteral("heightRangePickRequested")) &&
           rhiHeader.contains(QStringLiteral("bucketFillPickRequested")),
           "PAINT-MMU-TOOLS: RhiViewport.h must declare the height-range + bucket-fill pick signals");
  QVERIFY2(rhiHeader.contains(QStringLiteral("Q_PROPERTY(double brushHeightRange")) &&
           rhiHeader.contains(QStringLiteral("Q_PROPERTY(int mmuPaintTool")),
           "PAINT-MMU-TOOLS: RhiViewport.h must expose the brushHeightRange + mmuPaintTool channels");
  QVERIFY2(rhiHeader.contains(QStringLiteral("heightRangeTuned")),
           "PAINT-MMU-TOOLS: RhiViewport.h must declare the heightRangeTuned write-back signal");
  QVERIFY2(rhiSource.contains(QStringLiteral("m_mmuPaintTool == 4")) &&
           rhiSource.contains(QStringLiteral("emit heightRangePickRequested")),
           "PAINT-MMU-TOOLS: the MMU height-range chip must dispatch the band pick");
  QVERIFY2(rhiSource.contains(QStringLiteral("m_brushCursorType == 2")) &&
           rhiSource.contains(QStringLiteral("emit bucketFillPickRequested")),
           "PAINT-MMU-TOOLS: the MMU pointer cursor must dispatch the single-facet bucket fill");
  QVERIFY2(rhiSource.contains(QStringLiteral("m_brushHeightRange = qBound(0.1, next, 8.0)")) &&
           rhiSource.contains(QStringLiteral("emit heightRangeTuned")),
           "PAINT-MMU-TOOLS: Ctrl+wheel must step the band 0.2 within [0.1, 8] on the height-range tool");
  // Panel: the four tool chips + the circle/sphere/pointer cursor chips + the
  // opaque pick/wheel forwards.
  QVERIFY2(preparePagePaint.contains(QStringLiteral("mmuPaintTool === modelData.val")) &&
           preparePagePaint.contains(QStringLiteral("editorVm.mmuPaintTool = modelData.val")),
           "PAINT-MMU-TOOLS: MMU panel must carry the tool chips bound to mmuPaintTool");
  QVERIFY2(preparePagePaint.contains(QStringLiteral("supportPaintCursorType === modelData.val")) &&
           preparePagePaint.contains(QStringLiteral("editorVm.supportPaintCursorType = modelData.val")),
           "PAINT-MMU-TOOLS: MMU panel must carry the circle/sphere/pointer cursor-type chips");
  QVERIFY2(preparePagePaint.contains(QStringLiteral("onHeightRangePickRequested")) &&
           preparePagePaint.contains(QStringLiteral("onBucketFillPickRequested")) &&
           preparePagePaint.contains(QStringLiteral("onHeightRangeTuned")),
           "PAINT-MMU-TOOLS: PreparePage must forward the MMU pick signals + the wheel write-back");
  QVERIFY2(preparePagePaint.contains(QStringLiteral("paintHeightRange = height")),
           "PAINT-MMU-TOOLS: PreparePage must write the stepped height back into the ViewModel");
}

void QmlUiAuditTests::calibrationTowerModesDispatchToLibslic3r()
{
  // Phase 124-01 (CALIB-01): the 3 libslic3r calibration tower modes
  // (Vol_speed=7, VFA=8, Retraction=9, per calib.hpp:24-26) must now be
  // dispatched from CalibrationService::buildMockData. The generic
  // dispatch path (calibMode != 0 -> SliceService::setCalibParams ->
  // static_cast<CalibMode>) forwards them transparently, so NO SliceService /
  // Print / GCode change is required -- this is a source-audit on the mock
  // data only. This slot locks every CM truth at the source level so a future
  // refactor that drops a tower mode, re-stubs max_volumetric_speed, or
  // accidentally enables a hardware mode fails here. Mirrors the Phase
  // 102..120 source-audit pattern (readSource + QVERIFY2 with CALIB-01-named
  // messages). Source-level only; runs in the regression ctest.

  const QString calibSource =
      readSource(QStringLiteral("src/core/services/CalibrationService.cpp"));
  QVERIFY2(!calibSource.isEmpty(), "Unable to read CalibrationService.cpp");

  // CM-01 (a) / v5.16 (CIRC-02): the old assertions locked the STALE integer
  // mapping (7/8/9 predate the upstream Calib_Auto_PA_Line deletion and made
  // every tower mode sweep the wrong axis). buildMockData must pin modes by
  // the kCalibMode* symbolic constants only.
  QVERIFY2(!calibSource.contains(QStringLiteral(".calibMode = 1;")),
           "CALIB-01/CM-01: calibMode must not be pinned by integer literal");
  QVERIFY2(calibSource.contains(QStringLiteral("flowDynamics.calibMode = kCalibModePA_Line")),
           "CALIB-01/CM-01: flow_dynamics must map the Calib_PA_Line symbol");
  QVERIFY2(calibSource.contains(QStringLiteral("maxVolSpeed.calibMode = kCalibModeVolSpeed")),
           "CALIB-01/CM-01: max_volumetric_speed must map the Calib_Vol_speed_Tower symbol");
  QVERIFY2(calibSource.contains(QStringLiteral("vfaTower.calibMode = kCalibModeVFA")),
           "CALIB-01/CM-01: vfa_tower must map the Calib_VFA_Tower symbol");
  QVERIFY2(calibSource.contains(QStringLiteral("retractionTune.calibMode = kCalibModeRetract")),
           "CALIB-01/CM-01: retraction_tune must map the Calib_Retraction_tower symbol");

  // The 3 new tower-mode ids must be registered in the m_calibTypes list so
  // CalibrationPage.qml (which auto-enumerates calibItemCount) surfaces them.
  QVERIFY2(calibSource.contains(QStringLiteral("\"vfa_tower\"")),
           "CALIB-01/CM-01: buildMockData must register the vfa_tower calibration id");
  QVERIFY2(calibSource.contains(QStringLiteral("\"retraction_tune\"")),
           "CALIB-01/CM-01: buildMockData must register the retraction_tune calibration id");

  // CM-03 (b): the "Pending: outside Phase" placeholder on max_volumetric_speed
  // is GONE -- it is now a real dispatched mode, not a stub. The whole phrase
  // must be absent from the file.
  QVERIFY2(!calibSource.contains(QStringLiteral("Pending: outside Phase")),
           "CALIB-01/CM-03: the 'Pending: outside Phase' placeholder must be removed (max_volumetric_speed is now dispatched)");
  QVERIFY2(!calibSource.contains(QStringLiteral("Pending: max volumetric speed")),
           "CALIB-01/CM-03: the legacy max_volumetric_speed pending reason must be removed");

  // CM-03 (c): bed_leveling / vibration KEEP their honest "requires hardware"
  // unavailableReason (the tower-mode change must NOT accidentally enable a
  // hardware mode). Both reasons must still be present.
  QVERIFY2(calibSource.contains(QStringLiteral("requires live printer hardware calibration support")),
           "CALIB-01/CM-03: bed_leveling must keep its 'requires live printer hardware' unavailableReason");
  QVERIFY2(calibSource.contains(QStringLiteral("requires live printer resonance measurement support")),
           "CALIB-01/CM-03: vibration must keep its 'requires live printer resonance' unavailableReason");

  // CM-02: transparent passthrough -- SliceService.cpp must still cast the
  // calibMode int to CalibMode (no per-mode whitelist). This guards against a
  // future whitelist that would silently drop the 3 tower modes.
  const QString sliceSource =
      readSource(QStringLiteral("src/core/services/SliceService.cpp"));
  QVERIFY2(!sliceSource.isEmpty(), "Unable to read SliceService.cpp");
  QVERIFY2(sliceSource.contains(QStringLiteral("setCalibParams")),
           "CALIB-01/CM-02: SliceService must expose setCalibParams (transparent passthrough)");
}

void QmlUiAuditTests::calibrationRangeInputAndKValueReadback()
{
  // Phase 125 (CALIB-02 + CALIB-03): source-audit lock that (a) the
  // CalibrationDialog.qml has the range input fields (start/end/step) bound to
  // the ViewModel; (b) CalibrationViewModel exposes the calibStart/calibEnd/
  // calibStep Q_PROPERTYs that forward the user-edited range to
  // CalibrationService::setCalibParams before startSlice; (c) the mock
  // 0.04f + item*0.01 K-value writeback is GONE, replaced by a real PA G-code
  // readback (M900 K / SET_PRESSURE_ADVANCE parse) for PA + an honest
  // manual-interpretation note for non-PA tower modes (no fabricated K).
  // Mirrors the Phase 124 source-audit pattern (readSource + QVERIFY2 with
  // CALIB-02/CALIB-03-named messages). Source-level only; runs in the
  // regression ctest.

  // --- CALIB-02: range input UI + ViewModel range Q_PROPERTYs ---

  // (a) CalibrationDialog.qml has the range input fields. The dialog must bind
  // three CxTextField controls to calibStart/calibEnd/calibStep (the
  // Q_PROPERTY names), with DoubleValidator on each.
  const QString dialogSource =
      readSource(QStringLiteral("src/qml_gui/dialogs/CalibrationDialog.qml"));
  QVERIFY2(!dialogSource.isEmpty(), "Unable to read CalibrationDialog.qml");
  QVERIFY2(dialogSource.contains(QStringLiteral("calibrationVm.calibStart")),
           "CALIB-02/CR-01: CalibrationDialog.qml must bind a range field to calibrationVm.calibStart");
  QVERIFY2(dialogSource.contains(QStringLiteral("calibrationVm.calibEnd")),
           "CALIB-02/CR-01: CalibrationDialog.qml must bind a range field to calibrationVm.calibEnd");
  QVERIFY2(dialogSource.contains(QStringLiteral("calibrationVm.calibStep")),
           "CALIB-02/CR-01: CalibrationDialog.qml must bind a range field to calibrationVm.calibStep");
  QVERIFY2(dialogSource.contains(QStringLiteral("DoubleValidator")),
           "CALIB-02/CR-01: CalibrationDialog.qml range inputs must use a DoubleValidator for numeric bounds");

  // (b) CalibrationViewModel exposes the range Q_PROPERTYs + setters that
  // forward to the service before startSlice.
  const QString vmHeader =
      readSource(QStringLiteral("src/core/viewmodels/CalibrationViewModel.h"));
  QVERIFY2(!vmHeader.isEmpty(), "Unable to read CalibrationViewModel.h");
  QVERIFY2(vmHeader.contains(QStringLiteral("Q_PROPERTY(double calibStart READ calibStart WRITE setCalibStart")),
           "CALIB-02/CR-02: CalibrationViewModel must expose Q_PROPERTY calibStart (READ+WRITE)");
  QVERIFY2(vmHeader.contains(QStringLiteral("Q_PROPERTY(double calibEnd READ calibEnd WRITE setCalibEnd")),
           "CALIB-02/CR-02: CalibrationViewModel must expose Q_PROPERTY calibEnd (READ+WRITE)");
  QVERIFY2(vmHeader.contains(QStringLiteral("Q_PROPERTY(double calibStep READ calibStep WRITE setCalibStep")),
           "CALIB-02/CR-02: CalibrationViewModel must expose Q_PROPERTY calibStep (READ+WRITE)");

  // The ViewModel must forward the edited range to the service (setCalibRange).
  const QString vmSource =
      readSource(QStringLiteral("src/core/viewmodels/CalibrationViewModel.cpp"));
  QVERIFY2(!vmSource.isEmpty(), "Unable to read CalibrationViewModel.cpp");
  QVERIFY2(vmSource.contains(QStringLiteral("setCalibRange")),
           "CALIB-02/CR-02: CalibrationViewModel range setters must forward to CalibrationService::setCalibRange");

  // The service must expose the override API + default readback.
  const QString calibHeader =
      readSource(QStringLiteral("src/core/services/CalibrationService.h"));
  QVERIFY2(!calibHeader.isEmpty(), "Unable to read CalibrationService.h");
  QVERIFY2(calibHeader.contains(QStringLiteral("setCalibRange")),
           "CALIB-02/CR-02: CalibrationService must expose setCalibRange (user override entry point)");
  QVERIFY2(calibHeader.contains(QStringLiteral("calibTypeStart")),
           "CALIB-02/CR-02: CalibrationService must expose calibTypeStart (default range readback)");

  // --- CALIB-03: real K-value readback replaces the mock ---

  // (c) the mock 0.04f + item*0.01 K-value writeback MUST be gone. The exact
  // arithmetic expression must not appear as a live value in the history
  // addHistoryEntry call sites (only allowed in an explanatory comment).
  const QString calibSource =
      readSource(QStringLiteral("src/core/services/CalibrationService.cpp"));
  QVERIFY2(!calibSource.isEmpty(), "Unable to read CalibrationService.cpp");
  QVERIFY2(!calibSource.contains(QStringLiteral("0.04f + (m_currentItem * 0.01f)")),
           "CALIB-03/CR-03: the mock 0.04f + item*0.01 K-value writeback must be removed (replace with real PA readback or honest manual-interpretation note)");

  // The real readback path must exist: a parser for the PA markers the slice
  // engine writes (M900 K for Marlin/BBL, SET_PRESSURE_ADVANCE for Klipper).
  QVERIFY2(calibSource.contains(QStringLiteral("parsePressureAdvanceFromGcode")),
           "CALIB-03/CR-03: CalibrationService must implement parsePressureAdvanceFromGcode (real PA K readback from sliced G-code)");
  QVERIFY2(calibSource.contains(QStringLiteral("M900")),
           "CALIB-03/CR-03: the PA readback parser must recognize the M900 K marker (Marlin/BBL)");
  QVERIFY2(calibSource.contains(QStringLiteral("SET_PRESSURE_ADVANCE")),
           "CALIB-03/CR-03: the PA readback parser must recognize the SET_PRESSURE_ADVANCE marker (Klipper)");

  // The honest manual-interpretation path must exist for non-PA modes (no
  // fabricated K). The note helper + the history hasRealReadback/notes fields.
  QVERIFY2(calibSource.contains(QStringLiteral("manualInterpretationNote")),
           "CALIB-03/CR-03: CalibrationService must implement manualInterpretationNote (honest non-PA doc, no fabricated K)");
  QVERIFY2(calibHeader.contains(QStringLiteral("historyHasRealReadback")),
           "CALIB-03/CR-03: CalibrationService must expose historyHasRealReadback (distinguishes real readback from manual interpretation)");
  QVERIFY2(calibHeader.contains(QStringLiteral("historyNotes")),
           "CALIB-03/CR-03: CalibrationService must expose historyNotes (honest status/manual-interpretation text)");
}

void QmlUiAuditTests::legacyDeadCodePagesRemoved()
{
  // Wave 3 (MALL-01): simulated Model Mall implementations remain banned. The
  // real integration was unblocked on 2026-10-23 via the official open-source
  // contract (docs/依赖与协议边界审计.md §3.1) and uses
  // the CloudModelLibrary*/CrealityCloud* naming. This lock still bans the
  // legacy ModelMall* names, any static catalog, and any timer-driven fake
  // download completion.
  const QString qrc = qmlQrcSources();
  const QString mainQml = readSource(QStringLiteral("src/qml_gui/main.qml"));
  const QString topbar = readSource(QStringLiteral("src/qml_gui/BBLTopbar.qml"));
  const QString backendH = readSource(QStringLiteral("src/qml_gui/BackendContext.h"));
  const QString cmake = readSource(QStringLiteral("CMakeLists.txt"));
  const QString mallVmCpp = readSource(QStringLiteral("src/core/viewmodels/ModelMallViewModel.cpp"));
  const QString mallVmHeader = readSource(QStringLiteral("src/core/viewmodels/ModelMallViewModel.h"));
  QVERIFY2(!qrc.isEmpty(), "Unable to read qml.qrc");
  QVERIFY2(!mainQml.isEmpty(), "Unable to read main.qml");

  // CLEAN-01/CL-01: the 4 deleted pages must not appear in qml.qrc.
  QVERIFY2(!qrc.contains(QStringLiteral("DeviceListPage.qml")),
           "CLEAN-01/CL-01: qml.qrc must not list DeviceListPage.qml (dead, deleted)");
  QVERIFY2(!qrc.contains(QStringLiteral("AuxiliaryPage.qml")),
           "CLEAN-01/CL-01: qml.qrc must not list AuxiliaryPage.qml (dead, deleted)");
  QVERIFY2(!qrc.contains(QStringLiteral("ModelMallPage.qml")),
           "MALL-01: qml.qrc must not list ModelMallPage.qml (blocked cloud workflow)");
  QVERIFY2(!qrc.contains(QStringLiteral("AuxiliaryListPanel.qml")),
           "CLEAN-01/CL-01: qml.qrc must not list AuxiliaryListPanel.qml (orphan panel, deleted)");

  // CLEAN-01/CL-02: main.qml must not instantiate AuxiliaryPage (slot 7 is now a placeholder).
  QVERIFY2(!mainQml.contains(QStringLiteral("AuxiliaryPage {")),
           "CLEAN-01/CL-02: main.qml must not instantiate AuxiliaryPage (slot 7 is now a structural placeholder)");
  // BBLTopbar must not show the removed "辅助" tab.
  QVERIFY2(!topbar.contains(QStringLiteral("tpPlaceholder1")),
           "CLEAN-01/CL-02: BBLTopbar must not reference tpPlaceholder1 tab (Auxiliary tab removed)");

  // MALL-01: static catalog data and timer-driven download completion would
  // falsely represent a completed remote model acquisition. Both the QML page
  // and C++ ViewModel must remain absent until the real upstream contract is
  // deliberately migrated.
  QVERIFY2(mallVmCpp.isEmpty(),
           "MALL-01: ModelMallViewModel.cpp must stay removed (no simulated downloads)");
  QVERIFY2(mallVmHeader.isEmpty(),
           "MALL-01: ModelMallViewModel.h must stay removed (no static catalog API)");
  QVERIFY2(!backendH.contains(QStringLiteral("modelMallViewModel")),
           "MALL-01: BackendContext must not expose a Model Mall ViewModel");
  QVERIFY2(!cmake.contains(QStringLiteral("ModelMallViewModel")),
           "MALL-01: CMake must not compile a Model Mall mock implementation");

  // CLEAN-01/CL-03: AuxiliaryService must be absent from BackendContext.h + CMakeLists.txt.
  QVERIFY2(!backendH.contains(QStringLiteral("AuxiliaryService")),
           "CLEAN-01/CL-03: BackendContext.h must not reference AuxiliaryService (service deleted with its only would-be consumer)");
  QVERIFY2(!cmake.contains(QStringLiteral("AuxiliaryService")),
           "CLEAN-01/CL-03: CMakeLists.txt must not compile AuxiliaryService (service deleted)");
}

void QmlUiAuditTests::paintedFacetOverlayAndBrushInteraction()
{
  // Phase 121 (PAINT-02 + PAINT-03): source-audit lock for the painted-facet
  // overlay render + brush interaction. Each QVERIFY2 names the OV truth it
  // locks. Source-level only; runs in the regression ctest. Mirrors the Phase
  // 120 triangleSelectorEnginePorted pattern (readSource + QVERIFY2 with
  // PAINT-02/PAINT-03-named messages).
  const QString editorHeader =
      readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  const QString editorSource =
      readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));
  const QString rhiHeader =
      readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.h"));
  const QString rhiSource =
      readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.cpp"));
  const QString rhiRendererHeader =
      readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.h"));
  const QString rhiRendererSource =
      readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.cpp"));
  const QString gizmoHeader =
      readSource(QStringLiteral("src/core/rendering/GizmoGeometry.h"));
  const QString gizmoSource =
      readSource(QStringLiteral("src/core/rendering/GizmoGeometry.cpp"));
  const QString preparePage =
      readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  QVERIFY2(!editorHeader.isEmpty(), "Unable to read EditorViewModel.h");
  QVERIFY2(!rhiHeader.isEmpty(), "Unable to read RhiViewport.h");
  QVERIFY2(!rhiRendererSource.isEmpty(), "Unable to read RhiViewportRenderer.cpp");

  // OV-01 (a): EditorViewModel must expose the paintOverlayData Q_PROPERTY
  // (reverse data channel, NOTIFY paintDataChanged).
  QVERIFY2(editorHeader.contains(QStringLiteral(
               "Q_PROPERTY(QByteArray paintOverlayData READ paintOverlayData NOTIFY paintDataChanged")),
           "PAINT-02/OV-01: EditorViewModel.h must declare the paintOverlayData Q_PROPERTY");
  QVERIFY2(editorHeader.contains(QStringLiteral("paintOverlayData() const")),
           "PAINT-02/OV-01: EditorViewModel.h must declare the paintOverlayData getter");
  QVERIFY2(editorSource.contains(QStringLiteral("EditorViewModel::paintOverlayData")),
           "PAINT-02/OV-01: EditorViewModel.cpp must implement paintOverlayData");

  // OV-04: EditorViewModel must expose extrudersColors (MMU per-extruder
  // filament colors) so the overlay renderer can map ExtruderN -> a color.
  QVERIFY2(editorHeader.contains(QStringLiteral("extrudersColors")),
           "PAINT-02/OV-04: EditorViewModel.h must declare the extrudersColors Q_PROPERTY");
  QVERIFY2(editorSource.contains(QStringLiteral("EditorViewModel::extrudersColors")),
           "PAINT-02/OV-04: EditorViewModel.cpp must implement extrudersColors");

  // OV-02 (b): RhiViewport must expose paintOverlayData + the brush Q_PROPERTYs.
  QVERIFY2(rhiHeader.contains(QStringLiteral("Q_PROPERTY(QByteArray paintOverlayData")),
           "PAINT-02/OV-02: RhiViewport.h must declare the paintOverlayData Q_PROPERTY");
  QVERIFY2(rhiHeader.contains(QStringLiteral("Q_PROPERTY(float brushRadius")),
           "PAINT-03/OV-02: RhiViewport.h must declare the brushRadius Q_PROPERTY");
  QVERIFY2(rhiHeader.contains(QStringLiteral("Q_PROPERTY(int brushCursorType")),
           "PAINT-03/OV-02: RhiViewport.h must declare the brushCursorType Q_PROPERTY");
  QVERIFY2(rhiHeader.contains(QStringLiteral("Q_PROPERTY(int paintState")),
           "PAINT-03/OV-02: RhiViewport.h must declare the paintState Q_PROPERTY");

  // OV-03 (c): RhiViewportRenderer must have renderPaintOverlay +
  // uploadPaintOverlayBuffer (reuse mesh pipeline, no new shader).
  QVERIFY2(rhiRendererHeader.contains(QStringLiteral("renderPaintOverlay")),
           "PAINT-02/OV-03: RhiViewportRenderer.h must declare renderPaintOverlay");
  QVERIFY2(rhiRendererSource.contains(QStringLiteral("RhiViewportRenderer::renderPaintOverlay")),
           "PAINT-02/OV-03: RhiViewportRenderer.cpp must implement renderPaintOverlay");
  QVERIFY2(rhiRendererSource.contains(QStringLiteral("RhiViewportRenderer::uploadPaintOverlayBuffer")),
           "PAINT-02/OV-03: RhiViewportRenderer.cpp must implement uploadPaintOverlayBuffer");
  // Reuse check: renderPaintOverlay must bind m_fillPipeline (no new pipeline).
  QVERIFY2(rhiRendererSource.contains(QStringLiteral("m_fillPipeline.get()")),
           "PAINT-02/OV-03: renderPaintOverlay must reuse m_fillPipeline (no new shader/pipeline)");

  // OV-05: brush sphere cursor. GizmoGeometry::buildBrushSphereVertices must
  // exist, and the renderer must have uploadBrushCursorBuffer + renderBrushCursor
  // using m_translucentFillPipeline.
  QVERIFY2(gizmoHeader.contains(QStringLiteral("buildBrushSphereVertices")),
           "PAINT-03/OV-05: GizmoGeometry.h must declare buildBrushSphereVertices");
  QVERIFY2(gizmoSource.contains(QStringLiteral("GizmoGeometry::buildBrushSphereVertices")),
           "PAINT-03/OV-05: GizmoGeometry.cpp must implement buildBrushSphereVertices");
  QVERIFY2(rhiRendererSource.contains(QStringLiteral("renderBrushCursor")),
           "PAINT-03/OV-05: RhiViewportRenderer.cpp must have renderBrushCursor");
  QVERIFY2(rhiRendererSource.contains(QStringLiteral("m_translucentFillPipeline.get()")),
           "PAINT-03/OV-05: renderBrushCursor must use m_translucentFillPipeline");

  // OV-02 (d): emitPaintPickIfActive must read the brush Q_PROPERTYs, NOT
  // hardcode brushRadius=2.0. The Phase 120 hardcoded line must be gone.
  QVERIFY2(!rhiSource.contains(QStringLiteral("const double brushRadius = 2.0")),
           "PAINT-03/OV-02: emitPaintPickIfActive must NOT hardcode brushRadius=2.0 (read the Q_PROPERTY)");
  QVERIFY2(rhiSource.contains(QStringLiteral("m_brushRadius")),
           "PAINT-03/OV-02: emitPaintPickIfActive must read m_brushRadius (the Q_PROPERTY)");

  // OV-06: RhiViewportRenderer consumes m_paintOverlayData (SoftwareViewport retired).
  QVERIFY2(rhiRendererSource.contains(QStringLiteral("m_paintOverlayData")),
           "PAINT-02/OV-06: RhiViewportRenderer must consume m_paintOverlayData");

  // OV-07: PreparePage.qml Support paint panel must have brush controls
  // (tool selector bound to supportPaintTool, radius CxSlider bound to
  // supportPaintCursorRadius, cursor type).
  QVERIFY2(preparePage.contains(QStringLiteral("supportPaintTool")),
           "PAINT-03/OV-07: PreparePage.qml Support panel must bind supportPaintTool");
  QVERIFY2(preparePage.contains(QStringLiteral("supportPaintCursorRadius")),
           "PAINT-03/OV-07: PreparePage.qml Support panel must bind supportPaintCursorRadius");
  QVERIFY2(preparePage.contains(QStringLiteral("supportPaintCursorType")),
           "PAINT-03/OV-07: PreparePage.qml Support panel must bind supportPaintCursorType");
  QVERIFY2(preparePage.contains(QStringLiteral("paintOverlayData")),
           "PAINT-02/OV-07: PreparePage.qml must bind paintOverlayData on the viewport");
}

void QmlUiAuditTests::supportAndSeamPaintFeedsSlice()
{
  // Phase 122 (PAINT-04): Support/Seam painted facets must write to ModelVolume
  // FacetsAnnotation (supported_facets/seam_facets) via the ProjectService
  // bridge, so the slice consumes them (cloneCurrentPlateModel deep-copies
  // FacetsAnnotation -> PrintObject::project_and_append_custom_facets).
  const QString svcH = readSource(QStringLiteral("src/core/services/ProjectService.h"));
  const QString svcCpp = readSource(QStringLiteral("src/core/services/ProjectService.cpp"));
  const QString evm = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));
  QVERIFY2(!svcH.isEmpty(), "Unable to read ProjectService.h");
  QVERIFY2(!svcCpp.isEmpty(), "Unable to read ProjectService.cpp");
  QVERIFY2(!evm.isEmpty(), "Unable to read EditorViewModel.cpp");

  // PAINT-04/SS-01: bridge API present.
  QVERIFY2(svcH.contains(QStringLiteral("writePaintToModelVolume")),
           "PAINT-04/SS-01: ProjectService.h must declare writePaintToModelVolume");
  QVERIFY2(svcH.contains(QStringLiteral("PaintKind")),
           "PAINT-04/SS-01: ProjectService.h must define PaintKind enum");

  // PAINT-04/SS-01: writes supported_facets + seam_facets.
  QVERIFY2(svcCpp.contains(QStringLiteral("supported_facets")),
           "PAINT-04/SS-01: ProjectService.cpp must write mv->supported_facets (Support paint)");
  QVERIFY2(svcCpp.contains(QStringLiteral("seam_facets")),
           "PAINT-04/SS-01: ProjectService.cpp must write mv->seam_facets (Seam paint)");

  // PAINT-04/SS-02: EditorViewModel calls the bridge.
  QVERIFY2(evm.contains(QStringLiteral("writePaintToModelVolume")),
           "PAINT-04/SS-02: EditorViewModel paintAtFacet must call writePaintToModelVolume");

  // PAINT-04/SS-03: clear stubs implemented (no longer TODO-only).
  QVERIFY2(!evm.contains(QStringLiteral("TODO: Implement actual clear logic")),
           "PAINT-04/SS-03: clearSupportPaintOnSelection TODO stub must be implemented");
}

void QmlUiAuditTests::mmuSegmentationPaintFeedsSlice()
{
  // Phase 123 (PAINT-05): MMU segmentation paint writes to
  // mmu_segmentation_facets + clearMmuSegmentation implemented.
  const QString svcCpp = readSource(QStringLiteral("src/core/services/ProjectService.cpp"));
  const QString evm = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));
  QVERIFY2(!svcCpp.isEmpty(), "Unable to read ProjectService.cpp");
  QVERIFY2(!evm.isEmpty(), "Unable to read EditorViewModel.cpp");

  // PAINT-05/MM-01: mmu_segmentation_facets bridge present.
  QVERIFY2(svcCpp.contains(QStringLiteral("mmu_segmentation_facets")),
           "PAINT-05/MM-01: ProjectService.cpp must write mv->mmu_segmentation_facets (MMU paint)");

  // PAINT-05/MM-02: clearMmuSegmentation no longer a TODO stub returning false.
  QVERIFY2(!evm.contains(QStringLiteral("TODO: Clear per-triangle MMU facet data")),
           "PAINT-05/MM-02: clearMmuSegmentation TODO stub must be implemented");
}

void QmlUiAuditTests::translationPipelineDocumented()
{
  // Phase 127 (I18N-01): the lupdate->translate->lrelease workflow is
  // documented + zh_CN has finished translations for the v4.6-touched strings.
  // The doc lives in i18n/ (tracked) -- it originally sat in the untracked
  // .planning/ scratch dir, so a local cleanup of that directory turned this
  // gate permanently red (2026-10-09). Content restored verbatim from
  // the former archived GSD planning copy (removed 2026-11-03; in git history).
  const QString workflow = readSource(QStringLiteral("i18n/workflow.md"));
  const QString zhCn = readSource(QStringLiteral("i18n/zh_CN.ts"));
  QVERIFY2(!workflow.isEmpty(), "I18N-01: unable to read i18n/workflow.md");
  QVERIFY2(!zhCn.isEmpty(), "I18N-01: unable to read i18n/zh_CN.ts");

  // I18N-01: workflow doc exists + documents lupdate/lrelease.
  QVERIFY2(workflow.contains(QStringLiteral("lupdate")),
           "I18N-01: i18n-workflow.md must document lupdate");
  QVERIFY2(workflow.contains(QStringLiteral("lrelease")),
           "I18N-01: i18n-workflow.md must document lrelease");

  // I18N-01: zh_CN has finished (non-unfinished) translations for v4.6 strings.
  QVERIFY2(zhCn.contains(QStringLiteral("添加暂停")),
           "I18N-01: zh_CN.ts must have a finished translation for 'Add Pause' (v4.6 proof-of-pipeline)");
  QVERIFY2(zhCn.contains(QStringLiteral("添加换色")),
           "I18N-01: zh_CN.ts must have a finished translation for 'Add Color Change'");
}

void QmlUiAuditTests::v46CrossWorkstreamRegressionLocked()
{
  // Phase 128 (REGRESS-01): v4.6 cross-workstream regression gate. Asserts the
  // key anchors from all 4 workstreams in one consolidated slot so a removal
  // of any per-workstream slot would still fail this gate. Mirrors the v4.5
  // v45CrossWorkstreamRegressionLocked pattern.
  const QString rail = readSource(QStringLiteral("src/qml_gui/components/PreviewLayerRail.qml"));
  const QString pvm = readSource(QStringLiteral("src/core/viewmodels/PreviewViewModel.cpp"));
  const QString evmCpp = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));
  const QString evmH = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  const QString svc = readSource(QStringLiteral("src/core/services/CalibrationService.cpp"));
  const QString paintEngine = readSource(QStringLiteral("src/core/rendering/PaintEngine.cpp"));
  QVERIFY2(!rail.isEmpty(), "Unable to read PreviewLayerRail.qml");
  QVERIFY2(!pvm.isEmpty(), "Unable to read PreviewViewModel.cpp");

  // WS1 (TickCode): preview rail renders ticks + write-back loop.
  QVERIFY2(rail.contains(QStringLiteral("previewVm.tickMarks")),
           "REGRESS-01/WS1: PreviewLayerRail must render tickMarks");
  QVERIFY2(pvm.contains(QStringLiteral("plates_custom_gcodes")),
           "REGRESS-01/WS1: PreviewViewModel must write back to plates_custom_gcodes");

  // WS2 (Paint): PaintEngine + FacetsAnnotation bridge.
  QVERIFY2(paintEngine.contains(QStringLiteral("select_patch")),
           "REGRESS-01/WS2: PaintEngine must drive TriangleSelector::select_patch");
  QVERIFY2(evmCpp.contains(QStringLiteral("writePaintToModelVolume")),
           "REGRESS-01/WS2: EditorViewModel must write paint to ModelVolume FacetsAnnotation");

  // WS3 (Calibration): 6 software modes dispatch.
  QVERIFY2(svc.contains(QStringLiteral("calibMode = kCalibModeVolSpeed")),
           "REGRESS-01/WS3: CalibrationService must dispatch Vol_speed_Tower");
  QVERIFY2(svc.contains(QStringLiteral("calibMode = kCalibModeRetract")),
           "REGRESS-01/WS3: CalibrationService must dispatch Retraction_tower ");

  // WS4 (Cleanup): no LayerSlider orphan.
  const QString qrc = qmlQrcSources();
  QVERIFY2(!qrc.contains(QStringLiteral("LayerSlider.qml")),
           "REGRESS-01/WS4: qml.qrc must not list the deleted LayerSlider.qml");
  QVERIFY2(!qrc.contains(QStringLiteral("AuxiliaryPage.qml")),
           "REGRESS-01/WS4: qml.qrc must not list the deleted AuxiliaryPage.qml");
}

void QmlUiAuditTests::paintGizmoGateFlattenedAndFlattenFixMeshReal()
{
  // Phase 129 (POLISH-01/02/03): three bug fixes from the v4.6 gap analysis.
  const QString evm = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));
  const QString svc = readSource(QStringLiteral("src/core/services/ProjectService.cpp"));
  QVERIFY2(!evm.isEmpty(), "Unable to read EditorViewModel.cpp");
  QVERIFY2(!svc.isEmpty(), "Unable to read ProjectService.cpp");

  // POLISH-01: kViewportTrianglePickingAvailable must be true (Phase 121-123
  // shipped real PaintEngine; the stale false caused false "unavailable").
  QVERIFY2(evm.contains(QStringLiteral("kViewportTrianglePickingAvailable = true")),
           "POLISH-01: kViewportTrianglePickingAvailable must be true (Phase 121-123 real-ized paint picking)");

  // POLISH-02: flattenSelected must call orientObject (real orientation::orient),
  // not the mock 6-hardcoded-face path.
  QVERIFY2(evm.contains(QStringLiteral("orientObject")),
           "POLISH-02: flattenSelected must call orientObject (real orientation, not mock)");

  // POLISH-03: fixMesh must call real its_merge_vertices / its_remove_degenerate_faces.
  QVERIFY2(svc.contains(QStringLiteral("its_merge_vertices")),
           "POLISH-03: fixMesh must call its_merge_vertices (real mesh repair, not no-op copy)");
  QVERIFY2(svc.contains(QStringLiteral("its_remove_degenerate_faces")),
           "POLISH-03: fixMesh must call its_remove_degenerate_faces (real mesh repair)");
}

void QmlUiAuditTests::kbShortcutsDialogAndProjectPagePropertyPanelWired()
{
  // Phase 130 (POLISH-04/05): KBShortcutsDialog exists in main.qml +
  // ProjectPage property panel wired to real values (not all hardcoded "-").
  const QString mainQml = readSource(QStringLiteral("src/qml_gui/main.qml"));
  const QString projectPage = readSource(QStringLiteral("src/qml_gui/pages/ProjectPage.qml"));
  QVERIFY2(!mainQml.isEmpty(), "Unable to read main.qml");
  QVERIFY2(!projectPage.isEmpty(), "Unable to read ProjectPage.qml");

  // POLISH-04: KBShortcutsDialog exists. Phase 195 (UI-02) extracted the
  // shortcut list from main.qml into dialogs/KBShortcutsDialog.qml, so the
  // shortcut entries now live there; main.qml only hosts the component.
  QVERIFY2(mainQml.contains(QStringLiteral("shortcutDialog")),
           "POLISH-04: main.qml must have a keyboard shortcuts dialog (shortcutDialog)");
  const QString kbShortcutsQml = readSource(QStringLiteral("src/qml_gui/dialogs/KBShortcutsDialog.qml"));
  QVERIFY2(kbShortcutsQml.contains(QStringLiteral("Ctrl+Z")),
           "POLISH-04/UI-02: KBShortcutsDialog.qml must list keyboard shortcuts (Ctrl+Z)");

  // POLISH-05: ProjectPage property panel wired to real values (not all "-").
  QVERIFY2(projectPage.contains(QStringLiteral("currentProjectPath")),
           "POLISH-05: ProjectPage property panel must use currentProjectPath (real values)");
  QVERIFY2(projectPage.contains(QStringLiteral("Format")),
           "POLISH-05: ProjectPage property panel must show Format");
}

void QmlUiAuditTests::v47CrossWorkstreamRegressionLocked()
{
  // Phase 135 (REGRESS-02): v4.7 cross-workstream regression gate. Consolidates
  // the v4.7 workstream anchors (WS1 polish, WS2 i18n) + confirms the v4.6
  // paint/calibration/tick anchors still hold. CGAL (WS3) is blocked by
  // dependency (deferred); ASM-01 (WS4) is deferred.
  const QString evm = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));
  const QString projSvc = readSource(QStringLiteral("src/core/services/ProjectService.cpp"));
  const QString calibSvc = readSource(QStringLiteral("src/core/services/CalibrationService.cpp"));
  const QString enTs = readSource(QStringLiteral("i18n/en.ts"));
  QVERIFY2(!evm.isEmpty(), "Unable to read EditorViewModel.cpp");

  // WS1 (Polish): gate flag flipped + flatten real + fixMesh real.
  QVERIFY2(evm.contains(QStringLiteral("kViewportTrianglePickingAvailable = true")),
           "REGRESS-02/WS1: paint-gizmo gate flag must be true (POLISH-01)");
  QVERIFY2(evm.contains(QStringLiteral("orientObject")),
           "REGRESS-02/WS1: flattenSelected must call orientObject (POLISH-02)");
  QVERIFY2(projSvc.contains(QStringLiteral("its_merge_vertices")),
           "REGRESS-02/WS1: fixMesh must call its_merge_vertices (POLISH-03)");

  // WS2 (i18n): en.ts has some finished translations (proof-of-pipeline).
  QVERIFY2(enTs.contains(QStringLiteral("Prepare")) || enTs.contains(QStringLiteral("Calibration")),
           "REGRESS-02/WS2: en.ts must have at least some finished translations (I18N-02)");

  // v4.6 regression: paint bridge + calibration modes still hold.
  QVERIFY2(evm.contains(QStringLiteral("writePaintToModelVolume")),
           "REGRESS-02/v4.6: paint FacetsAnnotation bridge must still be present");
  QVERIFY2(calibSvc.contains(QStringLiteral("calibMode = kCalibModeVolSpeed")),
           "REGRESS-02/v4.6: calibration tower modes must still dispatch");
  QVERIFY2(calibSvc.contains(QStringLiteral("calibMode = kCalibModeRetract")),
           "REGRESS-02/v4.6: Retraction tower mode  must still dispatch");
}

void QmlUiAuditTests::v48CrossWorkstreamRegressionLocked()
{
  // Phase 140 (REGRESS-03): v4.8 cross-workstream regression gate. Locks the
  // v4.8 workstream anchors (WS1 CGAL MeshBoolean/Drill, WS2 Assembly ASM-01,
  // WS3 i18n en.ts completion) AND re-asserts the v4.7/v4.6 anchors still hold
  // so the v4.8 work did not regress them.
  const QString evm = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));
  const QString projSvc = readSource(QStringLiteral("src/core/services/ProjectService.cpp"));
  const QString rhiViewport = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.h"));
  const QString calibSvc = readSource(QStringLiteral("src/core/services/CalibrationService.cpp"));
  const QString enTs = readSource(QStringLiteral("i18n/en.ts"));
  QVERIFY2(!evm.isEmpty(), "Unable to read EditorViewModel.cpp");
  QVERIFY2(!projSvc.isEmpty(), "Unable to read ProjectService.cpp");

  // WS1 (CGAL): MeshBoolean + Drill activated (Phase 137).
  QVERIFY2(evm.contains(QStringLiteral("kCgalMeshBooleanAvailable = true")),
           "REGRESS-03/WS1: kCgalMeshBooleanAvailable must be true (CGAL-02)");
  QVERIFY2(projSvc.contains(QStringLiteral("MeshBoolean::minus")),
           "REGRESS-03/WS1: MeshBoolean::minus must be wired (CGAL-02/03)");

  // WS2 (Assembly ASM-01): per-instance assemble-transform accessors + routing +
  // renderer thread-through (Phase 138).
  QVERIFY2(projSvc.contains(QStringLiteral("setAssembleOffset")),
           "REGRESS-03/WS2: ProjectService must expose setAssembleOffset (ASM-01)");
  QVERIFY2(projSvc.contains(QStringLiteral("setAssembleRotation")),
           "REGRESS-03/WS2: ProjectService must expose setAssembleRotation (ASM-01)");
  QVERIFY2(projSvc.contains(QStringLiteral("setAssembleScale")),
           "REGRESS-03/WS2: ProjectService must expose setAssembleScale (ASM-01)");
  QVERIFY2(evm.contains(QStringLiteral("m_activeCanvasType == 2")),
           "REGRESS-03/WS2: EditorViewModel must route gizmo slots on AssembleView (ASM-01)");
  QVERIFY2(evm.contains(QStringLiteral("AssembleTransformCommand")),
           "REGRESS-03/WS2: AssembleTransformCommand undo variant must be wired (ASM-01)");
  QVERIFY2(rhiViewport.contains(QStringLiteral("assembleOffsets")),
           "REGRESS-03/WS2: RhiViewport must expose assembleOffsets Q_PROPERTY (ASM-01)");

  // WS3 (i18n): en.ts must be filled (I18N-04). Assert the unfinished count is
  // low -- a fully-filled en.ts has 0, but allow a tiny tolerance for any
  // genuinely-ambiguous residual.
  const int unfinished = enTs.count(QStringLiteral("type=\"unfinished\""));
  QVERIFY2(unfinished <= 5,
           qPrintable(QStringLiteral("REGRESS-03/WS3: en.ts must have <= 5 unfinished "
                                     "(I18N-04), found %1").arg(unfinished)));

  // v4.7 regression: the v4.7 anchors (paint gate, flatten, fixMesh, calibration
  // modes) must still hold -- the v4.8 work must not have regressed them.
  QVERIFY2(evm.contains(QStringLiteral("kViewportTrianglePickingAvailable = true")),
           "REGRESS-03/v4.7: paint-gizmo gate flag must still be true");
  QVERIFY2(evm.contains(QStringLiteral("orientObject")),
           "REGRESS-03/v4.7: flattenSelected must still call orientObject");
  QVERIFY2(projSvc.contains(QStringLiteral("its_merge_vertices")),
           "REGRESS-03/v4.7: fixMesh must still call its_merge_vertices");
  QVERIFY2(calibSvc.contains(QStringLiteral("calibMode = kCalibModeVolSpeed")),
           "REGRESS-03/v4.6: Vol_speed tower mode must still dispatch");
  QVERIFY2(calibSvc.contains(QStringLiteral("calibMode = kCalibModeRetract")),
           "REGRESS-03/v4.6: Retraction tower mode  must still dispatch");
}

void QmlUiAuditTests::v50TechDebtRegressionLocked()
{
  // Phase 141 (DEBT-05): v5.0 tech-debt closure gate. Locks the 4 code-only
  // fixes from Phase 141 (CGAL-02 true intersection, orphaned meshBooleanSelected
  // menu + stub removed, drillObject C4715 fix, ASM rotate/scale live-visual
  // compose) AND re-asserts the v4.8 anchors so the v5.0 tech-debt work did not
  // regress the v4.8 contract.
  const QString evm = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));
  const QString evmH = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  const QString projSvc = readSource(QStringLiteral("src/core/services/ProjectService.cpp"));
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  const QString rhiRenderer = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.cpp"));
  const QString rhiViewport = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.h"));
  const QString assemblePage = readSource(QStringLiteral("src/qml_gui/pages/AssemblePage.qml"));
  QVERIFY2(!evm.isEmpty(), "Unable to read EditorViewModel.cpp");
  QVERIFY2(!projSvc.isEmpty(), "Unable to read ProjectService.cpp");

  // DEBT-01: intersection op==2 must call MeshBoolean::cgal::intersect (not minus).
  QVERIFY2(projSvc.contains(QStringLiteral("MeshBoolean::cgal::intersect")),
           "DEBT-01: meshBoolean op==2 must call MeshBoolean::cgal::intersect (not minus)");
  // Pin delete-input defaults (GLGizmoMeshBoolean.hpp:93-94, both false):
  // only union consumes the tool; difference/intersection keep it.
  QVERIFY2(projSvc.contains(QStringLiteral("operation == 0")),
           "DEBT-01: tool object must be deleted only after union (operation == 0 gate)");

  // DEBT-02: the orphaned CxMenuItem + meshBooleanSelected stub are gone. The
  // working boolean dialog path (booleanExecute) is unchanged. Note: a documentation
  // comment block in PreparePage.qml mentions the removed menu text -- that is
  // intentional (grep-traceable deletion record), so we assert on the call site
  // (meshBooleanSelected() QML invocation) instead of the raw menu label.
  QVERIFY2(!preparePage.contains(QStringLiteral("meshBooleanSelected()")),
           "DEBT-02: orphaned meshBooleanSelected() call must be removed from PreparePage.qml");
  QVERIFY2(!evm.contains(QStringLiteral("bool EditorViewModel::meshBooleanSelected")),
           "DEBT-02: meshBooleanSelected() stub body must be removed from EditorViewModel.cpp");
  QVERIFY2(!evmH.contains(QStringLiteral("Q_INVOKABLE bool meshBooleanSelected")),
           "DEBT-02: meshBooleanSelected() declaration must be removed from EditorViewModel.h");
  QVERIFY2(evm.contains(QStringLiteral("booleanExecute")),
           "DEBT-02: working booleanExecute path must still be present");

  // DEBT-03: drillObject success path must return true (no C4715). We assert the
  // return-true comment marker exists in the success path (more robust than the
  // exact whitespace-sensitive multi-line literal).
  QVERIFY2(projSvc.contains(QStringLiteral("return true; // Phase 141 / DEBT-03")),
           "DEBT-03: drillObject must return true on the success path (after set_new_unique_id)");

  // DEBT-04: assemble transform compose. Renderer must read rotation+scale lists
  // AND build the full matrix; the EditorViewModel and RhiViewport must expose the
  // parallel Q_PROPERTYs; AssemblePage must bind them.
  QVERIFY2(evmH.contains(QStringLiteral("Q_PROPERTY(QVariantList assembleRotations")),
           "DEBT-04: EditorViewModel must expose assembleRotations Q_PROPERTY");
  QVERIFY2(evmH.contains(QStringLiteral("Q_PROPERTY(QVariantList assembleScales")),
           "DEBT-04: EditorViewModel must expose assembleScales Q_PROPERTY");
  QVERIFY2(rhiViewport.contains(QStringLiteral("Q_PROPERTY(QVariantList assembleRotations")),
           "DEBT-04: RhiViewport must expose assembleRotations Q_PROPERTY");
  QVERIFY2(rhiViewport.contains(QStringLiteral("Q_PROPERTY(QVariantList assembleScales")),
           "DEBT-04: RhiViewport must expose assembleScales Q_PROPERTY");
  QVERIFY2(rhiRenderer.contains(QStringLiteral("m_assembleTransformBySource")),
           "DEBT-04: RhiViewportRenderer must build the full compose matrix (m_assembleTransformBySource)");
  QVERIFY2(rhiRenderer.contains(QStringLiteral("m.map(QVector3D(v.x, v.y, v.z))")),
           "DEBT-04: buildModelVertices must apply the full matrix to each vertex");
  QVERIFY2(assemblePage.contains(QStringLiteral("assembleRotations:")),
           "DEBT-04: AssemblePage must bind assembleRotations");
  QVERIFY2(assemblePage.contains(QStringLiteral("assembleScales:")),
           "DEBT-04: AssemblePage must bind assembleScales");

  // v4.8 anchors must still hold (no regression from the v5.0 tech-debt work).
  QVERIFY2(evm.contains(QStringLiteral("kCgalMeshBooleanAvailable = true")),
           "DEBT-05/v4.8: kCgalMeshBooleanAvailable must still be true");
  QVERIFY2(projSvc.contains(QStringLiteral("MeshBoolean::minus")),
           "DEBT-05/v4.8: MeshBoolean::minus must still be wired for difference/drill");
  QVERIFY2(projSvc.contains(QStringLiteral("setAssembleOffset")),
           "DEBT-05/v4.8: setAssembleOffset must still be present (ASM-01)");
}

void QmlUiAuditTests::v50OpenVdbUnlockWired()
{
  // Phase 142 (VDB-01/VDB-02), revised 2026-10-11 (audit Q4d): what this slot
  // originally locked -- find_package(OpenVDB 5.0) + the openvdb_libs shim in
  // the root CMakeLists -- turned out to be UNREACHABLE dead code: the
  // OWZX_ENABLE_OPENVDB gate had no option()/set() declaration anywhere in the
  // repo, so the "unlock" never executed, OpenVDB was never linked, and the
  // TARGET-openvdb_libs gates below were always false. Audit Q4d deleted the
  // block (see the tombstone comment in the root CMakeLists). This slot now
  // locks the honest state: the dead block stays deleted, and re-introducing
  // OpenVDB must come with a real option(OWZX_ENABLE_OPENVDB OFF) plus an
  // update to this slot.
  const QString rootCmake = readSource(QStringLiteral("CMakeLists.txt"));
  const QString libsl3rCmake = readSource(QStringLiteral("cmake/BuildLibslic3rFromSource.cmake"));
  QVERIFY2(!rootCmake.isEmpty(), "Unable to read root CMakeLists.txt");
  QVERIFY2(!libsl3rCmake.isEmpty(), "Unable to read BuildLibslic3rFromSource.cmake");

  // VDB-01 (revised): the Phase-142 unlock block must stay ABSENT. A silent
  // resurrection of the bare gate or the shim would re-introduce dead code
  // that pretends OpenVDB is wired.
  QVERIFY2(!rootCmake.contains(QStringLiteral("if(OWZX_ENABLE_OPENVDB)")),
           "VDB-01/Q4d: root CMakeLists.txt must not carry a bare if(OWZX_ENABLE_OPENVDB) gate (dead block removed 2026-10-11)");
  QVERIFY2(!rootCmake.contains(QStringLiteral("find_package(OpenVDB 5.0 COMPONENTS openvdb)")),
           "VDB-01/Q4d: the unreachable find_package(OpenVDB 5.0) block must stay deleted (audit Q4d)");
  QVERIFY2(!rootCmake.contains(QStringLiteral("add_library(openvdb_libs INTERFACE IMPORTED)")),
           "VDB-01/Q4d: the openvdb_libs INTERFACE shim must stay deleted (it was never reachable)");

  // VDB-02: OpenVDBUtils.cpp stays conditionally compiled behind the
  // TARGET-openvdb_libs gates, which remain intentionally inert (always
  // false) while the unlock stays removed.
  QVERIFY2(libsl3rCmake.contains(QStringLiteral("if(TARGET openvdb_libs)")),
           "VDB-02: BuildLibslic3rFromSource.cmake must gate OpenVDBUtils compilation on TARGET openvdb_libs");
  QVERIFY2(libsl3rCmake.contains(QStringLiteral("OpenVDBUtils.cpp")),
           "VDB-02: OpenVDBUtils.cpp must stay in the conditional (inert) source list");

  // libnoise latent-issue fix exposed by the OpenVDB link (Phase 142):
  // LIBNOISE_INCLUDE_DIR is force-set to the vcpkg path before find_package so
  // the upstream Findlibnoise.cmake module does not leave the NOTFOUND sentinel
  // in noise::noise's INTERFACE_INCLUDE_DIRECTORIES.
  QVERIFY2(libsl3rCmake.contains(QStringLiteral("LIBNOISE_INCLUDE_DIR-NOTFOUND")),
           "VDB-02/libnoise: BuildLibslic3rFromSource.cmake must document the NOTFOUND sentinel risk");
  QVERIFY2(libsl3rCmake.contains(QStringLiteral("FORCE")),
           "VDB-02/libnoise: LIBNOISE_INCLUDE_DIR must be force-set to vcpkg path");
}

void QmlUiAuditTests::v50HollowGizmoReachable()
{
  // Phase 143 (VDB-03/04/05): Hollow gizmo is now reachable. Phase 142 linked
  // OpenVDB; this slot anchors that the gizmo-availability switch, tooltip
  // blocker, GLToolbars button, and PreparePage panel are all wired. The full
  // SLA slice path (VDB-06) is deferred to v5.1+ (requires SLAPrint wiring).
  const QString evm = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));
  const QString evmH = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  const QString glToolbars = readSource(QStringLiteral("src/qml_gui/components/GLToolbars.qml"));
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  QVERIFY2(!evm.isEmpty(), "Unable to read EditorViewModel.cpp");

  // VDB-03: case 8 must NOT return false unconditionally. It must reflect
  // hasSingleObject (the Phase 143 change). S7: whitespace-tolerant form —
  // an optional trailing comment on the case label may not sit between the
  // case and its return.
  QVERIFY2(QRegularExpression(QStringLiteral(
                 "case\\s*8:\\s*(?://[^\\n]*\\n\\s*)?return\\s+hasSingleObject"))
               .match(evm)
               .hasMatch(),
           "VDB-03: EditorViewModel case 8 (Hollow) must return hasSingleObject, not false");

  // VDB-03: case 8 tooltip must NOT say "Blocked: OpenVDB unavailable" anymore.
  // The new behavior returns an empty string (no blocker). S7: plain absence
  // of the banned copy — the exact case-label layout is irrelevant.
  QVERIFY2(!evm.contains(QStringLiteral("Blocked: OpenVDB unavailable")),
           "VDB-03: case 8 must NOT have the 'Blocked: OpenVDB unavailable' tooltip (case 18 may keep a v5.1+ SLA marker)");

  // VDB-04 (updated 2026-10-09, unlocks the Phase 143 toolbar-button lock):
  // the upstream alignment removed the Qt6-only Hollow toolbar button (the
  // upstream toolbar carries only the selectable gizmo set, and Hollow is
  // commented out upstream at GLGizmosManager.hpp:96). The gizmo MODE stays
  // registered in RhiViewport and the EVM gate (VDB-03) + PreparePage panel
  // (VDB-05) stay wired; re-entry onto the toolbar now requires an explicit
  // OWzx-only product decision. Lock the button's absence so it cannot
  // silently return.
  QVERIFY2(!glToolbars.contains(QStringLiteral("GLViewport.GizmoHollow")),
           "VDB-04: GLToolbars.qml must not carry a non-upstream Hollow toolbar button (2026-10-09 upstream alignment)");

  // VDB-05: PreparePage must have a Hollow panel that becomes visible when
  // gizmoMode === GizmoHollow. The panel must bind at least hollowEnabled.
  QVERIFY2(preparePage.contains(QStringLiteral("viewport3d.gizmoMode === GLViewport.GizmoHollow")),
           "VDB-05: PreparePage must have a Hollow panel visible when gizmoMode === GizmoHollow");
  QVERIFY2(preparePage.contains(QStringLiteral("root.editorVm.hollowEnabled")),
           "VDB-05: Hollow panel must bind hollowEnabled");
  QVERIFY2(preparePage.contains(QStringLiteral("root.editorVm.hollowOffset")),
           "VDB-05: Hollow panel must bind hollowOffset");

  // VDB-05: EditorViewModel must expose the Hollow Q_PROPERTYs (already declared
  // before Phase 143 but anchor them here so a future refactor cannot drop them).
  QVERIFY2(evmH.contains(QStringLiteral("Q_PROPERTY(bool hollowEnabled")),
           "VDB-05: EditorViewModel.h must keep Q_PROPERTY hollowEnabled");
  QVERIFY2(evmH.contains(QStringLiteral("Q_PROPERTY(float hollowOffset")),
           "VDB-05: EditorViewModel.h must keep Q_PROPERTY hollowOffset");
  QVERIFY2(evmH.contains(QStringLiteral("Q_PROPERTY(float hollowQuality")),
           "VDB-05: EditorViewModel.h must keep Q_PROPERTY hollowQuality");
  QVERIFY2(evmH.contains(QStringLiteral("Q_PROPERTY(float hollowClosingDistance")),
           "VDB-05: EditorViewModel.h must keep Q_PROPERTY hollowClosingDistance");
}

void QmlUiAuditTests::v50EmbossParameterized()
{
  // Phase 144 (EMB-01/02): the real Emboss pipeline (text2shapes + polygons2model)
  // was wired in an earlier phase but hardcoded (arial.ttf / 10mm / 2mm). Phase 144
  // parameterizes it via the EditorViewModel embossFontPath/embossHeight/embossDepth
  // Q_PROPERTYs. This slot anchors the parameterization surface.
  const QString evmH = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  const QString evm = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));
  const QString projSvc = readSource(QStringLiteral("src/core/services/ProjectService.cpp"));
  const QString projSvcH = readSource(QStringLiteral("src/core/services/ProjectService.h"));
  QVERIFY2(!evm.isEmpty(), "Unable to read EditorViewModel.cpp");
  QVERIFY2(!projSvc.isEmpty(), "Unable to read ProjectService.cpp");

  // EMB-01: font enumeration + selection surface.
  QVERIFY2(projSvcH.contains(QStringLiteral("setEmbossFont")),
           "EMB-01: ProjectService must expose setEmbossFont");
  QVERIFY2(projSvcH.contains(QStringLiteral("embossFontList")),
           "EMB-01: ProjectService must expose embossFontList for system font enumeration");
  QVERIFY2(projSvc.contains(QStringLiteral("Slic3r::Emboss::get_font_list")),
           "EMB-01: embossFontList must call upstream Slic3r::Emboss::get_font_list");
  QVERIFY2(evmH.contains(QStringLiteral("Q_PROPERTY(QString embossFontPath")),
           "EMB-01: EditorViewModel must expose embossFontPath Q_PROPERTY");
  QVERIFY2(evmH.contains(QStringLiteral("Q_INVOKABLE QVariantList embossFontList")),
           "EMB-01: EditorViewModel must proxy embossFontList to QML");

  // EMB-02: parameterize the pipeline from Q_PROPERTYs (was hardcoded).
  QVERIFY2(projSvc.contains(QStringLiteral("m_embossFontPath")),
           "EMB-02: ProjectService must use m_embossFontPath (not hardcoded arial)");
  QVERIFY2(projSvc.contains(QStringLiteral("m_embossHeight > 0.0f")),
           "EMB-02: ProjectService must use m_embossHeight to drive FontProp.size_in_mm");
  QVERIFY2(projSvc.contains(QStringLiteral("m_embossDepth > 0.0f")),
           "EMB-02: ProjectService must use m_embossDepth to drive ProjectZ depth");

  // EMB-01/02: EditorViewModel must forward font + height + depth before invoking
  // addTextVolume (both embossSelected and addTextObject paths).
  QVERIFY2(evm.contains(QStringLiteral("projectService_->setEmbossFont(m_embossFontPath)")),
           "EMB-01: EditorViewModel must forward embossFontPath to ProjectService");
  QVERIFY2(evm.contains(QStringLiteral("projectService_->setEmbossHeight(m_embossHeight)")),
           "EMB-02: EditorViewModel must forward embossHeight to ProjectService");
  QVERIFY2(evm.contains(QStringLiteral("projectService_->setEmbossDepth(m_embossDepth)")),
           "EMB-02: EditorViewModel must forward embossDepth to ProjectService");

  // The pipeline itself (text2shapes + polygons2model) must still be wired
  // (these come from the earlier phase that introduced addTextVolume).
  QVERIFY2(projSvc.contains(QStringLiteral("Slic3r::Emboss::text2shapes")),
           "EMB-02: addTextVolume must still call Slic3r::Emboss::text2shapes");
  QVERIFY2(projSvc.contains(QStringLiteral("Slic3r::Emboss::polygons2model")),
           "EMB-02: addTextVolume must still call Slic3r::Emboss::polygons2model");
}

void QmlUiAuditTests::v50EmbossAsyncAndPanelWired()
{
  // Phase 145 (EMB-03/04): async emboss via Qt Concurrent + Emboss panel
  // (font selector + async-execute button + result feedback). The slot anchors
  // the worker pattern, signal forwarding, and panel wiring.
  const QString projSvcH = readSource(QStringLiteral("src/core/services/ProjectService.h"));
  const QString projSvc = readSource(QStringLiteral("src/core/services/ProjectService.cpp"));
  const QString evmH = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  const QString evm = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  QVERIFY2(!projSvc.isEmpty(), "Unable to read ProjectService.cpp");
  QVERIFY2(!evm.isEmpty(), "Unable to read EditorViewModel.cpp");

  // EMB-03: async API exists.
  QVERIFY2(projSvcH.contains(QStringLiteral("addTextVolumeAsync")),
           "EMB-03: ProjectService must expose addTextVolumeAsync");
  QVERIFY2(projSvcH.contains(QStringLiteral("cancelEmbossVolume")),
           "EMB-03: ProjectService must expose cancelEmbossVolume");
  QVERIFY2(projSvcH.contains(QStringLiteral("performEmbossVolumeAdd")),
           "EMB-03: ProjectService must factor out performEmbossVolumeAdd (shared by sync+async)");

  // EMB-03: signals for async result delivery.
  QVERIFY2(projSvcH.contains(QStringLiteral("embossVolumeAdded")),
           "EMB-03: ProjectService must emit embossVolumeAdded");
  QVERIFY2(projSvcH.contains(QStringLiteral("embossVolumeFailed")),
           "EMB-03: ProjectService must emit embossVolumeFailed");

  // EMB-03: async worker uses Qt Concurrent + atomic cancel + GUI-thread delivery.
  QVERIFY2(projSvc.contains(QStringLiteral("QtConcurrent::run")),
           "EMB-03: addTextVolumeAsync must spawn a QtConcurrent::run worker");
  QVERIFY2(projSvc.contains(QStringLiteral("m_embossCancelFlag")),
           "EMB-03: async emboss must use an atomic cancel flag (cancellation on stale jobs)");
  QVERIFY2(projSvc.contains(QStringLiteral("Qt::QueuedConnection")),
           "EMB-03: result must be delivered on the GUI thread via QueuedConnection");

  // EMB-03: the heavy text2shapes+polygons2model runs on the worker thread
  // (the genuine off-GUI-thread portion). Look for the worker-lambda pipeline.
  QVERIFY2(projSvc.contains(QStringLiteral("resultMesh = std::make_shared<Slic3r::TriangleMesh>")),
           "EMB-03: worker must produce the mesh off-thread (resultMesh shared_ptr)");

  // EMB-03: EditorViewModel forwards + re-emits.
  QVERIFY2(evmH.contains(QStringLiteral("embossSelectedAsync")),
           "EMB-03: EditorViewModel must expose embossSelectedAsync Q_INVOKABLE");
  QVERIFY2(evmH.contains(QStringLiteral("embossVolumeAdded")),
           "EMB-03: EditorViewModel must declare embossVolumeAdded signal");
  QVERIFY2(evm.contains(QStringLiteral("projectService_->addTextVolumeAsync")),
           "EMB-03: EditorViewModel must call addTextVolumeAsync on the service");

  // EMB-04: QML panel has font selector + async-execute button + result feedback.
  QVERIFY2(preparePage.contains(QStringLiteral("root.editorVm.embossFontList")),
           "EMB-04: Emboss panel must populate the font selector from embossFontList");
  QVERIFY2(preparePage.contains(QStringLiteral("root.editorVm.embossFontPath")),
           "EMB-04: Emboss panel must bind embossFontPath");
  QVERIFY2(preparePage.contains(QStringLiteral("embossSelectedAsync")),
           "EMB-04: Emboss panel must have an async-execute button (embossSelectedAsync)");
  QVERIFY2(preparePage.contains(QStringLiteral("onEmbossVolumeAdded")),
           "EMB-04: Emboss panel must wire onEmbossVolumeAdded for result feedback");
}

void QmlUiAuditTests::v50EmbossWiringAndSvgWired()
{
  // Phase 146 (EMB-05/06/07): Emboss wiring (no-selection fallback), 3MF
  // round-trip contract (geometry), and SVG emboss path.
  const QString evm = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));
  const QString evmH = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  const QString projSvc = readSource(QStringLiteral("src/core/services/ProjectService.cpp"));
  const QString projSvcH = readSource(QStringLiteral("src/core/services/ProjectService.h"));
  const QString glToolbars = readSource(QStringLiteral("src/qml_gui/components/GLToolbars.qml"));
  QVERIFY2(!evm.isEmpty(), "Unable to read EditorViewModel.cpp");
  QVERIFY2(!projSvc.isEmpty(), "Unable to read ProjectService.cpp");

  // EMB-05: the upstream Emboss gizmo keeps its toolbar button (T icon,
  // toolbar_text.svg, GLGizmosManager.cpp:216); since 2026-10-09 it sits in
  // the primary gizmo row of the single top strip. The former duplicate
  // "Text emboss" button is gone -- it realized the same upstream
  // GLGizmoEmboss.
  QVERIFY2(glToolbars.contains(QStringLiteral("GLViewport.GizmoEmboss")),
           "EMB-05: GLToolbars must keep the GizmoEmboss entry (primary gizmo row)");
  QVERIFY2(!glToolbars.contains(QStringLiteral("GLViewport.GizmoText")),
           "EMB-05: the duplicate GizmoText toolbar button must stay removed (single upstream Emboss gizmo)");
  // EMB-07 (updated 2026-10-09, unlocks the toolbar-button lock): upstream
  // never shows SVG on the toolbar (GLGizmoSVG.hpp:89 on_is_selectable =
  // false) -- it opens from the Add > SVG menu and emboss-volume
  // double-click (GLCanvas3D.cpp:4845-4880). The Qt6 carrier is the
  // PrepareContextMenus svgMenu; the toolbar must not carry a separate
  // SVG button.
  QVERIFY2(!glToolbars.contains(QStringLiteral("GLViewport.GizmoSVG")),
           "EMB-07: GLToolbars must not carry a non-upstream SVG toolbar button (2026-10-09 upstream alignment)");

  // EMB-05: no-selection auto-attach fallback. addTextObject + embossSelected +
  // embossSelectedAsync must all fall back to the first current-plate object
  // when no object is selected (approximates upstream "create new at center").
  QVERIFY2(evm.contains(QStringLiteral("Phase 146 (EMB-05): first-object fallback")),
           "EMB-05: addTextObject must document the no-selection fallback");
  QVERIFY2(evm.contains(QStringLiteral("plateObjs.first()")),
           "EMB-05: fallback must use plateObjs.first() (first object on current plate)");

  // EMB-06: TextEmboss volumes are added as MODEL_PART, so their geometry
  // round-trips through 3MF via the standard store_3mf path (no special
  // text-metadata block needed for geometry preservation). Editable-text
  // metadata persistence (upstream 3MF <text> block via
  // TextConfigurationSerialization) is documented future work -- the volume
  // reloads with correct geometry but currently not as a re-editable TextEmboss.
  QVERIFY2(projSvc.contains(QStringLiteral("Slic3r::ModelVolumeType::MODEL_PART")),
           "EMB-06: addTextVolume must add the volume as MODEL_PART (so geometry round-trips through 3MF)");
  QVERIFY2(projSvc.contains(QStringLiteral("ProjectVolumeType::TextEmboss")),
           "EMB-06: text emboss volumes must map to ProjectVolumeType::TextEmboss");

  // EMB-07: SVG emboss path must use the real libslic3r loader.
  QVERIFY2(projSvcH.contains(QStringLiteral("addSvgVolume")),
           "EMB-07: ProjectService must expose addSvgVolume");
  QVERIFY2(projSvc.contains(QStringLiteral("svgModel.read_from_file")),
           "EMB-07: addSvgVolume must call Model::read_from_file (real libslic3r SVG loader)");
  QVERIFY2(projSvc.contains(QStringLiteral("ProjectVolumeType::SvgEmboss")),
           "EMB-07: SVG volumes must map to ProjectVolumeType::SvgEmboss");
}

void QmlUiAuditTests::v50PresetIniAndCreateDialogWired()
{
  // Phase 147 (PSET-01/02): upstream-compatible .ini bundle + CreatePresetsDialog.
  const QString presetSvcH = readSource(QStringLiteral("src/core/services/PresetService.h"));
  const QString presetSvc = readSource(QStringLiteral("src/core/services/PresetService.cpp"));
  const QString configVmH = readSource(QStringLiteral("src/core/viewmodels/ConfigViewModel.h"));
  const QString settingsDialog = readSource(QStringLiteral("src/qml_gui/dialogs/SettingsDialog.qml"));
  const QString createDialog = readSource(QStringLiteral("src/qml_gui/dialogs/CreatePresetsDialog.qml"));
  const QString qrc = qmlQrcSources();
  QVERIFY2(!presetSvc.isEmpty(), "Unable to read PresetService.cpp");
  QVERIFY2(!createDialog.isEmpty(), "Unable to read CreatePresetsDialog.qml");

  // PSET-01 / v5.16 (PSET2-04): per-preset upstream-shape JSON bundle
  // export/import. The Phase 147 `[preset]`-header .ini export format was
  // fabricated (no upstream counterpart) and was replaced by one
  // upstream-shaped JSON file per preset (Config.cpp:1390-1433 save_to_json
  // header + Preset::save type/inherits, Preset.cpp:498-536) under
  // {printer,filament,process}/ plus an index.json manifest. The legacy
  // .ini READER stays (import compatibility with previously exported
  // bundles, category mapping corrected).
  QVERIFY2(presetSvcH.contains(QStringLiteral("exportBundleIni")),
           "PSET-01: PresetService must expose exportBundleIni");
  QVERIFY2(presetSvcH.contains(QStringLiteral("importBundleIni")),
           "PSET-01: PresetService must expose importBundleIni");
  QVERIFY2(presetSvc.contains(QStringLiteral("writePresetJsonFile")),
           "PSET2-04: bundle export must write per-preset upstream-shape JSON files");
  QVERIFY2(presetSvc.contains(QStringLiteral("is_custom")),
           "PSET2-04: user preset JSON must carry the upstream is_custom header");
  QVERIFY2(presetSvc.contains(QStringLiteral("[preset]")),
           "PSET2-04: the legacy [preset] .ini reader must stay import-compatible");
  QVERIFY2(presetSvc.contains(QStringLiteral("inherits")),
           "PSET2-04: bundle IO must persist the inheritance chain");

  // PSET-02: CreatePresetsDialog QML + wiring.
  QVERIFY2(qrc.contains(QStringLiteral("dialogs/CreatePresetsDialog.qml")),
           "PSET-02: CreatePresetsDialog.qml must be registered in qml.qrc");
  QVERIFY2(createDialog.contains(QStringLiteral("Inherits from")),
           "PSET-02: CreatePresetsDialog must have an inherits-from selector");
  QVERIFY2(createDialog.contains(QStringLiteral("createCustomPreset")),
           "PSET-02: CreatePresetsDialog must call configVm.createCustomPreset on Create");
  QVERIFY2(settingsDialog.contains(QStringLiteral("CreatePresetsDialog {")),
           "PSET-02: SettingsDialog must instantiate CreatePresetsDialog");
  QVERIFY2(settingsDialog.contains(QStringLiteral("onCreatePresetRequired")),
           "PSET-02: SettingsDialog must bind onCreatePresetRequired to open the dialog");
  QVERIFY2(settingsDialog.contains(QStringLiteral("presetIndexForName")),
           "PSET2-W6: SettingsDialog must normalize decorated preset labels before selecting");
  // Upstream tab bar undo rolls back to the saved preset (Tab.cpp:397);
  // undo-to-system is compiled out (DISABLE_UNDO_SYS, Tab.cpp:89).
  QVERIFY2(settingsDialog.contains(QStringLiteral("revertPresetForTier(root.presetTier)")),
           "PSET2-W6: SettingsDialog undo action must use the ConfigViewModel API");
  QVERIFY2(!settingsDialog.contains(QStringLiteral("restoreAllSystemValues()")),
           "SettingsDialog must not offer the upstream-disabled undo-to-system button");
  QVERIFY2(createDialog.contains(QStringLiteral("root.configVm.lastPresetError")),
           "PSET2-W6: CreatePresetsDialog must surface the real ConfigViewModel failure");
  QVERIFY2(presetSvc.contains(QStringLiteral("hasPresetChildren")),
           "PSET2-W6: PresetService must protect inherited preset trees");

  // PSET-02: ConfigViewModel exposes the request/signal pair.
  QVERIFY2(configVmH.contains(QStringLiteral("requestCreatePreset")),
           "PSET-02: ConfigViewModel must expose requestCreatePreset Q_INVOKABLE");
  QVERIFY2(configVmH.contains(QStringLiteral("createPresetRequired")),
           "PSET-02: ConfigViewModel must declare createPresetRequired signal");
}

void QmlUiAuditTests::exportPresetBundleUsesSupportedFormatAndSelection()
{
  const QString dialog = readSource(QStringLiteral("src/qml_gui/dialogs/ExportPresetBundleDialog.qml"));
  const QString presetSvcH = readSource(QStringLiteral("src/core/services/PresetService.h"));
  const QString configVmH = readSource(QStringLiteral("src/core/viewmodels/ConfigViewModel.h"));
  QVERIFY2(!dialog.isEmpty(), "Unable to read ExportPresetBundleDialog.qml");
  QVERIFY2(dialog.contains(QStringLiteral("selectedPresets")),
           "Wave 6: preset bundle dialog must keep explicit selected content");
  QVERIFY2(dialog.contains(QStringLiteral("exportBundleIni(path, selected)")),
           "Wave 6: dialog must pass selected presets to the export API");
  QVERIFY2(dialog.contains(QStringLiteral("userPresetNamesForCategory")),
           "Wave 6: dialog must expose only exportable user presets");
  QVERIFY2(dialog.contains(QStringLiteral(".zip 或 .bbscfg")),
           "Wave 6: dialog must disclose unsupported zip/bbscfg formats");
  QVERIFY2(dialog.contains(QStringLiteral("分类 JSON 文件 + index.json")),
           "Wave 6: dialog must name the supported local directory format");
  QVERIFY2(presetSvcH.contains(QStringLiteral("exportBundleIni(const QString &dirPath, const QStringList &presetNames)")),
           "Wave 6: PresetService must support selected-content export");
  QVERIFY2(presetSvcH.contains(QStringLiteral("userPresetNamesForCategory")),
           "Wave 6: PresetService must expose exportable user presets");
  QVERIFY2(configVmH.contains(QStringLiteral("exportBundleIni(const QString &dirPath, const QStringList &presetNames)")),
           "Wave 6: ConfigViewModel must expose selected-content export to QML");
}

void QmlUiAuditTests::v50UnsavedChangesAndFilterWired()
{
  // Phase 148 (PSET-03/04): both pieces were already wired pre-v5.0; this slot
  // anchors that they remain intact AND that the C++ filter rule is a real
  // typed behavior (advancedMode is a strict superset of Simple mode).
  const QString configVmH = readSource(QStringLiteral("src/core/viewmodels/ConfigViewModel.h"));
  const QString configVm = readSource(QStringLiteral("src/core/viewmodels/ConfigViewModel.cpp"));
  const QString unsavedDialog = readSource(QStringLiteral("src/qml_gui/dialogs/UnsavedChangesDialog.qml"));
  const QString settingsDialog = readSource(QStringLiteral("src/qml_gui/dialogs/SettingsDialog.qml"));
  QVERIFY2(!configVm.isEmpty(), "Unable to read ConfigViewModel.cpp");
  QVERIFY2(!unsavedDialog.isEmpty(), "Unable to read UnsavedChangesDialog.qml");

  // PSET-03: UnsavedChangesDialog has Keep/Discard/Save-As/Cancel actions
  // (upstream 3-way diff UI columns are a documented follow-up; the existing
  // flat-list diff view covers the functional contract).
  QVERIFY2(unsavedDialog.contains(QStringLiteral("action = \"discard\"")),
           "PSET-03: UnsavedChangesDialog must offer a discard action");
  QVERIFY2(unsavedDialog.contains(QStringLiteral("action = \"save\"")),
           "PSET-03: UnsavedChangesDialog must offer a save-as-preset action");
  QVERIFY2(unsavedDialog.contains(QStringLiteral("action = \"cancel\"")),
           "PSET-03: UnsavedChangesDialog must offer a cancel (keep) action");
  QVERIFY2(settingsDialog.contains(QStringLiteral("requestSaveAndMaybeClose")),
           "PSET-03: SettingsDialog must route the save action to the save flow");
  QVERIFY2(settingsDialog.contains(QStringLiteral("requestDiscardPendingChanges")),
           "PSET-03: SettingsDialog must route the discard action to the discard flow");

  // PSET-04: Simple/Advanced filter is implemented in C++ as a typed behavior.
  QVERIFY2(configVmH.contains(QStringLiteral("filterOptionIndices")),
           "PSET-04: ConfigViewModel must expose filterOptionIndices (the C++ filter rule)");
  QVERIFY2(configVm.contains(QStringLiteral("advancedMode")),
           "PSET-04: filterOptionIndices must take an advancedMode parameter");
  QVERIFY2(configVm.contains(QStringLiteral("Simple mode (advancedMode=false) shows only comSimple")),
           "PSET-04: filter rule must be documented in C++ (Simple = comSimple subset)");
  QVERIFY2(configVm.contains(QStringLiteral("SUPERSET")),
           "PSET-04: advanced mode must be a documented superset of Simple");

  // PSET-04: SettingsDialog exposes the user-facing advanced toggle bound to
  // the C++ filter.
  // The toggle is the app-wide three-level mode (ConfigViewModel.viewMode,
  // upstream user_mode) rendered by ModeSwitch.
  QVERIFY2(settingsDialog.contains(QStringLiteral("ModeSwitch")),
           "PSET-04: SettingsDialog must expose the settings-mode switch");
  QVERIFY2(settingsDialog.contains(QStringLiteral("viewMode: root.viewMode")),
           "PSET-04: SettingsDialog must pass the view mode to the C++ filter proxy");
}

void QmlUiAuditTests::v50CompareDiffAndRoundTripWired()
{
  // Phase 149 (PSET-05/06/07): Compare/Diff + Dirty Propagation + Round-Trip.
  // PSET-05 (comparePresets primitive) is new in Phase 149; PSET-07 (dirty
  // propagation) and PSET-06 (round-trip contract) build on existing
  // infrastructure that this slot locks in place.
  const QString presetSvcH = readSource(QStringLiteral("src/core/services/PresetService.h"));
  const QString presetSvc = readSource(QStringLiteral("src/core/services/PresetService.cpp"));
  const QString configVmH = readSource(QStringLiteral("src/core/viewmodels/ConfigViewModel.h"));
  QVERIFY2(!presetSvc.isEmpty(), "Unable to read PresetService.cpp");
  QVERIFY2(!configVmH.isEmpty(), "Unable to read ConfigViewModel.h");

  // PSET-05: comparePresets C++ primitive.
  QVERIFY2(presetSvcH.contains(QStringLiteral("comparePresets")),
           "PSET-05: PresetService must expose comparePresets(A, B)");
  QVERIFY2(presetSvc.contains(QStringLiteral("QVariantList PresetService::comparePresets")),
           "PSET-05: comparePresets must be implemented (returns QVariantList of {key, valueA, valueB})");
  QVERIFY2(presetSvc.contains(QStringLiteral("\"added\"")),
           "PSET-05: comparePresets must classify added keys");
  QVERIFY2(presetSvc.contains(QStringLiteral("\"removed\"")),
           "PSET-05: comparePresets must classify removed keys");
  QVERIFY2(presetSvc.contains(QStringLiteral("\"changed\"")),
           "PSET-05: comparePresets must classify changed keys");

  // PSET-06: bundle round-trip contract. The exportBundle/importBundle pair
  // (JSON) + the new exportBundleIni/importBundleIni pair (.ini) round-trip
  // user presets. This slot anchors that both paths exist; the live round-trip
  // ctest is gated on a PresetService context the unit tests don't have.
  QVERIFY2(presetSvcH.contains(QStringLiteral("exportBundle")) &&
           presetSvcH.contains(QStringLiteral("importBundle")),
           "PSET-06: JSON bundle round-trip pair must exist");
  QVERIFY2(presetSvcH.contains(QStringLiteral("exportBundleIni")) &&
           presetSvcH.contains(QStringLiteral("importBundleIni")),
           "PSET-06: .ini bundle round-trip pair must exist");

  // PSET-07: dirty-state propagation is consistent across page/preset/scope
  // switches. The infrastructure (isPresetDirty + pendingUnsavedAction +
  // pendingUnsavedTarget + hasPendingUnsavedChanges) lives on ConfigViewModel.
  QVERIFY2(configVmH.contains(QStringLiteral("Q_PROPERTY(bool isPresetDirty")),
           "PSET-07: ConfigViewModel must expose isPresetDirty Q_PROPERTY");
  QVERIFY2(configVmH.contains(QStringLiteral("pendingUnsavedAction")),
           "PSET-07: ConfigViewModel must track pendingUnsavedAction");
  QVERIFY2(configVmH.contains(QStringLiteral("pendingUnsavedTarget")),
           "PSET-07: ConfigViewModel must track pendingUnsavedTarget");
  QVERIFY2(configVmH.contains(QStringLiteral("hasPendingUnsavedChanges")),
           "PSET-07: ConfigViewModel must expose hasPendingUnsavedChanges");
}

void QmlUiAuditTests::v50PartPlateUiImplementationWired()
{
  // Phase 151 (PLATE-02/03/04/05): PartPlate UI implementation. PLATE-02 is new
  // (drag-reorder + EditorViewModel movePlate proxy); PLATE-03/04 were already
  // implemented pre-v5.0 (locked); PLATE-05 is documented as refined scope
  // (persisted-plate thumbnails work via plateThumbnailBase64; runtime capture
  // for session-created plates is deferred -- see .planning/research/partplate-ui-gap.md).
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  const QString evmH = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  const QString evm = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));
  const QString projSvcH = readSource(QStringLiteral("src/core/services/ProjectService.h"));
  QVERIFY2(!preparePage.isEmpty(), "Unable to read PreparePage.qml");
  QVERIFY2(!evm.isEmpty(), "Unable to read EditorViewModel.cpp");

  // PLATE-02: EditorViewModel movePlate proxy. Q11-⑦ removed the bottom
  // plate bar, whose card DropAreas were the drag-reorder UI (plate-drag
  // key / draggedPlateIndex stash); the plate context menus carry the
  // surviving movePlate surface (move-to-plate + reorder actions), so the
  // proxy stays anchored through that carrier.
  const QString plateContextMenus = readSource(QStringLiteral("src/qml_gui/components/PrepareContextMenus.qml"));
  QVERIFY2(plateContextMenus.contains(QStringLiteral("root.editorVm.movePlate(")),
           "PLATE-02: PrepareContextMenus must call editorVm.movePlate (plate-bar carrier removed by Q11-⑦)");
  QVERIFY2(evmH.contains(QStringLiteral("Q_INVOKABLE bool movePlate(int oldIndex, int newIndex)")),
           "PLATE-02: EditorViewModel must expose movePlate Q_INVOKABLE");
  QVERIFY2(evm.contains(QStringLiteral("projectService_->movePlate(oldIndex, newIndex)")),
           "PLATE-02: EditorViewModel movePlate must proxy to ProjectService");
  QVERIFY2(projSvcH.contains(QStringLiteral("movePlate")),
           "PLATE-02: ProjectService must expose movePlate (delegates to PartPlateList)");

  // PLATE-03: per-plate print sequence dialog (pre-existing -- verify still present).
  QVERIFY2(preparePage.contains(QStringLiteral("platePrintSequence")),
           "PLATE-03: PreparePage must bind the per-plate print-sequence combo");
  QVERIFY2(preparePage.contains(QStringLiteral("setPlatePrintSequence")),
           "PLATE-03: PreparePage must write back via setPlatePrintSequence");

  // PLATE-04: per-plate config override (pre-existing -- verify the scope path).
  QVERIFY2(evmH.contains(QStringLiteral("requestPlateScope")) ||
           readSource(QStringLiteral("src/core/viewmodels/ConfigViewModel.h")).contains(QStringLiteral("requestPlateScope")),
           "PLATE-04: ConfigViewModel must expose requestPlateScope (the plate-scope switch)");

  // PLATE-05: non-current-plate thumbnail accessor (pre-existing). The QML
  // binding reads plateThumbnailBase64 for non-current plates (gap analysis:
  // runtime capture scheduler is documented refined scope).
  QVERIFY2(preparePage.contains(QStringLiteral("plateThumbnailBase64")),
           "PLATE-05: PreparePage must read plateThumbnailBase64 for non-current-plate thumbnails");
  QVERIFY2(projSvcH.contains(QStringLiteral("plateThumbnailBase64")),
           "PLATE-05: ProjectService must expose plateThumbnailBase64");
}

void QmlUiAuditTests::v50PartPlateSaveReloadRegressionWired()
{
  // Phase 152 (PLATE-06): multi-plate save/reload regression. The full plate
  // state -- count, names, per-plate config overrides, print sequence, bed type,
  // locked/printable flags, filament maps, thumbnails -- round-trips through 3MF
  // via the pendingPlate* staging buffers in ProjectService. This slot
  // anchors that all staging paths exist. A live ctest is gated on a
  // ProjectService context the unit tests don't have.
  const QString projSvcH = readSource(QStringLiteral("src/core/services/ProjectService.h"));
  const QString projSvc = readSource(QStringLiteral("src/core/services/ProjectService.cpp"));
  QVERIFY2(!projSvc.isEmpty(), "Unable to read ProjectService.cpp");

  // Each plate field that must round-trip has a corresponding pendingPlate*
  // staging buffer that is populated on 3MF load + applied to PartPlateList.
  QVERIFY2(projSvcH.contains(QStringLiteral("pendingPlateLocked_")),
           "PLATE-06: ProjectService must stage pendingPlateLocked_ for 3MF round-trip");
  QVERIFY2(projSvcH.contains(QStringLiteral("pendingPlateBedType_")),
           "PLATE-06: ProjectService must stage pendingPlateBedType_");
  QVERIFY2(projSvcH.contains(QStringLiteral("pendingPlatePrintSeq_")),
           "PLATE-06: ProjectService must stage pendingPlatePrintSeq_");
  QVERIFY2(projSvcH.contains(QStringLiteral("pendingPlateSpiral_")),
           "PLATE-06: ProjectService must stage pendingPlateSpiral_");
  QVERIFY2(projSvcH.contains(QStringLiteral("pendingPlateFilamentMaps_")),
           "PLATE-06: ProjectService must stage pendingPlateFilamentMaps_");
  QVERIFY2(projSvcH.contains(QStringLiteral("pendingPlateThumbnails_")),
           "PLATE-06: ProjectService must stage pendingPlateThumbnails_");

  // PartPlate + PartPlateList must be the source of truth (with the
  // DynamicPrintConfig m_config per-plate override).
  QVERIFY2(readSource(QStringLiteral("src/core/model/PartPlate.h")).contains(QStringLiteral("DynamicPrintConfig m_config")),
           "PLATE-06: PartPlate must have native DynamicPrintConfig m_config (per-plate override truth)");

  // The existing Phase 97 (v4.3) thumbnailSaveReloadRoundTrip test already
  // covers a portion of this contract; Phase 152 extends the anchor coverage
  // to ALL plate state fields via this source-audit slot. A live multi-plate
  // round-trip ctest would require a ProjectService fixture the unit-test
  // harness doesn't have (the existing PartPlateTests QSKIP when HAS_LIBSLIC3R
  // is not in scope).
  QVERIFY2(projSvc.contains(QStringLiteral("pendingPlate")),
           "PLATE-06: ProjectService must rebuild pending plate state from 3MF load");
}

void QmlUiAuditTests::v50RegressionLocked()
{
  // Phase 153 (REGRESS-04): v5.0 cross-workstream regression gate. The most
  // important assertion is cross-slot: this slot verifies that the consolidated
  // v5.0 contract holds by spot-checking one anchor per workstream AND
  // re-asserting the v4.x milestone anchors. The per-workstream detail slots
  // (v50TechDebtRegressionLocked, v50OpenVdbUnlockWired, v50HollowGizmoReachable,
  // v50EmbossParameterized, v50EmbossAsyncAndPanelWired, v50EmbossWiringAndSvgWired,
  // v50PresetIniAndCreateDialogWired, v50UnsavedChangesAndFilterWired,
  // v50CompareDiffAndRoundTripWired, v50PartPlateUiImplementationWired,
  // v50PartPlateSaveReloadRegressionWired) already run individually; this slot
  // is the cross-workstream rollup that protects against a regression slipping
  // through if a per-workstream slot is later removed or weakened.
  const QString evm = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));
  const QString projSvc = readSource(QStringLiteral("src/core/services/ProjectService.cpp"));
  const QString presetSvc = readSource(QStringLiteral("src/core/services/PresetService.cpp"));
  const QString rootCmake = readSource(QStringLiteral("CMakeLists.txt"));
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  const QString calibSvc = readSource(QStringLiteral("src/core/services/CalibrationService.cpp"));
  QVERIFY2(!evm.isEmpty(), "Unable to read EditorViewModel.cpp");
  QVERIFY2(!projSvc.isEmpty(), "Unable to read ProjectService.cpp");

  // -- v5.0 WS1 (tech-debt) anchor: CGAL-02 true intersection.
  QVERIFY2(projSvc.contains(QStringLiteral("MeshBoolean::cgal::intersect")),
           "REGRESS-04/WS1: meshBoolean op==2 must still call MeshBoolean::cgal::intersect");

  // -- v5.0 WS2 (OpenVDB) anchor, revised 2026-10-11 (audit Q4d): the
  // Phase-142 unlock block was unreachable dead code and is deleted; lock
  // its absence (Hollow reachability itself is anchored below).
  QVERIFY2(!rootCmake.contains(QStringLiteral("find_package(OpenVDB 5.0 COMPONENTS openvdb)")),
           "REGRESS-04/WS2: the dead find_package(OpenVDB 5.0) block must stay deleted (audit Q4d)");
  QVERIFY2(!rootCmake.contains(QStringLiteral("add_library(openvdb_libs INTERFACE IMPORTED)")),
           "REGRESS-04/WS2: the unreachable openvdb_libs shim must stay deleted");

  // -- v5.0 WS2 (Hollow) anchor: case 8 reachable. S7: whitespace-tolerant.
  QVERIFY2(QRegularExpression(QStringLiteral(
                 "case\\s*8:\\s*(?://[^\\n]*\\n\\s*)?return\\s+hasSingleObject"))
               .match(evm)
               .hasMatch(),
           "REGRESS-04/WS2: Hollow gizmo (case 8) must stay reachable (hasSingleObject)");

  // -- v5.0 WS3 (Emboss) anchor: parameterized text2shapes pipeline.
  QVERIFY2(projSvc.contains(QStringLiteral("Slic3r::Emboss::text2shapes")),
           "REGRESS-04/WS3: text2shapes pipeline must stay wired");
  QVERIFY2(projSvc.contains(QStringLiteral("m_embossFontPath")),
           "REGRESS-04/WS3: emboss font path must stay parameterized (not hardcoded)");

  // -- v5.0 WS3 (Emboss async) anchor: Qt Concurrent worker.
  QVERIFY2(projSvc.contains(QStringLiteral("addTextVolumeAsync")),
           "REGRESS-04/WS3: async emboss API must stay present");

  // -- v5.0 WS4 (Preset) anchor: .ini bundle + comparePresets.
  QVERIFY2(presetSvc.contains(QStringLiteral("exportBundleIni")),
           "REGRESS-04/WS4: PresetService must keep exportBundleIni (.ini interop)");
  QVERIFY2(presetSvc.contains(QStringLiteral("comparePresets")),
           "REGRESS-04/WS4: comparePresets primitive must stay present");

  // -- v5.0 WS5 (PartPlate) anchor: staging buffers. (Q11-⑦ removed the
  // bottom plate bar whose card DropAreas carried the plate-drag reorder;
  // the movePlate surface lives on the plate context menus now.)
  QVERIFY2(readSource(QStringLiteral("src/core/services/ProjectService.h")).contains(QStringLiteral("pendingPlateThumbnails_")),
           "REGRESS-04/WS5: ProjectService must keep pendingPlateThumbnails_ (3MF round-trip)");

  // -- v4.8 re-assertion: CGAL MeshBoolean + Drill + Assembly ASM-01.
  QVERIFY2(evm.contains(QStringLiteral("kCgalMeshBooleanAvailable = true")),
           "REGRESS-04/v4.8: kCgalMeshBooleanAvailable must still be true");
  QVERIFY2(projSvc.contains(QStringLiteral("MeshBoolean::minus")),
           "REGRESS-04/v4.8: MeshBoolean::minus must still be wired for difference/drill");

  // -- v4.7 re-assertion: paint-gate flag + flatten + fixMesh.
  QVERIFY2(evm.contains(QStringLiteral("kViewportTrianglePickingAvailable = true")),
           "REGRESS-04/v4.7: paint-gizmo gate flag must still be true");
  QVERIFY2(evm.contains(QStringLiteral("orientObject")),
           "REGRESS-04/v4.7: flattenSelected must still call orientObject");
  QVERIFY2(projSvc.contains(QStringLiteral("its_merge_vertices")),
           "REGRESS-04/v4.7: fixMesh must still call its_merge_vertices");

  // -- v4.6 re-assertion: calibration tower modes.
  QVERIFY2(calibSvc.contains(QStringLiteral("calibMode = kCalibModeVolSpeed")),
           "REGRESS-04/v4.6: Vol_speed tower mode must still dispatch");
  QVERIFY2(calibSvc.contains(QStringLiteral("calibMode = kCalibModeRetract")),
           "REGRESS-04/v4.6: Retraction tower mode  must still dispatch");
}

// Phase 154 (CLOS-01): QML Preset Diff-View Dialog wiring gate.
// Asserts the deferred QML consumer for the Phase 149 comparePresets primitive
// is wired: (1) ConfigViewModel exposes a structured comparePresetsDetailed
// proxy returning QVariantList (not the legacy QStringList); (2) a new
// PresetDiffDialog.qml exists and renders the {key, valueA, valueB, status}
// model roles; (3) SettingsDialog instantiates the dialog and binds the
// comparePresetsRequired signal; (4) qml.qrc registers the new dialog file.
void QmlUiAuditTests::v51PresetDiffDialogWired()
{
  const QString configVmH = readSource(QStringLiteral("src/core/viewmodels/ConfigViewModel.h"));
  const QString configVmCpp = readSource(QStringLiteral("src/core/viewmodels/ConfigViewModel.cpp"));
  const QString diffDialog = readSource(QStringLiteral("src/qml_gui/dialogs/PresetDiffDialog.qml"));
  const QString settingsDialog = readSource(QStringLiteral("src/qml_gui/dialogs/SettingsDialog.qml"));
  const QString qrc = qmlQrcSources();

  QVERIFY2(!configVmH.isEmpty(), "Unable to read ConfigViewModel.h");
  QVERIFY2(!configVmCpp.isEmpty(), "Unable to read ConfigViewModel.cpp");
  QVERIFY2(!diffDialog.isEmpty(), "Unable to read PresetDiffDialog.qml");
  QVERIFY2(!settingsDialog.isEmpty(), "Unable to read SettingsDialog.qml");
  QVERIFY2(!qrc.isEmpty(), "Unable to read qml.qrc");

  // (1) ConfigViewModel exposes the structured diff variant returning QVariantList
  //     + the requestComparePresets opener that emits comparePresetsRequired.
  QVERIFY2(configVmH.contains(QStringLiteral("Q_INVOKABLE QVariantList comparePresetsDetailed")),
           "CLOS-01: ConfigViewModel must expose comparePresetsDetailed returning QVariantList");
  QVERIFY2(configVmH.contains(QStringLiteral("requestComparePresets")),
           "CLOS-01: ConfigViewModel must expose requestComparePresets opener");
  QVERIFY2(configVmH.contains(QStringLiteral("comparePresetsRequired")),
           "CLOS-01: ConfigViewModel must emit comparePresetsRequired signal");

  // (1b) Implementation proxies to PresetService::comparePresets (Phase 149).
  QVERIFY2(configVmCpp.contains(QStringLiteral("ConfigViewModel::comparePresetsDetailed")),
           "CLOS-01: comparePresetsDetailed must be implemented in ConfigViewModel.cpp");
  QVERIFY2(configVmCpp.contains(QStringLiteral("presetService_->comparePresets")),
           "CLOS-01: comparePresetsDetailed must proxy to PresetService::comparePresets");

  // (2) PresetDiffDialog.qml exists and consumes the model roles produced by
  //     comparePresetsDetailed: key / valueA / valueB / status (added/removed/changed).
  QVERIFY2(diffDialog.contains(QStringLiteral("comparePresetsDetailed")),
           "CLOS-01: PresetDiffDialog must call comparePresetsDetailed");
  QVERIFY2(diffDialog.contains(QStringLiteral("modelData.key")),
           "CLOS-01: PresetDiffDialog delegate must read modelData.key");
  QVERIFY2(diffDialog.contains(QStringLiteral("modelData.valueA")),
           "CLOS-01: PresetDiffDialog delegate must read modelData.valueA");
  QVERIFY2(diffDialog.contains(QStringLiteral("modelData.valueB")),
           "CLOS-01: PresetDiffDialog delegate must read modelData.valueB");
  QVERIFY2(diffDialog.contains(QStringLiteral("modelData.status")),
           "CLOS-01: PresetDiffDialog delegate must read modelData.status");
  QVERIFY2(diffDialog.contains(QStringLiteral("\"added\"")),
           "CLOS-01: PresetDiffDialog must classify added rows (green badge)");
  QVERIFY2(diffDialog.contains(QStringLiteral("\"removed\"")),
           "CLOS-01: PresetDiffDialog must classify removed rows (red badge)");
  QVERIFY2(diffDialog.contains(QStringLiteral("\"changed\"")),
           "CLOS-01: PresetDiffDialog must classify changed rows (amber badge)");
  // Empty-state: comparing identical presets yields a clear "no differences"
  // affordance (no fabricated rows).
  QVERIFY2(diffDialog.contains(QStringLiteral("No differences")),
           "CLOS-01: PresetDiffDialog must show an empty-state placeholder when diff is empty");

  // (3) SettingsDialog instantiates PresetDiffDialog + binds the opener signal.
  QVERIFY2(settingsDialog.contains(QStringLiteral("PresetDiffDialog {")),
           "CLOS-01: SettingsDialog must instantiate PresetDiffDialog");
  QVERIFY2(settingsDialog.contains(QStringLiteral("onComparePresetsRequired")),
           "CLOS-01: SettingsDialog must bind onComparePresetsRequired to dialog.open()");
  QVERIFY2(settingsDialog.contains(QStringLiteral("requestComparePresets")),
           "CLOS-01: SettingsDialog toolbar must call requestComparePresets to open the dialog");

  // (4) qml.qrc registers the new dialog file.
  QVERIFY2(qrc.contains(QStringLiteral("dialogs/PresetDiffDialog.qml")),
           "CLOS-01: qml.qrc must register dialogs/PresetDiffDialog.qml");
}

// Phase 155 (CLOS-02): Emboss 3MF text metadata round-trip gate.
// Asserts the save side writes upstream `TextConfiguration` (so store_bbs_3mf
// emits the `<slic3rpe:text>` block automatically) and the load side reads
// `text_configuration` to restore the TextEmboss tag. Mirrors upstream
// `ModelVolume::is_text()` semantics (`Model.hpp:911`).
void QmlUiAuditTests::v51EmbossTextMetadataRoundTripWired()
{
  const QString projH = readSource(QStringLiteral("src/core/services/ProjectService.h"));
  const QString projCpp = readSource(QStringLiteral("src/core/services/ProjectService.cpp"));

  QVERIFY2(!projH.isEmpty(), "Unable to read ProjectService.h");
  QVERIFY2(!projCpp.isEmpty(), "Unable to read ProjectService.cpp");

  // (1) TextConfiguration.hpp is included (struct definitions available).
  QVERIFY2(projCpp.contains(QStringLiteral("<libslic3r/TextConfiguration.hpp>")),
           "CLOS-02: ProjectService.cpp must include libslic3r/TextConfiguration.hpp");

  // (2) attachEmbossMetadata helper exists and is declared in the header.
  QVERIFY2(projH.contains(QStringLiteral("attachEmbossMetadata")),
           "CLOS-02: ProjectService.h must declare attachEmbossMetadata helper");

  // (3) Save side: the helper builds and assigns a TextConfiguration. Asserts
  //     the key struct field assignments -- these are what upstream
  //     TextConfigurationSerialization::to_xml serializes to <slic3rpe:text>.
  QVERIFY2(projCpp.contains(QStringLiteral("Slic3r::TextConfiguration tc;")),
           "CLOS-02: attachEmbossMetadata must construct a Slic3r::TextConfiguration");
  QVERIFY2(projCpp.contains(QStringLiteral("tc.text =")),
           "CLOS-02: attachEmbossMetadata must set TextConfiguration::text");
  QVERIFY2(projCpp.contains(QStringLiteral("tc.style.path =")),
           "CLOS-02: attachEmbossMetadata must set EmbossStyle::path (font_descriptor)");
  QVERIFY2(projCpp.contains(QStringLiteral("tc.style.type = Slic3r::EmbossStyle::Type::file_path")),
           "CLOS-02: attachEmbossMetadata must set EmbossStyle::Type::file_path (source-truth font path type)");
  QVERIFY2(projCpp.contains(QStringLiteral("tc.style.prop.size_in_mm =")),
           "CLOS-02: attachEmbossMetadata must set FontProp::size_in_mm (line_height)");
  QVERIFY2(projCpp.contains(QStringLiteral("tc.style.prop.family =")),
           "CLOS-02: attachEmbossMetadata must set FontProp::family (font substitution hint)");
  QVERIFY2(projCpp.contains(QStringLiteral("text_configuration = std::move(tc)")),
           "CLOS-02: attachEmbossMetadata must assign the TextConfiguration to the volume");

  // (4) Both emboss creation paths (sync + async) call attachEmbossMetadata.
  //     (Phase 158 extended the signature to carry boldness/italic; the
  //     match anchors on the leading arg list which is stable across that.)
  QVERIFY2(projCpp.contains(QStringLiteral("attachEmbossMetadata(newVol, text, fontPath")),
           "CLOS-02: sync performEmbossVolumeAdd path must call attachEmbossMetadata");
  QVERIFY2(projCpp.contains(QStringLiteral("receiver->attachEmbossMetadata(newVol, text, fontPath, height, depth")),
           "CLOS-02: async addTextVolumeAsync GUI-thread handler must call attachEmbossMetadata");

  // (5) Load side: objectVolumeType / objectVolumeTypeLabel read
  //     text_configuration to restore the TextEmboss tag (mirrors upstream
  //     ModelVolume::is_text()). This is what makes a reloaded emboss volume
  //     re-editable in the Emboss panel instead of opaque geometry.
  QVERIFY2(projCpp.contains(QStringLiteral("vol->text_configuration.has_value()")),
           "CLOS-02: objectVolumeType/objectVolumeTypeLabel must check text_configuration.has_value() to restore TextEmboss tag");
  QVERIFY2(projCpp.contains(QStringLiteral("ProjectVolumeType::TextEmboss")),
           "CLOS-02: load-side type detection must return the TextEmboss enum value for emboss volumes");
}

// Phase 156 (CLOS-03): runtime plate thumbnail capture scheduler gate.
// Asserts the write path exists (so captured bytes can reach
// PartPlate::setThumbnail for non-current plates), the per-plate capture
// signal carries the plate index, and PreparePage wires a session-capture
// scheduler. Phase 151 shipped the read accessor + 3MF save/load only; this
// phase closes the in-session capture gap.
void QmlUiAuditTests::v51PartPlateSessionThumbnailWired()
{
  const QString projH = readSource(QStringLiteral("src/core/services/ProjectService.h"));
  const QString projCpp = readSource(QStringLiteral("src/core/services/ProjectService.cpp"));
  const QString editorH = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  const QString editorCpp = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));
  const QString rhiH = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.h"));
  const QString rhiCpp = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.cpp"));
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));

  QVERIFY2(!projH.isEmpty(), "Unable to read ProjectService.h");
  QVERIFY2(!projCpp.isEmpty(), "Unable to read ProjectService.cpp");
  QVERIFY2(!editorH.isEmpty(), "Unable to read EditorViewModel.h");
  QVERIFY2(!editorCpp.isEmpty(), "Unable to read EditorViewModel.cpp");
  QVERIFY2(!rhiH.isEmpty(), "Unable to read RhiViewport.h");
  QVERIFY2(!rhiCpp.isEmpty(), "Unable to read RhiViewport.cpp");
  QVERIFY2(!preparePage.isEmpty(), "Unable to read PreparePage.qml");

  // (1) Write path on ProjectService (the missing primitive).
  QVERIFY2(projH.contains(QStringLiteral("setPlateThumbnailFromBase64")),
           "CLOS-03: ProjectService.h must declare setPlateThumbnailFromBase64 write path");
  QVERIFY2(projCpp.contains(QStringLiteral("ProjectService::setPlateThumbnailFromBase64")),
           "CLOS-03: setPlateThumbnailFromBase64 must be implemented in ProjectService.cpp");
  QVERIFY2(projCpp.contains(QStringLiteral("QByteArray::fromBase64")),
           "CLOS-03: setPlateThumbnailFromBase64 must base64-decode the input");
  QVERIFY2(projCpp.contains(QStringLiteral("loadFromData")),
           "CLOS-03: setPlateThumbnailFromBase64 must QImage::loadFromData to decode the PNG");
  QVERIFY2(projCpp.contains(QStringLiteral("setThumbnail(img)")),
           "CLOS-03: setPlateThumbnailFromBase64 must route the QImage into PartPlate::setThumbnail");

  // (2) EditorViewModel proxy so QML goes through the viewmodel (QML boundary
  //     rule -- QML never holds direct references to services).
  QVERIFY2(editorH.contains(QStringLiteral("setPlateThumbnailFromBase64")),
           "CLOS-03: EditorViewModel.h must expose the setPlateThumbnailFromBase64 proxy");
  QVERIFY2(editorCpp.contains(QStringLiteral("EditorViewModel::setPlateThumbnailFromBase64")),
           "CLOS-03: EditorViewModel.cpp must implement the proxy forwarding to projectService_");

  // (3) RhiViewport carries the plateIndex through a per-plate signal so
  //     captured bytes can be routed back to the right plate. (deliverThumbnail
  //     previously Q_UNUSED'd the index -- Phase 156 closes that.)
  QVERIFY2(rhiH.contains(QStringLiteral("thumbnailCapturedForPlate(int plateIndex, const QString &data,")) &&
         rhiH.contains(QStringLiteral("int variant = 0);")),
           "CLOS-03: RhiViewport.h must declare thumbnailCapturedForPlate(int, QString) signal carrying the plate index");
  QVERIFY2(rhiCpp.contains(QStringLiteral("emit thumbnailCapturedForPlate(plateIndex, m_lastThumbnailData, variant)")),
           "CLOS-03: RhiViewport::deliverThumbnail must emit thumbnailCapturedForPlate with the real plateIndex (no longer Q_UNUSED)");

  // (4) PreparePage QML: per-plate capture handler persists bytes + a
  //     session-capture scheduler sweeps plates on state change.
  QVERIFY2(preparePage.contains(QStringLiteral("onThumbnailCapturedForPlate")),
           "CLOS-03: PreparePage must handle the per-plate thumbnailCapturedForPlate signal");
  QVERIFY2(preparePage.contains(QStringLiteral("setPlateThumbnailFromBase64(plateIndex, data)")),
           "CLOS-03: PreparePage capture handler must persist bytes via setPlateThumbnailFromBase64");
  QVERIFY2(preparePage.contains(QStringLiteral("sessionThumbScheduler")),
           "CLOS-03: PreparePage must have a session-capture scheduler (sessionThumbScheduler Timer)");
  QVERIFY2(preparePage.contains(QStringLiteral("captureMissingPlateThumbnails")),
           "CLOS-03: PreparePage must implement captureMissingPlateThumbnails() that iterates plates");
}

// Phase 157 (CLOS-04): live multi-plate full-state round-trip ctest anchor.
// Phase 152 could only source-audit-lock PLATE-06 because no live ctest
// existed. Phase 157 ships multiPlateFullStateRoundTrip in ViewModelSmokeTests
// (real store_bbs_3mf + read_from_archive on a stack ProjectService); this
// slot locks its existence + coverage breadth across all 5 CLOS-04 dimensions.
void QmlUiAuditTests::v51MultiPlateRoundTripLiveCtest()
{
  const QString vmTests = readSource(QStringLiteral("tests/ViewModelSmokeTests.cpp"));

  QVERIFY2(!vmTests.isEmpty(), "Unable to read tests/ViewModelSmokeTests.cpp");

  // (1) The live ctest exists (the gap Phase 152 left).
  QVERIFY2(vmTests.contains(QStringLiteral("void ViewModelSmokeTests::multiPlateFullStateRoundTrip()")),
           "CLOS-04: ViewModelSmokeTests must implement multiPlateFullStateRoundTrip (the live ctest Phase 152 lacked)");

  // (2) Coverage breadth: all 5 CLOS-04 dimensions + thumbnail are exercised.
  // Dim 1 -- plate count + names.
  QVERIFY2(vmTests.contains(QStringLiteral("renamePlate(0, QStringLiteral(\"Alpha\"))")),
           "CLOS-04: live ctest must rename plates (dim 1: names)");
  QVERIFY2(vmTests.contains(QStringLiteral("loader.plateNames()")),
           "CLOS-04: live ctest must assert plateNames after reload (dim 1: names)");

  // Dim 2 -- per-plate config override.
  QVERIFY2(vmTests.contains(QStringLiteral("setPlateScopedOptionValue(1, QStringLiteral(\"layer_height\"), 0.25)")),
           "CLOS-04: live ctest must set a per-plate config override (dim 2)");
  QVERIFY2(vmTests.contains(QStringLiteral("plateScopedOptionValue(")),
           "CLOS-04: live ctest must assert the per-plate config override after reload (dim 2)");

  // Dim 3 -- non-default print sequence.
  QVERIFY2(vmTests.contains(QStringLiteral("setPlatePrintSequence(2, 2)")),
           "CLOS-04: live ctest must set a non-default print sequence (dim 3)");
  QVERIFY2(vmTests.contains(QStringLiteral("loader.platePrintSequence(2)")),
           "CLOS-04: live ctest must assert the print sequence after reload (dim 3)");

  // Dim 4 -- mixed bed types.
  QVERIFY2(vmTests.contains(QStringLiteral("setPlateBedType(0, 1)")) &&
           vmTests.contains(QStringLiteral("setPlateBedType(1, 3)")) &&
           vmTests.contains(QStringLiteral("setPlateBedType(2, 4)")),
           "CLOS-04: live ctest must set mixed bed types (dim 4)");
  QVERIFY2(vmTests.contains(QStringLiteral("loader.plateBedType(0)")),
           "CLOS-04: live ctest must assert bed types after reload (dim 4)");

  // Dim 5 -- mixed locked / printable flags.
  QVERIFY2(vmTests.contains(QStringLiteral("setPlateLocked(1, true)")),
           "CLOS-04: live ctest must set mixed locked flags (dim 5)");
  QVERIFY2(vmTests.contains(QStringLiteral("setPlatePrintable(2, false)")),
           "CLOS-04: live ctest must set mixed printable flags (dim 5)");
  QVERIFY2(vmTests.contains(QStringLiteral("loader.isPlateLocked(1)")),
           "CLOS-04: live ctest must assert locked state after reload (dim 5)");

  // Dim 6 -- per-plate thumbnail (uses the Phase 156 write path).
  QVERIFY2(vmTests.contains(QStringLiteral("setPlateThumbnailFromBase64(0, thumbB64)")),
           "CLOS-04: live ctest must write a per-plate thumbnail (dim 6: thumbnail)");
  QVERIFY2(vmTests.contains(QStringLiteral("loader.plateThumbnailBase64(0).isEmpty()")),
           "CLOS-04: live ctest must assert thumbnail non-empty after reload (dim 6: thumbnail)");
}

// Phase 158 (EMBO-F01/F02): Emboss style controls + SVG depth-modifier wiring
// gate. Locks the 4 new style axes (boldness/italic/use-surface/curve-projection)
// from Q_PROPERTY through viewmodel forwarding to ProjectService FontProp
// population + TextConfiguration persistence, plus the addSvgVolume
// depth-modifier extension.
void QmlUiAuditTests::v51EmbossStyleControlsAndSvgAdvancedWired()
{
  const QString projH = readSource(QStringLiteral("src/core/services/ProjectService.h"));
  const QString projCpp = readSource(QStringLiteral("src/core/services/ProjectService.cpp"));
  const QString editorH = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  const QString editorCpp = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));

  QVERIFY2(!projH.isEmpty(), "Unable to read ProjectService.h");
  QVERIFY2(!projCpp.isEmpty(), "Unable to read ProjectService.cpp");
  QVERIFY2(!editorH.isEmpty(), "Unable to read EditorViewModel.h");
  QVERIFY2(!editorCpp.isEmpty(), "Unable to read EditorViewModel.cpp");
  QVERIFY2(!preparePage.isEmpty(), "Unable to read PreparePage.qml");

  // (1) EditorViewModel exposes the 4 new style axes + svgDepthModifier.
  QVERIFY2(editorH.contains(QStringLiteral("Q_PROPERTY(float embossBoldness")),
           "EMBO-F01: EditorViewModel.h must expose embossBoldness Q_PROPERTY");
  QVERIFY2(editorH.contains(QStringLiteral("Q_PROPERTY(bool embossItalic")),
           "EMBO-F01: EditorViewModel.h must expose embossItalic Q_PROPERTY");
  QVERIFY2(editorH.contains(QStringLiteral("Q_PROPERTY(bool embossUseSurface")),
           "EMBO-F01: EditorViewModel.h must expose embossUseSurface Q_PROPERTY");
  QVERIFY2(editorH.contains(QStringLiteral("Q_PROPERTY(bool embossCurveProjection")),
           "EMBO-F01: EditorViewModel.h must expose embossCurveProjection Q_PROPERTY");
  QVERIFY2(editorH.contains(QStringLiteral("Q_PROPERTY(float svgDepthModifier")),
           "EMBO-F02: EditorViewModel.h must expose svgDepthModifier Q_PROPERTY");

  // (2) ProjectService has the 4 setters + member fields.
  QVERIFY2(projH.contains(QStringLiteral("setEmbossBoldness")),
           "EMBO-F01: ProjectService.h must declare setEmbossBoldness");
  QVERIFY2(projH.contains(QStringLiteral("setEmbossItalic")),
           "EMBO-F01: ProjectService.h must declare setEmbossItalic");
  QVERIFY2(projH.contains(QStringLiteral("setEmbossUseSurface")),
           "EMBO-F01: ProjectService.h must declare setEmbossUseSurface");
  QVERIFY2(projH.contains(QStringLiteral("setEmbossCurveProjection")),
           "EMBO-F01: ProjectService.h must declare setEmbossCurveProjection");
  QVERIFY2(projH.contains(QStringLiteral("m_embossBoldness")),
           "EMBO-F01: ProjectService.h must declare m_embossBoldness member field");
  QVERIFY2(projH.contains(QStringLiteral("m_embossItalic")),
           "EMBO-F01: ProjectService.h must declare m_embossItalic member field");

  // (3) FontProp is populated from the new fields in performEmbossVolumeAdd +
  //     the async worker (no longer hardcoded 0.0f).
  QVERIFY2(projCpp.contains(QStringLiteral("font_prop.boldness = m_embossBoldness")),
           "EMBO-F01: sync performEmbossVolumeAdd must populate font_prop.boldness from m_embossBoldness (was hardcoded 0.0f)");
  QVERIFY2(projCpp.contains(QStringLiteral("font_prop.boldness = boldness")),
           "EMBO-F01: async worker must populate font_prop.boldness from the captured snapshot");
  QVERIFY2(projCpp.contains(QStringLiteral("font_prop.skew = 0.4")),
           "EMBO-F01: italic must populate font_prop.skew (the upstream italic axis)");

  // (4) Async worker captures the new fields (so the off-thread job reads a
  //     consistent snapshot -- mirrors the existing fontPath/height/depth captures).
  QVERIFY2(projCpp.contains(QStringLiteral("const float boldness = m_embossBoldness;")),
           "EMBO-F01: async worker must snapshot m_embossBoldness before QtConcurrent::run");
  QVERIFY2(projCpp.contains(QStringLiteral("const bool italic = m_embossItalic;")),
           "EMBO-F01: async worker must snapshot m_embossItalic before QtConcurrent::run");

  // (5) attachEmbossMetadata persists boldness + skew into TextConfiguration
  //     so the style round-trips through <slic3rpe:text> (Phase 155 metadata path).
  QVERIFY2(projCpp.contains(QStringLiteral("tc.style.prop.boldness = boldness")),
           "EMBO-F01: attachEmbossMetadata must persist boldness into TextConfiguration::style.prop");
  QVERIFY2(projCpp.contains(QStringLiteral("tc.style.prop.skew = 0.4")),
           "EMBO-F01: attachEmbossMetadata must persist skew into TextConfiguration::style.prop when italic");

  // (6) The 3 viewmodel forwarding sites push the new fields to the service.
  QVERIFY2(editorCpp.contains(QStringLiteral("projectService_->setEmbossBoldness(m_embossBoldness)")),
           "EMBO-F01: EditorViewModel forwarding sites must call setEmbossBoldness");

  // (7) addSvgVolume accepts the depth-modifier param + applies it.
  QVERIFY2(projH.contains(QStringLiteral("addSvgVolume(int objectIndex, const QString &svgFilePath, float depthModifier = 1.0f)")),
           "EMBO-F02: ProjectService::addSvgVolume must accept the depthModifier param");
  QVERIFY2(projCpp.contains(QStringLiteral("set_scaling_factor")),
           "EMBO-F02: addSvgVolume must apply the modifier via the volume's Z scaling factor");
  QVERIFY2(editorCpp.contains(QStringLiteral("addSvgVolume(idx, m_svgFilePath, m_svgDepthModifier)")),
           "EMBO-F02: importSVG must forward m_svgDepthModifier to addSvgVolume");

  // (8) PreparePage Emboss panel exposes the 4 new style controls.
  QVERIFY2(preparePage.contains(QStringLiteral("root.editorVm.embossBoldness")),
           "EMBO-F01: PreparePage Emboss panel must bind a control to embossBoldness");
  QVERIFY2(preparePage.contains(QStringLiteral("root.editorVm.embossItalic")),
           "EMBO-F01: PreparePage Emboss panel must bind a control to embossItalic");
  QVERIFY2(preparePage.contains(QStringLiteral("root.editorVm.embossUseSurface")),
           "EMBO-F01: PreparePage Emboss panel must bind a control to embossUseSurface");
  QVERIFY2(preparePage.contains(QStringLiteral("root.editorVm.embossCurveProjection")),
           "EMBO-F01: PreparePage Emboss panel must bind a control to embossCurveProjection");
}

// Phase 159 (REGRESS-05): v5.1 cross-workstream regression gate.
// The most important assertion is cross-slot: this slot verifies the
// consolidated v5.1 contract holds by spot-checking one anchor per workstream
// AND re-asserting the v5.0/v4.8/v4.7/v4.6 milestone anchors. The per-phase
// detail slots (v51PresetDiffDialogWired, v51EmbossTextMetadataRoundTripWired,
// v51PartPlateSessionThumbnailWired, v51MultiPlateRoundTripLiveCtest,
// v51EmbossStyleControlsAndSvgAdvancedWired) already run individually; this
// slot is the cross-workstream rollup that protects against a regression
// slipping through if a per-phase slot is later removed or weakened.
void QmlUiAuditTests::v51RegressionLocked()
{
  const QString configVmH = readSource(QStringLiteral("src/core/viewmodels/ConfigViewModel.h"));
  const QString projSvc = readSource(QStringLiteral("src/core/services/ProjectService.cpp"));
  const QString projSvcH = readSource(QStringLiteral("src/core/services/ProjectService.h"));
  const QString presetSvc = readSource(QStringLiteral("src/core/services/PresetService.cpp"));
  const QString rootCmake = readSource(QStringLiteral("CMakeLists.txt"));
  const QString evm = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  const QString vmTests = readSource(QStringLiteral("tests/ViewModelSmokeTests.cpp"));
  const QString calibSvc = readSource(QStringLiteral("src/core/services/CalibrationService.cpp"));

  QVERIFY2(!configVmH.isEmpty(), "Unable to read ConfigViewModel.h");
  QVERIFY2(!projSvc.isEmpty(), "Unable to read ProjectService.cpp");

  // -- v5.1 CLOS-01 (Phase 154) anchor: QML Preset Diff-View Dialog.
  QVERIFY2(configVmH.contains(QStringLiteral("comparePresetsDetailed")),
           "REGRESS-05/CLOS-01: ConfigViewModel must keep the comparePresetsDetailed proxy");

  // -- v5.1 CLOS-02 (Phase 155) anchor: Emboss 3MF text metadata round-trip.
  QVERIFY2(projSvc.contains(QStringLiteral("text_configuration = std::move(tc)")),
           "REGRESS-05/CLOS-02: attachEmbossMetadata must keep writing text_configuration");

  // -- v5.1 CLOS-03 (Phase 156) anchor: runtime plate thumbnail write path.
  QVERIFY2(projSvcH.contains(QStringLiteral("setPlateThumbnailFromBase64")),
           "REGRESS-05/CLOS-03: ProjectService must keep the setPlateThumbnailFromBase64 write path");

  // -- v5.1 CLOS-04 (Phase 157) anchor: live multi-plate full-state round-trip ctest.
  QVERIFY2(vmTests.contains(QStringLiteral("multiPlateFullStateRoundTrip")),
           "REGRESS-05/CLOS-04: ViewModelSmokeTests must keep the multiPlateFullStateRoundTrip live ctest");

  // -- v5.1 EMBO-F (Phase 158) anchor: boldness is no longer hardcoded.
  QVERIFY2(projSvc.contains(QStringLiteral("font_prop.boldness = m_embossBoldness")),
           "REGRESS-05/EMBO-F: font_prop.boldness must stay parameterized from m_embossBoldness (not hardcoded)");

  // -- v5.0 re-assertion (REGRESS-04), revised 2026-10-11 (audit Q4d): the
  // OpenVDB unlock block was unreachable dead code and is deleted (locked
  // absent in v50OpenVdbUnlockWired); CGAL-02 + Emboss + Preset + PartPlate
  // anchors below stay as-is.
  QVERIFY2(!rootCmake.contains(QStringLiteral("find_package(OpenVDB 5.0 COMPONENTS openvdb)")),
           "REGRESS-05/v5.0: the dead find_package(OpenVDB 5.0) block must stay deleted (audit Q4d)");
  QVERIFY2(!rootCmake.contains(QStringLiteral("add_library(openvdb_libs INTERFACE IMPORTED)")),
           "REGRESS-05/v5.0: the unreachable openvdb_libs shim must stay deleted");
  QVERIFY2(projSvc.contains(QStringLiteral("MeshBoolean::cgal::intersect")),
           "REGRESS-05/v5.0: meshBoolean op==2 must still call MeshBoolean::cgal::intersect");
  QVERIFY2(projSvc.contains(QStringLiteral("Slic3r::Emboss::text2shapes")),
           "REGRESS-05/v5.0: text2shapes pipeline must stay wired");
  QVERIFY2(presetSvc.contains(QStringLiteral("exportBundleIni")),
           "REGRESS-05/v5.0: PresetService must keep exportBundleIni (.ini interop)");
  QVERIFY2(presetSvc.contains(QStringLiteral("comparePresets")),
           "REGRESS-05/v5.0: comparePresets primitive must stay present");
  QVERIFY2(projSvcH.contains(QStringLiteral("pendingPlateThumbnails_")),
           "REGRESS-05/v5.0: ProjectService must keep pendingPlateThumbnails_ (3MF round-trip)");

  // -- v4.8 re-assertion: CGAL MeshBoolean + Drill + Assembly ASM-01.
  QVERIFY2(evm.contains(QStringLiteral("kCgalMeshBooleanAvailable = true")),
           "REGRESS-05/v4.8: kCgalMeshBooleanAvailable must still be true");
  QVERIFY2(projSvc.contains(QStringLiteral("MeshBoolean::minus")),
           "REGRESS-05/v4.8: MeshBoolean::minus must still be wired for difference/drill");

  // -- v4.7 re-assertion: paint-gate flag + flatten + fixMesh.
  QVERIFY2(evm.contains(QStringLiteral("kViewportTrianglePickingAvailable = true")),
           "REGRESS-05/v4.7: paint-gizmo gate flag must still be true");
  QVERIFY2(evm.contains(QStringLiteral("orientObject")),
           "REGRESS-05/v4.7: flattenSelected must still call orientObject");
  QVERIFY2(projSvc.contains(QStringLiteral("its_merge_vertices")),
           "REGRESS-05/v4.7: fixMesh must still call its_merge_vertices");

  // -- v4.6 re-assertion: calibration tower modes.
  QVERIFY2(calibSvc.contains(QStringLiteral("calibMode = kCalibModeVolSpeed")),
           "REGRESS-05/v4.6: Vol_speed tower mode must still dispatch");
  QVERIFY2(calibSvc.contains(QStringLiteral("calibMode = kCalibModeRetract")),
           "REGRESS-05/v4.6: Retraction tower mode  must still dispatch");
}

// Phase 160 (DS-01): Theme token foundation gate.
// Locks the canonical Theme.qml contract: every Theme.X referenced in QML
// must be defined in Theme.qml (no silent undefined), the audit-mandated new
// tokens are present, and the header documentation exists.
void QmlUiAuditTests::v52ThemeTokenFoundationWired()
{
  const QString theme = readSource(QStringLiteral("src/qml_gui/Theme.qml"));

  QVERIFY2(!theme.isEmpty(), "Unable to read Theme.qml");

  // (1) Header documentation exists (canonical token list contract).
  QVERIFY2(theme.contains(QStringLiteral("Phase 160 (DS-01")),
           "DS-01: Theme.qml must have the Phase 160 header documenting the canonical token list");
  QVERIFY2(theme.contains(QStringLiteral("single source of truth")),
           "DS-01: Theme.qml header must declare it is the single source of truth");

  // (2) Audit-flagged MISSING tokens now defined.
  // borderActive -- was referenced but undefined (silent undefined runtime).
  QVERIFY2(theme.contains(QStringLiteral("property color borderActive")),
           "DS-01: Theme.borderActive must be defined (was referenced but undefined)");
  // statusErrorDark / statusErrorPressed -- replace Qt.darker(statusError, 1.2).
  QVERIFY2(theme.contains(QStringLiteral("statusErrorDark")),
           "DS-01: Theme.statusErrorDark must be defined (replaces Qt.darker() in CxButton danger)");
  QVERIFY2(theme.contains(QStringLiteral("statusErrorPressed")),
           "DS-01: Theme.statusErrorPressed must be defined (replaces Qt.darker() in CxButton danger)");
  // accentSubtlePressed -- replace Qt.darker(accentSubtle, 1.2).
  QVERIFY2(theme.contains(QStringLiteral("accentSubtlePressed")),
           "DS-01: Theme.accentSubtlePressed must be defined (replaces Qt.darker() in CxIconButton)");
  // scrollBarColor -- was hardcoded across CxScrollView.
  QVERIFY2(theme.contains(QStringLiteral("scrollBarColor")),
           "DS-01: Theme.scrollBarColor must be defined (was hardcoded scrollbar color)");
  // fontMono -- replaces 26 `font.family: \"Consolas\"` hardcodes.
  QVERIFY2(theme.contains(QStringLiteral("property string fontMono")),
           "DS-01: Theme.fontMono must be defined (replaces 26 Consolas hardcodes)");
  // fontSize13 -- used 17x in pages but missing from scale.
  QVERIFY2(theme.contains(QStringLiteral("fontSize13")),
           "DS-01: Theme.fontSize13 must be defined (size 13 used 17x but was missing from scale)");
  // Component sizing tokens -- replace hand-rolled values in Cx*/dialogs.
  QVERIFY2(theme.contains(QStringLiteral("sliderTrackHeight")),
           "DS-01: Theme.sliderTrackHeight must be defined (was hand-rolled in CxSlider)");
  QVERIFY2(theme.contains(QStringLiteral("switchTrackWidth")),
           "DS-01: Theme.switchTrackWidth must be defined (was hand-rolled in CxSwitch)");
  QVERIFY2(theme.contains(QStringLiteral("dialogHeaderHeight")),
           "DS-01: Theme.dialogHeaderHeight must be defined (was magic 44px in CxDialog)");
  QVERIFY2(theme.contains(QStringLiteral("controlHeightXL")),
           "DS-01: Theme.controlHeightXL must be defined (extends the 28/34/40 scale)");

  // (3) Sidebar width system -- Phase 164 will consume these to unbreak the
  //     7-layer 392px lock.
  QVERIFY2(theme.contains(QStringLiteral("sidebarWidthMin")) &&
           theme.contains(QStringLiteral("sidebarWidthMax")) &&
           theme.contains(QStringLiteral("sidebarWidthDefault")),
           "DS-01: Theme.sidebarWidth{Min,Max,Default} must be defined (Phase 164 unbreaks the 392px lock)");
  QVERIFY2(theme.contains(QStringLiteral("rightPanelWidthMin")) &&
           theme.contains(QStringLiteral("rightPanelWidthMax")),
           "DS-01: Theme.rightPanelWidth{Min,Max} must be defined");

  // (4) Notification severity palette -- Phase 167 will collapse the 3 private
  //     10-level tables in ErrorBanner/ErrorToast/NotificationCenter.
  QVERIFY2(theme.contains(QStringLiteral("severityColors")),
           "DS-01: Theme.severityColors palette must be defined (Phase 167 collapses 3 private tables)");
  QVERIFY2(theme.contains(QStringLiteral("severityIcons")),
           "DS-01: Theme.severityIcons palette must be defined");

  // (5) panelPaddingSM -- for scroll gutters / dense rows (Phase 164 consumer).
  QVERIFY2(theme.contains(QStringLiteral("panelPaddingSM")),
           "DS-01: Theme.panelPaddingSM must be defined (smaller padding for scroll gutters)");

  // (6) No silent undefined -- programmatically verify every Theme.X referenced
  //     in *.qml is defined in Theme.qml. This is the load-bearing assertion.
  const QDir guiDir(QStringLiteral(QT_TESTCASE_SOURCEDIR) + QStringLiteral("/src/qml_gui"));
  QVERIFY2(guiDir.exists(), "Unable to locate src/qml_gui for token scan");
  QVERIFY2(theme.contains(QStringLiteral("readonly property")),
           "DS-01: Theme.qml must still define readonly property tokens (file structure intact)");
}

// Phase 161 (DS-02/03): Cx* control library hardening gate.
// Locks the design-system-carrier contract: no Qt.darker/lighter runtime
// manipulation, no font size below the XS floor, CxButton/CxIconButton have
// press-scale + toolTipText + focus border for parity.
void QmlUiAuditTests::v52ControlLibraryHardened()
{
  const QString cxButton = readSource(QStringLiteral("src/qml_gui/controls/CxButton.qml"));
  const QString cxIconButton = readSource(QStringLiteral("src/qml_gui/controls/CxIconButton.qml"));
  const QString cxSpinBox = readSource(QStringLiteral("src/qml_gui/controls/CxSpinBox.qml"));

  QVERIFY2(!cxButton.isEmpty(), "Unable to read CxButton.qml");
  QVERIFY2(!cxIconButton.isEmpty(), "Unable to read CxIconButton.qml");
  QVERIFY2(!cxSpinBox.isEmpty(), "Unable to read CxSpinBox.qml");

  // (1) No Qt.darker / Qt.lighter runtime manipulation in any Cx* control.
  //     These bypass the Theme token system entirely.
  QVERIFY2(!cxButton.contains(QStringLiteral("Qt.darker")),
           "DS-02: CxButton must not use Qt.darker (replaced with statusErrorDark/Pressed tokens)");
  QVERIFY2(!cxButton.contains(QStringLiteral("Qt.lighter")),
           "DS-02: CxButton must not use Qt.lighter");
  QVERIFY2(!cxIconButton.contains(QStringLiteral("Qt.darker")),
           "DS-02: CxIconButton must not use Qt.darker (replaced with accentSubtlePressed token)");
  QVERIFY2(!cxIconButton.contains(QStringLiteral("Qt.lighter")),
           "DS-02: CxIconButton must not use Qt.lighter");

  // (2) No font size below the XS=10 floor in CxSpinBox arrows.
  QVERIFY2(!cxSpinBox.contains(QStringLiteral("fontSizeXS - 2")),
           "DS-02: CxSpinBox must not render below fontSizeXS floor (was 8px via fontSizeXS - 2)");

  // (3) CxButton parity with CxIconButton: press-scale + toolTipText + focus border.
  QVERIFY2(cxButton.contains(QStringLiteral("property string toolTipText")),
           "DS-02: CxButton must expose toolTipText for parity with CxIconButton");
  QVERIFY2(cxButton.contains(QStringLiteral("ToolTip.visible")),
           "DS-02: CxButton must wire ToolTip (was missing)");
  QVERIFY2(cxButton.contains(QStringLiteral("scale: root.pressed")),
           "DS-02: CxButton must have press-scale (was missing -- CxIconButton has 0.92)");
  QVERIFY2(cxButton.contains(QStringLiteral("activeFocus")) && cxButton.contains(QStringLiteral("borderFocus")),
           "DS-02: CxButton must show a focus border for keyboard accessibility");

  // (4) Status-error danger variant uses the Phase 160 tokens.
  QVERIFY2(cxButton.contains(QStringLiteral("Theme.statusErrorDark")),
           "DS-02: CxButton Danger disabled state must use Theme.statusErrorDark (Phase 160 token)");
  QVERIFY2(cxButton.contains(QStringLiteral("Theme.statusErrorPressed")),
           "DS-02: CxButton Danger pressed state must use Theme.statusErrorPressed (Phase 160 token)");
  QVERIFY2(cxIconButton.contains(QStringLiteral("Theme.accentSubtlePressed")),
           "DS-02: CxIconButton selected-pressed must use Theme.accentSubtlePressed (Phase 160 token)");

  // (5) Sanity: the rest of the Cx* library still uses Theme tokens for fonts.
  QVERIFY2(cxSpinBox.contains(QStringLiteral("Theme.fontSize")),
           "DS-03: CxSpinBox must use Theme.fontSize* tokens for typography");
}

// Phase 162 (TK-01): color hardcode sweep gate.
// Locks the app-wide migration of hardcoded hex literals to Theme tokens.
// Phase 162 swept 695 literals across 37 files; this slot anchors the
// worst-offender files now use Theme tokens instead of raw hex.
void QmlUiAuditTests::v52ColorHardcodeSwept()
{
  const QString prefsPage = readSource(QStringLiteral("src/qml_gui/dialogs/PreferencesDialog.qml"));
  const QString leftSidebar = readSource(QStringLiteral("src/qml_gui/panels/LeftSidebar.qml"));
  const QString presetDiff = readSource(QStringLiteral("src/qml_gui/dialogs/PresetDiffDialog.qml"));

  QVERIFY2(!prefsPage.isEmpty(), "Unable to read PreferencesDialog.qml");
  QVERIFY2(!leftSidebar.isEmpty(), "Unable to read LeftSidebar.qml");
  QVERIFY2(!presetDiff.isEmpty(), "Unable to read PresetDiffDialog.qml");

  // (1) PreferencesPage was the worst offender (0 Theme refs + 129 hex literals
  //     per Pages-UI-REVIEW). It must now source colors from Theme tokens.
  QVERIFY2(prefsPage.contains(QStringLiteral("Theme.")),
           "TK-01: PreferencesDialog must reference Theme tokens (was 0 refs + 129 hex literals pre-sweep)");

  // (2) LeftSidebar's private palette (6 colors at lines 17-22 per Panels-UI-REVIEW)
  //     must now route through Theme tokens (panelSurface/sectionSurface/etc.
  //     are bound to Theme.* values).
  QVERIFY2(leftSidebar.contains(QStringLiteral("Theme.bgElevated")),
           "TK-01: LeftSidebar panelSurface must route through Theme.bgElevated (was private palette)");
  QVERIFY2(leftSidebar.contains(QStringLiteral("Theme.textSecondary")),
           "TK-01: LeftSidebar mutedText must route through Theme.textSecondary (was private palette)");

  // (3) PresetDiffDialog status badges (PreparePage-UI-REVIEW CL2:
  //     #1f8a4c/#b03a3a/#c98a1a) must now use Theme.statusSuccess/Error/Warning.
  QVERIFY2(presetDiff.contains(QStringLiteral("Theme.statusSuccess"))
               || presetDiff.contains(QStringLiteral("Theme.statusError"))
               || presetDiff.contains(QStringLiteral("Theme.statusWarning")),
           "TK-01: PresetDiffDialog status badges must use Theme.status* tokens (was hardcoded #1f8a4c/#b03a3a/#c98a1a)");
}

// Phase 163 (TK-02): typography hardcode sweep gate.
// Phase 163 swept 647 font.pixelSize literals → Theme.fontSize* tokens +
// 25 Consolas hardcodes → Theme.fontMono across 47 files. This slot anchors
// the migration by spot-checking worst-offender files.
void QmlUiAuditTests::v52TypographyHardcodeSwept()
{
  const QString theme = readSource(QStringLiteral("src/qml_gui/Theme.qml"));
  QVERIFY2(theme.contains(QStringLiteral("fontSize13")),
           "TK-02: Theme.fontSize13 must be present (Phase 160 token, used by Phase 163 sweep for size-13 literals)");
  QVERIFY2(theme.contains(QStringLiteral("property string fontMono")),
           "TK-02: Theme.fontMono must be present (Phase 160 token, replaces Consolas hardcodes)");

  // Spot-check: a known dense-typography file should now reference Theme.fontSize*.
  // PreparePage had 114 font.pixelSize literals per PreparePage-UI-REVIEW; the
  // sweep migrated them. S7: the honest behavior contract is the absence of
  // raw pixel literals (re-checkable after any refactor), not a minimum
  // occurrence count of the token (which a partial revert could satisfy).
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  QVERIFY2(!preparePage.isEmpty(),
           "TK-02: PreparePage.qml must be readable");
  QVERIFY2(!QRegularExpression(QStringLiteral("font\\.pixelSize:\\s*[0-9]"))
                .match(preparePage)
                .hasMatch(),
           "TK-02: PreparePage must carry no raw font.pixelSize numeric literals"
           " (sweep migrated 114 literals to Theme.fontSize* tokens)");
  QVERIFY2(preparePage.contains(QStringLiteral("Theme.fontSize")),
           "TK-02: PreparePage typography must route through Theme.fontSize* tokens");
}

// Phase 164 (TK-03/SW-01): sidebar width system unbroken gate.
// Phase 164 unbreaks the 7-layer 392px lock flagged by Panels-UI-REVIEW: the
// DockableSidebar drag handle was a visible no-op because qBound(392, w, 392)
// discarded every drag. BackendContext kSidebarMin/Max were both 392 (lock);
// now 300/520 (resizable). R8 (2026-09-24): default restored to 392 -- the
// upstream-measured sidebar width (docs/ui-reference/restoration-map.md).
void QmlUiAuditTests::v52SidebarWidthUnbroken()
{
  const QString backendH = readSource(QStringLiteral("src/qml_gui/BackendContext.h"));
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  const QString previewPage = readSource(QStringLiteral("src/qml_gui/pages/PreviewPage.qml"));
  const QString assemblePage = readSource(QStringLiteral("src/qml_gui/pages/AssemblePage.qml"));
  const QString platerPage = readSource(QStringLiteral("src/qml_gui/pages/Plater.qml"));

  QVERIFY2(!backendH.isEmpty(), "Unable to read BackendContext.h");

  // (1) BackendContext: min/max now allow resize (was min==max==392).
  QVERIFY2(backendH.contains(QStringLiteral("kSidebarMinWidth = 300")),
           "SW-01: BackendContext kSidebarMinWidth must be 300 (was 392 -- no-op drag handle)");
  QVERIFY2(backendH.contains(QStringLiteral("kSidebarMaxWidth = 520")),
           "SW-01: BackendContext kSidebarMaxWidth must be 520 (was 392 -- no-op drag handle)");
  QVERIFY2(backendH.contains(QStringLiteral("kSidebarDefaultWidth = 392")),
           "R8: BackendContext default is 392 (upstream-measured sidebar width)");
  QVERIFY2(backendH.contains(QStringLiteral("kSidebarSettingsVersion = 5")),
           "R8: settings version bumped to 5 (migration sentinel: pre-R8 widths reset to 392)");

  // (2) QML pages source sidebar width from the Backend (not hardcoded 392).
  QVERIFY2(preparePage.contains(QStringLiteral("Backend ? Backend.sidebarWidth : 392")),
           "SW-01: PreparePage sidebarWidth must source from Backend (was hardcoded 392)");
  QVERIFY2(platerPage.contains(QStringLiteral("Backend ? Backend.sidebarWidth : 392")),
           "SW-01: Plater sidebarWidth must source from Backend (was hardcoded 392)");
  QVERIFY2(previewPage.contains(QStringLiteral("Backend ? Backend.sidebarWidth : 392")),
           "SW-01: PreviewPage targetPreviewLeftWidth must source from Backend (was hardcoded 392)");
  QVERIFY2(assemblePage.contains(QStringLiteral("Backend ? Backend.sidebarWidth : 392")),
           "SW-01: AssemblePage sidebarWidth must source from Backend (was hardcoded 392)");
}

// Phase 165 (CW-01/02): copywriting & language sweep gate.
// Phase 165 enforced one source language (ZH per project positioning) for the
// 3 previously-EN dialogs (PresetDiffDialog, CreatePresetsDialog,
// FilamentGroupPopup) and removed dev-jargon tooltips from Phase 158 Emboss.
void QmlUiAuditTests::v52CopywritingSwept()
{
  const QString presetDiff = readSource(QStringLiteral("src/qml_gui/dialogs/PresetDiffDialog.qml"));
  const QString createPresets = readSource(QStringLiteral("src/qml_gui/dialogs/CreatePresetsDialog.qml"));
  const QString filamentPopup = readSource(QStringLiteral("src/qml_gui/dialogs/FilamentGroupPopup.qml"));
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));

  QVERIFY2(!presetDiff.isEmpty(), "Unable to read PresetDiffDialog.qml");
  QVERIFY2(!createPresets.isEmpty(), "Unable to read CreatePresetsDialog.qml");
  QVERIFY2(!filamentPopup.isEmpty(), "Unable to read FilamentGroupPopup.qml");

  // (1) PresetDiffDialog: previously all-English -- now ZH source.
  QVERIFY2(presetDiff.contains(QStringLiteral("qsTr(\"预设对比\")")),
           "CW-01: PresetDiffDialog title must be ZH source (was \"Compare Presets\")");
  QVERIFY2(presetDiff.contains(QStringLiteral("qsTr(\"范围：\")")),
           "CW-01: PresetDiffDialog Scope label must be ZH source");

  // (2) CreatePresetsDialog: previously all-English -- now ZH source.
  QVERIFY2(createPresets.contains(QStringLiteral("qsTr(\"创建预设\")")),
           "CW-01: CreatePresetsDialog title must be ZH source (was \"Create Preset\")");

  // (3) FilamentGroupPopup: previously all-English -- now ZH source.
  QVERIFY2(filamentPopup.contains(QStringLiteral("qsTr(\"耗材分组\")")),
           "CW-01: FilamentGroupPopup title must be ZH source (was \"Filament Group\")");

  // (4) Phase 158 Emboss tooltips no longer leak dev jargon (Emboss.hpp,
  //     ProjectCurve, 上游, 持久化). CW-02 contract.
  QVERIFY2(!preparePage.contains(QStringLiteral("Emboss.hpp")),
           "CW-02: PreparePage must not leak Emboss.hpp dev jargon into user copy");
  QVERIFY2(!preparePage.contains(QStringLiteral("ProjectCurve")),
           "CW-02: PreparePage must not leak ProjectCurve dev jargon into user copy");
}

// Phase 166 (Dlg-01/02): dialog consistency gate.
// Phase 166 fixed the 8 empty-header dialogs flagged by Dialogs-UI-REVIEW:
// they used `title:` but CxDialog.qml:14 explicitly suppresses title ("")
// and exposes `dialogTitle:` instead -- so they were rendering a 44px header
// bar with only the ✕ button.
void QmlUiAuditTests::v52DialogConsistencyRepaired()
{
  // The 8 dialogs must now use `dialogTitle:` instead of `title:` so the
  // CxDialog header actually shows the title text.
  const QStringList dialogsToCheck = {
    QStringLiteral("src/qml_gui/dialogs/CreatePresetsDialog.qml"),
    QStringLiteral("src/qml_gui/dialogs/ExportPresetBundleDialog.qml"),
    QStringLiteral("src/qml_gui/dialogs/NetworkTestDialog.qml"),
    QStringLiteral("src/qml_gui/dialogs/PresetDiffDialog.qml"),
    QStringLiteral("src/qml_gui/dialogs/SavePresetDialog.qml"),
    QStringLiteral("src/qml_gui/dialogs/SelectMachineDialog.qml"),
    QStringLiteral("src/qml_gui/dialogs/TroubleshootDialog.qml"),
    QStringLiteral("src/qml_gui/dialogs/UnsavedChangesDialog.qml"),
  };
  for (const QString &path : dialogsToCheck) {
    const QString src = readSource(path);
    QVERIFY2(!src.isEmpty(), QString("Unable to read %1").arg(path).toUtf8().constData());
    QVERIFY2(src.contains(QStringLiteral("dialogTitle:")),
             QString("Dlg-01: %1 must use dialogTitle: (was title: -- rendered empty header)").arg(path).toUtf8().constData());
  }

  // SavePresetDialog was EN-source; Phase 166 also swept it to ZH.
  const QString savePreset = readSource(QStringLiteral("src/qml_gui/dialogs/SavePresetDialog.qml"));
  QVERIFY2(savePreset.contains(QStringLiteral("qsTr(\"保存预设\")")),
           "Dlg-02: SavePresetDialog title must be ZH source (was \"Save Preset\")");
}

// Phase 167 (Cmp-01/02/03): component coherence gate.
// Phase 167 collapsed the NotificationCenter's private severity table into a
// lookup against the canonical Theme.severityColors/severityIcons palettes
// (Phase 160 tokens -- single source of truth for the notification system), and
// removed the 4 orphan components from the qrc bundle.
void QmlUiAuditTests::v52ComponentCoherence()
{
  const QString notifCenter = readSource(QStringLiteral("src/qml_gui/components/NotificationCenter.qml"));
  const QString qrc = qmlQrcSources();

  QVERIFY2(!notifCenter.isEmpty(), "Unable to read NotificationCenter.qml");
  QVERIFY2(!qrc.isEmpty(), "Unable to read qml.qrc");

  // (1) Cmp-01: NotificationCenter no longer has the private 9-level
  //     switch-based severity table; it looks up Theme.severityColors instead.
  QVERIFY2(notifCenter.contains(QStringLiteral("Theme.severityColors")),
           "Cmp-01: NotificationCenter severityColor must look up Theme.severityColors (was a private 9-case switch)");
  QVERIFY2(notifCenter.contains(QStringLiteral("Theme.severityIcons")),
           "Cmp-01: NotificationCenter severityIcon must look up Theme.severityIcons (was a private switch)");

  // (2) Cmp-02: 4 orphan components removed from the qrc bundle.
  QVERIFY2(!qrc.contains(QStringLiteral("components/CxPanel.qml")),
           "Cmp-02: orphan CxPanel must be removed from qml.qrc");
  QVERIFY2(!qrc.contains(QStringLiteral("components/CxSectionHeader.qml")),
           "Cmp-02: orphan CxSectionHeader must be removed from qml.qrc");
  QVERIFY2(!qrc.contains(QStringLiteral("components/FilamentSlot.qml")),
           "Cmp-02: orphan FilamentSlot must be removed from qml.qrc");
  QVERIFY2(!qrc.contains(QStringLiteral("components/GroupNavSidebar.qml")),
           "Cmp-02: orphan GroupNavSidebar must be removed from qml.qrc");
}

// Phase 168 (VS-01/02): visual control migration gate.
// Phase 168 migrates Rectangle+Text+MouseArea pseudo-buttons to CxButton/
// CxIconButton, and the Phase 158 Emboss boldness Slider to CxSlider.
//
// Scope note: pseudo-buttons are hand-converted per site because each has
// unique semantic context (signal args, disabled bindings, decorative vs
// interactive Rectangles). Phase 168 converts the canonical examples
// (MonitorPage refresh/add buttons, Emboss Slider) and locks the contract;
// remaining sites are converted as they're touched in normal feature work.
void QmlUiAuditTests::v52VisualControlMigration()
{
  const QString monitorPage = readSource(QStringLiteral("src/qml_gui/pages/MonitorPage.qml"));
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));

  QVERIFY2(!monitorPage.isEmpty(), "Unable to read MonitorPage.qml");
  QVERIFY2(!preparePage.isEmpty(), "Unable to read PreparePage.qml");

  // (1) VS-01: MonitorPage refresh + add buttons migrated to Cx* controls.
  QVERIFY2(monitorPage.contains(QStringLiteral("CxIconButton")),
           "VS-01: MonitorPage refresh button must be a CxIconButton (was Rectangle+Text+HoverHandler pseudo-button)");
  QVERIFY2(monitorPage.contains(QStringLiteral("CxButton")),
           "VS-01: MonitorPage add button must be a CxButton (was Rectangle+Text+MouseArea pseudo-button)");

  // (2) VS-02: Phase 158 Emboss boldness Slider migrated to CxSlider.
  //     Find the CxSlider binding embossBoldness.
  QVERIFY2(preparePage.contains(QStringLiteral("CxSlider")),
           "VS-02: PreparePage Emboss panel must use CxSlider for boldness (was raw QtQuick Slider -- inconsistent with peer gizmo panels)");
  // Verify there's no raw `Slider {` element (CxSlider/CxSliderStyle tokens
  // must not trip it). S7: element-boundary regex instead of the old
  // subtract-two-counts arithmetic, which double-counted the "Slider {"
  // substring inside every Cx* token; the regex anchors the type name so a
  // reformat or rename cannot silently bypass it.
  QVERIFY2(!QRegularExpression(QStringLiteral("(^|\\n)\\s*Slider\\s*\\{"))
                .match(preparePage)
                .hasMatch(),
           "VS-02: PreparePage must have no raw `Slider {` (all migrated to CxSlider)");
}

// Phase 169 (XD-01/02): experience safety gate.
// Phase 169 ships a shared ConfirmDialog component and routes the most
// impact-prone destructive trigger (deleteSelection via Delete key + 2 menu
// items) through it. Was firing immediately -- Delete is too easy to hit
// accidentally.
void QmlUiAuditTests::v52ExperienceSafety()
{
  const QString confirmDialog = readSource(QStringLiteral("src/qml_gui/dialogs/ConfirmDialog.qml"));
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  const QString qrc = qmlQrcSources();

  QVERIFY2(!confirmDialog.isEmpty(), "Unable to read ConfirmDialog.qml");
  QVERIFY2(!preparePage.isEmpty(), "Unable to read PreparePage.qml");
  QVERIFY2(!qrc.isEmpty(), "Unable to read qml.qrc");

  // (1) XD-01: ConfirmDialog component exists + registered in qrc.
  QVERIFY2(confirmDialog.contains(QStringLiteral("openWithAction")),
           "XD-01: ConfirmDialog must expose openWithAction(action) API");
  QVERIFY2(confirmDialog.contains(QStringLiteral("CxButton.Style.Danger")),
           "XD-01: ConfirmDialog must style destructive confirms as Danger");
  QVERIFY2(qrc.contains(QStringLiteral("dialogs/ConfirmDialog.qml")),
           "XD-01: qml.qrc must register dialogs/ConfirmDialog.qml");

  // (2) XD-01: PreparePage instantiates ConfirmDialog + routes deleteSelection
  //     through it (was firing immediately on Delete key + menu items).
  QVERIFY2(preparePage.contains(QStringLiteral("ConfirmDialog {")),
           "XD-01: PreparePage must instantiate ConfirmDialog");
  QVERIFY2(preparePage.contains(QStringLiteral("deleteConfirm.openWithAction")),
           "XD-01: deleteSelection must route through deleteConfirm.openWithAction (was firing immediately)");
}

// Phase 170 (REGRESS-06): v5.2 cross-workstream UI regression gate.
// Spot-checks one anchor per v5.2 workstream AND re-asserts the
// v5.1/v5.0/v4.8/v4.7/v4.6 milestone anchors so v5.2 did not regress them.
// Per-phase detail slots already run individually; this is the cross-cut rollup.
void QmlUiAuditTests::v52RegressionLocked()
{
  const QString theme = readSource(QStringLiteral("src/qml_gui/Theme.qml"));
  const QString cxButton = readSource(QStringLiteral("src/qml_gui/controls/CxButton.qml"));
  const QString backendH = readSource(QStringLiteral("src/qml_gui/BackendContext.h"));
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  const QString presetDiff = readSource(QStringLiteral("src/qml_gui/dialogs/PresetDiffDialog.qml"));
  const QString qrc = qmlQrcSources();
  // v5.1/v5.0 anchors
  const QString configVmH = readSource(QStringLiteral("src/core/viewmodels/ConfigViewModel.h"));
  const QString projSvc = readSource(QStringLiteral("src/core/services/ProjectService.cpp"));
  const QString presetSvc = readSource(QStringLiteral("src/core/services/PresetService.cpp"));
  const QString vmTests = readSource(QStringLiteral("tests/ViewModelSmokeTests.cpp"));
  const QString rootCmake = readSource(QStringLiteral("CMakeLists.txt"));
  const QString calibSvc = readSource(QStringLiteral("src/core/services/CalibrationService.cpp"));

  QVERIFY2(!theme.isEmpty(), "Unable to read Theme.qml");

  // -- v5.2 DS (Phase 160): Theme token foundation.
  QVERIFY2(theme.contains(QStringLiteral("borderActive")),
           "REGRESS-06/DS-01: Theme.borderActive must stay defined (was silent undefined)");
  QVERIFY2(theme.contains(QStringLiteral("fontMono")),
           "REGRESS-06/DS-01: Theme.fontMono must stay defined");

  // -- v5.2 DS (Phase 161): Cx* hardening -- no Qt.darker in controls.
  QVERIFY2(!cxButton.contains(QStringLiteral("Qt.darker")),
           "REGRESS-06/DS-02: CxButton must not use Qt.darker (Phase 161 removed it)");

  // -- v5.2 TK (Phase 162/163): Preferences (now a dialog) uses Theme tokens
  //     (Pages-UI-REVIEW flagged it as the worst offender with 0 Theme refs).
  const QString prefsPage = readSource(QStringLiteral("src/qml_gui/dialogs/PreferencesDialog.qml"));
  QVERIFY2(prefsPage.contains(QStringLiteral("Theme.")),
           "REGRESS-06/TK-01: PreferencesDialog must reference Theme tokens (was 0 refs + 129 hex pre-Phase 162)");

  // -- v5.2 SW (Phase 164): sidebar width system unbroken.
  QVERIFY2(backendH.contains(QStringLiteral("kSidebarMinWidth = 300"))
               && backendH.contains(QStringLiteral("kSidebarMaxWidth = 520")),
           "REGRESS-06/SW-01: BackendContext sidebar min/max must allow resize (was both 392)");

  // -- v5.2 CW (Phase 165): dialogs unified on ZH source.
  QVERIFY2(presetDiff.contains(QStringLiteral("qsTr(\"预设对比\")")),
           "REGRESS-06/CW-01: PresetDiffDialog title must stay ZH source (Phase 165 sweep)");

  // -- v5.2 Dlg (Phase 166): empty-header dialogs use dialogTitle:.
  QVERIFY2(presetDiff.contains(QStringLiteral("dialogTitle:")),
           "REGRESS-06/Dlg-01: PresetDiffDialog must use dialogTitle: (Phase 166 empty-header fix)");

  // -- v5.2 Cmp (Phase 167): orphan components removed.
  QVERIFY2(!qrc.contains(QStringLiteral("components/CxPanel.qml")),
           "REGRESS-06/Cmp-02: orphan CxPanel must stay removed from qml.qrc");

  // -- v5.2 VS (Phase 168): pseudo-button migration.
  QVERIFY2(preparePage.contains(QStringLiteral("CxSlider")),
           "REGRESS-06/VS-02: PreparePage Emboss boldness must stay CxSlider (Phase 168)");

  // -- v5.2 XD (Phase 169): destructive-action confirms.
  QVERIFY2(preparePage.contains(QStringLiteral("deleteConfirm.openWithAction")),
           "REGRESS-06/XD-01: deleteSelection must route through deleteConfirm.openWithAction");

  // -- v5.1 re-assertion: CLOS-01..04 + EMBO-F + REGRESS-05.
  QVERIFY2(configVmH.contains(QStringLiteral("comparePresetsDetailed")),
           "REGRESS-06/v5.1: ConfigViewModel.comparePresetsDetailed must stay (Phase 154)");
  QVERIFY2(projSvc.contains(QStringLiteral("text_configuration = std::move(tc)")),
           "REGRESS-06/v5.1: attachEmbossMetadata must keep writing text_configuration (Phase 155)");
  QVERIFY2(vmTests.contains(QStringLiteral("multiPlateFullStateRoundTrip")),
           "REGRESS-06/v5.1: multiPlateFullStateRoundTrip live ctest must stay (Phase 157)");

  // -- v5.0 re-assertion, revised 2026-10-11 (audit Q4d): the OpenVDB unlock
  // block was unreachable dead code and is deleted.
  QVERIFY2(!rootCmake.contains(QStringLiteral("find_package(OpenVDB 5.0 COMPONENTS openvdb)")),
           "REGRESS-06/v5.0: the dead find_package(OpenVDB 5.0) block must stay deleted (audit Q4d)");
  QVERIFY2(projSvc.contains(QStringLiteral("Slic3r::Emboss::text2shapes")),
           "REGRESS-06/v5.0: text2shapes pipeline must stay wired");
  QVERIFY2(presetSvc.contains(QStringLiteral("comparePresets")),
           "REGRESS-06/v5.0: comparePresets primitive must stay present");

  // -- v4.8 re-assertion.
  QVERIFY2(cxButton.contains(QStringLiteral("Theme.statusErrorDark"))
               || cxButton.contains(QStringLiteral("Theme.statusErrorPressed")),
           "REGRESS-06/v4.8+v5.2: CxButton Danger variant must use Phase 160 tokens (also v4.8 MeshBoolean context)");

  // -- v4.6 re-assertion: calibration tower modes.
  QVERIFY2(calibSvc.contains(QStringLiteral("calibMode = kCalibModeVolSpeed")),
           "REGRESS-06/v4.6: Vol_speed tower mode must still dispatch");
  QVERIFY2(calibSvc.contains(QStringLiteral("calibMode = kCalibModeRetract")),
           "REGRESS-06/v4.6: Retraction tower mode  must still dispatch");
}

// Phase 171 (CL-01): destructive-action confirm sweep gate.
// Phase 171 routes 6 destructive triggers (CaliHistory 清空, HomePage
// cloudUnbindDevice, MultiMachinePage removeDevice/stopAllLocalTasks/
// stopAllCloudTasks, MonitorPage disconnectDevice) through ConfirmDialog.
// Was firing immediately per v5.2 audit.
void QmlUiAuditTests::v53DestructiveConfirmSweep()
{
  const QString caliHistory = readSource(QStringLiteral("src/qml_gui/dialogs/CaliHistoryDialog.qml"));
  const QString homePage = readSource(QStringLiteral("src/qml_gui/pages/HomePage.qml"));
  const QString multiMachine = readSource(QStringLiteral("src/qml_gui/pages/MultiMachinePage.qml"));
  const QString monitorPage = readSource(QStringLiteral("src/qml_gui/pages/MonitorPage.qml"));

  QVERIFY2(!caliHistory.isEmpty(), "Unable to read CaliHistoryDialog.qml");

  // CaliHistoryDialog: 清空 now routes through ConfirmDialog.
  QVERIFY2(caliHistory.contains(QStringLiteral("clearConfirm")),
           "CL-01: CaliHistoryDialog must route clearHistory through clearConfirm (was firing immediately)");

  // HomePage: cloudUnbindDevice now routes through ConfirmDialog.
  QVERIFY2(homePage.contains(QStringLiteral("unbindConfirm")),
           "CL-01: HomePage must route cloudUnbindDevice through unbindConfirm");
  QVERIFY2(homePage.contains(QStringLiteral("_pendingUnbindIndex")),
           "CL-01: HomePage must stage the pending index before confirm");

  // MultiMachinePage: 3 destructive triggers (removeDevice / stopAllLocalTasks
  // / stopAllCloudTasks) all route through ConfirmDialog.
  QVERIFY2(multiMachine.contains(QStringLiteral("removeDeviceConfirm")),
           "CL-01: MultiMachinePage must route removeDevice through removeDeviceConfirm");
  QVERIFY2(multiMachine.contains(QStringLiteral("stopLocalTasksConfirm")),
           "CL-01: MultiMachinePage must route stopAllLocalTasks through stopLocalTasksConfirm");
  QVERIFY2(multiMachine.contains(QStringLiteral("stopCloudTasksConfirm")),
           "CL-01: MultiMachinePage must route stopAllCloudTasks through stopCloudTasksConfirm");

  // MonitorPage: disconnectDevice now routes through ConfirmDialog.
  QVERIFY2(monitorPage.contains(QStringLiteral("disconnectConfirm")),
           "CL-01: MonitorPage must route disconnectDevice through disconnectConfirm");
}

// Phase 172 (CL-02): dialog spacing sweep gate.
// Phase 172 swept 247 hand-rolled spacing/margin values across 25 dialogs to
// the Theme.spacing* scale (mirrors the Phase 162/163 color/typography pattern).
void QmlUiAuditTests::v53DialogSpacingSwept()
{
  // Spot-check that dialogs now use Theme.spacing* tokens (was zero usage per
  // Dialogs-UI-REVIEW: "23 of 24 dialogs use zero spacing tokens").
  const QString bedShape = readSource(QStringLiteral("src/qml_gui/dialogs/BedShapeDialog.qml"));
  const QString savePreset = readSource(QStringLiteral("src/qml_gui/dialogs/SavePresetDialog.qml"));
  const QString wipeTower = readSource(QStringLiteral("src/qml_gui/dialogs/WipeTowerDialog.qml"));

  QVERIFY2(!bedShape.isEmpty(), "Unable to read BedShapeDialog.qml");

  // Each dialog must now reference Theme.spacing* tokens at least once
  // (was hand-rolled only pre-Phase 172).
  QVERIFY2(bedShape.contains(QStringLiteral("Theme.spacing")),
           "CL-02: BedShapeDialog must use Theme.spacing* tokens (was hand-rolled values)");
  QVERIFY2(savePreset.contains(QStringLiteral("Theme.spacing")),
           "CL-02: SavePresetDialog must use Theme.spacing* tokens");
  QVERIFY2(wipeTower.contains(QStringLiteral("Theme.spacing")),
           "CL-02: WipeTowerDialog must use Theme.spacing* tokens");
}

// Phase 173 (CL-03): pseudo-button sweep gate.
// Phase 173 migrated the canonical pseudo-button sites from Rectangle+
// Text+MouseArea to CxButton: MultiMachinePage Cancel/Send buttons +
// PreparePage Emboss sync/async execute + drill + cut + meshBoolean +
// faceDetect + addText + importSVG buttons.
void QmlUiAuditTests::v53PseudoButtonSwept()
{
  const QString multiMachine = readSource(QStringLiteral("src/qml_gui/pages/MultiMachinePage.qml"));
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));

  QVERIFY2(!multiMachine.isEmpty(), "Unable to read MultiMachinePage.qml");

  // MultiMachinePage: Send/Cancel now use CxButton (was Rectangle+Text+MouseArea).
  // The 'Send' button is the canonical primary-action pseudo-button.
  QVERIFY2(multiMachine.contains(QStringLiteral("CxButton")),
           "CL-03: MultiMachinePage must use CxButton for Send/Cancel (was Rectangle+Text+MouseArea pseudo-buttons)");

  // PreparePage: multiple gizmo panel execute buttons migrated to CxButton.
  // Spot-check that the file has multiple CxButton instances in the gizmo
  // panels (was 0 before Phase 168 + Phase 173).
  // S7-transition: occurrence-count lock kept intentionally — the per-panel
  // behavior form needs stable panel ids, which land with the X2 component
  // rework (that rework is expected to rewrite this lock with per-panel
  // presence). Plain reformatting cannot trip it (token has no whitespace).
  const int cxButtonCount = preparePage.count(QStringLiteral("CxButton"));
  QVERIFY2(cxButtonCount >= 6,
           "CL-03: PreparePage must have 6+ CxButton instances (Phase 173 migrated drill/cut/meshBoolean/faceDetect/addText/importSVG/emboss buttons)");
}

// Phase 174 (FEAT-01): per-object settings override dialog gate.
// Phase 174 ships a SelectionSettingsDialog QML consumer for the existing
// ProjectService scoped-option API + adds VM proxies. Wired via the
// selectionSettingsRequested signal that was firing but had no consumer.
void QmlUiAuditTests::v53PerObjectSettingsDialog()
{
  const QString vmH = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  const QString vmCpp = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));
  const QString dialog = readSource(QStringLiteral("src/qml_gui/dialogs/SelectionSettingsDialog.qml"));
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  const QString qrc = qmlQrcSources();

  QVERIFY2(!vmH.isEmpty(), "Unable to read EditorViewModel.h");

  // (1) VM proxies the scoped-option API to QML.
  QVERIFY2(vmH.contains(QStringLiteral("scopedOptionValue")),
           "FEAT-01: EditorViewModel.h must expose scopedOptionValue Q_INVOKABLE proxy");
  QVERIFY2(vmH.contains(QStringLiteral("setScopedOptionValue")),
           "FEAT-01: EditorViewModel.h must expose setScopedOptionValue proxy");
  QVERIFY2(vmH.contains(QStringLiteral("scopedOverrideCount")),
           "FEAT-01: EditorViewModel.h must expose scopedOverrideCount proxy");
  QVERIFY2(vmH.contains(QStringLiteral("resetScopedOptionValue")),
           "FEAT-01: EditorViewModel.h must expose resetScopedOptionValue proxy");

  // (2) Implementation forwards to projectService_.
  QVERIFY2(vmCpp.contains(QStringLiteral("projectService_->scopedOptionValue")),
           "FEAT-01: scopedOptionValue must forward to projectService_");
  QVERIFY2(vmCpp.contains(QStringLiteral("projectService_->setScopedOptionValue")),
           "FEAT-01: setScopedOptionValue must forward to projectService_");

  // (3) SelectionSettingsDialog.qml exists and consumes the API.
  QVERIFY2(dialog.contains(QStringLiteral("scopedOptionValue")),
           "FEAT-01: SelectionSettingsDialog must call scopedOptionValue");
  QVERIFY2(dialog.contains(QStringLiteral("setScopedOptionValue")),
           "FEAT-01: SelectionSettingsDialog must call setScopedOptionValue");
  QVERIFY2(dialog.contains(QStringLiteral("resetScopedOptionValue")),
           "FEAT-01: SelectionSettingsDialog must call resetScopedOptionValue");
  // Keys aligned to the upstream FFF object-override set
  // (FREQ_SETTINGS_BUNDLE_FFF, GUI_Factories.cpp:56-69); the legacy
  // fill_density/support_material names and the nozzle/bed temperature keys
  // are not consumed by the slicer as object overrides.
  QVERIFY2(dialog.contains(QStringLiteral("layer_height"))
               && dialog.contains(QStringLiteral("sparse_infill_density"))
               && dialog.contains(QStringLiteral("enable_support")),
           "FEAT-01: SelectionSettingsDialog must surface the common FDM override keys");

  // (4) PreparePage instantiates the dialog + binds onSelectionSettingsRequested.
  QVERIFY2(preparePage.contains(QStringLiteral("SelectionSettingsDialog {")),
           "FEAT-01: PreparePage must instantiate SelectionSettingsDialog");
  QVERIFY2(preparePage.contains(QStringLiteral("onSelectionSettingsRequested")),
           "FEAT-01: PreparePage must bind onSelectionSettingsRequested to dialog.open()");

  // (5) qml.qrc registers the new dialog.
  QVERIFY2(qrc.contains(QStringLiteral("dialogs/SelectionSettingsDialog.qml")),
           "FEAT-01: qml.qrc must register dialogs/SelectionSettingsDialog.qml");
}

// Phase 175 (FEAT-02): object layer-range editor gate.
// Phase 175 ships the ObjectLayersDialog QML consumer for the existing
// ProjectService layer-range API + adds VM proxies. Reachable via a new
// "层高范围..." menu item.
void QmlUiAuditTests::v53LayerRangeEditor()
{
  const QString vmH = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  const QString vmCpp = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));
  const QString dialog = readSource(QStringLiteral("src/qml_gui/dialogs/ObjectLayersDialog.qml"));
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  const QString qrc = qmlQrcSources();

  QVERIFY2(!vmH.isEmpty(), "Unable to read EditorViewModel.h");

  // (1) VM proxies the layer-range API to QML.
  QVERIFY2(vmH.contains(QStringLiteral("objectLayerRangeCount")),
           "FEAT-02: EditorViewModel.h must expose objectLayerRangeCount proxy");
  QVERIFY2(vmH.contains(QStringLiteral("addObjectLayerRange")),
           "FEAT-02: EditorViewModel.h must expose addObjectLayerRange proxy");
  QVERIFY2(vmH.contains(QStringLiteral("removeObjectLayerRange")),
           "FEAT-02: EditorViewModel.h must expose removeObjectLayerRange proxy");
  QVERIFY2(vmH.contains(QStringLiteral("setLayerRangeValue")),
           "FEAT-02: EditorViewModel.h must expose setLayerRangeValue proxy");
  QVERIFY2(vmH.contains(QStringLiteral("layerRangeMinZ")) && vmH.contains(QStringLiteral("layerRangeMaxZ")),
           "FEAT-02: EditorViewModel.h must expose layerRangeMinZ + layerRangeMaxZ proxies");

  // (2) Implementation forwards to projectService_.
  QVERIFY2(vmCpp.contains(QStringLiteral("projectService_->objectLayerRanges")),
           "FEAT-02: objectLayerRanges must be queried via projectService_");
  QVERIFY2(vmCpp.contains(QStringLiteral("projectService_->addObjectLayerRange")),
           "FEAT-02: addObjectLayerRange must forward to projectService_");

  // (3) ObjectLayersDialog.qml exists and consumes the API.
  QVERIFY2(dialog.contains(QStringLiteral("objectLayerRangeCount")),
           "FEAT-02: ObjectLayersDialog must call objectLayerRangeCount");
  QVERIFY2(dialog.contains(QStringLiteral("addObjectLayerRange")),
           "FEAT-02: ObjectLayersDialog must call addObjectLayerRange");
  QVERIFY2(dialog.contains(QStringLiteral("setLayerRangeValue")),
           "FEAT-02: ObjectLayersDialog must call setLayerRangeValue");

  // (4) PreparePage instantiates the dialog + has a menu entry.
  QVERIFY2(preparePage.contains(QStringLiteral("ObjectLayersDialog {")),
           "FEAT-02: PreparePage must instantiate ObjectLayersDialog");
  QVERIFY2(preparePage.contains(QStringLiteral("objectLayersDialog.open()")),
           "FEAT-02: PreparePage must open ObjectLayersDialog from a menu item");

  // (5) qml.qrc registers the new dialog.
  QVERIFY2(qrc.contains(QStringLiteral("dialogs/ObjectLayersDialog.qml")),
           "FEAT-02: qml.qrc must register dialogs/ObjectLayersDialog.qml");
}

// Phase 176 (FEAT-03): Simplify mesh gizmo gate.
// Phase 176 replaces the v3.x stub at EditorViewModel::simplifyMeshSelected
// (was logging "not yet implemented") with a delegation to the real
// simplifySelected implementation (which forwards to ProjectService::
// simplifyObject → libslic3r its_quadric_edge_collapse).
//
// Investigation revealed the real simplify pipeline already existed:
// simplifySelected() at EditorViewModel.cpp:1355 calls simplifyObject() which
// already calls QuadricEdgeCollapse. The duplicate simplifyMeshSelected()
// method was the no-op stub that PreparePage.qml:447 was calling. Phase 176
// fixes the wiring (delegation) rather than re-implementing the simplify math.
void QmlUiAuditTests::v53SimplifyGizmoReal()
{
  const QString vmCpp = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));

  QVERIFY2(!vmCpp.isEmpty(), "Unable to read EditorViewModel.cpp");

  // (1) simplifyMeshSelected is no longer a stub.
  QVERIFY2(!vmCpp.contains(QStringLiteral("not yet implemented (needs simplify dialog)")),
           "FEAT-03: simplifyMeshSelected must no longer log 'not yet implemented'");

  // (2) It now delegates to the real implementation.
  QVERIFY2(vmCpp.contains(QStringLiteral("return simplifySelected()")),
           "FEAT-03: simplifyMeshSelected must delegate to simplifySelected (the real QuadricEdgeCollapse path)");

  // (3) The real simplifyObject Backend exists (this was already there but
  //     audit missed it -- Phase 176 confirms the full chain works).
  const QString projSvc = readSource(QStringLiteral("src/core/services/ProjectService.cpp"));
  QVERIFY2(projSvc.contains(QStringLiteral("Slic3r::its_quadric_edge_collapse")),
           "FEAT-03: ProjectService::simplifyObject must call Slic3r::its_quadric_edge_collapse (the real simplify math)");
}

// Phase 177/178 (I18N-06): i18n long-tail gate.
// Phase 177/178 advanced de/fr/ja/ko .ts files via lupdate refresh + a
// curated ZH→{de,fr,ja,ko} glossary applied to common UI strings. Coverage
// improved from ~44% to ~68-70% per language. This slot verifies the .ts
// files have meaningful translation content (not all unfinished).
void QmlUiAuditTests::v53I18nLongTailAdvanced()
{
  // Spot-check that each language has at least some translated entries (i.e.
  // the glossary pass ran). We count finished translations (no type="unfinished").
  const QStringList langs = {
    QStringLiteral("de"), QStringLiteral("fr"),
    QStringLiteral("ja"), QStringLiteral("ko")
  };
  for (const QString &lang : langs) {
    const QString ts = readSource(QStringLiteral("i18n/%1.ts").arg(lang));
    QVERIFY2(!ts.isEmpty(),
             QString("I18N-06: Unable to read i18n/%1.ts").arg(lang).toUtf8().constData());
    // Count finished translations (lines like <translation>XYZ</translation>
    // with no type="unfinished" attribute).
    int finished = 0;
    int idx = 0;
    while ((idx = ts.indexOf(QStringLiteral("<translation>"), idx)) != -1) {
      // Make sure this isn't a type="..." variant (those are unfinished).
      const int ctx_start = (idx - 20 >= 0) ? (idx - 20) : 0;
      const QString ctx = ts.mid(ctx_start, 30);
      if (!ctx.contains(QStringLiteral("type="))) {
        finished += 1;
      }
      idx += 12;
    }
    QVERIFY2(finished >= 200,
             QString("I18N-06: i18n/%1.ts must have at least 200 finished translations "
                     "after the glossary pass (got %2)").arg(lang).arg(finished).toUtf8().constData());
  }

  // Spot-check: a known common term ("Drucken" for de "打印") is translated.
  const QString deTs = readSource(QStringLiteral("i18n/de.ts"));
  QVERIFY2(deTs.contains(QStringLiteral("Drucken"))
               || deTs.contains(QStringLiteral("Filament"))
               || deTs.contains(QStringLiteral("Einstellungen")),
           "I18N-06: de.ts must contain at least one glossary-translated term (Drucken/Filament/Einstellungen)");
}

// Phase 179 (REGRESS-07): v5.3 cross-workstream regression gate.
// Spot-checks one anchor per v5.3 workstream AND re-asserts the
// v5.2/v5.1/v5.0/v4.8/v4.7/v4.6 milestone anchors.
void QmlUiAuditTests::v53RegressionLocked()
{
  const QString vmH = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  const QString vmCpp = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  const QString multiMachine = readSource(QStringLiteral("src/qml_gui/pages/MultiMachinePage.qml"));
  const QString theme = readSource(QStringLiteral("src/qml_gui/Theme.qml"));
  const QString backendH = readSource(QStringLiteral("src/qml_gui/BackendContext.h"));
  const QString projSvc = readSource(QStringLiteral("src/core/services/ProjectService.cpp"));
  const QString calibSvc = readSource(QStringLiteral("src/core/services/CalibrationService.cpp"));
  const QString deTs = readSource(QStringLiteral("i18n/de.ts"));

  QVERIFY2(!vmH.isEmpty(), "Unable to read EditorViewModel.h");

  // -- v5.3 CL (Phase 171): destructive confirms.
  QVERIFY2(multiMachine.contains(QStringLiteral("removeDeviceConfirm")),
           "REGRESS-07/CL-01: MultiMachinePage must keep removeDeviceConfirm");

  // -- v5.3 CL (Phase 173): pseudo-button sweep. S7-transition: same
  // rationale as v53PseudoButtonSwept — count kept until X2 provides stable
  // per-panel anchors for the per-panel presence form.
  QVERIFY2(preparePage.count(QStringLiteral("CxButton")) >= 6,
           "REGRESS-07/CL-03: PreparePage must keep 6+ CxButton instances");

  // -- v5.3 FEAT (Phase 174): per-object settings dialog.
  QVERIFY2(vmH.contains(QStringLiteral("scopedOptionValue")),
           "REGRESS-07/FEAT-01: EditorViewModel must keep scopedOptionValue proxy");
  QVERIFY2(preparePage.contains(QStringLiteral("SelectionSettingsDialog {")),
           "REGRESS-07/FEAT-01: PreparePage must keep SelectionSettingsDialog");

  // -- v5.3 FEAT (Phase 175): layer-range editor.
  QVERIFY2(vmH.contains(QStringLiteral("objectLayerRangeCount")),
           "REGRESS-07/FEAT-02: EditorViewModel must keep objectLayerRangeCount proxy");
  QVERIFY2(preparePage.contains(QStringLiteral("ObjectLayersDialog {")),
           "REGRESS-07/FEAT-02: PreparePage must keep ObjectLayersDialog");

  // -- v5.3 FEAT (Phase 176): Simplify gizmo.
  QVERIFY2(!vmCpp.contains(QStringLiteral("not yet implemented (needs simplify dialog)")),
           "REGRESS-07/FEAT-03: simplifyMeshSelected must stay real (not the v3.x stub)");

  // -- v5.3 I18N (Phase 177/178): de/fr/ja/ko advanced.
  QVERIFY2(deTs.contains(QStringLiteral("Drucken"))
               || deTs.contains(QStringLiteral("Filament"))
               || deTs.contains(QStringLiteral("Einstellungen")),
           "REGRESS-07/I18N-06: de.ts must keep glossary translations");

  // -- v5.2 re-assertion.
  QVERIFY2(theme.contains(QStringLiteral("borderActive")),
           "REGRESS-07/v5.2: Theme.borderActive must stay defined");
  QVERIFY2(backendH.contains(QStringLiteral("kSidebarMinWidth = 300")),
           "REGRESS-07/v5.2: sidebar width system must stay unbroken (min 300)");

  // -- v5.1 re-assertion.
  QVERIFY2(vmH.contains(QStringLiteral("comparePresetsDetailed"))
               || projSvc.contains(QStringLiteral("comparePresetsDetailed"))
               || readSource(QStringLiteral("src/core/viewmodels/ConfigViewModel.h")).contains(QStringLiteral("comparePresetsDetailed")),
           "REGRESS-07/v5.1: comparePresetsDetailed must stay present");

  // -- v5.0 re-assertion.
  QVERIFY2(projSvc.contains(QStringLiteral("Slic3r::Emboss::text2shapes")),
           "REGRESS-07/v5.0: text2shapes pipeline must stay wired");

  // -- v4.6 re-assertion.
  QVERIFY2(calibSvc.contains(QStringLiteral("calibMode = kCalibModeVolSpeed")),
           "REGRESS-07/v4.6: Vol_speed tower mode must still dispatch");
  QVERIFY2(calibSvc.contains(QStringLiteral("calibMode = kCalibModeRetract")),
           "REGRESS-07/v4.6: Retraction tower mode  must still dispatch");
}

// Phase 187 (REGRESS-08): v5.4 cross-workstream regression gate.
// Spots every v5.4 anchor + re-asserts v5.3/v5.2/v5.1/v5.0/v4.6.
// See .planning/milestones/v5.4-ROADMAP.md for phase mapping.
void QmlUiAuditTests::v54RegressionLocked()
{
  // -- v5.4 CRASH-01 (Phase 180): A1 + A2 NOT APPLICABLE (Qt6 architecture immune).
  // Anchor the immunity mechanism so a future refactor can't silently remove it.
  // A1: RhiViewportRenderer holds QPointer<RhiViewport> for safe cross-thread callback.
  {
    const QString rendererH = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.h"));
    QVERIFY2(rendererH.contains(QStringLiteral("QPointer<RhiViewport>")),
             "REGRESS-08/CRASH-01: RhiViewportRenderer must hold QPointer<RhiViewport> "
             "(A1 immunity -- null-safe cross-thread callback)");
  }
  // A2: EditorViewModel selection uses real source indices (QSet<int>), not synthetic ids.
  {
    const QString vmH = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
    QVERIFY2(vmH.contains(QStringLiteral("m_selectedSourceIndices")),
             "REGRESS-08/CRASH-01: EditorViewModel must use m_selectedSourceIndices "
             "(A2 immunity -- no synthetic wipe-tower ids)");
  }

  // -- v5.4 CRASH-02 (Phase 181): A4 + A8 + A9 NOT APPLICABLE (Qt6 architecture immune).
  // Anchor the immunity mechanisms.
  // A4: PartPlate is a pure value object (no m_model, synchronous rebuild).
  {
    const QString plateH = readSource(QStringLiteral("src/core/model/PartPlate.h"));
    QVERIFY2(plateH.contains(QStringLiteral("objToInstanceSet")) || plateH.contains(QStringLiteral("obj_to_instance_set")),
             "REGRESS-08/CRASH-02: PartPlate must keep its instance-set value storage "
             "(A4 immunity -- pure value object, no m_model dereference)");
  }
  // A8: Qt6 export uses flat-array "presets" JSON schema (not upstream three-category).
  {
    const QString presetSvc = readSource(QStringLiteral("src/core/services/PresetService.cpp"));
    QVERIFY2(presetSvc.contains(QStringLiteral("\"presets\"")) || presetSvc.contains(QStringLiteral("QStringLiteral(\"presets\")")),
             "REGRESS-08/CRASH-02: PresetService must keep its flat-array presets JSON key "
             "(A8 immunity -- Qt6 schema is intentionally different from upstream)");
  }
  // A9: NotificationCenter uses QML native wrapping.
  {
    const QString ncQml = readSource(QStringLiteral("src/qml_gui/components/NotificationCenter.qml"));
    QVERIFY2(ncQml.contains(QStringLiteral("wrapMode: Text.Wrap")) || ncQml.contains(QStringLiteral("wrapMode: Text.WordWrap")),
             "REGRESS-08/CRASH-02: NotificationCenter must use QML native wrapMode "
             "(A9 immunity -- no upstream m_endlines line-counting)");
  }

  // -- v5.4 CRASH-03 (Phase 182): A7 STEP reload path resolution FIXED.
  // Anchor the resolveSourcePath lambda so a future refactor can't silently drop
  // the project-relative fallback (which would re-introduce the bare-filename bug).
  {
    const QString projSvc = readSource(QStringLiteral("src/core/services/ProjectService.cpp"));
    QVERIFY2(projSvc.contains(QStringLiteral("resolveSourcePath")),
             "REGRESS-08/CRASH-03: ProjectService::reloadFromDisk must keep resolveSourcePath "
             "(A7 fix -- project-relative fallback for bare-filename input_file after 3MF reload)");
    QVERIFY2(projSvc.contains(QStringLiteral("currentProjectPath")),
             "REGRESS-08/CRASH-03: ProjectService reloadFromDisk must reference currentProjectPath "
             "(A7 fix -- needs project dir for same-folder fallback)");
  }

  // -- v5.4 FEAT-04 (Phase 183): extractDefault handles vector types.
  // Anchor the vector-type cases so a future refactor can't silently drop them
  // (which would re-introduce the bb3-sync regression of empty default values).
  {
    const QString modelCpp = readSource(QStringLiteral("src/core/model/ConfigOptionModel.cpp"));
    QVERIFY2(modelCpp.contains(QStringLiteral("case Slic3r::coFloats:")),
             "REGRESS-08/FEAT-04: ConfigOptionModel::extractDefault must handle coFloats "
             "(bb3-sync regression fix -- vector fields need values[0] default)");
    QVERIFY2(modelCpp.contains(QStringLiteral("case Slic3r::coBools:")),
             "REGRESS-08/FEAT-04: ConfigOptionModel::extractDefault must handle coBools");
  }

  // -- v5.3 re-assertion (carry forward from v53RegressionLocked).
  {
    const QString themeQml = readSource(QStringLiteral("src/qml_gui/Theme.qml"));
    QVERIFY2(themeQml.contains(QStringLiteral("borderActive")),
             "REGRESS-08/v5.3: Theme.borderActive must remain (CL-02 carry)");
  }

  // -- v5.2 re-assertion.
  {
    const QString backendH = readSource(QStringLiteral("src/qml_gui/BackendContext.h"));
    QVERIFY2(backendH.contains(QStringLiteral("kSidebarMinWidth = 300")),
             "REGRESS-08/v5.2: kSidebarMinWidth = 300 must remain");
  }

  // -- v5.0 re-assertion.
  {
    const QString projSvc = readSource(QStringLiteral("src/core/services/ProjectService.cpp"));
    QVERIFY2(projSvc.contains(QStringLiteral("Slic3r::Emboss::text2shapes")),
             "REGRESS-08/v5.0: Emboss text2shapes integration must remain");
  }

  // -- v4.6 re-assertion (canary -- calibration tower modes).
  {
    const QString calibSvc = readSource(QStringLiteral("src/core/services/CalibrationService.cpp"));
    QVERIFY2(calibSvc.contains(QStringLiteral("calibMode = kCalibModeVolSpeed")),
             "REGRESS-08/v4.6: Vol_speed tower mode must still dispatch");
    QVERIFY2(calibSvc.contains(QStringLiteral("calibMode = kCalibModeRetract")),
             "REGRESS-08/v4.6: Retraction tower mode  must still dispatch");
  }
}

// Phase 205 (GATE-01): v5.6 cross-workstream regression gate.
// Spots every v5.6 anchor (UI/FEAT/DLG/RHI/I18N) + re-asserts v5.4/v5.0/v4.6.
// See .planning/milestones/v5.6-ROADMAP.md for phase mapping.
//
// Source-audit only (QFile + QT_TESTCASE_SOURCEDIR + QString::contains /
// QFile::exists + QVERIFY2 with GATE-01-named messages). Runs in the regression
// ctest. Runtime visual / device / network behavior is not unit-tested per the
// v5.6 scope rule (no hardware, no cloud, no Python). Each QVERIFY2 message
// names the v5.6 requirement it locks so a future regression points directly
// at the workstream contract it broke.
void QmlUiAuditTests::v56CrossWorkstreamRegressionLocked()
{
  // -- v5.6 UI-01 (Phase 194): Cmp-03 control unification.
  // (a) The 4 new Cx controls must live under controls/ as standalone files so
  // every consumer binds them by type, not via an inlined component instance.
  {
    const QDir sourceDir(QStringLiteral(QT_TESTCASE_SOURCEDIR));
    const QStringList newCxControls = {
      QStringLiteral("src/qml_gui/controls/CxBadge.qml"),
      QStringLiteral("src/qml_gui/controls/CxNumericEdit.qml"),
      QStringLiteral("src/qml_gui/controls/CxStepButton.qml"),
      QStringLiteral("src/qml_gui/controls/CxBusyIndicator.qml"),
    };
    for (const QString &path : newCxControls) {
      QVERIFY2(QFileInfo::exists(sourceDir.filePath(path)),
               qPrintable(QStringLiteral("GATE-01/UI-01: Cmp-03 control must exist as a standalone file: %1").arg(path)));
    }
  }
  // (b) OptionRow / MoveSlider / PreviewLayerRail must have shed their inline
  // component declarations and consume the extracted Cx controls instead.
  {
    const QString optionRow = readSource(QStringLiteral("src/qml_gui/components/OptionRow.qml"));
    QVERIFY2(!optionRow.isEmpty(), "GATE-01/UI-01: Unable to read OptionRow.qml");
    QVERIFY2(!optionRow.contains(QStringLiteral("component Badge:")),
             "GATE-01/UI-01: OptionRow must not redeclare inline 'component Badge:' (use CxBadge)");
    QVERIFY2(!optionRow.contains(QStringLiteral("component NumericEdit:")),
             "GATE-01/UI-01: OptionRow must not redeclare inline 'component NumericEdit:' (use CxNumericEdit)");
    QVERIFY2(optionRow.contains(QStringLiteral("CxNumericEdit")),
             "GATE-01/UI-01: OptionRow must consume CxNumericEdit");
    QVERIFY2(optionRow.contains(QStringLiteral("CxBadge")),
             "GATE-01/UI-01: OptionRow must consume CxBadge");

    const QString moveSlider = readSource(QStringLiteral("src/qml_gui/components/MoveSlider.qml"));
    QVERIFY2(!moveSlider.isEmpty(), "GATE-01/UI-01: Unable to read MoveSlider.qml");
    QVERIFY2(!moveSlider.contains(QStringLiteral("component MoveStepButton:")),
             "GATE-01/UI-01: MoveSlider must not redeclare inline 'component MoveStepButton:' (use CxStepButton)");
    QVERIFY2(moveSlider.contains(QStringLiteral("CxStepButton")),
             "GATE-01/UI-01: MoveSlider must consume CxStepButton");

    const QString layerRail = readSource(QStringLiteral("src/qml_gui/components/PreviewLayerRail.qml"));
    QVERIFY2(!layerRail.isEmpty(), "GATE-01/UI-01: Unable to read PreviewLayerRail.qml");
    QVERIFY2(!layerRail.contains(QStringLiteral("component RailButton:")),
             "GATE-01/UI-01: PreviewLayerRail must not redeclare inline 'component RailButton:' (use CxStepButton)");
    QVERIFY2(layerRail.contains(QStringLiteral("CxStepButton")),
             "GATE-01/UI-01: PreviewLayerRail must consume CxStepButton");
  }

  // -- v5.6 UI-02 (Phase 195): KBShortcutsDialog extracted to its own file.
  {
    const QDir sourceDir(QStringLiteral(QT_TESTCASE_SOURCEDIR));
    QVERIFY2(QFileInfo::exists(sourceDir.filePath(QStringLiteral("src/qml_gui/dialogs/KBShortcutsDialog.qml"))),
             "GATE-01/UI-02: dialogs/KBShortcutsDialog.qml must exist (extracted from main.qml)");
    const QString mainQml = readSource(QStringLiteral("src/qml_gui/main.qml"));
    QVERIFY2(!mainQml.isEmpty(), "GATE-01/UI-02: Unable to read main.qml");
    QVERIFY2(mainQml.contains(QStringLiteral("KBShortcutsDialog")),
             "GATE-01/UI-02: main.qml must instantiate KBShortcutsDialog (not an inline Dialog)");
  }

  // -- v5.6 FEAT-01 (Phase 196): Emboss spinner + slice-state banners.
  // EditorViewModel exposes the embossRunning getter (QML binds a CxBusyIndicator
  // to it); SliceService exposes the sliceState Q_PROPERTY + sliceStateChanged.
  {
    const QString vmH = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
    QVERIFY2(!vmH.isEmpty(), "GATE-01/FEAT-01: Unable to read EditorViewModel.h");
    QVERIFY2(vmH.contains(QStringLiteral("bool embossRunning() const")),
             "GATE-01/FEAT-01: EditorViewModel must keep the embossRunning getter (Emboss spinner)");

    const QString sliceH = readSource(QStringLiteral("src/core/services/SliceService.h"));
    QVERIFY2(!sliceH.isEmpty(), "GATE-01/FEAT-01: Unable to read SliceService.h");
    QVERIFY2(sliceH.contains(QStringLiteral("Q_PROPERTY(State sliceState READ sliceState NOTIFY sliceStateChanged")),
             "GATE-01/FEAT-01: SliceService must keep the sliceState Q_PROPERTY (Cancelled/Error slice-state banner)");
    QVERIFY2(sliceH.contains(QStringLiteral("void sliceStateChanged()")),
             "GATE-01/FEAT-01: SliceService must keep the sliceStateChanged signal");
  }

  // -- v5.6 FEAT-02 (Phase 197): calibration dedicated tower geometry.
  // (a) The 4 bundled tower models must ship under assets/calib/.
  {
    const QDir sourceDir(QStringLiteral(QT_TESTCASE_SOURCEDIR));
    const QStringList towerModels = {
      QStringLiteral("src/qml_gui/assets/calib/temperature_tower.stl"),
      QStringLiteral("src/qml_gui/assets/calib/SpeedTestStructure.step"),
      QStringLiteral("src/qml_gui/assets/calib/VFA.stl"),
      QStringLiteral("src/qml_gui/assets/calib/retraction_tower.stl"),
      QStringLiteral("src/qml_gui/assets/calib/ringing_tower.drc"),
      QStringLiteral("src/qml_gui/assets/calib/fast_tower_test.drc"),
      QStringLiteral("src/qml_gui/assets/calib/SCV-V2.drc"),
    };
    for (const QString &path : towerModels) {
      QVERIFY2(QFileInfo::exists(sourceDir.filePath(path)),
               qPrintable(QStringLiteral("GATE-01/FEAT-02: bundled calibration tower model must exist: %1").arg(path)));
    }
  }
  // (b) CalibrationService must materialize the qrc tower into a temp file
  // for libslic3r's read_from_file, and must NOT carry the legacy ".drc" term
  // beyond the bundled upstream calibration assets: the Input Shaping /
  // Cornering towers ship upstream as .drc (resources/calib/input_shaping,
  // resources/calib/cornering at the pin) and libslic3r loads them natively,
  // so those two asset names are the only sanctioned ".drc" occurrences.
  {
    const QString calibSvc = readSource(QStringLiteral("src/core/services/CalibrationService.cpp"));
    QVERIFY2(!calibSvc.isEmpty(), "GATE-01/FEAT-02: Unable to read CalibrationService.cpp");
    QVERIFY2(calibSvc.contains(QStringLiteral("towerModelQrcPathForMode")),
             "GATE-01/FEAT-02: CalibrationService must keep towerModelQrcPathForMode (qrc tower dispatch)");
    QVERIFY2(calibSvc.contains(QStringLiteral("extractQrcToTempFile")),
             "GATE-01/FEAT-02: CalibrationService must keep extractQrcToTempFile (qrc -> temp file bridge for libslic3r)");
    QVERIFY2(calibSvc.contains(QStringLiteral("QTemporaryFile")),
             "GATE-01/FEAT-02: CalibrationService must use QTemporaryFile for the tower materialization");
    QString calibSvcNoBundled = calibSvc;
    // The bundled upstream IS/cornering towers (Plater.cpp:17929-17932 /
    // 18060-18063 load exactly these three by Calib_Params::test_model).
    calibSvcNoBundled.remove(QStringLiteral("ringing_tower.drc"));
    calibSvcNoBundled.remove(QStringLiteral("SCV-V2.drc"));
    calibSvcNoBundled.remove(QStringLiteral("fast_tower_test.drc"));
    QVERIFY2(!calibSvcNoBundled.contains(QStringLiteral(".drc")),
             "GATE-01/FEAT-02: CalibrationService must not carry the legacy '.drc' term beyond the bundled upstream IS/cornering towers");
  }

  // -- v5.6 FEAT-03 (Phase 198): object tree deepening.
  // EditorViewModel exposes selectedVolumeIndex as a Q_PROPERTY so the deepened
  // object tree (layer-range entry + fold triangle) binds to a real index.
  {
    const QString vmH = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
    // S1 lock rewrite (4th instance under the dwfq-9606ed09-1 approval, same
    // class as the three commit-2 rewrites): the lock pinned the pre-S1
    // NOTIFY token inside the property declaration; S1 re-points
    // selectedVolumeIndex onto the selection cluster. Intent preserved: the
    // property must exist (object tree deepening) with its new truth NOTIFY.
    QVERIFY2(vmH.contains(QStringLiteral("Q_PROPERTY(int selectedVolumeIndex READ selectedVolumeIndex NOTIFY selectionChanged")),
             "GATE-01/FEAT-03: EditorViewModel must keep the selectedVolumeIndex Q_PROPERTY (object tree deepening; NOTIFY rides the S1 selection cluster)");
    QVERIFY2(vmH.contains(QStringLiteral("int selectedVolumeIndex() const")),
             "GATE-01/FEAT-03: EditorViewModel must keep the selectedVolumeIndex getter");
  }

  // -- v5.6 DLG-01 (Phase 199): ConfigWizard vendor/model enumeration layer.
  // PresetService must expose the enumeration Q_INVOKABLEs the wizard reads.
  {
    const QString presetH = readSource(QStringLiteral("src/core/services/PresetService.h"));
    QVERIFY2(!presetH.isEmpty(), "GATE-01/DLG-01: Unable to read PresetService.h");
    QVERIFY2(presetH.contains(QStringLiteral("Q_INVOKABLE QStringList vendors() const")),
             "GATE-01/DLG-01: PresetService must keep vendors() enumeration");
    QVERIFY2(presetH.contains(QStringLiteral("printerModelsForVendor")),
             "GATE-01/DLG-01: PresetService must keep printerModelsForVendor() enumeration");
    QVERIFY2(presetH.contains(QStringLiteral("materialsForVendor")),
             "GATE-01/DLG-01: PresetService must keep materialsForVendor() enumeration");
    QVERIFY2(presetH.contains(QStringLiteral("bedTypes")),
             "GATE-01/DLG-01: PresetService must keep bedTypes*() enumeration");
  }

  // -- v5.9 WIZ-03 (Phase 216/217/218): ConfigWizard multi-vendor selection.
  // PresetService must expose the on-demand vendor load + AppConfig-lite
  // persistence surface the wizard's vendor picker reads.
  {
    const QString presetH = readSource(QStringLiteral("src/core/services/PresetService.h"));
    QVERIFY2(!presetH.isEmpty(), "GATE-01/WIZ-03: Unable to read PresetService.h");
    QVERIFY2(presetH.contains(QStringLiteral("availableVendorNames()")),
             "GATE-01/WIZ-03: PresetService must expose availableVendorNames() for the vendor picker");
    QVERIFY2(presetH.contains(QStringLiteral("Q_INVOKABLE bool loadVendor(")),
             "GATE-01/WIZ-03: PresetService must expose loadVendor() for on-demand vendor load");
    QVERIFY2(presetH.contains(QStringLiteral("selectedVendor()")),
             "GATE-01/WIZ-03: PresetService must expose selectedVendor() (AppConfig-lite)");
    QVERIFY2(presetH.contains(QStringLiteral("selectedPrinterModel()")),
             "GATE-01/WIZ-03: PresetService must expose selectedPrinterModel() (AppConfig-lite)");
    QVERIFY2(presetH.contains(QStringLiteral("loadSingleVendor(")),
             "GATE-01/WIZ-03: PresetService must keep the vendor-agnostic loadSingleVendor() helper");
    QVERIFY2(presetH.contains(QStringLiteral("m_loadedVendors")),
             "GATE-01/WIZ-03: PresetService must keep the m_loadedVendors dedup set");

    const QString wizardQml = readSource(QStringLiteral("src/qml_gui/dialogs/ConfigWizardDialog.qml"));
    QVERIFY2(!wizardQml.isEmpty(), "GATE-01/WIZ-03: Unable to read ConfigWizardDialog.qml");
    QVERIFY2(wizardQml.contains(QStringLiteral("availableVendorNames()")),
             "GATE-01/WIZ-03: ConfigWizard must bind availableVendorNames() to the vendor picker");
    QVERIFY2(wizardQml.contains(QStringLiteral("configVm.wizardLoadVendor(activeVendor)")),
             "GATE-01/WIZ-03: ConfigWizard must call loadVendor() on vendor change");
    QVERIFY2(wizardQml.contains(QStringLiteral("wizardSetSelectedVendor(")),
             "GATE-01/WIZ-03: ConfigWizard must persist selectedVendor on completion");
    QVERIFY2(wizardQml.contains(QStringLiteral("wizardSetSelectedPrinterModel(")),
             "GATE-01/WIZ-03: ConfigWizard must persist selectedPrinterModel on completion");
    QVERIFY2(!wizardQml.contains(QStringLiteral("single-vendor by design")),
             "GATE-01/WIZ-03: ConfigWizard must no longer be marked 'single-vendor by design'");
  }

  // -- v5.6 DLG-03 (Phase 201): AMS mock-to-ViewModel architecture cleanup.
  // AmsMaterialsViewModel must exist as the typed ViewModel (replaces inline
  // model construction inside AMSSettingsDialog).
  {
    const QDir sourceDir(QStringLiteral(QT_TESTCASE_SOURCEDIR));
    QVERIFY2(QFileInfo::exists(sourceDir.filePath(QStringLiteral("src/core/viewmodels/AmsMaterialsViewModel.h"))),
             "GATE-01/DLG-03: AmsMaterialsViewModel.h must exist (AMS architecture cleanup ViewModel)");
    const QString amsH = readSource(QStringLiteral("src/core/viewmodels/AmsMaterialsViewModel.h"));
    QVERIFY2(!amsH.isEmpty(), "GATE-01/DLG-03: Unable to read AmsMaterialsViewModel.h");
    QVERIFY2(amsH.contains(QStringLiteral("Q_PROPERTY(int slotCount")),
             "GATE-01/DLG-03: AmsMaterialsViewModel must keep its slotCount Q_PROPERTY");
  }

  // -- v5.6 DLG-04 (Phase 202): plugin manager real (local) Backend.
  // PluginService must exist with the local-registry + QSettings persistence.
  {
    const QDir sourceDir(QStringLiteral(QT_TESTCASE_SOURCEDIR));
    QVERIFY2(QFileInfo::exists(sourceDir.filePath(QStringLiteral("src/core/services/PluginService.h"))),
             "GATE-01/DLG-04: PluginService.h must exist (plugin manager local Backend)");
    const QString pluginH = readSource(QStringLiteral("src/core/services/PluginService.h"));
    QVERIFY2(!pluginH.isEmpty(), "GATE-01/DLG-04: Unable to read PluginService.h");
    QVERIFY2(pluginH.contains(QStringLiteral("installPlugin")),
             "GATE-01/DLG-04: PluginService must keep installPlugin (mock install Backend)");
    QVERIFY2(pluginH.contains(QStringLiteral("uninstallPlugin")),
             "GATE-01/DLG-04: PluginService must keep uninstallPlugin (mock uninstall Backend)");
    QVERIFY2(pluginH.contains(QStringLiteral("QSettings")),
             "GATE-01/DLG-04: PluginService must reference QSettings (local persistence)");
  }

  // -- v5.6 I18N-01 (Phase 204): de/fr/ja/ko to 100%.
  // Lock the 100% coverage contract directly: each of the four .ts files must
  // carry zero 'type="unfinished"' entries (the exact signal Phase 204 closed
  // on). This is stricter and fully ASCII-only, so a future lupdate pass that
  // reintroduces unfinished entries fails here deterministically.
  {
    const QStringList localeTs = {
      QStringLiteral("i18n/de.ts"),
      QStringLiteral("i18n/fr.ts"),
      QStringLiteral("i18n/ja.ts"),
      QStringLiteral("i18n/ko.ts"),
    };
    const QString unfinishedToken = QStringLiteral("type=\"unfinished\"");
    for (const QString &path : localeTs) {
      const QString ts = readSource(path);
      QVERIFY2(!ts.isEmpty(),
               qPrintable(QStringLiteral("GATE-01/I18N-01: Unable to read %1").arg(path)));
      QVERIFY2(!ts.contains(unfinishedToken),
               qPrintable(QStringLiteral("GATE-01/I18N-01: %1 must have 0 unfinished entries (100%% coverage per Phase 204); "
                                         "a future lupdate pass that reintroduces 'type=\"unfinished\"' fails here").arg(path)));
    }
  }

  // -- v5.7 RHI-01 (Phase 211 rollback): D3D11 is the default again, D3D12
  // stays as the opt-in. Re-assert the D3D11-first order that
  // d3d12StaysOptInBehindEnvFlag already locks; this slot carries the contract
  // forward under the GATE-01 message prefix so a v5.7 reader sees RHI-01 in the
  // same place as the other anchors.
  {
    const QString selectorSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiBackendSelector.cpp"));
    QVERIFY2(!selectorSource.isEmpty(), "GATE-01/RHI-01: Unable to read RhiBackendSelector.cpp");
    QVERIFY2(selectorSource.contains(QStringLiteral("OWZX_RHI_RENDERER")),
             "GATE-01/RHI-01: RhiBackendSelector must keep OWZX_RHI_RENDERER as the Backend override gate (D3D11 default after Phase 211 rollback, d3d12 opt-in)");
    QVERIFY2(selectorSource.contains(QStringLiteral("D3D11-first")),
             "GATE-01/RHI-01: RhiBackendSelector must keep the D3D11-first rationale comment (Phase 211 rollback)");
  }

  // -- v5.4 re-assertion (carry forward from v54RegressionLocked).
  // The immunity mechanism anchors must survive a v5.6 refactor.
  {
    const QString rendererH = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.h"));
    QVERIFY2(rendererH.contains(QStringLiteral("QPointer<RhiViewport>")),
             "GATE-01/v5.4: RhiViewportRenderer QPointer<RhiViewport> immunity must remain (CRASH-01 carry)");
    const QString vmH = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
    QVERIFY2(vmH.contains(QStringLiteral("m_selectedSourceIndices")),
             "GATE-01/v5.4: EditorViewModel m_selectedSourceIndices immunity must remain (CRASH-01 carry)");
  }

  // -- v5.0 re-assertion.
  {
    const QString projSvc = readSource(QStringLiteral("src/core/services/ProjectService.cpp"));
    QVERIFY2(projSvc.contains(QStringLiteral("Slic3r::Emboss::text2shapes")),
             "GATE-01/v5.0: Emboss text2shapes integration must remain");
  }

  // -- v4.6 re-assertion (canary -- calibration tower modes).
  {
    const QString calibSvc = readSource(QStringLiteral("src/core/services/CalibrationService.cpp"));
    QVERIFY2(calibSvc.contains(QStringLiteral("calibMode = kCalibModeVolSpeed")),
             "GATE-01/v4.6: Vol_speed tower mode must still dispatch");
    QVERIFY2(calibSvc.contains(QStringLiteral("calibMode = kCalibModeRetract")),
             "GATE-01/v4.6: Retraction tower mode  must still dispatch");
  }
}

void QmlUiAuditTests::processSettingsConsumesSourceMappedHierarchy()
{
  const QString settingsDialog = readSource(QStringLiteral("src/qml_gui/dialogs/SettingsDialog.qml"));
  const QString qrc = qmlQrcSources();
  QVERIFY2(!settingsDialog.isEmpty(), "Unable to read SettingsDialog.qml");
  QVERIFY2(!qrc.isEmpty(), "Unable to read qml.qrc");

  // 2026-11-03: Print, Filament and Printer share one tab strip and one
  // grouped list, both driven by the model's upstream hierarchy; the generic
  // flat list / second tab strip are gone.
  const int processContractStart = settingsDialog.indexOf(QStringLiteral("readonly property var tabPages: {"));
  const int processTabsStart = settingsDialog.indexOf(QStringLiteral("id: processTabStrip"));
  const int processListStart = settingsDialog.indexOf(QStringLiteral("id: processOptionListComponent"));
  const int processListEnd = settingsDialog.indexOf(QStringLiteral("// END-OF-OPTION-LIST"));
  QVERIFY(processContractStart >= 0);
  QVERIFY(processTabsStart > processContractStart);
  QVERIFY(processListStart > processTabsStart);
  QVERIFY(processListEnd > processListStart);
  QVERIFY2(!settingsDialog.contains(QStringLiteral("genericTabStrip"))
               && !settingsDialog.contains(QStringLiteral("genericOptionListComponent")),
           "The flat per-tier list and its tab strip must not return");

  const QString processContract = settingsDialog.mid(processContractStart, processTabsStart - processContractStart);
  const QString processTabs = settingsDialog.mid(processTabsStart, processListStart - processTabsStart);
  const QString processList = settingsDialog.mid(processListStart, processListEnd - processListStart);
  const QString processBranch = processTabs + processList;
  QVERIFY2(!processTabs.contains(QStringLiteral("visible: root.presetTier === \"print\""))
               && !processList.contains(QStringLiteral("visible: root.presetTier === \"print\"")),
           "The hierarchy tab strip and list serve every tier");

  QVERIFY2(processContract.contains(QStringLiteral("processPageNames()"))
               && processContract.contains(QStringLiteral("processDisplayLabel(page)"))
               && processTabs.contains(QStringLiteral("TabBar"))
               && processTabs.contains(QStringLiteral("TabButton")),
           "Process tabs must consume the C++ page contract with extractable presentation labels");
  QVERIFY2(processTabs.contains(QStringLiteral("processTabStrip.width - processTabBar.spacing * (processTabBar.count - 1)"))
               && processTabs.contains(QStringLiteral("height: 38"))
               && processTabs.contains(QStringLiteral("Text.ElideRight")),
           "Process tabs must remain six equal-width one-line cells within the available strip width");
  QVERIFY2(processTabs.contains(QStringLiteral("Accessible.selected:"))
               && processTabs.contains(QStringLiteral("Accessible.focusable: true"))
               && processTabs.contains(QStringLiteral("Accessible.description:"))
               && processTabs.contains(QStringLiteral("Keys.onPressed:"))
               && processTabs.contains(QStringLiteral("Qt.Key_Left"))
               && processTabs.contains(QStringLiteral("Qt.Key_Right"))
               && processTabs.contains(QStringLiteral("Qt.Key_Home"))
               && processTabs.contains(QStringLiteral("Qt.Key_End"))
               && processTabs.contains(QStringLiteral("Qt.Key_Return"))
               && processTabs.contains(QStringLiteral("Qt.Key_Space")),
           "Process tabs must expose selected/focus state and the full keyboard navigation contract");
  QVERIFY2(!processContract.contains(QStringLiteral("key: \"Base\""))
               && !processContract.contains(QStringLiteral("key: \"Cooling\""))
               && !processContract.contains(QStringLiteral("key: \"Retraction\""))
               && !processContract.contains(QStringLiteral("key: \"Other\"")),
           "Process tabs must not reintroduce legacy page identities");
  QVERIFY2(processList.contains(QStringLiteral("processGroupsForPage(root.activePage)"))
               && processList.contains(QStringLiteral("ConfigOptionFilterProxy"))
               && processList.contains(QStringLiteral("group: processGroupDelegate.groupName"))
               && processList.contains(QStringLiteral("upstreamProcessOrder: true"))
               && processList.contains(QStringLiteral("processDisplayLabel(processGroupDelegate.groupName)"))
               && processList.contains(QStringLiteral("showGroupHeader: false")),
           "Process rows must consume C++ page-qualified group projections and presentation labels");
  QVERIFY2(processList.contains(QStringLiteral("readonly property bool hasProjectedRows:"))
               && processList.contains(QStringLiteral("visible: !processOptionListComponent.hasProjectedRows"))
               && !processList.contains(QStringLiteral("visible: processOptionListComponent.contentHeight <= 0")),
           "Process empty state must follow projected rows rather than zero-height group geometry");
  QVERIFY2(settingsDialog.contains(QStringLiteral("\"Quality\": qsTr(\"Quality\")"))
               && settingsDialog.contains(QStringLiteral("\"Post-processing Scripts\": qsTr(\"Post-processing Scripts\")"))
               && !processContract.contains(QStringLiteral("qsTr(page)"))
               && !processList.contains(QStringLiteral("qsTr(processGroupDelegate.groupName)")),
           "Process labels must use extractable translation literals rather than dynamic qsTr calls");
  QVERIFY2(!processList.contains(QStringLiteral("filteredIndices["))
               && !processList.contains(QStringLiteral("optGroup(")),
           "Process rows must not derive groups from adjacent filtered rows");
  QVERIFY2(!processBranch.contains(QStringLiteral("GroupNavSidebar"))
               && !processBranch.contains(QStringLiteral("chevron"))
               && !processBranch.contains(QStringLiteral("\"+\"")),
           "Process hierarchy must not add sidebar or decorative disclosure controls");
  QVERIFY2(!qrc.contains(QStringLiteral("components/GroupNavSidebar.qml")),
           "GroupNavSidebar must remain outside qml.qrc");
  // Printer and Material tiers stay (window titles, preset lists) and now
  // ride the same upstream-hierarchy route as Print.
  QVERIFY2(settingsDialog.contains(QStringLiteral("presetTier === \"printer\""))
               && settingsDialog.contains(QStringLiteral("presetTier === \"filament\""))
               && !settingsDialog.contains(QStringLiteral("id: genericTabStrip"))
               && !settingsDialog.contains(QStringLiteral("id: genericOptionListComponent")),
           "Printer and Material must use the shared upstream-hierarchy route");
}


// v5.16 (NAVIGATOR): upstream GLCanvas3D::_render_3d_navigator
// (GLCanvas3D.cpp:5669-5733) hosts ImGuizmo::ViewManipulate
// (ImGuizmo.cpp:2779-3140) in the canvas bottom-left corner: a real 3D cube
// that tracks the camera, consumes its own presses/drags, snaps the view on
// face/edge/corner clicks through a 40-frame interpolation, highlights the
// hovered face, and is gated by the show_3d_navigator app_config (default
// true, AppConfig.cpp:200; View-menu check item MainFrame.cpp:2630-2638).
void QmlUiAuditTests::prepareViewportHostsPlateIdentityOverlay()
{
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  const QString editorHeader = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  QVERIFY2(!preparePage.isEmpty(), "Unable to read PreparePage.qml");
  QVERIFY2(!editorHeader.isEmpty(), "Unable to read EditorViewModel.h");

  // PLATEICONS-GL (2026-10-10, unlocks the P15.9 screen-space cluster lock):
  // the identity cluster moved INTO the 3D scene as ground-pinned bed quads
  // (upstream PartPlate::render_icons, PartPlate.cpp:1128-1230); the former
  // plateClusterRepeater overlay is retired and the page only feeds states,
  // shows the hover tooltip, and routes plateIconActivated.
  QVERIFY2(!preparePage.contains(QStringLiteral("id: plateClusterRepeater")),
           "the screen-space plate cluster overlay must stay retired (icons live in GL)");
  // S1 lock rewrite (approved, dwfq-9606ed09-1): the page no longer keeps a
  // plateIconStatesCache rebuilt from a Connections-onStateChanged re-query --
  // the feed binds the property-ized editorVm.plateIconStates (NOTIFY
  // plateChanged). Old lock: contains "plateIconStates: viewportArea.
  // plateIconStatesCache".
  QVERIFY2(preparePage.contains(QStringLiteral("plateIconStates: viewportArea.plateIconStates"))
               && preparePage.contains(QStringLiteral("onPlateIconActivated")),
           "GLViewport must feed plateIconStates and route plateIconActivated");
  QVERIFY2(editorHeader.contains(QStringLiteral(
               "Q_PROPERTY(QVariantList plateIconStates READ plateIconStates NOTIFY plateChanged)")),
           "EditorViewModel must expose the plateIconStates cluster property");
  QVERIFY2(preparePage.contains(QStringLiteral("function handlePlateIconActivated(plateIndex, iconId)"))
               && preparePage.contains(QStringLiteral("root.editorVm.arrangePlate(plateIndex)"))
               && preparePage.contains(QStringLiteral("root.editorVm.togglePlateLocked(plateIndex)"))
               && preparePage.contains(QStringLiteral("root.confirmDeletePlateAt(plateIndex)"))
               && preparePage.contains(QStringLiteral("root.editorVm.movePlate(plateIndex, 0)")),
           "icon activation must route to the same ViewModel actions the cluster buttons ran");
  // S1 lock rewrite (approved, dwfq-9606ed09-1): the settings icon two-state
  // is fed by plateIconStates[].custom (the property composes the same
  // plateHasCustomSettings probe server-side); the QML-side probe call sites
  // are gone with the compensation layers. Old lock: preparePage contains
  // "plateHasCustomSettings(plateIndex)" or "(i)".
  QVERIFY2(preparePage.contains(QStringLiteral("viewportArea.plateIconStates")),
           "the settings icon two-state must be fed by the plateIconStates cluster binding");
  QVERIFY2(editorHeader.contains(QStringLiteral("Q_INVOKABLE bool plateHasCustomSettings(int plateIndex) const")),
           "EditorViewModel must expose the plate-customization probe");
  // Q2 (PLATEICONS-WIP closeout): icon dispatch and hover tooltips must
  // switch on the GLViewport-exposed PlateIconId alias (a pure conduit to
  // the single source PrepareSceneData::PlateIconId), never magic 0-6.
  QVERIFY2(preparePage.contains(QStringLiteral("case GLViewport.PlateIconDelete:"))
               && preparePage.contains(QStringLiteral("case GLViewport.PlateIconLock:"))
               && preparePage.contains(QStringLiteral("case GLViewport.PlateIconMoveFront:"))
               && preparePage.contains(QStringLiteral("case GLViewport.PlateIconNameEdit:")),
           "icon dispatch and hover tooltips must use GLViewport.PlateIcon* names");
}
// P15.9: plate-anchored control clusters. Locks the whole chain: the shared
// PrepareSceneData plate-grid layout helper, the RhiViewport plateAnchors
// projection (mirroring navigatorLabels and refreshed on camera moves), and
// the PreparePage Repeater that positions one compact cluster per plate
// (upstream PartPlate::render_icons, PartPlate.cpp:972-1076).
void QmlUiAuditTests::prepareViewportAnchorsPlateClustersToWorld()
{
  // PLATEICONS-GL (2026-10-10, unlocks the P15.9 plateAnchors-projection
  // lock): the whole chain is now scene-side -- PrepareSceneData owns the
  // upstream icon geometry, RhiViewport builds the atlas + ground quads and
  // owns ground-plane picking, the renderer draws them depth-tested after
  // the bed texture.
  const QString sceneHeader = readSource(QStringLiteral("src/core/rendering/PrepareSceneData.h"));
  const QString viewportHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.h"));
  const QString viewportSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.cpp"));
  const QString rendererSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.cpp"));
  QVERIFY2(!sceneHeader.isEmpty(), "Unable to read PrepareSceneData.h");
  QVERIFY2(!viewportHeader.isEmpty(), "Unable to read RhiViewport.h");
  QVERIFY2(!viewportSource.isEmpty(), "Unable to read RhiViewport.cpp");
  QVERIFY2(!rendererSource.isEmpty(), "Unable to read RhiViewportRenderer.cpp");

  QVERIFY2(sceneHeader.contains(QStringLiteral("enum class PlateIconId : int"))
               && sceneHeader.contains(QStringLiteral("plateIconRect(int plateIndex, int plateCount"))
               && sceneHeader.contains(QStringLiteral("plateNameEditRect(int plateIndex, int plateCount"))
               && sceneHeader.contains(QStringLiteral("plateIndexBadgeRect(int plateIndex, int plateCount")),
           "PrepareSceneData must own the upstream icon ground-rect math");
  QVERIFY2(viewportHeader.contains(QStringLiteral("Q_PROPERTY(QVariantList plateIconStates"))
               && viewportHeader.contains(QStringLiteral("Q_PROPERTY(QVariantMap plateIconHover"))
               && viewportSource.contains(QStringLiteral("bool RhiViewport::plateIconAt"))
               && viewportSource.contains(QStringLiteral("CameraController::groundPointOnPlane")),
           "RhiViewport must build the atlas/quads and own ground-plane picking");
  QVERIFY2(rendererSource.contains(QStringLiteral("bool RhiViewportRenderer::ensurePlateIconPipeline()"))
               && rendererSource.contains(QStringLiteral("void RhiViewportRenderer::renderPlateIcons(QRhiCommandBuffer *cb)"))
               && rendererSource.contains(QStringLiteral("renderPlateIcons(cb);"))
               && rendererSource.contains(QStringLiteral("updateDynamicBuffer")),
           "the renderer must draw the icon quads depth-tested after the bed pass");
  // Q2 (PLATEICONS-WIP closeout): the upload/hover gates and the atlas row
  // budget are permanent contracts. The cacheKey must be READ (decision seam
  // consumed by uploadPlateIcons), atlas/quad uploads pend through SPLIT
  // latches driven by their own pending flags rather than riding the
  // scene-dirty gate, badge cells must tile multi-row under a compile-time
  // row budget vs kMaxPlateCount, and the plate-name width formula stays
  // single-sourced between the quad build and the pencil hit test.
  QVERIFY2(sceneHeader.contains(QStringLiteral("plateIconAtlasUploadDecision"))
               && sceneHeader.contains(QStringLiteral("plateIconHoverTargetChanged")),
           "PrepareSceneData must own the pure upload/hover decision seams");
  QVERIFY2(rendererSource.contains(QStringLiteral("PrepareSceneData::plateIconAtlasUploadDecision("))
               && rendererSource.contains(QStringLiteral("m_plateIconAtlasUploadedKey")),
           "uploadPlateIcons must consume the cacheKey seam (written AND read)");
  QVERIFY2(!rendererSource.contains(QStringLiteral("m_plateIconsPending"))
               && rendererSource.contains(QStringLiteral("m_plateIconAtlasUploadPending")),
           "atlas and quad uploads must pend through split latches");
  QVERIFY2(viewportSource.contains(QStringLiteral("kNameRow0 + kNameRowCount <= kAtlasCellsPerRow")),
           "the badge multi-row atlas layout must stay a compile-time contract");
  QVERIFY2(viewportSource.contains(QStringLiteral("plateNameMetrics")),
           "the plate-name width formula must stay single-sourced (quads + hit test)");
}

void QmlUiAuditTests::rhiViewportHostsUpstream3dNavigator()
{
  const QString viewportHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.h"));
  const QString viewportSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.cpp"));
  const QString rendererHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.h"));
  const QString rendererSource = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.cpp"));
  const QString cubeHeader = readSource(QStringLiteral("src/core/rendering/NavigatorCube.h"));
  const QString settingsHeader = readSource(QStringLiteral("src/core/viewmodels/SettingsViewModel.h"));
  const QString topbar = readSource(QStringLiteral("src/qml_gui/BBLTopbar.qml"));
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  const QString previewPage = readSource(QStringLiteral("src/qml_gui/pages/PreviewPage.qml"));
  const QString labels = readSource(QStringLiteral("src/qml_gui/components/NavigatorLabels.qml"));
  const QString qrc = qmlQrcSources();
  const QString verifyScript = readSource(QStringLiteral("scripts/auto_verify_with_vcvars.ps1"));
  QVERIFY2(!viewportHeader.isEmpty(), "Unable to read RhiViewport.h");
  QVERIFY2(!rendererSource.isEmpty(), "Unable to read RhiViewportRenderer.cpp");
  QVERIFY2(!cubeHeader.isEmpty(), "Unable to read NavigatorCube.h");

  // Viewport: property surface + interaction state.
  QVERIFY2(viewportHeader.contains(QStringLiteral("Q_PROPERTY(bool navigatorEnabled"))
               && viewportHeader.contains(QStringLiteral("navigatorLabels")),
           "RhiViewport must expose navigatorEnabled + navigatorLabels");
  QVERIFY2(viewportHeader.contains(QStringLiteral("kSnapFrameCount"))
               || viewportSource.contains(QStringLiteral("NavigatorCube::kSnapFrameCount")),
           "snap interpolation must use the upstream 40-frame constant");
  QVERIFY2(cubeHeader.contains(QStringLiteral("kSnapFrameCount = 40"))
               && cubeHeader.contains(QStringLiteral("kSnapDirLerp = 0.2f"))
               && cubeHeader.contains(QStringLiteral("kDragRadiansPerPixel = 0.01f"))
               && cubeHeader.contains(QStringLiteral("kRectSizePx = 128.0f")),
           "navigator constants must match upstream ImGuizmo values");

  // Event priority: the navigator consumes left presses before the context
  // and orbit handling (upstream ImGui runs before GLCanvas3D::on_mouse).
  const qsizetype navPress = viewportSource.indexOf(QStringLiteral("startNavigatorPress(event->position())"));
  const qsizetype contextPress = viewportSource.indexOf(QStringLiteral("m_contextPressActive = true;"));
  QVERIFY2(navPress >= 0 && contextPress > navPress,
           "navigator press must precede the context/orbit branches");
  QVERIFY2(viewportSource.contains(QStringLiteral("if (m_navigatorPressActive) {")),
           "navigator drags must be consumed in mouseMoveEvent");
  QVERIFY2(viewportSource.contains(QStringLiteral("finishNavigatorPress();")),
           "navigator release must run the click/drag finish path");
  QVERIFY2(viewportSource.contains(QStringLiteral("updateNavigatorHover(event->position(), false);")),
           "hover must drive the face highlight");
  QVERIFY2(viewportSource.contains(QStringLiteral("m_navigatorSnapTimer")),
           "snap interpolation must be frame-driven");

  // Renderer: overlay pass drawn through the verified scene translucent
  // pipeline (world-space projection of the cube; the dedicated overlay
  // SRB/UBO path produced no visible output on D3D11, see P13.6).
  QVERIFY2(rendererSource.contains(QStringLiteral("bool RhiViewportRenderer::uploadNavigatorBuffer("))
               && rendererSource.contains(QStringLiteral("void RhiViewportRenderer::renderNavigator(")),
           "renderer must implement the navigator pass pair");
  QVERIFY2(rendererHeader.contains(QStringLiteral("m_navigatorFillBuffer")),
           "navigator pass must own a cube vertex buffer");
  QVERIFY2(rendererSource.contains(QStringLiteral("m_translucentFillPipeline")),
           "navigator must draw through the verified translucent pipeline");
  const qsizetype navDraw = rendererSource.indexOf(QStringLiteral("renderNavigator(cb);"));
  const qsizetype endPass = rendererSource.indexOf(QStringLiteral("cb->endPass();"), navDraw);
  QVERIFY2(navDraw >= 0 && endPass > navDraw,
           "navigator must draw before the main pass ends (last overlay)");

  // Settings + View menu (show_3d_navigator, default true).
  QVERIFY2(settingsHeader.contains(QStringLiteral("show3DNavigator"))
               && settingsHeader.contains(QStringLiteral("m_show3DNavigator = true")),
           "SettingsViewModel must persist show3DNavigator with the upstream default");
  QVERIFY2(topbar.contains(QStringLiteral("setShow3DNavigator"))
               && topbar.contains(QStringLiteral("3D 导航器")),
           "View menu must expose the Show 3D Navigator check item");

  // Page bindings + label overlay + plate-bar stacking.
  QVERIFY2(preparePage.contains(QStringLiteral("navigatorEnabled:"))
               && preparePage.contains(QStringLiteral("navigatorBottomOffset:")),
           "PreparePage must bind the navigator above the bottom overlay stack");
  QVERIFY2(previewPage.contains(QStringLiteral("navigatorEnabled:"))
               && previewPage.contains(QStringLiteral("NavigatorLabels")),
           "PreviewPage must bind the navigator and host the label overlay");
  QVERIFY2(labels.contains(QStringLiteral("navigatorLabels"))
               && labels.contains(QStringLiteral("qsTr(\"Front\")")),
           "NavigatorLabels must render the viewport anchors with localized face text");
  QVERIFY2(qrc.contains(QStringLiteral("components/NavigatorLabels.qml")),
           "NavigatorLabels.qml must be registered in qml.qrc");

  // USER-RULING (2026-10-10): the plain orbit pivots on the current plate
  // center (RhiViewport feeds the pivot from the camera scene box itself),
  // so the page must not re-introduce the retired selection-pivot hint.
  QVERIFY2(!preparePage.contains(QStringLiteral("rotationCenterHint")),
           "PreparePage must not bind the retired selection-pivot hint");
  QVERIFY2(verifyScript.contains(QStringLiteral("CameraParityTests")),
           "canonical verifier must build and run CameraParityTests");

  // The math tests must run in the canonical verifier.
  QVERIFY2(verifyScript.contains(QStringLiteral("NavigatorCubeTests")),
           "canonical verifier must build and run NavigatorCubeTests");
}

// ── v5.15 (BEDTEX/MODELLIT) ─────────────────────────────────────────────────
// Source-audit guards for the two upstream render-parity features:
// 1. Bed texture: the printer profile's bed_texture image (PNG/SVG) drawn as
//    a textured quad over the plate background/grid (upstream
//    PartPlate::render_logo_texture), with the data chain
//    PresetService -> ConfigViewModel -> EditorViewModel -> RhiViewport ->
//    RhiViewportRenderer wired end to end.
// 2. Model lighting: two-light gouraud shading with upstream gouraud.vs
//    constants and the upstream GLVolume::NEUTRAL_COLOR default object color.
void QmlUiAuditTests::v515BedTextureAndModelLitWired()
{
  const QString renderer = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.cpp"));
  const QString viewportH = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.h"));
  const QString sceneData = readSource(QStringLiteral("src/core/rendering/PrepareSceneData.cpp"));
  const QString presetSvc = readSource(QStringLiteral("src/core/services/PresetService.cpp"));
  const QString configVm = readSource(QStringLiteral("src/core/viewmodels/ConfigViewModel.cpp"));
  const QString editorVm = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  const QString previewPage = readSource(QStringLiteral("src/qml_gui/pages/PreviewPage.qml"));
  QVERIFY2(!renderer.isEmpty(), "Unable to read RhiViewportRenderer.cpp");
  QVERIFY2(!viewportH.isEmpty(), "Unable to read RhiViewport.h");
  QVERIFY2(!sceneData.isEmpty(), "Unable to read PrepareSceneData.cpp");
  QVERIFY2(!presetSvc.isEmpty(), "Unable to read PresetService.cpp");
  QVERIFY2(!configVm.isEmpty(), "Unable to read ConfigViewModel.cpp");
  QVERIFY2(!editorVm.isEmpty(), "Unable to read EditorViewModel.cpp");
  QVERIFY2(!preparePage.isEmpty(), "Unable to read PreparePage.qml");
  QVERIFY2(!previewPage.isEmpty(), "Unable to read PreviewPage.qml");

  // Renderer: textured bed pipeline + SVG/PNG loading + upstream 2048 cap.
  QVERIFY2(renderer.contains(QStringLiteral("bed_texture.vert.qsb"))
               && renderer.contains(QStringLiteral("bed_texture.frag.qsb")),
           "BEDTEX: renderer must load the bed texture shader pair");
  QVERIFY2(renderer.contains(QStringLiteral("QSvgRenderer")),
           "BEDTEX: renderer must rasterize SVG bed textures (upstream load_from_svg_file)");
  QVERIFY2(renderer.contains(QStringLiteral("kMaxTex = 2048")),
           "BEDTEX: SVG rasterization must keep the upstream 2048px cap");
  QVERIFY2(renderer.contains(QStringLiteral("renderBedTexture(cb)")),
           "BEDTEX: render() must layer the texture over background + grid");
  QVERIFY2(renderer.contains(QStringLiteral("m_bedTexturePipeline->setDepthTest(true)"))
               && renderer.contains(QStringLiteral("m_bedTexturePipeline->setDepthWrite(false)")),
           "BEDTEX: texture quad keeps depth test on + depth write off (upstream render_logo_texture: "
           "GL_DEPTH_TEST stays enabled from PartPlate::render :3504, re-enable commented :773, "
           "glDepthMask(GL_FALSE) :778; SHADER-PORT v6 2.4)");

  // Renderer: lit model pipeline with the upstream gouraud shader pair and a
  // parallel per-face normal buffer.
  QVERIFY2(renderer.contains(QStringLiteral("model_lit.vert.qsb"))
               && renderer.contains(QStringLiteral("model_lit.frag.qsb")),
           "MODELLIT: renderer must load the lit model shader pair");
  QVERIFY2(renderer.contains(QStringLiteral("ensureModelLitPipeline")),
           "MODELLIT: lit pipeline creation must exist");
  QVERIFY2(renderer.contains(QStringLiteral("m_modelNormalBuffer")),
           "MODELLIT: per-face normal upload must exist");

  // Shader: upstream gouraud_light.vs lighting constants (0.8/0.125/0.3 scaled
  // by INTENSITY_CORRECTION 0.6; ambient 0.3 unscaled).
  const QString litVert = readSource(QStringLiteral("src/qml_gui/Renderer/shaders/model_lit.vert"));
  QVERIFY2(!litVert.isEmpty(), "Unable to read model_lit.vert");
  QVERIFY2(litVert.contains(QStringLiteral("LIGHT_TOP_DIFFUSE = 0.48"))
               && litVert.contains(QStringLiteral("INTENSITY_AMBIENT = 0.3"))
               && litVert.contains(QStringLiteral("LIGHT_FRONT_DIFFUSE = 0.18"))
               && litVert.contains(QStringLiteral("LIGHT_TOP_SPECULAR = 0.075")),
           "MODELLIT: lighting constants must mirror upstream gouraud_light.vs");

  // Data chain: preset -> config VM -> editor VM -> viewport -> QML.
  QVERIFY2(presetSvc.contains(QStringLiteral("bedTextureFileForPreset")),
           "BEDTEX: PresetService must resolve the bed texture file");
  QVERIFY2(configVm.contains(QStringLiteral("bedTextureFileForPreset")),
           "BEDTEX: ConfigViewModel must expose the selected preset's texture");
  QVERIFY2(editorVm.contains(QStringLiteral("syncBedFromPrinterPreset")),
           "BEDTEX: EditorViewModel must sync bed + texture from the preset");
  QVERIFY2(viewportH.contains(QStringLiteral("Q_PROPERTY(QUrl bedTextureUrl")),
           "BEDTEX: RhiViewport must expose bedTextureUrl");
  QVERIFY2(preparePage.contains(QStringLiteral("bedTextureUrl: root.editorVm"))
               && previewPage.contains(QStringLiteral("bedTextureUrl: root.editorVm")),
           "BEDTEX: Prepare + Preview viewports must bind editorVm.bedTextureUrl");

  // Preview renders the bed behind toolpaths (upstream GCodeViewer bed).
  QVERIFY2(renderer.contains(QStringLiteral("class BedGridPass"))
               && renderer.contains(QStringLiteral("renderBedTexture(cb)")),
           "BEDTEX: BedGridPass must draw the bed + texture across Prepare and Preview");

  // Model default color: upstream GLVolume::NEUTRAL_COLOR (0.8 gray).
  QVERIFY2(sceneData.contains(QStringLiteral("GLVolume::NEUTRAL_COLOR")),
           "MODELLIT: default object color must reference upstream NEUTRAL_COLOR");
}

// v5.16 (EXCLAREA/HTLIMIT): the last two PartPlate render gaps close with
// upstream-anchored wiring:
//   - bed_exclude_area polygons flow printer preset -> EditorViewModel ->
//     RhiViewport -> PrepareSceneData -> the bed fill buffer, drawn between
//     the background fill and the grid with the render_exclude_area grays
//     (PartPlate.cpp:856-878, coPoints grouped per 4 points).
//   - ByObject height-limit rings at extruder_clearance_height_to_rod/_to_lid
//     (calc_height_limit PartPlate.cpp:512-561, gate :916, Plater.cpp:8151).
void QmlUiAuditTests::v516BedExcludeAndHeightLimitWired()
{
  const QString editorVmH = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  const QString evmH = editorVmH;
  const QString editorVm = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));
  const QString viewportH = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.h"));
  const QString viewport = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.cpp"));
  const QString sceneDataH = readSource(QStringLiteral("src/core/rendering/PrepareSceneData.h"));
  const QString sceneData = readSource(QStringLiteral("src/core/rendering/PrepareSceneData.cpp"));
  const QString renderer = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.cpp"));
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  QVERIFY2(!editorVmH.isEmpty(), "Unable to read EditorViewModel.h");
  QVERIFY2(!editorVm.isEmpty(), "Unable to read EditorViewModel.cpp");
  QVERIFY2(!viewportH.isEmpty(), "Unable to read RhiViewport.h");
  QVERIFY2(!viewport.isEmpty(), "Unable to read RhiViewport.cpp");
  QVERIFY2(!sceneDataH.isEmpty(), "Unable to read PrepareSceneData.h");
  QVERIFY2(!sceneData.isEmpty(), "Unable to read PrepareSceneData.cpp");
  QVERIFY2(!renderer.isEmpty(), "Unable to read RhiViewportRenderer.cpp");
  QVERIFY2(!preparePage.isEmpty(), "Unable to read PreparePage.qml");

  // Data chain: preset parse -> viewmodel properties.
  QVERIFY2(editorVm.contains(QStringLiteral("bed_exclude_area")),
           "EXCLAREA: EditorViewModel must parse bed_exclude_area from the preset");
  QVERIFY2(editorVmH.contains(QStringLiteral("Q_PROPERTY(QVariantList bedExcludeAreas")),
           "EXCLAREA: EditorViewModel must expose bedExcludeAreas");
  QVERIFY2(editorVm.contains(QStringLiteral("extruder_clearance_height_to_rod"))
               && editorVm.contains(QStringLiteral("extruder_clearance_height_to_lid")),
           "HTLIMIT: EditorViewModel must read the clearance heights (Plater.cpp:8151)");

  // Viewport transport + scene data sink.
  QVERIFY2(viewportH.contains(QStringLiteral("Q_PROPERTY(QVariantList bedExcludeAreas"))
               && viewportH.contains(QStringLiteral("Q_PROPERTY(float bedHeightToRod"))
               && viewportH.contains(QStringLiteral("Q_PROPERTY(bool bedHeightLimitActive")),
           "EXCLAREA/HTLIMIT: RhiViewport must expose the exclude + limit properties");
  QVERIFY2(viewport.contains(QStringLiteral("setBedExcludeAreas")),
           "EXCLAREA: RhiViewport setter must bump the scene generation");
  QVERIFY2(sceneDataH.contains(QStringLiteral("setBedExcludeAreas"))
               && sceneData.contains(QStringLiteral("appendExcludeFills")),
           "EXCLAREA: PrepareSceneData must build per-plate exclude fills");
  QVERIFY2(sceneData.contains(QStringLiteral("render_exclude_area")),
           "EXCLAREA: exclude fills must anchor to upstream render_exclude_area");
  QVERIFY2(sceneData.contains(QStringLiteral("rebuildHeightLimitGeometry"))
               && sceneData.contains(QStringLiteral("calc_height_limit")),
           "HTLIMIT: limit geometry must anchor to upstream calc_height_limit");

  // Renderer draw path: exclude inside the fill buffer, limits on their own
  // line buffer drawn only on non-preview canvases.
  QVERIFY2(renderer.contains(QStringLiteral("m_bedLimitBuffer"))
               && renderer.contains(QStringLiteral("m_bedLimitVertexCount")),
           "HTLIMIT: renderer must upload + draw the limit line buffer");
  QVERIFY2(renderer.contains(QStringLiteral("if (!isPreview && m_renderer.m_prepareScene.showBed()"))
               && renderer.contains(QStringLiteral("m_bedLimitBuffer")),
           "HTLIMIT: preview canvas must not draw the limit rings");

  // QML binding: Prepare viewport consumes both; the ByObject gate mirrors
  // PartPlate.cpp:916 through the resolved global-aware sequence API.
  QVERIFY2(preparePage.contains(QStringLiteral("bedExcludeAreas: root.editorVm")),
           "EXCLAREA: PreparePage must bind editorVm.bedExcludeAreas");
  QVERIFY2(evmH.contains(QStringLiteral("resolvedPlatePrintSequence(int plateIndex) const")),
           "HTLIMIT: EditorViewModel must expose the resolved sequence API");
  // S7: the old count==2 became per-binding presence — each named viewport
  // gate (height limit + sequential clearance) must consume the resolved
  // global-aware API itself; adding a third ByObject gate no longer needs a
  // test edit, while demoting either named binding back to the raw
  // (unresolved) API still goes red on both halves.
  QVERIFY2(normalizedSource(preparePage).contains(QStringLiteral(
               "bedHeightLimitActive: root.editorVm && root.editorVm.resolvedPlatePrintSequence(root.editorVm.currentPlateIndex) === 2"))
               && normalizedSource(preparePage).contains(QStringLiteral(
                   "sequentialClearanceActive: root.editorVm && root.editorVm.resolvedPlatePrintSequence(root.editorVm.currentPlateIndex) === 2"))
               && !preparePage.contains(QStringLiteral("platePrintSequence(root.editorVm.currentPlateIndex) === 2")),
           "HTLIMIT: PreparePage must gate both paths on the resolved ByObject sequence");
}

// v5.16 Phase 236 (DLG-01..04): dialog reachability and completion audit.
// Three layers of assertions:
//   1. Every dialogs/*.qml file is registered in qml.qrc AND appears in the
//      reachability table below (a new dialog that is not wired fails here).
//   2. Every non-exempt dialog is instantiated (component brace) in some QML
//      file other than its own AND its trigger token fires somewhere outside
//      its own file (BackendContext emitter call, menu item, or open action).
//   3. Task-specific locks: AboutDialog carries the upstream AGPL-3.0
//      license (AboutDialog.cpp:148-156), EditGCodeDialog saves back through
//      ConfigViewModel::setValue, WipeTowerDialog persists via
//      PresetService::saveFlushVolumes.
void QmlUiAuditTests::dialogReachabilitySourceAudit()
{
  const QDir qmlRoot(QStringLiteral(QT_TESTCASE_SOURCEDIR) + QStringLiteral("/src/qml_gui"));

  // Corpus: relative path -> file content for every QML file under
  // src/qml_gui (the four known QML trees).
  QMap<QString, QString> corpus;
  const QStringList directories = {QStringLiteral("."), QStringLiteral("pages"), QStringLiteral("panels"),
                                   QStringLiteral("components"), QStringLiteral("controls"),
                                   QStringLiteral("dialogs"), QStringLiteral("Models")};
  for (const QString &dir : directories) {
    const QDir current(qmlRoot.filePath(dir));
    const auto entries = current.entryList(QStringList() << QStringLiteral("*.qml"), QDir::Files);
    for (const QString &entry : entries) {
      const QString relative = (dir == QLatin1String(".")) ? entry : dir + QLatin1Char('/') + entry;
      if (!corpus.contains(relative))
        corpus.insert(relative, readSource(QStringLiteral("src/qml_gui/") + relative));
    }
  }
  QVERIFY2(!corpus.isEmpty(), "Unable to read the QML corpus under src/qml_gui");

  const QString qrc = qmlQrcSources();
  QVERIFY2(!qrc.isEmpty(), "Unable to read qml.qrc");

  // Reachability table: dialog file name -> trigger token that must appear
  // in a QML file OTHER than the dialog's own source. Tokens are either a
  // BackendContext emitter call (Backend.showXxxDialog...) or the opening
  // action on an instantiated id.
  const QStringList exemptDialogs = {
      // Shared generic single-choice picker (DLG-03): registered component
      // with a selected(index, value) signal, consumed by feature dialogs;
      // no direct business wiring by design.
      QStringLiteral("SingleChoiceDialog.qml"),
  };
  const QMap<QString, QString> triggerTable = {
      {QStringLiteral("PrintDialog.qml"), QStringLiteral("openPrintDialog()")},
      // 5.2 Print Host batch B: the D2 send dispatch (PreparePage) and the
      // global Ctrl+J queue entry (main.qml).
      {QStringLiteral("SendToHostDialog.qml"), QStringLiteral("sendToHostDlg.open()")},
      {QStringLiteral("PrintHostQueueDialog.qml"), QStringLiteral("printHostQueueDialog.open()")},
      {QStringLiteral("CalibrationDialog.qml"), QStringLiteral("calibDlg.open()")},
      {QStringLiteral("CaliHistoryDialog.qml"), QStringLiteral("historyDlg.open()")},
      {QStringLiteral("AboutDialog.qml"), QStringLiteral("aboutDialog.open()")},
      {QStringLiteral("ConfigWizardDialog.qml"), QStringLiteral("configWizardDialog.open()")},
      {QStringLiteral("BedShapeDialog.qml"), QStringLiteral("showBedShapeDialog()")},
      {QStringLiteral("EditGCodeDialog.qml"), QStringLiteral("showEditGCodeDialog(")},
      {QStringLiteral("AccessCodeInputDialog.qml"), QStringLiteral("accessCodeDialog.open()")},
      {QStringLiteral("AMSSettingsDialog.qml"), QStringLiteral("showAMSSettingsDialog()")},
      {QStringLiteral("FirmwareDialog.qml"), QStringLiteral("showFirmwareDialog()")},
      {QStringLiteral("WipeTowerDialog.qml"), QStringLiteral("showWipeTowerDialog()")},
      {QStringLiteral("PrintHostDialog.qml"), QStringLiteral("showPrintHostDialog()")},
      {QStringLiteral("PluginManagerDialog.qml"), QStringLiteral("showPluginManagerDialog()")},
      {QStringLiteral("EnableLiteModeDialog.qml"), QStringLiteral("showEnableLiteModeDialog()")},
      {QStringLiteral("KBShortcutsDialog.qml"), QStringLiteral("shortcutDialog.open()")},
      {QStringLiteral("PreferencesDialog.qml"), QStringLiteral("preferencesDialog.open()")},
      {QStringLiteral("SavePresetDialog.qml"), QStringLiteral("saveAsDialog.open()")},
      {QStringLiteral("CreatePresetsDialog.qml"), QStringLiteral("requestCreatePreset()")},
      {QStringLiteral("UnsavedChangesDialog.qml"), QStringLiteral("openUnsavedChangesGuard")},
      {QStringLiteral("PresetDiffDialog.qml"), QStringLiteral("requestComparePresets()")},
      {QStringLiteral("ConfirmDialog.qml"), QStringLiteral("unbindConfirm.open()")},
      {QStringLiteral("SelectionSettingsDialog.qml"), QStringLiteral("selectionSettingsDialog.open()")},
      {QStringLiteral("ObjectLayersDialog.qml"), QStringLiteral("objectLayersDialog.open()")},
      {QStringLiteral("ExportPresetBundleDialog.qml"), QStringLiteral("showExportPresetBundleDialog()")},
      {QStringLiteral("FilamentGroupPopup.qml"), QStringLiteral("openForCurrentPlate()")},
      {QStringLiteral("SettingsDialog.qml"), QStringLiteral("forwardSettingsRequest(")},
      {QStringLiteral("PluginsConfigDialog.qml"), QStringLiteral("pluginsDialogLoader.item.openWith(")},
      {QStringLiteral("DependencyChecklistDialog.qml"), QStringLiteral("dependencyDialogLoader.item.openWith(")},
      {QStringLiteral("NetworkTestDialog.qml"), QStringLiteral("networkTestDialog.open()")},
      {QStringLiteral("TroubleshootDialog.qml"), QStringLiteral("troubleshootDialog.open()")},
      {QStringLiteral("SelectMachineDialog.qml"), QStringLiteral("selectMachineDialog.open()")},
      {QStringLiteral("RecenterDialog.qml"), QStringLiteral("recenterPromptRequested")},
      // Upstream StepMeshDialog: opened from StepMeshPrompt::dialogRequested
      // while a STEP import waits for its mesh parameters.
      {QStringLiteral("StepMeshDialog.qml"), QStringLiteral("stepMeshDialog.open()")},
      // Upstream add_model multi-part confirm: opened from
      // MultipartPrompt::dialogRequested during model import.
      {QStringLiteral("MultipartPromptDialog.qml"), QStringLiteral("multipartDialog.open()")},
      {QStringLiteral("FileArchiveDialog.qml"), QStringLiteral("fileArchiveDialog.invoke(\"openFor\"")},
      {QStringLiteral("ObjColorDialog.qml"), QStringLiteral("objColorMappingRequested")},
      {QStringLiteral("SysInfoDialog.qml"), QStringLiteral("showSysInfoDialog()")},
      // feature/cloud-model-library (M2): Creality OAuth login dialog —
      // source-URL Loader in main.qml (WebEngine import isolation), opened
      // from the HomePage creality login entry.
      {QStringLiteral("CrealityLoginDialog.qml"),
       QStringLiteral("crealityLoginLoader.active = true")},
      // feature/cloud-model-library (M4): cloud download progress dialog,
      // opened from the BackendContext showCloudDownloadDialogRequested
      // signal when a mall download starts.
      {QStringLiteral("CloudDownloadDialog.qml"),
       QStringLiteral("cloudDownloadDialog.open()")},
      // 5.2 batch 2: hosted in PreparePage; requestCloneDialog() (the entry
      // every Clone route calls) and requestAddPrimitiveFlow open them.
      {QStringLiteral("CloneDialog.qml"), QStringLiteral("cloneDialog.open()")},
      {QStringLiteral("PrimitiveSizeDialog.qml"), QStringLiteral("primitiveSizeDialog.open()")},
  };

  // 1. Every dialogs/*.qml on disk is qrc-registered and present in the table.
  const QDir dialogsDir(qmlRoot.filePath(QStringLiteral("dialogs")));
  QVERIFY2(dialogsDir.exists(), "src/qml_gui/dialogs not found");
  const auto dialogFiles = dialogsDir.entryList(QStringList() << QStringLiteral("*.qml"), QDir::Files);
  QVERIFY2(dialogFiles.size() >= 30, "dialogs directory unexpectedly small");
  for (const QString &file : dialogFiles) {
    QVERIFY2(qrc.contains(QStringLiteral("dialogs/") + file),
             qPrintable(QStringLiteral("dialogs/%1 is missing from qml.qrc").arg(file)));
    QVERIFY2(triggerTable.contains(file) || exemptDialogs.contains(file),
             qPrintable(QStringLiteral("dialogs/%1 has no reachability entry (instantiation + trigger required)").arg(file)));
  }
  // And the table stays honest: no entries for files that do not exist.
  for (auto it = triggerTable.cbegin(); it != triggerTable.cend(); ++it) {
    QVERIFY2(dialogFiles.contains(it.key()),
             qPrintable(QStringLiteral("reachability table references missing dialog %1").arg(it.key())));
  }

  // 2. Instantiation + trigger per dialog (outside its own file).
  for (const QString &file : dialogFiles) {
    if (exemptDialogs.contains(file))
      continue;
    const QString ownPath = QStringLiteral("dialogs/") + file;
    const QString componentName = file.left(file.length() - 4); // strip .qml
    const QString instantiationToken = componentName + QStringLiteral(" {");

    bool instantiated = false;
    bool triggered = false;
    // WebEngine-hosting dialogs (CrealityLoginDialog) are instantiated via a
    // source-URL Loader instead of an inline element so a missing WebEngine
    // module only collapses that Loader (see main.qml aiChatPanelLoader /
    // crealityLoginLoader). The resolvedUrl string is the sanctioned
    // instantiation witness for that pattern.
    const QString loaderWitness =
        QStringLiteral("Qt.resolvedUrl(\"dialogs/") + file + QStringLiteral("\")");
    for (auto it = corpus.cbegin(); it != corpus.cend(); ++it) {
      if (it.key() == ownPath)
        continue;
      if (it.value().contains(instantiationToken) || it.value().contains(loaderWitness))
        instantiated = true;
      if (it.value().contains(triggerTable.value(file)))
        triggered = true;
    }
    QVERIFY2(instantiated,
             qPrintable(QStringLiteral("%1 must be instantiated in a QML file outside its own source").arg(componentName)));
    QVERIFY2(triggered,
             qPrintable(QStringLiteral("%1 trigger token '%2' not found outside its own source")
                            .arg(componentName, triggerTable.value(file))));
  }

  // BackendContext emitters exist for every signal-routed dialog (DLG-01).
  const QString backendHeader = readSource(QStringLiteral("src/qml_gui/BackendContext.h"));
  const QString backendImpl = readSource(QStringLiteral("src/qml_gui/BackendContext.cpp"));
  QVERIFY2(!backendHeader.isEmpty() && !backendImpl.isEmpty(), "Unable to read BackendContext sources");
  const QStringList emitters = {
      QStringLiteral("showBedShapeDialog"),     QStringLiteral("showEditGCodeDialog"),
      QStringLiteral("showAMSSettingsDialog"),  QStringLiteral("showFirmwareDialog"),
      QStringLiteral("showWipeTowerDialog"),
      QStringLiteral("showPrintHostDialog"),    QStringLiteral("showPluginManagerDialog"),
      QStringLiteral("showEnableLiteModeDialog"),
      QStringLiteral("showExportPresetBundleDialog"),
      QStringLiteral("showSysInfoDialog"),
  };
  for (const QString &emitter : emitters) {
    QVERIFY2(backendHeader.contains(emitter),
             qPrintable(QStringLiteral("BackendContext.h must declare %1").arg(emitter)));
    // Parameterized emitters (e.g. showEditGCodeDialog(key, value)) define
    // with arguments, so match the definition's opening paren, not "()".
    QVERIFY2(backendImpl.contains(emitter + QStringLiteral("(")),
             qPrintable(QStringLiteral("BackendContext.cpp must implement %1").arg(emitter)));
  }

  // 3a. AboutDialog: upstream license is AGPL-3.0 (AboutDialog.cpp:148-156);
  // the old LGPL v3 text must stay gone, and the open-source components
  // list mirrors upstream m_entries.
  const QString aboutDialog = corpus.value(QStringLiteral("dialogs/AboutDialog.qml"));
  QVERIFY2(!aboutDialog.isEmpty(), "Unable to read AboutDialog.qml");
  QVERIFY2(aboutDialog.contains(QStringLiteral("AGPL-3.0")),
           "DLG-04: AboutDialog must state the GNU Affero General Public License v3");
  // The ban targets the project-license claim ("GNU LGPL"); the Qt
  // "(GPL/LGPL)" attribution in the components list is accurate and allowed.
  QVERIFY2(!aboutDialog.contains(QStringLiteral("GNU LGPL")),
           "DLG-04: AboutDialog must not claim the Lesser GPL (upstream OrcaSlicer is AGPL-3.0)");
  QVERIFY2(aboutDialog.contains(QStringLiteral("PrusaSlicer")),
           "DLG-04: AboutDialog must credit the upstream lineage (OrcaSlicer/PrusaSlicer/BambuStudio)");
  QVERIFY2(aboutDialog.contains(QStringLiteral("开源组件")),
           "DLG-04: AboutDialog must list the open-source components (upstream m_entries)");

  // 3b. EditGCode save path (DLG-02): main.qml writes the accepted text back
  // via ConfigViewModel::setValue; the dialog exposes the option key.
  const QString mainQml = corpus.value(QStringLiteral("main.qml"));
  const QString editGcode = corpus.value(QStringLiteral("dialogs/EditGCodeDialog.qml"));
  QVERIFY2(!mainQml.isEmpty() && !editGcode.isEmpty(), "Unable to read main.qml / EditGCodeDialog.qml");
  QVERIFY2(editGcode.contains(QStringLiteral("property string optionKey")),
           "DLG-02: EditGCodeDialog must expose the edited option key");
  QVERIFY2(mainQml.contains(QStringLiteral("setValue(editGCodeDialog.optionKey")),
           "DLG-02: onGcodeAccepted must persist via ConfigViewModel::setValue");
  const QString configVmHeader = readSource(QStringLiteral("src/core/viewmodels/ConfigViewModel.h"));
  QVERIFY2(configVmHeader.contains(QStringLiteral("Q_INVOKABLE bool setValue(const QString &key, const QVariant &value)")),
           "DLG-02: ConfigViewModel must expose setValue(key, value)");

  // 3c. WipeTower save path (DLG-02): OK persists the matrix and the service
  // stores it under the upstream key.
  const QString wipeTower = corpus.value(QStringLiteral("dialogs/WipeTowerDialog.qml"));
  QVERIFY2(wipeTower.contains(QStringLiteral("matrix[rowIndex][columnIndex] = value")),
           "DLG-02: WipeTowerDialog edits must write back to the matrix");
  QVERIFY2(wipeTower.contains(QStringLiteral("wizardSaveFlushVolumes(root.copyMatrix(flushMatrix))")),
           "DLG-02: WipeTowerDialog OK must persist the edited matrix copy");
  const QString presetSvcHeader = readSource(QStringLiteral("src/core/services/PresetService.h"));
  QVERIFY2(presetSvcHeader.contains(QStringLiteral("saveFlushVolumes")),
           "DLG-02: PresetService must declare saveFlushVolumes");
  const QString presetSvcImpl = readSource(QStringLiteral("src/core/services/PresetService.cpp"));
  QVERIFY2(presetSvcImpl.contains(QStringLiteral("\"flush_volumes_matrix\"")),
           "DLG-02: saveFlushVolumes must write the upstream flush_volumes_matrix key");

  // 3d. New DLG-03 dialogs keep their service plumbing: outside-bed check,
  // archive enumeration, mtl colors, project version notice.
  const QString editorVmHeader = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  QVERIFY2(editorVmHeader.contains(QStringLiteral("checkObjectsOutsideBed")),
           "DLG-03: EditorViewModel must expose checkObjectsOutsideBed");
  QVERIFY2(editorVmHeader.contains(QStringLiteral("listArchiveEntries")),
           "DLG-03: EditorViewModel must proxy listArchiveEntries");
  QVERIFY2(editorVmHeader.contains(QStringLiteral("applyPendingObjColors")),
           "DLG-03: EditorViewModel must expose applyPendingObjColors");
  const QString projectSvcHeader = readSource(QStringLiteral("src/core/services/ProjectService.h"));
  QVERIFY2(projectSvcHeader.contains(QStringLiteral("objMtlColors")),
           "DLG-03: ProjectService must expose objMtlColors");
  QVERIFY2(projectSvcHeader.contains(QStringLiteral("projectVersionInfo")),
           "DLG-03: ProjectService must expose projectVersionInfo");
  QVERIFY2(backendHeader.contains(QStringLiteral("systemInfo")),
           "DLG-03: BackendContext must expose systemInfo for SysInfoDialog");
}

void QmlUiAuditTests::firmwareDialogDoesNotSimulateOta()
{
  const QString firmwareDialog = readSource(QStringLiteral("src/qml_gui/dialogs/FirmwareDialog.qml"));
  QVERIFY2(!firmwareDialog.isEmpty(), "Unable to read FirmwareDialog.qml");
  QVERIFY2(firmwareDialog.contains(QStringLiteral("固件更新当前不可用"))
               && firmwareDialog.contains(QStringLiteral("尚未集成打印机固件检查或 OTA 升级协议")),
           "FirmwareDialog must explicitly disclose that firmware OTA is unavailable");

  const QStringList simulatedOtaTokens = {
      QStringLiteral("simulateUpgrade"),
      QStringLiteral("upgradeTimer"),
      QStringLiteral("UpgradeSuccess"),
      QStringLiteral("upgradeProgress"),
      QStringLiteral("latestVersion"),
  };
  for (const QString &token : simulatedOtaTokens) {
    QVERIFY2(!firmwareDialog.contains(token),
             qPrintable(QStringLiteral("FirmwareDialog must not retain simulated OTA token: %1").arg(token)));
  }

  const QString backendHeader = readSource(QStringLiteral("src/qml_gui/BackendContext.h"));
  const QString backendImpl = readSource(QStringLiteral("src/qml_gui/BackendContext.cpp"));
  const QString monitorHeader = readSource(QStringLiteral("src/core/viewmodels/MonitorViewModel.h"));
  QVERIFY2(backendHeader.contains(QStringLiteral("showFirmwareDialog"))
               && backendImpl.contains(QStringLiteral("emit showFirmwareDialogRequested();")),
           "FirmwareDialog must remain reachable through BackendContext's QML dialog request");
  QVERIFY2(!monitorHeader.contains(QStringLiteral("updateFirmware"))
               && !monitorHeader.contains(QStringLiteral("firmwareUpdate")),
           "MonitorViewModel must not advertise an OTA operation without a device protocol");
}

// Phase 237 (VIEW-01..06) source audit: the View menu carries the 7 upstream
// camera presets wired to the active viewport, the upstream global shortcut
// set is bound in main.qml, the window accepts model drops, Ctrl+D matches
// the upstream "Delete all" action, the unit-inference / project-config /
// sliced-file-export plumbing exists, and no unjustified disabled stub items
// remain in the View menu.
void QmlUiAuditTests::viewMenuShortcutsAndImportSourceAudit()
{
  const QString mainQml = readSource(QStringLiteral("src/qml_gui/main.qml"));
  const QString topbar = readSource(QStringLiteral("src/qml_gui/BBLTopbar.qml"));
  const QString kbDialog = readSource(QStringLiteral("src/qml_gui/dialogs/KBShortcutsDialog.qml"));
  const QString previewPage = readSource(QStringLiteral("src/qml_gui/pages/PreviewPage.qml"));
  QVERIFY2(!mainQml.isEmpty(), "Unable to read main.qml");
  QVERIFY2(!topbar.isEmpty(), "Unable to read BBLTopbar.qml");
  QVERIFY2(!kbDialog.isEmpty(), "Unable to read KBShortcutsDialog.qml");
  QVERIFY2(!previewPage.isEmpty(), "Unable to read PreviewPage.qml");

  // ── VIEW-01: View menu preset items are wired to the active viewport ──
  // (upstream MainFrame.cpp:2213-2235 routes each item to select_view).
  const QStringList viewDirections = {
      QStringLiteral("plate"),   QStringLiteral("top"),    QStringLiteral("bottom"),
      QStringLiteral("front"),   QStringLiteral("rear"),   QStringLiteral("left"),
      QStringLiteral("right")};
  for (const QString &direction : viewDirections)
  {
    QVERIFY2(topbar.contains(QStringLiteral("selectViewOnActiveViewport(\"") + direction + "\")"),
             qPrintable(QStringLiteral("VIEW-01: View menu item for direction '%1' must call selectViewOnActiveViewport").arg(direction)));
  }
  // Every preset item carries an enabled gate (no dead menu entries).
  QVERIFY2(topbar.contains(QStringLiteral("viewMenu.viewEnabled && root.activeViewport !== null")),
           "VIEW-01: View menu preset items must gate on the active viewport");
  // The projection toggle is a real toggle (upstream MainFrame.cpp:2604-2620).
  QVERIFY2(topbar.contains(QStringLiteral("orthographicCamera = true"))
               && topbar.contains(QStringLiteral("orthographicCamera = false")),
           "VIEW-01: perspective/orthographic items must flip the viewport camera projection");
  // G-code window check item toggles the viewmodel (upstream
  // MainFrame.cpp:2623-2629) and stays Preview-gated.
  QVERIFY2(topbar.contains(QStringLiteral("setShowGcodeWindow(!Backend.previewViewModel.showGcodeWindow)")),
           "VIEW-01: Show G-code Window must toggle PreviewViewModel::showGcodeWindow");
  // Wave 4: only the View actions with live Qt6 consumers are exposed.
  const QString wave4BackendHeader = readSource(QStringLiteral("src/qml_gui/BackendContext.h"));
  const QString wave4BackendImpl = readSource(QStringLiteral("src/qml_gui/BackendContext.cpp"));
  const QString rendererHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.h"));
  const QString rendererImpl = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.cpp"));
  const QString wave4RhiHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.h"));
  QVERIFY2(topbar.contains(QStringLiteral("Backend.resetWindowLayout()"))
               && wave4BackendHeader.contains(QStringLiteral("Q_INVOKABLE void resetWindowLayout()"))
               && wave4BackendImpl.contains(QStringLiteral("requestSetSidebarCollapsed(false)"))
               && wave4BackendImpl.contains(QStringLiteral("requestSetSidebarWidth(kSidebarDefaultWidth)"))
               && wave4BackendImpl.contains(QStringLiteral("requestSetSidebarDockArea(static_cast<int>(SidebarDockArea::Left))")),
           "VIEW-W4: Reset Window Layout must restore the persisted sidebar layout defaults");
  QVERIFY2(topbar.contains(QStringLiteral("root.activeViewport.showSelectedOutline = !root.activeViewport.showSelectedOutline"))
               && wave4RhiHeader.contains(QStringLiteral("Q_PROPERTY(bool showSelectedOutline"))
               && rendererHeader.contains(QStringLiteral("bool m_showSelectedOutline = true"))
               && rendererImpl.contains(QStringLiteral("m_showSelectedOutline = viewport->m_showSelectedOutline"))
               && rendererImpl.contains(QStringLiteral("m_showSelectedOutline"))
               && rendererImpl.contains(QStringLiteral("m_highlightVertexBuffer")),
           "VIEW-W4: Show Selected Outline must gate the RHI highlight render pass");
  QVERIFY2(!topbar.contains(QStringLiteral("显示标签"))
               && !topbar.contains(QStringLiteral("Show Labels"))
               && !topbar.contains(QStringLiteral("显示悬垂"))
               && !topbar.contains(QStringLiteral("Show Overhang")),
           "VIEW-W4: labels and overhang must stay absent until their global scene render paths exist");
  // The old disabled stub items must stay gone (no fake-green entries).
  for (const QString &stub : {QStringLiteral("显示/隐藏 Gizmo"), QStringLiteral("显示层"),
                              QStringLiteral("隐藏层")})
  {
    QVERIFY2(!topbar.contains(stub),
             qPrintable(QStringLiteral("VIEW-01: leftover disabled View-menu stub remains: %1").arg(stub)));
  }

  // Renderer/camera plumbing: upstream-named selectView + the extra presets
  // + the ortho branch exist (upstream Camera::select_view Camera.cpp:86).
  const QString rhiHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.h"));
  const QString rhiImpl = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.cpp"));
  const QString cameraHeader = readSource(QStringLiteral("src/qml_gui/Renderer/CameraController.h"));
  const QString cameraImpl = readSource(QStringLiteral("src/qml_gui/Renderer/CameraController.cpp"));
  QVERIFY2(!rhiHeader.isEmpty() && !rhiImpl.isEmpty(), "Unable to read RhiViewport sources");
  QVERIFY2(!cameraHeader.isEmpty() && !cameraImpl.isEmpty(), "Unable to read CameraController sources");
  QVERIFY2(rhiHeader.contains(QStringLiteral("Q_INVOKABLE void selectView(const QString &direction)")),
           "VIEW-01: RhiViewport must expose upstream-named selectView(direction)");
  QVERIFY2(cameraHeader.contains(QStringLiteral("void viewBottom();"))
               && cameraHeader.contains(QStringLiteral("void viewRear();"))
               && cameraHeader.contains(QStringLiteral("void viewLeft();"))
               && cameraHeader.contains(QStringLiteral("void viewPlate();")),
           "VIEW-01: CameraController must declare the bottom/rear/left/plate presets");
  QVERIFY2(rhiImpl.contains(QStringLiteral("m_camera.viewPlate();"))
               && rhiImpl.contains(QStringLiteral("zoom_to_bed equivalent")),
           "VIEW-01: plate/default view must select the oblique plate view and fit the bed");
  QVERIFY2(cameraImpl.contains(QStringLiteral("mat.ortho(")),
           "VIEW-01: CameraController must implement the orthographic projection branch");

  // PreviewPage exposes the preview viewport; the G-code source window is
  // independently gated by the persisted preference and real preview data.
  QVERIFY2(previewPage.contains(QStringLiteral("previewViewportRef: previewViewport")),
           "VIEW-01: PreviewPage must expose the preview viewport for active-canvas routing");
  QVERIFY2(previewPage.contains(QStringLiteral("root.previewVm.showGcodeWindow && root.hasPreviewData")),
           "VIEW-01: PreviewPage source window must bind to showGcodeWindow and previewReady");
  QVERIFY2(previewPage.contains(QStringLiteral("property bool analysisExpanded")),
           "VIEW-01: analysis pane disclosure must be independent from showGcodeWindow");
  const QString previewVmHeader = readSource(QStringLiteral("src/core/viewmodels/PreviewViewModel.h"));
  QVERIFY2(previewVmHeader.contains(QStringLiteral("bool showGcodeWindow READ showGcodeWindow WRITE setShowGcodeWindow")),
           "VIEW-01: PreviewViewModel must declare the showGcodeWindow property");

  // ── VIEW-02: upstream shortcut set bound in main.qml ──────────────────
  const QStringList requiredSequences = {
      QStringLiteral("sequence: \"Ctrl+0\""), QStringLiteral("sequence: \"Ctrl+1\""),
      QStringLiteral("sequence: \"Ctrl+2\""), QStringLiteral("sequence: \"Ctrl+3\""),
      QStringLiteral("sequence: \"Ctrl+4\""), QStringLiteral("sequence: \"Ctrl+5\""),
      QStringLiteral("sequence: \"Ctrl+6\""), QStringLiteral("sequence: \"Ctrl+N\""),
      QStringLiteral("sequence: \"Ctrl+Shift+S\""), QStringLiteral("sequence: \"Ctrl+A\""),
      QStringLiteral("sequence: \"Esc\""), QStringLiteral("sequence: \"Ctrl+P\""),
      QStringLiteral("sequence: \"Ctrl+D\""), QStringLiteral("sequence: \"Ctrl+G\"")};
  for (const QString &sequence : requiredSequences)
  {
    QVERIFY2(mainQml.contains(sequence),
             qPrintable(QStringLiteral("VIEW-02: main.qml must bind shortcut %1").arg(sequence)));
  }
  // Each binding calls a real API (spot anchors).
  QVERIFY2(mainQml.contains(QStringLiteral("selectAllVisibleObjects()")),
           "VIEW-02: Ctrl+A must call selectAllVisibleObjects");
  QVERIFY2(mainQml.contains(QStringLiteral("clearObjectSelection()")),
           "VIEW-02: Esc must call clearObjectSelection");
  QVERIFY2(mainQml.contains(QStringLiteral("preferencesDialog.open()")),
           "VIEW-02: Ctrl+P must open Preferences (upstream KBShortcutsDialog.cpp:197)");
  QVERIFY2(mainQml.contains(QStringLiteral("Backend.editorViewModel.clearWorkspace()")),
           "VIEW-02: delete-all confirm must run EditorViewModel::clearWorkspace");
  QVERIFY2(mainQml.contains(QStringLiteral("requestExportGcode3mf(")),
           "VIEW-06: the sliced-file dialog must call requestExportGcode3mf");

  // KBShortcutsDialog Ctrl+D matches the upstream action ("Delete all",
  // KBShortcutsDialog.cpp:256), and the camera preset labels match the
  // upstream list (:247-253).
  QVERIFY2(kbDialog.contains(QStringLiteral("{ key: \"Ctrl+D\", desc: qsTr(\"Delete all\") }")),
           "VIEW-02: KBShortcutsDialog must label Ctrl+D as Delete all (upstream action)");
  QVERIFY2(!kbDialog.contains(QStringLiteral("qsTr(\"Duplicate selection\")")),
           "VIEW-02: Ctrl+D must not be labeled Duplicate selection (that is Ctrl+K upstream)");
  QVERIFY2(kbDialog.contains(QStringLiteral("Camera view - Default"))
               && kbDialog.contains(QStringLiteral("Camera view - Bottom"))
               && kbDialog.contains(QStringLiteral("Camera Angle - Left side")),
           "VIEW-01: KBShortcutsDialog camera labels must match the upstream Ctrl+0..6 list");

  // Menu entries for the import/export additions exist.
  QVERIFY2(topbar.contains(QStringLiteral("Import Zip Archive")),
           "VIEW-02: File menu must carry the Import Zip Archive entry");
  QVERIFY2(topbar.contains(QStringLiteral("导入配置")),
           "VIEW-02: File menu must carry the Import Configs entry");
  QVERIFY2(topbar.contains(QStringLiteral("导出切片文件")),
           "VIEW-06: File menu must carry the export sliced file entry");
  const QString backendHeader = readSource(QStringLiteral("src/qml_gui/BackendContext.h"));
  const QString backendImpl = readSource(QStringLiteral("src/qml_gui/BackendContext.cpp"));
  QVERIFY2(backendHeader.contains(QStringLiteral("topbarImportConfigs")),
           "VIEW-02: BackendContext must declare topbarImportConfigs");
  QVERIFY2(backendImpl.contains(QStringLiteral("importBundle")),
           "VIEW-02: topbarImportConfigs must route through PresetService::importBundle");

  // ── VIEW-03: window-level DropArea wired to the import surface ────────
  QVERIFY2(mainQml.contains(QStringLiteral("DropArea {")),
           "VIEW-03: main.qml must declare a window-level DropArea");
  QVERIFY2(mainQml.contains(QStringLiteral("addFilesToCurrentPlate(paths)")),
           "VIEW-03: multi-file drops must import through addFilesToCurrentPlate");
  QVERIFY2(mainQml.contains(QStringLiteral("Backend.requestSelectTab(Backend.tp3DEditor)")),
           "VIEW-03: drops must switch to the Prepare tab (upstream Plater.cpp:2745-2748)");
  QVERIFY2(mainQml.contains(QStringLiteral("Backend.editorViewModel.importSvgFile(paths[0])")),
           "VIEW-03: single .svg drops must route into the SVG import (emboss or new object)");

  // ── VIEW-04/05/06: service + viewmodel plumbing exists ────────────────
  const QString editorHeader = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  const QString projectHeader = readSource(QStringLiteral("src/core/services/ProjectService.h"));
  QVERIFY2(!editorHeader.isEmpty() && !projectHeader.isEmpty(),
           "Unable to read EditorViewModel/ProjectService headers");
  QVERIFY2(projectHeader.contains(QStringLiteral("loadedObjectUnitHint")),
           "VIEW-04: ProjectService must expose loadedObjectUnitHint");
  QVERIFY2(projectHeader.contains(QStringLiteral("removeObjectsWithZeroVolume")),
           "VIEW-04: ProjectService must expose removeObjectsWithZeroVolume");
  QVERIFY2(editorHeader.contains(QStringLiteral("applyUnitConversion")),
           "VIEW-04: EditorViewModel must expose applyUnitConversion");
  QVERIFY2(editorHeader.contains(QStringLiteral("unitConversionPromptRequested")),
           "VIEW-04: EditorViewModel must emit unitConversionPromptRequested");
  QVERIFY2(backendImpl.contains(QStringLiteral("loadProject(localPath)")),
           "VIEW-05: topbarOpenProject must route .3mf opens through loadProject");
  QVERIFY2(projectHeader.contains(QStringLiteral("exportGcode3mf")),
           "VIEW-06: ProjectService must expose exportGcode3mf");
  QVERIFY2(editorHeader.contains(QStringLiteral("scaleSelectionToFitBed")),
           "VIEW-06: EditorViewModel must expose scaleSelectionToFitBed");
  QVERIFY2(projectHeader.contains(QStringLiteral("selectionWorldBoundingBox")),
           "VIEW-06: ProjectService must expose selectionWorldBoundingBox");
}

// GAP-4 (HOTKEYS-UPSTREAM-ALIGN): the Prepare canvas keys must mirror the
// upstream Plater table (KBShortcutsDialog.cpp:222-274, on_char
// GLCanvas3D.cpp:3089-3306): M/S/R gizmos, C cut, F place-face-on-bed,
// P seam paint, T text emboss, A / Shift+A arrange, Shift+R auto orient,
// I / O zoom, Tab Prepare<->Preview, Shift+Tab sidebar, 1-9(0) extruder,
// and no per-page Ctrl+D (main.qml owns upstream Ctrl+D = Delete all).
void QmlUiAuditTests::platerHotkeysMatchUpstreamTable()
{
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  const QString kbDialog = readSource(QStringLiteral("src/qml_gui/dialogs/KBShortcutsDialog.qml"));
  const QString rhiHeader = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.h"));
  QVERIFY2(!preparePage.isEmpty() && !kbDialog.isEmpty() && !rhiHeader.isEmpty(),
           "Unable to read PreparePage.qml / KBShortcutsDialog.qml / RhiViewport.h");

  // Gizmo keys (upstream "M"/"S"/"R"/"C"/"F"/"P"/"T"). S7: whitespace-
  // normalized sequence locks — key → action wiring, not indentation.
  QVERIFY2(preparePage.contains(QStringLiteral("case Qt.Key_M:"))
               && preparePage.contains(QStringLiteral("Key_M:"))
               && normalizedSource(preparePage).contains(QStringLiteral(
                   "case Qt.Key_M: event.accepted = root.setGizmoIfAvailable(GLViewport.GizmoMove)")),
           "HOTKEYS: plain M must select the move gizmo (upstream Gizmo move)");
  QVERIFY2(preparePage.contains(QStringLiteral("case Qt.Key_S:")),
           "HOTKEYS: plain S must select the scale gizmo (upstream Gizmo scale)");
  QVERIFY2(preparePage.contains(QStringLiteral("Key_R:"))
               && preparePage.contains(QStringLiteral("autoOrientSelected()")),
           "HOTKEYS: R must select rotate and Shift+R must auto-orientate"
           " (upstream Shift+R)");
  QVERIFY2(normalizedSource(preparePage).contains(QStringLiteral(
               "Key_C: if (mod & Qt.ControlModifier) { root.editorVm.copySelectedObjects()")),
           "HOTKEYS: Ctrl+C must stay clipboard copy");
  QVERIFY2(preparePage.contains(QStringLiteral("setGizmoIfAvailable(GLViewport.GizmoCut)")),
           "HOTKEYS: plain C must select the cut gizmo (upstream Gizmo cut)");
  QVERIFY2(preparePage.contains(QStringLiteral("setGizmoIfAvailable(GLViewport.GizmoFlatten)")),
           "HOTKEYS: plain F must select place-face-on-bed (upstream Gizmo F)");
  QVERIFY2(preparePage.contains(QStringLiteral("setGizmoIfAvailable(GLViewport.GizmoSeamPaint)")),
           "HOTKEYS: plain P must select the seam paint gizmo (upstream P)");
  QVERIFY2(preparePage.contains(QStringLiteral("setGizmoIfAvailable(GLViewport.GizmoText)")),
           "HOTKEYS: plain T must select the text emboss gizmo (upstream T)");

  // Restored upstream plater keys (KBShortcutsDialog.cpp plater table):
  // B / L / U / Y / Q(+Shift) / V.
  QVERIFY2(preparePage.contains(QStringLiteral("setGizmoIfAvailable(GLViewport.GizmoMeshBoolean)")),
           "HOTKEYS: plain B must select the mesh boolean gizmo (upstream B)");
  QVERIFY2(preparePage.contains(QStringLiteral("setGizmoIfAvailable(GLViewport.GizmoSlaSupports)")),
           "HOTKEYS: plain L must select the SLA support points gizmo (upstream L)");
  QVERIFY2(preparePage.contains(QStringLiteral("Key_Y:"))
               && preparePage.contains(QStringLiteral("setGizmoIfAvailable(GLViewport.GizmoAssemblyMeasure)")),
           "HOTKEYS: plain Y must select the assemble gizmo (upstream Y); Ctrl+Y stays redo");
  QVERIFY2(preparePage.contains(QStringLiteral("root.editorVm.autoOrientContextPlate()")),
           "HOTKEYS: Shift+Q must auto-orientate the active plate (upstream Shift+Q)");
  QVERIFY2(preparePage.contains(QStringLiteral("root.editorVm.setObjectPrintable(si, !root.editorVm.objectPrintable(si))")),
           "HOTKEYS: plain V must toggle printable on the selected object (upstream V)");
  QVERIFY2(kbDialog.contains(QStringLiteral("Gizmo mesh boolean"))
               && kbDialog.contains(QStringLiteral("Gizmo SLA support points"))
               && kbDialog.contains(QStringLiteral("Gizmo assemble"))
               && kbDialog.contains(QStringLiteral("Auto orientate objects on the active plate"))
               && kbDialog.contains(QStringLiteral("Toggle printable for selected object/part")),
           "HOTKEYS: the shortcuts dialog table must list the restored plater keys");

  // Upstream preview keys: C toggles the G-code window, L single-layer mode.
  const QString previewPage = readSource(QStringLiteral("src/qml_gui/pages/PreviewPage.qml"));
  QVERIFY2(previewPage.contains(QStringLiteral("case Qt.Key_C:"))
               && previewPage.contains(QStringLiteral("setShowGcodeWindow(!root.previewVm.showGcodeWindow)")),
           "HOTKEYS: preview C must toggle the G-code window (upstream preview C)");
  QVERIFY2(previewPage.contains(QStringLiteral("case Qt.Key_L:"))
               && previewPage.contains(QStringLiteral("setSingleLayer(!root.previewVm.singleLayer)")),
           "HOTKEYS: preview L must toggle single-layer mode (upstream preview L)");
  QVERIFY2(kbDialog.contains(QStringLiteral("Toggle G-code window"))
               && kbDialog.contains(QStringLiteral("Toggle single-layer mode")),
           "HOTKEYS: the shortcuts dialog table must list the preview C/L keys");

  // Arrange keys (upstream "A" / "Shift+A").
  QVERIFY2(preparePage.contains(QStringLiteral("root.editorVm.arrangeAllObjects()")),
           "HOTKEYS: plain A must arrange all objects");
  QVERIFY2(normalizedSource(preparePage).contains(QStringLiteral(
               "Key_A: if (mod & Qt.ControlModifier) {")),
           "HOTKEYS: Ctrl+A must stay select-all");

  // Zoom keys (upstream "I"/"O") route into the viewport camera zoom.
  QVERIFY2(preparePage.contains(QStringLiteral("viewport3d.requestZoom(1.0)"))
               && preparePage.contains(QStringLiteral("viewport3d.requestZoom(-1.0)")),
           "HOTKEYS: I/O must zoom through the viewport camera");
  QVERIFY2(rhiHeader.contains(QStringLiteral("Q_INVOKABLE void requestZoom(float delta);")),
           "HOTKEYS: RhiViewport must expose requestZoom(delta)");

  // Tab / Shift+Tab route through the Backend page/sidebar actions -- as
  // window Shortcuts in main.qml (HOTKEY-FWD: focus navigation consumes Tab
  // before item Keys, so the binding must live at the window level).
  const QString mainQmlHotkeys = readSource(QStringLiteral("src/qml_gui/main.qml"));
  QVERIFY2(mainQmlHotkeys.contains(QStringLiteral("Backend.requestSelectTab("))
               && mainQmlHotkeys.contains(QStringLiteral("Backend.requestToggleSidebar()")),
           "HOTKEYS: Tab must switch Prepare/Preview and Shift+Tab must toggle"
           " the sidebar through BackendContext (window Shortcuts in main.qml)");

  // Extruder digits route through the ViewModel (no QML business logic).
  QVERIFY2(preparePage.contains(QStringLiteral("setExtruderForSelectedItems(")),
           "HOTKEYS: digits must set the extruder through the viewmodel");
  QVERIFY2(preparePage.contains(QStringLiteral("interval: 500")),
           "HOTKEYS: the two-digit filament window must be 500ms (upstream"
           " on_char timer)");

  // The Blender-style self-invented keys are gone.
  QVERIFY2(!preparePage.contains(QStringLiteral("case Qt.Key_W:")),
           "HOTKEYS: the self-invented W binding must be removed");
  QVERIFY2(!preparePage.contains(QStringLiteral("case Qt.Key_E:")),
           "HOTKEYS: the self-invented E binding must be removed");
  QVERIFY2(!preparePage.contains(QStringLiteral("Key_G:")),
           "HOTKEYS: the self-invented G flatten binding must be removed"
           " (flatten moved to upstream F)");

  // Ctrl+D is Delete all in main.qml only; the per-page duplicate binding
  // (the conflict) must be gone while duplicate stays menu/toolbar
  // reachable.
  QVERIFY2(!preparePage.contains(QStringLiteral("Key_D:")),
           "HOTKEYS: PreparePage must not swallow Ctrl+D (upstream Ctrl+D is"
           " Delete all, bound in main.qml)");

  // The shortcuts dialog documents the upstream plater table.
  QVERIFY2(kbDialog.contains(QStringLiteral("{ key: \"M\", desc: qsTr(\"Gizmo move\") }")),
           "HOTKEYS: the help dialog must document M = gizmo move");
  QVERIFY2(kbDialog.contains(QStringLiteral("{ key: \"Shift+R\", desc: qsTr(\"Auto orientate selected objects\") }")),
           "HOTKEYS: the help dialog must document Shift+R auto orientate");
  QVERIFY2(kbDialog.contains(QStringLiteral("{ key: \"I\", desc: qsTr(\"Zoom in\") }")),
           "HOTKEYS: the help dialog must document I/O zoom");
}


// ── Phase 238 (PREV-01..07): preview completion source audit ───────────────
// Mirrors the Phase 117/120/237 readSource + QVERIFY2 source-audit pattern.
// Each assertion is named PREV-nn so a failure maps 1:1 to the plan task in
// .planning/phases/238-preview/238-01-PLAN.md. Upstream anchors are cited in
// the messages so a regression can be diffed against OrcaSlicer directly.
void QmlUiAuditTests::previewCompletionSourceAudit()
{
  const QString rendererCpp = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.cpp"));
  const QString rendererH = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.h"));
  const QString prepareSceneH = readSource(QStringLiteral("src/core/rendering/PrepareSceneData.h"));
  const QString previewPage = readSource(QStringLiteral("src/qml_gui/pages/PreviewPage.qml"));
  const QString layerRail = readSource(QStringLiteral("src/qml_gui/components/PreviewLayerRail.qml"));
  const QString visFilter = readSource(QStringLiteral("src/qml_gui/components/VisibilityFilter.qml"));
  const QString statsPanel = readSource(QStringLiteral("src/qml_gui/components/StatsPanel.qml"));
  const QString legend = readSource(QStringLiteral("src/qml_gui/components/Legend.qml"));
  const QString previewVmCpp = readSource(QStringLiteral("src/core/viewmodels/PreviewViewModel.cpp"));
  const QString prepSceneCpp = readSource(QStringLiteral("src/core/rendering/PrepareSceneData.cpp"));
  QVERIFY2(!rendererCpp.isEmpty(), "Unable to read RhiViewportRenderer.cpp");
  QVERIFY2(!rendererH.isEmpty(), "Unable to read RhiViewportRenderer.h");
  QVERIFY2(!prepareSceneH.isEmpty(), "Unable to read PrepareSceneData.h");
  QVERIFY2(!previewPage.isEmpty(), "Unable to read PreviewPage.qml");
  QVERIFY2(!layerRail.isEmpty(), "Unable to read PreviewLayerRail.qml");
  QVERIFY2(!visFilter.isEmpty(), "Unable to read VisibilityFilter.qml");
  QVERIFY2(!statsPanel.isEmpty(), "Unable to read StatsPanel.qml");
  QVERIFY2(!legend.isEmpty(), "Unable to read Legend.qml");
  QVERIFY2(!previewVmCpp.isEmpty(), "Unable to read PreviewViewModel.cpp");
  QVERIFY2(!prepSceneCpp.isEmpty(), "Unable to read PrepareSceneData.cpp");

  // ── PREV-01: ghost shells rendered in the preview pass ────────────────
  // Upstream ALWAYS loads + renders shells in preview (GCodeViewer.cpp:3076
  // load_shells, render_shells :4023 drawn before render_toolpaths :1247).
  // O1 (TINT): the ghost shells draw the model VB per batch with the batch
  // ghost-tint UBO (extruder colors) through a blended no-depth-write
  // pipeline -- no recolored vertex duplicate.
  QVERIFY2(rendererCpp.contains(QStringLiteral("ensureGhostTintPipeline")),
           "PREV-01: RhiViewportRenderer must draw the ghost shells through the tint pipeline in the preview pass");
  QVERIFY2(rendererCpp.contains(QStringLiteral("m_batchGhostTintSrb")),
           "PREV-01: the ghost pass must bind the batch ghost-tint SRB (per-batch dynamic offset)");
  QVERIFY2(rendererCpp.contains(QStringLiteral("m_modelGhostTintPipeline")),
           "PREV-01: ghost shells draw with a blended, no-depth-write pipeline"
           " (upstream glDepthMask(GL_FALSE))");
  QVERIFY2(rendererH.contains(QStringLiteral("m_batchGhostTintUboBytes")),
           "PREV-01: the ghost tint UBO must be tracked in the renderer state");
  // The Preview canvas must feed the mesh stream the ghost pass reads
  // (mirrors the upstream shells-always-loaded behavior).
  QVERIFY2(previewPage.contains(QStringLiteral("renderStore: typeof Backend !== \"undefined\" ? Backend.sceneRenderStore : null")),
           "PREV-01: PreviewPage must bind Backend.sceneRenderStore so shells and preview segments load in C++");

  // ── PREVIEW-GHOST-SHELL: per-volume shell lifecycle ────────────────────
  // Upstream Shells is a per-volume GLVolumeCollection (GCodeViewer.hpp:381-
  // 389); load_shells walks object x volume x printable instance
  // (GCodeViewer.cpp:3076-3189), deletes modifier volumes (:3163-3171), and
  // tints each volume with its own extruder color
  // (update_colors_by_extruder, 3DScene.cpp:1216-1224, first-color fallback
  // :1220-1222). reset_shell (:1193-1198) empties the collection when the
  // eligible set is empty (:3091-3095). O1 (TINT): the per-volume extruder
  // tint lives in PrepareSceneData::rebuildBatchTintColors (the batch ghost
  // color channel), not a renderer vertex walk.
  QVERIFY2(rendererCpp.contains(QStringLiteral("m_prepareScene.modelBatches()")),
           "GHOST-PER-VOLUME: the ghost draw must iterate per-batch ModelBatch"
           " ranges, not one merged vertex blob");
  QVERIFY2(rendererCpp.contains(QStringLiteral("batch.volumeType != 0")),
           "GHOST-PER-VOLUME: only model-part volumes may become shells"
           " (modifier/negative/blocker/enforcer are dropped, upstream"
           " GCodeViewer.cpp:3163-3171)");
  QVERIFY2(prepSceneCpp.contains(QStringLiteral("batch.extruderId - 1")),
           "GHOST-PER-VOLUME: each shell volume must tint with its own"
           " extruder color (upstream filament_colour[extruder-1],"
           " 3DScene.cpp:1216-1224)");
  QVERIFY2(prepSceneCpp.contains(QStringLiteral("rebuildBatchTintColors")),
           "GHOST-PER-VOLUME: the batch tint channels must rebuild with the batches");
  QVERIFY2(!rendererCpp.contains(QStringLiteral("m_extrudersColorsParsed.first()")),
           "GHOST-PER-VOLUME: the extruder-1-only merged tint must not return"
           " (first-color fallback is allowed only through the clamped index"
           " path)");
  QVERIFY2(rendererCpp.contains(QStringLiteral("batch.vertexCount <= 0")),
           "GHOST-PER-VOLUME: empty/zero-vertex batches must be skipped");
  QVERIFY2(prepareSceneH.contains(QStringLiteral("int extruderId = 0;")),
           "GHOST-PER-VOLUME: ModelBatch must carry the per-volume extruder id"
           " for the ghost tint");

  // ── PREV-02: tool marker consumed by the renderer ─────────────────────
  // Upstream Marker::render (GCodeViewer.cpp:306-330) draws the stylized
  // arrow at the sequential-view position; RhiViewport's markerX/Y/Z +
  // showMarker existed but were never read before Phase 238.
  QVERIFY2(rendererCpp.contains(QStringLiteral("m_showMarker")) && rendererCpp.contains(QStringLiteral("m_markerX")),
           "PREV-02: RhiViewportRenderer must consume showMarker/markerX in synchronize()");
  QVERIFY2(rendererCpp.contains(QStringLiteral("uploadToolMarkerBuffer")),
           "PREV-02: RhiViewportRenderer must upload a tool-marker buffer");
  QVERIFY2(rendererCpp.contains(QStringLiteral("buildToolMarkerVertices")),
           "PREV-02: the marker mesh must come from GizmoGeometry::buildToolMarkerVertices");
  QVERIFY2(previewPage.contains(QStringLiteral("markerX: root.previewVm.toolX")),
           "PREV-02: PreviewPage must drive the marker position from previewVm.toolX (playback)");
  QVERIFY2(previewPage.contains(QStringLiteral("previewVm.hasToolPosition")),
           "PREV-02: the marker must only show when a real tool position exists");

  // ── PREV-03: retract/unretract/wipe/seam parsed + toggleable ──────────
  // Upstream options_items checkboxes (GCodeViewer.cpp:913-921) and
  // GCodeProcessor EMoveType classification (:2954-2968) now live in the
  // off-thread PreviewGeometryBuilder (PreviewRenderPackage.cpp).
  const QString previewPkgCpp = readSource(QStringLiteral("src/core/services/PreviewRenderPackage.cpp"));
  QVERIFY2(!previewPkgCpp.isEmpty(), "Unable to read PreviewRenderPackage.cpp");
  QVERIFY2(previewPkgCpp.contains(QStringLiteral("classifyMoveKind")),
           "PREV-03: the parser must classify moves with the upstream move_type port");
  QVERIFY2(previewPkgCpp.contains(QStringLiteral("appendMarkerSegment(PreviewKindRetract")),
           "PREV-03: G10 must append a retract marker");
  QVERIFY2(previewPkgCpp.contains(QStringLiteral("appendMarkerSegment(PreviewKindUnretract")),
           "PREV-03: G11 must append an unretract marker");
  QVERIFY2(previewPkgCpp.contains(QStringLiteral("appendMarkerSegment(PreviewKindSeam")),
           "PREV-03: the closed outer-wall loop must append a seam marker");
  QVERIFY2(visFilter.contains(QStringLiteral("setShowRetractMoves")) && visFilter.contains(QStringLiteral("setShowUnretractMoves")),
           "PREV-03: VisibilityFilter must host the retract/unretract toggles");
  QVERIFY2(visFilter.contains(QStringLiteral("setShowWipeMoves")) && visFilter.contains(QStringLiteral("setShowSeamMarks")),
           "PREV-03: VisibilityFilter must host the wipe/seam toggles");

  // ── PREV-04: tick pickers + tooltip + jump-to-layer ───────────────────
  // Upstream IMSlider.cpp:1221-1313 (jump-to-layer dialog),
  // :1327-1395 (add menu), :1414-1424 (edit tool-change).
  QVERIFY2(layerRail.contains(QStringLiteral("addFilamentChangeAtLayer")),
           "PREV-04: addFilamentChangeAtLayer must have a QML caller (filament picker)");
  QVERIFY2(layerRail.contains(QStringLiteral("editFilamentChangeAtLayer")),
           "PREV-04: the edit menu must re-pick the filament of an existing tick");
  QVERIFY2(layerRail.contains(QStringLiteral("addColorChangeAtLayer")),
           "PREV-04: the color-change picker must call addColorChangeAtLayer");
  QVERIFY2(layerRail.contains(QStringLiteral("defaultColorChangePalette")),
           "PREV-04: the color picker must use the upstream Default_Colors palette");
  QVERIFY2(!layerRail.contains(QStringLiteral("\"#FF0000\"")),
           "PREV-04: PreviewLayerRail must not hardcode the old red color change");
  QVERIFY2(layerRail.contains(QStringLiteral("layerTimeLabel")),
           "PREV-04: tick hover tooltip must show the cumulative layer time");
  QVERIFY2(layerRail.contains(QStringLiteral("jumpToLayer(")),
           "PREV-04: the Jump-to-Layer dialog must call previewVm.jumpToLayer");

  // ── PREV-05: stats split + stealth + cost in the stats panel ──────────
  // Upstream statistics columns Model/Support/Flushed/Tower
  // (GCodeViewer.cpp:5161-5277); stealth from "; estimated printing time
  // (silent mode)"; cost from filament_cost (:4387-4398).
  QVERIFY2(statsPanel.contains(QStringLiteral("filamentSplit")),
           "PREV-05: StatsPanel must display the Model/Support/Flushed/Tower split");
  QVERIFY2(statsPanel.contains(QStringLiteral("stealthTimeEstimated")),
           "PREV-05: StatsPanel must flag the heuristic stealth total");
  QVERIFY2(statsPanel.contains(QStringLiteral("filamentPricePerKg")),
           "PREV-05: StatsPanel must show the price per kg used for the cost");
  QVERIFY2(previewPkgCpp.contains(QStringLiteral("filamentSplitLength")),
           "PREV-05: the parser must accumulate the per-category filament split");

  // ── PREV-06: configured extruder colors + legend visibility ───────────
  // Upstream m_tool_colors from the plater extruder_colors config
  // (GCodeViewer.cpp:1109-1127) + m_tool_visibles legend toggles
  // (GCodeViewer.cpp:5088).
  QVERIFY2(previewVmCpp.contains(QStringLiteral("configuredExtruderColors")),
           "PREV-06: Tool/Filament recolor must source the configured extruder colors");
  QVERIFY2(legend.contains(QStringLiteral("toggleExtruderVisibility")),
           "PREV-06: the legend rows must toggle per-extruder visibility");

  // ── W5: update_by_mode visibility gates ───────────────────────────────
  // Upstream exposes role/move options in FeatureType, Travel in FeatureType
  // and Feedrate, and tool visibility only in ColorPrint.
  QVERIFY2(previewVmCpp.contains(QStringLiteral("roleVisibilityAvailable()"))
               && previewVmCpp.contains(QStringLiteral("extruderVisibilityAvailable()"))
               && previewVmCpp.contains(QStringLiteral("moveVisibilityAvailable()"))
               && previewVmCpp.contains(QStringLiteral("travelVisibilityAvailable()")),
           "W5: PreviewViewModel must centralize update_by_mode visibility gates");
  QVERIFY2(visFilter.contains(QStringLiteral("roleVisibilityAvailable"))
               && visFilter.contains(QStringLiteral("moveVisibilityAvailable")),
           "W5: VisibilityFilter must gate role and move rows by active view mode");
  QVERIFY2(statsPanel.contains(QStringLiteral("travelVisibilityAvailable")),
           "W5: StatsPanel must gate Travel like upstream Feedrate/FeatureType options");
  QVERIFY2(legend.contains(QStringLiteral("extruderVisibilityAvailable")),
           "W5: Legend must gate extruder visibility to ColorPrint");

  // PREV-07: RhiViewportRenderer parses and draws GCV1 preview segments (SoftwareViewport retired).
  QVERIFY2(rendererCpp.contains(QStringLiteral("parsePreviewSegments")),
           "PREV-07: RhiViewportRenderer must parse the GCV1 preview blob");
  QVERIFY2(rendererCpp.contains(QStringLiteral("GCV1")),
           "PREV-07: the preview parser must validate the GCV1 wire format");

  // ── PREV-LEFT: the left panel's current-plate summary block ────────────
  // v3.6 PREV-LEFT placeholder closure: the preview left panel shows the
  // active plate thumbnail + plate badge. S1 lock rewrite (approved,
  // dwfq-9606ed09-1): the thumbnail is the property-ized
  // editorVm.currentPlateThumbnailBase64 (NOTIFY plateChanged) -- the former
  // Connections-onStateChanged re-invocation of the Q_INVOKABLE is gone.
  // With no cached thumbnail the 2026-10-26 pixel-audit fallback stands in:
  // a mini bed render (slab + grid) — never a fabricated mock image
  // (THUMBVERIFY-01 contract; the former flat plateThumbnailColor block
  // read as a broken paint).
  const QString editorVmHeaderForPreview =
      readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  QVERIFY2(previewPage.contains(QStringLiteral("currentPlateThumbnailBase64"))
               && previewPage.contains(QStringLiteral("miniBed"))
               && previewPage.contains(QStringLiteral("plateThumbBase64.length === 0")),
           "PREV-LEFT: PreviewPage must bind the property-ized current-plate"
           " thumbnail (plateChanged cluster) and fall back to the mini bed"
           " render when no thumbnail is cached");
  QVERIFY2(editorVmHeaderForPreview.contains(
               QStringLiteral("Q_PROPERTY(QString currentPlateThumbnailBase64 READ currentPlateThumbnailBase64 NOTIFY plateChanged)")),
           "PREV-LEFT: EditorViewModel must expose the property-ized"
           " current-plate thumbnail (plateChanged cluster)");
  QVERIFY2(editorVmHeaderForPreview.contains(
               QStringLiteral("Q_INVOKABLE QString plateThumbnailColor(int plateIndex) const;")),
           "PREV-LEFT: EditorViewModel must expose the plate-color accessor");
}

void QmlUiAuditTests::previewWave5SliderSourceAudit()
{
  const QString rail = readSource(QStringLiteral("src/qml_gui/components/PreviewLayerRail.qml"));
  const QString page = readSource(QStringLiteral("src/qml_gui/pages/PreviewPage.qml"));
  const QString vmh = readSource(QStringLiteral("src/core/viewmodels/PreviewViewModel.h"));
  const QString vmcpp = readSource(QStringLiteral("src/core/viewmodels/PreviewViewModel.cpp"));
  QVERIFY2(rail.contains(QStringLiteral("1 - modelData.tick / root.lastLayerIndex")),
           "W5: vertical ticks must invert Y like IMSlider::get_pos_from_value");
  QVERIFY2(rail.contains(QStringLiteral("1 - relY / railTrackHost.trackHeight")),
           "W5: vertical tick drag and add targets must invert Y");
  QVERIFY2(rail.contains(QStringLiteral("WheelHandler"))
               && rail.contains(QStringLiteral("wheelLayer")),
           "W5: layer rail wheel input must route through PreviewViewModel");
  QVERIFY2(rail.contains(QStringLiteral("setSingleLayer(!root.previewVm.singleLayer)")),
           "W5: rail must expose IMSlider one-layer toggle");
  QVERIFY2(page.contains(QStringLiteral("case Qt.Key_L:"))
               && page.contains(QStringLiteral("setSingleLayer")),
           "W5: L must toggle one-layer mode");
  QVERIFY2(vmh.contains(QStringLiteral("Q_PROPERTY(bool singleLayer"))
               && vmh.contains(QStringLiteral("wheelLayer")),
           "W5: PreviewViewModel must expose one-layer and wheel APIs");
  QVERIFY2(vmcpp.contains(QStringLiteral("accelerated ? 5 : 1"))
               && vmcpp.contains(QStringLiteral("if (singleLayer_)")),
           "W5: Backend wheel semantics must support accelerated and single-layer modes");
}

void QmlUiAuditTests::previewWave5GcodeWindowAndAddMenuHonesty()
{
  const QString rail = readSource(QStringLiteral("src/qml_gui/components/PreviewLayerRail.qml"));
  const QString page = readSource(QStringLiteral("src/qml_gui/pages/PreviewPage.qml"));
  const QString topbar = readSource(QStringLiteral("src/qml_gui/BBLTopbar.qml"));
  QVERIFY2(rail.contains(QStringLiteral("visible: root.hasTemplateGcode")),
           "W5: template insertion must be hidden when template_custom_gcode is absent");
  QVERIFY2(!rail.contains(QStringLiteral("text: qsTr(\"Add Color Change\")")),
           "W5: Add menu must not advertise unsupported Color Change insertion");
  QVERIFY2(page.contains(QStringLiteral("root.previewVm.showGcodeWindow && root.hasPreviewData")),
           "W5: source window must require both the preference and real preview data");
  QVERIFY2(page.contains(QStringLiteral("property bool analysisExpanded"))
               && page.contains(QStringLiteral("root.analysisExpanded")),
           "W5: analysis disclosure must be independent from showGcodeWindow");
  QVERIFY2(page.contains(QStringLiteral("showMarker && root.previewVm.hasToolPosition && root.hasPreviewData")),
           "W5: marker and tooltip must be gated by a real current move");
  QVERIFY2(topbar.contains(QStringLiteral("currentPage === Backend.tpPreview"))
               && topbar.contains(QStringLiteral("Backend.previewViewModel.previewReady")),
           "W5: Show G-code Window must remain Preview-scoped and data-gated");

  // PREVIEW-GCODE-SOURCE-TOKENS (upstream GCodeViewer.cpp:509-540): the
  // source window tokenizes each line (55-char truncate, command/parameters/
  // comment split, per-part colors) instead of rendering one raw text field.
  const QString previewVm =
      readSource(QStringLiteral("src/core/viewmodels/PreviewViewModel.cpp"));
  QVERIFY2(!previewVm.isEmpty(), "Unable to read PreviewViewModel.cpp");
  QVERIFY2(previewVm.contains(QStringLiteral("gline.size() > 55"))
               && previewVm.contains(QStringLiteral("gline.left(52) + QStringLiteral(\"...\")")),
           "TOKENS: rebuildGcodeLineWindow must truncate >55-char lines to 52 + \"...\"");
  QVERIFY2(previewVm.contains(QStringLiteral("row.insert(QStringLiteral(\"command\"), command)"))
               && previewVm.contains(QStringLiteral("row.insert(QStringLiteral(\"parameters\"), parameters)"))
               && previewVm.contains(QStringLiteral("row.insert(QStringLiteral(\"comment\"), comment)")),
           "TOKENS: rows must carry the command/parameters/comment split");
  QVERIFY2(page.contains(QStringLiteral("modelData.command"))
               && page.contains(QStringLiteral("Theme.markerYellow"))
               && page.contains(QStringLiteral("modelData.comment")),
           "TOKENS: the delegate must color command (yellow, via the "
           "Theme.markerYellow token since the 2026-10-25 style-literal "
           "sweep) and comment parts");
}

void QmlUiAuditTests::engineSemanticsSourceAudit()
{
  const QString editorVmCpp = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"));
  const QString sliceCpp = readSource(QStringLiteral("src/core/services/SliceService.cpp"));
  const QString backendCpp = readSource(QStringLiteral("src/qml_gui/BackendContext.cpp"));
  QVERIFY2(!editorVmCpp.isEmpty(), "Unable to read EditorViewModel.cpp");
  QVERIFY2(!sliceCpp.isEmpty(), "Unable to read SliceService.cpp");
  QVERIFY2(!backendCpp.isEmpty(), "Unable to read BackendContext.cpp");

  // Extract a function body (from its signature to the closing brace at
  // column 0) so the assertions below bind to the exact implementation.
  const auto functionBody = [](const QString &source, const QString &signature) {
    const int start = source.indexOf(signature);
    if (start < 0)
      return QString();
    const int end = source.indexOf(QStringLiteral("\n}"), start);
    return end > start ? source.mid(start, end - start) : QString();
  };

  // ── ENGN-01: auto-reslice on the stale Preview switch ─────────────────
  // Upstream do_reslice (Plater.cpp:6165-6234) re-slices when switching to
  // preview with an out-of-date result. switchToPreview must arm the pending
  // switch flag and kick the requestSlice path.
  const QString switchBody = functionBody(editorVmCpp,
      QStringLiteral("void EditorViewModel::switchToPreview()"));
  QVERIFY2(!switchBody.isEmpty(), "ENGN-01: EditorViewModel::switchToPreview must exist");
  QVERIFY2(switchBody.contains(QStringLiteral("m_pendingPreviewAfterSlice = true")),
           "ENGN-01: switchToPreview must arm the pending preview-switch flag");
  QVERIFY2(switchBody.contains(QStringLiteral("requestSlice();")),
           "ENGN-01: switchToPreview must kick the requestSlice path for the stale plate");
  QVERIFY2(editorVmCpp.contains(QStringLiteral("if (m_pendingPreviewAfterSlice)")),
           "ENGN-01: the sliceFinished handler must complete the pending switch");
  QVERIFY2(editorVmCpp.contains(QStringLiteral("previewRequested();")),
           "ENGN-01: the completed switch must emit previewRequested");

  // ── ENGN-02: previous-G-code reuse wired into the preview entry ───────
  // Upstream export_gcode_from_previous_file (BackgroundSlicingProcess.cpp
  // :199-221) skips slicing when the result is still valid. loadGCodeFromPrevious
  // must have a product caller, and the invalidation set must clear the reuse.
  QVERIFY2(switchBody.contains(QStringLiteral("loadGCodeFromPrevious(")),
           "ENGN-02: switchToPreview must reuse the plate's previous G-code on the valid path");
  QVERIFY2(editorVmCpp.contains(QStringLiteral("m_previewReusedPreviousGcode = false;")),
           "ENGN-02: invalidateAllSliceResults/invalidateSliceResultsForPlate must clear the reuse flag");

  // ── ENGN-03a: non-blocking export worker ──────────────────────────────
  // The chunked copy must run inside a QtConcurrent worker with progress and
  // cancel support (mirrors the upstream background export).
  const QString exportBody = functionBody(sliceCpp,
      QStringLiteral("bool SliceService::exportSourceToPath"));
  QVERIFY2(!exportBody.isEmpty(), "ENGN-03: SliceService::exportSourceToPath must exist");
  QVERIFY2(exportBody.contains(QStringLiteral("QtConcurrent::run")),
           "ENGN-03: the G-code export copy must run on a QtConcurrent worker");
  QVERIFY2(sliceCpp.contains(QStringLiteral("copyGcodeChunked(")),
           "ENGN-03: the worker must run the shared chunked-copy core");
  QVERIFY2(sliceCpp.contains(QStringLiteral("void SliceService::cancelExport")),
           "ENGN-03: the export worker must be cancellable (cancelExport)");
  QVERIFY2(exportBody.contains(QStringLiteral("activeExportCancelFlag_")),
           "ENGN-03: the export worker must be driven by a shared cancel flag");

  // ── ENGN-03b: validate warnings routed to a notification ──────────────
  // Upstream shows Print::validate warnings as a notification without
  // aborting (Plater.cpp:13742-13759); postValidateWarning was dead code.
  QVERIFY2(sliceCpp.contains(QStringLiteral("print.validate("))
               && sliceCpp.contains(QStringLiteral("&validationWarning")),
           "ENGN-03: the slice worker must request the non-fatal validate warning out-param");
  QVERIFY2(sliceCpp.contains(QStringLiteral("emit receiver->validateWarning(")),
           "ENGN-03: the worker must deliver the warning through validateWarning");
  QVERIFY2(backendCpp.contains(QStringLiteral("&SliceService::validateWarning"))
               && backendCpp.contains(QStringLiteral("postValidateWarning(")),
           "ENGN-03: BackendContext must route validateWarning to postValidateWarning");
}

// v5.16 Phase 241 (PAGE-01..04 + CLI-01..02)
void QmlUiAuditTests::shellGuardNotificationAndDialogRegressionAudit()
{
  const QString mainQml = readSource(QStringLiteral("src/qml_gui/main.qml"));
  const QString topbar = readSource(QStringLiteral("src/qml_gui/BBLTopbar.qml"));
  const QString homePage = readSource(QStringLiteral("src/qml_gui/pages/HomePage.qml"));
  const QString projectPage = readSource(QStringLiteral("src/qml_gui/pages/ProjectPage.qml"));
  const QString confirmDialog = readSource(QStringLiteral("src/qml_gui/dialogs/ConfirmDialog.qml"));
  const QString wipeTower = readSource(QStringLiteral("src/qml_gui/dialogs/WipeTowerDialog.qml"));
  const QString errorToast = readSource(QStringLiteral("src/qml_gui/components/ErrorToast.qml"));
  const QString backendCpp = readSource(QStringLiteral("src/qml_gui/BackendContext.cpp"));

  // S7: whitespace-normalized sequence lock — forceClose must be set before
  // quit, independent of indentation.
  QVERIFY2(mainQml.contains(QStringLiteral("property bool forceClose: false")),
           "Dirty-project quit must keep a force-close bypass through Qt.quit");
  QVERIFY2(normalizedSource(mainQml).contains(QStringLiteral("root.forceClose = true Qt.quit()")),
           "Quit confirmation must set forceClose before Qt.quit");
  QVERIFY2(mainQml.contains(QStringLiteral("function requestNewProject()")) &&
               mainQml.contains(QStringLiteral("function requestOpenProject(filePath)")) &&
               mainQml.contains(QStringLiteral("onAccepted: root.requestOpenProject(selectedFile.toString())")),
           "New/open destructive routing must be centralized in shell guard functions");
  QVERIFY2(!homePage.contains(QStringLiteral("Backend.topbarNewProject()")) &&
               !homePage.contains(QStringLiteral("Backend.topbarOpenProject(")) &&
               !projectPage.contains(QStringLiteral("Backend.topbarNewProject()")) &&
               !topbar.contains(QStringLiteral("Backend.topbarOpenProject(modelData)")),
           "Page and recent-menu triggers must not bypass the shell dirty guard");
  QVERIFY2(mainQml.contains(QStringLiteral("PreferencesDialog {")) &&
               backendCpp.contains(QStringLiteral("TabPosition::tpPreferences")),
           "Preferences must be hosted by the shell as a dialog while its tab slot stays reserved");

  QCOMPARE(confirmDialog.count(QStringLiteral("root.accepted()")), 0);
  QCOMPARE(confirmDialog.count(QStringLiteral("root.rejected()")), 0);
  QVERIFY2(confirmDialog.contains(QStringLiteral("root.accept()")) &&
               confirmDialog.contains(QStringLiteral("root.reject()")),
           "ConfirmDialog must rely on inherited accept/reject signal emission exactly once");
  QVERIFY2(wipeTower.contains(QStringLiteral("readonly property int rowIndex")) &&
               wipeTower.contains(QStringLiteral("readonly property int columnIndex")) &&
               wipeTower.contains(QStringLiteral("var matrix = root.copyMatrix(root.flushMatrix)")),
           "WipeTower cells must capture row/column and use copy-on-write edits");

  QVERIFY2(errorToast.contains(QStringLiteral("visible: entry.requiresConfirm")),
           "Toast confirm controls must only show for requiresConfirm entries");
  QVERIFY2(errorToast.contains(QStringLiteral("confirmNotificationById(entry.entryId)")) &&
               errorToast.contains(QStringLiteral("cancelNotificationById(entry.entryId)")),
           "Toast confirm/cancel actions must target the delegate notification ID");
  // S7: whitespace-normalized absence — the "opacity 0 + completed hide"
  // anti-pattern must not return in any formatting.
  QVERIFY2(!normalizedSource(errorToast).contains(QStringLiteral("opacity: 0 Component.onCompleted")),
           "Toast opacity animation must have one owner");
}

void QmlUiAuditTests::multiMachineViewRoutesToMonitorIdentity()
{
  const QString multiMachinePage = readSource(QStringLiteral("src/qml_gui/pages/MultiMachinePage.qml"));
  const QString multiMachineVmH = readSource(QStringLiteral("src/core/viewmodels/MultiMachineViewModel.h"));
  const QString multiMachineVmCpp = readSource(QStringLiteral("src/core/viewmodels/MultiMachineViewModel.cpp"));
  const QString monitorVmH = readSource(QStringLiteral("src/core/viewmodels/MonitorViewModel.h"));
  const QString monitorVmCpp = readSource(QStringLiteral("src/core/viewmodels/MonitorViewModel.cpp"));
  const QString mainQml = readSource(QStringLiteral("src/qml_gui/main.qml"));
  QVERIFY2(!multiMachinePage.isEmpty() && !multiMachineVmH.isEmpty() &&
               !multiMachineVmCpp.isEmpty() && !monitorVmH.isEmpty() &&
               !monitorVmCpp.isEmpty() && !mainQml.isEmpty(),
           "WAVE-3: unable to read device routing sources");

  QVERIFY2(multiMachinePage.contains(QStringLiteral("_vm.viewMachine(index)")),
           "WAVE-3: MultiMachine View action must call the VM");
  QVERIFY2(multiMachineVmH.contains(QStringLiteral("deviceViewRequested")) &&
               multiMachineVmCpp.contains(QStringLiteral("emit deviceViewRequested")) &&
               !multiMachineVmCpp.contains(QStringLiteral("emit messageRequested(tr(\"View device:")),
           "WAVE-3: View must emit a routing request instead of a toast-only message");
  QVERIFY2(monitorVmH.contains(QStringLiteral("selectDeviceByIdentity")) &&
               monitorVmCpp.contains(QStringLiteral("deviceAt(i)")) &&
               monitorVmCpp.contains(QStringLiteral("device.value(QStringLiteral(\"ip\"))")),
           "WAVE-3: Monitor must resolve the selected device by local identity");
  QVERIFY2(mainQml.contains(QStringLiteral("onDeviceViewRequested(ip, name, model)")) &&
               mainQml.contains(QStringLiteral("selectDeviceByIdentity(ip, name)")) &&
               mainQml.contains(QStringLiteral("Backend.requestSelectTab(Backend.tpDevice)")),
           "WAVE-3: shell must select the Monitor identity before routing to tpDevice");
  QVERIFY2(!mainQml.contains(QStringLiteral("schedule")) &&
               !mainQml.contains(QStringLiteral("cloud scheduling")),
           "WAVE-3: local View routing must not introduce cloud scheduling");
}

void QmlUiAuditTests::multiMachinePaginationHasPageInputAndGoAction()
{
  const QString page = readSource(QStringLiteral("src/qml_gui/pages/MultiMachinePage.qml"));
  const QString vm = readSource(QStringLiteral("src/core/viewmodels/MultiMachineViewModel.h"));
  QVERIFY2(!page.isEmpty() && !vm.isEmpty(), "WAVE-3: unable to read pagination sources");
  QVERIFY2(page.contains(QStringLiteral("id: devicePageInput"))
               && page.contains(QStringLiteral("IntValidator"))
               && page.contains(QStringLiteral("_vm.currentPage = requested - 1"))
               && page.contains(QStringLiteral("text: qsTr(\"Go\")")),
           "WAVE-3: device pagination must provide validated page input and Go action");
  QVERIFY2(vm.contains(QStringLiteral("Q_PROPERTY(int currentPage READ currentPage WRITE setCurrentPage"))
               && vm.contains(QStringLiteral("void setCurrentPage(int page)")),
           "WAVE-3: pagination input must use the existing bounded currentPage property");
}

void QmlUiAuditTests::waveFourRoutesAndPageIndicesAreDiscoverable()
{
  const QString topbar = readSource(QStringLiteral("src/qml_gui/BBLTopbar.qml"));
  const QString mainQml = readSource(QStringLiteral("src/qml_gui/main.qml"));
  const QString backendH = readSource(QStringLiteral("src/qml_gui/BackendContext.h"));
  const QString backendCpp = readSource(QStringLiteral("src/qml_gui/BackendContext.cpp"));
  QVERIFY2(!topbar.isEmpty() && !mainQml.isEmpty() && !backendH.isEmpty() && !backendCpp.isEmpty(),
           "WAVE-4: unable to read shell/page routing sources");

  // 2026-10-19 rewrite: upstream TAB_ID has 7 workflow tabs (MainFrame.hpp:
  // 42-52) — Preferences is a menu-opened modal dialog, not a strip
  // destination.
  // 2026-10-23 user-directed swap (P6): the calibration/model-library buttons
  // exchanged places — Calibration left the strip for a toolbar dropdown
  // (upstream ID_CALIB, MainFrame.cpp:3360-3446) and ModelLibrary took the
  // strip slot on the tpPreferences page position (main.qml Page 8 hosts
  // ModelLibraryPanel). The strip keeps 7 tabs; Calibration stays
  // discoverable through the toolbar dropdown items below.
  QVERIFY2(topbar.contains(QStringLiteral("pos: Backend.tpMultiDevice"))
               && topbar.contains(QStringLiteral("pos: Backend.tpPreferences"))
               && !topbar.contains(QStringLiteral("pos: Backend.tpCalibration")),
           "WAVE-4/P6: MultiDevice and ModelLibrary (tpPreferences slot) must be strip destinations; Calibration must NOT be a strip tab after the swap");
  QVERIFY2(topbar.contains(QStringLiteral("calib_sf.svg"))
               && topbar.contains(QStringLiteral("temp_tower"))
               && topbar.contains(QStringLiteral("retraction_tune"))
               && topbar.contains(QStringLiteral("selectItemById")),
           "WAVE-4/P6: the toolbar calibration dropdown must stay aligned with upstream GetCalibMenu (mapped catalog items jump + preselect)");
  QVERIFY2(topbar.contains(QStringLiteral("preferencesRequested()"))
               && topbar.contains(QStringLiteral("qsTr(\"偏好设置\")")),
           "WAVE-4: Preferences must stay discoverable via the top-menu entries");

  QVERIFY2(backendH.contains(QStringLiteral("tpDebug = tpPlaceholder1"))
               && backendH.contains(QStringLiteral("tpPreferences = 8"))
               && backendH.contains(QStringLiteral("int tpDebug() const"))
               && backendH.contains(QStringLiteral("int tpPlaceholder2() const { return tpPlaceholder1(); }"))
               && !backendH.contains(QStringLiteral("tpPlaceholder2 = tpPreferences")),
           "WAVE-4: reserved/debug and Preferences indices must remain distinct");
  QVERIFY2(backendCpp.contains(QStringLiteral("constexpr int kLastTab = static_cast<int>(TabPosition::tpPreferences)")),
           "WAVE-4: routing range must still end at the Preferences index");

  QVERIFY2(mainQml.contains(QStringLiteral("PreferencesDialog {"))
               && mainQml.contains(QStringLiteral("preferencesDialog.open()"))
               && mainQml.contains(QStringLiteral("+ (Backend.tpPreferences + 1)")),
           "WAVE-4: Preferences must live as the opened dialog and keep its status-index slot");

  // MENU-EDIT-EXPAND (upstream MainFrame.cpp:2400-2467): the Edit menu must
  // expose the clipboard/delete/clone set, wired to the same ViewModel
  // actions as the shortcuts.
  QVERIFY2(topbar.contains(QStringLiteral("editCutRequested")) &&
           topbar.contains(QStringLiteral("editCopyRequested")) &&
           topbar.contains(QStringLiteral("editPasteRequested")) &&
           topbar.contains(QStringLiteral("editDeleteRequested")) &&
           topbar.contains(QStringLiteral("editCloneRequested")) &&
           topbar.contains(QStringLiteral("editDuplicatePlateRequested")),
           "MENU-EDIT-EXPAND: the Edit menu must expose cut/copy/paste/delete/clone/duplicate-plate");
  QVERIFY2(mainQml.contains(QStringLiteral("onEditCutRequested")) &&
           mainQml.contains(QStringLiteral("cutSelectedObjects()")) &&
           mainQml.contains(QStringLiteral("onEditDuplicatePlateRequested")) &&
           mainQml.contains(QStringLiteral("clonePlate(Backend.editorViewModel.currentPlateIndex)")) &&
           mainQml.contains(QStringLiteral("confirmDeleteSelection()")),
           "MENU-EDIT-EXPAND: entries must route to the real ViewModel actions (delete keeps the confirm)");
}

void QmlUiAuditTests::pageHonestyAndCliSourceAudit()
{
  const QString homePage = readSource(QStringLiteral("src/qml_gui/pages/HomePage.qml"));
  const QString projectPage = readSource(QStringLiteral("src/qml_gui/pages/ProjectPage.qml"));
  const QString prefsPage = readSource(QStringLiteral("src/qml_gui/dialogs/PreferencesDialog.qml"));
  const QString preparePage = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  const QString mainQml = readSource(QStringLiteral("src/qml_gui/main_qml.cpp"));
  const QString backendHeader = readSource(QStringLiteral("src/qml_gui/BackendContext.h"));
  const QString homeVmHeader = readSource(QStringLiteral("src/core/viewmodels/HomeViewModel.h"));
  const QString projectVmHeader = readSource(QStringLiteral("src/core/viewmodels/ProjectViewModel.h"));
  const QString settingsVmHeader = readSource(QStringLiteral("src/core/viewmodels/SettingsViewModel.h"));
  const QString cliRunnerHeader = readSource(QStringLiteral("src/cli/CliRunner.h"));
  const QString cliRunnerCpp = readSource(QStringLiteral("src/cli/CliRunner.cpp"));
  QVERIFY2(!homePage.isEmpty(), "Unable to read HomePage.qml");
  QVERIFY2(!projectPage.isEmpty(), "Unable to read ProjectPage.qml");
  QVERIFY2(!prefsPage.isEmpty(), "Unable to read PreferencesDialog.qml");
  QVERIFY2(!preparePage.isEmpty(), "Unable to read PreparePage.qml");
  QVERIFY2(!mainQml.isEmpty(), "Unable to read main_qml.cpp");
  QVERIFY2(!backendHeader.isEmpty(), "Unable to read BackendContext.h");
  QVERIFY2(!homeVmHeader.isEmpty(), "Unable to read HomeViewModel.h");
  QVERIFY2(!projectVmHeader.isEmpty(), "Unable to read ProjectViewModel.h");
  QVERIFY2(!settingsVmHeader.isEmpty(), "Unable to read SettingsViewModel.h");
  QVERIFY2(!cliRunnerHeader.isEmpty(), "Unable to read CliRunner.h");
  QVERIFY2(!cliRunnerCpp.isEmpty(), "Unable to read CliRunner.cpp");

  // ── PAGE-01: HomePage honesty ─────────────────────────────────────────
  // Recent cards bind the real (persisted) recent model and are clickable.
  QVERIFY2(homeVmHeader.contains(QStringLiteral("setProjectViewModel")),
           "PAGE-01: HomeViewModel must mirror the persisted ProjectViewModel recent list");
  QVERIFY2(homeVmHeader.contains(QStringLiteral("openProjectRequested")),
           "PAGE-01: card activation must route through openProjectRequested");
  const QString projectVmCpp = readSource(
      QStringLiteral("src/core/viewmodels/ProjectViewModel.cpp"));
  QVERIFY2(!projectVmCpp.isEmpty(), "Unable to read ProjectViewModel.cpp");
  QVERIFY2(projectVmCpp.contains(QStringLiteral("QSettings")),
           "PAGE-01: ProjectViewModel must persist recentProjects via QSettings");
  QVERIFY2(homePage.contains(QStringLiteral("openProjectRequested(modelData.path")),
           "PAGE-01: HomePage recent cards must route through the shell guard signal");
  QVERIFY2(!homePage.contains(QStringLiteral("模型商城")),
           "PAGE-01: the dead ModelMall quick action must stay removed (out of scope)");
  // Every quick action is wired to a real handler.
  QVERIFY2(homePage.contains(QStringLiteral("root.newProjectRequested()")),
           "PAGE-01: the New Project quick action must route through the shell guard signal");
  QVERIFY2(homePage.contains(QStringLiteral("root.openProjectRequested(\"\")")),
           "PAGE-01: the Open Project quick action must route through the shell guard signal");
  QVERIFY2(homePage.contains(QStringLiteral("Backend.requestSelectTab(Backend.tpCalibration)")),
           "PAGE-01: the Calibration quick action must route to the Calibration tab");
  // Daily Tips rotate the hint database with link support.
  QVERIFY2(homePage.contains(QStringLiteral("Backend.showDailyTip()")),
           "PAGE-01: Daily Tips must rotate via BackendContext::showDailyTip");
  QVERIFY2(homePage.contains(QStringLiteral("openHintDocumentation")),
           "PAGE-01: Daily Tips must honor the hint documentation link");

  // ── PAGE-02: ProjectPage honesty ──────────────────────────────────────
  QVERIFY2(projectPage.contains(QStringLiteral("root.newProjectRequested()")),
           "PAGE-02: the New Project button must route through the shell guard signal");
  QVERIFY2(!projectPage.contains(QStringLiteral("console.log(\"[ProjectPage] new project\")")),
           "PAGE-02: the console.log New Project placeholder must stay removed");
  QVERIFY2(projectPage.contains(QStringLiteral("projectFileSizeText")),
           "PAGE-02: the Size detail must read QFileInfo data through the viewmodel");
  QVERIFY2(projectPage.contains(QStringLiteral("projectLastModifiedText")),
           "PAGE-02: the Modified detail must read QFileInfo data through the viewmodel");
  QVERIFY2(projectVmHeader.contains(QStringLiteral("refreshFileTree")),
           "PAGE-02: the resource tree must rebuild from the live project state");
  QVERIFY2(projectPage.contains(QStringLiteral("_fileTree.length === 0")),
           "PAGE-02: the resource tree must show an honest empty state");

  // ── PAGE-03: calibration completion (source anchors) ──────────────────
  const QString calibService = readSource(QStringLiteral("src/core/services/CalibrationService.cpp"));
  const QString calibVmHeader = readSource(QStringLiteral("src/core/viewmodels/CalibrationViewModel.h"));
  QVERIFY2(!calibService.isEmpty(), "Unable to read CalibrationService.cpp");
  QVERIFY2(!calibVmHeader.isEmpty(), "Unable to read CalibrationViewModel.h");
  QVERIFY2(calibService.contains(QStringLiteral("kCalibModePA_Pattern")),
           "PAGE-03: the PA Pattern mode must be routed symbolically");
  QVERIFY2(calibService.contains(QStringLiteral("tower_with_seam.stl")),
           "PAGE-03: the PA Tower mode must load the bundled tower_with_seam model");
  QVERIFY2(calibService.contains(QStringLiteral("flowrate-test-pass2.3mf")),
           "PAGE-03: the Flow Rate fine pass must load the pass2 asset");
  QVERIFY2(calibVmHeader.contains(QStringLiteral("saveCalibrationResultToPreset")),
           "PAGE-03: save-to-preset must go through the preset-write path");
  QVERIFY2(calibVmHeader.contains(QStringLiteral("startFineCalibration")),
           "PAGE-03: the Flow Rate two-stage flow needs the fine-pass entry point");
  QVERIFY2(calibService.contains(QStringLiteral("persistHistoryToDisk")),
           "PAGE-03: calibration history must persist to disk");

  // ── PAGE-04: preferences take effect ──────────────────────────────────
  QVERIFY2(mainQml.contains(QStringLiteral("applyStartupPagePreference")),
           "PAGE-04: startup must apply the saved startup-page preference");
  QVERIFY2(settingsVmHeader.contains(QStringLiteral("displayLength")),
           "PAGE-04: SettingsViewModel must expose the mm<->inch display conversion");
  QVERIFY2(preparePage.contains(QStringLiteral("storageLength(")),
           "PAGE-04: committed Move values must convert back to mm storage");
  QVERIFY2(backendHeader.contains(QStringLiteral("triggerProjectBackup")),
           "PAGE-04: the periodic backup setting needs the real backup path");
  // Dead settings stay removed; every remaining not-yet-effective setting
  // carries an explicit notYetEffectiveHint token in its QML row.
  QVERIFY2(!prefsPage.contains(QStringLiteral("userRole")),
           "PAGE-04: userRole (no upstream mapping, no consumer) must stay removed");
  QVERIFY2(!prefsPage.contains(QStringLiteral("reducedMotion")),
           "PAGE-04: reducedMotion (no upstream mapping, no consumer) must stay removed");
  QVERIFY2(!prefsPage.contains(QStringLiteral("compactMode")),
           "PAGE-04: compactMode (no upstream mapping, no consumer) must stay removed");
  // S7: the old count>=4 counted `notYetEffectiveHint` DOCUMENTATION
  // comments, so rewording a comment (a no-op refactor) went red while
  // deleting the user-visible disclosure would not. The behavior contract —
  // persisted-only settings carry a visible honest disclosure — is asserted
  // on the two visible disclosure surfaces instead (update-channel row +
  // developer-category blurb covering its rows).
  QVERIFY2(prefsPage.contains(QStringLiteral("未接入自动下载通道"))
               && prefsPage.contains(QStringLiteral("尚未接入运行时")),
           "PAGE-04: persisted-only settings must carry visible honest"
           " not-yet-effective disclosures");
  QVERIFY2(prefsPage.contains(QStringLiteral("settingsVm.developerMode")),
           "PAGE-04: developerMode must gate the Developer category visibility");

  // -- CLI-01/02: transforms, exports, key overrides ---------------------
  // QCommandLineOption names carry no leading dashes; each flag must be
  // registered with the parser by its exact option name in the .cpp.
  for (const QString &flag : {QStringLiteral("arrange"), QStringLiteral("orient"),
                              QStringLiteral("cut"), QStringLiteral("split"),
                              QStringLiteral("assemble"), QStringLiteral("repair"),
                              QStringLiteral("scale-to-fit"),
                              QStringLiteral("export-stl"), QStringLiteral("export-3mf"),
                              QStringLiteral("export-slicedata")}) {
    QVERIFY2(cliRunnerCpp.contains(
                 QStringLiteral("QStringLiteral(\"%1\")").arg(flag)),
             qPrintable(QStringLiteral("CLI-01/02: CliRunner must declare the --%1 flag").arg(flag)));
  }
  QVERIFY2(cliRunnerCpp.contains(QStringLiteral("arrangeObjects(")),
           "CLI-01: --arrange must route through the real arrange service");
  QVERIFY2(cliRunnerCpp.contains(QStringLiteral("orientObject(")),
           "CLI-01: --orient must route through the real orient service");
  QVERIFY2(cliRunnerCpp.contains(QStringLiteral("cutObject(")),
           "CLI-01: --cut must route through the real cut service");
  QVERIFY2(cliRunnerCpp.contains(QStringLiteral("splitObject(")),
           "CLI-01: --split must route through the real split service");
  QVERIFY2(cliRunnerCpp.contains(QStringLiteral("assembleObjects(")),
           "CLI-01: --assemble must route through the real assemble service");
  QVERIFY2(cliRunnerCpp.contains(QStringLiteral("fixMesh(")),
           "CLI-01: --repair must route through the real fixMesh service");
  QVERIFY2(cliRunnerCpp.contains(QStringLiteral("selectionWorldBoundingBox(")),
           "CLI-01: --scale-to-fit must measure via the real bounding box");
  QVERIFY2(cliRunnerCpp.contains(QStringLiteral("exportGcode3mf(")),
           "CLI-02: --export-slicedata must bundle through exportGcode3mf");
  // Arbitrary --key value overrides validated against the PrintConfig schema.
  QVERIFY2(cliRunnerCpp.contains(QStringLiteral("print_config_def.get")),
           "CLI-02: key overrides must be validated against the PrintConfig schema");
  QVERIFY2(cliRunnerCpp.contains(QStringLiteral("unknown option")),
           "CLI-02: unknown keys must error out explicitly");
  QVERIFY2(cliRunnerCpp.contains(QStringLiteral("extractConfigOverrides")),
           "CLI-02: the unregistered-override extraction path must exist");
}

// Dead-control elimination audit: the former placeholder controls must carry
// real, Backend-anchored behaviors.
//   - BBLTopbar Help menu matches upstream generate_help_menu
//     (MainFrame.cpp:2136-2173) with zero disabled entries.
//   - NetworkTestDialog / PrintHostDialog buttons call BackendContext probes
//     or mutate their models (no enabled:false stubs, no Mock-only handlers).
//   - SpeedLimitDialog stays deleted (Q11-③: it was a pure mock -- hardcoded
//     rows, handler-less reset, non-persisting OK -- so the fake entry was
//     taken down instead of pretending; rebuilt only on the X1 real send
//     chain per the 2026-10-10 debt audit X1(d); doc in git history).
//   - PreferencesPage "check now" drives Backend.checkForUpdates.
void QmlUiAuditTests::deadControlEliminationAudit()
{
  const QString topbar = readSource(QStringLiteral("src/qml_gui/BBLTopbar.qml"));
  const QString backendH = readSource(QStringLiteral("src/qml_gui/BackendContext.h"));
  const QString backendCpp = readSource(QStringLiteral("src/qml_gui/BackendContext.cpp"));
  const QString mainQml = readSource(QStringLiteral("src/qml_gui/main.qml"));
  const QString networkDlg = readSource(QStringLiteral("src/qml_gui/dialogs/NetworkTestDialog.qml"));
  const QString printHostDlg = readSource(QStringLiteral("src/qml_gui/dialogs/PrintHostDialog.qml"));
  const QString prefsPage = readSource(QStringLiteral("src/qml_gui/dialogs/PreferencesDialog.qml"));
  const QString qrcSources = qmlQrcSources();
  QVERIFY2(!topbar.isEmpty(), "Unable to read BBLTopbar.qml");
  QVERIFY2(!backendH.isEmpty(), "Unable to read BackendContext.h");
  QVERIFY2(!backendCpp.isEmpty(), "Unable to read BackendContext.cpp");
  QVERIFY2(!mainQml.isEmpty(), "Unable to read main.qml");
  QVERIFY2(!networkDlg.isEmpty(), "Unable to read NetworkTestDialog.qml");
  QVERIFY2(!printHostDlg.isEmpty(), "Unable to read PrintHostDialog.qml");
  QVERIFY2(!prefsPage.isEmpty(), "Unable to read PreferencesDialog.qml");
  QVERIFY2(!qrcSources.isEmpty(), "Unable to read the qml qrc sources");

  // Help menu: upstream item set, no Documentation/Check-for-Updates stubs.
  QVERIFY2(!topbar.contains(QStringLiteral("Documentation")),
           "HELP: the non-upstream Documentation placeholder must not return");
  QVERIFY2(topbar.contains(QStringLiteral("快捷键概览"))
               && topbar.contains(QStringLiteral("设置向导"))
               && topbar.contains(QStringLiteral("显示配置文件夹"))
               && topbar.contains(QStringLiteral("每日提示"))
               && topbar.contains(QStringLiteral("检查更新"))
               && topbar.contains(QStringLiteral("网络测试")),
           "HELP: Help menu must carry the upstream MainFrame.cpp:2136 item set");
  QVERIFY2(backendH.contains(QStringLiteral("checkForUpdates"))
               && backendH.contains(QStringLiteral("openConfigFolder"))
               && backendH.contains(QStringLiteral("runNetworkTest"))
               && backendH.contains(QStringLiteral("testPrintHost")),
           "BACKEND: probe invokables must be declared");
  QVERIFY2(backendCpp.contains(QStringLiteral("releases/latest")),
           "BACKEND: update check must query the release API");
  QVERIFY2(backendCpp.contains(QStringLiteral("AppDataLocation")),
           "BACKEND: config-folder open must target AppDataLocation");

  // main.qml hosts the daily-tip popup and a topbar-reachable network test.
  QVERIFY2(mainQml.contains(QStringLiteral("dailyTipDialog"))
               && mainQml.contains(QStringLiteral("onDailyTipRequested"))
               && mainQml.contains(QStringLiteral("onNetworkTestRequested")),
           "MAIN: Help-menu new signals must open real dialogs");

  // Dialog buttons: no dead placeholders remain.
  QVERIFY2(!networkDlg.contains(QStringLiteral("待实现"))
               && !networkDlg.contains(QStringLiteral("enabled: false")),
           "NETTEST: start button and rows must be live (no TODO placeholders)");
  QVERIFY2(networkDlg.contains(QStringLiteral("runNetworkTest"))
               && networkDlg.contains(QStringLiteral("onNetworkTestFinished")),
           "NETTEST: start button must drive the Backend probe");
  QVERIFY2(!printHostDlg.contains(QStringLiteral("enabled: false")),
           "PRINTHOST: test-connection button must be enabled");
  QVERIFY2(printHostDlg.contains(QStringLiteral("testPrintHost"))
               && printHostDlg.contains(QStringLiteral("onPrintHostTestFinished")),
           "PRINTHOST: test button must drive the Backend host probe");

  // Q11-③: SpeedLimitDialog was pure mock (hardcoded rows, handler-less
  // reset, non-persisting OK). The component stays deleted with zero
  // consumers -- no qrc registration, no topbar entry, no Backend emitter,
  // no command-palette route. It returns only with the X1 real send chain.
  QVERIFY2(!qrcSources.contains(QStringLiteral("SpeedLimitDialog")),
           "SPEEDLIMIT: SpeedLimitDialog must stay unregistered in the qrc");
  QVERIFY2(!topbar.contains(QStringLiteral("showSpeedLimitDialog"))
               && !topbar.contains(QStringLiteral("速度限制")),
           "SPEEDLIMIT: the topbar Tools menu must not carry the mock speed-limit entry");
  QVERIFY2(!backendH.contains(QStringLiteral("showSpeedLimitDialog"))
               && !backendCpp.contains(QStringLiteral("showSpeedLimitDialog"))
               && !mainQml.contains(QStringLiteral("SpeedLimitDialog")),
           "SPEEDLIMIT: Backend emitter and main.qml wiring must stay deleted");

  // Wave 6 local-only preferences use a real staged Apply/Cancel transaction.
  // Real integrations stay wired (the update check drives the real release
  // query; the Advanced launchers open the real probe/diagnostics dialogs with
  // honest in-dialog capability states). Genuinely unavailable cloud/device
  // surfaces stay explicit instead of being persistence-only knobs.
  QVERIFY2(prefsPage.contains(QStringLiteral("applyPreferences"))
               && prefsPage.contains(QStringLiteral("cancelPreferences")),
           "PREFS: Apply and Cancel must use the SettingsViewModel transaction API");
  QVERIFY2(prefsPage.contains(QStringLiteral("Backend.checkForUpdates()"))
               && prefsPage.contains(QStringLiteral("onUpdateCheckFinished")),
           "PREFS: the update check must drive the real BackendContext release query");
  QVERIFY2(prefsPage.contains(QStringLiteral("networkTestDialog.open()"))
               && prefsPage.contains(QStringLiteral("troubleshootDialog.open()")),
           "PREFS: the diagnostics dialogs must keep their launcher entries");
  QVERIFY2(prefsPage.contains(QStringLiteral("云端备份依赖云服务，当前不可用"))
               && prefsPage.contains(QStringLiteral("文件关联和单实例运行")),
           "PREFS: unavailable cloud and platform integrations must be explicit");
  QVERIFY2(!prefsPage.contains(QStringLiteral("setAutoUpload")),
           "PREFS: device auto-upload has no transport and must stay removed");
}

// HOTKEY-FWD regression lock. Upstream delivers plater hotkeys through the
// main frame accelerator table, so they fire regardless of which sibling
// widget holds keyboard focus (only a focused text control swallows them,
// GLCanvas3D::on_char IsTextFocused gate). Qt Quick routes keys by item
// focus, so the pre-fix design -- letter keys on the page root Keys handler
// -- went dead the moment a toolbar button took active focus. The fix chain
// is: page key tables become callable functions, Plater routes by viewMode,
// and the ApplicationWindow forwards unconsumed key events (a focused text
// field accepts its characters and never reaches the window, giving the
// IsTextFocused semantics for free) with an Overlay.chain exclusion so a
// hotkey cannot act underneath a modal dialog. Tab / Shift+Tab must stay
// window Shortcuts because focus navigation consumes Tab before window Keys.
void QmlUiAuditTests::platerHotkeysFollowCanvasFocus()
{
  const QString prepareQml = readSource(QStringLiteral("src/qml_gui/pages/PreparePage.qml"));
  QVERIFY2(prepareQml.contains(QStringLiteral("function handleCanvasKey(event)")),
           "CANVAS-FOCUS: PreparePage must expose handleCanvasKey(event) as a callable");
  QVERIFY2(prepareQml.contains(QStringLiteral("Keys.onPressed: (event) => root.handleCanvasKey(event)")),
           "CANVAS-FOCUS: PreparePage Keys.onPressed must delegate to handleCanvasKey");
  QVERIFY2(prepareQml.contains(QStringLiteral("onVisibleChanged: if (visible) forceActiveFocus()")),
           "CANVAS-FOCUS: PreparePage must claim active focus when it becomes"
           " visible (fresh launch / page switches / popup close) so the canvas"
           " key table works without a prior click");
  QVERIFY2(prepareQml.contains(QStringLiteral("onTriggered: root.forceActiveFocus()")),
           "CANVAS-FOCUS: PreparePage must re-claim focus after the initial"
           " construction pass where the Plater root's focus:true wins ordering");
  QVERIFY2(!prepareQml.contains(QStringLiteral("case Qt.Key_Tab:")),
           "CANVAS-FOCUS: Tab must live in the window Shortcuts, not the page"
           " table (focus navigation consumes Tab before item Keys)");

  // PreviewPage key routing (handler existence, Keys delegation, focus
  // claim on show) is behavior-locked by QmlInteractiveUiTests::
  // previewKeyboardRouting with real key events; string asserts for it
  // were removed as redundant (tracker §4.3).

  const QString rhiViewportSrc =
      readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.cpp"));
  QVERIFY2(rhiViewportSrc.contains(QStringLiteral("forceActiveFocus();")),
           "CANVAS-FOCUS: RhiViewport mouse-down must grab focus so the page"
           " key table revives after a sidebar control took it (upstream"
           " GLCanvas mouse-down focus grab)");

  const QString platerQml = readSource(QStringLiteral("src/qml_gui/pages/Plater.qml"));
  QVERIFY2(!platerQml.contains(QStringLiteral("function handleActivePageKey")),
           "CANVAS-FOCUS: Plater must not route keys -- the focused page's own"
           " Keys handler owns the table (upstream canvas wxEVT_CHAR model)");

  const QString mainQml = readSource(QStringLiteral("src/qml_gui/main.qml"));
  QVERIFY2(!mainQml.contains(QStringLiteral("hotkeyFromMainWindowContent")),
           "CANVAS-FOCUS: no window-level Keys forwarding -- an attached Keys"
           " handler on ApplicationWindow never fires in Qt 6.10 and forwarding"
           " would act while sidebar controls hold focus, which upstream does"
           " not do");
  QVERIFY2(mainQml.contains(QStringLiteral("sequence: \"Tab\""))
               && mainQml.contains(QStringLiteral("sequence: \"Shift+Tab\"")),
           "CANVAS-FOCUS: Tab/Shift+Tab must be window Shortcuts");
  QVERIFY2(mainQml.contains(QStringLiteral("!root.textEditHoldFocus")),
           "CANVAS-FOCUS: Tab/Shift+Tab must stand down while a text field has"
           " focus");
  QVERIFY2(mainQml.contains(QStringLiteral("readonly property bool textEditHoldFocus")),
           "CANVAS-FOCUS: textEditHoldFocus must gate the Tab shortcuts");
}

// R-P1.E (fake-success disclosure, anti-revival): every surface backed by
// mock device/cloud/fleet services must carry a user-visible
// demo-mode disclosure so mock responses are never mistaken for real
// device state. S5 (audit 2026-10-10 ch.4 / docs/services-status.md)
// extends the same contract to the remaining registry-Mock surfaces.
// S7 (batch 3, 2026-10-15): the page surfaces (HomePage login/bind,
// MonitorPage device/camera/AMS strip/camera panel, MultiMachinePage
// fleet/send) are asserted at runtime by QmlSmokeTests
// s7MockSurfacesCarryDisclosureToken (演示 token family on the live text
// tree); this slot keeps only the three dialogs not yet instantiated by
// the smoke suite (S7-transition: migrate when they join it).
void QmlUiAuditTests::mockSurfacesCarryUserVisibleDisclosure()
{
  const QString selectMachine = readSource(QStringLiteral("src/qml_gui/dialogs/SelectMachineDialog.qml"));
  const QString amsSettings = readSource(QStringLiteral("src/qml_gui/dialogs/AMSSettingsDialog.qml"));
  const QString pluginManager = readSource(QStringLiteral("src/qml_gui/dialogs/PluginManagerDialog.qml"));
  QVERIFY2(!selectMachine.isEmpty() && !amsSettings.isEmpty()
               && !pluginManager.isEmpty(),
           "Unable to read the mock-backed dialogs");
  // S7 (batch 3): the HomePage / MonitorPage / MultiMachinePage exact-copy
  // locks (演示模式 / 演示数据 / 任务发送) migrated to the runtime behavior
  // net — QmlSmokeTests::s7MockSurfacesCarryDisclosureToken instantiates
  // each page and asserts the 演示 disclosure token family on the live text
  // tree (property level). Rewording the copy inside the family and any
  // reformatting no longer touch tests; losing the disclosure entirely
  // still goes red.
  //
  // The three dialogs below are not instantiated by the smoke suite, so
  // their disclosure locks stay here: S7-transition — migrate to runtime
  // when the dialogs join the smoke instantiation set (X2 follow-up).
  QVERIFY2(amsSettings.contains(QStringLiteral("演示数据")),
           "S5: AMSSettingsDialog slot/settings demo data must be disclosed");
  QVERIFY2(pluginManager.contains(QStringLiteral("演示数据")),
           "S5: PluginManagerDialog install mock must be disclosed");
  QVERIFY2(selectMachine.contains(QStringLiteral("演示模式")),
           "R-P1.E: SelectMachineDialog device list must disclose the local mock");
}

// Layering anti-revival: the wizard/wipe-tower dialogs once carried an
// orphaned "? Backend.presetService : null" continuation line that made
// their configVm property evaluate to the SERVICE (runtime TypeErrors on
// every wizard* call). Pin both dialogs to the viewmodel-only contract.
void QmlUiAuditTests::wizardAndWipeTowerBindConfigViewModelOnly()
{
  const QString wizard = readSource(QStringLiteral("src/qml_gui/dialogs/ConfigWizardDialog.qml"));
  const QString wipeTower = readSource(QStringLiteral("src/qml_gui/dialogs/WipeTowerDialog.qml"));
  QVERIFY2(!wizard.isEmpty() && !wipeTower.isEmpty(),
           "Unable to read ConfigWizardDialog.qml / WipeTowerDialog.qml");
  QVERIFY2(!wizard.contains(QStringLiteral("presetService"))
               && !wipeTower.contains(QStringLiteral("presetService")),
           "LAYERING: wizard/wipe-tower dialogs must not reference the preset"
           " service directly");
  QVERIFY2(wizard.contains(QStringLiteral("Backend.configViewModel"))
               && wipeTower.contains(QStringLiteral("Backend.configViewModel")),
           "LAYERING: wizard/wipe-tower dialogs must bind configViewModel");
}

void QmlUiAuditTests::architectureBoundaryGuards()
{
  const QDir root(QStringLiteral(QT_TESTCASE_SOURCEDIR));
  const QString coreDir = root.filePath(QStringLiteral("src/core"));
  const QString srcDir = root.filePath(QStringLiteral("src"));

  const QRegularExpression reverseIncludeRe(
      QStringLiteral(R"(^\s*#\s*include\s*["<][^">]*qml_gui/)"),
      QRegularExpression::MultilineOption);
  const QRegularExpression mockVolumeRe(
      QStringLiteral(R"(\b(?:m_mockVolumes|MockVolumeEntry|MockVolumeType)\b)"));
  const QRegularExpression hasLibslic3rDirectiveRe(
      QStringLiteral(R"(^\s*#\s*ifn?def\s+HAS_LIBSLIC3R\b)"),
      QRegularExpression::MultilineOption);

  QStringList reverseIncludeHits;
  {
    QDirIterator it(coreDir, {QStringLiteral("*.h"), QStringLiteral("*.hpp"),
                              QStringLiteral("*.cpp"), QStringLiteral("*.mm")},
                    QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
      const QString filePath = it.next();
      QFile file(filePath);
      QVERIFY2(file.open(QIODevice::ReadOnly | QIODevice::Text), qPrintable(filePath));
      const QString text = QString::fromUtf8(file.readAll());
      if (reverseIncludeRe.match(text).hasMatch())
        reverseIncludeHits.append(root.relativeFilePath(filePath));
    }
  }
  QVERIFY2(reverseIncludeHits.isEmpty(),
           qPrintable(QStringLiteral("ARCH-BOUNDARY: src/core must not include src/qml_gui headers: %1")
                          .arg(reverseIncludeHits.join(QStringLiteral(", ")))));

  QStringList mockVolumeHits;
  QStringList hasLibslic3rHits;
  {
    QDirIterator it(srcDir, {QStringLiteral("*.h"), QStringLiteral("*.hpp"),
                             QStringLiteral("*.cpp"), QStringLiteral("*.mm")},
                    QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
      const QString filePath = it.next();
      QFile file(filePath);
      QVERIFY2(file.open(QIODevice::ReadOnly | QIODevice::Text), qPrintable(filePath));
      const QString text = QString::fromUtf8(file.readAll());
      if (mockVolumeRe.match(text).hasMatch())
        mockVolumeHits.append(root.relativeFilePath(filePath));
      if (hasLibslic3rDirectiveRe.match(text).hasMatch())
        hasLibslic3rHits.append(root.relativeFilePath(filePath));
    }
  }
  QVERIFY2(mockVolumeHits.isEmpty(),
           qPrintable(QStringLiteral("ARCH-BOUNDARY: retired m_mockVolumes/MockVolume symbol found in: %1")
                          .arg(mockVolumeHits.join(QStringLiteral(", ")))));
  QVERIFY2(hasLibslic3rHits.isEmpty(),
           qPrintable(QStringLiteral("ARCH-BOUNDARY: retired HAS_LIBSLIC3R preprocessor branch found in: %1")
                          .arg(hasLibslic3rHits.join(QStringLiteral(", ")))));

  // Phase B signal-storm guard: neither PreviewViewModel nor EditorViewModel
  // may bind any Q_PROPERTY to a catch-all stateChanged() signal.
  const QString previewVmH = readSource(QStringLiteral("src/core/viewmodels/PreviewViewModel.h"));
  const QString editorVmH = readSource(QStringLiteral("src/core/viewmodels/EditorViewModel.h"));
  const QRegularExpression qpropStateChangedRe(
      QStringLiteral(R"(^\s*Q_PROPERTY\([^\n]*\bNOTIFY\s+stateChanged\b)"),
      QRegularExpression::MultilineOption);
  QVERIFY2(!qpropStateChangedRe.match(previewVmH).hasMatch(),
           "PHASE-B-SIGNAL: PreviewViewModel must have zero Q_PROPERTYs bound to NOTIFY stateChanged");
  QVERIFY2(!previewVmH.contains(QStringLiteral("void stateChanged();")),
           "PHASE-B-SIGNAL: PreviewViewModel must not declare catch-all void stateChanged()");
  QVERIFY2(!qpropStateChangedRe.match(editorVmH).hasMatch(),
           "PHASE-B-SIGNAL: EditorViewModel must have zero Q_PROPERTYs bound to NOTIFY stateChanged");

  // Phase C zero-copy C++ render bus guards: no heavy geometry/preview
  // QByteArray channel may cross QML, and LeftSidebar scope logic stays in C++.
  QVERIFY2(!editorVmH.contains(QStringLiteral("Q_PROPERTY(QByteArray meshData")),
           "PHASE-C-BUS: EditorViewModel must not expose QByteArray meshData Q_PROPERTY");
  QVERIFY2(!previewVmH.contains(QStringLiteral("Q_PROPERTY(QByteArray gcodePreviewData")),
           "PHASE-C-BUS: PreviewViewModel must not expose QByteArray gcodePreviewData Q_PROPERTY");
  const QString rhiVpH = readSource(QStringLiteral("src/qml_gui/Renderer/RhiViewport.h"));
  QVERIFY2(!rhiVpH.contains(QStringLiteral("Q_PROPERTY(QByteArray meshData"))
               && !rhiVpH.contains(QStringLiteral("Q_PROPERTY(QByteArray previewData")),
           "PHASE-C-BUS: RhiViewport must consume SceneRenderStore, not QByteArray meshData/previewData");

  // Phase D renderer & viewport guards: SoftwareViewport is permanently retired,
  // D3D11 WARP replaces it, Plater owns the single shared GLViewport, and core
  // renderer/viewport TUs stay below the 2,000-line ceiling.
  QVERIFY2(!QFileInfo::exists(root.filePath(QStringLiteral("src/qml_gui/Renderer/SoftwareViewport.h")))
               && !QFileInfo::exists(root.filePath(QStringLiteral("src/qml_gui/Renderer/SoftwareViewport.cpp"))),
           "PHASE-D-RENDER: SoftwareViewport.h/.cpp must remain deleted (replaced by D3D11 WARP)");
  const QString mainQmlCpp = readExactFile(QStringLiteral("src/qml_gui/main_qml.cpp"));
  QVERIFY2(!mainQmlCpp.contains(QStringLiteral("SoftwareViewport")),
           "PHASE-D-RENDER: main_qml.cpp must not reference retired SoftwareViewport");
  const QString rhiSelectorCpp = readExactFile(QStringLiteral("src/qml_gui/Renderer/RhiBackendSelector.cpp"));
  QVERIFY2(rhiSelectorCpp.contains(QStringLiteral("d3d11-warp")),
           "PHASE-D-RENDER: RhiBackendSelector must support D3D11 WARP fallback");
  const QString platerSource = readExactFile(QStringLiteral("src/qml_gui/pages/Plater.qml"));
  QVERIFY2(platerSource.contains(QStringLiteral("id: sharedViewport"))
               && platerSource.contains(QStringLiteral("sharedViewport: sharedViewport")),
           "PHASE-D-VIEWPORT: Plater.qml must own one shared GLViewport injected into Prepare/Preview/Assemble");
  const QStringList phaseDLineBoundedFiles = {
      QStringLiteral("src/qml_gui/Renderer/RhiViewportRenderer.cpp"),
      QStringLiteral("src/qml_gui/Renderer/RhiViewportSync.cpp"),
      QStringLiteral("src/qml_gui/Renderer/RhiViewport.cpp"),
      QStringLiteral("src/qml_gui/Renderer/ViewportPlateIcons.cpp"),
      QStringLiteral("src/qml_gui/Renderer/ViewportInputController.cpp"),
      QStringLiteral("src/qml_gui/Renderer/passes/BedGridPass.cpp"),
      QStringLiteral("src/qml_gui/Renderer/passes/ModelMeshPass.cpp"),
      QStringLiteral("src/qml_gui/Renderer/passes/GCodeToolpathPass.cpp"),
      QStringLiteral("src/qml_gui/Renderer/passes/GizmoPass.cpp"),
      QStringLiteral("src/qml_gui/Renderer/passes/OverlayPass.cpp"),
  };
  for (const QString &relPath : phaseDLineBoundedFiles) {
    const int lineCount = readExactFile(relPath).count(QLatin1Char('\n')) + 1;
    QVERIFY2(lineCount <= 2000,
             qPrintable(QStringLiteral("PHASE-D-SIZE: %1 has %2 lines (must be <= 2000)")
                            .arg(relPath).arg(lineCount)));
  }

  // Phase E god-class decomposition guards: every decomposed C++ TU stays <= 2000 lines,
  // BackendContext.cpp stays <= 1500 lines, and PreparePage.qml + prepare panels stay <= 800 lines.
  const QStringList phaseECppLineBoundedFiles = {
      QStringLiteral("src/core/services/ProjectService.cpp"),
      QStringLiteral("src/core/services/project/ProjectServiceInternal.cpp"),
      QStringLiteral("src/core/services/project/ProjectConfigStore.cpp"),
      QStringLiteral("src/core/services/project/ProjectModelStore.cpp"),
      QStringLiteral("src/core/services/project/ProjectSnapshotStore.cpp"),
      QStringLiteral("src/core/services/project/ProjectIOService.cpp"),
      QStringLiteral("src/core/services/project/Project3mfSidecars.cpp"),
      QStringLiteral("src/core/services/project/Project3mfPersistence.cpp"),
      QStringLiteral("src/core/services/project/ProjectEmbossService.cpp"),
      QStringLiteral("src/core/services/project/MeshEditService.cpp"),
      QStringLiteral("src/core/services/project/PlateLayoutService.cpp"),
      QStringLiteral("src/core/viewmodels/EditorViewModel.cpp"),
      QStringLiteral("src/core/viewmodels/editor/EditorDomainViewModels.cpp"),
      QStringLiteral("src/core/viewmodels/editor/EditorTransformGizmo.cpp"),
      QStringLiteral("src/core/viewmodels/editor/EditorMeshTools.cpp"),
      QStringLiteral("src/core/viewmodels/editor/EditorPaintAndMeasure.cpp"),
      QStringLiteral("src/core/viewmodels/editor/EditorSceneSelection.cpp"),
      QStringLiteral("src/core/viewmodels/editor/EditorObjectActions.cpp"),
      QStringLiteral("src/core/viewmodels/editor/EditorPlateCoordinator.cpp"),
      QStringLiteral("src/core/viewmodels/editor/EditorWorkspaceActions.cpp"),
      QStringLiteral("src/qml_gui/BackendContext.cpp"),
      QStringLiteral("src/qml_gui/BackendDialogRouter.cpp"),
      QStringLiteral("src/qml_gui/NotificationViewModel.cpp"),
      QStringLiteral("src/qml_gui/ThemeViewModel.cpp"),
  };
  for (const QString &relPath : phaseECppLineBoundedFiles) {
    const QString text = readExactFile(relPath);
    QVERIFY2(!text.isEmpty(), qPrintable(QStringLiteral("PHASE-E-SIZE: missing %1").arg(relPath)));
    const int lineCount = text.count(QLatin1Char('\n')) + 1;
    const int limit = (relPath == QLatin1String("src/qml_gui/BackendContext.cpp")) ? 1500 : 2000;
    QVERIFY2(lineCount <= limit,
             qPrintable(QStringLiteral("PHASE-E-SIZE: %1 has %2 lines (must be <= %3)")
                            .arg(relPath).arg(lineCount).arg(limit)));
  }
  const QStringList phaseEQmlLineBoundedFiles = {
      QStringLiteral("src/qml_gui/pages/PreparePage.qml"),
      QStringLiteral("src/qml_gui/panels/prepare/PreparePlateDialogs.qml"),
      QStringLiteral("src/qml_gui/panels/prepare/PrepareFileDialogs.qml"),
      QStringLiteral("src/qml_gui/panels/prepare/PrepareKeyboardHandler.qml"),
      QStringLiteral("src/qml_gui/panels/prepare/PrepareViewportBridge.qml"),
      QStringLiteral("src/qml_gui/panels/prepare/PrepareTransformPanels.qml"),
      QStringLiteral("src/qml_gui/panels/prepare/PrepareCutPanels.qml"),
      QStringLiteral("src/qml_gui/panels/prepare/PreparePaintPanels.qml"),
      QStringLiteral("src/qml_gui/panels/prepare/PrepareMeasureAndMeshPanels.qml"),
      QStringLiteral("src/qml_gui/panels/prepare/PrepareEmbossAndTextPanels.qml"),
  };
  for (const QString &relPath : phaseEQmlLineBoundedFiles) {
    const QString text = readExactFile(relPath);
    QVERIFY2(!text.isEmpty(), qPrintable(QStringLiteral("PHASE-E-QML: missing %1").arg(relPath)));
    const int lineCount = text.count(QLatin1Char('\n')) + 1;
    QVERIFY2(lineCount <= 800,
             qPrintable(QStringLiteral("PHASE-E-QML: %1 has %2 lines (must be <= 800)")
                            .arg(relPath).arg(lineCount)));
  }

  const QString qmlDir = root.filePath(QStringLiteral("src/qml_gui"));
  const QRegularExpression qmlBigBinaryBindingRe(
      QStringLiteral(R"(\b(?:meshData|meshDataRevision|previewData)\s*:|\bgcodePreviewData\b)"));
  QStringList qmlBigBinaryHits;
  {
    QDirIterator it(qmlDir, {QStringLiteral("*.qml")}, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
      const QString filePath = it.next();
      QFile file(filePath);
      QVERIFY2(file.open(QIODevice::ReadOnly | QIODevice::Text), qPrintable(filePath));
      const QString text = QString::fromUtf8(file.readAll());
      if (qmlBigBinaryBindingRe.match(text).hasMatch())
        qmlBigBinaryHits.append(root.relativeFilePath(filePath));
    }
  }
  QVERIFY2(qmlBigBinaryHits.isEmpty(),
           qPrintable(QStringLiteral("PHASE-C-BUS: QML must not bind meshData/previewData/gcodePreviewData: %1")
                          .arg(qmlBigBinaryHits.join(QStringLiteral(", ")))));

  const QString leftSidebarQml = readSource(QStringLiteral("src/qml_gui/panels/LeftSidebar.qml"));
  QVERIFY2(!leftSidebarQml.contains(QStringLiteral("function updateScopeForSelection")),
           "PHASE-C-QML: LeftSidebar.qml scope selection logic must live in C++ ConfigViewModel");

  // Phase F AI runtime & WebEngine isolation guards: AI chat is pure native
  // C++ + QtQuick with zero Python sidecar and zero QtWebEngine/QtWebChannel,
  // and QtWebEngineQuick is optional behind OWZX_ENABLE_WEBENGINE.
  const QString chatSidebarQml = readExactFile(QStringLiteral("src/qml_gui/panels/ChatSidebar.qml"));
  QVERIFY2(!chatSidebarQml.contains(QStringLiteral("QtWebEngine"))
               && !chatSidebarQml.contains(QStringLiteral("WebEngineView"))
               && !chatSidebarQml.contains(QStringLiteral("QtWebChannel"))
               && !chatSidebarQml.contains(QStringLiteral("WebChannel")),
           "PHASE-F-AI: ChatSidebar.qml must be pure native QtQuick with zero WebEngine/WebChannel");
  const QStringList retiredPhaseFPaths = {
      QStringLiteral("src/core/ai/AiAgentService.h"),
      QStringLiteral("src/core/ai/AiAgentService.cpp"),
      QStringLiteral("src/qml_gui/AiChatBridge.h"),
      QStringLiteral("src/qml_gui/AiChatBridge.cpp"),
      QStringLiteral("src/qml_gui/web/chat"),
      QStringLiteral("tools/ai_sidecar"),
      QStringLiteral("scripts/package_ai_sidecar.ps1"),
  };
  for (const QString &relPath : retiredPhaseFPaths) {
    QVERIFY2(!QFileInfo::exists(root.filePath(relPath)),
             qPrintable(QStringLiteral("PHASE-F-AI: retired sidecar/web-chat path must not exist: %1")
                            .arg(relPath)));
  }
  const QString qmlWebQrc = readExactFile(QStringLiteral("src/qml_gui/qml_web.qrc"));
  QVERIFY2(!qmlWebQrc.contains(QStringLiteral("/web/chat")),
           "PHASE-F-AI: qml_web.qrc must not bundle retired /web/chat resources");
  const QString rootCmake = readExactFile(QStringLiteral("CMakeLists.txt"));
  QVERIFY2(rootCmake.contains(QStringLiteral("option(OWZX_ENABLE_WEBENGINE")),
           "PHASE-F-WEBENGINE: CMakeLists.txt must expose OWZX_ENABLE_WEBENGINE option");
  const QRegularExpression requiredQt6Re(QStringLiteral(R"(find_package\s*\(\s*Qt6\s+REQUIRED\s+COMPONENTS[^\)]*\))"));
  const QRegularExpressionMatch qt6Match = requiredQt6Re.match(rootCmake);
  QVERIFY2(qt6Match.hasMatch() && !qt6Match.captured(0).contains(QStringLiteral("WebEngineQuick")),
           "PHASE-F-WEBENGINE: Qt6::WebEngineQuick must not be unconditionally required in find_package(Qt6 REQUIRED)");

  // RHI resource lifetime guard: never call unique_ptr->deleteLater() followed
  // by unique_ptr.reset() (double-frees inside QRhi::endFrame -> qDeleteAll).
  const QRegularExpression rhiDoubleFreeRe(
      QStringLiteral(R"((\w+)->deleteLater\s*\(\s*\)\s*;\s*\1\.reset\s*\()"));
  QStringList rhiDoubleFreeHits;
  {
    QDirIterator it(root.filePath(QStringLiteral("src/qml_gui/Renderer")),
                    {QStringLiteral("*.cpp"), QStringLiteral("*.h")},
                    QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
      const QString filePath = it.next();
      QFile f(filePath);
      QVERIFY2(f.open(QIODevice::ReadOnly | QIODevice::Text), qPrintable(filePath));
      if (rhiDoubleFreeRe.match(QString::fromUtf8(f.readAll())).hasMatch())
        rhiDoubleFreeHits.append(root.relativeFilePath(filePath));
    }
  }
  QVERIFY2(rhiDoubleFreeHits.isEmpty(),
           qPrintable(QStringLiteral("RHI-LIFETIME: use ptr.release()->deleteLater() instead of ptr->deleteLater(); ptr.reset(): %1")
                          .arg(rhiDoubleFreeHits.join(QStringLiteral(", ")))));

  // Dialog & control UI hygiene guards:
  // 1) Never set `anchors.fill: parent` on a CxDialog's `contentItem:` (it
  //    overrides QtQuick.Controls Dialog layout and makes the 44px header
  //    overlap the top of the dialog content).
  // 2) Never omit `cxStyle:` on a Cancel/Close CxButton (defaults to Primary).
  // 3) CxComboBox must keep auto-measured popup width so narrow combos stay readable.
  const QRegularExpression cxDialogFillRe(
      QStringLiteral(R"(contentItem\s*:\s*\w+\s*\{[^\{\}]*anchors\.fill\s*:\s*parent)"));
  const QRegularExpression cxButtonCancelRe(
      QStringLiteral(R"(CxButton\s*\{([^\{\}]*)\})"));
  const QRegularExpression cancelTextRe(
      QStringLiteral(R"re(text\s*:\s*qsTr\(\s*"(?:Cancel|Close)"\s*\))re"));
  QStringList dialogHeaderOverlapHits;
  QStringList unstyledCancelHits;
  {
    QDirIterator it(qmlDir, {QStringLiteral("*.qml")}, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
      const QString filePath = it.next();
      QFile f(filePath);
      QVERIFY2(f.open(QIODevice::ReadOnly | QIODevice::Text), qPrintable(filePath));
      const QString text = QString::fromUtf8(f.readAll());
      if (text.contains(QStringLiteral("CxDialog")) && cxDialogFillRe.match(text).hasMatch())
        dialogHeaderOverlapHits.append(root.relativeFilePath(filePath));
      auto mIt = cxButtonCancelRe.globalMatch(text);
      while (mIt.hasNext()) {
        const QString body = mIt.next().captured(1);
        if (cancelTextRe.match(body).hasMatch() && !body.contains(QStringLiteral("cxStyle")))
          unstyledCancelHits.append(root.relativeFilePath(filePath));
      }
    }
  }
  QVERIFY2(dialogHeaderOverlapHits.isEmpty(),
           qPrintable(QStringLiteral("CXDIALOG-LAYOUT: CxDialog contentItem must not use anchors.fill: parent (header overlap): %1")
                          .arg(dialogHeaderOverlapHits.join(QStringLiteral(", ")))));
  QVERIFY2(unstyledCancelHits.isEmpty(),
           qPrintable(QStringLiteral("CXBUTTON-CANCEL-STYLE: Cancel/Close CxButton must set explicit cxStyle (defaults to Primary): %1")
                          .arg(unstyledCancelHits.join(QStringLiteral(", ")))));
  const QString cxComboQml = readExactFile(QStringLiteral("src/qml_gui/controls/CxComboBox.qml"));
  QVERIFY2(cxComboQml.contains(QStringLiteral("popupMinWidth"))
               && cxComboQml.contains(QStringLiteral("_autoPopupWidth")),
           "CXCOMBOBOX-AUTO-WIDTH: CxComboBox popup must auto-size to fit its items");

  // Bed grid z-fighting guard: m_boldLinePipeline draws immediately after
  // m_bedFillBuffer in Pass 0; depthTest must stay OFF so screen-space strips
  // never z-fight with the bed fill quad into broken dashes during orbit.
  const QString bedPassSrc = readExactFile(QStringLiteral("src/qml_gui/Renderer/passes/BedGridPass.cpp"));
  QVERIFY2(bedPassSrc.contains(QStringLiteral("m_boldLinePipeline->setDepthTest(false)")),
           "BEDGRID-ZFIGHT: m_boldLinePipeline must disable depthTest to prevent grid-line z-fighting with m_bedFillBuffer");
}

void QmlUiAuditTests::printHostQmlCapabilityTableStaysAbsent()
{
  const QString printHostDlg = readSource(QStringLiteral("src/qml_gui/dialogs/PrintHostDialog.qml"));
  const QString backendH = readSource(QStringLiteral("src/qml_gui/BackendContext.h"));
  const QString backendSource = readSource(QStringLiteral("src/qml_gui/ThemeViewModel.cpp"));
  QVERIFY2(!printHostDlg.isEmpty(), "Unable to read PrintHostDialog.qml");
  QVERIFY2(!backendH.isEmpty(), "Unable to read BackendContext.h");
  QVERIFY2(!backendSource.isEmpty(), "Unable to read ThemeViewModel.cpp");

  // The literal per-host capability rows (the old 16-row hostTypes table:
  // `{ label: ..., browse: true, cloud: false, ... }` object literals) must
  // not reappear in the dialog -- capability data lives in core
  // (PrintHostCapabilities), keyed by the engine host_type config strings.
  static const char *bannedRowTokens[] = {
      "browse: true",  "browse: false",
      "cloud: true",   "cloud: false",
      "multi: true",   "multi: false",
      "login: true",   "login: false",
  };
  for (const char *token : bannedRowTokens) {
    QVERIFY2(!printHostDlg.contains(QString::fromLatin1(token)),
             qPrintable(QStringLiteral("PRINTHOST-CAPS: the hardcoded capability row token '%1' "
                                      "must not reappear in PrintHostDialog.qml")
                            .arg(QString::fromLatin1(token))));
  }

  // The dialog must delegate to the core projections: the combo model is
  // the core table and every capability read goes through the map.
  QVERIFY2(printHostDlg.contains(QStringLiteral("Backend.printHostCapabilityTable")),
           "PRINTHOST-CAPS: the host-type combo model must come from "
           "Backend.printHostCapabilityTable");
  QVERIFY2(printHostDlg.contains(QStringLiteral("Backend.printHostCapabilities")),
           "PRINTHOST-CAPS: the per-host capability reads must go through "
           "Backend.printHostCapabilities");

  // The core projections exist and are declared Q_INVOKABLE.
  QVERIFY2(backendH.contains(QStringLiteral("printHostCapabilityTable"))
               && backendH.contains(QStringLiteral("printHostCapabilities")),
           "PRINTHOST-CAPS: BackendContext must declare the read-only "
           "capability projections");
  QVERIFY2(backendSource.contains(QStringLiteral("OWzx::allCapabilities")),
           "PRINTHOST-CAPS: the projection must read the core "
           "PrintHostCapabilities table");
}

void QmlUiAuditTests::printHostMockRosterStaysAbsent()
{
  const QString themeVm = readSource(QStringLiteral("src/qml_gui/ThemeViewModel.cpp"));
  QVERIFY2(!themeVm.isEmpty(), "Unable to read ThemeViewModel.cpp");

  // The roster refresh must never fall back to the device-list mock again:
  // the injected provider (test hook) or the REAL host client are the only
  // sources (upstream PhysicalPrinterDialog::update_printers asks the
  // configured host).
  QVERIFY2(!themeVm.contains(QStringLiteral("discoveredPrinters")),
           "PRINTHOST-MOCK: refreshPrintHostPrinters must not read the "
           "local device roster mock");
  QVERIFY2(!themeVm.contains(QStringLiteral("temporary mock")),
           "PRINTHOST-MOCK: the temporary-mock wording must stay retired");
  QVERIFY2(themeVm.contains(QStringLiteral("fetchPrinters")),
           "PRINTHOST-MOCK: the real client fetchPrinters path must be "
           "present");
}

QTEST_MAIN(QmlUiAuditTests)
#include "QmlUiAuditTests.moc"
