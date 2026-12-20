#include <libslic3r/FilamentMixer.hpp>

#include "core/services/ColorRecipe.h"
#include "core/services/MixedFilamentService.h"
#include "core/util/RuntimeResources.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <algorithm>
#include <cmath>
#include <limits>

using namespace OWzx::ColorRecipe;
namespace Spectrum = OWzx::ColorSpectrum;

namespace
{
Filament roll(const QString &id, const QString &hex, const QString &material = QStringLiteral("PLA"))
{
  return {id, QColor::fromString(hex), material};
}

Request request(Mode mode, const QString &hex, const QString &material = QStringLiteral("PLA"))
{
  Request req;
  req.mode = mode;
  req.target = QColor::fromString(hex);
  req.material = material;
  return req;
}

QMap<QString, int> byRole(const Candidate &candidate)
{
  QMap<QString, int> result;
  for (const auto &part : candidate.components)
    result.insert(part.baseColor, part.percent);
  return result;
}

QDir resourceRoot()
{
  // Test-only explicit root for checking an isolated installed copy.
  const auto root = qEnvironmentVariable("OWZX_TEST_MIXING_RESOURCES");
  return root.isEmpty() ? OWzx::runtimeResources() : QDir(root);
}

QString asset(const QString &name)
{
  return resourceRoot().filePath(QStringLiteral("filament_mixing/") + name);
}
} // namespace

class ColorRecipeTests : public QObject
{
  Q_OBJECT

private slots:
  void deployedCatalog();
  void ciede2000();
  void opaqueReflectance();
  void referenceEndpoints();
  void referenceRowsRetainProvenance();
  void paletteIdentityAndInterpolation();
  void inverseWithMissingRolls();
  void missingExactBase_data();
  void missingExactBase();
  void constrainedTableTriples_data();
  void constrainedTableTriples();
  void spectralInverseAndGamut();
  void actualSpectraAndIdentityMismatch();
  void noMaterialFallbackOrVirtualSlots();
  void orderedSearchAndProcessLimits();
  void failureAndReload();
  void backgroundAndCancellation();
  void rc07NonFiniteMixedInputs();
};

void ColorRecipeTests::deployedCatalog()
{
  // Run alone in a fresh process, with no SliceService or AI initialization.
  const auto catalog = Catalog::load(resourceRoot());
  auto result = catalog.recommend(request(Mode::CMYW, "#746BA8"));
  QCOMPARE(result.error, Error::None);
  QCOMPARE(result.evaluated, 258);
  QCOMPARE(result.candidates.size(), 10);
  const auto &best = result.candidates.first();
  QCOMPARE(best.prediction.source, Source::Measured);
  QCOMPARE(best.prediction.color.rgb, QColor(0x74, 0x6B, 0xA8));
  QCOMPARE(byRole(best), (QMap<QString, int>{{"Cyan", 50}, {"Magenta", 50}}));
  QVERIFY(std::abs(best.deltaE00 - 0.1610873430) < 1e-6);

  result = catalog.recommend(request(Mode::RYBW, "#58574D", "Hyper PLA"));
  QCOMPARE(result.error, Error::None);
  QCOMPARE(result.candidates.size(), 10);
  const auto &spectral = result.candidates.first();
  QCOMPARE(spectral.prediction.source, Source::Spectral);
  QVERIFY(spectral.prediction.usesReferenceSpectrum);
  QCOMPARE(byRole(spectral), (QMap<QString, int>{{"Red", 30}, {"Yellow", 25}, {"Blue", 45}}));
  QVERIFY(std::abs(spectral.deltaE00 - 0.3984081281) < 1e-6);
}

void ColorRecipeTests::ciede2000()
{
  // Sharma, Wu and Dalal supplementary pairs 1, 7, 10, 11, 15, 17.
  // https://www.hajim.rochester.edu/ece/sites/gsharma/ciede2000/
  struct Pair { Spectrum::Lab a, b; double expected; };
  const Pair pairs[] = {
      {{50, 2.6772, -79.7751}, {50, 0, -82.7485}, 2.0425},
      {{50, 0, 0}, {50, -1, 2}, 2.3669},
      {{50, 2.49, -0.001}, {50, -2.49, 0.001}, 7.1792},
      {{50, 2.49, -0.001}, {50, -2.49, 0.0011}, 7.2195},
      {{50, -0.001, 2.49}, {50, 0.0011, -2.49}, 4.7461},
      {{50, 2.5, 0}, {73, 25, -18}, 27.1492},
  };
  for (const auto &pair : pairs)
  {
    QVERIFY(std::abs(Spectrum::deltaE00(pair.a, pair.b) - pair.expected) < 0.00005);
    QVERIFY(std::abs(Spectrum::deltaE00(pair.b, pair.a) - pair.expected) < 0.00005);
    QCOMPARE(Spectrum::deltaE00(pair.a, pair.a), 0.0);
  }
  const auto red = Spectrum::toLab(Qt::red);
  QVERIFY(std::abs(red.l - 53.2408) < 0.0001);
  QVERIFY(std::abs(red.a - 80.0925) < 0.0001);
  QCOMPARE(Spectrum::fromLab(red).rgb, QColor(Qt::red));
}

