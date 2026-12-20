#pragma once

#include "ColorRecipe.h"

#include <map>
#include <utility>

namespace OWzx::ColorRecipe::detail
{
using Ratios = std::array<int, 3>;
using Colors = std::array<QRgb, 3>;

struct Anchor
{
  Ratios percent;
  Prediction prediction;
};

struct Base
{
  Component part;
  std::optional<ColorSpectrum::Reflectance> spectrum;
};

struct Tables
{
  Error recipes = Error::None;
  Error spectra = Error::None;
  Error observerStatus = Error::None;
  std::optional<ColorSpectrum::Observer> observer;
  std::map<Mode, QList<Base>> pla;
  std::map<Mode, QList<Base>> hyper;
  std::map<std::pair<Mode, Colors>, QList<Anchor>> anchors;

  Error paletteStatus(Mode mode, const QString &material) const;
  const QList<Base> &palette(Mode mode, const QString &material) const;
};

struct Roll
{
  Component part;
  const ColorSpectrum::Reflectance *spectrum = nullptr;
  bool reference = false;
};

struct Model
{
  Error error = Error::None;
  QList<QColor> colors;
  QList<ColorSpectrum::Reflectance> spectra;
  bool reference = false;
  const ColorSpectrum::Observer *observer = nullptr;
  const QList<Anchor> *anchors = nullptr;
  std::array<int, 3> order{0, 1, 2};

  Prediction evaluate(const Ratios &percent) const;
};

QString materialKey(const QString &material);
bool matches(const Component &part, const Filament &filament);
Roll projectRoll(const Tables &tables, const Filament &filament);
Model prepare(const Tables &tables, Mode mode, const QString &material,
              QSpan<const Roll> rolls, bool requireSpectrum);
} // namespace OWzx::ColorRecipe::detail
