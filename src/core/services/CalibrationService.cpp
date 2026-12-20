#include "CalibrationService.h"
#include "VfaPlan.h"
#include <libslic3r/Flow.hpp>
#include "core/services/CalibrationRange.h"
#include "SliceService.h"
#include "SliceConfigBuilder.h"
#include "core/util/ProjectConfigOverlay.h"
#include "ProjectService.h"
#include <QTimer>
#include <QDateTime>
#include <QDebug>
#include <QFile>
#include <QSaveFile>
#include <QDir>
#include <QTemporaryFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <cmath>
#include <algorithm>

#include <libslic3r/calib.hpp>
#include <libslic3r/PrintConfig.hpp>

// calib_dlg.cpp: VFA speed is limited by the active filament, not just the printer.
OWzx::VfaPlan OWzx::planVfa(const CalibrationMaterial &material, double start, double end,
                             double step, bool resize, bool autoAdjust,
                             const QList<double> &compatibleHeights)
{
    using namespace Slic3r;
    if (!validVfaRange(start, end, step))
        throw std::invalid_argument("Invalid VFA speed range");
    const auto config = SliceConfigBuilder::makeResolvedPlateConfig(material.merged, nullptr);
    const auto first = [&](const char *key) {
        const auto *option = config.option<ConfigOptionFloats>(key);
        return option && !option->values.empty() ? option->values.front() : 0.0;
    };
    const double nozzle = first("nozzle_diameter");
    const double volume = first("filament_max_volumetric_speed");
    if (!(nozzle > 0) || !std::isfinite(nozzle))
        throw std::invalid_argument("Invalid VFA nozzle diameter");
    const double preset = config.opt_float("layer_height");
    const double initial = resize || preset <= 0 ? nozzle / 2 : preset;
    double width = config.get_abs_value("outer_wall_line_width", nozzle);
    if (width <= 0)
        width = config.get_abs_value("line_width", nozzle);
    if (width <= 0)
        width = nozzle;
    const auto limit = [&](double height) {
        const double area = Flow(width, height, nozzle).mm3_per_mm();
        return area > 0 ? volume / area : 1e9;
    };
    const double reachable = limit(initial);
    if (volume <= 0 || end <= reachable)
        return {VfaPlan::Unchanged, initial, end, reachable};
    if (resize && autoAdjust) {
        const double low = first("min_layer_height");
        const double high = first("max_layer_height");
        double smallest = 0;
        double best = 0;
        for (double height : compatibleHeights) {
            if (!std::isfinite(height) || height <= 0 || height < low - 1e-6 ||
                (high > 0 && height > high + 1e-6))
                continue;
            if (!smallest || height < smallest)
                smallest = height;
            if (height <= initial + 1e-6 && height > best && limit(height) >= end)
                best = height;
        }
        if (best > 0)
            return {VfaPlan::ReduceHeight, best, end, limit(best)};
        if (smallest > 0) {
            const double speed = limit(smallest);
            return {VfaPlan::ReduceSpeed, smallest,
                    std::max(start + step, std::floor(speed / step) * step), speed};
        }
    }
    return {VfaPlan::WarnLimit, initial, end, reachable};
}

namespace {
const QString flowKey = QStringLiteral("filament_flow_ratio");

QVariantList filamentColumns(const QVariant &value)
{
    if (value.metaType().id() == QMetaType::QString && value.toString().contains(','))
        return QVariant(value.toString().split(',')).toList();
    return value.toList();
}

// A missing match is safe to default at slice time, but it must never
// authorize writing the first column (ParameterUtils.cpp:87-92).
int filamentColumn(const OWzx::CalibrationMaterial &material, qsizetype count)
{
    if (count <= 1)
        return 0;
    if (material.merged.isEmpty())
        return -1;
    using namespace Slic3r;
    // Invalid serialized enum tokens may otherwise leave engine defaults in
    // place. Resolve only explicitly valid metadata or omitted defaults.
    for (const auto *key : {"extruder_type", "nozzle_volume_type", "default_nozzle_volume_type"}) {
        const auto it = material.merged.constFind(QString::fromLatin1(key));
        if (it == material.merged.cend())
            continue;
        const auto columns = filamentColumns(it.value());
        const auto token = (columns.isEmpty() ? it.value() : columns.front()).toString().trimmed();
        const auto &names = *print_config_def.get(key)->enum_keys_map;
        bool number = false;
        const int id = token.toInt(&number);
        if (!names.count(token.toStdString()) && (!number ||
            std::none_of(names.begin(), names.end(), [id](const auto &entry) { return entry.second == id; })))
            return -1;
    }
    OWzx::SliceConfigInputs inputs;
    inputs.mergedPresetConfig = material.merged;
    inputs.filamentSlotValues = {material.filament};
    const auto config = OWzx::SliceConfigBuilder::buildSlicePrintConfig(inputs);
    const auto *tools = config.option<ConfigOptionEnumsGeneric>("extruder_type");
    const auto *volumes = config.option<ConfigOptionEnumsGeneric>("nozzle_volume_type");
    const auto *variants = config.option<ConfigOptionStrings>("filament_extruder_variant");
    if (!tools || tools->values.empty() || !volumes || volumes->values.empty()
        || !variants || variants->size() != size_t(count))
        return -1;

    const auto tool = tools->values.front();
    auto volume = NozzleVolumeType(volumes->values.front());
    const auto *nozzles = config.option<ConfigOptionFloats>("nozzle_diameter");
    const int countTools = nozzles ? int(nozzles->size()) : 0;
    std::vector<std::vector<NozzleVolumeType>> groups;
    if (countTools < 1)
        return -1;
    // PrintConfig.cpp:11919-11931: a multi-volume tool uses the slot map.
    if (volume == nvtHybrid || config.get_extruder_nozzle_volume_count(countTools, groups) > countTools) {
        const auto *map = config.option<ConfigOptionInts>("filament_volume_map");
        if (!map || map->size() != 1)
            return -1;
        volume = NozzleVolumeType(map->values.front());
    }
    if (tool < etDirectDrive || tool > etMaxExtruderType
        || !get_valid_nozzle_volume_type().count(volume))
        return -1;
    // PrintConfig.cpp:10857-10914 matches the exact name. Reject duplicate
    // or malformed labels instead of choosing the first.
    const int index = config.get_index_for_extruder(1, {}, ExtruderType(tool), volume,
                                                    "filament_extruder_variant");
    const auto &names = variants->values;
    for (auto it = names.cbegin(); it != names.cend(); ++it)
        if (convert_to_nvt_type(*it) == nvtHybrid || std::find(names.cbegin(), it, *it) != it)
            return -1;
    return index;
}

struct CalibrationColumn {
    qsizetype count;
    int index;
};

CalibrationColumn calibrationColumn(const OWzx::CalibrationMaterial &material,
                                    const QHash<QString, QVariant> &values)
{
    const QString key = QStringLiteral("filament_extruder_variant");
    const auto target = filamentColumns(values.value(key));
    const auto frozen = filamentColumns(material.filament.value(key, material.merged.value(key)));
    // History has no tool identity. Never use a numeric column from a
    // previous layout after the target preset or project changed.
    if ((target.size() > 1 || frozen.size() > 1) && target != frozen)
        return {0, -1};
    const qsizetype count = std::max<qsizetype>(1, target.size());
    const int index = filamentColumn(material, count);
    return {count, index >= 0 && index < count ? index : -1};
}

// PrintConfig.cpp:11445-11454 broadcasts a single value to all variants.
// Materialize it before replacing just the selected nozzle's column.
QVariantList expandedColumns(const QVariant &raw, qsizetype count)
{
    auto columns = filamentColumns(raw);
    if (columns.isEmpty() && raw.isValid() && raw.typeId() != QMetaType::QStringList
        && raw.typeId() != QMetaType::QVariantList)
        columns.append(raw);
    if (columns.size() == 1 && count > 1)
        return QVariantList(count, columns.first());
    return columns;
}

}

void CalibrationHistoryContext::setNozzleDiameter(const QVariant &raw)
{
    // The single-material calibration uses the first tool.
    const auto diameters = filamentColumns(raw);
    const float nozzle = (diameters.isEmpty() ? raw : diameters.front()).toFloat();
    if (std::isfinite(nozzle) && nozzle > 0)
        nozzleDiameter = nozzle;
}

float OWzx::CalibrationMaterial::flowRatio() const
{
    const auto raw = filament.value(flowKey, merged.value(flowKey, 1.0));
    const auto columns = filamentColumns(raw);
    return columns.isEmpty() ? raw.toFloat() : columns.value(filamentColumn(*this, columns.size())).toFloat();
}

bool OWzx::CalibrationMaterial::applyFlowRatio(QHash<QString, QVariant> &values, float ratio) const
{
    const auto *def = Slic3r::print_config_def.get("filament_flow_ratio");
    if (!std::isfinite(ratio) || ratio <= 0 || ratio > def->max)
        return false;
    const auto [count, index] = calibrationColumn(*this, values);
    if (index < 0)
        return false;

    const auto raw = values.value(flowKey, 1.0);
    auto columns = expandedColumns(raw, count);
    if (columns.size() != count)
        return false;
    columns[index] = ratio;
    values.insert(flowKey, count == 1 && !raw.canConvert<QVariantList>() ? QVariant(ratio) : QVariant(columns));
    return true;
}

bool OWzx::CalibrationMaterial::setFlowRatio(float value)
{
    auto target = filament;
    if (!target.contains(flowKey) && merged.contains(flowKey))
        target.insert(flowKey, merged.value(flowKey));
    if (!applyFlowRatio(target, value))
        return false;
    filament = std::move(target);
    merged.insert(flowKey, filament.value(flowKey));
    return true;
}

bool OWzx::CalibrationMaterial::applyPressureAdvance(QHash<QString, QVariant> &values,
                                                       float k, bool enable) const
{
    const QString pa = QStringLiteral("pressure_advance");
    const QString active = QStringLiteral("enable_pressure_advance");
    const auto *def = Slic3r::print_config_def.get("pressure_advance");
    if (!std::isfinite(k) || k < 0 || k > def->max)
        return false;

    const auto [count, index] = calibrationColumn(*this, values);
    if (index < 0)
        return false;

    const auto *defaults = def->get_default_value<Slic3r::ConfigOptionFloats>();
    const QVariant rawPa = values.value(pa, defaults->get_at(0));
    const QVariant rawActive = values.value(active, false);
    auto coefficients = expandedColumns(rawPa, count);
    auto switches = expandedColumns(rawActive, count);
    if (coefficients.size() != count || switches.size() != count)
        return false;
    for (qsizetype i = 0; i < count; ++i) {
        bool ok = false;
        const double value = coefficients.at(i).toDouble(&ok);
        const QString flag = owzx::projectBoolToken(switches.at(i).toString().trimmed());
        if (!ok || !std::isfinite(value) || value < 0 || value > def->max
            || (flag != QLatin1String("0") && flag != QLatin1String("1")))
            return false;
    }

    coefficients[index] = k;
    switches[index] = true;
    values.insert(pa, count == 1 && !rawPa.canConvert<QVariantList>() ? QVariant(k) : QVariant(coefficients));
    if (enable)
        values.insert(active, count == 1 && !rawActive.canConvert<QVariantList>() ? QVariant(true) : QVariant(switches));
    return true;
}

// v5.16 (CIRC-02): upstream deleted Calib_Auto_PA_Line (cb35e89f) and the
// CalibMode enum shifted down by one. The previously hardcoded ints made every
// tower mode sweep the wrong axis (FlowRate=5 executed Temp_Tower, ..., 
// Retraction=9 matched nothing). Modes are now pinned by symbol only.
namespace {
constexpr int kCalibModePA_Line    = static_cast<int>(Slic3r::CalibMode::Calib_PA_Line);
constexpr int kCalibModePA_Pattern = static_cast<int>(Slic3r::CalibMode::Calib_PA_Pattern);
constexpr int kCalibModePA_Tower   = static_cast<int>(Slic3r::CalibMode::Calib_PA_Tower);
bool isPaMode(int mode)
{
    return mode == kCalibModePA_Line || mode == kCalibModePA_Tower || mode == kCalibModePA_Pattern;
}

constexpr int kCalibModeFlowRate   = static_cast<int>(Slic3r::CalibMode::Calib_Flow_Rate);
constexpr int kCalibModeTempTower  = static_cast<int>(Slic3r::CalibMode::Calib_Temp_Tower);
constexpr int kCalibModeVolSpeed   = static_cast<int>(Slic3r::CalibMode::Calib_Vol_speed_Tower);
constexpr int kCalibModeVFA        = static_cast<int>(Slic3r::CalibMode::Calib_VFA_Tower);
constexpr int kCalibModeRetract    = static_cast<int>(Slic3r::CalibMode::Calib_Retraction_tower);
constexpr int kCalibModeISFreq     = static_cast<int>(Slic3r::CalibMode::Calib_Input_shaping_freq);
constexpr int kCalibModeISDamp     = static_cast<int>(Slic3r::CalibMode::Calib_Input_shaping_damp);
constexpr int kCalibModeCornering  = static_cast<int>(Slic3r::CalibMode::Calib_Cornering);
} // namespace

