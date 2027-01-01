// PreviewParserTests — Phase 55-01 Wave 0 scaffold.
//
// Audit/anchor tests for the OrcaSlicer ;TYPE: parser path and the upstream
// EViewType / EGCodeExtrusionRole coverage that Plan 02 raises to a green
// state. Plan 01 only lands the foundation: a deterministic fixture
// (tests/fixtures/orca_sample.gcode) and this test target so Plan 02 has a
// place to land its assertions.
//
// AUTOMOC caveat (v3.0 retrospective, see ViewModelSmokeTests CMake comment):
// single-file QtTest with cpp-internal Q_OBJECT has weak moc dependency
// tracking. After adding a new private slot here, re-run cmake configure (the
// canonical verify script does this) or delete
//   build/PreviewParserTests_autogen/timestamp
// before rebuilding, otherwise the new slot silently does not execute.
//
// Upstream references:
//   - ;TYPE: role strings:  libslic3r/ExtrusionEntity.cpp:583-639 (role_to_string / string_to_role)
//   - EViewType: GAP-3 + view-mode-toolbar -- viewModes() carries the full
//     upstream view_type_items dropdown (16 items, GCodeViewer.cpp:1119-1135,
//     strings from :66-104) in EViewType value order (row == enum value);
//     Tool is hidden upstream (appended after the string table, :1145) and
//     FilamentId stays internal, so neither gets a row.
//   - EGCodeExtrusionRole:  libvgcode/include/Types.hpp:131-157 (canonical Qt6 index)

#ifdef HAS_LIBSLIC3R
#include <libslic3r/GCode/GCodeProcessor.hpp>
#include <libslic3r/GCodeWriter.hpp>
#include <libslic3r/Model.hpp>
#endif

#include <tbb/global_control.h>
#include <QDir>
#include <QFile>
#include <QString>
#include <QStringList>
#include <QTemporaryFile>
#include <QThreadPool>
#include <QtTest>
#ifdef Q_OS_MACOS
#include <QScopeGuard>
#include <sys/mman.h>
#endif
#include <cmath>
#include <cstring>
#include <future>

#include "core/rendering/SceneRenderStore.h"
#include "core/services/PreviewRenderPackage.h"
#include "core/services/ProjectService.h"
#include "core/services/SliceService.h"
#include "core/services/Slic3rEngineMutex.h"
#include "core/viewmodels/EditorViewModel.h"
#include "core/viewmodels/PreviewViewModel.h"

#ifdef HAS_LIBSLIC3R
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QSignalSpy>
#include <QVector>
#endif

class PreviewParserTests final : public QObject
{
  Q_OBJECT

private slots:
#ifdef HAS_LIBSLIC3R
  void formatterPreservesPrecisionAtWideDivisionBoundary();
  void processorRoleTotalsSurviveLedgerAndStealthChanges();
#endif
  void externalMotionClockHandlesPaddedVerbsAndUnterminatedLines();
  void externalPrimeLinesKeepGeometryWithoutAddingALayer();
  void unmarkedExtrusionsStillInferLayersFromZ();
  void plateFileRebuildOffsetsSegmentsAndMarkersOnlyOnce();
  void sharedGcodePathKeepsPlatePackagesAndSourceIndicesSeparate();
  void test_fixture_has_expected_role_coverage();
  void test_role_string_mapping_covers_upstream_enum();
  void test_view_modes_match_upstream_sixteen();
  void test_view_mode_availability_all_upstream_rows_available();
  void test_summary_mode_has_no_gradient_legend();
  void test_divergent_role_colors_correct();
  void test_all_view_modes_keep_valid_gcv1_payload();
  // Phase 238 (PREV-03): retract/unretract/wipe/seam move classification.
  void test_prev03_move_kind_classification();
  void test_prev03_seam_detected_on_closed_outer_wall_loop();
  void test_prev03_move_kind_toggles_repack_payload();
  // Phase 238 (PREV-05): filament split, stealth time, filament price.
  void test_prev05_filament_split_model_support_flushed_tower();
  void test_prev05_stealth_time_comment_and_estimate_flag();
  void reopenedGcodeUsesFooterTotalsForBothTimeModes();
  void externalTimeFallbackIncludesDwellAndDoesNotLeakBetweenFiles();
  void densePreviewSourceRows();
  void partitionedSourceRowsPreserveOrder();
  void externalElapsedAnchorsPreserveIntervalsAndTrailingMoves();
  void invalidExternalTimesAndPartialLayersKeepMotionFallback();
  void test_prev05_filament_price_from_config_block();
  // Phase 238 (PREV-06): configured extruder colors + legend visibility.
  void test_prev06_configured_extruder_colors_override_fixed_cycle();
  void test_prev06_extruder_visibility_gates_filament_payload();
  // P17.9: G90/G91 relative positioning, G2/G3 arc segmentation, G4 dwell.
  void test_prev09_g91_relative_positioning_seam();
  void test_prev09_g2_arc_segments_into_chords();
  void relativeAxesKeepMachinePosition();
  void arcMotion_data();
  void arcMotion();
  void arcEndsAtCommandedExtruderPosition();
  void test_prev09_g4_dwell_adds_time();
  // P17.1: hidden FilamentId mode (upstream 12-mode truth).
  void test_prev01_filamentid_mode_hidden_and_pseudo_color();
  // P17.4: retract/unretract default hidden (upstream GCodeViewer.hpp:324).
  void test_prev04_retract_unretract_default_hidden();
  // P17.3: 10-step gradient legend rows with values.
  void test_prev03_gradient_stops_ten_rows();
  // Wave 5: vertical layer direction and IMSlider one-layer/wheel semantics.
  void test_wave5_layer_slider_semantics();
  // Wave 5: upstream update_by_mode visibility gates.
  void test_wave5_preview_visibility_gates();
  void test_wave5_marker_and_tick_payloads_are_data_backed();
  // Batch 3A: ghost-shell visibility toggle (upstream GCodeViewer::Shells).
  void test_batch3a_show_shells_toggle_and_view_state();
  // P1 (preview direct hand-off): slice -> preview through the structured
  // GCodeProcessorResult, locked field-by-field against the text re-parse of
  // the same exported file (层表/move 表/角色/线宽), plus the consume-once /
  // release / deferred source-window invariants.
  void test_p1_direct_result_matches_text_parse();
  void test_p1_direct_handoff_releases_and_defers_source_window();
  // Phase B: off-thread PreviewRenderPackage LRU cache, disk staleness
  // invalidation, and zero-reparse multi-plate switching.
  void test_plate_preview_cache_lru_eviction_and_file_invalidation();
  void test_multi_plate_switch_hits_preview_cache_without_text_reparse();
  void oversizedPackagesStayWithConsumers();
  void ninePlateColdRotationAndSupersession();
  void externalRequestLifetime();
  void test_conflict_result_propagates_to_package_and_viewmodel();
  void test_conflict_layer_resolution_boundaries();
  // 5.2 batch A1 close-out: the engine really produces the conflict result
  // from real overlapping geometry (permanent closure of the stale
  // "slice side must produce it first" premise), and the Jump-to-Prepare /
  // contained-in-bed residuals.
  void sliceConflictEndToEnd();
  void conflictLocateResolvesBothObjects();
  void test_layer_time_and_cumulative_semantics();
  void test_playback_animation_behavior();
  void test_move_slider_and_stats_chart_sync_contract();
  // Batch 3B: top-layer sequential stepping (upstream SequentialSlider
  // enabled range), speed legend in mm/s, imperial length-only gating,
  // ColorPrint bands, external parser flow/height fixes, per-extruder
  // stats with explicit prices, silent-mode dataset switching, and the
  // ColorChange tick round trip.
  void test_batch3b_top_layer_move_window();
  void test_batch3b_speed_legend_mm_per_s();
  void test_batch3b_imperial_length_only_legend_gating();
  void test_batch3b_colorprint_bands_recolor_segments();
  void test_batch3b_external_actual_flow_and_derived_layer_height();
  void test_batch3b_per_extruder_density_and_explicit_zero_price();
  void test_batch3b_stealth_mode_switches_time_datasets();
  void test_batch3b_color_change_tick_round_trip();
  // Batch 4A: vertical-rail color bands (layerRailBands) + the persistent
  // handle badge text (layerRailBadgeText, mm/in).
  void test_batch4a_layer_rail_color_bands_split_on_color_change();
  void test_batch4a_layer_rail_badge_text_mm_and_inch();
  void rc07GcodeAndPreviewEdgeCases();
  void freshSliceAndReopenedGcodeMatchRoleTimeBreakdown();
  void externalKlipperVelocityLimitAndStealthRoleBreakdown();

private:
  QString fixturePath() const;
  QString readFixture() const;
  // Phase 238: write synthetic gcode to a temp file and return its path.
  // The RAII guard removes the file even when QVERIFY aborts mid-test.
  struct TempGcode
  {
    QString path;
    ~TempGcode()
    {
      if (!path.isEmpty())
        QFile::remove(path);
    }
  };
  TempGcode writeTempGcode(const QString &content) const;
  // Segment count from the GCV1 payload header (int32 at offset 4).
  static int gcvSegmentCount(const QByteArray &payload);
};

QString PreviewParserTests::fixturePath() const
{
  // QT_TESTCASE_SOURCEDIR is ${CMAKE_SOURCE_DIR} (see CMakeLists.txt).
  return QDir(QStringLiteral(QT_TESTCASE_SOURCEDIR))
      .filePath(QStringLiteral("tests/fixtures/orca_sample.gcode"));
}

QString PreviewParserTests::readFixture() const
{
  QFile f(fixturePath());
  if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
    return {};
  return QString::fromUtf8(f.readAll());
}

// Green at end of Plan 01. Guards the fixture so Plan 02 cannot accidentally
// shrink the role coverage that the parser tests rely on.
void PreviewParserTests::test_fixture_has_expected_role_coverage()
{
  const QString body = readFixture();
  QVERIFY2(!body.isEmpty(), "tests/fixtures/orca_sample.gcode should be readable");
  QVERIFY2(QFile::exists(fixturePath()), "fixture path should resolve");

  const QStringList requiredRoles{
      QStringLiteral("Inner wall"),
      QStringLiteral("Outer wall"),
      QStringLiteral("Sparse infill"),
      QStringLiteral("Bridge"),
      QStringLiteral("Support"),
      QStringLiteral("Skirt"),
      QStringLiteral("Prime tower"),
  };
  for (const QString &role : requiredRoles)
  {
    const QString needle = QStringLiteral(";TYPE:") + role;
    QVERIFY2(body.contains(needle),
             qPrintable(QStringLiteral("fixture missing ;TYPE:%1 block").arg(role)));
  }

  // Two layers and at least one tool change so Plan 04 layer-range and
  // tool-change regression assertions have data to work against.
  QVERIFY2(body.contains(QStringLiteral(";LAYER:0")), "fixture needs ;LAYER:0");
  QVERIFY2(body.contains(QStringLiteral(";LAYER:1")), "fixture needs ;LAYER:1");
}

// GREEN since Plan 55-02: PreviewViewModel::roleForType maps each upstream
// ;TYPE: display string DIRECTLY to its canonical libvgcode EGCodeExtrusionRole
// index (NOT the libslic3r ExtrusionRole integer -- the two enums diverge past
// index 6; see 55-RESEARCH.md Pitfall 6). The divergent indices (Ironing->7,
// Bottom surface->15, etc.) are asserted explicitly as the regression guard.
void PreviewParserTests::test_role_string_mapping_covers_upstream_enum()
{
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);

  // Indices 0..6 are identical across both enums; 7..18 diverge.
  QCOMPARE(preview.roleForType(QStringLiteral("Inner wall")), 1);
  QCOMPARE(preview.roleForType(QStringLiteral("Outer wall")), 2);
  QCOMPARE(preview.roleForType(QStringLiteral("Overhang wall")), 3);
  QCOMPARE(preview.roleForType(QStringLiteral("Sparse infill")), 4);
  QCOMPARE(preview.roleForType(QStringLiteral("Internal solid infill")), 5);
  QCOMPARE(preview.roleForType(QStringLiteral("Top surface")), 6);
  // Divergent roles -- the libslic3r integer would be WRONG here.
  QCOMPARE(preview.roleForType(QStringLiteral("Ironing")), 7);              // NOT 8
  QCOMPARE(preview.roleForType(QStringLiteral("Bridge")), 8);               // NOT 9
  QCOMPARE(preview.roleForType(QStringLiteral("Gap infill")), 9);           // NOT 11
  QCOMPARE(preview.roleForType(QStringLiteral("Skirt")), 10);               // NOT 12
  QCOMPARE(preview.roleForType(QStringLiteral("Support")), 11);             // NOT 14
  QCOMPARE(preview.roleForType(QStringLiteral("Support interface")), 12);   // NOT 15
  QCOMPARE(preview.roleForType(QStringLiteral("Prime tower")), 13);         // NOT 17
  QCOMPARE(preview.roleForType(QStringLiteral("Custom")), 14);              // NOT 18
  QCOMPARE(preview.roleForType(QStringLiteral("Bottom surface")), 15);      // NOT 7
  QCOMPARE(preview.roleForType(QStringLiteral("Internal Bridge")), 16);     // NOT 10
  QCOMPARE(preview.roleForType(QStringLiteral("Brim")), 17);                // NOT 13
  QCOMPARE(preview.roleForType(QStringLiteral("Support transition")), 18);  // NOT 16
  QCOMPARE(preview.roleForType(QStringLiteral("Multiple")), 19);
  // Travel / unrecognized -> 0 (None).
  QCOMPARE(preview.roleForType(QStringLiteral("")), 0);
  QCOMPARE(preview.roleForType(QStringLiteral("Nonexistent role")), 0);
}

// GREEN since view-mode-toolbar (PREVIEW-VIEWMODES-16): viewModes() returns
// the full upstream GCodeViewer view_type_items dropdown -- 16 items with the
// exact get_view_type_string display names (GCodeViewer.cpp:66-104,
// membership from update_by_mode :1119-1135). Row order is the EViewType
// value order, NOT the upstream visual order (Summary first), because the
// row index must equal the EViewType constant (viewModeIndex_ doubles as the
// recolor switch key); rows 0..9 keep the historical GAP-3 prefix.
void PreviewParserTests::test_view_modes_match_upstream_sixteen()
{
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);

  const QStringList modes = preview.viewModes();
  const QStringList upstream = {
      QStringLiteral("Line Type"),        // FeatureType  (upstream row 1)
      QStringLiteral("Filament"),         // ColorPrint   (upstream row 2)
      QStringLiteral("Speed"),            // Feedrate     (upstream row 3)
      QStringLiteral("Layer Height"),     // Height       (upstream row 7)
      QStringLiteral("Line Width"),       // Width        (upstream row 8)
      QStringLiteral("Flow"),             // VolumetricRate (upstream row 9)
      QStringLiteral("Layer Time"),       // LayerTime    (upstream row 11)
      QStringLiteral("Layer Time (log)"), // LayerTimeLog (upstream row 12)
      QStringLiteral("Fan Speed"),        // FanSpeed     (upstream row 13)
      QStringLiteral("Temperature"),      // Temperature  (upstream row 14)
      QStringLiteral("Summary"),          // Summary      (upstream row 0)
      QStringLiteral("Actual Speed"),     // ActualSpeed  (upstream row 4)
      QStringLiteral("Acceleration"),     // Acceleration (upstream row 5)
      QStringLiteral("Jerk"),             // Jerk         (upstream row 6)
      QStringLiteral("Actual Flow"),      // ActualVolumetricFlowRate (row 10)
      QStringLiteral("Pressure Advance"), // PressureAdvance (upstream row 15)
  };
  QCOMPARE(modes.size(), 16);
  for (int i = 0; i < upstream.size(); ++i) {
    QVERIFY2(modes.at(i) == upstream.at(i),
             qPrintable(QStringLiteral("viewModes()[%1] should be '%2' (EViewType order), got '%3'")
                            .arg(i).arg(upstream.at(i), modes.at(i))));
  }
  // Hidden modes must not resurface as dropdown rows.
  QVERIFY2(!modes.contains(QStringLiteral("Tool")),
           "Tool is hidden upstream (appended after the string table, GCodeViewer.cpp:1145)");
  QVERIFY2(!modes.contains(QStringLiteral("FilamentId")),
           "FilamentId stays internal (no upstream dropdown row)");
  // The dropdown row index must equal the EViewType constant for every row so
  // viewModeIndex_ doubles as the combo row and the recolor switch key.
  QCOMPARE(modes.indexOf(QStringLiteral("Line Type")), int(PreviewViewModel::VT_LineType));
  QCOMPARE(modes.indexOf(QStringLiteral("Filament")), int(PreviewViewModel::VT_Filament));
  QCOMPARE(modes.indexOf(QStringLiteral("Speed")), int(PreviewViewModel::VT_Speed));
  QCOMPARE(modes.indexOf(QStringLiteral("Layer Height")), int(PreviewViewModel::VT_Height));
  QCOMPARE(modes.indexOf(QStringLiteral("Line Width")), int(PreviewViewModel::VT_Width));
  QCOMPARE(modes.indexOf(QStringLiteral("Flow")), int(PreviewViewModel::VT_Flow));
  QCOMPARE(modes.indexOf(QStringLiteral("Layer Time")), int(PreviewViewModel::VT_LayerTime));
  QCOMPARE(modes.indexOf(QStringLiteral("Layer Time (log)")), int(PreviewViewModel::VT_LayerTimeLog));
  QCOMPARE(modes.indexOf(QStringLiteral("Fan Speed")), int(PreviewViewModel::VT_FanSpeed));
  QCOMPARE(modes.indexOf(QStringLiteral("Temperature")), int(PreviewViewModel::VT_Temperature));
  QCOMPARE(modes.indexOf(QStringLiteral("Summary")), int(PreviewViewModel::VT_Summary));
  QCOMPARE(modes.indexOf(QStringLiteral("Actual Speed")), int(PreviewViewModel::VT_ActualSpeed));
  QCOMPARE(modes.indexOf(QStringLiteral("Acceleration")), int(PreviewViewModel::VT_Acceleration));
  QCOMPARE(modes.indexOf(QStringLiteral("Jerk")), int(PreviewViewModel::VT_Jerk));
  QCOMPARE(modes.indexOf(QStringLiteral("Actual Flow")), int(PreviewViewModel::VT_ActualFlow));
  QCOMPARE(modes.indexOf(QStringLiteral("Pressure Advance")), int(PreviewViewModel::VT_PressureAdvance));
}

// GREEN since GAP-3: every dropdown row is available (v5.11 parses real data
// for M220/M221/M205/M900, so nothing is data-gated -- the six appended rows
// included) and the hidden internal modes (Tool/FilamentId) stay out of the
// dropdown.
void PreviewParserTests::test_view_mode_availability_all_upstream_rows_available()
{
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);

  const QStringList modes = preview.viewModes();
  QCOMPARE(modes.size(), 16);
  for (int i = 0; i < modes.size(); ++i) {
    QVERIFY2(preview.viewModeAvailable(i),
             qPrintable(QStringLiteral("%1 must be available (all fields parse since v5.11)").arg(modes.at(i))));
    QVERIFY2(preview.viewModeStatusText(i).isEmpty(),
             qPrintable(QStringLiteral("%1 must not show an unavailable-mode status").arg(modes.at(i))));
  }

  // Hidden internal capabilities (no upstream dropdown row).
  const QStringList internalOnly = {
    QStringLiteral("Tool"),
    QStringLiteral("FilamentId")
  };
  for (const QString &modeName : internalOnly) {
    QVERIFY2(!modes.contains(modeName),
             qPrintable(QStringLiteral("%1 is an internal capability and must stay out of the dropdown").arg(modeName)));
  }

  preview.setViewModeIndex(PreviewViewModel::VT_Speed);
  QVERIFY2(preview.currentViewModeAvailable(),
           "currentViewModeAvailable must follow setViewModeIndex for dropdown rows");
}

// GAP-3/view-mode-toolbar: Summary IS upstream's first dropdown row
// (update_by_mode pushes it first, GCodeViewer.cpp:1309) but it is a
// statistics-only view -- it renders NO gradient legend (legendType stays
// 0, no gradient stops) and, unlike the earlier mis-migration, its legend
// is NOT empty: upstream shows the totals as text rows (Total / Cost /
// Total time, GCodeViewer.cpp:4930-4949).
void PreviewParserTests::test_summary_mode_has_no_gradient_legend()
{
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);

  QVERIFY2(preview.loadGCodeForPreview(fixturePath()),
           "fixture should parse for Summary legend assertion");

  preview.setViewModeIndex(PreviewViewModel::VT_Summary);

  QVERIFY2(preview.legendType() == 0,
           "Summary mode must not render a gradient legend");
  QVERIFY2(preview.legendGradientStops().isEmpty(),
           "Summary mode must not produce gradient stops");
  const QVariantList items = preview.legendItems();
  QVERIFY2(!items.isEmpty(),
           "Summary mode must produce the upstream text rows (Total/Cost/Total time)");
  bool sawTotal = false;
  bool sawCost = false;
  bool sawTime = false;
  for (const QVariant &row : items)
  {
    const QString label = row.toMap().value(QStringLiteral("label")).toString();
    if (label.contains(QStringLiteral("总耗材")))
      sawTotal = true;
    if (label.contains(QStringLiteral("成本")))
      sawCost = true;
    if (label.contains(QStringLiteral("总时间")))
      sawTime = true;
  }
  QVERIFY2(sawTotal, "Summary legend must carry the Total row");
  QVERIFY2(sawCost, "Summary legend must carry the Cost row");
  QVERIFY2(sawTime, "Summary legend must carry the Total time row");
}

// NEW regression guard (Plan 55-02): the libslic3r ExtrusionRole and libvgcode
// EGCodeExtrusionRole enums DIVERGE past index 6. This test verifies the
// string->color mapping end-to-end so a future edit that accidentally indexes
// kRoleColors by the libslic3r integer is caught. 'Ironing' must map to the
// canonical libvgcode index 7 -> orange (255,140,105); 'Bottom surface' must
// map to index 15 -> purple (102,92,199). If the two indices were swapped
// (the bug), Ironing would render purple and Bottom surface orange.
void PreviewParserTests::test_divergent_role_colors_correct()
{
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);

  // roleForType returns the canonical libvgcode index (NOT the libslic3r int).
  const int ironingRole = preview.roleForType(QStringLiteral("Ironing"));
  QCOMPARE(ironingRole, 7);   // libslic3r would give 8 -> wrong color slot
  const int bottomRole = preview.roleForType(QStringLiteral("Bottom surface"));
  QCOMPARE(bottomRole, 15);   // libslic3r would give 7 -> wrong color slot

  // roleColor returns the upstream DEFAULT_EXTRUSION_ROLES_COLORS at the
  // canonical index. Ironing(7) == (255,140,105); Bottom surface(15) == (102,92,199).
  const QColor ironing = preview.roleColor(ironingRole);
  QCOMPARE(ironing.red(), 255);
  QCOMPARE(ironing.green(), 140);
  QCOMPARE(ironing.blue(), 105);

  const QColor bottom = preview.roleColor(bottomRole);
  QCOMPARE(bottom.red(), 102);
  QCOMPARE(bottom.green(), 92);
  QCOMPARE(bottom.blue(), 199);
}

void PreviewParserTests::test_all_view_modes_keep_valid_gcv1_payload()
{
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);

  QVERIFY2(preview.loadGCodeForPreview(fixturePath()),
           "fixture should parse before validating view-mode payload survival");

  const QStringList modes = preview.viewModes();
  // Every addressable mode must keep a healthy payload: the 16 upstream
  // dropdown rows plus the hidden tail (VT_Tool/VT_FilamentId).
  for (int i = 0; i < PreviewViewModel::VT_ModeCount; ++i) {
    preview.setViewModeIndex(i);
    const QByteArray payload = preview.gcodePreviewData();
    const QString label = i < modes.size() ? modes.at(i) : QStringLiteral("internal mode %1").arg(i);
    QVERIFY2(payload.size() > 8,
             qPrintable(QStringLiteral("%1 mode must keep a non-empty preview payload").arg(label)));
    QVERIFY2(payload.startsWith("GCV1"),
             qPrintable(QStringLiteral("%1 mode must keep the GCV1 wire format").arg(label)));
  }
}

// ── Phase 238 (PREV-03/05/06) helpers ──────────────────────────────────────

PreviewParserTests::TempGcode PreviewParserTests::writeTempGcode(const QString &content) const
{
  QTemporaryFile file;
  file.setAutoRemove(false);
  if (!file.open())
    return {};
  file.write(content.toUtf8());
  file.close();
  return {file.fileName()};
}

int PreviewParserTests::gcvSegmentCount(const QByteArray &payload)
{
  if (payload.size() < 8 || !payload.startsWith("GCV1"))
    return -1;
  int count = 0;
  std::memcpy(&count, payload.constData() + 4, 4);
  return count;
}

// PREV-03: upstream EMoveType classification port (GCodeProcessor.cpp:
// 2954-2968). E-only negative move = Retract, E-only positive move without
// displacement = Unretract, G10/G11 firmware retract/unretract synthesize the
// same event (GCodeProcessor.cpp:3818-3854), any move inside a
// "; WIPE_START".." WIPE_END" region = Wipe (GCodeProcessor.cpp:2260-2267).
void PreviewParserTests::test_prev03_move_kind_classification()
{
  const auto tmp = writeTempGcode(QStringLiteral(
      "T0\n"
"G28\n"
";LAYER:0\n"
";TYPE:Outer wall\n"
"G1 X10 Y10 F3000\n"       // Travel (no E, moved)
      "G1 X20 Y10 E1.0 F1800\n"  // Extrude
      "G1 E0.6 F2400\n"          // Retract (E-only negative, absolute mode)
      "G1 E1.0 F2400\n"          // Unretract (E-only positive)
      "G10\n"                    // firmware retract
      "G11\n"                    // firmware unretract
      "; WIPE_START\n"
"G1 X22 Y10 F3000\n"       // Wipe (move while wiping)
      "; WIPE_END\n"
"G1 X30 Y10 E1.5 F1800\n"  // Extrude again
      ));
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  QVERIFY2(!tmp.path.isEmpty(), "temp gcode file should be writable");
  QVERIFY2(preview.loadGCodeForPreview(tmp.path), "synthetic gcode should parse");

  QCOMPARE(preview.moveCountOfKind(PreviewViewModel::KindTravel), 1);
  QCOMPARE(preview.moveCountOfKind(PreviewViewModel::KindExtrude), 2);
  // E-only retract + G10.
  QCOMPARE(preview.moveCountOfKind(PreviewViewModel::KindRetract), 2);
  // E-only unretract + G11.
  QCOMPARE(preview.moveCountOfKind(PreviewViewModel::KindUnretract), 2);
  // The single move inside the WIPE region.
  QCOMPARE(preview.moveCountOfKind(PreviewViewModel::KindWipe), 1);
  // Open loop (never returns to its start) -> no seam.
  QCOMPARE(preview.moveCountOfKind(PreviewViewModel::KindSeam), 0);
}

