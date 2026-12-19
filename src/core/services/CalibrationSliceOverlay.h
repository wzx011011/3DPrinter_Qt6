#pragma once

#include <libslic3r/PrintConfig.hpp>
#include <libslic3r/calib.hpp>

#include <vector>

namespace Slic3r
{
class Model;
}

namespace OWzx
{

/// One PA pattern's stable logical assignment: the (speed, acceleration)
/// combination, the logical plate it belongs to, and its bed-relative
/// arrangement center in millimeters.
struct PaPatternPlacement
{
    double speed = 0.0;
    double accel = 0.0;
    int plateOrdinal = 0;
    Slic3r::Vec2d center{0.0, 0.0};
};

/// The stable logical-bed assignment for one PA pattern run. Computed ONCE
/// at planning time and consumed by every plate's slice job, so the plan and
/// the executed per-plate subsets cannot diverge (upstream arranges once in
/// Plater::_calib_pa_pattern, Plater.cpp:17034-17047, and creates one plate
/// per bed, Plater.cpp:17059-17077). `plates == 0` means at least one
/// pattern fits no bed (footprint larger than the bed, above printable
/// height, or blocked by exclusions everywhere): the run is impossible.
struct PaPatternPlan
{
    int plates = 0;
    std::vector<PaPatternPlacement> items;
};

} // namespace OWzx

// CalibrationSliceOverlay - the generation-time job config overlay for the
// flow, temperature, retraction and printer-preset calibration modes (upstream
// Plater.cpp:17778-17838, 17916-18118). Upstream mutates the active calibration project's
// printer / print / filament / object[0] configs before slicing so user
// settings (resonance avoidance, low jerk/JD limits, active input shaper,
// pressure advance, cooling slowdown, infill/walls, non-spiral mode, ...)
// do not skew the sweep tower. OWzx slices calibration jobs without an
// isolated user-preset project, so the same rules are applied to the slice
// worker's job-local DynamicPrintConfig and cloned Model -- ConfigViewModel
// and user presets are never touched.
namespace OWzx::CalibrationSliceOverlay
{
/// Apply calibration overrides to the slice job only. Percentage flow tests
/// use Plater::adjust_settings_for_flowrate_calib (17226-17347). Upright
/// temperature towers use Plater::calib_temp (17520-17584). Retraction uses
/// Plater::calib_retraction (17778-17838), including the horizontal cut.
/// VFA uses Plater::calib_VFA (17843-17912) for band scaling and spiral mode.
/// PA Line, Tower and Pattern use Plater::calib_pa (16874-17203). Pattern
/// replaces the isolated job model with one handle per pattern and the
/// per-layer custom G-code of the patterns assigned to `plateOrdinal`
/// (0 = the historical single-plate run; 1.. = one plate of an auto-split
/// run, see planPaPatternPlates).
/// Input shaping and cornering use the rules below. Other modes return
/// false and leave both the config and the model untouched.
///
/// Verbatim upstream rules (Plater.cpp:17916-18118, the branch per mode):
/// - printer: machine_max_junction_deviation / machine_max_jerk_x+y raised
///   (freq/damp) or set to params.end (cornering) by the
///   has_junction_deviation branch; resonance_avoidance=false;
///   input_shaping_emit=false (freq/damp) / true + input_shaping_type=
///   Disable (cornering).
/// - print: default_junction_deviation or default_jerk zeroed on every
///   element (branch-specific, set_config_values semantics); freq/damp also
///   accel_to_decel_enable=true + accel_to_decel_factor=100% (cornering does
///   not); enable_overhang_speed=false, timelapse_type=tlTraditional,
///   wall_loops=1, top_shell_layers=0, bottom_shell_layers=1,
///   sparse_infill_density=0%, detect_thin_wall=false, spiral_mode=true,
///   spiral_mode_smooth=false, bottom_surface_pattern=ipRectilinear,
///   outer_wall_speed=min(machine_max_speed_x[0], machine_max_speed_y[0]),
///   default_acceleration=outer_wall_acceleration=
///   machine_max_acceleration_extruding[0], precise_z_height=false;
///   freq additionally layer_height=0.2.
/// - filament: zero_pressure_advance_where_disabled (Plater.cpp:401-421 --
///   every variant with enable_pressure_advance=false gets enable=true,
///   pressure_advance=0, adaptive_pressure_advance=false, short vectors
///   widened); slow_down_layer_time={0}, slow_down_min_speed={0},
///   slow_down_for_layer_cooling={false}; cornering additionally raises
///   filament_max_volumetric_speed to max(current, 200).
/// - model.objects[0] (when present): brim_type=btOuterOnly, brim_width=3.0,
///   brim_object_gap=0.0.
///
/// Upstream dereferences printer vectors unguarded (front() / get_at(0));
/// here an empty vector skips its derived write instead of crashing the
/// slice worker (the only intentional deviation, documented per site).
/// For the volumetric tower only, convert the job-local sweep to linear
/// speeds after resolving the nozzle and filament (Plater.cpp 17696-17776).
bool apply(Slic3r::DynamicPrintConfig &config,
           Slic3r::Model &model,
           Slic3r::Calib_Params &params,
           const Slic3r::Vec2d &plateOrigin = Slic3r::Vec2d::Zero(),
           bool isBblPrinter = false,
           int plateOrdinal = 0,
           const OWzx::PaPatternPlan *patternPlan = nullptr);

/// Plans the PA pattern multi-plate split. Applies configurePaPattern to a
/// private copy of the resolved job config, builds the single-pattern
/// footprint and arranges the full speed x acceleration set with the same bed +
/// exclusion rules the slice job applies. Returns the full stable assignment
/// (see OWzx::PaPatternPlan); an empty plan (plates == 0) is the fail-closed
/// "fits nowhere" answer. Throws the same invalid_argument errors as apply()
/// for invalid inputs. Pure planning: never touches presets, the project or
/// the caller's config.
OWzx::PaPatternPlan planPaPattern(const Slic3r::DynamicPrintConfig &resolvedConfig,
                                  const Slic3r::Calib_Params &params,
                                  bool isBblPrinter);
} // namespace OWzx::CalibrationSliceOverlay
