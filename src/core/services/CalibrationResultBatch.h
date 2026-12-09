#pragma once

#include <QVariant>
#include <QVector>

// CalibrationResultBatch - the single source of truth for the calibration
// printer-preset write-back (plan 5.2 section 2.5): start-time parameter
// validation with the upstream dialog messages (calib_dlg.cpp:1340-1354,
// 1542-1554, 1733-1759), per-field result reading validation, and the
// printer-preset batch builder feeding
// ConfigViewModel::applyPresetConfigValues("printer", ...).
// CalibrationViewModel::printerResultFieldError and
// applyPrinterResultToPreset share the same pure functions, so a reading can
// never be displayed valid and rejected at apply time (or vice versa).
namespace CalibrationResultBatch
{
/// Everything the validation and the batch build need: the mode, the
/// printer dialect context, and the parameter values the run actually
/// swept (the start-time snapshot, not the possibly re-edited current
/// ones).
struct RunContext
{
    QString modeId; // input_shaping_freq | input_shaping_damp | cornering
    bool reprapFirmware = false;      // gcfRepRapFirmware: Y rides X
    bool junctionDeviation = false;   // Marlin firmware + nonzero JD (cornering dimension)
    // Edited / swept parameter values (start-time snapshot for the readings).
    double freqStartX = 0.0;
    double freqEndX = 0.0;
    double freqStartY = 0.0;
    double freqEndY = 0.0;
    double start = 0.0;
    double end = 0.0;
    // The run's chosen shaper enum_values key ("" = Default / none).
    QString shaperType;
    // Dialect-filtered shaper candidate keys at run time; input_shaping_type
    // only lands in the batch when the run's choice is one of these.
    QStringList allowedShaperKeys;
};

struct Reading
{
    QString fieldId;
    double value = 0.0;
};

struct Verdict
{
    bool ok = false;
    QString message; // user-facing reason when !ok
};

/// Validate one result reading against the run's actual sweep (plan 5.2
/// section 2.5). The def-bound second gate (frequency <= 1000, damping
/// <= 1, JD <= 0.3) runs in ConfigOptionModel::validateValue during apply.
Verdict validateReading(const RunContext &ctx, const QString &fieldId, double value);

/// Printer-preset batch for valid readings:
///   input_shaping_freq  -> input_shaping_freq_x (+ _y when not RRF)
///   input_shaping_damp  -> input_shaping_damp_x (+ _y when not RRF)
///   cornering, JD       -> machine_max_junction_deviation (one-element list)
///   cornering, jerk     -> machine_max_jerk_x + machine_max_jerk_y (lists)
/// plus input_shaping_type when the run picked a concrete non-Default shaper
/// from the dialect list. An invalid reading returns an empty map -- callers
/// validate first.
QVariantMap buildBatch(const RunContext &ctx, const QVector<Reading> &readings);

/// Upstream on_start validation over the edited parameter values. Returns
/// the blocking error message ("" = valid); `warning` receives the
/// non-blocking cornering high-value note ("" = none). The messages mirror
/// the upstream _L strings so the UI wording stays aligned.
QString validateStartParams(const RunContext &ctx, QString *warning = nullptr);

/// The unit string of the cornering result: "mm" in the junction-deviation
/// branch, "mm/s" in the classic jerk branch.
QString corneringResultUnit(const RunContext &ctx);
} // namespace CalibrationResultBatch
