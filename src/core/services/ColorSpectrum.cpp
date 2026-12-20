#include "ColorSpectrum.h"

#include <QByteArray>
#include <QList>

#include <algorithm>
#include <cmath>
#include <limits>

namespace OWzx::ColorSpectrum
{
namespace
{
constexpr double whiteX = 0.95047, whiteZ = 1.08883;
constexpr double delta = 6.0 / 29.0;
constexpr double radians = 3.14159265358979323846 / 180.0;

double square(double v) { return v * v; }

Lab xyzToLab(double x, double y, double z)
{
  const auto f = [](double t) {
    return t > delta * delta * delta ? std::cbrt(t) : t / (3 * delta * delta) + 4.0 / 29.0;
  };
  const double fy = f(y);
  return {116 * fy - 16, 500 * (f(x / whiteX) - fy), 200 * (fy - f(z / whiteZ))};
}

Color display(double x, double y, double z, Lab lab)
{
  if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z))
    return {};
  bool clipped = false;
  const auto channel = [&](double linear) {
    clipped |= linear < -1e-6 || linear > 1.000001;
    linear = std::clamp(linear, 0.0, 1.0);
    const double srgb = linear <= 0.0031308 ? 12.92 * linear
                                           : 1.055 * std::pow(linear, 1.0 / 2.4) - 0.055;
    return int(std::lround(255 * srgb));
  };
  const int red = channel(3.2404542 * x - 1.5371385 * y - 0.4985314 * z);
  const int green = channel(-0.9692660 * x + 1.8760108 * y + 0.0415560 * z);
  const int blue = channel(0.0556434 * x - 0.2040259 * y + 1.0572252 * z);
  return {QColor(red, green, blue), lab, clipped};
}
} // namespace

Lab toLab(const QColor &rgb)
{
  const auto linear = [](int channel) {
    const double v = channel / 255.0;
    return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
  };
  const double r = linear(rgb.red()), g = linear(rgb.green()), b = linear(rgb.blue());
  return xyzToLab(0.4124564 * r + 0.3575761 * g + 0.1804375 * b,
                  0.2126729 * r + 0.7151522 * g + 0.0721750 * b,
                  0.0193339 * r + 0.1191920 * g + 0.9503041 * b);
}

Color fromLab(Lab lab)
{
  const auto inverse = [](double v) {
    return v > delta ? v * v * v : 3 * delta * delta * (v - 4.0 / 29.0);
  };
  const double fy = (lab.l + 16) / 116;
  return display(whiteX * inverse(fy + lab.a / 500), inverse(fy),
                 whiteZ * inverse(fy - lab.b / 200), lab);
}

// CIEDE2000 with kL = kC = kH = 1. Work in degrees to make the hue
// discontinuities explicit. Keep the Lab inputs unquantized for calibration.
double deltaE00(Lab reference, Lab sample)
{
  const auto chromaFactor = [](double c) {
    const double p = std::pow(c, 7);
    return std::sqrt(p / (p + 6103515625.0)); // 25^7
  };
  const auto hue = [](double a, double b) {
    const double h = std::atan2(b, a) / radians;
    return h < 0 ? h + 360 : h;
  };
  const double meanC = (std::hypot(reference.a, reference.b) + std::hypot(sample.a, sample.b)) / 2;
  const double scale = 1 + 0.5 * (1 - chromaFactor(meanC));
  const double a1 = scale * reference.a, a2 = scale * sample.a;
  const double c1 = std::hypot(a1, reference.b), c2 = std::hypot(a2, sample.b);
  const double h1 = hue(a1, reference.b), h2 = hue(a2, sample.b);
  const double c = (c1 + c2) / 2;
  double dh = h2 - h1;
  double h = (h1 + h2) / 2;
  if (c1 == 0 || c2 == 0)
  {
    dh = 0;
    h = h1 + h2;
  }
  else if (std::abs(dh) > 180 + 1e-12)
  {
    dh += dh > 0 ? -360 : 360;
    h += h < 180 ? 180 : -180;
  }
  const double t = 1 - 0.17 * std::cos((h - 30) * radians) + 0.24 * std::cos(2 * h * radians)
      + 0.32 * std::cos((3 * h + 6) * radians) - 0.20 * std::cos((4 * h - 63) * radians);
  const double rotation = -2 * chromaFactor(c)
      * std::sin(60 * radians * std::exp(-square((h - 275) / 25)));
  const double offset = square((reference.l + sample.l) / 2 - 50);
  const double dl = (sample.l - reference.l) / (1 + 0.015 * offset / std::sqrt(20 + offset));
  const double dc = (c2 - c1) / (1 + 0.045 * c);
  const double dH = 2 * std::sqrt(c1 * c2) * std::sin(dh * radians / 2) / (1 + 0.015 * c * t);
  return std::sqrt(square(dl) + square(dc) + square(dH) + rotation * dc * dH);
}

