#include "core/services/doctor/GCodeProcessAudit.h"

#include <QFile>
#include <QHash>

#include <algorithm>
#include <cmath>

namespace OWzx
{
namespace Doctor
{

namespace
{

constexpr double kEpsilon = 1e-9;

// Known Klipper/RRF bulk commands the audit understands well enough to keep
// silent about. Everything else that is not a G/M/T-numbered command is
// treated as a firmware macro (PendingVerification macro.custom-block).
bool isKnownBulkCommand(const QString &cmd)
{
  static const char *kKnown[] = {
    "SET_PRESSURE_ADVANCE", "SET_PRESSURE_ADVANCE_EXTRUSION",
    "SET_HEATER_TEMPERATURE", "SET_VELOCITY_LIMIT", "SET_INPUT_SHAPING",
    "SET_SKEW", "SET_GCODE_OFFSET", "SET_FILAMENT_WIDTH_SENSOR",
    "ACTIVATE_EXTRUDER", "ACTIVATE_NOZZLE", "DEACTIVATE_NOZZLE",
    "EXCLUDE_OBJECT_DEFINE", "EXCLUDE_OBJECT_START", "EXCLUDE_OBJECT_END",
    "EXCLUDE_OBJECT_GET", "EXCLUDE_OBJECT_MOVE", "EXCLUDE_OBJECT_FIND",
    "RESTORE_GCODE_STATE", "SAVE_GCODE_STATE", "TURN_OFF_HEATERS",
    "SET_STEPPER_ENABLE", "RESPOND", "M117",
  };
  for (const char *known : kKnown)
    if (cmd == QLatin1String(known))
      return true;
  return false;
}

/// "extruder" -> 0, "extruder12" -> 12, anything else -> -1.
int extruderNameToTool(const QString &name)
{
  if (name == QLatin1String("extruder"))
    return 0;
  const QString prefix = QStringLiteral("extruder");
  if (name.size() > prefix.size() && name.startsWith(prefix)) {
    bool ok = false;
    const int tool = name.mid(prefix.size()).toInt(&ok);
    if (ok && tool >= 0)
      return tool;
  }
  return -1;
}

bool isNumberedCommand(const QString &cmd)
{
  if (cmd.size() < 2 || (cmd.front() != QLatin1Char('G') && cmd.front() != QLatin1Char('M') && cmd.front() != QLatin1Char('T')))
    return false;
  for (qsizetype i = 1; i < cmd.size(); ++i)
    if (!cmd.at(i).isDigit())
      return false;
  return true;
}

/// Bare `T<n>` tool selection (GCodeWriter::toolchange_prefix + filament id).
bool isToolSelectCommand(const QString &cmd)
{
  if (cmd.size() < 2 || cmd.front() != QLatin1Char('T'))
    return false;
  for (qsizetype i = 1; i < cmd.size(); ++i)
    if (!cmd.at(i).isDigit())
      return false;
  return true;
}

struct LineParams
{
  /// RepRap-style single-letter params: 'X' -> 98.406 (parsed value).
  QHash<QChar, double> letterParams;
  /// Letter params present without a numeric value (e.g. "G28 X0" keeps X=0;
  /// "G28" alone has none). Distinct set so presence survives value 0.
  QHash<QChar, bool> letterPresent;
  /// key=value bulk params (Klipper style), keys upper-cased.
  QHash<QString, QString> kvParams;
};

/// Parses the parameter tail of a command line. Returns false when any token
/// looks like a value-carrying parameter but its number is malformed; every
/// other parameter is still collected so one bad word does not blind the
/// rest of the line.
bool parseLineParams(const QString &tail, LineParams &out, QString &badToken)
{
  static const QChar kSpace = QLatin1Char(' ');
  bool malformed = false;
  qsizetype start = 0;
  const qsizetype size = tail.size();
  while (start <= size) {
    qsizetype end = tail.indexOf(kSpace, start);
    if (end < 0)
      end = size;
    if (end > start) {
      const QStringView token(tail.constData() + start, end - start);
      const qsizetype eq = token.indexOf(QLatin1Char('='));
      if (eq > 0) {
        out.kvParams.insert(token.left(eq).toString().toUpper(),
                            token.mid(eq + 1).toString());
      } else if (!token.isEmpty()) {
        const QChar letter = token.front().toUpper();
        if (letter.isLetter()) {
          const QStringView value = token.mid(1);
          out.letterPresent.insert(letter, true);
          if (!value.isEmpty()) {
            bool ok = false;
            const double number = value.toDouble(&ok);
            if (!ok) {
              if (badToken.isEmpty())
                badToken = token.toString();
              malformed = true;
              out.letterPresent.remove(letter);
            } else {
              out.letterParams.insert(letter, number);
            }
          }
        }
        // Non-letter tokens after the command (rare checksum remnants) are
        // ignored: the audit never invents structure it cannot verify.
      }
    }
    start = end + 1;
  }
  return !malformed;
}

QString flavorName(MachineFlavor flavor)
{
  switch (flavor) {
  case MachineFlavor::Marlin: return QStringLiteral("Marlin");
  case MachineFlavor::Klipper: return QStringLiteral("Klipper");
  case MachineFlavor::Bambu: return QStringLiteral("Bambu");
  case MachineFlavor::RepRapFirmware: return QStringLiteral("RepRapFirmware");
  case MachineFlavor::Repetier: return QStringLiteral("Repetier");
  case MachineFlavor::Unknown: break;
  }
  return QStringLiteral("unknown");
}

MachineFlavor flavorFromConfigValue(const QString &value)
{
  const QString v = value.trimmed().toLower();
  if (v == QLatin1String("klipper")) return MachineFlavor::Klipper;
  if (v == QLatin1String("marlin") || v == QLatin1String("marlin2")
      || v == QLatin1String("marlin-2"))
    return MachineFlavor::Marlin;
  if (v == QLatin1String("bambu") || v == QLatin1String("marlin-bbl"))
    return MachineFlavor::Bambu;
  if (v == QLatin1String("reprap") || v == QLatin1String("reprapfirmware")
      || v == QLatin1String("reprap_sprinter"))
    return MachineFlavor::RepRapFirmware;
  if (v == QLatin1String("repetier") || v == QLatin1String("sprinter"))
    return MachineFlavor::Repetier;
  return MachineFlavor::Unknown;
}

/// Sorted number formatting (always C locale: QString::number uses '.').
QString num(double value)
{
  return QString::number(value, 'f', 3);
}

class AuditPass
{
public:
  AuditPass(const QString &text, const AuditOptions &options)
    : m_text(text), m_options(options)
  {
    for (const ToolMaterialData &material : options.materials) {
      if (material.tool >= 0)
        m_materialByTool.insert(material.tool, material);
    }
  }

  GCodeProcessAuditReport run()
  {
    scanLines();
    finishFile();
    sortFindings();
    return std::move(m_report);
  }

private:
  // ── scan state ──────────────────────────────────────────────────────────
  const QString &m_text;
  AuditOptions m_options;
  GCodeProcessAuditReport m_report;
  QHash<int, ToolMaterialData> m_materialByTool;

