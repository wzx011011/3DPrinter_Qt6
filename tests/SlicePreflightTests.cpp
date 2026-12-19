// SlicePreflightTests - behavior tests for the deterministic pre-slice
// health-check module (src/core/services/doctor/SlicePreflight.*).
//
// The module is pure C++17 with no Qt dependency; this suite only uses QtTest
// as the runner, mirroring FlushVolCalculatorTests/GizmoMathTests. Every
// expected value is derived from the upstream rules the module cites
// (PrintConfig.cpp Slic3r::validate, Print.cpp Print::validate,
// ConfigManipulation.cpp dialogs, Flow::mm3_per_mm) or from hand-built
// geometry with known analytic answers - never from calling the module twice.
//
// AUTOMOC caveat (single-file QtTest with cpp-internal Q_OBJECT, see
// tests/GizmoMathTests.cpp:1-12): after editing private slots here, re-run
// cmake configure (the canonical verify script does this automatically).

#include <QtTest>

#include <cstring>
#include <limits>

#include "core/services/doctor/SlicePreflight.h"

using OWzx::SlicePreflight::ConfigSnapshot;
using OWzx::SlicePreflight::Finding;
using OWzx::SlicePreflight::PreflightMesh;
using OWzx::SlicePreflight::PreflightObject;
using OWzx::SlicePreflight::Report;
using OWzx::SlicePreflight::RoleFlow;
using OWzx::SlicePreflight::Severity;
using OWzx::SlicePreflight::Thresholds;
using OWzx::SlicePreflight::Vec3;
using OWzx::SlicePreflight::Width;
using OWzx::SlicePreflight::run;

namespace {

// ---------------- mesh builders (outward-oriented triangle soup) ----------------

void appendBox(PreflightMesh &mesh, double x, double y, double z, double w, double d, double h)
{
  const int32_t base = static_cast<int32_t>(mesh.vertices.size());
  const Vec3 corners[8] = {
      {x, y, z},         {x + w, y, z},         {x + w, y + d, z},         {x, y + d, z},
      {x, y, z + h},     {x + w, y, z + h},     {x + w, y + d, z + h},     {x, y + d, z + h},
  };
  mesh.vertices.insert(mesh.vertices.end(), std::begin(corners), std::end(corners));
  // Outward faces: -z, +z, -y, +y, -x, +x (two triangles each).
  const int32_t faces[12][3] = {
      {base + 0, base + 2, base + 1}, {base + 0, base + 3, base + 2}, // bottom
      {base + 4, base + 5, base + 6}, {base + 4, base + 6, base + 7}, // top
      {base + 0, base + 1, base + 5}, {base + 0, base + 5, base + 4}, // front (-y)
      {base + 2, base + 3, base + 7}, {base + 2, base + 7, base + 6}, // back (+y)
      {base + 0, base + 4, base + 7}, {base + 0, base + 7, base + 3}, // left (-x)
      {base + 1, base + 2, base + 6}, {base + 1, base + 6, base + 5}, // right (+x)
  };
  for (const auto &f : faces)
    mesh.triangles.insert(mesh.triangles.end(), {f[0], f[1], f[2]});
}

PreflightMesh box(double x, double y, double z, double w, double d, double h)
{
  PreflightMesh mesh;
  appendBox(mesh, x, y, z, w, d, h);
  return mesh;
}

// Two pillars joined by a slab: the slab underside is a 96 mm unsupported
// near-horizontal span at z=20.
PreflightMesh bridgePlate()
{
  PreflightMesh mesh;
  appendBox(mesh, 0.0, 0.0, 0.0, 4.0, 4.0, 20.0);
  appendBox(mesh, 96.0, 0.0, 0.0, 4.0, 4.0, 20.0);
  appendBox(mesh, 2.0, 0.0, 20.0, 96.0, 4.0, 3.0);
  return mesh;
}

// A 10 mm cube base with a 12x10x3 arm cantilevering from x=8 to x=20.
PreflightMesh cantilever()
{
  PreflightMesh mesh;
  appendBox(mesh, 0.0, 0.0, 0.0, 10.0, 10.0, 10.0);
  appendBox(mesh, 8.0, 0.0, 10.0, 12.0, 10.0, 3.0);
  return mesh;
}

// Octahedron touching the bed at a single point (0,0,0).
PreflightMesh octahedron()
{
  PreflightMesh mesh;
  const Vec3 corners[6] = {
      {0.0, 0.0, 0.0},  {0.0, 0.0, 10.0}, {5.0, 0.0, 5.0},
      {0.0, 5.0, 5.0},  {-5.0, 0.0, 5.0}, {0.0, -5.0, 5.0},
  };
  mesh.vertices.insert(mesh.vertices.end(), std::begin(corners), std::end(corners));
  const int32_t faces[8][3] = {
      {1, 2, 3}, {1, 3, 4}, {1, 4, 5}, {1, 5, 2}, // upper half
      {0, 3, 2}, {0, 4, 3}, {0, 5, 4}, {0, 2, 5}, // lower half
  };
  for (const auto &f : faces)
    mesh.triangles.insert(mesh.triangles.end(), {f[0], f[1], f[2]});
  return mesh;
}

// ---------------- config builders ----------------

RoleFlow flow(double widthMm, double speed, double ratio = 1.0)
{
  RoleFlow f;
  f.lineWidth = Width{widthMm, false};
  f.speedMmS = speed;
  f.flowRatio = ratio;
  return f;
}

// A complete, sane snapshot (Creality-K1C-like): every optional field that
// participates in a check is provided, so a healthy plate yields zero
// findings and any gap introduced by a test shows up as exactly the finding
// under test (or an explicit Unknown).
ConfigSnapshot validConfig()
{
  ConfigSnapshot c;
  c.layerHeightMm = 0.2;
  c.initialLayerHeightMm = 0.2;
  c.minLayerHeightsMm = std::vector<double>{0.08};
  c.maxLayerHeightsMm = std::vector<double>{0.28};
  c.nozzleDiametersMm = std::vector<double>{0.4};
  c.filamentDiametersMm = std::vector<double>{1.75};
  c.filamentFlowRatios = std::vector<double>{1.0};
  c.filamentMaxVolumetricSpeeds = std::vector<double>{12.0};
  c.outerWall = flow(0.42, 60.0);
  c.innerWall = flow(0.45, 100.0);
  c.sparseInfill = flow(0.45, 90.0);
  c.solidInfill = flow(0.45, 80.0);
  c.topSurface = flow(0.42, 60.0);
  c.initialLayer = flow(0.42, 30.0);
  c.bridge = flow(0.0, 40.0);
  c.bridge.lineWidth = Width{100.0, true}; // 100% of nozzle = 0.4 mm
  c.support = flow(0.42, 60.0);
  c.thickBridges = false;
  c.thickInternalBridges = false;
  c.bridgeFlowRatio = 1.0;
  c.internalBridgeFlowRatio = 1.0;
  c.enableSupport = false;
  c.supportThresholdAngleDeg = 30.0;
  c.supportOnBuildPlateOnly = false;
  c.spiralMode = false;
  c.brimWidthMm = 0.0;
  c.raftLayers = 0;
  c.printableHeightMm = 250.0;
  c.printableAreaPolygonMm = std::vector<Vec3>{
      {0.0, 0.0, 0.0}, {220.0, 0.0, 0.0}, {220.0, 220.0, 0.0}, {0.0, 220.0, 0.0}};
  return c;
}

std::vector<PreflightObject> validPlate()
{
  PreflightObject object;
  object.name = "cube";
  object.mesh = box(5.0, 5.0, 0.0, 20.0, 20.0, 20.0);
  return {object};
}

// ---------------- lookup helpers ----------------

const Finding* findFinding(const Report &report, const char* id)
{
  for (const Finding &f : report.findings)
    if (std::strcmp(f.id, id) == 0)
      return &f;
  return nullptr;
}

bool hasMetric(const Finding &f, const char* key, double expected, double tolerance)
{
  for (const auto &m : f.metrics)
    if (std::strcmp(m.first, key) == 0)
      return std::fabs(m.second - expected) <= tolerance;
  return false;
}

bool detailContainsInOrder(const Finding &f, const std::vector<const char*> &needles)
{
  std::size_t pos = 0;
  for (const char* needle : needles) {
    const std::string text = f.detail.substr(pos);
    const std::size_t hit = text.find(needle);
    if (hit == std::string::npos)
      return false;
    pos += hit + std::strlen(needle);
  }
  return true;
}

} // namespace

