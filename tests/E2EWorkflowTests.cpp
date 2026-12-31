// E2EWorkflowTests — Phase 55-04 additions.
//
// AUTOMOC caveat (v3.0 retrospective, see ViewModelSmokeTests CMake comment):
// single-file QtTest with cpp-internal Q_OBJECT has weak moc dependency
// tracking. After adding a new private slot here, re-run cmake configure (the
// canonical verify script does this) or delete
//   build/E2EWorkflowTests_autogen/timestamp
// before rebuilding, otherwise the new slot silently does not execute.
#include <QSignalSpy>
#include <QCryptographicHash>
#include <QBuffer>
#include <QDir>
#include <QDateTime>
#include <QEventLoop>
#include <QImage>
#include <QRectF>
#include <QRegularExpression>
#include <QSet>
#include <QStorageInfo>
#include <QDirIterator>
#include <QFileInfo>
#include <QTemporaryFile>
#include <QTemporaryDir>
#include <QTranslator>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>
#include <QtTest>

#ifdef HAS_LIBSLIC3R
#include <libslic3r/FilamentMixer.hpp>
#include <libslic3r/Fill/Fill.hpp>
#include <libslic3r/Fill/FillBase.hpp>
#include <libslic3r/Layer.hpp>
#include <tbb/global_control.h>
#include <libslic3r/Model.hpp>
#include <libslic3r/Print.hpp>
#include <libslic3r/TriangleMeshSlicer.hpp>
#include <libslic3r/Exception.hpp>
#include <libslic3r/ExPolygon.hpp>
#include <libslic3r/MultiMaterialSegmentation.hpp>
#include <libslic3r/GCodeReader.hpp>
#include <libslic3r/TriangleSelector.hpp>
#include <libslic3r/ShortEdgeCollapse.hpp>
#include <libslic3r/TriangleSetSampling.hpp>
#include "../third_party/OrcaSlicer/tests/filament_group/fg_test_evaluator.hpp"
#include <libslic3r/GCode/SeamPlacer.hpp>
#include <libslic3r/Flow.hpp>
#include <libslic3r/miniz_extension.hpp>  // multi-nozzle batch A: slice_info.config zip read
#endif
#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <cstring>

#include "IsolatedTestProfile.h"
#include "core/services/GCodeExportService.h"
#include "core/services/FilamentLedger.h"
#include "core/services/PresetService.h"
#include "core/services/ProjectService.h"
#include "core/services/SliceArtifactExtractor.h"
#include "core/services/SliceConfigBuilder.h"
#include "core/services/CalibrationService.h"
#include "core/services/VfaPlan.h"
#include "core/viewmodels/CalibrationViewModel.h"
#include "core/services/SliceService.h"
#include "core/services/PreviewRenderPackage.h"
#include "core/services/UndoRedoManager.h"
#include "core/services/TextureDisplacementService.h"  // B5-A: texture layer stack + async bake
#include "core/viewmodels/ConfigViewModel.h"
#include "core/viewmodels/SettingsViewModel.h"
#include "core/viewmodels/EditorViewModel.h"
#include "core/viewmodels/PreviewViewModel.h"
#include "qml_gui/BackendContext.h"
#include "core/model/ConfigOptionModel.h"
#include "core/services/project/PrimitiveGeometry.h"
#include "core/util/PrintableArea.h"
#ifdef HAS_LIBSLIC3R
#include <libslic3r/TriangleMesh.hpp>
#include <libslic3r_version.h>
#endif

namespace
{
  // Use OrcaSlicer's Prusa.stl fixture instead of the tiny hotend.stl fixture.
  // The former hotend fixture can sit outside the default bed and trigger
  // "Objects could not fit on the bed; bed_idx==-1" in GUI-path arrange code.
  // Prusa.stl matches the successful CLI regression path and keeps E2E slicing deterministic.
  static const QString kStlPath = QDir::cleanPath(
      QStringLiteral(QT_TESTCASE_SOURCEDIR) +
      QStringLiteral("/third_party/OrcaSlicer/tests/data/test_3mf/Prusa.stl"));
  // Keep the multi-material fixture owned by this repository rather than the
  // local state of the optional OrcaSlicer submodule.
  static const QString k3mfPath = QDir::cleanPath(
      QStringLiteral(QT_TESTCASE_SOURCEDIR) +
      QStringLiteral("/tests/data/multi_material_fixture.3mf"));
  static const QString kObjPath = QDir::cleanPath(
      QStringLiteral(QT_TESTCASE_SOURCEDIR) +
      QStringLiteral("/third_party/OrcaSlicer/tests/data/20mm_cube.obj"));

  int gcv1SegmentCount(const QByteArray &payload)
  {
    if (!payload.startsWith("GCV1") || payload.size() < 8)
      return -1;
    int count = 0;
    std::memcpy(&count, payload.constData() + 4, sizeof(count));
    return count;
  }

  QStringList recursiveFixtureMatches(const QString &root, const QStringList &patterns)
  {
    QStringList matches;
    QDirIterator it(root, patterns, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext())
    {
      const QString path = QDir::toNativeSeparators(it.next());
      // Phase 197 (FEAT-02) ships upstream calibration tower models under
      // assets/calib/ (vfa.drc, SpeedTestStructure.drc, etc.).
      // These are slice-input geometry, not import-format test fixtures, so
      // exclude the calib asset directory from the import-coverage scan.
      // v5.12: the 0632bae8 submodule baseline also ships calib geometry under
      // third_party/OrcaSlicer/resources/calib/ (e.g. volumetric_speed/) and
      // resources under third_party in general are upstream's, not our
      // fixtures -- exclude the whole third_party subtree.
      if (path.contains(QStringLiteral("assets\\calib")) ||
          path.contains(QStringLiteral("assets/calib")) ||
          path.contains(QStringLiteral("third_party\\")) ||
          path.contains(QStringLiteral("third_party/")))
        continue;
      matches.append(path);
    }
    matches.sort(Qt::CaseInsensitive);
    return matches;
  }

#ifdef HAS_LIBSLIC3R
  bool rewrite3mfEntry(const QString &sourcePath, const QString &destPath,
                       const char *entryName, const QByteArray &payload)
  {
    mz_zip_archive source{};
    if (!Slic3r::open_zip_reader(&source, QDir::toNativeSeparators(sourcePath).toStdString()))
      return false;
    QFile output(destPath);
    if (!output.open(QIODevice::WriteOnly | QIODevice::Truncate))
    {
      Slic3r::close_zip_reader(&source);
      return false;
    }
    mz_zip_archive target{};
    target.m_pIO_opaque = &output;
    target.m_pWrite = [](void *opaque, mz_uint64 offset, const void *data, size_t size) -> size_t {
      auto &file = *static_cast<QFile *>(opaque);
      if (file.pos() != qint64(offset) && !file.seek(qint64(offset)))
        return 0;
      return file.write(static_cast<const char *>(data), qint64(size)) == qint64(size) ? size : 0;
    };
    if (!mz_zip_writer_init_v2(&target, 0, mz_zip_is_zip64(&source) ? MZ_ZIP_FLAG_WRITE_ZIP64 : 0))
    {
      Slic3r::close_zip_reader(&source);
      return false;
    }
    bool ok = true;
    const int replaced = mz_zip_reader_locate_file(&source, entryName, nullptr, 0);
    const mz_uint count = mz_zip_reader_get_num_files(&source);
    for (mz_uint index = 0; ok && index < count; ++index)
    {
      if (int(index) != replaced)
        ok = mz_zip_writer_add_from_zip_reader(&target, &source, index) != 0;
    }
    if (ok)
      ok = mz_zip_writer_add_mem(&target, entryName, payload.constData(),
                                 size_t(payload.size()), MZ_DEFAULT_COMPRESSION) != 0;
    if (ok)
      ok = mz_zip_writer_finalize_archive(&target) != 0;
    mz_zip_writer_end(&target);
    Slic3r::close_zip_reader(&source);
    output.close();
    return ok;
  }
#endif
}

// Q12: once the initTestCase environment probe has passed (slicing engine
// compiled in + fixture model present), a slice failure is a pipeline failure
// and MUST fail the test. The previous QSKIP-on-slice-failure pattern absorbed
// the failure signal, making "environment lacks config" and "pipeline broken"
// indistinguishable. A macro (not a helper function) so QVERIFY2's early
// return escapes the *test function*, not a helper; the failure reason is the
// most recent sliceFailed payload so seeded/restart flows report their own
// failure, not an earlier cancellation's.
#define E2E_REQUIRE_SLICE_SUCCEEDED(context, finishedSpy, failedSpy)          \
  QVERIFY2((finishedSpy).count() > 0,                                        \
           qPrintable(QStringLiteral("slice must succeed when slicing "       \
                                     "prerequisites are present (%1), "      \
                                     "failed: %2")                            \
                          .arg(context,                                       \
                               (failedSpy).isEmpty()                          \
                                   ? QStringLiteral("no failure reason emitted") \
                                   : (failedSpy).last().at(0).toString())))

struct PreciseSeamSliceOutcome
{
  bool ok = false;
  QString failReason;
  QString gcode;
};

class E2EWorkflowTests final : public QObject
{
  Q_OBJECT

private slots:
  void initTestCase();
  void cleanupTestCase();
  void calibrationTowerRefusesBusyProjectAndCancelsPendingLoad();
  void flowRateCoarseThenFineWithoutClearingPlate_data();
  void flowRateCoarseThenFineWithoutClearingPlate();
  void flowRateFineKeepsCoarseFilament();
  void volumetricTowerUsesPhysicalFlow_data();
  void volumetricTowerUsesPhysicalFlow();
  void pressureAdvancePatternCancelAndRetry_data();
  void pressureAdvancePatternCancelAndRetry();
  void pressureAdvancePatternSlicesKlipperWalls_data();
  void pressureAdvancePatternSlicesKlipperWalls();
  void pressureAdvanceTowerSlicesKlipperBands();
  void vfaTowerSlicesSpeedBands();
  void motionCalibrationTowerSweeps_data();
  void motionCalibrationTowerSweeps();
  void temperatureTowerUsesDescendingBands_data();
  void temperatureTowerUsesDescendingBands();
  void beltTemperatureOverhangUsesEmbossedZones();
  void retractionTowerSlicesWithIsolatedOverrides_data();
  void retractionTowerSlicesWithIsolatedOverrides();
  void test_config_injection_applies_preset_values();
  void userPrintOverridesSurviveStartupAndSlice();
  void projectGeneratorUsesImportedVersion();
  void sharedPartSourceFrames_data();
  void sharedPartSourceFrames();
  void filamentLedgerKeepsUnitsAndTotals();
  void factorySparseCr10ProjectRecomputesDefaultsAndSlices300x300x400();
  void embeddedProjectPresetInheritsSameCategoryParentAndSlices();
  void factoryProjectSelectionSourceOrderAndSettingsIsolation();
  void filamentColourDecodesAliasAndCoStringsWithoutSlotShift();
  void test_absolute_and_percent_line_widths();
  void test_printable_area_resolution_preserves_valid_overrides();
  void test_printable_area_reaches_gcode_in_millimeters_data();
  void test_printable_area_reaches_gcode_in_millimeters();
  void test_import_format_coverage_matrix_real_fixtures();
  void durationMatchesExportedWholeSeconds();
  void test_slice_produces_gcode_file();
  void test_slice_results_propagate_to_editor_vm();
  void test_export_gcode_to_path();
  void test_export_gcode_rejects_unsafe_targets();
  // Batch 4A (gcode export parity): embedded plate thumbnails, filename_format
  // placeholder resolution and post_process script execution on the exported file.
  void test_gcode_export_embeds_thumbnails_and_filename_format();
  void test_gcode_export_runs_post_process_scripts();
  void test_local_import_slice_preview_export_workflow();
  void test_preview_receives_gcode_data();
  void test_backend_switches_to_preview_after_slice();
  void automaticSliceDoesNotBlockEditing();
  void automaticSlicePlateScope();
  void automaticSliceLifecycle();
  void automaticSliceEditsAndCancellation();
  void test_preview_parser_handles_extrusion_modes_and_travel_filter();
  void test_preview_parser_handles_orca_metadata_view_modes_and_ticks();
  void test_preview_parser_ignores_z_hop_travel_as_layer();
  void test_model_change_invalidates_slice_result();
  void test_slice_affecting_bed_change_marks_current_result_stale();
  void test_import_invalidates_slice_output_and_preview_payload();
  void test_previous_gcode_reuse_marks_reused_result_and_refreshes_preview();
  void crowdedTreeSupportIsIndependentOfWorkerCount();
  void classicWallsAndFillPreserveSteppedHoles();
  void equalGridAnchorsKeepCompatibleOrder();
  void nozzleAssignmentReplaysLargeFlushSearch();
  void seamVisibilityFaceOrder();
  void seamVisibilityBvhPreservesNearDegenerateHits();
  void seamVisibilityIgnoresSinglePartOrigin();
  // v2.5.3 precise seam (B3): a PRECISE_SEAM_CENTER modifier really shifts
  // the engine seam into the modifier footprint (real SeamPlacer), and a
  // center-hugging modifier that never reaches a perimeter surfaces the
  // upstream non-critical warning.
  void test_precise_seam_modifier_shifts_seam();
  // v2.5.3 adaptive density infill (B1): a real v2.5.3 engine slice with
  // gyroid 30% adaptive-Disabled vs distance_warp (interior density 5%)
  // produces measurably different Sparse-infill extrusion — the adaptive
  // grading actually reaches the toolpath.
  void test_adaptive_infill_slice_changes_sparse_infill_extrusion();
  // v2.5.3 collision volumes (B2): a real slice with a bed_exclude_volumes
  // prism covering the model surfaces the engine's CRITICAL path-conflict
  // warning through SliceService::sliceStepWarning, while the same slice
  // without volumes stays warning-free.
  void test_collision_volume_slice_surfaces_engine_warning();
  void test_variable_layer_height_adaptive_changes_gcode();
  // v2.5.3 texture displacement (B5-A): async bake of a checkerboard
  // heightmap on a 20mm cube genuinely displaces the surface (triangle count
  // + vertex extents change), undo restores the exact pre-bake mesh and redo
  // re-applies the relief, and the baked displaced mesh slices cleanly into
  // valid G-code.
  void test_texture_displacement_bake_displaces_undoes_and_slices();
  void test_preview_rebuilds_on_active_result_switch_without_slice_finished();
  void test_cancelled_slice_clears_active_result_and_blocks_preview_export();
  // PLATE-PRINT-LIFECYCLE (batch 2): persistent per-plate Print lifecycle.
  void test_persistent_print_reused_on_same_plate_reslice();
  void test_plate_deletion_releases_persistent_print_entry();
  void test_cancelled_slice_restart_rebuilds_persistent_print();
  void test_slice_all_stores_outputs_for_printable_unlocked_plates_only();
  void test_export_all_plates_content_failure_and_cross_volume();
  void test_gcode_batch_export_service_failure_semantics();
  // Multi-nozzle batch A: a real 2-extruder mixed-nozzle (0.4 + 0.6 mm)
  // slice whose .gcode.3mf export carries the upstream per-nozzle
  // Metadata/slice_info.config metadata (<filament group_id/nozzle_diameter/
  // volume_type> + one <nozzle/> tag per active nozzle group).
  void invalidHeightsFailBeforePrintApply_data();
  void invalidHeightsFailBeforePrintApply();
  void test_multiNozzleSliceExportsGcode3mfNozzleMetadata();
  // Phase 55-04 (GCODE-01/05): no-placeholder real-data path, reslice/export/
  // page-switch/slice-failed/slice-result-cleared/plate-switch-invalid
  // payload-survival and reset invariants.
  void previewReceivesRealGcodeAfterLiveSliceNoPlaceholder();
  void sliceFailedClearsPreviewState();
  void sliceResultClearedClearsPreviewState();
  void plateSwitchToInvalidClearsPreviewState();
  void resliceRebuildsGcodePreviewDataWithDifferentBytes();
  void exportWhilePreviewVisibleLeavesGcodePreviewDataIntact();
  void pageSwitchPreparePreviewPreservesGcodePreviewData();
  // Phase 56-01: Wave 0 RED test scaffolds for SETTINGS-07.
  void testSettingsEditInvalidatesSlice();
  void testDirtyOverridesPersistAcrossProjectSaveRestore();

  // 5.2 batch C (4.3 cross-volume end-to-end): real MODEL_PART +
  // PARAMETER_MODIFIER + NEGATIVE_VOLUME volumes through the real
  // ProjectService -> SliceService -> G-code -> PreviewRenderPackage
  // pipeline.
  // A negative cylinder drilled through the cube must remove material: the
  // slice is strictly smaller than the solid baseline and the drilled core
  // carries zero extrusion.
  void crossVolumeSliceNegativeSubtractsMaterial();
  // An overlapping PARAMETER_MODIFIER with extruder 2 must reach the G-code:
  // a tool change appears and the second extruder carries real extrusion
  // length (the modifier's per-volume config override).
  void crossVolumeModifierChangesExtruderAndParams();
  // v2.5.3 B4 (混色): an object assigned to a 2-component virtual mixed slot
  // (50/50, sublayer splitting on AND off) really slices through the v2.5.3
  // ToolOrdering::resolve_mixed: the generated G-code carries only physical
  // tools T0/T1 (both extrude; the virtual id never appears) and the real
  // preview package parses it with zero errors. The extractor surfaces the
  // used mixed slots (used_mixed_filaments).
  void mixedFilamentSliceResolvesPhysicalTools();
  void mixedSublayerSettingsRoundTrip();
  void mixedSublayerDeposits_data();
  void mixedSublayerDeposits();
  void mixedSublayerInterleavedObjects();
  void mixedSublayerPerPartAndVariableHeight();
  void paintedRegionErrorsTranslated();
  void randomInfillRotationReplaysLayerOrder();
  void meshEdgeIdsMatchOriginalPairing();
  void denseObliqueCutSealsBothHalvesAndKeepsHole();
  void sliceIntersectionRoundsHalfUnitAfterSeparateMultiply();
  void mixedSublayerFailureAndRecovery();
  void mixedSublayerPlateIsolation();
  void mixedSublayerGradientWarning();
  void mixedSublayerProcessGuards();
  void mixedSublayerManualChanges_data();
  void mixedSublayerManualChanges();
  void primeTowerAutoFitOnCompactBed();
  // Per-volume translate/rotate/scale through the real EditorViewModel
  // setters plus structural volume delete/add: every step restores the
  // exact per-volume state under undo and redo.
  void crossVolumeTransformUndoRedoRoundTrip();
  // Save a multi-volume project to .3mf, reload it into a fresh
  // ProjectService, verify every volume's type/name/transform/extruder
  // survived, and prove the reslice is byte-stable per layer.
  void crossVolume3mfRoundTripPreservesVolumesAndResliceStable();

  // Core batch 1A: multi-plate slicing injects plate_origin/plate_index and
  // filters cross-plate instances; preview custom G-code ticks invalidate the
  // persistent slice signature, persist 1-based extruders, and survive reslice.
  void multiPlateSliceUsesPlateOriginAndFiltersInstances();
  void previewCustomGcodeTickReslicePersistsAndUsesOneBasedExtruder();
  // Core batch 1B: config edits preserve persistent Slic3r::Print slots for
  // incremental Print::apply reuse, plate-scoped edits keep sibling plates valid,
  // multi-object layer counts are not multiplied by N, and toolpathOutside gates readiness.
  void incrementalSliceReuseAndScopedInvalidationAndMultiObjectLayerCount();

private:
  QTemporaryDir profile_;
  bool hasLibslic3r() const;
  /// Inject a minimal valid printer config and a 220 x 220 mm test bed.
  void applyMinimalPrinterConfig(SliceService &slice, ProjectService &project) const;
  /// v2.5.3 precise seam helper: configure + slice + return the gcode text
  /// (macros-safe member; plain QVERIFY lambdas cannot return QString).
  PreciseSeamSliceOutcome sliceAndReadGcode(SliceService &slice, ProjectService &project,
                                            const char *job, QList<QString> *warnings,
                                            bool centerOnBed = true);
  /// Return whether the model was successfully arranged into the valid bed area.
  /// Upstream multi-plate arrange can still report bed_idx==-1, so callers may skip.
  bool ensureModelOnBed(ProjectService &project) const;
  /// Q12 environment probe: the ONLY legitimate skip reason in this suite is a
  /// missing *static* slicing prerequisite. Returns a non-empty problem
  /// description when the environment cannot host slicing at all (engine not
  /// compiled in / fixture model absent); empty means the environment is
  /// sliceable and every slice failure below is a pipeline failure.
  QString sliceEnvironmentProblem() const;
  /// Q12 count-and-report: record and log every environment skip so the
  /// yellow-skip mass stays visible in every run log instead of silently
  /// absorbing failures.
  void noteEnvironmentSkip(const QString &where, const QString &why);
  int m_environmentSkips = 0;
};

bool E2EWorkflowTests::hasLibslic3r() const
{
#ifdef HAS_LIBSLIC3R
  return true;
#else
  return false;
#endif
}

QString E2EWorkflowTests::sliceEnvironmentProblem() const
{
  if (!hasLibslic3r())
    return QStringLiteral("HAS_LIBSLIC3R not compiled in (no slicing engine)");
  // The fixture lives in the optional OrcaSlicer submodule; its absence is an
  // environment property, not a pipeline failure.
  if (!QFileInfo::exists(kStlPath))
    return QStringLiteral("model fixture missing: %1").arg(kStlPath);
  return QString();
}

void E2EWorkflowTests::noteEnvironmentSkip(const QString &where, const QString &why)
{
  ++m_environmentSkips;
  qWarning("[E2E][env-skip #%d] %s: %s",
           m_environmentSkips,
           qPrintable(where),
           qPrintable(why));
}

void E2EWorkflowTests::initTestCase()
{
  QVERIFY(installIsolatedTestProfile(profile_));
  // Q12 environment probe: skip ONLY when a static slicing prerequisite is
  // missing, and count/report the skip. Every test function below inherits
  // this gate; once it passes, a slice failure anywhere in the suite FAILS
  // (E2E_REQUIRE_SLICE_SUCCEEDED) -- it is never absorbed by a skip.
  const QString envProblem = sliceEnvironmentProblem();
  if (!envProblem.isEmpty())
  {
    noteEnvironmentSkip(QStringLiteral("initTestCase (gates all tests)"), envProblem);
    QSKIP(qPrintable(QStringLiteral("E2E slicing prerequisites missing: %1").arg(envProblem)));
  }
}

void E2EWorkflowTests::cleanupTestCase()
{
  // Q12 count-and-report: keep the environment-skip accounting visible.
  qInfo("[E2E][env-skip total] %d environment-skip event(s) recorded (missing "
        "slicing engine/fixture). Slice failures with prerequisites present "
        "are FAILs, not skips.",
        m_environmentSkips);
}

void E2EWorkflowTests::applyMinimalPrinterConfig(SliceService &slice, ProjectService &project) const
{
  Q_UNUSED(project)
  slice.setBedShape({QPointF(0, 0), QPointF(220, 0), QPointF(220, 220), QPointF(0, 220)});

  // printable_height and nozzle_diameter are registered preset keys and can use config injection.
  QHash<QString, QVariant> cfg;
  cfg.insert(QStringLiteral("printable_height"), 250.0);
  cfg.insert(QStringLiteral("nozzle_diameter"), QVariantList{0.4});
  slice.setMergedPresetConfig(cfg);
}

bool E2EWorkflowTests::ensureModelOnBed(ProjectService &project) const
{
  // Position every object's instance directly inside its own plate's 220x220
  // test bed. ProjectService::setObjectPosition(x, y, z) maps GL (x, y, z)
  // to slic3r (x, -z, y), so bed-local (110, 110) on plate P is GL
  // (origin.x + 110, 0, -(origin.y + 110)).
  for (int i = 0; i < project.modelCount(); ++i)
  {
    const int plateIdx = std::max(0, project.plateIndexForObject(i));
    const Slic3r::Vec3d origin = project.plateOrigin(plateIdx);
    if (!project.setObjectPosition(i, float(origin.x() + 110.0), 0.0f, -float(origin.y() + 110.0)))
      return false;
  }
  return true;
}

void E2EWorkflowTests::userPrintOverridesSurviveStartupAndSlice()
{
  ScopedTestProfile scope;
  QVERIFY(scope.isValid());
  const QString standard = QStringLiteral("0.20mm Standard @Creality K1C");
  const QString custom = QStringLiteral("K1C custom walls");
  const QString imported = QStringLiteral("K1C native walls");
  const QHash<QString, QVariant> edits{
      {"wall_loops", 4}, {"line_width", "0.46"}, {"outer_wall_line_width", "0.44"},
      {"inner_wall_line_width", "0.48"}, {"initial_layer_line_width", "0.52"},
      {"top_surface_line_width", "0.43"}, {"sparse_infill_line_width", "0.47"},
      {"enable_arc_fitting", "disabled"}};
  {
    PresetService first;
    QCOMPARE(first.presetValue(standard, "wall_loops").toInt(), 2);
    QTemporaryDir source;
    QVERIFY(source.isValid());
    const QString path = source.filePath(QStringLiteral("process.json"));
    Slic3r::DynamicPrintConfig native;
    native.set_deserialize_strict("print_settings_id", imported.toStdString());
    native.set_deserialize_strict("inherits", standard.toStdString());
    native.set_deserialize_strict("layer_height", "0.16");
    native.set_deserialize_strict("wall_loops", "3");
    native.set_deserialize_strict("post_process", "external-preset-marker");
    QVERIFY(!native.opt<Slic3r::ConfigOptionStrings>("post_process")->values.empty());
    native.save_to_json(path.toStdString(), imported.toStdString(), "User", "2.5.3.0");
    QCOMPARE(first.importBundleFile(path), 1);
    QVERIFY(first.deriveUserPresetFrom(standard, custom, edits));
    QVERIFY(first.setSelectedPresetForCategory(PresetService::PrintCat, custom));
  }

  {
    const PresetService factory(nullptr, PresetService::Startup::FactoryOnly);
    QVERIFY(!factory.hasPreset(custom));
    QCOMPARE(factory.filamentColourForPreset(factory.selectedPresetForCategory(PresetService::FilamentCat)),
             QStringLiteral("#F2754E"));
    QCOMPARE(factory.selectedPresetForCategory(PresetService::PrintCat), standard);
  }

  // Use the normal constructor. Redirecting the preset directory after
  // construction would skip the startup ordering of system and user presets.
  PresetService restored;
  QCOMPARE(restored.selectedPresetForCategory(PresetService::PrintCat), custom);
  QCOMPARE(restored.presetValue(standard, "wall_loops").toInt(), 2);
  ProjectService project;
  SliceService slice(&project);
  ConfigViewModel config(&restored, &project);
  QCOMPARE(config.currentPrintPreset(), custom);
  const auto merged = config.mergedConfigValues();
  for (auto it = edits.cbegin(); it != edits.cend(); ++it)
    QCOMPARE(merged.value(it.key()).toString(), it.value().toString());

  QSignalSpy loaded(&project, &ProjectService::loadFinished);
  QVERIFY(project.loadFile(kObjPath));
  QTRY_VERIFY_WITH_TIMEOUT(!loaded.isEmpty(), 10000);
  QVERIFY(loaded.first().at(0).toBool());
  slice.setMergedPresetConfig(merged);
  const auto result = sliceAndReadGcode(slice, project, "custom_walls", nullptr);
  QVERIFY2(result.ok, qPrintable(result.failReason));
  const auto lines = result.gcode.split(QRegularExpression(QStringLiteral("\\r?\\n")));
  QVERIFY(lines.contains("; print_settings_id = " + custom));
  for (auto it = edits.cbegin(); it != edits.cend(); ++it) {
    const auto expected = "; " + it.key() + " = " + it.value().toString();
    QVERIFY2(lines.contains(expected), qPrintable(expected));
  }

  QCOMPARE(restored.presetInherits(imported), standard);
  QVERIFY(restored.presetValue(imported, "post_process").toStringList().isEmpty());
  config.setCurrentPrintPreset(imported);
  QCOMPARE(config.currentPrintPreset(), imported);
  slice.setMergedPresetConfig(config.mergedConfigValues());
  const auto native = sliceAndReadGcode(slice, project, "native_walls", nullptr);
  QVERIFY2(native.ok, qPrintable(native.failReason));
  const auto plate = slice.plateSliceInfo(0);
  QVERIFY(plate && plate->postProcessScripts.isEmpty());
  const auto nativeLines = native.gcode.split(QRegularExpression(QStringLiteral("\\r?\\n")));
  QVERIFY(nativeLines.contains("; printer_settings_id = Creality K1C 0.4 nozzle"));
  QVERIFY(nativeLines.contains("; print_settings_id = " + imported));
  QVERIFY(nativeLines.contains("; layer_height = 0.16"));
  QVERIFY(nativeLines.contains("; wall_loops = 3"));

  // Neither a project overlay nor a preset selected by the project grants
  // permission to run a post-processor. Inspect the slice metadata only.
  const QStringList localMarker{"local-parent-marker"};
  auto localValues = restored.presetValues(custom);
  localValues.insert("post_process", localMarker);
  QVERIFY(restored.savePresetValues(custom, localValues));
  const QString child = QStringLiteral("Embedded K1C walls");
  project.setProjectEmbeddedPresets({QVariantMap{
      {"category", PresetService::PrintCat}, {"name", child}, {"inherits", custom},
      {"values", QVariantMap{{"wall_loops", 5}, {"post_process", QStringList{"embedded-marker"}}}}}});
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const auto saved = dir.filePath("saved.3mf");
  const auto external = dir.filePath("external.3mf");
  QVERIFY(project.saveProject(saved));
  QVERIFY(rewrite3mfEntry(saved, external, "Metadata/project_settings.config",
                          R"({"print_settings_id":"Embedded K1C walls","post_process":["project-marker"]})"));
  ProjectService reopened;
  ConfigViewModel active(&restored, &reopened);
  SliceService projectSlice(&reopened);
  QSignalSpy opened(&reopened, &ProjectService::loadFinished);
  QVERIFY(reopened.loadFile(external));
  QTRY_VERIFY_WITH_TIMEOUT(!opened.isEmpty(), 10000);
  QVERIFY2(opened.first().first().toBool(), qPrintable(reopened.lastError()));
  restored.applyProjectPresetSelection({}, reopened.takeProjectEmbeddedPresets());
  active.refreshPresetLists();
  QCOMPARE(restored.presetInherits(child), custom);
  QVERIFY(restored.presetValue(child, "post_process").toStringList().isEmpty());
  const auto selection = reopened.takeProjectPresetSelection();
  QSignalSpy ignored(&active, &ConfigViewModel::projectScriptsIgnored);
  active.applyProjectConfig(QHash<QString, QVariant>(selection.begin(), selection.end()));
  QCOMPARE(ignored.size(), 1);
  const auto bed = owzx::flatPointCoordsString(owzx::printableAreaPointsMm(active.mergedConfigValues()));
  QVERIFY(!bed.isEmpty());
  QVERIFY(reopened.arrangeObjects(5.0f, false, false, bed));
  for (const auto &name : {child, custom}) {
    if (name == custom)
      active.applyProjectConfig({{"print_settings_id", custom}});
    QCOMPARE(active.currentPrintPreset(), name);
    projectSlice.setMergedPresetConfig(active.mergedConfigValues());
    const auto sliced = sliceAndReadGcode(projectSlice, reopened, "project_walls", nullptr);
    QVERIFY2(sliced.ok, qPrintable(sliced.failReason));
    QVERIFY(sliced.gcode.contains(name == child ? "; wall_loops = 5" : "; wall_loops = 4"));
    const auto info = projectSlice.plateSliceInfo(0);
    QVERIFY(info && info->postProcessScripts.isEmpty());
  }
  QCOMPARE(restored.presetValue(custom, "post_process").toStringList(), localMarker);
}

void E2EWorkflowTests::filamentLedgerKeepsUnitsAndTotals()
{
  struct Stats {
    std::map<size_t, double> model_volumes_per_extruder, support_volumes_per_extruder,
        flush_per_filament, wipe_tower_volumes_per_extruder, total_volumes_per_extruder;
  } stats;
  stats.model_volumes_per_extruder = {{0, 1000}, {2, 500}};
  stats.support_volumes_per_extruder = {{2, 100}};
  stats.flush_per_filament = {{2, 50}};
  stats.wipe_tower_volumes_per_extruder = {{2, 150}};
  stats.total_volumes_per_extruder = {{0, 1000}, {2, 800}};
  const auto rows = OWzx::filamentLedger(stats,
      [](size_t id){ return id ? 2.85 : 1.75; }, [](size_t id){ return id ? 1.1 : 1.24; });
  QCOMPARE(rows.size(), size_t(2));
  QVERIFY(std::abs(rows.at(0).lengthMm - 415.75) < .01);
  QCOMPARE(rows.at(0).grams, 1.24);
  QCOMPARE(rows.at(2).grams, .88);
  QCOMPARE(rows.at(2).splitGrams[3], .165);
  QCOMPARE(rows.at(2).splitGrams[2], .055);
  QVERIFY(std::abs(rows.at(2).lengthMm - 125.4) < .1);
}

void E2EWorkflowTests::sharedPartSourceFrames_data()
{
  QTest::addColumn<bool>("legacy");
  QTest::newRow("noncommuting-and-explicit-identity") << false;
  QTest::newRow("legacy-no-matrices") << true;
}

void E2EWorkflowTests::sharedPartSourceFrames()
{
#ifdef HAS_LIBSLIC3R
  QFETCH(bool, legacy);
  using Slic3r::Transform3d;
  using Slic3r::Vec3d;
  ScopedTestProfile profile;
  QTemporaryDir dir;
  QVERIFY(profile.isValid() && dir.isValid());

  // The same off-centre mesh is referenced by both components. The reader
  // centres the first mesh and must rotate/scale that shift for the second.
  Transform3d part[2];
  part[0].matrix() << 0, -.5, 0, -20, 2, 0, 0, -8, 0, 0, 1, 0, 0, 0, 0, 1;
  part[1].matrix() << 0, 2, 0, 16, -1, 0, 0, 4, 0, 0, 1, 0, 0, 0, 0, 1;
  Transform3d source[2];
  source[0].matrix() << 1, 0, 0, 3, 0, 0, -2, -5, 0, .5, 0, 7, 0, 0, 0, 1;
  source[1] = part[1].inverse();
  QVERIFY(!(part[0] * source[0]).isApprox(source[0] * part[0], 1.e-10));
  QVERIFY((part[1] * source[1]).isApprox(Transform3d::Identity(), 1.e-10));
  Transform3d centre = Transform3d::Identity();
  centre.translation() = Vec3d(4, 3, 2);
  const Vec3d anchor(110, 110, 0);
  auto path = dir.filePath("initial.3mf");
  {
    ProjectService writer;
    QCOMPARE(writer.addPrimitiveToPlate(0), 0);
    auto *obj = writer.rawModel()->objects.at(0);
    obj->delete_volume(0);
    auto *first = obj->add_volume(Slic3r::make_cube(8, 6, 4), Slic3r::ModelVolumeType::MODEL_PART, false);
    obj->add_volume_with_shared_mesh(*first);
    obj->instances.at(0)->set_offset(anchor);
    for (int i = 0; i < 2; ++i) {
      auto *volume = obj->volumes.at(i);
      volume->set_transformation(part[i]);
      volume->source.transform.set_matrix(source[i]);
    }
    obj->invalidate_bounding_box();
    QVERIFY2(writer.saveProject(path), qPrintable(writer.lastError()));
  }

  constexpr auto entry = "Metadata/model_settings.config";
  for (int pass = 0; pass < 3; ++pass) {
    ProjectService reader;
    QFile config(reader.extractArchiveEntry(path, QString::fromLatin1(entry), dir.path()));
    QVERIFY(config.open(QIODevice::ReadOnly));
    QXmlStreamReader xml(config.readAll());
    config.close();
    QByteArray stripped;
    QXmlStreamWriter out(&stripped);
    int partIndex = -1;
    QSet<int> seen;
    while (!xml.atEnd()) {
      xml.readNext();
      if (xml.isStartElement() && xml.name() == u"part")
        ++partIndex;
      if (xml.isStartElement() && xml.name() == u"metadata" &&
          xml.attributes().value("key") == u"matrix") {
        QVERIFY(partIndex >= 0 && partIndex < 2 && !seen.contains(partIndex));
        seen.insert(partIndex);
        const auto fields = xml.attributes().value("value").toString().simplified().split(' ');
        QCOMPARE(fields.size(), 16);
        Transform3d stored;
        for (int k = 0; k < 16; ++k) {
          bool ok = false;
          stored(k / 4, k % 4) = fields[k].toDouble(&ok);
          QVERIFY(ok);
        }
        // The old archive lacks both matrices. Its first re-save records
        // the centred component pose because the source defaults to I.
        const Transform3d expected = part[partIndex] * (legacy && pass > 0 ? centre : source[partIndex]);
        QVERIFY(stored.isApprox(expected, 1.e-9));
        xml.skipCurrentElement();
        continue;
      }
      out.writeCurrentToken(xml);
    }
    QVERIFY2(!xml.hasError(), qPrintable(xml.errorString()));
    QCOMPARE(partIndex, 1);
    QCOMPARE(seen.size(), 2);
    if (legacy && pass == 0) {
      const auto old = dir.filePath("no-matrix.3mf");
      QVERIFY(rewrite3mfEntry(path, old, entry, stripped));
      path = old;
    }

    QSignalSpy loaded(&reader, &ProjectService::loadFinished);
    QVERIFY(reader.loadProject(path));
    QTRY_COMPARE_WITH_TIMEOUT(loaded.size(), 1, 10000);
    QVERIFY2(loaded.first().first().toBool(), qPrintable(reader.lastError()));
    QCOMPARE(reader.modelCount(), 1);
    const auto *obj = reader.rawModel()->objects.at(0);
    QCOMPARE(obj->volumes.size(), size_t(2));
    QCOMPARE(obj->instances.size(), size_t(1));
    QVERIFY(obj->volumes[0]->mesh_ptr() == obj->volumes[1]->mesh_ptr());
    for (int i = 0; i < 2; ++i) {
      const auto *volume = obj->volumes[i];
      QVERIFY(volume->get_matrix().isApprox(part[i] * centre, 1.e-9));
      const Transform3d residual = legacy ? Transform3d::Identity() : centre.inverse() * source[i];
      QVERIFY(volume->source.transform.get_matrix().isApprox(residual, 1.e-9));
      const Transform3d world = obj->instances[0]->get_matrix() * volume->get_matrix();
      const auto &vertices = volume->mesh().its.vertices;
      QCOMPARE(vertices.size(), size_t(8));
      unsigned seenCorners = 0;
      for (const auto &v : vertices) {
        const Vec3d actual = world * v.cast<double>();
        for (int k = 0; k < 8; ++k) {
          const Vec3d original(k & 1 ? 8 : 0, k & 2 ? 6 : 0, k & 4 ? 4 : 0);
          if ((actual - (anchor + part[i] * original)).norm() < 1.e-6)
            seenCorners |= 1u << k;
        }
      }
      QCOMPARE(seenCorners, 255u);
    }
    if (pass < 2) {
      path = dir.filePath(QStringLiteral("resaved-%1.3mf").arg(pass));
      QVERIFY2(reader.saveProject(path), qPrintable(reader.lastError()));
    }
  }
#endif
}

void E2EWorkflowTests::projectGeneratorUsesImportedVersion()
{
#ifdef HAS_LIBSLIC3R
  ScopedTestProfile profile;
  QVERIFY(profile.isValid());
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const auto local = dir.filePath("local.3mf");
  const auto external = dir.filePath("external.3mf");
  ProjectService writer;
  QVERIFY(writer.addPrimitiveToPlate(0, {20.0, 20.0, 20.0}) >= 0);
  const QVector3D origin(100, 0, -100), part(10, 10, -10);
  QVERIFY(writer.setObjectPosition(0, origin.x(), origin.y(), origin.z()));
  QVERIFY(writer.setVolumePosition(0, 0, part.x(), part.y(), part.z()));
  QVERIFY(writer.saveProject(local));
  // Keep both generator tags. An empty sidecar cannot identify a local writer.
  QVERIFY(rewrite3mfEntry(local, external, "Metadata/owzx_plate_state.json",
                          R"({"version":1,"plates":[]})"));
  const QString engine = QStringLiteral("OrcaSlicer-") + QString::fromLatin1(SoftFever_VERSION);
  ProjectService reader;
  const auto check = [&](const QString &path, const QString &expected) {
    QSignalSpy loaded(&reader, &ProjectService::loadFinished);
    QVERIFY(reader.loadProject(path));
    QTRY_COMPARE_WITH_TIMEOUT(loaded.size(), 1, 10000);
    QVERIFY2(loaded.first().first().toBool(), qPrintable(reader.lastError()));
    QCOMPARE(reader.projectVersionInfo(), expected);
  };
  check(local, QStringLiteral("OWzx / ") + engine);
  QCOMPARE(reader.objectPosition(0), origin);
  QCOMPARE(reader.volumePosition(0, 0), part);
  const auto second = dir.filePath("second.3mf");
  QVERIFY(reader.saveProject(second));
  check(second, QStringLiteral("OWzx / ") + engine);
  QCOMPARE(reader.objectPosition(0), origin);
  QCOMPARE(reader.volumePosition(0, 0), part);
  mz_zip_archive source{};
  QVERIFY(Slic3r::open_zip_reader(&source, second.toStdString()));
  size_t len = 0;
  void *xml = mz_zip_reader_extract_file_to_heap(&source, "3D/3dmodel.model", &len, 0);
  const QByteArray model(static_cast<const char *>(xml), qsizetype(len));
  mz_free(xml);
  Slic3r::close_zip_reader(&source);
  QCOMPARE(model.count("name=\"OrcaSlicer\""), 1);
  QCOMPARE(model.count("name=\"OWzxInstanceOrigins\""), 1);
  check(external, engine);
  check(local, QStringLiteral("OWzx / ") + engine);
#endif
}

void E2EWorkflowTests::factorySparseCr10ProjectRecomputesDefaultsAndSlices300x300x400()
{
#ifndef HAS_LIBSLIC3R
  QSKIP("libslic3r disabled");
#else
  ScopedTestProfile scope;
  QVERIFY(scope.isValid());

  const QString k1cPrinter = QStringLiteral("Creality K1C 0.4 nozzle");
  const QString k1cProcess = QStringLiteral("0.20mm Standard @Creality K1C");
  const QString k1cFilament = QStringLiteral("Generic PLA @K1C-all");
  const QString cr10Printer = QStringLiteral("Creality CR-10 0.4 nozzle");
  const QString cr10Process = QStringLiteral("0.20mm Standard @Creality CR-10 0.4 nozzle");
  const QString cr10Filament = QStringLiteral("CR-PLA @CR-10-all");

  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString savedPath = tempDir.filePath(QStringLiteral("saved_with_bed.3mf"));
  const QString sparsePath = tempDir.filePath(QStringLiteral("sparse_cr10.3mf"));
  {
    ProjectService writer;
    QSignalSpy writerLoaded(&writer, &ProjectService::loadFinished);
    QVERIFY(writer.loadFile(kObjPath));
    QTRY_VERIFY_WITH_TIMEOUT(!writerLoaded.isEmpty(), 10000);
    QVERIFY(writerLoaded.first().at(0).toBool());
    writer.setProjectConfigOverlay({
        {QStringLiteral("printer_settings_id"), cr10Printer},
        {QStringLiteral("layer_height"), QStringLiteral("0.16")},
        {QStringLiteral("wall_loops"), QStringLiteral("3")},
    });
    QVERIFY2(writer.saveProject(savedPath), qPrintable(writer.lastError()));
  }

  // A project saved from a 220x220 workspace embeds its own bed geometry, so
  // project-level printable_area takes precedence over the selected printer.
  {
    ProjectService reopenedSaved;
    QSignalSpy loaded(&reopenedSaved, &ProjectService::loadFinished);
    QVERIFY(reopenedSaved.loadFile(savedPath));
    QTRY_VERIFY_WITH_TIMEOUT(!loaded.isEmpty(), 10000);
    QVERIFY(loaded.first().at(0).toBool());
    const QVariantMap selection = reopenedSaved.takeProjectPresetSelection();
    QVERIFY(selection.contains(QStringLiteral("printable_area")));
  }

  // Build a genuinely sparse CR-10 0.4 3MF carrying only printer_settings_id,
  // layer_height, and wall_loops (matching build/project08-hyj1cckm/cr10.3mf).
  const QByteArray sparseJson =
      R"({"printer_settings_id": "Creality CR-10 0.4 nozzle", "layer_height": "0.16", "wall_loops": "3"})";
  QVERIFY(rewrite3mfEntry(savedPath, sparsePath, "Metadata/project_settings.config", sparseJson));

  ProjectService reopened;
  QSignalSpy reopenedLoaded(&reopened, &ProjectService::loadFinished);
  QVERIFY(reopened.loadFile(sparsePath));
  QTRY_VERIFY_WITH_TIMEOUT(!reopenedLoaded.isEmpty(), 10000);
  QVERIFY(reopenedLoaded.first().at(0).toBool());
  const QVariantMap projectSelection = reopened.takeProjectPresetSelection();
  const QVariantList projectEmbedded = reopened.takeProjectEmbeddedPresets();
  QCOMPARE(projectSelection.value(QStringLiteral("printer_settings_id")).toString(), cr10Printer);
  QVERIFY(!projectSelection.contains(QStringLiteral("print_settings_id")));
  QVERIFY(!projectSelection.contains(QStringLiteral("filament_settings_id")));
  QVERIFY(!projectSelection.contains(QStringLiteral("printable_area")));
  QVERIFY(!projectSelection.contains(QStringLiteral("printable_height")));

  PresetService factory(nullptr, PresetService::Startup::FactoryOnly);
  QCOMPARE(factory.selectedPresetForCategory(PresetService::PrinterCat), k1cPrinter);
  QCOMPARE(factory.selectedPresetForCategory(PresetService::PrintCat), k1cProcess);
  QCOMPARE(factory.selectedPresetForCategory(PresetService::FilamentCat), k1cFilament);

  factory.applyProjectPresetSelection(projectSelection, projectEmbedded);
  QCOMPARE(factory.selectedPresetForCategory(PresetService::PrinterCat), cr10Printer);
  QCOMPARE(factory.selectedPresetForCategory(PresetService::PrintCat), cr10Process);
  QCOMPARE(factory.selectedPresetForCategory(PresetService::FilamentCat), cr10Filament);

  QHash<QString, QVariant> merged;
  const auto applyMap = [&](const QHash<QString, QVariant> &vals) {
    for (auto it = vals.cbegin(); it != vals.cend(); ++it)
      merged.insert(it.key(), it.value());
  };
  applyMap(factory.presetValues(cr10Printer));
  applyMap(factory.presetValues(cr10Filament));
  applyMap(factory.presetValues(cr10Process));
  merged.insert(QStringLiteral("printer_settings_id"), cr10Printer);
  merged.insert(QStringLiteral("print_settings_id"), cr10Process);
  merged.insert(QStringLiteral("filament_settings_id"), QStringList{cr10Filament});
  merged.insert(QStringLiteral("filament_colour"), QStringList{factory.filamentColourForPreset(cr10Filament)});
  for (auto it = projectSelection.cbegin(); it != projectSelection.cend(); ++it)
    merged.insert(it.key(), it.value());

  const QString printableArea =
      owzx::flatPointCoordsString(owzx::printableAreaPointsMm(merged));
  QCOMPARE(printableArea, QStringLiteral("0,0,300,0,300,300,0,300"));
  QVERIFY(reopened.arrangeObjects(5.0f, /*allowRotation=*/false, /*alignY=*/false, printableArea));

  SliceService slice(&reopened);
  slice.setMergedPresetConfig(merged);
  QSignalSpy finishedSpy(&slice, &SliceService::sliceFinished);
  QSignalSpy failedSpy(&slice, &SliceService::sliceFailed);
  slice.startSlice(QStringLiteral("cr10_sparse_project"));
  QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() > 0 || failedSpy.count() > 0, 120000);
  E2E_REQUIRE_SLICE_SUCCEEDED("cr10_sparse_project", finishedSpy, failedSpy);
  const QString gcodePath = slice.outputPath();
  QFile gcodeFile(gcodePath);
  QVERIFY2(gcodeFile.open(QIODevice::ReadOnly), qPrintable(gcodePath));
  const QString gcodeText = QString::fromUtf8(gcodeFile.readAll());
  gcodeFile.close();
  QFile::remove(gcodePath);
  const QStringList lines = gcodeText.split(QRegularExpression(QStringLiteral("\\r?\\n")));
  QVERIFY(lines.contains(QStringLiteral("; printer_settings_id = ") + cr10Printer));
  QVERIFY(lines.contains(QStringLiteral("; print_settings_id = ") + cr10Process));
  QVERIFY(lines.contains(QStringLiteral("; filament_settings_id = \"") + cr10Filament + QStringLiteral("\"")));
  QVERIFY(lines.contains(QStringLiteral("; printable_area = 0x0,300x0,300x300,0x300")));
  QVERIFY(lines.contains(QStringLiteral("; printable_height = 400")));
  QVERIFY(lines.contains(QStringLiteral("; layer_height = 0.16")));
  QVERIFY(lines.contains(QStringLiteral("; wall_loops = 3")));
#endif
}

void E2EWorkflowTests::embeddedProjectPresetInheritsSameCategoryParentAndSlices()
{
  ScopedTestProfile scope;
  QVERIFY(scope.isValid());

  const QString k1cPrinter = QStringLiteral("Creality K1C 0.4 nozzle");
  const QString k1cProcess = QStringLiteral("0.20mm Standard @Creality K1C");
  const QString k1cFilament = QStringLiteral("Generic PLA @K1C-all");
  const QString cr10Filament = QStringLiteral("CR-PLA @CR-10-all");

  const QVariantList embeddedList{
      QVariantMap{
          {QStringLiteral("category"), PresetService::PrintCat},
          {QStringLiteral("name"), QStringLiteral("Embedded 0.16")},
          {QStringLiteral("inherits"), k1cProcess},
          {QStringLiteral("values"), QVariantMap{
              {QStringLiteral("print_settings_id"), QStringLiteral("Embedded 0.16")},
              {QStringLiteral("layer_height"), QStringLiteral("0.16")},
              {QStringLiteral("wall_loops"), QStringLiteral("4")},
          }},
      },
      QVariantMap{
          {QStringLiteral("category"), PresetService::FilamentCat},
          {QStringLiteral("name"), QStringLiteral("Embedded;PLA")},
          {QStringLiteral("inherits"), k1cFilament},
          {QStringLiteral("values"), QVariantMap{
              {QStringLiteral("filament_settings_id"), QStringList{QStringLiteral("Embedded;PLA")}},
              {QStringLiteral("filament_type"), QStringList{QStringLiteral("PLA")}},
              {QStringLiteral("nozzle_temperature"), QStringList{QStringLiteral("217")}},
              {QStringLiteral("default_filament_colour"), QStringLiteral("#123456;#654321")},
          }},
      },
      QVariantMap{
          {QStringLiteral("category"), PresetService::PrintCat},
          {QStringLiteral("name"), QStringLiteral("CrossCat Embedded")},
          {QStringLiteral("inherits"), k1cPrinter},
          {QStringLiteral("values"), QVariantMap{{QStringLiteral("layer_height"), QStringLiteral("0.22")}}},
      },
      QVariantMap{
          {QStringLiteral("category"), PresetService::PrintCat},
          {QStringLiteral("name"), QStringLiteral("SelfRef Embedded")},
          {QStringLiteral("inherits"), QStringLiteral("SelfRef Embedded")},
          {QStringLiteral("values"), QVariantMap{{QStringLiteral("layer_height"), QStringLiteral("0.24")}}},
      },
      QVariantMap{
          {QStringLiteral("category"), PresetService::PrintCat},
          {QStringLiteral("name"), QStringLiteral("UnknownParent Embedded")},
          {QStringLiteral("inherits"), QStringLiteral("No Such Parent")},
          {QStringLiteral("values"), QVariantMap{{QStringLiteral("layer_height"), QStringLiteral("0.26")}}},
      },
  };

  PresetService embeddedCase(nullptr, PresetService::Startup::FactoryOnly);
  // Native QStringList containing a decoded preset name with a literal ';'
  // must select "Embedded;PLA" without splitting on ';'.
  embeddedCase.applyProjectPresetSelection(
      {
          {QStringLiteral("printer_preset_id"), k1cProcess}, // wrong category -> ignored
          {QStringLiteral("printer_settings_id"), k1cPrinter},
          {QStringLiteral("print_settings_id"), QStringLiteral("Embedded 0.16")},
          {QStringLiteral("filament_settings_id"), QStringList{QStringLiteral("Embedded;PLA"), cr10Filament}},
      },
      embeddedList);

  QVERIFY(embeddedCase.isProjectPreset(QStringLiteral("Embedded 0.16")));
  QVERIFY(embeddedCase.isProjectPreset(QStringLiteral("Embedded;PLA")));
  QCOMPARE(embeddedCase.presetInherits(QStringLiteral("Embedded 0.16")), k1cProcess);
  QCOMPARE(embeddedCase.presetInherits(QStringLiteral("Embedded;PLA")), k1cFilament);
  QCOMPARE(embeddedCase.selectedPresetForCategory(PresetService::PrinterCat), k1cPrinter);
  QCOMPARE(embeddedCase.selectedPresetForCategory(PresetService::PrintCat), QStringLiteral("Embedded 0.16"));
  QCOMPARE(embeddedCase.selectedPresetForCategory(PresetService::FilamentCat), QStringLiteral("Embedded;PLA"));

  // Parent values inherited + explicit child overrides preserved.
  QCOMPARE(embeddedCase.presetValue(QStringLiteral("Embedded 0.16"), QStringLiteral("outer_wall_speed")).toInt(), 200);
  QCOMPARE(embeddedCase.presetValue(QStringLiteral("Embedded 0.16"), QStringLiteral("layer_height")).toString(), QStringLiteral("0.16"));
  QCOMPARE(embeddedCase.presetValue(QStringLiteral("Embedded 0.16"), QStringLiteral("wall_loops")).toString(), QStringLiteral("4"));
  QCOMPARE(embeddedCase.presetValue(QStringLiteral("Embedded;PLA"), QStringLiteral("filament_flow_ratio")).toList().value(0).toString(), QStringLiteral("0.98"));
  QCOMPARE(embeddedCase.presetValue(QStringLiteral("Embedded;PLA"), QStringLiteral("nozzle_temperature")).toStringList().value(0), QStringLiteral("217"));

  // Guard against cross-category, self-referential, and unknown parents.
  QVERIFY(embeddedCase.presetInherits(QStringLiteral("CrossCat Embedded")).isEmpty());
  QVERIFY(!embeddedCase.presetValues(QStringLiteral("CrossCat Embedded")).contains(QStringLiteral("printable_area")));
  QCOMPARE(embeddedCase.presetValue(QStringLiteral("CrossCat Embedded"), QStringLiteral("layer_height")).toString(), QStringLiteral("0.22"));
  QVERIFY(embeddedCase.presetInherits(QStringLiteral("SelfRef Embedded")).isEmpty());
  QCOMPARE(embeddedCase.presetValue(QStringLiteral("SelfRef Embedded"), QStringLiteral("layer_height")).toString(), QStringLiteral("0.24"));
  QVERIFY(embeddedCase.presetInherits(QStringLiteral("UnknownParent Embedded")).isEmpty());
  QCOMPARE(embeddedCase.presetValue(QStringLiteral("UnknownParent Embedded"), QStringLiteral("layer_height")).toString(), QStringLiteral("0.26"));

  // Real slice: both parent-inherited parameters (outer_wall_speed=200,
  // filament_flow_ratio=0.98) and child overrides (layer_height=0.16,
  // wall_loops=4, nozzle_temperature=217) must land in G-code.
  ProjectService embProject;
  QSignalSpy embLoaded(&embProject, &ProjectService::loadFinished);
  QVERIFY(embProject.loadFile(kObjPath));
  QTRY_VERIFY_WITH_TIMEOUT(!embLoaded.isEmpty(), 10000);
  QVERIFY(embLoaded.first().at(0).toBool());
  QHash<QString, QVariant> merged;
  const auto applyMap = [&](const QHash<QString, QVariant> &vals) {
    for (auto it = vals.cbegin(); it != vals.cend(); ++it)
      merged.insert(it.key(), it.value());
  };
  applyMap(embeddedCase.presetValues(k1cPrinter));
  applyMap(embeddedCase.presetValues(QStringLiteral("Embedded;PLA")));
  applyMap(embeddedCase.presetValues(QStringLiteral("Embedded 0.16")));
  merged.insert(QStringLiteral("printer_settings_id"), k1cPrinter);
  merged.insert(QStringLiteral("print_settings_id"), QStringLiteral("Embedded 0.16"));
  merged.insert(QStringLiteral("filament_settings_id"), QStringList{QStringLiteral("Embedded;PLA")});
  merged.insert(QStringLiteral("filament_colour"), QStringList{embeddedCase.filamentColourForPreset(QStringLiteral("Embedded;PLA"))});
  SliceService embSlice(&embProject);
  embSlice.setMergedPresetConfig(merged);
  const auto embOut = sliceAndReadGcode(embSlice, embProject, "embedded_inherited", nullptr);
  QVERIFY2(embOut.ok, qPrintable(embOut.failReason));
  const QStringList embLines = embOut.gcode.split(QRegularExpression(QStringLiteral("\\r?\\n")));
  QVERIFY(embLines.contains(QStringLiteral("; outer_wall_speed = 200")));
  QVERIFY(embLines.contains(QStringLiteral("; filament_flow_ratio = 0.98")));
  QVERIFY(embLines.contains(QStringLiteral("; layer_height = 0.16")));
  QVERIFY(embLines.contains(QStringLiteral("; wall_loops = 4")));
  QVERIFY(embLines.contains(QStringLiteral("; nozzle_temperature = 217")));
  QVERIFY(embLines.contains(QStringLiteral("; filament_colour = #123456")));
}

void E2EWorkflowTests::factoryProjectSelectionSourceOrderAndSettingsIsolation()
{
  ScopedTestProfile scope;
  QVERIFY(scope.isValid());

  const QString k1cPrinter = QStringLiteral("Creality K1C 0.4 nozzle");
  const QString k1cProcess = QStringLiteral("0.20mm Standard @Creality K1C");
  const QString k1cFilament = QStringLiteral("Generic PLA @K1C-all");
  const QString cr10Printer = QStringLiteral("Creality CR-10 0.4 nozzle");
  const QString cr10Filament = QStringLiteral("CR-PLA @CR-10-all");
  const QString cr10Petg = QStringLiteral("CR-PETG @CR-10-all");
  const QString userProcess = QStringLiteral("User Isolated Process");

  {
    PresetService userService;
    QVERIFY(userService.deriveUserPresetFrom(k1cProcess, userProcess, {{QStringLiteral("wall_loops"), 5}}));
    QVERIFY(userService.setSelectedPresetForCategory(PresetService::PrinterCat, k1cPrinter));
    QVERIFY(userService.setSelectedPresetForCategory(PresetService::PrintCat, userProcess));
    QVERIFY(userService.setSelectedPresetForCategory(PresetService::FilamentCat, k1cFilament));
  }
  QSettings settingsBefore;
  const QString savedPrinter = settingsBefore.value(QStringLiteral("presets/selectedPrinter")).toString();
  const QString savedPrint = settingsBefore.value(QStringLiteral("presets/selectedPrint")).toString();
  const QString savedFilament = settingsBefore.value(QStringLiteral("presets/selectedFilament")).toString();
  QCOMPARE(savedPrinter, k1cPrinter);
  QCOMPARE(savedPrint, userProcess);
  QCOMPARE(savedFilament, k1cFilament);

  // Without filament_presets: filament_settings_id[0] overrides filament_preset_id
  // (tested with two distinct valid filament names), and alias resolves for print.
  {
    PresetService orderCase(nullptr, PresetService::Startup::FactoryOnly);
    QVERIFY(!orderCase.hasPreset(userProcess));
    orderCase.applyProjectPresetSelection(
        {
            {QStringLiteral("printer_preset_id"), k1cProcess},
            {QStringLiteral("printer_settings_id"), cr10Printer},
            {QStringLiteral("print_preset_id"), QStringLiteral("Missing Process")},
            {QStringLiteral("print_settings_id"), QStringLiteral("0.48mm Draft @Creality K1C (0.8 nozzle)")},
            {QStringLiteral("filament_preset_id"), cr10Filament},
            {QStringLiteral("filament_settings_id"), QStringList{cr10Petg, cr10Filament}},
        },
        {});
    QCOMPARE(orderCase.selectedPresetForCategory(PresetService::PrinterCat), cr10Printer);
    QCOMPARE(orderCase.selectedPresetForCategory(PresetService::PrintCat),
             QStringLiteral("0.48mm Draft @Creality K1C"));
    QCOMPARE(orderCase.selectedPresetForCategory(PresetService::FilamentCat), cr10Petg);
  }
  // With filament_presets: filament_presets[0] wins over both filament_settings_id and filament_preset_id.
  {
    PresetService slotsCase(nullptr, PresetService::Startup::FactoryOnly);
    slotsCase.applyProjectPresetSelection(
        {
            {QStringLiteral("printer_settings_id"), cr10Printer},
            {QStringLiteral("filament_presets"), cr10Filament + QStringLiteral(";") + cr10Petg},
            {QStringLiteral("filament_settings_id"), QStringList{cr10Petg}},
            {QStringLiteral("filament_preset_id"), cr10Petg},
        },
        {});
    QCOMPARE(slotsCase.selectedPresetForCategory(PresetService::FilamentCat), cr10Filament);
  }
  // Empty slot 0 in single-string filament_presets never shifts slot 1; falls through to valid filament_preset_id.
  {
    PresetService emptySlotCase(nullptr, PresetService::Startup::FactoryOnly);
    emptySlotCase.applyProjectPresetSelection(
        {
            {QStringLiteral("printer_settings_id"), cr10Printer},
            {QStringLiteral("filament_presets"), QStringLiteral(";") + cr10Petg},
            {QStringLiteral("filament_preset_id"), cr10Filament},
        },
        {});
    QCOMPARE(emptySlotCase.selectedPresetForCategory(PresetService::FilamentCat), cr10Filament);
  }
  // Unknown printer ID leaves FactoryOnly defaults unchanged.
  {
    PresetService unknownCase(nullptr, PresetService::Startup::FactoryOnly);
    unknownCase.applyProjectPresetSelection(
        {{QStringLiteral("printer_settings_id"), QStringLiteral("Nonexistent Printer 0.4")}},
        {});
    QCOMPARE(unknownCase.selectedPresetForCategory(PresetService::PrinterCat), k1cPrinter);
    QCOMPARE(unknownCase.selectedPresetForCategory(PresetService::PrintCat), k1cProcess);
    QCOMPARE(unknownCase.selectedPresetForCategory(PresetService::FilamentCat), k1cFilament);
  }

  // QSettings and existing user library remain untouched; same-name user preset wins over embedded.
  QSettings settingsAfter;
  settingsAfter.sync();
  QCOMPARE(settingsAfter.value(QStringLiteral("presets/selectedPrinter")).toString(), savedPrinter);
  QCOMPARE(settingsAfter.value(QStringLiteral("presets/selectedPrint")).toString(), savedPrint);
  QCOMPARE(settingsAfter.value(QStringLiteral("presets/selectedFilament")).toString(), savedFilament);
  PresetService restored;
  QCOMPARE(restored.selectedPresetForCategory(PresetService::PrinterCat), savedPrinter);
  QCOMPARE(restored.selectedPresetForCategory(PresetService::PrintCat), savedPrint);
  QCOMPARE(restored.selectedPresetForCategory(PresetService::FilamentCat), savedFilament);
  QVERIFY(!restored.adoptProjectEmbeddedPreset(
      PresetService::PrintCat, userProcess, {{QStringLiteral("wall_loops"), 9}}, k1cProcess));
  QVERIFY(!restored.isProjectPreset(userProcess));
  QCOMPARE(restored.presetValue(userProcess, QStringLiteral("wall_loops")).toInt(), 5);
}

void E2EWorkflowTests::filamentColourDecodesAliasAndCoStringsWithoutSlotShift()
{
  ScopedTestProfile scope;
  QVERIFY(scope.isValid());

  PresetService presets(nullptr, PresetService::Startup::FactoryOnly);
  const QVariantList colourEmbedded{
      QVariantMap{
          {QStringLiteral("category"), PresetService::FilamentCat},
          {QStringLiteral("name"), QStringLiteral("Colour Unquoted Multi")},
          {QStringLiteral("inherits"), QString()},
          {QStringLiteral("values"), QVariantMap{
              {QStringLiteral("default_filament_colour"), QStringLiteral("#123456;#654321")},
          }},
      },
      QVariantMap{
          {QStringLiteral("category"), PresetService::FilamentCat},
          {QStringLiteral("name"), QStringLiteral("Colour Quoted Multi")},
          {QStringLiteral("inherits"), QString()},
          {QStringLiteral("values"), QVariantMap{
              {QStringLiteral("default_filament_colour"), QStringLiteral("\"#223344\";\"#556677\"")},
          }},
      },
      QVariantMap{
          {QStringLiteral("category"), PresetService::FilamentCat},
          {QStringLiteral("name"), QStringLiteral("Colour EmptySlot0 Unquoted")},
          {QStringLiteral("inherits"), QString()},
          {QStringLiteral("values"), QVariantMap{
              {QStringLiteral("default_filament_colour"), QStringLiteral(";#AA1122")},
          }},
      },
      QVariantMap{
          {QStringLiteral("category"), PresetService::FilamentCat},
          {QStringLiteral("name"), QStringLiteral("Colour EmptySlot0 Quoted")},
          {QStringLiteral("inherits"), QString()},
          {QStringLiteral("values"), QVariantMap{
              {QStringLiteral("default_filament_colour"), QStringLiteral("\"\";\"#BB2233\"")},
          }},
      },
      QVariantMap{
          {QStringLiteral("category"), PresetService::FilamentCat},
          {QStringLiteral("name"), QStringLiteral("Colour EmptySlot0 VariantList")},
          {QStringLiteral("inherits"), QString()},
          {QStringLiteral("values"), QVariantMap{
              {QStringLiteral("default_filament_colour"), QVariantList{QString(), QStringLiteral("#CC3344")}},
          }},
      },
      QVariantMap{
          {QStringLiteral("category"), PresetService::FilamentCat},
          {QStringLiteral("name"), QStringLiteral("Colour EmptySlot0 StringList")},
          {QStringLiteral("inherits"), QString()},
          {QStringLiteral("values"), QVariantMap{
              {QStringLiteral("default_filament_colour"), QStringList{QString(), QStringLiteral("#DD4455")}},
          }},
      },
      QVariantMap{
          {QStringLiteral("category"), PresetService::FilamentCat},
          {QStringLiteral("name"), QStringLiteral("Colour EmptySlot0 Fallback")},
          {QStringLiteral("inherits"), QString()},
          {QStringLiteral("values"), QVariantMap{
              {QStringLiteral("default_filament_colour"), QStringLiteral("\"\";\"#EE5566\"")},
              {QStringLiteral("filament_colour"), QStringLiteral("#336699;#778899")},
          }},
      },
  };
  presets.applyProjectPresetSelection({}, colourEmbedded);

  QCOMPARE(presets.filamentColourForPreset(QStringLiteral("Colour Unquoted Multi")), QStringLiteral("#123456"));
  QCOMPARE(presets.filamentColourForPreset(QStringLiteral("Colour Quoted Multi")), QStringLiteral("#223344"));
  QCOMPARE(presets.filamentColourForPreset(QStringLiteral("Colour EmptySlot0 Unquoted")), QStringLiteral("#F2754E"));
  QCOMPARE(presets.filamentColourForPreset(QStringLiteral("Colour EmptySlot0 Quoted")), QStringLiteral("#F2754E"));
  QCOMPARE(presets.filamentColourForPreset(QStringLiteral("Colour EmptySlot0 VariantList")), QStringLiteral("#F2754E"));
  QCOMPARE(presets.filamentColourForPreset(QStringLiteral("Colour EmptySlot0 StringList")), QStringLiteral("#F2754E"));
  QCOMPARE(presets.filamentColourForPreset(QStringLiteral("Colour EmptySlot0 Fallback")), QStringLiteral("#336699"));
  QVERIFY(presets.loadVendor(QStringLiteral("Prusa")));
  QCOMPARE(presets.resolvePresetName(QStringLiteral("Prusa Generic TPU @MK4S")),
           QStringLiteral("Generic TPU @Prusa MK4S"));
  QCOMPARE(presets.filamentColourForPreset(QStringLiteral("Prusa Generic TPU @MK4S")),
           QStringLiteral("#008000"));
}

void E2EWorkflowTests::calibrationTowerRefusesBusyProjectAndCancelsPendingLoad()
{
  ProjectService project;
  SliceService slice(&project);
  CalibrationService calibration;
  calibration.setProjectService(&project);
  calibration.setSliceService(&slice);
  const int type = calibration.calibTypeIndexById(QStringLiteral("retraction_tune"));
  QVERIFY(type >= 0);
  QSignalSpy loaded(&project, &ProjectService::loadFinished);
  QSignalSpy done(&calibration, &CalibrationService::calibrationFinished);
  QSignalSpy sliced(&slice, &SliceService::sliceFinished);
  QVERIFY(project.loadFile(kObjPath));
  calibration.startCalibration(type);
  QVERIFY(!calibration.isRunning());
  QCOMPARE(done.count(), 1);
  QVERIFY(!done.takeFirst().first().toBool());
  QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, 30000);
  QVERIFY(loaded.takeFirst().first().toBool());
  QVERIFY(project.modelCount() > 0);
  QVERIFY(!slice.slicing());
  QVERIFY(sliced.isEmpty());

  project.clearProject();
  calibration.startCalibration(type);
  QVERIFY(project.loading());
  // No calibration slice has been dispatched yet.
  slice.sliceFailed(QStringLiteral("unrelated slice"));
  slice.sliceFinished(QStringLiteral("unrelated completion"));
  QVERIFY(calibration.isRunning());
  QVERIFY(done.isEmpty());
  sliced.clear();
  calibration.cancelCalibration();
  QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, 30000);
  QVERIFY(!loaded.takeFirst().first().toBool());
  QCOMPARE(project.modelCount(), 0);
  QVERIFY(!calibration.isRunning());
  QVERIFY(!slice.slicing());
  QVERIFY(sliced.isEmpty());
  QVERIFY(done.isEmpty());

  // Both synchronous notifications precede adoption of the worker's model.
  applyMinimalPrinterConfig(slice, project);
  calibration.setCalibRange(type, 0.0, 1.0, 0.2);
  const auto generation = slice.sliceGeneration();
  for (bool progress : {false, true}) {
    bool cancelled = false;
    const auto signal = progress ? &ProjectService::loadProgressChanged : &ProjectService::loadingChanged;
    const auto connection = connect(&project, signal, &calibration, [&] {
      if (!project.loading() && (!progress || project.loadProgress() == 100)) {
        cancelled = true;
        calibration.cancelCalibration();
      }
    });
    calibration.startCalibration(type);
    QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, 30000);
    disconnect(connection);
    QVERIFY(cancelled);
    QVERIFY(!loaded.takeFirst().first().toBool());
    QCOMPARE(project.modelCount(), 0);
    QVERIFY(project.sourceFilePath().isEmpty());
    QCOMPARE(slice.sliceGeneration(), generation);
    QVERIFY(!calibration.isRunning() && !slice.slicing());
    QVERIFY(done.isEmpty() && sliced.isEmpty());
  }

  // A listener may start an unrelated import before calibration receives
  // its own loadFinished. Cancelling the old request must leave that job alone.
  connect(&project, &ProjectService::loadFinished, &calibration,
          [&](bool ok, const QString &) {
            QVERIFY(ok);
            QVERIFY(project.loadFile(kObjPath));
            calibration.cancelCalibration();
          }, Qt::SingleShotConnection);
  calibration.startCalibration(type);
  QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 2, 30000);
  QVERIFY(loaded.takeFirst().first().toBool());
  QVERIFY(loaded.takeFirst().first().toBool());
  QVERIFY(project.modelCount() > 1);
  QCOMPARE(slice.sliceGeneration(), generation);
  project.clearProject();
  applyMinimalPrinterConfig(slice, project);

  // Cancellation after adoption keeps the unmodified tower retryable.
  connect(&project, &ProjectService::loadFinished, &calibration,
          [&calibration](bool ok, const QString &) { if (ok) calibration.cancelCalibration(); },
          Qt::SingleShotConnection);
  calibration.startCalibration(type);
  QTRY_COMPARE_WITH_TIMEOUT(loaded.size(), 1, 30000);
  QVERIFY(loaded.takeFirst().first().toBool());
  QVERIFY(!calibration.isRunning() && !slice.slicing());
  QVERIFY(done.isEmpty() && sliced.isEmpty());
  QVERIFY(project.sourceFilePath().isEmpty());
  QCOMPARE(project.modelCount(), 1);
  const auto id = project.objectStableId(0);

  // A failed slice must preserve the same retryable source.
  slice.setMergedPresetConfig({{"printable_height", 250.}, {"nozzle_diameter", QVariantList{0.}}});
  QSignalSpy failed(&slice, &SliceService::sliceFailed);
  calibration.startCalibration(type);
  QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 30000);
  QVERIFY(!done.takeFirst().first().toBool());
  QCOMPARE(failed.count(), 1);
  applyMinimalPrinterConfig(slice, project);
  calibration.startCalibration(type);
  QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 30000);
  QVERIFY(done.takeFirst().first().toBool());
  QCOMPARE(sliced.count(), 1);
  QCOMPARE(project.objectStableId(0), id);
  QVERIFY(loaded.isEmpty());
  QVERIFY(project.renamePlate(0, "Edited tower plate"));
  calibration.startCalibration(type);
  QCOMPARE(done.count(), 1);
  QVERIFY(!done.takeFirst().first().toBool());
  QCOMPARE(project.objectStableId(0), id);
  QCOMPARE(project.plateNames().first(), QStringLiteral("Edited tower plate"));

  // An empty plate can still contain user work. Refusal or a successful
  // calibration must leave its name and scoped settings intact.
  project.clearProject();
  QVERIFY(project.setCurrentPlateIndex(0));
  const QString name = QStringLiteral("Custom plate");
  QVERIFY(project.renamePlate(0, name));
  QVERIFY(project.setPlateScopedOptionValue(0, "layer_height", 0.16));
  calibration.startCalibration(type);
  QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 30000);
  if (!done.first().first().toBool())
    QCOMPARE(project.modelCount(), 0);
  QCOMPARE(project.plateNames(), QStringList{name});
  QCOMPARE(project.plateScopedOptionValue(0, "layer_height").toDouble(), 0.16);
}

void E2EWorkflowTests::flowRateFineKeepsCoarseFilament()
{
  ScopedTestProfile profile;
  QVERIFY(profile.isValid());
  PresetService presets;
  QTemporaryDir userPresets;
  QVERIFY(userPresets.isValid());
  presets.setUserPresetDir(userPresets.path());
  const QString material = QStringLiteral("Flow test B");
  QVERIFY(presets.createCustomPreset(PresetService::FilamentCat, material,
      {{"nozzle_temperature", 229}, {"nozzle_temperature_initial_layer", 229},
       {"filament_flow_ratio", 0.97}}));
  ProjectService project;
  ConfigViewModel config(&presets, &project);
  const QString original = QStringLiteral("Flow active A");
  QVERIFY(presets.createCustomPreset(PresetService::FilamentCat, original,
      {{"nozzle_temperature", 207}, {"nozzle_temperature_initial_layer", 207},
       {"filament_flow_ratio", 1.02}}));
  config.setCurrentFilamentPreset(original);
  QCOMPARE(config.currentFilamentPreset(), original);
  SliceService slice(&project);
  CalibrationService service;
  service.setProjectService(&project);
  service.setSliceService(&slice);
  CalibrationViewModel vm(&service);
  vm.setPresetService(&presets);
  vm.setConfigViewModel(&config);
  QVERIFY(vm.selectItemById(QStringLiteral("flow_rate")));
  vm.setSelectedFilamentPreset(material);
  QSignalSpy done(&service, &CalibrationService::calibrationFinished);
  QSignalSpy failed(&slice, &SliceService::sliceFailed);
  for (int pass : {1, 2}) {
    if (pass == 1) {
      vm.startCalibration();
      vm.setSelectedFilamentPreset(original);
    } else {
      QVERIFY(vm.fineCalibrationAvailable());
      QCOMPARE(vm.currentFlowRate(), 0.97f);
      vm.setCurrentFlowRate(0.94f);
      vm.startFineCalibration();
    }
    QTRY_VERIFY_WITH_TIMEOUT(!done.isEmpty() || !failed.isEmpty(), 30000);
    QVERIFY2(failed.isEmpty(), qPrintable(failed.value(0).value(0).toString()));
    QVERIFY(done.takeFirst().first().toBool());
    QCOMPARE(service.flowRatePass(), pass);
    QCOMPARE(config.currentFilamentPreset(), original);
    QCOMPARE(vm.historyFilamentId(0), material);
    QFile file(slice.outputPath());
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto code = file.readAll();
    QCOMPARE(code.count(";LAYER_CHANGE"), 10);
    QVERIFY(code.contains("; nozzle_temperature = 229"));
    QVERIFY(code.contains(pass == 1 ? "; filament_flow_ratio = 0.97"
                                    : "; filament_flow_ratio = 0.94"));
    QCOMPARE(presets.presetValue(material, "filament_flow_ratio").toFloat(), 0.97f);
  }
  QVERIFY(!vm.fineCalibrationAvailable());
  vm.setCurrentFlowRate(0.96f);
  QVERIFY(vm.saveCalibrationResultToPreset());
  QCOMPARE(presets.presetValue(material, "filament_flow_ratio").toFloat(), 0.96f);
}

void E2EWorkflowTests::flowRateCoarseThenFineWithoutClearingPlate_data()
{
  QTest::addColumn<QString>("axis");
  QTest::addColumn<double>("tilt");
  QTest::newRow("flat") << QString{} << 0.;
  QTest::newRow("belt-x") << QStringLiteral("x") << 60.;
  QTest::newRow("belt-y") << QStringLiteral("y") << 45.;
  QTest::newRow("belt-y-negative") << QStringLiteral("y") << -45.;
}

void E2EWorkflowTests::flowRateCoarseThenFineWithoutClearingPlate()
{
#ifndef HAS_LIBSLIC3R
  QSKIP("Flow calibration requires libslic3r");
#else
  QFETCH(QString, axis);
  QFETCH(double, tilt);
  const bool belt = !axis.isEmpty();
  ProjectService project;
  SliceService slice(&project);
  CalibrationService calibration;
  calibration.setProjectService(&project);
  calibration.setSliceService(&slice);
  const double bedDepth = axis == "x" ? 300. : 220.;
  slice.setBedShape({QPointF(0, 0), QPointF(220, 0), QPointF(220, bedDepth), QPointF(0, bedDepth)});
  slice.setMergedPresetConfig({
      {"printable_height", 250.0}, {"nozzle_diameter", QVariantList{0.4}},
      {"layer_height", 0.16}, {"initial_layer_print_height", 0.2},
      {"belt_printer_infinite_y", false}, {"belt_printer", belt}, {"belt_slice_rotation", belt ? axis : QStringLiteral("x")},
      {"belt_slice_rotation_angle", tilt}, {"use_relative_e_distances", true}});
  const int type = calibration.calibTypeIndexById(QStringLiteral("flow_rate"));
  QVERIFY(type >= 0);
  QCOMPARE(project.modelCount(), 0);
  // A plate edit made by a loadingChanged handler is outside the mesh fingerprint.
  {
    ProjectService other;
    QSignalSpy loaded(&other, &ProjectService::loadFinished);
    connect(&other, &ProjectService::loadingChanged, &other, [&other] {
      if (!other.loading())
        QVERIFY(other.renamePlate(0, QStringLiteral("Keep this plate")));
    });
    QVERIFY(other.loadCalibrationModel(kObjPath, {}));
    QTRY_COMPARE_WITH_TIMEOUT(loaded.size(), 1, 10000);
    QVERIFY(!loaded.first().first().toBool());
    QCOMPARE(other.modelCount(), 0);
    QCOMPARE(other.plateNames().first(), QStringLiteral("Keep this plate"));
  }
  for (int pass : {1, 2}) {
    const QString asset = QStringLiteral(":/qml/assets/calib/flowrate-test-pass%1.3mf").arg(pass);
    QVERIFY2(QFile::exists(asset), qPrintable(asset));
    if (pass == 2) {
      QVERIFY(project.modelCount() > 0);
      calibration.setFlowRatePass(2);
      if (!belt) {
        // Cancelling the replacement must not revoke the first pass.
        const auto coarse = project.projectStateFingerprint();
        QSignalSpy cancelled(&project, &ProjectService::loadFinished);
        const auto callback = connect(&project, &ProjectService::loadingChanged, &calibration, [&] {
          if (!project.loading())
            calibration.cancelCalibration();
        });
        calibration.startCalibration(type);
        QTRY_COMPARE_WITH_TIMEOUT(cancelled.size(), 1, 30000);
        disconnect(callback);
        QVERIFY(!cancelled.first().first().toBool());
        QCOMPARE(project.projectStateFingerprint(), coarse);
      }
    }
    QCOMPARE(calibration.flowRatePass(), pass);
    QSignalSpy loaded(&project, &ProjectService::loadFinished);
    QSignalSpy finished(&slice, &SliceService::sliceFinished);
    QSignalSpy failed(&slice, &SliceService::sliceFailed);
    QSignalSpy done(&calibration, &CalibrationService::calibrationFinished);
    calibration.startCalibration(type);
    QVERIFY2(calibration.isRunning() || !done.isEmpty(), qPrintable(asset));
    QTRY_VERIFY_WITH_TIMEOUT(!done.isEmpty() || !failed.isEmpty(), 120000);
    QVERIFY2(failed.isEmpty(), qPrintable(failed.value(0).value(0).toString()));
    QCOMPARE(done.size(), 1);
    QVERIFY2(done.first().first().toBool(), qPrintable(asset));
    QVERIFY(!calibration.isRunning());
    QCOMPARE(loaded.size(), 1);
    QVERIFY(loaded.first().first().toBool());
    QCOMPARE(finished.size(), 1);

    QFile file(slice.outputPath());
    QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.errorString()));
    const QByteArray code = file.readAll();
    if (belt) {
      QVERIFY(code.contains(";TYPE:Support"));
    } else {
      QCOMPARE(code.count(";LAYER_CHANGE"), 10);
    }
    QCOMPARE(project.modelCount(), pass == 1 ? 9 : 10);

    // Archimedean chords use short segments. Compare each coupon's median
    // extrusion per mm to the neutral coupon, excluding very short turns.
    Slic3r::GCodeConfig config;
    config.use_relative_e_distances.value = true;
    Slic3r::GCodeReader reader;
    reader.apply_config(config);
    QMap<QString, QList<double>> rates;
    QMap<QString, Slic3r::BoundingBoxf> footprints;
    // Identity G-code axis remap. Undo the gantry scale to measure all
    // deposited paths, including the support wedge, in bed coordinates.
    const double scale = std::abs(std::sin(tilt * M_PI / 180.));
    QString coupon;
    bool top = false;
    reader.parse_buffer(code.toStdString(), [&](Slic3r::GCodeReader &state,
                                               const Slic3r::GCodeReader::GCodeLine &line) {
      const auto &raw = line.raw();
      if (raw.rfind("; printing object ", 0) == 0)
        coupon = QString::fromStdString(raw).section(QLatin1Char(' '), 3, 3);
      if (raw.rfind("; stop printing object ", 0) == 0)
        coupon.clear();
      if (raw.rfind(";TYPE:", 0) == 0)
        top = raw.rfind(";TYPE:Top surface", 0) == 0;
      if (belt && !coupon.isEmpty() && line.cmd_is("G1") && line.extruding(state) && line.dist_XY(state) > 0) {
        auto &bounds = footprints[coupon];
        const auto deposit = [&](double x, double y) {
          bounds.merge(Slic3r::Vec2d(axis == "y" ? scale * x : x, axis == "x" ? scale * y : y));
        };
        deposit(state.x(), state.y());
        deposit(line.new_X(state), line.new_Y(state));
      }
      if (!coupon.isEmpty() && top && line.cmd_is("G1") && line.extruding(state)) {
        // Restore the length on the tilted slice plane. Machine XY alone
        // preserves that length only at 45 degrees with identity remapping.
        double distance = line.dist_XY(state);
        if (belt) {
          const double stretch = scale / std::cos(tilt * M_PI / 180.);
          distance = std::hypot((line.new_X(state) - state.x()) * (axis == "y" ? stretch : 1.),
                                (line.new_Y(state) - state.y()) * (axis == "x" ? stretch : 1.));
        }
        if (distance >= 0.5)
          rates[coupon].append(line.dist_E(state) / distance);
      }
    });
    QCOMPARE(rates.size(), project.modelCount());
    if (belt) {
      QCOMPARE(footprints.size(), project.modelCount());
      for (auto a = footprints.cbegin(); a != footprints.cend(); ++a) {
        QVERIFY(a->min.x() >= 0 && a->max.x() <= 220 && a->min.y() >= 0 && a->max.y() <= bedDepth);
        for (auto b = footprints.cbegin(); b != a; ++b) {
          const auto gap = (a->min.cwiseMax(b->min) - a->max.cwiseMin(b->max)).maxCoeff();
          QVERIFY2(gap >= 5., qPrintable(QStringLiteral("%1 to %2 gap %3").arg(a.key(), b.key()).arg(gap)));
        }
      }
    }
    QMap<QString, double> medians;
    for (auto it = rates.begin(); it != rates.end(); ++it) {
      auto &samples = it.value();
      QVERIFY2(samples.size() >= 50, qPrintable(it.key()));
      std::sort(samples.begin(), samples.end());
      medians.insert(it.key(), samples.at(samples.size() / 2));
    }
    const double neutral = medians.value(QStringLiteral("flowrate_0"));
    QVERIFY(neutral > 0);
    for (int percent = pass == 1 ? -20 : -9; percent <= (pass == 1 ? 20 : 0);
         percent += pass == 1 ? 5 : 1) {
      const QString key = QStringLiteral("flowrate_%1").arg(percent).replace('-', 'm');
      const double ratio = medians.value(key) / neutral;
      QVERIFY2(std::abs(ratio - (1.0 + percent / 100.0)) < 0.002,
               qPrintable(QStringLiteral("%1 measured ratio %2").arg(key).arg(ratio)));
    }
    qInfo() << "Flow pass" << pass << "top E/mm" << medians;
  }

  // A change between dispatch and queued delivery must win over the reload.
  calibration.setFlowRatePass(1);
  QSignalSpy done(&calibration, &CalibrationService::calibrationFinished);
  calibration.startCalibration(type);
  QVERIFY(project.loading());
  QVERIFY(project.renameObject(0, QStringLiteral("Edited coupon")));
  const auto edited = project.projectStateFingerprint();
  QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 10000);
  QVERIFY(!done.takeFirst().first().toBool());
  QCOMPARE(project.projectStateFingerprint(), edited);
  QVERIFY(!slice.slicing());
  calibration.startCalibration(type);
  QCOMPARE(done.size(), 1);
  QVERIFY(!done.first().first().toBool());
  QCOMPARE(project.projectStateFingerprint(), edited);
  QVERIFY(project.objectNames().contains(QStringLiteral("Edited coupon")));
#endif
}

void E2EWorkflowTests::volumetricTowerUsesPhysicalFlow_data()
{
  QTest::addColumn<QRectF>("bed");
  QTest::newRow("standard") << QRectF(0, 0, 220, 220);
  QTest::newRow("narrow") << QRectF(0, 0, 120, 220);
  QTest::newRow("offset") << QRectF(-60, -110, 120, 220);
}

void E2EWorkflowTests::volumetricTowerUsesPhysicalFlow()
{
  QFETCH(QRectF, bed);
  ProjectService project;
  project.setBedSize(qRound(bed.width()), qRound(bed.height()));
  project.setExtruderPrintVolumes({}, {}, {{bed.left(), bed.top()}, {bed.right(), bed.top()},
                                          {bed.right(), bed.bottom()}, {bed.left(), bed.bottom()}}, 250.0);
  SliceService slice(&project);
  CalibrationService service;
  service.setProjectService(&project);
  service.setSliceService(&slice);
  slice.setBedShape({bed.topLeft(), bed.topRight(), bed.bottomRight(), bed.bottomLeft()});
  slice.setMergedPresetConfig({{"printable_height", 250.0}, {"nozzle_diameter", QVariantList{0.4}},
      {"max_layer_height", QVariantList{0.28}}, {"layer_height", 0.2},
      {"initial_layer_print_height", 0.2}, {"use_relative_e_distances", true},
      {"filament_flow_ratio", QVariantList{0.95}}, {"filament_max_volumetric_speed", QVariantList{4.0}}});
  const int type = service.calibTypeIndexById(QStringLiteral("max_volumetric_speed"));
  QVERIFY(type >= 0);
  QFile asset(":/qml/assets/calib/SpeedTestStructure.drc");
  QFile pinned(QStringLiteral(QT_TESTCASE_SOURCEDIR "/third_party/OrcaSlicer/resources/calib/volumetric_speed/SpeedTestStructure.drc"));
  QVERIFY(asset.open(QIODevice::ReadOnly) && pinned.open(QIODevice::ReadOnly));
  QCOMPARE(asset.readAll(), pinned.readAll());
  service.setCalibRange(type, 5, 9, 0.5);
  QSignalSpy done(&service, &CalibrationService::calibrationFinished);
  QSignalSpy failed(&slice, &SliceService::sliceFailed);
  service.startCalibration(type);
  QTRY_VERIFY_WITH_TIMEOUT(!done.isEmpty(), 30000);
  QVERIFY2(done.first().first().toBool(), qPrintable(failed.value(0).value(0).toString()));
  QCOMPARE(project.plateCount(), 1);
  // The slice overlay recentres its copy, so check the editable tower too.
  QCOMPARE(project.modelCount(), 1);
  const auto bounds = project.rawModel()->objects.front()->instance_bounding_box(0);
  QVERIFY(bounds.defined);
  QCOMPARE(qRound(bounds.center().x() * 1000), qRound(bed.center().x() * 1000));
  QCOMPARE(qRound(bounds.center().y() * 1000), qRound(bed.center().y() * 1000));
  QFile file(slice.outputPath());
  QVERIFY(file.open(QIODevice::ReadOnly));
  const auto code = file.readAll();
  QVERIFY(code.contains("; spiral_mode = 1"));
  Slic3r::GCodeConfig config;
  config.use_relative_e_distances.value = true;
  Slic3r::GCodeReader reader;
  reader.apply_config(config);
  double z = 0;
  bool outer = false;
  QMap<int, int> feeds;
  float minX = bed.right(), maxX = bed.left();
  float minY = bed.bottom(), maxY = bed.top();
  reader.parse_buffer(code.toStdString(), [&](Slic3r::GCodeReader &state,
                                             const Slic3r::GCodeReader::GCodeLine &line) {
    if (line.raw().rfind(";Z:", 0) == 0)
      z = std::stod(line.raw().substr(3));
    if (line.raw().rfind(";TYPE:", 0) == 0)
      outer = line.raw().rfind(";TYPE:Outer wall", 0) == 0;
    if (!outer || !line.cmd_is("G1") || !line.extruding(state) || line.dist_XY(state) <= 0)
      return;
    if (line.dist_XY(state) > 1)
      feeds[qRound(z * 1000)] = qRound(line.new_F(state));
    minX = std::min({minX, state.x(), line.new_X(state)});
    maxX = std::max({maxX, state.x(), line.new_X(state)});
    minY = std::min({minY, state.y(), line.new_Y(state)});
    maxY = std::max({maxY, state.y(), line.new_Y(state)});
  });
  QVERIFY(feeds.size() >= 30);
  QVERIFY(std::abs(feeds.lastKey() - 10000) <= 160);
  const double area = Slic3r::Flow(0.70f, 0.32f, 0.4f).mm3_per_mm() * 0.95;
  for (auto it = feeds.cbegin(); it != feeds.cend(); ++it)
    if (it.key() > 1000)
      QCOMPARE(it.value(), 60 * qRound((5 + it.key() * 0.0005) / area));

  const QRectF walls(QPointF(minX, minY), QPointF(maxX, maxY));
  QVERIFY2(bed.adjusted(5, 5, -5, -5).contains(walls),
           qPrintable(QString("X=%1..%2 Y=%3..%4").arg(minX).arg(maxX).arg(minY).arg(maxY)));
  if (bed.width() == 120) {
    QVERIFY(walls.width() > bed.width() - 12);
    return;
  }
  project.clearProject();
  QSignalSpy loaded(&project, &ProjectService::loadFinished);
  QVERIFY(project.loadFile(kObjPath));
  QTRY_VERIFY_WITH_TIMEOUT(!loaded.isEmpty(), 10000);
  QVERIFY(loaded.first().first().toBool());
  const auto normal = sliceAndReadGcode(slice, project, "after_volume_tower", nullptr);
  QVERIFY2(normal.ok, qPrintable(normal.failReason));
  QVERIFY(normal.gcode.contains("; filament_max_volumetric_speed = 4\n"));
  QVERIFY(normal.gcode.contains("; spiral_mode = 0"));
  QVERIFY(normal.gcode.contains("; max_layer_height = 0.28"));
}

void E2EWorkflowTests::pressureAdvancePatternCancelAndRetry_data()
{
  QTest::addColumn<bool>("edited");
  QTest::newRow("unchanged") << false;
  QTest::newRow("movedHandle") << true;
}

void E2EWorkflowTests::pressureAdvancePatternCancelAndRetry()
{
  QFETCH(bool, edited);
  ProjectService project;
  SliceService slice(&project);
  applyMinimalPrinterConfig(slice, project);
  CalibrationService service;
  service.setProjectService(&project);
  service.setSliceService(&slice);
  const int type = service.calibTypeIndexById(QStringLiteral("pa_pattern"));
  QVERIFY(type >= 0);
  QSignalSpy done(&service, &CalibrationService::calibrationFinished);
  QSignalSpy finished(&slice, &SliceService::sliceFinished);
  service.startCalibration(type);
  QVERIFY(slice.slicing());
  service.cancelCalibration();
  QTRY_VERIFY_WITH_TIMEOUT(!slice.slicing(), 30000);
  QVERIFY(!service.isRunning());
  QCOMPARE(slice.sliceState(), SliceService::State::Cancelled);
  QVERIFY(done.isEmpty() && finished.isEmpty());
  QVERIFY(slice.outputPath().isEmpty() && !slice.hasPlateResult(0));

  // Moving the handle keeps the object count unchanged but transfers ownership.
  QCOMPARE(project.modelCount(), 1);
  if (edited)
    QVERIFY(project.setObjectPosition(0, 70.0f, 0.0f, -90.0f));
  const auto fingerprint = project.projectStateFingerprint();
  service.startCalibration(type);
  QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 30000);
  QCOMPARE(done.first().first().toBool(), !edited);
  QCOMPARE(finished.size(), edited ? 0 : 1);
  QVERIFY(!slice.slicing());
  QCOMPARE(project.modelCount(), 1);
  if (edited)
    QCOMPARE(project.projectStateFingerprint(), fingerprint);
}

void E2EWorkflowTests::pressureAdvancePatternSlicesKlipperWalls_data()
{
  QTest::addColumn<bool>("multiple");
  QTest::newRow("single") << false;
  QTest::newRow("twoSpeedsTwoAccelerations") << true;
}

void E2EWorkflowTests::pressureAdvancePatternSlicesKlipperWalls()
{
  QFETCH(bool, multiple);
  ProjectService project;
  const int size = multiple ? 400 : 220;
  project.setBedSize(size, size);
  SliceService slice(&project);
  CalibrationService service;
  service.setProjectService(&project);
  service.setSliceService(&slice);
  slice.setBedShape({QPointF(0, 0), QPointF(size, 0), QPointF(size, size), QPointF(0, size)});
  slice.setMergedPresetConfig({{"printable_height", 250.0}, {"nozzle_diameter", QVariantList{0.4}},
      {"filament_diameter", QVariantList{1.75}}, {"filament_flow_ratio", QVariantList{1.0}},
      {"layer_height", 0.2}, {"initial_layer_print_height", 0.2}, {"gcode_flavor", "klipper"},
      {"use_relative_e_distances", true}, {"enable_pressure_advance", QVariantList{false}},
      {"wall_loops", 2}});
  const int type = service.calibTypeIndexById(QStringLiteral("pa_pattern"));
  QVERIFY(type >= 0);
  service.setCalibRange(type, 0, 0.08, 0.005);
  if (multiple) {
    QVERIFY(service.setCalibParam(type, "speeds", QStringLiteral("40,60")));
    QVERIFY(service.setCalibParam(type, "accelerations", QStringLiteral("500,800")));
  }
  QSignalSpy done(&service, &CalibrationService::calibrationFinished);
  QSignalSpy failed(&slice, &SliceService::sliceFailed);
  QCOMPARE(project.modelCount(), 0);
  service.startCalibration(type);
  QTRY_VERIFY_WITH_TIMEOUT(!done.isEmpty(), 30000);
  QVERIFY2(done.first().first().toBool(), qPrintable(failed.value(0).value(0).toString()));
  QFile file(slice.outputPath());
  QVERIFY(file.open(QIODevice::ReadOnly));

  // calib.cpp generate_custom_gcodes: PA for the frame, labels, each group of
  // three chevrons and the final reset. Associate actual extrusion with each PA.
  using Motion = QPair<int, int>; // G1 F (mm/min), Klipper ACCEL (mm/s²)
  struct Command {
    int layer;
    int pa;
    QList<QPointF> legs;
    QSet<Motion> motions;
  };
  QList<Command> commands;
  QList<int> heights;
  const QByteArray prefix("SET_PRESSURE_ADVANCE ADVANCE=");
  const QByteArray accelPrefix("SET_VELOCITY_LIMIT ACCEL=");
  int acceleration = 0;
  Slic3r::GCodeConfig config;
  config.use_relative_e_distances.value = true;
  Slic3r::GCodeReader reader;
  reader.apply_config(config);
  reader.parse_buffer(file.readAll().toStdString(), [&](Slic3r::GCodeReader &state,
                                                       const Slic3r::GCodeReader::GCodeLine &line) {
    if (line.raw().rfind(";Z:", 0) == 0)
      heights.append(qRound(std::stod(line.raw().substr(3)) * 1000));
    if (heights.isEmpty())
      return;
    if (line.raw().rfind(accelPrefix.constData(), 0) == 0) {
      acceleration = QByteArray::fromStdString(line.raw()).mid(accelPrefix.size()).split(' ').first().toInt();
    } else if (line.raw().rfind(prefix.constData(), 0) == 0) {
      bool ok = false;
      const double pa = QByteArray::fromStdString(line.raw()).mid(prefix.size()).split(';').first().toDouble(&ok);
      commands.append(Command{int(heights.size()), ok ? qRound(pa * 1000000) : -1, {}, {}});
    } else if (!commands.isEmpty() && line.cmd_is("G1") && line.extruding(state)
               && std::abs(line.dist_X(state)) > 15 && line.dist_Y(state) > 15) {
      commands.last().motions.insert({qRound(line.new_F(state)), acceleration});
      commands.last().legs.append(QPointF(line.dist_X(state), line.dist_Y(state)));
    }
  });
  QCOMPARE(heights, (QList<int>{200, 400, 600, 800}));
  // calib.hpp: four layers, 17 inclusive PA values, 30 mm sides at 45 degrees.
  constexpr int patterns = 17;
  const int copies = multiple ? 4 : 1;
  QCOMPARE(commands.size(), copies * (4 * patterns + 3));
  int index = 0;
  for (int layer = 0; layer < 4; ++layer) {
    // Each layer merges all handles. Only layers above the anchor use the
    // requested pairs. Arrangement order and the preceding trick line vary.
    QSet<Motion> remaining;
    if (multiple && layer > 0)
      remaining = {{40 * 60, 500}, {60 * 60, 500}, {40 * 60, 800}, {60 * 60, 800}};
    for (int copy = 0; copy < copies; ++copy) {
      if (layer < 2)
        QCOMPARE(commands.at(index++).pa, 0);
      QSet<Motion> sweep;
      for (int j = 0; j < patterns; ++j) {
        const auto &command = commands.at(index++);
        QCOMPARE(command.layer, layer + 1);
        QCOMPARE(command.pa, j * 5000);
        QCOMPARE(command.legs.size(), 6);
        sweep.unite(command.motions);
        for (int k = 0; k < 6; ++k) {
          const auto leg = command.legs.at(k);
          // The first layer reserves two line spacings and 2/3 of a 140% line.
          constexpr double width = 0.4 * 1.4;
          const double inset = 2 * (width - 0.2 * (1 - std::acos(-1.0) / 4)) + width * 2 / 3;
          const double projection = 30 / std::sqrt(2.0) - (layer ? 0 : inset);
          QVERIFY(std::abs(leg.y() - projection) < 0.01);
          QVERIFY(std::abs(leg.x() - (k % 2 ? -leg.y() : leg.y())) < 0.01);
        }
      }
      if (multiple && layer > 0) {
        QCOMPARE(sweep.size(), 1);
        QVERIFY(remaining.remove(*sweep.cbegin()));
      }
      if (layer == 3)
        QCOMPARE(commands.at(index++).pa, 0);
    }
    QVERIFY(remaining.isEmpty());
  }

  // An ordinary batch must render the project, even if this plate still has
  // a valid calibration preview and export file.
  file.close();
  QSignalSpy batch(&slice, &SliceService::sliceAllCompleted);
  slice.startSliceAllPlates({0});
  QTRY_COMPARE_WITH_TIMEOUT(batch.size(), 1, 30000);
  QCOMPARE(batch.first().at(0).toInt(), 1);
  QVERIFY(slice.outputPath() != file.fileName());
  QFile ordinary(slice.outputPath());
  QVERIFY(ordinary.open(QIODevice::ReadOnly));
  QVERIFY(!ordinary.readAll().contains(prefix));

  project.clearProject();
  QSignalSpy loaded(&project, &ProjectService::loadFinished);
  QVERIFY(project.loadFile(kObjPath));
  QTRY_VERIFY_WITH_TIMEOUT(!loaded.isEmpty(), 10000);
  QVERIFY(loaded.first().first().toBool());
  const auto normal = sliceAndReadGcode(slice, project, "after_pa_pattern", nullptr);
  QVERIFY2(normal.ok, qPrintable(normal.failReason));
  QVERIFY(!normal.gcode.contains(QLatin1String(prefix)));
  QVERIFY(normal.gcode.contains("; wall_loops = 2\n"));
}

void E2EWorkflowTests::pressureAdvanceTowerSlicesKlipperBands()
{
  ProjectService project;
  SliceService slice(&project);
  CalibrationService service;
  service.setProjectService(&project);
  service.setSliceService(&slice);
  slice.setBedShape({{0, 0}, {220, 0}, {220, 220}, {0, 220}});
  slice.setMergedPresetConfig({{"printable_height", 250.0}, {"nozzle_diameter", QVariantList{0.4}},
      {"layer_height", 0.2}, {"initial_layer_print_height", 0.2}, {"gcode_flavor", "klipper"},
      {"enable_pressure_advance", QVariantList{false}}, {"wall_loops", 3},
      {"slow_down_layer_time", QVariantList{12.0}}});
  const int type = service.calibTypeIndexById(QStringLiteral("pa_tower"));
  QVERIFY(type >= 0);
  service.setCalibRange(type, 0, 0.02, 0.005);
  QSignalSpy done(&service, &CalibrationService::calibrationFinished);
  QSignalSpy failed(&slice, &SliceService::sliceFailed);
  service.startCalibration(type);
  QTRY_VERIFY_WITH_TIMEOUT(!done.isEmpty(), 30000);
  QVERIFY2(done.first().first().toBool(), qPrintable(failed.value(0).value(0).toString()));
  QFile file(slice.outputPath());
  QVERIFY(file.open(QIODevice::ReadOnly));
  const QByteArray prefix("SET_PRESSURE_ADVANCE ADVANCE=");
  int layers = 0, commands = 0;
  for (const auto &line : file.readAll().split('\n')) {
    if (line.startsWith(";Z:")) {
      QCOMPARE(commands, layers);
      ++layers;
      QCOMPARE(qRound(line.mid(3).toDouble() * 1000), layers * 200);
    } else if (layers && line.startsWith(prefix)) {
      QCOMPARE(commands + 1, layers);
      bool ok = false;
      const double pa = line.mid(prefix.size()).split(';').first().toDouble(&ok);
      QVERIFY2(ok, line.constData());
      // Five equal bands across 25 layers, including the top layer at 5 mm.
      QCOMPARE(qRound(pa * 1000000), (commands / 5) * 5000);
      ++commands;
    }
  }
  QCOMPARE(layers, 25);
  QCOMPARE(commands, layers);

  project.clearProject();
  QSignalSpy loaded(&project, &ProjectService::loadFinished);
  QVERIFY(project.loadFile(kObjPath));
  QTRY_VERIFY_WITH_TIMEOUT(!loaded.isEmpty(), 10000);
  QVERIFY(loaded.first().first().toBool());
  const auto normal = sliceAndReadGcode(slice, project, "after_pa_tower", nullptr);
  QVERIFY2(normal.ok, qPrintable(normal.failReason));
  QVERIFY(!normal.gcode.contains(QLatin1String(prefix)));
  QVERIFY(normal.gcode.contains("; wall_loops = 3\n"));
  QVERIFY(normal.gcode.contains("; slow_down_layer_time = 12\n"));
}

void E2EWorkflowTests::vfaTowerSlicesSpeedBands()
{
  QFile asset(":/qml/assets/calib/vfa.drc");
  QFile pinned(QStringLiteral(QT_TESTCASE_SOURCEDIR "/third_party/OrcaSlicer/resources/calib/vfa/vfa.drc"));
  QVERIFY(asset.open(QIODevice::ReadOnly) && pinned.open(QIODevice::ReadOnly));
  QCOMPARE(asset.readAll(), pinned.readAll());
  ProjectService project;
  SliceService slice(&project);
  CalibrationService service;
  service.setProjectService(&project);
  service.setSliceService(&slice);
  slice.setBedShape({QPointF(0, 0), QPointF(220, 0), QPointF(220, 220), QPointF(0, 220)});
  slice.setMergedPresetConfig({{"printable_height", 250.0}, {"nozzle_diameter", QVariantList{0.4}},
      {"layer_height", 0.16}, {"initial_layer_print_height", 0.24}, {"wall_loops", 3},
      {"use_relative_e_distances", true}, {"filament_max_volumetric_speed", QVariantList{20.0}}});
  const int type = service.calibTypeIndexById(QStringLiteral("vfa_tower"));
  QVERIFY(type >= 0);
  service.setCalibRange(type, 40, 70, 10);
  QSignalSpy done(&service, &CalibrationService::calibrationFinished);
  QSignalSpy failed(&slice, &SliceService::sliceFailed);
  service.startCalibration(type);
  QTRY_VERIFY_WITH_TIMEOUT(!done.isEmpty(), 30000);
  QVERIFY2(done.first().first().toBool(), qPrintable(failed.value(0).value(0).toString()));
  QFile file(slice.outputPath());
  QVERIFY(file.open(QIODevice::ReadOnly));
  const auto code = file.readAll();
  // SpiralVase::process_layer appends a tapered pass at the same final Z for relative E.
  QList<int> heights;
  for (const auto &line : code.split('\n'))
    if (line.startsWith(";Z:"))
      heights.append(qRound(line.mid(3).toDouble() * 1000));
  QCOMPARE(heights.size(), 101);
  for (int i = 0; i < 100; ++i)
    QCOMPARE(heights[i], (i + 1) * 200);
  QCOMPARE(heights.last(), 20000);
  QVERIFY(code.contains("; spiral_mode = 1"));
  Slic3r::GCodeConfig config;
  config.use_relative_e_distances.value = true;
  Slic3r::GCodeReader reader;
  reader.apply_config(config);
  int layer = 0;
  bool outer = false;
  QMap<int, int> feeds;
  reader.parse_buffer(code.toStdString(), [&](Slic3r::GCodeReader &state,
                                             const Slic3r::GCodeReader::GCodeLine &line) {
    if (line.raw().rfind(";LAYER_CHANGE", 0) == 0)
      ++layer;
    if (line.raw().rfind(";TYPE:", 0) == 0)
      outer = line.raw().rfind(";TYPE:Outer wall", 0) == 0;
    if (outer && line.cmd_is("G1") && line.extruding(state) && line.dist_XY(state) > 0.5f)
      feeds[layer] = qRound(line.new_F(state));
  });
  for (int i = 2; i <= 100; ++i)
    QCOMPARE(feeds.value(i), (40 + 10 * ((i - 1) / 25)) * 60);

  OWzx::CalibrationMaterial material;
  material.merged = {{"nozzle_diameter", QVariantList{0.4}}, {"layer_height", 0.16},
                     {"outer_wall_line_width", 0.42}, {"filament_max_volumetric_speed", QVariantList{10.0}},
                     {"min_layer_height", QVariantList{0.08}}, {"max_layer_height", QVariantList{0.28}}};
  const QList<double> candidates{0.04, 0.12, 0.08, 0.16, 0.2};
  const auto adjusted = OWzx::planVfa(material, 40, 200, 10, true, true, candidates);
  QCOMPARE(adjusted.action, OWzx::VfaPlan::ReduceHeight);
  QCOMPARE(adjusted.layerHeight, 0.12);
  const auto reduced = OWzx::planVfa(material, 40, 400, 10, true, true, candidates);
  QCOMPARE(reduced.action, OWzx::VfaPlan::ReduceSpeed);
  QCOMPARE(reduced.layerHeight, 0.08);
  QCOMPARE(reduced.end, 310.0);
  const auto manual = OWzx::planVfa(material, 40, 400, 10, false, true, candidates);
  QCOMPARE(manual.action, OWzx::VfaPlan::WarnLimit);
  QCOMPARE(manual.layerHeight, 0.16);
}

void E2EWorkflowTests::motionCalibrationTowerSweeps_data()
{
  QTest::addColumn<QString>("mode");
  QTest::addColumn<int>("tower");
  QTest::addColumn<QString>("flavor");
  QTest::newRow("klipper-ringing") << QStringLiteral("input_shaping_freq") << 0 << QStringLiteral("klipper");
  QTest::newRow("klipper-fast") << QStringLiteral("input_shaping_damp") << 1 << QStringLiteral("klipper");
  QTest::newRow("rrf-fast") << QStringLiteral("input_shaping_damp") << 1 << QStringLiteral("reprapfirmware");
  QTest::newRow("marlin2-scv-v2") << QStringLiteral("cornering") << 2 << QStringLiteral("marlin2");
}

void E2EWorkflowTests::motionCalibrationTowerSweeps()
{
  QFETCH(QString, mode);
  QFETCH(int, tower);
  QFETCH(QString, flavor);
  const bool rrf = flavor == "reprapfirmware";
  const bool jd = mode == "cornering";
  const bool freq = mode == "input_shaping_freq";
  ProjectService project;
  SliceService slice(&project);
  CalibrationService service;
  service.setProjectService(&project);
  service.setSliceService(&slice);
  slice.setBedShape({{0, 0}, {220, 0}, {220, 220}, {0, 220}});
  slice.setMergedPresetConfig({{"printable_height", 250.0}, {"nozzle_diameter", QVariantList{0.4}},
      {"layer_height", 0.2}, {"initial_layer_print_height", 0.2}, {"use_relative_e_distances", true},
      {"gcode_flavor", flavor}, {"machine_max_junction_deviation", QVariantList{0.05}}});
  const int type = service.calibTypeIndexById(mode);
  QVERIFY(type >= 0);
  QVERIFY(service.setCalibParam(type, "test_model", tower));
  if (mode == "input_shaping_damp") {
    QVERIFY(service.setCalibParam(type, "freq_start_x", 37.0));
    QVERIFY(service.setCalibParam(type, "freq_start_y", 53.0));
  }
  QSignalSpy done(&service, &CalibrationService::calibrationFinished);
  QSignalSpy failed(&slice, &SliceService::sliceFailed);
  QCOMPARE(project.modelCount(), 0);
  service.startCalibration(type);
  QTRY_VERIFY_WITH_TIMEOUT(!done.isEmpty(), 60000);
  QVERIFY2(done.first().first().toBool(), qPrintable(failed.value(0).value(0).toString()));
  QCOMPARE(project.modelCount(), 1);
  QFile file(slice.outputPath());
  QVERIFY(file.open(QIODevice::ReadOnly));
  const auto code = file.readAll();
  QVERIFY(code.contains("; spiral_mode = 1"));

  // GCode.cpp:6913-6943 initializes the shaper on layer index 1. The
  // spiral taper repeats the last Z, so count each physical height once.
  QList<QByteArray> commands;
  QByteArray lastZ;
  for (const auto &line : code.split('\n')) {
    if (line.startsWith(";Z:") && line != lastZ) {
      lastZ = line;
      commands.append(QByteArray{});
    } else if (!commands.isEmpty() && (line.startsWith("SET_INPUT_SHAPER ") || line.startsWith("M205 J") || line.startsWith("M593 "))) {
      commands.last() += line + '\n';
    }
  }
  QVERIFY(commands.size() > 2);
  if (freq)
    QVERIFY(commands.at(1).contains("DAMPING_RATIO_X=0.150 DAMPING_RATIO_Y=0.150"));
  else if (rrf) {
    QVERIFY(commands.at(1).contains("M593 F37.00"));
    QVERIFY(!code.contains("M593 F53.00"));
  } else if (!jd) {
    QVERIFY(commands.at(1).contains("SHAPER_FREQ_X=37.00"));
    QVERIFY(commands.at(1).contains("SHAPER_FREQ_Y=53.00"));
  }
  const QRegularExpression sweep(rrf ? QStringLiteral(R"(M593 S([\d.]+))")
      : jd ? QStringLiteral(R"(M205 J([\d.]+))")
      : freq ? QStringLiteral(R"(SHAPER_FREQ_X=([\d.]+) SHAPER_FREQ_Y=([\d.]+))")
             : QStringLiteral(R"(DAMPING_RATIO_X=([\d.]+) DAMPING_RATIO_Y=([\d.]+))"));
  for (int i = 2; i < commands.size(); ++i) {
    const auto match = sweep.match(QString::fromLatin1(commands.at(i)));
    QVERIFY2(match.hasMatch(), commands.at(i).constData());
    const double fraction = double(i) / (commands.size() - 1);
    const double expected = freq ? 15 + 95 * fraction : (jd ? 0.25 : 0.40) * fraction;
    QVERIFY2(qAbs(match.captured(1).toDouble() - expected) <= (freq ? 0.00501 : 0.000501),
             qPrintable(QString("layer %1 expected %2, got %3").arg(i).arg(expected).arg(match.captured(0))));
    if (!jd && !rrf)
      QCOMPARE(match.captured(1), match.captured(2));
  }
}

void E2EWorkflowTests::temperatureTowerUsesDescendingBands_data()
{
  QTest::addColumn<double>("nozzle");
  QTest::addColumn<bool>("resize");
  QTest::addColumn<int>("height");
  QTest::addColumn<int>("layers");
  QTest::addColumn<bool>("belt");
  QTest::newRow("PLA-default") << 0.4 << true << 90 << 450 << false;
  QTest::newRow("PETG-scaled") << 0.6 << true << 75 << 250 << false;
  QTest::newRow("PETG-reference") << 0.6 << false << 50 << 250 << false;
  QTest::newRow("PLA-belt-x-45") << 0.4 << true << 0 << 0 << true;
}

void E2EWorkflowTests::temperatureTowerUsesDescendingBands()
{
  QFETCH(double, nozzle);
  QFETCH(bool, resize);
  QFETCH(int, height);
  QFETCH(int, layers);
  QFETCH(bool, belt);
  ProjectService project;
  SliceService slice(&project);
  CalibrationService calibration;
  calibration.setProjectService(&project);
  calibration.setSliceService(&slice);
  slice.setBedShape({QPointF(0, 0), QPointF(220, 0), QPointF(220, 220), QPointF(0, 220)});
  QHash<QString, QVariant> config{{"printable_height", 250.0}, {"nozzle_diameter", QVariantList{nozzle}},
      {"layer_height", resize ? 0.16 : 0.2}, {"initial_layer_print_height", resize ? 0.24 : 0.2},
      {"nozzle_temperature", QVariantList{207}}, {"nozzle_temperature_initial_layer", QVariantList{211}}};
  if (belt)
    config.insert({{"belt_printer", true}, {"belt_slice_rotation", "x"},
                   {"belt_slice_rotation_angle", 45.0}, {"gcode_label_objects", true}});
  slice.setMergedPresetConfig(config);
  const int type = calibration.calibTypeIndexById(QStringLiteral("temp_tower"));
  QVERIFY(type >= 0);
  CalibrationViewModel vm(&calibration);
  QVERIFY(vm.selectItemById(QStringLiteral("temp_tower")));
  const bool pla = nozzle == 0.4;
  if (pla) {
    QFile asset(":/qml/assets/calib/temperature_tower.drc");
    QFile pinned(QStringLiteral(QT_TESTCASE_SOURCEDIR "/third_party/OrcaSlicer/resources/calib/temperature_tower/temperature_tower.drc"));
    QVERIFY(asset.open(QIODevice::ReadOnly) && pinned.open(QIODevice::ReadOnly));
    QVERIFY(asset.readAll() == pinned.readAll());
  } else
    vm.selectTemperatureRange(vm.temperatureRangeChoices().indexOf(QStringLiteral("PETG")));
  QVERIFY(vm.setCalibParam("nozzle_based_resize", resize));
  if (belt) {
    QCOMPARE(calibration.calibParam(type, "test_model").toInt(), 0);
    vm.setCalibEnd(220);
  }
  QSignalSpy done(&calibration, &CalibrationService::calibrationFinished);
  QSignalSpy failed(&slice, &SliceService::sliceFailed);
  vm.startCalibration();
  QTRY_VERIFY_WITH_TIMEOUT(!done.isEmpty(), 30000);
  QVERIFY2(done.takeFirst().first().toBool(), qPrintable(failed.value(0).value(0).toString()));
  QFile file(slice.outputPath());
  QVERIFY(file.open(QIODevice::ReadOnly));
  const auto code = file.readAll();
  if (belt) {
    // Plater::_calib_temp_belt_sectioned cuts only the slice copy.
    QCOMPARE(project.modelCount(), 1);
    QCOMPARE(project.objectRotation(0), QVector3D());
    QVERIFY(code.contains("; skirt_loops = 0"));
  } else {
    QCOMPARE(code.count(";LAYER_CHANGE"), layers);
    QVERIFY(code.contains(";Z:" + QByteArray::number(height) + "\n"));
  }
  const auto first = QByteArray::number(pla ? 230 : 250);
  QVERIFY(code.contains("; nozzle_temperature_initial_layer = " + first));
  QVERIFY(code.contains("; nozzle_temperature = " + first));
  QVERIFY(vm.calibrationResultSummary().contains(QString::fromLatin1(first)));
  // The PLA tower has nine 10 mm blocks. Check actual firmware commands.
  const QRegularExpression temp(QStringLiteral(R"(^M10[49]\b[^;\n]*?\bS(\d+))"),
                                QRegularExpression::MultilineOption);
  const QString text = QString::fromUtf8(code);
  auto matches = temp.globalMatch(text);
  QList<int> bands;
  while (matches.hasNext()) {
    const int t = matches.next().captured(1).toInt();
    if (t > 0 && (bands.isEmpty() || bands.last() != t))
      bands.append(t);
  }
  const QList<int> expected = belt ? QList<int>{230,225,220}
                                  : pla ? QList<int>{230,225,220,215,210,205,200,195,190}
                                  : QList<int>{250,245,240,235,230};
  QCOMPARE(bands, expected);
  if (belt) {
    // GCode.cpp:6875 takes the temperature from each section's object name.
    const QRegularExpression section(QStringLiteral(R"((?m)^; printing object temp_(\d+) )"));
    auto labels = section.globalMatch(text);
    auto commands = temp.globalMatch(text);
    QList<int> sections;
    int active = 0;
    while (labels.hasNext()) {
      const auto label = labels.next();
      while (commands.hasNext() && commands.peekNext().capturedStart() < label.capturedStart())
        active = commands.next().captured(1).toInt();
      QCOMPARE(active, label.captured(1).toInt());
      if (sections.isEmpty() || sections.last() != active)
        sections.append(active);
    }
    QCOMPARE(sections, expected);
  }
  if (pla) {
    project.clearProject();
    QSignalSpy loaded(&project, &ProjectService::loadFinished);
    QVERIFY(project.loadFile(kObjPath));
    QTRY_VERIFY_WITH_TIMEOUT(!loaded.isEmpty(), 10000);
    QVERIFY(loaded.first().first().toBool());
    const auto normal = sliceAndReadGcode(slice, project, "after_temperature_tower", nullptr);
    QVERIFY2(normal.ok, qPrintable(normal.failReason));
    QVERIFY(normal.gcode.contains("; nozzle_temperature_initial_layer = 211"));
    QVERIFY(normal.gcode.contains("; nozzle_temperature = 207"));
    QVERIFY(!normal.gcode.contains("; printing object temp_"));
  }
}

void E2EWorkflowTests::beltTemperatureOverhangUsesEmbossedZones()
{
  ProjectService project;
  SliceService slice(&project);
  CalibrationService calibration;
  calibration.setProjectService(&project);
  calibration.setSliceService(&slice);
  slice.setBedShape({{0, 0}, {220, 0}, {220, 1000}, {0, 1000}});
  slice.setMergedPresetConfig({{"belt_printer", true}, {"belt_slice_rotation", "x"},
      {"belt_slice_rotation_angle", 45.0}, {"printable_height", 250.0},
      {"nozzle_diameter", QVariantList{0.4}}, {"layer_height", 0.2}, {"initial_layer_print_height", 0.2},
      {"nozzle_temperature", QVariantList{207}}, {"nozzle_temperature_initial_layer", QVariantList{211}}});
  const int type = calibration.calibTypeIndexById(QStringLiteral("temp_tower"));
  QVERIFY(type >= 0);
  QVERIFY(calibration.setCalibParam(type, "test_model", 1));
  QSignalSpy loading(&project, &ProjectService::loadingChanged);
  QSignalSpy done(&calibration, &CalibrationService::calibrationFinished);
  QSignalSpy failed(&slice, &SliceService::sliceFailed);

  // No matching embossed asset. Reject before importing a different tower.
  calibration.setCalibRange(type, 230, 220, 5);
  calibration.startCalibration(type);
  QCOMPARE(done.count(), 1);
  QVERIFY(!done.takeFirst().first().toBool());
  QVERIFY(loading.isEmpty());
  QCOMPARE(project.modelCount(), 0);
  QVERIFY(!slice.slicing());

  calibration.setCalibRange(type, 230, 190, 5);
  calibration.startCalibration(type);
  QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 120000);
  QVERIFY2(done.first().first().toBool(), qPrintable(failed.value(0).value(0).toString()));
  QCOMPARE(project.plateCount(), 1);
  QCOMPARE(project.modelCount(), 1);
  QFile file(slice.outputPath());
  QVERIFY(file.open(QIODevice::ReadOnly));
  const auto code = QString::fromUtf8(file.readAll());
  QVERIFY(code.contains("; nozzle_temperature_initial_layer = 230"));
  QVERIFY(code.contains("; nozzle_temperature = 230"));
  // Plater::calib_temp emits discrete M104 events, with no interpolated sweep.
  const QRegularExpression command(QStringLiteral(R"((?m)^M10[49]\b[^;\r\n]*?\bS(\d+)[^\r\n]*)"));
  auto matches = command.globalMatch(code);
  int active = 0;
  int zones = 0;
  while (matches.hasNext()) {
    const auto match = matches.next();
    const int t = match.captured(1).toInt();
    if (!t)
      continue;
    if (!active)
      QCOMPARE(t, 230);
    if (match.captured(0).contains("belt temp zone")) {
      ++zones;
      QCOMPARE(t, 230 - 5 * zones);
      QCOMPARE(match.captured(0), QStringLiteral("M104 S%1 ; belt temp zone %1").arg(t));
    } else if (active) {
      QCOMPARE(t, active);
    }
    active = t;
  }
  QCOMPARE(zones, 8);
  QCOMPARE(active, 190);
}

void E2EWorkflowTests::retractionTowerSlicesWithIsolatedOverrides_data()
{
  QTest::addColumn<bool>("belt");
  QTest::addColumn<QString>("axis");
  QTest::addColumn<double>("angle");
  QTest::newRow("flat") << false << QStringLiteral("x") << 45.0;
  QTest::newRow("belt-x-45") << true << QStringLiteral("x") << 45.0;
  QTest::newRow("belt-y-45") << true << QStringLiteral("y") << 45.0;
  QTest::newRow("belt-y-minus-45") << true << QStringLiteral("y") << -45.0;
}

void E2EWorkflowTests::retractionTowerSlicesWithIsolatedOverrides()
{
  QFETCH(bool, belt);
  QFETCH(QString, axis);
  QFETCH(double, angle);
  ProjectService project;
  SliceService slice(&project);
  CalibrationService calibration;
  calibration.setProjectService(&project);
  calibration.setSliceService(&slice);
  slice.setBedShape({QPointF(0, 0), QPointF(220, 0), QPointF(220, 220), QPointF(0, 220)});
  slice.setMergedPresetConfig({
      {"printable_height", 250.0}, {"nozzle_diameter", QVariantList{0.4}},
      {"support_top_z_distance", 0.2}, {"layer_height", 0.16}, {"initial_layer_print_height", 0.24},
      {"belt_printer", belt}, {"belt_slice_rotation", axis}, {"belt_slice_rotation_angle", angle},
      {"use_relative_e_distances", true}, {"wipe", QVariantList{false}},
      {"retraction_length", QVariantList{0.75}}, {"use_firmware_retraction", true}});

  const int type = calibration.calibTypeIndexById(QStringLiteral("retraction_tune"));
  QVERIFY(type >= 0);
  calibration.setCalibRange(type, 0.0, 1.0, 0.2);
  QSignalSpy loaded(&project, &ProjectService::loadFinished);
  QSignalSpy finished(&slice, &SliceService::sliceFinished);
  QSignalSpy failed(&slice, &SliceService::sliceFailed);
  QSignalSpy done(&calibration, &CalibrationService::calibrationFinished);
  QCOMPARE(project.modelCount(), 0);
  calibration.startCalibration(type);
  QTRY_VERIFY_WITH_TIMEOUT(!finished.isEmpty() || !failed.isEmpty() || !done.isEmpty(), 120000);
  QVERIFY2(failed.isEmpty(), qPrintable(failed.value(0).value(0).toString()));
  QCOMPARE(loaded.size(), 1);
  QVERIFY(loaded.first().first().toBool());
  QCOMPARE(project.modelCount(), 1);
  QCOMPARE(finished.size(), 1);
  QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 5000);
  QVERIFY(done.first().first().toBool());
  QCOMPARE(project.objectRotation(0), QVector3D());
  const auto *tower = project.rawModel()->objects.front();
  QCOMPARE(tower->instances.size(), size_t(1));
  QVERIFY(tower->instances.front()->get_rotation().isZero(1e-8));

  QFile file(slice.outputPath());
  QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(file.errorString()));
  const QString code = QString::fromUtf8(file.readAll());
  file.close();
  // Plater::calib_retraction cuts at 1.4 + (1 - 0) / 0.2 - EPSILON.
  const QRegularExpression layer(
      QStringLiteral(R"(^;LAYER_CHANGE\r?\n;Z:(-?[\d.]+)\r?\n;HEIGHT:([\d.]+)\r?$)"),
      QRegularExpression::MultilineOption);
  // The belt wedge is below the tower. GCode.cpp:6849 references calibration
  // heights to the first nonempty object layer, not the first support layer.
  qsizetype start = 0;
  if (belt) {
    const auto wall = code.indexOf("; Calib_Retraction_tower: Z_HEIGHT: 0.2,");
    QVERIFY(wall > 0);
    start = code.lastIndexOf(";LAYER_CHANGE", wall);
    QVERIFY(start > 0);
    const auto wedge = QStringView(code).left(start);
    QVERIFY(wedge.contains(u";TYPE:Support"));
    QVERIFY(wedge.contains(QRegularExpression(QStringLiteral(R"((?m)^G1 [XY][^;\r\n]* E[0-9.]+)"))));
  }
  auto layers = layer.globalMatch(code, start);
  QCOMPARE(QStringView(code).mid(start).count(u";LAYER_CHANGE"), 32);
  QCOMPARE(QStringView(code).mid(start).count(u"; Calib_Retraction_tower:"), 32);
  const QRegularExpression band(
      QStringLiteral(R"(; Calib_Retraction_tower: Z_HEIGHT: ([\d.]+), length:([\d.]+))"));
  const QRegularExpression retract(
      QStringLiteral(R"(^G1\s+E-([\d.]+)(?:\s|;|$))"), QRegularExpression::MultilineOption);
  QSet<int> actions;
  int previous = 0;
  double baseZ = 0;
  for (int n = 1; n <= 32; ++n) {
    QVERIFY(layers.hasNext());
    const auto header = layers.next();
    const int z = n * 200;
    const double printZ = header.captured(1).toDouble() * 1000;
    if (belt && n == 1) {
      baseZ = printZ - z;
      // A Y-axis tilt can place the belt plane below the slicing origin.
      QVERIFY(axis == "y" ? baseZ != 0 : baseZ > 0);
    }
    QCOMPARE(qRound(printZ - baseZ), z);
    // GCode.cpp:6774 reports the distance from the previous printed plane.
    // The first object move crosses the 0.2 mm support gap as well.
    QCOMPARE(qRound(header.captured(2).toDouble() * 1000), belt && n == 1 ? 400 : 200);
    const auto end = layers.hasNext() ? layers.peekNext().capturedStart() : code.size();
    const auto body = QStringView(code).mid(header.capturedEnd(), end - header.capturedEnd());
    const auto marker = band.matchView(body);
    QVERIFY(marker.hasMatch());
    QCOMPARE(qRound(marker.captured(1).toDouble() * 1000), z);
    const int length = qRound(marker.captured(2).toDouble() * 1000);
    // GCode.cpp floors the unrounded Z minus 0.4. At an exact boundary
    // the exported decimal Z can represent either side of that boundary.
    const int expected = qMax(0, z - 400) / 1000 * 200;
    QVERIFY(length == expected || ((z - 400) % 1000 == 0 && length == expected - 200));
    QVERIFY(length >= previous);
    previous = length;
    auto moves = retract.globalMatchView(body.mid(marker.capturedEnd()));
    while (moves.hasNext()) {
      const int distance = qRound(moves.next().captured(1).toDouble() * 1000);
      QVERIFY(distance > 0);
      QCOMPARE(distance, length);
      actions.insert(distance);
    }
  }
  for (int distance = 200; distance <= 1000; distance += 200)
    QVERIFY2(actions.contains(distance), qPrintable(QString::number(distance)));

  if (belt)
    return;

  // Keep the same service and preset. A regular job must recover the user's
  // heights and firmware retraction without reinjecting the configuration.
  project.clearProject();
  loaded.clear();
  QVERIFY(project.loadFile(kObjPath));
  QTRY_VERIFY_WITH_TIMEOUT(!loaded.isEmpty(), 10000);
  QVERIFY(loaded.first().first().toBool());
  const auto normal = sliceAndReadGcode(slice, project, "after_retraction_tower", nullptr);
  QVERIFY2(normal.ok, qPrintable(normal.failReason));
  QVERIFY(!normal.gcode.contains("Calib_Retraction_tower"));
  auto ordinary = layer.globalMatch(normal.gcode);
  for (int height : {240, 160}) {
    QVERIFY(ordinary.hasNext());
    QCOMPARE(qRound(ordinary.next().captured(2).toDouble() * 1000), height);
  }
  QVERIFY(normal.gcode.contains("G10 ; retract"));
  QVERIFY(normal.gcode.contains("; retraction_length = 0.75"));
}

void E2EWorkflowTests::test_config_injection_applies_preset_values()
{
  PresetService presets;
  ProjectService project;
  SliceService slice(&project);
  ConfigViewModel config(&presets, &project);
  QSignalSpy loaded(&project, &ProjectService::loadFinished);
  QVERIFY(project.loadFile(kObjPath));
  QTRY_VERIFY_WITH_TIMEOUT(!loaded.isEmpty(), 10000);
  QVERIFY(loaded.first().at(0).toBool());

  // Vendor profiles and emergency built-ins are mutually exclusive. Verify
  // an actual transition before checking the worker's output.
  const QString machine = QStringLiteral("Creality K1C 0.4 nozzle");
  const QString standard = QStringLiteral("0.20mm Standard @Creality K1C");
  const QString optimal = QStringLiteral("0.16mm Optimal @Creality K1C");
  config.setCurrentPrinterPreset(machine);
  config.setCurrentPrintPreset(standard);
  QCOMPARE(config.currentPrinterPreset(), machine);
  QCOMPARE(config.currentPrintPreset(), standard);
  QCOMPARE(config.mergedConfigValues().value("layer_height").toDouble(), 0.20);
  config.setCurrentPrintPreset(optimal);
  QCOMPARE(config.currentPrintPreset(), optimal);
  const auto merged = config.mergedConfigValues();
  QCOMPARE(merged.value("layer_height").toDouble(), 0.16);
  slice.setMergedPresetConfig(merged);

  const auto result = sliceAndReadGcode(slice, project, "preset_injection", nullptr);
  QVERIFY2(result.ok, qPrintable(result.failReason));
  QVERIFY(result.gcode.contains("; print_settings_id = " + optimal));
  // GCode.cpp writes the layer's Z and height after LAYER_CHANGE.
  // A separate HEIGHT under TYPE:Internal Bridge describes the bead.
  const QRegularExpression layer(
      QStringLiteral(R"(^;LAYER_CHANGE\r?\n;Z:([0-9.]+)\r?\n;HEIGHT:([0-9.]+)\r?$)"),
      QRegularExpression::MultilineOption);
  auto heights = layer.globalMatch(result.gcode);
  int count = 0;
  while (heights.hasNext()) {
    const auto match = heights.next();
    // HEIGHT is the difference of two floats. Compare both it and the
    // absolute Z at the G-code's micron resolution.
    QCOMPARE(qRound(match.captured(1).toDouble() * 1000), 200 + count * 160);
    QCOMPARE(qRound(match.captured(2).toDouble() * 1000), count == 0 ? 200 : 160);
    ++count;
  }
  QCOMPARE(result.gcode.count(";LAYER_CHANGE"), count);
  QCOMPARE(count, 125);
}

void E2EWorkflowTests::test_absolute_and_percent_line_widths()
{
  const QString key = QStringLiteral("bridge_line_width");
  OWzx::SliceConfigInputs inputs;
  const auto width = [&]() {
    const auto config = OWzx::SliceConfigBuilder::buildSlicePrintConfig(inputs);
    return config.get_abs_value("bridge_line_width", 0.6);
  };
  QCOMPARE(width(), 0.6);
  inputs.mergedPresetConfig.insert(key, 0.4);
  QCOMPARE(width(), 0.4);
  inputs.mergedPresetConfig.insert(key, QStringLiteral("0.4"));
  QCOMPARE(width(), 0.4);
  inputs.mergedPresetConfig.insert(key, QStringLiteral("75%"));
  QCOMPARE(width(), 0.45);
}

void E2EWorkflowTests::test_printable_area_resolution_preserves_valid_overrides()
{
  const auto area = [](const Slic3r::DynamicPrintConfig &config) {
    QList<QPointF> points;
    if (const auto *option = config.option<Slic3r::ConfigOptionPoints>("printable_area"))
      for (const auto &p : option->values)
        points.append(QPointF(p.x(), p.y()));
    return points;
  };
  const QString key = QStringLiteral("printable_area");
  const QString legacyKey = QStringLiteral("bed_shape");
  const QList<QPointF> engineDefault{{0, 0}, {200, 0}, {200, 200}, {0, 200}};
  const QList<QPointF> legacyBed{{0, 0}, {180, 0}, {180, 180}, {0, 180}};
  const QList<QPointF> presetBed{{0, 0}, {220, 0}, {220, 220}, {0, 220}};
  const QList<QPointF> plateBed{{-12.5, 18.25}, {207.5, 18.25}, {207.5, 238.25}, {-12.5, 238.25}};

  OWzx::SliceConfigInputs inputs;
  QCOMPARE(area(OWzx::SliceConfigBuilder::buildSlicePrintConfig(inputs)), engineDefault);
  inputs.bedPoints = {{10, -30}, {250, -30}, {250, 210}, {10, 210}};
  QCOMPARE(area(OWzx::SliceConfigBuilder::buildSlicePrintConfig(inputs)), inputs.bedPoints);

  inputs.mergedPresetConfig.insert(legacyKey, QStringLiteral("0,0,180,0,180,180,0,180"));
  inputs.mergedPresetConfig.insert(key, QStringLiteral("0x0,220x0,220x220,0x220"));
  QCOMPARE(area(OWzx::SliceConfigBuilder::buildSlicePrintConfig(inputs)), presetBed);

  inputs.plateDynamicConfig.emplace();
  auto *plateArea = inputs.plateDynamicConfig->option<Slic3r::ConfigOptionPoints>(
      "printable_area", true);
  QVERIFY(plateArea);
  plateArea->values.clear();
  for (const QPointF &p : plateBed)
    plateArea->values.emplace_back(p.x(), p.y());
  const auto config = OWzx::SliceConfigBuilder::buildSlicePrintConfig(inputs);
  QCOMPARE(area(config), plateBed);
  QVERIFY(!config.has("bed_shape"));
  QCOMPARE(area(OWzx::SliceConfigBuilder::makeResolvedPlateConfig(
               inputs.mergedPresetConfig, &*inputs.plateDynamicConfig)), plateBed);
  plateArea->values.clear();
  QCOMPARE(area(OWzx::SliceConfigBuilder::buildSlicePrintConfig(inputs)), presetBed);
  QCOMPARE(area(OWzx::SliceConfigBuilder::makeResolvedPlateConfig(
               inputs.mergedPresetConfig, &*inputs.plateDynamicConfig)), presetBed);

  inputs.mergedPresetConfig.insert(key, QStringLiteral("0x0,220x0,invalid,0x220"));
  QCOMPARE(area(OWzx::SliceConfigBuilder::buildSlicePrintConfig(inputs)), legacyBed);
  inputs.mergedPresetConfig.remove(legacyKey);
  const QList<QVariant> invalidAreas{
      QStringLiteral("0x0,22x0"),
      QStringLiteral("0,0,220,0,220,220,0"),
      QStringLiteral("0,0,220,,0,220,220,0,220"),
      QStringLiteral("0x0,100x0,220x0"),
      QVariantList{0, 0, 220, 0, std::numeric_limits<double>::infinity(), 220, 0, 220},
      QVariantList{0, 0, 220, 0, 220, 220, false, 220},
  };
  for (const QVariant &invalid : invalidAreas)
  {
    inputs.mergedPresetConfig.insert(key, invalid);
    QCOMPARE(area(OWzx::SliceConfigBuilder::buildSlicePrintConfig(inputs)), inputs.bedPoints);
  }
  inputs.bedPoints = {{0, 0}, {110, 0}, {220, 0}};
  QCOMPARE(area(OWzx::SliceConfigBuilder::buildSlicePrintConfig(inputs)), engineDefault);
}

void E2EWorkflowTests::test_printable_area_reaches_gcode_in_millimeters_data()
{
  QTest::addColumn<QVariant>("preset");
  QTest::addColumn<QPointF>("min");
  QTest::addColumn<QPointF>("max");
  const QPointF zero(0, 0);
  const QPointF corner(220, 220);
  QTest::newRow("point-array") << QVariant(QStringList{"0x0", "220x0", "220x220", "0x220"})
                             << zero << corner;
  QTest::newRow("point-string") << QVariant(QStringLiteral("0x0,220x0,220x220,0x220"))
                              << zero << corner;
  QTest::newRow("flat-numbers") << QVariant(QVariantList{0, 0, 220, 0, 220, 220, 0, 220})
                              << zero << corner;
  QTest::newRow("flat-string") << QVariant(QStringLiteral("0,0,220,0,220,220,0,220"))
                             << zero << corner;
  QTest::newRow("offset-point-array")
      << QVariant(QVariantList{QVariantList{-10.5, 15.25}, QVariantList{209.5, 15.25},
                              QVariantList{209.5, 235.25}, QVariantList{-10.5, 235.25}})
      << QPointF(-10.5, 15.25) << QPointF(209.5, 235.25);
  QTest::newRow("invalid-uses-bed-fallback") << QVariant(QStringLiteral("0,0,220,0,220,garbage"))
                                          << QPointF(-20, -30) << QPointF(200, 190);
}

void E2EWorkflowTests::test_printable_area_reaches_gcode_in_millimeters()
{
  QFETCH(QVariant, preset);
  QFETCH(QPointF, min);
  QFETCH(QPointF, max);

  ProjectService project;
  SliceService slice(&project);
  QSignalSpy loadSpy(&project, &ProjectService::loadFinished);
  QVERIFY(project.loadFile(kObjPath));
  QTRY_VERIFY_WITH_TIMEOUT(!loadSpy.isEmpty(), 10000);
  QVERIFY(loadSpy.first().at(0).toBool());

  const QString startGcode = QStringLiteral(
      "; E2E bed bounds = {print_bed_min[0]},{print_bed_min[1]},"
      "{print_bed_max[0]},{print_bed_max[1]},{print_bed_size[0]},{print_bed_size[1]}");
  slice.setBedShape({{-20, -30}, {200, -30}, {200, 190}, {-20, 190}});
  slice.setMergedPresetConfig({
      {QStringLiteral("printable_area"), preset},
      {QStringLiteral("printable_height"), 250.0},
      {QStringLiteral("nozzle_diameter"), QVariantList{0.4}},
      {QStringLiteral("use_relative_e_distances"), true},
      {QStringLiteral("machine_start_gcode"), startGcode},
  });
  const auto result = sliceAndReadGcode(slice, project, "e2e_printable_area", nullptr);
  QVERIFY2(result.ok, qPrintable(result.failReason));

  const QRegularExpression boundsPattern(QStringLiteral("^; E2E bed bounds = ([^\\r\\n]+)"),
                                        QRegularExpression::MultilineOption);
  const auto boundsMatch = boundsPattern.match(result.gcode);
  QVERIFY(boundsMatch.hasMatch());
  const QStringList bounds = boundsMatch.captured(1).split(QLatin1Char(','));
  const QList<double> expected{min.x(), min.y(), max.x(), max.y(), max.x() - min.x(), max.y() - min.y()};
  QCOMPARE(bounds.size(), expected.size());
  for (qsizetype i = 0; i < expected.size(); ++i)
  {
    bool ok = false;
    const double value = bounds.at(i).toDouble(&ok);
    QVERIFY2(ok, qPrintable(bounds.at(i)));
    QCOMPARE(value, expected.at(i));
  }

  const QRegularExpression areaPattern(QStringLiteral("^; printable_area = ([^\\r\\n]+)"),
                                      QRegularExpression::MultilineOption);
  const auto areaMatch = areaPattern.match(result.gcode);
  QVERIFY(areaMatch.hasMatch());
  Slic3r::ConfigOptionPoints effectiveArea;
  QVERIFY(effectiveArea.deserialize(areaMatch.captured(1).toStdString()));
  const QList<QPointF> expectedArea{min, {max.x(), min.y()}, max, {min.x(), max.y()}};
  QCOMPARE(effectiveArea.size(), size_t(expectedArea.size()));
  for (qsizetype i = 0; i < expectedArea.size(); ++i)
  {
    const auto &point = effectiveArea.values[size_t(i)];
    QCOMPARE(QPointF(point.x(), point.y()), expectedArea.at(i));
  }

  Slic3r::GCodeReader reader;
  const QRectF bed(min, max);
  int extrusions = 0;
  int outside = 0;
  reader.parse_buffer(result.gcode.toStdString(),
                      [&](Slic3r::GCodeReader &state, const Slic3r::GCodeReader::GCodeLine &line) {
    if (line.extruding(state) && line.dist_XY(state) > 0.0f)
    {
      ++extrusions;
      if (!bed.contains(QPointF(line.new_X(state), line.new_Y(state))))
        ++outside;
    }
  });
  QVERIFY(extrusions > 0);
  QCOMPARE(outside, 0);
}

void E2EWorkflowTests::test_import_format_coverage_matrix_real_fixtures()
{
  struct FormatCase
  {
    const char *label;
    QString path;
    bool requiredRealFixture;
  };

  const QList<FormatCase> testedFormats = {
    {"STL", kStlPath, true},
    {"3MF", k3mfPath, true},
    {"OBJ", kObjPath, false},
  };

  for (const FormatCase &format : testedFormats)
  {
    QVERIFY2(QFileInfo::exists(format.path),
             qPrintable(QStringLiteral("%1 fixture must exist: %2")
                            .arg(QString::fromLatin1(format.label), format.path)));

    ProjectService project;
    QSignalSpy loadSpy(&project, &ProjectService::loadFinished);
    QVERIFY(loadSpy.isValid());
    QVERIFY2(project.loadFile(format.path),
             qPrintable(QStringLiteral("%1 import should start through ProjectService::loadFile")
                            .arg(QString::fromLatin1(format.label))));
    QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 20000);

    const QList<QVariant> args = loadSpy.takeFirst();
    const bool ok = args.at(0).toBool();
    const QString message = args.at(1).toString();
    QVERIFY2(ok,
             qPrintable(QStringLiteral("%1 fixture should load successfully: %2")
                            .arg(QString::fromLatin1(format.label), message)));
    QVERIFY2(project.modelCount() >= 1,
             qPrintable(QStringLiteral("%1 import should create at least one model")
                            .arg(QString::fromLatin1(format.label))));
    QVERIFY2(project.plateCount() >= 1,
             qPrintable(QStringLiteral("%1 import should expose at least one plate")
                            .arg(QString::fromLatin1(format.label))));
    QVERIFY2(!project.sourceFilePath().isEmpty(),
             qPrintable(QStringLiteral("%1 import should record the source path")
                            .arg(QString::fromLatin1(format.label))));
    if (format.requiredRealFixture)
      QVERIFY2(project.lastError().isEmpty(),
               qPrintable(QStringLiteral("%1 required fixture must not leave a warning/error: %2")
                              .arg(QString::fromLatin1(format.label), project.lastError())));
  }

  const QString root = QStringLiteral(QT_TESTCASE_SOURCEDIR);
  const QStringList amfFixtures = recursiveFixtureMatches(root, QStringList{QStringLiteral("*.amf")});
  QVERIFY2(amfFixtures.isEmpty(),
           "AMF is expected to be classified in Phase 43 verification because no committed AMF fixture is available");

  const auto stepFiles = recursiveFixtureMatches(root,
                                                 QStringList{QStringLiteral("*.step"),
                                                             QStringLiteral("*.stp")});
  // STEP/STP imports through Model::read_from_step (OCCT). Every committed
  // fixture must load; before that routing existed the file dialog advertised
  // STEP while ProjectService rejected it as an unknown format.
  QVERIFY2(!stepFiles.isEmpty(), "a committed STEP fixture is expected (tests/data/cube_10mm.step)");
  for (const QString &stepFile : stepFiles)
  {
    ProjectService stepProject;
    QSignalSpy stepSpy(&stepProject, &ProjectService::loadFinished);
    QVERIFY(stepSpy.isValid());
    QVERIFY2(stepProject.loadFile(stepFile), qPrintable(stepFile));
    QTRY_VERIFY_WITH_TIMEOUT(stepSpy.count() > 0, 20000);
    const QList<QVariant> stepArgs = stepSpy.takeFirst();
    QVERIFY2(stepArgs.at(0).toBool(),
             qPrintable(QStringLiteral("STEP fixture should load: %1 (%2)")
                            .arg(stepFile, stepArgs.at(1).toString())));
    QVERIFY(stepProject.modelCount() >= 1);
  }
}

void E2EWorkflowTests::durationMatchesExportedWholeSeconds()
{
  using OWzx::SliceArtifactExtractor;
  QCOMPARE(SliceArtifactExtractor::formatDurationLabel(1223.75), QStringLiteral("00:20:23"));
  QCOMPARE(SliceArtifactExtractor::formatDurationLabel(3599.99), QStringLiteral("00:59:59"));
  QCOMPARE(SliceArtifactExtractor::formatDurationLabel(86400.0), QStringLiteral("24:00:00"));
  QCOMPARE(SliceArtifactExtractor::formatDurationLabel(-1.0), QStringLiteral("00:00:00"));
  QVERIFY(SliceArtifactExtractor::formatDurationLabel(std::numeric_limits<double>::max()).isEmpty());
  QVERIFY(SliceArtifactExtractor::formatDurationLabel(std::numeric_limits<double>::infinity()).isEmpty());
  QVERIFY(SliceArtifactExtractor::formatDurationLabel(std::numeric_limits<double>::quiet_NaN()).isEmpty());
}

void E2EWorkflowTests::test_slice_produces_gcode_file()
{
  ProjectService project;
  SliceService slice(&project);

  // Load model
  QVERIFY(project.loadFile(kStlPath));

  // v2.7 P0: wait for async loadFile to finish (queued model/plate assignment)
  QSignalSpy _loadSpy(&project, &ProjectService::loadFinished);
  QVERIFY(_loadSpy.isValid());
  QTRY_VERIFY_WITH_TIMEOUT(_loadSpy.count() > 0, 10000);

  // loadFile completes through queued work. Wait for loadFinished before slicing.

  // Start slice and wait for completion
  QSignalSpy finishedSpy(&slice, &SliceService::sliceFinished);
  QSignalSpy failedSpy(&slice, &SliceService::sliceFailed);

  applyMinimalPrinterConfig(slice, project);
  // Arrange when possible; Prusa.stl remains sliceable in its natural coordinates.
  ensureModelOnBed(project);
  slice.startSlice(QStringLiteral("e2e_test"));

  // Wait up to 120 seconds for real slicing
  QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() > 0 || failedSpy.count() > 0, 120000);

  // Q12: prerequisites were probed in initTestCase, so a failure here is a
  // pipeline failure and must FAIL with its reason, not be absorbed by a skip.
  E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("baseline slice"), finishedSpy, failedSpy);

  // Verify output path
  const QString outputPath = slice.outputPath();
  QVERIFY2(!outputPath.isEmpty(), "output path should be non-empty after successful slice");

  // Verify the G-code file exists on disk
  QVERIFY2(QFileInfo::exists(outputPath),
           qPrintable(QStringLiteral("G-code file should exist: %1").arg(outputPath)));

  // Verify estimated time label format (HH:MM:SS)
  const QString timeLabel = slice.estimatedTimeLabel();
  QVERIFY2(!timeLabel.isEmpty(), "estimated time label should be non-empty");
  QVERIFY2(timeLabel.contains(QLatin1Char(':')),
           qPrintable(QStringLiteral("time label should be HH:MM:SS format: %1").arg(timeLabel)));

  const auto reopened = OWzx::PreviewGeometryBuilder::buildFromGCodeFile(outputPath);
  QVERIFY(reopened && reopened->normalTimeSecs > 0.f);
  const auto parts = timeLabel.split(QLatin1Char(':'));
  QCOMPARE(parts.size(), 3);
  QCOMPARE(parts[0].toInt() * 3600 + parts[1].toInt() * 60 + parts[2].toInt(),
           int(reopened->normalTimeSecs));

  // Verify at least one result field is populated
  const bool hasResult = !slice.resultWeightLabel().isEmpty() ||
                         !slice.resultFilamentLabel().isEmpty();
  QVERIFY2(hasResult, "at least weight or filament result should be non-empty");

  // Clean up generated G-code
  if (QFileInfo::exists(outputPath))
    QFile::remove(outputPath);
}

void E2EWorkflowTests::test_slice_results_propagate_to_editor_vm()
{
  ProjectService project;
  SliceService slice(&project);
  EditorViewModel editor(&project, &slice);

  // Load model
  QVERIFY(project.loadFile(kStlPath));

  // v2.7 P0: wait for async loadFile to finish (queued model/plate assignment)
  QSignalSpy _loadSpy(&project, &ProjectService::loadFinished);
  QVERIFY(_loadSpy.isValid());
  QTRY_VERIFY_WITH_TIMEOUT(_loadSpy.count() > 0, 10000);

  // Start slice
  QSignalSpy finishedSpy(&slice, &SliceService::sliceFinished);
  QSignalSpy failedSpy(&slice, &SliceService::sliceFailed);

  applyMinimalPrinterConfig(slice, project);
  ensureModelOnBed(project);
  // Call SliceService::startSlice directly. editor.requestSlice() checks GUI
  // preconditions that are not fully present in this focused unit-test setup.
  slice.startSlice(QStringLiteral("editor_vm_test"));

  QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() > 0 || failedSpy.count() > 0, 120000);

  E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("editor-vm slice"), finishedSpy, failedSpy);

  // Verify EditorViewModel received slice results
  QVERIFY2(editor.hasSliceResult(), "EditorViewModel should report hasSliceResult=true");

  const QString estTime = editor.sliceEstimatedTime();
  QVERIFY2(!estTime.isEmpty(),
           qPrintable(QStringLiteral("sliceEstimatedTime should be non-empty: got '%1'").arg(estTime)));

  // Clean up
  const QString outputPath = slice.outputPath();
  if (!outputPath.isEmpty() && QFileInfo::exists(outputPath))
    QFile::remove(outputPath);
}

void E2EWorkflowTests::test_export_gcode_to_path()
{
  ProjectService project;
  SliceService slice(&project);

  // Load model
  QVERIFY(project.loadFile(kStlPath));

  // v2.7 P0: wait for async loadFile to finish (queued model/plate assignment)
  QSignalSpy _loadSpy(&project, &ProjectService::loadFinished);
  QVERIFY(_loadSpy.isValid());
  QTRY_VERIFY_WITH_TIMEOUT(_loadSpy.count() > 0, 10000);

  // Slice first
  QSignalSpy finishedSpy(&slice, &SliceService::sliceFinished);
  QSignalSpy failedSpy(&slice, &SliceService::sliceFailed);

  applyMinimalPrinterConfig(slice, project);
  ensureModelOnBed(project);
  slice.startSlice(QStringLiteral("export_test"));

  QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() > 0 || failedSpy.count() > 0, 120000);

  E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("export slice seed"), finishedSpy, failedSpy);

  const QString srcPath = slice.outputPath();
  QVERIFY2(!srcPath.isEmpty(), "source G-code path should exist after slice");
  QVERIFY2(QFileInfo::exists(srcPath),
           qPrintable(QStringLiteral("source G-code file should exist: %1").arg(srcPath)));

  // Export to a temporary file (use system temp dir; QTemporaryFile in CWD may lock on Windows)
  const QString exportPath = QDir::tempPath() + QStringLiteral("/owzx_export_test_XXXXXX.gcode");
  QFile::remove(exportPath);

  const bool exported = slice.exportGCodeToPath(exportPath);
  QVERIFY2(exported, "exportGCodeToPath should succeed");

  // Phase 239 (ENGN-03): the copy runs on a QtConcurrent worker, so the file
  // materializes asynchronously (QSaveFile commits atomically at the end).
  QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(exportPath), 30000);
  const QFileInfo exportedInfo(exportPath);
  QVERIFY2(exportedInfo.exists(), "exported file should exist");
  QVERIFY2(exportedInfo.size() > 0, "exported file should have non-zero size");

  // Clean up
  QFile::remove(exportPath);
  if (QFileInfo::exists(srcPath))
    QFile::remove(srcPath);
}

// Batch 4A (gcode export parity): the exported G-code embeds the plate
// thumbnail as `; thumbnail begin/end` base64 blocks when `thumbnails` is
// configured (upstream GCode::_do_export drives ThumbnailsGeneratorCallback,
// GCode.cpp:4380-4392 — the Qt slice worker backs that callback with the
// plate's rendered thumbnail), and defaultExportGCodeFileName resolves the
// upstream filename_format template (Print::output_filename,
// Print.cpp:5651) instead of the hardcoded <project>.gcode.
void E2EWorkflowTests::test_gcode_export_embeds_thumbnails_and_filename_format()
{
  ProjectService project;
  SliceService slice(&project);

  QVERIFY(project.loadFile(kStlPath));
  QSignalSpy _loadSpy(&project, &ProjectService::loadFinished);
  QVERIFY(_loadSpy.isValid());
  QTRY_VERIFY_WITH_TIMEOUT(_loadSpy.count() > 0, 10000);

  applyMinimalPrinterConfig(slice, project);
  ensureModelOnBed(project);

  // Give the plate a real rendered thumbnail (the GUI normally captures it
  // in-session; the base64 write path feeds the same PartPlate cache the
  // slice job reads from).
  QImage plate(64, 64, QImage::Format_RGBA8888);
  plate.fill(QColor(30, 144, 255));
  plate.setPixelColor(1, 0, QColor(255, 128, 0));
  plate.setPixelColor(62, 63, QColor(22, 210, 50));
  {
    QByteArray png;
    QBuffer buf(&png);
    buf.open(QIODevice::WriteOnly);
    QVERIFY(plate.save(&buf, "PNG"));
    QVERIFY2(project.setPlateThumbnailFromBase64(
                 0, QStringLiteral("data:image/png;base64,")
                        + QString::fromLatin1(png.toBase64())),
             "the plate thumbnail write path must accept a real PNG");
    QVERIFY2(!project.plateThumbnailImage(0).isNull(),
             "plateThumbnailImage must surface the captured thumbnail");
  }

  // thumbnails (engine thumbnail list) + filename_format (upstream template)
  // ride the merged preset injection, exactly like the GUI preset merge.
  QHash<QString, QVariant> cfg;
  cfg.insert(QStringLiteral("printable_height"), 250.0);
  cfg.insert(QStringLiteral("nozzle_diameter"), QVariantList{0.4});
  cfg.insert(QStringLiteral("thumbnails"), QStringLiteral("64x64"));
  cfg.insert(QStringLiteral("filename_format"),
             QStringLiteral("{input_filename_base}_{layer_height}mm.gcode"));
  slice.setMergedPresetConfig(cfg);

  QSignalSpy finishedSpy(&slice, &SliceService::sliceFinished);
  QSignalSpy failedSpy(&slice, &SliceService::sliceFailed);
  slice.startSlice(QStringLiteral("b4a_thumbnails"));
  QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() > 0 || failedSpy.count() > 0, 180000);
  E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("b4a thumbnail slice"), finishedSpy, failedSpy);

  // filename_format: {input_filename_base} = <project stem>,
  // {layer_height} = the print config's real layer height.
  const QString defaultName = slice.defaultExportGCodeFileName(0);
  QVERIFY2(defaultName.contains(QStringLiteral("_0.2mm.gcode")),
           qPrintable(QStringLiteral("filename_format must resolve placeholders, got: %1")
                          .arg(defaultName)));
  QVERIFY2(!defaultName.contains(QLatin1Char('{')),
           "filename_format placeholders must all be expanded");

  const QString exportPath =
      QDir::tempPath() + QStringLiteral("/owzx_b4a_thumb_export.gcode");
  QFile::remove(exportPath);
  QSignalSpy exportOk(&slice, &SliceService::exportFinished);
  QSignalSpy exportFail(&slice, &SliceService::exportFailed);
  QVERIFY(slice.exportGCodeToPath(exportPath));
  QTRY_VERIFY_WITH_TIMEOUT(exportOk.count() > 0 || exportFail.count() > 0, 30000);
  QVERIFY2(exportOk.count() > 0,
           qPrintable(exportFail.isEmpty()
                          ? QStringLiteral("export must finish")
                          : exportFail.last().at(0).toString()));
  QVERIFY(QFileInfo::exists(exportPath));

  // The exported file embeds the configured thumbnail block.
  QFile exported(exportPath);
  QVERIFY(exported.open(QIODevice::ReadOnly));
  const QByteArray gcodeBytes = exported.readAll();
  exported.close();
  QVERIFY2(gcodeBytes.contains("; thumbnail begin"),
           "the exported gcode must carry a `; thumbnail begin` block");
  QVERIFY2(gcodeBytes.contains("; thumbnail end"),
           "the exported gcode must close the thumbnail block");
  const auto begin = gcodeBytes.indexOf("; thumbnail begin");
  const auto body = gcodeBytes.indexOf('\n', begin);
  const auto end = gcodeBytes.indexOf("; thumbnail end", body);
  QVERIFY(body > begin && end > body);
  QByteArray encoded;
  for (const auto &line : gcodeBytes.sliced(body + 1, end - body - 1).split('\n')) {
    if (line.isEmpty())
      continue;
    QVERIFY(line.startsWith(';'));
    encoded += line.mid(1).trimmed();
  }
  const auto png = QByteArray::fromBase64(encoded, QByteArray::AbortOnBase64DecodingErrors);
  const auto image = QImage::fromData(png, "PNG").convertToFormat(QImage::Format_RGBA8888);
  QCOMPARE(image.size(), plate.size());
  QCOMPARE(image, plate);
  QVERIFY2(gcodeBytes.contains("; POST_PROCESSED_MARKER") == false,
           "no post-processing was configured for this export");

  QFile::remove(exportPath);

  // ConfigOptionString decodes C-style escapes before the template runs.
  // Pass one literal Windows separator through that layer.
  cfg.insert(QStringLiteral("filename_format"),
             QStringLiteral("../nested/other\\\\part\t{layer_height}mm.3mf"));
  slice.setMergedPresetConfig(cfg);
  finishedSpy.clear();
  failedSpy.clear();
  slice.startSlice(QStringLiteral("filename_format_safety"));
  QTRY_VERIFY_WITH_TIMEOUT(!finishedSpy.isEmpty() || !failedSpy.isEmpty(), 180000);
  E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("filename safety slice"), finishedSpy, failedSpy);
  QCOMPARE(slice.defaultExportGCodeFileName(0), QStringLiteral("part_0.2mm.gcode"));
}

// Batch 4A (post_process): the configured script runs on the exported G-code
// (upstream BackgroundSlicingProcess::finalize_gcode) — a marker-appending
// /bin/sh script must leave its line in the exported file, and a failing
// script must fail the export without creating or replacing the destination.
void E2EWorkflowTests::test_gcode_export_runs_post_process_scripts()
{
  ProjectService project;
  SliceService slice(&project);

  QVERIFY(project.loadFile(kStlPath));
  QSignalSpy _loadSpy(&project, &ProjectService::loadFinished);
  QVERIFY(_loadSpy.isValid());
  QTRY_VERIFY_WITH_TIMEOUT(_loadSpy.count() > 0, 10000);

  applyMinimalPrinterConfig(slice, project);
  ensureModelOnBed(project);

  QTemporaryDir scriptDir;
  QVERIFY(scriptDir.isValid());

  // ── Success path: a script that appends a marker to the G-code in place ──
#ifdef Q_OS_WIN
  const QString markerScript = scriptDir.filePath(QStringLiteral("append_marker.cmd"));
  {
    QFile script(markerScript);
    QVERIFY(script.open(QIODevice::WriteOnly | QIODevice::Truncate));
    script.write("@echo off\r\necho ; POST_PROCESSED_MARKER>> \"%~1\"\r\n");
    script.close();
  }
  const QString markerScriptCmd =
      QStringLiteral("\"%1\"").arg(QDir::toNativeSeparators(markerScript));
#else
  const QString markerScript = scriptDir.filePath(QStringLiteral("append_marker.sh"));
  {
    QFile script(markerScript);
    QVERIFY(script.open(QIODevice::WriteOnly | QIODevice::Truncate));
    script.write("#!/bin/sh\nprintf '; POST_PROCESSED_MARKER\\n' >> \"$1\"\n");
    script.close();
    QFile::setPermissions(markerScript,
                          QFileDevice::ReadOwner | QFileDevice::WriteOwner
                              | QFileDevice::ExeOwner
                              | QFileDevice::ReadGroup | QFileDevice::ExeGroup
                              | QFileDevice::ReadOther | QFileDevice::ExeOther);
  }
  const QString markerScriptCmd = markerScript;
#endif
  QHash<QString, QVariant> cfg;
  cfg.insert(QStringLiteral("printable_height"), 250.0);
  cfg.insert(QStringLiteral("nozzle_diameter"), QVariantList{0.4});
  cfg.insert(QStringLiteral("post_process"), QStringList{markerScriptCmd});
  slice.setMergedPresetConfig(cfg);

  QSignalSpy finishedSpy(&slice, &SliceService::sliceFinished);
  QSignalSpy failedSpy(&slice, &SliceService::sliceFailed);
  slice.startSlice(QStringLiteral("b4a_post_process"));
  QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() > 0 || failedSpy.count() > 0, 180000);
  E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("b4a post-process slice"), finishedSpy, failedSpy);

  const QString exportPath =
      QDir::tempPath() + QStringLiteral("/owzx_b4a_pp_export.gcode");
  QFile::remove(exportPath);
  QSignalSpy exportOk(&slice, &SliceService::exportFinished);
  QSignalSpy exportFail(&slice, &SliceService::exportFailed);
  QVERIFY(slice.exportGCodeToPath(exportPath));
  QTRY_VERIFY_WITH_TIMEOUT(exportOk.count() > 0 || exportFail.count() > 0, 30000);
  QVERIFY2(exportOk.count() > 0,
           qPrintable(exportFail.isEmpty()
                          ? QStringLiteral("post-processed export must finish")
                          : exportFail.last().at(0).toString()));
  QVERIFY(QFileInfo::exists(exportPath));

  QFile exported(exportPath);
  QVERIFY(exported.open(QIODevice::ReadOnly));
  const QByteArray gcodeBytes = exported.readAll();
  exported.close();
  QVERIFY2(gcodeBytes.contains("; POST_PROCESSED_MARKER"),
           "the post_process script must have appended its marker to the export");

#ifdef HAS_LIBSLIC3R
  const auto bytes = [](const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
  };
  const QString archivePath = scriptDir.filePath("processed.gcode.3mf");
  QFile sibling(archivePath + ".tmp");
  QVERIFY(sibling.open(QIODevice::WriteOnly));
  QCOMPARE(sibling.write("independent"), 11);
  sibling.close();
  const auto original = bytes(slice.outputPath());
  QVERIFY(!original.isEmpty());
  QSignalSpy packed(&project, &ProjectService::gcode3mfExportFinished);
  QVERIFY(!project.exportGcode3mfAsync(0, slice.outputPath(), {{0, slice.outputPath()}}, slice.plateSliceInfos()));
  QVERIFY(project.exportGcode3mfAsync(0, archivePath, {{0, slice.outputPath()}}, slice.plateSliceInfos()));
  QTRY_COMPARE_WITH_TIMEOUT(packed.count(), 1, 30000);
  QVERIFY2(packed.first().first().toBool(), qPrintable(packed.first().last().toString()));
  QCOMPARE(bytes(slice.outputPath()), original);
  QCOMPARE(bytes(sibling.fileName()), QByteArray("independent"));
  mz_zip_archive archive{};
  QVERIFY(Slic3r::open_zip_reader(&archive, QDir::toNativeSeparators(archivePath).toStdString()));
  QByteArray plate(gcodeBytes.size(), Qt::Uninitialized);
  const bool extracted = mz_zip_reader_extract_file_to_mem(
      &archive, "Metadata/plate_1.gcode", plate.data(), plate.size(), 0);
  Slic3r::close_zip_reader(&archive);
  QVERIFY(extracted);
  QCOMPARE(plate, gcodeBytes);
#endif

  // ── Failure path: a script exiting non-zero fails the export cleanly ──
#ifdef Q_OS_WIN
  const QString failingScript = scriptDir.filePath(QStringLiteral("failing.cmd"));
  {
    QFile script(failingScript);
    QVERIFY(script.open(QIODevice::WriteOnly | QIODevice::Truncate));
    script.write("@echo off\r\necho post-process boom 1>&2\r\nexit /b 3\r\n");
    script.close();
  }
  const QString failingScriptCmd =
      QStringLiteral("\"%1\"").arg(QDir::toNativeSeparators(failingScript));
#else
  const QString failingScript = scriptDir.filePath(QStringLiteral("failing.sh"));
  {
    QFile script(failingScript);
    QVERIFY(script.open(QIODevice::WriteOnly | QIODevice::Truncate));
    script.write("#!/bin/sh\necho post-process boom >&2\nexit 3\n");
    script.close();
    QFile::setPermissions(failingScript,
                          QFileDevice::ReadOwner | QFileDevice::WriteOwner
                              | QFileDevice::ExeOwner
                              | QFileDevice::ReadGroup | QFileDevice::ExeGroup
                              | QFileDevice::ReadOther | QFileDevice::ExeOther);
  }
  const QString failingScriptCmd = failingScript;
#endif
  QHash<QString, QVariant> failingCfg;
  failingCfg.insert(QStringLiteral("printable_height"), 250.0);
  failingCfg.insert(QStringLiteral("nozzle_diameter"), QVariantList{0.4});
  failingCfg.insert(QStringLiteral("post_process"), QStringList{failingScriptCmd});
  slice.setMergedPresetConfig(failingCfg);

  // Re-slice so the new post_process capture rides the fresh slice info.
  QSignalSpy finishedSpy2(&slice, &SliceService::sliceFinished);
  QSignalSpy failedSpy2(&slice, &SliceService::sliceFailed);
  slice.startSlice(QStringLiteral("b4a_post_process_fail"));
  QTRY_VERIFY_WITH_TIMEOUT(finishedSpy2.count() > 0 || failedSpy2.count() > 0, 180000);
  E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("b4a failing-script slice"), finishedSpy2, failedSpy2);

  const QString failExportPath =
      QDir::tempPath() + QStringLiteral("/owzx_b4a_pp_fail_export.gcode");
  QFile::remove(failExportPath);
  QSignalSpy exportOk2(&slice, &SliceService::exportFinished);
  QSignalSpy exportFail2(&slice, &SliceService::exportFailed);
  QVERIFY(slice.exportGCodeToPath(failExportPath));
  QTRY_VERIFY_WITH_TIMEOUT(exportOk2.count() > 0 || exportFail2.count() > 0, 30000);
  QCOMPARE(exportOk2.count(), 0);
  QVERIFY2(exportFail2.count() == 1,
           qPrintable(QStringLiteral("a failing post_process script must fail the export: %1")
                          .arg(exportFail2.isEmpty()
                                   ? QStringLiteral("no failure emitted")
                                   : exportFail2.last().at(0).toString())));
  QVERIFY2(exportFail2.last().at(0).toString().contains(QStringLiteral("post-process boom")),
           "the script's stderr must reach the export failure reason");
  QVERIFY2(!QFileInfo::exists(failExportPath),
           "a failed post-processing export must leave no file at the destination");

#ifdef HAS_LIBSLIC3R
  // Mutate the script input before failing. Neither the cached slice nor the
  // last successfully packed archive may change, even on this partial run.
  const auto originalArchive = bytes(archivePath);
  const auto secondSlice = bytes(slice.outputPath());
  QVERIFY(!originalArchive.isEmpty() && !secondSlice.isEmpty());
  auto infos = slice.plateSliceInfos();
  infos[0].postProcessScripts.prepend(markerScriptCmd);
  packed.clear();
  QVERIFY(project.exportGcode3mfAsync(0, archivePath, {{0, slice.outputPath()}}, infos));
  QTRY_COMPARE_WITH_TIMEOUT(packed.count(), 1, 30000);
  QVERIFY(!packed.first().first().toBool());
  QVERIFY2(packed.first().last().toString().contains("post-process boom"),
           qPrintable(packed.first().last().toString()));
  QCOMPARE(bytes(slice.outputPath()), secondSlice);
  QCOMPARE(bytes(archivePath), originalArchive);
#endif

  // The successful, marker-bearing export must survive both replacement paths.
  exportFail2.clear();
  QVERIFY(slice.exportGCodeToPath(exportPath));
  QTRY_VERIFY_WITH_TIMEOUT(!exportOk2.isEmpty() || !exportFail2.isEmpty(), 30000);
  QVERIFY(exportOk2.isEmpty());
  QCOMPARE(exportFail2.count(), 1);
  QVERIFY(exportFail2.first().first().toString().contains("post-process boom"));
  QVERIFY(exported.open(QIODevice::ReadOnly));
  QCOMPARE(exported.readAll(), gcodeBytes);
  exported.close();

  const auto batch = OWzx::GCodeExportService::copyPlateBatchChunked(
      {{slice.outputPath(), exportPath, {failingScriptCmd}, {}}},
      std::make_shared<std::atomic_bool>(false), {});
  QVERIFY(!batch.cancelled);
  QVERIFY(batch.exportedPaths.isEmpty());
  QCOMPARE(batch.failureTarget, exportPath);
  QVERIFY2(batch.failureReason.contains("post-process boom"), qPrintable(batch.failureReason));
  QVERIFY(exported.open(QIODevice::ReadOnly));
  QCOMPARE(exported.readAll(), gcodeBytes);
  exported.close();

  QFile::remove(exportPath);
  QFile::remove(failExportPath);
  if (QFileInfo::exists(slice.outputPath()))
    QFile::remove(slice.outputPath());
}

void E2EWorkflowTests::test_export_gcode_rejects_unsafe_targets()
{
  ProjectService project;
  SliceService slice(&project);

  QVERIFY(project.loadFile(kStlPath));
  QSignalSpy loadSpy(&project, &ProjectService::loadFinished);
  QVERIFY(loadSpy.isValid());
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);

  QSignalSpy finishedSpy(&slice, &SliceService::sliceFinished);
  QSignalSpy failedSpy(&slice, &SliceService::sliceFailed);
  QVERIFY(finishedSpy.isValid());
  QVERIFY(failedSpy.isValid());

  applyMinimalPrinterConfig(slice, project);
  ensureModelOnBed(project);
  slice.startSlice(QStringLiteral("export_safety_test"));

  QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() > 0 || failedSpy.count() > 0, 120000);

  E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("export-safety slice seed"), finishedSpy, failedSpy);

  const QString srcPath = slice.outputPath();
  QVERIFY2(!srcPath.isEmpty(), "source G-code path should exist after slice");
  QFileInfo srcInfo(srcPath);
  QVERIFY2(srcInfo.exists() && srcInfo.isFile(),
           qPrintable(QStringLiteral("source G-code should exist: %1").arg(srcPath)));
  const qint64 sourceSize = srcInfo.size();
  QVERIFY2(sourceSize > 0, "source G-code should be non-empty");

  QVERIFY2(!slice.exportGCodeToPath(QString{}),
           "empty export target must be rejected");
  QVERIFY2(QFileInfo::exists(srcPath), "empty-target export must not delete source");
  QCOMPARE(QFileInfo(srcPath).size(), sourceSize);

  QVERIFY2(!slice.exportGCodeToPath(srcPath),
           "same source/target export must be rejected");
  QVERIFY2(QFileInfo::exists(srcPath), "same-path export must not delete source");
  QCOMPARE(QFileInfo(srcPath).size(), sourceSize);

  QTemporaryDir exportDir(QDir::tempPath() + QStringLiteral("/owzx_export_safety_XXXXXX"));
  QVERIFY2(exportDir.isValid(), "temporary export directory should be available");
  QVERIFY2(!slice.exportGCodeToPath(exportDir.path()),
           "directory export target must be rejected");
  QVERIFY2(QFileInfo::exists(srcPath), "directory-target export must not delete source");

  const QString existingTarget = exportDir.filePath(QStringLiteral("existing.gcode"));
  {
    QFile existing(existingTarget);
    QVERIFY2(existing.open(QIODevice::WriteOnly | QIODevice::Truncate),
             "existing target should be writable");
    existing.write("stale");
  }
  QVERIFY2(slice.exportGCodeToPath(existingTarget),
           "different existing target should be safely replaced");
  // Phase 239 (ENGN-03): export copy is async; wait for the committed file.
  QTRY_VERIFY_WITH_TIMEOUT(QFileInfo(existingTarget).size() == sourceSize, 30000);
  QFileInfo exportedInfo(existingTarget);
  QVERIFY2(exportedInfo.exists() && exportedInfo.isFile(), "exported file should exist");
  QVERIFY2(exportedInfo.size() == sourceSize,
           qPrintable(QStringLiteral("exported size %1 should match source size %2")
                          .arg(exportedInfo.size()).arg(sourceSize)));
  QVERIFY2(QFileInfo::exists(srcPath), "successful export must preserve source");

  if (QFileInfo::exists(srcPath))
    QFile::remove(srcPath);
}

void E2EWorkflowTests::test_local_import_slice_preview_export_workflow()
{
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  EditorViewModel editor(&project, &slice);

  QSignalSpy loadSpy(&project, &ProjectService::loadFinished);
  QVERIFY(loadSpy.isValid());
  QVERIFY2(editor.loadFile(kStlPath), "import through EditorViewModel should start");
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
  QVERIFY2(loadSpy.takeFirst().at(0).toBool(), "model import should complete successfully");

  QVERIFY2(editor.modelCount() >= 1, "imported workflow fixture should expose at least one model");
  QVERIFY2(editor.canRequestSlice(),
           qPrintable(QStringLiteral("Prepare should be slice-ready: %1").arg(editor.sliceActionHint())));
  QVERIFY2(!editor.canPreview(), "Preview must stay disabled before the first valid slice");
  QVERIFY2(!editor.canExportGCode(), "G-code export must stay disabled before the first valid slice");

  QSignalSpy finishedSpy(&slice, &SliceService::sliceFinished);
  QSignalSpy failedSpy(&slice, &SliceService::sliceFailed);
  QVERIFY(finishedSpy.isValid());
  QVERIFY(failedSpy.isValid());

  applyMinimalPrinterConfig(slice, project);
  ensureModelOnBed(project);
  editor.requestSlice();
  QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() > 0 || failedSpy.count() > 0, 120000);
  E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("local workflow slice"), finishedSpy, failedSpy);

  QVERIFY2(editor.hasSliceResult(), "completed slice should create a valid Prepare result");
  QVERIFY2(editor.canPreview(), "Preview should be available after a valid slice");
  QVERIFY2(editor.canExportGCode(), "current-plate G-code export should be available after a valid slice");
  const QString generatedOutput = editor.sliceOutputPath();
  QVERIFY2(!generatedOutput.isEmpty(), "slice should expose the generated G-code output path");
  QVERIFY2(QFileInfo::exists(generatedOutput),
           qPrintable(QStringLiteral("generated G-code should exist: %1").arg(generatedOutput)));
  QVERIFY2(QFileInfo(generatedOutput).size() > 0, "generated G-code should be non-empty");

  QTRY_VERIFY_WITH_TIMEOUT(preview.gcodePreviewData().startsWith("GCV1"), 5000);
  QVERIFY2(preview.layerCount() > 0,
           qPrintable(QStringLiteral("Preview should expose layers, got %1").arg(preview.layerCount())));
  QVERIFY2(preview.moveCount() > 0,
           qPrintable(QStringLiteral("Preview should expose moves, got %1").arg(preview.moveCount())));
  QVERIFY2(gcv1SegmentCount(preview.gcodePreviewData()) > 0,
           "Preview renderer payload should contain packed segments");

  QCOMPARE(preview.currentMove(), preview.moveCount());
  QVERIFY(!preview.totalTime().contains(QStringLiteral("--")));
  QCOMPARE(preview.currentTime(), preview.totalTime());
  const QString normalTime = preview.totalTime();
  QCOMPARE(preview.moveWindowEnd(), preview.moveCount());
  preview.stepCurrentMove(-1);
  QVERIFY(preview.currentTime() != normalTime);
  preview.setCurrentMove(preview.moveWindowEnd());
  QCOMPARE(preview.currentTime(), normalTime);
  preview.setStealthMode(true);
  QCOMPARE(preview.timeAtMove(preview.moveCount()), preview.totalTime());
  preview.setStealthMode(false);
  QCOMPARE(preview.currentTime(), normalTime);
  QCOMPARE(preview.timeAtMove(0), QStringLiteral("0s"));
  QVERIFY(preview.timeAtMove(preview.moveCount() / 2) != normalTime);

  const QByteArray payloadBeforeInteraction = preview.gcodePreviewData();
  const int maxLayer = qMax(0, preview.layerCount() - 1);
  preview.setLayerRange(0, qMin(1, maxLayer));
  preview.moveLayerRange(1);
  preview.setCurrentMove(qMin(2, preview.moveCount()));
  preview.setViewModeIndex(PreviewViewModel::VT_Speed);
  preview.setShowTravelMoves(false);
  QVERIFY2(preview.gcodePreviewData().startsWith("GCV1"),
           "Preview payload must survive layer/move/view interactions");
  QVERIFY2(gcv1SegmentCount(preview.gcodePreviewData()) > 0,
           "Preview segment payload must remain non-empty after travel filtering");
  preview.setShowTravelMoves(true);
  QVERIFY2(preview.gcodePreviewData().startsWith("GCV1"),
           "Preview payload must survive restoring travel moves");
  QVERIFY2(gcv1SegmentCount(preview.gcodePreviewData()) >= gcv1SegmentCount(payloadBeforeInteraction),
           "restoring travel moves should not lose the original Preview segment payload");

  QTemporaryDir exportDir(QDir::tempPath() + QStringLiteral("/owzx_workflow_export_XXXXXX"));
  QVERIFY2(exportDir.isValid(), "temporary workflow export directory should be available");

  const QString currentExportPath = exportDir.filePath(QStringLiteral("workflow_current.gcode"));
  QVERIFY2(editor.requestExportGCode(currentExportPath),
           "current-plate export should succeed after the workflow slice");
  // Phase 239 (ENGN-03): export copies are async (QtConcurrent worker).
  QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(currentExportPath), 30000);
  QVERIFY2(QFileInfo(currentExportPath).size() == QFileInfo(generatedOutput).size(),
           "current export should match the generated G-code byte size");
  QVERIFY2(QFileInfo::exists(generatedOutput),
           "current export must preserve the generated source G-code");

  // G-13 followup: the previous export's worker may still be finalizing (the
  // destination file appears before the busy flag clears); wait it out or the
  // request below is refused with "already in progress".
  QTRY_VERIFY_WITH_TIMEOUT(!editor.exportBusy(), 30000);
  QVERIFY2(editor.requestExportAllGCode(exportDir.path(), QStringLiteral("workflow_all")),
           "all-valid-plate export should succeed for the sliced workflow result");
  const QString allExportPath = exportDir.filePath(QStringLiteral("workflow_all_plate1.gcode"));
  QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(allExportPath), 30000);
  QVERIFY2(QFileInfo(allExportPath).size() == QFileInfo(generatedOutput).size(),
           "all-plate export should match the generated G-code byte size");

  slice.clearResults();
  QTRY_VERIFY(!QFileInfo::exists(generatedOutput));
  QVERIFY(QFileInfo::exists(allExportPath));
}

void E2EWorkflowTests::test_preview_receives_gcode_data()
{
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);

  // Load model
  QVERIFY(project.loadFile(kStlPath));

  // v2.7 P0: wait for async loadFile to finish (queued model/plate assignment)
  QSignalSpy _loadSpy(&project, &ProjectService::loadFinished);
  QVERIFY(_loadSpy.isValid());
  QTRY_VERIFY_WITH_TIMEOUT(_loadSpy.count() > 0, 10000);

  // Start slice
  QSignalSpy finishedSpy(&slice, &SliceService::sliceFinished);
  QSignalSpy failedSpy(&slice, &SliceService::sliceFailed);

  applyMinimalPrinterConfig(slice, project);
  ensureModelOnBed(project);
  slice.startSlice(QStringLiteral("preview_test"));

  QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() > 0 || failedSpy.count() > 0, 120000);

  E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("preview-data slice seed"), finishedSpy, failedSpy);

  // PreviewViewModel should have received G-code data
  // Note: preview rebuilds from outputPath signal; in test we check
  // that the slice output is accessible for preview consumption
  const QString outputPath = slice.outputPath();
  QVERIFY2(!outputPath.isEmpty(), "slice should produce G-code for preview");
  QVERIFY2(QFileInfo::exists(outputPath),
           qPrintable(QStringLiteral("G-code file for preview should exist: %1").arg(outputPath)));

  // Layer count should be positive after slicing
  QVERIFY2(slice.resultLayerCount() > 0,
           qPrintable(QStringLiteral("layer count should be > 0, got: %1").arg(slice.resultLayerCount())));

  // Clean up
  if (QFileInfo::exists(outputPath))
    QFile::remove(outputPath);
}

void E2EWorkflowTests::automaticSliceDoesNotBlockEditing()
{
  BackendContext ctx;
  auto *editor = qobject_cast<EditorViewModel *>(ctx.editorViewModel());
  auto *config = qobject_cast<ConfigViewModel *>(ctx.configViewModel());
  auto *settings = qobject_cast<SettingsViewModel *>(ctx.settingsViewModel());
  auto *slice = qobject_cast<SliceService *>(ctx.sliceService());
  QVERIFY(editor && config && settings && slice);
  settings->setAutoSliceEnabled(true);
  settings->setAutoSlicePrepare(true);
  settings->setAutoSliceDelayMs(0);
  ctx.requestSelectTab(ctx.tp3DEditor());
  QVERIFY(editor->loadFile(kStlPath));
  QTRY_VERIFY_WITH_TIMEOUT(editor->canRequestSlice(), 10000);
  editor->selectVolumeBySource(0, 0);
  QSignalSpy finished(slice, &SliceService::sliceFinished);
  bool started = false;
  connect(slice, &SliceService::slicingChanged, &ctx, [&] {
    if (!slice->slicing())
      return;
    started = true;
    QVERIFY(slice->automaticSlice());
    QVERIFY(ctx.isSlicing() && !ctx.isBusy() && !ctx.guiBusy());
    QVERIFY(ctx.canSave() && ctx.canImport() && !ctx.canExport());
    QVERIFY(ctx.openVibeEditor(QStringLiteral("sculpt"), QStringLiteral("edit selected mesh")));
    QVERIFY(ctx.topbarNewProject());
    QCOMPARE(editor->modelCount(), 0);
  });
  config->setLayerHeight(0.14);
  QTRY_VERIFY_WITH_TIMEOUT(started && !slice->slicing(), 30000);
  QCOMPARE(finished.size(), 0);
  QCOMPARE(editor->modelCount(), 0);
  QVERIFY(!editor->hasSliceResult() && !ctx.canExport());
  QCOMPARE(ctx.currentPage(), ctx.tp3DEditor());
}

void E2EWorkflowTests::automaticSlicePlateScope()
{
  BackendContext ctx;
  auto *editor = qobject_cast<EditorViewModel *>(ctx.editorViewModel());
  auto *config = qobject_cast<ConfigViewModel *>(ctx.configViewModel());
  auto *settings = qobject_cast<SettingsViewModel *>(ctx.settingsViewModel());
  auto *slice = qobject_cast<SliceService *>(ctx.sliceService());
  QVERIFY(editor && config && settings && slice);
  settings->setAutoSliceEnabled(true);
  settings->setAutoSlicePrepare(true);
  settings->setAutoSliceDelayMs(70);
  ctx.requestSelectTab(ctx.tp3DEditor());
  QVERIFY(editor->loadFile(kStlPath));
  QTRY_VERIFY_WITH_TIMEOUT(editor->canRequestSlice(), 10000);
  QVERIFY(editor->clonePlate(0));
  QVERIFY(editor->addPlate());
  QVERIFY(editor->setCurrentPlateIndex(0));
  QSignalSpy finished(slice, &SliceService::sliceFinished);
  int starts = 0;
  const auto onStart = connect(slice, &SliceService::slicingChanged, &ctx, [&] {
    if (!slice->slicing())
      return;
    ++starts;
    QVERIFY(editor->canSliceAll());
    QVERIFY(slice->automaticSlice());
    QCOMPARE(slice->activeSlicePlateIndices(), QList<int>{0});
    if (starts == 1)
      QVERIFY(editor->setCurrentPlateIndex(2));
  });
  config->setLayerHeight(0.18);
  QVERIFY(editor->setCurrentPlateIndex(2));
  QVERIFY(editor->setCurrentPlateIndex(0));
  QTest::qWait(160);
  QCOMPARE(starts, 0);
  editor->invalidateSliceResultsForConfigChange(1);
  QTest::qWait(160);
  QCOMPARE(starts, 0);
  config->setLayerHeight(0.16);
  QTRY_VERIFY_WITH_TIMEOUT(starts == 1 && !slice->slicing(), 30000);
  QCOMPARE(editor->currentPlateIndex(), 2);
  QCOMPARE(finished.size(), 0);
  QVERIFY(!editor->canExportGCode());
  config->setLayerHeight(0.14); // empty current plate must not start work elsewhere
  QTest::qWait(160);
  QCOMPARE(starts, 1);
  QVERIFY(editor->setCurrentPlateIndex(0));
  QVERIFY(!editor->canExportGCode());
  config->setLayerHeight(0.12);
  QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 120000);
  QCOMPARE(starts, 2);
  QVERIFY(editor->canExportGCode());
  QVERIFY(editor->canRequestSlice());
  QVERIFY2(editor->sliceActionHint().contains(QStringLiteral("预览")),
           qPrintable(editor->sliceActionHint()));
  {
    QSignalSpy previewSpy(editor, &EditorViewModel::previewRequested);
    const auto genBefore = slice->sliceGeneration();
    QVERIFY(editor->requestPlateSlice(0, false));
    QVERIFY(!slice->slicing());
    QCOMPARE(slice->sliceGeneration(), genBefore);
    QCOMPARE(finished.size(), 1);
    QCOMPARE(previewSpy.size(), 1);
  }
  QVERIFY(editor->canSliceAll()); // the populated second plate still needs a slice
  QVERIFY(!slice->hasPlateResult(1));
  disconnect(onStart);

  // Compare every executable line. Ignore comments such as generation timestamps.
  const auto commands = [&]() {
    QFile output(editor->sliceOutputPath());
    QByteArray bytes;
    if (output.open(QIODevice::ReadOnly)) {
      while (!output.atEnd()) {
        auto line = output.readLine();
        const auto comment = line.indexOf(';');
        if (comment >= 0)
          line.truncate(comment);
        line = line.trimmed();
        if (!line.isEmpty())
          bytes.append(line).append('\n');
      }
    }
    return bytes;
  };
  const auto automatic = commands();
  QVERIFY(automatic.contains("G1 "));
  QVERIFY(editor->requestPlateSlice(0, true));
  QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 2, 120000);
  QVERIFY(!slice->automaticSlice());
  QCOMPARE(commands(), automatic);
}

void E2EWorkflowTests::automaticSliceLifecycle()
{
  BackendContext ctx;
  auto *editor = qobject_cast<EditorViewModel *>(ctx.editorViewModel());
  auto *config = qobject_cast<ConfigViewModel *>(ctx.configViewModel());
  auto *settings = qobject_cast<SettingsViewModel *>(ctx.settingsViewModel());
  auto *slice = qobject_cast<SliceService *>(ctx.sliceService());
  auto *preview = qobject_cast<PreviewViewModel *>(ctx.previewViewModel());
  QVERIFY(editor && config && settings && slice && preview);
  settings->setAutoSliceEnabled(true);
  settings->setAutoSlicePrepare(true);
  settings->setAutoSlicePreview(true);
  settings->setAutoSliceDelayMs(120);
  ctx.requestSelectTab(ctx.tp3DEditor());
  QVERIFY(editor->loadFile(kStlPath));
  QTRY_VERIFY_WITH_TIMEOUT(editor->canRequestSlice(), 10000);
  QSignalSpy finished(slice, &SliceService::sliceFinished);
  QSignalSpy failed(slice, &SliceService::sliceFailed);
  QSignalSpy switched(&ctx, &BackendContext::currentPageChanged);
  const auto initial = slice->sliceGeneration();
  config->setLayerHeight(0.18);
  QTest::qWait(45);
  config->setLayerHeight(0.16);
  config->setLayerHeight(0.10);
  QCOMPARE(config->layerHeight(), 0.10);
  QVERIFY(!slice->slicing());
  QVERIFY(!editor->hasSliceResult());
  QTRY_VERIFY_WITH_TIMEOUT(!finished.isEmpty() || !failed.isEmpty(), 120000);
  QVERIFY2(failed.isEmpty(), qPrintable(slice->statusLabel()));
  QCOMPARE(finished.size(), 1);
  QVERIFY(slice->sliceGeneration() > initial);
  QVERIFY(slice->automaticSlice());
  QCOMPARE(switched.size(), 0);
  QCOMPARE(ctx.currentPage(), ctx.tp3DEditor());
  QVERIFY(editor->canExportGCode());
  QVERIFY(editor->canRequestSlice());
  QVERIFY2(editor->sliceActionHint().contains(QStringLiteral("预览")),
           qPrintable(editor->sliceActionHint()));
  {
    QSignalSpy previewSpy(editor, &EditorViewModel::previewRequested);
    const auto genBefore = slice->sliceGeneration();
    editor->requestSlice();
    QVERIFY(!slice->slicing());
    QCOMPARE(slice->sliceGeneration(), genBefore);
    QCOMPARE(finished.size(), 1);
    QCOMPARE(previewSpy.size(), 1);
  }
  QVERIFY(QFileInfo::exists(editor->sliceOutputPath()));
  const int fineLayers = preview->layerCount();
  QVERIFY(fineLayers > 0);
  const auto reused = slice->persistentSliceReuseCount();

  ctx.requestSelectTab(ctx.tpPreview());
  settings->setAutoSlicePreview(false);
  config->setLayerHeight(0.14);
  QVERIFY(!editor->canExportGCode());
  QTest::qWait(180);
  QVERIFY(!slice->slicing());
  QCOMPARE(finished.size(), 1);
  settings->setAutoSlicePreview(true);
  settings->setAutoSliceDelayMs(0);
  config->setLayerHeight(0.20);
  QTRY_VERIFY_WITH_TIMEOUT(finished.size() == 2 || !failed.isEmpty(), 120000);
  QVERIFY2(failed.isEmpty(), qPrintable(slice->statusLabel()));
  QCOMPARE(ctx.currentPage(), ctx.tpPreview());
  QCOMPARE(slice->persistentSliceReuseCount(), reused + 1);
  QVERIFY(preview->layerCount() > 0 && preview->layerCount() < fineLayers);
  QVERIFY(editor->canExportGCode());

  ctx.requestSelectTab(ctx.tp3DEditor());
  settings->setAutoSlicePrepare(false);
  config->setLayerHeight(0.18);
  QTest::qWait(60);
  QCOMPARE(finished.size(), 2);
  QVERIFY(!slice->slicing());
  settings->setAutoSlicePrepare(true);
  bool adopted = false;
  connect(slice, &SliceService::slicingChanged, &ctx, [&] {
    if (slice->slicing() && slice->automaticSlice()) {
      const auto generation = slice->sliceGeneration();
      QVERIFY(editor->canRequestSlice());
      QVERIFY(ctx.canSlice());
      QVERIFY(slice->canSwitchPlate());
      QVERIFY(slice->sliceActivity().value("automatic").toBool());
      editor->requestSlice();
      QCOMPARE(slice->sliceGeneration(), generation);
      QVERIFY(!slice->automaticSlice());
      QVERIFY(!slice->sliceActivity().value("automatic").toBool());
      QVERIFY(!ctx.guiBusy());
      QVERIFY(ctx.isBusy() && !ctx.canSave() && !ctx.canImport());
      adopted = true;
    }
  });
  config->setLayerHeight(0.16);
  QTRY_VERIFY_WITH_TIMEOUT(finished.size() == 3 || !failed.isEmpty(), 120000);
  QVERIFY2(failed.isEmpty(), qPrintable(slice->statusLabel()));
  QVERIFY(adopted);
  QCOMPARE(ctx.currentPage(), ctx.tpPreview());
  QCOMPARE(finished.size(), 3);
}

void E2EWorkflowTests::automaticSliceEditsAndCancellation()
{
  BackendContext ctx;
  auto *editor = qobject_cast<EditorViewModel *>(ctx.editorViewModel());
  auto *config = qobject_cast<ConfigViewModel *>(ctx.configViewModel());
  auto *settings = qobject_cast<SettingsViewModel *>(ctx.settingsViewModel());
  auto *slice = qobject_cast<SliceService *>(ctx.sliceService());
  QVERIFY(editor && config && settings && slice);
  settings->setAutoSliceEnabled(true);
  settings->setAutoSlicePrepare(true);
  settings->setAutoSliceDelayMs(70);
  ctx.requestSelectTab(ctx.tp3DEditor());
  QVERIFY(editor->loadFile(kStlPath));
  QTRY_VERIFY_WITH_TIMEOUT(editor->canRequestSlice(), 10000);
  QSignalSpy finished(slice, &SliceService::sliceFinished);
  int starts = 0;
  connect(slice, &SliceService::slicingChanged, &ctx, [&] {
    if (!slice->slicing())
      return;
    ++starts;
    QVERIFY(slice->automaticSlice());
    if (starts == 1)
      config->setLayerHeight(0.18); // invalidate during launch, before worker delivery
    else if (starts == 3)
      editor->cancelSlice();
  });
  editor->selectObject(0);
  editor->beginGizmoMoveDrag();
  QVERIFY(editor->sliceInteractionActive());
  editor->applyGizmoMoveDelta(1.f, 0.f, 0.f);
  QTest::qWait(140);
  QCOMPARE(starts, 0);
  editor->endGizmoMoveDrag();
  QTRY_VERIFY_WITH_TIMEOUT(finished.size() == 1, 120000);
  QCOMPARE(starts, 2);
  QCOMPARE(config->layerHeight(), 0.18);
  QVERIFY(editor->canExportGCode());
  config->setLayerHeight(0.16);
  QVERIFY(!editor->canExportGCode());
  QTRY_VERIFY_WITH_TIMEOUT(starts == 3 && !slice->slicing(), 30000);
  QTest::qWait(180);
  QCOMPARE(starts, 3);
  QCOMPARE(finished.size(), 1);
  QVERIFY(!editor->canExportGCode());

  config->setLayerHeight(0.14);
  editor->cancelSlice(); // cancel a pending timer, without a worker
  QTest::qWait(150);
  QCOMPARE(starts, 3);
  config->setLayerHeight(0.12);
  settings->setAutoSliceEnabled(false);
  QTest::qWait(150);
  QCOMPARE(starts, 3);
  settings->setAutoSliceEnabled(true);
  config->setLayerHeight(0.10);
  ctx.requestSelectTab(ctx.tpHome());
  QTest::qWait(150);
  QCOMPARE(starts, 3);
  QCOMPARE(ctx.currentPage(), ctx.tpHome());
}

void E2EWorkflowTests::test_backend_switches_to_preview_after_slice()
{
  BackendContext ctx;
  auto *editor = qobject_cast<EditorViewModel *>(ctx.editorViewModel());
  auto *preview = qobject_cast<PreviewViewModel *>(ctx.previewViewModel());
  QVERIFY(editor);
  QVERIFY(preview);

  QCOMPARE(ctx.currentPage(), static_cast<int>(BackendContext::TabPosition::tp3DEditor));
  QCOMPARE(ctx.currentViewMode(), static_cast<int>(BackendContext::ViewMode::View3D));

  QSignalSpy loadSpy(editor, &EditorViewModel::stateChanged);
  QVERIFY(loadSpy.isValid());
  QVERIFY(editor->loadFile(kStlPath));
  QTRY_VERIFY_WITH_TIMEOUT(editor->modelCount() >= 1, 10000);

  QSignalSpy pageSpy(&ctx, &BackendContext::currentPageChanged);
  QVERIFY(pageSpy.isValid());

  QVERIFY2(editor->canRequestSlice(),
           qPrintable(QStringLiteral("editor should be slice-ready: %1").arg(editor->sliceActionHint())));
  // Q12: spy the composition root's slice service so a slice failure FAILs
  // with its reason instead of a bare QTRY timeout.
  const auto *ctxSlice = qobject_cast<SliceService *>(ctx.sliceService());
  QVERIFY(ctxSlice);
  QSignalSpy ctxFailedSpy(ctxSlice, &SliceService::sliceFailed);
  QVERIFY(ctxFailedSpy.isValid());
  editor->requestSlice();

  QTRY_VERIFY_WITH_TIMEOUT(editor->hasSliceResult() || ctxFailedSpy.count() > 0, 120000);
  QVERIFY2(editor->hasSliceResult(),
           qPrintable(QStringLiteral("slice must succeed when slicing prerequisites are "
                                     "present (backend slice), failed: %1")
                          .arg(ctxFailedSpy.isEmpty()
                                   ? QStringLiteral("no failure reason emitted")
                                   : ctxFailedSpy.first().at(0).toString())));
  QCOMPARE(ctx.currentPage(), static_cast<int>(BackendContext::TabPosition::tpPreview));
  QCOMPARE(ctx.currentViewMode(), static_cast<int>(BackendContext::ViewMode::Preview));
  QVERIFY2(pageSpy.count() >= 1, "slice completion should emit currentPageChanged");
  QVERIFY2(!editor->sliceOutputPath().isEmpty(), "slice should expose a G-code output path");
  QVERIFY2(QFileInfo::exists(editor->sliceOutputPath()),
           qPrintable(QStringLiteral("G-code file should exist: %1").arg(editor->sliceOutputPath())));
  QVERIFY2(preview->layerCount() > 0,
           qPrintable(QStringLiteral("preview layer count should be > 0, got %1").arg(preview->layerCount())));
  QVERIFY2(preview->moveCount() > 0,
           qPrintable(QStringLiteral("preview move count should be > 0, got %1").arg(preview->moveCount())));
  QVERIFY2(preview->gcodePreviewData().startsWith("GCV1"),
           "preview payload should use the GCV1 segment format");

  const QString outputPath = editor->sliceOutputPath();
  if (!outputPath.isEmpty() && QFileInfo::exists(outputPath))
    QFile::remove(outputPath);
}

void E2EWorkflowTests::test_preview_parser_handles_extrusion_modes_and_travel_filter()
{
  // PreviewViewModel persists the option-visibility flags in QSettings (upstream
  // app_config parity), and earlier tests in this suite leave
  // preview/showTravelMoves=true behind. This test asserts the first-load
  // defaults, so start from a clean persisted preview group.
  {
    QSettings settings;
    settings.remove(QStringLiteral("preview"));
  }
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);

  QTemporaryFile gcode(QDir::tempPath() + QStringLiteral("/owzx_preview_parser_XXXXXX.gcode"));
  QVERIFY2(gcode.open(), "temporary G-code fixture should be writable");

  const QByteArray fixture = R"gcode(
; generated by OWzx parser regression
; filament_diameter = 1.75
; filament_density = 1.24
M82
T0
G1 F1200 X0 Y0 Z0.20
;TYPE:WALL-OUTER
G1 X10 Y0 E0.50 F1200
G1 X20 Y0 E1.00
G92 E0
G1 X20 Y10 E0.40
G0 X25 Y10 F3000
M83
G1 X30 Y10 E0.20 F1200
G1 X35 Y10 E0.20
T1
;TYPE:FILL
G1 X40 Y10 E0.30
G1 Z0.40 F600
G1 X40 Y20 E0.20
M82
G92 E0
G1 X50 Y20 E0.60
)gcode";

  QCOMPARE(gcode.write(fixture), qint64(fixture.size()));
  QVERIFY(gcode.flush());
  gcode.close();

  QVERIFY2(preview.loadGCodeForPreview(gcode.fileName()),
           "PreviewViewModel should parse a standalone G-code file");

  QCOMPARE(preview.extrudeMoveCount(), 8);
  QCOMPARE(preview.travelMoveCount(), 3);
  // PREVIEW-ALIGN: the tool change emits its own tick segment, which counts
  // toward moveCount (8 extrusions + 3 travels + 1 tick).
  QCOMPARE(preview.moveCount(), 12);
  QVERIFY2(preview.layerCount() >= 2,
           qPrintable(QStringLiteral("layer count should be >= 2, got %1").arg(preview.layerCount())));
  QCOMPARE(preview.toolChangeCount(), 1);
  QCOMPARE(preview.toolChangePositionCount(), 1);
  QCOMPARE(preview.toolChangeExtruderIdAt(0), 1);
  QCOMPARE(preview.extruderCount(), 2);
  QVERIFY2(preview.extruderUsedLength(0) > 0.0, "extruder 0 usage should be tracked");
  QVERIFY2(preview.extruderUsedLength(1) > 0.0, "extruder 1 usage should be tracked");

  QVERIFY2(preview.gcodePreviewData().startsWith("GCV1"),
           "preview payload should use the GCV1 segment format");
  // showTravelMoves defaults to false (upstream Travels/Wipes=false + CONTEXT.md
  // "travel and wipe hidden after first view"), so the GCV1 payload packs only
  // the extrusion segments plus the (default-visible) tool-change ticks on
  // first load. The toggle assertions below cover both.
  QCOMPARE(gcv1SegmentCount(preview.gcodePreviewData()),
           preview.extrudeMoveCount() + preview.toolChangePositionCount());
  QVERIFY2(preview.previewReady(), "loaded fixture should make Preview ready");
  QVERIFY2(preview.gcodeLineCount() > 0, "Preview should expose a bounded G-code text window");
  QVERIFY2(!preview.gcodeLines().isEmpty(), "Preview G-code text window should be non-empty");
  QVERIFY2(preview.currentGcodeLine() > 0, "Preview should track the current G-code line");
  QVERIFY2(preview.currentLayerLabel().contains(QStringLiteral("/")),
           "Preview should expose a user-facing layer summary");

  // Filament (ColorPrint) mode exposes the per-extruder legend. GAP-3 put the
  // dropdown on the upstream view_type_items order (GCodeViewer.cpp:892-901,
  // Filament = row 1); the enum constant keeps the mapping explicit.
  preview.setViewModeIndex(PreviewViewModel::VT_Filament);
  QCOMPARE(preview.legendType(), 2);
  QVERIFY2(preview.legendItems().size() >= 2, "filament mode should expose both extruders in the legend");

  preview.setShowTravelMoves(false);
  // Extrusions + (default-visible) tool-change ticks; travels stay out.
  QCOMPARE(gcv1SegmentCount(preview.gcodePreviewData()),
           preview.extrudeMoveCount() + preview.toolChangePositionCount());

  preview.setShowTravelMoves(true);
  QCOMPARE(gcv1SegmentCount(preview.gcodePreviewData()), preview.moveCount());

  const int targetMove = qMax(1, preview.moveCount() / 2);
  preview.setCurrentMove(targetMove);
  QVERIFY2(preview.currentGcodeLine() > 0, "Preview should keep tracking a current G-code line after move changes");
  bool foundCurrentRow = false;
  int currentRowMove = -1;
  for (const QVariant &rowValue : preview.gcodeLines()) {
    const QVariantMap row = rowValue.toMap();
    if (row.value(QStringLiteral("current")).toBool()) {
      foundCurrentRow = true;
      currentRowMove = row.value(QStringLiteral("move")).toInt();
      QVERIFY2(row.value(QStringLiteral("line")).toInt() == preview.currentGcodeLine(),
               "Current G-code row should match PreviewViewModel::currentGcodeLine");
      break;
    }
  }
  QVERIFY2(foundCurrentRow, "Preview G-code text window should mark one current row");
  QVERIFY2(currentRowMove >= targetMove,
           "Preview G-code text window should highlight the source line at or after the selected move");
}

void E2EWorkflowTests::test_preview_parser_handles_orca_metadata_view_modes_and_ticks()
{
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);

  QTemporaryFile gcode(QDir::tempPath() + QStringLiteral("/owzx_preview_orca_metadata_XXXXXX.gcode"));
  QVERIFY2(gcode.open(), "temporary G-code fixture should be writable");

  const QByteArray fixture = R"gcode(
; generated by OrcaSlicer metadata regression
; filament_diameter = 1.75
; filament_density = 1.24
M82
T0
;LAYER_CHANGE
;Z:0.20
;HEIGHT:0.20
;WIDTH:0.45
M106 S128
M104 S215
M204 S1200
G1 X0 Y0 Z0.20 F6000
;TYPE:WALL-OUTER
G1 X10 Y0 E0.50 F1200
;TIME_ELAPSED:3.0
M107
M109 S205
G0 X10 Y10 F3000
;LAYER_CHANGE
;Z:0.40
;HEIGHT:0.20
;WIDTH:0.50
G1 Z0.40 F600
M83
T1
M204 P900
;TYPE:FILL
G1 X20 Y10 E0.20 F1500
;TIME_ELAPSED:9.0
;COLOR_CHANGE T1 #FF00AA
;PAUSE_PRINT
;CUSTOM_GCODE M117 hello
G92 E0
G1 X30 Y10 E0.10 F1800
)gcode";

  QCOMPARE(gcode.write(fixture), qint64(fixture.size()));
  QVERIFY(gcode.flush());
  gcode.close();

  QVERIFY2(preview.loadGCodeForPreview(gcode.fileName()),
           "PreviewViewModel should parse a metadata-rich Orca-style G-code file");

  QCOMPARE(preview.extrudeMoveCount(), 3);
  QCOMPARE(preview.travelMoveCount(), 3);
  // PREVIEW-ALIGN: the tool change tick occupies its own move slot (+1).
  QCOMPARE(preview.moveCount(), 7);
  QCOMPARE(preview.layerCount(), 2);
  QCOMPARE(preview.toolChangeCount(), 1);
  QCOMPARE(preview.extruderCount(), 2);
  QCOMPARE(preview.layerTimeCount(), 2);
  QVERIFY2(preview.maxLayerTime() >= 3.0f,
           qPrintable(QStringLiteral("layer time should come from elapsed-time tags, got %1").arg(preview.maxLayerTime())));
  QCOMPARE(preview.tickMarkCount(), 3);

  QVariantList ticks = preview.tickMarks();
  bool sawColor = false;
  bool sawPause = false;
  bool sawCustom = false;
  for (const QVariant &tickValue : ticks)
  {
    const QVariantMap tick = tickValue.toMap();
    sawColor = sawColor || tick.value(QStringLiteral("type")).toInt() == 4;
    sawPause = sawPause || tick.value(QStringLiteral("type")).toInt() == 0;
    sawCustom = sawCustom || tick.value(QStringLiteral("type")).toInt() == 1;
  }
  QVERIFY2(sawColor, "parsed tick data should include a color-change marker");
  QVERIFY2(sawPause, "parsed tick data should include a pause marker");
  QVERIFY2(sawCustom, "parsed tick data should include a custom G-code marker");

  QVERIFY2(preview.hasToolPosition(), "final move cursor should still expose marker data");
  QCOMPARE(preview.toolMoveIndex(), preview.moveCount() - 1);

  preview.setCurrentMove(1);
  QVERIFY2(preview.hasToolPosition(), "first extrusion should expose marker data");
  QVERIFY2(preview.toolIsExtrusion(), "first extrusion should be marked as extrusion");
  QVERIFY2(preview.toolFanSpeed() > 49.0 && preview.toolFanSpeed() < 51.0,
           qPrintable(QStringLiteral("M106 S128 should be normalized near 50%%, got %1").arg(preview.toolFanSpeed())));
  QCOMPARE(qRound(preview.toolTemperature()), 215);
  QCOMPARE(qRound(preview.toolAcceleration()), 1200);
  QVERIFY2(preview.toolWidth() > 0.44 && preview.toolWidth() < 0.46,
           qPrintable(QStringLiteral("WIDTH metadata should be stored on the segment, got %1").arg(preview.toolWidth())));

  // GAP-3 (PREVIEW-VIEWMODES-UPSTREAM): Fan Speed and Temperature are upstream
  // dropdown rows (addressed by their EViewType constants); Acceleration and
  // Tool are retained internal capabilities addressed directly.
  preview.setViewModeIndex(PreviewViewModel::VT_FanSpeed);
  QCOMPARE(preview.legendType(), 1);
  QVERIFY2(preview.legendGradientMaxLabel().toDouble() > preview.legendGradientMinLabel().toDouble(),
           "fan-speed mode should expose a non-degenerate parsed range");

  preview.setViewModeIndex(PreviewViewModel::VT_Temperature);
  QCOMPARE(preview.legendType(), 1);
  QVERIFY2(preview.legendGradientMaxLabel().toDouble() > preview.legendGradientMinLabel().toDouble(),
           "temperature mode should expose a non-degenerate parsed range");

  preview.setViewModeIndex(PreviewViewModel::VT_Acceleration);
  QCOMPARE(preview.legendType(), 1);
  QVERIFY2(preview.legendGradientMaxLabel().toDouble() > preview.legendGradientMinLabel().toDouble(),
           "acceleration mode should expose S/P/T M204 variants as a parsed range");

  preview.setViewModeIndex(PreviewViewModel::VT_Tool);
  QCOMPARE(preview.legendType(), 2);
  QVERIFY2(preview.legendItems().size() >= 2, "tool mode should list both used extruders");
}

void E2EWorkflowTests::test_preview_parser_ignores_z_hop_travel_as_layer()
{
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);

  QTemporaryFile gcode(QDir::tempPath() + QStringLiteral("/owzx_preview_zhop_XXXXXX.gcode"));
  QVERIFY2(gcode.open(), "temporary G-code fixture should be writable");

  const QByteArray fixture = R"gcode(
; Z-hop regression: travel lift inside one printed layer must not become a selectable empty layer
M82
G1 F1200 X0 Y0 Z0.20
;TYPE:WALL-OUTER
G1 X10 Y0 E0.50 F1200
G1 Z0.80 F600
G0 X20 Y0 F3000
G1 Z0.20 F600
G1 X30 Y0 E1.00 F1200
G1 Z0.40 F600
G1 X30 Y10 E1.50 F1200
)gcode";

  QCOMPARE(gcode.write(fixture), qint64(fixture.size()));
  QVERIFY(gcode.flush());
  gcode.close();

  QVERIFY2(preview.loadGCodeForPreview(gcode.fileName()),
           "PreviewViewModel should parse a standalone G-code file");

  QCOMPARE(preview.extrudeMoveCount(), 3);
  QCOMPARE(preview.travelMoveCount(), 5);
  QCOMPARE(preview.moveCount(), 8);
  QCOMPARE(preview.layerCount(), 2);

  preview.setLayerRange(1, 1);
  QCOMPARE(preview.currentLayerMin(), 1);
  QCOMPARE(preview.currentLayerMax(), 1);
}

void E2EWorkflowTests::test_variable_layer_height_adaptive_changes_gcode()
{
  ProjectService project;
  SliceService slice(&project);
  EditorViewModel editor(&project, &slice);

  QVERIFY(project.loadFile(kStlPath));
  QSignalSpy loadSpy(&project, &ProjectService::loadFinished);
  QVERIFY(loadSpy.isValid());
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);

  applyMinimalPrinterConfig(slice, project);
  QVERIFY(ensureModelOnBed(project));

  QSignalSpy finished(&slice, &SliceService::sliceFinished);
  QSignalSpy failed(&slice, &SliceService::sliceFailed);
  slice.startSlice(QStringLiteral("vlh_baseline"));
  QTRY_VERIFY_WITH_TIMEOUT(finished.count() > 0 || failed.count() > 0, 120000);
  E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("baseline slice"), finished, failed);
  const int baselineLayers = slice.resultLayerCount();
  QVERIFY(baselineLayers > 0);

  const auto extrusionZ = [](SliceService &service) {
    QList<int> layers;
    const auto pkg = service.cachedPreviewPackage(service.outputPath()).package;
    if (pkg)
      for (const auto &segment : pkg->segments) {
        if (segment.kind != OWzx::PreviewKindExtrude)
          continue;
        const int z = qRound(segment.z2 * 1000);
        if (layers.isEmpty() || layers.back() != z)
          layers.append(z);
      }
    return layers;
  };
  const auto baseline = extrusionZ(slice);
  QVERIFY(baseline.size() > 5);
  const auto reuse = slice.persistentSliceReuseCount();
  editor.selectObject(0);
  const auto *object = project.rawModel()->objects.front();
  const double top = object->instance_bounding_box(0).max.z();
  QVERIFY(std::abs(editor.variableLayerHeightObjectHeightMm() - top) < 1.e-5);
  QVERIFY(editor.applyAdaptiveVariableLayerHeight(0.0f)); // quality=0 => finer layers
  QVERIFY(editor.variableLayerHeightHasProfile());
  const auto &profile = object->layer_height_profile.get();
  QVERIFY(profile.size() >= 4);
  QVERIFY(std::abs(profile[profile.size() - 2] - top) < 1.e-5);
  const auto samples = editor.variableLayerHeightSamples();
  QVERIFY(samples.size() > 5);
  const int estimatedLayers = editor.variableLayerHeightEstimatedLayers();
  QCOMPARE(samples.size(), estimatedLayers);
  QCOMPARE(samples.front().toMap().value("zMin").toDouble(), 0.);
  QVERIFY(samples.back().toMap().value("zMax").toDouble() >
          samples.back().toMap().value("zMin").toDouble());
  double minH=1e9,maxH=0; for (const auto &v:samples){const double h=v.toMap().value("height").toDouble(); minH=std::min(minH,h); maxH=std::max(maxH,h);} 
  QVERIFY(maxH > minH + 0.001);

  QVERIFY(!slice.hasPlateResult(0));
  QCOMPARE(slice.persistentSliceCount(), 1);
  finished.clear();
  failed.clear();
  slice.startSlice(QStringLiteral("vlh_adaptive"));
  QTRY_VERIFY_WITH_TIMEOUT(finished.count() > 0 || failed.count() > 0, 120000);
  E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("adaptive slice"), finished, failed);
  const int adaptiveLayers = slice.resultLayerCount();
  QVERIFY(adaptiveLayers > 0);
  QVERIFY(!slice.outputPath().isEmpty());
  QCOMPARE(slice.persistentSliceReuseCount(), reuse + 1);
  const auto hot = extrusionZ(slice);
  SliceService cold(&project);
  applyMinimalPrinterConfig(cold, project);
  QSignalSpy coldFinished(&cold, &SliceService::sliceFinished);
  QSignalSpy coldFailed(&cold, &SliceService::sliceFailed);
  cold.startSlice(QStringLiteral("vlh_cold"));
  QTRY_VERIFY_WITH_TIMEOUT(!coldFinished.isEmpty() || !coldFailed.isEmpty(), 120000);
  E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("adaptive cold slice"), coldFinished, coldFailed);
  const auto reference = extrusionZ(cold);
  QVERIFY(reference.size() > 5);
  QVERIFY(reference != baseline);
  QCOMPARE(hot, reference);
  QCOMPARE(estimatedLayers, reference.size());
  QCOMPARE(adaptiveLayers, cold.resultLayerCount());

  // Reuse the already sampled object. Invalidate cached Z extents on each
  // edit even when the first instance is changed by an object-level action.
  QVERIFY(project.setObjectPosition(0, 110.f, 0.5f, -110.f));
  QVERIFY(std::abs(editor.variableLayerHeightObjectHeightMm() - top - 0.5) < 1.e-5);
  QVERIFY(project.setObjectScale(0, 1.f, 1.f, 2.f));
  QVERIFY(std::abs(editor.variableLayerHeightObjectHeightMm() - 2. * top - 0.5) < 1.e-5);
  // The STL's Y coordinates are all negative. At +90 degrees the part
  // is entirely below the bed, at -90 degrees it is above the bed.
  QVERIFY(project.setObjectRotation(0, 90.f, 0.f, 0.f));
  QVERIFY(object->instance_bounding_box(0).max.z() < 0.);
  QCOMPARE(editor.variableLayerHeightObjectHeightMm(), 0.);
  QCOMPARE(editor.variableLayerHeightEstimatedLayers(), 0);
  QVERIFY(!editor.applyAdaptiveVariableLayerHeight(0.5f));
  QVERIFY(project.setObjectRotation(0, -90.f, 0.f, 0.f));
  QVERIFY(object->instance_bounding_box(0).max.z() > 0.);
  QVERIFY(std::abs(editor.variableLayerHeightObjectHeightMm() -
                   object->instance_bounding_box(0).max.z()) < 1.e-4);

  // A single layer has a complete pair of bounds. A tall part keeps all
  // physical layers even though the chart has at most 256 samples.
  QVERIFY(project.setObjectRotation(0, 0.f, 0.f, 0.f));
  QVERIFY(project.setObjectPosition(0, 110.f, 0.f, -110.f));
  QVERIFY(project.setObjectScale(0, 1.f, 1.f, float(0.2 / top)));
  QCOMPARE(editor.variableLayerHeightEstimatedLayers(), 1);
  QCOMPARE(editor.variableLayerHeightSamples().size(), 1);
  QVERIFY(project.setObjectScale(0, 1.f, 1.f, float(120. / top)));
  const auto tall = editor.variableLayerHeightSamples();
  QCOMPARE(tall.size(), 256);
  QCOMPARE(editor.variableLayerHeightEstimatedLayers(), 600);
  QVERIFY(std::abs(tall.last().toMap().value("zMax").toDouble() - 120.) < 1.e-4);
}

void E2EWorkflowTests::test_model_change_invalidates_slice_result()
{
  ProjectService project;
  SliceService slice(&project);
  EditorViewModel editor(&project, &slice);

  // Load model
  QVERIFY(project.loadFile(kStlPath));

  // v2.7 P0: wait for async loadFile to finish (queued model/plate assignment)
  QSignalSpy _loadSpy(&project, &ProjectService::loadFinished);
  QVERIFY(_loadSpy.isValid());
  QTRY_VERIFY_WITH_TIMEOUT(_loadSpy.count() > 0, 10000);

  // Slice
  QSignalSpy finishedSpy(&slice, &SliceService::sliceFinished);
  QSignalSpy failedSpy(&slice, &SliceService::sliceFailed);

  applyMinimalPrinterConfig(slice, project);
  ensureModelOnBed(project);
  // Call startSlice directly; editor.requestSlice() can early-return in this test setup.
  slice.startSlice(QStringLiteral("invalidate_test"));
  QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() > 0 || failedSpy.count() > 0, 120000);

  E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("invalidation slice seed"), finishedSpy, failedSpy);

  // Verify slice result exists
  QVERIFY2(editor.hasSliceResult(), "should have slice result after slicing");

  // Modify the model (delete object) to invalidate the result
  const int objIdx = editor.selectedObjectIndex();
  if (objIdx >= 0)
  {
    editor.deleteObject(objIdx);

    // After model change, the slice result should be invalidated
    // (EditorViewModel clears slice state on object deletion)
    // The m_slicedPlateIndices should be cleared or no longer valid
    QVERIFY2(editor.modelCount() == 0 || !editor.hasSliceResult(),
             "slice result should be invalidated after model change");
  }

  // Clean up
  const QString outputPath = slice.outputPath();
  if (!outputPath.isEmpty() && QFileInfo::exists(outputPath))
    QFile::remove(outputPath);
}

void E2EWorkflowTests::test_slice_affecting_bed_change_marks_current_result_stale()
{
  ProjectService project;
  SliceService slice(&project);
  EditorViewModel editor(&project, &slice);

  QSignalSpy loadSpy(&project, &ProjectService::loadFinished);
  QVERIFY(loadSpy.isValid());
  QVERIFY2(editor.loadFile(kStlPath), "importing a model through EditorViewModel should start");
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
  QVERIFY2(loadSpy.takeFirst().at(0).toBool(), "model import should complete successfully");

  QSignalSpy finishedSpy(&slice, &SliceService::sliceFinished);
  QSignalSpy failedSpy(&slice, &SliceService::sliceFailed);
  QVERIFY(finishedSpy.isValid());
  QVERIFY(failedSpy.isValid());

  applyMinimalPrinterConfig(slice, project);
  ensureModelOnBed(project);
  slice.startSlice(QStringLiteral("readiness_stale_test"));
  QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() > 0 || failedSpy.count() > 0, 120000);
  E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("stale-readiness slice seed"), finishedSpy, failedSpy);

  const int plateIndex = editor.currentPlateIndex();
  const QString slicedOutputPath = slice.outputPath();
  QVERIFY2(!slicedOutputPath.isEmpty(), "slice should expose a G-code output path");
  QVERIFY2(QFileInfo::exists(slicedOutputPath),
           qPrintable(QStringLiteral("G-code file should exist before invalidation: %1").arg(slicedOutputPath)));
  QVERIFY2(editor.hasSliceResult(), "EditorViewModel should expose the fresh slice result");
  QVERIFY2(editor.canPreview(), "Preview should be available for a fresh current-plate result");
  QVERIFY2(editor.canExportGCode(), "Export should be available for a fresh current-plate result");
  QCOMPARE(editor.plateSliceResultStatus(plateIndex),
           int(EditorViewModel::SliceResultValid));

  editor.setBedWidth(editor.bedWidth() + 1.0f);

  QVERIFY2(!editor.hasSliceResult(), "bed shape changes must invalidate the current slice result");
  QVERIFY2(!editor.canPreview(), "Preview must be disabled for a stale current-plate result");
  QVERIFY2(!editor.canExportGCode(), "Export must be disabled for a stale current-plate result");
  QVERIFY2(editor.canRequestSlice(), "stale current-plate results should reopen slicing");
  QCOMPARE(editor.plateSliceResultStatus(plateIndex),
           int(EditorViewModel::SliceResultStale));
  QVERIFY2(editor.previewActionHint().contains(QStringLiteral("已过期")),
           qPrintable(editor.previewActionHint()));
  QVERIFY2(editor.exportActionHint().contains(QStringLiteral("已过期")),
           qPrintable(editor.exportActionHint()));

  // Phase 239 (ENGN-01): switching to preview with a stale current-plate
  // result now kicks the auto-reslice (upstream Plater.cpp:6165-6234
  // do_reslice) and arms the pending page switch instead of only showing the
  // staleness hint. The switch itself completes on sliceFinished.
  QSignalSpy previewSwitchSpy(&editor, &EditorViewModel::previewRequested);
  QVERIFY(previewSwitchSpy.isValid());
  editor.switchToPreview();
  QVERIFY2(editor.pendingPreviewAfterSlice(),
           "stale preview switch should arm the pending switch flag");
  QVERIFY2(slice.slicing(),
           "stale preview switch should start the automatic re-slice");
  // Cancel the auto-reslice so the assertions below (and the teardown) do not
  // race the slicing worker; a cancelled reslice must NOT switch to preview.
  editor.cancelSlice();
  QTRY_VERIFY_WITH_TIMEOUT(!slice.slicing(), 30000);
  QVERIFY2(previewSwitchSpy.count() == 0,
           "a cancelled auto-reslice must not complete the preview switch");

  const QString exportPath = QDir::tempPath() + QStringLiteral("/owzx_stale_export_blocked.gcode");
  QFile::remove(exportPath);
  QVERIFY2(!editor.requestExportGCode(exportPath),
           "stale current-plate results must not export the previous G-code path");
  QVERIFY2(!QFileInfo::exists(exportPath), "blocked stale export must not create a file");

  if (QFileInfo::exists(slicedOutputPath))
    QFile::remove(slicedOutputPath);
}

void E2EWorkflowTests::test_import_invalidates_slice_output_and_preview_payload()
{
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  EditorViewModel editor(&project, &slice);

  QSignalSpy loadSpy(&project, &ProjectService::loadFinished);
  QVERIFY(loadSpy.isValid());
  QVERIFY2(editor.loadFile(kStlPath), "importing a model through EditorViewModel should start");
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
  QVERIFY2(loadSpy.takeFirst().at(0).toBool(), "model import should complete successfully");

  QSignalSpy finishedSpy(&slice, &SliceService::sliceFinished);
  QSignalSpy failedSpy(&slice, &SliceService::sliceFailed);
  QVERIFY(finishedSpy.isValid());
  QVERIFY(failedSpy.isValid());

  applyMinimalPrinterConfig(slice, project);
  ensureModelOnBed(project);
  slice.startSlice(QStringLiteral("import_invalidate_test"));
  QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() > 0 || failedSpy.count() > 0, 120000);
  E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("import-invalidation slice seed"), finishedSpy, failedSpy);

  QTRY_VERIFY_WITH_TIMEOUT(preview.gcodePreviewData().startsWith("GCV1"), 5000);
  const QString staleOutputPath = slice.outputPath();
  QVERIFY2(!staleOutputPath.isEmpty(), "slice should expose a G-code output path before import");
  QVERIFY2(QFileInfo::exists(staleOutputPath),
           qPrintable(QStringLiteral("G-code file should exist before import: %1").arg(staleOutputPath)));
  QVERIFY2(preview.moveCount() > 0, "preview should contain parsed moves before import");
  QVERIFY2(preview.layerCount() > 0, "preview should contain parsed layers before import");

  QSignalSpy reloadSpy(&project, &ProjectService::loadFinished);
  QVERIFY(reloadSpy.isValid());
  QVERIFY2(editor.loadFile(kStlPath), "reimporting a model should start");
  QTRY_VERIFY_WITH_TIMEOUT(reloadSpy.count() > 0, 10000);
  QVERIFY2(reloadSpy.takeFirst().at(0).toBool(), "model reimport should complete successfully");

  QVERIFY2(slice.outputPath().isEmpty(), "new import must clear stale G-code output path");
  QVERIFY2(!editor.hasSliceResult(), "new import must invalidate EditorViewModel slice result");
  QVERIFY2(preview.gcodePreviewData().isEmpty(), "new import must clear stale packed preview payload");
  QCOMPARE(preview.moveCount(), 0);
  QCOMPARE(preview.layerCount(), 0);

  if (QFileInfo::exists(staleOutputPath))
    QFile::remove(staleOutputPath);
}

// Macro-free outcome carrier: QVERIFY/QTRY expand to bare `return;` and
// cannot live inside a QString-returning helper.
PreciseSeamSliceOutcome E2EWorkflowTests::sliceAndReadGcode(
    SliceService &slice, ProjectService &project,
    const char *job, QList<QString> *warnings, bool centerOnBed)
{
  PreciseSeamSliceOutcome out;
  QSignalSpy finishedSpy(&slice, &SliceService::sliceFinished);
  QSignalSpy failedSpy(&slice, &SliceService::sliceFailed);
  QSignalSpy warningSpy(&slice, &SliceService::sliceStepWarning);
  if (centerOnBed)
    ensureModelOnBed(project);
  slice.startSlice(QLatin1String(job));
  const qint64 deadline = QDateTime::currentMSecsSinceEpoch() + 120000;
  while (finishedSpy.count() == 0 && failedSpy.count() == 0
         && QDateTime::currentMSecsSinceEpoch() < deadline)
    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
  if (finishedSpy.count() == 0) {
    out.failReason = failedSpy.isEmpty()
        ? QStringLiteral("no sliceFinished within 120s")
        : failedSpy.last().at(0).toString();
    return out;
  }
  if (warnings)
    for (const auto &w : warningSpy)
      warnings->append(w.at(0).toString());
  const QString path = slice.outputPath();
  QFile f(path);
  if (!QFileInfo::exists(path) || !f.open(QIODevice::ReadOnly)) {
    out.failReason = QStringLiteral("gcode missing: %1").arg(path);
    return out;
  }
  out.gcode = QString::fromUtf8(f.readAll());
  out.ok = true;
  f.close();
  QFile::remove(path);
  return out;
}

// Total extrusion length inside ";TYPE:Sparse infill" blocks (the engine's
// erInternalInfill anchor, ExtrusionEntity.cpp:700). E is cumulative per
// extruder with G92 resets, so the length is the sum of positive E deltas
// within the feature blocks.
static double sparseInfillExtrusionLength(const QString &gcodeText)
{
  double total = 0.0;
  double lastE = 0.0;
  bool inSparseInfill = false;
  const QRegularExpression eRe(QLatin1String("\\bE(-?[0-9.]+)"));
  const QStringList lines = gcodeText.split(QLatin1Char('\n'));
  for (const QString &rawLine : lines) {
    const QString line = rawLine.trimmed();
    if (line.startsWith(QLatin1String(";TYPE:"))) {
      inSparseInfill = line.mid(6).trimmed() == QLatin1String("Sparse infill");
      continue;
    }
    if (line.startsWith(QLatin1String(";LAYER_CHANGE")))
      continue;
    if (line.startsWith(QLatin1String("G92 "))) {
      // Absolute E reset (spool switch / retraction anchored): re-anchor.
      const QRegularExpressionMatch em = eRe.match(line);
      if (em.hasMatch())
        lastE = em.captured(1).toDouble();
      continue;
    }
    if (!inSparseInfill)
      continue;
    if (!line.startsWith(QLatin1String("G1 ")))
      continue;
    const QRegularExpressionMatch em = eRe.match(line);
    if (!em.hasMatch())
      continue;
    const double e = em.captured(1).toDouble();
    if (e > lastE)
      total += e - lastE;
    lastE = e;
  }
  return total;
}

// Per-layer external-perimeter seam extraction: the seam is the first
// extruding G1 after each ";TYPE:External perimeter" block (the loop starts
// at the seam gap). Returns (layerZ, x, y) triples.
static QList<QVector3D> extractExternalPerimeterSeams(const QString &gcodeText)
{
  QList<QVector3D> seams; // (z, x, y)
  QString currentFeature;
  double currentZ = -1.0;
  bool inExternal = false;
  bool seamTaken = false;
  const QStringList lines = gcodeText.split(QLatin1Char('\n'));
  for (const QString &rawLine : lines) {
    const QString line = rawLine.trimmed();
    if (line.startsWith(QLatin1String(";TYPE:"))) {
      currentFeature = line.mid(6).trimmed();
      // Orca feature naming (GCode.cpp feature anchors): the external
      // perimeter loop is ";TYPE:Outer wall" (PreviewParserTests roles).
      if (currentFeature == QLatin1String("Outer wall")) {
        inExternal = true;
        seamTaken = false;
      } else {
        inExternal = false;
      }
      continue;
    }
    if (line.startsWith(QLatin1String(";LAYER_CHANGE"))) {
      inExternal = false;
      continue;
    }
    if (line.startsWith(QLatin1Char(';')) || line.isEmpty())
      continue;
    if (!line.startsWith(QLatin1String("G1 ")) && !line.startsWith(QLatin1String("G0 "))
        && !line.startsWith(QLatin1String("G92 ")) && !line.startsWith(QLatin1String("G2 "))
        && !line.startsWith(QLatin1String("G3 ")))
      continue;
    // Track the current Z from any Z-word motion (layer-change travels).
    const QRegularExpression zRe(QLatin1String("\\bZ(-?[0-9.]+)"));
    const QRegularExpressionMatch zm = zRe.match(line);
    if (zm.hasMatch())
      currentZ = zm.captured(1).toDouble();
    if (!inExternal || seamTaken)
      continue;
    // The seam: the first EXTRUDING move of the external perimeter loop.
    const QRegularExpression eRe(QLatin1String("\\bE([0-9.]+)"));
    const QRegularExpressionMatch em = eRe.match(line);
    if (!em.hasMatch())
      continue;
    const QRegularExpression xyRe(QLatin1String("\\bX(-?[0-9.]+).*\\bY(-?[0-9.]+)"));
    const QRegularExpressionMatch xym = xyRe.match(line);
    if (!xym.hasMatch())
      continue;
    seams.append(QVector3D(float(currentZ), float(xym.captured(1).toDouble()),
                           float(xym.captured(2).toDouble())));
    seamTaken = true;
  }
  return seams;
}

void E2EWorkflowTests::seamVisibilityBvhPreservesNearDegenerateHits()
{
  using Slic3r::Vec3d;
  using Slic3r::Vec3f;
  using Slic3r::SeamPlacerImpl::seam_visibility_first_hit;

  constexpr float p = 0x1p-12f;
  indexed_triangle_set mesh;
  mesh.vertices = {Vec3f(0, 0, 0), Vec3f(32, 0, 0), Vec3f(0, 1 + p, 1 + 2 * p)};
  mesh.indices.emplace_back(0, 1, 2);
  const Vec3d direction(0, 1, 1 + p);
  const Vec3d center = (mesh.vertices[1] + mesh.vertices[2]).cast<double>() / 4.0;
  const Vec3d origin = center - direction / 8.0;
  const auto nearParallel = seam_visibility_first_hit(mesh, origin, direction);
  QVERIFY2(nearParallel.has_value(), "Production BVH4 dropped the t=1/8, u=v=1/4 hit");
  QCOMPARE(*nearParallel, 0);
  const Vec3d outside = origin + Vec3d(24, 0, 0);
  QVERIFY(!seam_visibility_first_hit(mesh, outside, direction).has_value());

  // Exercise cancellation in the signed t numerator as well as in det.
  // The old fused float filter rejects this winding even though t is 1/8.
  constexpr float q = 0x1p-16f;
  mesh.vertices = {Vec3f(0, 0, 0), Vec3f(512, 0, 0), Vec3f(0, 16 * (1 + q), 16 * (1 + 2 * q))};
  const Vec3d reverse(0, -1, -1 - q);
  const Vec3d reverseOrigin = (mesh.vertices[1] + mesh.vertices[2]).cast<double>() / 4.0 - reverse / 8.0;
  const auto reverseHit = seam_visibility_first_hit(mesh, reverseOrigin, reverse);
  QVERIFY2(reverseHit.has_value(), "Production BVH4 dropped the hit with an uncertain signed t numerator");
  QCOMPARE(*reverseHit, 0);
}

void E2EWorkflowTests::classicWallsAndFillPreserveSteppedHoles()
{
  using namespace Slic3r;
  // A single object with 36 separate islands and concentric holes. The
  // narrower upper bore needs a sacrificial bridge at the change of size.
  TriangleMesh mesh;
  for (int i = 0; i < 36; ++i) {
    auto island = make_cube(16., 16., 2.);
    for (int level : {0, 1}) {
      const double w = level ? 4. : 10.;
      auto bore = make_cube(w, w, 1.);
      bore.translate(float(8. - w / 2.), float(8. - w / 2.), float(level));
      its_flip_triangles(bore.its);
      island.merge(bore);
    }
    island.translate(20.f * (i % 6), 20.f * (i / 6), 0.f);
    mesh.merge(island);
  }
  Model model;
  model.add_object("Stepped holes", "", std::move(mesh))->add_instance()->set_offset(Vec3d(30., 30., 0.));
  auto config = DynamicPrintConfig::full_print_config();
  config.set_key_value("wall_generator", new ConfigOptionEnum<PerimeterGeneratorType>(PerimeterGeneratorType::Classic));
  config.set_key_value("detect_thin_wall", new ConfigOptionBool(false));
  config.set_key_value("counterbore_hole_bridging", new ConfigOptionEnum<CounterboreHoleBridgingOption>(chbFilled));
  config.set_key_value("layer_height", new ConfigOptionFloat(0.2));
  config.set_key_value("initial_layer_print_height", new ConfigOptionFloat(0.2));
  config.set_key_value("wall_loops", new ConfigOptionInt(2));
  Print print;
  print.apply(model, config);
  print.process();
  QCOMPARE(print.objects().size(), size_t(1));
  const auto *object = print.get_object(0);
  QCOMPARE(object->layer_count(), size_t(10));
  for (int index : {0, 5, 9}) {
    const Layer *layer = object->get_layer(index);
    QCOMPARE(layer->lslices.size(), size_t(36));
    Polylines walls, fills;
    for (const auto *region : layer->regions()) {
      region->perimeters.collect_polylines(walls);
      region->fills.collect_polylines(fills);
    }
    for (const auto &island : layer->lslices) {
      QCOMPARE(island.holes.size(), size_t(1));
      const auto box = get_extents(island);
      const auto hasPath = [&](const Polylines &paths) {
        return std::any_of(paths.begin(), paths.end(), [&](const Polyline &path) {
          return !path.points.empty() && box.contains(path.points.front());
        });
      };
      QVERIFY(hasPath(walls));
      QVERIFY(hasPath(fills));
      // The bottom and top solid fill must leave the bore open.
      if (index != 5) {
        const auto hole = get_extents(island.holes.front()).inflated(-scale_(0.1));
        for (const auto &path : fills)
          for (const auto &point : path.points)
            QVERIFY(!hole.contains(point));
      }
    }
  }
}

void E2EWorkflowTests::crowdedTreeSupportIsIndependentOfWorkerCount()
{
  using namespace Slic3r;
  // A bed-seated pedestal and 110 disconnected overhangs starting on the
  // same layer. The gap from the pedestal prevents cantilever contacts.
  // Three more islands start on another layer to exercise the contact fit.
  TriangleMesh mesh = make_cube(8., 8., 8.);
  for (int y = 0; y < 10; ++y) {
    for (int x = 0; x < 11; ++x) {
      TriangleMesh island = make_cube(2.6, 2.6, 1.2);
      island.translate(14.f + 12.f * x, 12.f * y, 4.f);
      mesh.merge(island);
    }
  }
  for (int x = 0; x < 3; ++x) {
    TriangleMesh island = make_cube(2.6, 2.6, 1.2);
    island.translate(14.f + 12.f * x, 124.f, 6.f);
    mesh.merge(island);
  }
  Model model;
  auto *instance = model.add_object("Crowded tree support", "", std::move(mesh))->add_instance();
  instance->set_offset(Vec3d(30., 30., 0.));

  auto config = DynamicPrintConfig::full_print_config();
  config.set_key_value("enable_support", new ConfigOptionBool(true));
  config.set_key_value("support_type", new ConfigOptionEnum<SupportType>(stTreeAuto));
  config.set_key_value("support_style", new ConfigOptionEnum<SupportMaterialStyle>(smsTreeSlim));
  config.set_key_value("support_critical_regions_only", new ConfigOptionBool(true));
  config.set_key_value("support_remove_small_overhang", new ConfigOptionBool(true));
  config.set_key_value("independent_support_layer_height", new ConfigOptionBool(false));
  config.set_key_value("layer_height", new ConfigOptionFloat(0.2));
  config.set_key_value("initial_layer_print_height", new ConfigOptionFloat(0.2));
  config.set_key_value("max_bridge_length", new ConfigOptionFloat(0.));
  config.set_key_value("raft_layers", new ConfigOptionInt(0));

  std::vector<int64_t> reference;
  for (size_t concurrency : {size_t(1), size_t(4)}) {
    tbb::global_control limit(tbb::global_control::max_allowed_parallelism, concurrency);
    Print print;
    print.apply(model, config);
    QCOMPARE(print.objects().size(), size_t(1));
    print.process();

    std::vector<int64_t> geometry;
    size_t pathsBelowCrowdedLayer = 0;
    const auto *object = print.get_object(0);
    QVERIFY(object->layer_count() > 20);
    const Layer *crowded = object->get_layer(20);
    QCOMPARE(crowded->lslices.size(), size_t(111));
    QCOMPARE(crowded->sharp_tails.size(), size_t(110));
    QCOMPARE(crowded->loverhangs.size(), size_t(110));
    for (const SupportLayer *layer : print.get_object(0)->support_layers()) {
      Polylines paths;
      layer->support_fills.collect_polylines(paths);
      if (paths.empty())
        continue;
      geometry.push_back(scale_(layer->print_z));
      geometry.push_back(static_cast<int64_t>(paths.size()));
      for (const Polyline &path : paths) {
        QVERIFY(path.points.size() >= 2);
        if (layer->print_z > 3.0 && layer->print_z < 4.0)
          ++pathsBelowCrowdedLayer;
        geometry.push_back(static_cast<int64_t>(path.points.size()));
        for (const Point &point : path.points) {
          geometry.push_back(point.x());
          geometry.push_back(point.y());
        }
      }
    }

    // A few contacts from the three higher islands cannot satisfy this
    // floor. The crowded layer must retain its critical support paths.
    QVERIFY2(pathsBelowCrowdedLayer > 100,
             "Expected extruded tree paths near the 110 critical overhangs");
    if (concurrency == 1)
      reference = std::move(geometry);
    else
      QVERIFY2(geometry == reference, "Tree support layer heights and extrusion paths changed with TBB concurrency");
  }
}

void E2EWorkflowTests::equalGridAnchorsKeepCompatibleOrder()
{
  using namespace Slic3r;
  // Symmetric grid. Taking equal arcs in input order reversed this whole
  // traversal, changing both the incoming travel and the next wipe.
  constexpr int mm = 1000000;
  constexpr int width = 38 * mm;
  const ExPolygon boundary(Points{{0, 0}, {width, 0}, {width, width}, {0, width}});
  Polylines input, result;
  for (int offset = mm - width; offset < width; offset += 5 * mm) {
    const int l = std::max(-offset, 0), r = std::min(width - offset, width);
    input.emplace_back(Point(l, l + offset), Point(r, r + offset));
    input.emplace_back(Point(l, width - l - offset), Point(r, width - r - offset));
  }
  FillParams params;
  params.anchor_length = 1.8f;
  params.anchor_length_max = 20.f;
  Fill::connect_infill(std::move(input), boundary, result, 0.45, params);
  QCOMPARE(result.size(), size_t(1));
  const auto &points = result.front().points;
  QCOMPARE(points.size(), size_t(62));
  QCOMPARE(points.front().x(), 200000);
  QCOMPARE(points.front().y(), width);
  QCOMPARE(points.back().x(), 200000);
  QCOMPARE(points.back().y(), 0);
}

void E2EWorkflowTests::nozzleAssignmentReplaysLargeFlushSearch()
{
  const auto fixture = QStringLiteral(QT_TESTCASE_SOURCEDIR)
      + QStringLiteral("/third_party/OrcaSlicer/tests/filament_group/golden/config_c/stress_66.json");
  QVERIFY(QFileInfo::exists(fixture));
  const auto data = Slic3r::FGTest::load_test_case(fixture.toStdString());
  const auto &context = data.context;
  // Six nozzles and 16 used filaments exceed the enumeration threshold even
  // after deduplication. Exercise the real clustering, AMS and cost functions.
  QCOMPARE(context.nozzle_info.nozzle_list.size(), size_t(6));
  QCOMPARE(Slic3r::collect_sorted_used_filaments(context.model_info.layer_filaments).size(), size_t(16));
  Slic3r::ClusteringBudget budget;
  budget.timeout_ms = 0;
  auto solve = [&](size_t workers) {
    tbb::global_control limit(tbb::global_control::max_allowed_parallelism, workers);
    return Slic3r::FGTest::run_and_evaluate(context, budget);
  };
  const auto a = solve(1);
  const auto b = solve(4);
  QVERIFY(a.constraints_ok && b.constraints_ok);
  QCOMPARE(a.filament_map.size(), size_t(16));
  QVERIFY(a.filament_map == b.filament_map);
  QCOMPARE(a.flush_cost, b.flush_cost);
  QVERIFY(data.base_result.has_value());
  QVERIFY(a.flush_cost <= data.base_result->flush_cost);
  QCOMPARE(a.filament_map, std::vector<int>({2, 1, 3, 2, 0, 0, 0, 5, 5, 3, 1, 4, 2, 0, 0, 5}));
}

void E2EWorkflowTests::seamVisibilityFaceOrder()
{
  // Each disconnected face has a collapsible edge. A single removal
  // exposes the first choice and the complete order of surviving faces
  // that area-weighted seam sampling consumes. X identifies the face.
  indexed_triangle_set mesh;
  for (int i = 0; i < 12; ++i) {
    mesh.vertices.emplace_back(float(i), 0.f, 0.f);
    mesh.vertices.emplace_back(float(i), 0.125f, 0.f);
    mesh.vertices.emplace_back(float(i), 0.f, 1.f);
    mesh.indices.emplace_back(3 * i, 3 * i + 1, 3 * i + 2);
  }
  auto repeat = mesh;
  Slic3r::its_short_edge_collpase(mesh, 11);
  Slic3r::its_short_edge_collpase(repeat, 11);
  QCOMPARE(mesh.indices.size(), size_t(11));
  QVERIFY(mesh.indices == repeat.indices);
  QVERIFY(mesh.vertices == repeat.vertices);
  QList<int> order;
  for (const auto &face : mesh.indices)
    order.append(int(mesh.vertices.at(size_t(face[0])).x()));
  const auto samples = Slic3r::sample_its_uniform_parallel(16, mesh);
  QCOMPARE(samples.triangle_indices, std::vector<size_t>({10, 7, 1, 6, 7, 8, 0, 0, 3, 1, 8, 10, 6, 2, 1, 1}));
  // Win64 2.5.3 uses a forward multiply-high shuffle. Seed 27644437 discards face 7.
  QCOMPARE(order, QList<int>({2, 3, 6, 9, 8, 10, 0, 5, 1, 11, 4}));
}

void E2EWorkflowTests::seamVisibilityIgnoresSinglePartOrigin()
{
  // Same sphere and world transform. An OWzx 3MF retains the component
  // origin, whereas the upstream importer folds it into the instance.
  const auto sphere = Slic3r::make_sphere(50., 0.0393);
  QVERIFY(sphere.its.indices.size() > 16000);
  QList<QVector3D> reference;
  for (bool retained : {false, true}) {
    ProjectService project;
    SliceService slice(&project);
    QSignalSpy loaded(&project, &ProjectService::loadFinished);
    QVERIFY(project.loadFile(kStlPath));
    QTRY_VERIFY_WITH_TIMEOUT(!loaded.isEmpty(), 10000);
    auto *object = project.rawModel()->objects.at(0);
    QCOMPARE(object->volumes.size(), size_t(1));
    const Slic3r::Vec3d origin(retained ? 110. : 0., retained ? 110. : 0., retained ? 50. : 0.);
    auto *volume = object->volumes.front();
    volume->set_mesh(sphere);
    volume->set_transformation(Slic3r::Transform3d::Identity());
    volume->set_offset(origin);
    auto *instance = object->instances.at(0);
    instance->set_transformation(Slic3r::Geometry::Transformation());
    instance->set_offset(Slic3r::Vec3d(110., 110., 50.) - origin);
    object->invalidate_bounding_box();
    const Slic3r::Transform3d pose = instance->get_matrix() * volume->get_matrix();
    slice.setBedShape({{0, 0}, {220, 0}, {220, 220}, {0, 220}});
    slice.setMergedPresetConfig({{"printable_height", 250.0}, {"nozzle_diameter", QVariantList{0.4}},
                                 {"seam_position", "aligned"}, {"layer_height", 0.2}});
    const auto out = sliceAndReadGcode(slice, project, "seam_origin", nullptr, false);
    QVERIFY2(out.ok, qPrintable(out.failReason));
    QVERIFY(volume->get_offset().isApprox(origin));
    QVERIFY((instance->get_matrix() * volume->get_matrix()).isApprox(pose));
    const auto seams = extractExternalPerimeterSeams(out.gcode);
    QVERIFY(seams.size() >= 450);
    if (!retained)
      reference = seams;
    else
      QCOMPARE(seams, reference);
  }
}

void E2EWorkflowTests::test_precise_seam_modifier_shifts_seam()
{
  // Config: tiny bed-independent minimal preset + deterministic BACK seam so
  // the baseline seam sits at the rear face every layer (a self-validating
  // parser oracle), and the strong modifier must pull it into its footprint.
  const auto configure = [](SliceService &slice) {
    slice.setBedShape({QPointF(0, 0), QPointF(220, 0), QPointF(220, 220),
                       QPointF(0, 220)});
    QHash<QString, QVariant> cfg;
    cfg.insert(QStringLiteral("printable_height"), 250.0);
    cfg.insert(QStringLiteral("nozzle_diameter"), QVariantList{0.4});
    cfg.insert(QStringLiteral("seam_position"), QStringLiteral("back"));
    slice.setMergedPresetConfig(cfg);
  };
  // ── Baseline: plain 20mm cube, seam at the rear face on every layer. ──
  ProjectService baseline;
  SliceService sliceBaseline(&baseline);
  // startSlice gates on a stamped source file (memory note: real-slice tests
  // load a file first); the loaded object is removed and the deterministic
  // cube takes its place on the plate.
  QVERIFY(baseline.loadFile(kStlPath));
  QSignalSpy baselineLoadSpy(&baseline, &ProjectService::loadFinished);
  QTRY_VERIFY_WITH_TIMEOUT(baselineLoadSpy.count() > 0, 10000);
  QVERIFY(baseline.deleteObject(0));
  QVERIFY(baseline.addPrimitiveToPlate(0, {20.0, 20.0, 20.0}) >= 0);
  configure(sliceBaseline);
  PreciseSeamSliceOutcome baselineOut =
      sliceAndReadGcode(sliceBaseline, baseline, "ps_baseline", nullptr);
  QVERIFY2(baselineOut.ok,
           qPrintable(QStringLiteral("baseline slice failed: %1").arg(baselineOut.failReason)));
  const QString baselineGcode = baselineOut.gcode;
  const QList<QVector3D> baselineSeams = extractExternalPerimeterSeams(baselineGcode);
  QVERIFY2(baselineSeams.size() >= 20,
           qPrintable(QStringLiteral("baseline must expose per-layer seams, got %1 "
                                     "(%2 TYPE lines)")
                          .arg(baselineSeams.size())
                          .arg(baselineGcode.count(QLatin1String(";TYPE:")))));
  // Rear oracle (object-relative): with seam_position=back every seam must
  // sit ON the actual rear face of the cube, wherever ensureModelOnBed
  // parked it -- deterministic parsing proof.
  const Slic3r::BoundingBoxf3 cubeBb =
      baseline.rawModel()->objects.front()->instance_bounding_box(0);
  QVERIFY(cubeBb.defined);
  const double rearY = cubeBb.max.y();
  for (const QVector3D &s : baselineSeams)
    QVERIFY2(s.z() >= rearY - 0.6,
             qPrintable(QStringLiteral("baseline seam y=%1 not at the rear face %2")
                            .arg(double(s.z())).arg(rearY)));

  // ── Modifier run: same cube + a PRECISE_SEAM_CENTER slab pinned to the
  // (+X,-Y) corner region (slic3r center (118,101,5), 30x4x10). ──
  ProjectService modified;
  SliceService sliceModified(&modified);
  QVERIFY(modified.loadFile(kStlPath));
  QSignalSpy modifiedLoadSpy(&modified, &ProjectService::loadFinished);
  QTRY_VERIFY_WITH_TIMEOUT(modifiedLoadSpy.count() > 0, 10000);
  QVERIFY(modified.deleteObject(0));
  QVERIFY(modified.addPrimitiveToPlate(0, {20.0, 20.0, 20.0}) >= 0);
  QVERIFY2(modified.addPrimitive(0, 0, int(ProjectVolumeType::PreciseSeamCenter),
                                 {30.0, 4.0, 10.0}),
           qPrintable(modified.lastError()));
  QCOMPARE(modified.objectVolumeType(0, 1), int(ProjectVolumeType::PreciseSeamCenter));
  // The natural addPrimitive placement parks the volume past the +X face;
  // shift it by the slic3r delta (-17,-1,0) through the GL channel
  // (deltaGL = (dx, dz, -dy)).
  const QVector3D glPos = modified.volumePosition(0, 1);
  QVERIFY(modified.setVolumePosition(0, 1, glPos.x() - 17.0f, glPos.y(),
                                     glPos.z() + 1.0f));
  configure(sliceModified);
  PreciseSeamSliceOutcome modifiedOut =
      sliceAndReadGcode(sliceModified, modified, "ps_modified", nullptr);
  QVERIFY2(modifiedOut.ok,
           qPrintable(QStringLiteral("modifier slice failed: %1").arg(modifiedOut.failReason)));
  const QString modifiedGcode = modifiedOut.gcode;
  const QList<QVector3D> modifiedSeams = extractExternalPerimeterSeams(modifiedGcode);
  QVERIFY(modifiedSeams.size() >= 20);
  // In-span layers (z inside the modifier's 0..10mm span): the seam must sit
  // inside the modifier footprint (within 5mm of its center). The modifier
  // rides the (+X,-Y) corner: slic3r center = bbox center + (+8, -9).
  const Slic3r::BoundingBoxf3 modifiedCubeBb =
      modified.rawModel()->objects.front()->instance_bounding_box(0);
  QVERIFY(modifiedCubeBb.defined);
  const float pinX = float(modifiedCubeBb.center().x() + 8.0);
  const float pinY = float(modifiedCubeBb.center().y() - 9.0);
  int inSpan = 0;
  for (const QVector3D &s : modifiedSeams) {
    if (s.x() < 0.0f || s.x() >= 9.5f)
      continue;
    ++inSpan;
    const float dx = s.y() - pinX; // slic3r x
    const float dy = s.z() - pinY; // slic3r y
    QVERIFY2(QVector2D(dx, dy).length() < 5.0f,
             qPrintable(QStringLiteral("in-span layer z=%1 seam (%2,%3) not in the modifier footprint")
                            .arg(s.x(), 0, 'f', 2).arg(s.y(), 0, 'f', 2).arg(s.z(), 0, 'f', 2)));
  }
  QVERIFY2(inSpan >= 20,
           qPrintable(QStringLiteral("too few in-span layers sampled: %1 (of %2 layers)")
                          .arg(inSpan).arg(modifiedSeams.size())));

  // ── Warning run: a PRECISE_SEAM_ENFORCED box fully INSIDE the cube never
  // reaches a perimeter centerline -> the upstream non-critical "Precise
  // Seam ... had no effect" warning surfaces through the slice warning
  // channel (GCode.cpp:4580 -> PrintBase active warning -> status callback).
  ProjectService warned;
  SliceService sliceWarned(&warned);
  QVERIFY(warned.loadFile(kStlPath));
  QSignalSpy warnedLoadSpy(&warned, &ProjectService::loadFinished);
  QTRY_VERIFY_WITH_TIMEOUT(warnedLoadSpy.count() > 0, 10000);
  QVERIFY(warned.deleteObject(0));
  QVERIFY(warned.addPrimitiveToPlate(0, {20.0, 20.0, 20.0}) >= 0);
  QVERIFY2(warned.addPrimitive(0, 0, int(ProjectVolumeType::PreciseSeamEnforced),
                               {4.0, 4.0, 4.0}),
           qPrintable(warned.lastError()));
  // Natural placement parks the 4mm box at the +X/-Y wall corner
  // (slic3r center (122,102,2)); bury it mid-cube instead -- slic3r center
  // (110,110,10), 8mm from every wall, evaluated per perimeter but never
  // reaching one.
  const QVector3D glBury = warned.volumePosition(0, 1);
  const QVector3D delta(-12.0f, 8.0f, 8.0f); // slic3r (122,102,2) -> (110,110,10)
  QVERIFY(warned.setVolumePosition(0, 1, glBury.x() + delta.x(),
                                   glBury.y() + delta.z(), glBury.z() - delta.y()));
  configure(sliceWarned);
  QList<QString> warnings;
  PreciseSeamSliceOutcome warnedOut =
      sliceAndReadGcode(sliceWarned, warned, "ps_warning", &warnings);
  QVERIFY2(warnedOut.ok,
           qPrintable(QStringLiteral("warning-run slice failed: %1").arg(warnedOut.failReason)));
  bool preciseSeamWarning = false;
  for (const QString &w : warnings)
    if (w.contains(QLatin1String("Precise Seam")))
      preciseSeamWarning = true;
  QVERIFY2(preciseSeamWarning,
           qPrintable(QStringLiteral("expected the upstream Precise Seam warning, got %1 "
                                     "warnings").arg(warnings.size())));
}

// v2.5.3 adaptive density infill (B1): the real v2.5.3 engine grades the
// gyroid infill from the 30% surface density towards the 5% interior density
// when adaptive_infill_mode = distance_warp, so the Sparse-infill extrusion
// length measurably drops versus the same cube sliced with
// adaptive_infill_mode = disabled (constant 30% gyroid). This is the
// Orca-anchored behavioral lock: the keys must reach the engine and change
// the toolpath, not just round-trip through the config surface.
void E2EWorkflowTests::test_adaptive_infill_slice_changes_sparse_infill_extrusion()
{
  const auto configure = [](SliceService &slice, bool adaptive) {
    slice.setBedShape({QPointF(0, 0), QPointF(220, 0), QPointF(220, 220),
                       QPointF(0, 220)});
    QHash<QString, QVariant> cfg;
    cfg.insert(QStringLiteral("printable_height"), 250.0);
    cfg.insert(QStringLiteral("nozzle_diameter"), QVariantList{0.4});
    // v2.5.3 adaptive infill trio (PrintConfig.cpp:3741-3806): Gyroid at a
    // mid density so the grading has room between surface and interior.
    cfg.insert(QStringLiteral("sparse_infill_pattern"), QStringLiteral("gyroid"));
    cfg.insert(QStringLiteral("sparse_infill_density"), QStringLiteral("30%"));
    cfg.insert(QStringLiteral("adaptive_infill_mode"),
               adaptive ? QStringLiteral("distance_warp") : QStringLiteral("disabled"));
    cfg.insert(QStringLiteral("adaptive_infill_interior_density"), QStringLiteral("5%"));
    cfg.insert(QStringLiteral("adaptive_infill_gradient"), QStringLiteral("linear"));
    slice.setMergedPresetConfig(cfg);
  };
  // Both runs share the deterministic 30mm cube protocol of the precise-seam
  // E2E: startSlice gates on a stamped source file, so the fixture is loaded,
  // removed, and replaced by a primitive cube on the plate. (Inline runs —
  // QVERIFY macros cannot live in a QString-returning helper.)
  const auto prepareCubeProject = [this](ProjectService &project) {
    QVERIFY(project.loadFile(kStlPath));
    QSignalSpy loadSpy(&project, &ProjectService::loadFinished);
    QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
    QVERIFY(project.deleteObject(0));
    QVERIFY(project.addPrimitiveToPlate(0, {30.0, 30.0, 20.0}) >= 0);
  };

  // ── Baseline: constant 30% gyroid (adaptive disabled). ──
  QString baselineGcode;
  {
    ProjectService baseline;
    SliceService sliceBaseline(&baseline);
    prepareCubeProject(baseline);
    configure(sliceBaseline, false);
    PreciseSeamSliceOutcome baselineOut =
        sliceAndReadGcode(sliceBaseline, baseline, "b1_baseline", nullptr);
    QVERIFY2(baselineOut.ok,
             qPrintable(QStringLiteral("baseline (adaptive disabled) slice failed: %1")
                            .arg(baselineOut.failReason)));
    baselineGcode = baselineOut.gcode;
  }

  // ── Adaptive run: distance_warp grading the interior to 5%. ──
  QString adaptiveGcode;
  {
    ProjectService adaptive;
    SliceService sliceAdaptive(&adaptive);
    prepareCubeProject(adaptive);
    configure(sliceAdaptive, true);
    PreciseSeamSliceOutcome adaptiveOut =
        sliceAndReadGcode(sliceAdaptive, adaptive, "b1_adaptive", nullptr);
    QVERIFY2(adaptiveOut.ok,
             qPrintable(QStringLiteral("adaptive (distance_warp) slice failed: %1")
                            .arg(adaptiveOut.failReason)));
    adaptiveGcode = adaptiveOut.gcode;
  }

  // Both runs carry real gyroid sparse infill, and the adaptive interior
  // grading measurably reshapes the Sparse-infill toolpath. The task
  // contract is "measurably different": distance_warp keeps the 30% surface
  // density but stretches/shears the gyroid cells along the distance field
  // (Fill/AdaptiveInfillField) on this box geometry, so the graded pattern
  // rides a different line length than the constant-density baseline — the
  // direction is geometry-dependent and must not be over-specified here.
  const double baselineInfill = sparseInfillExtrusionLength(baselineGcode);
  const double adaptiveInfill = sparseInfillExtrusionLength(adaptiveGcode);
  qInfo("[B1] sparse-infill extrusion length: baseline(disabled)=%.2fmm adaptive(distance_warp)=%.2fmm",
        baselineInfill, adaptiveInfill);
  QVERIFY2(baselineInfill > 10.0,
           qPrintable(QStringLiteral("baseline sparse infill length %1 must be substantial "
                                     "(gyroid 30% of a 30mm cube)")
                          .arg(baselineInfill, 0, 'f', 2)));
  QVERIFY2(adaptiveInfill > 0.0,
           qPrintable(QStringLiteral("adaptive run lost its sparse infill entirely (%1)")
                          .arg(adaptiveInfill, 0, 'f', 2)));
  const double relativeDelta = std::abs(adaptiveInfill - baselineInfill)
      / std::max(baselineInfill, 1.0);
  QVERIFY2(relativeDelta > 0.10,
           qPrintable(QStringLiteral("adaptive grading must measurably change the sparse "
                                     "infill toolpath: adaptive %1 vs baseline %2 "
                                     "(relative delta %3)")
                          .arg(adaptiveInfill, 0, 'f', 2)
                          .arg(baselineInfill, 0, 'f', 2)
                          .arg(relativeDelta, 0, 'f', 3)));
}

// v2.5.3 collision volumes (B2): a configured bed_exclude_volumes prism
// reaches the real v2.5.3 engine, whose Print::validate (Print.cpp:960)
// rejects a model intersecting the volume with the
// "%1% intersects a collision volume for extruder %2%." StringObjectException
// — SliceService surfaces it on the sliceFailed channel (the errors leg of
// the upstream diagnostics; the GCode.cpp:3084 path-conflict WARNING covers
// motions that slip past validation, e.g. travels over empty bed). The
// identical slice without volumes slices cleanly.
void E2EWorkflowTests::test_collision_volume_slice_surfaces_engine_warning()
{
  // Inline runs (QVERIFY macros cannot live in a unique_ptr-returning
  // helper): both runs share the 20mm cube protocol — load the fixture to
  // stamp the source file, replace it with a primitive cube parked at the
  // bed center by sliceAndReadGcode's ensureModelOnBed.
  const auto prepareCubeProject = [this](ProjectService &project) {
    QVERIFY(project.loadFile(kStlPath));
    QSignalSpy loadSpy(&project, &ProjectService::loadFinished);
    QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
    QVERIFY(project.deleteObject(0));
    QVERIFY(project.addPrimitiveToPlate(0, {20.0, 20.0, 20.0}) >= 0);
  };
  const auto configure = [](SliceService &slice, const char *volumes) {
    slice.setBedShape({QPointF(0, 0), QPointF(220, 0), QPointF(220, 220),
                       QPointF(0, 220)});
    QHash<QString, QVariant> cfg;
    cfg.insert(QStringLiteral("printable_height"), 250.0);
    cfg.insert(QStringLiteral("nozzle_diameter"), QVariantList{0.4});
    if (volumes)
    {
      // Z-limited prism format "ZMIN..ZMAX;XxY,..." (PrintConfig.cpp:14013-
      // 14043). The 40x40 footprint covers the ensureModelOnBed parking spot
      // (bed center 110,110, cube 100..120) over its full 20mm height.
      cfg.insert(QStringLiteral("bed_exclude_volumes"), QString::fromLatin1(volumes));
      cfg.insert(QStringLiteral("bed_exclude_volume_mode"), QStringLiteral("shared"));
    }
    slice.setMergedPresetConfig(cfg);
  };

  // ── Baseline: no collision volumes — no collision warning. ──
  {
    ProjectService project;
    SliceService slice(&project);
    prepareCubeProject(project);
    configure(slice, nullptr);
    QList<QString> warnings;
    PreciseSeamSliceOutcome out = sliceAndReadGcode(slice, project, "b2_baseline", &warnings);
    QVERIFY2(out.ok,
             qPrintable(QStringLiteral("baseline slice failed: %1").arg(out.failReason)));
    for (const QString &w : warnings)
      QVERIFY2(!w.contains(QLatin1String("collision volume"), Qt::CaseInsensitive),
               qPrintable(QStringLiteral("baseline must not carry a collision warning, got: %1")
                              .arg(w)));
  }

  // ── Volume run: the prism covers the cube — Print::validate rejects the
  // intersecting object and the collision-volume error reaches the
  // SliceService failure surface verbatim. ──
  {
    ProjectService project;
    SliceService slice(&project);
    prepareCubeProject(project);
    configure(slice, "0..20;90x90,130x90,130x130,90x130");
    QList<QString> warnings;
    PreciseSeamSliceOutcome out = sliceAndReadGcode(slice, project, "b2_volume", &warnings);
    QVERIFY2(!out.ok,
             "an object inside a collision volume must fail Print::validate, "
             "not slice silently");
    QVERIFY2(out.failReason.contains(QLatin1String("collision volume")),
             qPrintable(QStringLiteral("expected the upstream collision-volume validation "
                                       "error, got: %1").arg(out.failReason)));
  }
}

void E2EWorkflowTests::test_previous_gcode_reuse_marks_reused_result_and_refreshes_preview()
{
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  EditorViewModel editor(&project, &slice);

  QSignalSpy loadSpy(&project, &ProjectService::loadFinished);
  QVERIFY(loadSpy.isValid());
  QVERIFY2(editor.loadFile(kStlPath), "importing a model through EditorViewModel should start");
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
  QVERIFY2(loadSpy.takeFirst().at(0).toBool(), "model import should complete successfully");

  QSignalSpy finishedSpy(&slice, &SliceService::sliceFinished);
  QSignalSpy failedSpy(&slice, &SliceService::sliceFailed);
  QVERIFY(finishedSpy.isValid());
  QVERIFY(failedSpy.isValid());

  applyMinimalPrinterConfig(slice, project);
  ensureModelOnBed(project);
  slice.startSlice(QStringLiteral("reuse_seed_test"));
  QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() > 0 || failedSpy.count() > 0, 120000);
  E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("reuse seed slice"), finishedSpy, failedSpy);

  const int plateIndex = editor.currentPlateIndex();
  QTemporaryDir saved;
  QVERIFY(saved.isValid());
  const QString generatedOutput = saved.filePath(QStringLiteral("previous.gcode"));
  QVERIFY(QFile::copy(slice.outputPath(), generatedOutput));
  QVERIFY(QFileInfo::exists(generatedOutput));

  slice.clearResults();
  QVERIFY2(slice.outputPath().isEmpty(), "clearResults should remove the active generated output path");
  QVERIFY2(!editor.hasSliceResult(), "clearing results should remove editor result validity");

  QSignalSpy reusedFinishedSpy(&slice, &SliceService::sliceFinished);
  QSignalSpy reusedFailedSpy(&slice, &SliceService::sliceFailed);
  QVERIFY(reusedFinishedSpy.isValid());
  QVERIFY(reusedFailedSpy.isValid());

  QVERIFY2(slice.loadGCodeFromPrevious(generatedOutput),
           "valid previous G-code should start the reuse path");
  QTRY_VERIFY_WITH_TIMEOUT(reusedFinishedSpy.count() > 0 || reusedFailedSpy.count() > 0, 60000);
  // Q12: the seed G-code was verified to exist above, so a reuse failure is a
  // pipeline failure (parser/readback), not an environment property -- FAIL.
  E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("previous-G-code reuse"),
                              reusedFinishedSpy, reusedFailedSpy);

  QCOMPARE(slice.outputPath(), generatedOutput);
  QCOMPARE(slice.plateOutputPath(plateIndex), generatedOutput);
  QCOMPARE(slice.plateResultSource(plateIndex), int(SliceService::ResultSource::PreviousGCode));
  QVERIFY2(editor.hasSliceResult(), "reused G-code should become the current plate's valid result");
  QVERIFY2(editor.canPreview(), "Preview should be available for a valid reused G-code result");
  QVERIFY2(editor.canExportGCode(), "Export should be available for a valid reused G-code result");

  QTRY_VERIFY_WITH_TIMEOUT(preview.gcodePreviewData().startsWith("GCV1"), 5000);
  QVERIFY2(preview.moveCount() > 0, "Preview should parse moves from reused G-code");
  QVERIFY2(preview.layerCount() > 0, "Preview should parse layers from reused G-code");

  slice.clearResults();
  QVERIFY(QFileInfo::exists(generatedOutput));
}

void E2EWorkflowTests::test_preview_rebuilds_on_active_result_switch_without_slice_finished()
{
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  EditorViewModel editor(&project, &slice);

  QSignalSpy loadSpy(&project, &ProjectService::loadFinished);
  QVERIFY(loadSpy.isValid());
  QVERIFY2(editor.loadFile(kStlPath), "importing a model through EditorViewModel should start");
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
  QVERIFY2(loadSpy.takeFirst().at(0).toBool(), "model import should complete successfully");
  QVERIFY2(editor.clonePlate(0), "clonePlate should create a second plate for active-result switching");
  QCOMPARE(project.plateCount(), 2);

  QSignalSpy finishedSpy(&slice, &SliceService::sliceFinished);
  QSignalSpy failedSpy(&slice, &SliceService::sliceFailed);
  QVERIFY(finishedSpy.isValid());
  QVERIFY(failedSpy.isValid());

  applyMinimalPrinterConfig(slice, project);
  ensureModelOnBed(project);
  slice.startSlice(QStringLiteral("preview_result_switch_seed"));
  QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() > 0 || failedSpy.count() > 0, 120000);
  E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("active-result-switch seed slice"),
                              finishedSpy, failedSpy);

  const QString generatedOutput = slice.outputPath();
  QVERIFY2(QFileInfo::exists(generatedOutput),
           qPrintable(QStringLiteral("seed G-code should exist: %1").arg(generatedOutput)));

  QTemporaryDir tempDir(QDir::tempPath() + QStringLiteral("/owzx_preview_switch_XXXXXX"));
  QVERIFY2(tempDir.isValid(), "temporary directory should be available for per-plate G-code copies");
  const QString plate0Path = tempDir.filePath(QStringLiteral("plate0.gcode"));
  const QString plate1Path = tempDir.filePath(QStringLiteral("plate1.gcode"));
  QVERIFY2(QFile::copy(generatedOutput, plate0Path), "seed G-code should copy to plate 0 path");
  QVERIFY2(QFile::copy(generatedOutput, plate1Path), "seed G-code should copy to plate 1 path");

  slice.clearResults();

  QVERIFY(project.setCurrentPlateIndex(0));
  QSignalSpy reuse0Finished(&slice, &SliceService::sliceFinished);
  QSignalSpy reuse0Failed(&slice, &SliceService::sliceFailed);
  QVERIFY2(slice.loadGCodeFromPrevious(plate0Path), "plate 0 should accept previous G-code");
  QTRY_VERIFY_WITH_TIMEOUT(reuse0Finished.count() > 0 || reuse0Failed.count() > 0, 60000);
  // Q12: plate 0's copy was verified written above; a reuse failure is a
  // pipeline failure, not an environment property -- FAIL.
  E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("plate 0 previous-G-code reuse"),
                              reuse0Finished, reuse0Failed);

  QVERIFY(project.setCurrentPlateIndex(1));
  QSignalSpy reuse1Finished(&slice, &SliceService::sliceFinished);
  QSignalSpy reuse1Failed(&slice, &SliceService::sliceFailed);
  QVERIFY2(slice.loadGCodeFromPrevious(plate1Path), "plate 1 should accept previous G-code");
  QTRY_VERIFY_WITH_TIMEOUT(reuse1Finished.count() > 0 || reuse1Failed.count() > 0, 60000);
  E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("plate 1 previous-G-code reuse"),
                              reuse1Finished, reuse1Failed);

  QVERIFY2(preview.moveCount() > 2, "seed preview should contain the generated G-code moves before switching");

  QFile compactPlate0(plate0Path);
  QVERIFY2(compactPlate0.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text),
           "plate 0 path should be writable after reuse metadata is stored");
  const QByteArray compactFixture = R"gcode(
M82
G1 X0 Y0 Z0.20 F1200
;TYPE:WALL-OUTER
G1 X1 Y0 E0.10 F1200
)gcode";
  QCOMPARE(compactPlate0.write(compactFixture), qint64(compactFixture.size()));
  compactPlate0.close();

  QVERIFY(editor.setCurrentPlateIndex(0));
  QCOMPARE(slice.outputPath(), plate0Path);
  QTRY_COMPARE(preview.moveCount(), 2);
  QVERIFY(preview.externalGcodeReadOnly());
  QVERIFY(!editor.canExportGCode());
  QVERIFY(!editor.canExportPlateGCode(0));
  const auto unverified = tempDir.filePath("unverified.gcode");
  QVERIFY(!slice.exportNewPlateGCodeToPath(0, unverified));
  QVERIFY(!QFileInfo::exists(unverified));
  // The compact fixture has 1 travel + 1 extrusion move. showTravelMoves
  // defaults to false (only the extrusion segment is packed), so enable travel
  // visibility before asserting the GCV1 payload carries both moves.
  preview.setShowTravelMoves(true);
  QCOMPARE(gcv1SegmentCount(preview.gcodePreviewData()), 2);

  QVERIFY(editor.setCurrentPlateIndex(1));
  QTRY_VERIFY(preview.moveCount() > 2);
  QVERIFY(!preview.externalGcodeReadOnly());
  QCOMPARE(slice.outputPath(), plate1Path);

  if (QFileInfo::exists(generatedOutput))
    QFile::remove(generatedOutput);
  QFile::remove(plate0Path);
  QFile::remove(plate1Path);
}

void E2EWorkflowTests::test_cancelled_slice_clears_active_result_and_blocks_preview_export()
{
  ProjectService project;
  SliceService slice(&project);
  EditorViewModel editor(&project, &slice);

  QSignalSpy loadSpy(&project, &ProjectService::loadFinished);
  QVERIFY(loadSpy.isValid());
  QVERIFY2(editor.loadFile(kStlPath), "importing a model should start");
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
  QVERIFY2(loadSpy.takeFirst().at(0).toBool(), "model import should complete successfully");

  QSignalSpy finishedSpy(&slice, &SliceService::sliceFinished);
  QSignalSpy failedSpy(&slice, &SliceService::sliceFailed);
  QVERIFY(finishedSpy.isValid());
  QVERIFY(failedSpy.isValid());

  applyMinimalPrinterConfig(slice, project);
  ensureModelOnBed(project);
  slice.startSlice(QStringLiteral("cancel_state_test"));
  QTRY_VERIFY_WITH_TIMEOUT(slice.slicing(), 5000);
  slice.cancelSlice();

  QVERIFY2(slice.slicing(), "cancellation should not reopen the slice gate before worker terminal cleanup");
  QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() > 0 || failedSpy.count() > 0 || !slice.slicing(), 120000);
  QVERIFY2(finishedSpy.count() == 0, "cancelled slice must not emit a successful slice result");
  QCOMPARE(slice.sliceState(), SliceService::State::Cancelled);
  QVERIFY2(slice.outputPath().isEmpty(), "cancelled slice must not leave an active output path");
  QVERIFY2(!slice.hasPlateResult(editor.currentPlateIndex()),
           "cancelled slice must not leave current-plate result metadata");
  QVERIFY2(!editor.hasSliceResult(), "cancelled slice must not become a valid editor result");
  QVERIFY2(!editor.canPreview(), "cancelled slice must block Preview");
  QVERIFY2(!editor.canExportGCode(), "cancelled slice must block export");
}

// ── PLATE-PRINT-LIFECYCLE (batch 2): persistent per-plate Print lifecycle ───
// Upstream PartPlate keeps one persistent Print + GCodeResult per plate
// (PartPlate.cpp:2839-2840) and re-applies into it on reslice. The Qt port
// now mirrors that lifecycle in SliceService with single-owner handoff
// between the GUI thread and the slice worker.

// 1) Two consecutive slices of the SAME plate with no mutation between them
// must hit the persistent-reuse path: the second slice reuses the stored
// Print (apply diffs nothing, process skips done steps) instead of building a
// fresh one. Observable through the persistentSliceReuseCount diagnostic and
// the exactly-one live slot invariant; the exported G-code must still be a
// fresh, valid ModelSlice result.
void E2EWorkflowTests::test_persistent_print_reused_on_same_plate_reslice()
{
  ProjectService project;
  SliceService slice(&project);

  QSignalSpy loadSpy(&project, &ProjectService::loadFinished);
  QVERIFY(loadSpy.isValid());
  QVERIFY2(project.loadFile(kStlPath), "importing a model should start");
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
  QVERIFY2(loadSpy.takeFirst().at(0).toBool(), "model import should complete successfully");

  QSignalSpy finishedSpy(&slice, &SliceService::sliceFinished);
  QSignalSpy failedSpy(&slice, &SliceService::sliceFailed);
  QVERIFY(finishedSpy.isValid());
  QVERIFY(failedSpy.isValid());

  applyMinimalPrinterConfig(slice, project);
  ensureModelOnBed(project);

  QCOMPARE(slice.persistentSliceCount(), 0);
  QCOMPARE(slice.persistentSliceReuseCount(), 0);
  QCOMPARE(slice.persistentSliceRebuildCount(), 0);

  slice.startSlice(QStringLiteral("persistent_reuse_first"));
  QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() > 0 || failedSpy.count() > 0, 120000);
  E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("persistent-reuse first slice"),
                              finishedSpy, failedSpy);
  const QString firstOutput = slice.outputPath();
  QVERIFY2(QFileInfo::exists(firstOutput), "first slice output should exist");
  QCOMPARE(slice.persistentSliceCount(), 1);
  QCOMPARE(slice.persistentSliceRebuildCount(), 1);
  QCOMPARE(slice.persistentSliceReuseCount(), 0);

  // Second slice: nothing about the plate changed, so the persistent Print
  // must be reused rather than rebuilt.
  slice.startSlice(QStringLiteral("persistent_reuse_second"));
  QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() == 2 || failedSpy.count() > 0, 120000);
  E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("persistent-reuse reslice"),
                              finishedSpy, failedSpy);

  QCOMPARE(slice.persistentSliceReuseCount(), 1);
  QCOMPARE(slice.persistentSliceCount(), 1);
  QCOMPARE(slice.persistentSliceRebuildCount(), 1);
  QCOMPARE(slice.sliceState(), SliceService::State::Completed);
  const int plateIndex = project.currentPlateIndex();
  QVERIFY2(slice.hasPlateResult(plateIndex), "reslice must keep a valid per-plate result");
  QCOMPARE(slice.plateResultSource(plateIndex), int(SliceService::ResultSource::ModelSlice));
  QVERIFY2(QFileInfo::exists(slice.outputPath()), "reslice output file should exist");
  QVERIFY2(slice.resultLayerCount() > 0, "reslice must keep the layer statistics");

  if (QFileInfo::exists(firstOutput))
    QFile::remove(firstOutput);
  if (QFileInfo::exists(slice.outputPath()))
    QFile::remove(slice.outputPath());
}

// 2) Deleting a plate must release its persistent Print entry synchronously
// (printIndex identities are never reused, so the entry could never
// re-validate). The live-slot count is the leak/dangling proxy: exactly one
// slot exists after slicing, zero right after the plate is deleted.
void E2EWorkflowTests::test_plate_deletion_releases_persistent_print_entry()
{
  ProjectService project;
  SliceService slice(&project);

  QSignalSpy loadSpy(&project, &ProjectService::loadFinished);
  QVERIFY(loadSpy.isValid());
  QVERIFY2(project.loadFile(kStlPath), "importing a model should start");
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
  QVERIFY2(loadSpy.takeFirst().at(0).toBool(), "model import should complete successfully");

  QSignalSpy finishedSpy(&slice, &SliceService::sliceFinished);
  QSignalSpy failedSpy(&slice, &SliceService::sliceFailed);
  QVERIFY(finishedSpy.isValid());
  QVERIFY(failedSpy.isValid());

  QVERIFY2(project.clonePlate(0), "a second plate is required so deletePlate is allowed");
  QVERIFY(project.setCurrentPlateIndex(0));

  applyMinimalPrinterConfig(slice, project);
  ensureModelOnBed(project);
  slice.startSlice(QStringLiteral("persistent_release"));
  QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() > 0 || failedSpy.count() > 0, 120000);
  E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("persistent-release slice"),
                              finishedSpy, failedSpy);

  QCOMPARE(slice.persistentSliceCount(), 1);
  const int removedPrintIndex = project.platePrintIndex(0);
  QVERIFY2(removedPrintIndex >= 0, "the sliced plate must carry a stable print identity");

  // Service-level deletePlate: fires plateRemoved(printIndex) synchronously,
  // which must drop BOTH the per-plate result and the persistent Print slot.
  QVERIFY2(project.deletePlate(0), "deleting the first of two plates should succeed");
  QCOMPARE(slice.persistentSliceCount(), 0);
  QVERIFY2(project.plateIndexForPrintIndex(removedPrintIndex) < 0,
           "the removed print identity must not resolve to any live plate");
  QVERIFY2(!slice.hasPlateResult(0), "the deleted plate's result entry must be released");
}

// 3) Cancel-then-restart regression for the 2026-09-04 review P0-1 scenario
// (worker and GUI sharing persistent slice state): cancelling a running slice
// must invalidate the persistent Print state, and the restart must rebuild
// from scratch and still produce a fully consistent result.
void E2EWorkflowTests::test_cancelled_slice_restart_rebuilds_persistent_print()
{
  ProjectService project;
  SliceService slice(&project);

  QSignalSpy loadSpy(&project, &ProjectService::loadFinished);
  QVERIFY(loadSpy.isValid());
  QVERIFY2(project.loadFile(kStlPath), "importing a model should start");
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
  QVERIFY2(loadSpy.takeFirst().at(0).toBool(), "model import should complete successfully");

  QSignalSpy finishedSpy(&slice, &SliceService::sliceFinished);
  QSignalSpy failedSpy(&slice, &SliceService::sliceFailed);
  QVERIFY(finishedSpy.isValid());
  QVERIFY(failedSpy.isValid());

  applyMinimalPrinterConfig(slice, project);
  ensureModelOnBed(project);

  slice.startSlice(QStringLiteral("persistent_cancel"));
  QTRY_VERIFY_WITH_TIMEOUT(slice.slicing(), 5000);
  slice.cancelSlice();
  QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() > 0 || failedSpy.count() > 0, 120000);
  QVERIFY2(finishedSpy.count() == 0, "cancelled slice must not emit a successful result");
  QCOMPARE(slice.sliceState(), SliceService::State::Cancelled);
  QVERIFY2(!slice.slicing(), "cancel must reach terminal cleanup");
  // The worker destroyed the cancelled slot BEFORE the terminal completion
  // ran, so no partial Print state can leak into the restart.
  QCOMPARE(slice.persistentSliceCount(), 0);

  // Restart: conservative full rebuild, consistent completed result. Wait on
  // the finished-count DELTA -- failedSpy already holds the cancellation
  // failure above, so an absolute `failedSpy.count() > 0` would trip early.
  const int failuresBeforeRestart = failedSpy.count();
  slice.startSlice(QStringLiteral("persistent_cancel_restart"));
  QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() > 0
                               || failedSpy.count() > failuresBeforeRestart,
                           120000);
  // Q12: the macro reports the most recent failure (the restart's), not the
  // cancellation failure already sitting in the spy.
  E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("persistent-cancel restart slice"),
                              finishedSpy, failedSpy);
  QVERIFY2(finishedSpy.count() > 0, "restart slice must emit a successful result");
  QCOMPARE(slice.sliceState(), SliceService::State::Completed);
  const int plateIndex = project.currentPlateIndex();
  QVERIFY2(slice.hasPlateResult(plateIndex), "restart must produce a valid per-plate result");
  QCOMPARE(slice.plateResultSource(plateIndex), int(SliceService::ResultSource::ModelSlice));
  QVERIFY2(QFileInfo::exists(slice.outputPath()), "restart output file should exist");
  QVERIFY2(slice.resultLayerCount() > 0, "restart must carry layer statistics");
  QVERIFY2(!slice.estimatedTimeLabel().isEmpty(), "restart must carry the estimated time");
  QCOMPARE(slice.persistentSliceCount(), 1);
  QCOMPARE(slice.persistentSliceRebuildCount(), 1);
  QCOMPARE(slice.persistentSliceReuseCount(), 0);

  if (QFileInfo::exists(slice.outputPath()))
    QFile::remove(slice.outputPath());
}

void E2EWorkflowTests::test_slice_all_stores_outputs_for_printable_unlocked_plates_only()
{
  // Optional local regression on a user's isolated 3MF copy. The normal
  // bundled fixture below remains the default for CTest.
  const auto replay = qEnvironmentVariable("OWZX_BATCH_3MF");
  if (!replay.isEmpty()) {
    BackendContext ctx;
    auto *editor = qobject_cast<EditorViewModel *>(ctx.editorViewModel());
    auto *slice = qobject_cast<SliceService *>(ctx.sliceService());
    auto *settings = qobject_cast<SettingsViewModel *>(ctx.settingsViewModel());
    QVERIFY(editor && slice && settings);
    auto *project = editor->projectService();
    QVERIFY(project);
    settings->setAutoSliceEnabled(false);
    QSignalSpy loaded(project, &ProjectService::loadFinished);
    QVERIFY(ctx.topbarOpenProject(replay));
    QTRY_VERIFY_WITH_TIMEOUT(!loaded.isEmpty(), 30000);
    QVERIFY2(loaded.last().first().toBool(), qPrintable(project->lastError()));
    int instances = 0;
    for (int i = 0; i < project->modelCount(); ++i)
      instances += project->objectInstanceCountForFrame(i);
    QVERIFY(instances > 1);
    if (editor->checkObjectsOutsideBed() != 0) {
      qInfo() << "Before arranging" << project->plateCount() << editor->objectsOutsideBed();
      for (int i = 0; i < project->modelCount(); ++i)
        for (int j = 0; j < project->objectInstanceCountForFrame(i); ++j)
          qInfo() << i << j << project->plateListConst()->findInstance(i,j)
                  << project->instanceWorldBoundingBox(i,j);
    }
    editor->arrangeAllObjects();
    QTRY_VERIFY_WITH_TIMEOUT(!editor->arranging(), 120000);
    QCOMPARE(editor->checkObjectsOutsideBed(), 0);
    QList<int> occupied;
    int assigned = 0;
    for (int i = 0; i < project->plateCount(); ++i) {
      const auto *plate = project->plateListConst()->plate(i);
      if (plate->empty())
        continue;
      assigned += int(plate->objToInstanceSet().size());
      QVERIFY2(project->isPlateReadyForSlice(i), qPrintable(QString::number(i + 1)));
      occupied.append(i);
    }
    QCOMPARE(assigned, instances);
    QVERIFY(occupied.size() > 1);
    QVERIFY(editor->canSliceAll());
    QSignalSpy batch(slice, &SliceService::sliceAllCompleted);
    QSignalSpy failed(slice, &SliceService::sliceFailed);
    QMap<int, int> observed;
    int lastPercent = 0;
    QObject monitor;
    connect(slice, &SliceService::progressChanged, &monitor, [&] {
      QVERIFY(slice->progress() >= lastPercent);
      lastPercent = slice->progress();
      const auto activity = slice->sliceActivity();
      const auto rows = activity.value("rows").toList();
      for (const auto &entry : rows) {
        const auto row = entry.toMap();
        const int index = row.value("index").toInt();
        const int percent = row.value("percent").toInt();
        QVERIFY(occupied.contains(index));
        QVERIFY(percent >= observed.value(index) && percent < 100);
        QVERIFY(!row.value("stage").toString().isEmpty());
        observed.insert(index, percent);
      }
    });
    QVERIFY(editor->requestSliceAll());
    QCOMPARE(slice->sliceActivity().value("total").toInt(), occupied.size());
    QTRY_VERIFY_WITH_TIMEOUT(!batch.isEmpty() || !failed.isEmpty(), 900000);
    QVERIFY2(failed.isEmpty(), qPrintable(slice->statusLabel()));
    QCOMPARE(batch.last(), QList<QVariant>({QVariant(int(occupied.size())), QVariant(0)}));
    QCOMPARE(lastPercent, 100);
    QVERIFY(!observed.isEmpty());
    qInfo() << "Observed plate progress" << observed;
    const auto folder = qEnvironmentVariable("OWZX_BATCH_GCODE_DIR");
    for (int i : occupied) {
      QVERIFY(slice->hasPlateResult(i));
      const QFileInfo gcode(slice->plateOutputPath(i));
      QVERIFY(gcode.exists() && gcode.size() > 0);
      if (!folder.isEmpty())
        QVERIFY(QFile::copy(gcode.absoluteFilePath(), QDir(folder).filePath(
            QStringLiteral("plate_%1.gcode").arg(i + 1))));
    }
    qInfo() << "Verified full batch" << occupied.size() << "plates" << instances << "instances";
    return;
  }

  ProjectService project;
  SliceService slice(&project);
  EditorViewModel editor(&project, &slice);

  QSignalSpy loadSpy(&project, &ProjectService::loadFinished);
  QVERIFY(loadSpy.isValid());
  QVERIFY2(editor.loadFile(kStlPath), "importing a model should start");
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
  QVERIFY2(loadSpy.takeFirst().at(0).toBool(), "model import should complete successfully");

  QVERIFY2(editor.clonePlate(0), "clonePlate should create a printable second plate with copied objects");
  QVERIFY2(editor.clonePlate(0), "clonePlate should create a third plate that can be locked and skipped");
  QCOMPARE(project.plateCount(), 3);
  QVERIFY(project.setCurrentPlateIndex(0));
  QVERIFY(project.setPlateLocked(2, true));

  QSignalSpy finishedSpy(&slice, &SliceService::sliceFinished);
  QSignalSpy failedSpy(&slice, &SliceService::sliceFailed);
  QVERIFY(finishedSpy.isValid());
  QVERIFY(failedSpy.isValid());

  QList<int> wipeTowerPlates, filamentMapPlates, clearancePlates;
  connect(&slice, &SliceService::wipeTowerGeometryReady, this,
          [&] { wipeTowerPlates.append(slice.resultPlateIndex()); });
  connect(&slice, &SliceService::filamentMapReady, this,
          [&] { filamentMapPlates.append(slice.resultPlateIndex()); });
  connect(&slice, &SliceService::sequentialPrintClearanceReady, this,
          [&] { clearancePlates.append(slice.resultPlateIndex()); });

  applyMinimalPrinterConfig(slice, project);
  ensureModelOnBed(project);
  QVERIFY(editor.canSliceAll());
  QVERIFY(editor.requestSliceAll());

  QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() >= 2 || failedSpy.count() > 0, 240000);
  E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("slice-all"), finishedSpy, failedSpy);

  QVERIFY(!wipeTowerPlates.isEmpty());
  QVERIFY(!filamentMapPlates.isEmpty());
  QVERIFY(!clearancePlates.isEmpty());
  QCOMPARE(wipeTowerPlates.last(), 0);
  QCOMPARE(filamentMapPlates.last(), 0);
  QCOMPARE(clearancePlates.last(), 0);
  QVERIFY(project.setCurrentPlateIndex(1));
  QCOMPARE(wipeTowerPlates.last(), 1);
  QCOMPARE(filamentMapPlates.last(), 1);
  QCOMPARE(clearancePlates.last(), 1);
  QVERIFY(project.setCurrentPlateIndex(0));

  QCOMPARE(editor.plateSliceResultStatus(0), int(EditorViewModel::SliceResultValid));
  QCOMPARE(editor.plateSliceResultStatus(1), int(EditorViewModel::SliceResultValid));
  QCOMPARE(editor.plateSliceResultStatus(2), int(EditorViewModel::SliceResultMissing));
  QTRY_VERIFY(!slice.slicing());
  QVERIFY(editor.canSliceAll());
  {
    QSignalSpy allDoneSpy(&slice, &SliceService::sliceAllCompleted);
    QSignalSpy previewSpy(&editor, &EditorViewModel::previewRequested);
    const auto genBefore = slice.sliceGeneration();
    QVERIFY(editor.requestSliceAll());
    QVERIFY(!slice.slicing());
    QCOMPARE(slice.sliceGeneration(), genBefore);
    QCOMPARE(allDoneSpy.size(), 1);
    QCOMPARE(allDoneSpy.first(), QList<QVariant>({QVariant(2), QVariant(0)}));
    QCOMPARE(previewSpy.size(), 1);
  }
  QVERIFY2(slice.hasPlateResult(0), "plate 0 should store a generated result");
  QVERIFY2(slice.hasPlateResult(1), "plate 1 should store a generated result");
  QVERIFY2(!slice.hasPlateResult(2), "locked plate 2 must be skipped");
  QCOMPARE(slice.plateResultSource(0), int(SliceService::ResultSource::ModelSlice));
  QCOMPARE(slice.plateResultSource(1), int(SliceService::ResultSource::ModelSlice));
  QVERIFY2(QFileInfo::exists(slice.plateOutputPath(0)),
           qPrintable(QStringLiteral("plate 0 output should exist: %1").arg(slice.plateOutputPath(0))));
  QVERIFY2(QFileInfo::exists(slice.plateOutputPath(1)),
           qPrintable(QStringLiteral("plate 1 output should exist: %1").arg(slice.plateOutputPath(1))));

  // P0.5.5b: result ownership follows the stable per-plate print identity,
  // not the mutable positional index. Reordering the plates must therefore
  // move the result lookup with the plate rather than swapping or losing it.
  const QString plate0ResultBeforeMove = slice.plateOutputPath(0);
  const QString plate1ResultBeforeMove = slice.plateOutputPath(1);
  QVERIFY(project.movePlate(0, 1));
  QCOMPARE(slice.plateOutputPath(0), plate1ResultBeforeMove);
  QCOMPARE(slice.plateOutputPath(1), plate0ResultBeforeMove);
  QVERIFY(slice.hasPlateResult(0));
  QVERIFY(slice.hasPlateResult(1));

  QTemporaryDir exportDir(QDir::tempPath() + QStringLiteral("/owzx_export_all_XXXXXX"));
  QVERIFY2(exportDir.isValid(), "temporary all-plate export directory should be available");
  // 260822-x4n B3 (upstream is_all_slice_results_ready_for_print,
  // PartPlate.cpp:5000-5019): locked plate 2 still HOLDS objects, so it
  // counts as a loaded printable plate without a slice result and blocks
  // all-plate export until it is emptied or sliced.
  QVERIFY2(!editor.requestExportAllGCode(exportDir.path(), QStringLiteral("allplates")),
           "an unsliced loaded plate must block all-plate export");

  QVERIFY(editor.setCurrentPlateIndex(0));
  QCOMPARE(editor.sliceOutputPath(), slice.plateOutputPath(0));
  QVERIFY(editor.setCurrentPlateIndex(1));
  QCOMPARE(editor.sliceOutputPath(), slice.plateOutputPath(1));
  QVERIFY(editor.setCurrentPlateIndex(2));
  QVERIFY2(editor.sliceOutputPath().isEmpty(), "locked skipped plate must not activate a stale output");
  QVERIFY2(slice.outputPath().isEmpty(), "switching to a skipped plate must clear the active service output path");
  QVERIFY2(!editor.canPreview(), "locked skipped plate must not be previewable");
  QVERIFY2(!editor.canExportGCode(), "locked skipped plate must not be exportable");

  const int lockedIdentity = project.platePrintIndex(2);
  QVERIFY(project.removeAllOnPlate(2));
  QCOMPARE(project.plateCount(), 3);
  QCOMPARE(project.platePrintIndex(2), lockedIdentity);
  QVERIFY(project.isPlateLocked(2));
  QCOMPARE(project.plateObjectCount(2), 0);
  QVERIFY(editor.setCurrentPlateIndex(2));
  QVERIFY(!editor.canPreview());
  QVERIFY(!editor.canExportGCode());
  QVERIFY(!editor.setCurrentPlateIndex(3));
  QVERIFY2(editor.requestExportAllGCode(exportDir.path(), QStringLiteral("allplates")),
           "all printable valid plate results should export to a directory");
  const QString exportedPlate0 = exportDir.filePath(QStringLiteral("allplates_plate1.gcode"));
  const QString exportedPlate1 = exportDir.filePath(QStringLiteral("allplates_plate2.gcode"));
  const QString skippedPlate2 = exportDir.filePath(QStringLiteral("allplates_plate3.gcode"));
  // Phase 239 (ENGN-03): the batch export runs on one QtConcurrent worker
  // copying jobs sequentially. With stable result keys the reorder above
  // swapped which key lands in which target file, so NEITHER filename is
  // guaranteed to be the worker's last write -- wait for each file with a
  // QTRY instead of asserting the second one synchronously.
  QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(exportedPlate0), 30000);
  QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(exportedPlate1), 30000);
  QVERIFY2(QFileInfo::exists(exportedPlate0),
           qPrintable(QStringLiteral("plate 0 export should exist: %1").arg(exportedPlate0)));
  QVERIFY2(QFileInfo::exists(exportedPlate1),
           qPrintable(QStringLiteral("plate 1 export should exist: %1").arg(exportedPlate1)));
  QCOMPARE(QFileInfo(exportedPlate0).size(), QFileInfo(slice.plateOutputPath(0)).size());
  QCOMPARE(QFileInfo(exportedPlate1).size(), QFileInfo(slice.plateOutputPath(1)).size());
  QVERIFY2(!QFileInfo::exists(skippedPlate2),
           "locked skipped plate must not create an all-plate export file");

  const QString plate0Path = slice.plateOutputPath(0);
  const QString plate1Path = slice.plateOutputPath(1);
  if (QFileInfo::exists(plate0Path))
    QFile::remove(plate0Path);
  if (QFileInfo::exists(plate1Path))
    QFile::remove(plate1Path);
}

// 4.3/5.1: real all-plate G-code export behavior. Two plates are sliced with
// different layer heights so their G-code bytes differ; the export must then
// be verified per plate by content hash (a swapped or truncated copy fails),
// the artifact set in the target directory must be exact (no temp leftovers),
// pre-validation failures must be all-or-nothing, and a second volume must
// work when the host has one.
void E2EWorkflowTests::test_export_all_plates_content_failure_and_cross_volume()
{
  const auto hashFile = [](const QString &path) -> QByteArray {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
      return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(&f);
    return hash.result();
  };
  const auto dirListing = [](const QString &path) -> QStringList {
    QStringList entries = QDir(path).entryList(QDir::AllEntries | QDir::NoDotAndDotDot);
    entries.sort();
    return entries;
  };

  ProjectService project;
  SliceService slice(&project);

  QVERIFY(project.loadFile(kStlPath));
  QSignalSpy loadSpy(&project, &ProjectService::loadFinished);
  QVERIFY(loadSpy.isValid());
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
  QVERIFY2(loadSpy.takeFirst().at(0).toBool(), "model import should complete successfully");

  QVERIFY2(project.clonePlate(0), "clonePlate should create a second plate");
  QCOMPARE(project.plateCount(), 2);

  applyMinimalPrinterConfig(slice, project);
  ensureModelOnBed(project);

  // Plate 0 at the default layer height.
  QVERIFY(project.setCurrentPlateIndex(0));
  QSignalSpy finished0(&slice, &SliceService::sliceFinished);
  QSignalSpy failed0(&slice, &SliceService::sliceFailed);
  QVERIFY(finished0.isValid() && failed0.isValid());
  slice.startSlice(QStringLiteral("exportall_plate0"));
  QTRY_VERIFY_WITH_TIMEOUT(finished0.count() > 0 || failed0.count() > 0, 120000);
  E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("export-all plate 0 seed"), finished0, failed0);
  const QString src0 = slice.plateOutputPath(0);
  QVERIFY2(QFileInfo::exists(src0) && QFileInfo(src0).size() > 0,
           qPrintable(QStringLiteral("plate 0 source G-code should exist: %1").arg(src0)));

  // Plate 1 at a different layer height so its bytes differ from plate 0;
  // only then can a per-plate hash check catch a target-name swap.
  {
    QHash<QString, QVariant> cfg;
    cfg.insert(QStringLiteral("printable_height"), 250.0);
    cfg.insert(QStringLiteral("nozzle_diameter"), QVariantList{0.4});
    cfg.insert(QStringLiteral("layer_height"), 0.30);
    slice.setMergedPresetConfig(cfg);
  }
  QVERIFY(project.setCurrentPlateIndex(1));
  QSignalSpy finished1(&slice, &SliceService::sliceFinished);
  QSignalSpy failed1(&slice, &SliceService::sliceFailed);
  QVERIFY(finished1.isValid() && failed1.isValid());
  slice.startSlice(QStringLiteral("exportall_plate1"));
  QTRY_VERIFY_WITH_TIMEOUT(finished1.count() > 0 || failed1.count() > 0, 120000);
  E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("export-all plate 1 seed"), finished1, failed1);
  const QString src1 = slice.plateOutputPath(1);
  QVERIFY2(QFileInfo::exists(src1) && QFileInfo(src1).size() > 0,
           qPrintable(QStringLiteral("plate 1 source G-code should exist: %1").arg(src1)));

  const QByteArray hash0 = hashFile(src0);
  const QByteArray hash1 = hashFile(src1);
  QVERIFY(!hash0.isEmpty() && !hash1.isEmpty());
  QVERIFY2(hash0 != hash1,
           "plate sources must differ byte-wise (layer height changed) for the swap check to mean anything");

  // Happy path: exact artifact set, per-plate content, completion signals.
  {
    QTemporaryDir outDir(QDir::tempPath() + QStringLiteral("/owzx_export_all_content_XXXXXX"));
    QVERIFY2(outDir.isValid(), "temporary all-plate export directory should be available");
    QSignalSpy overwrite(&slice, &SliceService::batchGcodeOverwriteRequested);
    QSignalSpy finishedSpy(&slice, &SliceService::exportFinished);
    QSignalSpy failedSpy(&slice, &SliceService::exportFailed);
    QVERIFY(finishedSpy.isValid() && failedSpy.isValid());
    QVERIFY2(slice.exportAllPlateGCodeToDirectory(outDir.path(), QStringLiteral("allx")),
             "all-plate export should be accepted");
    QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() >= 2, 30000);
    QTRY_VERIFY_WITH_TIMEOUT(!slice.exportBusy(), 30000);
    QVERIFY2(failedSpy.isEmpty(),
             qPrintable(QStringLiteral("all-plate export must not fail: %1")
                            .arg(failedSpy.isEmpty() ? QString() : failedSpy.constFirst().at(0).toString())));
    QCOMPARE(dirListing(outDir.path()),
             QStringList({QStringLiteral("allx_plate1.gcode"), QStringLiteral("allx_plate2.gcode")}));
    const QString first = outDir.filePath(QStringLiteral("allx_plate1.gcode"));
    const QString second = outDir.filePath(QStringLiteral("allx_plate2.gcode"));
    QCOMPARE(hashFile(first), hash0);
    QCOMPARE(hashFile(second), hash1);
    QVERIFY(overwrite.isEmpty());

    // A repeat export must wait for confirmation of the entire conflict list.
    const QByteArray sentinel("keep this plate");
    QFile existing(second);
    QVERIFY(existing.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QCOMPARE(existing.write(sentinel), sentinel.size());
    existing.close();
    finishedSpy.clear();
    QVERIFY(!slice.exportAllPlateGCodeToDirectory(outDir.path(), QStringLiteral("allx")));
    QVERIFY(!slice.exportBusy());
    QVERIFY(finishedSpy.isEmpty() && failedSpy.isEmpty());
    QCOMPARE(overwrite.count(), 1);
    const auto request = overwrite.takeFirst();
    QCOMPARE(request.at(0).toString(), outDir.path());
    QCOMPARE(request.at(1).toString(), QStringLiteral("allx"));
    const auto files = request.at(2).toStringList();
    QCOMPARE(files, (QStringList{first, second}));
    QCOMPARE(hashFile(first), hash0);
    QCOMPARE(hashFile(second), QCryptographicHash::hash(sentinel, QCryptographicHash::Sha256));

    QVERIFY(slice.exportAllPlateGCodeToDirectory(request.at(0).toString(), request.at(1).toString(), files));
    QTRY_VERIFY_WITH_TIMEOUT(!slice.exportBusy(), 30000);
    QCOMPARE(finishedSpy.count(), 2);
    QVERIFY(failedSpy.isEmpty() && overwrite.isEmpty());
    QCOMPARE(hashFile(first), hash0);
    QCOMPARE(hashFile(second), hash1);
  }

  // Pre-validation failure: plate 2's target path is occupied by a directory.
  // The batch must be refused synchronously and create nothing at all.
  {
    QTemporaryDir outDir(QDir::tempPath() + QStringLiteral("/owzx_export_all_blocked_XXXXXX"));
    QVERIFY2(outDir.isValid(), "temporary blocked export directory should be available");
    QVERIFY2(QDir(outDir.path()).mkdir(QStringLiteral("allx_plate2.gcode")),
             "blocking directory should be creatable");
    QSignalSpy failedSpy(&slice, &SliceService::exportFailed);
    QVERIFY(failedSpy.isValid());
    QVERIFY2(!slice.exportAllPlateGCodeToDirectory(outDir.path(), QStringLiteral("allx")),
             "a directory occupying a plate target must refuse the whole batch");
    QTRY_VERIFY_WITH_TIMEOUT(failedSpy.count() > 0, 5000);
    QCOMPARE(dirListing(outDir.path()), QStringList({QStringLiteral("allx_plate2.gcode")}));
  }

  // Target is a regular file, not a directory: refused, file untouched.
  {
    QTemporaryDir outDir(QDir::tempPath() + QStringLiteral("/owzx_export_all_file_XXXXXX"));
    QVERIFY2(outDir.isValid(), "temporary export directory should be available");
    const QString fileTarget = outDir.filePath(QStringLiteral("not_a_dir"));
    {
      QFile f(fileTarget);
      QVERIFY2(f.open(QIODevice::WriteOnly | QIODevice::Truncate), "blocker file should be writable");
      f.write("keep me");
    }
    QSignalSpy failedSpy(&slice, &SliceService::exportFailed);
    QVERIFY(failedSpy.isValid());
    QVERIFY2(!slice.exportAllPlateGCodeToDirectory(fileTarget, QStringLiteral("allx")),
             "a regular file as export directory must be refused");
    QTRY_VERIFY_WITH_TIMEOUT(failedSpy.count() > 0, 5000);
    QCOMPARE(hashFile(fileTarget).size(), 32);
    QCOMPARE(QFileInfo(fileTarget).size(), qint64(7));
  }

  // Never probe a user's mounted drives for write access. The integration
  // run supplies an isolated directory on its own temporary volume.
  const QString testVolume = qEnvironmentVariable("OWZX_TEST_CROSS_VOLUME_DIR");
  if (testVolume.isEmpty()) {
    qInfo("[E2E] OWZX_TEST_CROSS_VOLUME_DIR unset; cross-volume export subcase not exercised");
  } else {
    const QFileInfo root(testVolume);
    QVERIFY(root.isAbsolute() && root.isDir() && !root.isSymLink());
    const QStorageInfo volume(root.canonicalFilePath());
    QVERIFY(volume.isValid() && volume.isReady() && !volume.isReadOnly());
    QVERIFY(!volume.device().isEmpty());
    for (const auto &source : {src0, src1}) {
      const QStorageInfo input(QFileInfo(source).absolutePath());
      QVERIFY(input.isValid() && input.isReady() && !input.device().isEmpty());
      QVERIFY2(input.device() != volume.device(), "fixture must differ from both G-code source volumes");
    }
    QTemporaryDir crossDir(QDir(root.canonicalFilePath()).filePath(QStringLiteral("owzx_export_xvol_XXXXXX")));
    QVERIFY2(crossDir.isValid(), qPrintable(crossDir.errorString()));
    QCOMPARE(QStorageInfo(crossDir.path()).device(), volume.device());
    QSignalSpy finishedSpy(&slice, &SliceService::exportFinished);
    QSignalSpy failedSpy(&slice, &SliceService::exportFailed);
    QVERIFY(finishedSpy.isValid() && failedSpy.isValid());
    QVERIFY2(slice.exportAllPlateGCodeToDirectory(crossDir.path(), QStringLiteral("allx")),
             "cross-volume all-plate export should be accepted");
    QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() >= 2 || !failedSpy.isEmpty(), 30000);
    QTRY_VERIFY_WITH_TIMEOUT(!slice.exportBusy(), 30000);
    QVERIFY(failedSpy.isEmpty());
    QCOMPARE(finishedSpy.size(), 2);
    QCOMPARE(hashFile(crossDir.filePath(QStringLiteral("allx_plate1.gcode"))), hash0);
    QCOMPARE(hashFile(crossDir.filePath(QStringLiteral("allx_plate2.gcode"))), hash1);
    qInfo("[E2E] cross-volume export verified for both plates");
  }

  if (QFileInfo::exists(src0))
    QFile::remove(src0);
  if (QFileInfo::exists(src1))
    QFile::remove(src1);
}

// 4.3: batch copy failure/cancel semantics at the service layer. A missing
// middle source stops the batch at that plate (earlier plates exported,
// later plates untouched, no staging leftovers); a pre-set cancel flag
// exports nothing.
void E2EWorkflowTests::test_gcode_batch_export_service_failure_semantics()
{
  QTemporaryDir root(QDir::tempPath() + QStringLiteral("/owzx_batch_semantics_XXXXXX"));
  QVERIFY2(root.isValid(), "temporary batch fixture directory should be available");
  const auto writeFile = [&root](const QString &name, const QByteArray &bytes) -> QString {
    const QString path = QDir(root.path()).filePath(name);
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
      return {};
    f.write(bytes);
    f.close();
    return path;
  };
  const QByteArray payloadA = QByteArray(150000, 'A') + "plate-one";
  const QByteArray payloadC = QByteArray(150000, 'C') + "plate-three";
  const QString srcA = writeFile(QStringLiteral("a.gcode"), payloadA);
  const QString srcC = writeFile(QStringLiteral("c.gcode"), payloadC);
  QVERIFY(!srcA.isEmpty() && !srcC.isEmpty());

  const QString missing = QDir(root.path()).filePath(QStringLiteral("missing.gcode"));
  const QString tgtA = QDir(root.path()).filePath(QStringLiteral("out_plate1.gcode"));
  const QString tgtB = QDir(root.path()).filePath(QStringLiteral("out_plate2.gcode"));
  const QString tgtC = QDir(root.path()).filePath(QStringLiteral("out_plate3.gcode"));

  const QList<OWzx::GCodePlateExportJob> jobs = {
      {srcA, tgtA},
      {missing, tgtB},
      {srcC, tgtC},
  };
  const auto cancelFlag = std::make_shared<std::atomic_bool>(false);
  const OWzx::GCodeBatchExportOutcome outcome =
      OWzx::GCodeExportService::copyPlateBatchChunked(jobs, cancelFlag, {});
  QVERIFY2(!outcome.cancelled, "a missing source is a failure, not a cancellation");
  QVERIFY2(!outcome.failureReason.isEmpty(), "batch failure must carry a reason");
  QCOMPARE(outcome.failureSource, missing);
  QCOMPARE(outcome.failureTarget, tgtB);
  QCOMPARE(outcome.exportedPaths, QStringList({tgtA}));
  QVERIFY2(QFileInfo::exists(tgtA), "plate before the failure stays exported");
  QCOMPARE(QFileInfo(tgtA).size(), qint64(payloadA.size()));
  {
    QFile f(tgtA);
    QVERIFY2(f.open(QIODevice::ReadOnly), "exported plate 1 should be readable");
    QCOMPARE(f.readAll(), payloadA);
  }
  QVERIFY2(!QFileInfo::exists(tgtB), "the failing plate must not leave a target file");
  QVERIFY2(!QFileInfo::exists(tgtC), "plates after the failure must not be attempted");
  QStringList leftovers = QDir(root.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot);
  leftovers.sort();
  QCOMPARE(leftovers,
           QStringList({QStringLiteral("a.gcode"),
                        QStringLiteral("c.gcode"),
                        QStringLiteral("out_plate1.gcode")}));
  QVERIFY2(QFileInfo::exists(srcA) && QFileInfo::exists(srcC), "batch export must preserve sources");

  // Another writer may create a destination after the directory was checked.
  const auto late = OWzx::GCodeExportService::copyPlateBatchChunked(
      {{srcA, tgtB, {}, {}, false}}, cancelFlag, [&](int) {
        QFile other(tgtB);
        if (other.open(QIODevice::WriteOnly | QIODevice::NewOnly))
          other.write("independent");
      });
  QVERIFY(!late.failureReason.isEmpty());
  QVERIFY(late.exportedPaths.isEmpty());
  QFile independent(tgtB);
  QVERIFY(independent.open(QIODevice::ReadOnly));
  QCOMPARE(independent.readAll(), QByteArray("independent"));

  // Pre-cancelled batch: nothing is exported, outcome reports cancellation.
  const auto cancelledFlag = std::make_shared<std::atomic_bool>(true);
  const QString tgtA2 = QDir(root.path()).filePath(QStringLiteral("cancel_plate1.gcode"));
  const OWzx::GCodeBatchExportOutcome cancelled =
      OWzx::GCodeExportService::copyPlateBatchChunked({{srcA, tgtA2}}, cancelledFlag, {});
  QVERIFY2(cancelled.cancelled, "pre-set cancel flag must report a cancelled batch");
  QVERIFY2(cancelled.exportedPaths.isEmpty(), "cancelled batch must export nothing");
  QVERIFY2(!QFileInfo::exists(tgtA2), "cancelled batch must not create the target");
}

// ── Phase 55-04 (GCODE-01/05): no-placeholder real-data path + payload-survival ──
// Seven methods covering the GCODE-01 no-placeholder RED test (now GREEN) and
// the GCODE-05 reslice/export/page-switch/slice-failed/slice-result-cleared/
// plate-switch-invalid invariants. Each seeds a preview via the proven
// BackendContext live-slice workflow and then drives the specific lifecycle
// trigger, asserting on gcodePreviewData / layerCount / moveCount.

// Phase 55 (GCODE-01): after a LIVE slice, gcodePreviewData must be a non-empty
// GCV1 blob with layerCount > 0, moveCount > 0, and NO placeholder/demo/sample
// marker bytes. This is the central no-placeholder regression guard -- the
// slice output path is the editor's sliceOutputPath() (a real local file from
// SliceService::outputPath()), not a committed fixture. Follows the proven
// test_backend_switches_to_preview_after_slice wiring. HARD QVERIFY2
// throughout -- since Q12 the only suite-wide skip is the initTestCase
// environment probe; a slice failure here is a FAIL.
void E2EWorkflowTests::previewReceivesRealGcodeAfterLiveSliceNoPlaceholder()
{
  BackendContext ctx;
  auto *editor = qobject_cast<EditorViewModel *>(ctx.editorViewModel());
  auto *preview = qobject_cast<PreviewViewModel *>(ctx.previewViewModel());
  QVERIFY(editor);
  QVERIFY(preview);

  QVERIFY2(editor->loadFile(kStlPath), "import through EditorViewModel should start");
  QTRY_VERIFY_WITH_TIMEOUT(editor->modelCount() >= 1, 10000);
  QVERIFY2(editor->canRequestSlice(),
           qPrintable(QStringLiteral("editor should be slice-ready: %1").arg(editor->sliceActionHint())));

  const auto *ctxSlice = qobject_cast<SliceService *>(ctx.sliceService());
  QVERIFY(ctxSlice);
  QSignalSpy ctxFailedSpy(ctxSlice, &SliceService::sliceFailed);
  QVERIFY(ctxFailedSpy.isValid());

  editor->requestSlice();
  // Q12: the environment probe passed in initTestCase, so a missing result is
  // a pipeline failure and must FAIL with the slice reason. (The old QSKIP
  // here was dead code anyway: QTRY_VERIFY already returns from the test on
  // timeout, so it could never be reached.)
  QTRY_VERIFY_WITH_TIMEOUT(editor->hasSliceResult() || ctxFailedSpy.count() > 0, 120000);
  QVERIFY2(editor->hasSliceResult(),
           qPrintable(QStringLiteral("live slice must produce a result when slicing "
                                     "prerequisites are present, failed: %1")
                          .arg(ctxFailedSpy.isEmpty()
                                   ? QStringLiteral("no failure reason emitted")
                                   : ctxFailedSpy.first().at(0).toString())));

  // The slice output must come from a real local file, not a committed fixture.
  const QString liveOutputPath = editor->sliceOutputPath();
  QVERIFY2(!liveOutputPath.isEmpty(), "live slice must expose a real G-code output path");
  QVERIFY2(QFileInfo::exists(liveOutputPath),
           qPrintable(QStringLiteral("live slice G-code should exist: %1").arg(liveOutputPath)));

  QTRY_VERIFY_WITH_TIMEOUT(preview->gcodePreviewData().startsWith("GCV1"), 5000);
  const QByteArray payload = preview->gcodePreviewData();

  // The four GCODE-01 conditions -- all HARD QVERIFY2.
  QVERIFY2(payload.size() > 8,
           "live-slice GCV1 payload must exceed the 8-byte header");
  QVERIFY2(gcv1SegmentCount(payload) > 0,
           "live-slice payload must pack a positive GCV1 segment count");
  QVERIFY2(preview->layerCount() > 0,
           qPrintable(QStringLiteral("live-slice preview layerCount must be > 0, got %1").arg(preview->layerCount())));
  QVERIFY2(preview->moveCount() > 0,
           qPrintable(QStringLiteral("live-slice preview moveCount must be > 0, got %1").arg(preview->moveCount())));
  QVERIFY2(!payload.contains("demo") && !payload.contains("sample") && !payload.contains("placeholder"),
           "no placeholder/demo/sample marker bytes in live-slice GCV1 payload");

  if (QFileInfo::exists(liveOutputPath))
    QFile::remove(liveOutputPath);
}

// Phase 55 (GCODE-01): a sliceFailed emission must trigger resetPreviewState,
// clearing gcodePreviewData and zeroing layerCount. Seed a valid preview via a
// real live slice, then drive a deterministic sliceFailed: loadGCodeFromPrevious
// on a non-existent path emits sliceFailed synchronously (SliceService checks
// QFileInfo::exists before dispatching), which PreviewViewModel routes to
// resetPreviewState.
void E2EWorkflowTests::sliceFailedClearsPreviewState()
{
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  EditorViewModel editor(&project, &slice);

  // Seed a valid preview via a real live slice so we can observe the cleared state.
  QVERIFY2(editor.loadFile(kStlPath), "import through EditorViewModel should start");
  QSignalSpy loadSpy(&project, &ProjectService::loadFinished);
  QVERIFY(loadSpy.isValid());
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
  QVERIFY2(loadSpy.takeFirst().at(0).toBool(), "model import should complete successfully");

  QSignalSpy finishedSpy(&slice, &SliceService::sliceFinished);
  QSignalSpy failedSpy(&slice, &SliceService::sliceFailed);
  applyMinimalPrinterConfig(slice, project);
  ensureModelOnBed(project);
  slice.startSlice(QStringLiteral("fail_clear_seed"));
  QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() > 0 || failedSpy.count() > 0, 120000);
  E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("sliceFailed-clears seed slice"),
                              finishedSpy, failedSpy);
  QTRY_VERIFY_WITH_TIMEOUT(preview.gcodePreviewData().startsWith("GCV1"), 5000);
  QVERIFY2(!preview.gcodePreviewData().isEmpty(), "seeded preview should hold a GCV1 payload");
  const QString seedOutput = slice.outputPath();

  // Trigger a deterministic sliceFailed: loadGCodeFromPrevious on a path that
  // does not exist hits the early failure branch and emits sliceFailed.
  QSignalSpy failSpy(&slice, &SliceService::sliceFailed);
  QVERIFY(failSpy.isValid());
  slice.loadGCodeFromPrevious(QStringLiteral("/nonexistent/owzx_55_04_missing.gcode"));
  QTRY_VERIFY_WITH_TIMEOUT(failSpy.count() > 0, 10000);

  QVERIFY2(preview.gcodePreviewData().isEmpty(),
           "sliceFailed must clear gcodePreviewData via resetPreviewState");
  QVERIFY2(preview.layerCount() == 0,
           qPrintable(QStringLiteral("sliceFailed must zero layerCount, got %1").arg(preview.layerCount())));

  if (QFileInfo::exists(seedOutput))
    QFile::remove(seedOutput);
}

// Phase 55 (GCODE-01): sliceResultCleared must clear the preview state. Seed a
// preview, then call SliceService::clearResults() which emits sliceResultCleared.
void E2EWorkflowTests::sliceResultClearedClearsPreviewState()
{
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  EditorViewModel editor(&project, &slice);

  QVERIFY2(editor.loadFile(kStlPath), "import through EditorViewModel should start");
  QSignalSpy loadSpy(&project, &ProjectService::loadFinished);
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);

  QSignalSpy finishedSpy(&slice, &SliceService::sliceFinished);
  QSignalSpy failedSpy(&slice, &SliceService::sliceFailed);
  applyMinimalPrinterConfig(slice, project);
  ensureModelOnBed(project);
  editor.requestSlice();
  QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() > 0 || failedSpy.count() > 0, 120000);
  E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("sliceResultCleared seed slice"),
                              finishedSpy, failedSpy);
  QTRY_VERIFY_WITH_TIMEOUT(preview.gcodePreviewData().startsWith("GCV1"), 5000);
  const QString seedOutputPath = slice.outputPath();

  QSignalSpy clearedSpy(&slice, &SliceService::sliceResultCleared);
  slice.clearResults();
  QTRY_VERIFY_WITH_TIMEOUT(clearedSpy.count() > 0, 5000);

  QVERIFY2(preview.gcodePreviewData().isEmpty(),
           "sliceResultCleared must clear gcodePreviewData via resetPreviewState");
  QVERIFY2(preview.layerCount() == 0,
           qPrintable(QStringLiteral("sliceResultCleared must zero layerCount, got %1").arg(preview.layerCount())));

  if (QFileInfo::exists(seedOutputPath))
    QFile::remove(seedOutputPath);
}

// Phase 55 (GCODE-01): switching the active plate to one with no valid result
// must clear the preview. Seed a per-plate result, then activatePlateResult on
// an invalid plate index -- it returns false and emits resultChanged +
// sliceResultCleared, triggering resetPreviewState.
void E2EWorkflowTests::plateSwitchToInvalidClearsPreviewState()
{
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  EditorViewModel editor(&project, &slice);

  QVERIFY2(editor.loadFile(kStlPath), "import through EditorViewModel should start");
  QSignalSpy loadSpy(&project, &ProjectService::loadFinished);
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);

  QSignalSpy finishedSpy(&slice, &SliceService::sliceFinished);
  QSignalSpy failedSpy(&slice, &SliceService::sliceFailed);
  applyMinimalPrinterConfig(slice, project);
  ensureModelOnBed(project);
  slice.startSlice(QStringLiteral("plate_switch_seed"));
  QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() > 0 || failedSpy.count() > 0, 120000);
  E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("plate-switch seed slice"), finishedSpy, failedSpy);
  QTRY_VERIFY_WITH_TIMEOUT(preview.gcodePreviewData().startsWith("GCV1"), 5000);
  const QString seedOutputPath = slice.outputPath();

  // Activate an out-of-range plate with no result -> resultChanged fires with
  // an empty outputPath, which PreviewViewModel routes to resetPreviewState.
  QSignalSpy resultSpy(&slice, &SliceService::resultChanged);
  QVERIFY2(!slice.activatePlateResult(999),
           "activatePlateResult must return false for a plate with no valid result");
  QTRY_VERIFY_WITH_TIMEOUT(resultSpy.count() > 0, 5000);

  QVERIFY2(preview.gcodePreviewData().isEmpty(),
           "plate switch to an invalid result must clear gcodePreviewData via resetPreviewState");
  QVERIFY2(preview.layerCount() == 0,
           qPrintable(QStringLiteral("invalid plate switch must zero layerCount, got %1").arg(preview.layerCount())));

  if (QFileInfo::exists(seedOutputPath))
    QFile::remove(seedOutputPath);
}

// Phase 55 (GCODE-05): a reslice must rebuild gcodePreviewData with DIFFERENT
// bytes and recomputed layer/move counts (the original invalidation contract).
// Uses the proven slice.startSlice() + slice.clearResults() pattern (see
// test_previous_gcode_reuse): re-import invalidates the prior result, and the
// second slice injects a different layer_height through the minimal-config
// path so the second GCV1 payload packs different segment data.
void E2EWorkflowTests::resliceRebuildsGcodePreviewDataWithDifferentBytes()
{
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  EditorViewModel editor(&project, &slice);

  QVERIFY2(editor.loadFile(kStlPath), "import through EditorViewModel should start");
  QSignalSpy loadSpy(&project, &ProjectService::loadFinished);
  QVERIFY(loadSpy.isValid());
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
  QVERIFY2(loadSpy.takeFirst().at(0).toBool(), "model import should complete successfully");

  applyMinimalPrinterConfig(slice, project);
  ensureModelOnBed(project);

  // First slice (default layer_height).
  QSignalSpy finishedSpy(&slice, &SliceService::sliceFinished);
  QSignalSpy failedSpy(&slice, &SliceService::sliceFailed);
  slice.startSlice(QStringLiteral("reslice_first_seed"));
  QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() > 0 || failedSpy.count() > 0, 120000);
  E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("reslice first seed"), finishedSpy, failedSpy);
  QTRY_VERIFY_WITH_TIMEOUT(preview.gcodePreviewData().startsWith("GCV1"), 5000);
  const QByteArray firstPayload = preview.gcodePreviewData();
  QVERIFY2(firstPayload.size() > 8, "first slice must produce a GCV1 payload");
  QVERIFY2(preview.layerCount() > 0, "first slice must expose layers");
  const QString firstOutput = slice.outputPath();

  // Invalidate: clear the result and re-import the model so the preview state
  // is reset (matches the import-invalidates contract).
  slice.clearResults();
  QVERIFY2(slice.outputPath().isEmpty(), "clearResults must drop the first slice output path");
  QSignalSpy reloadSpy(&project, &ProjectService::loadFinished);
  QVERIFY2(editor.loadFile(kStlPath), "reimporting the model should start");
  QTRY_VERIFY_WITH_TIMEOUT(reloadSpy.count() > 0, 10000);
  QVERIFY2(reloadSpy.takeFirst().at(0).toBool(), "model reimport should complete successfully");
  QVERIFY2(preview.gcodePreviewData().isEmpty(),
           "reimport must clear the stale preview payload before the reslice");

  // Re-apply config (bed/nozzle) and add a layer_height override that
  // changes the toolpath so the second GCV1 payload differs in bytes.
  applyMinimalPrinterConfig(slice, project);
  ensureModelOnBed(project);
  {
    QHash<QString, QVariant> cfg;
    cfg.insert(QStringLiteral("printable_height"), 250.0);
    cfg.insert(QStringLiteral("nozzle_diameter"), QVariantList{0.4});
    cfg.insert(QStringLiteral("layer_height"), 0.30);  // differs from default
    slice.setMergedPresetConfig(cfg);
  }

  // Second slice (reslice with the new layer_height).
  QSignalSpy resliceFinished(&slice, &SliceService::sliceFinished);
  QSignalSpy resliceFailed(&slice, &SliceService::sliceFailed);
  slice.startSlice(QStringLiteral("reslice_second"));
  QTRY_VERIFY_WITH_TIMEOUT(resliceFinished.count() > 0 || resliceFailed.count() > 0, 120000);
  E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("reslice second"), resliceFinished, resliceFailed);
  QTRY_VERIFY_WITH_TIMEOUT(preview.gcodePreviewData().startsWith("GCV1"), 5000);

  const QByteArray secondPayload = preview.gcodePreviewData();
  QVERIFY2(secondPayload != firstPayload,
           "reslice must rebuild gcodePreviewData with different bytes after a setting invalidation");
  QVERIFY2(preview.layerCount() > 0,
           qPrintable(QStringLiteral("resliced preview layerCount must be > 0, got %1").arg(preview.layerCount())));
  QVERIFY2(preview.moveCount() > 0,
           qPrintable(QStringLiteral("resliced preview moveCount must be > 0, got %1").arg(preview.moveCount())));

  if (QFileInfo::exists(firstOutput))
    QFile::remove(firstOutput);
  const QString secondOutput = slice.outputPath();
  if (QFileInfo::exists(secondOutput))
    QFile::remove(secondOutput);
}

// Phase 55 (GCODE-05): exporting G-code while Preview is visible must leave
// gcodePreviewData intact (the export path must not touch the live payload).
void E2EWorkflowTests::exportWhilePreviewVisibleLeavesGcodePreviewDataIntact()
{
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  EditorViewModel editor(&project, &slice);

  QVERIFY2(editor.loadFile(kStlPath), "import through EditorViewModel should start");
  QSignalSpy loadSpy(&project, &ProjectService::loadFinished);
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);

  QSignalSpy finishedSpy(&slice, &SliceService::sliceFinished);
  QSignalSpy failedSpy(&slice, &SliceService::sliceFailed);
  applyMinimalPrinterConfig(slice, project);
  ensureModelOnBed(project);
  editor.requestSlice();
  QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() > 0 || failedSpy.count() > 0, 120000);
  E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("export-stability seed slice"),
                              finishedSpy, failedSpy);
  QTRY_VERIFY_WITH_TIMEOUT(preview.gcodePreviewData().startsWith("GCV1"), 5000);

  const QByteArray beforeExport = preview.gcodePreviewData();
  QVERIFY2(beforeExport.size() > 8, "seeded preview must hold a GCV1 payload before export");

  // Export to a temp path while the preview payload is live.
  QTemporaryDir exportDir(QDir::tempPath() + QStringLiteral("/owzx_55_04_export_XXXXXX"));
  QVERIFY2(exportDir.isValid(), "temporary export directory should be available");
  const QString exportPath = exportDir.filePath(QStringLiteral("preview_visible_export.gcode"));
  QVERIFY2(editor.requestExportGCode(exportPath),
           "current-plate export should succeed while Preview is visible");
  // Phase 239 (ENGN-03): the export copy is async; wait for the commit.
  QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(exportPath), 30000);

  const QByteArray afterExport = preview.gcodePreviewData();
  QVERIFY2(afterExport == beforeExport,
           "exporting while Preview is visible must leave gcodePreviewData byte-for-byte intact");

  const QString seedOutput = slice.outputPath();
  if (QFileInfo::exists(seedOutput))
    QFile::remove(seedOutput);
}

// Phase 55 (GCODE-05): switching between the Prepare and Preview pages must
// preserve gcodePreviewData (the original disappearing-preview bug class).
// Follows the test_backend_switches_to_preview_after_slice wiring.
void E2EWorkflowTests::pageSwitchPreparePreviewPreservesGcodePreviewData()
{
  BackendContext ctx;
  auto *editor = qobject_cast<EditorViewModel *>(ctx.editorViewModel());
  auto *preview = qobject_cast<PreviewViewModel *>(ctx.previewViewModel());
  QVERIFY(editor);
  QVERIFY(preview);

  QVERIFY2(editor->loadFile(kStlPath), "import through EditorViewModel should start");
  QTRY_VERIFY_WITH_TIMEOUT(editor->modelCount() >= 1, 10000);
  QVERIFY2(editor->canRequestSlice(),
           qPrintable(QStringLiteral("editor should be slice-ready: %1").arg(editor->sliceActionHint())));

  // Q12: prerequisites were probed in initTestCase; FAIL with the slice
  // reason instead of the old dead-code QSKIP (QTRY_VERIFY already returns
  // from the test on timeout, so the old skip could never be reached).
  const auto *ctxSlice = qobject_cast<SliceService *>(ctx.sliceService());
  QVERIFY(ctxSlice);
  QSignalSpy ctxFailedSpy(ctxSlice, &SliceService::sliceFailed);
  QVERIFY(ctxFailedSpy.isValid());

  editor->requestSlice();
  QTRY_VERIFY_WITH_TIMEOUT(editor->hasSliceResult() || ctxFailedSpy.count() > 0, 120000);
  QVERIFY2(editor->hasSliceResult(),
           qPrintable(QStringLiteral("live slice must produce a result when slicing "
                                     "prerequisites are present (page-switch seed), "
                                     "failed: %1")
                          .arg(ctxFailedSpy.isEmpty()
                                   ? QStringLiteral("no failure reason emitted")
                                   : ctxFailedSpy.first().at(0).toString())));
  QTRY_VERIFY_WITH_TIMEOUT(preview->gcodePreviewData().startsWith("GCV1"), 5000);

  const QByteArray capturedPayload = preview->gcodePreviewData();
  QVERIFY2(capturedPayload.size() > 8, "seeded preview must hold a GCV1 payload before page switch");

  // Simulate the Prepare -> Preview -> Prepare page switch via BackendContext.
  // These setters drive currentPage + viewMode; they must not touch the payload.
  ctx.setCurrentPage(static_cast<int>(BackendContext::TabPosition::tp3DEditor));
  ctx.setCurrentPage(static_cast<int>(BackendContext::TabPosition::tpPreview));
  ctx.setCurrentPage(static_cast<int>(BackendContext::TabPosition::tp3DEditor));

  const QByteArray afterSwitch = preview->gcodePreviewData();
  QVERIFY2(afterSwitch == capturedPayload,
           "Prepare<->Preview page switch must preserve gcodePreviewData byte-for-byte");

  const QString seedOutput = editor->sliceOutputPath();
  if (QFileInfo::exists(seedOutput))
    QFile::remove(seedOutput);
}

// -- Phase 56-01: Wave 0 RED test scaffolds for SETTINGS-07 --

void E2EWorkflowTests::testSettingsEditInvalidatesSlice()
{
  // SETTINGS-07: editing an option inside a SettingsDialog flows through
  // ConfigOptionModel::setValue -> ConfigViewModel::stateChanged -> (Phase-52
  // connect in BackendContext) -> EditorViewModel::invalidateAllSliceResults +
  // stateChanged. Spy on EditorViewModel::stateChanged to prove the connect
  // fired end-to-end through the real composition root.
  BackendContext ctx;
  auto *editor = qobject_cast<EditorViewModel *>(ctx.editorViewModel());
  auto *config = qobject_cast<ConfigViewModel *>(ctx.configViewModel());
  QVERIFY(editor);
  QVERIFY(config);

  auto *printOpts = qobject_cast<ConfigOptionModel *>(config->printOptions());
  QVERIFY(printOpts);
  QVERIFY2(printOpts->rowCount() > 0, "Print options model is empty");

  // Find a non-readonly row to mutate.
  int row = -1;
  for (int i = 0; i < printOpts->rowCount() && row < 0; ++i)
    if (!printOpts->optReadonly(i)) row = i;
  QVERIFY2(row >= 0, "No non-readonly option available to mutate");

  QSignalSpy editorSpy(editor, &EditorViewModel::stateChanged);
  QVERIFY(editorSpy.isValid());

  const QVariant orig = printOpts->optValue(row);
  QVariant mutated = orig.canConvert<double>() ? QVariant(orig.toDouble() + 0.01)
                                               : QVariant(QStringLiteral("Z_%1").arg(orig.toString()));
  printOpts->setValue(row, mutated);

  QVERIFY2(editorSpy.count() >= 1,
           "Editing an option must fire EditorViewModel::stateChanged via the "
           "Phase-52 configVm->editorVm invalidation connect (SETTINGS-07)");
}

void E2EWorkflowTests::testDirtyOverridesPersistAcrossProjectSaveRestore()
{
  // SETTINGS-07: dirty user overrides are captured by ConfigViewModel::
  // mergedConfigValues() and restored by applyProjectConfig() on a fresh
  // viewmodel (the in-memory capture+restore contract that project save/load
  // relies on). Asserts the ConfigViewModel persistence contract end-to-end.
  PresetService presetService;
  ProjectService projectService;
  ConfigViewModel config(&presetService, &projectService);

  auto *printOpts = qobject_cast<ConfigOptionModel *>(config.printOptions());
  QVERIFY(printOpts);
  QVERIFY2(printOpts->rowCount() > 0, "Print options model is empty");

  int row = -1;
  for (int i = 0; i < printOpts->rowCount() && row < 0; ++i)
    if (!printOpts->optReadonly(i)) row = i;
  QVERIFY2(row >= 0, "No non-readonly option available to mutate");

  const QString key = printOpts->optKey(row);
  const QVariant orig = printOpts->optValue(row);
  const QVariant mutated = orig.canConvert<double>() ? QVariant(orig.toDouble() + 0.01)
                                                     : QVariant(QStringLiteral("P_%1").arg(orig.toString()));
  printOpts->setValue(row, mutated);

  // Capture the dirty override via the public merged-config API.
  const QHash<QString, QVariant> merged = config.mergedConfigValues();
  QVERIFY2(merged.contains(key), "mergedConfigValues() must include the edited key");
  QCOMPARE(merged.value(key), mutated);

  // Restore into a fresh viewmodel and confirm the override survives.
  PresetService presetService2;
  ProjectService projectService2;
  ConfigViewModel config2(&presetService2, &projectService2);
  config2.applyProjectConfig(merged);
  const QHash<QString, QVariant> restored = config2.mergedConfigValues();
  QVERIFY2(restored.contains(key), "Restored config must include the edited key");
  QCOMPARE(restored.value(key), mutated);
}

// === 5.2 batch C (4.3): cross-volume end-to-end behavioral suite ===
//
// Upstream semantics under lock (libslic3r Print::process over a
// multi-volume ModelObject): a NEGATIVE_VOLUME subtracts material, a
// PARAMETER_MODIFIER overrides the region's per-volume config (extruder,
// speeds, infill...), and every volume rides the same 3MF project round
// trip. The suite runs the REAL ProjectService -> cloneCurrentPlateModel ->
// Print::apply/process -> G-code -> PreviewRenderPackage pipeline and
// asserts on extrusion geometry, not source strings.

namespace
{

// Volume type ints mirrored from libslic3r ModelVolumeType (Model.hpp:355):
// MODEL_PART = 0, NEGATIVE_VOLUME = 1, PARAMETER_MODIFIER = 2.
constexpr int kVolumeModelPart = 0;
constexpr int kVolumeNegative = 1;
constexpr int kVolumeModifier = 2;

// The primitive type indices from OWzx::Primitives::Type.
constexpr int kPrimCube = int(OWzx::Primitives::Type::Cube);
constexpr int kPrimCylinder = int(OWzx::Primitives::Type::Cylinder);

// One real slice of the current plate: waits for the worker, parses the
// produced G-code through the real preview builder, and returns the package.
// Never asserts: the caller owns the failure reporting so QVERIFY2's early
// return escapes the test function (the same rule as
// E2E_REQUIRE_SLICE_SUCCEEDED).
struct CrossVolumeSliceRun
{
  bool ok = false;
  QString failReason;
  QString outputPath;
  std::shared_ptr<const OWzx::PreviewRenderPackage> package;
};

CrossVolumeSliceRun crossVolumeRunSlice(SliceService &slice)
{
  CrossVolumeSliceRun run;
  QSignalSpy finished(&slice, &SliceService::sliceFinished);
  QSignalSpy failed(&slice, &SliceService::sliceFailed);
  if (!finished.isValid() || !failed.isValid()) {
    run.failReason = QStringLiteral("slice result spies invalid");
    return run;
  }
  slice.startSlice(QStringLiteral("cross_volume"));
  QElapsedTimer timer;
  timer.start();
  while (finished.count() == 0 && failed.count() == 0 && timer.elapsed() < 180000)
    QTest::qWait(50);
  if (failed.count() > 0) {
    run.failReason = failed.first().at(0).toString();
    return run;
  }
  if (finished.count() == 0) {
    run.failReason = QStringLiteral("slice timed out after 180s");
    return run;
  }
  run.outputPath = slice.outputPath();
  if (run.outputPath.isEmpty() || !QFileInfo::exists(run.outputPath)) {
    run.failReason = QStringLiteral("slice output missing: %1").arg(run.outputPath);
    return run;
  }
  run.package = OWzx::PreviewGeometryBuilder::buildFromGCodeFile(run.outputPath);
  if (!run.package || run.package->layerCount <= 0 || run.package->extrudeMoveCount <= 0) {
    run.failReason = QStringLiteral(
        "preview package empty (layers=%1 extrudes=%2)")
        .arg(run.package ? run.package->layerCount : -1)
        .arg(run.package ? run.package->extrudeMoveCount : -1);
    return run;
  }
  run.ok = true;
  return run;
}

// Wait for ProjectService::loadFile's queued import to finish (the load is
// async; slicing before completion races the model assignment).
void waitImportFinished(ProjectService &project)
{
  QSignalSpy loadSpy(&project, &ProjectService::loadFinished);
  QElapsedTimer timer;
  timer.start();
  while (loadSpy.count() == 0 && timer.elapsed() < 30000)
    QTest::qWait(20);
}

// Local mesh bounding box (min/max) of a volume, read from the REAL
// per-volume ITS (ProjectService::volumeMeshIts -- the same accessor the
// render/raycast path consumes). The primitive mesh frames are not
// documented invariants (its_make_cylinder arrives z-centered, its_make_cube
// arrives bottom-seated), so the volume placement derives from the measured
// frame instead of assuming one.
#ifdef HAS_LIBSLIC3R
struct CrossVolumeMeshFrame
{
  Slic3r::Vec3d min;
  Slic3r::Vec3d max;
  bool valid = false;
};

CrossVolumeMeshFrame crossVolumeVolumeMeshFrame(const ProjectService &project,
                                                int objectIndex, int volumeIndex)
{
  CrossVolumeMeshFrame frame;
  const auto its = project.volumeMeshIts(objectIndex, volumeIndex);
  if (!its || its->vertices.empty())
    return frame;
  frame.min = Slic3r::Vec3d::Zero();
  frame.max = Slic3r::Vec3d::Zero();
  for (const auto &v : its->vertices) {
    const Slic3r::Vec3d p = v.cast<double>();
    frame.min = frame.min.cwiseMin(p);
    frame.max = frame.max.cwiseMax(p);
  }
  frame.valid = true;
  return frame;
}
#endif

// Persist the in-memory project through a real .3mf save + reload on the
// SAME service: the round trip is the production path that stamps
// sourceFilePath (startSlice refuses to run without one), and it doubles as
// a persistence gate in front of every slice below.
bool persistThroughProjectFile(ProjectService &project, const QString &stem)
{
  const QString path = QDir::tempPath()
      + QStringLiteral("/owzx_%1_%2.3mf").arg(stem,
                                             QString::number(QCoreApplication::applicationPid()));
  if (!project.saveProject(path))
    return false;
  // loadProject parses on a worker; the file must outlive the parse.
  QSignalSpy loadSpy(&project, &ProjectService::loadFinished);
  if (!loadSpy.isValid())
    return false;
  if (!project.loadProject(path)) {
    QFile::remove(path);
    return false;
  }
  QElapsedTimer timer;
  timer.start();
  while (loadSpy.count() == 0 && timer.elapsed() < 30000)
    QTest::qWait(20);
  QFile::remove(path);
  return loadSpy.count() > 0 && loadSpy.first().at(0).toBool();
}

// Total extruded filament length (mm) across every extruder -- the real
// G-code processor's accumulation, not an estimate.
double crossVolumeTotalFilament(const OWzx::PreviewRenderPackage &package)
{
  double total = 0.0;
  for (auto it = package.extruderUsedLength.cbegin();
       it != package.extruderUsedLength.cend(); ++it)
    total += it.value();
  return total;
}

// Extruded length per layer, mm (sum of the segment lengths of every
// extrusion move) -- the reslice fingerprint.
QMap<int, double> crossVolumeLayerExtrusionFingerprint(
    const OWzx::PreviewRenderPackage &package)
{
  QMap<int, double> perLayer;
  for (const OWzx::PreviewSegment &seg : package.segments) {
    if (seg.kind != OWzx::PreviewKindExtrude)
      continue;
    const double dx = double(seg.x2) - double(seg.x1);
    const double dy = double(seg.y2) - double(seg.y1);
    const double dz = double(seg.z2) - double(seg.z1);
    perLayer[int(seg.layer)] += std::sqrt(dx * dx + dy * dy + dz * dz);
  }
  return perLayer;
}

// A minimal two-extruder printer config: two nozzles plus the per-slot
// filament values the SliceConfigBuilder appends into the per-extruder
// vector options (upstream full_fff_config with two filament slots).
void crossVolumeApplyTwoExtruderConfig(SliceService &slice)
{
  slice.setBedShape({QPointF(0, 0), QPointF(220, 0), QPointF(220, 220),
                     QPointF(0, 220)});
  QHash<QString, QVariant> cfg;
  cfg.insert(QStringLiteral("printable_height"), 250.0);
  cfg.insert(QStringLiteral("nozzle_diameter"), QVariantList{0.4, 0.4});
  // flush_volumes_matrix must be filament_count^2 (GCode.cpp
  // append_full_config check): a 2x2 purge table for the two filaments.
  cfg.insert(QStringLiteral("flush_volumes_matrix"),
             QVariantList{0.0, 280.0, 280.0, 0.0});
  slice.setMergedPresetConfig(cfg);

  QHash<QString, QVariant> slot;
  slot.insert(QStringLiteral("filament_diameter"), 1.75);
  slot.insert(QStringLiteral("filament_type"), QStringLiteral("PLA"));
  slot.insert(QStringLiteral("nozzle_temperature"), 220.0);
  slice.setFilamentSlots(QStringList{QStringLiteral("Slot A"), QStringLiteral("Slot B")},
                         QList<QHash<QString, QVariant>>{slot, slot},
                         QStringList{QStringLiteral("#FF4000"), QStringLiteral("#40FF40")});
}

} // namespace

// Baseline cube vs. the same cube with a NEGATIVE_VOLUME cylinder drilled
// straight through its center: the slice is strictly smaller AND the core
// the drill removed carries zero extrusion points on every layer.
void E2EWorkflowTests::crossVolumeSliceNegativeSubtractsMaterial()
{
  if (const QString envProblem = sliceEnvironmentProblem(); !envProblem.isEmpty()) {
    noteEnvironmentSkip(QStringLiteral("crossVolumeSliceNegativeSubtractsMaterial"), envProblem);
    QSKIP(qPrintable(QStringLiteral("E2E slicing prerequisites missing: %1").arg(envProblem)));
  }

  // -- Baseline: one solid 20mm cube (the committed OBJ fixture -- the
  // import path stamps sourceFilePath, which startSlice requires).
  ProjectService baselineProject;
  SliceService baselineSlice(&baselineProject);
  QVERIFY(baselineProject.loadFile(kObjPath));
  waitImportFinished(baselineProject);
  applyMinimalPrinterConfig(baselineSlice, baselineProject);
  const CrossVolumeSliceRun base = crossVolumeRunSlice(baselineSlice);
  QVERIFY2(base.ok, qPrintable(QStringLiteral("baseline slice failed: %1").arg(base.failReason)));
  const double baselineFilament = crossVolumeTotalFilament(*base.package);
  QVERIFY2(baselineFilament > 0.0, "baseline must extrude material");

  // -- Cut: the same cube + a NEGATIVE 12x30x30 slab through the front-left
  // half (world x < 108 removes ~40% of the volume, so the strict
  // filament comparison cannot be outweighed by hole-wall costs).
  // setVolumePosition writes the volume offset in the OBJECT frame
  // (Qt x/y/z -> slic3r offset (x, -z, y)); the offset derives from the
  // MEASURED primitive mesh frame (its_make_cylinder arrives z-centered,
  // its_make_cube bottom-seated -- no assumed convention).
  ProjectService project;
  SliceService slice(&project);
  QVERIFY(project.loadFile(kObjPath));
  waitImportFinished(project);
  QCOMPARE(project.objectVolumeCount(0), 1);
  QVERIFY(project.addPrimitive(0, kPrimCube, kVolumeNegative,
                               std::vector<double>{12.0, 30.0, 30.0}));
  QCOMPARE(project.objectVolumeCount(0), 2);
  QCOMPARE(project.objectVolumeType(0, 1), kVolumeNegative);
#ifdef HAS_LIBSLIC3R
  {
    const CrossVolumeMeshFrame frame = crossVolumeVolumeMeshFrame(project, 0, 1);
    QVERIFY(frame.valid);
    // World slab: x [96, 108], y [95, 125], z [0, 30] (covers the cube
    // footprint [100,120]^2 x [0,20] up to x=108).
    const double sx = -4.0 - frame.min.x();
    const double sy = -5.0 - frame.min.y();
    const double sz = -frame.min.z();
    QVERIFY(project.setVolumePosition(0, 1, float(sx), float(sz), float(-sy)));
  }
#else
  QVERIFY(project.setVolumePosition(0, 1, -4.0f, 15.0f, 5.0f));
#endif
  applyMinimalPrinterConfig(slice, project);
  const CrossVolumeSliceRun cut = crossVolumeRunSlice(slice);
  QVERIFY2(cut.ok,
           qPrintable(QStringLiteral("cut slice failed: %1").arg(cut.failReason)));

  // 1) Strictly less material than the solid baseline: the NEGATIVE volume
  // must subtract material from the toolpaths.
  const double cutFilament = crossVolumeTotalFilament(*cut.package);
  QVERIFY2(cutFilament < baselineFilament,
           qPrintable(QStringLiteral("cut filament %1 must be smaller than "
                                     "baseline %2 (the NEGATIVE volume must "
                                     "subtract material)")
                          .arg(cutFilament)
                          .arg(baselineFilament)));

  // 2) The subtracted region carries ZERO extrusion: no extrusion endpoint
  // inside the removed slab clear of its own wall (world x < 107, the slab
  // wall at x=108 minus a wall-width margin).
  qint64 intruders = 0;
  for (const OWzx::PreviewSegment &seg : cut.package->segments) {
    if (seg.kind != OWzx::PreviewKindExtrude)
      continue;
    for (const QPointF p : {QPointF(seg.x1, seg.y1), QPointF(seg.x2, seg.y2)}) {
      if (p.x() < 107.0 && p.y() > 100.5 && p.y() < 119.5 && seg.z1 >= -0.01
          && seg.z1 <= 20.01)
        ++intruders;
    }
  }
  QCOMPARE(intruders, qint64(0));

  // Cleanup.
  if (!base.outputPath.isEmpty())
    QFile::remove(base.outputPath);
  if (!cut.outputPath.isEmpty())
    QFile::remove(cut.outputPath);
}

// An overlapping PARAMETER_MODIFIER with extruder 2 must change the G-code:
// the modifier's per-volume config override reaches Print::process as a
// second region, producing a tool change and real extrusion attributed to
// extruder 2 (unlike a MODEL_PART-only baseline which never tool-changes).
void E2EWorkflowTests::crossVolumeModifierChangesExtruderAndParams()
{
  if (const QString envProblem = sliceEnvironmentProblem(); !envProblem.isEmpty()) {
    noteEnvironmentSkip(QStringLiteral("crossVolumeModifierChangesExtruderAndParams"), envProblem);
    QSKIP(qPrintable(QStringLiteral("E2E slicing prerequisites missing: %1").arg(envProblem)));
  }

  // -- Baseline: solid cube, single extruder, no tool change possible.
  ProjectService baselineProject;
  SliceService baselineSlice(&baselineProject);
  QVERIFY(baselineProject.addPrimitiveToPlate(kPrimCube) >= 0);
  QVERIFY(persistThroughProjectFile(baselineProject, QStringLiteral("xvol_mod_base")));
  applyMinimalPrinterConfig(baselineSlice, baselineProject);
  const CrossVolumeSliceRun base = crossVolumeRunSlice(baselineSlice);
  QVERIFY2(base.ok, qPrintable(QStringLiteral("baseline slice failed: %1").arg(base.failReason)));
  QCOMPARE(base.package->toolChangeCount, 0);

  // -- Modified: cube + an overlapping 10mm PARAMETER_MODIFIER cube seated
  // at the print-object center (object frame (10,10,4) -> Qt (10, 4, -10)
  // through the (x, -z, y) offset mapping). extruder = 2 on the modifier.
  ProjectService project;
  SliceService slice(&project);
  QVERIFY(project.addPrimitiveToPlate(kPrimCube) >= 0);
  QVERIFY(project.addPrimitive(0, kPrimCube, kVolumeModifier,
                               std::vector<double>{10.0, 10.0, 10.0}));
  QCOMPARE(project.objectVolumeType(0, 1), kVolumeModifier);
  // Seat the modifier at world z [4, 14] (inside the 0..20 cube) using the
  // measured mesh frame (Qt y carries the slic3r z offset).
#ifdef HAS_LIBSLIC3R
  {
    const CrossVolumeMeshFrame frame = crossVolumeVolumeMeshFrame(project, 0, 1);
    QVERIFY(frame.valid);
    QVERIFY(project.setVolumePosition(0, 1, 10.0f, float(4.0 - frame.min.z()), -10.0f));
  }
#else
  QVERIFY(project.setVolumePosition(0, 1, 10.0f, 4.0f, -10.0f));
#endif
  QVERIFY(project.setVolumeExtruderId(0, 1, 2));
  QCOMPARE(project.volumeExtruderId(0, 1), 2);
  QVERIFY(persistThroughProjectFile(project, QStringLiteral("xvol_modified")));
  QCOMPARE(project.objectVolumeType(0, 1), kVolumeModifier);
  QCOMPARE(project.volumeExtruderId(0, 1), 2);
  crossVolumeApplyTwoExtruderConfig(slice);
  const CrossVolumeSliceRun modified = crossVolumeRunSlice(slice);
  QVERIFY2(modified.ok,
           qPrintable(QStringLiteral("modified slice failed: %1").arg(modified.failReason)));

  // The modifier's extruder override reaches the G-code: a tool change to
  // extruder 2 exists and extruder 2 carries real extrusion length.
  // (PreviewRenderPackage extruder ids are 0-BASED: extruder 1 -> 0,
  // extruder 2 -> 1.)
  QVERIFY2(modified.package->toolChangeCount > 0,
           qPrintable(QStringLiteral("the modifier must force a tool change, got %1")
                          .arg(modified.package->toolChangeCount)));
  QVERIFY2(modified.package->extruderUsedLength.contains(1)
               && modified.package->extruderUsedLength.value(1) > 0.0,
           qPrintable(QStringLiteral(
                          "extruder 2 must carry real extrusion length, extruders=[%1]")
                          .arg(std::accumulate(
                              modified.package->extruderUsedLength.keyBegin(),
                              modified.package->extruderUsedLength.keyEnd(),
                              QString(),
                              [](const QString &acc, int key) {
                                  return acc.isEmpty()
                                             ? QString::number(key)
                                             : acc + QStringLiteral(",") + QString::number(key);
                              }))));
  // And the modifier must not have silently replaced the whole object:
  // extruder 1 still carries the bulk of the material.
  QVERIFY2(modified.package->extruderUsedLength.value(0, 0.0) > 0.0,
           "extruder 1 must keep printing the base part");

  // The modifier's Z band (world z 4..14mm) is where extruder 2 lives;
  // below it (first layers) only extruder 1 extrudes.
  bool sawExtruder1BelowBand = false;
  bool sawExtruder2InBand = false;
  for (const OWzx::PreviewSegment &seg : modified.package->segments) {
    if (seg.kind != OWzx::PreviewKindExtrude)
      continue;
    if (seg.z1 < 3.0 && seg.extruder_id == 0)
      sawExtruder1BelowBand = true;
    if (seg.z1 > 5.0 && seg.z1 < 13.0 && seg.extruder_id == 1)
      sawExtruder2InBand = true;
  }
  QVERIFY2(sawExtruder1BelowBand,
           "the base part must print below the modifier band with extruder 1");
  QVERIFY2(sawExtruder2InBand,
           "extruder 2 must extrude inside the modifier's Z band");

  // Cleanup.
  if (!base.outputPath.isEmpty())
    QFile::remove(base.outputPath);
  if (!modified.outputPath.isEmpty())
    QFile::remove(modified.outputPath);
}

void E2EWorkflowTests::mixedFilamentSliceResolvesPhysicalTools()
{
  if (const QString envProblem = sliceEnvironmentProblem(); !envProblem.isEmpty()) {
    noteEnvironmentSkip(QStringLiteral("mixedFilamentSliceResolvesPhysicalTools"), envProblem);
    QSKIP(qPrintable(QStringLiteral("E2E slicing prerequisites missing: %1").arg(envProblem)));
  }

  // Both engine paths of ToolOrdering::resolve_mixed_filaments: sublayer
  // splitting (per-layer ratio accumulation) and the disabled branch
  // (simple-fraction snapping / layer alternation).
  for (const bool sublayerEnabled : {true, false}) {
    ProjectService project;
    SliceService slice(&project);
    QVERIFY(project.addPrimitiveToPlate(kPrimCube) >= 0);
    QVERIFY(persistThroughProjectFile(project, QStringLiteral("mixed_b4")));

    // The whole object prints with the virtual mixed slot 3 (1-based),
    // blending physical slots 1+2. The upstream object-extruder selector
    // lists every slot; the engine expands the virtual id at slicing time
    // (PrintApply.cpp:1335 expand_mixed_filaments).
    QVERIFY(project.setVolumeExtruderId(0, 0, 3));
    QCOMPARE(project.volumeExtruderId(0, 0), 3);

    slice.setBedShape({QPointF(0, 0), QPointF(220, 0), QPointF(220, 220),
                       QPointF(0, 220)});
    QHash<QString, QVariant> cfg;
    cfg.insert(QStringLiteral("printable_height"), 250.0);
    cfg.insert(QStringLiteral("nozzle_diameter"), QVariantList{0.4, 0.4});
    // flush_volumes_matrix must be filament_count^2 (GCode.cpp
    // append_full_config check): 3 slots (2 physical + 1 mixed) -> 3x3.
    cfg.insert(QStringLiteral("flush_volumes_matrix"),
               QVariantList{0.0, 280.0, 280.0,
                            280.0, 0.0, 280.0,
                            280.0, 280.0, 0.0});
    cfg.insert(QStringLiteral("enable_mixed_color_sublayer"),
               sublayerEnabled ? 1 : 0);
    slice.setMergedPresetConfig(cfg);

    QHash<QString, QVariant> slot;
    slot.insert(QStringLiteral("filament_diameter"), 1.75);
    slot.insert(QStringLiteral("filament_type"), QStringLiteral("PLA"));
    slot.insert(QStringLiteral("nozzle_temperature"), 220.0);
    // Three slots: two physical + the virtual mix at the tail (upstream
    // mixed slots ride the filament arrays; the mixed slot's preset mirrors
    // component 0's).
    slice.setFilamentSlots(QStringList{QStringLiteral("Slot A"), QStringLiteral("Slot B"),
                                       QStringLiteral("Mixed 1+2")},
                           QList<QHash<QString, QVariant>>{slot, slot, slot},
                           QStringList{QStringLiteral("#FF4000"), QStringLiteral("#40FF40"),
                                       QStringLiteral("#80FF20")});

    // v2.5.3 B4: the 7 project-level mixed keys sized to the 3 slots.
    QHash<QString, QVariant> mixed;
    mixed.insert(QStringLiteral("filament_is_mixed"),
                 QStringList{QStringLiteral("0"), QStringLiteral("0"), QStringLiteral("1")});
    mixed.insert(QStringLiteral("filament_mixed_components"),
                 QStringList{QString(), QString(), QStringLiteral("1,2")});
    mixed.insert(QStringLiteral("filament_mixed_sublayer_ratios"),
                 QStringList{QString(), QString(), QStringLiteral("0.5,0.5")});
    mixed.insert(QStringLiteral("filament_mixed_gradient"),
                 QStringList{QStringLiteral("0"), QStringLiteral("0"), QStringLiteral("0")});
    mixed.insert(QStringLiteral("filament_mixed_gradient_range"),
                 QStringList{QString(), QString(), QString()});
    mixed.insert(QStringLiteral("filament_mixed_gradient_curve"),
                 QStringList{QString(), QString(), QString()});
    mixed.insert(QStringLiteral("filament_mixed_gradient_per_part"),
                 QStringList{QStringLiteral("0"), QStringLiteral("0"), QStringLiteral("0")});
    slice.setMixedFilamentConfig(mixed);

    const CrossVolumeSliceRun run = crossVolumeRunSlice(slice);
    QVERIFY2(run.ok,
             qPrintable(QStringLiteral("sublayer=%1 slice failed: %2")
                            .arg(sublayerEnabled).arg(run.failReason)));

    // The virtual slot resolved to physical tools: tool changes exist and
    // BOTH physical extruders carry real extrusion length (sublayer mode
    // alternates within layers; the disabled branch alternates across
    // layers -- either way both extruders print).
    QVERIFY2(run.package->toolChangeCount > 0,
             qPrintable(QStringLiteral("sublayer=%1 must produce tool changes, got %2")
                            .arg(sublayerEnabled).arg(run.package->toolChangeCount)));
    QVERIFY2(run.package->extruderUsedLength.value(0, 0.0) > 0.0,
             "physical extruder 1 (T0) must extrude");
    QVERIFY2(run.package->extruderUsedLength.value(1, 0.0) > 0.0,
             "physical extruder 2 (T1) must extrude");

    // The virtual slot id (0-based 2) never appears as a tool in the parsed
    // paths: PreviewRenderPackage resolves colours by physical extruder id,
    // so a leaked virtual id would index a nonexistent colour.
    for (const OWzx::PreviewSegment &seg : run.package->segments) {
      QVERIFY2(seg.extruder_id < 2,
               qPrintable(QStringLiteral("virtual mixed slot leaked as tool %1")
                              .arg(seg.extruder_id)));
    }

    // The extractor surfaces the engine's used_mixed_filaments (upstream
    // PartPlate.cpp:8592-8607 plate metadata source): the mixed slot the
    // object printed with (0-based 2) is recorded on the plate.
    QTRY_VERIFY_WITH_TIMEOUT(!slice.plateSliceInfos().isEmpty(), 10000);
    const QMap<int, OWzx::PlateSliceExportInfo> infoByPlate = slice.plateSliceInfos();
    bool sawUsedMixed = false;
    for (auto it = infoByPlate.cbegin(); it != infoByPlate.cend(); ++it) {
      if (it->usedMixedFilaments.contains(2))
        sawUsedMixed = true;
    }
    QVERIFY2(sawUsedMixed,
             "used_mixed_filaments must record the virtual slot the object printed with");

    if (!run.outputPath.isEmpty())
      QFile::remove(run.outputPath);
  }
}

namespace
{
struct MixedSliceSetup
{
  QHash<QString, QVariant> process{
      {"printable_height", 250.0}, {"nozzle_diameter", QVariantList{0.4}},
      {"single_extruder_multi_material", true}, {"enable_mixed_color_sublayer", true},
      {"enable_prime_tower", false}, {"enable_arc_fitting", false}, {"skirt_loops", 0},
      {"use_relative_e_distances", true}, {"layer_height", 0.10}, {"initial_layer_print_height", 0.20},
      {"min_layer_height", QVariantList{0.04}}};
  QString components = "1,2";
  QString ratios = "0.9,0.1";
  QString curve;
  QString range;
  QString secondMaterial = "PLA";
  bool perPart = false;
  int physical = 2;

  QHash<QString, QVariant> recipe() const
  {
    const auto column = [&](const QString &value, const QString &empty = {}) {
      QStringList result(physical, empty);
      result.append(value);
      return result;
    };
    return {{"filament_is_mixed", column("1", "0")},
            {"filament_mixed_components", column(components)},
            {"filament_mixed_sublayer_ratios", column(ratios)},
            {"filament_mixed_gradient", column(curve.isEmpty() && range.isEmpty() ? "0" : "1", "0")},
            {"filament_mixed_gradient_curve", column(curve)},
            {"filament_mixed_gradient_range", column(range)},
            {"filament_mixed_gradient_per_part", column(perPart ? "1" : "0", "0")}};
  }

  void apply(SliceService &slice) const
  {
    slice.setBedShape({{0, 0}, {220, 0}, {220, 220}, {0, 220}});
    auto merged = process;
    QVariantList matrix;
    for (int from = 0; from <= physical; ++from)
      for (int to = 0; to <= physical; ++to)
        matrix.append(from == to ? 0. : 280.);
    merged["flush_volumes_matrix"] = matrix;
    slice.setMergedPresetConfig(merged);
    QStringList names;
    QStringList colours{"#F03020", "#30F020", "#2030F0", "#777777"};
    QList<QHash<QString, QVariant>> values;
    for (int i = 0; i <= physical; ++i) {
      names.append(QStringLiteral("Mix test %1").arg(i + 1));
      values.append(QHash<QString, QVariant>{{"filament_diameter", 1.75},
          {"filament_type", i == 1 ? secondMaterial : QStringLiteral("PLA")}, {"nozzle_temperature", 220}});
    }
    slice.setFilamentSlots(names, values, colours.mid(0, physical + 1));
    slice.setMixedFilamentConfig(recipe());
  }
};

bool loadMixedCube(ProjectService &project, int virtualId = 3)
{
  QSignalSpy loaded(&project, &ProjectService::loadFinished);
  if (!project.loadFile(kObjPath) || (loaded.isEmpty() && !loaded.wait(10000)) || !loaded.first().first().toBool())
    return false;
  // Shorten the 20 mm cube to 2 mm, keeping the original bottom on the bed.
  const auto pos = project.objectPosition(0);
  return project.setObjectScale(0, 1, 1, 0.1f)
      && project.setObjectPosition(0, pos.x(), pos.y() * 0.1f, pos.z())
      && project.setVolumeExtruderId(0, 0, virtualId);
}

// Read deposited filament per physical tool and actual Z (micrometers).
// Travel, lifts, retractions and stationary primes are not deposition.
struct MixedDeposits
{
  QMap<int, QMap<int, double>> atZ;
  QList<int> depositionOrder;
  QSet<int> tools;
  int pauses = 0;
  bool read(const QString &path, double minX = -std::numeric_limits<double>::infinity(),
            double maxX = std::numeric_limits<double>::infinity())
  {
    Slic3r::GCodeConfig cfg;
    cfg.use_relative_e_distances.value = true;
    Slic3r::GCodeReader reader;
    reader.apply_config(cfg);
    int tool = 0;
    return reader.parse_file(path.toStdString(), [&](Slic3r::GCodeReader &state,
                                                    const Slic3r::GCodeReader::GCodeLine &line) {
      const auto cmd = line.cmd();
      if (cmd.size() > 1 && cmd.front() == 'T') {
        bool ok = false;
        const int id = QByteArrayView(cmd.data() + 1, qsizetype(cmd.size() - 1)).toInt(&ok);
        if (ok) {
          tool = id;
          tools.insert(tool);
        }
      }
      if (line.cmd_is("M600"))
        ++pauses;
      if (line.extruding(state) && line.dist_XY(state) > 0. && line.new_X(state) >= minX && line.new_X(state) < maxX) {
        const int z = qRound(1000. * line.new_Z(state));
        if (depositionOrder.isEmpty() || depositionOrder.last() != z)
          depositionOrder.append(z);
        atZ[z][tool] += line.dist_E(state);
      }
    });
  }
};
} // namespace

void E2EWorkflowTests::mixedSublayerSettingsRoundTrip()
{
  ScopedTestProfile profile;
  QVERIFY(profile.isValid());
  const QString key = QStringLiteral("mixed_color_min_sublayer_height");
  const QString custom = QStringLiteral("Mixed sublayers 30 microns");
  const auto defaults = OWzx::SliceConfigBuilder::buildSlicePrintConfig({});
  QCOMPARE(defaults.opt_float(key.toStdString()), 0.02);
  {
    PresetService writer;
    QVERIFY(writer.deriveUserPresetFrom(writer.selectedPresetForCategory(PresetService::PrintCat),
                                        custom, {{key, 0.03}, {"enable_mixed_color_sublayer", true}}));
    QVERIFY(writer.setSelectedPresetForCategory(PresetService::PrintCat, custom));
  }
  PresetService restored;
  QCOMPARE(restored.presetValue(custom, key).toDouble(), 0.03);
  ProjectService project;
  ConfigViewModel config(&restored, &project);
  auto *options = qobject_cast<ConfigOptionModel *>(config.printOptions());
  QVERIFY(options);
  const int row = options->indexOfKey(key);
  QVERIFY(row >= 0);
  QCOMPARE(options->optValue(row).toDouble(), 0.03);
  options->setValue(row, 0.0);
  const auto overlay = config.projectPresetConfigOverlay();
  QVERIFY(overlay.contains(key));
  QCOMPARE(overlay.value(key).toDouble(), 0.);
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.filePath("minimum.3mf");
  QSignalSpy loaded(&project, &ProjectService::loadFinished);
  QVERIFY(project.loadFile(kObjPath));
  QTRY_VERIFY_WITH_TIMEOUT(!loaded.isEmpty(), 10000);
  QVERIFY(loaded.first().first().toBool());
  project.setProjectConfigOverlay(overlay);
  QVERIFY2(project.saveProject(path), qPrintable(project.lastError()));
  ProjectService reopened;
  QSignalSpy finished(&reopened, &ProjectService::loadFinished);
  QVERIFY(reopened.loadFile(path));
  QTRY_VERIFY_WITH_TIMEOUT(!finished.isEmpty(), 10000);
  QVERIFY(finished.first().first().toBool());
  const auto selection = reopened.takeProjectPresetSelection();
  QVERIFY(selection.contains(key));
  ConfigViewModel reloaded(&restored, &reopened);
  reloaded.applyProjectConfig(QHash<QString, QVariant>(selection.cbegin(), selection.cend()));
  const auto merged = reloaded.mergedConfigValues();
  QVERIFY(merged.contains(key));
  QCOMPARE(merged.value(key).toDouble(), 0.);
  QCOMPARE(restored.presetValue(custom, key).toDouble(), 0.03);

  // The UI uses this same engine projection in recipe order, before tool sorting.
  const auto adjusted = Slic3r::mixed_sublayer_heights({1., 3., 6.}, 0.1, 0.02);
  QCOMPARE(adjusted.size(), size_t(3));
  QCOMPARE(adjusted[0], 0.02);
  QCOMPARE(adjusted[1] / adjusted[2], 0.5);
  QCOMPARE(std::accumulate(adjusted.begin(), adjusted.end(), 0.), 0.1);
  const auto cascade = Slic3r::mixed_sublayer_heights({1., 20., 79.}, 0.1, 0.02);
  QCOMPARE(cascade.size(), size_t(3));
  QCOMPARE(cascade[0], 0.02);
  QCOMPARE(cascade[1], 0.02);
  QCOMPARE(cascade[2], 0.06);
  QVERIFY(Slic3r::mixed_sublayer_heights({1., 1., 1.}, 0.05, 0.02).empty());
  QCOMPARE(Slic3r::mixed_sublayer_heights({1., 1., 1.}, 0.06f, 0.02).size(), size_t(3));
  QVERIFY(Slic3r::mixed_sublayer_heights({1., 1.}, 0.1, -0.01).empty());
  QVERIFY(Slic3r::mixed_sublayer_heights({1., std::numeric_limits<double>::infinity()}, 0.1, 0.02).empty());
}

void E2EWorkflowTests::mixedSublayerDeposits_data()
{
  QTest::addColumn<double>("layer");
  QTest::addColumn<QString>("ratios");
  QTest::addColumn<QString>("components");
  QTest::addColumn<double>("minimum");
  QTest::addColumn<QString>("gradient");
  QTest::addColumn<QList<int>>("microns");
  QTest::newRow("60-40") << 0.2 << QString("60,40") << QString("1,2") << -1. << QString() << QList<int>{120, 80};
  QTest::newRow("default-floor") << 0.1 << QString("90,10") << QString("1,2") << -1. << QString() << QList<int>{80, 20};
  QTest::newRow("zero-disabled") << 0.1 << QString("90,10") << QString("1,2") << 0. << QString() << QList<int>{90, 10};
  QTest::newRow("reversed") << 0.1 << QString("90,10") << QString("2,1") << 0.03 << QString() << QList<int>{30, 70};
  QTest::newRow("three") << 0.1 << QString("70,20,10") << QString("1,2,3") << 0.02 << QString() << QList<int>{60, 20, 20};
  QTest::newRow("linear") << 0.1 << QString("50,50") << QString("1,2") << 0.02 << QString("0.10,0.90") << QList<int>{20, 80};
  QTest::newRow("curve") << 0.1 << QString("50,50") << QString("2,1") << 0.02 << QString("0,0.1|1,0.9") << QList<int>{80, 20};
  QTest::newRow("whole-layers") << 0.2 << QString("60,40") << QString("1,2") << 0.2 << QString() << QList<int>{200};
}

void E2EWorkflowTests::mixedSublayerDeposits()
{
  QFETCH(double, layer);
  QFETCH(QString, ratios);
  QFETCH(QString, components);
  QFETCH(double, minimum);
  QFETCH(QString, gradient);
  QFETCH(QList<int>, microns);
  ProjectService project;
  SliceService slice(&project);
  MixedSliceSetup setup;
  setup.components = components;
  setup.ratios = ratios;
  setup.physical = int(components.count(',')) + 1;
  setup.process["layer_height"] = layer;
  setup.process["enable_mixed_color_sublayer"] = microns.size() > 1;
  if (minimum >= 0.)
    setup.process["mixed_color_min_sublayer_height"] = minimum;
  if (gradient.contains('|'))
    setup.curve = gradient;
  else
    setup.range = gradient;
  QVERIFY(loadMixedCube(project, setup.physical + 1));
  setup.apply(slice);
  const auto run = crossVolumeRunSlice(slice);
  QVERIFY2(run.ok, qPrintable(run.failReason));
  MixedDeposits deposits;
  QVERIFY(deposits.read(run.outputPath));
  QVERIFY(!deposits.atZ.isEmpty());
  QCOMPARE(deposits.atZ.firstKey(), 200);
  QCOMPARE(deposits.atZ.first().size(), 1);
  QVERIFY(!deposits.tools.isEmpty());
  for (int tool : deposits.tools)
    QVERIFY(tool >= 0 && tool < setup.physical);
  for (const auto &byTool : std::as_const(deposits.atZ))
    for (int tool : byTool.keys())
      QVERIFY(tool >= 0 && tool < setup.physical);
  if (microns.size() == 1) {
    int z = 0;
    for (auto it = deposits.atZ.cbegin(); it != deposits.atZ.cend(); ++it) {
      z += 200;
      QCOMPARE(it.key(), z);
      QCOMPARE(it->size(), 1);
    }
    QVERIFY(deposits.atZ.value(200).contains(0));
    QVERIFY(deposits.atZ.value(400).contains(1));
    return;
  }

  // The second layer is identical geometry for every component. Check the
  // physical Z planes AND the share of total deposited E, independent of tags.
  int z = 200;
  double total = 0.;
  QList<double> lengths;
  for (int tool = 0; tool < microns.size(); ++tool) {
    z += microns.at(tool);
    QCOMPARE(deposits.atZ.value(z).keys(), QList<int>{tool});
    const double e = deposits.atZ.value(z).value(tool);
    QVERIFY(e > 0.);
    total += e;
    lengths.append(e);
  }
  QCOMPARE(z, 200 + qRound(layer * 1000));
  QCOMPARE(std::distance(deposits.atZ.cbegin(), deposits.atZ.constFind(z)), microns.size());
  for (int i = 0; i < lengths.size(); ++i)
    QVERIFY(std::abs(lengths.at(i) / total - microns.at(i) / (layer * 1000.)) < 0.005);
}

void E2EWorkflowTests::mixedSublayerInterleavedObjects()
{
  ProjectService project;
  SliceService slice(&project);
  QVERIFY(loadMixedCube(project));
  const auto y = project.objectPosition(0).y();
  QVERIFY(project.setObjectPosition(0, 60, y, -100));
  const int other = project.duplicateObject(0);
  QVERIFY(other >= 0);
  project.setObjectPlateForIndex(other, 0);
  QVERIFY(project.setObjectPosition(other, 150, y, -100));
  QVERIFY(project.setScopedOptionValue(other, -1, "layer_height", 0.1));
  MixedSliceSetup setup;
  setup.process["layer_height"] = 0.2;
  setup.apply(slice);
  const auto run = crossVolumeRunSlice(slice);
  QVERIFY2(run.ok, qPrintable(run.failReason));
  MixedDeposits coarse, fine;
  QVERIFY(coarse.read(run.outputPath, 0., 110.));
  QVERIFY(fine.read(run.outputPath, 110., 220.));
  // Both objects reach 0.40, but only the fine object passed through 0.30.
  // Applying the limit to the slot-wide delta would give both objects a
  // 4:1 flow ratio, even though their bottom passes happen to share Z=0.38.
  QCOMPARE(coarse.atZ.keys().mid(0, 3), (QList<int>{200, 380, 400}));
  QCOMPARE(fine.atZ.keys().mid(0, 5), (QList<int>{200, 280, 300, 380, 400}));
  const auto ratio = [](const MixedDeposits &d) { return d.atZ.value(380).value(0) / d.atZ.value(400).value(1); };
  QVERIFY(std::abs(ratio(coarse) - 9.) < 0.1);
  QVERIFY(std::abs(ratio(fine) - 4.) < 0.1);

  // Use an asymmetric sampled gradient so that applying the limit only
  // before the object override or reusing the global Z delta is observable.
  setup.ratios = "0.5,0.5";
  setup.curve = "0,0.9|0.3,0.9|1,0.1";
  setup.apply(slice);
  const auto gradient = crossVolumeRunSlice(slice);
  QVERIFY2(gradient.ok, qPrintable(gradient.failReason));
  MixedDeposits a, b;
  QVERIFY(a.read(gradient.outputPath, 0., 110.));
  QVERIFY(b.read(gradient.outputPath, 110., 220.));
  QVERIFY(std::abs(ratio(a) - 9.) < 0.1);
  QVERIFY(std::abs(ratio(b) - 4.) < 0.1);

  // The by-object export builds fresh orderings. Verify the actual return
  // to first-layer Z after a complete object and the same two flow ratios.
  QVERIFY(project.setPlatePrintSequence(0, 2));
  const auto sequential = crossVolumeRunSlice(slice);
  QVERIFY2(sequential.ok, qPrintable(sequential.failReason));
  MixedDeposits ordered, first, second;
  QVERIFY(ordered.read(sequential.outputPath));
  QCOMPARE(ordered.depositionOrder.count(200), 2);
  const auto restart = ordered.depositionOrder.lastIndexOf(200);
  QCOMPARE(ordered.depositionOrder.at(restart - 1), 2000);
  QVERIFY(first.read(sequential.outputPath, 0., 110.));
  QVERIFY(second.read(sequential.outputPath, 110., 220.));
  QCOMPARE(first.atZ.value(200).size(), 1);
  QCOMPARE(second.atZ.value(200).size(), 1);
  QVERIFY(std::abs(ratio(first) - 9.) < 0.1);
  QVERIFY(std::abs(ratio(second) - 4.) < 0.1);
}

void E2EWorkflowTests::mixedSublayerPerPartAndVariableHeight()
{
  ProjectService project;
  SliceService slice(&project);
  QVERIFY(loadMixedCube(project));
  const auto y = project.objectPosition(0).y();
  QVERIFY(project.setObjectPosition(0, 70, y, -100));
  // Add Part cancels the instance scale on the inserted mesh. Request
  // the final height in bed coordinates and keep its on-bed placement.
  QVERIFY(project.addPrimitive(0, kPrimCube, kVolumeModelPart, std::vector<double>{12., 12., 1.}));
  const auto *object = project.rawModel()->objects[0];
  const auto *part = object->volumes[1];
  const auto offset = part->get_offset();
  QVERIFY(project.setVolumePosition(0, 1, 70.f, float(offset.z()), float(-offset.y())));
  const auto bounds = part->mesh().transformed_bounding_box(object->instances[0]->get_matrix() * part->get_matrix());
  QVERIFY(bounds.min.x() > 110. && bounds.max.x() < 220.);
  QVERIFY(std::abs(bounds.min.z()) < 1e-5 && std::abs(bounds.max.z() - 1.) < 1e-5);
  QVERIFY(project.setVolumeExtruderId(0, 1, 3));
  MixedSliceSetup setup;
  setup.ratios = "50,50";
  setup.range = "0.10,0.90";
  setup.perPart = true;
  setup.apply(slice);
  const auto gradient = crossVolumeRunSlice(slice);
  QVERIFY2(gradient.ok, qPrintable(gradient.failReason));
  MixedDeposits tall, shortPart;
  QVERIFY(tall.read(gradient.outputPath, 0., 110.));
  QVERIFY(shortPart.read(gradient.outputPath, 110., 220.));
  QCOMPARE(tall.atZ.keys().mid(0, 3), (QList<int>{200, 220, 300}));
  QCOMPARE(shortPart.atZ.keys().mid(0, 3), (QList<int>{200, 220, 300}));
  // At Z=0.6 the fourth split is sampled at 3.5/18 and 3.5/8.
  QCOMPARE(shortPart.atZ.lastKey(), 1000);
  QVERIFY(tall.atZ.value(526).value(0) > 0.);
  QVERIFY(shortPart.atZ.value(545).value(0) > 0.);
  QVERIFY(tall.atZ.value(600).value(1) > 0.);
  QVERIFY(shortPart.atZ.value(600).value(1) > 0.);

  setup.range.clear();
  setup.perPart = false;
  setup.ratios = "90,10";
  setup.process["layer_height"] = 0.2;
  QVERIFY(project.addObjectLayerRange(0, 0.4, 1.2));
  QVERIFY(project.setLayerRangeValue(0, 0, "layer_height", 0.1));
  setup.apply(slice);
  const auto variable = crossVolumeRunSlice(slice);
  QVERIFY2(variable.ok, qPrintable(variable.failReason));
  MixedDeposits actual;
  QVERIFY(actual.read(variable.outputPath, 0., 110.));
  QCOMPARE(actual.atZ.keys().mid(0, 7), (QList<int>{200, 380, 400, 480, 500, 580, 600}));
}

void E2EWorkflowTests::randomInfillRotationReplaysLayerOrder()
{
#ifndef HAS_LIBSLIC3R
  QSKIP("Requires libslic3r");
#else
  using namespace Slic3r;
  Model model;
  model.add_object("Rotation template cube", "", make_cube(20., 20., 2.))->add_instance();
  Print print;
  auto config = DynamicPrintConfig::full_print_config();
  config.set_key_value("raft_layers", new ConfigOptionInt(0));
  print.apply(model, config);
  QCOMPARE(print.objects().size(), size_t(1));
  auto *object = print.get_object(0);
  object->clear_layers();
  constexpr int firstLayerId = 8;
  for (int i = 0; i < 4; ++i)
    object->add_layer(firstLayerId + i, 0.25, (i + 1) * 0.25, (i + 0.5) * 0.25);

  // The first two layers use the full-range random joint. The other two
  // apply random jitter to a linear turn that starts at 90 degrees.
  const std::string rotationTemplate = "+90~2,+90^2";
  const double expectedDegrees[] = {
    90. * 41. / 32767.,
    90. * 18467. / 32767.,
    90. + 90. * 6334. / 32767.,
    135. + 90. * 26500. / 32767.
  };
  for (const int i : {3, 1, 0, 2, 1, 3}) {
    const double radians = calculate_infill_rotation_angle(object, firstLayerId + i, 0., rotationTemplate);
    QVERIFY(std::abs(radians - expectedDegrees[i] * (PI / 180.)) < 1e-12);
  }
#endif
}

void E2EWorkflowTests::meshEdgeIdsMatchOriginalPairing()
{
#ifndef HAS_LIBSLIC3R
  QSKIP("Requires libslic3r");
#else
  using namespace Slic3r;
  // The all-true mask still uses the original global edge sort. Check
  // exact IDs, including open edges, across different task schedules.
  const auto check = [](const indexed_triangle_set &mesh) {
    const auto expected = its_face_edge_ids(mesh, std::vector<bool>(mesh.indices.size(), true));
    for (int threads : {1, 4}) {
      tbb::global_control limit(tbb::global_control::max_allowed_parallelism, threads);
      const auto actual = its_face_edge_ids(mesh);
      QCOMPARE(actual.size(), expected.size());
      for (size_t face = 0; face < actual.size(); ++face)
        for (int side = 0; side < 3; ++side)
          if (actual[face][side] != expected[face][side])
            QFAIL(qPrintable(QString("Face %1 side %2 with %3 threads: got %4, expected %5")
                             .arg(face).arg(side).arg(threads)
                             .arg(actual[face][side]).arg(expected[face][side])));
    }
  };

  indexed_triangle_set mesh;
  check(mesh);
  // Cross the small-mesh cutoff and the first source stripe boundary.
  // All spokes share vertex zero, concentrating the work in one row.
  for (int sides : {2047, 2048, 2049, 8192, 8193}) {
    indexed_triangle_set fan;
    fan.vertices.emplace_back(0.f, 0.f, 0.f);
    for (int i = 0; i < sides; ++i) {
      const double angle = 2. * PI * i / sides;
      fan.vertices.emplace_back(float(std::cos(angle)), float(std::sin(angle)), 0.f);
      fan.indices.emplace_back(0, i + 1, (i + 1) % sides + 1);
    }
    check(fan);
    if (sides == 8193) {
      // Give every spoke four incident faces with mixed orientations.
      for (int i = 0; i < sides; ++i)
        fan.indices.emplace_back(0, (i + 1) % sides + 1, i + 1);
      check(fan);
    }
  }

  // Scramble the vertex order, leave an unused tile, punch holes and put
  // the two halves of each quad far apart, sometimes with equal winding.
  constexpr int width = 163, height = 135;
  const auto vertex = [](int x, int y) {
    const int id = ((y * width + x) * 37) % (width * height);
    return id < 1024 ? id : id + 1024;
  };
  mesh.vertices.resize(width * height + 1024, Vec3f::Zero());
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x)
      mesh.vertices[vertex(x, y)] = Vec3f(float(x), float(y), 0.f);
  for (int half = 0; half < 2; ++half)
    for (int y = 1; y < height; ++y)
      for (int x = 1; x < width; ++x) {
        if ((x + y) % 17 == 0)
          continue;
        const int a = vertex(x - 1, y - 1), b = vertex(x, y - 1);
        const int c = vertex(x, y), d = vertex(x - 1, y);
        if (half == 0)
          mesh.indices.emplace_back(a, b, c);
        else
          mesh.indices.emplace_back(a, x % 2 ? c : d, x % 2 ? d : c);
      }
  check(mesh);
  const auto first = mesh.indices.front();
  mesh.indices.emplace_back(first[1], first[0], first[2]);
  mesh.indices.push_back(first);
  check(mesh); // More than two faces on an edge require orientation-aware pairing.
  mesh.indices.pop_back();
  mesh.indices.back() = Vec3i32(-1, 0, int(mesh.vertices.size()));
  check(mesh); // Invalid indices must never index the histogram.
#endif
}

void E2EWorkflowTests::denseObliqueCutSealsBothHalvesAndKeepsHole()
{
#ifndef HAS_LIBSLIC3R
  QSKIP("Requires libslic3r");
#else
  using namespace Slic3r;
  // As in CutUtils, rotate into the cutting plane's frame first.
  auto ring = its_make_torus(24., 6., PI / 80., PI / 32.);
  const Eigen::AngleAxisf tilt(0.12f, Vec3f::UnitX());
  for (auto &v : ring.vertices)
    v = tilt * v;
  QCOMPARE(its_num_open_edges(ring), size_t(0));
  const double original = its_volume(ring);
  QVERIFY(original > 0.);
  constexpr float z = 0.4f;
  indexed_triangle_set upper, lower;
  cut_mesh(ring, z, &upper, &lower);
  for (const auto *part : {&upper, &lower}) {
    QVERIFY(its_volume(*part) > 0.);
    QCOMPARE(its_num_open_edges(*part), size_t(0));
    size_t caps = 0;
    for (const auto &f : part->indices) {
      const auto &a = part->vertices[f[0]];
      const auto &b = part->vertices[f[1]];
      const auto &c = part->vertices[f[2]];
      if (a.z() != z || b.z() != z || c.z() != z)
        continue;
      ++caps;
      // If the origin is inside a cap triangle, the three signed areas
      // have the same sign. The bore must remain open through both caps.
      const auto cross = [](const Vec3f &u, const Vec3f &v) {
        return double(u.x()) * v.y() - double(u.y()) * v.x();
      };
      const double ab = cross(a, b), bc = cross(b, c), ca = cross(c, a);
      QVERIFY(std::min({ab, bc, ca}) < 0. && std::max({ab, bc, ca}) > 0.);
    }
    QVERIFY(caps > 0);
  }
  const double sum = double(its_volume(upper)) + its_volume(lower);
  QVERIFY(std::abs(sum - original) < 1e-5 * original);
#endif
}

void E2EWorkflowTests::sliceIntersectionRoundsHalfUnitAfterSeparateMultiply()
{
#ifndef HAS_LIBSLIC3R
  QSKIP("Requires libslic3r");
#else
  using namespace Slic3r;
  // Cancel the slicer's XY upscaling so that the half-unit-sensitive
  // coordinates are represented exactly as binary32 on every platform.
  MeshSlicingParams params;
  params.trafo.scale(Vec3d(SCALING_FACTOR, SCALING_FACTOR, 1.));
  indexed_triangle_set mesh;
  mesh.vertices = {{2000001.5f, 0.f, 3.f}, {-1000000.f, 0.f, 0.f},
                   {-1000000.f, 3000000.f, 0.f}, {-4000000.f, 0.f, 0.f}};
  mesh.indices = {{1, 3, 2}, {1, 2, 0}, {2, 3, 0}, {3, 1, 0}};

  // At z=1 the edge from vertex 1 to vertex 0 should land at (1, 0).
  // A fused multiply-add puts it below x=0.5 and incorrectly emits (0, 0).
  const auto check = [](const Polygons &loops) {
    QCOMPARE(loops.size(), size_t(1));
    const Points &points = loops.front().points;
    QCOMPARE(points.size(), size_t(3));
    QVERIFY(std::find(points.begin(), points.end(), Point(1, 0)) != points.end());
    QVERIFY(std::find(points.begin(), points.end(), Point(0, 0)) == points.end());
    QVERIFY(std::find(points.begin(), points.end(), Point(1, 2000000)) != points.end());
    QVERIFY(std::find(points.begin(), points.end(), Point(-1999999, 0)) != points.end());
  };
  check(slice_mesh(mesh, 1.f, params));
  const auto layers = slice_mesh(mesh, std::vector<float>{1.f, 2.f}, params);
  QCOMPARE(layers.size(), size_t(2));
  check(layers.front());
#endif
}

void E2EWorkflowTests::paintedRegionErrorsTranslated()
{
  ProjectService project;
  SliceService slice(&project); // Installs the production engine translation callback.
  const struct {
    QString locale, boundary, selection;
  } cases[] = {
    {"zh_CN", "无法分隔涂色区域", "请重新选择"},
    {"en", "Cannot separate painted regions", "Select a valid setting"},
    {"de", "bemalten Bereiche", "gültige Einstellung"},
    {"fr", "zones peintes", "réglage valide"},
    {"ja", "塗装領域", "有効な設定"},
    {"ko", "칠한 영역", "유효한 설정"}
  };
  using namespace Slic3r;
  const ColoredLines invalid{{Line(Point(0,0), Point(1000000,0)), 2},
                             {Line(Point(1000000,0), Point(0,1000000)), 0},
                             {Line(Point(0,1000000), Point(0,0)), 0}};
  for (const auto &entry : cases) {
    QTranslator translator;
    QVERIFY(translator.load(":/i18n/" + entry.locale + ".qm"));
    QVERIFY(QCoreApplication::installTranslator(&translator));
    try {
      segment_painted_island({}, 2);
      QFAIL("An empty boundary was accepted");
    } catch (const SlicingError &error) {
      QVERIFY2(QString::fromUtf8(error.what()).contains(entry.boundary), error.what());
    }
    try {
      segment_painted_island({invalid}, 2);
      QFAIL("An unknown paint state was accepted");
    } catch (const SlicingError &error) {
      QVERIFY2(QString::fromUtf8(error.what()).contains(entry.selection), error.what());
    }
    QVERIFY(QCoreApplication::removeTranslator(&translator));
  }
}

void E2EWorkflowTests::mixedSublayerFailureAndRecovery()
{
  ProjectService project;
  SliceService slice(&project);
  QVERIFY(loadMixedCube(project, 4));
  QVERIFY(project.renameObject(0, "Triple"));
  MixedSliceSetup setup;
  setup.physical = 3;
  setup.components = "1,2,3";
  setup.ratios = "50,30,20";
  setup.process["layer_height"] = 0.05;
  setup.process["mixed_color_min_sublayer_height"] = 0.;
  setup.apply(slice);
  const auto before = crossVolumeRunSlice(slice);
  QVERIFY2(before.ok, qPrintable(before.failReason));
  QVERIFY(slice.hasPlateResult(0));
  QVERIFY(project.setPlateScopedOptionValue(0, "mixed_color_min_sublayer_height", 0.02));
  const auto failed = crossVolumeRunSlice(slice);
  QVERIFY(!failed.ok);
  QVERIFY2(failed.failReason.contains("Triple") && failed.failReason.contains("Z=0.25")
           && failed.failReason.contains("0.05") && failed.failReason.contains("0.02")
           && failed.failReason.contains("Increase"), qPrintable(failed.failReason));
  QVERIFY(!slice.hasPlateResult(0));
  QVERIFY(slice.outputPath().isEmpty());
  QVERIFY(!slice.hasCachedPreviewPackage(before.outputPath));
  // Reproduce the failure with every deployed language. Some translations
  // put the minimum before the layer height, so check both values in context.
  const struct {
    QString locale, minimum, layer, action;
  } cases[] = {
    {"en", "minimum of 0.02 mm", "in 0.05 mm", "Increase the layer height"},
    {"de", "mindestens 0.02 mm", "0.05 mm reichen", "Schichthöhe erhöhen"},
    {"fr", "0.02 mm minimum", "dans 0.05 mm", "Augmentez la hauteur"},
    {"ja", "各 0.02 mm", "0.05 mm に", "層高を上げる"},
    {"ko", "최소 0.02 mm", "0.05 mm 안에", "레이어 높이를 늘리"},
    {"zh_CN", "至少 0.02 mm", "在 0.05 mm 内", "请增大层高"}
  };
  for (const auto &entry : cases) {
    QTranslator translator;
    QVERIFY(translator.load(":/i18n/" + entry.locale + ".qm"));
    QVERIFY(QCoreApplication::installTranslator(&translator));
    const auto localized = crossVolumeRunSlice(slice);
    QVERIFY(!localized.ok);
    QVERIFY2(localized.failReason.contains(entry.action)
             && localized.failReason.contains("Triple") && localized.failReason.contains("Z=0.25")
             && localized.failReason.contains(entry.minimum) && localized.failReason.contains(entry.layer)
             && !localized.failReason.contains("%1%"), qPrintable(localized.failReason));
    QVERIFY(!slice.hasPlateResult(0));
    QVERIFY(slice.outputPath().isEmpty());
  }
  QTemporaryDir folder;
  QVERIFY(folder.isValid());
  const auto target = folder.filePath("stale.gcode");
  QVERIFY(!slice.exportGCodeToPath(target));
  QVERIFY(!QFileInfo::exists(target));

  QVERIFY(project.setPlateScopedOptionValue(0, "mixed_color_min_sublayer_height", 0.015));
  const auto fixed = crossVolumeRunSlice(slice);
  QVERIFY2(fixed.ok, qPrintable(fixed.failReason));
  MixedDeposits actual;
  QVERIFY(actual.read(fixed.outputPath));
  QCOMPARE(actual.atZ.keys().mid(0, 4), (QList<int>{200, 220, 235, 250}));
  slice.startSlice("cancel mixed reslice");
  slice.cancelSlice();
  QTRY_VERIFY_WITH_TIMEOUT(!slice.slicing(), 30000);
  QVERIFY(slice.outputPath().isEmpty());
  QVERIFY(!slice.hasPlateResult(0));
  QVERIFY(!slice.exportGCodeToPath(target));
}

void E2EWorkflowTests::mixedSublayerPlateIsolation()
{
  ScopedTestProfile profile;
  QVERIFY(profile.isValid());
  PresetService presets;
  ProjectService project;
  ConfigViewModel config(&presets, &project);
  SliceService slice(&project);
  UndoRedoManager undo;
  EditorViewModel editor(&project, &slice);
  editor.setConfigViewModel(&config);
  editor.setUndoRedoManager(&undo);
  QVERIFY(loadMixedCube(project, 1));
  QVERIFY(project.clonePlate(0));
  QCOMPARE(project.plateCount(), 2);
  QCOMPARE(project.modelCount(), 2);
  config.setExtruderCount(3);
  QCOMPARE(config.physicalFilamentSlotCount(), 3);
  const QVariantMap draft{{"components", QVariantList{1, 3}}, {"ratiosPercent", QVariantList{60, 40}}};
  QVERIFY(editor.commitMixedFilamentSlot(-1, draft).value("ok").toBool());
  QVERIFY(project.setVolumeExtruderId(1, 0, 4));
  const auto syncSlots = [&] {
    slice.setFilamentSlots(config.slotFilamentPresetNames(), config.slotFilamentPresetValues(),
                            config.slotFilamentColours());
    slice.setMixedFilamentConfig(config.mixedFilamentConfigOverlay());
  };
  slice.setBedShape({{0, 0}, {220, 0}, {220, 220}, {0, 220}});
  slice.setMergedPresetConfig(MixedSliceSetup{}.process);
  syncSlots();
  QVERIFY(project.setCurrentPlateIndex(1));
  const auto initial = crossVolumeRunSlice(slice);
  QVERIFY2(initial.ok, qPrintable(initial.failReason));
  QVERIFY(initial.package->extruderUsedLength.value(2) > 0.);
  QVERIFY(editor.deleteFilamentSlot(2));
  QVERIFY(!slice.hasPlateResult(1));
  QVERIFY(!slice.hasCachedPreviewPackage(initial.outputPath));
  QCOMPARE(project.volumeExtruderId(1, 0), 3);
  QVERIFY(config.mixedFilamentSlotBroken(2));
  const auto brokenMetadata = config.mixedFilamentConfigOverlay();
  QCOMPARE(config.filamentSlots().mixedComponents.at(2), QStringLiteral("1,0"));
  syncSlots();
  QVERIFY(project.setCurrentPlateIndex(0));
  const auto ordinary = crossVolumeRunSlice(slice);
  QVERIFY2(ordinary.ok, qPrintable(ordinary.failReason));
  QVERIFY(project.setCurrentPlateIndex(1));
  const auto broken = crossVolumeRunSlice(slice);
  QVERIFY(!broken.ok);
  QVERIFY2(broken.failReason.contains("filament_mixed_components"), qPrintable(broken.failReason));
  QVERIFY(!slice.hasPlateResult(1));
  QVERIFY(slice.outputPath().isEmpty());
  QCOMPARE(slice.plateOutputPath(0), ordinary.outputPath);
  QVERIFY(project.setCurrentPlateIndex(0));
  QVERIFY(slice.activatePlateResult(0));
  QCOMPARE(slice.outputPath(), ordinary.outputPath);
  // A single painted face must make the formerly good plate fail too.
  Slic3r::TriangleSelector paint(project.rawModel()->objects.at(0)->volumes.at(0)->mesh());
  paint.set_facet(0, Slic3r::EnforcerBlockerType::Extruder3);
  QVERIFY(project.writePaintToModelVolume(0, 0, PaintKind::Mmu, paint));
  const auto painted = crossVolumeRunSlice(slice);
  QVERIFY2(!painted.ok && painted.failReason.contains("filament_mixed_components"), qPrintable(painted.failReason));
  QVERIFY(!slice.hasPlateResult(0));
  QVERIFY(!slice.hasCachedPreviewPackage(ordinary.outputPath));
  QTemporaryDir folder;
  QVERIFY(folder.isValid());
  QVERIFY(!slice.exportGCodeToPath(folder.filePath("stale-painted.gcode")));
  QVERIFY(project.hasPaintOnModelVolume(0, 0, PaintKind::Mmu));
  QCOMPARE(project.volumeExtruderId(0, 0), 1);
  QVERIFY(project.clearPaintOnModelVolume(0, 0, PaintKind::Mmu));
  QVERIFY(project.setCurrentPlateIndex(1));
  QVERIFY(!slice.activatePlateResult(1));
  QVERIFY(slice.outputPath().isEmpty());
  QCOMPARE(config.mixedFilamentConfigOverlay(), brokenMetadata);
  editor.undo();
  QCOMPARE(config.physicalFilamentSlotCount(), 3);
  QVERIFY(!config.mixedFilamentSlotBroken(3));
  QCOMPARE(config.filamentSlots().mixedComponents.at(3), QStringLiteral("1,3"));
  syncSlots();
  const auto repaired = crossVolumeRunSlice(slice);
  QVERIFY2(repaired.ok, qPrintable(repaired.failReason));
  QCOMPARE(project.volumeExtruderId(1, 0), 4);
  QVERIFY(repaired.package->extruderUsedLength.value(2) > 0.);
  editor.redo();
  QCOMPARE(config.mixedFilamentConfigOverlay(), brokenMetadata);
  QVERIFY(!slice.hasPlateResult(1));
  QVERIFY(!slice.exportGCodeToPath(folder.filePath("stale-redo.gcode")));
}

void E2EWorkflowTests::mixedSublayerGradientWarning()
{
  ProjectService project;
  SliceService slice(&project);
  QVERIFY(loadMixedCube(project));
  MixedSliceSetup setup;
  setup.process["enable_mixed_color_sublayer"] = false;
  setup.ratios = "50,50";
  setup.range = "0.1,0.9";
  setup.apply(slice);
  QSignalSpy warnings(&slice, &SliceService::validateWarning);
  QVERIFY(warnings.isValid());
  const auto countGradientWarnings = [&] {
    const QString source = QStringLiteral("A gradient mixed filament is used, but 'Mixed color sublayer' is disabled. The gradient will not be printed.");
    qsizetype count = 0;
    for (const auto &emission : std::as_const(warnings))
      count += emission.at(1).toString().count(source);
    warnings.clear();
    return count;
  };

  // An unused gradient does not warn, even when a different plate prints it.
  QVERIFY(project.setVolumeExtruderId(0, 0, 1));
  const auto unused = crossVolumeRunSlice(slice);
  QVERIFY2(unused.ok, qPrintable(unused.failReason));
  QCOMPARE(countGradientWarnings(), 0);
  QVERIFY(project.clonePlate(0));
  QVERIFY(project.setVolumeExtruderId(1, 0, 3));
  QVERIFY(project.setCurrentPlateIndex(0));
  const auto ordinary = crossVolumeRunSlice(slice);
  QVERIFY2(ordinary.ok, qPrintable(ordinary.failReason));
  QCOMPARE(countGradientWarnings(), 0);
  QVERIFY(project.setCurrentPlateIndex(1));
  const auto whole = crossVolumeRunSlice(slice);
  QVERIFY2(whole.ok, qPrintable(whole.failReason));
  QCOMPARE(countGradientWarnings(), 1);
  MixedDeposits layers;
  QVERIFY(layers.read(whole.outputPath));
  QCOMPARE(layers.tools, (QSet<int>{0, 1}));
  QVERIFY(!layers.atZ.isEmpty());
  QCOMPARE(layers.atZ.first().keys(), QList<int>{1});
  int z = 200;
  for (auto it = layers.atZ.cbegin(); it != layers.atZ.cend(); ++it, z += 100) {
    QCOMPARE(it.key(), z);
    QCOMPARE(it->size(), 1);
  }
  QCOMPARE(layers.atZ.lastKey(), 2000);

  setup.process["enable_mixed_color_sublayer"] = true;
  setup.apply(slice);
  const auto split = crossVolumeRunSlice(slice);
  QVERIFY2(split.ok, qPrintable(split.failReason));
  QCOMPARE(countGradientWarnings(), 0);
  MixedDeposits passes;
  QVERIFY(passes.read(split.outputPath));
  QCOMPARE(passes.tools, (QSet<int>{0, 1}));
  QCOMPARE(passes.atZ.keys().mid(0, 3), (QList<int>{200, 220, 300}));
  QCOMPARE(passes.atZ.value(220).keys(), QList<int>{0});
  QCOMPARE(passes.atZ.value(300).keys(), QList<int>{1});

  setup.range.clear();
  setup.process["enable_mixed_color_sublayer"] = false;
  setup.apply(slice);
  const auto fixed = crossVolumeRunSlice(slice);
  QVERIFY2(fixed.ok, qPrintable(fixed.failReason));
  QCOMPARE(countGradientWarnings(), 0);
  MixedDeposits fixedLayers;
  QVERIFY(fixedLayers.read(fixed.outputPath));
  QCOMPARE(fixedLayers.atZ.keys(), layers.atZ.keys());
  QCOMPARE(fixedLayers.atZ.first().keys(), QList<int>{0});
}

void E2EWorkflowTests::mixedSublayerProcessGuards()
{
  ProjectService project;
  SliceService slice(&project);
  QVERIFY(loadMixedCube(project));
  MixedSliceSetup setup;
  const auto rejected = [&](const QString &key) {
    setup.apply(slice);
    const auto run = crossVolumeRunSlice(slice);
    QVERIFY2(!run.ok && run.failReason.contains(key), qPrintable(key + " / " + run.failReason));
    QVERIFY(slice.outputPath().isEmpty());
  };
  // A missing component cannot be ignored when referenced through a
  // support selector, an inherited object extruder or a height range.
  setup.components = "1,0";
  QVERIFY(project.setVolumeExtruderId(0, 0, 1));
  setup.process["support_filament"] = 3;
  QVERIFY(project.setScopedOptionValue(0, -1, "enable_support", true));
  rejected("filament_mixed_components");
  QVERIFY(project.resetScopedOptionValue(0, -1, "enable_support"));
  setup.process.remove("support_filament");
  QVERIFY(project.setVolumeExtruderId(0, 0, -1));
  QVERIFY(project.setScopedOptionValue(0, -1, "extruder", 3));
  rejected("filament_mixed_components");
  QVERIFY(project.resetScopedOptionValue(0, -1, "extruder"));
  QVERIFY(project.setVolumeExtruderId(0, 0, 1));
  QVERIFY(project.addObjectLayerRange(0, 0.2, 1.));
  QVERIFY(project.setLayerRangeValue(0, 0, "extruder", 3));
  rejected("filament_mixed_components");
  QVERIFY(project.removeObjectLayerRange(0, 0));
  setup.process["layer_height"] = -0.1;
  rejected("layer_height");
  setup = MixedSliceSetup{};
  QVERIFY(project.setVolumeExtruderId(0, 0, 3));
  setup.secondMaterial = "PETG";
  rejected("filament_type");
  setup = MixedSliceSetup{};
  setup.process["nozzle_diameter"] = QVariantList{0.4, 0.6};
  // The percentage default uses the larger nozzle, invalid on the smaller one.
  setup.process["bridge_line_width"] = 0.4;
  QVERIFY(project.setPlateFilamentMap(0, int(Slic3r::fmmManual), {1, 2, 1}));
  rejected("nozzle_diameter");
  QVERIFY(project.setPlateFilamentMap(0, int(Slic3r::fmmManual), {1, 3, 1}));
  rejected("filament_map");
  QVERIFY(project.setPlateFilamentMap(0, int(Slic3r::fmmManual), {1, 1, 1}));
  setup = MixedSliceSetup{};
  setup.process.remove("single_extruder_multi_material");
  rejected("filament_map");
  setup.process["single_extruder_multi_material"] = false;
  rejected("filament_map");
  // An ordinary third filament on the other diameter still shares the
  // same plate with the two mixed components.
  setup = MixedSliceSetup{};
  setup.physical = 3;
  setup.process["nozzle_diameter"] = QVariantList{0.4, 0.6};
  setup.process["bridge_line_width"] = 0.4;
  QVERIFY(project.setVolumeExtruderId(0, 0, 4));
  QVERIFY(project.setScopedOptionValue(0, 0, "outer_wall_filament_id", 3));
  QVERIFY(project.setPlateFilamentMap(0, int(Slic3r::fmmManual), {1, 1, 2, 1}));
  rejected("nozzle_diameter");
  QVERIFY(project.resetScopedOptionValue(0, 0, "outer_wall_filament_id"));
  setup.components = "1,2,3";
  setup.ratios = "50,30,20";
  setup.process.remove("single_extruder_multi_material");
  rejected("filament_map");
  QVERIFY(project.setVolumeExtruderId(0, 0, 3));
  QVERIFY(project.setPlateFilamentMap(0, int(Slic3r::fmmManual), {1, 1, 1}));
  setup = MixedSliceSetup{};
  setup.process["spiral_mode"] = true;
  rejected("spiral_mode");
  setup = MixedSliceSetup{};
  QVERIFY(project.setScopedOptionValue(0, 0, "zaa_enabled", true));
  rejected("zaa_enabled");
  QVERIFY(project.setScopedOptionValue(0, 0, "zaa_enabled", false));
  setup.process["seam_slope_type"] = "external";
  rejected("seam_slope_type");
  setup = MixedSliceSetup{};
  setup.process.remove("single_extruder_multi_material");
  setup.process["manual_filament_change"] = true;
  setup.process["change_filament_gcode"] = "; no actual command";
  rejected("change_filament_gcode");
  setup.process["change_filament_gcode"] = "M600";
  setup.apply(slice);
  const auto manual = crossVolumeRunSlice(slice);
  QVERIFY2(manual.ok, qPrintable(manual.failReason));
  MixedDeposits actual;
  QVERIFY(actual.read(manual.outputPath));
  QVERIFY(actual.pauses > 0);
  QVERIFY(actual.tools.isEmpty());
  QCOMPARE(actual.atZ.keys().mid(0, 3), (QList<int>{200, 280, 300}));
}

void E2EWorkflowTests::mixedSublayerManualChanges_data()
{
  QTest::addColumn<QString>("script");
  QTest::addColumn<QString>("command");
  QTest::addColumn<QString>("tower");
  QTest::newRow("empty") << QString() << QString() << QString();
  QTest::newRow("message") << QString("M117 PAUSE and M600") << QString() << QString();
  QTest::newRow("reset") << QString("G92 E0 ; M600") << QString() << QString();
  QTest::newRow("compact-reset") << QString("G92E0") << QString() << QString();
  QTest::newRow("numbered-motion") << QString("N10 G01X10Y10F1200") << QString() << QString();
  QTest::newRow("padded-message") << QString("M0117 M600") << QString() << QString();
  QTest::newRow("wait-motion") << QString("M400 ; U1") << QString() << QString();
  QTest::newRow("wait-comment") << QString("M0400 (U1)") << QString() << QString();
  QTest::newRow("empty-after-expansion") << QString("{if next_extruder == 7}M600{endif}") << QString() << QString();
  QTest::newRow("missing-return-change") << QString("{if next_extruder == 1}PAUSE{endif}") << QString() << QString();
  QTest::newRow("selects-previous") << QString("T{previous_extruder}") << QString() << QString();
  QTest::newRow("pause-then-wrong") << QString("M600\nT{previous_extruder}") << QString() << QString();
  QTest::newRow("macro-then-wrong") << QString("MY_SWAP\nT{previous_extruder}") << QString() << QString();
  QTest::newRow("wrong-final-tool") << QString("T{next_extruder}\nT{previous_extruder}") << QString() << QString();
  QTest::newRow("wrong-compact-argument") << QString("PAUSE\nM0135T{previous_extruder}") << QString() << QString();
  QTest::newRow("virtual") << QString("T2\nM600") << QString() << QString();
  QTest::newRow("tower-type1") << QString("M117 change") << QString() << QString("type1");
  QTest::newRow("tower-type2") << QString("M117 change") << QString() << QString("type2");
  QTest::newRow("klipper") << QString("PAUSE ; swap") << QString("PAUSE") << QString();
  QTest::newRow("prusa") << QString("M601") << QString("M601") << QString();
  QTest::newRow("firmware-pause") << QString("M400 U1") << QString("M400") << QString();
  QTest::newRow("compact-pause") << QString("M0400U1") << QString("M0400U1") << QString();
  QTest::newRow("manual-after-selection") << QString("T{previous_extruder}\nM600") << QString("M600") << QString();
  QTest::newRow("matching-final-tool") << QString("T{previous_extruder}\nT{next_extruder}") << QString("T1") << QString();
  QTest::newRow("tool-command") << QString("T{next_extruder}") << QString("T1") << QString();
  QTest::newRow("macro") << QString("MY_SWAP LANE={next_extruder}") << QString("MY_SWAP") << QString();
}

void E2EWorkflowTests::mixedSublayerManualChanges()
{
  QFETCH(QString, script);
  QFETCH(QString, command);
  QFETCH(QString, tower);
  ProjectService project;
  SliceService slice(&project);
  QVERIFY(loadMixedCube(project));
  MixedSliceSetup setup;
  setup.process.remove("single_extruder_multi_material");
  setup.process["manual_filament_change"] = true;
  setup.process["change_filament_gcode"] = script;
  if (!tower.isEmpty()) {
    setup.process["enable_prime_tower"] = true;
    setup.process["wipe_tower_type"] = tower;
    setup.process["wipe_tower_x"] = QVariantList{25.};
    setup.process["wipe_tower_y"] = QVariantList{25.};
  }
  setup.apply(slice);
  QSignalSpy warnings(&slice, &SliceService::sliceStepWarning);
  QVERIFY(warnings.isValid());
  const auto run = crossVolumeRunSlice(slice);
  if (command.isEmpty()) {
    QVERIFY2(!run.ok && run.failReason.contains("change_filament_gcode"), qPrintable(run.failReason));
    QVERIFY(!slice.hasPlateResult(0));
    QVERIFY(slice.outputPath().isEmpty());
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    QVERIFY(!slice.exportGCodeToPath(folder.filePath("no-change.gcode")));
    return;
  }
  QVERIFY2(run.ok, qPrintable(run.failReason));
  const auto macroWarnings = [&] {
    int count = 0;
    for (const auto &emission : std::as_const(warnings))
      if (emission.at(1).toBool() && emission.first().toString().contains("unverified firmware command"))
        ++count;
    warnings.clear();
    return count;
  };
  QCOMPARE(macroWarnings(), command == "MY_SWAP" ? 1 : 0);

  // Count actual change commands, excluding the writer's comment-only tags
  // and any command names in display messages or exported config strings.
  const auto expected = command.toLatin1();
  int changes = 0;
  Slic3r::GCodeReader reader;
  QVERIFY(reader.parse_file(run.outputPath.toStdString(), [&](Slic3r::GCodeReader &,
                                                            const Slic3r::GCodeReader::GCodeLine &line) {
    if (line.cmd_is(expected.constData())) {
      float u = 0.f;
      if (command != "M400" || (line.has_value('U', u) && u == 1.f))
        ++changes;
    }
  }));
  QVERIFY(changes > 1);
  MixedDeposits actual;
  QVERIFY(actual.read(run.outputPath));
  QCOMPARE(actual.atZ.keys().mid(0, 3), (QList<int>{200, 280, 300}));
  if (command == "T1" || command == "M600")
    QCOMPARE(actual.tools, (QSet<int>{0, 1}));
  else
    QVERIFY(actual.tools.isEmpty());
  if (command == "MY_SWAP") {
    const auto again = crossVolumeRunSlice(slice);
    QVERIFY2(again.ok, qPrintable(again.failReason));
    QCOMPARE(macroWarnings(), 1);
  }
}

void E2EWorkflowTests::primeTowerAutoFitOnCompactBed()
{
  // 1. Exact reproduction of Creality K1C (220x220 bed) multi-color slice with
  // default wipe_tower_x=15 / wipe_tower_y=220, prime_tower_width=60, and
  // prime_tower_brim_width=3: previously SliceConfigBuilder clamped y to 158
  // (ignoring the 3 mm brim) so Print::validate failed at 158+60+3 = 221 > 220.
  {
    ProjectService project;
    project.setBedSize(220, 220);
    SliceService slice(&project);
    QVERIFY(loadMixedCube(project));
    MixedSliceSetup setup;
    setup.process["printable_area"] = QVariantList{"0x0", "220x0", "220x220", "0x220"};
    setup.process["enable_prime_tower"] = true;
    setup.process["prime_tower_width"] = 60.0;
    setup.process["prime_tower_brim_width"] = 3.0;
    setup.process.remove("wipe_tower_x");
    setup.process.remove("wipe_tower_y");
    setup.apply(slice);
    const auto run = crossVolumeRunSlice(slice);
    QVERIFY2(run.ok, qPrintable(run.failReason));
    QFile f(run.outputPath);
    QVERIFY(f.open(QIODevice::ReadOnly));
    const QByteArray gcode = f.readAll();
    QVERIFY2(gcode.contains(";TYPE:Prime tower"), "expected prime tower toolpaths in G-code");
  }

  // 2. Auto brim (-1) + Cone wall + 90-degree rotation on 220x220 bed.
  {
    ProjectService project;
    project.setBedSize(220, 220);
    SliceService slice(&project);
    QVERIFY(loadMixedCube(project));
    MixedSliceSetup setup;
    setup.process["printable_area"] = QVariantList{"0x0", "220x0", "220x220", "0x220"};
    setup.process["enable_prime_tower"] = true;
    setup.process["wipe_tower_type"] = QStringLiteral("type2");
    setup.process["wipe_tower_wall_type"] = QStringLiteral("cone");
    setup.process["wipe_tower_cone_angle"] = 30.0;
    setup.process["prime_tower_width"] = 50.0;
    setup.process["prime_tower_brim_width"] = -1.0;
    setup.process["wipe_tower_rotation_angle"] = 90.0;
    setup.process.remove("wipe_tower_x");
    setup.process.remove("wipe_tower_y");
    setup.apply(slice);
    const auto run = crossVolumeRunSlice(slice);
    QVERIFY2(run.ok, qPrintable(run.failReason));
  }

  // 3. Valid explicit user position stays untouched by config clamping.
  {
    OWzx::SliceConfigInputs inputs;
    inputs.mergedPresetConfig.insert(QStringLiteral("printable_area"),
                                     QVariantList{"0x0", "220x0", "220x220", "0x220"});
    inputs.mergedPresetConfig.insert(QStringLiteral("enable_prime_tower"), true);
    inputs.mergedPresetConfig.insert(QStringLiteral("prime_tower_width"), 60.0);
    inputs.mergedPresetConfig.insert(QStringLiteral("prime_tower_brim_width"), 3.0);
    inputs.mergedPresetConfig.insert(QStringLiteral("wipe_tower_x"), QVariantList{25.0});
    inputs.mergedPresetConfig.insert(QStringLiteral("wipe_tower_y"), QVariantList{25.0});
    const auto cfg = OWzx::SliceConfigBuilder::buildSlicePrintConfig(inputs);
    const auto *tx = cfg.option<Slic3r::ConfigOptionFloats>("wipe_tower_x");
    const auto *ty = cfg.option<Slic3r::ConfigOptionFloats>("wipe_tower_y");
    QVERIFY(tx && ty && !tx->values.empty() && !ty->values.empty());
    QCOMPARE(tx->values.front(), 25.0);
    QCOMPARE(ty->values.front(), 25.0);
  }

  // 4. Rib wall with default out-of-bed anchor has enough headroom for actual
  // _make_wipe_tower() depth even when prime_tower_width is large.
  {
    ProjectService project;
    project.setBedSize(220, 220);
    SliceService slice(&project);
    QVERIFY(loadMixedCube(project));
    MixedSliceSetup setup;
    setup.process["printable_area"] = QVariantList{"0x0", "220x0", "220x220", "0x220"};
    setup.process["enable_prime_tower"] = true;
    setup.process["wipe_tower_wall_type"] = QStringLiteral("rib");
    setup.process["prime_tower_width"] = 250.0;
    setup.process["prime_tower_brim_width"] = 3.0;
    setup.process.remove("wipe_tower_x");
    setup.process.remove("wipe_tower_y");
    setup.apply(slice);
    const auto run = crossVolumeRunSlice(slice);
    QVERIFY2(run.ok, qPrintable(run.failReason));
  }

  // 5. Genuinely oversized rectangular prime tower (250 mm on 220x220 bed)
  // still fails validation honestly.
  {
    ProjectService project;
    project.setBedSize(220, 220);
    SliceService slice(&project);
    QVERIFY(loadMixedCube(project));
    MixedSliceSetup setup;
    setup.process["printable_area"] = QVariantList{"0x0", "220x0", "220x220", "0x220"};
    setup.process["enable_prime_tower"] = true;
    setup.process["wipe_tower_wall_type"] = QStringLiteral("rectangle");
    setup.process["prime_tower_width"] = 250.0;
    setup.process["prime_tower_brim_width"] = 3.0;
    setup.process.remove("wipe_tower_x");
    setup.process.remove("wipe_tower_y");
    setup.apply(slice);
    const auto run = crossVolumeRunSlice(slice);
    QVERIFY2(!run.ok, "250 mm rectangular prime tower must fail validation on 220x220 bed");
    QVERIFY2(run.failReason.contains(QStringLiteral("Prime tower is partially outside")),
             qPrintable(run.failReason));
  }
}

// Per-volume transforms and structural volume edits through the real
// EditorViewModel setters: every undo/redo restores the exact per-volume
// state (position/rotation/scale), and volume delete/add round-trips the
// volume count, types, names, transforms and extruders.
void E2EWorkflowTests::crossVolumeTransformUndoRedoRoundTrip()
{
  if (const QString envProblem = sliceEnvironmentProblem(); !envProblem.isEmpty()) {
    noteEnvironmentSkip(QStringLiteral("crossVolumeTransformUndoRedoRoundTrip"), envProblem);
    QSKIP(qPrintable(QStringLiteral("E2E slicing prerequisites missing: %1").arg(envProblem)));
  }

  ProjectService project;
  SliceService slice(&project);
  EditorViewModel editor(&project, &slice);
  // The shell wires the shared UndoRedoManager through BackendContext; the
  // standalone VM needs the same manager for the transform/delete/add
  // commands below to be undoable at all.
  UndoRedoManager undoManager;
  editor.setUndoRedoManager(&undoManager);
  QVERIFY(project.addPrimitiveToPlate(kPrimCube) >= 0);                    // vol 0 MODEL_PART
  QVERIFY(editor.addPrimitive(0, kPrimCylinder, kVolumeModifier, {8.0, 12.0})); // vol 1
  QVERIFY(editor.addPrimitive(0, kPrimCube, kVolumeNegative, {6.0, 6.0, 6.0}));       // vol 2
  QCOMPARE(project.objectVolumeCount(0), 3);
  QCOMPARE(project.objectVolumeType(0, 1), kVolumeModifier);
  QCOMPARE(project.objectVolumeType(0, 2), kVolumeNegative);
  QVERIFY(project.setVolumeExtruderId(0, 1, 2));
  QVERIFY(project.setVolumePosition(0, 1, 10.0f, 2.0f, -10.0f));

  // Capture the pristine structural state.
  const int baseCount = project.objectVolumeCount(0);
  const auto volumeState = [&](int volumeIndex) {
    return QStringList{
        QString::number(project.objectVolumeType(0, volumeIndex)),
        project.objectVolumeName(0, volumeIndex),
        QString::number(project.volumeExtruderId(0, volumeIndex)),
        QString::number(double(project.volumePosition(0, volumeIndex).x()), 'f', 4),
        QString::number(double(project.volumePosition(0, volumeIndex).y()), 'f', 4),
        QString::number(double(project.volumePosition(0, volumeIndex).z()), 'f', 4),
        QString::number(double(project.volumeRotation(0, volumeIndex).x()), 'f', 4),
        QString::number(double(project.volumeRotation(0, volumeIndex).y()), 'f', 4),
        QString::number(double(project.volumeRotation(0, volumeIndex).z()), 'f', 4),
        QString::number(double(project.volumeScale(0, volumeIndex).x()), 'f', 4),
        QString::number(double(project.volumeScale(0, volumeIndex).y()), 'f', 4),
        QString::number(double(project.volumeScale(0, volumeIndex).z()), 'f', 4)}
        .join(QStringLiteral("|"));
  };
  const QString modifierBefore = volumeState(1);
  const QString negativeBefore = volumeState(2);

  // -- Per-volume transforms through the REAL EditorViewModel setters:
  // select the modifier volume, drive the same manipulation-panel setters
  // the sidebar uses, one undoable step each.
  editor.selectVolume(0, 1);
  QCOMPARE(editor.property("hasSelectedVolume").toBool(), true);
  editor.setObjectPosX(editor.property("objectPosX").toFloat() + 1.5f);
  editor.setObjectRotZ(editor.property("objectRotZ").toFloat() + 30.0f);
  editor.setObjectScaleX(editor.property("objectScaleX").toFloat() * 1.2f);
  QCoreApplication::processEvents();
  const QString modifierTransformed = volumeState(1);
  QVERIFY2(modifierTransformed != modifierBefore,
           "the transform edits must change the modifier volume state");

  // Every step restores exactly: undo x3 lands back on the pristine state,
  // redo x3 lands back on the transformed state.
  QVERIFY(editor.property("canUndo").toBool());
  editor.undo();
  QVERIFY2(volumeState(1) != modifierTransformed, "scale undo must revert");
  editor.undo();
  editor.undo();
  QTRY_COMPARE_WITH_TIMEOUT(volumeState(1), modifierBefore, 5000);
  QCOMPARE(volumeState(2), negativeBefore);
  QVERIFY(editor.property("canRedo").toBool());
  editor.redo();
  editor.redo();
  editor.redo();
  QTRY_COMPARE_WITH_TIMEOUT(volumeState(1), modifierTransformed, 5000);
  QCOMPARE(volumeState(2), negativeBefore);

  // -- Structural round trip: delete the negative volume (undoable via
  // VolumeDeleteCommand), verify the count drop, then undo restores the
  // EXACT state (type, name, transform, extruder) and redo re-deletes.
  editor.selectVolume(0, 2);
  editor.deleteSelection();
  QCoreApplication::processEvents();
  QTRY_COMPARE_WITH_TIMEOUT(project.objectVolumeCount(0), baseCount - 1, 5000);
  QCOMPARE(volumeState(1), modifierTransformed);
  editor.undo();
  QCoreApplication::processEvents();
  QTRY_COMPARE_WITH_TIMEOUT(project.objectVolumeCount(0), baseCount, 5000);
  QCOMPARE(project.objectVolumeType(0, 2), kVolumeNegative);
  QCOMPARE(volumeState(1), modifierTransformed);
  QCOMPARE(volumeState(2), negativeBefore);
  editor.redo();
  QCoreApplication::processEvents();
  QTRY_COMPARE_WITH_TIMEOUT(project.objectVolumeCount(0), baseCount - 1, 5000);
  // ... and undo once more so the remaining legs keep the pristine shape.
  editor.undo();
  QTRY_COMPARE_WITH_TIMEOUT(project.objectVolumeCount(0), baseCount, 5000);
  QCOMPARE(volumeState(2), negativeBefore);

  // -- Structural add round trip through the real undoable addPrimitive:
  // add -> undo (count back) -> redo (added again, exact type).
  // The interactive size-dialog flow passes undoable=true (the VM default
  // false is the programmatic/AI path); undo must remove the added volume.
  QVERIFY(editor.addPrimitive(0, kPrimCube, kVolumeNegative, {4.0, 4.0, 4.0},
                              /*undoable=*/true));
  QCOMPARE(project.objectVolumeCount(0), baseCount + 1);
  QCOMPARE(project.objectVolumeType(0, 3), kVolumeNegative);
  editor.undo();
  QCoreApplication::processEvents();
  QTRY_COMPARE_WITH_TIMEOUT(project.objectVolumeCount(0), baseCount, 5000);
  editor.redo();
  QCoreApplication::processEvents();
  QTRY_COMPARE_WITH_TIMEOUT(project.objectVolumeCount(0), baseCount + 1, 5000);
  QCOMPARE(project.objectVolumeType(0, 3), kVolumeNegative);
}

// Save the three-volume project to .3mf, reload into a fresh
// ProjectService, verify every volume's type/name/transform/extruder
// survived, and prove the reslice produces the same per-layer extrusion
// fingerprint as the pre-save slice.
void E2EWorkflowTests::crossVolume3mfRoundTripPreservesVolumesAndResliceStable()
{
  if (const QString envProblem = sliceEnvironmentProblem(); !envProblem.isEmpty()) {
    noteEnvironmentSkip(QStringLiteral("crossVolume3mfRoundTripPreservesVolumesAndResliceStable"),
                        envProblem);
    QSKIP(qPrintable(QStringLiteral("E2E slicing prerequisites missing: %1").arg(envProblem)));
  }

  ProjectService project;
  SliceService slice(&project);
  QVERIFY(project.addPrimitiveToPlate(kPrimCube) >= 0);
  // Primitive size vectors must match the per-type field count exactly
  // (cylinder = {Diameter, Height}, cube = {X,Y,Z}); a wrong count silently
  // falls back to the 20mm reference defaults.
  QVERIFY(project.addPrimitive(0, kPrimCylinder, kVolumeModifier,
                               std::vector<double>{8.0, 16.0}));
  QVERIFY(project.addPrimitive(0, kPrimCube, kVolumeNegative,
                               std::vector<double>{6.0, 30.0, 30.0}));
  QCOMPARE(project.objectVolumeCount(0), 3);
  QVERIFY(project.setVolumeExtruderId(0, 1, 2));
#ifdef HAS_LIBSLIC3R
  {
    const CrossVolumeMeshFrame modFrame = crossVolumeVolumeMeshFrame(project, 0, 1);
    QVERIFY(modFrame.valid);
    QVERIFY(project.setVolumePosition(0, 1, 10.0f, float(4.0 - modFrame.min.z()), -10.0f));
    const CrossVolumeMeshFrame drillFrame = crossVolumeVolumeMeshFrame(project, 0, 2);
    QVERIFY(drillFrame.valid);
    QVERIFY(project.setVolumePosition(0, 2, 10.0f, float(-drillFrame.min.z()), -10.0f));
  }
#else
  QVERIFY(project.setVolumePosition(0, 1, 10.0f, 4.0f, -10.0f));
  QVERIFY(project.setVolumePosition(0, 2, 10.0f, 15.0f, -10.0f));
#endif
  QVERIFY(project.renameVolume(0, 1, QStringLiteral("mod-band")));
  QVERIFY(project.renameVolume(0, 2, QStringLiteral("drill")));
  // startSlice requires a stamped source file: persist + reload the project
  // first (also proving the in-memory volumes survive a real .3mf save).
  QVERIFY(persistThroughProjectFile(project, QStringLiteral("xvol_3mf")));
  QCOMPARE(project.objectVolumeCount(0), 3);
  crossVolumeApplyTwoExtruderConfig(slice);

  const CrossVolumeSliceRun before = crossVolumeRunSlice(slice);
  QVERIFY2(before.ok,
           qPrintable(QStringLiteral("pre-save slice failed: %1").arg(before.failReason)));
  const QMap<int, double> fingerprintBefore =
      crossVolumeLayerExtrusionFingerprint(*before.package);
  QVERIFY2(!fingerprintBefore.isEmpty(), "pre-save fingerprint must be populated");

  // -- Save + reload into a FRESH service.
  const QString projectPath = QDir::tempPath()
      + QStringLiteral("/owzx_cross_volume_%1.3mf").arg(QCoreApplication::applicationPid());
  QVERIFY2(project.saveProject(projectPath),
           qPrintable(QStringLiteral("saveProject failed: %1").arg(project.lastError())));
  QVERIFY(QFileInfo::exists(projectPath));
  ProjectService reloaded;
  QVERIFY2(reloaded.loadProject(projectPath),
           qPrintable(QStringLiteral("loadProject failed: %1").arg(reloaded.lastError())));
  waitImportFinished(reloaded); // loadProject parses on a worker
  QCOMPARE(reloaded.modelCount(), project.modelCount());
  QCOMPARE(reloaded.objectVolumeCount(0), 3);
  for (int volumeIndex = 0; volumeIndex < 3; ++volumeIndex) {
    QCOMPARE(reloaded.objectVolumeType(0, volumeIndex),
             project.objectVolumeType(0, volumeIndex));
    QCOMPARE(reloaded.objectVolumeName(0, volumeIndex),
             project.objectVolumeName(0, volumeIndex));
    QCOMPARE(reloaded.volumeExtruderId(0, volumeIndex),
             project.volumeExtruderId(0, volumeIndex));
    const QVector3D posA = project.volumePosition(0, volumeIndex);
    const QVector3D posB = reloaded.volumePosition(0, volumeIndex);
    QVERIFY2((posA - posB).length() < 1e-3f,
             qPrintable(QStringLiteral("volume %1 position drifted: %2 vs %3")
                            .arg(volumeIndex)
                            .arg(QString::fromLatin1("[%1 %2 %3]").arg(posA.x()).arg(posA.y()).arg(posA.z()), QString::fromLatin1("[%1 %2 %3]").arg(posB.x()).arg(posB.y()).arg(posB.z()))));
    const QVector3D rotA = project.volumeRotation(0, volumeIndex);
    const QVector3D rotB = reloaded.volumeRotation(0, volumeIndex);
    QVERIFY2((rotA - rotB).length() < 1e-3f,
             qPrintable(QStringLiteral("volume %1 rotation drifted: %2 vs %3")
                            .arg(volumeIndex)
                            .arg(QString::fromLatin1("[%1 %2 %3]").arg(rotA.x()).arg(rotA.y()).arg(rotA.z()), QString::fromLatin1("[%1 %2 %3]").arg(rotB.x()).arg(rotB.y()).arg(rotB.z()))));
    const QVector3D sclA = project.volumeScale(0, volumeIndex);
    const QVector3D sclB = reloaded.volumeScale(0, volumeIndex);
    QVERIFY2((sclA - sclB).length() < 1e-3f,
             qPrintable(QStringLiteral("volume %1 scale drifted: %2 vs %3")
                            .arg(volumeIndex)
                            .arg(QString::fromLatin1("[%1 %2 %3]").arg(sclA.x()).arg(sclA.y()).arg(sclA.z()), QString::fromLatin1("[%1 %2 %3]").arg(sclB.x()).arg(sclB.y()).arg(sclB.z()))));
  }

  // -- Reslice stability: the reloaded project slices into the SAME
  // per-layer extrusion fingerprint (same layer count; every layer's
  // extruded length equal within 1e-3 mm).
  SliceService reslice(&reloaded);
  crossVolumeApplyTwoExtruderConfig(reslice);
  const CrossVolumeSliceRun after = crossVolumeRunSlice(reslice);
  QVERIFY2(after.ok,
           qPrintable(QStringLiteral("post-load slice failed: %1").arg(after.failReason)));
  const QMap<int, double> fingerprintAfter =
      crossVolumeLayerExtrusionFingerprint(*after.package);
  QCOMPARE(fingerprintAfter.size(), fingerprintBefore.size());
  QCOMPARE(after.package->layerCount, before.package->layerCount);
  for (auto it = fingerprintBefore.cbegin(); it != fingerprintBefore.cend(); ++it) {
    QVERIFY2(fingerprintAfter.contains(it.key()),
             qPrintable(QStringLiteral("layer %1 missing from the reslice fingerprint")
                            .arg(it.key())));
    QVERIFY2(std::abs(fingerprintAfter.value(it.key()) - it.value()) < 1e-3,
             qPrintable(QStringLiteral("layer %1 extrusion drifted: %2 vs %3")
                            .arg(it.key())
                            .arg(it.value())
                            .arg(fingerprintAfter.value(it.key()))));
  }

  QFile::remove(projectPath);
  if (!before.outputPath.isEmpty())
    QFile::remove(before.outputPath);
  if (!after.outputPath.isEmpty())
    QFile::remove(after.outputPath);
}

void E2EWorkflowTests::multiPlateSliceUsesPlateOriginAndFiltersInstances()
{
  const QString envProblem = sliceEnvironmentProblem();
  if (!envProblem.isEmpty()) {
    noteEnvironmentSkip(QStringLiteral("multiPlateSliceUsesPlateOriginAndFiltersInstances"), envProblem);
    QSKIP(qPrintable(envProblem));
  }

  ProjectService project;
  SliceService slice(&project);

  QVERIFY(project.loadFile(kStlPath));
  QSignalSpy loadSpy(&project, &ProjectService::loadFinished);
  QVERIFY(loadSpy.isValid());
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
  QVERIFY(loadSpy.takeFirst().at(0).toBool());

  applyMinimalPrinterConfig(slice, project);
  // Place object 0 at bed-local (110, 110) on plate 0 (GL z = -slic3r.y = -110).
  QVERIFY(project.setObjectPosition(0, 110.0f, 0.0f, -110.0f));

  // Clone plate 0 -> plate 1. Plate 1 must receive a non-zero world origin and
  // its cloned object must sit at plate1.origin + (110, 110).
  QVERIFY(project.clonePlate(0));
  QCOMPARE(project.plateCount(), 2);
  const Slic3r::Vec3d origin0 = project.plateOrigin(0);
  const Slic3r::Vec3d origin1 = project.plateOrigin(1);
  QVERIFY2(std::abs(origin0.x()) < 1e-3 && std::abs(origin0.y()) < 1e-3,
           "Plate 0 origin must be at (0, 0)");
  QVERIFY2(origin1.x() > 200.0,
           qPrintable(QStringLiteral("Plate 1 origin X must be shifted by stride: %1").arg(origin1.x())));

  // Verify cross-plate instance-level filtering and curr_plate_index on clonePlateModel(1).
  {
    Slic3r::Model *raw = project.rawModel();
    QVERIFY(raw && raw->objects.size() >= 2);
    Slic3r::ModelObject *obj1 = raw->objects[1];
    QVERIFY(obj1 && obj1->instances.size() == 1);
    // Add a second instance on obj1 that does NOT belong to plate 1.
    Slic3r::ModelInstance *extraInst = obj1->add_instance(*obj1->instances[0]);
    QVERIFY(extraInst != nullptr);
    extraInst->printable = true;

    std::unique_ptr<Slic3r::Model> clonedPlate1 = project.clonePlateModel(1);
    QVERIFY(clonedPlate1 != nullptr);
    QCOMPARE(clonedPlate1->curr_plate_index, 1);
    QCOMPARE(int(clonedPlate1->objects.size()), 1);
    QCOMPARE(int(clonedPlate1->objects[0]->instances.size()), 2);
    QVERIFY2(clonedPlate1->objects[0]->instances[0]->printable,
             "Instance belonging to plate 1 must remain printable");
    QVERIFY2(!clonedPlate1->objects[0]->instances[1]->printable,
             "Instance not belonging to plate 1 must be marked non-printable");

    // Clean up extra test instance before slicing.
    obj1->delete_instance(1);
  }

  // Slice Plate 1 and verify G-code file coordinates are bed-local [0..220]
  // while preview world coordinates land on Plate 1 and stay contained in bed.
  QVERIFY(project.setCurrentPlateIndex(1));
  QSignalSpy finishedSpy(&slice, &SliceService::sliceFinished);
  QSignalSpy failedSpy(&slice, &SliceService::sliceFailed);
  QVERIFY(finishedSpy.isValid() && failedSpy.isValid());
  slice.startSlice(QStringLiteral("multiplate_origin_test"));
  QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() > 0 || failedSpy.count() > 0, 120000);
  E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("plate 1 slice"), finishedSpy, failedSpy);

  const QString gcodePath = slice.plateOutputPath(1);
  QVERIFY(QFileInfo::exists(gcodePath));
  QFile gcodeFile(gcodePath);
  QVERIFY(gcodeFile.open(QIODevice::ReadOnly | QIODevice::Text));
  const QString gcodeText = QString::fromUtf8(gcodeFile.readAll());
  gcodeFile.close();

  double minGcodeX = 1e9, maxGcodeX = -1e9;
  double minGcodeY = 1e9, maxGcodeY = -1e9;
  int extrudeLines = 0;
  const QStringList lines = gcodeText.split(QLatin1Char('\n'));
  for (const QString &line : lines) {
    if (!line.startsWith(QLatin1String("G1 ")) || !line.contains(QLatin1String(" E")))
      continue;
    bool hasX = false, hasY = false;
    double x = 0.0, y = 0.0;
    for (const QString &tok : line.split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
      if (tok.startsWith(QLatin1Char(';')))
        break;
      if (tok.startsWith(QLatin1Char('X'))) {
        x = tok.mid(1).toDouble(&hasX);
      } else if (tok.startsWith(QLatin1Char('Y'))) {
        y = tok.mid(1).toDouble(&hasY);
      }
    }
    if (hasX && hasY) {
      ++extrudeLines;
      minGcodeX = std::min(minGcodeX, x);
      maxGcodeX = std::max(maxGcodeX, x);
      minGcodeY = std::min(minGcodeY, y);
      maxGcodeY = std::max(maxGcodeY, y);
    }
  }
  QVERIFY2(extrudeLines > 20, "Plate 1 G-code must contain real extrusion moves");
  QVERIFY2(minGcodeX >= 0.0 && maxGcodeX <= 220.0 && minGcodeY >= 0.0 && maxGcodeY <= 220.0,
           qPrintable(QStringLiteral("Plate 1 G-code must be bed-local [0..220], got X=[%1,%2] Y=[%3,%4]")
                          .arg(minGcodeX).arg(maxGcodeX).arg(minGcodeY).arg(maxGcodeY)));

  const auto pkg = slice.cachedPreviewPackage(gcodePath).package;
  QVERIFY(pkg != nullptr);
  QVERIFY2(pkg->toolpathsContainedInBed,
           "Plate 1 preview package must report toolpathsContainedInBed=true after bed origin translation");
  bool sawWorldShiftedExtrude = false;
  for (const OWzx::PreviewSegment &seg : pkg->segments) {
    if (!seg.isTravel && seg.x2 > float(origin1.x())) {
      sawWorldShiftedExtrude = true;
      break;
    }
  }
  QVERIFY2(sawWorldShiftedExtrude,
           "Plate 1 preview segments must sit in plate 1 world coordinates");
  QFile::remove(gcodePath);
}

void E2EWorkflowTests::previewCustomGcodeTickReslicePersistsAndUsesOneBasedExtruder()
{
  const QString envProblem = sliceEnvironmentProblem();
  if (!envProblem.isEmpty()) {
    noteEnvironmentSkip(QStringLiteral("previewCustomGcodeTickReslicePersistsAndUsesOneBasedExtruder"), envProblem);
    QSKIP(qPrintable(envProblem));
  }

  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);

  QVERIFY(project.loadFile(kStlPath));
  QSignalSpy loadSpy(&project, &ProjectService::loadFinished);
  QVERIFY(loadSpy.isValid());
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
  QVERIFY(loadSpy.takeFirst().at(0).toBool());

  applyMinimalPrinterConfig(slice, project);
  QHash<QString, QVariant> cfg;
  cfg.insert(QStringLiteral("printable_height"), 250.0);
  cfg.insert(QStringLiteral("nozzle_diameter"), QVariantList{0.4, 0.4});
  cfg.insert(QStringLiteral("machine_pause_gcode"), QStringLiteral("M400 U1 ;OWZX_PAUSE_MARKER"));
  cfg.insert(QStringLiteral("color_change_gcode"), QStringLiteral("M600 ;OWZX_COLOR_MARKER"));
  slice.setMergedPresetConfig(cfg);
  QVERIFY(project.setObjectPosition(0, 110.0f, 0.0f, -110.0f));

  // Initial slice seeds PersistentSlice for plate 0.
  {
    QSignalSpy finishedSpy(&slice, &SliceService::sliceFinished);
    QSignalSpy failedSpy(&slice, &SliceService::sliceFailed);
    slice.startSlice(QStringLiteral("tick_reslice_test"));
    QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() > 0 || failedSpy.count() > 0, 120000);
    E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("initial tick seed slice"), finishedSpy, failedSpy);
  }
  const auto initialPkg = slice.cachedPreviewPackage(slice.plateOutputPath(0)).package;
  QVERIFY(initialPkg != nullptr);
  QVERIFY(initialPkg->layerCount >= 6);
  QCOMPARE(preview.tickMarkCount(), 0);

  const quint64 sigBefore = project.plateGeometrySignature(0);

  // Add a Pause tick on layer 2 -> signature must change -> reslice must emit
  // pause G-code instead of reusing stale PersistentSlice::model.
  {
    QSignalSpy finishedSpy(&slice, &SliceService::sliceFinished);
    QSignalSpy failedSpy(&slice, &SliceService::sliceFailed);
    preview.addPauseAtLayer(2);
    const quint64 sigAfterPause = project.plateGeometrySignature(0);
    QVERIFY2(sigAfterPause != sigBefore,
             "Adding a Pause custom G-code tick must change plateGeometrySignature");
    QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() > 0 || failedSpy.count() > 0, 120000);
    E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("pause tick reslice"), finishedSpy, failedSpy);
  }
  const QString pauseGcodePath = slice.plateOutputPath(0);
  {
    QFile f(pauseGcodePath);
    QVERIFY(f.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString text = QString::fromUtf8(f.readAll());
    QVERIFY2(text.contains(QStringLiteral("OWZX_PAUSE_MARKER")),
             "Resliced G-code must contain the pause G-code marker");
  }
  QCOMPARE(preview.tickMarkCount(), 1);
  QCOMPARE(preview.tickAtLayer(2).value(QStringLiteral("type")).toInt(),
           int(OWzx::TickType::PausePrint));

  // Add a ColorChange tick on layer 4 with 0-based extruder=1 (Filament 2).
  // Model storage must use 1-based extruder=2; preview readback must yield 0-based 1.
  {
    QSignalSpy finishedSpy(&slice, &SliceService::sliceFinished);
    QSignalSpy failedSpy(&slice, &SliceService::sliceFailed);
    preview.addColorChangeAtLayer(4, 1, QStringLiteral("#FF0000"));
    QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() > 0 || failedSpy.count() > 0, 120000);
    E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("color change tick reslice"), finishedSpy, failedSpy);
  }
  {
    const auto &info = project.rawModel()->plates_custom_gcodes.at(0);
    bool foundColor = false;
    for (const auto &item : info.gcodes) {
      if (item.type == Slic3r::CustomGCode::ColorChange) {
        foundColor = true;
        QCOMPARE(item.extruder, 2); // 1-based in libslic3r
        QCOMPARE(QString::fromStdString(item.color), QStringLiteral("#FF0000"));
      }
    }
    QVERIFY2(foundColor, "ColorChange item must be written into plates_custom_gcodes");
  }
  QCOMPARE(preview.tickMarkCount(), 2);
  QCOMPARE(preview.tickAtLayer(4).value(QStringLiteral("type")).toInt(),
           int(OWzx::TickType::ColorChange));
  QCOMPARE(preview.tickAtLayer(4).value(QStringLiteral("extruder")).toInt(), 1);
  QCOMPARE(preview.tickAtLayer(4).value(QStringLiteral("color")).toString(),
           QStringLiteral("#FF0000"));

  // Edit the ColorChange tick in place -> verify updated extruder/color survive reslice.
  {
    QSignalSpy finishedSpy(&slice, &SliceService::sliceFinished);
    QSignalSpy failedSpy(&slice, &SliceService::sliceFailed);
    preview.editColorChangeAtLayer(4, 0, QStringLiteral("#00FF00"));
    QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() > 0 || failedSpy.count() > 0, 120000);
    E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("edit color change reslice"), finishedSpy, failedSpy);
  }
  QCOMPARE(preview.tickAtLayer(4).value(QStringLiteral("extruder")).toInt(), 0);
  QCOMPARE(preview.tickAtLayer(4).value(QStringLiteral("color")).toString(),
           QStringLiteral("#00FF00"));

  // Remove the ColorChange tick -> only the Pause tick survives reslice.
  {
    QSignalSpy finishedSpy(&slice, &SliceService::sliceFinished);
    QSignalSpy failedSpy(&slice, &SliceService::sliceFailed);
    preview.removeTickAtLayer(4);
    QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() > 0 || failedSpy.count() > 0, 120000);
    E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("remove color change reslice"), finishedSpy, failedSpy);
  }
  QCOMPARE(preview.tickMarkCount(), 1);
  QVERIFY(preview.tickAtLayer(4).isEmpty());
  QCOMPARE(preview.tickAtLayer(2).value(QStringLiteral("type")).toInt(),
           int(OWzx::TickType::PausePrint));

  const QString finalGcodePath = slice.plateOutputPath(0);
  if (!pauseGcodePath.isEmpty()) QFile::remove(pauseGcodePath);
  if (!finalGcodePath.isEmpty()) QFile::remove(finalGcodePath);
}

void E2EWorkflowTests::incrementalSliceReuseAndScopedInvalidationAndMultiObjectLayerCount()
{
  const QString envProblem = sliceEnvironmentProblem();
  if (!envProblem.isEmpty()) {
    noteEnvironmentSkip(QStringLiteral("incrementalSliceReuseAndScopedInvalidationAndMultiObjectLayerCount"), envProblem);
    QSKIP(qPrintable(envProblem));
  }

  ProjectService project;
  SliceService slice(&project);
  EditorViewModel editor(&project, &slice);

  QVERIFY(project.loadFile(kStlPath));
  QSignalSpy loadSpy(&project, &ProjectService::loadFinished);
  QVERIFY(loadSpy.isValid());
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
  QVERIFY(loadSpy.takeFirst().at(0).toBool());

  applyMinimalPrinterConfig(slice, project);
  QVERIFY(project.setObjectPosition(0, 80.0f, 0.0f, -110.0f));
  QVERIFY(project.clonePlate(0));
  QCOMPARE(project.plateCount(), 2);

  // Slice Plate 0 and Plate 1.
  for (int p = 0; p < 2; ++p) {
    QVERIFY(project.setCurrentPlateIndex(p));
    QSignalSpy fin(&slice, &SliceService::sliceFinished);
    QSignalSpy fail(&slice, &SliceService::sliceFailed);
    slice.startSlice(QStringLiteral("inc_reuse_p%1").arg(p));
    QTRY_VERIFY_WITH_TIMEOUT(fin.count() > 0 || fail.count() > 0, 120000);
    E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("seed plate %1").arg(p), fin, fail);
  }
  const int singleObjLayers = slice.plateLayerCount(0);
  QVERIFY2(singleObjLayers >= 5, "single object plate must report valid layer count");
  QCOMPARE(slice.persistentSliceCount(), 2);
  QCOMPARE(slice.persistentSliceRebuildCount(), 2);
  QCOMPARE(slice.persistentSliceReuseCount(), 0);
  const QString p0Out1 = slice.plateOutputPath(0);
  const QString p1Out1 = slice.plateOutputPath(1);
  QVERIFY(slice.hasCachedPreviewPackage(p1Out1));

  // Plate-scoped config change on Plate 0 must NOT invalidate Plate 1 and must
  // preserve both persistent Slic3r::Print slots.
  editor.invalidateSliceResultsForConfigChange(0);
  QVERIFY(!slice.hasPlateResult(0));
  QVERIFY2(slice.hasPlateResult(1),
           "plate-0 scoped config change must keep plate 1 result valid");
  QVERIFY2(slice.hasCachedPreviewPackage(p1Out1),
           "plate-0 scoped config change must keep plate 1 preview cache hot");
  QCOMPARE(slice.persistentSliceCount(), 2);

  // Global config change invalidates all plate results while preserving both
  // persistent Slic3r::Print slots so reslicing reuses Print::apply incrementally.
  editor.invalidateSliceResultsForConfigChange(-1);
  QVERIFY(!slice.hasPlateResult(0));
  QVERIFY(!slice.hasPlateResult(1));
  QCOMPARE(slice.persistentSliceCount(), 2);

  // Re-slice Plate 0 with a slightly modified config -> persistent Print MUST be reused.
  QVERIFY(project.setCurrentPlateIndex(0));
  {
    QHash<QString, QVariant> cfg;
    cfg.insert(QStringLiteral("printable_height"), 250.0);
    cfg.insert(QStringLiteral("nozzle_diameter"), QVariantList{0.4});
    cfg.insert(QStringLiteral("wall_loops"), 3);
    slice.setMergedPresetConfig(cfg);
  }
  {
    QSignalSpy fin(&slice, &SliceService::sliceFinished);
    QSignalSpy fail(&slice, &SliceService::sliceFailed);
    slice.startSlice(QStringLiteral("inc_reuse_after_cfg"));
    QTRY_VERIFY_WITH_TIMEOUT(fin.count() > 0 || fail.count() > 0, 120000);
    E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("incremental reslice after config edit"), fin, fail);
  }
  QCOMPARE(slice.persistentSliceReuseCount(), 1);
  QCOMPARE(slice.persistentSliceRebuildCount(), 2);
  const QString p0Out2 = slice.plateOutputPath(0);

  // Toolpath-outside domain readiness gate: setting toolpathOutside flips
  // isAllSliceResultsReadyForPrint() false even while the slice is valid.
  QVERIFY(project.setCurrentPlateIndex(1));
  project.setPlateSliceResultValid(1, true);
  QVERIFY(project.isAllSliceResultsReadyForPrint());
  project.setPlateToolpathOutside(0, true);
  QVERIFY(!project.isAllSliceResultsReadyForPrint());
  project.setPlateToolpathOutside(0, false);
  QVERIFY(project.isAllSliceResultsReadyForPrint());
  QVERIFY(project.setCurrentPlateIndex(0));

  // Multi-object layer count accuracy: add a second object on Plate 0 -> layer count
  // must equal singleObjLayers (NOT 2 * singleObjLayers).
  const int dupIdx = project.duplicateObject(0);
  QVERIFY(dupIdx >= 0);
  project.setObjectPlateForIndex(dupIdx, 0);
  QVERIFY(project.setObjectPosition(dupIdx, 150.0f, 0.0f, -110.0f));
  {
    QSignalSpy fin(&slice, &SliceService::sliceFinished);
    QSignalSpy fail(&slice, &SliceService::sliceFailed);
    slice.startSlice(QStringLiteral("multi_obj_layer_count"));
    QTRY_VERIFY_WITH_TIMEOUT(fin.count() > 0 || fail.count() > 0, 120000);
    E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("two-object plate slice"), fin, fail);
  }
  QCOMPARE(slice.plateLayerCount(0), singleObjLayers);
  const QString p0Out3 = slice.plateOutputPath(0);

  for (const QString &p : {p0Out1, p1Out1, p0Out2, p0Out3})
    if (!p.isEmpty()) QFile::remove(p);
}

void E2EWorkflowTests::invalidHeightsFailBeforePrintApply_data()
{
  QTest::addColumn<QString>("key");
  QTest::addColumn<double>("height");
  QTest::newRow("negative layer") << QStringLiteral("layer_height") << -0.1;
  QTest::newRow("zero first layer") << QStringLiteral("initial_layer_print_height") << 0.0;
}

void E2EWorkflowTests::invalidHeightsFailBeforePrintApply()
{
  QFETCH(QString, key);
  QFETCH(double, height);
  ProjectService project;
  SliceService slice(&project);
  QSignalSpy loaded(&project, &ProjectService::loadFinished);
  QVERIFY(project.loadFile(kObjPath));
  QTRY_VERIFY_WITH_TIMEOUT(!loaded.isEmpty(), 10000);
  QVERIFY(loaded.first().first().toBool());
  QVERIFY(ensureModelOnBed(project));
  slice.setMergedPresetConfig({{key, height}});
  QSignalSpy failed(&slice, &SliceService::sliceFailed);
  QSignalSpy finished(&slice, &SliceService::sliceFinished);
  slice.startSlice(QStringLiteral("invalid_height"));
  QTRY_VERIFY_WITH_TIMEOUT(!failed.isEmpty() || !finished.isEmpty(), 5000);
  QCOMPARE(finished.count(), 0);
  QCOMPARE(failed.count(), 1);
  const QString reason = failed.first().first().toString();
  QVERIFY2(reason.contains(key), qPrintable(reason));
  QVERIFY(slice.outputPath().isEmpty());
}

void E2EWorkflowTests::test_multiNozzleSliceExportsGcode3mfNozzleMetadata()
{
  if (const QString envProblem = sliceEnvironmentProblem(); !envProblem.isEmpty()) {
    noteEnvironmentSkip(QStringLiteral("test_multiNozzleSliceExportsGcode3mfNozzleMetadata"),
                        envProblem);
    QSKIP(qPrintable(QStringLiteral("E2E slicing prerequisites missing: %1").arg(envProblem)));
  }

  ProjectService project;
  SliceService slice(&project);

  // Two objects on the plate, one per extruder: the base fixture cube prints
  // with filament 1, a second primitive cube (10 mm) is assigned filament 2,
  // so BOTH nozzle groups are active in the grouping result.
  QVERIFY(project.loadFile(kObjPath));
  waitImportFinished(project);
  QVERIFY(project.addPrimitiveToPlate(kPrimCube) >= 0);
  QVERIFY(project.setVolumeExtruderId(1, 0, 2));
  // Mixed-nozzle printer: distinct per-extruder nozzle diameters + per-slot
  // filament values (upstream full_fff_config with two filament slots).
  slice.setBedShape({QPointF(0, 0), QPointF(220, 0), QPointF(220, 220),
                     QPointF(0, 220)});
  QHash<QString, QVariant> cfg;
  cfg.insert(QStringLiteral("printable_height"), 250.0);
  cfg.insert(QStringLiteral("nozzle_diameter"), QVariantList{0.4, 0.6});
  // Upstream validates percentage widths against the largest nozzle, but
  // requires that a bridge fit the smallest nozzle on this mixed machine.
  cfg.insert(QStringLiteral("bridge_line_width"), 0.4);
  cfg.insert(QStringLiteral("flush_volumes_matrix"),
             QVariantList{0.0, 280.0, 280.0, 0.0});
  slice.setMergedPresetConfig(cfg);
  QHash<QString, QVariant> slot;
  slot.insert(QStringLiteral("filament_diameter"), 1.75);
  slot.insert(QStringLiteral("filament_type"), QStringLiteral("PLA"));
  slot.insert(QStringLiteral("nozzle_temperature"), 220.0);
  slice.setFilamentSlots(QStringList{QStringLiteral("Slot A"), QStringLiteral("Slot B")},
                         QList<QHash<QString, QVariant>>{slot, slot},
                         QStringList{QStringLiteral("#FF4000"), QStringLiteral("#40FF40")});
  // The plate authors the filament -> extruder assignment the slice consumes
  // (multi-nozzle batch A plumbing: SliceConfigBuilder propagates these into
  // the exact upstream config keys).
  QVERIFY(project.setPlateFilamentMap(0, int(OWzx::FilamentMapMode::fmmManual),
                                      QList<int>{1, 2}));
  QVERIFY(project.setPlateFilamentNozzleMap(0, QList<int>{0, 1}));
  QVERIFY(project.setPlateFilamentVolumeMap(0, QList<int>{0, 0}));
  QVERIFY(ensureModelOnBed(project));

  // ── Real slice: the engine grouping result must be captured ──────────
  QSignalSpy finished(&slice, &SliceService::sliceFinished);
  QSignalSpy failed(&slice, &SliceService::sliceFailed);
  slice.startSlice(QStringLiteral("multi_nozzle_export"));
  QTRY_VERIFY_WITH_TIMEOUT(finished.count() > 0 || failed.count() > 0, 180000);
  E2E_REQUIRE_SLICE_SUCCEEDED(QStringLiteral("multi-nozzle slice"), finished, failed);

  const QString outputPath = slice.outputPath();
  QVERIFY2(!outputPath.isEmpty() && QFileInfo::exists(outputPath),
           qPrintable(QStringLiteral("slice output missing: %1").arg(outputPath)));

  // Both filaments must be actually used (the export only lists used slots).
  const QMap<int, OWzx::PlateSliceExportInfo> infoByPlate = slice.plateSliceInfos();
  QVERIFY2(infoByPlate.contains(0) && infoByPlate[0].valid,
           "the slice must capture the plate slice_info");
  const OWzx::PlateSliceExportInfo &info = infoByPlate[0];
  QCOMPARE(info.filaments.size(), 2);
  QVERIFY2(info.nozzleGroupResult.has_value(),
           "the engine must produce a layered nozzle grouping result for a "
           "2-extruder slice");
  QVERIFY2(!info.nozzles.isEmpty(),
           "the capture must record the used nozzle list");
  QStringList mapText;
  for (int m : info.filamentMaps)
    mapText << QString::number(m);
  QVERIFY2(info.filamentMaps == (QVector<int>{1, 2}),
           qPrintable(QStringLiteral("post-slice filament map must be [1,2], got [%1]")
                          .arg(mapText.join(QStringLiteral(", ")))));

  // ── Export the .gcode.3mf and inspect Metadata/slice_info.config ─────
  const QString destPath = QDir::tempPath()
      + QStringLiteral("/owzx_multi_nozzle_%1.gcode.3mf")
            .arg(QCoreApplication::applicationPid());
  project.setPlateSliceResultValid(0, true);
  bool exported = false;
  QString exportError;
  try {
    exported = project.exportGcode3mf(0, destPath, outputPath, infoByPlate);
  } catch (const std::exception &e) {
    exportError = QString::fromUtf8(e.what());
  }
  QVERIFY2(exported,
           qPrintable(QStringLiteral("gcode.3mf export must succeed: %1")
                          .arg(exportError)));

  mz_zip_archive archive;
  mz_zip_zero_struct(&archive);
  QVERIFY2(Slic3r::open_zip_reader(&archive, QDir::toNativeSeparators(destPath).toStdString()),
           "exported .gcode.3mf must be a readable zip archive");
  const int sliceInfoIndex =
      mz_zip_reader_locate_file(&archive, "Metadata/slice_info.config", nullptr, 0);
  QVERIFY2(sliceInfoIndex >= 0, "archive must contain Metadata/slice_info.config");
  mz_zip_archive_file_stat stat;
  QVERIFY(mz_zip_reader_file_stat(&archive, static_cast<mz_uint>(sliceInfoIndex), &stat));
  QByteArray xmlBytes(static_cast<int>(stat.m_uncomp_size), Qt::Uninitialized);
  QVERIFY(mz_zip_reader_extract_to_mem(&archive, static_cast<mz_uint>(sliceInfoIndex),
                                       xmlBytes.data(), xmlBytes.size(), 0));
  Slic3r::close_zip_reader(&archive);
  const QString xml = QString::fromUtf8(xmlBytes);

  // Distinct per-nozzle metadata: both groups emit <nozzle/> tags with their
  // own diameter (0.4 / 0.6 mm), and both <filament/> rows carry their group
  // id + nozzle attributes.
  QVERIFY2(xml.contains(QStringLiteral("nozzle_diameter=\"0.4\"")),
           qPrintable(QStringLiteral("0.4 mm nozzle missing, xml tail: %1")
                          .arg(xml.right(1200))));
  QVERIFY2(xml.contains(QStringLiteral("nozzle_diameter=\"0.6\"")),
           "0.6 mm nozzle missing");
  QVERIFY2(xml.contains(QStringLiteral("group_id=\"0\"")), "filament 0 group missing");
  QVERIFY2(xml.contains(QStringLiteral("group_id=\"1\"")), "filament 1 group missing");
  QVERIFY2(xml.contains(
               QStringLiteral("<nozzle id=\"0\" extruder_id=\"1\" nozzle_diameter=\"0.4\"")),
           qPrintable(QStringLiteral("extruder 1 nozzle tag missing, xml tail: %1")
                          .arg(xml.right(1200))));
  QVERIFY2(xml.contains(
               QStringLiteral("<nozzle id=\"1\" extruder_id=\"2\" nozzle_diameter=\"0.6\"")),
           "extruder 2 nozzle tag missing");
  QVERIFY2(xml.contains(QStringLiteral("volume_type=\"Standard\"")),
           "nozzle volume types must be recorded");

  QFile::remove(destPath);
  QFile::remove(outputPath);
}

namespace {
// B5-A checkerboard gray map (64x64 default): a genuine two-level step height
// map, mid-level 0 so every texel displaces OUTWARD (upstream height-map
// convention, TextureDisplacementLayer::midlevel).
QByteArray makeTextureCheckerGray(int width, int height, int cell)
{
  QByteArray gray;
  gray.reserve(width * height);
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x) {
      const bool on = ((x / cell) + (y / cell)) % 2 == 0;
      gray.append(char(on ? 255 : 0));
    }
  return gray;
}
} // namespace

void E2EWorkflowTests::test_texture_displacement_bake_displaces_undoes_and_slices()
{
  // B5-A (v2.5.3 texture displacement): the full bake chain over the REAL
  // upstream engine -- build_texture_displacement (the TextureBake pipeline)
  // runs off the GUI thread through TextureDisplacementService, commits under
  // an undoable ObjectSnapshotCommand, and the displaced mesh slices cleanly.
  ProjectService project;
  SliceService slice(&project);
  UndoRedoManager undoManager;

  // Load the fixture first: the slice gate stamps sourceFilePath from the
  // last real file load (the collision E2E uses the same protocol), then the
  // 20mm cube replaces it as the baked object.
  QVERIFY(project.loadFile(kStlPath));
  QSignalSpy loadSpy(&project, &ProjectService::loadFinished);
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
  QVERIFY(project.deleteObject(0));
  QVERIFY(project.addPrimitiveToPlate(0, {20.0, 20.0, 20.0}) >= 0);
  const int objectIndex = project.modelCount() - 1;
  QVERIFY(objectIndex >= 0);

  OWzx::TextureDisplacementService svc(&project);
  svc.setUndoRedoManager(&undoManager);

  const QByteArray gray = makeTextureCheckerGray(64, 64, 8);
  QCOMPARE(gray.size(), 64 * 64);
  QVERIFY(svc.addTextureLayerFromGray(objectIndex, 0, QStringLiteral("b5a_checker"),
                                      64, 64, gray) >= 0);
  // Depth 0.8mm on a 20mm cube: far above tolerance, far below folding risk.
  QVERIFY(svc.updateTextureLayerParam(objectIndex, 0, 0, QStringLiteral("depth_mm"), 0.8));

  // Paint the WHOLE cube as the layer-0 patch (every facet ENFORCER in slot 0
  // -- the same write route the paint gizmo's stroke commit takes).
  {
    auto mesh = project.volumeMeshTriangleMesh(objectIndex, 0);
    QVERIFY(mesh != nullptr);
    const int facetCount = int(mesh->its.indices.size());
    QVERIFY(facetCount >= 12);
    Slic3r::TriangleSelector selector(*mesh);
    for (int f = 0; f < facetCount; ++f)
      selector.set_facet(f, Slic3r::EnforcerBlockerType::ENFORCER);
    QVERIFY(project.writePaintToModelVolume(objectIndex, 0,
                                            PaintKind::TextureDisplacement, selector, 0));
  }
  QVERIFY(project.hasPaintOnModelVolume(objectIndex, 0,
                                        PaintKind::TextureDisplacement, 0));

  // Pre-bake reference geometry.
  auto preIts = project.volumeMeshIts(objectIndex, 0);
  QVERIFY(preIts != nullptr);
  const size_t preTriangles = preIts->indices.size();
  const size_t preVertices = preIts->vertices.size();
  Slic3r::BoundingBoxf3 preBox;
  for (const auto &v : preIts->vertices)
    preBox.merge(Slic3r::Vec3d(v.cast<double>()));

  // ── Preview pipeline (async, no simplification): the mesh lands in C++. ──
  QSignalSpy previewSpy(&svc, &OWzx::TextureDisplacementService::previewReady);
  QSignalSpy progressSpy(&svc, &OWzx::TextureDisplacementService::progressChanged);
  QVERIFY(svc.requestPreview(objectIndex, 0));
  QTRY_VERIFY_WITH_TIMEOUT(previewSpy.count() > 0, 120000);
  auto preview = svc.previewMesh(objectIndex, 0);
  QVERIFY2(preview != nullptr,
           "the preview mesh must be cached in C++ after previewReady");
  QVERIFY2(preview->vertices.size() > preVertices,
           "the preview must refine the flat cube (adaptive subdivision ran)");

  // ── Real async bake ──
  QSignalSpy bakeSpy(&svc, &OWzx::TextureDisplacementService::bakeFinished);
  QVERIFY(svc.requestBake(objectIndex, 0));
  QTRY_VERIFY_WITH_TIMEOUT(bakeSpy.count() > 0, 180000);
  const QList<QVariant> bakeArgs = bakeSpy.takeFirst();
  QCOMPARE(bakeArgs.at(0).toInt(), objectIndex);
  QCOMPARE(bakeArgs.at(1).toInt(), 0);
  QVERIFY2(bakeArgs.at(2).toBool(),
           qPrintable(QStringLiteral("bake must succeed, error: %1")
                          .arg(bakeArgs.at(3).toString())));
  QVERIFY2(progressSpy.count() > 0, "the bake must report throttled progress");

  // Displaced geometry genuinely differs from the flat cube: the refined
  // topology grew AND the surface moved outward by the relief.
  auto postIts = project.volumeMeshIts(objectIndex, 0);
  QVERIFY(postIts != nullptr);
  QVERIFY2(postIts->vertices.size() != preVertices,
           "pipeline_v2 refines+decimates: the baked vertex set must differ");
  Slic3r::BoundingBoxf3 postBox;
  for (const auto &v : postIts->vertices)
    postBox.merge(Slic3r::Vec3d(v.cast<double>()));
  float maxVertexDelta = 0.f;
  for (size_t v = 0; v < std::min(preIts->vertices.size(), postIts->vertices.size()); ++v)
    maxVertexDelta = std::max(maxVertexDelta,
                              (preIts->vertices[v] - postIts->vertices[v]).cwiseAbs().maxCoeff());
  QVERIFY2(maxVertexDelta > 0.05f,
           qPrintable(QStringLiteral("the surface must genuinely move (max delta %1mm)")
                          .arg(maxVertexDelta)));
  QVERIFY2(postBox.max.z() > preBox.max.z() + 0.05,
           qPrintable(QStringLiteral("the relief must raise the top face (z %1 -> %2)")
                          .arg(preBox.max.z()).arg(postBox.max.z())));

  // ── Undo restores the EXACT pre-bake mesh; redo re-applies the relief. ──
  undoManager.undo();
  auto undoneIts = project.volumeMeshIts(objectIndex, 0);
  QVERIFY(undoneIts != nullptr);
  QCOMPARE(undoneIts->indices.size(), preTriangles);
  QCOMPARE(undoneIts->vertices.size(), preVertices);
  bool exactRestore = true;
  for (size_t v = 0; exactRestore && v < preVertices; ++v)
    exactRestore =
        (undoneIts->vertices[v] - preIts->vertices[v]).cwiseAbs().maxCoeff() < 1e-6f;
  QVERIFY2(exactRestore, "undo must restore the exact pre-bake vertex positions");
  // The undo snapshot carries the layer stack back too (bake commit cleared
  // the consumed masks -> undo restores them with the original mesh).
  QVERIFY(project.hasPaintOnModelVolume(objectIndex, 0,
                                        PaintKind::TextureDisplacement, 0));

  undoManager.redo();
  auto redoneIts = project.volumeMeshIts(objectIndex, 0);
  QVERIFY(redoneIts != nullptr);
  QCOMPARE(redoneIts->indices.size(), postIts->indices.size());
  QCOMPARE(redoneIts->vertices.size(), postIts->vertices.size());
  QVERIFY2(redoneIts->indices.size() == postIts->indices.size(),
           "redo must restore the displaced topology");
  // The undo/redo payload is a single-object 3MF snapshot (ObjectSnapshotCommand):
  // bbs_3mf re-derives the volume frame on load, so the displaced mesh comes
  // back in a volume-local frame shifted rigidly (the stored instance/volume
  // transforms carry the world placement). Identity of the mesh = topology +
  // geometry up to that rigid offset, at float32 storage precision.
  Slic3r::BoundingBoxf3 redoBox;
  for (const auto &v : redoneIts->vertices)
    redoBox.merge(Slic3r::Vec3d(v.cast<double>()));
  const Slic3r::Vec3d frameOffset =
      (postBox.min + postBox.max) * 0.5 - (redoBox.min + redoBox.max) * 0.5;
  float redoDrift = 0.f;
  for (size_t v = 0; v < std::min(postIts->vertices.size(), redoneIts->vertices.size()); ++v) {
    const Slic3r::Vec3f realigned =
        redoneIts->vertices[v] + Slic3r::Vec3f(frameOffset.cast<float>());
    redoDrift = std::max(redoDrift,
                         (realigned - postIts->vertices[v]).cwiseAbs().maxCoeff());
  }
  QVERIFY2(redoDrift < 1e-3f,
           qPrintable(QStringLiteral("redo must re-apply the displaced mesh (drift %1mm)")
                          .arg(redoDrift)));

  // ── The baked displaced mesh slices cleanly into valid G-code. ──
  applyMinimalPrinterConfig(slice, project);
  QList<QString> warnings;
  const PreciseSeamSliceOutcome out = sliceAndReadGcode(slice, project, "b5a_baked", &warnings);
  QVERIFY2(out.ok,
           qPrintable(QStringLiteral("baked displaced mesh slice failed: %1")
                          .arg(out.failReason)));
  QVERIFY2(out.gcode.contains(QStringLiteral(";TYPE:"), Qt::CaseInsensitive) &&
               out.gcode.contains(QStringLiteral("G1"), Qt::CaseInsensitive),
           "the G-code must carry extrusion moves and type comments");
}

QTEST_MAIN(E2EWorkflowTests)
#include "E2EWorkflowTests.moc"
