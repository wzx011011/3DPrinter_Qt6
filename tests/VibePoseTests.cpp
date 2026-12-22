#include "core/services/project/BinaryStlFastReader.h"
#include "core/services/VibeMeshRepair.h"
#include "core/services/VibePose.h"
#include "VibePoseFixture.h"
#include <QtTest>
#include <cmath>
#include <limits>

using namespace OWzx;
namespace {
using VibePoseFixture::figure;
using VibePoseFixture::centerAt;
using Slic3r::TriangleMesh;
using Slic3r::Vec3d;
namespace Boolean = Slic3r::MeshBoolean::cgal;

PartFrame frame(TriangleMesh mesh)
{
  PartFrame f{std::make_shared<TriangleMesh>(std::move(mesh)),{}};
  f.matrix[0]=f.matrix[5]=f.matrix[10]=f.matrix[15]=1;
  return f;
}

SurfaceView front(const PartTarget &target)
{
  QVector<SurfaceView> maps;
  previewTarget(target,&maps);
  return maps.at(0);
}

QPointF point(const SurfaceView &view, const Vec3d &world)
{
  const auto p = view.projection.map(QVector3D(world.x(),world.y(),world.z()));
  return QPointF(p.x()/view.side,p.y()/view.side);
}

PoseArm arm(const SurfaceView &view, int sign, const Vec3d &goal)
{
  return {point(view,{12.*sign,0,52}),point(view,{30.*sign,0,52}),
          point(view,{48.*sign,0,52}),point(view,goal),
          -goal.y()*view.projection.row(0).toVector3D().length()/view.side};
}

}

class VibePoseTests : public QObject
{
  Q_OBJECT
  PartTarget target;
  SurfaceView view;

private slots:
  void initTestCase()
  {
    target.selected=frame(figure());
    const auto &mesh = *target.selected.mesh;
    QVERIFY(mesh.stats().manifold());
    QVERIFY(!mesh.is_splittable());
    QVERIFY(!Boolean::does_self_intersect(mesh));
    view=front(target);
  }

  void doubleArm()
  {
    const auto &source = *target.selected.mesh;
    const auto path = qEnvironmentVariable("OWZX_VIBE_POSE_FIXTURE");
    if (!path.isEmpty() && !QFileInfo::exists(path)) {
      QVERIFY(QFileInfo(path).isAbsolute());
      QVERIFY(source.write_binary(path.toStdString().c_str()));
    }
    const Vec3d left(-4,-22,45), right(4,-22,45);
    const auto preview = posePart(target,view,{arm(view,-1,left),arm(view,1,right)},"clasp");
    QVERIFY2(preview.replacement,qPrintable(preview.error));
    QCOMPARE(preview.images.size(),8);
    const auto &posed = *preview.replacement;
    QVERIFY(posed.stats().manifold());
    QVERIFY(!posed.is_splittable());
    QVERIFY(!Boolean::does_self_intersect(posed));
    QVERIFY(posed.its.vertices.size()>=source.its.vertices.size());
    for (int sign : {-1,1}) {
      const Vec3d shoulder(12*sign,0,52);
      const auto elbow = centerAt(source,posed,30*sign);
      const auto fist = centerAt(source,posed,48*sign);
      QVERIFY((fist-(sign<0 ? left : right)).norm()<.001);
      QVERIFY(std::abs((shoulder-elbow).norm()-18)<.001);
      QVERIFY(std::abs((fist-elbow).norm()-18)<.001);
      QVERIFY(elbow.x()*sign>12);
      // The upper-arm cross sections follow the shoulder-elbow line.
      // An angle ramp about a single pivot puts them several mm off it.
      for (double x : {15.,18.,21.}) {
        const Vec3d section = centerAt(source,posed,x*sign);
        const Vec3d expected = shoulder+(elbow-shoulder)*((x-12)/18);
        QVERIFY((section-expected).norm()<.001);
      }
    }
    int frontMoved=0, backMoved=0;
    for (size_t i=0; i<source.its.vertices.size(); ++i) {
      const auto &p = source.its.vertices[i], &q = posed.its.vertices[i];
      if (std::abs(p.x())<=10) QVERIFY(p==q);
      if (p.x()!=48) continue;
      QVERIFY(q.y()<-18);
      QVERIFY(std::abs((q.cast<double>()-right).norm()-3.2)<.001);
      frontMoved += p.y()<-1;
      backMoved += p.y()>1;
    }
    QVERIFY(frontMoved>=5 && backMoved>=5);
  }

