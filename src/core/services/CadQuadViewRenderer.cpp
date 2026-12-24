#include "core/services/CadQuadViewRenderer.h"

#include <QBuffer>
#include <QColor>
#include <QFileInfo>
#include <QFont>
#include <QImage>
#include <QLinearGradient>
#include <QPainter>
#include <QPen>
#include <QVector3D>

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

#include <libslic3r/TriangleMesh.hpp>

namespace OWzx {
namespace {

struct ViewSpec {
  const char *name;
  const char *label;
  QVector3D eyeDir;  // unit vector from target toward camera
  QVector3D upHint;
};

static const ViewSpec kQuadViews[4] = {
    {"isometric", "Isometric", QVector3D(1.0f, -1.0f, 0.85f).normalized(), QVector3D(0.0f, 0.0f, 1.0f)},
    {"front", "Front (-Y)", QVector3D(0.0f, -1.0f, 0.0f), QVector3D(0.0f, 0.0f, 1.0f)},
    {"top", "Top (+Z)", QVector3D(0.0f, 0.0f, 1.0f), QVector3D(0.0f, 1.0f, 0.0f)},
    {"right", "Right (+X)", QVector3D(1.0f, 0.0f, 0.0f), QVector3D(0.0f, 0.0f, 1.0f)},
};

inline float edgeFn(float ax, float ay, float bx, float by, float cx, float cy) {
  return (cx - ax) * (by - ay) - (cy - ay) * (bx - ax);
}

QImage renderSingleView(const indexed_triangle_set &its,
                        const QVector3D &bboxMin,
                        const QVector3D &bboxMax,
                        const ViewSpec &spec,
                        int sizePx, size_t firstPart = SIZE_MAX, SurfaceView *map = nullptr) {
  const int W = std::clamp(sizePx, 128, 1024);
  const int H = W;

  QImage img(W, H, QImage::Format_ARGB32);
  if (firstPart != SIZE_MAX) {
    img.fill(Qt::transparent);
  } else {
    QPainter bg(&img);
    QLinearGradient grad(0, 0, 0, H);
    grad.setColorAt(0.0, QColor(244, 247, 251));
    grad.setColorAt(1.0, QColor(228, 234, 242));
    bg.fillRect(0, 0, W, H, grad);
  }

  const QVector3D center = 0.5f * (bboxMin + bboxMax);
  const QVector3D extent = bboxMax - bboxMin;

  const QVector3D forward = spec.eyeDir.normalized();  // points toward camera
  QVector3D right = QVector3D::crossProduct(spec.upHint, forward);
  if (right.lengthSquared() < 1e-6f)
    right = QVector3D(1.0f, 0.0f, 0.0f);
  else
    right.normalize();
  const QVector3D up = QVector3D::crossProduct(forward, right).normalized();

  // Compute exact projected 2D bounds of the 8 AABB corners for tight framing.
  float minU = std::numeric_limits<float>::max();
  float maxU = std::numeric_limits<float>::lowest();
  float minV = std::numeric_limits<float>::max();
  float maxV = std::numeric_limits<float>::lowest();
  for (int ix = 0; ix < 2; ++ix) {
    for (int iy = 0; iy < 2; ++iy) {
      for (int iz = 0; iz < 2; ++iz) {
        const QVector3D p(ix ? bboxMax.x() : bboxMin.x(),
                          iy ? bboxMax.y() : bboxMin.y(),
                          iz ? bboxMax.z() : bboxMin.z());
        const QVector3D rel = p - center;
        const float u = QVector3D::dotProduct(rel, right);
        const float v = QVector3D::dotProduct(rel, up);
        minU = std::min(minU, u);
        maxU = std::max(maxU, u);
        minV = std::min(minV, v);
        maxV = std::max(maxV, v);
      }
    }
  }

  const float spanU = std::max(maxU - minU, 1e-3f);
  const float spanV = std::max(maxV - minV, 1e-3f);
  const float usable = float(W) * (firstPart == SIZE_MAX ? 0.74f : 0.86f);
  const float scale = usable / std::max(spanU, spanV);
  const float midU = 0.5f * (minU + maxU);
  const float midV = 0.5f * (minV + maxV);
  const float cx = 0.5f * float(W);
  const float cy = 0.52f * float(H);

  if (map) {
    map->side = W;
    map->faces.fill(-1, W*H);
    map->projection.setRow(0, QVector4D(right * scale, cx - scale * (midU + QVector3D::dotProduct(center, right))));
    map->projection.setRow(1, QVector4D(-up * scale, cy + scale * (midV + QVector3D::dotProduct(center, up))));
    map->projection.setRow(2, QVector4D(forward, -QVector3D::dotProduct(center, forward)));
  }
  // Key light + cool fill light in camera-relative world coordinates.
  const QVector3D keyLight = (forward * 0.65f + right * 0.45f + up * 0.60f).normalized();
  const QVector3D fillLight = (forward * 0.35f - right * 0.70f - up * 0.25f).normalized();

  // Project vertices once.
  const size_t nv = its.vertices.size();
  std::vector<float> sx(nv), sy(nv), sz(nv);
  for (size_t i = 0; i < nv; ++i) {
    const auto &v = its.vertices[i];
    const QVector3D rel(v.x() - center.x(), v.y() - center.y(), v.z() - center.z());
    const float u = QVector3D::dotProduct(rel, right);
    const float vv = QVector3D::dotProduct(rel, up);
    const float d = QVector3D::dotProduct(rel, forward);
    sx[i] = cx + (u - midU) * scale;
    sy[i] = cy - (vv - midV) * scale;
    sz[i] = d;
  }

  QVector<float> zbuf(W * H, std::numeric_limits<float>::lowest());

  for (const auto &tri : its.indices) {
    const int i0 = tri[0], i1 = tri[1], i2 = tri[2];
    if (i0 < 0 || i1 < 0 || i2 < 0 || size_t(i0) >= nv || size_t(i1) >= nv || size_t(i2) >= nv)
      continue;

    const float x0 = sx[i0], y0 = sy[i0], z0 = sz[i0];
    const float x1 = sx[i1], y1 = sy[i1], z1 = sz[i1];
    const float x2 = sx[i2], y2 = sy[i2], z2 = sz[i2];

    const float area = edgeFn(x0, y0, x1, y1, x2, y2);
    if (std::abs(area) < 1e-4f)
      continue;

    const int minX = std::max(0, int(std::floor(std::min({x0, x1, x2}))));
    const int maxX = std::min(W - 1, int(std::ceil(std::max({x0, x1, x2}))));
    const int minY = std::max(0, int(std::floor(std::min({y0, y1, y2}))));
    const int maxY = std::min(H - 1, int(std::ceil(std::max({y0, y1, y2}))));
    if (minX > maxX || minY > maxY)
      continue;

    // Flat CAD facet shading (crisp technical readability for VLM inspection).
    const auto &p0 = its.vertices[i0];
    const auto &p1 = its.vertices[i1];
    const auto &p2 = its.vertices[i2];
    const QVector3D e1(p1.x() - p0.x(), p1.y() - p0.y(), p1.z() - p0.z());
    const QVector3D e2(p2.x() - p0.x(), p2.y() - p0.y(), p2.z() - p0.z());
    QVector3D n = QVector3D::crossProduct(e1, e2);
    const float nlen = n.length();
    if (nlen < 1e-8f)
      continue;
    n /= nlen;
    if (QVector3D::dotProduct(n, forward) < 0.0f)
      n = -n;  // double-sided shading so thin features remain readable

    const float ndKey = std::max(0.0f, QVector3D::dotProduct(n, keyLight));
    const float ndFill = std::max(0.0f, QVector3D::dotProduct(n, fillLight));
    const float rim = 1.0f - std::abs(QVector3D::dotProduct(n, forward));
    const float lum = std::clamp(0.28f + 0.56f * ndKey + 0.16f * ndFill - 0.08f * rim, 0.12f, 1.0f);

    const int r = std::clamp(int(std::round(44.0f + 130.0f * lum)), 0, 255);
    const int g = std::clamp(int(std::round(108.0f + 122.0f * lum)), 0, 255);
    const int b = std::clamp(int(std::round(142.0f + 102.0f * lum)), 0, 255);
    const auto face = size_t(&tri - its.indices.data());
    const QRgb color = firstPart == SIZE_MAX ? qRgb(r, g, b)
        : face >= firstPart
            ? qRgb(15 + 30 * lum, 69 + 132 * lum, 68 + 100 * lum)
            : qRgb(54 + 177 * lum, 58 + 175 * lum, 67 + 172 * lum);

    const float invArea = 1.0f / area;
    const bool ccw = area > 0.0f;

    for (int py = minY; py <= maxY; ++py) {
      const float fy = float(py) + 0.5f;
      QRgb *row = reinterpret_cast<QRgb *>(img.scanLine(py));
      float *zrow = zbuf.data() + size_t(py) * size_t(W);
      for (int px = minX; px <= maxX; ++px) {
        const float fx = float(px) + 0.5f;
        const float w0 = edgeFn(x1, y1, x2, y2, fx, fy);
        const float w1 = edgeFn(x2, y2, x0, y0, fx, fy);
        const float w2 = edgeFn(x0, y0, x1, y1, fx, fy);
        const bool inside = ccw ? (w0 >= 0.0f && w1 >= 0.0f && w2 >= 0.0f)
                                : (w0 <= 0.0f && w1 <= 0.0f && w2 <= 0.0f);
        if (!inside)
          continue;
        const float z = (w0 * z0 + w1 * z1 + w2 * z2) * invArea;
        if (z > zrow[px]) {
          zrow[px] = z;
          row[px] = color;
          if (map) map->faces[py*W+px] = face < firstPart ? -1 : int(face - firstPart);
        }
      }
    }
  }

  if (map) map->depth = std::move(zbuf);
  if (firstPart != SIZE_MAX) return img;
  // Crisp technical HUD overlay (view name + dimensions in mm).
  QPainter painter(&img);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setPen(QPen(QColor(180, 192, 208), 1));
  painter.drawRect(0, 0, W - 1, H - 1);

  QFont badgeFont;
  badgeFont.setPixelSize(std::max(11, W / 30));
  badgeFont.setBold(true);
  painter.setFont(badgeFont);

  const QString title = QString::fromLatin1(spec.label);
  const QRect titleRect(8, 8, W - 16, 22);
  painter.setPen(Qt::NoPen);
  painter.setBrush(QColor(22, 32, 46, 185));
  const int titleW = std::min(W - 16, painter.fontMetrics().horizontalAdvance(title) + 16);
  painter.drawRoundedRect(8, 8, titleW, 22, 5, 5);
  painter.setPen(QColor(245, 248, 252));
  painter.drawText(QRect(14, 8, titleW - 8, 22), Qt::AlignVCenter | Qt::AlignLeft, title);

  QFont dimFont;
  dimFont.setPixelSize(std::max(10, W / 34));
  painter.setFont(dimFont);
  const QString dims = QStringLiteral("%1 × %2 × %3 mm")
                           .arg(double(extent.x()), 0, 'f', 1)
                           .arg(double(extent.y()), 0, 'f', 1)
                           .arg(double(extent.z()), 0, 'f', 1);
  const int dimW = std::min(W - 16, painter.fontMetrics().horizontalAdvance(dims) + 14);
  painter.setPen(Qt::NoPen);
  painter.setBrush(QColor(22, 32, 46, 165));
  painter.drawRoundedRect(8, H - 28, dimW, 20, 4, 4);
  painter.setPen(QColor(232, 240, 248));
  painter.drawText(QRect(14, H - 28, dimW - 8, 20), Qt::AlignVCenter | Qt::AlignLeft, dims);

  return img;
}

struct ColoredTriangleMesh {
  indexed_triangle_set its;
  std::vector<QColor> triColors;
  QVector3D bboxMin;
  QVector3D bboxMax;
  QList<QColor> palette;
};

// Lifts near-black albedos slightly so matte-black bodies still reveal creases,
// fenders, and silhouettes under directional + rim shading while vivid colors
// remain faithful.
inline void liftDarkAlbedo(const QColor &c, float &rOut, float &gOut, float &bOut) {
  float r = float(c.red());
  float g = float(c.green());
  float b = float(c.blue());
  const float luma = 0.2126f * r + 0.7152f * g + 0.0722f * b;
  constexpr float kMinLuma = 42.0f;  // ~0.165 normalized floor
  if (luma < kMinLuma) {
    const float lift = kMinLuma - luma;
    r = std::min(255.0f, r + lift * 0.96f);
    g = std::min(255.0f, g + lift * 0.99f);
    b = std::min(255.0f, b + lift * 1.06f);
  }
  rOut = std::clamp(r, 34.0f, 255.0f);
  gOut = std::clamp(g, 34.0f, 255.0f);
  bOut = std::clamp(b, 36.0f, 255.0f);
}

QImage renderColoredSubView(const ColoredTriangleMesh &mesh,
                            const ViewSpec &spec,
                            int widthPx,
                            int heightPx,
                            bool drawTitleBadge) {
  const int W = std::clamp(widthPx, 64, 1024);
  const int H = std::clamp(heightPx, 64, 1024);

  QImage img(W, H, QImage::Format_ARGB32);
  {
    QPainter bg(&img);
    QLinearGradient grad(0, 0, 0, H);
    grad.setColorAt(0.0, QColor(244, 247, 251));
    grad.setColorAt(1.0, QColor(228, 234, 242));
    bg.fillRect(0, 0, W, H, grad);
  }

  const QVector3D center = 0.5f * (mesh.bboxMin + mesh.bboxMax);
  const QVector3D forward = spec.eyeDir.normalized();
  QVector3D right = QVector3D::crossProduct(spec.upHint, forward);
  if (right.lengthSquared() < 1e-6f)
    right = QVector3D(1.0f, 0.0f, 0.0f);
  else
    right.normalize();
  const QVector3D up = QVector3D::crossProduct(forward, right).normalized();

  float minU = std::numeric_limits<float>::max();
  float maxU = std::numeric_limits<float>::lowest();
  float minV = std::numeric_limits<float>::max();
  float maxV = std::numeric_limits<float>::lowest();
  for (int ix = 0; ix < 2; ++ix) {
    for (int iy = 0; iy < 2; ++iy) {
      for (int iz = 0; iz < 2; ++iz) {
        const QVector3D p(ix ? mesh.bboxMax.x() : mesh.bboxMin.x(),
                          iy ? mesh.bboxMax.y() : mesh.bboxMin.y(),
                          iz ? mesh.bboxMax.z() : mesh.bboxMin.z());
        const QVector3D rel = p - center;
        const float u = QVector3D::dotProduct(rel, right);
        const float v = QVector3D::dotProduct(rel, up);
        minU = std::min(minU, u);
        maxU = std::max(maxU, u);
        minV = std::min(minV, v);
        maxV = std::max(maxV, v);
      }
    }
  }

  const float spanU = std::max(maxU - minU, 1e-3f);
  const float spanV = std::max(maxV - minV, 1e-3f);
  const float usableW = float(W) * 0.78f;
  const float usableH = float(H) * 0.74f;
  const float scale = std::min(usableW / spanU, usableH / spanV);
  const float midU = 0.5f * (minU + maxU);
  const float midV = 0.5f * (minV + maxV);
  const float cx = 0.5f * float(W);
  const float cy = 0.52f * float(H);

  const QVector3D keyLight = (forward * 0.65f + right * 0.45f + up * 0.60f).normalized();
  const QVector3D fillLight = (forward * 0.35f - right * 0.70f - up * 0.25f).normalized();
  const QVector3D halfVec = (keyLight + forward).normalized();

  const size_t nv = mesh.its.vertices.size();
  std::vector<float> sx(nv), sy(nv), sz(nv);
  for (size_t i = 0; i < nv; ++i) {
    const auto &v = mesh.its.vertices[i];
    const QVector3D rel(v.x() - center.x(), v.y() - center.y(), v.z() - center.z());
    sx[i] = cx + (QVector3D::dotProduct(rel, right) - midU) * scale;
    sy[i] = cy - (QVector3D::dotProduct(rel, up) - midV) * scale;
    sz[i] = QVector3D::dotProduct(rel, forward);
  }

  QVector<float> zbuf(W * H, std::numeric_limits<float>::lowest());
  const QColor fallbackBase(102, 162, 198);

  const size_t nTris = mesh.its.indices.size();
  for (size_t t = 0; t < nTris; ++t) {
    const auto &tri = mesh.its.indices[t];
    const int i0 = tri[0], i1 = tri[1], i2 = tri[2];
    if (i0 < 0 || i1 < 0 || i2 < 0 || size_t(i0) >= nv || size_t(i1) >= nv || size_t(i2) >= nv)
      continue;

    const float x0 = sx[i0], y0 = sy[i0], z0 = sz[i0];
    const float x1 = sx[i1], y1 = sy[i1], z1 = sz[i1];
    const float x2 = sx[i2], y2 = sy[i2], z2 = sz[i2];

    const float area = edgeFn(x0, y0, x1, y1, x2, y2);
    if (std::abs(area) < 1e-4f)
      continue;

    const int minX = std::max(0, int(std::floor(std::min({x0, x1, x2}))));
    const int maxX = std::min(W - 1, int(std::ceil(std::max({x0, x1, x2}))));
    const int minY = std::max(0, int(std::floor(std::min({y0, y1, y2}))));
    const int maxY = std::min(H - 1, int(std::ceil(std::max({y0, y1, y2}))));
    if (minX > maxX || minY > maxY)
      continue;

    const auto &p0 = mesh.its.vertices[i0];
    const auto &p1 = mesh.its.vertices[i1];
    const auto &p2 = mesh.its.vertices[i2];
    const QVector3D e1(p1.x() - p0.x(), p1.y() - p0.y(), p1.z() - p0.z());
    const QVector3D e2(p2.x() - p0.x(), p2.y() - p0.y(), p2.z() - p0.z());
    QVector3D n = QVector3D::crossProduct(e1, e2);
    const float nlen = n.length();
    if (nlen < 1e-8f)
      continue;
    n /= nlen;
    if (QVector3D::dotProduct(n, forward) < 0.0f)
      n = -n;

    const float ndKey = std::max(0.0f, QVector3D::dotProduct(n, keyLight));
    const float ndFill = std::max(0.0f, QVector3D::dotProduct(n, fillLight));
    const float rim = 1.0f - std::abs(QVector3D::dotProduct(n, forward));
    const float spec = std::pow(std::max(0.0f, QVector3D::dotProduct(n, halfVec)), 18.0f) * 0.20f;
    const float shade = std::clamp(0.32f + 0.56f * ndKey + 0.18f * ndFill - 0.10f * rim, 0.18f, 1.10f);

    float br = 0.0f, bgC = 0.0f, bb = 0.0f;
    const QColor baseColor = (t < mesh.triColors.size() && mesh.triColors[t].isValid())
                                 ? mesh.triColors[t]
                                 : fallbackBase;
    liftDarkAlbedo(baseColor, br, bgC, bb);

    const int r = std::clamp(int(std::round(br * shade + 255.0f * spec)), 0, 255);
    const int g = std::clamp(int(std::round(bgC * shade + 255.0f * spec)), 0, 255);
    const int b = std::clamp(int(std::round(bb * shade + 255.0f * spec)), 0, 255);
    const QRgb color = qRgb(r, g, b);

    const float invArea = 1.0f / area;
    const bool ccw = area > 0.0f;

    for (int py = minY; py <= maxY; ++py) {
      const float fy = float(py) + 0.5f;
      QRgb *row = reinterpret_cast<QRgb *>(img.scanLine(py));
      float *zrow = zbuf.data() + size_t(py) * size_t(W);
      for (int px = minX; px <= maxX; ++px) {
        const float fx = float(px) + 0.5f;
        const float w0 = edgeFn(x1, y1, x2, y2, fx, fy);
        const float w1 = edgeFn(x2, y2, x0, y0, fx, fy);
        const float w2 = edgeFn(x0, y0, x1, y1, fx, fy);
        const bool inside = ccw ? (w0 >= 0.0f && w1 >= 0.0f && w2 >= 0.0f)
                                : (w0 <= 0.0f && w1 <= 0.0f && w2 <= 0.0f);
        if (!inside)
          continue;
        const float z = (w0 * z0 + w1 * z1 + w2 * z2) * invArea;
        if (z > zrow[px]) {
          zrow[px] = z;
          row[px] = color;
        }
      }
    }
  }

  if (drawTitleBadge && spec.label && spec.label[0] != '\0') {
    QPainter painter(&img);
    painter.setRenderHint(QPainter::Antialiasing, true);
    QFont badgeFont;
    badgeFont.setPixelSize(std::max(11, std::min(W, H * 2) / 30));
    badgeFont.setBold(true);
    painter.setFont(badgeFont);

    const QString title = QString::fromLatin1(spec.label);
    const int titleW = std::min(W - 16, painter.fontMetrics().horizontalAdvance(title) + 16);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(22, 32, 46, 185));
    painter.drawRoundedRect(8, 8, titleW, 22, 5, 5);
    painter.setPen(QColor(245, 248, 252));
    painter.drawText(QRect(14, 8, titleW - 8, 22), Qt::AlignVCenter | Qt::AlignLeft, title);
  }

