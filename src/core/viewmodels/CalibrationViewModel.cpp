#include "CalibrationViewModel.h"
#include "core/services/VfaPlan.h"
#include "core/services/CalibrationRange.h"
#include "../services/CalibrationService.h"
#include "../services/PresetService.h"
#include "ConfigViewModel.h"
#include "../services/CalibrationResultBatch.h"
#include "../services/DynamicEnumCandidates.h"
#include "../services/OptionToggleRules.h"
#include <QDateTime>
#include <cmath>
#include <utility>

namespace {
bool pressureAdvanceMode(int mode)
{
    return mode == CalibrationService::calibModePaLine()
        || mode == CalibrationService::calibModePaPattern()
        || mode == CalibrationService::calibModePaTower();
}
}

CalibrationViewModel::CalibrationViewModel(CalibrationService *service, QObject *parent)
    : QObject(parent), m_service(service)
{
    if (m_service)
    {
        connect(m_service, &CalibrationService::progressChanged, this, &CalibrationViewModel::progressChanged);
        connect(m_service, &CalibrationService::isRunningChanged, this, &CalibrationViewModel::runningChanged);
        connect(m_service, &CalibrationService::isRunningChanged, this, &CalibrationViewModel::calibrationParamsChanged);
        connect(m_service, &CalibrationService::stepChanged, this, &CalibrationViewModel::stepChanged);
        connect(m_service, &CalibrationService::stepChanged, this, &CalibrationViewModel::calibrationParamsChanged);
        connect(m_service, &CalibrationService::statusChanged, this, &CalibrationViewModel::statusChanged);
        connect(m_service, &CalibrationService::historyChanged, this, &CalibrationViewModel::historyChanged);
        connect(m_service, &CalibrationService::calibrationFinished, this, [this](bool success)
            {
                m_resultFromHistory = false;
                m_hasResult = success && m_service->runItem() >= 0;
                m_resultMode = m_hasResult ? m_service->calibTypeMode(m_service->runItem()) : -1;
                m_resultFilament = m_hasResult ? m_service->runMaterial().name : QString{};
                m_kConfirmed = false;
                if (pressureAdvanceMode(m_resultMode))
                    m_currentKValue = float(m_lastRunParams.start);
                if (m_resultMode == CalibrationService::calibModeFlowRate())
                    m_currentFlowRate = m_service->runMaterial().flowRatio();
                emit runningChanged();
                emit progressChanged();
                emit stepChanged();
                emit statusChanged(m_selectedIndex, selectedStatus());
                emit calibrationParamsChanged();
            });
    }
}

void CalibrationViewModel::setPresetService(PresetService *service)
{
    m_presetService = service;
    m_selectedFilamentPreset.clear();
    emit stateChanged();
}

void CalibrationViewModel::setConfigViewModel(ConfigViewModel *vm)
{
    if (m_configVm)
        disconnect(m_configVm, &ConfigViewModel::stateChanged, this, &CalibrationViewModel::stateChanged);
    m_configVm = vm;
    if (vm)
        connect(vm, &ConfigViewModel::stateChanged, this, &CalibrationViewModel::stateChanged);
    emit stateChanged();
    emit calibrationParamsChanged();
}

// --- Item accessors (delegated to service) ---

int CalibrationViewModel::calibItemCount() const
{
    return m_service ? m_service->calibTypeCount() : 0;
}

QString CalibrationViewModel::calibItemIcon(int i) const
{
    return m_service ? m_service->calibTypeIcon(i) : QString{};
}

QString CalibrationViewModel::calibItemName(int i) const
{
    return m_service ? m_service->calibTypeName(i) : QString{};
}

QString CalibrationViewModel::calibItemDesc(int i) const
{
    return m_service ? m_service->calibTypeDesc(i) : QString{};
}

int CalibrationViewModel::calibItemStatus(int i) const
{
    return m_service ? m_service->calibStatus(i) : 0;
}

QString CalibrationViewModel::calibItemId(int i) const
{
    return m_service ? m_service->calibTypeId(i) : QString{};
}

QString CalibrationViewModel::calibItemCategory(int i) const
{
    return m_service ? m_service->calibTypeCategory(i) : QString{};
}

bool CalibrationViewModel::calibItemImplemented(int i) const
{
    return m_service ? m_service->calibTypeImplemented(i) : false;
}

bool CalibrationViewModel::calibItemStartable(int i) const
{
    return m_service ? m_service->calibTypeStartable(i) : false;
}

QString CalibrationViewModel::calibItemUnavailableReason(int i) const
{
    return m_service ? m_service->calibTypeUnavailableReason(i) : QString{};
}

// --- Step accessors for current selection ---

int CalibrationViewModel::stepCount() const
{
    if (!m_service || m_selectedIndex < 0) return 0;
    return m_service->stepCount(m_selectedIndex);
}

QString CalibrationViewModel::stepTitle(int stepIndex) const
{
    if (!m_service || m_selectedIndex < 0) return {};
    return m_service->stepTitle(m_selectedIndex, stepIndex);
}

QString CalibrationViewModel::stepDesc(int stepIndex) const
{
    if (!m_service || m_selectedIndex < 0) return {};
    return m_service->stepDesc(m_selectedIndex, stepIndex);
}

int CalibrationViewModel::stepState(int stepIndex) const
{
    if (!m_service || m_selectedIndex < 0) return 0;
    return m_service->stepState(m_selectedIndex, stepIndex);
}

// --- Selected item properties ---

void CalibrationViewModel::selectItem(int index)
{
    if (m_selectedIndex == index) return;
    m_selectedIndex = index;
    // A mode switch invalidates the run snapshot, the readings and the
    // applied state; the sweep defaults re-seed per dialect (upstream
    // re-creates the dialog per run with fresh defaults).
    m_lastRunParams = RunParams{};
    resetPrinterResults();
    applyDialectDefaults();
    emit selectionChanged();
    emit calibrationParamsChanged();
}

bool CalibrationViewModel::selectItemById(const QString &id)
{
    if (!m_service)
        return false;
    const int index = m_service->calibTypeIndexById(id);
    if (index < 0)
        return false;
    selectItem(index);
    return true;
}

QString CalibrationViewModel::selectedTitle() const
{
    return m_service ? m_service->calibTypeName(m_selectedIndex) : QString{};
}

QString CalibrationViewModel::selectedDescription() const
{
    return m_service ? m_service->calibTypeLongDesc(m_selectedIndex) : QString{};
}

QString CalibrationViewModel::selectedPreviewLabel() const
{
    return m_service ? m_service->calibTypePreviewLabel(m_selectedIndex) : QString{};
}

QString CalibrationViewModel::selectedCategory() const
{
    return m_service ? m_service->calibTypeCategory(m_selectedIndex) : QString{};
}

bool CalibrationViewModel::isRunning() const
{
    return m_service ? m_service->isRunning() : false;
}

int CalibrationViewModel::progress() const
{
    return m_service ? m_service->progress() : 0;
}

int CalibrationViewModel::currentStepIndex() const
{
    return m_service ? m_service->currentStepIndex() : -1;
}

QString CalibrationViewModel::currentStepTitle() const
{
    if (!m_service || m_selectedIndex < 0) return {};
    int step = m_service->currentStepIndex();
    return m_service->stepTitle(m_selectedIndex, step);
}

QString CalibrationViewModel::currentStepDesc() const
{
    if (!m_service || m_selectedIndex < 0) return {};
    int step = m_service->currentStepIndex();
    return m_service->stepDesc(m_selectedIndex, step);
}