CalibrationService::CalibrationService(QObject *parent)
    : QObject(parent), m_timer(new QTimer(this))
{
    m_timer->setInterval(200);
    connect(m_timer, &QTimer::timeout, this, &CalibrationService::onTick);
    retranslateCatalog();
    // Phase 241 (PAGE-03): restore persisted calibration history so the
    // history dialog survives restarts.
    loadHistoryFromDisk();
}

CalibrationService::~CalibrationService() = default;

void CalibrationService::retranslateCatalog()
{
    // Catalog metadata is translated when the application language changes.
    // Sweep values, user choices and job progress belong to the live types.
    CalibrationType flowDynamics;
    flowDynamics.id = "flow_dynamics";
    flowDynamics.name = tr("Flow Dynamics");
    flowDynamics.icon = "";
    flowDynamics.category = "slice";
    flowDynamics.description = tr("Pressure Advance line calibration");
    flowDynamics.longDesc = tr(
        "Flow Dynamics Calibration measures the pressure advance parameters for your filament.\n\n"
        "You need this calibration when:\n"
        "1. Introducing a new filament of different brands/models or the filament is damp;\n"
        "2. The nozzle is worn out or replaced with a new one;\n"
        "3. The max volumetric speed or print temperature is changed.\n\n"
        "The calibration results have about 10 percent jitter, which may cause the result "
        "not exactly the same in each calibration.");
    flowDynamics.previewLabel = tr("Pressure Advance test pattern");
    flowDynamics.implemented = true;
    flowDynamics.startable = true;
    flowDynamics.calibMode = kCalibModePA_Line;
    flowDynamics.calibStart = 0.0;
    flowDynamics.calibEnd = 0.1;
    flowDynamics.calibStep = 0.002;
    flowDynamics.printNumbers = true;
    flowDynamics.steps = {
        {"start",   tr("Introduction"), tr("Learn when and why to perform Flow Dynamics calibration.")},
        {"preset",  tr("Select Filament"), tr("Choose the filament preset and nozzle diameter for calibration.")},
        {"cali",    tr("Calibrate"), tr("Send calibration job to printer. Wait for completion.")},
        {"save",    tr("Save Result"), tr("Review calibration result and save to preset.")}
    };

    // The job overlay generates custom G-code from the selected presets.
    CalibrationType paPattern;
    paPattern.id = "pa_pattern";
    paPattern.name = tr("PA Pattern");
    paPattern.icon = "";
    paPattern.category = "slice";
    paPattern.description = tr("Pressure Advance pattern calibration");
    paPattern.longDesc = tr(
        "PA Pattern generates the upstream OrcaSlicer pressure-advance test "
        "pattern in-code: an anchoring frame plus pattern rows whose "
        "pressure advance sweeps from start to end. Read the cleanest row "
        "off the print and save it to the filament preset.");
    paPattern.previewLabel = tr("Pressure Advance pattern (in-code)");
    paPattern.implemented = true;
    paPattern.startable = true;
    paPattern.calibMode = kCalibModePA_Pattern;
    paPattern.calibStart = 0.0;
    paPattern.calibEnd = 0.08;
    paPattern.calibStep = 0.005;
    paPattern.printNumbers = true;
    paPattern.steps = {
        {"start",  tr("Introduction"), tr("Learn when to use the PA pattern calibration.")},
        {"preset", tr("Select Filament"), tr("Choose filament and nozzle diameter.")},
        {"cali",   tr("Calibrate"), tr("Generate the PA pattern and slice it.")},
        {"save",   tr("Save Result"), tr("Pick the cleanest row and save its PA value to the preset.")}
    };

    // PA_Calibration_Dlg::reset_params, direct-drive tower defaults.
    CalibrationType paTower;
    paTower.id = "pa_tower";
    paTower.name = tr("PA Tower");
    paTower.icon = "";
    paTower.category = "slice";
    paTower.description = tr("Pressure Advance tower calibration");
    paTower.longDesc = tr(
        "PA Tower prints the upstream tower-with-seam model; every millimeter "
        "of height applies a new pressure advance value (start + z * step). "
        "Find the height band with the most consistent seam and save its PA "
        "value to the filament preset.");
    paTower.previewLabel = tr("Pressure Advance tower");
    paTower.implemented = true;
    paTower.startable = true;
    paTower.calibMode = kCalibModePA_Tower;
    paTower.calibStart = 0.0;
    paTower.calibEnd = 0.1;
    paTower.calibStep = 0.002;
    paTower.printNumbers = false;
    paTower.steps = {
        {"start",  tr("Introduction"), tr("Learn when to use the PA tower calibration.")},
        {"preset", tr("Select Filament"), tr("Choose filament and the PA sweep range.")},
        {"cali",   tr("Calibrate"), tr("Load the tower model and slice it.")},
        {"save",   tr("Save Result"), tr("Read the best height band and save its PA value.")}
    };

    CalibrationType flowRate;
    flowRate.id = "flow_rate";
    flowRate.name = tr("Flow Rate");
    flowRate.icon = "";
    flowRate.category = "slice";
    flowRate.description = tr("Extrusion flow rate calibration");
    flowRate.longDesc = tr(
        "After using Flow Dynamics Calibration, there might still be some extrusion issues:\n"
        "1. Over-Extrusion: Excess material, blobs or zits, layers seem thicker than expected.\n"
        "2. Under-Extrusion: Very thin layers, weak infill strength, gaps in top layer.\n"
        "3. Poor Surface Quality: Surface seems rough or uneven.\n"
        "4. Weak Structural Integrity: Prints break easily.\n\n"
        "Flow Rate Calibration is crucial for foaming materials like LW-PLA.");
    flowRate.previewLabel = tr("Flow rate test pattern");
    flowRate.implemented = true;
    flowRate.startable = true;
    flowRate.calibMode = kCalibModeFlowRate;
    flowRate.calibStart = 0.90;
    flowRate.calibEnd = 1.10;
    flowRate.calibStep = 0.01;
    flowRate.printNumbers = true;
    flowRate.steps = {
        {"start",        tr("Introduction"), tr("Learn when to use Flow Rate calibration.")},
        {"preset",       tr("Select Filament"), tr("Choose filament, bed type, and nozzle diameter.")},
        {"cali",         tr("Coarse Calibration"), tr("Run coarse flow rate calibration pass.")},
        {"coarse_save",  tr("Coarse Result"), tr("Review coarse calibration result.")},
        {"fine_cali",    tr("Fine Calibration"), tr("Run fine flow rate calibration pass.")},
        {"fine_save",    tr("Save Result"), tr("Review and save fine calibration result.")}
    };

    CalibrationType tempTower;
    tempTower.id = "temp_tower";
    tempTower.name = tr("Temp Tower");
    tempTower.icon = "";
    tempTower.category = "slice";
    tempTower.description = tr("Temperature tower calibration");
    tempTower.longDesc = tr(
        "Temp Tower calibration prints a tower across a temperature range so you can "
        "choose a stable nozzle temperature for the selected filament.");
    tempTower.previewLabel = tr("Temperature tower test pattern");
    tempTower.implemented = true;
    tempTower.startable = true;
    tempTower.calibMode = kCalibModeTempTower;
    tempTower.calibStart = 230.0;
    tempTower.calibEnd = 190.0;
    tempTower.calibStep = 5.0;
    tempTower.printNumbers = true;
    tempTower.testModelLabels = {tr("Standard"), tr("Overhang")};
    tempTower.paramFields = {
        {QStringLiteral("test_model"), tr("Test model"), QString(), 0, 0}
    };
    tempTower.steps = {
        {"start",  tr("Introduction"), tr("Learn when to use Temp Tower calibration.")},
        {"preset", tr("Select Filament"), tr("Choose filament and temperature range.")},
        {"cali",   tr("Calibrate"), tr("Send temperature tower calibration to slicer.")},
        {"save",   tr("Save Result"), tr("Review selected temperature and save result.")}
    };

    CalibrationType bedLeveling;
    bedLeveling.id = "bed_leveling";
    // GUI_Factories.cpp handy_models(): the tolerance test is an
    // editable example on the current plate, not a generated sweep.
    CalibrationType toleranceTest;
    toleranceTest.id = "tolerance_test";
    toleranceTest.name = tr("Tolerance Test");
    toleranceTest.icon = "";
    toleranceTest.category = "slice";
    toleranceTest.description = tr("Fit tolerance test model");
    toleranceTest.longDesc = tr(
        "Loads the upstream tolerance-test model for manual interpretation: "
        "print it and check which clearance still moves freely to pick a "
        "fit tolerance for printed assemblies.");
    toleranceTest.previewLabel = tr("Tolerance test model");
    toleranceTest.implemented = true;
    toleranceTest.startable = true;
    toleranceTest.handyModelId = QStringLiteral("orca-tolerance-test");
    toleranceTest.steps = {
        {"start",  tr("Introduction"), tr("Load the tolerance test model and print it as-is.")},
        {"cali",   tr("Calibrate"),    tr("Print the loaded model, then check the clearances by hand.")},
        {"finish", tr("Finish"),       tr("Pick the smallest clearance that still moves freely.")},
    };

    bedLeveling.name = tr("Bed Leveling");
    bedLeveling.icon = "";
    bedLeveling.category = "hardware";
    bedLeveling.description = tr("Auto bed leveling calibration");
    bedLeveling.longDesc = tr(
        "Bed Leveling automatically detects and compensates for any unevenness "
        "in the build plate surface.\n\n"
        "The calibration program moves the nozzle across multiple points on the bed, "
        "measuring the distance at each point to create a height map.\n\n"
        "Ensure the build plate is clean and free of debris before starting.");
    bedLeveling.previewLabel = tr("Bed height map");
    bedLeveling.unavailableReason = tr("Blocked: requires live printer hardware calibration support.");
    bedLeveling.steps = {
        {"start",  tr("Introduction"), tr("Ensure build plate is clean and clear.")},
        {"cali",   tr("Leveling"), tr("Printer probes multiple points on the build plate.")},
        {"save",   tr("Complete"), tr("Review height map and confirm result.")}
    };

    CalibrationType vibration;
    vibration.id = "vibration";
    vibration.name = tr("Vibration Compensation");
    vibration.icon = "";
    vibration.category = "hardware";
    vibration.description = tr("Input shaping / resonance test");
    vibration.longDesc = tr(
        "Vibration Compensation measures the resonant frequencies of your printer "
        "and generates input shaping parameters to reduce ringing and ghosting "
        "on printed surfaces.\n\n"
        "This calibration involves accelerating the print head at various frequencies "
        "to measure the structural response of the printer.");
    vibration.previewLabel = tr("Frequency response chart");
    vibration.unavailableReason = tr("Blocked: requires live printer resonance measurement support.");
    vibration.steps = {
        {"start",  tr("Introduction"), tr("Learn about vibration compensation calibration.")},
        {"cali",   tr("Measure"), tr("Printer performs resonance measurement.")},
        {"save",   tr("Apply Result"), tr("Review resonance data and apply compensation.")}
    };

    CalibrationType maxVolSpeed;
    maxVolSpeed.id = "max_volumetric_speed";
    maxVolSpeed.name = tr("Max Volumetric Speed");
    maxVolSpeed.icon = "";
    maxVolSpeed.category = "slice";
    maxVolSpeed.description = tr("Maximum volumetric speed test");
    maxVolSpeed.longDesc = tr(
        "Max Volumetric Speed calibration is recommended when printing with:\n"
        "- Materials with significant thermal shrinkage/expansion;\n"
        "- Materials with inaccurate filament diameter.\n\n"
        "Over-extrusion or under-extrusion at high speeds indicates the need "
        "for this calibration.");
    maxVolSpeed.previewLabel = tr("Speed tower test pattern");
    maxVolSpeed.implemented = true;
    maxVolSpeed.startable = true;
    maxVolSpeed.calibMode = kCalibModeVolSpeed;
    // User values stay in mm^3/s until the slice worker resolves line geometry.
    maxVolSpeed.calibStart = 5.0;
    maxVolSpeed.calibEnd = 20.0;
    maxVolSpeed.calibStep = 0.5;
    maxVolSpeed.printNumbers = true;
    maxVolSpeed.steps = {
        {"start",  tr("Introduction"), tr("Learn about max volumetric speed calibration.")},
        {"preset", tr("Select Parameters"), tr("Set calibration range parameters.")},
        {"cali",   tr("Calibrate"), tr("Send speed tower calibration to slicer.")},
        {"save",   tr("Save Result"), tr("Review result and save to filament preset.")}
    };

    CalibrationType vfaTower;
    vfaTower.id = "vfa_tower";
    vfaTower.name = tr("VFA Tower");
    vfaTower.icon = "";
    vfaTower.category = "slice";
    vfaTower.description = tr("Vertical fine artifacts (VFA) test");
    vfaTower.longDesc = tr(
        "VFA (Vertical Fine Artifacts) calibration prints a speed tower so you "
        "can identify the outer wall speeds at which surface artifacts (vertical "
        "fine lines / ringing) appear for the selected filament.\n\n"
        "Use the result to choose a maximum outer wall speed that minimizes VFAs "
        "while keeping print time reasonable.");
    vfaTower.previewLabel = tr("VFA speed tower test pattern");
    vfaTower.implemented = true;
    vfaTower.startable = true;
    vfaTower.calibMode = kCalibModeVFA;
    vfaTower.calibStart = 40.0;
    vfaTower.calibEnd = 200.0;
    vfaTower.calibStep = 10.0;
    vfaTower.printNumbers = true;
    vfaTower.steps = {
        {"start",  tr("Introduction"), tr("Learn when to use VFA calibration.")},
        {"preset", tr("Select Parameters"), tr("Choose the speed sweep range.")},
        {"cali",   tr("Calibrate"), tr("Send VFA tower calibration to slicer.")},
        {"save",   tr("Save Result"), tr("Review artifact-free speed and save result.")}
    };

    // Plater::calib_retraction prepares the tower. GCode.cpp:6904 sweeps
    // retraction_length per layer using start/end/step. Transparently dispatched
    // via the generic calibMode != 0 path.
    CalibrationType retractionTune;
    retractionTune.id = "retraction_tune";
    retractionTune.name = tr("Retraction Tune");
    retractionTune.icon = "";
    retractionTune.category = "slice";
    retractionTune.description = tr("Retraction length tower test");
    retractionTune.longDesc = tr(
        "Retraction Tune calibration prints a tower where each band uses a "
        "different retraction length, so you can pick the value that best "
        "eliminates stringing and blobs for your filament and hotend.\n\n"
        "Inspect the tower after printing and choose the cleanest band.");
    retractionTune.previewLabel = tr("Retraction tower test pattern");
    retractionTune.implemented = true;
    retractionTune.startable = true;
    retractionTune.calibMode = kCalibModeRetract;
    // Sweep retraction_length across the tower (mm). GCode.cpp:6904 applies the
    // length per layer above 0.4mm (std::floor(max(0.0,print_z-0.4)) * step).
    retractionTune.calibStart = 0.0;
    retractionTune.calibEnd = 2.0;
    retractionTune.calibStep = 0.1;
    retractionTune.printNumbers = true;
    retractionTune.steps = {
        {"start",  tr("Introduction"), tr("Learn when to use retraction calibration.")},
        {"preset", tr("Select Parameters"), tr("Choose the retraction length range.")},
        {"cali",   tr("Calibrate"), tr("Send retraction tower calibration to slicer.")},
        {"save",   tr("Save Result"), tr("Review cleanest retraction length and save result.")}
    };

    // Calib_Input_shaping_freq (calib.hpp sweep across layers, GCode.cpp
    // Calib_Input_shaping_freq branch emits per-layer SET_INPUT_SHAPER /
    // M593 via GCodeWriter::set_input_shaping). Defaults mirror the upstream
    // Input_Shaping_Freq_Test_Dlg (calib_dlg.cpp): X/Y frequency 15 -> 110 Hz,
    // shaper type selection 0 == Default (empty shaper_type upstream).
    CalibrationType inputShapingFreq;
    inputShapingFreq.id = "input_shaping_freq";
    inputShapingFreq.name = tr("Input Shaping Frequency");
    inputShapingFreq.icon = "";
    inputShapingFreq.category = "slice";
    inputShapingFreq.description = tr("Input shaping frequency sweep test");
    inputShapingFreq.longDesc = tr(
        "Input Shaping Frequency calibration prints the ringing tower while "
        "the input shaper frequency sweeps from start to end across layers.\n\n"
        "Inspect the printed tower: the layer band with the least ringing "
        "marks the resonance frequency to use for your printer.");
    inputShapingFreq.previewLabel = tr("Ringing tower frequency test pattern");
    inputShapingFreq.implemented = true;
    inputShapingFreq.startable = true;
    inputShapingFreq.calibMode = kCalibModeISFreq;
    inputShapingFreq.calibStart = 0.15; // calib_dlg.cpp:1270, damping factor
    inputShapingFreq.calibEnd = 0.0;
    inputShapingFreq.calibStep = 0.0;
    inputShapingFreq.freqStartX = 15.0;
    inputShapingFreq.freqEndX = 110.0;
    inputShapingFreq.freqStartY = 15.0;
    inputShapingFreq.freqEndY = 110.0;
    // WP3: upstream dialog metadata (Input_Shaping_Freq_Test_Dlg,
    // calib_dlg.cpp:1178-1354). The damping factor rides the unified "start"
    // storage (m_params.start upstream); the shaper choices are filtered by
    // the printer dialect in the view model (get_shaper_type_values,
    // calib_dlg.cpp:85-114).
    inputShapingFreq.testModelLabels = {tr("Ringing Tower"), tr("Fast Tower")};
    inputShapingFreq.writesPrinterPreset = true;
    inputShapingFreq.paramFields = {
        {QStringLiteral("test_model"), tr("Test model"), QString(), 0, 0},
        {QStringLiteral("shaper_type"), tr("Shaper type"), QString(), 0, 0},
        {QStringLiteral("freq_start_x"), tr("X start"), tr("Hz"), 15.0, 0},
        {QStringLiteral("freq_end_x"), tr("X end"), tr("Hz"), 110.0, 0},
        {QStringLiteral("freq_start_y"), tr("Y start"), tr("Hz"), 15.0, 0},
        {QStringLiteral("freq_end_y"), tr("Y end"), tr("Hz"), 110.0, 0},
        {QStringLiteral("start"), tr("Damp"), QString(), inputShapingFreq.calibStart, 3},
    };
    inputShapingFreq.resultFields = {
        {QStringLiteral("result_freq_x"), tr("X frequency"), tr("Hz"), 0.0, 2},
        {QStringLiteral("result_freq_y"), tr("Y frequency"), tr("Hz"), 0.0, 2},
    };
    inputShapingFreq.steps = {
        {"start",  tr("Introduction"), tr("Learn when to use the input shaping frequency test.")},
        {"preset", tr("Select Parameters"), tr("Choose the frequency sweep range.")},
        {"cali",   tr("Calibrate"), tr("Send the input shaping frequency tower to slicer.")},
        {"save",   tr("Save Result"), tr("Review the least-ringing band and save the frequency.")}
    };

    // Calib_Input_shaping_damp: frequency fixed per axis, damping ratio
    // sweeps start -> end (upstream Input_Shaping_Damp_Test_Dlg defaults:
    // 30 Hz X/Y, damping 0.00 -> 0.40; engine GCode.cpp damp branch).
    CalibrationType inputShapingDamp;
    inputShapingDamp.id = "input_shaping_damp";
    inputShapingDamp.name = tr("Input Shaping Damping");
    inputShapingDamp.icon = "";
    inputShapingDamp.category = "slice";
    inputShapingDamp.description = tr("Input shaping damping sweep test");
    inputShapingDamp.longDesc = tr(
        "Input Shaping Damping calibration prints the ringing tower at a "
        "fixed frequency while the damping ratio sweeps across layers.\n\n"
        "Inspect the printed tower: the layer band with the cleanest "
        "response marks the damping ratio to use for your printer.");
    inputShapingDamp.previewLabel = tr("Ringing tower damping test pattern");
    inputShapingDamp.implemented = true;
    inputShapingDamp.startable = true;
    inputShapingDamp.calibMode = kCalibModeISDamp;
    inputShapingDamp.calibStart = 0.0;
    inputShapingDamp.calibEnd = 0.40;
    inputShapingDamp.calibStep = 0.0;
    inputShapingDamp.freqStartX = 30.0;
    inputShapingDamp.freqEndX = 30.0;
    inputShapingDamp.freqStartY = 30.0;
    inputShapingDamp.freqEndY = 30.0;
    // WP3: upstream dialog metadata (Input_Shaping_Damp_Test_Dlg,
    // calib_dlg.cpp:1383-1554): fixed per-axis frequency inputs (one text
    // field per axis feeding freqStartX/Y) plus the damping sweep.
    inputShapingDamp.testModelLabels = {tr("Ringing Tower"), tr("Fast Tower")};
    inputShapingDamp.writesPrinterPreset = true;
    inputShapingDamp.paramFields = {
        {QStringLiteral("test_model"), tr("Test model"), QString(), 0, 0},
        {QStringLiteral("shaper_type"), tr("Shaper type"), QString(), 0, 0},
        {QStringLiteral("freq_start_x"), tr("X frequency"), tr("Hz"), 30.0, 0},
        {QStringLiteral("freq_start_y"), tr("Y frequency"), tr("Hz"), 30.0, 0},
        {QStringLiteral("start"), tr("Damping start"), QString(), 0.0, 3},
        {QStringLiteral("end"), tr("Damping end"), QString(), 0.40, 3},
    };
    inputShapingDamp.resultFields = {
        {QStringLiteral("result_damp_x"), tr("X damping"), QString(), 0.0, 3},
        {QStringLiteral("result_damp_y"), tr("Y damping"), QString(), 0.0, 3},
    };
    inputShapingDamp.steps = {
        {"start",  tr("Introduction"), tr("Learn when to use the input shaping damping test.")},
        {"preset", tr("Select Parameters"), tr("Choose the frequency and damping range.")},
        {"cali",   tr("Calibrate"), tr("Send the input shaping damping tower to slicer.")},
        {"save",   tr("Save Result"), tr("Review the cleanest band and save the damping ratio.")}
    };

    // Calib_Cornering: junction deviation (or jerk, by flavor/config at
    // export time) sweeps start -> end across layers (engine GCode.cpp
    // Calib_Cornering branch). Defaults mirror the upstream Cornering_Test_Dlg
    // junction-deviation branch: 0.000 -> 0.250 mm.
    CalibrationType cornering;
    cornering.id = "cornering";
    cornering.name = tr("Cornering");
    cornering.icon = "";
    cornering.category = "slice";
    cornering.description = tr("Cornering (junction deviation) sweep test");
    cornering.longDesc = tr(
        "Cornering calibration prints the SCV tower while the cornering "
        "limit sweeps from start to end across layers.\n\n"
        "Inspect the printed tower: each band shows the corner quality at "
        "its limit; pick the highest value that still keeps corners clean.");
    cornering.previewLabel = tr("SCV cornering test pattern");
    cornering.implemented = true;
    cornering.startable = true;
    cornering.calibMode = kCalibModeCornering;
    cornering.calibStart = 0.0;
    cornering.calibEnd = 0.25;
    cornering.calibStep = 0.0;
    // WP3: upstream dialog metadata (Cornering_Test_Dlg, calib_dlg.cpp:
    // 1584-1768). The sweep dimension (junction deviation mm vs classic jerk
    // mm/s) and the range defaults are re-seeded by the view model from the
    // printer dialect at selection (RadioGroup default index 0 = Ringing
    // Tower, calib_dlg.cpp:1598 + Widgets/RadioGroup.cpp). The result unit
    // is resolved the same way by the view model.
    cornering.testModelLabels = {tr("Ringing Tower"), tr("Fast Tower"), tr("SCV-V2")};
    cornering.writesPrinterPreset = true;
    cornering.paramFields = {
        {QStringLiteral("test_model"), tr("Test model"), QString(), 0, 0},
        {QStringLiteral("start"), tr("Start"), QString(), 0.0, 3},
        {QStringLiteral("end"), tr("End"), QString(), 0.25, 3},
    };
    cornering.resultFields = {
        {QStringLiteral("result_cornering"), tr("Cornering limit"), QString(), 0.0, 3},
    };
    cornering.steps = {
        {"start",  tr("Introduction"), tr("Learn when to use the cornering test.")},
        {"preset", tr("Select Parameters"), tr("Choose the cornering sweep range.")},
        {"cali",   tr("Calibrate"), tr("Send the cornering tower to slicer.")},
        {"save",   tr("Save Result"), tr("Review corner quality per band and save the limit.")}
    };

    const QList<CalibrationType> translated = {
        flowDynamics, paPattern, paTower, flowRate, tempTower,
        toleranceTest, // F4a: load-only upstream Tolerance Test
        bedLeveling, vibration,
        maxVolSpeed, vfaTower, retractionTune,
        inputShapingFreq, inputShapingDamp, cornering
    };

    if (m_calibTypes.isEmpty()) {
        m_calibTypes = translated;
        for (int i = 0; i < m_calibTypes.size(); ++i)
            m_statusMap[i] = CalibrationStatus::NotStarted;
        return;
    }
    for (const auto &text : translated) {
        const int index = calibTypeIndexById(text.id);
        Q_ASSERT(index >= 0);
        auto &live = m_calibTypes[index];
        live.name = text.name;
        live.description = text.description;
        live.longDesc = text.longDesc;
        live.previewLabel = text.previewLabel;
        live.unavailableReason = text.unavailableReason;
        live.steps = text.steps;
        live.testModelLabels = text.testModelLabels;
        live.paramFields = text.paramFields;
        live.resultFields = text.resultFields;
    }
    emit catalogChanged();
}

