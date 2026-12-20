#pragma once

#include "core/services/VibePartEdit.h"
#include "core/services/VibeVision.h"

namespace OWzx::VibeVision {

// All measurements use the selected volume's local coordinates. Overlaps
// are samples of positive thickness, not a clearance or strength guarantee.
struct Geometry {
  bool valid = false;
  bool assembly = false;
  bool incomplete = false;
  Contact reference, joint;
  double offset = 0;
  double tolerance = 0;
  int conflicts = 0;
  double outsideVolume = 0;
  QByteArray fingerprint;
  QString meshMetrics;

  bool shifted() const { return joint.volume > 0 && offset > tolerance; }
  bool missing() const { return reference.volume > 0 && joint.volume == 0; }
  QString measurements() const;
  QString summary() const;
};

Geometry evaluateGeometry(const PartTarget &, const PartMesh &candidate, bool replacement);

enum class Outcome { Revise, Accepted, Limit, Repeated, Regression, Uncertain, Invalid };
struct Decision {
  bool revise = false;
  quint64 bestSerial = 0;
  QString reason;
  QString prompt;
  Outcome outcome = Outcome::Invalid;
};

// One instance per user request. This owns no mesh or draft. The caller
// retains the starting draft until a valid scored result replaces it.
class ReviewLoop {
public:
  static constexpr int maxRounds = 3;
  int rounds() const { return rounds_; }
  quint64 bestSerial() const { return bestSerial_; }
  Decision step(quint64 serial, const Geometry &, const Review &);

private:
  int rounds_ = 0;
  quint64 bestSerial_ = 0;
  int bestRisk_ = 0;
  int bestScore_ = -1;
  QList<QByteArray> seen_;
  QStringList prompts_;
  std::optional<Decision> stopped_;
};
}