class SlicePreflightTests final : public QObject
{
  Q_OBJECT

private slots:
  void validPlateAndCompleteConfigProduceZeroFindings();
  void nonPositiveLayerHeightsBlockWithoutDoubleReporting();
  void diameterAndFlowRatioFloorsBlock();
  void layerHeightAboveNozzleBlocksAndMissingNozzleIsUnknown();
  void machineLayerLimitsAdviseWithOuterExtruderLimits();
  void lineWidthBelowLayerHeightListsOffendersInRoleOrder();
  void lineWidthTooLargeUsesFiveXNozzleAndPercentResolution();
  void bridgeLineWidthRulesMatchUpstream();
  void volumetricRateAdvisoryCarriesClampEvidence();
  void overhangClassificationFollowsSupportContext();
  void longBridgeSpanDetectedOnSlabBridge();
  void thinWallProbeFindsThinPlateAndPassesHealthyCube();
  void footprintAndTipOverUseBedContactEvidence();
  void buildVolumeHeightBlocksAndAreaWarns();
  void missingBuildVolumeInputsAreUnknown();
  void invalidMeshesReportUnknownAndSkipGeometryChecks();
  void degenerateFacesAreCountedAndExcluded();
  void repeatedRunsAreIdenticalAndEmptyPlateIsSilent();
};

void SlicePreflightTests::validPlateAndCompleteConfigProduceZeroFindings()
{
  const Report report = run(validPlate(), validConfig());
  QVERIFY(report.findings.empty());
  QVERIFY(!report.hasBlocking);
}

void SlicePreflightTests::nonPositiveLayerHeightsBlockWithoutDoubleReporting()
{
  ConfigSnapshot config = validConfig();
  config.layerHeightMm = 0.0;
  config.initialLayerHeightMm = -0.1;
  const Report report = run(validPlate(), config);
  // Both hard failures fire; the layer-height-dependent checks skip instead
  // of double-reporting the same root cause.
  QCOMPARE(report.findings.size(), std::size_t(2));
  QVERIFY(report.hasBlocking);
  const Finding *layer = findFinding(report, "config.layer_height_invalid");
  QVERIFY(layer);
  QCOMPARE(layer->severity, Severity::Error);
  QVERIFY(hasMetric(*layer, "layer_height_mm", 0.0, 1e-12));
  const Finding *initial = findFinding(report, "config.initial_layer_height_invalid");
  QVERIFY(initial);
  QCOMPARE(initial->severity, Severity::Error);
  QVERIFY(hasMetric(*initial, "initial_layer_height_mm", -0.1, 1e-12));
  QVERIFY(!findFinding(report, "config.layer_height_exceeds_nozzle"));
  QVERIFY(!findFinding(report, "config.line_width_below_layer_height"));
}

