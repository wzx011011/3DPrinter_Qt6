// Include libslic3r headers BEFORE Qt to avoid Qt's `emit` macro colliding
// with libslic3r headers.
#include <libslic3r/FilamentMixer.hpp>

#include "MixedFilamentService.h"

#include <QPromise>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <cmath>
#include <exception>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace
{

std::string toStd(const QString &s)
{
  return s.toStdString();
}

QString fromStd(const std::string &s)
{
  return QString::fromStdString(s);
}

bool flagAt(const QStringList &flags, int index)
{
  return index >= 0 && index < flags.size() && flags.at(index) == QLatin1String("1");
}

Slic3r::GradientCurve curveFromAnchors(const QVariantList &anchors)
{
  Slic3r::GradientCurve curve;
  for (const QVariant &entryVar : anchors)
  {
    const QVariantMap entry = entryVar.toMap();
    Slic3r::GradientAnchor a;
    const double rawY = entry.value(QStringLiteral("y")).toDouble();
    const double rawX = entry.value(QStringLiteral("x")).toDouble();
    a.y = std::clamp(std::isfinite(rawY) ? rawY : Slic3r::kGradientMinRatio,
                     Slic3r::kGradientMinRatio, Slic3r::kGradientMaxRatio);
    a.x = std::clamp(std::isfinite(rawX) ? rawX : 0.0, 0.0, 1.0);
    if (entry.contains(QStringLiteral("mIn")) && entry.value(QStringLiteral("mIn")).isValid())
      a.m_in = entry.value(QStringLiteral("mIn")).toDouble();
    else
      a.m_in = std::numeric_limits<double>::quiet_NaN();
    if (entry.contains(QStringLiteral("mOut")) && entry.value(QStringLiteral("mOut")).isValid())
      a.m_out = entry.value(QStringLiteral("mOut")).toDouble();
    else
      a.m_out = std::numeric_limits<double>::quiet_NaN();
    curve.points.push_back(a);
  }
  return curve;
}

} // namespace

