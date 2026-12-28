#include <libslic3r/Model.hpp>

#include "IsolatedTestProfile.h"
#include "core/ai/AppToolRegistry.h"
#include "core/services/PresetService.h"
#include "core/services/ProjectService.h"
#include "core/services/SliceService.h"
#include "core/services/UndoRedoManager.h"
#include "core/viewmodels/ConfigViewModel.h"
#include "core/viewmodels/EditorViewModel.h"
#include "core/viewmodels/PreviewViewModel.h"
#include "core/viewmodels/ProjectViewModel.h"
#include "qml_gui/BackendContext.h"

#include <QtTest>

#ifdef Q_OS_WIN
#include <QScopeGuard>
#include <qt_windows.h>
#endif

namespace {

QByteArray bytes(const QString &path)
{
  QFile f(path);
  return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray{};
}

bool write(const QString &path, const QByteArray &data)
{
  QFile f(path);
  return f.open(QIODevice::WriteOnly | QIODevice::NewOnly) && f.write(data) == data.size() && f.flush();
}

bool finished(SliceService &slice)
{
  return QTest::qWaitFor([&] { return !slice.slicing(); }, 120000)
      && slice.sliceState() == SliceService::State::Completed && !slice.outputPath().isEmpty();
}

QList<int> extrusionZ(SliceService &slice)
{
  const auto pkg = slice.cachedPreviewPackage(slice.outputPath()).package;
  QList<int> layers;
  if (pkg)
    for (const auto &s : pkg->segments) {
      if (s.kind != OWzx::PreviewKindExtrude)
        continue;
      const int z = qRound(s.z2 * 1000);
      if (layers.isEmpty() || z != layers.back())
        layers.append(z);
    }
  return layers;
}

struct Scene {
  ProjectService project;
  SliceService slice{&project};
  UndoRedoManager history;
  EditorViewModel editor{&project, &slice};
  PreviewViewModel preview{&project, &slice};
  OWzx::AppToolRegistry tools{&project, &slice, nullptr, &editor, nullptr, nullptr, &preview};

  Scene()
  {
    editor.setUndoRedoManager(&history);
    preview.setUndoRedoManager(&history);
    slice.setBedShape({{0, 0}, {220, 0}, {220, 220}, {0, 220}});
  }

  bool cube()
  {
    return editor.addPrimitiveToPlate(0, {20., 20., 4.}) && project.sourceFilePath().isEmpty()
        && project.currentPlateCanSlice();
  }

  bool busy() { return tools.execute("get_slice_status", {}).data.value("busy").toBool(); }
};

} // namespace

class SliceFreshnessTests final : public QObject {
  Q_OBJECT
  QTemporaryDir settings;

private slots:
  void initTestCase()
  {
    QVERIFY(installIsolatedTestProfile(settings));
  }

