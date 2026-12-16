#pragma once

#include "core/util/ProjectConfigOverlay.h"
#include <libslic3r/Preset.hpp>
#include <libslic3r/PrintConfig.hpp>
#include <QSet>
#include <algorithm>

namespace OWzx {
struct ProjectFilamentEdits {
  QSet<QString> consumed;
  QList<QHash<QString, QVariant>> bySlot;
};

// Inverse of SliceConfigBuilder::projectFilamentValues. Keep only differences
// so a later preset change does not inherit stale project columns.
inline ProjectFilamentEdits splitProjectFilamentColumns(
    const QHash<QString, QVariant> &config, const QHash<QString, QVariant> &defaults,
    const QStringList &slotNames)
{
  const int count = slotNames.size();
  ProjectFilamentEdits result;
  result.bySlot.resize(count);
  const auto split = [count](const QStringList &columns, const QStringList &indices, bool variant) {
    QList<QStringList> parts(count);
    // A single material owns all nozzle variants even when a legacy file
    // omits filament_self_index.
    if (count == 1 && !columns.isEmpty()) {
      parts.first() = columns;
    } else if (columns.size() == count) {
      for (int i = 0; i < count; ++i)
        parts[i].append(columns.at(i));
    } else if (variant && columns.size() == indices.size()) {
      for (int i = 0; i < indices.size(); ++i) {
        const int slot = indices.at(i).toInt() - 1;
        if (slot < 0 || slot >= count)
          return QList<QStringList>{};
        parts[slot].append(columns.at(i));
      }
    }
    if (std::any_of(parts.cbegin(), parts.cend(), [](const auto &part) { return part.isEmpty(); }))
      return QList<QStringList>{};
    return parts;
  };
  const auto self = QStringLiteral("filament_self_index");
  result.consumed.insert(self);
  QStringList indices;
  owzx::formatProjectConfigArray(config.value(self), indices);
  const auto presetIndices = defaults.value(self).toStringList();
  for (const auto &option : Slic3r::Preset::filament_options()) {
    const QString key = QString::fromStdString(option);
    if (!config.contains(key) || key == "filament_colour" || key == "filament_settings_id")
      continue;
    // Nullable retract overrides need not exist in a factory profile.
    if (!defaults.contains(key) && !Slic3r::is_filament_extruder_override_key(option))
      continue;
    QStringList columns;
    const auto value = config.value(key);
    if (!owzx::formatProjectConfigArray(value, columns)) {
      // The project reader collapses one-element numeric arrays to a
      // scalar. Keep its original type for the editable single-slot field.
      QString scalar;
      if (count != 1 || !owzx::formatProjectConfigScalar(value, scalar))
        continue;
      columns.append(scalar);
    }
    const bool variant = option == "filament_extruder_variant" || Slic3r::filament_options_with_variant.count(option);
    const auto parts = split(columns, indices, variant);
    if (parts.isEmpty())
      continue;
    result.consumed.insert(key);
    const auto base = split(defaults.value(key).toStringList(), presetIndices, variant);
    for (int i = 0; i < count; ++i) {
      const bool samePreset = i && slotNames.at(i) == slotNames.first();
      if (parts.at(i) == (samePreset ? parts.first() : base.value(i)))
        continue;
      result.bySlot[i].insert(key, count == 1 ? value : QVariant(parts.at(i)));
    }
  }
  return result;
}

inline void removeProjectFlushSlot(QVariant &flushMatrix, QVariant &flushVolumes, int n, int slot)
{
  // Keep the original slot identity in every nozzle's directed matrix.
  QStringList matrix, volumes;
  if (owzx::formatProjectConfigArray(flushMatrix, matrix) && !matrix.isEmpty()
      && matrix.size() % (n * n) == 0) {
    QStringList retained;
    for (int i = 0; i < matrix.size(); ++i)
      if (i % n != slot && (i / n) % n != slot)
        retained.append(matrix.at(i));
    flushMatrix = retained;
  }
  if (owzx::formatProjectConfigArray(flushVolumes, volumes) && volumes.size() == 2 * n) {
    volumes.remove(2 * slot, 2);
    flushVolumes = volumes;
  }
}
} // namespace OWzx
