#pragma once

#include "ColorSpectrum.h"

#include <QDir>
#include <QList>
#include <QString>

#include <functional>
#include <memory>
#include <optional>
#include <utility>

namespace OWzx::ColorRecipe
{
enum class Mode { Project, CMYW, RYBW };
// Measured and Interpolated describe the reference table, not a user's print.
enum class Source { Single, Measured, Interpolated, Spectral, Pigment };
enum class Error
{
  None, InvalidInput, UnsupportedMaterial, InsufficientFilaments, NoFeasibleRecipe,
  MissingRecipes, InvalidRecipes, MissingSpectra, InvalidSpectra,
  MissingObserver, InvalidObserver, NoMatchingSpectrum, Cancelled
};

struct Filament
{
  QString id; // Stable project identity. Never a virtual mixed slot or a product code.
  QColor color;
  QString material; // PLA / PLA Basic, Hyper PLA, PETG, ...
  bool available = true;
  bool mixed = false;
  QString productId; // Optional product code, checked in addition to colour.
  std::optional<ColorSpectrum::Reflectance> spectrum; // Actual spool, if measured.
};

struct Request
{
  QList<Filament> filaments;
  QColor target;
  QString material;
  Mode mode = Mode::Project;
  QString excludedId; // E.g. the source slot being decomposed.
  int minPercent = 10; // Raise to the process minimum before searching.
  int maxComponents = 3;
  double tolerance = 2.0; // User-selectable delta E 00, not an accuracy claim.
  bool availableOnly = false; // Standard modes may suggest missing rolls.
  bool requireSpectrum = false;
  quint64 revision = 0; // Caller invalidates on project, slot, target or process change.
};

struct Component
{
  QString id; // Empty for a missing standard roll.
  QColor color;
  QString baseColor;
  QString productId;
  int percent = 0;
  bool missing() const { return id.isEmpty(); }
};

struct Prediction
{
  Error error = Error::None;
  Source source = Source::Single;
  ColorSpectrum::Color color;
  bool usesReferenceSpectrum = false;
};

struct Candidate
{
  QList<Component> components;
  Prediction prediction;
  double deltaE00 = 0; // Target vs predicted Lab, before sRGB clipping.
  bool withinTolerance = false;
  bool ready() const;
  bool reachable() const { return withinTolerance && ready(); }
};

struct Result
{
  Error error = Error::None;
  Mode mode = Mode::Project;
  QString material;
  quint64 revision = 0;
  // Best first. An installed exact match ends the search. A missing exact
  // base is a suggestion followed by the best mix per installed combination.
  // With availableOnly, every candidate is ready.
  QList<Candidate> candidates;
  // Always installed, independent of any suggestion to acquire a missing roll.
  std::optional<Candidate> nearestSingle;
  bool poolLimited = false; // Project search retains at most eight distinct colours.
  int evaluated = 0;
};

// Engine polynomial estimate for swatches without material metadata.
QColor blendPigments(QSpan<const QColor> colors, QSpan<const int> weights);

namespace detail { struct Tables; }

// Cheap immutable snapshot. Load on a worker and reuse across edits. A new
// load retries missing or damaged assets independently of engine startup.
class Catalog
{
public:
  static Catalog load();
  static Catalog load(const QDir &resourceRoot);

  // Synchronous worker entry. For UI use MixedFilamentService::recommendColor.
  Result recommend(const Request &request, const std::function<bool()> &cancelled = {}) const;

  // Forward evaluation, no file IO or search. Order matches the supplied
  // physical components. Percentages must be positive and sum to 100.
  Prediction predict(Mode mode, const QList<Filament> &filaments,
                     const QList<int> &percent, bool requireSpectrum = false) const;

private:
  explicit Catalog(std::shared_ptr<const detail::Tables> tables) : tables_(std::move(tables)) {}
  std::shared_ptr<const detail::Tables> tables_;
};
} // namespace OWzx::ColorRecipe
