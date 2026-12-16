#include "CalibrationService.h"
#include "VfaPlan.h"
#include <libslic3r/Flow.hpp>
#include "core/services/CalibrationRange.h"
#include "SliceService.h"
#include "SliceConfigBuilder.h"
#include <libslic3r/ParameterUtils.hpp>
#include "ProjectService.h"
#include <QTimer>
#include <QDateTime>
#include <QDebug>
#include <QFile>
#include <QDir>
#include <QTemporaryFile>
#include <QFileInfo>
#include <QTextStream>
#include <QRegularExpression>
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

QVariantList flowColumns(const QVariant &value)
{
    if (value.metaType().id() == QMetaType::QString && value.toString().contains(','))
        return QVariant(value.toString().split(',')).toList();
    return value.toList();
}

// Calibration runs on the primary tool. Resolve its column from the frozen
// machine and filament, even if the user has changed the active slot since.
int flowColumn(const OWzx::CalibrationMaterial &material, qsizetype count)
{
    if (count <= 1)
        return 0;
    if (material.merged.isEmpty())
        return -1;
    using namespace Slic3r;
    const auto config = OWzx::SliceConfigBuilder::makeResolvedPlateConfig(material.merged, nullptr);
    const auto *tools = config.option<ConfigOptionEnumsGeneric>("extruder_type");
    const auto *volumes = config.option<ConfigOptionEnumsGeneric>("nozzle_volume_type");
    if (!tools || tools->values.empty() || !volumes || volumes->values.empty())
        return -1;
    return get_index_for_extruder_parameter(config, "filament_flow_ratio", 0,
        ExtruderType(tools->get_at(0)), NozzleVolumeType(volumes->get_at(0)));
}
}

float OWzx::CalibrationMaterial::flowRatio() const
{
    const auto raw = filament.value(flowKey, merged.value(flowKey, 1.0));
    const auto columns = flowColumns(raw);
    return columns.isEmpty() ? raw.toFloat() : columns.value(flowColumn(*this, columns.size())).toFloat();
}

QVariant OWzx::CalibrationMaterial::withFlowRatio(const QVariant &ratios, float value) const
{
    auto columns = flowColumns(ratios);
    if (columns.isEmpty())
        return value;
    const int index = flowColumn(*this, columns.size());
    if (index < 0 || index >= columns.size())
        return {};
    columns[index] = value;
    return columns;
}

void OWzx::CalibrationMaterial::setFlowRatio(float value)
{
    const auto updated = withFlowRatio(filament.value(flowKey, merged.value(flowKey)), value);
    filament.insert(flowKey, updated);
    merged.insert(flowKey, updated);
}

// v5.16 (CIRC-02): upstream deleted Calib_Auto_PA_Line (cb35e89f) and the
// CalibMode enum shifted down by one. The previously hardcoded ints made every
// tower mode sweep the wrong axis (FlowRate=5 executed Temp_Tower, ..., 
// Retraction=9 matched nothing). Modes are now pinned by symbol only.
namespace {
constexpr int kCalibModePA_Line    = static_cast<int>(Slic3r::CalibMode::Calib_PA_Line);
constexpr int kCalibModePA_Pattern = static_cast<int>(Slic3r::CalibMode::Calib_PA_Pattern);
constexpr int kCalibModePA_Tower   = static_cast<int>(Slic3r::CalibMode::Calib_PA_Tower);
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
    initCalibrationCatalog();
    // Phase 241 (PAGE-03): restore persisted calibration history so the
    // history dialog survives restarts.
    loadHistoryFromDisk();
}

CalibrationService::~CalibrationService() = default;

