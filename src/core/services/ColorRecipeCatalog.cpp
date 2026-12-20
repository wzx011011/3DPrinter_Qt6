#include "ColorRecipe_p.h"

#include "core/util/RuntimeResources.h"

#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>

namespace OWzx::ColorRecipe
{
namespace
{
// Reviewed, fixed-version reference data. Pin the contents as well as the
// schema: even a syntactically valid change to a ratio or label matters.
// Normalize checkout line endings before checking the published artifacts.
QByteArray readAsset(const QDir &dir, const QString &name, const char *sha256,
                     Error missing, Error invalid, Error &status)
{
  QFile file(dir.filePath(name));
  if (!file.open(QIODevice::ReadOnly))
  {
    status = missing;
    return {};
  }
  QByteArray bytes = file.read(512 * 1024);
  bytes.replace("\r\n", "\n");
  if (file.error() != QFile::NoError || !file.atEnd()
      || QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex() != sha256)
  {
    status = invalid;
    return {};
  }
  return bytes;
}

Mode parseMode(const QJsonObject &row)
{
  const auto name = row.value(QStringLiteral("mode")).toString();
  if (name == QLatin1String("CMYW"))
    return Mode::CMYW;
  if (name == QLatin1String("RYBW"))
    return Mode::RYBW;
  return Mode::Project;
}

void loadRecipes(detail::Tables &tables, const QDir &dir)
{
  const auto bytes = readAsset(dir, QStringLiteral("standard_color_recipes.json"),
      "bb46bea567d4ce4f58a101901eed4369b70c93f23e70118c85e945a979c5965f",
      Error::MissingRecipes, Error::InvalidRecipes, tables.recipes);
  if (bytes.isEmpty())
    return;
  const auto entries = QJsonDocument::fromJson(bytes).object().value(QStringLiteral("entries")).toArray();
  if (entries.size() != 516)
  {
    tables.recipes = Error::InvalidRecipes;
    return;
  }
  for (const auto &value : entries)
  {
    const auto row = value.toObject();
    const Mode mode = parseMode(row);
    const auto parts = row.value(QStringLiteral("components")).toArray();
    const auto ratios = row.value(QStringLiteral("ratios")).toArray();
    const auto lab = row.value(QStringLiteral("measured_lab")).toArray();
    const auto source = row.value(QStringLiteral("source")).toString();
    if (mode == Mode::Project || row.value(QStringLiteral("material")).toString() != QLatin1String("PLA Basic")
        || (parts.size() != 2 && parts.size() != 3) || ratios.size() != parts.size() || lab.size() != 3
        || (source != QLatin1String("measured") && source != QLatin1String("interpolated")))
    {
      tables.recipes = Error::InvalidRecipes;
      return;
    }
    auto &palette = tables.pla[mode];
    std::array<std::pair<QRgb, int>, 3> pairs{};
    for (int i = 0; i < parts.size(); ++i)
    {
      const auto part = parts[i].toObject();
      const QColor rgb = QColor::fromString(part.value(QStringLiteral("rgb")).toString());
      pairs[i] = {rgb.rgb(), ratios[i].toInt()};
      if (std::none_of(palette.cbegin(), palette.cend(),
                       [&](const auto &base) { return base.part.color == rgb; }))
        palette.append(detail::Base{{{}, rgb, part.value(QStringLiteral("key")).toString(), {}}, {}});
    }
    std::sort(pairs.begin(), pairs.begin() + parts.size());
    detail::Colors colors{};
    detail::Anchor anchor{};
    for (int i = 0; i < parts.size(); ++i)
    {
      colors[i] = pairs[i].first;
      anchor.percent[i] = pairs[i].second;
    }
    auto &prediction = anchor.prediction;
    prediction.source = source == QLatin1String("measured") ? Source::Measured : Source::Interpolated;
    prediction.color = ColorSpectrum::fromLab({lab[0].toDouble(), lab[1].toDouble(), lab[2].toDouble()});
    prediction.color.rgb = QColor::fromString(row.value(QStringLiteral("measured_rgb")).toString());
    tables.anchors[{mode, colors}].append(anchor);
  }
}

void loadSpectra(detail::Tables &tables, const QDir &dir)
{
  const auto csv = readAsset(dir, QStringLiteral("cie_d65_1931_2deg.csv"),
      "8675e092221dad9dad9ad25a52002312c6cead6b1e1e65ad3c5113a7b520e31f",
      Error::MissingObserver, Error::InvalidObserver, tables.observerStatus);
  if (!csv.isEmpty())
  {
    tables.observer = ColorSpectrum::Observer::fromCsv(csv);
    if (!tables.observer)
      tables.observerStatus = Error::InvalidObserver;
  }
  const auto bytes = readAsset(dir, QStringLiteral("base_color_spectra.json"),
      "3dcb36fd474bf0c66e602525ef4ae223f09d05e7c8809a5cc8f21e2fa5da8282",
      Error::MissingSpectra, Error::InvalidSpectra, tables.spectra);
  if (bytes.isEmpty())
    return;
  const auto entries = QJsonDocument::fromJson(bytes).object().value(QStringLiteral("entries")).toArray();
  if (entries.size() != 8)
  {
    tables.spectra = Error::InvalidSpectra;
    return;
  }
  for (const auto &value : entries)
  {
    const auto row = value.toObject();
    Component part;
    part.color = QColor::fromString(row.value(QStringLiteral("official_hex")).toString());
    part.baseColor = row.value(QStringLiteral("base_color")).toString();
    part.productId = row.value(QStringLiteral("filament_id")).toString();
    const auto samples = row.value(QStringLiteral("spectrum")).toArray();
    ColorSpectrum::Reflectance spectrum{};
    const Mode mode = parseMode(row);
    if (mode == Mode::Project || row.value(QStringLiteral("material")).toString() != QLatin1String("Hyper PLA")
        || size_t(samples.size()) != spectrum.size())
    {
      tables.spectra = Error::InvalidSpectra;
      tables.hyper.clear();
      return;
    }
    for (size_t i = 0; i < spectrum.size(); ++i)
      spectrum[i] = samples.at(int(i)).toDouble(-1) / 100;
    if (!ColorSpectrum::valid(spectrum)
        || (tables.observer && tables.observer->observe(spectrum).rgb != part.color))
    {
      tables.spectra = Error::InvalidSpectra;
      tables.hyper.clear();
      return;
    }
    tables.hyper[mode].append(detail::Base{part, spectrum});
  }
}
} // namespace

Catalog Catalog::load()
{
  return load(runtimeResources());
}

Catalog Catalog::load(const QDir &resourceRoot)
{
  const QDir dir(resourceRoot.filePath(QStringLiteral("filament_mixing")));
  auto tables = std::make_shared<detail::Tables>();
  loadRecipes(*tables, dir);
  loadSpectra(*tables, dir);
  return Catalog(std::move(tables));
}

namespace detail
{
QString materialKey(const QString &material)
{
  const auto key = material.simplified().toUpper();
  return key == QLatin1String("PLA BASIC") ? QStringLiteral("PLA") : key;
}

Error Tables::paletteStatus(Mode mode, const QString &material) const
{
  if (mode != Mode::CMYW && mode != Mode::RYBW)
    return Error::InvalidInput;
  if (material == QLatin1String("PLA"))
    return recipes;
  if (material == QLatin1String("HYPER PLA"))
    return spectra == Error::None ? observerStatus : spectra;
  return Error::UnsupportedMaterial;
}

const QList<Base> &Tables::palette(Mode mode, const QString &material) const
{
  return material == QLatin1String("PLA") ? pla.at(mode) : hyper.at(mode);
}

bool matches(const Component &part, const Filament &filament)
{
  return part.color.rgb() == filament.color.rgb()
      && (part.productId.isEmpty() || filament.productId.isEmpty() || filament.productId == part.productId);
}

Roll projectRoll(const Tables &tables, const Filament &filament)
{
  Component part{filament.id, filament.color, {}, filament.productId};
  if (filament.spectrum)
    return {part, &*filament.spectrum};
  if (materialKey(filament.material) == QLatin1String("HYPER PLA"))
  {
    for (const auto &palette : tables.hyper)
      for (const auto &base : palette.second)
        if (matches(base.part, filament))
          return {part, &*base.spectrum, true};
  }
  return {part};
}
} // namespace detail
} // namespace OWzx::ColorRecipe