// PREV-03: seam detection port (GCodeProcessor.cpp:3305-3345). A closed
// Outer wall loop stores one Seam marker at the loop's first vertex when the
// next non-wall move starts within the upstream 0.25mm threshold; an open
// loop must NOT store one.
void PreviewParserTests::test_prev03_seam_detected_on_closed_outer_wall_loop()
{
  const auto closed = writeTempGcode(QStringLiteral(
      "T0\n"
"G28\n"
";LAYER:0\n"
";TYPE:Outer wall\n"
"G1 X10 Y10 F3000\n"
"G1 X20 Y10 E1.0 F1800\n"  // loop first vertex (10,10)
      "G1 X20 Y20 E2.0 F1800\n"
"G1 X10 Y20 E3.0 F1800\n"
"G1 X10 Y10 E4.0 F1800\n"  // loop closes back at (10,10)
      ";TYPE:Sparse infill\n"
"G1 X15 Y15 E4.5 F1800\n"  // non-wall extrusion starts AT the first vertex
      ));
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  QVERIFY2(preview.loadGCodeForPreview(closed.path),
           "closed-loop synthetic gcode should parse");
  QCOMPARE(preview.moveCountOfKind(PreviewViewModel::KindSeam), 1);

  // Open loop: the wall extrusions end far from the first vertex, so the
  // close check fails and no seam is stored.
  const auto open = writeTempGcode(QStringLiteral(
      "T0\n"
"G28\n"
";LAYER:0\n"
";TYPE:Outer wall\n"
"G1 X10 Y10 F3000\n"
"G1 X20 Y10 E1.0 F1800\n"  // loop first vertex (10,10)
      "G1 X20 Y20 E2.0 F1800\n"
"G1 X10 Y20 E3.0 F1800\n"  // ends at (10,20) -- loop NOT closed
      ";TYPE:Sparse infill\n"
"G1 X15 Y15 E3.5 F1800\n"  // starts 10mm away from (10,10)
      ));
  ProjectService project2;
  SliceService slice2(&project2);
  PreviewViewModel preview2(&project2, &slice2);
  QVERIFY2(preview2.loadGCodeForPreview(open.path),
           "open-loop synthetic gcode should parse");
  QCOMPARE(preview2.moveCountOfKind(PreviewViewModel::KindSeam), 0);

  // Regression on the shared fixture: its Outer wall square closes at its
  // start (55,55) and the following travel departs from that exact point,
  // so exactly one seam is expected (upstream records the seam at the close
  // even when the loop-ending move is a travel).
  ProjectService project3;
  SliceService slice3(&project3);
  PreviewViewModel preview3(&project3, &slice3);
  QVERIFY2(preview3.loadGCodeForPreview(fixturePath()), "fixture should parse");
  QCOMPARE(preview3.moveCountOfKind(PreviewViewModel::KindSeam), 1);
}

// PREV-03: the move-kind toggles must repack the GCV1 payload (upstream
// options_items checkboxes toggle the buffer visibility and refresh the
// render paths, GCodeViewer.cpp:4936-4950).
void PreviewParserTests::test_prev03_move_kind_toggles_repack_payload()
{
  const auto tmp = writeTempGcode(QStringLiteral(
      "T0\n"
"G28\n"
";LAYER:0\n"
";TYPE:Outer wall\n"
"G1 X10 Y10 F3000\n"
"G1 X20 Y10 E1.0 F1800\n"
"G1 E0.6 F2400\n"   // retract
      "G1 E1.0 F2400\n"   // unretract
      "G1 X30 Y10 E1.5 F1800\n"
      ));
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  QVERIFY2(preview.loadGCodeForPreview(tmp.path), "synthetic gcode should parse");

  // P17.4: the upstream default hides retract/unretract
  // (GCodeViewer.hpp:324), so the initial payload excludes both ticks;
  // enabling each adds exactly its tick back.
  const int withHidden = gcvSegmentCount(preview.gcodePreviewData());
  QVERIFY2(withHidden > 0, "payload should contain segments before toggling");

  preview.setShowRetractMoves(true);
  const int withRetract = gcvSegmentCount(preview.gcodePreviewData());
  QCOMPARE(withRetract, withHidden + 1);

  preview.setShowUnretractMoves(true);
  const int withBoth = gcvSegmentCount(preview.gcodePreviewData());
  QCOMPARE(withBoth, withHidden + 2);

  preview.setShowRetractMoves(false);
  preview.setShowUnretractMoves(false);
  QCOMPARE(gcvSegmentCount(preview.gcodePreviewData()), withHidden);
}

// PREV-05: filament usage split into the upstream statistics columns
// Model/Support/Flushed/Tower (GCodeViewer.cpp:5161-5277; role accounting in
// GCodeProcessor.cpp:3002-3010, flush accounting = Unretract inside a
// FLUSH_START..FLUSH_END region, GCodeProcessor.cpp:3066-3074).
void PreviewParserTests::test_prev05_filament_split_model_support_flushed_tower()
{
  const auto tmp = writeTempGcode(QStringLiteral(
      "T0\n"
"G28\n"
";LAYER:0\n"
";TYPE:Outer wall\n"
"G1 X10 Y10 F3000\n"
"G1 X20 Y10 E1.0 F1800\n"    // +1.0mm model
      ";TYPE:Support\n"
"G1 X20 Y20 E1.5 F1800\n"    // +0.5mm support (role 11)
      ";TYPE:Prime tower\n"
"G1 X30 Y20 E2.0 F1800\n"    // +0.5mm tower (role 13)
      "; FLUSH_START\n"
"G1 E2.4 F2400\n"            // unretract while flushing: +0.4mm flushed
      "; FLUSH_END\n"
      ));
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  QVERIFY2(preview.loadGCodeForPreview(tmp.path), "split gcode should parse");

  const QVariantList rows = preview.filamentSplit();
  QCOMPARE(rows.size(), 4);
  QCOMPARE(rows.at(0).toMap().value(QStringLiteral("key")).toString(), QStringLiteral("model"));
  QCOMPARE(rows.at(1).toMap().value(QStringLiteral("key")).toString(), QStringLiteral("support"));
  QCOMPARE(rows.at(2).toMap().value(QStringLiteral("key")).toString(), QStringLiteral("flushed"));
  QCOMPARE(rows.at(3).toMap().value(QStringLiteral("key")).toString(), QStringLiteral("tower"));

  const double modelM = rows.at(0).toMap().value(QStringLiteral("lengthM")).toDouble();
  const double supportM = rows.at(1).toMap().value(QStringLiteral("lengthM")).toDouble();
  const double flushedM = rows.at(2).toMap().value(QStringLiteral("lengthM")).toDouble();
  const double towerM = rows.at(3).toMap().value(QStringLiteral("lengthM")).toDouble();
  // Tolerance covers float accumulation on the parser side (e.g. 2.4f-2.0f).
  QVERIFY2(qAbs(modelM - 0.001) < 1e-6, "model split must be 1.0mm = 0.001m");
  QVERIFY2(qAbs(supportM - 0.0005) < 1e-6, "support split must be 0.5mm");
  QVERIFY2(qAbs(flushedM - 0.0004) < 1e-6, "flushed split must be 0.4mm");
  QVERIFY2(qAbs(towerM - 0.0005) < 1e-6, "tower split must be 0.5mm");

  // Weights use the same area/density conversion as the totals.
  QVERIFY2(preview.filamentUsedGrams() > 0.0, "total grams must be positive");
  for (int i = 0; i < 4; ++i)
  {
    const QVariantMap row = rows.at(i).toMap();
    QVERIFY2(row.value(QStringLiteral("lengthText")).toString().contains(QStringLiteral("m")),
             "each split row must format a length");
    QVERIFY2(row.value(QStringLiteral("weightText")).toString().contains(QStringLiteral("g")),
             "each split row must format a weight");
  }
}

void PreviewParserTests::reopenedGcodeUsesFooterTotalsForBothTimeModes()
{
  // Same ordering as exported Orca G-code: header, moves, config, totals,
  // then first-layer estimates. The explicit totals already include pauses.
  const QString body = QStringLiteral(
      "; HEADER_BLOCK_START\n; total layer number: 2\n; HEADER_BLOCK_END\n"
      "M83\n;LAYER_CHANGE\n;TYPE:Outer wall\nG1 X10 Z0.2 F600\nG1 X30 E1\n"
      "G4 S10\n;LAYER_CHANGE\nG1 X40 Z0.4 E1\nG1 X60 E1\n"
      "; CONFIG_BLOCK_START\n; layer_height = 0.2\n; CONFIG_BLOCK_END\n"
      "; total layers count = 2\n");
  const auto exported = writeTempGcode(body + QStringLiteral(
      "; estimated printing time (normal mode) = 51m 42s\n"
      "; estimated printing time (silent mode) = 1h 7m 19s\n"
      "; estimated first layer printing time (normal mode) = 1m 3s\n"));
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel vm(&project, &slice);
  const auto pkg = vm.prepareExternalGcode(exported.path);
  QVERIFY(pkg);
  QCOMPARE(pkg->normalTimeSecs, 3102.f);
  QCOMPARE(pkg->stealthTimeSecs, 4039.f);
  QCOMPARE(pkg->dwellSeconds, 10.f);
  // The first move is travel, all subsequent motion is outer-wall extrusion.
  QVERIFY(!pkg->moveAccumulatedTime.empty());
  QVERIFY(!pkg->moveAccumulatedTimeStealth.empty());
  QVERIFY(qAbs(pkg->roleTimeByIndex.value(2) + pkg->moveAccumulatedTime.front() + 10. - 3102.) < .001);
  QVERIFY(qAbs(pkg->roleTimeByIndexStealth.value(2) + pkg->moveAccumulatedTimeStealth.front() + 10. - 4039.) < .001);
  QVERIFY(vm.applyPreparedExternalGcode(pkg, exported.path));
  QCOMPARE(vm.layerCount(), 2);
  QCOMPARE(vm.totalTime(), QStringLiteral("51m42s"));
  QCOMPARE(vm.currentTime(), vm.totalTime());
  QCOMPARE(vm.timeAtMove(vm.moveCount()), vm.totalTime());
  QCOMPARE(vm.layerTimeCumulative(vm.layerCount() - 1), 3102.f);
  vm.setStealthMode(true);
  QCOMPARE(vm.totalTime(), QStringLiteral("1h07m"));
  QCOMPARE(vm.currentTime(), vm.totalTime());
  QCOMPARE(vm.layerTimeCumulative(vm.layerCount() - 1), 4039.f);
  QVERIFY(!vm.stealthTimeEstimated());

  // GCodeProcessor.cpp:1410 uses a different line for BBL machines.
  const auto bbl = writeTempGcode(body + QStringLiteral(
      "; model printing time: 42m 5s; total estimated time: 51m 42s\n"));
  QVERIFY(vm.loadGCodeForPreview(bbl.path));
  QCOMPARE(vm.estimatedTime(), QStringLiteral("51m42s"));
  QVERIFY(vm.stealthTimeEstimated());
  QCOMPARE(vm.totalTime(), QStringLiteral("1h12m"));
  QCOMPARE(vm.currentTime(), vm.totalTime());
  vm.setStealthMode(false);
  QCOMPARE(vm.totalTime(), QStringLiteral("51m42s"));

  const auto longJob = writeTempGcode(QStringLiteral(
      "; estimated printing time (normal mode) = 1d 2h 3m 4s\n") + body);
  const auto longPackage = vm.prepareExternalGcode(longJob.path);
  QVERIFY(longPackage);
  QCOMPARE(longPackage->normalTimeSecs, 93784.f);
}

void PreviewParserTests::externalTimeFallbackIncludesDwellAndDoesNotLeakBetweenFiles()
{
  const QString path = QStringLiteral(
      "M83\n;LAYER_CHANGE\n;TYPE:Outer wall\nG1 X10 Z0.2 F600\nG1 X20 E1\n");
  const auto previous = writeTempGcode(path + QStringLiteral(
      "; estimated printing time (normal mode) = 00:05:01\n"));
  const auto plain = writeTempGcode(path);
  const auto paused = writeTempGcode(QStringLiteral("G4 P1500\n") + path +
      QStringLiteral("G4 S30\n; estimated printing time (normal mode) = 55m 7s invalid\n"));
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel vm(&project, &slice);
  QVERIFY(vm.loadGCodeForPreview(previous.path));
  QCOMPARE(vm.totalTime(), QStringLiteral("5m01s"));
  const auto moving = vm.prepareExternalGcode(plain.path);
  QVERIFY(moving && !moving->moveAccumulatedTime.empty());
  const float motion = moving->moveAccumulatedTime.back();
  QVERIFY(motion > 1.f && motion < 3.f);
  QVERIFY(vm.applyPreparedExternalGcode(moving, plain.path));
  QCOMPARE(vm.totalTime(), vm.currentTime());
  QCOMPARE(vm.totalTime(), QStringLiteral("%1s").arg(motion, 0, 'f', 1));
  const auto waiting = vm.prepareExternalGcode(paused.path);
  QVERIFY(waiting);
  QCOMPARE(waiting->moveAccumulatedTime.back(), motion + 31.5f);
  QCOMPARE(waiting->moveCount, moving->moveCount);
  QVERIFY(vm.loadGCodeForPreview(paused.path));
  QCOMPARE(vm.totalTime(), QStringLiteral("%1s").arg(motion + 31.5f, 0, 'f', 1));
  QCOMPARE(vm.currentTime(), vm.totalTime());
}

void PreviewParserTests::partitionedSourceRowsPreserveOrder()
{
  // Repeated commands can map to the same source line. A relocated marker
  // can move back in the file, so a sorted lookup is not equivalent.
  QString text = QStringLiteral("  ; key = first\r\n; unchanged = value\n");
  QVector<quint32> moves{0, 2, 2};
  for (int i = 0; i < 32000; ++i) {
    text += QStringLiteral(" \t\r\n  G1 X10.2 Y0.4 E.33  \r\n; 注释\n");
    const auto line = quint32(4 + i * 3);
    moves << line << line << line - 1;
  }
  text += QStringLiteral("; key = middle\n;") + QString(1100000, QLatin1Char('a'));
  text += QStringLiteral("\n \nG1 Y1\n; key = 最后  ");
  const auto file = writeTempGcode(text);
  const auto lines = QStringView(text).split(QLatin1Char('\n'));
  for (size_t threads : {1u, 4u}) {
    tbb::global_control limit(tbb::global_control::max_allowed_parallelism, threads);
    const auto index = OWzx::PreviewGeometryBuilder::buildSourceIndex(file.path, moves);
    QVERIFY(index);
    QCOMPARE(index->fullConfig.size(), 2);
    QCOMPARE(index->fullConfig.value(QStringLiteral("key")).toString(), QStringLiteral("最后"));
    QCOMPARE(index->fullConfig.value(QStringLiteral("unchanged")).toString(), QStringLiteral("value"));
    int row = 0, move = 0;
    for (int i = 0; i < lines.size(); ++i) {
      while (move < moves.size() && moves[move] < quint32(i + 1))
        ++move;
      const auto line = lines[i].trimmed();
      if (line.isEmpty())
        continue;
      QVERIFY(row < index->lineCount());
      QCOMPARE(index->lineNumberAt(row), i + 1);
      QCOMPARE(index->moveIndexAt(row), move);
      QCOMPARE(index->lineTextAt(row), line.toString());
      ++row;
    }
    QCOMPARE(row, index->lineCount());
  }
  const auto cancelled = std::make_shared<std::atomic_bool>(true);
  QVERIFY(!OWzx::PreviewGeometryBuilder::buildSourceIndex(file.path, moves, cancelled));
}

void PreviewParserTests::densePreviewSourceRows()
{
  const QString content = QStringLiteral("  ;说明  \r\n \t\nM83\n;LAYER_CHANGE\nG1 X10 Z0.2 E1 F600\n")
      + QStringLiteral("G1 X11 E1\nG1 X10 E1\n").repeated(10000) + QStringLiteral(" \t; 尾行 \t");
  const auto file = writeTempGcode(content);
  const QByteArray originalBytes = content.toUtf8();
  const auto pkg = OWzx::PreviewGeometryBuilder::buildFromGCodeFile(file.path);
  QVERIFY(pkg && pkg->sourceIndex);
  QCOMPARE(pkg->segments.size(), size_t(20001));
  QCOMPARE(pkg->moveAccumulatedTime.size(), size_t(20001));
  QVERIFY(pkg->segments.capacity() < 22000);
  const auto replay = OWzx::PreviewGeometryBuilder::buildSourceIndex(file.path, {5, 6, 7});
  QVERIFY(replay);
  for (const auto &index : {pkg->sourceIndex, replay})
  {
    QCOMPARE(index->lineCount(), 20005);
    QCOMPARE(index->textArena, originalBytes);
    QCOMPARE(index->lineTextAt(0), QStringLiteral(";说明"));
    QCOMPARE(index->lineNumberAt(1), 3);
    QCOMPARE(index->moveIndexAt(4), 1);
    QCOMPARE(index->lineTextAt(4), QStringLiteral("G1 X11 E1"));
    QCOMPARE(index->lineNumberAt(20004), 20006);
    QCOMPARE(index->lineTextAt(20004), QStringLiteral("; 尾行"));
    const size_t rowBytes = index->estimatedMemoryBytes() - size_t(index->textArena.capacity());
    QVERIFY(rowBytes >= size_t(index->lineCount()) * 12);
    QVERIFY(rowBytes < size_t(index->lineCount()) * 13);
  }
  QCOMPARE(pkg->sourceIndex->moveIndexAt(20003), 20000);

#ifdef Q_OS_MACOS
  // Exercise equal low offsets on opposite sides of 4 GiB. Only two pages
  // of the anonymous mapping are touched, with no large file or heap copy.
  {
    constexpr qsizetype boundary = qsizetype(1) << 32;
    constexpr qsizetype bytes = boundary + 8;
    auto *arena = static_cast<char *>(mmap(nullptr, bytes, PROT_READ | PROT_WRITE,
                                           MAP_PRIVATE | MAP_ANON, -1, 0));
    QVERIFY(arena != MAP_FAILED);
    const auto unmap = qScopeGuard([&] { munmap(arena, bytes); });
    std::memcpy(arena, "G1 X1\n", 6);
    std::memcpy(arena + boundary, "G1 X2\n", 6);
    OWzx::PreviewSourceIndex wide;
    wide.textArena = QByteArray::fromRawData(arena, bytes);
    wide.reserveRows(2);
    wide.appendRow(1, 0, 0);
    wide.appendRow(2, 1, boundary);
    QCOMPARE(wide.lineTextAt(0), QStringLiteral("G1 X1"));
    QCOMPARE(wide.lineTextAt(1), QStringLiteral("G1 X2"));
  }
#endif

  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  QVERIFY(preview.loadGCodeForPreview(file.path));
  QCOMPARE(preview.gcodeLineCount(), 20006);
  QCOMPARE(preview.currentGcodeLine(), 20005);
  QVERIFY(preview.gcodeLines().size() <= 53);
  preview.setCurrentMove(0);
  QCOMPARE(preview.currentGcodeLine(), 5);
  QCOMPARE(preview.currentMoveEnd(), 1);
  QVERIFY(!preview.seekGcodeMove(4, 0));
  QVERIFY(!preview.seekGcodeMove(6, -1));
  QVERIFY(!preview.seekGcodeMove(6, 20001));
  preview.playAnimation();
  QVERIFY(preview.seekGcodeMove(6, 1));
  QVERIFY(!preview.isPlaying());
  QCOMPARE(preview.currentMove(), 1);
  QCOMPARE(preview.currentMoveEnd(), 2);
  QCOMPARE(preview.currentGcodeLine(), 6);
  QCOMPARE(preview.gcodeLines().at(preview.currentGcodeRowIndex()).toMap().value("targetMove").toInt(), 1);
}

void PreviewParserTests::externalElapsedAnchorsPreserveIntervalsAndTrailingMoves()
{
  const auto file = writeTempGcode(QStringLiteral(
      "M83\n;LAYER_CHANGE\n;TYPE:Outer wall\nG1 X10 Z0.2 E1 F600\nG1 X20 E1\n"
      ";TIME_ELAPSED:10\n;LAYER_CHANGE\n;TYPE:Support\nG1 X30 Z0.4 E1\nG1 X40 E1\n"
      "G4 S3\n;TIME_ELAPSED:40\n;LAYER_CHANGE\n;TYPE:Custom support tail\nG1 X50 Z0.6 E1\n"));
  const auto pkg = OWzx::PreviewGeometryBuilder::buildFromGCodeFile(file.path);
  QVERIFY(pkg);
  QCOMPARE(pkg->layerCount, 3);
  QCOMPARE(pkg->moveAccumulatedTime.size(), size_t(5));
  QCOMPARE(pkg->moveAccumulatedTime.at(1), 10.f);
  QCOMPARE(pkg->moveAccumulatedTime.at(3), 40.f);
  QCOMPARE(pkg->layerTimes.at(0), 10.f);
  QCOMPARE(pkg->layerTimes.at(1), 30.f);
  QCOMPARE(pkg->roleTimeByIndex.value(2), 10.);
  QCOMPARE(pkg->roleTimeByIndex.value(11), 27.); // G4 belongs to the layer only.
  QVERIFY(qAbs(pkg->roleTimeAccum.value(QStringLiteral("Custom support tail")) - 1.) < .01);
  QVERIFY(qAbs(pkg->normalTimeSecs - 41.f) < .01f);
  QCOMPARE(pkg->moveAccumulatedTime.back(), pkg->normalTimeSecs);
}

void PreviewParserTests::invalidExternalTimesAndPartialLayersKeepMotionFallback()
{
  const auto file = writeTempGcode(QStringLiteral(
      "; estimated printing time (normal mode) = 9999999999999999d 2h 3m 4s\n"
      "M83\n;LAYER_CHANGE\n;TYPE:Outer wall\nG1 X10 Z0.2 E1 F600\nG1 X20 E1\n"
      ";LAYER_CHANGE\nG1 Z0.4\nG4 S9999999999999999\n;TIME_ELAPSED:9999999999999999\n"
      "; estimated printing time (silent mode) = 9999999999999999s\n;LAYER_CHANGE"));
  const auto pkg = OWzx::PreviewGeometryBuilder::buildFromGCodeFile(file.path);
  QVERIFY(pkg);
  QCOMPARE(pkg->layerCount, 1);
  QCOMPARE(pkg->layerTimes.size(), 1);
  QCOMPARE(pkg->dwellSeconds, 0.f);
  QCOMPARE(pkg->stealthTimeSecs, 0.f);
  QVERIFY(pkg->normalTimeSecs > 1.f && pkg->normalTimeSecs < 3.f);
  QCOMPARE(pkg->normalTimeSecs, pkg->layerTimes.first());
}

// PREV-05: the stealth total switches to the parsed
// "; estimated printing time (silent mode)" comment when present
// (GCodeProcessor TimeProcessor export); without it the x1.4 heuristic stands
// in and stealthTimeEstimated() flags it as an estimate.
void PreviewParserTests::test_prev05_stealth_time_comment_and_estimate_flag()
{
  const auto withSilent = writeTempGcode(QStringLiteral(
      "; estimated printing time (normal mode) = 1h30m\n"
"; estimated printing time (silent mode) = 1h10m\n"
"T0\n"
"G28\n"
";LAYER:0\n"
";TYPE:Outer wall\n"
"G1 X10 Y10 F3000\n"
"G1 X20 Y10 E1.0 F1800\n"
      ));
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  QVERIFY2(preview.loadGCodeForPreview(withSilent.path), "silent gcode should parse");
  // The normal-mode comment replaces the placeholder total.
  QCOMPARE(preview.estimatedTime(), QStringLiteral("1h30m"));

  preview.setStealthMode(true);
  QCOMPARE(preview.totalTime(), QStringLiteral("1h10m"));
  QVERIFY2(!preview.stealthTimeEstimated(),
           "parsed silent-mode comment must clear the estimate flag");
  preview.setStealthMode(false);
  QCOMPARE(preview.totalTime(), QStringLiteral("1h30m"));

  // Without a silent comment the heuristic is used and flagged.
  const auto noSilent = writeTempGcode(QStringLiteral(
      "; estimated printing time (normal mode) = 1h30m\n"
"T0\n"
"G28\n"
";LAYER:0\n"
";TYPE:Outer wall\n"
"G1 X10 Y10 F3000\n"
"G1 X20 Y10 E1.0 F1800\n"
      ));
  ProjectService project2;
  SliceService slice2(&project2);
  PreviewViewModel preview2(&project2, &slice2);
  QVERIFY2(preview2.loadGCodeForPreview(noSilent.path), "no-silent gcode should parse");
  preview2.setStealthMode(true);
  // 5400s * 1.4 = 7560s == "2h06m".
  QCOMPARE(preview2.totalTime(), QStringLiteral("2h06m"));
  QVERIFY2(preview2.stealthTimeEstimated(),
           "the x1.4 heuristic must be flagged as an estimate");
  // Normal mode never flags.
  preview2.setStealthMode(false);
  QVERIFY2(!preview2.stealthTimeEstimated(), "normal mode never flags an estimate");
}

// PREV-05: the cost uses the "; filament_cost" gcode config block per kg
// (upstream filament_cost key; DEFAULT_FILAMENT_COST 29.99 fallback,
// GCodeProcessor.cpp:49 + :4387-4398).
void PreviewParserTests::test_prev05_filament_price_from_config_block()
{
  // Fresh viewmodel without a parse: no price known at all.
  ProjectService project0;
  SliceService slice0(&project0);
  PreviewViewModel preview0(&project0, &slice0);
  QCOMPARE(preview0.filamentPricePerKg(), 0.0);

  const auto priced = writeTempGcode(QStringLiteral(
      "; filament_cost = 55.50\n"
"T0\n"
"G28\n"
";LAYER:0\n"
";TYPE:Outer wall\n"
"G1 X10 Y10 F3000\n"
"G1 X20 Y10 E1.0 F1800\n"
      ));
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  QVERIFY2(preview.loadGCodeForPreview(priced.path), "priced gcode should parse");
  QCOMPARE(preview.filamentPricePerKg(), 55.5);
  // Cost = grams * price/kg * 0.001 (single extruder).
  const QString expectedCost =
      QStringLiteral("$%1").arg(preview.filamentUsedGrams() * 55.5 * 0.001, 0, 'f', 2);
  QCOMPARE(preview.estimatedCost(), expectedCost);

  // No filament_cost line -> upstream DEFAULT_FILAMENT_COST fallback.
  const auto unpriced = writeTempGcode(QStringLiteral(
      "T0\n"
"G28\n"
";LAYER:0\n"
";TYPE:Outer wall\n"
"G1 X10 Y10 F3000\n"
"G1 X20 Y10 E1.0 F1800\n"
      ));
  ProjectService project2;
  SliceService slice2(&project2);
  PreviewViewModel preview2(&project2, &slice2);
  QVERIFY2(preview2.loadGCodeForPreview(unpriced.path), "unpriced gcode should parse");
  QCOMPARE(preview2.filamentPricePerKg(), 29.99);
  const QString expectedDefaultCost =
      QStringLiteral("$%1").arg(preview2.filamentUsedGrams() * 29.99 * 0.001, 0, 'f', 2);
  QCOMPARE(preview2.estimatedCost(), expectedDefaultCost);
}

