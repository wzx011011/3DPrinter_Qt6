#pragma once

#include <QHash>
#include <QList>
#include <QPointF>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVector>

#include <memory>
#include <optional>

#include <libslic3r/PrintConfig.hpp>

namespace Slic3r {
class Model;
class Print;
}

namespace OWzx
{

// Value snapshot of all GUI-thread configuration inputs required to assemble
// a libslic3r DynamicPrintConfig on the slice worker thread without reading
// any GUI-owned service members across threads.
struct SliceConfigInputs
{
  // Plate-local fallback outline in millimeters, below preset and plate config.
  QVector<QPointF> bedPoints;
  QHash<QString, QVariant> mergedPresetConfig;
  QStringList filamentSlotNames;
  QList<QHash<QString, QVariant>> filamentSlotValues;
  QStringList filamentSlotColours;
  std::optional<Slic3r::DynamicPrintConfig> plateDynamicConfig;
  // Per-plate filament mapping snapshot (upstream PartPlate::get_real_filament_maps
  // / filament_map_mode, Plater.cpp:11431-11440). Default 4 = fmmDefault.
  int plateFilamentMapMode = 4;
  std::vector<int> plateFilamentMaps;
  // Multi-nozzle batch A: per-filament nozzle-group / nozzle-volume plate
  // maps (upstream PartPlate::get_filament_nozzle_maps / get_filament_volume_maps,
  // PartPlate.hpp:364-370). Sized/normalized in buildSlicePrintConfig so
  // Print::apply's update_values_to_printer_extruders* sees the exact
  // upstream keys ("filament_nozzle_map" / "filament_volume_map") at
  // filament-count width — the engine only trusts a volume map sized to the
  // filament count (PrintConfig.cpp:12020-12021).
  std::vector<int> plateFilamentNozzleMap;
  std::vector<int> plateFilamentVolumeMap;
  // v2.5.3 B4 (混色): the 7 project-level mixed-filament keys
  // (filament_is_mixed / filament_mixed_components / ... as QStringList
  // columns, bools as "0"/"1"). buildSlicePrintConfig writes them sized to
  // the slot count as typed engine vectors (upstream full_fff_config's
  // out.apply(project_config), PresetBundle.cpp:210).
  QHash<QString, QVariant> mixedFilamentConfig;
  bool isBblPrinter = false;
};

class SliceConfigBuilder
{
public:
  // Decode an entire nullable filament vector before replacing any live value.
  static std::unique_ptr<Slic3r::ConfigOption> parseFilamentOverride(
      const Slic3r::ConfigOptionDef &def, const QVariant &value);

  // Type-aware injection into DynamicPrintConfig (skips unknown keys).
  // A valid preset bed overrides printable_area in unscaled millimeters.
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

  // Project-level vectors for multi-filament export and CLI preset layering.
  static QHash<QString, QVariant> projectFilamentValues(const SliceConfigInputs &inputs);

  // Assembles the full normalized DynamicPrintConfig for a slice worker run
  // from a value snapshot captured on the GUI thread.
  static Slic3r::DynamicPrintConfig buildSlicePrintConfig(
      const SliceConfigInputs &inputs);

  // After all job overlays, isolate deleted components on unrelated plates
  // and check authored tool assignments before Print::apply normalizes them.
  static void preparePlateMixes(Slic3r::DynamicPrintConfig &config,
                                const SliceConfigInputs &inputs, const Slic3r::Model &model);

  // If the resolved print's prime tower footprint (actual estimated width,
  // depth, rib/cone first-layer outline, rotation and brim) extends outside
  // the shared printable area or enters a bed exclusion area, shifts
  // wipe_tower_x/y for print.get_plate_index() to the nearest valid position.
  // Leaves already-valid positions untouched; returns true if config changed.
  static bool fitWipeTowerToPrintableArea(Slic3r::DynamicPrintConfig &config,
                                          const Slic3r::Print &print);
};

} // namespace OWzx