  void toolUsesCurrentJobAcrossDocuments()
  {
    ScopedTestProfile profile;
    QVERIFY(profile.isValid());
    BackendContext backend;
    auto *project = backend.findChild<ProjectService *>();
    auto *slice = qobject_cast<SliceService *>(backend.sliceService());
    auto *editor = qobject_cast<EditorViewModel *>(backend.editorViewModel());
    auto *config = qobject_cast<ConfigViewModel *>(backend.configViewModel());
    QVERIFY(project && slice && editor && config);
    OWzx::AppToolRegistry tools(project, slice, config, editor, &backend);
    QVERIFY(!tools.execute("slice_all_plates", {}).ok);

    const QString machine = "Creality K1C 0.4 nozzle";
    config->setCurrentPrinterPreset(machine);
    config->setCurrentPrintPreset("0.20mm Standard @Creality K1C");
    config->setCurrentFilamentPreset("Generic PLA @K1C-all");
    QCOMPARE(config->currentPrinterPreset(), machine);
    QVERIFY(editor->addPrimitiveToPlate(0));
    QVERIFY(project->clonePlate(0));
    QVERIFY(editor->setCurrentPlateIndex(0));
    editor->requestSlice();
    QVERIFY2(finished(*slice), qPrintable(slice->statusLabel()));
    const auto original = extrusionZ(*slice);
    QVERIFY(original.size() > 10);

    QVERIFY(config->setValue("layer_height", 0.16));
    QVERIFY(config->setValue("nozzle_temperature", 213));
    QVERIFY(config->setValue("nozzle_temperature_initial_layer", 215));
    QVERIFY(!slice->hasPlateResult(0));
    QVERIFY(!tools.execute("slice_plate", {{"plateIndex", 0.5}}).ok);
    const auto single = tools.execute("slice_plate", {{"plateIndex", 1}});
    QVERIFY2(single.ok, qPrintable(single.error));
    QCOMPARE(project->currentPlateIndex(), 1);
    QVERIFY(!tools.execute("slice_plate", {{"plateIndex", 0}}).ok);
    QCOMPARE(project->currentPlateIndex(), 1);
    QVERIFY2(finished(*slice), qPrintable(slice->statusLabel()));
    const auto changed = extrusionZ(*slice);
    QVERIFY(changed.size() > original.size());
    QCOMPARE(changed[2] - changed[1], 160);
    const auto code = bytes(slice->outputPath());
    QVERIFY(code.contains("; printer_settings_id = " + machine.toUtf8()));
    QVERIFY(code.contains("; nozzle_temperature = 213"));
    QVERIFY(code.contains("M109 S215"));
    const auto id = slice->plateResultId(1);
    const auto all = tools.execute("slice_all_plates", {});
    QVERIFY(all.ok && all.data.value("started").toBool());
    QVERIFY2(finished(*slice), qPrintable(slice->statusLabel()));
    QCOMPARE(slice->plateResultId(1), id);
    QVERIFY(editor->setCurrentPlateIndex(0));
    QCOMPARE(extrusionZ(*slice), changed);
    QVERIFY(bytes(slice->outputPath()).contains("M109 S215"));
    const auto reused = tools.execute("slice_all_plates", {});
    QVERIFY(reused.ok && !reused.data.value("started").toBool() && reused.data.value("reused").toBool());

    QVERIFY(backend.topbarNewProject());
    const QString second = "Creality CR-10 0.4 nozzle";
    config->setCurrentPrinterPreset(second);
    QCOMPARE(config->currentPrinterPreset(), second);
    QVERIFY(config->setValue("layer_height", 0.24));
    QVERIFY(config->setValue("nozzle_temperature", 224));
    QVERIFY(editor->addPrimitiveToPlate(0));
    QVERIFY(tools.execute("slice_plate", {}).ok);
    QVERIFY2(finished(*slice), qPrintable(slice->statusLabel()));
    const auto next = bytes(slice->outputPath());
    QVERIFY(next.contains("; printer_settings_id = " + second.toUtf8()));
    QVERIFY(next.contains("; nozzle_temperature = 224"));
    const auto heights = extrusionZ(*slice);
    QVERIFY(heights.size() > 10);
    QCOMPARE(heights[2] - heights[1], 240);
    QVERIFY(!slice->hasPlateResult(1));
  }

