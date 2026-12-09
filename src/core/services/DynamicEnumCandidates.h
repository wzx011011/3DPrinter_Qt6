#pragma once

#include <QBitArray>
#include <QStringList>
#include <QVector>

#include <libslic3r/PrintConfig.hpp>

// DynamicEnumCandidates - runtime dropdown candidates for options whose lists
// are filled outside the static config defs (upstream
// Choice::register_dynamic_list, Field.hpp:426-442 / Field.cpp:1500-1502).
// Pure functions over caller-provided state; ConfigViewModel owns the state
// (slot presets, colours, gcode flavor) and pushes the results into the
// option models.
namespace DynamicEnumCandidates
{
/// Which provider computes a binding's candidates. Mirrors the upstream
/// registrations: the two filament tables (Plater.cpp:1319-1401,
/// registered Plater.cpp:2777-2785) and the printer input-shaper menu
/// (Tab.cpp:6604-6703).
enum class Source
{
  FilamentSlots,          ///< dynamic_filament_list: every slot
  PhysicalFilamentSlots,  ///< dynamic_physical_filament_list: mixed slots skipped
  ShaperTypesForFlavor    ///< input_shaper_types_for_flavor
};

struct Binding
{
  const char *key;
  Source source;
};

/// The upstream registration table, one entry per key. Adding a runtime
/// candidate source = adding one row here plus its provider.
/// Upstream register list (Plater.cpp:2777-2785): physical table
/// support_filament / support_interface_filament / wipe_tower_filament;
/// full table outer_wall_filament_id / inner_wall_filament_id /
/// sparse_infill_filament_id / internal_solid_filament_id /
/// top_surface_filament_id / bottom_surface_filament_id. Tab.cpp:6643-6703
/// registers the input_shaping_type filtering. No "extruder" (upstream never
/// registered it), no printhost_port / printer_agent (they live in
/// PhysicalPrinterDialog / the agent registry, not on a Tab page).
const QVector<Binding> &bindings();

struct Candidates
{
  QStringList labels;
  /// Write-back form of each entry: 1-based decimal slot numbers for the
  /// filament tables, enum_values keys for the shaper types.
  QStringList values;
  /// "#RRGGBB" swatch per entry ("" = no chip, e.g. the Default entry),
  /// same length as labels.
  QStringList colors;
  bool intValues = false;
  bool openEnum = false;
};

/// Upstream DynamicFilamentList::update (Plater.cpp:1361-1400): the first
/// entry is "Default" (value "0", no swatch); then one entry per slot with
/// the filament display type (DynamicPrintConfig::get_filament_type, e.g.
/// "PLA" / "Sup.PLA"), the slot colour swatch and the 1-based slot number.
/// physicalOnly skips mixed slots (Plater.cpp:1390-1391,
/// PresetBundle::is_mixed_filament); Qt has no mixed slots today, so callers
/// pass an all-false array and the D2 unit test pins the filter itself.
Candidates filamentSlots(const QStringList &filamentTypes, const QStringList &slotColours,
                         const QBitArray &mixedSlots, bool physicalOnly);

/// Upstream input_shaper_types_for_flavor (Tab.cpp:6604-6641): the allowed
/// InputShaperType list per G-code dialect, in upstream order, expressed as
/// the def's enum_values keys. labels/colors stay empty -- the caller maps
/// the keys through the row's def labels so the enum-label translation table
/// stays in one place (upstream update_input_shaper_menu picks the
/// translated def->enum_labels[idx] for every allowed entry).
Candidates shaperTypes(Slic3r::GCodeFlavor flavor);
} // namespace DynamicEnumCandidates