  int m_activeTool = -1;          // unknown until the first tool selection
  bool m_seenAnyTool = false;
  bool m_eModeRelative = false;
  bool m_eModeKnown = false;
  bool m_positioningRelative = false;
  bool m_homed = false;
  double m_ePosition = 0.0;       // absolute-E cursor (assumed 0 before G92)
  bool m_hasX = false;
  bool m_hasY = false;
  bool m_hasZ = false;
  double m_x = 0.0;
  double m_y = 0.0;
  double m_z = 0.0;
  int m_layerIndex = -1;
  bool m_inWipeTower = false;
  int m_openExclusions = 0;
  bool m_exclusionUnbalanceReported = false;
  MachineFlavor m_detectedFlavor = MachineFlavor::Unknown;
  bool m_detectedFlavorSet = false;   // first config comment wins
  QHash<QString, bool> m_macroReported; // one finding per unknown command name
  QHash<int, bool> m_cooldownViolationReported;
  bool m_eModePendingReported = false;
  bool m_homePendingReported = false;
  bool m_barePaPendingReported = false;
  bool m_toolPendingReported = false;
  int m_footerFilamentChangeLine = -1;
  int m_footerLayerCountLine = -1;
  int m_headerLayerNumberLine = -1;
  int m_headerFilamentsLine = -1;
  double m_prevLayerZ = 0.0;
  bool m_hasPrevLayerZ = false;
  int m_bedTemperatureLines = 0;
  int m_lastBedTemperatureLine = -1;
  double m_lastBedTemperature = -1.0;

  // ── helpers ─────────────────────────────────────────────────────────────
  ToolAuditSummary &ensureTool(int tool)
  {
    if (tool < 0)
      tool = 0; // defensive; callers guard negative indices upstream
    while (m_report.tools.size() <= tool) {
      ToolAuditSummary placeholder;
      placeholder.tool = static_cast<int>(m_report.tools.size());
      m_report.tools.append(placeholder);
    }
    return m_report.tools[tool];
  }

  const ToolMaterialData *materialFor(int tool) const
  {
    return m_materialByTool.contains(tool)
               ? &*m_materialByTool.constFind(tool)
               : nullptr;
  }

  void addFinding(AuditCategory category, AuditSeverity severity,
                  const QString &code, int line, int tool,
                  const QString &message, int layerOverride = -2)
  {
    AuditFinding finding;
    finding.category = category;
    finding.severity = severity;
    finding.code = code;
    finding.line = line;
    finding.tool = tool;
    // -2 = inherit the scan position; explicit layer findings pass their own.
    finding.layer = layerOverride == -2 ? m_layerIndex : layerOverride;
    finding.message = message;
    m_report.findings.append(finding);
  }

  /// Grows m_report.layers so index `index` exists, marking newly created
  /// entries with `line`. Returns the current layer reference.
  LayerAuditSummary &layerAt(int index, int line)
  {
    while (m_report.layers.size() <= index) {
      LayerAuditSummary layer;
      layer.index = static_cast<int>(m_report.layers.size());
      layer.line = line;
      m_report.layers.append(layer);
    }
    return m_report.layers[index];
  }

  /// Sets the active tool as of the end of the current layer, so the summary
  /// reports the tool that actually finished the layer rather than the tool
  /// that happened to be selected when the marker was written.
  void finalizeCurrentLayerTool()
  {
    if (m_layerIndex >= 0 && m_layerIndex < m_report.layers.size())
      m_report.layers[m_layerIndex].tool = m_activeTool;
  }

  void scanLines()
  {
    static const QChar kCR = QLatin1Char('\r');
    static const QChar kLF = QLatin1Char('\n');

    const qsizetype size = m_text.size();
    if (size == 0)
      return;
    int lineNumber = 0;
    qsizetype start = 0;
    while (true) {
      qsizetype end = m_text.indexOf(kLF, start);
      if (end < 0)
        end = size;
      ++lineNumber;
      const qsizetype length = end - start;
      if (length > 0) {
        QStringView view(m_text.constData() + start, length);
        if (!view.isEmpty() && view.back() == kCR)
          view = view.left(view.size() - 1);
        if (lineNumber == 1 && !view.isEmpty()
            && view.front() == QChar(0xFEFF))
          view = view.mid(1); // UTF-8 BOM stays off the line numbers
        if (!view.isEmpty())
          scanLine(view, lineNumber);
      }
      // A newline on the very last byte terminates the final line; it does
      // not start another (physical line count matches `wc -l` semantics,
      // plus one when the last line is unterminated).
      if (end >= size || end + 1 == size)
        break;
      start = end + 1;
    }
    m_report.totalLines = lineNumber;
  }

  void scanLine(QStringView raw, int line)
  {
    // Split code / comment at the first ';'.
    const qsizetype semi = raw.indexOf(QLatin1Char(';'));
    const QStringView codePart = semi >= 0 ? raw.left(semi) : raw;
    const QStringView comment = semi >= 0 ? raw.mid(semi + 1) : QStringView();

    QString code = codePart.toString();
    if (!code.isEmpty()) {
      // Tabs act as separators too.
      code.replace(QLatin1Char('\t'), QLatin1Char(' '));
    }
    qsizetype firstSpace = code.indexOf(QLatin1Char(' '));
    while (firstSpace == 0) {
      code = code.mid(1);
      firstSpace = code.indexOf(QLatin1Char(' '));
    }
    if (!code.isEmpty()) {
      const QString command = code.left(
                                   firstSpace < 0 ? code.size() : firstSpace)
                                   .toUpper();
      const QString tail = firstSpace < 0 ? QString()
                                          : code.mid(firstSpace + 1);
      m_report.executableLineCount++;
      executeCommand(command, tail, line);
    }
    if (!comment.isEmpty())
      scanComment(comment, line);
  }

