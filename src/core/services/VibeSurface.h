#pragma once
#include <QImage>
#include <QMatrix4x4>
#include <QPolygonF>
#include <QVector>

namespace OWzx {
// Coordinates are in the square preview, independent of window size/DPR.
// Face IDs are local to the selected part. -1 covers both background and
// occluding siblings. Qt containers share immutable storage with workers.
struct SurfaceView {
  int side = 0;
  QMatrix4x4 projection;
  QVector<int> faces;
  QVector<float> depth;
};

struct SurfaceMask {
  QImage region;
  QString overlay;
  int faceCount = 0;
  int view = -1;
};
SurfaceMask pickSurface(const SurfaceView &, int view, const QPolygonF &normalized);
}
