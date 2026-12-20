// Independent document edits through the production editor, undo stack,
// preview, archive worker and crash-recovery session.
#include <libslic3r/GCode/GCodeProcessor.hpp>
#include <libslic3r/Model.hpp>

#include "IsolatedTestProfile.h"
#include "core/rendering/SceneRenderStore.h"
#include "core/services/AutoSaveService.h"
#include "core/services/ProjectService.h"
#include "core/services/SliceService.h"
#include "core/services/TextureDisplacementService.h"
#include "core/services/UndoRedoManager.h"
#include "core/viewmodels/EditorViewModel.h"
#include "core/viewmodels/PreviewViewModel.h"
#include "core/viewmodels/ProjectViewModel.h"
#include "qml_gui/BackendContext.h"

#include <QtTest>
#include <cmath>

namespace {
enum Edit { Profile, Fuzzy, MaskFirst, MaskLast, Pause, Stack };

int slotFor(int edit) { return edit == MaskLast ? 7 : 0; }

bool succeeded(QSignalSpy &spy)
{
  return (!spy.isEmpty() || spy.wait(30000)) && spy.takeFirst().first().toBool();
}

bool readArchive(ProjectService &project, const QString &path)
{
  QSignalSpy loaded(&project, &ProjectService::loadFinished);
  return project.loadProject(path) && succeeded(loaded);
}

const Slic3r::ModelObject *cube(const ProjectService &p)
{
  const auto *model = p.rawModel();
  return model && model->objects.size() == 1 && model->objects.front()
      && model->objects.front()->volumes.size() == 1 ? model->objects.front() : nullptr;
}

QList<QByteArray> mask(const ProjectService &p, int edit)
{
  const auto *obj = cube(p);
  if (!obj)
    return {};
  const auto *vol = obj->volumes.front();
  const auto &paint = edit == Fuzzy ? vol->fuzzy_skin_facets
                                   : vol->texture_displacement_facet(slotFor(edit));
  QList<QByteArray> triangles;
  if (!paint.empty())
    for (int i = 0; i < int(vol->mesh().its.indices.size()); ++i)
      triangles.append(QByteArray::fromStdString(paint.get_triangle_as_string(i)));
  return triangles;
}

struct Session {
  BackendContext backend;
  ProjectService *project = backend.findChild<ProjectService *>();
  EditorViewModel *editor = qobject_cast<EditorViewModel *>(backend.editorViewModel());
  PreviewViewModel *preview = qobject_cast<PreviewViewModel *>(backend.previewViewModel());
  ProjectViewModel *vm = qobject_cast<ProjectViewModel *>(backend.projectViewModel());
  AutoSaveService *recovery = backend.findChild<AutoSaveService *>();
  QSignalSpy saved{&backend, &BackendContext::projectSaveFinished};
  QSignalSpy snapshots{project, &ProjectService::snapshotFinished};

  bool addTexture(int slot)
  {
    QByteArray gray(64, char(0));
    for (int i = 0; i < gray.size(); i += 2)
      gray[i] = char(255);
    return editor->textureDisplacementService()->addTextureLayerFromGray(
        0, 0, QString::number(slot), 8, 8, gray) == slot;
  }