QString CalibrationViewModel::currentStepId() const
{
    if (!m_service || m_selectedIndex < 0) return {};
    int step = m_service->currentStepIndex();
    return m_service->stepId(m_selectedIndex, step);
}

bool CalibrationViewModel::showPresetSelector() const
{
    return filamentPresetSaveSupported() && !isRunning() && !fineCalibrationAvailable();
}

int CalibrationViewModel::totalStepCount() const
{
    return stepCount();
}

int CalibrationViewModel::selectedStatus() const
{
    return m_service ? m_service->calibStatus(m_selectedIndex) : 0;
}

QStringList CalibrationViewModel::filamentPresetNames() const
{
    return m_presetService ? m_presetService->presetNamesForCategory(PresetService::FilamentCat) : QStringList{};
}

QString CalibrationViewModel::selectedFilamentPreset() const
{
    if (!m_selectedFilamentPreset.isEmpty())
        return m_selectedFilamentPreset;
    if (m_configVm && !m_configVm->currentFilamentPreset().isEmpty())
        return m_configVm->currentFilamentPreset();
    return m_presetService ? m_presetService->defaultPresetForCategory(PresetService::FilamentCat) : QString{};
}

void CalibrationViewModel::setSelectedFilamentPreset(const QString &name)
{
    if (m_selectedFilamentPreset == name) return;
    m_selectedFilamentPreset = name;
    emit stateChanged();
}

// --- Actions ---

void CalibrationViewModel::setHardwareOptions(bool lidar, bool bedLevel, bool vibration,
                                              bool motor, bool nozzleOffset, bool heatbed,
                                              bool clump)
{
    // U03: the dialog flushes its seven checkbox values here right before
    // startCalibration, mirroring upstream on_start_calibration ->
    // command_start_calibration(vibration, bed_leveling, xcam_cali,
    // motor_noise, nozzle_cali, bed_cali, clump_pos_cali)
    // (Calibration.cpp:324-341). The mock service has no device command
    // channel, so the bits are recorded on the shared VM state (previously
    // the dialog-local checkboxes were dead state that nothing consumed).
    m_hwLidar = lidar;
    m_hwBedLevel = bedLevel;
    m_hwVibration = vibration;
    m_hwMotor = motor;
    m_hwNozzleOffset = nozzleOffset;
    m_hwHeatbed = heatbed;
    m_hwClump = clump;
}

void CalibrationViewModel::startCalibration()
{
    m_pendingVfa.clear();
    startImpl({});
}

void CalibrationViewModel::respondToVfa(bool accepted)
{
    const auto pending = std::exchange(m_pendingVfa, {});
    if (accepted && !pending.isEmpty() && m_configVm &&
        calibItemId(m_selectedIndex) == QLatin1String("vfa_tower"))
        startImpl(pending);
}

void CalibrationViewModel::startImpl(const QVariantList &confirmation)
{
    if (m_selectedIndex < 0 || isRunning()) return;
    // The cached dialog can retain Overhang after a switch to an upright printer.
    if (calibItemId(m_selectedIndex) == QLatin1String("temp_tower") && !beltPrinter()
        && calibParam(QStringLiteral("test_model")).toInt() != 0)
        setCalibParam(QStringLiteral("test_model"), 0);
    OWzx::CalibrationMaterial material;
    if (filamentPresetSaveSupported() && m_presetService) {
        const QString name = selectedFilamentPreset();
        if (!m_presetService->hasPreset(name) || m_presetService->presetCategory(name) != PresetService::FilamentCat) {
            emit calibrationStartRejected(tr("请选择有效的耗材预设。"));
            return;
        }
        if (m_configVm)
            material = m_configVm->calibrationMaterial(name);
        else {
            material.name = name;
            material.colour = m_presetService->filamentColourForPreset(name);
            material.filament = m_presetService->presetValues(name);
            material.merged = material.filament;
        }
    }
    // WP3: upstream on_start validates the edited fields before dispatch
    // (calib_dlg.cpp on_start MessageDialogs); a refusal keeps the wizard
    // state untouched. The non-blocking cornering note flows to the dialog
    // while the run proceeds.
    QString warning;
    const QString error = validateStartParamsImpl(&warning);
    if (!error.isEmpty())
    {
        emit calibrationStartRejected(error);
        return;
    }

    OWzx::VfaPlan plan;
    const auto itemId = calibItemId(m_selectedIndex);
    if (m_configVm && (itemId == QLatin1String("max_volumetric_speed") || itemId == QLatin1String("vfa_tower"))) {
        material = m_configVm->calibrationMaterial(m_configVm->currentFilamentPreset());
        if (material.merged.isEmpty()) {
            emit calibrationStartRejected(tr("请选择有效的耗材预设。"));
            return;
        }
    }
    if (itemId == QLatin1String("vfa_tower") && m_configVm) {
        const bool resize = calibParam(QStringLiteral("nozzle_based_resize")).toBool();
        QList<double> heights;
        if (resize && m_vfaAutoAdjust && m_presetService) {
            for (const auto &name : m_configVm->compatiblePrintPresetNames())
                heights.append(m_presetService->presetValue(name, QStringLiteral("layer_height")).toDouble());
        }
        try {
            plan = OWzx::planVfa(material, calibStart(), calibEnd(), calibStep(), resize,
                                 m_vfaAutoAdjust, heights);
        } catch (const std::exception &e) {
            emit calibrationStartRejected(QString::fromUtf8(e.what()));
            return;
        }
        QString prompt;
        if (plan.action == OWzx::VfaPlan::ReduceHeight)
            warning = tr("为达到目标速度，已将本次层高调至 %1 mm。").arg(plan.layerHeight);
        if (plan.action == OWzx::VfaPlan::ReduceSpeed)
            prompt = tr("流量限制下，%1 mm 层高约可达 %2 mm/s。改用该层高和 %3 mm/s 终速？")
                .arg(plan.layerHeight).arg(plan.limit, 0, 'f', 1).arg(plan.end);
        if (plan.action == OWzx::VfaPlan::WarnLimit)
            prompt = tr("耗材流量限制了外墙速度，约为 %1 mm/s。高速度段可能相同，仍要继续吗？")
                .arg(plan.limit, 0, 'f', 1);
        if (!prompt.isEmpty())
            prompt.prepend(QStringLiteral("%1 · %2–%3 mm/s (+%4)\n")
                .arg(material.name).arg(calibStart()).arg(calibEnd()).arg(calibStep()));
        // Compare the actual settings, never rounded or translated text. Only
        // the message crosses QML, and a cancelled proposal cannot be replayed.
        const QVariantList request{material.name, material.merged, calibStart(), calibEnd(),
            calibStep(), resize, m_vfaAutoAdjust, int(plan.action), plan.layerHeight,
            plan.end, plan.limit};
        if (!confirmation.isEmpty() && request != confirmation) {
            emit calibrationStartRejected(tr("参数已改变，请重新开始校准。"));
            return;
        }
        if (!prompt.isEmpty() && confirmation.isEmpty()) {
            m_pendingVfa = request;
            emit vfaConfirmationRequested(prompt);
            return;
        }
    }

    // WP2: snapshot the swept parameters for the save step -- readings
    // validate against the range this run actually used (plan 5.2 section
    // 2.4E), never against the possibly re-edited current values.
    m_hasResult = false;
    m_projectFilament = m_presetService && m_presetService->isProjectPreset(material.name);
    m_projectGeneration = m_projectFilament ? m_presetService->projectPresetGeneration() : 0;
    m_lastRunParams.valid = true;
    m_lastRunParams.modeId = m_service ? m_service->calibTypeId(m_selectedIndex) : QString();
    m_lastRunParams.freqStartX = m_service ? m_service->calibParam(m_selectedIndex, QStringLiteral("freq_start_x")).toDouble() : 0.0;
    m_lastRunParams.freqEndX = m_service ? m_service->calibParam(m_selectedIndex, QStringLiteral("freq_end_x")).toDouble() : 0.0;
    m_lastRunParams.freqStartY = m_service ? m_service->calibParam(m_selectedIndex, QStringLiteral("freq_start_y")).toDouble() : 0.0;
    m_lastRunParams.freqEndY = m_service ? m_service->calibParam(m_selectedIndex, QStringLiteral("freq_end_y")).toDouble() : 0.0;
    m_lastRunParams.start = m_service ? m_service->calibTypeStart(m_selectedIndex) : 0.0;
    m_lastRunParams.end = plan.end > 0 ? plan.end : calibEnd();
    m_lastRunParams.shaperType = m_service ? m_service->calibParam(m_selectedIndex, QStringLiteral("shaper_type")).toString() : QString();
    m_lastRunParams.allowedShaperKeys = shaperTypeChoices();
    resetPrinterResults();

    if (!warning.isEmpty())
        emit calibrationStartWarning(warning);

    // U03: the hardware bits flushed by setHardwareOptions() travel with the
    // start request upstream (Calibration.cpp:333-341); the mock dispatches
    // by mode only, so they remain recorded VM state here.
    // Phase 241 (PAGE-03): plain start = Flow Rate coarse pass 1 (upstream
    // flowrate-test-pass1.3mf); the fine pass is started explicitly through
    // startFineCalibration().
    if (m_service)
        m_service->setFlowRatePass(1);
    if (m_service && m_service->calibTypeStartable(m_selectedIndex))
        m_service->startWithMaterial(m_selectedIndex, material, plan.layerHeight, plan.end);
    else
    {
        emit runningChanged();
        emit progressChanged();
    }
}

