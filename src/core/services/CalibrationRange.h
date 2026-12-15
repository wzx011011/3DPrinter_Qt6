#pragma once

#include <cmath>

namespace OWzx {
// OrcaSlicer calib_dlg.cpp, Retraction dialog on_start.
inline bool validRetractionRange(double start, double end, double step)
{
    return std::isfinite(start) && std::isfinite(end) && std::isfinite(step)
        && start >= 0 && step > 0 && end >= start + step;
}
}