void SlicePreflightTests::diameterAndFlowRatioFloorsBlock()
{
  ConfigSnapshot config = validConfig();
  config.nozzleDiametersMm = std::vector<double>{0.4, 0.004};
  config.filamentDiametersMm = std::vector<double>{1.75, 0.5};
  config.filamentFlowRatios = std::vector<double>{1.0, 0.0};
  config.bridgeFlowRatio = 0.0;
  config.internalBridgeFlowRatio = -0.5;
  const Report report = run(validPlate(), config);
  // Five floor violations, plus the layer-vs-nozzle rule (with a 0.004 mm
  // nozzle present, the 0.2 mm layer exceeds the bogus smallest nozzle, exactly
  // as upstream Print::validate would refuse), plus the bridge-width Unknown:
  // the 100% bridge width resolves below the layer height at the 0.004 mm
  // nozzle, and which extruder owns the bridge is not part of the snapshot.
  QCOMPARE(report.findings.size(), std::size_t(7));
  QVERIFY(report.hasBlocking);
  QVERIFY(findFinding(report, "config.nozzle_diameter_invalid"));
  QVERIFY(hasMetric(*findFinding(report, "config.nozzle_diameter_invalid"), "nozzle_min_mm", 0.004, 1e-9));
  QVERIFY(findFinding(report, "config.filament_diameter_invalid"));
  const Finding *flowRatio = findFinding(report, "config.filament_flow_ratio_nonpositive");
  QVERIFY(flowRatio);
  // The first offending slot carries the evidence (0-based metric, 1-based text).
  QVERIFY(hasMetric(*flowRatio, "slot", 1.0, 1e-12));
  QVERIFY(flowRatio->detail.find("slot 2") != std::string::npos);
  QVERIFY(findFinding(report, "config.bridge_flow_nonpositive"));
  QVERIFY(findFinding(report, "config.internal_bridge_flow_nonpositive"));
  const Finding *exceeds = findFinding(report, "config.layer_height_exceeds_nozzle");
  QVERIFY(exceeds);
  QCOMPARE(exceeds->severity, Severity::Error);
  // Bridge thinness vs the smallest nozzle is assignment-dependent upstream.
  const Finding *bridgeUnknown = findFinding(report, "config.bridge_line_width_invalid");
  QVERIFY(bridgeUnknown);
  QCOMPARE(bridgeUnknown->severity, Severity::Unknown);
  QVERIFY(bridgeUnknown->detail.find("per extruder") != std::string::npos);
}

void SlicePreflightTests::layerHeightAboveNozzleBlocksAndMissingNozzleIsUnknown()
{
  ConfigSnapshot above = validConfig();
  above.layerHeightMm = 0.45;
  // Keep the machine max above 0.45 so the machine-limits advisory stays out.
  above.maxLayerHeightsMm = std::vector<double>{0.5};
  // At a 0.45 mm layer the upstream width rule genuinely trips too: every
  // 0.42-0.45 mm line width stops exceeding the layer height, and the inner
  // wall/solid infill rates pass the volumetric limit at the taller layer.
  // All four findings are real upstream-consistent behavior, not noise.
  const Report aboveReport = run(validPlate(), above);
  QCOMPARE(aboveReport.findings.size(), std::size_t(4));
  const Finding *error = findFinding(aboveReport, "config.layer_height_exceeds_nozzle");
  QVERIFY(error);
  QCOMPARE(error->severity, Severity::Error);
  QVERIFY(error->detail.find("cannot exceed nozzle") != std::string::npos);
  QVERIFY(hasMetric(*error, "nozzle_min_mm", 0.4, 1e-12));
  const Finding *smallWidths = findFinding(aboveReport, "config.line_width_below_layer_height");
  QVERIFY(smallWidths);
  QCOMPARE(smallWidths->severity, Severity::Error);
  QVERIFY(smallWidths->detail.find("outer_wall_line_width=0.420 mm <= layer_height=0.450 mm") !=
          std::string::npos);
  const Finding *bridgeThin = findFinding(aboveReport, "config.bridge_line_width_invalid");
  QVERIFY(bridgeThin);
  QCOMPARE(bridgeThin->severity, Severity::Error);
  const Finding *rates = findFinding(aboveReport, "flow.role_rate_exceeds_max_volumetric_speed");
  QVERIFY(rates);
  QCOMPARE(rates->severity, Severity::Advice);

  ConfigSnapshot exact = validConfig();
  exact.layerHeightMm = 0.4; // exactly the nozzle diameter is accepted upstream
  exact.maxLayerHeightsMm = std::vector<double>{0.5};
  // Slower infill keeps the volumetric estimate under the limit at 0.4 mm.
  exact.innerWall.speedMmS = 40.0;
  exact.sparseInfill.speedMmS = 40.0;
  exact.solidInfill.speedMmS = 40.0;
  QVERIFY(run(validPlate(), exact).findings.empty());

  ConfigSnapshot missing = validConfig();
  missing.nozzleDiametersMm.reset();
  const Report missingReport = run(validPlate(), missing);
  const Finding *unknown = findFinding(missingReport, "config.layer_height_exceeds_nozzle");
  QVERIFY(unknown);
  QCOMPARE(unknown->severity, Severity::Unknown);
  QVERIFY(unknown->detail.find("nozzle_diameter not provided") != std::string::npos);
}

