#include "ColorRecipe_p.h"

#include <QSet>

#include <algorithm>
#include <cmath>
#include <limits>

namespace OWzx::ColorRecipe
{
bool Candidate::ready() const
{
  return !components.isEmpty() && std::none_of(components.cbegin(), components.cend(),
      [](const Component &part) { return part.missing(); });
}

namespace
{
using detail::Ratios;
using detail::Roll;

struct Option
{
  Roll roll;
  double distance;
};

bool better(const Candidate &a, const Candidate &b)
{
  if (a.deltaE00 != b.deltaE00)
    return a.deltaE00 < b.deltaE00;
  if (a.ready() != b.ready())
    return a.ready();
  if (a.components.size() == 1 && b.components.size() == 1)
    return a.components.first().id < b.components.first().id;
  return a.components.size() < b.components.size();
}

Error collect(const detail::Tables &tables, const Request &request, const QString &material,
              QList<Roll> &pool)
{
  QList<const Filament *> available;
  QSet<QString> ids;
  for (const auto &item : request.filaments)
  {
    if (item.mixed)
      continue;
    if (item.id.trimmed().isEmpty() || ids.contains(item.id))
      return Error::InvalidInput;
    ids.insert(item.id);
    if (!item.available || item.id == request.excludedId || detail::materialKey(item.material) != material
        || !item.color.isValid() || item.color.alpha() != 255)
      continue;
    if (item.spectrum && !ColorSpectrum::valid(*item.spectrum))
      return Error::InvalidSpectra;
    available.append(&item);
  }
  std::sort(available.begin(), available.end(), [](const auto *a, const auto *b) {
    return a->id < b->id;
  });
  if (request.mode == Mode::Project)
  {
    for (const auto *item : std::as_const(available))
      pool.append(detail::projectRoll(tables, *item));
    return Error::None;
  }

  const auto status = tables.paletteStatus(request.mode, material);
  if (status != Error::None)
    return status;
  for (const auto &base : tables.palette(request.mode, material))
  {
    Roll roll{base.part, base.spectrum ? &*base.spectrum : nullptr, true};
    for (const auto *item : std::as_const(available))
      if (detail::matches(base.part, *item))
      {
        roll.part.id = item->id;
        break;
      }
    if (!roll.part.missing() || !request.availableOnly)
      pool.append(roll);
  }
  return Error::None;
}

struct Fit
{
  Prediction prediction;
  Ratios percent{};
  double gap = std::numeric_limits<double>::infinity();
};

Fit search(const detail::Model &model, int minimum, ColorSpectrum::Lab target,
           int &evaluated, const std::function<bool()> &cancelled)
{
  Fit fit;
  const bool pair = model.colors.size() == 2;
  const auto consider = [&](const Ratios &percent, const Prediction &prediction) {
    ++evaluated;
    const double gap = ColorSpectrum::deltaE00(target, prediction.color.lab);
    if (gap < fit.gap)
      fit = {prediction, percent, gap};
  };

  if (model.anchors)
  {
    // Keep the original measured/interpolated tags on the pinned 5% grid.
    // Use the exact palette, including its own Yellow/White measurements.
    for (const auto &anchor : *model.anchors)
    {
      Ratios percent{};
      for (int i = 0; i < model.colors.size(); ++i)
        percent[model.order[i]] = anchor.percent[i];
      if (percent[0] >= minimum && percent[1] >= minimum && (pair || percent[2] >= minimum))
        consider(percent, anchor.prediction);
    }
    if (std::isfinite(fit.gap))
      return fit;
    // At minima of 31-33% no point on the 5% lattice fits three rolls.
    // The remaining integer ratios lie inside the table's interpolation
    // domain. Score them through the same forward model as manual edits.
  }

  // Only the polynomial uses a coarse pass with local refinement.
  const int step = model.observer || model.anchors ? 1 : 5;
  const int maxFirst = 100 - minimum * (pair ? 1 : 2);
  const auto grid = [&](int from, int to, int low, int high, int stride) {
    for (int a = from; a <= to; a += stride)
    {
      if (cancelled && cancelled())
      {
        fit.prediction.error = Error::Cancelled;
        return;
      }
      const int first = pair ? 100 - a : low;
      const int last = pair ? first : std::min(high, 100 - minimum - a);
      for (int b = first; b <= last; b += stride)
      {
        const Ratios percent{a, b, 100 - a - b};
        consider(percent, model.evaluate(percent));
      }
    }
  };
  grid(minimum, maxFirst, minimum, 100, step);
  if (step > 1 && std::isfinite(fit.gap) && fit.prediction.error == Error::None)
  {
    const int a = fit.percent[0], b = fit.percent[1];
    grid(std::max(minimum, a - 4), std::min(maxFirst, a + 4),
         std::max(minimum, b - 4), b + 4, 1);
  }
  return fit;
}
} // namespace

Result Catalog::recommend(const Request &request, const std::function<bool()> &cancelled) const
{
  Result result;
  result.mode = request.mode;
  result.revision = request.revision;
  result.material = request.material;
  const auto fail = [&](Error error) {
    result.error = error;
    result.candidates.clear();
    if (error == Error::Cancelled)
      result.nearestSingle.reset();
    return result;
  };
  if (cancelled && cancelled())
    return fail(Error::Cancelled);
  const QString material = detail::materialKey(request.material);
  if (material.isEmpty() || !request.target.isValid() || request.target.alpha() != 255
      || request.minPercent < 1 || request.minPercent > 100 || request.maxComponents < 1
      || request.maxComponents > 3 || request.tolerance < 0 || !std::isfinite(request.tolerance))
    return fail(Error::InvalidInput);

  QList<Roll> pool;
  const auto status = collect(*tables_, request, material, pool);
  if (status != Error::None)
    return fail(status);

  const auto target = ColorSpectrum::toLab(request.target);
  QList<Option> options;
  for (const auto &roll : std::as_const(pool))
  {
    const auto rgb = roll.part.color;
    const auto lab = ColorSpectrum::toLab(rgb);
    const double gap = ColorSpectrum::deltaE00(target, lab);
    auto part = roll.part;
    part.percent = 100;
    Candidate single{{part}, {Error::None, Source::Single, {rgb, lab}}, gap, gap <= request.tolerance};
    if (!part.missing() && (!result.nearestSingle || better(single, *result.nearestSingle)))
      result.nearestSingle = single;
    if (rgb.rgb() == request.target.rgb())
    {
      result.candidates.append(single);
      if (single.ready())
        return result;
    }
    if (!request.requireSpectrum || roll.spectrum)
      options.append({roll, gap});
  }
  if (!result.candidates.isEmpty())
  {
    // A missing exact base is a shopping suggestion. The full palette has
    // now been checked for the nearest single. Only mix installed rolls.
    pool.removeIf([&](const Roll &roll) {
      return roll.part.missing() || (request.requireSpectrum && !roll.spectrum);
    });
    if (request.maxComponents == 1 || pool.size() < 2)
      return result;
  }
  if (request.maxComponents == 1)
  {
    if (!result.nearestSingle)
      return fail(Error::InsufficientFilaments);
    result.candidates.append(*result.nearestSingle);
    return result;
  }
  if (pool.size() < 2)
    return fail(Error::InsufficientFilaments);
  if (options.size() < 2)
    return fail(material == QLatin1String("HYPER PLA") && tables_->spectra != Error::None
                    ? tables_->spectra : Error::NoMatchingSpectrum);

  if (request.mode == Mode::Project)
  {
    // Match the upstream eight-colour bound. Exact hits were tested across
    // the entire pool. Stable identity breaks ties and fixes pigment order.
    std::stable_sort(options.begin(), options.end(), [](const auto &a, const auto &b) {
      return a.distance < b.distance;
    });
    pool.clear();
    for (const auto &option : std::as_const(options))
    {
      const auto &roll = option.roll;
      if (std::any_of(pool.cbegin(), pool.cend(), [&](const auto &other) {
            return other.part.color.rgb() == roll.part.color.rgb()
                && (other.spectrum == roll.spectrum
                    || (other.spectrum && roll.spectrum && *other.spectrum == *roll.spectrum));
          }))
        continue;
      if (pool.size() == 8)
      {
        result.poolLimited = true;
        break;
      }
      pool.append(roll);
    }
    std::sort(pool.begin(), pool.end(), [](const auto &a, const auto &b) { return a.part.id < b.part.id; });
  }
  if (pool.size() < 2)
    return fail(Error::InsufficientFilaments);

  const auto evaluate = [&](QSpan<const Roll> rolls) {
    if (cancelled && cancelled())
      return Error::Cancelled;
    if (request.minPercent * rolls.size() > 100)
      return Error::None;
    const auto model = detail::prepare(*tables_, request.mode, material, rolls, request.requireSpectrum);
    if (model.error != Error::None)
      return model.error;
    const auto fit = search(model, request.minPercent, target, result.evaluated, cancelled);
    if (fit.prediction.error != Error::None)
      return fit.prediction.error;
    if (std::isfinite(fit.gap))
    {
      Candidate candidate{{}, fit.prediction, fit.gap, fit.gap <= request.tolerance};
      for (int i = 0; i < rolls.size(); ++i)
      {
        auto part = rolls[i].part;
        part.percent = fit.percent[i];
        candidate.components.append(part);
      }
      result.candidates.append(candidate);
    }
    return Error::None;
  };

  for (int i = 0; i < pool.size(); ++i)
    for (int j = i + 1; j < pool.size(); ++j)
    {
      Roll rolls[3] = {pool[i], pool[j], {}};
      if (auto error = evaluate({rolls, 2}); error != Error::None)
        return fail(error);
      if (request.maxComponents == 3)
        for (int k = j + 1; k < pool.size(); ++k)
        {
          rolls[2] = pool[k];
          if (auto error = evaluate(rolls); error != Error::None)
            return fail(error);
        }
    }
  if (cancelled && cancelled())
    return fail(Error::Cancelled);
  if (result.candidates.isEmpty())
    return fail(Error::NoFeasibleRecipe);
  std::stable_sort(result.candidates.begin(), result.candidates.end(), better);
  return result;
}
} // namespace OWzx::ColorRecipe