  void singleArmMirroredAndScaled()
  {
    PartTarget scene = target;
    scene.selected.matrix[0]=-1.2;
    scene.selected.matrix[5]=.85;
    scene.selected.matrix[12]=7;
    scene.selected.matrix[14]=-20;
    const auto v = front(scene);
    const Vec3d goal(15,-19,24);
    PoseArm input = arm(v,1,goal);
    input.shoulder = point(v,{21.4,0,32});
    input.elbow = point(v,{43,0,32});
    input.wrist = point(v,{64.6,0,32});
    const auto preview=posePart(scene,v,{input},"one");
    QVERIFY2(preview.replacement,qPrintable(preview.error));
    const auto &source=*scene.selected.mesh, &posed=*preview.replacement;
    const Vec3d local = centerAt(source,posed,-48);
    const Vec3d result(7-1.2*local.x(),.85*local.y(),local.z()-20);
    QVERIFY((result-goal).norm()<.001);
    for (size_t i=0; i<source.its.vertices.size(); ++i)
      if (source.its.vertices[i].x()>=-10)
        QVERIFY(source.its.vertices[i]==posed.its.vertices.at(i));
  }

  void importedStlWithRoundedPins_data()
  {
    QTest::addColumn<bool>("atEdge");
    QTest::newRow("arm-side-root") << false;
    QTest::newRow("torso-side-root") << true;
  }

  void importedStlWithRoundedPins()
  {
    QFETCH(bool,atEdge);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto path = dir.filePath("pose.stl");
    QVERIFY(target.selected.mesh->write_binary(path.toStdString().c_str()));
    Slic3r::Model model;
    QVERIFY(ProjectInternal::tryReadBinaryStlFast(path,Slic3r::LoadStrategy::AddDefaultInstances,model,{}));
    auto *volume = model.objects.front()->volumes.front();
    PartTarget scene;
    scene.selected.mesh = volume->mesh_ptr();
    const auto world = volume->get_transformation().get_matrix();
    std::copy_n(world.matrix().data(),16,scene.selected.matrix.begin());
    const auto v = front(scene);
    const PoseArm left = atEdge ?
      PoseArm{{.417,.394},{.248,.394},{.098,.394},{.465,.45},.18} :
      PoseArm{{.39922,.39402},{.24805,.39402},{.09687,.39402},{.46641,.45281},.18477};
    const PoseArm right = atEdge ?
      PoseArm{{.583,.394},{.752,.394},{.902,.394},{.535,.45},.18} :
      PoseArm{{.60078,.39402},{.75195,.39402},{.90313,.39402},{.53359,.45281},.18477};
    const auto result = posePart(scene,v,{left,right},"import");
    QVERIFY2(result.replacement,qPrintable(result.error));
    for (int sign : {-1,1}) {
      const auto fist = centerAt(*scene.selected.mesh,*result.replacement,48*sign);
      const auto &input = sign<0 ? left : right;
      const double width = 102.4/.86;
      const Vec3d expected((input.target.x()-.5)*width,-width*input.towardCamera,
                           37+(.52-input.target.y())*width);
      // The rounded landmark can miss the exact fist centre. A rigid hand
      // preserves this offset while transporting it to the goal.
      const Vec3d marked((input.wrist.x()-.5)*width,0,37+(.52-input.wrist.y())*width);
      const double offset = (marked-Vec3d(48*sign,0,52)).norm();
      QVERIFY(std::abs((world*fist-expected).norm()-offset)<.001);
      for (size_t i=0; i<scene.selected.mesh->its.vertices.size(); ++i)
        if (std::abs(scene.selected.mesh->its.vertices[i].x())<=10)
          QVERIFY(scene.selected.mesh->its.vertices[i]==result.replacement->its.vertices[i]);
    }
  }