// --- Type accessors ---

int CalibrationService::calibTypeCount() const { return m_calibTypes.size(); }

QString CalibrationService::calibTypeId(int index) const
{
    return (index >= 0 && index < m_calibTypes.size()) ? m_calibTypes[index].id : QString{};
}

QString CalibrationService::calibTypeName(int index) const
{
    return (index >= 0 && index < m_calibTypes.size()) ? m_calibTypes[index].name : QString{};
}

QString CalibrationService::calibTypeIcon(int index) const
{
    return (index >= 0 && index < m_calibTypes.size()) ? m_calibTypes[index].icon : QString{};
}

QString CalibrationService::calibTypeCategory(int index) const
{
    return (index >= 0 && index < m_calibTypes.size()) ? m_calibTypes[index].category : QString{};
}

QString CalibrationService::calibTypeDesc(int index) const
{
    return (index >= 0 && index < m_calibTypes.size()) ? m_calibTypes[index].description : QString{};
}

QString CalibrationService::calibTypeLongDesc(int index) const
{
    return (index >= 0 && index < m_calibTypes.size()) ? m_calibTypes[index].longDesc : QString{};
}

QString CalibrationService::calibTypePreviewLabel(int index) const
{
    return (index >= 0 && index < m_calibTypes.size()) ? m_calibTypes[index].previewLabel : QString{};
}

