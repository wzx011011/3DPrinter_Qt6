#include <libslic3r/Model.hpp>
#include <libslic3r/TriangleSelector.hpp>

#include "IsolatedTestProfile.h"
#include "core/services/ProjectService.h"
#include "core/services/SliceService.h"
#include "core/services/UndoCommands.h"
#include "core/services/UndoRedoManager.h"
#include "core/services/VibePartEdit.h"
#include "core/services/project/PlateContents.h"
#include "core/viewmodels/EditorViewModel.h"

#include <QtTest>

namespace {
using Volume = Slic3r::ModelVolume;
using Members = std::set<std::pair<int, int>>;

struct Scene {
  ProjectService project;
  SliceService slice{&project};
  UndoRedoManager undo;
  EditorViewModel editor{&project, &slice};

  Scene()
  {
    editor.setUndoRedoManager(&undo);
    project.setPlateSize(200, 180, 250);
  }

  Volume *part(int index) const { return project.rawModel()->objects.at(0)->volumes.at(index); }

  bool makeParts()
  {
    if (project.addPrimitiveToPlate(0) != 0 || !project.addPrimitive(0, 0, 0, {6., 9., 13.}))
      return false;
    editor.rebuildAndNotify();
    editor.selectVolumeBySource(0, 1);
    return editor.selectedVolumeIndex() == 1;
  }

  bool addSecondInstance()
  {
    if (!project.addPlate() || !project.setCurrentPlateIndex(0)
        || project.addObjectInstance(0) != 1)
      return false;
    auto *host = project.rawModel()->objects.at(0);
    auto *other = host->instances.at(1);
    other->set_offset({316.125, 74.125, 9.25});
    other->set_mirror(Slic3r::Vec3d(-1., 1., 1.));
    host->invalidate_bounding_box();
    auto *plate = project.plateListMut()->plate(1);
    plate->addInstance(0, 1);
    plate->setInstanceOutside(0, 1, true);
    plate->setLocked(true);
    return project.setInstancePrintable(0, 1, false);
  }

  bool applyVibe()
  {
    auto target = OWzx::capturePart(&project, 0, 1);
    OWzx::PartPreview preview;
    preview.name = QStringLiteral("replacement");
    preview.replacement = std::make_shared<Slic3r::TriangleMesh>(Slic3r::its_make_cube(4., 7., 12.));
    return OWzx::commitPart(&project, &editor, target, preview);
  }
};

void checkInstances(const ProjectService &project)
{
  QCOMPARE(project.objectInstanceCount(0), 2);
  QVERIFY(project.instancePrintable(0, 0));
  QVERIFY(!project.instancePrintable(0, 1));
  QVERIFY(project.objectPrintable(0));
  QVERIFY(project.objectVisible(0));
  const auto *first = project.plateListConst()->plate(0);
  const auto *second = project.plateListConst()->plate(1);
  QVERIFY(first->objToInstanceSet() == Members({{0, 0}}));
  QVERIFY(second->objToInstanceSet() == Members({{0, 1}}));
  QVERIFY(second->instanceOutsideSet() == Members({{0, 1}}));
  QVERIFY(second->isLocked());
  QCOMPARE(project.platesForObjectInstances(0), QList<int>({0, 1}));
}
} // namespace

class EditHistoryIntegrityTests final : public QObject
{
  Q_OBJECT
  QTemporaryDir profile;

private slots:
  void initTestCase() { QVERIFY(installIsolatedTestProfile(profile)); }