  void initiallyBentArm()
  {
    // The original forearm already slopes down. Its old and new bend
    // planes differ, so rotating the whole arm about a single axis fails.
    auto geometry = target.selected.mesh->its;
    for (auto &p : geometry.vertices)
      if (p.x()>30) p.z() -= (p.x()-30)*.5f;
    PartTarget scene;
    scene.selected = frame(TriangleMesh(std::move(geometry)));
    const auto v = front(scene);
    const Vec3d goal(37,-19,47);
    auto input = arm(v,1,goal);
    input.wrist = point(v,{48,0,43});
    const auto preview = posePart(scene,v,{input},"bent");
    QVERIFY2(preview.replacement,qPrintable(preview.error));
    const auto &source = *scene.selected.mesh, &posed = *preview.replacement;
    const auto fist = centerAt(source,posed,48);
    QVERIFY((fist-goal).norm()<.001);
    const auto forearm = centerAt(source,posed,42);
    QVERIFY(std::abs((fist-forearm).norm()-std::sqrt(45.))<.001);
    QVERIFY(!Boolean::does_self_intersect(posed));
  }

  void invalidAndAmbiguous()
  {
    const PoseArm a = arm(view,1,{4,-22,45});
    auto fails = [&](const QVector<PoseArm> &arms) {
      const auto r = posePart(target,view,arms,"invalid");
      return !r.replacement && r.images.isEmpty() && !r.error.isEmpty();
    };
    QVERIFY(fails({}));
    QVERIFY(fails({a,a}));
    QVERIFY(fails({a,a,a}));
    QVERIFY(fails({arm(view,1,{4,-42,45})})); // Out of reach.
    QVERIFY(fails({arm(view,1,{28,0,52})})); // Infinitely many bend planes.
    auto b=a;
    b.elbow=b.wrist;
    QVERIFY(fails({b}));
    b=a;
    b.wrist=QPointF(.02,.02);
    QVERIFY(fails({b}));
    b=a;
    b.towardCamera=std::numeric_limits<double>::quiet_NaN();
    QVERIFY(fails({b}));
    b=a;
    b.shoulder=point(view,{0,0,66});
    QVERIFY(fails({b}));
    auto scene=target;
    scene.selected.matrix[5]=0;
    QVERIFY(!posePart(scene,view,{a},"singular").replacement);
  }

  void collisionIsAtomic()
  {
    const auto left=arm(view,-1,{0,-22,45}), right=arm(view,1,{0,-22,45});
    QVERIFY(posePart(target,view,{left},"left").replacement);
    QVERIFY(posePart(target,view,{right},"right").replacement);
    const auto overlap = posePart(target,view,{left,right},"overlap");
    QVERIFY(!overlap.replacement && overlap.images.isEmpty());
    auto obstacle = Slic3r::make_cube(8,8,8);
    obstacle.translate(0,-26,41);
    PartTarget scene = target;
    scene.others.push_back(frame(std::move(obstacle)));
    const auto v = front(scene);
    QVERIFY(!posePart(scene,v,{arm(v,1,{4,-22,45})},"obstacle").replacement);
    const auto clear = posePart(scene,v,{arm(v,-1,{-4,-22,45})},"clear");
    QVERIFY2(clear.replacement,qPrintable(clear.error));
  }

