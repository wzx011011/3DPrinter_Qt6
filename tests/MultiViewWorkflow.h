#pragma once
// Helpers for the isolated QmlInteractiveUiTests window. The normal suite uses
// a tiny, real GLB/STL pair. The optional recording uses the same UI and loader.
#include "core/viewmodels/MultiViewViewModel.h"
#include "qml_gui/Renderer/RhiViewport.h"
#include <QQuickItemGrabResult>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonArray>
#include <QDataStream>
#include <QSignalSpy>
#include <QtTest>
#include <cmath>

namespace MultiViewTest
{
inline bool write(const QString &file, const QByteArray &bytes)
{
  QFile f(file);
  return f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size() && f.flush();
}

// This test binary is the Codex child in offline Max tests. Verify that the
// actual CLI contract and six re-encoded sheets reached a separate process.
inline int reviewFixture(const QStringList &args)
{
  const int outIdx = args.indexOf("-o");
  if (outIdx <= 0 || outIdx + 1 >= args.size())
    return 2;
  const QString outPath = args.at(outIdx + 1);
  if (outPath.isEmpty() || outPath == args.value(0) ||
      QFileInfo(outPath).absoluteFilePath() == QFileInfo(args.value(0)).absoluteFilePath())
    return 2;
  if (args.count("-i") != 6 || !args.contains("--ephemeral") || !args.contains("--ignore-user-config") ||
      !args.contains("read-only") || !args.contains("web_search=\"disabled\"") ||
      args.value(args.indexOf("-m") + 1) != "gpt-6.3-astra" ||
      !args.contains("model_reasoning_effort=\"max\"") || args.last() != "-")
    return 2;
  QFile spec(args.value(args.indexOf("--output-schema") + 1));
  if (!spec.open(QIODevice::ReadOnly))
    return 3;
  const auto schema = QJsonDocument::fromJson(spec.readAll()).object();
  const auto props = schema["properties"].toObject();
  const auto geometry = props["geometry"].toObject();
  if (geometry["additionalProperties"].toBool(true) ||
      geometry["properties"].toObject().keys() !=
          QStringList({"features", "parts", "patches", "profiles", "sections"}))
    return 14;
  if (schema["additionalProperties"].toBool(true) || !props.contains("pillar_shift") ||
      schema["required"].toArray().size() != props.size())
    return 4;
  for (int i = 0; i < args.size(); ++i) {
    if (args[i] == "-i") {
      const QImage image(args.value(i + 1));
      if (image.isNull() || image.width() < 500 || !image.textKeys().isEmpty())
        return 5;
    }
  }
  QFile in;
  if (!in.open(stdin, QIODevice::ReadOnly) || !in.readAll().contains("Measurements from original photographs"))
    return 6;
  // Replay a recorded vision response only for identical images and controls.
  // This path is confined to the test executable and does not contact Codex.
  if (qEnvironmentVariable("OWZX_MV_MAX") == "replay") {
    const QDir sample(qEnvironmentVariable("OWZX_MV_REPLAY_DIR"));
    if (!sample.isAbsolute())
      return 10;
    QStringList files{spec.fileName()};
    for (int i = 0; i < args.size(); ++i)
      if (args[i] == "-i")
        files.append(args.value(i + 1));
    for (const auto &path : files) {
      QFile current(path), old(sample.filePath(QFileInfo(path).fileName()));
      if (!current.open(QIODevice::ReadOnly) || !old.open(QIODevice::ReadOnly) || current.readAll() != old.readAll())
        return 11;
    }
    QFile record(sample.filePath("answer.json"));
    if (!record.open(QIODevice::ReadOnly) || record.size() > 16384)
      return 12;
    return write(outPath, record.readAll()) ? 0 : 13;
  }
  const auto mode = qEnvironmentVariable("OWZX_MV_FIXTURE_CASE");
  if (mode == "wait") {
    if (!write(qEnvironmentVariable("OWZX_MV_EXPORT") + "/started", "started"))
      return 7;
    QThread::sleep(30);
    return 8;
  }
  QJsonObject reply;
  for (const auto &name : props.keys())
    reply[name] = 0;
  reply["pillar_shift"] = mode == "invalid" ? 999.0 : 2.0;
  reply["intake_top"] = 0.45;
  reply["geometry"] = QJsonDocument::fromJson(R"({
    "patches":[{"surface":"flank","x":48,"u":0.45,"span_x":9,"span_u":0.22,"depth":-0.5}],
    "profiles":[{"part":"side_intake","knots":[{"t":0,"lower":0,"upper":0.95},
        {"t":0.55,"lower":0,"upper":1},{"t":1,"lower":0.15,"upper":0.79}]}],
    "features":["sill_blade"],
    "sections":[{"x":35,"width":0.15,"ridge":0.2,"roof":0},{"x":75,"width":0,"ridge":0,"roof":0}],
    "parts":[{"kind":"side_vent","face":"flank","depth":0.75,
        "points":[{"u":0.31,"v":0.54},{"u":0.38,"v":0.32},{"u":0.37,"v":0.63},{"u":0.31,"v":0.72}]}]
  })").object();
  if (mode == "invalid-curve")
    reply["geometry"] = QJsonDocument::fromJson(R"({
      "patches":[], "features":[], "parts":[], "sections":[], "profiles":[{"part":"side_glass",
        "knots":[{"t":0,"lower":0.1,"upper":0.9},{"t":0.5,"lower":0.7,"upper":0.3},
                 {"t":1,"lower":0,"upper":0.7}]}]
    })").object();
  return write(outPath, QJsonDocument(reply).toJson()) ? 0 : 9;
}