bool CalibrationViewModel::fineCalibrationAvailable() const
{
    return !isRunning() && !m_resultFromHistory && hasCalibrationResult()
        && m_resultMode == CalibrationService::calibModeFlowRate()
        && m_service->runItem() == m_selectedIndex && m_service->flowRatePass() == 1
        && m_service->runMaterial().name == m_resultFilament;
}

void CalibrationViewModel::startFineCalibration()
{
    if (!fineCalibrationAvailable()) return;
    if (!std::isfinite(m_currentFlowRate) || m_currentFlowRate <= 0)
        return;
    // CalibrationWizard.cpp uses a temporary filament for the fine pass.
    auto material = m_service->runMaterial();
    if (!material.setFlowRatio(m_currentFlowRate))
        return;
    m_hasResult = false;
    m_service->setFlowRatePass(2);
    m_service->startWithMaterial(m_selectedIndex, material);
}

void CalibrationViewModel::cancelCalibration()
{
    if (m_service)
        m_service->cancelCalibration();
    else
    {
        emit runningChanged();
        emit progressChanged();
    }
}

void CalibrationViewModel::goToStep(int stepIndex)
{
    if (m_service)
        m_service->goToStep(stepIndex);
}

void CalibrationViewModel::resetParameters()
{
    if (m_service && m_selectedIndex >= 0)
        m_service->resetCalibration(m_selectedIndex);
}

// --- K/N 参数（对齐上游 CalibrationWizardCaliPage） ---

void CalibrationViewModel::setCurrentKValue(float v)
{
    const bool confirmed = hasCalibrationResult() && !isRunning() && pressureAdvanceMode(m_resultMode);
    if (m_currentKValue == v && m_kConfirmed == confirmed) return;
    m_kConfirmed = confirmed;
    m_currentKValue = v;
    emit calibrationParamsChanged();
}

void CalibrationViewModel::setCurrentFlowRate(float v)
{
    if (qFuzzyCompare(m_currentFlowRate, v)) return;
    m_currentFlowRate = v;
    emit calibrationParamsChanged();
}

void CalibrationViewModel::setCurrentNValue(float v)
{
    if (qFuzzyCompare(m_currentNValue, v)) return;
    m_currentNValue = v;
    emit calibrationParamsChanged();
}

float CalibrationViewModel::primaryValueMin() const
{
    if (hasCalibrationResult() && pressureAdvanceMode(m_resultMode) && !m_resultFromHistory)
        return float(m_lastRunParams.start);
    return isFlowRateSelection() ? 0.5f : 0.0f;
}

float CalibrationViewModel::primaryValueMax() const
{
    if (hasCalibrationResult() && pressureAdvanceMode(m_resultMode) && !m_resultFromHistory)
        return float(m_lastRunParams.end);
    return isFlowRateSelection() ? 1.5f : 1.0f;
}

bool CalibrationViewModel::showParamInputs() const
{
    if (filamentPresetSaveSupported())
        return !isRunning() && hasCalibrationResult();
    return currentStepId().contains(QStringLiteral("cali"));
}

bool CalibrationViewModel::isFlowRateSelection() const
{
    return m_service && m_selectedIndex >= 0
        && m_service->calibTypeId(m_selectedIndex) == QStringLiteral("flow_rate");
}

bool CalibrationViewModel::hasCalibrationResult() const
{
    return m_hasResult && m_service && m_selectedIndex >= 0
        && m_service->calibTypeMode(m_selectedIndex) == m_resultMode;
}

bool CalibrationViewModel::calibrationResultSavable() const
{
    if (isRunning() || !hasCalibrationResult())
        return false;
    if (!pressureAdvanceMode(m_resultMode))
        return true;
    return m_kConfirmed && std::isfinite(m_currentKValue)
        && m_currentKValue >= primaryValueMin() && m_currentKValue <= primaryValueMax();
}

bool CalibrationViewModel::confirmCurrentKValue()
{
    if (!hasCalibrationResult() || !pressureAdvanceMode(m_resultMode) || isRunning())
        return false;
    setCurrentKValue(m_currentKValue);
    return calibrationResultSavable();
}

