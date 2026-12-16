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

// Plater.cpp:16817-16853. Keep neighbouring Y offsets within 1 mm in
// the same row. The first row stays anchored, even on a non-origin plate.
void spaceBeltRows(std::vector<ModelObject *> &objects, double angle)
{
  if (objects.size() < 2)
    return;
  const auto y = [](const ModelObject *object) { return object->instances.front()->get_offset(Y); };
  std::sort(objects.begin(), objects.end(), [&](const auto *a, const auto *b) { return y(a) < y(b); });
  const double wedgeFactor = std::abs(std::tan(angle));
  double cursor = 0.;
  for (auto first = objects.begin(); first != objects.end();) {
    auto end = first + 1;
    BoundingBoxf3 bounds = (*first)->instance_bounding_box(0);
    while (end != objects.end() && y(*end) - y(*(end - 1)) <= 1.) {
      bounds.merge((*end)->instance_bounding_box(0));
      ++end;
    }
    if (first == objects.begin())
      cursor = bounds.min.y();
    const double shift = cursor - bounds.min.y();
    for (auto it = first; it != end; ++it) {
      (*it)->instances.front()->set_offset(Y, y(*it) + shift);
      (*it)->invalidate_bounding_box();
    }
    cursor += (bounds.max.y() - bounds.min.y()) * (1. + wedgeFactor) + 5.;
    first = end;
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
                          const Slic3r::Calib_Params &params)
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
  std::vector<ModelObject *> objects;
  objects.reserve(model.objects.size());
  for (ModelObject *object : model.objects) {
    if (!object || object->instances.size() != 1 || !object->instances.front())
      continue;
    // Bound support allocation before a near-vertical tilt multiplies the
    // original footprint by its tangent. The first layer sets the wedge pitch.
    const double depth = object->instance_bounding_box(0).size()[axis->value == BeltRotationAxis::X ? Y : X];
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
    objects.push_back(object);
  }
  spaceBeltRows(objects, angle);
}
} // namespace OWzx
