// libslic3r headers before Qt (emit macro collision guard)
#include <libslic3r/Model.hpp>
#include <libslic3r/Print.hpp>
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
// Use the same profile and range rules as PrintObject::update_layer_height_profile.
// A legacy range may inherit its height. Resolve it on a private range copy just
// as SliceService does on its print snapshot, without mutating the live project.
std::vector<double> ensureProfile(const Slic3r::ModelObject &obj, const Slic3r::SlicingParameters &params)
{
  const auto &stored = obj.layer_height_profile.get();
  if (stored.size() >= 4 && stored.size() % 2 == 0 &&
      std::abs(stored[stored.size() - 2] - params.object_print_z_uncompensated_height()) <= 1.e-3 &&
      stored[1] == params.first_object_layer_height)
    return stored;

  const auto &ranges = obj.layer_config_ranges;
  if (std::any_of(ranges.begin(), ranges.end(), [](const auto &entry) {
        return !entry.second.has("layer_height");
      })) {
    auto resolved = ranges;
    for (auto &entry : resolved)
      if (!entry.second.has("layer_height"))
        entry.second.set_key_value("layer_height", new Slic3r::ConfigOptionFloat(params.layer_height));
    return Slic3r::layer_height_profile_from_ranges(params, resolved);
  }
  return Slic3r::layer_height_profile_from_ranges(params, ranges);
}

} // namespace

Slic3r::SlicingParameters VariableLayerHeightService::makeSlicingParameters(
    Slic3r::ModelObject &obj,
    const QHash<QString, QVariant> &mergedConfig)
{
  // GLCanvas3D::LayersEditing and PrintObject both measure from the bed.
  // A bounding-box span includes the sunk part and makes the engine discard
  // the entire profile when its last sample is above the printable top.
  const double top = obj.instances.empty() ? 0.0 : obj.max_z();
  if (!(top > 0.) || !std::isfinite(top))
    return {};
  const auto config = SliceConfigBuilder::makeResolvedPlateConfig(mergedConfig, nullptr);
  return Slic3r::PrintObject::slicing_parameters(config, obj, float(top), Slic3r::Vec3d::Ones());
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
  if (layers.empty() || maxSamples <= 0)
    return out;
  const double nominal = params.layer_height > 0 ? params.layer_height : 0.2;
  const double minH = params.min_layer_height > 0 ? params.min_layer_height : nominal * 0.25;
  const double maxH = params.max_layer_height > 0 ? params.max_layer_height : nominal * 2.0;
  // The engine returns a (bottom, top) pair per layer, including the last.
  const size_t count = layers.size() / 2;
  const size_t samples = std::min(count, size_t(maxSamples));
  out.reserve(qsizetype(samples));
  for (size_t i = 0; i < samples; ++i) {
    const size_t first = i * count / samples;
    const size_t end = (i + 1) * count / samples;
    const double zLow = layers[2 * first];
    const double zHigh = layers[2 * end - 1];
    const double h = (zHigh - zLow) / double(end - first);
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

int VariableLayerHeightService::estimateLayerCount(const Slic3r::ModelObject &obj,
                                                   const Slic3r::SlicingParameters &params)
{
  if (!params.valid)
    return 0;
  return int(Slic3r::generate_object_layers(params, ensureProfile(obj, params), false).size() / 2);
}

} // namespace OWzx
