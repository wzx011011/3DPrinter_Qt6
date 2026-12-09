#include "core/services/CalibrationResultBatch.h"

#include <cmath>

namespace CalibrationResultBatch
{
namespace
{
bool finite(double v) { return std::isfinite(v); }

double sweepMin(double a, double b) { return a < b ? a : b; }
double sweepMax(double a, double b) { return a > b ? a : b; }
} // namespace

Verdict validateReading(const RunContext &ctx, const QString &fieldId, double value)
{
    Verdict v;
    v.ok = false;
    // A NaN / infinite reading never reaches the preset (parse failure
    // upstream aborts the dialog with the generic message).
    if (!finite(value))
    {
        v.message = QObject::tr("Please input a finite number.");
        return v;
    }

    if (ctx.modeId == QLatin1String("input_shaping_freq"))
    {
        // input_shaping_freq_x/_y: 0 < value, within the axis' actual sweep,
        // and not past the upstream sweep ceiling of 500 Hz
        // (CalibrationViewModel table, plan 5.2 section 2.5).
        const bool y = fieldId == QLatin1String("result_freq_y");
        const double lo = sweepMin(y ? ctx.freqStartY : ctx.freqStartX,
                                   y ? ctx.freqEndY : ctx.freqEndX);
        const double hi = sweepMax(y ? ctx.freqStartY : ctx.freqStartX,
                                   y ? ctx.freqEndY : ctx.freqEndX);
        if (value <= 0.0)
        {
            v.message = QObject::tr("The frequency must be greater than 0.");
            return v;
        }
        if (value < lo || value > hi)
        {
            v.message = QObject::tr("The reading must fall inside the swept range %1 - %2 Hz.")
                            .arg(QString::number(lo, 'f', 2), QString::number(hi, 'f', 2));
            return v;
        }
        if (value > 500.0)
        {
            v.message = QObject::tr("The frequency must not exceed 500 Hz.");
            return v;
        }
        v.ok = true;
        return v;
    }

    if (ctx.modeId == QLatin1String("input_shaping_damp"))
    {
        // input_shaping_damp_x/_y: inside the damping sweep and [0, 1].
        const double lo = sweepMin(ctx.start, ctx.end);
        const double hi = sweepMax(ctx.start, ctx.end);
        if (value < lo || value > hi)
        {
            v.message = QObject::tr("The reading must fall inside the swept range %1 - %2.")
                            .arg(QString::number(lo, 'f', 3), QString::number(hi, 'f', 3));
            return v;
        }
        if (value < 0.0 || value > 1.0)
        {
            v.message = QObject::tr("The damping factor must stay between 0 and 1.");
            return v;
        }
        v.ok = true;
        return v;
    }

    if (ctx.modeId == QLatin1String("cornering"))
    {
        // JD branch caps at the def maximum 0.3 mm; the jerk branch only
        // requires a non-negative mm/s value.
        const double lo = sweepMin(ctx.start, ctx.end);
        const double hi = sweepMax(ctx.start, ctx.end);
        if (value < lo || value > hi)
        {
            v.message = QObject::tr("The reading must fall inside the swept range %1 - %2.")
                            .arg(QString::number(lo, 'f', 3), QString::number(hi, 'f', 3));
            return v;
        }
        if (ctx.junctionDeviation && value > 0.3)
        {
            v.message = QObject::tr("The junction deviation must not exceed 0.3 mm.");
            return v;
        }
        if (!ctx.junctionDeviation && value < 0.0)
        {
            v.message = QObject::tr("The cornering speed must not be negative.");
            return v;
        }
        v.ok = true;
        return v;
    }

    v.message = QObject::tr("This calibration mode does not write a printer preset.");
    return v;
}

QVariantMap buildBatch(const RunContext &ctx, const QVector<Reading> &readings)
{
    QVariantMap batch;
    const auto reading = [&readings](const QString &fieldId, double *out) {
        for (const Reading &r : readings)
        {
            if (r.fieldId == fieldId)
            {
                *out = r.value;
                return true;
            }
        }
        return false;
    };

    if (ctx.modeId == QLatin1String("input_shaping_freq"))
    {
        double x = 0.0;
        if (!reading(QStringLiteral("result_freq_x"), &x))
            return {};
        batch.insert(QStringLiteral("input_shaping_freq_x"), x);
        if (!ctx.reprapFirmware)
        {
            double y = 0.0;
            if (!reading(QStringLiteral("result_freq_y"), &y))
                return {};
            batch.insert(QStringLiteral("input_shaping_freq_y"), y);
        }
    }
    else if (ctx.modeId == QLatin1String("input_shaping_damp"))
    {
        double x = 0.0;
        if (!reading(QStringLiteral("result_damp_x"), &x))
            return {};
        batch.insert(QStringLiteral("input_shaping_damp_x"), x);
        if (!ctx.reprapFirmware)
        {
            double y = 0.0;
            if (!reading(QStringLiteral("result_damp_y"), &y))
                return {};
            batch.insert(QStringLiteral("input_shaping_damp_y"), y);
        }
    }
    else if (ctx.modeId == QLatin1String("cornering"))
    {
        double corner = 0.0;
        if (!reading(QStringLiteral("result_cornering"), &corner))
            return {};
        if (ctx.junctionDeviation)
        {
            // Upstream writes a single-element ConfigOptionFloats
            // (Plater.cpp:18070-18077); the tier map stores vectors as lists.
            batch.insert(QStringLiteral("machine_max_junction_deviation"), QVariantList{corner});
        }
        else
        {
            batch.insert(QStringLiteral("machine_max_jerk_x"), QVariantList{corner});
            batch.insert(QStringLiteral("machine_max_jerk_y"), QVariantList{corner});
        }
    }
    else
    {
        return {};
    }

    // Plan 5.2 section 2.5: the run's shaper choice lands only when it was a
    // concrete non-Default type allowed by the current dialect.
    if (!ctx.shaperType.isEmpty() && ctx.shaperType != QLatin1String("Default")
        && ctx.allowedShaperKeys.contains(ctx.shaperType))
        batch.insert(QStringLiteral("input_shaping_type"), ctx.shaperType);
    return batch;
}

QString validateStartParams(const RunContext &ctx, QString *warning)
{
    if (warning)
        warning->clear();

    if (ctx.modeId == QLatin1String("input_shaping_freq"))
    {
        // calib_dlg.cpp:1340-1354.
        if (!finite(ctx.freqStartX) || !finite(ctx.freqEndX) || !finite(ctx.freqStartY)
            || !finite(ctx.freqEndY) || !finite(ctx.start))
            return QObject::tr("Please input valid values:\n(0 < FreqStart < FreqEnd < 500)");
        if (ctx.freqStartX < 0 || ctx.freqEndX > 500
            || (!ctx.reprapFirmware && (ctx.freqStartY < 0 || ctx.freqEndY > 500))
            || ctx.freqStartX >= ctx.freqEndX
            || (!ctx.reprapFirmware && ctx.freqStartY >= ctx.freqEndY))
            return QObject::tr("Please input valid values:\n(0 < FreqStart < FreqEnd < 500)");
        if (ctx.start < 0 || ctx.start >= 1)
            return QObject::tr("Please input a valid damping factor (0 < Damping/zeta factor <= 1)");
        return {};
    }

    if (ctx.modeId == QLatin1String("input_shaping_damp"))
    {
        // calib_dlg.cpp:1542-1554.
        if (!finite(ctx.freqStartX) || !finite(ctx.freqStartY) || !finite(ctx.start)
            || !finite(ctx.end))
            return QObject::tr("Please input valid values:\n(0 < Freq < 500)");
        if (ctx.freqStartX < 0 || ctx.freqStartX > 500
            || (!ctx.reprapFirmware && (ctx.freqStartY < 0 || ctx.freqStartY > 500)))
            return QObject::tr("Please input valid values:\n(0 < Freq < 500)");
        if (ctx.start < 0 || ctx.end > 1 || ctx.start >= ctx.end)
            return QObject::tr("Please input a valid damping factor (0 <= DampingStart < DampingEnd <= 1)");
        return {};
    }

    if (ctx.modeId == QLatin1String("cornering"))
    {
        // calib_dlg.cpp:1733-1759: the ceiling follows the dimension (mm vs
        // mm/s) and the high-value note keeps the start allowed.
        const double maxEndValue = ctx.junctionDeviation ? 0.3 : 100.0;
        const double warningThreshold = ctx.junctionDeviation ? 0.25 : 20.0;
        if (!finite(ctx.start) || !finite(ctx.end))
            return QObject::tr("Please input valid values:\n(0 <= Cornering <= %1)")
                .arg(QString::number(maxEndValue, 'f', 3));
        if (ctx.start < 0 || ctx.end > maxEndValue || ctx.start >= ctx.end)
            return QObject::tr("Please input valid values:\n(0 <= Cornering <= %1)")
                .arg(QString::number(maxEndValue, 'f', 3));
        if (ctx.end > warningThreshold && warning)
            *warning = QObject::tr("NOTE: High values may cause Layer shift (>%1)")
                           .arg(QString::number(warningThreshold, 'f', 3));
        return {};
    }

    return {};
}

QString corneringResultUnit(const RunContext &ctx)
{
    return ctx.junctionDeviation ? QStringLiteral("mm") : QStringLiteral("mm/s");
}
} // namespace CalibrationResultBatch