void CalibrationService::initCalibrationCatalog()
{
    // Upstream CalibrationPanel uses CALI_MODE_COUNT = 2 tabs:
    //   PressureAdvanceWizard (Flow Dynamics / Calib_PA_Line)
    //   FlowRateWizard (Flow Rate / Calib_Flow_Rate)
    // Upstream CalibrationDialog provides hardware calibration:
    //   xcam_cali, bed_leveling, vibration, motor_noise
    // Upstream calib.hpp values are pinned symbolically at the top of this
    // file (kCalibMode*). v5.16 (CIRC-02): upstream deleted Calib_Auto_PA_Line
    // so the enum shifted; never restore the old ints (FlowRate was wrongly 5,
    // Retraction wrongly 9, etc.).
    //
    // We expose 7 calibration types covering both slice and hardware domains:
    //   6 software-sliceable modes (PA_Line, Flow_Rate, Temp_Tower,
    //     Vol_speed_Tower, VFA_Tower, Retraction_tower) dispatched via the
    //     generic calibMode!=0 path to SliceService -> libslic3r GCode branches.
    //   2 hardware modes (bed_leveling, vibration) kept unavailable.
    // Each type has 2-4 wizard steps aligned to upstream CalibrationWizard page chain:
    //   Start -> Preset -> Calibration -> [CoarseSave -> FineCalibration -> FineSave ->] Save
    //
    // Tech-debt: upstream CalibUtils loads dedicated test-tower models
    // (resources/calib/*.stl/.3mf/.step) and applies per-mode config overrides
    // (spiral_mode, wall_loops). Qt6 slices the current-plate geometry via
    // cloneCurrentPlateModel(). The GCode parameter sweep
    // (speed/temperature/retraction) works regardless of the tower shape; only
    // the precision geometry differs. Documented as deferred in 124-CONTEXT.md,
    // NOT a Phase 124 blocker. Phase 197 closes this gap for the four tower
    // modes (TempTower/Vol_speed/VFA/Retraction) by loading the bundled tower
    // model from qrc:/qml/assets/calib/ as an extra object on the current plate.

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

    // Phase 241 (PAGE-03): PA Pattern — upstream Plater::calib_pa routes
    // Calib_PA_Pattern to _calib_pa_pattern (Plater.cpp:9408), which builds
    // the pattern in-code via CalibPressureAdvancePattern (handle cube +
    // per-layer custom G-code) and applies the SuggestedConfigCalibPAPattern
    // overrides. OWzx mirrors the generation + dispatch with default config
    // values (documented delta: preset-derived accel/jerk normalization is
    // upstream-only; the sweep geometry itself is engine-generated).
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
    tempTower.steps = {
        {"start",  tr("Introduction"), tr("Learn when to use Temp Tower calibration.")},
        {"preset", tr("Select Filament"), tr("Choose filament and temperature range.")},
        {"cali",   tr("Calibrate"), tr("Send temperature tower calibration to slicer.")},
        {"save",   tr("Save Result"), tr("Review selected temperature and save result.")}
    };

    CalibrationType bedLeveling;
    bedLeveling.id = "bed_leveling";
    // F4a (R1C-01 partial): Tolerance Test — upstream MainFrame.cpp:3798-3805
    // simply loads resources/calib/tolerance_test/CrealityToleranceTest.stl
    // into a fresh calibration project (no sweep, manual interpretation).
    // Ported as a load-only entry; the other six CP5 fork towers
    // (Limit_Speed/Acceleration/Jitter/Dec_Acc/Fan/XY_Offset) need the
    // CalibUtils fork generators and stay deferred (ledger §10.2).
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
    toleranceTest.loadOnly = true;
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
    inputShapingFreq.calibStart = 0.0;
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
        {QStringLiteral("start"), tr("Damp"), QString(), 0.15, 3},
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

    m_calibTypes = {
        flowDynamics, paPattern, paTower, flowRate, tempTower,
        toleranceTest, // F4a: load-only upstream Tolerance Test
        bedLeveling, vibration,
        maxVolSpeed, vfaTower, retractionTune,
        inputShapingFreq, inputShapingDamp, cornering
    };

    // Initialize all statuses as NotStarted
    for (int i = 0; i < m_calibTypes.size(); ++i)
        m_statusMap[i] = CalibrationStatus::NotStarted;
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
// Defaults are the Phase 124 hardcoded seeds (initCalibrationCatalog); the user can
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

QVariant CalibrationService::calibParam(int typeIndex, const QString &fieldId) const
{
    if (typeIndex < 0 || typeIndex >= m_calibTypes.size())
        return {};
    const CalibrationType &t = m_calibTypes[typeIndex];
    if (fieldId == QLatin1String("start")) return t.calibStart;
    if (fieldId == QLatin1String("end")) return t.calibEnd;
    if (fieldId == QLatin1String("step")) return t.calibStep;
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

void CalibrationService::startCalibration(int itemIndex)
{
    startWithMaterial(itemIndex, {});
}

void CalibrationService::startWithMaterial(int itemIndex, const OWzx::CalibrationMaterial &material,
                                           double vfaLayerHeight, double vfaEnd)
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
    if (mode == kCalibModeRetract
        && !OWzx::validRetractionRange(range.calibStart, range.calibEnd, range.calibStep)) {
        emit calibrationFinished(false);
        return;
    }
    if (mode == kCalibModePA_Tower
        && !OWzx::validPaTowerRange(range.calibStart, range.calibEnd, range.calibStep)) {
        emit calibrationFinished(false);
        return;
    }
    const bool needsIsolatedGeometry = mode == kCalibModePA_Pattern
        || !towerModelQrcPathForMode(mode, m_flowRatePass).isEmpty();
    const bool flow = mode == kCalibModeFlowRate;
    const bool ownsFlowModel = flow && m_projectService && !m_flowSource.isEmpty()
        && m_projectService->sourceFilePath() == m_flowSource
        && m_projectService->projectStateFingerprint() == m_flowFingerprint;
    if (needsIsolatedGeometry && m_projectService && m_projectService->modelCount() > 0 && !ownsFlowModel) {
        // Upstream starts these jobs in a new calibration project. Until OWzx
        // owns an isolated model context, fail closed instead of replacing or
        // mutating the user's live workspace.
        qWarning("[Calib] calibration requires an empty workspace; live project preserved");
        emit calibrationFinished(false);
        return;
    }

    // F4a: load-only entries (Tolerance Test) just bring in the bundled
    // model — no calib params, no slice (upstream add_model semantics).
    if (m_calibTypes[itemIndex].loadOnly) {
        const QString qrc = QStringLiteral(":/qml/assets/calib/tolerance_test.stl");
        const QString tempPath = extractQrcToTempFile(qrc);
        if (tempPath.isEmpty() || !m_projectService || !m_projectService->loadFile(tempPath)) {
            qWarning("[Calib] tolerance test model load failed");
            emit calibrationFinished(false);
            return;
        }
        setStatus(itemIndex, CalibrationStatus::Completed);
        emit calibrationFinished(true);
        return;
    }

    m_material = material;
    m_currentItem = itemIndex;
    m_progress = 0;
    m_currentStepIndex = flow ? flowPassStep(m_calibTypes[itemIndex], m_flowRatePass, false) : 0;
    m_isRunning = true;

    setStatus(itemIndex, CalibrationStatus::InProgress);
    emit isRunningChanged();
    emit progressChanged();
    emit stepChanged();

    bool dispatchedRealSlice = false;
    // v2.7 P1: real calibration via SliceService (path B, mirrors upstream CalibUtils::send_to_print).
    // Set Print.calib_params, run the full slice->export pipeline; GCode::do_export then takes the
    // Calib_PA_Line / Calib_Flow_Rate / Calib_Temp_Tower branch and auto-generates calib G-code.
    // We never construct CalibPressureAdvanceLine directly (its only construction site is inside
    // do_export, needing a live GCode engine).
    auto calibType = m_calibTypes[itemIndex];
    if (mode == kCalibModeVolSpeed
        && !OWzx::validVolumetricRange(range.calibStart, range.calibEnd, range.calibStep)) {
        emit calibrationFinished(false);
        return;
    }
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

            // Phase 241 (PAGE-03): PA Pattern bypasses the tower-model path —
            // its geometry + sweep come from in-code generation
            // (CalibPressureAdvancePattern), mirroring upstream
            // Plater::_calib_pa_pattern (Plater.cpp:9418-9563).
            if (calibType.calibMode == kCalibModePA_Pattern) {
                if (generateAndDispatchPaPattern(projectName)) {
                    dispatchedRealSlice = true;
                } else {
                    qWarning("[Calib] PA pattern generation failed - aborting");
                    setStatus(itemIndex, CalibrationStatus::Failed);
                    m_isRunning = false;
                    emit isRunningChanged();
                    emit calibrationFinished(false);
                    return;
                }
            }

            // Never run a tower sweep on ordinary plate geometry if loading
            // the required calibration asset failed or the project is busy.
            const QString towerQrc = towerModelQrcPathForMode(calibType.calibMode, m_flowRatePass, testModel);
            if (!towerQrc.isEmpty()) {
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
                    [this, run = calibType, flow, path, vfaLayerHeight](bool ok, const QString &message) {
                        if (!m_pendingCalibTowerLoad) return;
                        m_pendingCalibTowerLoad = false;
                        if (!ok || !m_sliceService || m_sliceService->slicing() || m_sliceService->exportBusy()) {
                            onSliceFailed(message);
                            return;
                        }
                        if (flow) {
                            disconnect(m_flowEdited);
                            m_flowSource = path;
                            m_flowFingerprint = m_projectService->projectStateFingerprint();
                            m_flowEdited = connect(m_projectService, &ProjectService::projectChanged,
                                this, [this] { m_flowSource.clear(); }, Qt::SingleShotConnection);
                        }
                        m_sliceService->setCalibParams(run.calibMode, run.calibStart, run.calibEnd,
                            run.calibStep, run.printNumbers, run.testModel, run.freqStartX,
                            run.freqEndX, run.freqStartY, run.freqEndY, run.shaperType, run.nozzleBasedResize, vfaLayerHeight);
                        m_sliceService->startCurrentPlate(m_material);
                    }, Qt::SingleShotConnection);
                const bool isolated = flow || mode == kCalibModeTempTower || mode == kCalibModeVFA
                    || mode == kCalibModeVolSpeed || mode == kCalibModeRetract
                    || mode == kCalibModePA_Tower;
                const bool started = isolated
                    ? m_projectService->loadCalibrationModel(path, ownsFlowModel ? m_flowSource : QString{})
                    : m_projectService->loadFile(path);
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
                m_sliceService->setCalibParams(calibType.calibMode, calibType.calibStart, calibType.calibEnd,
                                               calibType.calibStep, calibType.printNumbers, testModel,
                                               calibType.freqStartX, calibType.freqEndX,
                                               calibType.freqStartY, calibType.freqEndY,
                                               calibType.shaperType);
                m_sliceService->startCurrentPlate(m_material);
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
    m_isRunning = false;

    // Phase 197: if a dedicated tower-model load is in flight, drop the
    // one-shot loadFinished connection so the deferred slice never starts.
    if (m_pendingCalibTowerLoad && m_projectService) {
        disconnect(m_projectService, &ProjectService::loadFinished, this, nullptr);
        m_projectService->cancelLoad();
    }
    m_pendingCalibTowerLoad = false;

    // Revert to NotStarted on cancel
    if (m_currentItem >= 0)
        setStatus(m_currentItem, CalibrationStatus::NotStarted);

    m_progress = 0;
    m_currentStepIndex = -1;
    emit isRunningChanged();
    emit progressChanged();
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

bool CalibrationService::historyHasRealReadback(int index) const
{
    return (index >= 0 && index < m_history.size()) ? m_history[index].hasRealReadback : false;
}

QString CalibrationService::historyNotes(int index) const
{
    return (index >= 0 && index < m_history.size()) ? m_history[index].notes : QString{};
}

void CalibrationService::addHistoryEntry(const QString &name, const QString &filamentId,
                                              float kValue, float nozzleDiameter, const QString &timestamp,
                                              bool hasRealReadback, const QString &notes, float flowRate)
{
    CalibrationHistoryEntry entry;
    entry.name = name;
    entry.filamentId = filamentId;
    entry.kValue = kValue;
    entry.flowRate = flowRate;
    entry.nozzleDiameter = nozzleDiameter;
    entry.timestamp = timestamp;
    entry.hasRealReadback = hasRealReadback;
    entry.notes = notes;
    m_history.prepend(entry); // Most recent first
    // Phase 241 (PAGE-03): history survives restarts (JSON in AppData).
    persistHistoryToDisk();
    emit historyChanged();
}

void CalibrationService::clearHistory()
{
    if (m_history.isEmpty()) return;
    m_history.clear();
    persistHistoryToDisk();
    emit historyChanged();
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
        entry.filamentId = obj.value(QStringLiteral("filamentId")).toString();
        entry.kValue = float(obj.value(QStringLiteral("kValue")).toDouble());
        entry.flowRate = float(obj.value(QStringLiteral("flowRate")).toDouble());
        entry.nozzleDiameter = float(obj.value(QStringLiteral("nozzleDiameter")).toDouble());
        entry.timestamp = obj.value(QStringLiteral("timestamp")).toString();
        entry.hasRealReadback = obj.value(QStringLiteral("hasRealReadback")).toBool(false);
        entry.notes = obj.value(QStringLiteral("notes")).toString();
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

void CalibrationService::persistHistoryToDisk()
{
    QDir().mkpath(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation));
    QJsonArray array;
    // Persist the public newest-first order directly.
    for (const auto &e : m_history) {
        QJsonObject obj;
        obj.insert(QStringLiteral("name"), e.name);
        obj.insert(QStringLiteral("filamentId"), e.filamentId);
        obj.insert(QStringLiteral("kValue"), double(e.kValue));
        obj.insert(QStringLiteral("flowRate"), double(e.flowRate));
        obj.insert(QStringLiteral("nozzleDiameter"), double(e.nozzleDiameter));
        obj.insert(QStringLiteral("timestamp"), e.timestamp);
        obj.insert(QStringLiteral("hasRealReadback"), e.hasRealReadback);
        obj.insert(QStringLiteral("notes"), e.notes);
        array.append(obj);
    }
    QFile file(historyFilePath());
    if (!file.open(QIODevice::WriteOnly)) {
        qWarning("[Calib] cannot write history file: %s",
                 historyFilePath().toUtf8().constData());
        return;
    }
    file.write(QJsonDocument(array).toJson(QJsonDocument::Compact));
    file.close();
}

// Phase 125 (CALIB-03): parse the last PA K-value the slice engine wrote into
// the generated G-code. Mirrors upstream GCodeWriter::set_pressure_advance
// (GCodeWriter.cpp:370-392) which emits one of:
//   Marlin/BBL   -> "M900 K<value> [L1000 M10 ] ; Override pressure advance"
//   Klipper      -> "SET_PRESSURE_ADVANCE ADVANCE=<value>"
//   RepRap       -> "M572 D0 S<value>"
//   Repetier     -> "M233 X<value> Y<value>"
// We scan the whole file and keep the LAST match (the engine writes the final
// PA value last, after any per-layer overrides). Returns false when no marker
// is present (the honest "no machine-readable readback" case for non-PA modes
// or a failed slice). Reference: upstream CalibUtils never reads the K back
// from G-code -- it stores the configured value -- so this is the OWzx-native
// readback path that closes the CALIB-03 mock gap.
bool CalibrationService::parsePressureAdvanceFromGcode(const QString &gcodePath, float &outK)
{
    if (gcodePath.isEmpty()) return false;
    QFile file(gcodePath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        qWarning("[Calib] PA readback: cannot open gcode %s",
                 gcodePath.toUtf8().constData());
        return false;
    }

    // Order matters: check the Klipper/RepRap/Repetier patterns BEFORE the
    // generic M900 K so a flavor that emits a different marker still matches.
    // Each regex is anchored to the start of a G-code line (after optional
    // whitespace) and requires the numeric value immediately after the prefix
    // (mirrors the exact string GCodeWriter writes).
    static const QRegularExpression patterns[] = {
        // Klipper: "SET_PRESSURE_ADVANCE ADVANCE=0.045"
        QRegularExpression(QStringLiteral("(?:^|\\n)\\s*SET_PRESSURE_ADVANCE\\s+ADVANCE=([0-9]+(?:\\.[0-9]+)?)")),
        // RepRap: "M572 D0 S0.045"
        QRegularExpression(QStringLiteral("(?:^|\\n)\\s*M572\\s+D0\\s+S([0-9]+(?:\\.[0-9]+)?)")),
        // Repetier: "M233 X0.045 Y..." (X is the K/linear component)
        QRegularExpression(QStringLiteral("(?:^|\\n)\\s*M233\\s+X([0-9]+(?:\\.[0-9]+)?)")),
        // Marlin/BBL: "M900 K0.045" (optionally followed by L1000 M10)
        QRegularExpression(QStringLiteral("(?:^|\\n)\\s*M900\\s+K([0-9]+(?:\\.[0-9]+)?)")),
    };

    bool found = false;
    float lastK = 0.0f;
    QTextStream in(&file);
    in.setEncoding(QStringConverter::Utf8);
    while (!in.atEnd()) {
        const QString line = in.readLine();
        for (const auto &re : patterns) {
            const QRegularExpressionMatch m = re.match(line);
            if (m.hasMatch()) {
                bool ok = false;
                const float v = m.captured(1).toFloat(&ok);
                if (ok && v >= 0.0f) {
                    lastK = v;
                    found = true;
                }
                break; // a line matches at most one flavor
            }
        }
    }

    if (found) {
        outK = lastK;
        qDebug("[Calib] PA readback: parsed K=%.4f from %s",
               outK, gcodePath.toUtf8().constData());
    } else {
        qDebug("[Calib] PA readback: no M900 K / SET_PRESSURE_ADVANCE marker in %s",
               gcodePath.toUtf8().constData());
    }
    return found;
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

            // Phase 125 (CALIB-03): the mock-timer path has no real G-code to
            // parse (no SliceService dispatched), so we never fabricate a K.
            // Store the honest manual-interpretation note instead -- the user
            // reads the calibration print by eye (mirrors upstream CalibUtils,
            // which has no auto-readback for the timer-only fallback either).
            const int mode = m_calibTypes[m_currentItem].calibMode;
            if (mode != kCalibModePA_Pattern && mode != kCalibModePA_Tower) {
                addHistoryEntry(
                    m_calibTypes[m_currentItem].name,
                    m_material.name,
                    0.0f,
                    0.4f,
                    QDateTime::currentDateTime().toString(Qt::ISODate),
                    false,
                    manualInterpretationNote(m_calibTypes[m_currentItem].name)
                );
            }
        }

        emit isRunningChanged();
        emit calibrationFinished(true);
    }
}