inline bool resultFixture(const QDir &dir, int width = 32)
{
  // A tetrahedron with real geometry, indexed GLB and binary STL.
  const QVector3D v[] = {{0, 0, 0}, {120, 0, 0}, {0, 32, 0}, {0, 0, 24}};
  const int faces[] = {0, 2, 1, 0, 1, 3, 0, 3, 2, 1, 2, 3};
  QByteArray stl(80, ' '), bin;
  QDataStream a(&stl, QIODevice::Append), b(&bin, QIODevice::WriteOnly);
  for (auto *s : {&a, &b}) {
    s->setByteOrder(QDataStream::LittleEndian);
    s->setFloatingPointPrecision(QDataStream::SinglePrecision);
  }
  for (auto p : v)
    b << p.x() << p.y() << p.z();
  for (int i : faces)
    b << quint16(i);
  a << quint32(4);
  for (int i = 0; i < 12; i += 3) {
    a << 0.f << 0.f << 0.f;
    for (int j = 0; j < 3; ++j) {
      auto p = v[faces[i + j]];
      a << p.x() << p.y() << p.z();
    }
    a << quint16(0);
  }
  QByteArray json =
      R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],"meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1}]}],"buffers":[{"byteLength":72}],"bufferViews":[{"buffer":0,"byteLength":48},{"buffer":0,"byteOffset":48,"byteLength":24}],"accessors":[{"bufferView":0,"componentType":5126,"count":4,"type":"VEC3","min":[0,0,0],"max":[120,32,24]},{"bufferView":1,"componentType":5123,"count":12,"type":"SCALAR"}]})";
  while (json.size() % 4)
    json.append(' ');
  QByteArray glb;
  QDataStream g(&glb, QIODevice::WriteOnly);
  g.setByteOrder(QDataStream::LittleEndian);
  g << quint32(0x46546c67) << quint32(2) << quint32(28 + json.size() + bin.size()) << quint32(json.size())
    << quint32(0x4e4f534a);
  g.writeRawData(json.constData(), json.size());
  g << quint32(bin.size()) << quint32(0x004e4942);
  g.writeRawData(bin.constData(), bin.size());
  QFile inputs(dir.filePath("input-sha256.json"));
  if (!inputs.open(QIODevice::ReadOnly))
    return false;
  auto sha = [](const QByteArray &data) {
    return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
  };
  QJsonObject run{{"inputs", QJsonDocument::fromJson(inputs.readAll()).object()},
                  {"output", "raw.glb"},
                  {"size", glb.size()},
                  {"sha256", sha(glb)}};
  QJsonObject topology{{"stl_sha256", sha(stl)},
                       {"stl_readback", QJsonObject{{"triangles", 4},
                                                    {"watertight", true},
                                                    {"winding_consistent", true},
                                                    {"volume", 15360},
                                                    {"extents", QJsonArray{120, width, 24}}}}};
  return write(dir.filePath("raw.glb"), glb) && write(dir.filePath("print.stl"), stl) &&
         write(dir.filePath("run.json"), QJsonDocument(run).toJson()) &&
         write(dir.filePath("topology.json"), QJsonDocument(topology).toJson());
}