// PREV-06: Tool/Filament view modes must color by the CONFIGURED extruder
// colors (upstream m_tool_colors from the plater extruder_colors config,
// GCodeViewer.cpp:1109-1127), not the legacy fixed 8-color cycle.
void PreviewParserTests::test_prev06_configured_extruder_colors_override_fixed_cycle()
{
  const auto tmp = writeTempGcode(QStringLiteral(
      "T0\n"
"G28\n"
";LAYER:0\n"
";TYPE:Outer wall\n"
"G1 X10 Y10 F3000\n"
"G1 X20 Y10 E1.0 F1800\n"
"T1\n"
"G1 X30 Y10 E2.0 F1800\n"
"G1 X40 Y10 E3.0 F1800\n"
      ));

  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  project.setActiveFilamentColours({QStringLiteral("#FF0000"), QStringLiteral("#00FF00")});
  QVERIFY2(preview.loadGCodeForPreview(tmp.path), "two-extruder gcode should parse");

  QCOMPARE(preview.configuredExtruderColors(),
           QStringList({QStringLiteral("#FF0000"), QStringLiteral("#00FF00")}));
  // colorHex formats with lowercase hex digits.
  QCOMPARE(preview.extruderColor(0), QStringLiteral("#ff0000"));
  QCOMPARE(preview.extruderColor(1), QStringLiteral("#00ff00"));

  // Tool view mode legend rows carry the configured colors + visibility.
  // GAP-3: Tool is hidden upstream (GCodeViewer.cpp:902-904), so it is
  // addressed via the internal capability index instead of a dropdown row.
  preview.setViewModeIndex(PreviewViewModel::VT_Tool);
  const QVariantList legendRows = preview.legendItems();
  QCOMPARE(legendRows.size(), 2);
  QCOMPARE(legendRows.at(0).toMap().value(QStringLiteral("color")).toString(), QStringLiteral("#ff0000"));
  QCOMPARE(legendRows.at(0).toMap().value(QStringLiteral("extruderId")).toInt(), 0);
  QCOMPARE(legendRows.at(0).toMap().value(QStringLiteral("visible")).toBool(), true);
  QCOMPARE(legendRows.at(1).toMap().value(QStringLiteral("color")).toString(), QStringLiteral("#00ff00"));

  // An INVALID configured colour (QColor::isValid() false) must fall through
  // to the legacy fixed cycle (extruder 0 = 0.95/0.55/0.22 -> #f28c38),
  // proving the configured list actually overrides the fallback when valid.
  // (With HAS_LIBSLIC3R the plate config supplies a valid default colour, so
  // the fallback is exercised via the invalid-entry path.)
  ProjectService project2;
  SliceService slice2(&project2);
  PreviewViewModel preview2(&project2, &slice2);
  project2.setActiveFilamentColours({QStringLiteral("not-a-colour")});
  QVERIFY2(preview2.loadGCodeForPreview(tmp.path), "two-extruder gcode should parse (legacy)");
  QVERIFY2(!QColor(QStringLiteral("not-a-colour")).isValid(),
           "precondition: the fallback entry colour must be invalid");
  QCOMPARE(preview2.extruderColor(0), QStringLiteral("#f28c38"));
}

// PREV-06: per-extruder visibility (upstream m_tool_visibles, applied in the
// ColorPrint/Filament view, GCodeViewer.cpp:3337 + :5088) filters the packed
// payload per extruder.
void PreviewParserTests::test_prev06_extruder_visibility_gates_filament_payload()
{
  const auto tmp = writeTempGcode(QStringLiteral(
      "T0\n"
"G28\n"
";LAYER:0\n"
";TYPE:Outer wall\n"
"G1 X10 Y10 F3000\n"
"G1 X20 Y10 E1.0 F1800\n"
"T1\n"
"G1 X30 Y10 E2.0 F1800\n"
"G1 X40 Y10 E3.0 F1800\n"
      ));
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  QVERIFY2(preview.loadGCodeForPreview(tmp.path), "two-extruder gcode should parse");

  const QStringList modes = preview.viewModes();
  preview.setViewModeIndex(modes.indexOf(QStringLiteral("Filament")));
  const int allCount = gcvSegmentCount(preview.gcodePreviewData());
  QVERIFY2(allCount > 0, "Filament mode payload must contain segments");

  QVERIFY2(preview.isExtruderVisible(0), "extruders default to visible");
  preview.toggleExtruderVisibility(0);
  QVERIFY2(!preview.isExtruderVisible(0), "toggle must flip the visibility");
  // Hiding extruder 0 drops its single extrusion segment (the travel is
  // hidden by the default travel visibility too).
  const int withoutExtruder0 = gcvSegmentCount(preview.gcodePreviewData());
  QCOMPARE(withoutExtruder0, allCount - 1);

  preview.toggleExtruderVisibility(0);
  QCOMPARE(gcvSegmentCount(preview.gcodePreviewData()), allCount);
}

// QTEST_MAIN generates the test entry point (main). Without it the link fails
// with LNK2001 "unresolved external symbol main" because QtTest has no default
// entry. Matches the pattern in every sibling single-file QtTest in tests/.

// Wave 5: local PreviewViewModel support for IMSlider one-layer and wheel behavior.
void PreviewParserTests::test_wave5_layer_slider_semantics()
{
  const auto tmp = writeTempGcode(QStringLiteral(
      "T0\nG28\n;LAYER:0\n;TYPE:Outer wall\nG1 X10 Y10 Z0.2 E1 F1800\n"
      ";LAYER:1\n;TYPE:Outer wall\nG1 X20 Y10 Z0.4 E2 F1800\n"
      ";LAYER:2\n;TYPE:Outer wall\nG1 X30 Y10 Z0.6 E3 F1800\n"));
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  QVERIFY2(preview.loadGCodeForPreview(tmp.path), "three-layer gcode should parse");
  QCOMPARE(preview.layerCount(), 3);
  preview.setLayerRange(1, 2);
  preview.setSingleLayer(true);
  QVERIFY(preview.singleLayer());
  QCOMPARE(preview.currentLayerMin(), 2);
  QCOMPARE(preview.currentLayerMax(), 2);
  preview.wheelLayer(-1);
  QCOMPARE(preview.currentLayerMin(), 1);
  QCOMPARE(preview.currentLayerMax(), 1);
  preview.wheelLayer(-1, true);
  QCOMPARE(preview.currentLayerMin(), 0);
  QCOMPARE(preview.currentLayerMax(), 0);
  preview.setSingleLayer(false);
  QVERIFY(!preview.singleLayer());
  QCOMPARE(preview.currentLayerMin(), 0);
  QCOMPARE(preview.currentLayerMax(), 2);
}

// P17.9: G91 relative positioning. A closed square loop written in relative
// moves must land each vertex at the cumulative position (the seam detector
// closing on the first vertex proves the math); treating relative moves as
// absolute would collapse every segment to zero length (upstream
// GCodeProcessor G91 handling).
void PreviewParserTests::test_prev09_g91_relative_positioning_seam()
{
  const auto tmp = writeTempGcode(QStringLiteral(
      "T0\n"
      "G28\n"
      ";LAYER:0\n"
      ";TYPE:Outer wall\n"
      "G1 X10 Y10 F3000\n"
      "G91\n"
      "G1 X10 Y0 E0.5 F1800\n"
      "G1 X0 Y10 E1.0 F1800\n"
      "G1 X-10 Y0 E1.5 F1800\n"
      "G1 X0 Y-10 E2.0 F1800\n"
      "G90\n"
      "G1 X12 Y10 F3000\n"
      ));
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  QVERIFY2(preview.loadGCodeForPreview(tmp.path), "gcode should parse");
  QCOMPARE(preview.moveCountOfKind(PreviewViewModel::KindExtrude), 4);
  QCOMPARE(preview.moveCountOfKind(PreviewViewModel::KindSeam), 1);
}

// P17.9: G2 arcs are segmented into straight chords (~0.5mm resolution,
// clamped to [8,128]) — upstream segments arcs during parsing so every
// toolpath vertex is a straight move.
void PreviewParserTests::test_prev09_g2_arc_segments_into_chords()
{
  const auto tmp = writeTempGcode(QStringLiteral(
      "T0\n"
      "G28\n"
      ";LAYER:0\n"
      ";TYPE:Outer wall\n"
      "G1 X10 Y10 F3000\n"
      "G2 X30 Y10 I10 J0 E2.0 F1800\n"
      ));
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  QVERIFY2(preview.loadGCodeForPreview(tmp.path), "gcode should parse");
  const int extrudes = preview.moveCountOfKind(PreviewViewModel::KindExtrude);
  QVERIFY2(extrudes >= 20 && extrudes <= 128,
           "semicircle r=10 must segment into dozens of chords");
  QCOMPARE(preview.moveCountOfKind(PreviewViewModel::KindTravel), 1);
  preview.setCurrentMove(extrudes / 2);
  QCOMPARE(preview.currentGcodeLine(), 6);
  const auto row = preview.gcodeLines().at(preview.currentGcodeRowIndex()).toMap();
  QCOMPARE(row.value("targetMove").toInt(), preview.moveCount() - 1);
  QVERIFY(preview.seekGcodeMove(6, row.value("targetMove").toInt()));
  QCOMPARE(preview.currentMoveEnd(), preview.moveCount());
  QCOMPARE(preview.currentGcodeLine(), 6);
}

void PreviewParserTests::relativeAxesKeepMachinePosition()
{
  const auto tmp = writeTempGcode(QStringLiteral(
      "G1 X10 Y10 Z0.2 F600\nG91\nG1 X1\nG1 Y-2\nG1 Z0.3\n"
      "G1 F1200\nM82\nG1 E-1\nG1 E1\nG1 X1 E1\n"
      "G90\nG92 X0 Z0 E4\nG1 X2 Z0.5 E4.5\nG92\nG1 Y1 E1\n"));
  const auto pkg = OWzx::PreviewGeometryBuilder::buildFromGCodeFile(tmp.path);
  QVERIFY(pkg);
  const auto &moves = pkg->segments;
  QCOMPARE(moves.size(), size_t(9));
  const auto endpoint = [&](size_t i, float x, float y, float z) {
    QCOMPARE(moves[i].x2, x);
    QCOMPARE(moves[i].y2, y);
    QCOMPARE(moves[i].z2, z);
  };
  endpoint(1, 11.f, 10.f, 0.2f);
  endpoint(2, 11.f, 8.f, 0.2f);
  endpoint(3, 11.f, 8.f, 0.5f);
  endpoint(4, 11.f, 8.f, 0.5f);
  QCOMPARE(moves[4].kind, int(OWzx::PreviewKindRetract));
  QCOMPARE(moves[5].kind, int(OWzx::PreviewKindUnretract));
  endpoint(6, 12.f, 8.f, 0.5f);
  endpoint(7, 14.f, 8.f, 1.f);
  endpoint(8, 14.f, 9.f, 1.f);
  QCOMPARE(pkg->extruderUsedLength.value(0), 2.5);
}

void PreviewParserTests::arcMotion_data()
{
  QTest::addColumn<QString>("commands");
  QTest::addColumn<float>("rise");
  QTest::addColumn<int>("side");
  QTest::newRow("absolute-E") << QStringLiteral("M82\nG2 X30 Y10 I10 J0 E2\n") << 0.f << 1;
  QTest::newRow("absolute-E-offset") << QStringLiteral("G92 E7\nG2 X30 I10 E9\n") << 0.f << 1;
  QTest::newRow("relative-E") << QStringLiteral("G92 E7\nM83\nG3 X30 R10 E2\n") << 0.f << -1;
  QTest::newRow("relative-XYZ-M82") << QStringLiteral("G92 E7\nG91\nM82\nG2 X20 I10 Z1 E2\n")
                                    << 1.f << 1;
  QTest::newRow("relative-XYZ-M83") << QStringLiteral("G92 E7\nG91\nM83\nG3 X20 R10 Z1 E2\n")
                                    << 1.f << -1;
  QTest::newRow("absolute-XYZ-offset") << QStringLiteral("G92 X0 Y0 Z0 E7\nG3 X20 I10 Z1 E9\n")
                                       << 1.f << -1;
}

void PreviewParserTests::arcMotion()
{
  QFETCH(QString, commands);
  QFETCH(float, rise);
  QFETCH(int, side);
  const auto tmp = writeTempGcode(QStringLiteral("G1 X10 Y10 Z0.2 F600\n") + commands);
  const auto pkg = OWzx::PreviewGeometryBuilder::buildFromGCodeFile(tmp.path);
  QVERIFY(pkg);
  const auto &moves = pkg->segments;
  const auto &clock = pkg->moveAccumulatedTime;
  QCOMPARE(clock.size(), moves.size());
  QCOMPARE(pkg->extrudeMoveCount, 63);
  QCOMPARE(moves.size(), size_t(64));
  QCOMPARE(pkg->layerCount, 1);
  QVERIFY(std::abs(pkg->extruderUsedLength.value(0) - 2.) < 1e-5);
  const float area = OWzx::PreviewStyle::filamentCrossAreaMm2(pkg->filamentDiameter);
  for (size_t i = 1; i < moves.size(); ++i)
  {
    const auto &m = moves[i];
    QCOMPARE(m.kind, int(OWzx::PreviewKindExtrude));
    QCOMPARE(m.x1, moves[i - 1].x2);
    QCOMPARE(m.y1, moves[i - 1].y2);
    QCOMPARE(m.z1, moves[i - 1].z2);
    QVERIFY(std::abs(m.z2 - (0.2f + rise * float(i) / 63.f)) < 1e-5f);
    QVERIFY(std::abs(std::hypot(m.x2 - 20.f, m.y2 - 10.f) - 10.f) < 1e-4f);
    QVERIFY(clock[i] > clock[i - 1]);
    const auto distance = std::hypot(m.x2 - m.x1, m.y2 - m.y1, m.z2 - m.z1);
    QVERIFY(std::abs(m.volumetric_rate * distance / (area * m.feedrate) - 2.f / 63.f) < 1e-5f);
  }
  QVERIFY(side * (moves[32].y2 - 10.f) > 9.9f);
  QCOMPARE(moves.back().x2, 30.f);
  QCOMPARE(moves.back().y2, 10.f);
  QCOMPARE(moves.back().z2, 0.2f + rise);
  // Both moves run at 10 mm/s. The first move reaches cruise before the arc.
  QVERIFY(std::abs(clock.back() - clock.front() - std::hypot(31.4159265f, rise) / 10.f) < 0.002f);
  QCOMPARE(pkg->normalTimeSecs, clock.back());
}

void PreviewParserTests::arcEndsAtCommandedExtruderPosition()
{
  const auto tmp = writeTempGcode(QStringLiteral(
      "G20\nG1 X1 Y1 Z0.1 F600\nG92 X0 Y0 E1\nG2 X1 I0.5 E1.5 F1200\n"
      "G21\nG1 E37.1\nG1 E38.1\nG1 X26.4 E39.1\n"));
  const auto pkg = OWzx::PreviewGeometryBuilder::buildFromGCodeFile(tmp.path);
  QVERIFY(pkg);
  const auto &m = pkg->segments;
  QVERIFY(m.size() > 20);
  const auto &arc = m[m.size() - 4];
  QCOMPARE(arc.x2, 50.8f);
  QCOMPARE(arc.y2, 25.4f);
  QCOMPARE(arc.z2, 2.54f);
  QCOMPARE(arc.feedrate, 20.f);
  QCOMPARE(m[m.size() - 3].kind, int(OWzx::PreviewKindRetract));
  QCOMPARE(m[m.size() - 2].kind, int(OWzx::PreviewKindUnretract));
  QCOMPARE(m.back().kind, int(OWzx::PreviewKindExtrude));
  QCOMPARE(m.back().x1, arc.x2);
  QCOMPARE(m.back().x2, 51.8f);
  QVERIFY(std::abs(pkg->extruderUsedLength.value(0) - 13.7) < 1e-4);

  const auto full = writeTempGcode(QStringLiteral(
      "G1 X10 Y10 F600\nM83\nG3 I5 E2\nM82\nG1 X11 E3\n"));
  const auto circle = OWzx::PreviewGeometryBuilder::buildFromGCodeFile(full.path);
  QVERIFY(circle && circle->segments.size() > 20);
  QCOMPARE(circle->segments.back().x1, 10.f);
  QCOMPARE(circle->segments.back().y1, 10.f);
  QCOMPARE(circle->segments.back().kind, int(OWzx::PreviewKindExtrude));
  QVERIFY(std::abs(circle->extruderUsedLength.value(0) - 3.) < 1e-5);
}

// P17.9: G4 dwell adds pure time (S seconds / P milliseconds) to the totals.
void PreviewParserTests::test_prev09_g4_dwell_adds_time()
{
  const auto tmp = writeTempGcode(QStringLiteral(
      "T0\n"
      "G28\n"
      ";LAYER:0\n"
      ";TYPE:Outer wall\n"
      "G1 X10 Y10 F3000\n"
      "G1 X20 Y10 E1.0 F1800\n"
      "G4 S30\n"
      ));
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  QVERIFY2(preview.loadGCodeForPreview(tmp.path), "gcode should parse");
  // No normal-time comment: the total is the accumulated move time plus the
  // 30s dwell. The first move travels 10mm at 50mm/s = 0.2s; the extrude
  // move runs 10mm at 30mm/s ~= 0.33s; plus 30s dwell.
  QVERIFY2(preview.totalTime().contains(QLatin1Char('s')),
           "total time should render with seconds for sub-minute prints");
  QVERIFY2(preview.totalTime() != QStringLiteral("0.0s"),
           "dwell must extend the total time beyond the move time");
}

// Wave 5: update_by_mode exposes visibility controls conditionally by view.
void PreviewParserTests::test_wave5_marker_and_tick_payloads_are_data_backed()
{
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  QVERIFY(!preview.hasToolPosition());
  QVERIFY(preview.tickMarks().isEmpty());

  const auto tmp = writeTempGcode(QStringLiteral(
      "T0\nG28\n;LAYER:0\n;TYPE:Outer wall\n"
      "; PAUSE_PRINT\nG1 X10 Y10 Z0.2 E1 F1800\n"));
  QVERIFY2(preview.loadGCodeForPreview(tmp.path), "marker fixture should parse");
  QVERIFY(preview.hasToolPosition());
  const QVariantList ticks = preview.tickMarks();
  QCOMPARE(ticks.size(), 1);
  const QVariantMap tick = ticks.first().toMap();
  QCOMPARE(tick.value(QStringLiteral("type")).toInt(), 0);
  QCOMPARE(tick.value(QStringLiteral("tick")).toInt(), 0);

  preview.setShowMarker(false);
  QVERIFY(!preview.showMarker());
  QVERIFY(preview.hasToolPosition());
}

// Batch 3A: ghost-shell visibility toggle. The toggle defaults to shown
// (upstream preview always renders the shells, GCodeViewer.cpp:3414 gates on
// m_shells.previewing), flips render-side only, and the published view state
// carries the move count the renderer's UBO packer needs for the scrub gate.
void PreviewParserTests::test_batch3a_show_shells_toggle_and_view_state()
{
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  OWzx::SceneRenderStore store;
  preview.setSceneRenderStore(&store);
  QSignalSpy spy(&preview, &PreviewViewModel::viewOptionsChanged);
  QVERIFY(preview.showShells());

  preview.setShowShells(false);
  QCOMPARE(spy.size(), 1);
  QVERIFY(!preview.showShells());
  preview.setShowShells(false);
  QCOMPARE(spy.size(), 1);   // idempotent setter
  preview.setShowShells(true);
  QCOMPARE(spy.size(), 2);
  QVERIFY(preview.showShells());

  // A loaded preview publishes viewState.moveCount (the UBO packer's
  // isScrubbed gate input) instead of the renderer re-deriving it.
  const auto tmp = writeTempGcode(QStringLiteral(
      "T0\nG28\n;LAYER:0\n;TYPE:Outer wall\n"
      "G1 X10 Y10 Z0.2 E1 F1800\nG1 X20 Y10 Z0.2 E2 F1800\n"));
  QVERIFY2(preview.loadGCodeForPreview(tmp.path), "shell fixture should parse");
  QVERIFY(preview.sceneRenderStore());
  const auto snap = preview.sceneRenderStore()->previewSnapshot();
  QVERIFY(snap);
  QCOMPARE(snap->viewState.moveCount, preview.moveCount());
  QVERIFY(snap->viewState.moveCount > 0);
}

void PreviewParserTests::test_wave5_preview_visibility_gates()
{
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  const QStringList modes = preview.viewModes();

  const int lineType = modes.indexOf(QStringLiteral("Line Type"));
  const int filament = modes.indexOf(QStringLiteral("Filament"));
  const int speed = modes.indexOf(QStringLiteral("Speed"));
  const int temperature = modes.indexOf(QStringLiteral("Temperature"));
  QVERIFY(lineType >= 0 && filament >= 0 && speed >= 0 && temperature >= 0);

  preview.setViewModeIndex(lineType);
  QVERIFY(preview.roleVisibilityAvailable());
  QVERIFY(preview.moveVisibilityAvailable());
  QVERIFY(preview.travelVisibilityAvailable());
  QVERIFY(!preview.extruderVisibilityAvailable());

  preview.setViewModeIndex(filament);
  QVERIFY(!preview.roleVisibilityAvailable());
  QVERIFY(!preview.moveVisibilityAvailable());
  QVERIFY(!preview.travelVisibilityAvailable());
  QVERIFY(preview.extruderVisibilityAvailable());

  preview.setViewModeIndex(speed);
  QVERIFY(!preview.roleVisibilityAvailable());
  QVERIFY(!preview.moveVisibilityAvailable());
  QVERIFY(preview.travelVisibilityAvailable());
  QVERIFY(!preview.extruderVisibilityAvailable());

  preview.setViewModeIndex(temperature);
  QVERIFY(!preview.roleVisibilityAvailable());
  QVERIFY(!preview.moveVisibilityAvailable());
  QVERIFY(!preview.travelVisibilityAvailable());
  QVERIFY(!preview.extruderVisibilityAvailable());
}

// P17.1 + GAP-3: upstream EViewType::FilamentId is a hidden diagnostic mode --
// it is NOT in the dropdown list, and setViewModeIndex(VT_FilamentId) keeps a
// valid payload and recolors segments with the {id, role, id} pseudo-color.
void PreviewParserTests::test_prev01_filamentid_mode_hidden_and_pseudo_color()
{
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  QVERIFY2(preview.loadGCodeForPreview(fixturePath()),
           "fixture should parse before the FilamentId assertions");

  QVERIFY2(!preview.viewModes().contains(QStringLiteral("FilamentId")),
           "FilamentId is a hidden mode and must not appear in the dropdown");
  preview.setViewModeIndex(PreviewViewModel::VT_FilamentId);
  QVERIFY2(preview.viewModeIndex() == PreviewViewModel::VT_FilamentId,
           "the internal FilamentId capability must stay addressable");
  QVERIFY2(!preview.gcodePreviewData().isEmpty(),
           "FilamentId mode must keep a valid GCV1 payload");
}

// P17.4: upstream defaults are Retract/Unretract/Wipe all hidden
// (GCodeViewer.hpp:324, only Extrude + Seam visible by default).
void PreviewParserTests::test_prev04_retract_unretract_default_hidden()
{
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  QCOMPARE(preview.showRetractMoves(), false);
  QCOMPARE(preview.showUnretractMoves(), false);
  QCOMPARE(preview.showWipeMoves(), false);
  QCOMPARE(preview.showSeamMarks(), true);
}

// P17.3: gradient modes produce the 10-step legend rows (upstream
// append_range, GCodeViewer.cpp:4498-4518), with the min row matching the
// gradient min label formatting.
void PreviewParserTests::test_prev03_gradient_stops_ten_rows()
{
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  QVERIFY2(preview.loadGCodeForPreview(fixturePath()),
           "fixture should parse before the gradient legend assertion");
  const QStringList modes = preview.viewModes();
  const int heightIdx = modes.indexOf(QStringLiteral("Layer Height"));
  QVERIFY2(heightIdx >= 0, "Layer Height mode must exist");
  preview.setViewModeIndex(heightIdx);
  QCOMPARE(preview.legendGradientStops().size(), 10);
  // Height uses 2 decimals per the upstream legend formatting.
  const QVariantMap first = preview.legendGradientStops().first().toMap();
  QCOMPARE(first.value(QStringLiteral("value")).toString(),
           preview.legendGradientMinLabel());
}

// ── P1 (preview direct hand-off) ─────────────────────────────────────────────
//
// Upstream reference: GCodeViewer::load_as_gcode consumes the structured
// GCodeProcessorResult directly (GCodeViewer.hpp:186; the const
// GCodeProcessorResult* member at :260). The Qt6 preview now has the same
// second entry: SliceService delivers the result (shared_ptr, no value copy,
// no text round-trip) and PreviewViewModel::loadFromProcessorResult builds
// the preview from it. The tests below lock the two entry points together:
// the direct product and the text re-parse of the SAME exported file must
// agree field-by-field on the layer table, the move table, roles and widths.
#ifdef HAS_LIBSLIC3R
namespace
{
  QString prusaStlPath()
  {
    return QDir::cleanPath(
        QStringLiteral(QT_TESTCASE_SOURCEDIR) +
        QStringLiteral("/third_party/OrcaSlicer/tests/data/test_3mf/Prusa.stl"));
  }

  // Mirror of PackedSegment (PreviewViewModel.cpp) / GcvPackedSegment
  // (RhiViewportRenderer.cpp): 20 floats + 4 ints = 96 bytes after the
  // "GCV1" + int32 count header.
  struct GcvRow
  {
    float x1, y1, z1, x2, y2, z2;
    float r, g, b;
    float feedrate;
    float fan_speed;
    float temperature;
    float width;
    float height;
    float layer_time;
    float acceleration;
    float jerk;
    float pressure_advance;
    float actual_speed;
    float actual_flow;
    int extruder_id;
    int layer;
    int move;
    int role;
  };
  static_assert(sizeof(GcvRow) == 96, "GcvRow must mirror the 96-byte GCV1 segment");

  QVector<GcvRow> parseGcv1(const QByteArray &payload)
  {
    QVector<GcvRow> rows;
    if (!payload.startsWith("GCV1") || payload.size() < 8)
      return rows;
    int count = 0;
    memcpy(&count, payload.constData() + 4, sizeof(count));
    rows.reserve(count);
    for (int i = 0; i < count; ++i)
    {
      const char *base = payload.constData() + 8 + i * int(sizeof(GcvRow));
      if (base + sizeof(GcvRow) > payload.constData() + payload.size())
        break;
      GcvRow row;
      memcpy(&row, base, sizeof(row));
      rows.append(row);
    }
    return rows;
  }

  // Field snapshot of a built preview state (both entry points produce it).
  struct PreviewSnapshot
  {
    int layerCount = 0;
    int moveCount = 0;
    int kindCounts[6] = {0, 0, 0, 0, 0, 0};
    QVector<float> layerZs;
    QVector<GcvRow> rows;
  };

  PreviewSnapshot snapshotPreview(PreviewViewModel &preview)
  {
    PreviewSnapshot snap;
    snap.layerCount = preview.layerCount();
    snap.moveCount = preview.moveCount();
    for (int k = 0; k < 6; ++k)
      snap.kindCounts[k] = preview.moveCountOfKind(k);
    snap.layerZs.reserve(snap.layerCount);
    for (int i = 0; i < snap.layerCount; ++i)
      snap.layerZs.append(preview.layerZAt(i));
    snap.rows = parseGcv1(preview.gcodePreviewData());
    return snap;
  }