// v2.8 W7: receive real progress from SliceService
void CalibrationService::onSliceProgressUpdated(int percent, const QString &label)
{
    Q_UNUSED(label);
    if (!m_isRunning || m_pendingCalibTowerLoad) return;
    m_progress = qBound(0, percent, 100);
    emit progressChanged();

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
    if (!m_isRunning || m_pendingCalibTowerLoad) return;
    m_progress = 100;
    m_isRunning = false;
    m_timer->stop();

    if (m_currentItem >= 0) {
        const auto &type = m_calibTypes[m_currentItem];
        m_currentStepIndex = type.calibMode == kCalibModeFlowRate
            ? flowPassStep(type, m_flowRatePass, true) : type.steps.size() - 1;
        setStatus(m_currentItem, CalibrationStatus::Completed);
        emit stepChanged();

        // Phase 125 (CALIB-03) + Phase 241 (PAGE-03): real K-value readback
        // replaces the mock 0.04f + item*0.01. For the PA modes (PA_Line,
        // PA_Pattern, PA_Tower) the slice engine wrote an M900 K /
        // SET_PRESSURE_ADVANCE marker into the generated G-code; we parse it
        // now and store the REAL value with hasRealReadback=true. For every
        // other mode (FlowRate/TempTower/Vol_speed/VFA/Retraction) the
        // outcome is read from the physical print (band/layer inspection)
        // -- upstream CalibUtils never auto-parses those either -- so we
        // store the honest manual-interpretation note with kValue=0 and
        // hasRealReadback=false. No fabricated values.
        const int calibMode = m_calibTypes[m_currentItem].calibMode;
        const QString modeName = m_calibTypes[m_currentItem].name;
        float realK = 0.0f;
        bool parsed = false;
        if ((calibMode == kCalibModePA_Line || calibMode == kCalibModePA_Pattern
             || calibMode == kCalibModePA_Tower)
            && m_sliceService) {
            const QString gcodePath = m_sliceService->outputPath();
            parsed = parsePressureAdvanceFromGcode(gcodePath, realK);
        }

        const bool requiresUserSelection = calibMode == kCalibModePA_Pattern
            || calibMode == kCalibModePA_Tower;
        if (requiresUserSelection) {
            // Upstream saves Pattern/Tower only after the user selects the best
            // row or height. The sweep endpoint is not a measured result.
        } else if (parsed) {
            addHistoryEntry(
                modeName,
                m_material.name,
                realK,
                0.4f,
                QDateTime::currentDateTime().toString(Qt::ISODate),
                true,                                       // hasRealReadback
                QStringLiteral("PA K-value read back from sliced G-code (M900 K / SET_PRESSURE_ADVANCE).")
            );
        } else {
            // Honest path: no machine-readable marker (non-PA mode, or PA slice
            // that produced no marker). Document that the user interprets the
            // print manually; never store a fabricated K.
            addHistoryEntry(
                modeName,
                m_material.name,
                0.0f,
                0.4f,
                QDateTime::currentDateTime().toString(Qt::ISODate),
                false,                                      // no machine-readable readback
                manualInterpretationNote(modeName)
            );
        }
    }

    emit isRunningChanged();
    emit calibrationFinished(true);
}

