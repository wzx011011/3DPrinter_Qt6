#include "core/services/project/ObjColorImport.h"

#include <libslic3r/Model.hpp>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QSet>
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace OWzx::ObjColor {
namespace {

QByteArrayView content(QByteArrayView line)
{
  if (line.startsWith("\xEF\xBB\xBF"))
    line = line.sliced(3);
  const auto comment = line.indexOf('#');
  return (comment < 0 ? line : line.first(comment)).trimmed();
}

QByteArrayView take(QByteArrayView &line)
{
  qsizetype n = 0;
  while (n < line.size() && line[n] != ' ' && line[n] != '\t')
    ++n;
  const auto token = line.first(n);
  line = line.sliced(n).trimmed();
  return token;
}

bool number(QByteArrayView &line, float &v)
{
  bool ok = false;
  v = take(line).toFloat(&ok);
  return ok && std::isfinite(v);
}

using Rgb = std::array<float, 3>;

bool triple(QByteArrayView &line, Rgb &rgb)
{
  return number(line, rgb[0]) && number(line, rgb[1]) && number(line, rgb[2]);
}

QRgb normalized(const Rgb &rgb)
{
  const auto channel = [](float v) { return qRound(std::clamp(v, 0.f, 1.f) * 255.f); };
  return qRgb(channel(rgb[0]), channel(rgb[1]), channel(rgb[2]));
}

// The pinned OBJ reader omits unknown materials from ObjInfo::face_colors,
// starts a late first usemtl at face zero and loses the names of 'o' records.
// Resolve references at the face, never by zipping a shorter list to the ITS.
using Materials = QHash<QByteArray, QRgb>;

void readLibrary(const QString &path, Materials &materials, const std::atomic_bool &cancel)
{
  QFile file(path);
  if (!QFileInfo(path).isFile() || !file.open(QIODevice::ReadOnly))
    return;
  QByteArray buf, name;
  Rgb ambient{}, diffuse{};
  bool hasDiffuse = false, hasTexture = false;
  const auto finish = [&] {
    if (name.isEmpty())
      return;
    // A diffuse map is not a uniform Kd swatch. Leave texture-only assets
    // with the pinned reader and retain unpainted UV faces in mixed files.
    if (!hasDiffuse || hasTexture) {
      materials.remove(name);
      return;
    }
    // Format/OBJ.cpp combines Ka + Kd only when no channel overflows.
    Rgb sum{};
    for (int i = 0; i < 3; ++i)
      sum[i] = ambient[i] + diffuse[i];
    materials.insert(name, normalized(*std::max_element(sum.begin(), sum.end()) <= 1.f ? sum : diffuse));
  };
  while (!cancel.load() && file.readLineInto(&buf)) {
    auto line = content(buf);
    const auto key = take(line);
    if (key == "newmtl") {
      finish();
      name = line.toByteArray();
      ambient = {};
      hasDiffuse = hasTexture = false;
    } else if (key == "map_Kd" && !line.empty()) {
      const auto ref = QString::fromUtf8(line);
      hasTexture = !ref.startsWith(QStringLiteral("//")) && !ref.startsWith(QStringLiteral("\\\\"))
          && QFileInfo(QFileInfo(path).absoluteDir(), ref).isFile();
    } else if (key == "Kd" || key == "Ka") {
      Rgb rgb;
      if (!number(line, rgb[0]))
        continue;
      if (line.empty())
        rgb.fill(rgb[0]);
      else if (!number(line, rgb[1]) || !number(line, rgb[2]))
        continue;
      if (key == "Kd") {
        diffuse = rgb;
        hasDiffuse = true;
      } else {
        ambient = rgb;
      }
    }
  }
  finish();
}

// Resolve libraries relative to this OBJ, never the process working directory.
// A filename with spaces wins over the syntax for multiple libraries.
Materials libraries(const QFileInfo &obj, const QStringList &names, const std::atomic_bool &cancel)
{
  Materials materials;
  const QDir dir = obj.absoluteDir();
  QSet<QString> seen;
  auto load = [&](QString file) {
    if (cancel.load())
      return false;
    if (file.size() >= 2 && file.front() == '"' && file.back() == '"')
      file = file.mid(1, file.size() - 2);
    file.replace('\\', '/');
    if (file.startsWith(QStringLiteral("//")) || file.contains(QStringLiteral("://")))
      return false;
    const QFileInfo info(dir, file);
    if (!info.isFile() || info.suffix().compare(QStringLiteral("mtl"), Qt::CaseInsensitive) != 0)
      return false;
    const auto path = info.canonicalFilePath();
    if (!seen.contains(path)) {
      seen.insert(path);
      readLibrary(path, materials, cancel);
    }
    return true;
  };
  if (names.empty()) {
    if (!load(obj.completeBaseName() + QStringLiteral(".mtl")))
      load(QStringLiteral("material.mtl"));
  } else {
    for (const auto &name : names)
      if (!load(name))
        for (const auto &file : name.simplified().split(' ', Qt::SkipEmptyParts))
          load(file);
  }
  return materials;
}

int indexOf(QByteArrayView token, size_t count)
{
  bool ok = false;
  const int index = token.toInt(&ok);
  if (!ok || index == 0 || count > size_t(std::numeric_limits<int>::max()))
    return -1;
  const int resolved = index < 0 ? int(count) + index : index - 1;
  return resolved >= 0 && size_t(resolved) < count ? resolved : -1;
}

struct Vertex {
  Slic3r::Vec3f position;
  QRgb color;
  int local = -1;
};

} // namespace

Slic3r::Model read(const QString &path, Sources &sources, const std::atomic_bool &cancel)
{
  const QFileInfo info(path);
  const auto native = QDir::toNativeSeparators(info.absoluteFilePath()).toStdString();
  const auto plain = [&] {
    return Slic3r::Model::read_from_file(native, nullptr, nullptr,
        Slic3r::LoadStrategy::AddDefaultInstances | Slic3r::LoadStrategy::LoadModel);
  };
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly))
    throw std::runtime_error(file.errorString().toStdString());

  // Classify before building geometry. Preserve the engine reader for plain
  // files (including homogeneous XYZW vertices) and texture-only imports.
  bool vertexColors = false, usesMaterial = false;
  QStringList names;
  QByteArray buf;
  while (!cancel.load() && file.readLineInto(&buf)) {
    auto line = content(buf);
    const auto key = take(line);
    if (key == "mtllib")
      names.append(QString::fromUtf8(line));
    else if (key == "usemtl")
      usesMaterial = true;
    else if (!vertexColors && key == "v") {
      for (int i = 0; i < 5 && !line.empty(); ++i)
        take(line);
      vertexColors = !line.empty();
    }
  }
  if (cancel.load())
    return {};
  const auto materials = usesMaterial ? libraries(info, names, cancel) : Materials{};
  if (cancel.load())
    return {};
  if (!vertexColors && materials.empty())
    return plain();
  if (file.error() != QFile::NoError || !file.seek(0))
    throw std::runtime_error(file.errorString().toStdString());

  Slic3r::Model model;
  std::vector<Vertex> vertices;
  std::vector<Slic3r::Vec2f> uvs;
  indexed_triangle_set mesh;
  std::vector<int> global;
  std::vector<Slic3r::Vec2f> texture;
  Sources parts;
  Source part;
  auto name = info.fileName().toStdString();
  QRgb material = 0;
  bool colored = false;
  auto finish = [&] {
    if (mesh.indices.empty())
      return;
    Slic3r::TriangleMesh geometry(std::move(mesh));
    if (geometry.volume() < 0) {
      geometry.flip_triangles();
      for (auto &colors : part.corners)
        std::swap(colors[1], colors[2]);
      for (size_t i = 0; i < texture.size(); i += 3)
        std::swap(texture[i + 1], texture[i + 2]);
    }
    auto *object = model.add_object(name.c_str(), native.c_str(), std::move(geometry));
    auto *volume = object->volumes.front();
    if (texture.size() == part.corners.size() * 3)
      volume->texture_uv = std::move(texture);
    part.mesh = volume->mesh_ptr();
    parts.push_back(std::move(part));
    for (int idx : global)
      vertices[size_t(idx)].local = -1;
    global.clear();
    texture.clear();
    mesh = {};
    part = {};
  };

  while (!cancel.load() && file.readLineInto(&buf)) {
    auto line = content(buf);
    const auto key = take(line);
    if (key == "v") {
      Rgb xyz, rgb;
      if (!triple(line, xyz))
        throw std::runtime_error("Invalid OBJ vertex");
      QRgb color = 0;
      if (triple(line, rgb)) {
        float alpha = 1.f;
        if (line.empty() || (number(line, alpha) && alpha > 0)) {
          if (*std::max_element(rgb.begin(), rgb.end()) > 1.f)
            for (auto &channel : rgb)
              channel /= 255.f;
          color = normalized(rgb);
        }
      }
      vertices.push_back({{xyz[0], xyz[1], xyz[2]}, color});
    } else if (key == "vt") {
      float u, v;
      if (number(line, u) && number(line, v))
        uvs.emplace_back(u, 1.f - v);
    } else if (key == "o") {
      finish();
      name = line.empty() ? info.fileName().toStdString() : line.toByteArray().toStdString();
    } else if (key == "usemtl") {
      material = materials.value(line.toByteArray(), 0);
    } else if (key == "f") {
      std::vector<int> local, tex;
      std::vector<QRgb> colors;
      local.reserve(4);
      tex.reserve(4);
      colors.reserve(4);
      while (!line.empty()) {
        auto ref = take(line);
        const auto slash = ref.indexOf('/');
        const int idx = indexOf(slash < 0 ? ref : ref.first(slash), vertices.size());
        if (idx < 0)
          throw std::runtime_error("Invalid OBJ vertex index");
        auto &vertex = vertices[size_t(idx)];
        if (vertex.local < 0) {
          vertex.local = int(mesh.vertices.size());
          mesh.vertices.push_back(vertex.position);
          global.push_back(idx);
        }
        local.push_back(vertex.local);
        colors.push_back(vertex.color ? vertex.color : material);
        int texIdx = -1;
        if (slash >= 0) {
          ref = ref.sliced(slash + 1);
          const auto next = ref.indexOf('/');
          texIdx = indexOf(next < 0 ? ref : ref.first(next), uvs.size());
        }
        tex.push_back(texIdx);
      }
      const size_t count = local.size();
      if (count < 3)
        throw std::runtime_error("Invalid OBJ face");
      for (size_t i = 1; i + 1 < count; ++i) {
        mesh.indices.emplace_back(local[0], local[i], local[i + 1]);
        part.corners.push_back({colors[0], colors[i], colors[i + 1]});
        colored |= colors[0] || colors[i] || colors[i + 1];
        if (!uvs.empty()) {
          for (size_t corner : {size_t(0), i, i + 1})
            texture.push_back(tex[corner] < 0 ? Slic3r::Vec2f(0.f, 1.f) : uvs[size_t(tex[corner])]);
        }
      }
    }
  }
  if (cancel.load())
    return {};
  if (file.error() != QFile::NoError)
    throw std::runtime_error(file.errorString().toStdString());
  if (!colored)
    return plain();
  finish();
  model.add_default_instances();
  sources.insert(sources.end(), std::make_move_iterator(parts.begin()), std::make_move_iterator(parts.end()));
  return model;
}

} // namespace OWzx::ObjColor
