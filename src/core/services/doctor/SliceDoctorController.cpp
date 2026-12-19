// SliceDoctorController implementation — see the header for the contract.

#include "SliceDoctorController.h"

#include "GCodeProcessAudit.h"
#include "SlicePreflight.h"
#include "core/services/ProjectService.h"
#include "core/viewmodels/AiViewModel.h"
#include "core/model/ConfigOptionModel.h"
#include "core/services/SliceService.h"
#include "core/viewmodels/ConfigViewModel.h"

#include <libslic3r/PrintConfig.hpp>

#include <QDateTime>
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>

#include <memory>
#include <utility>

namespace OWzx
{

namespace
{

// ── Pre-slice payload (built ONCE on the GUI thread, moved to the worker) ──
//
// The mesh conversion is the only materialization: every vertex is written
// once from the shared, refcounted engine triangle set into the payload's
// own vector; the payload travels by shared_ptr so nothing is ever copied
// again (worker -> report -> card payload are all moves). 大网格不多次拷贝.
struct PreflightPayload
{
  int plateIndex = -1;
  bool fromSliceStart = false;
  quint64 geometrySignature = 0;
  QString configFingerprint;
  SlicePreflight::ConfigSnapshot config;
  SlicePreflight::Thresholds thresholds;
  std::vector<SlicePreflight::PreflightObject> objects;
};

// ── Post-slice payload (cheap key/value snapshot; the audit reads the file
// on the worker) ──
struct AuditPayload
{
  int plateIndex = -1;
  quint64 resultId = 0;
  QString gcodePath;
  Doctor::AuditOptions options;
};

template <typename Opt>
const Opt *engineOption(const Slic3r::DynamicPrintConfig &cfg, const char *key)
{
  return cfg.option<Opt>(key);
}

QString fingerprintOptionText(const Slic3r::DynamicPrintConfig &cfg,
                              const char *key)
{
  const Slic3r::ConfigOption *opt = cfg.option(key);
  return opt ? QString::fromStdString(opt->serialize())
             : QString();
}

// Stable fingerprint over exactly the options the preflight snapshot
// consumes (serialize() form is deterministic per config instance values).
QString configFingerprint(const Slic3r::DynamicPrintConfig &cfg)
{
  static const char *kKeys[] = {
      "layer_height", "initial_layer_print_height", "min_layer_height",
      "max_layer_height", "nozzle_diameter", "filament_diameter",
      "filament_flow_ratio", "filament_max_volumetric_speed",
      "outer_wall_line_width", "inner_wall_line_width",
      "sparse_infill_line_width", "internal_solid_infill_line_width",
      "top_surface_line_width", "initial_layer_line_width",
      "bridge_line_width", "support_line_width", "outer_wall_speed",
      "inner_wall_speed", "sparse_infill_speed", "internal_solid_infill_speed",
      "top_surface_speed", "first_layer_speed", "bridge_speed",
      "outer_wall_flow_ratio", "inner_wall_flow_ratio", "sparse_infill_flow_ratio",
      "solid_infill_flow_ratio", "top_surface_flow_ratio",
      "initial_layer_flow_ratio", "bridge_flow", "internal_bridge_flow",
      "thick_bridges", "thick_internal_bridges", "enable_support",
      "support_threshold_angle", "support_on_build_plate_only", "spiral_mode",
      "brim_width", "raft_layers", "printable_height", "printable_area",
  };
  QStringList parts;
  parts.reserve(int(sizeof(kKeys) / sizeof(kKeys[0])));
  for (const char *key : kKeys) {
    const QString value = fingerprintOptionText(cfg, key);
    if (!value.isEmpty())
      parts.append(QLatin1String(key) + QLatin1Char('=') + value);
  }
  return QString::number(qHash(parts.join(QLatin1Char(';'))));
}

void fillRoleFlow(const Slic3r::DynamicPrintConfig &cfg, const char *widthKey,
                  const char *speedKey, const char *flowKey,
                  SlicePreflight::RoleFlow &flow)
{
  // The support role passes null speed/flow keys (no such options); every
  // read must guard the key before it reaches the config lookup.
  if (widthKey) {
    if (const auto *w =
            engineOption<Slic3r::ConfigOptionFloatOrPercent>(cfg, widthKey);
        w && !w->is_nil())
      flow.lineWidth = SlicePreflight::Width{w->value, w->percent};
  }
  // Speeds must be absolute mm/s for the module; percent-of-speed forms stay
  // Unknown (honest) instead of guessing a base speed.
  if (speedKey) {
    if (const auto *s =
            engineOption<Slic3r::ConfigOptionFloatOrPercent>(cfg, speedKey);
        s && !s->is_nil() && !s->percent)
      flow.speedMmS = s->value;
    else if (const auto *sf = engineOption<Slic3r::ConfigOptionFloat>(cfg, speedKey);
             sf && !sf->is_nil())
      flow.speedMmS = sf->value;
  }
  if (flowKey) {
    if (const auto *f = engineOption<Slic3r::ConfigOptionFloat>(cfg, flowKey);
        f && !f->is_nil())
      flow.flowRatio = f->value;
  }
}

SlicePreflight::ConfigSnapshot buildConfigSnapshot(
    const Slic3r::DynamicPrintConfig &cfg)
{
  SlicePreflight::ConfigSnapshot snap;
  if (const auto *v = engineOption<Slic3r::ConfigOptionFloat>(cfg, "layer_height");
      v && !v->is_nil())
    snap.layerHeightMm = v->value;
  if (const auto *v =
          engineOption<Slic3r::ConfigOptionFloat>(cfg, "initial_layer_print_height");
      v && !v->is_nil())
    snap.initialLayerHeightMm = v->value;
  auto floats = [&cfg](const char *key) -> std::optional<std::vector<double>> {
    // Vector options have no scalar is_nil(): an empty vector reads as
    // unknown, a non-empty one is authoritative.
    if (const auto *v = engineOption<Slic3r::ConfigOptionFloats>(cfg, key);
        v && !v->values.empty()) {
      std::vector<double> out;
      out.reserve(v->values.size());
      for (const double d : v->values)
        out.push_back(d);
      return out;
    }
    return std::nullopt;
  };
  snap.minLayerHeightsMm = floats("min_layer_height");
  snap.maxLayerHeightsMm = floats("max_layer_height");
  snap.nozzleDiametersMm = floats("nozzle_diameter");
  snap.filamentDiametersMm = floats("filament_diameter");
  snap.filamentFlowRatios = floats("filament_flow_ratio");
  snap.filamentMaxVolumetricSpeeds = floats("filament_max_volumetric_speed");

  fillRoleFlow(cfg, "outer_wall_line_width", "outer_wall_speed",
               "outer_wall_flow_ratio", snap.outerWall);
  fillRoleFlow(cfg, "inner_wall_line_width", "inner_wall_speed",
               "inner_wall_flow_ratio", snap.innerWall);
  fillRoleFlow(cfg, "sparse_infill_line_width", "sparse_infill_speed",
               "sparse_infill_flow_ratio", snap.sparseInfill);
  fillRoleFlow(cfg, "internal_solid_infill_line_width",
               "internal_solid_infill_speed", "solid_infill_flow_ratio",
               snap.solidInfill);
  fillRoleFlow(cfg, "top_surface_line_width", "top_surface_speed",
               "top_surface_flow_ratio", snap.topSurface);
  fillRoleFlow(cfg, "initial_layer_line_width", "first_layer_speed",
               "initial_layer_flow_ratio", snap.initialLayer);
  fillRoleFlow(cfg, "bridge_line_width", "bridge_speed", "bridge_flow",
               snap.bridge);
  fillRoleFlow(cfg, "support_line_width", nullptr, nullptr, snap.support);

  if (const auto *v = engineOption<Slic3r::ConfigOptionBool>(cfg, "thick_bridges");
      v && !v->is_nil())
    snap.thickBridges = v->value;
  if (const auto *v =
          engineOption<Slic3r::ConfigOptionBool>(cfg, "thick_internal_bridges");
      v && !v->is_nil())
    snap.thickInternalBridges = v->value;
  if (const auto *v = engineOption<Slic3r::ConfigOptionFloat>(cfg, "bridge_flow");
      v && !v->is_nil())
    snap.bridgeFlowRatio = v->value;
  if (const auto *v =
          engineOption<Slic3r::ConfigOptionFloat>(cfg, "internal_bridge_flow");
      v && !v->is_nil())
    snap.internalBridgeFlowRatio = v->value;

  if (const auto *v = engineOption<Slic3r::ConfigOptionBool>(cfg, "enable_support");
      v && !v->is_nil())
    snap.enableSupport = v->value;
  if (const auto *v =
          engineOption<Slic3r::ConfigOptionFloat>(cfg, "support_threshold_angle");
      v && !v->is_nil())
    snap.supportThresholdAngleDeg = v->value;
  if (const auto *v =
          engineOption<Slic3r::ConfigOptionBool>(cfg, "support_on_build_plate_only");
      v && !v->is_nil())
    snap.supportOnBuildPlateOnly = v->value;
  if (const auto *v = engineOption<Slic3r::ConfigOptionBool>(cfg, "spiral_mode");
      v && !v->is_nil())
    snap.spiralMode = v->value;
  if (const auto *v = engineOption<Slic3r::ConfigOptionFloat>(cfg, "brim_width");
      v && !v->is_nil())
    snap.brimWidthMm = v->value;
  if (const auto *v = engineOption<Slic3r::ConfigOptionInt>(cfg, "raft_layers");
      v && !v->is_nil())
    snap.raftLayers = v->value;
  if (const auto *v =
          engineOption<Slic3r::ConfigOptionFloat>(cfg, "printable_height");
      v && !v->is_nil())
    snap.printableHeightMm = v->value;
  if (const auto *poly = engineOption<Slic3r::ConfigOptionPoints>(cfg, "printable_area");
      poly && !poly->values.empty()) {
    std::vector<SlicePreflight::Vec3> area;
    area.reserve(poly->values.size());
    for (const Slic3r::Vec2d &p : poly->values)
      area.push_back(SlicePreflight::Vec3{p.x(), p.y(), 0.0});
    snap.printableAreaPolygonMm = std::move(area);
  }
  return snap;
}

std::shared_ptr<const PreflightPayload> buildPreflightPayload(
    ProjectService &project, ConfigViewModel &config, SliceService &slice,
    int plateIndex, bool fromSliceStart)
{
  auto payload = std::make_shared<PreflightPayload>();
  payload->plateIndex = plateIndex;
  payload->fromSliceStart = fromSliceStart;
  // Geometry signature only exists for the current plate; other plates run
  // unstamped and are reported stale on plate switches.
  if (plateIndex == project.currentPlateIndex())
    payload->geometrySignature = project.currentPlateGeometrySignature();

  const Slic3r::DynamicPrintConfig resolved = SliceService::makeResolvedPlateConfig(
      config.mergedConfigValues(), project.plateDynamicConfig(plateIndex));
  payload->configFingerprint = configFingerprint(resolved);
  payload->config = buildConfigSnapshot(resolved);

  // One materialization per (instance, volume): world = instance * volume
  // (slic3r frame, bed z=0, +Z up — the frame the engine slices in).
  const QList<int> objectIndices = project.plateObjectIndices(plateIndex);
  for (const int objectIndex : objectIndices) {
    if (!project.objectPrintable(objectIndex))
      continue;
    const int volumeCount = project.objectVolumeCount(objectIndex);
    const int instanceCount = project.objectInstanceCountForFrame(objectIndex);
    for (int instance = 0; instance < instanceCount; ++instance) {
      if (!project.instancePrintable(objectIndex, instance))
        continue;
      const QMatrix4x4 instanceMatrix =
          project.objectInstanceMatrix(objectIndex, instance);
      for (int volume = 0; volume < volumeCount; ++volume) {
        const std::shared_ptr<const Slic3r::TriangleMesh> mesh =
            project.volumeMeshTriangleMesh(objectIndex, volume);
        if (!mesh)
          continue;
        SlicePreflight::PreflightObject object;
        object.name = "obj" + std::to_string(objectIndex) + "-vol"
                      + std::to_string(volume) + "-inst" + std::to_string(instance);
        const QMatrix4x4 world =
            instanceMatrix * project.objectVolumeMatrix(objectIndex, volume);
        const ::indexed_triangle_set &its = mesh->its;
        object.mesh.vertices.reserve(its.vertices.size());
        for (const Slic3r::Vec3f &vertex : its.vertices) {
          const QVector3D mapped =
              world.map(QVector3D(vertex.x(), vertex.y(), vertex.z()));
          object.mesh.vertices.push_back(
              SlicePreflight::Vec3{double(mapped.x()), double(mapped.y()),
                                   double(mapped.z())});
        }
        object.mesh.triangles.reserve(its.indices.size() * 3);
        for (const Slic3r::Vec3i32 &triangle : its.indices) {
          object.mesh.triangles.push_back(triangle.x());
          object.mesh.triangles.push_back(triangle.y());
          object.mesh.triangles.push_back(triangle.z());
        }
        payload->objects.push_back(std::move(object));
      }
    }
  }
  return payload;
}

QVariantMap preflightToSection(const SlicePreflight::Report &report)
{
  QVariantMap section;
  section.insert(QStringLiteral("available"), true);
  section.insert(QStringLiteral("hasBlocking"), report.hasBlocking);
  int errors = 0, warnings = 0, advice = 0, unknown = 0;
  QVariantList findings;
  findings.reserve(report.findings.size());
  for (const SlicePreflight::Finding &finding : report.findings) {
    const char *severity = "unknown";
    switch (finding.severity) {
      case SlicePreflight::Severity::Error: ++errors; severity = "error"; break;
      case SlicePreflight::Severity::Warning: ++warnings; severity = "warning"; break;
      case SlicePreflight::Severity::Advice: ++advice; severity = "advice"; break;
      case SlicePreflight::Severity::Unknown: ++unknown; severity = "unknown"; break;
    }
    QVariantList metrics;
    metrics.reserve(finding.metrics.size());
    for (const auto &metric : finding.metrics) {
      metrics.append(QVariantMap{
          {QStringLiteral("name"), QString::fromLatin1(metric.first)},
          {QStringLiteral("value"), metric.second}});
    }
    findings.append(QVariantMap{
        {QStringLiteral("id"), QString::fromLatin1(finding.id)},
        {QStringLiteral("severity"), QLatin1String(severity)},
        {QStringLiteral("summary"), QString::fromStdString(finding.summary)},
        {QStringLiteral("detail"), QString::fromStdString(finding.detail)},
        {QStringLiteral("metrics"), metrics}});
  }
  section.insert(QStringLiteral("findings"), findings);
  section.insert(QStringLiteral("findingTotal"), int(report.findings.size()));
  section.insert(QStringLiteral("errorCount"), errors);
  section.insert(QStringLiteral("warningCount"), warnings);
  section.insert(QStringLiteral("adviceCount"), advice);
  section.insert(QStringLiteral("unknownCount"), unknown);
  return section;
}

QVariantMap auditToSection(const Doctor::GCodeProcessAuditReport &report,
                           quint64 resultId, const QString &gcodePath)
{
  QVariantMap section;
  section.insert(QStringLiteral("available"), true);
  section.insert(QStringLiteral("resultId"),
                 resultId ? QString::number(resultId) : QString());
  section.insert(QStringLiteral("gcodePath"), gcodePath);
  section.insert(QStringLiteral("layerCount"), report.layerCount);
  section.insert(QStringLiteral("toolCount"), report.tools.size());
  section.insert(QStringLiteral("totalExtrusionMm"), report.totalExtrusionMm);
  int violations = 0, pending = 0, warnings = 0, infos = 0;
  QVariantList findings;
  // Deterministic cap: the report order is (line, category, code, tool); the
  // card shows the head and the total. Nothing is dropped from the module's
  // own stored report — only the card section is bounded.
  constexpr int kMaxCardFindings = 64;
  findings.reserve(qMin<int>(report.findings.size(), kMaxCardFindings));
  for (const Doctor::AuditFinding &finding : report.findings) {
    const char *severity = "info";
    switch (finding.severity) {
      case Doctor::AuditSeverity::Violation: ++violations; severity = "violation"; break;
      case Doctor::AuditSeverity::PendingVerification:
        ++pending; severity = "pending"; break;
      case Doctor::AuditSeverity::Warning: ++warnings; severity = "warning"; break;
      case Doctor::AuditSeverity::Info: ++infos; severity = "info"; break;
    }
    if (findings.size() >= kMaxCardFindings)
      continue; // counts above still cover every finding
    findings.append(QVariantMap{
        {QStringLiteral("code"), finding.code},
        {QStringLiteral("severity"), QLatin1String(severity)},
        {QStringLiteral("line"), finding.line},
        {QStringLiteral("tool"), finding.tool},
        {QStringLiteral("layer"), finding.layer},
        {QStringLiteral("message"), finding.message}});
  }
  section.insert(QStringLiteral("findings"), findings);
  section.insert(QStringLiteral("findingTotal"), int(report.findings.size()));
  section.insert(QStringLiteral("violationCount"), violations);
  section.insert(QStringLiteral("pendingCount"), pending);
  section.insert(QStringLiteral("warningCount"), warnings);
  section.insert(QStringLiteral("infoCount"), infos);
  return section;
}

// Compact, agent-facing summary of both sections (the "ask AI" seed). The
// agent can dig deeper through its own read-only tools; this stays small.
QString buildAiPromptSeed(const QVariantMap &before, const QVariantMap &after,
                          const QString &plateLabel)
{
  QString prompt =
      QStringLiteral("请分析当前打印盘的切片医生 Before/After 报告并给出调整建议；"
                     "不要自动修改参数，参数调整必须经切片医生确认卡执行。\n");
  prompt += QStringLiteral("打印盘：%1\n").arg(
      plateLabel.isEmpty() ? QStringLiteral("当前盘") : plateLabel);
  if (!before.isEmpty()) {
    prompt += QStringLiteral("【切前体检】错误 %1 / 警告 %2 / 建议 %3 / 待确认 %4 项\n")
                  .arg(before.value(QStringLiteral("errorCount")).toInt())
                  .arg(before.value(QStringLiteral("warningCount")).toInt())
                  .arg(before.value(QStringLiteral("adviceCount")).toInt())
                  .arg(before.value(QStringLiteral("unknownCount")).toInt());
    const QVariantList findings =
        before.value(QStringLiteral("findings")).toList();
    int shown = 0;
    for (const QVariant &f : findings) {
      if (shown++ >= 12) {
        prompt += QStringLiteral("…（其余 %1 项略）\n")
                      .arg(before.value(QStringLiteral("findingTotal")).toInt()
                           - shown + 1);
        break;
      }
      const QVariantMap finding = f.toMap();
      prompt += QStringLiteral("  * [%1] %2: %3\n")
                    .arg(finding.value(QStringLiteral("severity")).toString(),
                         finding.value(QStringLiteral("id")).toString(),
                         finding.value(QStringLiteral("summary")).toString());
    }
  } else {
    prompt += QStringLiteral("【切前体检】未执行\n");
  }
  if (!after.isEmpty()) {
    prompt += QStringLiteral("【切后审计】违规 %1 / 待核实 %2 / 警告 %3；共 %4 层\n")
                  .arg(after.value(QStringLiteral("violationCount")).toInt())
                  .arg(after.value(QStringLiteral("pendingCount")).toInt())
                  .arg(after.value(QStringLiteral("warningCount")).toInt())
                  .arg(after.value(QStringLiteral("layerCount")).toInt());
    const QVariantList findings =
        after.value(QStringLiteral("findings")).toList();
    int shown = 0;
    for (const QVariant &f : findings) {
      if (shown++ >= 12) {
        prompt += QStringLiteral("…（其余 %1 项略）\n")
                      .arg(after.value(QStringLiteral("findingTotal")).toInt()
                           - shown + 1);
        break;
      }
      const QVariantMap finding = f.toMap();
      prompt += QStringLiteral("  * [%1] %2 (L%3): %4\n")
                    .arg(finding.value(QStringLiteral("severity")).toString(),
                         finding.value(QStringLiteral("code")).toString(),
                         finding.value(QStringLiteral("line")).toString(),
                         finding.value(QStringLiteral("message")).toString());
    }
  } else {
    prompt += QStringLiteral("【切后审计】未执行\n");
  }
  return prompt;
}

Doctor::MachineFlavor flavorFromConfig(const QString &value)
{
  const QString v = value.trimmed().toLower();
  if (v.contains(QLatin1String("klipper")))
    return Doctor::MachineFlavor::Klipper;
  if (v.contains(QLatin1String("bambu")))
    return Doctor::MachineFlavor::Bambu;
  if (v.contains(QLatin1String("reprap")) || v.contains(QLatin1String("rep_rap")))
    return Doctor::MachineFlavor::RepRapFirmware;
  if (v.contains(QLatin1String("repetier")))
    return Doctor::MachineFlavor::Repetier;
  if (v.contains(QLatin1String("marlin")))
    return Doctor::MachineFlavor::Marlin;
  return Doctor::MachineFlavor::Unknown;
}

AuditPayload buildAuditPayload(ProjectService &project, ConfigViewModel &config,
                               int plateIndex, const QString &gcodePath,
                               quint64 resultId)
{
  AuditPayload payload;
  payload.plateIndex = plateIndex;
  payload.resultId = resultId;
  payload.gcodePath = gcodePath;

  const Slic3r::DynamicPrintConfig resolved = SliceService::makeResolvedPlateConfig(
      config.mergedConfigValues(), project.plateDynamicConfig(plateIndex));

  Doctor::MachineCapabilities machine;
  // gcode_flavor via serialize() (avoids depending on the enum option type);
  // an unknown flavor keeps the audit's judgment honestly disabled.
  if (const Slic3r::ConfigOption *flavor = resolved.option("gcode_flavor");
      flavor && !flavor->is_nil())
    machine.flavor =
        flavorFromConfig(QString::fromStdString(flavor->serialize()));
  // toolCount / hotendMaxTemperature stay unknown (no honest engine key);
  // the audit then reports statistics + PendingVerification instead of
  // guessing judgments — its documented contract.
  if (const auto *poly =
          engineOption<Slic3r::ConfigOptionPoints>(resolved, "printable_area");
      poly && !poly->values.empty()) {
    double minX = 0, minY = 0, maxX = 0, maxY = 0;
    bool first = true;
    for (const Slic3r::Vec2d &p : poly->values) {
      if (first) {
        minX = maxX = p.x();
        minY = maxY = p.y();
        first = false;
      } else {
        minX = qMin(minX, p.x());
        maxX = qMax(maxX, p.x());
        minY = qMin(minY, p.y());
        maxY = qMax(maxY, p.y());
      }
    }
    machine.hasPrintableArea = true;
    machine.bedMinX = minX;
    machine.bedMinY = minY;
    machine.bedMaxX = maxX;
    machine.bedMaxY = maxY;
  }
  if (const auto *h =
          engineOption<Slic3r::ConfigOptionFloat>(resolved, "printable_height");
      h && !h->is_nil())
    machine.printableHeight = h->value;
  payload.options.machine = machine;

  // Per-slot material snapshots (index-aligned engine vectors; a slot with
  // no entry keeps the audit's judgment disabled for that slot).
  const std::vector<double> tempLow =
      engineOption<Slic3r::ConfigOptionFloats>(resolved,
                                               "nozzle_temperature_range_low")
          ? engineOption<Slic3r::ConfigOptionFloats>(resolved,
                                                     "nozzle_temperature_range_low")
                ->values
          : std::vector<double>{};
  const std::vector<double> tempHigh =
      engineOption<Slic3r::ConfigOptionFloats>(resolved,
                                               "nozzle_temperature_range_high")
          ? engineOption<Slic3r::ConfigOptionFloats>(resolved,
                                                     "nozzle_temperature_range_high")
                ->values
          : std::vector<double>{};
  const std::vector<double> pa =
      engineOption<Slic3r::ConfigOptionFloats>(resolved, "pressure_advance")
          ? engineOption<Slic3r::ConfigOptionFloats>(resolved,
                                                     "pressure_advance")
                ->values
          : std::vector<double>{};
  const std::vector<unsigned char> paEnabled =
      engineOption<Slic3r::ConfigOptionBools>(resolved,
                                              "enable_pressure_advance")
          ? engineOption<Slic3r::ConfigOptionBools>(resolved,
                                                    "enable_pressure_advance")
                ->values
          : std::vector<unsigned char>{};
  QStringList filamentTypes;
  if (const auto *types =
          engineOption<Slic3r::ConfigOptionStrings>(resolved, "filament_type");
      types && !types->values.empty()) {
    for (const std::string &t : types->values)
      filamentTypes.append(QString::fromStdString(t));
  }

  const int slotCount = std::max({int(tempLow.size()), int(tempHigh.size()),
                                  int(pa.size()), int(paEnabled.size()),
                                  int(filamentTypes.size())});
  payload.options.materials.reserve(slotCount);
  for (int slot = 0; slot < slotCount; ++slot) {
    Doctor::ToolMaterialData material;
    material.tool = slot;
    if (slot < filamentTypes.size())
      material.materialName = filamentTypes.at(slot);
    if (slot < int(tempLow.size()) && slot < int(tempHigh.size())) {
      material.hasTemperatureRange = true;
      material.temperatureMin = tempLow[size_t(slot)];
      material.temperatureMax = tempHigh[size_t(slot)];
    }
    if (slot < int(paEnabled.size()) && slot < int(pa.size())
        && paEnabled[size_t(slot)]) {
      material.hasPressureAdvance = true;
      material.pressureAdvance = pa[size_t(slot)];
    }
    payload.options.materials.append(material);
  }
  return payload;
}

} // namespace

SliceDoctorController *SliceDoctorController::attach(
    SliceService *slice, ProjectService *project, ConfigViewModel *config,
    AiViewModel *aiViewModel, QObject *parent)
{
  if (!slice || !project || !config || !aiViewModel)
    return nullptr;
  return new SliceDoctorController(slice, project, config, aiViewModel,
                                   parent);
}

SliceDoctorController::SliceDoctorController(SliceService *slice,
                                             ProjectService *project,
                                             ConfigViewModel *config,
                                             AiViewModel *aiViewModel,
                                             QObject *parent)
    : QObject(parent),
      m_slice(slice),
      m_project(project),
      m_config(config),
      m_ai(aiViewModel)
{
  // 切前: the snapshot+preflight runs as an advisory background stage
  // alongside the slice worker; it never gates the job.
  connect(m_slice, &SliceService::slicingChanged, this, [this] {
    if (!m_slice->slicing())
      return;
    startPreflight(m_project->currentPlateIndex(), PreflightSource::SliceStart);
  });
  // 切后: audit the produced G-code (read-only, worker thread). Publishing
  // the audit card never blocks export or preview of the same result.
  connect(m_slice, &SliceService::plateSliceCompleted, this,
          [this](int plateIndex, const QString &gcodePath) {
            const quint64 resultId = m_slice->plateResultId(plateIndex);
            if (gcodePath.isEmpty() || resultId == 0)
              return;
            startAudit(plateIndex, gcodePath, resultId);
            // 多盘按本次任务盘口: a job plate without a fresh pre-slice
            // section (e.g. a batch plate other than the current one) gets
            // its health check backfilled so the combined card carries a
            // real before/after pair. The section records its capture
            // signature/fingerprint; edits since the slice start surface
            // through the staleness marks, and the payload labels the
            // backfill honestly.
            StoredReport &report = m_reports[plateIndex];
            const quint64 liveSignature =
                plateIndex == m_project->currentPlateIndex()
                    ? m_project->currentPlateGeometrySignature()
                    : 0;
            const bool beforeFresh =
                !report.before.isEmpty()
                && report.before.value(QStringLiteral("geometrySignature"))
                       .toString().toULongLong() == liveSignature;
            if (!beforeFresh)
              startPreflight(plateIndex, PreflightSource::Backfill);
          });
  // A failed slice records its note for the open cycle: the pre-slice
  // findings usually explain the failure, so once the preflight lands the
  // before-only card publishes with the note (a failed plate has no result
  // and therefore no audit to wait for).
  connect(m_slice, &SliceService::plateSliceFailed, this,
          [this](int plateIndex, const QString &message) {
            StoredReport &report = m_reports[plateIndex];
            if (report.published || report.manualPublished)
              return;
            report.failureNote = message;
            if (!report.before.isEmpty()) {
              report.published = true;
              publishCard(plateIndex, QStringLiteral("slice_start"), message);
              report.failureNote = QString();
            }
          });
  // 报告过期: a USER/project-initiated result wipe (idle) drops every stored
  // report and invalidates in-flight worker completions through the epoch.
  // SliceService's OWN begin/finish clears are skipped: beginSlice emits
  // sliceResultCleared right after slicingChanged (mid-cycle), and dropping
  // then would kill the cycle's pre-slice section and the reuse cache.
  connect(m_slice, &SliceService::sliceResultCleared, this, [this] {
    if (m_slice->slicing())
      return; // 普通切片开场的 clear 属于周期内信号，不得误清本周期报告
    resetForStructuralChange();
  });
  // 工程身份兜底：打开/替换工程会走 idle clearResults（上面已覆盖），但
  // 结构性生命周期信号这里再兜一层，保证任何到达顺序下报告都不跨工程
  // 残留、在途结果一并失效。
  connect(m_project, &ProjectService::loadFinished, this, [this](bool success) {
    Q_UNUSED(success);
    resetForStructuralChange();
  });
}

void SliceDoctorController::resetForStructuralChange()
{
  ++m_epoch;
  m_reports.clear();
  m_preflightInFlight.clear();
  m_auditInFlight.clear();
  // 存储同清：控制器缓存只是协调面，用户可见的报告队列在
  // AiViewModel 自持的 SliceDoctorViewModel 里；漏清即跨工程残留。
  if (m_ai)
    m_ai->resetSliceDoctorReports();
}

SliceDoctorController::~SliceDoctorController() = default;

void SliceDoctorController::startSliceStartPreflightForTest(int plateIndex)
{
  startPreflight(plateIndex, PreflightSource::SliceStart);
}

bool SliceDoctorController::runPreflightNow(int plateIndex)
{
  if (!m_ai || m_slice->slicing())
    return false;
  if (plateIndex < 0 || plateIndex >= m_project->plateCount())
    return false;
  if (m_project->plateObjectCount(plateIndex) == 0)
    return false;
  startPreflight(plateIndex, PreflightSource::Manual);
  return true;
}

void SliceDoctorController::startPreflight(int plateIndex,
                                           PreflightSource source)
{
  if (!m_ai || m_preflightInFlight.contains(plateIndex))
    return;
  if (plateIndex < 0 || plateIndex >= m_project->plateCount())
    return;
  if (m_project->plateObjectCount(plateIndex) == 0)
    return;

  StoredReport &report = m_reports[plateIndex];
  // Re-slice without edits: reuse the stored pre-slice section (same
  // geometry + config => same deterministic report; no mesh re-conversion).
  // Backfill only runs when the section is missing/stale (its caller checks),
  // Manual always re-runs (explicit user action).
  const bool reusable =
      !report.before.isEmpty() && report.beforeFromSliceStart
      && report.before.value(QStringLiteral("geometrySignature")).toULongLong()
             == (plateIndex == m_project->currentPlateIndex()
                     ? m_project->currentPlateGeometrySignature()
                     : 0)
      && report.before.value(QStringLiteral("configFingerprint"))
             == configFingerprint(SliceService::makeResolvedPlateConfig(
                 m_config->mergedConfigValues(),
                 m_project->plateDynamicConfig(plateIndex)));
  if (reusable && (source == PreflightSource::SliceStart
                   || source == PreflightSource::Backfill))
    return;

  // GUI-thread snapshot (single mesh materialization), then a worker run.
  std::shared_ptr<const PreflightPayload> payload = buildPreflightPayload(
      *m_project, *m_config, *m_slice, plateIndex,
      source == PreflightSource::SliceStart);
  if (payload->objects.empty())
    return; // nothing printable to assess; no card

  // A dispatched preflight opens a new cycle: a failure note from an older,
  // superseded cycle is moot now. A note recorded AFTER this point (the
  // slice failing while this preflight is in flight) survives until the
  // completion publishes it.
  report.failureNote = QString();
  m_preflightInFlight.insert(plateIndex);
  const quint64 epoch = m_epoch;
  const bool fromSliceStart = payload->fromSliceStart;
  const bool backfilled = source == PreflightSource::Backfill;
  const QString sourceLabel =
      source == PreflightSource::SliceStart
          ? QStringLiteral("slice_start")
          : (source == PreflightSource::Backfill ? QStringLiteral("backfill")
                                                 : QStringLiteral("manual"));
  const quint64 signature = payload->geometrySignature;
  const QString fingerprint = payload->configFingerprint;
  const PreflightFn preflightFn = m_preflightFn;

  auto *watcher = new QFutureWatcher<SlicePreflight::Report>(this);
  connect(watcher, &QFutureWatcher<SlicePreflight::Report>::finished, this,
          [this, watcher, plateIndex, epoch, fromSliceStart, backfilled,
           sourceLabel, signature, fingerprint] {
            watcher->deleteLater();
            // A user/project wipe while this was running invalidates the
            // whole cycle: drop without touching any state.
            if (epoch != m_epoch)
              return;
            m_preflightInFlight.remove(plateIndex);
            const SlicePreflight::Report preflight = watcher->result();
            StoredReport &report = m_reports[plateIndex];
            QVariantMap before = preflightToSection(preflight);
            before.insert(QStringLiteral("geometrySignature"),
                          signature ? QString::number(signature) : QString());
            before.insert(QStringLiteral("configFingerprint"), fingerprint);
            before.insert(QStringLiteral("stale"), false);
            before.insert(QStringLiteral("backfilled"), backfilled);
            report.before = before;
            report.beforeFromSliceStart = fromSliceStart;
            if (report.after.isEmpty())
              report.published = false;
            // A stale audit section (superseded resultId) is dropped: the
            // next completion re-audits and republishes.
            if (!report.after.isEmpty()
                && report.resultId != m_slice->plateResultId(plateIndex))
              report.after = QVariantMap();
            const bool auditStored =
                !report.after.isEmpty()
                && report.resultId == m_slice->plateResultId(plateIndex)
                && report.resultId != 0;
            if (auditStored) {
              // Order inversion (audit finished before preflight): publish
              // the combined card now, carrying the cycle's failure note.
              const QString note = report.failureNote;
              report.failureNote = QString();
              report.auditWaiting = false;
              report.published = true;
              publishCard(plateIndex, sourceLabel, note);
            } else if (sourceLabel == QLatin1String("manual")) {
              // Manual entry publishes immediately (独立入口).
              report.manualPublished = true;
              publishCard(plateIndex, QStringLiteral("manual"));
            } else if (!report.failureNote.isEmpty()) {
              // The slice already failed while this preflight was running:
              // nothing else will publish for this cycle — emit the
              // before-only card with the failure note now.
              const QString note = report.failureNote;
              report.failureNote = QString();
              report.published = true;
              publishCard(plateIndex, sourceLabel, note);
            }
            // Otherwise hold: the audit completion (combined) or a later
            // plateSliceFailed (before-only) publishes the cycle's card.
          });
  watcher->setFuture(QtConcurrent::run(
      [payload, preflightFn]() -> SlicePreflight::Report {
        return preflightFn ? preflightFn(payload->objects, payload->config)
                           : SlicePreflight::run(payload->objects,
                                                 payload->config,
                                                 payload->thresholds);
      }));
}

void SliceDoctorController::startAudit(int plateIndex, const QString &gcodePath,
                                       quint64 resultId)
{
  if (!m_ai)
    return;
  StoredReport &report = m_reports[plateIndex];
  // Same resultId already audited: the stored section is still exact.
  if (!report.after.isEmpty() && report.resultId == resultId
      && report.gcodePath == gcodePath)
    return;
  // A NEW result supersedes any in-flight audit of this plate: bump the
  // generation so the old worker's late completion is dropped instead of
  // being discarded wholesale or double-publishing (同盘重切竞态). The new
  // audit starts right away.
  const int generation = ++m_auditGeneration[plateIndex];
  m_auditInFlight.insert(plateIndex);
  report.published = false;
  report.auditWaiting = false;
  report.failureNote = QString(); // a fresh result makes the old note moot

  AuditPayload payload =
      buildAuditPayload(*m_project, *m_config, plateIndex, gcodePath, resultId);
  auto shared = std::make_shared<AuditPayload>(std::move(payload));

  auto *watcher = new QFutureWatcher<Doctor::FileAuditResult>(this);
  connect(watcher, &QFutureWatcher<Doctor::FileAuditResult>::finished, this,
          [this, watcher, plateIndex, generation, shared] {
            watcher->deleteLater();
            if (generation != m_auditGeneration.value(plateIndex))
              return; // superseded by a newer completion for this plate
            m_auditInFlight.remove(plateIndex);
            const Doctor::FileAuditResult audit = watcher->result();
            if (!audit.ok)
              return; // unreadable/missing file: no card, output untouched
            // The result vanished (idle clear / project switch) or was
            // already re-sliced: the audited file no longer belongs to any
            // live result — drop the section instead of publishing it.
            if (m_slice->plateResultId(plateIndex) != shared->resultId)
              return;
            StoredReport &report = m_reports[plateIndex];
            report.after = auditToSection(audit.report, shared->resultId,
                                          shared->gcodePath);
            report.resultId = shared->resultId;
            report.gcodePath = shared->gcodePath;
            if (report.published)
              return; // this cycle already emitted its card
            if (report.before.isEmpty()
                && m_preflightInFlight.contains(plateIndex)) {
              // Hold: the pending preflight publishes the combined card.
              report.auditWaiting = true;
              return;
            }
            report.published = true;
            publishCard(plateIndex, QStringLiteral("audit"),
                        report.failureNote);
            report.failureNote = QString();
          });
  const AuditFn auditFn = m_auditFn;
  watcher->setFuture(QtConcurrent::run(
      [shared, auditFn]() -> Doctor::FileAuditResult {
        return auditFn ? auditFn(shared->gcodePath, shared->options)
                       : Doctor::GCodeProcessAudit::auditGcodeFile(
                             shared->gcodePath, shared->options);
      }));
}

void SliceDoctorController::publishCard(int plateIndex, const QString &source,
                                        const QString &failureNote)
{
  const auto it = m_reports.constFind(plateIndex);
  if (it == m_reports.constEnd() || !m_ai)
    return;
  const StoredReport &report = it.value();
  const QVariantMap &before = report.before;
  const QVariantMap &after = report.after;
  if (before.isEmpty() && after.isEmpty())
    return;

  QVariantMap card;
  card.insert(QStringLiteral("plateIndex"), plateIndex);
  const QStringList plateNames = m_project->plateNames();
  card.insert(QStringLiteral("plateLabel"),
              plateIndex >= 0 && plateIndex < plateNames.size()
                  ? plateNames.at(plateIndex)
                  : QString());
  card.insert(QStringLiteral("source"), source);

  // 报告过期 / 换盘 re-validation at publish time: the audit section is
  // stale when its resultId is no longer the plate's live result; the
  // pre-slice section is stale when the plate switched away, geometry or
  // the consumed config moved after capture.
  QVariantMap beforeOut = before;
  if (!before.isEmpty()) {
    const quint64 capturedSignature =
        before.value(QStringLiteral("geometrySignature")).toString().toULongLong();
    const bool plateSwitched = plateIndex != m_project->currentPlateIndex();
    const bool geometryMoved =
        capturedSignature != 0
        && capturedSignature
               != m_project->currentPlateGeometrySignature();
    QString staleReason;
    if (plateSwitched)
      staleReason = tr("已切换到其他打印盘");
    else if (geometryMoved)
      staleReason = tr("几何在体检后已修改");
    else if (before.value(QStringLiteral("configFingerprint")).toString()
                 != configFingerprint(SliceService::makeResolvedPlateConfig(
                     m_config->mergedConfigValues(),
                     m_project->plateDynamicConfig(plateIndex))))
      staleReason = tr("切片参数在体检后已修改");
    beforeOut.insert(QStringLiteral("stale"), !staleReason.isEmpty());
    beforeOut.insert(QStringLiteral("staleReason"), staleReason);
  }
  QVariantMap afterOut = after;
  if (!after.isEmpty()) {
    const bool superseded =
        report.resultId != m_slice->plateResultId(plateIndex);
    afterOut.insert(QStringLiteral("stale"), superseded);
    afterOut.insert(QStringLiteral("staleReason"),
                    superseded ? tr("已有更新的切片结果") : QString());
  }
  card.insert(QStringLiteral("before"), beforeOut);
  card.insert(QStringLiteral("after"), afterOut);
  card.insert(QStringLiteral("failureNote"), failureNote);
  card.insert(QStringLiteral("aiPromptSeed"),
              buildAiPromptSeed(before.isEmpty() ? QVariantMap() : beforeOut,
                                after.isEmpty() ? QVariantMap() : afterOut,
                                card.value(QStringLiteral("plateLabel")).toString()));
  m_ai->publishSliceDoctorReport(card);
  emit reportPublished(plateIndex,
                       card.value(QStringLiteral("reportId")).toString());
}

} // namespace OWzx
