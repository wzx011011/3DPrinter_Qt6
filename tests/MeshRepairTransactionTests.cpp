#include <libslic3r/MeshBoolean.hpp>
#include <libslic3r/MeshRepair.hpp>
#include <libslic3r/Model.hpp>
#include <libslic3r/TriangleSelector.hpp>

#include "IsolatedTestProfile.h"
#include "core/services/ProjectService.h"
#include "core/services/SliceService.h"
#include "core/services/UndoRedoManager.h"
#include "core/util/UiSettings.h"
#include "core/viewmodels/EditorViewModel.h"

#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QtTest>

namespace {
using Mesh = Slic3r::TriangleMesh;
using Volume = Slic3r::ModelVolume;

Mesh openBox()
{
  auto its = Slic3r::its_make_cube(20, 20, 20);
  its.indices.erase(its.indices.begin(), its.indices.begin() + 2);
  return Mesh(std::move(its));
}

// OrcaSlicer test_mesh_repair.cpp: two triangles enclose no volume.
Mesh sheet()
{
  indexed_triangle_set its;
  its.vertices = {{0,0,0}, {10,0,0}, {10,10,0}, {0,10,0}};
  its.indices = {{0,1,2}, {0,2,3}};
  return Mesh(std::move(its));
}

void paint(Volume &v)
{
  Slic3r::TriangleSelector selector(v.mesh());
  for (int f = 0; f < int(v.mesh().facets_count()); ++f)
    selector.set_facet(f, Slic3r::EnforcerBlockerType::ENFORCER);
  v.supported_facets.set(selector);
  v.seam_facets.set(selector);
  v.fuzzy_skin_facets.set(selector);
  v.texture_displacement_facet(7).set(selector);
  selector.set_facet(0, Slic3r::EnforcerBlockerType::Extruder2);
  v.mmu_segmentation_facets.set(selector);
  v.texture_uv.resize(v.mesh().facets_count() * 3, Slic3r::Vec2f(.25f, .75f));
}

struct Scene {
  ProjectService project;
  SliceService slice{&project};
  UndoRedoManager undo;
  EditorViewModel editor{&project, &slice};

  Scene() { editor.setUndoRedoManager(&undo); }

  Volume *part(int obj, int index = 0)
  {
    return project.rawModel()->objects.at(obj)->volumes.at(index);
  }

  void setMesh(int obj, Mesh mesh, int partIndex = 0)
  {
    part(obj, partIndex)->set_mesh(std::move(mesh));
    project.rawModel()->objects.at(obj)->invalidate_bounding_box();
  }

  void selectFirst()
  {
    editor.rebuildAndNotify();
    editor.selectObject(0);
  }
};

void verifySolid(const Mesh &mesh)
{
  QCOMPARE(Slic3r::its_num_open_edges(mesh.its), size_t(0));
  QVERIFY(qAbs(Slic3r::its_volume(mesh.its) - 8000.f) < .1f);
  const auto surface = Slic3r::MeshBoolean::cgal::triangle_mesh_to_cgal(mesh);
  QVERIFY(surface);
  QVERIFY(!Slic3r::MeshBoolean::cgal::does_self_intersect(*surface));
  QVERIFY(Slic3r::MeshBoolean::cgal::does_bound_a_volume(*surface));
}

QQuickItem *visibleAction(QQuickItem *item, const QString &name)
{
  if (!item->isVisible())
    return nullptr;
  if (item->objectName() == name)
    return item;
  for (auto *child : item->childItems())
    if (auto *found = visibleAction(child, name))
      return found;
  return nullptr;
}

QQuickItem *visibleSubMenuItem(QQuickItem *item, const QString &subMenuName)
{
  if (!item->isVisible())
    return nullptr;
  QObject *sub = item->property("subMenu").value<QObject *>();
  if (sub && sub->objectName() == subMenuName)
    return item;
  for (auto *child : item->childItems())
    if (auto *found = visibleSubMenuItem(child, subMenuName))
      return found;
  return nullptr;
}
} // namespace

class MeshRepairTransactionTests final : public QObject
{
  Q_OBJECT
  QTemporaryDir profile;