int CalibrationService::calibTypeIndexById(const QString &id) const
{
    for (int i = 0; i < m_calibTypes.size(); ++i) {
        if (m_calibTypes[i].id == id)
            return i;
    }
    return -1;
}

int CalibrationService::calibTypeMode(int index) const
{
    if (index < 0 || index >= m_calibTypes.size())
        return -1;
    return m_calibTypes[index].calibMode;
}

bool CalibrationService::calibTypeImplemented(int index) const
{
    return (index >= 0 && index < m_calibTypes.size()) ? m_calibTypes[index].implemented : false;
}

bool CalibrationService::calibTypeStartable(int index) const
{
    return (index >= 0 && index < m_calibTypes.size()) ? m_calibTypes[index].startable : false;
}

QString CalibrationService::calibTypeUnavailableReason(int index) const
{
    return (index >= 0 && index < m_calibTypes.size()) ? m_calibTypes[index].unavailableReason : QString{};
}

// Phase 125 (CALIB-02): per-mode default range readback + user override.
// Defaults are the Phase 124 hardcoded seeds (retranslateCatalog); the user can
// override them via setCalibRange before startCalibration. The edited sweep
// then flows into SliceService::setCalibParams, replacing the hardcoded values.

double CalibrationService::calibTypeStart(int typeIndex) const
{
    return (typeIndex >= 0 && typeIndex < m_calibTypes.size()) ? m_calibTypes[typeIndex].calibStart : 0.0;
}

double CalibrationService::calibTypeEnd(int typeIndex) const
{
    return (typeIndex >= 0 && typeIndex < m_calibTypes.size()) ? m_calibTypes[typeIndex].calibEnd : 0.0;
}

double CalibrationService::calibTypeStep(int typeIndex) const
{
    return (typeIndex >= 0 && typeIndex < m_calibTypes.size()) ? m_calibTypes[typeIndex].calibStep : 0.0;
}

void CalibrationService::setCalibRange(int typeIndex, double start, double end, double step)
{
    if (typeIndex < 0 || typeIndex >= m_calibTypes.size()) return;
    // Reject non-finite overrides so a NaN never reaches the slice engine.
    if (!std::isfinite(start) || !std::isfinite(end) || !std::isfinite(step)) return;
    auto &calibType = m_calibTypes[typeIndex];
    calibType.calibStart = start;
    calibType.calibEnd = end;
    calibType.calibStep = step;
    qDebug("[Calib] range override type='%s' start=%.4f end=%.4f step=%.4f",
           calibType.id.toUtf8().constData(), start, end, step);
}

// -- WP2/WP3: unified parameter storage + save-step metadata ----------------

namespace {
struct PatternInputs {
    QList<double> speeds;
    QList<double> accelerations;
    QString error;
};

PatternInputs parsePatternInputs(const CalibrationType &type)
{
    PatternInputs result;
    if (type.calibMode != kCalibModePA_Pattern)
        return result;
    const auto parse = [](const QString &text, QList<double> &values) {
        if (text.trimmed().isEmpty())
            return true;
        for (const auto &group : text.split(QLatin1Char(','))) {
            if (group.trimmed().isEmpty())
                return false;
            for (const auto &token : group.simplified().split(QLatin1Char(' '))) {
                bool ok = false;
                const int value = token.toInt(&ok);
                if (!ok || value <= 0)
                    return false;
                values.append(value);
            }
        }
        return true;
    };
    if (!parse(type.patternSpeeds, result.speeds) || !parse(type.patternAccelerations, result.accelerations))
        result.error = CalibrationService::tr("速度和加速度请填写正整数，多个数值用英文逗号分隔。");
    else if (!result.speeds.empty() && !result.accelerations.empty()
             && *std::min_element(result.accelerations.cbegin(), result.accelerations.cend())
                <= *std::max_element(result.speeds.cbegin(), result.speeds.cend()))
        result.error = CalibrationService::tr("最小加速度必须大于最大速度。");
    return result;
}
}

QString CalibrationService::patternInputError(int typeIndex) const
{
    if (typeIndex < 0 || typeIndex >= m_calibTypes.size())
        return {};
    return parsePatternInputs(m_calibTypes[typeIndex]).error;
}

QVariant CalibrationService::calibParam(int typeIndex, const QString &fieldId) const
{
    if (typeIndex < 0 || typeIndex >= m_calibTypes.size())
        return {};
    const CalibrationType &t = m_calibTypes[typeIndex];
    if (fieldId == QLatin1String("start")) return t.calibStart;
    if (fieldId == QLatin1String("end")) return t.calibEnd;
    if (fieldId == QLatin1String("step")) return t.calibStep;
    if (t.calibMode == kCalibModePA_Pattern) {
        if (fieldId == QLatin1String("speeds")) return t.patternSpeeds;
        if (fieldId == QLatin1String("accelerations")) return t.patternAccelerations;
    }
    if (fieldId == QLatin1String("print_numbers")) return t.printNumbers;
    if (fieldId == QLatin1String("nozzle_based_resize")) return t.nozzleBasedResize;
    if (fieldId == QLatin1String("test_model")) return t.testModel;
    if (fieldId == QLatin1String("freq_start_x")) return t.freqStartX;
    if (fieldId == QLatin1String("freq_end_x")) return t.freqEndX;
    if (fieldId == QLatin1String("freq_start_y")) return t.freqStartY;
    if (fieldId == QLatin1String("freq_end_y")) return t.freqEndY;
    if (fieldId == QLatin1String("shaper_type")) return t.shaperType;
    return {};
}

bool CalibrationService::setCalibParam(int typeIndex, const QString &fieldId, const QVariant &value)
{
    if (typeIndex < 0 || typeIndex >= m_calibTypes.size())
        return false;
    CalibrationType &t = m_calibTypes[typeIndex];
    if (t.calibMode == kCalibModePA_Pattern
        && (fieldId == QLatin1String("speeds") || fieldId == QLatin1String("accelerations"))) {
        auto &text = fieldId == QLatin1String("speeds") ? t.patternSpeeds : t.patternAccelerations;
        text = value.toString();
        return true;
    }
    if (fieldId == QLatin1String("nozzle_based_resize") && (t.calibMode == kCalibModeTempTower || t.calibMode == kCalibModeVFA)) {
        t.nozzleBasedResize = value.toBool();
        return true;
    }
    if (fieldId == QLatin1String("start") || fieldId == QLatin1String("end")
        || fieldId == QLatin1String("step")
        || fieldId == QLatin1String("freq_start_x") || fieldId == QLatin1String("freq_end_x")
        || fieldId == QLatin1String("freq_start_y") || fieldId == QLatin1String("freq_end_y"))
    {
        bool ok = false;
        const double v = value.toDouble(&ok);
        if (!ok || !std::isfinite(v))
            return false;
        if (fieldId == QLatin1String("start")) t.calibStart = v;
        else if (fieldId == QLatin1String("end")) t.calibEnd = v;
        else if (fieldId == QLatin1String("step")) t.calibStep = v;
        else if (fieldId == QLatin1String("freq_start_x")) t.freqStartX = v;
        else if (fieldId == QLatin1String("freq_end_x")) t.freqEndX = v;
        else if (fieldId == QLatin1String("freq_start_y")) t.freqStartY = v;
        else t.freqEndY = v;
        return true;
    }
    if (fieldId == QLatin1String("print_numbers"))
    {
        t.printNumbers = value.toBool();
        return true;
    }
    if (fieldId == QLatin1String("test_model"))
    {
        bool ok = false;
        const int v = value.toInt(&ok);
        if (!ok || v < 0 || v >= qMax(1, t.testModelLabels.size()))
            return false;
        t.testModel = v;
        return true;
    }
    if (fieldId == QLatin1String("shaper_type"))
    {
        // Dialect membership is validated by the view model (it owns the
        // printer context); the service stores the chosen enum_values key.
        t.shaperType = value.toString();
        return true;
    }
    return false;
}

int CalibrationService::paramFieldCount(int typeIndex) const
{
    return (typeIndex >= 0 && typeIndex < m_calibTypes.size()) ? m_calibTypes[typeIndex].paramFields.size() : 0;
}

QString CalibrationService::paramFieldId(int typeIndex, int i) const
{
    return (typeIndex >= 0 && typeIndex < m_calibTypes.size() && i >= 0
            && i < m_calibTypes[typeIndex].paramFields.size())
               ? m_calibTypes[typeIndex].paramFields[i].id
               : QString{};
}

QString CalibrationService::paramFieldLabel(int typeIndex, int i) const
{
    return (typeIndex >= 0 && typeIndex < m_calibTypes.size() && i >= 0
            && i < m_calibTypes[typeIndex].paramFields.size())
               ? m_calibTypes[typeIndex].paramFields[i].label
               : QString{};
}

QString CalibrationService::paramFieldUnit(int typeIndex, int i) const
{
    return (typeIndex >= 0 && typeIndex < m_calibTypes.size() && i >= 0
            && i < m_calibTypes[typeIndex].paramFields.size())
               ? m_calibTypes[typeIndex].paramFields[i].unit
               : QString{};
}

double CalibrationService::paramFieldDefault(int typeIndex, int i) const
{
    return (typeIndex >= 0 && typeIndex < m_calibTypes.size() && i >= 0
            && i < m_calibTypes[typeIndex].paramFields.size())
               ? m_calibTypes[typeIndex].paramFields[i].defaultValue
               : 0.0;
}

int CalibrationService::paramFieldDecimals(int typeIndex, int i) const
{
    return (typeIndex >= 0 && typeIndex < m_calibTypes.size() && i >= 0
            && i < m_calibTypes[typeIndex].paramFields.size())
               ? m_calibTypes[typeIndex].paramFields[i].decimals
               : 2;
}

int CalibrationService::resultFieldCount(int typeIndex) const
{
    return (typeIndex >= 0 && typeIndex < m_calibTypes.size()) ? m_calibTypes[typeIndex].resultFields.size() : 0;
}

QString CalibrationService::resultFieldId(int typeIndex, int i) const
{
    return (typeIndex >= 0 && typeIndex < m_calibTypes.size() && i >= 0
            && i < m_calibTypes[typeIndex].resultFields.size())
               ? m_calibTypes[typeIndex].resultFields[i].id
               : QString{};
}

QString CalibrationService::resultFieldLabel(int typeIndex, int i) const
{
    return (typeIndex >= 0 && typeIndex < m_calibTypes.size() && i >= 0
            && i < m_calibTypes[typeIndex].resultFields.size())
               ? m_calibTypes[typeIndex].resultFields[i].label
               : QString{};
}