  // Minimal app-identity guard so QSettings / preset dirs touched by the
  // slice path do not leak into the developer's environment (same pattern as
  // ViewModelSmokeTests::ScopedApplicationIdentity).
  struct ScopedAppIdentity
  {
    QString oldOrg;
    QString oldApp;
    explicit ScopedAppIdentity(const QString &tag)
        : oldOrg(QCoreApplication::organizationName()),
          oldApp(QCoreApplication::applicationName())
    {
      QCoreApplication::setOrganizationName(QStringLiteral("OWzxTests"));
      QCoreApplication::setApplicationName(tag);
    }
    ~ScopedAppIdentity()
    {
      QCoreApplication::setOrganizationName(oldOrg);
      QCoreApplication::setApplicationName(oldApp);
    }
  };

  // Slice Prusa.stl once with the minimal printer config (same recipe as the
  // ViewModelSmokeTests ENGN tests) and return the exported gcode path.
  // Returns an empty string when the environment cannot slice (caller skips).
  // NOTE: plain code only -- QTest macros cannot early-return from a helper
  // with a non-void return type.
  QString slicePrusaFixture(ProjectService &project, SliceService &slice)
  {
    QSignalSpy loadSpy(&project, &ProjectService::loadFinished);
    if (!project.loadFile(prusaStlPath()) && loadSpy.isEmpty())
      return {};
    if (!loadSpy.wait(30000) && loadSpy.isEmpty())
      return {};
    if (!loadSpy.takeFirst().at(0).toBool())
      return {};

    slice.setBedShape({QPointF(0, 0), QPointF(220, 0), QPointF(220, 220), QPointF(0, 220)});
    QHash<QString, QVariant> cfg;
    cfg.insert(QStringLiteral("printable_height"), 250.0);
    cfg.insert(QStringLiteral("nozzle_diameter"), QVariantList{0.4});
    slice.setMergedPresetConfig(cfg);
    project.arrangeObjects(5.0f, false, false, QStringLiteral("0,0,220,0,220,220,0,220"));

    QSignalSpy finishedSpy(&slice, &SliceService::sliceFinished);
    QSignalSpy failedSpy(&slice, &SliceService::sliceFailed);
    slice.startSlice(QStringLiteral("p1_direct_alignment"));
    // Spin the loop so the queued completion lambda runs and the spies fill
    // (180s budget, matching the other real-slice suites).
    QElapsedTimer guard;
    guard.start();
    while (finishedSpy.isEmpty() && failedSpy.isEmpty() && guard.elapsed() < 180000)
      QCoreApplication::processEvents(QEventLoop::AllEvents, 200);
    if (!failedSpy.isEmpty() || finishedSpy.isEmpty())
      return {};
    return slice.outputPath();
  }
} // namespace
#endif // HAS_LIBSLIC3R

void PreviewParserTests::test_p1_direct_result_matches_text_parse()
{
#ifdef HAS_LIBSLIC3R
  ScopedAppIdentity identity(QStringLiteral("P1DirectAlignment"));

  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);

  const QString gcodePath = slicePrusaFixture(project, slice);
  if (gcodePath.isEmpty())
    QSKIP("Slice failed in this environment -- cannot lock the direct/text parity");
  QVERIFY2(QFileInfo::exists(gcodePath), "sliced gcode file should exist");

  // The slice completion already routed the preview through the DIRECT path
  // (resultChanged sync consumed the processor result before sliceFinished).
  QVERIFY2(preview.previewReady(),
           "the direct hand-off must make the preview ready without a text parse");
  QVERIFY2(preview.gcodePreviewData().startsWith("GCV1"),
           "the direct hand-off must produce the GCV1 renderer payload");
  QVERIFY2(preview.moveCount() > 0 && preview.layerCount() > 0,
           "the direct product must expose moves and layers");

  // Let the deferred source-window pass finish so the snapshot sees the same
  // complete state the text path builds synchronously.
  QTRY_VERIFY_WITH_TIMEOUT(preview.gcodeLineCount() > 0, 30000);

  // Widen the locked surface: pack travels too (default hidden).
  preview.setShowTravelMoves(true);

  const PreviewSnapshot direct = snapshotPreview(preview);

  // Same file, text entry (bench anchor semantics: loadGCodeForPreview stays
  // the independent-file text path).
  QVERIFY2(preview.loadGCodeForPreview(gcodePath),
           "text re-parse of the same file must succeed");
  preview.setShowTravelMoves(true);
  const PreviewSnapshot text = snapshotPreview(preview);

  // ── 层表 (layer table) ──
  QCOMPARE(direct.layerCount, text.layerCount);
  for (int i = 0; i < text.layerCount; ++i)
  {
    QVERIFY2(qAbs(direct.layerZs.at(i) - text.layerZs.at(i)) <= 0.002f,
             qPrintable(QStringLiteral("layer %1 Z mismatch: direct=%2 text=%3")
                            .arg(i).arg(direct.layerZs.at(i)).arg(text.layerZs.at(i))));
  }

  // ── move 表 (move table) ──
  for (int k = 0; k < 6; ++k)
  {
    qInfo("[P1] kindCounts[%d] direct=%d text=%d", k, direct.kindCounts[k],
          text.kindCounts[k]);
  }
  // Diagnostic first (QCOMPARE aborts on failure): (move, role) signature
  // diff around the first divergence so a mismatch reports WHERE.
  {
    const int common = qMin(direct.rows.size(), text.rows.size());
    for (int i = 0; i < common; ++i)
    {
      if (direct.rows.at(i).move != text.rows.at(i).move
          || direct.rows.at(i).role != text.rows.at(i).role)
      {
        const int from = qMax(0, i - 2);
        const int to = qMin(common, i + 4);
        for (int j = from; j < to; ++j)
        {
          qInfo("[P1] row %d direct(move=%d role=%d layer=%d x2=%.3f) text(move=%d role=%d layer=%d x2=%.3f)",
                j, direct.rows.at(j).move, direct.rows.at(j).role,
                direct.rows.at(j).layer, direct.rows.at(j).x2,
                text.rows.at(j).move, text.rows.at(j).role,
                text.rows.at(j).layer, text.rows.at(j).x2);
        }
        break;
      }
    }
  }
  // Head/tail diagnostics were used to land the lock (start-gcode Z
  // distortion, G28 homing, prose-width matching); the surviving failure
  // context is the first-divergence block above.
  QCOMPARE(direct.moveCount, text.moveCount);
  for (int k = 0; k < 6; ++k)
  {
    QCOMPARE(direct.kindCounts[k], text.kindCounts[k]);
  }

  // ── Per-segment alignment on the packed payload ──
  QCOMPARE(direct.rows.size(), text.rows.size());
  int extrusionRows = 0;
  for (int i = 0; i < text.rows.size(); ++i)
  {
    const GcvRow &a = direct.rows.at(i);
    const GcvRow &b = text.rows.at(i);
    // Ordering + identity fields: exact.
    QCOMPARE(a.layer, b.layer);
    QCOMPARE(a.role, b.role);
    QCOMPARE(a.move, b.move);
    QCOMPARE(a.extruder_id, b.extruder_id);
    // 线宽: the processor's ;WIDTH-derived value vs the text parse of the
    // same comments -- identical source, float round-trip tolerance. Locked
    // on EXTRUSION rows only (role>0): width is an extrusion property
    // upstream (GCodeProcessor computes m_width on Extrude; travel vertices
    // just carry the stale last value). Rows where the TEXT side has no
    // width data (b.width == 0: untagged start-gcode extrusions like the
    // prime line, where the processor computes a geometric width the text
    // path cannot know) are skipped as data-unavailable, same semantics as
    // the view-mode availability gates; every tagged extrusion row must
    // match (upstream forces m_width to the tag value, so both sides read
    // the same number).
    if (b.role > 0 && b.width > 0.f)
    {
      QVERIFY2(qAbs(a.width - b.width) <= 0.001f,
               qPrintable(QStringLiteral("row %1 width mismatch: direct=%2 text=%3")
                              .arg(i).arg(a.width).arg(b.width)));
    }
    // Feedrate: text stores the F word (mm/min), direct stores feedrate(mm/s)
    // * 60 -- round-trip tolerance.
    QVERIFY2(qAbs(a.feedrate - b.feedrate) <= qMax(0.05f, qAbs(b.feedrate) * 1e-3f),
             qPrintable(QStringLiteral("row %1 feedrate mismatch: direct=%2 text=%3")
                            .arg(i).arg(a.feedrate).arg(b.feedrate)));
    // Geometry: the file prints coordinates with 3 decimals while the moves
    // vector carries full precision -- compare endpoints on extrusion rows.
    if (b.role > 0)
    {
      ++extrusionRows;
      QVERIFY2(qAbs(a.x2 - b.x2) <= 0.002f && qAbs(a.y2 - b.y2) <= 0.002f
                   && qAbs(a.z2 - b.z2) <= 0.002f,
               qPrintable(QStringLiteral("row %1 endpoint mismatch: "
                                         "direct=(%2,%3,%4) text=(%5,%6,%7)")
                              .arg(i).arg(a.x2).arg(a.y2).arg(a.z2)
                              .arg(b.x2).arg(b.y2).arg(b.z2)));
    }
  }
  QVERIFY2(extrusionRows > 0, "the locked payload must contain extrusion rows");

  if (QFileInfo::exists(gcodePath))
    QFile::remove(gcodePath);
#else
  QSKIP("Requires HAS_LIBSLIC3R");
#endif
}

void PreviewParserTests::test_p1_direct_handoff_releases_and_defers_source_window()
{
#ifdef HAS_LIBSLIC3R
  ScopedAppIdentity identity(QStringLiteral("P1DirectLifecycle"));

  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);

  const QString gcodePath = slicePrusaFixture(project, slice);
  if (gcodePath.isEmpty())
    QSKIP("Slice failed in this environment -- cannot exercise the direct lifecycle");
  QVERIFY2(preview.previewReady(), "direct hand-off must have built the preview");

  // The service payload is released right after the consuming sync: the
  // ~40 MB moves vector must not stay duplicated next to the preview's own
  // segment store (the delivery id keeps the duplicate-sync guard working).
  QVERIFY2(slice.activeProcessorResult() == nullptr,
           "syncPreviewWithActiveResult must release the consumed result");
  quint64 resultId = 12345;
  QVERIFY2(slice.activeProcessorResult(&resultId) == nullptr && resultId > 0,
           "the delivery id must survive the payload release");

  // The deferred source pass fills the G-code window + config footer from the
  // exported file AFTER preview-ready (the direct path itself does no text
  // I/O before the payload is packed).
  QTRY_VERIFY_WITH_TIMEOUT(preview.gcodeLineCount() > 0, 30000);
  QVERIFY2(!preview.gcodeLines().isEmpty(),
           "the deferred pass must populate the G-code source window");
  QVERIFY2(preview.currentGcodeLine() > 0,
           "the deferred pass must anchor the current G-code line");
  QVERIFY2(!preview.fullConfig().isEmpty(),
           "the deferred pass must collect the config footer block");

  if (QFileInfo::exists(gcodePath))
    QFile::remove(gcodePath);
#else
  QSKIP("Requires HAS_LIBSLIC3R");
#endif
}

void PreviewParserTests::externalPrimeLinesKeepGeometryWithoutAddingALayer()
{
  // The installed slicer's startup lines at 0.28 precede a 0.20 first
  // layer. The second model layer deliberately returns to the prime Z.
  const QByteArray gcode =
      "M82\n;TYPE:Custom\nG1 X10 Y20 Z0.28 F5000\n"
      "G1 X10 Y145 E15 F1500\nG1 X10.4 Y145 F5000\nG1 X10.4 Y20 E30 F1500\n"
      "G92 E0\n;LAYER_CHANGE\r\n;Z:0.2\n;HEIGHT:0.2\n;BEFORE_LAYER_CHANGE\n"
      "G1 Z0.6\nG1 Z0.2\n;TYPE:Skirt\nG1 X100 Y30 E1\n"
      ";LAYER_CHANGE\n;Z:0.28\n;HEIGHT:0.08\nG1 Z0.28\n;TYPE:Inner wall\nG1 X110 Y30 E2\n";
  QTemporaryFile file;
  QVERIFY(file.open());
  QCOMPARE(file.write(gcode), gcode.size());
  file.close();
  const auto pkg = OWzx::PreviewGeometryBuilder::buildFromGCodeFile(file.fileName());
  QVERIFY(pkg);
  QCOMPARE(pkg->layerCount, 2);
  QCOMPARE(pkg->layerZs, QVector<float>({.2f, .28f}));
  QCOMPARE(pkg->layerTimes.size(), 2);
  QVERIFY(pkg->layerTimes.first() > 0.f);
  QCOMPARE(pkg->moveCount, 9);
  QCOMPARE(pkg->extrudeMoveCount, 4);
  QCOMPARE(pkg->extruderUsedLength.value(0), 32.);
  QCOMPARE(pkg->layerFirstMove.first(), 0);
  QCOMPARE(pkg->layerLastMove.last(), pkg->moveCount - 1);
  const auto &prime = pkg->segments.at(1);
  QCOMPARE(prime.kind, OWzx::PreviewKindExtrude);
  QCOMPARE(prime.layer, 0);
  QCOMPARE(prime.z2, .28f);
  QCOMPARE(prime.y2, 145.f);
  QCOMPARE(prime.gcodeLine, 4);
  QCOMPARE(pkg->segments.at(3).layer, 0);
  QCOMPARE(pkg->segments.at(6).layer, 0);
  QCOMPARE(pkg->segments.back().layer, 1);
}

void PreviewParserTests::unmarkedExtrusionsStillInferLayersFromZ()
{
  // A reference in a comment or a longer tag is not a layer boundary.
  const QByteArray gcode =
      "M83\n;TYPE:Custom\nG1 X1 Z0.3 E1 F1800\n"
      "; example: ;LAYER_CHANGE\n;LAYER_CHANGE_EXTRA\nG1 X2 Z0.5 E1\nG1 X3 Z0.7 E1\n";
  QTemporaryFile file;
  QVERIFY(file.open());
  QCOMPARE(file.write(gcode), gcode.size());
  file.close();
  const auto pkg = OWzx::PreviewGeometryBuilder::buildFromGCodeFile(file.fileName());
  QVERIFY(pkg);
  QCOMPARE(pkg->layerCount, 3);
  QCOMPARE(pkg->layerZs, QVector<float>({.3f, .5f, .7f}));
  QCOMPARE(pkg->extrudeMoveCount, 3);
  QCOMPARE(pkg->segments.front().layer, 0);
  QCOMPARE(pkg->segments.back().layer, 2);
}

void PreviewParserTests::plateFileRebuildOffsetsSegmentsAndMarkersOnlyOnce()
{
  QTemporaryFile file;
  QVERIFY(file.open());
  const QByteArray sample = "M82\n;TYPE:Outer wall\nG1 X10 Y20 Z0.2 F1200\n"
                            "G1 X30 Y40 E1.0\nT1\nG10\nG11\nG1 X50 Y60 E1.5\n";
  QCOMPARE(file.write(sample), sample.size());
  file.close();
  const auto local = OWzx::PreviewGeometryBuilder::buildFromGCodeFile(file.fileName());
  const auto world = OWzx::PreviewGeometryBuilder::buildFromGCodeFile(
      file.fileName(), OWzx::PreviewGeometryBuilder::defaultPrepackOptions(),
      QPointF(528., -264.));
  QVERIFY(local && world && local->hasSceneBounds && world->hasSceneBounds);
  QCOMPARE(local->plateResultKey, -1);
  QCOMPARE(local->sceneMinX, 10.f);
  QCOMPARE(local->sceneMaxZ, -20.f);
  QCOMPARE(world->sceneMinX, 538.f);
  QCOMPARE(world->sceneMaxX, 578.f);
  QCOMPARE(world->sceneMinZ, 204.f);
  QCOMPARE(world->sceneMaxZ, 244.f);
  QVERIFY(world->kindCounts[OWzx::PreviewKindToolChange] > 0);
  QVERIFY(world->kindCounts[OWzx::PreviewKindRetract] > 0);
  QCOMPARE(world->segments.size(), local->segments.size());
  for (size_t i = 0; i < local->segments.size(); ++i) {
    const auto &from = local->segments[i];
    const auto &to = world->segments[i];
    QCOMPARE(to.x1, from.x1 + 528.f);
    QCOMPARE(to.y1, from.y1 - 264.f);
    QCOMPARE(to.x2, from.x2 + 528.f);
    QCOMPARE(to.y2, from.y2 - 264.f);
    QCOMPARE(to.z1, from.z1);
    QCOMPARE(to.z2, from.z2);
    QCOMPARE(to.gcodeLine, from.gcodeLine);
    QCOMPARE(world->moveAccumulatedTime[i], local->moveAccumulatedTime[i]);
  }
}

void PreviewParserTests::sharedGcodePathKeepsPlatePackagesAndSourceIndicesSeparate()
{
  QTemporaryFile file;
  QVERIFY(file.open());
  file.close();
  const auto path = file.fileName();
  OWzx::PlatePreviewCache cache;
  const auto insertPackage = [&](int key) {
    auto pkg = std::make_shared<OWzx::PreviewRenderPackage>();
    pkg->sourceGcodePath = path;
    pkg->plateResultKey = key;
    cache.insert(path, key, pkg);
    return pkg;
  };
  const auto first = insertPackage(12);
  const auto second = insertPackage(37);
  QCOMPARE(cache.entryCount(), 2);
  QCOMPARE(cache.find(path, 12).package.get(), first.get());
  QCOMPARE(cache.find(path, 37).package.get(), second.get());
  QVERIFY(!cache.find(path, 99).package);
  const auto firstIndex = std::make_shared<OWzx::PreviewSourceIndex>();
  cache.attachSourceIndex(first, firstIndex);
  QCOMPARE(cache.find(path, 12).sourceIndex.get(), firstIndex.get());
  QVERIFY(!cache.find(path, 37).sourceIndex);
  const auto replaced = insertPackage(12);
  cache.attachSourceIndex(first, firstIndex);
  QCOMPARE(cache.find(path, 12).package.get(), replaced.get());
  QVERIFY(!cache.find(path, 12).sourceIndex);
  cache.removeByPlateKey(12);
  QCOMPARE(cache.entryCount(), 1);
  QCOMPARE(cache.find(path, 37).package.get(), second.get());
  insertPackage(12);
  cache.removeByPath(path);
  QCOMPARE(cache.entryCount(), 0);
  QVERIFY(!cache.find(path, 37).package);

  // A scan may still have the very same package when its file changes.
  // Observe the entry count before a lookup could invalidate it for us.
  QFile output(path);
  QVERIFY(output.open(QIODevice::WriteOnly | QIODevice::Truncate));
  QVERIFY(output.write("G1 X1 F600\n") > 0);
  output.close();
  const auto scanned = insertPackage(37);
  const auto lines = OWzx::PreviewGeometryBuilder::buildSourceIndex(path, {});
  QVERIFY(lines && lines->lineCount() == 1);
  QCOMPARE(cache.entryCount(), 1);
  QVERIFY(output.open(QIODevice::WriteOnly | QIODevice::Append));
  QVERIFY(output.write("G1 X2 E1\n") > 0);
  output.close();
  cache.attachSourceIndex(scanned, lines);
  QCOMPARE(cache.entryCount(), 0);
  QCOMPARE(cache.totalMemoryBytes(), size_t(0));
}

void PreviewParserTests::test_plate_preview_cache_lru_eviction_and_file_invalidation()
{
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());

  auto writeGcode = [&](const QString &name, const QByteArray &content) -> QString {
    const QString path = tempDir.filePath(name);
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
      return {};
    if (f.write(content) != qint64(content.size()))
      return {};
    f.close();
    return path;
  };

  const QByteArray sampleA = "M82\n;TYPE:Outer wall\nG1 X0 Y0 Z0.2 F1200\nG1 X10 Y0 E0.5\n";
  const QByteArray sampleB = "M82\n;TYPE:Inner wall\nG1 X0 Y0 Z0.2 F1200\nG1 X20 Y0 E1.0\n";
  const QByteArray sampleC = "M82\n;TYPE:Sparse infill\nG1 X0 Y0 Z0.2 F1200\nG1 X30 Y0 E1.5\n";
  const QString pathA = writeGcode(QStringLiteral("a.gcode"), sampleA);
  const QString pathB = writeGcode(QStringLiteral("b.gcode"), sampleB);
  const QString pathC = writeGcode(QStringLiteral("c.gcode"), sampleC);

  auto pkgA = OWzx::PreviewGeometryBuilder::buildFromGCodeFile(pathA);
  auto pkgB = OWzx::PreviewGeometryBuilder::buildFromGCodeFile(pathB);
  auto pkgC = OWzx::PreviewGeometryBuilder::buildFromGCodeFile(pathC);
  QVERIFY(pkgA && pkgB && pkgC);

  OWzx::PlatePreviewCache cache(OWzx::PlatePreviewCache::kDefaultMaxMemoryBytes, 2);
  cache.insert(pathA, 0, pkgA);
  cache.insert(pathB, 1, pkgB);
  QCOMPARE(cache.entryCount(), 2);

  // Touch pathA so pathB becomes the LRU victim.
  auto hitA = cache.find(pathA);
  QVERIFY(hitA.package != nullptr);
  QCOMPARE(cache.hitCount(), 1);

  // Inserting pathC with maxEntries=2 must evict pathB and keep pathA + pathC.
  cache.insert(pathC, 2, pkgC);
  QCOMPARE(cache.entryCount(), 2);
  QVERIFY(cache.find(pathB).package == nullptr);
  QVERIFY(cache.find(pathA).package != nullptr);
  QVERIFY(cache.find(pathC).package != nullptr);

  // Overwriting pathA on disk with different size must auto-invalidate cache.
  writeGcode(QStringLiteral("a.gcode"), sampleA + "G1 X15 Y0 E0.8\nG1 X25 Y0 E1.2\n");
  QVERIFY2(cache.find(pathA).package == nullptr,
           "PlatePreviewCache must invalidate entries whose backing file changed on disk");

  // Plate-key removal drops the associated cached package immediately.
  cache.removeByPlateKey(2);
  QVERIFY(cache.find(pathC).package == nullptr);
}

void PreviewParserTests::oversizedPackagesStayWithConsumers()
{
  ScopedAppIdentity identity(QStringLiteral("oversizedPackagesStayWithConsumers"));
  // Grow past the large array threshold, then release the last reader
  // on a package whose cache budget was too small for admission.
  const auto file = writeTempGcode(QStringLiteral(
      "G90\nM83\nG1 X1 Y1 Z0.2 F600\n;TYPE:Outer wall\n;WIDTH:0.4\n;HEIGHT:0.2\n")
      + QStringLiteral("G1 X20 E1\nG1 X1 E1\n").repeated(25000));
  auto small = std::make_shared<OWzx::PreviewRenderPackage>();
  small->sourceGcodePath = file.path;
  small->plateResultKey = 1;
  auto huge = OWzx::PreviewGeometryBuilder::buildFromGCodeFile(file.path);
  QVERIFY(huge);
  QVERIFY(huge->segments.size() * sizeof(OWzx::PreviewSegment) >= 4 * 1024 * 1024);
  huge->plateResultKey = 2;
  const size_t budget = small->estimatedMemoryBytes() * 2;
  QVERIFY(huge->estimatedMemoryBytes() > budget);
  OWzx::PlatePreviewCache cache(budget, 8);
  cache.insert(file.path, 1, small);
  cache.insert(file.path, 2, huge);
  QVERIFY(cache.totalMemoryBytes() <= budget);
  QCOMPARE(cache.entryCount(), 1);
  QCOMPARE(cache.find(file.path, 1).package.get(), small.get());
  QVERIFY(!cache.find(file.path, 2).package);
  const std::weak_ptr<const OWzx::PreviewRenderPackage> released = huge;
  huge.reset();
  QVERIFY(released.expired());

  auto index = std::make_shared<OWzx::PreviewSourceIndex>();
  index->textArena.fill('A', qsizetype(budget + 1));
  cache.attachSourceIndex(small, index);
  QVERIFY(!cache.find(file.path, 1).sourceIndex);
  QCOMPARE(cache.totalMemoryBytes(), small->estimatedMemoryBytes());
  cache.setMaxMemoryBytes(0);
  QCOMPARE(cache.totalMemoryBytes(), size_t(0));
  QCOMPARE(cache.entryCount(), 0);

  // The worker's package must still reach the viewer without parsing it
  // again, even if the receiver's cache cannot admit a single package.
  ProjectService project;
  SliceService slice(&project);
  OWzx::SceneRenderStore store;
  PreviewViewModel preview(&project, &slice);
  preview.setSceneRenderStore(&store);
  slice.setPreviewCacheMaxMemoryBytes(1);
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const auto path = dir.filePath(QStringLiteral("oversize.gcode"));
  QVERIFY(QFile::copy(file.path, path));
  QVERIFY(slice.loadGCodeFromPrevious(path));
  QTRY_VERIFY_WITH_TIMEOUT(!slice.slicing(), 30000);
  QVERIFY2(preview.previewReady(), qPrintable(slice.statusLabel()));
  QCOMPARE(preview.gcodeTextParseCount(), 0);
  QCOMPARE(slice.previewCacheMemoryBytes(), size_t(0));
  QVERIFY(store.previewSnapshot() && store.previewSnapshot()->package);
  const std::weak_ptr<const OWzx::PreviewRenderPackage> displayed = store.previewSnapshot()->package;
  auto heldSnapshot = store.previewSnapshot();
  const auto *first = heldSnapshot->package->segments.data();
  QVERIFY(heldSnapshot->package->segments.size() >= 50000);
  QTRY_VERIFY_WITH_TIMEOUT(preview.gcodeLineCount() > 0, 30000);
  QCOMPARE(slice.previewCacheMemoryBytes(), size_t(0));
  slice.clearResults();
  QVERIFY(!preview.previewReady());
  // A render snapshot outlives eviction and keeps its segment addresses.
  QVERIFY(!displayed.expired());
  QCOMPARE(heldSnapshot->package->segments.data(), first);
  QCOMPARE(heldSnapshot->package->segments.back().x2, 1.f);
  heldSnapshot.reset();
  QTRY_VERIFY_WITH_TIMEOUT(displayed.expired(), 30000);
}