  return img;
}

void drawHudFrameAndDims(QImage &img,
                         const QVector3D &extent,
                         const QList<QColor> &palette = {}) {
  const int W = img.width();
  const int H = img.height();
  QPainter painter(&img);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setPen(QPen(QColor(180, 192, 208), 1));
  painter.drawRect(0, 0, W - 1, H - 1);

  QFont dimFont;
  dimFont.setPixelSize(std::max(10, W / 34));
  painter.setFont(dimFont);
  const QString dims = QStringLiteral("%1 × %2 × %3 mm")
                           .arg(double(extent.x()), 0, 'f', 1)
                           .arg(double(extent.y()), 0, 'f', 1)
                           .arg(double(extent.z()), 0, 'f', 1);
  const int dimW = std::min(W - 16, painter.fontMetrics().horizontalAdvance(dims) + 14);
  painter.setPen(Qt::NoPen);
  painter.setBrush(QColor(22, 32, 46, 165));
  painter.drawRoundedRect(8, H - 28, dimW, 20, 4, 4);
  painter.setPen(QColor(232, 240, 248));
  painter.drawText(QRect(14, H - 28, dimW - 8, 20), Qt::AlignVCenter | Qt::AlignLeft, dims);

  if (palette.size() > 1) {
    const int count = std::min<int>(palette.size(), 8);
    constexpr int kDot = 10;
    constexpr int kGap = 4;
    constexpr int kPad = 5;
    const int stripW = count * kDot + (count - 1) * kGap + kPad * 2;
    const int stripH = kDot + kPad * 2;
    const int sx = W - 8 - stripW;
    const int sy = H - 8 - stripH;
    if (sx > 8 + dimW + 6) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(QColor(22, 32, 46, 170));
      painter.drawRoundedRect(sx, sy, stripW, stripH, 4, 4);
      for (int i = 0; i < count; ++i) {
        const int dx = sx + kPad + i * (kDot + kGap);
        const int dy = sy + kPad;
        painter.setPen(QPen(QColor(255, 255, 255, 190), 1));
        painter.setBrush(palette[i]);
        painter.drawRoundedRect(dx, dy, kDot, kDot, 2, 2);
      }
    }
  }
}