  bool prepare(const QString &path, int edit)
  {
    if (!editor || !vm || !preview || !project || !recovery || backend.hasPendingRecovery()
        || !editor->addPrimitiveToPlate(0, {}, true))
      return false;
    editor->selectObject(0);
    if (edit == MaskFirst || edit == MaskLast)
      for (int i = 0; i <= slotFor(edit); ++i)
        if (!addTexture(i))
          return false;
    if (edit == Pause) {
      // Keep the second plate in the failed-apply state. The editable
      // preview must persist ticks even when a re-slice cannot start.
      if (!project->addPlate() || !project->setCurrentPlateIndex(1))
        return false;
      project->plateListMut()->plate(1)->setApplyInvalid(true);
      if (project->currentPlateCanSlice())
        return false;
      QFile file(path + ".gcode");
      const QByteArray gcode = "G90\nM82\nT0\nG1 X2 Y2 Z0.2 F1200\nG1 X20 E1 F600\n"
                               "G1 Z0.4\nG1 X2 E2\nG1 Z0.6\nG1 X20 E3\nG1 Z0.8\nG1 X2 E4\n";
      if (!file.open(QIODevice::WriteOnly) || file.write(gcode) != gcode.size())
        return false;
      file.close();
      Slic3r::GCodeProcessor processor;
      processor.apply_config(Slic3r::FullPrintConfig::defaults());
      processor.process_file(file.fileName().toStdString());
      if (!preview->loadFromProcessorResult(processor.get_result(), {}) || preview->layerCount() != 4)
        return false;
    }
    return backend.topbarSaveProjectAs(path) && succeeded(saved) && vm->hasWritableProjectPath()
        && !vm->hasUnsavedChanges() && cube(*project);
  }

  bool stroke(int edit, float dx = 1.3f)
  {
    editor->setActivePaintKind(int(edit == Fuzzy ? PaintKind::FuzzySkin : PaintKind::TextureDisplacement));
    if (edit != Fuzzy)
      editor->setActiveTextureLayerIndex(slotFor(edit));
    const auto scene = backend.sceneRenderStorePtr()->sceneSnapshot();
    const auto bounds = project->instanceWorldBoundingBox(0, 0);
    if (!scene || scene->isEmpty() || bounds.isEmpty())
      return false;
    // A cube's instance origin is its corner. Aim both strokes at the top face.
    const float cx = (bounds.value("minX").toFloat() + bounds.value("maxX").toFloat()) * .5f;
    const float cz = (bounds.value("minZ").toFloat() + bounds.value("maxZ").toFloat()) * .5f;
    const auto origin = scene->plateShift + QVector3D(cx + dx, bounds.value("maxY").toFloat() + 20.f, cz - 1.9f);
    const QVector3D down(0.f, -1.f, 0.f);
    return editor->paintAtFacet(-1, -1, -1, 0, 0, 0, 1, 2., 1, 0, origin, down, origin, down);
  }

  bool apply(int edit)
  {
    switch (edit) {
    case Profile: return editor->applyAdaptiveVariableLayerHeight(0.5f) && editor->variableLayerHeightHasProfile();
    case Fuzzy:
    case MaskFirst:
    case MaskLast: return stroke(edit) && !mask(*project, edit).isEmpty();
    case Pause:
      preview->addPauseAtLayer(1);
      return preview->tickMarkCount() == 1 && project->rawModel()->plates_custom_gcodes.count(1);
    case Stack: return addTexture(0);
    }
    return false;
  }
};

void verifyEdit(const ProjectService &actual, const ProjectService &expected, int edit)
{
  QVERIFY(cube(actual) && cube(expected));
  if (edit == Profile) {
    const auto a = cube(actual)->layer_height_profile.get();
    const auto b = cube(expected)->layer_height_profile.get();
    QVERIFY(b.size() >= 4);
    QCOMPARE(a.size(), b.size());
    for (size_t i = 0; i < a.size(); ++i)
      QVERIFY(std::abs(a[i] - b[i]) < 1.e-6); // BBS writes six decimal places.
  } else if (edit == Pause) {
    QCOMPARE(actual.plateCount(), 2);
    const auto &codes = actual.rawModel()->plates_custom_gcodes;
    QVERIFY(codes.count(1));
    QCOMPARE(codes.at(1).gcodes.size(), size_t(1));
    QCOMPARE(codes.at(1).gcodes.front().type, Slic3r::CustomGCode::PausePrint);
    QVERIFY(std::abs(codes.at(1).gcodes.front().print_z - 0.4) < 1.e-6);
    QVERIFY(codes == expected.rawModel()->plates_custom_gcodes);
  } else if (edit == Stack) {
    const auto &layers = cube(actual)->volumes.front()->texture_displacement_layers;
    const auto &source = cube(expected)->volumes.front()->texture_displacement_layers;
    QCOMPARE(layers.size(), size_t(1));
    QCOMPARE(source.size(), layers.size());
    QVERIFY(layers.front().image_data && source.front().image_data);
    QVERIFY(*layers.front().image_data == *source.front().image_data);
  } else {
    QVERIFY(!mask(expected, edit).isEmpty());
    QCOMPARE(mask(actual, edit), mask(expected, edit));
    for (int other : {Fuzzy, MaskFirst, MaskLast})
      if (other != edit)
        QVERIFY(mask(actual, other).isEmpty());
  }
}
} // namespace