  // Exercise the production parser and per-plate result store, including
  // the previous-G-code preview source and its invalidation path.
  bool seedPreview(Scene &s, int plate = 0)
  {
    if (!s.project.setCurrentPlateIndex(plate))
      return false;
    QFile gcode(profile.filePath(QStringLiteral("plate-%1.gcode").arg(plate)));
    if (!gcode.open(QIODevice::WriteOnly))
      return false;
    gcode.write("; synthetic repair preview\nG90\nM82\nG92 E0\nG1 Z0.2 F1000\n"
                "G1 X10 Y10 F1800\nG1 X30 Y10 E1\nG1 X30 Y30 E2\nG1 X10 Y30 E3\n");
    gcode.close();
    QSignalSpy done(&s.slice, &SliceService::sliceFinished);
    QSignalSpy failed(&s.slice, &SliceService::sliceFailed);
    if (!s.slice.loadGCodeFromPrevious(gcode.fileName())
        || !QTest::qWaitFor([&] { return done.count() || failed.count(); }, 30000))
      return false;
    return failed.isEmpty() && s.slice.hasPlateResult(plate)
           && s.slice.plateResultId(plate) && s.slice.outputPath() == gcode.fileName();
  }

private slots:
  void initTestCase()
  {
    QVERIFY(installIsolatedTestProfile(profile));
    extern void qml_register_types_OWzx();
    qml_register_types_OWzx();
  }

  void init()
  {
    OWzx::uiSettings().setValue(QStringLiteral("keep_painting"), false);
  }

  void failureIsAtomic_data()
  {
    QTest::addColumn<bool>("twoObjects");
    QTest::newRow("two-parts") << false;
    QTest::newRow("two-objects") << true;
  }

  void failureIsAtomic()
  {
    QFETCH(bool, twoObjects);
    Scene s;
    QCOMPARE(s.project.addPrimitiveToPlate(0), 0);
    s.setMesh(0, openBox());
    auto *first = s.part(0);
    paint(*first);
    auto *host = s.project.rawModel()->objects.front();
    if (twoObjects) {
      QCOMPARE(s.project.addPrimitiveToPlate(0), 1);
      s.setMesh(1, sheet());
    } else {
      QVERIFY(host->add_volume(sheet(), Slic3r::ModelVolumeType::MODEL_PART, false));
    }
    auto *last = twoObjects ? s.part(1) : s.part(0, 1);
    s.selectFirst();
    if (twoObjects)
      s.editor.toggleSourceObjectSelection(1);
    QCOMPARE(s.editor.selectedObjectCount(), twoObjects ? 2 : 1);
    QVERIFY(s.editor.renameObject(0, QStringLiteral("redo-after-repair-failure")));
    s.undo.undo();
    QVERIFY(s.undo.canRedo());
    QVERIFY(seedPreview(s));

    const auto oldResult = s.slice.plateResultId(0);
    const auto oldScene = s.editor.sceneRenderStore()->sceneSnapshot();
    const auto fingerprint = s.project.projectStateFingerprint();
    const auto firstMesh = first->mesh_ptr(), lastMesh = last->mesh_ptr();
    const auto oldHull = first->get_convex_hull_shared_ptr();
    const auto firstId = first->id(), lastId = last->id();
    const auto uv = first->texture_uv;
    const auto texture = first->texture_displacement_facet(7).get_data();
    const auto fuzzy = first->fuzzy_skin_facets.get_data();
    const auto paintTime = first->supported_facets.timestamp();
    const auto plates = s.project.platesForObjectInstances(0);
    const auto pose = s.project.objectInstanceMatrix(0);
    const int count = s.undo.stack()->count();
    const int cursor = s.undo.stack()->index();
    QSignalSpy changes(&s.project, &ProjectService::projectChanged);
    QSignalSpy result(&s.editor, &EditorViewModel::objectRepairFinished);
    QVERIFY(!(twoObjects ? s.editor.fixMeshSelected() : s.editor.repairSelectedObject()));
    QCOMPARE(result.count(), 1);
    QVERIFY(!result.front()[0].toBool());
    QCOMPARE(result.front()[1].toInt(), 8);
    QCOMPARE(result.front()[2].toInt(), 8);
    QVERIFY(!result.front()[3].toString().isEmpty());
    QVERIFY(!s.project.lastError().isEmpty());
    QCOMPARE(changes.count(), 0);
    QCOMPARE(s.project.projectStateFingerprint(), fingerprint);
    QVERIFY(first->mesh_ptr() == firstMesh && last->mesh_ptr() == lastMesh);
    QVERIFY(first->id() == firstId && last->id() == lastId);
    QVERIFY(first->get_convex_hull_shared_ptr() == oldHull);
    QCOMPARE(Slic3r::its_num_open_edges(first->mesh().its), size_t(4));
    QCOMPARE(last->mesh().facets_count(), size_t(2));
    QVERIFY(first->texture_uv == uv && first->texture_displacement_facet(7).get_data() == texture);
    QVERIFY(first->fuzzy_skin_facets.get_data() == fuzzy);
    QCOMPARE(first->supported_facets.timestamp(), paintTime);
    QCOMPARE(s.project.platesForObjectInstances(0), plates);
    QVERIFY(s.project.objectInstanceMatrix(0) == pose);
    QCOMPARE(s.undo.stack()->count(), count);
    QCOMPARE(s.undo.stack()->index(), cursor);
    QVERIFY(s.editor.sceneRenderStore()->sceneSnapshot() == oldScene);
    QCOMPARE(s.slice.plateResultId(0), oldResult);
    QVERIFY(s.slice.hasPlateResult(0));
    s.undo.redo();
    QCOMPARE(s.project.objectNames().front(), QStringLiteral("redo-after-repair-failure"));
  }

