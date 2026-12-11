#pragma once

#include <QHash>
#include <QList>
#include <QPointF>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVector>

#include <optional>

#include <libslic3r/PrintConfig.hpp>

namespace OWzx
{

// Value snapshot of all GUI-thread configuration inputs required to assemble
// a libslic3r DynamicPrintConfig on the slice worker thread without reading
// any GUI-owned service members across threads.
struct SliceConfigInputs
{
  QVector<QPointF> bedPoints;
  QHash<QString, QVariant> mergedPresetConfig;
  QStringList filamentSlotNames;
  QList<QHash<QString, QVariant>> filamentSlotValues;
  QStringList filamentSlotColours;
  std::optional<Slic3r::DynamicPrintConfig> plateDynamicConfig;
  // Per-plate filament mapping snapshot (upstream PartPlate::get_real_filament_maps
  // / filament_map_mode, Plater.cpp:11431-11440). Default 3 = fmmDefault.
  int plateFilamentMapMode = 3;
  std::vector<int> plateFilamentMaps;
  bool isBblPrinter = false;
};

class SliceConfigBuilder
{
public:
  // Type-aware config value injection into DynamicPrintConfig (skips unknown keys).
  static void injectPresetConfig(Slic3r::DynamicPrintConfig &config,
                                 const QHash<QString, QVariant> &presetValues);

  // Restores generic enum key maps stripped by DynamicPrintConfig::full_print_config().
  static void restoreGenericEnumMaps(Slic3r::DynamicPrintConfig &config);

  // Builds a resolved plate config (defaults -> enum restore -> merged preset
  // -> plate overrides -> enum restore -> normalize_fdm) shared with drag-time
  // sequential clearance preview.
  static Slic3r::DynamicPrintConfig makeResolvedPlateConfig(
      const QHash<QString, QVariant> &mergedPreset,
      const Slic3r::DynamicPrintConfig *plateCfg);

  // Assembles the full normalized DynamicPrintConfig for a slice worker run
  // from a value snapshot captured on the GUI thread.
  static Slic3r::DynamicPrintConfig buildSlicePrintConfig(
      const SliceConfigInputs &inputs);
};

} // namespace OWzx