  void volumeExtrudersFollowPaintResetAndReload()
  {
    Scene s;
    QVERIFY(s.makeParts());
    auto *part = s.part(1);
    auto &paint = part->mmu_segmentation_facets;
    part->config.set("extruder", 2);
    QCOMPARE(part->get_extruders(), std::vector<int>{2});

    using State = Slic3r::EnforcerBlockerType;
    Slic3r::TriangleSelector selector(part->mesh());
    selector.set_facet(1, State::Extruder19);
    selector.set_facet(3, State::Extruder3);
    paint.set(selector);
    const auto encoded = paint.get_triangle_as_string(1);
    QVERIFY(!encoded.empty());
    QCOMPARE(part->get_extruders(), (std::vector<int>{3, 19, 2}));
    QCOMPARE(part->get_extruders(), (std::vector<int>{3, 19, 2}));

    paint.reset();
    QCOMPARE(part->get_extruders(), std::vector<int>{2});
    part->config.set("extruder", 4);
    QCOMPARE(part->get_extruders(), std::vector<int>{4});
    // The 3MF reader appends serialized triangles without creating a selector.
    paint.set_triangle_from_string(1, encoded);
    QCOMPARE(part->get_extruders(), (std::vector<int>{19, 4}));
    QCOMPARE(part->get_extruders_from_multi_material_painting(), std::vector<size_t>{18});
    paint.reset();
    QCOMPARE(part->get_extruders(), std::vector<int>{4});
  }

  void deletedPartRestoresPaintSettingsAndCoordinateFrames()
  {
    Scene s;
    QVERIFY(s.makeParts());
    QVERIFY(s.addSecondInstance());
    auto &p = s.project;
    auto *host = p.rawModel()->objects.at(0);
    auto *last = s.part(0);
    auto *part = s.part(1);
    host->config.set("wall_loops", 2);
    last->config.set("wall_loops", 5);
    last->set_offset({2.25, -0.375, 1.5});
    part->config.set("wall_loops", 8);
    part->config.set("extruder", 2);
    part->source.input_file = "synthetic.stl";
    part->set_offset({-4., 5., 0.75});
    part->set_rotation({0.1, 0.3, 0.4});
    part->set_scaling_factor({1.25, 1.5, 0.875});
    host->invalidate_bounding_box();
    Slic3r::TriangleSelector selector(part->mesh());
    selector.set_facet(1, Slic3r::EnforcerBlockerType::ENFORCER);
    part->supported_facets.set(selector);
    selector.set_facet(3, Slic3r::EnforcerBlockerType::BLOCKER);
    part->seam_facets.set(selector);
    part->fuzzy_skin_facets.set(selector);
    part->texture_displacement_facet(7).set(selector);
    selector.set_facet(5, Slic3r::EnforcerBlockerType::Extruder2);
    part->mmu_segmentation_facets.set(selector);
    part->texture_uv.resize(part->mesh().facets_count() * 3, Slic3r::Vec2f(.25f, .75f));

    const auto support = part->supported_facets.get_data();
    const auto seam = part->seam_facets.get_data();
    const auto mmu = part->mmu_segmentation_facets.get_data();
    const auto fuzzy = part->fuzzy_skin_facets.get_data();
    const auto texture = part->texture_displacement_facet(7).get_data();
    const auto uv = part->texture_uv;
    QVERIFY(!part->supported_facets.empty() && !part->seam_facets.empty()
            && !part->mmu_segmentation_facets.empty() && !part->fuzzy_skin_facets.empty()
            && !part->texture_displacement_facet(7).empty());
    const auto firstMesh = last->mesh_ptr(), secondMesh = part->mesh_ptr();
    const auto id0 = p.volumeStableId(0, 0), id1 = p.volumeStableId(0, 1);
    const auto matrix0 = p.volumeLocalMatrix(0, 0), matrix1 = p.volumeLocalMatrix(0, 1);
    const auto pose0 = p.objectInstanceMatrixAt(0, 0), pose1 = p.objectInstanceMatrixAt(0, 1);
    const auto fingerprint = p.projectStateFingerprint();
    s.editor.rebuildAndNotify();
    s.editor.selectVolumeBySource(0, 1);
    s.editor.deleteSelection();
    const auto collapsed = p.projectStateFingerprint();
    for (int pass = 0; pass < 2; ++pass) {
      if (pass) s.editor.redo();
      QCOMPARE(s.undo.stack()->count(), 1);
      QCOMPARE(p.objectVolumeCount(0), 1);
      QCOMPARE(host->config.opt_int("wall_loops"), 5);
      QVERIFY(s.part(0)->config.empty());
      QVERIFY(p.objectInstanceMatrixAt(0, 0) != pose0 && p.objectInstanceMatrixAt(0, 1) != pose1);
      QCOMPARE(p.projectStateFingerprint(), collapsed);
      checkInstances(p);
      s.editor.undo();
      QCOMPARE(p.objectVolumeCount(0), 2);
      auto *restored = s.part(1);
      QCOMPARE(restored->get_object(), host);
      QCOMPARE(p.volumeStableId(0, 0), id0);
      QCOMPARE(p.volumeStableId(0, 1), id1);
      QVERIFY(s.part(0)->mesh_ptr() == firstMesh && restored->mesh_ptr() == secondMesh);
      QVERIFY(p.volumeLocalMatrix(0, 0) == matrix0 && p.volumeLocalMatrix(0, 1) == matrix1);
      QVERIFY(p.objectInstanceMatrixAt(0, 0) == pose0 && p.objectInstanceMatrixAt(0, 1) == pose1);
      QCOMPARE(host->config.opt_int("wall_loops"), 2);
      QCOMPARE(s.part(0)->config.opt_int("wall_loops"), 5);
      QCOMPARE(restored->config.opt_int("wall_loops"), 8);
      QCOMPARE(restored->config.opt_int("extruder"), 2);
      QCOMPARE(restored->source.input_file, std::string("synthetic.stl"));
      QVERIFY(restored->supported_facets.get_data() == support);
      QVERIFY(restored->seam_facets.get_data() == seam);
      QVERIFY(restored->mmu_segmentation_facets.get_data() == mmu);
      QVERIFY(restored->fuzzy_skin_facets.get_data() == fuzzy);
      QVERIFY(restored->texture_displacement_facet(7).get_data() == texture);
      QVERIFY(restored->texture_uv == uv);
      checkInstances(p);
      QCOMPARE(p.projectStateFingerprint(), fingerprint);
    }
  }