  void closedSelfIntersectionIsNotACleanNoOp()
  {
    Scene s;
    QCOMPARE(s.project.addPrimitiveToPlate(0), 0);
    // VibeGeometryTests::repairSmallFolds: a closed, coplanar fold.
    // This exceeds the upstream repairer's local intersection budget.
    indexed_triangle_set folded;
    folded.vertices = {{0,0,0},{10,0,0},{10,10,0},{0,10,0},{3,6,0},{5,5,-8}};
    folded.indices = {{0,1,4},{1,2,4},{2,0,4},{0,2,3},
                      {1,0,5},{2,1,5},{3,2,5},{0,3,5}};
    s.setMesh(0, Mesh(std::move(folded)));
    s.selectFirst();
    const auto original = s.part(0)->mesh_ptr();
    QCOMPARE(s.editor.selectedObjectOpenEdges(), 0);
    QVERIFY(Slic3r::MeshBoolean::cgal::does_self_intersect(*original));
    QSignalSpy finished(&s.editor, &EditorViewModel::objectRepairFinished);
    QVERIFY(!s.editor.repairSelectedObject());
    QCOMPARE(finished.count(), 1);
    QVERIFY(!finished.front()[0].toBool());
    QVERIFY(!finished.front()[3].toString().isEmpty());
    QVERIFY(original == s.part(0)->mesh_ptr());
    QVERIFY(!s.undo.canUndo());
  }

  void crossingShellsCannotPublishEvenAfterHoleFilling_data()
  {
    QTest::addColumn<bool>("open");
    QTest::newRow("unchanged-crossing-shells") << false;
    QTest::newRow("hole-filled-but-still-crossing") << true;
  }

  void crossingShellsCannotPublishEvenAfterHoleFilling()
  {
    QFETCH(bool, open);
    auto its = Slic3r::its_make_cube(20, 20, 20);
    if (open)
      its.indices.erase(its.indices.begin(), its.indices.begin() + 2);
    auto second = Slic3r::its_make_cube(20, 20, 20);
    for (auto &v : second.vertices)
      v += Slic3r::Vec3f(7.f, 8.f, 9.f);
    Slic3r::its_merge(its, second);
    Scene s;
    QCOMPARE(s.project.addPrimitiveToPlate(0), 0);
    s.setMesh(0, Mesh(std::move(its)));
    s.selectFirst();
    const auto source = s.part(0)->mesh_ptr();
    const int edges = open ? 4 : 0;
    QCOMPARE(s.editor.selectedObjectOpenEdges(), edges);

    // This is an explicit engine success. Its winding rule preserves
    // crossing shells, including after the open shell was closed.
    Mesh engineOutput = *source;
    Slic3r::MeshRepairStats stats;
    QVERIFY(Slic3r::repair_mesh(engineOutput, &stats));
    QCOMPARE(stats.modified, open);
    QCOMPARE(Slic3r::its_num_open_edges(engineOutput.its), size_t(0));
    QVERIFY(Slic3r::MeshBoolean::cgal::does_self_intersect(engineOutput));

    QSignalSpy result(&s.editor, &EditorViewModel::objectRepairFinished);
    QVERIFY(!s.editor.repairSelectedObject());
    QCOMPARE(result.count(), 1);
    QVERIFY(!result.front()[0].toBool());
    QCOMPARE(result.front()[2].toInt(), edges);
    QVERIFY(s.part(0)->mesh_ptr() == source);
    QVERIFY(!s.undo.canUndo());
  }