class ProjectDirtyStateTests final : public QObject {
  Q_OBJECT
private slots:
  void initTestCase()
  {
    static QTemporaryDir settings;
    QVERIFY(installIsolatedTestProfile(settings));
  }

  void isolatedEdit_data()
  {
    QTest::addColumn<int>("edit");
    QTest::newRow("adaptive-profile") << int(Profile);
    QTest::newRow("fuzzy-only") << int(Fuzzy);
    QTest::newRow("texture-slot-0") << int(MaskFirst);
    QTest::newRow("texture-slot-7") << int(MaskLast);
    QTest::newRow("pause-on-second-plate") << int(Pause);
    QTest::newRow("texture-layer-only") << int(Stack);
  }

  void isolatedEdit()
  {
    QFETCH(int, edit);
    ScopedTestProfile profile;
    QTemporaryDir files;
    QVERIFY(profile.isValid() && files.isValid());
    const QString file = files.filePath("saved.3mf");
    Session s;
    QVERIFY(s.prepare(file, edit));
    const auto before = s.project->projectStateFingerprint();
    const auto history = s.editor->undoRedoManager()->stack()->index();
    const auto recent = s.vm->recentProjects();
    QVERIFY(s.apply(edit));
    // Trigger on the very same event turn, before the dirty timer.
    s.recovery->requestCapture();
    QVERIFY(s.vm->modelDirty());
    QVERIFY(!s.vm->presetsDirty());
    QVERIFY(s.vm->hasUnsavedChanges());
    QVERIFY(s.vm->windowTitle().startsWith('*'));
    QCOMPARE(s.editor->undoRedoManager()->stack()->index(), history + 1);
    const auto after = s.project->projectStateFingerprint();
    QVERIFY(after != before);
    QVERIFY(succeeded(s.snapshots));
    const auto draft = s.recovery->recoveryFilePath();
    QVERIFY(QFileInfo(draft).size() > 0);
    QCOMPARE(s.vm->currentProjectPath(), file);
    QCOMPARE(s.project->currentProjectPath(), file);
    QCOMPARE(s.vm->recentProjects(), recent);
    QVERIFY(s.vm->isDirty());
    ProjectService copy;
    QVERIFY(readArchive(copy, draft));
    verifyEdit(copy, *s.project, edit);

    s.editor->undo();
    QTRY_VERIFY(!s.vm->isDirty());
    QCOMPARE(s.project->projectStateFingerprint(), before);
    QVERIFY(!s.vm->windowTitle().startsWith('*'));
    QVERIFY(!QFileInfo::exists(draft));
    s.recovery->requestCapture();
    QVERIFY(!s.project->isSaving());
    if (edit == Pause) {
      QVERIFY(s.project->rawModel()->plates_custom_gcodes.empty());
      QCOMPARE(s.preview->tickMarkCount(), 0);
      QVERIFY(s.project->setCurrentPlateIndex(0));
    }
    s.editor->redo();
    QTRY_VERIFY(s.vm->isDirty());
    QCOMPARE(s.project->projectStateFingerprint(), after);
    verifyEdit(*s.project, copy, edit);
    QVERIFY(s.backend.topbarSaveProject());
    QVERIFY(succeeded(s.saved));
    QVERIFY(!s.vm->hasUnsavedChanges());
    s.editor->undo();
    QTRY_VERIFY(s.vm->modelDirty());
    s.editor->redo();
    QTRY_VERIFY(!s.vm->isDirty());
    QSignalSpy loaded(s.project, &ProjectService::loadFinished);
    QVERIFY(s.backend.topbarOpenProject(file));
    QVERIFY(succeeded(loaded));
    QVERIFY(!s.vm->hasUnsavedChanges());
    QVERIFY(!s.editor->canUndo());
    verifyEdit(*s.project, copy, edit);
  }