QString CalibrationViewModel::calibrationResultSummary() const
{
    if (!hasCalibrationResult())
        return {};

    // B5 fix: the summary follows the mode. Flow Rate keeps its flow ratio
    // line; the printer-preset modes report their actual sweep and point at
    // the reading inputs instead of showing a fabricated K.
    const QString modeId = m_service->calibTypeId(m_selectedIndex);
    if (modeId == QLatin1String("retraction_tune")) {
        const auto ctx = makeRunContext(true);
        return tr("回抽塔 %1–%2 mm。选择拉丝和积料最少的区段。")
            .arg(ctx.start).arg(ctx.end);
    }
    if (modeId == QLatin1String("max_volumetric_speed")) {
        const auto ctx = makeRunContext(true);
        return tr("体积速度塔 %1–%2 mm³/s。检查从哪个高度开始出现挤出不足。")
            .arg(ctx.start).arg(ctx.end);
    }
    if (modeId == QLatin1String("vfa_tower")) {
        const auto ctx = makeRunContext(true);
        return tr("VFA 速度塔 %1–%2 mm/s。比较各段的竖纹，选择外墙速度。")
            .arg(ctx.start).arg(ctx.end);
    }
    if (modeId == QLatin1String("temp_tower")) {
        const auto ctx = makeRunContext(true);
        return tr("温度塔 %1°C → %2°C。打印后对比各段，选择成形最稳定的温度。")
            .arg(ctx.start).arg(ctx.end);
    }
    const QString target = m_resultFilament.isEmpty() ? QString{} : m_resultFilament + QStringLiteral(" · ");
    if (m_service->calibTypeMode(m_selectedIndex) == CalibrationService::calibModeFlowRate()) {
        return target + QStringLiteral("Flow ratio = %1, nozzle = %2 mm")
            .arg(m_currentFlowRate, 0, 'f', 3)
            .arg(m_currentNValue, 0, 'f', 2);
    }
    if (modeId == QLatin1String("input_shaping_freq")) {
        CalibrationResultBatch::RunContext ctx = makeRunContext(/*snapshot=*/true);
        return tr("Frequency sweep: X %1 - %2 Hz, Y %3 - %4 Hz. Read the least-ringing band "
                  "from the print and enter it below.")
            .arg(QString::number(qMin(ctx.freqStartX, ctx.freqEndX), 'f', 1),
                 QString::number(qMax(ctx.freqStartX, ctx.freqEndX), 'f', 1),
                 QString::number(qMin(ctx.freqStartY, ctx.freqEndY), 'f', 1),
                 QString::number(qMax(ctx.freqStartY, ctx.freqEndY), 'f', 1));
    }
    if (modeId == QLatin1String("input_shaping_damp")) {
        CalibrationResultBatch::RunContext ctx = makeRunContext(/*snapshot=*/true);
        return tr("Damping sweep: %1 - %2 at X/Y %3 Hz. Read the cleanest band from the "
                  "print and enter it below.")
            .arg(QString::number(qMin(ctx.start, ctx.end), 'f', 3),
                 QString::number(qMax(ctx.start, ctx.end), 'f', 3),
                 QString::number(ctx.freqStartX, 'f', 1));
    }
    if (modeId == QLatin1String("cornering")) {
        CalibrationResultBatch::RunContext ctx = makeRunContext(/*snapshot=*/true);
        return tr("Cornering sweep: %1 - %2 %3. Read the highest clean-corner band from "
                  "the print and enter it below.")
            .arg(QString::number(qMin(ctx.start, ctx.end), 'f', 3),
                 QString::number(qMax(ctx.start, ctx.end), 'f', 3),
                 CalibrationResultBatch::corneringResultUnit(ctx));
    }
    return target + QStringLiteral("K = %1, nozzle = %2 mm")
        .arg(m_currentKValue, 0, 'f', 4)
        .arg(m_currentNValue, 0, 'f', 2);
}

// --- Phase 125 (CALIB-02): user-editable calibration range ---
// The getter reads the selected mode's current range from the service
// (Phase 124 hardcoded default until the user edits it). The setter forwards
// the override to CalibrationService::setCalibRange so the edited sweep
// flows into setCalibParams -> startSlice. We emit selectionChanged so QML
// bindings re-evaluate (the property is NOTIFY-selectionChanged because a
// mode switch must also reset the displayed range to the new mode's defaults).

double CalibrationViewModel::calibStart() const
{
    if (!m_service || m_selectedIndex < 0) return 0.0;
    return m_service->calibTypeStart(m_selectedIndex);
}

double CalibrationViewModel::calibEnd() const
{
    if (!m_service || m_selectedIndex < 0) return 0.0;
    return m_service->calibTypeEnd(m_selectedIndex);
}

double CalibrationViewModel::calibStep() const
{
    if (!m_service || m_selectedIndex < 0) return 0.0;
    return m_service->calibTypeStep(m_selectedIndex);
}

namespace {
// Temp_Calibration_Dlg::on_filament_type_changed. These choices only
// seed the sweep range. They do not change the active filament preset.
struct TemperatureRange { const char *material; int start; int end; };
constexpr TemperatureRange temperatureRanges[] = {
    {"PLA", 230, 190}, {"ABS/ASA", 270, 230}, {"PETG", 250, 230},
    {"PCTG", 280, 240}, {"TPU", 240, 210}, {"PA-CF", 320, 280}, {"PET-CF", 320, 280}
};
}

QStringList CalibrationViewModel::temperatureRangeChoices() const
{
    QStringList names;
    for (const auto &range : temperatureRanges)
        names.append(QString::fromLatin1(range.material));
    names.append(tr("自定义"));
    return names;
}

void CalibrationViewModel::selectTemperatureRange(int index)
{
    if (!m_service || isRunning() || calibItemId(m_selectedIndex) != QLatin1String("temp_tower")
        || index < 0 || index > int(std::size(temperatureRanges)))
        return;
    const auto &range = temperatureRanges[index == int(std::size(temperatureRanges)) ? 0 : index];
    m_service->setCalibRange(m_selectedIndex, range.start, range.end, 5);
    emit selectionChanged();
}

void CalibrationViewModel::setCalibStart(double v)
{
    if (!m_service || m_selectedIndex < 0) return;
    // Forward the full current triple so the service stores a coherent range.
    m_service->setCalibRange(m_selectedIndex, v, calibEnd(), calibStep());
    emit selectionChanged();
}

void CalibrationViewModel::setCalibEnd(double v)
{
    if (!m_service || m_selectedIndex < 0) return;
    m_service->setCalibRange(m_selectedIndex, calibStart(), v, calibStep());
    emit selectionChanged();
}

void CalibrationViewModel::setCalibStep(double v)
{
    if (!m_service || m_selectedIndex < 0) return;
    m_service->setCalibRange(m_selectedIndex, calibStart(), calibEnd(), v);
    emit selectionChanged();
}

void CalibrationViewModel::saveCalibrationResult()
{
    if (!calibrationResultSavable()) return;
    const int resultMode = m_service->calibTypeMode(m_selectedIndex);
    const bool isFlowRate = resultMode == CalibrationService::calibModeFlowRate();
    m_service->addHistoryEntry(
        m_service->calibTypeName(m_selectedIndex),
        m_resultFilament,
        isFlowRate ? 0.0f : m_currentKValue,
        m_currentNValue,
        QDateTime::currentDateTime().toString(Qt::ISODate),
        false,
        QString(),
        isFlowRate ? m_currentFlowRate : 0.0f, m_projectFilament);
    emit calibrationParamsChanged();
}