void SlicePreflightTests::machineLayerLimitsAdviseWithOuterExtruderLimits()
{
  ConfigSnapshot above = validConfig();
  above.layerHeightMm = 0.3;
  const Report aboveReport = run(validPlate(), above);
  QCOMPARE(aboveReport.findings.size(), std::size_t(1));
  const Finding *upper = findFinding(aboveReport, "config.layer_height_outside_machine_limits");
  QVERIFY(upper);
  QCOMPARE(upper->severity, Severity::Advice);
  QVERIFY(hasMetric(*upper, "machine_max_mm", 0.28, 1e-12));
  QVERIFY(upper->detail.find("0.300 mm is above max_layer_height=0.280 mm") != std::string::npos);

  ConfigSnapshot below = validConfig();
  below.layerHeightMm = 0.05;
  const Report belowReport = run(validPlate(), below);
  const Finding *lower = findFinding(belowReport, "config.layer_height_outside_machine_limits");
  QVERIFY(lower);
  QVERIFY(lower->detail.find("is below min_layer_height=0.080 mm") != std::string::npos);

  // Upstream takes the outer limits across extruders: min element of the
  // minima, max element of the maxima (ConfigManipulation.cpp:286-295).
  ConfigSnapshot outer = validConfig();
  outer.layerHeightMm = 0.32;
  outer.minLayerHeightsMm = std::vector<double>{0.1, 0.2};
  outer.maxLayerHeightsMm = std::vector<double>{0.3, 0.25};
  const Report outerReport = run(validPlate(), outer);
  const Finding *outerFinding = findFinding(outerReport, "config.layer_height_outside_machine_limits");
  QVERIFY(outerFinding);
  QVERIFY(hasMetric(*outerFinding, "machine_max_mm", 0.3, 1e-12));

  ConfigSnapshot absent = validConfig();
  absent.minLayerHeightsMm.reset();
  absent.maxLayerHeightsMm.reset();
  const Report absentReport = run(validPlate(), absent);
  const Finding *unknown = findFinding(absentReport, "config.layer_height_outside_machine_limits");
  QVERIFY(unknown);
  QCOMPARE(unknown->severity, Severity::Unknown);
}

void SlicePreflightTests::lineWidthBelowLayerHeightListsOffendersInRoleOrder()
{
  ConfigSnapshot config = validConfig();
  config.outerWall.lineWidth = Width{0.15, false};
  config.innerWall.lineWidth = Width{0.0, false}; // auto width is always valid
  config.topSurface.lineWidth = Width{0.1, false};
  config.enableSupport = true;
  config.support.lineWidth = Width{0.05, false};
  const Report report = run(validPlate(), config);
  const Finding *finding = findFinding(report, "config.line_width_below_layer_height");
  QVERIFY(finding);
  QCOMPARE(finding->severity, Severity::Error);
  QVERIFY(report.hasBlocking);
  // Role order mirrors Print.cpp:2743-2757, fixed and stable.
  QVERIFY(detailContainsInOrder(*finding, {"outer_wall_line_width=0.150 mm <= layer_height=0.200 mm",
                                           "top_surface_line_width=0.100 mm",
                                           "support_line_width=0.050 mm"}));
  QVERIFY(finding->detail.find("Line width too small") != std::string::npos);
  QVERIFY(finding->detail.find("inner_wall_line_width") == std::string::npos);
  QVERIFY(hasMetric(*finding, "layer_height_mm", 0.2, 1e-12));

  // With supports off the support width does not participate.
  ConfigSnapshot noSupport = config;
  noSupport.enableSupport = false;
  const Report noSupportReport = run(validPlate(), noSupport);
  const Finding *offFinding = findFinding(noSupportReport, "config.line_width_below_layer_height");
  QVERIFY(offFinding);
  QVERIFY(offFinding->detail.find("support_line_width") == std::string::npos);

  // Missing layer_height -> explicit Unknown, never a guess.
  ConfigSnapshot noLayer = config;
  noLayer.layerHeightMm.reset();
  const Report noLayerReport = run(validPlate(), noLayer);
  const Finding *unknown = findFinding(noLayerReport, "config.line_width_below_layer_height");
  QVERIFY(unknown);
  QCOMPARE(unknown->severity, Severity::Unknown);
}

void SlicePreflightTests::lineWidthTooLargeUsesFiveXNozzleAndPercentResolution()
{
  ConfigSnapshot config = validConfig();
  config.outerWall.lineWidth = Width{2.2, false};   // > 5 x 0.4
  config.sparseInfill.lineWidth = Width{600.0, true}; // 600% of 0.4 = 2.4 > 2.0
  config.solidInfill.lineWidth = Width{500.0, true};  // 500% = 2.0, exactly at the cap
  const Report report = run(validPlate(), config);
  const Finding *finding = findFinding(report, "config.line_width_too_large");
  QVERIFY(finding);
  QCOMPARE(finding->severity, Severity::Error);
  QVERIFY(hasMetric(*finding, "outer_wall_line_width", 2.2, 1e-12));
  QVERIFY(hasMetric(*finding, "sparse_infill_line_width", 2.4, 1e-12));
  QVERIFY(hasMetric(*finding, "width_cap_mm", 2.0, 1e-12));
  QVERIFY(finding->detail.find("solid_infill_line_width") == std::string::npos);
  QVERIFY(finding->detail.find("too large line width") != std::string::npos);

  ConfigSnapshot missingNozzle = validConfig();
  missingNozzle.nozzleDiametersMm.reset();
  const Report missingNozzleReport = run(validPlate(), missingNozzle);
  const Finding *unknown = findFinding(missingNozzleReport, "config.line_width_too_large");
  QVERIFY(unknown);
  QCOMPARE(unknown->severity, Severity::Unknown);
}