  void deletingLastSolidRejectsEntireSelection()
  {
    Scene s;
    QVERIFY(s.makeParts());
    QVERIFY(s.project.addPrimitive(0, 0, int(Slic3r::ModelVolumeType::NEGATIVE_VOLUME)));
    s.editor.rebuildAndNotify();
    const auto before = s.project.projectStateFingerprint();
    s.editor.selectVolume(0, 0);
    s.editor.toggleVolumeSelection(0, 2);
    s.editor.deleteSelection();
    QCOMPARE(s.project.objectVolumeCount(0), 1);
    QCOMPARE(s.undo.stack()->count(), 1);
    s.editor.undo();
    QCOMPARE(s.project.projectStateFingerprint(), before);
    s.editor.selectVolume(0, 0);
    s.editor.toggleVolumeSelection(0, 1);
    s.editor.toggleVolumeSelection(0, 2);
    s.editor.deleteSelection();
    QCOMPARE(s.project.objectVolumeCount(0), 3);
    QCOMPARE(s.project.projectStateFingerprint(), before);
    QCOMPARE(s.undo.stack()->index(), 0);
    QVERIFY(s.undo.canRedo());
    s.editor.redo();
    QCOMPARE(s.project.objectVolumeCount(0), 1);
  }

  void wholeObjectAcrossBeds_data()
  {
    QTest::addColumn<bool>("deepRestore");
    QTest::newRow("editor-delete") << false;
    QTest::newRow("undo-snapshot") << true;
  }

