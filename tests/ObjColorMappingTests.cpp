#include "IsolatedTestProfile.h"
#include "core/model/ConfigOptionModel.h"
#include "core/model/PartPlate.h"
#include "core/rendering/PaintOverlayBuilder.h"
#include "core/services/PresetService.h"
#include "core/services/PreviewRenderPackage.h"
#include "core/services/ProjectService.h"
#include "core/services/SliceArtifactExtractor.h"
#include "core/services/SliceConfigBuilder.h"
#include "core/services/project/ProjectFilamentColumns.h"
#include "core/services/SliceService.h"
#include "core/services/UndoRedoManager.h"
#include "core/viewmodels/ConfigViewModel.h"
#include "core/viewmodels/EditorViewModel.h"
#include "core/viewmodels/MixedFilamentEditor.h"
#include "core/viewmodels/PreviewViewModel.h"

#include <libslic3r/Model.hpp>
#include <libslic3r/TriangleSelector.hpp>
#include <QtTest>
#include <QThreadPool>
#include <cstring>

namespace {
constexpr int mmu = int(PaintKind::Mmu);
const QByteArray library =
    "newmtl unused\nKd 1 0 1\nnewmtl red\nKd 1 0 0\nnewmtl blue\nKd 0 0 1\n"
    "newmtl green\nKd 0 1 0\nnewmtl yellow\nKd 1 1 0\n";
const QByteArray mtllib = "mtllib paint palette.mtl\n";
const QString red = "#FF0000", blue = "#0000FF", green = "#00FF00", yellow = "#FFFF00";

// Each object has 8 shared vertices and 12 triangles. Negative references
// intentionally reuse the same local numbers in the next object.
QByteArray cube(const QByteArray &name, int x, const QList<QByteArray> &materials = {},
                const QList<QByteArray> &rgb = {})
{
  const int positions[][3] = {{20,20,0}, {20,0,0}, {0,0,0}, {0,20,0},
                              {20,20,20}, {0,20,20}, {0,0,20}, {20,0,20}};
  const char *quads[] = {"-8 -7 -6 -5", "-4 -3 -2 -1", "-8 -4 -1 -7",
                         "-7 -1 -2 -6", "-6 -2 -3 -5", "-4 -8 -5 -3"};
  QByteArray result = "o " + name + '\n';
  for (int i = 0; i < 8; ++i) {
    result += "v " + QByteArray::number(x + positions[i][0]) + ' ' + QByteArray::number(positions[i][1])
        + ' ' + QByteArray::number(positions[i][2]);
    if (!rgb.value(i).isEmpty())
      result += ' ' + rgb[i];
    result += '\n';
  }
  for (int i = 0; i < 6; ++i) {
    if (!materials.value(i).isEmpty())
      result += "usemtl " + materials[i] + '\n';
    result += QByteArray("f ") + quads[i] + '\n';
  }
  if (materials.isEmpty() && rgb.isEmpty())
    for (int i = 1; i <= 8; ++i)
      result.replace(QByteArray::number(-i), QByteArray::number(9 - i));
  return result;
}

QString writeFile(const QTemporaryDir &dir, const QString &name, const QByteArray &data)
{
  QFile file(dir.filePath(name));
  if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.flush())
    return {};
  return file.fileName();
}

struct Scene {
  ScopedTestProfile profile;
  PresetService presets;
  ProjectService project;
  ConfigViewModel config{&presets, &project};
  SliceService slice{&project};
  UndoRedoManager undo;
  EditorViewModel editor{&project, &slice};

  bool createPreset()
  {
    return profile.isValid() && presets.createCustomPreset(PresetService::FilamentCat, "OBJ PLA",
        {{"filament_type", QStringList{"PLA"}}, {"default_filament_colour", red}});
  }
  bool setup(int count = 2)
  {
    if (!createPreset() || !config.requestCurrentFilamentPreset("OBJ PLA"))
      return false;
    config.setExtruderCount(count);
    editor.setConfigViewModel(&config);
    config.setEditorViewModel(&editor);
    editor.setUndoRedoManager(&undo);
    return config.filamentSlotCount() == count && editor.setFilamentColourForSlot(0, red)
        && editor.setFilamentColourForSlot(1, blue);
  }
  bool mix()
  {
    return editor.commitMixedFilamentSlot(-1, {{"components", QVariantList{1, 2}},
        {"ratiosPercent", QVariantList{60, 40}}, {"gradient", false}}).value("ok").toBool();
  }
  bool load(const QString &path)
  {
    QSignalSpy done(&project, &ProjectService::loadFinished);
    return editor.loadFile(path) && project.loading() && done.wait(30000) && done.first().first().toBool();
  }
  bool assign(const QString &color, int id)
  {
    return editor.assignObjColor(int(editor.pendingObjColors().indexOf(color)), id);
  }
  int assigned(const QString &color) const
  {
    const auto row = editor.pendingObjColors().indexOf(color);
    const auto state = editor.objColorMapping();
    const auto ids = editor.objColorChoices().value("ids").toList();
    return ids.value(state.value("selected").toList().value(row).toInt()).toInt();
  }
  bool apply()
  {
    QSignalSpy finished(&editor, &EditorViewModel::pendingObjColorsChanged);
    return editor.applyPendingObjColors() && editor.objColorMapping().value("busy").toBool()
        && finished.wait(30000) && editor.pendingObjColors().isEmpty();
  }
  bool save(const QString &path)
  {
    project.setProjectConfigOverlay(config.projectPresetConfigOverlay());
    return project.saveProject(path);
  }
  bool reopen(const QString &path)
  {
    // A project open (LoadConfig) restores the plate tool changes too.
    // Exercise the same signal used by BackendContext on a cold open.
    QObject::connect(&project, &ProjectService::projectConfigLoaded, &config, &ConfigViewModel::applyProjectConfig);
    QSignalSpy loaded(&project, &ProjectService::loadFinished);
    if (!createPreset() || !project.loadProject(path) || !loaded.wait(30000) || !loaded.first().first().toBool())
      return false;
    editor.setConfigViewModel(&config);
    config.setEditorViewModel(&editor);
    editor.setUndoRedoManager(&undo);
    return true;
  }
  Slic3r::ModelVolume *volume(int object = 0, int part = 0)
  {
    return project.rawModel()->objects.at(object)->volumes.at(part);
  }
  QByteArray face(int index, int object = 0, int part = 0)
  {
    return QByteArray::fromStdString(volume(object, part)->mmu_segmentation_facets.get_triangle_as_string(index));
  }
  QByteArray snapshot(int object = 0, int part = 0)
  {
    return project.capturePaintSnapshot(object, part, mmu);
  }
  QSet<int> overlayStates()
  {
    const auto overlay = editor.paintOverlayData();
    if (!overlay || overlay->modeLabel != 3)
      return {};
    QSet<int> result;
    quint32 seen = 0;
    for (const auto &range : overlay->ranges) {
      if (range.firstIndex != seen || range.indexCount % 3 || !range.indexCount)
        return {};
      seen += range.indexCount;
      result.insert(range.state);
    }
    if (seen != overlay->indices.size())
      return {};
    return result;
  }
};
} // namespace

class ObjColorMappingTests : public QObject
{
  Q_OBJECT
  QTemporaryDir files;

private slots:
  void initTestCase()
  {
    QVERIFY(installIsolatedTestProfile(files));
    QVERIFY(!writeFile(files, "paint palette.mtl", library).isEmpty());
  }