bool CalibrationViewModel::saveCalibrationResultToPreset(bool enablePressureAdvance)
{
    if (!calibrationResultSavable() || !m_presetService)
        return false;

    const int mode = m_service->calibTypeMode(m_selectedIndex);
    QString key;
    if (mode == CalibrationService::calibModePaLine()
        || mode == CalibrationService::calibModePaPattern()
        || mode == CalibrationService::calibModePaTower())
        key = QStringLiteral("pressure_advance");
    else if (mode == CalibrationService::calibModeFlowRate())
        key = QStringLiteral("filament_flow_ratio");
    else
        return false; // tower modes are manual-interpretation, nothing to write

    // Embedded preset names are local to a document. History has no
    // persistent document identity and cannot authorize a project write.
    const QString presetName = m_resultFilament;
    if (m_projectFilament != m_presetService->isProjectPreset(presetName)
        || (m_projectFilament && (m_resultFromHistory
            || m_projectGeneration != m_presetService->projectPresetGeneration())))
        return false;
    if (presetName.isEmpty() || !m_presetService->hasPreset(presetName)
        || m_presetService->presetCategory(presetName) != PresetService::FilamentCat
        || m_presetService->isReadOnlyPreset(presetName))
        return false;

    const bool isFlowRate = mode == CalibrationService::calibModeFlowRate();
    const float resultValue = isFlowRate ? m_currentFlowRate : m_currentKValue;
    if (!std::isfinite(resultValue) || resultValue < 0 || (isFlowRate && resultValue == 0))
        return false;
    // Older history entries lack tool identity. Never borrow the most
    // recent run's nozzle column for an unrelated multi-variant preset.
    const auto &material = m_resultFromHistory ? OWzx::CalibrationMaterial{} : m_service->runMaterial();
    // Resolve the same tool against both snapshots before writing either.
    // The live tier may contain independent edits in another nozzle column.
    const auto update = [&](QHash<QString, QVariant> &target) {
        if (!isFlowRate)
            return material.applyPressureAdvance(target, resultValue, enablePressureAdvance);
        return material.applyFlowRatio(target, resultValue);
    };
    if (m_configVm) {
        QStringList keys{key};
        if (!isFlowRate && enablePressureAdvance)
            keys.append(QStringLiteral("enable_pressure_advance"));
        if (m_configVm->presetService() != m_presetService ||
            !m_configVm->saveCalibrationFields(presetName, keys, update))
            return false;
    } else {
        auto values = m_presetService->presetValues(presetName);
        if (!update(values) || !m_presetService->savePresetValues(presetName, values))
            return false;
    }

    m_hasResult = true;
    m_resultMode = mode;
    m_service->addHistoryEntry(
        m_service->calibTypeName(m_selectedIndex),
        presetName,
        isFlowRate ? 0.0f : m_currentKValue,
        m_currentNValue,
        QDateTime::currentDateTime().toString(Qt::ISODate),
        false,
        QStringLiteral("%1 = %2 written to preset '%3'")
            .arg(key, QString::number(resultValue), presetName),
        isFlowRate ? m_currentFlowRate : 0.0f, m_projectFilament);
    emit calibrationParamsChanged();
    return true;
}

void CalibrationViewModel::loadHistoryEntry(int index)
{
    if (!m_service || index < 0 || index >= m_service->historyCount()) return;
    if (isRunning()) return;
    emit historySelectionChanged();
    const QString historyName = m_service->historyName(index);
    bool found = false;
    for (int i = 0; i < m_service->calibTypeCount(); ++i) {
        if (m_service->calibTypeName(i) == historyName) {
            selectItem(i);
            found = true;
            break;
        }
    }
    m_hasResult = false;
    m_kConfirmed = false;
    if (!found || (pressureAdvanceMode(m_service->calibTypeMode(m_selectedIndex))
                   && !m_service->historyHasUserReading(index))
        || (m_service->calibTypeMode(m_selectedIndex) == CalibrationService::calibModeFlowRate()
                   && !(m_service->historyFlowRate(index) > 0 && std::isfinite(m_service->historyFlowRate(index))))) {
        emit calibrationParamsChanged();
        return;
    }
    m_resultFromHistory = true;
    m_projectFilament = m_service->historyUsesProjectFilament(index);
    m_resultFilament = m_service->historyFilamentId(index);
    m_kConfirmed = true;
    m_currentKValue = m_service->historyKValue(index);
    m_currentFlowRate = m_service->historyFlowRate(index);
    m_currentNValue = m_service->historyNozzleDiameter(index);
    m_hasResult = true;
    m_resultMode = m_service->calibTypeMode(m_selectedIndex);
    emit calibrationParamsChanged();
}

// --- History accessors (对齐上游 FlowCalibHeaderView 历史记录) ---

int CalibrationViewModel::historyCount() const
{
    return m_service ? m_service->historyCount() : 0;
}

QString CalibrationViewModel::historyName(int index) const
{
    return m_service ? m_service->historyName(index) : QString{};
}

QString CalibrationViewModel::historyFilamentId(int index) const
{
    return m_service ? m_service->historyFilamentId(index) : QString{};
}

float CalibrationViewModel::historyKValue(int index) const
{
    return m_service ? m_service->historyKValue(index) : 0.0f;
}

float CalibrationViewModel::historyFlowRate(int index) const
{
    return m_service ? m_service->historyFlowRate(index) : 0.0f;
}

float CalibrationViewModel::historyNozzleDiameter(int index) const
{
    return m_service ? m_service->historyNozzleDiameter(index) : 0.4f;
}

QString CalibrationViewModel::historyTimestamp(int index) const
{
    return m_service ? m_service->historyTimestamp(index) : QString{};
}

void CalibrationViewModel::clearHistory()
{
    if (m_service)
        m_service->clearHistory();
}

// --- U03: history CRUD + filter (对齐上游 CaliHistoryDialog) ---

void CalibrationViewModel::setHistoryNozzleFilter(float v)
{
    if (qFuzzyCompare(m_historyNozzleFilter, v)) return;
    m_historyNozzleFilter = v;
    emit historyFilterChanged();
}

void CalibrationViewModel::deleteHistoryEntry(int index)
{
    // Upstream row Delete -> CalibUtils::delete_PA_calib_result
    // (CaliHistoryDialog.cpp:418-442). CalibrationService exposes no
    // per-entry removal, so the deletion rebuilds the list through the
    // existing clearHistory + addHistoryEntry channel: all eight entry
    // fields round-trip through the service getters, and iterating from the
    // oldest entry to the newest keeps the newest-first order (addHistoryEntry
    // prepends).
    if (!m_service || index < 0 || index >= m_service->historyCount()) return;

    struct EntrySnapshot
    {
        QString name, filamentId, timestamp, notes;
        float kValue, flowRate, nozzleDiameter;
        bool hasRealReadback;
    };
    const int count = m_service->historyCount();
    EntrySnapshot *snap = new EntrySnapshot[static_cast<size_t>(count - 1)];
    int out = 0;
    for (int i = 0; i < count; ++i) {
        if (i == index) continue;
        snap[out++] = { m_service->historyName(i), m_service->historyFilamentId(i),
                        m_service->historyTimestamp(i), m_service->historyNotes(i),
                        m_service->historyKValue(i), m_service->historyFlowRate(i),
                        m_service->historyNozzleDiameter(i),
                        m_service->historyHasRealReadback(i) };
    }
    m_service->clearHistory();
    for (int i = count - 2; i >= 0; --i) {
        m_service->addHistoryEntry(snap[i].name, snap[i].filamentId, snap[i].kValue,
                                   snap[i].nozzleDiameter, snap[i].timestamp,
                                   snap[i].hasRealReadback, snap[i].notes,
                                   snap[i].flowRate);
    }
    delete[] snap;
    emit historyChanged();
}