void SlicePreflightTests::bridgeLineWidthRulesMatchUpstream()
{
  // Wider than the nozzle -> hard error (Print.cpp:2767).
  ConfigSnapshot wide = validConfig();
  wide.bridge.lineWidth = Width{0.5, false};
  const Report wideReport = run(validPlate(), wide);
  const Finding *exceeds = findFinding(wideReport, "config.bridge_line_width_invalid");
  QVERIFY(exceeds);
  QCOMPARE(exceeds->severity, Severity::Error);
  QVERIFY(exceeds->detail.find("must not exceed nozzle diameter") != std::string::npos);

  // Thinner than the layer -> hard error unless both thick-bridge flags are on.
  ConfigSnapshot thin = validConfig();
  thin.bridge.lineWidth = Width{0.1, false};
  const Report thinReport = run(validPlate(), thin);
  const Finding *below = findFinding(thinReport, "config.bridge_line_width_invalid");
  QVERIFY(below);
  QCOMPARE(below->severity, Severity::Error);
  QVERIFY(below->detail.find("round instead of flat") != std::string::npos);

  ConfigSnapshot thick = thin;
  thick.thickBridges = true;
  thick.thickInternalBridges = true;
  const Report thickReport = run(validPlate(), thick);
  QVERIFY(!findFinding(thickReport, "config.bridge_line_width_invalid"));

  // One flag alone does not unlock the thin branch (upstream requires both).
  ConfigSnapshot halfThick = thin;
  halfThick.thickBridges = true;
  const Report halfReport = run(validPlate(), halfThick);
  QVERIFY(findFinding(halfReport, "config.bridge_line_width_invalid"));

  // Multiple distinct nozzles: width between min and max nozzle is
  // per-extruder upstream; without the extruder assignment the result is Unknown.
  ConfigSnapshot mixed = validConfig();
  mixed.nozzleDiametersMm = std::vector<double>{0.4, 0.6};
  mixed.bridge.lineWidth = Width{100.0, true};
  const Report mixedReport = run(validPlate(), mixed);
  const Finding *unknown = findFinding(mixedReport, "config.bridge_line_width_invalid");
  QVERIFY(unknown);
  QCOMPARE(unknown->severity, Severity::Unknown);
  QVERIFY(unknown->detail.find("per extruder") != std::string::npos);

  // Missing width -> Unknown.
  ConfigSnapshot absent = validConfig();
  absent.bridge.lineWidth.reset();
  const Report absentBridgeReport = run(validPlate(), absent);
  QCOMPARE(findFinding(absentBridgeReport, "config.bridge_line_width_invalid")->severity,
           Severity::Unknown);
}

void SlicePreflightTests::volumetricRateAdvisoryCarriesClampEvidence()
{
  ConfigSnapshot config = validConfig();
  config.outerWall.speedMmS = 200.0;
  const Report report = run(validPlate(), config);
  const Finding *finding = findFinding(report, "flow.role_rate_exceeds_max_volumetric_speed");
  QVERIFY(finding);
  QCOMPARE(finding->severity, Severity::Advice);
  QVERIFY(!report.hasBlocking);
  // h*(w - h*(1 - PI/4)) with w=0.42, h=0.2 => 0.0754159 mm3/mm; x 200 mm/s.
  QVERIFY(hasMetric(*finding, "outer_wall_line_width", 15.0831853, 1e-4));
  QVERIFY(hasMetric(*finding, "max_volumetric_speed_mm3s", 12.0, 1e-12));
  // Upstream clamps the speed to limit/flow => 12 / 0.0754159 ~= 159.1 mm/s.
  QVERIFY(finding->detail.find("159.1 mm/s") != std::string::npos);
  // Healthy roles are not listed.
  QVERIFY(finding->detail.find("inner_wall_line_width") == std::string::npos);

  // No filament max volumetric speed -> Unknown, no invented limit.
  ConfigSnapshot noLimit = validConfig();
  noLimit.filamentMaxVolumetricSpeeds.reset();
  noLimit.outerWall.speedMmS = 200.0;
  const Report noLimitReport = run(validPlate(), noLimit);
  const Finding *unknown = findFinding(noLimitReport, "flow.role_rate_exceeds_max_volumetric_speed");
  QVERIFY(unknown);
  QCOMPARE(unknown->severity, Severity::Unknown);

  // Below the upstream GUI floor (0.5) -> advisory mentioning the reset.
  ConfigSnapshot floor = validConfig();
  floor.filamentMaxVolumetricSpeeds = std::vector<double>{0.2};
  const Report floorReport = run(validPlate(), floor);
  const Finding *floorFinding = findFinding(floorReport, "flow.max_volumetric_speed_below_floor");
  QVERIFY(floorFinding);
  QCOMPARE(floorFinding->severity, Severity::Advice);
  QVERIFY(floorFinding->detail.find("resets") != std::string::npos);
}