  void wholeObjectAcrossBeds()
  {
    QFETCH(bool, deepRestore);
    Scene s;
    QVERIFY(s.makeParts());
    QVERIFY(s.addSecondInstance());
    auto &p = s.project;
    const auto original = p.objectStableId(0);
    const auto volume = p.volumeStableId(0, 1);
    auto *second = p.rawModel()->objects[0]->instances[1];
    const auto firstId = p.rawModel()->objects[0]->instances[0]->id();
    const auto secondId = second->id();
    auto assembly = Slic3r::Transform3d::Identity();
    assembly.translate(Slic3r::Vec3d(62.1234567890123, 10.25000000003, -4.987654321));
    assembly.rotate(Eigen::AngleAxisd(0.753123456789, Slic3r::Vec3d::UnitZ()));
    assembly.scale(Slic3r::Vec3d(1.25, 0.375, 2.0));
    const Slic3r::Vec3d offset(3.123456789, -2.987654321, 0.00123456789);
    second->set_assemble_from_transform(assembly);
    second->set_offset_to_assembly(offset);
    const auto pose0 = p.objectInstanceMatrixAt(0, 0), pose1 = p.objectInstanceMatrixAt(0, 1);
    const auto mesh = s.part(1)->mesh_ptr();
    const auto name = p.objectNames().first();
    if (deepRestore) {
      const auto blob = p.captureFullObjectSnapshot(0, ProjectService::SnapshotPurpose::Undo);
      QVERIFY(!blob.isEmpty());
      QVERIFY(p.deleteObject(0));
      QCOMPARE(p.restoreFullObjectSnapshot(blob.chopped(1), 0, name, true, true, 0), -1);
      QCOMPARE(p.modelCount(), 0);
      QCOMPARE(p.restoreFullObjectSnapshot(blob, 0, name, true, true, 0), 0);
    } else {
      s.editor.rebuildAndNotify();
      s.editor.deleteObject(0);
      QCOMPARE(p.modelCount(), 0);
      QVERIFY(p.plateListConst()->plate(0)->empty() && p.plateListConst()->plate(1)->empty());
      s.editor.undo();
      QCOMPARE(p.modelCount(), 1);
      QVERIFY(s.part(1)->mesh_ptr() == mesh);
    }
    QVERIFY(p.objectStableId(0) != original);
    QCOMPARE(p.undoObjectId(0), original);
    QCOMPARE(p.volumeStableId(0, 1), volume);
    QVERIFY(p.objectInstanceMatrixAt(0, 0) == pose0 && p.objectInstanceMatrixAt(0, 1) == pose1);
    const auto &instances = p.rawModel()->objects.at(0)->instances;
    QCOMPARE(instances.size(), 2u);
    QVERIFY(instances[0]->id() == firstId && instances[1]->id() == secondId);
    QVERIFY(instances[1]->is_assemble_initialized());
    QVERIFY(instances[1]->get_assemble_transformation().get_matrix().matrix() == assembly.matrix());
    QVERIFY(instances[1]->get_offset_to_assembly() == offset);
    checkInstances(p);
  }

  void clearedInstanceKeepsIdentityAfterHostRebuild()
  {
    Scene s;
    QVERIFY(s.makeParts());
    QVERIFY(s.addSecondInstance());
    auto &p = s.project;
    auto *second = p.rawModel()->objects[0]->instances[1];
    const auto id = second->id();
    second->set_assemble_from_transform(Slic3r::Transform3d::Identity());
    const auto name = p.objectNames().first();
    // PlateCommand owns the membership snapshot, while PlateContents owns
    // the detached geometry. Exercise both halves of the real clear action.
    s.editor.rebuildAndNotify();
    s.editor.removeAllOnPlate(1);
    QCOMPARE(p.objectInstanceCount(0), 1);
    QVERIFY(p.plateListConst()->plate(1)->empty());
    QCOMPARE(s.undo.stack()->count(), 1);
    const auto remaining = p.captureFullObjectSnapshot(0, ProjectService::SnapshotPurpose::Undo);
    QVERIFY(!remaining.isEmpty());
    // Keep the old host alive so the rebuilt host cannot reuse its address.
    OWzx::PlateContents oldHost;
    QVERIFY(oldHost.takeObjects(p, {0}));
    QCOMPARE(p.restoreFullObjectSnapshot(remaining, 0, name, true, true, 0), 0);
    s.editor.undo();
    checkInstances(p);
    if (QTest::currentTestFailed()) return;
    auto *restored = p.rawModel()->objects.at(0)->instances.at(1);
    QVERIFY(restored->id() == id);
    QVERIFY(restored->get_object() == p.rawModel()->objects[0]);
    QVERIFY(restored->is_assemble_initialized());
    s.editor.redo();
    QCOMPARE(p.objectInstanceCount(0), 1);
    QVERIFY(p.plateListConst()->plate(1)->empty());
    s.editor.undo();
    checkInstances(p);
    QVERIFY(p.rawModel()->objects[0]->instances.at(1)->id() == id);
  }

