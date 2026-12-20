#include "core/services/VibeSegmentation.h"
#include <libslic3r/MeshBoolean.hpp>
#include <libslic3r/TriangleMesh.hpp>
#include <QtTest>
#include <cmath>
#include <limits>

using namespace OWzx;
namespace {
using Mesh=Slic3r::TriangleMesh;
using Slic3r::Vec3f;
namespace Boolean=Slic3r::MeshBoolean::cgal;
constexpr float angle=.3926990817f;

PartFrame frame(Mesh mesh)
{
  PartFrame result{std::make_shared<Mesh>(std::move(mesh)),{}};
  result.matrix[0]=result.matrix[5]=result.matrix[10]=result.matrix[15]=1;
  return result;
}

Mesh box(float x, float y, float z, float w, float h, float d)
{
  auto result=Slic3r::make_cube(w,h,d);
  result.translate(x,y,z);
  return result;
}

// One watertight mesh. Both the wrist plane and the blade plane run
// through two branches. No global half-space isolates either appendage.
Mesh arms()
{
  auto body=Slic3r::make_cube(18,16,36);
  Boolean::plus(body,box(17,6,25,17,4,4));
  Boolean::plus(body,box(33,4,22,9,8,10));
  Boolean::plus(body,box(17,6,7,34,4,4));
  Boolean::plus(body,box(22,5,3,3,6,12));
  body.rotate_y(-angle);
  return body;
}

Vec3f tilted(float x, float y, float z)
{
  return {std::cos(angle)*x-std::sin(angle)*z,y,std::sin(angle)*x+std::cos(angle)*z};
}

struct Fixture {
  PartTarget target;
  QVector<SurfaceView> maps;
  explicit Fixture(Mesh mesh=arms())
  {
    target.selected=frame(std::move(mesh));
    refresh();
  }
  void refresh()
  {
    maps.clear();
    previewTarget(target,&maps);
  }
  SemanticPoint point(float x, float z, int view=0, float y=8) const
  {
    const auto p=tilted(x,y,z);
    const auto q=maps[view].projection.map(QVector3D(p.x(),p.y(),p.z()));
    return {view,q.toPointF()/maps[view].side};
  }
  SemanticCut cut(float x, float z) const
  {
    return {0,point(x,z-3).point,point(x,z+3).point};
  }
  SemanticHints wrist() const
  {
    return {{point(38,27)},{point(10,18),point(40,9)},{cut(27,27)}};
  }
  SemanticSegment run(const SemanticHints &hints) const
  {
    return segmentSemantic(target,maps,hints);
  }
};

bool marked(const SemanticSegment &segment, const SemanticPoint &sample)
{
  const auto &image=segment.masks.at(sample.view).region;
  return image.constScanLine(int(sample.point.y()*image.height()))[int(sample.point.x()*image.width())]!=0;
}

bool containsVertex(const Mesh &mesh, const Vec3f &p)
{
  return std::find(mesh.its.vertices.begin(),mesh.its.vertices.end(),p)!=mesh.its.vertices.end();
}
}