inline void record(QQuickWindow *window, RhiViewport *viewport, QVector3D center, const QString &out)
{
  QCOMPARE(window->rendererInterface()->graphicsApi(), QSGRendererInterface::Metal);
  QVERIFY(QDir().mkpath(out));
  // Isolate the actual shared workbench item from the rest of the window.
  QQuickItem stage(window->contentItem());
  stage.setSize({960, 540});
  auto *previous = viewport->parentItem();
  viewport->setParentItem(&stage);
  const auto restore = qScopeGuard([&] {
    viewport->clearCinematicCamera();
    viewport->setParentItem(previous);
  });
  viewport->setFixedColorBufferWidth(1920);
  viewport->setFixedColorBufferHeight(1080);
  viewport->setShowSelectedOutline(false);
  viewport->setNavigatorEnabled(false);
  viewport->setPlateControlsVisible(false);
  QTest::qWait(800);
  QTRY_VERIFY(viewport->isVisible() && viewport->width() > 0);
  qInfo() << "MV stage" << viewport->size() << center;
  QJsonArray poses;
  const bool sample = qEnvironmentVariableIsSet("OWZX_MV_SAMPLE");
  for (int i = 0; i < 150; ++i) {
    if (sample && i != 0 && i != 45 && i != 90 && i != 125 && i != 149)
      continue;
    const double t = std::min(1., i / 137.);
    const double u = t * t * (3 - 2 * t);
    const double angle = (147. - 105. * u) * M_PI / 180.;
    const float distance = 188. - 25. * u;
    const QVector3D target =
        center + QVector3D(13 * u + 12 * u * u * u * std::sin(angle), 0, -12 * u * u * u * std::cos(angle));
    const QVector3D eye =
        center + QVector3D(distance * std::cos(angle), 94. - 82. * u, distance * std::sin(angle));
    viewport->setCinematicCameraPose(eye, target, 0, 32);
    QSignalSpy swapped(window, &QQuickWindow::frameSwapped);
    window->requestUpdate();
    QTRY_VERIFY_WITH_TIMEOUT(!swapped.isEmpty(), 5000);
    auto capture = viewport->grabToImage(QSize(1920, 1080));
    QVERIFY(capture);
    QSignalSpy ready(capture.data(), &QQuickItemGrabResult::ready);
    QTRY_VERIFY_WITH_TIMEOUT(!ready.isEmpty(), 5000);
    auto frame = capture->image();
    QCOMPARE(frame.size(), QSize(1920, 1080));
    QVERIFY(frame.save(QDir(out).filePath(QString("frame_%1.png").arg(i, 3, 10, QChar('0')))));
    poses.append(QJsonObject{{"frame", i},
                             {"eye", QJsonArray{eye.x(), eye.y(), eye.z()}},
                             {"target", QJsonArray{target.x(), target.y(), target.z()}},
                             {"fovY", 32},
                             {"roll", 0}});
  }
  QVERIFY(write(QDir(out).filePath("camera.json"), QJsonDocument(poses).toJson()));
}
} // namespace MultiViewTest
