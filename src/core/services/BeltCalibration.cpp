#include "core/services/BeltCalibration.h"

#include <libslic3r/Geometry.hpp>
#include <libslic3r/Model.hpp>
#include <libslic3r/PrintConfig.hpp>
#include <libslic3r/calib.hpp>

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <vector>

namespace OWzx
{
namespace
{
using namespace Slic3r;

struct BeltFootprint
{
  ModelObject *object;
  BoundingBoxf3 bounds;
  Vec2d offset;
};

// Preserve Plater's coupon grid and 5 mm clearance. The wedge extends
// along Y for an X tilt and along X for a Y tilt. Pack both dimensions
// so adjacent coupons stay separate even when the original edges touch.
void spaceBeltRows(std::vector<BeltFootprint> &items, const DynamicPrintConfig &config, const Vec2d &origin)
{
  if (items.size() < 2)
    return;
  const auto *shape = config.option<ConfigOptionPoints>("printable_area");
  if (!shape || shape->values.empty())
    throw std::invalid_argument("Missing belt calibration bed");
  const auto bed = get_extents(shape->values);
  for (Axis dim : {X, Y}) {
    std::sort(items.begin(), items.end(), [dim](const auto &a, const auto &b) {
      return a.offset[dim] < b.offset[dim];
    });
    double cursor = 0.;
    for (auto first = items.begin(); first != items.end();) {
      auto end = first + 1;
      auto bounds = first->bounds;
      while (end != items.end() && end->offset[dim] - (end - 1)->offset[dim] <= 1.) {
        bounds.merge(end->bounds);
        ++end;
      }
      for (auto it = first; it != end; ++it)
        it->offset[dim] += cursor - bounds.min[dim];
      cursor += bounds.size()[dim] + 5.;
      first = end;
    }
    const double spare = bed.size()[dim] - (cursor - 5.);
    if (spare < -EPSILON && !(dim == Y && config.opt_bool("belt_printer_infinite_y")))
      throw std::invalid_argument("Calibration coupons and supports exceed the printable area");
    for (auto &item : items)
      item.offset[dim] += origin[dim] + bed.min[dim] + std::max(0., spare / 2.);
  }
  for (auto &item : items) {
    auto *instance = item.object->instances.front();
    instance->set_offset(X, item.offset.x());
    instance->set_offset(Y, item.offset.y());
    item.object->invalidate_bounding_box();
  }
}
} // namespace

// Plater::calib_temp. The gaps between labelled samples contain no layers,
// so schedule changes 70 layers inside each sample, past the previous tail.
void applyBeltTemperatureOverhang(Slic3r::DynamicPrintConfig &config, Slic3r::Model &model,
                                   const Slic3r::Calib_Params &params)
{
  using namespace Slic3r;
  const auto *bed = config.option<ConfigOptionPoints>("printable_area");
  if (!bed || bed->values.empty() || model.objects.size() != 1 || !model.objects.front()
      || model.objects.front()->instances.size() != 1 || model.objects.front()->volumes.empty())
    throw std::invalid_argument("Belt temperature calibration requires one tower and a bed");
  auto &object = *model.objects.front();
  object.ensure_on_bed();
  const auto box = object.bounding_box_exact();
  object.translate_instances(Vec3d(get_extents(bed->values).center().x() - box.center().x(), -box.min.y(), 0.));
  const int start = int(std::lround(params.start));
  config.set_key_value("nozzle_temperature_initial_layer", new ConfigOptionInts(1, start));
  config.set_key_value("nozzle_temperature", new ConfigOptionInts(1, start));
  object.config.set_key_value("brim_type", new ConfigOptionEnum<BrimType>(btNoBrim));
  object.config.set_key_value("seam_slope_type", new ConfigOptionEnum<SeamScarfType>(SeamScarfType::None));
  object.config.set_key_value("overhang_reverse", new ConfigOptionBool(false));
  config.set_key_value("resonance_avoidance", new ConfigOptionBool(false));

  const double pitch = 74.718 * std::cos(Geometry::deg2rad(config.opt_float("belt_slice_rotation_angle")));
  const double inset = 70. * config.opt_float("layer_height");
  auto &events = model.plates_custom_gcodes[model.curr_plate_index];
  events.mode = CustomGCode::Mode::SingleExtruder;
  events.gcodes.clear();
  for (int t = start - 5; t >= std::lround(params.end); t -= 5) {
    const std::string value = std::to_string(t);
    events.gcodes.push_back(CustomGCode::Item{pitch * ((start - t) / 5) + inset, CustomGCode::Custom,
        1, "", "M104 S" + value + " ; belt temp zone " + value});
  }
}

void applyBeltCalibration(Slic3r::DynamicPrintConfig &config, Slic3r::Model &model,
                          const Slic3r::Calib_Params &params, const Slic3r::Vec2d &plateOrigin)
{
  using namespace Slic3r;
  const auto *belt = config.option<ConfigOptionBool>("belt_printer");
  if (!belt || !belt->value)
    return;

  // Plater.cpp:16730-16759. Only X/Y tilt changes the slicing planes.
  const auto *axis = config.option<ConfigOptionEnum<BeltRotationAxis>>("belt_slice_rotation");
  const auto *degrees = config.option<ConfigOptionFloat>("belt_slice_rotation_angle");
  if (!axis || !degrees || (axis->value != BeltRotationAxis::X && axis->value != BeltRotationAxis::Y))
    return;
  const double angle = -Geometry::deg2rad(degrees->value);
  if (!std::isfinite(angle) || std::abs(degrees->value) >= 90.)
    throw std::invalid_argument("Calibration requires an acute belt tilt");
  if (std::abs(angle) <= EPSILON)
    return;

  bool ringingTower = false;
  switch (params.mode) {
  case CalibMode::Calib_Input_shaping_freq:
  case CalibMode::Calib_Input_shaping_damp:
    ringingTower = params.test_model < 1;
    break;
  case CalibMode::Calib_Cornering:
    ringingTower = params.test_model == 0;
    break;
  case CalibMode::Calib_PA_Tower:
  case CalibMode::Calib_Flow_Rate:
  case CalibMode::Calib_Vol_speed_Tower:
  case CalibMode::Calib_Retraction_tower:
  case CalibMode::Calib_VFA_Tower:
    break;
  default:
    // Temperature uses dedicated geometry. PA Line/Pattern are blocked by the PA overlay.
    return;
  }
  if (ringingTower && !model.objects.empty() && model.objects.front())
    model.objects.front()->rotate(PI, Vec3d::UnitZ());

  // Plater.cpp:16762-16816. Counter the belt transform on the instance.
  // Manual hybrid trees support only the floating base, preserving spiral
  // mode and the deliberately unsupported features of the calibration model.
  // The wedge must contact the physical conveyor. A diagnostic floor offset
  // or a conventional flat raft would detach it or push it below the belt.
  config.set_key_value("belt_support_floor_offset", new ConfigOptionFloat(0.));
  config.set_key_value("raft_layers", new ConfigOptionInt(0));
  config.set_key_value("skirt_loops", new ConfigOptionInt(0));
  const Vec3d direction = axis->value == BeltRotationAxis::X ? Vec3d::UnitX() : Vec3d::UnitY();
  const Matrix3d rotation = Eigen::AngleAxisd(angle, direction).toRotationMatrix();
  const Axis travel = axis->value == BeltRotationAxis::X ? Y : X;
  std::vector<BeltFootprint> objects;
  objects.reserve(model.objects.size());
  for (ModelObject *object : model.objects) {
    if (!object || object->instances.size() != 1 || !object->instances.front())
      continue;
    // Bound support allocation before a near-vertical tilt multiplies the
    // original footprint by its tangent. The first layer sets the wedge pitch.
    const double depth = object->instance_bounding_box(0).size()[travel];
    const double pitch = config.opt_float("initial_layer_print_height");
    const double layers = depth * std::abs(std::tan(angle)) / pitch;
    if (!(pitch > 0.) || !std::isfinite(layers) || layers > 100000.)
      throw std::invalid_argument("Belt calibration support exceeds 100000 layers");
    object->config.set_key_value("enable_support", new ConfigOptionBool(true));
    object->config.set_key_value("support_type", new ConfigOptionEnum<SupportType>(stTree));
    object->config.set_key_value("support_style", new ConfigOptionEnum<SupportMaterialStyle>(smsTreeHybrid));
    object->config.set_key_value("support_on_build_plate_only", new ConfigOptionBool(false));
    object->config.set_key_value("support_base_pattern", new ConfigOptionEnum<SupportMaterialPattern>(smpRectilinear));
    object->instances.front()->rotate(rotation);
    object->invalidate_bounding_box();
    object->ensure_on_bed();
    if (model.objects.size() > 1) {
      // A horizontal slice of depth D casts a footprint D/cos(a) on the
      // conveyor. The rotated base already covers D*cos(a) of that span.
      auto bounds = object->instance_bounding_box(0);
      const double extension = depth * std::sin(angle) * std::tan(angle);
      if ((travel == Y) == (angle < 0.))
        bounds.min[travel] -= extension;
      else
        bounds.max[travel] += extension;
      objects.push_back({object, bounds, object->instances.front()->get_offset().head<2>()});
    }
  }
  spaceBeltRows(objects, config, plateOrigin);
}
} // namespace OWzx