  // ── command dispatch ────────────────────────────────────────────────────
  void executeCommand(const QString &command, const QString &tail, int line)
  {
    LineParams params;
    QString badToken;
    if (!parseLineParams(tail, params, badToken)) {
      addFinding(AuditCategory::ExtrusionMotion, AuditSeverity::Warning,
                 QStringLiteral("motion.parameter-unparsable"), line,
                 m_activeTool,
                 QStringLiteral("Malformed numeric parameter '%1'").arg(badToken));
    }

    if (isToolSelectCommand(command)) {
      bool ok = false;
      const int tool = command.mid(1).toInt(&ok);
      if (ok)
        selectTool(tool, line);
      return;
    }

    if (command == QLatin1String("M1020")) { // Bambu toolchange
      noteFlavorMarker(MachineFlavor::Bambu);
      if (params.letterPresent.contains('S')) {
        const double slot = params.letterParams.contains('S')
                                ? params.letterParams.value('S')
                                : 0.0;
        if (std::isfinite(slot))
          selectTool(static_cast<int>(slot), line);
      }
      return;
    }
    if (command == QLatin1String("ACTIVATE_EXTRUDER")) {
      const QString heater = params.kvParams.value(QLatin1String("EXTRUDER"));
      const int tool = heater.isEmpty() ? -1 : extruderNameToTool(heater);
      if (tool >= 0) {
        selectTool(tool, line);
      } else {
        addFinding(AuditCategory::TemperatureAndToolChange,
                   AuditSeverity::PendingVerification,
                   QStringLiteral("macro.unknown-actuator"), line, -1,
                   QStringLiteral("ACTIVATE_EXTRUDER names '%1', which does "
                                  "not map to a numbered extruder; tool "
                                  "state after this line is unverified")
                       .arg(heater.isEmpty() ? QStringLiteral("<missing>")
                                             : heater));
      }
      return;
    }

    if (command == QLatin1String("M104") || command == QLatin1String("M104.1")
        || command == QLatin1String("M109")) {
      hotendTemperature(command, params, line);
      return;
    }
    if (command == QLatin1String("M140") || command == QLatin1String("M190")
        || command == QLatin1String("M141") || command == QLatin1String("M191")) {
      // Bed/chamber: tracked so S values are never mistaken for hotend
      // setpoints; no judgment (no explicit bed capability in the model).
      m_bedTemperatureLines++;
      m_lastBedTemperatureLine = line;
      if (params.letterParams.contains('S'))
        m_lastBedTemperature = params.letterParams.value('S');
      return;
    }
    if (command == QLatin1String("M568")) { // RepRapFirmware hotend
      int tool = m_activeTool;
      if (params.letterParams.contains('D'))
        tool = static_cast<int>(params.letterParams.value('D'));
      else if (params.letterParams.contains('P'))
        tool = static_cast<int>(params.letterParams.value('P'));
      const double target = params.letterParams.contains('S')
                                ? params.letterParams.value('S')
                                : -1.0;
      if (target >= 0.0)
        recordHotendTemperature(tool, target, line);
      return;
    }
    if (command == QLatin1String("SET_HEATER_TEMPERATURE")) {
      const QString heater = params.kvParams.value(QLatin1String("HEATER"));
      const double target = params.kvParams.contains(QLatin1String("TARGET"))
                                ? params.kvParams.value(QLatin1String("TARGET")).toDouble()
                                : -1.0;
      const int tool = extruderNameToTool(heater);
      if (tool >= 0 && std::isfinite(target) && target >= 0.0) {
        recordHotendTemperature(tool, target, line);
      } else if (heater == QLatin1String("heater_bed")
                 || heater.startsWith(QLatin1String("bed"))) {
        m_bedTemperatureLines++;
        m_lastBedTemperatureLine = line;
        m_lastBedTemperature = target;
      } else {
        addFinding(AuditCategory::TemperatureAndToolChange,
                   AuditSeverity::PendingVerification,
                   QStringLiteral("macro.unknown-heater"), line, -1,
                   QStringLiteral("SET_HEATER_TEMPERATURE targets heater "
                                  "'%1', which does not map to a numbered "
                                  "extruder or the bed; the setpoint is "
                                  "unverified")
                       .arg(heater.isEmpty() ? QStringLiteral("<missing>")
                                             : heater));
      }
      return;
    }

    if (command == QLatin1String("SET_PRESSURE_ADVANCE")
        || command == QLatin1String("SET_PRESSURE_ADVANCE_EXTRUSION")) {
      pressureAdvanceKlipper(command, params, line);
      return;
    }
    if (command == QLatin1String("M900")) {
      pressureAdvanceM900(params, line);
      return;
    }
    if (command == QLatin1String("M572")) { // RepRapFirmware PA
      noteFlavorMarker(MachineFlavor::RepRapFirmware);
      const double value = params.letterParams.contains('S')
                               ? params.letterParams.value('S')
                               : -1.0;
      const int tool = params.letterParams.contains('D')
                           ? static_cast<int>(params.letterParams.value('D'))
                           : m_activeTool;
      if (std::isfinite(value) && value >= 0.0)
        recordPressureAdvance(tool, value, line);
      return;
    }
    if (command == QLatin1String("M233")) { // Repetier PA (X quadratic, Y linear)
      noteFlavorMarker(MachineFlavor::Repetier);
      const double value = params.letterParams.contains('Y')
                               ? params.letterParams.value('Y')
                               : (params.letterParams.contains('X')
                                      ? params.letterParams.value('X')
                                      : -1.0);
      if (std::isfinite(value) && value >= 0.0)
        recordPressureAdvance(m_activeTool, value, line);
      return;
    }

    if (command == QLatin1String("G90") || command == QLatin1String("M82")
        || command == QLatin1String("M83") || command == QLatin1String("G91")
        || command == QLatin1String("G92") || command == QLatin1String("G28")) {
      stateCommand(command, params, line);
      return;
    }
    if (command == QLatin1String("G0") || command == QLatin1String("G1")
        || command == QLatin1String("G2") || command == QLatin1String("G3")) {
      motionCommand(params, line);
      return;
    }
    if (command == QLatin1String("EXCLUDE_OBJECT_START")) {
      noteFlavorMarker(MachineFlavor::Klipper);
      m_report.zones.exclusionStarts++;
      m_openExclusions++;
      return;
    }
    if (command == QLatin1String("EXCLUDE_OBJECT_END")) {
      noteFlavorMarker(MachineFlavor::Klipper);
      m_report.zones.exclusionEnds++;
      m_openExclusions--;
      if (m_openExclusions < 0) {
        m_openExclusions = 0;
        reportExclusionUnbalance(line,
                                 QStringLiteral("EXCLUDE_OBJECT_END without "
                                                "a matching START"));
      }
      return;
    }
    if (command == QLatin1String("EXCLUDE_OBJECT_DEFINE")) {
      noteFlavorMarker(MachineFlavor::Klipper);
      m_report.zones.exclusionDefines++;
      return;
    }
    if (command == QLatin1String("M486")) {
      noteFlavorMarker(MachineFlavor::Marlin);
      // Marlin object labels: M486 S<n> opens/resumes label n, M486 S-1
      // cancels (upstream GCode.cpp:7738-7899 object start/end strings).
      const double label = params.letterParams.contains('S')
                               ? params.letterParams.value('S')
                               : -2.0;
      if (label >= 0.0) {
        m_report.zones.exclusionStarts++;
        m_openExclusions++;
      } else if (label == -1.0) {
        m_report.zones.exclusionEnds++;
        m_openExclusions--;
        if (m_openExclusions < 0) {
          m_openExclusions = 0;
          reportExclusionUnbalance(line, QStringLiteral("M486 S-1 without "
                                                        "an open label"));
        }
      }
      return;
    }

    // Unknown commands: numbered firmware commands are trusted (this audit
    // only tracks a subset); named bulk commands outside the known set are
    // firmware macros whose effects cannot be verified here.
    if (!isNumberedCommand(command) && !isKnownBulkCommand(command)) {
      if (!m_macroReported.contains(command)) {
        m_macroReported.insert(command, true);
        addFinding(AuditCategory::TemperatureAndToolChange,
                   AuditSeverity::PendingVerification,
                   QStringLiteral("macro.custom-block"), line, -1,
                   QStringLiteral("'%1' is a firmware macro (custom machine "
                                  "G-code); its temperature, tool and motion "
                                  "effects are unverified and must be "
                                  "checked against the printer's macro "
                                  "definitions")
                       .arg(command));
      }
    }
  }

