#include "core/services/VibePartEdit.h"
#include <libslic3r/TriangleMesh.hpp>
#include <QtTest>
using namespace OWzx;

static PartFrame frame(Slic3r::TriangleMesh mesh, double x = 0)
{
  PartFrame f{std::make_shared<Slic3r::TriangleMesh>(std::move(mesh)), {}};
  f.matrix[0] = f.matrix[5] = f.matrix[10] = f.matrix[15] = 1;
  f.matrix[12] = x;
  return f;
}

class VibeGeometryTests : public QObject
{
  Q_OBJECT
private slots:
  void frontSurfaceOnly()
  {
    PartTarget target;
    target.selected = frame(Slic3r::make_cube(20,20,20));
    QVector<SurfaceView> maps;
    QCOMPARE(previewTarget(target, &maps).size(), 4);
    const auto &view = maps.front();
    const QPolygonF square{{.31,.31},{.69,.31},{.69,.69},{.31,.69}};
    QCOMPARE(pickSurface(view, 0, square).faceCount, 2);
    QCOMPARE(pickSurface(view, 0, {{0,0},{.02,0},{.02,.02}}).faceCount, 0);
    const auto &mesh = target.selected.mesh->its;
    for (int id : view.faces) {
      if (id >= 0)
        for (int i : mesh.indices[id]) QCOMPARE(mesh.vertices[i].y(), 0.f);
    }
    auto cover = frame(Slic3r::make_cube(20,1,20));
    cover.matrix[13] = -5;
    target.others.push_back(cover);
    maps.clear();
    previewTarget(target, &maps);
    QCOMPARE(pickSurface(maps.front(), 0, square).faceCount, 0);
    QVERIFY(pickSurface(maps.back(), 3, square).faceCount > 0);
  }
  void localDeformation()
  {
    PartTarget target;
    target.selected = frame(Slic3r::make_cube(20,2,20));
    QVector<SurfaceView> maps;
    previewTarget(target, &maps);
    const auto mask = pickSurface(maps[0],0,{{.32,.32},{.68,.32},{.68,.68},{.32,.68}});
    for (int mode : {0,1,2,3}) {
      const auto result = sculptPart(target, maps[0], mask, mode, 1., "panel");
      QVERIFY2(result.replacement, qPrintable(result.error));
      const auto &m = *result.replacement;
      QVERIFY(m.stats().manifold());
      QVERIFY(m.its.vertices.size()>8);
      for (int i=0; i<8; ++i)
        QVERIFY(m.its.vertices[i] == target.selected.mesh->its.vertices[i]);
      if (mode<2) {
        bool changed = false;
        for (const auto &v : m.its.vertices) {
          if (v.y()==0 || v.y()==2) continue;
          QVERIFY(v.x()>4 && v.x()<16 && v.z()>4 && v.z()<16);
          QVERIFY(mode==0 ? v.y()<0 : v.y()>0);
          changed = true;
        }
        QVERIFY(changed);
      }
    }
    QVERIFY(!sculptPart(target, maps[0], mask, 1, 5., "bad").replacement);
  }
  void denseVisibleSurface()
  {
    PartTarget target;
    target.selected = frame(Slic3r::make_sphere(20., std::acos(-1.)/90.));
    // A small detail inside a large assembly. Many visible triangles fall
    // between pixels, but the lasso must still deform a continuous patch.
    auto backing = frame(Slic3r::make_cube(200,1,200), -100);
    backing.matrix[13] = 30;
    backing.matrix[14] = -100;
    target.others.push_back(backing);
    QVector<SurfaceView> maps;
    previewTarget(target, &maps);
    const auto mask = pickSurface(maps[0], 0, {{.45,.47},{.55,.47},{.55,.57},{.45,.57}});
    QVERIFY(mask.faceCount > 100);
    const auto result = sculptPart(target, maps[0], mask, 0, 1., "detail");
    QVERIFY2(result.replacement, qPrintable(result.error));
    const auto &before = target.selected.mesh->its.vertices;
    const auto &after = result.replacement->its.vertices;
    QCOMPARE(before.size(), after.size());
    int core = 0;
    for (size_t i = 0; i < before.size(); ++i) {
      const auto &p = before[i];
      if (p.y() >= 0 || std::max(std::abs(p.x()),std::abs(p.z())) > 12.)
        QVERIFY(p == after[i]);
      if (p.y() < 0 && std::max(std::abs(p.x()),std::abs(p.z())) < 2.) {
        QVERIFY(p.y()-after[i].y() > .8f);
        ++core;
      }
    }
    QVERIFY(core > 20);

    // No pixel centre sees this narrow bar, but it covers the front pole.
    auto bar = frame(Slic3r::make_cube(.1,1,4), -.05);
    bar.matrix[13] = -30;
    bar.matrix[14] = -2;
    target.others.push_back(bar);
    maps.clear();
    previewTarget(target, &maps);
    const auto masked = pickSurface(maps[0], 0, {{.45,.47},{.55,.47},{.55,.57},{.45,.57}});
    QCOMPARE(masked.faceCount, mask.faceCount);
    const auto blocked = sculptPart(target, maps[0], masked, 0, 1., "covered");
    QVERIFY2(blocked.replacement, qPrintable(blocked.error));
    const auto pole = std::min_element(before.begin(), before.end(),
        [](const auto &a, const auto &b) { return a.y() < b.y(); });
    QVERIFY(*pole == blocked.replacement->its.vertices[pole-before.begin()]);
    const auto fixture = qEnvironmentVariable("OWZX_VIBE_DENSE_STL");
    if (fixture.isEmpty()) return;
    Slic3r::TriangleMesh panda;
    QVERIFY(panda.ReadSTLFile(fixture.toStdString().c_str()));
    target.others.clear();
    target.selected = frame(std::move(panda));
    maps.clear();
    previewTarget(target, &maps);
    const auto nose = pickSurface(maps[0], 0, {{.505,.4},{.555,.4},{.555,.45},{.505,.45}});
    QVERIFY(nose.faceCount > 20);
    const auto detail = sculptPart(target, maps[0], nose, 0, .3, "nose");
    QVERIFY2(detail.replacement, qPrintable(detail.error));
    const auto &body = target.selected.mesh->its.vertices;
    const auto &changed = detail.replacement->its.vertices;
    size_t count = 0;
    for (size_t i=0; i<body.size(); ++i) {
      if (body[i] == changed[i]) continue;
      QVERIFY(body[i].y() < 0.f);
      const auto p = maps[0].projection.map(QVector3D(body[i].x(),body[i].y(),body[i].z()));
      QVERIFY(nose.region.constScanLine(int(p.y()))[int(p.x())] != 0);
      ++count;
    }
    qInfo() << "Dense detail" << body.size() << "vertices," << count << "moved in mask";
    QVERIFY(count > 20);
  }
  void rejectExistingSelfIntersections()
  {
    auto original = Slic3r::make_cube(20,20,20);
    auto overlap = Slic3r::make_cube(20,20,20);
    overlap.translate(5,5,5);
    original.merge(overlap);
    const auto fixture = qEnvironmentVariable("OWZX_VIBE_SELF_INTERSECTING_STL");
    if (!fixture.isEmpty()) {
      original = {};
      QVERIFY(original.ReadSTLFile(fixture.toStdString().c_str()));
    }
    PartTarget target;
    target.selected = frame(std::move(original));
    QVector<SurfaceView> maps;
    previewTarget(target, &maps);
    const auto mask = pickSurface(maps[0], 0, {{.3,.3},{.7,.3},{.7,.7},{.3,.7}});
    QVERIFY(mask.faceCount > 0);
    const auto result = sculptPart(target, maps[0], mask, 0, .3, "detail");
    QVERIFY(!result.replacement);
    QVERIFY(result.error.contains(QStringLiteral("自交")));
  }
  void strongestJoint()
  {
    PartTarget target;
    target.selected = frame(Slic3r::make_cube(30, 4, 4), 10);
    target.others = {frame(Slic3r::make_cube(2, 4, 4), 9),
                     frame(Slic3r::make_cube(5, 4, 4), 33)};
    auto joint = partContact(target);
    QVERIFY(std::abs(joint.point[0] - 25.5) < .2);
    QVERIFY(std::abs(joint.volume - 80.) < 3);
    auto candidate = Slic3r::make_cube(15, 2, 2);
    candidate.translate(200, 45, -10);
    QVERIFY(attachPart(target, candidate, joint));
    QVERIFY(std::abs(candidate.stats().max.x() - 27.75) < .2);
    target.others.resize(1);
    target.others[0].matrix[12] = -50;
    QVERIFY(!attachPart(target, candidate, partContact(target)));
  }
};
QTEST_GUILESS_MAIN(VibeGeometryTests)
#include "VibeGeometryTests.moc"
