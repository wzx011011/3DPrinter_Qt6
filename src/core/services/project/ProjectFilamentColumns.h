#pragma once

#include "core/services/FilamentFlushConfig.h"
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

// Project archives supply string lists through the metadata reader and
// serialized coFloats through LoadConfig. A 1x1 matrix can also be a scalar.
inline QStringList projectFlushColumn(const QVariant &value)
{
  QStringList values;
  if (!owzx::formatProjectConfigArray(value, values)) {
    QString text;
    if (owzx::formatProjectConfigScalar(value, text) && !text.trimmed().isEmpty())
      values = text.split(',');
  }
  return values;
}

// delta > 0 inserts consecutive slots, delta == -1 deletes one. Matrix
// layout is [head][from][to]; the unload/load pairs are shared by all heads.
// Keep authored cells by identity, including asymmetric and zero entries.
inline bool remapProjectFlushSlots(QVariant &flushMatrix, QVariant &flushVolumes,
                                   int count, int slot, int delta,
                                   const QHash<QString, QVariant> &effective)
{
  if (count <= 0 || count > int(MAXIMUM_EXTRUDER_NUMBER) || slot < 0 || slot > count
      || (delta <= 0 && (delta != -1 || slot >= count || count == 1))
      || delta > int(MAXIMUM_EXTRUDER_NUMBER) - count)
    return false;
  if (!flushMatrix.isValid() && !flushVolumes.isValid())
    return true; // Leave projects without authored flush settings implicit.
  const auto matrix = projectFlushColumn(flushMatrix);
  const auto pairs = projectFlushColumn(flushVolumes);
  if (matrix.empty() && pairs.empty())
    return true;
  const auto valid = [](const QString &cell) {
    bool ok = false;
    const double number = cell.toDouble(&ok);
    return ok && std::isfinite(number);
  };
  if (pairs.size() % 2 || !std::all_of(pairs.begin(), pairs.end(), valid)
      || !std::all_of(matrix.begin(), matrix.end(), valid))
    return false;

  // A file from an older editor may have grown its slot list without
  // expanding the matrix. Decode the previous stride before changing it.
  const int previousHeads = std::max(1, int(projectFlushColumn(effective.value("flush_multiplier")).size()));
  const int printerHeads = int(projectFlushColumn(effective.value("nozzle_diameter")).size());
  int oldCount = count;
  int oldHeads = 0;
  if (!matrix.empty()) {
    if (previousHeads > int(MAXIMUM_EXTRUDER_NUMBER))
      return false;
    const auto width = int(std::sqrt(double(matrix.size() / previousHeads)));
    const auto bySlots = matrix.size() % (count * count) == 0 ? matrix.size() / (count * count) : 0;
    if (bySlots && (bySlots == previousHeads || bySlots == printerHeads || bySlots == 1
                    || qsizetype(width) * width * previousHeads != matrix.size())) {
      oldHeads = int(bySlots);
    } else if (width > 0 && width <= int(MAXIMUM_EXTRUDER_NUMBER)
               && qsizetype(width) * width * previousHeads == matrix.size()) {
      oldCount = width;
      oldHeads = previousHeads;
    } else {
      return false;
    }
  }
  const int heads = std::max({1, oldHeads, printerHeads, previousHeads});
  if (heads > int(MAXIMUM_EXTRUDER_NUMBER))
    return false;
  const int size = count + delta;
  const auto previous = [slot, delta](int i) {
    if (i < slot)
      return i;
    return i < slot + delta ? -1 : i - delta;
  };
  using Floats = Slic3r::ConfigOptionFloats;
  Slic3r::DynamicPrintConfig layout;
  layout.option<Floats>("nozzle_diameter", true)->values.resize(size_t(heads));
  auto &values = layout.option<Floats>("flush_volumes_vector", true)->values;
  // FilamentFlushConfig uses the first pair when growing and the engine's
  // default pair if none was supplied. Apply that policy at the insertion.
  const auto &defaults = Slic3r::print_config_def.get("flush_volumes_vector")
                             ->get_default_value<Floats>()->values;
  values.resize(size_t(2 * size));
  QStringList volumes;
  volumes.reserve(2 * size);
  for (int i = 0; i < size; ++i) {
    const int source = std::max(0, previous(i));
    for (int k = 0; k < 2; ++k) {
      const int index = 2 * source + k;
      const auto text = pairs.isEmpty() ? QString::number(defaults[k])
                                       : pairs.at(index < pairs.size() ? index : k);
      values[2 * i + k] = text.toDouble();
      volumes.append(text);
    }
  }
  // Let the slicing code generate only the missing directions/heads.
  // In particular, never initialize from PrintConfig's synthetic 4x4 table.
  ensureFilamentFlushConfig(layout, size);
  const auto &generated = layout.option<Floats>("flush_volumes_matrix")->values;
  QStringList result;
  result.reserve(qsizetype(generated.size()));
  for (int h = 0; h < heads; ++h)
    for (int i = 0; i < size; ++i)
      for (int j = 0; j < size; ++j) {
        const int from = previous(i), to = previous(j);
        if (h < oldHeads && from >= 0 && to >= 0 && from < oldCount && to < oldCount)
          result.append(matrix.at((h * oldCount + from) * oldCount + to));
        else
          result.append(QString::number(generated[(h * size + i) * size + j], 'g', QLocale::FloatingPointShortest));
      }
  flushMatrix = result;
  flushVolumes = volumes;
  return true;
}

inline bool insertProjectFlushSlots(QHash<QString, QVariant> &project,
                                    const QHash<QString, QVariant> &effective,
                                    int count, int slot, int added)
{
  auto matrix = project.value("flush_volumes_matrix");
  auto pairs = project.value("flush_volumes_vector");
  if (!remapProjectFlushSlots(matrix, pairs, count, slot, added, effective))
    return false;
  if (matrix.isValid())
    project.insert("flush_volumes_matrix", matrix);
  if (pairs.isValid())
    project.insert("flush_volumes_vector", pairs);
  return true;
}
} // namespace OWzx