  void sharedInputsUndoAcrossPlates_data()
  {
    QTest::addColumn<bool>("keep");
    QTest::newRow("clear-paint") << false;
    QTest::newRow("remap-paint") << true;
  }

  void sharedInputsUndoAcrossPlates()
  {
    QFETCH(bool, keep);
    OWzx::uiSettings().setValue(QStringLiteral("keep_painting"), keep);
    Scene s;
    QVERIFY(s.project.addPlate());
    QVERIFY(s.project.addPlate());
    QVERIFY(s.project.setCurrentPlateIndex(0));
    QCOMPARE(s.project.addPrimitiveToPlate(0), 0);
    QCOMPARE(s.project.addPrimitiveToPlate(0), 1);
    s.setMesh(0, openBox());
    auto source = s.part(0)->mesh_ptr();
    s.part(1)->set_mesh(source);
    auto *a = s.project.rawModel()->objects.front();
    auto *b = s.project.rawModel()->objects.back();
    b->invalidate_bounding_box();
    paint(*s.part(0));
    const auto masks = s.part(0)->mmu_segmentation_facets.get_data();
    const auto texture = s.part(0)->texture_displacement_facet(7).get_data();
    const auto uv = s.part(0)->texture_uv;
    a->auto_drop = true;
    a->instances.front()->set_offset(Slic3r::Z, 47.);
    auto *copy = a->add_instance(*a->instances.front());
    copy->set_offset(copy->get_offset() + s.project.plateOrigin(1));
    copy->printable = false;
    s.project.plateListMut()->plate(1)->addInstance(0, 1);
    a->invalidate_bounding_box();
    s.selectFirst();
    QVERIFY(seedPreview(s, 2));
    QVERIFY(seedPreview(s, 1));
    QVERIFY(seedPreview(s));
    const auto unrelated = s.slice.plateResultId(2);
    s.editor.selectObject(0);
    s.editor.toggleSourceObjectSelection(1);
    QCOMPARE(s.editor.selectedObjectCount(), 2);
    QCOMPARE(s.project.platesForObjectInstances(0), QList<int>({0, 1}));
    const auto before = s.project.projectStateFingerprint();
    const auto prev = s.editor.sceneRenderStore()->sceneSnapshot();
    const auto positions = s.project.objectInstanceMatrixAt(0, 1);
    QSignalSpy result(&s.editor, &EditorViewModel::objectRepairFinished);
    QSignalSpy changes(&s.project, &ProjectService::projectChanged);
    QVERIFY2(s.editor.fixMeshSelected(), qPrintable(s.project.lastError()));
    QCOMPARE(changes.count(), 1);
    QCOMPARE(result.count(), 1);
    QCOMPARE(result.front()[1].toInt(), 8);
    QCOMPARE(result.front()[2].toInt(), 0);
    QVERIFY(result.front()[0].toBool());
    QCOMPARE(s.undo.stack()->count(), 1);
    const auto fixed = s.part(0)->mesh_ptr();
    QVERIFY(fixed == s.part(1)->mesh_ptr() && fixed != source);
    verifySolid(*fixed);
    QVERIFY(qAbs(a->min_z()) < 1e-6);
    QCOMPARE(s.part(0)->is_fdm_support_painted(), keep);
    QCOMPARE(s.part(0)->is_fuzzy_skin_painted(), keep);
    QCOMPARE(s.part(0)->is_seam_painted(), keep);
    QCOMPARE(s.part(0)->is_mm_painted(), keep);
    QVERIFY(!s.part(0)->is_texture_displacement_painted());
    QVERIFY(s.part(0)->texture_uv.empty());
    QVERIFY(!s.part(1)->is_any_painted());
    const auto after = s.project.projectStateFingerprint();
    QVERIFY(after != before);
    QVERIFY(!s.slice.hasPlateResult(0) && !s.slice.hasPlateResult(1));
    QCOMPARE(s.slice.plateResultId(2), unrelated);
    const auto updated = s.editor.sceneRenderStore()->sceneSnapshot();
    QVERIFY(updated != prev && !updated->batches.isEmpty());
    QVERIFY(updated->batches.front().chunk);
    QVERIFY(updated->batches.front().chunk->sourceMesh.get() == &fixed->its);

    QVERIFY(seedPreview(s));
    const auto seeded = s.slice.plateResultId(0);
    QVERIFY(s.editor.fixMeshSelected());
    QCOMPARE(changes.count(), 1);
    QCOMPARE(s.undo.stack()->count(), 1);
    QVERIFY(s.part(0)->mesh_ptr() == fixed);
    QCOMPARE(s.slice.plateResultId(0), seeded);
    s.editor.undo();
    QVERIFY(!s.slice.hasPlateResult(0));
    QCOMPARE(s.slice.plateResultId(2), unrelated);
    QCOMPARE(s.project.projectStateFingerprint(), before);
    QVERIFY(s.part(0)->mesh_ptr() == source && s.part(1)->mesh_ptr() == source);
    QVERIFY(s.part(0)->mmu_segmentation_facets.get_data() == masks);
    QVERIFY(s.part(0)->texture_displacement_facet(7).get_data() == texture);
    QVERIFY(s.part(0)->texture_uv == uv);
    QVERIFY(s.project.objectInstanceMatrixAt(0, 1) == positions);
    QVERIFY(!copy->printable);
    QCOMPARE(s.project.platesForObjectInstances(0), QList<int>({0, 1}));
    QVERIFY(seedPreview(s));
    s.editor.redo();
    QVERIFY(!s.slice.hasPlateResult(0));
    QCOMPARE(s.slice.plateResultId(2), unrelated);
    QCOMPARE(s.project.projectStateFingerprint(), after);
    QVERIFY(s.part(0)->mesh_ptr() == fixed && s.part(1)->mesh_ptr() == fixed);
    QCOMPARE(changes.count(), 3);
  }