bool appendStlIntoColoredMesh(const QString &stlPath,
                              const QColor &color,
                              ColoredTriangleMesh &out) {
  if (stlPath.isEmpty() || !QFileInfo::exists(stlPath))
    return false;
  Slic3r::TriangleMesh mesh;
  if (!mesh.ReadSTLFile(stlPath.toStdString().c_str()) || mesh.its.vertices.empty() ||
      mesh.its.indices.empty())
    return false;

  const uint32_t baseVertex = uint32_t(out.its.vertices.size());
  out.its.vertices.insert(out.its.vertices.end(),
                          mesh.its.vertices.begin(),
                          mesh.its.vertices.end());
  out.its.indices.reserve(out.its.indices.size() + mesh.its.indices.size());
  out.triColors.reserve(out.triColors.size() + mesh.its.indices.size());
  for (const auto &tri : mesh.its.indices) {
    out.its.indices.emplace_back(tri[0] + baseVertex,
                                 tri[1] + baseVertex,
                                 tri[2] + baseVertex);
    out.triColors.push_back(color);
  }
  return true;
}

bool encodeCadView(const QImage &img,
                   const char *viewName,
                   const char *label,
                   CadRenderedView &out) {
  QByteArray pngBytes;
  QBuffer buffer(&pngBytes);
  buffer.open(QIODevice::WriteOnly);
  if (!img.save(&buffer, "PNG"))
    return false;
  out.viewName = QString::fromLatin1(viewName);
  out.label = QString::fromLatin1(label);
  out.pngBytes = pngBytes;
  out.base64Png = QString::fromLatin1(pngBytes.toBase64());
  out.width = img.width();
  out.height = img.height();
  return true;
}

}  // namespace