QString CalibrationService::resultFieldUnit(int typeIndex, int i) const
{
    return (typeIndex >= 0 && typeIndex < m_calibTypes.size() && i >= 0
            && i < m_calibTypes[typeIndex].resultFields.size())
               ? m_calibTypes[typeIndex].resultFields[i].unit
               : QString{};
}

int CalibrationService::resultFieldDecimals(int typeIndex, int i) const
{
    return (typeIndex >= 0 && typeIndex < m_calibTypes.size() && i >= 0
            && i < m_calibTypes[typeIndex].resultFields.size())
               ? m_calibTypes[typeIndex].resultFields[i].decimals
               : 2;
}

bool CalibrationService::writesPrinterPreset(int typeIndex) const
{
    return (typeIndex >= 0 && typeIndex < m_calibTypes.size()) ? m_calibTypes[typeIndex].writesPrinterPreset : false;
}

QString CalibrationService::beltTemperatureAsset(int start, int end)
{
    const auto path = QStringLiteral(":/qml/assets/calib/belt_temp_tower_%1_%2.stl").arg(start).arg(end);
    return QFile::exists(path) ? path : QString{};
}

int CalibrationService::testModelCount(int typeIndex) const
{
    return (typeIndex >= 0 && typeIndex < m_calibTypes.size()) ? m_calibTypes[typeIndex].testModelLabels.size() : 0;
}

QString CalibrationService::testModelLabel(int typeIndex, int i) const
{
    return (typeIndex >= 0 && typeIndex < m_calibTypes.size() && i >= 0
            && i < m_calibTypes[typeIndex].testModelLabels.size())
               ? m_calibTypes[typeIndex].testModelLabels[i]
               : QString{};
}

int CalibrationService::testModelDefault(int typeIndex) const
{
    // RadioGroup default selection 0 (Widgets/RadioGroup.cpp m_selectedIndex(0)):
    // Ringing Tower for every mode that carries test models.
    Q_UNUSED(typeIndex);
    return 0;
}

// --- Step accessors ---

int CalibrationService::stepCount(int typeIndex) const
{
    if (typeIndex < 0 || typeIndex >= m_calibTypes.size()) return 0;
    return m_calibTypes[typeIndex].steps.size();
}

QString CalibrationService::stepId(int typeIndex, int stepIndex) const
{
    if (typeIndex < 0 || typeIndex >= m_calibTypes.size()) return {};
    const auto &steps = m_calibTypes[typeIndex].steps;
    return (stepIndex >= 0 && stepIndex < steps.size()) ? steps[stepIndex].id : QString{};
}

QString CalibrationService::stepTitle(int typeIndex, int stepIndex) const
{
    if (typeIndex < 0 || typeIndex >= m_calibTypes.size()) return {};
    const auto &steps = m_calibTypes[typeIndex].steps;
    return (stepIndex >= 0 && stepIndex < steps.size()) ? steps[stepIndex].title : QString{};
}

QString CalibrationService::stepDesc(int typeIndex, int stepIndex) const
{
    if (typeIndex < 0 || typeIndex >= m_calibTypes.size()) return {};
    const auto &steps = m_calibTypes[typeIndex].steps;
    return (stepIndex >= 0 && stepIndex < steps.size()) ? steps[stepIndex].description : QString{};
}

// A single flow slice covers one pass, never the whole wizard.
static int flowPassStep(const CalibrationType &type, int pass, bool result)
{
    const auto id = pass == 1
        ? (result ? QStringLiteral("coarse_save") : QStringLiteral("cali"))
        : (result ? QStringLiteral("fine_save") : QStringLiteral("fine_cali"));
    for (int i = 0; i < type.steps.size(); ++i)
        if (type.steps[i].id == id)
            return i;
    return -1;
}

int CalibrationService::stepState(int typeIndex, int stepIndex) const
{
    // Align upstream StepCtrl: 0=pending, 1=active, 2=completed
    if (typeIndex < 0 || typeIndex >= m_calibTypes.size()) return 0;
    if (stepIndex < 0) return 0;
    const auto &steps = m_calibTypes[typeIndex].steps;
    if (stepIndex >= steps.size()) return 0;

    if (m_currentItem == typeIndex && m_calibTypes[typeIndex].calibMode == kCalibModeFlowRate
        && m_statusMap.value(typeIndex) == CalibrationStatus::Completed)
        return stepIndex <= m_currentStepIndex ? 2 : 0;
    // If the calibration type is completed, all steps are completed
    if (m_statusMap.value(typeIndex, CalibrationStatus::NotStarted) == CalibrationStatus::Completed)
        return 2;

    // Only the currently running calibration tracks step states
    if (m_isRunning && m_currentItem == typeIndex) {
        if (stepIndex < m_currentStepIndex) return 2;       // completed
        if (stepIndex == m_currentStepIndex) return 1;      // active
        return 0;                                           // pending
    }

    return 0; // pending for non-running calibrations
}

// --- Status ---

int CalibrationService::calibStatus(int typeIndex) const
{
    return (int)m_statusMap.value(typeIndex, CalibrationStatus::NotStarted);
}

void CalibrationService::setStatus(int typeIndex, CalibrationStatus status)
{
    if (!m_statusMap.contains(typeIndex)) return;
    if (m_statusMap[typeIndex] == status) return;
    m_statusMap[typeIndex] = status;
    emit statusChanged(typeIndex, (int)status);
}

// --- Actions ---

bool CalibrationService::ownsCalibrationModel(int mode) const
{
    if (!m_projectService || m_model.mode != mode || !m_model.objectId) return false;
    // The scene spans exactly the plates this run created (1 for every
    // non-split mode), each holding one calibration handle.
    if (m_projectService->plateCount() != m_model.plateCount) return false;
    if (!m_projectService->currentProjectPath().isEmpty()) return false;
    if (mode == kCalibModeFlowRate
        ? m_projectService->modelCount() <= 0
        : m_projectService->modelCount() != m_model.plateCount) return false;
    if (mode == kCalibModePA_Pattern) {
        for (int plate = 0; plate < m_model.plateCount; ++plate)
            if (m_projectService->plateObjectCount(plate) != 1) return false;
    }
    if (mode != kCalibModePA_Pattern
        && (m_model.source.isEmpty()
            || m_projectService->calibrationSource() != m_model.source)) return false;
    return m_projectService->objectStableId(0) == m_model.objectId
        && m_projectService->projectStateFingerprint() == m_model.fingerprint;
}

void CalibrationService::rememberCalibrationModel(int mode, const QString &asset, const QString &source)
{
    disconnect(m_modelEdited);
    m_model = {mode, asset, source, m_projectService->objectStableId(0),
               m_projectService->projectStateFingerprint(), m_projectService->plateCount()};
    // Rejected loads also publish projectChanged to refresh lastError.
    // Keep the last good model available until the document actually changes.
    m_modelEdited = connect(m_projectService, &ProjectService::projectChanged, this, [this] {
        if (!ownsCalibrationModel(m_model.mode)) {
            disconnect(m_modelEdited);
            m_model = {};
        }
    });
}

bool CalibrationService::ownsSlice() const
{
    return m_isRunning && m_sliceGeneration && m_sliceService
        && m_sliceGeneration == m_sliceService->sliceGeneration();
}

void CalibrationService::startCalibrationSlice()
{
    // beginSlice increments the generation before emitting its first signal.
    // Reserve it now so a direct slicingChanged handler can cancel immediately.
    m_sliceGeneration = m_sliceService->sliceGeneration() + 1;
    m_sliceService->startCurrentPlate(m_material);
}

void CalibrationService::startCalibrationSlice(const QList<int> &plates)
{
    // beginSlice increments the generation before emitting its first signal.
    // Reserve it now so a direct slicingChanged handler can cancel immediately.
    m_sliceGeneration = m_sliceService->sliceGeneration() + 1;
    m_sliceService->startCalibrationPlates(plates, m_material, m_runPatternPlan);
}

void CalibrationService::startCalibration(int itemIndex)
{
    startWithMaterial(itemIndex, {});
}