  void assemblyMove_data()
  {
    QTest::addColumn<bool>("initialized");
    QTest::newRow("first-move") << false;
    QTest::newRow("rotated-and-scaled") << true;
  }

  void assemblyMove()
  {
    QFETCH(bool, initialized);
    ScopedTestProfile profile;
    QTemporaryDir files;
    QVERIFY(profile.isValid() && files.isValid());
    const auto file = files.filePath("assembly.3mf");
    Session s;
    auto *slice = qobject_cast<SliceService *>(s.backend.sliceService());
    QVERIFY(s.editor && s.vm && s.project && s.recovery && slice);
    QVERIFY(s.editor->addPrimitiveToPlate(0, {12., 12., 2.}, true));
    QVERIFY(s.editor->selectSourceObject(0));
    QVERIFY(s.editor->arraySelectedObject(1, 2, 32.f, 32.f));
    const auto *obj = cube(*s.project);
    QVERIFY(obj && obj->instances.size() == 2);
    QVERIFY(s.project->setAssembleOffset(0, 66.25f, 11.75f, -84.125f));
    if (initialized) {
      QVERIFY(s.project->setAssembleOffset(0, 121.25f, 16.5f, -63.75f, 1));
      QVERIFY(s.project->setAssembleRotation(0, 17.375f, -34.625f, 9.875f, 1));
      QVERIFY(s.project->setAssembleScale(0, 1.25f, 0.875f, 1.125f, 1));
      // The BBS assemble_item offset is independent of its transform and the view ratio.
      obj->instances[1]->set_offset_to_assembly(Slic3r::Vec3d(2.5, -3.125, 1.75));
    }
    QCOMPARE(obj->instances[1]->is_assemble_initialized(), initialized);
    QCOMPARE(obj->volumes.size(), size_t(1));
    const auto part = obj->volumes.front()->get_matrix();
    QVERIFY(!part.translation().isZero());
    const auto sourceMatrix = obj->volumes.front()->source.transform.get_matrix();
    const auto print0 = obj->instances[0]->get_matrix();
    const auto print1 = obj->instances[1]->get_matrix();
    const auto assembly0 = obj->instances[0]->get_assemble_transformation().get_matrix();
    const auto assembly1 = initialized ? obj->instances[1]->get_assemble_transformation().get_matrix() : print1;
    const auto offset = obj->instances[1]->get_offset_to_assembly();
    auto translated = assembly1;
    translated.translation() += Slic3r::Vec3d(7.125, 2.5, -3.25);
    auto verifyPose = [&](const ProjectService &project, bool moved) {
      const auto *object = cube(project);
      QVERIFY(object && object->instances.size() == 2);
      QCOMPARE(object->volumes.size(), size_t(1));
      QVERIFY(object->volumes.front()->get_matrix().isApprox(part, 1.e-8));
      QVERIFY(object->volumes.front()->source.transform.get_matrix().isApprox(sourceMatrix, 1.e-8));
      auto *first = object->instances[0];
      auto *second = object->instances[1];
      QVERIFY(first->get_matrix().isApprox(print0, 1.e-8));
      QVERIFY(second->get_matrix().isApprox(print1, 1.e-8));
      QVERIFY(first->is_assemble_initialized());
      QVERIFY(first->get_assemble_transformation().get_matrix().isApprox(assembly0, 1.e-10));
      QCOMPARE(second->is_assemble_initialized(), initialized || moved);
      if (initialized || moved) {
        const auto &actual = second->get_assemble_transformation().get_matrix();
        const auto &expected = moved ? translated : assembly1;
        QVERIFY(actual.linear().isApprox(expected.linear(), 1.e-10));
        QVERIFY((actual.translation() - expected.translation()).norm() < 1.e-5);
        QVERIFY((second->get_offset_to_assembly() - offset).norm() < 1.e-8);
      }
    };

    QVERIFY2(s.editor->canRequestSlice(), qPrintable(s.editor->sliceReadinessReason()));
    const auto presets = s.backend.presetsFingerprintOf();
    s.editor->requestSlice();
    QTRY_VERIFY_WITH_TIMEOUT(!slice->slicing(), 60000);
    QVERIFY2(slice->sliceState() == SliceService::State::Completed, qPrintable(slice->statusLabel()));
    const auto result = slice->plateResultId(0);
    QVERIFY(result && s.editor->canExportGCode());
    const auto before = s.project->projectStateFingerprint();
    QCOMPARE(s.backend.presetsFingerprintOf(), presets);
    auto clean = [&] {
      const bool dirty = s.vm->hasUnsavedChanges();
      if (dirty)
        qWarning() << "model dirty" << s.vm->modelDirty() << before << s.project->projectStateFingerprint()
                   << "presets dirty" << s.vm->presetsDirty() << presets << s.backend.presetsFingerprintOf();
      return !dirty;
    };
    QVERIFY(s.backend.topbarSaveProjectAs(file));
    QCOMPARE(s.project->projectStateFingerprint(), before);
    QCOMPARE(s.backend.presetsFingerprintOf(), presets);
    QVERIFY(succeeded(s.saved));
    QVERIFY2(clean(), "Save As completion");
    const auto history = s.editor->undoRedoManager()->stack()->index();
    s.backend.requestSelectTab(s.backend.tp3DEditor());
    QVERIFY2(clean(), "Preview to Prepare");
    s.backend.requestChangeViewMode(s.backend.vmAssembleView());
    QCOMPARE(s.editor->activeCanvasType(), s.backend.vmAssembleView());
    QVERIFY2(clean(), "Prepare to Assemble");
    s.editor->selectInstanceBySource(0, 1);
    QCOMPARE(s.editor->selectedInstanceIndex(), 1);
    QVERIFY2(clean(), "Select second instance");
    s.editor->setExplosionRatio(1.75f);
    QCOMPARE(s.editor->explosionRatio(), 1.75f);
    QVERIFY2(clean(), "Set explosion ratio");
    QCOMPARE(slice->plateResultId(0), result);
    s.editor->resetExplosionRatio();
    QVERIFY(s.editor->canActivateGizmo(0));
    // Moving back within one gesture must leave an implicit pose implicit.
    const auto start = s.project->assembleOffset(0, 1);
    s.editor->beginGizmoMoveDrag();
    s.editor->applyGizmoMoveDelta(4.f, 0.f, 0.f);
    QCOMPARE(s.project->assembleOffset(0, 1), start + QVector3D(4, 0, 0));
    s.editor->applyGizmoMoveDelta(-4.f, 0.f, 0.f);
    s.editor->endGizmoMoveDrag();
    QCOMPARE(s.editor->undoRedoManager()->stack()->index(), history);
    QVERIFY(!s.vm->hasUnsavedChanges());
    verifyPose(*s.project, false);

    s.editor->beginGizmoMoveDrag();
    s.editor->applyGizmoMoveDelta(7.125f, -3.25f, -2.5f);
    s.editor->endGizmoMoveDrag();
    s.recovery->requestCapture();
    QVERIFY(s.vm->modelDirty() && !s.vm->presetsDirty());
    QVERIFY(s.vm->hasUnsavedChanges());
    QCOMPARE(s.editor->undoRedoManager()->stack()->index(), history + 1);
    const auto after = s.project->projectStateFingerprint();
    QVERIFY(after != before);
    verifyPose(*s.project, true);
    QCOMPARE(slice->plateResultId(0), result);
    QVERIFY(succeeded(s.snapshots));
    const auto draft = s.recovery->recoveryFilePath();
    ProjectService recovered;
    QVERIFY(readArchive(recovered, draft));
    verifyPose(recovered, true);

    s.editor->undo();
    QTRY_VERIFY(!s.vm->isDirty());
    QCOMPARE(s.project->projectStateFingerprint(), before);
    verifyPose(*s.project, false);
    QVERIFY(!QFileInfo::exists(draft));
    QCOMPARE(slice->plateResultId(0), result);
    QVERIFY(s.editor->canExportGCode());
    s.editor->redo();
    QTRY_VERIFY(s.vm->modelDirty());
    QCOMPARE(s.project->projectStateFingerprint(), after);
    verifyPose(*s.project, true);
    QCOMPARE(slice->plateResultId(0), result);
    QVERIFY(s.editor->canExportGCode());
    QVERIFY(s.backend.topbarSaveProject());
    QVERIFY(succeeded(s.saved));
    QVERIFY(!s.vm->hasUnsavedChanges());
    ProjectService reopened;
    QVERIFY(readArchive(reopened, file));
    verifyPose(reopened, true);
  }

