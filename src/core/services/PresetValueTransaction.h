#pragma once

#include <QPair>
#include <QVariant>
#include <QVector>

class ConfigOptionModel;

// PresetValueTransaction - port of the upstream Tab::apply_preset_config_values
// two-phase contract (Tab.hpp:428-461, Tab.cpp:1688-1771):
//   Phase 1 (plan): deserialize + validate the WHOLE batch on a scratch basis
//   before touching the edited preset -- any failure aborts with no writes
//   (Tab.cpp:1712-1733).
//   Phase 2 (commit): all-or-nothing. Every key goes through the same write
//   path as a hand edit; a failing or throwing commit restores the snapshot
//   and recalculates the derived state (Tab.cpp:1735-1763).
// The caller owns what "hand edit" means: commitOne wraps the model write +
// tier-map write, restore puts the snapshot back and the caller re-runs the
// derived-state pipeline afterwards.
namespace PresetValueTransaction
{
struct PlannedWrite
{
  int row = -1;
  QString key;
  QVariant value;
};

struct Plan
{
  bool ok = false;
  /// Planned writes in caller order; empty unless ok.
  QVector<PlannedWrite> writes;
  QString errorKey;
  /// "unknown_key" | "readonly_key" | "invalid_value"
  QString errorKind;
  /// User-facing reason for the failing key (empty when ok).
  QString errorMessage;
};

/// Phase 1: validate every (key, value) pair against the tier's option model
/// and the tier's option set, keeping caller order -- upstream takes a
/// std::vector of pairs and rejects duplicate keys ("the transaction must
/// not resolve an incidental write order", Tab.hpp:448-449).
/// `keyBelongsToTier` mirrors preset_type_options (Slic3r::Preset::
/// printer/filament/print_options, Tab.cpp:1645-1654); validateValue mirrors
/// the strict deserialization.
Plan plan(const ConfigOptionModel &model,
          const std::function<bool(const QString &key)> &keyBelongsToTier,
          const QVector<QPair<QString, QVariant>> &values);

/// Phase 2: all-or-nothing commit. commitOne(row, value) performs one write
/// and returns false on failure; restore() is invoked (once) when any write
/// fails or throws, and commit then returns false with nothing left half
/// applied beyond what restore undoes (Tab.cpp:1735-1763).
bool commit(const QVector<PlannedWrite> &writes,
            const std::function<bool(int row, const QVariant &value)> &commitOne,
            const std::function<void()> &restore);
} // namespace PresetValueTransaction