QString encodePngDataUrl(const QImage &image)
{
  if (image.isNull()) return {};
  QByteArray png;
  QBuffer out(&png);
  if (!out.open(QIODevice::WriteOnly) || !image.save(&out, "PNG")) return {};
  return QStringLiteral("data:image/png;base64,") + QString::fromLatin1(png.toBase64());
}

QImage renderOrbitImage(const OrbitScene &scene, double yaw, double pitch, SurfaceView &map)
{
  if (scene.scene.vertices.empty() || scene.scene.indices.empty()) return {};
  constexpr double rad = 3.141592653589793 / 180.;
  const float cp = std::cos(pitch * rad);
  const QVector3D eye(cp * std::sin(yaw * rad), -cp * std::cos(yaw * rad), std::sin(pitch * rad));
  const ViewSpec camera{"orbit", "", eye, {0, 0, 1}};
  return renderSingleView(scene.scene, scene.bboxMin, scene.bboxMax, camera, 480, scene.firstPart, &map);
}

QString renderOrbitView(const indexed_triangle_set &scene, size_t firstPart, double yaw, double pitch,
                        SurfaceView &map)
{
  const auto box = Slic3r::bounding_box(scene);
  const auto q = [](const auto &v) { return QVector3D(v.x(), v.y(), v.z()); };
  constexpr double rad = 3.141592653589793 / 180.;
  const float cp = std::cos(pitch * rad);
  const QVector3D eye(cp * std::sin(yaw * rad), -cp * std::cos(yaw * rad), std::sin(pitch * rad));
  const ViewSpec camera{"orbit", "", eye, {0,0,1}};
  return encodePngDataUrl(renderSingleView(scene, q(box.min), q(box.max), camera, 480, firstPart, &map));
}