void SlicePreflightTests::overhangClassificationFollowsSupportContext()
{
  PreflightObject object;
  object.name = "cantilever";
  object.mesh = cantilever();

  ConfigSnapshot noSupport = validConfig();
  noSupport.enableSupport = false;
  Report report = run({object}, noSupport);
  const Finding *warning = findFinding(report, "geometry.unsupported_overhang");
  QVERIFY(warning);
  QCOMPARE(warning->severity, Severity::Warning);
  // Arm underside: 12 x 10 mm of slope-0 downward faces (base top and contact
  // faces excluded).
  QVERIFY(hasMetric(*warning, "overhang_area_mm2", 120.0, 1e-9));
  QVERIFY(hasMetric(*warning, "worst_slope_deg", 0.0, 1e-9));
  QVERIFY(hasMetric(*warning, "threshold_deg", 31.0, 1e-9)); // 30 + 1 inclusive
  QCOMPARE(warning->samplePoints.size(), std::size_t(2));   // two arm-bottom triangles
  QVERIFY(warning->detail.find("supports are disabled") != std::string::npos);

  ConfigSnapshot withSupport = noSupport;
  withSupport.enableSupport = true;
  const Report withSupportReport = run({object}, withSupport);
  const Finding *advice = findFinding(withSupportReport, "geometry.unsupported_overhang");
  QVERIFY(advice);
  QCOMPARE(advice->severity, Severity::Advice);
  QVERIFY(advice->detail.find("supports are enabled") != std::string::npos);

  ConfigSnapshot plateOnly = withSupport;
  plateOnly.supportOnBuildPlateOnly = true;
  const Report plateOnlyReport = run({object}, plateOnly);
  const Finding *interior = findFinding(plateOnlyReport, "geometry.unsupported_overhang");
  QVERIFY(interior);
  QCOMPARE(interior->severity, Severity::Warning);
  // Classification rides on data, not prose: the finding must carry the
  // plate-only flag as a metric alongside the same geometric evidence.
  QVERIFY(hasMetric(*interior, "supports_enabled", 1.0, 1e-12));
  QVERIFY(hasMetric(*interior, "support_on_build_plate_only", 1.0, 1e-12));
  QVERIFY(hasMetric(*interior, "overhang_area_mm2", 120.0, 1e-9));

  ConfigSnapshot unknownSupport = noSupport;
  unknownSupport.enableSupport.reset();
  const Report unknownSupportReport = run({object}, unknownSupport);
  const Finding *unknown = findFinding(unknownSupportReport, "geometry.unsupported_overhang");
  QVERIFY(unknown);
  QCOMPARE(unknown->severity, Severity::Unknown);

  // The threshold follows support_threshold_angle (+1, capped at 89).
  ConfigSnapshot steep = withSupport;
  steep.supportThresholdAngleDeg = 20.0;
  const Report steepReport = run({object}, steep);
  const Finding *steepFinding = findFinding(steepReport, "geometry.unsupported_overhang");
  QVERIFY(steepFinding);
  QVERIFY(hasMetric(*steepFinding, "threshold_deg", 21.0, 1e-9));

  // A healthy cube has no overhangs at all.
  QVERIFY(!findFinding(run(validPlate(), validConfig()), "geometry.unsupported_overhang"));
}

void SlicePreflightTests::longBridgeSpanDetectedOnSlabBridge()
{
  PreflightObject object;
  object.name = "bridge";
  object.mesh = bridgePlate();

  ConfigSnapshot config = validConfig(); // supports disabled
  Report report = run({object}, config);
  const Finding *finding = findFinding(report, "geometry.long_bridge");
  QVERIFY(finding);
  // Span 96 mm > 2 x 10 mm threshold -> Warning.
  QCOMPARE(finding->severity, Severity::Warning);
  QVERIFY(hasMetric(*finding, "largest_span_mm", 96.0, 1e-9));
  QVERIFY(hasMetric(*finding, "cluster_count", 1.0, 1e-12));
  QVERIFY(hasMetric(*finding, "largest_area_mm2", 384.0, 1e-9));
  QCOMPARE(finding->samplePoints.size(), std::size_t(1));
  QVERIFY(finding->samplePoints.at(0).z == 20.0); // slab underside
  QVERIFY(finding->detail.find("supports are disabled") != std::string::npos);

  ConfigSnapshot withSupport = config;
  withSupport.enableSupport = true;
  const Report withSupportReport = run({object}, withSupport);
  const Finding *supported = findFinding(withSupportReport, "geometry.long_bridge");
  QVERIFY(supported);
  QVERIFY(supported->detail.find("bridge_no_support") != std::string::npos);

  QVERIFY(!findFinding(run(validPlate(), config), "geometry.long_bridge"));
}

void SlicePreflightTests::thinWallProbeFindsThinPlateAndPassesHealthyCube()
{
  PreflightObject plate;
  plate.name = "plate";
  plate.mesh = box(0.0, 0.0, 0.0, 20.0, 20.0, 0.2);

  ConfigSnapshot config = validConfig();
  Report report = run({plate}, config);
  const Finding *finding = findFinding(report, "geometry.thin_wall");
  QVERIFY(finding);
  QCOMPARE(finding->severity, Severity::Warning);
  QVERIFY(hasMetric(*finding, "min_thickness_mm", 0.2, 1e-9));
  QVERIFY(hasMetric(*finding, "thin_limit_mm", 0.21, 1e-9)); // 0.5 x 0.42
  // Every inward probe of the watertight plate must land on an opposite face.
  QVERIFY(hasMetric(*finding, "probes_used", 12.0, 1e-12));
  QVERIFY(hasMetric(*finding, "probes_missed", 0.0, 1e-12));
  QCOMPARE(finding->samplePoints.size(), std::size_t(1));

  // The 20 mm cube is comfortably above the limit.
  QVERIFY(!findFinding(run(validPlate(), config), "geometry.thin_wall"));

  // No extrusion width at all -> Unknown instead of an invented reference.
  ConfigSnapshot noWidth = validConfig();
  noWidth.outerWall.lineWidth.reset();
  noWidth.innerWall.lineWidth.reset();
  const Report noWidthReport = run({plate}, noWidth);
  const Finding *unknown = findFinding(noWidthReport, "geometry.thin_wall");
  QVERIFY(unknown);
  QCOMPARE(unknown->severity, Severity::Unknown);
  QVERIFY(unknown->detail.find("reference extrusion width") != std::string::npos);
}