  void selectTool(int tool, int line)
  {
    if (tool < 0)
      return;
    if (m_options.machine.toolCount >= 0 && tool >= m_options.machine.toolCount) {
      addFinding(AuditCategory::TemperatureAndToolChange,
                 AuditSeverity::Violation, QStringLiteral("tool.out-of-range"),
                 line, tool,
                 QStringLiteral("Tool change to tool %1 exceeds the machine's "
                                "%2 declared toolheads")
                     .arg(tool)
                     .arg(m_options.machine.toolCount));
    }
    m_activeTool = tool;
    ToolAuditSummary &summary = ensureTool(tool);
    summary.toolchangeLines.append(line);
    summary.lastLine = line;
    // The FIRST tool selection of a file is the initial load, not a change;
    // upstream's "; total filament change" footer counts actual switches
    // only, and the cross-check in finishFile compares against that.
    if (m_seenAnyTool) {
      summary.toolchangeCount++;
      m_report.toolchangeTotal++;
      if (m_inWipeTower)
        m_report.zones.toolchangesInWipeTower++;
      else
        m_report.zones.toolchangesOutsideWipeTower++;
    }
    m_seenAnyTool = true;
  }

  void hotendTemperature(const QString &command, const LineParams &params,
                         int line)
  {
    double target = -1.0;
    if (params.letterParams.contains('S'))
      target = params.letterParams.value('S');
    else if (params.letterParams.contains('R'))
      target = params.letterParams.value('R');
    if (target < 0.0)
      return; // query form (M104 without S) — nothing to record

    int tool = m_activeTool;
    if (params.letterParams.contains('T'))
      tool = static_cast<int>(params.letterParams.value('T'));
    else if (params.letterPresent.contains('I')) {
      // BBL/AMS filament-index routing (upstream format_line_M104 emits
      // "M104 S<temp> I<filament>"): slot-to-tool needs AMS state that a
      // G-code file does not carry, so the target tool stays unverified.
      addFinding(AuditCategory::TemperatureAndToolChange,
                 AuditSeverity::PendingVerification,
                 QStringLiteral("temp.bbl-filament-index"), line, -1,
                 QStringLiteral("%1 routes its setpoint by AMS filament "
                                "index '%2'; the target toolhead cannot be "
                                "resolved from the file alone")
                     .arg(command,
                          params.letterParams.contains('I')
                              ? QString::number(params.letterParams.value('I'))
                              : QStringLiteral("?")));
      return;
    }
    if (tool < 0) {
      // No tool selection yet: the RepRap power-on default is extruder 0.
      // With exactly one declared toolhead that is definitive; otherwise the
      // target head is genuinely ambiguous, so record tool 0 and flag once.
      if (m_options.machine.toolCount != 1 && !m_toolPendingReported) {
        m_toolPendingReported = true;
        addFinding(AuditCategory::TemperatureAndToolChange,
                   AuditSeverity::PendingVerification,
                   QStringLiteral("temp.before-tool-selection"), line, -1,
                   QStringLiteral("%1 setpoint %2°C arrives before any tool "
                                  "selection; it is assumed to target tool 0 "
                                  "(RepRap power-on default), which must be "
                                  "confirmed on multi-tool machines")
                       .arg(command, num(target)));
      }
      tool = 0;
    }
    recordHotendTemperature(tool, target, line);
  }

  void recordHotendTemperature(int tool, double target, int line)
  {
    if (m_options.machine.toolCount >= 0 && tool >= m_options.machine.toolCount) {
      addFinding(AuditCategory::TemperatureAndToolChange,
                 AuditSeverity::Violation, QStringLiteral("tool.out-of-range"),
                 line, tool,
                 QStringLiteral("Temperature command targets tool %1 beyond "
                                "the machine's %2 declared toolheads")
                     .arg(tool)
                     .arg(m_options.machine.toolCount));
    }
    ToolAuditSummary &summary = ensureTool(tool);
    summary.temperatureLines.append({line, target});
    summary.lastTemperature = target;
    summary.lastLine = line;

    // S0 is cooldown/standby-off: recorded, never judged against ranges.
    if (target <= 0.0)
      return;

    if (m_options.machine.hotendMaxTemperature >= 0.0
        && target > m_options.machine.hotendMaxTemperature) {
      addFinding(AuditCategory::TemperatureAndToolChange,
                 AuditSeverity::Violation,
                 QStringLiteral("temp.over-machine-limit"), line, tool,
                 QStringLiteral("Hotend setpoint %1°C for tool %2 exceeds the "
                                "machine's %3°C limit")
                     .arg(num(target))
                     .arg(tool)
                     .arg(num(m_options.machine.hotendMaxTemperature)));
    }
    const ToolMaterialData *material = materialFor(tool);
    if (material && material->hasTemperatureRange) {
      if (target > material->temperatureMax) {
        addFinding(AuditCategory::TemperatureAndToolChange,
                   AuditSeverity::Violation, QStringLiteral("temp.over-material-max"),
                   line, tool,
                   QStringLiteral("Hotend setpoint %1°C for tool %2 (%3) is "
                                  "above the material's %4°C maximum")
                       .arg(num(target))
                       .arg(tool)
                       .arg(material->materialName.isEmpty()
                                ? QStringLiteral("tool %1").arg(tool)
                                : material->materialName)
                       .arg(num(material->temperatureMax)));
      } else if (target < material->temperatureMin) {
        // Below the material minimum is normal standby for an idle toolhead;
        // it only becomes suspicious when that tool goes on to extrude (see
        // the extrusion-time check in finishFile), so this stays a warning.
        addFinding(AuditCategory::TemperatureAndToolChange,
                   AuditSeverity::Warning, QStringLiteral("temp.under-material-min"),
                   line, tool,
                   QStringLiteral("Hotend setpoint %1°C for tool %2 (%3) is "
                                  "below the material's %4°C minimum "
                                  "(acceptable only while idle)")
                       .arg(num(target))
                       .arg(tool)
                       .arg(material->materialName.isEmpty()
                                ? QStringLiteral("tool %1").arg(tool)
                                : material->materialName)
                       .arg(num(material->temperatureMin)));
      }
    }
  }