  void strokeDuringSaveHasItsOwnUndoBoundary()
  {
    ScopedTestProfile profile;
    QTemporaryDir files;
    QVERIFY(profile.isValid() && files.isValid());
    const auto file = files.filePath("stroke.3mf");
    Session s;
    QVERIFY(s.prepare(file, Fuzzy));
    QVERIFY(s.stroke(Fuzzy));
    const auto first = mask(*s.project, Fuzzy);
    QVERIFY(!first.isEmpty());
    QVERIFY(s.backend.topbarSaveProject());
    QVERIFY(s.project->isSaving());
    QVERIFY(s.stroke(Fuzzy, -4.5f));
    const auto second = mask(*s.project, Fuzzy);
    QVERIFY(second != first);
    QVERIFY(succeeded(s.saved));
    QVERIFY(s.vm->modelDirty());
    ProjectService disk;
    QVERIFY(readArchive(disk, file));
    QCOMPARE(mask(disk, Fuzzy), first);
    s.editor->undo();
    QCOMPARE(mask(*s.project, Fuzzy), first);
    QVERIFY(!s.vm->hasUnsavedChanges());
    s.editor->redo();
    QCOMPARE(mask(*s.project, Fuzzy), second);
    QVERIFY(s.vm->hasUnsavedChanges());
  }

