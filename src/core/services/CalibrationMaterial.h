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
    QVariant withFlowRatio(const QVariant &ratios, float value) const;
    void setFlowRatio(float value);
};
}