  void partMenuRepairsOnlySelectedVolumes()
  {
    Scene s;
    QCOMPARE(s.project.addPrimitiveToPlate(0), 0);
    s.setMesh(0, sheet());
    auto *object = s.project.rawModel()->objects.front();
    QVERIFY(object->add_volume(openBox(), Slic3r::ModelVolumeType::MODEL_PART, false));
    QVERIFY(object->add_volume(openBox(), Slic3r::ModelVolumeType::NEGATIVE_VOLUME, false));
    const auto sibling = s.part(0)->mesh_ptr();
    s.selectFirst();
    s.editor.selectVolume(0, 1);
    s.editor.toggleVolumeSelection(0, 2);
    QCOMPARE(s.editor.synchronizeViewportContext(int(ViewportContextTarget::Part), 0, 1, 0, 0), 2);
    QCOMPARE(s.editor.selectedVolumeCount(), 2);
    QVERIFY(s.editor.contextActionAvailable(QStringLiteral("repair")));
    QVERIFY(s.editor.repairSelectedObject());
    QVERIFY(s.part(0)->mesh_ptr() == sibling);
    verifySolid(s.part(0, 1)->mesh());
    verifySolid(s.part(0, 2)->mesh());
    QCOMPARE(s.undo.stack()->count(), 1);
    s.undo.undo();
    QCOMPARE(s.project.findOpenEdgeVolumes({0}).size(), 2);
    QCOMPARE(Slic3r::its_num_open_edges(s.part(0, 2)->mesh().its), size_t(4));
    s.undo.redo();
    verifySolid(s.part(0, 1)->mesh());
    verifySolid(s.part(0, 2)->mesh());
    QVERIFY(s.part(0)->mesh_ptr() == sibling);
  }