  void assemblyHistoryAcrossDeepRestore()
  {
    Scene s;
    auto &p = s.project;
    QVERIFY(s.makeParts());
    QCOMPARE(p.addObjectInstance(0), 1);
    p.plateListMut()->plate(0)->addInstance(0, 1);
    auto *instance = p.rawModel()->objects[0]->instances[1];
    auto base = Slic3r::Transform3d::Identity();
    base.translate(Slic3r::Vec3d(31.123456789, 32.987654321, -4.0123456789));
    base.rotate(Eigen::AngleAxisd(0.123456789, Slic3r::Vec3d::UnitZ()));
    base.scale(Slic3r::Vec3d(1.25, 1.3, 0.8));
    instance->set_assemble_from_transform(base);
    const auto print = instance->get_matrix();
    const auto id = instance->id();
    s.editor.rebuildAndNotify();
    s.editor.setActiveCanvasType(2);
    s.editor.selectInstanceBySource(0, 1);
    QCOMPARE(s.editor.selectedInstanceIndex(), 1);
    QSignalSpy edits(&p, &ProjectService::projectChanged);
    const auto pose = [&] {
      return p.rawModel()->objects.at(0)->instances.at(1)->get_assemble_transformation().get_matrix();
    };
    s.editor.beginGizmoRotateDrag();
    s.editor.applyGizmoRotateDelta(2, 0.25f);
    s.editor.endGizmoRotateDrag();
    const auto rotated = pose();
    QVERIFY(!rotated.isApprox(base));
    QVERIFY(rotated.translation() == base.translation());
    QCOMPARE(edits.count(), 1);
    s.editor.beginGizmoScaleDrag();
    s.editor.applyGizmoScaleFactor(4, 1.125f);
    s.editor.endGizmoScaleDrag();
    const auto scaled = pose();
    QVERIFY(scaled.linear().isApprox(1.125 * rotated.linear(), 1.e-12));
    QVERIFY(scaled.translation() == base.translation());
    QCOMPARE(edits.count(), 2);
    QCOMPARE(s.undo.stack()->count(), 2);

    const auto name = p.objectNames().first();
    const auto blob = p.captureFullObjectSnapshot(0, ProjectService::SnapshotPurpose::Undo);
    QVERIFY(!blob.isEmpty());
    QVERIFY(p.deleteObject(0));
    QCOMPARE(p.restoreFullObjectSnapshot(blob, 0, name, true, true, 0), 0);
    s.editor.rebuildAndNotify();
    QVERIFY(p.rawModel()->objects[0]->instances[1]->id() == id);
    QVERIFY(pose().matrix() == scaled.matrix());
    edits.clear();
    s.editor.undo();
    QVERIFY(pose().matrix() == rotated.matrix());
    s.editor.undo();
    QVERIFY(pose().matrix() == base.matrix());
    s.editor.redo();
    QVERIFY(pose().matrix() == rotated.matrix());
    s.editor.redo();
    QVERIFY(pose().matrix() == scaled.matrix());
    QCOMPARE(edits.count(), 4);
    QVERIFY(p.rawModel()->objects[0]->instances[1]->get_matrix().matrix() == print.matrix());
  }

