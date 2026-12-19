#pragma once

#include <QString>
#include <QVector>
#include <QPair>

namespace OWzx
{
namespace Doctor
{

// GCodeProcessAudit — independent, deterministic post-slice audit of a
// produced G-code stream (OWzx doctor module; nothing here slices, writes,
// talks to a device or touches the GUI).
//
// Scope (per the doctor task brief):
//   * per-tool tracking of pressure advance, hotend temperature and tool
//     changes across Marlin / Klipper / Bambu / RepRapFirmware / Repetier
//     command shapes (see upstream GCodeWriter.cpp:595-633 set_pressure_advance
//     and :799 toolchange, pinned at 40c05129);
//   * extrusion / motion state tracking (E-mode, positioning mode, homing,
//     retraction vs wipe vs unretract vs travel classification);
//   * wipe-tower and forbidden-zone coverage (Prime tower TYPE region,
//     WIPE_TOWER_BRIM markers, EXCLUDE_OBJECT_* / M486 labels, printable-area
//     bounds);
//   * per-layer toolpath statistics keyed on the upstream ;LAYER_CHANGE / ;Z:
//     / ;LAYER:<n> comment markers;
//   * deterministic cross-checks against the totals the slicer itself wrote
//     ("; total layers count", "; total filament change", "; filament used
//     [mm]", "; filament:" header list).
//
// Judgment policy (hard requirements from the brief):
//   * Out-of-bounds verdicts (severity Violation) require EXPLICIT data: a
//     caller-provided MachineCapabilities value or ToolMaterialData entry.
//     Without them the audit records statistics and PendingVerification.
//   * Firmware macros (;TYPE:Custom machine g-code blocks, BBL/AMS routing
//     forms, unknown Klipper heater names) are never interpreted; they are
//     reported as PendingVerification so a human (or a later, better-informed
//     pass) can check them.
//   * The audit is strictly read-only: it never rewrites G-code, and findings
//     are diagnostics — nothing in this module blocks an export or slices
//     again. Severity expresses confidence, not enforcement.
//   * Every finding carries the 1-based physical line number of the audited
//     text, and findings are emitted in a deterministic order (line, then
//     category, then code, then tool) so identical input always produces an
//     identical report.
//
// Integration contract (kept deliberately light so the module stays
// independent of SliceService / libslic3r): the main session wires this to
// slice results by passing PlateSliceResult::outputPath to auditGcodeFile()
// (or an in-memory G-code string to auditGcodeText()). MachineCapabilities /
// ToolMaterialData are plain value snapshots taken from the resolved presets
// at slice time; unset fields keep the corresponding judgment disabled.
//
// Messages are developer-facing diagnostic strings in English; the stable
// `code` field is what a UI should key localization on. The module is a pure
// value type (no QObject, no moc) and is safe to run on the slicing worker.

enum class MachineFlavor
{
  Unknown = 0,
  Marlin,
  Klipper,
  Bambu,
  RepRapFirmware,
  Repetier
};

/// Explicit machine capabilities, taken from the resolved printer preset.
/// Every field is optional: -1 / false means "unknown, do not judge".
struct MachineCapabilities
{
  /// G-code flavor the printer firmware speaks. When Unknown, the audit
  /// detects a flavor from markers (informational) and flags ambiguous
  /// bare-form PA routing as PendingVerification instead of judging it.
  MachineFlavor flavor = MachineFlavor::Unknown;
  /// Number of extruders/toolheads the machine physically has. -1 unknown.
  int toolCount = -1;
  /// Machine hotend temperature hard limit (°C). -1 unknown.
  double hotendMaxTemperature = -1;
  /// Printable area rectangle (mm, bed coordinates). hasPrintableArea gates
  /// all bounds judgments; callers with a polygon bed pass its bounding box.
  bool hasPrintableArea = false;
  double bedMinX = 0.0;
  double bedMinY = 0.0;
  double bedMaxX = 0.0;
  double bedMaxY = 0.0;
  /// Printable height (mm). -1 unknown (reserved for Z bounds judgments).
  double printableHeight = -1;
};

/// Explicit per-tool material data, taken from the resolved filament preset
/// for the tool slot. Fields left unset disable the corresponding judgment
/// for that tool.
struct ToolMaterialData
{
  int tool = -1;
  /// Material identity carried through to findings (e.g. "Generic PLA").
  QString materialName;
  /// Filament permissible nozzle range (°C) — upstream
  /// nozzle_temperature_range_low / _high. hasTemperatureRange gates it.
  bool hasTemperatureRange = false;
  double temperatureMin = 0.0;
  double temperatureMax = 0.0;
  /// Configured print nozzle temperature (°C), -1 unknown. Tracked for
  /// reports; not judged against the command stream (preheat windows make
  /// point-in-time comparisons unreliable — see temp policy in the .cpp).
  double targetNozzleTemperature = -1;
  double firstLayerNozzleTemperature = -1;
  /// Configured pressure advance for this slot (enable_pressure_advance
  /// true). hasPressureAdvance gates the value-mismatch warning.
  bool hasPressureAdvance = false;
  double pressureAdvance = 0.0;
};

enum class AuditSeverity
{
  /// Statistics / verified-correct observation.
  Info = 0,
  /// Unknown state: firmware macro, ambiguous routing or missing context.
  /// MUST be checked by a human or better-informed data; never auto-judged.
  PendingVerification = 1,
  /// Suspicious but arguable (standby temperatures, travel outside bounds).
  Warning = 2,
  /// Out-of-bounds verdict grounded in explicit caller-provided data.
  Violation = 3,
};

enum class AuditCategory
{
  PressureAdvance = 0,
  TemperatureAndToolChange,
  ExtrusionMotion,
  Zones,
  Layers,
};

struct AuditFinding
{
  AuditCategory category = AuditCategory::Layers;
  AuditSeverity severity = AuditSeverity::Info;
  /// Stable diagnostic key (e.g. "temp.over-machine-limit"); the UI keys
  /// localization and filtering on this, not on `message`.
  QString code;
  /// 1-based physical line in the audited text (0 = whole-file finding).
  int line = 0;
  /// Tool index the finding applies to, -1 = not tool-specific.
  int tool = -1;
  /// 0-based layer index the finding falls in, -1 = before/outside layers.
  int layer = -1;
  /// Developer-facing English sentence; `code` is the localized-UI key.
  QString message;
};

/// Per-tool summary. Indexed by tool number in the report (`tools[tool]`
/// after `toolIndex(tool)`); tools appear in first-activation order.
struct ToolAuditSummary
{
  int tool = -1;
  int toolchangeCount = 0;
  /// Lines of the T<n> / M1020 / ACTIVATE_EXTRUDER commands selecting this
  /// tool, in file order.
  QVector<int> toolchangeLines;
  /// (line, value) of PA commands routed to this tool, in file order.
  QVector<QPair<int, double>> pressureAdvanceLines;
  /// (line, value °C) of explicit hotend temperature commands for this tool
  /// (M104/M109/M104.1/SET_HEATER_TEMPERATURE, S/R/S0-cooldown included),
  /// in file order.
  QVector<QPair<int, double>> temperatureLines;
  /// Last explicit hotend setpoint (°C); -1 when never set.
  double lastTemperature = -1;
  /// Signed extrusion totals (mm of filament).
  double extrusionMm = 0.0;
  double retractionMm = 0.0;
  /// Line of this tool's first positive-E XY move (0 when it never extruded);
  /// anchors tool-level end-of-file findings.
  int firstExtrusionLine = 0;
  /// Layer index of that first extrusion (-1 before any layer marker).
  int firstExtrusionLayer = -1;
  int extrusionMoves = 0;   ///< positive E delta with XY motion
  int travelMoves = 0;      ///< no E delta, XY motion
  int retractMoves = 0;     ///< negative E delta without XY motion
  int unretractMoves = 0;   ///< positive E delta without XY motion
  int wipeMoves = 0;        ///< negative E delta with XY motion
  int lastLine = 0;         ///< last line this tool was active
  bool extruded = false;    ///< tool produced at least one positive E delta
};

/// Per-layer toolpath statistics keyed on upstream layer markers.
struct LayerAuditSummary
{
  int index = 0;            ///< 0-based layer index as counted/declared
  int line = 0;             ///< line of the layer-change marker
  bool hasZ = false;
  double z = 0.0;           ///< ;Z: value of this layer (mm)
  int moveCount = 0;        ///< G0-G3 commands inside the layer
  double extrusionMm = 0.0; ///< signed positive extrusion, all tools
  /// Positive extrusion per tool index (sized to tools seen in this layer).
  QVector<double> extrusionMmPerTool;
  int tool = -1;            ///< tool active at the end of the layer
};

struct ZoneAuditSummary
{
  // Wipe tower (upstream ;TYPE:Prime tower region + ; WIPE_TOWER_BRIM_*
  // markers, WipeTower2.cpp:2122-2141 / ExtrusionEntity.cpp:713).
  int wipeTowerTypeLines = 0;      ///< ;TYPE:Prime tower occurrences
  int wipeTowerExtrusionMoves = 0; ///< extrusion moves inside the region
  double wipeTowerExtrusionMm = 0.0;
  int wipeTowerBrimMarkers = 0;    ///< WIPE_TOWER_BRIM_START/END markers
  int toolchangesInWipeTower = 0;  ///< tool changes inside the region
  int toolchangesOutsideWipeTower = 0;
  // Forbidden/exclusion labels (Klipper EXCLUDE_OBJECT_*, Marlin M486).
  int exclusionDefines = 0;        ///< EXCLUDE_OBJECT_DEFINE / M486 S<n> first
  int exclusionStarts = 0;
  int exclusionEnds = 0;
  int exclusionUnbalanced = 0;     ///< still-open labels at end of file
  /// Bounding box of all extrusion endpoints observed in absolute
  /// positioning mode. hasExtrusionPosition is false when no absolute
  /// extrusion endpoint was ever seen.
  bool hasExtrusionPosition = false;
  double minExtrusionX = 0.0;
  double maxExtrusionX = 0.0;
  double minExtrusionY = 0.0;
  double maxExtrusionY = 0.0;
};

struct GCodeProcessAuditReport
{
  QVector<AuditFinding> findings;    ///< deterministic order, see header note
  QVector<ToolAuditSummary> tools;   ///< first-activation order
  QVector<LayerAuditSummary> layers; ///< ascending layer index
  ZoneAuditSummary zones;
  int layerCount = 0;
  int toolchangeTotal = 0;
  int totalLines = 0;                ///< physical lines seen (≥ 1 for non-empty)
  int executableLineCount = 0;       ///< lines carrying a command
  double totalExtrusionMm = 0.0;     ///< signed positive extrusion, all tools
  double totalRetractionMm = 0.0;
  /// Flavor the audit detected from markers/config comment (informational;
  /// does not override MachineCapabilities::flavor for judgments).
  MachineFlavor detectedFlavor = MachineFlavor::Unknown;