  void pressureAdvanceKlipper(const QString &command, const LineParams &params,
                              int line)
  {
    noteFlavorMarker(MachineFlavor::Klipper);
    double value = -1.0;
    if (params.kvParams.contains(QLatin1String("ADVANCE")))
      value = params.kvParams.value(QLatin1String("ADVANCE")).toDouble();
    else if (params.kvParams.contains(QLatin1String("PARAM")))
      value = params.kvParams.value(QLatin1String("PARAM")).toDouble();
    if (!std::isfinite(value) || value < 0.0) {
      if (!std::isfinite(value)) {
        addFinding(AuditCategory::PressureAdvance, AuditSeverity::Warning,
                   QStringLiteral("pa.value-unparsable"), line, m_activeTool,
                   QStringLiteral("'%1' carries a non-numeric ADVANCE value; "
                                  "it is skipped")
                       .arg(command));
      }
      return;
    }

    int tool = m_activeTool;
    const QString extruder = params.kvParams.value(QLatin1String("EXTRUDER"));
    if (!extruder.isEmpty()) {
      const int named = extruderNameToTool(extruder);
      if (named >= 0) {
        tool = named;
      } else {
        addFinding(AuditCategory::PressureAdvance,
                   AuditSeverity::PendingVerification,
                   QStringLiteral("macro.unknown-actuator"), line, -1,
                   QStringLiteral("%1 names extruder '%2', which does not map "
                                  "to a numbered extruder; the PA target is "
                                  "unverified")
                       .arg(command, extruder));
        return;
      }
    } else if (isBareFormAmbiguous()) {
      reportBarePaRouting(line, command);
    }
    recordPressureAdvance(tool, value, line);
  }

  void pressureAdvanceM900(const LineParams &params, int line)
  {
    const double value = params.letterParams.contains('K')
                             ? params.letterParams.value('K')
                             : -1.0;
    if (!std::isfinite(value) || value < 0.0)
      return;
    int tool = m_activeTool;
    if (params.letterParams.contains('T')) {
      tool = static_cast<int>(params.letterParams.value('T'));
    } else if (isBareFormAmbiguous()) {
      // Marlin legacy bare M900 always touches the active extruder, but on
      // an unknown-flavor multi-tool machine the router is firmware policy.
      reportBarePaRouting(line, QStringLiteral("M900"));
    }
    recordPressureAdvance(tool, value, line);
  }

  /// True when a bare-form (no explicit target) PA command cannot be routed
  /// deterministically: multi-tool machine, flavor not declared by the caller
  /// and not detectable from the file.
  bool isBareFormAmbiguous() const
  {
    if (m_options.machine.flavor != MachineFlavor::Unknown)
      return false;
    if (m_detectedFlavor != MachineFlavor::Unknown)
      return false;
    const int distinctTools = m_report.tools.size();
    const int declared = m_options.machine.toolCount;
    return declared < 0 ? distinctTools > 1 : declared > 1;
  }

  void reportBarePaRouting(int line, const QString &command)
  {
    if (m_barePaPendingReported)
      return;
    m_barePaPendingReported = true;
    addFinding(AuditCategory::PressureAdvance, AuditSeverity::PendingVerification,
               QStringLiteral("pa.routing-ambiguous"), line, m_activeTool,
               QStringLiteral("Bare '%1' (no explicit tool/extruder target) on "
                              "a multi-tool file of unknown firmware flavor; "
                              "which toolhead receives the value is firmware "
                              "policy and must be checked")
                   .arg(command));
  }

  void recordPressureAdvance(int tool, double value, int line)
  {
    if (tool < 0)
      return;
    if (m_options.machine.toolCount >= 0 && tool >= m_options.machine.toolCount) {
      addFinding(AuditCategory::PressureAdvance, AuditSeverity::Violation,
                 QStringLiteral("pa.tool-out-of-range"), line, tool,
                 QStringLiteral("Pressure advance for extruder %1 exceeds the "
                                "machine's %2 declared toolheads")
                     .arg(tool)
                     .arg(m_options.machine.toolCount));
    }
    ToolAuditSummary &summary = ensureTool(tool);
    summary.pressureAdvanceLines.append({line, value});
    summary.lastLine = line;
  }

  void stateCommand(const QString &command, const LineParams &params, int line)
  {
    if (command == QLatin1String("G90")) {
      m_positioningRelative = false;
    } else if (command == QLatin1String("G91")) {
      m_positioningRelative = true;
    } else if (command == QLatin1String("M82")) {
      m_eModeRelative = false;
      m_eModeKnown = true;
    } else if (command == QLatin1String("M83")) {
      m_eModeRelative = true;
      m_eModeKnown = true;
    } else if (command == QLatin1String("G92")) {
      if (params.letterPresent.contains('E')) {
        m_ePosition = params.letterParams.value('E', 0.0);
      }
      if (params.letterPresent.contains('X')) {
        m_hasX = true;
        m_x = params.letterParams.value('X', 0.0);
      }
      if (params.letterPresent.contains('Y')) {
        m_hasY = true;
        m_y = params.letterParams.value('Y', 0.0);
      }
      if (params.letterPresent.contains('Z')) {
        m_hasZ = true;
        m_z = params.letterParams.value('Z', 0.0);
      }
    } else if (command == QLatin1String("G28")) {
      // Homing: G28 (all axes) or G28 <axis>... — both establish a known
      // origin, so subsequent coordinates are meaningful.
      m_homed = true;
    }
  }