void PreviewParserTests::ninePlateColdRotationAndSupersession()
{
  ScopedAppIdentity identity(QStringLiteral("ninePlateColdRotationAndSupersession"));
  QTemporaryDir files;
  QVERIFY(files.isValid());
  ProjectService project;
  SliceService slice(&project);
  OWzx::SceneRenderStore store;
  PreviewViewModel preview(&project, &slice);
  preview.setSceneRenderStore(&store);
  for (int i = 1; i < 9; ++i)
    QVERIFY(project.addPlate());
  QCOMPARE(project.plateCount(), 9);
  const auto path = [&](int i) { return files.filePath(QStringLiteral("plate-%1.gcode").arg(i)); };
  for (int i = 0; i < 9; ++i) {
    QFile f(path(i));
    QVERIFY(f.open(QIODevice::WriteOnly));
    const auto data = QByteArray("G90\nM83\nG1 X1 Y1 Z0.2 F600\n;TYPE:Outer wall\n;WIDTH:0.4\n"
                                 ";HEIGHT:0.2\nG1 X") + QByteArray::number(20 + i) + " E1\n";
    QCOMPARE(f.write(data), data.size());
    f.close();
    if (project.currentPlateIndex() != i)
      QVERIFY(project.setCurrentPlateIndex(i));
    QVERIFY(slice.loadGCodeFromPrevious(f.fileName()));
    QTRY_VERIFY_WITH_TIMEOUT(!slice.slicing(), 30000);
    QVERIFY2(slice.hasPlateResult(i), qPrintable(slice.statusLabel()));
    QVERIFY(preview.previewReady());
    QTRY_VERIFY_WITH_TIMEOUT(preview.gcodeLineCount() > 0, 30000);
    QVERIFY(slice.previewCacheEntryCount() <= 8);
  }
  QCOMPARE(slice.previewCacheEntryCount(), 8);
  QVERIFY(!slice.hasCachedPreviewPackage(path(0)));
  QCOMPARE(preview.gcodeTextParseCount(), 0);
  const auto before = preview.previewPackageApplyCount();
  // Neither cold request can deliver a result before the event loop turns.
  // Switch back to hot plate 8 while the first read is still outstanding.
  QVERIFY(project.setCurrentPlateIndex(0));
  QVERIFY(slice.activatePlateResult(0));
  QVERIFY(!preview.previewReady());
  QVERIFY(store.previewSnapshot()->isEmpty());
  QVERIFY(slice.activatePlateResult(0));
  QCOMPARE(preview.gcodeTextParseCount(), 1);
  QVERIFY(project.setCurrentPlateIndex(8));
  QVERIFY(slice.activatePlateResult(8));
  QVERIFY(preview.previewReady());
  QCOMPARE(preview.previewPackageApplyCount(), before + 1);

  QElapsedTimer clock;
  clock.start();
  for (int i = 0; i < 9; ++i) {
    QVERIFY(!slice.hasCachedPreviewPackage(path(i)));
    QVERIFY(project.setCurrentPlateIndex(i));
    const auto start = clock.nsecsElapsed();
    QVERIFY(slice.activatePlateResult(i));
    const auto returned = clock.nsecsElapsed();
    QVERIFY(!preview.previewReady());
    QTRY_VERIFY_WITH_TIMEOUT(preview.previewReady(), 30000);
    const auto snap = store.previewSnapshot();
    QVERIFY(snap && snap->package);
    QCOMPARE(snap->package->resultId, slice.plateResultId(i));
    QCOMPARE(snap->package->plateResultKey, project.platePrintIndex(i));
    QCOMPARE(snap->package->sourceGcodePath, path(i));
    QVERIFY(!snap->package->segments.empty());
    QCOMPARE(snap->package->segments.back().x2, float(project.plateOrigin(i).x()) + 20.f + i);
    QCOMPARE(snap->package->segments.back().y2, float(project.plateOrigin(i).y()) + 1.f);
    QCOMPARE(preview.previewPackageApplyCount(), before + 2 + i);
    QCOMPARE(slice.previewCacheEntryCount(), 8);
    qInfo() << "cold preview plate" << i << "dispatch_us" << (returned - start) / 1000
            << "cpu_cache_bytes" << slice.previewCacheMemoryBytes();
  }
  QCOMPARE(preview.gcodeTextParseCount(), 10);
  // Three misses in one event turn allocate at most one arena. Plate 1
  // must be superseded before its parse starts. Only plate 2 can publish.
  slice.setPreviewCacheMaxMemoryBytes(0);
  for (int i = 0; i < 3; ++i) {
    QVERIFY(project.setCurrentPlateIndex(i));
    QVERIFY(slice.activatePlateResult(i));
    QVERIFY(!preview.previewReady());
  }
  QCOMPARE(preview.gcodeTextParseCount(), 11);
  QTRY_VERIFY_WITH_TIMEOUT(preview.previewReady(), 30000);
  QCOMPARE(preview.gcodeTextParseCount(), 12);
  QCOMPARE(preview.previewPackageApplyCount(), before + 11);
  QVERIFY(store.previewSnapshot() && store.previewSnapshot()->package);
  QCOMPARE(store.previewSnapshot()->package->resultId, slice.plateResultId(2));
  QCOMPARE(slice.previewCacheMemoryBytes(), size_t(0));

  // A file replacement after dispatch invalidates the read and must not
  // be accepted on a repeated activation of the same result either.
  QVERIFY(project.setCurrentPlateIndex(3));
  QVERIFY(slice.activatePlateResult(3));
  QFile changed(path(3));
  QVERIFY(changed.open(QIODevice::WriteOnly | QIODevice::Append));
  QVERIFY(changed.write("G1 X55 E1\n") > 0);
  changed.close();
  QVERIFY(QThreadPool::globalInstance()->waitForDone(30000));
  QCoreApplication::processEvents();
  QVERIFY(!preview.previewReady());
  QVERIFY(slice.activatePlateResult(3));
  QCOMPARE(preview.gcodeTextParseCount(), 13);
  QCOMPARE(preview.previewPackageApplyCount(), before + 11);

  // Close with a read in flight. Drain the pool only in this isolated test.
  QVERIFY(project.setCurrentPlateIndex(4));
  QVERIFY(slice.activatePlateResult(4));
  QVERIFY(!preview.previewReady());
  slice.clearResults();
  QVERIFY(QThreadPool::globalInstance()->waitForDone(30000));
  QCoreApplication::processEvents();
  QCOMPARE(preview.previewPackageApplyCount(), before + 11);
  QVERIFY(!preview.previewReady());
  QVERIFY(store.previewSnapshot()->isEmpty());
  QCOMPARE(slice.previewCacheEntryCount(), 0);
}

void PreviewParserTests::externalRequestLifetime()
{
  ScopedAppIdentity identity(QStringLiteral("externalRequestLifetime"));
  const auto a = writeTempGcode(QStringLiteral("G1 X1 Y1 F600\nG1 X2 E1\n"));
  const auto b = writeTempGcode(QStringLiteral("G1 X5 Y5 F600\nG1 X6 E2\n"));
  ProjectService project;
  SliceService slice(&project);
  auto vm = std::make_unique<PreviewViewModel>(&project, &slice);
  int stale = 0;
  int accepted = 0;
  vm->prepareExternalGcodeAsync(a.path, [&](const auto &pkg) {
    QVERIFY(!pkg);
    ++stale;
  });
  vm->prepareExternalGcodeAsync(b.path, [&](const auto &pkg) {
    QCOMPARE(QThread::currentThread(), vm->thread());
    QVERIFY(pkg && !pkg->segments.empty());
    QCOMPARE(pkg->segments.back().x2, 6.f);
    ++accepted;
  });
  QCOMPARE(stale + accepted, 0);
  QTRY_COMPARE_WITH_TIMEOUT(stale, 1, 30000);
  QTRY_COMPARE_WITH_TIMEOUT(accepted, 1, 30000);
  vm->prepareExternalGcodeAsync(a.path, [&](const auto &pkg) {
    QVERIFY(!pkg);
    ++stale;
  });
  QVERIFY(QFile::remove(a.path));
  QTRY_COMPARE_WITH_TIMEOUT(stale, 2, 30000);
  vm->prepareExternalGcodeAsync(b.path, [&](const auto &pkg) {
    QVERIFY(!pkg);
    ++stale;
  });
  slice.clearResults();
  QTRY_COMPARE_WITH_TIMEOUT(stale, 3, 30000);
  vm->prepareExternalGcodeAsync(b.path, [&](const auto &) { ++accepted; });
  vm.reset();
  QVERIFY(QThreadPool::globalInstance()->waitForDone(30000));
  QCoreApplication::processEvents();
  QCOMPARE(accepted, 1);
}

void PreviewParserTests::test_multi_plate_switch_hits_preview_cache_without_text_reparse()
{
  ScopedAppIdentity identity(QStringLiteral("PhaseBPlateCache"));

  ProjectService project;
  SliceService slice(&project);
  OWzx::SceneRenderStore store;
  PreviewViewModel preview(&project, &slice);
  preview.setSceneRenderStore(&store);

  const QString plate0Path = slicePrusaFixture(project, slice);
  if (plate0Path.isEmpty())
    QSKIP("Slice failed in this environment -- cannot exercise multi-plate preview cache");
  QVERIFY2(preview.previewReady(), "plate 0 preview must be ready after slice");
  QTRY_VERIFY_WITH_TIMEOUT(preview.gcodeLineCount() > 0, 30000);
  QVERIFY2(!preview.fullConfig().isEmpty(), "plate 0 async source index must populate fullConfig");
  const int plate0Moves = preview.moveCount();
  const int plate0Lines = preview.gcodeLineCount();
  QCOMPARE(preview.gcodeTextParseCount(), 0);

  // Clone onto plate 1 and slice plate 1 as well.
  QVERIFY2(project.clonePlate(0), "clonePlate must create plate 1");
  QVERIFY(project.setCurrentPlateIndex(1));

  QSignalSpy finishedSpy(&slice, &SliceService::sliceFinished);
  QSignalSpy failedSpy(&slice, &SliceService::sliceFailed);
  slice.startSlice(QStringLiteral("p1_cache_plate1"));
  QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() > 0 || failedSpy.count() > 0, 120000);
  QVERIFY2(finishedSpy.count() > 0 && failedSpy.isEmpty(), "plate 1 slice must succeed");
  const QString plate1Path = slice.outputPath();
  QVERIFY2(preview.previewReady(), "plate 1 preview must be ready after slice");
  QTRY_VERIFY_WITH_TIMEOUT(preview.gcodeLineCount() > 0, 30000);
  QCOMPARE(preview.gcodeTextParseCount(), 0);
  QCOMPARE(slice.previewCacheEntryCount(), 2);

  // Switch Plate 1 -> Plate 0 -> Plate 1 via activatePlateResult:
  // both switches must hit PlatePreviewCache with ZERO disk text re-parses
  // and immediately preserve the cached source window & config.
  const qint64 hitsBefore = slice.previewCacheHitCount();
  QVERIFY(project.setCurrentPlateIndex(0));
  QVERIFY(slice.activatePlateResult(0));
  QCOMPARE(preview.moveCount(), plate0Moves);
  QCOMPARE(preview.gcodeLineCount(), plate0Lines);
  QVERIFY(!preview.fullConfig().isEmpty());
  QCOMPARE(preview.gcodeTextParseCount(), 0);
  QVERIFY2(slice.previewCacheHitCount() > hitsBefore,
           "switching back to plate 0 must hit PlatePreviewCache");

  const qint64 hitsAfterPlate0 = slice.previewCacheHitCount();
  QVERIFY(project.setCurrentPlateIndex(1));
  QVERIFY(slice.activatePlateResult(1));
  QVERIFY(preview.previewReady());
  QVERIFY(preview.gcodeLineCount() > 0);
  QCOMPARE(preview.gcodeTextParseCount(), 0);
  QVERIFY2(slice.previewCacheHitCount() > hitsAfterPlate0,
           "switching back to plate 1 must hit PlatePreviewCache");

  // Evict the inactive package while preserving the actual slice file.
  // Re-entering the plate must rebuild geometry at that plate's origin.
  QVERIFY(project.setCurrentPlateIndex(0));
  QVERIFY(slice.activatePlateResult(0));
  slice.setPreviewCacheMaxEntries(1);
  QVERIFY(!slice.hasCachedPreviewPackage(plate1Path));
  slice.setPreviewCacheMaxEntries(OWzx::PlatePreviewCache::kDefaultMaxEntries);
  QVERIFY(project.setCurrentPlateIndex(1));
  QVERIFY(slice.activatePlateResult(1));
  QCOMPARE(preview.gcodeTextParseCount(), 1);
  QVERIFY(!preview.previewReady());
  QTRY_VERIFY_WITH_TIMEOUT(preview.previewReady(), 30000);
  const auto restored = store.previewSnapshot();
  QVERIFY(restored && restored->package);
  QCOMPARE(restored->package->plateResultKey, project.platePrintIndex(1));
  QVERIFY(restored->package->sceneMaxX > float(project.plateOrigin(1).x()));

  // Removing plate 0's result must drop its cache entry cleanly.
  slice.removePlateResult(0);
  QCOMPARE(slice.previewCacheEntryCount(), 1);

  // Reuse the identical local file on a different plate. The two
  // world-space payloads must stay distinct and individually reusable.
  QVERIFY(project.setCurrentPlateIndex(0));
  QVERIFY(slice.loadGCodeFromPrevious(plate1Path));
  QTRY_VERIFY_WITH_TIMEOUT(!slice.slicing(), 60000);
  QVERIFY(failedSpy.isEmpty());
  QTRY_VERIFY_WITH_TIMEOUT(preview.gcodeLineCount() > 0, 30000);
  const auto reused = store.previewSnapshot();
  QVERIFY(reused && reused->package);
  QCOMPARE(reused->package->plateResultKey, project.platePrintIndex(0));
  QCOMPARE(slice.previewCacheEntryCount(), 2);
  QVERIFY(project.setCurrentPlateIndex(1));
  QVERIFY(slice.activatePlateResult(1));
  const auto back = store.previewSnapshot();
  QVERIFY(back && back->package);
  QCOMPARE(back->package.get(), restored->package.get());
  QVERIFY(project.setCurrentPlateIndex(0));
  QVERIFY(slice.activatePlateResult(0));
  const auto backAgain = store.previewSnapshot();
  QVERIFY(backAgain && backAgain->package);
  QCOMPARE(backAgain->package.get(), reused->package.get());
  QCOMPARE(preview.gcodeTextParseCount(), 1);

  if (QFileInfo::exists(plate0Path))
    QFile::remove(plate0Path);
  if (QFileInfo::exists(plate1Path))
    QFile::remove(plate1Path);
}

#ifdef HAS_LIBSLIC3R
void PreviewParserTests::formatterPreservesPrecisionAtWideDivisionBoundary()
{
  Slic3r::GCodeFormatter formatter(true);
  formatter.emit_axis('X', -0.00001, 3);
  formatter.emit_axis('Y', -0.007, 3);
  formatter.emit_axis('Z', 0.000000009, 9);
  formatter.emit_axis('E', 4294.967295, 6);
  formatter.emit_axis('E', 4294.967296, 6);
  formatter.emit_axis('E', -1000000.02030, 5);
  formatter.emit_axis('F', 1200.0, 0);
  std::string line;
  formatter.append_to(line);
  QCOMPARE(QString::fromStdString(line),
           QStringLiteral(" X0 Y-.007 Z.000000009 E4294.967295 E4294.967296 E-1000000.0203 F1200\n"));
}

void PreviewParserTests::processorRoleTotalsSurviveLedgerAndStealthChanges()
{
  using namespace OWzx;
  Slic3r::GCodeProcessorResult result;
  result.print_statistics.modes[1].time = 12.f;
  for (int i = 0; i < 3; ++i) {
    Slic3r::GCodeProcessorResult::MoveVertex move{};
    move.type = Slic3r::EMoveType::Extrude;
    move.extrusion_role = i == 1 ? Slic3r::erSupportMaterial : Slic3r::erExternalPerimeter;
    move.position = Slic3r::Vec3f(10.f * (i + 1), 0.f, i == 2 ? .4f : .2f);
    move.gcode_id = 10 + i;
    move.layer_id = i == 2 ? 1 : 0;
    move.print_z = move.position.z();
    move.delta_extruder = 1.f + i;
    move.width = .4f;
    move.height = .2f;
    move.time = {1.f + i, 2.f * (1.f + i)};
    result.moves.push_back(move);
  }
  const auto pkg = PreviewGeometryBuilder::buildFromProcessorResult(result, {});
  QVERIFY(pkg);
  QCOMPARE(pkg->featureCount.value(QStringLiteral("Outer wall")), 2);
  QCOMPARE(pkg->roleTimeAccum.value(QStringLiteral("Outer wall")), 4.);
  QCOMPARE(pkg->roleTimeByIndex.value(11), 2.);
  QCOMPARE(pkg->roleTimeByIndexStealth.value(2), 8.);
  QCOMPARE(pkg->extruderUsedLength.value(0), 6.);
  QCOMPARE(pkg->beadCount, 3u);
  QCOMPARE(pkg->lineCount, 0u);
  QCOMPARE(pkg->normalLayerTime(0), 3.f);
  QCOMPARE(pkg->normalLayerTime(1), 3.f);
  QCOMPARE(pkg->moveAccumulatedTime, std::vector<float>({1, 3, 6}));
  QCOMPARE(pkg->moveAccumulatedTimeStealth, std::vector<float>({2, 6, 12}));
  QCOMPARE(pkg->directMoveLineIndex, QVector<quint32>({10, 11, 12}));
  auto lineOptions = PreviewGeometryBuilder::defaultPrepackOptions();
  lineOptions.viewMode = PreviewVT_LineType;
  const auto lines = PreviewGeometryBuilder::packSegments(*pkg, lineOptions);
  QCOMPARE(lines.gcv1Data.size(), qsizetype(8 + 3 * sizeof(PreviewPackedSegment)));
  for (int i = 0; i < 3; ++i) {
    PreviewPackedSegment line;
    std::memcpy(&line, lines.gcv1Data.constData() + 8 + i * sizeof(line), sizeof(line));
    const auto *rgb = PreviewStyle::kRoleColors[i == 1 ? 11 : 2];
    QCOMPARE(line.r, rgb[0]);
    QCOMPARE(line.g, rgb[1]);
    QCOMPARE(line.b, rgb[2]);
    QCOMPARE(line.layer_time, 3.f);
  }
  auto timeOptions = PreviewGeometryBuilder::defaultPrepackOptions();
  timeOptions.viewMode = PreviewVT_LayerTime;
  timeOptions.stealthTime = true;
  QCOMPARE(PreviewGeometryBuilder::segmentLayerTime(pkg->segments.back(), *pkg, timeOptions), 6.f);
  const auto packed = PreviewGeometryBuilder::packSegments(*pkg, timeOptions);
  QCOMPARE(gcvSegmentCount(packed.gcv1Data), 3);
  QCOMPARE(packed.minValue, 6.f);
  QCOMPARE(packed.maxValue, 6.f);
  QCOMPARE(packed.gcv1Data.size(), qsizetype(8 + 3 * sizeof(PreviewPackedSegment)));
  PreviewPackedSegment last;
  std::memcpy(&last, packed.gcv1Data.constData() + 8 + 2 * sizeof(last), sizeof(last));
  QCOMPARE(last.layer_time, 6.f);
  QCOMPARE(pkg->defaultModeMinValues[PreviewVT_LayerTimeLog], std::log(3.f));

  // Revisit a tool after switching. The zero-length move still contributes
  // to time and filament totals, but has no drawable instance.
  const auto middle = result.moves[1];
  result.moves[1].extruder_id = 7;
  result.moves[1].position = result.moves[0].position;
  const auto switched = PreviewGeometryBuilder::buildFromProcessorResult(result, {});
  QVERIFY(switched);
  QCOMPARE(switched->beadCount, 2u);
  QCOMPARE(switched->extruderUsedLength.value(0), 4.);
  QCOMPARE(switched->extruderUsedLength.value(7), 2.);
  QCOMPARE(switched->toolMotionSeconds.value(0), 4.);
  QCOMPARE(switched->toolMotionSeconds.value(7), 2.);
  QCOMPARE(switched->toolMotionSecondsStealth.value(7), 4.);
  result.moves[1] = middle;

  result.print_statistics.modes[1].time = 0.f;
  result.print_statistics.total_volumes_per_extruder[1] = 10. * PreviewStyle::filamentCrossAreaMm2(1.75f);
  const auto ledger = PreviewGeometryBuilder::buildFromProcessorResult(result, {});
  QVERIFY(ledger);
  QVERIFY(!ledger->extruderUsedLength.contains(0));
  QVERIFY(std::abs(ledger->extruderUsedLength.value(1) - 10.) < 1.e-4);
  QCOMPARE(ledger->roleFilamentLength.value(2), 4.);
  QVERIFY(ledger->roleTimeByIndexStealth.isEmpty());
  QVERIFY(ledger->moveAccumulatedTimeStealth.empty());
  QCOMPARE(PreviewGeometryBuilder::segmentLayerTime(ledger->segments.back(), *ledger, timeOptions), 3.f);

  // Speed samples are real processor records, but the viewer skips them.
  // Two such samples per move must not force the plate out of a 2 MiB cache.
  constexpr int count = 12000;
  Slic3r::GCodeProcessorResult dense;
  dense.moves.reserve(count * 3);
  auto sample = middle;
  sample.extruder_id = 0;
  sample.extrusion_role = Slic3r::erExternalPerimeter;
  for (int i = 0; i < count; ++i) {
    sample.gcode_id = i + 1;
    sample.position.x() = float(1 + i % 200);
    sample.internal_only = true;
    dense.moves.push_back(sample);
    dense.moves.push_back(sample);
    sample.internal_only = false;
    dense.moves.push_back(sample);
  }
  const QString path = QStringLiteral("processor-speed-samples.gcode");
  const auto visible = PreviewGeometryBuilder::buildFromProcessorResult(dense, path);
  QVERIFY(visible);
  QCOMPARE(visible->moveCount, count);
  QCOMPARE(visible->moveAccumulatedTime.back(), 2.f * count);
  QCOMPARE(visible->directMoveLineIndex.back(), quint32(count));
  PlatePreviewCache cache(2 * 1024 * 1024);
  QVERIFY(cache.insert(path, 1, visible));
  QCOMPARE(cache.find(path, 1).package.get(), visible.get());
}
#endif

void PreviewParserTests::externalMotionClockHandlesPaddedVerbsAndUnterminatedLines()
{
  const auto load = [](const QByteArray &verb) {
    QTemporaryFile file;
    if (!file.open())
      return std::shared_ptr<const OWzx::PreviewRenderPackage>{};
    const QByteArray data = "M83\n; path\n" + verb + " X20 E1 F600\nG4 P200\n"
                            + verb + " X30 E1 F1200\n" + verb + " X35 E1 F600";
    file.write(data);
    file.close();
    return std::shared_ptr<const OWzx::PreviewRenderPackage>(
        OWzx::PreviewGeometryBuilder::buildFromGCodeFile(file.fileName()));
  };
  const auto padded = load("G001");
  const auto single = load("G1");
  QVERIFY(padded && single && single->sourceIndex);
  QCOMPARE(single->moveAccumulatedTime.size(), size_t(3));
  QCOMPARE(single->moveAccumulatedTime, padded->moveAccumulatedTime);
  QVERIFY(single->moveAccumulatedTime[0] >= 2.f);
  QVERIFY(single->moveAccumulatedTime[2] > single->moveAccumulatedTime[1]);
  QCOMPARE(single->sourceIndex->lineCount(), 6);
  QCOMPARE(single->sourceIndex->moveIndexAt(5), 2);
  QCOMPARE(single->segments.back().gcodeLine, 6);
}

void PreviewParserTests::test_conflict_result_propagates_to_package_and_viewmodel()
{
#ifndef HAS_LIBSLIC3R
  QSKIP("Requires HAS_LIBSLIC3R");
#else
  using MoveVertex = Slic3r::GCodeProcessorResult::MoveVertex;
  Slic3r::GCodeProcessorResult result;
  result.moves.reserve(3);

  MoveVertex m0;
  m0.type = Slic3r::EMoveType::Travel;
  m0.position = Slic3r::Vec3f(0.0f, 0.0f, 0.2f);
  m0.print_z = 0.2f;
  m0.layer_id = 0;
  result.moves.push_back(m0);

  MoveVertex m1;
  m1.type = Slic3r::EMoveType::Extrude;
  m1.extrusion_role = Slic3r::erExternalPerimeter;
  m1.position = Slic3r::Vec3f(20.0f, 0.0f, 0.2f);
  m1.print_z = 0.2f;
  m1.delta_extruder = 1.0f;
  m1.width = 0.45f;
  m1.height = 0.2f;
  m1.feedrate = 60.0f;
  m1.layer_id = 0;
  result.moves.push_back(m1);

  MoveVertex m2 = m1;
  m2.position = Slic3r::Vec3f(20.0f, 20.0f, 0.4f);
  m2.print_z = 0.4f;
  m2.layer_id = 1;
  result.moves.push_back(m2);

  // Case 1: layer = -1 forces Z-to-layer resolution against pkg->layerZs.
  result.conflict_result =
      Slic3r::ConflictResult("PartA", "PartB", 0.35, this, this);

  auto pkg = OWzx::PreviewGeometryBuilder::buildFromProcessorResult(result, {});
  QVERIFY(pkg);
  QVERIFY(pkg->conflictInfo.valid);
  QCOMPARE(pkg->conflictInfo.objName1, QStringLiteral("PartA"));
  QCOMPARE(pkg->conflictInfo.objName2, QStringLiteral("PartB"));
  QVERIFY(qFuzzyCompare(pkg->conflictInfo.heightMm, 0.35f));
  QCOMPARE(pkg->conflictInfo.layer, 1);

  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  QVERIFY(preview.loadFromProcessorResult(result, {}));
  QVERIFY(preview.hasConflict());
  QCOMPARE(preview.conflictObjectName1(), QStringLiteral("PartA"));
  QCOMPARE(preview.conflictObjectName2(), QStringLiteral("PartB"));
  QCOMPARE(preview.conflictLayer(), 1);
  QVERIFY(preview.conflictMessage().contains(QStringLiteral("PartA")));
  QVERIFY(preview.conflictMessage().contains(QStringLiteral("PartB")));
  QVERIFY(preview.warningSummary().contains(QStringLiteral("PartA")));

  preview.setLayerRange(0, 0);
  QCOMPARE(preview.currentLayerMax(), 0);
  preview.jumpToConflictLayer();
  QCOMPARE(preview.currentLayerMax(), 1);

  // Case 2: empty _objName1 (wipe tower) + explicit layer = 0.
  result.conflict_result =
      Slic3r::ConflictResult("", "PartB", 0.20, nullptr, this);
  result.conflict_result->layer = 0;
  QVERIFY(preview.loadFromProcessorResult(result, {}));
  QVERIFY(preview.hasConflict());
  QCOMPARE(preview.conflictLayer(), 0);
  QVERIFY(preview.conflictMessage().contains(QStringLiteral("PartB")));
  QVERIFY(!preview.conflictMessage().startsWith(QStringLiteral("检测到打印冲突： 与")));
#endif
}