  // Upstream-written totals parsed from the file itself (footer/header
  // comments). -1 / empty when the file does not carry them. These mirror
  // what the slicer declared so the UI can compare against the audited
  // numbers above; the audit itself never rewrites or reconciles them.
  int annotatedLayerCount = -1;          ///< "; total layers count = N"
  int annotatedHeaderLayerNumber = -1;   ///< "; total layer number: N"
  int annotatedFilamentChangeCount = -1; ///< "; total filament change = N"
  /// "; filament used [mm] = a, b, ..." (per slot, in file order).
  QVector<double> annotatedFilamentUsedMm;
  /// "; filament: 1,2" header list (1-based slot numbers as written).
  QVector<int> annotatedHeaderFilaments;
};

struct AuditOptions
{
  MachineCapabilities machine;
  /// Per-tool material snapshots; matched to tools by ToolMaterialData::tool.
  QVector<ToolMaterialData> materials;
};

/// Result of auditing a file from disk. `ok` is false when the file could not
/// be opened or read; `error` then carries the reason. The file is opened
/// read-only and never modified.
struct FileAuditResult
{
  bool ok = false;
  QString error;
  GCodeProcessAuditReport report;
};

class GCodeProcessAudit
{
public:
  /// Audits a G-code text in memory. Deterministic: the same input always
  /// yields the same report. Read-only with respect to all inputs.
  static GCodeProcessAuditReport auditGcodeText(const QString &gcode,
                                                const AuditOptions &options);

  /// Convenience overload with no capability/material judgments enabled
  /// (statistics + PendingVerification findings only).
  static GCodeProcessAuditReport auditGcodeText(const QString &gcode);

  /// Reads `gcodePath` (open mode Read-only) and audits its UTF-8 content.
  /// Never writes to the file; on failure returns ok=false with `error`.
  static FileAuditResult auditGcodeFile(const QString &gcodePath,
                                        const AuditOptions &options);

  /// Read-only convenience overload.
  static FileAuditResult auditGcodeFile(const QString &gcodePath);

  /// Index of `tool` in report.tools, or -1 when the tool never appeared.
  static int toolIndex(const GCodeProcessAuditReport &report, int tool);
};

} // namespace Doctor
} // namespace OWzx