void ColorRecipeTests::opaqueReflectance()
{
  std::array<Spectrum::Reflectance, 2> spectra;
  spectra[0].fill(0.5);
  spectra[1].fill(1.0);
  spectra[0][0] = 0;
  const auto result = Spectrum::mix(spectra, {1, 1});
  QVERIFY(result.has_value());
  QCOMPARE(result->front(), 0.0);
  // One half of K/S = 0.25 and one half of K/S = 0.
  QVERIFY(std::abs(result->at(20) - (9 - std::sqrt(17.0)) / 8) < 1e-12);
  const auto endpoint = Spectrum::mix(spectra, {0, 100});
  QVERIFY(endpoint && *endpoint == spectra[1]);
  QVERIFY(!Spectrum::mix(spectra, {0, 0}));
  QVERIFY(!Spectrum::mix(spectra, {-1, 101}));
  QVERIFY(!Spectrum::mix(spectra, {1}));
  spectra[1][10] = std::numeric_limits<double>::quiet_NaN();
  QVERIFY(!Spectrum::mix(spectra, {1, 1}));
}

void ColorRecipeTests::referenceEndpoints()
{
  QFile weights(asset("cie_d65_1931_2deg.csv"));
  QVERIFY(weights.open(QIODevice::ReadOnly));
  const auto observer = Spectrum::Observer::fromCsv(weights.readAll());
  QVERIFY(observer.has_value());
  QVERIFY(!Spectrum::Observer::fromCsv("360,1,2,3,4"));
  QFile data(asset("base_color_spectra.json"));
  QVERIFY(data.open(QIODevice::ReadOnly));
  const auto entries = QJsonDocument::fromJson(data.readAll()).object()[QStringLiteral("entries")].toArray();
  QCOMPARE(entries.size(), 8);
  QSet<QString> codes;
  for (const auto &entry : entries)
  {
    const auto samples = entry[QStringLiteral("spectrum")].toArray();
    QCOMPARE(samples.size(), 43);
    Spectrum::Reflectance spectrum;
    for (int i = 0; i < samples.size(); ++i)
      spectrum[i] = samples.at(i).toDouble() / 100;
    const auto color = observer->observe(spectrum);
    QCOMPARE(color.rgb, QColor::fromString(entry[QStringLiteral("official_hex")].toString()));
    codes.insert(entry[QStringLiteral("filament_id")].toString());
    const auto role = entry[QStringLiteral("base_color")].toString();
    if (role == "Blue" || role == "Cyan")
    {
      QCOMPARE(entry[QStringLiteral("filament_id")].toString(), QStringLiteral("3301010341"));
      QVERIFY(color.clipped);
      QVERIFY(std::abs(color.lab.b + 47.0582508811) < 1e-8);
    }
  }
  QCOMPARE(codes.size(), 5);
}