bool CalibrationViewModel::updateHistoryEntry(int index, const QString &name, float kValue)
{
    // Upstream EditCalibrationHistoryDialog::on_save ->
    // set_PA_calib_result (CaliHistoryDialog.cpp:649-689): rewrite the
    // name + K value of one record in place.
    if (!m_service || index < 0 || index >= m_service->historyCount())
        return false;
    if (name.trimmed().isEmpty())
        return false;

    struct EntrySnapshot
    {
        QString name, filamentId, timestamp, notes;
        float kValue, flowRate, nozzleDiameter;
        bool hasRealReadback;
    };
    const int count = m_service->historyCount();
    EntrySnapshot *snap = new EntrySnapshot[static_cast<size_t>(count)];
    for (int i = 0; i < count; ++i) {
        snap[i] = { m_service->historyName(i), m_service->historyFilamentId(i),
                    m_service->historyTimestamp(i), m_service->historyNotes(i),
                    m_service->historyKValue(i), m_service->historyFlowRate(i),
                    m_service->historyNozzleDiameter(i),
                    m_service->historyHasRealReadback(i) };
    }
    snap[index].name = name;
    snap[index].kValue = kValue;

    m_service->clearHistory();
    for (int i = count - 1; i >= 0; --i) {
        m_service->addHistoryEntry(snap[i].name, snap[i].filamentId, snap[i].kValue,
                                   snap[i].nozzleDiameter, snap[i].timestamp,
                                   snap[i].hasRealReadback, snap[i].notes,
                                   snap[i].flowRate);
    }
    delete[] snap;
    emit historyChanged();
    return true;
}

void CalibrationViewModel::addManualHistoryEntry(const QString &name, const QString &filamentName,
                                                 float nozzleDiameter, float kValue)
{
    // Upstream NewCalibrationHistoryDialog::on_ok (CaliHistoryDialog.cpp:909-998)
    // writes the manually entered record via set_PA_calib_result. A manual
    // record has no machine readback, so hasRealReadback stays false.
    if (name.trimmed().isEmpty()) return;
    if (!m_service) return;
    m_service->addHistoryEntry(name,
                               filamentName.isEmpty() ? QStringLiteral("default") : filamentName,
                               kValue,
                               nozzleDiameter > 0.0f ? nozzleDiameter : 0.4f,
                               QDateTime::currentDateTime().toString(Qt::ISODate),
                               false,
                               QStringLiteral("manual entry"),
                               0.0f);
}

QString CalibrationViewModel::historyFilamentName(int index) const
{
    // Upstream resolves a filament id to its preset display name
    // (get_preset_name_by_filament_id, CaliHistoryDialog.cpp:72-107). The
    // OWzx history writers store the filament preset name itself; the
    // literal "default" (written when no preset was selected) resolves to
    // the service's current default filament preset. Read-only reuse of the
    // existing PresetService queries.
    if (!m_service || index < 0 || index >= m_service->historyCount())
        return QString{};
    const QString id = m_service->historyFilamentId(index);
    if (id.isEmpty())
        return QString{};
    if (id == QStringLiteral("default") && m_presetService)
        return m_presetService->defaultPresetForCategory(PresetService::FilamentCat);
    return id;
}

// -- WP2/WP3: printer-preset write-back + dialect-aware parameters ----------

CalibrationResultBatch::RunContext CalibrationViewModel::makeRunContext(bool snapshot) const
{
    CalibrationResultBatch::RunContext ctx;
    const int index = m_selectedIndex;
    ctx.modeId = m_service && index >= 0 ? m_service->calibTypeId(index) : QString();
    // Printer dialect flags always read live (a flavor / JD switch between
    // runs changes the cornering dimension and the RRF behavior).
    if (m_configVm)
    {
        const QVariant flavor = m_configVm->effectiveTierValue(QStringLiteral("printer"),
                                                               QStringLiteral("gcode_flavor"));
        ctx.reprapFirmware =
            OptionToggleRules::gcodeFlavorOf([flavor](const QString &key) {
                return key == QLatin1String("gcode_flavor") ? flavor : QVariant();
            }) == Slic3r::GCodeFlavor::gcfRepRapFirmware;
        const QVariant jd = m_configVm->effectiveTierValue(
            QStringLiteral("printer"), QStringLiteral("machine_max_junction_deviation"));
        ctx.junctionDeviation = OptionToggleRules::printerUsesJunctionDeviation(
            [flavor, jd](const QString &key) {
                if (key == QLatin1String("gcode_flavor")) return flavor;
                if (key == QLatin1String("machine_max_junction_deviation")) return jd;
                return QVariant();
            });
    }

    if (snapshot && m_lastRunParams.valid)
    {
        ctx.freqStartX = m_lastRunParams.freqStartX;
        ctx.freqEndX = m_lastRunParams.freqEndX;
        ctx.freqStartY = m_lastRunParams.freqStartY;
        ctx.freqEndY = m_lastRunParams.freqEndY;
        ctx.start = m_lastRunParams.start;
        ctx.end = m_lastRunParams.end;
        ctx.shaperType = m_lastRunParams.shaperType;
        ctx.allowedShaperKeys = m_lastRunParams.allowedShaperKeys;
        return ctx;
    }

    // Current edited parameters.
    if (m_service && index >= 0)
    {
        ctx.freqStartX = m_service->calibParam(index, QStringLiteral("freq_start_x")).toDouble();
        ctx.freqEndX = m_service->calibParam(index, QStringLiteral("freq_end_x")).toDouble();
        ctx.freqStartY = m_service->calibParam(index, QStringLiteral("freq_start_y")).toDouble();
        ctx.freqEndY = m_service->calibParam(index, QStringLiteral("freq_end_y")).toDouble();
        ctx.start = m_service->calibTypeStart(index);
        ctx.end = m_service->calibTypeEnd(index);
        ctx.shaperType = m_service->calibParam(index, QStringLiteral("shaper_type")).toString();
        ctx.allowedShaperKeys = shaperTypeChoices();
    }
    return ctx;
}

QString CalibrationViewModel::validateStartParamsImpl(QString *warning) const
{
    if (!m_service || m_selectedIndex < 0)
        return {};
    const auto mode = m_service->calibTypeMode(m_selectedIndex);
    if (pressureAdvanceMode(mode)
        && !OWzx::validPaRange(calibStart(), calibEnd(), calibStep()))
        return tr("起始 PA 不能为负，步长至少为 0.001，范围至少包含一个步长。");
    if (mode == CalibrationService::calibModePaPattern())
        return m_service->patternInputError(m_selectedIndex);
    if (m_service->calibTypeId(m_selectedIndex) == QLatin1String("max_volumetric_speed")
        && !OWzx::validVolumetricRange(calibStart(), calibEnd(), calibStep()))
        return tr("起始流量和步长须大于零，范围至少包含一个步长。");
    if (m_service->calibTypeId(m_selectedIndex) == QLatin1String("vfa_tower")
        && !OWzx::validVfaRange(calibStart(), calibEnd(), calibStep()))
        return tr("起始速度须大于 10 mm/s，步长须大于零，范围至少包含一个步长。");
    if (m_service->calibTypeId(m_selectedIndex) == QLatin1String("temp_tower")) {
        if (!OWzx::validTemperatureRange(calibStart(), calibEnd(), calibStep()))
            return tr("起始温度不能超过 500°C，结束温度不能低于 155°C。请输入整数，每段降温 5°C，至少降温 5°C。");
        if (calibParam(QStringLiteral("test_model")).toInt() >= 1 && beltPrinter()
            && CalibrationService::beltTemperatureAsset(qRound(calibStart()), qRound(calibEnd())).isEmpty())
            return tr("没有刻有此温度范围的皮带机悬垂塔模型。建议使用 230–190 ℃。");
    }
    if (m_service->calibTypeId(m_selectedIndex) == QLatin1String("retraction_tune")
        && !OWzx::validRetractionRange(calibStart(), calibEnd(), calibStep()))
        return tr("回抽起点不能为负，步长必须大于零，范围至少要包含一个步长。");
    return CalibrationResultBatch::validateStartParams(makeRunContext(/*snapshot=*/false), warning);
}