  void editedRecipeChangesPhysicalTools()
  {
    ScopedTestProfile profile;
    QVERIFY(profile.isValid());
    PresetService presets;
    ProjectService project;
    SliceService slice(&project);
    ConfigViewModel config(&presets, &project);
    EditorViewModel editor(&project, &slice);
    editor.setConfigViewModel(&config);
    config.setEditorViewModel(&editor);
    OWzx::AppToolRegistry tools(&project, &slice, &config, &editor);
    const auto baseMachine = config.currentPrinterPreset();
    const auto baseProcess = config.currentPrintPreset();
    QVERIFY(presets.savePresetBatch({
        {PresetService::PrinterCat, "Test mixer", {{"single_extruder_multi_material", true}}, baseMachine},
        {PresetService::PrintCat, "Test mix", {{"enable_mixed_color_sublayer", true},
          {"enable_prime_tower", false}, {"layer_height", 0.20}}, baseProcess}}));
    config.setCurrentPrinterPreset("Test mixer");
    config.setCurrentPrintPreset("Test mix");
    QCOMPARE(config.currentPrinterPreset(), "Test mixer");
    QCOMPARE(config.currentPrintPreset(), "Test mix");
    config.setExtruderCount(3);
    QCOMPARE(config.physicalFilamentSlotCount(), 3);
    QVERIFY(editor.addPrimitiveToPlate(0, {20., 20., 2.}));
    const auto recipe = [&](int slot, int last) {
      return editor.commitMixedFilamentSlot(slot, {{"components", QVariantList{1, last}},
          {"ratiosPercent", QVariantList{60, 40}}}).value("ok").toBool();
    };
    QVERIFY(recipe(-1, 2));
    QVERIFY(project.setVolumeExtruderId(0, 0, 4));
    editor.requestSlice();
    QVERIFY2(finished(slice), qPrintable(slice.statusLabel()));
    const auto first = slice.cachedPreviewPackage(slice.outputPath()).package;
    QVERIFY(first && first->extruderUsedLength.value(1) > 0.);
    QVERIFY(recipe(3, 3));
    QVERIFY(tools.execute("slice_plate", {}).ok);
    QVERIFY2(finished(slice), qPrintable(slice.statusLabel()));
    const auto second = slice.cachedPreviewPackage(slice.outputPath()).package;
    QVERIFY(second && second->extruderUsedLength.value(2) > 0.);
    QCOMPARE(second->extruderUsedLength.value(1), 0.);
  }

  void primitiveInstructionsInvalidateOnlyTheirPlate()
  {
    Scene s;
    QVERIFY(s.cube());
    QVERIFY(s.project.clonePlate(0));
    s.slice.setMergedPresetConfig({{"machine_pause_gcode", "M400 U1 ;FRESH_PAUSE"}});
    s.slice.startSlicePlate(1);
    QVERIFY2(finished(s.slice), qPrintable(s.slice.statusLabel()));
    const auto other = s.slice.plateResultId(1);
    s.slice.startSlicePlate(0);
    QVERIFY2(finished(s.slice), qPrintable(s.slice.statusLabel()));
    const auto old = s.slice.outputPath();
    QVERIFY(s.preview.layerCount() > 4);
    QVERIFY(!bytes(old).contains("\nM400 U1 ;FRESH_PAUSE"));
    QVERIFY(s.tools.execute("add_pause_tick", {{"layer", 3}}).ok);
    QVERIFY(!s.slice.hasPlateResult(0));
    QVERIFY(!s.slice.hasCachedPreviewPackage(old));
    QVERIFY(!s.editor.canExportGCode());
    QVERIFY2(finished(s.slice), qPrintable(s.slice.statusLabel()));
    QVERIFY(s.preview.tickAtLayer(2).contains("type"));
    QCOMPARE(s.slice.plateResultId(1), other);
    const auto updated = bytes(s.slice.outputPath());
    QVERIFY(updated.contains("\nM400 U1 ;FRESH_PAUSE"));
    QTemporaryDir dir;
    const QString path = dir.filePath("out.gcode");
    QSignalSpy exported(&s.slice, &SliceService::exportFinished);
    QVERIFY(s.slice.exportNewGCodeToPath(path));
    QTRY_COMPARE_WITH_TIMEOUT(exported.size(), 1, 30000);
    QCOMPARE(bytes(path), updated);
    QVERIFY(s.editor.setCurrentPlateIndex(1));
    QCOMPARE(s.preview.tickMarkCount(), 0);
    s.history.undo();
    QVERIFY(!s.slice.hasPlateResult(0));
    QCOMPARE(s.slice.plateResultId(1), other);
    QVERIFY(s.editor.canExportGCode());
    QCOMPARE(s.preview.tickMarkCount(), 0);
    s.history.redo();
    QVERIFY(s.project.rawModel()->plates_custom_gcodes.count(0));
    QCOMPARE(s.project.rawModel()->plates_custom_gcodes.at(0).gcodes.size(), size_t(1));
    QCOMPARE(s.slice.plateResultId(1), other);
  }