class VibeSemanticTests : public QObject
{
  Q_OBJECT
private slots:
  void angledWrist()
  {
    const Fixture f;
    QCOMPARE(f.maps.size(),4);
    const auto h=f.wrist();
    const auto fixture=qEnvironmentVariable("OWZX_VIBE_SEGMENT_FIXTURE");
    if (!fixture.isEmpty()) {
      QVERIFY(!QFileInfo::exists(fixture));
      QVERIFY(f.target.selected.mesh->write_binary(fixture.toStdString().c_str()));
      qInfo()<<"Target"<<h.positive[0].point<<"protected"<<h.negative[0].point<<h.negative[1].point
             <<"cut"<<h.cuts[0].a<<h.cuts[0].b;
    }
    QCOMPARE(f.target.selected.mesh->stats().number_of_parts,1);
    const auto segment=f.run(h);
    QVERIFY2(segment.geometry,qPrintable(segment.error));
    QCOMPARE(segment.masks.size(),4);
    QCOMPARE(segment.mask.view,0);
    QVERIFY(segment.extent>15 && segment.extent<20);
    QVERIFY(marked(segment,f.point(38,27)));
    QVERIFY(marked(segment,f.point(30,27)));
    QVERIFY(!marked(segment,f.point(24,27)));
    QVERIFY(!marked(segment,f.point(38,9)));
    QVERIFY(!marked(segment,f.point(9,22)));
    QVERIFY(!segment.mask.overlay.isEmpty());

    QTemporaryDir dir;
    const auto path=dir.filePath("new.stl");
    QVERIFY(box(90,30,45,12,3,3).write_binary(path.toStdString().c_str()));
    const auto result=replaceSegment(f.target,segment,path,"grip");
    QVERIFY2(result.replacement,qPrintable(result.error));
    const auto &mesh=*result.replacement;
    QCOMPARE(result.images.size(),8);
    QVERIFY(mesh.stats().manifold());
    QVERIFY(!mesh.is_splittable());
    QVERIFY(!Boolean::does_self_intersect(mesh));
    const auto delta=f.target.selected.mesh->stats().volume-mesh.stats().volume;
    QVERIFY(delta>700 && delta<750);
    for (const auto &v : f.target.selected.mesh->its.vertices) {
      const float z=-v.x()*std::sin(angle)+v.z()*std::cos(angle);
      const float x=v.x()*std::cos(angle)+v.z()*std::sin(angle);
      if (z<18 || x<20) QVERIFY(containsVertex(mesh,v));
      if (z>20 && x>40) QVERIFY(!containsVertex(mesh,v));
    }
    QVERIFY(!replaceSegment(f.target,segment,path,"unplaced",Fit::Original).replacement);
    // A tool that bridges the wrist but also penetrates the protected blade
    // must not be accepted even though the union would still be one solid.
    auto conflict=box(26,6.5f,8,11,3,21);
    conflict.rotate_y(-angle);
    const auto collisionPath=dir.filePath("collision.stl");
    QVERIFY(conflict.write_binary(collisionPath.toStdString().c_str()));
    QVERIFY(!replaceSegment(f.target,segment,collisionPath,"collision",Fit::Original).replacement);
    PartTarget stale=f.target;
    stale.selected.matrix[12]+=1;
    QVERIFY(!replaceSegment(stale,segment,path,"stale").replacement);
    stale.selected=frame(arms());
    QVERIFY(!replaceSegment(stale,segment,path,"reloaded").replacement);
  }

  void transformedFrame()
  {
    Fixture f;
    auto &matrix=f.target.selected.matrix;
    matrix[0]=1.25;
    matrix[10]=.8;
    matrix[12]=48;
    matrix[13]=-11;
    matrix[14]=23;
    f.refresh();
    const auto project=[&](float x, float z, int view=0) {
      const auto p=tilted(x,8,z);
      QVector3D world(p.x()*matrix[0]+matrix[12],p.y()+matrix[13],p.z()*matrix[10]+matrix[14]);
      return SemanticPoint{view,f.maps[view].projection.map(world).toPointF()/f.maps[view].side};
    };
    const SemanticHints h{{project(38,27),project(38,27,2)},{project(40,9),project(9,18)},
                          {{0,project(27,24).point,project(27,30).point}}};
    const auto segment=f.run(h);
    QVERIFY2(segment.geometry,qPrintable(segment.error));
    QVERIFY(marked(segment,project(38,27,2)));
    QVERIFY(marked(segment,project(30,27)));
    QVERIFY(!marked(segment,project(24,27)));
    QVERIFY(!marked(segment,project(44,9)));
  }

