// libslic3r headers before Qt (emit macro collision guard)
#include <libslic3r/Model.hpp>
#include <libslic3r/PrintConfig.hpp>
#include <libslic3r/Slicing.hpp>

#include "VariableLayerHeightService.h"

#include "core/services/SliceConfigBuilder.h"

#include <QVariantMap>
#include <algorithm>
#include <cmath>

namespace OWzx {
namespace {

static double clampd(double v, double lo, double hi) { return std::max(lo, std::min(hi, v)); }
static constexpr double kVlhEps = 1e-4;

std::vector<double> baseProfile(const Slic3r::SlicingParameters &params)
{
  std::vector<double> profile;
  const double h = params.object_print_z_uncompensated_height();
  if (h <= 0.0)
    return profile;
  profile.push_back(0.0);
  profile.push_back(params.first_object_layer_height > 0 ? params.first_object_layer_height : params.layer_height);
  if (params.first_object_layer_height_fixed()) {
    profile.push_back(params.first_object_layer_height);
    profile.push_back(params.first_object_layer_height);
  }
  double z = params.first_object_layer_height > 0 ? params.first_object_layer_height : params.layer_height;
  const double step = params.layer_height > 0 ? params.layer_height : 0.2;
  while (z + kVlhEps < h) {
    const double remain = h - z;
    const double th = (remain < step * 0.5) ? remain : step;
    profile.push_back(z);
    profile.push_back(th);
    z += th;
    if (th <= kVlhEps)
      break;
  }
  if (profile.size() < 4) {
    profile = {0.0, h, h, h};
  } else {
    profile[profile.size() - 2] = h;
    profile[profile.size() - 1] = std::max(params.min_layer_height, std::min(params.max_layer_height, h - profile[profile.size() - 4]));
  }
  return profile;
}

std::vector<double> ensureProfile(const Slic3r::ModelObject &obj, const Slic3r::SlicingParameters &params)
{
  auto profile = obj.layer_height_profile.get();
  if (profile.empty())
    profile = baseProfile(params);
  if (profile.size() < 4)
    profile = baseProfile(params);
  return profile;
}

} // namespace

Slic3r::SlicingParameters VariableLayerHeightService::makeSlicingParameters(
    Slic3r::ModelObject &obj,
    const QHash<QString, QVariant> &mergedConfig)
{
  Slic3r::SlicingParameters params;
  Slic3r::DynamicPrintConfig fullConfig = SliceConfigBuilder::makeResolvedPlateConfig(mergedConfig, nullptr);
  Slic3r::PrintConfig printConfig;
  printConfig.apply(fullConfig, true);
  Slic3r::PrintObjectConfig objectConfig;
  objectConfig.apply(fullConfig, true);

  std::vector<unsigned int> extruders;
  extruders.push_back(0);
  const double objectHeight = std::max(0.0, double(obj.bounding_box_exact().size().z()));
  const Slic3r::Vec3d shrinkage(1.0, 1.0, 1.0);
  params = Slic3r::SlicingParameters::create_from_config(
      printConfig, objectConfig, objectHeight, extruders, shrinkage);
  return params;
}

bool VariableLayerHeightService::applyAdaptive(Slic3r::ModelObject &obj,
                                               const Slic3r::SlicingParameters &params,
                                               float qualityFactor)
{
  if (!params.valid)
    return false;
  const float q = float(clampd(qualityFactor, 0.0, 1.0));
  std::vector<double> profile = Slic3r::layer_height_profile_adaptive(params, obj, q);
  if (profile.empty())
    return false;
  obj.layer_height_profile.set(std::move(profile));
  return true;
}

bool VariableLayerHeightService::applySmooth(Slic3r::ModelObject &obj,
                                             const Slic3r::SlicingParameters &params,
                                             unsigned int radius,
                                             bool keepMin)
{
  if (!params.valid)
    return false;
  std::vector<double> profile = ensureProfile(obj, params);
  Slic3r::HeightProfileSmoothingParams smoothing;
  smoothing.radius = std::max(1u, std::min(10u, radius));
  smoothing.keep_min = keepMin;
  profile = Slic3r::smooth_height_profile(profile, params, smoothing);
  if (profile.empty())
    return false;
  obj.layer_height_profile.set(std::move(profile));
  return true;
}

bool VariableLayerHeightService::resetProfile(Slic3r::ModelObject &obj)
{
  obj.layer_height_profile.clear();
  return true;
}

bool VariableLayerHeightService::sculptAtZ(Slic3r::ModelObject &obj,
                                           const Slic3r::SlicingParameters &params,
                                           double zMm,
                                           double radiusMm,
                                           double deltaMm)
{
  if (!params.valid)
    return false;
  std::vector<double> profile = ensureProfile(obj, params);
  const double band = std::max(params.min_layer_height * 2.0, std::abs(radiusMm) * 2.0);
  const double z = clampd(zMm, 0.0, params.object_print_z_uncompensated_height());
  const double delta = deltaMm;
  Slic3r::LayerHeightEditActionType action = Slic3r::LAYER_HEIGHT_EDIT_ACTION_INCREASE;
  if (delta < 0)
    action = Slic3r::LAYER_HEIGHT_EDIT_ACTION_DECREASE;
  Slic3r::adjust_layer_height_profile(obj, params, profile, z, std::abs(delta), band, action);
  if (profile.empty())
    return false;
  obj.layer_height_profile.set(std::move(profile));
  return true;
}

QColor VariableLayerHeightService::colorForNormalized(float normalized)
{
  // green (fine, -1) -> neutral (0) -> red/orange (coarse, +1)
  const float t = float(clampd(normalized, -1.0, 1.0));
  if (t < 0.0f) {
    const float k = 1.0f + t; // 0 at -1, 1 at 0
    return QColor::fromRgbF(0.2 * k + 0.0 * (1.0f - k),
                            0.8 * (1.0f - k) + 0.85 * k,
                            0.2 * k + 0.2 * (1.0f - k));
  }
  const float k = t; // 0 at 0, 1 at 1
  return QColor::fromRgbF(0.2 * (1.0f - k) + 0.95 * k,
                          0.85 * (1.0f - k) + 0.35 * k,
                          0.2 * (1.0f - k) + 0.1 * k);
}

QVector<VariableLayerHeightBand> VariableLayerHeightService::sampleBands(
    const Slic3r::ModelObject &obj,
    const Slic3r::SlicingParameters &params,
    int maxSamples)
{
  QVector<VariableLayerHeightBand> out;
  if (!params.valid)
    return out;
  std::vector<double> profile = ensureProfile(obj, params);
  const std::vector<double> layers = Slic3r::generate_object_layers(params, profile, false);
  if (layers.size() < 4)
    return out;
  const double nominal = params.layer_height > 0 ? params.layer_height : 0.2;
  const double minH = params.min_layer_height > 0 ? params.min_layer_height : nominal * 0.25;
  const double maxH = params.max_layer_height > 0 ? params.max_layer_height : nominal * 2.0;
  const int count = std::max(0, int(layers.size() / 2) - 1);
  const int step = std::max(1, count / std::max(1, maxSamples));
  for (int i = 0; i < count; i += step) {
    const double zLow = layers[size_t(i * 2)];
    const double zHigh = layers[size_t((i + 1) * 2)];
    const double h = std::max(0.01, zHigh - zLow);
    float normalized = 0.0f;
    if (h < nominal)
      normalized = -float(clampd((nominal - h) / std::max(0.001, nominal - minH), 0.0, 1.0));
    else if (h > nominal)
      normalized = float(clampd((h - nominal) / std::max(0.001, maxH - nominal), 0.0, 1.0));
    VariableLayerHeightBand band;
    band.zMin = zLow;
    band.zMax = zHigh;
    band.height = h;
    band.normalized = normalized;
    band.color = colorForNormalized(normalized);
    out.push_back(band);
  }
  return out;
}

QVariantList VariableLayerHeightService::bandsToVariantList(const QVector<VariableLayerHeightBand> &bands)
{
  QVariantList list;
  list.reserve(bands.size());
  for (const auto &b : bands) {
    QVariantMap m;
    m.insert(QStringLiteral("zMin"), b.zMin);
    m.insert(QStringLiteral("zMax"), b.zMax);
    m.insert(QStringLiteral("z"), (b.zMin + b.zMax) * 0.5);
    m.insert(QStringLiteral("height"), b.height);
    m.insert(QStringLiteral("normalized"), b.normalized);
    m.insert(QStringLiteral("color"), b.color.name(QColor::HexRgb));
    list.push_back(m);
  }
  return list;
}

double VariableLayerHeightService::estimateLayerCount(const QVector<VariableLayerHeightBand> &bands)
{
  return double(bands.size());
}

} // namespace OWzx
