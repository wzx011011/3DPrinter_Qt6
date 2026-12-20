#pragma once

#include "core/services/VibePartEdit.h"
#include <atomic>

namespace OWzx {
// One orthographic view, normalized from the top left. The first three
// points pick joint centres on the visible limb. Target is the new wrist
// centre. Depth is relative to the original wrist, in image widths.
struct PoseArm {
  QPointF shoulder, elbow, wrist, target;
  double towardCamera = 0;
};

// Solve one or two chains against the same immutable part. A failure on
// either side rejects the entire preview. Run on the geometry worker.
PartPreview posePart(const PartTarget &, const SurfaceView &, const QVector<PoseArm> &,
                     const QString &name, const std::atomic_bool *cancelled = nullptr);
}
