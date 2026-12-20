#include <libslic3r/FilamentMixer.hpp>

#include "ColorRecipe_p.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace OWzx::ColorRecipe
{
QColor blendPigments(QSpan<const QColor> colors, QSpan<const int> weights)
{
  // Same accumulation as FilamentMixer.cpp, without the material-blind
  // lookup in blend_color_multi or its process-global first-load cache.
  if (colors.size() != weights.size())
    return {};
  QColor result(Qt::black);
  qint64 total = 0;
  for (qsizetype i = 0; i < colors.size(); ++i)
  {
    if (weights[i] <= 0)
      continue;
    const auto &color = colors[i];
    if (total == 0)
      result = color;
    else
    {
      unsigned char r, g, b;
      Slic3r::filament_mixer_lerp(result.red(), result.green(), result.blue(),
                                  color.red(), color.green(), color.blue(),
                                  float(weights[i]) / float(total + weights[i]), &r, &g, &b);
      result = QColor(r, g, b);
    }
    total += weights[i];
  }
  return result;
}

namespace detail
{
namespace
{
// As in ColorDecomposeRecipe.cpp, interpolate on the hex-sorted ratio
// axes. Do not merge the two Yellow/White grids across palettes.
Prediction interpolate(const QList<Anchor> &anchors, const Ratios &at, int count)
{
  std::array<std::pair<int, int>, 3> nearest;
  nearest.fill({std::numeric_limits<int>::max(), -1});
  for (int i = 0; i < anchors.size(); ++i)
  {
    const auto &anchor = anchors[i];
    const int dx = anchor.percent[0] - at[0];
    const int dy = anchor.percent[1] - at[1];
    if (dx == 0 && dy == 0)
      return anchor.prediction;
    std::pair<int, int> entry{dx * dx + dy * dy, i};
    for (auto &other : nearest)
      if (entry < other)
        std::swap(entry, other);
  }

  ColorSpectrum::Lab lab;
  double sum = 0;
  for (int i = 0; i < count; ++i)
  {
    // The two nearest points bracket a two-colour sample on this uniform
    // grid, so inverse distance gives linear interpolation. In three
    // colours use inverse squared distance in the first two axes.
    const auto [distanceSquared, index] = nearest[i];
    const double weight = count == 2 ? 1 / std::sqrt(distanceSquared) : 1.0 / distanceSquared;
    const auto &value = anchors.at(index).prediction.color.lab;
    lab.l += weight * value.l;
    lab.a += weight * value.a;
    lab.b += weight * value.b;
    sum += weight;
  }
  return {Error::None, Source::Interpolated,
          ColorSpectrum::fromLab({lab.l / sum, lab.a / sum, lab.b / sum})};
}
} // namespace

Model prepare(const Tables &tables, Mode mode, const QString &material,
              QSpan<const Roll> rolls, bool requireSpectrum)
{
  Model model;
  for (const auto &roll : rolls)
  {
    model.colors.append(roll.part.color);
    if (roll.spectrum)
    {
      model.spectra.append(*roll.spectrum);
      model.reference |= roll.reference;
    }
  }
  if (model.spectra.size() == rolls.size())
  {
    model.error = tables.observerStatus;
    if (tables.observer)
      model.observer = &*tables.observer;
    return model;
  }
  model.spectra.clear();
  if (material == QLatin1String("HYPER PLA") && tables.spectra != Error::None)
    model.error = tables.spectra;
  else if (requireSpectrum)
    model.error = Error::NoMatchingSpectrum;
  else if (material == QLatin1String("PLA"))
  {
    model.error = tables.recipes;
    std::sort(model.order.begin(), model.order.begin() + rolls.size(),
              [&](int i, int j) { return rolls[i].part.color.rgb() < rolls[j].part.color.rgb(); });
    Colors colors{};
    for (int i = 0; i < rolls.size(); ++i)
      colors[i] = rolls[model.order[i]].part.color.rgb();
    for (Mode palette : {Mode::CMYW, Mode::RYBW})
    {
      if (mode != Mode::Project && mode != palette)
        continue;
      const auto it = tables.anchors.find({palette, colors});
      if (it != tables.anchors.end())
      {
        model.anchors = &it->second;
        break;
      }
    }
  }
  return model;
}

Prediction Model::evaluate(const Ratios &percent) const
{
  if (error != Error::None)
    return {error};
  const QSpan<const int> weights(percent.data(), colors.size());
  if (observer)
  {
    const auto mixed = ColorSpectrum::mix(spectra, weights);
    if (!mixed)
      return {Error::InvalidSpectra};
    return {Error::None, Source::Spectral, observer->observe(*mixed), reference};
  }
  if (anchors && *std::min_element(weights.begin(), weights.end()) >= 20)
  {
    Ratios sorted{};
    for (int i = 0; i < colors.size(); ++i)
      sorted[i] = percent[order[i]];
    return interpolate(*anchors, sorted, int(colors.size()));
  }
  const auto rgb = blendPigments(colors, weights);
  return {Error::None, Source::Pigment, {rgb, ColorSpectrum::toLab(rgb)}};
}
} // namespace detail

Prediction Catalog::predict(Mode mode, const QList<Filament> &filaments,
                            const QList<int> &percent, bool requireSpectrum) const
{
  if (filaments.isEmpty() || filaments.size() > 3 || percent.size() != filaments.size())
    return {Error::InvalidInput};
  const auto material = detail::materialKey(filaments.first().material);
  if (mode != Mode::Project)
  {
    const auto status = tables_->paletteStatus(mode, material);
    if (status != Error::None)
      return {status};
  }
  std::array<detail::Roll, 3> rolls;
  detail::Ratios weights{};
  int total = 0;
  for (int i = 0; i < filaments.size(); ++i)
  {
    const auto &item = filaments[i];
    if (item.mixed || !item.available || item.id.trimmed().isEmpty()
        || !item.color.isValid() || item.color.alpha() != 255 || percent[i] <= 0 || percent[i] > 100)
      return {Error::InvalidInput};
    if (material.isEmpty() || detail::materialKey(item.material) != material)
      return {Error::UnsupportedMaterial};
    if (item.spectrum && !ColorSpectrum::valid(*item.spectrum))
      return {Error::InvalidSpectra};
    for (int j = 0; j < i; ++j)
      if (filaments[j].id == item.id || (mode != Mode::Project && filaments[j].color.rgb() == item.color.rgb()))
        return {Error::InvalidInput};
    if (mode == Mode::Project)
      rolls[i] = detail::projectRoll(*tables_, item);
    else
    {
      const auto &palette = tables_->palette(mode, material);
      const auto base = std::find_if(palette.cbegin(), palette.cend(),
                                     [&](const auto &b) { return detail::matches(b.part, item); });
      if (base == palette.cend())
        return {Error::InvalidInput};
      rolls[i] = {base->part, base->spectrum ? &*base->spectrum : nullptr, true};
    }
    total += percent[i];
    weights[i] = percent[i];
  }
  if (total != 100)
    return {Error::InvalidInput};
  if (filaments.size() == 1)
  {
    const auto rgb = filaments.front().color;
    return {Error::None, Source::Single, {rgb, ColorSpectrum::toLab(rgb)}};
  }
  return detail::prepare(*tables_, mode, material, {rolls.data(), filaments.size()},
                         requireSpectrum).evaluate(weights);
}
} // namespace OWzx::ColorRecipe