  void textureParametersAndTransientPreview()
  {
    ScopedTestProfile profile;
    QTemporaryDir files;
    QVERIFY(profile.isValid() && files.isValid());
    Session s;
    QVERIFY(s.prepare(files.filePath("texture.3mf"), MaskFirst));
    auto *svc = s.editor->textureDisplacementService();
    auto *volume = s.project->rawModel()->objects.front()->volumes.front();
    const auto &layer = volume->texture_displacement_layers.front();
    const float depth = layer.depth_mm;
    QVERIFY(svc->setTextureLayerEnabled(0, 0, 0, false));
    QVERIFY(svc->updateTextureLayerParam(0, 0, 0, "preview_adjust.brightness", 0.35));
    QVERIFY(!s.vm->hasUnsavedChanges());
    QVERIFY(svc->updateTextureLayerParam(0, 0, 0, "depth_mm", depth + 0.5f));
    QTRY_VERIFY(s.vm->modelDirty());
    QVERIFY(svc->updateTextureLayerParam(0, 0, 0, "depth_mm", depth));
    QTRY_VERIFY(!s.vm->isDirty());
    QVERIFY(svc->updateTextureStackOption(0, 0, "smooth_enabled", true));
    QTRY_VERIFY(s.vm->modelDirty());
    QVERIFY(svc->updateTextureStackOption(0, 0, "smooth_enabled", false));
    QTRY_VERIFY(!s.vm->isDirty());

    // A new allocation with the same PNG is still the same document.
    auto &image = volume->texture_displacement_layers.front().image_data;
    QVERIFY(image && !image->empty());
    const auto original = image;
    image = std::make_shared<std::vector<unsigned char>>(*original);
    QVERIFY(!s.vm->hasUnsavedChanges());
    auto different = std::make_shared<std::vector<unsigned char>>(*original);
    different->back() ^= 1;
    image = different;
    QVERIFY(s.vm->hasUnsavedChanges());
    image = original;
    QVERIFY(!s.vm->hasUnsavedChanges());
  }