  void overlayRejectsInvalidFacesWithoutShiftingOtherRanges()
  {
    OWzx::PaintOverlay overlay;
    indexed_triangle_set mesh;
    mesh.vertices = {{1, 2, 3}, {4, 5, 6}, {7, 8, 9}};
    mesh.indices = {{0, 1, 2}};
    auto local = Slic3r::Transform3d::Identity();
    local.translate(Slic3r::Vec3d(4, 5, 6));
    OWzx::appendPaintSurface(overlay, mesh, local, 0, 0, 1);
    mesh.indices = {{-1, 1, 2}, {0, 3, 2}, {0, 1, 4}};
    OWzx::appendPaintSurface(overlay, mesh, local, 0, 1, 2);
    QCOMPARE(overlay.positions.size(), 3);
    QCOMPARE(overlay.ranges.size(), 1);
    mesh.indices.emplace_back(2, 1, 0);
    OWzx::appendPaintSurface(overlay, mesh, local, 1, 2, 17);
    QCOMPARE(overlay.positions.size(), 6);
    QCOMPARE(overlay.positions[3], QVector3D(5, 7, 9));
    QCOMPARE(overlay.indices, QVector<quint32>({0, 1, 2, 5, 4, 3}));
    QCOMPARE(overlay.ranges.size(), 2);
    const auto &range = overlay.ranges.last();
    QCOMPARE(range.firstIndex, 3u);
    QCOMPARE(range.indexCount, 3u);
    QCOMPARE(range.source, 1);
    QCOMPARE(range.volume, 2);
    QCOMPARE(range.state, 17);
  }

  void multiObjectMaterialsRespectHolesAndUndo()
  {
    Scene scene;
    QVERIFY(scene.setup());
    const auto path = writeFile(files, "two.obj", mtllib
        + cube("left", 0, {"", "red", "missing", "blue", "green", "red"})
        + cube("right", 26, {"blue", "green", "red"}));
    QSignalSpy requested(&scene.editor, &EditorViewModel::objColorMappingRequested);
    QVERIFY2(scene.load(path), qPrintable(scene.project.lastError()));
    QCOMPARE(requested.size(), 1);
    QCOMPARE(scene.project.modelCount(), 2);
    QCOMPARE(scene.project.objectNames(), QStringList({"left", "right"}));
    QCOMPARE(scene.editor.pendingObjObjectIndex(), 0);
    auto &editor = scene.editor;
    QCOMPARE(editor.pendingObjColors().size(), 3);
    QCOMPARE(editor.objColorMapping().value("parts").toInt(), 2);
    QCOMPARE(editor.objColorMapping().value("uncolored").toInt(), 4);
    QCOMPARE(scene.assigned(red), 1);
    QCOMPARE(scene.assigned(blue), 2);
    QCOMPARE(scene.assigned(green), -1);
    QVERIFY(!editor.setObjColorLimit(0));
    QVERIFY(!editor.setObjColorLimit(4));
    QVERIFY(editor.setObjColorLimit(2));
    QCOMPARE(editor.pendingObjColors().size(), 2);
    editor.resetObjColors(true);
    QCOMPARE(editor.objColorMapping().value("newCount").toInt(), 0);
    editor.resetObjColors();
    QCOMPARE(editor.pendingObjColors().size(), 3);
    QVERIFY(!editor.assignObjColor(-1, 1));
    QVERIFY(!scene.assign(red, 3));
    QVERIFY(scene.assign(green, 0));
    QVERIFY(scene.assign(blue, 1));
    QVERIFY(scene.assign(red, 2));
    const auto undoIndex = scene.undo.stack()->index();
    QVERIFY(scene.apply());
    QCOMPARE(scene.undo.stack()->index(), undoIndex + 1);
    QCOMPARE(scene.config.filamentSlotCount(), 2);
    for (int object = 0; object < 2; ++object) {
      QCOMPARE(scene.project.objectVolumeCount(object), 1);
      QCOMPARE(scene.volume(object)->mesh().its.indices.size(), size_t(12));
    }
    // The first usemtl is deliberately late. The undefined material and the
    // explicitly unmapped green must not shift the following triangle IDs.
    for (int i : {0, 1, 4, 5, 8, 9})
      QVERIFY(scene.face(i).isEmpty());
    QCOMPARE(scene.face(2), "8");
    QCOMPARE(scene.face(6), "4");
    QCOMPARE(scene.face(10), "8");
    QCOMPARE(scene.face(0, 1), "4");
    QVERIFY(scene.face(2, 1).isEmpty());
    QCOMPARE(scene.face(4, 1), "8");
    const auto left = scene.snapshot(), right = scene.snapshot(1);
    QCOMPARE(scene.overlayStates(), QSet<int>({1, 2}));
    editor.undo();
    QVERIFY(scene.volume()->mmu_segmentation_facets.empty());
    QVERIFY(scene.volume(1)->mmu_segmentation_facets.empty());
    QVERIFY(scene.overlayStates().isEmpty());
    editor.undo();
    QCOMPARE(scene.project.modelCount(), 0);
    editor.redo();
    editor.redo();
    QCOMPARE(scene.snapshot(), left);
    QCOMPARE(scene.snapshot(1), right);
  }

  void groupedFilesKeepSharedVertexSplitsOnTheirOwnVolumes()
  {
    Scene scene;
    QVERIFY(scene.setup(3));
    QVERIFY(scene.editor.setFilamentColourForSlot(2, green));
    const auto plain = writeFile(files, "plain.obj", cube("plain", 0));
    QVERIFY(scene.load(plain));
    QVERIFY(scene.editor.pendingObjColors().isEmpty());
    const auto a = writeFile(files, "vertex.obj", cube("vertex", 30, {},
        {"1 0 0", "255 0 0", "0 0 1", "0 255 0", "0 1 0", "0 1 0", "0 1 0", "0 1 0"}));
    const auto b = writeFile(files, "material.OBJ", mtllib + cube("mtl", 60, {"blue", "red"}));
    QSignalSpy done(&scene.project, &ProjectService::loadFinished);
    QVERIFY(scene.editor.addFilesToCurrentPlateGrouped({a, files.filePath("missing.obj"), b}, true, true));
    QVERIFY(scene.project.loading());
    QVERIFY(done.wait(30000));
    QVERIFY2(done.first().first().toBool(), qPrintable(scene.project.lastError()));
    QCOMPARE(scene.project.modelCount(), 2);
    QCOMPARE(scene.project.objectVolumeCount(1), 2);
    QCOMPARE(scene.editor.pendingObjObjectIndex(), 1);
    QCOMPARE(scene.editor.pendingObjColors().size(), 3);
    QCOMPARE(scene.assigned(green), 3);
    QVERIFY(scene.apply());
    QVERIFY(scene.volume()->mmu_segmentation_facets.empty());
    // Triangle (1,1,2) was lost by Model.cpp's <=2 special case. The second
    // triangle has three distinct corners and a right angle at the last one.
    QCOMPARE(scene.face(0, 1), "844A");
    QCOMPARE(scene.face(1, 1), "480C8413");
    QCOMPARE(scene.face(2, 1), "0C");
    QCOMPARE(scene.face(0, 1, 1), "8");
    QCOMPARE(scene.face(2, 1, 1), "4");
    QCOMPARE(scene.overlayStates(), QSet<int>({1, 2, 3}));
    scene.editor.undo();
    QVERIFY(scene.volume(1)->mmu_segmentation_facets.empty());
    QVERIFY(scene.volume(1, 1)->mmu_segmentation_facets.empty());
  }

