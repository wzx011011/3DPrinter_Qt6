#pragma once
#include <QImage>

namespace OWzx::VehicleFit
{
// Read the fixed layout emitted by the local template only. Never a general
// glTF importer. The caller runs this on a worker before publishing results.
QImage renderVehicle(const QString &master, float yawDegrees, float pitchDegrees);
}
