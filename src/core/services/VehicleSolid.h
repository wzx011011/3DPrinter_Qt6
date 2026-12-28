#pragma once
#include <QString>

namespace OWzx::VehicleFit
{
// Only for the private job directory. Returns the original number of
// intersecting pairs, or -1 if a closed print solid cannot be certified.
int finishSolid(const QString &folder);
}