  void contextBatchFailureCancelAndPartialVertexInheritance()
  {
    Scene scene;
    QVERIFY(scene.setup());
    auto &editor = scene.editor;
    auto &project = scene.project;
    const auto a = writeFile(files, "relative.obj", mtllib + cube("relative", 0, {"red", "blue"}));
    const auto b = writeFile(files, "corners.obj", cube("corners", 28, {},
        {"0 0 1", "0 0 1", "0 1 0", "1 0 0", "1 0 0", "1 0 0", "1 0 0", "1 0 0"}));
    const auto invalid = writeFile(files, "bad-index.obj", mtllib + cube("bad", 0, {"red"}) + "f 1 2 99\n");
    const auto url = [](const QString &path) { return QUrl::fromLocalFile(path).toString(); };
    QVERIFY(editor.addPrimitiveToPlate(0));
    QVERIFY(editor.addPlate());
    QVERIFY(editor.setCurrentPlateIndex(1));
    QCOMPARE(editor.synchronizeViewportContext(2, -1, -1, -1, 1), 4);
    const auto index = scene.undo.stack()->index();
    QSignalSpy done(&project, &ProjectService::loadFinished);
    QVERIFY(editor.addFilesToContextPlate({url(a), url(invalid)}));
    QVERIFY(done.wait(30000));
    QVERIFY(!done.takeFirst().first().toBool());
    QCOMPARE(project.modelCount(), 1);
    QCOMPARE(scene.undo.stack()->index(), index);
    QVERIFY(editor.pendingObjColors().isEmpty());
    QVERIFY(editor.addFilesToCurrentPlate({a, b}));
    project.cancelLoad();
    QVERIFY(done.wait(30000));
    QVERIFY(!done.takeFirst().first().toBool());
    QCOMPARE(project.modelCount(), 1);
    QCOMPARE(scene.undo.stack()->index(), index);
    QCOMPARE(editor.synchronizeViewportContext(2, -1, -1, -1, 1), 4);
    QVERIFY(editor.addFilesToContextPlate({url(a), url(b)}));
    QVERIFY(done.wait(30000));
    QVERIFY2(done.takeFirst().first().toBool(), qPrintable(project.lastError()));
    QCOMPARE(project.modelCount(), 3);
    QCOMPARE(project.plateIndexForObject(1), 1);
    QCOMPARE(project.plateIndexForObject(2), 1);
    QCOMPARE(scene.undo.stack()->index(), index + 1);
    QVERIFY(scene.assign(green, 0));
    QVERIFY(scene.apply());
    QVERIFY(scene.volume(0)->mmu_segmentation_facets.empty());
    QCOMPARE(scene.face(0, 1), "4");
    QCOMPARE(scene.face(2, 1), "8");
    QCOMPARE(scene.face(0, 2), "088A"); // one unpainted corner in a split triangle
    QCOMPARE(scene.face(2, 2), "4");
    editor.undo();
    editor.undo();
    QCOMPARE(project.modelCount(), 1);
    QCOMPARE(scene.undo.stack()->index(), index);
    editor.redo();
    editor.redo();
    QCOMPARE(scene.face(0, 2), "088A");
    QCOMPARE(project.plateIndexForObject(2), 1);
  }

  void oldLoadCannotReplaceNewDocumentAtFinalProgress()
  {
    Scene scene;
    QVERIFY(scene.setup());
    const auto path = writeFile(files, "early.obj", mtllib + cube("discard", 0, {"red", "green"}));
    bool cleared = false;
    QObject::connect(&scene.project, &ProjectService::loadProgressUpdated, &scene.editor,
        [&](int progress, const QString &) {
      if (progress == 100 && !cleared) {
        cleared = true;
        scene.project.clearProject();
      }
    });
    QSignalSpy request(&scene.editor, &EditorViewModel::objColorMappingRequested);
    QVERIFY(scene.editor.loadFile(path));
    QTRY_VERIFY_WITH_TIMEOUT(cleared, 30000);
    QCOMPARE(scene.project.modelCount(), 0);
    QCOMPARE(request.size(), 0);
    QVERIFY(!scene.undo.canUndo());
    QVERIFY(scene.load(path));
    QCOMPARE(request.size(), 1);
    scene.editor.dismissPendingObjColors();
    QCOMPARE(scene.config.filamentSlotCount(), 2);
    QVERIFY(scene.volume()->mmu_segmentation_facets.empty());
  }

  void boundedPaletteCanBeChangedWithoutReadingSourceAgain()
  {
    Scene scene;
    QVERIFY(scene.setup());
    QByteArray data;
    for (int i = 0; i < 6; ++i) {
      QList<QByteArray> rgb;
      for (int j = 0; j < 8; ++j)
        rgb.append(QByteArray::number(5 * (8 * i + j)) + " 16 220");
      data += cube(QByteArray::number(i), 22 * i, {}, rgb);
    }
    const auto file = writeFile(files, "gradient.obj", data);
    QVERIFY(scene.load(file));
    QCOMPARE(scene.editor.pendingObjColors().size(), 32);
    QCOMPARE(scene.editor.objColorMapping().value("parts").toInt(), 6);
    QVERIFY(QFile::remove(file));
    QVERIFY(scene.editor.setObjColorLimit(2));
    const auto rows = scene.editor.pendingObjColors();
    QCOMPARE(rows.size(), 2);
    QVERIFY(QColor(rows[0].toString()).red() < QColor(rows[1].toString()).red());
    QVERIFY(scene.editor.assignObjColor(0, 2));
    QVERIFY(scene.editor.assignObjColor(1, 1));
    QVERIFY(scene.apply());
    QCOMPARE(scene.face(0, 0), "8");
    QCOMPARE(scene.face(0, 5), "4");
    QCOMPARE(scene.config.filamentSlotCount(), 2);
    QCOMPARE(scene.project.modelCount(), 6);
  }

  void cancelOrObsoleteDraftNeverTouchesAnotherMesh()
  {
    Scene scene;
    QVERIFY(scene.setup());
    auto &editor = scene.editor;
    const auto path = writeFile(files, "cancel.obj", mtllib + cube("colors", 0, {"green", "yellow"}));
    QVERIFY(scene.load(path));
    const auto initial = scene.undo.stack()->index();
    QCOMPARE(editor.objColorMapping().value("newCount").toInt(), 2);
    QVERIFY(editor.applyPendingObjColors());
    QVERIFY(!editor.applyPendingObjColors());
    QVERIFY(!scene.assign(green, 1));
    editor.dismissPendingObjColors();
    QVERIFY(QThreadPool::globalInstance()->waitForDone(30000));
    QCoreApplication::processEvents();
    QCOMPARE(scene.project.modelCount(), 1);
    QCOMPARE(scene.config.filamentSlotCount(), 2);
    QVERIFY(scene.volume()->mmu_segmentation_facets.empty());
    QCOMPARE(scene.undo.stack()->index(), initial);

    QSignalSpy done(&scene.project, &ProjectService::loadFinished);
    QVERIFY(editor.addFilesToCurrentPlate({path}));
    QVERIFY(done.wait(30000));
    QVERIFY(done.first().first().toBool());
    QCOMPARE(editor.pendingObjObjectIndex(), 1);
    QVERIFY(editor.applyPendingObjColors());
    QVERIFY(scene.project.moveObject(1, 0));
    QVERIFY(QThreadPool::globalInstance()->waitForDone(30000));
    QCoreApplication::processEvents();
    QVERIFY(editor.pendingObjColors().isEmpty());
    QVERIFY(scene.volume()->mmu_segmentation_facets.empty());
    QVERIFY(scene.volume(1)->mmu_segmentation_facets.empty());
    QCOMPARE(scene.config.filamentSlotCount(), 2);

    QVERIFY(scene.load(path));
    QVERIFY(editor.setFilamentColourForSlot(1, "#1010FF"));
    QVERIFY(!editor.applyPendingObjColors());
    QVERIFY(!editor.objColorMapping().value("error").toString().isEmpty());
    editor.resetObjColors(true);
    QVERIFY(editor.applyPendingObjColors());
    scene.project.clearProject();
    QVERIFY(QThreadPool::globalInstance()->waitForDone(30000));
    QCoreApplication::processEvents();
    QCOMPARE(scene.project.modelCount(), 0);
    QVERIFY(editor.pendingObjColors().isEmpty());
    QVERIFY(!editor.applyPendingObjColors());
  }

