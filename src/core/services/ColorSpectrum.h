#pragma once

#include <QColor>
#include <QSpan>

#include <array>
#include <optional>

namespace OWzx::ColorSpectrum
{
// Fractional reflectance [0,1] at 360, 370, ..., 780 nm, inclusive.
using Reflectance = std::array<double, 43>;

struct Lab
{
  double l = 0, a = 0, b = 0;
};

struct Color
{
  QColor rgb;
  Lab lab;             // D65/2 deg, before display clipping or rounding.
  bool clipped = false;
};

Lab toLab(const QColor &rgb);
Color fromLab(Lab lab);
double deltaE00(Lab reference, Lab sample);
bool valid(const Reflectance &spectrum);

// Single-constant Kubelka-Munk, opaque limit and equal scattering.
// Zero weights are allowed for pure endpoint samples. Reject a zero total.
std::optional<Reflectance> mix(QSpan<const Reflectance> spectra, QSpan<const int> weights);

class Observer
{
public:
  // Columns: wavelength (nm), D65, CIE 1931 2-degree x-bar, y-bar, z-bar.
  static std::optional<Observer> fromCsv(const QByteArray &csv);
  Color observe(const Reflectance &spectrum) const;

private:
  Observer() = default;
  Reflectance x_{}, y_{}, z_{};
};
} // namespace OWzx::ColorSpectrum
