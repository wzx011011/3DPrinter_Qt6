#include "LayerHeightEditPolicy.h"

#include <libslic3r/libslic3r.h>

#include <cmath>

namespace LayerHeightEditPolicy
{
namespace
{
double bound(const QVariant &limits, bool lower)
{
  // Machine profiles can carry serialized numbers or numeric options.
  // A zero element participates in the extrema before testing EPSILON.
  const QVariantList entries = limits.canConvert<QVariantList>()
      ? limits.toList() : QVariantList{limits};
  double result = 0.;
  bool found = false;
  for (const auto &entry : entries) {
    bool ok = false;
    const double value = entry.toDouble(&ok);
    if (!ok || !std::isfinite(value))
      continue;
    if (!found || (lower ? value < result : value > result))
      result = value;
    found = true;
  }
  return result;
}
}

Decision evaluate(double requestedMm, const QVariant &minimums, const QVariant &maximums)
{
  // ConfigManipulation.cpp:286-337,376-388. The warning uses the outer
  // limits of *all* extruders, not the active extruder or their intersection.
  const double lower = bound(minimums, true);
  const double upper = bound(maximums, false);
  if (requestedMm < EPSILON)
    return {Action::RequireAdjustment, lower > EPSILON ? lower : 0.2};
  if (upper > EPSILON && requestedMm > upper + EPSILON)
    return {Action::OfferAdjustment, upper};
  if (lower > EPSILON && requestedMm < lower - EPSILON)
    return {Action::OfferAdjustment, lower};
  return {Action::Commit, requestedMm};
}

QVariant editedLimit(const QVariant &values, int activeExtruder, int extruderCount, bool bbl)
{
  if (!bbl || extruderCount < 2)
    return values;
  const QVariantList entries = values.toList();
  const QVariant edited = entries.isEmpty() ? values : entries.value(activeExtruder);
  if (!edited.isValid())
    return values;
  return QVariantList(extruderCount, edited);
}
}