QString CalibrationViewModel::validateStartParams() const
{
    return validateStartParamsImpl(nullptr);
}

QString CalibrationViewModel::startParamWarning() const
{
    QString warning;
    validateStartParamsImpl(&warning);
    return warning;
}

bool CalibrationViewModel::reprapFirmware() const
{
    return makeRunContext(/*snapshot=*/false).reprapFirmware;
}

bool CalibrationViewModel::corneringUsesJunctionDeviation() const
{
    return makeRunContext(/*snapshot=*/false).junctionDeviation;
}

QStringList CalibrationViewModel::shaperTypeChoices() const
{
    // Upstream get_shaper_type_values (calib_dlg.cpp:85-114): the dialect
    // list minus Disable; falls back to the def front ("Default").
    if (!m_configVm)
        return {QStringLiteral("Default")};
    const QVariant flavor = m_configVm->effectiveTierValue(QStringLiteral("printer"),
                                                           QStringLiteral("gcode_flavor"));
    const Slic3r::GCodeFlavor flavorEnum = OptionToggleRules::gcodeFlavorOf(
        [flavor](const QString &key) {
            return key == QLatin1String("gcode_flavor") ? flavor : QVariant();
        });
    QStringList choices;
    const DynamicEnumCandidates::Candidates allowed = DynamicEnumCandidates::shaperTypes(flavorEnum);
    for (const QString &key : allowed.values)
    {
        if (key == QLatin1String("Disable"))
            continue;
        choices.append(key);
    }
    if (choices.isEmpty())
        choices.append(QStringLiteral("Default"));
    return choices;
}

QVariant CalibrationViewModel::calibParam(const QString &fieldId) const
{
    return m_service && m_selectedIndex >= 0
               ? m_service->calibParam(m_selectedIndex, fieldId)
               : QVariant();
}

bool CalibrationViewModel::setCalibParam(const QString &fieldId, const QVariant &value)
{
    if (!m_service || m_selectedIndex < 0)
        return false;
    if (!m_service->setCalibParam(m_selectedIndex, fieldId, value))
        return false;
    emit calibrationParamsChanged();
    // RRF uses one frequency range for both axes (calib_dlg.cpp:1254-1264 /
    // 1464-1469): the dialog hides Y and the storage keeps Y = X.
    if (reprapFirmware())
    {
        if (fieldId == QLatin1String("freq_start_x"))
            m_service->setCalibParam(m_selectedIndex, QStringLiteral("freq_start_y"), value);
        else if (fieldId == QLatin1String("freq_end_x"))
            m_service->setCalibParam(m_selectedIndex, QStringLiteral("freq_end_y"), value);
    }
    return true;
}

int CalibrationViewModel::paramFieldSourceIndex(int i) const
{
    if (!m_service || m_selectedIndex < 0 || i < 0)
        return -1;
    // RRF: the Y-axis parameter rows hide and follow X upstream
    // (calib_dlg.cpp:1254-1264 / 1464-1469), so the metadata view skips
    // them instead of exposing dead fields.
    int serviceIndex = i;
    const int total = m_service->paramFieldCount(m_selectedIndex);
    if (reprapFirmware())
    {
        int visible = -1;
        serviceIndex = -1;
        for (int scan = 0; scan < total; ++scan)
        {
            const QString id = m_service->paramFieldId(m_selectedIndex, scan);
            if (id.endsWith(QStringLiteral("_y")))
                continue;
            ++visible;
            if (visible == i)
            {
                serviceIndex = scan;
                break;
            }
        }
        if (serviceIndex < 0)
            return -1;
    }
    return serviceIndex < total ? serviceIndex : -1;
}

int CalibrationViewModel::paramFieldCount() const
{
    if (!m_service || m_selectedIndex < 0)
        return 0;
    int count = 0;
    for (int i = 0; paramFieldSourceIndex(i) >= 0; ++i)
        ++count;
    return count;
}

QString CalibrationViewModel::paramFieldId(int i) const
{
    const int src = paramFieldSourceIndex(i);
    return src >= 0 ? m_service->paramFieldId(m_selectedIndex, src) : QString{};
}

QString CalibrationViewModel::paramFieldLabel(int i) const
{
    const int src = paramFieldSourceIndex(i);
    return src >= 0 ? m_service->paramFieldLabel(m_selectedIndex, src) : QString{};
}

QString CalibrationViewModel::paramFieldUnit(int i) const
{
    const int src = paramFieldSourceIndex(i);
    return src >= 0 ? m_service->paramFieldUnit(m_selectedIndex, src) : QString{};
}

double CalibrationViewModel::paramFieldDefault(int i) const
{
    const int src = paramFieldSourceIndex(i);
    return src >= 0 ? m_service->paramFieldDefault(m_selectedIndex, src) : 0.0;
}

int CalibrationViewModel::paramFieldDecimals(int i) const
{
    const int src = paramFieldSourceIndex(i);
    return src >= 0 ? m_service->paramFieldDecimals(m_selectedIndex, src) : 2;
}

bool CalibrationViewModel::beltPrinter() const
{
    return m_configVm && m_configVm->effectiveTierValue(
        QStringLiteral("printer"), QStringLiteral("belt_printer")).toBool();
}

QStringList CalibrationViewModel::testModelLabels() const
{
    QStringList labels;
    for (int i = 0; i < testModelCount(); ++i)
        labels.append(testModelLabel(i));
    return labels;
}

int CalibrationViewModel::testModelCount() const
{
    return m_service && m_selectedIndex >= 0 ? m_service->testModelCount(m_selectedIndex) : 0;
}

QString CalibrationViewModel::testModelLabel(int i) const
{
    return m_service && m_selectedIndex >= 0 ? m_service->testModelLabel(m_selectedIndex, i) : QString{};
}

void CalibrationViewModel::applyDialectDefaults()
{
    if (!m_service || m_selectedIndex < 0)
        return;
    if (m_service->calibTypeId(m_selectedIndex) != QLatin1String("cornering"))
        return;
    // Upstream re-creates Cornering_Test_Dlg per run and seeds the sweep by
    // dimension at open (calib_dlg.cpp:1622-1636): JD 0.000 -> 0.250 mm,
    // else 1.0 -> 15.0 mm/s. The selection is the per-run boundary here --
    // edits made while the mode is selected persist until it is left.
    const bool jd = corneringUsesJunctionDeviation();
    m_service->setCalibRange(m_selectedIndex, jd ? 0.0 : 1.0, jd ? 0.25 : 15.0,
                             m_service->calibTypeStep(m_selectedIndex));
}

bool CalibrationViewModel::hasRunSnapshot() const
{
    return m_lastRunParams.valid && m_service && m_selectedIndex >= 0
        && m_service->calibTypeId(m_selectedIndex) == m_lastRunParams.modeId;
}

void CalibrationViewModel::resetPrinterResults()
{
    if (m_printerResults.isEmpty() && !m_printerResultApplied && m_printerInactiveKeys.isEmpty())
        return;
    m_printerResults.clear();
    m_printerResultApplied = false;
    m_printerInactiveKeys.clear();
    emit calibrationParamsChanged();
}

bool CalibrationViewModel::printerPresetWriteSupported() const
{
    return m_service && m_selectedIndex >= 0 && m_service->writesPrinterPreset(m_selectedIndex);
}