  void occlusionAndAmbiguousDepth()
  {
    PartTarget scene = target;
    auto plate = Slic3r::make_cube(6,1,8);
    plate.translate(27,-8,48);
    scene.others.push_back(frame(plate));
    const auto obscured = front(scene);
    QVERIFY(!posePart(scene,obscured,{arm(obscured,1,{4,-22,45})},"hidden").replacement);
    // A separate layer behind the elbow inside the same part is
    // visible in neither the colour buffer nor the first-hit map.
    plate.translate(0,15,0);
    TriangleMesh layered = *target.selected.mesh;
    layered.merge(plate);
    scene.others.clear();
    scene.selected=frame(std::move(layered));
    const auto v = front(scene);
    QVERIFY(!posePart(scene,v,{arm(v,1,{4,-22,45})},"layers").replacement);
    const auto clear = posePart(scene,v,{arm(v,-1,{-4,-22,45})},"clear");
    QVERIFY2(clear.replacement,qPrintable(clear.error));
  }

  void layeredWrist_data()
  {
    QTest::addColumn<double>("gap");
    QTest::addColumn<bool>("broad");
    QTest::newRow("background-behind-thin-hand") << 6. << false;
    QTest::newRow("background-behind-short-forearm") << 6. << true;
    QTest::newRow("unresolved-layer") << .1 << true;
  }

  void layeredWrist()
  {
    QFETCH(double,gap);
    QFETCH(bool,broad);
    auto body = *target.selected.mesh;
    auto background = Slic3r::make_cube(6,1,8);
    background.translate(45,float(3.2+gap),48);
    body.merge(background);
    PartTarget scene;
    scene.selected = frame(std::move(body));
    const auto v = front(scene);
    const Vec3d goal = broad ? Vec3d(41+7*std::cos(.53),-7*std::sin(.53),52) : Vec3d(4,-22,45);
    PoseArm request = arm(v,1,goal);
    if (broad) {
      request.shoulder = point(v,{35.5,0,52});
      request.elbow = point(v,{41,0,52});
    }
    const auto result = posePart(scene,v,{request},"visible hand");
    if (gap<1) {
      QVERIFY(!result.replacement && result.images.isEmpty() && !result.error.isEmpty());
      return;
    }
    QVERIFY2(result.replacement,qPrintable(result.error));
    const auto &source = *scene.selected.mesh, &posed = *result.replacement;
    QVERIFY(posed.stats().manifold());
    QVERIFY(!Boolean::does_self_intersect(posed));
    Vec3d witnesses = Vec3d::Zero();
    int count=0;
    for (size_t i=0; i<source.its.vertices.size(); ++i) {
      const auto &p = source.its.vertices[i], &q = posed.its.vertices.at(i);
      if (p.x() <= (broad ? 41 : 10) || p.y()>8) QVERIFY(p==q);
      if (p.x()==48 && std::abs(std::abs(p.y())-3.2f)<1e-4f) {
        witnesses+=q.cast<double>();
        ++count;
      }
    }
    QCOMPARE(count,2);
    QVERIFY((.5*witnesses-goal).norm()<.001);
  }

  void importedLayeredWrist_data()
  {
    QTest::addColumn<bool>("vertical");
    QTest::newRow("raised-inward") << false;
    QTest::newRow("raised-vertical") << true;
  }