  void highPaintSlotsSurvive3mfPickingAndLocalRepaint()
  {
    Scene scene;
    QVERIFY(scene.setup(32));
    auto &editor = scene.editor;
    const QStringList colors{"#910534", "#0A7821", "#34B3FE"};
    const QList<int> ids{5, 17, 32};
    for (int i = 0; i < ids.size(); ++i)
      QVERIFY(editor.setFilamentColourForSlot(ids[i] - 1, colors[i]));
    const auto path = writeFile(files, "high.obj", mtllib + cube("high", 0, {"red", "green", "blue"}));
    QVERIFY(scene.load(path));
    QVERIFY(scene.assign(red, 5));
    QVERIFY(scene.assign(green, 17));
    QVERIFY(scene.assign(blue, 32));
    QVERIFY(!scene.assign(red, 33));
    QVERIFY(!scene.assign(red, -1));
    QVERIFY(scene.apply());
    QCOMPARE(scene.face(0), "2C");
    QCOMPARE(scene.face(2), "EC");
    QCOMPARE(scene.face(4), "EFC");
    QCOMPARE(scene.overlayStates(), QSet<int>({5, 17, 32}));
    const auto original = scene.snapshot();
    editor.undo();
    QVERIFY(scene.volume()->mmu_segmentation_facets.empty());
    editor.redo();
    QCOMPARE(scene.snapshot(), original);
    const auto projectPath = files.filePath("high.3mf");
    QVERIFY2(scene.save(projectPath), qPrintable(scene.project.lastError()));
    QVERIFY(QFile::remove(path));

    Scene fresh;
    QVERIFY2(fresh.reopen(projectPath), qPrintable(fresh.project.lastError()));
    auto &paint = fresh.editor;
    QCOMPARE(fresh.project.objectVolumeCount(0), 1);
    QCOMPARE(paint.mmuExtruderCount(), 32);
    QCOMPARE(fresh.overlayStates(), QSet<int>({5, 17, 32}));
    for (int i = 0; i < ids.size(); ++i)
      QCOMPARE(paint.extrudersColors().at(ids[i] - 1).toString().toUpper(), colors[i]);
    paint.selectObject(0);
    paint.setActivePaintKind(mmu);
    paint.setMmuSelectedExtruder(31);
    paint.setMmuSelectedExtruder(32);
    QCOMPARE(paint.mmuSelectedExtruder(), 31);
    const auto box = fresh.project.selectionWorldBoundingBox({0});
    QVERIFY(!box.isEmpty());
    const QVector3D origin(0.5f * (box.value("minX").toFloat() + box.value("maxX").toFloat()) + 2,
                           box.value("maxY").toFloat() + 50,
                           0.5f * (box.value("minZ").toFloat() + box.value("maxZ").toFloat()) - 1);
    const QVector3D down(0, -1, 0);
    const auto hit = paint.paintHoverPoint(0, origin, down, down);
    QCOMPARE(hit.w(), 1.f);
    QVERIFY(std::abs(hit.y() - box.value("maxY").toFloat()) < 0.001f);
    const auto stroke = [&](int state) {
      return paint.paintAtFacet(-1, -1, -1, 0, 0, 0, state, 2., 1, 0, origin, down, origin, down);
    };
    const auto before = fresh.snapshot();
    QVERIFY(!stroke(33));
    QCOMPARE(fresh.snapshot(), before);
    QVERIFY(stroke(2));
    const auto after = fresh.snapshot();
    QVERIFY(before != after);
    QCOMPARE(fresh.face(0), "2C"); // opposite side
    QCOMPARE(fresh.face(4), "EFC");
    QCOMPARE(fresh.overlayStates(), QSet<int>({2, 5, 17, 32}));
    paint.undo();
    QCOMPARE(fresh.snapshot(), before);
    paint.redo();
    QCOMPARE(fresh.snapshot(), after);
  }

