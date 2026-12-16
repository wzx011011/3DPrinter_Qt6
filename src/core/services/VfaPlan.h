#pragma once

#include "CalibrationMaterial.h"
#include <QList>

namespace OWzx {
struct VfaPlan {
    enum Action { Unchanged, ReduceHeight, ReduceSpeed, WarnLimit };
    Action action = Unchanged;
    double layerHeight = 0;
    double end = 0;
    double limit = 0;
};

VfaPlan planVfa(const CalibrationMaterial &material, double start, double end, double step,
                bool resize, bool autoAdjust, const QList<double> &compatibleHeights);
}
