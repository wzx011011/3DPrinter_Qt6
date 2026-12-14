#pragma once

#include <QVariant>

// OrcaSlicer ConfigManipulation::check_layer_height applies to edits of the
// nominal layer height. Adaptive slicing has its own nozzle-dependent limits.
namespace LayerHeightEditPolicy
{
enum class Action { Commit, OfferAdjustment, RequireAdjustment };

struct Decision
{
  Action action;
  double heightMm;
};

Decision evaluate(double requestedMm, const QVariant &minimums, const QVariant &maximums);

// Tab::on_value_change synchronizes only BBL multi-extruder machines.
QVariant editedLimit(const QVariant &values, int activeExtruder, int extruderCount, bool bbl);
}