void ColorRecipeTests::referenceRowsRetainProvenance()
{
  QFile file(asset("standard_color_recipes.json"));
  QVERIFY(file.open(QIODevice::ReadOnly));
  const auto entries = QJsonDocument::fromJson(file.readAll()).object()[QStringLiteral("entries")].toArray();
  const auto catalog = Catalog::load(resourceRoot());
  int measured = 0, interpolated = 0;
  for (const auto &row : entries)
  {
    const auto mode = row[QStringLiteral("mode")].toString() == "CMYW" ? Mode::CMYW : Mode::RYBW;
    QList<Filament> items;
    QList<int> weights;
    for (const auto &item : row[QStringLiteral("components")].toArray())
      items.prepend(roll(item[QStringLiteral("key")].toString(), item[QStringLiteral("rgb")].toString(),
                         row[QStringLiteral("material")].toString()));
    for (const auto &ratio : row[QStringLiteral("ratios")].toArray())
      weights.prepend(ratio.toInt());
    const auto predicted = catalog.predict(mode, items, weights);
    QCOMPARE(predicted.error, Error::None);
    QCOMPARE(predicted.color.rgb, QColor::fromString(row[QStringLiteral("measured_rgb")].toString()));
    QCOMPARE(predicted.color.lab.l, row[QStringLiteral("measured_lab")].toArray()[0].toDouble());
    if (predicted.source == Source::Measured)
    {
      QCOMPARE(row[QStringLiteral("source")].toString(), QStringLiteral("measured"));
      ++measured;
    }
    else
    {
      QCOMPARE(predicted.source, Source::Interpolated);
      QCOMPARE(row[QStringLiteral("source")].toString(), QStringLiteral("interpolated"));
      ++interpolated;
    }
  }
  QCOMPARE(measured, 486);
  QCOMPARE(interpolated, 30);
}

void ColorRecipeTests::paletteIdentityAndInterpolation()
{
  const auto catalog = Catalog::load(resourceRoot());
  const QList<Filament> yw{roll("y", "#F4EE2A"), roll("w", "#FFFFFF")};
  QCOMPARE(catalog.predict(Mode::CMYW, yw, {50, 50}).color.rgb, QColor(0xE5, 0xDC, 0x42));
  QCOMPARE(catalog.predict(Mode::RYBW, yw, {50, 50}).color.rgb, QColor(0xE1, 0xDA, 0x52));
  QCOMPARE(catalog.predict(Mode::Project, yw, {50, 50}).color.rgb, QColor(0xE5, 0xDC, 0x42));
  const auto cyan = roll("c", "#0086D6"), magenta = roll("m", "#EC008C");
  const auto result = catalog.predict(Mode::CMYW, {magenta, cyan}, {78, 22});
  QCOMPARE(result.source, Source::Interpolated);
  QVERIFY(std::abs(result.color.lab.l - 48.164) < 1e-9);
  QVERIFY(std::abs(result.color.lab.a - 33.566) < 1e-9);
  const auto trio = catalog.predict(Mode::CMYW, {yw.last(), magenta, cyan}, {51, 27, 22});
  QCOMPARE(trio.source, Source::Interpolated);
  // Squared distances to C/M anchors (20,25), (20,30), (25,25) are 8,13,13.
  QVERIFY(std::abs(trio.color.lab.l - 57.8077241379) < 1e-8);
  QVERIFY(std::abs(trio.color.lab.a - 18.9777586207) < 1e-8);
  QVERIFY(std::abs(trio.color.lab.b + 28.1417931034) < 1e-8);
  QCOMPARE(catalog.predict(Mode::CMYW, {cyan, magenta}, {10, 90}).source, Source::Pigment);
  QCOMPARE(catalog.predict(Mode::RYBW, {cyan, magenta}, {50, 50}).error, Error::InvalidInput);
  QCOMPARE(catalog.predict(Mode::Project, {cyan, cyan}, {50, 50}).error, Error::InvalidInput);
  QCOMPARE(catalog.predict(Mode::Project, yw, {50, 51}).error, Error::InvalidInput);
}

void ColorRecipeTests::inverseWithMissingRolls()
{
  const auto catalog = Catalog::load(resourceRoot());
  auto req = request(Mode::CMYW, "#9484BD");
  req.filaments = {roll("c", "#0086D6", "PLA Basic"), roll("m", "#EC008C"),
                   roll("wrong", "#FFFFFF", "PETG"), roll("w", "#FFFFFF")};
  req.filaments.last().available = false;
  auto result = catalog.recommend(req);
  QCOMPARE(result.error, Error::None);
  const auto &best = result.candidates.front();
  QCOMPARE(best.prediction.source, Source::Interpolated);
  QCOMPARE(byRole(best), (QMap<QString, int>{{"Cyan", 20}, {"Magenta", 25}, {"White", 55}}));
  QVERIFY(best.withinTolerance && !best.ready() && !best.reachable());
  QCOMPARE(best.components[0].id, QStringLiteral("c"));
  QCOMPARE(best.components[1].id, QStringLiteral("m"));
  QVERIFY(best.components[2].missing());
  req.availableOnly = true;
  result = catalog.recommend(req);
  QCOMPARE(result.candidates.size(), 1);
  QVERIFY(result.candidates.first().ready());
  QVERIFY(!result.candidates.first().withinTolerance);
  req.filaments.last().available = true;
  result = catalog.recommend(req);
  QCOMPARE(result.error, Error::None);
  QVERIFY(result.candidates.first().reachable());
  QCOMPARE(result.candidates.first().components[2].id, QStringLiteral("w"));
}