void CalibrationService::startWithMaterial(int itemIndex, const OWzx::CalibrationMaterial &material,
                                           double vfaLayerHeight, double vfaEnd, CalibrationHistoryContext history)
{
    if (m_isRunning) return;
    if (itemIndex < 0 || itemIndex >= m_calibTypes.size()) return;
    if (!m_calibTypes[itemIndex].startable) {
        qInfo("[Calib] '%s' is not startable: %s",
              m_calibTypes[itemIndex].id.toUtf8().constData(),
              m_calibTypes[itemIndex].unavailableReason.toUtf8().constData());
        return;
    }

    if (m_sliceService && (m_sliceService->slicing() || m_sliceService->exportBusy())) {
        emit calibrationFinished(false);
        return;
    }
    const int mode = m_calibTypes[itemIndex].calibMode;
    const auto &range = m_calibTypes[itemIndex];
    const auto pattern = parsePatternInputs(range);
    if (!pattern.error.isEmpty()) {
        emit calibrationFinished(false);
        return;
    }
    if (mode == kCalibModeVolSpeed
        && !OWzx::validVolumetricRange(range.calibStart, range.calibEnd, range.calibStep)) {
        emit calibrationFinished(false);
        return;
    }
    if (mode == kCalibModeVFA && (!OWzx::validVfaRange(range.calibStart,
            vfaEnd != 0 ? vfaEnd : range.calibEnd, range.calibStep)
            || !std::isfinite(vfaLayerHeight) || vfaLayerHeight < 0)) {
        emit calibrationFinished(false);
        return;
    }
    if (mode == kCalibModeTempTower
        && !OWzx::validTemperatureRange(range.calibStart, range.calibEnd, range.calibStep)) {
        emit calibrationFinished(false);
        return;
    }
    QString overhangAsset;
    if (mode == kCalibModeTempTower && range.testModel >= 1) {
        // The embossed numbers must match the requested range exactly.
        overhangAsset = beltTemperatureAsset(qRound(range.calibStart), qRound(range.calibEnd));
        if (overhangAsset.isEmpty()) {
            emit calibrationFinished(false);
            return;
        }
    }
    if (mode == kCalibModeRetract
        && !OWzx::validRetractionRange(range.calibStart, range.calibEnd, range.calibStep)) {
        emit calibrationFinished(false);
        return;
    }
    if (isPaMode(mode)
        && !OWzx::validPaRange(range.calibStart, range.calibEnd, range.calibStep)) {
        emit calibrationFinished(false);
        return;
    }
    const QString towerQrc = overhangAsset.isEmpty()
        ? towerModelQrcPathForMode(mode, m_flowRatePass, range.testModel) : overhangAsset;
    const bool needsIsolatedGeometry = mode == kCalibModePA_Pattern || !towerQrc.isEmpty();
    const bool flow = mode == kCalibModeFlowRate;
    // As in the editor, a packer may still be reading the current output.
    // An unaccepted request must leave its source and document alone.
    const auto projectBusy = [this] {
        return m_projectService && (m_projectService->loadInFlight() || m_projectService->isSaving()
            || m_projectService->isExportingGcode3mf() || m_projectService->isExportingProject3mf());
    };
    // Mutable: a PA pattern retry whose re-planned split no longer matches
    // the owned scene topology discards the scene and rebuilds below.
    bool owned = needsIsolatedGeometry && ownsCalibrationModel(mode);
    // Flow passes deliberately reload their coupon set. Other modes can
    // retry on the unmodified source because slicing transforms only a clone.
    bool reuse = owned && !flow && m_model.asset == towerQrc;
    if (needsIsolatedGeometry && m_projectService
        && (projectBusy()
            || (!owned && (m_projectService->modelCount() > 0 || m_projectService->hasPlateEdits()
                           || !m_projectService->currentProjectPath().isEmpty()
                           || !m_projectService->sourceFilePath().isEmpty())))) {
        // Upstream starts these jobs in a new calibration project. Until OWzx
        // owns an isolated model context, fail closed instead of replacing or
        // mutating the user's live workspace.
        qWarning("[Calib] calibration requires an empty workspace; live project preserved");
        emit calibrationFinished(false);
        return;
    }

    if (!range.handyModelId.isEmpty()) {
        // The editor imports synchronously and owns the undo snapshot.
        // No measurement or calibration result belongs to this operation.
        m_currentItem = -1;
        m_material = {};
        const bool imported = m_modelImporter && m_modelImporter(range.handyModelId);
        setStatus(itemIndex, imported ? CalibrationStatus::Completed : CalibrationStatus::NotStarted);
        emit calibrationFinished(imported);
        return;
    }

    // Reject busy slice/export before mutating run state or clearing results.
    if (m_sliceService && (m_sliceService->slicing() || m_sliceService->exportBusy())) {
        qWarning("[Calib] slice or export is busy; live work preserved");
        emit calibrationFinished(false);
        return;
    }

    auto calibType = range;
    const quint64 serial = ++m_runSerial;
    const auto currentRun = [this, serial] { return m_isRunning && serial == m_runSerial; };
    m_sliceGeneration = 0;
    m_runPlates.clear();
    m_runPatternPlan = {};
    m_material = material;
    if (!material.name.isEmpty()) history.filamentId = material.name;
    history.setNozzleDiameter(material.merged.value(QStringLiteral("nozzle_diameter")));
    m_runHistory = history;
    m_currentItem = itemIndex;
    m_progress = 0;
    m_currentStepIndex = flow ? flowPassStep(m_calibTypes[itemIndex], m_flowRatePass, false) : 0;
    m_isRunning = true;

    // Pattern planning can fail before beginSlice. Retire the owned sweep
    // before any observer can export it as the new run. Tower replacements
    // keep their current document until the asynchronous import commits.
    if (mode == kCalibModePA_Pattern && owned && m_sliceService) {
        m_sliceService->clearResults();
        if (!currentRun())
            return;
    }
    setStatus(itemIndex, CalibrationStatus::InProgress);
    if (!currentRun())
        return;
    emit isRunningChanged();
    if (!currentRun())
        return;
    emit progressChanged();
    if (!currentRun())
        return;
    emit stepChanged();

    if (!currentRun())
        return;
    bool dispatchedRealSlice = false;
    // v2.7 P1: real calibration via SliceService (path B, mirrors upstream CalibUtils::send_to_print).
    // Set Print.calib_params, run the full slice->export pipeline; GCode::do_export then takes the
    // Calib_PA_Line / Calib_Flow_Rate / Calib_Temp_Tower branch and auto-generates calib G-code.
    // We never construct CalibPressureAdvanceLine directly (its only construction site is inside
    // do_export, needing a live GCode engine).
    if (mode == kCalibModeVFA && vfaEnd != 0)
        calibType.calibEnd = vfaEnd;
    // WP3: the selected test model travels to the slice (upstream
    // Calib_Params::test_model picks the tower model at add_model time).
    const int testModel = calibType.testModel;
    qDebug("[Calib] starting real calibration: %s", calibType.id.toUtf8().constData());

    if (m_sliceService) {
        const QString projectName = QStringLiteral("calib_%1").arg(calibType.id);
        if (calibType.calibMode != 0) {
            emit calibrationSliceRequested(calibType.calibMode, calibType.calibStart, calibType.calibEnd,
                                           calibType.calibStep, calibType.printNumbers, projectName);

            if (!currentRun())
                return;
            if (m_sliceService->slicing() || m_sliceService->exportBusy()
                || (needsIsolatedGeometry && projectBusy()) || (owned && !ownsCalibrationModel(mode))) {
                onSliceFailed(QStringLiteral("Calibration project changed"));
                return;
            }

            // The pattern plans on EVERY start - fresh or retry. The
            // assignment must always match the current combination, and the
            // same stable plan travels to every plate's slice job.
            if (mode == kCalibModePA_Pattern) {
                Slic3r::Calib_Params sweep;
                sweep.mode = Slic3r::CalibMode::Calib_PA_Pattern;
                sweep.start = calibType.calibStart;
                sweep.end = calibType.calibEnd;
                sweep.step = calibType.calibStep;
                sweep.print_numbers = calibType.printNumbers;
                sweep.speeds.assign(pattern.speeds.cbegin(), pattern.speeds.cend());
                sweep.accelerations.assign(pattern.accelerations.cbegin(), pattern.accelerations.cend());
                m_runPatternPlan = m_sliceService->planCalibrationPatternPlates(sweep, material);
                if (m_runPatternPlan.plates <= 0) {
                    onSliceFailed(QStringLiteral("PA pattern does not fit any plate"));
                    return;
                }
                // A retry whose re-planned split no longer matches the owned
                // scene topology cannot reuse it: the stale plates would get
                // combinations they were never sized for. Discard the scene
                // and rebuild from the pristine workspace.
                if (owned && m_model.plateCount != m_runPatternPlan.plates) {
                    disconnect(m_modelEdited);
                    m_model = {};
                    m_projectService->clearProject();
                    if (!currentRun())
                        return;
                    owned = false;
                    reuse = false;
                }
            }
            // The pattern needs a printable handle. The slice overlay sizes
            // and positions it using the resolved nozzle, process and bed.
            if (mode == kCalibModePA_Pattern && !reuse) {
                if (!m_projectService || projectBusy()
                    || m_projectService->modelCount() || !m_projectService->currentProjectPath().isEmpty()
                    || !m_projectService->sourceFilePath().isEmpty() || m_projectService->hasPlateEdits()
                    || m_sliceService->slicing()
                    || m_sliceService->exportBusy()) {
                    onSliceFailed(QStringLiteral("PA pattern requires an empty, idle project"));
                    return;
                }
                const int patternPlates = m_runPatternPlan.plates;
                // Build the whole scene, then record it. Any failure restores
                // the pristine pre-creation workspace: a half-built
                // calibration scene never survives a failed start.
                int createdPlates = 0;
                for (; createdPlates < patternPlates - 1; ++createdPlates) {
                    if (!m_projectService->addPlate())
                        break;
                }
                bool sceneReady = createdPlates == patternPlates - 1;
                // One printable handle per plate. The slice job replaces the
                // cloned geometry wholesale; the cubes only satisfy the
                // sliceable-object gate.
                for (int plate = 0; sceneReady && plate < patternPlates; ++plate) {
                    if (!m_projectService->setCurrentPlateIndex(plate)
                        || m_projectService->addPrimitiveToPlate(0, {5, 5, 1}) < 0)
                        sceneReady = false;
                }
                if (!sceneReady) {
                    m_projectService->clearProject();
                    m_projectService->setCurrentPlateIndex(0);
                    onSliceFailed(QStringLiteral("PA pattern requires an empty, idle project"));
                    return;
                }
                m_projectService->setCurrentPlateIndex(0);
                rememberCalibrationModel(mode, {}, {});
                if (!currentRun())
                    return;
            }

            // Never run a tower sweep on ordinary plate geometry if loading
            // the required calibration asset failed or the project is busy.
            if (!towerQrc.isEmpty() && !reuse) {
                if (!m_projectService || m_projectService->loading() || m_projectService->isSaving()
                    || m_sliceService->slicing()) {
                    onSliceFailed(QStringLiteral("Calibration project unavailable"));
                    return;
                }
                const QString path = extractQrcToTempFile(towerQrc);
                if (path.isEmpty()) {
                    onSliceFailed(QStringLiteral("Missing calibration tower"));
                    return;
                }
                m_pendingCalibTowerLoad = true;
                const auto loaded = connect(m_projectService, &ProjectService::loadFinished, this,
                    [this, run = calibType, towerQrc, path, vfaLayerHeight, serial, project = m_projectService]
                    (bool ok, const QString &message) {
                        if (serial != m_runSerial || m_projectService != project) return;
                        // Adoption can precede cancellation. Keep only the exact
                        // model from this request retryable, never another load.
                        const bool adopted = ok && project->calibrationSource() == path;
                        if (adopted)
                            rememberCalibrationModel(run.calibMode, towerQrc, path);
                        if (!m_pendingCalibTowerLoad || !m_isRunning) return;
                        m_pendingCalibTowerLoad = false;
                        if (!adopted || !ownsCalibrationModel(run.calibMode) || !m_sliceService
                            || m_sliceService->slicing() || m_sliceService->exportBusy()) {
                            onSliceFailed(message);
                            return;
                        }
                        m_sliceService->setCalibParams(run.calibMode, run.calibStart, run.calibEnd,
                            run.calibStep, run.printNumbers, run.testModel, run.freqStartX,
                            run.freqEndX, run.freqStartY, run.freqEndY, run.shaperType, run.nozzleBasedResize, vfaLayerHeight);
                        startCalibrationSlice();
                    }, Qt::SingleShotConnection);
                const bool started = m_projectService->loadCalibrationModel(
                    path, owned ? m_model.source : QString{});
                if (!started) {
                    disconnect(loaded);
                    m_pendingCalibTowerLoad = false;
                    QFile::remove(path);
                    onSliceFailed(m_projectService->lastError());
                    return;
                }
                // The reader owns the input until loadFinished, even if
                // the calibration controller is cancelled in the meantime.
                connect(m_projectService, &ProjectService::loadFinished, m_projectService,
                        [path] { QFile::remove(path); }, Qt::SingleShotConnection);
                return;
            }

            if (!dispatchedRealSlice) {
                if (m_sliceService->slicing() || m_sliceService->exportBusy()) {
                    onSliceFailed(QStringLiteral("Calibration slice unavailable"));
                    return;
                }
                // Validate the entire sweep before arming one-shot parameters.
                // A rejected dispatch must not leak them into an ordinary slice.
                if (mode == kCalibModePA_Pattern) {
                    if (!ownsCalibrationModel(mode) || projectBusy()
                        || m_projectService->plateCount() != m_runPatternPlan.plates) {
                        onSliceFailed(QStringLiteral("Calibration project changed"));
                        return;
                    }
                    if (m_runPatternPlan.plates > 1)
                        for (int plate = 0; plate < m_runPatternPlan.plates; ++plate)
                            m_runPlates.append(plate);
                }
                m_sliceService->setCalibParams(calibType.calibMode, calibType.calibStart, calibType.calibEnd,
                                               calibType.calibStep, calibType.printNumbers, testModel,
                                               calibType.freqStartX, calibType.freqEndX,
                                               calibType.freqStartY, calibType.freqEndY,
                                               calibType.shaperType, calibType.nozzleBasedResize, vfaLayerHeight,
                                               pattern.speeds, pattern.accelerations);
                if (m_runPlates.isEmpty())
                    startCalibrationSlice();
                else
                    startCalibrationSlice(m_runPlates);
                dispatchedRealSlice = true;
                qDebug("[Calib] calib slice dispatched: mode=%d start=%.3f end=%.3f step=%.4f",
                       calibType.calibMode, calibType.calibStart, calibType.calibEnd, calibType.calibStep);
            }
        } else {
            qDebug("[Calib] type '%s' has no CalibMode mapping - mock only", calibType.id.toUtf8().constData());
        }
    } else {
        qDebug("[Calib] no SliceService - mock-only mode");
    }

    // v2.8 W7: only skip the mock timer when a real SliceService job was dispatched.
    // Unsupported calibration modes keep the fallback timer behavior.
    if (!dispatchedRealSlice)
    {
        m_timer->start();
    }
}

void CalibrationService::cancelCalibration()
{
    if (!m_isRunning) return;
    m_timer->stop();
    const auto serial = m_runSerial;
    const bool cancelSlice = ownsSlice() && m_sliceService->slicing();
    const bool cancelLoad = m_pendingCalibTowerLoad && m_projectService;
    // Settle all fields before a direct listener can retry. The one-shot
    // load callback can still record an already committed source.
    m_pendingCalibTowerLoad = false;
    m_isRunning = false;
    m_sliceGeneration = 0;
    m_progress = 0;
    m_currentStepIndex = -1;
    m_runPlates.clear();
    m_runPatternPlan = {};
    if (cancelSlice)
        m_sliceService->cancelSlice();
    if (cancelLoad)
        m_projectService->cancelCalibrationLoad();

    if (serial == m_runSerial && m_currentItem >= 0)
        setStatus(m_currentItem, CalibrationStatus::NotStarted);
    if (serial == m_runSerial)
        emit isRunningChanged();
    if (serial == m_runSerial)
        emit progressChanged();
    if (serial == m_runSerial)
        emit stepChanged();
}

void CalibrationService::goToStep(int stepIndex)
{
    if (!m_isRunning) return;
    if (m_currentItem < 0 || m_currentItem >= m_calibTypes.size()) return;

    int totalSteps = m_calibTypes[m_currentItem].steps.size();
    if (stepIndex < 0 || stepIndex >= totalSteps) return;

    m_currentStepIndex = stepIndex;
    // Recalculate progress based on step position
    m_progress = qMin(99, (int)((double)stepIndex / totalSteps * 100));
    emit progressChanged();
    emit stepChanged();
}

void CalibrationService::resetCalibration(int itemIndex)
{
    if (itemIndex < 0 || itemIndex >= m_calibTypes.size()) return;
    if (m_isRunning && m_currentItem == itemIndex) {
        cancelCalibration();
    }
    setStatus(itemIndex, CalibrationStatus::NotStarted);
}

// --- History accessors ---