  void motionCommand(const LineParams &params, int line)
  {
    LayerAuditSummary *layer =
        m_layerIndex >= 0 && m_layerIndex < m_report.layers.size()
            ? &m_report.layers[m_layerIndex]
            : nullptr;
    int effectiveTool = m_activeTool;
    ToolAuditSummary *tool =
        effectiveTool >= 0 && effectiveTool < m_report.tools.size()
            ? &m_report.tools[effectiveTool]
            : nullptr;

    // ── position update (absolute/relative positioning mode) ──────────────
    bool xyMotion = false;
    double targetX = m_x;
    double targetY = m_y;
    bool xKnown = m_hasX;
    bool yKnown = m_hasY;
    if (!m_positioningRelative) {
      if (params.letterPresent.contains('X')) {
        targetX = params.letterParams.value('X', m_x);
        xKnown = true;
        xyMotion = true;
      }
      if (params.letterPresent.contains('Y')) {
        targetY = params.letterParams.value('Y', m_y);
        yKnown = true;
        xyMotion = true;
      }
    } else {
      if (params.letterPresent.contains('X')) {
        if (m_hasX)
          targetX = m_x + params.letterParams.value('X', 0.0);
        xyMotion = true;
      }
      if (params.letterPresent.contains('Y')) {
        if (m_hasY)
          targetY = m_y + params.letterParams.value('Y', 0.0);
        xyMotion = true;
      }
    }
    if (params.letterParams.contains('I') || params.letterParams.contains('J')
        || params.letterPresent.contains('R'))
      xyMotion = true; // G2/G3 arc forms always sweep the XY plane
    if (params.letterPresent.contains('Z')) {
      const double zValue = params.letterParams.value('Z', 0.0);
      if (!m_positioningRelative) {
        m_z = zValue;
        m_hasZ = true;
      } else if (m_hasZ) {
        m_z += zValue;
      }
    }
    // Positions update before judgment so the finding messages carry the
    // endpoint of the move that triggered them.
    m_x = targetX;
    m_y = targetY;
    m_hasX = xKnown;
    m_hasY = yKnown;

    // ── E delta ───────────────────────────────────────────────────────────
    double eDelta = 0.0;
    const bool hasE = params.letterPresent.contains('E');
    if (hasE) {
      if (!m_eModeKnown && !m_eModePendingReported) {
        // RepRap firmware default is absolute E; report the assumption once.
        m_eModePendingReported = true;
        addFinding(AuditCategory::ExtrusionMotion,
                   AuditSeverity::PendingVerification,
                   QStringLiteral("motion.emode-undefined"), line,
                   m_activeTool,
                   QStringLiteral("Extrusion moves arrive before any "
                                  "M82/M83; E words are treated as "
                                  "absolute positions per the RepRap "
                                  "default, which must be confirmed"));
      }
      const double eValue = params.letterParams.value('E', 0.0);
      if (m_eModeRelative) {
        eDelta = eValue;
        m_ePosition += eValue;
      } else {
        eDelta = eValue - m_ePosition;
        m_ePosition = eValue;
      }
    }

    const bool positive = eDelta > kEpsilon;
    const bool negative = eDelta < -kEpsilon;

    // RepRap power-on default: when extrusion or retraction occurs before any
    // explicit tool selection, attribute it to tool 0 so per-tool statistics
    // and safety checks still run.
    if (effectiveTool < 0 && hasE && (positive || negative)) {
      effectiveTool = 0;
      tool = &ensureTool(0);
    }

    // Extrusion before homing: coordinates unknown, bounds judgments would
    // be guesses, so the state is flagged instead of judged.
    if (positive && !m_homed && !m_homePendingReported) {
      m_homePendingReported = true;
      addFinding(AuditCategory::ExtrusionMotion,
                 AuditSeverity::PendingVerification,
                 QStringLiteral("motion.extrusion-before-home"), line,
                 effectiveTool,
                 QStringLiteral("Extrusion happens before any G28; the "
                                "physical position of this extrusion is "
                                "unknown (acceptable when a start macro "
                                "purges before homing)"));
    }

    if (hasE && positive && xyMotion) {
      m_report.totalExtrusionMm += eDelta;
      if (layer) {
        layer->extrusionMm += eDelta;
        if (effectiveTool >= 0) {
          const int perToolSlots = effectiveTool + 1;
          while (layer->extrusionMmPerTool.size() < perToolSlots)
            layer->extrusionMmPerTool.append(0.0);
          layer->extrusionMmPerTool[effectiveTool] += eDelta;
        }
      }
      if (m_inWipeTower) {
        m_report.zones.wipeTowerExtrusionMoves++;
        m_report.zones.wipeTowerExtrusionMm += eDelta;
      }
    } else if (hasE && negative) {
      m_report.totalRetractionMm += -eDelta;
    }

    if (tool) {
      tool->lastLine = line;
      if (hasE) {
        if (positive) {
          if (xyMotion) {
            tool->extrusionMoves++;
            tool->extrusionMm += eDelta;
            tool->extruded = true;
            if (tool->firstExtrusionLine == 0) {
              tool->firstExtrusionLine = line;
              tool->firstExtrusionLayer = m_layerIndex;
            }
            // Extruding after an explicit S0 cooldown contradicts the file's
            // own command stream; flag once per tool, keep printing stats.
            if (tool->lastTemperature == 0.0
                && !m_cooldownViolationReported.contains(effectiveTool)) {
              m_cooldownViolationReported.insert(effectiveTool, true);
              addFinding(AuditCategory::TemperatureAndToolChange,
                         AuditSeverity::Violation,
                         QStringLiteral("temp.extrusion-after-cooldown"), line,
                         effectiveTool,
                         QStringLiteral("Tool %1 extrudes after its hotend "
                                        "was commanded to 0°C (S0); the "
                                        "file's own command stream is "
                                        "inconsistent here")
                             .arg(effectiveTool));
            }
          } else {
            tool->unretractMoves++;
          }
        } else if (negative) {
          if (xyMotion) {
            tool->wipeMoves++;
          } else {
            tool->retractMoves++;
          }
          tool->retractionMm += -eDelta;
        } else if (xyMotion) {
          tool->travelMoves++;
        }
      } else if (xyMotion) {
        tool->travelMoves++;
      }
    }
    if (layer)
      layer->moveCount++;

    // Extrusion endpoint bbox: tracked whenever the endpoint is known,
    // independent of whether bounds judgments are enabled. Only XY extrusion
    // moves deposit material; an unretract at the last travel destination is
    // not an extrusion endpoint.
    if (positive && xyMotion && !m_positioningRelative && m_hasX && m_hasY) {
      ZoneAuditSummary &zones = m_report.zones;
      if (!zones.hasExtrusionPosition) {
        zones.hasExtrusionPosition = true;
        zones.minExtrusionX = zones.maxExtrusionX = m_x;
        zones.minExtrusionY = zones.maxExtrusionY = m_y;
      } else {
        zones.minExtrusionX = std::min(zones.minExtrusionX, m_x);
        zones.maxExtrusionX = std::max(zones.maxExtrusionX, m_x);
        zones.minExtrusionY = std::min(zones.minExtrusionY, m_y);
        zones.maxExtrusionY = std::max(zones.maxExtrusionY, m_y);
      }
    }
    // ── bounds judgment (explicit printable area only) ─────────────────────
    if (m_options.machine.hasPrintableArea && !m_positioningRelative
        && xyMotion && m_hasX && m_hasY) {
      const MachineCapabilities &machine = m_options.machine;
      const bool outside = m_x < machine.bedMinX - kEpsilon
                           || m_x > machine.bedMaxX + kEpsilon
                           || m_y < machine.bedMinY - kEpsilon
                           || m_y > machine.bedMaxY + kEpsilon;
      if (outside) {
        if (positive) {
          addFinding(AuditCategory::ExtrusionMotion, AuditSeverity::Violation,
                     QStringLiteral("motion.extrusion-outside-printable-area"),
                     line, m_activeTool,
                     QStringLiteral("Extrusion endpoint (%1, %2) lies outside "
                                    "the printable area [%3, %4] x [%5, %6]")
                         .arg(num(m_x), num(m_y))
                         .arg(num(machine.bedMinX), num(machine.bedMaxX))
                         .arg(num(machine.bedMinY), num(machine.bedMaxY)));
        } else {
          addFinding(AuditCategory::ExtrusionMotion, AuditSeverity::Warning,
                     QStringLiteral("motion.travel-outside-printable-area"),
                     line, m_activeTool,
                     QStringLiteral("Travel endpoint (%1, %2) lies outside "
                                    "the printable area [%3, %4] x [%5, %6]")
                         .arg(num(m_x), num(m_y))
                         .arg(num(machine.bedMinX), num(machine.bedMaxX))
                         .arg(num(machine.bedMinY), num(machine.bedMaxY)));
        }
      }
    }
  }