void SlicePreflightTests::footprintAndTipOverUseBedContactEvidence()
{
  PreflightObject pointy;
  pointy.name = "octahedron";
  pointy.mesh = octahedron();

  ConfigSnapshot config = validConfig();
  Report report = run({pointy}, config);
  const Finding *footprint = findFinding(report, "geometry.first_layer_footprint_small");
  QVERIFY(footprint);
  QCOMPARE(footprint->severity, Severity::Warning);
  QVERIFY(hasMetric(*footprint, "contact_area_mm2", 0.0, 1e-12));
  QVERIFY(footprint->detail.find("point or edge contact") != std::string::npos);

  // Brim downgrades to an advisory with the mitigation named.
  ConfigSnapshot brim = config;
  brim.brimWidthMm = 5.0;
  const Report brimReport = run({pointy}, brim);
  const Finding *mitigated = findFinding(brimReport, "geometry.first_layer_footprint_small");
  QVERIFY(mitigated);
  QCOMPARE(mitigated->severity, Severity::Advice);
  QVERIFY(mitigated->detail.find("brim_width=5.000 mm") != std::string::npos);

  // Tall narrow box: 120 / 5 = 24 > 8.
  PreflightObject tall;
  tall.name = "tower";
  tall.mesh = box(0.0, 0.0, 0.0, 5.0, 5.0, 120.0);
  Report tallReport = run({tall}, config);
  const Finding *tip = findFinding(tallReport, "geometry.tip_over_risk");
  QVERIFY(tip);
  QCOMPARE(tip->severity, Severity::Advice);
  QVERIFY(hasMetric(*tip, "height_mm", 120.0, 1e-9));
  QVERIFY(hasMetric(*tip, "footprint_min_mm", 5.0, 1e-9));
  QVERIFY(hasMetric(*tip, "ratio", 24.0, 1e-9));

  ConfigSnapshot raft = config;
  raft.raftLayers = 3;
  const Report raftReport = run({tall}, raft);
  const Finding *anchored = findFinding(raftReport, "geometry.tip_over_risk");
  QVERIFY(anchored);
  QVERIFY(anchored->detail.find("raft_layers=3") != std::string::npos);

  QVERIFY(!findFinding(run(validPlate(), config), "geometry.first_layer_footprint_small"));
  QVERIFY(!findFinding(run(validPlate(), config), "geometry.tip_over_risk"));
}

void SlicePreflightTests::buildVolumeHeightBlocksAndAreaWarns()
{
  PreflightObject tallCube;
  tallCube.name = "tower";
  tallCube.mesh = box(0.0, 0.0, 95.0, 20.0, 20.0, 10.0); // top at 105
  ConfigSnapshot config = validConfig();
  config.printableHeightMm = 100.0;
  Report report = run({tallCube}, config);
  QCOMPARE(report.findings.size(), std::size_t(1));
  const Finding *height = findFinding(report, "geometry.exceeds_printable_height");
  QVERIFY(height);
  QCOMPARE(height->severity, Severity::Error);
  QVERIFY(report.hasBlocking);
  QVERIFY(hasMetric(*height, "object_top_mm", 105.0, 1e-9));
  QVERIFY(hasMetric(*height, "printable_height_mm", 100.0, 1e-12));

  // Partially off the plate -> warning with the worst excursion.
  PreflightObject offPlate;
  offPlate.name = "overhang-bed";
  offPlate.mesh = box(45.0, 45.0, 0.0, 10.0, 10.0, 10.0);
  ConfigSnapshot smallBed = validConfig();
  smallBed.printableAreaPolygonMm = std::vector<Vec3>{
      {0.0, 0.0, 0.0}, {50.0, 0.0, 0.0}, {50.0, 50.0, 0.0}, {0.0, 50.0, 0.0}};
  Report bedReport = run({offPlate}, smallBed);
  const Finding *area = findFinding(bedReport, "geometry.outside_printable_area");
  QVERIFY(area);
  QCOMPARE(area->severity, Severity::Warning);
  QVERIFY(hasMetric(*area, "outside_samples", 6.0, 1e-12));
  QVERIFY(hasMetric(*area, "max_outside_mm", 7.0710678, 1e-4));
  QCOMPARE(area->objectIndex, 0);

  // Fully inside -> nothing.
  QVERIFY(!findFinding(run(validPlate(), smallBed), "geometry.outside_printable_area"));
}

void SlicePreflightTests::missingBuildVolumeInputsAreUnknown()
{
  ConfigSnapshot config = validConfig();
  config.printableHeightMm.reset();
  config.printableAreaPolygonMm.reset();
  const Report report = run(validPlate(), config);
  QCOMPARE(report.findings.size(), std::size_t(2));
  const Finding *height = findFinding(report, "geometry.exceeds_printable_height");
  QVERIFY(height);
  QCOMPARE(height->severity, Severity::Unknown);
  QCOMPARE(height->objectIndex, -1);
  QVERIFY(height->detail.find("printable_height was not provided") != std::string::npos);
  const Finding *area = findFinding(report, "geometry.outside_printable_area");
  QVERIFY(area);
  QCOMPARE(area->severity, Severity::Unknown);
  QVERIFY(area->detail.find("polygon not provided") != std::string::npos);
}