  void sameSizeEditsAndRevisionOnlyChanges()
  {
    ProjectService project;
    QVERIFY(project.addPrimitiveToPlate(0) >= 0);
    QVERIFY(project.addPlate());
    auto *obj = project.rawModel()->objects.front();
    auto &height = obj->layer_height_profile;
    const std::vector<double> original{0., 0.2, 5., 0.12, 20., 0.2};
    height.set(original);
    auto &paint = obj->volumes.front()->fuzzy_skin_facets;
    Slic3r::TriangleSelector selector(obj->volumes.front()->mesh());
    selector.set_facet(1, Slic3r::EnforcerBlockerType::ENFORCER);
    QVERIFY(paint.set(selector));
    auto &codes = project.rawModel()->plates_custom_gcodes;
    namespace Code = Slic3r::CustomGCode;
    codes[0] = {Code::SingleExtruder, {{0.4, Code::ColorChange, 1, "#113355", "A"}}};
    const auto saved = project.projectStateFingerprint();
    paint.touch();
    height.touch();
    QCOMPARE(project.projectStateFingerprint(), saved);
    auto modified = original;
    modified[3] = 0.16;
    height.set(modified);
    QVERIFY(project.projectStateFingerprint() != saved);
    height.set(original);
    QCOMPARE(project.projectStateFingerprint(), saved);
    Slic3r::TriangleSelector changed(obj->volumes.front()->mesh());
    changed.set_facet(1, Slic3r::EnforcerBlockerType::BLOCKER);
    QVERIFY(paint.set(changed));
    QVERIFY(project.projectStateFingerprint() != saved);
    QVERIFY(paint.set(selector));
    QCOMPARE(project.projectStateFingerprint(), saved);
    const auto revision = paint.timestamp();
    paint.set_triangle_from_string(2, paint.get_triangle_as_string(1));
    QCOMPARE(paint.timestamp(), revision);
    QVERIFY(project.projectStateFingerprint() != saved);
    QVERIFY(paint.set(selector));
    QCOMPARE(project.projectStateFingerprint(), saved);

    const auto before = codes;
    const auto check = [&](auto mutate) {
      mutate(codes[0]);
      const auto value = project.projectStateFingerprint();
      codes = before;
      return value != saved && project.projectStateFingerprint() == saved;
    };
    QVERIFY(check([](auto &info) { info.mode = Code::MultiExtruder; }));
    QVERIFY(check([](auto &info) { info.gcodes[0].type = Code::ToolChange; }));
    QVERIFY(check([](auto &info) { info.gcodes[0].print_z = 0.6; }));
    QVERIFY(check([](auto &info) { info.gcodes[0].extruder = 2; }));
    QVERIFY(check([](auto &info) { info.gcodes[0].color = "#113356"; }));
    QVERIFY(check([](auto &info) { info.gcodes[0].extra = "B"; }));
    codes[1] = codes.at(0);
    codes.erase(0);
    QVERIFY(project.projectStateFingerprint() != saved);
  }

  void serviceOnlyPauseAndTemplateRoundTrip()
  {
    QTemporaryDir files;
    QVERIFY(files.isValid());
    const auto path = files.filePath("instructions.3mf");
    ProjectService source;
    QVERIFY(source.addPrimitiveToPlate(0) >= 0);
    namespace Code = Slic3r::CustomGCode;
    auto &info = source.rawModel()->plates_custom_gcodes[0];
    info.mode = Code::SingleExtruder;
    info.gcodes = {{0.4, Code::PausePrint, 0, "", "insert part"},
                   {0.8, Code::Template, 0, "", "template"}};
    QVERIFY(source.saveProjectAs(path));
    ProjectService copy;
    QVERIFY(readArchive(copy, path));
    QVERIFY(copy.rawModel());
    QVERIFY(copy.rawModel()->plates_custom_gcodes == source.rawModel()->plates_custom_gcodes);
  }