void ColorRecipeTests::missingExactBase_data()
{
  QTest::addColumn<QString>("material");
  QTest::addColumn<QString>("cyan");
  QTest::addColumn<QString>("magenta");
  QTest::addColumn<QString>("white");
  QTest::addColumn<int>("magentaPercent");
  QTest::addColumn<QString>("swatch");
  QTest::addColumn<double>("whiteGap");
  QTest::addColumn<double>("mixGap");
  // Cyan is first in the PLA palette but last in the Hyper PLA data.
  QTest::newRow("pla") << QStringLiteral("PLA") << QStringLiteral("#0086D6")
                       << QStringLiteral("#EC008C") << QStringLiteral("#FFFFFF")
                       << 25 << QStringLiteral("#D881B9") << 40.3926988722 << 40.7549886044;
  QTest::newRow("hyper") << QStringLiteral("Hyper PLA") << QStringLiteral("#007AC1")
                         << QStringLiteral("#984363") << QStringLiteral("#D8DBD7")
                         << 14 << QStringLiteral("#C78EA6") << 38.7996397230 << 38.0933300949;
}

void ColorRecipeTests::missingExactBase()
{
  QFETCH(QString, material);
  QFETCH(QString, cyan);
  QFETCH(QString, magenta);
  QFETCH(QString, white);
  QFETCH(int, magentaPercent);
  QFETCH(QString, swatch);
  QFETCH(double, whiteGap);
  QFETCH(double, mixGap);
  const auto catalog = Catalog::load(resourceRoot());
  auto req = request(Mode::CMYW, cyan, material);
  req.requireSpectrum = material == "Hyper PLA";
  req.filaments = {roll("m", magenta, material), roll("w", white, material)};
  for (int order = 0; order < 2; ++order)
  {
    for (bool onlyInstalled : {false, true})
    {
      req.availableOnly = onlyInstalled;
      const auto result = catalog.recommend(req);
      QCOMPARE(result.error, Error::None);
      QCOMPARE(result.candidates.size(), onlyInstalled ? 1 : 2);
      QVERIFY(result.nearestSingle && result.nearestSingle->ready());
      QCOMPARE(result.nearestSingle->components.first().id, QStringLiteral("w"));
      QVERIFY(std::abs(result.nearestSingle->deltaE00 - whiteGap) < 1e-6);
      if (!onlyInstalled)
      {
        const auto &exact = result.candidates.first();
        QCOMPARE(exact.prediction.source, Source::Single);
        QCOMPARE(byRole(exact), (QMap<QString, int>{{"Cyan", 100}}));
        QCOMPARE(exact.deltaE00, 0.0);
        QVERIFY(exact.withinTolerance && !exact.ready() && !exact.reachable());
        QVERIFY(exact.components.first().missing());
      }
      const auto &mix = result.candidates.last();
      QVERIFY(mix.ready() && !mix.withinTolerance);
      QCOMPARE(mix.prediction.source, req.requireSpectrum ? Source::Spectral : Source::Measured);
      QCOMPARE(mix.prediction.color.rgb, QColor::fromString(swatch));
      QVERIFY(std::abs(mix.deltaE00 - mixGap) < 1e-6);
      QCOMPARE(byRole(mix), (QMap<QString, int>{{"Magenta", magentaPercent}, {"White", 100 - magentaPercent}}));
      for (const auto &part : mix.components)
        QCOMPARE(part.id, part.baseColor == "White" ? QStringLiteral("w") : QStringLiteral("m"));
    }
    std::reverse(req.filaments.begin(), req.filaments.end());
  }

  for (bool onlyInstalled : {false, true})
  {
    req.availableOnly = onlyInstalled;
    req.maxComponents = 1;
    const auto one = catalog.recommend(req);
    QCOMPARE(one.error, Error::None);
    QCOMPARE(one.evaluated, 0);
    QCOMPARE(one.candidates.size(), 1);
    QCOMPARE(one.candidates.first().ready(), onlyInstalled);
    QCOMPARE(one.candidates.first().components.first().baseColor,
             onlyInstalled ? QStringLiteral("White") : QStringLiteral("Cyan"));
    QVERIFY(one.nearestSingle && one.nearestSingle->components.first().id == "w");
    req.maxComponents = 3;
    req.minPercent = 51;
    const auto constrained = catalog.recommend(req);
    QCOMPARE(constrained.error, onlyInstalled ? Error::NoFeasibleRecipe : Error::None);
    QCOMPARE(constrained.evaluated, 0);
    QCOMPARE(constrained.candidates.size(), onlyInstalled ? 0 : 1);
    QVERIFY(constrained.nearestSingle && constrained.nearestSingle->components.first().id == "w");
    req.minPercent = 10;
    auto empty = req;
    empty.filaments.clear();
    const auto absent = catalog.recommend(empty);
    QCOMPARE(absent.error, onlyInstalled ? Error::InsufficientFilaments : Error::None);
    QVERIFY(!absent.nearestSingle);
    QCOMPARE(absent.candidates.size(), onlyInstalled ? 0 : 1);
    QCOMPARE(absent.evaluated, 0);
    empty.filaments.append(roll("m", magenta, material));
    const auto magentaOnly = catalog.recommend(empty);
    QCOMPARE(magentaOnly.error, onlyInstalled ? Error::InsufficientFilaments : Error::None);
    QVERIFY(magentaOnly.nearestSingle && magentaOnly.nearestSingle->components.first().id == "m");
    QCOMPARE(magentaOnly.candidates.size(), onlyInstalled ? 0 : 1);
    QCOMPARE(magentaOnly.evaluated, 0);
    auto loaded = req;
    loaded.filaments.append(roll("c", cyan, material));
    const auto exact = catalog.recommend(loaded);
    QCOMPARE(exact.error, Error::None);
    QCOMPARE(exact.evaluated, 0);
    QCOMPARE(exact.candidates.size(), 1);
    QVERIFY(exact.candidates.first().reachable());
    QCOMPARE(exact.candidates.first().components.first().id, QStringLiteral("c"));
    QVERIFY(exact.nearestSingle && exact.nearestSingle->components.first().id == "c");
  }
}