  void twoInsertsShiftExistingMixAndProjectReferencesAsOneEdit()
  {
    Scene scene;
    QVERIFY(scene.setup());
    auto &project = scene.project;
    auto &config = scene.config;
    auto &editor = scene.editor;
    const auto path = writeFile(files, "first.obj", mtllib + cube("existing", 0, {"blue"}));
    QVERIFY(scene.load(path));
    editor.dismissPendingObjColors();
    QVERIFY(project.addPlate());
    // Start with two physical slots on two heads. Appending the virtual
    // recipe must use the same direction and load/unload rules as insertion.
    config.applyProjectConfig({{"filament_settings_id", config.slotFilamentPresetNames()},
        {"filament_colour", config.slotFilamentColours()}, {"nozzle_diameter", QStringList{"0.4", "0.4"}},
        {"flush_multiplier", QStringList{"1", "1"}},
        {"flush_volumes_matrix", QStringList{"0","100","110","0", "0","130","150","0"}},
        {"flush_volumes_vector", QStringList{"10","20","30","40"}}});
    QVERIFY(scene.mix());
    auto recipe = config.filamentSlots();
    QCOMPARE(recipe.flushMatrix.toStringList(),
        QStringList({"0","100","30", "110","0","50", "30","50","0",
                     "0","130","30", "150","0","50", "30","50","0"}));
    QCOMPARE(recipe.flushVolumes.toStringList(), QStringList({"10","20","30","40","10","20"}));
    // Distinguish each direction on both heads. The old mix at C moves to E.
    recipe.flushMatrix = QStringList{"0","100","300", "110","0","200", "310","210","0",
                                     "0","130","360", "150","0","280", "390","290","0"};
    recipe.flushVolumes = QStringList{"10","20","30","40","50","60"};
    config.restoreFilamentSlots(recipe);
    const auto checkFlush = [](ConfigViewModel &vm) {
      const QStringList wanted{"0","100","30","30","300", "110","0","50","50","200",
          "30","50","0","30","70", "30","50","30","0","70", "310","210","70","70","0",
          "0","130","30","30","360", "150","0","50","50","280",
          "30","50","0","30","70", "30","50","30","0","70", "390","290","70","70","0"};
      const QStringList pairs{"10","20","30","40","10","20","10","20","50","60"};
      QCOMPARE(OWzx::projectFlushColumn(vm.filamentSlots().flushMatrix), wanted);
      QCOMPARE(OWzx::projectFlushColumn(vm.filamentSlots().flushVolumes), pairs);
      OWzx::SliceConfigInputs inputs;
      inputs.mergedPresetConfig = vm.mergedConfigValues();
      inputs.filamentSlotNames = vm.slotFilamentPresetNames();
      inputs.filamentSlotValues = vm.slotFilamentPresetValues();
      inputs.filamentSlotColours = vm.slotFilamentColours();
      inputs.mixedFilamentConfig = vm.mixedFilamentConfigOverlay();
      const auto engine = OWzx::SliceConfigBuilder::buildSlicePrintConfig(inputs);
      const auto *matrix = engine.option<Slic3r::ConfigOptionFloats>("flush_volumes_matrix");
      const auto *volumes = engine.option<Slic3r::ConfigOptionFloats>("flush_volumes_vector");
      QVERIFY(matrix && volumes);
      QCOMPARE(matrix->values.size(), size_t(wanted.size()));
      QCOMPARE(volumes->values.size(), size_t(pairs.size()));
      for (int i = 0; i < wanted.size(); ++i)
        QCOMPARE(matrix->values.at(i), wanted[i].toDouble());
      for (int i = 0; i < pairs.size(); ++i)
        QCOMPARE(volumes->values.at(i), pairs[i].toDouble());
    };
    const int manual = int(OWzx::FilamentMapMode::fmmManual);
    QVERIFY(project.setPlateFilamentMap(0, manual, {1, 2, 2}));
    QVERIFY(project.setPlateFilamentNozzleMap(0, {0, 1, 1}));
    QVERIFY(project.setPlateFilamentVolumeMap(0, {1, 0, 1}));
    QVERIFY(project.setPlateFilamentMap(1, manual, {2, 1, 2}));
    QVERIFY(project.plateFilamentNozzleMap(1).isEmpty());
    QVERIFY(project.setPlateFirstLayerSeqChoice(0, 1));
    QVERIFY(project.setPlateFirstLayerSeqOrder(0, {3, 1, 2}));
    QVERIFY(project.setPlateOtherLayersSeqChoice(0, 1));
    QVERIFY(project.addPlateOtherLayersSeqEntry(0, 2, 20));
    QVERIFY(project.setPlateOtherLayersSeqOrder(0, 0, {1, 3, 2}));
    const auto key = QStringLiteral("sparse_infill_filament_id");
    config.applyFilamentSlotKeyValues({{key, 3}});
    QVERIFY(project.setPlateScopedOptionValue(1, key, 3));
    QVERIFY(project.setScopedOptionValue(0, -1, "extruder", 3));
    QVERIFY(project.setVolumeExtruderId(0, 0, 3));
    QVERIFY(project.addObjectLayerRange(0, 0., 0.8));
    QVERIFY(project.setLayerRangeValue(0, 0, "layer_height", 0.2));
    QVERIFY(project.setLayerRangeValue(0, 0, "extruder", 3));
    using Tool = Slic3r::CustomGCode::Type;
    project.rawModel()->plates_custom_gcodes[0].gcodes = {{0.4, Tool::ToolChange, 3, {}, {}},
                                                         {0.8, Tool::ToolChange, 0, {}, {}}};
    Slic3r::TriangleSelector original(scene.volume()->mesh());
    original.set_facet(1, Slic3r::EnforcerBlockerType::Extruder3);
    original.set_facet(2, Slic3r::EnforcerBlockerType::Extruder2);
    QVERIFY(project.writePaintToModelVolume(0, 0, PaintKind::Mmu, original));
    const auto previous = scene.snapshot();
    const auto second = writeFile(files, "second.obj", mtllib + cube("new", 26, {"green", "yellow", "red"}));
    QVERIFY(project.setCurrentPlateIndex(1));
    QSignalSpy done(&project, &ProjectService::loadFinished);
    QVERIFY(editor.addFilesToCurrentPlate({second}));
    QVERIFY(done.wait(30000));
    QVERIFY2(done.first().first().toBool(), qPrintable(project.lastError()));
    QCOMPARE(project.modelCount(), 2);
    QCOMPARE(project.plateIndexForObject(1), 1);
    QCOMPARE(editor.pendingObjObjectIndex(), 1);
    editor.setMmuSelectedExtruder(2);
    QVERIFY(scene.assign(red, 3));
    QVERIFY(scene.assign(green, -1));
    QVERIFY(scene.assign(yellow, -1));
    const int greenId = editor.pendingObjColors().indexOf(green) < editor.pendingObjColors().indexOf(yellow) ? 3 : 4;
    const int yellowId = 7 - greenId;
    const auto index = scene.undo.stack()->index();
    QVERIFY(scene.apply());
    QCOMPARE(scene.undo.stack()->index(), index + 1);
    QCOMPARE(config.physicalFilamentSlotCount(), 4);
    checkFlush(config);
    QCOMPARE(config.mixedFilamentSlotIndices(), QList<int>({4}));
    QCOMPARE(config.filamentSlots().mixedComponents.at(4), recipe.mixedComponents.at(2));
    QCOMPARE(config.filamentColourForSlot(4), recipe.colours.at(2));
    QCOMPARE(config.filamentColourForSlot(greenId - 1), green);
    QCOMPARE(config.filamentColourForSlot(yellowId - 1), yellow);
    QCOMPARE(editor.mmuSelectedExtruder(), 4);
    QCOMPARE(config.filamentSlotKeyValues().value(key).toInt(), 5);
    QCOMPARE(project.plateScopedOptionValue(1, key, {}).toInt(), 5);
    QCOMPARE(project.scopedOptionValue(0, -1, "extruder").toInt(), 5);
    QCOMPARE(project.volumeExtruderId(0, 0), 5);
    QCOMPARE(project.layerRangeValue(0, 0, "extruder").toInt(), 5);
    QCOMPARE(project.plateFilamentMaps(0), QList<int>({1, 2, 1, 1, 2}));
    QCOMPARE(project.plateFilamentNozzleMap(0), QList<int>({0, 1, 0, 0, 1}));
    QCOMPARE(project.plateFilamentVolumeMap(0), QList<int>({1, 0, 0, 0, 1}));
    QCOMPARE(project.plateFilamentMaps(1), QList<int>({2, 1, 1, 1, 2}));
    QVERIFY(project.plateFilamentNozzleMap(1).isEmpty());
    QCOMPARE(project.plateFirstLayerSeqOrder(0), QVariantList({5, 1, 2}));
    QCOMPARE(project.plateOtherLayersSeqOrder(0, 0), QVariantList({1, 5, 2}));
    QCOMPARE(project.rawModel()->plates_custom_gcodes.at(0).gcodes.at(0).extruder, 5);
    QCOMPARE(project.rawModel()->plates_custom_gcodes.at(0).gcodes.at(1).extruder, 0);
    QVERIFY(scene.face(0).isEmpty());
    QCOMPARE(scene.face(1), "2C");
    QCOMPARE(scene.face(2), "8");
    QCOMPARE(scene.face(0, 1), greenId == 3 ? "0C" : "1C");
    QCOMPARE(scene.face(2, 1), yellowId == 3 ? "0C" : "1C");
    QCOMPARE(scene.face(4, 1), "2C"); // pre-existing mix, not the first newly added slot
    const auto left = scene.snapshot(), right = scene.snapshot(1);
    editor.undo();
    QCOMPARE(scene.undo.stack()->index(), index);
    QCOMPARE(scene.snapshot(), previous);
    QCOMPARE(config.filamentSlots().flushMatrix, recipe.flushMatrix);
    QCOMPARE(config.filamentSlots().flushVolumes, recipe.flushVolumes);
    QVERIFY(scene.volume(1)->mmu_segmentation_facets.empty());
    QCOMPARE(config.mixedFilamentSlotIndices(), QList<int>({2}));
    QCOMPARE(config.filamentSlotKeyValues().value(key).toInt(), 3);
    QCOMPARE(project.plateScopedOptionValue(1, key, {}).toInt(), 3);
    QCOMPARE(project.volumeExtruderId(0, 0), 3);
    QCOMPARE(project.plateFirstLayerSeqOrder(0), QVariantList({3, 1, 2}));
    QCOMPARE(project.plateOtherLayersSeqOrder(0, 0), QVariantList({1, 3, 2}));
    QCOMPARE(project.rawModel()->plates_custom_gcodes.at(0).gcodes.at(0).extruder, 3);
    QCOMPARE(project.plateFilamentMaps(1), QList<int>({2, 1, 2}));
    QCOMPARE(editor.mmuSelectedExtruder(), 2);
    editor.redo();
    QCOMPARE(scene.snapshot(), left);
    QCOMPARE(scene.snapshot(1), right);
    QCOMPARE(editor.mmuSelectedExtruder(), 4);
    checkFlush(config);
    const auto archive = files.filePath("plates.3mf");
    QVERIFY2(scene.save(archive), qPrintable(project.lastError()));
    Scene fresh;
    QVERIFY2(fresh.reopen(archive), qPrintable(fresh.project.lastError()));
    QCOMPARE(fresh.config.mixedFilamentSlotIndices(), QList<int>({4}));
    checkFlush(fresh.config);
    QCOMPARE(fresh.config.filamentSlots().mixedComponents, config.filamentSlots().mixedComponents);
    QCOMPARE(fresh.config.filamentColourForSlot(greenId - 1), green);
    QCOMPARE(fresh.project.plateFilamentMaps(0), project.plateFilamentMaps(0));
    QCOMPARE(fresh.project.plateFilamentMaps(1), project.plateFilamentMaps(1));
    QCOMPARE(fresh.project.plateFilamentNozzleMap(0), project.plateFilamentNozzleMap(0));
    QCOMPARE(fresh.project.plateFilamentVolumeMap(0), project.plateFilamentVolumeMap(0));
    QCOMPARE(fresh.project.plateIndexForObject(1), 1);
    QCOMPARE(fresh.project.volumeExtruderId(0, 0), 5);
    QCOMPARE(fresh.project.plateFirstLayerSeqOrder(0), QVariantList({5, 1, 2}));
    QCOMPARE(fresh.project.plateOtherLayersSeqOrder(0, 0), QVariantList({1, 5, 2}));
    const auto &commands = fresh.project.rawModel()->plates_custom_gcodes;
    QVERIFY(commands.count(0));
    QCOMPARE(commands.at(0).gcodes.size(), size_t(2));
    QCOMPARE(commands.at(0).gcodes.at(0).extruder, 5);
    QCOMPARE(commands.at(0).gcodes.at(1).extruder, 0);
    QCOMPARE(fresh.face(1), "2C");
    QCOMPARE(fresh.face(2), "8");
    QCOMPARE(fresh.face(0, 1), scene.face(0, 1));
    QCOMPARE(fresh.face(4, 1), "2C");

    // Delete a new physical slot after cold-open. The values on both sides
    // of the old mix survive again, including the second head's asymmetry.
    QVERIFY(fresh.editor.deleteFilamentSlot(2));
    const auto removed = OWzx::projectFlushColumn(fresh.config.filamentSlots().flushMatrix);
    QCOMPARE(removed.size(), 32);
    QCOMPARE(removed.at(3), "300");
    QCOMPARE(removed.at(12), "310");
    QCOMPARE(removed.at(16 + 3), "360");
    QCOMPARE(removed.at(16 + 12), "390");
    fresh.editor.undo();
    checkFlush(fresh.config);
  }