// Conflict layer resolution boundaries (upstream libvgcode
// Layers::get_layer_id_at, Layers.cpp:76-80, consumed at
// GCodeViewer.cpp:1847): the conflict height resolves against the layer Z
// table even when it lands exactly on a layer, below the first layer, or
// above the top layer, and an out-of-range preset layer falls back to the
// Z resolution. Displayed layer numbers are 1-based (conflictMessage).
void PreviewParserTests::test_conflict_layer_resolution_boundaries()
{
#ifndef HAS_LIBSLIC3R
  QSKIP("Requires HAS_LIBSLIC3R");
#else
  using MoveVertex = Slic3r::GCodeProcessorResult::MoveVertex;
  // GCodeProcessorResult is neither copyable nor movable (it owns a mutex),
  // so the fixture fills an out-param in place.
  const auto fillResult = [](Slic3r::GCodeProcessorResult &result, double height, int presetLayer) {
    MoveVertex m0;
    m0.type = Slic3r::EMoveType::Extrude;
    m0.extrusion_role = Slic3r::erExternalPerimeter;
    m0.position = Slic3r::Vec3f(0.0f, 0.0f, 0.2f);
    m0.print_z = 0.2f;
    m0.delta_extruder = 1.0f;
    m0.width = 0.45f;
    m0.height = 0.2f;
    m0.feedrate = 60.0f;
    m0.layer_id = 0;
    result.moves.push_back(m0);
    MoveVertex m1 = m0;
    m1.position = Slic3r::Vec3f(20.0f, 0.0f, 0.2f);
    result.moves.push_back(m1);
    MoveVertex m2 = m0;
    m2.position = Slic3r::Vec3f(20.0f, 20.0f, 0.4f);
    m2.print_z = 0.4f;
    m2.layer_id = 1;
    result.moves.push_back(m2);
    result.conflict_result = Slic3r::ConflictResult("PartA", "PartB", height, nullptr, nullptr);
    result.conflict_result->layer = presetLayer;
  };

  const auto packageLayerFor = [&fillResult](double height, int presetLayer) {
    Slic3r::GCodeProcessorResult result;
    fillResult(result, height, presetLayer);
    auto pkg = OWzx::PreviewGeometryBuilder::buildFromProcessorResult(result, {});
    return pkg ? pkg->conflictInfo.layer : -999;
  };

  // Exactly on the second layer's Z.
  QCOMPARE(packageLayerFor(0.40, -1), 1);
  // Between layers resolves to the next layer up.
  QCOMPARE(packageLayerFor(0.35, -1), 1);
  // Exactly on the first layer's Z.
  QCOMPARE(packageLayerFor(0.20, -1), 0);
  // Below the first layer clamps to layer 0.
  QCOMPARE(packageLayerFor(0.05, -1), 0);
  // Above the top layer clamps to the last layer.
  QCOMPARE(packageLayerFor(0.99, -1), 1);
  // An out-of-range preset layer falls back to Z resolution.
  QCOMPARE(packageLayerFor(0.20, 99), 0);

  // The view model surfaces the same layer and a 1-based message number.
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  Slic3r::GCodeProcessorResult vmResult;
  fillResult(vmResult, 0.40, -1);
  QVERIFY(preview.loadFromProcessorResult(vmResult, {}));
  QVERIFY(preview.hasConflict());
  QCOMPARE(preview.conflictLayer(), 1);
  QVERIFY2(preview.conflictMessage().contains(QStringLiteral("2")),
           "conflict message must show the 1-based layer number");
#endif
}

// 5.2 batch A1 real-slice close-out (upstream Print::process ->
// ConflictChecker::find_inter_of_lines_in_diff_objs -> export_gcode hand-off
// -> GCodeProcessorResult::conflict_result -> package -> VM): two genuinely
// overlapping 20 mm cubes on one plate MUST produce a valid conflict with
// both object names, a height inside the overlap Z range and a layer inside
// the table -- plus the contained-in-bed verdict of the same package.
// Negative control: two separated cubes slice clean (no conflict).
void PreviewParserTests::sliceConflictEndToEnd()
{
#ifndef HAS_LIBSLIC3R
  QSKIP("Requires HAS_LIBSLIC3R");
#else
  ScopedAppIdentity identity(QStringLiteral("SliceConflictE2E"));

  // One slice leg per project (fresh state); plain bool result + message so
  // QTest macros never early-return from the lambda. A real model import is
  // required (the slice dispatch keys on the project source path), then a
  // 20 mm cube: arrange separates them for the negative leg, and the overlap
  // leg parks the cube on the model's exact instance offset instead.
  const auto sliceTwoCubes = [](bool overlap, QString *gcodePathOut,
                                QString *errorOut) -> bool {
    ProjectService project;
    SliceService slice(&project);
    PreviewViewModel preview(&project, &slice);
    slice.setBedShape({QPointF(0, 0), QPointF(220, 0), QPointF(220, 220), QPointF(0, 220)});
    QHash<QString, QVariant> cfg;
    cfg.insert(QStringLiteral("printable_height"), 250.0);
    cfg.insert(QStringLiteral("nozzle_diameter"), QVariantList{0.4});
    slice.setMergedPresetConfig(cfg);

    QSignalSpy loadSpy(&project, &ProjectService::loadFinished);
    const QString stlPath = QDir(QStringLiteral(QT_TESTCASE_SOURCEDIR))
                                .filePath(QStringLiteral(
                                    "third_party/OrcaSlicer/tests/data/test_3mf/Prusa.stl"));
    if (!project.loadFile(stlPath) && loadSpy.isEmpty())
    {
      *errorOut = QStringLiteral("loadFile did not start");
      return false;
    }
    if (!loadSpy.wait(30000) && loadSpy.isEmpty())
    {
      *errorOut = QStringLiteral("loadFile did not finish");
      return false;
    }
    if (!loadSpy.takeFirst().at(0).toBool())
    {
      *errorOut = QStringLiteral("loadFile failed");
      return false;
    }
    if (project.addPrimitiveToPlate(0) < 0)
    {
      *errorOut = QStringLiteral("addPrimitiveToPlate failed");
      return false;
    }
    project.arrangeObjects(5.0f, false, false, QStringLiteral("0,0,220,0,220,220,0,220"));
    if (overlap)
    {
      // Park the cube on the model's world bbox corner -> their extrusion
      // paths must collide (setObjectPosition writes the real ModelInstance;
      // the GL frame round-trip x->x, z->y, -y->z is lossless).
      const Slic3r::Model *setupModel = project.rawModel();
      if (!setupModel || setupModel->objects.size() < 2
          || setupModel->objects[0]->instances.empty()
          || setupModel->objects[1]->instances.empty())
      {
        *errorOut = QStringLiteral("setup model missing objects");
        return false;
      }
      const Slic3r::BoundingBoxf3 modelBox = setupModel->objects[0]->instance_bounding_box(0);
      const Slic3r::BoundingBoxf3 cubeBox = setupModel->objects[1]->instance_bounding_box(0);
      const Slic3r::Vec3d delta = modelBox.min - cubeBox.min;
      const Slic3r::Vec3d cubeOffset = setupModel->objects[1]->instances.front()->get_offset()
                                       + delta;
      if (!project.setObjectPosition(1, float(cubeOffset.x()), float(cubeOffset.z()),
                                     float(-cubeOffset.y())))
      {
        *errorOut = QStringLiteral("setObjectPosition failed");
        return false;
      }
    }

    QSignalSpy finishedSpy(&slice, &SliceService::sliceFinished);
    QSignalSpy failedSpy(&slice, &SliceService::sliceFailed);
    slice.startSlice(QStringLiteral("conflict_e2e"));
    QElapsedTimer guard;
    guard.start();
    while (finishedSpy.isEmpty() && failedSpy.isEmpty() && guard.elapsed() < 180000)
      QCoreApplication::processEvents(QEventLoop::AllEvents, 200);
    if (!failedSpy.isEmpty() || finishedSpy.isEmpty())
    {
      *errorOut = QStringLiteral("slice did not finish: failed=%1 reason=%2")
                      .arg(failedSpy.isEmpty() ? 0 : failedSpy.count())
                      .arg(failedSpy.isEmpty() ? QString() : failedSpy.front().at(0).toString());
      return false;
    }
    *gcodePathOut = slice.outputPath();
    if (!preview.previewReady())
    {
      *errorOut = QStringLiteral("preview not ready after slice");
      return false;
    }
    if (!overlap)
    {
      // Negative control: separated cubes slice clean.
      if (preview.hasConflict())
      {
        *errorOut = QStringLiteral("separated cubes must not conflict: %1")
                        .arg(preview.conflictMessage());
        return false;
      }
      return true;
    }
    // Overlap leg: the engine must report the collision.
    if (!preview.hasConflict())
    {
      *errorOut = QStringLiteral("overlapping cubes produced no conflict "
                                 "(path=%1 moves=%2 layers=%3)")
                      .arg(slice.outputPath())
                      .arg(preview.moveCount())
                      .arg(preview.layerCount());
      return false;
    }
    if (preview.conflictObjectName1().isEmpty() || preview.conflictObjectName2().isEmpty())
    {
      *errorOut = QStringLiteral("conflict object names must be non-empty (%1 <-> %2)")
                      .arg(preview.conflictObjectName1(), preview.conflictObjectName2());
      return false;
    }
    // The engine reports the conflicting bucket's bottom Z (upstream
    // conflictPrintZ = bottomZs[i]); a first-layer collision reports 0.
    if (preview.conflictHeightMm() < 0.0 || preview.conflictHeightMm() >= 20.0)
    {
      *errorOut = QStringLiteral("conflict height %1 must be inside the 0..20 overlap Z range")
                      .arg(preview.conflictHeightMm());
      return false;
    }
    if (preview.conflictLayer() < 0 || preview.conflictLayer() >= preview.layerCount())
    {
      *errorOut = QStringLiteral("conflict layer %1 outside [0, %2)")
                      .arg(preview.conflictLayer())
                      .arg(preview.layerCount());
      return false;
    }
    if (!preview.toolpathsContainedInBed())
    {
      *errorOut = QStringLiteral("fully on-bed toolpaths must report contained");
      return false;
    }
    return true;
  };

  QString gcodePath;
  QString error;
  QVERIFY2(sliceTwoCubes(true, &gcodePath, &error),
           qPrintable(QStringLiteral("overlap leg failed: %1").arg(error)));
  if (!gcodePath.isEmpty() && QFileInfo::exists(gcodePath))
    QFile::remove(gcodePath);

  QVERIFY2(sliceTwoCubes(false, &gcodePath, &error),
           qPrintable(QStringLiteral("separated leg failed: %1").arg(error)));
  if (!gcodePath.isEmpty() && QFileInfo::exists(gcodePath))
    QFile::remove(gcodePath);
#endif
}

// 5.2 batch A1 (upstream NotificationManager.cpp:2717-2762 Jump-to +
// GCodeViewer.cpp:1688 contained_in_bed): the locate entry carries BOTH
// conflicted names, the EditorViewModel resolves exact names and selects the
// whole resolved pair, and an outside-bed package drives
// toolpathsContainedInBed == false through the view model (the banner gate).
void PreviewParserTests::conflictLocateResolvesBothObjects()
{
#ifndef HAS_LIBSLIC3R
  QSKIP("Requires HAS_LIBSLIC3R");
#else
  using MoveVertex = Slic3r::GCodeProcessorResult::MoveVertex;
  ProjectService project;
  SliceService slice(&project);
  EditorViewModel editor(&project, &slice);
  QVERIFY(project.addPrimitiveToPlate(0) >= 0);
  QVERIFY(project.addPrimitiveToPlate(0) >= 0);
  editor.rebuildAndNotify();
  QVERIFY(editor.renameObject(0, QStringLiteral("PartA")));
  QVERIFY(editor.renameObject(1, QStringLiteral("PartB")));
  editor.rebuildAndNotify();

  // Exact-name resolution: first exact match wins; unknown / empty -> -1.
  QCOMPARE(editor.sourceIndexForObjectName(QStringLiteral("PartA")), 0);
  QCOMPARE(editor.sourceIndexForObjectName(QStringLiteral("PartB")), 1);
  QCOMPARE(editor.sourceIndexForObjectName(QStringLiteral("Missing")), -1);
  QCOMPARE(editor.sourceIndexForObjectName(QString()), -1);

  // Synthetic conflict package with the two real object names.
  // GCodeProcessorResult is neither copyable nor movable (it owns a mutex),
  // so the fixture refills an out-param in place.
  const auto fillResult = [](Slic3r::GCodeProcessorResult &out, bool withConflict) {
    MoveVertex m0;
    m0.type = Slic3r::EMoveType::Extrude;
    m0.extrusion_role = Slic3r::erExternalPerimeter;
    m0.position = Slic3r::Vec3f(50.0f, 50.0f, 0.2f);
    m0.print_z = 0.2f;
    m0.delta_extruder = 1.0f;
    m0.width = 0.45f;
    m0.height = 0.2f;
    m0.feedrate = 60.0f;
    m0.layer_id = 0;
    out.moves.push_back(m0);
    if (withConflict)
    {
      out.conflict_result =
          Slic3r::ConflictResult(QStringLiteral("PartA").toStdString(),
                                 QStringLiteral("PartB").toStdString(), 0.2, nullptr, nullptr);
      out.conflict_result->layer = 0;
    }
  };
  Slic3r::GCodeProcessorResult result;
  fillResult(result, /*withConflict=*/true);

  PreviewViewModel preview(&project, &slice);
  QVERIFY(preview.loadFromProcessorResult(result, {}));
  QVERIFY(preview.hasConflict());

  // locateConflict() emits both names once, and is a no-op without conflict.
  QSignalSpy locateSpy(&preview, &PreviewViewModel::conflictLocateRequested);
  preview.locateConflict();
  QCOMPARE(locateSpy.count(), 1);
  const QList<QVariant> arguments = locateSpy.takeFirst();
  QCOMPARE(arguments.at(0).toString(), QStringLiteral("PartA"));
  QCOMPARE(arguments.at(1).toString(), QStringLiteral("PartB"));
  preview.setLayerRange(0, 0); // any state; then a conflict-free reload below guards the no-op
  {
    Slic3r::GCodeProcessorResult clean;
    fillResult(clean, /*withConflict=*/false);
    QVERIFY(preview.loadFromProcessorResult(clean, {}));
    QVERIFY(!preview.hasConflict());
    QSignalSpy quietSpy(&preview, &PreviewViewModel::conflictLocateRequested);
    preview.locateConflict();
    QCOMPARE(quietSpy.count(), 0);
  }

  // Reload the conflicted package (the clean reload above reset it).
  QVERIFY(preview.loadFromProcessorResult(result, {}));
  QVERIFY(preview.hasConflict());

  // selectObjectsByNames selects BOTH resolved objects (upstream selects the
  // whole pair); partial resolution selects whichever resolves; nothing
  // resolvable reports false and leaves the selection alone.
  QVERIFY(editor.selectObjectsByNames({QStringLiteral("PartA"), QStringLiteral("PartB")}));
  QCOMPARE(editor.selectedObjectCount(), 2);
  QVERIFY(editor.selectObjectsByNames({QStringLiteral("Missing")}) == false);
  QCOMPARE(editor.selectedObjectCount(), 2);
  QVERIFY(editor.selectObjectsByNames({QStringLiteral("PartB"), QStringLiteral("Missing")}));
  QCOMPARE(editor.selectedObjectCount(), 1);
  QCOMPARE(editor.selectedSourceObjectIndex(), 1);
  QVERIFY(editor.selectObjectsByNames({QString(), QStringLiteral("PartA")}));
  QCOMPARE(editor.selectedObjectCount(), 1);
  QCOMPARE(editor.selectedSourceObjectIndex(), 0);

  // contained_in_bed verdicts flow package -> VM. Same moves, different bed:
  // the 0..10 mm rect bed excludes the x=50 move; the 0..200 mm bed keeps it.
  const OWzx::PreviewBedContext smallBed{{QPointF(0, 0), QPointF(10, 0), QPointF(10, 10), QPointF(0, 10)}, 250.0};
  const OWzx::PreviewBedContext bigBed{{QPointF(0, 0), QPointF(200, 0), QPointF(200, 200), QPointF(0, 200)}, 250.0};
  auto pkgSmall = OWzx::PreviewGeometryBuilder::buildFromProcessorResult(result, {}, {}, smallBed);
  auto pkgBig = OWzx::PreviewGeometryBuilder::buildFromProcessorResult(result, {}, {}, bigBed);
  QVERIFY(pkgSmall && pkgBig);
  QCOMPARE(pkgSmall->toolpathsContainedInBed, false);
  QCOMPARE(pkgBig->toolpathsContainedInBed, true);

  const QString externalPath = QDir(QCoreApplication::applicationDirPath())
                                   .filePath(QStringLiteral("conflict_outside_bed.gcode"));
  QVERIFY(preview.applyPreparedExternalGcode(pkgSmall, externalPath));
  QVERIFY(preview.hasConflict());
  QCOMPARE(preview.toolpathsContainedInBed(), false);
  QVERIFY(preview.applyPreparedExternalGcode(pkgBig, externalPath));
  QVERIFY(preview.hasConflict());
  QCOMPARE(preview.toolpathsContainedInBed(), true);
  QFile::remove(externalPath);
#endif
}

// Layer time semantics (upstream IMSlider::SetLayersTimes converts per-layer
// times to cumulative m_layers_times, IMSlider.cpp:327-356; the tick tooltip
// reads the cumulative value above the tick). OWzx keeps per-layer seconds
// in the package and sums on demand: layerTimeAt is per-layer,
// layerTimeCumulative(layer) is the elapsed time at the end of that layer.
void PreviewParserTests::test_layer_time_and_cumulative_semantics()
{
  const auto tmp = writeTempGcode(QStringLiteral(
      "T0\nG28\n"
      ";LAYER:0\n;TYPE:Outer wall\n"
      "G1 X10 Y10 Z0.2 F3000\n"
      "G1 X60 Y10 E2.5 F1800\n"
      "G1 X60 Y60 E5.0 F1800\n"
      ";LAYER:1\n;TYPE:Outer wall\n"
      "G1 X10 Y60 Z0.4 E7.5 F1800\n"
      "G1 X10 Y10 E10.0 F1800\n"
      ";LAYER:2\n;TYPE:Outer wall\n"
      "G1 X60 Y10 Z0.6 E12.5 F1800\n"
      "G1 X60 Y60 E15.0 F1800\n"));
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  QVERIFY2(preview.loadGCodeForPreview(tmp.path), "layer-time gcode should parse");
  QCOMPARE(preview.layerCount(), 3);
  QCOMPARE(preview.layerTimeCount(), 3);

  for (int layer = 0; layer < 3; ++layer)
    QVERIFY2(preview.layerTimeAt(layer) > 0.0f,
             qPrintable(QStringLiteral("layer %1 must carry a positive print time").arg(layer)));

  QVERIFY(qFuzzyCompare(preview.layerTimeCumulative(0), preview.layerTimeAt(0)));
  QVERIFY(qFuzzyCompare(preview.layerTimeCumulative(1),
                        preview.layerTimeAt(0) + preview.layerTimeAt(1)));
  const float total = preview.layerTimeAt(0) + preview.layerTimeAt(1) + preview.layerTimeAt(2);
  QVERIFY2(qFuzzyCompare(preview.layerTimeCumulative(2), total),
           "cumulative time at the last layer must equal the sum of per-layer times");
  QVERIFY(preview.layerTimeCumulative(1) >= preview.layerTimeCumulative(0));
  QVERIFY(preview.layerTimeCumulative(2) >= preview.layerTimeCumulative(1));

  // Out-of-range behavior: per-layer reads are zero, cumulative clamps.
  QCOMPARE(preview.layerTimeAt(-1), 0.0f);
  QCOMPARE(preview.layerTimeAt(99), 0.0f);
  QCOMPARE(preview.layerTimeCumulative(-1), 0.0f);
  QVERIFY(qFuzzyCompare(preview.layerTimeCumulative(99), preview.layerTimeCumulative(2)));

  float expectedMax = preview.layerTimeAt(0);
  float expectedMin = preview.layerTimeAt(0);
  for (int layer = 1; layer < 3; ++layer)
  {
    expectedMax = qMax(expectedMax, preview.layerTimeAt(layer));
    expectedMin = qMin(expectedMin, preview.layerTimeAt(layer));
  }
  QVERIFY(qFuzzyCompare(preview.maxLayerTime(), expectedMax));
  QVERIFY(qFuzzyCompare(preview.minLayerTime(), expectedMin));
  const float avg = preview.avgLayerTime();
  QVERIFY(avg >= expectedMin && avg <= expectedMax);

  QVERIFY2(!preview.layerTimeLabel(2).isEmpty(), "cumulative label must render");
  QVERIFY2(preview.layerZAt(0) < preview.layerZAt(2), "layer Z table must ascend");
}

// Playback behavior (OWzx-native: upstream GCodeViewer/IMSlider expose no
// play/pause at all, IMSlider.hpp only stores the slider pointers). The
// timer advances the move cursor inside the visible layer range, pause
// freezes it, play at the end restarts from the range start, playback
// stops itself at the end, and the speed multiplier clamps to [0.25, 8].
void PreviewParserTests::test_playback_animation_behavior()
{
  QString gcode = QStringLiteral("T0\nG28\n;LAYER:0\n;TYPE:Outer wall\nG1 X10 Y10 Z0.2 F3000\n");
  for (int i = 1; i <= 240; ++i)
  {
    const double x = 10.0 + (i % 50);
    const double y = 10.0 + (i / 50);
    gcode += QStringLiteral("G1 X%1 Y%2 E%3 F1800\n")
                 .arg(x, 0, 'f', 1)
                 .arg(y, 0, 'f', 1)
                 .arg(i * 0.05, 0, 'f', 2);
  }
  const auto tmp = writeTempGcode(gcode);
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  QVERIFY2(preview.loadGCodeForPreview(tmp.path), "playback gcode should parse");
  QVERIFY2(preview.moveCount() > 200, "playback fixture must carry enough moves to observe");
  QVERIFY2(!preview.isPlaying(), "playback must start paused");

  preview.setCurrentMove(0);
  const int startMove = preview.currentMove();
  preview.playAnimation();
  QVERIFY2(preview.isPlaying(), "playAnimation must start the timer");
  QTRY_VERIFY_WITH_TIMEOUT(preview.currentMove() > startMove, 5000);

  preview.pauseAnimation();
  QVERIFY2(!preview.isPlaying(), "pauseAnimation must stop the timer");
  const int pausedMove = preview.currentMove();
  QTest::qWait(200);
  QCOMPARE(preview.currentMove(), pausedMove);

  // Speed clamp, applied live even while paused.
  preview.setPlaybackSpeed(100.0);
  QVERIFY(qFuzzyCompare(preview.playbackSpeed(), 8.0));
  preview.setPlaybackSpeed(0.01);
  QVERIFY(qFuzzyCompare(preview.playbackSpeed(), 0.25));
  preview.setPlaybackSpeed(1.0);
  QVERIFY(qFuzzyCompare(preview.playbackSpeed(), 1.0));

  // Play at the end restarts from the range start.
  preview.setCurrentMove(preview.moveCount());
  preview.playAnimation();
  QVERIFY2(preview.isPlaying(), "replay must restart playback");
  QVERIFY2(preview.currentMove() < preview.moveCount(),
           "replay from the end must reset the cursor to the range start");

  // Playback stops itself at the end of the range.
  preview.setPlaybackSpeed(8.0);
  QTRY_VERIFY_WITH_TIMEOUT(!preview.isPlaying(), 10000);
  QVERIFY2(preview.currentMove() >= preview.moveCount() - 12,
           "playback must stop at the end of the range, not mid-way");
}

void PreviewParserTests::test_move_slider_and_stats_chart_sync_contract()
{
  const QDir rootDir(QStringLiteral(QT_TESTCASE_SOURCEDIR));
  auto readRel = [&rootDir](const QString &rel) -> QString {
    QFile f(rootDir.filePath(rel));
    return f.open(QIODevice::ReadOnly | QIODevice::Text) ? QString::fromUtf8(f.readAll()) : QString();
  };

  const QString moveSlider = readRel(QStringLiteral("src/qml_gui/components/MoveSlider.qml"));
  QVERIFY(!moveSlider.isEmpty());
  QVERIFY(moveSlider.contains(QStringLiteral("function syncFromVm()")));
  QVERIFY(moveSlider.contains(QStringLiteral("function onCursorChanged()")));
  QVERIFY(!moveSlider.contains(QStringLiteral("value: root.previewVm ? root.previewVm.currentMove : 0")));

  const QString statsPanel = readRel(QStringLiteral("src/qml_gui/components/StatsPanel.qml"));
  QVERIFY(statsPanel.contains(QStringLiteral("id: layerTimeCanvas")));
  QVERIFY(statsPanel.contains(QStringLiteral("layerTimeAt(")));
  QVERIFY(statsPanel.contains(QStringLiteral("layerTimeLabel(")));

  const QString previewPage = readRel(QStringLiteral("src/qml_gui/pages/PreviewPage.qml"));
  const QString plater = readRel(QStringLiteral("src/qml_gui/pages/Plater.qml"));
  const QString rail = readRel(QStringLiteral("src/qml_gui/components/PreviewLayerRail.qml"));
  QVERIFY(previewPage.contains(QStringLiteral("id: conflictBanner")));
  QVERIFY(previewPage.contains(QStringLiteral("jumpToConflictLayer()")));
  QVERIFY(previewPage.contains(QStringLiteral("conflictActive:")));
  QVERIFY(plater.contains(QStringLiteral("conflictActive:")));
  QVERIFY(plater.contains(QStringLiteral("conflictHeightMm:")));
  QVERIFY(rail.contains(QStringLiteral("id: conflictLayerBadge")));
}

// Batch 3B (P0): the moves slider window mirrors the upstream
// SequentialSlider enabled range (update_moves_slider values span
// get_view_enabled_range; top_layer_only_view_range narrows it to the
// current TOP layer's moves, ViewerImpl.cpp:2107-2120). With topLayerOnly
// on, moveWindowStart/moveWindowEnd must equal the top layer's move bounds;
// narrowing layerMax must refresh the window AND land the cursor at that
// layer's end (upstream SetHigherValue(max)); the full-range API semantics
// (parking at moveCount) stay intact.
void PreviewParserTests::test_batch3b_top_layer_move_window()
{
  const auto tmp = writeTempGcode(QStringLiteral(
      "T0\nG28\n;LAYER:0\n;TYPE:Outer wall\nG1 X10 Y10 Z0.2 F3000\n"
      "G1 X20 Y10 E1 F1800\nG1 X20 Y20 E2 F1800\nG1 X10 Y20 E3 F1800\n"
      ";LAYER:1\n;TYPE:Outer wall\nG1 X30 Y10 Z0.4 F3000\n"
      "G1 X30 Y20 E4 F1800\nG1 X40 Y20 E5 F1800\n"
      ";LAYER:2\n;TYPE:Outer wall\nG1 X50 Y10 Z0.6 F3000\n"
      "G1 X50 Y20 E6 F1800\n"));
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  QVERIFY2(preview.loadGCodeForPreview(tmp.path), "three-layer gcode should parse");
  QCOMPARE(preview.layerCount(), 3);
  QVERIFY2(preview.moveCount() >= 8, "the fixture must carry moves in every layer");

  // Full range, un-scrubbed: the window covers the whole top layer and the
  // cursor sits past it (parked), exactly the upstream un-scrubbed state.
  QCOMPARE(preview.currentLayerMax(), 2);
  QVERIFY(preview.moveWindowEnd() >= preview.moveWindowStart());
  QCOMPARE(preview.currentMove(), preview.moveCount());

  // Narrow to layer 1 from the parked state: the window becomes layer 1's
  // move bounds and the cursor resets to that layer's end (upstream
  // update_moves_slider(true) SetHigherValue(max) for the un-scrubbed
  // handle).
  preview.setLayerRange(0, 1);
  QCOMPARE(preview.currentLayerMax(), 1);
  QVERIFY2(preview.currentMove() == preview.moveWindowEnd(),
           "narrowing layerMax must land the cursor at the new top layer's end");
  QVERIFY2(preview.currentMove() < preview.moveCount(),
           "the parked cursor must de-park into the narrowed layer window");

  // Window bounds equal layer 1's segment bounds (move indices are segment
  // indices in the packed order).
  QVERIFY(preview.moveWindowStart() > 0); // layer 0 moves precede
  QVERIFY(preview.moveWindowEnd() > preview.moveWindowStart());
  QVERIFY(preview.moveWindowEnd() < preview.moveCount());

  // Single-layer scrub keeps the window pinned to the one layer.
  preview.setSingleLayer(true);
  QCOMPARE(preview.currentLayerMin(), 1);
  QCOMPARE(preview.currentLayerMax(), 1);
  QVERIFY(preview.currentMove() == preview.moveWindowEnd());

  // Steps stay inside the window (clamped at its end).
  preview.stepCurrentMove(-1);
  QCOMPARE(preview.currentMove(), preview.moveWindowEnd() - 1);
  preview.stepCurrentMove(5);
  QCOMPARE(preview.currentMove(), preview.moveWindowEnd());

  // Leave one-layer mode: the range widens back to (0, 2).
  preview.setSingleLayer(false);

  // The scrubbed-at-start cursor is the upstream keep_min case: a layer
  // change keeps it at the range start instead of jumping to the end.
  preview.setLayerRange(0, 0);
  preview.setCurrentMove(preview.moveWindowStart());
  const int keepMinMove = preview.currentMove();
  preview.setLayerRange(0, 2);
  QCOMPARE(preview.currentMove(), keepMinMove);
  QVERIFY2(preview.currentMove() < preview.moveWindowStart(),
           "the kept-min cursor stays below the new top-layer window");

  // Full range restores parking at moveCount (regression guard for the
  // existing stepCurrentMove clamp contract).
  preview.setCurrentMove(preview.moveCount());
  QCOMPARE(preview.currentMove(), preview.moveCount());
}

