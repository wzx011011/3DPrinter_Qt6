#pragma once

#include <QHash>
#include <QSet>
#include <QString>
#include <QVariant>

#include <functional>

#include <libslic3r/PrintConfig.hpp>

// OptionToggleRules - port of the upstream dependent-option rules that grey
// out (toggle_field / toggle_option) or hide (toggle_line) settings rows from
// the values of other settings:
//   - Print:    ConfigManipulation::toggle_print_fff_options
//               (ConfigManipulation.cpp:712-1185)
//   - Printer:  TabPrinter::toggle_options (Tab.cpp:6061-6240)
//   - Filament: TabFilament::toggle_options
// Pure functions over value lookups; ConfigViewModel feeds the results to the
// option models. Upstream calls run in order and a later call on the same key
// overrides an earlier one, so the result sets are built the same way.
//
// The same upstream functions also rewrite values (apply(config, &new_conf)
// / load_config): those land in Result::forced, keyed for the tier the
// function edits, and the caller writes them back. The firmware-retraction
// wipe conflict (TabPrinter::toggle_options MessageDialog) is reported via
// Result::firmwareRetractionConflict for the caller to ask about.
namespace OptionToggleRules
{
using Lookup = std::function<QVariant(const QString &key)>;

struct Context
{
  Lookup print;     ///< effective print (process) values of the edited scope
  Lookup printer;   ///< effective printer preset values
  Lookup filament;  ///< effective filament preset values
  Lookup project;   ///< project-level values (curr_bed_type); may be empty
  bool isBblPrinter = false;  ///< PresetBundle::is_bbl_vendor()
  bool supportWrappingDetection = false; ///< DevPrinterConfigUtil::support_wrapping_detection(printer_type)
  bool isGlobalConfig = true; ///< false for object / volume / plate scope
  /// Printer vectors read this extruder's entry (the Extruder N page shown;
  /// upstream TabPrinter::toggle_options runs per extruder page).
  int extruderIndex = 0;
  /// Filament slot count (upstream filament_cnt =
  /// preset_bundle->filament_presets.size(), ConfigManipulation.cpp:536);
  /// 0 disables the reset_invalid_filament repair pass.
  int filamentCount = 0;
  /// v2.5.3 B4: whether 0-based slot `slot` is a virtual mixed slot
  /// (upstream PresetBundle::is_mixed_filament). The physical-only keys
  /// (support_filament / support_interface_filament / wipe_tower_filament)
  /// additionally reset when they point at a mixed slot
  /// (ConfigManipulation.cpp:636-667 is_mixed branch); unset = no mixed
  /// slots (the pre-B4 behaviour).
  std::function<bool(int slot0Based)> isMixedSlot;
  /// Plater global config lookup (upstream wxGetApp().plater()->config(),
  /// ConfigManipulation.cpp:655-658): the fallback source for
  /// Result::filamentRepairs. Empty lookup = every fallback is 0.
  Lookup globalConfig;
};

/// Filament "Setting Overrides" row (TabFilament::add_filament_overrides_page
/// near-label checkbox): checked = the filament carries its own value
/// (not nil); unchecked rows show the inherited printer / process value.
struct OverrideState
{
  bool checked = false;
  bool checkEnabled = true;
  QVariant inheritedValue;
};

struct Result
{
  QSet<QString> hidden;   ///< toggle_line(key, false)
  QSet<QString> disabled; ///< toggle_field / toggle_option(key, false)
  /// Upstream value rewrites (only keys whose value actually changes).
  QHash<QString, QVariant> forced;
  /// reset_invalid_filament repairs (ConfigManipulation.cpp:636-667): the 9
  /// filament slot selectors whose value is past the last slot, mapped to
  /// their plater-global fallback. The caller applies them to whatever scope
  /// owns the edited config (the global tier is repaired by the slot-shrink
  /// entries instead -- upstream's global pass falls back to itself, a
  /// no-op).
  QHash<QString, QVariant> filamentRepairs;
  /// use_firmware_retraction && wipe && retract_before_wipe < 100%.
  bool firmwareRetractionConflict = false;
  /// Filament tier only: override rows keyed by filament_* option key.
  QHash<QString, OverrideState> overrides;
  /// Tab pages the config removes (TabPrinter::build_unregular_pages).
  QSet<QString> hiddenPages;
};

Result printToggles(const Context &ctx);
Result printerToggles(const Context &ctx);
Result filamentToggles(const Context &ctx);

/// Resolve a printer preset's G-code flavor to the engine enum from any
/// stored form (def enum_values key, English / zh label, legacy index).
/// Defaults to gcfMarlinLegacy (the def default, index 0) when unresolvable.
/// Shared by the flavor-dependent rules and the calibration flows so the
/// key->enum mapping lives in exactly one place.
Slic3r::GCodeFlavor gcodeFlavorOf(const Lookup &printerValues);

/// Upstream has_junction_deviation (Plater.cpp:1403-1416): the Marlin
/// firmware dialect with a nonzero first machine_max_junction_deviation
/// entry. Drives the cornering dimension (mm vs mm/s), the cornering write
/// key and the IS/Cornering defaults. Deliberately NOT the jerk gating rule
/// -- upstream toggle_option keeps jerk disabled while ANY JD entry is
/// nonzero (Tab.cpp:7036-7046, all-of-zero), a different predicate.
bool printerUsesJunctionDeviation(const Lookup &printerValues);
} // namespace OptionToggleRules
