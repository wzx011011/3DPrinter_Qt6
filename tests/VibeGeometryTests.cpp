#include "core/services/VibeMeshRepair.h"
#include "core/services/VibeSegmentation.h"
#include <libslic3r/MeshBoolean.hpp>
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
    QVERIFY(!segmentExtent(target,view,pickSurface(view,0,square)));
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
  void organicPose()
  {
    PartTarget target;
    target.selected = frame(Slic3r::make_sphere(10.,std::acos(-1.)/64.));
    QVector<SurfaceView> maps;
    previewTarget(target,&maps);
    const auto mask=pickSurface(maps[0],0,{{.3,.3},{.7,.3},{.7,.7},{.3,.7}});
    for (int mode : {4,5,6}) {
      const auto result=sculptPart(target,maps[0],mask,mode,mode==4 ? 3. : -12.,"pose");
      QVERIFY2(result.replacement,qPrintable(result.error));
      const auto &before=target.selected.mesh->its.vertices;
      const auto &after=result.replacement->its.vertices;
      QVERIFY(after.size()>=before.size());
      int changed=0;
      for (size_t i=0; i<before.size(); ++i) {
        if (before[i]==after[i]) continue;
        ++changed;
        const auto &v=before[i];
        QVERIFY(v.y()<0);
        const auto p=maps[0].projection.map(QVector3D(v.x(),v.y(),v.z()));
        QVERIFY(mask.region.constScanLine(int(p.y()))[int(p.x())]);
        if (mode==4) QVERIFY(after[i].norm()<=v.norm()+1e-5);
        if (mode==5) QVERIFY(std::abs(after[i].y()-v.y())<1e-5);
        if (mode==6) QVERIFY(std::abs(after[i].x()-v.x())<1e-5);
      }
      QVERIFY(changed>20);
      QVERIFY(!Slic3r::MeshBoolean::cgal::does_self_intersect(*result.replacement));
      QVERIFY(!sculptPart(target,maps[0],mask,mode,46.,"bad").replacement);
    }
  }

  void segmentReplacement_data()
  {
    QTest::addColumn<bool>("connected");
    QTest::newRow("separate shell") << false;
    QTest::newRow("narrow wrist") << true;
  }
  void segmentReplacement()
  {
    QFETCH(bool,connected);
    auto body=Slic3r::make_cube(20,20,20);
    auto hand=Slic3r::make_cube(8,8,8);
    hand.translate(26,6,6);
    if (connected) {
      auto wrist=Slic3r::make_cube(8,3,3);
      wrist.translate(19,8.5,8.5);
      Slic3r::MeshBoolean::cgal::plus(body,wrist);
      Slic3r::MeshBoolean::cgal::plus(body,hand);
    } else {
      body.merge(hand);
    }
    PartTarget target;
    target.selected=frame(std::move(body));
    QVector<SurfaceView> maps;
    previewTarget(target,&maps);
    const auto &view=maps[0];
    const auto center=view.projection.map(QVector3D(30,6,10));
    const double x=center.x()/view.side, y=center.y()/view.side;
    const auto mask=pickSurface(view,0,{{x-.04,y-.04},{x+.04,y-.04},{x+.04,y+.04},{x-.04,y+.04}});
    QVERIFY(mask.faceCount>0);
    const auto extent=segmentExtent(target,view,mask);
    QVERIFY(extent);
    QVERIFY(std::abs(*extent-(connected ? 11. : 8.))<.4);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto path=dir.filePath("new.stl");
    auto tool=Slic3r::make_cube(7,5,5);
    tool.translate(100,20,30);
    QVERIFY(tool.write_binary(path.toStdString().c_str()));
    const auto result=replaceSegment(target,view,mask,path,"hand");
    QVERIFY2(result.replacement,qPrintable(result.error));
    const auto &mesh=*result.replacement;
    QVERIFY(mesh.stats().manifold());
    QVERIFY(!mesh.is_splittable());
    QVERIFY(!Slic3r::MeshBoolean::cgal::does_self_intersect(mesh));
    QVERIFY(mesh.stats().volume>8100 && mesh.stats().volume<8250);
    QVERIFY(mesh.stats().max.x()>26 && mesh.stats().max.x()<31);
    for (const auto &v : target.selected.mesh->its.vertices) {
      if (v.x()>20) continue;
      QVERIFY(std::find(mesh.its.vertices.begin(),mesh.its.vertices.end(),v)!=mesh.its.vertices.end());
    }
    QCOMPARE(target.selected.mesh->stats().max.x(),34.f);
    const auto all=pickSurface(view,0,{{0,0},{1,0},{1,1},{0,1}});
    QVERIFY(!segmentExtent(target,view,all));
    QVERIFY(!replaceSegment(target,view,all,path,"ambiguous").replacement);
    QVERIFY(!replaceSegment(target,view,mask,path,"loose",Fit::Original).replacement);
    tool.its.indices.pop_back();
    QVERIFY(tool.write_binary(path.toStdString().c_str()));
    QVERIFY(!replaceSegment(target,view,mask,path,"broken").replacement);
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
    QVERIFY(!segmentExtent(target,maps[0],mask));
    for (int mode : {4,5,6})
      QVERIFY(!sculptPart(target,maps[0],mask,mode,3.,"invalid").replacement);
  }
  void repairSmallFolds()
  {
    // X lies inside ACD instead of ABC. The reversed CAX doubles back
    // over ACD. Only the AC diagonal should be replaced, by XD.
    indexed_triangle_set folded;
    folded.vertices = {{0,0,0},{10,0,0},{10,10,0},{0,10,0},{3,6,0},{5,5,-8}};
    folded.indices = {{0,1,4},{1,2,4},{2,0,4},{0,2,3},
                      {1,0,5},{2,1,5},{3,2,5},{0,3,5}};
    auto source = frame(Slic3r::TriangleMesh(folded)).mesh;
    QVERIFY(Slic3r::MeshBoolean::cgal::does_self_intersect(*source));
    QVERIFY(!validEditSolid(*source));
    const auto fixed = prepareEditMesh(source);
    QVERIFY(fixed && fixed != source);
    QVERIFY(source->its.indices == folded.indices && source->its.vertices == folded.vertices);
    QVERIFY(fixed->its.vertices == folded.vertices);
    QCOMPARE(fixed->its.indices.size(),folded.indices.size());
    for (size_t i=0; i<folded.indices.size(); ++i) {
      const auto &face = fixed->its.indices[i];
      if (i == 2 || i == 3) {
        QVERIFY((face.array() == 4).any() && (face.array() == 3).any());
      } else {
        QVERIFY(face == folded.indices[i]);
      }
    }
    QVERIFY(!Slic3r::MeshBoolean::cgal::does_self_intersect(*fixed));
    QCOMPARE(prepareEditMesh(fixed),fixed);

    // Never install a folded STL as the new independent accessory, even
    // when the original part can still be replaced as a whole.
    PartTarget assembly;
    assembly.selected = frame(Slic3r::make_cube(10,10,10));
    assembly.others = {frame(Slic3r::make_cube(20,20,20),8)};
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath("part.stl");
    QVERIFY(source->write_binary(path.toStdString().c_str()));
    QVERIFY(!previewPart(assembly,path,"folded",Fit::Center).replacement);
    QVERIFY(fixed->write_binary(path.toStdString().c_str()));
    QVERIFY(previewPart(assembly,path,"fixed",Fit::Center).replacement);

    // Lifting B leaves a pronounced crease under the coplanar fold.
    // The same flip now discards visible surface despite zero volume delta.
    folded.vertices[1].z() = 4;
    QVERIFY(!prepareEditMesh(frame(Slic3r::TriangleMesh(folded)).mesh));

    auto cube = frame(Slic3r::make_cube(20,20,20));
    QCOMPARE(prepareEditMesh(cube.mesh),cube.mesh);
    auto overlap = Slic3r::make_cube(20,20,20);
    auto second = overlap;
    second.translate(5,5,5);
    overlap.merge(second);
    QVERIFY(!prepareEditMesh(frame(std::move(overlap)).mesh));
    for (auto var : {"OWZX_VIBE_REPAIR_SWORD","OWZX_VIBE_REPAIR_BODY"}) {
      const auto fixture=qEnvironmentVariable(var);
      if (fixture.isEmpty()) continue;
      Slic3r::TriangleMesh original;
      QVERIFY(original.ReadSTLFile(fixture.toStdString().c_str()));
      auto in=frame(std::move(original));
      auto working=prepareEditMesh(in.mesh);
      QVERIFY2(working,var);
      QVERIFY(!Slic3r::MeshBoolean::cgal::does_self_intersect(*working));
      QVERIFY(working->its.vertices==in.mesh->its.vertices);
      QCOMPARE(working->its.indices.size(),in.mesh->its.indices.size());
      int count=0;
      for (size_t i=0;i<working->its.indices.size();++i)
        count+=working->its.indices[i]!=in.mesh->its.indices[i];
      qInfo()<<var<<"changed faces"<<count;
      QCOMPARE(count,QByteArray(var).endsWith("SWORD") ? 2 : 8);
    }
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