  void importedLayeredWrist()
  {
    QFETCH(bool,vertical);
    const auto path = qEnvironmentVariable("OWZX_VIBE_POSE_SOURCE");
    if (path.isEmpty()) return;
    QVERIFY(QFileInfo(path).isAbsolute());
    auto source = std::make_shared<TriangleMesh>();
    QVERIFY(source->ReadSTLFile(path.toStdString().c_str()));
    PartTarget scene;
    scene.selected=frame(TriangleMesh{});
    scene.selected.mesh=prepareEditMesh(source);
    QVERIFY(scene.selected.mesh);
    const auto v = front(scene);
    const PoseArm request = vertical
        ? PoseArm{{.6771,.5833},{.7104,.6146},{.7333,.6875},{.7333,.6422},.0272}
        : PoseArm{{.663,.573},{.706,.615},{.735,.688},{.710,.640},.029};
    const auto result=posePart(scene,v,{request},"raised fist");
    QVERIFY2(result.replacement,qPrintable(result.error));
    const auto &posed=*result.replacement;
    QVERIFY(posed.stats().manifold());
    QVERIFY(!Boolean::does_self_intersect(posed));
    QVERIFY(posed.its.vertices.size()>=source->its.vertices.size());
    int moved=0;
    for (size_t i=0; i<source->its.vertices.size(); ++i) {
      const auto &p=source->its.vertices[i];
      if (p==posed.its.vertices[i]) continue;
      ++moved;
      // All the original vertices outside the wrist and lower sleeve,
      // including the garment behind the hand, must be byte-for-byte fixed.
      QVERIFY(p.x()>18 && p.x()<31 && p.y()>-12 && p.y()<1 && p.z()>-23 && p.z()<-10);
    }
    QVERIFY(moved>1000);
    // Independent front/back landmarks on the original triangulation.
    Vec3d displacement=Vec3d::Zero();
    for (bool front : {true,false}) {
      const Vec3d expected = vertical ? Vec3d(25.741,front ? -9.881 : -1.496,-18.481)
                                     : Vec3d(25.928,front ? -9.896 : -1.484,-18.536);
      size_t nearest=0;
      double distance=std::numeric_limits<double>::max();
      for (size_t i=0; i<source->its.vertices.size(); ++i) {
        const double d=(source->its.vertices[i].cast<double>()-expected).norm();
        if (d<distance) { nearest=i; distance=d; }
      }
      QVERIFY(distance<.3);
      displacement+=.5*(posed.its.vertices[nearest]-source->its.vertices[nearest]).cast<double>();
    }
    qInfo()<<"Original vertices moved"<<moved<<"wrist delta (mm)"
           <<displacement.x()<<displacement.y()<<displacement.z();
    const Vec3d goal = vertical ? Vec3d(0,-3.001,4.998) : Vec3d(-2.758,-3.2,5.296);
    QVERIFY((displacement-goal).norm()<.2);
  }

  void mechanicalClawArm()
  {
    // Articulated arm with a broad wrist turret and long multi-finger claw
    // extending >1.0*b past the wrist must move rigidly without rejecting
    // or self-intersecting, while keeping the torso byte-for-byte fixed.
    auto body = *target.selected.mesh;
    auto palm = Slic3r::make_cube(6, 5, 6);
    palm.translate(47, -2.5f, 49);
    Boolean::plus(body, palm);
    for (float dz : {-3.0f, 3.0f}) {
      auto finger = Slic3r::make_cube(16, 2.2f, 2.0f);
      finger.translate(52, -1.1f, 51 + dz);
      Boolean::plus(body, finger);
    }
    PartTarget scene;
    scene.selected = frame(std::move(body));
    const auto v = front(scene);
    const Vec3d goal(36, 0, 74);
    const auto res = posePart(scene, v, {arm(v, 1, goal)}, "claw wave");
    QVERIFY2(res.replacement, qPrintable(res.error));
    const auto &source = *scene.selected.mesh, &posed = *res.replacement;
    QVERIFY(posed.stats().manifold());
    QVERIFY(!posed.is_splittable());
    QVERIFY(!Boolean::does_self_intersect(posed));
    for (size_t i = 0; i < source.its.vertices.size(); ++i)
      if (source.its.vertices[i].x() <= 10)
        QVERIFY(source.its.vertices[i] == posed.its.vertices.at(i));
    // Verify claw fingertips moved upward rigidly with the wrist.
    double maxTipZ = -1e9;
    for (size_t i = 0; i < source.its.vertices.size(); ++i)
      if (source.its.vertices[i].x() >= 67.5f)
        maxTipZ = std::max(maxTipZ, double(posed.its.vertices.at(i).z()));
    QVERIFY(maxTipZ > 82.0);
  }
};
QTEST_GUILESS_MAIN(VibePoseTests)
#include "VibePoseTests.moc"