// Batch 3B (P1): segment speeds are upstream mm/s, so the Speed legend can
// never show the 60x mm/min scale (F1800 = 30 mm/s, not 1800) and the
// gradient title carries the upstream unit suffix (GCodeViewer.cpp:4615).
void PreviewParserTests::test_batch3b_speed_legend_mm_per_s()
{
  const auto tmp = writeTempGcode(QStringLiteral(
      "T0\nG28\n;LAYER:0\n;TYPE:Outer wall\nG1 X10 Y10 F3000\n"
      "G1 X20 Y10 E1 F1800\n"
      "G1 X30 Y10 E2 F6000\n"));
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  QVERIFY2(preview.loadGCodeForPreview(tmp.path), "speed gcode should parse");

  preview.setViewModeIndex(PreviewViewModel::VT_Speed);
  // The packed payload rides the same scalar: F1800 -> 30 mm/s.
  const QVariantList stops = preview.legendGradientStops();
  QVERIFY2(!stops.isEmpty(), "the 10-stop gradient must render");
  const double minVal = stops.first().toMap().value(QStringLiteral("value")).toDouble();
  const double maxVal = stops.last().toMap().value(QStringLiteral("value")).toDouble();
  // F1800 = 30 mm/s and F6000 = 100 mm/s define the range; the travel
  // F3000 = 50 mm/s sits inside. The 60x mm/min bug would read 6000 here.
  QVERIFY2(maxVal <= 100.0 && maxVal > 10.0,
           qPrintable(QStringLiteral("Speed legend max must be mm/s scale, got %1").arg(maxVal)));
  QVERIFY2(qAbs(maxVal - 100.0) < 1e-3,
           qPrintable(QStringLiteral("top speed must be 100 mm/s, got %1").arg(maxVal)));
  QVERIFY2(minVal <= 30.0, qPrintable(QStringLiteral("min must be <= 30 mm/s, got %1").arg(minVal)));
  QVERIFY2(preview.legendGradientTitle().contains(QStringLiteral("mm/s")),
           "the Speed legend title must carry the mm/s unit");
  QVERIFY2(!preview.legendGradientIsLength(),
           "Speed is not a length quantity: imperial must never convert it");

  preview.setViewModeIndex(PreviewViewModel::VT_ActualSpeed);
  QVERIFY2(preview.legendGradientTitle().contains(QStringLiteral("mm/s")),
           "Actual Speed title must carry mm/s too");
  // Tool-position readouts stay mm/s as well.
  preview.setViewModeIndex(PreviewViewModel::VT_Speed);
  preview.setCurrentMove(2);
  QVERIFY2(preview.toolActualSpeedYMax() <= 100.0,
           qPrintable(QStringLiteral("actual-speed plot range must be mm/s, got %1")
                          .arg(preview.toolActualSpeedYMax())));
}

// Batch 3B (P1): imperial converts ONLY length legends. The VM exposes the
// gate (legendGradientIsLength: true for Layer height / Line width, false
// for every other unit) and the Legend.qml conversion is gated on it -- a
// Speed or Temperature legend must never be divided by 25.4 / suffixed in.
void PreviewParserTests::test_batch3b_imperial_length_only_legend_gating()
{
  const QDir rootDir(QStringLiteral(QT_TESTCASE_SOURCEDIR));
  QFile legendFile(rootDir.filePath(QStringLiteral("src/qml_gui/components/Legend.qml")));
  QVERIFY2(legendFile.open(QIODevice::ReadOnly | QIODevice::Text), "Legend.qml must be readable");
  const QString legend = QString::fromUtf8(legendFile.readAll());
  QVERIFY2(legend.contains(QStringLiteral("legendGradientIsLength")),
           "the imperial conversion must be gated on legendGradientIsLength");
  // Every conversion site passes through the gate: each line invoking
  // root.lengthValue(...) must carry the lengthLegend gate itself or sit in
  // a ternary whose condition line carries it.
  const QStringList legendLines = legend.split(QLatin1Char('\n'));
  int gateSites = 0;
  for (int i = 0; i < legendLines.size(); ++i)
  {
    if (!legendLines[i].contains(QStringLiteral("root.lengthValue(")))
      continue;
    const bool gatedHere = legendLines[i].contains(QStringLiteral("lengthLegend"));
    const bool gatedAbove = i > 0 && legendLines[i - 1].contains(QStringLiteral("root.lengthLegend && root.imperialUnits"));
    QVERIFY2(gatedHere || gatedAbove,
             qPrintable(QStringLiteral("Legend.qml:%1 converts without the length gate").arg(i + 1)));
    ++gateSites;
  }
  QVERIFY2(gateSites >= 3, "the three conversion sites must all be present");

  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  QVERIFY2(preview.loadGCodeForPreview(fixturePath()), "fixture should parse");

  preview.setViewModeIndex(PreviewViewModel::VT_Height);
  QVERIFY(preview.legendGradientIsLength());
  QVERIFY(preview.legendGradientTitle().contains(QStringLiteral("mm")));
  preview.setViewModeIndex(PreviewViewModel::VT_Width);
  QVERIFY(preview.legendGradientIsLength());
  preview.setViewModeIndex(PreviewViewModel::VT_Temperature);
  QVERIFY2(!preview.legendGradientIsLength(),
           "temperature must never convert under imperial");
  QVERIFY(preview.legendGradientTitle().contains(QStringLiteral("℃")));
  preview.setViewModeIndex(PreviewViewModel::VT_Flow);
  QVERIFY2(!preview.legendGradientIsLength(), "flow must never convert");
  QVERIFY(preview.legendGradientTitle().contains(QStringLiteral("mm³/s")));
  preview.setViewModeIndex(PreviewViewModel::VT_FanSpeed);
  QVERIFY2(!preview.legendGradientIsLength(), "fan speed must never convert");
  preview.setViewModeIndex(PreviewViewModel::VT_LayerTime);
  QVERIFY2(!preview.legendGradientIsLength(), "layer time must never convert");
  preview.setViewModeIndex(PreviewViewModel::VT_Acceleration);
  QVERIFY2(!preview.legendGradientIsLength(), "acceleration must never convert");
}

// Batch 3B (P1): ColorPrint (upstream EViewType::ColorPrint, the Filament
// dropdown row) colors segments by the ColorChange color bands across the
// change Z (LibVGCodeWrapper ObjectHelper + ViewerImpl get_vertex_color),
// falling back cleanly to the extruder colors when no change is defined.
void PreviewParserTests::test_batch3b_colorprint_bands_recolor_segments()
{
  // External G-code with a mid-print color change marker carrying a color.
  const auto tmp = writeTempGcode(QStringLiteral(
      "T0\nG28\n;LAYER:0\n;TYPE:Outer wall\nG1 X10 Y10 Z0.2 F3000\n"
      "G1 X20 Y10 E1 F1800\n"
      ";LAYER:1\n;COLOR_CHANGE,1,#FF00FF\n;TYPE:Outer wall\nG1 X30 Y10 Z0.4 F3000\n"
      "G1 X40 Y10 E2 F1800\n"));
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  QVERIFY2(preview.loadGCodeForPreview(tmp.path), "color-change gcode should parse");
  QVERIFY2(preview.colorChangeCount() == 1, "the color change marker must land a tick");

  // Pack the Filament (ColorPrint) view and inspect the packed colors.
  preview.setViewModeIndex(PreviewViewModel::VT_Filament);
  project.setActiveFilamentColours({QStringLiteral("#FF0000")});
  const QByteArray packed = preview.gcodePreviewData();
  QVERIFY2(packed.size() > 8, "packed payload must exist");
  int count = 0;
  std::memcpy(&count, packed.constData() + 4, 4);
  QVERIFY2(count >= 2, "both extrusions must be visible in the packed payload");
  struct Row { float r, g, b; int layer; };
  QVector<Row> rows;
  rows.reserve(count);
  const int stride = 96;
  for (int i = 0; i < count; ++i)
  {
    const char *base = packed.constData() + 8 + i * stride;
    Row row;
    std::memcpy(&row.r, base + 24, 4);
    std::memcpy(&row.g, base + 28, 4);
    std::memcpy(&row.b, base + 32, 4);
    std::memcpy(&row.layer, base + 84, 4); // layer int sits after extruder_id
    rows.append(row);
  }
  // Layer 0 (below the change) keeps the configured extruder color
  // (#FF0000); layer 1 (the ColorChange layer) picks up the NEW band color
  // #FF00FF (upstream m600_color_id -> color_print_colors).
  bool sawExtruderColor = false;
  bool sawBandColor = false;
  for (const Row &row : rows)
  {
    if (row.layer == 0
        && qAbs(row.r - 1.0f) < 0.02f && row.g < 0.02f && row.b < 0.02f)
      sawExtruderColor = true;
    if (row.layer == 1
        && qAbs(row.r - 1.0f) < 0.02f && qAbs(row.g - 0.0f) < 0.02f
        && qAbs(row.b - 1.0f) < 0.02f)
      sawBandColor = true;
  }
  QVERIFY2(sawExtruderColor,
           "segments below the ColorChange Z must render the extruder color");
  QVERIFY2(sawBandColor,
           "segments on the ColorChange layer must render the picked band color");

  // A package without color changes falls back to the plain extruder
  // palette (upstream ObjectHelper fallback min(extruders-1, extruder_id)).
  const auto plain = writeTempGcode(QStringLiteral(
      "T0\nG28\n;LAYER:0\n;TYPE:Outer wall\nG1 X10 Y10 Z0.2 F3000\n"
      "G1 X20 Y10 E1 F1800\n"));
  ProjectService project2;
  SliceService slice2(&project2);
  project2.setActiveFilamentColours({QStringLiteral("#FF0000")});
  PreviewViewModel preview2(&project2, &slice2);
  QVERIFY2(preview2.loadGCodeForPreview(plain.path), "plain gcode should parse");
  preview2.setViewModeIndex(PreviewViewModel::VT_Filament);
  const QByteArray packed2 = preview2.gcodePreviewData();
  int count2 = 0;
  std::memcpy(&count2, packed2.constData() + 4, 4);
  QVERIFY2(count2 >= 1, "the extrusion must be visible");
  bool sawConfiguredColor = false;
  for (int i = 0; i < count2; ++i)
  {
    const char *base = packed2.constData() + 8 + i * stride;
    float r = 0.f, g = 0.f, b = 0.f;
    std::memcpy(&r, base + 24, 4);
    std::memcpy(&g, base + 28, 4);
    std::memcpy(&b, base + 32, 4);
    if (qAbs(r - 1.0f) < 0.02f && g < 0.02f && b < 0.02f)
      sawConfiguredColor = true; // #FF0000 configured extruder color
  }
  QVERIFY2(sawConfiguredColor,
           "without color changes the band recolor must fall back to the "
           "configured extruder color");
  QCOMPARE(preview2.colorChangeCount(), 0);
}

// Batch 3B (P1): external G-code without a ;HEIGHT: comment derives real
// positive layer heights from the Z step (never the absolute Z), and
// actual_flow is a volumetric rate in mm³/s (cross-section x speed x the
// M221 factor), not the bare flow factor.
void PreviewParserTests::test_batch3b_external_actual_flow_and_derived_layer_height()
{
  // No ;HEIGHT:, no ;WIDTH: -- both must derive cleanly. M221 S50 halves
  // the flow; F1800 = 30 mm/s.
  const auto tmp = writeTempGcode(QStringLiteral(
      "T0\nG28\n;LAYER:0\n;TYPE:Outer wall\nG1 X10 Y10 Z0.2 F3000\n"
      "G1 X20 Y10 E0.1 F1800\n"
      "M221 S50\n"
      ";LAYER:1\n;TYPE:Outer wall\nG1 X30 Y10 Z0.6 F3000\n"
      "G1 X40 Y10 E0.2 F1800\n"));
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  QVERIFY2(preview.loadGCodeForPreview(tmp.path), "no-height gcode should parse");

  preview.setViewModeIndex(PreviewViewModel::VT_Height);
  const QVariantList stops = preview.legendGradientStops();
  QVERIFY2(!stops.isEmpty(), "the Height gradient must render");
  const double minH = stops.first().toMap().value(QStringLiteral("value")).toDouble();
  const double maxH = stops.last().toMap().value(QStringLiteral("value")).toDouble();
  // Layer heights derive from the Z steps (0.2 first layer, 0.4 derived);
  // they must be REAL heights -- an absolute-Z bug would surface ~0.6.
  QVERIFY2(minH > 0.0 && minH < 1.0,
           qPrintable(QStringLiteral("derived layer heights must be mm-scale, got min=%1").arg(minH)));
  QVERIFY2(maxH < 1.0,
           qPrintable(QStringLiteral("no segment height may equal the absolute Z, got max=%1").arg(maxH)));

  preview.setViewModeIndex(PreviewViewModel::VT_ActualFlow);
  const QVariantList flowStops = preview.legendGradientStops();
  QVERIFY2(!flowStops.isEmpty(), "the Actual Flow gradient must render");
  const double flowMin = flowStops.first().toMap().value(QStringLiteral("value")).toDouble();
  const double flowMax = flowStops.last().toMap().value(QStringLiteral("value")).toDouble();
  // Volumetric flow: E0.1mm over 10mm at 30mm/s -> area = E/dist = 0.01 mm²
  // -> flow = 0.01 * 30 = 0.3 mm³/s; M221 S50 halves the second move.
  QVERIFY2(flowMax > 0.05 && flowMax < 5.0,
           qPrintable(QStringLiteral("actual flow must be mm³/s scale, got max=%1 (a bare "
                                    "M221 factor would read 0.5/1.0-unit values)").arg(flowMax)));
  QVERIFY2(flowMin < flowMax, "the M221 factor must differentiate the two flows");
  QVERIFY2(preview.legendGradientTitle().contains(QStringLiteral("mm³/s")),
           "the Actual Flow title must carry the volumetric unit");
}

// Batch 3B (P1): multi-filament statistics use each slot's own density and
// diameter (upstream get_used_filament_from_volume per extruder), and an
// explicit 0.0 filament_cost stays 0.0 -- never overridden with the
// DEFAULT_FILAMENT_COST 29.99 fallback (GCodeProcessor.cpp:3345).
void PreviewParserTests::test_batch3b_per_extruder_density_and_explicit_zero_price()
{
  const auto tmp = writeTempGcode(QStringLiteral(
      "; filament_diameter = 1.75,1.75\n"
      "; filament_density = 1.24,1.04\n"
      "T0\nG28\n;LAYER:0\n;TYPE:Outer wall\nG1 X10 Y10 Z0.2 F3000\n"
      "G1 X20 Y10 E1.0 F1800\n"
      "T1\nG1 X30 Y10 E2.0 F1800\n"));
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  QVERIFY2(preview.loadGCodeForPreview(tmp.path), "two-filament gcode should parse");
  QCOMPARE(preview.extruderCount(), 2);
  // Identical 1.0mm filament lengths, distinct densities -> distinct grams.
  const double w0 = preview.extruderUsedWeight(0);
  const double w1 = preview.extruderUsedWeight(1);
  QVERIFY2(w0 > 0.0 && w1 > 0.0, "both slots must carry weight");
  QVERIFY2(qAbs(w0 - w1) > 1e-6,
           qPrintable(QStringLiteral("slot weights must differ (1.24 vs 1.04 g/cm³), got %1 vs %2")
                          .arg(w0).arg(w1)));
  // grams = length_mm * area(diameter) * density_g_cm3 * 0.001; the E
  // deltas are 1.0 mm of filament per slot.
  const double area175 = 3.14159265358979 * (1.75 * 0.5) * (1.75 * 0.5);
  QVERIFY2(qAbs(w0 - 1.0 * area175 * 1.24 * 0.001) < 1e-6,
           qPrintable(QStringLiteral("slot 0 must use its own density, got %1").arg(w0)));
  QVERIFY2(qAbs(w1 - 1.0 * area175 * 1.04 * 0.001) < 1e-6,
           qPrintable(QStringLiteral("slot 1 must use its own density, got %1").arg(w1)));
  // The total weight sums the per-slot conversions (not a slot-0 blanket).
  QVERIFY2(qAbs(preview.filamentUsedGrams() - (w0 + w1)) < 1e-6,
           "total grams must sum the per-slot conversions");

  // Explicit 0.0 price: cost stays $0.00 and the price reads 0.0.
  const auto freeFilament = writeTempGcode(QStringLiteral(
      "; filament_cost = 0.0\n"
      "T0\nG28\n;LAYER:0\n;TYPE:Outer wall\nG1 X10 Y10 Z0.2 F3000\n"
      "G1 X20 Y10 E1.0 F1800\n"));
  ProjectService project3;
  SliceService slice3(&project3);
  PreviewViewModel preview3(&project3, &slice3);
  QVERIFY2(preview3.loadGCodeForPreview(freeFilament.path), "free-filament gcode should parse");
  QCOMPARE(preview3.filamentPricePerKg(), 0.0);
  QCOMPARE(preview3.estimatedCost(), QStringLiteral("$0.00"));

  // Mixed list: slot 0 priced, slot 1 explicitly free -> only slot 0 costs.
  const auto mixed = writeTempGcode(QStringLiteral(
      "; filament_cost = 20.0,0.0\n"
      "; filament_density = 1.24,1.04\n"
      "T0\nG28\n;LAYER:0\n;TYPE:Outer wall\nG1 X10 Y10 Z0.2 F3000\n"
      "G1 X20 Y10 E1.0 F1800\n"
      "T1\nG1 X30 Y10 E2.0 F1800\n"));
  ProjectService project4;
  SliceService slice4(&project4);
  PreviewViewModel preview4(&project4, &slice4);
  QVERIFY2(preview4.loadGCodeForPreview(mixed.path), "mixed-price gcode should parse");
  const double w0m = preview4.extruderUsedWeight(0);
  const double w1m = preview4.extruderUsedWeight(1);
  const QString expected = QStringLiteral("$%1").arg(w0m * 20.0 * 0.001, 0, 'f', 2);
  QCOMPARE(preview4.estimatedCost(), expected);
  QVERIFY2(w1m > 0.0, "the explicitly free slot still reports its weight");
}

// Batch 3B (P1): toggling silent mode switches the whole time dataset when
// the package carries one (upstream set_time_mode): per-move cumulative
// time, per-layer times, the per-role breakdown and the tool table all
// flip together, and flipping back restores the normal values.
void PreviewParserTests::test_batch3b_stealth_mode_switches_time_datasets()
{
#ifndef HAS_LIBSLIC3R
  QSKIP("Requires HAS_LIBSLIC3R");
#else
  using MoveVertex = Slic3r::GCodeProcessorResult::MoveVertex;
  Slic3r::GCodeProcessorResult result;
  result.moves.reserve(3);

  MoveVertex m0;
  m0.type = Slic3r::EMoveType::Travel;
  m0.position = Slic3r::Vec3f(0.0f, 0.0f, 0.2f);
  m0.print_z = 0.2f;
  m0.layer_id = 0;
  m0.feedrate = 50.0f; // mm/s
  m0.time[0] = 0.4f;
  m0.time[1] = 0.8f;
  result.moves.push_back(m0);

  MoveVertex m1;
  m1.type = Slic3r::EMoveType::Extrude;
  m1.extrusion_role = Slic3r::erExternalPerimeter;
  m1.position = Slic3r::Vec3f(20.0f, 0.0f, 0.2f);
  m1.print_z = 0.2f;
  m1.delta_extruder = 1.0f;
  m1.width = 0.45f;
  m1.height = 0.2f;
  m1.feedrate = 30.0f;
  m1.time[0] = 0.5f;
  m1.time[1] = 1.0f;
  result.moves.push_back(m1);

  MoveVertex m2 = m1;
  m2.position = Slic3r::Vec3f(20.0f, 20.0f, 0.4f);
  m2.print_z = 0.4f;
  m2.layer_id = 1;
  result.moves.push_back(m2);

  result.print_statistics.modes[0].time = 1.9; // 0.4 + 0.5 + 1.0
  result.print_statistics.modes[1].time = 3.8; // silent, x2
  result.filament_diameters = {1.75f};
  result.filament_densities = {1.24f};

  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  QVERIFY(preview.loadFromProcessorResult(result, {}));

  // Normal mode baseline: layer 0 accumulates 0.4 + 0.5 = 0.9s.
  preview.setCurrentMove(1);
  QVERIFY2(qAbs(preview.layerTimeAt(0) - 0.9f) < 1e-3,
           qPrintable(QStringLiteral("normal layer 0 time must be 0.9s, got %1")
                          .arg(preview.layerTimeAt(0))));
  const QString normalRole = preview.roleTimeValue(0);
  QVERIFY2(!normalRole.isEmpty(), "the normal role breakdown must be populated");

  // Silent mode: the per-layer dataset switches (layer 0 = 0.8 + 1.0 = 1.8s,
  // layer 1 = 1.0s), the tool/cursor time table follows, and the total flips
  // to the parsed silent seconds.
  preview.setStealthMode(true);
  QVERIFY2(qAbs(preview.layerTimeAt(0) - 1.8f) < 1e-3,
           qPrintable(QStringLiteral("silent layer 0 time must be 1.8s, got %1")
                          .arg(preview.layerTimeAt(0))));
  QVERIFY2(qAbs(preview.layerTimeAt(1) - 1.0f) < 1e-3,
           qPrintable(QStringLiteral("silent layer 1 time must be 1.0s, got %1")
                          .arg(preview.layerTimeAt(1))));
  QVERIFY2(!preview.stealthTimeEstimated(),
           "a real silent dataset never flags the x1.4 estimate");
  QVERIFY2(qAbs(preview.maxLayerTime() - 1.8f) < 1e-3, "silent max layer time follows");
  preview.setCurrentMove(2);
  QVERIFY2(qAbs(preview.toolMoveTimeSecs() - 1.0) < 1e-3,
           qPrintable(QStringLiteral("the silent per-move duration must feed the tool table, got %1")
                          .arg(preview.toolMoveTimeSecs())));
  QVERIFY(preview.roleTimeCount() > 0);

  // Back to normal: everything restores.
  preview.setStealthMode(false);
  QVERIFY2(qAbs(preview.layerTimeAt(0) - 0.9f) < 1e-3,
           "switching back must restore the normal dataset");

  // A same-tool load has no drawn tick. A seam has a marker but no
  // motion. Both advance the clock without extending the next extrusion.
  MoveVertex load = m0;
  load.type = Slic3r::EMoveType::Tool_change;
  load.time[0] = 119.f;
  load.time[1] = 120.f;
  MoveVertex seam = m1;
  seam.type = Slic3r::EMoveType::Seam;
  seam.time[0] = 3.f;
  seam.time[1] = 4.f;
  result.moves = {m0, load, m1, seam, m2};
  result.print_statistics.modes[0].time = 123.4;
  result.print_statistics.modes[1].time = 126.8;
  QVERIFY(preview.loadFromProcessorResult(result, {}));
  QCOMPARE(preview.moveCount(), 4);
  QCOMPARE(preview.totalTime(), QStringLiteral("2m03s"));
  QCOMPARE(preview.currentTime(), preview.totalTime());
  QCOMPARE(preview.timeAtMove(1), QStringLiteral("1m59s"));
  QCOMPARE(preview.timeAtMove(2), QStringLiteral("2m02s"));
  preview.setCurrentMove(1);
  QVERIFY(qAbs(preview.toolMoveTimeSecs() - 0.5) < 1e-4);
  preview.setStealthMode(true);
  QCOMPARE(preview.currentTime(), QStringLiteral("2m01s"));
  QCOMPARE(preview.timeAtMove(2), QStringLiteral("2m05s"));
  QVERIFY(qAbs(preview.toolMoveTimeSecs() - 1.) < 1e-4);
  preview.setLayerRange(0, 0);
  QVERIFY(preview.moveWindowEnd() < preview.moveCount());
  QVERIFY(preview.timeAtMove(preview.moveWindowEnd()) != preview.totalTime());
#endif
}

// Batch 3B: a ColorChange tick added on the layer rail can be edited in
// place (extruder + color) and deleted again -- no undeletable residue.
// The editor-mode hand-off (loadFromProcessorResult) is used because tick
// CRUD is editor-only (external read-only G-code disables the rail menu,
// like upstream only_gcode).
void PreviewParserTests::test_batch3b_color_change_tick_round_trip()
{
#ifndef HAS_LIBSLIC3R
  QSKIP("Requires HAS_LIBSLIC3R");
#else
  using MoveVertex = Slic3r::GCodeProcessorResult::MoveVertex;
  Slic3r::GCodeProcessorResult result;

  MoveVertex travel;
  travel.type = Slic3r::EMoveType::Travel;
  travel.position = Slic3r::Vec3f(0.0f, 0.0f, 0.2f);
  travel.print_z = 0.2f;
  travel.layer_id = 0;
  result.moves.push_back(travel);

  MoveVertex extrude = travel;
  extrude.type = Slic3r::EMoveType::Extrude;
  extrude.extrusion_role = Slic3r::erExternalPerimeter;
  extrude.position = Slic3r::Vec3f(20.0f, 0.0f, 0.2f);
  extrude.delta_extruder = 1.0f;
  extrude.width = 0.45f;
  extrude.height = 0.2f;
  result.moves.push_back(extrude);

  MoveVertex top = extrude;
  top.position = Slic3r::Vec3f(20.0f, 20.0f, 0.4f);
  top.print_z = 0.4f;
  top.layer_id = 1;
  result.moves.push_back(top);

  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  QVERIFY(preview.loadFromProcessorResult(result, {}));
  QVERIFY(!preview.externalGcodeReadOnly());
  QCOMPARE(preview.tickMarkCount(), 0);

  // Add -> edit -> delete round trip through the rail VM API.
  preview.addColorChangeAtLayer(1, 0, QStringLiteral("#FF00FF"));
  QCOMPARE(preview.tickMarkCount(), 1);
  QVariantMap tick = preview.tickAtLayer(1);
  QCOMPARE(tick.value(QStringLiteral("type")).toInt(), int(OWzx::TickType::ColorChange));
  QCOMPARE(tick.value(QStringLiteral("color")).toString(), QStringLiteral("#FF00FF"));
  QCOMPARE(tick.value(QStringLiteral("extruder")).toInt(), 0);
  QCOMPARE(preview.colorChangeCount(), 1);

  // Edit in place (upstream edit menu re-picks extruder/color).
  preview.editColorChangeAtLayer(1, 1, QStringLiteral("#00FFAA"));
  tick = preview.tickAtLayer(1);
  QCOMPARE(tick.value(QStringLiteral("color")).toString(), QStringLiteral("#00FFAA"));
  QCOMPARE(tick.value(QStringLiteral("extruder")).toInt(), 1);
  QCOMPARE(preview.tickMarkCount(), 1);
  QCOMPARE(preview.colorChangeCount(), 1);

  // Delete: the layer slot is empty again and nothing resurrects.
  preview.removeTickAtLayer(1);
  QCOMPARE(preview.tickMarkCount(), 0);
  QCOMPARE(preview.colorChangeCount(), 0);
  QVERIFY(preview.tickAtLayer(1).isEmpty());
#endif
}

