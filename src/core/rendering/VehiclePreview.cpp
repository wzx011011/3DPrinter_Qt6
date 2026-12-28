#include "VehiclePreview.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QVector3D>
#include <QtEndian>
#include <QtMath>
#include <algorithm>
#include <cmath>
#include <vector>

namespace OWzx::VehicleFit
{
namespace
{
using Vec = QVector3D;
constexpr int W = 1920, H = 1080;
constexpr float scale = W / 153.f, distance = 282.f;

struct Pixel {
  float depth = -10000.f;
  Vec normal, color;
};
struct Vertex {
  Vec position, normal;
};

float dot(Vec a, Vec b) { return Vec::dotProduct(a, b); }
float saturate(float x) { return std::clamp(x, 0.f, 1.f); }
float bell(float x, float width)
{
  x /= width;
  return std::exp(-x * x);
}
float strip(float x, float width)
{
  return bell(std::max(0.f, std::abs(x) - width), .035f + width * .45f);
}

void triangle(std::vector<Pixel> &pixels, const Vertex &a, const Vertex &b, const Vertex &c, Vec color)
{
  const Vec o = a.position, u = b.position - o, v = c.position - o;
  const float det = u.x() * v.y() - u.y() * v.x();
  if (std::abs(det) < 1e-5f)
    return;
  const int x0 = std::max(0, int(std::ceil(std::min({o.x(), b.position.x(), c.position.x()}))));
  const int x1 = std::min(W - 1, int(std::max({o.x(), b.position.x(), c.position.x()})));
  const int y0 = std::max(0, int(std::ceil(std::min({o.y(), b.position.y(), c.position.y()}))));
  const int y1 = std::min(H - 1, int(std::max({o.y(), b.position.y(), c.position.y()})));
  for (int y = y0; y <= y1; ++y) {
    for (int x = x0; x <= x1; ++x) {
      const float s = ((x - o.x()) * v.y() - (y - o.y()) * v.x()) / det;
      const float t = ((y - o.y()) * u.x() - (x - o.x()) * u.y()) / det;
      if (s < 0 || t < 0 || s + t > 1.00001f)
        continue;
      const float z = o.z() + s * u.z() + t * v.z();
      auto &pixel = pixels[y * W + x];
      if (z > pixel.depth)
        pixel = {z, (a.normal * (1 - s - t) + b.normal * s + c.normal * t).normalized(), color};
    }
  }
}

// Finite strip lights make changes of curvature visible on dark paint.
// Keep reference RGB out of the entire render path.
Vec illuminate(const Pixel &pixel, float x, float y, float obscurance)
{
  const Vec view = Vec(-x, -y, distance).normalized();
  const Vec n = pixel.normal, reflection = n * (2 * dot(n, view)) - view;
  const float rx = reflection.x() + x / 190.f, ry = reflection.y() + y / 155.f;
  const float fresnel = 1 - saturate(dot(n, view));
  const float diffuse = .36f + .53f * saturate(dot(n, Vec(-.46f, .84f, .34f))) +
                        .26f * saturate(dot(n, Vec(.83f, .28f, .28f)));
  const float roof = strip(ry - .87f, .135f) * bell(rx + .04f, .77f);
  const float key = strip(ry - .37f + .15f * rx, .077f) * bell(rx + .35f, .74f);
  const float kink = bell(rx + .83f - .09f * ry, .137f) * bell(ry - .21f, .55f);
  const float edge = strip(rx - .81f - .14f * ry, .048f) * bell(ry - .15f, .56f);
  const float fill = bell(ry - .08f, .33f) * bell(rx - .61f, .59f);
  const float rim = strip(ry - .105f, .023f) * saturate(-reflection.z() + .1f);
  const float env = .50f * roof + .41f * key + .61f * kink + .59f * edge + .13f * fill +
                    .88f * rim + .47f * fresnel * fresnel * fresnel;
  const Vec c = pixel.color;
  // Match the template palette: tyres, glazing, trim and the two lamps.
  float shine = 1;
  if (c == Vec(28, 32, 37))
    shine = .16f;
  else if (c == Vec(17, 21, 29))
    shine = .35f;
  else if (c == Vec(48, 54, 61) || c == Vec(34, 41, 52))
    shine = .5f;
  Vec rgb = c * diffuse + Vec(133, 150, 174) * (shine * env) + Vec(41, 38, 32) * (shine * edge);
  if (c == Vec(246, 194, 27))
    rgb = c * (.72f + .58f * diffuse) + Vec(120, 95, 39) * env;
  if (c == Vec(244, 252, 255))
    rgb = Vec(237, 248, 255);
  if (c == Vec(235, 35, 57))
    rgb = Vec(252, 28, 36) + Vec(47, 32, 22) * env;
  return rgb * std::max(.21f, 1.f - 1.94f * obscurance);
}

QImage shade(const std::vector<Pixel> &pixels, Vec right, Vec up, Vec eye)
{
  QImage image(W, H, QImage::Format_RGB32);
  if (image.isNull())
    return {};
  constexpr int samples = 36;
  QPoint offsets[samples];
  for (int i = 0; i < samples; ++i) {
    const float r = 2.f + 3.9f * scale * i * i / (samples * samples);
    offsets[i] = QPoint(qRound(std::cos(2.4f * i) * r), qRound(std::sin(2.4f * i) * r));
  }
  const Vec origin = eye * distance + Vec(0, 0, 17.8f);
  for (int y = 0; y < H; ++y) {
    auto *row = reinterpret_cast<QRgb *>(image.scanLine(y));
    for (int x = 0; x < W; ++x) {
      const auto &pixel = pixels[y * W + x];
      const float X = (x - W * .5f) / scale, Y = (H * .48f - y) / scale;
      Vec rgb;
      if (pixel.depth < -9000) {
        const float key = bell(x / float(W) - .36f, .48f) * bell(y / float(H) - .42f, .53f);
        rgb = Vec(40, 48, 60) + Vec(85, 87, 89) * key + Vec(23, 24, 29) * (y / float(H));
        const Vec ray = right * X + up * Y - eye * distance;
        if (ray.z() < -.01f) {
          const Vec g = origin - ray * (origin.z() / ray.z());
          const float dx = std::max(0.f, std::abs(g.x()) - 39.f);
          const float dy = std::max(0.f, std::abs(g.y()) - 12.f);
          const float shadow = .62f * bell(dx, 23) * bell(dy, 12) + .24f * bell(dx - 4, 36) * bell(dy, 23);
          rgb *= 1 - shadow;
        }
      } else {
        float ao = 0;
        for (const auto &offset : offsets) {
          const int i = x + offset.x(), j = y + offset.y();
          if (i < 0 || i >= W || j < 0 || j >= H)
            continue;
          const float z = pixels[j * W + i].depth - pixel.depth;
          if (std::abs(z) > scale * 10)
            continue;
          const Vec ds(offset.x(), -offset.y(), z);
          const auto len = ds.length();
          ao += saturate(dot(pixel.normal, ds) / len - .04f) * saturate(1 - len / (scale * 10));
        }
        rgb = illuminate(pixel, X, Y, ao / samples);
      }
      auto byte = [](float value) { return int(std::clamp(value, 0.f, 255.f)); };
      row[x] = qRgb(byte(rgb.x()), byte(rgb.y()), byte(rgb.z()));
    }
  }
  return image;
}
} // namespace

QImage renderVehicle(const QString &master, float yawDegrees, float pitchDegrees)
{
  constexpr qint64 kMaxGlbBytes = 128 * 1024 * 1024;
  constexpr quint32 kGlbMagic = 0x46546C67U;      // "glTF"
  constexpr quint32 kGlbVersion = 2U;
  constexpr quint32 kJsonChunkType = 0x4E4F534AU; // "JSON"
  constexpr quint32 kBinChunkType = 0x004E4942U;  // "BIN\0"
  QFile file(master);
  if (!file.open(QIODevice::ReadOnly) || file.size() < 28 || file.size() > kMaxGlbBytes)
    return {};
  const uchar *data = file.map(0, file.size());
  if (!data)
    return {};
  const quint32 magic = qFromLittleEndian<quint32>(data);
  const quint32 version = qFromLittleEndian<quint32>(data + 4);
  const quint32 totalLength = qFromLittleEndian<quint32>(data + 8);
  const quint32 jsonSize = qFromLittleEndian<quint32>(data + 12);
  const quint32 jsonType = qFromLittleEndian<quint32>(data + 16);
  if (magic != kGlbMagic || version != kGlbVersion || totalLength < 28U ||
      qint64(totalLength) > file.size() || jsonType != kJsonChunkType ||
      (jsonSize % 4U) != 0U || qint64(28) + qint64(jsonSize) > qint64(totalLength))
    return {};
  const quint32 binLength = qFromLittleEndian<quint32>(data + 20 + jsonSize);
  const quint32 binType = qFromLittleEndian<quint32>(data + 24 + jsonSize);
  if (binType != kBinChunkType ||
      qint64(28) + qint64(jsonSize) + qint64(binLength) > qint64(totalLength))
    return {};
  const auto json = QJsonDocument::fromJson(
      QByteArray::fromRawData(reinterpret_cast<const char *>(data + 20), jsonSize)).object();
  const auto meshes = json["meshes"].toArray(), accessors = json["accessors"].toArray();
  const auto views = json["bufferViews"].toArray();
  if (meshes.isEmpty())
    return {};
  // The pinned exporter emits packed buffers, baked transforms, one solid
  // colour per part and 32-bit triangle indices. Map without a second mesh.
  const auto buffer = [&](int id, int type, int stride, int &count) -> const uchar * {
    if (id < 0 || id >= accessors.size())
      return nullptr;
    const auto a = accessors.at(id).toObject();
    const int viewId = a["bufferView"].toInt(-1);
    if (viewId < 0 || viewId >= views.size())
      return nullptr;
    const auto b = views.at(viewId).toObject();
    // Per glTF 2.0, bufferView.byteOffset is optional and defaults to 0.
    qint64 offset = 0;
    if (b.contains(QStringLiteral("byteOffset"))) {
      const QJsonValue offsetVal = b.value(QStringLiteral("byteOffset"));
      if (!offsetVal.isDouble())
        return nullptr;
      offset = offsetVal.toInteger(-1);
      if (offset < 0)
        return nullptr;
    }
    const qint64 byteLength = b.value(QStringLiteral("byteLength")).toInteger(-1);
    const int n = a["count"].toInt();
    if (n <= 0 || n > 3000000 || (count && n != count) || a["componentType"].toInt() != type ||
        a["byteOffset"].toInteger(0) != 0 || b["byteStride"].toInteger(0) != 0 ||
        byteLength != qint64(stride) * n || offset + byteLength > qint64(binLength))
      return nullptr;
    count = n;
    return data + 28 + jsonSize + offset;
  };
  const float a = qDegreesToRadians(yawDegrees), e = qDegreesToRadians(pitchDegrees);
  const Vec right(std::sin(a), -std::cos(a), 0);
  const Vec eye(std::cos(a) * std::cos(e), std::sin(a) * std::cos(e), std::sin(e));
  const Vec up = QVector3D::crossProduct(right, eye);
  const auto project = [&](Vec v) { return Vec(dot(v, right), dot(v, up), dot(v, eye)); };
  std::vector<Pixel> pixels(W * H);
  std::vector<Vertex> vertices;
  for (const auto &mesh : meshes) {
    const auto primitive = mesh.toObject()["primitives"].toArray().at(0).toObject();
    const auto attr = primitive["attributes"].toObject();
    int n = 0, indices = 0;
    const auto xyz = buffer(attr["POSITION"].toInt(-1), 5126, 12, n);
    const auto normals = buffer(attr["NORMAL"].toInt(-1), 5126, 12, n);
    const auto colors = buffer(attr["COLOR_0"].toInt(-1), 5121, 4, n);
    const auto triangles = buffer(primitive["indices"].toInt(-1), 5125, 4, indices);
    if (!xyz || !normals || !colors || !triangles || indices % 3)
      return {};
    const Vec color(colors[0], colors[1], colors[2]);
    vertices.resize(n);
    for (int i = 0; i < n; ++i) {
      auto read = [i](const uchar *p) {
        p += i * 12;
        return Vec(qFromLittleEndian<float>(p), -qFromLittleEndian<float>(p + 8), qFromLittleEndian<float>(p + 4));
      };
      const Vec point = project(read(xyz) * 1000.f - Vec(0, 0, 17.8f));
      const Vec normal = project(read(normals));
      if (!(point.lengthSquared() < 10000) || !(normal.lengthSquared() < 2))
        return {};
      const float k = scale * distance / (distance - point.z());
      vertices[i] = {Vec(W / 2 + point.x() * k, H * .48f - point.y() * k, point.z() * scale), normal};
    }
    for (int i = 0; i < indices; i += 3) {
      const auto p = triangles + 4 * i;
      const auto x = qFromLittleEndian<quint32>(p), y = qFromLittleEndian<quint32>(p + 4);
      const auto z = qFromLittleEndian<quint32>(p + 8);
      if (std::max({x, y, z}) >= quint32(n))
        return {};
      triangle(pixels, vertices[x], vertices[y], vertices[z], color);
    }
  }
  return shade(pixels, right, up, eye);
}
} // namespace OWzx::VehicleFit
