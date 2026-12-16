#pragma once

#include <QHash>
#include <QString>
#include <QVariant>

namespace OWzx {
// Frozen before an asynchronous tower import. No references to live preset slots.
struct CalibrationMaterial {
    QString name;
    QString colour;
    QHash<QString, QVariant> filament;
    QHash<QString, QVariant> merged;

    float flowRatio() const;
    bool applyFlowRatio(QHash<QString, QVariant> &values, float ratio) const;
    bool setFlowRatio(float value);
    // Update the calibrated variant atomically. A false enable leaves the
    // preset's existing PA switch untouched.
    bool applyPressureAdvance(QHash<QString, QVariant> &values, float k, bool enable) const;
};
}