QStringList renderPartViews(const indexed_triangle_set &scene, const Slic3r::BoundingBoxf3 &box,
                            size_t firstPart, QVector<SurfaceView> *maps,
                            QVector<QImage> *images)
{
  QStringList result;
  if (images) images->reserve(4);
  QVector3D low(box.min.x(), box.min.y(), box.min.z());
  QVector3D high(box.max.x(), box.max.y(), box.max.z());
  for (int view : {1, 0, 2, 3}) {
    SurfaceView map;
    auto image = renderSingleView(scene, low, high, kQuadViews[view], 480, firstPart, maps ? &map : nullptr);
    if (maps) maps->append(std::move(map));
    if (images) images->append(image);
    const QString encoded = encodePngDataUrl(image);
    if (encoded.isEmpty())
      return {};
    result << encoded;
  }
  return result;
}

CadQuadViewSnapshot renderStlQuadViews(const QString &stlPath,
                                       int objectIndex,
                                       quint64 stableId,
                                       int imageSizePx) {
  CadQuadViewSnapshot snap;
  snap.objectIndex = objectIndex;
  snap.stableId = stableId;

  if (stlPath.isEmpty() || !QFileInfo::exists(stlPath)) {
    snap.unavailableReason = QStringLiteral("CAD STL artifact does not exist: %1").arg(stlPath);
    return snap;
  }

  Slic3r::TriangleMesh mesh;
  if (!mesh.ReadSTLFile(stlPath.toStdString().c_str()) || mesh.its.vertices.empty() ||
      mesh.its.indices.empty()) {
    snap.unavailableReason = QStringLiteral("Failed to read CAD STL mesh for 4-view capture");
    return snap;
  }

  Slic3r::Vec3f bmin(std::numeric_limits<float>::max(),
                     std::numeric_limits<float>::max(),
                     std::numeric_limits<float>::max());
  Slic3r::Vec3f bmax(std::numeric_limits<float>::lowest(),
                     std::numeric_limits<float>::lowest(),
                     std::numeric_limits<float>::lowest());
  for (const auto &v : mesh.its.vertices) {
    bmin.x() = std::min(bmin.x(), v.x());
    bmin.y() = std::min(bmin.y(), v.y());
    bmin.z() = std::min(bmin.z(), v.z());
    bmax.x() = std::max(bmax.x(), v.x());
    bmax.y() = std::max(bmax.y(), v.y());
    bmax.z() = std::max(bmax.z(), v.z());
  }
  const QVector3D qmin(bmin.x(), bmin.y(), bmin.z());
  const QVector3D qmax(bmax.x(), bmax.y(), bmax.z());

  snap.views.reserve(4);
  for (const ViewSpec &spec : kQuadViews) {
    const QImage img = renderSingleView(mesh.its, qmin, qmax, spec, imageSizePx);
    QByteArray pngBytes;
    QBuffer buffer(&pngBytes);
    buffer.open(QIODevice::WriteOnly);
    if (!img.save(&buffer, "PNG"))
      continue;

    CadRenderedView view;
    view.viewName = QString::fromLatin1(spec.name);
    view.label = QString::fromLatin1(spec.label);
    view.pngBytes = pngBytes;
    view.base64Png = QString::fromLatin1(pngBytes.toBase64());
    view.width = img.width();
    view.height = img.height();
    snap.views.append(std::move(view));
  }

  snap.available = (snap.views.size() == 4);
  if (!snap.available)
    snap.unavailableReason = QStringLiteral("Failed to encode all 4 PNG views");
  return snap;
}