bool valid(const Reflectance &spectrum)
{
  return std::all_of(spectrum.begin(), spectrum.end(), [](double r) { return r >= 0 && r <= 1; });
}

std::optional<Reflectance> mix(QSpan<const Reflectance> spectra, QSpan<const int> weights)
{
  if (spectra.size() != weights.size())
    return std::nullopt;
  Reflectance ks{};
  double total = 0;
  for (qsizetype i = 0; i < spectra.size(); ++i)
  {
    if (weights[i] < 0 || !valid(spectra[i]))
      return std::nullopt;
    if (!weights[i])
      continue;
    total += weights[i];
    for (size_t j = 0; j < ks.size(); ++j)
    {
      const double r = spectra[i][j];
      // A zero reflectance has infinite K/S. Its inverse is exactly zero.
      ks[j] += r == 0 ? std::numeric_limits<double>::infinity()
                      : weights[i] * square(1 - r) / (2 * r);
    }
  }
  if (!total)
    return std::nullopt;
  for (double &k : ks)
  {
    k /= total;
    // Rationalized inverse avoids subtracting nearly equal values for dark pigments.
    k = 1 / (1 + k + std::sqrt(k * (k + 2)));
  }
  return ks;
}

std::optional<Observer> Observer::fromCsv(const QByteArray &csv)
{
  const auto rows = csv.trimmed().split('\n');
  Observer observer;
  if (size_t(rows.size()) != observer.x_.size())
    return std::nullopt;
  double sumY = 0;
  for (qsizetype i = 0; i < rows.size(); ++i)
  {
    const auto cols = rows[i].split(',');
    if (cols.size() != 5 || cols[0].toInt() != 360 + i * 10)
      return std::nullopt;
    double values[4];
    for (int j = 0; j < 4; ++j)
    {
      bool ok = false;
      values[j] = cols[j + 1].toDouble(&ok);
      if (!ok || !std::isfinite(values[j]) || values[j] < 0)
        return std::nullopt;
    }
    observer.x_[i] = values[0] * values[1];
    observer.y_[i] = values[0] * values[2];
    observer.z_[i] = values[0] * values[3];
    sumY += observer.y_[i];
  }
  if (!(sumY > 0) || !std::isfinite(sumY))
    return std::nullopt;
  for (auto *weights : {&observer.x_, &observer.y_, &observer.z_})
    for (double &value : *weights)
    {
      value /= sumY;
      if (!std::isfinite(value))
        return std::nullopt;
    }
  return observer;
}

Color Observer::observe(const Reflectance &spectrum) const
{
  if (!valid(spectrum))
    return {};
  double x = 0, y = 0, z = 0;
  for (size_t i = 0; i < spectrum.size(); ++i)
  {
    x += x_[i] * spectrum[i];
    y += y_[i] * spectrum[i];
    z += z_[i] * spectrum[i];
  }
  return display(x, y, z, xyzToLab(x, y, z));
}
} // namespace OWzx::ColorSpectrum