namespace OWzx::MixedFilamentService
{

QVariantMap gradientAnchor(double x, double y, const QVariant &mIn, const QVariant &mOut)
{
  QVariantMap map;
  map.insert(QStringLiteral("x"), std::clamp(std::isfinite(x) ? x : 0.0, 0.0, 1.0));
  map.insert(QStringLiteral("y"), std::clamp(std::isfinite(y) ? y : Slic3r::kGradientMinRatio,
                                             Slic3r::kGradientMinRatio, Slic3r::kGradientMaxRatio));
  if (mIn.isValid())
    map.insert(QStringLiteral("mIn"), mIn.toDouble());
  if (mOut.isValid())
    map.insert(QStringLiteral("mOut"), mOut.toDouble());
  return map;
}

QList<int> parseComponents(const QString &text)
{
  const auto parsed = Slic3r::parse_mixed_components(toStd(text));
  QList<int> out;
  out.reserve(int(parsed.size()));
  for (unsigned int c : parsed)
    out.append(int(c));
  return out;
}

QString formatComponents(const QList<int> &components)
{
  std::vector<unsigned int> comps;
  comps.reserve(size_t(components.size()));
  for (int c : components)
    if (c >= 0)
      comps.push_back(unsigned(c));
  return fromStd(Slic3r::format_mixed_components(comps));
}

QList<double> parseRatios(const QString &text, int nComponents)
{
  const auto parsed = Slic3r::parse_mixed_ratios(toStd(text), size_t(std::max(0, nComponents)));
  QList<double> out;
  out.reserve(int(parsed.size()));
  for (double r : parsed)
    out.append(r);
  return out;
}

QString formatRatios(const QList<int> &weights)
{
  std::vector<int> w;
  w.reserve(size_t(weights.size()));
  for (int v : weights)
    w.push_back(v);
  return fromStd(Slic3r::format_mixed_ratios(w));
}

QList<int> ratiosPercentFromText(const QString &text)
{
  // Upstream sidebar parse (Plater.cpp:4406-4416): stored ratio text ->
  // integer percents (rounded), the dialog's editing unit. Parsed without
  // the parse_mixed_ratios count fallback (Slic3r::parse_mixed_ratios resets
  // to an empty 1/n vector when n == 0, which would lose the stored text);
  // the callers re-parse against the real component count and apply their
  // own even-distribution fallback when the count disagrees.
  QList<double> ratios;
  const QStringList tokens = text.split(QLatin1Char(','));
  for (const QString &token : tokens)
  {
    bool ok = false;
    const double v = token.toDouble(&ok);
    if (ok && std::isfinite(v) && v > 0.0)
      ratios.append(v);
  }
  double sum = 0.0;
  for (double r : ratios)
    sum += r;
  if (sum > 0.0 && std::abs(sum - 1.0) > 1e-6)
  {
    for (double &r : ratios)
      r /= sum;
  }
  QList<int> percent;
  percent.reserve(ratios.size());
  for (double r : ratios)
    percent.append(int(r * 100.0 + 0.5));
  return percent;
}

QString recipeMaterial(const QString &type, const QString &presetName)
{
  const QString material = type.simplified();
  if (material.compare(QLatin1String("PLA"), Qt::CaseInsensitive) == 0)
  {
    const QString family = presetName.section(QLatin1Char('@'), 0, 0).simplified().toUpper();
    if (family == QLatin1String("HYPER PLA") || family == QLatin1String("CREALITY HYPER PLA"))
      return QStringLiteral("Hyper PLA");
  }
  return material;
}

QFuture<ColorRecipe::Result> recommendColor(ColorRecipe::Request request,
                                           std::optional<ColorRecipe::Catalog> catalog)
{
  return QtConcurrent::run([request = std::move(request), catalog = std::move(catalog)](
                               QPromise<ColorRecipe::Result> &promise) {
    if (promise.isCanceled())
      return;
    const auto snapshot = catalog ? *catalog : ColorRecipe::Catalog::load();
    auto result = snapshot.recommend(request, [&] { return promise.isCanceled(); });
    if (!promise.isCanceled())
      promise.addResult(std::move(result));
  });
}

QString blendMulti(const QStringList &hexColors, const QList<int> &weights)
{
  QList<QColor> colors;
  colors.reserve(hexColors.size());
  for (const QString &hex : hexColors)
  {
    const auto color = QColor::fromString(QStringView(hex).left(7));
    colors.append(color.isValid() ? color : QColor(128, 128, 128));
  }
  if (colors.size() == 1)
    return colors.front().name().toUpper();
  const auto blended = ColorRecipe::blendPigments(colors, weights);
  return blended.isValid() ? blended.name().toUpper() : QString();
}

QString blendPair(const QString &hexA, const QString &hexB, float ratioB)
{
  return fromStd(Slic3r::blend_color(toStd(hexA), toStd(hexB), ratioB));
}

QVariantList effectiveGradientCurve(const QString &curveText, const QString &rangeText)
{
  if (!curveText.isEmpty())
  {
    const Slic3r::GradientCurve custom = Slic3r::parse_gradient_curve(toStd(curveText));
    if (custom.points.size() >= 2)
    {
      QVariantList out;
      for (const Slic3r::GradientAnchor &a : custom.points)
      {
        QVariantMap map;
        map.insert(QStringLiteral("x"), a.x);
        map.insert(QStringLiteral("y"), a.y);
        if (std::isfinite(a.m_in))
          map.insert(QStringLiteral("mIn"), a.m_in);
        if (std::isfinite(a.m_out))
          map.insert(QStringLiteral("mOut"), a.m_out);
        out.append(map);
      }
      return out;
    }
  }

  // Linear fallback over the stored range (upstream mixed_gradient_curve
  // tail): "start,end" in (0,1), default 0.1 -> 0.9.
  // Parse with Qt's locale-independent QString::toDouble (always C locale)
  // rather than std::sscanf, which fails under comma-decimal locales.
  double start = Slic3r::kGradientMinRatio, end = Slic3r::kGradientMaxRatio;
  if (!rangeText.isEmpty())
  {
    const QStringList parts = rangeText.split(QLatin1Char(','));
    if (parts.size() == 2)
    {
      bool ok0 = false, ok1 = false;
      const double v0 = parts.at(0).trimmed().toDouble(&ok0);
      const double v1 = parts.at(1).trimmed().toDouble(&ok1);
      if (ok0 && ok1 && std::isfinite(v0) && std::isfinite(v1)
          && v0 > 0.0 && v0 < 1.0 && v1 > 0.0 && v1 < 1.0)
      {
        start = v0;
        end = v1;
      }
    }
  }
  return QVariantList{gradientAnchor(0.0, start), gradientAnchor(1.0, end)};
}

double sampleGradientRatio(const QVariantList &curveAnchors, double t)
{
  return Slic3r::sample_gradient_curve(curveFromAnchors(curveAnchors), t);
}

QVariantList gradientRampColors(const QString &firstHex, const QString &secondHex,
                                const QString &curveText, const QString &rangeText,
                                int steps)
{
  QVariantList ramp;
  if (steps <= 0 || firstHex.isEmpty() || secondHex.isEmpty())
    return ramp;
  const QVariantList curve = effectiveGradientCurve(curveText, rangeText);
  if (curve.size() < 2)
    return ramp;
  ramp.reserve(steps);
  for (int i = 0; i < steps; ++i)
  {
    const double t = (steps > 1) ? (double(i) + 0.5) / double(steps) : 0.5;
    const double rawR1 = sampleGradientRatio(curve, t);
    const double r1 = std::isfinite(rawR1) ? std::clamp(rawR1, 0.0, 1.0) : 0.5;
    // Upstream sample_gradient_ramp -> blend_n_colors: double weights scaled
    // to int for pigment blending; only relative magnitude matters.
    ramp.append(blendMulti({firstHex, secondHex},
                           {int(std::lround(r1 * 10000.0)),
                            int(std::lround((1.0 - r1) * 10000.0))}));
  }
  return ramp;
}

QVariantList gradientCurveSamples(const QString &curveText, const QString &rangeText, int steps)
{
  QVariantList samples;
  if (steps <= 0)
    return samples;
  const QVariantList curve = effectiveGradientCurve(curveText, rangeText);
  if (curve.size() < 2)
    return samples;
  samples.reserve(steps);
  for (int i = 0; i < steps; ++i)
  {
    const double t = (steps > 1) ? double(i) / double(steps - 1) : 0.5;
    samples.append(sampleGradientRatio(curve, t));
  }
  return samples;
}

QString serializeGradientCurve(const QVariantList &anchors)
{
  return fromStd(Slic3r::serialize_gradient_curve(curveFromAnchors(anchors)));
}

QVariantList parseGradientCurveAnchors(const QString &text)
{
  QVariantList out;
  const Slic3r::GradientCurve curve = Slic3r::parse_gradient_curve(toStd(text));
  for (const Slic3r::GradientAnchor &a : curve.points)
  {
    QVariantMap map;
    map.insert(QStringLiteral("x"), a.x);
    map.insert(QStringLiteral("y"), a.y);
    if (std::isfinite(a.m_in))
      map.insert(QStringLiteral("mIn"), a.m_in);
    if (std::isfinite(a.m_out))
      map.insert(QStringLiteral("mOut"), a.m_out);
    out.append(map);
  }
  return out;
}

QString serializeCurveIfCustom(int gradientDirection, int componentCount,
                               const QVariantList &anchors)
{
  if (!(componentCount == 2 && !anchors.isEmpty()))
    return QString();

  const double y0 = (gradientDirection == 0) ? Slic3r::kGradientMaxRatio
                                             : Slic3r::kGradientMinRatio;
  const double y1 = (gradientDirection == 0) ? Slic3r::kGradientMinRatio
                                             : Slic3r::kGradientMaxRatio;
  const double eps = 1e-4;
  if (anchors.size() == 2)
  {
    const QVariantMap a0 = anchors.at(0).toMap();
    const QVariantMap a1 = anchors.at(1).toMap();
    const bool isDefault = std::abs(a0.value(QStringLiteral("x")).toDouble() - 0.0) < eps
        && std::abs(a1.value(QStringLiteral("x")).toDouble() - 1.0) < eps
        && std::abs(a0.value(QStringLiteral("y")).toDouble() - y0) < eps
        && std::abs(a1.value(QStringLiteral("y")).toDouble() - y1) < eps
        && !a0.contains(QStringLiteral("mIn")) && !a0.contains(QStringLiteral("mOut"))
        && !a1.contains(QStringLiteral("mIn")) && !a1.contains(QStringLiteral("mOut"));
    if (isDefault)
      return QString();
  }
  return serializeGradientCurve(anchors);
}

QVariantMap validateMixedFilamentParams(const QVariantList &isMixed,
                                        const QStringList &components,
                                        const QStringList &ratios,
                                        const QVariantList &gradient,
                                        const QStringList &gradientRange,
                                        const QStringList &gradientCurve)
{
  std::vector<unsigned char> isMixedVec;
  isMixedVec.reserve(size_t(isMixed.size()));
  for (const QVariant &v : isMixed)
    isMixedVec.push_back(v.toBool() || v.toString() == QLatin1String("1") ? 1 : 0);
  std::vector<unsigned char> gradientVec;
  gradientVec.reserve(size_t(gradient.size()));
  for (const QVariant &v : gradient)
    gradientVec.push_back(v.toBool() || v.toString() == QLatin1String("1") ? 1 : 0);

  const auto toVec = [](const QStringList &list) {
    std::vector<std::string> out;
    out.reserve(size_t(list.size()));
    for (const QString &s : list)
      out.push_back(toStd(s));
    return out;
  };

  QVariantMap result;
  bool ok = true;
  QVariantMap errors;
  try
  {
    const auto engineErrors = Slic3r::validate_mixed_filament_params(
        isMixedVec, toVec(components), toVec(ratios), gradientVec,
        toVec(gradientRange), toVec(gradientCurve));
    for (const auto &kv : engineErrors)
    {
      ok = false;
      errors.insert(fromStd(kv.first), fromStd(kv.second));
    }
  }
  catch (const std::exception &e)
  {
    ok = false;
    errors.insert(QStringLiteral("filament_is_mixed"),
                  QStringLiteral("validation failed: %1").arg(QString::fromLatin1(e.what())));
  }
  result.insert(QStringLiteral("ok"), ok);
  result.insert(QStringLiteral("errors"), errors);
  return result;
}

int findFixedMixedSlot(const QStringList &isMixedFlags, const QStringList &components,
                       const QStringList &ratios, const QList<int> &components1Based,
                       const QList<int> &weightsPercent,
                       const QStringList &gradientFlags)
{
  const QString compStr = MixedFilamentService::formatComponents(components1Based);
  const QString ratioStr = MixedFilamentService::formatRatios(weightsPercent);
  for (int i = 0; i < isMixedFlags.size(); ++i)
  {
    if (!flagAt(isMixedFlags, i))
      continue;
    // A gradient slot never matches (its ratio drifts layer to layer).
    if (flagAt(gradientFlags, i))
      continue;
    if (i < components.size()
        && !components.at(i).isEmpty()
        && components.at(i) == compStr
        && ratios.value(i) == ratioStr)
      return i;
  }
  return -1;
}

QList<int> expandMixedExtruders(const QList<int> &extruders0Based,
                                const QStringList &isMixedFlags,
                                const QStringList &components)
{
  std::vector<unsigned int> ids;
  ids.reserve(size_t(extruders0Based.size()));
  for (int id : extruders0Based)
    if (id >= 0)
      ids.push_back(unsigned(id));
  std::vector<unsigned char> flags;
  flags.reserve(size_t(isMixedFlags.size()));
  for (int i = 0; i < isMixedFlags.size(); ++i)
    flags.push_back(flagAt(isMixedFlags, i) ? 1 : 0);
  std::vector<std::string> comps;
  comps.reserve(size_t(components.size()));
  for (const QString &s : components)
    comps.push_back(toStd(s));

  const auto expanded = Slic3r::expand_mixed_filaments(ids, flags, comps);
  QList<int> out;
  out.reserve(int(expanded.size()));
  for (unsigned int v : expanded)
    out.append(int(v));
  return out;
}

} // namespace OWzx::MixedFilamentService