  void plateOnlyDraftIsRecoverable()
  {
    ScopedTestProfile profile;
    QVERIFY(profile.isValid());
    Session s;
    QCOMPARE(s.project->modelCount(), 0);
    s.recovery->requestCapture();
    QVERIFY(!s.project->isSaving());
    QVERIFY(s.project->renamePlate(0, "Fixtures"));
    s.recovery->requestCapture();
    QVERIFY(s.project->isSaving());
    QVERIFY(succeeded(s.snapshots));
    ProjectService copy;
    QVERIFY(readArchive(copy, s.recovery->recoveryFilePath()));
    QCOMPARE(copy.modelCount(), 0);
    QCOMPARE(copy.plateNames().value(0), QString("Fixtures"));
    QVERIFY(s.vm->modelDirty());
    s.recovery->removeSession();
  }

  void undoDuringCaptureRetiresDraft()
  {
    ScopedTestProfile profile;
    QTemporaryDir files;
    QVERIFY(profile.isValid() && files.isValid());
    Session s;
    QVERIFY(s.prepare(files.filePath("undo.3mf"), Profile));
    QVERIFY(s.apply(Profile));
    s.recovery->requestCapture();
    QVERIFY(s.project->isSaving());
    const auto draft = s.recovery->recoveryFilePath();
    s.editor->undo();
    QVERIFY(succeeded(s.snapshots));
    QVERIFY(!s.vm->hasUnsavedChanges());
    QVERIFY(!QFileInfo::exists(draft));
    QVERIFY(!QFileInfo::exists(draft + ".tmp"));
    s.editor->redo();
    s.recovery->requestCapture();
    QVERIFY(succeeded(s.snapshots));
    QVERIFY(QFileInfo(s.recovery->recoveryFilePath()).size() > 0);
    s.recovery->removeSession();
  }

  void restoreIsUntitledAndRequiresSaveAs()
  {
    ScopedTestProfile profile;
    QTemporaryDir files;
    QVERIFY(profile.isValid() && files.isValid());
    const auto original = files.filePath("original.3mf");
    const auto destination = files.filePath("restored.3mf");
    QString draft;
    {
      Session s;
      QVERIFY(s.prepare(original, Profile));
      QVERIFY(s.apply(Profile));
      s.recovery->requestCapture();
      QVERIFY(succeeded(s.snapshots));
      draft = s.recovery->recoveryFilePath();
      QVERIFY(QFileInfo(draft).size() > 0);
      // Release the lock without firing the application's orderly quit.
    }
    Session next;
    QVERIFY(next.backend.hasPendingRecovery());
    QCOMPARE(next.recovery->recoveryFilePath(), draft);
    QSignalSpy loaded(next.project, &ProjectService::loadFinished);
    next.backend.restorePendingRecovery();
    QVERIFY(succeeded(loaded));
    QVERIFY(!next.backend.hasPendingRecovery());
    QVERIFY(cube(*next.project) && !cube(*next.project)->layer_height_profile.empty());
    QVERIFY(next.vm->hasUnsavedChanges() && next.vm->modelDirty());
    QVERIFY(next.project->currentProjectPath().isEmpty() && next.vm->currentProjectPath().isEmpty());
    QVERIFY(!next.vm->recentProjects().contains(draft));
    QVERIFY(!next.backend.topbarSaveProject());
    QVERIFY(QFileInfo::exists(draft));
    QVERIFY(next.backend.topbarSaveProjectAs(destination));
    QVERIFY(succeeded(next.saved));
    QVERIFY(!next.vm->isDirty());
    QVERIFY(!QFileInfo::exists(draft));
    ProjectService source, result;
    QVERIFY(readArchive(source, original));
    QVERIFY(cube(source) && cube(source)->layer_height_profile.empty());
    QVERIFY(readArchive(result, destination));
    verifyEdit(result, *next.project, Profile);
  }
};

QTEST_MAIN(ProjectDirtyStateTests)
#include "ProjectDirtyStateTests.moc"