  void bladeAndOcclusion()
  {
    auto mesh=arms();
    auto neighbor=box(33,-7,6,8,3,6);
    neighbor.rotate_y(-angle);
    mesh.merge(neighbor);
    Fixture f(std::move(mesh));
    const auto h=SemanticHints{{f.point(46,9)},{f.point(10,14),f.point(38,27),f.point(38,9)},{f.cut(29,9)}};
    const auto segment=f.run(h);
    QVERIFY2(segment.geometry,qPrintable(segment.error));
    QVERIFY(marked(segment,f.point(46,9)));
    QVERIFY(!marked(segment,f.point(38,9)));
    QVERIFY(!marked(segment,f.point(38,27)));
    QVERIFY(!marked(segment,f.point(24,9)));
    QVERIFY(marked(segment,f.point(38,9,2)));
    auto ambiguous=h;
    ambiguous.positive.append(f.point(38,9));
    QVERIFY(!f.run(ambiguous).geometry);

    auto cover=box(42,-9,5,9,2,8);
    cover.rotate_y(-angle);
    f.target.others.push_back(frame(std::move(cover)));
    f.refresh();
    const SemanticHints hidden{{f.point(46,9)},{f.point(10,14)},{f.cut(29,9)}};
    QVERIFY(!f.run(hidden).geometry);
    const SemanticHints exposed{{f.point(46,9,2)},{f.point(10,14)},{f.cut(29,9)}};
    const auto fromTop=f.run(exposed);
    QVERIFY2(fromTop.geometry,qPrintable(fromTop.error));
    QCOMPARE(fromTop.mask.view,2);
    QVERIFY(!marked(fromTop,f.point(46,9)));
    QVERIFY(marked(fromTop,f.point(46,9,2)));
  }

  void bandBetweenJoints()
  {
    const Fixture f;
    const SemanticHints h{{f.point(26,27)},{f.point(10,14),f.point(38,27)},{f.cut(21,27),f.cut(30,27)}};
    const auto segment=f.run(h);
    QVERIFY2(segment.geometry,qPrintable(segment.error));
    QVERIFY(marked(segment,f.point(26,27)));
    QVERIFY(!marked(segment,f.point(20,27)));
    QVERIFY(!marked(segment,f.point(31,27)));
    QVERIFY(!marked(segment,f.point(38,27)));
    QVERIFY(!marked(segment,f.point(26,9)));
    QTemporaryDir dir;
    const auto path=dir.filePath("sleeve.stl");
    QVERIFY(box(0,0,0,10,3,3).write_binary(path.toStdString().c_str()));
    const auto result=replaceSegment(f.target,segment,path,"sleeve");
    QVERIFY2(result.replacement,qPrintable(result.error));
    QVERIFY(result.replacement->stats().manifold());
    QVERIFY(!result.replacement->is_splittable());
    const auto delta=f.target.selected.mesh->stats().volume-result.replacement->stats().volume;
    QVERIFY(delta>59 && delta<67);
    auto incomplete=h;
    incomplete.negative.removeLast();
    QVERIFY(!f.run(incomplete).geometry);
  }

  void contradictoryEvidence()
  {
    const Fixture f;
    auto reject=[&](const SemanticHints &h) {
      const auto segment=f.run(h);
      QVERIFY(!segment.geometry);
      QVERIFY(!segment.error.isEmpty());
      QVERIFY(segment.masks.isEmpty());
      QCOMPARE(segment.extent,0.);
    };
    auto h=f.wrist();
    h.negative.append(h.positive.front());
    reject(h);
    h=f.wrist();
    h.positive.append(f.point(46,9));
    reject(h);
    h=f.wrist();
    h.negative.clear();
    reject(h);
    h=f.wrist();
    h.positive[0]={0,{.01,.01}};
    reject(h);
    h=f.wrist();
    h.cuts.append(h.cuts.front());
    reject(h);
    h=f.wrist();
    h.cuts[0]=f.cut(27,9);
    reject(h);
    h=f.wrist();
    h.cuts[0]=f.cut(10,18);
    reject(h);
    h=f.wrist();
    h.cuts[0].view=5;
    reject(h);
    h=f.wrist();
    h.cuts[0].a=h.cuts[0].b;
    reject(h);
    h=f.wrist();
    h.positive[0].point.setX(std::numeric_limits<double>::quiet_NaN());
    reject(h);
    auto broken=f.maps;
    broken[0].depth.removeLast();
    QVERIFY(!segmentSemantic(f.target,broken,f.wrist()).geometry);
  }
};
QTEST_GUILESS_MAIN(VibeSemanticTests)
#include "VibeSemanticTests.moc"