bool CalibrationViewModel::filamentPresetSaveSupported() const
{
    if (!m_service || m_selectedIndex < 0)
        return false;
    const int mode = m_service->calibTypeMode(m_selectedIndex);
    return mode == CalibrationService::calibModePaLine()
        || mode == CalibrationService::calibModePaPattern()
        || mode == CalibrationService::calibModePaTower()
        || mode == CalibrationService::calibModeFlowRate();
}

bool CalibrationViewModel::printerResultReady() const
{
    return printerPresetWriteSupported() && hasCalibrationResult();
}

bool CalibrationViewModel::printerResultApplied() const
{
    // The written keys stay "applied" only while the printer tier is dirty;
    // after a successful save the dirty state clears and the section folds.
    return m_printerResultApplied && m_configVm && m_configVm->isPrinterPresetDirty();
}

QString CalibrationViewModel::printerPresetTarget() const
{
    return m_configVm ? m_configVm->currentPrinterPreset() : QString();
}

QString CalibrationViewModel::printerApplyMessage() const
{
    if (m_printerInactiveKeys.isEmpty())
        return QString();
    // D2: one generic hint -- the conditions live in the toggle rules, the
    // UI must not duplicate them.
    return tr("The following settings are currently disabled in the printer preset: %1.\n"
              "Enable their prerequisites under Printer settings -> Motion ability.")
        .arg(m_printerInactiveKeys.join(QStringLiteral(", ")));
}

int CalibrationViewModel::printerResultSourceIndex(int i) const
{
    if (!m_service || m_selectedIndex < 0 || i < 0)
        return -1;
    // RRF keeps one result field per axis pair: Y rides X upstream
    // (calib_dlg.cpp:1254-1264 / 1464-1469), so the *_y fields are omitted
    // by id -- modes without axis pairs (cornering) are untouched.
    const bool rrf = reprapFirmware();
    int visible = -1;
    const int total = m_service->resultFieldCount(m_selectedIndex);
    for (int scan = 0; scan < total; ++scan)
    {
        if (rrf && m_service->resultFieldId(m_selectedIndex, scan).endsWith(QStringLiteral("_y")))
            continue;
        ++visible;
        if (visible == i)
            return scan;
    }
    return -1;
}

int CalibrationViewModel::printerResultFieldCount() const
{
    if (!printerResultReady())
        return 0;
    int count = 0;
    for (int i = 0; printerResultSourceIndex(i) >= 0; ++i)
        ++count;
    return count;
}

QString CalibrationViewModel::printerResultFieldId(int i) const
{
    const int src = printerResultSourceIndex(i);
    return src >= 0 ? m_service->resultFieldId(m_selectedIndex, src) : QString{};
}

QString CalibrationViewModel::printerResultFieldLabel(int i) const
{
    const int src = printerResultSourceIndex(i);
    return src >= 0 ? m_service->resultFieldLabel(m_selectedIndex, src) : QString{};
}

QString CalibrationViewModel::printerResultFieldUnit(int i) const
{
    const int src = printerResultSourceIndex(i);
    if (src < 0)
        return QString{};
    if (m_service->calibTypeId(m_selectedIndex) == QLatin1String("cornering"))
        return CalibrationResultBatch::corneringResultUnit(makeRunContext(/*snapshot=*/true));
    return m_service->resultFieldUnit(m_selectedIndex, src);
}

int CalibrationViewModel::printerResultFieldDecimals(int i) const
{
    const int src = printerResultSourceIndex(i);
    return src >= 0 ? m_service->resultFieldDecimals(m_selectedIndex, src) : 2;
}

double CalibrationViewModel::printerResultValue(const QString &fieldId) const
{
    return m_printerResults.value(fieldId, 0.0).toDouble();
}

void CalibrationViewModel::setPrinterResultValue(const QString &fieldId, double v)
{
    m_printerResults.insert(fieldId, v);
    emit calibrationParamsChanged();
}

QString CalibrationViewModel::printerResultFieldError(const QString &fieldId) const
{
    // Same pure validator the apply path runs -- a field can never display
    // valid and be rejected at apply time.
    if (!printerResultReady() || !hasRunSnapshot())
        return QString();
    const CalibrationResultBatch::Verdict verdict = CalibrationResultBatch::validateReading(
        makeRunContext(/*snapshot=*/true), fieldId, printerResultValue(fieldId));
    return verdict.ok ? QString() : verdict.message;
}

QVariantMap CalibrationViewModel::applyPrinterResultToPreset()
{
    QVariantMap out;
    out.insert(QStringLiteral("ok"), false);
    out.insert(QStringLiteral("error"), QStringLiteral("none"));
    if (!printerResultReady() || !m_configVm)
    {
        out.insert(QStringLiteral("error"), QStringLiteral("no_service"));
        out.insert(QStringLiteral("message"), tr("The printer preset write-back is unavailable."));
        return out;
    }
    if (!hasRunSnapshot())
    {
        out.insert(QStringLiteral("error"), QStringLiteral("invalid_value"));
        out.insert(QStringLiteral("message"),
                   tr("Run the calibration first; readings validate against the swept range."));
        return out;
    }

    const CalibrationResultBatch::RunContext ctx = makeRunContext(/*snapshot=*/true);
    QVector<CalibrationResultBatch::Reading> readings;
    for (int i = 0; i < printerResultFieldCount(); ++i)
    {
        const QString id = printerResultFieldId(i);
        readings.append({id, printerResultValue(id)});
        const CalibrationResultBatch::Verdict verdict =
            CalibrationResultBatch::validateReading(ctx, id, readings.last().value);
        if (!verdict.ok)
        {
            out.insert(QStringLiteral("error"), QStringLiteral("invalid_value"));
            out.insert(QStringLiteral("key"), id);
            out.insert(QStringLiteral("message"), verdict.message);
            return out;
        }
    }

    const QVariantMap batch = CalibrationResultBatch::buildBatch(ctx, readings);
    if (batch.isEmpty())
    {
        out.insert(QStringLiteral("error"), QStringLiteral("invalid_value"));
        out.insert(QStringLiteral("message"), tr("No writable values for this mode."));
        return out;
    }

    const QVariantMap applied = m_configVm->applyPresetConfigValues(QStringLiteral("printer"), batch);
    if (!applied.value(QStringLiteral("ok")).toBool())
    {
        // Validation / apply failures surface the same codes the transaction
        // layer produced; nothing was written.
        return applied;
    }

    m_printerResultApplied = true;
    m_printerInactiveKeys = applied.value(QStringLiteral("inactiveKeys")).toStringList();

    // Upstream wizard saves also append a history entry.
    m_service->addHistoryEntry(
        m_service->calibTypeName(m_selectedIndex),
        m_configVm->currentPrinterPreset(),
        0.0f,
        m_currentNValue,
        QDateTime::currentDateTime().toString(Qt::ISODate),
        false,
        QStringLiteral("printer preset updated (%1)").arg(batch.keys().join(QStringLiteral(", "))),
        0.0f);

    out.insert(QStringLiteral("ok"), true);
    out.insert(QStringLiteral("writtenKeys"), applied.value(QStringLiteral("writtenKeys")));
    out.insert(QStringLiteral("inactiveKeys"), m_printerInactiveKeys);
    emit calibrationParamsChanged();
    return out;
}

bool CalibrationViewModel::savePrinterPreset()
{
    // The only disk path is the standard preset save: a user preset is
    // overwritten, a read-only preset routes to saveAsRequired (the
    // SavePresetDialog flow).
    return m_configVm && m_configVm->requestSavePresetForTier(QStringLiteral("printer"));
}