QTEST_MAIN(PreviewParserTests)

// ===========================================================================
// Batch 4A: layer-rail color bands + persistent handle badge
// ===========================================================================

// Adding a ColorChange tick at layer K splits the vertical rail's band model
// into two color segments with distinct colors and accurate [startLayer,
// endLayer] spans (upstream IMSlider::draw_colored_band semantics: the tick's
// color applies FROM its layer upward, the base span keeps the active
// filament color). The ticks here arrive the way a real external G-code
// delivers them: parsed `;COLOR_CHANGE` markers.
void PreviewParserTests::test_batch4a_layer_rail_color_bands_split_on_color_change()
{
  // 4 layers; the ColorChange marker lands a tick at layer 2.
  const auto tmp = writeTempGcode(QStringLiteral(
      "T0\nG28\n;LAYER_COUNT:4\n"
      ";LAYER:0\n;TYPE:Outer wall\nG1 X10 Y10 Z0.2 F3000\n"
      "G1 X20 Y10 E1 F1800\n"
      ";LAYER:1\nG1 X30 Y10 Z0.4 F3000\n"
      "G1 X40 Y10 E1.5 F1800\n"
      ";LAYER:2\n;COLOR_CHANGE,1,#FF00FF\nG1 X50 Y10 Z0.6 F3000\n"
      "G1 X60 Y10 E2 F1800\n"
      ";LAYER:3\nG1 X70 Y10 Z0.8 F3000\n"
      "G1 X80 Y10 E2.5 F1800\n"));
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  QVERIFY2(preview.loadGCodeForPreview(tmp.path), "banded gcode should parse");
  QCOMPARE(preview.layerCount(), 4);
  QCOMPARE(preview.colorChangeCount(), 1);
  const QVariantList ticks = preview.tickMarks();
  QCOMPARE(ticks.size(), 1);
  QCOMPARE(ticks.first().toMap().value(QStringLiteral("tick")).toInt(), 2);
  QCOMPARE(ticks.first().toMap().value(QStringLiteral("color")).toString(),
           QStringLiteral("#FF00FF"));

  // The band model: [0..1] keeps the base filament color, [2..3] carries the
  // tick's color (the change applies FROM its layer upward).
  const QVariantList bands = preview.layerRailBands();
  QCOMPARE(bands.size(), 2);
  const QVariantMap base = bands.at(0).toMap();
  const QVariantMap changed = bands.at(1).toMap();
  QCOMPARE(base.value(QStringLiteral("startLayer")).toInt(), 0);
  QCOMPARE(base.value(QStringLiteral("endLayer")).toInt(), 1);
  const QString baseColor = base.value(QStringLiteral("color")).toString();
  QVERIFY2(!baseColor.isEmpty() && baseColor != QStringLiteral("#FF00FF"),
           qPrintable(QStringLiteral("the base band must keep the filament color, got %1")
                          .arg(baseColor)));
  QCOMPARE(changed.value(QStringLiteral("startLayer")).toInt(), 2);
  QCOMPARE(changed.value(QStringLiteral("endLayer")).toInt(), 3);
  QCOMPARE(changed.value(QStringLiteral("color")).toString(), QStringLiteral("#FF00FF"));

  // A plate without color ticks stays one unbroken base band.
  const auto plain = writeTempGcode(QStringLiteral(
      "T0\nG28\n;LAYER_COUNT:3\n"
      ";LAYER:0\n;TYPE:Outer wall\nG1 X10 Y10 Z0.2 F3000\n"
      "G1 X20 Y10 E1 F1800\n"
      ";LAYER:1\nG1 X30 Y10 Z0.4 F3000\n"
      "G1 X40 Y10 E1.5 F1800\n"
      ";LAYER:2\nG1 X50 Y10 Z0.6 F3000\n"
      "G1 X60 Y10 E2 F1800\n"));
  PreviewViewModel plainPreview(&project, &slice);
  QVERIFY2(plainPreview.loadGCodeForPreview(plain.path), "plain gcode should parse");
  QCOMPARE(plainPreview.layerCount(), 3);
  const QVariantList plainBands = plainPreview.layerRailBands();
  QCOMPARE(plainBands.size(), 1);
  QCOMPARE(plainBands.first().toMap().value(QStringLiteral("startLayer")).toInt(), 0);
  QCOMPARE(plainBands.first().toMap().value(QStringLiteral("endLayer")).toInt(), 2);
}

// The persistent floating badge formats "L<layer> · <Z> mm" (metric) and
// "L<layer> · <Z> in" (imperial, SettingsViewModel units == 1), matching
// upstream IMSlider::get_label ltHeightWithLayer — live for any handle layer
// without requiring hover.
void PreviewParserTests::test_batch4a_layer_rail_badge_text_mm_and_inch()
{
  const auto tmp = writeTempGcode(QStringLiteral(
      "T0\nG28\n;LAYER_COUNT:3\n"
      ";LAYER:0\n;TYPE:Outer wall\nG1 X10 Y10 Z0.2 F3000\n"
      "G1 X20 Y10 E1 F1800\n"
      ";LAYER:1\nG1 X30 Y10 Z0.4 F3000\n"
      "G1 X40 Y10 E1.5 F1800\n"
      ";LAYER:2\nG1 X50 Y10 Z0.6 F3000\n"
      "G1 X60 Y10 E2 F1800\n"));
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  QVERIFY2(preview.loadGCodeForPreview(tmp.path), "badge gcode should parse");
  QCOMPARE(preview.layerCount(), 3);

  const double zMm = double(preview.layerZAt(1));
  QCOMPARE(preview.layerRailBadgeText(1, 0),
           QStringLiteral("L%1 · %2 mm").arg(2).arg(zMm, 0, 'f', 2));
  QCOMPARE(preview.layerRailBadgeText(1, 1),
           QStringLiteral("L%1 · %2 in").arg(2).arg(zMm / 25.4, 0, 'f', 2));
  // Out-of-range layers render no badge text (the rail hides the callout).
  QVERIFY(preview.layerRailBadgeText(-1, 0).isEmpty());
  QVERIFY(preview.layerRailBadgeText(3, 0).isEmpty());
}

void PreviewParserTests::rc07GcodeAndPreviewEdgeCases()
{
  const auto tmp = writeTempGcode(QStringLiteral(
      "T0\n"
      "G90\n"
      "M82\n"
      "; estimated printing time (normal mode) = 2m 0s\n"
      "; model printing time: 1m 0s; total estimated time: 1m 30s\n"
      ";LAYER_COUNT:2\n"
      ";LAYER:0\n;TYPE:Outer wall\n"
      "G1 X10 Y10 Z0.2 F1.2e3\n"
      "G92\n"
      "G92 E0\n"
      "G1 X20 Y10 E1.5 F1.8e3\n"
      ";LAYER:1\n"
      "G1 X20 Y10 Z0.4 F1.2e3\n"
      "G1 X30 Y10 E1.50001\n"
      "G1 X30 Y10 E1.50002\n"));
  const auto pkg = OWzx::PreviewGeometryBuilder::buildFromGCodeFile(tmp.path, {});
  QVERIFY(pkg);
  // normalTimeSecs must remain 120s (not overwritten by model comment).
  QCOMPARE(pkg->normalTimeSecs, 120.f);
  QCOMPARE(pkg->stealthTimeSecs, 90.f);
  // Scientific-notation feedrate F1.8e3 = 1800 mm/min = 30 mm/s.
  bool sawF30 = false;
  for (const auto &seg : pkg->segments)
    if (!seg.isTravel && std::abs(seg.feedrate - 30.f) < 0.01f)
      sawF30 = true;
  QVERIFY2(sawF30, "Expected F1.8e3 to parse as 30 mm/s");

  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  QVERIFY2(preview.loadGCodeForPreview(tmp.path), "edge-case gcode should parse");
  // Verify Summary legend updates when stealthMode toggles.
  preview.setViewModeIndex(PreviewViewModel::VT_Summary);
  preview.setStealthMode(false);
  const QString normalLegend = preview.legendItems().last().toMap().value(QStringLiteral("label")).toString();
  preview.setStealthMode(true);
  const QString stealthLegend = preview.legendItems().last().toMap().value(QStringLiteral("label")).toString();
  QVERIFY2(normalLegend != stealthLegend, qPrintable(normalLegend + " vs " + stealthLegend));
  // Verify out-of-range moveTick is rejected.
  preview.addCustomGcodeAtLayer(0, QStringLiteral("M600"));
  QVERIFY(!preview.moveTick(0, -1));
  QVERIFY(!preview.moveTick(0, preview.layerCount()));

  // Verify G92 bare + G92 E0 shifts originE and E1e-5 parses cleanly.
  const auto sci = writeTempGcode(QStringLiteral(
      "T0\nG90\nM82\n;LAYER:0\n;TYPE:Outer wall\n"
      "G1 X0 Y0 Z0.2 F1200\n"
      "G1 X5 Y0 E10\n"
      "G92\n"
      "G92 E0\n"
      "G1 X15 Y0 E1.5\n"
      "G1 X25 Y0 E1.50001\n"
      "M83\n"
      "G1 X35 Y0 E1e-5\n"));
  const auto sciPkg = OWzx::PreviewGeometryBuilder::buildFromGCodeFile(sci.path, {});
  QVERIFY(sciPkg);
  double totalE = 0.0;
  for (double len : sciPkg->extruderUsedLength)
    totalE += len;
  // Expected: 10 + 1.5 + 1e-5 + 1e-5 = ~11.50002 mm (not 21.5 or 12.5!).
  QVERIFY2(std::abs(totalE - 11.50002) < 0.01,
           qPrintable(QStringLiteral("Expected ~11.5 mm E, got %1").arg(totalE)));
}

void PreviewParserTests::freshSliceAndReopenedGcodeMatchRoleTimeBreakdown()
{
#ifndef HAS_LIBSLIC3R
  QSKIP("Requires HAS_LIBSLIC3R");
#else
  ScopedAppIdentity identity(QStringLiteral("FreshVsReopenRoleTimeParity"));

  ProjectService project;
  SliceService slice(&project);
  OWzx::SceneRenderStore freshStore;
  PreviewViewModel freshPreview(&project, &slice);
  freshPreview.setSceneRenderStore(&freshStore);

  QVERIFY(project.addPrimitiveToPlate(0) >= 0);
  slice.setBedShape({QPointF(0, 0), QPointF(220, 0), QPointF(220, 220), QPointF(0, 220)});

  // Mirror the Creality K1C Klipper profile that exposed the RC07 divergence:
  // T0 carries a 119s machine_load_filament_time and per-feature SET_VELOCITY_LIMIT
  // commands switch acceleration across walls, infill, top surface, and travel.
  QHash<QString, QVariant> cfg;
  cfg.insert(QStringLiteral("printable_height"), 250.0);
  cfg.insert(QStringLiteral("nozzle_diameter"), QVariantList{0.4});
  cfg.insert(QStringLiteral("gcode_flavor"), QStringLiteral("klipper"));
  cfg.insert(QStringLiteral("emit_machine_limits_to_gcode"), true);
  cfg.insert(QStringLiteral("use_relative_e_distances"), true);
  cfg.insert(QStringLiteral("machine_load_filament_time"), 119.0);
  cfg.insert(QStringLiteral("machine_start_gcode"),
             QStringLiteral("T0\nM204 S2000\nG1 Z3 F600\nM83\nG92 E0\nG1 Z1 F600"));
  cfg.insert(QStringLiteral("machine_max_acceleration_x"), QVariantList{20000.0, 20000.0});
  cfg.insert(QStringLiteral("machine_max_acceleration_y"), QVariantList{20000.0, 20000.0});
  cfg.insert(QStringLiteral("machine_max_acceleration_extruding"), QVariantList{20000.0, 20000.0});
  cfg.insert(QStringLiteral("machine_max_acceleration_travel"), QVariantList{20000.0, 20000.0});
  cfg.insert(QStringLiteral("default_acceleration"), QVariantList{10000.0});
  cfg.insert(QStringLiteral("travel_acceleration"), QVariantList{10000.0});
  cfg.insert(QStringLiteral("inner_wall_acceleration"), QVariantList{3000.0});
  cfg.insert(QStringLiteral("outer_wall_acceleration"), QVariantList{3000.0});
  cfg.insert(QStringLiteral("top_surface_acceleration"), QVariantList{2000.0});
  cfg.insert(QStringLiteral("initial_layer_acceleration"), QVariantList{1000.0});
  slice.setMergedPresetConfig(cfg);
  project.arrangeObjects(5.0f, false, false, QStringLiteral("0,0,220,0,220,220,0,220"));

  QSignalSpy finishedSpy(&slice, &SliceService::sliceFinished);
  QSignalSpy failedSpy(&slice, &SliceService::sliceFailed);
  slice.startSlice(QStringLiteral("klipper_cube_role_parity"));
  QElapsedTimer guard;
  guard.start();
  while (finishedSpy.isEmpty() && failedSpy.isEmpty() && guard.elapsed() < 180000)
    QCoreApplication::processEvents(QEventLoop::AllEvents, 200);
  QVERIFY2(failedSpy.isEmpty(), "Klipper fixture failed to slice");
  QVERIFY2(!finishedSpy.isEmpty(), "Timed out slicing the Klipper fixture");

  const QString gcodePath = slice.outputPath();
  QVERIFY2(QFileInfo::exists(gcodePath), "sliced gcode file should exist");
  QVERIFY(freshPreview.previewReady());
  const auto freshSnap = freshStore.previewSnapshot();
  QVERIFY(freshSnap && freshSnap->package);
  const auto freshPkg = freshSnap->package;

  // Confirm the fixture actually exercised the failure mechanism: Klipper
  // SET_VELOCITY_LIMIT emitted in G-code, 119s filament load kept out of roles.
  QFile gcodeFile(gcodePath);
  QVERIFY(gcodeFile.open(QIODevice::ReadOnly));
  const QByteArray gcodeBytes = gcodeFile.readAll();
  gcodeFile.close();
  QVERIFY2(gcodeBytes.contains("SET_VELOCITY_LIMIT"),
           "Klipper slice fixture must emit SET_VELOCITY_LIMIT commands");
  QVERIFY2(gcodeBytes.contains("; CONFIG_BLOCK_START") && gcodeBytes.contains("; CONFIG_BLOCK_END"),
           "OrcaSlicer export must carry embedded CONFIG_BLOCK metadata");
  // Hold the exact lock used by the slicer. A cold replay must wait without
  // changing the printer dialect, and must still respond to cancellation.
  {
    using namespace std::chrono_literals;
    auto cancelled = std::make_shared<std::atomic_bool>(false);
    std::unique_lock slicing(OWzx::slic3rEngineMutex());
    auto replay = std::async(std::launch::async, [gcodePath, cancelled] {
      return OWzx::PreviewGeometryBuilder::buildFromGCodeFile(gcodePath, {}, {}, cancelled);
    });
    const bool waited = replay.wait_for(200ms) == std::future_status::timeout;
    cancelled->store(true);
    const bool cancelledWhileBusy = replay.wait_for(2s) == std::future_status::ready;
    slicing.unlock();
    QVERIFY(waited);
    QVERIFY(cancelledWhileBusy);
    QVERIFY(!replay.get());
  }
  QVERIFY2(freshPkg->normalTimeSecs > 120.f,
           qPrintable(QStringLiteral("Expected >120s total time with 119s load, got %1")
                          .arg(freshPkg->normalTimeSecs)));

  double freshRoleSum = 0.0;
  for (auto it = freshPkg->roleTimeByIndex.cbegin(); it != freshPkg->roleTimeByIndex.cend(); ++it)
    freshRoleSum += it.value();
  QVERIFY2(freshRoleSum > 0.0 && freshRoleSum < double(freshPkg->normalTimeSecs) - 100.0,
           qPrintable(QStringLiteral("119s filament load must not be smeared into extrusion roles: "
                                     "roleSum=%1 total=%2")
                          .arg(freshRoleSum).arg(freshPkg->normalTimeSecs)));
  QVERIFY2(freshPkg->roleTimeByIndex.value(1) > 0.0 && freshPkg->roleTimeByIndex.value(2) > 0.0,
           "Cube slice must include Inner wall and Outer wall role times");

  // Cold reopen in an isolated PreviewViewModel (exact external .gcode entry).
  ProjectService reopenProject;
  SliceService reopenSlice(&reopenProject);
  PreviewViewModel reopenPreview(&reopenProject, &reopenSlice);
  const auto reopenPkg = reopenPreview.prepareExternalGcode(gcodePath);
  QVERIFY(reopenPkg);
  QVERIFY(reopenPreview.applyPreparedExternalGcode(reopenPkg, gcodePath));

  // Total time, prepare time, layer/move counts, and every extrusion role time
  // must match the fresh slice from the same GCodeProcessor kinematic truth.
  QCOMPARE(reopenPkg->layerCount, freshPkg->layerCount);
  QCOMPARE(reopenPkg->moveCount, freshPkg->moveCount);
  QVERIFY2(qAbs(reopenPkg->normalTimeSecs - freshPkg->normalTimeSecs) < 0.5f,
           qPrintable(QStringLiteral("Total time mismatch: fresh=%1 reopen=%2")
                          .arg(freshPkg->normalTimeSecs).arg(reopenPkg->normalTimeSecs)));
  QCOMPARE(reopenPkg->prepareTimeCaptured, freshPkg->prepareTimeCaptured);
  QVERIFY2(qAbs(reopenPkg->prepareTimeSeconds - freshPkg->prepareTimeSeconds) < 0.5f,
           qPrintable(QStringLiteral("Prepare time mismatch: fresh=%1 reopen=%2")
                          .arg(freshPkg->prepareTimeSeconds).arg(reopenPkg->prepareTimeSeconds)));
  QCOMPARE(reopenPreview.prepareTime(), freshPreview.prepareTime());

  QCOMPARE(reopenPkg->roleTimeByIndex.size(), freshPkg->roleTimeByIndex.size());
  for (auto it = freshPkg->roleTimeByIndex.cbegin(); it != freshPkg->roleTimeByIndex.cend(); ++it)
  {
    const double reopenSecs = reopenPkg->roleTimeByIndex.value(it.key(), -1.0);
    QVERIFY2(reopenSecs >= 0.0 && qAbs(reopenSecs - it.value()) < 0.1,
             qPrintable(QStringLiteral("Role %1 time mismatch: fresh=%2 reopen=%3")
                            .arg(it.key()).arg(it.value()).arg(reopenSecs)));
  }

  const QVariantList freshRoles = freshPreview.roleVisibilities();
  const QVariantList reopenRoles = reopenPreview.roleVisibilities();
  QCOMPARE(reopenRoles.size(), freshRoles.size());
  for (int i = 0; i < freshRoles.size(); ++i)
  {
    const QVariantMap a = freshRoles.at(i).toMap();
    const QVariantMap b = reopenRoles.at(i).toMap();
    QCOMPARE(b.value(QStringLiteral("roleIndex")), a.value(QStringLiteral("roleIndex")));
    QCOMPARE(b.value(QStringLiteral("time")), a.value(QStringLiteral("time")));
    QCOMPARE(b.value(QStringLiteral("percent")), a.value(QStringLiteral("percent")));
    QCOMPARE(b.value(QStringLiteral("usageLength")), a.value(QStringLiteral("usageLength")));
    QCOMPARE(b.value(QStringLiteral("usageWeight")), a.value(QStringLiteral("usageWeight")));
  }
  QCOMPARE(reopenPreview.roleTimeRows(), freshPreview.roleTimeRows());
  QCOMPARE(reopenPreview.legendRoleColumns(), freshPreview.legendRoleColumns());

  QCOMPARE(reopenPkg->layerTimes.size(), freshPkg->layerTimes.size());
  for (int l = 0; l < freshPkg->layerTimes.size(); ++l)
  {
    QVERIFY2(qAbs(reopenPkg->layerTimes.at(l) - freshPkg->layerTimes.at(l)) < 0.1f,
             qPrintable(QStringLiteral("Layer %1 time mismatch: fresh=%2 reopen=%3")
                            .arg(l).arg(freshPkg->layerTimes.at(l)).arg(reopenPkg->layerTimes.at(l))));
  }

  // Negative control: strip the embedded CONFIG_BLOCK metadata while keeping
  // executable G-code and the footer total time comment. Without machine config,
  // cold reopen must fall back honestly to the external parser rather than
  // crashing or fabricating hidden machine_load_filament_time metadata.
  const qsizetype cfgStart = gcodeBytes.indexOf("; CONFIG_BLOCK_START");
  const qsizetype cfgEnd = gcodeBytes.indexOf("; CONFIG_BLOCK_END");
  QVERIFY(cfgStart > 0 && cfgEnd > cfgStart);
  qsizetype cfgEndLine = gcodeBytes.indexOf('\n', cfgEnd);
  if (cfgEndLine < 0)
    cfgEndLine = gcodeBytes.size();
  else
    ++cfgEndLine;
  QByteArray strippedBytes = gcodeBytes.left(cfgStart) + gcodeBytes.mid(cfgEndLine);
  const auto strippedFile = writeTempGcode(QString::fromUtf8(strippedBytes));
  QVERIFY(!strippedFile.path.isEmpty());

  const auto strippedPkg = reopenPreview.prepareExternalGcode(strippedFile.path);
  QVERIFY(strippedPkg);
  QCOMPARE(strippedPkg->layerCount, freshPkg->layerCount);
  QVERIFY2(qAbs(strippedPkg->normalTimeSecs - freshPkg->normalTimeSecs) <= 1.5f,
           "Stripped file still honors the footer total time comment");
  QVERIFY2(strippedPkg->prepareTimeSeconds < 100.f,
           "Without CONFIG_BLOCK, external fallback must not fabricate hidden machine_load_filament_time");
  double strippedRoleSum = 0.0;
  for (auto it = strippedPkg->roleTimeByIndex.cbegin(); it != strippedPkg->roleTimeByIndex.cend(); ++it)
    strippedRoleSum += it.value();
  QVERIFY2(strippedRoleSum > freshRoleSum + 50.0,
           qPrintable(QStringLiteral("Stripped fallback allocates unattributed footer time to motion "
                                     "(strippedRoleSum=%1 freshRoleSum=%2)")
                          .arg(strippedRoleSum).arg(freshRoleSum)));

  if (QFileInfo::exists(gcodePath))
    QFile::remove(gcodePath);
#endif
}

void PreviewParserTests::externalKlipperVelocityLimitAndStealthRoleBreakdown()
{
  // External Klipper G-code with no CONFIG_BLOCK and no footer time must still
  // parse SET_VELOCITY_LIMIT (ACCEL, SQUARE_CORNER_VELOCITY) and
  // SET_PRESSURE_ADVANCE (ADVANCE) without letting ACCEL_TO_DECEL overwrite ACCEL.
  const auto klipper = writeTempGcode(QStringLiteral(
      "M83\n"
      "M204 S2000\n"
      ";LAYER_CHANGE\n"
      ";TYPE:Inner wall\n"
      "SET_VELOCITY_LIMIT ACCEL=3000 ACCEL_TO_DECEL=1500 SQUARE_CORNER_VELOCITY=6\n"
      "SET_PRESSURE_ADVANCE ADVANCE=0.04\n"
      "G1 X0 Y0 Z0.2 F3000\n"
      "G1 X20 Y0 E1.0 F3600\n"
      ";TYPE:Outer wall\n"
      "SET_VELOCITY_LIMIT ACCEL_TO_DECEL=1200\n"
      "G1 X20 Y20 E1.0 F3600\n"
      ";TYPE:Sparse infill\n"
      "SET_VELOCITY_LIMIT ACCEL=10000 SQUARE_CORNER_VELOCITY=8\n"
      "SET_PRESSURE_ADVANCE ADVANCE=0.06\n"
      "G1 X0 Y20 E1.0 F6000\n"));
  const auto pkg = OWzx::PreviewGeometryBuilder::buildFromGCodeFile(klipper.path);
  QVERIFY(pkg);
  QCOMPARE(pkg->extrudeMoveCount, 3);

  QVector<const OWzx::PreviewSegment *> extrudes;
  for (const auto &seg : pkg->segments)
  {
    if (seg.kind == OWzx::PreviewKindExtrude)
      extrudes.append(&seg);
  }
  QCOMPARE(extrudes.size(), 3);
  QCOMPARE(extrudes[0]->acceleration, 3000.f);
  QCOMPARE(extrudes[0]->jerk, 6.f);
  QVERIFY(qAbs(extrudes[0]->pressure_advance - 0.04f) < 1e-5f);
  // ACCEL_TO_DECEL alone must not clobber ACCEL=3000.
  QCOMPARE(extrudes[1]->acceleration, 3000.f);
  QCOMPARE(extrudes[1]->jerk, 6.f);
  QCOMPARE(extrudes[2]->acceleration, 10000.f);
  QCOMPARE(extrudes[2]->jerk, 8.f);
  QVERIFY(qAbs(extrudes[2]->pressure_advance - 0.06f) < 1e-5f);

  // Verify PreviewViewModel::roleVisibilities() and legendRoleColumns() switch
  // between normal and stealth role times when a stealth dataset is present.
  const auto dualTime = writeTempGcode(QStringLiteral(
      "M83\n"
      ";LAYER_CHANGE\n"
      ";TYPE:Outer wall\n"
      "G1 X0 Y0 Z0.2 F3000\n"
      "G1 X20 Y0 E1.0 F1800\n"
      "; estimated printing time (normal mode) = 2m 0s\n"
      "; estimated printing time (silent mode) = 4m 0s\n"));
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel vm(&project, &slice);
  QVERIFY(vm.loadGCodeForPreview(dualTime.path));
  QCOMPARE(vm.roleVisibilities().size(), 1);
  const QString normalVisTime = vm.roleVisibilities().first().toMap().value(QStringLiteral("time")).toString();
  const QString normalColTime = vm.legendRoleColumns().first().toMap().value(QStringLiteral("time")).toString();
  QVERIFY(!normalVisTime.isEmpty());
  QCOMPARE(normalColTime, normalVisTime);

  vm.setStealthMode(true);
  const QString stealthVisTime = vm.roleVisibilities().first().toMap().value(QStringLiteral("time")).toString();
  const QString stealthColTime = vm.legendRoleColumns().first().toMap().value(QStringLiteral("time")).toString();
  QVERIFY2(stealthVisTime != normalVisTime,
           qPrintable(QStringLiteral("roleVisibilities must reflect stealth role time (%1 vs %2)")
                          .arg(normalVisTime, stealthVisTime)));
  QCOMPARE(stealthColTime, stealthVisTime);
}

// AUTOMOC requirement: single-file cpp-internal Q_OBJECT must include the
// generated moc output so the meta-object is linked into the test executable.
// Matches the pattern in QmlUiAuditTests.cpp / ViewModelSmokeTests.cpp /
// PartPlateTests.cpp / PrepareSceneDataTests.cpp / E2EWorkflowTests.cpp.
#include "PreviewParserTests.moc"