  void unreadyPlateCannotExportEditedInstructions()
  {
    Scene s;
    QVERIFY(s.cube());
    s.slice.startSlice("primitive");
    QVERIFY2(finished(s.slice), qPrintable(s.slice.statusLabel()));
    s.project.plateListMut()->plate(0)->setApplyInvalid(true);
    QVERIFY(!s.project.currentPlateCanSlice());
    s.preview.addPauseAtLayer(1);
    QVERIFY(s.project.rawModel()->plates_custom_gcodes.count(0));
    QVERIFY(!s.slice.hasPlateResult(0));
    QVERIFY(!s.editor.canExportGCode());
    QVERIFY(!s.slice.slicing());
  }

  void badCacheRestoresInheritedHeightForEveryApply()
  {
    Scene s;
    QVERIFY(s.cube());
    QVERIFY(s.project.addObjectLayerRange(0, 0., 2.));
    auto &ranges = s.project.rawModel()->objects.front()->layer_config_ranges;
    QCOMPARE(ranges.size(), size_t(1));
    auto &range = ranges.begin()->second;
    range.set_key_value("wall_loops", new Slic3r::ConfigOptionInt(3));
    range.erase("layer_height"); // Old imported range only overrides walls.
    QTemporaryDir root;
    QVERIFY(root.isValid());
    s.slice.setMergedPresetConfig({{"layer_height", .2}});
    s.slice.startSlice("initial");
    QVERIFY2(finished(s.slice), qPrintable(s.slice.statusLabel()));
    QString error;
    QVERIFY2(s.slice.exportPlateCachedData(0, root.filePath("1"), error), qPrintable(error));
    // Replacing a previously verified cache for this plate remains valid.
    QVERIFY2(s.slice.exportPlateCachedData(0, root.filePath("1"), error), qPrintable(error));
    const auto entries = QDir(root.filePath("1")).entryList({"obj_*.json"}, QDir::Files);
    QCOMPARE(entries.size(), 1);
    QFile corrupt(root.filePath("1/" + entries.first()));
    QVERIFY(corrupt.open(QIODevice::WriteOnly));
    QCOMPARE(corrupt.write("invalid JSON"), qint64(12));
    corrupt.close();
    s.slice.setLoadCachedDataDir(root.path());
    for (const int microns : {200, 160}) {
      s.slice.setMergedPresetConfig({{"layer_height", microns / 1000.}});
      s.slice.startSlice("fallback");
      QVERIFY2(finished(s.slice), qPrintable(s.slice.statusLabel()));
      QVERIFY(!range.has("layer_height"));
      const auto z = extrusionZ(s.slice);
      QVERIFY(z.size() > 6);
      for (int i = 2; i <= 6; ++i)
        QCOMPARE(z[i] - z[i - 1], microns);
      bool sliced = false;
      for (const auto &step : s.slice.sliceStepTimeline())
        sliced |= step.key == "mesh_slicing";
      QVERIFY(sliced);
    }
  }

#ifdef Q_OS_UNIX
  void cancelDuringPostProcessing()
  {
    Scene s;
    QVERIFY(s.cube());
    QVERIFY(s.project.clonePlate(0));
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString script = dir.filePath("pause.sh");
    QVERIFY(write(script, "echo started > \"${0%/*}/ready\"\nsleep 20\necho late > \"${0%/*}/late\"\n"));
    const auto command = QStringLiteral("/bin/sh '%1'").arg(QString(script).replace("'", "'\\''"));
    s.slice.setMergedPresetConfig({{"post_process", QStringList{command}}});
    s.slice.startSlicePlate(0);
    QVERIFY2(finished(s.slice), qPrintable(s.slice.statusLabel()));
    const auto id = s.slice.plateResultId(0);
    const auto target = dir.filePath("output.gcode");
    QList<OWzx::AppToolResult> replies;
    s.tools.executeAsync("export_gcode", {{"path", target}}, [&](auto reply) { replies.append(reply); });
    QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(dir.filePath("ready")), 10000);
    QVERIFY(s.busy());
    QCOMPARE(s.tools.execute("get_slice_status", {}).data.value("state").toString(), "exporting");
    QVERIFY(!s.tools.execute("slice_plate", {{"plateIndex", 1}}).ok);
    QVERIFY(!s.tools.execute("slice_all_plates", {}).ok);
    QCOMPARE(s.project.currentPlateIndex(), 0);
    QVERIFY(s.tools.execute("cancel_slice", {}).ok);
    QTRY_COMPARE_WITH_TIMEOUT(replies.size(), 1, 5000);
    QVERIFY(!replies.first().ok);
    QVERIFY(!s.busy());
    QCOMPARE(s.slice.sliceState(), SliceService::State::Cancelled);
    QCOMPARE(s.slice.plateResultId(0), id);
    QVERIFY(!QFileInfo::exists(target));
    QVERIFY(!QFileInfo::exists(dir.filePath("late")));
  }