  void rejectedInsertAndConfigFailureLeaveNoUndoOrPartialChange()
  {
    Scene scene;
    QVERIFY(scene.setup(31));
    auto &editor = scene.editor;
    auto &config = scene.config;
    auto &project = scene.project;
    const auto path = writeFile(files, "limit.obj", mtllib + cube("limit", 0, {"green", "yellow"}));
    QVERIFY(scene.load(path));
    editor.dismissPendingObjColors();
    QVERIFY(scene.mix());
    QCOMPARE(config.mixedFilamentSlotIndices(), QList<int>({31}));
    Slic3r::TriangleSelector existing(scene.volume()->mesh());
    existing.set_facet(0, Slic3r::EnforcerBlockerType::ExtruderMax);
    QVERIFY(project.writePaintToModelVolume(0, 0, PaintKind::Mmu, existing));
    const auto original = scene.snapshot();
    QVERIFY(scene.load(path));
    QVERIFY(scene.assign(green, -1));
    QVERIFY(scene.assign(yellow, -1));
    QVERIFY(!editor.objColorMapping().value("canApply").toBool());
    QVERIFY(!editor.applyPendingObjColors());
    QVERIFY(scene.assign(green, 1));
    const auto index = scene.undo.stack()->index();
    QVERIFY(editor.applyPendingObjColors());
    QTRY_VERIFY_WITH_TIMEOUT(!editor.objColorMapping().value("busy").toBool(), 30000);
    QVERIFY(!editor.objColorMapping().value("error").toString().isEmpty());
    QCOMPARE(scene.snapshot(), original);
    QCOMPARE(config.filamentSlotCount(), 32);
    QVERIFY(scene.volume(1)->mmu_segmentation_facets.empty());
    QCOMPARE(scene.undo.stack()->index(), index);
    QVERIFY(scene.assign(yellow, 2));
    QVERIFY(scene.apply()); // user can recover in the same dialog
    QCOMPARE(scene.face(0, 1), "4");
    QCOMPARE(scene.face(2, 1), "8");

    using Edit = OWzx::FilamentSlotEdit;
    Edit edit{Edit::Insert, 31};
    edit.previousCount = 63;
    edit.insertCount = 2;
    QVERIFY(!project.prepareFilamentSlotRemap(edit));
    edit.insertCount = 0;
    QVERIFY(!project.prepareFilamentSlotRemap(edit));
    Scene failed;
    QVERIFY(failed.setup());
    QVERIFY(failed.load(path));
    failed.editor.dismissPendingObjColors();
    QVERIFY(failed.mix());
    auto initialized = failed.config.filamentSlots();
    initialized.flushMatrix = QStringList{"0","60","65","40","0","75","55","85","0"};
    initialized.flushVolumes = QStringList{"10","20","30","40","50","60"};
    failed.config.restoreFilamentSlots(initialized);
    const auto before = failed.config.filamentSlots();
    const auto count = failed.undo.stack()->count();
    const auto selectors = failed.config.filamentSlotKeyValues();
    QSignalSpy published(&failed.config, &ConfigViewModel::sliceAffectingConfigChanged);
    bool inserted = false, wrotePaint = false;
    edit.slot = 2;
    edit.insertCount = 2;
    // Exercise rollback after the actual insertion and first colour write.
    // A malformed second colour is never normally emitted by the reader.
    QVERIFY(!failed.editor.changeFilamentSlot(edit, "invalid second color", [&] {
      inserted = failed.config.insertPhysicalFilamentSlots(2)
          && failed.config.setFilamentColourForSlot(2, green);
      return inserted && failed.config.setFilamentColourForSlot(3, "not-a-color");
    }, [&](bool) { wrotePaint = true; }));
    QVERIFY(inserted);
    QVERIFY(!wrotePaint);
    QCOMPARE(published.count(), 0);
    QCOMPARE(failed.undo.stack()->count(), count);
    QCOMPARE(failed.config.filamentSlotCount(), 3);
    QCOMPARE(failed.config.filamentSlots().colours, before.colours);
    QCOMPARE(failed.config.filamentSlots().mixedComponents, before.mixedComponents);
    QCOMPARE(failed.config.filamentSlots().flushMatrix, before.flushMatrix);
    QCOMPARE(failed.config.filamentSlots().flushVolumes, before.flushVolumes);
    QCOMPARE(failed.config.filamentSlotKeyValues(), selectors);
    QVERIFY(failed.volume()->mmu_segmentation_facets.empty());
  }