void ColorRecipeTests::constrainedTableTriples_data()
{
  QTest::addColumn<int>("minimum");
  QTest::addColumn<int>("evaluations");
  QTest::addColumn<double>("tripleGap");
  // Three pair grids plus 6 original or 36/15/3 interpolated triple ratios.
  QTest::newRow("measured") << 30 << 33 << 4.4088976190;
  QTest::newRow("31-percent") << 31 << 57 << 4.5564907008;
  QTest::newRow("32-percent") << 32 << 36 << 4.8377459588;
  QTest::newRow("33-percent") << 33 << 24 << 5.6442582246;
  QTest::newRow("infeasible") << 34 << 21 << 0.0;
}

void ColorRecipeTests::constrainedTableTriples()
{
  QFETCH(int, minimum);
  QFETCH(int, evaluations);
  QFETCH(double, tripleGap);
  const auto catalog = Catalog::load(resourceRoot());
  for (const auto mode : {Mode::CMYW, Mode::Project})
  {
    auto req = request(mode, "#9484BD");
    req.minPercent = minimum;
    req.availableOnly = true;
    req.filaments = {roll("w", "#FFFFFF"), roll("m", "#EC008C"), roll("c", "#0086D6")};
    const auto result = catalog.recommend(req);
    QCOMPARE(result.error, Error::None);
    QCOMPARE(result.evaluated, evaluations);
    QCOMPARE(result.candidates.size(), minimum > 33 ? 3 : 4);
    const auto triple = std::find_if(result.candidates.cbegin(), result.candidates.cend(),
                                     [](const Candidate &c) { return c.components.size() == 3; });
    if (minimum > 33)
    {
      QVERIFY(triple == result.candidates.cend());
      continue;
    }
    QVERIFY(triple != result.candidates.cend());
    QVERIFY(triple->ready());
    QCOMPARE(triple->prediction.source, minimum == 30 ? Source::Measured : Source::Interpolated);
    QVERIFY(std::abs(triple->deltaE00 - tripleGap) < 1e-6);
    QMap<QString, int> weights;
    for (const auto &part : triple->components)
      weights.insert(part.id, part.percent);
    QCOMPARE(weights, (QMap<QString, int>{{"c", minimum}, {"m", minimum}, {"w", 100 - 2 * minimum}}));
    const auto forward = catalog.predict(mode, req.filaments, {100 - 2 * minimum, minimum, minimum});
    QCOMPARE(forward.source, triple->prediction.source);
    QCOMPARE(forward.color.rgb, triple->prediction.color.rgb);
  }
}