  // ── comments ────────────────────────────────────────────────────────────
  void scanComment(QStringView comment, int line)
  {
    const QString text = comment.toString();
    const QString trimmed = text.trimmed();

    if (text.startsWith(QLatin1String("TYPE:"))) {
      const QString type = text.mid(5).trimmed();
      m_inWipeTower = (type == QLatin1String("Prime tower"));
      if (m_inWipeTower)
        m_report.zones.wipeTowerTypeLines++;
      return;
    }
    if (trimmed.startsWith(QLatin1String("FEATURE:"))) {
      const QString type = trimmed.mid(8).trimmed();
      m_inWipeTower = (type == QLatin1String("Prime tower"));
      if (m_inWipeTower)
        m_report.zones.wipeTowerTypeLines++;
      return;
    }
    if (text.startsWith(QLatin1String("LAYER_CHANGE"))
        || trimmed.startsWith(QLatin1String("CHANGE_LAYER"))) {
      finalizeCurrentLayerTool();
      m_layerIndex++;
      layerAt(m_layerIndex, line);
      return;
    }
    if (text.startsWith(QLatin1String("LAYER:"))) {
      bool ok = false;
      const int declared = QStringView(text).mid(6).trimmed().toInt(&ok);
      if (ok && declared >= 0) {
        if (declared != m_layerIndex)
          finalizeCurrentLayerTool();
        layerAt(declared, line); // extends the layer list when needed
        m_layerIndex = declared;
      }
      return;
    }
    if (text.startsWith(QLatin1String("Z:"))
        || text.startsWith(QLatin1String(" Z_HEIGHT:"))) {
      // ";Z:%g" (RepRap flavors, GCode.cpp:6302) and the Bambu variant
      // "; Z_HEIGHT: %g" (GCode.cpp:6771) both carry the layer print height.
      const qsizetype colon = text.indexOf(QLatin1Char(':'));
      bool ok = false;
      const double z = text.mid(colon + 1).trimmed().toDouble(&ok);
      if (ok && m_layerIndex >= 0) {
        LayerAuditSummary &layer = layerAt(m_layerIndex, line);
        layer.hasZ = true;
        layer.z = z;
        if (m_hasPrevLayerZ && z < m_prevLayerZ - kEpsilon) {
          addFinding(AuditCategory::Layers, AuditSeverity::Warning,
                     QStringLiteral("layer.z-regression"), line, -1,
                     QStringLiteral("Layer %1 declares Z %2 mm, below the "
                                    "previous layer's %3 mm")
                         .arg(m_layerIndex)
                         .arg(num(z), num(m_prevLayerZ)));
        }
        m_prevLayerZ = z;
        m_hasPrevLayerZ = true;
      }
      return;
    }
    if (text.startsWith(QLatin1String(" WIPE_TOWER_BRIM"))) {
      m_report.zones.wipeTowerBrimMarkers++;
      return;
    }

    // ── upstream-written totals (footer/header annotations) ────────────────
    if (text.startsWith(QLatin1String(" total layers count = "))) {
      bool ok = false;
      const int value = text.mid(QStringView(text).indexOf(QLatin1Char('=')) + 1)
                            .trimmed()
                            .toInt(&ok);
      if (ok) {
        m_report.annotatedLayerCount = value;
        m_footerLayerCountLine = line;
      }
      return;
    }
    if (text.startsWith(QLatin1String(" total layer number: "))) {
      bool ok = false;
      const int value = text.mid(QStringView(text).indexOf(QLatin1Char(':')) + 1)
                            .trimmed()
                            .toInt(&ok);
      if (ok) {
        m_report.annotatedHeaderLayerNumber = value;
        m_headerLayerNumberLine = line;
      }
      return;
    }
    if (text.startsWith(QLatin1String(" total filament change = "))) {
      bool ok = false;
      const int value = text.mid(QStringView(text).indexOf(QLatin1Char('=')) + 1)
                            .trimmed()
                            .toInt(&ok);
      if (ok) {
        m_report.annotatedFilamentChangeCount = value;
        m_footerFilamentChangeLine = line;
      }
      return;
    }
    if (text.startsWith(QLatin1String(" filament used [mm] = "))) {
      const QString values = text.mid(QStringView(text).indexOf(QLatin1Char('=')) + 1);
      for (QStringView part : QStringView(values).split(QLatin1Char(','))) {
        bool ok = false;
        const double mm = part.trimmed().toDouble(&ok);
        if (ok)
          m_report.annotatedFilamentUsedMm.append(mm);
      }
      return;
    }
    if (text.startsWith(QLatin1String(" filament: "))) {
      const QString values = text.mid(QStringView(text).indexOf(QLatin1Char(':')) + 1);
      QVector<int> headerSlots;
      for (QStringView part : QStringView(values).split(QLatin1Char(','))) {
        bool ok = false;
        const int slot = part.trimmed().toInt(&ok);
        if (ok)
          headerSlots.append(slot);
      }
      if (!headerSlots.isEmpty()) {
        m_report.annotatedHeaderFilaments = headerSlots;
        m_headerFilamentsLine = line;
      }
      return;
    }
    if (!m_detectedFlavorSet && text.startsWith(QLatin1String("gcode_flavor"))) {
      const qsizetype eq = text.indexOf(QLatin1Char('='));
      if (eq > 0) {
        const MachineFlavor flavor =
            flavorFromConfigValue(text.mid(eq + 1));
        if (flavor != MachineFlavor::Unknown) {
          m_detectedFlavor = flavor;
          m_detectedFlavorSet = true;
        }
      }
    }
  }

  void noteFlavorMarker(MachineFlavor flavor)
  {
    if (m_detectedFlavorSet || m_detectedFlavor != MachineFlavor::Unknown)
      return;
    m_detectedFlavor = flavor;
  }

  void reportExclusionUnbalance(int line, const QString &detail)
  {
    if (m_exclusionUnbalanceReported)
      return;
    m_exclusionUnbalanceReported = true;
    m_report.zones.exclusionUnbalanced++;
    addFinding(AuditCategory::Zones, AuditSeverity::Warning,
               QStringLiteral("zone.exclusion-unbalanced"), line, -1,
               QStringLiteral("%1; exclusion labels are unbalanced and the "
                              "firmware's cancel-object state cannot be "
                              "reconstructed")
                   .arg(detail));
  }

