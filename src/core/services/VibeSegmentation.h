#pragma once
#include "core/services/VibePartEdit.h"

#include <optional>

namespace OWzx {
// Normalized preview coordinates. Anchors resolve to the first visible face.
// A cut crosses an exposed joint, with its midpoint on that joint.
struct SemanticPoint {
  int view = -1;
  QPointF point;
};
struct SemanticCut {
  int view = -1;
  QPointF a, b;
};
struct SemanticHints {
  QVector<SemanticPoint> positive, negative;
  QVector<SemanticCut> cuts;
};
struct SemanticGeometry;
struct SemanticSegment {
  SurfaceMask mask;
  QVector<SurfaceMask> masks;
  double extent = 0;
  QString error;
  std::shared_ptr<const SemanticGeometry> geometry;
};
SemanticSegment segmentSemantic(const PartTarget &, const QVector<SurfaceView> &, const SemanticHints &);
PartPreview replaceSegment(const PartTarget &, const SemanticSegment &,
                           const QString &path, const QString &name, Fit fit = Fit::Grip);

// Only lightweight measurements from the removed piece cross into the design request.
struct SegmentPlacement {
  double extent = 0;
  std::array<double, 3> center{};
  QVector<std::array<double, 3>> joints;
};
std::optional<SegmentPlacement> segmentPlacement(const PartTarget &, const SurfaceView &, const SurfaceMask &);
SegmentPlacement segmentPlacement(const SemanticSegment &);
std::optional<double> segmentExtent(const PartTarget &, const SurfaceView &, const SurfaceMask &);
PartPreview replaceSegment(const PartTarget &, const SurfaceView &, const SurfaceMask &,
                           const QString &path, const QString &name, Fit fit = Fit::Grip);
}