void SlicePreflightTests::invalidMeshesReportUnknownAndSkipGeometryChecks()
{
  ConfigSnapshot config = validConfig();

  PreflightObject empty;
  empty.name = "empty";
  const Report emptyReport = run({empty}, config);
  QCOMPARE(emptyReport.findings.size(), std::size_t(1));
  const Finding *emptyFinding = findFinding(emptyReport, "mesh.invalid_geometry");
  QVERIFY(emptyFinding);
  QCOMPARE(emptyFinding->severity, Severity::Unknown);
  QCOMPARE(emptyFinding->objectIndex, 0);
  QVERIFY(emptyFinding->detail.find("no vertices") != std::string::npos);

  // Vertices without triangles are a distinct insufficient-input case.
  PreflightObject verticesOnly;
  verticesOnly.name = "points";
  verticesOnly.mesh.vertices = {{0.0, 0.0, 0.0}, {1.0, 0.0, 0.0}, {0.0, 1.0, 0.0}};
  const Report verticesReport = run({verticesOnly}, config);
  QCOMPARE(verticesReport.findings.size(), std::size_t(1));
  QVERIFY(verticesReport.findings.at(0).detail.find("no triangles") != std::string::npos);

  PreflightObject badIndex;
  badIndex.name = "bad-index";
  badIndex.mesh.vertices = {{0.0, 0.0, 0.0}, {1.0, 0.0, 0.0}, {0.0, 1.0, 0.0}};
  badIndex.mesh.triangles = {0, 1, 99};
  const Report badIndexReport = run({badIndex}, config);
  QVERIFY(findFinding(badIndexReport, "mesh.invalid_geometry"));
  QVERIFY(badIndexReport.findings.at(0).detail.find("out of range") != std::string::npos);

  PreflightObject ragged;
  ragged.name = "ragged";
  ragged.mesh.vertices = {{0.0, 0.0, 0.0}, {1.0, 0.0, 0.0}, {0.0, 1.0, 0.0}};
  ragged.mesh.triangles = {0, 1}; // not a multiple of 3
  const Report raggedReport = run({ragged}, config);
  QVERIFY(raggedReport.findings.at(0).detail.find("multiple of 3") != std::string::npos);

  PreflightObject nanVertex;
  nanVertex.name = "nan";
  nanVertex.mesh.vertices = {{0.0, 0.0, 0.0}, {1.0, 0.0, 0.0}, {0.0, 1.0, 1.0}};
  nanVertex.mesh.vertices[1].y = std::numeric_limits<double>::quiet_NaN();
  nanVertex.mesh.triangles = {0, 1, 2};
  const Report nanReport = run({nanVertex}, config);
  QVERIFY(nanReport.findings.at(0).detail.find("non-finite") != std::string::npos);

  // An empty plate is silently fine, matching upstream Print::validate.
  const Report plate = run({}, ConfigSnapshot{});
  QVERIFY(plate.findings.empty());
  QVERIFY(!plate.hasBlocking);
}

void SlicePreflightTests::degenerateFacesAreCountedAndExcluded()
{
  ConfigSnapshot config = validConfig();
  PreflightObject object;
  object.name = "cube-with-flake";
  object.mesh = box(5.0, 5.0, 0.0, 20.0, 20.0, 20.0);
  // A zero-area triangle appended after the cube.
  const int32_t base = static_cast<int32_t>(object.mesh.vertices.size());
  object.mesh.vertices.push_back({100.0, 100.0, 50.0});
  object.mesh.triangles.insert(object.mesh.triangles.end(), {base, base, base});
  const Report report = run({object}, config);
  QCOMPARE(report.findings.size(), std::size_t(1));
  const Finding *degenerate = findFinding(report, "mesh.invalid_geometry");
  QVERIFY(degenerate);
  QCOMPARE(degenerate->severity, Severity::Advice);
  QVERIFY(hasMetric(*degenerate, "degenerate_faces", 1.0, 1e-12));
  QVERIFY(degenerate->detail.find("excluded from every geometric metric") != std::string::npos);
}

void SlicePreflightTests::repeatedRunsAreIdenticalAndEmptyPlateIsSilent()
{
  // Two objects exercising several geometry paths at once, plus a config with
  // a couple of Unknowns; the whole report must be byte-identical across runs.
  PreflightObject cube;
  cube.name = "cube";
  cube.mesh = box(5.0, 5.0, 0.0, 20.0, 20.0, 20.0);
  PreflightObject bridge;
  bridge.name = "bridge";
  bridge.mesh = bridgePlate();

  ConfigSnapshot config = validConfig();
  config.enableSupport.reset();  // unknown support context
  config.printableHeightMm.reset(); // unknown build height
  const Report first = run({cube, bridge}, config);
  const Report second = run({cube, bridge}, config);
  QCOMPARE(first, second);
  // Exact expected contents: the plate-height Unknown (plate level), the
  // overhang Unknown (only the bridge slab overhangs; the cube has none) and
  // the bridge-span Warning. Pinned so the comparison cannot trivially pass
  // on an empty or silently shrunken report.
  QCOMPARE(first.findings.size(), std::size_t(3));
  QVERIFY(findFinding(first, "geometry.exceeds_printable_height"));
  QCOMPARE(findFinding(first, "geometry.exceeds_printable_height")->objectIndex, -1);
  const Finding *overhangUnknown = findFinding(first, "geometry.unsupported_overhang");
  QVERIFY(overhangUnknown);
  QCOMPARE(overhangUnknown->severity, Severity::Unknown);
  QCOMPARE(overhangUnknown->objectIndex, 1);
  QVERIFY(hasMetric(*overhangUnknown, "overhang_area_mm2", 384.0, 1e-9));
  QVERIFY(findFinding(first, "geometry.long_bridge"));

  // An empty plate with an empty config is not an error state.
  const Report empty = run({}, ConfigSnapshot{});
  QVERIFY(empty.findings.empty());
  QVERIFY(!empty.hasBlocking);
}

QTEST_MAIN(SlicePreflightTests)
#include "SlicePreflightTests.moc"