  // ── end-of-file judgments ───────────────────────────────────────────────
   void finishFile()
  {
    finalizeCurrentLayerTool();
    m_report.layerCount = m_report.layers.size();
    m_report.detectedFlavor = m_detectedFlavor;

    if (m_openExclusions > 0) {
      m_report.zones.exclusionUnbalanced += m_openExclusions;
      addFinding(AuditCategory::Zones, AuditSeverity::Warning,
                 QStringLiteral("zone.exclusion-unbalanced"),
                 m_report.totalLines, -1,
                 QStringLiteral("%1 EXCLUDE_OBJECT_START label(s) never closed "
                                "by file end; the firmware's cancel-object "
                                "state cannot be reconstructed")
                     .arg(m_openExclusions));
    }

    for (const ToolAuditSummary &tool : m_report.tools) {
      if (!tool.extruded)
        continue;
      if (tool.lastTemperature < 0.0) {
        addFinding(AuditCategory::TemperatureAndToolChange,
                   AuditSeverity::PendingVerification,
                   QStringLiteral("temp.tool-extrudes-unverified"),
                   tool.firstExtrusionLine, tool.tool,
                   QStringLiteral("Tool %1 extrudes but the file never sets "
                                  "its hotend temperature; the setpoint comes "
                                  "from firmware macros or the host and must "
                                  "be checked")
                       .arg(tool.tool),
                   tool.firstExtrusionLayer);
      }
      const ToolMaterialData *material = materialFor(tool.tool);
      if (material && material->hasPressureAdvance) {
        if (tool.pressureAdvanceLines.isEmpty()) {
          addFinding(AuditCategory::PressureAdvance, AuditSeverity::Warning,
                     QStringLiteral("pa.missing-while-configured"),
                     tool.firstExtrusionLine, tool.tool,
                     QStringLiteral("Tool %1 extrudes but the file never "
                                    "applies the configured pressure "
                                    "advance %2 for its material; the "
                                    "firmware default will be used")
                         .arg(tool.tool)
                         .arg(num(material->pressureAdvance)),
                     tool.firstExtrusionLayer);
        } else if (std::abs(tool.pressureAdvanceLines.back().second
                            - material->pressureAdvance) > kEpsilon) {
          addFinding(AuditCategory::PressureAdvance, AuditSeverity::Warning,
                     QStringLiteral("pa.value-mismatch"),
                     tool.pressureAdvanceLines.back().first, tool.tool,
                     QStringLiteral("Last pressure advance applied to tool "
                                    "%1 is %2, but the material configures "
                                    "%3")
                         .arg(tool.tool)
                         .arg(num(tool.pressureAdvanceLines.back().second),
                              num(material->pressureAdvance)));
        }
      }
      // Cross-check the '; filament:' header list against extruding tools.
      if (!m_report.annotatedHeaderFilaments.isEmpty()
          && !m_report.annotatedHeaderFilaments.contains(tool.tool + 1)) {
        QStringList headerSlots;
        for (int slot : m_report.annotatedHeaderFilaments)
          headerSlots.append(QString::number(slot));
        addFinding(AuditCategory::Zones, AuditSeverity::Warning,
                   QStringLiteral("crosscheck.filament-header-mismatch"),
                   m_headerFilamentsLine, tool.tool,
                   QStringLiteral("Tool %1 extrudes but the file header lists "
                                  "filaments {%2}; the header and the tool "
                                  "stream disagree")
                       .arg(tool.tool)
                       .arg(headerSlots.join(QLatin1Char(','))));
      }
    }

    // Layer annotations vs counted layers.
    if (m_report.annotatedLayerCount >= 0
        && m_report.annotatedLayerCount != m_report.layerCount) {
      addFinding(AuditCategory::Layers, AuditSeverity::Warning,
                 QStringLiteral("layer.count-mismatch"), m_footerLayerCountLine,
                 -1,
                 QStringLiteral("Footer declares %1 layers but %2 layer "
                                "markers were counted")
                     .arg(m_report.annotatedLayerCount)
                     .arg(m_report.layerCount));
    }
    if (m_report.annotatedHeaderLayerNumber >= 0
        && m_report.annotatedHeaderLayerNumber != m_report.layerCount) {
      addFinding(AuditCategory::Layers, AuditSeverity::Warning,
                 QStringLiteral("layer.count-mismatch"), m_headerLayerNumberLine,
                 -1,
                 QStringLiteral("Header declares %1 layers but %2 layer "
                                "markers were counted")
                     .arg(m_report.annotatedHeaderLayerNumber)
                     .arg(m_report.layerCount));
    }
    if (m_report.annotatedFilamentChangeCount >= 0
        && m_report.annotatedFilamentChangeCount != m_report.toolchangeTotal) {
      addFinding(AuditCategory::TemperatureAndToolChange,
                 AuditSeverity::Warning, QStringLiteral("toolchange.count-mismatch"),
                 m_footerFilamentChangeLine, -1,
                 QStringLiteral("Footer declares %1 filament changes but %2 "
                                "tool changes were counted")
                     .arg(m_report.annotatedFilamentChangeCount)
                     .arg(m_report.toolchangeTotal));
    }
    // Layers without a ;Z: marker (upstream always writes one).
    for (const LayerAuditSummary &layer : m_report.layers) {
      if (!layer.hasZ) {
        addFinding(AuditCategory::Layers, AuditSeverity::PendingVerification,
                   QStringLiteral("layer.missing-z"), layer.line, -1,
                   QStringLiteral("Layer %1 has no ;Z: marker; its print "
                                  "height cannot be verified")
                       .arg(layer.index),
                   layer.index);
      }
    }
  }

  void sortFindings()
  {
    std::sort(m_report.findings.begin(), m_report.findings.end(),
              [](const AuditFinding &a, const AuditFinding &b) {
    if (a.line != b.line)
      return a.line < b.line;
    if (a.category != b.category)
      return a.category < b.category;
    if (a.code != b.code)
      return a.code < b.code;
    if (a.tool != b.tool)
      return a.tool < b.tool;
    return a.message < b.message;
              });
  }
};

} // namespace

GCodeProcessAuditReport GCodeProcessAudit::auditGcodeText(
    const QString &gcode, const AuditOptions &options)
{
  AuditPass pass(gcode, options);
  return pass.run();
}

GCodeProcessAuditReport GCodeProcessAudit::auditGcodeText(const QString &gcode)
{
  return auditGcodeText(gcode, AuditOptions{});
}

FileAuditResult GCodeProcessAudit::auditGcodeFile(const QString &gcodePath,
                                                  const AuditOptions &options)
{
  FileAuditResult result;
  QFile file(gcodePath);
  if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
    result.error = QStringLiteral("Cannot open G-code for reading: %1 (%2)")
                       .arg(gcodePath, file.errorString());
    return result;
  }
  const QByteArray bytes = file.readAll();
  file.close();

  QString text = QString::fromUtf8(bytes);
  if (!text.isEmpty() && text.front() == QChar(0xFEFF))
    text.remove(0, 1); // keep line numbers aligned with physical lines

  result.report = auditGcodeText(text, options);
  result.ok = true;
  return result;
}

FileAuditResult GCodeProcessAudit::auditGcodeFile(const QString &gcodePath)
{
  return auditGcodeFile(gcodePath, AuditOptions{});
}

int GCodeProcessAudit::toolIndex(const GCodeProcessAuditReport &report, int tool)
{
  for (int i = 0; i < report.tools.size(); ++i)
    if (report.tools.at(i).tool == tool)
      return i;
  return -1;
}

} // namespace Doctor
} // namespace OWzx