  void explicitObjectAndServiceUseRealRepair()
  {
    Scene s;
    QCOMPARE(s.project.addPrimitiveToPlate(0), 0);
    QCOMPARE(s.project.addPrimitiveToPlate(0), 1);
    s.setMesh(0, openBox());
    s.setMesh(1, openBox());
    s.selectFirst();
    const auto original = s.part(1)->mesh_ptr();
    s.editor.fixMeshForObject(1);
    verifySolid(s.part(1)->mesh());
    QCOMPARE(s.editor.selectedSourceObjectIndex(), 0);
    QCOMPARE(s.editor.selectedObjectOpenEdges(), 4);
    QCOMPARE(s.undo.stack()->count(), 1);
    s.undo.undo();
    QVERIFY(s.part(1)->mesh_ptr() == original);
    QString error;
    QVERIFY(!s.project.repairObjectVolumesWithCgal({{0, 0}, {1, 99}}, false, &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(s.editor.selectedObjectOpenEdges(), 4);
    QVERIFY(s.project.fixMesh(0));
    verifySolid(s.part(0)->mesh());
    s.project.fixMeshForObject(1);
    verifySolid(s.part(1)->mesh());
  }

  void triangleSoupAndDegenerateFaceBecomeASolid()
  {
    // Exercise both former cleanup operations plus actual solid repair.
    const auto box = openBox();
    indexed_triangle_set soup;
    for (const auto &tri : box.its.indices) {
      const int i = int(soup.vertices.size());
      for (int corner = 0; corner < 3; ++corner)
        soup.vertices.push_back(box.its.vertices[tri[corner]]);
      soup.indices.emplace_back(i, i + 1, i + 2);
    }
    const int i = int(soup.vertices.size());
    soup.vertices.insert(soup.vertices.end(), {{0,0,0}, {0,0,0}, {20,0,0}});
    soup.indices.emplace_back(i, i + 1, i + 2);
    Scene s;
    QCOMPARE(s.project.addPrimitiveToPlate(0), 0);
    s.setMesh(0, Mesh(std::move(soup)));
    QVERIFY(s.project.fixMesh(0));
    const auto &mesh = s.part(0)->mesh();
    verifySolid(mesh);
    QCOMPARE(mesh.its.vertices.size(), size_t(8));
    for (const auto &f : mesh.its.indices)
      QVERIFY(f[0] != f[1] && f[1] != f[2] && f[2] != f[0]);
  }

  void closedReversedShellNeedsRepair()
  {
    Scene s;
    QCOMPARE(s.project.addPrimitiveToPlate(0), 0);
    auto reversed = Slic3r::its_make_cube(20, 20, 20);
    Slic3r::its_flip_triangles(reversed);
    s.setMesh(0, Mesh(std::move(reversed)));
    s.selectFirst();
    QCOMPARE(s.editor.selectedObjectOpenEdges(), 0);
    QVERIFY(Slic3r::its_volume(s.part(0)->mesh().its) < 0.f);
    QVERIFY(s.editor.repairSelectedObject());
    verifySolid(s.part(0)->mesh());
    s.undo.undo();
    QVERIFY(Slic3r::its_volume(s.part(0)->mesh().its) < 0.f);
  }

  void failedCutRepairKeepsPendingAndRedo()
  {
    Scene s;
    QCOMPARE(s.project.addPrimitiveToPlate(0), 0);
    // Remove a vertical side so both pieces retain an open boundary.
    auto its = Slic3r::its_make_cube(20, 20, 20);
    its.indices.erase(its.indices.begin() + 4, its.indices.begin() + 6);
    Mesh walls(std::move(its));
    walls.translate(-10, -10, -10);
    s.setMesh(0, std::move(walls));
    s.selectFirst();
    s.editor.setCutAxis(2);
    s.editor.setCutPosition(0.);
    QVERIFY(s.editor.performCut());
    const auto pending = s.project.findOpenEdgeVolumes({0, 1});
    QCOMPARE(pending.size(), 2);
    QCOMPARE(s.editor.pendingNonManifoldVolumeCount(), 2);
    s.setMesh(0, openBox());
    s.setMesh(1, sheet());
    const auto original = s.part(0)->mesh_ptr();
    QVERIFY(s.editor.renameObject(0, QStringLiteral("retry")));
    s.undo.undo();
    const int cursor = s.undo.stack()->index();
    const int count = s.undo.stack()->count();
    QVERIFY(s.undo.canRedo());
    QVERIFY(!s.editor.repairPendingNonManifoldCutResults());
    QVERIFY(s.part(0)->mesh_ptr() == original);
    QCOMPARE(s.editor.pendingNonManifoldVolumeCount(), 2);
    QCOMPARE(s.undo.stack()->count(), count);
    QCOMPARE(s.undo.stack()->index(), cursor);
    QVERIFY(s.undo.canRedo());
    s.setMesh(1, openBox());
    QVERIFY(s.editor.repairPendingNonManifoldCutResults());
    QCOMPARE(s.editor.pendingNonManifoldVolumeCount(), 0);
    QCOMPARE(s.undo.stack()->index(), cursor + 1);
    verifySolid(s.part(0)->mesh());
    verifySolid(s.part(1)->mesh());
    s.undo.undo();
    QCOMPARE(s.project.findOpenEdgeVolumes({0, 1}).size(), 2);
  }

  void cancellationAndStalePaintCannotPublish()
  {
    Scene s;
    QCOMPARE(s.project.addPrimitiveToPlate(0), 0);
    s.setMesh(0, openBox());
    s.selectFirst();
    const auto source = s.part(0)->mesh_ptr();
    QSignalSpy result(&s.editor, &EditorViewModel::objectRepairFinished);
    QVERIFY(QMetaObject::invokeMethod(&s.editor, "requestMeshRepair", Q_ARG(bool, false)));
    QVERIFY(s.editor.property("meshRepairBusy").toBool());
    QVERIFY(QMetaObject::invokeMethod(&s.editor, "cancelMeshRepair"));
    QTRY_VERIFY_WITH_TIMEOUT(!s.editor.property("meshRepairBusy").toBool(), 30000);
    QCOMPARE(result.count(), 0);
    QVERIFY(s.part(0)->mesh_ptr() == source);
    QVERIFY(!s.undo.canUndo());

    // No event loop turn between dispatch and editing: even an already
    // computed result can only be delivered after the annotation changed.
    QVERIFY(QMetaObject::invokeMethod(&s.editor, "requestMeshRepair", Q_ARG(bool, false)));
    paint(*s.part(0));
    const auto edited = s.project.projectStateFingerprint();
    QTRY_VERIFY_WITH_TIMEOUT(!s.editor.property("meshRepairBusy").toBool(), 30000);
    QCOMPARE(result.count(), 1);
    QVERIFY(!result.front()[0].toBool());
    QCOMPARE(s.project.projectStateFingerprint(), edited);
    QVERIFY(s.part(0)->mesh_ptr() == source);
    QVERIFY(!s.undo.canUndo());
  }

  void openPlateMenuTracksSnapshotAndRepair()
  {
    Scene s;
    QCOMPARE(s.project.addPrimitiveToPlate(0), 0);
    s.setMesh(0, openBox());
    s.selectFirst();
    QVERIFY(seedPreview(s));
    const int family = s.editor.synchronizeViewportContext(int(ViewportContextTarget::Plate), -1, -1, -1, 0);
    QCOMPARE(family, int(EditorViewModel::ContextMenuPlate));
    QVERIFY2(s.editor.canExportPlateGCode(0), qPrintable(s.slice.exportBlockReason(0)));

    QQmlApplicationEngine engine;
    QQmlComponent component(&engine, QUrl(QStringLiteral("qrc:/qml/OWzx/components/PrepareContextMenus.qml")));
    QVERIFY2(component.isReady(), qPrintable(component.errorString()));
    QQuickWindow window;
    window.resize(1200, 1400);
    std::unique_ptr<QObject> menus(component.createWithInitialProperties({
        {QStringLiteral("editorVm"), QVariant::fromValue<QObject *>(&s.editor)}}));
    auto *root = qobject_cast<QQuickItem *>(menus.get());
    QVERIFY2(root, qPrintable(component.errorString()));
    root->setParentItem(window.contentItem());
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(QMetaObject::invokeMethod(root, "openResolved",
        Q_ARG(QVariant, QVariant(family)), Q_ARG(QVariant, QVariant(10)), Q_ARG(QVariant, QVariant(10))));
    const auto action = [&] { return visibleAction(window.contentItem(), QStringLiteral("exportPlateGCodeAction")); };
    QTRY_VERIFY(action() && action()->isEnabled());
    // Stay on the same plate, without reopening the menu or changing
    // selection. A backup temporarily blocks export. Repair retires it.
    QSignalSpy saved(&s.project, &ProjectService::snapshotFinished);
    QVERIFY(s.project.writeProjectSnapshotAsync(profile.filePath(QStringLiteral("before-repair.3mf"))));
    QVERIFY(action() && !action()->isEnabled());
    QTRY_COMPARE_WITH_TIMEOUT(saved.count(), 1, 30000);
    QVERIFY2(saved.first().front().toBool(), qPrintable(saved.first().last().toString()));
    QTRY_VERIFY(action() && action()->isEnabled());
    QVERIFY(s.project.fixMesh(0));
    QVERIFY(!s.slice.hasPlateResult(0));
    QTRY_VERIFY(action() && !action()->isEnabled());
  }

  void menuClickRepairsAndUndoRestores_data()
  {
    QTest::addColumn<int>("family");
    QTest::newRow("object") << 1;
    QTest::newRow("part") << 2;
    QTest::newRow("multi") << 3;
  }

  void menuClickRepairsAndUndoRestores()
  {
    QFETCH(int, family);
    Scene s;
    QCOMPARE(s.project.addPrimitiveToPlate(0), 0);
    s.setMesh(0, openBox());
    if (family == 2)
      QVERIFY(s.project.rawModel()->objects[0]->add_volume(sheet(), Slic3r::ModelVolumeType::MODEL_PART, false));
    if (family == 3) {
      QCOMPARE(s.project.addPrimitiveToPlate(0), 1);
      s.setMesh(1, openBox());
    }
    s.selectFirst();
    if (family == 3)
      s.editor.toggleSourceObjectSelection(1);
    const bool part = family == 2;
    QCOMPARE(s.editor.synchronizeViewportContext(int(part ? ViewportContextTarget::Part : ViewportContextTarget::Object),
                                                  0, part ? 0 : -1, 0, 0), family);
    const auto original = s.part(0)->mesh_ptr();

    QQmlApplicationEngine engine;
    QQmlComponent component(&engine, QUrl(QStringLiteral("qrc:/qml/OWzx/components/PrepareContextMenus.qml")));
    QVERIFY2(component.isReady(), qPrintable(component.errorString()));
    QQuickWindow window;
    window.resize(1200, 1400);
    std::unique_ptr<QObject> menus(component.createWithInitialProperties({
        {QStringLiteral("editorVm"), QVariant::fromValue<QObject *>(&s.editor)}}));
    auto *root = qobject_cast<QQuickItem *>(menus.get());
    QVERIFY2(root, qPrintable(component.errorString()));
    root->setParentItem(window.contentItem());
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(QMetaObject::invokeMethod(root, "openResolved",
        Q_ARG(QVariant, QVariant(family)), Q_ARG(QVariant, QVariant(10)), Q_ARG(QVariant, QVariant(10))));
    // Upstream alignment: objectMenu (1) and partMenu (2) group mesh repair
    // under ModifySubmenu ("modifySubmenu"), while multiMenu (3) keeps
    // RepairAction at top level (GUI_Factories.cpp multi_selection_menu).
    if (family == 1 || family == 2) {
      QQuickItem *modifyItem = nullptr;
      QTRY_VERIFY((modifyItem = visibleSubMenuItem(window.contentItem(),
                                                   QStringLiteral("modifySubmenu"))) != nullptr);
      QTRY_VERIFY(modifyItem->isEnabled() && modifyItem->width() > 0 && modifyItem->height() > 0);
      const auto modifyPoint = modifyItem->mapToScene(modifyItem->boundingRect().center()).toPoint();
      QVERIFY(window.contentItem()->boundingRect().contains(modifyPoint));
      QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, modifyPoint);
    }
    const auto repairName = QStringLiteral("repairModelAction");
    QTRY_VERIFY(visibleAction(window.contentItem(), repairName));
    auto *action = visibleAction(window.contentItem(), repairName);
    QTRY_VERIFY(action->isEnabled() && action->width() > 0 && action->height() > 0);
    const auto point = action->mapToScene(action->boundingRect().center()).toPoint();
    QVERIFY(window.contentItem()->boundingRect().contains(point));
    QSignalSpy finished(&s.editor, &EditorViewModel::objectRepairFinished);
    QSignalSpy busy(&s.editor, SIGNAL(meshRepairBusyChanged()));
    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, point);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 30000);
    QVERIFY2(finished.front()[0].toBool(), qPrintable(finished.front()[3].toString()));
    QCOMPARE(busy.count(), 2);
    verifySolid(s.part(0)->mesh());
    if (part)
      QCOMPARE(s.part(0, 1)->mesh().facets_count(), size_t(2));
    if (family == 3)
      verifySolid(s.part(1)->mesh());
    QCOMPARE(s.undo.stack()->count(), 1);
    s.editor.undo();
    QVERIFY(s.part(0)->mesh_ptr() == original);
    if (family == 3)
      QCOMPARE(s.project.objectOpenEdges(1), 4);
    s.editor.redo();
    verifySolid(s.part(0)->mesh());
  }
};

int main(int argc, char **argv)
{
  qputenv("QT_QPA_PLATFORM", "offscreen");
  qputenv("QT_QUICK_BACKEND", "software");
  QGuiApplication app(argc, argv);
  MeshRepairTransactionTests tests;
  return QTest::qExec(&tests, argc, argv);
}

#include "MeshRepairTransactionTests.moc"