  void sharedInstancesRevokeOnlyTheirOwnPlatesThroughPaintAndReplay()
  {
    Scene scene;
    QVERIFY(scene.setup());
    auto &project = scene.project;
    auto &editor = scene.editor;
    auto &slice = scene.slice;
    project.setBedSize(220, 220);
    auto geometry = cube("shared", 0, {"red"});
    geometry.replace(" 20\n", " 2\n"); // 2 mm tall, same 12 facets
    const auto path = writeFile(files, "shared.obj", mtllib + geometry);
    QVERIFY(scene.load(path));
    QVERIFY(project.addPlate());
    QVERIFY(project.addPlate());
    QCOMPARE(project.addObjectInstance(0), 1);
    const auto offset = project.rawModel()->objects[0]->instances[0]->get_offset();
    const Slic3r::Vec3d second = offset + project.plateOrigin(1) - project.plateOrigin(0);
    QVERIFY(project.setInstancePosition(0, 1, float(second.x()), float(second.z()), float(-second.y())));
    QVERIFY(project.setCurrentPlateIndex(2));
    QCOMPARE(project.addPrimitiveToPlate(0, {12., 12., 2.}), 1);
    project.rebuildPlateMembership(false);
    editor.rebuildAndNotify();
    QCOMPARE(project.platesForObjectInstances(0), QList<int>({0, 1}));
    QCOMPARE(project.platesForObjectInstances(1), QList<int>({2}));
    slice.setBedShape({{0, 0}, {220, 0}, {220, 220}, {0, 220}});
    slice.setMergedPresetConfig({{"printable_height", 250.}, {"nozzle_diameter", QVariantList{0.4}},
                                 {"enable_prime_tower", false}, {"layer_height", 0.2}});
    // Slice all three once. Re-adopt their own actual G-code through the
    // production previous-result path to exercise each invalidation afresh.
    const auto seed = [&]() -> bool {
      for (int plate = 0; plate < 3; ++plate) {
        if (slice.hasPlateResult(plate))
          continue;
        if (!editor.setCurrentPlateIndex(plate))
          return false;
        QSignalSpy finished(&slice, &SliceService::sliceFinished);
        QSignalSpy failed(&slice, &SliceService::sliceFailed);
        const auto previous = files.filePath(QString("seed-%1.gcode").arg(plate));
        const bool reuse = QFileInfo::exists(previous);
        if (reuse) {
          if (!slice.loadGCodeFromPrevious(previous))
            return false;
        } else {
          slice.startSlicePlate(plate);
        }
        if (!QTest::qWaitFor([&] { return !finished.isEmpty() || !failed.isEmpty(); }, 120000)
            || !failed.isEmpty() || !slice.hasPlateResult(plate)) {
          qWarning() << plate << failed;
          return false;
        }
        if (!reuse && !QFile::copy(slice.plateOutputPath(plate), previous))
          return false;
      }
      return editor.setCurrentPlateIndex(2);
    };
    QVERIFY(seed());
    const auto third = slice.plateResultId(2);
    const auto scoped = [&] {
      return !slice.hasPlateResult(0) && !slice.hasPlateResult(1)
          && slice.hasPlateResult(2) && slice.plateResultId(2) == third;
    };
    QVERIFY(scene.assign(red, 1));
    QVERIFY(scene.apply());
    QVERIFY(scoped());
    QVERIFY(seed());
    editor.undo();
    QVERIFY(scoped());
    QVERIFY(scene.volume()->mmu_segmentation_facets.empty());
    QVERIFY(seed());
    editor.redo();
    QVERIFY(scoped());
    QCOMPARE(scene.face(0), "4");

    for (auto kind : {PaintKind::Mmu, PaintKind::Support, PaintKind::Seam}) {
      QVERIFY(seed());
      QVERIFY(editor.setCurrentPlateIndex(0));
      editor.selectInstanceBySource(0, 0);
      editor.setActivePaintKind(int(kind));
      const auto box = project.instanceWorldBoundingBox(0, 0);
      QVERIFY(!box.isEmpty());
      const QVector3D origin(box.value("minX").toFloat() + 4, box.value("maxY").toFloat() + 25,
                             box.value("minZ").toFloat() + 7);
      const QVector3D down(0, -1, 0);
      const int state = kind == PaintKind::Mmu ? 2 : 1;
      QVERIFY(editor.paintAtFacet(-1, -1, -1, 0, 0, 0, state, 2., 1, 0, origin, down, origin, down));
      QVERIFY(scoped());
      const auto painted = project.capturePaintSnapshot(0, 0, int(kind));
      QVERIFY(!painted.isEmpty());
      QVERIFY(seed());
      QCOMPARE(project.currentPlateIndex(), 2);
      editor.undo();
      QVERIFY(scoped());
      QVERIFY(project.capturePaintSnapshot(0, 0, int(kind)) != painted);
      QVERIFY(seed());
      editor.redo();
      QVERIFY(scoped());
      QCOMPARE(project.capturePaintSnapshot(0, 0, int(kind)), painted);
      QVERIFY(seed());
      QVERIFY(editor.setCurrentPlateIndex(0));
      editor.selectInstanceBySource(0, 0);
      if (kind == PaintKind::Mmu)
        QVERIFY(editor.clearMmuSegmentation());
      else if (kind == PaintKind::Support)
        editor.clearSupportPaintOnSelection();
      else
        editor.clearSeamPaintOnSelection();
      QVERIFY(!project.hasPaintOnModelVolume(0, 0, kind));
      QVERIFY(scoped());
      QVERIFY(seed());
      QCOMPARE(project.currentPlateIndex(), 2);
      editor.undo(); // clear is a macro of paint commands
      QVERIFY(scoped());
      QCOMPARE(project.capturePaintSnapshot(0, 0, int(kind)), painted);
      QVERIFY(seed());
      editor.redo();
      QVERIFY(scoped());
      QVERIFY(!project.hasPaintOnModelVolume(0, 0, kind));
    }
    const auto destination = files.filePath("unrelated-C.gcode");
    QSignalSpy exported(&slice, &SliceService::exportFinished);
    QVERIFY(!slice.exportPlateGCodeToPath(0, files.filePath("stale-A.gcode")));
    QVERIFY(!slice.exportPlateGCodeToPath(1, files.filePath("stale-B.gcode")));
    QVERIFY(slice.exportPlateGCodeToPath(2, destination));
    QTRY_VERIFY_WITH_TIMEOUT(!exported.isEmpty(), 30000);
    QVERIFY(QFileInfo(destination).size() > 0);
  }

  void mixedPaintExportsOnlyPhysicalToolsAndUndoRevokesOutput_data()
  {
    QTest::addColumn<bool>("fromTarget");
    QTest::newRow("manual") << false;
    QTest::newRow("target-from-obj-dialog") << true;
  }