int CalibrationService::historyCount() const
{
    return m_history.size();
}

QString CalibrationService::historyName(int index) const
{
    return (index >= 0 && index < m_history.size()) ? m_history[index].name : QString{};
}

QString CalibrationService::historyFilamentId(int index) const
{
    return (index >= 0 && index < m_history.size()) ? m_history[index].filamentId : QString{};
}

float CalibrationService::historyKValue(int index) const
{
    return (index >= 0 && index < m_history.size()) ? m_history[index].kValue : 0.0f;
}

float CalibrationService::historyFlowRate(int index) const
{
    return (index >= 0 && index < m_history.size()) ? m_history[index].flowRate : 0.0f;
}

float CalibrationService::historyNozzleDiameter(int index) const
{
    return (index >= 0 && index < m_history.size()) ? m_history[index].nozzleDiameter : 0.4f;
}

QString CalibrationService::historyTimestamp(int index) const
{
    return (index >= 0 && index < m_history.size()) ? m_history[index].timestamp : QString{};
}

QString CalibrationService::legacyHistoryTypeId(const CalibrationHistoryEntry &entry) const
{
    // Manual records have always been PA, even with a user-chosen name.
    if (entry.notes == QStringLiteral("manual entry"))
        return QStringLiteral("flow_dynamics");
    for (const auto &type : m_calibTypes)
        if (entry.name == type.name)
            return type.id;
    // Before typeId was persisted, switching UI language also changed the
    // identity. Recognize the shipped names of the four writable modes.
    static const QHash<QString, QString> legacyNames{
        {"Flow Dynamics", "flow_dynamics"}, {"流量动学", "flow_dynamics"},
        {"Fluss Dynamics", "flow_dynamics"}, {"Flux Dynamics", "flow_dynamics"},
        {"플로우 Dynamics", "flow_dynamics"}, {"フロー Dynamics", "flow_dynamics"},
        {"PA Pattern", "pa_pattern"}, {"V形模式", "pa_pattern"},
        {"PA Tower", "pa_tower"}, {"PA塔", "pa_tower"},
        {"Flow Rate", "flow_rate"}, {"流量比", "flow_rate"},
        {"Fluss Rate", "flow_rate"}, {"Flux Rate", "flow_rate"},
        {"플로우 Rate", "flow_rate"}, {"フロー Rate", "flow_rate"}
    };
    return legacyNames.value(entry.name);
}

bool CalibrationService::validHistoryReading(const CalibrationHistoryEntry &entry) const
{
    // Old clients could rename a guidance row. Match the invariant note
    // suffix, independent of both the old and the new display names.
    if (entry.hasRealReadback || entry.notes.endsWith(manualInterpretationNote(QString{}))
        || entry.notes.startsWith(QStringLiteral("printer preset updated (")))
        return false;
    const int mode = calibTypeMode(calibTypeIndexById(entry.typeId));
    if (mode == kCalibModeFlowRate)
        return std::isfinite(entry.flowRate) && entry.flowRate > 0;
    return isPaMode(mode) && entry.flowRate == 0
        && !entry.notes.startsWith(QStringLiteral("filament_flow_ratio ="))
        && (entry.notes != QStringLiteral("manual entry") || validManualHistoryK(entry.kValue))
        && std::isfinite(entry.kValue) && entry.kValue >= 0 && entry.kValue <= 2;
}

QString CalibrationService::historyTypeId(int index) const
{
    return index >= 0 && index < m_history.size() ? m_history[index].typeId : QString{};
}

bool CalibrationService::historyHasUserReading(int index) const
{
    return index >= 0 && index < m_history.size() && m_history[index].userReading;
}

bool CalibrationService::historyCanEditK(int index) const
{
    return historyHasUserReading(index)
        && isPaMode(calibTypeMode(calibTypeIndexById(m_history[index].typeId)));
}

bool CalibrationService::historyHasRealReadback(int index) const
{
    return (index >= 0 && index < m_history.size()) ? m_history[index].hasRealReadback : false;
}

QString CalibrationService::historyNotes(int index) const
{
    return (index >= 0 && index < m_history.size()) ? m_history[index].notes : QString{};
}

bool CalibrationService::historyUsesProjectFilament(int index) const
{
    return index >= 0 && index < m_history.size() && m_history[index].projectFilament;
}

bool CalibrationService::addHistoryEntry(const QString &name, const QString &filamentId,
                                              float kValue, float nozzleDiameter, const QString &timestamp,
                                              bool hasRealReadback, const QString &notes, float flowRate, bool projectFilament,
                                              const QString &typeId)
{
    CalibrationHistoryEntry entry;
    entry.name = name;
    entry.filamentId = filamentId;
    entry.projectFilament = projectFilament;
    entry.kValue = kValue;
    entry.flowRate = flowRate;
    entry.nozzleDiameter = nozzleDiameter;
    entry.timestamp = timestamp;
    entry.hasRealReadback = hasRealReadback;
    entry.notes = notes;
    entry.typeId = typeId.isNull() ? legacyHistoryTypeId(entry) : typeId;
    entry.userReading = validHistoryReading(entry);
    m_history.prepend(entry); // Most recent first
    if (!persistHistoryToDisk()) {
        m_history.removeFirst();
        return false;
    }
    emit historyChanged();
    return true;
}

bool CalibrationService::validManualHistoryK(float kValue)
{
    // CalibUtils::validate_input_k_value applies to manual history only.
    return std::isfinite(kValue) && kValue > 0.0f && kValue < 2.0f;
}

bool CalibrationService::deleteHistoryEntry(int index)
{
    if (index < 0 || index >= m_history.size()) return false;
    const auto removed = m_history.takeAt(index);
    if (!persistHistoryToDisk()) {
        m_history.insert(index, removed);
        return false;
    }
    emit historyChanged();
    return true;
}

bool CalibrationService::updateHistoryEntry(int index, const QString &name, float kValue)
{
    if (!historyCanEditK(index) || name.trimmed().isEmpty()
        || (kValue != m_history[index].kValue && !validManualHistoryK(kValue)))
        return false;
    auto &entry = m_history[index];
    if (entry.name == name && entry.kValue == kValue) return true;
    const auto previous = entry;
    entry.name = name;
    entry.kValue = kValue;
    if (!persistHistoryToDisk()) {
        entry = previous;
        return false;
    }
    emit historyChanged();
    return true;
}

bool CalibrationService::clearHistory()
{
    if (m_history.isEmpty()) return true;
    QList<CalibrationHistoryEntry> previous;
    previous.swap(m_history);
    if (!persistHistoryToDisk()) {
        m_history.swap(previous);
        return false;
    }
    emit historyChanged();
    return true;
}

// Phase 241 (PAGE-03): calibration history persistence. Upstream keeps the
// calibration history inside the printer's device profile
// (CaliHistoryPane/FlowCalibHeaderView read MachineObject::cali_history);
// the OWzx device channel is out of scope, so the history lands in a local
// JSON file under AppDataLocation instead. Same honest data: name,
// filament id, K value, nozzle diameter, timestamp, readback flag, notes.
QString CalibrationService::historyFilePath() const
{
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
           + QStringLiteral("/calibration_history.json");
}

void CalibrationService::loadHistoryFromDisk()
{
    QFile file(historyFilePath());
    if (!file.open(QIODevice::ReadOnly))
        return;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    file.close();
    if (!doc.isArray())
        return;
    m_history.clear();
    const QJsonArray array = doc.array();
    for (const QJsonValue &value : array) {
        const QJsonObject obj = value.toObject();
        CalibrationHistoryEntry entry;
        entry.name = obj.value(QStringLiteral("name")).toString();
        entry.projectFilament = obj.value(QStringLiteral("projectFilament")).toBool();
        entry.filamentId = obj.value(QStringLiteral("filamentId")).toString();
        entry.kValue = float(obj.value(QStringLiteral("kValue")).toDouble());
        entry.flowRate = float(obj.value(QStringLiteral("flowRate")).toDouble());
        entry.nozzleDiameter = float(obj.value(QStringLiteral("nozzleDiameter")).toDouble());
        entry.timestamp = obj.value(QStringLiteral("timestamp")).toString();
        entry.hasRealReadback = obj.value(QStringLiteral("hasRealReadback")).toBool(false);
        entry.notes = obj.value(QStringLiteral("notes")).toString();
        const bool legacy = !obj.contains(QStringLiteral("typeId"));
        entry.typeId = legacy ? legacyHistoryTypeId(entry) : obj.value(QStringLiteral("typeId")).toString();
        entry.userReading = (legacy || obj.value(QStringLiteral("userReading")).toBool())
            && obj.value(QStringLiteral("kValue")).isDouble() && validHistoryReading(entry);
        if (!entry.name.isEmpty())
            m_history.append(entry);
    }
    std::stable_sort(m_history.begin(), m_history.end(),
                     [](const CalibrationHistoryEntry &a, const CalibrationHistoryEntry &b) {
        return QDateTime::fromString(a.timestamp, Qt::ISODate)
             > QDateTime::fromString(b.timestamp, Qt::ISODate);
    });
    if (!m_history.isEmpty())
        emit historyChanged();
}

bool CalibrationService::persistHistoryToDisk() const
{
    QSaveFile file(historyFilePath());
    file.setDirectWriteFallback(false);
    if (!QDir().mkpath(QFileInfo(file.fileName()).absolutePath()) || !file.open(QIODevice::WriteOnly)) {
        qWarning() << "[Calib] Cannot open history file" << file.fileName() << file.errorString();
        return false;
    }
    QJsonArray array;
    // Persist the public newest-first order directly.
    for (const auto &e : m_history) {
        QJsonObject obj;
        obj.insert(QStringLiteral("name"), e.name);
        obj.insert(QStringLiteral("typeId"), e.typeId);
        obj.insert(QStringLiteral("userReading"), e.userReading);
        obj.insert(QStringLiteral("filamentId"), e.filamentId);
        obj.insert(QStringLiteral("projectFilament"), e.projectFilament);
        obj.insert(QStringLiteral("kValue"), double(e.kValue));
        obj.insert(QStringLiteral("flowRate"), double(e.flowRate));
        obj.insert(QStringLiteral("nozzleDiameter"), double(e.nozzleDiameter));
        obj.insert(QStringLiteral("timestamp"), e.timestamp);
        obj.insert(QStringLiteral("hasRealReadback"), e.hasRealReadback);
        obj.insert(QStringLiteral("notes"), e.notes);
        array.append(obj);
    }
    const auto bytes = QJsonDocument(array).toJson(QJsonDocument::Compact);
    if (file.write(bytes) != bytes.size() || !file.commit()) {
        qWarning() << "[Calib] Cannot save history file" << file.fileName() << file.errorString();
        return false;
    }
    return true;
}

// Phase 125 (CALIB-03): honest manual-interpretation guidance for the tower
// modes whose result is read from the physical print (band/layer inspection),
// not from a machine-readable marker. Upstream CalibUtils never auto-parses
// these outcomes either -- the user picks the best band by eye. We store this
// note in the history entry instead of a fabricated K so the UI can show
// "interpret the print manually" honestly.
QString CalibrationService::manualInterpretationNote(const QString &modeName)
{
    return QStringLiteral(
        "%1 result is read by inspecting the printed tower: choose the cleanest "
        "band/layer and apply that value to the filament preset. No K-value is "
        "auto-read back for this mode.").arg(modeName);
}

void CalibrationService::recordRunGuidance()
{
    // A PA sweep encodes test values. Only the user's choice is a result.
    const auto &type = m_calibTypes[m_currentItem];
    if (!isPaMode(type.calibMode))
        addHistoryEntry(type.name, m_runHistory.filamentId, 0.0f, m_runHistory.nozzleDiameter,
                        QDateTime::currentDateTime().toString(Qt::ISODate), false,
                        manualInterpretationNote(type.name), 0.0f, m_runHistory.projectFilament, type.id);
}

void CalibrationService::advanceStep()
{
    if (m_currentItem < 0 || m_currentItem >= m_calibTypes.size()) return;
    int totalSteps = m_calibTypes[m_currentItem].steps.size();
    if (m_currentStepIndex < totalSteps - 1) {
        m_currentStepIndex++;
        emit stepChanged();
    }
}