void ColorRecipeTests::spectralInverseAndGamut()
{
  // Independent references: D65 * 1931 CMFs sampled from the original CIE
  // 1 nm downloads, direct K/S inverse and Little CMS cmsCIE2000DeltaE.
  const auto catalog = Catalog::load(resourceRoot());
  auto req = request(Mode::CMYW, "#4A675B", "Hyper PLA");
  req.filaments = {roll("c", "#007AC1", req.material), roll("m", "#984363", req.material),
                   roll("y", "#EAD500", req.material)};
  req.requireSpectrum = true;
  const auto result = catalog.recommend(req);
  QCOMPARE(result.error, Error::None);
  QCOMPARE(result.evaluated, 10710);
  const auto &best = result.candidates.first();
  QCOMPARE(best.prediction.source, Source::Spectral);
  QVERIFY(best.reachable());
  QCOMPARE(byRole(best), (QMap<QString, int>{{"Cyan", 45}, {"Magenta", 30}, {"Yellow", 25}}));
  QVERIFY(std::abs(best.deltaE00 - 0.1530801935) < 1e-6);
  const auto forward = catalog.predict(Mode::Project, req.filaments, {45, 30, 25}, true);
  QCOMPARE(forward.error, Error::None);
  QCOMPARE(forward.color.rgb, QColor(0x4A, 0x67, 0x5B));
  QVERIFY(std::abs(forward.color.lab.l - 41.0695055698) < 1e-8);
  QVERIFY(std::abs(forward.color.lab.a + 13.2899816689) < 1e-8);
  QVERIFY(std::abs(forward.color.lab.b - 3.4168469597) < 1e-8);
  req.maxComponents = 2;
  req.target = QColor(0x4E, 0x55, 0x7B);
  const auto pair = catalog.recommend(req);
  QCOMPARE(pair.error, Error::None);
  QCOMPARE(byRole(pair.candidates.first()), (QMap<QString, int>{{"Cyan", 50}, {"Magenta", 50}}));
  req.maxComponents = 3;
  req.target = Qt::green;
  req.filaments.append(roll("w", "#D8DBD7", req.material));
  const auto outside = catalog.recommend(req);
  QCOMPARE(outside.error, Error::None);
  const auto &nearest = outside.candidates.front();
  QVERIFY(nearest.ready() && !nearest.withinTolerance && !nearest.reachable());
  QVERIFY(std::abs(nearest.deltaE00 - 18.6834395224) < 1e-6);
}

void ColorRecipeTests::actualSpectraAndIdentityMismatch()
{
  const auto catalog = Catalog::load(resourceRoot());
  auto req = request(Mode::Project, "#4E557B", "Hyper PLA");
  req.filaments = {roll("c", "#007AC1", req.material), roll("m", "#984363", req.material)};
  req.requireSpectrum = true;
  req.filaments.first().productId = "3301010342";
  QCOMPARE(catalog.recommend(req).error, Error::NoMatchingSpectrum);
  req.mode = Mode::CMYW;
  const auto result = catalog.recommend(req);
  QCOMPARE(result.error, Error::None);
  const auto &best = result.candidates.first();
  QVERIFY(!best.ready());
  for (const auto &part : best.components)
    if (part.baseColor == "Cyan")
    {
      QVERIFY(part.missing());
      QCOMPARE(part.productId, QStringLiteral("3301010341"));
    }
  req.filaments.first().productId = "3301010341";
  req.filaments.first().color = Qt::blue;
  QCOMPARE(catalog.recommend(request(Mode::CMYW, "#0086D6", "PETG")).error,
           Error::UnsupportedMaterial);
  QCOMPARE(catalog.predict(Mode::Project, req.filaments, {50, 50}, true).error, Error::NoMatchingSpectrum);

  // Synthetic neutral samples exercise the user-supplied spectrum path.
  auto a = roll("one", "#BCBCBC", "PETG"), b = roll("two", "#FFFFFF", "PETG");
  a.spectrum.emplace().fill(0.5);
  b.spectrum.emplace().fill(1.0);
  const auto predicted = catalog.predict(Mode::Project, {a, b}, {50, 50}, true);
  QCOMPARE(predicted.source, Source::Spectral);
  QVERIFY(!predicted.usesReferenceSpectrum);
  QVERIFY(std::abs(predicted.color.lab.l - (116 * std::cbrt(0.6096117967977924) - 16)) < 1e-8);
  b.spectrum->front() = 1.1;
  QCOMPARE(catalog.predict(Mode::Project, {a, b}, {50, 50}).error, Error::InvalidSpectra);
}