  void mixedPaintExportsOnlyPhysicalToolsAndUndoRevokesOutput()
  {
    QFETCH(bool, fromTarget);
    Scene scene;
    QVERIFY(scene.setup());
    if (fromTarget) {
      QVERIFY(scene.editor.setFilamentColourForSlot(0, "#0086D6"));
      QVERIFY(scene.editor.setFilamentColourForSlot(1, "#EC008C"));
    }
    const auto path = writeFile(files, "tools.obj", mtllib + cube("tools", 0, {"red", "green"}));
    QVERIFY(scene.load(path));
    if (fromTarget) {
      QVERIFY(scene.assign(red, 1));
      auto *mix = qobject_cast<MixedFilamentEditor *>(scene.config.mixedEditor());
      QVERIFY(mix);
      mix->begin(&scene.editor, -1, -1, "#746BA8", int(scene.editor.pendingObjColors().indexOf(green)));
      mix->setMode(1);
      QTRY_VERIFY(!mix->candidates().isEmpty() && mix->preview().value("valid").toBool());
      QCOMPARE(mix->preview().value("color").toString(), QString("#746BA8"));
      QCOMPARE(mix->accept(), 2);
      mix->end();
      QCOMPARE(scene.assigned(red), 1);
      QCOMPARE(scene.assigned(green), 3);
      QCOMPARE(scene.config.filamentSlots().mixedSources.at(2), QString("CMYW/measured"));
    } else {
      QVERIFY(scene.mix());
      scene.editor.resetObjColors();
      QVERIFY(scene.assign(red, 1));
      QVERIFY(scene.assign(green, 3));
    }
    QVERIFY(scene.apply());
    QCOMPARE(scene.face(0), "4");
    QCOMPARE(scene.face(2), "0C");
    const QString sublayers = QStringLiteral("enable_mixed_color_sublayer");
    auto *options = qobject_cast<ConfigOptionModel *>(scene.config.printOptions());
    QVERIFY(options);
    const int row = options->indexOfKey(sublayers);
    QVERIFY(row >= 0);
    options->setValue(row, true);
    QVERIFY(scene.config.projectPresetConfigOverlay().value(sublayers).toBool());
    const int tower = options->indexOfKey(QStringLiteral("enable_prime_tower"));
    QVERIFY(tower >= 0);
    options->setValue(tower, fromTarget);
    const auto archive = files.filePath("tools.3mf");
    QVERIFY2(scene.save(archive), qPrintable(scene.project.lastError()));
    Scene fresh;
    QVERIFY2(fresh.reopen(archive), qPrintable(fresh.project.lastError()));
    QCOMPARE(fresh.config.mixedFilamentSlotIndices(), QList<int>({2}));
    QCOMPARE(fresh.face(0), scene.face(0));
    QCOMPARE(fresh.face(2), scene.face(2));
    const auto restored = fresh.config.mergedConfigValues();
    QVERIFY(restored.value(sublayers).toBool());
    QCOMPARE(restored.value("enable_prime_tower").toBool(), fromTarget);
    if (fromTarget) {
      QCOMPARE(fresh.config.filamentSlots().mixedSources, scene.config.filamentSlots().mixedSources);
      QCOMPARE(fresh.config.filamentColourForSlot(2), QString("#746BA8"));
    }
    auto &slice = fresh.slice;
    // Use the same dispatch as the prepare page. A synthetic slice config
    // here would bypass the restored process, filament slots and recipe.
    PreviewViewModel live(&fresh.project, &slice);
    live.setConfigViewModel(&fresh.config);
    QSignalSpy sliced(&slice, &SliceService::sliceFinished);
    QSignalSpy failed(&slice, &SliceService::sliceFailed);
    QVERIFY2(fresh.editor.requestPlateSlice(0, false), qPrintable(fresh.editor.sliceActionHint()));
    QTRY_VERIFY_WITH_TIMEOUT(!sliced.isEmpty() || !failed.isEmpty(), 180000);
    QVERIFY2(failed.isEmpty(), qPrintable(failed.value(0).value(0).toString()));
    const auto out = files.filePath("painted.gcode");
    QSignalSpy exported(&slice, &SliceService::exportFinished);
    QSignalSpy error(&slice, &SliceService::exportFailed);
    QVERIFY(slice.exportGCodeToPath(out));
    QTRY_VERIFY_WITH_TIMEOUT(!exported.isEmpty() || !error.isEmpty(), 30000);
    QVERIFY2(error.isEmpty(), qPrintable(error.value(0).value(0).toString()));
    const auto preview = OWzx::PreviewGeometryBuilder::buildFromGCodeFile(out);
    QVERIFY(preview && preview->toolChangeCount > 0);
    QVERIFY(preview->layerCount > 1);
    QCOMPARE(preview->layerZs.size(), preview->layerCount);
    QVERIFY(preview->extruderUsedLength.value(0) > 0.);
    QVERIFY(preview->extruderUsedLength.value(1) > 0.);
    for (const auto &segment : preview->segments)
      QVERIFY(segment.extruder_id < 2);
    QTRY_COMPARE(live.layerCount(), preview->layerCount);
    QVERIFY(live.extruderUsedLength(0) > 0. && live.extruderUsedLength(1) > 0.);
    QCOMPARE(live.extruderUsedLength(2), 0.);
    live.setSingleLayer(true);
    for (const int layer : {0, live.layerCount() / 2, live.layerCount() - 1}) {
      live.jumpToLayer(layer + 1);
      QCOMPARE(live.currentLayerMin(), layer);
      QCOMPARE(live.currentLayerMax(), layer);
      QCOMPARE(live.layerZAt(layer), preview->layerZs.at(layer));
    }
    QVERIFY(slice.plateSliceInfos().value(0).usedMixedFilaments.contains(2));
    const auto keep = qEnvironmentVariable("OWZX_MIX_OUTPUT_DIR");
    if (fromTarget && !keep.isEmpty()) {
      for (const auto &file : {path, files.filePath("paint palette.mtl"), archive, out})
        QVERIFY(QFile::copy(file, QDir(keep).filePath(QFileInfo(file).fileName())));
    }
    fresh.editor.selectObject(0);
    fresh.editor.setActivePaintKind(mmu);
    const auto box = fresh.project.selectionWorldBoundingBox({0});
    const QVector3D origin(box.value("minX").toFloat() + 4, box.value("maxY").toFloat() + 20,
                           box.value("minZ").toFloat() + 7);
    const QVector3D down(0, -1, 0);
    QVERIFY(fresh.editor.paintAtFacet(-1, -1, -1, 0, 0, 0, 1, 2., 1, 0, origin, down, origin, down));
    const auto stale = files.filePath("stale.gcode");
    QVERIFY(!slice.exportGCodeToPath(stale));
    QCOMPARE(live.layerCount(), 0);
    fresh.editor.undo();
    QVERIFY(!slice.exportGCodeToPath(stale));
    QCOMPARE(live.layerCount(), 0);
    QVERIFY(!QFile::exists(stale));
    sliced.clear();
    QVERIFY2(fresh.editor.requestPlateSlice(0, false), qPrintable(fresh.editor.sliceActionHint()));
    QTRY_VERIFY_WITH_TIMEOUT(!sliced.isEmpty() || !failed.isEmpty(), 180000);
    QVERIFY2(failed.isEmpty(), qPrintable(failed.value(0).value(0).toString()));
    QVERIFY(slice.plateSliceInfos().value(0).usedMixedFilaments.contains(2));
    QTRY_COMPARE(live.layerCount(), preview->layerCount);
  }

  void coloredObjWithPentagonNgonLoadsAndMapsColors()
  {
    QTemporaryDir files;
    QVERIFY(files.isValid());
    QVERIFY(!writeFile(files, QStringLiteral("paint palette.mtl"), library).isEmpty());
    const QByteArray prism =
        mtllib
        + QByteArrayLiteral(
            "o pentagon_prism\n"
            "v 20 10 0\n"
            "v 13.09 19.51 0\n"
            "v 1.91 15.88 0\n"
            "v 1.91 4.12 0\n"
            "v 13.09 0.49 0\n"
            "v 20 10 10\n"
            "v 13.09 19.51 10\n"
            "v 1.91 15.88 10\n"
            "v 1.91 4.12 10\n"
            "v 13.09 0.49 10\n"
            "usemtl red\n"
            "f 1 5 4 3 2\n"
            "f 6 7 8 9 10\n"
            "usemtl blue\n"
            "f 1 2 7 6\n"
            "f 2 3 8 7\n"
            "f 3 4 9 8\n"
            "f 4 5 10 9\n"
            "f 5 1 6 10\n");
    const QString path = writeFile(files, QStringLiteral("pentagon.obj"), prism);
    QVERIFY(!path.isEmpty());

    Scene scene;
    QVERIFY(scene.setup(2));
    QVERIFY(scene.load(path));
    QCOMPARE(scene.project.modelCount(), 1);
    QCOMPARE(scene.volume()->mesh().its.indices.size(), size_t(16));
    QVERIFY(scene.editor.pendingObjColors().contains(red));
    QVERIFY(scene.editor.pendingObjColors().contains(blue));
    QVERIFY(scene.apply());
  }
};

QTEST_MAIN(ObjColorMappingTests)
#include "ObjColorMappingTests.moc"
