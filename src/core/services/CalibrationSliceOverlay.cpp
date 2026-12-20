#include "core/services/CalibrationSliceOverlay.h"
#include "core/model/PartPlateGridLayout.h"
#include "core/services/BeltCalibration.h"
#include "core/services/CalibrationRange.h"

#include <libslic3r/Arrange.hpp>
#include <libslic3r/ClipperUtils.hpp>
#include <libslic3r/CutUtils.hpp>
#include <libslic3r/Flow.hpp>
#include <libslic3r/ParameterUtils.hpp>
#include <charconv>
#include <set>
#include <libslic3r/Model.hpp>
#include <stdexcept>
#include <libslic3r/PrintConfig.hpp>

#include <algorithm>
#include <cmath>

namespace OWzx::CalibrationSliceOverlay
{
namespace
{
using namespace Slic3r;

// Plater.cpp:1403-1416 has_junction_deviation: Marlin firmware dialect with
// a nonzero first machine_max_junction_deviation entry.
bool hasJunctionDeviation(const DynamicPrintConfig &printer)
{
  const auto *flavor = printer.option<ConfigOptionEnum<GCodeFlavor>>("gcode_flavor");
  const auto *jd = printer.option<ConfigOptionFloats>("machine_max_junction_deviation");
  return flavor && flavor->value == GCodeFlavor::gcfMarlinFirmware && jd
      && !jd->values.empty() && jd->values.front() > 0.0;
}

// Plater.cpp:385-396 set_config_values: overwrite every existing element of
// the nullable vector in place; skip (with the same intent as the upstream
// log line) when the key is absent or the vector empty.
template <typename OptionType, typename T>
void setAllElements(DynamicPrintConfig &config, const char *key, T value)
{
  auto *opt = config.option<OptionType>(key);
  if (!opt)
    return;
  for (size_t i = 0; i < opt->values.size(); ++i)
    opt->values[i] = value;
}

// First element of a printer vector, or NaN when empty/absent (upstream
// dereferences unguarded; the caller skips the derived write instead).
double firstOrNaN(const DynamicPrintConfig &printer, const char *key)
{
  const auto *opt = printer.option<ConfigOptionFloats>(key);
  if (!opt || opt->values.empty())
    return std::numeric_limits<double>::quiet_NaN();
  return opt->values.front();
}

// Plater.cpp:401-421 zero_pressure_advance_where_disabled: every extruder
// variant with pressure advance disabled is forced to an explicit 0 so the
// stored value cannot skew the sweep; enabled variants keep their value.
void zeroPressureAdvanceWhereDisabled(DynamicPrintConfig &filament)
{
  auto *enablePa = filament.option<ConfigOptionBools>("enable_pressure_advance");
  auto *pa = filament.option<ConfigOptionFloats>("pressure_advance");
  auto *adaptivePa = filament.option<ConfigOptionBools>("adaptive_pressure_advance");
  if (!enablePa || !pa || !adaptivePa || pa->empty() || adaptivePa->empty())
    return;
  // All variant keys share the variant count; widen a short one rather than
  // index past it (upstream resize semantics).
  if (pa->size() < enablePa->size())
    pa->resize(enablePa->size());
  if (adaptivePa->size() < enablePa->size())
    adaptivePa->resize(enablePa->size());
  for (size_t variant = 0; variant < enablePa->size(); ++variant)
  {
    if (enablePa->get_at(variant))
      continue;
    enablePa->values[variant] = true;
    pa->values[variant] = 0.0;
    adaptivePa->values[variant] = false;
  }
}

// The shared body of all three modes (Plater.cpp:17936-17979 /
// 18005-18046 / 18063-18114 differ only where flagged).
void applyCommon(Slic3r::DynamicPrintConfig &config,
                 Slic3r::Model &model,
                 const Calib_Params &params,
                 bool isCornering,
                 bool zeroLayerHeightTo02)
{
  DynamicPrintConfig &printer = config;
  const bool jd = hasJunctionDeviation(printer);
  if (jd)
  {
    if (isCornering)
      printer.set_key_value("machine_max_junction_deviation",
                            new ConfigOptionFloats{params.end});
    else
      printer.set_key_value(
          "machine_max_junction_deviation",
          new ConfigOptionFloats{std::max(firstOrNaN(printer, "machine_max_junction_deviation"), 0.25)});
    setAllElements<ConfigOptionFloatsNullable>(config, "default_junction_deviation", 0.0);
  }
  else
  {
    if (isCornering)
    {
      printer.set_key_value("machine_max_jerk_x", new ConfigOptionFloats{params.end});
      printer.set_key_value("machine_max_jerk_y", new ConfigOptionFloats{params.end});
    }
    else
    {
      // Klipper floors at 5.0, every other dialect at 10.0 (Plater.cpp:17938).
      const auto *flavor = printer.option<ConfigOptionEnum<GCodeFlavor>>("gcode_flavor");
      const double jerkValue =
          flavor && flavor->value == GCodeFlavor::gcfKlipper ? 5.0 : 10.0;
      printer.set_key_value(
          "machine_max_jerk_x",
          new ConfigOptionFloats{std::max(firstOrNaN(printer, "machine_max_jerk_x"), jerkValue)});
      printer.set_key_value(
          "machine_max_jerk_y",
          new ConfigOptionFloats{std::max(firstOrNaN(printer, "machine_max_jerk_y"), jerkValue)});
    }
    setAllElements<ConfigOptionFloatsNullable>(config, "default_jerk", 0.0);
  }

  zeroPressureAdvanceWhereDisabled(config);

  printer.set_key_value("resonance_avoidance", new ConfigOptionBool{false});
  if (isCornering)
  {
    printer.set_key_value("input_shaping_emit", new ConfigOptionBool{true});
    printer.set_key_value("input_shaping_type",
                          new ConfigOptionEnum<InputShaperType>(InputShaperType::Disable));
  }
  else
  {
    printer.set_key_value("input_shaping_emit", new ConfigOptionBool{false});
  }

  config.set_key_value("slow_down_layer_time", new ConfigOptionFloats{0.0});
  config.set_key_value("slow_down_min_speed", new ConfigOptionFloats{0.0});
  config.set_key_value("slow_down_for_layer_cooling", new ConfigOptionBools{false});

  if (isCornering)
  {
    // Plater.cpp:18076-18077: raise the volumetric ceiling to at least
    // 200 mm3/s so the cornering sweep is not flow-limited.
    auto *maxVol = config.option<ConfigOptionFloats>("filament_max_volumetric_speed");
    if (maxVol && !maxVol->values.empty())
      config.set_key_value(
          "filament_max_volumetric_speed",
          new ConfigOptionFloats{std::max(maxVol->values.front(), 200.0)});
  }

  setAllElements<ConfigOptionBools>(config, "enable_overhang_speed", false);
  if (!isCornering)
  {
    // A 100% factor sends Klipper MINIMUM_CRUISE_RATIO=0 with every
    // acceleration change for the whole test (Plater.cpp:18013-18015).
    // Cornering does not set these (verified against 18063-18114).
    config.set_key_value("accel_to_decel_enable", new ConfigOptionBool{true});
    config.set_key_value("accel_to_decel_factor", new ConfigOptionPercent{100});
  }
  if (zeroLayerHeightTo02)
    config.set_key_value("layer_height", new ConfigOptionFloat{0.2});
  config.set_key_value("timelapse_type", new ConfigOptionEnum<TimelapseType>(TimelapseType::tlTraditional));
  config.set_key_value("wall_loops", new ConfigOptionInt{1});
  config.set_key_value("top_shell_layers", new ConfigOptionInt{0});
  config.set_key_value("bottom_shell_layers", new ConfigOptionInt{1});
  config.set_key_value("sparse_infill_density", new ConfigOptionPercent{0});
  config.set_key_value("detect_thin_wall", new ConfigOptionBool{false});
  config.set_key_value("spiral_mode", new ConfigOptionBool{true});
  config.set_key_value("spiral_mode_smooth", new ConfigOptionBool{false});
  config.set_key_value("bottom_surface_pattern", new ConfigOptionEnum<InfillPattern>(InfillPattern::ipRectilinear));

  const double maxSpeedX = firstOrNaN(printer, "machine_max_speed_x");
  const double maxSpeedY = firstOrNaN(printer, "machine_max_speed_y");
  const double maxAccel = firstOrNaN(printer, "machine_max_acceleration_extruding");
  // Derived machine reads skip their write when the source vector is empty
  // (upstream dereferences unguarded; the slice worker must not crash).
  if (std::isfinite(maxSpeedX) && std::isfinite(maxSpeedY))
    setAllElements<ConfigOptionFloatsNullable>(config, "outer_wall_speed",
                                               std::min(maxSpeedX, maxSpeedY));
  if (std::isfinite(maxAccel))
  {
    setAllElements<ConfigOptionFloatsNullable>(config, "default_acceleration", maxAccel);
    setAllElements<ConfigOptionFloatsNullable>(config, "outer_wall_acceleration", maxAccel);
  }
  config.set_key_value("precise_z_height", new ConfigOptionBool{false});

  if (!model.objects.empty() && model.objects.front())
  {
    ModelObject *object = model.objects.front();
    object->config.set_key_value("brim_type", new ConfigOptionEnum<BrimType>(BrimType::btOuterOnly));
    object->config.set_key_value("brim_width", new ConfigOptionFloat{3.0});
    object->config.set_key_value("brim_object_gap", new ConfigOptionFloat{0.0});
  }
}
// CalibUtils::generate_max_speed_parameter_value, percentage mode.
std::vector<double> flowSpeeds(const DynamicPrintConfig &config, const char *key,
                               double volumePerMm, bool coarse)
{
  const auto *tools = config.option<ConfigOptionEnumsGeneric>("extruder_type");
  const auto *volumes = config.option<ConfigOptionEnumsGeneric>("nozzle_volume_type");
  const auto *limits = config.option<ConfigOptionFloats>("filament_max_volumetric_speed");
  const auto *speeds = config.option<ConfigOptionFloatsNullable>(key);
  if (!tools || !volumes || !limits || !speeds || tools->values.empty() ||
      volumes->values.empty() || limits->values.empty() || speeds->values.empty())
    throw std::invalid_argument("Incomplete flow calibration speed settings");

  std::vector<double> result;
  for (size_t i = 0; i < tools->values.size(); ++i) {
    const auto index = [&](const char *option) {
      return get_index_for_extruder_parameter(config, option, int(i),
          ExtruderType(tools->get_at(i)), NozzleVolumeType(volumes->get_at(i)));
    };
    const double limit = limits->get_at(index("filament_max_volumetric_speed"));
    const double maxSpeed = limit / (volumePerMm * (coarse ? 1.2 : 1.0));
    const double speed = std::floor(std::min(speeds->get_at(index(key)), maxSpeed));
    result.insert(result.end(), volumes->values.size(), speed);
  }
  return result;
}

// Plater::adjust_settings_for_flowrate_calib. Validate the complete set before
// changing any geometry. The suffix is a signed percentage, independent of locale.
void applyFlowRate(DynamicPrintConfig &config, Model &model)
{
  std::vector<int> modifiers;
  BoundingBoxf3 bounds;
  for (const auto *object : model.objects) {
    if (!object || object->instances.empty() || object->volumes.empty() ||
        object->name.compare(0, 9, "flowrate_") != 0)
      throw std::invalid_argument("Missing flow calibration coupon");
    const auto &name = object->name;
    const char *first = name.data() + 9;
    const char *last = name.data() + name.size();
    const bool negative = first != last && *first == 'm';
    int value = 0;
    const auto parsed = std::from_chars(first + int(negative), last, value);
    if (parsed.ec != std::errc{} || parsed.ptr != last || value < 0)
      throw std::invalid_argument("Invalid flow calibration modifier");
    modifiers.push_back(negative ? -value : value);
    bounds.merge(object->bounding_box_exact());
  }
  const bool coarse = modifiers.size() == 9;
  const std::set<int> expected = coarse ? std::set<int>{-20,-15,-10,-5,0,5,10,15,20}
                                        : std::set<int>{-9,-8,-7,-6,-5,-4,-3,-2,-1,0};
  if (modifiers.size() != expected.size() ||
      std::set<int>(modifiers.begin(), modifiers.end()) != expected)
    throw std::invalid_argument("Unexpected flow calibration coupon set");

  const double nozzle = firstOrNaN(config, "nozzle_diameter");
  if (!std::isfinite(nozzle) || nozzle <= 0)
    throw std::invalid_argument("Missing flow calibration nozzle diameter");
  const double height = nozzle / 2;
  const double firstHeight = std::max(config.opt_float("initial_layer_print_height"), height);
  const double xy = nozzle / 0.6 > 1.2 ? nozzle / 0.6 : 1.0;
  const Vec3d scale(xy, xy, (firstHeight + 9 * height) / 2);
  const Vec3d center = bounds.center();
  const float infill_line_width = float(nozzle * 1.2);
  const double volume = Flow(infill_line_width, float(height), float(nozzle)).mm3_per_mm();
  const auto internal_solid_speeds = flowSpeeds(config, "internal_solid_infill_speed", volume, coarse);
  const auto top_surface_speeds = flowSpeeds(config, "top_surface_speed", volume, coarse);
  for (size_t i = 0; i < model.objects.size(); ++i) {
    auto *object = model.objects[i];
    for (auto *instance : object->instances) {
      instance->set_scaling_factor(instance->get_scaling_factor().cwiseProduct(scale));
      instance->set_offset(center + (instance->get_offset() - center).cwiseProduct(scale));
    }
    object->invalidate_bounding_box();
    object->ensure_on_bed();
    object->config.set_key_value("wall_loops", new ConfigOptionInt(1));
    object->config.set_key_value("only_one_wall_top", new ConfigOptionBool(true));
    object->config.set_key_value("thick_internal_bridges", new ConfigOptionBool(false));
    object->config.set_key_value("enable_extra_bridge_layer", new ConfigOptionEnum<EnableExtraBridgeLayer>(eblDisabled));
    object->config.set_key_value("internal_bridge_density", new ConfigOptionPercent(100));
    object->config.set_key_value("sparse_infill_density", new ConfigOptionPercent(35));
    object->config.set_key_value("min_width_top_surface", new ConfigOptionFloatOrPercent(100,true));
    object->config.set_key_value("bottom_shell_layers", new ConfigOptionInt(2));
    object->config.set_key_value("top_shell_layers", new ConfigOptionInt(5));
    object->config.set_key_value("top_shell_thickness", new ConfigOptionFloat(0));
    object->config.set_key_value("bottom_shell_thickness", new ConfigOptionFloat(0));
    object->config.set_key_value("detect_thin_wall", new ConfigOptionBool(true));
    object->config.set_key_value("filter_out_gap_fill", new ConfigOptionFloat(0));
    object->config.set_key_value("sparse_infill_pattern", new ConfigOptionEnum<InfillPattern>(ipRectilinear));
    object->config.set_key_value("top_surface_line_width", new ConfigOptionFloatOrPercent(infill_line_width, false));
    object->config.set_key_value("internal_solid_infill_line_width", new ConfigOptionFloatOrPercent(infill_line_width, false));
    object->config.set_key_value("top_surface_pattern", new ConfigOptionEnum<InfillPattern>(ipArchimedeanChords));
    const auto *top_solid_flow = dynamic_cast<const ConfigOptionFloatsNullable *>(object->config.option("top_solid_infill_flow_ratio"));
    object->config.set_key_value("top_solid_infill_flow_ratio",
                               new ConfigOptionFloatsNullable(top_solid_flow ? top_solid_flow->size() : 1, 1.0f));
    object->config.set_key_value("infill_direction", new ConfigOptionFloat(45));
    object->config.set_key_value("solid_infill_direction", new ConfigOptionFloat(135));
    object->config.set_key_value("center_of_surface_pattern", new ConfigOptionEnum<CenterOfSurfacePattern>(CenterOfSurfacePattern::Each_Surface));
    object->config.set_key_value("separated_infills", new ConfigOptionBool(false));
    object->config.set_key_value("align_infill_direction_to_model", new ConfigOptionBool(true));
    object->config.set_key_value("ironing_type", new ConfigOptionEnum<IroningType>(IroningType::NoIroning));
    object->config.set_key_value("internal_solid_infill_speed", new ConfigOptionFloatsNullable(internal_solid_speeds));
    object->config.set_key_value("top_surface_speed", new ConfigOptionFloatsNullable(top_surface_speeds));
    object->config.set_key_value("seam_slope_type", new ConfigOptionEnum<SeamScarfType>(SeamScarfType::None));
    object->config.set_key_value("gap_fill_target", new ConfigOptionEnum<GapFillTarget>(GapFillTarget::gftNowhere));
    object->config.set_key_value("calib_flowrate_topinfill_special_order", new ConfigOptionBool(true));
    object->config.set_key_value("top_surface_fill_order", new ConfigOptionEnum<SurfaceFillOrder>(SurfaceFillOrder::Default));

    object->config.set_key_value("print_flow_ratio", new ConfigOptionFloat(1.0 + modifiers[i] / 100.0));
  }
  config.set_key_value("max_volumetric_extrusion_rate_slope", new ConfigOptionFloat(0));
  config.set_key_value("layer_height", new ConfigOptionFloat(height));
  config.set_key_value("initial_layer_print_height", new ConfigOptionFloat(firstHeight));
  config.set_key_value("alternate_extra_wall", new ConfigOptionBool(false));
  config.set_key_value("reduce_crossing_wall", new ConfigOptionBool(true));
  config.set_key_value("enable_wrapping_detection", new ConfigOptionBool(false));
  config.set_key_value("resonance_avoidance", new ConfigOptionBool(false));
}

// Plater::calib_retraction and Plater::cut_horizontal. All changes are
// private to the model and config handed to this worker's Print::apply.
void cutTower(Model &model, double height, ModelObjectCutAttribute keep, size_t index = 0)
{
  auto *object = model.objects[index];
  if (height >= object->bounding_box_exact().size().z())
    return;
  const Vec3d offset = object->instances.front()->get_offset();
  Cut cut(object, 0, Geometry::translation_transform(height * Vec3d::UnitZ() - offset), keep);
  const auto &parts = cut.perform_with_plane();
  if (parts.empty())
    throw std::runtime_error("Calibration tower cut produced no geometry");
  model.delete_object(index);
  for (const auto *part : parts)
    model.add_object(*part)->ensure_on_bed();
}

// Plater::calib_pa applies these settings before dispatching any PA method.
void applyPaCommon(DynamicPrintConfig &config, const Calib_Params &params)
{
  if (!validPaRange(params.start, params.end, params.step))
    throw std::invalid_argument("Invalid pressure advance range");
  if (params.mode != CalibMode::Calib_PA_Tower) {
    if (config.opt_bool("belt_printer"))
      throw std::invalid_argument("PA Line and Pattern are unavailable on belt printers");
    if (std::ceil((params.end - params.start) / params.step) >= std::numeric_limits<int>::max())
      throw std::invalid_argument("Too many pressure advance samples");
  }
  config.set_key_value("overhang_reverse", new ConfigOptionBool(false));
  config.set_key_value("precise_z_height", new ConfigOptionBool(false));
  config.set_key_value("wipe_inward", new ConfigOptionBool(false));
  config.set_key_value("resonance_avoidance", new ConfigOptionBool(false));
}

// Plater::_calib_pa_pattern. The dialog supplies positive integer speeds
// (mm/s) and accelerations (mm/s²). Only compare explicitly supplied lists.
void configurePaPattern(DynamicPrintConfig &config, const Calib_Params &params)
{
  const auto positiveInteger = [](double value) {
    return value > 0 && value <= std::numeric_limits<int>::max() && std::floor(value) == value;
  };
  // CalibPressureAdvance::speed_adjust converts to mm/min using int arithmetic.
  for (double speed : params.speeds)
    if (!positiveInteger(speed) || speed > std::numeric_limits<int>::max() / 60)
      throw std::invalid_argument("Invalid PA pattern speed");
  for (double accel : params.accelerations)
    if (!positiveInteger(accel))
      throw std::invalid_argument("Invalid PA pattern acceleration");
  if (!params.speeds.empty() && !params.accelerations.empty() &&
      *std::min_element(params.accelerations.begin(), params.accelerations.end()) <=
          *std::max_element(params.speeds.begin(), params.speeds.end()))
    throw std::invalid_argument("PA pattern accelerations must exceed all speeds");
  const double nozzle = firstOrNaN(config, "nozzle_diameter");
  const double layer = config.opt_float("layer_height");
  const double firstLayer = config.opt_float("initial_layer_print_height");
  if (!std::isfinite(nozzle) || nozzle <= 0 || !std::isfinite(layer) || layer <= 0 ||
      !std::isfinite(firstLayer) || firstLayer <= 0)
    throw std::invalid_argument("Invalid PA pattern nozzle or layer height");
  for (const char *key : {"filament_retract_when_changing_layer", "filament_wipe"})
    setAllElements<ConfigOptionBoolsNullable>(config, key, false);
  for (const char *key : {"wipe", "retract_when_changing_layer"})
    setAllElements<ConfigOptionBools>(config, key, false);

  const auto wallValue = [&](const char *outer, const char *inner, const char *fallback) {
    double value = config.get_abs_value_at(outer, params.extruder_id);
    if (value == 0)
      value = config.get_abs_value_at(inner, params.extruder_id);
    return value == 0 ? config.get_abs_value_at(fallback, params.extruder_id) : value;
  };
  const double accel = params.accelerations.empty()
      ? wallValue("outer_wall_acceleration", "inner_wall_acceleration", "default_acceleration")
      : *std::max_element(params.accelerations.begin(), params.accelerations.end());
  if (!std::isfinite(accel) || accel < 0 || accel > std::numeric_limits<int>::max())
    throw std::invalid_argument("Invalid PA pattern acceleration");
  setAllElements<ConfigOptionFloatsNullable>(config, "outer_wall_acceleration", accel);
  config.set_key_value("print_sequence", new ConfigOptionEnum<PrintSequence>(PrintSequence::ByLayer));
  if (hasJunctionDeviation(config)) {
    setAllElements<ConfigOptionFloatsNullable>(config, "default_junction_deviation", 0.0);
  } else if (config.get_abs_value_at("default_jerk", params.extruder_id) > 0) {
    const double jerk = wallValue("outer_wall_jerk", "inner_wall_jerk", "default_jerk");
    for (const char *key : {"default_jerk", "outer_wall_jerk", "inner_wall_jerk",
                            "top_surface_jerk", "infill_jerk", "travel_jerk"})
      setAllElements<ConfigOptionFloatsNullable>(config, key, jerk);
  }

  const SuggestedConfigCalibPAPattern suggested;
  for (const auto &[key, values] : suggested.floats_pairs)
    setAllElements<ConfigOptionFloatsNullable>(config, key.c_str(), values.front());
  for (const auto &[key, ratio] : suggested.nozzle_ratio_pairs)
    config.set_key_value(key, new ConfigOptionFloatOrPercent(nozzle * ratio / 100, false));
  for (const auto &[key, value] : suggested.int_pairs)
    config.set_key_value(key, new ConfigOptionInt(value));
  config.set_key_value(suggested.brim_pair.first, new ConfigOptionEnum<BrimType>(suggested.brim_pair.second));
  config.set_key_value("enable_wrapping_detection", new ConfigOptionBool(false));

  const double speed = params.speeds.empty()
      ? CalibPressureAdvance::find_optimal_PA_speed(config, config.get_abs_value("line_width", nozzle), layer, 0, 0)
      : params.speeds.front();
  if (!std::isfinite(speed) || speed <= 0 || speed > std::numeric_limits<int>::max() / 60)
    throw std::invalid_argument("Invalid PA pattern speed");
  if (params.speeds.size() <= 1)
    setAllElements<ConfigOptionFloatsNullable>(config, "outer_wall_speed", speed);
}

// Shared PA pattern layout core (planPaPattern + applyPaPattern):
// config setup, single-pattern footprint construction and the full
// speed x acceleration assignment over the resolved bed and exclusions
// (upstream Plater.cpp:17034-17047). Items carry bed_idx = logical plate
// ordinal; UNARRANGED (-1) = the pattern fits no bed. The scratch handle
// only feeds the footprint math - its origin never reaches the geometry.
struct PaPatternArrangement
{
  arrangement::ArrangePolygons items;
  arrangement::ArrangePolygons exclusions; // z-filtered virtual obstacles
  // Per-item (speed, accel) combination, parallel to `items`. The plan path
  // takes both straight from the stable assignment; the self-arrange path
  // derives them from the combo index like Plater does.
  std::vector<double> itemSpeed;
  std::vector<double> itemAccel;
};

// Plater::_calib_pa_pattern config setup: shared by the planner and the
// slice job so both see identical suggested values.
void preparePaPatternConfig(DynamicPrintConfig &config, Calib_Params &params)
{
  configurePaPattern(config, params);
  params.print_numbers = true;
}

// Footprint sanity before any arrangement or allocation. The +4 mm matches
// Plater's arrangement allowance. A split can use every plate the project
// can hold; beyond that there is no legal layout (the historical single-bed
// bound, widened to the plate limit).
struct PaPatternSize
{
  double width, depth, height;
};

PaPatternSize checkedPaPatternSize(const DynamicPrintConfig &config,
                                   const CalibPressureAdvancePattern &pattern,
                                   const Calib_Params &params)
{
  const double width = pattern.print_size_x() + 4;
  const double height = pattern.max_layer_z();
  const Vec2d bedSize = get_extents(config.option<ConfigOptionPoints>("printable_area")->values).size();
  if (!std::isfinite(width) || width <= 0 || width > bedSize.x() ||
      height > config.opt_float("printable_height"))
    throw std::invalid_argument("PA pattern exceeds printable area or height");
  // print_size_y enumerates every other label in max_numbering_length.
  // Reject an over-wide sweep before paying that cost on the GUI thread.
  const double depth = pattern.print_size_y() + 4;
  if (!std::isfinite(depth) || depth <= 0 || depth > bedSize.y())
    throw std::invalid_argument("PA pattern exceeds printable depth");
  const size_t speedCount = std::max<size_t>(1, params.speeds.size());
  const size_t accelCount = std::max<size_t>(1, params.accelerations.size());
  // Bound the Cartesian product before allocating any arrangement or G-code.
  if (speedCount > std::numeric_limits<size_t>::max() / accelCount)
    throw std::invalid_argument("Too many PA patterns");
  const double fitPerBed = (bedSize.x() / width) * (bedSize.y() / depth);
  if (double(speedCount * accelCount) > fitPerBed * double(kMaxPlateCount))
    throw std::invalid_argument("PA patterns exceed the plate limit");
  return {width, depth, height};
}

// Bed exclusion regions relevant to a pattern of the given height.
arrangement::ArrangePolygons paPatternExclusions(const DynamicPrintConfig &config,
                                                 int extruderId, double height)
{
  arrangement::ArrangePolygons exclusions;
  for (const auto &region : get_bed_excluded_regions(config, extruderId)) {
    if (region.has_z_range && (region.z_min > height || region.z_max < 0))
      continue;
    arrangement::ArrangePolygon obstacle;
    obstacle.poly.contour = region.polygon;
    obstacle.bed_idx = 0;
    obstacle.is_virt_object = true;
    exclusions.emplace_back(std::move(obstacle));
  }
  return exclusions;
}

// Core self-arrangement over the resolved bed and exclusions. The
// footprint is validated first. Combos map to items by index like
// Plater.cpp:17060-17061 (speed = i % speeds.size, accel = i / speeds.size).
PaPatternArrangement arrangePaPatternItems(DynamicPrintConfig &config, Calib_Params &params,
                                           const PaPatternSize &size)
{
  const auto &[width, depth, height] = size;
  const size_t speedCount = std::max<size_t>(1, params.speeds.size());
  const size_t accelCount = std::max<size_t>(1, params.accelerations.size());
  const size_t count = speedCount * accelCount;
  arrangement::ArrangeParams options;
  const Point half = Point::new_scale(width / 2, depth / 2);
  arrangement::ArrangePolygon footprint;
  footprint.poly.contour = BoundingBox(Point(-half.x(), -half.y()), half).polygon();
  footprint.bed_idx = 0;
  footprint.height = height;
  arrangement::ArrangePolygons items(count, footprint);
  PaPatternArrangement layout;
  layout.exclusions = paPatternExclusions(config, params.extruder_id, height);
  options.do_final_align = layout.exclusions.empty();
  // The arranger attaches fixed items to one bin. A physical keep-out has
  // the same position on each logical bed, so preload a copy per possible bin.
  arrangement::ArrangePolygons fixed;
  const int maxBeds = int(std::min(count, size_t(kMaxPlateCount)));
  fixed.reserve(layout.exclusions.size() * size_t(maxBeds));
  for (int bed = 0; bed < maxBeds; ++bed) {
    for (auto obstacle : layout.exclusions) {
      obstacle.bed_idx = bed;
      fixed.push_back(std::move(obstacle));
    }
  }
  arrangement::update_unselected_items_inflation(fixed, &config, options);
  arrangement::arrange(items, fixed, arrangement::get_shrink_bedpts(&config, options), options);
  const double fallbackSpeed = config.get_abs_value_at("outer_wall_speed", params.extruder_id);
  const double fallbackAccel = config.get_abs_value_at("outer_wall_acceleration", params.extruder_id);
  layout.items.reserve(count);
  layout.itemSpeed.reserve(count);
  layout.itemAccel.reserve(count);
  for (size_t i = 0; i < count; ++i) {
    layout.items.push_back(items[i]);
    layout.itemSpeed.push_back(params.speeds.empty() ? fallbackSpeed
                                                     : params.speeds[i % speedCount]);
    layout.itemAccel.push_back(params.accelerations.empty() ? fallbackAccel
                                                            : params.accelerations[i / speedCount]);
  }
  return layout;
}

// Planner entry: scratch handle + pattern, then the shared arrangement.
PaPatternArrangement arrangePaPatternSet(DynamicPrintConfig &config, Calib_Params &params,
                                         bool isBblPrinter)
{
  // Planning reaches get_num_patterns() before the worker runs. Apply the
  // same range and int conversion checks here as in the actual slice.
  applyPaCommon(config, params);
  preparePaPatternConfig(config, params);
  Model scratch;
  auto *scratchHandle = scratch.add_object("pa_pattern", "", make_cube(1, 1, 1));
  scratchHandle->center_around_origin();
  scratchHandle->add_instance();
  CalibPressureAdvancePattern pattern(params, config, isBblPrinter, *scratchHandle, Vec3d(0, 0, 0));
  return arrangePaPatternItems(config, params, checkedPaPatternSize(config, pattern, params));
}

// Stable assignment path: items come from the dispatch-time plan, never from
// a per-job re-arrangement, so every plate of a run slices exactly the
// subset the planner committed to. Only deterministic, config-derived facts
// (exclusion geometry) are recomputed here; the caller has already validated
// the footprint against its own config.
PaPatternArrangement layoutFromPlan(const DynamicPrintConfig &config, const PaPatternPlan &plan,
                                    int extruderId, double width, double depth, double height)
{
  PaPatternArrangement layout;
  layout.exclusions = paPatternExclusions(config, extruderId, height);
  const Point half = Point::new_scale(width / 2, depth / 2);
  layout.items.reserve(plan.items.size());
  layout.itemSpeed.reserve(plan.items.size());
  layout.itemAccel.reserve(plan.items.size());
  for (const auto &placement : plan.items) {
    arrangement::ArrangePolygon item;
    item.poly.contour = BoundingBox(Point(-half.x(), -half.y()), half).polygon();
    item.translation = Point(scaled(placement.center.x()), scaled(placement.center.y()));
    item.bed_idx = placement.plateOrdinal;
    layout.items.push_back(std::move(item));
    layout.itemSpeed.push_back(placement.speed);
    layout.itemAccel.push_back(placement.accel);
  }
  return layout;
}

void applyPaPattern(DynamicPrintConfig &config, Model &model, Calib_Params &params,
                    const Vec2d &plateOrigin, bool isBblPrinter, int plateOrdinal,
                    const PaPatternPlan *patternPlan)
{
  const Points bed = get_bed_shape(config);
  if (bed.size() < 3 || !plateOrigin.allFinite())
    throw std::invalid_argument("Invalid PA pattern bed");
  const Vec3d origin(plateOrigin.x(), plateOrigin.y(), 0);
  preparePaPatternConfig(config, params);
  model.clear_objects();
  auto *handle = model.add_object("pa_pattern", "", make_cube(1, 1, 1));
  handle->center_around_origin();
  handle->add_instance();
  // The generator re-reads per-object overrides inside every
  // generate_custom_gcodes call; it is constructed on the job origin so the
  // handle offsets match Plater's (calib.cpp handle_pos_offset rides on the
  // starting point).
  CalibPressureAdvancePattern pattern(params, config, isBblPrinter, *handle, origin);
  const auto size = checkedPaPatternSize(config, pattern, params);
  const auto &[width, depth, height] = size;
  const bool hasPlan = patternPlan && patternPlan->plates > 0;
  const PaPatternArrangement layout = hasPlan
      ? layoutFromPlan(config, *patternPlan, params.extruder_id, width, depth, height)
      : arrangePaPatternItems(config, params, size);
  const Polygon bedPolygon(bed);
  Polygons placed;
  placed.reserve(layout.items.size());
  // Multi-plate split (upstream Plater.cpp:17059-17077): the assignment
  // gives each pattern a logical bed and the run slices one plate per bed.
  // This job generates only the patterns of its own ordinal, at exactly the
  // planned positions when a plan is present. The per-item geometry checks
  // stay fail-closed: config drift between planning and slicing surfaces
  // here instead of producing a wrong plate.
  std::vector<size_t> plateItems;
  plateItems.reserve(layout.items.size());
  for (size_t i = 0; i < layout.items.size(); ++i) {
    const auto &item = layout.items[i];
    if (item.bed_idx < 0)
      throw std::invalid_argument("PA patterns exceed one print bed");
    if (item.bed_idx != plateOrdinal)
      continue;
    // Custom G-code is axis-aligned.
    if (item.rotation != 0)
      throw std::invalid_argument("PA patterns do not fit one print bed");
    Polygon area = item.transformed_poly().contour;
    if (!diff(area, bedPolygon).empty())
      throw std::invalid_argument("PA pattern exceeds the print bed");
    for (const auto &obstacle : layout.exclusions)
      if (!intersection(area, obstacle.poly.contour).empty())
        throw std::invalid_argument("PA pattern overlaps a bed exclusion");
    for (const auto &previous : placed)
      if (!intersection(area, previous).empty())
        throw std::invalid_argument("Overlapping PA patterns");
    placed.push_back(std::move(area));
    plateItems.push_back(i);
  }
  if (plateItems.empty())
    throw std::invalid_argument("PA patterns do not fit the requested plate");

  handle->scale(pattern.handle_xy_size(), pattern.handle_xy_size(), height);
  // Size and place every handle using the largest acceleration label before
  // generate_custom_gcodes refreshes the generator with per-object settings.
  const Vec3d offset = pattern.handle_pos_offset();
  CustomGCode::Info merged;
  for (size_t plateItem = 0; plateItem < plateItems.size(); ++plateItem) {
    const size_t i = plateItems[plateItem];
    const double speed = layout.itemSpeed[i];
    const double accel = layout.itemAccel[i];
    auto *object = plateItem == 0 ? handle : model.add_object(*handle);
    object->name = "pa_pattern_" + std::to_string(static_cast<int>(speed)) + "_" +
                   std::to_string(static_cast<int>(accel));
    const size_t speedCount = std::max<size_t>(1, params.speeds.size());
    const size_t accelCount = std::max<size_t>(1, params.accelerations.size());
    if (speedCount > 1)
      object->config.set_key_value("outer_wall_speed", new ConfigOptionFloatsNullable(1, speed));
    if (accelCount > 1)
      object->config.set_key_value("outer_wall_acceleration", new ConfigOptionFloatsNullable(1, accel));
    const auto &xy = layout.items[i].translation;
    const Vec3d center(unscale<double>(xy.x()), unscale<double>(xy.y()), 0);
    object->instances.front()->set_offset(origin + center + offset);
    object->ensure_on_bed();

    // Merge as each object is generated, keeping one Custom entry per Z.
    auto codes = pattern.generate_custom_gcodes(config, isBblPrinter, *object, origin);
    if (plateItem == 0) {
      merged = std::move(codes);
      continue;
    }
    if (codes.mode != merged.mode || codes.gcodes.size() != merged.gcodes.size())
      throw std::runtime_error("Inconsistent PA pattern layers");
    for (size_t layer = 0; layer < merged.gcodes.size(); ++layer) {
      auto &target = merged.gcodes[layer];
      const auto &source = codes.gcodes[layer];
      if (source.type != target.type || source.print_z != target.print_z)
        throw std::runtime_error("Mismatched PA pattern layer height");
      target.extra += source.extra;
    }
  }
  model.plates_custom_gcodes[model.curr_plate_index] = std::move(merged);
}

// Plater::_calib_pa_tower, ordinary upright printers.
void applyPaTower(DynamicPrintConfig &config, Model &model, const Calib_Params &params,
                  const Vec2d &plateOrigin)
{
  if (model.objects.size() != 1 || !model.objects.front() ||
      model.objects.front()->instances.size() != 1 || model.objects.front()->volumes.empty())
    throw std::invalid_argument("PA calibration requires one tower");
  const double nozzle = firstOrNaN(config, "nozzle_diameter");
  const double layer = config.opt_float("layer_height");
  if (!std::isfinite(nozzle) || nozzle <= 0 || !std::isfinite(layer) || layer <= 0)
    throw std::invalid_argument("Invalid PA tower nozzle or layer height");
  double width = config.get_abs_value("line_width", nozzle);
  if (width <= 0)
    width = Flow::auto_extrusion_width(frPerimeter, nozzle);
  const double area = Flow(width, layer, nozzle).mm3_per_mm();
  const auto *tools = config.option<ConfigOptionEnumsGeneric>("extruder_type");
  const auto *volumes = config.option<ConfigOptionEnumsGeneric>("nozzle_volume_type");
  const auto *limits = config.option<ConfigOptionFloats>("filament_max_volumetric_speed");
  if (!tools || !volumes || !limits || tools->values.empty() || volumes->values.empty() ||
      limits->values.empty() || !std::isfinite(area) || area <= 0)
    throw std::invalid_argument("Incomplete PA tower speed settings");
  // CalibUtils::update_speed_parameter resolves each tool's own speed column.
  for (size_t i = 0; i < tools->values.size(); ++i) {
    const auto index = [&](const char *key) {
      return get_index_for_extruder_parameter(config, key, int(i),
          ExtruderType(tools->get_at(i)), NozzleVolumeType(volumes->get_at(i)));
    };
    const double speed = limits->get_at(index("filament_max_volumetric_speed")) / area;
    for (const char *key : {"outer_wall_speed", "inner_wall_speed"}) {
      auto *values = config.option<ConfigOptionFloatsNullable>(key);
      const int column = index(key);
      if (!values || column < 0 || size_t(column) >= values->values.size())
        throw std::invalid_argument("Missing PA tower wall speed");
      values->values[column] = speed;
    }
  }
  auto &obj_cfg = model.objects.front()->config;
  config.set_key_value("enable_wrapping_detection", new ConfigOptionBool(false));
  config.set_key_value("slow_down_layer_time", new ConfigOptionFloats{ 1.0f });
  obj_cfg.set_key_value("alternate_extra_wall", new ConfigOptionBool(false));
  obj_cfg.set_key_value("seam_position", new ConfigOptionEnum<SeamPosition>(spRear));
  obj_cfg.set_key_value("wall_loops", new ConfigOptionInt(2));
  obj_cfg.set_key_value("top_shell_layers", new ConfigOptionInt(0));
  obj_cfg.set_key_value("bottom_shell_layers", new ConfigOptionInt(0));
  obj_cfg.set_key_value("sparse_infill_density", new ConfigOptionPercent(0));
  obj_cfg.set_key_value("brim_type", new ConfigOptionEnum<BrimType>(btEar));
  obj_cfg.set_key_value("brim_object_gap", new ConfigOptionFloat(.0f));
  obj_cfg.set_key_value("brim_ears_max_angle", new ConfigOptionFloat(135.f));
  obj_cfg.set_key_value("brim_width", new ConfigOptionFloat(6.f));
  obj_cfg.set_key_value("seam_slope_type", new ConfigOptionEnum<SeamScarfType>(SeamScarfType::None));
  config.set_key_value("max_volumetric_extrusion_rate_slope", new ConfigOptionFloat(0));
  const double height = std::ceil((params.end - params.start) / params.step) + 1;
  cutTower(model, height, ModelObjectCutAttribute::KeepLower);
  const auto *bed = config.option<ConfigOptionPoints>("printable_area");
  if (bed && bed->values.size() >= 3)
    model.center_instances_around_point(get_extents(bed->values).center() + plateOrigin);
}

// Plater::calib_max_vol_speed. Keep the geometric cut in volumetric units.
void applyVolumetric(DynamicPrintConfig &config, Model &model, Calib_Params &params,
                     const Vec2d &plateOrigin)
{
  if (!validVolumetricRange(params.start, params.end, params.step))
    throw std::invalid_argument("Invalid volumetric speed range");
  if (model.objects.size() != 1 || !model.objects.front() ||
      model.objects.front()->instances.size() != 1 || model.objects.front()->volumes.empty())
    throw std::invalid_argument("Volumetric calibration requires one tower");
  const auto *bed = config.option<ConfigOptionPoints>("printable_area");
  const double nozzle = firstOrNaN(config, "nozzle_diameter");
  const double ratio = firstOrNaN(config, "filament_flow_ratio");
  if (!bed || bed->values.size() < 3 || !std::isfinite(nozzle) || nozzle <= 0 ||
      !std::isfinite(ratio) || ratio <= 0)
    throw std::invalid_argument("Invalid bed, nozzle or filament flow ratio");
  const double line_width = nozzle * 1.75;
  const double layer_height = nozzle * 0.8;
  const double area = Flow(line_width, layer_height, nozzle).mm3_per_mm() * ratio;
  if (!std::isfinite(area) || area <= 0)
    throw std::invalid_argument("Invalid volumetric calibration extrusion area");
  auto *object = model.objects.front();
  const double width = object->bounding_box_exact().size().x();
  const auto bounds = get_extents(bed->values);
  const double available = bounds.size().x() - 10;
  if (!(available > 0 && width > 0))
    throw std::invalid_argument("Insufficient bed width for volumetric calibration");
  if (width > available)
    object->scale(available / width, 1, 1);
  if (auto *limits = config.option<ConfigOptionFloats>("max_layer_height"))
    for (double &limit : limits->values)
      limit = std::max(limit, layer_height);
  setAllElements<ConfigOptionFloats>(config, "filament_max_volumetric_speed",
      std::max(200.0, firstOrNaN(config, "filament_max_volumetric_speed")));
  auto &obj_cfg = object->config;
  config.set_key_value("slow_down_layer_time", new ConfigOptionFloats{0.0});
  config.set_key_value("resonance_avoidance", new ConfigOptionBool{false});
  obj_cfg.set_key_value("enable_overhang_speed", new ConfigOptionBoolsNullable(1, false));
  obj_cfg.set_key_value("wall_loops", new ConfigOptionInt(1));
  obj_cfg.set_key_value("alternate_extra_wall", new ConfigOptionBool(false));
  obj_cfg.set_key_value("top_shell_layers", new ConfigOptionInt(0));
  obj_cfg.set_key_value("bottom_shell_layers", new ConfigOptionInt(0));
  obj_cfg.set_key_value("sparse_infill_density", new ConfigOptionPercent(0));
  obj_cfg.set_key_value("outer_wall_line_width", new ConfigOptionFloatOrPercent(line_width, false));
  obj_cfg.set_key_value("layer_height", new ConfigOptionFloat(layer_height));
  obj_cfg.set_key_value("brim_type", new ConfigOptionEnum<BrimType>(btOuterAndInner));
  obj_cfg.set_key_value("brim_width", new ConfigOptionFloat(5.0));
  obj_cfg.set_key_value("brim_object_gap", new ConfigOptionFloat(0.0));
  obj_cfg.set_key_value("precise_z_height", new ConfigOptionBool(false));
  config.set_key_value("timelapse_type", new ConfigOptionEnum<TimelapseType>(tlTraditional));
  config.set_key_value("spiral_mode", new ConfigOptionBool(true));
  config.set_key_value("spiral_starting_flow_ratio", new ConfigOptionFloat(1));
  config.set_key_value("max_volumetric_extrusion_rate_slope", new ConfigOptionFloat(0));
  config.set_key_value("enable_wrapping_detection", new ConfigOptionBool(false));
  cutTower(model, (params.end - params.start + 1) / params.step, ModelObjectCutAttribute::KeepLower);
  // Import placed the unscaled asset. Recenter the final geometry in the
  // configured printable area, including printers with a centered origin.
  model.center_instances_around_point(bounds.center() + plateOrigin);
  params.start /= area;
  params.end /= area;
  params.step /= area;
}

// Plater::calib_VFA cuts in reference coordinates before scaling the bands.
void applyVfa(DynamicPrintConfig &config, Model &model, const Calib_Params &params)
{
  if (!validVfaRange(params.start, params.end, params.step) ||
      !std::isfinite(params.vfa_layer_height) || params.vfa_layer_height < 0)
    throw std::invalid_argument("Invalid VFA range or layer height");
  if (model.objects.size() != 1 || !model.objects.front() ||
      model.objects.front()->instances.size() != 1 || model.objects.front()->volumes.empty())
    throw std::invalid_argument("VFA calibration requires one tower");
  const double nozzle = firstOrNaN(config, "nozzle_diameter");
  if (!std::isfinite(nozzle) || nozzle <= 0)
    throw std::invalid_argument("Missing VFA nozzle diameter");
  const double height = vfa_base_block_height * ((params.end - params.start) / params.step + 1);
  cutTower(model, height - EPSILON, ModelObjectCutAttribute::KeepLower);
  auto *object = model.objects.front();
  if (params.nozzle_based_resize) {
    const double layer_height = params.vfa_layer_height > 0 ? params.vfa_layer_height : nozzle / 2;
    const double xy = nozzle / vfa_base_nozzle_diameter;
    const double z = vfa_layers_per_block * layer_height / vfa_base_block_height;
    if (std::abs(xy - 1) > EPSILON || std::abs(z - 1) > EPSILON)
      object->scale(xy, xy, z);
    object->config.set_key_value("layer_height", new ConfigOptionFloat(layer_height));
    config.set_key_value("initial_layer_print_height", new ConfigOptionFloat(layer_height));
  }
  object->ensure_on_bed();
  object->config.set_key_value("brim_type", new ConfigOptionEnum<BrimType>(btOuterOnly));
  object->config.set_key_value("brim_width", new ConfigOptionFloat(3.0));
  object->config.set_key_value("brim_object_gap", new ConfigOptionFloat(0.0));
  setAllElements<ConfigOptionBools>(config, "enable_overhang_speed", false);
  config.set_key_value("resonance_avoidance", new ConfigOptionBool{false});
  config.set_key_value("slow_down_layer_time", new ConfigOptionFloats { 0.0 });
  config.set_key_value("timelapse_type", new ConfigOptionEnum<TimelapseType>(tlTraditional));
  config.set_key_value("wall_loops", new ConfigOptionInt(1));
  config.set_key_value("alternate_extra_wall", new ConfigOptionBool(false));
  config.set_key_value("top_shell_layers", new ConfigOptionInt(0));
  config.set_key_value("bottom_shell_layers", new ConfigOptionInt(1));
  config.set_key_value("sparse_infill_density", new ConfigOptionPercent(0));
  config.set_key_value("detect_thin_wall", new ConfigOptionBool(false));
  config.set_key_value("spiral_mode", new ConfigOptionBool(true));
  config.set_key_value("enable_wrapping_detection", new ConfigOptionBool(false));
  config.set_key_value("precise_z_height", new ConfigOptionBool(false));
}

void configureTemperatureObject(ModelObject &object)
{
  auto &settings = object.config;
  settings.set_key_value("alternate_extra_wall", new ConfigOptionBool(false));
  settings.set_key_value("seam_slope_type", new ConfigOptionEnum<SeamScarfType>(SeamScarfType::None));
  settings.set_key_value("overhang_reverse", new ConfigOptionBool(false));
  settings.set_key_value("precise_z_height", new ConfigOptionBool(false));
}

// Plater::_calib_temp_belt_sectioned. GCode.cpp reads the temperature from
// each object's name. Keep the blocks in native belt orientation.
void applySectionedTemperature(DynamicPrintConfig &config, Model &model,
                               const Calib_Params &params, const Vec2d &plateOrigin)
{
  double nozzle = 0.4;
  const auto *diameters = config.option<ConfigOptionFloats>("nozzle_diameter");
  if (diameters && !diameters->values.empty()) {
    const size_t index = std::min(size_t(std::max(0, params.extruder_id)), diameters->values.size() - 1);
    const double selected = diameters->values[index];
    if (std::isfinite(selected) && selected > 0.)
      nozzle = selected;
  }
  const double scale = nozzle / 0.4;
  const auto *axis = config.option<ConfigOptionEnum<BeltRotationAxis>>("belt_slice_rotation");
  const auto *degrees = config.option<ConfigOptionFloat>("belt_slice_rotation_angle");
  const double angle = axis && degrees && (axis->value == BeltRotationAxis::X || axis->value == BeltRotationAxis::Y)
      ? std::abs(Geometry::deg2rad(degrees->value)) : 0.;
  const double cotangent = 1. / std::max(0.1, std::tan(angle));
  double cursor = plateOrigin.y() + 20.;
  const int start = int(std::lround(params.start));
  const int end = int(std::lround(params.end));
  // Keep the original DRC intact until all blocks have been cut. add_object
  // clones it with fresh IDs; cutTower replaces the object at the tail.
  const auto *tower = model.objects.front();
  const double fullHeight = tower->bounding_box_exact().size().z();
  for (int temperature = start; temperature >= end; temperature -= 5) {
    const double bottom = std::lround((500 - temperature) / 5.) * 10.;
    const size_t index = model.objects.size();
    model.add_object(*tower);
    if (bottom + 10. < fullHeight)
      cutTower(model, bottom + 10. - EPSILON, ModelObjectCutAttribute::KeepLower, index);
    if (bottom > 0.)
      cutTower(model, bottom + EPSILON, ModelObjectCutAttribute::KeepUpper, index);
    if (model.objects.size() != index + 1 || model.objects.back()->instances.size() != 1)
      throw std::runtime_error("Invalid belt temperature block geometry");

    auto *block = model.objects.back();
    if (std::abs(scale - 1.) > EPSILON)
      block->scale(scale, scale, scale);
    block->name = "temp_" + std::to_string(temperature);
    block->config.set_key_value("layer_height", new ConfigOptionFloat(nozzle / 2));
    configureTemperatureObject(*block);
    block->ensure_on_bed();
    const auto bounds = block->instance_bounding_box(0);
    auto *instance = block->instances.front();
    instance->set_offset(Y, instance->get_offset(Y) + cursor - bounds.min.y());
    block->invalidate_bounding_box();
    cursor += bounds.size().y() + bounds.size().z() * cotangent + 5.;
  }
  model.delete_object(size_t(0));
  config.set_key_value("nozzle_temperature_initial_layer", new ConfigOptionInts(1, start));
  config.set_key_value("nozzle_temperature", new ConfigOptionInts(1, start));
  config.set_key_value("initial_layer_print_height", new ConfigOptionFloat(nozzle / 2));
  config.set_key_value("skirt_loops", new ConfigOptionInt(0));
}

// Plater::calib_temp. Each labelled 5 C band of the standard tower is 10 mm.
void applyTemperature(DynamicPrintConfig &config, Model &model, Calib_Params &params,
                      const Vec2d &plateOrigin)
{
  if (!validTemperatureRange(params.start, params.end, params.step))
    throw std::invalid_argument("Invalid temperature tower range");
  const bool belt = config.opt_bool("belt_printer");
  if (belt && params.test_model >= 1) {
    OWzx::applyBeltTemperatureOverhang(config, model, params);
    return;
  }
  if (model.objects.size() != 1 || !model.objects.front() ||
      model.objects.front()->instances.size() != 1 || model.objects.front()->volumes.empty())
    throw std::invalid_argument("Temperature calibration requires one tower");
  config.set_key_value("resonance_avoidance", new ConfigOptionBool(false));
  config.set_key_value("enable_wrapping_detection", new ConfigOptionBool(false));
  if (belt) {
    applySectionedTemperature(config, model, params, plateOrigin);
    return;
  }
  const double nozzle = firstOrNaN(config, "nozzle_diameter");
  if (!std::isfinite(nozzle) || nozzle <= 0)
    throw std::invalid_argument("Missing temperature tower nozzle diameter");

  const auto top = std::lround((500 - params.end) / 5 + 1);
  const auto bottom = std::lround((500 - params.start) / 5);
  cutTower(model, top * 10.0 - EPSILON, ModelObjectCutAttribute::KeepLower);
  if (bottom > 0)
    cutTower(model, bottom * 10.0 + EPSILON, ModelObjectCutAttribute::KeepUpper);
  auto *object = model.objects.front();
  if (params.nozzle_based_resize) {
    const double scale = nozzle / 0.4;
    if (std::abs(scale - 1) > EPSILON)
      object->scale(scale, scale, scale);
    object->config.set_key_value("layer_height", new ConfigOptionFloat(nozzle / 2));
    config.set_key_value("initial_layer_print_height", new ConfigOptionFloat(nozzle / 2));
  }
  object->ensure_on_bed();
  setAllElements<ConfigOptionInts>(config, "nozzle_temperature_initial_layer", int(params.start));
  setAllElements<ConfigOptionInts>(config, "nozzle_temperature", int(params.start));
  auto &settings = object->config;
  settings.set_key_value("brim_type", new ConfigOptionEnum<BrimType>(btOuterOnly));
  settings.set_key_value("brim_width", new ConfigOptionFloat(5.0));
  settings.set_key_value("brim_object_gap", new ConfigOptionFloat(0.0));
  configureTemperatureObject(*object);
}

void applyRetraction(DynamicPrintConfig &config, Model &model, const Calib_Params &params)
{
  if (!validRetractionRange(params.start, params.end, params.step))
    throw std::invalid_argument("Invalid retraction tower range");
  if (model.objects.size() != 1 || !model.objects.front())
    throw std::invalid_argument("Retraction calibration requires one tower");

  const double nozzle = firstOrNaN(config, "nozzle_diameter");
  if (!std::isfinite(nozzle) || nozzle <= 0)
    throw std::invalid_argument("Missing retraction tower nozzle diameter");
  const double layer = nozzle <= 0.1 ? 0.05 : (nozzle <= 0.2 ? 0.1 : 0.2);
  if (auto *limits = config.option<ConfigOptionFloats>("max_layer_height"))
    for (double &limit : limits->values)
      limit = std::max(limit, layer);
  config.set_key_value("enable_wrapping_detection", new ConfigOptionBool(false));
  config.set_key_value("wipe_inward", new ConfigOptionBool(false));
  config.set_key_value("resonance_avoidance", new ConfigOptionBool(false));
  config.set_key_value("use_firmware_retraction", new ConfigOptionBool(false));
  config.set_key_value("initial_layer_print_height", new ConfigOptionFloat(layer));

  auto *object = model.objects.front();
  auto &settings = object->config;
  settings.set_key_value("wall_loops", new ConfigOptionInt(2));
  settings.set_key_value("top_shell_layers", new ConfigOptionInt(0));
  settings.set_key_value("bottom_shell_layers", new ConfigOptionInt(3));
  settings.set_key_value("sparse_infill_density", new ConfigOptionPercent(0));
  settings.set_key_value("layer_height", new ConfigOptionFloat(layer));
  settings.set_key_value("alternate_extra_wall", new ConfigOptionBool(false));
  settings.set_key_value("seam_position", new ConfigOptionEnum<SeamPosition>(spAligned));
  settings.set_key_value("wall_sequence", new ConfigOptionEnum<WallSequence>(WallSequence::InnerOuter));
  settings.set_key_value("overhang_reverse", new ConfigOptionBool(false));
  settings.set_key_value("precise_z_height", new ConfigOptionBool(false));
  settings.set_key_value("seam_slope_type", new ConfigOptionEnum<SeamScarfType>(SeamScarfType::None));

  if (object->instances.empty() || object->volumes.empty())
    throw std::invalid_argument("Missing retraction tower geometry");
  const double height = 1.4 + (params.end - params.start) / params.step - EPSILON;
  cutTower(model, height, ModelObjectCutAttribute::KeepLower);
}
} // namespace

bool apply(Slic3r::DynamicPrintConfig &config,
           Slic3r::Model &model,
           Calib_Params &params, const Vec2d &plateOrigin, bool isBblPrinter,
           int plateOrdinal, const PaPatternPlan *patternPlan)
{
  switch (params.mode)
  {
  case CalibMode::Calib_Flow_Rate:
    applyFlowRate(config, model);
    return true;
  case CalibMode::Calib_PA_Line:
  case CalibMode::Calib_PA_Pattern:
  case CalibMode::Calib_PA_Tower:
    applyPaCommon(config, params);
    if (params.mode == CalibMode::Calib_PA_Pattern)
      applyPaPattern(config, model, params, plateOrigin, isBblPrinter, plateOrdinal, patternPlan);
    else if (params.mode == CalibMode::Calib_PA_Tower)
      applyPaTower(config, model, params, plateOrigin);
    return true;
  case CalibMode::Calib_Vol_speed_Tower:
    applyVolumetric(config, model, params, plateOrigin);
    return true;
  case CalibMode::Calib_VFA_Tower:
    applyVfa(config, model, params);
    return true;
  case CalibMode::Calib_Temp_Tower:
    applyTemperature(config, model, params, plateOrigin);
    return true;
  case CalibMode::Calib_Retraction_tower:
    applyRetraction(config, model, params);
    return true;
  case CalibMode::Calib_Input_shaping_freq:
    applyCommon(config, model, params, /*isCornering=*/false, /*zeroLayerHeightTo02=*/true);
    return true;
  case CalibMode::Calib_Input_shaping_damp:
    applyCommon(config, model, params, /*isCornering=*/false, /*zeroLayerHeightTo02=*/false);
    return true;
  case CalibMode::Calib_Cornering:
    applyCommon(config, model, params, /*isCornering=*/true, /*zeroLayerHeightTo02=*/false);
    return true;
  default:
    return false;
  }
}

PaPatternPlan planPaPattern(const DynamicPrintConfig &resolvedConfig, const Calib_Params &paramsIn,
                            bool isBblPrinter)
{
  Calib_Params params = paramsIn;
  DynamicPrintConfig config = resolvedConfig;
  const PaPatternArrangement layout = arrangePaPatternSet(config, params, isBblPrinter);
  const Polygon bed(get_bed_shape(config));
  PaPatternPlan plan;
  int beds = 0;
  for (size_t i = 0; i < layout.items.size(); ++i) {
    const auto &item = layout.items[i];
    if (item.bed_idx < 0 || item.bed_idx >= kMaxPlateCount || item.rotation != 0)
      return {};
    const Polygon area = item.transformed_poly().contour;
    if (!diff(area, bed).empty())
      return {};
    for (const auto &obstacle : layout.exclusions)
      if (!intersection(area, obstacle.poly.contour).empty())
        return {};
    const Slic3r::Vec2d center(unscale<double>(item.translation.x()),
                               unscale<double>(item.translation.y()));
    plan.items.push_back({layout.itemSpeed[i], layout.itemAccel[i], item.bed_idx, center});
    beds = std::max(beds, item.bed_idx + 1);
  }
  plan.plates = beds;
  return plan;
}
} // namespace OWzx::CalibrationSliceOverlay