void CalibrationService::onTick()
{
    m_progress += 2;
    emit progressChanged();

    // Advance wizard step at key progress thresholds
    if (m_currentItem >= 0 && m_currentItem < m_calibTypes.size()) {
        int totalSteps = m_calibTypes[m_currentItem].steps.size();
        const int newStep = m_calibTypes[m_currentItem].calibMode == kCalibModeFlowRate
            ? flowPassStep(m_calibTypes[m_currentItem], m_flowRatePass, false)
            : qMin(totalSteps - 1, (int)((double)m_progress / 100.0 * totalSteps));
        if (newStep != m_currentStepIndex) {
            m_currentStepIndex = newStep;
            emit stepChanged();
        }
    }

    if (m_progress >= 100)
    {
        m_progress = 100;
        m_isRunning = false;
        m_timer->stop();

        if (m_currentItem >= 0) {
            const auto &type = m_calibTypes[m_currentItem];
            m_currentStepIndex = type.calibMode == kCalibModeFlowRate
                ? flowPassStep(type, m_flowRatePass, true) : type.steps.size() - 1;
            setStatus(m_currentItem, CalibrationStatus::Completed);
            emit stepChanged();

            recordRunGuidance();
        }

        emit isRunningChanged();
        emit calibrationFinished(true);
    }
}

// v2.8 W7: receive real progress from SliceService
void CalibrationService::onSliceProgressUpdated(int percent, const QString &label)
{
    Q_UNUSED(label);
    if (!m_isRunning || (m_sliceService && !ownsSlice())) return;
    const auto serial = m_runSerial;
    m_progress = qBound(0, percent, 100);
    emit progressChanged();
    if (!m_isRunning || serial != m_runSerial)
        return;

    // Advance wizard step based on progress
    if (m_currentItem >= 0 && m_currentItem < m_calibTypes.size()) {
        int totalSteps = m_calibTypes[m_currentItem].steps.size();
        const int newStep = m_calibTypes[m_currentItem].calibMode == kCalibModeFlowRate
            ? flowPassStep(m_calibTypes[m_currentItem], m_flowRatePass, false)
            : qMin(totalSteps - 1, (int)((double)m_progress / 100.0 * totalSteps));
        if (newStep != m_currentStepIndex) {
            m_currentStepIndex = newStep;
            emit stepChanged();
        }
    }
}

// v2.8 W7: slice finished callback
void CalibrationService::onSliceFinished(const QString &estimatedTime)
{
    Q_UNUSED(estimatedTime);
    if (!m_isRunning || (m_sliceService && !ownsSlice())) return;
    const auto serial = m_runSerial;
    m_progress = 100;
    m_isRunning = false;
    m_sliceGeneration = 0;
    m_timer->stop();
    m_runPlates.clear();
    m_runPatternPlan = {};

    if (m_currentItem >= 0) {
        const auto &type = m_calibTypes[m_currentItem];
        m_currentStepIndex = type.calibMode == kCalibModeFlowRate
            ? flowPassStep(type, m_flowRatePass, true) : type.steps.size() - 1;
        setStatus(m_currentItem, CalibrationStatus::Completed);
        // A direct status listener can already have started another sweep,
        // including one that failed synchronously during planning.
        if (serial != m_runSerial)
            return;
        emit stepChanged();
        if (serial != m_runSerial)
            return;
        recordRunGuidance();
    }

    if (serial == m_runSerial)
        emit isRunningChanged();
    if (serial == m_runSerial)
        emit calibrationFinished(true);
}

// v2.8 W7: slice failed callback
void CalibrationService::onSliceFailed(const QString &message)
{
    Q_UNUSED(message);
    if (!m_isRunning || m_pendingCalibTowerLoad) return;
    m_isRunning = false;
    m_sliceGeneration = 0;
    m_progress = 0;
    m_currentStepIndex = -1;
    m_timer->stop();
    m_runPlates.clear();
    m_runPatternPlan = {};

    const auto serial = m_runSerial;
    if (m_currentItem >= 0)
        setStatus(m_currentItem, CalibrationStatus::Failed);
    if (serial != m_runSerial)
        return;
    emit progressChanged();
    if (serial != m_runSerial)
        return;
    emit stepChanged();
    if (serial != m_runSerial)
        return;
    emit isRunningChanged();
    if (serial == m_runSerial)
        emit calibrationFinished(false);
}

void CalibrationService::setSliceService(SliceService *slice)
{
    if (m_sliceService == slice) return;
    if (m_isRunning)
        cancelCalibration();
    if (m_sliceService) {
        disconnect(m_sliceService, nullptr, this, nullptr);
    }
    m_sliceService = slice;
    if (m_sliceService) {
        connect(m_sliceService, &SliceService::progressUpdated,
                this, &CalibrationService::onSliceProgressUpdated);
        // Multi-plate runs finish through sliceAllCompleted; per-plate
        // sliceFinished signals are deflected while the run is in flight.
        connect(m_sliceService, &SliceService::sliceFinished,
                this, [this](const QString &estimatedTime) {
                    if (ownsSlice() && !m_runPlates.isEmpty())
                        return;
                    onSliceFinished(estimatedTime);
                });
        connect(m_sliceService, &SliceService::sliceFailed,
                this, [this](const QString &message) {
                    if (ownsSlice())
                        onSliceFailed(message);
                });
        // A plate error is diagnostic. Settle only after the service releases
        // the busy gate and accepts or discards the entire calibration batch.
        // All-failed and cancelled batches use sliceFailed above.
        connect(m_sliceService, &SliceService::sliceAllCompleted,
                this, [this](int succeeded, int failed) {
                    if (!m_isRunning || !ownsSlice() || m_runPlates.isEmpty())
                        return;
                    if (succeeded == m_runPlates.size() && failed == 0)
                        onSliceFinished(QString());
                    else
                        onSliceFailed(QStringLiteral("PA pattern plate slice failed"));
                });
        // A synchronous preflight failure never reaches beginSlice. A reset
        // cancels the active request and suppresses its completion signal.
        connect(m_sliceService, &SliceService::sliceStateChanged, this, [this] {
            if (m_isRunning && m_sliceGeneration && !ownsSlice())
                onSliceFailed(m_sliceService->statusLabel());
        });
    }
}

void CalibrationService::setProjectService(ProjectService *project)
{
    // Phase 197: weak reference; ProjectService owns its own lifetime
    // (created in BackendContext). We only store the pointer for the tower
    // loadFile() path; no signal wiring is needed because loadFile emits its
    // own loadFinished and we do not block on it here.
    if (m_projectService == project) return;
    if (m_isRunning)
        cancelCalibration();
    disconnect(m_modelEdited);
    m_model = {};
    m_projectService = project;
}

// Phase 197 + Phase 241 (PAGE-03): map a CalibMode to its bundled tower-model
// qrc path. Mirrors the per-mode add_model() call site in upstream Plater.cpp:
//   calib_temp            -> resources/calib/temperature_tower/temperature_tower.drc  (Plater.cpp:17521)
//   calib_max_vol_speed   -> resources/calib/volumetric_speed/SpeedTestStructure.drc (Plater.cpp:17703)
//   calib_VFA             -> resources/calib/vfa/vfa.drc (Plater.cpp:17849)
//   calib_retraction      -> resources/calib/retraction/retraction_tower.drc         (Plater.cpp:17778)
//   _calib_pa_tower       -> resources/calib/pressure_advance/tower_with_seam.drc    (Plater.cpp:17156)
//   calib_flow_rate       -> resources/calib/filament_flow/flowrate-test-passN.3mf   (Plater.cpp:9784-9791)
//   calib_pa (Line)       -> resources/calib/pressure_advance/pressure_advance_test.drc (Plater.cpp:16885)
// PA Line still needs its bundled model even though the engine draws the lines.
// PA Pattern generates geometry separately in CalibPressureAdvancePattern.
QString CalibrationService::towerModelQrcPathForMode(int calibMode, int flowRatePass, int testModel)
{
    switch (calibMode) {
        // v5.16 (CIRC-02): symbolic cases — the old ints 6/7/8/9 predate the
        // upstream enum shift and no longer match the dispatched modes.
        case kCalibModeTempTower: return QStringLiteral(":/qml/assets/calib/temperature_tower.drc");
        case kCalibModeVolSpeed: return QStringLiteral(":/qml/assets/calib/SpeedTestStructure.drc");
        case kCalibModeVFA: return QStringLiteral(":/qml/assets/calib/vfa.drc");
        case kCalibModeRetract: return QStringLiteral(":/qml/assets/calib/retraction_tower.drc");
        case kCalibModePA_Line: return QStringLiteral(":/qml/assets/calib/pressure_advance_test.drc");
        // Phase 241 (PAGE-03): PA Tower uses the upstream tower-with-seam
        // model; the engine sweeps PA per layer (GCode.cpp:3721).
        case kCalibModePA_Tower: return QStringLiteral(":/qml/assets/calib/tower_with_seam.drc");
        // WP3: the test model picks the tower like upstream add_model --
        // input shaping: ringing_tower.drc for test_model < 1, else
        // fast_tower_test.drc (Plater.cpp:17929-17932); cornering: 0 =
        // ringing_tower.drc, 1 = fast_tower_test.drc, 2 = SCV-V2.drc
        // (Plater.cpp:18060-18063). The SCV-V2 default is dropped per the
        // upstream RadioGroup default (index 0 = Ringing Tower).
        case kCalibModeISFreq:
        case kCalibModeISDamp:
            return testModel < 1 ? QStringLiteral(":/qml/assets/calib/ringing_tower.drc")
                                 : QStringLiteral(":/qml/assets/calib/fast_tower_test.drc");
        case kCalibModeCornering:
            return testModel == 0 ? QStringLiteral(":/qml/assets/calib/ringing_tower.drc")
                 : testModel == 1 ? QStringLiteral(":/qml/assets/calib/fast_tower_test.drc")
                                  : QStringLiteral(":/qml/assets/calib/SCV-V2.drc");
        // Phase 241 (PAGE-03): Flow Rate two-pass flow — pass1 coarse /
        // pass2 fine (upstream Plater.cpp:9784-9791 loads
        // flowrate-test-pass1.3mf / flowrate-test-pass2.3mf).
        case kCalibModeFlowRate:
            return flowRatePass == 2
                       ? QStringLiteral(":/qml/assets/calib/flowrate-test-pass2.3mf")
                       : QStringLiteral(":/qml/assets/calib/flowrate-test-pass1.3mf");
        default: return QString{};
    }
}

void CalibrationService::setFlowRatePass(int pass)
{
    // Phase 241 (PAGE-03): clamp to the two upstream passes (1=coarse, 2=fine).
    m_flowRatePass = (pass == 2) ? 2 : 1;
}

// Phase 241 (PAGE-03): symbolic mode accessors (see header). Keep these in
// sync with the kCalibMode* constants pinned at the top of this file.
int CalibrationService::calibModePaLine() { return kCalibModePA_Line; }
int CalibrationService::calibModePaPattern() { return kCalibModePA_Pattern; }
int CalibrationService::calibModePaTower() { return kCalibModePA_Tower; }
int CalibrationService::calibModeFlowRate() { return kCalibModeFlowRate; }

// Phase 197: libslic3r's Model::read_from_file uses plain filesystem I/O
// (load_stl/load_step via boost::nowide), so it cannot read Qt's virtual qrc
// path directly. We materialize the bundled resource into a temp file with the
// correct extension (load_step keys off the .step suffix, Model.cpp:213-215)
// and hand back the filesystem path. QTemporaryFile::close() + autoRemove
// semantics would delete the file before read_from_file runs, so we set
// autoRemove=false and remove it after loadFinished.
QString CalibrationService::extractQrcToTempFile(const QString &qrcPath)
{
    if (qrcPath.isEmpty()) return QString{};
    QFile in(qrcPath);
    if (!in.open(QIODevice::ReadOnly)) {
        qWarning("[Calib] tower extract: cannot open qrc %s",
                 qrcPath.toUtf8().constData());
        return QString{};
    }
    const QByteArray bytes = in.readAll();
    in.close();
    if (bytes.isEmpty()) {
        qWarning("[Calib] tower extract: empty qrc %s", qrcPath.toUtf8().constData());
        return QString{};
    }

    // Preserve the extension so load_step / load_stl dispatch correctly.
    const QString suffix = QFileInfo(qrcPath).suffix();
    QString templateName = QStringLiteral("calib_tower_XXXXXX");
    if (!suffix.isEmpty())
        templateName += QStringLiteral(".") + suffix;

    QTemporaryFile tmp(QDir::tempPath() + QDir::separator() + templateName);
    if (!tmp.open()) {
        qWarning("[Calib] tower extract: cannot create temp file");
        return QString{};
    }
    if (tmp.write(bytes) != bytes.size() || !tmp.flush()) {
        qWarning("[Calib] tower extract: short write to %s",
                 tmp.fileName().toUtf8().constData());
        return QString{};
    }
    tmp.setAutoRemove(false);
    tmp.close();
    qDebug("[Calib] tower extract: %s -> %s (%lld bytes)",
           qrcPath.toUtf8().constData(),
           tmp.fileName().toUtf8().constData(),
           static_cast<qint64>(bytes.size()));
    return tmp.fileName();
}