void ColorRecipeTests::noMaterialFallbackOrVirtualSlots()
{
  using OWzx::MixedFilamentService::recipeMaterial;
  QCOMPARE(recipeMaterial("PLA", "Hyper PLA @K1 SE_CFS-C-all"), QStringLiteral("Hyper PLA"));
  QCOMPARE(recipeMaterial("PLA", "Creality Hyper PLA @Ender-5Max-all"), QStringLiteral("Hyper PLA"));
  QCOMPARE(recipeMaterial("PLA-CF", "Hyper PLA-CF @K1"), QStringLiteral("PLA-CF"));
  QCOMPARE(recipeMaterial("PETG", "Hyper PLA @K1"), QStringLiteral("PETG"));
  QVERIFY(recipeMaterial("", "Hyper PLA @K1").isEmpty());
  const auto catalog = Catalog::load(resourceRoot());
  auto req = request(Mode::Project, "#746BA8", "PETG");
  req.filaments = {roll("a", "#0086D6", "PETG"), roll("b", "#EC008C"), roll("v", "#746BA8", "PETG")};
  req.filaments.last().mixed = true;
  QCOMPARE(catalog.recommend(req).error, Error::InsufficientFilaments);
  QCOMPARE(catalog.predict(Mode::Project, req.filaments.mid(0, 2), {50, 50}).error, Error::UnsupportedMaterial);
  req.filaments[1].material = req.material;
  const auto result = catalog.recommend(req);
  QCOMPARE(result.error, Error::None);
  QCOMPARE(result.candidates.size(), 1);
  QCOMPARE(result.candidates.first().prediction.source, Source::Pigment);
  const auto forward = catalog.predict(Mode::Project, req.filaments.mid(0, 2), {50, 50});
  QCOMPARE(forward.source, Source::Pigment);
  const auto engine = QString::fromStdString(Slic3r::blend_color("#0086D6", "#EC008C", 0.5f));
  QCOMPARE(forward.color.rgb, QColor::fromString(engine));
  QCOMPARE(OWzx::MixedFilamentService::blendMulti({"#0086D6", "#EC008C"}, {50, 50}), engine);
  req.excludedId = "a";
  QCOMPARE(catalog.recommend(req).error, Error::InsufficientFilaments);
  req.filaments.append(roll("z", "#746BA8", "PETG"));
  const auto exact = catalog.recommend(req);
  QCOMPARE(exact.error, Error::None);
  QCOMPARE(exact.evaluated, 0);
  QCOMPARE(exact.candidates.first().prediction.source, Source::Single);
  QCOMPARE(exact.candidates.first().components.first().id, QStringLiteral("z"));
  QCOMPARE(exact.candidates.first().components.first().percent, 100);
}

void ColorRecipeTests::orderedSearchAndProcessLimits()
{
  const auto catalog = Catalog::load(resourceRoot());
  auto req = request(Mode::Project, "#8765EF");
  for (int i = 0; i < 12; ++i)
    req.filaments.append({QString::number(i), QColor(i * 20, 128, 90), req.material});
  req.minPercent = 34;
  const auto original = catalog.recommend(req);
  QCOMPARE(original.error, Error::None);
  QVERIFY(original.poolLimited);
  QCOMPARE(original.candidates.size(), 28);
  QVERIFY(original.nearestSingle.has_value());
  QVERIFY(original.evaluated <= 28 * 16);
  std::reverse(req.filaments.begin(), req.filaments.end());
  const auto reordered = catalog.recommend(req);
  QCOMPARE(original.candidates.size(), reordered.candidates.size());
  for (int i = 0; i < original.candidates.size(); ++i)
  {
    const auto &a = original.candidates[i], &b = reordered.candidates[i];
    QCOMPARE(a.deltaE00, b.deltaE00);
    QCOMPARE(a.components.size(), 2);
    for (int j = 0; j < 2; ++j)
    {
      QCOMPARE(a.components[j].id, b.components[j].id);
      QCOMPARE(a.components[j].percent, b.components[j].percent);
      QVERIFY(a.components[j].percent >= 34);
    }
  }
  req.minPercent = 51;
  QCOMPARE(catalog.recommend(req).error, Error::NoFeasibleRecipe);
  req.maxComponents = 1;
  const auto single = catalog.recommend(req);
  QCOMPARE(single.error, Error::None);
  QCOMPARE(single.candidates.first().components.size(), 1);
  QCOMPARE(single.evaluated, 0);
  req.filaments.append(req.filaments.first());
  QCOMPARE(catalog.recommend(req).error, Error::InvalidInput);
  req.filaments.clear();
  req.mode = Mode::CMYW;
  QCOMPARE(catalog.recommend(req).error, Error::InsufficientFilaments);
}