CadQuadViewSnapshot renderColoredCadViews(const QList<CadColorPart> &colorParts,
                                          const QString &fallbackStlPath,
                                          int objectIndex,
                                          quint64 stableId,
                                          int imageSizePx) {
  CadQuadViewSnapshot snap;
  snap.objectIndex = objectIndex;
  snap.stableId = stableId;

  ColoredTriangleMesh combined;
  const QColor defaultSteelBlue(102, 162, 198);

  for (const CadColorPart &part : colorParts) {
    QColor c(part.color);
    if (!c.isValid())
      c = defaultSteelBlue;
    if (appendStlIntoColoredMesh(part.stlPath, c, combined)) {
      if (!combined.palette.contains(c))
        combined.palette.append(c);
    }
  }

  if (combined.its.indices.empty()) {
    combined.palette.clear();
    if (!appendStlIntoColoredMesh(fallbackStlPath, defaultSteelBlue, combined)) {
      snap.unavailableReason =
          QStringLiteral("Failed to load CAD STL mesh(es) for 6-angle colored capture");
      return snap;
    }
  }

  Slic3r::Vec3f bmin(std::numeric_limits<float>::max(),
                     std::numeric_limits<float>::max(),
                     std::numeric_limits<float>::max());
  Slic3r::Vec3f bmax(std::numeric_limits<float>::lowest(),
                     std::numeric_limits<float>::lowest(),
                     std::numeric_limits<float>::lowest());
  for (const auto &v : combined.its.vertices) {
    bmin.x() = std::min(bmin.x(), v.x());
    bmin.y() = std::min(bmin.y(), v.y());
    bmin.z() = std::min(bmin.z(), v.z());
    bmax.x() = std::max(bmax.x(), v.x());
    bmax.y() = std::max(bmax.y(), v.y());
    bmax.z() = std::max(bmax.z(), v.z());
  }
  combined.bboxMin = QVector3D(bmin.x(), bmin.y(), bmin.z());
  combined.bboxMax = QVector3D(bmax.x(), bmax.y(), bmax.z());
  const QVector3D extent = combined.bboxMax - combined.bboxMin;

  const int W = std::clamp(imageSizePx, 128, 1024);
  const int topH = W / 2;
  const int botH = W - topH;

  const ViewSpec frontIso{"isometric", "Front 3/4",
                          QVector3D(1.0f, -1.0f, 0.75f).normalized(),
                          QVector3D(0.0f, 0.0f, 1.0f)};
  const ViewSpec rearIso{"rear_iso", "Rear 3/4",
                         QVector3D(-1.0f, 1.0f, 0.75f).normalized(),
                         QVector3D(0.0f, 0.0f, 1.0f)};
  const ViewSpec frontOrtho{"front", "Front (-Y)",
                            QVector3D(0.0f, -1.0f, 0.0f),
                            QVector3D(0.0f, 0.0f, 1.0f)};
  const ViewSpec rearOrtho{"rear", "Rear (+Y)",
                           QVector3D(0.0f, 1.0f, 0.0f),
                           QVector3D(0.0f, 0.0f, 1.0f)};
  const ViewSpec rightOrtho{"right", "Right Side (+X)",
                            QVector3D(1.0f, 0.0f, 0.0f),
                            QVector3D(0.0f, 0.0f, 1.0f)};
  const ViewSpec topOrtho{"top", "Top (+Z)",
                          QVector3D(0.0f, 0.0f, 1.0f),
                          QVector3D(0.0f, 1.0f, 0.0f)};

  snap.views.reserve(4);

  // Tile 0: Front 3/4 Isometric (+ color swatch strip when multi-color)
  {
    QImage img = renderColoredSubView(combined, frontIso, W, W, true);
    drawHudFrameAndDims(img, extent, combined.palette);
    CadRenderedView view;
    if (encodeCadView(img, "isometric", "Front 3/4", view))
      snap.views.append(std::move(view));
  }

  // Tile 1: Rear 3/4 Isometric (eliminates rear blind spot)
  {
    QImage img = renderColoredSubView(combined, rearIso, W, W, true);
    drawHudFrameAndDims(img, extent);
    CadRenderedView view;
    if (encodeCadView(img, "rear_iso", "Rear 3/4", view))
      snap.views.append(std::move(view));
  }

  // Tile 2: Front & Rear crisp vertical split
  {
    const QImage frontImg = renderColoredSubView(combined, frontOrtho, W, topH, true);
    const QImage rearImg = renderColoredSubView(combined, rearOrtho, W, botH, true);
    QImage composite(W, W, QImage::Format_ARGB32);
    {
      QPainter p(&composite);
      p.drawImage(0, 0, frontImg);
      p.drawImage(0, topH, rearImg);
      p.setPen(QPen(QColor(156, 170, 188), 1));
      p.drawLine(0, topH, W - 1, topH);
    }
    drawHudFrameAndDims(composite, extent);
    CadRenderedView view;
    if (encodeCadView(composite, "front_rear", "Front & Rear", view))
      snap.views.append(std::move(view));
  }

  // Tile 3: Right Side & Top crisp vertical split
  {
    const QImage rightImg = renderColoredSubView(combined, rightOrtho, W, topH, true);
    const QImage topImg = renderColoredSubView(combined, topOrtho, W, botH, true);
    QImage composite(W, W, QImage::Format_ARGB32);
    {
      QPainter p(&composite);
      p.drawImage(0, 0, rightImg);
      p.drawImage(0, topH, topImg);
      p.setPen(QPen(QColor(156, 170, 188), 1));
      p.drawLine(0, topH, W - 1, topH);
    }
    drawHudFrameAndDims(composite, extent);
    CadRenderedView view;
    if (encodeCadView(composite, "side_top", "Side & Top", view))
      snap.views.append(std::move(view));
  }

  snap.available = (snap.views.size() == 4);
  if (!snap.available)
    snap.unavailableReason = QStringLiteral("Failed to encode all 4 colored 6-angle PNG views");
  return snap;
}

CadQuadViewSnapshot CadMeshQuadViewProvider::captureObjectQuadViews(int objectIndex,
                                                                    int imageSizePx) {
  CadQuadViewSnapshot snap;
  snap.objectIndex = objectIndex;
  if (!cad_) {
    snap.unavailableReason = QStringLiteral("CadParametricService unavailable");
    return snap;
  }
  const auto rec = cad_->recordForObject(objectIndex);
  if (!rec) {
    snap.unavailableReason = QStringLiteral("No parametric CAD record for objectIndex %1").arg(objectIndex);
    return snap;
  }
  return renderColoredCadViews(rec->colorParts, rec->stlPath, objectIndex, rec->stableId, imageSizePx);
}

}  // namespace OWzx