#endif

  void externalToolReplacesOnlyAfterSuccessfulGuardedParse()
  {
    ScopedTestProfile profile;
    QTemporaryDir dir;
    QVERIFY(profile.isValid() && dir.isValid());
    BackendContext backend;
    auto *project = backend.findChild<ProjectService *>();
    auto *slice = qobject_cast<SliceService *>(backend.sliceService());
    auto *preview = qobject_cast<PreviewViewModel *>(backend.previewViewModel());
    auto *editor = qobject_cast<EditorViewModel *>(backend.editorViewModel());
    auto *vm = qobject_cast<ProjectViewModel *>(backend.projectViewModel());
    QVERIFY(project && slice && preview && editor && vm);
    OWzx::AppToolRegistry tools(project, slice, nullptr, editor, &backend, nullptr, preview, nullptr, vm);
    const QString open = "open_gcode_preview";
    QVERIFY(tools.requiresConfirmation(open, {}));
    QVERIFY(editor->addPrimitiveToPlate(0));
    slice->startSlice("A");
    QVERIFY2(finished(*slice), qPrintable(slice->statusLabel()));
    preview->addPauseAtLayer(1);
    QVERIFY2(finished(*slice), qPrintable(slice->statusLabel()));
    QCOMPARE(preview->tickMarkCount(), 1);
    const auto a = slice->plateResultId(0);
    const auto original = bytes(slice->outputPath());
    QVERIFY(!original.isEmpty());
    const auto b = dir.filePath("B.gcode");
    const auto bad = dir.filePath("bad.gcode");
    QVERIFY(write(b, "G90\nM82\nT0\nG1 X2 Y2 Z0.2 F1200\nG1 X20 E1 F600\n"
                     "G1 Z0.4\nG1 X2 E2\nG1 Z0.6\nG1 X20 E3\nG1 Z0.8\nG1 X2 E4\n"));
    QVERIFY(write(bad, "; no moves\n"));
    QString pending;
    connect(&backend, &BackendContext::projectToolRequested, this,
            [&](const QString &id, const QString &kind, const QString &, bool) {
      QCOMPARE(kind, "gcode");
      QVERIFY(backend.claimProjectTool(id, this));
      pending = id;
    });
    QList<OWzx::AppToolResult> replies;
    const auto request = [&](const QString &path, bool approve, bool success) {
      pending.clear();
      replies.clear();
      tools.executeAsync(open, {{"path", path}}, [&](auto result) { replies.append(result); });
      QVERIFY(!pending.isEmpty());
      QVERIFY(replies.isEmpty());
      backend.resolveProjectTool(pending, approve);
      QTRY_COMPARE_WITH_TIMEOUT(replies.size(), 1, 30000);
      QCOMPARE(replies.first().ok, success);
      if (!success) {
        QCOMPARE(slice->plateResultId(0), a);
        QCOMPARE(bytes(slice->outputPath()), original);
        QVERIFY(editor->canExportGCode());
        QVERIFY(!preview->externalGcodeReadOnly());
        QCOMPARE(preview->tickMarkCount(), 1);
      }
    };
    request(b, false, false);
    request(bad, true, false);

    // Approve the real tool, then replace its input inside the completion
    // notification, after the reader has closed and before commit checks.
    const auto content = bytes(b);
    QVERIFY(!content.isEmpty());
    replies.clear();
    pending.clear();
    tools.executeAsync(open, {{"path", b}}, [&](auto result) { replies.append(result); });
    QVERIFY(!pending.isEmpty());
    backend.resolveProjectTool(pending, true);
    QVERIFY(replies.isEmpty());
    QVERIFY(backend.guiBusy());
    QCOMPARE(slice->plateResultId(0), a);
    bool enteredCompletion = false;
    bool acceptedReentry = false;
    bool removed = false;
    bool rewritten = false;
    QString removeError;
    QObject completionObserver;
    connect(&backend, &BackendContext::stateChanged, &completionObserver, [&] {
      if (backend.guiBusy() || enteredCompletion)
        return;
      enteredCompletion = true;
      acceptedReentry = backend.openExternalGcode(bad);
      QFile input(b);
      removed = input.remove();
      if (!removed)
        removeError = input.errorString();
      rewritten = removed && write(b, content + "; replaced\n");
    });
    QTRY_COMPARE_WITH_TIMEOUT(replies.size(), 1, 30000);
    QVERIFY(enteredCompletion);
    QVERIFY(!acceptedReentry);
    QVERIFY2(removed, qPrintable(removeError));
    QVERIFY(rewritten);
    QVERIFY(!replies.first().ok);
    QVERIFY(!backend.guiBusy());
    QCOMPARE(slice->plateResultId(0), a);
    QCOMPARE(bytes(slice->outputPath()), original);
    QCOMPARE(preview->tickMarkCount(), 1);

    // Exercise the GUI entry independently. A document edit made after
    // dispatch vetoes the pending replacement without clearing that edit.
    QVERIFY(backend.openExternalGcode(b));
    QVERIFY(backend.guiBusy());
    QVERIFY(!backend.openExternalGcode(bad));
    QVERIFY(project->renamePlate(0, QStringLiteral("during-preview")));
    QTRY_VERIFY_WITH_TIMEOUT(!backend.guiBusy(), 30000);
    QCOMPARE(project->plateNames().at(0), QStringLiteral("during-preview"));
    QVERIFY(!preview->externalGcodeReadOnly());
    QVERIFY(project->modelCount() > 0);

#ifdef Q_OS_WIN
    // Holding delete access makes a reader that omits FILE_SHARE_DELETE
    // fail deterministically, even for a file too small to race the read.
    const QString native = QDir::toNativeSeparators(b);
    const HANDLE replaceHandle = CreateFileW(
        reinterpret_cast<LPCWSTR>(native.utf16()), DELETE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    QVERIFY(replaceHandle != INVALID_HANDLE_VALUE);
    const auto closeReplaceHandle = qScopeGuard([replaceHandle] { CloseHandle(replaceHandle); });
#endif
    request(b, true, true);
    QVERIFY(preview->externalGcodeReadOnly());
    QCOMPARE(preview->layerCount(), 4);
    QCOMPARE(preview->tickMarkCount(), 0);
    QCOMPARE(project->modelCount(), 0);
    QVERIFY(!slice->hasPlateResult(0));
    QVERIFY(!editor->canExportGCode());
    QVERIFY(!tools.execute("add_pause_tick", {{"layer", 2}}).ok);
    QVERIFY(!tools.execute("remove_tick", {{"layer", 2}}).ok);
    QVERIFY(!tools.execute("export_gcode", {{"path", dir.filePath("stale.gcode")}}).ok);
    const auto *model = project->rawModel();
    QVERIFY(!model || !model->plates_custom_gcodes.count(0) || model->plates_custom_gcodes.at(0).gcodes.empty());
  }
};

QTEST_MAIN(SliceFreshnessTests)
#include "SliceFreshnessTests.moc"