void ColorRecipeTests::failureAndReload()
{
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const QDir root(temp.path());
  QVERIFY(root.mkdir("filament_mixing"));
  const QDir dir(root.filePath("filament_mixing"));
  const auto pla = request(Mode::CMYW, "#746BA8");
  const auto hyper = request(Mode::RYBW, "#58574D", "Hyper PLA");
  const auto missing = Catalog::load(root);
  QCOMPARE(missing.recommend(pla).error, Error::MissingRecipes);
  QCOMPARE(missing.recommend(hyper).error, Error::MissingSpectra);
  const auto copy = [&](const QString &name) { return QFile::copy(asset(name), dir.filePath(name)); };
  QVERIFY(copy("base_color_spectra.json"));
  QCOMPARE(Catalog::load(root).recommend(hyper).error, Error::MissingObserver);
  QVERIFY(copy("cie_d65_1931_2deg.csv"));
  QFile corrupt(dir.filePath("standard_color_recipes.json"));
  QVERIFY(corrupt.open(QIODevice::WriteOnly));
  QVERIFY(corrupt.write("{\"entries\":[]}") > 0);
  corrupt.close();
  const auto damaged = Catalog::load(root);
  QCOMPARE(damaged.recommend(pla).error, Error::InvalidRecipes);
  QCOMPARE(damaged.recommend(hyper).error, Error::None);
  QVERIFY(corrupt.remove());
  QVERIFY(copy("standard_color_recipes.json"));
  QCOMPARE(Catalog::load(root).recommend(pla).error, Error::None);
  QCOMPARE(missing.recommend(pla).error, Error::MissingRecipes);
  QFile changed(dir.filePath("base_color_spectra.json"));
  QVERIFY(changed.open(QIODevice::Append));
  QVERIFY(changed.write("x") > 0);
  changed.close();
  QCOMPARE(Catalog::load(root).recommend(hyper).error, Error::InvalidSpectra);
}

void ColorRecipeTests::backgroundAndCancellation()
{
  auto req = request(Mode::CMYW, "#4A675B", "Hyper PLA");
  req.revision = 52;
  auto future = OWzx::MixedFilamentService::recommendColor(req);
  ++req.revision;
  req.target = Qt::red;
  QTRY_VERIFY_WITH_TIMEOUT(future.isFinished(), 5000);
  QCOMPARE(future.resultCount(), 1);
  const auto result = future.result();
  QCOMPARE(result.error, Error::None);
  QCOMPARE(result.revision, quint64(52));
  QCOMPARE(result.candidates.first().prediction.color.rgb, QColor(0x4A, 0x67, 0x5B));
  int polls = 0;
  const auto cancelled = Catalog::load(resourceRoot()).recommend(req, [&] { return ++polls > 90; });
  QCOMPARE(cancelled.error, Error::Cancelled);
  QVERIFY(cancelled.evaluated > 0);
  QVERIFY(cancelled.candidates.isEmpty() && !cancelled.nearestSingle);
}

void ColorRecipeTests::rc07NonFiniteMixedInputs()
{
  const auto ratios = OWzx::MixedFilamentService::ratiosPercentFromText(QStringLiteral("inf,1,nan,2"));
  QCOMPARE(ratios.size(), 2);
  for (int pct : ratios)
    QVERIFY(pct > 0 && pct <= 100);
  QCOMPARE(ratios[0] + ratios[1], 100);
  const auto anchor = OWzx::MixedFilamentService::gradientAnchor(
      std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity());
  QVERIFY(std::isfinite(anchor.value(QStringLiteral("x")).toDouble()));
  QVERIFY(std::isfinite(anchor.value(QStringLiteral("y")).toDouble()));
}

QTEST_GUILESS_MAIN(ColorRecipeTests)
#include "ColorRecipeTests.moc"
