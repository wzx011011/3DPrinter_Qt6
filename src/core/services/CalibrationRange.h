#pragma once

#include <cmath>
#include <limits>

namespace OWzx {
// PA_Calibration_Dlg::on_start requires a minimum step of 10 * EPSILON.
inline bool validPaTowerRange(double start, double end, double step)
{
    return std::isfinite(start) && std::isfinite(end) && std::isfinite(step)
        && start >= 0 && step >= 0.001 && end > start && end >= start + step;
}

inline bool validVolumetricRange(double start, double end, double step)
{
    return std::isfinite(start) && std::isfinite(end) && std::isfinite(step)
        && start > 0 && step > 0 && end > start && end >= start + step
        && std::isfinite((end - start + 1) / step);
}

inline bool validVfaRange(double start, double end, double step)
{
    return std::isfinite(start) && std::isfinite(end) && std::isfinite(step)
        && start > 10 && step > 0 && end > start && end >= start + step
        && (end - start) / step < std::numeric_limits<int>::max();
}


// Standard tower blocks are labelled in descending 5 degree increments.
inline bool validTemperatureRange(double start, double end, double step)
{
    return std::isfinite(start) && std::isfinite(end) && step == 5
        && start <= 500 && end >= 155 && start >= end + 5
        && std::floor(start) == start && std::floor(end) == end;
}

// OrcaSlicer calib_dlg.cpp, Retraction dialog on_start.
inline bool validRetractionRange(double start, double end, double step)
{
    return std::isfinite(start) && std::isfinite(end) && std::isfinite(step)
        && start >= 0 && step > 0 && end >= start + step;
}
}