  void vibeDeleteUndoRedoWithReallocatedGeometry()
  {
    Scene s;
    QVERIFY(s.makeParts());
    const auto host = s.project.undoObjectId(0);
    const auto original = s.part(1)->mesh_ptr(), sibling = s.part(0)->mesh_ptr();
    const auto before = s.project.projectStateFingerprint();
    QVERIFY(s.applyVibe());
    const auto edited = s.part(1)->mesh_ptr();
    const auto after = s.project.projectStateFingerprint();
    QVERIFY(after != before);
    s.editor.deleteSelectedObjects();
    QCOMPARE(s.project.modelCount(), 0);
    QCOMPARE(s.undo.stack()->count(), 2);
    s.editor.undo();
    QCOMPARE(s.project.modelCount(), 1);
    QCOMPARE(s.project.undoObjectId(0), host);
    QCOMPARE(s.project.projectStateFingerprint(), after);
    // Real model, equal immutable geometry in a new allocation. Address-only
    // guards would obsolete the Vibe command even with a valid history ID.
    s.part(1)->set_mesh(*edited);
    QVERIFY(s.part(1)->mesh_ptr() != edited);
    s.editor.undo();
    QCOMPARE(s.project.projectStateFingerprint(), before);
    QVERIFY(s.part(1)->mesh_ptr() == original && s.part(0)->mesh_ptr() == sibling);
    s.part(1)->set_mesh(*original);
    s.editor.redo();
    QCOMPARE(s.project.projectStateFingerprint(), after);
    QVERIFY(s.part(1)->mesh_ptr() == edited && s.part(0)->mesh_ptr() == sibling);
    s.editor.redo();
    QCOMPARE(s.project.modelCount(), 0);
    s.editor.undo();
    QCOMPARE(s.project.projectStateFingerprint(), after);
    QVERIFY(s.part(0)->mesh_ptr() == sibling);
  }

  void vibeRejectsSameNameReplacement_data()
  {
    QTest::addColumn<int>("replacement");
    QTest::newRow("different-host") << 0;
    QTest::newRow("different-volume-same-mesh") << 1;
    QTest::newRow("same-id-different-vertices") << 2;
  }

  void vibeRejectsSameNameReplacement()
  {
    QFETCH(int, replacement);
    Scene s;
    QVERIFY(s.makeParts());
    QVERIFY(s.applyVibe());
    auto mesh = s.part(1)->mesh_ptr();
    const auto name = s.project.objectVolumeName(0, 1);
    if (replacement == 0) {
      const auto oldHost = s.project.undoObjectId(0);
      const auto oldName = s.project.objectNames().first();
      QVERIFY(s.project.deleteObject(0));
      QVERIFY(s.makeParts());
      QCOMPARE(s.project.objectNames().first(), oldName);
      QVERIFY(s.project.undoObjectId(0) != oldHost);
      s.part(1)->name = name.toStdString();
      s.part(1)->set_mesh(mesh);
    } else if (replacement == 1) {
      s.part(1)->set_new_unique_id();
      QVERIFY(s.part(1)->mesh_ptr() == mesh);
    } else {
      auto changed = *mesh;
      changed.translate(0.f, 1.f, 0.f);
      s.part(1)->set_mesh(std::move(changed));
    }
    QCOMPARE(s.project.objectVolumeName(0, 1), name);
    const auto state = s.project.projectStateFingerprint();
    s.editor.undo();
    QCOMPARE(s.project.projectStateFingerprint(), state);
    QVERIFY(!s.undo.canRedo());
  }

  void redoDoesNotDeleteSameNameReplacement()
  {
    Scene s;
    QVERIFY(s.makeParts());
    s.editor.deleteObject(0);
    QCOMPARE(s.project.modelCount(), 0);
    s.editor.undo();
    QCOMPARE(s.project.modelCount(), 1);
    const auto old = s.project.undoObjectId(0);
    const auto name = s.project.objectNames().first();
    QVERIFY(s.project.deleteObject(0));
    QVERIFY(s.makeParts());
    QCOMPARE(s.project.objectNames().first(), name);
    QVERIFY(old != s.project.undoObjectId(0));
    const auto state = s.project.projectStateFingerprint();
    s.editor.redo();
    QCOMPARE(s.project.modelCount(), 1);
    QCOMPARE(s.project.projectStateFingerprint(), state);
  }