// v2.8 W7: slice failed callback
void CalibrationService::onSliceFailed(const QString &message)
{
    Q_UNUSED(message);
    if (!m_isRunning || m_pendingCalibTowerLoad) return;
    m_isRunning = false;
    m_timer->stop();

    if (m_currentItem >= 0) {
        setStatus(m_currentItem, CalibrationStatus::Failed);
    }

    emit isRunningChanged();
    emit calibrationFinished(false);
}

void CalibrationService::setSliceService(SliceService *slice)
{
    if (m_sliceService == slice) return;
    if (m_sliceService) {
        disconnect(m_sliceService, nullptr, this, nullptr);
    }
    m_sliceService = slice;
    if (m_sliceService) {
        connect(m_sliceService, &SliceService::progressUpdated,
                this, &CalibrationService::onSliceProgressUpdated);
        connect(m_sliceService, &SliceService::sliceFinished,
                this, &CalibrationService::onSliceFinished);
        connect(m_sliceService, &SliceService::sliceFailed,
                this, &CalibrationService::onSliceFailed);
    }
}

void CalibrationService::setProjectService(ProjectService *project)
{
    // Phase 197: weak reference; ProjectService owns its own lifetime
    // (created in BackendContext). We only store the pointer for the tower
    // loadFile() path; no signal wiring is needed because loadFile emits its
    // own loadFinished and we do not block on it here.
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
// The bundled copies live under qrc:/qml/assets/calib/ (registered in
// qml.qrc). PA_Line (engine-drawn lines) and PA_Pattern (in-code generated)
// intentionally have no tower model here: their geometry is generated by the
// slicing engine / CalibPressureAdvancePattern, so those modes keep using the
// current-plate geometry / the generation path.
QString CalibrationService::towerModelQrcPathForMode(int calibMode, int flowRatePass, int testModel)
{
    switch (calibMode) {
        // v5.16 (CIRC-02): symbolic cases — the old ints 6/7/8/9 predate the
        // upstream enum shift and no longer match the dispatched modes.
        case kCalibModeTempTower: return QStringLiteral(":/qml/assets/calib/temperature_tower.drc");
        case kCalibModeVolSpeed: return QStringLiteral(":/qml/assets/calib/SpeedTestStructure.drc");
        case kCalibModeVFA: return QStringLiteral(":/qml/assets/calib/vfa.drc");
        case kCalibModeRetract: return QStringLiteral(":/qml/assets/calib/retraction_tower.drc");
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

// Phase 241 (PAGE-03): in-code PA Pattern generation, mirroring upstream
// Plater::_calib_pa_pattern (Plater.cpp:9418-9563). The upstream flow:
// add a handle cube, apply the SuggestedConfigCalibPAPattern overrides
// (retraction off, fixed accel/jerk, optimal PA speed), construct
// CalibPressureAdvancePattern over the full config, and let it write the
// pattern into the model as per-layer custom G-code (consumed by
// Print.cpp:470 through model.plates_custom_gcodes). OWzx mirrors the
// generation with default-config values. Documented deltas: (a) the preset-
// derived accel/jerk normalization collapses to engine defaults, (b) the
// anchor is a regular printable cube primitive instead of an INVALID-type
// handle cube (the pattern itself is drawn entirely by the generated custom
// G-code, the cube only anchors the print).
bool CalibrationService::generateAndDispatchPaPattern(const QString &projectName)
{
    if (!m_projectService || !m_sliceService)
        return false;
    Slic3r::Model *model = m_projectService->rawModel();
    if (!model)
        return false;

    try {
        // Anchor object: upstream adds a Cube handle first
        // (Plater.cpp:9421 load_generic_subobject("Cube", INVALID)).
        if (model->objects.empty() || model->objects.front()->volumes.empty())
            if (m_projectService->addPrimitiveToPlate(0) < 0)
                return false;

        const auto &calibType = m_calibTypes[m_currentItem];
        Slic3r::Calib_Params params;
        params.mode = Slic3r::CalibMode::Calib_PA_Pattern;
        params.start = calibType.calibStart;
        params.end = calibType.calibEnd;
        params.step = calibType.calibStep;
        params.print_numbers = calibType.printNumbers;

        Slic3r::DynamicPrintConfig config =
            Slic3r::DynamicPrintConfig::full_print_config();
        // Upstream retraction overrides for a clean PA readout
        // (Plater.cpp:9430-9433).
        config.set_key_value("wipe", new Slic3r::ConfigOptionBool{false});
        config.set_key_value("retract_when_changing_layer", new Slic3r::ConfigOptionBool{false});
        config.set_key_value("filament_retract_when_changing_layer",
                             new Slic3r::ConfigOptionBoolsNullable{false});
        config.set_key_value("filament_wipe", new Slic3r::ConfigOptionBoolsNullable{false});
        // SuggestedConfigCalibPAPattern overrides (8b93cc5df Calib.hpp:293-302;
        // the float overrides member is floats_pairs).
        // floats_pairs values are default vectors; upstream takes the first
        // element into a ConfigOptionFloatsNullable (Plater.cpp:13664-13666).
        for (const auto &pair : Slic3r::SuggestedConfigCalibPAPattern().floats_pairs)
            config.set_key_value(
                pair.first,
                new Slic3r::ConfigOptionFloatsNullable{
                    pair.second.empty() ? 0.0 : pair.second[0]});
        for (const auto &pair : Slic3r::SuggestedConfigCalibPAPattern().nozzle_ratio_pairs) {
            const double nozzle = config.opt_float("nozzle_diameter", 0);
            config.set_key_value(pair.first,
                                 new Slic3r::ConfigOptionFloatOrPercent(
                                     nozzle * pair.second / 100, false));
        }
        for (const auto &pair : Slic3r::SuggestedConfigCalibPAPattern().int_pairs)
            config.set_key_value(pair.first, new Slic3r::ConfigOptionInt(pair.second));
        config.set_key_value(Slic3r::SuggestedConfigCalibPAPattern().brim_pair.first,
                             new Slic3r::ConfigOptionEnum<Slic3r::BrimType>(
                                 Slic3r::SuggestedConfigCalibPAPattern().brim_pair.second));

        // Generate the pattern into the live model (writes
        // model.plates_custom_gcodes for the current plate; consumed by
        // Print.cpp:470 during slicing). 8b93cc5df takes the anchor
        // ModelObject& directly, exactly like upstream passes its handle
        // cube (Plater.cpp:13719-13728).
        Slic3r::ModelObject &anchorObject = *model->objects.front();
        Slic3r::CalibPressureAdvancePattern paPattern(
            params, config, /*is_bbl_machine=*/false, anchorObject,
            Slic3r::Vec3d::Zero());
        paPattern.generate_custom_gcodes(config, /*is_bbl_machine=*/false,
                                         anchorObject, Slic3r::Vec3d::Zero());

        m_sliceService->setCalibParams(kCalibModePA_Pattern, calibType.calibStart,
                                       calibType.calibEnd, calibType.calibStep,
                                       calibType.printNumbers);
        m_sliceService->startCurrentPlate(m_material);
        qDebug("[Calib] PA pattern generated in-code and dispatched");
        return true;
    } catch (const std::exception &ex) {
        qWarning("[Calib] PA pattern generation threw: %s", ex.what());
        return false;
    } catch (...) {
        qWarning("[Calib] PA pattern generation threw an unknown exception");
        return false;
    }
}

// Phase 197: libslic3r's Model::read_from_file uses plain filesystem I/O
// (load_stl/load_step via boost::nowide), so it cannot read Qt's virtual qrc
// path directly. We materialize the bundled resource into a temp file with the
// correct extension (load_step keys off the .step suffix, Model.cpp:213-215)
// and hand back the filesystem path. QTemporaryFile::close() + autoRemove
// semantics would delete the file before read_from_file runs, so we set
// autoRemove=false and leave cleanup to the OS temp dir.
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
