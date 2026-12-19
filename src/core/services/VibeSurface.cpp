#include "core/services/VibeSurface.h"
#include <QBuffer>
#include <QPainter>
#include <QSet>
#include <cmath>

namespace OWzx {
SurfaceMask pickSurface(const SurfaceView &map, int view, const QPolygonF &points)
{
  const int n = map.side;
  if (points.size() < 3 || points.size() > 4096 || n <= 0 || map.faces.size() != n*n)
    return {};
  QPolygonF pixels;
  for (const auto &p : points) {
    if (!std::isfinite(p.x()) || !std::isfinite(p.y())) return {};
    pixels << QPointF(qBound(0.,p.x(),1.)*n, qBound(0.,p.y(),1.)*n);
  }
  QImage area(n,n,QImage::Format_Grayscale8);
  area.fill(0);
  {
    QPainter painter(&area);
    painter.setPen(Qt::NoPen);
    painter.setBrush(Qt::white);
    painter.drawPolygon(pixels, Qt::OddEvenFill);
  }
  QImage overlay(n,n,QImage::Format_ARGB32);
  overlay.fill(Qt::transparent);
  QSet<int> faces;
  for (int y=0; y<n; ++y) {
    auto *row = area.scanLine(y);
    auto *color = reinterpret_cast<QRgb *>(overlay.scanLine(y));
    for (int x=0; x<n; ++x) {
      int id = map.faces[y*n+x];
      if (id < 0) row[x] = 0;
      if (!row[x]) continue;
      faces.insert(id);
      color[x] = qRgba(255,173,68,175);
    }
  }
  if (faces.isEmpty()) return {};
  QBuffer png;
  png.open(QIODevice::WriteOnly);
  if (!overlay.save(&png, "PNG")) return {};
  return {area, QStringLiteral("data:image/png;base64,")+QString::fromLatin1(png.data().toBase64()),
          int(faces.size()), view};
}
}