  void drillCommandDoesNotDoubleExecuteOnPush()
  {
    Scene s;
    QCOMPARE(s.project.addPrimitiveToPlate(0, {20., 20., 20.}), 0);
    const int beforeTris = s.project.objectTriangleCount(0);
    QVERIFY(beforeTris > 0);

    auto *cmd = new DrillCommand(0, 3.0f, 5.0f, 0, 0, false, &s.project, &s.editor);
    QVERIFY(s.project.drillObject(0, 3.0f, 5.0f, 0, 0, false));
    const auto afterFirstMesh = s.project.rawModel()->objects.at(0)->volumes.at(0)->mesh_ptr();
    const int afterFirstTris = s.project.objectTriangleCount(0);
    QVERIFY(afterFirstTris != beforeTris);

    // QUndoStack::push invokes redo(); the initial redo must be a no-op so
    // drillObject is not executed a second time.
    s.undo.push(cmd);
    QVERIFY(s.project.rawModel()->objects.at(0)->volumes.at(0)->mesh_ptr() == afterFirstMesh);
    QCOMPARE(s.project.objectTriangleCount(0), afterFirstTris);

    s.undo.undo();
    QCOMPARE(s.project.objectTriangleCount(0), beforeTris);

    s.undo.redo();
    QCOMPARE(s.project.objectTriangleCount(0), afterFirstTris);
  }

  void moveObjectNonAdjacentPermutationParity()
  {
    Scene s;
    QCOMPARE(s.project.addPrimitiveToPlate(0), 0);
    QCOMPARE(s.project.addPrimitiveToPlate(0), 1);
    QVERIFY(s.project.addPlate());
    QVERIFY(s.project.setCurrentPlateIndex(1));
    QCOMPARE(s.project.addPrimitiveToPlate(0), 2);
    QVERIFY(s.project.setCurrentPlateIndex(0));

    const auto *ptr0 = s.project.rawModel()->objects.at(0);
    const auto *ptr1 = s.project.rawModel()->objects.at(1);
    const auto *ptr2 = s.project.rawModel()->objects.at(2);
    const QStringList initialNames = s.project.objectNames();
    QCOMPARE(initialNames.size(), 3);
    const auto *plate0 = s.project.plateListConst()->plate(0);
    const auto *plate1 = s.project.plateListConst()->plate(1);
    QVERIFY(plate0->objToInstanceSet() == Members({{0, 0}, {1, 0}}));
    QVERIFY(plate1->objToInstanceSet() == Members({{2, 0}}));

    QVERIFY(s.project.moveObject(0, 2));
    QCOMPARE(s.project.rawModel()->objects.at(0), ptr1);
    QCOMPARE(s.project.rawModel()->objects.at(1), ptr2);
    QCOMPARE(s.project.rawModel()->objects.at(2), ptr0);
    QCOMPARE(s.project.objectNames(),
             QStringList({initialNames[1], initialNames[2], initialNames[0]}));
    QVERIFY(plate0->objToInstanceSet() == Members({{0, 0}, {2, 0}}));
    QVERIFY(plate1->objToInstanceSet() == Members({{1, 0}}));

    QVERIFY(s.project.moveObject(2, 0));
    QCOMPARE(s.project.rawModel()->objects.at(0), ptr0);
    QCOMPARE(s.project.rawModel()->objects.at(1), ptr1);
    QCOMPARE(s.project.rawModel()->objects.at(2), ptr2);
    QCOMPARE(s.project.objectNames(), initialNames);
    QVERIFY(plate0->objToInstanceSet() == Members({{0, 0}, {1, 0}}));
    QVERIFY(plate1->objToInstanceSet() == Members({{2, 0}}));
  }

  void undoRedoManagerNestedMacroDepth()
  {
    UndoRedoManager mgr;
    QVERIFY(!mgr.isInMacro());
    mgr.beginMacro(QStringLiteral("outer"));
    QVERIFY(mgr.isInMacro());
    mgr.beginMacro(QStringLiteral("inner"));
    QVERIFY(mgr.isInMacro());
    mgr.endMacro();
    QVERIFY(mgr.isInMacro());
    mgr.endMacro();
    QVERIFY(!mgr.isInMacro());
    mgr.endMacro();
    QVERIFY(!mgr.isInMacro());
  }
};

int main(int argc, char **argv)
{
  qputenv("QT_QPA_PLATFORM", "offscreen");
  QGuiApplication app(argc, argv);
  EditHistoryIntegrityTests tests;
  return QTest::qExec(&tests, argc, argv);
}

#include "EditHistoryIntegrityTests.moc"
