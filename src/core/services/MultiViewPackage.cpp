#include "MultiViewPackage.h"
#include <QBuffer>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtEndian>
#include <algorithm>
#include <cmath>
#include <limits>
#include <QSet>

namespace OWzx::MultiView
{
namespace
{
QString tr(const char *s) { return QCoreApplication::translate("OWzx::MultiView", s); }
QString sha(const QByteArray &data)
{
  return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}
QByteArray readSmall(const QString &path, qint64 max = 1024 * 1024)
{
  QFile file(path);
  if (!QFileInfo(path).isFile() || QFileInfo(path).isSymLink() || !file.open(QIODevice::ReadOnly) ||
      file.size() <= 0 || file.size() > max)
    return {};
  auto bytes = file.read(max + 1);
  return bytes.size() == file.size() ? bytes : QByteArray{};
}
bool write(const QString &path, const QByteArray &data)
{
  QFile out(path);
  return !data.isEmpty() && out.open(QIODevice::WriteOnly | QIODevice::NewOnly) &&
         out.write(data) == data.size() && out.flush();
}
QString name(int i)
{
  return QStringLiteral("view%1_azim%2.png").arg(i, 2, 10, QChar('0')).arg(i * 90, 3, 10, QChar('0'));
}
QByteArray rig()
{
  // Keep the exact calibrated L4 file, including JSON whitespace (run.json hashes it).
  QFile f(QStringLiteral(":/ai/pixal-mv-transforms.json"));
  return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray{};
}
QJsonObject hashes(const Views &views)
{
  QJsonObject obj{{"transforms.json", sha(rig())}};
  for (int i = 0; i < 4; ++i)
    obj.insert(name(i), sha(views[i]));
  return obj;
}
QString id(const QJsonObject &obj) { return sha(QJsonDocument(obj).toJson(QJsonDocument::Compact)); }
bool validHash(const QString &hash)
{
  return hash.size() == 64 && QString::fromLatin1(QByteArray::fromHex(hash.toLatin1()).toHex()) == hash;
}
// Copy large artifacts in a single pass. Never follow paths supplied by the manifest.
bool verifiedFile(const QString &src, const QString &dest, const QString &digest, qint64 expectedSize,
                  const QJsonArray &extents = {})
{
  QFile in(src), out(dest);
  if (!QFileInfo(src).isFile() || QFileInfo(src).isSymLink() || !in.open(QIODevice::ReadOnly) ||
      in.size() != expectedSize || expectedSize < 84 || expectedSize > 2LL * 1024 * 1024 * 1024)
    return false;
  const auto header = in.peek(84);
  if (header.size() != 84)
    return false;
  const auto word = [&](int offset) { return qFromLittleEndian<quint32>(header.constData() + offset); };
  const bool glb = extents.isEmpty();
  if (glb) {
    if (!header.startsWith("glTF") || word(4) != 2 || word(8) != expectedSize ||
        word(12) > expectedSize - 20 || word(16) != 0x4e4f534a)
      return false;
  } else if (word(80) == 0 || 84LL + 50LL * word(80) != expectedSize)
    return false;
  if (!dest.isEmpty() && !out.open(QIODevice::NewOnly | QIODevice::WriteOnly))
    return false;
  QCryptographicHash h(QCryptographicHash::Sha256);
  // Whole STL records per block. Check the physical dimensions from the
  // same bytes we hash and archive, even for a self-consistent bad manifest.
  float lo[3], hi[3];
  std::fill_n(lo, 3, std::numeric_limits<float>::max());
  std::fill_n(hi, 3, std::numeric_limits<float>::lowest());
  QByteArray buf(50 * 16384, Qt::Uninitialized);
  while (!in.atEnd()) {
    const bool first = !glb && in.pos() == 0;
    const auto n = in.read(buf.data(), first ? 84 : buf.size());
    if (!glb && !first) {
      if (n % 50)
        return false;
      for (qsizetype i = 0; i < n; i += 50) {
        for (int v = 0; v < 9; ++v) {
          const float coord = qFromLittleEndian<float>(buf.constData() + i + 12 + 4 * v);
          if (!std::isfinite(coord))
            return false;
          lo[v % 3] = std::min(lo[v % 3], coord);
          hi[v % 3] = std::max(hi[v % 3], coord);
        }
      }
    }
    if (n <= 0 || (!dest.isEmpty() && out.write(buf.constData(), n) != n))
      return false;
    h.addData(QByteArrayView(buf.constData(), n));
  }
  if (!glb) {
    for (int i = 0; i < 3; ++i)
      if (hi[i] <= lo[i] || std::abs((hi[i] - lo[i]) - extents.at(i).toDouble()) > 0.01)
        return false;
  }
  return in.pos() == expectedSize && (dest.isEmpty() || out.flush()) &&
         QString::fromLatin1(h.result().toHex()) == digest;
}
} // namespace

Result readView(const QString &path)
{
  const auto invalid = [] { return Result{tr("请选择 1024 × 1024 的透明 RGBA PNG，主体与背景均须可辨。")}; };
  auto data = readSmall(path, 16 * 1024 * 1024);
  if (data.size() < 33 || data.at(25) != 6)
    return invalid();
  QBuffer src(&data);
  src.open(QIODevice::ReadOnly);
  QImageReader reader(&src, "png");
  if (reader.size() != QSize(1024, 1024))
    return invalid();
  const auto img = reader.read().convertToFormat(QImage::Format_RGBA8888);
  if (img.isNull())
    return invalid();
  bool clear = false, solid = false;
  for (int y = 0; y < img.height() && !(clear && solid); ++y) {
    const auto *row = img.constScanLine(y);
    for (int x = 0; x < img.width(); ++x) {
      clear |= row[4 * x + 3] == 0;
      solid |= row[4 * x + 3] == 255;
    }
  }
  if (!clear || !solid)
    return invalid();
  QBuffer thumb;
  thumb.open(QIODevice::WriteOnly);
  if (!img.scaled(224, 224, Qt::KeepAspectRatio, Qt::SmoothTransformation).save(&thumb, "PNG"))
    return invalid();
  return {{},
          {},
          {},
          data,
          QStringLiteral("data:image/png;base64,") + QString::fromLatin1(thumb.data().toBase64())};
}

Result exportTask(const QString &parent, const Views &views)
{
  for (int i = 0; i < 4; ++i)
    if (views[i].isEmpty() || std::find(views.begin(), views.begin() + i, views[i]) != views.begin() + i)
      return {tr("请提供四张不同的视图。")};
  const auto input = hashes(views);
  const auto dir = QDir(parent);
  const auto basename = QStringLiteral("Pixal3D-MV-") + id(input).left(16);
  const auto failed = [] { return Result{tr("无法导出，请选择可写目录并检查是否已有同名任务。")}; };
  if (parent.isEmpty() || !dir.exists() || dir.exists(basename))
    return failed();
  QTemporaryDir tmp(dir.filePath(".mv-XXXXXX"));
  if (!tmp.isValid() || !QDir(tmp.path()).mkdir("views") ||
      !write(tmp.filePath("views/transforms.json"), rig()) ||
      !write(tmp.filePath("input-sha256.json"), QJsonDocument(input).toJson()))
    return failed();
  for (int i = 0; i < 4; ++i)
    if (!write(tmp.filePath("views/" + name(i)), views[i]))
      return failed();
  if (!QDir().rename(tmp.path(), dir.filePath(basename)))
    return failed();
  tmp.setAutoRemove(false);
  return {{}, dir.filePath(basename)};
}

Result importResult(const QString &folder, const Views &views, const QString &library)
{
  const auto invalid = [] { return Result{tr("结果包不完整或校验失败，请检查输入、原始 GLB 和封闭 STL。")}; };
  const QDir dir(folder);
  if (folder.isEmpty() || library.isEmpty() || !dir.exists())
    return invalid();
  auto json = [&](const QString &p) { return QJsonDocument::fromJson(readSmall(dir.filePath(p))).object(); };
  if (!dir.exists("run.json") && QFileInfo(dir.filePath("colab-evidence")).isSymLink())
    return invalid();
  const auto run = json(dir.exists("run.json") ? "run.json" : "colab-evidence/run.json");
  const auto topology = json("topology.json");
  const auto checked = topology.value("stl_readback").toObject();
  const auto input = json("input-sha256.json");
  if (input.size() != 5 || input != run.value("inputs").toObject() ||
      input.value("transforms.json").toString() != sha(rig()))
    return invalid();
  QSet<QString> seen;
  for (int i = 0; i < 4; ++i) {
    const auto hash = input.value(name(i)).toString();
    if (seen.contains(hash))
      return invalid();
    seen.insert(hash);
    if (!validHash(hash) || (!views[i].isEmpty() && sha(views[i]) != hash))
      return invalid();
  }
  const QString glb = run.value("output").toString();
  const QString rawHash = run.value("sha256").toString(), stlHash = topology.value("stl_sha256").toString();
  if (glb.contains('/') || glb.contains('\\') || glb.contains(':') || glb.contains(QChar::Null) ||
      !glb.endsWith(".glb", Qt::CaseInsensitive) || !validHash(rawHash) || !validHash(stlHash) ||
      !checked.value("watertight").toBool() || !checked.value("winding_consistent").toBool() ||
      checked.value("volume").toDouble() <= 0)
    return invalid();
  const auto size = checked.value("extents").toArray();
  if (size.size() != 3 || std::abs(size.at(0).toDouble() - 120) > 0.01 || size.at(1).toDouble() <= 0 ||
      size.at(2).toDouble() <= 0)
    return invalid();
  const auto files = dir.entryList({"*.stl"}, QDir::Files | QDir::NoSymLinks);
  if (files.size() != 1)
    return invalid();
  const auto stl = files.first();
  const auto triangles = checked.value("triangles").toInteger();
  if (triangles < 1 || triangles > 40000000)
    return invalid();
  const auto glbSize = run.value("size").toInteger(), stlSize = 84LL + 50LL * triangles;
  const auto key = id({{"run", run}, {"topology", topology}, {"sourceStl", stl}});
  const QString stem = "MV-" + key.left(16);
  const QString mesh = stem + ".stl", master = stem + ".glb";
  QDir root(library);
  if (!root.mkpath("."))
    return invalid();
  QDir target(root.filePath(key));
  const QJsonObject manifest{
      {"run", run}, {"topology", topology}, {"master", master}, {"print", mesh}, {"sourceStl", stl}};
  const auto record = QJsonDocument(manifest).toJson();
  if (QFileInfo(target.path()).isSymLink())
    return invalid();
  if (!target.exists()) {
    QTemporaryDir tmp(root.filePath(".mv-XXXXXX"));
    if (!tmp.isValid() || !verifiedFile(dir.filePath(glb), tmp.filePath(master), rawHash, glbSize) ||
        !verifiedFile(dir.filePath(stl), tmp.filePath(mesh), stlHash, stlSize, size) ||
        !write(tmp.filePath("asset.json"), record) || !QDir().rename(tmp.path(), target.path()))
      return invalid();
    tmp.setAutoRemove(false);
  } else if (!verifiedFile(dir.filePath(glb), {}, rawHash, glbSize) ||
             !verifiedFile(dir.filePath(stl), {}, stlHash, stlSize, size) ||
             !verifiedFile(target.filePath(master), {}, rawHash, glbSize) ||
             !verifiedFile(target.filePath(mesh), {}, stlHash, stlSize, size) ||
             readSmall(target.filePath("asset.json")) != record)
    return invalid();
  return {{}, target.filePath(mesh), target.filePath(master)};
}
} // namespace OWzx::MultiView
