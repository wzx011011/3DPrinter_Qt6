// QmlInteractiveUiTests — cross-platform offscreen interactive UI & geometry
// contract suite.
//
// Complements QmlSmokeTests (minimal QPA, no render) and VisualRegressionTests
// (Windows pixel-baseline diff over 8 static pages) by rendering real
// interactive UI surfaces — BBLTopbar, opened CxComboBox popups, opened modal
// CxDialogs, and SettingsDialog — under offscreen QPA + Qt Quick software
// backend on BOTH macOS and Windows.
//
// Instead of comparing against OS-dependent font-rasterized PNG baselines, each
// test asserts real scene-graph geometry, control styles, and interactive state
// transitions (plus non-blank / changed grabWindow() frames):
//   - Topbar Row 1 children never overflow below workflowBar.y (32px), project
//     title stays centered, and windowVisibility toggles restore/maximize icons.
//   - Narrow frameless CxComboBox bound to C++ QStringList (bedTypeCombo)
//     auto-expands its popup to fit its entries and stays within window bounds.
//   - Opened CxDialogs never let the 44px header overlap contentItem, and
//     Cancel/Close buttons use Secondary style to the left of Primary confirm.
//   - CreatePresetsDialog aligns its form labels/inputs and stretches inputs
//     cleanly across the dialog width.
//   - SettingsDialog uses a theme-consistent light topbar, suppresses the
//     horizontal scrollbar, and reveals hidden Advanced options via its
//     one-click mode-switch CTA in Simple mode.
//
// Optional screenshot export: set OWZX_UI_SHOTS_DIR=<dir> to dump all real
// rendered grabWindow() PNGs for human visual inspection without touching any
// committed baseline files.

#include "GenericKlipperStub.h"
#include "core/viewmodels/MonitorViewModel.h"
#include <QtTest>
#include <QtTest/qtestwheel.h>
#include <QAccessible>
#include <QBuffer>
#include <QColor>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QInputMethodEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QDir>
#include <QFontDatabase>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QGuiApplication>
#include <QImage>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <rhi/qshader.h>
#include "IsolatedTestProfile.h"
#include <QSettings>
#include <QSemaphore>
#include <QThreadPool>
#include <QtConcurrent/QtConcurrentRun>
#include <QStyleHints>
#include <QTemporaryDir>
#include <QTemporaryFile>
// 5.2 Print Host batch B: the shared loopback stub for the real-client
// window tests.
#include "PrintHostStubServer.h"
#include <QWindow>
#include <QShortcut>
#include <QElapsedTimer>
#include <QTimer>
#include <QMutex>
#include <QMutexLocker>
#include <QStandardPaths>
#include <atomic>
#include <cmath>
#include <cstring>
#include <functional>
#include <memory>

#include "core/debug/CrashHandlerWin.h"
#include "core/rendering/SceneRenderStore.h"
#include "core/services/PreviewRenderPackage.h"
#include "core/model/ConfigOptionFilterProxy.h"
#include "qml_gui/BackendContext.h"
#include "core/viewmodels/ConfigViewModel.h"
#include "core/services/CalibrationService.h"
#include "core/viewmodels/CalibrationViewModel.h"
#include "core/viewmodels/PreviewViewModel.h"
#include "core/viewmodels/EditorViewModel.h"
#include "core/services/TextureDisplacementService.h"  // B5-B texture workspace flow
#include "core/rendering/TexturePreviewRenderData.h" // B5-B preview bus
#include "qml_gui/TextureThumbnailProvider.h"        // B5-B thumbnail provider
#include "core/viewmodels/editor/EditorViewModelInternal.h"
#include "core/viewmodels/ProjectViewModel.h"
#include "core/viewmodels/SettingsViewModel.h"
#include "core/viewmodels/LocalAiViewModel.h"
#include "core/services/PresetService.h"
#include "core/model/ConfigOptionModel.h"
#include "core/services/ProjectService.h"
#include "core/services/AutoSaveService.h"
#include <QJsonDocument>
#include <QJsonObject>
#include "core/ai/NativeAiAgentRuntime.h"
#include "core/viewmodels/Vibe3DViewModel.h"
#include "core/services/CadParametricService.h"
#include "core/services/CadQuadViewRenderer.h"
#include "core/services/SliceService.h"
#include "core/services/UndoRedoManager.h"
#include "qml_gui/CameraImageProvider.h"
#include "qml_gui/Renderer/RhiViewport.h"
#include "core/services/project/PrimitiveGeometry.h"
#ifdef HAS_LIBSLIC3R
#include <libslic3r/Model.hpp>
#include "core/viewmodels/MixedFilamentEditor.h"
#include <libslic3r/TriangleMesh.hpp>  // 5.2 B5: open-shell injection + its_num_open_edges
#include <libslic3r/MeshBoolean.hpp>   // 5.2 B6: arch fixture CSG union
#endif

namespace {
QQuickItem *namedVisualChild(QQuickItem *item, const QString &name);
bool clickItemCenter(QQuickWindow *win, QQuickItem *item);

#ifdef Q_OS_MACOS
constexpr auto kPreferencesKey = Qt::Key_Comma;
#else
constexpr auto kPreferencesKey = Qt::Key_P;
#endif

constexpr int kViewportWidth = 1440;
constexpr int kViewportHeight = 900;

int freezeTimersAndAnimations(QObject *root)
{
  int frozen = 0;
  const QList<QObject *> children =
      root->findChildren<QObject *>(QString(), Qt::FindChildrenRecursively);
  for (QObject *object : children) {
    const char *className = object->metaObject()->className();
    if (std::strstr(className, "Timer") != nullptr
        || std::strstr(className, "Animation") != nullptr) {
      if (QMetaObject::invokeMethod(object, "stop"))
        ++frozen;
    } else if (std::strstr(className, "AnimatedImage") != nullptr) {
      if (object->setProperty("running", false))
        ++frozen;
    }
  }
  return frozen;
}

bool imageHasMultipleColors(const QImage &img)
{
  if (img.isNull() || img.width() <= 0 || img.height() <= 0)
    return false;
  const QImage rgb = img.convertToFormat(QImage::Format_RGB32);
  const QRgb first = reinterpret_cast<const QRgb *>(rgb.constScanLine(0))[0];
  for (int y = 0; y < rgb.height(); y += 4) {
    const QRgb *row = reinterpret_cast<const QRgb *>(rgb.constScanLine(y));
    for (int x = 0; x < rgb.width(); x += 4) {
      if (row[x] != first)
        return true;
    }
  }
  return false;
}

// QML script errors raised while an instance lives. QML `url` values expose
// no toLocalFile() (Qt 6): a dialog handler that calls it throws a TypeError
// and silently aborts, leaving the user's action without effect. The QtTest
// handler still receives every message, so the log stays as before.
class QmlScriptErrorCapture
{
public:
  QmlScriptErrorCapture()
      : previous_(qInstallMessageHandler(&QmlScriptErrorCapture::handle))
  {
    capturing().store(this, std::memory_order_release);
  }
  ~QmlScriptErrorCapture()
  {
    capturing().store(nullptr, std::memory_order_release);
    qInstallMessageHandler(previous_);
  }
  QStringList messages() const
  {
    QMutexLocker locker(&mutex_);
    return messages_;
  }

private:
  // Engine threads log through the same handler.
  static std::atomic<QmlScriptErrorCapture *> &capturing()
  {
    static std::atomic<QmlScriptErrorCapture *> instance;
    return instance;
  }
  static void handle(QtMsgType type, const QMessageLogContext &context, const QString &message)
  {
    QmlScriptErrorCapture *self = capturing().load(std::memory_order_acquire);
    if (self
        && (message.contains(QStringLiteral("TypeError:"))
            || message.contains(QStringLiteral("ReferenceError:"))))
    {
      QMutexLocker locker(&self->mutex_);
      self->messages_.append(message);
    }
    if (self && self->previous_)
      self->previous_(type, context, message);
  }
  QtMessageHandler previous_ = nullptr;
  mutable QMutex mutex_;
  QStringList messages_;
};

// Polls `ready` on the event loop until it holds or the timeout passes.
bool waitUntil(const std::function<bool()> &ready, int timeoutMs)
{
  QElapsedTimer timer;
  timer.start();
  while (!ready()) {
    if (timer.elapsed() > timeoutMs)
      return false;
    QTest::qWait(10);
  }
  return true;
}

bool writeTextFile(const QString &path, const QString &text)
{
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly))
    return false;
  file.write(text.toUtf8());
  return true;
}

QString readTextFile(const QString &path)
{
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
}

// Source-tree fixture (absolute), e.g. the Prusa.stl model or the
// two-entry archive_chinese_names.zip.
QString fixturePath(const QString &relativePath)
{
  return QDir(QString::fromUtf8(QT_TESTCASE_SOURCEDIR)).filePath(relativePath);
}

bool isNonEmptyFile(const QString &path)
{
  return QFileInfo::exists(path) && QFileInfo(path).size() > 0;
}

QString reservedCharacterStl(const QString &dir)
{
  // Windows forbids '?' on disk. A literal %3F catches double decoding.
#ifdef Q_OS_WIN
  const auto name = QStringLiteral("文件 #1 %3F100%.stl");
#else
  const auto name = QStringLiteral("文件 #1 ?100%.stl");
#endif
  return QDir(dir).filePath(name);
}

bool isFolderDialog(QObject *dialog)
{
  return dialog->metaObject()->indexOfProperty("selectedFolder") >= 0;
}

// What a dialog hands back on accept: FileDialog.selectedFile or
// FolderDialog.selectedFolder, preset before the dialog opens. The QtQuick
// implementations rebuild the pick from their own state: a value set while
// they are open is ignored, the preset is what they keep.
bool presetPick(QObject *dialog, const QUrl &pick)
{
  return dialog->setProperty(isFolderDialog(dialog) ? "selectedFolder" : "selectedFile",
                             QVariant::fromValue(pick));
}

} // namespace

class QmlInteractiveUiTests : public QObject
{
  Q_OBJECT

private slots:
  void initTestCase();
  void topbarLayoutAndWindowControls();
  void narrowComboBoxAutoWidthPopup();
  void dialogHeaderNoOverlapAndButtonStyle();
  void createPresetsFormAlignmentAndButtons();
  void printerWizardSavesOffsetGeometry();
  void presetDialogsStayWithTheirOrigin();
  void filamentCreationUsesEachPrinterChoice();
  void wizardVendorSelectionCanBeCancelledAndReopened();
  void transferPresetAndSaveInsideProjectFromDialogs();
  void projectExportUsesLivePresetsAndWaitsForCompletion();
  void settingsDialogThemeEmptyStateAndModeSwitch();
  void layerHeightWarningAdjustsOrKeepsInput();
  void prepareKeyboardRouting();
  void previewVisibilityFilterLateBinding();
  void previewKeyboardRouting();
  void previewSparseToolsFollowPlateAndPalette();
  void speedDialSpaceRouting();
  void objectLayerRangeEditing();
  void assemblyViewDragBehavior();
  // Unified cut panel (upstream GLGizmoCut3D): groove mode shows the groove
  // rows and hides the connector rows, the execute button rides the single
  // performCut entry gated by canPerformCut, and placed connector pins lock
  // the mode selector until cleared.
  void cutPanelUnifiedExecuteAndGating();
  // 5.2 batches B2/B3: the After-cut two-row group (upstream defaults,
  // real-click Flip/Place exclusivity, keep/parts gates) and the groove
  // multi-slot rows (flap 30..120, groove angle 0..15, count 1..100, gap
  // gated at count == 1, live C++ spacing readout). Zero QML script errors.
  void cutPanelAfterCutAndGrooveControls();
  // Unified filament slot row menu (upstream filament action menu, batch 2):
  // SEMM gate opens Edit / Merge with / Delete, non-SEMM goes straight to
  // settings, merges remap slot data through the undoable path.
  void filamentSlotRowMenuGateAndUnifiedDelete();
  void sidebarPrinterSwitchGuardsDependentEdits();
  // v2.5.3 B4 (混色): MixedFilamentDialog interactive flow -- opens from the
  // sidebar entry point, component selection + ratio edit + gradient toggle
  // drive the engine-backed preview, and OK commits a real mixed slot
  // (commitMixedFilamentSlot) whose metadata lands on the ConfigViewModel.
  void mixedFilamentDialogInteractiveFlow();
  void mixedPointersGradientAndPaint();
  void mixedStudyFlow();
  void mixedPaletteIdentityAndArchive();
  void mixedSearchRollsAndInvalidation();
  void mixedRollBatchAndMaterialIdentity();
  void mixedLegacyAndLimits();
  void mixedObjDialogRoundTrip();
  void mixedGermanDarkWindow();
  // Multi-nozzle batch B: the Plate Settings dialog exposes the multi-nozzle
  // mapping section on a 0.4+0.6mm printer, Auto Assign fills the plate maps,
  // a Manual-mode slot edit persists to PartPlate and is undoable, the
  // LeftSidebar slot badge mirrors the resolved extruder, and an IDEX preset
  // reveals the parallel-mode selector whose pick writes the plate mode.
  void multiNozzlePlateMappingDialogFlow();
  // W3/W4 (5.2 WP7/WP8): the 9 filament slot keys render as swatch
  // CxComboBox (not spin editors) and a real click lands the dirty edit;
  // the rename dialog chain leaves the candidates consistent.
  void supportFilamentRowIsAComboBoxWithColorChips();
  void filamentComboUpdatesAfterRenameThroughSettingsUi();
  // W1/W2 (5.2 WP1-WP3): the calibration save step opens the printer-tier
  // SavePresetDialog for a read-only target, and the topbar menu reaches
  // the cornering / input-shaping modes.
  void flowRateResultControlsDriveFinePassAndSave();
  void toleranceShortcutImportsSliceableModel();
  void vfaTowerRequiresFlowConfirmation();
  void towerDialogValidatesAndStarts_data();
  void towerDialogValidatesAndStarts();
  void calibrationPrinterWriteBackOpensSaveAsDialog();
  void topbarCalibrationMenuReachesCorneringAndInputShaping();
  // WP10: the printhost_port Refresh button drives the core provider and
  // renders the normalized roster (error keeps existing candidates).
  void printHostRefreshUsesCoreProvider();
  // 5.2 Print Host batch A: the dialog hydrates the nine print-host keys
  // from the current printer preset on open, the core capability table
  // drives the row visibility, and OK persists the edits so a reopen
  // hydrates them back identically.
  void printHostDialogHydratesAndPersistsPresetConfig();
  // 5.2 Print Host batch B: real BackendContext routing + the REAL roster
  // provider against a loopback stub + the queue dialog states.
  void testPrintHostRoutesByHostType();
  void refreshProviderRealClientIntegration();
  void printhostPortPersistedFromRoster();
  void queueDialogJobStates();
  // 5.2 batch B review fix: the full D2 user flow in the real window --
  // sliced plate -> SendToHostDialog -> temp G-code export -> multipart
  // upload against the stub; the unsliced refusal keeps the dialog open;
  // a host-less preset routes openPrintDialog back to the device channel.
  void sendToHostDialogDispatchesAndUploadsSlicedPlate();
  void desktopDocumentsRespectUnsavedChanges();
  void topbar3mfSeparatesOpenFromGeometry();
  void projectToolUsesShellGuards();
  void metadataProjectGuardOffersSaveAs();
  void newProjectPresetGuardFlow();
  void saveAsBatchRollbackOnSecondTierFailure();
  void newProjectPresetRememberReplay();
  void previewToolpathsObjFileDialogChain();
  void recoveryPromptsForEachDiscardedDraft();
  void exportGCodeDialogsReopenInModelDirectory();
  void fileMenuExportsToolpathsObj();
  void topbarImportDialogChainDecodesUrls();
  void prepareWindowFileDrops();
  void topbarPresetImportConflicts();
  void workflowAndTreeKeyboardAccess();
  void navigationPreferencesDriveSharedViewport();
  void moveGizmoShiftDragSnapsTo1mmWithoutDrift();
  void moveGizmoMultiSelectTranslatesAllAndUndoesAsOne();
  void assemblyUsesDisplayedParts();
  void persistentPaintTracksCopies();
  void previewShellsToggleSharedViewport();
  void homeQuickActionsRouteToShell();
  void homeRecentCardGuardsAndReopensProject();
  void translatedWorkflowAndAiGuide();
  void translatedHintKeepsNotificationIdentity();
  void vibePoseDepth_data();
  void vibePoseDepth();
  void vibePlacement_data();
  void vibePlacement();
  void vibePartReplacement();
  void aiEntrySettingsAndKeyboardReturn();
  void optionalLocalAiAndCloud();
  // 对话生命周期契约（docs/ai-control.md）：关闭 AI 即关闭并清除对话、
  // 迟到回调不得污染、离线切片医生报告独立可读（职责拆分到
  // SliceDoctorViewModel，不是对话行）。
  void sliceDoctorReportsIndependentOfAiLifecycle();
  void previewPlateSwitchRendersActiveResult();
  void previewDensePathsAcrossScales();
  void previewNinePlatePressure();
  // Launch Wave 2: the first-run ConfigWizard is a real modal in the shell;
  // selecting vendor/printer/filament and finishing it must apply presets,
  // then a primitive import and a real slice run with zero QML errors.
  void firstRunOnboardingConfigWizardToSliceFlow_data();
  void firstRunOnboardingConfigWizardToSliceFlow();
  // Launch Wave 2: FileDialog.OpenFiles multi-selection decodes every picked
  // url through Backend.urlToLocalPath and routes >=2 model files into the
  // grouped import path.
  void importModelDialogMultiFileSelectionRoutesThroughUrlDecoder();
  void batchExportDialogsDecodeUrls();
  void dialogPickDecodesThroughBackend();
  // AD-1 sweep (5.2 batch 1): the last three hand-written file:// decoders
  // (PrepareContextMenus add-part, ExportPresetBundleDialog folder pick,
  // ProjectPage local urlToLocalPath duplicate) route through
  // Backend.urlToLocalPath; real accept chains under CJK + space paths.
  void ad1ConvertedDialogsDecodeThroughBackend();
  // 5.2 batch 2: the real CloneDialog flow (Ctrl+K / requestCloneDialog
  // opens it, OK clones N, Fill runs the instances fill, Cancel is a no-op)
  // and the real PrimitiveSizeDialog flow (cancel creates nothing and no
  // undo entry, custom size + save-as-default lands a sized mesh with
  // working undo/redo, don't-show-again makes the next add immediate, the
  // Preferences toggle re-enables). Zero QML script errors throughout.
  void cloneDialogRealFlow();
  void primitiveSizeDialogRealFlow();
  // 5.2 batch 3: the assemble canvas menus (Hide/Show + Delete + Change
  // Filament) with pure-render hide/show (D2); uniform-scale fix leg lives
  // in primitiveSizeDialogRealFlow.
  void assembleContextMenusAndPureRenderHideShow();
  // 5.2 batch A1: the real-window conflict chain -- a real slice of two
  // overlapping objects shows the inline banner, 定位冲突层 jumps the layer,
  // and 定位对象 selects both conflicted objects and switches to Prepare
  // (upstream NotificationManager Jump-to), with zero QML script errors.
  void previewConflictBannerLocatesLayerAndObjects();
  // 5.2 batches B4/B5: the real cut panel exposes the per-pin selection
  // readout + delete-selected entry (real click deletes, undo restores),
  // parts mode disables the connector toggle; and the real non-manifold
  // dialog opens once per open-edge cut with working Decline/Accept branches.
  void cutConnectorPerPinPanelAndDeleteFlow();
  void cutNonManifoldDialogAcceptAndDecline();
  // B5-B: the texture-displacement workspace end to end over a real
  // EditorViewModel -- panel activation, layer add from a generated PNG,
  // parameter edits, UVCheck preview mode + async preview payload, bake with
  // undo/redo, UV editor dialog + projector overlay instantiation -- zero
  // QML script errors along the way.
  void textureDisplacementPanelFlow();
  // UI-review-helium task 747aa5250621: the texture-displacement (22) mask
  // brush drives the shared painter input path (press/drag/wheel/cursor).
  void textureDisplacementBrushInput();
  void variableLayerHeightPanelFlow();
  // 5.2 batch B6: the real cut panel shows the contour status line + the
  // 重置轮廓选择 entry while a contour selection is live; the collapsed
  // (isOneObject) state disables 执行切割, and the reset click restores a
  // clean panel.
  void cutByContourPanelGatingAndReset();
  // 5.2 batch C (section 4.3 + D5/D6): the shell shortcut context routing in the
  // real main window -- GLOBAL chords reachable from every page
  // (Ctrl+Tab/Ctrl+Shift+Tab cycles, Preferences/Esc, Ctrl+J, Ctrl+R slice
  // gating), CANVAS chords Ctrl+0..7 gated to Prepare/Preview and routed
  // to the active viewport, PLATER chords (undo/redo/delete/cut/copy/
  // paste/clone/select-all) dead outside Prepare with a live selection,
  // the Assemble Ctrl+Y vs Prepare redo non-steal pair, and the text/popup
  // focus yield. Zero QML script errors throughout.
  void shellShortcutContextRouting();
  // 5.2 batch C (section 2.3 measure, window level): the real PreparePage +
  // viewport measure chain -- measurePickRequested emitted through the QML
  // Connections lands in editorVm (hover kind/position update, two-click
  // readout), measureHoverLeft clears, zero QML errors.
  void measureViewportSignalChainRealWindow();
  // §6 topbar/viewport-toolbar audit (window level): with the AI chat
  // sidebar open, the floating prepare toolbar must stay inside its
  // viewport, below the 70px topbar, and clear of the opaque right chat
  // overlay at 1440x900 and at the 1100x720 minimum; chat closed, it still
  // fits and reaches scale 1 at 1920 width.
  void viewportToolbarClearsTopbarAndAiSidebar();
  // AI drawer resize (window level): dragging the ChatSidebar left-edge
  // 'aiChatResizeHandle' widens the loader past 360, clamps at the window
  // bound and at 320, double-click resets to 360, and the floating prepare
  // toolbar stays clear of the widened overlay throughout; zero QML errors.
  void aiChatDrawerResizeHandleClampsAndKeepsToolbarClear();
  void mcpApprovalRequiresAnExplicitAnswer();
  // AI live process experience (window level): a staged SSE turn drives the
  // bottom live activity bar (visible while busy, hidden when idle), the
  // thinking card streams then auto-collapses and toggles on click, and the
  // tool card upgrades draft -> executed as ONE card without resetting the
  // pinned scroll position; zero QML errors.
  void aiLiveActivityThinkingAndDraftCardsFlow();
  // AI streaming coalescing (window level): a 250-event thinking burst lands
  // through the 50 ms flush timer with dataChanged far below the event count,
  // the streaming preview stays O(1) (<=240-char plain-text tail, 4-line cap,
  // full TextEdit empty while streaming), and the assistant bubble renders
  // plain text mid-stream and flips to Markdown only at finalize; zero QML
  // errors.
  void aiStreamingCoalescingStagedBurst();
  // AI extreme-load stress (model level): 2000 thinking + 500 tool-draft
  // progress + 1000 assistant SSE events flood the viewmodel inside one
  // synchronous turn; coalescing keeps dataChanged/messagesChanged far below
  // the event count, final texts stay lossless (thinking cap respected), the
  // tool card upgrades once with exact byte totals, and the GUI thread
  // finishes the whole flood in well under a second.
  void aiStreamingExtremeFloodStress();
  // OWZX_UI_NATIVE_METAL=1 adds Cocoa/Metal pixel assertions to this flow.
  void paintClippingViewport();
  void cadModelingTimelineAndProviderPresets();
  void plateRemovalMouseRecovery_data();
  void plateRemovalMouseRecovery();
  void multiModelLeftClickSelectionAndCheckboxAlignment();
  void comboBoxOpticalVerticalAlignment();
  void topbarAccessibilityAndActionTriggering();
  void errorToastTitleContrastLightAndDark();
  void uiAuditFixesBehavioralRegressions();

private:
  QQuickWindow *loadMainWindow();
  void releaseMainWindow(QQuickWindow *window);
  bool clickFileMenuPath(QQuickWindow *window, const QStringList &path);
  bool acceptOpenDialog(QObject *dialog, const QUrl &pick);

  QVariant vmProp(const char *prop) const;
  QImage grabRenderedFrame(QQuickWindow *window, const QString &optionalShotName = QString(),
                           const QRect &crop = QRect());
  void verifyDialogHeaderClearance(QObject *dialogObj, const QString &label);
  void dismissInheritedNotifications();
  void runVisualAcceptanceMatrix(QQuickWindow *window);

  BackendContext *backend_ = nullptr;
  std::unique_ptr<QTemporaryDir> tempDir_;
  QQmlApplicationEngine *engine_ = nullptr;
  QString shotsDir_;
  /// Shell page before loadMainWindow() took the window under test around
  /// the workflow; releaseMainWindow() puts the shell back on it.
  int pageBeforeMainWindow_ = -1;
};

void QmlInteractiveUiTests::initTestCase()
{
#ifdef Q_OS_WIN
  CrashHandlerWin::install(QCoreApplication::applicationDirPath() +
                           QStringLiteral("/crash_dumps"));
#endif

  qmlRegisterType<RhiViewport>("OWzx", 1, 0, "GLViewport");
  qmlRegisterType<ConfigOptionFilterProxy>("OWzx", 1, 0, "ConfigOptionFilterProxy");
  QFontDatabase::addApplicationFont(
      QStringLiteral(":/qml/assets/fonts/HarmonyOS_Sans_SC_Regular.ttf"));
  QFontDatabase::addApplicationFont(
      QStringLiteral(":/qml/assets/fonts/HarmonyOS_Sans_SC_Bold.ttf"));

  tempDir_ = std::make_unique<QTemporaryDir>();
  QVERIFY(installIsolatedTestProfile(*tempDir_));
  QGuiApplication::styleHints()->setCursorFlashTime(0);

  engine_ = new QQmlApplicationEngine;
  extern void qml_register_types_OWzx();
  qml_register_types_OWzx();

  backend_ = engine_->singletonInstance<BackendContext *>("OWzx", "Backend");
  QVERIFY2(backend_ != nullptr, "OWzx module must expose Backend singleton");
  backend_->applyStartupPagePreference();
  engine_->addImageProvider(QStringLiteral("camera"),
                            new CameraImageProvider(backend_->cameraService()));
  engine_->addImageProvider(QStringLiteral("texturethumb"),
      new TextureThumbnailProvider(static_cast<EditorViewModel *>(backend_->editorViewModel())));
  freezeTimersAndAnimations(backend_);

  shotsDir_ = qEnvironmentVariable("OWZX_UI_SHOTS_DIR");
  if (!shotsDir_.isEmpty())
    QVERIFY2(QDir().mkpath(shotsDir_), qPrintable(shotsDir_));
}

QVariant QmlInteractiveUiTests::vmProp(const char *prop) const
{
  return QVariant::fromValue(backend_->property(prop).value<QObject *>());
}

QImage QmlInteractiveUiTests::grabRenderedFrame(QQuickWindow *window,
                                                const QString &optionalShotName,
                                                const QRect &crop)
{
  QCoreApplication::processEvents();
  QTest::qWait(220);
  QCoreApplication::processEvents();
  freezeTimersAndAnimations(window);
  QCoreApplication::processEvents();
  QImage img = window->grabWindow();
  if (!shotsDir_.isEmpty() && !optionalShotName.isEmpty() && !img.isNull()) {
    const QImage toSave = crop.isNull() ? img : img.copy(crop.intersected(img.rect()));
    const QString outPath = QDir(shotsDir_).filePath(optionalShotName);
    if (!toSave.save(outPath, "PNG"))
      qWarning("[QmlInteractiveUi] failed to save shot %s", qPrintable(outPath));
    else
      qInfo("[QmlInteractiveUi] saved %s (%dx%d)",
            qPrintable(outPath), toSave.width(), toSave.height());
  }
  return img;
}

void QmlInteractiveUiTests::verifyDialogHeaderClearance(QObject *dialogObj,
                                                        const QString &label)
{
  QVERIFY2(dialogObj != nullptr, qPrintable(label + QStringLiteral(": dialog is null")));
  auto *headerItem = qobject_cast<QQuickItem *>(dialogObj->property("header").value<QObject *>());
  auto *contentItem = qobject_cast<QQuickItem *>(dialogObj->property("contentItem").value<QObject *>());
  QVERIFY2(headerItem != nullptr, qPrintable(label + QStringLiteral(": missing header item")));
  QVERIFY2(contentItem != nullptr, qPrintable(label + QStringLiteral(": missing contentItem")));
  QVERIFY2(headerItem->height() >= 30.0,
           qPrintable(QStringLiteral("%1: unexpected header height %2")
                          .arg(label).arg(headerItem->height())));

  const qreal headerBottom = headerItem->mapToScene(QPointF(0.0, headerItem->height())).y();
  const qreal contentTop = contentItem->mapToScene(QPointF(0.0, 0.0)).y();
  QVERIFY2(contentTop >= headerBottom - 0.5,
           qPrintable(QStringLiteral("%1: header overlaps contentItem (headerBottom=%2, contentTop=%3)")
                          .arg(label).arg(headerBottom).arg(contentTop)));
}

void QmlInteractiveUiTests::topbarLayoutAndWindowControls()
{
  QQmlComponent comp(engine_, QUrl(QStringLiteral("qrc:/qml/OWzx/BBLTopbar.qml")));
  QVERIFY2(!comp.isError(), qPrintable(comp.errorString()));

  QQuickWindow *win = new QQuickWindow;
  win->resize(kViewportWidth, 70);
  std::unique_ptr<QObject> obj(comp.createWithInitialProperties(
      QVariantMap{{"windowVisibility", int(QWindow::Maximized)}}));
  QVERIFY2(obj, qPrintable(comp.errorString()));
  auto *topbar = qobject_cast<QQuickItem *>(obj.get());
  QVERIFY(topbar != nullptr);
  topbar->setParentItem(win->contentItem());
  obj->setParent(win);
  obj.release();
  topbar->setWidth(kViewportWidth);
  topbar->setHeight(70);
  win->show();

  const QImage imgMax = grabRenderedFrame(win, QStringLiteral("01_topbar_maximized.png"));
  QCOMPARE(imgMax.size(), QSize(kViewportWidth, 70));
  QVERIFY2(imageHasMultipleColors(imgMax), "Topbar rendered a blank/solid frame");

  // Verify Row 1 items do not overflow into Row 2 (workflowBar at y = 32).
  QQuickItem *titleRow = nullptr;
  QQuickItem *projectTitle = nullptr;
  QObject *maxRestoreBtn = nullptr;
  const QList<QQuickItem *> items =
      topbar->findChildren<QQuickItem *>(QString(), Qt::FindChildrenRecursively);
  for (QQuickItem *it : items) {
    if (!titleRow && std::strstr(it->metaObject()->className(), "RowLayout") != nullptr
        && qFuzzyCompare(it->height(), 32.0) && it->width() >= kViewportWidth - 40) {
      titleRow = it;
    }
    if (!projectTitle && it->property("text").isValid()) {
      const QString t = it->property("text").toString();
      if (t.contains(QStringLiteral("未命名项目")) || t.contains(QStringLiteral("Untitled")))
        projectTitle = it;
    }
    if (!maxRestoreBtn && it->property("iconSource").isValid()) {
      const QString src = it->property("iconSource").toUrl().toString();
      if (src.endsWith(QStringLiteral("/restore.svg")))
        maxRestoreBtn = it;
    }
  }

  QVERIFY2(titleRow != nullptr, "Could not locate BBLTopbar Row 1 RowLayout");
  for (QQuickItem *child : titleRow->childItems()) {
    if (!child->isVisible() || child->height() <= 0.0)
      continue;
    const qreal bottomY = child->mapToScene(QPointF(0.0, child->height())).y();
    QVERIFY2(bottomY <= 32.5,
             qPrintable(QStringLiteral("BBLTopbar Row 1 child (%1) overflows into Row 2: bottomY=%2")
                            .arg(QString::fromLatin1(child->metaObject()->className()))
                            .arg(bottomY)));
  }

  QVERIFY2(projectTitle != nullptr, "Could not locate BBLTopbar project title label");
  const qreal titleCenterX = projectTitle->mapToScene(QPointF(projectTitle->width() * 0.5, 0.0)).x();
  QVERIFY2(std::abs(titleCenterX - kViewportWidth * 0.5) < 220.0,
           qPrintable(QStringLiteral("Project title drifted off-center: centerX=%1 (expected near %2)")
                          .arg(titleCenterX).arg(kViewportWidth * 0.5)));

  QVERIFY2(maxRestoreBtn != nullptr, "Maximized topbar must render restore.svg on window control");
  topbar->setProperty("windowVisibility", int(QWindow::Windowed));
  const QImage imgWin = grabRenderedFrame(win, QStringLiteral("01b_topbar_windowed.png"));
  QVERIFY2(maxRestoreBtn->property("iconSource").toUrl().toString().endsWith(QStringLiteral("/maximize.svg")),
           "Windowed topbar must switch window control icon to maximize.svg");
  QVERIFY2(imgMax != imgWin, "Maximized and Windowed topbar frames should differ visually");

  win->hide();
  win->deleteLater();
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

void QmlInteractiveUiTests::narrowComboBoxAutoWidthPopup()
{
  QQmlComponent comp(engine_, QUrl(QStringLiteral("qrc:/qml/OWzx/pages/PreparePage.qml")));
  QVERIFY2(!comp.isError(), qPrintable(comp.errorString()));

  QQuickWindow *win = new QQuickWindow;
  win->resize(kViewportWidth, kViewportHeight);
  std::unique_ptr<QObject> obj(comp.createWithInitialProperties(
      QVariantMap{{"editorVm", vmProp("editorViewModel")},
                  {"configVm", vmProp("configViewModel")}}));
  QVERIFY2(obj, qPrintable(comp.errorString()));
  auto *page = qobject_cast<QQuickItem *>(obj.get());
  QVERIFY(page != nullptr);
  page->setParentItem(win->contentItem());
  obj->setParent(win);
  obj.release();
  page->setWidth(kViewportWidth);
  page->setHeight(kViewportHeight);
  win->show();

  const QImage before = grabRenderedFrame(win);
  QVERIFY2(imageHasMultipleColors(before), "PreparePage rendered blank");

  QQuickItem *bedCombo = nullptr;
  const QList<QQuickItem *> items =
      page->findChildren<QQuickItem *>(QString(), Qt::FindChildrenRecursively);
  for (QQuickItem *it : items) {
    if (it->property("frameless").toBool()
        && it->width() > 0.0 && it->width() <= 28.0
        && it->property("popup").isValid()) {
      bedCombo = it;
      break;
    }
  }
  QVERIFY2(bedCombo != nullptr, "Could not locate narrow bedTypeCombo in PreparePage");

  QObject *popup = bedCombo->property("popup").value<QObject *>();
  QVERIFY2(popup != nullptr, "bedTypeCombo.popup is null");
  QVERIFY(QMetaObject::invokeMethod(popup, "open"));

  const QImage after = grabRenderedFrame(win, QStringLiteral("03_bed_type_combo_popup.png"),
                                         QRect(0, 0, 500, 480));
  const qreal popupWidth = popup->property("width").toReal();
  const qreal popupHeight = popup->property("height").toReal();
  QVERIFY2(popupWidth >= 110.0 && popupWidth >= bedCombo->width() * 4.0,
           qPrintable(QStringLiteral("Narrow CxComboBox popup did not auto-expand: comboW=%1 popupW=%2")
                          .arg(bedCombo->width()).arg(popupWidth)));
  QVERIFY2(popupHeight >= 80.0,
           qPrintable(QStringLiteral("CxComboBox popup height too small: %1").arg(popupHeight)));
  const qreal popupX = bedCombo->mapToScene(QPointF(popup->property("x").toReal(), 0.0)).x();
  QVERIFY2(popupX >= 0.0 && popupX + popupWidth <= kViewportWidth,
           qPrintable(QStringLiteral("CxComboBox popup clipped outside window: x=%1 w=%2 winW=%3")
                          .arg(popupX).arg(popupWidth).arg(kViewportWidth)));
  QVERIFY2(before != after, "Opening bedTypeCombo popup produced no visible pixel change");

  QMetaObject::invokeMethod(popup, "close");
  win->hide();
  win->deleteLater();
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

void QmlInteractiveUiTests::dialogHeaderNoOverlapAndButtonStyle()
{
  // 1) Inline renamePresetDialog inside PreparePage.
  {
    QQmlComponent comp(engine_, QUrl(QStringLiteral("qrc:/qml/OWzx/pages/PreparePage.qml")));
    QVERIFY2(!comp.isError(), qPrintable(comp.errorString()));

    QQuickWindow *win = new QQuickWindow;
    win->resize(kViewportWidth, kViewportHeight);
    std::unique_ptr<QObject> obj(comp.createWithInitialProperties(
        QVariantMap{{"editorVm", vmProp("editorViewModel")},
                    {"configVm", vmProp("configViewModel")}}));
    QVERIFY2(obj, qPrintable(comp.errorString()));
    auto *page = qobject_cast<QQuickItem *>(obj.get());
    QVERIFY(page != nullptr);
    page->setParentItem(win->contentItem());
    obj->setParent(win);
    obj.release();
    page->setWidth(kViewportWidth);
    page->setHeight(kViewportHeight);
    win->show();
    QCoreApplication::processEvents();
    QTest::qWait(250);

    QObject *renameDlg = nullptr;
    const QList<QObject *> allObjs =
        page->findChildren<QObject *>(QString(), Qt::FindChildrenRecursively);
    for (QObject *child : allObjs) {
      if (child->property("dialogTitle").toString() == QStringLiteral("重命名预设")) {
        renameDlg = child;
        break;
      }
    }
    QVERIFY2(renameDlg != nullptr, "Could not locate renamePresetDialog");

    QQuickItem *textField = nullptr;
    QQuickItem *cancelBtn = nullptr;
    QQuickItem *confirmBtn = nullptr;
    const QList<QQuickItem *> dlgItems =
        renameDlg->findChildren<QQuickItem *>(QString(), Qt::FindChildrenRecursively);
    for (QQuickItem *it : dlgItems) {
      if (!textField && it->property("placeholderText").isValid() && it->property("text").isValid()) {
        textField = it;
        it->setProperty("text", QStringLiteral("Creality Generic PLA"));
      }
      if (it->property("cxStyle").isValid() && it->property("text").isValid()) {
        const QString t = it->property("text").toString();
        if (t == QStringLiteral("取消") || t == QStringLiteral("Cancel"))
          cancelBtn = it;
        else if (t == QStringLiteral("确定") || t == QStringLiteral("OK"))
          confirmBtn = it;
      }
    }

    QVERIFY(QMetaObject::invokeMethod(renameDlg, "open"));
    const QImage img = grabRenderedFrame(
        win, QStringLiteral("02_rename_preset_dialog.png"),
        QRect((kViewportWidth - 460) / 2, (kViewportHeight - 280) / 2, 460, 280));
    QVERIFY2(imageHasMultipleColors(img), "renamePresetDialog rendered blank");

    verifyDialogHeaderClearance(renameDlg, QStringLiteral("renamePresetDialog"));
    QVERIFY2(textField != nullptr, "renamePresetDialog missing CxTextField");
    auto *headerItem = qobject_cast<QQuickItem *>(renameDlg->property("header").value<QObject *>());
    const qreal headerBottom = headerItem->mapToScene(QPointF(0.0, headerItem->height())).y();
    const qreal fieldTop = textField->mapToScene(QPointF(0.0, 0.0)).y();
    QVERIFY2(fieldTop >= headerBottom + 4.0,
             qPrintable(QStringLiteral("renamePresetDialog header clipped text field (headerBottom=%1, fieldTop=%2)")
                            .arg(headerBottom).arg(fieldTop)));

    QVERIFY2(cancelBtn != nullptr && confirmBtn != nullptr,
             "renamePresetDialog missing Cancel/Confirm CxButtons");
    QCOMPARE(cancelBtn->property("cxStyle").toInt(), 1);  // CxButton.Style.Secondary
    QCOMPARE(confirmBtn->property("cxStyle").toInt(), 0); // CxButton.Style.Primary
    QVERIFY2(cancelBtn->mapToScene(QPointF(0.0, 0.0)).x()
                 < confirmBtn->mapToScene(QPointF(0.0, 0.0)).x(),
             "Cancel button must sit to the left of Confirm button");

    QMetaObject::invokeMethod(renameDlg, "close");
    win->hide();
    win->deleteLater();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  }

  // 2) Sweep representative standalone CxDialogs for header/content clearance.
  struct DialogCase {
    const char *name;
    const char *qmlUrl;
    QVariantMap extraProps;
  };
  const QList<DialogCase> cases = {
      {"SavePresetDialog", "qrc:/qml/OWzx/dialogs/SavePresetDialog.qml",
       QVariantMap{{"configVm", vmProp("configViewModel")},
                   {"presetTier", QStringLiteral("print")}}},
      {"FirmwareDialog", "qrc:/qml/OWzx/dialogs/FirmwareDialog.qml", {}},
      {"WipeTowerDialog", "qrc:/qml/OWzx/dialogs/WipeTowerDialog.qml", {}},
      {"ObjColorDialog", "qrc:/qml/OWzx/dialogs/ObjColorDialog.qml",
       QVariantMap{{"editorVm", vmProp("editorViewModel")}}},
      {"EnableLiteModeDialog", "qrc:/qml/OWzx/dialogs/EnableLiteModeDialog.qml", {}},
      {"ExportPresetBundleDialog", "qrc:/qml/OWzx/dialogs/ExportPresetBundleDialog.qml",
       QVariantMap{{"configVm", vmProp("configViewModel")}}},
      {"TroubleshootDialog", "qrc:/qml/OWzx/dialogs/TroubleshootDialog.qml",
       QVariantMap{{"monitorVm", vmProp("monitorViewModel")}}},
  };
  for (const DialogCase &dc : cases) {
    QQmlComponent comp(engine_, QUrl(QString::fromLatin1(dc.qmlUrl)));
    QVERIFY2(!comp.isError(),
             qPrintable(QStringLiteral("%1 compile error: %2")
                            .arg(QString::fromLatin1(dc.name), comp.errorString())));
    QQuickWindow *win = new QQuickWindow;
    win->resize(900, 700);
    QVariantMap props = dc.extraProps;
    props.insert(QStringLiteral("parent"), QVariant::fromValue(win->contentItem()));
    std::unique_ptr<QObject> obj(comp.createWithInitialProperties(props));
    QVERIFY2(obj, qPrintable(QStringLiteral("%1 instantiate error: %2")
                                 .arg(QString::fromLatin1(dc.name), comp.errorString())));
    QObject *dlg = obj.release();
    dlg->setParent(win);
    win->show();
    QCoreApplication::processEvents();
    QVERIFY(QMetaObject::invokeMethod(dlg, "open"));
    QCoreApplication::processEvents();
    QTest::qWait(80);
    QCoreApplication::processEvents();
    verifyDialogHeaderClearance(dlg, QString::fromLatin1(dc.name));
    QMetaObject::invokeMethod(dlg, "close");
    win->hide();
    win->deleteLater();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  }
}

void QmlInteractiveUiTests::createPresetsFormAlignmentAndButtons()
{
  QQmlComponent comp(engine_, QUrl(QStringLiteral("qrc:/qml/OWzx/dialogs/CreatePresetsDialog.qml")));
  QVERIFY2(!comp.isError(), qPrintable(comp.errorString()));

  QQuickWindow *win = new QQuickWindow;
  win->resize(680, 360);
  std::unique_ptr<QObject> obj(comp.createWithInitialProperties(
      QVariantMap{{"parent", QVariant::fromValue(win->contentItem())},
                  {"configVm", vmProp("configViewModel")},
                  {"selectedCategory", 0}}));
  QVERIFY2(obj, qPrintable(comp.errorString()));
  QObject *dlg = obj.release();
  dlg->setParent(win);
  win->show();
  QCoreApplication::processEvents();
  QVERIFY(QMetaObject::invokeMethod(dlg, "open"));

  const QImage img = grabRenderedFrame(win, QStringLiteral("05_create_presets_dialog.png"));
  QVERIFY2(imageHasMultipleColors(img), "CreatePresetsDialog rendered blank");
  verifyDialogHeaderClearance(dlg, QStringLiteral("CreatePresetsDialog"));

  QList<QQuickItem *> formLabels;
  QList<QQuickItem *> formInputs;
  QQuickItem *cancelBtn = nullptr;
  QQuickItem *createBtn = nullptr;
  const QList<QQuickItem *> items =
      dlg->findChildren<QQuickItem *>(QString(), Qt::FindChildrenRecursively);
  for (QQuickItem *it : items) {
    if (!it->isVisible() || it->width() <= 0.0 || it->height() <= 0.0)
      continue;
    if (it->property("text").isValid()) {
      const QString t = it->property("text").toString();
      if (t == QStringLiteral("范围：") || t == QStringLiteral("继承自：")
          || t == QStringLiteral("名称：")) {
        formLabels.append(it);
      } else if (it->property("cxStyle").isValid()) {
        if (t == QStringLiteral("取消") || t == QStringLiteral("Cancel"))
          cancelBtn = it;
        else if (t == QStringLiteral("创建") || t == QStringLiteral("Create"))
          createBtn = it;
      }
    }
    const char *cls = it->metaObject()->className();
    if (std::strstr(cls, "CxComboBox") != nullptr || std::strstr(cls, "CxTextField") != nullptr)
      formInputs.append(it);
  }

  QCOMPARE(formLabels.size(), 3);
  const qreal refLabelX = formLabels.at(0)->mapToScene(QPointF(0.0, 0.0)).x();
  for (QQuickItem *lbl : formLabels) {
    QVERIFY2(std::abs(lbl->mapToScene(QPointF(0.0, 0.0)).x() - refLabelX) <= 1.0,
             "CreatePresetsDialog form labels must share aligned X");
  }

  QCOMPARE(formInputs.size(), 3);
  const qreal refInputX = formInputs.at(0)->mapToScene(QPointF(0.0, 0.0)).x();
  const qreal refInputW = formInputs.at(0)->width();
  QVERIFY2(refInputW >= 350.0,
           qPrintable(QStringLiteral("CreatePresetsDialog inputs should stretch cleanly (width=%1)")
                          .arg(refInputW)));
  for (QQuickItem *inp : formInputs) {
    QVERIFY2(std::abs(inp->mapToScene(QPointF(0.0, 0.0)).x() - refInputX) <= 1.0
                 && std::abs(inp->width() - refInputW) <= 1.0,
             "CreatePresetsDialog form inputs must share identical left X and width");
  }

  QVERIFY2(cancelBtn != nullptr && createBtn != nullptr,
           "CreatePresetsDialog missing Cancel/Create CxButtons");
  QCOMPARE(cancelBtn->property("cxStyle").toInt(), 1); // Secondary
  QCOMPARE(createBtn->property("cxStyle").toInt(), 0); // Primary
  QVERIFY2(cancelBtn->mapToScene(QPointF(0.0, 0.0)).x()
               < createBtn->mapToScene(QPointF(0.0, 0.0)).x(),
           "CreatePresetsDialog Cancel button must sit to the left of Create button");

  QMetaObject::invokeMethod(dlg, "close");
  win->hide();
  win->deleteLater();
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

void QmlInteractiveUiTests::presetDialogsStayWithTheirOrigin()
{
  QmlScriptErrorCapture errors;
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const ScopedTestProfile profile;
  QVERIFY(profile.isValid());
  PresetService presets;
  presets.setUserPresetDir(dir.path());
  ProjectService project;
  const auto category = PresetService::FilamentCat;
  const auto nozzle = QStringLiteral("nozzle_temperature");
  const auto source = QStringLiteral("Temperature source");
  const auto target = QStringLiteral("Temperature replacement");
  QVERIFY(presets.createCustomPreset(category, source, {{nozzle, 215},
      {QStringLiteral("nozzle_temperature_initial_layer"), 230}}));
  QVERIFY(presets.createCustomPreset(category, target, {{nozzle, 200}}));
  ConfigViewModel config(&presets, &project);
  config.setCurrentFilamentPreset(source);
  QQmlComponent component(engine_, QUrl(QStringLiteral("qrc:/qml/OWzx/dialogs/SettingsDialog.qml")));
  QVERIFY2(!component.isError(), qPrintable(component.errorString()));
  const auto settings = [&](const QString &tier, QObject *model) {
    return std::unique_ptr<QObject>(component.createWithInitialProperties({
        {"configVm", QVariant::fromValue(&config)}, {"presetTier", tier},
        {"optionModel", QVariant::fromValue(model)}}));
  };
  const auto material = settings(QStringLiteral("filament"), config.filamentOptions());
  const auto process = settings(QStringLiteral("print"), config.printOptions());
  QVERIFY2(material && process, qPrintable(component.errorString()));
  material->setProperty("visible", true);
  process->setProperty("visible", true);
  config.setActivePresetTier(QStringLiteral("print"));
  QCoreApplication::processEvents();
  const auto find = [&](const char *name) {
    return material->findChild<QObject *>(QString::fromLatin1(name));
  };
  const auto trigger = [&](const char *name, const char *signal = "clicked") {
    auto *item = find(name);
    return item && item->property("enabled").toBool() && QMetaObject::invokeMethod(item, signal);
  };
  auto *create = find("settingsCreatePreset");
  auto *compare = find("settingsComparePresets");
  auto *otherCompare = process->findChild<QObject *>(QStringLiteral("settingsComparePresets"));
  auto *warning = find("filamentTemperatureWarning");
  auto *save = find("settingsSavePreset");
  QVERIFY(create && compare && otherCompare && warning && save);
  QVERIFY(trigger("settingsCreateAction"));
  QTRY_VERIFY(create->property("visible").toBool());
  QCOMPARE(create->property("selectedCategory").toInt(), int(category));
  QVERIFY(QMetaObject::invokeMethod(create, "reject"));
  QVERIFY(trigger("settingsCompareAction", "triggered"));
  QTRY_VERIFY(compare->property("visible").toBool());
  QCOMPARE(compare->property("viewType").toInt(), 2);
  QVERIFY(!otherCompare->property("visible").toBool());
  QVERIFY(QMetaObject::invokeMethod(compare, "reject"));

  auto *options = qobject_cast<ConfigOptionModel *>(config.filamentOptions());
  QVERIFY(options);
  options->setValue(options->indexOfKey(nozzle), 190);
  QVERIFY(config.isFilamentPresetDirty());
  QVERIFY(trigger("settingsSaveAction"));
  QTRY_VERIFY(warning->property("visible").toBool());
  QVERIFY(!save->property("visible").toBool());
  QVERIFY(trigger("temperatureBack"));
  QTRY_VERIFY(!warning->property("visible").toBool());
  QCOMPARE(presets.presetValue(source, nozzle).toInt(), 215);
  QVERIFY(trigger("settingsSaveAsAction", "triggered"));
  QTRY_VERIFY(warning->property("visible").toBool());
  QVERIFY(trigger("temperatureContinue"));
  QTRY_VERIFY(save->property("visible").toBool());
  auto *name = find("savePresetName");
  QVERIFY(name && name->setProperty("text", target));
  QCOMPARE(save->property("validationWarning").toInt(), int(ConfigViewModel::SavePresetNameExists));
  QTemporaryFile unwritable;
  QVERIFY(unwritable.open());
  presets.setUserPresetDir(unwritable.fileName());
  QVERIFY(trigger("savePresetCommit"));
  QVERIFY(save->property("visible").toBool());
  QVERIFY(!save->property("saveError").toString().isEmpty());
  QCOMPARE(config.currentFilamentPreset(), source);
  QCOMPARE(presets.presetValue(target, nozzle).toInt(), 200);
  presets.setUserPresetDir(dir.path());
  QVERIFY(trigger("savePresetCommit"));
  QTRY_VERIFY(!save->property("visible").toBool());
  QCOMPARE(config.currentFilamentPreset(), target);
  QCOMPARE(presets.presetValue(target, nozzle).toInt(), 190);
  QVERIFY(!config.isFilamentPresetDirty());
  QVERIFY2(errors.messages().isEmpty(), qPrintable(errors.messages().join(QStringLiteral(" | "))));
}

void QmlInteractiveUiTests::settingsDialogThemeEmptyStateAndModeSwitch()
{
  QObject *cfgVm = backend_->property("configViewModel").value<QObject *>();
  QVERIFY(cfgVm != nullptr);
  cfgVm->setProperty("userMode", 0);

  QQmlComponent comp(engine_, QUrl(QStringLiteral("qrc:/qml/OWzx/dialogs/SettingsDialog.qml")));
  QVERIFY2(!comp.isError(), qPrintable(comp.errorString()));
  std::unique_ptr<QObject> obj(comp.createWithInitialProperties(
      QVariantMap{{"configVm", QVariant::fromValue(cfgVm)},
                  {"presetTier", QStringLiteral("filament")},
                  {"optionModel", cfgVm->property("filamentOptions")}}));
  QVERIFY2(obj, qPrintable(comp.errorString()));
  auto *win = qobject_cast<QQuickWindow *>(obj.get());
  QVERIFY(win != nullptr);
  obj.release();
  win->show();
  QCoreApplication::processEvents();
  QTest::qWait(300);

  win->setProperty("activeTab", QStringLiteral("Advanced"));
  const QImage before = grabRenderedFrame(win, QStringLiteral("04_settings_dialog_advanced.png"));
  QVERIFY2(imageHasMultipleColors(before), "SettingsDialog rendered blank");

  // 1) Top preset bar (44px high at y=0) must use Light surface in Light Mode.
  bool foundLightTopBar = false;
  QQuickItem *switchModeBtn = nullptr;
  const QList<QQuickItem *> items =
      win->findChildren<QQuickItem *>(QString(), Qt::FindChildrenRecursively);
  for (QQuickItem *it : items) {
    if (!foundLightTopBar && qFuzzyCompare(it->height(), 44.0)
        && it->width() >= 700.0 && it->mapToScene(QPointF(0.0, 0.0)).y() <= 1.0
        && it->property("color").isValid()) {
      const QColor c = it->property("color").value<QColor>();
      if (c.isValid() && c.alpha() > 200) {
        QVERIFY2(c.lightnessF() > 0.7,
                 qPrintable(QStringLiteral("SettingsDialog top bar should follow Light Mode surface, got %1")
                                .arg(c.name())));
        foundLightTopBar = true;
      }
    }
    if (!switchModeBtn && it->property("cxStyle").isValid() && it->property("text").isValid()) {
      const QString t = it->property("text").toString();
      if (t.contains(QStringLiteral("切换到高级模式")) || t.contains(QStringLiteral("切换到专家模式")))
        switchModeBtn = it;
    }
  }
  QVERIFY2(foundLightTopBar, "Could not locate SettingsDialog 44px top preset bar");
  QVERIFY2(switchModeBtn != nullptr && switchModeBtn->isVisible(),
           "SettingsDialog Advanced tab in Simple mode must show one-click mode-switch CTA");

  // 2) Clicking the CTA switches viewMode and reveals hidden Advanced options.
  QVERIFY(QMetaObject::invokeMethod(switchModeBtn, "clicked"));
  const QImage after = grabRenderedFrame(win);
  QVERIFY2(cfgVm->property("viewMode").toInt() >= 1,
           "Clicking mode-switch CTA must raise ConfigViewModel.viewMode");
  QVERIFY2(!switchModeBtn->isVisible(),
           "Mode-switch empty-state CTA must hide once Advanced options become visible");
  QVERIFY2(before != after, "Switching to Advanced mode must visibly populate the tab");

  cfgVm->setProperty("userMode", 0);
  win->hide();
  win->deleteLater();
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

// Behavior lock for the Prepare canvas key table (tracking 4.3: page
// shortcut routing was string-asserted only). The real
// PrepareKeyboardHandler.qml runs against recording mocks; each dispatch
// asserts the handler accepted the key AND routed to the upstream-mapped
// operation (Shortcuts.cpp PLATER bindings):
//   H -> GizmoFuzzySkin, N -> GizmoMmuSegmentation, A -> arrange all,
//   Shift+A -> arrange current plate, +/- -> add/remove instance,
//   PageUp/PageDown -> rotate selection +/-45 degrees about Z.
// Modified chords (Ctrl+H) must fall through unaccepted.
void QmlInteractiveUiTests::prepareKeyboardRouting()
{
  const QByteArray harness = R"QML(
import QtQuick
import OWzx

QtObject {
    id: root
    property var calls: []
    property QtObject editorMock: QtObject {
        property bool hasSelection: true
        property int currentPlateIndex: 2
        property int selectedSourceObjectIndex: 0
        function arrangeAllObjects() { root.calls.push("arrangeAll") }
        function arrangePlate(i) { root.calls.push("arrangePlate:" + i); return true }
        function addSelectedInstance() { root.calls.push("addInstance"); return true }
        function removeSelectedInstance() { root.calls.push("removeInstance"); return true }
        function applyRelativeRotation(axis, deg) { root.calls.push("rotate:" + axis + ":" + deg) }
        function selectAllVisibleObjects() { root.calls.push("selectAll") }
    }
    property QtObject viewportMock: QtObject { property int gizmoMode: 0 }
    property PrepareKeyboardHandler handler: PrepareKeyboardHandler {
        editorVm: root.editorMock
        viewport3d: root.viewportMock
        setGizmoIfAvailable: function(mode) { root.calls.push("gizmo:" + mode); return true }
        confirmDeleteFn: function() { root.calls.push("confirmDelete") }
    }
    function dispatch(key: int, mod: int): bool {
        var ev = { key: key, modifiers: mod, accepted: false }
        handler.handleCanvasKey(ev)
        return ev.accepted
    }
    function resetCalls() { calls = [] }
}
)QML";

  QQmlComponent comp(engine_);
  comp.setData(harness, QUrl(QStringLiteral("qrc:/qml/OWzx/panels/prepare/KeyboardHarness.qml")));
  QVERIFY2(!comp.isError(), qPrintable(comp.errorString()));
  std::unique_ptr<QObject> root(comp.create());
  QVERIFY2(root != nullptr, qPrintable(comp.errorString()));

  auto calls = [&]() {
    return root->property("calls").toStringList().join(QStringLiteral(","));
  };
  // Dispatch one synthetic key event through the real handler, returning
  // the recorded mock calls (and the accepted flag) before resetting them.
  auto dispatchCollect = [&](int key, int mod, bool *acceptedOut) -> QString {
    bool accepted = false;
    const bool invoked = QMetaObject::invokeMethod(root.get(), "dispatch",
                                                   Q_RETURN_ARG(bool, accepted),
                                                   Q_ARG(int, key), Q_ARG(int, mod));
    // No QVERIFY2 here: its fail action is a bare return, invalid in a
    // value-returning lambda. The empty result fails the caller's compare.
    if (!invoked)
      qWarning("harness dispatch() must be invokable");
    *acceptedOut = accepted;
    const QString recorded = calls();
    QMetaObject::invokeMethod(root.get(), "resetCalls");
    return recorded;
  };

  bool accepted = false;

  // H / N plain keys reach the painter gizmos (mask-gated in the page).
  QCOMPARE(dispatchCollect(int(Qt::Key_H), int(Qt::NoModifier), &accepted),
           QStringLiteral("gizmo:%1").arg(int(RhiViewport::GizmoFuzzySkin)));
  QVERIFY(accepted);
  QCOMPARE(dispatchCollect(int(Qt::Key_N), int(Qt::NoModifier), &accepted),
           QStringLiteral("gizmo:%1").arg(int(RhiViewport::GizmoMmuSegmentation)));
  QVERIFY(accepted);

  // A arranges all plates; Shift+A arranges only the current plate (mock
  // currentPlateIndex = 2) and must NOT fall through to arrange-all.
  QCOMPARE(dispatchCollect(int(Qt::Key_A), int(Qt::NoModifier), &accepted),
           QStringLiteral("arrangeAll"));
  QVERIFY(accepted);
  QCOMPARE(dispatchCollect(int(Qt::Key_A), int(Qt::ShiftModifier), &accepted),
           QStringLiteral("arrangePlate:2"));
  QVERIFY(accepted);

  // +/- add/remove instances through the same VM calls as the context menu.
  QCOMPARE(dispatchCollect(int(Qt::Key_Plus), int(Qt::NoModifier), &accepted),
           QStringLiteral("addInstance"));
  QVERIFY(accepted);
  QCOMPARE(dispatchCollect(int(Qt::Key_Minus), int(Qt::NoModifier), &accepted),
           QStringLiteral("removeInstance"));
  QVERIFY(accepted);

  // PageUp/PageDown rotate the selection 45 degrees about the bed-normal
  // axis (VM axis 2); the direction signs mirror upstream RotateSelection
  // Left/Right.
  QCOMPARE(dispatchCollect(int(Qt::Key_PageUp), int(Qt::NoModifier), &accepted),
           QStringLiteral("rotate:2:45"));
  QVERIFY(accepted);
  QCOMPARE(dispatchCollect(int(Qt::Key_PageDown), int(Qt::NoModifier), &accepted),
           QStringLiteral("rotate:2:-45"));
  QVERIFY(accepted);

  // Ctrl+H is not a Prepare binding (no upstream chord): falls through
  // unaccepted and routes nowhere.
  QCOMPARE(dispatchCollect(int(Qt::Key_H), int(Qt::ControlModifier), &accepted),
           QString());
  QVERIFY(!accepted);

  // Ctrl+PageUp keeps the window/tab meaning: the canvas handler must not
  // consume it as a rotate.
  QCOMPARE(dispatchCollect(int(Qt::Key_PageUp), int(Qt::ControlModifier), &accepted),
           QString());
  QVERIFY(!accepted);
}


void QmlInteractiveUiTests::previewVisibilityFilterLateBinding()
{
  const ScopedTestProfile profile;
  QVERIFY(profile.isValid());
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  const QString path = tempDir_->filePath(QStringLiteral("preview-visibility.gcode"));
  QVERIFY(writeTextFile(path, QStringLiteral(
      "T0\nG28\n;LAYER:0\n;TYPE:Outer wall\nG1 X10 Y10 F3000\nG1 X20 Y10 E1 F1800\n"
      "G1 E0.6 F2400\nG1 E1 F2400\n; WIPE_START\nG1 X22 Y10 F3000\n; WIPE_END\n"
      "G1 X30 Y10 E1.5 F1800\n")));
  QVERIFY(preview.loadGCodeForPreview(path));
  QCOMPARE(preview.moveCountOfKind(PreviewViewModel::KindWipe), 1);
  QCOMPARE(preview.moveCountOfKind(PreviewViewModel::KindSeam), 0);
  preview.setViewModeIndex(PreviewViewModel::VT_LineType);
  QCOMPARE(preview.viewModeIndex(), int(PreviewViewModel::VT_LineType));
  QVERIFY(preview.moveVisibilityAvailable());

  // Reproduce the deferred Plater binding without relying on Loader timing.
  // QQuickItem::isVisible reports effective visibility in the visual tree.
  QQuickWindow window;
  window.resize(400, 600);
  QSignalSpy warnings(engine_, &QQmlEngine::warnings);
  QQmlComponent comp(engine_);
  comp.setData("import QtQuick\nimport OWzx\n"
               "VisibilityFilter { width: 400; property var sourceVm; previewVm: sourceVm }",
               QUrl(QStringLiteral("qrc:/qml/OWzx/components/VisibilityHarness.qml")));
  std::unique_ptr<QObject> owner(comp.create());
  auto *filter = qobject_cast<QQuickItem *>(owner.get());
  QVERIFY2(filter, qPrintable(comp.errorString()));
  filter->setParentItem(window.contentItem());
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));
  QVERIFY(window.contentItem()->isVisible());
  QVERIFY(!filter->property("sectionAvailable").toBool());
  QVERIFY(!filter->isVisible());
  QVERIFY(warnings.isEmpty());
  QVERIFY(filter->setProperty("sourceVm", QVariant::fromValue<QObject *>(&preview)));
  QCOMPARE(filter->property("previewVm").value<QObject *>(), static_cast<QObject *>(&preview));
  QVERIFY(filter->property("sectionAvailable").toBool());
  QTRY_VERIFY(filter->isVisible());
  const QPair<QString, bool> rows[] = {
      {"previewWipeRow", true}, {"previewRetractRow", true}, {"previewUnretractRow", true},
      {"previewSeamRow", false}, {"previewToolChangeRow", preview.toolChangeCount() > 0}};
  for (const auto &[name, expected] : rows) {
    auto *row = filter->findChild<QQuickItem *>(name);
    QVERIFY2(row, qPrintable(name));
    QCOMPARE(row->isVisible(), expected);
  }
  preview.setViewModeIndex(PreviewViewModel::VT_Speed);
  QVERIFY(!filter->isVisible());
  preview.setViewModeIndex(PreviewViewModel::VT_LineType);
  QVERIFY(filter->isVisible());
  QVERIFY(filter->setProperty("sourceVm", QVariant::fromValue<QObject *>(nullptr)));
  QVERIFY(!filter->property("sectionAvailable").toBool());
  QVERIFY(!filter->isVisible());
  QVERIFY(warnings.isEmpty());
}

void QmlInteractiveUiTests::previewSparseToolsFollowPlateAndPalette()
{
  const ScopedTestProfile profile;
  QVERIFY(profile.isValid());
  QStringList errors;
  QObject warningScope;
  connect(engine_, &QQmlEngine::warnings, &warningScope, [&](const QList<QQmlError> &warnings) {
    for (const auto &warning : warnings)
      errors.append(warning.toString());
  });

  ProjectService project;
  QVERIFY(project.addPlate());
  PresetService presets;
  ConfigViewModel config(&presets, &project);
  config.setExtruderCount(3);
  const QStringList colors{"#ca230b", "#19b864", "#262fad"};
  for (int i = 0; i < colors.size(); ++i)
    QVERIFY(config.setFilamentColourForSlot(i, colors.at(i)));
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  preview.setConfigViewModel(&config);
  preview.setViewModeIndex(PreviewViewModel::VT_Filament);
  preview.setTopLayerOnly(false);

  QQuickWindow window;
  window.resize(1300, 1040);
  const auto mount = [&](const QString &name, const QRect &area) {
    QQmlComponent component(engine_, QUrl("qrc:/qml/OWzx/components/" + name + ".qml"));
    std::unique_ptr<QObject> object(component.createWithInitialProperties({
        {"previewVm", QVariant::fromValue<QObject *>(&preview)}}));
    if (auto *item = qobject_cast<QQuickItem *>(object.get())) {
      item->setParentItem(window.contentItem());
      item->setPosition(area.topLeft());
      item->setSize(area.size());
    } else {
      errors.append(component.errorString());
    }
    return object;
  };
  auto stats = mount("StatsPanel", {0, 0, 420, 1020});
  auto rail = mount("PreviewLayerRail", {1220, 10, 44, 900});
  auto moves = mount("MoveSlider", {435, 620, 765, 48});
  auto legend = mount("Legend", {435, 10, 400, 550});
  QVERIFY2(stats && rail && moves && legend, qPrintable(errors.join("; ")));
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));
  const auto item = [&](const QString &name) { return namedVisualChild(window.contentItem(), name); };
  auto *toggle = item("previewStatsDetailsToggle");
  QVERIFY(toggle && toggle->isEnabled() && toggle->width() > 0 && toggle->height() > 0);
  QVERIFY(clickItemCenter(&window, toggle));
  QTRY_VERIFY(stats->property("detailsExpanded").toBool());
  QVERIFY(item("previewUsageHeading") && !item("previewUsageHeading")->isVisible());
  auto *timeRow = item("previewCurrentLayerTime");
  QVERIFY(timeRow && !timeRow->isVisible());

  // Use an actual config block so GCodeProcessor can validate the T commands.
  Slic3r::DynamicPrintConfig header;
  header.apply(Slic3r::FullPrintConfig::defaults());
  header.set_key_value("filament_diameter", new Slic3r::ConfigOptionFloats{1.75, 1.75, 1.75});
  header.set_key_value("filament_density", new Slic3r::ConfigOptionFloats{1.24, 1.24, 1.24});
  header.set_key_value("filament_colour", new Slic3r::ConfigOptionStrings{"#ca230b", "#19b864", "#262fad"});
  header.set_key_value("filament_map", new Slic3r::ConfigOptionInts{1, 1, 1});
  header.set_key_value("single_extruder_multi_material", new Slic3r::ConfigOptionBool(true));
  QString prefix = "; generated by OrcaSlicer test fixture\n; CONFIG_BLOCK_START\n";
  for (const auto &key : header.keys())
    prefix += QString::fromStdString("; " + key + " = " + header.opt_serialize(key) + "\n");
  prefix += "; CONFIG_BLOCK_END\nG90\nM83\nT0\n;LAYER_CHANGE\n;Z:0.2\n;HEIGHT:0.2\n"
            "G1 X10 Y10 Z0.2 F1800\n;TYPE:Outer wall\n";
  const auto loadPlate = [&](int plate, const QString &movesText) {
    const auto path = tempDir_->filePath(QStringLiteral("preview-slots-%1.gcode").arg(plate));
    QVERIFY(writeTextFile(path, prefix + movesText));
    QVERIFY(project.setCurrentPlateIndex(plate));
    QSignalSpy completed(&slice, &SliceService::sliceFinished);
    QSignalSpy failed(&slice, &SliceService::sliceFailed);
    QVERIFY(slice.loadGCodeFromPrevious(path));
    QTRY_VERIFY_WITH_TIMEOUT(!completed.isEmpty() || !failed.isEmpty(), 30000);
    QVERIFY2(failed.isEmpty(), qPrintable(failed.value(0).value(0).toString()));
    QCOMPARE(slice.resultPlateIndex(), plate);
    QCOMPARE(preview.toolChangePositionCount(), 1);
  };
  const auto checkRow = [&](int id, const QString &color, const QString &length, const QString &weight) {
    const QString key = QStringLiteral("previewUsageTool%1").arg(id);
    QTRY_VERIFY(item(key) && item(key)->isVisible() && item(key)->height() > 0);
    auto *row = item(key);
    auto *swatch = namedVisualChild(row, "usageSwatch");
    auto *label = namedVisualChild(row, "usageLabel");
    auto *lengthCell = namedVisualChild(row, "usageLength");
    auto *weightCell = namedVisualChild(row, "usageWeight");
    QVERIFY(swatch && label && lengthCell && weightCell);
    QCOMPARE(swatch->property("color").value<QColor>().name(), color);
    QCOMPARE(label->property("text").toString(), QCoreApplication::translate("StatsPanel", "挤出机 %1").arg(id + 1));
    QCOMPARE(lengthCell->property("text").toString(), length);
    QCOMPARE(weightCell->property("text").toString(), weight);
    QTRY_VERIFY(timeRow->isVisible());
    const auto timeText = timeRow->property("value").toString();
    QVERIFY(timeText.endsWith('s'));
    QVERIFY(qAbs(timeText.chopped(1).toDouble() - preview.layerTimeAt(preview.currentLayerMax())) < 0.051);
  };
  const auto checkBands = [&](int id, const QString &color, const QString &base) {
    QTRY_VERIFY(item("previewMoveBand0") && item("previewMoveBand0")->isVisible());
    auto *band = item("previewMoveBand0");
    QCOMPARE(band->property("startMove").toInt(), preview.toolChangePositionAt(0));
    QCOMPARE(band->property("extruderId").toInt(), id);
    QCOMPARE(band->property("color").value<QColor>().name(), color);
    QTRY_VERIFY(item("previewLayerBand0"));
    auto *layerBand = item("previewLayerBand0");
    QCOMPARE(layerBand->property("color").value<QColor>().name(), base);
    QTRY_VERIFY(band->width() > 3 && layerBand->height() > 3);
    // Both strips used to be covered by the opaque selection at full range.
    // Read the actual frame so checking a stale or hidden property cannot pass.
    const QImage frame = window.grabWindow();
    QVERIFY(!frame.isNull());
    const auto centerColor = [&](QQuickItem *strip) {
      const QPointF center = strip->mapToScene(QPointF(strip->width() / 2, strip->height() / 2));
      const QPoint pixel(qRound(center.x() * frame.width() / window.width()),
                         qRound(center.y() * frame.height() / window.height()));
      return frame.rect().contains(pixel) ? frame.pixelColor(pixel).name() : QString{};
    };
    QCOMPARE(centerColor(band), color);
    QCOMPARE(centerColor(layerBand), base);
  };
  const auto checkMenu = [&](const QString &name, int count, int lastId, const QString &color) {
    auto *menu = rail->findChild<QObject *>(name);
    QVERIFY(menu);
    QTRY_COMPARE(menu->property("count").toInt(), count);
    QQuickItem *entry = nullptr;
    QVERIFY(QMetaObject::invokeMethod(menu, "itemAt", Q_RETURN_ARG(QQuickItem *, entry), Q_ARG(int, count - 1)));
    QVERIFY(entry);
    QCOMPARE(entry->property("extruderId").toInt(), lastId);
    auto *chip = namedVisualChild(entry, "filamentMenuSwatch");
    QVERIFY(chip);
    QCOMPARE(chip->property("color").value<QColor>().name(), color);
  };
  const QString first = "T1\nG1 X100 E20 F1200\nG1 X150 E20\n";
  loadPlate(0, first);
  QVERIFY(item("previewUsageHeading")->isVisible());
  checkRow(1, colors[1], "0.04 m", "0.1 g");
  QVERIFY(!item("previewUsageTool0"));
  checkBands(1, colors[1], colors[1]);
  const int firstPos = preview.toolChangePositionAt(0);
  const QString firstTime = timeRow->property("value").toString();
  checkMenu("previewAddFilamentMenu", 3, 2, colors[2]);
  loadPlate(1, "G1 X80 E40 F420\nG1 X95 E40\nT2\nG1 X100 E60\nG1 X150 E60\n");
  QVERIFY(preview.toolChangePositionAt(0) > firstPos);
  const int secondPos = preview.toolChangePositionAt(0);
  checkRow(0, colors[0], "0.08 m", "0.2 g");
  checkRow(2, colors[2], "0.12 m", "0.4 g");
  QVERIFY(timeRow->property("value").toString() != firstTime);
  QVERIFY(!item("previewUsageTool1"));
  checkBands(2, colors[2], colors[0]);

  // Use a real legend checkbox. Hiding tool 2 must not affect T0 or its totals.
  const auto findSwitch = [&](auto &&self, QQuickItem *parent) -> QQuickItem * {
    for (auto *control : parent->childItems()) {
      if (control->isVisible() && control->isEnabled() && control->property("checked").isValid()
          && control->width() > 0 && control->height() > 0
          && engine_->toScriptValue(parent->property("modelData")).property("extruderId").toInt() == 2)
        return control;
      if (auto *match = self(self, control))
        return match;
    }
    return nullptr;
  };
  const auto toolSwitch = [&] { return findSwitch(findSwitch, qobject_cast<QQuickItem *>(legend.get())); };
  QTRY_VERIFY(toolSwitch());
  QVERIFY(clickItemCenter(&window, toolSwitch()));
  QTRY_VERIFY(!preview.isExtruderVisible(2) && preview.isExtruderVisible(0));
  checkRow(2, colors[2], "0.12 m", "0.4 g");
  QVERIFY(project.setCurrentPlateIndex(0));
  QVERIFY(slice.activatePlateResult(0));
  QCOMPARE(preview.toolChangePositionAt(0), firstPos);
  checkBands(1, colors[1], colors[1]);
  checkRow(1, colors[1], "0.04 m", "0.1 g");
  QCOMPARE(timeRow->property("value").toString(), firstTime);
  QVERIFY(!item("previewUsageTool2"));
  QVERIFY(project.setCurrentPlateIndex(1));
  QVERIFY(slice.activatePlateResult(1));
  QCOMPARE(preview.toolChangePositionAt(0), secondPos);
  checkBands(2, colors[2], colors[0]);
  QTRY_VERIFY(toolSwitch() && toolSwitch()->property("checked").toBool());

  const QString newColor = "#ce8922";
  QVERIFY(config.setFilamentColourForSlot(2, newColor));
  checkMenu("previewAddFilamentMenu", 3, 2, newColor);
  checkMenu("previewEditFilamentMenu", 3, 2, newColor);
  checkRow(2, newColor, "0.12 m", "0.4 g");
  checkBands(2, newColor, colors[0]);
  const auto slotsBefore = config.filamentSlots();
  auto restored = slotsBefore;
  restored.mixedFlags = {"0", "1", "0"};
  config.restoreFilamentSlots(restored);
  checkMenu("previewAddFilamentMenu", 2, 2, newColor);
  checkMenu("previewEditFilamentMenu", 2, 2, newColor);
  restored.mixedFlags = {"0", "0", "1"};
  config.restoreFilamentSlots(restored);
  checkMenu("previewAddFilamentMenu", 2, 1, colors[1]);
  checkMenu("previewEditFilamentMenu", 2, 1, colors[1]);
  config.restoreFilamentSlots(slotsBefore);
  checkMenu("previewAddFilamentMenu", 3, 2, newColor);

  slice.clearPlateResults();
  QTRY_VERIFY(!item("previewMoveBand0") && !item("previewLayerBand0"));
  QVERIFY(!item("previewUsageHeading")->isVisible());
  QVERIFY(!timeRow->isVisible());
  QVERIFY(!item("previewUsageTool0") && !item("previewUsageTool2"));
  checkMenu("previewEditFilamentMenu", 3, 2, newColor);
  loadPlate(0, first);
  checkRow(1, colors[1], "0.04 m", "0.1 g");
  checkBands(1, colors[1], colors[1]);
  window.close();
  QVERIFY2(errors.isEmpty(), qPrintable(errors.join("; ")));
}

void QmlInteractiveUiTests::previewKeyboardRouting()
{
  const ScopedTestProfile profile;
  QVERIFY(profile.isValid());
  QStringList errors;
  QObject warningScope;
  connect(engine_, &QQmlEngine::warnings, &warningScope, [&](const QList<QQmlError> &warnings) {
    for (const auto &warning : warnings)
      errors.append(warning.toString());
  });
  // Keep this external preview and its persisted G-code window setting local.
  // Leave enough layers on both sides of the selection to observe a full x5 step.
  ProjectService project;
  SliceService slice(&project);
  PreviewViewModel preview(&project, &slice);
  QString code = QStringLiteral("T0\nG28\n");
  for (int layer = 0; layer < 10; ++layer) {
    code += QStringLiteral(";LAYER:%1\n;TYPE:Outer wall\nG1 X10 Y10 Z%2 F3000\n"
                           "G1 X20 Y10 E%3 F1800\nG1 X20 Y20 E%4\nG1 X10 Y20 E%5\n")
                .arg(layer).arg(0.2 * (layer + 1)).arg(layer * 3 + 1)
                .arg(layer * 3 + 2).arg(layer * 3 + 3);
  }
  const QString path = tempDir_->filePath(QStringLiteral("preview-keyboard.gcode"));
  QVERIFY(writeTextFile(path, code));
  QVERIFY(preview.loadGCodeForPreview(path));
  QCOMPARE(preview.layerCount(), 10);
  QVERIFY(preview.moveCount() > 10);
  preview.setShowGcodeWindow(false);

  QQuickWindow window;
  window.resize(1100, 760);
  QQmlComponent comp(engine_, QUrl(QStringLiteral("qrc:/qml/OWzx/pages/PreviewPage.qml")));
  std::unique_ptr<QObject> page(comp.createWithInitialProperties({
      {"previewVm", QVariant::fromValue<QObject *>(&preview)},
      {"editorVm", vmProp("editorViewModel")}, {"configVm", vmProp("configViewModel")}}));
  auto *pageItem = qobject_cast<QQuickItem *>(page.get());
  QVERIFY2(pageItem, qPrintable(comp.errorString()));
  pageItem->setParentItem(window.contentItem());
  pageItem->setSize(window.size());
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));
  QTRY_COMPARE(window.activeFocusItem(), pageItem);
  QVERIFY(pageItem->property("hasPreviewData").toBool());
  const auto press = [&](Qt::Key key, Qt::KeyboardModifiers mods = Qt::NoModifier) {
    QTest::keyClick(&window, key, mods);
    QCoreApplication::processEvents();
  };

  // Shortcuts.cpp PREVIEW + GLCanvas3D::step_slider: modifiers take five steps.
  preview.setCurrentMove(10);
  press(Qt::Key_Left);
  QCOMPARE(preview.currentMove(), 9);
  press(Qt::Key_Right);
  QCOMPARE(preview.currentMove(), 10);
  press(Qt::Key_Left, Qt::ShiftModifier);
  QCOMPARE(preview.currentMove(), 5);
  press(Qt::Key_Right, Qt::ControlModifier);
  QCOMPARE(preview.currentMove(), 10);

  preview.setLayerRange(5, 7);
  press(Qt::Key_Up);
  QCOMPARE(preview.currentLayerMin(), 6);
  QCOMPARE(preview.currentLayerMax(), 8);
  press(Qt::Key_Down, Qt::ShiftModifier);
  QCOMPARE(preview.currentLayerMin(), 1);
  QCOMPARE(preview.currentLayerMax(), 3);

  preview.setLayerRange(0, preview.layerCount() - 1);
  press(Qt::Key_Home);
  QCOMPARE(preview.currentMove(), 0);
  press(Qt::Key_End);
  QCOMPARE(preview.currentMove(), preview.moveCount());

  // Unbound keys must leave both sliders, playback and view options untouched.
  preview.setCurrentMove(10);
  QSignalSpy cursor(&preview, &PreviewViewModel::cursorChanged);
  QSignalSpy layers(&preview, &PreviewViewModel::layerRangeChanged);
  QSignalSpy playback(&preview, &PreviewViewModel::playbackChanged);
  QSignalSpy options(&preview, &PreviewViewModel::viewOptionsChanged);
  press(Qt::Key_PageUp);
  press(Qt::Key_PageDown);
  press(Qt::Key_Space);
  QVERIFY(cursor.isEmpty() && layers.isEmpty() && playback.isEmpty() && options.isEmpty());

  // Plain toggles are non-repeatable. Auto-repeat is consumed, modified L ignored.
  QVERIFY(!preview.singleLayer());
  press(Qt::Key_L);
  QVERIFY(preview.singleLayer());
  layers.clear();
  QKeyEvent repeatEvent(QEvent::KeyPress, int(Qt::Key_L), Qt::NoModifier, QString(), true);
  repeatEvent.ignore();
  QGuiApplication::sendEvent(window.activeFocusItem(), &repeatEvent);
  QVERIFY(repeatEvent.isAccepted());
  press(Qt::Key_L, Qt::ShiftModifier);
  QVERIFY(layers.isEmpty() && preview.singleLayer());
  press(Qt::Key_C);
  QVERIFY(preview.showGcodeWindow());
  QCOMPARE(options.count(), 1);

  // Leave room to step: a cursor already at the end would mask a leaked key.
  press(Qt::Key_Home);
  const int first = preview.currentMove();
  QVERIFY(first < preview.moveWindowEnd());
  cursor.clear();
  press(Qt::Key_G, Qt::ShiftModifier);
  QTRY_VERIFY(window.activeFocusItem() && window.activeFocusItem() != pageItem);
  press(Qt::Key_Right);
  QVERIFY(cursor.isEmpty());
  QCOMPARE(preview.currentMove(), first);
  press(Qt::Key_Escape);
  QTRY_COMPARE(window.activeFocusItem(), pageItem);
  press(Qt::Key_Right);
  QCOMPARE(preview.currentMove(), first + 1);

  preview.setSingleLayer(false);
  preview.setLayerRange(0, preview.layerCount() - 1);
  auto *range = namedVisualChild(pageItem, QStringLiteral("previewLayerRangeSlider"));
  QVERIFY(range && range->isVisible());
  auto *rangeAccessible = QAccessible::queryAccessibleInterface(range);
  QVERIFY(rangeAccessible);
  auto *rangeValue = rangeAccessible->valueInterface();
  QVERIFY(rangeValue);
  rangeValue->setCurrentValue(4);
  QTRY_COMPARE(preview.currentLayerMax(), 4);
  QCOMPARE(preview.currentLayerMin(), 0);
  range->forceActiveFocus();
  press(Qt::Key_Up);
  QCOMPARE(preview.currentLayerMax(), 5);

  preview.setTopLayerOnly(false);
  auto *move = namedVisualChild(pageItem, QStringLiteral("previewMoveSlider"));
  QVERIFY(move && move->isVisible());
  auto *moveAccessible = QAccessible::queryAccessibleInterface(move);
  QVERIFY(moveAccessible);
  auto *moveValue = moveAccessible->valueInterface();
  QVERIFY(moveValue);
  const int last = preview.moveWindowEnd();
  QVERIFY(last > preview.moveWindowStart() + 3);
  moveValue->setCurrentValue(last - 3);
  QTRY_COMPARE(preview.currentMove(), last - 3);
  auto *play = namedVisualChild(pageItem, QStringLiteral("previewPlayPauseButton"));
  QVERIFY(play && clickItemCenter(&window, play));
  QTRY_VERIFY(preview.currentMove() > last - 3);

  window.close();
  page.reset();
  QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
}

void QmlInteractiveUiTests::speedDialSpaceRouting()
{
  // Pin SpeedDial (Shortcuts.cpp GLOBAL {Space}; MainFrame.cpp:916):
  // opens the action search from any page unless enable_speed_dial is off
  // or the focused window keeps Space for itself (focus_keeps_space:
  // buttons/combos/text controls keep it; canvases/panels/Notebook fall
  // through). OWzx surfaces the action list as the command palette.
  //
  // Key delivery note: QQuickShortcut matching runs on the platform-event
  // path (QWindowPrivate::deliverKeyEvent); QTest::keyPress synthetic
  // events reach item Keys handlers (previewKeyboardRouting) but never
  // activate QQuickShortcut under the offscreen platform (verified
  // 2026-12-08: press/click/sendEvent all leave every window shortcut
  // inert while item handlers fire). So this slot asserts the real
  // shortcut objects' sequences/enabled gates per focus scenario and
  // drives their activated signal -- sequence registration, gate
  // bindings and the handler (incl. the live enable_speed_dial read)
  // are the product behavior under test; matching itself is framework.
  const int previousRoots = engine_->rootObjects().size();
  engine_->loadFromModule(QStringLiteral("OWzx"), QStringLiteral("Main"));
  QCoreApplication::processEvents();
  QTest::qWait(400);
  QCoreApplication::processEvents();
  QCOMPARE(engine_->rootObjects().size(), previousRoots + 1);
  auto *window = qobject_cast<QQuickWindow *>(engine_->rootObjects().constLast());
  QVERIFY(window != nullptr);
  const auto closeShortcutWindow = qScopeGuard([&] {
    window->hide();
    window->deleteLater();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  });
  window->show();
  QTest::qWaitForWindowExposed(window);
  QCoreApplication::processEvents();
  QTest::qWait(300);
  QCoreApplication::processEvents();

  QObject *palette = window->findChild<QObject *>(QStringLiteral("commandPalette"));
  QVERIFY2(palette != nullptr, "command palette must exist in the main window");
  const auto paletteVisible = [&]() { return palette->property("visible").toBool(); };
  const auto closePalette = [&]() {
    QMetaObject::invokeMethod(palette, "close");
    QCoreApplication::processEvents();
  };
  const auto shortcutFor = [&](const QString &sequence) -> QObject * {
    const QList<QObject *> all =
        window->findChildren<QObject *>(QString(), Qt::FindChildrenRecursively);
    for (QObject *o : all)
    {
      if (std::strstr(o->metaObject()->className(), "Shortcut") == nullptr)
        continue;
      if (o->property("sequence").toString() == sequence)
        return o;
    }
    return nullptr;
  };
  QObject *spaceShortcut = shortcutFor(QStringLiteral("Space"));
  QObject *paletteShortcut = shortcutFor(QStringLiteral("Ctrl+Shift+P"));
  QVERIFY2(spaceShortcut != nullptr, "Space SpeedDial shortcut must be registered");
  QVERIFY2(paletteShortcut != nullptr, "Ctrl+Shift+P shortcut must be registered");
  QVERIFY2(!paletteShortcut->property("autoRepeat").toBool(),
           "palette chords must be non-repeatable (pin SHORTCUT semantics)");
  const auto spaceEnabled = [&]() { return spaceShortcut->property("enabled").toBool(); };
  const auto fireSpace = [&]() {
    QVERIFY(QMetaObject::invokeMethod(spaceShortcut, "activated"));
    QCoreApplication::processEvents();
  };

  const int tpPreview = backend_->property("tpPreview").toInt();
  const int tpPrepare = backend_->property("tp3DEditor").toInt();
  const auto selectTab = [&](int tab) {
    backend_->requestSelectTab(tab);
    QTRY_COMPARE_WITH_TIMEOUT(backend_->property("currentPage").toInt(), tab, 8000);
    QCoreApplication::processEvents();
    QTest::qWait(150);
    QCoreApplication::processEvents();
  };

  // Preview page, canvas focus: fall-through gate open, activation opens
  // the palette (and does not toggle preview playback -- PreviewPage has
  // no Space binding at the pin).
  selectTab(tpPreview);
  QVERIFY2(spaceEnabled(), "Space shortcut must be enabled with canvas focus on Preview");
  fireSpace();
  QVERIFY2(paletteVisible(), "Space activation on Preview must open the command palette");
  closePalette();
  QVERIFY(!paletteVisible());

  // Prepare page: same fall-through (pre-existing U7 behavior).
  selectTab(tpPrepare);
  QVERIFY2(spaceEnabled(), "Space shortcut must be enabled with canvas focus on Prepare");
  fireSpace();
  QVERIFY2(paletteVisible(), "Space activation on Prepare must open the command palette");
  closePalette();

  // Disabled preference (pin reads it live per activation): the shortcut
  // stays enabled but the handler stands down; re-enabling restores it.
  QObject *appSettings = engine_->singletonInstance<QObject *>("OWzx", "AppSettings");
  QVERIFY2(appSettings != nullptr, "AppSettings singleton must exist");
  QMetaObject::invokeMethod(appSettings, "setValue", Q_ARG(QString, QStringLiteral("enable_speed_dial")),
                            Q_ARG(QVariant, QVariant(false)));
  QMetaObject::invokeMethod(appSettings, "sync");
  selectTab(tpPreview);
  fireSpace();
  QVERIFY2(!paletteVisible(), "enable_speed_dial=false must suppress the palette");
  QMetaObject::invokeMethod(appSettings, "setValue", Q_ARG(QString, QStringLiteral("enable_speed_dial")),
                            Q_ARG(QVariant, QVariant(true)));
  QMetaObject::invokeMethod(appSettings, "sync");
  fireSpace();
  QVERIFY2(paletteVisible(), "palette must open again once enable_speed_dial is back on");
  closePalette();
  QVERIFY(!paletteVisible());

  // Text-field focus keeps Space: open the palette, focus its search
  // field -- the shortcut gate (textEditHoldFocus / popupHoldsFocus)
  // disables the Space chord while typing.
  fireSpace();
  QVERIFY2(paletteVisible(), "precondition: palette open for text-focus leg");
  QQuickItem *searchField = nullptr;
  const QList<QQuickItem *> paletteItems =
      palette->findChildren<QQuickItem *>(QString(), Qt::FindChildrenRecursively);
  for (QQuickItem *it : paletteItems)
  {
    if (std::strstr(it->metaObject()->className(), "TextField") != nullptr
        && it->property("text").isValid())
    {
      searchField = it;
      break;
    }
  }
  QVERIFY2(searchField != nullptr, "command palette search field not found");
  searchField->forceActiveFocus();
  QCoreApplication::processEvents();
  QVERIFY2(!spaceEnabled(), "Space chord must stand down while a text field holds focus");
  auto *emptyHint = palette->findChild<QQuickItem *>(QStringLiteral("commandPaletteEmptyHint"));
  QVERIFY(emptyHint);
  QVERIFY(!emptyHint->isVisible());
  for (int i = 0; i < 12; ++i)
    QTest::keyClick(window, Qt::Key_Z);
  QTRY_VERIFY(emptyHint->isVisible() && emptyHint->height() > 0);
  QTest::keyClick(window, Qt::Key_Return);
  QVERIFY(paletteVisible());
  QTest::keyClick(window, Qt::Key_Escape);
  QVERIFY(!paletteVisible());
  fireSpace();
  QVERIFY(paletteVisible());
  QCOMPARE(searchField->property("text").toString(), QString());
  QVERIFY(!emptyHint->isVisible());
  closePalette();

  // Control focus keeps Space (button activation): with a visible button
  // focused, activeFocusControl is non-null and the chord disables.
  selectTab(tpPreview);
  QQuickItem *button = nullptr;
  const QList<QQuickItem *> allItems =
      window->findChildren<QQuickItem *>(QString(), Qt::FindChildrenRecursively);
  for (QQuickItem *it : allItems)
  {
    if (!it->isVisible() || it->width() <= 0.0)
      continue;
    bool isControl = false;
    for (const QMetaObject *mo = it->metaObject(); mo && !isControl; mo = mo->superClass())
      isControl = std::strcmp(mo->className(), "QQuickControl") == 0;
    if (isControl)
    {
      button = it;
      break;
    }
  }
  QVERIFY2(button != nullptr, "no visible button found to take focus");
  // Not every Control accepts keyboard focus; walk candidates until one
  // actually takes active focus (that's the state activeFocusControl sees).
  for (QQuickItem *it : allItems)
  {
    if (!it->isVisible() || it->width() <= 0.0)
      continue;
    // A real button-like control: ApplicationWindow.activeFocusControl
    // only surfaces QQC2 Controls in the page tree (a bare QQuickControl
    // wrapper does not count), so require that signal after focusing.
    if (std::strstr(it->metaObject()->className(), "Button") == nullptr)
      continue;
    it->forceActiveFocus();
    QCoreApplication::processEvents();
    if (window->property("activeFocusControl").value<QObject *>() != nullptr)
    {
      button = it;
      break;
    }
  }
  QVERIFY2(window->activeFocusItem() == button,
           "no visible control accepted keyboard focus");
  QVERIFY2(!spaceEnabled(),
           "Space chord must stand down while a button/control holds focus");
  QVERIFY2(!paletteVisible(), "palette must stay closed under control focus");

}


void QmlInteractiveUiTests::objectLayerRangeEditing()
{
  // Pin contract (GUI_ObjectLayers.cpp): LayerRangeEditor is a numeric
  // text editor per bound (NOT a drag widget -- the tracker wording is
  // corrected accordingly). Min-Z edits clamp the new max to min+0.5 when
  // pushed past it; max-Z edits below min are rejected; same-value edits
  // are no-ops; unparseable/negative input reverts (Invalid numeric.).
  // +/- row buttons add/remove ranges; edits preserve all per-range overrides.
  // Drive the real dialog with real pointer/key events.
  ProjectService project;
  SliceService slice(&project);
  UndoRedoManager undo;
  EditorViewModel editor(&project, &slice);
  editor.setUndoRedoManager(&undo);
  QVERIFY(project.addPrimitiveToPlate(0) >= 0);
  QVERIFY(editor.addObjectLayerRange(0, 0.0, 10.0));
  QVERIFY(editor.setLayerRangeValue(0, 0, QStringLiteral("layer_height"), QStringLiteral("0.12")));
  QVERIFY(editor.setLayerRangeValue(0, 0, QStringLiteral("wall_loops"), QStringLiteral("4")));

  // Hosted the production way: PreparePage owns the dialog instance and
  // binds editorVm/objectIndex from selection (PreparePage.qml:170).
  QQmlComponent comp(engine_, QUrl(QStringLiteral("qrc:/qml/OWzx/pages/PreparePage.qml")));
  QVERIFY2(!comp.isError(), qPrintable(comp.errorString()));

  QQuickWindow *win = new QQuickWindow;
  win->resize(1200, 800);
  std::unique_ptr<QObject> obj(comp.createWithInitialProperties(
      QVariantMap{{"editorVm", QVariant::fromValue<QObject *>(&editor)},
                  {"configVm", vmProp("configViewModel")}}));
  QVERIFY2(obj, qPrintable(comp.errorString()));
  auto *page = qobject_cast<QQuickItem *>(obj.get());
  QVERIFY(page != nullptr);
  page->setParentItem(win->contentItem());
  obj->setParent(win);
  obj.release();
  page->setWidth(1200);
  page->setHeight(800);
  win->show();
  QTest::qWaitForWindowExposed(win);
  QCoreApplication::processEvents();
  QTest::qWait(250);
  QCoreApplication::processEvents();

  QObject *dialog = nullptr;
  const QList<QObject *> allObjs =
      page->findChildren<QObject *>(QString(), Qt::FindChildrenRecursively);
  for (QObject *child : allObjs)
    if (std::strstr(child->metaObject()->className(), "ObjectLayersDialog") != nullptr)
      dialog = child;
  QVERIFY2(dialog != nullptr, "ObjectLayersDialog instance not found in PreparePage");
  editor.selectObject(0);
  QCoreApplication::processEvents();
  QVERIFY(QMetaObject::invokeMethod(dialog, "open"));
  QCoreApplication::processEvents();
  QTest::qWait(250);
  QCoreApplication::processEvents();
  // Force a render/layout pass so ListView delegates and their layout
  // children are created (offscreen polish is otherwise lazy).
  for (int pump = 0; pump < 12; ++pump)
  {
    (void)win->grabWindow();
    QCoreApplication::processEvents();
    QTest::qWait(60);
  }

  // ListView delegates are parented by item, not by QObject ownership, so
  // collect via the item tree (dialog contentItem -> childItems recursive).
  const auto allItems = [&]() {
    QList<QQuickItem *> out;
    auto *content = dialog->property("contentItem").value<QQuickItem *>();
    if (!content)
      return out;
    const std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
      out.append(item);
      for (QQuickItem *child : item->childItems())
        walk(child);
    };
    walk(content);
    return out;
  };
  const auto textFields = [&]() {
    QList<QQuickItem *> fields;
    const QList<QQuickItem *> all = allItems();
    for (QQuickItem *it : all)
      if (std::strstr(it->metaObject()->className(), "TextField") != nullptr && it->isVisible())
        fields.append(it);
    std::sort(fields.begin(), fields.end(), [](QQuickItem *a, QQuickItem *b) {
      const QPointF pa = a->mapToScene(QPointF(0, 0));
      const QPointF pb = b->mapToScene(QPointF(0, 0));
      if (std::abs(pa.y() - pb.y()) > 4.0)
        return pa.y() < pb.y();
      return pa.x() < pb.x();
    });
    return fields;
  };
  const auto clickCenter = [&](QQuickItem *item) {
    const QPointF c = item->mapToScene(QPointF(item->width() * 0.5, item->height() * 0.5));
    QTest::mouseClick(win, Qt::LeftButton, Qt::NoModifier, c.toPoint());
    QCoreApplication::processEvents();
  };
  const auto setFieldText = [&](QQuickItem *field, const QString &text) {
    clickCenter(field);
    QTest::keyPress(win, Qt::Key_A, Qt::ControlModifier);
    QTest::keyRelease(win, Qt::Key_A, Qt::ControlModifier);
    for (const QChar ch : text)
      QTest::keyClick(win, Qt::Key(int(ch.toUpper().unicode())));
    QTest::keyPress(win, Qt::Key_Return);
    QTest::keyRelease(win, Qt::Key_Return);
    QCoreApplication::processEvents();
    QTest::qWait(80);
    QCoreApplication::processEvents();
  };
  const auto ranges = [&]() { return project.objectLayerRanges(0); };
  auto fields = textFields();
  QCOMPARE(fields.size(), 5); // row min,max + add-row min,max,lh
  QCOMPARE(fields.at(0)->property("text").toString(), QStringLiteral("0"));
  QCOMPARE(fields.at(1)->property("text").toString(), QStringLiteral("10"));

  // Min-Z edit commits and carries the layer_height override across.
  setFieldText(fields.at(0), QStringLiteral("2"));
  QCOMPARE(ranges().size(), 1);
  QVERIFY(qFuzzyCompare(ranges().at(0).minZ, 2.0));
  QVERIFY(qFuzzyCompare(ranges().at(0).maxZ, 10.0));
  QCOMPARE(ranges().at(0).overrides.value(QStringLiteral("layer_height")).toString(),
           QStringLiteral("0.12"));
  QCOMPARE(ranges().at(0).overrides.value(QStringLiteral("wall_loops")).toString(),
           QStringLiteral("4"));

  // Min pushed past max: new max clamps to min + 0.5 (pin rule).
  fields = textFields();
  setFieldText(fields.at(0), QStringLiteral("12"));
  QCOMPARE(ranges().size(), 1);
  QVERIFY(qFuzzyCompare(ranges().at(0).minZ, 12.0));
  QVERIFY(qFuzzyCompare(ranges().at(0).maxZ, 12.5));

  // Same-value edit is a no-op (epsilon guard): range unchanged.
  fields = textFields();
  setFieldText(fields.at(0), QStringLiteral("12"));
  QCOMPARE(ranges().size(), 1);
  QVERIFY(qFuzzyCompare(ranges().at(0).minZ, 12.0));

  // Max-Z pulled below min: rejected, field reverts, model unchanged.
  fields = textFields();
  setFieldText(fields.at(1), QStringLiteral("5"));
  QCOMPARE(ranges().size(), 1);
  QVERIFY(qFuzzyCompare(ranges().at(0).maxZ, 12.5));
  QCOMPARE(textFields().at(1)->property("text").toString(), QStringLiteral("12.5"));

  // Invalid numeric: reverts and reports (inline hint, upstream modal text).
  fields = textFields();
  setFieldText(fields.at(1), QStringLiteral("abc"));
  QVERIFY(qFuzzyCompare(ranges().at(0).maxZ, 12.5));
  QCOMPARE(textFields().at(1)->property("text").toString(), QStringLiteral("12.5"));
  bool hintShown = false;
  for (QQuickItem *it : allItems())
  {
    const QString t = it->property("text").toString();
    if (it->isVisible() && (t.contains(QStringLiteral("Invalid numeric"))
                            || t.contains(QStringLiteral("数值无效"))))
      hintShown = true;
  }
  QVERIFY2(hintShown, "invalid numeric input must surface the Invalid numeric. hint");

  // '+' row button inserts [maxZ, maxZ+2] after the current range;
  // fields refresh to three visible rows (2 ranges + add row).
  auto iconButtons = [&]() {
    QList<QQuickItem *> btns;
    const QList<QQuickItem *> all = allItems();
    for (QQuickItem *it : all)
      if (std::strstr(it->metaObject()->className(), "IconButton") != nullptr && it->isVisible())
        btns.append(it);
    std::sort(btns.begin(), btns.end(), [](QQuickItem *a, QQuickItem *b) {
      const QPointF pa = a->mapToScene(QPointF(0, 0));
      const QPointF pb = b->mapToScene(QPointF(0, 0));
      if (std::abs(pa.y() - pb.y()) > 4.0)
        return pa.y() < pb.y();
      return pa.x() < pb.x();
    });
    return btns;
  };
  auto btns = iconButtons();
  QVERIFY(btns.size() >= 2);
  clickCenter(btns.at(1)); // '+' (delete is first by x)
  QCoreApplication::processEvents();
  QCOMPARE(ranges().size(), 2);
  bool sawInserted = false;
  for (const ObjectLayerRange &r : ranges())
    if (qFuzzyCompare(r.minZ, 12.5) && qFuzzyCompare(r.maxZ, 14.5))
      sawInserted = true;
  QVERIFY2(sawInserted, "'+' must insert [maxZ, maxZ+2] after the current range");

  // Add-row inputs: typed bounds + layer height commit on the Add button.
  fields = textFields();
  QVERIFY(fields.size() >= 5);
  const int base = fields.size() - 3;
  setFieldText(fields.at(base), QStringLiteral("20"));
  // setFieldText presses Enter (editingFinished on an uncommitted add row
  // is a no-op for the dialog); fields list may refresh -- reacquire.
  fields = textFields();
  setFieldText(fields.at(fields.size() - 2), QStringLiteral("22"));
  fields = textFields();
  setFieldText(fields.at(fields.size() - 1), QStringLiteral("0.3"));
  QQuickItem *addButton = nullptr;
  const QList<QQuickItem *> all2 = allItems();
  for (QQuickItem *it : all2)
  {
    if (std::strstr(it->metaObject()->className(), "Button") != nullptr && it->isVisible()
        && it->property("text").toString() == QStringLiteral("添加"))
      addButton = it;
  }
  QVERIFY2(addButton != nullptr, "add-row button not found");
  clickCenter(addButton);
  QCoreApplication::processEvents();
  QCOMPARE(ranges().size(), 3);
  bool sawAdded = false;
  for (const ObjectLayerRange &r : ranges())
  {
    if (qFuzzyCompare(r.minZ, 20.0) && qFuzzyCompare(r.maxZ, 22.0))
    {
      sawAdded = true;
      QCOMPARE(r.overrides.value(QStringLiteral("layer_height")).toString(), QStringLiteral("0.3"));
    }
  }
  QVERIFY2(sawAdded, "add row must create [20,22] with layer_height 0.3");

  // Edit the first row after adding lower rows. Sorting must not move
  // either override onto the last range, even during undo and redo.
  const auto beforeEdit = ranges();
  QCOMPARE(beforeEdit.first().overrides.value("layer_height").toString(), QStringLiteral("0.12"));
  QCOMPARE(beforeEdit.first().overrides.value("wall_loops").toString(), QStringLiteral("4"));
  const auto checkRanges = [&](double firstMin) {
    const auto current = ranges();
    QCOMPARE(current.size(), beforeEdit.size());
    for (int i = 0; i < current.size(); ++i) {
      QCOMPARE(current.at(i).minZ, i == 0 ? firstMin : beforeEdit.at(i).minZ);
      QCOMPARE(current.at(i).maxZ, beforeEdit.at(i).maxZ);
      QCOMPARE(current.at(i).overrides, beforeEdit.at(i).overrides);
    }
  };
  QTRY_COMPARE(textFields().size(), 9);
  const int beforeIndex = undo.stack()->index();
  setFieldText(textFields().first(), QStringLiteral("1.2oops"));
  checkRanges(12.0);
  QCOMPARE(undo.stack()->index(), beforeIndex);
  QCOMPARE(textFields().first()->property("text").toString(), QStringLiteral("12"));
  setFieldText(textFields().first(), QStringLiteral("11"));
  checkRanges(11.0);
  QCOMPARE(undo.stack()->index(), beforeIndex + 1);
  editor.undo();
  checkRanges(12.0);
  editor.redo();
  checkRanges(11.0);

  // A second + splits the adjacent row rather than replacing it.
  QVERIFY(editor.setLayerRangeValue(0, 1, "wall_loops", 5));
  clickCenter(iconButtons().at(1));
  QTRY_COMPARE(ranges().size(), 4);
  QCOMPARE(ranges().at(1).maxZ, 13.5);
  QCOMPARE(ranges().at(2).minZ, 13.5);
  QCOMPARE(ranges().at(2).overrides.value("wall_loops").toInt(), 5);
  QVERIFY(ranges().at(1).overrides.value("layer_height").toDouble() > 0.);
  editor.undo();
  QCOMPARE(ranges().size(), 3);
  QVERIFY(editor.addObjectLayerRangeAfter(0, 1));
  QCOMPARE(ranges().at(2).minZ, 14.5);
  QCOMPARE(ranges().at(2).maxZ, 20.);
  editor.undo();

  // Overlapping add is trimmed by the Backend (no overlapping ranges).
  QVERIFY(editor.addObjectLayerRange(0, 21.0, 21.5));
  {
    double prevEnd = -1.0;
    for (const ObjectLayerRange &r : ranges())
    {
      QVERIFY2(r.minZ >= prevEnd && r.minZ < r.maxZ, "ranges must stay disjoint and non-empty");
      prevEnd = r.maxZ;
    }
  }

  // Insert before the first row. Its height must not reach the sorted tail.
  fields = textFields();
  setFieldText(fields.at(fields.size() - 3), QStringLiteral("1"));
  setFieldText(fields.at(fields.size() - 2), QStringLiteral("3"));
  setFieldText(fields.last(), QStringLiteral("0.18"));
  const auto tailOverrides = ranges().last().overrides;
  const int beforeInsert = ranges().size();
  clickCenter(addButton);
  QTRY_COMPARE(ranges().size(), beforeInsert + 1);
  QCOMPARE(ranges().first().overrides.value("layer_height").toDouble(), .18);
  QCOMPARE(ranges().last().overrides, tailOverrides);

  // Delete button removes its row's range.
  btns = iconButtons();
  QVERIFY(btns.size() >= 2);
  const int beforeDelete = ranges().size();
  clickCenter(btns.at(0)); // 'x' delete on first row
  QCoreApplication::processEvents();
  QCOMPARE(ranges().size(), beforeDelete - 1);

  // Persistence: ranges + overrides survive save/reopen.
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString savedPath = tempDir.filePath(QStringLiteral("layers.3mf"));
  QVERIFY(project.saveProject(savedPath));
  ProjectService reopened;
  QSignalSpy loadSpy(&reopened, &ProjectService::loadFinished);
  QVERIFY(reopened.loadFile(savedPath));
  QTRY_COMPARE_WITH_TIMEOUT(loadSpy.count(), 1, 30000);
  QVERIFY2(loadSpy.last().at(0).toBool(), qPrintable(reopened.lastError()));
  const QList<ObjectLayerRange> back = reopened.objectLayerRanges(0);
  QCOMPARE(back.size(), ranges().size());
  for (int i = 0; i < back.size(); ++i)
  {
    QVERIFY(qFuzzyCompare(back.at(i).minZ, ranges().at(i).minZ));
    QVERIFY(qFuzzyCompare(back.at(i).maxZ, ranges().at(i).maxZ));
    QCOMPARE(back.at(i).overrides, ranges().at(i).overrides);
  }

  QMetaObject::invokeMethod(dialog, "close");
  win->hide();
  win->deleteLater();
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}



// Drive the real PrepareCutPanels surface: mode chips, groove/connector row
// gating, the mode lock with placed pins, and the unified execute entry.
void QmlInteractiveUiTests::cutPanelUnifiedExecuteAndGating()
{
  const char *harness = R"QML(
    import QtQuick
    import OWzx
    Item {
        id: root
        required property QtObject editorVm
        property QtObject viewportMock: QtObject { property int gizmoMode: 5 }
        width: 900; height: 640
        PrepareCutPanels {
            anchors.fill: parent
            editorVm: root.editorVm
            viewport3d: root.viewportMock
            gizmoPanelTopOffset: 0
        }
    }
  )QML";

  ProjectService project;
  SliceService slice(&project);
  EditorViewModel editor(&project, &slice);
  QVERIFY(project.addPrimitiveToPlate(0) >= 0);
  editor.rebuildAndNotify();
  editor.selectObject(0);

  QQmlComponent comp(engine_);
  comp.setData(QByteArray(harness), QUrl(QStringLiteral("qrc:/qml/OWzx/panels/prepare/CutPanelHarness.qml")));
  QVERIFY2(!comp.isError(), qPrintable(comp.errorString()));
  QQuickWindow win;
  win.resize(900, 640);
  std::unique_ptr<QObject> obj(comp.createWithInitialProperties(
      QVariantMap{{"editorVm", QVariant::fromValue<QObject *>(&editor)}}));
  QVERIFY2(obj, qPrintable(comp.errorString()));
  auto *page = qobject_cast<QQuickItem *>(obj.get());
  QVERIFY(page != nullptr);
  page->setParentItem(win.contentItem());
  obj->setParent(&win);
  obj.release();
  win.show();
  QTest::qWaitForWindowExposed(&win);
  QCoreApplication::processEvents();
  for (int pump = 0; pump < 8; ++pump) {
    (void)win.grabWindow();
    QCoreApplication::processEvents();
    QTest::qWait(50);
  }

  const auto allItems = [&]() {
    QList<QQuickItem *> out;
    const std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
      out.append(item);
      for (QQuickItem *child : item->childItems())
        walk(child);
    };
    walk(page);
    return out;
  };
  const auto visibleTexts = [&]() {
    QStringList texts;
    for (QQuickItem *it : allItems())
      if (it->isVisible() && std::strstr(it->metaObject()->className(), "Text") != nullptr)
        texts << it->property("text").toString();
    return texts;
  };
  const auto findButton = [&](const QString &text) -> QQuickItem * {
    for (QQuickItem *it : allItems())
      if (it->isVisible() && it->property("text").toString() == text
          && std::strstr(it->metaObject()->className(), "Button") != nullptr)
        return it;
    return nullptr;
  };
  const auto clickCenter = [&](QQuickItem *item) {
    const QPointF c = item->mapToScene(QPointF(item->width() * 0.5, item->height() * 0.5));
    QTest::mouseClick(&win, Qt::LeftButton, Qt::NoModifier, c.toPoint());
    QCoreApplication::processEvents();
  };

  // Planar mode, no pins: connector rows hidden, groove rows hidden, the pin
  // switch row visible.
  QCOMPARE(editor.cutMode(), 0);
  QVERIFY(!visibleTexts().contains(QStringLiteral("\u69fd\u6df1:")));      // groove depth label
  QVERIFY(!visibleTexts().contains(QStringLiteral("\u7c7b\u578b:")));      // connector type label

  // Groove mode: groove rows appear, connector rows stay hidden.
  QQuickItem *grooveChip = findButton(QStringLiteral("\u820c\u69fd\u6a21\u5f0f")); // groove mode chip
  QVERIFY2(grooveChip != nullptr, "groove mode chip must be visible in planar mode");
  clickCenter(grooveChip);
  QCOMPARE(editor.cutMode(), 1);
  QVERIFY(visibleTexts().contains(QStringLiteral("\u69fd\u6df1:")));      // groove depth label
  QVERIFY(visibleTexts().contains(QStringLiteral("\u69fd\u5bbd:")));      // groove width label
  QVERIFY(visibleTexts().contains(QStringLiteral("\u7ffc\u89d2:")));      // groove flaps angle label
  QVERIFY(!visibleTexts().contains(QStringLiteral("\u7c7b\u578b:")));     // connector type label

  // Execute the groove cut through the unified entry.
  editor.setGrooveDepth(2.0f);
  editor.setGrooveWidth(2.0f);
  editor.setGrooveFlapsAngle(60.0f);
  QVERIFY(editor.canPerformCut());
  QQuickItem *execute = findButton(QStringLiteral("\u6267\u884c\u5207\u5272")); // execute chip
  QVERIFY2(execute != nullptr, "execute button must be visible");
  QVERIFY(execute->isEnabled());
  clickCenter(execute);
  QCOMPARE(project.modelCount(), 2);

  // Phase 2: planar mode with connector pins. A fresh harness/project keeps
  // the piece-selection side effects of the cut out of the picture.
  ProjectService project2;
  SliceService slice2(&project2);
  EditorViewModel editor2(&project2, &slice2);
  UndoRedoManager undo2;
  editor2.setUndoRedoManager(&undo2);
  QVERIFY(project2.addPrimitiveToPlate(0) >= 0);
  editor2.rebuildAndNotify();
  editor2.selectObject(0);
  editor2.setAdvCutConnectors(true);

  QQmlComponent comp2(engine_);
  comp2.setData(QByteArray(harness), QUrl(QStringLiteral("qrc:/qml/OWzx/panels/prepare/CutPanelHarness.qml")));
  QVERIFY2(!comp2.isError(), qPrintable(comp2.errorString()));
  QQuickWindow win2;
  win2.resize(900, 640);
  std::unique_ptr<QObject> obj2(comp2.createWithInitialProperties(
      QVariantMap{{"editorVm", QVariant::fromValue<QObject *>(&editor2)}}));
  QVERIFY2(obj2, qPrintable(comp2.errorString()));
  auto *page2 = qobject_cast<QQuickItem *>(obj2.get());
  QVERIFY(page2 != nullptr);
  page2->setParentItem(win2.contentItem());
  obj2->setParent(&win2);
  obj2.release();
  win2.show();
  QTest::qWaitForWindowExposed(&win2);
  QCoreApplication::processEvents();
  for (int pump = 0; pump < 8; ++pump) {
    (void)win2.grabWindow();
    QCoreApplication::processEvents();
    QTest::qWait(50);
  }
  const auto allItems2 = [&]() {
    QList<QQuickItem *> out;
    const std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
      out.append(item);
      for (QQuickItem *child : item->childItems())
        walk(child);
    };
    walk(page2);
    return out;
  };
  const auto visibleTexts2 = [&]() {
    QStringList texts;
    for (QQuickItem *it : allItems2())
      if (it->isVisible() && std::strstr(it->metaObject()->className(), "Text") != nullptr)
        texts << it->property("text").toString();
    return texts;
  };
  const auto findButton2 = [&](const QString &text) -> QQuickItem * {
    for (QQuickItem *it : allItems2())
      if (it->isVisible() && it->property("text").toString() == text
          && std::strstr(it->metaObject()->className(), "Button") != nullptr)
        return it;
    return nullptr;
  };
  const auto clickCenter2 = [&](QQuickItem *item) {
    const QPointF c = item->mapToScene(QPointF(item->width() * 0.5, item->height() * 0.5));
    QTest::mouseClick(&win2, Qt::LeftButton, Qt::NoModifier, c.toPoint());
    QCoreApplication::processEvents();
  };

  // Connector rows visible while the pin switch is on (planar mode).
  QVERIFY(visibleTexts2().contains(QStringLiteral("\u7c7b\u578b:")));     // connector type label
  QVERIFY(!visibleTexts2().contains(QStringLiteral("\u69fd\u6df1:")));    // groove depth label

  // Place a pin on the cut plane through the bridge-routed entry, then check
  // the count readout and the mode lock.
  const Slic3r::Transform3d chain =
      OWzx::EditorInternal::volumeChainFor(OWzx::EditorInternal::loadVolumeChainSource(&project2), 0, 0);
  const Slic3r::Vec3d planeLocal =
      project2.rawModel()->objects[0]->instance_bounding_box(0).center()
      - project2.rawModel()->objects[0]->instances.front()->get_offset();
  const Slic3r::Vec3d planeWorld = chain * planeLocal;
  QVERIFY2(editor2.placeCutConnector(0, QVector3D(float(planeWorld.x()), float(planeWorld.y()),
                                                   float(planeWorld.z()))),
           "connector placement on the cut plane should succeed");
  QCOMPARE(editor2.advancedCutConnectorCount(), 1);
  QVERIFY(visibleTexts2().join(QLatin1Char(' ')).contains(QStringLiteral("\u5df2\u653e 1"))); // "placed 1" count readout
  QQuickItem *grooveChip2 = findButton2(QStringLiteral("\u820c\u69fd\u6a21\u5f0f"));
  QVERIFY2(grooveChip2 != nullptr, "groove chip must exist in planar mode");
  QVERIFY2(!grooveChip2->isEnabled(), "mode chips must be locked while pins exist");

  // Execute refuses while editing is on, then runs through the unified entry.
  QQuickItem *execute2 = findButton2(QStringLiteral("\u6267\u884c\u5207\u5272"));
  QVERIFY2(execute2 != nullptr, "execute button must be visible");
  QVERIFY2(!execute2->isEnabled(), "execute must be gated while connector editing is on");
  editor2.setAdvCutConnectors(false);
  QVERIFY2(execute2->isEnabled(), "execute re-enables after leaving connector editing");
  clickCenter2(execute2);
  QCOMPARE(project2.modelCount(), 2);

  // 5.2 batch 1 (tracker: the scene undo snapshot carries cut_connectors):
  // undo of the connector cut restores the pinned object through the
  // SceneSnapshotCommand snapshot path (EditorViewModel::undo is what
  // undoFromTopbar routes to) with the marker blob and count refreshed
  // immediately -- no manual re-select; zero QML script errors along the way.
  {
    QmlScriptErrorCapture scriptErrors;
    QSignalSpy markerSpy(&editor2, &EditorViewModel::advancedCutConnectorDataChanged);
    editor2.undo();
    QCOMPARE(project2.modelCount(), 1);
    QCOMPARE(editor2.advancedCutConnectorCount(), 1);
    QVERIFY(markerSpy.count() >= 1);
    QVERIFY2(editor2.advancedCutMarkerData().size() > 4,
             "connector markers must be present right after the undo");
    editor2.redo();
    QCOMPARE(project2.modelCount(), 2);
    QCOMPARE(editor2.advancedCutConnectorCount(), 0);
    QCOMPARE(editor2.advancedCutMarkerData().size(), 0); // pins consumed again
    QVERIFY2(scriptErrors.messages().isEmpty(),
             qPrintable(QStringLiteral("QML script errors during cut undo: %1")
                            .arg(scriptErrors.messages().join(QStringLiteral("; ")))));
  }
}


// Drive the real LeftSidebar filament rows: the SEMM-gated action menu with a
// real "Merge with" click (slots shrink, assignments remap, undo restores),
// the non-SEMM fallback straight into settings, and the titlebar minus
// routed through the unified remap/delete entry.
void QmlInteractiveUiTests::filamentSlotRowMenuGateAndUnifiedDelete()
{
  const char *harness = R"QML(
    import QtQuick
    import OWzx
    Item {
        id: root
        required property QtObject editorVm
        required property QtObject configVm
        width: 460; height: 720
        LeftSidebar {
            anchors.fill: parent
            editorVm: root.editorVm
            configVm: root.configVm
        }
    }
  )QML";

  // User presets persist under AppDataLocation/user/presets keyed by the
  // org/app identity; switch to a fresh identity so
  // every run starts from the same on-disk state (same isolation the
  // ViewModelSmokeTests preset fixtures use).
  const ScopedTestProfile profile;
  QVERIFY(profile.isValid());

  PresetService presets;
  ProjectService project;
  SliceService slice(&project);
  EditorViewModel editor(&project, &slice);
  ConfigViewModel config(&presets, &project);
  editor.setConfigViewModel(&config);
  UndoRedoManager undo;
  editor.setUndoRedoManager(&undo);

  QVERIFY(project.addPrimitiveToPlate(0) >= 0);
  editor.rebuildAndNotify();

  // Two printer presets: one carrying the SEMM flag, one without (the two
  // upstream gate branches, Sidebar::should_show_SEMM_buttons).
  QHash<QString, QVariant> semmPreset;
  semmPreset.insert(QStringLiteral("nozzle_diameter"), QVariantList{0.4, 0.4, 0.4});
  semmPreset.insert(QStringLiteral("single_extruder_multi_material"), true);
  QVERIFY(presets.createCustomPreset(PresetService::PrinterCat,
                                     QStringLiteral("Q10 SEMM Machine"), semmPreset));
  QHash<QString, QVariant> plainPreset;
  plainPreset.insert(QStringLiteral("nozzle_diameter"), 0.4);
  QVERIFY(presets.createCustomPreset(PresetService::PrinterCat,
                                     QStringLiteral("Q10 Plain Machine"), plainPreset));

  const auto buildHarness = [&](QQuickWindow **windowOut, std::unique_ptr<QObject> *objOut,
                                QQuickItem **pageOut, EditorViewModel *vm) {
    QQmlComponent comp(engine_);
    comp.setData(QByteArray(harness),
                 QUrl(QStringLiteral("qrc:/qml/OWzx/panels/prepare/LeftSidebarHarness.qml")));
    QVERIFY2(!comp.isError(), qPrintable(comp.errorString()));
    QQuickWindow *win = new QQuickWindow;
    win->resize(460, 720);
    std::unique_ptr<QObject> obj(comp.createWithInitialProperties(
        QVariantMap{{"editorVm", QVariant::fromValue<QObject *>(vm)},
                    {"configVm", QVariant::fromValue<QObject *>(&config)}}));
    QVERIFY2(obj, qPrintable(comp.errorString()));
    QQuickItem *page = qobject_cast<QQuickItem *>(obj.get());
    QVERIFY(page != nullptr);
    page->setParentItem(win->contentItem());
    obj->setParent(win);
    obj.release();
    win->show();
    QTest::qWaitForWindowExposed(win);
    QCoreApplication::processEvents();
    for (int pump = 0; pump < 8; ++pump) {
      (void)win->grabWindow();
      QCoreApplication::processEvents();
      QTest::qWait(40);
    }
    *windowOut = win;
    *objOut = std::move(obj);
    *pageOut = page;
  };
  const auto visibleMenus = [&](QQuickItem *page) {
    QList<QObject *> menus;
    const QList<QQuickItem *> all = [page]() {
      QList<QQuickItem *> out;
      const std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
        out.append(item);
        for (QQuickItem *child : item->childItems())
          walk(child);
      };
      walk(page);
      return out;
    }();
    for (QQuickItem *it : all) {
      QObject *mo = static_cast<QObject *>(it);
      if (mo && mo->metaObject()->className() && std::strstr(mo->metaObject()->className(), "Menu") != nullptr
          && mo->property("visible").toBool())
        menus.append(mo);
    }
    return menus;
  };
  const auto clickButton = [&](QQuickWindow *win, QQuickItem *page, const QString &objectName) {
    QQuickItem *target = nullptr;
    const std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
      if (item->objectName() == objectName)
        target = item;
      for (QQuickItem *child : item->childItems())
        walk(child);
    };
    walk(page);
    if (!target || !target->isVisible())
      return false;
    const QPointF c = target->mapToScene(QPointF(target->width() * 0.5, target->height() * 0.5));
    QTest::mouseClick(win, Qt::LeftButton, Qt::NoModifier, c.toPoint());
    QCoreApplication::processEvents();
    QTest::qWait(60);
    return true;
  };

  // ── SEMM machine: the gate is open, the row edit opens the menu. ──
  config.setCurrentPrinterPreset(QStringLiteral("Q10 SEMM Machine"));
  QVERIFY(config.filamentActionMenuAvailable());
  config.setExtruderCount(3);
  QCOMPARE(config.filamentSlotCount(), 3);
  QQuickWindow *win = nullptr;
  std::unique_ptr<QObject> obj;
  QQuickItem *page = nullptr;
  buildHarness(&win, &obj, &page, &editor);

  QQuickItem *editButton = nullptr;
  const std::function<void(QQuickItem *)> findEdit = [&](QQuickItem *item) {
    if (item->objectName() == QStringLiteral("filamentRowEditButton0"))
      editButton = item;
    for (QQuickItem *child : item->childItems())
      findEdit(child);
  };
  findEdit(page);
  QVERIFY2(editButton != nullptr && editButton->isVisible(),
           "row 0 edit button must exist and be visible");
  QVERIFY2(clickButton(win, page, QStringLiteral("filamentRowEditButton0")),
           "the row edit button must be clickable");
  // Menu popups parent to the window contentItem, not the harness page, so
  // the lookup goes through the window.
  QObject *actionMenu = win->findChild<QObject *>(QStringLiteral("filamentActionMenu"));
  QVERIFY2(actionMenu != nullptr, "filament action menu must be instantiated");
  QTRY_VERIFY_WITH_TIMEOUT(actionMenu->property("visible").toBool(), 2000);

  // Walk Edit -> Merge with -> slot 1 entry with real clicks.
  auto menuClickText = [win](QObject *menu, const QString &text) -> bool {
    const int count = menu->property("count").toInt();
    for (int i = 0; i < count; ++i) {
      QQuickItem *item = nullptr;
      if (!QMetaObject::invokeMethod(menu, "itemAt", Q_RETURN_ARG(QQuickItem *, item), Q_ARG(int, i)))
        continue;
      if (!item || !item->isVisible())
        continue;
      const QString itemText =
          item->property("text").toString().section(QLatin1Char('\t'), 0, 0).trimmed();
      if (itemText != text)
        continue;
      const QPointF c = item->mapToScene(QPointF(item->width() * 0.5, item->height() * 0.5));
      QTest::mouseClick(win, Qt::LeftButton, Qt::NoModifier, c.toPoint());
      QCoreApplication::processEvents();
      QTest::qWait(60);
      return true;
    }
    return false;
  };
  QVERIFY(menuClickText(actionMenu, QStringLiteral("\u5408\u5e76\u5230"))); // 合并到
  QObject *mergeMenu = win->findChild<QObject *>(QStringLiteral("mergeWithMenu"));
  QVERIFY2(mergeMenu != nullptr && mergeMenu->property("visible").toBool(),
           "the merge submenu must open");
  // No filament preset is selected in this fixture, so the target slot
  // carries the fallback "N" label (upstream labels by preset when known).
  // Targets are labelled "<slot>: <preset>" like upstream's preset-labelled
  // entries (GUI_Factories.cpp:1920-1936); the source row is excluded. The
  // preset suffix varies, so the target matches by its slot prefix.
  bool clickedMergeTarget = false;
  const int mergeCount = mergeMenu->property("count").toInt();
  for (int i = 0; i < mergeCount && !clickedMergeTarget; ++i) {
    QQuickItem *item = nullptr;
    if (!QMetaObject::invokeMethod(mergeMenu, "itemAt", Q_RETURN_ARG(QQuickItem *, item),
                                   Q_ARG(int, i)))
      continue;
    if (!item || !item->isVisible())
      continue;
    if (!item->property("text").toString().startsWith(QStringLiteral("2: ")))
      continue;
    const QPointF c = item->mapToScene(QPointF(item->width() * 0.5, item->height() * 0.5));
    QTest::mouseClick(win, Qt::LeftButton, Qt::NoModifier, c.toPoint());
    QCoreApplication::processEvents();
    QTest::qWait(60);
    clickedMergeTarget = true;
  }
  QVERIFY2(clickedMergeTarget, "the merge submenu must list slot 2 by its preset label");

  // The merge ran through the unified path: slots shrink, undo restores.
  QCOMPARE(config.filamentSlotCount(), 2);
  QVERIFY(undo.canUndo());
  undo.undo();
  QCoreApplication::processEvents();
  QCOMPARE(config.filamentSlotCount(), 3);
  undo.redo();
  QCoreApplication::processEvents();
  QCOMPARE(config.filamentSlotCount(), 2);
  undo.undo();
  QCoreApplication::processEvents();
  QCOMPARE(config.filamentSlotCount(), 3);

  // ── Non-SEMM machine: the gate is closed, the edit button goes straight
  // to settings (the preset edit menu, not the action menu). ──
  config.setCurrentPrinterPreset(QStringLiteral("Q10 Plain Machine"));
  QVERIFY(!config.filamentActionMenuAvailable());
  QQuickWindow *win2 = nullptr;
  std::unique_ptr<QObject> obj2;
  QQuickItem *page2 = nullptr;
  buildHarness(&win2, &obj2, &page2, &editor);
  QQuickItem *editButton2 = nullptr;
  const std::function<void(QQuickItem *)> findEdit2 = [&](QQuickItem *item) {
    if (item->objectName() == QStringLiteral("filamentRowEditButton0"))
      editButton2 = item;
    for (QQuickItem *child : item->childItems())
      findEdit2(child);
  };
  findEdit2(page2);
  QVERIFY(editButton2 != nullptr && editButton2->isVisible());
  clickButton(win2, page2, QStringLiteral("filamentRowEditButton0"));
  QObject *actionMenu2 = win2->findChild<QObject *>(QStringLiteral("filamentActionMenu"));
  QVERIFY(actionMenu2 != nullptr);
  QVERIFY2(!actionMenu2->property("visible").toBool(),
           "the action menu must stay closed without the SEMM gate");
  // The titlebar +/- and the row menu share the same gate, so the closed
  // gate also hides them (their visible bindings read canAddRemoveFilamentSlots).
  QVERIFY(!config.canAddRemoveFilamentSlots());

}
namespace
{
// Shared helpers for the W3/W4 fixtures (5.2 WP7/WP8 window tests).
void collectItems(QQuickItem *root, QList<QQuickItem *> &out)
{
  if (!root)
    return;
  out.append(root);
  for (QQuickItem *child : root->childItems())
    collectItems(child, out);
}

QQuickItem *findOptionRowFor(QQuickItem *pageRoot, const QString &key)
{
  QList<QQuickItem *> all;
  collectItems(pageRoot, all);
  for (QQuickItem *item : all)
  {
    const QMetaObject *mo = item->metaObject();
    if (mo && mo->className() && std::strstr(mo->className(), "OptionRow") != nullptr
        && item->property("oKey").toString() == key)
      return item;
  }
  return nullptr;
}

QQuickItem *findFirstByClassName(QQuickItem *root, const char *needle)
{
  QList<QQuickItem *> all;
  collectItems(root, all);
  for (QQuickItem *item : all)
  {
    const QMetaObject *mo = item->metaObject();
    if (mo && mo->className() && std::strstr(mo->className(), needle) != nullptr)
      return item;
  }
  return nullptr;
}

QQuickItem *namedVisualChild(QQuickItem *item, const QString &name)
{
  if (item->objectName() == name)
    return item;
  for (auto *child : item->childItems())
    if (auto *found = namedVisualChild(child, name))
      return found;
  return nullptr;
}

bool clickItemCenter(QQuickWindow *win, QQuickItem *item)
{
  if (!win || !item || !item->isVisible())
    return false;
  const QPointF c = item->mapToScene(QPointF(item->width() * 0.5, item->height() * 0.5));
  QTest::mouseClick(win, Qt::LeftButton, Qt::NoModifier, c.toPoint());
  QCoreApplication::processEvents();
  QTest::qWait(60);
  return true;
}

void pumpWindow(QQuickWindow *win)
{
  QCoreApplication::processEvents();
  for (int pump = 0; pump < 8; ++pump)
  {
    (void)win->grabWindow();
    QCoreApplication::processEvents();
    QTest::qWait(40);
  }
}
} // namespace


void QmlInteractiveUiTests::sidebarPrinterSwitchGuardsDependentEdits()
{
  const ScopedTestProfile profile;
  QVERIFY(profile.isValid());
  QmlScriptErrorCapture errors;
  PresetService presets;
  ProjectService project;
  SliceService slice(&project);
  ConfigViewModel config(&presets, &project);
  EditorViewModel editor(&project, &slice);
  editor.setConfigViewModel(&config);
  const QString k1c = QStringLiteral("Creality K1C 0.4 nozzle");
  const QString cr10 = QStringLiteral("Creality CR-10 0.4 nozzle");
  QCOMPARE(config.currentPrinterPreset(), k1c);
  QVERIFY(config.setValue("nozzle_temperature", 237));
  QVERIFY(config.setValue("layer_height", 0.22));
  QVERIFY(config.isFilamentPresetDirty() && config.isPrintPresetDirty());

  QQuickWindow window;
  window.resize(800, 800);
  QQmlComponent component(engine_, QUrl(QStringLiteral("qrc:/qml/OWzx/panels/LeftSidebar.qml")));
  std::unique_ptr<QObject> owner(component.createWithInitialProperties({
      {"editorVm", QVariant::fromValue<QObject *>(&editor)},
      {"configVm", QVariant::fromValue<QObject *>(&config)}}));
  auto *sidebar = qobject_cast<QQuickItem *>(owner.get());
  QVERIFY2(sidebar, qPrintable(component.errorString()));
  sidebar->setParentItem(window.contentItem());
  sidebar->setSize(QSizeF(460, window.height()));
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));
  auto *combo = sidebar->findChild<QQuickItem *>("sidebarPrinterPresets");
  auto *dialog = sidebar->findChild<QObject *>("sidebarUnsavedChanges");
  QVERIFY(combo && combo->isVisible() && dialog);
  const int target = config.decoratedPrinterPresetNames().indexOf(cr10);
  QVERIFY(target >= 0);
  const auto openFor = [&](const QString &tier) {
    return dialog->property("opened").toBool() && dialog->property("effectiveTier").toString() == tier
        && dialog->property("action").toString() == "cancel";
  };
  const auto discard = [&] {
    return clickItemCenter(&window, namedVisualChild(window.contentItem(), "unsavedDiscard"));
  };
  // Dismissing the second dialog must roll back the first discard decision.
  for (bool cancel : {true, false}) {
    QVERIFY(QMetaObject::invokeMethod(combo, "activated", Q_ARG(int, target)));
    QTRY_VERIFY(openFor("filament"));
    QVERIFY(discard());
    QTRY_VERIFY(openFor("print"));
    QCOMPARE(config.currentPrinterPreset(), k1c);
    if (cancel) {
      QTest::keyClick(&window, Qt::Key_Escape);
      QTRY_VERIFY(!dialog->property("visible").toBool() && !config.hasPendingUnsavedChanges());
      QCOMPARE(config.currentPrinterPreset(), k1c);
      QVERIFY(config.isFilamentPresetDirty() && config.isPrintPresetDirty());
      const auto merged = config.mergedConfigValues();
      const auto temperature = merged.value("nozzle_temperature");
      QCOMPARE(temperature.toList().value(0, temperature).toInt(), 237);
      QCOMPARE(merged.value("layer_height").toDouble(), 0.22);
    } else {
      QVERIFY(discard());
      QTRY_COMPARE(config.currentPrinterPreset(), cr10);
      QTRY_VERIFY(!dialog->property("visible").toBool() && !config.hasPendingUnsavedChanges());
      QVERIFY(!config.isFilamentPresetDirty() && !config.isPrintPresetDirty());
      QVERIFY(config.currentPresetCombinationValid());
    }
  }
  QVERIFY2(errors.messages().isEmpty(), qPrintable(errors.messages().join(QStringLiteral("; "))));
}

void QmlInteractiveUiTests::layerHeightWarningAdjustsOrKeepsInput()
{
  QmlScriptErrorCapture errors;
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const ScopedTestProfile profile;
  QVERIFY(profile.isValid());
  PresetService presets;
  presets.setUserPresetDir(dir.path());
  ProjectService project;
  ConfigViewModel config(&presets, &project);
  config.applyProjectConfig({{"min_layer_height", QVariantList{.12}},
                             {"max_layer_height", QVariantList{.42}},
                             {"layer_height", .2}});
  QQmlComponent settings(engine_, QUrl(QStringLiteral("qrc:/qml/OWzx/dialogs/SettingsDialog.qml")));
  std::unique_ptr<QObject> owner(settings.createWithInitialProperties({
      {"configVm", QVariant::fromValue(&config)}, {"presetTier", QStringLiteral("print")},
      {"optionModel", QVariant::fromValue(config.printOptions())}}));
  auto *win = qobject_cast<QQuickWindow *>(owner.get());
  QVERIFY2(win, qPrintable(settings.errorString()));
  win->show();
  win->requestActivate();
  win->setProperty("activeTab", QStringLiteral("Quality"));
  auto item = [win](const char *name) {
    return namedVisualChild(win->contentItem(), QString::fromLatin1(name));
  };
  QVERIFY(QTest::qWaitForWindowExposed(win));
  QTRY_VERIFY(item("layerHeightEditor") && item("layerHeightEditor")->isVisible());
  pumpWindow(win);
  auto enterHeight = [&](const QByteArray &text) {
    auto *edit = item("layerHeightEditor");
    QVERIFY(edit && edit->isEnabled());
    QQuickItem *input = nullptr;
    for (auto *child : edit->childItems())
      if (child->metaObject()->indexOfMethod("selectAll()") >= 0)
        input = child;
    QVERIFY(input && input->isVisible());
    QVERIFY(clickItemCenter(win, input));
    QTRY_VERIFY(input->hasActiveFocus());
    QVERIFY(QMetaObject::invokeMethod(input, "selectAll"));
    for (char ch : text)
      QTest::keyClick(win, static_cast<Qt::Key>(ch));
    QTest::keyClick(win, Qt::Key_Return);
    QTRY_VERIFY(item("layerHeightAdjustButton") && item("layerHeightAdjustButton")->isVisible());
  };
  enterHeight("0.45");
  QCOMPARE(config.layerHeight(), .20);
  QVERIFY(clickItemCenter(win, item("layerHeightIgnoreButton")));
  QTRY_COMPARE(config.layerHeight(), .45);
  QTRY_VERIFY(!item("layerHeightAdjustButton"));
  enterHeight("0.10");
  QCOMPARE(config.layerHeight(), .45);
  QVERIFY(clickItemCenter(win, item("layerHeightAdjustButton")));
  QTRY_COMPARE(config.layerHeight(), .12);
  QTRY_VERIFY(!item("layerHeightAdjustButton"));
  enterHeight("0");
  QVERIFY(!item("layerHeightIgnoreButton") || !item("layerHeightIgnoreButton")->isVisible());
  QVERIFY(clickItemCenter(win, item("layerHeightAdjustButton")));
  QTRY_VERIFY(!item("layerHeightAdjustButton"));
  QCOMPARE(config.layerHeight(), .12);
  QCOMPARE(item("layerHeightEditor")->property("text").toString().toDouble(), .12);
  QVERIFY2(errors.messages().isEmpty(), qPrintable(errors.messages().join(QStringLiteral("; "))));
}

// v2.5.3 B4 (混色): the MixedFilamentDialog interactive flow. Opens for a
// fresh slot over a real ConfigViewModel (two same-type PLA slots), drives
// the ratio spinbox and the gradient toggle with real clicks, and commits
// through the OK button -- the mixed metadata lands on the ConfigViewModel
// with engine-serialized texts and the blended colour from FilamentMixer.
void QmlInteractiveUiTests::mixedFilamentDialogInteractiveFlow()
{
  // Same isolation the filament menu test uses: scratch org/app identity,
  // fresh preset tree, local service stack injected into the harness.
  const ScopedTestProfile profile;
  QVERIFY(profile.isValid());

  PresetService presets;
  ProjectService project;
  SliceService slice(&project);
  EditorViewModel editor(&project, &slice);
  ConfigViewModel config(&presets, &project);
  editor.setConfigViewModel(&config);
  UndoRedoManager undo;
  editor.setUndoRedoManager(&undo);

  QVERIFY(project.addPrimitiveToPlate(0) >= 0);
  editor.rebuildAndNotify();

  // Two same-type (PLA) physical slots -- a PLA+PETG mix is upstream-broken
  // (check_mixed_filament_type_consistency).
  QHash<QString, QVariant> plaA;
  plaA.insert(QStringLiteral("filament_type"), QStringList{QStringLiteral("PLA")});
  plaA.insert(QStringLiteral("default_filament_colour"), QStringLiteral("#FF4000"));
  QVERIFY(presets.createCustomPreset(PresetService::FilamentCat,
                                     QStringLiteral("B4 PLA A"), plaA));
  QHash<QString, QVariant> plaB;
  plaB.insert(QStringLiteral("filament_type"), QStringList{QStringLiteral("PLA")});
  plaB.insert(QStringLiteral("default_filament_colour"), QStringLiteral("#40FF40"));
  QVERIFY(presets.createCustomPreset(PresetService::FilamentCat,
                                     QStringLiteral("B4 PLA B"), plaB));
  QVERIFY(config.requestCurrentFilamentPreset(QStringLiteral("B4 PLA A")));
  config.setExtruderCount(2);
  QVERIFY(config.requestFilamentPresetForSlot(1, QStringLiteral("B4 PLA B")));
  QCOMPARE(config.physicalFilamentSlotCount(), 2);

  QQuickWindow *win = new QQuickWindow;
  win->resize(620, 700);
  QQmlComponent comp(engine_,
                     QUrl(QStringLiteral("qrc:/qml/OWzx/dialogs/MixedFilamentDialog.qml")));
  QVERIFY2(!comp.isError(), qPrintable(comp.errorString()));
  std::unique_ptr<QObject> obj(comp.createWithInitialProperties(
      QVariantMap{{"parent", QVariant::fromValue(win->contentItem())},
                  {"configVm", QVariant::fromValue<QObject *>(&config)},
                  {"editorVm", QVariant::fromValue<QObject *>(&editor)}}));
  QVERIFY2(obj, qPrintable(comp.errorString()));
  QObject *dlg = obj.release();
  dlg->setParent(win);
  win->show();
  QCoreApplication::processEvents();

  {
    QmlScriptErrorCapture capture;
    QVERIFY(QMetaObject::invokeMethod(dlg, "openFor", Q_ARG(QVariant, -1)));
    QCoreApplication::processEvents();
    QTRY_VERIFY_WITH_TIMEOUT(dlg->property("opened").toBool(), 4000);
    QCoreApplication::processEvents();
    QTRY_VERIFY_WITH_TIMEOUT(!config.mixedEditor()->property("preview").toMap()["loading"].toBool(), 4000);
    QVERIFY2(capture.messages().isEmpty(), qPrintable(capture.messages().join(" | ")));
  }
  const QImage img = grabRenderedFrame(win, QStringLiteral("b4_mixed_dialog.png"));
  QVERIFY2(imageHasMultipleColors(img), "MixedFilamentDialog rendered blank");
  verifyDialogHeaderClearance(dlg, QStringLiteral("MixedFilamentDialog"));

  // Popup content is NOT reachable through win->findChildren (the opened
  // dialog reparents its item into the overlay with its own QObject chain),
  // so search from the dialog object itself -- the same scope every other
  // dialog test in this suite uses.
  const auto namedItem = [&](const char *name) -> QQuickItem * {
    QQuickItem *hit = dlg->findChild<QQuickItem *>(QString::fromLatin1(name));
    if (!hit) {
      // Popup visual children can sit outside the QObject tree too; walk
      // the scene graph from the dialog's content item.
      std::function<QQuickItem *(QQuickItem *)> walk =
          [&](QQuickItem *node) -> QQuickItem * {
        if (!node)
          return nullptr;
        for (QQuickItem *child : node->childItems()) {
          if (child->objectName() == QLatin1String(name))
            return child;
          if (QQuickItem *deep = walk(child))
            return deep;
        }
        return nullptr;
      };
      auto *contentItem = qobject_cast<QQuickItem *>(
          dlg->property("contentItem").value<QObject *>());
      hit = walk(contentItem);
    }
    return hit;
  };

  // Default draft: the first two physical slots at 50/50 (upstream dialog
  // defaults), with the engine-backed blended preview.
  QQuickItem *ratioSpin0 = namedItem("mixedFilamentRatioSpin0");
  QVERIFY2(ratioSpin0, "ratio spinbox row 0 must exist");
  QQuickItem *ratioSpin1 = namedItem("mixedFilamentRatioSpin1");
  QVERIFY2(!ratioSpin1 || !ratioSpin1->isVisible(),
           "the last row shows the remainder, not an editable spin");
  QQuickItem *preview = namedItem("mixedFilamentPreviewSwatch");
  QVERIFY2(preview, "preview swatch must exist");
  const QColor blended(preview->property("color").toString());
  QVERIFY2(blended.isValid(), "preview swatch must carry the blended colour");

  // Enter the percentage through the editable spin box.
  QVERIFY(clickItemCenter(win, ratioSpin0));
  QTest::keyClick(win, Qt::Key_A, Qt::ControlModifier);
  QTest::keyClick(win, Qt::Key_3);
  QTest::keyClick(win, Qt::Key_0);
  QTest::keyClick(win, Qt::Key_Return);
  QCoreApplication::processEvents();
  const QVariantList ratiosBefore =
      dlg->property("draftRatios").value<QVariantList>();
  QCOMPARE(ratiosBefore.size(), 2);
  QCOMPARE(ratiosBefore.at(0).toInt(), 30);
  QCOMPARE(ratiosBefore.at(1).toInt(), 70);

  // Gradient toggle: the curve editor appears with the linear default curve.
  QQuickItem *gradientToggle = namedItem("mixedFilamentGradientToggle");
  QVERIFY2(gradientToggle, "gradient toggle must exist");
  QVERIFY(clickItemCenter(win, gradientToggle));
  QCoreApplication::processEvents();
  QTRY_VERIFY_WITH_TIMEOUT(dlg->property("draftGradient").toBool(), 2000);
  QQuickItem *curveEditor = namedItem("mixedFilamentCurveEditor");
  QVERIFY2(curveEditor && curveEditor->isVisible(),
           "the curve editor appears with the gradient mode");
  QQuickItem *perPartToggle = namedItem("mixedFilamentPerPartToggle");
  QVERIFY2(perPartToggle && perPartToggle->isVisible(),
           "the per-part toggle appears with the gradient mode");
  // A 2-anchor linear default curve derives from the direction endpoints.
  const QVariantList anchors = dlg->property("draftCurveAnchors").value<QVariantList>();
  QCOMPARE(anchors.size(), 2);

  // Commit through OK -- the real commitMixedFilamentSlot path.
  QQuickItem *okButton = namedItem("mixedFilamentOkButton");
  QVERIFY2(okButton && okButton->isVisible(), "OK button must exist and be enabled");
  QVERIFY(clickItemCenter(win, okButton));
  QCoreApplication::processEvents();

  const QVariantList slotEntries = config.mixedFilamentSlots();  // B4 Q_PROPERTY read (metaobject)
  QTRY_VERIFY_WITH_TIMEOUT(slotEntries.size() == 1, 4000);
  const QVariantMap entry = slotEntries.first().toMap();
  QCOMPARE(entry.value(QStringLiteral("slot")).toInt(), 2);
  QCOMPARE(entry.value(QStringLiteral("components")).toList(),
           (QVariantList{QVariant(1), QVariant(2)}));
  QCOMPARE(entry.value(QStringLiteral("ratiosPercent")).toList(),
           (QVariantList{QVariant(30), QVariant(70)}));
  QVERIFY(entry.value(QStringLiteral("gradient")).toBool());
  QVERIFY(!entry.value(QStringLiteral("broken")).toBool());
  QCOMPARE(config.filamentSlotCount(), 3);
  QCOMPARE(config.physicalFilamentSlotCount(), 2);

  // The stored gradient row matches the upstream serialization.
  const ConfigViewModel::FilamentSlots state = config.filamentSlots();
  QCOMPARE(state.mixedGradientFlags.value(2), QStringLiteral("1"));
  QCOMPARE(state.mixedGradientRange.value(2), QStringLiteral("0.9000,0.1000"));
  QVERIFY(!config.mixedSublayerOverride().toBool());

  delete win;
}

namespace {
struct MixWindow
{
  ScopedTestProfile profile;
  PresetService presets;
  ProjectService project;
  SliceService slice{&project};
  ConfigViewModel config{&presets, &project};
  UndoRedoManager undo;
  EditorViewModel editor{&project, &slice};
  QQuickWindow window;
  QmlScriptErrorCapture errors;

  bool open(QQmlEngine *engine, const QStringList &colors)
  {
    if (!profile.isValid()
        || !presets.createCustomPreset(PresetService::FilamentCat, "Mix PLA",
               {{"filament_type", QStringList{"PLA"}}, {"default_filament_colour", colors.first()},
                {"filament_density", 1.24}, {"filament_cost", 20.0}})
        || !config.requestCurrentFilamentPreset("Mix PLA"))
      return false;
    config.setExtruderCount(int(colors.size()));
    editor.setConfigViewModel(&config);
    config.setEditorViewModel(&editor);
    editor.setUndoRedoManager(&undo);
    for (int i = 0; i < colors.size(); ++i)
      if (!editor.setFilamentColourForSlot(i, colors[i]))
        return false;
    window.resize(1100, 720);
    QQmlComponent component(engine);
    component.setData(R"QML(
      import QtQuick
      import OWzx
      Item {
        id: harness
        required property var configVm
        required property var editorVm
        anchors.fill: parent
        LeftSidebar {
          width: 380; height: parent.height
          configVm: harness.configVm
          editorVm: harness.editorVm
        }
        PreparePaintPanels {
          anchors.fill: parent
          anchors.leftMargin: 380
          editorVm: harness.editorVm
          configVm: harness.configVm
          gizmoPanelTopOffset: 10
          viewport3d: QtObject { property int gizmoMode: GLViewport.GizmoMmuSegmentation }
        }
        ObjColorDialog {
          id: obj
          editorVm: harness.editorVm
          configVm: harness.configVm
        }
        Connections {
          target: harness.editorVm
          function onObjColorMappingRequested(name) { obj.targetObjectName = name; obj.open() }
        }
      }
    )QML", QUrl("qrc:/qml/OWzx/panels/prepare/MixWindow.qml"));
    auto *root = qobject_cast<QQuickItem *>(component.createWithInitialProperties({
      {"editorVm", QVariant::fromValue<QObject *>(&editor)},
      {"configVm", QVariant::fromValue<QObject *>(&config)}}));
    if (!root) {
      qWarning() << component.errorString();
      return false;
    }
    root->setParent(&window);
    root->setParentItem(window.contentItem());
    window.show();
    pumpWindow(&window);
    return true;
  }

  QQuickItem *item(const QString &name) const
  {
    return namedVisualChild(window.contentItem(), name);
  }

  bool click(const QString &name)
  {
    auto *control = item(name);
    if (!control || !control->isEnabled()) return false;
    // Exercise the actual wheel path on short windows and long translations.
    for (auto *parent = control->parentItem(); parent; parent = parent->parentItem()) {
      if (parent->objectName() != "mixedScroll" && parent->objectName() != "filamentList")
        continue;
      for (int step = 0; step < 8; ++step) {
        const auto center = control->mapToItem(parent, control->boundingRect().center());
        if (parent->boundingRect().contains(center)) break;
        const auto point = parent->mapToScene({4, parent->height() / 2}).toPoint();
        QTest::wheelEvent(&window, point, QPoint(0, center.y() < 0 ? 120 : -120));
        QTest::qWait(220);
      }
      if (!parent->boundingRect().contains(control->mapToItem(parent, control->boundingRect().center())))
        return false;
    }
    return clickItemCenter(&window, control);
  }

  bool type(const QString &name, const QString &text)
  {
    if (!click(name))
      return false;
    QTest::keyClick(&window, Qt::Key_A, Qt::ControlModifier);
    for (const auto ch : text)
      QTest::keyClick(&window, Qt::Key(ch.unicode()));
    QCoreApplication::processEvents();
    return true;
  }

  bool drag(const QString &name, QPointF from, QPointF to)
  {
    auto *control = item(name);
    if (!control || !control->isVisible() || !control->isEnabled()) return false;
    const auto point = [&](QPointF uv) {
      return control->mapToScene({control->width() * uv.x(), control->height() * uv.y()}).toPoint();
    };
    QTest::mousePress(&window, Qt::LeftButton, Qt::NoModifier, point(from));
    QTest::mouseMove(&window, point(to), 25);
    QTest::mouseRelease(&window, Qt::LeftButton, Qt::NoModifier, point(to));
    QCoreApplication::processEvents();
    return true;
  }

  QVariantMap map(const char *name) { return config.mixedEditor()->property(name).toMap(); }
  QVariantList candidates() { return config.mixedEditor()->property("candidates").toList(); }
  bool ready() { return item("mixedFilamentOkButton") && item("mixedFilamentOkButton")->isEnabled(); }
  bool searchable() { return !map("search").value("busy").toBool() && !candidates().isEmpty(); }
};

QString writeMixObj(const QTemporaryDir &dir)
{
  QFile mtl(dir.filePath("paint palette.mtl"));
  if (!mtl.open(QIODevice::WriteOnly)) return {};
  mtl.write("newmtl red\nKd 1 0 0\nnewmtl green\nKd 0 1 0\nnewmtl blue\nKd 0 0 1\n");
  mtl.close();
  QFile obj(dir.filePath("palette.obj"));
  if (!obj.open(QIODevice::WriteOnly)) return {};
  obj.write("mtllib paint palette.mtl\no cube\n"
            "v 20 20 0\nv 20 0 0\nv 0 0 0\nv 0 20 0\n"
            "v 20 20 20\nv 0 20 20\nv 0 0 20\nv 20 0 20\n"
            "f 1 2 3 4\nusemtl red\nf 5 6 7 8\nusemtl absent\nf 1 5 8 2\n"
            "usemtl blue\nf 2 8 7 3\nusemtl green\nf 3 7 6 4\nusemtl red\nf 5 1 4 6\n");
  obj.close();
  return obj.fileName();
}
}

void QmlInteractiveUiTests::mixedStudyFlow()
{
  MixWindow ui;
  QVERIFY(ui.presets.createCustomPreset(PresetService::PrinterCat, "Study Machine",
      {{"nozzle_diameter",QVariantList{.4}},{"single_extruder_multi_material",true}}));
  ui.config.setCurrentPrinterPreset("Study Machine");
  ui.config.setLayerHeight(.2);
  QVERIFY(ui.open(engine_,{"#0086D6","#EC008C"}));
  QVERIFY(ui.click("addMixedFilamentButton"));
  QTRY_VERIFY(ui.ready());
  QVERIFY(ui.click("mixedFilamentOkButton"));
  QTRY_VERIFY(ui.item("mixedRowEditButton0"));
  QVERIFY(ui.click("mixedRowEditButton0"));
  QTRY_VERIFY(ui.ready());
  QVERIFY(ui.click("mixedStudy"));
  QTRY_VERIFY(ui.item("mixStudyChart"));
  auto *stripes = ui.item("mixStudyStripes");
  auto *prediction = ui.item("mixStudyPrediction");
  QVERIFY(stripes && prediction);
  QTRY_VERIFY(stripes->width()>200 && prediction->width()>200);
  QVERIFY(stripes->x()+stripes->width()<=prediction->x());
  QVERIFY(prediction->x()+prediction->width()<=prediction->parentItem()->width()+1);
  QCOMPARE(prediction->property("color").value<QColor>(),QColor(ui.map("preview")["color"].toString()));
  auto *vm = qobject_cast<MixedFilamentEditor *>(ui.config.mixedEditor());
  QVERIFY(vm);
  QSignalSpy done(vm,&MixedFilamentEditor::studyFinished);
  QVERIFY(imageHasMultipleColors(grabRenderedFrame(&ui.window,"mix-study.png")));
  // Press the actual sample controls with a separate, synthetic batch.
  QVERIFY(ui.type("mixStudyBatch", "1/2"));
  QVERIFY(ui.type("mixStudyTarget", "#808080"));
  QVERIFY(ui.type("mixStudyActual", "#818181"));
  QVERIFY(ui.type("mixStudySample", "11"));
  QVERIFY(ui.click("mixStudyAction0"));
  QTRY_VERIFY(ui.item("mixStudyAction2")->isEnabled());
  QVERIFY(ui.type("mixStudySample", "12"));
  QVERIFY(ui.click("mixStudyAction1"));
  QCOMPARE(vm->studySample("1/2","XY+Z/0","","","",0)["rows"].toList().size(),2);
  QVERIFY(ui.click("mixStudyAction2"));
  QCOMPARE(vm->studySample("1/2","XY+Z/0","","","",0)["rows"].toList().size(),1);
  const auto sample = [vm](QString batch,QString id,int action) {
    return vm->studySample(batch,"XY+Z/1",id,"#808080","#818181",action);
  };
  const auto first=sample("A/B","one",1);
  QVERIFY2(first.value("undo").toBool(),qPrintable(first.value("error").toString()));
  QVERIFY(sample("A/B","one",3).contains("error"));
  QVERIFY(sample("A/C","two",3).contains("error"));
  const auto second=sample("A/B","two",3);
  QCOMPARE(second.value("rows").toList().size(),2);
  const auto held=second.value("rows").toList().last().toMap();
  QCOMPARE(held.value("reference").toString(),QString("one"));
  QCOMPARE(held.value("referenceError").toDouble(),0.);
  QVERIFY(held.value("targetError").toDouble()>0.);
  QVERIFY(held.value("predictionError").toDouble()>0.);
  QVERIFY(ui.click("mixStudyChart"));
  QTRY_COMPARE(done.size(),1);
  QVERIFY2(done.first().at(0).toBool(),qPrintable(done.first().at(1).toString()));
  QCOMPARE(ui.project.modelCount(),1);
  const auto paint=[&]{return ui.project.capturePaintSnapshot(0,0,int(PaintKind::Mmu));};
  const auto saved=paint();
  QVERIFY(!ui.project.rawModel()->objects.at(0)->volumes.at(0)->mmu_segmentation_facets.empty());
  ui.editor.undo();
  QCOMPARE(ui.project.modelCount(),0);
  // Close before the queued result is delivered. Neither the scene nor
  // the redo stack may change even when geometry has already completed.
  QVERIFY(ui.click("mixedRowEditButton0"));
  QTRY_VERIFY(ui.ready());
  QVERIFY(ui.click("mixedStudy"));
  vm->startStudy(true,true);
  QTest::keyClick(&ui.window, Qt::Key_Escape);
  QTRY_VERIFY(vm->findChildren<QFutureWatcherBase *>().isEmpty());
  QCOMPARE(done.size(),1);
  QCOMPARE(ui.project.modelCount(),0);
  ui.editor.redo();
  QCOMPARE(ui.project.modelCount(),1);
  QCOMPARE(paint(),saved);
  ui.editor.undo();
  QVERIFY(ui.project.addPrimitiveToPlate(0)>=0);
  QVERIFY(ui.project.setVolumeExtruderId(0,0,3));
  ui.editor.rebuildAndNotify();
  ui.editor.selectObject(0);
  const auto initial=paint();
  QVERIFY(ui.click("mixedRowEditButton0"));
  QTRY_VERIFY(ui.ready());
  QVERIFY(ui.click("mixedStudy"));
  QCOMPARE(sample("A/B","",0).value("rows").toList().size(),2);
  QCOMPARE(sample("A/B","",2).value("rows").toList().size(),1);
  QVERIFY(ui.click("mixStudyPaint"));
  QTRY_COMPARE(done.size(),2);
  QVERIFY2(done.last().at(0).toBool(),qPrintable(done.last().at(1).toString()));
  const auto applied=paint();
  QVERIFY(initial!=applied);
  ui.editor.undo();
  QCOMPARE(paint(),initial);
  ui.editor.redo();
  QCOMPARE(paint(),applied);
  QVERIFY2(ui.errors.messages().isEmpty(),qPrintable(ui.errors.messages().join(" | ")));
}

void QmlInteractiveUiTests::mixedPointersGradientAndPaint()
{
  MixWindow ui;
  QVERIFY(ui.open(engine_, {"#0086D6", "#EC008C", "#F4EE2A"}));
  QVERIFY(ui.project.addPrimitiveToPlate(0) >= 0);
  ui.editor.rebuildAndNotify();
  QVERIFY(ui.click("addMixedFilamentButton"));
  QTRY_VERIFY(ui.ready());
  QVERIFY(ui.drag("mixedRatioBar", {.5, .5}, {1., .5}));
  QCOMPARE(ui.map("draft")["ratiosPercent"].toList(), (QVariantList{10, 90}));
  QTest::keyClick(&ui.window, Qt::Key_Left);
  QTRY_COMPARE(ui.map("draft")["ratiosPercent"].toList(), (QVariantList{11, 89}));
  QVERIFY(ui.click("mixedThree"));
  QTRY_VERIFY(ui.item("mixedTriangle") && ui.item("mixedTriangle")->isVisible());
  QVERIFY(ui.drag("mixedTriangle", {.5, .55}, {.5, .01}));
  QCOMPARE(ui.map("draft")["ratiosPercent"].toList(), (QVariantList{80, 10, 10}));
  QVERIFY(ui.drag("mixedTriangle", {.5, .01}, {.01, .99}));
  QCOMPARE(ui.map("draft")["ratiosPercent"].toList(), (QVariantList{10, 80, 10}));
  QTRY_VERIFY(ui.item("mixedSuggestion2"));
  QVERIFY(ui.click("mixedSuggestion2"));
  QCOMPARE(ui.map("draft")["ratiosPercent"].toList(), (QVariantList{25, 25, 50}));
  QCOMPARE(ui.item("mixedFilamentRatioSpin1")->property("value").toInt(), 25);
  QVERIFY(imageHasMultipleColors(grabRenderedFrame(&ui.window, "mix-triangle.png")));
  QVERIFY(ui.click("mixedFilamentOkButton"));
  QCOMPARE(ui.config.filamentSlots().mixedComponents.value(3), QString("1,2,3"));
  QCOMPARE(ui.editor.mmuExtruderColors()[3], ui.config.filamentColourForSlot(3));
  QVERIFY(ui.click("mmuFilament3"));
  QCOMPARE(ui.editor.mmuSelectedExtruder(), 3);
  QVERIFY(ui.click("paintEditMix"));
  QTRY_VERIFY(ui.ready());
  QCOMPARE(ui.map("pool")["slot"].toInt(), 3);
  QVERIFY(ui.click("mixedTwo"));
  QVERIFY(ui.click("mixedMode1"));
  QVERIFY(ui.click("mixedFilamentGradientToggle"));
  QTRY_VERIFY(ui.item("mixedGradientWarning")->isVisible());
  QVERIFY(ui.click("mixedFilamentPerPartToggle"));
  QVERIFY(ui.drag("mixedFilamentCurveEditor", {.4, .5}, {.6, .2}));
  QCOMPARE(ui.map("draft")["curveAnchors"].toList().size(), 3);
  QVERIFY(ui.click("mixedReverse"));
  const auto anchors = ui.map("draft")["curveAnchors"].toList();
  QCOMPARE(anchors.size(), 3);
  QVERIFY(anchors.at(1).toMap().value("y").toDouble() < .4);
  QVERIFY(ui.click("mixedEnableSublayers"));
  QVERIFY(!ui.item("mixedGradientWarning")->isVisible());
  QVERIFY(!ui.config.mixedSublayerOverride().toBool());
  QVERIFY(!ui.map("preview")["effective"].toString().isEmpty());
  QVERIFY(ui.click("mixedFilamentOkButton"));
  QVERIFY(ui.config.mixedSublayerOverride().toBool());
  const auto state = ui.config.filamentSlots();
  QCOMPARE(state.mixedGradientFlags[3], QString("1"));
  QCOMPARE(state.mixedGradientPerPart[3], QString("1"));
  QCOMPARE(state.mixedGradientRange[3], QString("0.1000,0.9000"));
  QCOMPARE(state.mixedSources[3], QString("CMYW/gradient"));
  QVERIFY(!state.mixedGradientCurve[3].isEmpty());
  ui.editor.undo();
  QVERIFY(!ui.config.mixedSublayerOverride().toBool());
  QCOMPARE(ui.config.filamentSlots().mixedComponents[3], QString("1,2,3"));
  ui.editor.redo();
  QVERIFY(ui.config.mixedSublayerOverride().toBool());
  QCOMPARE(ui.config.filamentSlots().mixedGradientCurve, state.mixedGradientCurve);
  QVERIFY(ui.click("paintEditMix"));
  QTRY_VERIFY(ui.ready());
  QCOMPARE(ui.map("search")["mode"].toInt(), 1);
  QCOMPARE(ui.map("draft")["curveAnchors"].toList().size(), 3);
  QVERIFY(ui.click("mixedCancel"));
  QVERIFY(ui.click("paintAddMix"));
  QTRY_VERIFY(ui.ready());
  QVERIFY(ui.click("mixedFilamentOkButton"));
  QCOMPARE(ui.editor.mmuSelectedExtruder(), 4);
  QVERIFY(ui.item("mmuFilament4")->property("current").toBool());
  QCOMPARE(ui.item("mmuFilament4")->property("swatch").value<QColor>(), QColor(ui.config.filamentColourForSlot(4)));
  QVERIFY2(ui.errors.messages().isEmpty(), qPrintable(ui.errors.messages().join(" | ")));
}

void QmlInteractiveUiTests::mixedPaletteIdentityAndArchive()
{
  MixWindow ui;
  QVERIFY(ui.open(engine_, {"#F4EE2A", "#FFFFFF"}));
  QVERIFY(ui.project.addPrimitiveToPlate(0) >= 0);
  ui.editor.rebuildAndNotify();
  const QStringList colors{"#E5DC42", "#E1DA52"};
  const QStringList modes{"CMYW", "RYBW"};
  for (int i = 0; i < 2; ++i) {
    QVERIFY(ui.click("addMixedFilamentButton"));
    QTRY_VERIFY(ui.ready());
    QVERIFY(ui.click("mixedMode" + QString::number(i + 1)));
    QCOMPARE(ui.map("preview")["color"].toString(), colors[i]);
    QVERIFY(ui.click("mixedFilamentOkButton"));
    QCOMPARE(ui.config.filamentColourForSlot(i + 2), colors[i]);
    QCOMPARE(ui.editor.mmuExtruderColors().value(i + 2), colors[i]);
    QVERIFY(ui.config.filamentSlots().mixedSources.value(i + 2).startsWith(modes[i] + "/"));
  }
  const auto saved = ui.config.filamentSlots();
  QCOMPARE(saved.mixedSublayerRatios[2], saved.mixedSublayerRatios[3]);
  ui.editor.undo();
  QCOMPARE(ui.config.filamentSlotCount(), 3);
  ui.editor.redo();
  QCOMPARE(ui.config.filamentSlots().mixedSources, saved.mixedSources);
  QVERIFY(ui.editor.addFilamentSlot());
  QCOMPARE(ui.config.filamentSlots().mixedSources.mid(3), saved.mixedSources.mid(2));
  QCOMPARE(ui.editor.mmuExtruderColors().mid(3), colors);
  QVERIFY(ui.editor.deleteFilamentSlot(2));
  QCOMPARE(ui.config.filamentSlots().mixedSources, saved.mixedSources);
  QCOMPARE(ui.editor.mmuExtruderColors().mid(2), colors);
  QVERIFY(!ui.config.mixedFilamentConfigOverlay().contains("owzx_mixed_color_source"));
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.filePath("palettes.3mf");
  ui.project.setProjectConfigOverlay(ui.config.projectPresetConfigOverlay());
  QVERIFY2(ui.project.saveProject(path), qPrintable(ui.project.lastError()));
  ProjectService reopened;
  QSignalSpy loaded(&reopened, &ProjectService::loadFinished);
  QVERIFY(reopened.loadFile(path));
  QTRY_VERIFY_WITH_TIMEOUT(!loaded.isEmpty(), 30000);
  QVERIFY2(loaded.first().first().toBool(), qPrintable(reopened.lastError()));
  const auto selection = reopened.takeProjectPresetSelection();
  QCOMPARE(selection.value("owzx_mixed_color_source").toStringList(), saved.mixedSources);
  ConfigViewModel fresh(&ui.presets, &reopened);
  QHash<QString, QVariant> restored;
  for (auto it = selection.cbegin(); it != selection.cend(); ++it)
    restored.insert(it.key(), it.value());
  fresh.applyProjectConfig(restored);
  QCOMPARE(fresh.filamentSlots().mixedSources, saved.mixedSources);
  QCOMPARE(fresh.slotFilamentColours().mid(2), colors);
  for (int i = 0; i < 2; ++i) {
    QCOMPARE(fresh.mixedFilamentComputedColour(i + 2), colors[i]);
    QCOMPARE(fresh.mixedFilamentSlots()[i].toMap()["color"].toString(), colors[i]);
    QCOMPARE(ui.item("mmuFilament" + QString::number(i + 2))->property("swatch").value<QColor>(), QColor(colors[i]));
    QVERIFY(ui.click("mixedRowEditButton" + QString::number(i)));
    QTRY_VERIFY(ui.ready());
    QCOMPARE(ui.map("search")["mode"].toInt(), i + 1);
    QCOMPARE(ui.map("preview")["color"].toString(), colors[i]);
    QVERIFY(ui.click("mixedCancel"));
  }
  QVERIFY(!fresh.setFilamentColourForSlot(3, "#010101"));
  QVERIFY(fresh.setFilamentColourForSlot(0, "#0086D6"));
  QTRY_VERIFY(fresh.filamentSlots().mixedSources[3].endsWith("/invalid"));
  QVERIFY(fresh.mixedFilamentSlotBroken(3));
  QVERIFY(!fresh.mixedFilamentSlotBroken(2));
  QVERIFY(fresh.setFilamentColourForSlot(0, "#F4EE2A"));
  QCOMPARE(fresh.slotFilamentColours().mid(2), colors);
  QCOMPARE(fresh.filamentSlots().mixedSources, saved.mixedSources);
  restored.remove("owzx_mixed_color_source");
  fresh.applyProjectConfig(restored);
  QVERIFY(fresh.mixedFilamentSlots()[1].toMap()["source"].toString().isEmpty());
  QCOMPARE(fresh.filamentColourForSlot(3), colors[1]);
  QVERIFY(ui.editor.deleteFilamentSlot(0));
  QVERIFY(ui.config.mixedFilamentSlotBroken(1));
  QVERIFY(ui.config.mixedFilamentSlotBroken(2));
  ui.editor.undo();
  QCOMPARE(ui.config.filamentSlots().mixedSources, saved.mixedSources);
  QCOMPARE(ui.editor.mmuExtruderColors().mid(2), colors);
  QVERIFY2(ui.errors.messages().isEmpty(), qPrintable(ui.errors.messages().join(" | ")));
}

void QmlInteractiveUiTests::mixedSearchRollsAndInvalidation()
{
  MixWindow ui;
  QVERIFY(ui.open(engine_, {"#EC008C", "#FFFFFF"}));
  QVERIFY(ui.click("sidebarFilamentPresets0"));
  QTest::keyClick(&ui.window, Qt::Key_End);
  QTest::keyClick(&ui.window, Qt::Key_Return);
  QTRY_COMPARE(ui.map("pool")["source"].toInt(), 0);
  QTRY_VERIFY(ui.item("mixedTarget"));
  QCOMPARE(ui.map("search")["target"].toString(), QString("#EC008C"));
  QTRY_VERIFY(ui.searchable());
  QCOMPARE(ui.candidates().first().toMap()["color"].toString(), QString("#FFFFFF"));
  QVERIFY(ui.type("mixedTarget", "#FFFFFF"));
  QTRY_VERIFY(ui.searchable());
  QVERIFY(ui.click("mixedPriority1"));
  const int priced = ui.map("search")["selected"].toInt();
  QVERIFY(priced >= 0);
  QCOMPARE(ui.candidates().at(priced).toMap()["cost"].toDouble(), .0248);
  QVERIFY(ui.click("mixedPriority2"));
  QVERIFY(ui.candidates().at(ui.map("search")["selected"].toInt()).toMap()["single"].toBool());
  QVERIFY(ui.click("mixedPriority0"));
  QVERIFY(ui.click("mixedCancel"));

  QVERIFY(ui.click("addMixedFilamentButton"));
  QTRY_VERIFY(ui.ready());
  QVERIFY(ui.click("mixedMode1"));
  QVERIFY(ui.type("mixedTarget", "#0086D6"));
  QTRY_VERIFY(ui.searchable());
  QCOMPARE(ui.candidates().size(), 3);
  QVERIFY(!ui.candidates()[0].toMap()["ready"].toBool());
  QCOMPARE(ui.candidates()[1].toMap()["color"].toString(), QString("#FFFFFF"));
  QCOMPARE(ui.candidates()[2].toMap()["color"].toString(), QString("#D881B9"));
  QVERIFY(ui.item("mixedMissingRolls")->property("text").toString().contains("#0086D6"));
  QVERIFY(!ui.ready());
  QCOMPARE(ui.config.filamentSlotCount(), 2);
  QVERIFY(ui.click("mixedAvailableOnly"));
  QTRY_VERIFY(ui.searchable());
  for (const auto &result : ui.candidates())
    QVERIFY(result.toMap()["ready"].toBool());
  QVERIFY(ui.click("mixedAvailableOnly"));
  QTRY_VERIFY(ui.searchable());
  QVERIFY(ui.click("mixedConfirmRolls"));
  QCOMPARE(ui.config.physicalFilamentSlotCount(), 3);
  QCOMPARE(ui.config.filamentColourForSlot(2), QString("#0086D6"));
  QTRY_VERIFY(ui.searchable());
  QCOMPARE(ui.candidates().size(), 1);
  QVERIFY(ui.map("preview")["single"].toBool());
  QVERIFY(ui.click("mixedFilamentOkButton"));
  QCOMPARE(ui.config.filamentSlotCount(), 3);
  ui.editor.undo();
  QCOMPARE(ui.config.filamentSlotCount(), 2);
  ui.editor.redo();
  QCOMPARE(ui.config.filamentColourForSlot(2), QString("#0086D6"));

  QVERIFY(ui.click("addMixedFilamentButton"));
  QTRY_VERIFY(ui.ready());
  QVERIFY(ui.type("mixedTarget", "#12345Z"));
  QVERIFY(!ui.ready() && !ui.map("search")["error"].toString().isEmpty());
  QVERIFY(ui.type("mixedTarget", "#746BA8"));
  QTRY_VERIFY(ui.searchable());
  QVERIFY(ui.map("preview")["delta"].toString().contains("ΔE00"));
  QVERIFY(ui.click("mixedFilamentOkButton"));
  QCOMPARE(ui.config.mixedFilamentSlotIndices(), QList<int>{3});
  QVERIFY(ui.click("addMixedFilamentButton"));
  QTRY_VERIFY(ui.ready());
  {
    // Keep the first recommendation queued past the debounce interval.
    // Changing the target must revoke its revision even after dispatch.
    QSemaphore entered, release;
    auto *pool = QThreadPool::globalInstance();
    const int count = pool->maxThreadCount();
    pool->setMaxThreadCount(1);
    auto hold = QtConcurrent::run([&] { entered.release(); release.tryAcquire(1, 10000); });
    const auto restore = qScopeGuard([&] {
      release.release();
      hold.waitForFinished();
      pool->setMaxThreadCount(count);
    });
    QVERIFY(entered.tryAcquire(1, 3000));
    QVERIFY(ui.type("mixedTarget", "#ACC123"));
    QTest::qWait(230);
    QVERIFY(ui.map("search")["busy"].toBool() && ui.candidates().isEmpty());
    QVERIFY(ui.type("mixedTarget", "#FFFFFF"));
    QTest::qWait(230);
    QVERIFY(ui.map("search")["busy"].toBool() && ui.candidates().isEmpty());
  }
  QTRY_VERIFY(ui.searchable());
  QCOMPARE(ui.candidates().front().toMap()["color"].toString(), QString("#FFFFFF"));
  QVERIFY(ui.type("mixedTarget", "#7055CE"));
  QVERIFY(ui.editor.deleteFilamentSlot(0));
  QTRY_VERIFY(ui.config.mixedEditor()->property("stale").toBool());
  QTest::qWait(300);
  QVERIFY(ui.candidates().isEmpty() && !ui.ready());
  QVERIFY(ui.click("mixedCancel"));
  ui.editor.undo();
  QVERIFY(ui.click("addMixedFilamentButton"));
  QVERIFY(ui.type("mixedTarget", "#993366"));
  ui.project.clearProject();
  QTest::qWait(300);
  QVERIFY(ui.candidates().isEmpty() && !ui.ready());
  QVERIFY2(ui.errors.messages().isEmpty(), qPrintable(ui.errors.messages().join(" | ")));
}

void QmlInteractiveUiTests::mixedRollBatchAndMaterialIdentity()
{
  MixWindow ui;
  QVERIFY(ui.open(engine_, {"#FFFFFF"}));
  const auto choose = [&] {
    return ui.click("addMixedFilamentButton") && ui.click("mixedMode1")
        && ui.type("mixedTarget", "#9484BD");
  };
  const auto original = ui.config.filamentSlots();
  auto bad = original;
  bad.flushVolumes = QStringList{"15"};
  ui.config.restoreFilamentSlots(bad);
  QVERIFY(choose());
  QTRY_VERIFY(ui.searchable());
  QCOMPARE(ui.map("search")["missing"].toStringList().size(), 2);
  QVERIFY(!ui.ready());
  const int undoCount = ui.undo.stack()->count();
  QSignalSpy confirmed(ui.item("mixedConfirmRolls"), SIGNAL(clicked()));
  QVERIFY(confirmed.isValid());
  QVERIFY(ui.click("mixedConfirmRolls"));
  QCOMPARE(confirmed.size(), 1);
  QVERIFY(!ui.map("preview")["error"].toString().isEmpty());
  QCOMPARE(ui.config.filamentSlots().flushVolumes, bad.flushVolumes);
  QCOMPARE(ui.config.filamentSlotCount(), 1);
  QCOMPARE(ui.undo.stack()->count(), undoCount);
  QVERIFY(ui.click("mixedCancel"));
  ui.config.restoreFilamentSlots(original);
  QVERIFY(choose());
  QTRY_VERIFY(ui.searchable());
  QSignalSpy retry(ui.item("mixedConfirmRolls"), SIGNAL(clicked()));
  QVERIFY(retry.isValid());
  QVERIFY(ui.click("mixedConfirmRolls"));
  QCOMPARE(retry.size(), 1);
  QTRY_VERIFY(ui.searchable());
  QCOMPARE(ui.config.slotFilamentColours(), (QStringList{"#FFFFFF", "#0086D6", "#EC008C"}));
  QCOMPARE(ui.config.physicalFilamentSlotCount(), 3);
  QCOMPARE(ui.undo.stack()->count(), undoCount + 1);
  QCOMPARE(ui.map("draft")["ratiosPercent"].toList(), (QVariantList{20, 25, 55}));
  QVERIFY(ui.click("mixedFilamentOkButton"));
  QCOMPARE(ui.config.filamentSlotCount(), 4);
  ui.editor.undo();
  QCOMPARE(ui.config.filamentSlotCount(), 3);
  ui.editor.undo();
  QCOMPARE(ui.config.filamentSlotCount(), 1);
  ui.editor.redo();
  QCOMPARE(ui.config.slotFilamentColours(), (QStringList{"#FFFFFF", "#0086D6", "#EC008C"}));

  // A different PLA family containing the same RGB cannot fill a missing
  // Hyper PLA roll. Adding the roll must use the chosen family's preset.
  QVERIFY(ui.presets.createCustomPreset(PresetService::FilamentCat, "Creality Hyper PLA @K1",
      {{"filament_type", QStringList{"PLA"}}, {"default_filament_colour", "#D8DBD7"}}));
  QVERIFY(ui.config.requestFilamentPresetForSlot(1, "Creality Hyper PLA @K1"));
  QVERIFY(ui.editor.setFilamentColourForSlot(0, "#007AC1"));
  QVERIFY(ui.click("addMixedFilamentButton"));
  QVERIFY(ui.click("mixedMode1"));
  QVERIFY(ui.click("mixedMaterial"));
  QTest::keyClick(&ui.window, Qt::Key_End);
  QTest::keyClick(&ui.window, Qt::Key_Return);
  QTRY_COMPARE(ui.map("search")["material"].toInt(), 1);
  QVERIFY(ui.type("mixedTarget", "#007AC1"));
  QTRY_VERIFY(ui.searchable());
  QCOMPARE(ui.map("search")["missing"].toStringList().size(), 1);
  QVERIFY(ui.click("mixedConfirmRolls"));
  QTRY_VERIFY(ui.searchable());
  QCOMPARE(ui.config.filamentPresetForSlot(3), QString("Creality Hyper PLA @K1"));
  QCOMPARE(ui.config.filamentColourForSlot(3), QString("#007AC1"));
  QCOMPARE(ui.map("draft")["components"].toList(), QVariantList{4});
  QVERIFY(ui.click("mixedCancel"));
  QVERIFY2(ui.errors.messages().isEmpty(), qPrintable(ui.errors.messages().join(" | ")));
}

void QmlInteractiveUiTests::mixedLegacyAndLimits()
{
  MixWindow ui;
  QVERIFY(ui.open(engine_, {"#FF0000", "#0000FF", "#00FF00", "#FFFFFF"}));
  const auto old = ui.editor.commitMixedFilamentSlot(-1, {{"components", QVariantList{1, 2, 3, 4}},
                                                           {"ratiosPercent", QVariantList{1, 9, 30, 60}}});
  QVERIFY(old["ok"].toBool());
  auto original = ui.config.filamentSlots();
  original.mixedSublayerRatios[4] = "0.010000,0.090000,0.300000,0.600000";
  ui.config.restoreFilamentSlots(original);
  QVERIFY(ui.click("mixedRowEditButton0"));
  QTRY_VERIFY(ui.ready());
  QCOMPARE(ui.map("draft")["ratiosPercent"].toList(), (QVariantList{1, 9, 30, 60}));
  QVERIFY(ui.item("mixedCompatibility")->isVisible());
  QCOMPARE(ui.item("mixedFilamentRatioSpin0")->property("from").toInt(), 1);
  QVERIFY(ui.click("mixedFilamentOkButton"));
  QCOMPARE(ui.config.filamentSlots().mixedSublayerRatios, original.mixedSublayerRatios);
  QCOMPARE(ui.config.filamentSlots().mixedComponents, original.mixedComponents);
  ui.editor.undo();
  QCOMPARE(ui.config.filamentSlotCount(), 4);
  ui.config.applyProjectConfig({{"filament_settings_id", ui.config.slotFilamentPresetNames()},
      {"filament_colour", ui.config.slotFilamentColours()}, {"layer_height", .05},
      {"enable_mixed_color_sublayer", true}, {"mixed_color_min_sublayer_height", .02}});
  QVERIFY(ui.click("addMixedFilamentButton"));
  QTRY_VERIFY(ui.ready());
  QVERIFY(ui.drag("mixedRatioBar", {.5, .5}, {0., .5}));
  QCOMPARE(ui.map("draft")["ratiosPercent"].toList(), (QVariantList{90, 10}));
  QVERIFY(ui.map("preview")["effective"].toString().contains("40.0%"));
  QVERIFY(ui.click("mixedThree"));
  QVERIFY(!ui.ready());
  QVERIFY(ui.item("mixedFilamentErrorBanner")->isVisible());
  QVERIFY(ui.click("mixedTwo"));
  QVERIFY(ui.ready());
  QVERIFY(ui.click("mixedCancel"));
  QCOMPARE(ui.config.filamentSlotCount(), 4);
  QVERIFY2(ui.errors.messages().isEmpty(), qPrintable(ui.errors.messages().join(" | ")));
}

void QmlInteractiveUiTests::mixedObjDialogRoundTrip()
{
  MixWindow ui;
  QVERIFY(ui.open(engine_, {"#EC008C", "#FFFFFF"}));
  QTemporaryDir files;
  const auto path = writeMixObj(files);
  QVERIFY(!path.isEmpty());
  QVERIFY(ui.editor.loadFile(path));
  QTRY_VERIFY_WITH_TIMEOUT(ui.item("objColorLimit") && ui.item("objColorLimit")->isVisible(), 30000);
  QCOMPARE(ui.editor.pendingObjColors().size(), 3);
  QTRY_VERIFY(ui.item("objColorLimit")->hasActiveFocus());
  QTest::keyClick(&ui.window, Qt::Key_Down);
  QTRY_COMPARE(ui.editor.pendingObjColors().size(), 2);
  QVERIFY(ui.click("objColorMatch"));
  QCOMPARE(ui.editor.objColorMapping()["newCount"].toInt(), 0);
  QVERIFY(ui.click("objColorReset"));
  QCOMPARE(ui.editor.pendingObjColors().size(), 3);
  QVERIFY(ui.click("objMix0"));
  QTRY_VERIFY(ui.item("mixedTarget"));
  QCOMPARE(ui.map("search")["target"].toString(), ui.editor.pendingObjColors()[0].toString());
  QTest::keyClick(&ui.window, Qt::Key_Escape);
  QTRY_VERIFY(ui.item("objColorCancel") && ui.item("objColorCancel")->isVisible());
  QCOMPARE(ui.config.filamentSlotCount(), 2);
  QVERIFY(ui.click("objColorCancel"));
  QTRY_VERIFY(ui.editor.pendingObjColors().isEmpty());
  QCOMPARE(ui.project.modelCount(), 1);

  QVERIFY(ui.editor.loadFile(path));
  QTRY_VERIFY_WITH_TIMEOUT(ui.item("objColorLimit") && ui.item("objColorLimit")->isVisible(), 30000);
  const int object = ui.editor.pendingObjObjectIndex();
  const auto before = ui.project.capturePaintSnapshot(object, 0, int(PaintKind::Mmu));
  QTRY_VERIFY(ui.item("objColorLimit")->hasActiveFocus());
  QTest::keyClick(&ui.window, Qt::Key_Down);
  QTRY_COMPARE(ui.editor.pendingObjColors().size(), 2);
  const auto assigned = [&](int row) {
    const auto selected = ui.editor.objColorMapping()["selected"].toList().value(row).toInt();
    return ui.editor.objColorChoices()["ids"].toList().value(selected).toInt();
  };
  QVERIFY(ui.click("objColorTarget1"));
  QTRY_VERIFY(ui.item("objColorTarget1")->hasActiveFocus());
  QTest::keyClick(&ui.window, Qt::Key_Home);
  QTest::keyClick(&ui.window, Qt::Key_Return);
  QTRY_COMPARE(assigned(1), 0);
  QVERIFY(ui.click("objMix0"));
  QTRY_VERIFY(ui.searchable());
  QVERIFY(ui.click("mixedClearTarget"));
  QTRY_VERIFY(ui.ready());
  QVERIFY(ui.click("mixedFilamentOkButton"));
  QTRY_COMPARE(ui.config.filamentSlotCount(), 3);
  QCOMPARE(ui.editor.pendingObjColors().size(), 2);
  QCOMPARE(assigned(0), 3);
  QCOMPARE(assigned(1), 0);
  QVERIFY(ui.click("objMix1"));
  QVERIFY(ui.click("mixedMode1"));
  QVERIFY(ui.type("mixedTarget", "#0086D6"));
  QTRY_VERIFY(ui.searchable());
  QVERIFY(ui.click("mixedConfirmRolls"));
  QTRY_VERIFY(ui.searchable());
  QCOMPARE(ui.config.mixedFilamentSlotIndices(), QList<int>{3});
  QCOMPARE(assigned(0), 4);
  QCOMPARE(assigned(1), 0);
  QVERIFY(ui.click("mixedFilamentOkButton"));
  QCOMPARE(assigned(1), 3);
  QVERIFY(ui.click("objColorTarget1"));
  QTRY_VERIFY(ui.item("objColorTarget1")->hasActiveFocus());
  QTest::keyClick(&ui.window, Qt::Key_Home);
  QTest::keyClick(&ui.window, Qt::Key_Down);
  QTest::keyClick(&ui.window, Qt::Key_Return);
  QTRY_COMPARE(assigned(1), -1);
  QVERIFY(ui.click("objColorApply"));
  QTRY_VERIFY_WITH_TIMEOUT(ui.editor.pendingObjColors().isEmpty(), 30000);
  QCOMPARE(ui.config.mixedFilamentSlotIndices(), QList<int>{4});
  const auto painted = ui.project.capturePaintSnapshot(object, 0, int(PaintKind::Mmu));
  QVERIFY(painted != before);
  ui.editor.undo();
  QCOMPARE(ui.config.mixedFilamentSlotIndices(), QList<int>{3});
  QCOMPARE(ui.project.capturePaintSnapshot(object, 0, int(PaintKind::Mmu)), before);
  ui.editor.redo();
  QCOMPARE(ui.project.capturePaintSnapshot(object, 0, int(PaintKind::Mmu)), painted);

  QVERIFY(ui.editor.loadFile(path));
  QTRY_VERIFY_WITH_TIMEOUT(ui.item("objMix0") && ui.item("objMix0")->isVisible(), 30000);
  QVERIFY(ui.click("objMix0"));
  const auto previousColor = ui.config.filamentColourForSlot(0);
  QVERIFY(ui.editor.setFilamentColourForSlot(0, "#123456"));
  QTRY_VERIFY(ui.config.mixedEditor()->property("stale").toBool());
  QVERIFY(ui.editor.setFilamentColourForSlot(0, previousColor));
  QVERIFY(!ui.ready());
  QVERIFY(ui.click("mixedCancel"));
  QVERIFY(ui.click("objColorApply"));
  QTRY_VERIFY(!ui.editor.objColorMapping()["error"].toString().isEmpty());
  QVERIFY(ui.item("objColorStatus")->isVisible());
  QVERIFY(ui.click("objColorReset"));
  QVERIFY(ui.editor.objColorMapping()["error"].toString().isEmpty());
  QVERIFY(ui.click("objColorCancel"));
  QVERIFY2(ui.errors.messages().isEmpty(), qPrintable(ui.errors.messages().join(" | ")));
}

void QmlInteractiveUiTests::mixedGermanDarkWindow()
{
  auto *settings = qobject_cast<SettingsViewModel *>(backend_->settingsViewModel());
  QVERIFY(settings);
  const int oldLanguage = settings->languageIndex(), oldTheme = settings->themeIndex();
  const auto link = connect(backend_, &BackendContext::languageChanged, engine_, &QQmlApplicationEngine::retranslate);
  const auto restore = qScopeGuard([&] {
    settings->setLanguageIndex(oldLanguage);
    settings->setThemeIndex(oldTheme);
    disconnect(link);
  });
  settings->setLanguageIndex(4);
  settings->setThemeIndex(0);
  QTRY_COMPARE(settings->languageIndex(), 4);
  QCOMPARE(settings->language(), QString("Deutsch"));
  QTRY_COMPARE(backend_->qmlTheme(), QString("dark"));
  MixWindow ui;
  ui.config.setDisplayLanguage("de");
  QVERIFY(ui.open(engine_, {"#0086D6", "#EC008C", "#FFFFFF"}));
  QVERIFY(ui.click("addMixedFilamentButton"));
  QTRY_VERIFY(ui.ready());
  QCOMPARE(ui.window.width(), 1100);
  QCOMPARE(ui.item("mixedCancel")->property("text").toString(), QString("Abbrechen"));
  QVERIFY(ui.click("mixedThree"));
  QVERIFY(ui.click("mixedMode1"));
  QVERIFY(ui.type("mixedTarget", "#9484BD"));
  QTRY_VERIFY(ui.searchable());
  const auto candidates = ui.candidates();
  QVERIFY(std::any_of(candidates.cbegin(), candidates.cend(), [](const QVariant &row) {
    return row.toMap().value("description").toString().contains("Gelb");
  }));
  const auto capture = [&](const QString &file) {
    const auto image = grabRenderedFrame(&ui.window, file);
    return imageHasMultipleColors(image) && (shotsDir_.isEmpty()
        || QFileInfo(QDir(shotsDir_).filePath(file)).size() > 0);
  };
  QVERIFY(ui.ready());
  QVERIFY(ui.item("mixedTriangle")->isVisible());
  QVERIFY(capture("mix-1100-de-dark-recipe.png"));
  QVERIFY(ui.click("mixedClearTarget"));
  QVERIFY(ui.click("mixedTwo"));
  QVERIFY(ui.click("mixedFilamentGradientToggle"));
  QVERIFY(ui.drag("mixedFilamentCurveEditor", {.4, .6}, {.5, .2}));
  QVERIFY(capture("mix-1100-de-dark-gradient.png"));
  for (const auto &key : {"mixedFilamentOkButton", "mixedCancel", "mixedGradientWarning", "mixedEnableSublayers"}) {
    auto *item = ui.item(key);
    QVERIFY(item && item->isVisible());
    QVERIFY(QRectF(QPointF(), ui.window.size()).contains(item->mapRectToScene(item->boundingRect())));
  }
  QVERIFY2(ui.errors.messages().isEmpty(), qPrintable(ui.errors.messages().join(" | ")));
}


// Multi-nozzle batch B: the Plate Settings dialog on a 0.4+0.6mm two-extruder
// printer exposes the multi-nozzle mapping section (capability chips, mode
// selector, per-slot rows), Auto Assign fills the plate maps as one undoable
// step, a Manual-mode slot extruder change persists to PartPlate and undoes
// back, the LeftSidebar slot badge mirrors the resolved assignment live, and
// an IDEX/IQEX preset reveals the parallel-mode selector whose Copy pick
// writes the plate mode (zones resolve through the engine layout).
void QmlInteractiveUiTests::multiNozzlePlateMappingDialogFlow()
{
  const char *const harness = R"QML(
    import QtQuick
    import OWzx
    Item {
        id: root
        required property QtObject editorVm
        required property QtObject configVm
        width: 560; height: 900
        LeftSidebar {
            anchors.top: parent.top
            anchors.left: parent.left
            anchors.right: parent.right
            height: 400
            editorVm: root.editorVm
            configVm: root.configVm
        }
        PreparePlateDialogs {
            id: dialogs
            anchors.fill: parent
            editorVm: root.editorVm
            configVm: root.configVm
        }
        function openPlateSettings() { dialogs.openSettings(root, 0) }
        function openSecondPlateSettings() { dialogs.openSettings(root, 1) }
    }
  )QML";

  // Scratch identity so the injected user presets never leak across runs.
  const ScopedTestProfile profile;
  QVERIFY(profile.isValid());

  PresetService presets;
  ProjectService project;
  SliceService slice(&project);
  EditorViewModel editor(&project, &slice);
  ConfigViewModel config(&presets, &project);
  editor.setConfigViewModel(&config);
  UndoRedoManager undo;
  editor.setUndoRedoManager(&undo);

  QVERIFY(project.addPrimitiveToPlate(0) >= 0);
  editor.rebuildAndNotify();

  // Two printer presets: a plain mixed-diameter machine (0.4 + 0.6 mm) and an
  // IDEX/IQEX machine (2x1 tool grid with Copy/Mirror modes).
  QHash<QString, QVariant> mixedPreset;
  mixedPreset.insert(QStringLiteral("nozzle_diameter"), QVariantList{0.4, 0.6});
  QVERIFY(presets.createCustomPreset(PresetService::PrinterCat,
                                     QStringLiteral("Q10 Mixed Nozzle"), mixedPreset));
  QHash<QString, QVariant> idexPreset;
  idexPreset.insert(QStringLiteral("nozzle_diameter"), QVariantList{0.4, 0.4});
  idexPreset.insert(QStringLiteral("is_imex"), true);
  idexPreset.insert(QStringLiteral("imex_gantry_count"), 1);
  idexPreset.insert(QStringLiteral("imex_tools_per_gantry"), 2);
  idexPreset.insert(QStringLiteral("imex_tool_layout"), QStringLiteral("front-left"));
  idexPreset.insert(QStringLiteral("imex_nozzle_clearance_x"), 30.0);
  idexPreset.insert(QStringLiteral("imex_nozzle_clearance_y"), 30.0);
  idexPreset.insert(QStringLiteral("imex_carriage_margin"), 5.0);
  idexPreset.insert(QStringLiteral("imex_mode_names"), QStringList{QStringLiteral("Copy"),
                                                                  QStringLiteral("Mirror")});
  idexPreset.insert(QStringLiteral("imex_mode_active_tools"),
                    QStringList{QStringLiteral("0:P,1:C"), QStringLiteral("0:P,1:M")});
  idexPreset.insert(QStringLiteral("printable_area"),
                    QStringLiteral("0x0,220x0,220x220,0x220"));
  QVERIFY(presets.createCustomPreset(PresetService::PrinterCat,
                                     QStringLiteral("Q10 IDEX Machine"), idexPreset));

  const auto buildHarness = [&](QQuickWindow **windowOut, std::unique_ptr<QObject> *objOut,
                                QQuickItem **pageOut) {
    QQmlComponent comp(engine_);
    comp.setData(QByteArray(harness),
                 QUrl(QStringLiteral("qrc:/qml/OWzx/panels/prepare/MultiNozzleHarness.qml")));
    QVERIFY2(!comp.isError(), qPrintable(comp.errorString()));
    QQuickWindow *win = new QQuickWindow;
    win->resize(560, 900);
    std::unique_ptr<QObject> obj(comp.createWithInitialProperties(
        QVariantMap{{"editorVm", QVariant::fromValue<QObject *>(&editor)},
                    {"configVm", QVariant::fromValue<QObject *>(&config)}}));
    QVERIFY2(obj, qPrintable(comp.errorString()));
    QQuickItem *page = qobject_cast<QQuickItem *>(obj.get());
    QVERIFY(page != nullptr);
    page->setParentItem(win->contentItem());
    obj->setParent(win);
    obj.release();
    win->show();
    QTest::qWaitForWindowExposed(win);
    pumpWindow(win);
    *windowOut = win;
    *objOut = std::move(obj);
    *pageOut = page;
  };

  const auto findByObjectName = [](QQuickItem *root, const QString &name) -> QQuickItem * {
    QList<QQuickItem *> all;
    collectItems(root, all);
    for (QQuickItem *item : all)
      if (item->objectName() == name)
        return item;
    return nullptr;
  };

  // Selects `index` in a CxComboBox through a real popup click. The ListView
  // search stays INSIDE the popup's own item tree — the harness window hosts
  // other visible ListViews (the LeftSidebar params list), so a window-wide
  // walk would click the wrong one and dismiss the popup unselected.
  const auto pickComboIndex = [&](QQuickWindow *win, QQuickItem *combo, int index) {
    QVERIFY(clickItemCenter(win, combo));
    QVariant popupVar = combo->property("popup");
    QObject *popup = popupVar.value<QObject *>();
    QVERIFY(popup != nullptr);
    QTRY_VERIFY_WITH_TIMEOUT(popup->property("visible").toBool(), 2000);
    QQuickItem *listView = nullptr;
    if (QQuickItem *popupItem = popup->property("contentItem").value<QQuickItem *>()) {
      QList<QQuickItem *> popupItems;
      collectItems(popupItem, popupItems);
      for (QQuickItem *item : popupItems) {
        const QMetaObject *mo = item->metaObject();
        if (mo && mo->className() && std::strstr(mo->className(), "ListView") != nullptr
            && item->isVisible()) {
          listView = item;
          break;
        }
      }
    }
    QVERIFY2(listView != nullptr, "the combo popup must host a ListView");
    QQuickItem *entry = nullptr;
    QMetaObject::invokeMethod(listView, "itemAtIndex", Q_RETURN_ARG(QQuickItem *, entry),
                              Q_ARG(int, index));
    QVERIFY2(entry != nullptr && entry->isVisible(), "the popup entry must be instantiated");
    QVERIFY(clickItemCenter(win, entry));
    QTRY_VERIFY_WITH_TIMEOUT(!popup->property("visible").toBool(), 2000);
  };

  // The first non-empty Text inside `badge` (the badge label).
  const auto badgeText = [](QQuickItem *badge) -> QString {
    QString text;
    const std::function<void(QQuickItem *)> findText = [&](QQuickItem *item) {
      const QVariant t = item->property("text");
      if (t.isValid() && !t.toString().isEmpty() && text.isEmpty())
        text = t.toString();
      for (QQuickItem *child : item->childItems())
        findText(child);
    };
    findText(badge);
    return text;
  };

  // ── Mixed-diameter machine: the mapping section is live. ──
  config.setCurrentPrinterPreset(QStringLiteral("Q10 Mixed Nozzle"));
  QTRY_VERIFY_WITH_TIMEOUT(editor.multiNozzleProfileActive(), 4000);
  config.setExtruderCount(2);
  QCOMPARE(config.filamentSlotCount(), 2);
  QCoreApplication::processEvents();
  QTest::qWait(60);

  // The sidebar badges resolve per slot from the plate's default assignment
  // (slot i -> extruder min(i+1, N) with no explicit map).
  QQuickWindow *win = nullptr;
  std::unique_ptr<QObject> obj;
  QQuickItem *page = nullptr;
  buildHarness(&win, &obj, &page);

  QQuickItem *badge0 = nullptr;
  QTRY_VERIFY_WITH_TIMEOUT((badge0 = findByObjectName(page, QStringLiteral("filamentNozzleBadge0")),
                            badge0 && badge0->isVisible()), 4000);
  QQuickItem *badge1 = findByObjectName(page, QStringLiteral("filamentNozzleBadge1"));
  QVERIFY(badge1 != nullptr && badge1->isVisible());
  QCOMPARE(badgeText(badge0), QStringLiteral("E1 · 0.4"));
  QCOMPARE(badgeText(badge1), QStringLiteral("E2 · 0.6"));

  // ── Open the plate settings dialog: the section + rows render. Dialogs
  // open as popups whose content reparents to the window overlay (not the
  // harness page), so the dialog-scoped finds walk the window content. ──
  QVERIFY(QMetaObject::invokeMethod(page, "openPlateSettings"));
  pumpWindow(win);
  QQuickItem *dialogRoot = win->contentItem();
  QQuickItem *section = nullptr;
  QTRY_VERIFY_WITH_TIMEOUT(
      (section = findByObjectName(dialogRoot, QStringLiteral("multiNozzleSection"))), 4000);
  QVERIFY(section != nullptr && section->isVisible());
  QQuickItem *autoAssign = findByObjectName(dialogRoot, QStringLiteral("plateAutoAssignButton"));
  QVERIFY(autoAssign != nullptr && autoAssign->isVisible());
  // Both slot rows render their extruder selectors; the Auto-mode default
  // keeps them read-only (the Manual switch below enables them).
  QQuickItem *extruderSelector1 = findByObjectName(dialogRoot, QStringLiteral("plateExtruderSelector1"));
  QVERIFY2(extruderSelector1 != nullptr && extruderSelector1->isVisible(),
           "both slot rows must render their extruder selector");
  QVERIFY2(!extruderSelector1->isEnabled(),
           "the extruder selector stays read-only in the Auto mode default");

  // Auto Assign: the plate maps fill as one undoable step; the badges update.
  // Both extruders can reach the primitive, so the grouping heuristic lands
  // both slots on E1 (most-used tie -> lowest id).
  QVERIFY(clickItemCenter(win, autoAssign));
  QTRY_VERIFY_WITH_TIMEOUT((editor.plateFilamentMaps(0) == QList<int>{1, 1}), 4000);
  QVERIFY(undo.canUndo());

  // ── Manual mode: the slot extruder change persists + undoes. ──
  QQuickItem *mapModeCombo = findByObjectName(dialogRoot, QStringLiteral("plateMapModeCombo"));
  QVERIFY(mapModeCombo != nullptr && mapModeCombo->isVisible());
  pickComboIndex(win, mapModeCombo, 2);  // 手动（挤出机）
  QTRY_VERIFY_WITH_TIMEOUT(editor.resolvedFilamentMapMode() == 2, 4000);
  // The mode write refreshes the section (badges + rows re-read the viewmodel),
  // so the slot rows may have been rebuilt — re-find through the dialog root.
  QQuickItem *extruderSelector1Refreshed = nullptr;
  QTRY_VERIFY_WITH_TIMEOUT(
      (extruderSelector1Refreshed = findByObjectName(dialogRoot, QStringLiteral("plateExtruderSelector1")))
          && extruderSelector1Refreshed->isEnabled(), 4000);
  // Slot 1 moves from E1 (auto-assigned) to E2 through the real popup click.
  pickComboIndex(win, extruderSelector1Refreshed, 1);
  QTRY_VERIFY_WITH_TIMEOUT((editor.plateFilamentMaps(0) == QList<int>{1, 2}), 4000);
  QVERIFY(undo.canUndo());
  undo.undo();
  QCoreApplication::processEvents();
  QVERIFY2((editor.plateFilamentMaps(0) == QList<int>{1, 1}),
           "the manual slot edit must undo back to the auto-assigned map");
  QTRY_COMPARE(extruderSelector1Refreshed->property("currentIndex").toInt(), 0);
  undo.redo();
  QCoreApplication::processEvents();
  QVERIFY((editor.plateFilamentMaps(0) == QList<int>{1, 2}));
  QTRY_COMPARE(extruderSelector1Refreshed->property("currentIndex").toInt(), 1);
  undo.undo();
  QCoreApplication::processEvents();
  QVERIFY((editor.plateFilamentMaps(0) == QList<int>{1, 1}));

  // The LeftSidebar badge mirrors a live map edit without any dialog round-trip.
  editor.setPlateFilamentExtruderForSlot(0, 0, 2);  // slot 0 -> E2
  QCoreApplication::processEvents();
  QTRY_VERIFY_WITH_TIMEOUT(badgeText(badge0) == QStringLiteral("E2 · 0.6"), 4000);
  undo.undo();
  QCoreApplication::processEvents();
  QTRY_VERIFY_WITH_TIMEOUT(badgeText(badge0) == QStringLiteral("E1 · 0.4"), 4000);

  // ── IDEX/IQEX machine: the parallel-mode selector appears and writes. ──
  config.setCurrentPrinterPreset(QStringLiteral("Q10 IDEX Machine"));
  QTRY_VERIFY_WITH_TIMEOUT(editor.imexParallelAvailable(), 4000);
  QCOMPARE(editor.imexParallelModes(),
           (QStringList{QStringLiteral("primary"), QStringLiteral("Copy"),
                        QStringLiteral("Mirror")}));
  // Close the still-open plate settings dialog first — openPlateSettings
  // stacks a fresh dialog, and the stale one's combo would shadow the new.
  QTest::keyClick(win, Qt::Key_Escape);
  QCoreApplication::processEvents();
  QTest::qWait(80);
  // The mode combo lives inside the dialog; reopen it under the new preset.
  QVERIFY(QMetaObject::invokeMethod(page, "openPlateSettings"));
  pumpWindow(win);
  QQuickItem *imexCombo = nullptr;
  QTRY_VERIFY_WITH_TIMEOUT(
      (imexCombo = findByObjectName(win->contentItem(), QStringLiteral("plateImexModeCombo"))),
      4000);
  QVERIFY(imexCombo != nullptr && imexCombo->isVisible());
  QCOMPARE(imexCombo->property("currentIndex").toInt(), 0);  // primary
  pickComboIndex(win, imexCombo, 1);  // Copy (the roster entry's exact name)
  QTRY_VERIFY_WITH_TIMEOUT(editor.plateImexMode(0) == QStringLiteral("Copy"), 4000);
  QCOMPARE(editor.effectiveImexParallelMode(), QStringLiteral("Copy"));
  // The engine zone layout resolves for the configured 220x220 bed: the copy
  // strip is the right half (x 110..220 full height).
  QVERIFY(!editor.imexParallelZones().isEmpty());
  bool sawCopyStrip = false;
  for (const QVariant &entry : editor.imexParallelZones()) {
    const QVariantMap rect = entry.toMap();
    if (rect.value(QStringLiteral("kind")).toString() == QStringLiteral("copy")
        && qFuzzyCompare(rect.value(QStringLiteral("x0")).toDouble(), 110.0)
        && qFuzzyCompare(rect.value(QStringLiteral("x1")).toDouble(), 220.0))
      sawCopyStrip = true;
  }
  QVERIFY2(sawCopyStrip, "the Copy mode must resolve the right-half zone strip");
  // Switching back to primary clears the zones (single-carriage geometry).
  editor.setPlateImexMode(0, QStringLiteral("primary"));
  QCoreApplication::processEvents();
  QTRY_VERIFY_WITH_TIMEOUT(editor.imexParallelZones().isEmpty(), 4000);

  QTest::keyClick(win, Qt::Key_Escape);
  pumpWindow(win);
  QVERIFY(project.addPlate());
  if (editor.currentPlateIndex() != 0)
    QVERIFY(project.setCurrentPlateIndex(0));
  QVERIFY(editor.setPlateFilamentMapMode(1, 3));
  QVERIFY(editor.setPlateImexMode(1, QStringLiteral("Mirror")));
  QCOMPARE(editor.currentPlateIndex(), 0);
  QVERIFY(QMetaObject::invokeMethod(page, "openSecondPlateSettings"));
  pumpWindow(win);
  auto *secondMap = findByObjectName(dialogRoot, "plateMapModeCombo");
  auto *secondMode = findByObjectName(dialogRoot, "plateImexModeCombo");
  QVERIFY(secondMap && secondMode);
  auto *secondSlot = findByObjectName(dialogRoot, "plateExtruderSelector1");
  QVERIFY(secondSlot);
  QTRY_COMPARE(secondSlot->property("currentIndex").toInt(), 1);
  QVERIFY(editor.plateFilamentMaps(1).isEmpty());
  QTRY_COMPARE(secondMap->property("currentIndex").toInt(), 3);
  QTRY_COMPARE(secondMode->property("currentIndex").toInt(), 2);
  if (!shotsDir_.isEmpty())
    QVERIFY(win->grabWindow().save(QDir(shotsDir_).filePath("plate-second-idex.png")));
  pickComboIndex(win, secondMode, 1);
  QTRY_COMPARE(editor.plateImexMode(1), QStringLiteral("Copy"));
  QCOMPARE(editor.plateImexMode(0), QStringLiteral("primary"));

  win->hide();
  win->deleteLater();
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}


// W3: with three filament slots the process settings' support_filament row
// renders the runtime candidates as a read-only CxComboBox carrying the slot
// colour chips (upstream DynamicFilamentList + get_extruder_color_icons,
// Plater.cpp:1346-1348), not a spin / numeric editor; a real click on the
// popup lands the write through the hand-edit path and dirties the print
// tier.
void QmlInteractiveUiTests::supportFilamentRowIsAComboBoxWithColorChips()
{
  const char *harness = R"QML(
    import QtQuick
    import OWzx
    Item {
        id: root
        required property QtObject optionModel
        width: 720; height: 560

        ConfigOptionFilterProxy {
            id: supportProxy
            sourceModel: root.optionModel
            group: "Filament for Supports"
            viewMode: 2
        }

        Column {
            id: rows
            width: parent.width
            Repeater {
                model: supportProxy
                delegate: Item {
                    id: supportRowDelegate
                    required property int index
                    required property int optIdx
                    required property string optType
                    required property string optKey
                    required property string displayLabel
                    required property var optValue
                    required property double optMin
                    required property double optMax
                    required property double optStep
                    required property bool optReadonly
                    required property bool optEnabled
                    required property bool optMultiline
                    required property string optLineHead
                    required property string optLineLabel
                    required property bool optDirty
                    required property string optTooltip
                    required property string optUnit
                    required property string optSidetext
                    required property bool optNullable
                    required property bool optIsVector
                    required property var optEnumLabels
                    required property var optEnumValues
                    required property var optEnumColors
                    required property string valueSource

                    width: root.width
                    height: supportRow.totalHeight

                    OptionRow {
                        id: supportRow
                        anchors.left: parent.left
                        anchors.right: parent.right
                        optionModel: root.optionModel
                        optIdx: supportRowDelegate.optIdx
                        rowIndex: supportRowDelegate.index
                        compact: true
                        compactLabelWidth: 210
                        compactFieldWidth: 119
                        compactEnumWidth: 190
                        valueSource: supportRowDelegate.valueSource
                        oType: supportRowDelegate.optType
                        oKey: supportRowDelegate.optKey
                        oLabel: supportRowDelegate.optLineHead !== "" ? supportRowDelegate.optLineLabel : supportRowDelegate.displayLabel
                        lineHead: supportRowDelegate.optLineHead
                        lineViewMode: 2
                        oVal: supportRowDelegate.optValue
                        oMin: supportRowDelegate.optMin
                        oMax: supportRowDelegate.optMax
                        oStep: supportRowDelegate.optStep
                        oRO: supportRowDelegate.optReadonly
                        oEnabled: supportRowDelegate.optEnabled
                        oMultiline: supportRowDelegate.optMultiline
                        oDirty: supportRowDelegate.optDirty
                        oTip: supportRowDelegate.optTooltip
                        oUnit: supportRowDelegate.optUnit
                        oSidetext: supportRowDelegate.optSidetext
                        oNullable: supportRowDelegate.optNullable
                        oIsVector: supportRowDelegate.optIsVector
                        oEnumLabels: supportRowDelegate.optEnumLabels
                        oEnumValues: supportRowDelegate.optEnumValues
                        oEnumColors: supportRowDelegate.optEnumColors
                    }
                }
            }
        }
    }
  )QML";

  // The Backend singleton shares the app PresetService; switch to a scratch
  // identity with a fresh preset tree (same isolation as the merge
  // window test).
  const ScopedTestProfile profile;
  QVERIFY(profile.isValid());

  QObject *cfgVm = backend_->property("configViewModel").value<QObject *>();
  QVERIFY(cfgVm != nullptr);

  // A typed slot 0 preset so the label leg reads a real filament type, and
  // distinct project-level slot colours for the chip leg.
  bool ok = false;
  const QVariantMap plaOverrides{
      {QStringLiteral("filament_type"), QStringList{QStringLiteral("PLA")}}};
  QVERIFY(QMetaObject::invokeMethod(cfgVm, "createPresetFromBase", Q_RETURN_ARG(bool, ok),
                                    Q_ARG(int, 1), Q_ARG(QString, QStringLiteral("W3 PLA")),
                                    Q_ARG(QString, QStringLiteral("Creality Generic PLA")),
                                    Q_ARG(QVariantMap, plaOverrides),
                                    Q_ARG(bool, false)));
  QVERIFY(ok);
  QVERIFY(QMetaObject::invokeMethod(cfgVm, "requestCurrentFilamentPreset",
                                    Q_RETURN_ARG(bool, ok),
                                    Q_ARG(QString, QStringLiteral("W3 PLA"))));
  QVERIFY(ok);
  QMetaObject::invokeMethod(cfgVm, "setExtruderCount", Q_ARG(int, 3));
  int slotCount = 0;
  QVERIFY(QMetaObject::invokeMethod(cfgVm, "filamentSlotCount", Q_RETURN_ARG(int, slotCount)));
  QCOMPARE(slotCount, 3);
  QVERIFY(QMetaObject::invokeMethod(cfgVm, "setFilamentColourForSlot", Q_RETURN_ARG(bool, ok),
                                    Q_ARG(int, 0), Q_ARG(QString, QStringLiteral("#FF0000"))));
  QVERIFY(QMetaObject::invokeMethod(cfgVm, "setFilamentColourForSlot", Q_RETURN_ARG(bool, ok),
                                    Q_ARG(int, 1), Q_ARG(QString, QStringLiteral("#00FF00"))));
  QVERIFY(QMetaObject::invokeMethod(cfgVm, "setFilamentColourForSlot", Q_RETURN_ARG(bool, ok),
                                    Q_ARG(int, 2), Q_ARG(QString, QStringLiteral("#0000FF"))));
  QVERIFY(!cfgVm->property("isPrintPresetDirty").toBool());

  QQmlComponent comp(engine_);
  comp.setData(QByteArray(harness),
               QUrl(QStringLiteral("qrc:/qml/OWzx/dialogs/SupportRowHarness.qml")));
  QVERIFY2(!comp.isError(), qPrintable(comp.errorString()));
  QQuickWindow *win = new QQuickWindow;
  win->resize(720, 560);
  std::unique_ptr<QObject> obj(comp.createWithInitialProperties(
      QVariantMap{{"optionModel", QVariant::fromValue<QObject *>(
                                      cfgVm->property("printOptions").value<QObject *>())}}));
  QVERIFY2(obj, qPrintable(comp.errorString()));
  QQuickItem *page = qobject_cast<QQuickItem *>(obj.get());
  QVERIFY(page != nullptr);
  page->setParentItem(win->contentItem());
  obj->setParent(win);
  obj.release();
  win->show();
  QTest::qWaitForWindowExposed(win);
  pumpWindow(win);

  // Upstream greys the support_filament field until support is on
  // (ConfigManipulation::toggle_print_fff_options); turn support on through
  // the model write path so the row becomes editable.
  auto *printModel = qobject_cast<ConfigOptionModel *>(
      cfgVm->property("printOptions").value<QObject *>());
  QVERIFY(printModel != nullptr);
  printModel->setValueForKey(QStringLiteral("enable_support"), true);
  pumpWindow(win);

  QQuickItem *supportRowItem = findOptionRowFor(page, QStringLiteral("support_filament"));
  QVERIFY2(supportRowItem != nullptr, "support_filament OptionRow must render");
  QCOMPARE(supportRowItem->property("oType").toString(), QStringLiteral("enum"));

  // No spin / numeric editor inside the row: the runtime list is a
  // non-editable combo (Field.cpp Choice registered list rendering).
  QVERIFY2(findFirstByClassName(supportRowItem, "CxSpinBox") == nullptr,
           "support_filament must not render a spin editor");
  QVERIFY2(findFirstByClassName(supportRowItem, "CxNumericEdit") == nullptr,
           "support_filament must not render a numeric editor");

  QQuickItem *combo = findFirstByClassName(supportRowItem, "CxComboBox");
  QVERIFY2(combo != nullptr, "support_filament must render a CxComboBox");
  QVERIFY(combo->isVisible());
  QCOMPARE(combo->property("count").toInt(), 4);
  QStringList labels;
  const QVariantList modelList = combo->property("model").toList();
  for (const QVariant &entry : modelList)
    labels.append(entry.toString());
  QCOMPARE(labels.size(), 4);
  QCOMPARE(labels.at(0), QStringLiteral("默认"));
  QCOMPARE(labels.at(1), QStringLiteral("PLA"));
  const QList<QVariant> swatchColors = combo->property("swatchColors").toList();
  QCOMPARE(swatchColors.size(), 4);
  QCOMPARE(swatchColors.at(0).toString(), QString());
  QCOMPARE(swatchColors.at(1).toString(), QStringLiteral("#FF0000"));
  QCOMPARE(swatchColors.at(2).toString(), QStringLiteral("#00FF00"));
  QCOMPARE(swatchColors.at(3).toString(), QStringLiteral("#0000FF"));
  const QList<QVariant> swatchLabels = combo->property("swatchLabels").toList();
  QCOMPARE(swatchLabels.size(), 4);
  QCOMPARE(swatchLabels.at(2).toString(), QStringLiteral("2"));

  // Real click: open the popup, then click the slot-2 entry.
  QVERIFY(clickItemCenter(win, combo));
  QVariant popupVar = combo->property("popup");
  QObject *popup = popupVar.value<QObject *>();
  QVERIFY(popup != nullptr);
  QTRY_VERIFY_WITH_TIMEOUT(popup->property("visible").toBool(), 2000);
  QQuickItem *listView = nullptr;
  {
    // The popup reparents to the window content, not the harness page.
    QList<QQuickItem *> winItems;
    collectItems(win->contentItem(), winItems);
    for (QQuickItem *item : winItems)
    {
      const QMetaObject *mo = item->metaObject();
      if (mo && mo->className() && std::strstr(mo->className(), "ListView") != nullptr
          && item->isVisible())
      {
        listView = item;
        break;
      }
    }
  }
  QVERIFY2(listView != nullptr, "the combo popup must host a ListView");
  QQuickItem *entry = nullptr;
  QMetaObject::invokeMethod(listView, "itemAtIndex", Q_RETURN_ARG(QQuickItem *, entry), Q_ARG(int, 2));
  QVERIFY2(entry != nullptr && entry->isVisible(), "popup entry 2 must be instantiated");
  // The chip row renders for the slot entries (one SwatchChip per colour).
  QList<QQuickItem *> entryItems;
  collectItems(entry, entryItems);
  int chipCount = 0;
  for (QQuickItem *item : entryItems)
  {
    const QMetaObject *mo = item->metaObject();
    if (mo && mo->className() && std::strstr(mo->className(), "SwatchChip") != nullptr
        && item->isVisible())
      ++chipCount;
  }
  QVERIFY2(chipCount >= 1, "the slot entry must render its colour chip");
  QVERIFY(clickItemCenter(win, entry));
  QTRY_VERIFY_WITH_TIMEOUT(!popup->property("visible").toBool(), 2000);

  QCOMPARE(combo->property("currentIndex").toInt(), 2);
  QVERIFY(cfgVm->property("isPrintPresetDirty").toBool());
  bool foundKey = false;
  int modified = 0;
  QVERIFY(QMetaObject::invokeMethod(cfgVm, "tierModifiedCount", Q_RETURN_ARG(int, modified),
                                    Q_ARG(QString, QStringLiteral("print"))));
  for (int i = 0; i < modified; ++i)
  {
    QString key;
    QVERIFY(QMetaObject::invokeMethod(cfgVm, "tierModifiedKey", Q_RETURN_ARG(QString, key),
                                      Q_ARG(QString, QStringLiteral("print")), Q_ARG(int, i)));
    if (key == QStringLiteral("support_filament"))
      foundKey = true;
  }
  QVERIFY2(foundKey, "the click must land support_filament as a print-tier edit");

  cfgVm->setProperty("userMode", 0);
  win->hide();
  win->deleteLater();
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

// W4: the real rename chain (row edit button -> preset edit menu ->
// rename dialog -> configVm.renamePreset) keeps the candidates consistent:
// the sidebar combo shows the new name and the runtime dropdown still
// resolves the same filament types on the next event loop.
void QmlInteractiveUiTests::filamentComboUpdatesAfterRenameThroughSettingsUi()
{
  const char *harness = R"QML(
    import QtQuick
    import OWzx
    Item {
        id: root
        required property QtObject editorVm
        required property QtObject configVm
        width: 460; height: 720
        LeftSidebar {
            anchors.fill: parent
            editorVm: root.editorVm
            configVm: root.configVm
        }
    }
  )QML";

  const ScopedTestProfile profile;
  QVERIFY(profile.isValid());

  PresetService presets;
  ProjectService project;
  SliceService slice(&project);
  EditorViewModel editor(&project, &slice);
  ConfigViewModel config(&presets, &project);
  editor.setConfigViewModel(&config);

  // A plain printer preset closes the SEMM action-menu gate so the row edit
  // button goes straight to the preset edit menu (the rename chain under
  // test, LeftSidebar.qml onClicked).
  {
    QHash<QString, QVariant> plainPreset;
    plainPreset.insert(QStringLiteral("nozzle_diameter"), 0.4);
    QVERIFY(presets.createCustomPreset(PresetService::PrinterCat,
                                       QStringLiteral("W4 Plain Machine"), plainPreset));
    QVERIFY(config.requestCurrentPrinterPreset(QStringLiteral("W4 Plain Machine")));
  }

  auto makeFilament = [&](const QString &name, const QString &type) {
    QHash<QString, QVariant> v;
    v.insert(QStringLiteral("filament_type"), QStringList{type});
    return presets.createCustomPreset(PresetService::FilamentCat, name, v);
  };
  QVERIFY(makeFilament(QStringLiteral("W4 PLA"), QStringLiteral("PLA")));
  QVERIFY(makeFilament(QStringLiteral("W4 PETG"), QStringLiteral("PETG")));
  QVERIFY(config.requestCurrentFilamentPreset(QStringLiteral("W4 PLA")));
  QMetaObject::invokeMethod(&config, "setExtruderCount", Q_ARG(int, 3));
  QVERIFY(config.requestFilamentPresetForSlot(1, QStringLiteral("W4 PETG")));
  QVERIFY(!config.filamentActionMenuAvailable());

  QQmlComponent comp(engine_);
  comp.setData(QByteArray(harness),
               QUrl(QStringLiteral("qrc:/qml/OWzx/panels/prepare/LeftSidebarHarness.qml")));
  QVERIFY2(!comp.isError(), qPrintable(comp.errorString()));
  QQuickWindow *win = new QQuickWindow;
  win->resize(460, 720);
  std::unique_ptr<QObject> obj(comp.createWithInitialProperties(
      QVariantMap{{"editorVm", QVariant::fromValue<QObject *>(&editor)},
                  {"configVm", QVariant::fromValue<QObject *>(&config)}}));
  QVERIFY2(obj, qPrintable(comp.errorString()));
  QQuickItem *page = qobject_cast<QQuickItem *>(obj.get());
  QVERIFY(page != nullptr);
  page->setParentItem(win->contentItem());
  obj->setParent(win);
  obj.release();
  win->show();
  QTest::qWaitForWindowExposed(win);
  pumpWindow(win);

  // Candidates before the rename: the runtime dropdown reads the types, and
  // the slot mapping points at the still-current names.
  auto *printModel = qobject_cast<ConfigOptionModel *>(config.printOptions());
  QVERIFY(printModel);
  const int supRow = printModel->indexOfKey(QStringLiteral("support_filament"));
  QVERIFY(supRow >= 0);
  QCOMPARE(printModel->optEnumLabelsList(supRow),
           (QStringList{QStringLiteral("默认"), QStringLiteral("PLA"), QStringLiteral("PETG"),
                        QStringLiteral("PLA")}));

  // Real chain: row edit button (non-SEMM gate goes straight to the preset
  // edit menu) -> rename entry -> dialog. The row edit buttons carry
  // objectName filamentRowEditButton<i>.
  QQuickItem *rowEdit = nullptr;
  {
    QList<QQuickItem *> all;
    collectItems(page, all);
    for (QQuickItem *item : all)
      if (item->objectName() == QStringLiteral("filamentRowEditButton0"))
        rowEdit = item;
  }
  QVERIFY2(rowEdit != nullptr && rowEdit->isVisible(), "row 0 edit button must render");
  QVERIFY(clickItemCenter(win, rowEdit));
  QObject *presetMenu = win->findChild<QObject *>(QStringLiteral("presetEditMenu"));
  QVERIFY2(presetMenu != nullptr, "the preset edit menu must be instantiated");
  QTRY_VERIFY_WITH_TIMEOUT(presetMenu->property("visible").toBool(), 2000);

  QQuickItem *renameEntry = nullptr;
  {
    const int count = presetMenu->property("count").toInt();
    for (int i = 0; i < count; ++i)
    {
      QQuickItem *item = nullptr;
      if (!QMetaObject::invokeMethod(presetMenu, "itemAt", Q_RETURN_ARG(QQuickItem *, item),
                                     Q_ARG(int, i)))
        continue;
      if (item && item->isVisible()
          && item->property("text").toString().contains(QStringLiteral("重命名")))
      {
        renameEntry = item;
        break;
      }
    }
  }
  QVERIFY2(renameEntry != nullptr, "the rename entry must be listed");
  QVERIFY(clickItemCenter(win, renameEntry));

  QObject *renameDialog = win->findChild<QObject *>(QStringLiteral("renamePresetDialog"));
  QVERIFY2(renameDialog != nullptr, "the rename dialog must be instantiated");
  QTRY_VERIFY_WITH_TIMEOUT(renameDialog->property("visible").toBool(), 2000);
  // The dialog is a Popup wrapper: walk its contentItem for the text input
  // (the dialog names the field only by id, and the sidebar's own search
  // field must not match).
  QQuickItem *dialogContent =
      renameDialog->property("contentItem").value<QQuickItem *>();
  QVERIFY2(dialogContent != nullptr, "the rename dialog must host a content item");
  QList<QQuickItem *> dialogItems;
  collectItems(dialogContent, dialogItems);
  QQuickItem *nameField = nullptr;
  for (QQuickItem *item : dialogItems)
  {
    const QMetaObject *mo = item->metaObject();
    if (mo && mo->className() && std::strstr(mo->className(), "CxTextField") != nullptr)
    {
      nameField = item;
      break;
    }
  }
  QVERIFY2(nameField != nullptr, "the rename field must render");
  nameField->setProperty("text", QStringLiteral("W4 PLA Renamed"));
  // Accept through the dialog's real handler (the same onAccepted the
  // Return key's onAccepted -> accept() path drives).
  QVERIFY(QMetaObject::invokeMethod(renameDialog, "accept"));
  QCoreApplication::processEvents();
  QTest::qWait(60);

  // The rename went through configVm.renamePreset: the slot follows the new
  // name and the sidebar combo model refreshes.
  QString slotPreset;
  QVERIFY(QMetaObject::invokeMethod(&config, "filamentPresetForSlot",
                                    Q_RETURN_ARG(QString, slotPreset), Q_ARG(int, 0)));
  QCOMPARE(slotPreset, QStringLiteral("W4 PLA Renamed"));
  const QVariantList decorated = config.property("decoratedFilamentPresetNames").toList();
  QStringList decoratedNames;
  for (const QVariant &entry : decorated)
    decoratedNames.append(entry.toString());
  QVERIFY2(decoratedNames.join(QLatin1Char('|'))
               .contains(QStringLiteral("W4 PLA Renamed")),
           "the sidebar combo model must show the renamed preset");
  // The runtime dropdown stays consistent after the queued preset-store
  // refresh: same type labels, no stale name anywhere.
  QCoreApplication::processEvents();
  QTest::qWait(30);
  QCoreApplication::processEvents();
  QCOMPARE(printModel->optEnumLabelsList(supRow),
           (QStringList{QStringLiteral("默认"), QStringLiteral("PLA"), QStringLiteral("PETG"),
                        QStringLiteral("PLA")}));
  QCOMPARE(printModel->optEnumColorsList(supRow).size(), 4);

  win->hide();
  win->deleteLater();
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

void QmlInteractiveUiTests::assemblyViewDragBehavior()
{
#ifndef HAS_LIBSLIC3R
  QSKIP("assembly drag behavior requires libslic3r");
#else
  // Pin AssembleView contract (Selection.cpp assemble branch +
  // GLGizmoMove): dragging a part on the assembly canvas writes the
  // per-instance ASSEMBLE transform only (bed placement untouched), live
  // during the drag, committed as one undoable move on release, and
  // persisted in the project (<assemble> block). The VM entries driven
  // here (beginGizmoMoveDrag / applyGizmoMoveDelta / endGizmoMoveDrag)
  // are exactly the slots PrepareViewportBridge forwards viewport gizmo
  // drag signals to; AssemblePage hosts them in a real window.
  ProjectService project;
  SliceService slice(&project);
  EditorViewModel editor(&project, &slice);
  UndoRedoManager undo;
  editor.setUndoRedoManager(&undo);

  QQmlComponent comp(engine_, QUrl(QStringLiteral("qrc:/qml/OWzx/pages/AssemblePage.qml")));
  QVERIFY2(!comp.isError(), qPrintable(comp.errorString()));
  QQuickWindow *win = new QQuickWindow;
  win->resize(1200, 800);
  std::unique_ptr<QObject> obj(comp.createWithInitialProperties(
      QVariantMap{{"editorVm", QVariant::fromValue<QObject *>(&editor)},
                  {"configVm", vmProp("configViewModel")}}));
  QVERIFY2(obj, qPrintable(comp.errorString()));
  auto *page = qobject_cast<QQuickItem *>(obj.get());
  QVERIFY(page != nullptr);
  page->setParentItem(win->contentItem());
  obj->setParent(win);
  obj.release();
  page->setWidth(1200);
  page->setHeight(800);
  win->show();
  QTest::qWaitForWindowExposed(win);
  QCoreApplication::processEvents();
  QTest::qWait(200);
  QCoreApplication::processEvents();

  QVERIFY(editor.addPrimitiveToPlate(0));
  QVERIFY(editor.addPrimitiveToPlate(0));
  editor.rebuildAndNotify();
  QCOMPARE(project.modelCount(), 2);

  // Assemble canvas: drag routes to the assemble transform.
  editor.setActiveCanvasType(2);
  QCOMPARE(editor.activeCanvasType(), 2);
  const QVector3D bedBefore = project.objectPosition(0);
  const QVector3D startOff = project.assembleOffset(0);

  editor.selectObject(0);
  editor.beginGizmoMoveDrag();
  editor.applyGizmoMoveDelta(5.0f, -3.0f, 2.0f);
  QCoreApplication::processEvents();
  const QVector3D midOff = project.assembleOffset(0);
  QVERIFY2(std::abs(midOff.x() - (startOff.x() + 5.0f)) < 0.01
               && std::abs(midOff.y() - (startOff.y() - 3.0f)) < 0.01
               && std::abs(midOff.z() - (startOff.z() + 2.0f)) < 0.01,
           qPrintable(QStringLiteral("live drag must move assemble offset, got (%1,%2,%3)")
                          .arg(midOff.x()).arg(midOff.y()).arg(midOff.z())));
  // Bed placement is a different scope: untouched by the assemble drag.
  QCOMPARE(project.objectPosition(0), bedBefore);
  editor.applyGizmoMoveDelta(1.0f, 1.0f, 1.0f);
  editor.endGizmoMoveDrag();
  const QVector3D finalOff = project.assembleOffset(0);
  QVERIFY2(std::abs(finalOff.x() - (startOff.x() + 6.0f)) < 0.01
               && std::abs(finalOff.y() - (startOff.y() - 2.0f)) < 0.01
               && std::abs(finalOff.z() - (startOff.z() + 3.0f)) < 0.01,
           "committed assemble offset must equal start + accumulated delta");

  // One coalesced undo for the whole drag; redo re-applies it.
  editor.undo();
  QCoreApplication::processEvents();
  QCOMPARE(project.assembleOffset(0), startOff);
  editor.redo();
  QCoreApplication::processEvents();
  QCOMPARE(project.assembleOffset(0), finalOff);

  // Mid-drag Esc-equivalent (selection cleared by the keyboard handler
  // path): further deltas stop applying; release commits only what was
  // applied before the clear (pin: Esc deselects, drag commits on release).
  editor.selectObject(0);
  editor.beginGizmoMoveDrag();
  editor.applyGizmoMoveDelta(2.0f, 0.0f, 0.0f);
  const QVector3D afterFirst = project.assembleOffset(0);
  editor.clearObjectSelection();
  editor.applyGizmoMoveDelta(5.0f, 0.0f, 0.0f);
  QCOMPARE(project.assembleOffset(0), afterFirst);
  editor.endGizmoMoveDrag();
  QCOMPARE(project.assembleOffset(0), afterFirst);
  editor.undo();
  QCoreApplication::processEvents();
  QCOMPARE(project.assembleOffset(0), finalOff);
  editor.redo();
  QCoreApplication::processEvents();
  QCOMPARE(project.assembleOffset(0), afterFirst);

  // Failure leg: drag with no selection is inert (no crash, no offset drift,
  // no undo entry consumed).
  editor.clearObjectSelection();
  editor.beginGizmoMoveDrag();
  editor.applyGizmoMoveDelta(9.0f, 9.0f, 9.0f);
  editor.endGizmoMoveDrag();
  QCOMPARE(project.assembleOffset(0), afterFirst);

  // View switch: assemble pose persists across canvas scopes and never
  // leaks into bed placement.
  editor.setActiveCanvasType(0);
  QCOMPARE(project.assembleOffset(0), afterFirst);
  QCOMPARE(project.objectPosition(0), bedBefore);
  editor.setActiveCanvasType(2);
  QCOMPARE(project.assembleOffset(0), afterFirst);

  // Persistence: assemble pose survives save/reopen.
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString saved = tempDir.filePath(QStringLiteral("assembly_drag.3mf"));
  QVERIFY(project.saveProject(saved));
  ProjectService reopened;
  QSignalSpy loadSpy(&reopened, &ProjectService::loadFinished);
  QVERIFY(reopened.loadFile(saved));
  QTRY_COMPARE_WITH_TIMEOUT(loadSpy.count(), 1, 30000);
  QVERIFY2(loadSpy.last().at(0).toBool(), qPrintable(reopened.lastError()));
  QCOMPARE(reopened.assembleOffset(0), afterFirst);
  // Bed position is re-seeded by the loader's plate layout on reopen
  // (pre-existing loader behavior, unrelated to assemble scope); only
  // the assemble pose is asserted across the round-trip.

  win->hide();
  win->deleteLater();
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
#endif
}

bool QmlInteractiveUiTests::acceptOpenDialog(QObject *dialog, const QUrl &pick)
{
  // The QtQuick dialogs only accept while open. A FileDialog must have taken
  // its preset as the current pick; what was accepted is read back after.
  const char *selectedProperty = isFolderDialog(dialog) ? "selectedFolder" : "selectedFile";
  if (!waitUntil([&]() { return dialog->property("visible").toBool(); }, 5000)) {
    qWarning() << dialog->objectName() << "did not open";
    return false;
  }
  if (!isFolderDialog(dialog)
      && !waitUntil([&]() { return dialog->property("currentFile").toUrl() == pick; }, 5000)) {
    qWarning() << dialog->objectName() << "unexpected current file"
               << dialog->property("currentFile").toUrl().fileName() << "expected" << pick.fileName();
    return false;
  }
  if (!QMetaObject::invokeMethod(dialog, "accept"))
    return false;
  if (!waitUntil([&]() { return !dialog->property("visible").toBool(); }, 5000)) {
    qWarning() << dialog->objectName() << "did not close after accept";
    return false;
  }
  const QUrl accepted = dialog->property(selectedProperty).toUrl();
  if (accepted != pick)
    qWarning() << dialog->objectName() << "accepted" << accepted.fileName() << "expected" << pick.fileName();
  return accepted == pick;
}

QQuickWindow *QmlInteractiveUiTests::loadMainWindow()
{
  // The shell comes up with the first-run ConfigWizard over it, which is
  // modal and would take every mouse click.
  backend_->setProperty("configWizardCompleted", true);
  pageBeforeMainWindow_ = backend_->property("currentPage").toInt();
  const int rootsBefore = engine_->rootObjects().size();
  engine_->loadFromModule(QStringLiteral("OWzx"), QStringLiteral("Main"));
  if (engine_->rootObjects().size() != rootsBefore + 1)
    return nullptr;
  auto *window = qobject_cast<QQuickWindow *>(engine_->rootObjects().constLast());
  if (!window)
    return nullptr;
  window->show();
  QTest::qWaitForWindowExposed(window);
  // The shell opens maximized, and the offscreen platform gives that window
  // no geometry: real clicks would never reach its items. Windowed at the
  // harness viewport instead.
  window->setVisibility(QWindow::Windowed);
  window->resize(kViewportWidth, kViewportHeight);
  // Let the deferred UI build: the Plater carries the Preview page.
  waitUntil([&]() {
    return window->findChild<QObject *>(QStringLiteral("toolpathsObjDialog")) != nullptr;
  }, 15000);
  QCoreApplication::processEvents();
  return window;
}

void QmlInteractiveUiTests::releaseMainWindow(QQuickWindow *window)
{
  backend_->requestSelectTab(pageBeforeMainWindow_);
  window->hide();
  window->deleteLater();
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  QCoreApplication::processEvents();
}

bool QmlInteractiveUiTests::clickFileMenuPath(QQuickWindow *window, const QStringList &path)
{
  // Real clicks, the way a user walks the menu: the File button, then each
  // step in order -- a submenu title or an item text.
  auto clickItem = [window](QQuickItem *item) -> bool {
    if (!item || !item->isVisible())
      return false;
    const QPointF centre = item->mapToScene(QPointF(item->width() / 2, item->height() / 2));
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centre.toPoint());
    QTest::qWait(40);
    QCoreApplication::processEvents();
    return true;
  };
  auto itemText = [](QObject *item) {
    return item->property("text").toString().section(QLatin1Char('\t'), 0, 0).trimmed();
  };
  auto menuHas = [&itemText](QObject *menu, const QString &text) -> QQuickItem * {
    const int count = menu->property("count").toInt();
    for (int i = 0; i < count; ++i) {
      QQuickItem *item = nullptr;
      if (!QMetaObject::invokeMethod(menu, "itemAt", Q_RETURN_ARG(QQuickItem *, item), Q_ARG(int, i)))
        continue;
      if (item && itemText(item) == text)
        return item;
    }
    return nullptr;
  };
  QObject *fileMenu = window->findChild<QObject *>(QStringLiteral("topbarFileMenu"));
  bool walked = clickItem(qobject_cast<QQuickItem *>(window->findChild<QObject *>(QStringLiteral("topbarFileButton"))))
                 && fileMenu && fileMenu->property("visible").toBool();
  QObject *menu = fileMenu;
  for (int step = 0; walked && step < path.size(); ++step) {
    const QString label = QCoreApplication::translate("BBLTopbar", path.at(step).toUtf8().constData());
    QQuickItem *item = menuHas(menu, label);
    if (!item) {
      qWarning() << "File menu entry not found" << label;
      walked = false;
      break;
    }
    QObject *subMenu = item->property("subMenu").value<QObject *>();
    walked = clickItem(item);
    if (subMenu) {
      walked = walked && subMenu->property("visible").toBool();
      menu = subMenu;
    }
  }
  // A disabled item takes the click without triggering, and leaves the menu
  // open: never hand an open menu back to the next step.
  if (fileMenu)
    QMetaObject::invokeMethod(fileMenu, "close");
  return walked;
}

void QmlInteractiveUiTests::fileMenuExportsToolpathsObj()
{
  // Upstream keeps "Export toolpaths as OBJ..." in File > Export
  // (MainFrame.cpp:3164-3167), gated by MainFrame::can_export_toolpaths
  // (MainFrame.cpp:2032-2034): the preview is shown and holds toolpaths.
  // The route is driven with real mouse clicks through the topbar menu, with
  // no collision conflict: the page's conflict-banner button stays hidden,
  // so the menu is the only way in.
  QmlScriptErrorCapture scriptErrors;
  QQuickWindow *window = loadMainWindow();
  QVERIFY(window != nullptr);
  auto *preview = qobject_cast<PreviewViewModel *>(backend_->property("previewViewModel").value<QObject *>());
  QVERIFY(preview != nullptr);
  // A clean project: no toolpaths left over from anything earlier.
  backend_->setDirtyProjectChoice(2);
  backend_->topbarNewProject();
  QCoreApplication::processEvents();
  QObject *menuItem = window->findChild<QObject *>(QStringLiteral("exportToolpathsObjMenuItem"));
  QVERIFY2(menuItem != nullptr, "File > Export must carry the toolpaths OBJ entry");
  QCOMPARE(menuItem->property("text").toString(), QStringLiteral("导出轨迹 OBJ..."));
  QObject *dialog = window->findChild<QObject *>(QStringLiteral("toolpathsObjDialog"));
  QVERIFY(dialog != nullptr);
  const QStringList menuPath{QStringLiteral("导出"), QStringLiteral("导出轨迹 OBJ...")};

  // No toolpaths: the entry is disabled and clicking it opens nothing.
  QVERIFY(!preview->canExportToolpathsObj());
  QVERIFY(!menuItem->property("enabled").toBool());
  QVERIFY(clickFileMenuPath(window, menuPath));
  QTest::qWait(150);
  QVERIFY(!dialog->property("visible").toBool());

  // Toolpaths loaded while the Prepare canvas is shown (upstream
  // is_preview_shown()): still disabled.
  const QString gcodePath = QDir(tempDir_->path()).filePath(QStringLiteral("中文 轨迹.gcode"));
  QVERIFY(writeTextFile(gcodePath, QStringLiteral(
      "; toolpaths\nG1 X0 Y0 E0\nG1 X10 Y0 E1\nG1 X10 Y10 E2\nG0 X0 Y-20\n"
      "G1 X10 Y-20 E3\nG1 X10 Y-30 E4\n")));
  QVERIFY(preview->loadGCodeForPreview(gcodePath));
  QVERIFY(preview->canExportToolpathsObj());
  QVERIFY(!preview->property("hasConflict").toBool());
  backend_->requestSelectTab(backend_->tp3DEditor());
  QTRY_COMPARE_WITH_TIMEOUT(backend_->property("currentPage").toInt(), backend_->tp3DEditor(), 8000);
  QVERIFY(!menuItem->property("enabled").toBool());

  // Preview shown without any conflict: the menu is the live route.
  const int tpPreview = backend_->property("tpPreview").toInt();
  backend_->requestSelectTab(tpPreview);
  QTRY_COMPARE_WITH_TIMEOUT(backend_->property("currentPage").toInt(), tpPreview, 8000);
  QTRY_VERIFY_WITH_TIMEOUT(menuItem->property("enabled").toBool(), 15000);
  auto *bannerButton = qobject_cast<QQuickItem *>(window->findChild<QObject *>(QStringLiteral("exportToolpathsObjButton")));
  QVERIFY2(bannerButton && !bannerButton->isVisible(),
           "without a conflict the conflict-banner button stays hidden: the menu is the entry");
  const QUrl pick = QUrl::fromLocalFile(QDir(tempDir_->path()).filePath(QStringLiteral("中文 轨迹 导出.obj")));
  QVERIFY(pick.isLocalFile());
  QVERIFY(presetPick(dialog, pick));
  QVERIFY(clickFileMenuPath(window, menuPath));
  QSignalSpy exportSpy(preview, &PreviewViewModel::toolpathsExportChanged);
  QVERIFY2(acceptOpenDialog(dialog, pick), "the menu entry must open the page's save dialog with the pick");
  // The accepted handler reached the view model: one export started and
  // finished (it reports both).
  QTRY_VERIFY_WITH_TIMEOUT(exportSpy.count() >= 2, 10000);
  QCOMPARE(exportSpy.count(), 2);
  QVERIFY2(QFileInfo::exists(pick.toLocalFile())
               && QFileInfo::exists(QDir(tempDir_->path()).filePath(QStringLiteral("中文 轨迹 导出.mtl"))),
           "the menu entry must publish the OBJ/MTL pair at the picked path");
  QVERIFY2(readTextFile(pick.toLocalFile()).contains(QStringLiteral("mtllib ./中文 轨迹 导出.mtl")),
           "the OBJ must reference its MTL by the decoded name");

  // In flight: a large toolpath keeps the background export running long
  // enough to see the state on the page and to cancel it. The entry is off
  // while an export runs, the page shows the in-flight pill whatever the
  // conflict state, and its cancel command aborts without publishing.
  QString large;
  {
    QTextStream out(&large);
    out.setRealNumberNotation(QTextStream::FixedNotation);
    out.setRealNumberPrecision(3);
    for (int i = 0; i < 250000; ++i)
      out << "G1 X" << (i % 200) << " Y" << ((i / 200) % 200) << " E" << 0.001 * i << "\n";
  }
  const QString largePath = QDir(tempDir_->path()).filePath(QStringLiteral("中文 大轨迹.gcode"));
  QVERIFY(writeTextFile(largePath, QStringLiteral("; large toolpaths\nG1 X0 Y0 E0\n") + large));
  QVERIFY(preview->loadGCodeForPreview(largePath));
  QVERIFY(!preview->property("hasConflict").toBool());
  QQuickItem *pill = qobject_cast<QQuickItem *>(window->findChild<QObject *>(QStringLiteral("toolpathsExportPill")));
  QVERIFY(pill != nullptr);
  QVERIFY(!pill->isVisible());
  const QUrl cancelledPick = QUrl::fromLocalFile(QDir(tempDir_->path()).filePath(QStringLiteral("中文 取消 导出.obj")));
  QVERIFY(presetPick(dialog, cancelledPick));
  QVERIFY(clickFileMenuPath(window, menuPath));
  QVERIFY(acceptOpenDialog(dialog, cancelledPick));
  QVERIFY2(preview->toolpathsExportRunning(), "the export must still be in flight after the accept");
  QTRY_VERIFY_WITH_TIMEOUT(pill->isVisible(), 5000);
  QVERIFY2(!menuItem->property("enabled").toBool(), "the File > Export entry must stay off while an export runs");
  QObject *cancel = window->findChild<QObject *>(QStringLiteral("cancelToolpathsObjButton"));
  QVERIFY(cancel != nullptr);
  QVERIFY(cancel->property("visible").toBool());
  QVERIFY(QMetaObject::invokeMethod(cancel, "clicked"));
  QTRY_VERIFY_WITH_TIMEOUT(!preview->toolpathsExportRunning(), 15000);
  QTRY_VERIFY_WITH_TIMEOUT(!pill->isVisible(), 5000);
  QVERIFY(!QFileInfo::exists(cancelledPick.toLocalFile()));
  QVERIFY(menuItem->property("enabled").toBool());
  const QStringList residue = QDir(tempDir_->path()).entryList(
      QStringList{QStringLiteral("*.tmp")}, QDir::Files | QDir::Hidden);
  QVERIFY2(residue.isEmpty(), qPrintable(QStringLiteral("export left temporary files: %1").arg(residue.join(QStringLiteral(", ")))));

  QVERIFY2(scriptErrors.messages().isEmpty(),
           qPrintable(QStringLiteral("QML script errors: %1").arg(scriptErrors.messages().join(QStringLiteral("; ")))));
  releaseMainWindow(window);
}

static void dropFiles(QQuickWindow *window, QPoint point, const QStringList &paths)
{
  QList<QUrl> urls;
  for (const auto &path : paths)
    urls.append(QUrl::fromLocalFile(path));
  QMimeData mime;
  mime.setUrls(urls);
  QDragEnterEvent enter(point, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
  QCoreApplication::sendEvent(window, &enter);
  QVERIFY(enter.isAccepted());
  QDragMoveEvent move(point, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
  QCoreApplication::sendEvent(window, &move);
  QVERIFY(move.isAccepted());
  QDropEvent drop(point, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
  QCoreApplication::sendEvent(window, &drop);
  QVERIFY(drop.isAccepted());
  QCOMPARE(drop.dropAction(), Qt::CopyAction);
}

void QmlInteractiveUiTests::prepareWindowFileDrops()
{
  QmlScriptErrorCapture scriptErrors;
  auto *window = loadMainWindow();
  QVERIFY(window);
  const auto release = qScopeGuard([&] { releaseMainWindow(window); });
  auto *editor = qobject_cast<EditorViewModel *>(backend_->property("editorViewModel").value<QObject *>());
  auto *preview = qobject_cast<PreviewViewModel *>(backend_->property("previewViewModel").value<QObject *>());
  QVERIFY(editor && preview);
  const int previousChoice = backend_->dirtyProjectChoice();
  const auto restoreChoice = qScopeGuard([&] { backend_->setDirtyProjectChoice(previousChoice); });
  backend_->setDirtyProjectChoice(2);
  backend_->topbarNewProject();
  backend_->requestSelectTab(backend_->property("tp3DEditor").toInt());
  RhiViewport *view = nullptr;
  QTRY_VERIFY((view = window->findChild<RhiViewport *>()) && view->isVisible()
              && !view->boundingRect().isEmpty());
  QCOMPARE(editor->modelCount(), 0);

  QTemporaryDir files;
  QVERIFY(files.isValid());
  const QString model = files.filePath(QStringLiteral("拖入 模型 #50%+1.stl"));
  const QString unsupported = files.filePath(QStringLiteral("忽略.txt"));
  const QString archive = files.filePath(QStringLiteral("中文 #1%.zip"));
  const QString gcode = files.filePath(QStringLiteral("单独 加载.gcode"));
  QVERIFY(QFile::copy(fixturePath(QStringLiteral("third_party/OrcaSlicer/tests/data/test_3mf/Prusa.stl")), model));
  QVERIFY(QFile::copy(fixturePath(QStringLiteral("tests/data/archive_chinese_names.zip")), archive));
  QVERIFY(writeTextFile(unsupported, QStringLiteral("unsupported")));
  QVERIFY(writeTextFile(gcode, QStringLiteral("G1 X0 Y0 E0\nG1 X10 Y0 E1\nG1 X10 Y10 E2\n")));

  const auto hasWarning = [&](const QString &fragment) {
    for (const auto &entry : backend_->notificationStack()) {
      const auto row = entry.toMap();
      if (row.value("severity").toInt() == 2 && row.value("message").toString().contains(fragment))
        return true;
    }
    return false;
  };

  const QPoint center = view->mapToScene(view->boundingRect().center()).toPoint();
  const QPoint topbar(window->width() / 2, 16);
  QVERIFY(!view->contains(view->mapFromScene(topbar)));
  int expected = 0;
  for (const QPoint point : {center, topbar}) {
    dismissInheritedNotifications();
    dropFiles(window, point, {unsupported, model});
    QVERIFY2(scriptErrors.messages().isEmpty(), qPrintable(scriptErrors.messages().join(QStringLiteral("; "))));
    QTRY_VERIFY(hasWarning(QStringLiteral("1")));
    ++expected;
    QTRY_COMPARE_WITH_TIMEOUT(editor->modelCount(), expected, 30000);
    QTRY_VERIFY(!editor->loading());
    QVERIFY(editor->objectName(expected - 1).contains(QStringLiteral("拖入 模型 #50%+1")));

    dropFiles(window, point, {archive});
    QObject *picker = nullptr;
    QTRY_VERIFY((picker = window->findChild<QObject *>(QStringLiteral("fileArchiveDialog")))
                && picker->property("visible").toBool());
    QCOMPARE(picker->property("archivePath").toString(), archive);
    QTRY_COMPARE(picker->property("entries").toList().size(), 2);
    QVERIFY(QMetaObject::invokeMethod(picker, "reject"));
    QTRY_VERIFY(!picker->property("visible").toBool());

    dismissInheritedNotifications();
    dropFiles(window, point, {model, gcode});
    QTRY_VERIFY(hasWarning(QStringLiteral("G-code")));
    QVERIFY(!editor->loading());
    QCOMPARE(editor->modelCount(), expected);
    QVERIFY(!preview->externalGcodeReadOnly());
    QVERIFY2(scriptErrors.messages().isEmpty(), qPrintable(scriptErrors.messages().join(QStringLiteral("; "))));
  }
  const QString svg = files.filePath(QStringLiteral("图案 #50%.svg"));
  QVERIFY(writeTextFile(svg, QStringLiteral(
      "<svg xmlns='http://www.w3.org/2000/svg' width='20mm' height='20mm' viewBox='0 0 20 20'><path d='M0 0 L20 0 L20 20 L0 20 Z' fill='#000000'/></svg>")));
  const QPointF emptyBedLocal = view->projectWorldToScreen(25.f, 0.f, -25.f);
  QVERIFY(view->boundingRect().contains(emptyBedLocal));
  const QPoint emptyBedScene = view->mapToScene(emptyBedLocal).toPoint();
  const QPointF emptyBedDropped = view->mapFromScene(emptyBedScene);
  QVERIFY(!view->pickSurfaceAt(emptyBedDropped.x(), emptyBedDropped.y()).value("valid").toBool());
  const QPointF bed = view->screenToBedPoint(emptyBedDropped.x(), emptyBedDropped.y());
  QVERIFY(qIsFinite(bed.x()) && qIsFinite(bed.y()));
  dropFiles(window, emptyBedScene, {svg});
  const auto verifyPlacement = [&] {
    QTRY_COMPARE(editor->modelCount(), expected + 1);
    const auto *project = editor->projectService_;
    QCOMPARE(project->objectVolumeCount(expected), 1);
    const auto box = project->instanceWorldBoundingBox(expected, 0);
    QCOMPARE(box.size(), 6);
    const QPointF actual((box.value("minX").toDouble() + box.value("maxX").toDouble()) / 2,
                         -(box.value("minZ").toDouble() + box.value("maxZ").toDouble()) / 2);
    QVERIFY2(QLineF(actual, bed).length() < 0.01, qPrintable(QStringLiteral("drop %1,%2 got %3,%4")
        .arg(bed.x()).arg(bed.y()).arg(actual.x()).arg(actual.y())));
    QVERIFY(qAbs(box.value("minY").toDouble()) < 0.01);
  };
  verifyPlacement();
  if (QTest::currentTestFailed()) return;
  editor->undo();
  QTRY_COMPARE(editor->modelCount(), expected);
  editor->redo();
  verifyPlacement();
  QVERIFY2(scriptErrors.messages().isEmpty(), qPrintable(scriptErrors.messages().join(QStringLiteral("; "))));
  dismissInheritedNotifications();
  QVERIFY(editor->selectSourceObject(expected));
  QCOMPARE(editor->selectedSourceObjectIndex(), expected);
  const auto broken = files.filePath(QStringLiteral("broken.svg"));
  QVERIFY(writeTextFile(broken, QStringLiteral("<svg/>")));
  dropFiles(window, emptyBedScene, {broken});
  QVERIFY(!editor->statusText().isEmpty());
  QTRY_VERIFY(hasWarning(editor->statusText()));
  QCOMPARE(editor->modelCount(), expected + 1);
  QCOMPARE(editor->selectedSourceObjectIndex(), expected);
  QVERIFY2(scriptErrors.messages().isEmpty(), qPrintable(scriptErrors.messages().join(QStringLiteral("; "))));
  // A parallel ray missing all objects cannot hit the bed. Still create a
  // separate object, even with another model selected (no implicit emboss).
  view->setOrthographicCamera(true);
  view->selectView(QStringLiteral("front"));
  const QPointF emptySkyLocal(24.0, 24.0);
  QVERIFY(!view->pickSurfaceAt(emptySkyLocal.x(), emptySkyLocal.y()).value("valid").toBool());
  const auto side = view->screenToBedPoint(emptySkyLocal.x(), emptySkyLocal.y());
  QVERIFY(qIsNaN(side.x()) && qIsNaN(side.y()));
  dropFiles(window, view->mapToScene(emptySkyLocal).toPoint(), {svg});
  QTRY_COMPARE(editor->modelCount(), expected + 2);
  QCOMPARE(editor->projectService_->objectVolumeCount(expected), 1);
  QCOMPARE(editor->projectService_->objectVolumeCount(expected + 1), 1);
  const auto offset = editor->projectService_->objectPosition(expected + 1);
  QVERIFY(qAbs(offset.x() - editor->bedWidth() / 2) < 0.01);
  QVERIFY(qAbs(-offset.z() - editor->bedDepth() / 2) < 0.01);
  QVERIFY2(scriptErrors.messages().isEmpty(), qPrintable(scriptErrors.messages().join(QStringLiteral("; "))));
  dismissInheritedNotifications();

  // MAC-73: dropping an SVG onto an existing model surface attaches it as a
  // new part volume on the hit object, oriented along the hit face normal,
  // even when another object is selected or nothing is selected.
  const QString block = fixturePath(QStringLiteral("tests/test_models/Block20XY.stl"));
  QVERIFY(QFileInfo::exists(block));
  const int cubeIdx = editor->modelCount();
  dropFiles(window, topbar, {block});
  QTRY_COMPARE_WITH_TIMEOUT(editor->modelCount(), cubeIdx + 1, 30000);
  QTRY_VERIFY(!editor->loading());
  QCOMPARE(editor->projectService_->objectVolumeCount(cubeIdx), 1);
  // Hit the second instance. Both share the new part but have distinct origins.
  auto *host = editor->projectService_;
  QVERIFY(host->setInstancePosition(cubeIdx, 0, 45.f, 0.f, -40.f));
  QCOMPARE(host->addObjectInstance(cubeIdx), 1);
  QVERIFY(host->setInstancePosition(cubeIdx, 1, 180.f, 0.f, -40.f));
  const auto firstOrigin = host->instancePosition(cubeIdx, 0);
  const auto secondOrigin = host->instancePosition(cubeIdx, 1);
  editor->rebuildAndNotify();
  QCoreApplication::processEvents();
  const auto cubeBox = host->instanceWorldBoundingBox(cubeIdx, 1);
  QCOMPARE(cubeBox.size(), 6);
  const double hitWorldX = (cubeBox.value("minX").toDouble() + cubeBox.value("maxX").toDouble()) / 2.0 + 3.0;
  const double hitWorldY = (cubeBox.value("minY").toDouble() + cubeBox.value("maxY").toDouble()) / 2.0 + 2.0;
  const double frontZ = cubeBox.value("maxZ").toDouble();
  const QPointF cubeFaceLocal = view->projectWorldToScreen(float(hitWorldX), float(hitWorldY), float(frontZ));
  QVERIFY2(view->boundingRect().contains(cubeFaceLocal),
           qPrintable(QStringLiteral("projected cube face %1,%2 outside viewport").arg(cubeFaceLocal.x()).arg(cubeFaceLocal.y())));
  const QPoint cubeFaceScene = view->mapToScene(cubeFaceLocal).toPoint();
  const QPointF cubeFaceDropped = view->mapFromScene(cubeFaceScene);
  QTRY_COMPARE(view->pickSurfaceAt(cubeFaceDropped.x(), cubeFaceDropped.y()).value("sourceObjectIndex").toInt(), cubeIdx);
  const auto surfaceHit = view->pickSurfaceAt(cubeFaceDropped.x(), cubeFaceDropped.y());
  QVERIFY(surfaceHit.value("valid").toBool());
  QCOMPARE(surfaceHit.value("instanceIndex").toInt(), 1);
  const QVector3D hitNormal = surfaceHit.value("normal").value<QVector3D>();
  QVERIFY2(qAbs(hitNormal.x()) < 1e-3f && qAbs(hitNormal.y() + 1.f) < 1e-3f && qAbs(hitNormal.z()) < 1e-3f,
           qPrintable(QStringLiteral("expected front normal (0,-1,0), got (%1,%2,%3)")
                          .arg(hitNormal.x()).arg(hitNormal.y()).arg(hitNormal.z())));
  editor->clearObjectSelection();
  QCOMPARE(editor->selectedSourceObjectIndex(), -1);
  const float initialDepth = editor->svgDepthModifier();
  const auto restoreDepth = qScopeGuard([&] { editor->setSvgDepthModifier(initialDepth); });
  editor->setSvgDepthModifier(0.35f);
  QVERIFY(host->setPlateLocked(0, true));
  dropFiles(window, cubeFaceScene, {svg});
  QTRY_VERIFY(hasWarning(editor->statusText()));
  QCOMPARE(host->objectVolumeCount(cubeIdx), 1);
  QCOMPARE(editor->modelCount(), cubeIdx + 1);
  QVERIFY(host->setPlateLocked(0, false));
  dismissInheritedNotifications();
  dropFiles(window, cubeFaceScene, {svg});
  const auto verifySurfaceEmboss = [&] {
    QCOMPARE(editor->modelCount(), cubeIdx + 1);
    QTRY_COMPARE(host->objectVolumeCount(cubeIdx), 2);
    QCOMPARE(host->instancePosition(cubeIdx, 0), firstOrigin);
    QCOMPARE(host->instancePosition(cubeIdx, 1), secondOrigin);
    const auto volBox = host->instanceWorldBoundingBox(cubeIdx, 1, 1);
    const auto otherBox = host->instanceWorldBoundingBox(cubeIdx, 0, 1);
    QCOMPARE(otherBox.size(), 6);
    QVERIFY(qAbs(volBox.value("minX").toDouble() - otherBox.value("minX").toDouble() - 135.) < 0.01);
    QCOMPARE(volBox.size(), 6);
    const double volCx = (volBox.value("minX").toDouble() + volBox.value("maxX").toDouble()) / 2.0;
    const double volCy = (volBox.value("minY").toDouble() + volBox.value("maxY").toDouble()) / 2.0;
    QVERIFY2(qAbs(volCx - hitWorldX) < 0.5,
             qPrintable(QStringLiteral("expected surface X %1 got %2").arg(hitWorldX).arg(volCx)));
    QVERIFY2(qAbs(volCy - hitWorldY) < 0.5,
             qPrintable(QStringLiteral("expected surface Y %1 got %2").arg(hitWorldY).arg(volCy)));
    QVERIFY2(volBox.value("maxZ").toDouble() > frontZ + 0.5,
             qPrintable(QStringLiteral("expected SVG to protrude past frontZ=%1, maxZ=%2")
                            .arg(frontZ).arg(volBox.value("maxZ").toDouble())));
    QVERIFY2(volBox.value("minZ").toDouble() >= frontZ - 0.1,
             qPrintable(QStringLiteral("expected SVG base near frontZ=%1, minZ=%2")
                            .arg(frontZ).arg(volBox.value("minZ").toDouble())));
  };
  verifySurfaceEmboss();
  if (QTest::currentTestFailed()) return;
  editor->undo();
  QTRY_COMPARE(host->objectVolumeCount(cubeIdx), 1);
  QCOMPARE(host->instancePosition(cubeIdx, 0), firstOrigin);
  QCOMPARE(host->instancePosition(cubeIdx, 1), secondOrigin);
  QCOMPARE(editor->modelCount(), cubeIdx + 1);
  editor->redo();
  verifySurfaceEmboss();
  if (QTest::currentTestFailed()) return;
  dismissInheritedNotifications();
  QVERIFY(editor->selectSourceObject(expected));
  dropFiles(window, cubeFaceScene, {broken});
  QTRY_VERIFY(hasWarning(editor->statusText()));
  QCOMPARE(editor->modelCount(), cubeIdx + 1);
  QCOMPARE(editor->projectService_->objectVolumeCount(cubeIdx), 2);
  QCOMPARE(editor->selectedSourceObjectIndex(), expected);
  QVERIFY2(scriptErrors.messages().isEmpty(), qPrintable(scriptErrors.messages().join(QStringLiteral("; "))));
  dismissInheritedNotifications();
  if (qEnvironmentVariableIntValue("OWZX_UI_NATIVE_METAL") == 1) {
    view->selectView(QStringLiteral("iso"));
    QVERIFY(!grabRenderedFrame(window, QStringLiteral("svg_surface_redo.png")).isNull());
  }
  // 3MF may re-center the host mesh. Compare the part to its host face
  // instead of relying on an instance's absolute bed position after reopen.
  const auto saved = files.filePath(QStringLiteral("surface.3mf"));
  QVERIFY2(host->saveProject(saved), qPrintable(host->lastError()));
  ProjectService reopened;
  QSignalSpy loaded(&reopened, &ProjectService::loadFinished);
  QVERIFY(reopened.loadProject(saved));
  QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, 30000);
  QVERIFY2(loaded.first().first().toBool(), qPrintable(reopened.lastError()));
  QCOMPARE(reopened.objectVolumeCount(cubeIdx), 2);
  QCOMPARE(reopened.objectVolumeType(cubeIdx, 1), int(ProjectVolumeType::SvgEmboss));
  const auto solid = reopened.instanceWorldBoundingBox(cubeIdx, 0, 0);
  const auto part = reopened.instanceWorldBoundingBox(cubeIdx, 0, 1);
  QCOMPARE(solid.size(), 6);
  QCOMPARE(part.size(), 6);
  const auto target = host->instanceWorldBoundingBox(cubeIdx, 1, 1);
  QCOMPARE(target.size(), 6);
  for (const auto &key : part.keys()) {
    QVERIFY2(qAbs((part[key].toDouble() - solid[key].toDouble())
                  - (target[key].toDouble() - cubeBox[key].toDouble())) < 0.01, qPrintable(key));
  }
  QVERIFY(qAbs(part["maxZ"].toDouble() - part["minZ"].toDouble() - 3.5) < 0.01);
  const auto &shape = reopened.rawModel()->objects.at(cubeIdx)->volumes.at(1)->emboss_shape;
  QVERIFY(shape.has_value());
  QVERIFY2(qAbs(shape->projection.depth - (part["maxZ"].toDouble() - part["minZ"].toDouble())) < 0.01,
           qPrintable(QStringLiteral("3MF SVG depth %1, geometric depth %2")
                          .arg(shape->projection.depth).arg(part["maxZ"].toDouble() - part["minZ"].toDouble())));

}

void QmlInteractiveUiTests::topbarImportDialogChainDecodesUrls()
{
  // The topbar import dialog (File > Import) hands what was picked to
  // main.qml as urls; every branch there decodes them through
  // BackendContext::urlToLocalPath before routing by suffix (model, SVG,
  // zip archive, external G-code). Every pick below sits under a CJK/space
  // name, which is what a hand-written decode gets wrong.
  QmlScriptErrorCapture scriptErrors;
  QQuickWindow *window = loadMainWindow();
  QVERIFY(window != nullptr);
  const auto release = qScopeGuard([&] { releaseMainWindow(window); });
  auto *editor = qobject_cast<EditorViewModel *>(backend_->property("editorViewModel").value<QObject *>());
  auto *preview = qobject_cast<PreviewViewModel *>(backend_->property("previewViewModel").value<QObject *>());
  QVERIFY(editor != nullptr);
  QVERIFY(preview != nullptr);
  // Start from an empty project, and let the G-code decision at the end go
  // straight through (no unsaved-changes confirm along the way).
  backend_->setDirtyProjectChoice(2);
  backend_->topbarNewProject();
  QCoreApplication::processEvents();
  QCOMPARE(editor->property("modelCount").toInt(), 0);

  const QString pickDir = QDir(tempDir_->path()).filePath(QStringLiteral("中文 导入 目录"));
  QVERIFY(QDir().mkpath(pickDir));
  const QString modelPath = QDir(pickDir).filePath(QStringLiteral("中文 模型.stl"));
  const QString svgPath = QDir(pickDir).filePath(QStringLiteral("中文 贴花.svg"));
  const QString zipPath = QDir(pickDir).filePath(QStringLiteral("中文 压缩 包.zip"));
  const QString gcodePath = QDir(pickDir).filePath(QStringLiteral("中文 外部 切片.gcode"));
  QVERIFY(QFile::copy(fixturePath(QStringLiteral("third_party/OrcaSlicer/tests/data/test_3mf/Prusa.stl")),
                      modelPath));
  QVERIFY(writeTextFile(svgPath, QStringLiteral(
      "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"20mm\" height=\"20mm\" "
      "viewBox=\"0 0 20 20\"><path d=\"M0 0 L20 0 L20 20 L0 20 Z\" fill=\"#000000\"/></svg>")));
  // tests/data/archive_chinese_names.zip holds two STL entries.
  QVERIFY(QFile::copy(fixturePath(QStringLiteral("tests/data/archive_chinese_names.zip")), zipPath));
  QVERIFY(writeTextFile(gcodePath, QStringLiteral(
      "; external\nG1 X0 Y0 E0\nG1 X10 Y0 E1\nG1 X10 Y10 E2\n")));

  // The shell's dialogs are built on first use: the menu entry itself
  // creates and opens the model dialog.
  const QStringList importStl{QStringLiteral("导入"), QStringLiteral("Import STL")};
  QVERIFY(clickFileMenuPath(window, importStl));
  QObject *dialog = nullptr;
  QTRY_VERIFY_WITH_TIMEOUT(
      (dialog = window->findChild<QObject *>(QStringLiteral("openModelFileDialog"))) != nullptr, 5000);
  QTRY_VERIFY_WITH_TIMEOUT(dialog->property("visible").toBool(), 5000);
  QVERIFY(QMetaObject::invokeMethod(dialog, "reject"));
  QTRY_VERIFY_WITH_TIMEOUT(!dialog->property("visible").toBool(), 5000);
  QCOMPARE(editor->property("modelCount").toInt(), 0);

  auto objectNames = [editor]() {
    QStringList names;
    const int count = editor->property("modelCount").toInt();
    for (int i = 0; i < count; ++i) {
      QString name;
      QMetaObject::invokeMethod(editor, "objectName", Q_RETURN_ARG(QString, name), Q_ARG(int, i));
      names.append(name);
    }
    return names;
  };
  // One import through the dialog: preset the pick, take the menu route,
  // accept what the dialog hands back.
  auto importPick = [&](const QString &path) -> bool {
    const QUrl pick = QUrl::fromLocalFile(path);
    return pick.isLocalFile() && presetPick(dialog, pick)
        && clickFileMenuPath(window, importStl) && acceptOpenDialog(dialog, pick);
  };

  // Model: topbarImportModel receives the decoded path, and the model under
  // the CJK name loads.
  QVERIFY2(importPick(modelPath), "the Import STL entry must open the model dialog with the pick");
  QTRY_COMPARE_WITH_TIMEOUT(editor->property("modelCount").toInt(), 1, 30000);
  QVERIFY2(objectNames().join(QLatin1Char('|')).contains(QStringLiteral("中文 模型")),
           qPrintable(QStringLiteral("the CJK-named model must load, got: %1")
                          .arg(objectNames().join(QStringLiteral(" | ")))));

  // The file URL above is supplied by the fixture. Exercise the actual
  // window hit targets for both history operations after asynchronous load.
  const auto initialStlNames = objectNames();
  auto *undo = namedVisualChild(window->contentItem(), "topbarUndoButton");
  auto *redo = namedVisualChild(window->contentItem(), "topbarRedoButton");
  QVERIFY(undo && redo);
  QTRY_VERIFY(undo->isEnabled() && undo->isVisible() && !undo->boundingRect().isEmpty());
  QVERIFY(!redo->isEnabled());
  QVERIFY(clickItemCenter(window, undo));
  QTRY_COMPARE(editor->modelCount(), 0);
  QTRY_VERIFY(redo->isEnabled() && redo->isVisible() && !redo->boundingRect().isEmpty());
  QVERIFY(!undo->isEnabled());
  QVERIFY(clickItemCenter(window, redo));
  QTRY_COMPARE(objectNames(), initialStlNames);
  QTRY_VERIFY(undo->isEnabled() && !redo->isEnabled());

  // SVG: importSvgFile receives the decoded path. With nothing selected it
  // imports as its own object (with a selection it would emboss onto it).
  QVERIFY(QMetaObject::invokeMethod(editor, "clearObjectSelection"));
  QCoreApplication::processEvents();
  QVERIFY(!editor->property("hasSelection").toBool());
  QVERIFY(importPick(svgPath));
  QTRY_COMPARE_WITH_TIMEOUT(editor->property("modelCount").toInt(), 2, 30000);

  // Zip archive: the archive tree dialog opens on the decoded path and
  // lists the archive's models (an undecoded url string lists nothing).
  QVERIFY(importPick(zipPath));
  QObject *archiveDialog = nullptr;
  QTRY_VERIFY_WITH_TIMEOUT(
      (archiveDialog = window->findChild<QObject *>(QStringLiteral("fileArchiveDialog"))) != nullptr, 5000);
  QTRY_COMPARE_WITH_TIMEOUT(archiveDialog->property("archivePath").toString(), zipPath, 5000);
  QTRY_COMPARE_WITH_TIMEOUT(archiveDialog->property("entries").toList().size(), 2, 5000);
  QVERIFY(archiveDialog->property("visible").toBool());
  QVERIFY(QMetaObject::invokeMethod(archiveDialog, "reject"));
  QTRY_VERIFY_WITH_TIMEOUT(!archiveDialog->property("visible").toBool(), 5000);
  QCOMPARE(editor->property("modelCount").toInt(), 2);

  // MAC-69: cancelling one archive must leave the other archive and the
  // loose model in the same multi-selection available for import.
  const QString firstZip = QDir(pickDir).filePath(QStringLiteral("取消 第一包.zip"));
  const QString looseStl = QDir(pickDir).filePath(QStringLiteral("独立 零件.stl"));
  QVERIFY(QFile::copy(fixturePath(QStringLiteral("tests/data/archive_step_then_stl.zip")), firstZip));
  QVERIFY(QFile::copy(modelPath, looseStl));
  const QStringList picks{QUrl::fromLocalFile(firstZip).toString(),
                          QUrl::fromLocalFile(looseStl).toString(),
                          QUrl::fromLocalFile(zipPath).toString()};
  QSignalSpy archiveFinished(editor, &EditorViewModel::archiveImportFinished);
  QVERIFY(QMetaObject::invokeMethod(dialog, "acceptPickedUrls",
                                    Q_ARG(QVariant, QVariant::fromValue(picks))));
  QTRY_COMPARE_WITH_TIMEOUT(archiveDialog->property("archivePath").toString(), firstZip, 5000);
  QTRY_VERIFY_WITH_TIMEOUT(archiveDialog->property("opened").toBool(), 5000);
  QVERIFY(QMetaObject::invokeMethod(archiveDialog, "reject"));
  QTRY_COMPARE_WITH_TIMEOUT(archiveDialog->property("archivePath").toString(), zipPath, 5000);
  QTRY_VERIFY_WITH_TIMEOUT(archiveDialog->property("opened").toBool(), 5000);
  const QString entry = QStringLiteral("utf8模型.stl");
  QVERIFY(archiveDialog->property("entries").toStringList().contains(entry));
  QVERIFY(QMetaObject::invokeMethod(archiveDialog, "setEntryChecked",
                                    Q_ARG(QVariant, entry), Q_ARG(QVariant, false), Q_ARG(QVariant, true)));
  QCOMPARE(archiveDialog->property("checkedCount").toInt(), 1);
  QQuickItem *importButton = nullptr;
  auto *archiveContent = archiveDialog->property("contentItem").value<QQuickItem *>();
  QVERIFY(archiveContent);
  QList<QQuickItem *> archiveItems;
  collectItems(archiveContent, archiveItems);
  for (auto *item : archiveItems) {
    if (item->property("cxStyle").isValid()
        && item->property("text").toString() == QCoreApplication::translate("FileArchiveDialog", "导入选中")) {
      importButton = item;
      break;
    }
  }
  QVERIFY(importButton && importButton->isEnabled());
  QVERIFY(clickItemCenter(window, importButton));
  QTRY_COMPARE_WITH_TIMEOUT(archiveFinished.count(), 1, 30000);
  QCOMPARE(archiveFinished.first().at(0).toInt(), 1);
  QCOMPARE(archiveFinished.first().at(1).toInt(), 1);
  QTRY_COMPARE_WITH_TIMEOUT(editor->property("modelCount").toInt(), 4, 30000);
  const QStringList importedNames = objectNames();
  QCOMPARE(importedNames.filter(QStringLiteral("utf8模型")).size(), 1);
  QCOMPARE(importedNames.filter(QStringLiteral("独立 零件")).size(), 1);

  // External G-code: routed through the preview-only entry and opened as
  // the project's preview (the workspace is reset for it).
  QVERIFY(importPick(gcodePath));
  QTRY_COMPARE_WITH_TIMEOUT(backend_->property("currentPage").toInt(),
                            backend_->property("tpPreview").toInt(), 15000);
  QVERIFY(preview->externalGcodeReadOnly());
  QVERIFY(preview->canExportToolpathsObj());
  QCOMPARE(editor->property("modelCount").toInt(), 0);

  QVERIFY2(scriptErrors.messages().isEmpty(),
           qPrintable(QStringLiteral("QML script errors: %1")
                          .arg(scriptErrors.messages().join(QStringLiteral("; ")))));
}

void QmlInteractiveUiTests::topbarPresetImportConflicts()
{
  QmlScriptErrorCapture errors;
  auto *window = loadMainWindow();
  QVERIFY(window);
  const auto release = qScopeGuard([&] { releaseMainWindow(window); });
  auto *presets = qobject_cast<PresetService *>(backend_->presetService());
  QVERIFY(presets);
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  presets->setUserPresetDir(dir.path());
  const QStringList names{"Import A", "Import B"};
  const auto cleanup = qScopeGuard([&] {
    for (const auto &name : names)
      presets->deletePreset(name);
    presets->setUserPresetDir({});
  });
  QVariantList files;
  for (const auto &name : names) {
    QVERIFY(presets->createCustomPreset(PresetService::FilamentCat, name, {{"filament_flow_ratio", 0.97}}));
    const QString path = dir.filePath(name + QStringLiteral(" 预设.json"));
    QVERIFY(writeTextFile(path, QStringLiteral(R"({"kind":"owzx-preset-bundle","version":"1.0",
      "presets":[{"name":"%1","category":1,"values":{"filament_flow_ratio":0.93}}]})").arg(name)));
    files.append(QUrl::fromLocalFile(path));
  }
  QSignalSpy finished(backend_, &BackendContext::presetImportFinished);
  // Each host loads on first use. Preset the pick while the file dialog is closed.
  const QStringList menu{"导入", "导入配置..."};
  QVERIFY(clickFileMenuPath(window, menu));
  QObject *picker = nullptr;
  QTRY_VERIFY((picker = window->findChild<QObject *>("importConfigsFileDialog")));
  QTRY_VERIFY(picker->property("visible").toBool());
  QCOMPARE(picker->property("fileMode").toInt(), 1); // FileDialog.OpenFiles
  QVERIFY(QMetaObject::invokeMethod(picker, "reject"));
  QTRY_VERIFY(!picker->property("visible").toBool());
  const auto pick = files.first().toUrl();
  QVERIFY(presetPick(picker, pick));
  QVERIFY(clickFileMenuPath(window, menu));
  QVERIFY(acceptOpenDialog(picker, pick));
  QCOMPARE(picker->property("selectedFiles").value<QList<QUrl>>(), QList<QUrl>{pick});
  // The offscreen platform does not reactivate the owner after the file picker.
  window->requestActivate();
  QTRY_VERIFY(window->isActive());

  QObject *conflict = nullptr;
  QTRY_VERIFY((conflict = window->findChild<QObject *>("presetImportConflictDialog")));
  const auto shown = [&](int index) {
    return conflict->property("visible").toBool() && conflict->property("presetName").toString() == names[index];
  };
  const auto click = [&](const QString &button) {
    return clickItemCenter(window, namedVisualChild(window->contentItem(), button));
  };
  const auto ratio = [&](int index) { return presets->presetValue(names[index], "filament_flow_ratio").toDouble(); };

  QTRY_VERIFY(shown(0));
  QVERIFY(click("presetImportCancel"));
  QTRY_COMPARE(finished.size(), 1);
  QCOMPARE(finished.takeFirst().first().toInt(), 0);

  backend_->beginPresetImport(files);
  QTRY_VERIFY(shown(0));
  QVERIFY(click("presetImportReplace"));
  QTRY_VERIFY(shown(1));
  QTRY_VERIFY(conflict->property("opened").toBool());
  QTRY_VERIFY(conflict->property("activeFocus").toBool());
  QTest::keyClick(window, Qt::Key_Escape);
  QTRY_COMPARE(finished.size(), 1);
  QCOMPARE(finished.takeFirst().first().toInt(), 0);
  QCOMPARE(ratio(0), 0.97);
  QCOMPARE(ratio(1), 0.97);

  backend_->beginPresetImport(files);
  QTRY_VERIFY(shown(0));
  QVERIFY(click("presetImportSkip"));
  QTRY_VERIFY(shown(1));
  QVERIFY(click("presetImportReplace"));
  QTRY_COMPARE(finished.size(), 1);
  QCOMPARE(finished.takeFirst().first().toInt(), 1);
  QCOMPARE(ratio(0), 0.97);
  QCOMPARE(ratio(1), 0.93);

  for (bool replaceAll : {false, true}) {
    backend_->beginPresetImport(files);
    QTRY_VERIFY(shown(0));
    QVERIFY(click(replaceAll ? "presetImportReplaceAll" : "presetImportSkipAll"));
    QTRY_COMPARE(finished.size(), 1);
    QCOMPARE(finished.takeFirst().first().toInt(), replaceAll ? 2 : 0);
    QCOMPARE(ratio(0), replaceAll ? 0.93 : 0.97);
    QCOMPARE(ratio(1), 0.93);
  }
  QVERIFY2(errors.messages().isEmpty(), qPrintable(errors.messages().join(QStringLiteral(" | "))));
}

void QmlInteractiveUiTests::batchExportDialogsDecodeUrls()
{
  // File > Export > "Export all objects as STLs..." / "... as one DRC..." /
  // "... as DRCs..." hand the picked url to main.qml, which decodes it
  // through BackendContext::urlToLocalPath before EditorViewModel::
  // exportAllObjects. The picks are CJK/space folders and file names.
  QmlScriptErrorCapture scriptErrors;
  QQuickWindow *window = loadMainWindow();
  QVERIFY(window != nullptr);
  auto *editor = qobject_cast<EditorViewModel *>(backend_->property("editorViewModel").value<QObject *>());
  QVERIFY(editor != nullptr);
  backend_->setDirtyProjectChoice(2);
  backend_->topbarNewProject();
  QCoreApplication::processEvents();
  QCOMPARE(editor->property("modelCount").toInt(), 0);
  QVERIFY(editor->addPrimitiveToPlate(0));
  QCoreApplication::processEvents();
  QCOMPARE(editor->property("modelCount").toInt(), 1);
  QString objectName;
  QVERIFY(QMetaObject::invokeMethod(editor, "objectName", Q_RETURN_ARG(QString, objectName), Q_ARG(int, 0)));
  QVERIFY(!objectName.isEmpty());

  const QString outDir = QDir(tempDir_->path()).filePath(QStringLiteral("中文 批量 导出"));
  const QString stlDir = QDir(outDir).filePath(QStringLiteral("分别 STL"));
  const QString drcDir = QDir(outDir).filePath(QStringLiteral("分别 DRC"));
  QVERIFY(QDir().mkpath(stlDir));
  QVERIFY(QDir().mkpath(drcDir));

  // The shell's dialogs are built on first use: the menu entry itself
  // creates and opens the dialog. The pick is then preset and the same
  // menu route is taken again.
  auto exportThrough = [&](const char *dialogName, const QString &menuText, const QUrl &pick) -> bool {
    const QStringList path{QStringLiteral("导出"), menuText};
    QObject *dialog = nullptr;
    const bool opened = clickFileMenuPath(window, path)
        && waitUntil([&]() {
             return (dialog = window->findChild<QObject *>(QLatin1String(dialogName))) != nullptr;
           }, 5000)
        && waitUntil([&]() { return dialog->property("visible").toBool(); }, 5000);
    if (!opened)
      return false;
    if (!QMetaObject::invokeMethod(dialog, "reject")
        || !waitUntil([&]() { return !dialog->property("visible").toBool(); }, 5000))
      return false;
    return presetPick(dialog, pick) && clickFileMenuPath(window, path)
        && acceptOpenDialog(dialog, pick);
  };

  // Model and project archives must be exportable before slicing. Exercise
  // the actual file menu, URL decoding and final on-disk result.
  QVERIFY(!backend_->canExport());
  const auto modelPath = QDir(outDir).filePath(QStringLiteral("模型 #1 %25.stl"));
  QSignalSpy exported(editor, &EditorViewModel::modelExportFinished);
  QVERIFY(exportThrough("exportModelFileDialog", QStringLiteral("Export Model"),
                        QUrl::fromLocalFile(modelPath)));
  QTRY_COMPARE_WITH_TIMEOUT(exported.size(), 1, 30000);
  QVERIFY2(exported.first().first().toBool(), qPrintable(exported.first().last().toString()));
  QCOMPARE(exported.first().at(1).toString(), modelPath);
  QVERIFY(isNonEmptyFile(modelPath));
  auto *document = backend_->projectViewModel();
  QVERIFY(document);
  QTRY_VERIFY(document->property("isDirty").toBool());
  const auto metadataPath = QDir(outDir).filePath(QStringLiteral("metadata #1 %25.json"));
  QVERIFY(exportThrough("exportModelFileDialog", QStringLiteral("Export Model"),
                        QUrl::fromLocalFile(metadataPath)));
  QFile metadata(metadataPath);
  QVERIFY(metadata.open(QIODevice::ReadOnly));
  QVERIFY(QJsonDocument::fromJson(metadata.readAll()).object().value("plates").isArray());
  QVERIFY(document->property("isDirty").toBool());
  QVERIFY(document->property("currentProjectPath").toString().isEmpty());
  QCOMPARE(exported.size(), 1);

  const auto copyPath = QDir(outDir).filePath(QStringLiteral("工程 #2 %23.3mf"));
  auto *project = backend_->findChild<ProjectService *>();
  QVERIFY(project);
  QSignalSpy copied(project, &ProjectService::project3mfExportFinished);
  QVERIFY(exportThrough("projectCopyFileDialog", QStringLiteral("导出项目 3MF..."),
                        QUrl::fromLocalFile(copyPath)));
  QTRY_COMPARE_WITH_TIMEOUT(copied.size(), 1, 30000);
  QVERIFY2(copied.first().first().toBool(), qPrintable(copied.first().last().toString()));
  QVERIFY(isNonEmptyFile(copyPath));
  QVERIFY(project->currentProjectPath().isEmpty());

  // One STL per object, into the picked folder.
  QVERIFY2(exportThrough("exportStlsFolderDialog", QStringLiteral("全部对象导出为 STL..."),
                         QUrl::fromLocalFile(stlDir)),
           "the STLs entry must open the folder dialog with the pick");
  QVERIFY2(isNonEmptyFile(QDir(stlDir).filePath(objectName + QStringLiteral(".stl"))),
           qPrintable(QStringLiteral("per-object STL missing in the picked folder: %1").arg(stlDir)));

  // Every object as one DRC, at the picked file.
  const QString oneDrc = QDir(outDir).filePath(QStringLiteral("全部 对象 空格.drc"));
  QVERIFY2(exportThrough("exportOneDrcFileDialog", QStringLiteral("全部对象导出为单个 DRC..."),
                         QUrl::fromLocalFile(oneDrc)),
           "the one-DRC entry must open the save dialog with the pick");
  QVERIFY2(isNonEmptyFile(oneDrc),
           qPrintable(QStringLiteral("one DRC missing at the picked path: %1").arg(oneDrc)));

  // One DRC per object, into the picked folder.
  QVERIFY2(exportThrough("exportDrcsFolderDialog", QStringLiteral("全部对象导出为多个 DRC..."),
                         QUrl::fromLocalFile(drcDir)),
           "the DRCs entry must open the folder dialog with the pick");
  QVERIFY2(isNonEmptyFile(QDir(drcDir).filePath(objectName + QStringLiteral(".drc"))),
           qPrintable(QStringLiteral("per-object DRC missing in the picked folder: %1").arg(drcDir)));

  QVERIFY2(scriptErrors.messages().isEmpty(),
           qPrintable(QStringLiteral("QML script errors: %1")
                          .arg(scriptErrors.messages().join(QStringLiteral("; ")))));
  releaseMainWindow(window);
}

void QmlInteractiveUiTests::dialogPickDecodesThroughBackend()
{
  // BackendContext::urlToLocalPath is the one QML-facing decoder: a file
  // url decodes exactly -- CJK, spaces and reserved characters alike --
  // and anything else keeps its string. The pickers that used to strip
  // "file:///" with a regex (which drops the POSIX root slash and leaves
  // reserved characters percent-encoded) now go through it; their real
  // accept chains are driven below with names a regex cannot handle.
  QmlScriptErrorCapture scriptErrors;
  const QString pickDir = QDir(tempDir_->path()).filePath(QStringLiteral("中文 选择 %23 目录"));
  QVERIFY(QDir().mkpath(pickDir));
  const QString stlPath = reservedCharacterStl(pickDir);
  const QString svgPath = QDir(pickDir).filePath(QStringLiteral("贴花 #2.svg"));
  const QString jsonPath = QDir(pickDir).filePath(QStringLiteral("概览 #3.json"));
  QVERIFY(QFile::copy(fixturePath(QStringLiteral("third_party/OrcaSlicer/tests/data/test_3mf/Prusa.stl")),
                      stlPath));
  QVERIFY(writeTextFile(svgPath, QStringLiteral(
      "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"20mm\" height=\"20mm\" "
      "viewBox=\"0 0 20 20\"><path d=\"M0 0 L20 0 L20 20 L0 20 Z\" fill=\"#000000\"/></svg>")));
  const QUrl stlPick = QUrl::fromLocalFile(stlPath);
  QVERIFY(stlPick.isLocalFile());
  QVERIFY(stlPick != QUrl(stlPath)); // the url is percent-encoded where the path is not

  // The decoder contract, called from QML itself.
  {
    QQmlComponent comp(engine_);
    comp.setData(R"QML(
import QtQuick
import OWzx
QtObject {
    property url pick: ""
    readonly property string decoded: Backend.urlToLocalPath(pick)
    readonly property string notAFileUrl: Backend.urlToLocalPath("/tmp/plain #1.obj")
}
)QML",
                  QUrl(QStringLiteral("qrc:/qml/OWzx/panels/preview/UrlDecodeProbe.qml")));
    QVERIFY2(!comp.isError(), qPrintable(comp.errorString()));
    std::unique_ptr<QObject> probe(comp.createWithInitialProperties(
        QVariantMap{{"pick", QVariant::fromValue(stlPick)}}));
    QVERIFY2(probe != nullptr, qPrintable(comp.errorString()));
    QCOMPARE(probe->property("decoded").toString(), stlPath);
    const auto withQueryChar = QDir(pickDir).filePath(QStringLiteral("文件 ?100%.stl"));
    QVERIFY(probe->setProperty("pick", QUrl::fromLocalFile(withQueryChar)));
    QCOMPARE(probe->property("decoded").toString(), withQueryChar);
    QCOMPARE(probe->property("notAFileUrl").toString(), QStringLiteral("/tmp/plain #1.obj"));
  }

  // The converted pickers, each driven through a real open / accept.
  struct Standalone
  {
    QObject *dialog;
    QQuickWindow *window;
  };
  QList<Standalone> opened;
  auto openStandalone = [&](const QString &qmlFile, const QVariantMap &props) -> QObject * {
    QQmlComponent comp(engine_, QUrl(qmlFile));
    if (comp.isError())
      return nullptr;
    auto *win = new QQuickWindow;
    win->resize(900, 700);
    QVariantMap all = props;
    all.insert(QStringLiteral("parent"), QVariant::fromValue(win->contentItem()));
    std::unique_ptr<QObject> obj(comp.createWithInitialProperties(all));
    if (!obj)
      return nullptr;
    QObject *dlg = obj.release();
    dlg->setParent(win);
    opened.append(Standalone{dlg, win});
    win->show();
    QCoreApplication::processEvents();
    QMetaObject::invokeMethod(dlg, "open");
    QCoreApplication::processEvents();
    return dlg;
  };
  auto pickerOf = [](QObject *dialog, const char *objectName) -> QObject * {
    return dialog->findChild<QObject *>(QLatin1String(objectName));
  };
  // What the picker's own button does (open), then the user's accept.
  auto pickThrough = [this](QObject *picker, const QUrl &pick) -> bool {
    return picker != nullptr && presetPick(picker, pick)
        && QMetaObject::invokeMethod(picker, "open") && acceptOpenDialog(picker, pick);
  };

  // CreatePresetsDialog: the hot-bed model / texture pickers store the
  // decoded path for the new printer preset.
  QObject *presets = openStandalone(
      QStringLiteral("qrc:/qml/OWzx/dialogs/CreatePresetsDialog.qml"),
      QVariantMap{{"configVm", vmProp("configViewModel")}, {"selectedCategory", 0}});
  QVERIFY2(presets != nullptr, "CreatePresetsDialog must open");
  QVERIFY2(pickThrough(pickerOf(presets, "createPresetsBedStlDialog"), stlPick),
           "the hot-bed model picker must accept the pick");
  QCOMPARE(presets->property("bedStlPath").toString(), stlPath);
  QVERIFY(pickThrough(pickerOf(presets, "createPresetsBedSvgDialog"), QUrl::fromLocalFile(svgPath)));
  QCOMPARE(presets->property("bedSvgPath").toString(), svgPath);

  // BedShapeDialog: the custom-page STL picker projects the decoded file
  // (Prusa.stl yields an outline) and the texture picker stores the decoded
  // path; opening the dialog itself seeds both from the bed asset urls.
  QObject *bedShape = openStandalone(
      QStringLiteral("qrc:/qml/OWzx/dialogs/BedShapeDialog.qml"),
      QVariantMap{{"editorVm", vmProp("editorViewModel")}});
  QVERIFY2(bedShape != nullptr, "BedShapeDialog must open");
  {
    // Opening the dialog seeds the texture / model paths from the bed asset
    // urls: the seeded value is the url's local path ("" without an asset).
    auto *editorVm = backend_->property("editorViewModel").value<QObject *>();
    const QUrl textureUrl = editorVm->property("bedTextureUrl").toUrl();
    const QUrl modelUrl = editorVm->property("bedModelUrl").toUrl();
    QCOMPARE(bedShape->property("customTexture").toString(),
             textureUrl.isLocalFile() ? textureUrl.toLocalFile() : QString());
    QCOMPARE(bedShape->property("customModel").toString(),
             modelUrl.isLocalFile() ? modelUrl.toLocalFile() : QString());
  }
  QVERIFY(pickThrough(pickerOf(bedShape, "bedShapeStlDialog"), stlPick));
  QVERIFY2(bedShape->property("customOutline").toList().size() > 0,
           "the picked STL must project to a page outline");
  QVERIFY(pickThrough(pickerOf(bedShape, "bedShapeTextureDialog"), QUrl::fromLocalFile(svgPath)));
  QCOMPARE(bedShape->property("customTexture").toString(), svgPath);

  // PrintHostDialog: the CA certificate picker fills the path field.
  QObject *printHost = openStandalone(QStringLiteral("qrc:/qml/OWzx/dialogs/PrintHostDialog.qml"),
                                      QVariantMap());
  QVERIFY2(printHost != nullptr, "PrintHostDialog must open");
  QVERIFY(pickThrough(pickerOf(printHost, "printHostCaFileDialog"), stlPick));
  QObject *caField = printHost->findChild<QObject *>(QStringLiteral("printHostCaFileField"));
  QVERIFY2(caField != nullptr, "PrintHostDialog must expose its CA certificate path field");
  QCOMPARE(caField->property("text").toString(), stlPath);

  // TroubleshootDialog: the overview export writes its JSON to the decoded
  // path through the monitor view model.
  QObject *troubleshoot = openStandalone(
      QStringLiteral("qrc:/qml/OWzx/dialogs/TroubleshootDialog.qml"),
      QVariantMap{{"monitorVm", vmProp("monitorViewModel")}});
  QVERIFY2(troubleshoot != nullptr, "TroubleshootDialog must open");
  QVERIFY(pickThrough(pickerOf(troubleshoot, "troubleshootExportJsonDialog"), QUrl::fromLocalFile(jsonPath)));
  QVERIFY2(!readTextFile(jsonPath).trimmed().isEmpty(),
           "the overview JSON must be written to the decoded path");

  for (const Standalone &item : opened) {
    QMetaObject::invokeMethod(item.dialog, "close");
    item.window->hide();
    item.window->deleteLater();
  }
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  QCoreApplication::processEvents();

  QVERIFY2(scriptErrors.messages().isEmpty(),
           qPrintable(QStringLiteral("QML script errors: %1")
                          .arg(scriptErrors.messages().join(QStringLiteral("; ")))));
}

void QmlInteractiveUiTests::ad1ConvertedDialogsDecodeThroughBackend()
{
  // AD-1 sweep (5.2 batch 1): the last hand-written file:// decoders
  // (substring + percent decode duplicating the Backend contract) route
  // through BackendContext::urlToLocalPath. Every accept chain below runs
  // for real under a CJK/space name a hand decoder cannot recover.
  QmlScriptErrorCapture scriptErrors;
  const QString pickDir = QDir(tempDir_->path()).filePath(QStringLiteral("中文 目录 %23"));
  QVERIFY(QDir().mkpath(pickDir));
  const QString stlPath = reservedCharacterStl(pickDir);
  QVERIFY(QFile::copy(fixturePath(QStringLiteral("third_party/OrcaSlicer/tests/data/test_3mf/Prusa.stl")),
                      stlPath));
  const QUrl stlPick = QUrl::fromLocalFile(stlPath);
  QVERIFY(stlPick.isLocalFile());
  const char *loadContextName = "PrepareContextMenus";
  const QString loadItemText = QCoreApplication::translate(loadContextName, "Load...");
  const QString loadItemFallback = QStringLiteral("Load...");

  // 1. ProjectPage import: the page-local urlToLocalPath duplicate is gone;
  //    the pick decodes through Backend.urlToLocalPath and
  //    EditorViewModel::loadFile really loads the model.
  {
    ProjectService project;
    SliceService slice(&project);
    EditorViewModel editor(&project, &slice);
    QQmlComponent comp(engine_, QUrl(QStringLiteral("qrc:/qml/OWzx/pages/ProjectPage.qml")));
    QVERIFY2(!comp.isError(), qPrintable(comp.errorString()));
    QQuickWindow win;
    win.resize(900, 700);
    QObject *projectVm = backend_->property("projectViewModel").value<QObject *>();
    QVERIFY(projectVm != nullptr);
    std::unique_ptr<QObject> page(comp.createWithInitialProperties(QVariantMap{
        {QStringLiteral("projectVm"), QVariant::fromValue<QObject *>(projectVm)},
        {QStringLiteral("editorVm"), QVariant::fromValue<QObject *>(&editor)}}));
    QVERIFY2(page != nullptr, qPrintable(comp.errorString()));
    QQuickItem *pageItem = qobject_cast<QQuickItem *>(page.get());
    QVERIFY(pageItem != nullptr);
    pageItem->setParentItem(win.contentItem());
    page->setParent(&win);
    page.release();
    win.show();
    QTest::qWaitForWindowExposed(&win);
    QCoreApplication::processEvents();

    QObject *dlg = pageItem->findChild<QObject *>(QStringLiteral("projectPageImportModelDialog"));
    QVERIFY2(dlg != nullptr, "the ProjectPage import dialog must expose its objectName");
    QVERIFY(presetPick(dlg, stlPick));
    QVERIFY(QMetaObject::invokeMethod(dlg, "open"));
    QVERIFY(acceptOpenDialog(dlg, stlPick));
    QTRY_COMPARE_WITH_TIMEOUT(editor.property("modelCount").toInt(), 1, 30000);
    win.hide();
  }

  // 2. ExportPresetBundleDialog folder pick: the FolderDialog accept
  //    decodes through Backend.urlToLocalPath and hands the path to
  //    ConfigViewModel::exportBundleIni; a real user preset is exported so
  //    the outcome notification embeds the decoded CJK directory verbatim.
  {
    const QString bundleDir = QDir(tempDir_->path()).filePath(QStringLiteral("导出 目录 %25"));
    QVERIFY(QDir().mkpath(bundleDir));
    // A scratch user preset dir keeps the app preset library untouched.
    auto *presetSvc = qobject_cast<PresetService *>(backend_->presetService());
    QVERIFY(presetSvc != nullptr);
    const QString scratchPresetDir = QDir(tempDir_->path()).filePath(QStringLiteral("ad1 presets"));
    QVERIFY(QDir().mkpath(scratchPresetDir));
    presetSvc->setUserPresetDir(scratchPresetDir);
    const auto restorePresetDir = qScopeGuard([&] { presetSvc->setUserPresetDir(QString()); });
    QQmlComponent comp(engine_, QUrl(QStringLiteral("qrc:/qml/OWzx/dialogs/ExportPresetBundleDialog.qml")));
    QVERIFY2(!comp.isError(), qPrintable(comp.errorString()));
    QQuickWindow win;
    win.resize(900, 700);
    QObject *configVm = backend_->property("configViewModel").value<QObject *>();
    QVERIFY(configVm != nullptr);
    // A scratch user preset so the export writes for real (and its outcome
    // notification embeds the decoded path).
    bool ok = false;
    const QString presetName = QStringLiteral("AD1ExportPLA");
    const QVariantMap plaOverrides{
        {QStringLiteral("filament_flow_ratio"), 0.973},
        {QStringLiteral("filament_type"), QStringList{QStringLiteral("PLA")}}};
    QVERIFY(QMetaObject::invokeMethod(configVm, "createPresetFromBase", Q_RETURN_ARG(bool, ok),
                                      Q_ARG(int, 1), Q_ARG(QString, presetName),
                                      Q_ARG(QString, QStringLiteral("Creality Generic PLA")),
                                      Q_ARG(QVariantMap, plaOverrides),
                                      Q_ARG(bool, false)));
    QVERIFY(ok);
    std::unique_ptr<QObject> dlgObj(comp.createWithInitialProperties(QVariantMap{
        {QStringLiteral("configVm"), QVariant::fromValue<QObject *>(configVm)},
        {QStringLiteral("parent"), QVariant::fromValue(win.contentItem())}}));
    QVERIFY2(dlgObj != nullptr, qPrintable(comp.errorString()));
    dlgObj->setParent(&win);
    QObject *bundleDialog = dlgObj.get();
    dlgObj.release();
    win.show();
    QTest::qWaitForWindowExposed(&win);
    QCoreApplication::processEvents();

    QObject *dialog = win.findChild<QObject *>(QStringLiteral("exportPresetBundleFolderDialog"));
    QVERIFY2(dialog != nullptr, "the export folder dialog must expose its objectName");
    QObject *notifications = backend_->property("notificationViewModel").value<QObject *>();
    QVERIFY(notifications != nullptr);
    // This engine also handled earlier imports. Their notifications can
    // fill every visible slot and defer the export feedback until dismissal.
    dismissInheritedNotifications();
    const QUrl folderPick = QUrl::fromLocalFile(bundleDir);
    // The real chain opens the CxDialog first; the folder picker hangs off
    // its chrome. The QtQuick FolderDialog writes its default folder back
    // over a preset on the first open, so take the same route the shell
    // tests use: open once, reject, preset the pick, then accept.
    QVERIFY(QMetaObject::invokeMethod(bundleDialog, "open"));
    QCoreApplication::processEvents();
    QVERIFY(QMetaObject::invokeMethod(dialog, "open"));
    QVERIFY(waitUntil([&]() { return dialog->property("visible").toBool(); }, 5000));
    QVERIFY(QMetaObject::invokeMethod(dialog, "reject"));
    QVERIFY(waitUntil([&]() { return !dialog->property("visible").toBool(); }, 5000));
    // Select the scratch preset so the export writes for real.
    QVERIFY(bundleDialog->setProperty("selectedPresets",
                                      QVariantMap{{presetName, true}}));
    // A conflicting manifest must leave the selection available for retry.
    QFile occupied(QDir(bundleDir).filePath(QStringLiteral("index.json")));
    QVERIFY(occupied.open(QIODevice::WriteOnly | QIODevice::NewOnly));
    QCOMPARE(occupied.write("keep"), 4);
    occupied.close();
    QVERIFY(presetPick(dialog, folderPick));
    QVERIFY(QMetaObject::invokeMethod(dialog, "open"));
    QVERIFY(acceptOpenDialog(dialog, folderPick));
    QTRY_COMPARE(backend_->visibleNotificationCount(), 1);
    QVERIFY(bundleDialog->property("visible").toBool());
    QVERIFY(occupied.open(QIODevice::ReadOnly));
    QCOMPARE(occupied.readAll(), QByteArray("keep"));
    QVERIFY(occupied.remove());
    dismissInheritedNotifications();
    QVERIFY(presetPick(dialog, folderPick));
    QVERIFY(QMetaObject::invokeMethod(dialog, "open"));
    QVERIFY(acceptOpenDialog(dialog, folderPick));

    // The bundle really writes into the decoded CJK directory and the
    // outcome notification embeds the same decoded path.
    const QString manifest = QDir(bundleDir).filePath(QStringLiteral("index.json"));
    QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(manifest), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(notifications->property("notificationStack").toList().size() == 1,
                             5000);
    const QVariantList stack = notifications->property("notificationStack").toList();
    bool sawDecodedPath = false;
    for (const QVariant &entry : stack)
      sawDecodedPath = sawDecodedPath
          || entry.toMap().value(QStringLiteral("message")).toString().contains(bundleDir);
    QVERIFY2(sawDecodedPath,
             qPrintable(QStringLiteral("the export outcome must embed the decoded CJK path, got: %1")
                            .arg(stack.first().toMap().value(QStringLiteral("message")).toString())));

    QVERIFY(presetSvc->deletePreset(presetName));
    QVERIFY(!presetSvc->hasPreset(presetName));
    QVERIFY(backend_->topbarImportConfigs(QUrl::fromLocalFile(manifest).toString()));
    QVERIFY(presetSvc->hasPreset(presetName));
    QCOMPARE(presetSvc->presetCategory(presetName), int(PresetService::FilamentCat));
    QCOMPARE(presetSvc->presetValue(presetName, QStringLiteral("filament_flow_ratio")).toDouble(), 0.973);

    // Save the restored preset as an Orca bundle. A collision must preserve
    // both the original bytes and the selection for the next save.
    dismissInheritedNotifications();
    QTRY_VERIFY(!bundleDialog->property("visible").toBool());
    QVERIFY(QMetaObject::invokeMethod(bundleDialog, "open"));
    QTRY_VERIFY(bundleDialog->property("opened").toBool());
    auto *save = win.findChild<QObject *>("exportOrcaBundleFileDialog");
    auto *button = namedVisualChild(win.contentItem(), "exportOrcaBundleButton");
    QVERIFY(save && button && !button->isEnabled());
    QVERIFY(bundleDialog->setProperty("selectedPresets", QVariantMap{{presetName, true}}));
    QSignalSpy completed(configVm, SIGNAL(orcaBundleExported(int)));
    QSignalSpy busy(bundleDialog, SIGNAL(exportingChanged()));
    QVERIFY(completed.isValid() && busy.isValid());
    for (bool collision : {true, false}) {
      const auto path = QDir(bundleDir).filePath(collision ? "已有.orca_bundle" : "新 预设 %25.orca_bundle");
      if (collision)
        QVERIFY(writeTextFile(path, "keep"));
      const QUrl pick = QUrl::fromLocalFile(path);
      QVERIFY(presetPick(save, pick));
      QTRY_VERIFY(button->isEnabled());
      QVERIFY(clickItemCenter(&win, button));
      QVERIFY(acceptOpenDialog(save, pick));
      QTRY_COMPARE_WITH_TIMEOUT(completed.size(), 1, 10000);
      QCOMPARE(completed.takeFirst().first().toInt(), collision ? -1 : 1);
      QCOMPARE(busy.size(), 2);
      busy.clear();
      QTRY_COMPARE(bundleDialog->property("visible").toBool(), collision);
      QFile archive(path);
      QVERIFY(archive.open(QIODevice::ReadOnly));
      if (collision)
        QCOMPARE(archive.readAll(), QByteArray("keep"));
      else
        QCOMPARE(archive.read(4), QByteArray("PK\003\004"));
    }
    QVERIFY(presetSvc->deletePreset(presetName));
    win.hide();
  }

  // 3. PrepareContextMenus add-part dialog through the REAL menu walk: the
  //    object context menu's "Load..." item creates the FileDialog, whose
  //    accept decodes through Backend.urlToLocalPath and really imports the
  //    STL as a part volume of the selected object.
  {
    ProjectService project;
    SliceService slice(&project);
    EditorViewModel editor(&project, &slice);
    QVERIFY(editor.addPrimitiveToPlate(0) >= 0);
    editor.rebuildAndNotify();
    editor.selectObject(0);
    // The bridge sets the context probes before opening the menu
    // (ViewportContextTarget::Object + the object's instance); addVolume is
    // gated on hasObject.
    QCOMPARE(editor.synchronizeViewportContext(0, 0, -1, 0, 0), 1); // ContextMenuObject
    QVERIFY(editor.contextActionAvailable(QStringLiteral("addVolume")));

    QQmlComponent comp(engine_, QUrl(QStringLiteral("qrc:/qml/OWzx/components/PrepareContextMenus.qml")));
    QVERIFY2(!comp.isError(), qPrintable(comp.errorString()));
    QQuickWindow win;
    win.resize(900, 700);
    std::unique_ptr<QObject> menusObj(comp.createWithInitialProperties(QVariantMap{
        {QStringLiteral("editorVm"), QVariant::fromValue<QObject *>(&editor)}}));
    QVERIFY2(menusObj != nullptr, qPrintable(comp.errorString()));
    QQuickItem *menusItem = qobject_cast<QQuickItem *>(menusObj.get());
    QVERIFY(menusItem != nullptr);
    menusItem->setParentItem(win.contentItem());
    menusObj->setParent(&win);
    QObject *menusRoot = menusObj.get();
    menusObj.release();
    win.show();
    QTest::qWaitForWindowExposed(&win);
    QCoreApplication::processEvents();

    const auto clickItem = [&win](QQuickItem *item) -> bool {
      if (!item || !item->isVisible())
        return false;
      const QPointF centre = item->mapToScene(QPointF(item->width() / 2, item->height() / 2));
      QTest::mouseClick(&win, Qt::LeftButton, Qt::NoModifier, centre.toPoint());
      QTest::qWait(40);
      QCoreApplication::processEvents();
      return true;
    };
    const auto itemText = [](QQuickItem *item) {
      return item->property("text").toString().section(QLatin1Char('\t'), 0, 0).trimmed();
    };
    const auto isLoadItem = [&itemText, &loadItemText, &loadItemFallback](QQuickItem *item) {
      const QString text = itemText(item);
      return text == loadItemText || text == loadItemFallback;
    };

    bool openedFileDialog = false;
    // QML Menus are object children, not visual items: walk the object tree.
    const QList<QObject *> allChildren = menusRoot->findChildren<QObject *>();
    for (QObject *menuObj : allChildren) {
      if (menuObj->parent() != menusRoot)
        continue; // top-level menus only; nested ones are reached by walking
      if (menuObj->metaObject()->indexOfMethod("itemAt(int)") < 0
          || menuObj->metaObject()->indexOfMethod("open()") < 0)
        continue;
      if (!QMetaObject::invokeMethod(menuObj, "open"))
        continue;
      QCoreApplication::processEvents();
      const int count = menuObj->property("count").toInt();
      for (int i = 0; i < count && !openedFileDialog; ++i) {
        QQuickItem *item = nullptr;
        if (!QMetaObject::invokeMethod(menuObj, "itemAt", Q_RETURN_ARG(QQuickItem *, item), Q_ARG(int, i)))
          continue;
        QObject *subMenu = item ? item->property("subMenu").value<QObject *>() : nullptr;
        if (!subMenu)
          continue;
        // Nested popup clicks race the popup transitions under offscreen
        // software rendering, so the walk drives each submenu open
        // directly; what stays real is the Load item trigger and the
        // accept chain behind it.
        QMetaObject::invokeMethod(subMenu, "close");
        if (!QMetaObject::invokeMethod(subMenu, "open")
            || !waitUntil([&]() { return subMenu->property("visible").toBool(); }, 3000)) {
          QMetaObject::invokeMethod(subMenu, "close");
          continue;
        }
        const int subCount = subMenu->property("count").toInt();
        for (int j = 0; j < subCount && !openedFileDialog; ++j) {
          QQuickItem *subItem = nullptr;
          if (!QMetaObject::invokeMethod(subMenu, "itemAt",
                                         Q_RETURN_ARG(QQuickItem *, subItem), Q_ARG(int, j)))
            continue;
          if (!subItem || !isLoadItem(subItem))
            continue;
          // Trigger the real onTriggered chain: the item's action first
          // (fires the handler without popup-click races), a real click
          // as the fallback.
          QObject *action = subItem->property("action").value<QObject *>();
          if (action && QMetaObject::invokeMethod(action, "trigger"))
            openedFileDialog = true;
          else if (clickItem(subItem))
            openedFileDialog = true;
          QVERIFY2(openedFileDialog, "the Load item must be enabled for a selected object");
          break;
        }
        QMetaObject::invokeMethod(subMenu, "close");
      }
      QMetaObject::invokeMethod(menuObj, "close");
      if (openedFileDialog)
        break;
    }
    QVERIFY2(openedFileDialog, "the Add Part > Load... menu walk must reach the file dialog");

    QObject *dlg = nullptr;
    QTRY_VERIFY_WITH_TIMEOUT(
        (dlg = win.findChild<QObject *>(QStringLiteral("prepareAddPartFileDialog"))) != nullptr,
        5000);
    // The menu trigger already opened the picker; a preset set while it is
    // open is ignored, so reject once, preset, then take the accept route.
    QVERIFY(waitUntil([&]() { return dlg->property("visible").toBool(); }, 5000));
    QVERIFY(QMetaObject::invokeMethod(dlg, "reject"));
    QVERIFY(waitUntil([&]() { return !dlg->property("visible").toBool(); }, 5000));
    QVERIFY(presetPick(dlg, stlPick));
    QVERIFY(QMetaObject::invokeMethod(dlg, "open"));
    QVERIFY(acceptOpenDialog(dlg, stlPick));
    QTRY_COMPARE_WITH_TIMEOUT(int(project.rawModel()->objects[0]->volumes.size()), 2, 15000);
    win.hide();
  }

  QVERIFY2(scriptErrors.messages().isEmpty(),
           qPrintable(QStringLiteral("QML script errors: %1")
                          .arg(scriptErrors.messages().join(QStringLiteral("; ")))));
}

// ── 5.2 batch 2: real-window CloneDialog + PrimitiveSizeDialog flows ───────

void QmlInteractiveUiTests::cloneDialogRealFlow()
{
  // Every Clone entry routes through editorVm.requestCloneDialog() and the
  // page shell opens the real CloneDialog (upstream Plater::clone_selection
  // -> CloneDialog, reachable from the object context menu, the Edit menu
  // and Ctrl+K). OK clones N inside one "Selection-clone" macro, the Fill
  // button runs the instances fill (upstream CloneDialog.cpp:45-51) and
  // Cancel changes nothing. The Preferences primitive-size switch rides the
  // same window. Zero QML script errors throughout.
  QmlScriptErrorCapture scriptErrors;
  QQuickWindow *window = loadMainWindow();
  QVERIFY(window != nullptr);
  auto *editor = qobject_cast<EditorViewModel *>(
      backend_->property("editorViewModel").value<QObject *>());
  QVERIFY(editor != nullptr);
  backend_->setDirtyProjectChoice(2);
  backend_->topbarNewProject();
  QCoreApplication::processEvents();
  QVERIFY(editor->addPrimitiveToPlate(0));
  QCoreApplication::processEvents();
  QCOMPARE(editor->property("modelCount").toInt(), 1);
  // The user selects the object they want to clone before hitting the
  // Clone entry (upstream clone_selection guards on the selection).
  QVERIFY(QMetaObject::invokeMethod(editor, "selectObject", Q_ARG(int, 0)));
  QCoreApplication::processEvents();

  const auto clickCenter = [window](QQuickItem *item) -> bool {
    if (!item || !item->isVisible())
      return false;
    const QPointF c = item->mapToScene(QPointF(item->width() * 0.5, item->height() * 0.5));
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, c.toPoint());
    QCoreApplication::processEvents();
    QTest::qWait(40);
    return true;
  };
  const auto findButtonByText = [window](const QString &text) -> QQuickItem * {
    QList<QQuickItem *> all;
    const std::function<void(QQuickItem *)> collect = [&](QQuickItem *item) {
      all.append(item);
      for (QQuickItem *child : item->childItems())
        collect(child);
    };
    collect(window->contentItem());
    for (QQuickItem *item : all) {
      if (item->isVisible()
          && std::strstr(item->metaObject()->className(), "Button") != nullptr
          && item->property("text").toString() == text)
        return item;
    }
    return nullptr;
  };

  // Ctrl+K opens the real dialog (the shortcut routes through
  // requestCloneDialog like every other entry).
  // First verify the shared entry opens the dialog (the handler every menu
  // entry calls), then drive the real Ctrl+K chord on top.
  QVERIFY(QMetaObject::invokeMethod(editor, "requestCloneDialog"));
  QCoreApplication::processEvents();
  QTest::qWait(60);
  QObject *dialog = window->findChild<QObject *>(QStringLiteral("cloneDialog"));
  QVERIFY2(dialog != nullptr, "requestCloneDialog must open the real CloneDialog");
  QTRY_VERIFY_WITH_TIMEOUT(dialog->property("visible").toBool(), 3000);
  QQuickItem *cancelFirst = findButtonByText(QStringLiteral("取消"));
  QVERIFY2(clickCenter(cancelFirst), "the cancel button must be visible");
  QTRY_VERIFY_WITH_TIMEOUT(!dialog->property("visible").toBool(), 3000);
  QTest::keyClick(window, Qt::Key_K, Qt::ControlModifier);
  QCoreApplication::processEvents();
  QTest::qWait(60);
  QTRY_VERIFY_WITH_TIMEOUT(dialog->property("visible").toBool(), 3000);

  // Cancel: real click, no change and no undo entry.
  QQuickItem *cancelButton = findButtonByText(QStringLiteral("取消"));
  QVERIFY2(clickCenter(cancelButton), "the cancel button must be visible");
  QTRY_VERIFY_WITH_TIMEOUT(!dialog->property("visible").toBool(), 3000);
  QCOMPARE(editor->property("modelCount").toInt(), 1);
  // (The Add-Primitive step itself pushed undo; the cancel added none.)

  // OK: seed the count through the spin box's own value property (the same
  // writable state the step buttons edit) and click 确定 for real.
  QVERIFY(QMetaObject::invokeMethod(editor, "requestCloneDialog"));
  QTRY_VERIFY_WITH_TIMEOUT(dialog->property("visible").toBool(), 3000);
  {
    bool seeded = false;
    const QList<QObject *> children = dialog->findChildren<QObject *>();
    for (QObject *child : children) {
      if (child->metaObject()->className()
          && std::strstr(child->metaObject()->className(), "SpinBox") != nullptr
          && child->property("value").isValid()) {
        QVERIFY(child->setProperty("value", 3));
        seeded = true;
        break;
      }
    }
    QVERIFY2(seeded, "the clone count spin box must exist inside the dialog");
  }
  QQuickItem *okButton = findButtonByText(QStringLiteral("确定"));
  QVERIFY2(clickCenter(okButton), "the OK button must be visible");
  QTRY_VERIFY_WITH_TIMEOUT(!dialog->property("visible").toBool(), 3000);
  QTRY_COMPARE_WITH_TIMEOUT(editor->property("modelCount").toInt(), 4, 30000);
  QVERIFY(editor->undoRedoManager()->canUndo());
  editor->undoRedoManager()->undo();
  QCoreApplication::processEvents();
  QCOMPARE(editor->property("modelCount").toInt(), 1);
  editor->undoRedoManager()->redo();
  QCoreApplication::processEvents();
  QCOMPARE(editor->property("modelCount").toInt(), 4);

  // Fill: the left 铺满 button runs the instances fill and closes; the
  // selected object (the last clone round) gains instances.
  const int fillInstanceBefore =
      editor->objectInstanceCount(editor->selectedObjectIndex());
  QVERIFY(QMetaObject::invokeMethod(editor, "requestCloneDialog"));
  QTRY_VERIFY_WITH_TIMEOUT(dialog->property("visible").toBool(), 3000);
  QQuickItem *fillButton = findButtonByText(QStringLiteral("铺满"));
  QVERIFY2(fillButton != nullptr, "the Fill button must exist");
  QVERIFY2(clickCenter(fillButton), "the Fill button must be visible");
  QTRY_VERIFY_WITH_TIMEOUT(!dialog->property("visible").toBool(), 3000);
  QTRY_VERIFY_WITH_TIMEOUT(!editor->property("arranging").toBool(), 30000);
  QVERIFY2(editor->objectInstanceCount(editor->selectedObjectIndex()) > fillInstanceBefore,
           "the instances fill must add instances of the selected object");
  QVERIFY(editor->undoRedoManager()->canUndo());

  // Empty-selection guard: upstream clone_selection refuses silently.
  QVERIFY(QMetaObject::invokeMethod(editor, "clearObjectSelection"));
  QCoreApplication::processEvents();
  QVERIFY(QMetaObject::invokeMethod(editor, "requestCloneDialog"));
  QVERIFY(!dialog->property("visible").toBool());

  // The real Preferences switch flips the primitive-size dialog preference
  // (upstream Preferences.cpp:1892 toggle; the dialog's Don't-show-again
  // writes the same store through the VM).
  editor->setPrimitiveSizeDialogEnabled(true);
  QCOMPARE(editor->primitiveSizeDialogEnabled(), true);
  {
    QObject *host = window->findChild<QObject *>(QStringLiteral("preferencesDialogHost"));
    QVERIFY2(host != nullptr, "the preferences dialog host must exist in the shell");
    // The toggle lives on the General page; force the category before open
    // (the persisted category may point elsewhere).
    QObject *settingsVm = backend_->property("settingsViewModel").value<QObject *>();
    QVERIFY(settingsVm != nullptr);
    settingsVm->setProperty("prefCategory", 0);
    QVERIFY(QMetaObject::invokeMethod(host, "open"));
    QTRY_VERIFY_WITH_TIMEOUT(host->property("visible").toBool(), 5000);
    QQuickItem *rowText = nullptr;
    QTRY_VERIFY_WITH_TIMEOUT(rowText != nullptr || [&]() {
      QList<QQuickItem *> all;
      const std::function<void(QQuickItem *)> collect = [&](QQuickItem *item) {
        all.append(item);
        for (QQuickItem *child : item->childItems())
          collect(child);
      };
      collect(window->contentItem());
      for (QQuickItem *item : all) {
        if (item->isVisible() && item->property("text").toString()
                == QStringLiteral("添加原始体时询问尺寸")) {
          rowText = item;
          return true;
        }
      }
      return false;
    }(), 5000);
    QQuickItem *sw = nullptr;
    const std::function<void(QQuickItem *)> findSwitch = [&](QQuickItem *item) {
      if (std::strstr(item->metaObject()->className(), "Switch") != nullptr)
        sw = item;
      for (QQuickItem *child : item->childItems())
        findSwitch(child);
    };
    findSwitch(rowText->parentItem());
    QVERIFY2(sw != nullptr && sw->isVisible(), "the preferences switch must render");
    QVERIFY2(clickCenter(sw), "the preferences switch must be clickable");
    QTRY_COMPARE_WITH_TIMEOUT(editor->primitiveSizeDialogEnabled(), false, 3000);
    QVERIFY2(clickCenter(sw), "the preferences switch must be clickable again");
    QTRY_COMPARE_WITH_TIMEOUT(editor->primitiveSizeDialogEnabled(), true, 3000);
    QMetaObject::invokeMethod(host, "close");
  }

  QVERIFY2(scriptErrors.messages().isEmpty(),
           qPrintable(QStringLiteral("QML script errors: %1")
                          .arg(scriptErrors.messages().join(QStringLiteral("; ")))));
  releaseMainWindow(window);
}

void QmlInteractiveUiTests::primitiveSizeDialogRealFlow()
{
  // The add-primitive flow through the real size dialog, hosted on a real
  // PreparePage (the same composition the shell builds): cancel creates
  // nothing (and no undo entry); a custom size with save-as-default lands
  // an exactly sized mesh with working undo/redo; the dialog re-opens
  // seeded with the saved size; don't-show-again makes the next in-object
  // add immediate; the VM toggle (the Preferences switch handler)
  // re-enables. Zero QML script errors.
  QmlScriptErrorCapture scriptErrors;
  ProjectService project;
  SliceService slice(&project);
  EditorViewModel editor(&project, &slice);
  UndoRedoManager undoManager;
  editor.setUndoRedoManager(&undoManager);
  // The save-as-default / don't-show-again preferences ride the app
  // settings store; run against a scratch identity so nothing persists.
  const ScopedTestProfile profile;
  QVERIFY(profile.isValid());
  AppSettingsService scratchSettings;
  editor.setAppSettingsService(&scratchSettings);

  QQmlComponent comp(engine_, QUrl(QStringLiteral("qrc:/qml/OWzx/pages/PreparePage.qml")));
  QVERIFY2(!comp.isError(), qPrintable(comp.errorString()));
  QQuickWindow *win = new QQuickWindow;
  win->resize(1200, 800);
  std::unique_ptr<QObject> obj(comp.createWithInitialProperties(
      QVariantMap{{"editorVm", QVariant::fromValue<QObject *>(&editor)},
                  {"configVm", vmProp("configViewModel")}}));
  QVERIFY2(obj, qPrintable(comp.errorString()));
  auto *page = qobject_cast<QQuickItem *>(obj.get());
  QVERIFY(page != nullptr);
  page->setParentItem(win->contentItem());
  obj->setParent(win);
  obj.release();
  page->setWidth(1200);
  page->setHeight(800);
  win->show();
  QTest::qWaitForWindowExposed(win);
  QCoreApplication::processEvents();
  QCoreApplication::processEvents();

  const auto clickCenter = [win](QQuickItem *item) -> bool {
    if (!item || !item->isVisible())
      return false;
    const QPointF c = item->mapToScene(QPointF(item->width() * 0.5, item->height() * 0.5));
    QTest::mouseClick(win, Qt::LeftButton, Qt::NoModifier, c.toPoint());
    QCoreApplication::processEvents();
    QTest::qWait(40);
    return true;
  };
  const auto findButtonByText = [win](const QString &text) -> QQuickItem * {
    QList<QQuickItem *> all;
    const std::function<void(QQuickItem *)> collect = [&](QQuickItem *item) {
      all.append(item);
      for (QQuickItem *child : item->childItems())
        collect(child);
    };
    collect(win->contentItem());
    for (QQuickItem *item : all) {
      if (item->isVisible()
          && std::strstr(item->metaObject()->className(), "Button") != nullptr
          && item->property("text").toString() == text)
        return item;
    }
    return nullptr;
  };
  const auto findCheckBoxByText = [win](const QString &text) -> QQuickItem * {
    QList<QQuickItem *> all;
    const std::function<void(QQuickItem *)> collect = [&](QQuickItem *item) {
      all.append(item);
      for (QQuickItem *child : item->childItems())
        collect(child);
    };
    collect(win->contentItem());
    for (QQuickItem *item : all) {
      if (item->isVisible()
          && std::strstr(item->metaObject()->className(), "CheckBox") != nullptr
          && item->property("text").toString() == text)
        return item;
    }
    return nullptr;
  };
  const auto invokeAddFlow = [page](int primitiveType, int volumeType) -> bool {
    return QMetaObject::invokeMethod(page, "requestAddPrimitiveFlow",
                                     Q_ARG(QVariant, QVariant(primitiveType)),
                                     Q_ARG(QVariant, QVariant(volumeType)));
  };
  QObject *dialog = win->findChild<QObject *>(QStringLiteral("primitiveSizeDialog"));
  QVERIFY2(dialog != nullptr, "PreparePage must host the PrimitiveSizeDialog");

  // 1. Empty bed + Cancel: no object, no undo entry (upstream: the snapshot
  //    is taken after the dialog confirms, so a cancel leaves nothing).
  QVERIFY2(invokeAddFlow(0, -1), "the add-primitive flow must run");
  QTRY_VERIFY_WITH_TIMEOUT(dialog->property("visible").toBool(), 3000);
  QQuickItem *cancelButton = findButtonByText(QStringLiteral("取消"));
  QVERIFY2(clickCenter(cancelButton), "the cancel button must be visible");
  QTRY_VERIFY_WITH_TIMEOUT(!dialog->property("visible").toBool(), 3000);
  QCOMPARE(project.modelCount(), 0);
  QVERIFY(!undoManager.canUndo());

  // 2. Custom size + Save as default + OK: a 40x30x20 cube lands. The field
  //    edits go through the real text inputs.
  QVERIFY2(invokeAddFlow(0, -1), "the add-primitive flow must run again");
  QTRY_VERIFY_WITH_TIMEOUT(dialog->property("visible").toBool(), 3000);
  {
    QList<QQuickItem *> dialogItems;
    QQuickItem *dialogItem = dialog->property("contentItem").value<QQuickItem *>();
    QVERIFY(dialogItem != nullptr);
    const std::function<void(QQuickItem *)> collect = [&](QQuickItem *item) {
      dialogItems.append(item);
      for (QQuickItem *child : item->childItems())
        collect(child);
    };
    collect(dialogItem);
    // Let the popup transition finish before the first field interaction
    // (a click during the fade-in lands on the dim overlay).
    for (int pump = 0; pump < 6; ++pump) {
      (void)win->grabWindow();
      QCoreApplication::processEvents();
      QTest::qWait(50);
    }
    QList<QQuickItem *> fields;
    for (QQuickItem *item : dialogItems) {
      if (std::strstr(item->metaObject()->className(), "TextField") != nullptr
          && item->isVisible())
        fields.append(item);
    }
    QVERIFY2(fields.size() == 3, qPrintable(QStringLiteral("cube fields: %1").arg(fields.size())));
    const double sizes[3] = {40.0, 30.0, 20.0};
    for (int i = 0; i < fields.size(); ++i) {
      // Real text entry: focus the field, select all, type the new size.
      const QPointF c = fields[i]->mapToScene(QPointF(fields[i]->width() * 0.5,
                                                      fields[i]->height() * 0.5));
      QTest::mouseDClick(win, Qt::LeftButton, Qt::NoModifier, c.toPoint());
      QCoreApplication::processEvents();
      QTest::keyClick(win, Qt::Key_A, Qt::ControlModifier);
      // QTest::keyClicks is gone in Qt 6.12: send the digit keys directly
      // (the sizes are plain integers).
      const QString digits = QString::number(sizes[i], 'f', 0);
      for (const QChar digit : digits) {
        const auto key = static_cast<Qt::Key>(Qt::Key_0 + (digit.toLatin1() - '0'));
        QTest::keyClick(win, key);
      }
      QCoreApplication::processEvents();
      QTest::qWait(30);
    }
    QQuickItem *saveDefault = findCheckBoxByText(QCoreApplication::translate("PrimitiveSizeDialog", "Save these settings as default"));
    QVERIFY2(saveDefault != nullptr, "the save-as-default checkbox must exist");
    QVERIFY2(clickCenter(saveDefault), "the save-as-default checkbox must be clickable");
  }
  QQuickItem *okButton = findButtonByText(QStringLiteral("确定"));
  QVERIFY2(clickCenter(okButton), "the OK button must be visible");
  QTRY_VERIFY_WITH_TIMEOUT(!dialog->property("visible").toBool(), 3000);
  QTRY_COMPARE_WITH_TIMEOUT(project.modelCount(), 1, 30000);
  // The measurements presented to the user must agree with the bed axes.
  editor.selectObject(0);
  QTRY_COMPARE(editor.modelSizeText(), QStringLiteral("40.0 x 30.0 x 20.0 mm"));
  // The created cube is exactly 40 x 30 x 20.
  {
    const Slic3r::ModelVolume *vol = project.rawModel()->objects[0]->volumes[0];
    Slic3r::TriangleMesh m(vol->mesh());
    Slic3r::BoundingBoxf3 bb;
    for (const Slic3r::Vec3f &v : m.its.vertices)
      bb.merge(v.cast<double>());
    QVERIFY2(std::abs(bb.size().x() - 40.0) < 1e-6 && std::abs(bb.size().y() - 30.0) < 1e-6
                 && std::abs(bb.size().z() - 20.0) < 1e-6,
             qPrintable(QStringLiteral("cube bbox %1 x %2 x %3")
                            .arg(bb.size().x()).arg(bb.size().y()).arg(bb.size().z())));
  }
  QVERIFY(undoManager.canUndo());
  undoManager.undo();
  QCoreApplication::processEvents();
  QCOMPARE(project.modelCount(), 0);
  undoManager.redo();
  QCoreApplication::processEvents();
  QCOMPARE(project.modelCount(), 1);

  // 3. Re-open: the fields are seeded with the saved 40/30/20.
  QVERIFY2(invokeAddFlow(0, -1), "the add-primitive flow must run again");
  QTRY_VERIFY_WITH_TIMEOUT(dialog->property("visible").toBool(), 3000);
  {
    const QVariantList rows = dialog->property("_rows").toList();
    QVERIFY2(rows.size() == 3, "the cube dialog must show three fields");
    QVERIFY2(rows.value(0).toString().startsWith(QStringLiteral("40"))
                 && rows.value(1).toString().startsWith(QStringLiteral("30"))
                 && rows.value(2).toString().startsWith(QStringLiteral("20")),
             qPrintable(QStringLiteral("seeded rows: %1|%2|%3")
                            .arg(rows.value(0).toString(), rows.value(1).toString(),
                                 rows.value(2).toString())));
  }
  // 3b. Coordinator-review fix leg: Uniform scale now uses the PREVIOUS
  //     last-valid values as the ratio baseline (0d16548f computed
  //     newValue/newValue = 1, a no-op). Check Uniform scale, double X via
  //     real typing, and the sibling Y/Z fields must show exactly 2x their
  //     seeded values immediately (direct sibling text writes); OK produces
  //     a uniformly scaled mesh.
  {
    // The dialog is open from leg 3 with 40/30/20 seeded.
    QList<QQuickItem *> dialogItems;
    QQuickItem *dialogItem = dialog->property("contentItem").value<QQuickItem *>();
    QVERIFY(dialogItem != nullptr);
    const std::function<void(QQuickItem *)> collect = [&](QQuickItem *item) {
      dialogItems.append(item);
      for (QQuickItem *child : item->childItems())
        collect(child);
    };
    collect(dialogItem);
    QQuickItem *uniformBox = nullptr;
    QList<QQuickItem *> fields;
    for (QQuickItem *item : dialogItems) {
      if (std::strstr(item->metaObject()->className(), "CheckBox") != nullptr
          && item->isVisible()
          && item->property("text").toString() == QCoreApplication::translate("PrimitiveSizeDialog", "Uniform scale"))
        uniformBox = item;
      if (std::strstr(item->metaObject()->className(), "TextField") != nullptr
          && item->isVisible())
        fields.append(item);
    }
    QVERIFY2(uniformBox != nullptr && fields.size() == 3, "the cube rows must be live");
    QVERIFY2(clickCenter(uniformBox), "the Uniform scale checkbox must be clickable");

    // Double X: 40 -> 80 via real typing on the X field. The fields are
    // located by their seeded text (the childItems walk order is not
    // guaranteed to match the row order), and the click-focus is verified
    // with a retry (the popup's enter animation can swallow the first hit).
    QQuickItem *xField = nullptr;
    QList<QQuickItem *> seedFields;
    for (QQuickItem *field : fields) {
      const QString text = field->property("text").toString();
      if (text.startsWith(QStringLiteral("40")))
        xField = field;
      else
        seedFields.append(field);
    }
    QVERIFY2(xField != nullptr && seedFields.size() == 2,
             qPrintable(QStringLiteral("seed texts: %1|%2|%3")
                            .arg(fields[0]->property("text").toString(),
                                 fields[1]->property("text").toString(),
                                 fields[2]->property("text").toString())));
    {
      const auto focusAndType = [win, xField](const QString &digits) {
        const QPointF c = xField->mapToScene(QPointF(xField->width() * 0.5,
                                                     xField->height() * 0.5));
        QTest::mouseDClick(win, Qt::LeftButton, Qt::NoModifier, c.toPoint());
        QCoreApplication::processEvents();
        if (!xField->hasActiveFocus()) {
          QTest::qWait(120);
          QTest::mouseDClick(win, Qt::LeftButton, Qt::NoModifier, c.toPoint());
          QCoreApplication::processEvents();
        }
        QTest::keyClick(win, Qt::Key_A, Qt::ControlModifier);
        for (const QChar digit : digits) {
          const auto key = static_cast<Qt::Key>(Qt::Key_0 + (digit.toLatin1() - '0'));
          QTest::keyClick(win, key);
        }
        QCoreApplication::processEvents();
        QTest::qWait(30);
      };
      focusAndType(QStringLiteral("80"));
      if (!xField->property("text").toString().startsWith(QStringLiteral("80"))) {
        // The first hit landed elsewhere (popup transition): retry once.
        focusAndType(QStringLiteral("80"));
      }
    }
    QCoreApplication::processEvents();
    QTest::qWait(30);
    // The siblings updated in place through the direct text writes: each
    // seeded sibling (30/20) shows exactly 2x (the 80/40 ratio).
    QCOMPARE(seedFields[0]->property("text").toString(), QStringLiteral("60.00"));
    QCOMPARE(seedFields[1]->property("text").toString(), QStringLiteral("40.00"));

    QQuickItem *okUniform = findButtonByText(QStringLiteral("确定"));
    QVERIFY2(clickCenter(okUniform), "the OK button must be visible");
    QTRY_VERIFY_WITH_TIMEOUT(!dialog->property("visible").toBool(), 3000);
    QTRY_COMPARE_WITH_TIMEOUT(project.modelCount(), 2, 30000);
    {
      // The uniform cube is exactly 80 x 60 x 40 (the 40/30/20 seeds scaled
      // by the edited/lastValid ratio 80/40 = 2).
      const Slic3r::ModelVolume *vol = project.rawModel()->objects[1]->volumes[0];
      Slic3r::TriangleMesh m(vol->mesh());
      Slic3r::BoundingBoxf3 bb;
      for (const Slic3r::Vec3f &v : m.its.vertices)
        bb.merge(v.cast<double>());
      QVERIFY2(std::abs(bb.size().x() - 80.0) < 1e-6 && std::abs(bb.size().y() - 60.0) < 1e-6
                   && std::abs(bb.size().z() - 40.0) < 1e-6,
               qPrintable(QStringLiteral("uniform cube bbox %1 x %2 x %3")
                              .arg(bb.size().x()).arg(bb.size().y()).arg(bb.size().z())));
    }
  }

  // 3c. Reopen: the checkboxes reset to unchecked (the 0d16548f review fix
  //     -- no stale carry-over from the prior confirmation) and the fields
  //     seed from the saved 40/30/20 (the uniform run did not save).
  QVERIFY2(invokeAddFlow(0, -1), "the re-open flow must run");
  QTRY_VERIFY_WITH_TIMEOUT(dialog->property("visible").toBool(), 3000);
  {
    QQuickItem *uniformBox = findCheckBoxByText(QCoreApplication::translate("PrimitiveSizeDialog", "Uniform scale"));
    QVERIFY2(uniformBox != nullptr, "the uniform checkbox must exist");
    QCOMPARE(uniformBox->property("checked").toBool(), false);
    QQuickItem *saveBox = findCheckBoxByText(QCoreApplication::translate("PrimitiveSizeDialog", "Save these settings as default"));
    QVERIFY2(saveBox != nullptr && !saveBox->property("checked").toBool(),
             "the save-as-default checkbox must reset");
    QQuickItem *dontBox = findCheckBoxByText(QCoreApplication::translate("PrimitiveSizeDialog", "Don't show again"));
    QVERIFY2(dontBox != nullptr && !dontBox->property("checked").toBool(),
             "the don't-show-again checkbox must reset");
    const QVariantList rows = dialog->property("_rows").toList();
    QVERIFY2(rows.value(0).toString().startsWith(QStringLiteral("40"))
                 && rows.value(1).toString().startsWith(QStringLiteral("30"))
                 && rows.value(2).toString().startsWith(QStringLiteral("20")),
             qPrintable(QStringLiteral("re-seeded rows: %1|%2|%3")
                            .arg(rows.value(0).toString(), rows.value(1).toString(),
                                 rows.value(2).toString())));
  }
  QQuickItem *cancel2 = findButtonByText(QStringLiteral("取消"));
  QVERIFY2(clickCenter(cancel2), "the cancel button must be visible");
  QTRY_VERIFY_WITH_TIMEOUT(!dialog->property("visible").toBool(), 3000);

  // 4. In-object Add Part with Don't show again: this creation runs, and
  //    the NEXT add is immediate (no dialog). Add the in-object host first.
  QVERIFY(editor.addPrimitiveToPlate(0));
  editor.rebuildAndNotify();
  editor.selectObject(0);
  QCoreApplication::processEvents();
  QVERIFY2(invokeAddFlow(int(OWzx::Primitives::Type::Torus), 0), "the add-part flow must run");
  QTRY_VERIFY_WITH_TIMEOUT(dialog->property("visible").toBool(), 3000);
  QQuickItem *dontShow = findCheckBoxByText(QCoreApplication::translate("PrimitiveSizeDialog", "Don't show again"));
  QVERIFY2(dontShow != nullptr, "the don't-show-again checkbox must exist");
  QVERIFY2(clickCenter(dontShow), "the don't-show-again checkbox must be clickable");
  QQuickItem *ok2 = findButtonByText(QStringLiteral("确定"));
  QVERIFY2(clickCenter(ok2), "the OK button must be visible");
  QTRY_VERIFY_WITH_TIMEOUT(!dialog->property("visible").toBool(), 3000);
  QTRY_COMPARE_WITH_TIMEOUT(project.objectVolumeCount(0), 2, 30000);
  QCOMPARE(QString::fromStdString(project.rawModel()->objects[0]->volumes[1]->name),
           QStringLiteral("Generic-Torus"));
  {
    const int volumesBefore = project.objectVolumeCount(0);
    // The next add is immediate: the dialog never opens.
    QVERIFY2(invokeAddFlow(int(OWzx::Primitives::Type::Torus), 0), "the immediate add must run");
    QCoreApplication::processEvents();
    QTest::qWait(60);
    QVERIFY2(!dialog->property("visible").toBool(),
             "the size dialog must stay closed when disabled");
    QTRY_COMPARE_WITH_TIMEOUT(project.objectVolumeCount(0), volumesBefore + 1, 30000);
    QCOMPARE(QString::fromStdString(project.rawModel()->objects[0]->volumes[2]->name),
             QStringLiteral("Generic-Torus"));
    QCOMPARE(editor.primitiveSizeDialogEnabled(), false);
  }

  // 5. Re-enable through the VM (the exact handler the Preferences switch
  //    invokes): the dialog opens again.
  editor.setPrimitiveSizeDialogEnabled(true);
  QVERIFY2(invokeAddFlow(0, -1), "the re-enabled flow must run");
  QTRY_VERIFY_WITH_TIMEOUT(dialog->property("visible").toBool(), 3000);
  QQuickItem *cancel3 = findButtonByText(QStringLiteral("取消"));
  QVERIFY2(clickCenter(cancel3), "the cancel button must be visible");
  QTRY_VERIFY_WITH_TIMEOUT(!dialog->property("visible").toBool(), 3000);

  QVERIFY2(scriptErrors.messages().isEmpty(),
           qPrintable(QStringLiteral("QML script errors: %1")
                          .arg(scriptErrors.messages().join(QStringLiteral("; ")))));
  win->hide();
  win->deleteLater();
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  QCoreApplication::processEvents();
}

// ── 5.2 batch 3: real-window assemble context menus + pure-render hide/show ─

void QmlInteractiveUiTests::assembleContextMenusAndPureRenderHideShow()
{
  // The assemble canvas gains its three right-click menus (Hide/Show +
  // Delete + Change Filament, upstream GUI_Factories.cpp:2283-2374). Hide is
  // pure render state (D2): the hidden keys move, printable/model/undo stay
  // untouched, and the Prepare canvas is unaffected. Zero QML script errors.
  QmlScriptErrorCapture scriptErrors;
  QQuickWindow *window = loadMainWindow();
  QVERIFY(window != nullptr);
  auto *editor = qobject_cast<EditorViewModel *>(
      backend_->property("editorViewModel").value<QObject *>());
  QVERIFY(editor != nullptr);
  backend_->setDirtyProjectChoice(2);
  backend_->topbarNewProject();
  QCoreApplication::processEvents();
  QVERIFY(editor->addPrimitiveToPlate(0));
  QCoreApplication::processEvents();
  QCOMPARE(editor->property("modelCount").toInt(), 1);
  QVERIFY(QMetaObject::invokeMethod(editor, "selectObject", Q_ARG(int, 0)));
  QCoreApplication::processEvents();

  // Switch to the assemble view through the same handler the topbar view
  // menu item triggers (BBLTopbar.qml:1436).
  const int assembleMode = backend_->property("vmAssembleView").toInt();
  QVERIFY(QMetaObject::invokeMethod(backend_, "requestChangeViewMode",
                                    Q_ARG(int, assembleMode)));
  QTRY_COMPARE_WITH_TIMEOUT(backend_->property("currentViewMode").toInt(), assembleMode, 5000);
  // The shell editor now routes on the assemble canvas.
  QCOMPARE(editor->activeCanvasType(), 2);

  QQuickItem *assemblePageItem = nullptr;
  const std::function<void(QQuickItem *)> findPage = [&](QQuickItem *item) {
    if (item->metaObject()->className() && std::strstr(item->metaObject()->className(),
                                                       "AssemblePage") != nullptr)
      assemblePageItem = item;
    for (QQuickItem *child : item->childItems())
      findPage(child);
  };
  findPage(window->contentItem());
  QVERIFY2(assemblePageItem != nullptr, "the shell must build the assemble page");
  QObject *assembleMenus = nullptr;
  {
    const QList<QObject *> children = assemblePageItem->findChildren<QObject *>();
    for (QObject *child : children) {
      if (child->metaObject()->className()
          && std::strstr(child->metaObject()->className(), "PrepareContextMenus") != nullptr) {
        assembleMenus = child;
        break;
      }
    }
  }
  QVERIFY2(assembleMenus != nullptr, "the assemble page must host the context menus");

  const auto clickCenter = [window](QQuickItem *item) -> bool {
    if (!item || !item->isVisible())
      return false;
    const QPointF c = item->mapToScene(QPointF(item->width() * 0.5, item->height() * 0.5));
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, c.toPoint());
    QCoreApplication::processEvents();
    QTest::qWait(40);
    return true;
  };
  const auto popupItems = [](QObject *menu) {
    QList<QQuickItem *> items;
    const int count = menu->property("count").toInt();
    for (int i = 0; i < count; ++i) {
      QQuickItem *item = nullptr;
      if (QMetaObject::invokeMethod(menu, "itemAt", Q_RETURN_ARG(QQuickItem *, item), Q_ARG(int, i)))
        items.append(item);
    }
    return items;
  };
  const auto itemText = [](QQuickItem *item) {
    return item ? item->property("text").toString().section(QLatin1Char('\t'), 0, 0).trimmed()
                : QString();
  };
  const auto findMenuItem = [popupItems, itemText](QObject *menu, const QString &text) -> QQuickItem * {
    for (QQuickItem *item : popupItems(menu)) {
      if (item && item->isVisible() && itemText(item) == text)
        return item;
    }
    return nullptr;
  };
  const auto closeMenu = [](QObject *menu) { QMetaObject::invokeMethod(menu, "close"); };
  // Resolve the family the way onContextMenuRequested does, open through
  // openResolved, then return the VISIBLE menu instance.
  // No QVERIFY inside the lambda (QTest macros expand to `return;`, which
  // is illegal in a non-void block); the family QCOMPAREs below carry the
  // failure reporting.
  const auto resolveFamily = [editor](int target, int sourceObject, int volume) -> int {
    int family = -1;
    QMetaObject::invokeMethod(editor, "synchronizeViewportContext",
                              Q_RETURN_ARG(int, family),
                              Q_ARG(int, target), Q_ARG(int, sourceObject),
                              Q_ARG(int, volume), Q_ARG(int, 0), Q_ARG(int, 0));
    return family;
  };
  QObject *visibleMenu = nullptr;
  const auto openAssembleFamily = [assembleMenus, &visibleMenu](int family) -> bool {
    if (!QMetaObject::invokeMethod(assembleMenus, "openResolved",
                                   Q_ARG(QVariant, QVariant(family)),
                                   Q_ARG(QVariant, QVariant(220.0)),
                                   Q_ARG(QVariant, QVariant(220.0))))
      return false;
    QCoreApplication::processEvents();
    QTest::qWait(60);
    visibleMenu = nullptr;
    const QList<QObject *> children = assembleMenus->findChildren<QObject *>();
    for (QObject *child : children) {
      // QML-declared CxMenu instances carry the QML type name
      // (CxMenu_QMLTYPE_...), not the C++ QQuickMenu class name.
      if (child->metaObject()->className()
          && std::strstr(child->metaObject()->className(), "Menu") != nullptr
          && child->property("count").isValid()
          && child->property("visible").toBool()) {
        visibleMenu = child;
        break;
      }
    }
    return visibleMenu != nullptr;
  };

  // Single plain object hit: the assemble OBJECT family (7).
  QCOMPARE(resolveFamily(1, 0, 0), 7);
  QVERIFY2(openAssembleFamily(7), "the assemble object menu must open");

  // The menu carries the upstream trio: 隐藏 + 删除 + Change Filament.
  QQuickItem *hideItem = findMenuItem(visibleMenu, QStringLiteral("隐藏"));
  QVERIFY2(hideItem != nullptr, "the Hide item must be present and visible");
  QVERIFY2(findMenuItem(visibleMenu, QStringLiteral("删除")) != nullptr,
           "the Delete item must be present");
  const auto changeFilament = QCoreApplication::translate("PrepareContextMenus", "Change Filament");
  bool hasFilament = false;
  for (QQuickItem *item : popupItems(visibleMenu)) {
    QObject *sub = item ? item->property("subMenu").value<QObject *>() : nullptr;
    if (sub && itemText(item) == changeFilament)
      hasFilament = true;
  }
  QVERIFY2(hasFilament, "the Change Filament submenu must be present");

  // Hide via the real menu click: the hidden keys move; printable/model/undo
  // are untouched (D2).
  const bool printable0 = editor->objectPrintable(0);
  const bool canUndoBefore = editor->undoRedoManager()->canUndo();
  QVERIFY2(clickCenter(hideItem), "the Hide item must be clickable");
  closeMenu(visibleMenu);
  QTRY_VERIFY_WITH_TIMEOUT(!visibleMenu->property("visible").toBool(), 3000);
  QCOMPARE(editor->assembleHiddenVolumeKeys().size(), 1);
  QCOMPARE(editor->assembleSelectionHasHidden(), true);
  QCOMPARE(editor->objectPrintable(0), printable0);
  QCOMPARE(editor->undoRedoManager()->canUndo(), canUndoBefore);

  // Reopen through the family chain: the label flipped to 显示 (upstream
  // has_one_shown refresh), and the click restores the shown state.
  QCOMPARE(resolveFamily(1, 0, 0), 7);
  QVERIFY2(openAssembleFamily(7), "the reopened assemble menu must open");
  QQuickItem *showItem = findMenuItem(visibleMenu, QStringLiteral("显示"));
  QVERIFY2(showItem != nullptr, "the label must flip to Show while hidden");
  QVERIFY2(clickCenter(showItem), "the Show item must be clickable");
  closeMenu(visibleMenu);
  QTRY_VERIFY_WITH_TIMEOUT(!visibleMenu->property("visible").toBool(), 3000);
  QCOMPARE(editor->assembleHiddenVolumeKeys().size(), 0);

  // Delete leg: the menu's 删除 opens the page confirm; accepting deletes
  // the selection through the same chain as every other delete entry.
  QCOMPARE(resolveFamily(1, 0, 0), 7);
  QVERIFY2(openAssembleFamily(7), "the delete-leg menu must open");
  QQuickItem *deleteItem = findMenuItem(visibleMenu, QStringLiteral("删除"));
  QVERIFY2(deleteItem != nullptr, "the Delete item must be present");
  QVERIFY2(clickCenter(deleteItem), "the Delete item must be clickable");
  closeMenu(visibleMenu);
  QObject *confirm = nullptr;
  QTRY_VERIFY_WITH_TIMEOUT((confirm = window->findChild<QObject *>(
                                QStringLiteral("assembleDeleteConfirm"))) != nullptr, 3000);
  QTRY_VERIFY_WITH_TIMEOUT(confirm->property("visible").toBool(), 3000);
  // The action runs on the confirm BUTTON click (ConfirmDialog keeps the
  // stored action for the button; a bare accept() only closes).
  {
    const QList<QObject *> children = confirm->findChildren<QObject *>();
    QQuickItem *confirmButton = nullptr;
    for (QObject *child : children) {
      if (child->isQuickItemType() // QQuickItem
          && child->metaObject()->className()
          && std::strstr(child->metaObject()->className(), "Button") != nullptr
          && child->property("text").toString() == QStringLiteral("删除")) {
        confirmButton = qobject_cast<QQuickItem *>(child);
        break;
      }
    }
    QVERIFY2(confirmButton != nullptr, "the confirm button must exist");
    QVERIFY2(clickCenter(confirmButton), "the confirm button must be clickable");
  }
  QTRY_VERIFY_WITH_TIMEOUT(!confirm->property("visible").toBool(), 3000);
  QTRY_COMPARE_WITH_TIMEOUT(editor->property("modelCount").toInt(), 0, 30000);

  // Change Filament leg on a fresh object: the submenu opens and a filament
  // row routes setExtruderForSelectedItems without errors. The upstream gate
  // (can_change_extruder analog) requires more than one filament slot, so
  // widen the preset to three extruders first.
  QVERIFY(editor->addPrimitiveToPlate(0));
  QCoreApplication::processEvents();
  {
    // The upstream gate (can_change_extruder analog) requires more than one
    // filament slot: widen the preset to three extruders and re-sync the
    // service colours (the same push the preset pipeline triggers).
    QObject *cfgVm = backend_->property("configViewModel").value<QObject *>();
    QVERIFY(cfgVm != nullptr);
    QVERIFY(QMetaObject::invokeMethod(cfgVm, "setExtruderCount", Q_ARG(int, 3)));
    QCoreApplication::processEvents();
    editor->syncFilamentColours();
  }
  QVERIFY(QMetaObject::invokeMethod(editor, "selectObject", Q_ARG(int, 0)));
  QCOMPARE(resolveFamily(1, 0, 0), 7);
  QVERIFY2(editor->contextActionAvailable(QStringLiteral("changeFilament")),
           "the change-filament gate must open for a multi-slot preset with "
           "the context probes set");
  QVERIFY2(openAssembleFamily(7), "the filament-leg menu must open");
  QQuickItem *filamentTitle = nullptr;
  for (QQuickItem *item : popupItems(visibleMenu)) {
    if (item && itemText(item) == changeFilament)
      filamentTitle = item;
  }
  QVERIFY2(filamentTitle != nullptr, "the Change Filament submenu must exist");
  QObject *filamentMenu = filamentTitle->property("subMenu").value<QObject *>();
  QVERIFY2(filamentMenu != nullptr, "the filament submenu must attach");
  // Submenu popups open on hover/click with transition races: click, wait,
  // and retry once (the same pattern the AD-1 add-part walk uses).
  if (!clickCenter(filamentTitle)
      || !waitUntil([&]() { return filamentMenu->property("visible").toBool(); }, 300)) {
    QTest::qWait(120);
    QVERIFY2(clickCenter(filamentTitle), "the filament submenu title must be clickable again");
  }
  QTRY_VERIFY_WITH_TIMEOUT(filamentMenu->property("visible").toBool(), 3000);
  // The first visible row is the first filament slot (the Default row hides
  // without a modifier volume in the selection).
  QQuickItem *filamentRow = nullptr;
  for (QQuickItem *item : popupItems(filamentMenu)) {
    if (item && item->isVisible() && !item->property("subMenu").value<QObject *>()
        && itemText(item).length() > 0) {
      filamentRow = item;
      break;
    }
  }
  QVERIFY2(filamentRow != nullptr, "a filament row must be visible");
  QVERIFY2(clickCenter(filamentRow), "the filament row must be clickable");
  closeMenu(visibleMenu);
  QCoreApplication::processEvents();

  // Back to the Prepare canvas: the page still builds and the object list is
  // intact (render-only proof: nothing about the model moved).
  const int prepareMode = backend_->property("vmView3D").toInt();
  QVERIFY(QMetaObject::invokeMethod(backend_, "requestChangeViewMode",
                                    Q_ARG(int, prepareMode)));
  QTRY_COMPARE_WITH_TIMEOUT(backend_->property("currentViewMode").toInt(), prepareMode, 5000);
  QCOMPARE(editor->property("modelCount").toInt(), 1);
  QCOMPARE(editor->assembleHiddenVolumeKeys().size(), 0);

  QVERIFY2(scriptErrors.messages().isEmpty(),
           qPrintable(QStringLiteral("QML script errors: %1")
                          .arg(scriptErrors.messages().join(QStringLiteral("; ")))));
  releaseMainWindow(window);
}

// 5.2 batch A1 (upstream GLCanvas3D.cpp:12314-12390 conflict warning +
// NotificationManager.cpp:2717-2762 Jump-to): a REAL slice of two overlapping
// objects drives the inline banner in the live window; 定位冲突层 jumps the
// layer rail to the conflict layer, and 定位对象 selects both conflicted
// objects and switches the shell to the Prepare tab. Zero QML script errors.
void QmlInteractiveUiTests::previewConflictBannerLocatesLayerAndObjects()
{
  QmlScriptErrorCapture scriptErrors;
  QQuickWindow *window = loadMainWindow();
  QVERIFY(window != nullptr);
  auto *preview = qobject_cast<PreviewViewModel *>(backend_->property("previewViewModel").value<QObject *>());
  QVERIFY(preview != nullptr);
  auto *editor = qobject_cast<EditorViewModel *>(backend_->property("editorViewModel").value<QObject *>());
  QVERIFY(editor != nullptr);

  // Clean project, then a genuinely overlapping pair with distinct names:
  // import one model, duplicate it in place (same instance offset -> the
  // slicer must report the path collision), rename both.
  backend_->setDirtyProjectChoice(2);
  backend_->topbarNewProject();
  QCoreApplication::processEvents();
  const QString modelPath = QDir(tempDir_->path()).filePath(QStringLiteral("冲突 模型.stl"));
  QVERIFY(QFile::copy(fixturePath(QStringLiteral("third_party/OrcaSlicer/tests/data/test_3mf/Prusa.stl")),
                      modelPath));
  QVERIFY(editor->loadFile(modelPath));
  QTRY_COMPARE_WITH_TIMEOUT(editor->property("modelCount").toInt(), 1, 30000);
  editor->selectObject(0);
  editor->duplicateSelectedObjects();
  QTRY_COMPARE_WITH_TIMEOUT(editor->property("modelCount").toInt(), 2, 30000);
  QVERIFY(editor->renameObject(0, QStringLiteral("PartA")));
  QVERIFY(editor->renameObject(1, QStringLiteral("PartB")));
  editor->rebuildAndNotify();
  QCOMPARE(editor->sourceIndexForObjectName(QStringLiteral("PartA")), 0);
  QCOMPARE(editor->sourceIndexForObjectName(QStringLiteral("PartB")), 1);

  // Real slice through the backend's SliceService with the minimal printer
  // config (the same recipe the C++ real-slice suites use -- the shell's
  // preset store is not seeded in the harness, so requestSlice's
  // pushSliceConfigToService would fail validation). The worker -> package
  // -> VM -> shell routing stays fully real.
  auto *sliceService = qobject_cast<SliceService *>(
      backend_->property("sliceService").value<QObject *>());
  QVERIFY(sliceService != nullptr);
  QHash<QString, QVariant> sliceCfg;
  sliceCfg.insert(QStringLiteral("printable_height"), 250.0);
  sliceCfg.insert(QStringLiteral("nozzle_diameter"), QVariantList{0.4});
  sliceService->setMergedPresetConfig(sliceCfg);
  sliceService->setBedShape({QPointF(0, 0), QPointF(220, 0), QPointF(220, 220), QPointF(0, 220)});
  sliceService->startSlice(QStringLiteral("conflict window"));
  QTRY_VERIFY_WITH_TIMEOUT(preview->property("previewReady").toBool(), 180000);
  QTRY_VERIFY_WITH_TIMEOUT(preview->property("hasConflict").toBool(), 30000);
  QVERIFY2(preview->property("toolpathsContainedInBed").toBool(),
           "on-bed toolpaths must keep the banner gate open");
  QVERIFY(!preview->conflictObjectName1().isEmpty());
  QVERIFY(!preview->conflictObjectName2().isEmpty());

  // The shell lands on the preview after a slice; the inline banner with the
  // three entries is visible there.
  const int tpPreview = backend_->property("tpPreview").toInt();
  QTRY_COMPARE_WITH_TIMEOUT(backend_->property("currentPage").toInt(), tpPreview, 8000);
  auto *banner = qobject_cast<QQuickItem *>(window->findChild<QObject *>(QStringLiteral("conflictBanner")));
  QVERIFY2(banner != nullptr, "the preview page must expose the conflict banner");
  QTRY_VERIFY_WITH_TIMEOUT(banner->isVisible(), 8000);

  // 定位冲突层: the layer rail jumps to the conflict layer.
  const int conflictLayer = preview->property("conflictLayer").toInt();
  QVERIFY(conflictLayer >= 0);
  auto *layerButton = qobject_cast<QQuickItem *>(
      window->findChild<QObject *>(QStringLiteral("locateConflictLayerButton")));
  QVERIFY2(layerButton != nullptr && layerButton->isVisible(),
           "the conflict banner must carry the layer-locate entry");
  QVERIFY(clickItemCenter(window, layerButton));
  QCOMPARE(preview->property("currentLayerMax").toInt(), conflictLayer);

  // 定位对象: both conflicted objects selected in the shared editor VM and
  // the shell switches to the Prepare tab (upstream TAB_ID_PREPARE jump).
  auto *locateButton = qobject_cast<QQuickItem *>(
      window->findChild<QObject *>(QStringLiteral("locateConflictObjectButton")));
  QVERIFY2(locateButton != nullptr && locateButton->isVisible() && locateButton->isEnabled(),
           "the conflict banner must carry the enabled object-locate entry");
  QVERIFY(clickItemCenter(window, locateButton));
  QTRY_COMPARE_WITH_TIMEOUT(backend_->property("currentPage").toInt(),
                            backend_->property("tp3DEditor").toInt(), 8000);
  QCOMPARE(editor->property("selectedObjectCount").toInt(), 2);
  // Primary = the first name the engine reported (order is engine-owned);
  // both conflicted objects must be in the selection set.
  const int primarySelected = editor->property("selectedSourceObjectIndex").toInt();
  QVERIFY(primarySelected == 0 || primarySelected == 1);

  QVERIFY2(scriptErrors.messages().isEmpty(),
           qPrintable(QStringLiteral("QML script errors: %1")
                          .arg(scriptErrors.messages().join(QStringLiteral("; ")))));
  releaseMainWindow(window);
}

// 5.2 batches B2/B3: the unified cut panel carries the upstream After-cut
// two-row group (render_part_action_line, GLGizmoCut.cpp:3000-3013) and the
// multi-slot groove rows (:2946-2984). Real clicks drive the Place/Flip
// exclusivity, the keep-mode and parts gates, and the live spacing readout;
// the VM owns every bit of logic.
void QmlInteractiveUiTests::cutPanelAfterCutAndGrooveControls()
{
  const char *harness = R"QML(
    import QtQuick
    import OWzx
    Item {
        id: root
        required property QtObject editorVm
        property QtObject viewportMock: QtObject { property int gizmoMode: 5 }
        width: 900; height: 640
        PrepareCutPanels {
            anchors.fill: parent
            editorVm: root.editorVm
            viewport3d: root.viewportMock
            gizmoPanelTopOffset: 0
        }
    }
  )QML";

  ProjectService project;
  SliceService slice(&project);
  EditorViewModel editor(&project, &slice);
  UndoRedoManager undo;
  editor.setUndoRedoManager(&undo);
  QVERIFY(editor.addPrimitiveToPlate(0));
  editor.rebuildAndNotify();
  editor.selectObject(0);

  QQmlComponent comp(engine_);
  comp.setData(QByteArray(harness), QUrl(QStringLiteral("qrc:/qml/OWzx/panels/prepare/CutPanelHarness.qml")));
  QVERIFY2(!comp.isError(), qPrintable(comp.errorString()));
  QQuickWindow win;
  win.resize(900, 640);
  std::unique_ptr<QObject> obj(comp.createWithInitialProperties(
      QVariantMap{{"editorVm", QVariant::fromValue<QObject *>(&editor)}}));
  QVERIFY2(obj, qPrintable(comp.errorString()));
  auto *page = qobject_cast<QQuickItem *>(obj.get());
  QVERIFY(page != nullptr);
  page->setParentItem(win.contentItem());
  obj->setParent(&win);
  obj.release();
  win.show();
  QTest::qWaitForWindowExposed(&win);
  QCoreApplication::processEvents();
  for (int pump = 0; pump < 8; ++pump) {
    (void)win.grabWindow();
    QCoreApplication::processEvents();
    QTest::qWait(50);
  }

  QmlScriptErrorCapture scriptErrors;
  const auto allItems = [&]() {
    QList<QQuickItem *> out;
    const std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
      out.append(item);
      for (QQuickItem *child : item->childItems())
        walk(child);
    };
    walk(page);
    return out;
  };
  const auto findButton = [&](const QString &text) -> QQuickItem * {
    for (QQuickItem *it : allItems())
      if (it->isVisible() && it->property("text").toString() == text
          && std::strstr(it->metaObject()->className(), "Button") != nullptr)
        return it;
    return nullptr;
  };
  const auto findCheckBoxes = [&](const QString &text) {
    QList<QQuickItem *> out;
    for (QQuickItem *it : allItems())
      if (it->isVisible() && it->property("text").toString() == text
          && std::strstr(it->metaObject()->className(), "heckBox") != nullptr)
        out.append(it);
    return out;
  };
  const auto clickCenter = [&](QQuickItem *item) {
    const QPointF c = item->mapToScene(QPointF(item->width() * 0.5, item->height() * 0.5));
    QTest::mouseClick(&win, Qt::LeftButton, Qt::NoModifier, c.toPoint());
    QCoreApplication::processEvents();
    QTest::qWait(60);
  };

  // ── After-cut group defaults (D2, GLGizmoCut.hpp:128-131): upper Place on
  // cut checked, everything else unchecked. Declaration order puts the upper
  // row first.
  const QList<QQuickItem *> placeBoxes = findCheckBoxes(QStringLiteral("切割面放置"));
  const QList<QQuickItem *> flipBoxes = findCheckBoxes(QStringLiteral("翻转"));
  QCOMPARE(placeBoxes.size(), 2);
  QCOMPARE(flipBoxes.size(), 2);
  QVERIFY(placeBoxes.at(0)->property("checked").toBool());
  QVERIFY(!placeBoxes.at(1)->property("checked").toBool());
  QVERIFY(!flipBoxes.at(0)->property("checked").toBool());
  QVERIFY(!flipBoxes.at(1)->property("checked").toBool());

  // Real click on Flip Upper: the same-half Place on cut unchecks
  // (upstream render_part_action_line exclusivity, GLGizmoCut.cpp:3011-3013).
  clickCenter(flipBoxes.at(0));
  QVERIFY(editor.cutFlipUpper());
  QVERIFY(!editor.cutPlaceOnCutUpper());
  QVERIFY(!flipBoxes.at(0)->property("checked").toBool() == false);
  QVERIFY(flipBoxes.at(0)->property("checked").toBool());
  QVERIFY(!placeBoxes.at(0)->property("checked").toBool());
  QVERIFY(!editor.cutFlipLower() && !editor.cutPlaceOnCutLower());

  // Keep-mode gate: keeping only the lower half disables the upper row
  // (disabled_begin(!keep_part ...)) while the lower row stays live.
  QQuickItem *keepLower = findButton(QStringLiteral("保留下半"));
  QVERIFY2(keepLower != nullptr, "keep chips must be visible");
  clickCenter(keepLower);
  QCOMPARE(editor.cutKeepMode(), 2);
  QVERIFY(!editor.cutUpperActionEnabled());
  QVERIFY(editor.cutLowerActionEnabled());
  QVERIFY(!flipBoxes.at(0)->isEnabled());
  QVERIFY(flipBoxes.at(1)->isEnabled());
  QQuickItem *keepAll = findButton(QStringLiteral("全部保留"));
  clickCenter(keepAll);
  QCOMPARE(editor.cutKeepMode(), 0);
  QVERIFY(editor.cutUpperActionEnabled() && editor.cutLowerActionEnabled());

  // Parts mode disables both rows (GLGizmoCut.cpp:2961-2965 drops the flags).
  const QList<QQuickItem *> partsBoxes = findCheckBoxes(QStringLiteral("切割为零件"));
  QVERIFY2(partsBoxes.size() == 1, "cut-to-parts checkbox must be visible");
  QQuickItem *toParts = partsBoxes.front();
  clickCenter(toParts);
  QVERIFY(editor.cutToParts());
  QVERIFY(!editor.cutUpperActionEnabled() && !editor.cutLowerActionEnabled());
  QVERIFY(!editor.cutFlipUpper());
  clickCenter(toParts); // off again: rows re-enable, flags stay cleared
  QVERIFY(!editor.cutToParts());
  QVERIFY(editor.cutUpperActionEnabled() && editor.cutLowerActionEnabled());

  // ── Groove mode rows (GLGizmoCut.cpp:2946-2984). Flap angle 30..120,
  // groove angle 0..15, count 1..100, gap gated at count == 1.
  QQuickItem *grooveChip = findButton(QStringLiteral("舌槽模式"));
  QVERIFY2(grooveChip != nullptr, "groove mode chip must be visible");
  clickCenter(grooveChip);
  QCOMPARE(editor.cutMode(), 1);
  const auto visibleTexts = [&]() {
    QStringList texts;
    for (QQuickItem *it : allItems())
      if (it->isVisible() && std::strstr(it->metaObject()->className(), "Text") != nullptr)
        texts << it->property("text").toString();
    return texts;
  };
  const QString grooveTexts = visibleTexts().join(QLatin1Char(' '));
  QVERIFY2(grooveTexts.contains(QStringLiteral("翼角")), "flap angle row must show");
  QVERIFY2(grooveTexts.contains(QStringLiteral("槽角")), "groove angle row must show");
  QVERIFY2(grooveTexts.contains(QStringLiteral("槽数")), "count row must show");
  QVERIFY2(grooveTexts.contains(QStringLiteral("间距")), "gap row must show");
  QVERIFY2(grooveTexts.contains(QStringLiteral("中心距")), "spacing readout must show");

  // The flap spinbox clamps to the upstream 30..120 window, the groove-angle
  // spinbox to 0..15, and the count spinbox to 1..100.
  int flapFrom = -1, flapTo = -1, angleFrom = -1, angleTo = -1, countFrom = -1, countTo = -1;
  for (QQuickItem *it : allItems())
  {
    if (!it->isVisible() || std::strstr(it->metaObject()->className(), "SpinBox") == nullptr)
      continue;
    const int from = it->property("from").toInt();
    const int to = it->property("to").toInt();
    if (from == 30 && to == 120) { flapFrom = from; flapTo = to; }
    else if (from == 0 && to == 15) { angleFrom = from; angleTo = to; }
    else if (from == 1 && to == 100) { countFrom = from; countTo = to; }
  }
  QCOMPARE(flapFrom, 30);
  QCOMPARE(flapTo, 120);
  QCOMPARE(angleFrom, 0);
  QCOMPARE(angleTo, 15);
  QCOMPARE(countFrom, 1);
  QCOMPARE(countTo, 100);

  // Gap spinbox: disabled at count == 1, enabled at count == 3; the spacing
  // readout tracks the C++ value live.
  auto *gapSpin = qobject_cast<QQuickItem *>(
      win.findChild<QObject *>(QStringLiteral("cutGrooveGapSpin")));
  auto *spacingText = qobject_cast<QQuickItem *>(
      win.findChild<QObject *>(QStringLiteral("cutGrooveSpacingText")));
  QVERIFY2(gapSpin != nullptr && spacingText != nullptr,
           "the gap spinbox and spacing readout must carry objectNames");
  editor.setGrooveDepth(2.0f);
  editor.setGrooveWidth(2.0f);
  QVERIFY(!gapSpin->isEnabled());
  editor.setCutGrooveCount(3);
  QVERIFY(gapSpin->isEnabled());
  editor.setCutGrooveGap(5.0);
  const QString expectedSpacing =
      QStringLiteral("%1 mm").arg(editor.cutGrooveSpacing(), 0, 'f', 2);
  QCOMPARE(spacingText->property("text").toString(), expectedSpacing);

  QVERIFY2(scriptErrors.messages().isEmpty(),
           qPrintable(QStringLiteral("QML script errors: %1")
                          .arg(scriptErrors.messages().join(QStringLiteral("; ")))));
}

// 5.2 batch B4: the real cut panel carries the per-pin selection readout and
// the 删除选中 entry (upstream delete_selected_connectors via the unified
// entry); a real click on it deletes only the selected pin, undo restores,
// and 切割为零件 disables the connector toggle (GLGizmoCut.cpp:2941 gate).
void QmlInteractiveUiTests::cutConnectorPerPinPanelAndDeleteFlow()
{
  const char *harness = R"QML(
    import QtQuick
    import OWzx
    Item {
        id: root
        required property QtObject editorVm
        property QtObject viewportMock: QtObject { property int gizmoMode: 5 }
        width: 900; height: 640
        PrepareCutPanels {
            anchors.fill: parent
            editorVm: root.editorVm
            viewport3d: root.viewportMock
            gizmoPanelTopOffset: 0
        }
    }
  )QML";

  ProjectService project;
  SliceService slice(&project);
  EditorViewModel editor(&project, &slice);
  UndoRedoManager undo;
  editor.setUndoRedoManager(&undo);
  QVERIFY(editor.addPrimitiveToPlate(0));
  editor.rebuildAndNotify();
  editor.selectObject(0);

  QQmlComponent comp(engine_);
  comp.setData(QByteArray(harness), QUrl(QStringLiteral("qrc:/qml/OWzx/panels/prepare/CutPanelHarness.qml")));
  QVERIFY2(!comp.isError(), qPrintable(comp.errorString()));
  QQuickWindow win;
  win.resize(900, 640);
  std::unique_ptr<QObject> obj(comp.createWithInitialProperties(
      QVariantMap{{"editorVm", QVariant::fromValue<QObject *>(&editor)}}));
  QVERIFY2(obj, qPrintable(comp.errorString()));
  auto *page = qobject_cast<QQuickItem *>(obj.get());
  QVERIFY(page != nullptr);
  page->setParentItem(win.contentItem());
  obj->setParent(&win);
  obj.release();
  win.show();
  QTest::qWaitForWindowExposed(&win);
  QCoreApplication::processEvents();
  for (int pump = 0; pump < 8; ++pump) {
    (void)win.grabWindow();
    QCoreApplication::processEvents();
    QTest::qWait(50);
  }

  QmlScriptErrorCapture scriptErrors;
  const auto allItems = [&]() {
    QList<QQuickItem *> out;
    const std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
      out.append(item);
      for (QQuickItem *child : item->childItems())
        walk(child);
    };
    walk(page);
    return out;
  };
  const auto findObjectItem = [&](const QString &name) -> QQuickItem * {
    for (QQuickItem *it : allItems())
      if (it->objectName() == name && it->isVisible())
        return it;
    return nullptr;
  };
  const auto clickCenter = [&](QQuickItem *item) {
    const QPointF c = item->mapToScene(QPointF(item->width() * 0.5, item->height() * 0.5));
    QTest::mouseClick(&win, Qt::LeftButton, Qt::NoModifier, c.toPoint());
    QCoreApplication::processEvents();
    QTest::qWait(60);
  };
  const auto visibleTexts = [&]() {
    QStringList texts;
    for (QQuickItem *it : allItems())
      if (it->isVisible() && std::strstr(it->metaObject()->className(), "Text") != nullptr)
        texts << it->property("text").toString();
    return texts;
  };

  // Connector editing on, two pins placed through the unified VM entry.
  editor.setAdvCutConnectors(true);
  QVERIFY(editor.advCutConnectors());
  const Slic3r::Transform3d chain = OWzx::EditorInternal::volumeChainFor(
      OWzx::EditorInternal::loadVolumeChainSource(&project), 0, 0);
  const Slic3r::Vec3d center =
      project.rawModel()->objects[0]->instance_bounding_box(0).center();
  for (const double dz : {-3.0, 3.0})
  {
    const Slic3r::Vec3d world = chain * (center + Slic3r::Vec3d(0.0, 0.0, dz));
    QVERIFY(editor.placeCutConnector(0, QVector3D(float(world.x()), float(world.y()),
                                                  float(world.z()))));
  }
  QCOMPARE(editor.advancedCutConnectorCount(), 2);

  // Select one pin: the readout shows 已选 1 and 删除选中 appears enabled.
  editor.selectCutConnector(1);
  QCOMPARE(editor.advancedCutSelectedConnectorCount(), 1);
  QTRY_VERIFY_WITH_TIMEOUT(visibleTexts().join(QLatin1Char(' ')).contains(
                               QStringLiteral("已选 1")), 3000);
  QQuickItem *deleteSelected = findObjectItem(QStringLiteral("deleteSelectedCutConnectorsButton"));
  QVERIFY2(deleteSelected != nullptr && deleteSelected->isEnabled(),
           "删除选中 must be visible and enabled with a selected pin");
  // Real click on 删除选中: only the selected pin goes; undo restores it.
  clickCenter(deleteSelected);
  QCOMPARE(editor.advancedCutConnectorCount(), 1);
  QCOMPARE(editor.advancedCutSelectedConnectorCount(), 0);
  undo.undo();
  QCoreApplication::processEvents();
  QCOMPARE(editor.advancedCutConnectorCount(), 2);

  // 切割为零件 disables the connector toggle (GLGizmoCut.cpp:2941 gate).
  editor.setCutToParts(true);
  QVERIFY(!editor.advCutConnectorsAvailable());
  QVERIFY(!editor.advCutConnectors());
  editor.setCutToParts(false);

  QVERIFY2(scriptErrors.messages().isEmpty(),
           qPrintable(QStringLiteral("QML script errors: %1")
                          .arg(scriptErrors.messages().join(QStringLiteral("; ")))));
}

// 5.2 batch B5: a cut of an open-shell object opens the REAL 非流形边警告
// dialog in the live window; Decline keeps the open edges, Accept repairs
// them through the engine ModelVolume::repair, both via real clicks, with
// zero QML script errors.
void QmlInteractiveUiTests::cutNonManifoldDialogAcceptAndDecline()
{
  QmlScriptErrorCapture scriptErrors;
  QQuickWindow *window = loadMainWindow();
  QVERIFY(window != nullptr);
  auto *editor = qobject_cast<EditorViewModel *>(backend_->property("editorViewModel").value<QObject *>());
  QVERIFY(editor != nullptr);

  // Clean project + one primitive whose volume mesh is swapped for an open
  // shell (cube missing its bottom face) through the live service -- the STL
  // import path arrives repaired, so no public API can create the source.
  backend_->setDirtyProjectChoice(2);
  backend_->topbarNewProject();
  QCoreApplication::processEvents();
  QVERIFY(editor->addPrimitiveToPlate(0));
  QTRY_COMPARE_WITH_TIMEOUT(editor->property("modelCount").toInt(), 1, 30000);
  {
    QVERIFY(editor->projectService_ != nullptr);
    Slic3r::ModelObject *obj = editor->projectService_->rawModel()->objects.at(0);
    QVERIFY(obj != nullptr && !obj->volumes.empty());
    const float x0 = -10.f, x1 = 10.f, y0 = -10.f, y1 = 10.f, z0 = 0.f, z1 = 20.f;
    indexed_triangle_set open;
    open.vertices = {
        {x0, y0, z0}, {x1, y0, z0}, {x1, y1, z0}, {x0, y1, z0},
        {x0, y0, z1}, {x1, y0, z1}, {x1, y1, z1}, {x0, y1, z1},
    };
    const Slic3r::Vec3i32 walls[] = {
        {0, 1, 2}, {0, 2, 3}, // south wall
        {1, 5, 6}, {1, 6, 2}, // east wall
        {3, 2, 6}, {3, 6, 7}, // north wall
        {0, 3, 7}, {0, 7, 4}, // west wall
        {4, 7, 6}, {4, 6, 5}, // top face
    };
    open.indices.insert(open.indices.end(), std::begin(walls), std::end(walls));
    QVERIFY(Slic3r::its_num_open_edges(open) == 4);
    obj->volumes[0]->set_mesh(Slic3r::TriangleMesh(open));
    obj->invalidate_bounding_box();
  }
  editor->rebuildAndNotify();
  editor->selectObject(0);

  // First cut: the dialog opens on the real window. Decline keeps the open
  // edges (real 否 click).
  editor->setCutAxis(2);
  editor->setCutPosition(0.0);
  QVERIFY(editor->performCut());
  QTRY_VERIFY_WITH_TIMEOUT(editor->property("pendingNonManifoldVolumeCount").toInt() > 0, 8000);
  auto *dialog = window->findChild<QObject *>(QStringLiteral("cutNonManifoldDialog"));
  QVERIFY2(dialog != nullptr, "the page shell must host the non-manifold dialog");
  QTRY_VERIFY_WITH_TIMEOUT(dialog->property("visible").toBool(), 8000);
  const int declinedOpen = [editor]() {
    QList<int> all;
    for (int i = 0; i < editor->projectService_->modelCount(); ++i)
      all.append(i);
    return editor->projectService_->findOpenEdgeVolumes(all).size();
  }();
  QVERIFY(declinedOpen > 0);
  // The dialog buttons live deep under the popup's content item: walk the
  // live window's item tree for the visible button with the matching text.
  const auto findVisibleButtonItem = [&](QQuickItem *parent,
                                         const QString &text) -> QQuickItem * {
    QQuickItem *found = nullptr;
    const std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
      if (found || !item)
        return;
      if (item->isVisible() && std::strstr(item->metaObject()->className(), "Button") != nullptr
          && item->property("text").toString() == text) {
        found = item;
        return;
      }
      for (QQuickItem *child : item->childItems())
        walk(child);
    };
    walk(parent);
    return found;
  };
  QQuickItem *declineButton = findVisibleButtonItem(
      window->contentItem(), QStringLiteral("否"));
  QVERIFY2(declineButton != nullptr, "the 否 button must be reachable");
  {
    const QPointF c = declineButton->mapToScene(
        QPointF(declineButton->width() * 0.5, declineButton->height() * 0.5));
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, c.toPoint());
    QCoreApplication::processEvents();
  }
  QTRY_VERIFY_WITH_TIMEOUT(!dialog->property("visible").toBool(), 5000);
  QCOMPARE(editor->property("pendingNonManifoldVolumeCount").toInt(), 0);
  QList<int> allAfterDecline;
  for (int i = 0; i < editor->projectService_->modelCount(); ++i)
    allAfterDecline.append(i);
  QCOMPARE(editor->projectService_->findOpenEdgeVolumes(allAfterDecline).size(), declinedOpen);

  // Second cut re-raises the prompt: Accept repairs the pending volumes
  // (real 立即修复 click), leaving only the declined half open.
  editor->selectObject(0);
  QVERIFY(editor->performCut());
  QTRY_VERIFY_WITH_TIMEOUT(dialog->property("visible").toBool(), 8000);
  QQuickItem *repairButton = findVisibleButtonItem(
      window->contentItem(), QStringLiteral("立即修复"));
  QVERIFY2(repairButton != nullptr, "the 立即修复 button must be reachable");
  {
    const QPointF c = repairButton->mapToScene(
        QPointF(repairButton->width() * 0.5, repairButton->height() * 0.5));
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, c.toPoint());
    QCoreApplication::processEvents();
  }
  QTRY_VERIFY_WITH_TIMEOUT(!dialog->property("visible").toBool(), 30000);
  QTRY_VERIFY_WITH_TIMEOUT(!editor->property("meshRepairBusy").toBool(), 30000);
  QCOMPARE(editor->property("pendingNonManifoldVolumeCount").toInt(), 0);
  QList<int> allAfterRepair;
  for (int i = 0; i < editor->projectService_->modelCount(); ++i)
    allAfterRepair.append(i);
  QVERIFY2(editor->projectService_->findOpenEdgeVolumes(allAfterRepair).size() > 0,
           "only the declined half stays open after the repair");
  QVERIFY2(editor->projectService_->findOpenEdgeVolumes(allAfterRepair).size() < declinedOpen,
           "the accepted repair must reduce the open-edge volume count");

  QVERIFY2(scriptErrors.messages().isEmpty(),
           qPrintable(QStringLiteral("QML script errors: %1")
                          .arg(scriptErrors.messages().join(QStringLiteral("; ")))));
  releaseMainWindow(window);
}

// 5.2 batch B6: the real cut panel carries the contour status line + the
// 重置轮廓选择 entry while a contour selection is live, the collapsed
// (isOneObject) state disables 执行切割, and a real reset click restores the
// clean panel (the toggle itself is driven through the VM entry here; the
// viewport right-click path is locked by ViewportContextMenuTests::
// viewportRightClickTogglesCutContour on the real RhiViewport).
void QmlInteractiveUiTests::cutByContourPanelGatingAndReset()
{
  const char *harness = R"QML(
    import QtQuick
    import OWzx
    Item {
        id: root
        required property QtObject editorVm
        property QtObject viewportMock: QtObject { property int gizmoMode: 5 }
        width: 900; height: 640
        PrepareCutPanels {
            anchors.fill: parent
            editorVm: root.editorVm
            viewport3d: root.viewportMock
            gizmoPanelTopOffset: 0
        }
    }
  )QML";

  ProjectService project;
  SliceService slice(&project);
  EditorViewModel editor(&project, &slice);
  UndoRedoManager undo;
  editor.setUndoRedoManager(&undo);

  // Multi-branch arch (two pillars + top bar, CSG-welded), centered on the
  // instance origin so the default Z plane cuts mid-height.
  QVERIFY(project.addPrimitiveToPlate(0) >= 0);
  {
    auto appendBox = [](indexed_triangle_set &dst, float x0, float x1,
                        float y0, float y1, float z0, float z1) {
      indexed_triangle_set box = Slic3r::its_make_cube(x1 - x0, y1 - y0, z1 - z0);
      for (Slic3r::Vec3f &v : box.vertices)
        v += Slic3r::Vec3f(x0, y0, z0);
      Slic3r::its_merge(dst, box);
    };
    indexed_triangle_set soup;
    appendBox(soup, -10.f, -6.f, -2.f, 2.f, -10.f, 10.f);
    appendBox(soup, 6.f, 10.f, -2.f, 2.f, -10.f, 10.f);
    appendBox(soup, -10.f, 10.f, -2.f, 2.f, 6.f, 10.f);
    Slic3r::TriangleMesh mesh(soup);
    Slic3r::MeshBoolean::self_union(mesh);
    const Slic3r::Vec3f c = mesh.bounding_box().center().cast<float>();
    mesh.translate(-c.x(), -c.y(), -c.z());
    Slic3r::ModelObject *obj = project.rawModel()->objects[0];
    obj->volumes[0]->set_mesh(std::move(mesh));
    obj->volumes[0]->set_transformation(Slic3r::Geometry::Transformation());
    obj->invalidate_bounding_box();
  }
  editor.rebuildAndNotify();
  editor.selectObject(0);

  QQmlComponent comp(engine_);
  comp.setData(QByteArray(harness), QUrl(QStringLiteral("qrc:/qml/OWzx/panels/prepare/CutContourHarness.qml")));
  QVERIFY2(!comp.isError(), qPrintable(comp.errorString()));
  QQuickWindow win;
  win.resize(900, 640);
  std::unique_ptr<QObject> obj(comp.createWithInitialProperties(
      QVariantMap{{"editorVm", QVariant::fromValue<QObject *>(&editor)}}));
  QVERIFY2(obj, qPrintable(comp.errorString()));
  auto *page = qobject_cast<QQuickItem *>(obj.get());
  QVERIFY(page != nullptr);
  page->setParentItem(win.contentItem());
  obj->setParent(&win);
  obj.release();
  win.show();
  QTest::qWaitForWindowExposed(&win);
  QCoreApplication::processEvents();
  for (int pump = 0; pump < 8; ++pump) {
    (void)win.grabWindow();
    QCoreApplication::processEvents();
    QTest::qWait(50);
  }

  QmlScriptErrorCapture scriptErrors;
  const auto allItems = [&]() {
    QList<QQuickItem *> out;
    const std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
      out.append(item);
      for (QQuickItem *child : item->childItems())
        walk(child);
    };
    walk(page);
    return out;
  };
  const auto findNamed = [&](const QString &objectName) -> QQuickItem * {
    for (QQuickItem *it : allItems())
      if (it->isVisible() && it->objectName() == objectName)
        return it;
    return nullptr;
  };
  const auto clickCenter = [&](QQuickItem *item) {
    const QPointF c = item->mapToScene(QPointF(item->width() * 0.5, item->height() * 0.5));
    QTest::mouseClick(&win, Qt::LeftButton, Qt::NoModifier, c.toPoint());
    QCoreApplication::processEvents();
    QTest::qWait(60);
  };

  // Idle panel: only the hint shows, no reset entry.
  QVERIFY(!editor.cutContourActive());
  QVERIFY(findNamed(QStringLiteral("resetCutContourButton")) == nullptr);

  // Trigger the contour toggle through the VM entry (the headless
  // equivalent of the viewport right click).
  QVERIFY2(editor.toggleCutContourAtPart(1), "contour toggle must build + flip");
  QCOMPARE(editor.cutContourPartCount(), 3);
  QVERIFY(editor.cutContourActive());

  QQuickItem *resetButton = findNamed(QStringLiteral("resetCutContourButton"));
  QVERIFY2(resetButton != nullptr, "the reset entry must appear when active");
  bool foundStatus = false;
  for (QQuickItem *it : allItems()) {
    if (it->isVisible() && std::strstr(it->metaObject()->className(), "Text") != nullptr
        && it->property("text").toString().contains(QStringLiteral("轮廓选择")))
      foundStatus = true;
  }
  QVERIFY2(foundStatus, "the contour status line must be visible");
  QVERIFY(editor.canPerformCut());

  // Collapse the split (toggle the remaining lower part): isOneObject
  // disables the execute entry (upstream :3430-3431) and the connector
  // toggle gate (:2941).
  QVERIFY(editor.toggleCutContourAtPart(2));
  QVERIFY(editor.cutContourIsOneObject());
  QVERIFY(!editor.canPerformCut());
  QVERIFY(!editor.advCutConnectorsAvailable());

  // Real click on 重置轮廓选择: the selection drops and the panel clears.
  clickCenter(resetButton);
  QVERIFY(!editor.cutContourActive());
  QCOMPARE(editor.cutContourPartCount(), 0);
  QVERIFY(editor.canPerformCut());
  QVERIFY(editor.advCutConnectorsAvailable());
  QVERIFY(findNamed(QStringLiteral("resetCutContourButton")) == nullptr);

  QVERIFY2(scriptErrors.messages().isEmpty(),
           qPrintable(QStringLiteral("QML script errors: %1")
                          .arg(scriptErrors.messages().join(QStringLiteral("; ")))));
}

int main(int argc, char *argv[])
{
  // The optional live case can run four sequential 15-minute requests. QtTest's
  // normal 300s watchdog applies to the whole slot, including local modeling.
  if (qEnvironmentVariable("OWZX_VIBE_LIVE_ASTRA") == QStringLiteral("1") &&
      !qEnvironmentVariableIsSet("QTEST_FUNCTION_TIMEOUT"))
    qputenv("QTEST_FUNCTION_TIMEOUT", "4000000");
  if (qEnvironmentVariableIntValue("OWZX_UI_NATIVE_METAL") == 1) {
    qputenv("OWZX_RHI_PREVIEW_PERF", "1");
    qputenv("QT_QPA_PLATFORM", "cocoa");
    qunsetenv("QT_QUICK_BACKEND");
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Metal);
  } else {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    qputenv("QT_QUICK_BACKEND", "software");
  }
  qputenv("QT_SCALE_FACTOR", "1");
  if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM_PLUGIN_PATH"))
    qputenv("QT_QPA_PLATFORM_PLUGIN_PATH", OWZX_QT_PLATFORM_PLUGIN_DIR);

  QGuiApplication app(argc, argv);

  QmlInteractiveUiTests tc;
  return QTest::qExec(&tc, argc, argv);
}

void QmlInteractiveUiTests::recoveryPromptsForEachDiscardedDraft()
{
  auto *service = backend_->findChild<AutoSaveService *>();
  QVERIFY(service && !service->hasPendingRecovery());
  backend_->topbarNewProject();
  QQuickWindow *window = loadMainWindow();
  QVERIFY(window);
  const auto cleanup = qScopeGuard([&] { releaseMainWindow(window); });
  const auto pattern = service->recoveryDir() + QStringLiteral("/session-XXXXXX");
  QTemporaryDir first(pattern), second(pattern);
  QVERIFY(first.isValid() && second.isValid());
  QStringList drafts;
  for (const auto *dir : {&first, &second}) {
    QFile draft(dir->filePath(QStringLiteral("recovery_latest.3mf")));
    QVERIFY(draft.open(QIODevice::WriteOnly));
    QCOMPARE(draft.write("unclaimed"), qint64(9));
    drafts.append(draft.fileName());
  }
  service->checkPendingRecovery();
  for (int remaining = 2; remaining > 0; --remaining) {
    QTRY_VERIFY(service->hasPendingRecovery());
    const auto path = service->recoveryFilePath();
    QVERIFY(drafts.removeOne(path));
    auto *dialog = window->findChild<QObject *>(QStringLiteral("crashRecoveryPrompt"));
    QVERIFY(dialog);
    QTRY_VERIFY(dialog->property("opened").toBool());
    QTest::keyClick(window, Qt::Key_Escape);
    QVERIFY(dialog->property("visible").toBool());
    auto *button = dialog->findChild<QQuickItem *>(QStringLiteral("discardRecoveryDraft"));
    QVERIFY(button);
    QTRY_VERIFY(button->isVisible() && button->width() > 0 && button->height() > 0);
    // The popup header and its content are laid out again on each open.
    QSignalSpy frame(window, &QQuickWindow::frameSwapped);
    window->update();
    QTRY_VERIFY(!frame.isEmpty());
    QVERIFY(clickItemCenter(window, button));
    QTRY_VERIFY(!QFileInfo::exists(path));
    for (const auto &other : drafts)
      QVERIFY(QFileInfo::exists(other));
  }
  QVERIFY(!service->hasPendingRecovery());
}

void QmlInteractiveUiTests::exportGCodeDialogsReopenInModelDirectory()
{
  if (QGuiApplication::platformName() != QStringLiteral("offscreen"))
    QSKIP("File dialog interaction requires the offscreen platform");

  QSettings settings;
  const QString key = QStringLiteral("export/lastGCodeDirectory");
  const QVariant previousDirectory = settings.value(key);
  const auto restore = qScopeGuard([&] {
    if (previousDirectory.isValid())
      settings.setValue(key, previousDirectory);
    else
      settings.remove(key);
  });
  settings.remove(key);
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QDir source(dir.filePath(QStringLiteral("中文 # % 目录")));
  QVERIFY(QDir().mkpath(source.absolutePath()));
  const QString model = source.absoluteFilePath(QStringLiteral("模型 # % 测试.stl"));
  QVERIFY(QFile::copy(fixturePath(QStringLiteral("tests/test_models/Block20XY.stl")), model));

  QmlScriptErrorCapture scriptErrors;
  const int previousChoice = backend_->dirtyProjectChoice();
  QQuickWindow *window = loadMainWindow();
  QVERIFY(window);
  const auto cleanup = qScopeGuard([&] {
    backend_->setDirtyProjectChoice(2);
    backend_->topbarNewProject();
    backend_->setDirtyProjectChoice(previousChoice);
    releaseMainWindow(window);
  });
  auto *editor = qobject_cast<EditorViewModel *>(
      backend_->property("editorViewModel").value<QObject *>());
  QVERIFY(editor);
  backend_->setDirtyProjectChoice(2);
  backend_->topbarNewProject();
  QCOMPARE(editor->property("modelCount").toInt(), 0);
  QVERIFY(backend_->topbarImportModel(model));
  QTRY_COMPARE_WITH_TIMEOUT(editor->property("modelCount").toInt(), 1, 30000);

  const QString name = editor->defaultExportGCodeFileName(0);
  QVERIFY(!name.isEmpty());
  QCOMPARE(QFileInfo(name).fileName(), name);
  const QUrl expected = QUrl::fromLocalFile(source.absoluteFilePath(name));
  QObject *dialogs = nullptr;
  QTRY_VERIFY_WITH_TIMEOUT(
      (dialogs = window->findChild<QObject *>(QStringLiteral("prepareFileDialogs"))), 5000);
  for (bool plate : {false, true}) {
    QObject *dialog = dialogs->findChild<QObject *>(
        plate ? QStringLiteral("exportPlateGCodeDlg") : QStringLiteral("exportGCodeDlg"));
    QVERIFY(dialog);
    const auto closeDialog = qScopeGuard([&] {
      if (dialog->property("visible").toBool())
        QMetaObject::invokeMethod(dialog, "reject");
    });
    for (int attempt = 0; attempt < 2; ++attempt) {
      QVERIFY(plate ? QMetaObject::invokeMethod(dialogs, "openExportPlateGCode", Q_ARG(QVariant, QVariant(0)))
                    : QMetaObject::invokeMethod(dialogs, "openExportGCode"));
      QTRY_VERIFY_WITH_TIMEOUT(dialog->property("visible").toBool(), 5000);
      QTRY_COMPARE_WITH_TIMEOUT(dialog->property("selectedFile").toUrl(), expected, 5000);
      // A cancelled edit must not become the default on the next open.
      if (attempt == 0) {
        const QUrl edited = QUrl::fromLocalFile(source.absoluteFilePath(QStringLiteral("取消.gcode")));
        QVERIFY(dialog->setProperty("selectedFile", edited));
        QCOMPARE(dialog->property("selectedFile").toUrl(), edited);
      }
      QVERIFY(QMetaObject::invokeMethod(dialog, "reject"));
      QTRY_VERIFY_WITH_TIMEOUT(!dialog->property("visible").toBool(), 5000);
    }
  }
  QVERIFY(!settings.contains(key));
  const QString sliced = QFileInfo(name).completeBaseName() + QStringLiteral(".gcode.3mf");
  QCOMPARE(editor->defaultExportGCodeUrl(0, true), QUrl::fromLocalFile(source.filePath(sliced)));
  QTemporaryDir destination;
  QVERIFY(destination.isValid());
  editor->rememberGCodeDialogSelection(QUrl::fromLocalFile(destination.filePath("renamed.gcode")));
  QCOMPARE(editor->defaultExportGCodeUrl(0), QUrl::fromLocalFile(destination.filePath(name)));
  QCOMPARE(editor->defaultExportGCodeUrl(0, true), QUrl::fromLocalFile(destination.filePath(sliced)));
  QVERIFY(destination.remove());
  QCOMPARE(editor->defaultExportGCodeUrl(0), expected);
  QCOMPARE(source.entryList(QDir::Files), QStringList{QFileInfo(model).fileName()});
  QVERIFY2(scriptErrors.messages().isEmpty(), qPrintable(scriptErrors.messages().join(QStringLiteral("; "))));
}

void QmlInteractiveUiTests::previewToolpathsObjFileDialogChain()
{
  // Real window chain: PreviewPage's FileDialog accepted handler (which
  // hands the file:// URL string of selectedFile to the view model; the view
  // model decodes the local path) -> background export -> published
  // OBJ/MTL pair. Main builds its Plater (PreparePage + PreviewPage) in a
  // deferred Loader, so the preview tab is entered first and the page's
  // dialog is awaited by object name -- no class-name stand-in.
  const int pageBefore = backend_->property("currentPage").toInt();
  const int rootsBefore = engine_->rootObjects().size();
  engine_->loadFromModule(QStringLiteral("OWzx"), QStringLiteral("Main"));
  QTRY_COMPARE_WITH_TIMEOUT(engine_->rootObjects().size(), rootsBefore + 1, 10000);
  auto *window = qobject_cast<QQuickWindow *>(engine_->rootObjects().constLast());
  QVERIFY2(window != nullptr, "Main must load as a window");
  window->show();
  QTest::qWaitForWindowExposed(window);
  QCoreApplication::processEvents();

  auto *preview = qobject_cast<PreviewViewModel *>(backend_->property("previewViewModel").value<QObject *>());
  QVERIFY(preview != nullptr);
  const QString gcode = QDir(tempDir_->path()).filePath(QStringLiteral("win lr.gcode"));
  {
    QFile gf(gcode);
    QVERIFY(gf.open(QIODevice::WriteOnly));
    QTextStream gs(&gf);
    gs << "; win\nG1 X0 Y0 E0\nG1 X10 Y0 E1\nG1 X10 Y10 E2\n";
  }
  QVERIFY(preview->loadGCodeForPreview(gcode));

  const int tpPreview = backend_->property("tpPreview").toInt();
  backend_->requestSelectTab(tpPreview);
  QTRY_COMPARE_WITH_TIMEOUT(backend_->property("currentPage").toInt(), tpPreview, 8000);
  QTRY_VERIFY_WITH_TIMEOUT(window->findChild<QObject *>(QStringLiteral("toolpathsObjDialog")) != nullptr, 15000);
  QObject *dlg = window->findChild<QObject *>(QStringLiteral("toolpathsObjDialog"));
  QVERIFY(dlg != nullptr);
  // It is the real PreviewPage dialog: the OBJ save dialog parented to the
  // page whose previewVm is the Backend's view model.
  QCOMPARE(dlg->property("defaultSuffix").toString(), QStringLiteral("obj"));
  QObject *page = dlg->parent();
  QVERIFY(page != nullptr);
  QCOMPARE(page->property("previewVm").value<QObject *>(),
           backend_->property("previewViewModel").value<QObject *>());

  QSignalSpy acceptedSpy(dlg, SIGNAL(accepted()));
  QSignalSpy exportSpy(preview, &PreviewViewModel::toolpathsExportChanged);
  QVERIFY(acceptedSpy.isValid());
  QVERIFY(exportSpy.isValid());

  auto fileBytes = [](const QString &path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
  };
  auto residue = [&]() {
    return QDir(tempDir_->path())
        .entryList(QStringList{QStringLiteral("中文 空格 out.*.tmp")}, QDir::Files | QDir::Hidden);
  };
  // The page's save flow: the dialog is opened (as the export button does),
  // a file is picked and accepted. FileDialog only accepts while it is open.
  auto saveTo = [&](const QUrl &file) {
    // The pick is set before the dialog opens; the dialog takes it as its
    // current file, and accept() hands it to the page's accepted handler.
    QVERIFY(dlg->setProperty("selectedFile", QVariant::fromValue(file)));
    QVERIFY(QMetaObject::invokeMethod(dlg, "open"));
    QTRY_VERIFY_WITH_TIMEOUT(dlg->property("visible").toBool(), 5000);
    QTRY_COMPARE_WITH_TIMEOUT(dlg->property("currentFile").toUrl(), file, 5000);
    const int acceptedBefore = int(acceptedSpy.count());
    QVERIFY(QMetaObject::invokeMethod(dlg, "accept"));
    QTRY_COMPARE_WITH_TIMEOUT(acceptedSpy.count(), acceptedBefore + 1, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!dlg->property("visible").toBool(), 5000);
    QVERIFY2(dlg->property("selectedFile").toUrl() == file,
             qPrintable(QStringLiteral("dialog must accept the picked file %1, got %2")
                            .arg(file.toString(), dlg->property("selectedFile").toUrl().toString())));
  };

  // FileDialog.selectedFile is a file:// URL; the page hands over its
  // string, and the CJK/space name must come out as the real local path.
  const QString outPath = QDir(tempDir_->path()).filePath(QStringLiteral("中文 空格 out.obj"));
  const QString mtlPath = QDir(tempDir_->path()).filePath(QStringLiteral("中文 空格 out.mtl"));
  QVERIFY(!QFileInfo::exists(outPath) && !QFileInfo::exists(mtlPath));
  const QUrl outUrl = QUrl::fromLocalFile(outPath);
  QVERIFY(outUrl.isLocalFile());
  QVERIFY(outUrl.toString().startsWith(QStringLiteral("file:///")));
  saveTo(outUrl);
  // The accepted handler reached the view model: one export started and
  // finished (the view model reports both).
  QTRY_VERIFY_WITH_TIMEOUT(exportSpy.count() >= 2, 10000);
  QCOMPARE(exportSpy.count(), 2);
  QVERIFY2(QFileInfo::exists(outPath) && QFileInfo::exists(mtlPath),
           "export must publish the OBJ and MTL pair");
  QVERIFY2(residue().isEmpty(), "publish must leave no temporary file");
  const QByteArray firstObj = fileBytes(outPath);
  const QByteArray firstMtl = fileBytes(mtlPath);
  QVERIFY2(QString::fromUtf8(firstObj).contains(QStringLiteral("mtllib ./中文 空格 out.mtl")),
           "OBJ must reference its MTL by the decoded file name");
  QVERIFY(firstObj.contains("\nv ") && firstObj.contains("\nf "));
  QVERIFY2(QString::fromUtf8(firstMtl).contains(QStringLiteral("newmtl material_")),
           "MTL must define the toolpath materials");

  // Same target again through the same real dialog: the handler runs once
  // more and the view model refuses to overwrite -- no export starts, both
  // files keep their bytes and no temporary file appears.
  saveTo(outUrl);
  QTest::qWait(200);
  QCoreApplication::processEvents();
  QCOMPARE(exportSpy.count(), 2);
  QCOMPARE(fileBytes(outPath), firstObj);
  QCOMPARE(fileBytes(mtlPath), firstMtl);
  QVERIFY2(residue().isEmpty(), "a refused export must leave no temporary file");

  // Release this round's Main window so later cases start from the same
  // engine root list, and leave the shell on the page it was before.
  window->hide();
  window->deleteLater();
  backend_->requestSelectTab(pageBefore);
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  QCoreApplication::processEvents();
  QCOMPARE(engine_->rootObjects().size(), rootsBefore);
}

namespace {
struct NewProjectSession
{
  BackendContext *backend;
  QQuickWindow *window;
  ConfigViewModel *config;
  EditorViewModel *editor;
  ProjectViewModel *project;
  PresetService *presets;
  ConfigOptionModel *print;
  QTemporaryDir dir;
  QString previousDir;
  QString initialPrint;
  QString initialFilament;
  QString initialTier;

  NewProjectSession(BackendContext *context, QQuickWindow *main)
      : backend(context), window(main),
        config(qobject_cast<ConfigViewModel *>(backend->configViewModel())),
        editor(qobject_cast<EditorViewModel *>(backend->editorViewModel())),
        project(qobject_cast<ProjectViewModel *>(backend->projectViewModel())),
        presets(qobject_cast<PresetService *>(backend->presetService())),
        print(config ? qobject_cast<ConfigOptionModel *>(config->printOptions()) : nullptr)
  {
    if (!valid())
      return;
    previousDir = presets->userPresetDir();
    initialPrint = config->currentPrintPreset();
    initialFilament = config->currentFilamentPreset();
    initialTier = config->activePresetTier();
    presets->setUserPresetDir(dir.path());
    backend->setDirtyProjectChoice(0);
    backend->setPresetGuardChoice(0);
    backend->applyNewProjectPresetChoice(QStringLiteral("discard"));
    config->activateGlobalScope();
    config->setActivePresetTier(QStringLiteral("print"));
    backend->topbarNewProject();
    QCoreApplication::processEvents();
  }

  ~NewProjectSession()
  {
    if (!valid())
      return;
    backend->setDirtyProjectChoice(0);
    backend->setPresetGuardChoice(0);
    backend->applyNewProjectPresetChoice(QStringLiteral("discard"));
    config->setCurrentPrintPreset(initialPrint);
    config->setCurrentFilamentPreset(initialFilament);
    config->setActivePresetTier(initialTier);
    presets->setUserPresetDir(previousDir);
    backend->topbarNewProject();
    QCoreApplication::processEvents();
  }

  bool valid() const { return window && dir.isValid() && config && editor && project && presets && print; }
  bool request() const { return QMetaObject::invokeMethod(window, "requestNewProject"); }
  bool visible(const char *dialogName) const
  {
    auto *popup = window->findChild<QObject *>(QString::fromLatin1(dialogName));
    return popup && popup->property("visible").toBool();
  }
  QQuickItem *item(const char *name) const
  {
    return namedVisualChild(window->contentItem(), QString::fromLatin1(name));
  }
  bool click(const char *name) const
  {
    if (!waitUntil([&] {
          auto *control = item(name);
          return control && control->isVisible() && control->isEnabled() && control->width() > 0;
        }, 3000))
      return false;
    return clickItemCenter(window, item(name));
  }
  bool typeName(const char *name, const QString &text) const
  {
    auto *control = item(name);
    return control && control->isVisible() && control->isEnabled() && control->setProperty("text", text);
  }
  void edit(const QString &key, const QVariant &value) const
  {
    print->setValue(print->indexOfKey(key), value);
    QCoreApplication::processEvents();
  }
};
}

void QmlInteractiveUiTests::projectExportUsesLivePresetsAndWaitsForCompletion()
{
  QQuickWindow *window = loadMainWindow();
  QVERIFY(window);
  const auto cleanup = qScopeGuard([&] { releaseMainWindow(window); });
  NewProjectSession session(backend_, window);
  QVERIFY(session.valid());
  QVERIFY(session.editor->addPrimitiveToPlate(0));
  const QString name = QStringLiteral("Exported process");
  session.edit("layer_height", .17);
  QVERIFY(session.config->saveEditedPresetAs(PresetService::PrintCat, name, false, true));
  const auto path = session.dir.filePath(QStringLiteral("副本 #1 %25.3mf"));
  QSignalSpy done(session.editor, &EditorViewModel::modelExportFinished);
  QVERIFY(session.editor->exportModel(path, "3mf"));
  QVERIFY(done.isEmpty());
  QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 30000);
  QVERIFY2(done.first().first().toBool(), qPrintable(done.first().last().toString()));
  QVERIFY(session.project->currentProjectPath().isEmpty());
  QVERIFY(session.project->isDirty());
  ProjectService reopened;
  QSignalSpy loaded(&reopened, &ProjectService::loadFinished);
  QVERIFY(reopened.loadFile(path));
  QTRY_COMPARE_WITH_TIMEOUT(loaded.size(), 1, 30000);
  QVERIFY(loaded.first().first().toBool());
  QCOMPARE(reopened.takeProjectPresetSelection().value("print_settings_id").toString(), name);
  bool found = false;
  const auto embedded = reopened.takeProjectEmbeddedPresets();
  for (const auto &entry : embedded) {
    const auto map = entry.toMap();
    if (map.value("name").toString() == name) {
      QCOMPARE(map.value("values").toMap().value("layer_height").toDouble(), .17);
      found = true;
    }
  }
  QVERIFY(found);
  QQmlComponent component(engine_, QUrl(QStringLiteral("qrc:/qml/OWzx/pages/ProjectPage.qml")));
  std::unique_ptr<QObject> page(component.createWithInitialProperties({
      {"projectVm", QVariant::fromValue<QObject *>(session.project)},
      {"editorVm", QVariant::fromValue<QObject *>(session.editor)}}));
  QVERIFY2(page, qPrintable(component.errorString()));
  auto *save = page->findChild<QObject *>("projectPageSaveDialog");
  auto *exporter = page->findChild<QObject *>("projectPageExportDialog");
  QVERIFY(save && exporter);
  const auto savedPath = session.dir.filePath(QStringLiteral("项目 #2 %25.3mf"));
  QSignalSpy saved(backend_, &BackendContext::projectSaveFinished);
  QVERIFY(presetPick(save, QUrl::fromLocalFile(savedPath)));
  QVERIFY(QMetaObject::invokeMethod(save, "accepted"));
  QVERIFY(saved.isEmpty());
  QTRY_COMPARE_WITH_TIMEOUT(saved.size(), 1, 30000);
  QVERIFY(saved.first().first().toBool());
  QCOMPARE(session.project->currentProjectPath(), savedPath);
  QVERIFY(!session.project->isDirty());
  done.clear();
  const auto badPath = session.dir.filePath("missing/failed.3mf");
  QVERIFY(presetPick(exporter, QUrl::fromLocalFile(badPath)));
  const auto before = backend_->visibleNotificationCount();
  QVERIFY(QMetaObject::invokeMethod(exporter, "accepted"));
  QCOMPARE(backend_->visibleNotificationCount(), before);
  QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 30000);
  QVERIFY(!done.first().first().toBool());
  QCOMPARE(done.first().at(1).toString(), badPath);
  QCOMPARE(session.project->currentProjectPath(), savedPath);
  QVERIFY(!QFileInfo::exists(badPath));
}

void QmlInteractiveUiTests::newProjectPresetRememberReplay()
{
  QQuickWindow *window = loadMainWindow();
  QVERIFY(window);
  const auto cleanup = qScopeGuard([&] { releaseMainWindow(window); });
  NewProjectSession session(backend_, window);
  QVERIFY(session.valid());
  const QString layer = QStringLiteral("layer_height");
  const QString walls = QStringLiteral("wall_loops");
  const QString print = QStringLiteral("print");
  const QVariant originalWalls = session.config->effectiveTierValue(print, walls);
  QVERIFY(originalWalls.isValid());
  session.edit(layer, 0.47);
  session.edit(walls, originalWalls.toInt() + 2);
  QVERIFY(session.request());
  QTRY_VERIFY_WITH_TIMEOUT(session.visible("presetGuardDialog"), 3000);
  QVERIFY(session.click("presetChange-print-wall_loops"));
  QVERIFY(session.click("rememberPresetCheck"));
  QVERIFY(session.click("presetKeepButton"));
  QCOMPARE(backend_->presetGuardChoice(), 1);
  QCOMPARE(session.config->effectiveTierValue(print, layer).toDouble(), 0.47);
  QCOMPARE(session.config->effectiveTierValue(print, walls), originalWalls);
  QVERIFY(session.config->isPrintPresetDirty());
  QVERIFY(!session.project->modelDirty());
  QVERIFY(session.editor->addPrimitiveToPlate(0));
  QVERIFY(session.request());
  QVERIFY(session.click("guardProjectDiscardButton"));
  QVERIFY(!session.visible("presetGuardDialog"));
  QCOMPARE(session.editor->modelCount(), 0);
  QCOMPARE(session.config->effectiveTierValue(print, layer).toDouble(), 0.47);

  // Clear the remembered action. A dirty non-active tier still prompts.
  backend_->setPresetGuardChoice(0);
  session.config->setActivePresetTier(QStringLiteral("filament"));
  QVERIFY(session.request());
  QTRY_VERIFY_WITH_TIMEOUT(session.visible("presetGuardDialog"), 3000);
  QVERIFY(session.item("rememberPresetCheck"));
  QVERIFY(!session.item("rememberPresetCheck")->property("checked").toBool());
  QVERIFY(session.click("rememberPresetCheck"));
  QVERIFY(session.click("presetDiscardButton"));
  QCOMPARE(backend_->presetGuardChoice(), 2);
  QVERIFY(!session.config->isPrintPresetDirty());
  session.edit(layer, 0.46);
  QVERIFY(session.request());
  QVERIFY(!session.visible("presetGuardDialog"));
  QVERIFY(!session.config->isPrintPresetDirty());

  // Replay Save still requires an explicit name, never an implicit overwrite.
  backend_->setPresetGuardChoice(0);
  session.edit(layer, 0.45);
  QVERIFY(session.request());
  QVERIFY(session.click("rememberPresetCheck"));
  QVERIFY(session.click("presetSaveButton"));
  QVERIFY(session.typeName("presetSaveAs-print", QStringLiteral("Guard remembered")));
  QVERIFY(session.click("presetNamingSave"));
  QCOMPARE(backend_->presetGuardChoice(), 3);
  session.edit(layer, 0.43);
  QVERIFY(session.request());
  QTRY_VERIFY_WITH_TIMEOUT(session.visible("presetSaveAsDialog"), 3000);
  QVERIFY(!session.visible("presetGuardDialog"));
  QVERIFY(session.item("presetSaveAs-print"));
  QVERIFY(session.item("presetSaveAs-print")->property("text").toString().isEmpty());
  QVERIFY(session.click("presetNamingCancel"));
  QTRY_VERIFY_WITH_TIMEOUT(session.visible("presetGuardDialog"), 3000);
  QCOMPARE(session.config->effectiveTierValue(print, layer).toDouble(), 0.43);
  QCOMPARE(session.presets->presetValue(QStringLiteral("Guard remembered"), layer).toDouble(), 0.45);
}

void QmlInteractiveUiTests::saveAsBatchRollbackOnSecondTierFailure()
{
  QQuickWindow *window = loadMainWindow();
  QVERIFY(window);
  const auto cleanup = qScopeGuard([&] { releaseMainWindow(window); });
  NewProjectSession session(backend_, window);
  QVERIFY(session.valid());
  const auto process = QStringLiteral("Batch original");
  const auto filament = QStringLiteral("Batch filament");
  const auto layer = QStringLiteral("layer_height");
  const auto temperature = QStringLiteral("nozzle_temperature");
  QVERIFY(session.presets->createCustomPreset(PresetService::PrintCat, process, {{layer, 0.22}},
                                               session.config->currentPrintPreset()));
  session.config->setCurrentPrintPreset(process);
  QCoreApplication::processEvents();
  QDir processDir(session.dir.filePath(QStringLiteral("process")));
  const auto files = processDir.entryList({QStringLiteral("*.json")}, QDir::Files);
  QCOMPARE(files.size(), 1);
  const auto readPrintFile = [&]() {
    QFile file(processDir.filePath(files.constFirst()));
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
  };
  const auto originalBytes = readPrintFile();
  QVERIFY(!originalBytes.isEmpty());
  const auto originalFilament = session.presets->selectedPresetForCategory(PresetService::FilamentCat);
  const auto oldSettings = QSettings().value(QStringLiteral("presets/selectedPrint"));

  // The first file is a real overwrite. The second tier cannot publish to
  // this path, so the original bytes and selections must survive the failure.
  QFile blocker(session.dir.filePath(QStringLiteral("filament")));
  QVERIFY(blocker.open(QIODevice::WriteOnly));
  blocker.write("block");
  blocker.close();
  session.edit(layer, 0.41);
  auto *filamentOptions = qobject_cast<ConfigOptionModel *>(session.config->filamentOptions());
  QVERIFY(filamentOptions);
  const int row = filamentOptions->indexOfKey(temperature);
  QVERIFY(row >= 0);
  filamentOptions->setValue(row, 237);
  QVERIFY(session.config->isFilamentPresetDirty());
  QVERIFY(session.config->isPrintPresetDirty());
  QVERIFY(session.editor->addPrimitiveToPlate(0));
  const int objects = session.editor->modelCount();
  QVERIFY(session.request());
  QVERIFY(session.click("guardProjectDiscardButton"));
  QVERIFY(session.click("rememberPresetCheck"));
  QVERIFY(session.click("presetSaveButton"));
  QVERIFY(session.click("presetOverwrite-print"));
  QVERIFY(session.typeName("presetSaveAs-filament", filament));
  QVERIFY(session.click("presetNamingSave"));
  QTRY_VERIFY_WITH_TIMEOUT(session.visible("presetSaveAsDialog"), 3000);
  QCOMPARE(backend_->presetGuardChoice(), 0);
  QCOMPARE(readPrintFile(), originalBytes);
  QCOMPARE(session.presets->selectedPresetForCategory(PresetService::PrintCat), process);
  QCOMPARE(session.presets->selectedPresetForCategory(PresetService::FilamentCat), originalFilament);
  QCOMPARE(session.config->currentPrintPreset(), process);
  QCOMPARE(session.config->currentFilamentPreset(), originalFilament);
  QCOMPARE(QSettings().value(QStringLiteral("presets/selectedPrint")), oldSettings);
  QVERIFY(!session.presets->hasPreset(filament));
  QVERIFY(!session.config->filamentPresetNames().contains(filament));
  QCOMPARE(session.presets->presetValue(process, layer).toDouble(), 0.22);
  QCOMPARE(session.editor->modelCount(), objects);
  QVERIFY(session.config->isPrintPresetDirty());
  QVERIFY(session.config->isFilamentPresetDirty());
  QCOMPARE(session.config->effectiveTierValue(QStringLiteral("print"), layer).toDouble(), 0.41);

  QVERIFY(blocker.remove());
  QVERIFY(session.click("presetNamingSave"));
  QTRY_VERIFY_WITH_TIMEOUT(!session.visible("presetSaveAsDialog"), 3000);
  QCOMPARE(session.editor->modelCount(), 0);
  QCOMPARE(backend_->presetGuardChoice(), 3);
  QCOMPARE(session.config->currentPrintPreset(), process);
  QCOMPARE(session.config->currentFilamentPreset(), filament);
  QCOMPARE(QJsonDocument::fromJson(readPrintFile()).object().value(layer).toDouble(), 0.41);
  const QDir filamentDir(session.dir.filePath(QStringLiteral("filament")));
  const auto written = filamentDir.entryList({QStringLiteral("*.json")}, QDir::Files);
  QCOMPARE(written.size(), 1);
  QFile newFile(filamentDir.filePath(written.constFirst()));
  QVERIFY(newFile.open(QIODevice::ReadOnly));
  const auto filamentBytes = newFile.readAll();
  newFile.close();
  const auto stored = QJsonDocument::fromJson(filamentBytes).object();
  QCOMPARE(stored.value(QStringLiteral("name")).toString(), filament);
  QVERIFY(stored.contains(temperature));
  QVERIFY(!session.config->isPrintPresetDirty());
  QVERIFY(!session.config->isFilamentPresetDirty());
  const auto journal = session.dir.filePath(QStringLiteral(".preset-save.json"));
  QVERIFY(!QFileInfo::exists(journal));

  // Reopen with the on-disk state of a process interrupted between the
  // last file commit and the commit marker removal. The overwrite must
  // restore exact bytes, and the newly created preset must disappear.
  const auto record = [](int category, const QString &name, const QByteArray &before,
                         const QByteArray &published) {
    return QJsonObject{{QStringLiteral("category"), category},
                       {QStringLiteral("name"), name},
                       {QStringLiteral("original"), QString::fromLatin1(before.toBase64())},
                       {QStringLiteral("publishedSha256"), QString::fromLatin1(
                            QCryptographicHash::hash(published, QCryptographicHash::Sha256).toHex())}};
  };
  const QJsonArray entries{record(PresetService::PrintCat, process, originalBytes, readPrintFile()),
                           record(PresetService::FilamentCat, filament, {}, filamentBytes)};
  const auto interrupted = QJsonDocument(QJsonObject{
      {QStringLiteral("version"), 1}, {QStringLiteral("presets"), entries}}).toJson();
  QVERIFY(writeTextFile(journal, QString::fromUtf8(interrupted)));
  PresetService reopened;
  reopened.setUserPresetDir(session.dir.path());
  QVERIFY(!QFileInfo::exists(journal));
  QCOMPARE(readPrintFile(), originalBytes);
  QCOMPARE(reopened.presetValue(process, layer).toDouble(), 0.22);
  QVERIFY(!QFileInfo::exists(newFile.fileName()));
  QVERIFY(!reopened.hasPreset(filament));

  // A post-crash external edit is not the batch payload. Preserve it and
  // quarantine the recovery data instead of deleting someone else's work.
  auto external = stored;
  external[temperature] = 224;
  QVERIFY(writeTextFile(newFile.fileName(), QString::fromUtf8(QJsonDocument(external).toJson())));
  QVERIFY(writeTextFile(journal, QString::fromUtf8(interrupted)));
  PresetService modified;
  modified.setUserPresetDir(session.dir.path());
  QVERIFY(!QFileInfo::exists(journal));
  QCOMPARE(modified.presetValue(filament, temperature).toInt(), 224);
  QCOMPARE(QDir(session.dir.path()).entryList({QStringLiteral(".preset-save.json.conflict-*")},
                                             QDir::Hidden | QDir::Files).size(), 1);
}

void QmlInteractiveUiTests::desktopDocumentsRespectUnsavedChanges()
{
  QmlScriptErrorCapture errors;
  auto *window = loadMainWindow();
  QVERIFY(window);
  const auto cleanup = qScopeGuard([&] { releaseMainWindow(window); });
  NewProjectSession session(backend_, window);
  QVERIFY(session.valid());
  auto *preview = qobject_cast<PreviewViewModel *>(backend_->previewViewModel());
  auto *project = backend_->findChild<ProjectService *>();
  QVERIFY(preview && project);
  const auto path = session.dir.filePath("文件 A #1.3mf");
  const auto gcode = fixturePath(QStringLiteral("tests/fixtures/orca_sample.gcode"));
  QSignalSpy saved(backend_, &BackendContext::projectSaveFinished);
  QSignalSpy loaded(project, &ProjectService::loadFinished);
  QVERIFY(session.editor->addPrimitiveToPlate(0, {}, true));
  QVERIFY(backend_->topbarSaveProjectAs(path));
  QVERIFY(!backend_->openExternalGcode(gcode));
  QTRY_COMPARE_WITH_TIMEOUT(saved.size(), 1, 30000);
  QVERIFY(saved.takeFirst().first().toBool());
  QVERIFY(ProjectService::hasProjectSettings(path));
  // A profile alone must enter the real unsaved dialog, even before
  // the coalesced dirty comparison runs. Escape must leave it undoable.
  session.editor->selectObject(0);
  QVERIFY(session.editor->applyAdaptiveVariableLayerHeight(0.5f));
  QVERIFY(session.request());
  QTRY_VERIFY(session.visible("projectGuardDialog"));
  QTest::keyClick(window, Qt::Key_Escape);
  QTRY_VERIFY(!session.visible("projectGuardDialog"));
  QVERIFY(session.editor->variableLayerHeightHasProfile());
  QCOMPARE(session.project->currentProjectPath(), path);
  QVERIFY(session.project->modelDirty());
  session.editor->undo();
  QTRY_VERIFY(!session.project->isDirty());
  QVERIFY(!session.editor->variableLayerHeightHasProfile());
  QVERIFY(session.editor->addPrimitiveToPlate(0, {}, true));
  QTRY_VERIFY(session.project->isDirty());
  // A project dropped on the shell must not append its meshes or replace
  // the current document before the user resolves unsaved changes.
  dropFiles(window, QPoint(window->width() / 2, 16), {path});
  QTRY_VERIFY(session.visible("projectGuardDialog"));
  QTest::keyClick(window, Qt::Key_Escape);
  QTRY_VERIFY(!session.visible("projectGuardDialog"));
  QCOMPARE(session.editor->modelCount(), 2);
  QVERIFY(session.project->isDirty());
  QVERIFY(loaded.isEmpty());
  QVERIFY(backend_->requestDesktopFile(gcode));
  QTRY_VERIFY(session.visible("projectGuardDialog"));
  QTest::keyClick(window, Qt::Key_Escape);
  QTRY_VERIFY(!session.visible("projectGuardDialog"));
  QCOMPARE(session.editor->modelCount(), 2);
  QCOMPARE(session.project->currentProjectPath(), path);
  QVERIFY(session.project->isDirty());
  QVERIFY(!preview->externalGcodeReadOnly());

  QVERIFY(backend_->requestDesktopFile(gcode));
  QVERIFY(session.click("guardProjectDiscardButton"));
  QTRY_VERIFY_WITH_TIMEOUT(preview->externalGcodeReadOnly(), 10000);
  QTRY_VERIFY(preview->gcodeLineCount() > 0);
  QCOMPARE(session.editor->modelCount(), 0);
  QVERIFY(!session.editor->canUndo());
  QVERIFY(session.project->currentProjectPath().isEmpty());
  QVERIFY(!backend_->topbarSaveProject());
  QVERIFY(backend_->requestDesktopFile(QUrl::fromLocalFile(path).toString()));
  QTRY_COMPARE_WITH_TIMEOUT(loaded.size(), 1, 30000);
  QVERIFY(loaded.takeFirst().first().toBool());
  QCOMPARE(session.project->currentProjectPath(), path);
  QCOMPARE(session.editor->modelCount(), 1);
  QCOMPARE(backend_->currentPage(), backend_->tp3DEditor());
  QCOMPARE(backend_->currentViewMode(), backend_->vmView3D());
  QTRY_VERIFY(!preview->externalGcodeReadOnly());
  QVERIFY(!session.project->isDirty());

  // A 3MF carrying only a mesh appends to the current project.
  const auto mesh = fixturePath(QStringLiteral("tests/data/multi_material_fixture.3mf"));
  QVERIFY(!ProjectService::hasProjectSettings(mesh));
  QVERIFY(backend_->requestDesktopFile(mesh));
  QTRY_COMPARE_WITH_TIMEOUT(loaded.size(), 1, 30000);
  QVERIFY(loaded.takeFirst().first().toBool());
  QCOMPARE(session.project->currentProjectPath(), path);
  QVERIFY(session.editor->modelCount() > 1);
  QTRY_VERIFY(session.project->isDirty());
  QVERIFY2(errors.messages().isEmpty(), qPrintable(errors.messages().join(QStringLiteral(" | "))));
}

void QmlInteractiveUiTests::topbar3mfSeparatesOpenFromGeometry()
{
  QmlScriptErrorCapture errors;
  auto *window = loadMainWindow();
  QVERIFY(window);
  const auto cleanup = qScopeGuard([&] { releaseMainWindow(window); });
  NewProjectSession session(backend_, window);
  QVERIFY(session.valid());
  auto *project = backend_->findChild<ProjectService *>();
  QVERIFY(project);
  const auto a = session.dir.filePath("项目 A.3mf");
  const auto b = session.dir.filePath("项目 B #2.3mf");
  const auto hash = [](const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly)
        ? QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha256) : QByteArray{};
  };
  QSignalSpy saved(backend_, &BackendContext::projectSaveFinished);
  QSignalSpy loaded(project, &ProjectService::loadFinished);
  QVERIFY(session.editor->addPrimitiveToPlate(2, {}, true));
  const int cylinder = project->objectTriangleCount(0);
  QVERIFY(backend_->topbarSaveProjectAs(b));
  QVERIFY(saved.wait(30000));
  QVERIFY(saved.takeFirst().first().toBool());
  backend_->topbarNewProject();
  QVERIFY(session.editor->addPrimitiveToPlate(0, {}, true));
  const int cube = project->objectTriangleCount(0);
  QVERIFY(cylinder > cube);
  QVERIFY(backend_->topbarSaveProjectAs(a));
  QVERIFY(saved.wait(30000));
  QVERIFY(saved.takeFirst().first().toBool());
  const auto originalA = hash(a);
  const auto originalB = hash(b);
  QVERIFY(!originalA.isEmpty() && !originalB.isEmpty() && originalA != originalB);
  QVERIFY(session.editor->addPrimitiveToPlate(3, {}, true));
  QTRY_VERIFY(session.project->isDirty());
  const auto unsaved = project->projectStateFingerprint();
  const auto recent = session.project->recentProjects();

  // Exercise the real File > Import > 3MF dialog. Only the file URL is
  // injected. The confirmation, cancellation and shortcut are window events.
  const QStringList menu{QStringLiteral("导入"), QStringLiteral("导入 3MF")};
  QVERIFY(clickFileMenuPath(window, menu));
  QObject *dialog = nullptr;
  QTRY_VERIFY((dialog = window->findChild<QObject *>("openModelFileDialog")));
  QTRY_VERIFY(dialog->property("visible").toBool());
  QVERIFY(QMetaObject::invokeMethod(dialog, "reject"));
  QTRY_VERIFY(!dialog->property("visible").toBool());
  const auto pickB = [&] {
    const auto url = QUrl::fromLocalFile(b);
    if (!presetPick(dialog, url) || !clickFileMenuPath(window, menu) || !acceptOpenDialog(dialog, url))
      return false;
    // As in topbarPresetImportConflicts, offscreen leaves the file
    // picker's owner inactive. Key events require an active window.
    if (QGuiApplication::platformName() == QStringLiteral("offscreen"))
      window->requestActivate();
    return waitUntil([&] {
      auto *button = session.item("importGeometryButton");
      return window->isActive() && session.visible("projectImportChoiceDialog")
          && button && button->hasActiveFocus();
    }, 3000);
  };
  QVERIFY(pickB());
  QTest::keyClick(window, Qt::Key_Escape);
  QTRY_VERIFY(!session.visible("projectImportChoiceDialog"));
  QVERIFY(pickB());
  QVERIFY(session.click("importOpenProjectButton"));
  QTRY_VERIFY(session.visible("projectGuardDialog"));
  QTest::keyClick(window, Qt::Key_Escape);
  QTRY_VERIFY(!session.visible("projectGuardDialog"));
  QVERIFY(loaded.isEmpty());
  QCOMPARE(project->projectStateFingerprint(), unsaved);
  QCOMPARE(session.project->currentProjectPath(), a);
  QCOMPARE(session.project->recentProjects(), recent);
  QVERIFY(session.project->isDirty());
  QVERIFY(session.editor->canUndo());
  QCOMPARE(hash(a), originalA);
  QCOMPARE(hash(b), originalB);

  // A completed library download must also stop at the dirty guard.
  QVERIFY(backend_->importDownloadedFile(b));
  QTRY_VERIFY(session.visible("projectGuardDialog"));
  QTest::keyClick(window, Qt::Key_Escape);
  QTRY_VERIFY(!session.visible("projectGuardDialog"));
  QVERIFY(loaded.isEmpty());
  QCOMPARE(project->projectStateFingerprint(), unsaved);
  QVERIFY(pickB());
  QVERIFY(session.click("importGeometryButton"));
  QTRY_COMPARE_WITH_TIMEOUT(loaded.size(), 1, 30000);
  QVERIFY(loaded.takeFirst().first().toBool());
  QCOMPARE(project->modelCount(), 3);
  QCOMPARE(project->objectTriangleCount(0), cube);
  QCOMPARE(project->objectTriangleCount(2), cylinder);
  QCOMPARE(session.project->currentProjectPath(), a);
  QCOMPARE(project->currentProjectPath(), a);
  QTest::keyClick(window, Qt::Key_Z, Qt::ControlModifier);
  QTRY_COMPARE(project->modelCount(), 2);
  QCOMPARE(project->projectStateFingerprint(), unsaved);
  QVERIFY(session.editor->canUndo() && session.editor->canRedo());

  QVERIFY(pickB());
  QVERIFY(session.click("importOpenProjectButton"));
  QVERIFY(session.click("guardProjectDiscardButton"));
  QTRY_COMPARE_WITH_TIMEOUT(loaded.size(), 1, 30000);
  QVERIFY2(loaded.takeFirst().first().toBool(), qPrintable(project->lastError()));
  QCOMPARE(session.project->currentProjectPath(), b);
  QCOMPARE(project->currentProjectPath(), b);
  QCOMPARE(window->title(), QFileInfo(b).completeBaseName());
  QCOMPARE(project->modelCount(), 1);
  QCOMPARE(project->objectTriangleCount(0), cylinder);
  QVERIFY(!session.project->isDirty());
  QVERIFY(!session.editor->canUndo() && !session.editor->canRedo());
  QCOMPARE(hash(a), originalA);
  QCOMPARE(hash(b), originalB);
  QVERIFY(session.editor->addPrimitiveToPlate(0, {}, true));
  QTest::keyClick(window, Qt::Key_S, Qt::ControlModifier);
  QTRY_COMPARE_WITH_TIMEOUT(saved.size(), 1, 30000);
  QVERIFY(saved.first().first().toBool());
  QCOMPARE(saved.first().at(1).toString(), b);
  QCOMPARE(hash(a), originalA);
  QVERIFY(hash(b) != originalB);
  ProjectService disk;
  QSignalSpy read(&disk, &ProjectService::loadFinished);
  QVERIFY(disk.loadProject(b));
  QVERIFY(read.wait(30000));
  QVERIFY(read.first().first().toBool());
  QCOMPARE(disk.modelCount(), 2);
  QCOMPARE(disk.objectTriangleCount(0), cylinder);
  QCOMPARE(disk.objectTriangleCount(1), cube);
  QVERIFY2(errors.messages().isEmpty(), qPrintable(errors.messages().join(QStringLiteral(" | "))));
}

void QmlInteractiveUiTests::projectToolUsesShellGuards()
{
  QmlScriptErrorCapture errors;
  auto *window = loadMainWindow();
  QVERIFY(window);
  const auto cleanup = qScopeGuard([&] { releaseMainWindow(window); });
  NewProjectSession session(backend_, window);
  QVERIFY(session.valid());
  auto *project = backend_->findChild<ProjectService *>();
  QVERIFY(project);
  OWzx::AppToolRegistry tools(project, qobject_cast<SliceService *>(backend_->sliceService()),
                              session.config, session.editor, backend_, nullptr, nullptr, nullptr, session.project);
  const auto a = session.dir.filePath("A.3mf");
  const auto b = session.dir.filePath("B.3mf");
  ProjectService second;
  QVERIFY(second.addPrimitiveToPlate(2) >= 0);
  QVERIFY(second.saveProjectAs(b));
  QSignalSpy saved(backend_, &BackendContext::projectSaveFinished);
  QSignalSpy loaded(project, &ProjectService::loadFinished);
  QVERIFY(session.editor->addPrimitiveToPlate(0, {}, true));
  QVERIFY(backend_->topbarSaveProjectAs(a));
  QVERIFY(saved.wait(30000));
  QVERIFY(saved.takeFirst().first().toBool());
  const auto bytes = [](const QString &path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray{};
  };
  const auto originalA = bytes(a);
  const auto originalB = bytes(b);
  QVERIFY(!originalA.isEmpty() && !originalB.isEmpty());
  QList<OWzx::AppToolResult> results;
  const auto collect = [&](auto result) { results.append(result); };
  // In the same turn as the edit, before the dirty comparison timer.
  backend_->setDirtyProjectChoice(2);
  QVERIFY(session.editor->addPrimitiveToPlate(3, {}, true));
  tools.executeAsync("open_project", {{"path", b}}, collect);
  QTRY_VERIFY(session.visible("projectGuardDialog"));
  QVERIFY(results.isEmpty() && !project->loading());
  tools.executeAsync("new_project", {}, collect);
  QCOMPARE(results.size(), 1);
  QVERIFY(!results.takeFirst().ok);
  QTest::keyClick(window, Qt::Key_Escape);
  QTRY_COMPARE(results.size(), 1);
  QVERIFY(!results.takeFirst().ok);
  QCOMPARE(session.project->currentProjectPath(), a);
  QVERIFY(session.project->isDirty() && session.editor->canUndo());
  QCOMPARE(project->modelCount(), 2);
  QVERIFY(loaded.isEmpty());

  for (const auto &args : {QJsonObject{{"path", b}}, QJsonObject{}}) {
    tools.executeAsync("save_project", args, collect);
    QTRY_VERIFY(session.visible("projectReplaceDialog"));
    QVERIFY(results.isEmpty() && !project->isSaving());
    QTest::keyClick(window, Qt::Key_S, Qt::ControlModifier);
    QVERIFY(!session.visible("saveProjectAsFileDialog"));
    QVERIFY(saved.isEmpty() && !project->isSaving());
    QTest::keyClick(window, Qt::Key_Escape);
    QTRY_COMPARE(results.size(), 1);
    QVERIFY(!results.takeFirst().ok);
    QCOMPARE(bytes(a), originalA);
    QCOMPARE(bytes(b), originalB);
  }
  tools.executeAsync("open_project", {{"path", b}}, collect);
  QVERIFY(session.click("guardProjectSaveButton"));
  QTRY_COMPARE_WITH_TIMEOUT(results.size(), 1, 30000);
  QVERIFY(results.takeFirst().ok);
  QCOMPARE(saved.size(), 1);
  QVERIFY(saved.first().first().toBool());
  QCOMPARE(loaded.size(), 1);
  QCOMPARE(session.project->currentProjectPath(), b);
  QCOMPARE(project->objectTriangleCount(0), second.objectTriangleCount(0));
  QVERIFY(!session.project->isDirty() && !session.editor->canUndo());
  QVERIFY(bytes(a) != originalA);
  QCOMPARE(bytes(b), originalB);

  QVERIFY(session.editor->addPrimitiveToPlate(0, {}, true));
  tools.executeAsync("save_project", {}, collect);
  QVERIFY(session.click("confirmProjectReplaceButton"));
  QTRY_COMPARE_WITH_TIMEOUT(results.size(), 1, 30000);
  QVERIFY(results.takeFirst().ok);
  QVERIFY(bytes(b) != originalB);
  QVERIFY(!session.project->isDirty());
  // Manual preset-discard preferences do not authorize a tool request.
  backend_->setPresetGuardChoice(2);
  session.edit("layer_height", 0.47);
  QVERIFY(backend_->presetsModified());
  tools.executeAsync("new_project", {}, collect);
  QVERIFY(session.click("guardProjectDiscardButton"));
  QTRY_VERIFY(session.visible("presetGuardDialog"));
  QVERIFY(results.isEmpty());
  QTest::keyClick(window, Qt::Key_Escape);
  QTRY_COMPARE(results.size(), 1);
  QVERIFY(!results.takeFirst().ok);
  QCOMPARE(session.project->currentProjectPath(), b);
  QCOMPARE(project->modelCount(), 2);
  QVERIFY(session.editor->canUndo() && session.project->isDirty());
  tools.executeAsync("new_project", {}, collect);
  QVERIFY(session.click("guardProjectDiscardButton"));
  QVERIFY(session.click("presetDiscardButton"));
  QTRY_COMPARE(results.size(), 1);
  QVERIFY(results.first().ok);
  QCOMPARE(project->modelCount(), 0);
  QVERIFY(session.project->currentProjectPath().isEmpty());
  QVERIFY(!session.editor->canUndo() && !session.editor->canRedo());
  QVERIFY2(errors.messages().isEmpty(), qPrintable(errors.messages().join(QStringLiteral(" | "))));
}

void QmlInteractiveUiTests::metadataProjectGuardOffersSaveAs()
{
  QQuickWindow *window = loadMainWindow();
  QVERIFY(window);
  const auto cleanup = qScopeGuard([&] { releaseMainWindow(window); });
  NewProjectSession session(backend_, window);
  QVERIFY(session.valid());
  QVERIFY(session.editor->addPrimitiveToPlate(0));
  const QString path = session.dir.filePath("legacy.json");
  QVERIFY(backend_->topbarExportModel(path));
  QFile file(path);
  QVERIFY(file.open(QIODevice::ReadOnly));
  const QByteArray original = file.readAll();
  file.close();
  backend_->topbarNewProject();
  QVERIFY(backend_->topbarOpenProject(path));
  QCOMPARE(session.project->currentProjectPath(), path);
  QVERIFY(!session.project->hasWritableProjectPath());
  QVERIFY(session.editor->addPrimitiveToPlate(0));
  const int count = session.editor->modelCount();
  QTRY_VERIFY(session.project->isDirty());
  QVERIFY(session.request());
  QVERIFY(session.click("guardProjectSaveButton"));
  QTRY_VERIFY_WITH_TIMEOUT(session.visible("saveProjectAsFileDialog"), 5000);
  auto *dialog = window->findChild<QObject *>("saveProjectAsFileDialog");
  QVERIFY(dialog);
  QVERIFY(QMetaObject::invokeMethod(dialog, "reject"));
  QTRY_VERIFY(!window->property("guardSaveInFlight").toBool());
  QVERIFY(session.project->isDirty());
  QCOMPARE(session.editor->modelCount(), count);
  QVERIFY(file.open(QIODevice::ReadOnly));
  QCOMPARE(file.readAll(), original);
}

void QmlInteractiveUiTests::newProjectPresetGuardFlow()
{
  QQuickWindow *window = loadMainWindow();
  QVERIFY(window);
  const auto cleanup = qScopeGuard([&] { releaseMainWindow(window); });
  NewProjectSession session(backend_, window);
  QVERIFY(session.valid());
  const auto print = QStringLiteral("print");
  const auto layer = QStringLiteral("layer_height");
  const auto walls = QStringLiteral("wall_loops");
  const auto originalWalls = session.config->effectiveTierValue(print, walls);
  const auto originalLayer = session.config->effectiveTierValue(print, layer);
  QVERIFY(originalWalls.isValid());
  session.edit(layer, 0.31);
  QVERIFY(session.config->isPrintPresetDirty());
  QVERIFY(session.request());
  QTRY_VERIFY_WITH_TIMEOUT(session.visible("presetGuardDialog"), 3000);
  QTest::keyClick(window, Qt::Key_Escape);
  QTRY_VERIFY_WITH_TIMEOUT(!session.visible("presetGuardDialog"), 3000);
  QCOMPARE(session.config->effectiveTierValue(print, layer).toDouble(), 0.31);
  QVERIFY(session.editor->addPrimitiveToPlate(0));
  QVERIFY(session.request());
  QVERIFY(session.click("guardProjectDiscardButton"));
  QVERIFY(session.click("presetDiscardButton"));
  QCOMPARE(session.config->effectiveTierValue(print, layer), originalLayer);
  QCOMPARE(session.editor->modelCount(), 0);

  // Save a real 3MF. Remembered project Save must abort on I/O failure,
  // preserving both the scene and the in-memory preset edits.
  const QString folder = session.dir.filePath(QStringLiteral("project"));
  const QString backup = folder + QStringLiteral("-saved");
  QVERIFY(QDir().mkpath(folder));
  const QString path = QDir(folder).filePath(QStringLiteral("guard.3mf"));
  session.edit(layer, 0.35);
  QVERIFY(session.editor->addPrimitiveToPlate(0));
  QSignalSpy saved(backend_, &BackendContext::projectSaveFinished);
  QVERIFY(backend_->topbarSaveProjectAs(path));
  QTRY_COMPARE_WITH_TIMEOUT(saved.size(), 1, 30000);
  QVERIFY(saved.takeFirst().first().toBool());
  QVERIFY(isNonEmptyFile(path));
  session.edit(layer, 0.36);
  QVERIFY(session.editor->addPrimitiveToPlate(0));
  const int objects = session.editor->modelCount();
  QVERIFY(QDir().rename(folder, backup));
  QFile blocker(folder);
  QVERIFY(blocker.open(QIODevice::WriteOnly));
  blocker.write("block");
  blocker.close();
  backend_->setDirtyProjectChoice(1);
  backend_->setPresetGuardChoice(2);
  QVERIFY(session.request());
  QTRY_VERIFY_WITH_TIMEOUT(!window->property("guardSaveInFlight").toBool(), 30000);
  QVERIFY(saved.isEmpty() || !saved.constFirst().first().toBool());
  QCOMPARE(session.editor->modelCount(), objects);
  QCOMPARE(session.config->effectiveTierValue(print, layer).toDouble(), 0.36);
  QVERIFY(session.project->isDirty());
  QVERIFY(!session.visible("presetGuardDialog"));
  QVERIFY(!session.visible("presetSaveAsDialog"));
  QVERIFY(blocker.remove());
  QVERIFY(QDir().rename(backup, folder));
  backend_->setDirtyProjectChoice(0);
  backend_->setPresetGuardChoice(0);
  saved.clear();

  // Successful project save disables another save of the same edits.
  QVERIFY(session.request());
  QVERIFY(session.click("guardProjectSaveButton"));
  QTRY_COMPARE_WITH_TIMEOUT(saved.size(), 1, 30000);
  QVERIFY(saved.takeFirst().first().toBool());
  QTRY_VERIFY_WITH_TIMEOUT(session.visible("presetGuardDialog"), 3000);
  QVERIFY(session.item("presetSaveButton"));
  QVERIFY(!session.item("presetSaveButton")->isEnabled());
  QTest::keyClick(window, Qt::Key_Escape);
  QTRY_VERIFY_WITH_TIMEOUT(!session.visible("presetGuardDialog"), 3000);
  QCOMPARE(session.editor->modelCount(), objects);
  QCOMPARE(session.config->effectiveTierValue(print, layer).toDouble(), 0.36);

  // Walk both visible dialogs. Naming Cancel preserves the selection and
  // both edits. Only the checked key may appear as a change on disk.
  session.edit(layer, 0.44);
  session.edit(walls, originalWalls.toInt() + 2);
  QVERIFY(session.editor->addPrimitiveToPlate(0));
  const int beforeNaming = session.editor->modelCount();
  QVERIFY(session.request());
  QVERIFY(session.click("guardProjectDiscardButton"));
  QVERIFY(session.click("presetChange-print-wall_loops"));
  QVERIFY(session.click("presetSaveButton"));
  QVERIFY(session.typeName("presetSaveAs-print", QStringLiteral("Cancelled preset")));
  QVERIFY(session.click("presetNamingCancel"));
  QTRY_VERIFY_WITH_TIMEOUT(session.visible("presetGuardDialog"), 3000);
  QCOMPARE(session.editor->modelCount(), beforeNaming);
  QCOMPARE(session.config->effectiveTierValue(print, walls).toInt(), originalWalls.toInt() + 2);
  QVERIFY(!session.presets->hasPreset(QStringLiteral("Cancelled preset")));
  QVERIFY(session.item("presetChange-print-wall_loops"));
  QVERIFY(!session.item("presetChange-print-wall_loops")->property("checked").toBool());
  QVERIFY(session.click("presetChange-print-wall_loops"));
  QVERIFY(session.item("presetChange-print-wall_loops")->property("checked").toBool());
  QVERIFY(session.click("presetChange-print-wall_loops"));
  QVERIFY(session.click("presetSaveButton"));
  QVERIFY(session.typeName("presetSaveAs-print", QStringLiteral("Bad/Name")));
  QVERIFY(session.click("presetNamingSave"));
  QVERIFY(session.visible("presetSaveAsDialog"));
  QCOMPARE(session.editor->modelCount(), beforeNaming);
  const auto target = QStringLiteral("Guard selected");
  QVERIFY(session.typeName("presetSaveAs-print", target));
  QVERIFY(session.click("presetNamingSave"));
  QTRY_VERIFY_WITH_TIMEOUT(!session.visible("presetSaveAsDialog"), 3000);
  QCOMPARE(session.config->currentPrintPreset(), target);
  QCOMPARE(session.presets->selectedPresetForCategory(PresetService::PrintCat), target);
  QCOMPARE(session.config->effectiveTierValue(print, layer).toDouble(), 0.44);
  QCOMPARE(session.config->effectiveTierValue(print, walls), originalWalls);
  QVERIFY(!session.config->isPrintPresetDirty());
  QCOMPARE(session.editor->modelCount(), 0);
  const QDir process(session.dir.filePath(QStringLiteral("process")));
  const auto files = process.entryList({QStringLiteral("*.json")}, QDir::Files);
  QCOMPARE(files.size(), 1);
  QFile file(process.filePath(files.constFirst()));
  QVERIFY(file.open(QIODevice::ReadOnly));
  const auto json = QJsonDocument::fromJson(file.readAll()).object();
  QCOMPARE(json.value(QStringLiteral("name")).toString(), target);
  QCOMPARE(json.value(layer).toDouble(), 0.44);
  QCOMPARE(json.value(walls).toInt(originalWalls.toInt()), originalWalls.toInt());
  QCOMPARE(session.presets->presetValue(target, walls),
           session.presets->presetValue(session.initialPrint, walls));
}
static std::unique_ptr<QObject> showCalibrationPage(QQmlEngine *engine,
                                                     CalibrationViewModel &vm,
                                                     QQuickWindow &win)
{
  win.resize(1100, 800);
  QQmlComponent component(engine);
  component.setData("import QtQuick\nimport OWzx\nCalibrationPage { anchors.fill: parent }",
                    QUrl(QStringLiteral("qrc:/qml/OWzx/pages/CalibrationHarness.qml")));
  std::unique_ptr<QObject> page(component.createWithInitialProperties(
      {{"calibrationVm", QVariant::fromValue<QObject *>(&vm)}}));
  if (!page) { qWarning() << component.errorString(); return {}; }
  qobject_cast<QQuickItem *>(page.get())->setParentItem(win.contentItem());
  win.show();
  if (!QTest::qWaitForWindowExposed(&win)) return {};
  return page;
}

void QmlInteractiveUiTests::toleranceShortcutImportsSliceableModel()
{
  const auto previous = backend_->currentPage();
  const auto cleanup = qScopeGuard([&] {
    backend_->topbarNewProject();
    backend_->requestSelectTab(previous);
  });
  backend_->topbarNewProject();
  backend_->requestSelectTab(backend_->tpCalibration());
  auto *vm = qobject_cast<CalibrationViewModel *>(backend_->calibrationViewModel());
  auto *editor = qobject_cast<EditorViewModel *>(backend_->editorViewModel());
  auto *slice = qobject_cast<SliceService *>(backend_->sliceService());
  auto *project = backend_->findChild<ProjectService *>();
  QVERIFY(vm && editor && slice && project);
  QVERIFY(vm->selectItemById(QStringLiteral("tolerance_test")));
  QmlScriptErrorCapture errors;
  QQuickWindow win;
  auto page = showCalibrationPage(engine_, *vm, win);
  QVERIFY(page);
  pumpWindow(&win);
  const auto generation = slice->sliceGeneration();
  QVERIFY(clickItemCenter(&win, namedVisualChild(win.contentItem(), "calibration_run")));
  QTRY_COMPARE(backend_->currentPage(), backend_->tp3DEditor());
  QCOMPARE(project->modelCount(), 1);
  QVERIFY(project->sourceFilePath().isEmpty());
  QCOMPARE(slice->sliceGeneration(), generation);
  QVERIFY2(editor->canRequestSlice(), qPrintable(editor->sliceReadinessReason()));
  QSignalSpy done(slice, &SliceService::sliceFinished);
  QSignalSpy failed(slice, &SliceService::sliceFailed);
  editor->requestSlice();
  QTRY_VERIFY_WITH_TIMEOUT(!done.isEmpty() || !failed.isEmpty(), 30000);
  QVERIFY2(failed.isEmpty(), qPrintable(slice->statusLabel()));
  QVERIFY(QFileInfo(slice->outputPath()).size() > 0);
  QVERIFY2(errors.messages().isEmpty(), qPrintable(errors.messages().join("; ")));
}

void QmlInteractiveUiTests::vfaTowerRequiresFlowConfirmation()
{
  const ScopedTestProfile profile;
  QVERIFY(profile.isValid());
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  PresetService presets;
  presets.setUserPresetDir(dir.path());
  const QString name = QStringLiteral("VFA test PLA");
  QVERIFY(presets.createCustomPreset(PresetService::FilamentCat, name,
      {{"filament_max_volumetric_speed", QVariantList{4.0}}, {"filament_type", QStringList{"PLA"}}}));
  ProjectService project;
  ConfigViewModel config(&presets, &project);
  config.setCurrentFilamentPreset(name);
  QCOMPARE(config.currentFilamentPreset(), name);
  SliceService slice(&project);
  CalibrationService service;
  service.setProjectService(&project);
  service.setSliceService(&slice);
  CalibrationViewModel vm(&service);
  vm.setConfigViewModel(&config);
  vm.setPresetService(&presets);
  QVERIFY(vm.selectItemById(QStringLiteral("vfa_tower")));
  QmlScriptErrorCapture errors;
  QQuickWindow win;
  auto page = showCalibrationPage(engine_, vm, win);
  QVERIFY(page);
  pumpWindow(&win);
  QVERIFY(clickItemCenter(&win, namedVisualChild(win.contentItem(), "calibration_run")));
  auto *start = page->findChild<QQuickItem *>("vfaStartButton");
  auto *adjust = page->findChild<QQuickItem *>("vfaAutoAdjust");
  auto *confirm = page->findChild<QObject *>("vfaConfirm");
  QVERIFY(start && adjust && confirm);
  QTRY_VERIFY(start->isVisible() && adjust->isVisible());
  pumpWindow(&win);
  if (!shotsDir_.isEmpty())
    QVERIFY(!grabRenderedFrame(&win, QStringLiteral("vfa.png")).isNull());
  QVERIFY(adjust->property("checked").toBool());
  QVERIFY(clickItemCenter(&win, adjust));
  QVERIFY(!vm.property("vfaAutoAdjust").toBool());
  QVERIFY(clickItemCenter(&win, start));
  QTRY_VERIFY(confirm->property("visible").toBool());
  QVERIFY(!project.loading() && !vm.isRunning());
  QVERIFY(QMetaObject::invokeMethod(confirm, "reject"));
  QTRY_VERIFY(!confirm->property("visible").toBool());
  vm.respondToVfa(true);
  QVERIFY(!project.loading() && !vm.isRunning());
  QCOMPARE(project.modelCount(), 0);
  QVERIFY(clickItemCenter(&win, adjust));
  QVERIFY(clickItemCenter(&win, start));
  QTRY_VERIFY(confirm->property("visible").toBool());
  QSignalSpy done(&service, &CalibrationService::calibrationFinished);
  QVERIFY(QMetaObject::invokeMethod(confirm, "accept"));
  QTRY_VERIFY_WITH_TIMEOUT(!done.isEmpty(), 30000);
  QVERIFY(done.first().first().toBool());
  QVERIFY(vm.calibrationResultSummary().contains("VFA"));
  QVERIFY(!vm.calibrationResultSummary().contains("200"));
  QCOMPARE(vm.calibEnd(), 200.0);
  QFile result(slice.outputPath());
  QVERIFY(result.open(QIODevice::ReadOnly));
  const auto code = result.readAll();
  const auto first = code.indexOf(";Z:");
  QVERIFY(first >= 0);
  const double height = code.mid(first + 3, code.indexOf('\n', first) - first - 3).toDouble();
  QVERIFY2(height > 0 && height < 0.2, qPrintable(QString::number(height)));
  QVERIFY(code.contains("; spiral_mode = 1"));
  QVERIFY2(errors.messages().isEmpty(), qPrintable(errors.messages().join(QStringLiteral("; "))));
}

static void enterCalibrationNumber(QQuickWindow *window, QQuickItem *field, const QString &text)
{
  field->forceActiveFocus();
  QTest::keyClick(window, Qt::Key_A, Qt::ControlModifier);
  for (QChar ch : text)
    QTest::keyClick(window, ch == ',' ? Qt::Key_Comma : ch == '.' ? Qt::Key_Period
                                                                  : Qt::Key(Qt::Key_0 + ch.digitValue()));
  QTest::keyClick(window, Qt::Key_Return);
}

void QmlInteractiveUiTests::towerDialogValidatesAndStarts_data()
{
  QTest::addColumn<QString>("mode");
  QTest::addColumn<QString>("tower");
  QTest::addColumn<double>("end");
  QTest::addColumn<int>("invalid");
  QTest::addColumn<double>("valid");
  QTest::newRow("temperature") << QStringLiteral("temp_tower") << QStringLiteral("temperature") << 190.0 << 180 << 200.0;
  QTest::newRow("volumetric") << QStringLiteral("max_volumetric_speed") << QStringLiteral("volume") << 20.0 << 0 << 6.15;
  QTest::newRow("retraction") << QStringLiteral("retraction_tune") << QStringLiteral("retraction") << 2.0 << 2 << 1.0;
  QTest::newRow("pa") << QStringLiteral("pa_tower") << QStringLiteral("pa") << 0.1 << 1 << 0.01;
  QTest::newRow("paLine") << QStringLiteral("flow_dynamics") << QStringLiteral("paLine") << 0.1 << 1 << 0.01;
  QTest::newRow("paPattern") << QStringLiteral("pa_pattern") << QStringLiteral("paPattern") << 0.08 << 1 << 0.01;
}

void QmlInteractiveUiTests::towerDialogValidatesAndStarts()
{
  QFETCH(QString, mode);
  QFETCH(QString, tower);
  QFETCH(double, end);
  QFETCH(int, invalid);
  QFETCH(double, valid);
  const bool temperature = tower == QStringLiteral("temperature");
  const bool paLine = mode == "flow_dynamics";
  const bool paPattern = mode == "pa_pattern";
  const ScopedTestProfile profile;
  QVERIFY(profile.isValid());
  ProjectService project;
  SliceService slice(&project);
  CalibrationService service;
  service.setProjectService(&project);
  service.setSliceService(&slice);
  CalibrationViewModel vm(&service);
  QVERIFY(vm.selectItemById(mode));
  QCOMPARE(vm.calibEnd(), end);
  // A stale unchecked setting must not disable the pattern's mandatory labels.
  if (paPattern)
    QVERIFY(vm.setCalibParam("print_numbers", false));
  QmlScriptErrorCapture errors;
  QQuickWindow win;
  auto page = showCalibrationPage(engine_, vm, win);
  QVERIFY(page);
  pumpWindow(&win);
  QVERIFY(clickItemCenter(&win, namedVisualChild(win.contentItem(), "calibration_run")));
  auto *start = page->findChild<QQuickItem *>(tower + QStringLiteral("StartButton"));
  auto *scale = page->findChild<QQuickItem *>("temperatureNozzleScale");
  auto *numbers = page->findChild<QQuickItem *>("paPrintNumbers");
  QVERIFY(start && scale && numbers);
  QTRY_VERIFY_WITH_TIMEOUT(start->isVisible() && scale->isVisible() == temperature, 2000);
  pumpWindow(&win);
  QCOMPARE(numbers->isVisible(), paLine || paPattern);
  if (paLine || paPattern) {
    QVERIFY(numbers->property("checked").toBool());
    QCOMPARE(numbers->isEnabled(), paLine);
    if (paLine) {
      QVERIFY(clickItemCenter(&win, numbers));
      QTRY_VERIFY(!vm.calibParam("print_numbers").toBool());
      QVERIFY(!numbers->property("checked").toBool());
    }
  }
  if (!shotsDir_.isEmpty())
    QVERIFY(!grabRenderedFrame(&win, tower + QStringLiteral(".png")).isNull());
  if (temperature) {
    QVERIFY(scale->property("checked").toBool());
    QVERIFY(clickItemCenter(&win, scale));
    QTRY_VERIFY(!vm.calibParam("nozzle_based_resize").toBool());
  }
  auto *field = page->findChild<QQuickItem *>("calibrationRangeStart");
  QVERIFY(field);
  const QLocale locale(tower == "volume" ? "de_DE" : "en_US");
  QVERIFY(field->setProperty("numberLocale", locale));
  enterCalibrationNumber(&win, field, QString::number(invalid));
  QTRY_COMPARE(vm.calibStart(), double(invalid));
  QVERIFY(!start->isEnabled());
  QVERIFY(!project.loading());
  if (tower == "volume") {
    field->setProperty("text", QStringLiteral("6.150"));
    QTRY_VERIFY(!start->isEnabled());
  }
  enterCalibrationNumber(&win, field, locale.toString(valid, 'f', temperature ? 0 : 2));
  QTRY_COMPARE(vm.calibStart(), valid);
  QTRY_VERIFY(start->isEnabled());
  if (paLine || paPattern) {
    auto *step = page->findChild<QQuickItem *>("calibrationRangeStep");
    QVERIFY(step && step->isVisible());
    QVERIFY(step->setProperty("numberLocale", locale));
    enterCalibrationNumber(&win, step, QStringLiteral("0.0005"));
    QTRY_COMPARE(vm.calibStep(), 0.0005);
    QTRY_VERIFY(!start->isEnabled());
    QVERIFY(!project.loading() && !slice.slicing());
    enterCalibrationNumber(&win, step, QStringLiteral("0.005"));
    QTRY_COMPARE(vm.calibStep(), 0.005);
    QTRY_VERIFY(start->isEnabled());
  }
  if (paPattern) {
    auto *speeds = page->findChild<QQuickItem *>("paSpeeds");
    auto *accels = page->findChild<QQuickItem *>("paAccelerations");
    QVERIFY(speeds && speeds->isVisible() && accels && accels->isVisible());
    enterCalibrationNumber(&win, speeds, "60,,80");
    QTRY_VERIFY(!start->isEnabled());
    enterCalibrationNumber(&win, speeds, "60,80");
    QTRY_COMPARE(vm.calibParam("speeds").toString(), QStringLiteral("60,80"));
    enterCalibrationNumber(&win, accels, "80");
    QTRY_VERIFY(!start->isEnabled());
    enterCalibrationNumber(&win, accels, "1100");
    QTRY_VERIFY(start->isEnabled());
    // 859ed862 acceptance gap: text delivered without textEdited (macOS AX
    // value writes, IME-only commits) never reached the catalog while the
    // visible field kept the edit. The fields must also commit on
    // editingFinished: programmatic text + Return lands in the service.
    speeds->setProperty("text", QStringLiteral("13,37,61,97"));
    speeds->forceActiveFocus();
    QTest::keyClick(&win, Qt::Key_Return);
    QTRY_COMPARE(vm.calibParam("speeds").toString(), QStringLiteral("13,37,61,97"));
    accels->setProperty("text", QStringLiteral("500,1000"));
    accels->forceActiveFocus();
    QTest::keyClick(&win, Qt::Key_Return);
    QTRY_COMPARE(vm.calibParam("accelerations").toString(), QStringLiteral("500,1000"));
    QTRY_VERIFY(start->isEnabled());
    // Finish focus-out on the valid text before simulating a silent edit.
    // On Windows a button press can otherwise commit the field first and
    // disable the button before the release ever reaches onClicked.
    start->forceActiveFocus();
    QTRY_VERIFY(start->hasActiveFocus());
    // The start click flushes the visible text itself: this invalid edit is
    // never committed by any signal, yet the VM must refuse the combination
    // and no run may start.
    speeds->setProperty("text", QStringLiteral("25,75"));
    accels->setProperty("text", QStringLiteral("60"));
    QCOMPARE(vm.calibParam("accelerations").toString(), QStringLiteral("500,1000"));
    QVERIFY(start->isEnabled());
    QSignalSpy rejected(&vm, &CalibrationViewModel::calibrationStartRejected);
    QVERIFY(clickItemCenter(&win, start));
    QTRY_COMPARE(rejected.count(), 1);
    QCOMPARE(vm.calibParam("speeds").toString(), QStringLiteral("25,75"));
    QCOMPARE(vm.calibParam("accelerations").toString(), QStringLiteral("60"));
    QVERIFY(!vm.isRunning());
    // The refused start re-ran reloadParams against the flushed catalog: the
    // field shows the rejected "60" and start stays disabled until the edit
    // is committed again. Restore the original final-slice parameters.
    accels->setProperty("text", QStringLiteral("1100"));
    accels->forceActiveFocus();
    QTest::keyClick(&win, Qt::Key_Return);
    QTRY_VERIFY(start->isEnabled());
    speeds->setProperty("text", QStringLiteral("60,80"));
    speeds->forceActiveFocus();
    QTest::keyClick(&win, Qt::Key_Return);
    QTRY_COMPARE(vm.calibParam("speeds").toString(), QStringLiteral("60,80"));
  }
  QSignalSpy done(&service, &CalibrationService::calibrationFinished);
  QVERIFY(clickItemCenter(&win, start));
  QTRY_VERIFY_WITH_TIMEOUT(!done.isEmpty(), 30000);
  QVERIFY(done.first().first().toBool());
  const auto summary = vm.calibrationResultSummary();
  if (paLine || paPattern)
    QCOMPARE(vm.calibParam("print_numbers").toBool(), paPattern);
  if (tower == "pa" || paLine || paPattern) {
    auto *confirm = page->findChild<QQuickItem *>("calibration_confirmK");
    auto *save = page->findChild<QQuickItem *>("calibration_saveHistory");
    QVERIFY(confirm && save);
    QTRY_VERIFY(confirm->isVisible() && confirm->isEnabled());
    QVERIFY(!save->isEnabled());
    QVERIFY(clickItemCenter(&win, confirm));
    QTRY_VERIFY(vm.calibrationResultSavable() && save->isEnabled());
    auto *enable = page->findChild<QQuickItem *>("calibration_enableSavedPa");
    QVERIFY(enable && enable->isVisible());
    QVERIFY(!enable->property("checked").toBool());
    QVERIFY(clickItemCenter(&win, enable));
    QVERIFY(enable->property("checked").toBool());
    if (!shotsDir_.isEmpty())
      QVERIFY(!grabRenderedFrame(&win, tower + QStringLiteral("-confirmed.png")).isNull());
    QVERIFY(vm.calibrationResultSummary().contains("K ="));
    service.addHistoryEntry(service.calibTypeName(vm.selectedIndex()), "Other filament",
                            vm.currentKValue(), 0.4f, QDateTime::currentDateTime().toString(Qt::ISODate));
    vm.loadHistoryEntry(0);
    QVERIFY(vm.calibrationResultSavable());
    QVERIFY(enable->isVisible());
    QVERIFY(!enable->property("checked").toBool());
    if (paLine) {
      QVERIFY(vm.addManualHistoryEntry("Precise", "Other filament", 0.4f, 0.0014f));
      auto *history = page->findChild<QObject *>("calibrationHistoryDialog");
      QVERIFY(history && QMetaObject::invokeMethod(history, "open"));
      QTRY_VERIFY(history->property("opened").toBool());
      QVERIFY(QMetaObject::invokeMethod(history, "openEditDialog", Q_ARG(QVariant, QVariant(0))));
      auto *field = history->findChild<QQuickItem *>("historyEditK");
      auto *saveEdit = history->findChild<QQuickItem *>("historyEditSave");
      QVERIFY(field && saveEdit);
      QTRY_VERIFY(field->isVisible() && saveEdit->isVisible());
      auto *name = history->findChild<QQuickItem *>("historyEditName");
      QVERIFY(name && name->setProperty("text", "Renamed"));
      QCOMPARE(field->property("text").toString(), QStringLiteral("0.0014"));
      QVERIFY(clickItemCenter(&win, saveEdit));
      QTRY_VERIFY(!field->isVisible());
      QCOMPARE(vm.historyName(0), QStringLiteral("Renamed"));
      QCOMPARE(vm.historyKValue(0), 0.0014f);
      QVERIFY(QMetaObject::invokeMethod(history, "openEditDialog", Q_ARG(QVariant, QVariant(0))));
      QTRY_VERIFY(field->isVisible() && saveEdit->isVisible());
      const auto before = vm.historyKValue(0);
      field->setProperty("text", "0.123oops");
      QVERIFY(clickItemCenter(&win, saveEdit));
      QCOMPARE(vm.historyKValue(0), before);
      QVERIFY(field->isVisible());
      field->setProperty("text", "0,123");
      QVERIFY(clickItemCenter(&win, saveEdit));
      QTRY_COMPARE(vm.historyKValue(0), 0.123f);
      QTRY_VERIFY(!field->isVisible());
    }
  }
  else
    QVERIFY2(!summary.contains("K =") && summary.contains(QString::number(valid))
             && summary.contains(QString::number(end)), qPrintable(summary));
  QVERIFY2(errors.messages().isEmpty(), qPrintable(errors.messages().join(QStringLiteral("; "))));
}

void QmlInteractiveUiTests::flowRateResultControlsDriveFinePassAndSave()
{
  const ScopedTestProfile profile;
  QVERIFY(profile.isValid());
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  PresetService presets;
  presets.setUserPresetDir(dir.path());
  const QString name = QStringLiteral("Window flow PLA");
  QVERIFY(presets.createCustomPreset(PresetService::FilamentCat, name,
      {{"filament_flow_ratio", 0.97}, {"nozzle_temperature", 225}}));
  ProjectService project;
  ConfigViewModel config(&presets, &project);
  SliceService slice(&project);
  CalibrationService service;
  service.setProjectService(&project);
  service.setSliceService(&slice);
  CalibrationViewModel vm(&service);
  vm.setConfigViewModel(&config);
  vm.setPresetService(&presets);
  QVERIFY(vm.selectItemById(QStringLiteral("flow_rate")));
  vm.setSelectedFilamentPreset(name);

  QmlScriptErrorCapture errors;
  QQuickWindow win;
  auto page = showCalibrationPage(engine_, vm, win);
  QVERIFY(page);
  auto click = [&](const QString &id) {
    auto *item = page->findChild<QQuickItem *>(QStringLiteral("calibration_") + id);
    if (!item || !item->isVisible() || !item->isEnabled()) return false;
    const auto point = item->mapToScene(item->boundingRect().center()).toPoint();
    if (!win.contentItem()->boundingRect().contains(point)) return false;
    QTest::mouseClick(&win, Qt::LeftButton, Qt::NoModifier, point);
    return true;
  };
  QSignalSpy done(&service, &CalibrationService::calibrationFinished);
  pumpWindow(&win);
  QVERIFY(click(QStringLiteral("run")));
  QTRY_VERIFY_WITH_TIMEOUT(vm.isRunning() || !done.isEmpty(), 1500);
  for (int pass : {1, 2}) {
    QTRY_VERIFY_WITH_TIMEOUT(!done.isEmpty(), 30000);
    QVERIFY(done.takeFirst().first().toBool());
    pumpWindow(&win);
    QCOMPARE(vm.currentStepId(), pass == 1 ? QStringLiteral("coarse_save") : QStringLiteral("fine_save"));
    QCOMPARE(vm.stepState(5), pass == 1 ? 0 : 2);
    auto *run = page->findChild<QQuickItem *>(QStringLiteral("calibration_run"));
    QVERIFY(run && run->width() >= run->implicitWidth());
    if (!shotsDir_.isEmpty())
      QVERIFY(!grabRenderedFrame(&win, QStringLiteral("flow-%1.png").arg(pass)).isNull());
    auto *input = page->findChild<QQuickItem *>(QStringLiteral("calibration_primaryValue"));
    QVERIFY(input && input->isVisible());
    QCOMPARE(input->property("value").toInt(), 969 + pass);
    if (pass == 1) {
      QVERIFY(input->setProperty("locale", QLocale("de_DE")));
      auto *edit = findFirstByClassName(input, "QQuickTextInput");
      QVERIFY(edit);
      enterCalibrationNumber(&win, edit, "0,965");
      QTRY_COMPARE(vm.currentFlowRate(), 0.965f);
      enterCalibrationNumber(&win, edit, "0,970");
      QTRY_COMPARE(vm.currentFlowRate(), 0.970f);
    }
    QVERIFY(click(QStringLiteral("increment")));
    QTRY_COMPARE(vm.currentFlowRate(), (970 + pass) / 1000.0f);
    QCOMPARE(presets.presetValue(name, "filament_flow_ratio").toFloat(), 0.97f);
    if (pass == 1)
      QVERIFY(click(QStringLiteral("run")));
    else
      QVERIFY(click(QStringLiteral("savePreset")));
  }
  QTRY_COMPARE(presets.presetValue(name, "filament_flow_ratio").toFloat(), 0.972f);
  QVERIFY2(errors.messages().isEmpty(), qPrintable(errors.messages().join(QStringLiteral("; "))));
}

// W1: the calibration save step writes the edited printer preset and, for a
// read-only target, the Save-as entry opens the printer-tier
// SavePresetDialog (upstream wizard save flow routed through the standard
// preset save path).
void QmlInteractiveUiTests::calibrationPrinterWriteBackOpensSaveAsDialog()
{
  // Scratch identity so the app config's current printer preset is the
  // read-only builtin and the user preset tree starts clean.
  const ScopedTestProfile profile;
  QVERIFY(profile.isValid());

  QObject *cfgVm = backend_->property("configViewModel").value<QObject *>();
  QVERIFY(cfgVm != nullptr);

  // Local calibration stack: no SliceService injected, so the sweep rides
  // the service's mock timer and completes like the viewmodel tests. The
  // write-back goes through the app's ConfigViewModel (builtin printer
  // preset = read-only Save-as branch).
  PresetService presets;
  CalibrationService calib;
  CalibrationViewModel calibrationVm(&calib);
  calibrationVm.setPresetService(&presets);
  calibrationVm.setConfigViewModel(qobject_cast<ConfigViewModel *>(cfgVm));

  const char *harness = R"QML(
    import QtQuick
    import OWzx
    Item {
        id: root
        required property QtObject calibrationVm
        width: 1100; height: 800
        CalibrationPage { anchors.fill: parent; calibrationVm: root.calibrationVm }
    }
  )QML";

  QQmlComponent comp(engine_);
  comp.setData(QByteArray(harness),
               QUrl(QStringLiteral("qrc:/qml/OWzx/pages/CalibrationSaveAsHarness.qml")));
  QVERIFY2(!comp.isError(), qPrintable(comp.errorString()));
  QQuickWindow window;
  auto *win = &window;
  win->resize(1100, 800);
  std::unique_ptr<QObject> obj(comp.createWithInitialProperties(
      QVariantMap{{"calibrationVm", QVariant::fromValue<QObject *>(&calibrationVm)}}));
  QVERIFY2(obj, qPrintable(comp.errorString()));
  QQuickItem *page = qobject_cast<QQuickItem *>(obj.get());
  QVERIFY(page != nullptr);
  page->setParentItem(win->contentItem());
  obj->setParent(win);
  obj.release();
  win->show();
  QTest::qWaitForWindowExposed(win);
  pumpWindow(win);

  // Cornering sweep through the VM: the mock timer completes and the save
  // step becomes ready (the readings validate against the snapshot taken
  // at start).
  QVERIFY(calibrationVm.selectItemById(QStringLiteral("cornering")));
  calibrationVm.startCalibration();
  const QDeadlineTimer deadline(15000);
  while (calibrationVm.isRunning() && !deadline.hasExpired())
  {
    QTest::qWait(50);
    QCoreApplication::processEvents();
  }
  QVERIFY(!calibrationVm.isRunning());
  QVERIFY(calibrationVm.hasCalibrationResult());
  QVERIFY(calibrationVm.printerResultReady());

  pumpWindow(win);
  auto *result = namedVisualChild(page, QStringLiteral("calibration_printerResult_result_cornering"));
  QVERIFY(result && result->isVisible());
  auto *field = findFirstByClassName(result, "QQuickTextInput");
  QVERIFY(field);
  QVERIFY(result->setProperty("numberLocale", QLocale("de_DE")));
  enterCalibrationNumber(win, field, "12,5");
  QTRY_COMPARE(calibrationVm.printerResultValue(QStringLiteral("result_cornering")), 12.5);
  const QVariantMap applied = calibrationVm.applyPrinterResultToPreset();
  QVERIFY2(applied.value(QStringLiteral("ok")).toBool(),
           qPrintable(applied.value(QStringLiteral("message")).toString()));
  QVERIFY(calibrationVm.printerResultApplied());
  QVERIFY(cfgVm->property("isPrinterPresetDirty").toBool());

  // The Save-as button shows for a read-only target; a real click opens the
  // printer-tier SavePresetDialog.
  bool clicked = false;
  const std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
    const QMetaObject *mo = item->metaObject();
    if (!clicked && mo && mo->className()
        && std::strstr(mo->className(), "CxButton") != nullptr
        && item->isVisible()
        && item->property("text").toString() == QStringLiteral("另存为…"))
    {
      const QPointF c = item->mapToScene(QPointF(item->width() * 0.5, item->height() * 0.5));
      QTest::mouseClick(win, Qt::LeftButton, Qt::NoModifier, c.toPoint());
      QCoreApplication::processEvents();
      QTest::qWait(60);
      clicked = true;
      return;
    }
    for (QQuickItem *child : item->childItems())
      walk(child);
  };
  walk(page);
  QVERIFY2(clicked, "the Save-as entry must render for a read-only printer preset");

  QObject *saveAsDialog = nullptr;
  const QList<QObject *> allObjects = win->findChildren<QObject *>();
  for (QObject *candidate : allObjects)
  {
    const QMetaObject *mo = candidate->metaObject();
    if (mo && mo->className() && std::strstr(mo->className(), "SavePresetDialog") != nullptr)
    {
      saveAsDialog = candidate;
      break;
    }
  }
  QVERIFY2(saveAsDialog != nullptr, "the printer-tier SavePresetDialog must open");
  QTRY_VERIFY_WITH_TIMEOUT(saveAsDialog->property("visible").toBool(), 2000);
  // The dirty indicator survives until the dialog completes the save.
  QVERIFY(cfgVm->property("isPrinterPresetDirty").toBool());

  // Leave the shared config viewmodel as we found it: the write-back edits
  // and the tier switch must not leak into later slots of this process.
  bool reverted = false;
  QVERIFY(QMetaObject::invokeMethod(cfgVm, "requestCancelPendingChanges"));
  QVERIFY(QMetaObject::invokeMethod(cfgVm, "revertPresetForTier",
                                    Q_RETURN_ARG(bool, reverted),
                                    Q_ARG(QString, QStringLiteral("printer"))));
  QVERIFY(reverted);
  QVERIFY(QMetaObject::invokeMethod(cfgVm, "setActivePresetTier",
                                    Q_ARG(QString, QStringLiteral("print"))));
  QTRY_VERIFY_WITH_TIMEOUT(!cfgVm->property("isPrinterPresetDirty").toBool(), 2000);

  win->hide();

}

// W2: the topbar calibration menu reaches the cornering and input-shaping
// entries (upstream MainWindow.cpp:3712-3729 Cornering entry + the Input
// Shaping submenu, rendered flat here).
void QmlInteractiveUiTests::topbarCalibrationMenuReachesCorneringAndInputShaping()
{
  QQuickWindow *win = loadMainWindow();
  QVERIFY(win != nullptr);
  QQuickItem *calibButton = nullptr;
  const std::function<void(QQuickItem *)> find = [&](QQuickItem *item) {
    if (item->objectName() == QStringLiteral("topbarCalibrationButton"))
      calibButton = item;
    for (QQuickItem *child : item->childItems())
      find(child);
  };
  find(win->contentItem());
  QVERIFY2(calibButton != nullptr && calibButton->isVisible(),
           "the topbar calibration button must render");
  const QPointF c = calibButton->mapToScene(QPointF(calibButton->width() * 0.5,
                                                    calibButton->height() * 0.5));
  QTest::mouseClick(win, Qt::LeftButton, Qt::NoModifier, c.toPoint());
  QCoreApplication::processEvents();
  QTest::qWait(60);

  QObject *popup = win->findChild<QObject *>(QStringLiteral("calibMenuPopup"));
  QVERIFY2(popup != nullptr, "the calibration popup must be instantiated");
  QTRY_VERIFY_WITH_TIMEOUT(popup->property("visible").toBool(), 2000);

  // Click the flat Input Shaping Frequency row (its Item hosts the label
  // Text; the row itself handles the mouse). CxPopup is a Popup wrapper --
  // the rows live in its contentItem.
  QQuickItem *popupItem = popup->property("contentItem").value<QQuickItem *>();
  QVERIFY2(popupItem != nullptr, "the calibration popup must host a content item");
  QQuickItem *freqRow = nullptr;
  QQuickItem *corneringRow = nullptr;
  QList<QQuickItem *> all;
  const std::function<void(QQuickItem *)> collect = [&](QQuickItem *item) {
    all.append(item);
    for (QQuickItem *child : item->childItems())
      collect(child);
  };
  collect(popupItem);
  for (QQuickItem *item : all)
  {
    const QString text = item->property("label").toString();
    if (text.contains(QStringLiteral("输入整形频率")))
      freqRow = item;
    if (text.contains(QStringLiteral("转角")))
      corneringRow = item;
  }
  QVERIFY2(corneringRow != nullptr && corneringRow->isVisible(),
           "the cornering row must be listed and enabled");
  QVERIFY2(freqRow != nullptr && freqRow->isVisible(),
           "the input shaping frequency row must be listed");
  QVERIFY(freqRow->property("enabledRow").toBool());

  const QPointF rowC = freqRow->mapToScene(QPointF(freqRow->width() * 0.5, freqRow->height() * 0.5));
  QTest::mouseClick(win, Qt::LeftButton, Qt::NoModifier, rowC.toPoint());
  QCoreApplication::processEvents();
  QTest::qWait(60);

  QObject *calibrationVm = backend_->property("calibrationViewModel").value<QObject *>();
  QVERIFY(calibrationVm != nullptr);
  QTRY_VERIFY_WITH_TIMEOUT(
      calibrationVm->property("selectedTitle").toString()
          == CalibrationService::tr("Input Shaping Frequency"),
      2000);
  // The cornering entry reaches its mode too.
  QVERIFY(QMetaObject::invokeMethod(calibrationVm, "selectItemById",
                                    Q_ARG(QString, QStringLiteral("cornering"))));
  QTRY_VERIFY_WITH_TIMEOUT(
      calibrationVm->property("selectedTitle").toString()
          == CalibrationService::tr("Cornering"),
      2000);

  releaseMainWindow(win);
}

// WP10 (plan 5.2 section 3.5 D7): the PrintHostDialog Refresh button drives
// the core provider (Backend.refreshPrintHostPrinters) -- a success
// populates the port combo with the normalized roster (leading ""), and a
// provider failure surfaces the error while keeping the existing
// candidates.
void QmlInteractiveUiTests::printHostRefreshUsesCoreProvider()
{
  const char *harness = R"QML(
    import QtQuick
    import OWzx
    Item {
        id: root
        width: 560; height: 720
        PrintHostDialog { id: dialog; anchors.centerIn: parent }
        Component.onCompleted: dialog.open()
    }
  )QML";

  QQmlComponent comp(engine_);
  comp.setData(QByteArray(harness),
               QUrl(QStringLiteral("qrc:/qml/OWzx/dialogs/PrintHostRefreshHarness.qml")));
  QVERIFY2(!comp.isError(), qPrintable(comp.errorString()));
  QQuickWindow *win = new QQuickWindow;
  win->resize(560, 720);
  std::unique_ptr<QObject> obj(comp.create());
  QVERIFY2(obj, qPrintable(comp.errorString()));
  QQuickItem *page = qobject_cast<QQuickItem *>(obj.get());
  QVERIFY(page != nullptr);
  page->setParentItem(win->contentItem());
  obj->setParent(win);
  obj.release();
  win->show();
  QTest::qWaitForWindowExposed(win);
  pumpWindow(win);

  QObject *dialog = page->findChild<QObject *>(QStringLiteral("printHostDialogHarness"));
  QVERIFY2(dialog != nullptr, "PrintHostDialog must be instantiated");
  // Repetier (upstream PrintHostType order index 7, "repetier" in the core
  // capability table) is a multi-printer host: only that branch shows the
  // printhost_port row (upstream :637 / showPortRow = caps.multiPrinter).
  QVERIFY(dialog->setProperty("hostTypeIndex", 7));
  QCoreApplication::processEvents();
  QTest::qWait(60);

  QObject *cfgVm = backend_->property("configViewModel").value<QObject *>();
  QVERIFY(cfgVm != nullptr);
  auto *backend = qobject_cast<BackendContext *>(backend_);
  QVERIFY(backend != nullptr);
  QSignalSpy refreshedSpy(backend, &BackendContext::printHostPrintersRefreshed);
  QVERIFY(refreshedSpy.isValid());

  // The combo starts with only the "" entry (Choice::set_values seed).
  // The dialog's visual tree lives under the window content (popup
  // overlay), so the walk starts there; the port combo is the last
  // CxComboBox of the dialog (host type / url / api key / user / password /
  // port order).
  QQuickItem *combo = nullptr;
  const std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
    if (item->metaObject() && item->metaObject()->className()
        && std::strstr(item->metaObject()->className(), "CxComboBox") != nullptr)
      combo = item;  // keep the LAST one
    for (QQuickItem *child : item->childItems())
      walk(child);
  };
  walk(win->contentItem());
  QVERIFY2(combo != nullptr, "the port combo must render");
  QVERIFY2(combo->isVisible(), "the port combo must be visible on a multi-host type");
  QCOMPARE(combo->property("count").toInt(), 1);

  // Success provider: {"a", "b"} -> {"", "a", "b"} and the combo enables.
  backend->setPrintHostPrinterListProvider(
      [](const PrintHostPrinterList::PrintHostPrinterQuery &, QString *error) {
        if (error)
          error->clear();
        return QStringList{QStringLiteral("a"), QStringLiteral("b")};
      });
  QQuickItem *refreshButton = nullptr;
  const std::function<void(QQuickItem *)> findRefresh = [&](QQuickItem *item) {
    if (refreshButton)
      return;
    if (item->metaObject() && item->metaObject()->className()
        && std::strstr(item->metaObject()->className(), "CxButton") != nullptr
        && item->isVisible()
        && item->property("text").toString().contains(QStringLiteral("刷新")))
    {
      refreshButton = item;
      return;
    }
    for (QQuickItem *child : item->childItems())
      findRefresh(child);
  };
  findRefresh(win->contentItem());
  QVERIFY2(refreshButton != nullptr && refreshButton->isVisible(),
           "the Refresh button must render on a multi-host type");
  {
    // Surface any QML TypeError from the click handler directly.
    QmlScriptErrorCapture scriptErrors;
    QMetaObject::invokeMethod(refreshButton, "clicked");
    QCoreApplication::processEvents();
    QTest::qWait(60);
    QVERIFY2(scriptErrors.messages().isEmpty(),
             qPrintable(QStringLiteral("refresh handler QML errors: %1")
                            .arg(scriptErrors.messages().join(QStringLiteral("; ")))));
  }
  QTRY_VERIFY_WITH_TIMEOUT(refreshedSpy.count() >= 1, 2000);
  QCOMPARE(refreshedSpy.first().at(0).toStringList(),
           (QStringList{QString(), QStringLiteral("a"), QStringLiteral("b")}));
  QTRY_VERIFY_WITH_TIMEOUT(combo->property("count").toInt() == 3, 2000);
  QCOMPARE(combo->property("enabled").toBool(), true);

  // Failure provider: the error surfaces (popup) and the combo model keeps
  // its previous candidates.
  refreshedSpy.clear();
  backend->setPrintHostPrinterListProvider(
      [](const PrintHostPrinterList::PrintHostPrinterQuery &, QString *error) {
        if (error)
          *error = QStringLiteral("Connection to printers connected via the print host failed.");
        return QStringList();
      });
  QMetaObject::invokeMethod(refreshButton, "clicked");
  // After clear(), the failure refresh is the only expected entry.
  QTRY_VERIFY_WITH_TIMEOUT(refreshedSpy.count() >= 1, 2000);
  QCOMPARE(refreshedSpy.at(refreshedSpy.count() - 1).at(0).toStringList(), QStringList());
  QVERIFY(!refreshedSpy.first().at(1).toString().isEmpty());
  QCoreApplication::processEvents();
  QTest::qWait(60);
  QCOMPARE(combo->property("count").toInt(), 3);

  // Restore the default roster mock for later slots.
  backend->setPrintHostPrinterListProvider({});

  win->hide();
  win->deleteLater();
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

// 5.2 Print Host batch A (upstream PhysicalPrinterDialog binds the option
// group straight onto the edited printer preset): opening PrintHostDialog
// hydrates the nine print-host keys from the current printer preset
// (configVm.currentPrinterHostConfig), the core capability table drives the
// row visibility (Repetier shows the port row), and OK persists the edited
// keys through configVm.savePrinterHostConfig so a reopen hydrates them back
// identically.
void QmlInteractiveUiTests::printHostDialogHydratesAndPersistsPresetConfig()
{
  const char *harness = R"QML(
    import QtQuick
    import OWzx
    Item {
        id: root
        width: 560; height: 720
        PrintHostDialog { id: dialog; anchors.centerIn: parent }
    }
  )QML";

  auto *presetSvc = qobject_cast<PresetService *>(backend_->presetService());
  QVERIFY(presetSvc != nullptr);
  // A scratch user preset dir keeps the app preset library untouched.
  const QString savedPresetDir = presetSvc->userPresetDir();
  const QString scratchDir = QDir(tempDir_->path()).filePath(QStringLiteral("printhost presets"));
  QVERIFY(QDir().mkpath(scratchDir));
  presetSvc->setUserPresetDir(scratchDir);
  QObject *configVm = backend_->property("configViewModel").value<QObject *>();
  QVERIFY(configVm != nullptr);
  const QString originalPreset = configVm->property("currentPrinterPreset").toString();

  // Seed a user printer preset carrying an OctoPrint host config (a
  // non-multi host: the port row starts hidden).
  const QVariantMap octoValues{
      {QStringLiteral("host_type"), QStringLiteral("octoprint")},
      {QStringLiteral("print_host"), QStringLiteral("http://192.168.0.30")},
      {QStringLiteral("print_host_webui"), QStringLiteral("http://192.168.0.30/")},
      {QStringLiteral("printhost_authorization_type"), 0},
      {QStringLiteral("printhost_apikey"), QStringLiteral("seed-key-1")},
      {QStringLiteral("printhost_cafile"), QStringLiteral("")},
      {QStringLiteral("printhost_user"), QStringLiteral("")},
      {QStringLiteral("printhost_password"), QStringLiteral("")},
      {QStringLiteral("printhost_port"), QStringLiteral("")},
  };
  bool saved = false;
  QVERIFY(QMetaObject::invokeMethod(configVm, "savePrinterHostConfig",
                                    Q_RETURN_ARG(bool, saved),
                                    Q_ARG(QString, QStringLiteral("HostFlow Printer")),
                                    Q_ARG(QVariantMap, octoValues)));
  QVERIFY(saved);
  QCOMPARE(configVm->property("currentPrinterPreset").toString(),
           QStringLiteral("HostFlow Printer"));

  QQmlComponent comp(engine_);
  comp.setData(QByteArray(harness),
               QUrl(QStringLiteral("qrc:/qml/OWzx/dialogs/PrintHostHydrateHarness.qml")));
  QVERIFY2(!comp.isError(), qPrintable(comp.errorString()));
  QQuickWindow win;
  win.resize(560, 720);
  std::unique_ptr<QObject> obj(comp.create());
  QVERIFY2(obj, qPrintable(comp.errorString()));
  QQuickItem *page = qobject_cast<QQuickItem *>(obj.get());
  QVERIFY(page != nullptr);
  page->setParentItem(win.contentItem());
  obj->setParent(&win);
  obj.release();
  win.show();
  QTest::qWaitForWindowExposed(&win);
  pumpWindow(&win);
  QObject *dialog = page->findChild<QObject *>(QStringLiteral("printHostDialogHarness"));
  QVERIFY2(dialog != nullptr, "PrintHostDialog must be instantiated");

  const auto fieldText = [&](const QString &objectName) -> QString {
    QObject *field = dialog->findChild<QObject *>(objectName);
    return field ? field->property("text").toString() : QString();
  };
  const auto setFieldText = [&](const QString &objectName, const QString &value) {
    QObject *field = dialog->findChild<QObject *>(objectName);
    QVERIFY2(field != nullptr, qPrintable(QStringLiteral("%1 must exist").arg(objectName)));
    QVERIFY(field->setProperty("text", value));
  };

  // ── Hydration on open ──────────────────────────────────────────────────
  QVERIFY(QMetaObject::invokeMethod(dialog, "open"));
  QCoreApplication::processEvents();
  QTest::qWait(60);
  QCOMPARE(dialog->property("hostConfigValue").toString(), QStringLiteral("octoprint"));
  QCOMPARE(dialog->property("showPortRow").toBool(), false);
  QCOMPARE(fieldText(QStringLiteral("printHostUrlField")), QStringLiteral("http://192.168.0.30"));
  QCOMPARE(fieldText(QStringLiteral("printHostWebuiField")), QStringLiteral("http://192.168.0.30/"));
  QCOMPARE(fieldText(QStringLiteral("printHostApiKeyField")), QStringLiteral("seed-key-1"));
  QCOMPARE(dialog->property("authTypeIndex").toInt(), 0);

  // ── Switch to Repetier: the port row appears (multiPrinter capability) ──
  QVERIFY(dialog->setProperty("hostTypeIndex", 7));
  QVERIFY(QMetaObject::invokeMethod(dialog, "onHostTypeSwitched"));
  QCoreApplication::processEvents();
  QTest::qWait(30);
  QCOMPARE(dialog->property("hostConfigValue").toString(), QStringLiteral("repetier"));
  QCOMPARE(dialog->property("showPortRow").toBool(), true);

  // Edit the persisted keys; the port combo was seeded from the preset (one
  // entry, the stored port) -- pick the roster value it would carry.
  setFieldText(QStringLiteral("printHostUrlField"), QStringLiteral("http://10.1.2.3"));
  setFieldText(QStringLiteral("printHostApiKeyField"), QStringLiteral("edited-key-9"));
  setFieldText(QStringLiteral("printHostWebuiField"), QStringLiteral("http://10.1.2.3/"));
  setFieldText(QStringLiteral("printHostCaFileField"), QStringLiteral("/etc/ssl/host.pem"));
  QObject *portCombo = dialog->findChild<QObject *>(QStringLiteral("printHostPortCombo"));
  QVERIFY(portCombo != nullptr);
  QVERIFY(portCombo->setProperty("model", QStringList{QStringLiteral("voron-350")}));
  QVERIFY(portCombo->setProperty("currentIndex", 0));
  QCoreApplication::processEvents();

  // ── OK persists the nine keys under the validated preset name ─────────
  QObject *okButton = nullptr;
  const std::function<void(QQuickItem *)> findOk = [&](QQuickItem *item) {
    if (okButton)
      return;
    if (item->metaObject() && item->metaObject()->className()
        && std::strstr(item->metaObject()->className(), "CxButton") != nullptr
        && item->isVisible()
        && item->property("text").toString() == QStringLiteral("确定"))
      okButton = item;
    for (QQuickItem *child : item->childItems())
      findOk(child);
  };
  findOk(win.contentItem());
  QVERIFY2(okButton != nullptr, "the OK button must render");
  QVERIFY(okButton->property("enabled").toBool());
  {
    QmlScriptErrorCapture scriptErrors;
    QMetaObject::invokeMethod(okButton, "clicked");
    QCoreApplication::processEvents();
    QTest::qWait(60);
    QVERIFY2(scriptErrors.messages().isEmpty(),
             qPrintable(QStringLiteral("OK handler QML errors: %1")
                            .arg(scriptErrors.messages().join(QStringLiteral("; ")))));
  }
  {
    // The service already carries the edits (the binding wrote through).
    QVariantMap stored;
    QVERIFY(QMetaObject::invokeMethod(configVm, "currentPrinterHostConfig",
                                      Q_RETURN_ARG(QVariantMap, stored)));
    QCOMPARE(stored.value(QStringLiteral("host_type")).toString(), QStringLiteral("repetier"));
    QCOMPARE(stored.value(QStringLiteral("print_host")).toString(), QStringLiteral("http://10.1.2.3"));
    QCOMPARE(stored.value(QStringLiteral("printhost_apikey")).toString(), QStringLiteral("edited-key-9"));
    QCOMPARE(stored.value(QStringLiteral("print_host_webui")).toString(), QStringLiteral("http://10.1.2.3/"));
    QCOMPARE(stored.value(QStringLiteral("printhost_cafile")).toString(), QStringLiteral("/etc/ssl/host.pem"));
    QCOMPARE(stored.value(QStringLiteral("printhost_port")).toString(), QStringLiteral("voron-350"));
  }

  // ── Reopen hydrates every field back identically ───────────────────────
  QVERIFY(QMetaObject::invokeMethod(dialog, "open"));
  QCoreApplication::processEvents();
  QTest::qWait(60);
  QCOMPARE(dialog->property("hostConfigValue").toString(), QStringLiteral("repetier"));
  QCOMPARE(dialog->property("showPortRow").toBool(), true);
  QCOMPARE(fieldText(QStringLiteral("printHostUrlField")), QStringLiteral("http://10.1.2.3"));
  QCOMPARE(fieldText(QStringLiteral("printHostWebuiField")), QStringLiteral("http://10.1.2.3/"));
  QCOMPARE(fieldText(QStringLiteral("printHostApiKeyField")), QStringLiteral("edited-key-9"));
  QCOMPARE(fieldText(QStringLiteral("printHostCaFileField")), QStringLiteral("/etc/ssl/host.pem"));
  QCOMPARE(portCombo->property("count").toInt(), 1);
  QCOMPARE(portCombo->property("currentText").toString(), QStringLiteral("voron-350"));

  // Restore the shared preset library + selection for later slots.
  win.hide();
  if (!originalPreset.isEmpty())
    QMetaObject::invokeMethod(configVm, "setCurrentPrinterPreset", Q_ARG(QString, originalPreset));
  presetSvc->setUserPresetDir(savedPresetDir);
}


// ── 5.2 Print Host batch B: real routing + roster + queue window tests ────
// Case 11 shares the roster window flow: the slug picked from the refreshed
// combo saves through OK and the persisted port seeds the reopened combo
// (asserted inside refreshProviderRealClientIntegration's second half).
void QmlInteractiveUiTests::printhostPortPersistedFromRoster()
{
  refreshProviderRealClientIntegration();
}


// testPrintHost routes by host type: an implemented host (OctoPrint) runs
// the real per-host validation over the loopback stub; a wrong version
// text fails with the upstream mismatch message; an unimplemented host
// reports honestly.
void QmlInteractiveUiTests::testPrintHostRoutesByHostType()
{
  StubHttpServer stub;
  QVERIFY(stub.start());
  stub.routes.insert(QStringLiteral("GET /api/version"),
                     StubHttpServer::Response{200, QByteArray("{\"api\": \"1.0\", \"text\": \"OctoPrint 1.9.3\"}")});
  auto *backend = qobject_cast<BackendContext *>(backend_);
  QVERIFY(backend != nullptr);
  QSignalSpy spy(backend, &BackendContext::printHostTestFinished);
  QVERIFY(spy.isValid());

  // The happy path.
  backend->testPrintHost(QStringLiteral("octoprint"), stub.baseUrl(),
                         QStringLiteral("win-key"), QString(), QString(), QString());
  QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 5000);
  QCOMPARE(spy.first().at(0).toBool(), true);
  QVERIFY2(spy.first().at(1).toString()
               .contains(QObject::tr("Connection to OctoPrint is working correctly.")),
           qPrintable(spy.first().at(1).toString()));

  // A mismatched version text fails with the upstream message.
  stub.routes[QStringLiteral("GET /api/version")] =
      StubHttpServer::Response{200, QByteArray("{\"api\": \"1.0\", \"text\": \"Klipper\"}")};
  spy.clear();
  backend->testPrintHost(QStringLiteral("octoprint"), stub.baseUrl(),
                         QStringLiteral("win-key"), QString(), QString(), QString());
  QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 5000);
  QCOMPARE(spy.first().at(0).toBool(), false);
  QVERIFY2(spy.first().at(1).toString()
               .contains(QObject::tr("Mismatched type of print host: %1").arg(QStringLiteral("Klipper"))),
           qPrintable(spy.first().at(1).toString()));

  // An unreachable host stays honest. Batch D (17/17 parity): SimplyPrint is
  // fully implemented, so the route no longer answers with the factory-level
  // "Upload to %1 is not implemented yet." — the real client probe runs and,
  // with no linked token, fails with the client's own connection message
  // (SimplyPrintHostClient::runTest empty-apiKey fast path).
  spy.clear();
  backend->testPrintHost(QStringLiteral("simplyprint"), stub.baseUrl(),
                         QString(), QString(), QString(), QString());
  QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 5000);
  QCOMPARE(spy.first().at(0).toBool(), false);
  QVERIFY2(spy.first().at(1).toString().contains(
               QObject::tr("Could not connect to SimplyPrint: %1").arg(QString())),
           qPrintable(spy.first().at(1).toString()));
}

// The REAL default roster provider (no injection): the dialog Refresh click
// resolves Repetier through the real client over the loopback stub; a dead
// stub surfaces the error and keeps the previous candidates.
void QmlInteractiveUiTests::refreshProviderRealClientIntegration()
{
  const char *harness = R"QML(
    import QtQuick
    import OWzx
    Item {
        id: root
        width: 560; height: 720
        PrintHostDialog { id: dialog; anchors.centerIn: parent }
        Component.onCompleted: dialog.open()
    }
  )QML";

  auto *presetSvc = qobject_cast<PresetService *>(backend_->presetService());
  QVERIFY(presetSvc != nullptr);
  const QString savedPresetDir = presetSvc->userPresetDir();
  const QString scratchDir = QDir(tempDir_->path()).filePath(QStringLiteral("repetier roster presets"));
  QVERIFY(QDir().mkpath(scratchDir));
  presetSvc->setUserPresetDir(scratchDir);
  QObject *configVm = backend_->property("configViewModel").value<QObject *>();
  QVERIFY(configVm != nullptr);
  const QString originalPreset = configVm->property("currentPrinterPreset").toString();

  StubHttpServer stub;
  QVERIFY(stub.start());
  stub.routes.insert(QStringLiteral("GET /printer/info"),
                     StubHttpServer::Response{200, QByteArray("{\"software\": \"Repetier-Server\"}")});
  stub.routes.insert(QStringLiteral("GET /printer/list"),
                     StubHttpServer::Response{200,
                                              QByteArray("{\"data\":[{\"slug\":\"k1\"},{\"slug\":\"voron-2\"}]}")});

  // A user printer preset pointing at the stub Repetier server.
  const QVariantMap hostValues{
      {QStringLiteral("host_type"), QStringLiteral("repetier")},
      {QStringLiteral("print_host"), stub.baseUrl()},
      {QStringLiteral("print_host_webui"), QString()},
      {QStringLiteral("printhost_authorization_type"), 0},
      {QStringLiteral("printhost_apikey"), QStringLiteral("roster-key")},
      {QStringLiteral("printhost_cafile"), QString()},
      {QStringLiteral("printhost_user"), QString()},
      {QStringLiteral("printhost_password"), QString()},
      {QStringLiteral("printhost_port"), QString()},
  };
  bool saved = false;
  QVERIFY(QMetaObject::invokeMethod(configVm, "savePrinterHostConfig",
                                    Q_RETURN_ARG(bool, saved),
                                    Q_ARG(QString, QStringLiteral("Roster Printer")),
                                    Q_ARG(QVariantMap, hostValues)));
  QVERIFY(saved);

  QQmlComponent comp(engine_);
  comp.setData(QByteArray(harness),
               QUrl(QStringLiteral("qrc:/qml/OWzx/dialogs/PrintHostRosterHarness.qml")));
  QVERIFY2(!comp.isError(), qPrintable(comp.errorString()));
  QQuickWindow win;
  win.resize(560, 720);
  std::unique_ptr<QObject> obj(comp.create());
  QVERIFY2(obj, qPrintable(comp.errorString()));
  QQuickItem *page = qobject_cast<QQuickItem *>(obj.get());
  QVERIFY(page != nullptr);
  page->setParentItem(win.contentItem());
  obj->setParent(&win);
  obj.release();
  win.show();
  QTest::qWaitForWindowExposed(&win);
  pumpWindow(&win);
  QObject *dialog = page->findChild<QObject *>(QStringLiteral("printHostDialogHarness"));
  QVERIFY2(dialog != nullptr, "PrintHostDialog must be instantiated");

  // Hydration put the preset's Repetier row + stub address in place; make
  // sure the port row carries the roster key (the hydration seeded it).
  QCOMPARE(dialog->property("hostConfigValue").toString(), QStringLiteral("repetier"));
  QCOMPARE(dialog->property("showPortRow").toBool(), true);

  // NO provider injected: the real default provider path runs the real
  // client. Click Refresh.
  auto *backend = qobject_cast<BackendContext *>(backend_);
  QVERIFY(backend != nullptr);
  QSignalSpy refreshedSpy(backend, &BackendContext::printHostPrintersRefreshed);
  QVERIFY(refreshedSpy.isValid());
  QQuickItem *refreshButton = nullptr;
  const std::function<void(QQuickItem *)> findRefresh = [&](QQuickItem *item) {
    if (refreshButton)
      return;
    if (item->metaObject() && item->metaObject()->className()
        && std::strstr(item->metaObject()->className(), "CxButton") != nullptr
        && item->isVisible()
        && item->property("text").toString().contains(QStringLiteral("刷新")))
      refreshButton = item;
    for (QQuickItem *child : item->childItems())
      findRefresh(child);
  };
  findRefresh(win.contentItem());
  QVERIFY2(refreshButton != nullptr, "the Refresh button must render");
  {
    QmlScriptErrorCapture scriptErrors;
    QMetaObject::invokeMethod(refreshButton, "clicked");
    QTRY_COMPARE_WITH_TIMEOUT(refreshedSpy.count(), 1, 8000);
    QVERIFY2(scriptErrors.messages().isEmpty(),
             qPrintable(QStringLiteral("refresh QML errors: %1")
                            .arg(scriptErrors.messages().join(QStringLiteral("; ")))));
  }
  const QList<QVariant> args = refreshedSpy.first();
  QVERIFY(args.at(1).toString().isEmpty());
  QCOMPARE(args.at(0).toStringList(),
           (QStringList{QString(), QStringLiteral("k1"), QStringLiteral("voron-2")}));

  // The combo populated (3 candidates, enabled).
  QQuickItem *combo = nullptr;
  const std::function<void(QQuickItem *)> walkCombo = [&](QQuickItem *item) {
    if (item->metaObject() && item->metaObject()->className()
        && std::strstr(item->metaObject()->className(), "CxComboBox") != nullptr)
      combo = item; // keep the LAST one (the port combo)
    for (QQuickItem *child : item->childItems())
      walkCombo(child);
  };
  walkCombo(win.contentItem());
  QVERIFY2(combo != nullptr, "the port combo must render");
  QTRY_VERIFY_WITH_TIMEOUT(combo->property("count").toInt() == 3, 3000);
  QCOMPARE(combo->property("enabled").toBool(), true);

  // ── printhostPortPersistedFromRoster: pick the first slug, save, and the
  // port round-trips through the preset (combo seeded from it on reopen).
  QVERIFY(combo->setProperty("currentIndex", 1));
  QCoreApplication::processEvents();
  QObject *okButton = nullptr;
  const std::function<void(QQuickItem *)> findOk = [&](QQuickItem *item) {
    if (okButton)
      return;
    if (item->metaObject() && item->metaObject()->className()
        && std::strstr(item->metaObject()->className(), "CxButton") != nullptr
        && item->isVisible()
        && item->property("text").toString() == QStringLiteral("确定"))
      okButton = item;
    for (QQuickItem *child : item->childItems())
      findOk(child);
  };
  findOk(win.contentItem());
  QVERIFY2(okButton != nullptr, "the OK button must render");
  QVERIFY(okButton->property("enabled").toBool());
  QMetaObject::invokeMethod(okButton, "clicked");
  QCoreApplication::processEvents();
  QTest::qWait(60);
  QVariantMap stored;
  QVERIFY(QMetaObject::invokeMethod(configVm, "currentPrinterHostConfig",
                                    Q_RETURN_ARG(QVariantMap, stored)));
  QCOMPARE(stored.value(QStringLiteral("printhost_port")).toString(),
           QStringLiteral("k1"));

  // Reopen: the port combo seeds from the persisted slug.
  QVERIFY(QMetaObject::invokeMethod(dialog, "open"));
  QCoreApplication::processEvents();
  QTest::qWait(60);
  QCOMPARE(combo->property("count").toInt(), 1);
  QCOMPARE(combo->property("currentText").toString(), QStringLiteral("k1"));

  // Dead stub: the refresh reports the error and the roster survives in the
  // combo until the next successful refresh.
  QVERIFY(QMetaObject::invokeMethod(dialog, "open"));
  QCoreApplication::processEvents();
  stub.close();
  refreshedSpy.clear();
  QMetaObject::invokeMethod(refreshButton, "clicked");
  QTRY_COMPARE_WITH_TIMEOUT(refreshedSpy.count(), 1, 12000);
  QVERIFY2(!refreshedSpy.first().at(1).toString().isEmpty(),
           "a dead stub must surface a refresh error");
  QCOMPARE(combo->property("count").toInt(), 1); // the persisted slug remains

  // Restore the shared preset library + selection for later slots.
  win.hide();
  if (!originalPreset.isEmpty())
    QMetaObject::invokeMethod(configVm, "setCurrentPrinterPreset", Q_ARG(QString, originalPreset));
  presetSvc->setUserPresetDir(savedPresetDir);
}

// The queue dialog renders the live Backend.printHostJobs rows: one job
// completes (status 已完成), one fails with the error text, and the
// in-flight job's cancel button works (upstream PrintHostQueueDialog
// states, PrintHostDialogs.hpp:75-158).
void QmlInteractiveUiTests::queueDialogJobStates()
{
  const char *harness = R"QML(
    import QtQuick
    import OWzx
    Item {
        id: root
        width: 640; height: 640
        PrintHostQueueDialog { id: dialog; anchors.centerIn: parent }
        Component.onCompleted: dialog.open()
    }
  )QML";

  StubHttpServer stub;
  QVERIFY(stub.start());
  stub.routes.insert(QStringLiteral("GET /api/version"),
                     StubHttpServer::Response{200, QByteArray("{\"api\": \"1.0\", \"text\": \"OctoPrint\"}")});
  stub.routes.insert(QStringLiteral("POST /api/files/local"),
                     StubHttpServer::Response{201, QByteArray("{}")});
  stub.routes.insert(QStringLiteral("GET /printer/info"),
                     StubHttpServer::Response{200, QByteArray("{\"software\": \"Repetier-Server\"}")});
  stub.routes.insert(QStringLiteral("POST /printer/model/9"),
                     StubHttpServer::Response{500, QByteArray("rejected")});

  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  auto *backend = qobject_cast<BackendContext *>(backend_);
  QVERIFY(backend != nullptr);

  QQmlComponent comp(engine_);
  comp.setData(QByteArray(harness),
               QUrl(QStringLiteral("qrc:/qml/OWzx/dialogs/PrintHostQueueHarness.qml")));
  QVERIFY2(!comp.isError(), qPrintable(comp.errorString()));
  QQuickWindow win;
  win.resize(640, 640);
  std::unique_ptr<QObject> obj(comp.create());
  QVERIFY2(obj, qPrintable(comp.errorString()));
  QQuickItem *page = qobject_cast<QQuickItem *>(obj.get());
  QVERIFY(page != nullptr);
  page->setParentItem(win.contentItem());
  obj->setParent(&win);
  obj.release();
  win.show();
  QTest::qWaitForWindowExposed(&win);
  pumpWindow(&win);
  QObject *dialog = page->findChild<QObject *>(QStringLiteral("printHostQueueDialogHarness"));
  QVERIFY2(dialog != nullptr, "PrintHostQueueDialog must be instantiated");

  QSignalSpy finishedSpy(backend, &BackendContext::printHostJobFinished);
  QSignalSpy failedSpy(backend, &BackendContext::printHostJobFailed);

  // Job 1: OctoPrint upload against the 201 route (succeeds).
  const QString good = tempDir.filePath(QStringLiteral("queue-good.gcode"));
  { QFile f(good); QVERIFY(f.open(QIODevice::WriteOnly)); f.write(QByteArray(512, 'g')); }
  const int goodId = backend->printHostEnqueue(QVariantMap{
      {QStringLiteral("hostType"), QStringLiteral("octoprint")},
      {QStringLiteral("hostUrl"), stub.baseUrl()},
      {QStringLiteral("apiKey"), QStringLiteral("q-key")},
      {QStringLiteral("sourcePath"), good},
      {QStringLiteral("uploadPath"), good},
      {QStringLiteral("switchToDeviceTab"), false}});
  QVERIFY(goodId > 0);
  QTRY_COMPARE_WITH_TIMEOUT(finishedSpy.count(), 1, 10000);

  // Job 2: Repetier upload against the 500 route (fails with the HTTP
  // error text).
  const QString bad = tempDir.filePath(QStringLiteral("queue-bad.gcode"));
  { QFile f(bad); QVERIFY(f.open(QIODevice::WriteOnly)); f.write(QByteArray(512, 'b')); }
  const int badId = backend->printHostEnqueue(QVariantMap{
      {QStringLiteral("hostType"), QStringLiteral("repetier")},
      {QStringLiteral("hostUrl"), stub.baseUrl()},
      {QStringLiteral("apiKey"), QStringLiteral("q-key")},
      {QStringLiteral("port"), QStringLiteral("9")},
      {QStringLiteral("sourcePath"), bad},
      {QStringLiteral("uploadPath"), bad},
      {QStringLiteral("switchToDeviceTab"), false}});
  QVERIFY(badId > goodId);
  QTRY_COMPARE_WITH_TIMEOUT(failedSpy.count(), 1, 10000);

  // The dialog rows show the settled states. Earlier slots may have left
  // settled rows on the shared queue: target THIS slot's rows by name.
  QVariantList rows = backend->property("printHostJobs").value<QVariantList>();
  QVariantMap goodRow;
  QVariantMap badRow;
  for (const QVariant &entry : rows) {
    const QString name = entry.toMap().value(QStringLiteral("filename")).toString();
    if (name == QLatin1String("queue-good.gcode"))
      goodRow = entry.toMap();
    if (name == QLatin1String("queue-bad.gcode"))
      badRow = entry.toMap();
  }
  QVERIFY2(!goodRow.isEmpty() && !badRow.isEmpty(), "this slot's rows must exist");
  QCOMPARE(goodRow.value(QStringLiteral("status")).toInt(), 5); // Completed
  QCOMPARE(badRow.value(QStringLiteral("status")).toInt(), 2);  // Error
  QVERIFY2(badRow.value(QStringLiteral("error")).toString()
               .contains(QStringLiteral("HTTP 500")),
           qPrintable(badRow.value(QStringLiteral("error")).toString()));
  QCOMPARE(goodRow.value(QStringLiteral("cancellable")).toBool(), false);
  QCOMPARE(badRow.value(QStringLiteral("cancellable")).toBool(), false);

  // Job 3: an in-flight upload against a silent route (never answered) --
  // the row shows 上传中 with a working cancel button.
  stub.silentPaths.push_back(QStringLiteral("/api/files/local"));
  const QString held = tempDir.filePath(QStringLiteral("queue-held.gcode"));
  { QFile f(held); QVERIFY(f.open(QIODevice::WriteOnly)); f.write(QByteArray(2 * 1024 * 1024, 'h')); }
  QSignalSpy cancelledSpy(backend, &BackendContext::printHostJobCancelled);
  const int heldId = backend->printHostEnqueue(QVariantMap{
      {QStringLiteral("hostType"), QStringLiteral("octoprint")},
      {QStringLiteral("hostUrl"), stub.baseUrl()},
      {QStringLiteral("apiKey"), QStringLiteral("q-key")},
      {QStringLiteral("sourcePath"), held},
      {QStringLiteral("uploadPath"), held},
      {QStringLiteral("switchToDeviceTab"), false}});
  QTRY_COMPARE_WITH_TIMEOUT(backend->property("printHostJobs").value<QVariantList>().size(), rows.size() + 1, 5000);
  const auto heldRowById = [&backend, heldId]() {
    const QVariantList all = backend->property("printHostJobs").value<QVariantList>();
    for (const QVariant &entry : all)
      if (entry.toMap().value(QStringLiteral("id")).toInt() == heldId)
        return entry.toMap();
    return QVariantMap();
  };
  QCOMPARE(heldRowById().value(QStringLiteral("status")).toInt(), 1); // Progress
  QCOMPARE(heldRowById().value(QStringLiteral("cancellable")).toBool(), true);

  {
    // The cancel button lives on the third row of the rendered list view.
    QmlScriptErrorCapture scriptErrors;
    QQuickItem *cancelButton = nullptr;
    const std::function<void(QQuickItem *)> findCancel = [&](QQuickItem *item) {
      if (cancelButton)
        return;
      if (item->metaObject() && item->metaObject()->className()
          && std::strstr(item->metaObject()->className(), "CxButton") != nullptr
          && item->isVisible()
          && item->property("text").toString() == QStringLiteral("取消"))
        cancelButton = item;
      for (QQuickItem *child : item->childItems())
        findCancel(child);
    };
    findCancel(win.contentItem());
    QVERIFY2(cancelButton != nullptr, "the in-flight row must expose a cancel button");
    QMetaObject::invokeMethod(cancelButton, "clicked");
    QTRY_COMPARE_WITH_TIMEOUT(cancelledSpy.count(), 1, 8000);
    QCOMPARE(cancelledSpy.first().at(0).toInt(), heldId);
    QVERIFY2(scriptErrors.messages().isEmpty(),
             qPrintable(QStringLiteral("queue dialog QML errors: %1")
                            .arg(scriptErrors.messages().join(QStringLiteral("; ")))));
    QTRY_COMPARE_WITH_TIMEOUT(
        heldRowById().value(QStringLiteral("status")).toInt(), 4, 5000); // Cancelled
  }

  win.hide();
}


// 5.2 batch B review fix (coordinator review of dc58eab4): the full D2 user
// flow in the real window. A user OctoPrint preset pointing at the loopback
// stub dispatches openPrintDialog() to SendToHostDialog; uploading without
// a slice refuses in place (dialog stays open, saveError set, zero
// network); after a real slice the Upload-and-Print click exports the
// plate to a temp file C++-side and the stub receives the pre-test GET then
// the multipart POST (print=true, path=prints, file part
// test_box.gcode with real G-code); the queue row carries the remote
// target name and completes; the recent prefix persists; and a preset
// without print_host routes openPrintDialog back to the device channel.
void QmlInteractiveUiTests::sendToHostDialogDispatchesAndUploadsSlicedPlate()
{
  const QString directoryKey = QStringLiteral("export/lastGCodeDirectory");
  const QVariant previousDirectory = QSettings().value(directoryKey);
  StubHttpServer stub;
  QVERIFY(stub.start());
  stub.routes.insert(QStringLiteral("GET /api/version"),
                     StubHttpServer::Response{200, QByteArray("{\"api\": \"1.0\", \"text\": \"OctoPrint 1.9.3\"}")});
  stub.routes.insert(QStringLiteral("POST /api/files/local"),
                     StubHttpServer::Response{201, QByteArray("{}")});

  QmlScriptErrorCapture scriptErrors;
  QQuickWindow *window = loadMainWindow();
  QVERIFY(window != nullptr);
  auto *editor = qobject_cast<EditorViewModel *>(backend_->property("editorViewModel").value<QObject *>());
  QVERIFY(editor != nullptr);
  QObject *configVm = backend_->property("configViewModel").value<QObject *>();
  QVERIFY(configVm != nullptr);
  auto *presetSvc = qobject_cast<PresetService *>(backend_->presetService());
  QVERIFY(presetSvc != nullptr);

  // Scratch preset dir keeps the app library untouched; remember the
  // recent-prefix setting for restoration.
  const QString savedPresetDir = presetSvc->userPresetDir();
  const QString scratchDir = QDir(tempDir_->path()).filePath(QStringLiteral("send host presets"));
  QVERIFY(QDir().mkpath(scratchDir));
  presetSvc->setUserPresetDir(scratchDir);
  const QString originalPreset = configVm->property("currentPrinterPreset").toString();
  const QString savedPrefix = [this]() {
    QString value;
    QMetaObject::invokeMethod(backend_, "recentUploadPathPrefix",
                              Q_RETURN_ARG(QString, value));
    return value;
  }();

  // The PreparePage item: the only object carrying openPrintDialog().
  QObject *preparePage = nullptr;
  const std::function<void(QObject *)> findPrepare = [&](QObject *obj) {
    if (preparePage)
      return;
    if (obj->metaObject()->indexOfMethod("openPrintDialog()") >= 0) {
      preparePage = obj;
      return;
    }
    for (QObject *child : obj->children())
      findPrepare(child);
  };
  findPrepare(window);
  QVERIFY2(preparePage != nullptr, "the shell must host the PreparePage item");
  const auto sendDialog = [window]() -> QObject * {
    return window->findChild<QObject *>(QStringLiteral("sendToHostDialogHarness"));
  };
  auto *printDialog = window->findChild<QObject *>(QStringLiteral("printDialogHarness"));

  // Fresh project + the slice fixture (nothing sliced yet).
  backend_->setDirtyProjectChoice(2);
  backend_->topbarNewProject();
  QCoreApplication::processEvents();
  const QString modelPath = QDir(tempDir_->path()).filePath(QStringLiteral("发送 主机.stl"));
  QVERIFY(QFile::copy(fixturePath(QStringLiteral("third_party/OrcaSlicer/tests/data/test_3mf/Prusa.stl")),
                      modelPath));
  QVERIFY(editor->loadFile(modelPath));
  QTRY_COMPARE_WITH_TIMEOUT(editor->property("modelCount").toInt(), 1, 30000);
  QVERIFY(!editor->property("canExportGCode").toBool());
  QVERIFY(editor->property("lastGcodePath").toString().isEmpty());

  // The user OctoPrint preset pointing at the stub; savePrinterHostConfig
  // selects it.
  const QVariantMap hostPreset{
      {QStringLiteral("host_type"), QStringLiteral("octoprint")},
      {QStringLiteral("print_host"), stub.baseUrl()},
      {QStringLiteral("printhost_apikey"), QStringLiteral("send-key")}};
  bool saved = false;
  QVERIFY(QMetaObject::invokeMethod(configVm, "savePrinterHostConfig",
                                    Q_RETURN_ARG(bool, saved),
                                    Q_ARG(QString, QStringLiteral("SendHost Printer")),
                                    Q_ARG(QVariantMap, hostPreset)));
  QVERIFY(saved);

  // ── Unsliced refusal: the D2 dispatch opens the send dialog, the Upload
  // click refuses in place (dialog stays open, saveError set, no network).
  QVERIFY(QMetaObject::invokeMethod(preparePage, "openPrintDialog"));
  QTRY_VERIFY_WITH_TIMEOUT(sendDialog() && sendDialog()->property("visible").toBool(), 5000);
  QVERIFY(!printDialog || !printDialog->property("visible").toBool());
  QObject *pathField = sendDialog()->findChild<QObject *>(QStringLiteral("sendToHostPathField"));
  QVERIFY2(pathField != nullptr, "the send dialog must expose its path field");
  QVERIFY(pathField->setProperty("text", QStringLiteral("prints/test_box.gcode")));
  QObject *uploadPrintButton =
      window->findChild<QObject *>(QStringLiteral("sendToHostUploadPrintButton"));
  QVERIFY2(uploadPrintButton != nullptr, "the Upload-and-Print button must render");
  QMetaObject::invokeMethod(uploadPrintButton, "clicked");
  QCoreApplication::processEvents();
  QTest::qWait(60);
  QVERIFY2(sendDialog()->property("visible").toBool(),
           "a refused upload must keep the dialog open");
  QVERIFY2(!sendDialog()->property("saveError").toString().isEmpty(),
           qPrintable(sendDialog()->property("saveError").toString()));
  QVERIFY2(stub.requestPaths.isEmpty(),
           "the unsliced refusal must not touch the network");

  // ── Real slice, then the D2 upload flow.
  auto *sliceService = qobject_cast<SliceService *>(
      backend_->property("sliceService").value<QObject *>());
  QVERIFY(sliceService != nullptr);
  QHash<QString, QVariant> sliceCfg;
  sliceCfg.insert(QStringLiteral("printable_height"), 250.0);
  sliceCfg.insert(QStringLiteral("nozzle_diameter"), QVariantList{0.4});
  sliceService->setMergedPresetConfig(sliceCfg);
  sliceService->setBedShape({QPointF(0, 0), QPointF(220, 0), QPointF(220, 220), QPointF(0, 220)});
  sliceService->startSlice(QStringLiteral("send host window"));
  QTRY_VERIFY_WITH_TIMEOUT(editor->property("canExportGCode").toBool(), 180000);

  // The shell landed on the preview after the slice; come back so the
  // (possibly auto-hidden) prepare-side popup is reachable again.
  const int tpPrepare = backend_->property("tpPrepare").toInt();
  backend_->requestSelectTab(tpPrepare);
  QCoreApplication::processEvents();
  QTest::qWait(60);
  if (!(sendDialog() && sendDialog()->property("visible").toBool())) {
    QVERIFY(QMetaObject::invokeMethod(preparePage, "openPrintDialog"));
    QTRY_VERIFY_WITH_TIMEOUT(sendDialog() && sendDialog()->property("visible").toBool(), 5000);
  }
  QVERIFY(pathField->setProperty("text", QStringLiteral("prints/test_box.gcode")));

  QSignalSpy finishedSpy(backend_, &BackendContext::printHostJobFinished);
  QVERIFY(finishedSpy.isValid());
  QMetaObject::invokeMethod(uploadPrintButton, "clicked");

  // The queue row carries the REMOTE target name (the temp source name must
  // not surface) and completes.
  QTRY_COMPARE_WITH_TIMEOUT(finishedSpy.count(), 1, 30000);
  QVariantList rows = backend_->property("printHostJobs").value<QVariantList>();
  // Earlier slots may have left settled rows on the shared queue: the
  // assertions target THIS slot's row by its remote target name.
  QVariantMap jobRow;
  for (const QVariant &entry : rows) {
    if (entry.toMap().value(QStringLiteral("filename")).toString()
        == QLatin1String("test_box.gcode")) {
      jobRow = entry.toMap();
    }
  }
  QVERIFY2(!jobRow.isEmpty(), "the uploaded job row must exist");
  QCOMPARE(jobRow.value(QStringLiteral("status")).toInt(), 5); // Completed
  QVERIFY(jobRow.value(QStringLiteral("error")).toString().isEmpty());

  QCOMPARE(QSettings().value(directoryKey), previousDirectory);

  // The stub saw the upstream exchange: pre-test GET then the multipart
  // POST with the dialog's fields and REAL sliced G-code content.
  const int versionIdx = stub.requestPaths.indexOf(QStringLiteral("/api/version"));
  const int postIdx = stub.requestPaths.indexOf(QStringLiteral("/api/files/local"));
  QVERIFY2(versionIdx >= 0 && postIdx > versionIdx,
           "the upload must pre-test before posting");
  QVERIFY2(stub.requestHeads.at(postIdx).contains("X-Api-Key: send-key"),
           "the POST carries the preset api key");
  const QByteArray body = stub.requestBodies.at(postIdx);
  QCOMPARE(multiPartFieldValue(body, "print"), QByteArray("true"));
  QCOMPARE(multiPartFieldValue(body, "path"), QByteArray("prints"));
  QVERIFY2(multiPartHasFilePart(body, "file", QStringLiteral("test_box.gcode")),
           "the file part must carry the remote target name");
  QVERIFY2(body.contains("G1") || body.contains(";"),
           "the uploaded file must carry real sliced G-code content");

  // The recent prefix persisted from the edited path.
  QString prefixNow;
  QVERIFY(QMetaObject::invokeMethod(backend_, "recentUploadPathPrefix",
                                    Q_RETURN_ARG(QString, prefixNow)));
  QCOMPARE(prefixNow, QStringLiteral("prints/"));

  // ── Device channel intact: a preset without print_host routes the same
  // openPrintDialog() entry to the local PrintDialog.
  const QVariantMap noHostPreset{
      {QStringLiteral("host_type"), QStringLiteral("octoprint")},
      {QStringLiteral("print_host"), QString()}};
  bool savedNoHost = false;
  QVERIFY(QMetaObject::invokeMethod(configVm, "savePrinterHostConfig",
                                    Q_RETURN_ARG(bool, savedNoHost),
                                    Q_ARG(QString, QStringLiteral("NoHost Printer")),
                                    Q_ARG(QVariantMap, noHostPreset)));
  QVERIFY(savedNoHost);
  QVERIFY(QMetaObject::invokeMethod(preparePage, "openPrintDialog"));
  QTRY_VERIFY_WITH_TIMEOUT(printDialog && printDialog->property("visible").toBool(), 5000);
  QVERIFY(!sendDialog()->property("visible").toBool());
  if (printDialog)
    QMetaObject::invokeMethod(printDialog, "close");
  QCoreApplication::processEvents();

  // Restore the shared state for later slots: leave a CLEAN project (this
  // slot's sliced plate is dirty and would re-route the guard flow's first
  // requestNewProject through the project stage), then reset the remembered
  // dirty-project choice -- "proceed" would silently skip the guard dialogs
  // newProjectPresetGuardFlow asserts on, so it goes back to "ask".
  backend_->setDirtyProjectChoice(2);
  backend_->topbarNewProject();
  QCoreApplication::processEvents();
  QTest::qWait(60);
  QCoreApplication::processEvents();
  backend_->setDirtyProjectChoice(0);
  // The preset selection restore MUST come before the dir restore: the
  // scratch presets stay in the service's memory map even after the dir
  // restore, so leaving one selected would poison later slots.
  if (!originalPreset.isEmpty())
    QMetaObject::invokeMethod(configVm, "setCurrentPrinterPreset",
                              Q_ARG(QString, originalPreset));
  if (!savedPrefix.isEmpty())
    QMetaObject::invokeMethod(backend_, "setRecentUploadPathPrefix",
                              Q_ARG(QString, savedPrefix));
  presetSvc->setUserPresetDir(savedPresetDir);
  QVERIFY2(scriptErrors.messages().isEmpty(),
           qPrintable(QStringLiteral("QML script errors: %1")
                          .arg(scriptErrors.messages().join(QStringLiteral("; ")))));
  releaseMainWindow(window);
}

// 5.2 batch C (section 4.3 + D5/D6): the shell shortcut context routing, locked in
// the REAL main window. Upstream registers every chord with a context
// (Shortcuts.cpp GLOBAL/PLATER/PREVIEW/CANVAS + ShortcutRegistry::match) and
// wx delivers keys through the focused child, so:
//   - GLOBAL chords act from any page (Ctrl+Tab/Ctrl+Shift+Tab page cycles,
//     Preferences, Ctrl+J upload queue), with the slice chord gated
//     by sliceability;
//   - CANVAS chords (Ctrl+0..7 camera presets) fire only while a canvas page
//     (Prepare/Preview) owns the window and re-aim the ACTIVE viewport
//     (MainFrame.cpp:3455 routes select_view to the current canvas);
//   - PLATER chords (undo/redo/delete/cut/copy/paste/clone/select-all,
//     Shortcuts.cpp:75-86 PLATER|OBJECT_LIST) are dead outside Prepare;
//   - an open modal dialog eats the accelerators and a focused text editor
//     keeps its own keys (textEditHoldFocus / popupHoldsFocus).
// Key-delivery note (see speedDialSpaceRouting): QQuickShortcut matching
// runs on the platform-event path, which the offscreen QPA never delivers,
// so this slot asserts the real Shortcut objects' sequences/live enabled
// gates and fires their activated handlers; the focus-yield legs press REAL
// keys through the focused item tree where item-level handling is what
// consumes them.
void QmlInteractiveUiTests::shellShortcutContextRouting()
{
  QmlScriptErrorCapture scriptErrors;
  QQuickWindow *window = loadMainWindow();
  QVERIFY(window != nullptr);
  auto *editor = qobject_cast<EditorViewModel *>(
      backend_->property("editorViewModel").value<QObject *>());
  QVERIFY(editor != nullptr);
  QObject *appSettingsSingleton =
      engine_->singletonInstance<QObject *>("OWzx", "AppSettings");
  QVERIFY2(appSettingsSingleton != nullptr, "AppSettings singleton must exist");

  // Shortcuts declared with the plural `sequences` property (multi-chord
  // entries like the redo pair) expose an empty singular `sequence`, so the
  // lookup matches both properties. The undo/redo chords exist TWICE (the
  // window-level Prepare chord + the AssemblePage's own Ctrl+Y); when an
  // AssemblePage ancestor is visible in the parent chain the window-level
  // chord is preferred so the fired handler is the Prepare routing.
  // NOTE: re-query the shortcut children on every lookup (never snapshot
  // them): the shell builds/destroys deferred subtrees while this slot runs
  // (dialog Loaders, page rebuilds) and a cached list would hold dangling
  // pointers. Shortcuts declared with the plural `sequences` property
  // (multi-chord entries like the redo pair) expose an empty singular
  // `sequence`, so the lookup matches both. The undo/redo chords exist TWICE
  // (the window-level Prepare chord + the AssemblePage's own Ctrl+Y); a
  // chord under an AssemblePage ancestor is only used when no window-level
  // twin exists, so the fired handler is the Prepare routing.
  const auto shortcutMatches = [](QObject *o, const QString &sequence) {
    if (o->property("sequence").toString() == sequence)
      return true;
    const QKeySequence wanted(sequence);
    // QQuickShortcut exposes sequences as a property, not an invokable.
    const QVariantList rawSeqs = o->property("sequences").value<QVariantList>();
    for (const QVariant &s : rawSeqs) {
      const QKeySequence seq = s.value<QKeySequence>();
      if (seq == wanted
          || seq.toString(QKeySequence::PortableText) == sequence)
        return true;
    }
    return false;
  };
  const auto underAssemblePage = [](QObject *o) {
    for (QObject *p = o->parent(); p; p = p->parent()) {
      if (std::strstr(p->metaObject()->className(), "AssemblePage") != nullptr)
        return true;
    }
    return false;
  };
  const auto shortcutFor = [&](const QString &sequence) -> QObject * {
    const QList<QObject *> all =
        window->findChildren<QObject *>(QString(), Qt::FindChildrenRecursively);
    QObject *fallback = nullptr;
    for (QObject *o : all) {
      if (std::strstr(o->metaObject()->className(), "Shortcut") == nullptr)
        continue;
      if (!shortcutMatches(o, sequence))
        continue;
      if (!underAssemblePage(o))
        return o;
      fallback = o;
    }
    return fallback;
  };
  // Fire a REGISTERED shortcut's handler (invokeMethod bypasses the enabled
  // gate by design -- the gate assertions above it are what a real key press
  // evaluates).
  const auto fire = [&](QObject *shortcut) {
    QVERIFY(shortcut != nullptr);
    QVERIFY(QMetaObject::invokeMethod(shortcut, "activated"));
    QCoreApplication::processEvents();
    QTest::qWait(40);
    QCoreApplication::processEvents();
  };
  const auto enabled = [&](QObject *shortcut) {
    return shortcut && shortcut->property("enabled").toBool();
  };
  const auto tab = [&](const char *name) {
    return backend_->property(name).toInt();
  };
  const auto selectTab = [&](int t) {
    backend_->requestSelectTab(t);
    QTRY_COMPARE_WITH_TIMEOUT(backend_->property("currentPage").toInt(), t, 8000);
    QCoreApplication::processEvents();
    QTest::qWait(60);
    QCoreApplication::processEvents();
  };
  const auto setPageSetting = [&](const QString &key, const QVariant &value) {
    QMetaObject::invokeMethod(appSettingsSingleton, "setValue",
                              Q_ARG(QString, key), Q_ARG(QVariant, value));
    QMetaObject::invokeMethod(appSettingsSingleton, "sync");
  };

  // -- 1. GLOBAL: Ctrl+Tab / Ctrl+Shift+Tab (Shortcuts.cpp:177-178 TabNext /
  // TabPrevious) walk the MainFrame tab cycle from EVERY page. The
  // unmapped debug slot and tpMultiDevice (enable_multi_machine off) are
  // skipped by both directions.
  setPageSetting(QStringLiteral("enable_multi_machine"), QVariant(false));
  const int tpHome = tab("tpHome");
  const int tp3DEditor = tab("tp3DEditor");
  const int tpPreview = tab("tpPreview");
  const int tpDevice = tab("tpDevice");
  const int tpMultiDevice = tab("tpMultiDevice");
  const int tpProject = tab("tpProject");
  const int tpCalibration = tab("tpCalibration");
  const QList<int> cycle = {tpHome, tp3DEditor, tpPreview, tpDevice,
                            tpProject, tpCalibration};

#ifdef Q_OS_MACOS
  const auto tabModifier = Qt::MetaModifier; // physical Control
#else
  const auto tabModifier = Qt::ControlModifier;
#endif
  const auto nextSequence = QKeySequence(tabModifier | Qt::Key_Tab).toString(QKeySequence::PortableText);
  const auto prevSequence = QKeySequence(tabModifier | Qt::ShiftModifier | Qt::Key_Tab).toString(QKeySequence::PortableText);
  QObject *tabNext = shortcutFor(nextSequence);
  QObject *tabPrev = shortcutFor(prevSequence);
  QVERIFY2(tabNext != nullptr, "Ctrl+Tab (TabNext) shortcut must be registered");
  QVERIFY2(tabPrev != nullptr,
           "Ctrl+Shift+Tab (TabPrevious) shortcut must be registered");
  QVERIFY(enabled(tabNext) && enabled(tabPrev));
  selectTab(tpHome);
  QTest::keyClick(window, Qt::Key_Tab, tabModifier);
  QTRY_COMPARE(backend_->property("currentPage").toInt(), tp3DEditor);
  QTest::keyClick(window, Qt::Key_Tab, tabModifier | Qt::ShiftModifier);
  QTRY_COMPARE(backend_->property("currentPage").toInt(), tpHome);
  for (int page : cycle) {
    selectTab(page);
    const int idx = cycle.indexOf(page);
    fire(tabNext);
    QCOMPARE(backend_->property("currentPage").toInt(),
             cycle[(idx + 1) % cycle.size()]);
    fire(tabPrev);
    QCOMPARE(backend_->property("currentPage").toInt(), page);
  }
  // enable_multi_machine=true admits the multi-device tab into the cycle.
  setPageSetting(QStringLiteral("enable_multi_machine"), QVariant(true));
  selectTab(tpDevice);
  fire(tabNext);
  QCOMPARE(backend_->property("currentPage").toInt(), tpMultiDevice);
  fire(tabNext);
  QCOMPARE(backend_->property("currentPage").toInt(), tpProject);
  fire(tabPrev);
  QCOMPARE(backend_->property("currentPage").toInt(), tpMultiDevice);
  fire(tabPrev);
  QCOMPARE(backend_->property("currentPage").toInt(), tpDevice);
  setPageSetting(QStringLiteral("enable_multi_machine"), QVariant(false));

  // -- 2. GLOBAL: The platform shortcut opens Preferences from any page and Esc closes it;
  // Ctrl+J opens the upload queue from any page. While a dialog holds the
  // Overlay, both chords stand down (popupHoldsFocus -- upstream modal
  // dialogs eat the frame accelerators), and neither re-opens nor steals.
  QObject *prefsShortcut = shortcutFor(
      QKeySequence(Qt::ControlModifier | kPreferencesKey).toString(QKeySequence::PortableText));
  QObject *queueShortcut = shortcutFor(QStringLiteral("Ctrl+J"));
  QVERIFY2(prefsShortcut != nullptr, "Preferences shortcut must be registered");
  QVERIFY2(queueShortcut != nullptr, "Ctrl+J shortcut must be registered");
  QObject *prefsHost = window->findChild<QObject *>(QStringLiteral("preferencesDialogHost"));
  QVERIFY2(prefsHost != nullptr, "preferencesDialogHost must exist");
  QObject *queueHost = window->findChild<QObject *>(QStringLiteral("printHostQueueDialogHost"));
  QVERIFY2(queueHost != nullptr, "printHostQueueDialogHost must exist");
  const auto hostDialogVisible = [&](QObject *host) {
    // Both preferencesDialogHost and printHostQueueDialogHost are CxDialogHost
    // Loaders whose instantiated Popup lives on `item`.
    QObject *item = host ? host->property("item").value<QObject *>() : nullptr;
    return item && item->property("visible").toBool();
  };

  for (int page : {tpHome, tpCalibration}) {
    selectTab(page);
    QVERIFY2(enabled(prefsShortcut) && enabled(queueShortcut),
             "the dialog chords are GLOBAL: enabled on every page");
#ifdef Q_OS_MACOS
    QTest::keyClick(window, Qt::Key_P, Qt::ControlModifier);
    QVERIFY(!hostDialogVisible(prefsHost));
#endif
    QTest::keyClick(window, kPreferencesKey, Qt::ControlModifier);
    QTRY_VERIFY_WITH_TIMEOUT(hostDialogVisible(prefsHost), 5000);
    // The open dialog eats the accelerators: no double-open, no steal. The
    // singleton host (objectName lookup) plus the gate above is the whole
    // anti-double-open contract: a second chord cannot conjure a second
    // instance when the chord is disabled and the host is a Loader singleton.
    QVERIFY2(!enabled(prefsShortcut) && !enabled(queueShortcut),
             "Preferences and upload shortcuts must stand down while a dialog holds focus");
    QTest::keyPress(window, Qt::Key_Escape);
    QCoreApplication::processEvents();
    QTest::qWait(80);
    QCoreApplication::processEvents();
    QVERIFY2(!hostDialogVisible(prefsHost), "Esc must close the Preferences dialog");
    fire(queueShortcut);
    QTRY_VERIFY_WITH_TIMEOUT(hostDialogVisible(queueHost), 5000);
    QVERIFY2(!enabled(prefsShortcut) && !enabled(queueShortcut),
             "the queue dialog must eat the accelerators too");
    QTest::keyPress(window, Qt::Key_Escape);
    QCoreApplication::processEvents();
    QTest::qWait(80);
    QCoreApplication::processEvents();
    QVERIFY2(!hostDialogVisible(queueHost), "Esc must close the queue dialog");
  }

  // -- 3. CANVAS: Ctrl+0..7 (Shortcuts.cpp:141-148) are enabled only while
  // Prepare or Preview owns the window; on every other page the gate makes
  // the chords inert. The "default"/"plate" presets re-aim the ACTIVE
  // viewport (verified through its navigator label model, which selectView
  // recomputes from the camera matrix).
  QStringList canvasSequences{QStringLiteral("Ctrl+0"), QStringLiteral("Ctrl+1"),
                              QStringLiteral("Ctrl+2"), QStringLiteral("Ctrl+3"),
                              QStringLiteral("Ctrl+4"), QStringLiteral("Ctrl+5"),
                              QStringLiteral("Ctrl+6"), QStringLiteral("Ctrl+7")};
  QList<QObject *> canvasShortcuts;
  for (const QString &seq : canvasSequences) {
    QObject *sc = shortcutFor(seq);
    QVERIFY2(sc != nullptr, qPrintable(seq + " shortcut must be registered"));
    canvasShortcuts.append(sc);
  }
  for (int page : {tp3DEditor, tpPreview}) {
    selectTab(page);
    for (QObject *sc : canvasShortcuts)
      QVERIFY2(enabled(sc), "canvas chords must be enabled on Prepare/Preview");
  }
  for (int page : {tpDevice, tpHome, tpCalibration, tpProject}) {
    selectTab(page);
    for (QObject *sc : canvasShortcuts)
      QVERIFY2(!enabled(sc),
               "canvas chords must be disabled on non-canvas pages");
  }

  // Real routing on the active viewport: fire Ctrl+3 (front), then Ctrl+0
  // (ViewDefault: oblique plate + zoom-to-bed fit) and Ctrl+7 (ViewPlate:
  // oblique view re-aimed at the current plate with the ZOOM KEPT) on
  // Prepare -- the projected navigator labels are a real camera-state read.
  selectTab(tp3DEditor);
  QList<RhiViewport *> viewports = window->findChildren<RhiViewport *>();
  QVERIFY2(!viewports.isEmpty(), "the shell must host a 3D viewport");
  RhiViewport *prepareViewport = nullptr;
  for (RhiViewport *v : viewports) {
    if (v->property("canvasType").toInt() == 0) { // CanvasView3D
      prepareViewport = v;
      break;
    }
  }
  QVERIFY2(prepareViewport != nullptr, "the shared Prepare viewport must exist");
  const auto labels = [&](RhiViewport *v) {
    return v->property("navigatorLabels").toList();
  };
  fire(shortcutFor(QStringLiteral("Ctrl+3")));
  const QVariantList frontLabels = labels(prepareViewport);
  QVERIFY2(!frontLabels.isEmpty(), "the navigator labels must be populated");
  fire(shortcutFor(QStringLiteral("Ctrl+0")));
  const QVariantList defaultLabels = labels(prepareViewport);
  QVERIFY2(frontLabels != defaultLabels,
           "Ctrl+0 (ViewDefault) must re-aim the active viewport camera");
  fire(shortcutFor(QStringLiteral("Ctrl+1")));
  QVERIFY2(labels(prepareViewport) != defaultLabels,
           "Ctrl+1 (ViewTop) must re-aim the active viewport camera");
  // A label also includes the animated viewport inset. Verify the actual
  // camera pose so a layout change cannot mask a no-op or a spurious refit.
  const auto offset = [&] {
    return prepareViewport->cameraEye() - prepareViewport->cameraTarget();
  };
  fire(shortcutFor(QStringLiteral("Ctrl+0")));
  const QVector3D fittedTarget = prepareViewport->cameraTarget();
  const QVector3D fittedOffset = offset();
  const QVector3D topFront = QVector3D(0, 1, 1).normalized();
  QVERIFY((fittedOffset.normalized() - topFront).length() < 1e-5f);
  prepareViewport->requestZoom(2.f);
  fire(shortcutFor(QStringLiteral("Ctrl+1")));
  const float zoomed = offset().length();
  QVERIFY(zoomed < fittedOffset.length());
  QVERIFY((offset().normalized() - topFront).length() > 0.5f);
  fire(shortcutFor(QStringLiteral("Ctrl+7")));
  float dx, dz;
  PrepareSceneData::plateGridOffset(prepareViewport->currentPlateIndex(),
      prepareViewport->plateCount(), prepareViewport->bedWidth(),
      prepareViewport->bedDepth(), dx, dz);
  const QVector3D plateCenter(prepareViewport->bedOriginX() + prepareViewport->bedWidth() / 2 + dx,
                              0, -(prepareViewport->bedOriginY() + prepareViewport->bedDepth() / 2) + dz);
  QCOMPARE(prepareViewport->cameraTarget(), plateCenter);
  QCOMPARE(offset().length(), zoomed);
  QVERIFY((offset().normalized() - topFront).length() < 1e-5f);
  fire(shortcutFor(QStringLiteral("Ctrl+0")));
  QCOMPARE(prepareViewport->cameraTarget(), fittedTarget);
  QCOMPARE(offset(), fittedOffset);
  // On Preview the same chords route to the PREVIEW canvas slot.
  selectTab(tpPreview);
  RhiViewport *previewViewport = nullptr;
  for (RhiViewport *v : window->findChildren<RhiViewport *>()) {
    if (v->property("canvasType").toInt() == 1) { // CanvasPreview
      previewViewport = v;
      break;
    }
  }
  QVERIFY2(previewViewport != nullptr, "the preview viewport must exist");
  const QVariantList beforePreview = labels(previewViewport);
  fire(shortcutFor(QStringLiteral("Ctrl+3")));
  QVERIFY2(labels(previewViewport) != beforePreview,
           "canvas chords must route to the ACTIVE (preview) viewport");

  // -- 4. PLATER negative gating: with a real model loaded and selected,
  // the edit chords act on Prepare and are dead (enabled=false, state
  // untouched, no clone dialog) on Device/Calibration/Project/Home.
  backend_->setDirtyProjectChoice(2);
  backend_->topbarNewProject();
  QCoreApplication::processEvents();
  const QString modelPath = QDir(tempDir_->path()).filePath(
      QStringLiteral(".stl"));
  QVERIFY(QFile::copy(
      fixturePath(QStringLiteral("third_party/OrcaSlicer/tests/data/test_3mf/Prusa.stl")),
      modelPath));
  QVERIFY(editor->loadFile(modelPath));
  QTRY_COMPARE_WITH_TIMEOUT(editor->property("modelCount").toInt(), 1, 30000);

  // Slice gating both sides: empty project disabled the chord, a loaded
  // model enables it.
  QObject *sliceShortcut = shortcutFor(QStringLiteral("Ctrl+R"));
  QVERIFY2(sliceShortcut != nullptr, "Ctrl+R shortcut must be registered");
  selectTab(tp3DEditor);
  QVERIFY2(enabled(sliceShortcut),
           "Ctrl+R must be enabled once the plate is sliceable");

  editor->selectObject(0);
  QCoreApplication::processEvents();
  QCOMPARE(editor->property("selectedObjectCount").toInt(), 1);
  // The window shortcut must yield to tool-local deletion and never
  // bypass the Prepare page's confirmation for a regular selection.
  auto *project = backend_->findChild<ProjectService *>();
  QVERIFY(project);
  const auto originalId = project->objectStableId(0);
  const int previousGizmo = prepareViewport->gizmoMode();
  prepareViewport->setGizmoMode(RhiViewport::GizmoBrimEars);
  QVERIFY(project->appendObjectBrimPoint(0, 0.f, 0.f, -10.f, 3.f));
  editor->selectAllBrimEarPoints();
  QCOMPARE(project->objectBrimPointCount(0), 1);
  QTest::keyClick(window, Qt::Key_Delete);
  QCOMPARE(project->modelCount(), 1);
  QCOMPARE(project->objectStableId(0), originalId);
  QCOMPARE(project->objectBrimPointCount(0), 0);
  prepareViewport->setGizmoMode(previousGizmo);
  editor->selectObject(0);
  auto *confirm = window->findChild<QObject *>("prepareDeleteConfirm");
  QVERIFY(confirm);
  for (auto key : {Qt::Key_Delete, Qt::Key_Backspace}) {
    QTest::keyClick(window, key);
    QTRY_VERIFY(confirm->property("visible").toBool());
    QTRY_VERIFY(!enabled(shortcutFor(QStringLiteral("Delete"))));
    QCOMPARE(project->modelCount(), 1);
    QVERIFY(QMetaObject::invokeMethod(confirm, "reject"));
    QTRY_VERIFY(!confirm->property("visible").toBool());
    QCOMPARE(project->objectStableId(0), originalId);
  }

  // A real transform edit pushes an undo step; undo leaves one redo pending.
  editor->applyRelativeMove(5.0f, 0.0f, 0.0f);
  QCoreApplication::processEvents();
  QVERIFY(editor->property("canUndo").toBool());
  editor->undo();
  QCoreApplication::processEvents();
  QVERIFY(editor->property("canRedo").toBool());

  const auto editorSnapshot = [&]() {
    return QStringList{
        QString::number(editor->property("objectCount").toInt()),
        QString::number(editor->property("selectedObjectCount").toInt()),
        QString::number(editor->property("hasClipboardContent").toBool()),
        QString::number(editor->property("canUndo").toBool()),
        QString::number(editor->property("canRedo").toBool())}
        .join(QStringLiteral(","));
  };

  // Copy once so the paste chord is armed for the positive leg, then take
  // the untouched-state baseline.
  QObject *copyShortcut = shortcutFor(QStringLiteral("Ctrl+C"));
  QVERIFY2(copyShortcut != nullptr, "Ctrl+C shortcut must be registered");
  QVERIFY(enabled(copyShortcut));
  fire(copyShortcut);
  QCOMPARE(editor->property("hasClipboardContent").toBool(), true);

  const QStringList shortcutsToGate = {
      QStringLiteral("Ctrl+Y"), QStringLiteral("Delete"),
      QStringLiteral("Ctrl+C"), QStringLiteral("Ctrl+V"), QStringLiteral("Ctrl+K"),
      QStringLiteral("Ctrl+A")};
  QList<QObject *> platerShortcuts;
  for (const QString &seq : shortcutsToGate) {
    QObject *sc = shortcutFor(seq);
    QVERIFY2(sc != nullptr, qPrintable(seq + " shortcut must be registered"));
    platerShortcuts.append(sc);
  }
  // The undo chord (`sequences: [StandardKey.Undo]`) encodes its sequence as
  // unmatchable native key codes on this platform, so locate it structurally:
  // the only remaining empty-named, multi-entry, non-Assemble shortcut.
  {
    QObject *undoShortcut = nullptr;
    const QList<QObject *> all =
        window->findChildren<QObject *>(QString(), Qt::FindChildrenRecursively);
    for (QObject *o : all) {
      if (std::strstr(o->metaObject()->className(), "Shortcut") == nullptr)
        continue;
      if (!o->property("sequence").toString().isEmpty())
        continue;
      if (underAssemblePage(o))
        continue;
      const QVariantList rawSeqs = o->property("sequences").value<QVariantList>();
      if (rawSeqs.isEmpty())
        continue;
      bool decodable = false;
      for (const QString &known : QStringList{
               QStringLiteral("Ctrl+Y"), QStringLiteral("Ctrl+Shift+Z"),
               nextSequence, prevSequence, QStringLiteral("Delete")}) {
        if (shortcutMatches(o, known))
          decodable = true;
      }
      if (!decodable) {
        undoShortcut = o;
        break;
      }
    }
    QVERIFY2(undoShortcut != nullptr,
             "the StandardKey.Undo shortcut must be registered");
    platerShortcuts.prepend(undoShortcut);
  }
  QObject *cloneDialog = window->findChild<QObject *>(QStringLiteral("cloneDialog"));
  QVERIFY2(cloneDialog != nullptr, "the Prepare-hosted CloneDialog must exist");

  for (int page : {tpDevice, tpCalibration, tpProject, tpHome}) {
    selectTab(page);
    const QString before = editorSnapshot();
    for (QObject *sc : platerShortcuts)
      QVERIFY2(!enabled(sc),
               qPrintable(QStringLiteral("PLATER chord must be disabled on page %1")
                              .arg(backend_->property("currentPage").toInt())));
    QVERIFY2(!cloneDialog->property("visible").toBool(),
             "Ctrl+K must not open the clone dialog outside Prepare");
    // The snapshot is also re-read after a pump so a deferred (queued) VM
    // side effect would still be caught.
    QTest::qWait(60);
    QCoreApplication::processEvents();
    QCOMPARE(editorSnapshot(), before);
  }

  // Back on Prepare the same chords act normally. The redo pending from the
  // transform edit is consumed FIRST (a paste would push a new undoable
  // command and clear the redo stack): exactly one redo fires.
  selectTab(tp3DEditor);
  for (QObject *sc : platerShortcuts)
    QVERIFY2(enabled(sc),
             "PLATER chords must be enabled on Prepare with a selection");
  QCOMPARE(editor->property("canRedo").toBool(), true);
  QTest::keyClick(window, Qt::Key_Y, Qt::ControlModifier);
  QCOMPARE(editor->property("canRedo").toBool(), false);
  QObject *pasteShortcut = shortcutFor(QStringLiteral("Ctrl+V"));
  QVERIFY(pasteShortcut != nullptr);
  fire(pasteShortcut);
  QTRY_COMPARE_WITH_TIMEOUT(editor->property("objectCount").toInt(), 2, 10000);
  QObject *selectAllShortcut = shortcutFor(QStringLiteral("Ctrl+A"));
  QVERIFY(selectAllShortcut != nullptr);
  editor->selectObject(0);
  QCoreApplication::processEvents();
  QCOMPARE(editor->property("selectedObjectCount").toInt(), 1);
  fire(selectAllShortcut);
  QCOMPARE(editor->property("selectedObjectCount").toInt(), 2);

  // -- 5. Assemble Ctrl+Y vs Prepare redo non-steal: with >=2 objects
  // selected the VISIBLE AssemblePage's Ctrl+Y toggles the assembly measure
  // gizmo (upstream GLGizmoAssembly Ctrl+Y), and once the shell returns to
  // Prepare the HIDDEN AssemblePage keeps its chord disarmed
  // (AssemblePage.qml visible gate) so the Prepare redo is unambiguous.
  QVERIFY(editor->renameObject(0, QStringLiteral("AsmLegA")));
  QVERIFY(editor->renameObject(1, QStringLiteral("AsmLegB")));
  // The name mirror is refreshed by rebuildAndNotify (the same recipe the
  // conflict-banner slot uses after renames).
  editor->rebuildAndNotify();
  QVERIFY(editor->selectObjectsByNames(
      {QStringLiteral("AsmLegA"), QStringLiteral("AsmLegB")}));
  QCoreApplication::processEvents();
  QCOMPARE(editor->property("selectedObjectCount").toInt(), 2);
  backend_->requestChangeViewMode(2); // ViewAssemble (canvasType 2)
  QCoreApplication::processEvents();
  QTest::qWait(120);
  QCoreApplication::processEvents();
  QCOMPARE(editor->property("assemblyMeasureGizmoActive").toBool(), false);
  // Locate the AssemblePage via the Plater's assemblePageRef alias (the
  // composite QML class name is not a stable lookup key).
  QQuickItem *assemblePageItem = nullptr;
  for (QQuickItem *it : window->findChildren<QQuickItem *>(QString(), Qt::FindChildrenRecursively)) {
    if (std::strstr(it->metaObject()->className(), "Plater") == nullptr)
      continue;
    assemblePageItem = qobject_cast<QQuickItem *>(
        it->property("assemblePageRef").value<QObject *>());
    if (assemblePageItem)
      break;
  }
  QVERIFY2(assemblePageItem != nullptr, "the AssemblePage must exist in Plater");
  QVERIFY2(assemblePageItem->isVisible(), "the assemble view must be visible");
  QObject *assembleCtrlY = nullptr;
  // The QML Shortcut objects parent OUTSIDE the declaring item, so identify
  // the AssemblePage's own chord by its single-entry sequence list (the
  // window-level Prepare redo carries the [Ctrl+Y, Ctrl+Shift+Z] pair).
  const QList<QObject *> windowChildren =
      window->findChildren<QObject *>(QString(), Qt::FindChildrenRecursively);
  for (QObject *o : windowChildren) {
    if (std::strstr(o->metaObject()->className(), "Shortcut") == nullptr)
      continue;
    const QVariantList seqs = o->property("sequences").value<QVariantList>();
    if (shortcutMatches(o, QStringLiteral("Ctrl+Y")) && seqs.size() == 1) {
      assembleCtrlY = o;
      break;
    }
  }
  QVERIFY2(assembleCtrlY != nullptr, "AssemblePage must own a Ctrl+Y shortcut");
  QVERIFY2(enabled(assembleCtrlY),
           "the AssemblePage Ctrl+Y must be armed while the page is visible");
  // Exercise Qt's shortcut resolver: invoking activated() directly would
  // also succeed when both the hidden redo and visible gizmo own the chord.
  QTest::keyClick(window, Qt::Key_Y, Qt::ControlModifier);
  QTRY_VERIFY(editor->assemblyMeasureGizmoActive());
  QTest::keyClick(window, Qt::Key_Y, Qt::ControlModifier);
  QTRY_VERIFY(!editor->assemblyMeasureGizmoActive());

  // Back on Prepare: the hidden AssemblePage chord is disarmed...
  selectTab(tp3DEditor);
  QVERIFY2(!enabled(assembleCtrlY),
           "the HIDDEN AssemblePage must NOT keep Ctrl+Y armed");
  QCOMPARE(editor->property("assemblyMeasureGizmoActive").toBool(), false);

  // -- 6. Text focus yield: with a sidebar text field holding focus,
  // Ctrl+A selects the FIELD text (real keys, item-level handling) and the
  // object select-all/copy chords stand down -- the object selection and
  // the clipboard stay untouched.
  editor->selectObject(0);
  QCoreApplication::processEvents();
  QCOMPARE(editor->property("selectedObjectCount").toInt(), 1);
  // Fresh clipboard for the yield leg: the earlier copy armed it, undo the
  // arming by starting from the VM state (hasClipboardContent is a service
  // flag, so assert the DELTA around the leg instead).
  const bool clipboardBefore = editor->property("hasClipboardContent").toBool();
  QQuickItem *textField = nullptr;
  for (QQuickItem *it : window->findChildren<QQuickItem *>(QString(),
                                                           Qt::FindChildrenRecursively)) {
    if (!it->isVisible() || it->width() <= 0.0)
      continue;
    if (std::strstr(it->metaObject()->className(), "TextField") == nullptr
        && it->property("cursorPosition").isNull())
      continue;
    if (it->property("readOnly").isValid() && it->property("readOnly").toBool())
      continue;
    textField = it;
    break;
  }
  QVERIFY2(textField != nullptr, "no editable TextField found in the shell");
  textField->setProperty("text", QStringLiteral("yield leg"));
  // Only a field whose text actually sticks is a usable yield target (some
  // candidates are bound displays).
  if (textField->property("text").toString() != QStringLiteral("yield leg")) {
    textField = nullptr;
    for (QQuickItem *it : window->findChildren<QQuickItem *>(QString(),
                                                             Qt::FindChildrenRecursively)) {
      if (!it->isVisible() || it->width() <= 0.0)
        continue;
      if (std::strstr(it->metaObject()->className(), "TextField") == nullptr
          && it->property("cursorPosition").isNull())
        continue;
      if (it->property("readOnly").isValid() && it->property("readOnly").toBool())
        continue;
      it->setProperty("text", QStringLiteral("yield leg"));
      if (it->property("text").toString() == QStringLiteral("yield leg")) {
        textField = it;
        break;
      }
    }
  }
  QVERIFY2(textField != nullptr, "no editable TextField with writable text found");
  textField->forceActiveFocus();
  QCoreApplication::processEvents();
  // Re-assert the probe text AFTER the focus change (a text binding may
  // re-evaluate when focus moves), then select through the field itself.
  textField->setProperty("text", QStringLiteral("yield leg"));
  QCoreApplication::processEvents();
  QCOMPARE(window->property("textEditHoldFocus").toBool(), true);
  QVERIFY2(!enabled(copyShortcut) && !enabled(selectAllShortcut),
           "Ctrl+C/Ctrl+A must stand down while a text field holds focus");
  QCOMPARE(editor->property("selectedObjectCount").toInt(), 1);
  // The field keeps its own edit ability while the object chords stand down
  // (the field's selectAll is the same edit the platform Ctrl/Cmd+A runs
  // inside the focused text item; synthetic key -> QQuickShortcut matching
  // is framework, see speedDialSpaceRouting).
  QVERIFY(QMetaObject::invokeMethod(textField, "selectAll"));
  QTRY_VERIFY_WITH_TIMEOUT(!textField->property("selectedText").toString().isEmpty(),
                           3000);
  QCOMPARE(textField->property("selectedText").toString(),
           QStringLiteral("yield leg"));
  QCOMPARE(editor->property("selectedObjectCount").toInt(), 1);
  QVERIFY(QMetaObject::invokeMethod(textField, "copy"));
  QCoreApplication::processEvents();
  QCOMPARE(editor->property("hasClipboardContent").toBool(), clipboardBefore);
  QVERIFY(!enabled(shortcutFor(QStringLiteral("Delete"))));
  const int objectsBeforeEdit = project->modelCount();
  QTest::keyClick(window, Qt::Key_Backspace);
  QCOMPARE(textField->property("text").toString(), QString());
  QCOMPARE(project->modelCount(), objectsBeforeEdit);
  QVERIFY(!confirm->property("visible").toBool());
  // Yield the focus back: the chords re-arm and object copy works.
  textField->setProperty("focus", false);
  prepareViewport->forceActiveFocus();
  QCoreApplication::processEvents();
  QCOMPARE(window->property("textEditHoldFocus").toBool(), false);
  QVERIFY(enabled(copyShortcut));
  editor->selectObject(0);
  QCoreApplication::processEvents();
  fire(copyShortcut);
  QCOMPARE(editor->property("hasClipboardContent").toBool(), true);

  // Clean up the shared workspace for later slots.
  backend_->setDirtyProjectChoice(2);
  backend_->topbarNewProject();
  QCoreApplication::processEvents();
  QTest::qWait(60);
  QCoreApplication::processEvents();
  QVERIFY2(scriptErrors.messages().isEmpty(),
           qPrintable(QStringLiteral("QML script errors: %1")
                          .arg(scriptErrors.messages().join(QStringLiteral("; ")))));
  releaseMainWindow(window);
}

// 5.2 batch C (section 2.3 measure, window level): the REAL PreparePage measure
// chain. RhiViewport emits measurePickRequested; the PrepareViewportBridge
// Connections forwards it opaquely to EditorViewModel::pickMeasureFeatureAt
// (no ray math in QML), and measureHoverLeft forwards to
// clearMeasureReadout. The test drives the REAL signal chain in the shell
// window (gizmo armed like the GLToolbars write path) and asserts the VM
// state a user's hover/clicks produce: kind/position on hit, a valid
// two-click readout, cleared on hover-leave -- zero QML script errors.
void QmlInteractiveUiTests::measureViewportSignalChainRealWindow()
{
  QmlScriptErrorCapture scriptErrors;
  QQuickWindow *window = loadMainWindow();
  QVERIFY(window != nullptr);
  auto *editor = qobject_cast<EditorViewModel *>(
      backend_->property("editorViewModel").value<QObject *>());
  QVERIFY(editor != nullptr);

  // Clean project + a real cube (the same fixture recipe the other window
  // slots use).
  backend_->setDirtyProjectChoice(2);
  backend_->topbarNewProject();
  QCoreApplication::processEvents();
  // Use the same 20 mm geometry as the service and view-model tests.
  const QString modelPath = QDir(tempDir_->path()).filePath(
      QStringLiteral("measure_chain.obj"));
  QVERIFY(QFile::copy(
      fixturePath(QStringLiteral("third_party/OrcaSlicer/tests/data/20mm_cube.obj")),
      modelPath));
  QVERIFY(editor->loadFile(modelPath));
  QTRY_COMPARE_WITH_TIMEOUT(editor->property("modelCount").toInt(), 1, 30000);

  const int tp3DEditor = backend_->property("tp3DEditor").toInt();
  backend_->requestSelectTab(tp3DEditor);
  QCoreApplication::processEvents();
  QTest::qWait(120);
  QCoreApplication::processEvents();

  RhiViewport *viewport = nullptr;
  for (RhiViewport *v : window->findChildren<RhiViewport *>()) {
    if (v->property("canvasType").toInt() == 0) { // CanvasView3D
      viewport = v;
      break;
    }
  }
  QVERIFY2(viewport != nullptr, "the shared Prepare viewport must exist");
  // The last tool must stay visible and clickable even at the minimum
  // supported window width. The left edge must not cover the sidebar.
  editor->selectObject(0);
  auto *strip = window->findChild<QQuickItem *>(QStringLiteral("prepareActionToolbar"));
  auto *measure = window->findChild<QQuickItem *>(QStringLiteral("prepareMeasureButton"));
  QVERIFY(strip && measure && strip->parentItem());
  const auto stripFits = [&] {
    const QRectF bounds = strip->mapRectToItem(strip->parentItem(), strip->boundingRect());
    return bounds.width() > 0 && strip->parentItem()->boundingRect().contains(bounds);
  };
  window->resize(1920, 900);
  QTRY_VERIFY(stripFits() && strip->scale() == 1);
  window->resize(window->minimumWidth(), 900);
  QTRY_VERIFY(stripFits() && strip->scale() < 1);
  auto *scroll = window->findChild<QQuickItem *>(QStringLiteral("prepareToolbarViewport"));
  QVERIFY(scroll && scroll->parentItem() && scroll->clip());
  QCOMPARE(scroll->parentItem()->property("viewport3d").value<QObject *>(), viewport);
  QVERIFY(scroll->setProperty("contentX", scroll->property("contentWidth").toReal() - scroll->width()));
  QTRY_VERIFY(scroll->boundingRect().contains(measure->mapRectToItem(scroll, measure->boundingRect())));
  QTRY_VERIFY(measure->isEnabled());
  QSignalSpy clicked(measure, SIGNAL(clicked()));
  QVERIFY(clickItemCenter(window, measure));
  QCOMPARE(clicked.size(), 1);
  QCOMPARE(viewport->property("gizmoMode").toInt(), int(RhiViewport::GizmoMeasure));

  // Click A through the REAL QML chain: PrepareViewportBridge forwards
  // measurePickRequested -> editorVm.pickMeasureFeatureAt (Shift held =>
  // PointSelection, the raw hit is the feature).
  // Hit the face interior in render coordinates, including the local mesh offset.
  const auto center = editor->projectService_->rawModel()->objects.at(0)->instance_bounding_box(0).center();
  const QVector3D rayA(float(center.x()), 200.f, -float(center.y()));
  const QVector3D rayB = rayA + QVector3D(2.f, 0.f, 0.f);
  const QVector3D down(0.0f, -1.0f, 0.0f);
  QVERIFY(QMetaObject::invokeMethod(viewport, "measurePickRequested",
                                    Q_ARG(QVector3D, rayA), Q_ARG(QVector3D, down),
                                    Q_ARG(int, 0), Q_ARG(bool, true)));
  QCoreApplication::processEvents();
  QTRY_COMPARE_WITH_TIMEOUT(editor->property("measureHoverFeatureKind").toInt(),
                            int(OWzx::FeatureKind::Point), 5000);
  const QVector3D pointA =
      editor->property("measureHoverWorldPosition").value<QVector3D>();
  QVERIFY2(!pointA.isNull(),
           qPrintable(QStringLiteral("the hover anchor must be the raw hit, got %1,%2,%3")
                          .arg(pointA.x()).arg(pointA.y()).arg(pointA.z())));
  QCOMPARE(editor->property("measureReadoutValid").toBool(), false);

  // Click B: the two-click A/B flow produces the readout through the same
  // chain -- the raw hits are 2mm apart.
  QVERIFY(QMetaObject::invokeMethod(viewport, "measurePickRequested",
                                    Q_ARG(QVector3D, rayB), Q_ARG(QVector3D, down),
                                    Q_ARG(int, 0), Q_ARG(bool, true)));
  QCoreApplication::processEvents();
  QTRY_COMPARE_WITH_TIMEOUT(editor->property("measureReadoutValid").toBool(), true, 5000);
  QCOMPARE(editor->property("measureDirectDistance").toFloat(), 2.0f);

  // Hover leave: the bridge forwards measureHoverLeft ->
  // clearMeasureReadout -- hover anchor and readout both reset.
  QVERIFY(QMetaObject::invokeMethod(viewport, "measureHoverLeft"));
  QCoreApplication::processEvents();
  QTRY_COMPARE_WITH_TIMEOUT(editor->property("measureHoverFeatureKind").toInt(), 0, 5000);
  QCOMPARE(editor->property("measureReadoutValid").toBool(), false);

  // Restore the default gizmo and clean up the shared workspace.
  viewport->setGizmoMode(int(RhiViewport::GizmoMove));
  backend_->setDirtyProjectChoice(2);
  backend_->topbarNewProject();
  QCoreApplication::processEvents();
  QTest::qWait(60);
  QCoreApplication::processEvents();
  QVERIFY2(scriptErrors.messages().isEmpty(),
           qPrintable(QStringLiteral("QML script errors: %1")
                          .arg(scriptErrors.messages().join(QStringLiteral("; ")))));
  releaseMainWindow(window);
}

void QmlInteractiveUiTests::viewportToolbarClearsTopbarAndAiSidebar()
{
  dismissInheritedNotifications();
  QmlScriptErrorCapture scriptErrors;
  auto *settings = backend_->settingsViewModel();
  QVERIFY(settings != nullptr);
  const auto prevEnabled = settings->property("aiEnabled");
  const auto cleanup = qScopeGuard([&] {
    settings->setProperty("aiEnabled", prevEnabled);
  });

  QQuickWindow *window = loadMainWindow();
  QVERIFY(window != nullptr);
  // Enter Prepare so the deferred Plater (and its GLToolbars strip) exists.
  backend_->requestSelectTab(backend_->property("tp3DEditor").toInt());
  QQuickItem *strip = nullptr;
  QTRY_VERIFY_WITH_TIMEOUT(
      (strip = window->findChild<QQuickItem *>(QStringLiteral("prepareActionToolbar"))) != nullptr,
      30000);
  QVERIFY(strip && strip->parentItem());
  auto *barViewport = window->findChild<QQuickItem *>(QStringLiteral("prepareToolbarViewport"));
  QVERIFY(barViewport && barViewport->clip() && barViewport->property("contentWidth").isValid());

  // Open the AI chat overlay the way the shell does (aiControlActive gates
  // the entry, the window property flips it open like the topbar toggle).
  settings->setProperty("aiEnabled", true);
  window->setProperty("aiChatOpen", true);
  QTRY_VERIFY_WITH_TIMEOUT(window->property("aiChatOpen").toBool(), 5000);
  // The overlay is the ChatSidebar Loader itself (main.qml anchors it right
  // below the 70px chrome with width 360); find it by its source url, not by
  // climbing parents (the shell Rectangle wraps it and spans the window).
  const auto findChatOverlay = [&]() -> QQuickItem * {
    const auto items = window->findChildren<QQuickItem *>();
    for (QQuickItem *candidate : items)
      if (candidate->property("source").toUrl().toString().endsWith(QLatin1String("ChatSidebar.qml"))
          && candidate->property("item").value<QObject *>() != nullptr
          && candidate->isVisible())
        return candidate;
    return nullptr;
  };
  QQuickItem *chatPanel = nullptr;
  QTRY_VERIFY_WITH_TIMEOUT((chatPanel = findChatOverlay()) != nullptr, 10000);
  QVERIFY2(chatPanel != nullptr, "the AI chat overlay loader must load");

  constexpr int kChromeHeight = 70; // main.qml prepareChromeHeight
  const auto assertClear = [&](int width, int height, bool chatOpen) {
    window->resize(width, height);
    QCoreApplication::processEvents();
    QTest::qWait(80);
    QCoreApplication::processEvents();
    const QRectF stripWin =
        barViewport->mapRectToItem(window->contentItem(), barViewport->boundingRect());
    QVERIFY2(stripWin.width() > 0,
             qPrintable(QStringLiteral("strip vanished at %1x%2").arg(width).arg(height)));
    // Closing the chat unloads the Loader item, so the overlay probe runs
    // only while the panel is alive.
    if (chatOpen) {
      const QRectF chatWin =
          chatPanel->mapRectToItem(window->contentItem(), chatPanel->boundingRect());
      QVERIFY2(!stripWin.intersects(chatWin),
               qPrintable(QStringLiteral("viewport toolbar %1,%2+%3x%4 overlaps the AI chat "
                                        "overlay %5,%6+%7x%8 at %9x%10")
                              .arg(stripWin.x()).arg(stripWin.y()).arg(stripWin.width())
                              .arg(stripWin.height()).arg(chatWin.x()).arg(chatWin.y())
                              .arg(chatWin.width()).arg(chatWin.height())
                              .arg(width).arg(height)));
    }
    QVERIFY2(stripWin.top() >= kChromeHeight - 1,
             qPrintable(QStringLiteral("viewport toolbar top %1 climbs into the topbar at %2x%3")
                            .arg(stripWin.top()).arg(width).arg(height)));
    QVERIFY(strip->scale() >= 0.8);
    // A clipped row can be wider than the view, but both ends must scroll
    // fully into it. Test mapped bounds after applying the actual QML scale.
    const qreal end = barViewport->property("contentWidth").toReal() - barViewport->width();
    QVERIFY(barViewport->setProperty("contentX", end));
    QVERIFY(strip->mapRectToItem(barViewport, strip->boundingRect()).right() <= barViewport->width() + 0.01);
    QVERIFY(barViewport->setProperty("contentX", 0.0));
    QVERIFY(strip->mapRectToItem(barViewport, strip->boundingRect()).left() >= -0.01);
    const QRectF local = strip->mapRectToItem(strip->parentItem(), strip->boundingRect());
    QVERIFY2(strip->parentItem()->boundingRect().contains(local),
             qPrintable(QStringLiteral("strip escapes its viewport at %1x%2").arg(width)
                            .arg(height)));
  };

  assertClear(1440, 900, true);
  assertClear(1100, 720, true); // the shell minimum

  // Chat closed: no overlay remains, the strip centers in the full viewport
  // (the Loader unloads the chat item, so the overlay probe stays off).
  window->setProperty("aiChatOpen", false);
  QTRY_VERIFY_WITH_TIMEOUT(!window->property("aiChatOpen").toBool(), 5000);
  assertClear(1440, 900, false);
  assertClear(1920, 900, false);
  QCOMPARE(strip->scale(), 1.0);

  if (qEnvironmentVariable("OWZX_UI_VISUAL_MATRIX") == QLatin1String("1"))
    runVisualAcceptanceMatrix(window);

  settings->setProperty("aiEnabled", prevEnabled);
  QVERIFY2(scriptErrors.messages().isEmpty(),
           qPrintable(QStringLiteral("QML script errors: %1")
                          .arg(scriptErrors.messages().join(QStringLiteral("; ")))));
  releaseMainWindow(window);
}

void QmlInteractiveUiTests::aiChatDrawerResizeHandleClampsAndKeepsToolbarClear()
{
  dismissInheritedNotifications();
  QmlScriptErrorCapture scriptErrors;
  auto *settings = backend_->settingsViewModel();
  QVERIFY(settings != nullptr);
  const auto prevEnabled = settings->property("aiEnabled");
  const int previousWidth = backend_->sidebarWidth();
  const bool previousCollapse = backend_->sidebarCollapsed();
  const auto cleanup = qScopeGuard([&] {
    settings->setProperty("aiEnabled", prevEnabled);
    backend_->requestSetSidebarWidth(previousWidth);
    backend_->requestSetSidebarCollapsed(previousCollapse);
  });
  backend_->requestSetSidebarWidth(392);
  backend_->requestSetSidebarCollapsed(false);
  QSignalSpy widthChanges(backend_, &BackendContext::sidebarWidthChanged);
  QSignalSpy collapseChanges(backend_, &BackendContext::sidebarCollapsedChanged);

  QQuickWindow *window = loadMainWindow();
  QVERIFY(window != nullptr);
  const auto closeWindow = qScopeGuard([&] { releaseMainWindow(window); });
  // Enter Prepare so the floating viewport toolbar strip exists.
  backend_->requestSelectTab(backend_->property("tp3DEditor").toInt());
  QQuickItem *strip = nullptr;
  QTRY_VERIFY_WITH_TIMEOUT(
      (strip = window->findChild<QQuickItem *>(QStringLiteral("prepareActionToolbar"))) != nullptr,
      30000);
  QVERIFY(strip && strip->parentItem());
  auto *barViewport = window->findChild<QQuickItem *>(QStringLiteral("prepareToolbarViewport"));
  QVERIFY(barViewport && barViewport->clip() && barViewport->property("contentWidth").isValid());

  settings->setProperty("aiEnabled", true);
  window->setProperty("aiChatOpen", true);
  QTRY_VERIFY_WITH_TIMEOUT(window->property("aiChatOpen").toBool(), 5000);

  // The overlay is the ChatSidebar Loader itself (main.qml anchors it right
  // below the 70px chrome); width follows root.aiChatWidth clamped per window.
  const auto findChatLoader = [&]() -> QQuickItem * {
    const auto items = window->findChildren<QQuickItem *>();
    for (QQuickItem *candidate : items)
      if (candidate->property("source").toUrl().toString().endsWith(QLatin1String("ChatSidebar.qml"))
          && candidate->property("item").value<QObject *>() != nullptr && candidate->isVisible())
        return candidate;
    return nullptr;
  };
  QQuickItem *chatPanel = nullptr;
  QTRY_VERIFY_WITH_TIMEOUT((chatPanel = findChatLoader()) != nullptr, 10000);
  const auto loaderWidth = [&]() -> qreal {
    return chatPanel->width();
  };
  QCOMPARE(loaderWidth(), 360.0); // default drawer width

  QQuickItem *handle = nullptr;
  QTRY_VERIFY_WITH_TIMEOUT(
      (handle = window->findChild<QQuickItem *>(QStringLiteral("aiChatResizeHandle"))) != nullptr,
      5000);
  QVERIFY(handle && handle->isVisible());

  auto *expand = window->findChild<QQuickItem *>(QStringLiteral("prepareExpandSidebar"));
  auto *first = window->findChild<QQuickItem *>(QStringLiteral("prepareAddModelButton"));
  auto *last = window->findChild<QQuickItem *>(QStringLiteral("prepareMeasureButton"));
  QVERIFY(expand && first && last);
  // Keep exact containment throughout the drag, including the change from
  // a scrolling row to fractional fit when the settings dock retracts.
  const auto checkContent = [&](const char *phase) {
    auto *content = strip->parentItem();
    const auto local = strip->mapRectToItem(content, strip->boundingRect());
    QVERIFY2(barViewport->width() > 0 && local.width() > 0, phase);
    QVERIFY2(strip->scale() >= 0.8 && strip->scale() <= 1, phase);
    QVERIFY2(content->boundingRect().contains(local),
             qPrintable(QStringLiteral("%1 drawer=%2 scale=%3 left=%4 right=%5 content=%6")
                 .arg(phase).arg(loaderWidth()).arg(strip->scale(), 0, 'g', 17)
                 .arg(local.left(), 0, 'g', 17).arg(local.right(), 0, 'g', 17)
                 .arg(content->width(), 0, 'g', 17)));
  };

  // Strip-vs-overlay intersection probe (same contract as
  // viewportToolbarClearsTopbarAndAiSidebar), evaluated at whatever the
  // drawer width currently is.
  const auto assertToolbarClear = [&](const char *phase) {
    QCoreApplication::processEvents();
    QTest::qWait(80);
    QCoreApplication::processEvents();
    const QRectF stripWin =
        barViewport->mapRectToItem(window->contentItem(), barViewport->boundingRect());
    QVERIFY2(stripWin.width() > 0, phase);
    checkContent(phase);
    const qreal end = barViewport->property("contentWidth").toReal() - barViewport->width();
    QVERIFY2(end >= 0, phase);
    QVERIFY(barViewport->setProperty("contentX", end));
    QVERIFY2(barViewport->boundingRect().contains(
                 last->mapRectToItem(barViewport, last->boundingRect())), phase);
    QVERIFY(barViewport->setProperty("contentX", 0.0));
    QVERIFY2(barViewport->boundingRect().contains(
                 first->mapRectToItem(barViewport, first->boundingRect())), phase);
    const QRectF chatWin =
        chatPanel->mapRectToItem(window->contentItem(), chatPanel->boundingRect());
    QVERIFY2(chatWin.width() >= 320,
             qPrintable(QStringLiteral("%1: chat overlay narrowed to %2")
                            .arg(phase).arg(chatWin.width())));
    QVERIFY2(!stripWin.intersects(chatWin),
             qPrintable(QStringLiteral("%1: viewport toolbar %2,%3+%4x%5 overlaps the widened "
                                      "AI chat overlay %6,%7+%8x%9")
                            .arg(phase)
                            .arg(stripWin.x()).arg(stripWin.y()).arg(stripWin.width())
                            .arg(stripWin.height())
                            .arg(chatWin.x()).arg(chatWin.y()).arg(chatWin.width())
                            .arg(chatWin.height())));
  };

  // Real drag on the left-edge handle: press at its center, move left in
  // steps, release. Each step lets the shell apply the width so the handle
  // rides its moving edge exactly like under a user's pointer.
  const auto dragHandle = [&](qreal dx, int steps) {
    const QPointF center = handle->mapToScene(
        QPointF(handle->width() * 0.5, handle->height() * 0.5));
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, center.toPoint());
    QCoreApplication::processEvents();
    for (int step = 1; step <= steps; ++step) {
      QTest::mouseMove(window,
                       QPointF(center.x() + dx * step / steps, center.y()).toPoint());
      QCoreApplication::processEvents();
      checkContent("drag event");
      QTest::qWait(40);
      checkContent("drag frame");
    }
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier,
                        QPointF(center.x() + dx, center.y()).toPoint());
    QCoreApplication::processEvents();
    QTest::qWait(60);
  };

  assertToolbarClear("initial 360");
  QVERIFY(!expand->isVisible());
  // Drag left 120 px in 6 steps: the drawer widens to exactly 480.
  dragHandle(-120, 6);
  QTRY_VERIFY_WITH_TIMEOUT(loaderWidth() > 400, 5000);
  QCOMPARE(loaderWidth(), 480.0);
  assertToolbarClear("widened 480");
  QVERIFY(expand->isVisible());
  QVERIFY(strip->scale() > 0.8 && strip->scale() < 1.0);
  QVERIFY(!barViewport->property("interactive").toBool());

  // Drag far past the window bound: clamps at max(360, min(780, 55% width))
  // -- 780 on the 1440px harness viewport.
  dragHandle(-1200, 6);
  QTRY_VERIFY_WITH_TIMEOUT(loaderWidth() > 480, 5000);
  QCOMPARE(loaderWidth(),
           qreal(qMax(360, qMin(780, qRound(window->width() * 0.55)))));
  assertToolbarClear("max clamp");
  QVERIFY(expand->isVisible() && barViewport->property("interactive").toBool());

  // Drag right well past the minimum: clamps at 320.
  dragHandle(1200, 6);
  QTRY_VERIFY_WITH_TIMEOUT(loaderWidth() < 400, 5000);
  QCOMPARE(loaderWidth(), 320.0);
  assertToolbarClear("min clamp");
  QVERIFY(!expand->isVisible());

  // Double-click resets the drawer to 360.
  const QPointF center = handle->mapToScene(
      QPointF(handle->width() * 0.5, handle->height() * 0.5));
  QTest::mouseDClick(window, Qt::LeftButton, Qt::NoModifier, center.toPoint());
  QCoreApplication::processEvents();
  QTest::qWait(80);
  QCOMPARE(loaderWidth(), 360.0);
  assertToolbarClear("reset 360");
  QVERIFY(!expand->isVisible());
  QCOMPARE(widthChanges.count(), 0);
  QCOMPARE(collapseChanges.count(), 0);

  QVERIFY2(scriptErrors.messages().isEmpty(),
           qPrintable(QStringLiteral("QML script errors: %1")
                          .arg(scriptErrors.messages().join(QStringLiteral("; ")))));
}

void QmlInteractiveUiTests::mcpApprovalRequiresAnExplicitAnswer()
{
  QmlScriptErrorCapture errors;
  auto *hidden = loadMainWindow();
  QVERIFY(hidden);
  const auto closeHidden = qScopeGuard([&] { releaseMainWindow(hidden); });
  hidden->hide();
  auto *window = loadMainWindow();
  QVERIFY(window);
  const auto cleanup = qScopeGuard([&] { releaseMainWindow(window); });
  auto *gate = qobject_cast<OWzx::McpToolConfirmation *>(backend_->mcpConfirmation());
  QVERIFY(gate);
  const auto find = [&](const char *name) {
    return namedVisualChild(window->contentItem(), QString::fromLatin1(name));
  };
  const QString details = "/test/folder/<b>literal</b>/" + QString(90, 'a') + ".3mf";
  int count = 0;
  bool granted = false;
  const auto request = [&](QObject *owner) {
    gate->request(owner, "Save", details, [&](bool answer) {
      ++count;
      granted = answer;
    });
  };
  QObject requestOwner;
  // The first window was hidden. Wait for the second window to own
  // keyboard focus before testing the dialog's default deny action.
  window->requestActivate();
  QTRY_VERIFY(window->isActive());
  request(&requestOwner);
  QTRY_VERIFY(find("mcpDeny") && find("mcpDeny")->hasActiveFocus());
  QCOMPARE(count, 0);
  QVERIFY(find("mcpApprovalDetails"));
  QCOMPARE(find("mcpApprovalDetails")->property("text").toString(), details);
  QCOMPARE(find("mcpApprovalDetails")->property("textFormat").toInt(), int(Qt::PlainText));
  QTest::keyClick(window, Qt::Key_Escape);
  QTRY_COMPARE(count, 1);
  QVERIFY(!granted);
  QTRY_VERIFY(!find("mcpDeny") || !find("mcpDeny")->isVisible());
  request(&requestOwner);
  QTRY_VERIFY(find("mcpDeny") && find("mcpDeny")->hasActiveFocus());
  QTRY_VERIFY(find("mcpAllow") && find("mcpAllow")->isVisible());
  QCOMPARE(count, 1);
  QVERIFY(clickItemCenter(window, find("mcpAllow")));
  QTRY_COMPARE(count, 2);
  QVERIFY(granted);
  QTRY_VERIFY(!find("mcpAllow") || !find("mcpAllow")->isVisible());
  {
    QObject disconnected;
    request(&disconnected);
    QTRY_VERIFY(find("mcpDeny") && find("mcpDeny")->hasActiveFocus());
  }
  QTRY_COMPARE(count, 3);
  QVERIFY(!granted);
  QTRY_VERIFY(!find("mcpAllow") || !find("mcpAllow")->isVisible());
  request(&requestOwner);
  QTRY_VERIFY(find("mcpDeny") && find("mcpDeny")->hasActiveFocus());
  QCOMPARE(count, 3);
  window->hide();
  QTRY_COMPARE(count, 4);
  QVERIFY(!granted);
  // With both shells hidden, reject synchronously without queuing a dialog.
  request(&requestOwner);
  QCOMPARE(count, 5);
  QVERIFY(!granted);
  QVERIFY2(errors.messages().isEmpty(), qPrintable(errors.messages().join('\n')));
}

void QmlInteractiveUiTests::aiLiveActivityThinkingAndDraftCardsFlow()
{
  dismissInheritedNotifications();
  QmlScriptErrorCapture scriptErrors;

  auto *settings = backend_->settingsViewModel();
  auto *aiVm = backend_->aiViewModel();
  auto *aiRuntime = backend_->findChild<OWzx::NativeAiAgentRuntime *>();
  QVERIFY(settings && aiVm && aiRuntime);

  const auto prevEnabled = settings->property("aiEnabled");
  const auto prevUrl = settings->property("aiBaseUrl");
  const auto prevModel = settings->property("aiModel");
  const auto prevKey = settings->property("aiApiKey");
  const auto prevDirtyChoice = backend_->dirtyProjectChoice();

  QQuickWindow *window = loadMainWindow();
  QVERIFY(window != nullptr);
  const auto cleanup = qScopeGuard([&] {
    aiRuntime->setRequestSenderForTest({});
    QMetaObject::invokeMethod(aiVm, "clearHistory");
    backend_->setDirtyProjectChoice(2);
    backend_->topbarNewProject();
    backend_->setDirtyProjectChoice(prevDirtyChoice);
    window->setProperty("aiChatOpen", false);
    settings->setProperty("aiEnabled", prevEnabled);
    settings->setProperty("aiBaseUrl", prevUrl);
    settings->setProperty("aiModel", prevModel);
    settings->setProperty("aiApiKey", prevKey);
    releaseMainWindow(window);
  });

  const auto find = [&](const QString &name) {
    return namedVisualChild(window->contentItem(), name);
  };

  // Clean workspace + enabled AI + open drawer. The loopback /v1/messages
  // base keeps the runtime keyless-configured (Anthropic protocol) so the
  // staged SSE sender below needs no credentials.
  backend_->setDirtyProjectChoice(2);
  backend_->topbarNewProject();
  settings->setProperty("aiEnabled", true);
  settings->setProperty("aiBaseUrl", QStringLiteral("http://127.0.0.1:8080/v1/messages"));
  settings->setProperty("aiModel", QStringLiteral("glm-5.3-flash"));
  QMetaObject::invokeMethod(aiVm, "clearHistory");
  window->setProperty("aiChatOpen", true);
  QTRY_VERIFY_WITH_TIMEOUT(window->property("aiChatOpen").toBool(), 5000);
  QTRY_VERIFY_WITH_TIMEOUT(find(QStringLiteral("aiChatCloseButton")) != nullptr, 5000);

  // Staged sender: each round-1 SSE stage lands on its own event-loop turn so
  // the QML side repaints between thinking / drafting / executing phases.
  int round = 0;
  auto *runtimeForTimers = aiRuntime;
  const QString bigArgs = QStringLiteral("{\"detail\":true,\"note\":\"%1\"}")
                              .arg(QString(2600, QLatin1Char('x')));
  const QByteArray draftArgsChunk =
      "event: content_block_delta\n"
      "data: {\"type\":\"content_block_delta\",\"index\":1,\"delta\":{\"type\":\"input_json_delta\",\"partial_json\":\""
      + bigArgs.toUtf8().replace("\\", "\\\\").replace("\"", "\\\"") + "\"}}\n\n";
  const QList<QByteArray> round1Chunks = {
      // Stage A: thinking streams.
      "event: content_block_start\n"
      "data: {\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"thinking\",\"thinking\":\"\"}}\n\n"
      "event: content_block_delta\n"
      "data: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"thinking_delta\",\"thinking\":\"先想形状与比例\"}}\n\n",
      // Stage B: the tool name arrives -> live drafting card opens.
      "event: content_block_start\n"
      "data: {\"type\":\"content_block_start\",\"index\":1,\"content_block\":{\"type\":\"tool_use\",\"id\":\"tu_ui1\",\"name\":\"get_app_state\",\"input\":{}}}\n\n",
      // Stage C/D: the argument JSON streams in two big partials.
      draftArgsChunk,
      "event: content_block_delta\n"
      "data: {\"type\":\"content_block_delta\",\"index\":1,\"delta\":{\"type\":\"input_json_delta\",\"partial_json\":\"}\"}}\n\n"
      "event: message_delta\n"
      "data: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"tool_use\"}}\n\n",
  };
  aiRuntime->setRequestSenderForTest(
      [&](const QUrl &, const QList<QPair<QByteArray, QByteArray>> &,
          const QByteArray &,
          OWzx::NativeAiAgentRuntime::ChunkCallback onChunk,
          OWzx::NativeAiAgentRuntime::FinishedCallback onFinished)
          -> OWzx::NativeAiAgentRuntime::AbortCallback {
        const int cur = ++round;
        for (int i = 0; i < (cur == 1 ? round1Chunks.size() : 1); ++i) {
          const bool lastStage = i == (cur == 1 ? round1Chunks.size() : 1) - 1;
          QByteArray chunk;
          if (cur == 1) {
            chunk = round1Chunks.at(i);
          } else {
            // Round 2: streaming text answer.
            chunk = "event: content_block_start\n"
                    "data: {\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"text\",\"text\":\"\"}}\n\n"
                    "event: content_block_delta\n"
                    "data: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"text_delta\",\"text\":\"状态良好，一切正常\"}}\n\n"
                    "event: message_delta\n"
                    "data: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"end_turn\"}}\n\n";
          }
          QTimer::singleShot(40 * (i + 1), runtimeForTimers,
                             [onChunk, onFinished, chunk, lastStage]() {
                               onChunk(chunk);
                               if (lastStage)
                                 onFinished(200, {});
                             });
        }
        return {};
      });

  // Model helpers: entry map lookup through the exposed roles.
  auto *model = aiVm->property("messageModel").value<QAbstractListModel *>();
  QVERIFY(model != nullptr);
  const auto roleFor = [&](const char *name) -> int {
    const auto roles = model->roleNames();
    for (auto it = roles.cbegin(); it != roles.cend(); ++it)
      if (it.value() == name)
        return it.key();
    return -1;
  };
  const int entryRole = roleFor("entry");
  const auto entryAt = [&](int row) {
    return model->index(row, 0).data(entryRole).toMap();
  };

  // Flush any queued runtimeReady banner deterministically, then start from a
  // guaranteed-empty transcript so row indices below are stable. The spy is
  // hooked AFTER this flush: clearHistory legitimately emits modelReset, and
  // the pinned-to-bottom contract under test is "the streaming turn itself
  // never fires a full model reset".
  QTRY_VERIFY_WITH_TIMEOUT(aiVm->property("available").toBool(), 10000);
  QMetaObject::invokeMethod(aiVm, "clearHistory");
  QTRY_VERIFY_WITH_TIMEOUT(model->rowCount() == 0, 5000);
  QSignalSpy resetSpy(model, &QAbstractListModel::modelReset);

  bool ok = false;
  QVERIFY(QMetaObject::invokeMethod(aiVm, "sendMessage", Q_RETURN_ARG(bool, ok),
                                    Q_ARG(QString, QStringLiteral("查看当前状态"))));
  QVERIFY(ok);

  // While busy: the live activity bar shows, the phase text is live, and the
  // message list stays pinned to the bottom (no reset-to-top fling).
  auto *activityBar = find(QStringLiteral("aiLiveActivityBar"));
  QTRY_VERIFY_WITH_TIMEOUT(activityBar != nullptr && activityBar->isVisible(), 5000);
  auto *listView = find(QStringLiteral("aiMessageListView"));
  QVERIFY(listView != nullptr);
  // Same stickiness slack as ChatSidebar's stickToBottom (Theme.spacingXXL).
  constexpr qreal kStickSlack = 24.0;
  const auto pinnedToBottom = [&]() {
    return listView->property("contentY").toReal()
        >= listView->property("contentHeight").toReal()
               - listView->height() - kStickSlack;
  };
  QVERIFY2(pinnedToBottom(), "message list must stay pinned while busy");
  QVERIFY2(!aiVm->property("activityText").toString().isEmpty(),
           "activity text must be live while busy");

  // Thinking card streams, then the tool draft auto-collapses it. Rows are
  // discovered dynamically (banner rows must never shift the assertions).
  int thinkingRow = -1;
  int toolRow = -1;
  QTRY_VERIFY_WITH_TIMEOUT(
      [&]() {
        for (int i = 0; i < model->rowCount(); ++i) {
          const QString kind = entryAt(i).value(QStringLiteral("kind")).toString();
          if (kind == QLatin1String("thinking"))
            thinkingRow = i;
          if (kind == QLatin1String("tool")
              && entryAt(i).value(QStringLiteral("drafting")).toBool())
            toolRow = i;
        }
        return thinkingRow >= 0 && toolRow >= 0;
      }(),
      5000);
  // Delegate creation/effective visibility can lag the model row by one
  // event-loop iteration under full-suite load; poll the visual tree like
  // the row check above instead of reading a fixed pointer once.
  QTRY_VERIFY_WITH_TIMEOUT(
      [&]() {
        auto *thinkingCard = find(QStringLiteral("aiThinkingCard_%1").arg(thinkingRow));
        return thinkingCard != nullptr && thinkingCard->isVisible();
      }(),
      5000);
  // The tool card opens in the drafting state with live KB bytes.
  QTRY_VERIFY_WITH_TIMEOUT(
      [&]() {
        auto *toolCard = find(QStringLiteral("aiToolCard_%1").arg(toolRow));
        return toolCard != nullptr && toolCard->isVisible();
      }(),
      5000);
  QTRY_VERIFY_WITH_TIMEOUT(
      entryAt(toolRow).value(QStringLiteral("draftBytes")).toInt() >= 2000, 5000);
  // The thinking row auto-collapsed the moment drafting started.
  QVERIFY(entryAt(thinkingRow).value(QStringLiteral("collapsed")).toBool());
  QVERIFY2(!entryAt(thinkingRow).value(QStringLiteral("streaming")).toBool(),
           "thinking row must stop streaming once drafting starts");

  // Still busy (the staged turn has not finished): bar remains visible.
  QVERIFY(activityBar->isVisible());
  QVERIFY2(pinnedToBottom(), "message list must stay pinned during drafting");

  // Turn completes: bar hides, exactly ONE tool card upgraded in place, ok.
  QTRY_VERIFY_WITH_TIMEOUT(!aiVm->property("busy").toBool(), 15000);
  QTRY_VERIFY_WITH_TIMEOUT(!activityBar->isVisible(), 5000);
  QTRY_VERIFY_WITH_TIMEOUT(entryAt(toolRow).value(QStringLiteral("toolOk")).toBool(), 5000);
  QVERIFY2(!entryAt(toolRow).value(QStringLiteral("drafting")).toBool(),
           "tool card must leave the drafting state after execution");
  int toolRows = 0;
  QString assistantText;
  for (int i = 0; i < model->rowCount(); ++i) {
    const QString kind = entryAt(i).value(QStringLiteral("kind")).toString();
    if (kind == QLatin1String("tool"))
      ++toolRows;
    if (kind == QLatin1String("assistant"))
      assistantText = entryAt(i).value(QStringLiteral("text")).toString();
  }
  QCOMPARE(toolRows, 1);
  QCOMPARE(assistantText, QStringLiteral("状态良好，一切正常"));
  QCOMPARE(resetSpy.size(), 0);
  QVERIFY2(pinnedToBottom(), "message list must stay pinned after the turn");

  // Click the thinking card header to expand, click again to fold. Heights
  // are compared against the folded height measured after the auto-collapse.
  auto *thinkingCard = find(QStringLiteral("aiThinkingCard_%1").arg(thinkingRow));
  QVERIFY(thinkingCard != nullptr);
  const qreal foldedHeight = thinkingCard->height();
  QVERIFY(foldedHeight > 0);
  auto *thinkingToggle =
      find(QStringLiteral("aiThinkingToggle_%1").arg(thinkingRow));
  QVERIFY(thinkingToggle != nullptr);
  QVERIFY(clickItemCenter(window, thinkingToggle));
  QTRY_VERIFY_WITH_TIMEOUT(
      !entryAt(thinkingRow).value(QStringLiteral("collapsed")).toBool(), 5000);
  QVERIFY(thinkingCard->height() > foldedHeight);
  QVERIFY(clickItemCenter(window, thinkingToggle));
  QTRY_VERIFY_WITH_TIMEOUT(
      entryAt(thinkingRow).value(QStringLiteral("collapsed")).toBool(), 5000);
  QVERIFY(thinkingCard->height() <= foldedHeight + 1);

  QVERIFY2(scriptErrors.messages().isEmpty(),
           qPrintable(QStringLiteral("QML script errors: %1")
                          .arg(scriptErrors.messages().join(QStringLiteral("; ")))));
}

void QmlInteractiveUiTests::aiStreamingCoalescingStagedBurst()
{
  dismissInheritedNotifications();
  QmlScriptErrorCapture scriptErrors;

  auto *settings = backend_->settingsViewModel();
  auto *aiVm = backend_->aiViewModel();
  auto *aiRuntime = backend_->findChild<OWzx::NativeAiAgentRuntime *>();
  QVERIFY(settings && aiVm && aiRuntime);

  const auto prevEnabled = settings->property("aiEnabled");
  const auto prevUrl = settings->property("aiBaseUrl");
  const auto prevModel = settings->property("aiModel");
  const auto prevKey = settings->property("aiApiKey");
  const auto prevDirtyChoice = backend_->dirtyProjectChoice();

  QQuickWindow *window = loadMainWindow();
  QVERIFY(window != nullptr);
  const auto cleanup = qScopeGuard([&] {
    aiRuntime->setRequestSenderForTest({});
    QMetaObject::invokeMethod(aiVm, "clearHistory");
    backend_->setDirtyProjectChoice(2);
    backend_->topbarNewProject();
    backend_->setDirtyProjectChoice(prevDirtyChoice);
    window->setProperty("aiChatOpen", false);
    settings->setProperty("aiEnabled", prevEnabled);
    settings->setProperty("aiBaseUrl", prevUrl);
    settings->setProperty("aiModel", prevModel);
    settings->setProperty("aiApiKey", prevKey);
    releaseMainWindow(window);
  });

  const auto find = [&](const QString &name) {
    return namedVisualChild(window->contentItem(), name);
  };

  backend_->setDirtyProjectChoice(2);
  backend_->topbarNewProject();
  settings->setProperty("aiEnabled", true);
  settings->setProperty("aiBaseUrl", QStringLiteral("http://127.0.0.1:8080/v1/messages"));
  settings->setProperty("aiModel", QStringLiteral("glm-5.3-flash"));
  QMetaObject::invokeMethod(aiVm, "clearHistory");
  window->setProperty("aiChatOpen", true);
  QTRY_VERIFY_WITH_TIMEOUT(window->property("aiChatOpen").toBool(), 5000);
  QTRY_VERIFY_WITH_TIMEOUT(find(QStringLiteral("aiChatCloseButton")) != nullptr, 5000);

  // Stage 1 floods one 10 KB thinking trace as 250 SSE events in a single
  // chunk; the viewmodel must coalesce it to a handful of dataChanged and
  // finish the buffered tail via its 50 ms flush timer.
  const QString thinkingUnit = QStringLiteral("思考链");
  const QString thinkingDelta = thinkingUnit.repeated(10); // 30 chars per event
  QString thinkingStream =
      "event: content_block_start\n"
      "data: {\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"thinking\",\"thinking\":\"\"}}\n\n";
  for (int i = 0; i < 250; ++i) {
    thinkingStream += QStringLiteral(
                          "event: content_block_delta\n"
                          "data: {\"type\":\"content_block_delta\",\"index\":0,"
                          "\"delta\":{\"type\":\"thinking_delta\",\"thinking\":\"%1\"}}\n\n")
                          .arg(thinkingDelta);
  }
  const QByteArray thinkingChunk = thinkingStream.toUtf8();
  const QString expectedThinking = thinkingUnit.repeated(2500);
  const QString answerUnit = QStringLiteral("答复流畅推进");

  int round = 0;
  auto *runtimeForTimers = aiRuntime;
  // The real transport finishes every HTTP stream, and the runtime only
  // executes tools from onStreamCompleted — so each fake request must end
  // with onFinished or the turn stalls forever. Request 1 spans two stages
  // (thinking flood at 40 ms, then tool_use + finish at 280 ms); request 2
  // spans the streamed text (320 ms) and its end_turn + finish (360 ms).
  const QByteArray toolUseStream =
      "event: content_block_start\n"
      "data: {\"type\":\"content_block_start\",\"index\":1,"
      "\"content_block\":{\"type\":\"tool_use\",\"id\":\"tu_burst\","
      "\"name\":\"get_app_state\",\"input\":{}}}\n\n"
      "event: content_block_delta\n"
      "data: {\"type\":\"content_block_delta\",\"index\":1,"
      "\"delta\":{\"type\":\"input_json_delta\","
      "\"partial_json\":\"{\\\"detail\\\":true}\"}}\n\n"
      "event: message_delta\n"
      "data: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"tool_use\"}}\n\n";
  const QByteArray answerStartStream =
      "event: content_block_start\n"
      "data: {\"type\":\"content_block_start\",\"index\":0,"
      "\"content_block\":{\"type\":\"text\",\"text\":\"\"}}\n\n"
      "event: content_block_delta\n"
      "data: {\"type\":\"content_block_delta\",\"index\":0,"
      "\"delta\":{\"type\":\"text_delta\",\"text\":\"回答\"}}\n\n";
  const QByteArray answerEndStream =
      "event: content_block_delta\n"
      "data: {\"type\":\"content_block_delta\",\"index\":0,"
      "\"delta\":{\"type\":\"text_delta\",\"text\":\"已生成\"}}\n\n"
      "event: message_delta\n"
      "data: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"end_turn\"}}\n\n";
  aiRuntime->setRequestSenderForTest(
      [&](const QUrl &, const QList<QPair<QByteArray, QByteArray>> &,
          const QByteArray &,
          OWzx::NativeAiAgentRuntime::ChunkCallback onChunk,
          OWzx::NativeAiAgentRuntime::FinishedCallback onFinished)
          -> OWzx::NativeAiAgentRuntime::AbortCallback {
        // The thinking-only stage lands well inside the mid-stream assertion
        // window; the tool_use stage (280 ms) and everything after are spaced
        // past it so the flush-timer observation cannot race them.
        const auto deliver = [onChunk, onFinished, runtimeForTimers](
                                 int delayMs, const QByteArray &chunk, bool finishAfter) {
          QTimer::singleShot(delayMs, runtimeForTimers,
                             [onChunk, onFinished, chunk, finishAfter]() {
                               onChunk(chunk);
                               if (finishAfter)
                                 onFinished(200, {});
                             });
        };
        if (++round == 1) {
          deliver(40, thinkingChunk, false);
          deliver(280, toolUseStream, true);
        } else {
          deliver(320, answerStartStream, false);
          deliver(360, answerEndStream, true);
        }
        return {};
      });

  auto *model = aiVm->property("messageModel").value<QAbstractListModel *>();
  QVERIFY(model != nullptr);
  QSignalSpy resetSpy(model, &QAbstractListModel::modelReset);
  QSignalSpy insertSpy(model, &QAbstractListModel::rowsInserted);
  QSignalSpy changedSpy(model, &QAbstractListModel::dataChanged);
  QSignalSpy messagesSpy(aiVm, SIGNAL(messagesChanged()));

  bool ok = false;
  QVERIFY(QMetaObject::invokeMethod(aiVm, "sendMessage", Q_RETURN_ARG(bool, ok),
                                    Q_ARG(QString, QStringLiteral("突发流量测试"))));
  QVERIFY(ok);

  const auto textAt = [&](int row) {
    return model->index(row, 0).data(Qt::UserRole + 3).toString(); // TextRole
  };
  const auto entryAt = [&](int row) {
    return model->index(row, 0).data(Qt::UserRole + 1).toMap(); // EntryRole
  };
  int thinkingRow = -1;
  QTRY_VERIFY_WITH_TIMEOUT(
      [&]() {
        for (int i = 0; i < model->rowCount(); ++i)
          if (entryAt(i).value(QStringLiteral("kind")).toString() == QLatin1String("thinking"))
            thinkingRow = i;
        return thinkingRow >= 0 && textAt(thinkingRow).size() == expectedThinking.size();
      }(),
      5000);
  QCOMPARE(textAt(thinkingRow), expectedThinking); // lossless through the timer flush
  QVERIFY(entryAt(thinkingRow).value(QStringLiteral("streaming")).toBool());
  // Strict coalescing: 250 flood events -> a handful of dataChanged, no
  // resets, and no per-token messagesChanged churn.
  QVERIFY2(changedSpy.size() <= 15,
           qPrintable(QStringLiteral("thinking burst must coalesce, got %1 dataChanged")
                          .arg(changedSpy.size())));
  QCOMPARE(insertSpy.size(), 2); // user bubble + thinking row
  QCOMPARE(resetSpy.size(), 0);
  QVERIFY2(messagesSpy.size() <= 4,
           qPrintable(QStringLiteral("streaming must not churn messagesChanged: %1")
                          .arg(messagesSpy.size())));

  // Streaming thinking card stays O(1): full TextEdit empty, preview is the
  // plain-text 240-char tail with a 4-line cap.
  const auto textFormatKey = [](QQuickItem *item) -> QString {
    const QMetaEnum e = item->metaObject()->enumerator(
        item->metaObject()->indexOfEnumerator("TextFormat"));
    return QString::fromLatin1(e.valueToKey(item->property("textFormat").toInt()));
  };
  auto *thinkingFull = find(QStringLiteral("aiThinkingFull_%1").arg(thinkingRow));
  QVERIFY(thinkingFull != nullptr);
  QCOMPARE(thinkingFull->property("text").toString(), QString());
  auto *thinkingPreview = find(QStringLiteral("aiThinkingPreview_%1").arg(thinkingRow));
  QVERIFY(thinkingPreview != nullptr);
  QCOMPARE(thinkingPreview->property("text").toString().size(), 240);
  QCOMPARE(thinkingPreview->property("text").toString(), expectedThinking.right(240));
  QCOMPARE(thinkingPreview->property("maximumLineCount").toInt(), 4);
  QCOMPARE(textFormatKey(thinkingPreview), QStringLiteral("PlainText"));

  // Turn completes: one upgraded tool card, collapsed thinking, and the
  // assistant bubble finalized into Markdown.
  QTRY_VERIFY_WITH_TIMEOUT(!aiVm->property("busy").toBool(), 10000);
  int toolRows = 0;
  int assistantRow = -1;
  for (int i = 0; i < model->rowCount(); ++i) {
    const QVariantMap entry = entryAt(i);
    const QString kind = entry.value(QStringLiteral("kind")).toString();
    if (kind == QLatin1String("tool")) {
      ++toolRows;
      QCOMPARE(entry.value(QStringLiteral("toolOk")).toBool(), true);
      QVERIFY(!entry.value(QStringLiteral("drafting")).toBool());
    } else if (kind == QLatin1String("assistant")) {
      assistantRow = i;
    }
  }
  QCOMPARE(toolRows, 1);
  QVERIFY(assistantRow >= 0);
  QCOMPARE(entryAt(assistantRow).value(QStringLiteral("text")).toString(),
           QStringLiteral("回答已生成"));
  QVERIFY(!entryAt(assistantRow).value(QStringLiteral("streaming")).toBool());
  QVERIFY(entryAt(thinkingRow).value(QStringLiteral("collapsed")).toBool());
  auto *assistantText = find(QStringLiteral("aiAssistantText_%1").arg(assistantRow));
  QVERIFY(assistantText != nullptr);
  QCOMPARE(textFormatKey(assistantText), QStringLiteral("MarkdownText"));
  // Reading `text` back from a MarkdownText TextEdit re-serializes the
  // imported document, and Qt terminates the final paragraph with a blank
  // line; the entry-level text above asserts the lossless model payload.
  QCOMPARE(assistantText->property("text").toString(),
           QStringLiteral("回答已生成\n\n"));
  QCOMPARE(resetSpy.size(), 0);
  QCOMPARE(insertSpy.size(), 4); // user + thinking + draft card + assistant
  QVERIFY2(changedSpy.size() <= 25,
           qPrintable(QStringLiteral("whole burst turn must coalesce, got %1 dataChanged")
                          .arg(changedSpy.size())));

  QVERIFY2(scriptErrors.messages().isEmpty(),
           qPrintable(QStringLiteral("QML script errors: %1")
                          .arg(scriptErrors.messages().join(QStringLiteral("; ")))));
}

void QmlInteractiveUiTests::aiStreamingExtremeFloodStress()
{
  dismissInheritedNotifications();

  auto *settings = backend_->settingsViewModel();
  auto *aiVm = backend_->aiViewModel();
  auto *aiRuntime = backend_->findChild<OWzx::NativeAiAgentRuntime *>();
  QVERIFY(settings && aiVm && aiRuntime);

  const auto prevEnabled = settings->property("aiEnabled");
  const auto prevUrl = settings->property("aiBaseUrl");
  const auto prevModel = settings->property("aiModel");
  const auto prevKey = settings->property("aiApiKey");
  const auto prevDirtyChoice = backend_->dirtyProjectChoice();

  QQuickWindow *window = loadMainWindow();
  QVERIFY(window != nullptr);
  const auto cleanup = qScopeGuard([&] {
    aiRuntime->setRequestSenderForTest({});
    QMetaObject::invokeMethod(aiVm, "clearHistory");
    backend_->setDirtyProjectChoice(2);
    backend_->topbarNewProject();
    backend_->setDirtyProjectChoice(prevDirtyChoice);
    settings->setProperty("aiEnabled", prevEnabled);
    settings->setProperty("aiBaseUrl", prevUrl);
    settings->setProperty("aiModel", prevModel);
    settings->setProperty("aiApiKey", prevKey);
    releaseMainWindow(window);
  });

  backend_->setDirtyProjectChoice(2);
  backend_->topbarNewProject();
  settings->setProperty("aiEnabled", true);
  settings->setProperty("aiBaseUrl", QStringLiteral("http://127.0.0.1:8080/v1/messages"));
  settings->setProperty("aiModel", QStringLiteral("glm-5.3-flash"));
  QTRY_VERIFY_WITH_TIMEOUT(aiVm->property("available").toBool(), 10000);
  // Deterministic empty transcript: flush the runtimeReady banner first, then
  // attach the spies.
  QMetaObject::invokeMethod(aiVm, "clearHistory");
  QTRY_VERIFY_WITH_TIMEOUT(
      aiVm->property("messageModel").value<QAbstractListModel *>()->rowCount() == 0, 5000);

  auto *model = aiVm->property("messageModel").value<QAbstractListModel *>();
  QVERIFY(model != nullptr);
  QSignalSpy resetSpy(model, &QAbstractListModel::modelReset);
  QSignalSpy insertSpy(model, &QAbstractListModel::rowsInserted);
  QSignalSpy changedSpy(model, &QAbstractListModel::dataChanged);
  QSignalSpy messagesSpy(aiVm, SIGNAL(messagesChanged()));
  QSignalSpy thinkingSpy(aiRuntime, &OWzx::NativeAiAgentRuntime::thinkingDelta);
  QSignalSpy draftSpy(aiRuntime, &OWzx::NativeAiAgentRuntime::toolDraftProgress);
  QSignalSpy answerSpy(aiRuntime, &OWzx::NativeAiAgentRuntime::assistantDelta);

  // Round 1: 2000 thinking deltas (12 KB trace), then a 144 KB tool-argument
  // draft delivered as 500 partials of exactly kPartialBytes (288) bytes —
  // every partial at or above the parser's 256-byte draft-emit interval, so
  // each emits exactly one toolDraftProgress — then stop_reason tool_use.
  // Round 2: 1000 assistant deltas (12 KB answer) + end_turn.
  constexpr int kThinkingEvents = 2000;
  constexpr int kDraftPartials = 500;
  constexpr int kAnswerEvents = 1000;
  constexpr int kPartialBytes = 288;
  const QString thinkingUnit = QStringLiteral("思考链");
  const QString thinkingDelta = thinkingUnit.repeated(2); // 6 chars per event
  const QString answerUnit = QStringLiteral("答复推进");
  const QString answerDelta = answerUnit.repeated(3); // 12 chars per event
  const QString argHead = QStringLiteral("{\"note\":\"");
  const QString argTail = QStringLiteral("\"}");
  const int argXTotal = kDraftPartials * kPartialBytes - argHead.size() - argTail.size();
  const QString argRaw = argHead + QString(argXTotal, QLatin1Char('x')) + argTail;

  const auto inputJsonDeltaEvent = [](const QString &rawPartial) {
    // Escape the raw partial for embedding inside a JSON string literal.
    QByteArray escaped;
    const QByteArray utf8 = rawPartial.toUtf8();
    escaped.reserve(utf8.size() + 8);
    for (char c : utf8) {
      if (c == '"' || c == '\\')
        escaped += '\\';
      escaped += c;
    }
    return QByteArray("event: content_block_delta\n"
                      "data: {\"type\":\"content_block_delta\",\"index\":1,"
                      "\"delta\":{\"type\":\"input_json_delta\",\"partial_json\":\"")
        + escaped + "\"}}\n\n";
  };

  QByteArray round1;
  round1 += "event: content_block_start\n"
            "data: {\"type\":\"content_block_start\",\"index\":0,"
            "\"content_block\":{\"type\":\"thinking\",\"thinking\":\"\"}}\n\n";
  for (int i = 0; i < kThinkingEvents; ++i) {
    round1 += "event: content_block_delta\n"
              "data: {\"type\":\"content_block_delta\",\"index\":0,"
              "\"delta\":{\"type\":\"thinking_delta\",\"thinking\":\""
        + thinkingDelta.toUtf8() + "\"}}\n\n";
  }
  round1 += "event: content_block_start\n"
            "data: {\"type\":\"content_block_start\",\"index\":1,"
            "\"content_block\":{\"type\":\"tool_use\",\"id\":\"tu_flood\","
            "\"name\":\"get_app_state\",\"input\":{}}}\n\n";
  int xFed = 0;
  for (int i = 0; i < kDraftPartials; ++i) {
    QString raw;
    if (i == 0) {
      raw = argHead + QString(kPartialBytes - argHead.size(), QLatin1Char('x'));
    } else if (i == kDraftPartials - 1) {
      raw = QString(argXTotal - xFed, QLatin1Char('x')) + argTail;
    } else {
      raw = QString(kPartialBytes, QLatin1Char('x'));
    }
    // The first partial's JSON head is not part of the 'x' payload budget:
    // count only its x characters so the last partial lands exactly on
    // kPartialBytes and the whole argument totals kDraftPartials *
    // kPartialBytes bytes.
    xFed += i == 0 ? raw.size() - argHead.size() : raw.size();
    round1 += inputJsonDeltaEvent(raw);
  }
  round1 += "event: message_delta\n"
            "data: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"tool_use\"}}\n\n";

  QByteArray round2;
  round2 += "event: content_block_start\n"
            "data: {\"type\":\"content_block_start\",\"index\":0,"
            "\"content_block\":{\"type\":\"text\",\"text\":\"\"}}\n\n";
  for (int i = 0; i < kAnswerEvents; ++i) {
    round2 += "event: content_block_delta\n"
              "data: {\"type\":\"content_block_delta\",\"index\":0,"
              "\"delta\":{\"type\":\"text_delta\",\"text\":\""
        + answerDelta.toUtf8() + "\"}}\n\n";
  }
  round2 += "event: message_delta\n"
            "data: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"end_turn\"}}\n\n";

  int round = 0;
  aiRuntime->setRequestSenderForTest(
      [&](const QUrl &, const QList<QPair<QByteArray, QByteArray>> &,
          const QByteArray &,
          OWzx::NativeAiAgentRuntime::ChunkCallback onChunk,
          OWzx::NativeAiAgentRuntime::FinishedCallback onFinished)
          -> OWzx::NativeAiAgentRuntime::AbortCallback {
        const int cur = ++round;
        onChunk(cur == 1 ? round1 : round2);
        onFinished(200, {});
        return {};
      });

  QElapsedTimer wall;
  wall.start();
  bool ok = false;
  QVERIFY(QMetaObject::invokeMethod(aiVm, "sendMessage", Q_RETURN_ARG(bool, ok),
                                    Q_ARG(QString, QStringLiteral("极端压力测试"))));
  QVERIFY(ok);
  const qint64 elapsedMs = wall.elapsed();
  QVERIFY2(elapsedMs < 2000,
           qPrintable(QStringLiteral("3500-event flood took %1 ms on the GUI thread")
                          .arg(elapsedMs)));

  // Every flood event reached the viewmodel...
  QCOMPARE(thinkingSpy.size(), kThinkingEvents);
  QCOMPARE(draftSpy.size(), kDraftPartials);
  QCOMPARE(answerSpy.size(), kAnswerEvents);
  // ...and the parser's tail preview stays capped at 240 chars, exact bytes.
  QCOMPARE(draftSpy.last().at(2).toInt(), kDraftPartials * kPartialBytes);
  QCOMPARE(draftSpy.last().at(3).toString(), argRaw.right(240));
  // ...yet coalescing kept the QML-side churn far below the event count.
  QVERIFY2(changedSpy.size() <= 60,
           qPrintable(QStringLiteral("flood must coalesce: %1 dataChanged for %2 events")
                          .arg(changedSpy.size())
                          .arg(kThinkingEvents + kDraftPartials + kAnswerEvents)));
  QVERIFY2(messagesSpy.size() <= 12,
           qPrintable(QStringLiteral("flood must not churn messagesChanged: %1")
                          .arg(messagesSpy.size())));
  QCOMPARE(resetSpy.size(), 0);
  QCOMPARE(insertSpy.size(), 4); // user + thinking + draft card + assistant
  QVERIFY(!aiVm->property("busy").toBool());

  // Lossless finals: exact 12 KB thinking trace (under the 16 KB cap), exact
  // 12 KB answer, single upgraded tool card with the exact byte total.
  const QString expectedThinking = thinkingUnit.repeated(kThinkingEvents * 2);
  const QString expectedAnswer = answerUnit.repeated(kAnswerEvents * 3);
  int thinkingRows = 0;
  int toolRows = 0;
  int assistantRows = 0;
  for (int i = 0; i < model->rowCount(); ++i) {
    const QVariantMap entry = model->index(i, 0).data(Qt::UserRole + 1).toMap(); // EntryRole
    const QString kind = entry.value(QStringLiteral("kind")).toString();
    if (kind == QLatin1String("thinking")) {
      ++thinkingRows;
      QCOMPARE(entry.value(QStringLiteral("text")).toString(), expectedThinking);
      QVERIFY(entry.value(QStringLiteral("collapsed")).toBool());
      QVERIFY(!entry.value(QStringLiteral("streaming")).toBool());
    } else if (kind == QLatin1String("tool")) {
      ++toolRows;
      QCOMPARE(entry.value(QStringLiteral("draftBytes")).toInt(),
               kDraftPartials * kPartialBytes);
      QVERIFY(entry.value(QStringLiteral("toolOk")).toBool());
      QVERIFY(!entry.value(QStringLiteral("drafting")).toBool());
    } else if (kind == QLatin1String("assistant")) {
      ++assistantRows;
      QCOMPARE(entry.value(QStringLiteral("text")).toString(), expectedAnswer);
      QVERIFY(!entry.value(QStringLiteral("streaming")).toBool());
    }
  }
  QCOMPARE(thinkingRows, 1);
  QCOMPARE(toolRows, 1);
  QCOMPARE(assistantRows, 1);
}

namespace {
// Sample an interior patch in window coordinates, independent of Retina scale,
// MSAA at the silhouette and the exact lighting model.
QColor patchColor(const QImage &frame, QPoint point)
{
  const QPoint center = point * frame.devicePixelRatio();
  const QRect patch(center - QPoint(2, 2), QSize(5, 5));
  if (!frame.rect().contains(patch))
    return {};
  int red = 0, green = 0, blue = 0;
  for (int y = patch.top(); y <= patch.bottom(); ++y) {
    for (int x = patch.left(); x <= patch.right(); ++x) {
      const QColor color = frame.pixelColor(x, y);
      red += color.red();
      green += color.green();
      blue += color.blue();
    }
  }
  return QColor(red / 25, green / 25, blue / 25);
}

bool samePatch(const QColor &a, const QColor &b)
{
  return a.isValid() && b.isValid() && qAbs(a.red() - b.red()) < 8
      && qAbs(a.green() - b.green()) < 8 && qAbs(a.blue() - b.blue()) < 8;
}
} // namespace

void QmlInteractiveUiTests::dismissInheritedNotifications()
{
  const int inherited = backend_->visibleNotificationCount() + backend_->pendingNotificationCount();
  for (int i = 0; i < inherited; ++i)
    backend_->dismissNotification();
  QCOMPARE(backend_->visibleNotificationCount(), 0);
  QCOMPARE(backend_->pendingNotificationCount(), 0);
}

void QmlInteractiveUiTests::paintClippingViewport()
{
  // The engine survives earlier windows. Their stacked notifications have
  // hover-enabled MouseAreas that can cover the front-view pick until the
  // queue drains. Start with a clean canvas before opening this window.
  dismissInheritedNotifications();

  // Exercise both shader bundles, including on the software scene graph.
  for (const auto *name : {"rhi_viewport.vert", "model_p3.frag", "model_instanced.frag"}) {
    QFile file(QStringLiteral(":/rhi_viewport/shaders/%1.qsb").arg(name));
    QVERIFY2(file.open(QIODevice::ReadOnly), name);
    QVERIFY2(QShader::fromSerialized(file.readAll()).isValid(), name);
  }

  QmlScriptErrorCapture scriptErrors;
  auto *window = loadMainWindow();
  QVERIFY(window);
  const auto cleanup = qScopeGuard([&] { releaseMainWindow(window); });
  const bool native = qEnvironmentVariableIntValue("OWZX_UI_NATIVE_METAL") == 1;
  if (native) {
    QCOMPARE(QGuiApplication::platformName(), QStringLiteral("cocoa"));
    QVERIFY(window->isExposed());
    QCOMPARE(window->rendererInterface()->graphicsApi(), QSGRendererInterface::Metal);
  }
  auto *editor = qobject_cast<EditorViewModel *>(
      backend_->property("editorViewModel").value<QObject *>());
  QVERIFY(editor);
  backend_->setDirtyProjectChoice(2);
  backend_->topbarNewProject();
  backend_->requestSelectTab(backend_->property("tp3DEditor").toInt());
  QCoreApplication::processEvents();

  // Offset the two cubes so one ray sees both and another only the near
  // cube. The second instance also forces a non-zero plate shift.
  QVERIFY(editor->projectService_ && editor->sceneRenderStore());
  auto &project = *editor->projectService_;
  QVERIFY(editor->addPrimitiveToPlate(0));
  QVERIFY(project.addVolume(0, 0));
  QCOMPARE(project.addObjectInstance(0), 1);
  QVERIFY(project.setVolumePosition(0, 0, 0.f, 0.f, 0.f));
  QVERIFY(project.setVolumePosition(0, 1, 8.f, 40.f, -4.f));
  // An unpainted sibling occludes the target from above unless isolated.
  QVERIFY(project.setInstancePosition(0, 0, 150.f, 30.f, -100.f));
  QVERIFY(project.setInstancePosition(0, 1, 150.f, -12.f, -100.f));
  editor->rebuildAndNotify();
  editor->selectInstanceBySource(0, 1);
  const auto snapshot = editor->sceneRenderStore()->sceneSnapshot();
  QVERIFY(snapshot && snapshot->plateShift.y() > 0.f);
  const auto origin = project.instancePosition(0, 1) + snapshot->plateShift;
  // Force replacement before the first job can deliver its result. The
  // winning plane cuts only the translated upper part, 40 mm above origin.
  OWzx::PaintSection cutter;
  QSignalSpy filled(&cutter, &OWzx::PaintSection::fillChanged);
  const QVector4D anchor(origin, 50.f);
  cutter.refresh(snapshot, 0, 1, .5, anchor, {0, -1, 0});
  const auto isolated = cutter.scene();
  QVERIFY(isolated);
  QCOMPARE(isolated->batches.size(), 2);
  for (const auto &batch : isolated->batches)
    QCOMPARE(batch.instanceIndex, 1);
  cutter.refresh(snapshot, 0, 1, .1, anchor, {0, -1, 0});
  QCOMPARE(cutter.scene(), isolated);
  QTRY_VERIFY(cutter.fill());
  QCOMPARE(filled.size(), 1);
  for (const auto &vertex : *cutter.fill()) {
    QVERIFY(qAbs(vertex.y - origin.y() - 40.001f) < .0001f);
    QVERIFY(qAbs(vertex.x - origin.x() - 8.f) <= 10.001f);
    QVERIFY(qAbs(vertex.z - origin.z() + 4.f) <= 10.001f);
  }
  cutter.refresh(snapshot, 0, 0, 0., {}, {});
  QVERIFY(!cutter.fill());
  QCOMPARE(cutter.scene()->batches.first().instanceIndex, 0);
  cutter.refresh({}, -1, -1, 0., {}, {});
  QVERIFY(!cutter.scene());
  const auto lower = project.instanceWorldBoundingBox(0, 1, 0);
  const auto upper = project.instanceWorldBoundingBox(0, 1, 1);
  const float lowerY = lower.value("maxY").toFloat() + snapshot->plateShift.y();
  const float upperY = upper.value("maxY").toFloat() + snapshot->plateShift.y();

  auto *view = window->findChild<RhiViewport *>();
  QVERIFY(view);
  QTRY_VERIFY(view->isVisible() && view->width() > 200);
  QCOMPARE(view->canvasType(), int(RhiViewport::CanvasView3D));
  view->setGizmoMode(RhiViewport::GizmoSupportPaint);
  editor->setSupportPaintCursorType(1);
  editor->setSupportPaintCursorRadius(3.f);
  editor->setSupportPaintToolType(0);
  editor->setSupportPaintTool(1);
  editor->resetPaintClippingPlane();
  QTRY_COMPARE(view->selectedSourceObjectIndex(), 0);
  QTRY_COMPARE(view->activePaintInstanceIndex(), 1);
  QTRY_COMPARE(view->brushCursorType(), 1);
  QTRY_COMPARE(view->brushRadius(), 3.f);
  QTRY_COMPARE(editor->activePaintKind(), 0);
  QCoreApplication::processEvents();
  view->setOrthographicCamera(true);
  view->selectView(QStringLiteral("top"));
  view->requestFitView(origin.x() - 20.f, origin.y() + 32.f, origin.z() - 12.f, 44.f);
  const auto screen = [&](float x, float y, float z) {
    const auto local = view->projectWorldToScreen(origin.x() + x, y, origin.z() + z);
    return view->mapToScene(local).toPoint();
  };
  const QPoint target = screen(4.f, lowerY, -2.f);
  const QPoint edge = screen(15.f, lowerY, -3.f);
  const QPoint park = screen(-38.f, lowerY, 10.f);
  const auto control = [&](const char *name) -> QQuickItem * {
    for (auto *item : window->findChildren<QQuickItem *>(QString::fromLatin1(name)))
      if (item->isVisible())
        return item;
    return nullptr;
  };
  QSignalSpy stroke(view, &RhiViewport::paintPickRequested);
  QSignalSpy picks(view, &RhiViewport::objectPickedSource);
  const auto frame = [&](const QString &name) {
    QTest::mouseMove(window, park);
    if (!native)
      return QImage();
    const auto shot = grabRenderedFrame(window, name + ".png");
    qInfo() << name << shot.size() << "target" << patchColor(shot, target)
            << "edge" << patchColor(shot, edge);
    return shot;
  };
  const auto initial = frame("paint-initial");
  QTest::mouseMove(window, target);
  QTRY_COMPARE(view->paintHoverPoint().w(), 1.f);
  QVERIFY(qAbs(view->paintHoverPoint().y() - upperY) < 0.01f);
  QTest::mouseClick(window, Qt::RightButton, {}, target);
  QCOMPARE(stroke.size(), 1);
  QCOMPARE(view->brushButtonState(), 0);
  QVERIFY(project.hasPaintOnModelVolume(0, 1, PaintKind::Support));
  QVERIFY(!project.hasPaintOnModelVolume(0, 0, PaintKind::Support));
  const auto upperPaint = project.capturePaintSnapshot(0, 1, int(PaintKind::Support));
  const auto paintedUpper = frame("paint-upper");

  // Alt+wheel and slider edits must refresh the parked brush and both
  // uniform blocks without regenerating or changing painted geometry.
  QSignalSpy geometry(editor, &EditorViewModel::paintDataChanged);
  QTest::mouseMove(window, target);
  QTest::wheelEvent(window, target, QPoint(0, 120), {}, Qt::AltModifier);
  QCOMPARE(editor->paintClippingPosition(), 0.01);
  QCOMPARE(view->paintClipAnchor().toVector3D(), origin);
  editor->setPaintClippingPosition(0.23);
  QTRY_VERIFY(qAbs(view->paintHoverPoint().y() - lowerY) < 0.01f);
  QTest::wheelEvent(window, target, QPoint(0, -120), {}, Qt::AltModifier);
  QCOMPARE(editor->paintClippingPosition(), 0.22);
  QCOMPARE(view->paintClippingPosition(), 0.22);
  QCOMPARE(geometry.size(), 0);
  const auto clipped = frame("paint-clipped");
  QTest::mouseMove(window, edge);
  QCOMPARE(view->paintHoverPoint(), QVector4D());
  QTest::mouseMove(window, target);
  QTRY_COMPARE(view->paintHoverPoint().w(), 1.f);
  QVERIFY(qAbs(view->paintHoverPoint().y() - lowerY) < 0.01f);
  QTest::mouseClick(window, Qt::LeftButton, {}, target);
  QCOMPARE(stroke.size(), 2);
  QVERIFY(project.hasPaintOnModelVolume(0, 0, PaintKind::Support));
  QCOMPARE(project.capturePaintSnapshot(0, 1, int(PaintKind::Support)), upperPaint);
  const auto paintedLower = frame("paint-lower");
  QCOMPARE(picks.size(), 0);
  QCOMPARE(editor->selectedInstanceKeys(), QStringList{"0:1"});

  const auto lowerPaint = project.capturePaintSnapshot(0, 0, int(PaintKind::Support));
  editor->setPaintClippingPosition(0.5);
  const auto section = frame("paint-section");
  QTest::mouseMove(window, target);
  QCOMPARE(view->paintHoverPoint(), QVector4D());
  QTest::mouseClick(window, Qt::RightButton, {}, target);
  QCOMPARE(project.capturePaintSnapshot(0, 0, int(PaintKind::Support)), lowerPaint);
  editor->setPaintClippingPosition(1.);
  QTest::wheelEvent(window, target, QPoint(0, 120), {}, Qt::AltModifier);
  QCOMPARE(editor->paintClippingPosition(), 1.);
  const auto empty = frame("paint-empty");
  QVERIFY(clickItemCenter(window, control("paintSectionReset")));
  QCOMPARE(editor->paintClippingPosition(), 0.);
  QCOMPARE(view->paintClipAnchor(), QVector4D());
  const auto reset = frame("paint-reset");
  if (native) {
    QVERIFY(samePatch(patchColor(section, target), QColor(64, 64, 64)));
    QVERIFY(!samePatch(patchColor(section, target), patchColor(empty, target)));
    QVERIFY(samePatch(patchColor(section, edge), patchColor(empty, edge)));
    const QColor red = patchColor(paintedUpper, target);
    const QColor green = patchColor(paintedLower, target);
    QVERIFY(red.red() > red.green() + 40 && red.red() > red.blue() + 40);
    QVERIFY(green.green() > green.red() + 40 && green.green() > green.blue() + 40);
    QVERIFY(!samePatch(red, patchColor(initial, target)));
    QVERIFY(samePatch(patchColor(initial, target), patchColor(clipped, target)));
    QVERIFY(!samePatch(patchColor(initial, edge), patchColor(clipped, edge)));
    QVERIFY(samePatch(patchColor(empty, edge), patchColor(clipped, edge)));
    QVERIFY(!samePatch(patchColor(empty, target), patchColor(clipped, target)));
    QVERIFY(samePatch(patchColor(reset, target), red));
    QVERIFY(samePatch(patchColor(reset, edge), patchColor(initial, edge)));
  }

  // GLCanvas3D::set_section_view_ratio keeps the first aim across orbits.
  editor->setPaintClippingPosition(0.22);
  view->selectView(QStringLiteral("front"));
  const QPoint high = screen(8.f, upperY - 11.f, 0.f);
  const QPoint low = screen(3.f, lowerY - 8.f, 0.f);
  QTest::mouseMove(window, low);
  QTRY_COMPARE(view->paintHoverPoint().w(), 1.f);
  QTest::mouseMove(window, high);
  QCOMPARE(view->paintHoverPoint(), QVector4D());
  const auto front = frame("paint-front");
  QVERIFY(clickItemCenter(window, control("paintSectionAlign")));
  QCOMPARE(editor->paintClippingPosition(), 0.22);
  QTest::mouseMove(window, high);
  QTRY_COMPARE(view->paintHoverPoint().w(), 1.f);
  const auto aligned = frame("paint-aligned");
  if (native) {
    QVERIFY(!samePatch(patchColor(front, high), patchColor(aligned, high)));
    QVERIFY(samePatch(patchColor(front, low), patchColor(aligned, low)));
  }

  for (auto mode : {RhiViewport::GizmoSupportPaint, RhiViewport::GizmoSeamPaint,
                    RhiViewport::GizmoMmuSegmentation}) {
    view->setGizmoMode(mode);
    QCoreApplication::processEvents();
    QVERIFY(clickItemCenter(window, control("paintSectionSlider")));
    QVERIFY(qAbs(editor->paintClippingPosition() - 0.5) < 0.03);
    QVERIFY(clickItemCenter(window, control("paintSectionReset")));
    QCOMPARE(view->paintClippingPosition(), 0.);
  }
  QCOMPARE(picks.size(), 0);
  QVERIFY2(scriptErrors.messages().isEmpty(), qPrintable(scriptErrors.messages().join("\n")));
  view->setGizmoMode(RhiViewport::GizmoMove);
  backend_->topbarNewProject();
}

void QmlInteractiveUiTests::variableLayerHeightPanelFlow()
{
    QmlScriptErrorCapture scriptErrors;
    auto *editor = qobject_cast<EditorViewModel *>(
        backend_->property("editorViewModel").value<QObject *>());
    QVERIFY(editor != nullptr);
    backend_->setDirtyProjectChoice(2);
    backend_->topbarNewProject();
    QCoreApplication::processEvents();
    QVERIFY(editor->addPrimitiveToPlate(0));
    QTRY_COMPARE_WITH_TIMEOUT(editor->property("modelCount").toInt(), 1, 30000);
    editor->selectObject(0);

    QQmlComponent viewportComp(engine_);
    viewportComp.setData(R"(
        import QtQuick
        Item { property int gizmoMode: 23 }
    )", QUrl(QStringLiteral("qrc:/qml/owzx_fake_vlh_viewport.qml")));
    QVERIFY2(!viewportComp.isError(), qPrintable(viewportComp.errorString()));
    std::unique_ptr<QObject> viewport(viewportComp.create());
    QVERIFY(viewport != nullptr);

    QQmlComponent comp(engine_, QUrl(QStringLiteral("qrc:/qml/OWzx/panels/prepare/PrepareVariableLayerHeightPanel.qml")));
    QVERIFY2(!comp.isError(), qPrintable(comp.errorString()));
    QQuickWindow *win = new QQuickWindow;
    win->resize(900, 700);
    std::unique_ptr<QObject> panel(comp.createWithInitialProperties(QVariantMap{
        {"parent", QVariant::fromValue(win->contentItem())},
        {"width", 900.0},
        {"height", 700.0},
        {"editorVm", QVariant::fromValue(static_cast<QObject *>(editor))},
        {"viewport3d", QVariant::fromValue(viewport.get())},
        {"gizmoPanelTopOffset", 40}
    }));
    QVERIFY2(panel, qPrintable(comp.errorString()));
    panel->setParent(win);
    win->show();
    QVERIFY(QTest::qWaitForWindowExposed(win));
    pumpWindow(win);

    QCOMPARE(editor->variableLayerHeightAvailable(), true);
    auto *adaptiveBtn = panel->findChild<QQuickItem *>(QStringLiteral("vlhAdaptiveBtn"));
    auto *smoothBtn = panel->findChild<QQuickItem *>(QStringLiteral("vlhSmoothBtn"));
    auto *resetBtn = panel->findChild<QQuickItem *>(QStringLiteral("vlhResetBtn"));
    QVERIFY(adaptiveBtn);
    QVERIFY(smoothBtn);
    QVERIFY(resetBtn);
    QVERIFY(adaptiveBtn->isEnabled());

    auto clickBtn = [&](QQuickItem *item) {
      const QPointF p = item->mapToItem(win->contentItem(), QPointF(item->width() * 0.5, item->height() * 0.5));
      QTest::mouseClick(win, Qt::LeftButton, Qt::NoModifier, p.toPoint());
      QCoreApplication::processEvents();
      QTest::qWait(100);
    };
    clickBtn(adaptiveBtn);
    QTRY_VERIFY_WITH_TIMEOUT(editor->variableLayerHeightHasProfile(), 3000);
    QVERIFY(editor->variableLayerHeightEstimatedLayers() > 0);

    clickBtn(smoothBtn);
    QTRY_VERIFY_WITH_TIMEOUT(editor->variableLayerHeightHasProfile(), 3000);

    clickBtn(resetBtn);
    QTRY_VERIFY_WITH_TIMEOUT(!editor->variableLayerHeightHasProfile(), 3000);

    QVERIFY2(scriptErrors.messages().isEmpty(), qPrintable(scriptErrors.messages().join("\n")));
    win->hide();
    panel.reset();
    win->deleteLater();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

void QmlInteractiveUiTests::textureDisplacementPanelFlow()
{
    QmlScriptErrorCapture scriptErrors;
    auto *editor = qobject_cast<EditorViewModel *>(
        backend_->property("editorViewModel").value<QObject *>());
    QVERIFY(editor != nullptr);

    // Real project + one 20mm cube (the baked object).
    backend_->setDirtyProjectChoice(2);
    backend_->topbarNewProject();
    QCoreApplication::processEvents();
    QVERIFY(editor->addPrimitiveToPlate(0));
    QTRY_COMPARE_WITH_TIMEOUT(editor->property("modelCount").toInt(), 1, 30000);
    editor->selectObject(0);

    // Fake viewport: a real QML Item with exactly the light properties the
    // panel binds (the heavy payload travels the C++ bus, never through
    // these).
    QQmlComponent viewportComp(engine_);
    viewportComp.setData(R"(
        import QtQuick
        Item {
            property int gizmoMode: 0
            property int texturePreviewMode: 0
            property var texturePreviewUniforms: []
            property int texturePreviewObject: -1
            property int texturePreviewVolume: -1
            property var viewProjectionMatrix: []
        }
    )", QUrl(QStringLiteral("qrc:/qml/owzx_fake_viewport.qml")));
    QVERIFY2(!viewportComp.isError(), qPrintable(viewportComp.errorString()));
    std::unique_ptr<QObject> viewport(viewportComp.create());
    QVERIFY(viewport != nullptr);

    // Generated grayscale checkerboard PNG (the "import from file" source).
    const QString pngPath = tempDir_->filePath(QStringLiteral("b5b_checker.png"));
    QImage gray(32, 32, QImage::Format_Grayscale8);
    for (int y = 0; y < 32; ++y)
      for (int x = 0; x < 32; ++x)
        gray.setPixel(x, y, ((x / 8) + (y / 8)) % 2 == 0 ? 255 : 0);
    QVERIFY(gray.save(pngPath, "PNG"));

    QQuickWindow *win = new QQuickWindow;
    win->resize(1000, 800);
    QQmlComponent panelComp(
        engine_, QUrl(QStringLiteral(
                     "qrc:/qml/OWzx/panels/prepare/PrepareTextureDisplacementPanel.qml")));
    QVERIFY2(!panelComp.isError(),
             qPrintable(QStringLiteral("panel compile error: %1")
                            .arg(panelComp.errorString())));
    std::unique_ptr<QObject> panelObj(panelComp.createWithInitialProperties(
        QVariantMap{{"editorVm", QVariant::fromValue(editor)},
                    {"viewport3d", QVariant::fromValue(viewport.get())},
                    {"gizmoPanelTopOffset", 0},
                    {"parent", QVariant::fromValue(win->contentItem())}}));
    QVERIFY2(panelObj, qPrintable(QStringLiteral("panel instantiate error: %1")
                                      .arg(panelComp.errorString())));
    QQuickItem *panel = qobject_cast<QQuickItem *>(panelObj.get());
    QVERIFY(panel != nullptr);
    win->show();
    QTest::qWaitForWindowExposed(win);
    QCoreApplication::processEvents();

    // ── Activation: the panel shows only in the texture-displacement mode. ──
    QCOMPARE(panel->property("visible").toBool(), false);
    viewport->setProperty("gizmoMode", 22); // GLViewport.GizmoTextureDisplacement
    QCoreApplication::processEvents();
    QCOMPARE(panel->property("visible").toBool(), true);
    // Paint Kind 4 routing is the bridge's job; the panel flow pins the kind
    // so strokes target the active texture slot (what the bridge does on a
    // live toolbar click).
    editor->setProperty("activePaintKind", 4);
    QCOMPARE(editor->property("activePaintKind").toInt(), 4);

    // ── Layer add from the generated PNG (the dialog's onAccepted route). ──
    const int layerIndex = editor->addTextureLayerFromFile(
        QUrl::fromLocalFile(pngPath).toString());
    QTRY_COMPARE_WITH_TIMEOUT(
        editor->property("textureDisplacementLayers").value<QVariantList>().size(),
        1, 10000);
    QVERIFY(layerIndex >= 0);
    QCOMPARE(editor->property("activeTextureLayerIndex").toInt(), 0);

    // ── Parameter edits through the same channel the panel controls drive. ──
    QVERIFY(editor->updateTextureLayerParam(0, QStringLiteral("depth_mm"), 1.5));
    QVERIFY(editor->updateTextureLayerParam(0, QStringLiteral("projection_mode"), 3)); // LSCM
    QVERIFY(editor->updateTextureLayerParam(0, QStringLiteral("blend_mode"), 1));      // Subtract
    const QVariantList layers =
        editor->property("textureDisplacementLayers").value<QVariantList>();
    QCOMPARE(layers.size(), 1);
    QCOMPARE(layers.at(0).toMap().value(QStringLiteral("depth")).toFloat(), 1.5f);
    QCOMPARE(layers.at(0).toMap().value(QStringLiteral("projectionMode")).toInt(), 3);
    QCOMPARE(layers.at(0).toMap().value(QStringLiteral("blendMode")).toInt(), 1);

    // ── Preview mode (UVCheck) + async preview: the payload lands on the
    // C++ bus; the light channel follows the mode flip. ──
    {
      auto *svc = editor->textureDisplacementService();
      QVERIFY(svc != nullptr);
      QSignalSpy previewSpy(svc, &OWzx::TextureDisplacementService::previewReady);
      // Paint the whole cube so the preview has a patch.
      {
        auto mesh = editor->projectService_->volumeMeshTriangleMesh(0, 0);
        QVERIFY(mesh != nullptr);
        Slic3r::TriangleSelector selector(*mesh);
        const int facets = int(mesh->its.indices.size());
        for (int f = 0; f < facets; ++f)
          selector.set_facet(f, Slic3r::EnforcerBlockerType::ENFORCER);
        QVERIFY(editor->projectService_->writePaintToModelVolume(
            0, 0, PaintKind::TextureDisplacement, selector, 0));
      }
      QCOMPARE(viewport->property("texturePreviewMode").toInt(), 0);
      editor->setProperty("texturePreviewMode", 2); // UVCheck
      QCOMPARE(viewport->property("texturePreviewMode").toInt(), 2);
      QVERIFY(editor->requestTexturePreview());
      QTRY_COMPARE_WITH_TIMEOUT(previewSpy.count(), 1, 120000);
      QVERIFY(editor->texturePreviewMesh(0, 0) != nullptr);
      const auto sample = OWzx::TexturePreviewBus::instance().latest(0, 0);
      QVERIFY2(sample.revision > 0, "the preview payload must reach the C++ bus");
      QVERIFY(sample.data != nullptr && !sample.data->triangles.isEmpty());

      // ── Bake + undo/redo (the displaced mesh replaces the cube). ──
      const size_t preTriangles =
          editor->projectService_->volumeMeshIts(0, 0)->indices.size();
      QSignalSpy bakeSpy(svc, &OWzx::TextureDisplacementService::bakeFinished);
      editor->setProperty("texturePreviewMode", 0);
      QVERIFY(editor->bakeTextureDisplacement());
      QTRY_COMPARE_WITH_TIMEOUT(bakeSpy.count(), 1, 180000);
      QCOMPARE(bakeSpy.takeFirst().at(2).toBool(), true);
      const size_t postTriangles =
          editor->projectService_->volumeMeshIts(0, 0)->indices.size();
      QVERIFY2(postTriangles != preTriangles,
               "the bake must displace (refine/decimate) the mesh");
      editor->undo();
      QCOMPARE(editor->projectService_->volumeMeshIts(0, 0)->indices.size(),
               preTriangles);
      editor->redo();
      QCOMPARE(editor->projectService_->volumeMeshIts(0, 0)->indices.size(),
               postTriangles);
    }

    // ── UV editor dialog + projector overlay live under the panel: the
    // dialog opens over the window (its Image consumes the registered
    // texturethumb provider), the overlay's capture button exists (hidden
    // while the active layer is LSCM, not ViewProjected). ──
    // The dialog is hosted by id under the panel (TextureUvEditorDialog is a
    // CxDialog/Popup); find it via its objectName-less id child that carries
    // the title property, or directly through the panel's context property
    // set at creation. The robust route: the panel's UV editor button IS the
    // opener -- click it.
    QQuickItem *uvButton = nullptr;
    QQuickItem *overlayApply = nullptr;
    const QList<QQuickItem *> children =
        panel->findChildren<QQuickItem *>(QString(), Qt::FindChildrenRecursively);
    for (QQuickItem *it : children) {
      if (it->objectName() == QLatin1String("texDispUvEditor"))
        uvButton = it;
      if (it->objectName() == QLatin1String("texDispProjectorApply"))
        overlayApply = it;
    }
    QVERIFY(uvButton != nullptr);
    QVERIFY(uvButton->isVisible());
    QVERIFY(QMetaObject::invokeMethod(uvButton, "clicked")); // opens the dialog
    QCoreApplication::processEvents();
    QTest::qWait(150);
    QCoreApplication::processEvents();
    // A Popup opened from the button must be visible somewhere in the window.
    QObject *uvDialog = nullptr;
    const QList<QObject *> descendants =
        panel->findChildren<QObject *>(QString(), Qt::FindChildrenRecursively);
    for (QObject *c : descendants) {
      // Popups carry closePolicy (DialogButtonBox and other controls don't).
      if (uvDialog == nullptr && c->property("closePolicy").isValid() &&
          c->property("visible").isValid() && c->property("visible").toBool())
        uvDialog = c;
    }
    QVERIFY2(uvDialog != nullptr,
             "the UV editor dialog must open from the panel button");
    QVERIFY(QMetaObject::invokeMethod(uvDialog, "close"));
    QCoreApplication::processEvents();
    QTest::qWait(120);
    QCoreApplication::processEvents();
    QMetaObject::invokeMethod(uvDialog, "close");
    QCoreApplication::processEvents();
    Q_UNUSED(overlayApply)

    // ── Zero QML script errors across the whole flow. ──
    QVERIFY2(scriptErrors.messages().isEmpty(),
             qPrintable(scriptErrors.messages().join(QStringLiteral("; "))));

    win->hide();
    win->deleteLater();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

void QmlInteractiveUiTests::workflowAndTreeKeyboardAccess()
{
  QmlScriptErrorCapture errors;
  auto *window = loadMainWindow();
  QVERIFY(window);
  auto *config = qobject_cast<ConfigViewModel *>(backend_->configViewModel());
  auto *editor = qobject_cast<EditorViewModel *>(backend_->editorViewModel());
  QVERIFY(config && editor);
  const auto cleanup = qScopeGuard([&] {
    config->requestGlobalScope();
    releaseMainWindow(window);
  });
  const auto find = [&](const QString &name) {
    return namedVisualChild(window->contentItem(), name);
  };
  const int prepare = backend_->property("tp3DEditor").toInt();
  const int preview = backend_->property("tpPreview").toInt();
  backend_->setDirtyProjectChoice(2);
  backend_->topbarNewProject();
  backend_->requestSelectTab(backend_->property("tpHome").toInt());
  auto *prepareTab = find(QStringLiteral("workflowTab%1").arg(prepare));
  auto *previewTab = find(QStringLiteral("workflowTab%1").arg(preview));
  QVERIFY(prepareTab && previewTab);
  for (auto *button : {prepareTab, previewTab}) {
    auto *accessible = QAccessible::queryAccessibleInterface(button);
    QVERIFY(accessible);
    QCOMPARE(accessible->role(), QAccessible::Button);
    QVERIFY(!accessible->text(QAccessible::Name).trimmed().isEmpty());
    QVERIFY(button->activeFocusOnTab());
  }
  prepareTab->forceActiveFocus(Qt::TabFocusReason);
  QTest::keyClick(window, Qt::Key_Return);
  QTRY_COMPARE(backend_->property("currentPage").toInt(), prepare);
  prepareTab->forceActiveFocus(Qt::TabFocusReason);
  QTest::keyClick(window, Qt::Key_Tab);
  QTRY_VERIFY(previewTab->hasActiveFocus());
  QTest::keyClick(window, Qt::Key_Backtab, Qt::ShiftModifier);
  QTRY_VERIFY(prepareTab->hasActiveFocus());
  QTest::keyClick(window, Qt::Key_Tab);
  QTRY_VERIFY(previewTab->hasActiveFocus());
  QCOMPARE(backend_->property("currentPage").toInt(), prepare);
  QTest::keyClick(window, Qt::Key_Space);
  QTRY_COMPARE(backend_->property("currentPage").toInt(), preview);
  QVERIFY(clickItemCenter(window, prepareTab));
  QTRY_COMPARE(backend_->property("currentPage").toInt(), prepare);
  config->requestGlobalScope();
  QVERIFY(editor->loadFile(fixturePath(QStringLiteral("tests/test_models/Block20XY.stl"))));
  QTRY_COMPARE_WITH_TIMEOUT(editor->modelCount(), 1, 30000);
  editor->clearObjectSelection();
  QVERIFY(clickItemCenter(window, find(QStringLiteral("objectScopeButton"))));
  auto *tree = find(QStringLiteral("prepareObjectTree"));
  QVERIFY(tree && tree->isVisible() && tree->activeFocusOnTab());
  auto *accessible = QAccessible::queryAccessibleInterface(tree);
  QVERIFY(accessible);
  QCOMPARE(accessible->role(), QAccessible::Tree);
  QVERIFY(!accessible->text(QAccessible::Name).isEmpty());
  QQuickItem *row = nullptr;
  QTRY_VERIFY((row = find(QStringLiteral("objectTreeRow1"))) && row->isVisible());
  auto *item = QAccessible::queryAccessibleInterface(row);
  QVERIFY(item);
  QCOMPARE(item->role(), QAccessible::TreeItem);
  QCOMPARE(item->text(QAccessible::Name), row->property("display").toString());
  QVERIFY(!item->text(QAccessible::Name).isEmpty());
  if (!shotsDir_.isEmpty())
    QVERIFY(window->grabWindow().save(QDir(shotsDir_).filePath(QStringLiteral("tree-controls.png"))));
  const int expandedRows = tree->property("rows").toInt();
  auto *expander = find(QStringLiteral("objectTreeExpander0"));
  QVERIFY(expander && clickItemCenter(window, expander));
  QTRY_COMPARE(tree->property("rows").toInt(), expandedRows - 1);
  expander = find(QStringLiteral("objectTreeExpander0"));
  QVERIFY(expander && clickItemCenter(window, expander));
  QTRY_COMPARE(tree->property("rows").toInt(), expandedRows);
  auto *printable = find(QStringLiteral("objectTreePrintableToggle1"));
  QVERIFY(printable && clickItemCenter(window, printable));
  QTRY_VERIFY(!editor->projectService()->objectPrintable(0));
  QTRY_VERIFY((printable = find(QStringLiteral("objectTreePrintableToggle1"))) && printable->isVisible());
  QVERIFY(clickItemCenter(window, printable));
  QTRY_VERIFY(editor->projectService()->objectPrintable(0));
  editor->clearObjectSelection();
  tree->forceActiveFocus(Qt::TabFocusReason);
  QTRY_COMPARE(tree->property("currentRow").toInt(), 0);
  QTest::keyClick(window, Qt::Key_Right);
  if (tree->property("currentRow").toInt() == 0)
    QTest::keyClick(window, Qt::Key_Down);
  QTRY_COMPARE(tree->property("currentRow").toInt(), 1);
  QTest::keyClick(window, Qt::Key_Return);
  QTRY_COMPARE(editor->selectedSourceObjectIndex(), 0);
  QTRY_COMPARE(config->settingsScope(), QStringLiteral("object"));
  // Metal may deliver the asynchronous thumbnail between any two keys.
  QBuffer thumbnail;
  QVERIFY(thumbnail.open(QIODevice::WriteOnly));
  QImage icon(16, 16, QImage::Format_RGBA8888);
  icon.fill(Qt::green);
  QVERIFY(icon.save(&thumbnail, "PNG"));
  QVERIFY(editor->setPlateThumbnailFromBase64(0, QString::fromLatin1(thumbnail.data().toBase64())));
  QCOMPARE(tree->property("currentRow").toInt(), 1);
  QCOMPARE(window->activeFocusItem(), tree);
  QTest::keyClick(window, Qt::Key_Space, Qt::ControlModifier);
  QCOMPARE(tree->property("currentRow").toInt(), 1);
  QCOMPARE(window->activeFocusItem(), tree);
  QTRY_COMPARE(editor->selectedObjectCount(), 0);
  QCOMPARE(tree->property("currentRow").toInt(), 1);
  QCOMPARE(window->activeFocusItem(), tree);
  QTest::keyClick(window, Qt::Key_Space);
  QCOMPARE(window->activeFocusItem(), tree);
  QTRY_COMPARE(editor->selectedSourceObjectIndex(), 0);
  const bool originalDrop = editor->selectionAutoDrop();
  QTest::keyClick(window, Qt::Key_D, Qt::ShiftModifier);
  QCOMPARE(editor->selectionAutoDrop(), originalDrop);
  QTest::keyClick(window, Qt::Key_D);
  QTRY_COMPARE(editor->selectionAutoDrop(), !originalDrop);
  // Toggling placement can reset the tree. Wait for the replacement
  // delegate to be laid out before computing its mouse position.
  QTRY_VERIFY((row = find(QStringLiteral("objectTreeRow1"))) && row->isVisible()
              && row->width() > 0 && row->height() > 0
              && row->property("sourceObjectIndex").toInt() == 0
              && tree->boundingRect().contains(row->mapToItem(tree, row->boundingRect().center())));
  const QPoint center = row->mapToScene(QPointF(row->width() / 2, row->height() / 2)).toPoint();
  QVERIFY(window->contentItem()->contains(center));
  QTest::mouseClick(window, Qt::RightButton, Qt::NoModifier, center);
  if (!shotsDir_.isEmpty())
    QVERIFY(window->grabWindow().save(QDir(shotsDir_).filePath(QStringLiteral("tree-menu.png"))));
  QQuickItem *dropAction = nullptr;
  QTRY_VERIFY((dropAction = find(QStringLiteral("objectAutoDropAction"))) && dropAction->isVisible());
  QVERIFY(dropAction->isEnabled());
  QCOMPARE(dropAction->property("checked").toBool(), !originalDrop);
  // A long object menu scrolls on compact windows. Navigate the real menu
  // until the action is highlighted before clicking its visible row.
  for (int n = 0; n < 80 && !dropAction->property("highlighted").toBool(); ++n)
    QTest::keyClick(window, Qt::Key_Down);
  QVERIFY(dropAction->property("highlighted").toBool());
  QTRY_VERIFY(window->contentItem()->contains(dropAction->mapToScene(
      QPointF(dropAction->width() / 2, dropAction->height() / 2))));
  QVERIFY(clickItemCenter(window, dropAction));
  QTRY_COMPARE(editor->selectionAutoDrop(), originalDrop);
  QVERIFY2(errors.messages().isEmpty(), qPrintable(errors.messages().join(QStringLiteral(" | "))));
}

void QmlInteractiveUiTests::navigationPreferencesDriveSharedViewport()
{
  QmlScriptErrorCapture errors;
  auto *settings = backend_->settingsViewModel();
  QVERIFY(settings);
  const auto category = settings->property("prefCategory");
  const auto language = settings->property("languageIndex");
  const auto style = settings->property("cameraNavStyle");
  const auto speed = settings->property("cameraOrbitMultiplier");
  auto *window = loadMainWindow();
  QVERIFY(window);
  const auto cleanup = qScopeGuard([&] {
    settings->setProperty("cameraNavStyle", style);
    settings->setProperty("cameraOrbitMultiplier", speed);
    settings->setProperty("prefCategory", category);
    settings->setProperty("languageIndex", language);
    releaseMainWindow(window);
  });
  backend_->requestSelectTab(backend_->property("tp3DEditor").toInt());
  RhiViewport *view = nullptr;
  QTRY_VERIFY((view = window->findChild<RhiViewport *>()) && view->isVisible());
  const auto find = [&](const char *name) {
    return namedVisualChild(window->contentItem(), QString::fromLatin1(name));
  };
  QTest::keyClick(window, kPreferencesKey, Qt::ControlModifier);
  QTRY_VERIFY(find("preferenceCategory4") && find("preferenceCategory4")->isVisible());
  QVERIFY(clickItemCenter(window, find("preferenceCategory4")));
  auto *combo = find("cameraNavStyleCombo");
  auto *input = find("cameraOrbitMultiplierInput");
  auto *leftDrag = find("leftMouseDragActionCombo");
  QVERIFY(combo && input && leftDrag);
  combo->forceActiveFocus();
  QTest::keyClick(window, Qt::Key_Down);
  QTRY_COMPARE(view->cameraNavStyle(), 1);
  QVERIFY(!leftDrag->isEnabled());
  input->forceActiveFocus();
  QVERIFY(QMetaObject::invokeMethod(input, "selectAll"));
  for (const auto key : {Qt::Key_1, Qt::Key_Period, Qt::Key_5, Qt::Key_Return})
    QTest::keyClick(window, key);
  QTRY_COMPARE(view->cameraOrbitMultiplier(), 1.5);
  // MAC-76: Developer Mode toggle in Advanced unlocks category 8, and update
  // check signal reaches PreferencesDialog via global Backend.
  QVERIFY(!find("preferenceCategory8") || !find("preferenceCategory8")->isVisible());
  QVERIFY(find("preferenceCategory7") && find("preferenceCategory7")->isVisible());
  QVERIFY(clickItemCenter(window, find("preferenceCategory7")));
  auto *devSwitch = find("advancedDeveloperModeSwitch");
  QVERIFY(devSwitch && devSwitch->isVisible());
  QVERIFY(clickItemCenter(window, devSwitch));
  QTRY_VERIFY(find("preferenceCategory8") && find("preferenceCategory8")->isVisible());
  QVERIFY(clickItemCenter(window, devSwitch));
  QTRY_VERIFY(!find("preferenceCategory8") || !find("preferenceCategory8")->isVisible());
  auto *prefsDlg = window->findChild<QObject *>(QStringLiteral("preferencesDialog"));
  QVERIFY(prefsDlg);
  emit backend_->updateCheckFinished(true, false, QStringLiteral("MAC76-OK"));
  QTRY_COMPARE(prefsDlg->property("updateCheckMessage").toString(), QStringLiteral("MAC76-OK"));
  // Exercise the language row with actual mouse and keyboard events.
  QVERIFY(clickItemCenter(window, find("preferenceCategory2")));
  QTRY_VERIFY(find("preferenceLanguageRow4") && find("preferenceLanguageRow4")->isVisible());
  QVERIFY(clickItemCenter(window, find("preferenceLanguageRow4")));
  QTRY_COMPARE(settings->property("languageIndex").toInt(), 4);
  QTRY_VERIFY(find("preferenceLanguageRow4")->property("isSelected").toBool());
  QTest::keyClick(window, Qt::Key_Down);
  QTest::keyClick(window, Qt::Key_Space);
  QTRY_COMPARE(settings->property("languageIndex").toInt(), 5);
  QTest::keyClick(window, Qt::Key_Escape);
  QTRY_VERIFY(!find("cameraNavStyleCombo") || !find("cameraNavStyleCombo")->isVisible());
  const auto eye = view->cameraEye();
  float dx, dz;
  PrepareSceneData::plateGridOffset(view->currentPlateIndex(), view->plateCount(),
                                    view->bedWidth(), view->bedDepth(), dx, dz);
  const auto projectedPivot = [&] {
    return view->projectWorldToScreen(view->bedOriginX() + view->bedWidth() / 2 + dx, 0,
                                     -(view->bedOriginY() + view->bedDepth() / 2) + dz);
  };
  const auto pivot = projectedPivot();
  const auto start = view->boundingRect().center();
  const auto hover = [&](QPointF pos, Qt::KeyboardModifiers mods) {
    const auto scene = view->mapToScene(pos);
    QMouseEvent event(QEvent::MouseMove, scene, window->mapToGlobal(scene),
                      Qt::NoButton, Qt::NoButton, mods);
    QCoreApplication::sendEvent(window, &event);
  };
  hover(start, Qt::AltModifier | Qt::ShiftModifier);
  hover(start + QPointF(12, 4), Qt::AltModifier | Qt::ShiftModifier);
  QCOMPARE(view->cameraEye(), eye);
  hover(start, Qt::AltModifier);
  hover(start + QPointF(38, 8), Qt::AltModifier);
  QVERIFY((view->cameraEye() - eye).length() > 1.f);
  QVERIFY(view->cameraInteracting());
  // Rotation fixes the active plate on screen even if the camera target
  // was offset by the previous multi-plate view.
  QVERIFY(QLineF(pivot, projectedPivot()).length() < .2);
  const auto center = view->cameraTarget();
  hover(start, Qt::ShiftModifier);
  hover(start + QPointF(30, 9), Qt::ShiftModifier);
  QVERIFY((view->cameraTarget() - center).length() > 1.f);
  hover(start, Qt::NoModifier);
  QTRY_VERIFY_WITH_TIMEOUT(!view->cameraInteracting(), 2000);
  QVERIFY2(errors.messages().isEmpty(), qPrintable(errors.messages().join(QStringLiteral(" | "))));
}

// UPSTREAM-SNAP: the move-gizmo drag quantizes the drag-start-relative
// projection to 1 mm while Shift is held (GLGizmoMove3D::calc_projection,
// "Move: press to snap by 1mm", KBShortcutsDialog.cpp:202). Driven through
// the real window input path -- hover pick -> press -> modified moves -- so
// every assertion observes the live drag chain, not source spelling. Locks:
// (a) Shift frames land exactly on the 1 mm grid anchored at the drag
// start; (b) releasing Shift mid-drag resumes raw pointer tracking (no
// snap lock); (c) pressing Shift again re-quantizes the ABSOLUTE
// displacement onto the same grid, which a per-increment rounding
// implementation would fail (it would stay at the off-grid free position
// and accumulate rounding drift); (d) the drag coalesces into one undo
// step restoring the exact start pose.
void QmlInteractiveUiTests::moveGizmoShiftDragSnapsTo1mmWithoutDrift()
{
  dismissInheritedNotifications();
  QmlScriptErrorCapture scriptErrors;
  auto *editor = qobject_cast<EditorViewModel *>(
      backend_->property("editorViewModel").value<QObject *>());
  QVERIFY(editor != nullptr);
  backend_->setDirtyProjectChoice(2);
  backend_->topbarNewProject();
  QCoreApplication::processEvents();
  QVERIFY(editor->addPrimitiveToPlate(0));
  QTRY_COMPARE_WITH_TIMEOUT(editor->property("modelCount").toInt(), 1, 30000);
  editor->selectObject(0);

  auto *window = loadMainWindow();
  QVERIFY(window != nullptr);
  backend_->requestSelectTab(backend_->property("tp3DEditor").toInt());
  RhiViewport *view = nullptr;
  QTRY_VERIFY((view = window->findChild<RhiViewport *>()) && view->isVisible());
  const auto cleanup = qScopeGuard([&] {
    view->setGizmoMode(int(RhiViewport::GizmoMove));
    backend_->setDirtyProjectChoice(2);
    backend_->topbarNewProject();
    QCoreApplication::processEvents();
    QTest::qWait(60);
    QCoreApplication::processEvents();
    QVERIFY2(scriptErrors.messages().isEmpty(),
             qPrintable(QStringLiteral("QML script errors: %1")
                            .arg(scriptErrors.messages().join(QStringLiteral(" | ")))));
    releaseMainWindow(window);
  });

  view->setGizmoMode(int(RhiViewport::GizmoMove));
  // Straight-down camera (upstream select_view "top"): the +X axis runs
  // horizontally on screen, so rayToAxisT stays well conditioned while the
  // cursor travels along the projected arrow.
  view->selectView(QStringLiteral("top"));
  QTRY_VERIFY_WITH_TIMEOUT(!view->cameraInteracting(), 5000);
  QCoreApplication::processEvents();

  // The drawn gizmo pivots on the union AABB center of the selected
  // object's batches (GizmoCenter::fromSelectedIndices contract) -- the
  // snapshot batches carry exactly those bounds.
  const auto snapshot = view->currentSceneSnapshot();
  QVERIFY(snapshot && !snapshot->isEmpty());
  QVector3D lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f};
  for (const OWzx::SceneBatchSnapshot &batch : snapshot->batches) {
    if (batch.sourceObjectIndex != 0)
      continue;
    lo = QVector3D(qMin(lo.x(), batch.worldBounds.minX),
                   qMin(lo.y(), batch.worldBounds.minY),
                   qMin(lo.z(), batch.worldBounds.minZ));
    hi = QVector3D(qMax(hi.x(), batch.worldBounds.maxX),
                   qMax(hi.y(), batch.worldBounds.maxY),
                   qMax(hi.z(), batch.worldBounds.maxZ));
  }
  QVERIFY2(lo.x() <= hi.x(), "the selected object must own pick-scene batches");
  const QVector3D pivot = (lo + hi) * 0.5f;

  // Grabber cone mid: the arrow body spans local 0.78..1.00 along its axis
  // (GizmoGeometry kMoveVerts) scaled by gizmoWorldScale (GizmoMath.cpp:342)
  // -- the exact body pickMoveAxis raycasts, so the hover probe and the
  // press share one target without the test duplicating pick geometry.
  const float gizmoScale =
      std::max((pivot - view->cameraEye()).length() * 0.15f, 5.0f);
  const QPointF coneMid = view->projectWorldToScreen(
      pivot.x() + 0.89f * gizmoScale, pivot.y(), pivot.z());

  const auto sendMove = [&](const QPointF &viewPos, Qt::MouseButtons buttons,
                            Qt::KeyboardModifiers mods) {
    const QPointF scene = view->mapToScene(viewPos);
    QMouseEvent event(QEvent::MouseMove, scene, window->mapToGlobal(scene),
                      Qt::NoButton, buttons, mods);
    QCoreApplication::sendEvent(window, &event);
    QCoreApplication::processEvents();
  };

  // Locate the +X grabber through the REAL hover pick (hoverMoveEvent ->
  // updateGizmoHandleHover -> pickMoveAxis): probe a small screen
  // neighborhood of the projected cone mid until the live hover reports
  // handle 1.
  QPointF grab = coneMid;
  bool hovering = false;
  const QPointF probes[] = {
      {0, 0}, {4, 0}, {-4, 0}, {0, 4}, {0, -4}, {6, 3}, {6, -3},
      {-6, 3}, {-6, -3}, {9, 0}, {12, 0}, {-9, 0}};
  for (const QPointF &probe : probes) {
    grab = coneMid + probe;
    sendMove(grab, Qt::NoButton, Qt::NoModifier);
    if (view->hoveredGizmoHandle() == 1) {
      hovering = true;
      break;
    }
  }
  QVERIFY2(hovering,
           "the +X move grabber cone must be hoverable at its projected tip");

  QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, view->mapToScene(grab).toPoint());
  QCoreApplication::processEvents();

  const auto pos = [&] { return editor->projectService_->objectPosition(0); };
  const QVector3D startPos = pos();
  const auto onGrid = [](float delta) {
    return qAbs(delta - std::round(delta)) < 1e-3f;
  };

  // 1) Shift-held drag: every frame lands EXACTLY on the 1 mm grid relative
  //    to the drag start, only X moves, and the object advances each frame.
  float lastX = startPos.x();
  for (int step = 1; step <= 5; ++step) {
    grab += QPointF(7, 0);
    sendMove(grab, Qt::LeftButton, Qt::ShiftModifier);
    const float x = pos().x();
    QVERIFY2(x != lastX, "the Shift drag must translate the object every frame");
    const float delta = x - startPos.x();
    QVERIFY2(onGrid(delta),
             qPrintable(QStringLiteral("Shift frame %1: delta %2 is off the 1 mm grid")
                            .arg(step).arg(delta)));
    QCOMPARE(pos().y(), startPos.y());
    QCOMPARE(pos().z(), startPos.z());
    lastX = x;
  }

  // 2) Shift released mid-drag: raw pointer tracking resumes -- the object
  //    keeps moving and leaves the grid (no snap lock, no quantization of
  //    the resumed motion).
  bool sawOffGrid = false;
  for (const int px : {3, 2, 3}) {
    grab += QPointF(px, 0);
    sendMove(grab, Qt::LeftButton, Qt::NoModifier);
    const float x = pos().x();
    QVERIFY2(x != lastX, "the free drag must keep following the pointer");
    sawOffGrid = sawOffGrid || !onGrid(x - startPos.x());
    lastX = x;
  }
  QVERIFY2(sawOffGrid,
           "after releasing Shift the drag must leave the 1 mm grid");

  // 3) Shift pressed again mid-drag: the ABSOLUTE displacement from the
  //    drag start re-quantizes onto the SAME grid. A per-increment rounding
  //    implementation would stay anchored at the off-grid free position
  //    here and accumulate rounding drift instead.
  for (int step = 1; step <= 2; ++step) {
    grab += QPointF(7, 0);
    sendMove(grab, Qt::LeftButton, Qt::ShiftModifier);
    const float delta = pos().x() - startPos.x();
    QVERIFY2(onGrid(delta),
             qPrintable(QStringLiteral("re-snapped frame %1: delta %2 is off the 1 mm grid")
                            .arg(step).arg(delta)));
    lastX = pos().x();
  }
  QVERIFY2(qAbs(lastX - startPos.x()) > 1.f, "the drag must end displaced");
  QCOMPARE(pos().y(), startPos.y());
  QCOMPARE(pos().z(), startPos.z());

  // 4) Release: the whole drag coalesces into ONE undo step that restores
  //    the exact start pose (upstream on_stop_dragging do_move snapshot).
  QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, view->mapToScene(grab).toPoint());
  QCoreApplication::processEvents();
  QTest::qWait(60);
  QCoreApplication::processEvents();
  QVERIFY(editor->canUndo());
  editor->undo();
  const QVector3D restored = pos();
  QCOMPARE(restored.x(), startPos.x());
  QCOMPARE(restored.y(), startPos.y());
  QCOMPARE(restored.z(), startPos.z());
}

// Multi-select Move gizmo regression (upstream Selection::translate +
// GLGizmoMove3D::on_is_activable / do_move): verifies (a) stale instance
// selection clears on selectAllVisibleObjects(), (b) pressing M after
// multi-selection re-enters Move from another tool, (c) dragging the
// union-center +X grabber translates both selected objects by the exact same
// delta while leaving an unselected object untouched, (d) one undo/redo step
// restores/reapplies both objects, and (e) single-select dragging still moves
// only the selected object.
void QmlInteractiveUiTests::moveGizmoMultiSelectTranslatesAllAndUndoesAsOne()
{
  dismissInheritedNotifications();
  QmlScriptErrorCapture scriptErrors;
  auto *editor = qobject_cast<EditorViewModel *>(
      backend_->property("editorViewModel").value<QObject *>());
  QVERIFY(editor != nullptr);
  auto *undo = editor->undoRedoManager();
  QVERIFY(undo != nullptr);
  backend_->setDirtyProjectChoice(2);
  backend_->topbarNewProject();
  QCoreApplication::processEvents();

  // Add 3 distinct objects on plate 0.
  QVERIFY(editor->addPrimitiveToPlate(0));
  QVERIFY(editor->addPrimitiveToPlate(0));
  QVERIFY(editor->addPrimitiveToPlate(0));
  QTRY_COMPARE_WITH_TIMEOUT(editor->property("modelCount").toInt(), 3, 30000);

  // Stale instance selection must clear on selectAllVisibleObjects().
  editor->selectSourceObject(0);
  QVERIFY(editor->addSelectedInstance());
  editor->selectInstanceBySource(0, 1);
  QCOMPARE(editor->selectedInstanceIndex(), 1);
  editor->selectAllVisibleObjects();
  QCOMPARE(editor->selectedInstanceIndex(), -1);
  QVERIFY(editor->selectedInstanceKeys().isEmpty());
  QCOMPARE(editor->projectService_->objectInstanceCount(0), 2);
  // Remove the temporary extra instance so objects 0..2 are single-instance.
  editor->selectInstanceBySource(0, 1);
  QVERIFY(editor->removeSelectedInstance());
  QCoreApplication::processEvents();

  // Separate the three objects cleanly on plate 0.
  const QVector3D base0 = editor->projectService_->objectPosition(0);
  const QVector3D base1 = editor->projectService_->objectPosition(1);
  const QVector3D base2 = editor->projectService_->objectPosition(2);
  QVERIFY(editor->projectService_->setObjectPosition(0, -40.0f, base0.y(), 0.0f));
  QVERIFY(editor->projectService_->setObjectPosition(1, 40.0f, base1.y(), 0.0f));
  QVERIFY(editor->projectService_->setObjectPosition(2, 0.0f, base2.y(), 50.0f));

  auto *window = loadMainWindow();
  QVERIFY(window != nullptr);
  backend_->requestSelectTab(backend_->property("tp3DEditor").toInt());
  RhiViewport *view = nullptr;
  QTRY_VERIFY((view = window->findChild<RhiViewport *>()) && view->isVisible());
  const auto cleanup = qScopeGuard([&] {
    view->setGizmoMode(int(RhiViewport::GizmoMove));
    backend_->setDirtyProjectChoice(2);
    backend_->topbarNewProject();
    QCoreApplication::processEvents();
    QTest::qWait(60);
    QCoreApplication::processEvents();
    QVERIFY2(scriptErrors.messages().isEmpty(),
             qPrintable(QStringLiteral("QML script errors: %1")
                            .arg(scriptErrors.messages().join(QStringLiteral(" | ")))));
    releaseMainWindow(window);
  });

  // Start from Rotate mode, select objects 0 and 1 (leave 2 unselected), then
  // enter Move via the real M shortcut.
  view->setGizmoMode(int(RhiViewport::GizmoRotate));
  editor->selectSourceObject(0);
  editor->toggleSourceObjectSelection(1);
  QTRY_COMPARE(view->selectedSourceObjectIndices().size(), 2);
  QVERIFY(editor->canActivateGizmo(int(RhiViewport::GizmoMove)));
  QVERIFY((editor->availableGizmoMask() & (1 << int(RhiViewport::GizmoMove))) != 0);

  view->forceActiveFocus();
  QCoreApplication::processEvents();
  QTest::keyClick(window, Qt::Key_M);
  QTRY_COMPARE_WITH_TIMEOUT(view->gizmoMode(), int(RhiViewport::GizmoMove), 3000);

  view->selectView(QStringLiteral("top"));
  QTRY_VERIFY_WITH_TIMEOUT(!view->cameraInteracting(), 5000);
  view->update();
  QCoreApplication::processEvents();
  QTest::qWait(50);
  QCoreApplication::processEvents();

  const auto unionPivot = [&](const QList<int> &targetIndices, const QList<int> &rows) {
    const auto snapshot = view->currentSceneSnapshot();
    QVector3D lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f};
    if (snapshot && !snapshot->isEmpty()) {
      for (const OWzx::SceneBatchSnapshot &batch : snapshot->batches) {
        if (!targetIndices.contains(batch.sourceObjectIndex)
            || (!rows.isEmpty() && !rows.contains(batch.instanceIndex)))
          continue;
        lo = QVector3D(qMin(lo.x(), batch.worldBounds.minX),
                       qMin(lo.y(), batch.worldBounds.minY),
                       qMin(lo.z(), batch.worldBounds.minZ));
        hi = QVector3D(qMax(hi.x(), batch.worldBounds.maxX),
                       qMax(hi.y(), batch.worldBounds.maxY),
                       qMax(hi.z(), batch.worldBounds.maxZ));
      }
    }
    return std::pair<bool, QVector3D>{lo.x() <= hi.x(), (lo + hi) * 0.5f};
  };

  const auto sendMove = [&](const QPointF &viewPos, Qt::MouseButtons buttons,
                            Qt::KeyboardModifiers mods) {
    const QPointF scene = view->mapToScene(viewPos);
    QMouseEvent event(QEvent::MouseMove, scene, window->mapToGlobal(scene),
                      Qt::NoButton, buttons, mods);
    QCoreApplication::sendEvent(window, &event);
    QCoreApplication::processEvents();
  };

  const auto dragPlusX = [&](const QList<int> &targetIndices, int steps, int stepPx, QList<int> rows = {}) {
    const auto [ok, pivot] = unionPivot(targetIndices, rows);
    QVERIFY2(ok, "selected objects must own pick-scene batches");
    const float gizmoScale =
        std::max((pivot - view->cameraEye()).length() * 0.15f, 5.0f);
    const QPointF coneMid = view->projectWorldToScreen(
        pivot.x() + 0.89f * gizmoScale, pivot.y(), pivot.z());
    QPointF grab = coneMid;
    bool hovering = false;
    const QPointF probes[] = {
        {0, 0}, {4, 0}, {-4, 0}, {0, 4}, {0, -4}, {6, 3}, {6, -3},
        {-6, 3}, {-6, -3}, {9, 0}, {12, 0}, {-9, 0}};
    for (const QPointF &probe : probes) {
      grab = coneMid + probe;
      sendMove(grab, Qt::NoButton, Qt::NoModifier);
      if (view->hoveredGizmoHandle() == 1) {
        hovering = true;
        break;
      }
    }
    QVERIFY2(hovering, "the +X move grabber cone must be hoverable");
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, view->mapToScene(grab).toPoint());
    QCoreApplication::processEvents();
    for (int step = 0; step < steps; ++step) {
      grab += QPointF(stepPx, 0);
      sendMove(grab, Qt::LeftButton, Qt::ShiftModifier);
    }
    // Qt can deliver a final motion at release. Keep snap active until button-up.
    QTest::mouseRelease(window, Qt::LeftButton, Qt::ShiftModifier, view->mapToScene(grab).toPoint());
    QCoreApplication::processEvents();
    QTest::qWait(60);
    QCoreApplication::processEvents();
  };

  const int undoBefore = undo->stack()->index();
  const QVector3D start0 = editor->projectService_->objectPosition(0);
  const QVector3D start1 = editor->projectService_->objectPosition(1);
  const QVector3D start2 = editor->projectService_->objectPosition(2);

  // Drag multi-selection {0, 1} along +X.
  dragPlusX({0, 1}, 3, 12);

  const QVector3D moved0 = editor->projectService_->objectPosition(0);
  const QVector3D moved1 = editor->projectService_->objectPosition(1);
  const QVector3D moved2 = editor->projectService_->objectPosition(2);
  const QVector3D delta0 = moved0 - start0;
  const QVector3D delta1 = moved1 - start1;

  QVERIFY2(delta0.x() > 1.0f, "multi-select drag must translate object 0 along +X");
  QVERIFY2(qAbs(delta0.x() - delta1.x()) < 1e-3f
               && qAbs(delta0.y() - delta1.y()) < 1e-3f
               && qAbs(delta0.z() - delta1.z()) < 1e-3f,
           "all selected objects must move by the exact same delta");
  QVERIFY(qAbs(delta0.y()) < 1e-3f && qAbs(delta0.z()) < 1e-3f);
  QCOMPARE(moved2, start2);
  QCOMPARE(undo->stack()->index(), undoBefore + 1);

  // Single undo restores both selected objects; single redo reapplies both.
  editor->undo();
  QCoreApplication::processEvents();
  QCOMPARE(editor->projectService_->objectPosition(0), start0);
  QCOMPARE(editor->projectService_->objectPosition(1), start1);
  QCOMPARE(editor->projectService_->objectPosition(2), start2);

  editor->redo();
  QCoreApplication::processEvents();
  QCOMPARE(editor->projectService_->objectPosition(0), moved0);
  QCOMPARE(editor->projectService_->objectPosition(1), moved1);
  QCOMPARE(editor->projectService_->objectPosition(2), start2);

  // Single-select legacy behavior: dragging object 0 leaves 1 and 2 untouched.
  editor->selectSourceObject(0);
  QTRY_COMPARE(view->selectedSourceObjectIndices().size(), 1);
  view->update();
  QCoreApplication::processEvents();
  dragPlusX({0}, 2, 12);

  const QVector3D singleMoved0 = editor->projectService_->objectPosition(0);
  QVERIFY2(singleMoved0.x() > moved0.x() + 1.0f, "single-select drag must move object 0");
  QCOMPARE(editor->projectService_->objectPosition(1), moved1);
  QCOMPARE(editor->projectService_->objectPosition(2), start2);
  QCOMPARE(undo->stack()->index(), undoBefore + 2);

  editor->undo();
  QCoreApplication::processEvents();
  QCOMPARE(editor->projectService_->objectPosition(0), moved0);
  QCOMPARE(editor->projectService_->objectPosition(1), moved1);
  QCOMPARE(editor->projectService_->objectPosition(2), start2);

  // Exercise the shared window, including the default row, not a standalone
  // viewport or direct VM pick. Nonuniform spacing disambiguates all pivots.
  backend_->topbarNewProject();
  backend_->requestSelectTab(backend_->property("tp3DEditor").toInt());
  QTRY_COMPARE(editor->objectCount(), 0);
  auto &project = *editor->projectService_;
  QVERIFY(editor->addPrimitiveToPlate(0));
  // The raw cube starts at the origin. Center its volume on the instance pivot.
  QVERIFY(project.setVolumePosition(0, 0, 0, 0, 0));
  QVERIFY(project.setObjectInstanceCount(0, 3));
  const QVector3D start[] = {{58, 10, -110}, {106, 10, -110}, {172, 10, -110}};
  for (int row = 0; row < 3; ++row)
    QVERIFY(project.setInstancePosition(0, row, start[row].x(), 10, -110));
  editor->rebuildAndNotify();
  editor->clearObjectSelection();
  view->setOrthographicCamera(true);
  view->selectView("top");
  const auto scene = view->currentSceneSnapshot();
  QVERIFY(scene && scene->batches.size() == 3);
  const auto shift = scene->plateShift;
  view->requestFitView(115 + shift.x(), 10 + shift.y(), -110 + shift.z(), 93);
  QTRY_VERIFY(!view->cameraInteracting());
  const auto screen = [&](QVector3D p) {
    p += shift;
    return view->mapToScene(view->projectWorldToScreen(p.x(), p.y(), p.z())).toPoint();
  };
  const auto face = [&](int row) { return screen(start[row] + QVector3D(-5, 10, 5)); };
  for (int row = 0; row < 3; ++row) {
    const auto p = view->mapFromScene(face(row));
    QVERIFY(view->boundingRect().contains(p));
    const auto hit = view->pickSurfaceAt(p.x(), p.y());
    QVERIFY(hit.value("valid").toBool());
    QCOMPARE(hit.value("instanceIndex", -1).toInt(), row);
  }
  const bool native = qEnvironmentVariableIntValue("OWZX_UI_NATIVE_METAL") == 1;
  if (native)
    QCOMPARE(window->rendererInterface()->graphicsApi(), QSGRendererInterface::Metal);
  const QPoint park = screen({104, 20, -142});
  auto shot = [&](const QString &name) {
    QTest::mouseMove(window, park);
    return native ? grabRenderedFrame(window, name + ".png") : QImage{};
  };
  const auto baseline = shot("instances-none");
  QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, face(1));
  QTRY_COMPARE(editor->selectedInstanceIndex(), 1);
  QTRY_COMPARE(view->selectedInstanceIndex(), 1);
  const auto selected = shot("instances-one");
  if (native) {
    for (int row = 0; row < 3; ++row) {
      const auto before = patchColor(baseline, face(row));
      const auto after = patchColor(selected, face(row));
      QVERIFY(before.isValid() && after.isValid());
      QCOMPARE(!samePatch(before, after), row == 1);
    }
  }

  const int undoAtStart = undo->stack()->index();
  const auto press = face(0);
  const auto moveOnBed = [&](int x) {
    sendMove(view->mapFromScene(press + QPoint(x, 0)), Qt::LeftButton, Qt::NoModifier);
  };
  QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, press);
  moveOnBed(3);
  QCOMPARE(editor->selectedInstanceIndex(), 1);
  moveOnBed(9);
  QCOMPARE(editor->selectedInstanceIndex(), 0);
  QCOMPARE(view->selectedInstanceIndex(), 0);
  moveOnBed(18);
  const auto mid = project.instancePosition(0, 0);
  QVERIFY(mid.x() > start[0].x());
  moveOnBed(29);
  QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, press + QPoint(29, 0));
  const auto end = project.instancePosition(0, 0);
  QVERIFY(end.x() > mid.x());
  QCOMPARE(end.y(), start[0].y());
  QCOMPARE(project.instancePosition(0, 1), start[1]);
  QCOMPARE(project.instancePosition(0, 2), start[2]);
  QCOMPARE(undo->stack()->index(), undoAtStart + 1);
  view->forceActiveFocus();
  QTest::keyClick(window, Qt::Key_Z, Qt::ControlModifier);
  QTRY_COMPARE(undo->stack()->index(), undoAtStart);
  for (int row = 0; row < 3; ++row)
    QCOMPARE(project.instancePosition(0, row), start[row]);

  QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, face(0));
  QTRY_COMPARE(editor->selectedInstanceIndex(), 0);
  QTest::mouseClick(window, Qt::LeftButton, Qt::ControlModifier, face(1));
  const QStringList pair{"0:0", "0:1"};
  QTRY_COMPARE(view->selectedInstanceKeys(), pair);
  const auto multi = shot("instances-two");
  if (native) {
    for (int row = 0; row < 3; ++row) {
      QVERIFY(patchColor(multi, face(row)).isValid());
      QCOMPARE(!samePatch(patchColor(baseline, face(row)), patchColor(multi, face(row))), row != 2);
    }
  }
  dragPlusX({0}, 3, 11, {0, 1});
  const auto delta = project.instancePosition(0, 0) - start[0];
  QVERIFY(delta.x() > 0 && std::abs(delta.x() - std::round(delta.x())) < 1e-4f);
  QVERIFY(std::abs(delta.y()) < 1e-4f && std::abs(delta.z()) < 1e-4f);
  QVERIFY((project.instancePosition(0, 1) - start[1] - delta).length() < 1e-4f);
  QCOMPARE(project.instancePosition(0, 2), start[2]);
  QCOMPARE(undo->stack()->index(), undoAtStart + 1);
  editor->undo();
  QTRY_COMPARE(undo->stack()->index(), undoAtStart);
  for (int row = 0; row < 3; ++row)
    QCOMPARE(project.instancePosition(0, row), start[row]);

  QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, face(1));
  QTest::mouseClick(window, Qt::LeftButton, Qt::ControlModifier, face(0));
  QTRY_COMPARE(view->selectedInstanceKeys(), pair);
  QTest::mouseClick(window, Qt::LeftButton, Qt::ControlModifier, face(0));
  QTRY_COMPARE(view->selectedInstanceIndex(), 1);
  QTRY_COMPARE(view->selectedInstanceKeys(), QStringList{"0:1"});
  view->forceActiveFocus();
  QTest::keyClick(window, Qt::Key_Right, Qt::ShiftModifier);
  QTRY_COMPARE(project.instancePosition(0, 1), start[1] + QVector3D(1, 0, 0));
  QCOMPARE(project.instancePosition(0, 0), start[0]);
  QCOMPARE(project.instancePosition(0, 2), start[2]);
  editor->undo();
  QCOMPARE(project.instancePosition(0, 1), start[1]);

  // A foreign normal must never rotate the selected copy or enter history.
  QVERIFY(editor->addPrimitiveToPlate(0));
  QVERIFY(project.setVolumePosition(1, 0, 0, 0, 0));
  QVERIFY(project.setInstancePosition(1, 0, 106, 10, -65));
  editor->rebuildAndNotify();
  view->requestFitView(115 + shift.x(), 10 + shift.y(), -96 + shift.z(), 93);
  QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, face(1));
  QTRY_COMPARE(editor->selectedInstanceIndex(), 1);
  view->forceActiveFocus();
  QTest::keyClick(window, Qt::Key_F);
  QTRY_COMPARE(view->gizmoMode(), int(RhiViewport::GizmoFlatten));
  const int beforeFlatten = undo->stack()->index();
  const auto rot = project.objectInstanceRotation(0, 1);
  const QPoint foreign = screen({101, 20, -60});
  const auto local = view->mapFromScene(foreign);
  QVERIFY(view->pickSurfaceAt(local.x(), local.y()).value("valid").toBool());
  QTest::mouseMove(window, face(1));
  QTRY_VERIFY(!editor->flattenHoverData().isEmpty());
  QTest::mouseMove(window, foreign);
  QTRY_VERIFY(editor->flattenHoverData().isEmpty());
  QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, foreign);
  QCOMPARE(undo->stack()->index(), beforeFlatten);
  QCOMPARE(project.objectInstanceRotation(0, 1), rot);
  QCOMPARE(project.objectInstanceRotation(1, 0), QVector3D());
  QCOMPARE(editor->selectedSourceObjectIndex(), 0);
  QCOMPARE(editor->selectedInstanceIndex(), 1);
  QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, face(1));
  QTRY_COMPARE(undo->stack()->index(), beforeFlatten + 1);
  QVERIFY(project.objectInstanceRotation(0, 1) != rot);
  QCOMPARE(project.objectInstanceRotation(0, 0), QVector3D());
  QCOMPARE(project.objectInstanceRotation(0, 2), QVector3D());
  editor->undo();
  QCOMPARE(project.objectInstanceRotation(0, 1), rot);
}

// Check actual mapped bounds, including the drawer and the clipped toast viewport.
static bool workspaceControlsFit(QQuickWindow *window, std::initializer_list<const char *> names)
{
  const QRectF bounds = window->contentItem()->boundingRect();
  QList<QRectF> occupied;
  for (const auto *name : names) {
    auto *item = namedVisualChild(window->contentItem(), QString::fromLatin1(name));
    if (!item || !item->isVisible())
      return false;
    const auto area = item->mapRectToScene(item->boundingRect());
    if (area.isEmpty() || !bounds.contains(area))
      return false;
    for (const auto &other : occupied)
      if (area.intersects(other))
        return false;
    occupied.append(area);
  }
  return true;
}

void QmlInteractiveUiTests::assemblyUsesDisplayedParts()
{
  dismissInheritedNotifications();
  QmlScriptErrorCapture errors;
  auto *window = loadMainWindow();
  QVERIFY(window);
  auto *editor = qobject_cast<EditorViewModel *>(backend_->editorViewModel());
  auto *config = qobject_cast<ConfigViewModel *>(backend_->configViewModel());
  QVERIFY(editor && config && editor->projectService_);
  const int slotsBefore = config->filamentSlotCount();
  const int oldChoice = backend_->dirtyProjectChoice();
  backend_->setDirtyProjectChoice(2);
  const auto cleanup = qScopeGuard([&] {
    editor->resetExplosionRatio();
    backend_->requestChangeViewMode(0);
    backend_->topbarNewProject();
    config->setExtruderCount(slotsBefore);
    backend_->setDirtyProjectChoice(oldChoice);
    releaseMainWindow(window);
  });
  backend_->topbarNewProject();
  backend_->requestSelectTab(backend_->tp3DEditor());
  config->setExtruderCount(2);
  QVERIFY(editor->addPrimitiveToPlate(0));
  auto &project = *editor->projectService_;
  QVERIFY(project.addVolume(0, 0));
  QVERIFY(project.setVolumePosition(0, 0, -20, 0, 0));
  QVERIFY(project.setVolumePosition(0, 1, 20, 0, 0));
  QVERIFY(project.setInstancePosition(0, 0, 55, 10, -110));
  QVERIFY(project.setAssembleOffset(0, 115, 10, -110));
  editor->rebuildAndNotify();
  editor->selectSourceObject(0);
  QCOMPARE(editor->selectedObjectCount(), 1);
  auto *view = window->findChild<RhiViewport *>();
  QVERIFY(view);
  backend_->requestChangeViewMode(2);
  QTRY_COMPARE(view->canvasType(), int(RhiViewport::CanvasAssembleView));
  QTRY_VERIFY(view->isVisible() && view->width() > 300);
  auto *measure = namedVisualChild(window->contentItem(), "assemblyMeasureButton");
  auto *assembly = namedVisualChild(window->contentItem(), "assemblyToolButton");
  auto *mmu = namedVisualChild(window->contentItem(), "assemblyMmuButton");
  QVERIFY(measure && assembly && mmu);
  QTRY_VERIFY(assembly->isEnabled() && measure->isEnabled() && mmu->isEnabled());
  QVERIFY(clickItemCenter(window, measure));
  QTRY_COMPARE(view->gizmoMode(), int(RhiViewport::GizmoMeasure));
  QVERIFY(clickItemCenter(window, mmu));
  QTRY_COMPARE(view->gizmoMode(), int(RhiViewport::GizmoMmuSegmentation));
  QTRY_COMPARE(editor->activePaintKind(), 2);
  QVERIFY(clickItemCenter(window, mmu));
  QTRY_COMPARE(editor->activePaintKind(), -1);

  auto scene = view->currentSceneSnapshot();
  QVERIFY(scene && scene->batches.size() == 2);
  const auto shift = scene->plateShift;
  view->setOrthographicCamera(true);
  view->selectView("top");
  view->requestFitView(128 + shift.x(), 10 + shift.y(), -110 + shift.z(), 86);
  const auto screen = [&](float x) {
    const auto local = view->projectWorldToScreen(x + shift.x(), 20 + shift.y(), -106 + shift.z());
    return view->mapToScene(local).toPoint();
  };
  const auto hit = [&](float x) {
    const auto p = view->mapFromScene(screen(x));
    return view->pickSurfaceAt(p.x(), p.y());
  };
  QTRY_COMPARE(hit(91).value("volumeIndex", -1).toInt(), 0);
  QCOMPARE(hit(131).value("volumeIndex", -1).toInt(), 1);
  QSignalSpy assemblyState(editor, &EditorViewModel::assemblyMeasureGizmoActiveChanged);
  view->forceActiveFocus();
  QTest::keyClick(window, Qt::Key_Y, Qt::ControlModifier);
  QTRY_COMPARE(view->gizmoMode(), int(RhiViewport::GizmoAssemblyMeasure));
  QCOMPARE(assemblyState.count(), 1);
  QVERIFY(assembly->property("selected").toBool());
  const bool native = qEnvironmentVariableIntValue("OWZX_UI_NATIVE_METAL") == 1;
  if (native)
    QCOMPARE(window->rendererInterface()->graphicsApi(), QSGRendererInterface::Metal);
  const auto before = native ? grabRenderedFrame(window, "assembly-before.png") : QImage{};
  QTest::mouseClick(window, Qt::LeftButton, Qt::ShiftModifier, screen(91));
  QTRY_COMPARE(editor->measureFeatureCount(), 1);
  QTest::mouseClick(window, Qt::LeftButton, Qt::ShiftModifier, screen(131));
  QTRY_COMPARE(editor->measureFeatureCount(), 2);
  QVERIFY(editor->assemblyMeasureGizmoActive());
  QCOMPARE(editor->selectedObjectCount(), 1);
  QVERIFY(!editor->assemblyMeasureDistanceText().isEmpty());
  QVERIFY(std::abs(editor->measureDirectDistance() - 40.f) < 0.8f);
  // The floating info card grows with the measured dimensions and font.
  // Both controls must remain wholly visible above it, including their edges.
  auto *infoCard = namedVisualChild(window->contentItem(), "assemblyInfoBox");
  QVERIFY(infoCard);
  QTRY_VERIFY(infoCard->isVisible() && infoCard->height() > 0);
  for (const auto *name : {"assemblyMeasureHelp", "assemblyMeasureDone"}) {
    auto *button = namedVisualChild(window->contentItem(), QString::fromLatin1(name));
    QVERIFY(button);
    QTRY_VERIFY(button->isVisible() && !button->boundingRect().isEmpty());
    QTRY_VERIFY(button->mapRectToScene(button->boundingRect()).bottom()
                < infoCard->mapRectToScene(infoCard->boundingRect()).top());
  }
  if (native) {
    QTest::mouseMove(window, screen(66));
    const auto after = grabRenderedFrame(window, "assembly-anchors.png");
    for (const auto x : {91.f, 131.f}) {
      QVERIFY(patchColor(before, screen(x)).isValid() && patchColor(after, screen(x)).isValid());
      QVERIFY(!samePatch(patchColor(before, screen(x)), patchColor(after, screen(x))));
    }
  }

  editor->setExplosionRatio(2.f);
  QTRY_VERIFY(!measure->isEnabled() && !assembly->isEnabled() && mmu->isEnabled());
  QVERIFY(!editor->assemblyMeasureGizmoActive());
  QCOMPARE(assemblyState.count(), 2);
  QCOMPARE(editor->measureFeatureCount(), 0);
  QTRY_VERIFY(!assembly->property("selected").toBool());
  QTRY_COMPARE(view->gizmoMode(), int(RhiViewport::GizmoMove));
  QVERIFY(!hit(91).value("valid").toBool());
  QCOMPARE(hit(71).value("volumeIndex", -1).toInt(), 0);
  QCOMPARE(hit(151).value("volumeIndex", -1).toInt(), 1);
  QSignalSpy activated(mmu, SIGNAL(clicked()));
  QVERIFY(clickItemCenter(window, mmu));
  QCOMPARE(activated.count(), 1);
  QTRY_VERIFY(mmu->property("selected").toBool());
  QTRY_COMPARE(view->gizmoMode(), int(RhiViewport::GizmoMmuSegmentation));
  QTRY_COMPARE(editor->activePaintKind(), 2);
  QTest::mouseMove(window, screen(71));
  QTRY_COMPARE(view->paintHoverPoint().w(), 1.f);
  QVERIFY(std::abs(view->paintHoverPoint().x() - 71.f - shift.x()) < 0.8f);
  QTest::mouseMove(window, screen(91));
  QTRY_COMPARE(view->paintHoverPoint().w(), 0.f);
  QVERIFY(clickItemCenter(window, mmu));
  QCOMPARE(activated.count(), 2);
  QTRY_COMPARE(view->gizmoMode(), int(RhiViewport::GizmoMove));
  QTRY_COMPARE(editor->activePaintKind(), -1);
  QCOMPARE(assemblyState.count(), 2);
  QTest::mouseClick(window, Qt::LeftButton, Qt::AltModifier, screen(151));
  QTRY_COMPARE(editor->selectedVolumeIndex(), 1);
  editor->resetExplosionRatio();
  QTRY_VERIFY(measure->isEnabled() && !assembly->isEnabled());
  QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, screen(91));
  QTRY_VERIFY(assembly->isEnabled());
  QCOMPARE(hit(91).value("volumeIndex", -1).toInt(), 0);
  QVERIFY(!hit(71).value("valid").toBool());

  // Re-enter the measure tool at minimum window size. Selection and
  // measurement must survive a layout change without moving either part.
  auto *settings = backend_->settingsViewModel();
  const auto previousAi = settings->property("aiEnabled");
  const auto previousCollapsed = backend_->sidebarCollapsed();
  const auto restoreAi = qScopeGuard([&] {
    settings->setProperty("aiEnabled", previousAi);
    backend_->requestSetSidebarCollapsed(previousCollapsed);
  });
  backend_->requestSetSidebarCollapsed(false);
  QVERIFY(settings->setProperty("aiEnabled", true));
  window->resize(1100, 700);
  QTRY_COMPARE(window->contentItem()->size(), QSizeF(1100, 700));
  QVERIFY(clickItemCenter(window, assembly));
  QTRY_VERIFY(editor->assemblyMeasureGizmoActive());
  QVERIFY(window->setProperty("aiChatOpen", true));
  for (int drawerWidth : {360, 605}) {
    QVERIFY(window->setProperty("aiChatWidth", drawerWidth));
    auto *drawer = namedVisualChild(window->contentItem(), "aiChatPanelLoader");
    QVERIFY(drawer);
    QTRY_COMPARE(drawer->width(), qreal(drawerWidth));
    QTRY_VERIFY(workspaceControlsFit(window, {"assemblyToggleSidebar", "assemblyPlateBadge",
        "assemblyGizmoStrip", "assemblyBottomBar", "assemblyInfoBox", "assemblyMeasurePanel",
        "aiChatPanelLoader"}));
    auto *panel = namedVisualChild(window->contentItem(), "assemblyMeasurePanel");
    QVERIFY(panel);
    auto *doneButton = namedVisualChild(window->contentItem(), "assemblyMeasureDone");
    QVERIFY(doneButton);
    QTRY_VERIFY(panel->boundingRect().contains(doneButton->mapRectToItem(panel, doneButton->boundingRect())));
    QVERIFY(view->width() > 0 && view->height() > 0);
    QVERIFY(editor->assemblyMeasureGizmoActive());
  }
  if (native)
    QVERIFY(!grabRenderedFrame(window, "assembly-measure-ai-max.png").isNull());
  QVERIFY(clickItemCenter(window, namedVisualChild(window->contentItem(), "assemblyMeasureDone")));
  QTRY_VERIFY(!editor->assemblyMeasureGizmoActive());
  editor->setExplosionRatio(2.f);
  QTRY_VERIFY(workspaceControlsFit(window, {"assemblyBottomBar", "assemblyInfoBox",
      "assemblyRatioHint", "aiChatPanelLoader"}));
  QVERIFY(clickItemCenter(window, namedVisualChild(window->contentItem(), "assemblyResetRatio")));
  QTRY_COMPARE(editor->explosionRatio(), 1.f);
  QVERIFY(clickItemCenter(window, namedVisualChild(window->contentItem(), "assemblyToggleSidebar")));
  QTRY_VERIFY(!window->property("aiChatOpen").toBool());
  QVERIFY(!backend_->sidebarCollapsed());
  QVERIFY2(errors.messages().isEmpty(), qPrintable(errors.messages().join(" | ")));
}

void QmlInteractiveUiTests::persistentPaintTracksCopies()
{
  dismissInheritedNotifications();
  QmlScriptErrorCapture errors;
  auto *window = loadMainWindow();
  QVERIFY(window);
  auto *editor = qobject_cast<EditorViewModel *>(backend_->editorViewModel());
  auto *config = qobject_cast<ConfigViewModel *>(backend_->configViewModel());
  QVERIFY(editor && config && editor->projectService_);
  const auto previous = config->slotFilamentColours();
  const int oldChoice = backend_->dirtyProjectChoice();
  backend_->setDirtyProjectChoice(2);
  const auto cleanup = qScopeGuard([&] {
    backend_->topbarNewProject();
    config->setExtruderCount(previous.size());
    for (int i = 0; i < previous.size(); ++i)
      editor->setFilamentColourForSlot(i, previous.at(i));
    backend_->setDirtyProjectChoice(oldChoice);
    releaseMainWindow(window);
  });
  backend_->topbarNewProject();
  backend_->requestSelectTab(backend_->tp3DEditor());
  config->setExtruderCount(2);
  QVERIFY(editor->setFilamentColourForSlot(0, "#d84316"));
  QVERIFY(editor->setFilamentColourForSlot(1, "#1432ed"));
  QVERIFY(editor->addPrimitiveToPlate(0));
  auto &project = *editor->projectService_;
  QVERIFY(project.setVolumePosition(0, 0, 0, 0, 0));
  QCOMPARE(project.addObjectInstance(0), 1);
  QVERIFY(project.setInstancePosition(0, 0, 139, 10, -110));
  QVERIFY(project.setInstancePosition(0, 1, 81, 10, -110));
  editor->rebuildAndNotify();
  editor->selectInstanceBySource(0, 1);
  auto *view = window->findChild<RhiViewport *>();
  QVERIFY(view);
  QTRY_VERIFY(view->isVisible() && view->width() > 300);
  QTRY_COMPARE(view->selectedInstanceIndex(), 1);
  const auto scene = view->currentSceneSnapshot();
  QVERIFY(scene && scene->batches.size() == 2);
  const auto shift = scene->plateShift;
  view->setOrthographicCamera(true);
  view->selectView("top");
  view->requestFitView(110 + shift.x(), 10 + shift.y(), -110 + shift.z(), 80);
  const auto face = [&](float x) {
    const auto p = view->projectWorldToScreen(x - 4 + shift.x(), 20 + shift.y(), -105 + shift.z());
    return view->mapToScene(p).toPoint();
  };
  const bool native = qEnvironmentVariableIntValue("OWZX_UI_NATIVE_METAL") == 1;
  if (native)
    QCOMPARE(window->rendererInterface()->graphicsApi(), QSGRendererInterface::Metal);
  QFile shader(":/rhi_viewport/shaders/paint_instanced.vert.qsb");
  QVERIFY(shader.open(QIODevice::ReadOnly));
  QVERIFY(QShader::fromSerialized(shader.readAll()).isValid());
  const auto before = native ? grabRenderedFrame(window, "copies-unpainted.png") : QImage{};
  editor->setMmuSelectedExtruder(1);
  editor->setMmuPaintTool(1);
  editor->resetPaintClippingPlane();
  view->setGizmoMode(RhiViewport::GizmoMmuSegmentation);
  QTRY_COMPARE(editor->activePaintKind(), 2);
  QTRY_COMPARE(view->activePaintInstanceIndex(), 1);
  QTRY_COMPARE(view->paintState(), 2);
  const auto click = view->mapFromScene(face(81));
  QCOMPARE(view->pickSurfaceAt(click.x(), click.y()).value("instanceIndex", -1).toInt(), 1);
  QSignalSpy bucket(view, &RhiViewport::bucketFillPickRequested);
  QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, face(81));
  QTRY_COMPARE(bucket.size(), 1);
  QTRY_VERIFY(project.hasPaintOnModelVolume(0, 0, PaintKind::Mmu));
  view->forceActiveFocus();
  QTest::keyClick(window, Qt::Key_M);
  QTRY_COMPARE(view->gizmoMode(), int(RhiViewport::GizmoMove));
  QTRY_COMPARE(editor->activePaintKind(), -1);
  editor->clearObjectSelection();
  auto *store = editor->sceneRenderStore();
  // M queues the persistent snapshot. The active brush can already have non-empty
  // ranges, so wait for the queued publication before recording its identity.
  QTRY_VERIFY(!editor->m_paintRefreshPending);
  QTRY_VERIFY(store->paintOverlay() && !store->paintOverlay()->ranges.isEmpty());
  const auto resident = store->paintOverlay();
  QCOMPARE(resident->ranges.size(), 1);
  QCOMPARE(resident->ranges.first().state, 2);
  QCOMPARE(resident->ranges.first().source, 0);
  QCOMPARE(resident->ranges.first().volume, 0);
  QVERIFY(!resident->indices.isEmpty());
  const auto blue = [](const QColor &c) { return c.isValid() && c.blue() > c.red() + 35; };
  QTest::mouseMove(window, face(52));
  const auto painted = native ? grabRenderedFrame(window, "copies-painted.png") : QImage{};
  if (native) {
    for (const float x : {81.f, 139.f}) {
      QVERIFY(!blue(patchColor(before, face(x))));
      QVERIFY(blue(patchColor(painted, face(x))));
    }
  }
  QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, face(81));
  QTRY_COMPARE(editor->selectedInstanceIndex(), 1);
  view->forceActiveFocus();
  for (int i = 0; i < 3; ++i)
    QTest::keyClick(window, Qt::Key_Right);
  QTRY_COMPARE(project.instancePosition(0, 1).x(), 111.f);
  QCOMPARE(project.instancePosition(0, 0).x(), 139.f);
  editor->clearObjectSelection();
  QCoreApplication::processEvents();
  const auto moved = view->currentSceneSnapshot();
  QCOMPARE(moved->batches.at(1).chunk, scene->batches.at(1).chunk);
  QVERIFY(std::abs(moved->batches.at(1).worldBounds.minX
                   - scene->batches.at(1).worldBounds.minX - 30.f) < 1e-4f);
  QCOMPARE(store->paintOverlay(), resident);
  if (native) {
    QTest::mouseMove(window, face(52));
    const auto frame = grabRenderedFrame(window, "copies-moved.png");
    QVERIFY(!blue(patchColor(frame, face(81))));
    QVERIFY(blue(patchColor(frame, face(111))));
    QVERIFY(blue(patchColor(frame, face(139))));
    QVERIFY(samePatch(patchColor(painted, face(139)), patchColor(frame, face(139))));
  }
  QVERIFY2(errors.messages().isEmpty(), qPrintable(errors.messages().join(" | ")));
}

void QmlInteractiveUiTests::previewShellsToggleSharedViewport()
{
  dismissInheritedNotifications();
  QmlScriptErrorCapture errors;
  auto *window = loadMainWindow();
  QVERIFY(window);
  auto *editor = qobject_cast<EditorViewModel *>(backend_->editorViewModel());
  auto *preview = qobject_cast<PreviewViewModel *>(backend_->previewViewModel());
  QVERIFY(editor && preview);
  const auto oldChoice = backend_->dirtyProjectChoice();
  const auto oldShells = preview->showShells();
  backend_->setDirtyProjectChoice(2);
  const auto cleanup = qScopeGuard([&] {
    preview->setShowShells(oldShells);
    backend_->topbarNewProject();
    backend_->setDirtyProjectChoice(oldChoice);
    releaseMainWindow(window);
  });
  backend_->topbarNewProject();
  backend_->requestSelectTab(backend_->tp3DEditor());
  QVERIFY(editor->addPrimitiveToPlate(0));
  QVERIFY(editor->projectService_->setVolumePosition(0, 0, 0, 0, 0));
  QVERIFY(editor->projectService_->setInstancePosition(0, 0, 110, 10, -110));
  editor->rebuildAndNotify();
  auto *view = window->findChild<RhiViewport *>();
  QVERIFY(view);
  const QString path = tempDir_->filePath("preview-shells.gcode");
  QVERIFY(writeTextFile(path, "T0\nG28\n;LAYER:0\n;TYPE:Outer wall\n"
      "G1 X60 Y60 Z0.2 F3000\nG1 X160 Y60 E4 F1800\nG1 X160 Y160 E8\nG1 X60 Y160 E12\n"));
  QVERIFY(preview->loadGCodeForPreview(path));
  preview->setShowShells(false);
  backend_->requestSelectTab(backend_->tpPreview());
  QTRY_COMPARE(view->canvasType(), int(RhiViewport::CanvasPreview));
  QTRY_VERIFY(view->isVisible() && view->currentPreviewSnapshot());
  auto *toggle = namedVisualChild(window->contentItem(), "previewShellsSwitch");
  QVERIFY(toggle);
  // The preview tab becomes visible before Quick has laid out its legend.
  // A visible switch can also be clipped by the analysis ScrollView.
  QSignalSpy frame(window, &QQuickWindow::frameSwapped);
  window->update();
  QTRY_VERIFY(!frame.isEmpty());
  QTRY_VERIFY(toggle->isVisible() && toggle->isEnabled()
              && toggle->width() > 0 && toggle->height() > 0);
  auto *scroll = toggle->parentItem();
  while (scroll && !scroll->property("contentY").isValid())
    scroll = scroll->parentItem();
  QVERIFY(scroll);
  QTRY_VERIFY(scroll->width() > 0 && scroll->height() > 0);
  const auto switchRect = [&] { return toggle->mapRectToItem(scroll, toggle->boundingRect()); };
  for (int tick = 0; tick < 12 && !scroll->boundingRect().contains(switchRect()); ++tick) {
    const auto before = scroll->property("contentY").toReal();
    const int step = switchRect().top() < 0 ? 120 : -120;
    const auto pos = scroll->mapToScene(QPointF(4, scroll->height() / 2)).toPoint();
    QTest::wheelEvent(window, pos, QPoint(0, step));
    QTRY_VERIFY(scroll->property("contentY").toReal() != before);
    QTRY_VERIFY(!scroll->property("moving").toBool());
  }
  QVERIFY(scroll->boundingRect().contains(switchRect()));
  const auto clickable = [&] {
    const auto center = toggle->mapToScene(toggle->boundingRect().center());
    for (auto *parent = toggle->parentItem(); parent; parent = parent->parentItem())
      if (parent->clip() && !parent->contains(parent->mapFromScene(center)))
        return false;
    return window->contentItem()->contains(center);
  };
  QTRY_VERIFY(clickable());
  QCOMPARE(toggle->property("checked").toBool(), false);
  QCOMPARE(view->showShells(), false);
  const auto scene = view->currentSceneSnapshot();
  QVERIFY(scene && scene->batches.size() == 1);
  const auto shift = scene->plateShift;
  view->setOrthographicCamera(true);
  view->selectView("top");
  view->requestFitView(110 + shift.x(), 10 + shift.y(), -110 + shift.z(), 82);
  const auto screen = [&](float x) {
    return view->mapToScene(view->projectWorldToScreen(x + shift.x(), 20 + shift.y(), -106 + shift.z())).toPoint();
  };
  const auto native = qEnvironmentVariableIntValue("OWZX_UI_NATIVE_METAL") == 1;
  if (native)
    QCOMPARE(window->rendererInterface()->graphicsApi(), QSGRendererInterface::Metal);
  const auto off = native ? grabRenderedFrame(window, "shells-off.png") : QImage{};
  QSignalSpy toggled(toggle, SIGNAL(toggled()));
  QVERIFY(toggled.isValid());
  QVERIFY(clickable());
  QVERIFY(clickItemCenter(window, toggle));
  QCOMPARE(toggled.count(), 1);
  QTRY_VERIFY(toggle->property("checked").toBool());
  QTRY_VERIFY(preview->showShells() && view->showShells());
  const auto on = native ? grabRenderedFrame(window, "shells-on.png") : QImage{};
  QVERIFY(clickable());
  QVERIFY(clickItemCenter(window, toggle));
  QCOMPARE(toggled.count(), 2);
  QTRY_VERIFY(!toggle->property("checked").toBool());
  QTRY_VERIFY(!preview->showShells() && !view->showShells());
  if (native) {
    const auto restored = grabRenderedFrame(window, "shells-restored.png");
    const QPoint model = screen(106);
    const QPoint outside = screen(135);
    QVERIFY(patchColor(off, model).isValid() && patchColor(on, model).isValid());
    QVERIFY(!samePatch(patchColor(off, model), patchColor(on, model)));
    QVERIFY(samePatch(patchColor(off, model), patchColor(restored, model)));
    QVERIFY(samePatch(patchColor(off, outside), patchColor(on, outside)));

    // Isolate nozzle visibility on empty bed away from shells and toolpaths.
    view->setMarkerX(135 + shift.x());
    view->setMarkerY(106 - shift.z());
    view->setMarkerZ(20 + shift.y());
    // The translucent throat blends into the dark bed. Zoom in and sample
    // the 5 x 4 mm heater block 0.5 mm inside a corner, clear of the throat.
    const QVector3D tip(view->markerX(), view->markerZ(), -view->markerY());
    view->requestFitView(tip.x(), tip.y(), tip.z(), 16);
    view->setShowMarker(true);
    const auto firstFrame = grabRenderedFrame(window, "nozzle-shown.png");
    const auto project = [&](float dx, float dz) {
      return view->mapToScene(view->projectWorldToScreen(
          tip.x() + dx, tip.y() + 8.4f, tip.z() + dz)) * firstFrame.devicePixelRatio();
    };
    const QRect block = QRectF(project(-2.5f, -2.f), project(2.5f, 2.f)).normalized().toAlignedRect();
    const QPoint corner = (project(2.f, 1.5f) / firstFrame.devicePixelRatio()).toPoint();
    qInfo() << "Projected nozzle block" << block << "sample" << corner;
    QVERIFY(firstFrame.rect().contains(block) && !block.isEmpty());
    const auto shown = patchColor(firstFrame, corner);
    view->setShowMarker(false);
    const auto hidden = patchColor(grabRenderedFrame(window, "nozzle-hidden.png"), corner);
    view->setShowMarker(true);
    const auto lastFrame = grabRenderedFrame(window, "nozzle-restored.png");
    const auto visibleAgain = patchColor(lastFrame, corner);
    QVERIFY(shown.isValid() && hidden.isValid() && visibleAgain.isValid());
    QVERIFY(!samePatch(shown, hidden));
    QVERIFY(samePatch(shown, visibleAgain));
    QCOMPARE(firstFrame.copy(block), lastFrame.copy(block));
  }
  QVERIFY2(errors.messages().isEmpty(), qPrintable(errors.messages().join(" | ")));
}

void QmlInteractiveUiTests::homeRecentCardGuardsAndReopensProject()
{
  QmlScriptErrorCapture errors;
  auto *window = loadMainWindow();
  QVERIFY(window);
  const auto cleanup = qScopeGuard([&] { releaseMainWindow(window); });
  NewProjectSession session(backend_, window);
  QVERIFY(session.valid());
  auto *project = backend_->findChild<ProjectService *>();
  QVERIFY(project);
  window->resize(1440, 900);
  const QString path = session.dir.filePath(QStringLiteral("最近工程 #1.3mf"));
  QSignalSpy saved(backend_, &BackendContext::projectSaveFinished);
  QSignalSpy loaded(project, &ProjectService::loadFinished);
  QVERIFY(session.editor->addPrimitiveToPlate(2, {}, true));
  const int triangles = project->objectTriangleCount(0);
  QVERIFY(triangles > 0);
  // Keep at least two recent cards even when running this test in isolation.
  const QString older = session.dir.filePath(QStringLiteral("older.3mf"));
  QVERIFY(backend_->topbarSaveProjectAs(older));
  QTRY_COMPARE_WITH_TIMEOUT(saved.size(), 1, 30000);
  QVERIFY(saved.takeFirst().first().toBool());
  QVERIFY(backend_->topbarSaveProjectAs(path));
  QTRY_COMPARE_WITH_TIMEOUT(saved.size(), 1, 30000);
  QVERIFY(saved.takeFirst().first().toBool());
  QVERIFY(backend_->topbarNewProject());
  QVERIFY(session.editor->addPrimitiveToPlate(0, {}, true));
  QTRY_VERIFY(session.project->isDirty());
  const auto unsaved = project->projectStateFingerprint();
  const auto cardsLaidOut = [&] {
    auto *first = session.item("homeRecent_0");
    auto *second = session.item("homeRecent_1");
    return first && second && first->isVisible() && second->isVisible()
           && !first->mapRectToScene(first->boundingRect()).intersects(
               second->mapRectToScene(second->boundingRect()));
  };
  backend_->requestSelectTab(backend_->tpHome());
  // The Flow creates all delegates at (0, 0) before its first polish.
  // A visible delegate alone does not establish which card receives a click.
  QTRY_COMPARE(session.project->recentProjects().value(0), path);
  QTRY_COMPARE(session.project->recentProjects().value(1), older);
  QTRY_VERIFY(cardsLaidOut());
  QVERIFY(session.click("homeRecent_0"));
  QTRY_VERIFY(session.visible("projectGuardDialog"));
  QTest::keyClick(window, Qt::Key_Escape);
  QTRY_VERIFY(!session.visible("projectGuardDialog"));
  QCOMPARE(loaded.size(), 0);
  QCOMPARE(project->projectStateFingerprint(), unsaved);
  QVERIFY(session.project->isDirty());
  QVERIFY(backend_->topbarNewProject());
  backend_->requestSelectTab(backend_->tpHome());
  QTRY_VERIFY(cardsLaidOut());
  QVERIFY(session.click("homeRecent_0"));
  QTRY_COMPARE_WITH_TIMEOUT(loaded.size(), 1, 30000);
  QTRY_COMPARE(session.project->currentProjectPath(), path);
  QCOMPARE(project->objectTriangleCount(0), triangles);
  QVERIFY2(errors.messages().isEmpty(), qPrintable(errors.messages().join(" | ")));
}

void QmlInteractiveUiTests::homeQuickActionsRouteToShell()
{
  QTemporaryDir isolated;
  QVERIFY(isolated.isValid());
  const QString profile = QFileInfo(isolated.path()).canonicalFilePath();
  const QString jobs = QDir(profile).filePath(QStringLiteral("jobs"));
  QVERIFY(QDir().mkpath(jobs));
  const auto previousProfile = qgetenv("OWZX_ISOLATED_HOME");
  const auto restoreProfile = qScopeGuard([&] {
    if (previousProfile.isNull())
      qunsetenv("OWZX_ISOLATED_HOME");
    else
      qputenv("OWZX_ISOLATED_HOME", previousProfile);
  });
  qputenv("OWZX_ISOLATED_HOME", profile.toUtf8());
  backend_->topbarNewProject();
  backend_->requestSelectTab(backend_->tpHome());
  auto *window = loadMainWindow();
  QVERIFY(window);
  const auto cleanup = qScopeGuard([&] { releaseMainWindow(window); });
  window->resize(1440, 900);
  auto card = [&](const QString &action) {
    return namedVisualChild(window->contentItem(), QStringLiteral("homeQuick_") + action);
  };
  QTRY_VERIFY(card("open") && card("open")->isVisible());
  QVERIFY(clickItemCenter(window, card("open")));
  QTRY_VERIFY(window->findChild<QObject *>("openProjectFileDialog"));
  auto *dialog = window->findChild<QObject *>("openProjectFileDialog");
  QTRY_VERIFY(dialog->property("visible").toBool());
  QCOMPARE(dialog->property("currentFolder").toUrl(), QUrl::fromLocalFile(jobs));
  QVERIFY(QMetaObject::invokeMethod(dialog, "reject"));
  QTRY_VERIFY(!dialog->property("visible").toBool());
  QVERIFY(clickItemCenter(window, card("calibration")));
  QTRY_COMPARE(backend_->currentPage(), backend_->tpCalibration());
  backend_->requestSelectTab(backend_->tpHome());
  QTRY_VERIFY(card("new") && card("new")->isVisible());
  QVERIFY(clickItemCenter(window, card("new")));
  QTRY_COMPARE(backend_->currentPage(), backend_->tp3DEditor());
  auto addModel = [&] { return namedVisualChild(window->contentItem(), "prepareAddModelButton"); };
  QTRY_VERIFY(addModel() && addModel()->isVisible());
  QVERIFY(clickItemCenter(window, addModel()));
  auto *modelDialog = window->findChild<QObject *>("prepareOpenFileDialog");
  QVERIFY(modelDialog);
  QTRY_VERIFY(modelDialog->property("visible").toBool());
  QCOMPARE(modelDialog->property("currentFolder").toUrl(), QUrl::fromLocalFile(jobs));
  QVERIFY(QMetaObject::invokeMethod(modelDialog, "reject"));
}

void QmlInteractiveUiTests::translatedWorkflowAndAiGuide()
{
  QmlScriptErrorCapture errors;
  auto *settings = backend_->settingsViewModel();
  QVERIFY(settings);
  const auto original = settings->property("languageIndex");
  const auto ai = settings->property("aiEnabled");
  backend_->requestSelectTab(backend_->property("tpHome").toInt());
  auto *window = loadMainWindow();
  QVERIFY(window);
  const auto connection = connect(backend_, &BackendContext::languageChanged,
                                  engine_, &QQmlApplicationEngine::retranslate);
  auto *calibration = qobject_cast<CalibrationViewModel *>(backend_->calibrationViewModel());
  QVERIFY(calibration);
  const int previousMode = calibration->selectedIndex();
  QVERIFY(calibration->selectItemById("input_shaping_freq"));
  const auto previousStart = calibration->calibParam("freq_start_x");
  QVERIFY(calibration->setCalibParam("freq_start_x", 23.0));
  const auto cleanup = qScopeGuard([&] {
    settings->setProperty("aiEnabled", ai);
    settings->setProperty("languageIndex", original);
    calibration->setCalibParam("freq_start_x", previousStart);
    calibration->selectItem(previousMode);
    disconnect(connection);
    releaseMainWindow(window);
  });
  settings->setProperty("aiEnabled", true);
  const auto find = [&](const QString &name) {
    return namedVisualChild(window->contentItem(), name);
  };
  const QStringList prepareLabels{QStringLiteral("准备"), QStringLiteral("Prepare"),
      QStringLiteral("準備"), QStringLiteral("준비"), QStringLiteral("Vorbereiten"),
      QStringLiteral("Préparer")};
  const auto inBounds = [window](QQuickItem *item) {
    if (!item || !item->isVisible() || item->width() <= 0 || item->height() <= 0)
      return false;
    return window->contentItem()->boundingRect().contains(
        item->mapRectToScene(item->boundingRect()));
  };
  QTRY_VERIFY(find(QStringLiteral("homeTipTitle")));
  QCOMPARE(backend_->hintCount(), 38);
  if (backend_->currentHintIndex() < 0)
    backend_->showDailyTip();
  for (int i = backend_->currentHintIndex(); i > 0; --i)
    backend_->prevHint();
  const QStringList titles{"层高", "Layer height", "層の高さ", "레이어 높이", "Schichthöhe", "Hauteur de couche"};
  auto *config = qobject_cast<ConfigViewModel *>(backend_->configViewModel());
  auto *presets = qobject_cast<PresetService *>(backend_->presetService());
  QVERIFY(config && presets);
  auto *options = qobject_cast<ConfigOptionModel *>(config->printOptions());
  QVERIFY(options);
  const int layer = options->indexOfKey("layer_height");
  const int seam = options->indexOfKey("seam_position");
  QVERIFY(layer >= 0 && seam >= 0);
  const auto layerValue = options->optValue(layer);
  const auto seamValue = options->optValue(seam);
  const auto seamKeys = options->optEnumValuesList(seam);
  const int aligned = seamKeys.indexOf("aligned");
  QVERIFY(aligned >= 0);
  const auto nozzle = presets->presetValue(config->currentPrinterPreset(), "nozzle_type");
  const bool brass = nozzle.toStringList().value(0, nozzle.toString()) == "brass";
  // The Japanese setting and the daily tip use different translations.
  const QStringList layerLabels{"层高", "Layer height", "積層ピッチ", "레이어 높이", "Schichthöhe", "Hauteur de couche"};
  const int minimum = options->indexOfKey("mixed_color_min_sublayer_height");
  QVERIFY(minimum >= 0);
  const auto minimumValue = options->optValue(minimum);
  const QStringList minimumLabels{"混色子层最小厚度", "Minimum mixed sublayer thickness",
      "混色サブレイヤーの最小厚さ", "혼색 하위 레이어 최소 두께",
      "Mindestdicke der Farbteilschicht", "Épaisseur minimale des sous-couches de mélange"};
  QSet<QString> minimumTooltips;
  const QStringList alignedLabels{"对齐", "Aligned", "整列", "정렬", "Ausgerichtet", "Alignée"};
  const QStringList brassLabels{"黄铜", "Brass", "真鍮", "황동", "Messing", "Laiton"};
  QSet<QString> suggestions;
  for (int index : {1, 2, 3, 4, 5, 0}) {
    QVERIFY(settings->setProperty("languageIndex", index));
    QCOMPARE(options->index(layer, 0).data(ConfigOptionModel::DisplayLabelRole).toString(), layerLabels[index]);
    const auto minimumIndex = options->index(minimum, 0);
    QCOMPARE(minimumIndex.data(ConfigOptionModel::DisplayLabelRole).toString(), minimumLabels[index]);
    QCOMPARE(options->optValue(minimum), minimumValue);
    const auto tooltip = minimumIndex.data(ConfigOptionModel::TooltipRole).toString();
    QVERIFY(!tooltip.isEmpty());
    QVERIFY(!minimumTooltips.contains(tooltip));
    minimumTooltips.insert(tooltip);
    QVERIFY(options->matchesFilter(layer, layerLabels[index].toLower(), true));
    QCOMPARE(options->index(seam, 0).data(ConfigOptionModel::EnumLabelsRole).toStringList().value(aligned),
             alignedLabels[index]);
    QCOMPARE(options->optEnumValuesList(seam), seamKeys);
    QCOMPARE(options->optValue(layer), layerValue);
    QCOMPARE(options->optValue(seam), seamValue);
    if (brass)
      QCOMPARE(config->nozzleTypeLabel(), brassLabels[index]);
    QCOMPARE(calibration->selectedTitle(), QCoreApplication::translate("CalibrationService", "Input Shaping Frequency"));
    QCOMPARE(calibration->paramFieldLabel(0), QCoreApplication::translate("CalibrationService", "Test model"));
    QCOMPARE(calibration->testModelLabels().value(0), QCoreApplication::translate("CalibrationService", "Ringing Tower"));
    QCOMPARE(calibration->calibParam("freq_start_x").toDouble(), 23.0);
    if (index == 0)
      QCOMPARE(calibration->paramFieldLabel(0), QStringLiteral("测试模型"));
    QCOMPARE(backend_->currentHintIndex(), 0);
    QTRY_COMPARE(find(QStringLiteral("homeTipTitle"))->property("text").toString(), titles[index]);
    for (const QSize size : {QSize(1100, 700), QSize(1440, 900)}) {
      window->resize(size);
      QTRY_COMPARE(window->size(), size);
      QCoreApplication::processEvents();
      for (auto *page : {"tpHome", "tp3DEditor", "tpPreview", "tpDevice", "tpPreferences"}) {
        auto *tab = find(QStringLiteral("workflowTab%1").arg(backend_->property(page).toInt()));
        QTRY_VERIFY2(inBounds(tab), page);
        const auto *accessible = QAccessible::queryAccessibleInterface(tab);
        QVERIFY(accessible);
        const auto label = accessible->text(QAccessible::Name);
        QVERIFY(!label.trimmed().isEmpty());
        if (qstrcmp(page, "tp3DEditor") == 0)
          QCOMPARE(label, prepareLabels[index]);
        auto *textItem = tab->findChild<QQuickItem *>(QStringLiteral("workflowLabel"));
        QVERIFY(textItem);
        QCOMPARE(textItem->property("text").toString(), label);
        QTRY_VERIFY2(textItem->implicitWidth() <= tab->width(), qPrintable(label));
      }
      auto *toggle = find(QStringLiteral("topbarAiToggle"));
      QVERIFY(inBounds(toggle));
      QVERIFY(clickItemCenter(window, toggle));
      QTRY_VERIFY(inBounds(find(QStringLiteral("aiOpenPreferencesButton"))));
      auto *brand = find(QStringLiteral("homeBrandIcon"));
      QVERIFY(brand);
      QTRY_VERIFY(brand->property("paintedWidth").toReal() > 0);
      QTRY_COMPARE(brand->property("paintedWidth").toReal(), brand->property("paintedHeight").toReal());
      auto *drawer = find(QStringLiteral("aiChatPanelLoader"));
      QVERIFY(drawer);
      const auto homeClearOfDrawer = [&] {
        const QRectF chat = drawer->mapRectToScene(drawer->boundingRect());
        if (!drawer->isVisible() || chat.isEmpty())
          return false;
        for (const auto &action : {QStringLiteral("open"), QStringLiteral("new"), QStringLiteral("calibration")}) {
          auto *card = find(QStringLiteral("homeQuick_") + action);
          if (!card || !card->isVisible() || card->width() <= 0 || card->height() <= 0)
            return false;
          const auto rect = card->mapRectToScene(card->boundingRect());
          if (rect.left() < 0 || rect.right() > chat.left())
            return false;
        }
        return true;
      };
      QTRY_VERIFY(homeClearOfDrawer());
      const auto previousWidth = window->property("aiChatWidth");
      QVERIFY(window->setProperty("aiChatWidth", 780.0));
      QTRY_VERIFY(drawer->width() > 360);
      QTRY_VERIFY(homeClearOfDrawer());
      QVERIFY(window->setProperty("aiChatWidth", previousWidth));
      QTRY_COMPARE(drawer->width(), 360.0);
      QTRY_VERIFY(homeClearOfDrawer());
      QTRY_VERIFY(find(QStringLiteral("aiSuggestion0")));
      const auto prompt = find(QStringLiteral("aiSuggestion0"))->property("text").toString();
      QVERIFY(!prompt.isEmpty());
      suggestions.insert(prompt);
      if (!shotsDir_.isEmpty() && size.width() == 1440)
        grabRenderedFrame(window, QStringLiteral("localized-%1.png").arg(index));
      auto *button = find(QStringLiteral("aiOpenPreferencesButton"));
      const auto text = button->property("text").toString();
      QVERIFY(!text.trimmed().isEmpty());
      QCOMPARE(text == QStringLiteral("打开 AI 助手设置"), index == 0);
      QVERIFY2(button->width() >= button->implicitWidth() - 1, qPrintable(text));
      auto *closeButton = find(QStringLiteral("aiChatCloseButton"));
      QVERIFY(closeButton);
      const auto bounds = closeButton->mapRectToScene(closeButton->boundingRect());
      QVERIFY2(inBounds(closeButton), qPrintable(QStringLiteral("%1, %2x%3: close button x %4..%5")
          .arg(index).arg(size.width()).arg(size.height()).arg(bounds.left()).arg(bounds.right())));
      QVERIFY2(closeButton->width() >= closeButton->implicitWidth() - 1, qPrintable(text));
      QVERIFY(clickItemCenter(window, closeButton));
      QTRY_VERIFY(!inBounds(find(QStringLiteral("aiOpenPreferencesButton"))));
    }
  }
  QCOMPARE(suggestions.size(), 6);
  auto *bar = find(QStringLiteral("topbarAiToggle"));
  while (bar && bar->metaObject()->indexOfSignal("dailyTipRequested()") < 0)
    bar = bar->parentItem();
  QVERIFY(bar && QMetaObject::invokeMethod(bar, "dailyTipRequested"));
  QTRY_VERIFY(inBounds(find(QStringLiteral("helpTipText"))));
  backend_->prevHint();
  QTRY_COMPARE(find(QStringLiteral("helpTipText"))->property("text").toString(),
               backend_->currentHintText().replace("\n", "<br>"));
  QVERIFY2(errors.messages().isEmpty(), qPrintable(errors.messages().join(QStringLiteral(" | "))));
}

void QmlInteractiveUiTests::translatedHintKeepsNotificationIdentity()
{
  // Start with a free notification stack so the hint is visible, not queued.
  dismissInheritedNotifications();
  auto *settings = backend_->settingsViewModel();
  const auto language = settings->property("languageIndex");
  const bool enabled = backend_->hintsEnabled();
  const auto cleanup = qScopeGuard([&] {
    backend_->setHintsEnabled(enabled);
    settings->setProperty("languageIndex", language);
  });
  settings->setProperty("languageIndex", 0);
  backend_->setHintsEnabled(true);
  backend_->postHint();
  const auto findBy = [](const QVariantList &entries, const QString &key, int value) {
    for (const auto &entry : entries)
      if (entry.toMap().value(key).toInt() == value)
        return entry.toMap();
    return QVariantMap{};
  };
  const int hint = findBy(backend_->notificationStack(), "type", NotiTypeDidYouKnowHint).value("id", -1).toInt();
  QVERIFY(hint >= 0);
  backend_->postError("test error", NotiError);
  backend_->showDailyTip();
  QCOMPARE(backend_->lastErrorMessage(), QStringLiteral("test error"));
  QCOMPARE(findBy(backend_->notificationStack(), "id", hint).value("message").toString(), backend_->currentHintText());
  const auto archived = backend_->currentHintText();
  backend_->dismissNotificationById(hint);
  backend_->dismissNotification();
  const int unread = backend_->unreadHistoryCount();
  backend_->prevHint();
  settings->setProperty("languageIndex", 1);
  const auto translated = findBy(backend_->notificationHistory(), "id", hint).value("message").toString();
  QCOMPARE(translated, QCoreApplication::translate("DailyTips", archived.toUtf8().constData()));
  QVERIFY(translated != archived && translated != backend_->currentHintText());
  QCOMPARE(backend_->unreadHistoryCount(), unread);
  backend_->removeHistoryById(hint);
}

// A dense set of curved perimeters and a flat raster stress different
// aliasing patterns. The opt-in replay uses the same read-only preview path.
void QmlInteractiveUiTests::previewDensePathsAcrossScales()
{
  auto *window = loadMainWindow();
  QVERIFY(window);
  const auto cleanup = qScopeGuard([&] { releaseMainWindow(window); });
  backend_->setDirtyProjectChoice(2);
  QVERIFY(backend_->topbarNewProject());
  auto *preview = qobject_cast<PreviewViewModel *>(backend_->previewViewModel());
  auto *view = window->findChild<RhiViewport *>();
  QVERIFY(preview && view);
  const bool native = qEnvironmentVariableIntValue("OWZX_UI_NATIVE_METAL") == 1;
  if (native)
    QCOMPARE(window->rendererInterface()->graphicsApi(), QSGRendererInterface::Metal);
  const QString replay = QCoreApplication::arguments().contains("previewDensePathsAcrossScales")
      ? qEnvironmentVariable("OWZX_PREVIEW_REPLAY_GCODE") : QString();
  QString path = replay;
  if (path.isEmpty()) {
    path = tempDir_->filePath("dense-perimeters.gcode");
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QTextStream out(&file);
    out << "G90\nM83\nT0\n";
    for (int layer = 1; layer <= 96; ++layer) {
      const double z = layer * .2;
      out << ";LAYER_CHANGE\n;Z:" << z << "\n;HEIGHT:0.2\n;WIDTH:0.42\nG1 Z" << z
          << " F2400\n;TYPE:Outer wall\n";
      for (int i = 0; i <= 180; ++i) {
        const double a = i * 6.283185307179586 / 180, r = 32. - layer * .21;
        out << "G1 X" << 80. + r * std::cos(a) << " Y" << 110. + r * std::sin(a)
            << (i ? " E0.03\n" : "\n");
      }
      out << ";TYPE:Top surface\nG1 X130 Y80\n";
      for (int j = 0; j < 150; ++j)
        out << "G1 Y" << 80. + j * .4 << "\nG1 X" << (j % 2 ? 130 : 170) << " E1.3\n";
    }
    out.flush();
    QVERIFY(file.flush());
  }
  QSignalSpy presented(view, &RhiViewport::previewToolpathFramePresented);
  QVERIFY(backend_->openExternalGcode(path));
  QTRY_VERIFY_WITH_TIMEOUT(preview->previewReady() && view->currentPreviewSnapshot()
      && view->currentPreviewSnapshot()->package, 60000);
  QTRY_VERIFY(view->isVisible() && view->width() > 1 && view->height() > 1);
  if (native) QTRY_VERIFY_WITH_TIMEOUT(!presented.isEmpty(), 30000);
  QVERIFY(preview->externalGcodeReadOnly());
  const int layers = preview->layerCount();
  if (replay.isEmpty()) QCOMPARE(layers, 96);
  QVERIFY(layers > 1);
  const auto initial = view->currentPreviewSnapshot();
  const auto moves = preview->moveCountOfKind(PreviewViewModel::KindExtrude);
  qInfo() << "dense toolpath layers" << layers << "extrusions" << moves;
  QVERIFY(moves > 0);
  dismissInheritedNotifications();
  auto capture = [&](const QString &name) {
    if (native) {
      QSignalSpy swapped(window, &QQuickWindow::frameSwapped);
      view->update();
      QTRY_VERIFY_WITH_TIMEOUT(!swapped.isEmpty(), 10000);
      if (!shotsDir_.isEmpty()) {
        pumpWindow(window);
        QVERIFY(window->grabWindow().save(QDir(shotsDir_).filePath(name + ".png")));
      }
    }
    QCOMPARE(view->currentPreviewSnapshot()->package, initial->package);
    QCOMPARE(preview->moveCountOfKind(PreviewViewModel::KindExtrude), moves);
  };
  capture("overview");
  view->requestZoom(-3.f);
  capture("far");
  view->requestZoom(5.f);
  capture("near");
  preview->setLayerRange(0, layers / 2);
  QTRY_COMPARE(view->layerMax(), layers / 2);
  capture("partial");
  preview->setLayerRange(0, layers - 1);
  QTRY_COMPARE(view->layerMax(), layers - 1);
  view->selectView(QStringLiteral("top"));
  capture("top");
  // Isolate changes in adjacent role colours from the lighting of the
  // same geometry. Then zoom until individual rounded beads are visible.
  preview->setViewModeIndex(PreviewViewModel::VT_Filament);
  QTRY_COMPARE(preview->viewModeIndex(), int(PreviewViewModel::VT_Filament));
  capture("filament");
  preview->setViewModeIndex(PreviewViewModel::VT_LineType);
  for (int i = 0; i < 4; ++i)
    view->requestZoom(5.f);
  capture("detail");
}

void QmlInteractiveUiTests::previewNinePlatePressure()
{
  QmlScriptErrorCapture errors;
  auto *window = loadMainWindow();
  QVERIFY(window);
  const auto cleanup = qScopeGuard([&] { releaseMainWindow(window); });
  auto *editor = qobject_cast<EditorViewModel *>(backend_->editorViewModel());
  auto *slice = qobject_cast<SliceService *>(backend_->sliceService());
  auto *preview = qobject_cast<PreviewViewModel *>(backend_->previewViewModel());
  auto *store = qobject_cast<OWzx::SceneRenderStore *>(backend_->sceneRenderStore());
  QVERIFY(editor && editor->projectService_ && slice && preview && store);
  auto *project = editor->projectService_;
  QVERIFY(backend_->topbarNewProject());
  backend_->requestSelectTab(backend_->property("tp3DEditor").toInt());
  QTRY_COMPARE(editor->plateCount(), 1);
  auto *view = window->findChild<RhiViewport *>();
  QVERIFY(view);
  const bool native = qEnvironmentVariableIntValue("OWZX_UI_NATIVE_METAL") == 1;
  if (native)
    QCOMPARE(window->rendererInterface()->graphicsApi(), QSGRendererInterface::Metal);
  for (int i = 1; i < 9; ++i)
    QVERIFY(editor->addPlate());
  for (int i = 0; i < 9; ++i) {
    if (editor->currentPlateIndex() != i)
      QVERIFY(editor->setCurrentPlateIndex(i));
    QVERIFY(editor->addPrimitiveToPlate(0));
  }

  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QByteArray prefix("G90\nM83\nT0\n;LAYER_CHANGE\n;Z:0.2\n;HEIGHT:0.2\n;WIDTH:0.4\n"
                          "G1 X10 Y10 Z0.2 F1200\n;TYPE:Inner wall\n");
  const QByteArray pair("G1 X20 E0.3\nG1 X10 E0.3\n");
  const auto fixture = [&](int id, int pairs) {
    QFile f(dir.filePath(QStringLiteral("preview-%1.gcode").arg(id)));
    if (!f.open(QIODevice::WriteOnly) || f.write(prefix) != prefix.size())
      return QString();
    while (pairs > 0) {
      const auto batch = pair.repeated(qMin(pairs, 4096));
      if (f.write(batch) != batch.size())
        return QString();
      pairs -= 4096;
    }
    return f.flush() ? f.fileName() : QString();
  };
  for (int i = 0; i < 9; ++i) {
    QVERIFY(editor->setCurrentPlateIndex(i));
    QVERIFY(slice->loadGCodeFromPrevious(fixture(i, 512 + i)));
    QTRY_VERIFY_WITH_TIMEOUT(!slice->slicing(), 30000);
    QVERIFY2(slice->hasPlateResult(i), qPrintable(slice->statusLabel()));
    QTRY_VERIFY_WITH_TIMEOUT(preview->gcodeLineCount() > 0, 30000);
  }
  backend_->requestSelectTab(backend_->property("tpPreview").toInt());
  QTRY_COMPARE(view->canvasType(), int(RhiViewport::CanvasPreview));
  QTRY_VERIFY(view->isVisible() && view->width() > 1 && view->height() > 1);
  QCOMPARE(slice->previewCacheEntryCount(), 8);

  // Use owner-thread timestamps, not the polling interval of QTRY_*.
  const auto measure = [&](int plate, const QString &external) {
    const int key = plate < 0 ? -1 : project->platePrintIndex(plate);
    const quint64 id = plate < 0 ? 0 : slice->plateResultId(plate);
    const auto parses = preview->gcodeTextParseCount();
    QElapsedTimer clock;
    qint64 readyUs = -1, drawUs = -1, lastUs = 0, gapUs = 0;
    QTimer beat;
    beat.setTimerType(Qt::PreciseTimer);
    const auto sample = [&] {
      const auto now = clock.nsecsElapsed() / 1000;
      gapUs = qMax(gapUs, now - lastUs);
      lastUs = now;
    };
    connect(&beat, &QTimer::timeout, &beat, sample);
    connect(store, &OWzx::SceneRenderStore::previewSnapshotChanged, &beat, [&] {
      const auto snap = store->previewSnapshot();
      if (readyUs < 0 && snap && snap->package && snap->package->plateResultKey == key
          && snap->package->resultId == id) {
        readyUs = clock.nsecsElapsed() / 1000;
        if (!native) {
          sample();
          beat.stop();
        }
      }
    });
    connect(view, &RhiViewport::previewToolpathFramePresented, &beat,
            [&](quint64 scene, int drawnKey, quint64 drawnId) {
      if (drawUs < 0 && readyUs >= 0 && scene == quint64(view->sceneGeneration())
          && drawnKey == key && drawnId == id) {
        drawUs = clock.nsecsElapsed() / 1000;
        sample();
        beat.stop();
      }
    });
    clock.start();
    beat.start(5);
    if (plate >= 0)
      QVERIFY(editor->setCurrentPlateIndex(plate));
    else
      QVERIFY(backend_->openExternalGcode(external));
    const auto dispatchUs = clock.nsecsElapsed() / 1000;
    QCOMPARE(readyUs, qint64(-1));
    QTRY_VERIFY_WITH_TIMEOUT(readyUs >= 0, 120000);
    QVERIFY(preview->previewReady());
    QCOMPARE(preview->gcodeTextParseCount(), parses + 1);
    QTRY_VERIFY(view->currentPreviewSnapshot() && store->previewSnapshot()
                && view->currentPreviewSnapshot()->package
                && view->currentPreviewSnapshot()->package == store->previewSnapshot()->package);
    const auto package = view->currentPreviewSnapshot()->package;
    QCOMPARE(package->plateResultKey, key);
    QCOMPARE(package->resultId, id);
    if (native)
      QTRY_VERIFY_WITH_TIMEOUT(drawUs >= readyUs, 120000);
    qInfo() << "preview-pressure" << "key" << key << "result" << id
            << "dispatch_us" << dispatchUs << "snapshot_us" << readyUs
            << "toolpath_draw_us" << drawUs << "max_heartbeat_gap_us" << gapUs
            << "cache_bytes" << slice->previewCacheMemoryBytes()
            << "package_bytes" << package->estimatedMemoryBytes();
  };
  for (int i = 0; i < 9; ++i) {
    measure(i, {});
    if (QTest::currentTestFailed())
      return;
    QCOMPARE(slice->previewCacheEntryCount(), 8);
  }
  if (!native) {
    auto *alert = namedVisualChild(window->contentItem(), QStringLiteral("previewTargetError"));
    QVERIFY(alert && !alert->isVisible());
    const auto scene = view->sceneGeneration();
    const auto geometry = view->currentPreviewSnapshot()->geometryRevision;
    view->reportPreviewTarget(scene, geometry, true);
    QTRY_VERIFY(alert->isVisible() && alert->width() > 0 && alert->height() > 0);
    QVERIFY(!alert->property("text").toString().isEmpty());
    view->reportPreviewTarget(scene, geometry, false);
    QTRY_VERIFY(!alert->isVisible());
  }
  const int moves = qMax(8192, qEnvironmentVariableIntValue("OWZX_PREVIEW_STRESS_MOVES"));
  QSignalSpy transitions(backend_, &BackendContext::tabSelectRequested);
  const bool layered = native && moves == 3'000'000;
  const bool speedScrub = layered && qEnvironmentVariableIntValue("OWZX_PREVIEW_SPEED_SCRUB") == 1;
  QString external;
  if (layered) {
    // Alternate two raster directions. Reusing a single pair of overlapping
    // moves misses the MSAA edge artifacts that occur on dense layers.
    QByteArray raster[2];
    for (int row = 0; row < 100; ++row) {
      for (int step = 1; step <= 100; ++step) {
        const auto x = QByteArray::number(20 + (row % 2 ? 100 - step : step) * 1.8, 'f', 1);
        const auto y = QByteArray::number(20 + row * 1.8, 'f', 1);
        const QByteArray tail = speedScrub && row == 0 && step == 1 ? " E0.06 F1200\n" : " E0.06\n";
        raster[0] += "G1 X" + x + " Y" + y + tail;
        raster[1] += "G1 X" + y + " Y" + x + tail;
      }
    }
    external = dir.filePath(QStringLiteral("layered.gcode"));
    QFile file(external);
    QVERIFY(file.open(QIODevice::WriteOnly));
    const QByteArray start("G90\nM83\nT0\n");
    QCOMPARE(file.write(start), start.size());
    for (int layer = 0; layer < 300; ++layer) {
      const auto z = QByteArray::number((layer + 1) * 0.2, 'f', 2);
      const QByteArray header = ";LAYER_CHANGE\n;Z:" + z + "\n;HEIGHT:0.2\n;WIDTH:0.4\nG1 X20 Y20 Z"
                              + z + (speedScrub ? " F3000\n" : " F1200\n") + ";TYPE:Inner wall\n";
      QCOMPARE(file.write(header), header.size());
      QCOMPARE(file.write(raster[layer % 2]), raster[layer % 2].size());
    }
    QVERIFY(file.flush());
  } else {
    external = fixture(9, moves / 2);
  }
  measure(-1, external);
  for (const auto &change : transitions)
    QVERIFY(change.first().toInt() != backend_->tp3DEditor());
  if (QTest::currentTestFailed())
    return;
  QVERIFY(preview->externalGcodeReadOnly());
  QCOMPARE(preview->moveCountOfKind(PreviewViewModel::KindExtrude), 2 * (moves / 2));
  QCOMPARE(slice->previewCacheMemoryBytes(), size_t(0));
  if (layered) {
    dismissInheritedNotifications();
    QCOMPARE(preview->layerCount(), 300);
    QCOMPARE(view->sampleCount(), 4);
    const auto original = view->currentPreviewSnapshot();
    const auto a = view->projectWorldToScreen(20, 0, -20);
    const auto b = view->projectWorldToScreen(190, 20, -120);
    QImage previous, full, partial;
    int step = 0;
    for (int layers : {300, 1, 50, 83, 100, 125, 150, 175, 200, 225, 250, 275, 299, 300, 83, 300}) {
      if (++step > 1)
        preview->setLayerRange(0, layers - 1);
      QTRY_COMPARE(preview->currentLayerMax(), layers - 1);
      QTRY_COMPARE(view->layerMax(), layers - 1);
      const bool revisit = layers == 83 || layers == 300;
      for (int pass = 0; pass < (revisit ? 3 : 2); ++pass) {
        if (pass != 1) {
          QSignalSpy draw(window, &QQuickWindow::frameSwapped);
          view->update();
          QTRY_VERIFY_WITH_TIMEOUT(!draw.isEmpty(), 10000);
        }
        const auto frame = window->grabWindow();
        QVERIFY(!frame.isNull());
        const auto snapshot = view->currentPreviewSnapshot();
        QVERIFY(snapshot && snapshot->package == original->package);
        QCOMPARE(snapshot->geometryRevision, original->geometryRevision);
        QCOMPARE(view->projectWorldToScreen(20, 0, -20), a);
        QCOMPARE(view->projectWorldToScreen(190, 20, -120), b);
        const QRect roi(520, 240, 560, 430);
        QVERIFY(frame.rect().contains(roi));
        const auto image = frame.copy(roi);
        if (!shotsDir_.isEmpty())
          QVERIFY(image.save(QDir(shotsDir_).filePath(QStringLiteral("layer-%1-%2.png").arg(step).arg(pass))));
        if (pass == 0) {
          QVERIFY(image != previous);
          if (revisit) {
            auto &reference = layers == 300 ? full : partial;
            if (!reference.isNull())
              QCOMPARE(image, reference);
            reference = image;
          }
          previous = image;
        } else {
          QCOMPARE(image, previous);
        }
      }
    }
  }
  // Keep swap timestamps separate from input delivery. Neither is a display timestamp.
  const auto measureInteraction = [&](bool isPreview) {
    QElapsedTimer clock;
    clock.start();
    const auto exercise = [&](const QString &name) {
      const bool layer = name == "layer";
      const bool wheel = name == "zoom";
      const auto rect = view->previewCameraFrame();
      const auto center = isPreview && rect.isValid() ? rect.center() : QPointF(wheel ? .5 : .26, wheel ? .5 : .28);
      QPoint anchor = view->mapToScene({center.x() * view->width(), center.y() * view->height()}).toPoint();
      int span = 0;
      if (layer) {
        auto *slider = namedVisualChild(window->contentItem(), "previewLayerRangeSlider");
        auto *upper = namedVisualChild(window->contentItem(), "upperHandleHoverProxy");
        QVERIFY(slider && slider->isVisible() && upper && upper->height() > 0);
        anchor = upper->mapToScene(upper->boundingRect().center()).toPoint();
        span = int((slider->height() - upper->height()) * .82);
        QVERIFY(span > 30);
      }
      QVERIFY(QRect(QPoint(), window->size()).contains(anchor));
      if (!wheel)
        QTest::mousePress(window, Qt::LeftButton, {}, anchor);
      QPoint point = anchor;
      std::vector<double> events;
      events.reserve(1024);
      std::vector<std::pair<double, int>> layerSamples;
      if (layer)
        layerSamples.reserve(1024);
      const auto eye = view->cameraEye();
      const auto projected = view->projectWorldToScreen(20, 0, -20);
      const int high = preview->currentLayerMax();
      bool changed = false;
      struct Samples {
        QMutex lock;
        QVector<qint64> times;
        QElapsedTimer clock;
      };
      auto swaps = std::make_shared<Samples>();
      swaps->clock.start();
      const auto countSwap = connect(window, &QQuickWindow::frameSwapped, window,
                                     [swaps] {
        QMutexLocker guard(&swaps->lock);
        swaps->times.append(swaps->clock.nsecsElapsed());
      }, Qt::DirectConnection);
      const double begin = clock.nsecsElapsed() * 1e-9;
      QEventLoop loop;
      QTimer timer;
      timer.setTimerType(Qt::PreciseTimer);
      connect(&timer, &QTimer::timeout, &loop, [&] {
        const auto t = clock.nsecsElapsed() * 1e-9;
        if (t - begin >= 6.0) {
          timer.stop();
          loop.quit();
          return;
        }
        events.push_back(t);
        const double phase = (t - begin) * 2.5;
        if (wheel) {
          QTest::wheelEvent(window, anchor, QPoint(0, (events.size() / 20) % 2 ? -24 : 24));
          changed |= projected != view->projectWorldToScreen(20, 0, -20);
        } else {
          point = anchor + (layer ? QPoint(0, qRound(span * .5 * (1 - std::cos(phase))))
                                 : QPoint(qRound(100 * std::sin(phase)), qRound(35 * std::sin(2 * phase))));
          QTest::mouseMove(window, point);
          if (layer)
            layerSamples.emplace_back(t, preview->currentLayerMax());
          changed |= layer ? preview->currentLayerMax() < high : view->cameraEye() != eye;
        }
      });
      timer.start(8);
      loop.exec();
      const auto end = clock.nsecsElapsed() * 1e-9;
      disconnect(countSwap);
      {
        QMutexLocker guard(&swaps->lock);
        QVERIFY(swaps->times.size() > 1);
        for (auto ns : swaps->times)
          qInfo("PreviewInteraction swap %s %.9f", qPrintable(name), ns * 1e-9);
      }
      if (!wheel)
        QTest::mouseRelease(window, Qt::LeftButton, {}, point);
      qInfo("PreviewInteraction phase %s %.9f %.9f %zu %d", qPrintable(name), begin, end, events.size(), int(changed));
      for (auto t : events)
        qInfo("PreviewInteraction event %s %.9f", qPrintable(name), t);
      for (auto [t, layerMax] : layerSamples)
        qInfo("PreviewInteraction layer-state %.9f %d", t, layerMax);

      QVERIFY(changed);
    };
    exercise("orbit");
    if (QTest::currentTestFailed()) return;
    exercise("zoom");
    if (QTest::currentTestFailed()) return;
    if (isPreview)
      exercise("layer");
  };
  if (layered && qEnvironmentVariableIntValue("OWZX_PREVIEW_INTERACTION") == 1)
    measureInteraction(true);
  if (speedScrub) {
    preview->setTopLayerOnly(true);
    preview->setViewModeIndex(PreviewViewModel::VT_Speed);
    preview->setShowTravelMoves(true);
    const auto initial = store->previewSnapshot();
    QVERIFY(initial && initial->viewState.showTravelMoves);
    QCOMPARE(initial->viewState.minValue, 20.f);
    QCOMPARE(initial->viewState.maxValue, 50.f);
    // Measure the synchronous ViewModel cost separately from GPU execution.
    // Repeated layer changes must preserve the print-wide speed range.
    for (int i = 0; i < 30; ++i) {
      const int top = 200 + i % 2;
      QElapsedTimer timer;
      timer.start();
      preview->setLayerRange(0, top);
      const auto ns = timer.nsecsElapsed();
      const auto after = store->previewSnapshot();
      QVERIFY(after);
      QCOMPARE(after->viewState.currentTopLayer, top);
      QCOMPARE(after->geometryRevision, initial->geometryRevision);
      QCOMPARE(after->viewState.minValue, initial->viewState.minValue);
      QCOMPARE(after->viewState.maxValue, initial->viewState.maxValue);
      qInfo("PreviewSpeedScrub %lld ns", ns);
    }
    preview->setShowTravelMoves(false);
    QCOMPARE(store->previewSnapshot()->viewState.maxValue, 20.f);
    preview->setShowTravelMoves(true);
    QCOMPARE(store->previewSnapshot()->viewState.maxValue, 50.f);
    preview->setLayerRange(0, 299);
    measureInteraction(true);
  }
  const std::weak_ptr<const OWzx::PreviewRenderPackage> closed = store->previewSnapshot()->package;
  QVERIFY(backend_->topbarNewProject());
  QVERIFY(!preview->previewReady());
  QTRY_VERIFY_WITH_TIMEOUT(closed.expired(), 30000);
  const auto meshPath = qEnvironmentVariable("OWZX_INTERACTION_MESH");
  if (native && !meshPath.isEmpty() && !QTest::currentTestFailed()) {
    backend_->requestSelectTab(backend_->property("tp3DEditor").toInt());
    QVERIFY(editor->loadFile(meshPath));
    QTRY_COMPARE_WITH_TIMEOUT(editor->modelCount(), 1, 60000);
    QTRY_COMPARE(view->canvasType(), int(RhiViewport::CanvasView3D));
    QSignalSpy swapped(window, &QQuickWindow::frameSwapped);
    view->update();
    QTRY_VERIFY_WITH_TIMEOUT(!swapped.isEmpty(), 10000);
    measureInteraction(false);
  }
  QVERIFY2(errors.messages().isEmpty(), qPrintable(errors.messages().join('\n')));
}

void QmlInteractiveUiTests::previewPlateSwitchRendersActiveResult()
{
  QmlScriptErrorCapture errors;
  auto *window = loadMainWindow();
  QVERIFY(window);
  const auto cleanup = qScopeGuard([&] { releaseMainWindow(window); });
  auto *editor = qobject_cast<EditorViewModel *>(backend_->editorViewModel());
  auto *slice = qobject_cast<SliceService *>(backend_->sliceService());
  auto *store = qobject_cast<OWzx::SceneRenderStore *>(backend_->sceneRenderStore());
  QVERIFY(editor && editor->projectService_ && slice && store);
  auto *project = editor->projectService_;
  const int prepare = backend_->property("tp3DEditor").toInt();
  const int preview = backend_->property("tpPreview").toInt();
  const int previousChoice = backend_->dirtyProjectChoice();
  const auto restoreChoice = qScopeGuard([&] { backend_->setDirtyProjectChoice(previousChoice); });
  backend_->setDirtyProjectChoice(2);
  backend_->topbarNewProject();
  backend_->requestSelectTab(prepare);
  QTRY_COMPARE(editor->plateCount(), 1);
  QVERIFY(editor->loadFile(fixturePath(QStringLiteral("tests/test_models/Block20XY.stl"))));
  QTRY_COMPARE_WITH_TIMEOUT(editor->modelCount(), 1, 30000);
  for (int i = 1; i < 6; ++i)
    QVERIFY(editor->addPlate());
  QVERIFY2(project->addFilesToPlate(5, {fixturePath(QStringLiteral(
      "third_party/OrcaSlicer/tests/data/test_3mf/Prusa.stl"))}), qPrintable(project->lastError()));
  QVERIFY(editor->setCurrentPlateIndex(0));
  auto *view = window->findChild<RhiViewport *>();
  QVERIFY(view);
  QTRY_COMPARE(view->plateCount(), 6);
  // Cocoa can deliver a window resize after the loader publishes its items.
  // Check the first drawable viewport without requesting a camera fit.
  QTRY_VERIFY(view->isVisible() && view->width() > 1 && view->height() > 1);
  const bool native = qEnvironmentVariableIntValue("OWZX_UI_NATIVE_METAL") == 1;
  if (native)
    QCOMPARE(window->rendererInterface()->graphicsApi(), QSGRendererInterface::Metal);
  const auto capture = [&](const QString &name) {
    const auto frame = window->grabWindow();
    QVERIFY(imageHasMultipleColors(frame));
    if (!shotsDir_.isEmpty())
      QVERIFY(frame.save(QDir(shotsDir_).filePath(name + QStringLiteral(".png"))));
  };
  // Adding plates must fit their first frame without a manual camera reset.
  QCoreApplication::processEvents();
  for (int plate = 0; plate < 6; ++plate) {
    float dx, dz;
    PrepareSceneData::plateGridOffset(plate, 6, view->bedWidth(), view->bedDepth(), dx, dz);
    for (float x : {0.f, view->bedWidth()})
      for (float y : {0.f, view->bedDepth()}) {
        const auto point = view->projectWorldToScreen(view->bedOriginX() + dx + x, 0,
                                                     dz - view->bedOriginY() - y);
        QVERIFY2(view->boundingRect().contains(point), qPrintable(QStringLiteral("plate %1: %2, %3")
            .arg(plate).arg(point.x()).arg(point.y())));
      }
  }
  if (native)
    capture(QStringLiteral("six-beds"));
  dismissInheritedNotifications();
  auto *settings = backend_->settingsViewModel();
  const auto language = settings->property("languageIndex");
  const auto restoreLanguage = qScopeGuard([&] { settings->setProperty("languageIndex", language); });
  settings->setProperty("languageIndex", 0);
  QSignalSpy warnings(slice, &SliceService::validateWarning);
  slice->setMergedPresetConfig({{QStringLiteral("printable_height"), 250.0},
                                {QStringLiteral("nozzle_diameter"), QVariantList{0.4}}});
  slice->setBedShape({QPointF(0, 0), QPointF(220, 0), QPointF(220, 220), QPointF(0, 220)});
  QSignalSpy done(slice, &SliceService::sliceAllCompleted);
  QSignalSpy fail(slice, &SliceService::sliceFailed);
  slice->startSliceAllPlates({0, 5});
  QTRY_VERIFY_WITH_TIMEOUT(!done.isEmpty() || !fail.isEmpty(), 60000);
  QVERIFY2(fail.isEmpty(), qPrintable(slice->statusLabel()));
  QCOMPARE(done.first().at(0).toInt(), 2);

  QVERIFY(std::any_of(warnings.cbegin(), warnings.cend(), [](const auto &args) {
    const auto text = args.front().toString();
    return text.contains("machine_max_acceleration_extruding") && text.contains(QStringLiteral("最大加速度"));
  }));
  const auto verifySliceToast = [&] {
    int completions = 0;
    for (const auto &value : backend_->notificationStack()) {
      const auto toast = value.toMap();
      if (toast.value("type").toInt() != NotiTypeSlicingProgress)
        continue;
      QCOMPARE(toast.value("severity").toInt(), int(NotiSuccess));
      QVERIFY(!toast.value("hasProgress").toBool());
      QVERIFY(!toast.value("cancellable").toBool());
      QCOMPARE(toast.value("repeatCount").toInt(), 1);
      QVERIFY(toast.value("showPreviewButton").toBool());
      QVERIFY(toast.value("showExportButton").toBool());
      ++completions;
    }
    QCOMPARE(completions, 1);
  };
  verifySliceToast();
  std::shared_ptr<const OWzx::PreviewRenderPackage> first;
  const auto show = [&](int plate, const QString &name) {
    backend_->requestSelectTab(prepare);
    QTRY_COMPARE(view->canvasType(), int(RhiViewport::CanvasView3D));
    if (editor->currentPlateIndex() != plate)
      QVERIFY(editor->setCurrentPlateIndex(plate));
    QTRY_COMPARE(slice->resultPlateIndex(), plate);
    const int key = project->platePrintIndex(plate);
    QTRY_COMPARE(view->currentPlatePrintIndex(), key);
    QTRY_VERIFY(store->previewSnapshot() && store->previewSnapshot()->package
                && store->previewSnapshot()->package->plateResultKey == key);
    const auto expected = store->previewSnapshot()->package;
    QVERIFY(expected->hasSceneBounds && expected->extrudeMoveCount > 0);
    const QVector3D center((expected->sceneMinX + expected->sceneMaxX) / 2,
                           (expected->sceneMinY + expected->sceneMaxY) / 2,
                           (expected->sceneMinZ + expected->sceneMaxZ) / 2);
    QSignalSpy drawn(view, &RhiViewport::previewToolpathFramePresented);
    QElapsedTimer clock;
    clock.start();
    backend_->requestSelectTab(preview);
    QTRY_COMPARE(view->canvasType(), int(RhiViewport::CanvasPreview));
    QVERIFY(view->currentPreviewSnapshot());
    QCOMPARE(view->currentPreviewSnapshot()->package.get(), expected.get());
    QVERIFY((view->cameraTarget() - center).length() < 0.1f);
    QTRY_VERIFY(view->previewCameraFrame().isValid());
    const auto normalized = view->previewCameraFrame();
    const QRectF usable(normalized.x() * view->width(), normalized.y() * view->height(),
                        normalized.width() * view->width(), normalized.height() * view->height());
    for (const auto *overlay : {"previewPlateCards", "previewLegend", "previewMoveBar"}) {
      auto *item = namedVisualChild(window->contentItem(), QString::fromLatin1(overlay));
      QVERIFY2(item && item->isVisible(), overlay);
      const auto panel = item->mapRectToItem(view, item->boundingRect());
      QVERIFY2(!usable.adjusted(1, 1, -1, -1).intersects(panel), overlay);
    }
    const auto projected = view->projectWorldToScreen(center.x(), center.y(), center.z());
    QVERIFY(QLineF(projected, usable.center()).length() < 2);
    for (const auto x : {expected->sceneMinX, expected->sceneMaxX})
      for (const auto y : {expected->sceneMinY, expected->sceneMaxY})
        for (const auto z : {expected->sceneMinZ, expected->sceneMaxZ})
          QVERIFY(usable.contains(view->projectWorldToScreen(x, y, z)));
    if (native) {
      QTRY_VERIFY_WITH_TIMEOUT(!drawn.isEmpty(), 10000);
      QCOMPARE(drawn.first().first().toULongLong(), quint64(view->sceneGeneration()));
      QCOMPARE(drawn.first().at(1).toInt(), key);
      QCOMPARE(drawn.first().at(2).toULongLong(), expected->resultId);
      QSignalSpy swapped(window, &QQuickWindow::frameSwapped);
      window->update();
      QTRY_VERIFY_WITH_TIMEOUT(!swapped.isEmpty(), 5000);
      qInfo() << "Preview frame" << name << "plate" << key << "result" << expected->resultId
              << "observed through next swap (ms)" << clock.elapsed();
      capture(name);
    }
    if (!first)
      first = expected;
    else if (plate == 0)
      QCOMPARE(expected.get(), first.get());
    else
      QVERIFY(expected->resultId != first->resultId);
  };
  show(0, QStringLiteral("plate-a"));
  if (QTest::currentTestFailed()) return;
  // A current-plate export follows the selection guard. An explicit plate
  // export remains valid while its original slice result is still available.
  QTemporaryDir batchDir;
  QVERIFY(batchDir.isValid());
  QFile previous(batchDir.filePath(QStringLiteral("batch_plate6.gcode")));
  QVERIFY(previous.open(QIODevice::WriteOnly));
  QCOMPARE(previous.write("existing"), qint64(8));
  previous.close();
  QVERIFY(!editor->requestExportAllGCode(batchDir.path(), QStringLiteral("batch")));
  auto *confirm = window->findChild<QObject *>(QStringLiteral("batchGcodeOverwriteDialog"));
  QVERIFY(confirm);
  QTRY_VERIFY(confirm->property("visible").toBool());
  QVERIFY(confirm->property("message").toString().contains(QLatin1Char('1')));
  QFile late(batchDir.filePath(QStringLiteral("batch_plate1.gcode")));
  QVERIFY(late.open(QIODevice::WriteOnly));
  QCOMPARE(late.write("new"), qint64(3));
  late.close();
  QVERIFY(QMetaObject::invokeMethod(confirm, "accept"));
  QTRY_VERIFY(confirm->property("visible").toBool()
              && confirm->property("message").toString().contains(QLatin1Char('2')));
  QVERIFY(QMetaObject::invokeMethod(confirm, "reject"));
  QTRY_VERIFY(!confirm->property("visible").toBool());
  QVERIFY(previous.open(QIODevice::ReadOnly));
  QCOMPARE(previous.readAll(), QByteArray("existing"));
  QVERIFY(late.open(QIODevice::ReadOnly));
  QCOMPARE(late.readAll(), QByteArray("new"));
  QCOMPARE(QDir(batchDir.path()).entryList(QDir::Files).size(), 2);

  const QString picked = batchDir.filePath(QStringLiteral("导出 #25%.gcode"));
  QFile archive(picked + QStringLiteral(".3mf"));
  QVERIFY(archive.open(QIODevice::WriteOnly));
  QCOMPARE(archive.write("original"), qint64(8));
  archive.close();
  QVERIFY(!editor->requestExportGcode3mf(QUrl::fromLocalFile(picked).toString()));
  auto *overwrite = window->findChild<QObject *>(QStringLiteral("gcode3mfOverwriteDialog"));
  QVERIFY(overwrite);
  QTRY_VERIFY(overwrite->property("visible").toBool());
  QVERIFY(overwrite->property("message").toString().contains(QFileInfo(archive).fileName()));
  QVERIFY(QMetaObject::invokeMethod(overwrite, "reject"));
  QTRY_VERIFY(!overwrite->property("visible").toBool());
  QVERIFY(archive.open(QIODevice::ReadOnly));
  QCOMPARE(archive.readAll(), QByteArray("original"));
  archive.close();

  const QString allExport = editor->gcodeExportIdentity(-2);
  QVERIFY(!allExport.isEmpty());
  const QString currentExport = editor->gcodeExportIdentity();
  const QString plateExport = editor->gcodeExportIdentity(0);
  QVERIFY(!currentExport.isEmpty() && !plateExport.isEmpty());
  QVERIFY(editor->gcodeExportValidationError(currentExport).isEmpty());
  QVERIFY(editor->gcodeExportValidationError(plateExport, 0).isEmpty());
  show(5, QStringLiteral("plate-b"));
  verifySliceToast();
  if (QTest::currentTestFailed()) return;
  // The Prusa plate has both internal roles. Re-find delegates after every
  // model change and exercise the same filter across a live language switch.
  {
    auto *vm = qobject_cast<PreviewViewModel *>(backend_->previewViewModel());
    QVERIFY(vm);
    auto *config = qobject_cast<ConfigViewModel *>(backend_->configViewModel());
    QVERIFY(config);
    const auto merged = config->mergedConfigValues();
    const auto printer = config->currentPrinterPreset();
    const auto filament = config->filamentPresetForSlot(0);
    const auto process = config->currentPrintPreset();
    auto *sidebar = namedVisualChild(window->contentItem(), "previewSidebar");
    QVERIFY(sidebar && sidebar->isVisible());
    const auto selectionMatches = [&] {
      const auto selected = [&](const QString &key, const QString &value) {
        auto *combo = namedVisualChild(sidebar, key);
        return combo && combo->isVisible() && !value.isEmpty() && combo->property("currentText").toString() == value;
      };
      return selected("sidebarPrinterPresets", printer) && selected("sidebarFilamentPresets0", filament)
          && selected("sidebarPrintPresets", process);
    };
    QTRY_VERIFY(selectionMatches());
    const auto initial = vm->roleVisibilityMask();
    QVERIFY(initial.size() > 16);
    auto toggled = initial;
    toggled[5] = !initial.at(5).toBool();
    const auto connection = connect(backend_, &BackendContext::languageChanged,
                                    engine_, &QQmlApplicationEngine::retranslate);
    const auto restore = qScopeGuard([&] {
      settings->setProperty("languageIndex", 0);
      disconnect(connection);
      for (int i = 0; i < initial.size(); ++i)
        if (vm->isRoleVisible(i) != initial.at(i).toBool())
          vm->toggleRoleVisibility(i);
    });
    const auto row = [&](int role) {
      return namedVisualChild(window->contentItem(), QStringLiteral("previewRoleRow%1").arg(role));
    };
    const auto fits = [&](int role, const QString &text) {
      auto *item = row(role);
      auto *label = item ? namedVisualChild(item, QStringLiteral("previewLegendLabel")) : nullptr;
      // The Repeater creates delegates before Column positions them.
      return item && item->y() > 0 && label && label->isVisible() && label->property("text").toString() == text
          && !label->property("truncated").toBool() && label->width() > 0 && label->height() > 0
          && label->property("contentWidth").toReal() <= label->width() + 1
          && label->property("contentHeight").toReal() <= label->height() + 1
          && item->boundingRect().contains(label->mapRectToItem(item, label->boundingRect()));
    };
    QTRY_VERIFY(fits(5, QStringLiteral("内部实心填充")) && fits(16, QStringLiteral("内部桥接")));
    const auto usage = [&] {
      return QStringList{row(5)->property("lengthText").toString(), row(5)->property("weightText").toString()};
    };
    const auto originalUsage = usage();
    QVERIFY(!originalUsage.contains(QString()));
    auto *lower = namedVisualChild(window->contentItem(), "previewLowerLayerBadge");
    auto *upper = namedVisualChild(window->contentItem(), "previewUpperLayerBadge");
    auto *header = namedVisualChild(window->contentItem(), "previewLegendHeader");
    QVERIFY(lower && upper && header && lower->isVisible() && upper->isVisible());
    const auto rect = [](QQuickItem *item) { return item->mapRectToScene(item->boundingRect()); };
    QTRY_VERIFY(rect(lower).right() < rect(upper).left()
                && qMax(rect(lower).bottom(), rect(upper).bottom()) < rect(header).top());
    QVERIFY(clickItemCenter(window, row(5)));
    QTRY_COMPARE(vm->roleVisibilityMask(), toggled);
    QVERIFY(settings->setProperty("languageIndex", 1));
    verifySliceToast();
    bool translatedCompletion = false;
    for (const auto &value : backend_->notificationStack()) {
      const auto toast = value.toMap();
      if (toast.value("type").toInt() == NotiTypeSlicingProgress) {
        QCOMPARE(toast.value("title").toString(), QStringLiteral("Slicing complete"));
        translatedCompletion = true;
      }
      const auto text = toast.value("message").toString();
      if (text.contains("machine_max_acceleration_extruding")) {
        QVERIFY(text.contains("maximum acceleration"));
        QVERIFY(!text.contains("Orca"));
      }
    }
    QVERIFY(translatedCompletion);
    auto *stack = namedVisualChild(window->contentItem(), "notificationToasts");
    QVERIFY(stack && stack->isVisible());
    QTRY_VERIFY(rect(stack).height() > 0 && window->contentItem()->boundingRect().contains(rect(stack)));
    const auto verifyClearance = [&] {
      for (const char *name : {"previewLegend", "previewToolPosition", "previewMoveBar"}) {
        auto *control = namedVisualChild(window->contentItem(), name);
        QVERIFY2(control, name);
        QTRY_VERIFY2(!control->isVisible() || !rect(stack).intersects(rect(control)), name);
      }
    };
    verifyClearance();
    QTRY_VERIFY(fits(5, QStringLiteral("Internal solid infill")) && fits(16, QStringLiteral("Internal bridge")));
    QTRY_VERIFY(selectionMatches());
    QVERIFY(config->mergedConfigValues() == merged);
    QCOMPARE(usage(), originalUsage);
    auto *multi = namedVisualChild(sidebar, "sidebarParamsLabelMultimaterial");
    auto *other = namedVisualChild(sidebar, "sidebarParamsLabelOthers");
    QVERIFY(multi && other);
    QTRY_VERIFY(rect(multi).width() > 0 && rect(multi).right() < rect(other).left());
    if (native)
      capture(QStringLiteral("plate-b-en"));
    {
      const int width = backend_->sidebarWidth();
      const auto resetWidth = qScopeGuard([&] { backend_->requestSetSidebarWidth(width); });
      backend_->requestSetSidebarWidth(backend_->sidebarMinWidth());
      QTRY_COMPARE(int(sidebar->width()), backend_->sidebarMinWidth());
      auto *settingsButton = namedVisualChild(sidebar, "sidebarProcessSettings");
      QVERIFY(settingsButton && settingsButton->isVisible());
      QTRY_VERIFY(rect(sidebar).contains(rect(settingsButton)));
      auto *strip = namedVisualChild(sidebar, "sidebarParamsTabs");
      auto *next = namedVisualChild(sidebar, "sidebarParamsNext");
      auto *last = namedVisualChild(sidebar, "sidebarParamsTabOthers");
      auto *previous = namedVisualChild(sidebar, "sidebarParamsTabMultimaterial");
      QVERIFY(strip && next && last && previous);
      QTRY_VERIFY(next->isVisible() && next->property("controlEnabled").toBool());
      QSignalSpy advanced(next, SIGNAL(triggered()));
      QVERIFY(clickItemCenter(window, next));
      QCOMPARE(advanced.size(), 1);
      QTRY_VERIFY(rect(strip).contains(rect(last).center()));
      QVERIFY(clickItemCenter(window, last));
      QTRY_VERIFY(last->property("selected").toBool());
      QTest::keyClick(window, Qt::Key_Left);
      QTRY_VERIFY(previous->property("selected").toBool() && rect(strip).contains(rect(previous).center()));
      if (native)
        capture(QStringLiteral("plate-b-narrow"));
      const auto compactHeight = stack->height();
      auto *more = namedVisualChild(stack, "toastShowDetails");
      QVERIFY(more && more->isVisible());
      QVERIFY(clickItemCenter(window, more));
      QTRY_VERIFY(stack->height() > compactHeight);
      verifyClearance();
      if (native)
        capture(QStringLiteral("plate-b-expanded"));
    }
    QCOMPARE(vm->roleVisibilityMask(), toggled);
    QCOMPARE(row(5)->property("checked").toBool(), toggled.at(5).toBool());
    QCOMPARE(row(16)->property("checked").toBool(), toggled.at(16).toBool());
    QVERIFY(clickItemCenter(window, row(5)));
    QTRY_COMPARE(vm->roleVisibilityMask(), initial);
    QVERIFY(settings->setProperty("languageIndex", 0));
    QTRY_VERIFY(fits(5, QStringLiteral("内部实心填充")) && fits(16, QStringLiteral("内部桥接")));
    QTRY_VERIFY(selectionMatches());
    QVERIFY(config->mergedConfigValues() == merged);
    QCOMPARE(usage(), originalUsage);
  }
  QVERIFY(!editor->gcodeExportValidationError(currentExport).isEmpty());
  QVERIFY(editor->gcodeExportValidationError(allExport, -2).isEmpty());
  QVERIFY(editor->gcodeExportValidationError(plateExport, 0).isEmpty());
  QVERIFY(!editor->gcodeExportValidationError(plateExport, 5).isEmpty());
  show(0, QStringLiteral("plate-a-return"));
  if (QTest::currentTestFailed()) return;
  QVERIFY(editor->gcodeExportValidationError(currentExport).isEmpty());

  // Keep both the real sliced plate and live notification stack. No fit
  // command or fresh preview load may mask an invalid projection frame.
  {
    const auto oldSize = window->size();
    const auto oldAi = settings->property("aiEnabled");
    const auto oldWidth = backend_->sidebarWidth();
    const auto oldCollapsed = backend_->sidebarCollapsed();
    const auto oldDrawerWidth = window->property("aiChatWidth");
    const auto restoreLayout = qScopeGuard([&] {
      window->setProperty("aiChatOpen", false);
      window->setProperty("aiChatWidth", oldDrawerWidth);
      settings->setProperty("aiEnabled", oldAi);
      backend_->requestSetSidebarWidth(oldWidth);
      backend_->requestSetSidebarCollapsed(oldCollapsed);
      window->resize(oldSize);
    });
    const auto find = [&](const char *name) {
      return namedVisualChild(window->contentItem(), QString::fromLatin1(name));
    };
    auto *drawer = find("aiChatPanelLoader");
    auto *sidebar = find("previewSidebar");
    auto *expand = find("previewSidebarExpandHandle");
    QVERIFY(drawer && sidebar && expand);
    QVERIFY(settings->setProperty("aiEnabled", true));
    backend_->requestSetSidebarWidth(392);
    backend_->requestSetSidebarCollapsed(false);
    QSignalSpy collapsedChanges(backend_, &BackendContext::sidebarCollapsedChanged);
    QSignalSpy widthChanges(backend_, &BackendContext::sidebarWidthChanged);
    window->resize(1100, 700);
    QTRY_COMPARE(window->contentItem()->size(), QSizeF(1100, 700));
    QTRY_COMPARE(sidebar->width(), 392.);
    QVERIFY(clickItemCenter(window, find("topbarAiToggle")));
    QTRY_VERIFY(drawer->isVisible() && expand->isVisible());
    QTRY_COMPARE(drawer->width(), 360.);
    const auto fitsWorkspace = [&] {
      if (!workspaceControlsFit(window, {"previewSidebarExpandHandle", "previewLegend",
          "previewPlateCards", "previewVerticalRail", "previewMoveBar", "notificationToasts",
          "aiChatPanelLoader"}))
        return false;
      const auto normalized = view->previewCameraFrame();
      const QRectF available(normalized.x() * view->width(), normalized.y() * view->height(),
                             normalized.width() * view->width(), normalized.height() * view->height());
      if (available.width() < 100 || available.height() < 100 || !first)
        return false;
      for (auto *name : {"previewPlateCards", "previewLegend", "previewVerticalRail", "previewMoveBar",
                         "previewToolDock", "previewPlateNumberBadge", "notificationToasts", "aiChatPanelLoader"}) {
        auto *item = find(name);
        if (!item || (item->isVisible() && available.adjusted(1, 1, -1, -1).intersects(
              item->mapRectToItem(view, item->boundingRect()))))
          return false;
      }
      auto *bar = find("previewMoveBar");
      for (auto *name : {"previewPrevMajorMoveButton", "previewPlayPauseButton", "previewMoveSlider",
                         "previewSpeedCombo", "previewNextMajorMoveButton"}) {
        auto *item = find(name);
        if (!item || !item->isVisible() || item->width() < 1 ||
            !bar->boundingRect().contains(item->mapRectToItem(bar, item->boundingRect())))
          return false;
      }
      const auto center = view->projectWorldToScreen((first->sceneMinX + first->sceneMaxX) / 2,
          (first->sceneMinY + first->sceneMaxY) / 2, (first->sceneMinZ + first->sceneMaxZ) / 2);
      for (const auto x : {first->sceneMinX, first->sceneMaxX})
        for (const auto y : {first->sceneMinY, first->sceneMaxY})
          for (const auto z : {first->sceneMinZ, first->sceneMaxZ})
            if (!available.contains(view->projectWorldToScreen(x, y, z)))
              return false;
      return QLineF(center, available.center()).length() < 2;
    };
    QTRY_VERIFY(fitsWorkspace());
    if (native)
      capture(QStringLiteral("preview-ai-default"));
    auto *handle = find("aiChatResizeHandle");
    QVERIFY(handle);
    const auto start = handle->mapToScene(handle->boundingRect().center()).toPoint();
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, start);
    for (int dx = 50; dx <= 300; dx += 50) {
      QTest::mouseMove(window, start - QPoint(dx, 0));
      QCoreApplication::processEvents();
    }
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, start - QPoint(300, 0));
    QTRY_COMPARE(drawer->width(), 605.);
    QTRY_VERIFY(fitsWorkspace());
    auto *scroll = find("toastScrollViewport");
    QVERIFY(scroll);
    const auto exportVisible = [&] {
      auto *button = find("sliceToastExport");
      return button && button->isVisible()
          && scroll->boundingRect().contains(button->mapRectToItem(scroll, button->boundingRect()));
    };
    for (int tick = 0; tick < 12 && !exportVisible(); ++tick) {
      QTest::wheelEvent(window, scroll->mapToScene(scroll->boundingRect().center()).toPoint(), QPoint(0, -120));
      QTest::qWait(50);
    }
    QTRY_VERIFY(!scroll->property("moving").toBool() && exportVisible());
    if (native)
      capture(QStringLiteral("preview-ai-max"));
    const auto remembered = window->property("aiChatWidth");
    backend_->requestSelectTab(prepare);
    QTRY_COMPARE(view->canvasType(), int(RhiViewport::CanvasView3D));
    QTRY_VERIFY(workspaceControlsFit(window, {"prepareExpandSidebar", "prepareToolbarViewport",
                                             "aiChatPanelLoader"}));
    QTRY_VERIFY(view->mapRectToScene(view->boundingRect()).right()
                <= drawer->mapRectToScene(drawer->boundingRect()).left());
    backend_->requestSelectTab(preview);
    QTRY_COMPARE(view->canvasType(), int(RhiViewport::CanvasPreview));
    QTRY_VERIFY(fitsWorkspace());
    QVERIFY(view->currentPreviewSnapshot());
    QCOMPARE(view->currentPreviewSnapshot()->package.get(), first.get());
    window->resize(1720, 900);
    QTRY_COMPARE(window->contentItem()->size(), QSizeF(1720, 900));
    QTRY_COMPARE(sidebar->width(), 392.);
    QTRY_VERIFY(!expand->isVisible() && drawer->isVisible());
    QCOMPARE(window->property("aiChatWidth"), remembered);
    window->resize(1100, 700);
    QTRY_COMPARE(window->contentItem()->size(), QSizeF(1100, 700));
    QTRY_VERIFY(fitsWorkspace());
    QVERIFY(clickItemCenter(window, find("aiChatCloseButton")));
    QTRY_COMPARE(sidebar->width(), 392.);
    QVERIFY(clickItemCenter(window, find("topbarAiToggle")));
    QTRY_VERIFY(expand->isVisible());
    QVERIFY(clickItemCenter(window, expand));
    QTRY_VERIFY(!drawer->isVisible() && sidebar->width() == 392);
    QVERIFY(clickItemCenter(window, find("topbarAiToggle")));
    QTRY_VERIFY(expand->isVisible() && drawer->isVisible());
    view->forceActiveFocus();
    QTRY_VERIFY(view->hasActiveFocus());
    QTest::keyClick(window, Qt::Key_Tab, Qt::ShiftModifier);
    QTRY_VERIFY(!drawer->isVisible() && sidebar->width() == 392);
    QCOMPARE(collapsedChanges.count(), 0);
    QCOMPARE(widthChanges.count(), 0);
    QCOMPARE(window->property("aiChatWidth"), remembered);
    backend_->requestSetSidebarCollapsed(true);
    QVERIFY(window->setProperty("aiChatOpen", true));
    QTRY_VERIFY(drawer->isVisible());
    QVERIFY(clickItemCenter(window, find("aiChatCloseButton")));
    QTRY_VERIFY(expand->isVisible() && backend_->sidebarCollapsed());
    QVERIFY(window->setProperty("aiChatOpen", true));
    QTRY_VERIFY(drawer->isVisible());
    QVERIFY(clickItemCenter(window, expand));
    QTRY_VERIFY(!drawer->isVisible() && !backend_->sidebarCollapsed());
    QCOMPARE(collapsedChanges.count(), 2);

    // A previously widened dock must reappear at full width in a large
    // workspace, then return to compact mode without changing its preference.
    const int maximum = backend_->sidebarMaxWidth();
    backend_->requestSetSidebarWidth(maximum);
    QTRY_COMPARE(sidebar->width(), qreal(maximum));
    widthChanges.clear();
    QVERIFY(window->setProperty("aiChatOpen", true));
    QTRY_VERIFY(fitsWorkspace());
    window->resize(1920, 900);
    QTRY_COMPARE(window->contentItem()->size(), QSizeF(1920, 900));
    QTRY_COMPARE(sidebar->width(), qreal(maximum));
    QTRY_VERIFY(workspaceControlsFit(window, {"previewSidebar", "previewPlateCards", "previewLegend",
        "previewVerticalRail", "previewMoveBar", "notificationToasts", "aiChatPanelLoader"}));
    QTRY_VERIFY(view->previewCameraFrame().width() * view->width() >= 300);
    QVERIFY(!expand->isVisible());
    window->resize(1100, 700);
    QTRY_COMPARE(window->contentItem()->size(), QSizeF(1100, 700));
    QTRY_VERIFY(fitsWorkspace());
    QVERIFY(clickItemCenter(window, find("aiChatCloseButton")));
    QTRY_COMPARE(sidebar->width(), qreal(maximum));
    QCOMPARE(widthChanges.count(), 0);
    QCOMPARE(collapsedChanges.count(), 2);
    QCOMPARE(window->property("aiChatWidth"), remembered);
  }

  // Return from Prepare using the actual toast. The tab and the shared
  // canvas must switch together, just as for a top-bar navigation.
  backend_->requestSelectTab(prepare);
  QTRY_COMPARE(view->canvasType(), int(RhiViewport::CanvasView3D));
  QVERIFY(clickItemCenter(window, namedVisualChild(window->contentItem(), "sliceToastPreview")));
  QTRY_COMPARE(backend_->currentPage(), preview);
  QTRY_COMPARE(backend_->currentViewMode(), backend_->vmPreview());
  QTRY_COMPARE(view->canvasType(), int(RhiViewport::CanvasPreview));

  // Six cards need more than the minimum window height. Navigate through
  // the preview rail itself, including wheel scrolling and real clicks.
  window->resize(1100, 700);
  QTRY_COMPARE(window->size(), QSize(1100, 700));
  auto *rail = namedVisualChild(window->contentItem(), QStringLiteral("previewPlateCards"));
  auto *bar = namedVisualChild(window->contentItem(), QStringLiteral("previewMoveBar"));
  QVERIFY(rail && bar);
  // QWindow reports the new size before Quick delivers the resize to
  // the scene. The old 900px layout still fits all six cards.
  QTRY_COMPARE(window->contentItem()->size(), QSizeF(window->size()));
  const QRectF viewport(QPointF(), window->size());
  QTRY_VERIFY(viewport.contains(rail->mapRectToScene(rail->boundingRect())));
  QTRY_VERIFY(rail->mapRectToScene(rail->boundingRect()).bottom()
              <= bar->mapRectToScene(bar->boundingRect()).top());
  for (int plate : {5, 0}) {
    const auto pos = rail->mapToScene(rail->boundingRect().center()).toPoint();
    const auto name = QStringLiteral("previewPlateCard%1").arg(plate);
    const auto visibleCard = [&]() -> QQuickItem * {
      auto *item = namedVisualChild(rail, name);
      return item && viewport.contains(item->mapRectToScene(item->boundingRect()))
          && rail->boundingRect().contains(item->mapRectToItem(rail, item->boundingRect()))
          ? item : nullptr;
    };
    for (int tick = 0; tick < 12 && !visibleCard(); ++tick) {
      QTest::wheelEvent(window, pos, QPoint(0, plate ? -120 : 120));
      QTest::qWait(50);
    }
    QTRY_VERIFY(!rail->property("moving").toBool());
    auto *card = visibleCard();
    QVERIFY2(card, qPrintable(QStringLiteral("card %1: scroll %2, height %3/%4")
        .arg(plate).arg(rail->property("contentY").toReal()).arg(rail->height())
        .arg(rail->property("contentHeight").toReal())));
    QSignalSpy switched(view, &RhiViewport::previewToolpathFramePresented);
    QVERIFY(clickItemCenter(window, card));
    QTRY_COMPARE(editor->currentPlateIndex(), plate);
    QTRY_COMPARE(slice->resultPlateIndex(), plate);
    QCOMPARE(view->canvasType(), int(RhiViewport::CanvasPreview));
    const int key = project->platePrintIndex(plate);
    QTRY_VERIFY(view->currentPreviewSnapshot() && view->currentPreviewSnapshot()->package
                && view->currentPreviewSnapshot()->package->plateResultKey == key);
    const auto active = view->currentPreviewSnapshot()->package;
    QTRY_COMPARE(rail->property("currentIndex").toInt(), plate);
    QTRY_VERIFY(visibleCard() && visibleCard()->property("isCurrent").toBool());
    if (plate == 0)
      QCOMPARE(active.get(), first.get());
    if (native) {
      QTRY_VERIFY_WITH_TIMEOUT(!switched.isEmpty(), 10000);
      QCOMPARE(switched.first().at(1).toInt(), key);
      QCOMPARE(switched.first().at(2).toULongLong(), active->resultId);
      capture(plate ? QStringLiteral("rail-b") : QStringLiteral("rail-a"));
    }
  }

  QSignalSpy resliced(slice, &SliceService::sliceFinished);
  QSignalSpy redrawn(view, &RhiViewport::previewToolpathFramePresented);
  slice->startSlice(QStringLiteral("fresh preview"));
  QTRY_VERIFY_WITH_TIMEOUT(!resliced.isEmpty() || !fail.isEmpty(), 60000);
  QVERIFY2(fail.isEmpty(), qPrintable(slice->statusLabel()));
  QTRY_VERIFY(view->currentPreviewSnapshot() && view->currentPreviewSnapshot()->package
              && view->currentPreviewSnapshot()->package->resultId != first->resultId);
  QCOMPARE(view->currentPreviewSnapshot()->package->plateResultKey, first->plateResultKey);
  QVERIFY(!editor->gcodeExportValidationError(currentExport).isEmpty());
  QVERIFY(!editor->gcodeExportValidationError(plateExport, 0).isEmpty());
  QVERIFY(!editor->gcodeExportValidationError(allExport, -2).isEmpty());
  const QString freshExport = editor->gcodeExportIdentity();
  QVERIFY(!freshExport.isEmpty());
  QVERIFY(editor->gcodeExportValidationError(freshExport).isEmpty());
  verifySliceToast();
  if (native) {
    QTRY_VERIFY_WITH_TIMEOUT(!redrawn.isEmpty(), 10000);
    QCOMPARE(redrawn.first().at(1).toInt(), first->plateResultKey);
    QCOMPARE(redrawn.first().at(2).toULongLong(), view->currentPreviewSnapshot()->package->resultId);
    capture(QStringLiteral("plate-a-resliced"));
  }

  auto *vm = qobject_cast<PreviewViewModel *>(
      backend_->property("previewViewModel").value<QObject *>());
  QVERIFY(vm);
  if (QGuiApplication::platformName() == QStringLiteral("offscreen")) {
    // The completion model changes before the new Flow has positioned its
    // buttons. Click the rendered control after the new frame is presented.
    QSignalSpy toastFrame(window, &QQuickWindow::frameSwapped);
    window->update();
    QTRY_VERIFY(!toastFrame.isEmpty());
    auto *exportButton = namedVisualChild(window->contentItem(), "sliceToastExport");
    QVERIFY(exportButton && exportButton->isEnabled() && exportButton->isVisible());
    auto *scroll = namedVisualChild(window->contentItem(), "toastScrollViewport");
    QVERIFY(scroll);
    QTRY_VERIFY(scroll->boundingRect().contains(
        exportButton->mapRectToItem(scroll, exportButton->boundingRect())));
    QSignalSpy exportRequested(backend_, &BackendContext::exportGCodeRequested);
    QVERIFY(clickItemCenter(window, exportButton));
    QTRY_COMPARE(exportRequested.count(), 1);
    auto *dialog = window->findChild<QObject *>("exportGCodeDlg");
    QVERIFY(dialog);
    QTRY_VERIFY(dialog->property("visible").toBool());
    QCOMPARE(dialog->property("selectedFile").toUrl().fileName(), editor->defaultExportGCodeFileName(0));
    QVERIFY(QMetaObject::invokeMethod(dialog, "reject"));
  }
  const auto fresh = view->currentPreviewSnapshot()->package;
  QTRY_VERIFY(vm->previewReady() && vm->layerCount() > 0 && vm->moveCount() > 0);
  const int layers = vm->layerCount();
  const int moves = vm->moveCount();
  const auto checkPreviewUi = [&](int plate, bool ready) {
    QTRY_COMPARE(view->canvasType(), int(RhiViewport::CanvasPreview));
    QTRY_COMPARE(view->currentPlatePrintIndex(), project->platePrintIndex(plate));
    auto *cards = namedVisualChild(window->contentItem(), QStringLiteral("previewPlateCards"));
    QVERIFY(cards && cards->isVisible());
    QTRY_COMPARE(cards->property("count").toInt(), editor->plateCount());
    QTRY_COMPARE(cards->property("currentIndex").toInt(), plate);
    for (const auto *name : {"previewLegend", "previewMoveBar"}) {
      auto *item = namedVisualChild(window->contentItem(), QString::fromLatin1(name));
      QVERIFY2(item, name);
      QTRY_COMPARE(item->isVisible(), ready);
    }
  };
  const auto checkEmptyPreview = [&](int plate) {
    QTRY_COMPARE(editor->currentPlateIndex(), plate);
    QTRY_COMPARE(slice->resultPlateIndex(), -1);
    QVERIFY(!slice->hasPlateResult(plate));
    QVERIFY(slice->outputPath().isEmpty());
    QTRY_VERIFY(!vm->previewReady());
    QTRY_COMPARE(vm->layerCount(), 0);
    QTRY_COMPARE(vm->moveCount(), 0);
    QTRY_COMPARE(vm->gcodeLineCount(), 0);
    QVERIFY(!vm->canExportToolpathsObj());
    QTRY_VERIFY(!store->previewSnapshot() || !store->previewSnapshot()->package);
    QTRY_VERIFY(!view->currentPreviewSnapshot() || !view->currentPreviewSnapshot()->package);
    checkPreviewUi(plate, false);
  };

  const int emptyPlate = editor->plateCount();
  QVERIFY(editor->addPlate());
  QTRY_COMPARE(editor->plateCount(), emptyPlate + 1);
  if (editor->currentPlateIndex() != emptyPlate)
    QVERIFY(editor->setCurrentPlateIndex(emptyPlate));
  checkEmptyPreview(emptyPlate);
  if (QTest::currentTestFailed()) return;
  QVERIFY(slice->hasPlateResult(0));
  QVERIFY(editor->setCurrentPlateIndex(0));
  QTRY_COMPARE(slice->resultPlateIndex(), 0);
  QTRY_VERIFY(vm->previewReady());
  QTRY_COMPARE(vm->layerCount(), layers);
  QTRY_COMPARE(vm->moveCount(), moves);
  QTRY_VERIFY(view->currentPreviewSnapshot() && view->currentPreviewSnapshot()->package
              && view->currentPreviewSnapshot()->package->resultId == fresh->resultId
              && view->currentPreviewSnapshot()->package->plateResultKey == fresh->plateResultKey);
  checkPreviewUi(0, true);
  if (QTest::currentTestFailed()) return;

  // A new project can reuse plate zero's print index.
  backend_->topbarNewProject();
  QTRY_COMPARE(editor->plateCount(), 1);
  QTRY_COMPARE(editor->modelCount(), 0);
  QCOMPARE(backend_->currentPage(), prepare);
  QCOMPARE(backend_->currentViewMode(), backend_->vmView3D());
  QTRY_COMPARE(view->canvasType(), backend_->vmView3D());
  backend_->requestSelectTab(preview);
  checkEmptyPreview(0);
  QVERIFY2(errors.messages().isEmpty(), qPrintable(errors.messages().join(QStringLiteral(" | "))));
}

void verifyVibePoseDepth(BackendContext *, QQuickWindow *, bool,
                         const std::function<QQuickItem *(const char *)> &);

void QmlInteractiveUiTests::vibePoseDepth_data()
{
  QTest::addColumn<bool>("manual");
  QTest::newRow("manual-shared") << true;
  QTest::newRow("suggested-independent") << false;
}

void QmlInteractiveUiTests::vibePoseDepth()
{
  QFETCH(bool, manual);
  QmlScriptErrorCapture errors;
  auto *window = loadMainWindow();
  QVERIFY(window);
  const auto cleanup = qScopeGuard([&] { releaseMainWindow(window); });
  verifyVibePoseDepth(backend_, window, manual, [window](const char *name) {
    return namedVisualChild(window->contentItem(), QString::fromLatin1(name));
  });
  QVERIFY2(errors.messages().isEmpty(), qPrintable(errors.messages().join(QStringLiteral(" | "))));
}

void verifyVibePlacement(BackendContext *, QQuickWindow *, int, bool, bool,
                         const std::function<QQuickItem *(const char *)> &);

void QmlInteractiveUiTests::vibePlacement_data()
{
  QTest::addColumn<int>("fit");
  QTest::addColumn<bool>("generated");
  QTest::addColumn<bool>("segment");
  QTest::newRow("stl-original") << 0 << false << false;
  QTest::newRow("stl-center") << 1 << false << false;
  QTest::newRow("stl-grip") << 2 << false << false;
  QTest::newRow("stl-segment-original") << 0 << false << true;
#ifdef Q_OS_MACOS
  // Generated rows exercise the real Seatbelt-restricted Three.js runner.
  QTest::newRow("generated-original") << 0 << true << false;
  QTest::newRow("generated-center") << 1 << true << false;
  QTest::newRow("generated-grip") << 2 << true << false;
  QTest::newRow("generated-segment-original") << 0 << true << true;
#endif
}

void QmlInteractiveUiTests::vibePlacement()
{
  QFETCH(int, fit);
  QFETCH(bool, generated);
  QFETCH(bool, segment);
  QmlScriptErrorCapture errors;
  auto *window = loadMainWindow();
  QVERIFY(window);
  const auto cleanup = qScopeGuard([&] { releaseMainWindow(window); });
  verifyVibePlacement(backend_, window, fit, generated, segment, [window](const char *name) {
    return namedVisualChild(window->contentItem(), QString::fromLatin1(name));
  });
  QVERIFY2(errors.messages().isEmpty(), qPrintable(errors.messages().join(QStringLiteral(" | "))));
}

void QmlInteractiveUiTests::vibePartReplacement()
{
  QmlScriptErrorCapture errors;
  auto *settings = qobject_cast<SettingsViewModel *>(backend_->settingsViewModel());
  QVERIFY(settings);
  auto *editor = qobject_cast<EditorViewModel *>(backend_->editorViewModel());
  auto *project = backend_->findChild<ProjectService *>();
  auto *vibe = qobject_cast<OWzx::Vibe3DViewModel *>(backend_->vibe3D());
  QVERIFY(editor && project && vibe);
  auto *window = loadMainWindow();
  QVERIFY(window);
  const int choice = backend_->dirtyProjectChoice();
  backend_->setDirtyProjectChoice(2);
  const auto cleanup = qScopeGuard([&] {
    vibe->close();
    settings->setProperty("aiEnabled", false);
    backend_->topbarNewProject();
    backend_->setDirtyProjectChoice(choice);
    releaseMainWindow(window);
  });
  const auto find = [&](const char *name) {
    return namedVisualChild(window->contentItem(), QString::fromLatin1(name));
  };
  backend_->topbarNewProject();
  const auto sample = qEnvironmentVariable("OWZX_VIBE_FIXTURE");
  const auto block = fixturePath(QStringLiteral("tests/test_models/Block20XY.stl"));
  QSignalSpy loaded(project, &ProjectService::loadFinished);
  const auto guided = qEnvironmentVariable("OWZX_VIBE_GUIDED_CASE");
  if (!guided.isEmpty()) {
    const bool panda = guided.startsWith("panda-");
    const bool fan = guided == "panda-fan";
    const bool pose = guided == "pose" || guided == "panda-pose";
    QVERIFY(pose || fan || guided == "segment" || guided == "panda-segment");
    const bool live = qEnvironmentVariable("OWZX_VIBE_LIVE_ASTRA") == "1";
    const bool replay = !live && !fan && qEnvironmentVariable("OWZX_VIBE_REPLAY") == "1";
    QVERIFY(!panda || ((live || replay) && !sample.isEmpty()));
    const auto path = panda ? sample + "/F-Panda.3mf" : qEnvironmentVariable("OWZX_VIBE_GUIDED_STL");
    QFile input(path);
    QVERIFY(input.open(QIODevice::ReadOnly));
    QCOMPARE(QCryptographicHash::hash(input.readAll(),QCryptographicHash::Sha256).toHex(),
             panda ? QByteArray("9c3b2f5bc5ecea03a5c995dd1d56159dbb744452a22f601038ecb4490d988feb") :
             pose ? QByteArray("d0b1428383647f01030da0e458e675af71279aef958b7fe39c27faf04c51ebcc") : QByteArray("c2867b402ca57836b5b946fd5fb5777fdca11a4475da11add2d197726d003bed"));
    input.close();
    QVERIFY(panda ? project->loadProject(path) : editor->loadFile(path));
    QTRY_VERIFY_WITH_TIMEOUT(!loaded.isEmpty(),30000);
    QCOMPARE(project->modelCount(),1);
    QCOMPARE(project->objectVolumeCount(0),panda ? 2 : 1);
    const int volume = panda && !pose ? 1 : 0;
    if (panda) {
      editor->rebuildAndNotify();
      editor->selectVolumeBySource(0,volume);
    } else editor->selectObject(0);
    const auto sibling = panda ? project->volumeMeshTriangleMesh(0,1-volume) : nullptr;
    const auto original = project->volumeMeshTriangleMesh(0,volume);
    const auto clean = project->projectStateFingerprint();
    settings->setAiEnabled(false);
    settings->setAiProtocol(live ? "codex-cli" : "openai");
    settings->setAiBaseUrl(live ? QString() : QStringLiteral("http://localhost:8080/v1"));
    settings->setAiModel(live ? "gpt-6.3-astra" : "vibe-test");
    settings->setAiEnabled(true);
    if (live) QTRY_COMPARE(vibe->model(),QStringLiteral("gpt-6.3-astra · High"));
    using Runtime = OWzx::NativeAiAgentRuntime;
    auto *rt = vibe->findChild<Runtime *>();
    QVERIFY(rt);
    int requests = 0;
    const auto reset = qScopeGuard([&]{ rt->setRequestSenderForTest({}); });
    if (!live) rt->setRequestSenderForTest([&](const QUrl &, const auto &, const QByteArray &request,
            Runtime::ChunkCallback chunk, Runtime::FinishedCallback done) -> Runtime::AbortCallback {
      ++requests;
      const QString reply = panda && pose ?
        QStringLiteral(R"({"arms":[{"shoulder":[0.663,0.573],"elbow":[0.706,0.615],"wrist":[0.735,0.688],"target":[0.71,0.64],"depth":0.029}]})") :
        panda ?
        QStringLiteral(R"({"positive":[[0,0.222,0.80]],"negative":[[0,0.371,0.658]],"cuts":[[0,0.257,0.721,0.307,0.767]]})") :
        pose ?
        QStringLiteral(R"({"arms":[{"shoulder":[0.39922,0.39402],"elbow":[0.24805,0.39402],"wrist":[0.09687,0.39402],"target":[0.46641,0.45281],"depth":0.18477},{"shoulder":[0.60078,0.39402],"elbow":[0.75195,0.39402],"wrist":[0.90313,0.39402],"target":[0.53359,0.45281],"depth":0.18477}]})") :
        QStringLiteral(R"({"positive":[[0,0.640,0.274]],"negative":[[0,0.308,0.555],[0,0.769,0.508]],"cuts":[[0,0.506,0.377,0.472,0.295]]})");
      const QJsonObject delta{{"content",reply}};
      const QJsonObject choice{{"delta",delta}};
      chunk("data: " + QJsonDocument(QJsonObject{{"choices",QJsonArray{choice}}}).toJson(QJsonDocument::Compact) + "\n\n");
      done(200,{});
      return {};
    });
    QTRY_VERIFY(find("topbarAiToggle") && find("topbarAiToggle")->isVisible());
    QVERIFY(clickItemCenter(window,find("topbarAiToggle")));
    QTRY_VERIFY(find("vibeEntry") && find("vibeEntry")->isVisible());
    QVERIFY(clickItemCenter(window,find("vibeEntry")));
    QTRY_COMPARE_WITH_TIMEOUT(vibe->focusViews().size(),4,30000);
    QCOMPARE(vibe->index(),volume);
    QTest::qWait(250);
    auto click = [&](const char *id) {
      auto *panel=find("vibeTools"), *item=find(id);
      if (!item || !panel || !item->isVisible() || !item->isEnabled()) return false;
      const auto center = item->mapToItem(panel,QPointF(item->width()/2,item->height()/2));
      if (center.y()<24 || center.y()>panel->height()-24) {
        const auto top = panel->property("contentY").toReal()+center.y()-panel->height()/2;
        panel->setProperty("contentY",qBound(0.,top,qMax(0.,panel->property("contentHeight").toReal()-panel->height())));
        QTest::qWait(80);
      }
      return clickItemCenter(window,item);
    };
    auto capture = [&](QString suffix) {
      QTest::qWait(150);
      if (!shotsDir_.isEmpty()) QVERIFY(window->grabWindow().save(QDir(shotsDir_).filePath(guided+suffix+".png")));
    };
    if (panda) {
      QVERIFY(vibe->repairedSurface());
      QCOMPARE(project->projectStateFingerprint(),clean);
    }
    QVERIFY(click(pose ? "vibePoseMode" : "vibeReplaceMode"));
    if (live && qEnvironmentVariable("OWZX_VIBE_MAX") == "1") {
      QVERIFY(click("vibeMax"));
      QTRY_COMPARE(vibe->model(),QStringLiteral("gpt-6.3-astra · Max"));
      qInfo()<<"Vibe reasoning"<<vibe->model();
    } else if (!live) {
      QVERIFY(!vibe->supportsMax());
      vibe->setMaxReasoning(true);
      QVERIFY(!vibe->maxReasoning());
    }
    if (guided=="panda-segment") {
      QVERIFY(click("vibePartial"));
      QVERIFY(find("vibeTools")->property("segment").toBool());
    }
    if (panda && !fan)
      QTRY_VERIFY(find("vibeSurfaceStatus") && find("vibeSurfaceStatus")->isVisible());
    QVERIFY(click("vibePrompt"));
    const bool compactFan = fan && qEnvironmentVariable("OWZX_VIBE_COMPACT_FAN")=="1";
    const QString intent = compactFan ?
      QStringLiteral("把剑换成一把斜向画面左上方的中式折扇，柄穿拳心，避开斗笠和身体。实体扇面加九根凸起扇骨和圆扇钉，保持简洁。用短小的 Three.js 脚本和循环建模，保证单体连接。") :
      fan ?
      QStringLiteral("把熊猫手中的剑换成一把精致的中式竹骨折扇。手和身体保持不变。扇柄穿过原握点，扇钉在拳头左下方，扇面朝画面左上方展开，避开手腕、身体、地面和斗笠。正面可见竹叶浮雕、扇骨、扇钉和起伏的折痕，所有细节连成一个可打印实体。") :
      guided=="panda-pose" ?
      QStringLiteral("只动正视图画面右边没拿剑的那条手臂。肩取肩甲下的上臂中心，肘取护腕上方，腕取空拳中心。把空拳向胸前抬起约 5 毫米，稍向镜头靠近约 3 毫米。保留披风、另一只手和剑。") :
      guided=="panda-segment" ?
      QStringLiteral("只识别这把剑的剑刃，保留圆形护手和全部剑柄。在护手靠近剑尖的一侧，沿剑刃根部横切。正点取剑刃中段，保护点取握柄。") :
      pose ?
      QStringLiteral("正面看，双臂平伸的人形双拳抱在胸前。每条手臂从躯干外侧根部标肩，中间稍粗处标肘，末端小球中心标腕。目标在胸口中线上左右各半个拳宽多一点，拳心间距约图宽的7%，向镜头前移约图宽的18%。") :
      QStringLiteral("只识别正视图右上方机械臂末端粗大的方形夹爪，在细腕中间横切。保留左边机身和下方整条带剑的手臂。正负点及切线均取正视图。");
    QInputMethodEvent text;
    text.setCommitString(intent);
    QCoreApplication::sendEvent(window,&text);
    QTRY_COMPARE(find("vibePrompt")->property("text").toString(),intent);
    const auto *action = pose || fan ? "vibeGenerate" : "vibeIdentify";
    if (!fan) QVERIFY(!find(action)->isEnabled());
    QVERIFY(click("vibeShareViews"));
    QVERIFY(find("vibeShareViews")->property("checked").toBool());
    capture("-input");
    QVERIFY(click(action));
    QTRY_VERIFY_WITH_TIMEOUT(!vibe->busy(),960000);
    capture("-identified");
    QVERIFY2(vibe->error().isEmpty(),qPrintable(vibe->error()));
    QCOMPARE(project->projectStateFingerprint(),clean);
    if (!live) QCOMPARE(requests,1);
    if (!pose && !fan) {
      QVERIFY(vibe->semanticSelected() && vibe->selectedFaces()>0);
      QCOMPARE(vibe->maskView(),0);
      const auto mask=QImage::fromData(QByteArray::fromBase64(vibe->overlay().section(',',1).toLatin1()));
      QVERIFY(!mask.isNull());
      const auto marked=[&](double x, double y) {
        return qAlpha(mask.pixel(int(x*mask.width()),int(y*mask.height())))>0;
      };
      if (panda) {
        // The blade midsection must be selected, with the pommel and
        // guard preserved in this fixed camera and demonstration file.
        QVERIFY(marked(.222,.80));
        QVERIFY(!marked(.371,.658));
        QVERIFY(!marked(.303,.725));
        qInfo()<<"Sword selection"<<vibe->selectedFaces();
        QVERIFY(clickItemCenter(window,find("vibeView1")));
        QTRY_VERIFY(!vibe->semanticOverlay(1).isEmpty());
        capture("-iso");
        QCOMPARE(project->projectStateFingerprint(),clean);
        return;
      }
      QVERIFY(marked(.64,.274));
      QVERIFY(!marked(.308,.555));
      QVERIFY(!marked(.769,.508));
      QVERIFY(clickItemCenter(window,find("vibeView1")));
      QVERIFY(vibe->semanticSelected() && !vibe->semanticOverlay(1).isEmpty());
      QVERIFY(click("vibeClear"));
      QVERIFY(!vibe->semanticSelected() && !vibe->selectedFaces());
      return;
    }
    if (pose) {
      qInfo()<<"Arm pins"<<vibe->posePins()<<vibe->poseDepth();
      QCOMPARE(vibe->posePins().size(),panda ? 4 : 8);
      QVERIFY(click("vibePosePreview"));
      if (panda && replay) {
        QVERIFY(vibe->busy());
        QVERIFY(click("vibeCancel"));
        QVERIFY(!vibe->busy() && !vibe->ready());
        QVERIFY(!vibe->apply());
        QCOMPARE(project->projectStateFingerprint(),clean);
        QVERIFY(original == project->volumeMeshTriangleMesh(0,volume));
        QVERIFY(click("vibePosePreview"));
      }
      QTRY_VERIFY_WITH_TIMEOUT(!vibe->busy(),60000);
      QCOMPARE(vibe->history().size(),vibe->ready() ? 1 : 0);
    }
    capture("-result");
    QVERIFY2(vibe->ready(),qPrintable(vibe->error()));
    QCOMPARE(project->projectStateFingerprint(),clean);
    if (live && qEnvironmentVariable("OWZX_VIBE_LIVE_REVIEW")=="1") {
      QVERIFY(vibe->canReview());
      QVERIFY(click(compactFan ? "vibeReview" : "vibeAutoReview"));
      QTRY_VERIFY_WITH_TIMEOUT(!vibe->busy(),2880000);
      capture("-review");
      qInfo()<<"Review results"<<vibe->reviewNote()<<vibe->history();
      QVERIFY2(vibe->error().isEmpty(),qPrintable(vibe->error()));
      QVERIFY(!vibe->reviewNote().isEmpty());
    }
    const auto trianglesBefore = project->volumeMeshTriangleMesh(0,volume)->its.indices.size();
    if (panda) {
      for (int view=1;view<=3;++view) {
        QVERIFY(clickItemCenter(window,find(qPrintable(QString("vibeView%1").arg(view)))));
        capture(QString("-view%1").arg(view));
      }
    }
    QVERIFY(clickItemCenter(window,find("vibeApply")));
    const auto resultMesh = project->volumeMeshTriangleMesh(0,volume);
    if (panda) QVERIFY(sibling == project->volumeMeshTriangleMesh(0,1-volume));
    qInfo()<<"Triangle count"<<trianglesBefore<<resultMesh->its.indices.size();
    QVERIFY(resultMesh->stats().manifold());
    QVERIFY(!Slic3r::MeshBoolean::cgal::does_self_intersect(*resultMesh));
    QTRY_VERIFY(project->projectStateFingerprint()!=clean);
    const auto edited = project->projectStateFingerprint();
    editor->undo();
    QVERIFY(original == project->volumeMeshTriangleMesh(0,volume));
    QCOMPARE(project->projectStateFingerprint(),clean);
    editor->redo();
    QCOMPARE(project->projectStateFingerprint(),edited);
    QVERIFY(resultMesh == project->volumeMeshTriangleMesh(0,volume));
    const auto output=qEnvironmentVariable("OWZX_VIBE_OUTPUT");
    if (!output.isEmpty()) {
      QVERIFY(!QFileInfo::exists(output));
      QVERIFY(project->saveProject(output));
      backend_->topbarNewProject();
      loaded.clear();
      QVERIFY(project->loadProject(output));
      QTRY_VERIFY_WITH_TIMEOUT(!loaded.isEmpty(),30000);
      QCOMPARE(project->objectVolumeCount(0),panda ? 2 : 1);
      const auto reopened = project->volumeMeshTriangleMesh(0,volume);
      QCOMPARE(reopened->its.indices.size(),resultMesh->its.indices.size());
      QVERIFY(!Slic3r::MeshBoolean::cgal::does_self_intersect(*reopened));
    }
    return;
  }
  if (sample.isEmpty()) {
    QVERIFY(editor->loadFile(block));
    QTRY_VERIFY_WITH_TIMEOUT(!loaded.isEmpty(), 30000);
    editor->selectObject(0);
    vibe->open();
    QTRY_COMPARE_WITH_TIMEOUT(vibe->focusViews().size(), 4, 15000);
    QVERIFY(!vibe->canReplace());
    vibe->load(QUrl::fromLocalFile(block), 1);
    QVERIFY(!vibe->busy() && !vibe->ready());
    auto *surface = find("vibeSurface");
    QVERIFY(surface && surface->isVisible());
    QTest::qWait(150);
    const auto point = [&](double x, double y) {
      return surface->mapToScene(QPointF(surface->width()*x, surface->height()*y)).toPoint();
    };
    // Rotate through the real pointer path. Both the mask and depth must
    // correspond to the last frame, never an in-flight intermediate camera.
    const auto front = vibe->focusViews().front();
    QTest::mousePress(window, Qt::RightButton, {}, point(.40,.5));
    QTest::mouseMove(window, point(.45,.48));
    QTest::mouseMove(window, point(.58,.54));
    QTest::mouseRelease(window, Qt::RightButton, {}, point(.58,.54));
    QTRY_COMPARE_WITH_TIMEOUT(vibe->focusViews().size(), 5, 15000);
    QTRY_VERIFY_WITH_TIMEOUT(!vibe->orbiting(), 15000);
    QVERIFY(vibe->focusViews().last() != front);
    QTest::mousePress(window, Qt::LeftButton, {}, point(.4,.4));
    QTest::mouseMove(window, point(.6,.4));
    QTest::mouseMove(window, point(.6,.6));
    QTest::mouseRelease(window, Qt::LeftButton, {}, point(.4,.6));
    QTRY_COMPARE(vibe->maskView(), 4);
    QVERIFY(clickItemCenter(window, find("vibeView0")));
    QTRY_COMPARE(vibe->selectedFaces(), 0);
    QTest::mousePress(window, Qt::LeftButton, {}, point(.32,.32));
    QTest::mouseMove(window, point(.68,.32));
    QTest::mouseMove(window, point(.68,.68));
    QTest::mouseMove(window, point(.32,.68));
    QTest::mouseRelease(window, Qt::LeftButton, {}, point(.32,.32));
    QTRY_VERIFY(vibe->selectedFaces() > 0);
    QVERIFY(!vibe->overlay().isEmpty());
    const auto clean = project->projectStateFingerprint();
    auto original = project->volumeMeshTriangleMesh(0,0);
    {
      // Simulated HTTP only. Exercise actual image encoding, response routing,
      // localized geometry, one bounded self-review and a history branch.
      using Runtime = OWzx::NativeAiAgentRuntime;
      Runtime::Config cfg;
      cfg.baseUrl = QStringLiteral("http://localhost:8080/v1");
      auto *rt = vibe->findChild<Runtime *>();
      QVERIFY(rt);
      vibe->configure(cfg);
      const auto reset = qScopeGuard([&] { rt->setRequestSenderForTest({}); vibe->configure({}); });
      QList<QByteArray> requests;
      Runtime::FinishedCallback late;
      rt->setRequestSenderForTest([&](const QUrl &, const auto &, const QByteArray &request,
                                      Runtime::ChunkCallback chunk, Runtime::FinishedCallback done) -> Runtime::AbortCallback {
        requests.append(request);
        if (requests.size() == 5) { late = done; return {}; }
        const auto reply = requests.size() == 2
            ? QStringLiteral(R"({"decision":"revise","reason":"Too shallow","prompt":"Raise 1.7 mm"})")
            : QStringLiteral(R"({"operation":"raise","mm":%1})").arg(requests.size()==3 ? 1.7 : .6);
        const QJsonObject delta{{"content",reply}};
        const QJsonObject choice{{"delta",delta}};
        chunk("data: " + QJsonDocument(QJsonObject{{"choices",QJsonArray{choice}}}).toJson(QJsonDocument::Compact) + "\n\n");
        done(200,{});
        return {};
      });
      vibe->generateWithContext("Surface request",1,true);
      QTRY_VERIFY_WITH_TIMEOUT(!vibe->busy(), 15000);
      QVERIFY2(vibe->ready(),qPrintable(vibe->error()));
      QCOMPARE(requests.size(),1);
      QVERIFY(requests.first().contains("relative depth"));
      QVERIFY(!requests.first().contains("Block20XY"));
      const auto first = vibe->image(0,true);
      vibe->reviewAndRevise(false);
      QCOMPARE(requests.size(),1);
      vibe->reviewAndRevise(true);
      QTRY_VERIFY_WITH_TIMEOUT(!vibe->busy(), 15000);
      QCOMPARE(requests.size(),3);
      QVERIFY(requests[1].contains("Candidate") && requests[1].contains("volume"));
      QVERIFY(requests[2].contains("Raise 1.7 mm"));
      QCOMPARE(vibe->history().size(),2);
      QCOMPARE(vibe->reviewNote(),OWzx::Vibe3DViewModel::tr("新版本尚未评审。"));
      QCOMPARE(vibe->historyIndex(),1);
      vibe->recall(0);
      QCOMPARE(vibe->reviewNote(),QStringLiteral("Too shallow"));
      QCOMPARE(vibe->image(0,true),first);
      vibe->generateWithContext("Different branch",1,false);
      QTRY_VERIFY_WITH_TIMEOUT(!vibe->busy(), 15000);
      QCOMPARE(requests.size(),4);
      QVERIFY(requests.last().contains("Surface request") && !requests.last().contains("Raise 1.7 mm"));
      QVERIFY(!requests.last().contains("base64"));
      QCOMPARE(vibe->history().size(),3);
      vibe->generateWithContext("Cancel",1,false);
      QVERIFY(vibe->busy() && !vibe->apply() && late);
      vibe->cancel();
      late(500,"cancelled");
      QCoreApplication::processEvents();
      QVERIFY(!vibe->ready() && !vibe->busy() && vibe->error().isEmpty());
      QCOMPARE(project->projectStateFingerprint(),clean);
      // A lower scored revision must be kept for comparison, while the
      // previous higher quality draft stays selected and the project is clean.
      vibe->recall(0);
      const auto best = vibe->candidateSerial();
      int turns = 0;
      rt->setRequestSenderForTest([&](const QUrl &, const auto &, const QByteArray &request,
                      Runtime::ChunkCallback chunk, Runtime::FinishedCallback done) -> Runtime::AbortCallback {
        ++turns;
        const auto text = turns==1
          ? QStringLiteral(R"({"decision":"revise","reason":"Too small","score":78,"issues":["Depth"],"prompt":"Raise more"})")
          : turns==2 ? QStringLiteral(R"({"operation":"raise","mm":2.3})")
          : QStringLiteral(R"({"decision":"revise","reason":"Too high","score":46,"issues":["Height"],"prompt":"Raise less"})");
        const QJsonObject choice{{"delta",QJsonObject{{"content",text}}}};
        chunk("data: " + QJsonDocument(QJsonObject{{"choices",QJsonArray{choice}}}).toJson(QJsonDocument::Compact) + "\n\n");
        done(200,{});
        return {};
      });
      vibe->autoReview(false);
      QCOMPARE(turns,0);
      vibe->autoReview(true);
      QVERIFY(vibe->busy() && !vibe->apply());
      QTRY_VERIFY_WITH_TIMEOUT(!vibe->busy(),30000);
      QCOMPARE(turns,3);
      QCOMPARE(vibe->history().size(),4);
      QCOMPARE(vibe->candidateSerial(),best);
      QCOMPARE(vibe->image(0,true),first);
      QVERIFY(vibe->reviewNote().contains("78/100"));
      vibe->recall(3);
      QVERIFY(vibe->reviewNote().contains("46/100") && vibe->reviewNote().contains("Too high"));
      QVERIFY(!vibe->reviewNote().contains("78/100"));
      vibe->recall(0);
      QCOMPARE(vibe->candidateSerial(),best);
      QVERIFY(!vibe->reviewNote().contains("46/100"));
      QCOMPARE(project->projectStateFingerprint(),clean);
      vibe->autoReview(true);
      vibe->cancel();
      QTest::qWait(150);
      QCOMPARE(turns,3);
      QCOMPARE(vibe->candidateSerial(),best);
      QVERIFY(!vibe->busy());
      QCOMPARE(project->projectStateFingerprint(),clean);
      vibe->select(0);
      QVERIFY(vibe->history().isEmpty());
      QTRY_COMPARE_WITH_TIMEOUT(vibe->focusViews().size(),4,15000);
      vibe->lasso(0,{QPointF(.32,.32),QPointF(.68,.32),QPointF(.68,.68),QPointF(.32,.68)});
      QVERIFY(vibe->selectedFaces()>0);
    }
    if (qEnvironmentVariableIsSet("OWZX_VIBE_MATRIX")) {
      const int lang = settings->languageIndex(), theme = settings->themeIndex();
      const auto size = window->size();
      const auto link = connect(backend_, &BackendContext::languageChanged,
                                engine_, &QQmlApplicationEngine::retranslate);
      const auto reset = qScopeGuard([&] {
        settings->setLanguageIndex(lang);
        settings->setThemeIndex(theme);
        window->resize(size);
        disconnect(link);
      });
      window->resize(1100,720);
      for (int l=0; l<6; ++l) {
        settings->setLanguageIndex(l);
        QTRY_COMPARE(settings->languageIndex(),l);
        for (int i : {0,1}) {
          settings->setThemeIndex(i);
          QTRY_COMPARE(settings->themeIndex(),i);
          QTest::qWait(180);
          QVERIFY(find("vibeSculpt")->isVisible());
          QVERIFY(window->grabWindow().save(QDir(shotsDir_).filePath(
              QStringLiteral("vibe-%1-%2.png").arg(l).arg(i))));
        }
      }
    }
    if (qEnvironmentVariableIsSet("OWZX_VIBE_TEST_SANDBOX")) {
      using Runtime = OWzx::NativeAiAgentRuntime;
      Runtime::Config cfg;
      cfg.baseUrl = QStringLiteral("http://localhost:8080/v1");
      vibe->configure(cfg);
      auto *rt = vibe->findChild<Runtime *>();
      QVERIFY(rt);
      const auto reset = qScopeGuard([&] { rt->setRequestSenderForTest({}); vibe->configure({}); });
      QByteArray body;
      rt->setRequestSenderForTest([&](const QUrl &, const QList<QPair<QByteArray,QByteArray>> &,
                     const QByteArray &request, Runtime::ChunkCallback chunk, Runtime::FinishedCallback done) -> Runtime::AbortCallback {
        body = request;
        chunk(R"(data: {"choices":[{"delta":{"content":"{\"operation\":\"raise\",\"mm\":1.2}"}}]})" "\n\n");
        done(200, {});
        return {};
      });
      find("vibePrompt")->setProperty("text", QStringLiteral("Raise 1.2 mm"));
      QTest::qWait(120);
      QVERIFY(clickItemCenter(window, find("vibeGenerate")));
      QTRY_VERIFY_WITH_TIMEOUT(!vibe->busy(), 30000);
      QVERIFY2(vibe->ready(),qPrintable(vibe->error()));
      QVERIFY(body.contains("brush stroke") && !body.contains("\"tools\""));
      QVERIFY(clickItemCenter(window, find("vibeCancel")));
      QTRY_VERIFY(!vibe->ready());
      QVERIFY(vibe->selectedFaces() > 0);
    }
    QTest::qWait(100);
    if (!shotsDir_.isEmpty())
      QVERIFY(window->grabWindow().save(QDir(shotsDir_).filePath("selected.png")));
    QVERIFY(clickItemCenter(window, find("vibeSculpt")));
    QTRY_VERIFY_WITH_TIMEOUT(!vibe->busy(), 30000);
    QVERIFY2(vibe->ready(), qPrintable(vibe->error()));
    QCOMPARE(project->projectStateFingerprint(), clean);
    QTest::qWait(150);
    if (!shotsDir_.isEmpty())
      QVERIFY(window->grabWindow().save(QDir(shotsDir_).filePath("sculpt.png")));
    QVERIFY(clickItemCenter(window, find("vibeApply")));
    QTRY_VERIFY(original != project->volumeMeshTriangleMesh(0,0));
    const auto sculpted = project->projectStateFingerprint();
    editor->undo();
    QCOMPARE(project->projectStateFingerprint(), clean);
    editor->redo();
    QCOMPARE(project->projectStateFingerprint(), sculpted);
    QTemporaryDir sculptDir;
    QVERIFY(sculptDir.isValid());
    const auto file = sculptDir.filePath("relief.3mf");
    QVERIFY(project->saveProject(file));
    const auto exportPath = qEnvironmentVariable("OWZX_VIBE_SCULPT_OUTPUT");
    if (!exportPath.isEmpty()) QVERIFY(QFile::copy(file, exportPath));
    backend_->topbarNewProject();
    loaded.clear();
    QVERIFY(project->loadProject(file));
    QTRY_VERIFY_WITH_TIMEOUT(!loaded.isEmpty(), 30000);
    editor->rebuildAndNotify();
    QCOMPARE(project->objectVolumeCount(0),1);
    QVERIFY(project->volumeMeshTriangleMesh(0,0)->stats().min.y() < original->stats().min.y()-.3);
    editor->selectObject(0);
    QTRY_VERIFY(!find("vibeCancel") || !find("vibeCancel")->isVisible());
    vibe->open();
    vibe->clearMask();
    QCOMPARE(vibe->selectedFaces(), 0);
    QTRY_VERIFY(find("vibeCancel") && find("vibeCancel")->isVisible());
    QTest::keyClick(window, Qt::Key_Escape);
    QTRY_VERIFY(!find("vibeCancel") || !find("vibeCancel")->isVisible());
    QVERIFY(project->addPrimitive(0, 1, 0));
  } else {
    QVERIFY(project->loadProject(sample + "/F-Panda.3mf"));
    QTRY_VERIFY_WITH_TIMEOUT(!loaded.isEmpty(), 30000);
  }
  editor->rebuildAndNotify();
  QCOMPARE(project->objectVolumeCount(0), 2);
  editor->selectVolumeBySource(0, 1);
  settings->setProperty("aiEnabled", true);
  QTRY_VERIFY(find("topbarAiToggle")->isVisible());
  QVERIFY(clickItemCenter(window, find("topbarAiToggle")));
  QTRY_VERIFY(find("vibeEntry") && find("vibeEntry")->isVisible());
  QTest::qWait(250);
  if (sample.isEmpty()) {
    using Runtime = OWzx::NativeAiAgentRuntime;
    auto *chat = backend_->findChild<Runtime *>(QString(), Qt::FindDirectChildrenOnly);
    QVERIFY(chat);
    const auto previousUrl = settings->aiBaseUrl(), previousModel = settings->aiModel();
    const auto previousProtocol = settings->aiProtocol();
    settings->setAiProtocol("openai");
    settings->setAiBaseUrl("http://localhost:8080/v1");
    settings->setAiModel("chat-route-test");
    const auto restore = qScopeGuard([&] {
      chat->setRequestSenderForTest({});
      settings->setAiBaseUrl(previousUrl);
      settings->setAiModel(previousModel);
      settings->setAiProtocol(previousProtocol);
    });
    auto *setup = qobject_cast<OWzx::LocalAiViewModel *>(backend_->localAi());
    QVERIFY(setup);
    if (setup->engineInstallSupported()) {
      QTemporaryDir empty;
      QVERIFY(empty.isValid());
      const auto previous = qgetenv("OWZX_TRIPOSR_HOME");
      const auto restoreHome = qScopeGuard([&] {
        if (previous.isNull()) qunsetenv("OWZX_TRIPOSR_HOME");
        else qputenv("OWZX_TRIPOSR_HOME", previous);
      });
      qputenv("OWZX_TRIPOSR_HOME", empty.path().toUtf8());
      QString stopped;
      setup->ensureEngine("triposr", [&](const QString &reason) { stopped = reason; });
      QTRY_VERIFY(find("acceptEngineInstall") && find("acceptEngineInstall")->isVisible());
      QVERIFY(!setup->installingEngine());
      QVERIFY(clickItemCenter(window, find("cancelEngineInstall")));
      QTRY_VERIFY(!stopped.isEmpty());
      QVERIFY(!setup->installingEngine());
      QVERIFY(setup->pendingEngine().isEmpty());
    }
    const auto before = project->projectStateFingerprint();
    for (const auto &mode : QStringList{"pose", "sculpt", "replace", "image"}) {
      int calls = 0;
      chat->setRequestSenderForTest([&](const QUrl &, const auto &, const QByteArray &,
                Runtime::ChunkCallback chunk, Runtime::FinishedCallback done) -> Runtime::AbortCallback {
        ++calls;
        chunk(QByteArray(R"(data: {"choices":[{"delta":{"tool_calls":[{"index":0,"id":"v1","type":"function","function":{"name":"open_vibe_editor","arguments":"{\"mode\":\"MODE\",\"prompt\":\"edit selected mesh\"}"}}]}}]})").replace("MODE", mode.toUtf8()) + "\n\ndata: [DONE]\n\n");
        done(200,{});
        return {};
      });
      auto *input = find("aiComposerInput");
      QVERIFY(input && input->isEnabled());
      QVERIFY(clickItemCenter(window, input));
      QInputMethodEvent inputText;
      inputText.setCommitString("edit selected mesh");
      QCoreApplication::sendEvent(window, &inputText);
      QTRY_COMPARE(input->property("text").toString(), "edit selected mesh");
      QTest::keyClick(window, Qt::Key_Return);
      QTRY_VERIFY(find("vibeTools") && find("vibeTools")->isVisible());
      QCOMPARE(calls, 1);
      QCOMPARE(vibe->chatMode(), mode);
      QTRY_COMPARE(find("vibePrompt")->property("text").toString(), "edit selected mesh");
      QCOMPARE(find("vibeTools")->property("poseMode").toBool(), mode == "pose");
      QCOMPARE(find("vibeTools")->property("brushMode").toBool(), mode == "sculpt");
      QCOMPARE(find("vibeTools")->property("replace").toBool(), mode == "replace" || mode == "image");
      QVERIFY(!vibe->ready());
      QCOMPARE(project->projectStateFingerprint(), before);
      QTest::keyClick(window, Qt::Key_Escape);
      QTRY_VERIFY(!find("vibeTools") || !find("vibeTools")->isVisible());
      QTRY_VERIFY(vibe->chatMode().isEmpty());
    }
  }
  QVERIFY(clickItemCenter(window, find("vibeEntry")));
  QTRY_COMPARE(vibe->index(), 1);
  const auto sibling = project->volumeMeshTriangleMesh(0, 0);
  const auto original = project->volumeMeshTriangleMesh(0, 1);
  QTRY_COMPARE_WITH_TIMEOUT(vibe->focusViews().size(), 4, 30000);
  if (!sample.isEmpty()) QVERIFY(vibe->hasContact());
  const auto revision = project->projectStateFingerprint();
  auto *discard = find("vibeCancel");
  auto *apply = find("vibeApply");
  QVERIFY(discard && apply);
  QTRY_VERIFY(apply->isVisible() && !apply->isEnabled());
  const auto hitArea = [](QQuickItem *item) {
    return QRectF(item->position(), item->size());
  };
  const auto discardArea = hitArea(discard), applyArea = hitArea(apply);
  QVERIFY(!discardArea.isEmpty() && !applyArea.isEmpty() && !discardArea.intersects(applyArea));
  QSignalSpy discarded(discard, SIGNAL(clicked()));
  QSignalSpy applied(apply, SIGNAL(clicked()));
  // Inject only the HTTP response. Exercise the real prompt, native parser,
  // restricted Three.js process, STL reader and preview worker.
  if (qEnvironmentVariableIsSet("OWZX_VIBE_TEST_SANDBOX")) {
    using Runtime = OWzx::NativeAiAgentRuntime;
    auto *runtime = vibe->findChild<Runtime *>();
    QVERIFY(runtime);
    Runtime::Config cfg;
    cfg.baseUrl = QStringLiteral("http://localhost:8080/v1");
    cfg.model = QStringLiteral("vibe-test");
    vibe->configure(cfg);
    QByteArray request;
    const auto clearSender = qScopeGuard([&] { runtime->setRequestSenderForTest({}); });
    runtime->setRequestSenderForTest(
        [&](const QUrl &, const QList<QPair<QByteArray, QByteArray>> &,
            const QByteArray &payload, Runtime::ChunkCallback chunk,
            Runtime::FinishedCallback done) -> Runtime::AbortCallback {
          request = payload;
          chunk(R"(data: {"choices":[{"delta":{"content":"{\"name\":\"Grip\",\"script\":\"const Y_UP = false; const PARAMS = {}; const RESULT = new THREE.Group(); RESULT.add(new THREE.Mesh(new THREE.BoxGeometry(8, 12, 18)));\"}"}}]})" "\n\n");
          done(200, {});
          return {};
        });
    auto *prompt = find("vibePrompt");
    QVERIFY(prompt && prompt->isVisible());
    if (!shotsDir_.isEmpty()) {
      QTest::qWait(150);
      QVERIFY(window->grabWindow().save(QDir(shotsDir_).filePath("vibe-input.png")));
    }
    prompt->setProperty("text", QStringLiteral("Design a grip"));
    QVERIFY(clickItemCenter(window, find("vibeGenerate")));
    QTRY_VERIFY_WITH_TIMEOUT(!vibe->busy(), 30000);
    QVERIFY(request.contains("Design a grip"));
    QVERIFY(request.contains(vibe->size().toUtf8()));
    QVERIFY(!request.contains("\"tools\""));
    QVERIFY2(vibe->ready(), qPrintable(vibe->error()));
    QCOMPARE(vibe->candidate(), QStringLiteral("Grip"));
    QVERIFY(clickItemCenter(window, discard));
    QTRY_VERIFY(!vibe->ready());
    QCOMPARE(discarded.count(), 1);
    QCOMPARE(applied.count(), 0);
    QVERIFY(original == project->volumeMeshTriangleMesh(0, 1));
    QCOMPARE(project->projectStateFingerprint(), revision);
    vibe->configure({});
  }
  // Strictly opt in: the host gate never contacts an online model. Restrict
  // this experiment to the exact public-facing demonstration mesh.
  if (qEnvironmentVariable("OWZX_VIBE_LIVE_ASTRA") == QStringLiteral("1")) {
    QFile fixture(sample + "/F-Panda.3mf");
    QVERIFY(!sample.isEmpty() && fixture.open(QIODevice::ReadOnly));
    QCOMPARE(QCryptographicHash::hash(fixture.readAll(), QCryptographicHash::Sha256).toHex(),
             QByteArray("9c3b2f5bc5ecea03a5c995dd1d56159dbb744452a22f601038ecb4490d988feb"));
    QVERIFY(!qEnvironmentVariableIsSet("OWZX_VIBE_TEST_SANDBOX"));
    OWzx::NativeAiAgentRuntime::Config cfg;
    cfg.protocol = OWzx::AiApiProtocol::CliCodex;
    cfg.baseUrl.clear();
    cfg.model = QStringLiteral("gpt-6.3-astra");
    vibe->configure(cfg);
    QCOMPARE(vibe->model(),QStringLiteral("gpt-6.3-astra · High"));
    QVERIFY(vibe->hasContact());
    const auto output = qEnvironmentVariable("OWZX_VIBE_OUTPUT");
    QVERIFY(!output.isEmpty() && !QFileInfo::exists(output));
    const bool refine = qEnvironmentVariable("OWZX_VIBE_REFINE_FAN") == QStringLiteral("1");
    if (refine) {
      QFile fan(sample + "/Bamboo Fan.stl");
      QVERIFY(fan.open(QIODevice::ReadOnly));
      QCOMPARE(QCryptographicHash::hash(fan.readAll(), QCryptographicHash::Sha256).toHex(),
               QByteArray("73fa5b03224a8854a1e12cf09079f0fbba857d83e0a6bc24847a4263fd56455c"));
      vibe->load(QUrl::fromLocalFile(fan.fileName()), 2);
      QTRY_VERIFY_WITH_TIMEOUT(!vibe->busy(), 30000);
      QVERIFY2(vibe->ready(), qPrintable(vibe->error()));
    }
    auto intent = QStringLiteral(
        "把熊猫手中的剑换成一把精致的中式竹骨折扇。保持手和全身不变，扇面完全展开，"
        "有清晰的扇骨、扇钉、边饰和竹叶浮雕。握柄放在原握点，扇面向画面左上方展开，"
        "避开身体和地面，正面可见。所有细节连成一个可打印的实体。");
    if (refine)
      intent += QStringLiteral("请基于后四张图的第一版改进。扇柄应穿过拳心，避免插在袖口。"
          "扇钉向左下方移动些，扇面整体向画面左侧倾斜，扇缘与斗笠之间清楚留白。"
          "保留竹叶浮雕、折痕和包边，优先可靠连接。");
    vibe->generateWithContext(intent,2,true);
    QTRY_VERIFY_WITH_TIMEOUT(!vibe->busy(), 960000);
    QVERIFY2(vibe->ready(), qPrintable(vibe->error()));
    QCOMPARE(project->projectStateFingerprint(),revision);
    auto capture = [&](const QString &file) {
      QTest::qWait(200);
      if (!shotsDir_.isEmpty()) QVERIFY(window->grabWindow().save(QDir(shotsDir_).filePath(file)));
    };
    QCOMPARE(vibe->history().size(), refine ? 2 : 1);
    capture(refine ? QStringLiteral("astra-refined.png") : QStringLiteral("astra-first.png"));
    if (qEnvironmentVariable("OWZX_VIBE_LIVE_REVIEW") == QStringLiteral("1")) {
      vibe->reviewAndRevise(true);
      QTRY_VERIFY_WITH_TIMEOUT(!vibe->busy(), 1920000);
      QVERIFY2(vibe->ready() && vibe->error().isEmpty(), qPrintable(vibe->error()));
      QVERIFY(!vibe->reviewNote().isEmpty());
      qInfo() << "Astra review" << vibe->reviewNote() << "drafts" << vibe->history().size();
      capture(QStringLiteral("astra-reviewed.png"));
    }
    QVERIFY(clickItemCenter(window,apply));
    QTRY_VERIFY(original != project->volumeMeshTriangleMesh(0,1));
    QVERIFY(sibling == project->volumeMeshTriangleMesh(0,0));
    const auto newMesh = project->volumeMeshTriangleMesh(0,1);
    qInfo() << "Astra generated triangles" << newMesh->its.indices.size();
    QVERIFY(newMesh->stats().manifold());
    editor->undo();
    QCOMPARE(project->projectStateFingerprint(),revision);
    editor->redo();
    QVERIFY(newMesh == project->volumeMeshTriangleMesh(0,1));
    QVERIFY(project->saveProject(output));
    backend_->topbarNewProject();
    loaded.clear();
    QVERIFY(project->loadProject(output));
    QTRY_VERIFY_WITH_TIMEOUT(!loaded.isEmpty(),30000);
    QCOMPARE(project->objectVolumeCount(0),2);
    QCOMPARE(project->volumeMeshTriangleMesh(0,1)->its.indices.size(),newMesh->its.indices.size());
    return;
  }
  const auto reference = qEnvironmentVariable("OWZX_VIBE_RECONSTRUCT_IMAGE");
  if (!reference.isEmpty()) {
    QVERIFY(vibe->reconstructionAvailable());
    vibe->reconstruct(QUrl::fromLocalFile(reference), 1, false);
    QTRY_VERIFY_WITH_TIMEOUT(!vibe->busy(), 120000);
    QVERIFY2(vibe->ready(),qPrintable(vibe->error()));
    QVERIFY(!vibe->image(0,true).isEmpty());
    if (!shotsDir_.isEmpty()) {
      QTest::qWait(160);
      QVERIFY(window->grabWindow().save(QDir(shotsDir_).filePath("reconstructed.png")));
    }
    QCOMPARE(project->projectStateFingerprint(),revision);
    vibe->cancel();
  }
  const auto url = QUrl::fromLocalFile(sample.isEmpty() ? block : sample + "/Bamboo Fan.stl");
  vibe->load(QUrl::fromLocalFile(QStringLiteral("/not-an-stl.txt")), false);
  QVERIFY(!vibe->error().isEmpty() && !vibe->apply());
  vibe->load(url, sample.isEmpty() ? 1 : 2);
  QVERIFY(vibe->busy());
  vibe->cancel();
  QVERIFY(!vibe->ready() && !vibe->apply());
  vibe->load(url, sample.isEmpty() ? 1 : 2);
  QTRY_VERIFY_WITH_TIMEOUT(!vibe->busy(), 30000);
  QVERIFY2(vibe->ready(), qPrintable(vibe->error()));
  QVERIFY(original == project->volumeMeshTriangleMesh(0, 1));
  QCOMPARE(project->projectStateFingerprint(), revision);
  for (int i = 0; i < 4; ++i) {
    QVERIFY(!vibe->image(i, false).isEmpty());
    QVERIFY(!vibe->image(i, true).isEmpty());
  }
  QVERIFY(vibe->image(0, false) != vibe->image(0, true));
  QTest::qWait(200);
  QVERIFY(apply->isEnabled());
  QCOMPARE(hitArea(discard), discardArea);
  QCOMPARE(hitArea(apply), applyArea);
  if (!shotsDir_.isEmpty())
    QVERIFY(window->grabWindow().save(QDir(shotsDir_).filePath("vibe.png")));
  QVERIFY(clickItemCenter(window, find("vibeCompare")));
  QVERIFY(clickItemCenter(window, find("vibeView1")));
  QVERIFY(clickItemCenter(window, find("vibeApply")));
  QCOMPARE(applied.count(), 1);
  QTRY_VERIFY(original != project->volumeMeshTriangleMesh(0, 1));
  const auto replacement = project->volumeMeshTriangleMesh(0, 1);
  const auto name = project->objectVolumeName(0, 1);
  QCOMPARE(name, QFileInfo(url.toLocalFile()).completeBaseName());
  QVERIFY(sibling == project->volumeMeshTriangleMesh(0, 0));
  const auto updated = project->projectStateFingerprint();
  QVERIFY(updated != revision);
  editor->undo();
  QVERIFY(original == project->volumeMeshTriangleMesh(0, 1));
  QCOMPARE(project->projectStateFingerprint(), revision);
  editor->redo();
  QVERIFY(replacement == project->volumeMeshTriangleMesh(0, 1));
  QCOMPARE(project->projectStateFingerprint(), updated);
  QVERIFY(sibling == project->volumeMeshTriangleMesh(0, 0));

  if (sample.isEmpty()) {
    // The default synthetic scene exercises the actual Apply click above.
    // Delete its host, unwind both actions, then replay both consecutively.
    const auto host = project->undoObjectId(0);
    editor->deleteObject(0);
    QCOMPARE(project->modelCount(), 0);
    editor->undo();
    QCOMPARE(project->modelCount(), 1);
    QCOMPARE(project->undoObjectId(0), host);
    QCOMPARE(project->projectStateFingerprint(), updated);
    editor->undo();
    QCOMPARE(project->projectStateFingerprint(), revision);
    QVERIFY(project->volumeMeshTriangleMesh(0, 1) == original);
    QVERIFY(project->volumeMeshTriangleMesh(0, 0) == sibling);
    editor->redo();
    QCOMPARE(project->projectStateFingerprint(), updated);
    QVERIFY(project->volumeMeshTriangleMesh(0, 1) == replacement);
    QVERIFY(project->volumeMeshTriangleMesh(0, 0) == sibling);
    editor->redo();
    QCOMPARE(project->modelCount(), 0);
    editor->undo();
    QCOMPARE(project->projectStateFingerprint(), updated);
  }

  QTemporaryDir tmp;
  QVERIFY(tmp.isValid());
  const auto path = tmp.filePath("Vibe.3mf");
  QVERIFY(project->saveProject(path));
  const auto output = qEnvironmentVariable("OWZX_VIBE_OUTPUT");
  if (!output.isEmpty())
    QVERIFY(QFile::copy(path, output));
  backend_->topbarNewProject();
  loaded.clear();
  QVERIFY(project->loadProject(path));
  QTRY_VERIFY_WITH_TIMEOUT(!loaded.isEmpty(), 30000);
  editor->rebuildAndNotify();
  QCOMPARE(project->objectVolumeCount(0), 2);
  QCOMPARE(project->objectVolumeName(0, 1), name);
  editor->selectVolumeBySource(0, 1);
  vibe->open();
  QCOMPARE(vibe->index(), 1);
  vibe->load(url, true);
  QVERIFY(vibe->busy());
  backend_->topbarNewProject();
  QTRY_VERIFY(!vibe->busy());
  QVERIFY(!vibe->ready() && !vibe->apply());
  if (sample.isEmpty()) {
    // Interpenetrating closed shells cannot be repaired by a local flip.
    // Local tools must stay unavailable, but replacing the whole volume
    // with a valid accessory must still work and undo to the exact source.
    QTest::keyClick(window, Qt::Key_Escape);
    QTRY_VERIFY(!find("vibeCancel") || !find("vibeCancel")->isVisible());
    const auto invalid = tmp.filePath("intersecting.stl");
    auto mesh = Slic3r::make_cube(20,20,20);
    auto other = mesh;
    other.translate(5,5,5);
    mesh.merge(other);
    QVERIFY(mesh.write_binary(invalid.toStdString().c_str()));
    loaded.clear();
    QVERIFY(editor->loadFile(invalid));
    QTRY_VERIFY_WITH_TIMEOUT(!loaded.isEmpty(),30000);
    QVERIFY(project->addPrimitive(0,1,0));
    editor->rebuildAndNotify();
    editor->selectVolumeBySource(0,0);
    const auto broken = project->volumeMeshTriangleMesh(0,0);
    const auto before = project->projectStateFingerprint();
    vibe->open();
    QTRY_COMPARE_WITH_TIMEOUT(vibe->focusViews().size(),4,15000);
    QVERIFY(!vibe->surfaceReady() && !vibe->repairedSurface() && vibe->canReplace());
    QVERIFY(clickItemCenter(window,find("vibeBrushMode")));
    QTRY_VERIFY(find("vibeSurfaceStatus")->isVisible());
    const auto warning = OWzx::Vibe3DViewModel::tr("此网格无法安全地局部编辑，请先修复模型。");
    QCOMPARE(find("vibeSurfaceStatus")->property("text").toString(),warning);
    QVERIFY(!find("vibeSculpt")->isEnabled());
    vibe->lasso(0,{QPointF(.3,.3),QPointF(.7,.3),QPointF(.7,.7),QPointF(.3,.7)});
    QCOMPARE(vibe->selectedFaces(),0);
    QCOMPARE(vibe->error(),warning);
    QVERIFY(clickItemCenter(window,find("vibeReplaceMode")));
    QTRY_VERIFY(find("vibeLoad")->isEnabled());
    vibe->load(QUrl::fromLocalFile(block),1);
    QTRY_VERIFY_WITH_TIMEOUT(!vibe->busy(),15000);
    QVERIFY2(vibe->ready(),qPrintable(vibe->error()));
    QCOMPARE(project->projectStateFingerprint(),before);
    QVERIFY(clickItemCenter(window,find("vibeApply")));
    QTRY_VERIFY(project->volumeMeshTriangleMesh(0,0)!=broken);
    editor->undo();
    QVERIFY(project->volumeMeshTriangleMesh(0,0)==broken);
    QCOMPARE(project->projectStateFingerprint(),before);
  }
  QVERIFY2(errors.messages().isEmpty(), qPrintable(errors.messages().join('\n')));
}

void QmlInteractiveUiTests::optionalLocalAiAndCloud()
{
  QmlScriptErrorCapture errors;
  auto *settings = qobject_cast<SettingsViewModel *>(backend_->settingsViewModel());
  auto *local = qobject_cast<OWzx::LocalAiViewModel *>(backend_->localAi());
  auto *ai = backend_->aiViewModel();
  QVERIFY(settings && local && ai);
  const auto previous = settings->prefCategory();
  const auto language = settings->languageIndex();
  const auto translationLink = connect(backend_, &BackendContext::languageChanged,
                                       engine_, &QQmlApplicationEngine::retranslate);
  const auto oldLocal = settings->aiLocal();
  const auto oldModel = settings->aiLocalModel();
  const auto enabled = settings->aiEnabled();
  auto *window = loadMainWindow();
  QVERIFY(window);
  const auto cleanup = qScopeGuard([&] {
    settings->setLanguageIndex(language);
    disconnect(translationLink);
    settings->setAiEnabled(false);
    settings->setAiLocal(oldLocal);
    settings->setAiLocalModel(oldModel);
    settings->setAiEnabled(enabled);
    settings->setPrefCategory(previous);
    window->setProperty("aiChatOpen", false);
    releaseMainWindow(window);
  });
  const auto find = [&](const char *name) {
    return namedVisualChild(window->contentItem(), QString::fromLatin1(name));
  };
  const auto screenshot = [&](const QString &name) {
    QTest::qWait(160);
    return shotsDir_.isEmpty() || window->grabWindow().save(QDir(shotsDir_).filePath(name + ".png"));
  };
  settings->setAiEnabled(false);
  settings->setAiLocal(false);
  settings->setPrefCategory(9);
  backend_->showPreferencesDialog();
  QTRY_VERIFY(find("aiSourceCombo") && find("aiSourceCombo")->isVisible());
  const auto cloudUrl = settings->aiBaseUrl();
  const auto cloudModel = settings->aiModel();
  QVERIFY(find("aiApiKeyInput")->isVisible());
  QVERIFY(QMetaObject::invokeMethod(find("aiSourceCombo"), "activated", Q_ARG(int, 1)));
  QTRY_VERIFY(settings->aiLocal());
  QVERIFY(!find("aiApiKeyInput")->isVisible());
  QVERIFY(!find("aiEndpointInput")->isVisible());
  QVERIFY(find("localModelCombo")->isVisible());
  settings->setLanguageIndex(1);
  QTRY_COMPARE(find("aiSourceCombo")->property("displayText").toString(),
               QStringLiteral("Local model (on demand)"));
  QVERIFY(screenshot("ai-local-en"));
  settings->setLanguageIndex(qEnvironmentVariableIsSet("OWZX_LOCAL_AI_TEST_EN") ? 1 : 0);
  QVERIFY(!find("localModelDownload")->isVisible());
  QVERIFY(!local->busy() && !local->ready());
  QVERIFY(QMetaObject::invokeMethod(find("localModelCombo"), "activated", Q_ARG(int, 1)));
  QCOMPARE(settings->aiLocalModel(), QStringLiteral("qwen2.5-coder:1.5b"));
  QVERIFY(QMetaObject::invokeMethod(find("aiSourceCombo"), "activated", Q_ARG(int, 0)));
  QCOMPARE(settings->aiBaseUrl(), cloudUrl);
  QCOMPARE(settings->aiModel(), cloudModel);
  QVERIFY(find("aiApiKeyInput")->isVisible());
  QVERIFY(screenshot("ai-cloud"));

  // Optional live run uses an explicitly prepared private test store. No
  // request to a user's daemon or public registry is needed by normal CTest.
  const auto prepared = qEnvironmentVariable("OWZX_LOCAL_AI_TEST_DIR");
  if (!prepared.isEmpty()) {
    const auto model = OWzx::LocalAi::catalog().first();
    QVERIFY(OWzx::LocalAi::installed(prepared, model));
    const auto root = OWzx::LocalAi::defaultRoot();
    QVERIFY(QStandardPaths::isTestModeEnabled());
    QVERIFY(!QFileInfo::exists(root));
    QVERIFY(QDir().mkpath(QFileInfo(root).absolutePath()));
    QVERIFY(QFile::link(prepared, root));
    QVERIFY(QMetaObject::invokeMethod(find("aiSourceCombo"), "activated", Q_ARG(int, 1)));
    QVERIFY(QMetaObject::invokeMethod(find("localModelCombo"), "activated", Q_ARG(int, 0)));
    QVERIFY(clickItemCenter(window, find("aiEnabledSwitch")));
    QTRY_VERIFY_WITH_TIMEOUT(!local->busy() && !local->checkingCad(), 30000);
    QVERIFY(screenshot("ai-local"));
    QVERIFY2(local->ready(), qPrintable(local->status()));
    const auto loadedEndpoint = local->endpoint();
    const int savedLanguage = settings->languageIndex();
    settings->setLanguageIndex(0);
    QTRY_COMPARE(find("localModelStatus")->property("text").toString(), QStringLiteral("本地模型已就绪"));
    settings->setLanguageIndex(1);
    QTRY_COMPARE(find("localModelStatus")->property("text").toString(), QStringLiteral("Local model ready"));
    settings->setLanguageIndex(savedLanguage);
    QCOMPARE(local->endpoint(), loadedEndpoint);
    QVERIFY(local->cadReady());
    QVERIFY(ai->property("available").toBool());
    QVERIFY(!ai->property("photoTroubleshootCapable").toBool());
    QTest::keyClick(window, Qt::Key_Escape);
    QTRY_VERIFY(!find("aiSourceCombo") || !find("aiSourceCombo")->isVisible());
    backend_->requestSelectTab(backend_->property("tp3DEditor").toInt());
    QVERIFY(clickItemCenter(window, find("topbarAiToggle")));
    QTRY_VERIFY(find("localAiTask") && find("localAiTask")->isVisible());
    QCOMPARE(find("localAiTask")->property("currentIndex").toInt(), 0);
    QVERIFY(clickItemCenter(window, find("localAiTask")));
    QTest::keyClick(window, Qt::Key_Down);
    QTest::keyClick(window, Qt::Key_Return);
    QTRY_COMPARE(find("localAiTask")->property("currentIndex").toInt(), 1);
    QTRY_VERIFY(find("aiSuggestion0") && find("aiSuggestion0")->isVisible());
    auto *runtime = backend_->findChild<OWzx::NativeAiAgentRuntime *>();
    QVERIFY(runtime && runtime->localOllama());
    QSignalSpy toolDone(runtime, &OWzx::NativeAiAgentRuntime::toolUseFinished);
    QSignalSpy requestError(runtime, &OWzx::NativeAiAgentRuntime::chatError);
    QVERIFY(screenshot("ai-local-before"));
    QVERIFY(clickItemCenter(window, find("aiSuggestion0")));
    QTRY_VERIFY(ai->property("busy").toBool());
    QTRY_VERIFY_WITH_TIMEOUT(!ai->property("busy").toBool(), 210000);
    QVERIFY(screenshot("ai-local-result"));
    QVERIFY2(requestError.isEmpty(), qPrintable(requestError.value(0).value(0).toString()));
    QCOMPARE(toolDone.size(), 1);
    QVERIFY2(toolDone.first()[1].toBool(), qPrintable(toolDone.first()[2].toString().left(1800)));
    auto *cad = qobject_cast<OWzx::CadParametricService *>(backend_->cadParametricService());
    QVERIFY(cad);
    auto rec = cad->recordForObject(0);
    QVERIFY(rec.has_value());
    QCOMPARE(rec->geometry.solidCount, 1);
    QVERIFY(rec->geometry.brepValid);
    QVERIFY(rec->geometry.watertight);
    QVERIFY(!rec->params.isEmpty());
    const auto volume = rec->geometry.volumeMm3;
    qInfo() << "Local CAD" << rec->geometry.sizeMm << volume << rec->params.keys();
    QVERIFY(qAbs(volume - 4222.300526) < 1.0);
    const auto *editor = qobject_cast<EditorViewModel *>(backend_->property("editorViewModel").value<QObject *>());
    QVERIFY(editor);
    QTRY_COMPARE(editor->modelSizeText(), QStringLiteral("40.0 x 40.0 x 4.0 mm"));
    QSignalSpy answer(runtime, &OWzx::NativeAiAgentRuntime::assistantTextChanged);
    QVERIFY(QMetaObject::invokeMethod(ai, "sendMessage", Q_ARG(QString, QStringLiteral("What is PLA? One sentence."))));
    QTRY_VERIFY_WITH_TIMEOUT(!ai->property("busy").toBool(), 90000);
    QVERIFY(!answer.isEmpty() && !answer.last().first().toString().trimmed().isEmpty());
    QCOMPARE(toolDone.size(), 1);
    QVERIFY(requestError.isEmpty());
    QVERIFY(QMetaObject::invokeMethod(ai, "sendMessage", Q_ARG(QString, QStringLiteral("What is PLA?"))));
    QTRY_VERIFY(ai->property("busy").toBool());
    settings->setAiLocal(false);
    QTRY_VERIFY(!ai->property("busy").toBool());
    QVERIFY(!local->ready());
    QVERIFY(!ai->property("available").toBool());
    QTRY_VERIFY_WITH_TIMEOUT(!local->busy(), 8000);
    const auto small = OWzx::LocalAi::catalog().last();
    if (OWzx::LocalAi::installed(prepared, small)) {
      settings->setAiLocalModel(small.name());
      settings->setAiLocal(true);
      QTRY_VERIFY_WITH_TIMEOUT(local->ready() && !local->checkingCad(), 30000);
      answer.clear();
      QVERIFY(QMetaObject::invokeMethod(ai, "sendMessage",
          Q_ARG(QString, QStringLiteral("What is PETG? Answer in one sentence."))));
      QTRY_VERIFY_WITH_TIMEOUT(!ai->property("busy").toBool(), 90000);
      QVERIFY(!answer.isEmpty() && !answer.last().first().toString().trimmed().isEmpty());
      QCOMPARE(toolDone.size(), 1);
      settings->setAiLocal(false);
      QTRY_VERIFY_WITH_TIMEOUT(!local->busy(), 8000);
    }
    cad->closeTimeline(false);
    cad->clearRecords();
    const auto old = backend_->dirtyProjectChoice();
    backend_->setDirtyProjectChoice(2);
    backend_->topbarNewProject();
    backend_->setDirtyProjectChoice(old);
  }
  QVERIFY2(errors.messages().isEmpty(), qPrintable(errors.messages().join(QStringLiteral(" | "))));
}

void QmlInteractiveUiTests::aiEntrySettingsAndKeyboardReturn()
{
  QmlScriptErrorCapture errors;
  auto *settings = backend_->settingsViewModel();
  auto *ai = backend_->aiViewModel();
  QVERIFY(settings && ai);
  QVERIFY(!settings->property("aiEnabled").toBool());
  QVERIFY(settings->property("aiApiKey").toString().isEmpty());
  const auto previous = settings->property("prefCategory");
  settings->setProperty("prefCategory", 0);
  auto *window = loadMainWindow();
  QVERIFY(window);
  const auto cleanup = qScopeGuard([&] {
    settings->setProperty("aiEnabled", false);
    settings->setProperty("prefCategory", previous);
    releaseMainWindow(window);
  });
  const auto find = [&](const char *name) {
    return namedVisualChild(window->contentItem(), QString::fromLatin1(name));
  };
  auto *toggle = find("topbarAiToggle");
  QVERIFY(toggle && !toggle->isVisible());
  QTest::keyClick(window, kPreferencesKey, Qt::ControlModifier);
  QTRY_VERIFY(find("preferenceCategory9") && find("preferenceCategory9")->isVisible());
  QVERIFY(clickItemCenter(window, find("preferenceCategory9")));
  QCOMPARE(settings->property("prefCategory").toInt(), 9);
  QVERIFY(clickItemCenter(window, find("aiEnabledSwitch")));
  QTRY_VERIFY(toggle->isVisible());
  QVERIFY(!ai->property("available").toBool());
  QVERIFY(!ai->property("enabled").toBool());
  auto *accessible = QAccessible::queryAccessibleInterface(toggle);
  QVERIFY(accessible);
  QCOMPARE(accessible->role(), QAccessible::Button);
  QCOMPARE(accessible->text(QAccessible::Name), toggle->property("toolTipText").toString());
  QVERIFY(!accessible->text(QAccessible::Name).isEmpty());
  // Leave preferences on another category so the deep link must select AI.
  QVERIFY(clickItemCenter(window, find("preferenceCategory0")));
  QTest::keyClick(window, Qt::Key_Escape);
  QTRY_VERIFY(!find("preferenceCategory0") || !find("preferenceCategory0")->isVisible());
  QVERIFY(clickItemCenter(window, toggle));
  QTRY_VERIFY(find("aiMissingKeyCard") && find("aiMissingKeyCard")->isVisible());
  auto *guide = find("aiOpenPreferencesButton");
  QVERIFY(guide);
  QTRY_VERIFY(guide->hasActiveFocus());
  if (!shotsDir_.isEmpty())
    QVERIFY(window->grabWindow().save(QDir(shotsDir_).filePath(QStringLiteral("ai-guide.png"))));
  QTest::keyClick(window, Qt::Key_Space);
  QTRY_VERIFY(find("aiApiKeyInput") && find("aiApiKeyInput")->isVisible());
  QCOMPARE(settings->property("prefCategory").toInt(), 9);
  QTest::keyClick(window, Qt::Key_Escape);
  QTRY_VERIFY(guide->hasActiveFocus());
  QTest::keyClick(window, Qt::Key_Escape);
  QTRY_VERIFY(!window->property("aiChatOpen").toBool());
  QTRY_VERIFY(toggle->hasActiveFocus());
  QTest::keyClick(window, Qt::Key_Space);
  QTRY_VERIFY(window->property("aiChatOpen").toBool());
  QVERIFY(clickItemCenter(window, find("aiChatCloseButton")));
  QTRY_VERIFY(toggle->hasActiveFocus());
  QVERIFY(clickItemCenter(window, find("aiChatEdgeTab")));
  QTRY_VERIFY(window->property("aiChatOpen").toBool());
  QVERIFY(clickItemCenter(window, find("aiOpenPreferencesButton")));
  QTRY_VERIFY(find("aiEnabledSwitch") && find("aiEnabledSwitch")->isVisible());
  QVERIFY(clickItemCenter(window, find("aiEnabledSwitch")));
  QTRY_VERIFY(!window->property("aiChatOpen").toBool());
  QVERIFY(!toggle->isVisible());
  QVERIFY(!find("aiChatEdgeTab")->isVisible());
  QVERIFY(ai->property("messages").toList().isEmpty());
  auto *endpoint = find("aiEndpointInput");
  auto *keyField = find("aiApiKeyInput");
  QVERIFY(endpoint && keyField);
  const auto previousUrl = settings->property("aiBaseUrl");
  const auto restore = qScopeGuard([&] {
    settings->setProperty("aiBaseUrl", previousUrl);
    settings->setProperty("aiApiKey", QString{});
  });
  settings->setProperty("aiApiKey", QStringLiteral("offline-test-key"));
  QTRY_COMPARE(keyField->property("text").toString(), QStringLiteral("offline-test-key"));
  settings->setProperty("aiBaseUrl", QStringLiteral("http://localhost:11434/v1"));
  QTRY_VERIFY(keyField->property("text").toString().isEmpty());
  QCOMPARE(endpoint->property("text"), settings->property("aiBaseUrl"));
  settings->setProperty("aiBaseUrl", QString{});
  QTRY_VERIFY(!keyField->isEnabled());
  QTest::keyClick(window, Qt::Key_Escape);
  QTRY_VERIFY(!find("aiEnabledSwitch") || !find("aiEnabledSwitch")->isVisible());
  QVERIFY2(errors.messages().isEmpty(), qPrintable(errors.messages().join(QStringLiteral(" | "))));
}

void QmlInteractiveUiTests::sliceDoctorReportsIndependentOfAiLifecycle() {
  QmlScriptErrorCapture errors;
  auto *settings = backend_->settingsViewModel();
  auto *ai = backend_->aiViewModel();
  auto *doctor = ai->property("sliceDoctorReports").value<QObject *>();
  QVERIFY(settings && ai && doctor);
  QVERIFY(!settings->property("aiEnabled").toBool());
  QVERIFY(ai->property("messages").toList().isEmpty());

  auto *window = loadMainWindow();
  QVERIFY(window);
  const auto cleanup = qScopeGuard([&] {
    settings->setProperty("aiEnabled", false);
    releaseMainWindow(window);
  });
  auto *editor = qobject_cast<EditorViewModel *>(
      backend_->property("editorViewModel").value<QObject *>());
  QVERIFY(editor != nullptr);
  auto *slice = qobject_cast<SliceService *>(
      backend_->property("sliceService").value<QObject *>());
  auto *project = backend_->findChild<ProjectService *>();
  QVERIFY(slice && project);
  const int previousChoice = backend_->dirtyProjectChoice();
  const auto restoreChoice = qScopeGuard(
      [&] { backend_->setDirtyProjectChoice(previousChoice); });

  // Start with a fresh project even when a preceding test sliced a model.
  backend_->setDirtyProjectChoice(2);
  backend_->topbarNewProject();
  QTRY_COMPARE(editor->property("modelCount").toInt(), 0);
  QTRY_COMPARE(doctor->property("reportCount").toInt(), 0);

  const QString modelPath =
      QDir(tempDir_->path()).filePath(QStringLiteral("医生独立报告.stl"));
  QVERIFY(QFile::copy(
      fixturePath(QStringLiteral("third_party/OrcaSlicer/tests/data/test_3mf/Prusa.stl")),
      modelPath));
  auto sliceAndAssertOneReport = [&](quint64 previousResultId) -> qint64 {
    // QTest 宏的 FAIL_ACTION 是 `return;`，与返回值 lambda 冲突；改用显式
    // 失败路径：断言失败时记录并返回 -1（外层 QVERIFY 截停测试）。
    auto check = [](bool ok, const char *what) {
      if (!ok)
        qWarning("[contract] %s", what);
      return ok;
    };
    QSignalSpy imported(project, &ProjectService::loadFinished);
    if (!check(editor->loadFile(modelPath), "loadFile failed"))
      return -1;
    if (!check(QTest::qWaitFor([&] { return !imported.isEmpty(); }, 30000),
               "import did not complete") ||
        !check(imported.last().at(0).toBool(), "import reported failure"))
      return -1;
    if (!check(QTest::qWaitFor(
            [&] { return editor->property("modelCount").toInt() == 1; },
            30000), "modelCount != 1 after load"))
      return -1;
    if (!check(QMetaObject::invokeMethod(slice, "startSlicePlate",
                                         Q_ARG(int, 0)),
               "startSlicePlate failed"))
      return -1;
    if (!check(QTest::qWaitFor(
            [&] { return doctor->property("reportCount").toInt() >= 1; },
            60000), "no report published after slice"))
      return -1;
    if (!check(ai->property("messages").toList().isEmpty(),
               "transcript polluted by offline report"))
      return -1;
    const QVariantList reports = doctor->property("reports").toList();
    if (!check(reports.size() == 1, "expected exactly one report"))
      return -1;
    const QVariantMap card = reports.last().toMap();
    if (!check(card.value(QStringLiteral("kind")).toString()
                   == QStringLiteral("slice_report"), "wrong report kind"))
      return -1;
    if (!check(card.value(QStringLiteral("plateIndex")).toInt() == 0,
               "wrong plate index"))
      return -1;
    if (!check(card.value(QStringLiteral("before")).toMap()
                   .value(QStringLiteral("available")).toBool(),
               "pre-slice section missing"))
      return -1;
    const QVariantMap after = card.value(QStringLiteral("after")).toMap();
    if (!check(after.value(QStringLiteral("available")).toBool(),
               "post-slice section missing"))
      return -1;
    const quint64 resultId = slice->plateResultId(0);
    if (previousResultId != 0
        && !check(resultId != previousResultId,
                  "re-slice reused the old resultId"))
      return -1;
    if (!check(after.value(QStringLiteral("resultId")).toString()
                   == QString::number(resultId), "resultId mismatch"))
      return -1;
    return qint64(resultId);
  };
  const qint64 firstResultId = sliceAndAssertOneReport(0);
  QVERIFY(firstResultId > 0);

  // Cycle 2: 新建工程 → 报告与在途结果一起重置（跨工程零残留）→ 重切产生
  // 全新周期（新 resultId），旧报告不在存储中。
  backend_->topbarNewProject();
  QTRY_COMPARE(editor->property("modelCount").toInt(), 0);
  QTRY_COMPARE_WITH_TIMEOUT(doctor->property("reportCount").toInt(), 0, 30000);
  QVERIFY(ai->property("messages").toList().isEmpty());
  const qint64 secondResultId = sliceAndAssertOneReport(quint64(firstResultId));
  QVERIFY(secondResultId > 0);

  // 关闭 AI 即关闭并清除对话: a real settings enable (key + unreachable
  // loopback URL — start() succeeds offline, no request is sent) puts a
  // runtime banner row into the transcript; disabling then clears it.
  const QString previousUrl = settings->property("aiBaseUrl").toString();
  const auto restoreAi = qScopeGuard([&] {
    settings->setProperty("aiApiKey", QString{});
    settings->setProperty("aiBaseUrl", previousUrl);
  });
  settings->setProperty("aiBaseUrl", QStringLiteral("http://127.0.0.1:9/v1"));
  settings->setProperty("aiApiKey", QStringLiteral("offline-test-key"));
  settings->setProperty("aiEnabled", true);
  QTRY_VERIFY_WITH_TIMEOUT(!ai->property("messages").toList().isEmpty(), 30000);
  QVERIFY(ai->property("enabled").toBool());
  settings->setProperty("aiEnabled", false);
  QTRY_VERIFY_WITH_TIMEOUT(ai->property("messages").toList().isEmpty(), 30000);
  QVERIFY(!ai->property("enabled").toBool());
  settings->setProperty("aiBaseUrl", previousUrl);

  // 正常切片界面入口（独立于 AI）：切到 3D 编辑页，浮层按钮打开抽屉。
  backend_->requestSelectTab(backend_->property("tp3DEditor").toInt());
  auto *button = window->findChild<QQuickItem *>(QStringLiteral("sliceDoctorReportsButton"));
  auto *drawer = window->findChild<QObject *>(QStringLiteral("sliceReportDrawer"));
  QVERIFY(button && drawer);
  QTRY_VERIFY(button->isVisible());
  QVERIFY(clickItemCenter(window, button));
  QTRY_VERIFY(drawer->property("opened").toBool());
  QTest::keyClick(window, Qt::Key_Escape);
  QTRY_VERIFY(!drawer->property("visible").toBool());

  // Enabled without credentials: the report is still independently reachable.
  settings->setProperty("aiApiKey", QString{});
  settings->setProperty("aiBaseUrl", QStringLiteral("https://example.invalid/v1"));
  settings->setProperty("aiEnabled", true);
  QTRY_VERIFY(!ai->property("available").toBool());
  button->forceActiveFocus();
  QTRY_VERIFY(button->hasActiveFocus());
  QTest::keyClick(window, Qt::Key_Space);
  QTRY_VERIFY(drawer->property("opened").toBool());

  // 在当前窗口断言实际委托内容（而非只开抽屉）：报告列表的委托条目来自
  // reportModel 的 role "entry"，内容与存储中的周期报告一致。
  auto *reportList = window->findChild<QQuickItem *>(
      QStringLiteral("sliceDoctorReportList"));
  QVERIFY(reportList != nullptr);
  QTRY_COMPARE_WITH_TIMEOUT(reportList->property("count").toInt(), 1, 30000);
  QVariantList delegateEntries;
  for (int i = 0; i < 1; ++i) {
    QQuickItem *delegateItem = nullptr;
    QVERIFY(QMetaObject::invokeMethod(reportList, "itemAtIndex",
                                      Q_RETURN_ARG(QQuickItem *, delegateItem),
                                      Q_ARG(int, i)));
    QVERIFY(delegateItem != nullptr);
    const QVariantMap entry =
        delegateItem->property("entry").toMap();
    QVERIFY(!entry.isEmpty());
    delegateEntries.append(entry);
  }
  QCOMPARE(delegateEntries.size(), 1);
  QCOMPARE(delegateEntries.first().toMap()
               .value(QStringLiteral("kind")).toString(),
           QStringLiteral("slice_report"));
  QCOMPARE(delegateEntries.first().toMap()
               .value(QStringLiteral("plateIndex")).toInt(), 0);
  QCOMPARE(delegateEntries.first().toMap()
               .value(QStringLiteral("after")).toMap()
               .value(QStringLiteral("resultId")).toString(),
           QString::number(quint64(secondResultId)));
  QCOMPARE(doctor->property("reportCount").toInt(), 1);
  QVERIFY(ai->property("messages").toList().isEmpty());
  QTest::keyClick(window, Qt::Key_Escape);
  QTRY_VERIFY(!drawer->property("visible").toBool());
  QVERIFY2(errors.messages().isEmpty(),
           qPrintable(errors.messages().join(QStringLiteral(" | "))));
}

void QmlInteractiveUiTests::filamentCreationUsesEachPrinterChoice()
{
  QmlScriptErrorCapture errors;
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const ScopedTestProfile profile;
  QVERIFY(profile.isValid());
  PresetService presets;
  presets.setUserPresetDir(dir.path());
  ProjectService project;
  ConfigViewModel config(&presets, &project);
  const auto original = config.currentFilamentPreset();
  QQuickWindow window;
  window.resize(1320, 820);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));
  QQmlComponent component(engine_, QUrl(QStringLiteral("qrc:/qml/OWzx/dialogs/CreatePresetsDialog.qml")));
  std::unique_ptr<QObject> dialog(component.createWithInitialProperties({
      {"parent", QVariant::fromValue(window.contentItem())},
      {"configVm", QVariant::fromValue(&config)}, {"initialCategory", 1}}));
  QVERIFY2(dialog, qPrintable(component.errorString()));
  const auto find = [&](const char *id) {
    return namedVisualChild(window.contentItem(), QString::fromLatin1(id));
  };
  QVERIFY(QMetaObject::invokeMethod(dialog.get(), "open"));
  QTRY_VERIFY(dialog->property("opened").toBool());
  QTRY_VERIFY_WITH_TIMEOUT(config.filamentIndexReady(), 30000);
  const int type = config.filamentCreationTypes().indexOf(QStringLiteral("PLA"));
  QVERIFY(type >= 0);
  const auto select = [&](const char *id, int index) {
    auto *combo = find(id);
    return combo && combo->isVisible() && combo->isEnabled()
        && combo->property("count").toInt() > index
        && QMetaObject::invokeMethod(combo, "activated", Q_ARG(int, index));
  };
  QVERIFY(select("filVendorCombo", 0));
  const auto vendor = find("filVendorCombo")->property("currentText").toString();
  QVERIFY(!vendor.isEmpty());
  QVERIFY(select("filTypeCombo", type));
  auto *serial = find("filSerialInput");
  QVERIFY(serial && serial->setProperty("text", QStringLiteral("WindowTest")));
  QVERIFY(clickItemCenter(&window, find("filamentByPrinter")));
  QTRY_VERIFY(!dialog->property("filamentFromCurrent").toBool());
  const auto rows = config.filamentCreationTemplates("PLA", {});
  QVERIFY(rows.size() >= 2);
  for (int i = 0; i < 2; ++i) {
    const auto id = QByteArray("filamentChoice") + QByteArray::number(i);
    QVERIFY(select(id.constData(), 0));
    auto *checked = find(i ? "filamentPrinter1" : "filamentPrinter0");
    QVERIFY(checked && checked->property("checked").toBool());
  }
  QVERIFY(clickItemCenter(&window, find("createFilamentAccept")));
  PresetService disk;
  disk.setUserPresetDir(dir.path());
  for (int i = 0; i < 2; ++i) {
    const auto row = rows.at(i).toMap();
    const auto printer = row.value("printer").toString();
    const auto preset = vendor + " PLA WindowTest @" + printer;
    QVERIFY2(disk.isUserPreset(preset), qPrintable(preset + " " + config.lastPresetError()));
    QCOMPARE(disk.presetValue(preset, "compatible_printers").toStringList(), QStringList{printer});
    const auto source = row.value("choices").toStringList().first();
    QCOMPARE(disk.presetValue(preset, "nozzle_temperature").toStringList(),
             presets.presetValue(source, "nozzle_temperature").toStringList());
  }
  QCOMPARE(config.currentFilamentPreset(), original);
  QVERIFY2(errors.messages().isEmpty(), qPrintable(errors.messages().join('\n')));
}

void QmlInteractiveUiTests::wizardVendorSelectionCanBeCancelledAndReopened()
{
  QmlScriptErrorCapture errors;
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const ScopedTestProfile profile;
  QVERIFY(profile.isValid());
  PresetService presets;
  presets.setUserPresetDir(dir.path());
  ProjectService project;
  ConfigViewModel config(&presets, &project);
  const auto before = config.printerPresetNames();
  const auto materials = config.filamentPresetNames();
  const int vendor = config.wizardAvailableVendorNames().indexOf(QStringLiteral("BBL"));
  QVERIFY(vendor >= 0);
  QQuickWindow window;
  window.resize(1320, 820);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));
  QQmlComponent component(engine_, QUrl(QStringLiteral("qrc:/qml/OWzx/dialogs/ConfigWizardDialog.qml")));
  std::unique_ptr<QObject> wizard(component.createWithInitialProperties({
      {"parent", QVariant::fromValue(window.contentItem())},
      {"configVm", QVariant::fromValue(&config)}, {"entryTier", QStringLiteral("printer")}}));
  QVERIFY2(wizard, qPrintable(component.errorString()));
  const auto find = [&](const char *id) {
    return namedVisualChild(window.contentItem(), QString::fromLatin1(id));
  };
  QString chosen;
  for (int pass = 0; pass < 3; ++pass) {
    // First-run mode adds the filament step on the first selection.
    // Subsequent passes exercise the printer-only entry as before.
    QVERIFY(wizard->setProperty("entryTier", pass == 0 ? QString() : QStringLiteral("printer")));
    QVERIFY(QMetaObject::invokeMethod(wizard.get(), "open"));
    QTRY_VERIFY(wizard->property("opened").toBool());
    QTRY_VERIFY(find("wizardVendor"));
    QVERIFY(QMetaObject::invokeMethod(find("wizardVendor"), "activated", Q_ARG(int, vendor)));
    QTRY_COMPARE(wizard->property("activeVendor").toString(), QStringLiteral("BBL"));
    QTRY_VERIFY(find("wizardVariant0_0"));
    const auto groups = wizard->property("pickerGroups").toList();
    QVERIFY(!groups.isEmpty());
    const auto name = groups.first().toMap().value("variants").toStringList().value(0);
    QVERIFY(!name.isEmpty() && !before.contains(name));
    if (pass == 0)
      chosen = name;
    QCOMPARE(name, chosen);
    // A vendor change replaces the grid delegates. Their ancestors need a
    // layout pass before mouse coordinates can be mapped into the window.
    pumpWindow(&window);
    auto *check = find("wizardVariant0_0");
    QVERIFY(check && check->isVisible() && check->isEnabled());
    const auto point = check->mapToScene(check->boundingRect().center());
    QVERIFY2(window.contentItem()->contains(point), qPrintable(QStringLiteral("Variant center %1, %2").arg(point.x()).arg(point.y())));
    QCOMPARE(check->property("checked").toBool(), pass == 2);
    if (pass < 2) {
      auto *scroll = find("wizardPrinterScroll");
      QVERIFY(scroll);
      QPointer<QObject> flick = scroll->property("contentItem").value<QObject *>();
      QVERIFY(flick);
      if (pass == 0) {
        QVERIFY(flick->setProperty("contentY", 50.0));
        pumpWindow(&window);
        QCOMPARE(flick->property("contentY").toReal(), 50.0);
      }
      QVERIFY(clickItemCenter(&window, check));
      pumpWindow(&window);
      QVERIFY(flick);
      QCOMPARE(find("wizardVariant0_0"), check);
      QVERIFY(check->property("checked").toBool());
      if (pass == 0) {
        auto *pages = find("wizardPages");
        QVERIFY(pages);
        QTRY_COMPARE(pages->property("count").toInt(), 3);
        QCOMPARE(flick->property("contentY").toReal(), 50.0);
      }
    }
    QVERIFY(clickItemCenter(&window, find(pass == 1 ? "wizardFinish" : "wizardCancel")));
    QTRY_VERIFY(!wizard->property("browsing").toBool());
    QCOMPARE(config.filamentPresetNames(), materials);
    if (pass == 0) {
      QCOMPARE(config.printerPresetNames(), before);
      QVERIFY(!presets.hasPreset(chosen));
      QVERIFY(!QSettings().contains("wizard/selection"));
    } else {
      QVERIFY(config.printerPresetNames().contains(chosen));
      QCOMPARE(config.printerPresetNames().size(), before.size() + 1);
    }
  }
  QVERIFY2(errors.messages().isEmpty(), qPrintable(errors.messages().join('\n')));
}

void QmlInteractiveUiTests::transferPresetAndSaveInsideProjectFromDialogs()
{
  QmlScriptErrorCapture errors;
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const ScopedTestProfile profile;
  QVERIFY(profile.isValid());
  PresetService presets;
  presets.setUserPresetDir(dir.path());
  const QString source = QStringLiteral("Layer fine");
  const QString target = QStringLiteral("Layer normal");
  const QString embedded = QStringLiteral("Layer project");
  const QString layer = QStringLiteral("layer_height");
  QVERIFY(presets.createCustomPreset(PresetService::PrintCat, source, {{layer, .12}}));
  QVERIFY(presets.createCustomPreset(PresetService::PrintCat, target, {{layer, .22}}));
  ProjectService project;
  ConfigViewModel config(&presets, &project);
  config.setCurrentPrintPreset(source);
  QQuickWindow win;
  win.resize(1320, 820);
  win.show();
  QVERIFY(QTest::qWaitForWindowExposed(&win));
  const auto find = [&](const char *id) {
    return namedVisualChild(win.contentItem(), QString::fromLatin1(id));
  };
  QQmlComponent compare(engine_, QUrl(QStringLiteral("qrc:/qml/OWzx/dialogs/PresetDiffDialog.qml")));
  std::unique_ptr<QObject> dialog(compare.createWithInitialProperties({
      {"parent", QVariant::fromValue(win.contentItem())},
      {"configVm", QVariant::fromValue(&config)}, {"viewType", 3}}));
  QVERIFY2(dialog, qPrintable(compare.errorString()));
  QVERIFY(QMetaObject::invokeMethod(dialog.get(), "open"));
  QTRY_VERIFY(dialog->property("opened").toBool());
  auto *right = find("presetCompareRight2");
  QVERIFY(right);
  const int selection = right->property("model").toStringList().indexOf(target);
  QVERIFY(selection >= 0);
  QVERIFY(right->setProperty("currentIndex", selection));
  QVERIFY(QMetaObject::invokeMethod(right, "activated", Q_ARG(int, selection)));
  QTRY_VERIFY(dialog->property("treeShown").toBool());
  QVERIFY(clickItemCenter(&win, find("presetTransferCheckBox")));
  QTRY_VERIFY(dialog->property("transferMode").toBool());
  auto *transfer = find("presetTransferButton");
  QVERIFY(transfer && transfer->isEnabled());
  QVERIFY(clickItemCenter(&win, transfer));
  QTRY_VERIFY(!dialog->property("visible").toBool());
  QCOMPARE(config.currentPrintPreset(), target);
  QVERIFY(config.isPrintPresetDirty());
  QCOMPARE(config.effectiveTierValue(QStringLiteral("print"), layer).toDouble(), .12);
  QCOMPARE(presets.presetValue(target, layer).toDouble(), .22);

  QQmlComponent save(engine_, QUrl(QStringLiteral("qrc:/qml/OWzx/dialogs/SavePresetDialog.qml")));
  std::unique_ptr<QObject> saveDialog(save.createWithInitialProperties({
      {"parent", QVariant::fromValue(win.contentItem())},
      {"configVm", QVariant::fromValue(&config)}, {"presetTier", QStringLiteral("print")}}));
  QVERIFY2(saveDialog, qPrintable(save.errorString()));
  QVERIFY(QMetaObject::invokeMethod(saveDialog.get(), "open"));
  QTRY_VERIFY(saveDialog->property("opened").toBool());
  auto *name = find("savePresetName");
  QVERIFY(name && name->setProperty("text", embedded));
  QVERIFY(clickItemCenter(&win, find("saveProjectPresetRadio")));
  QTRY_VERIFY(saveDialog->property("saveToProject").toBool());
  QVERIFY(clickItemCenter(&win, find("savePresetCommit")));
  QTRY_VERIFY(!saveDialog->property("visible").toBool());
  QCOMPARE(config.currentPrintPreset(), embedded);
  QVERIFY(config.editedPresetIsProjectEmbedded(PresetService::PrintCat));
  QCOMPARE(presets.presetValue(embedded, layer).toDouble(), .12);
  PresetService disk;
  disk.setUserPresetDir(dir.path());
  QVERIFY(!disk.hasPreset(embedded));
  QCOMPARE(disk.presetValue(target, layer).toDouble(), .22);
  QVERIFY2(errors.messages().isEmpty(), qPrintable(errors.messages().join(QStringLiteral(" | "))));
}

void QmlInteractiveUiTests::printerWizardSavesOffsetGeometry()
{
  QmlScriptErrorCapture errors;
  const ScopedTestProfile profile;
  QVERIFY(profile.isValid());
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  PresetService presets;
  presets.setUserPresetDir(dir.path());
  ProjectService project;
  ConfigViewModel config(&presets, &project);
  const auto base = config.currentPrinterPreset();
  QVERIFY(!base.isEmpty());
  QQuickWindow win;
  win.resize(1100, 800);
  QQmlComponent comp(engine_, QUrl(QStringLiteral("qrc:/qml/OWzx/dialogs/CreatePresetsDialog.qml")));
  std::unique_ptr<QObject> dlg(comp.createWithInitialProperties({
      {"parent", QVariant::fromValue(win.contentItem())},
      {"configVm", QVariant::fromValue(&config)}, {"initialCategory", 2}}));
  QVERIFY2(dlg, qPrintable(comp.errorString()));
  win.show();
  QVERIFY(QTest::qWaitForWindowExposed(&win));
  QVERIFY(QMetaObject::invokeMethod(dlg.get(), "open"));
  QVERIFY(dlg->setProperty("canNotFindPrinter", true));
  const auto find = [&](const char *id) {
    return namedVisualChild(win.contentItem(), QString::fromLatin1(id));
  };
  QTRY_VERIFY(find("p1CustomVendor") && find("p1CustomVendor")->isVisible());
  const auto fill = [&](const char *id, const char *value) {
    auto *field = find(id);
    QVERIFY2(field && field->isVisible(), id);
    QVERIFY(field->setProperty("text", QString::fromLatin1(value)));
  };
  fill("p1CustomVendor", "Studio");
  fill("p1CustomModel", "Mini");
  fill("printerSpaceX", "210.5");
  fill("printerSpaceY", "190");
  fill("printerOriginX", "15.5");
  fill("printerOriginY", "8");
  fill("printerHeight", "275");
  QVERIFY(clickItemCenter(&win, find("createPrinterPage1Accept")));
  QTRY_COMPARE(dlg->property("printerPage").toInt(), 2);
  auto *model = find("p2ModelCombo");
  QVERIFY(model);
  QVERIFY(model->setProperty("model", QStringList{base}));
  QVERIFY(QMetaObject::invokeMethod(model, "activated", Q_ARG(int, 0)));
  for (const auto *id : {"filTplCell0", "procTplCell0"}) {
    QTRY_VERIFY2(find(id), id);
    auto *box = find(id);
    QVERIFY(QMetaObject::invokeMethod(box, "click"));
    QTRY_VERIFY(box->property("picked").toBool());
  }
  QVERIFY(clickItemCenter(&win, find("createPrinterPage2Accept")));
  const auto name = QStringLiteral("Studio Mini 0.4 nozzle");
  QVERIFY2(presets.isUserPreset(name), qPrintable(config.lastPresetError()));
  QCOMPARE(config.currentPrinterPreset(), name);
  PresetService reopened;
  reopened.setUserPresetDir(dir.path());
  QCOMPARE(reopened.presetValue(name, "printable_height").toDouble(), 275.);
  const QStringList area{"-15.5x-8", "195x-8", "195x182", "-15.5x182"};
  QCOMPARE(reopened.presetValue(name, "printable_area").toStringList(), area);
  QVERIFY2(errors.messages().isEmpty(), qPrintable(errors.messages().join(QStringLiteral(" | "))));
}

void QmlInteractiveUiTests::firstRunOnboardingConfigWizardToSliceFlow_data()
{
  QTest::addColumn<bool>("custom");
  QTest::newRow("vendor") << false;
  QTest::newRow("custom-offset") << true;
}

void QmlInteractiveUiTests::firstRunOnboardingConfigWizardToSliceFlow()
{
  QFETCH(bool, custom);
  QmlScriptErrorCapture scriptErrors;
  // A first launch needs fresh settings AND a new backend. Switching just
  // the preset directory keeps previous tests' in-memory process overrides.
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const ScopedTestProfile profile;
  QVERIFY(profile.isValid());
  QQmlApplicationEngine engine;
  auto *backend = engine.singletonInstance<BackendContext *>("OWzx", "Backend");
  QVERIFY(backend);
  backend->applyStartupPagePreference();
  engine.addImageProvider(QStringLiteral("camera"), new CameraImageProvider(backend->cameraService()));
  engine.addImageProvider(QStringLiteral("texturethumb"),
      new TextureThumbnailProvider(static_cast<EditorViewModel *>(backend->editorViewModel())));
  freezeTimersAndAnimations(backend);
  QVERIFY(!backend->property("configWizardCompleted").toBool());
  auto *presets = qobject_cast<PresetService *>(backend->presetService());
  QVERIFY(presets);
  presets->setUserPresetDir(dir.path());
  engine.loadFromModule(QStringLiteral("OWzx"), QStringLiteral("Main"));
  QCOMPARE(engine.rootObjects().size(), 1);
  auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constLast());
  QVERIFY(window);
  const auto closeWindow = qScopeGuard([&] {
    window->hide();
    window->deleteLater();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QCoreApplication::processEvents();
  });
  window->show();
  QTest::qWaitForWindowExposed(window);
  window->setVisibility(QWindow::Windowed);
  window->resize(kViewportWidth, kViewportHeight);

  // The modal opens once dialogs are ready (deferredGate).
  QObject *host = nullptr;
  QTRY_VERIFY_WITH_TIMEOUT(
      (host = window->findChild<QObject *>(QStringLiteral("configWizardDialogHost"))) != nullptr,
      15000);
  QTRY_VERIFY_WITH_TIMEOUT(host->property("visible").toBool(), 15000);
  QObject *wizard = host->property("item").value<QObject *>();
  QVERIFY(wizard != nullptr);

  // Pick the first available vendor/printer/filament through the same
  // ConfigViewModel calls the wizard's own UI binds to.
  auto *config = qobject_cast<ConfigViewModel *>(
      backend->property("configViewModel").value<QObject *>());
  QVERIFY(config != nullptr);
  const QString name = QStringLiteral("Wizard offset printer");
  const QStringList vendors = config->wizardAvailableVendorNames();
  QVERIFY2(!vendors.isEmpty(), "the wizard must list at least one vendor");
  const auto vendor = custom ? vendors.first() : QStringLiteral("Creality");
  QVERIFY(vendors.contains(vendor));
  wizard->setProperty("activeVendor", vendor);
  config->wizardLoadVendor(vendor);
  QCoreApplication::processEvents();

  const QVariantList groups = wizard->property("pickerGroups").toList();
  QVERIFY2(!groups.isEmpty(), "the chosen vendor must expose printer choices");
  if (!custom) {
    const auto cover = groups.first().toMap().value("coverUrl").toUrl();
    QVERIFY2(cover.isLocalFile(), qPrintable(cover.toString()));
    QVERIFY(QFileInfo::exists(cover.toLocalFile()));
    auto *image = namedVisualChild(window->contentItem(), "wizardPrinterCover0");
    auto *fallback = namedVisualChild(window->contentItem(), "wizardPrinterFallback0");
    QVERIFY(image && fallback);
    QCOMPARE(image->property("source").toUrl(), cover);
    QTRY_VERIFY(image->isVisible() && !fallback->isVisible());
    if (!shotsDir_.isEmpty())
      QVERIFY(!grabRenderedFrame(window, QStringLiteral("wizard-covers.png")).isNull());
  }
  const QVariantMap group = groups.first().toMap();
  const QStringList variants = group.value(QStringLiteral("variants")).toStringList();
  QVERIFY2(!variants.isEmpty(), "the printer group must expose a preset");
  QVariantMap states = wizard->property("variantStates").toMap();
  states.insert(group.value(QStringLiteral("model")).toString() + QStringLiteral("\x1f")
                    + variants.first(), true);
  wizard->setProperty("variantStates", states);

  const QStringList profiles = wizard->property("filteredProfiles").toStringList();
  QVERIFY2(!profiles.isEmpty(), "the wizard must list filament profiles");
  wizard->setProperty("checkedProfiles", QStringList{profiles.first()});

  auto *finish = wizard->findChild<QQuickItem *>(QStringLiteral("wizardFinish"));
  QVERIFY(finish);
  QTRY_VERIFY(wizard->property("opened").toBool());
  QSignalSpy finishClicks(finish, SIGNAL(clicked()));
  QVERIFY(finishClicks.isValid());
  if (custom) {
    wizard->setProperty("customWanted", true);
    wizard->setProperty("customProfileName", name);
    wizard->setProperty("filamentDiameter", "1.75");
    auto *pages = wizard->findChild<QQuickItem *>(QStringLiteral("wizardPages"));
    QVERIFY(pages);
    QTRY_VERIFY(pages->property("count").toInt() >= 5);
    QVERIFY(pages->setProperty("currentIndex", 3)); // Custom printer, bed page.
    const auto enter = [&](const QString &field, const QString &value) {
      if (QTest::currentTestFailed())
        return;
      QQuickItem *input = nullptr;
      QTRY_VERIFY2((input = namedVisualChild(pages, field)) && input->isVisible(), qPrintable(field));
      input->forceActiveFocus();
      QVERIFY(QMetaObject::invokeMethod(input, "selectAll"));
      for (auto c : value)
        QTest::keyClick(window, c == QChar('.') ? Qt::Key_Period : Qt::Key(c.unicode()));
      QCOMPARE(wizard->property(field.toLatin1().constData()).toString(), value);
    };
    enter("bedSizeX", "240");
    enter("bedSizeY", "210");
    enter("bedOriginX", "12.5");
    enter("bedOriginY", "7");
    enter("bedHeight", "0");
    if (QTest::currentTestFailed()) return;
    QVERIFY(clickItemCenter(window, finish));
    QCOMPARE(finishClicks.count(), 1);
    QTRY_VERIFY(!wizard->property("creationError").toString().isEmpty());
    QVERIFY(!backend->property("configWizardCompleted").toBool());
    QVERIFY(!presets->hasPreset(name));
    enter("bedHeight", "287");
    if (QTest::currentTestFailed()) return;
    // The inline error inserts a row above Finish. Wait for the updated
    // layout to render before computing the next pointer position.
    QSignalSpy frame(window, &QQuickWindow::frameSwapped);
    window->update();
    QTRY_VERIFY(!frame.isEmpty());
  }
  QVERIFY(finish->isEnabled());
  QVERIFY(clickItemCenter(window, finish));
  QCOMPARE(finishClicks.count(), custom ? 2 : 1);
  QVERIFY2(wizard->property("creationError").toString().isEmpty(),
           qPrintable(wizard->property("creationError").toString()));
  QTRY_VERIFY_WITH_TIMEOUT(backend->property("configWizardCompleted").toBool(), 10000);
  // finishWizard() closes the dialog component; the host's deferred loader may
  // keep the host object alive, so assert the component is no longer open.
  if (wizard->property("visible").isValid())
    QTRY_VERIFY_WITH_TIMEOUT(!wizard->property("visible").toBool(), 10000);

  if (custom) {
    QCOMPARE(config->currentPrinterPreset(), name);
    PresetService reopened;
    reopened.setUserPresetDir(dir.path());
    QCOMPARE(reopened.presetValue(name, "printable_height").toDouble(), 287.);
    const QStringList polygon{"-12.5x-7", "227.5x-7", "227.5x203", "-12.5x203"};
    QCOMPARE(reopened.presetValue(name, "printable_area").toStringList(), polygon);
  }
  // Slice through the editor so the selected printer supplies the bed.
  auto *editor = qobject_cast<EditorViewModel *>(
      backend->property("editorViewModel").value<QObject *>());
  auto *sliceVm = qobject_cast<SliceService *>(
      backend->property("sliceService").value<QObject *>());
  auto *preview = qobject_cast<PreviewViewModel *>(
      backend->property("previewViewModel").value<QObject *>());
  QVERIFY(editor != nullptr);
  auto *document = qobject_cast<ProjectViewModel *>(backend->projectViewModel());
  QVERIFY(document && !document->isDirty());
  const QString modelPath = dir.filePath(QStringLiteral("onboarding_cube.stl"));
  QVERIFY(QFile::copy(fixturePath(QStringLiteral("third_party/OrcaSlicer/tests/data/test_3mf/Prusa.stl")),
                      modelPath));
  QVERIFY(editor->loadFile(modelPath));
  QTRY_COMPARE_WITH_TIMEOUT(editor->property("modelCount").toInt(), 1, 30000);
  QTRY_VERIFY(document->isDirty());
  QVERIFY(sliceVm != nullptr);
  QVERIFY(preview != nullptr);
  if (custom) {
    QCOMPARE(editor->bedOriginX(), -12.5f);
    QCOMPARE(editor->bedOriginY(), -7.f);
    QCOMPARE(editor->printableHeightMm(), 287.f);
  }
  QSignalSpy sliceSpy(sliceVm, &SliceService::sliceFinished);
  QSignalSpy failSpy(sliceVm, &SliceService::sliceFailed);
  QVERIFY2(editor->canRequestSlice(), qPrintable(editor->sliceActionHint()));
  editor->requestSlice();
  QTRY_VERIFY_WITH_TIMEOUT(sliceSpy.count() > 0 || failSpy.count() > 0, 60000);
  QVERIFY2(failSpy.isEmpty(), qPrintable(sliceVm->statusLabel()));
  if (custom) {
    QFile output(sliceVm->outputPath());
    QVERIFY(output.open(QIODevice::ReadOnly));
    const QByteArray gcode = output.readAll();
    QVERIFY(gcode.contains("; printable_area = -12.5x-7,227.5x-7,227.5x203,-12.5x203"));
    QVERIFY(gcode.contains("; printable_height = 287"));
  }
  QTRY_VERIFY_WITH_TIMEOUT(preview->property("previewReady").toBool(), 30000);

  QVERIFY2(scriptErrors.messages().isEmpty(),
           qPrintable(QStringLiteral("QML script errors: %1")
                          .arg(scriptErrors.messages().join(QStringLiteral("; ")))));
}

void QmlInteractiveUiTests::importModelDialogMultiFileSelectionRoutesThroughUrlDecoder()
{
  QmlScriptErrorCapture scriptErrors;
  QQuickWindow *window = loadMainWindow();
  QVERIFY(window != nullptr);
  auto *editor = qobject_cast<EditorViewModel *>(
      backend_->property("editorViewModel").value<QObject *>());
  QVERIFY(editor != nullptr);

  backend_->setDirtyProjectChoice(2);
  backend_->topbarNewProject();
  QCoreApplication::processEvents();
  QCOMPARE(editor->property("modelCount").toInt(), 0);

  const QString pickDir = QDir(tempDir_->path()).filePath(QStringLiteral("多文件 导入"));
  QVERIFY(QDir().mkpath(pickDir));
  QStringList picks;
  for (int i = 1; i <= 2; ++i) {
    const QString path = QDir(pickDir).filePath(
        QStringLiteral("模型 %1.stl").arg(i));
    QVERIFY(QFile::copy(fixturePath(QStringLiteral(
                            "third_party/OrcaSlicer/tests/data/test_3mf/Prusa.stl")),
                        path));
    picks << QUrl::fromLocalFile(path).toString();
  }

  const QStringList importStl{QStringLiteral("导入"), QStringLiteral("Import STL")};
  QVERIFY(clickFileMenuPath(window, importStl));
  QObject *dialog = nullptr;
  QTRY_VERIFY_WITH_TIMEOUT(
      (dialog = window->findChild<QObject *>(QStringLiteral("openModelFileDialog"))) != nullptr, 5000);
  QTRY_VERIFY_WITH_TIMEOUT(dialog->property("visible").toBool(), 5000);

  // Verify the FileDialog is configured in FileDialog.OpenFiles mode (enum 1),
  // then invoke its acceptPickedUrls handler with 2 encoded file:// URLs
  // containing Chinese + space characters. Two STLs open MultipartPromptDialog;
  // confirming "separate objects" (asSingleObject=false) imports both models.
  QCOMPARE(dialog->property("fileMode").toInt(), 1);
  QVERIFY(QMetaObject::invokeMethod(dialog, "reject"));
  QTRY_VERIFY_WITH_TIMEOUT(!dialog->property("visible").toBool(), 5000);
  QVERIFY(QMetaObject::invokeMethod(dialog, "acceptPickedUrls",
                                    Q_ARG(QVariant, QVariant::fromValue(picks))));
  QCoreApplication::processEvents();
  // Confirm the pending grouped import as separate objects through main.qml's
  // real proceedGroupedImport(false) handler.
  const QVariantList pending = window->property("pendingImportPaths").toList();
  QVERIFY2(pending.size() == 2,
           qPrintable(QStringLiteral("expected 2 decoded paths, got %1").arg(pending.size())));
  QVERIFY(pending[0].toString().contains(QStringLiteral("多文件 导入")));
  QVERIFY(pending[1].toString().contains(QStringLiteral("模型 2.stl")));
  QVERIFY(QMetaObject::invokeMethod(window, "proceedGroupedImport", Q_ARG(QVariant, false)));
  QTRY_VERIFY_WITH_TIMEOUT(
      editor->property("modelCount").toInt() >= 2, 30000);
  QVERIFY2(scriptErrors.messages().isEmpty(),
           qPrintable(QStringLiteral("QML script errors: %1")
                          .arg(scriptErrors.messages().join(QStringLiteral("; ")))));
  releaseMainWindow(window);
}

void QmlInteractiveUiTests::cadModelingTimelineAndProviderPresets()
{
  dismissInheritedNotifications();
  QmlScriptErrorCapture scriptErrors;

  auto *settings = backend_->settingsViewModel();
  auto *aiVm = backend_->aiViewModel();
  auto *cad = qobject_cast<OWzx::CadParametricService *>(backend_->cadParametricService());
  auto *aiRuntime = backend_->findChild<OWzx::NativeAiAgentRuntime *>();
  auto *editor = qobject_cast<EditorViewModel *>(
      backend_->property("editorViewModel").value<QObject *>());
  QVERIFY(settings && aiVm && cad && aiRuntime && editor);

  const auto prevEnabled = settings->property("aiEnabled");
  const auto prevUrl = settings->property("aiBaseUrl");
  const auto prevModel = settings->property("aiModel");
  const auto prevKey = settings->property("aiApiKey");
  const auto prevPrefCat = settings->property("prefCategory");
  const auto prevDirtyChoice = backend_->dirtyProjectChoice();

  QQuickWindow *window = loadMainWindow();
  QVERIFY(window != nullptr);
  const auto cleanup = qScopeGuard([&] {
    aiRuntime->setRequestSenderForTest({});
    cad->closeTimeline(false);
    cad->clearRecords();
    backend_->setDirtyProjectChoice(2);
    backend_->topbarNewProject();
    backend_->setDirtyProjectChoice(prevDirtyChoice);
    window->setProperty("aiChatOpen", false);
    settings->setProperty("aiEnabled", prevEnabled);
    settings->setProperty("aiBaseUrl", prevUrl);
    settings->setProperty("aiModel", prevModel);
    settings->setProperty("aiApiKey", prevKey);
    settings->setProperty("prefCategory", prevPrefCat);
    releaseMainWindow(window);
  });

  const auto find = [&](const char *name) {
    return namedVisualChild(window->contentItem(), QString::fromLatin1(name));
  };

  // 1) Verify PreferencesDialog Category 9 AI provider preset combo.
  settings->setProperty("prefCategory", 9);
  backend_->showPreferencesDialog();
  QTRY_VERIFY_WITH_TIMEOUT(
      find("aiProviderPresetCombo") && find("aiProviderPresetCombo")->isVisible(), 5000);
  auto *presetCombo = find("aiProviderPresetCombo");
  QCOMPARE(presetCombo->property("count").toInt(), 11); // 8 HTTP + 3 local CLI presets
  // The local CLI presets occupy the tail: selecting one switches the
  // transport protocol instead of pointing at an HTTP endpoint.
  QVERIFY(QMetaObject::invokeMethod(presetCombo, "activated", Q_ARG(int, 8)));
  QCOMPARE(settings->property("aiProtocol").toString(), QStringLiteral("codex-cli"));
  QCOMPARE(settings->property("aiModel").toString(), QStringLiteral("gpt-6.3-astra"));
  QVERIFY(QMetaObject::invokeMethod(presetCombo, "activated", Q_ARG(int, 2)));
  QCOMPARE(settings->property("aiBaseUrl").toString(),
           QStringLiteral("https://api.deepseek.com/v1"));
  QCOMPARE(settings->property("aiModel").toString(),
           QStringLiteral("deepseek-chat"));
  QVERIFY(QMetaObject::invokeMethod(presetCombo, "activated", Q_ARG(int, 7)));
  QCOMPARE(settings->property("aiBaseUrl").toString(),
           QStringLiteral("http://127.0.0.1:11434/v1"));
  QCOMPARE(settings->property("aiModel").toString(),
           QStringLiteral("qwen2.5-coder:14b"));
  if (auto *prefDlg = window->findChild<QObject *>(QStringLiteral("preferencesDialog")))
    QMetaObject::invokeMethod(prefDlg, "close");
  else
    QTest::keyClick(window, Qt::Key_Escape);
  QTRY_VERIFY_WITH_TIMEOUT(
      !find("aiProviderPresetCombo") || !find("aiProviderPresetCombo")->isVisible(), 5000);

  // 2) Prepare clean workspace + open AI ChatSidebar on Prepare page.
  backend_->setDirtyProjectChoice(2);
  backend_->topbarNewProject();
  backend_->requestSelectTab(backend_->property("tp3DEditor").toInt());
  settings->setProperty("aiEnabled", true);
  settings->setProperty("aiBaseUrl", QStringLiteral("http://127.0.0.1:11434/v1"));
  settings->setProperty("aiModel", QStringLiteral("qwen2.5-coder:14b"));
  QVERIFY(QMetaObject::invokeMethod(aiVm, "clearHistory"));

  window->setProperty("aiChatOpen", true);
  QTRY_VERIFY_WITH_TIMEOUT(window->property("aiChatOpen").toBool(), 5000);
  QTRY_VERIFY_WITH_TIMEOUT(find("aiChatCloseButton") && find("aiChatCloseButton")->isVisible(), 5000);

  auto *viewport = window->findChild<RhiViewport *>();
  QVERIFY(viewport != nullptr);
  const bool nativeMetal = (qEnvironmentVariableIntValue("OWZX_UI_NATIVE_METAL") == 1);
  if (nativeMetal) {
    window->setPosition(120, 60);
    window->raise();
    window->requestActivate();
    QTest::qWaitForWindowExposed(window, 5000);
    QCOMPARE(QGuiApplication::platformName(), QStringLiteral("cocoa"));
    QVERIFY(window->isExposed());
    QCOMPARE(window->rendererInterface()->graphicsApi(), QSGRendererInterface::Metal);
  }

  const QString showcaseFramesDir = qEnvironmentVariable("OWZX_CAD_SHOWCASE_FRAMES_DIR");
  const QString showcaseKeyframesDir = qEnvironmentVariable("OWZX_CAD_SHOWCASE_KEYFRAMES_DIR");
  const bool recordFrames = nativeMetal && !showcaseFramesDir.isEmpty();
  if (recordFrames) {
    QVERIFY2(QDir().mkpath(showcaseFramesDir), qPrintable(showcaseFramesDir));
    if (!showcaseKeyframesDir.isEmpty())
      QVERIFY2(QDir().mkpath(showcaseKeyframesDir), qPrintable(showcaseKeyframesDir));
  }

  int frameSeq = 0;
  auto grabFrame = [&](const QString &keyframeName = {}) {
    if (!recordFrames)
      return;
    QCoreApplication::processEvents();
    window->requestUpdate();
    QTest::qWait(50);
    QCoreApplication::processEvents();
    const QImage img = window->grabWindow();
    if (!img.isNull()) {
      ++frameSeq;
      const QString fpath = QDir(showcaseFramesDir)
                                .filePath(QStringLiteral("frame_%1.png")
                                              .arg(frameSeq, 5, 10, QLatin1Char('0')));
      img.save(fpath, "PNG");
      if (!keyframeName.isEmpty() && !showcaseKeyframesDir.isEmpty()) {
        img.save(QDir(showcaseKeyframesDir).filePath(keyframeName), "PNG");
      }
    }
  };
  auto captureBurst = [&](int count, const QString &midKeyframe = {}) {
    for (int i = 0; i < count; ++i)
      grabFrame((!midKeyframe.isEmpty() && i == count / 2) ? midKeyframe : QString());
  };

  if (!cad->isEnvironmentAvailable(nullptr, true))
    QSKIP("build123d venv not available on this host");

  const QString showcaseSpecPath = qEnvironmentVariable("OWZX_CAD_SHOWCASE_SPEC_JSON");
  if (!showcaseSpecPath.isEmpty()) {
    const bool fpvCamera = (qEnvironmentVariableIntValue("OWZX_CAD_FPV_CAMERA") == 1);
    const auto fpvCleanup = qScopeGuard([&] {
      if (viewport)
        viewport->clearCinematicCamera();
    });

    auto grabShowcaseFrame = [&](const QString &keyframeName = {}) {
      if (!recordFrames)
        return;
      QCoreApplication::processEvents();
      window->requestUpdate();
      QTest::qWait(fpvCamera ? 6 : 50);
      QCoreApplication::processEvents();
      const QImage img = window->grabWindow();
      if (!img.isNull()) {
        ++frameSeq;
        const QString ext = fpvCamera ? QStringLiteral("bmp") : QStringLiteral("png");
        const char *fmt = fpvCamera ? "BMP" : "PNG";
        const QString fpath = QDir(showcaseFramesDir)
                                  .filePath(QStringLiteral("frame_%1.%2")
                                                .arg(frameSeq, 5, 10, QLatin1Char('0'))
                                                .arg(ext));
        img.save(fpath, fmt);
        if (!keyframeName.isEmpty() && !showcaseKeyframesDir.isEmpty())
          img.save(QDir(showcaseKeyframesDir).filePath(keyframeName), "PNG");
      }
    };
    auto captureShowcaseBurst = [&](int count, const QString &midKeyframe = {}) {
      for (int i = 0; i < count; ++i)
        grabShowcaseFrame((!midKeyframe.isEmpty() && i == count / 2) ? midKeyframe : QString());
    };

    auto flyFpvTrajectory = [&](const QString &kfOrbit) {
      constexpr float kPi = 3.14159265358979323846f;
      auto smoothstep = [](float x) {
        x = qBound(0.0f, x, 1.0f);
        return x * x * (3.0f - 2.0f * x);
      };
      auto hermite = [](float p0, float m0, float p1, float m1, float t) {
        const float t2 = t * t;
        const float t3 = t2 * t;
        return (2.0f * t3 - 3.0f * t2 + 1.0f) * p0
             + (t3 - 2.0f * t2 + t) * m0
             + (-2.0f * t3 + 3.0f * t2) * p1
             + (t3 - t2) * m1;
      };
      auto hermiteVec = [&](const QVector3D &p0, const QVector3D &m0,
                            const QVector3D &p1, const QVector3D &m1, float t) {
        return QVector3D(hermite(p0.x(), m0.x(), p1.x(), m1.x(), t),
                         hermite(p0.y(), m0.y(), p1.y(), m1.y(), t),
                         hermite(p0.z(), m0.z(), p1.z(), m1.z(), t));
      };

      // 60fps dense 3-phase FPV drone flight (~6.5s, 390 frames) around
      // bed center (110, 0, -110) in GL world coordinates (Y-up).
      constexpr int kDiveFrames = 90;
      constexpr int kSkimFrames = 150;
      constexpr int kPullUpFrames = 150;

      const QVector3D p0(245.0f, 165.0f, -25.0f);
      const QVector3D p1(165.0f, 38.0f, -55.0f);
      const float r1 = std::hypot(55.0f, 55.0f);
      const float r2 = r1 + 16.0f;
      const float theta1 = kPi * 0.25f;
      const float theta2 = kPi * 1.08f;
      const float theta3 = kPi * 2.25f;

      const float drDv0 = 16.0f * kPi * 0.5f;
      const float dthDv0 = theta2 - theta1;
      const float dyDv0 = 3.0f * (9.0f - 38.0f);
      const QVector3D dPosDv0(
          drDv0 * std::cos(theta1) - r1 * dthDv0 * std::sin(theta1),
          dyDv0,
          drDv0 * std::sin(theta1) + r1 * dthDv0 * std::cos(theta1));
      const QVector3D m0(-20.0f, -110.0f, -10.0f);
      const QVector3D m1 = dPosDv0 * (float(kDiveFrames - 1) / float(kSkimFrames));

      // Phase 1: Dive-In Approach (~90 frames, wide 58->56 deg FOV, banked +14..+16 deg roll)
      for (int i = 0; i < kDiveFrames; ++i) {
        const float u = float(i) / float(kDiveFrames - 1);
        const QVector3D eye = hermiteVec(p0, m0, p1, m1, u);
        const QVector3D target(110.0f, 18.0f + 10.0f * smoothstep(u), -110.0f);
        const float fov = 58.0f - 2.0f * smoothstep((u - 0.5f) * 2.0f);
        const float roll = 2.0f + 14.0f * smoothstep(u);
        viewport->setCinematicCameraPose(eye, target, roll, fov);
        grabShowcaseFrame();
      }

      // Phase 2: Low-Altitude Ground-Skim Pass (~150 frames, 56 deg FOV, y=16..24mm, r=82..94mm)
      for (int i = 0; i < kSkimFrames; ++i) {
        const float v = float(i + 1) / float(kSkimFrames);
        const float omt = 1.0f - v;
        const float theta = theta1 + (theta2 - theta1) * v;
        const float r = r1 + 16.0f * std::sin(kPi * 0.5f * v);
        const float y = omt * omt * omt * 38.0f
                      + 3.0f * omt * omt * v * 9.0f
                      + 3.0f * omt * v * v * 15.0f
                      + v * v * v * 22.0f;
        const QVector3D eye(110.0f + r * std::cos(theta), y, -110.0f + r * std::sin(theta));
        const QVector3D target(110.0f, 28.0f - 6.0f * smoothstep(v), -110.0f);
        const float roll = 16.0f * (1.0f - 2.0f * smoothstep(v));
        viewport->setCinematicCameraPose(eye, target, roll, 56.0f);
        grabShowcaseFrame((i == kSkimFrames / 2) ? kfOrbit : QString());
      }

      // Phase 3: Corkscrew Pull-Up & Hero Orbit (~150 frames, y=22->115mm, FOV 56->45, roll->0)
      const float dthDw0 = (theta2 - theta1) * (float(kPullUpFrames) / float(kSkimFrames));
      const float dyDw0 = 3.0f * (22.0f - 15.0f) * (float(kPullUpFrames) / float(kSkimFrames));
      for (int i = 0; i < kPullUpFrames; ++i) {
        const float w = float(i + 1) / float(kPullUpFrames);
        const float theta = hermite(theta2, dthDw0, theta3, 0.0f, w);
        const float r = r2 + (175.0f - r2) * smoothstep(w);
        const float y = hermite(22.0f, dyDw0, 115.0f, 0.0f, w);
        const QVector3D eye(110.0f + r * std::cos(theta), y, -110.0f + r * std::sin(theta));
        const QVector3D target(110.0f, 22.0f + 4.0f * smoothstep(w), -110.0f);
        const float fov = 56.0f + (45.0f - 56.0f) * smoothstep(w);
        const float roll = -16.0f * (1.0f - smoothstep(w));
        viewport->setCinematicCameraPose(eye, target, roll, fov);
        grabShowcaseFrame();
      }
      viewport->clearCinematicCamera();
    };

    QFile specFile(showcaseSpecPath);
    QVERIFY2(specFile.open(QIODevice::ReadOnly), qPrintable(showcaseSpecPath));
    const QJsonObject spec = QJsonDocument::fromJson(specFile.readAll()).object();
    auto loadScript = [](const QJsonObject &act) -> QString {
      QFile sf(act.value(QStringLiteral("scriptPath")).toString());
      return sf.open(QIODevice::ReadOnly) ? QString::fromUtf8(sf.readAll()) : QString();
    };
    const QJsonObject act1 = spec.value(QStringLiteral("act1")).toObject();
    const QJsonObject act2 = spec.value(QStringLiteral("act2")).toObject();
    const QString script1 = loadScript(act1);
    const QString script2 = loadScript(act2);
    QVERIFY2(!script1.isEmpty() && !script2.isEmpty(), "Failed to load flagship CAD scripts");

    int stage = 0;
    aiRuntime->setRequestSenderForTest(
        [&](const QUrl &, const QList<QPair<QByteArray, QByteArray>> &, const QByteArray &,
            OWzx::NativeAiAgentRuntime::ChunkCallback onChunk,
            OWzx::NativeAiAgentRuntime::FinishedCallback onFinished)
            -> OWzx::NativeAiAgentRuntime::AbortCallback {
          const int st = ++stage;
          const QJsonObject &act = (st <= 2) ? act1 : act2;
          if (st == 1 || st == 3) {
            QJsonObject args;
            args.insert(QStringLiteral("name"), act.value(QStringLiteral("name")).toString());
            args.insert(QStringLiteral("script"), (st == 1) ? script1 : script2);
            QJsonObject fn;
            fn.insert(QStringLiteral("name"), QStringLiteral("cad_build_parametric"));
            fn.insert(QStringLiteral("arguments"),
                      QString::fromUtf8(QJsonDocument(args).toJson(QJsonDocument::Compact)));
            QJsonObject tc;
            tc.insert(QStringLiteral("index"), 0);
            tc.insert(QStringLiteral("id"), QStringLiteral("flagship_%1").arg(st));
            tc.insert(QStringLiteral("type"), QStringLiteral("function"));
            tc.insert(QStringLiteral("function"), fn);
            QJsonObject delta;
            delta.insert(QStringLiteral("tool_calls"), QJsonArray{tc});
            QJsonObject choice;
            choice.insert(QStringLiteral("delta"), delta);
            choice.insert(QStringLiteral("finish_reason"), QStringLiteral("tool_calls"));
            onChunk("data: "
                    + QJsonDocument(QJsonObject{{QStringLiteral("choices"), QJsonArray{choice}}})
                          .toJson(QJsonDocument::Compact)
                    + "\n\ndata: [DONE]\n\n");
            onFinished(200, {});
          } else {
            QJsonObject delta;
            delta.insert(QStringLiteral("content"), act.value(QStringLiteral("summary")).toString());
            QJsonObject choice;
            choice.insert(QStringLiteral("delta"), delta);
            choice.insert(QStringLiteral("finish_reason"), QStringLiteral("stop"));
            onChunk("data: "
                    + QJsonDocument(QJsonObject{{QStringLiteral("choices"), QJsonArray{choice}}})
                          .toJson(QJsonDocument::Compact)
                    + "\n\ndata: [DONE]\n\n");
            onFinished(200, {});
          }
          return {};
        });

    auto dumpQuadViews = [&](const QString &prefix, const QString &stlPath, bool allFour) {
      if (showcaseKeyframesDir.isEmpty() || stlPath.isEmpty())
        return;
      const auto snap = OWzx::renderStlQuadViews(stlPath, -1, 0, 768);
      if (!snap.available)
        return;
      for (const auto &v : snap.views) {
        if (!allFour && v.viewName != QStringLiteral("isometric"))
          continue;
        QFile out(QDir(showcaseKeyframesDir)
                      .filePath(QStringLiteral("%1_%2.png").arg(prefix, v.viewName)));
        if (out.open(QIODevice::WriteOnly))
          out.write(v.pngBytes);
      }
    };

    auto recordAct = [&](const QJsonObject &act, const QString &assetPrefix,
                         const QString &kfStepEarly,
                         const QString &kfStepFinal, const QString &kfOrbit,
                         const QString &kfQuad, const QString &kfDeformed) {
      QVERIFY(QMetaObject::invokeMethod(
          aiVm, "sendMessage",
          Q_ARG(QString, act.value(QStringLiteral("prompt")).toString())));
      QTRY_VERIFY_WITH_TIMEOUT(cad->timelineVisible() && cad->activeTimelineStepCount() >= 3, 30000);
      QTRY_VERIFY_WITH_TIMEOUT(
          find("cadBuildTimelineBar") && find("cadBuildTimelineBar")->isVisible(), 5000);
      QTRY_VERIFY_WITH_TIMEOUT(
          find("cadParametricCard") && find("cadParametricCard")->isVisible(), 5000);
      viewport->setProperty("gizmoMode", (recordFrames && fpvCamera) ? -1 : 0);
      viewport->requestZoom(float(act.value(QStringLiteral("zoom")).toDouble(2.0)));

      const QString cadId = cad->activeTimelineCadId();
      QVERIFY(!cadId.isEmpty());
      if (const auto rec = cad->recordByCadId(cadId)) {
        for (int s = 0; s < rec->buildSteps.size(); ++s) {
          dumpQuadViews(QStringLiteral("%1_step%2").arg(assetPrefix).arg(s + 1, 2, 10, QLatin1Char('0')),
                        rec->buildSteps[s].stlPath, false);
        }
        dumpQuadViews(QStringLiteral("%1_v1").arg(assetPrefix), rec->stlPath, true);
      }

      const int nSteps = cad->activeTimelineStepCount();
      for (int s = 0; s < nSteps; ++s) {
        cad->selectTimelineStep(s);
        const QString kf = (s == 1) ? kfStepEarly : ((s == nSteps - 1) ? kfStepFinal : QString());
        captureShowcaseBurst(s == nSteps - 1 ? 18 : 13, kf);
      }

      if (recordFrames) {
        if (fpvCamera) {
          flyFpvTrajectory(kfOrbit);
        } else {
          const QPointF vpStart = viewport->mapToScene(
              QPointF(viewport->width() * 0.24, viewport->height() * 0.28));
          QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, vpStart.toPoint());
          for (int i = 0; i < 42; ++i) {
            const QPoint pt(int(vpStart.x()) + i * 4,
                            int(vpStart.y()) + (i < 21 ? i : 42 - i));
            QTest::mouseMove(window, pt);
            grabShowcaseFrame(i == 21 ? kfOrbit : QString());
          }
          QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier,
                              QPoint(int(vpStart.x()) + 168, int(vpStart.y())));
        }

        if (!kfQuad.isEmpty()) {
          if (auto *quadBtn = find("cadQuadViewToggleButton")) {
            QVERIFY(clickItemCenter(window, quadBtn));
            captureShowcaseBurst(28, kfQuad);
            QVERIFY(clickItemCenter(window, quadBtn));
            captureShowcaseBurst(6);
          }
        }
      }

      const QVariantMap patch = act.value(QStringLiteral("updateParams")).toObject().toVariantMap();
      if (!patch.isEmpty()) {
        QSignalSpy asyncDone(cad, &OWzx::CadParametricService::asyncBuildCompleted);
        cad->requestAsyncParamUpdate(cadId, patch);
        QTRY_VERIFY_WITH_TIMEOUT(asyncDone.count() >= 1, 30000);
        if (const auto rec2 = cad->recordByCadId(cadId))
          dumpQuadViews(QStringLiteral("%1_v2").arg(assetPrefix), rec2->stlPath, true);
        viewport->setProperty("gizmoMode", (recordFrames && fpvCamera) ? -1 : 0);
        captureShowcaseBurst(30, kfDeformed);
      }
    };

    recordAct(act1,
              QStringLiteral("flagship_enclosure"),
              QStringLiteral("flagship_kf_01_enclosure_step2.png"),
              QStringLiteral("flagship_kf_02_enclosure_final.png"),
              QStringLiteral("flagship_kf_03_enclosure_orbit.png"),
              QString(),
              QStringLiteral("flagship_kf_04_enclosure_deformed.png"));

    backend_->setDirtyProjectChoice(2);
    backend_->topbarNewProject();
    QVERIFY(QMetaObject::invokeMethod(aiVm, "clearHistory"));

    recordAct(act2,
              QStringLiteral("flagship_gearbox"),
              QStringLiteral("flagship_kf_05_gearbox_planets.png"),
              QStringLiteral("flagship_kf_06_gearbox_final.png"),
              QStringLiteral("flagship_kf_07_gearbox_orbit.png"),
              QStringLiteral("flagship_kf_08_gearbox_quadview.png"),
              QStringLiteral("flagship_kf_09_gearbox_deformed.png"));

    QVERIFY2(scriptErrors.messages().isEmpty(),
             qPrintable(QStringLiteral("QML script errors: %1")
                            .arg(scriptErrors.messages().join(QStringLiteral("; ")))));
    return;
  }

  const QString gearScript = QStringLiteral(
      "from build123d import *\n"
      "import math\n"
      "PARAMS = {\n"
      "    'teeth': 24,       # min=12, max=40, step=1, unit=齿, label=齿数\n"
      "    'module': 2.2,     # min=1.5, max=4.0, step=0.1, unit=mm, label=模数\n"
      "    'thickness': 10.0, # min=5.0, max=25.0, step=0.5, unit=mm, label=齿厚\n"
      "    'hub_dia': 24.0,   # min=14.0, max=36.0, step=1.0, unit=mm, label=轮毂外径\n"
      "    'bore_dia': 10.0,  # min=5.0, max=18.0, step=0.5, unit=mm, label=轴孔直径\n"
      "}\n"
      "z = int(PARAMS['teeth'])\n"
      "m = float(PARAMS['module'])\n"
      "rp = m * z / 2.0\n"
      "ra = rp + m * 0.9\n"
      "rd = max(8.0, rp - m * 1.15)\n"
      "h = float(PARAMS['thickness'])\n"
      "pts = []\n"
      "sa = 2.0 * math.pi / z\n"
      "for i in range(z):\n"
      "    a0 = i * sa\n"
      "    pts.append((rd * math.cos(a0 - 0.34 * sa), rd * math.sin(a0 - 0.34 * sa)))\n"
      "    pts.append((rp * math.cos(a0 - 0.20 * sa), rp * math.sin(a0 - 0.20 * sa)))\n"
      "    pts.append((ra * math.cos(a0 - 0.11 * sa), ra * math.sin(a0 - 0.11 * sa)))\n"
      "    pts.append((ra * math.cos(a0 + 0.11 * sa), ra * math.sin(a0 + 0.11 * sa)))\n"
      "    pts.append((rp * math.cos(a0 + 0.20 * sa), rp * math.sin(a0 + 0.20 * sa)))\n"
      "    pts.append((rd * math.cos(a0 + 0.34 * sa), rd * math.sin(a0 + 0.34 * sa)))\n"
      "with BuildPart() as part:\n"
      "    with BuildSketch():\n"
      "        Polygon(*pts)\n"
      "    extrude(amount=h)\n"
      "    STEP('拉伸 24 齿主体')\n"
      "    with Locations((0, 0, h)):\n"
      "        Cylinder(radius=PARAMS['hub_dia'] / 2.0, height=7.0, align=(Align.CENTER, Align.CENTER, Align.MIN))\n"
      "    STEP('长出中心凸台轮毂')\n"
      "    Cylinder(radius=PARAMS['bore_dia'] / 2.0, height=h + 12.0, align=(Align.CENTER, Align.CENTER, Align.MIN), mode=Mode.SUBTRACT)\n"
      "    with Locations((PARAMS['bore_dia'] / 2.0, 0, 0)):\n"
      "        Box(3.2, 3.6, h + 12.0, align=(Align.CENTER, Align.CENTER, Align.MIN), mode=Mode.SUBTRACT)\n"
      "    STEP('切除键槽轴孔')\n"
      "    hole_ring = (PARAMS['hub_dia'] / 2.0 + rd) * 0.52\n"
      "    hole_r = max(2.8, (rd - PARAMS['hub_dia'] / 2.0) * 0.28)\n"
      "    with PolarLocations(hole_ring, 5):\n"
      "        Cylinder(radius=hole_r, height=h + 2.0, align=(Align.CENTER, Align.CENTER, Align.MIN), mode=Mode.SUBTRACT)\n"
      "    STEP('阵列镂空 5 个减重孔')\n"
      "RESULT = part.part\n");

  const QString hookScript = QStringLiteral(
      "from build123d import *\n"
      "PARAMS = {\n"
      "    'desk_thickness': 28.0,  # min=15.0, max=55.0, step=1.0, unit=mm, label=桌面厚度\n"
      "    'hook_width': 35.0,      # min=20.0, max=60.0, step=1.0, unit=mm, label=挂钩宽度\n"
      "    'wall': 6.0,             # min=4.0, max=12.0, step=0.5, unit=mm, label=结构壁厚\n"
      "    'arm_length': 44.0,      # min=25.0, max=70.0, step=1.0, unit=mm, label=托臂长度\n"
      "}\n"
      "dt = float(PARAMS['desk_thickness'])\n"
      "w = float(PARAMS['hook_width'])\n"
      "t = float(PARAMS['wall'])\n"
      "arm = float(PARAMS['arm_length'])\n"
      "jaw = 36.0\n"
      "with BuildPart() as part:\n"
      "    with BuildSketch(Plane.XZ):\n"
      "        with BuildLine():\n"
      "            Polyline((0, 0), (jaw + t, 0), (jaw + t, t), (t, t), (t, t + dt), (jaw + t, t + dt), (jaw + t, 2 * t + dt), (0, 2 * t + dt), close=True)\n"
      "        make_face()\n"
      "    extrude(amount=w / 2.0, both=True)\n"
      "    STEP('生成 C 型桌面夹爪')\n"
      "    with Locations((-arm / 2.0, 0, t / 2.0)):\n"
      "        Box(arm + t, w, t, align=(Align.CENTER, Align.CENTER, Align.CENTER))\n"
      "    with Locations((-arm - t / 2.0, 0, 0)):\n"
      "        Box(t, w, 16.0, align=(Align.CENTER, Align.CENTER, Align.MIN))\n"
      "    STEP('拉伸耳机托臂')\n"
      "    fillet(part.edges().filter_by(Axis.Y), radius=min(2.2, t * 0.36))\n"
      "    STEP('倒圆角与防滑挡边')\n"
      "RESULT = part.part\n");

  int senderStage = 0;
  aiRuntime->setRequestSenderForTest(
      [&](const QUrl &, const QList<QPair<QByteArray, QByteArray>> &, const QByteArray &,
          OWzx::NativeAiAgentRuntime::ChunkCallback onChunk,
          OWzx::NativeAiAgentRuntime::FinishedCallback onFinished)
          -> OWzx::NativeAiAgentRuntime::AbortCallback {
        const int st = ++senderStage;
        if (st == 1 || st == 3) {
          QJsonObject args;
          args.insert(QStringLiteral("name"),
                      st == 1 ? QStringLiteral("24齿正齿轮") : QStringLiteral("桌面耳机挂钩"));
          args.insert(QStringLiteral("script"), st == 1 ? gearScript : hookScript);
          QJsonObject fn;
          fn.insert(QStringLiteral("name"), QStringLiteral("cad_build_parametric"));
          fn.insert(QStringLiteral("arguments"),
                    QString::fromUtf8(QJsonDocument(args).toJson(QJsonDocument::Compact)));
          QJsonObject tc;
          tc.insert(QStringLiteral("index"), 0);
          tc.insert(QStringLiteral("id"), QStringLiteral("call_%1").arg(st));
          tc.insert(QStringLiteral("type"), QStringLiteral("function"));
          tc.insert(QStringLiteral("function"), fn);
          QJsonObject delta;
          delta.insert(QStringLiteral("tool_calls"), QJsonArray{tc});
          QJsonObject choice;
          choice.insert(QStringLiteral("delta"), delta);
          choice.insert(QStringLiteral("finish_reason"), QStringLiteral("tool_calls"));
          QJsonObject chunkObj;
          chunkObj.insert(QStringLiteral("choices"), QJsonArray{choice});
          onChunk("data: " + QJsonDocument(chunkObj).toJson(QJsonDocument::Compact) + "\n\n"
                  "data: [DONE]\n\n");
          onFinished(200, {});
        } else {
          const QString summary = (st == 2)
              ? QStringLiteral("已生成 **24齿正齿轮** 参数化 B-Rep 模型，并导出水密 STL 与精确 STEP。可通过底部进度条逐步回放 4 道建模工序，或在右侧卡片实时调节齿数、模数与轴孔尺寸。")
              : QStringLiteral("已生成 **桌面耳机挂钩**（适配 28 mm 桌面厚度），并完成 3 步工序建模。拖动右侧参数滑块可实时加宽挂钩或适配更厚桌面。");
          QJsonObject delta;
          delta.insert(QStringLiteral("content"), summary);
          QJsonObject choice;
          choice.insert(QStringLiteral("delta"), delta);
          choice.insert(QStringLiteral("finish_reason"), QStringLiteral("stop"));
          QJsonObject chunkObj;
          chunkObj.insert(QStringLiteral("choices"), QJsonArray{choice});
          onChunk("data: " + QJsonDocument(chunkObj).toJson(QJsonDocument::Compact) + "\n\n"
                  "data: [DONE]\n\n");
          onFinished(200, {});
        }
        return {};
      });

  // Act 1: Prepare page + ChatSidebar open showing quick prompts.
  captureBurst(25, QStringLiteral("video_keyframe_01.png"));

  // Act 2: Build 24-tooth Spur Gear & watch 4-step timeline advance live on Metal plate.
  QVERIFY(QMetaObject::invokeMethod(
      aiVm, "sendMessage",
      Q_ARG(QString, QStringLiteral("请参数化建模一个 24 齿正齿轮（带凸台轮毂、键槽轴孔和 5 个减重孔）"))));
  QTRY_VERIFY_WITH_TIMEOUT(cad->timelineVisible(), 15000);
  QTRY_VERIFY_WITH_TIMEOUT(
      find("cadBuildTimelineBar") && find("cadBuildTimelineBar")->isVisible(), 5000);
  QTRY_VERIFY_WITH_TIMEOUT(
      find("cadParametricCard") && find("cadParametricCard")->isVisible(), 5000);
  viewport->requestZoom(3.6f);

  if (recordFrames) {
    // Capture step-by-step progression (steps 1..4 at 550ms each -> ~2.6s).
    captureBurst(12, QStringLiteral("video_keyframe_02.png"));  // Step 1-2
    captureBurst(16, QStringLiteral("video_keyframe_03.png"));  // Step 2-3
    captureBurst(28);                                           // Step 3-4 finish
  } else {
    QTRY_COMPARE_WITH_TIMEOUT(cad->activeTimelineStep(), 3, 5000);
  }
  QCOMPARE(cad->activeTimelineStepCount(), 4);
  QCOMPARE(cad->activeTimelineStep(), 3);

  // Verify interactive step scrubbing + replay + close buttons on TimelineBar.
  QVERIFY(clickItemCenter(window, find("cadTimelineStepNode_0")));
  QCOMPARE(cad->activeTimelineStep(), 0);
  QCOMPARE(cad->timelinePlaying(), false);
  QVERIFY(clickItemCenter(window, find("cadTimelineStepNode_3")));
  QCOMPARE(cad->activeTimelineStep(), 3);

  // Act 3: Smoothly orbit around finished 24-tooth gear + toggle 4-view preview.
  if (recordFrames) {
    const QPointF vpCenter = viewport->mapToScene(
        QPointF(viewport->width() * 0.22, viewport->height() * 0.22));
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, vpCenter.toPoint());
    for (int i = 0; i < 45; ++i) {
      const QPoint pt(int(vpCenter.x()) + i * 4, int(vpCenter.y()) + (i < 22 ? i : 44 - i));
      QTest::mouseMove(window, pt);
      grabFrame(i == 22 ? QStringLiteral("video_keyframe_04.png") : QString());
    }
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier,
                        QPoint(int(vpCenter.x()) + 180, int(vpCenter.y())));

    if (auto *quadBtn = find("cadQuadViewToggleButton")) {
      QVERIFY(clickItemCenter(window, quadBtn));
      captureBurst(36, QStringLiteral("video_keyframe_05.png"));
      QVERIFY(clickItemCenter(window, quadBtn));
      captureBurst(8);
    }
  }

  // Act 4: Build Desk Headphone Hook (28mm) -> watch build steps -> live param widen (28->38mm, 35->45mm).
  backend_->setDirtyProjectChoice(2);
  backend_->topbarNewProject();
  QVERIFY(QMetaObject::invokeMethod(
      aiVm, "sendMessage",
      Q_ARG(QString, QStringLiteral("再生成一个 28 mm 桌面厚度的耳机挂钩，带圆角和防滑挡边"))));
  QTRY_VERIFY_WITH_TIMEOUT(cad->timelineVisible() && cad->activeTimelineStepCount() == 3, 15000);
  viewport->requestZoom(1.8f);
  if (recordFrames) {
    captureBurst(44);
  } else {
    QTRY_COMPARE_WITH_TIMEOUT(cad->activeTimelineStep(), 2, 5000);
  }
  const QString hookCadId = cad->activeTimelineCadId();
  QVERIFY(!hookCadId.isEmpty());

  QVERIFY(clickItemCenter(window, find("cadTimelineCloseButton")));
  QTRY_VERIFY_WITH_TIMEOUT(!cad->timelineVisible(), 5000);

  QSignalSpy asyncDone(cad, &OWzx::CadParametricService::asyncBuildCompleted);
  cad->requestAsyncParamUpdate(
      hookCadId,
      QVariantMap{{QStringLiteral("desk_thickness"), 38.0},
                  {QStringLiteral("hook_width"), 45.0}});
  QTRY_VERIFY_WITH_TIMEOUT(asyncDone.count() >= 1, 15000);
  captureBurst(36, QStringLiteral("video_keyframe_06.png"));

  const auto updatedHook = cad->recordByCadId(hookCadId);
  QVERIFY(updatedHook.has_value());
  QCOMPARE(updatedHook->revision, 2);
  QVERIFY(qAbs(updatedHook->geometry.sizeMm.y() - 45.0f) < 0.2f);
  QVERIFY(qAbs(updatedHook->geometry.sizeMm.z() - 50.0f) < 0.2f);
  QVERIFY2(scriptErrors.messages().isEmpty(),
           qPrintable(QStringLiteral("QML script errors: %1")
                          .arg(scriptErrors.messages().join(QStringLiteral("; ")))));
}

void QmlInteractiveUiTests::plateRemovalMouseRecovery_data()
{
  QTest::addColumn<int>("count");
  QTest::addColumn<int>("removed");
  QTest::addColumn<bool>("active");
  for (const int count : {2, 3, 5}) {
    for (int removed = 0; removed < count; ++removed) {
      for (const bool active : {false, true})
        QTest::addRow("%d-remove-%d-%s", count, removed, active ? "active" : "other")
            << count << removed << active;
    }
  }
}

void QmlInteractiveUiTests::plateRemovalMouseRecovery()
{
  QFETCH(int, count);
  QFETCH(int, removed);
  QFETCH(bool, active);
  QmlScriptErrorCapture errors;
  auto *window = loadMainWindow();
  QVERIFY(window);
  const auto cleanup = qScopeGuard([&] { releaseMainWindow(window); });
  backend_->setDirtyProjectChoice(2);
  backend_->topbarNewProject();
  backend_->requestSelectTab(backend_->property("tp3DEditor").toInt());
  auto *editor = qobject_cast<EditorViewModel *>(backend_->editorViewModel());
  auto *project = backend_->findChild<ProjectService *>();
  auto *view = window->findChild<RhiViewport *>();
  QVERIFY(editor && project && view);
  QTRY_VERIFY(view->isVisible() && view->isEnabled() && view->width() > 0 && view->height() > 0);
  const bool native = qEnvironmentVariableIntValue("OWZX_UI_NATIVE_METAL") == 1;
  if (native)
    QCOMPARE(window->rendererInterface()->graphicsApi(), QSGRendererInterface::Metal);
  for (int i = 1; i < count; ++i)
    QVERIFY(editor->addPlate());
  const int survivor = (removed + 1) % count;
  QVERIFY(editor->setCurrentPlateIndex(survivor));
  QVERIFY(editor->addPrimitiveToPlate(0, {30., 30., 30.}, true));
  QVERIFY(editor->setCurrentPlateIndex(removed));
  QVERIFY(editor->addPrimitiveToPlate(0, {34., 34., 34.}, true));
  if (!active)
    QVERIFY(editor->setCurrentPlateIndex(survivor));
  QCOMPARE(project->plateIndexForObject(1), removed);
  const auto projectPoint = [&](float x, float y, float z) {
    return view->mapToScene(view->projectWorldToScreen(x, y, z)).toPoint();
  };
  QPoint lastClick;
  const auto click = [&](int source, Qt::MouseButton button = Qt::LeftButton,
                         Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    QCoreApplication::processEvents();
    const auto scene = view->currentSceneSnapshot();
    QVERIFY(scene);
    for (const auto &batch : scene->batches) {
      if (batch.sourceObjectIndex != source) continue;
      const auto &b = batch.worldBounds;
      const float x = (b.minX + b.maxX) / 2, z = (b.minZ + b.maxZ) / 2;
      view->requestFitView(x, 0, z, 95);
      view->selectView(QStringLiteral("top"));
      QCoreApplication::processEvents();
      lastClick = projectPoint(x, b.maxY, z);
      QVERIFY(window->contentItem()->boundingRect().contains(lastClick));
      QTest::mouseClick(window, button, modifiers, lastClick);
      QCoreApplication::processEvents();
      return;
    }
    QFAIL("Visible model missing from scene snapshot");
  };
  if (count == 2 && active) {
    // Exercise the actual ground-plane icon, cancel once then confirm.
    QTRY_COMPARE(view->plateCount(), count);
    const auto rect = PrepareSceneData::plateIconRect(
        removed, count, RhiViewport::PlateIconDelete, view->bedWidth(), view->bedDepth(),
        view->bedOriginX(), -(view->bedOriginY() + view->bedDepth()));
    const float x = (rect.x0 + rect.x1) / 2, z = (rect.z0 + rect.z1) / 2;
    auto *dialog = window->findChild<QObject *>("prepareDeleteConfirm");
    QVERIFY(dialog);
    for (bool accept : {false, true}) {
      view->requestFitView(x, 0, z, 95);
      view->selectView(QStringLiteral("top"));
      QCoreApplication::processEvents();
      QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, projectPoint(x, 0, z));
      QTRY_VERIFY(dialog->property("visible").toBool());
      QCOMPARE(project->plateCount(), count);
      QCOMPARE(project->plateIndexForObject(1), removed);
      QVERIFY(QMetaObject::invokeMethod(dialog, accept ? "runAction" : "reject"));
      QTRY_VERIFY(!dialog->property("visible").toBool());
    }
  } else {
    QVERIFY(editor->deletePlate(removed));
  }
  QCOMPARE(project->plateCount(), count - 1);
  QCOMPARE(project->modelCount(), 2);
  QCOMPARE(project->plateIndexForObject(1), -1);
  const int current = project->currentPlateIndex();
  editor->clearObjectSelection();
  click(1);
  QCOMPARE(editor->selectedSourceObjectIndex(), 1);
  QCOMPARE(view->selectedSourceObjectIndex(), 1);
  QCOMPARE(project->currentPlateIndex(), current);
  QCOMPARE(project->plateIndexForObject(1), -1);
  QCOMPARE(editor->checkObjectsOutsideBed(), 0);
  QTRY_COMPARE(editor->viewportWarning(), 0);
  if (native && !shotsDir_.isEmpty()) {
    const auto mid = (project->objectPosition(0) + project->objectPosition(1)) * .5f;
    view->requestFitView(mid.x(), 0, mid.z(), 320);
    pumpWindow(window);
    const auto path = QStringLiteral("parked-%1-%2-%3.png").arg(count).arg(removed).arg(active);
    QVERIFY(window->grabWindow().save(QDir(shotsDir_).filePath(path)));
  }
  editor->undo();
  QCOMPARE(project->plateIndexForObject(1), removed);
  QVERIFY(editor->setCurrentPlateIndex(removed));
  editor->clearObjectSelection();
  click(1);
  QCOMPARE(editor->selectedSourceObjectIndex(), 1);
  editor->redo();
  QCOMPARE(project->plateIndexForObject(1), -1);
  QVERIFY(editor->setCurrentPlateIndex(project->plateIndexForObject(0)));
  editor->clearObjectSelection();
  click(0);
  QCOMPARE(editor->selectedSourceObjectIndex(), 0);
  click(1, Qt::LeftButton, Qt::ControlModifier);
  QCOMPARE(editor->selectedObjectCount(), 2);
  click(1, Qt::LeftButton, Qt::ControlModifier);
  QCOMPARE(editor->selectedSourceObjectIndex(), 0);
  editor->clearObjectSelection();
  const auto sweep = [&](Qt::KeyboardModifiers keys) {
    const QPoint start = lastClick - QPoint(100, 100), end = lastClick + QPoint(100, 100);
    QTest::mousePress(window, Qt::LeftButton, keys, start);
    QTest::mouseMove(window, end);
    QTest::mouseRelease(window, Qt::LeftButton, keys, end);
    QCoreApplication::processEvents();
  };
  sweep(Qt::ShiftModifier);
  QCOMPARE(editor->selectedSourceObjectIndex(), 1);
  sweep(Qt::ShiftModifier | Qt::AltModifier);
  QCOMPARE(editor->selectedObjectCount(), 0);
  if (count == 2 && !active) {
    // Drag from the dock to a free spot on the only remaining bed.
    const auto a = project->objectPosition(1), b = project->objectPosition(0);
    const auto middle = (a + b) * .5f;
    view->requestFitView(middle.x(), 0, middle.z(), 320);
    view->selectView(QStringLiteral("top"));
    QCoreApplication::processEvents();
    const auto start = projectPoint(a.x(), 0, a.z());
    const auto end = projectPoint(b.x(), 0, b.z() + 55);
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, start);
    QTest::mouseMove(window, start + QPoint(-7, 0));
    QTest::mouseMove(window, end);
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, end);
    QCOMPARE(project->plateIndexForObject(1), 0);
    QCOMPARE(project->objectPosition(0), b);
    editor->undo();
    QCOMPARE(project->plateIndexForObject(1), -1);
    QVERIFY((project->objectPosition(1) - a).length() < .001f);
    editor->clearObjectSelection();
  }
  click(1, Qt::RightButton);
  QCOMPARE(editor->contextSourceObjectIndex(), 1);
  QCOMPARE(editor->selectedSourceObjectIndex(), 1);
  QCOMPARE(editor->contextPlateIndex(), -1);
  auto *menu = window->findChild<QObject *>("prepareMoveToPlateMenu");
  QVERIFY(menu);
  QTRY_VERIFY(menu->property("enabled").toBool());
  QTest::keyClick(window, Qt::Key_Escape);
  QVERIFY2(errors.messages().isEmpty(), qPrintable(errors.messages().join('\n')));
}

void QmlInteractiveUiTests::multiModelLeftClickSelectionAndCheckboxAlignment()
{
  QmlScriptErrorCapture scriptErrors;
  QQuickWindow *window = loadMainWindow();
  QVERIFY(window != nullptr);
  const auto cleanup = qScopeGuard([&] { releaseMainWindow(window); });

  backend_->setDirtyProjectChoice(2);
  backend_->topbarNewProject();
  backend_->requestSelectTab(backend_->property("tp3DEditor").toInt());

  auto *editor = qobject_cast<EditorViewModel *>(backend_->editorViewModel());
  auto *project = backend_->findChild<ProjectService *>();
  auto *viewport = window->findChild<RhiViewport *>();
  QVERIFY(editor != nullptr);
  QVERIFY(project != nullptr);
  QVERIFY(viewport != nullptr);

  viewport->selectView(QStringLiteral("top"));
  QCoreApplication::processEvents();
  QTest::qWait(60);

  auto clickObjectSurface = [&](int targetSourceIndex) {
    QCoreApplication::processEvents();
    const auto snap = viewport->currentSceneSnapshot();
    QVERIFY(snap != nullptr);
    for (const OWzx::SceneBatchSnapshot &b : snap->batches) {
      if (b.sourceObjectIndex != targetSourceIndex)
        continue;
      // Offset slightly off dead-center so an already-selected Move gizmo Z-cone
      // does not swallow the surface click from top view.
      const float x = b.worldBounds.minX + 0.28f * (b.worldBounds.maxX - b.worldBounds.minX);
      const float z = b.worldBounds.minZ + 0.28f * (b.worldBounds.maxZ - b.worldBounds.minZ);
      const float y = b.worldBounds.maxY - 1.0f;
      const QPointF local = viewport->projectWorldToScreen(x, y, z);
      const QPoint scenePt = viewport->mapToScene(local).toPoint();
      QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, scenePt);
      QCoreApplication::processEvents();
      return;
    }
    QFAIL("Target sourceObjectIndex batch not found in SceneSnapshot");
  };

  // 1) Two distinct primitives on Plate 0: left-click switches selection both ways.
  QVERIFY(editor->addPrimitiveToPlate(0, {28.0, 28.0, 28.0}, true));
  QVERIFY(editor->addPrimitiveToPlate(1, {28.0, 28.0, 28.0}, true));
  QVERIFY(editor->selectSourceObject(1));
  editor->applyGizmoMoveDelta(60.0f, 0.0f, 0.0f);
  QVERIFY(editor->selectSourceObject(0));
  QTRY_COMPARE(viewport->activePlateObjectIndices().size(), 2);

  clickObjectSurface(1);
  QCOMPARE(editor->selectedSourceObjectIndex(), 1);
  QCOMPARE(viewport->selectedSourceObjectIndex(), 1);

  clickObjectSurface(0);
  QCOMPARE(editor->selectedSourceObjectIndex(), 0);
  QCOMPARE(viewport->selectedSourceObjectIndex(), 0);

  // 2) Clone with auto-arrange: plate membership & viewport activePlateObjectIndices
  //    stay synced via plateDataLoaded -> plateChanged, and all 3 objects are clickable.
  QVERIFY(editor->cloneSelectedObjects(1, true));
  QTRY_COMPARE(viewport->activePlateObjectIndices().size(), 3);
  QVERIFY(editor->selectSourceObject(0));
  clickObjectSurface(2);
  QCOMPARE(editor->selectedSourceObjectIndex(), 2);
  clickObjectSurface(1);
  QCOMPARE(editor->selectedSourceObjectIndex(), 1);
  clickObjectSurface(0);
  QCOMPARE(editor->selectedSourceObjectIndex(), 0);

  // 3) duplicateInstanceAsObject registers the new object on the active plate
  //    so activePlateObjectIndices includes it immediately.
  QVERIFY(project->duplicateInstanceAsObject(0, 0));
  QTRY_COMPARE(viewport->activePlateObjectIndices().size(), 4);
  QVERIFY(project->currentPlateObjectIndices().contains(3));

  // 4) CxCheckBox alignment contract: zero horizontal platform padding,
  //    symmetric vertical padding, indicator & text centers aligned within 1px
  //    at both default and compact constrained heights, and compact empty-text width.
  //    Worker M pixel pass: the probe also hosts a fontSizeLG row and real
  //    OptionRow instances (bool + override) so the rendered-ink scan below
  //    covers the control, the sidebar row layout and the label-vs-checkbox
  //    pairing, not just the item geometry.
  QQmlComponent checkProbe(engine_);
  checkProbe.setData(R"(
    import QtQuick
    import QtQuick.Layouts
    import OWzx
    Rectangle {
      width: 440; height: 500; color: Theme.bgPanel
      readonly property var probeOptionModel: ({
        setValue: function() {},
        setOverrideChecked: function() {}
      })
      ColumnLayout {
        anchors.fill: parent; anchors.margins: 16; spacing: 8
        CxCheckBox { id: c1; objectName: "probeCb1"; text: "克隆后自动排版"; checked: true }
        CxCheckBox { id: c2; objectName: "probeCb2"; text: "Auto-Drop（自动落底）"; checked: false }
        CxCheckBox { id: c3; objectName: "probeCb3"; text: "切割面放置"; checked: true; height: 22; Layout.preferredHeight: 22 }
        CxCheckBox { id: c7; objectName: "probeCb14"; text: "按喷嘴直径自动缩放"; checked: false; font.pixelSize: Theme.fontSizeLG }
        RowLayout {
          spacing: 12
          CxCheckBox { id: c4; objectName: "probeCb4"; text: "翻转"; checked: true }
          CxCheckBox { id: c5; objectName: "probeCb5"; text: "切割为零件"; checked: false }
          Text { objectName: "probeRefText"; text: "对照文字"; color: Theme.textPrimary; font.pixelSize: Theme.fontSizeMD }
          CxCheckBox { id: c6; objectName: "probeCbEmpty"; text: ""; checked: true }
        }
        Column {
          objectName: "probeOptionRowHost"
          Layout.fillWidth: true
          spacing: 4
          OptionRow {
            objectName: "probeOptionBoolRow"
            width: 400
            height: totalHeight
            optionModel: probeOptionModel
            optIdx: 0
            rowIndex: 0
            compact: true
            compactLabelWidth: 210
            compactFieldWidth: 119
            compactEnumWidth: 190
            oType: "bool"
            oKey: "support_material"
            oLabel: "生成支撑结构"
            oVal: true
            oEnabled: true
          }
          OptionRow {
            objectName: "probeOptionOverrideRow"
            width: 400
            height: totalHeight
            optionModel: probeOptionModel
            optIdx: 1
            rowIndex: 1
            compact: true
            compactLabelWidth: 210
            compactFieldWidth: 119
            compactEnumWidth: 190
            oType: "double"
            oKey: "layer_height"
            oLabel: "层高"
            oVal: 0.2
            oOverride: 1
            oOverrideEnabled: true
          }
        }
      }
    }
  )", QUrl(QStringLiteral("qrc:/probe/CheckBoxProbe.qml")));
  QVERIFY2(checkProbe.isReady(), qPrintable(checkProbe.errorString()));
  std::unique_ptr<QQuickItem> probeItem(qobject_cast<QQuickItem *>(checkProbe.create()));
  QVERIFY(probeItem != nullptr);
  probeItem->setParentItem(window->contentItem());
  probeItem->setZ(9999);
  QCoreApplication::processEvents();
  QTest::qWait(50);

  for (const char *name : {"probeCb1", "probeCb2", "probeCb3", "probeCb4", "probeCb5", "probeCb14"}) {
    auto *cb = probeItem->findChild<QQuickItem *>(QString::fromLatin1(name));
    QVERIFY(cb != nullptr);
    auto *ind = cb->property("indicator").value<QQuickItem *>();
    auto *cnt = cb->property("contentItem").value<QQuickItem *>();
    QVERIFY(ind != nullptr);
    QVERIFY(cnt != nullptr);
    // Horizontal padding stays zero (the original macOS platform-default bug
    // injected asymmetric 6px side padding). Vertical padding is deliberately
    // asymmetric by up to the optical ink shift (worker-M pixel pass) — bound
    // it instead of requiring exact symmetry; the empty-text control still
    // pins exact 2/2 symmetry below.
    QCOMPARE(cb->property("leftPadding").toReal(), 0.0);
    QCOMPARE(cb->property("rightPadding").toReal(), 0.0);
    QVERIFY2(qAbs(cb->property("topPadding").toReal() - cb->property("bottomPadding").toReal()) <= 2.0,
             qPrintable(QStringLiteral("%1 vertical padding asymmetry %2 exceeds the optical-shift bound")
                            .arg(QString::fromLatin1(name))
                            .arg(cb->property("topPadding").toReal() - cb->property("bottomPadding").toReal())));
    const qreal indCenterY = ind->y() + ind->height() * 0.5;
    const qreal cntCenterY = cnt->y() + cnt->height() * 0.5;
    QVERIFY2(qAbs(indCenterY - cntCenterY) <= 1.0,
             qPrintable(QStringLiteral("%1 indicator centerY=%2 vs content centerY=%3")
                            .arg(QString::fromLatin1(name)).arg(indCenterY).arg(cntCenterY)));
    QVERIFY2(cnt->height() >= cnt->property("contentHeight").toReal() - 1.0,
             qPrintable(QStringLiteral("%1 content height=%2 < text contentHeight=%3")
                            .arg(QString::fromLatin1(name)).arg(cnt->height())
                            .arg(cnt->property("contentHeight").toReal())));
  }
  auto *cbEmpty = probeItem->findChild<QQuickItem *>(QStringLiteral("probeCbEmpty"));
  QVERIFY(cbEmpty != nullptr);
  QCOMPARE(cbEmpty->implicitWidth(), 18.0);
  QCOMPARE(cbEmpty->property("topPadding").toReal(), cbEmpty->property("bottomPadding").toReal());

  // 4b) Rendered-ink alignment: grab the composited window and scan the actual
  //     ink rows of the indicator square vs the label text. The geometric
  //     item-center check above passes even when the glyphs ride high in the
  //     line box (macOS CoreText lays 12px HarmonyOS CJK ink ~1.9px above the
  //     line-box center), which is exactly what the user saw. Tolerance is
  //     1.0 logical px (2 device rows at Retina).
  const auto windowItem = window->contentItem();
  struct InkSpan {
    qreal top = -1.0;
    qreal bottom = -1.0;
    bool ok() const { return top >= 0.0; }
    qreal center() const { return (top + bottom) * 0.5; }
  };
  const auto scanInk = [](const QImage &shot, const QRectF &logicalRect,
                          const QColor &bg) -> InkSpan {
    InkSpan span;
    if (shot.isNull())
      return span;
    const qreal dpr = shot.devicePixelRatio();
    const int x0 = qBound(0, qRound(logicalRect.left() * dpr), shot.width() - 1);
    const int x1 = qBound(0, qRound(logicalRect.right() * dpr), shot.width() - 1);
    const int yLo = qBound(0, qRound(logicalRect.top() * dpr) - int(2 * dpr), shot.height() - 1);
    const int yHi = qBound(0, qRound(logicalRect.bottom() * dpr) + int(2 * dpr), shot.height() - 1);
    for (int y = yLo; y <= yHi; ++y) {
      bool ink = false;
      for (int x = x0; x <= x1 && !ink; ++x) {
        const QColor c = shot.pixelColor(x, y);
        ink = qAbs(c.red() - bg.red()) > 28 || qAbs(c.green() - bg.green()) > 28
              || qAbs(c.blue() - bg.blue()) > 28;
      }
      if (ink) {
        if (!span.ok())
          span.top = y / dpr;
        span.bottom = y / dpr;
      }
    }
    return span;
  };
  const auto assertCheckboxInkCentered = [&](QQuickWindow *win, const QImage &shot,
                                             QQuickItem *cb, const QString &tag) {
    QVERIFY2(shot.isNull() == false, "grabWindow must produce an image for the ink scan");
    auto *ind = cb->property("indicator").value<QQuickItem *>();
    QVERIFY2(ind != nullptr, qPrintable(tag + QStringLiteral(" must expose an indicator")));
    const QRectF indRect = ind->mapToItem(win->contentItem(),
                                          QRectF(0, 0, ind->width(), ind->height()));
    // Background sample: the indicator's own corner sits outside the 15px
    // box (1.5px inset), so it is always plain row background.
    const qreal dpr = shot.devicePixelRatio();
    const QColor bg = shot.pixelColor(int((indRect.left() + 1.0) * dpr),
                                      int((indRect.top() + 1.0) * dpr));
    const QPointF textTopLeft = cb->mapToItem(win->contentItem(),
                                              QPointF(ind->width() + 4.0, 0.0));
    const QRectF textRect(textTopLeft,
                          QSizeF(qMax<qreal>(0.0, cb->width() - ind->width() - 6.0),
                                 cb->height()));
    const InkSpan box = scanInk(shot, indRect, bg);
    const InkSpan text = scanInk(shot, textRect, bg);
    QVERIFY2(box.ok(), qPrintable(tag + QStringLiteral(": no indicator ink found in the shot")));
    QVERIFY2(text.ok(), qPrintable(tag + QStringLiteral(": no label ink found in the shot")));
    QVERIFY2(qAbs(text.center() - box.center()) <= 1.0,
             qPrintable(QStringLiteral("%1: rendered ink centers differ by %2px (box=%3..%4, text=%5..%6)")
                            .arg(tag)
                            .arg(text.center() - box.center(), 0, 'f', 2)
                            .arg(box.top, 0, 'f', 1).arg(box.bottom, 0, 'f', 1)
                            .arg(text.top, 0, 'f', 1).arg(text.bottom, 0, 'f', 1)));
  };
  {
    const QImage probeShot = window->grabWindow();
    for (const char *name : {"probeCb1", "probeCb2", "probeCb3", "probeCb4", "probeCb5", "probeCb14"}) {
      auto *cb = probeItem->findChild<QQuickItem *>(QString::fromLatin1(name));
      QVERIFY(cb != nullptr);
      assertCheckboxInkCentered(window, probeShot, cb, QString::fromLatin1(name));
    }

    // 4c) Real OptionRow layouts: the bool-row checkbox (textless, box vs the
    //     row label) and the override checkbox inside the label column must
    //     ink-center against the label text too.
    auto *boolRow = probeItem->findChild<QQuickItem *>(QStringLiteral("probeOptionBoolRow"));
    auto *overrideRow = probeItem->findChild<QQuickItem *>(QStringLiteral("probeOptionOverrideRow"));
    QVERIFY2(boolRow != nullptr && overrideRow != nullptr,
             "OptionRow probes must instantiate");
    const auto findDescendant = [](QQuickItem *rootItem, const QString &text,
                                   bool wantCheckBox) -> QQuickItem * {
      QList<QQuickItem *> all;
      const std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
        all.append(item);
        for (QQuickItem *child : item->childItems())
          walk(child);
      };
      walk(rootItem);
      for (QQuickItem *it : all) {
        if (!it->isVisible())
          continue;
        const bool isCheckBox = std::strstr(it->metaObject()->className(), "heckBox") != nullptr;
        const bool isText = std::strstr(it->metaObject()->className(), "Text") != nullptr;
        if ((wantCheckBox && isCheckBox) || (!wantCheckBox && isText && !text.isEmpty()))
          if (it->property("text").toString() == text)
            return it;
      }
      return nullptr;
    };
    // The bool/override clusters load through asynchronous Loaders.
    QTRY_VERIFY_WITH_TIMEOUT(findDescendant(boolRow, QString(), true) != nullptr, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(findDescendant(overrideRow, QString(), true) != nullptr, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(findDescendant(boolRow, QStringLiteral("生成支撑结构"), false) != nullptr, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(findDescendant(overrideRow, QStringLiteral("层高"), false) != nullptr, 5000);
    {
      const QImage rowShot = window->grabWindow();
      auto *rowBox = findDescendant(boolRow, QString(), true);
      auto *rowLabel = findDescendant(boolRow, QStringLiteral("生成支撑结构"), false);
      auto *overrideBox = findDescendant(overrideRow, QString(), true);
      auto *overrideLabel = findDescendant(overrideRow, QStringLiteral("层高"), false);
      QVERIFY(rowBox != nullptr && rowLabel != nullptr);
      QVERIFY(overrideBox != nullptr && overrideLabel != nullptr);
      // Label text vs its row's checkbox box: same ink scan from the label's
      // own bounds, paired against the checkbox indicator.
      const auto assertPair = [&](QQuickItem *box, QQuickItem *label, const QString &tag) {
        auto *ind = box->property("indicator").value<QQuickItem *>();
        QVERIFY2(ind != nullptr, qPrintable(tag + QStringLiteral(" must expose an indicator")));
        const QRectF indRect = ind->mapToItem(windowItem,
                                              QRectF(0, 0, ind->width(), ind->height()));
        const qreal dpr2 = rowShot.devicePixelRatio();
        const QColor bg = rowShot.pixelColor(int((indRect.left() + 1.0) * dpr2),
                                             int((indRect.top() + 1.0) * dpr2));
        const InkSpan boxInk = scanInk(rowShot, indRect, bg);
        const InkSpan labelInk = scanInk(rowShot,
                                         label->mapToItem(windowItem,
                                                          QRectF(0, 0, label->width(), label->height())),
                                         bg);
        QVERIFY2(boxInk.ok() && labelInk.ok(), qPrintable(tag + QStringLiteral(": ink not found")));
        QVERIFY2(qAbs(labelInk.center() - boxInk.center()) <= 1.0,
                 qPrintable(QStringLiteral("%1: label ink vs checkbox ink differ by %2px")
                                .arg(tag).arg(labelInk.center() - boxInk.center(), 0, 'f', 2)));
      };
      assertPair(rowBox, rowLabel, QStringLiteral("probeOptionBoolRow.labelPair"));
      assertPair(overrideBox, overrideLabel, QStringLiteral("probeOptionOverrideRow.labelPair"));
    }

    const QString shotOut = qEnvironmentVariable("OWZX_CHECKBOX_SHOT_OUT");
    if (!shotOut.isEmpty() && !probeShot.isNull()) {
      const qreal dpr = window->devicePixelRatio();
      probeShot.copy(0, 0, qMin(probeShot.width(), int(440 * dpr)),
                     qMin(probeShot.height(), int(500 * dpr))).save(shotOut);
    }
  }

  // 4d) Real CloneDialog flow: the auto-arrange checkbox renders inside the
  //     dialog shell's ColumnLayout; its ink must center against the box the
  //     same way the probe controls do.
  probeItem->setVisible(false);
  QVERIFY(QMetaObject::invokeMethod(editor, "requestCloneDialog"));
  QCoreApplication::processEvents();
  QObject *cloneDialog = window->findChild<QObject *>(QStringLiteral("cloneDialog"));
  QVERIFY2(cloneDialog != nullptr, "requestCloneDialog must open the real CloneDialog");
  QTRY_VERIFY_WITH_TIMEOUT(cloneDialog->property("visible").toBool(), 3000);
  {
    QList<QQuickItem *> all;
    const std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
      all.append(item);
      for (QQuickItem *child : item->childItems())
        walk(child);
    };
    walk(windowItem);
    QQuickItem *autoArrange = nullptr;
    QQuickItem *cancelButton = nullptr;
    for (QQuickItem *it : all) {
      if (!it->isVisible())
        continue;
      const QString text = it->property("text").toString();
      if (autoArrange == nullptr && text == QStringLiteral("克隆后自动排版")
          && std::strstr(it->metaObject()->className(), "heckBox") != nullptr)
        autoArrange = it;
      if (cancelButton == nullptr && text == QStringLiteral("取消")
          && std::strstr(it->metaObject()->className(), "Button") != nullptr)
        cancelButton = it;
    }
    QVERIFY2(autoArrange != nullptr, "CloneDialog auto-arrange checkbox must be visible");
    const QImage dialogShot = window->grabWindow();
    assertCheckboxInkCentered(window, dialogShot, autoArrange, QStringLiteral("cloneDialog.autoArrange"));
    QVERIFY2(cancelButton != nullptr, "CloneDialog cancel button must be visible");
    const QPointF c = cancelButton->mapToScene(QPointF(cancelButton->width() * 0.5,
                                                       cancelButton->height() * 0.5));
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, c.toPoint());
    QCoreApplication::processEvents();
  }
  QTRY_VERIFY_WITH_TIMEOUT(!cloneDialog->property("visible").toBool(), 3000);
  probeItem->setVisible(true);

  // 4e) Real PrepareCutPanels surface: the After-cut group (planar mode) and
  //     the cut-to-parts row render their checkbox labels inside the gizmo
  //     panel layout; assert their rendered ink centering as well.
  {
    const char *cutHarness = R"QML(
    import QtQuick
    import OWzx
    Item {
        id: cutRoot
        required property QtObject editorVm
        property QtObject viewportMock: QtObject { property int gizmoMode: 5 }
        width: 900; height: 640
        PrepareCutPanels {
            anchors.fill: parent
            editorVm: cutRoot.editorVm
            viewport3d: cutRoot.viewportMock
            gizmoPanelTopOffset: 0
        }
    }
  )QML";
    ProjectService cutProject;
    SliceService cutSlice(&cutProject);
    QVERIFY(cutProject.addPrimitiveToPlate(0) >= 0);
    EditorViewModel cutEditor(&cutProject, &cutSlice);
    cutEditor.rebuildAndNotify();
    cutEditor.selectObject(0);
    QQmlComponent cutComp(engine_);
    cutComp.setData(QByteArray(cutHarness), QUrl(QStringLiteral("qrc:/qml/OWzx/panels/prepare/CutInkHarness.qml")));
    QVERIFY2(!cutComp.isError(), qPrintable(cutComp.errorString()));
    QQuickWindow cutWin;
    cutWin.resize(900, 640);
    std::unique_ptr<QObject> cutObj(cutComp.createWithInitialProperties(
        QVariantMap{{"editorVm", QVariant::fromValue<QObject *>(&cutEditor)}}));
    QVERIFY2(cutObj != nullptr, qPrintable(cutComp.errorString()));
    auto *cutPage = qobject_cast<QQuickItem *>(cutObj.get());
    QVERIFY(cutPage != nullptr);
    cutPage->setParentItem(cutWin.contentItem());
    cutObj->setParent(&cutWin);
    cutObj.release();
    cutWin.show();
    QTest::qWaitForWindowExposed(&cutWin);
    for (int pump = 0; pump < 6; ++pump) {
      (void)cutWin.grabWindow();
      QCoreApplication::processEvents();
      QTest::qWait(40);
    }
    const QImage cutShot = cutWin.grabWindow();
    QList<QQuickItem *> cutAll;
    const std::function<void(QQuickItem *)> cutWalk = [&](QQuickItem *item) {
      cutAll.append(item);
      for (QQuickItem *child : item->childItems())
        cutWalk(child);
    };
    cutWalk(cutWin.contentItem());
    int cutInkChecks = 0;
    for (const QString &label : {QStringLiteral("切割面放置"), QStringLiteral("翻转"),
                                 QStringLiteral("切割为零件")}) {
      for (QQuickItem *it : cutAll) {
        if (it->isVisible() && it->property("text").toString() == label
            && std::strstr(it->metaObject()->className(), "heckBox") != nullptr) {
          assertCheckboxInkCentered(&cutWin, cutShot, it,
                                    QStringLiteral("cutPanel.") + label);
          ++cutInkChecks;
        }
      }
    }
    QVERIFY2(cutInkChecks >= 3,
             "the After-cut group (2x 切割面放置 + 2x 翻转) and 切割为零件 must render");
    cutPage->setParentItem(nullptr);
    // cutObj.release() above handed ownership to cutWin (setParent); the
    // unique_ptr now holds nullptr, so calling deleteLater() through it is a
    // null dereference. cutWin (stack) destroys the object at block exit.
  }

  QVERIFY2(scriptErrors.messages().isEmpty(),
           qPrintable(QStringLiteral("QML script errors: %1")
                          .arg(scriptErrors.messages().join(QStringLiteral("; ")))));
}

// Optical vertical centering regression for CxComboBox (the recurring user
// report: "Combo box 组合框显示的文字还是偏上"). Three stacked defects made
// the label ride high: the closed combo's currentText had NO vertical anchors
// (it centered inside its own line-box sliver pinned at y=0), the popup
// delegate inherited the Basic style's control-level ItemDelegate padding:12
// (a 2px content strip in a 26px row, text pinned to the row's bottom half),
// and AlignVCenter leaves the rendered CJK ink ~1.9px above the line-box
// center on macOS HarmonyOS Sans SC. This slot locks the zero-padding
// contract and pixel-verifies the rendered ink center against the control's
// geometric center for every height / language / frame / swatch-chip
// variant, plus the open popup's delegate rows. OWZX_COMBOBOX_SHOT_OUT saves
// the probe grabs for human inspection (same contract as
// OWZX_CHECKBOX_SHOT_OUT).
void QmlInteractiveUiTests::comboBoxOpticalVerticalAlignment()
{
  QmlScriptErrorCapture scriptErrors;
  QQmlComponent comp(engine_);
  comp.setData(R"QML(
    import QtQuick
    import QtQuick.Layouts
    import OWzx
    Rectangle {
      width: 440; height: 440; color: Theme.bgPanel
      ColumnLayout {
        anchors.fill: parent; anchors.margins: 16; spacing: 10
        CxComboBox {
          id: c24; objectName: "probeCombo24"
          Layout.preferredWidth: 260
          height: 24; Layout.preferredHeight: 24
          model: ["0.20mm 标准 @K1C", "0.08mm 深度 @K1C", "0.32mm 粗 @K1C"]
        }
        CxComboBox {
          id: c28; objectName: "probeCombo28"
          Layout.preferredWidth: 260
          model: ["克隆后自动排版", "克隆后手动放置", "仅克隆几何"]
        }
        CxComboBox {
          id: c30; objectName: "probeCombo30"
          Layout.preferredWidth: 260
          height: 30; Layout.preferredHeight: 30
          model: ["Generic PLA", "Generic PETG", "Generic ABS"]
        }
        CxComboBox {
          id: cFlat; objectName: "probeComboFlat"
          Layout.preferredWidth: 260
          frameless: true
          model: ["支撑材料层", "无支撑", "仅悬垂"]
        }
        CxComboBox {
          id: cFlatEn; objectName: "probeComboFlatEn"
          Layout.preferredWidth: 260
          frameless: true
          model: ["Generic PLA", "Generic PETG"]
        }
        CxComboBox {
          id: cSwatch; objectName: "probeComboSwatch"
          Layout.preferredWidth: 260
          model: ["红色 PLA", "无", "绿色 PETG"]
          swatchColors: ["#FF0000", "", "#00FF00"]
          swatchLabels: ["1", "", "2"]
        }
      }
    }
  )QML", QUrl(QStringLiteral("qrc:/probe/ComboBoxInkProbe.qml")));
  QVERIFY2(comp.isReady(), qPrintable(comp.errorString()));

  QQuickWindow *win = new QQuickWindow;
  win->resize(440, 440);
  std::unique_ptr<QObject> obj(comp.create());
  QVERIFY2(obj != nullptr, qPrintable(comp.errorString()));
  QQuickItem *probe = qobject_cast<QQuickItem *>(obj.get());
  QVERIFY(probe != nullptr);
  probe->setParentItem(win->contentItem());
  probe->setZ(9999);
  obj->setParent(win);
  obj.release();
  win->show();
  QTest::qWaitForWindowExposed(win);
  pumpWindow(win);
  QTest::qWait(50);
  QQuickItem *windowItem = win->contentItem();

  struct InkSpan {
    qreal top = -1.0;
    qreal bottom = -1.0;
    bool ok() const { return top >= 0.0; }
    qreal center() const { return (top + bottom) * 0.5; }
  };
  const auto scanInk = [](const QImage &shot, const QRectF &logicalRect,
                          const QColor &bg) -> InkSpan {
    InkSpan span;
    if (shot.isNull())
      return span;
    const qreal dpr = shot.devicePixelRatio();
    const int x0 = qBound(0, qRound(logicalRect.left() * dpr), shot.width() - 1);
    const int x1 = qBound(0, qRound(logicalRect.right() * dpr), shot.width() - 1);
    const int yLo = qBound(0, qRound(logicalRect.top() * dpr), shot.height() - 1);
    const int yHi = qBound(0, qRound(logicalRect.bottom() * dpr), shot.height() - 1);
    for (int y = yLo; y <= yHi; ++y) {
      bool ink = false;
      for (int x = x0; x <= x1 && !ink; ++x) {
        const QColor c = shot.pixelColor(x, y);
        ink = qAbs(c.red() - bg.red()) > 28 || qAbs(c.green() - bg.green()) > 28
              || qAbs(c.blue() - bg.blue()) > 28;
      }
      if (ink) {
        if (!span.ok())
          span.top = y / dpr;
        span.bottom = y / dpr;
      }
    }
    return span;
  };

  // 1) Contract locks: the explicit zero vertical padding and the full-height
  //    contentItem (the style must not inset the custom contentItem again).
  struct ComboCase {
    const char *name;
    bool hasSwatch;
  };
  const ComboCase cases[] = {
    {"probeCombo24", false}, {"probeCombo28", false}, {"probeCombo30", false},
    {"probeComboFlat", false}, {"probeComboFlatEn", false}, {"probeComboSwatch", true},
  };
  for (const ComboCase &c : cases) {
    auto *combo = probe->findChild<QQuickItem *>(QString::fromLatin1(c.name));
    QVERIFY2(combo != nullptr, qPrintable(QStringLiteral("%1 must instantiate").arg(c.name)));
    QCOMPARE(combo->property("topPadding").toReal(), 0.0);
    QCOMPARE(combo->property("bottomPadding").toReal(), 0.0);
    auto *cnt = combo->property("contentItem").value<QQuickItem *>();
    QVERIFY2(cnt != nullptr, qPrintable(QStringLiteral("%1 contentItem missing").arg(c.name)));
    QVERIFY2(qAbs(cnt->height() - combo->height()) <= 0.5,
             qPrintable(QStringLiteral("%1 contentItem height %2 must fill control height %3")
                            .arg(c.name).arg(cnt->height()).arg(combo->height())));
  }

  // 2) Pixel-ink leg, closed combos: the rendered text ink center must sit
  //    within 1.0 logical px of the control's geometric center. The scan
  //    window clears the 1px border rows (3px insets) and the chevron zone
  //    (right 24px); the swatch case skips the chip column (left 30px).
  const auto assertComboInkCentered = [&](QQuickWindow *w, const QImage &shot,
                                          QQuickItem *combo, bool withSwatch,
                                          const QString &tag) {
    QVERIFY2(shot.isNull() == false, "grabWindow must produce an image for the ink scan");
    const QRectF rect = combo->mapToItem(w->contentItem(),
                                         QRectF(0, 0, combo->width(), combo->height()));
    const qreal dpr = shot.devicePixelRatio();
    // Background sample outside the control: the probe base equals the
    // combo's own flat panel fill, and the frameless variant is transparent
    // over the same fill.
    const QColor bg = shot.pixelColor(qBound(0, qRound((rect.left() - 8) * dpr), shot.width() - 1),
                                      qRound(rect.center().y() * dpr));
    const qreal scanLeft = rect.left() + (withSwatch ? 30.0 : 10.0);
    const QRectF textRect(scanLeft, rect.top() + 3.0,
                          qMax<qreal>(10.0, rect.right() - 24.0 - scanLeft),
                          rect.height() - 6.0);
    const InkSpan text = scanInk(shot, textRect, bg);
    QVERIFY2(text.ok(), qPrintable(tag + QStringLiteral(": no label ink found in the shot")));
    QVERIFY2(qAbs(text.center() - rect.center().y()) <= 1.0,
             qPrintable(QStringLiteral("%1: text ink centerY=%2 vs control centerY=%3 (ink %4..%5, box %6..%7)")
                            .arg(tag)
                            .arg(text.center(), 0, 'f', 2).arg(rect.center().y(), 0, 'f', 2)
                            .arg(text.top, 0, 'f', 1).arg(text.bottom, 0, 'f', 1)
                            .arg(rect.top(), 0, 'f', 1).arg(rect.bottom(), 0, 'f', 1)));
  };

  const QImage closedShot = win->grabWindow();
  for (const ComboCase &c : cases) {
    auto *combo = probe->findChild<QQuickItem *>(QString::fromLatin1(c.name));
    assertComboInkCentered(win, closedShot, combo, c.hasSwatch, QString::fromLatin1(c.name));
  }

  // 2b) The swatch chip itself is geometrically centered ink: its rendered
  //     block must sit on the control center too (it pairs with the label).
  {
    auto *combo = probe->findChild<QQuickItem *>(QStringLiteral("probeComboSwatch"));
    QList<QQuickItem *> comboItems;
    collectItems(combo, comboItems);
    QQuickItem *chip = nullptr;
    for (QQuickItem *it : comboItems) {
      if (it->isVisible() && it->metaObject()->className()
          && std::strstr(it->metaObject()->className(), "SwatchChip") != nullptr) {
        chip = it;
        break;
      }
    }
    QVERIFY2(chip != nullptr, "the closed swatch combo must render its chip");
    const QRectF rect = combo->mapToItem(windowItem,
                                         QRectF(0, 0, combo->width(), combo->height()));
    const QRectF chipRect = chip->mapToItem(windowItem,
                                            QRectF(0, 0, chip->width(), chip->height()));
    const qreal dpr = closedShot.devicePixelRatio();
    const QColor bg = closedShot.pixelColor(qBound(0, qRound((rect.left() - 8) * dpr), closedShot.width() - 1),
                                            qRound(rect.center().y() * dpr));
    const InkSpan chipInk = scanInk(closedShot, chipRect, bg);
    QVERIFY2(chipInk.ok(), "the swatch chip block must produce ink in the shot");
    QVERIFY2(qAbs(chipInk.center() - rect.center().y()) <= 1.0,
             qPrintable(QStringLiteral("probeComboSwatch.chip: chip ink centerY=%1 vs control centerY=%2")
                            .arg(chipInk.center(), 0, 'f', 2).arg(rect.center().y(), 0, 'f', 2)));
  }

  // 3) Popup delegate leg: zero delegate padding + the entry label filling
  //    the row + the row's ink centered like the closed combos.
  auto *combo28 = probe->findChild<QQuickItem *>(QStringLiteral("probeCombo28"));
  QVERIFY(combo28 != nullptr);
  QObject *popup = combo28->property("popup").value<QObject *>();
  QVERIFY2(popup != nullptr, "probeCombo28.popup is null");
  QVERIFY(QMetaObject::invokeMethod(popup, "open"));
  QTRY_VERIFY_WITH_TIMEOUT(popup->property("visible").toBool(), 3000);
  QQuickItem *listView = nullptr;
  {
    QList<QQuickItem *> winItems;
    collectItems(windowItem, winItems);
    for (QQuickItem *item : winItems) {
      if (item->isVisible() && item->metaObject()->className()
          && std::strstr(item->metaObject()->className(), "ListView") != nullptr) {
        listView = item;
        break;
      }
    }
  }
  QVERIFY2(listView != nullptr, "the combo popup must host a ListView");
  QQuickItem *entry = nullptr;
  QMetaObject::invokeMethod(listView, "itemAtIndex", Q_RETURN_ARG(QQuickItem *, entry), Q_ARG(int, 0));
  QVERIFY2(entry != nullptr && entry->isVisible(), "popup entry 0 must be instantiated");
  QCOMPARE(entry->property("topPadding").toReal(), 0.0);
  QCOMPARE(entry->property("bottomPadding").toReal(), 0.0);
  QCOMPARE(entry->property("leftPadding").toReal(), 0.0);
  QCOMPARE(entry->property("rightPadding").toReal(), 0.0);
  QQuickItem *entryLabel = nullptr;
  {
    QList<QQuickItem *> entryItems;
    collectItems(entry, entryItems);
    for (QQuickItem *it : entryItems) {
      if (it->objectName() == QStringLiteral("cxComboEntryLabel")) {
        entryLabel = it;
        break;
      }
    }
  }
  QVERIFY2(entryLabel != nullptr, "popup entry 0 must host the cxComboEntryLabel");
  const QRectF rowRect = entry->mapToItem(windowItem,
                                          QRectF(0, 0, entry->width(), entry->height()));
  QVERIFY2(qAbs(entryLabel->mapToItem(windowItem, QPointF(0, 0)).y()
                + entryLabel->height() * 0.5 - rowRect.center().y()) <= 1.0,
           qPrintable(QStringLiteral("delegate label centerY must match the row center (label h=%1, row h=%2)")
                          .arg(entryLabel->height()).arg(entry->height())));
  {
    const QImage popupShot = win->grabWindow();
    const qreal dpr = popupShot.devicePixelRatio();
    const QColor bg = popupShot.pixelColor(qRound((rowRect.left() + 3.0) * dpr),
                                           qRound(rowRect.center().y() * dpr));
    // Inset 3px: row 0 shares its first pixel row/column with the popup's
    // 1px border, which must not count as label ink.
    const QRectF labelRect = entryLabel->mapToItem(
        windowItem, QRectF(0, 0, entryLabel->width(), entryLabel->height()));
    const QRectF scanRect(labelRect.left() + 3.0, labelRect.top() + 3.0,
                          qMax<qreal>(10.0, labelRect.width() - 6.0),
                          qMax<qreal>(10.0, labelRect.height() - 6.0));
    const InkSpan labelInk = scanInk(popupShot, scanRect, bg);
    QVERIFY2(labelInk.ok(), "popup delegate label must produce ink in the shot");
    QVERIFY2(qAbs(labelInk.center() - rowRect.center().y()) <= 1.0,
             qPrintable(QStringLiteral("delegate ink centerY=%1 vs row centerY=%2 (ink %3..%4, row %5..%6)")
                            .arg(labelInk.center(), 0, 'f', 2).arg(rowRect.center().y(), 0, 'f', 2)
                            .arg(labelInk.top, 0, 'f', 1).arg(labelInk.bottom, 0, 'f', 1)
                            .arg(rowRect.top(), 0, 'f', 1).arg(rowRect.bottom(), 0, 'f', 1)));
  }

  // 4) QA visual hooks: closed-probe grab, then the open-popup grab.
  const QString shotOut = qEnvironmentVariable("OWZX_COMBOBOX_SHOT_OUT");
  if (!shotOut.isEmpty()) {
    const qreal dpr = win->devicePixelRatio();
    if (!closedShot.isNull()) {
      closedShot.copy(0, 0, qMin(closedShot.width(), int(440 * dpr)),
                      qMin(closedShot.height(), int(440 * dpr))).save(shotOut);
    }
    const QImage popupShot2 = win->grabWindow();
    if (!popupShot2.isNull()) {
      const int dot = shotOut.lastIndexOf(QLatin1Char('.'));
      const QString popupPath = dot > 0 ? shotOut.left(dot) + QStringLiteral(".popup")
                                              + shotOut.mid(dot)
                                        : shotOut + QStringLiteral(".popup");
      popupShot2.copy(0, 0, qMin(popupShot2.width(), int(440 * dpr)),
                      qMin(popupShot2.height(), int(440 * dpr))).save(popupPath);
    }
  }
  QMetaObject::invokeMethod(popup, "close");
  win->hide();
  win->deleteLater();
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

  QVERIFY2(scriptErrors.messages().isEmpty(),
           qPrintable(QStringLiteral("QML script errors: %1")
                          .arg(scriptErrors.messages().join(QStringLiteral("; ")))));
}


// Opt-in real-click offscreen screenshot matrix for independent visual
// acceptance. Triggered from viewportToolbarClearsTopbarAndAiSidebar() ONLY
// when OWZX_UI_VISUAL_MATRIX=1 (no new slot, so regular ctest adds zero
// skips). Requires OWZX_UI_SHOTS_DIR=<dir> and fails on any missing target,
// failed assertion, or unsaved PNG (never silently skips).
//
// Run:
//   OWZX_UI_VISUAL_MATRIX=1 OWZX_UI_SHOTS_DIR=<dir> \
//   QT_QPA_PLATFORM=offscreen QT_QUICK_BACKEND=software QT_SCALE_FACTOR=1 \
//   ./build/QmlInteractiveUiTests viewportToolbarClearsTopbarAndAiSidebar
void QmlInteractiveUiTests::runVisualAcceptanceMatrix(QQuickWindow *window)
{
  QVERIFY2(window != nullptr, "runVisualAcceptanceMatrix: window is null");
  QVERIFY2(!shotsDir_.isEmpty(),
           "runVisualAcceptanceMatrix: OWZX_UI_SHOTS_DIR must be set when OWZX_UI_VISUAL_MATRIX=1");
  QVERIFY2(QDir().mkpath(shotsDir_),
           qPrintable(QStringLiteral("cannot create OWZX_UI_SHOTS_DIR: %1").arg(shotsDir_)));

  auto *settings = qobject_cast<SettingsViewModel *>(backend_->settingsViewModel());
  auto *editor = qobject_cast<EditorViewModel *>(backend_->editorViewModel());
  QVERIFY2(settings != nullptr && editor != nullptr,
           "runVisualAcceptanceMatrix: settingsViewModel and editorViewModel are required");

  const int prevTheme = settings->themeIndex();
  const int prevLang = settings->languageIndex();
  const bool prevAi = settings->property("aiEnabled").toBool();
  const int prevCanvasType = editor->activeCanvasType();
  const int prevPage = backend_->currentPage();
  const QSize prevSize = window->size();

  const auto langConn = connect(backend_, &BackendContext::languageChanged,
                                engine_, &QQmlApplicationEngine::retranslate);
  const auto cleanup = qScopeGuard([&] {
    window->setProperty("aiChatOpen", false);
    settings->setProperty("aiEnabled", prevAi);
    settings->setThemeIndex(prevTheme);
    settings->setLanguageIndex(prevLang);
    backend_->requestSelectTab(prevPage);
    backend_->requestChangeViewMode(prevCanvasType);
    window->resize(prevSize);
    disconnect(langConn);
    QCoreApplication::processEvents();
  });

  QJsonArray manifest;
  int capturedCount = 0;
  int failedCount = 0;

  auto settle = [&](int ms = 140) {
    QCoreApplication::processEvents();
    QTest::qWait(ms);
    QCoreApplication::processEvents();
  };

  auto capture = [&](const QString &name, const QString &category,
                     int w, int h, int themeIdx, int langIdx, bool aiOpen,
                     int expectedMode, int actualMode, bool panelVerified,
                     const QString &errorNote = QString()) {
    const QString file = name + QStringLiteral(".png");
    const QString outPath = QDir(shotsDir_).filePath(file);
    QVERIFY2(!QFileInfo::exists(outPath), qPrintable(outPath));
    QCOMPARE(window->size(), QSize(w, h));
    const QImage img = grabRenderedFrame(window, file);
    const QFileInfo fi(outPath);
    const bool fileOk = !img.isNull() && fi.exists() && fi.size() > 0;
    const bool ok = fileOk && errorNote.isEmpty();
    if (ok)
      ++capturedCount;
    else
      ++failedCount;

    QJsonObject entry;
    entry.insert(QStringLiteral("name"), name);
    entry.insert(QStringLiteral("file"), file);
    entry.insert(QStringLiteral("category"), category);
    entry.insert(QStringLiteral("width"), w);
    entry.insert(QStringLiteral("height"), h);
    entry.insert(QStringLiteral("theme"), themeIdx <= 0 ? QStringLiteral("dark") : QStringLiteral("light"));
    entry.insert(QStringLiteral("languageIndex"), langIdx);
    entry.insert(QStringLiteral("aiOpen"), aiOpen);
    entry.insert(QStringLiteral("expectedGizmoMode"), expectedMode);
    entry.insert(QStringLiteral("actualGizmoMode"), actualMode);
    entry.insert(QStringLiteral("panelVerified"), panelVerified);
    entry.insert(QStringLiteral("saved"), fileOk);
    entry.insert(QStringLiteral("fileBytes"), static_cast<qint64>(fi.exists() ? fi.size() : 0));
    entry.insert(QStringLiteral("imageSize"),
                 QStringLiteral("%1x%2").arg(img.width()).arg(img.height()));
    if (!errorNote.isEmpty())
      entry.insert(QStringLiteral("error"), errorNote);
    manifest.append(entry);

    QVERIFY2(fileOk,
             qPrintable(QStringLiteral("screenshot failed to save: %1 (null=%2 exists=%3 bytes=%4)")
                            .arg(outPath)
                            .arg(img.isNull())
                            .arg(fi.exists())
                            .arg(fi.exists() ? fi.size() : 0)));
  };

  auto switchThemeVerified = [&](const QString &themeName, int themeIdx) {
    settings->setThemeIndex(themeIdx);
    QTRY_COMPARE_WITH_TIMEOUT(settings->themeIndex(), themeIdx, 3000);
    QTRY_COMPARE_WITH_TIMEOUT(backend_->qmlTheme(), themeName, 3000);
    settle(120);
  };

  auto switchLanguageVerified = [&](int langIdx) {
    settings->setLanguageIndex(langIdx);
    QTRY_COMPARE_WITH_TIMEOUT(settings->languageIndex(), langIdx, 3000);
    settle(160);
  };

  auto switchPageVerified = [&](int tabPos, int canvasType = 0) {
    backend_->requestSelectTab(tabPos);
    QTRY_COMPARE_WITH_TIMEOUT(backend_->currentPage(), tabPos, 5000);
    if (tabPos == backend_->tp3DEditor() || tabPos == backend_->tpPreview()) {
      const int mode = tabPos == backend_->tpPreview() ? backend_->vmPreview() : canvasType;
      if (mode == backend_->vmAssembleView())
        backend_->requestChangeViewMode(mode);
      QTRY_COMPARE_WITH_TIMEOUT(backend_->currentViewMode(), mode, 5000);
      QTRY_COMPARE_WITH_TIMEOUT(editor->activeCanvasType(), mode, 5000);
    }
    settle(160);
  };

  auto scrollItemIntoView = [&](QQuickItem *target) {
    QQuickItem *p = target ? target->parentItem() : nullptr;
    while (p) {
      if (p->property("contentWidth").isValid() && p->property("contentX").isValid()
          && p->width() > 0.0) {
        const qreal cw = p->property("contentWidth").toReal();
        if (cw > p->width()) {
          const QRectF local = target->mapRectToItem(p, target->boundingRect());
          const qreal curX = p->property("contentX").toReal();
          if (local.left() < 0.0 || local.right() > p->width()) {
            const qreal targetX = qBound<qreal>(
                0.0, curX + local.center().x() - p->width() * 0.5, cw - p->width());
            p->setProperty("contentX", targetX);
            settle(80);
          }
        }
      }
      p = p->parentItem();
    }
  };

  auto findToolbarGizmoButton = [&](QQuickItem *toolbar, int toolId) -> QQuickItem * {
    const auto items = toolbar->findChildren<QQuickItem *>();
    for (QQuickItem *it : items) {
      const QVariant tid = it->property("toolId");
      if (tid.isValid() && !tid.isNull() && tid.toInt() == toolId)
        return it;
    }
    return nullptr;
  };

  auto visibleControl = [&](const QString &name) {
    const auto matches = window->findChildren<QQuickItem *>(name);
    return std::any_of(matches.cbegin(), matches.cend(), [window](QQuickItem *item) {
      return item->isVisible() && item->window() == window && item->opacity() > 0
          && item->width() > 0 && item->height() > 0
          && item->mapRectToScene(item->boundingRect()).intersects(window->contentItem()->boundingRect());
    });
  };

  auto hasVisibleControlText = [&](const QStringList &tokens) -> bool {
    const auto items = window->findChildren<QQuickItem *>();
    for (QQuickItem *it : items) {
      if (!it->isVisible() || it->width() <= 0.0 || it->height() <= 0.0)
        continue;
      const QVariant txt = it->property("text");
      if (!txt.isValid())
        continue;
      const QString s = txt.toString();
      for (const QString &tok : tokens) {
        if (!tok.isEmpty() && s.contains(tok, Qt::CaseInsensitive))
          return true;
      }
    }
    return false;
  };

  const QVector<QPair<QString, int>> themes{
      {QStringLiteral("light"), 1},
      {QStringLiteral("dark"), 0},
  };
  const QVector<QPair<QString, int>> languages{
      {QStringLiteral("zh"), 0},
      {QStringLiteral("en"), 1},
      {QStringLiteral("ja"), 2},
      {QStringLiteral("ko"), 3},
      {QStringLiteral("de"), 4},
      {QStringLiteral("fr"), 5},
  };
  const QVector<QPair<QString, int>> mainPages{
      {QStringLiteral("home"), backend_->property("tpHome").toInt()},
      {QStringLiteral("prepare"), backend_->property("tp3DEditor").toInt()},
      {QStringLiteral("preview"), backend_->property("tpPreview").toInt()},
      {QStringLiteral("device"), backend_->property("tpDevice").toInt()},
      {QStringLiteral("multidevice"), backend_->property("tpMultiDevice").toInt()},
      {QStringLiteral("project"), backend_->property("tpProject").toInt()},
      {QStringLiteral("calibration"), backend_->property("tpCalibration").toInt()},
  };

  // 1) Sub-pages: light/dark at 1440x900
  // Enable multi-device preference for the visual matrix rows that visit
  // tpMultiDevice (requestSelectTab enforces enable_multi_machine).
  if (QObject *appSettings = engine_->singletonInstance<QObject *>("OWzx", "AppSettings")) {
    QMetaObject::invokeMethod(appSettings, "setValue",
                              Q_ARG(QString, QStringLiteral("enable_multi_machine")),
                              Q_ARG(QVariant, QVariant(true)));
    QMetaObject::invokeMethod(appSettings, "sync");
  }
  settings->setProperty("aiEnabled", true);
  window->setProperty("aiChatOpen", false);
  switchLanguageVerified(0);
  window->resize(1440, 900);
  for (const auto &theme : themes) {
    switchThemeVerified(theme.first, theme.second);
    for (const auto &page : mainPages) {
      switchPageVerified(page.second, 0);
      capture(QStringLiteral("page_%1_%2_1440").arg(page.first, theme.first),
              QStringLiteral("subpage"), 1440, 900, theme.second, 0, false, -1, -1, true);
    }
    // Assemble view (CanvasAssembleView = 2)
    switchPageVerified(backend_->property("tp3DEditor").toInt(), 2);
    capture(QStringLiteral("page_assemble_%1_1440").arg(theme.first),
            QStringLiteral("subpage"), 1440, 900, theme.second, 0, false, -1, -1, true);
  }

  // 2) Narrow / standard / wide viewports + AI sidebar on Prepare/Preview/Assemble/MultiDevice
  const QVector<QSize> viewSizes{QSize(1100, 720), QSize(1440, 900), QSize(1920, 900)};
  switchThemeVerified(QStringLiteral("light"), 1);
  for (const QSize &sz : viewSizes) {
    window->resize(sz);
    settle(120);
    for (const bool aiOpen : {false, true}) {
      window->setProperty("aiChatOpen", aiOpen);
      QTRY_COMPARE_WITH_TIMEOUT(window->property("aiChatOpen").toBool(), aiOpen, 5000);
      settle(140);
      const QString tag = QStringLiteral("%1x%2_%3")
                              .arg(sz.width()).arg(sz.height())
                              .arg(aiOpen ? QStringLiteral("ai") : QStringLiteral("noai"));
      switchPageVerified(backend_->property("tp3DEditor").toInt(), 0);
      capture(QStringLiteral("viewport_prepare_%1").arg(tag),
              aiOpen ? QStringLiteral("ai_sidebar") : QStringLiteral("viewport"),
              sz.width(), sz.height(), 1, 0, aiOpen, -1, -1, true);

      switchPageVerified(backend_->property("tpPreview").toInt(), 0);
      capture(QStringLiteral("viewport_preview_%1").arg(tag),
              aiOpen ? QStringLiteral("ai_sidebar") : QStringLiteral("viewport"),
              sz.width(), sz.height(), 1, 0, aiOpen, -1, -1, true);

      switchPageVerified(backend_->property("tp3DEditor").toInt(), 2);
      capture(QStringLiteral("viewport_assemble_%1").arg(tag),
              aiOpen ? QStringLiteral("ai_sidebar") : QStringLiteral("viewport"),
              sz.width(), sz.height(), 1, 0, aiOpen, -1, -1, true);
      auto *host = window->findChild<QQuickItem *>(QStringLiteral("assemblyCanvasHost"));
      QVERIFY(host && host->isVisible());
      QRectF canvas = host->mapRectToScene(host->boundingRect());
      canvas.setWidth(host->parentItem()->property("canvasWidth").toReal());
      QList<QRectF> occupied;
      for (const auto *name : {"assemblyPlateBadge", "assemblyGizmoStrip", "assemblyBottomBar"}) {
        auto *control = window->findChild<QQuickItem *>(QLatin1String(name));
        QVERIFY2(control && control->isVisible(), name);
        const auto rect = control->mapRectToScene(control->boundingRect());
        QVERIFY2(!rect.isEmpty() && canvas.contains(rect), name);
        for (const auto &other : occupied)
          QVERIFY2(!rect.intersects(other), name);
        occupied.append(rect);
      }
    }
    window->setProperty("aiChatOpen", false);
    QTRY_COMPARE_WITH_TIMEOUT(window->property("aiChatOpen").toBool(), false, 5000);
    switchPageVerified(backend_->property("tpMultiDevice").toInt(), 0);
    capture(QStringLiteral("viewport_multidevice_%1x%2").arg(sz.width()).arg(sz.height()),
            QStringLiteral("viewport"), sz.width(), sz.height(), 1, 0, false, -1, -1, true);
  }

  // 3) AI sidebar open / disabled states (light + dark)
  window->resize(1440, 900);
  switchPageVerified(backend_->property("tp3DEditor").toInt(), 0);
  for (const auto &theme : themes) {
    switchThemeVerified(theme.first, theme.second);
    settings->setProperty("aiEnabled", true);
    window->setProperty("aiChatOpen", true);
    QTRY_COMPARE_WITH_TIMEOUT(window->property("aiChatOpen").toBool(), true, 5000);
    settle(160);
    capture(QStringLiteral("ai_sidebar_open_%1_1440").arg(theme.first),
            QStringLiteral("ai_sidebar"), 1440, 900, theme.second, 0, true, -1, -1, true);

    settings->setProperty("aiEnabled", false);
    QTRY_COMPARE_WITH_TIMEOUT(window->property("aiChatOpen").toBool(), false, 5000);
    settle(140);
    capture(QStringLiteral("ai_disabled_%1_1440").arg(theme.first),
            QStringLiteral("ai_sidebar"), 1440, 900, theme.second, 0, false, -1, -1, true);
  }
  settings->setProperty("aiEnabled", true);
  window->setProperty("aiChatOpen", false);

  // 4) Real-click every GizmoToolButton under prepareActionToolbar by toolId
  struct GizmoClickSpec {
    const char *name;
    int toolId;
    int requiredSelectedCount; // 1 = single object, 2 = mesh boolean pair
    const char *panelObjectName;
    QStringList panelTextFallback;
    bool expectPanel;
  };
  const QVector<GizmoClickSpec> gizmoSpecs{
      {"move", int(RhiViewport::GizmoMove), 1, "coordSystemWorldButton", {}, true},
      {"rotate", int(RhiViewport::GizmoRotate), 1, "", {QStringLiteral("相对"), QStringLiteral("Relative")}, true},
      {"scale", int(RhiViewport::GizmoScale), 1, "scaleUniformLockButton", {}, true},
      {"flatten", int(RhiViewport::GizmoFlatten), 1, "", {QStringLiteral("平放"), QStringLiteral("Flatten")}, true},
      {"cut", int(RhiViewport::GizmoCut), 1, "", {QStringLiteral("切割对象")}, true},
      {"mesh_boolean", int(RhiViewport::GizmoMeshBoolean), 2, "", {QStringLiteral("布尔"), QStringLiteral("Boolean")}, true},
      {"support_paint", int(RhiViewport::GizmoSupportPaint), 1, "paintSectionSlider", {}, true},
      {"seam_paint", int(RhiViewport::GizmoSeamPaint), 1, "paintSectionSlider", {}, true},
      {"fuzzy_skin", int(RhiViewport::GizmoFuzzySkin), 1, "fuzzyBrushRadius", {}, true},
      {"texture_disp", int(RhiViewport::GizmoTextureDisplacement), 1, "texDispAddFromFile", {}, true},
      {"variable_layer_height", int(RhiViewport::GizmoVariableLayerHeight), 1, "vlhAdaptiveBtn", {}, true},
      {"mmu", int(RhiViewport::GizmoMmuSegmentation), 1, "paintSectionSlider", {}, true},
      {"emboss", int(RhiViewport::GizmoEmboss), 1, "", {QStringLiteral("浮雕"), QStringLiteral("Emboss")}, true},
      {"brim_ears", int(RhiViewport::GizmoBrimEars), 1, "", {QStringLiteral("边耳"), QStringLiteral("Brim")}, true},
      {"measure", int(RhiViewport::GizmoMeasure), 1, "", {QStringLiteral("测量"), QStringLiteral("Measure")}, true},
  };

  window->resize(1440, 900);
  switchLanguageVerified(0);
  switchPageVerified(backend_->property("tp3DEditor").toInt(), 0);
  QVERIFY2(editor->addPrimitiveToPlate(0), "failed to add first primitive on plate 0");
  QVERIFY2(editor->addPrimitiveToPlate(0), "failed to add second primitive on plate 0");
  settle(160);

  auto *toolbar = window->findChild<QQuickItem *>(QStringLiteral("prepareActionToolbar"));
  auto *viewport = window->findChild<RhiViewport *>();
  QVERIFY2(toolbar != nullptr, "prepareActionToolbar must exist on PreparePage");
  QVERIFY2(viewport != nullptr, "RhiViewport must exist on PreparePage");

  for (const auto &theme : themes) {
    switchThemeVerified(theme.first, theme.second);
    for (const auto &spec : gizmoSpecs) {
      if (spec.requiredSelectedCount == 2) {
        editor->selectAllOnPlate(0);
        QTRY_COMPARE_WITH_TIMEOUT(editor->selectedSourceObjectIndices().size(), 2, 3000);
      } else {
        editor->selectObject(0);
        QTRY_COMPARE_WITH_TIMEOUT(editor->selectedSourceObjectIndices().size(), 1, 3000);
      }
      settle(100);

      QQuickItem *btn = findToolbarGizmoButton(toolbar, spec.toolId);
      QVERIFY2(btn != nullptr,
               qPrintable(QStringLiteral("toolbar button with toolId=%1 (%2) not found")
                              .arg(spec.toolId).arg(QLatin1String(spec.name))));
      scrollItemIntoView(btn);
      QVERIFY2(btn->isVisible(),
               qPrintable(QStringLiteral("toolbar button %1 (toolId=%2) is not visible")
                              .arg(QLatin1String(spec.name)).arg(spec.toolId)));
      QVERIFY2(btn->isEnabled(),
               qPrintable(QStringLiteral("toolbar button %1 (toolId=%2) is disabled (selected=%3)")
                              .arg(QLatin1String(spec.name)).arg(spec.toolId)
                              .arg(editor->selectedSourceObjectIndices().size())));

      const QPointF clickPt = btn->mapToScene(QPointF(btn->width() * 0.5, btn->height() * 0.5));
      QVERIFY2(window->contentItem()->boundingRect().contains(clickPt),
               qPrintable(QStringLiteral("toolbar button %1 click point (%2,%3) is outside window")
                              .arg(QLatin1String(spec.name)).arg(clickPt.x()).arg(clickPt.y())));

      // Real window-coordinate click (never direct viewport->setProperty("gizmoMode", ...)).
      QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, clickPt.toPoint());
      QTRY_COMPARE_WITH_TIMEOUT(viewport->gizmoMode(), spec.toolId, 3000);

      bool panelOk = false;
      if (spec.expectPanel) {
        if (spec.panelObjectName && spec.panelObjectName[0] != '\0') {
          QTRY_VERIFY_WITH_TIMEOUT(
              visibleControl(QLatin1String(spec.panelObjectName)),
              3000);
          panelOk = true;
        } else if (!spec.panelTextFallback.isEmpty()) {
          QTRY_VERIFY_WITH_TIMEOUT(hasVisibleControlText(spec.panelTextFallback), 3000);
          panelOk = true;
        }
      }

      QVERIFY(!spec.expectPanel || panelOk);
      capture(QStringLiteral("gizmo_%1_%2_1440").arg(QLatin1String(spec.name), theme.first),
              QStringLiteral("geometry"), 1440, 900, theme.second, 0, false,
              spec.toolId, viewport->gizmoMode(), panelOk);
    }
  }

  // CloneDialog popup
  switchThemeVerified(QStringLiteral("light"), 1);
  editor->selectObject(0);
  QTRY_COMPARE_WITH_TIMEOUT(editor->selectedSourceObjectIndices().size(), 1, 3000);
  editor->requestCloneDialog();
  QObject *cloneDlg = nullptr;
  QTRY_VERIFY_WITH_TIMEOUT(
      (cloneDlg = window->findChild<QObject *>(QStringLiteral("cloneDialog"))) != nullptr
          && cloneDlg->property("visible").toBool(),
      3000);
  capture(QStringLiteral("dialog_clone_light_1440"),
          QStringLiteral("geometry_dialog"), 1440, 900, 1, 0, false, -1, -1, true);
  QMetaObject::invokeMethod(cloneDlg, "close");
  QTRY_VERIFY_WITH_TIMEOUT(!cloneDlg->property("visible").toBool(), 3000);

  // 5) Long-translation stress (zh / en / de / fr) at 1100x720 and 1440x900
  switchThemeVerified(QStringLiteral("light"), 1);
  for (const auto &lang : languages) {
    editor->selectObject(0);
    switchLanguageVerified(lang.second);
    for (const QSize &sz : {QSize(1100, 720), QSize(1440, 900)}) {
      window->resize(sz);
      settle(100);
      for (const auto &page : {QPair<QString, int>{QStringLiteral("prepare"), backend_->property("tp3DEditor").toInt()},
                               QPair<QString, int>{QStringLiteral("multidevice"), backend_->property("tpMultiDevice").toInt()},
                               QPair<QString, int>{QStringLiteral("calibration"), backend_->property("tpCalibration").toInt()}}) {
        switchPageVerified(page.second, 0);
        if (page.first == "prepare") {
          auto *summary = namedVisualChild(window->contentItem(), "selectedObjectInfoLabel");
          QVERIFY(summary && summary->isVisible());
          const auto cube = QCoreApplication::translate("ProjectService", "立方体");
          const auto faces = QCoreApplication::translate("EditorViewModel", "%1 个三角面").arg(12);
          QCOMPARE(editor->selectedObjectInfoText().section(" | ", 0, 0), cube);
          QTRY_COMPARE(summary->property("text").toString(), editor->selectedObjectInfoText());
          QVERIFY(summary->property("text").toString().contains(faces));
          if (lang.second != 0)
            QVERIFY(!summary->property("text").toString().contains(QStringLiteral("个三角面")));
        }
        for (auto *action : {"prepareSliceButton", "prepareExportGcodeButton"}) {
          auto *group = window->findChild<QQuickItem *>(QLatin1String(action));
          QVERIFY2(group && group->isVisible(), action);
          QTRY_VERIFY2(group->width() >= group->implicitWidth() - 1
                       && group->mapRectToScene(group->boundingRect()).right() <= window->width(), action);
        }
        capture(QStringLiteral("i18n_%1_%2_%3x%4")
                    .arg(page.first, lang.first)
                    .arg(sz.width()).arg(sz.height()),
                QStringLiteral("long_translation"), sz.width(), sz.height(), 1, lang.second, false,
                -1, -1, true);
      }
    }
  }

  // Category 8 is intentionally hidden for non-developers.
  const bool developerMode = settings->developerMode();
  const auto restoreDeveloperMode = qScopeGuard([&] { settings->setDeveloperMode(developerMode); });
  settings->setDeveloperMode(true);
  // 6) PreferencesDialog categories 0..10 (light + dark, zh + de)
  window->resize(1440, 900);
  backend_->showPreferencesDialog();
  QObject *prefs = nullptr;
  QTRY_VERIFY_WITH_TIMEOUT(
      (prefs = window->findChild<QObject *>(QStringLiteral("preferencesDialog"))) != nullptr
          && prefs->property("visible").toBool(),
      5000);
  for (const auto &lang : {QPair<QString, int>{QStringLiteral("zh"), 0}, QPair<QString, int>{QStringLiteral("de"), 4}}) {
    switchLanguageVerified(lang.second);
    for (const auto &theme : themes) {
      switchThemeVerified(theme.first, theme.second);
      for (int cat = 0; cat <= 10; ++cat) {
        QQuickItem *catItem = namedVisualChild(
            window->contentItem(), QStringLiteral("preferenceCategory%1").arg(cat));
        QVERIFY2(catItem != nullptr,
                 qPrintable(QStringLiteral("preferenceCategory%1 not found").arg(cat)));
        QTRY_VERIFY(catItem->isVisible() && catItem->isEnabled());
        scrollItemIntoView(catItem);
        const QPointF pt = catItem->mapToScene(QPointF(catItem->width() * 0.5, catItem->height() * 0.5));
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, pt.toPoint());
        QTRY_COMPARE_WITH_TIMEOUT(settings->prefCategory(), cat, 3000);
        if (cat == 8) {
          auto *level = namedVisualChild(window->contentItem(), "preferencesLogLevel");
          auto *size = namedVisualChild(window->contentItem(), "preferencesLogSize");
          QVERIFY(level && level->isVisible() && !level->property("displayText").toString().isEmpty());
          QVERIFY(size && size->isVisible());
          QCOMPARE(size->property("displayText").toString(), QString::number(settings->maxLogSizeMb()));
        }
        if (cat == 0) {
          auto *interval = namedVisualChild(window->contentItem(), "preferencesBackupInterval");
          QVERIFY(interval && interval->isVisible());
          QCOMPARE(interval->property("displayText").toString(), QString::number(settings->autoSaveInterval()));
        }
        settle(120);
        capture(QStringLiteral("dialog_prefs_cat%1_%2_%3").arg(cat).arg(theme.first, lang.first),
                QStringLiteral("subpage_dialog"), 1440, 900, theme.second, lang.second, false,
                -1, -1, true);
      }
    }
  }
  QMetaObject::invokeMethod(prefs, "close");
  QTRY_VERIFY_WITH_TIMEOUT(!prefs->property("visible").toBool(), 3000);

  // Write and verify manifest.json
  const QString manifestPath = QDir(shotsDir_).filePath(QStringLiteral("manifest.json"));
  QFile manifestFile(manifestPath);
  QVERIFY2(manifestFile.open(QIODevice::WriteOnly | QIODevice::Truncate),
           qPrintable(QStringLiteral("cannot write manifest: %1").arg(manifestPath)));
  const QByteArray payload = QJsonDocument(manifest).toJson(QJsonDocument::Indented);
  QCOMPARE(manifestFile.write(payload), static_cast<qint64>(payload.size()));
  manifestFile.close();
  QVERIFY2(QFileInfo(manifestPath).size() > 0, "manifest.json must be non-empty");
  const int expected = themes.size() * (mainPages.size() + 1 + 2 + gizmoSpecs.size())
                     + viewSizes.size() * 7 + 1 + languages.size() * 6 + 2 * themes.size() * 11;
  QCOMPARE(manifest.size(), expected);
  QVERIFY2(failedCount == 0 && capturedCount == expected,
           qPrintable(QStringLiteral("visual matrix incomplete: captured=%1 failed=%2")
                          .arg(capturedCount).arg(failedCount)));
}

// UI-review-helium task 747aa5250621: GizmoTextureDisplacement (22) used to
// be missing from every inline paint-family gate in the Renderer (press,
// drag, hover cursor, Ctrl/Alt wheel, emitPaintPickIfActive), so the mask
// brush received no mouse input at all. Real-window behavior: the shared
// painter path fires for mode 22 exactly like support/seam, the
// Paint/Erase state pair (ENFORCER/NONE) swaps between the buttons, and a
// stale SmartFill paintToolType never reroutes the stroke.
void QmlInteractiveUiTests::textureDisplacementBrushInput()
{
    for (const auto mode : {RhiViewport::GizmoSupportPaint, RhiViewport::GizmoSeamPaint,
                            RhiViewport::GizmoMmuSegmentation, RhiViewport::GizmoFuzzySkin,
                            RhiViewport::GizmoTextureDisplacement})
        QVERIFY(RhiViewport::isPaintGizmoMode(mode));
    QVERIFY(!RhiViewport::isPaintGizmoMode(RhiViewport::GizmoMove));
    dismissInheritedNotifications();
    QmlScriptErrorCapture scriptErrors;
    auto *window = loadMainWindow();
    QVERIFY(window);
    const auto cleanup = qScopeGuard([&] { releaseMainWindow(window); });
    auto *editor = qobject_cast<EditorViewModel *>(
        backend_->property("editorViewModel").value<QObject *>());
    QVERIFY(editor);
    auto *project = editor->projectService_;
    QVERIFY(project);

    // Clean project + one primitive cube (the mask target), plus the layer
    // the active texture slot (B5-A: kind 4 strokes land in the slot's own
    // engine) resolves against.
    backend_->setDirtyProjectChoice(2);
    backend_->topbarNewProject();
    backend_->requestSelectTab(backend_->property("tp3DEditor").toInt());
    QVERIFY(editor->addPrimitiveToPlate(0));
    QTRY_COMPARE_WITH_TIMEOUT(editor->property("modelCount").toInt(), 1, 30000);
    editor->selectObject(0);

    const QString pngPath = tempDir_->filePath(QStringLiteral("tex_brush_checker.png"));
    QImage gray(16, 16, QImage::Format_Grayscale8);
    for (int y = 0; y < 16; ++y)
      for (int x = 0; x < 16; ++x)
        gray.scanLine(y)[x] = ((x / 4) + (y / 4)) % 2 == 0 ? 255 : 0;
    QVERIFY(gray.save(pngPath, "PNG"));
    QVERIFY(editor->addTextureLayerFromFile(
        QUrl::fromLocalFile(pngPath).toString()) >= 0);
    QTRY_COMPARE_WITH_TIMEOUT(
        editor->property("textureDisplacementLayers").value<QVariantList>().size(),
        1, 10000);
    QCOMPARE(editor->property("activeTextureLayerIndex").toInt(), 0);

    auto *view = window->findChild<RhiViewport *>();
    QVERIFY(view);
    QTRY_VERIFY(view->isVisible() && view->width() > 200);
    QCOMPARE(view->canvasType(), int(RhiViewport::CanvasView3D));

    // Entering gizmo 22 routes activePaintKind to 4 (the bridge watcher)
    // and arms the mask brush as a live paint target (the shared polish
    // refresh path).
    view->setGizmoMode(RhiViewport::GizmoTextureDisplacement);
    QTRY_COMPARE_WITH_TIMEOUT(editor->activePaintKind(), 4, 10000);
    QTRY_COMPARE(view->selectedSourceObjectIndex(), 0);
    QTRY_COMPARE(view->activePaintInstanceIndex(), 0);

    auto *maskMode = window->findChild<QQuickItem *>(QStringLiteral("texDispMaskMode"));
    QTRY_VERIFY(maskMode && maskMode->isVisible() && maskMode->isEnabled());
    QVERIFY(clickItemCenter(window, maskMode));
    QCoreApplication::processEvents();

    // Mask-brush state: the left button paints ENFORCER; the panel has no
    // SmartFill chip, so paintToolType stays at the plain brush.
    const auto restoreBrush = qScopeGuard([&, tool = editor->supportPaintTool(),
        type = editor->supportPaintToolType(), cursor = editor->supportPaintCursorType(),
        radius = editor->supportPaintCursorRadius()] {
        editor->setSupportPaintToolType(type);
        editor->setSupportPaintTool(tool);
        editor->setSupportPaintCursorType(cursor);
        editor->setSupportPaintCursorRadius(radius);
    });
    editor->setSupportPaintTool(1);
    editor->setSupportPaintToolType(0);
    editor->setSupportPaintCursorType(1);
    editor->setSupportPaintCursorRadius(3.f);
    editor->resetPaintClippingPlane();
    QTRY_COMPARE(view->brushRadius(), 3.f);

    view->setOrthographicCamera(true);
    view->selectView(QStringLiteral("top"));
    const auto bbox = project->instanceWorldBoundingBox(0, 0, 0);
    QCOMPARE(bbox.size(), 6);
    const auto snapshot = editor->sceneRenderStore()->sceneSnapshot();
    QVERIFY(snapshot);
    const QVector3D top = snapshot->plateShift + QVector3D(
        (bbox.value("minX").toFloat() + bbox.value("maxX").toFloat()) / 2,
        bbox.value("maxY").toFloat(),
        (bbox.value("minZ").toFloat() + bbox.value("maxZ").toFloat()) / 2);
    view->requestFitView(top.x(), top.y(), top.z(), 44.f);
    QCoreApplication::processEvents();
    const auto screen = [&](float x, float z) {
        return view->mapToScene(view->projectWorldToScreen(top.x()+x, top.y(), top.z()+z)).toPoint();
    };
    const QPoint target = screen(3.f, -2.f);
    const QPoint park = screen(-30.f, 12.f);
    QVERIFY(target.x() > 0 && target.y() > 0);
    QVERIFY(target != park);

    // Hover: the mask brush cursor anchors on the mesh through the shared
    // updateBrushCursorState family gate (BVH hit -> paintHoverPoint.w 1).
    QTest::mouseMove(window, park);
    QTest::mouseMove(window, target);
    QTRY_COMPARE_WITH_TIMEOUT(view->paintHoverPoint().w(), 1.f, 10000);

    // Left click paints ENFORCER into the active texture slot (paintPick
    // through the unified family gate; paintAtFacet routes kind 4).
    const auto unpainted = project->plateGeometrySignature(0);
    QCOMPARE(project->plateGeometrySignature(0), unpainted);
    QSignalSpy stroke(view, &RhiViewport::paintPickRequested);
    QTest::mouseClick(window, Qt::LeftButton, {}, target);
    QCOMPARE(stroke.size(), 1);
    QCOMPARE(stroke.first().at(5).toDouble(), 3.0);  // brush radius
    QCOMPARE(stroke.first().at(7).toInt(), 1);       // ENFORCER mask paint
    QVERIFY(project->hasPaintOnModelVolume(0, 0, PaintKind::TextureDisplacement));
    QVERIFY(project->plateGeometrySignature(0) != unpainted);

    // Ctrl+wheel tunes the shared brush radius (22 rides the wheel gate).
    const float radiusBefore = view->brushRadius();
    QTest::mouseMove(window, target);
    QTest::wheelEvent(window, target, QPoint(0, 120), {}, Qt::ControlModifier);
    QVERIFY(view->brushRadius() > radiusBefore);
    QCOMPARE(editor->supportPaintCursorRadius(), view->brushRadius());

    // Alt+wheel sweeps the shared cross-section plane.
    QTest::wheelEvent(window, target, QPoint(0, 120), {}, Qt::AltModifier);
    QVERIFY(view->paintClippingPosition() > 0.0);
    editor->resetPaintClippingPlane();

    // Right click ERASES (upstream get_left/right_button_state_type swaps
    // the Paint/Erase pair between the buttons): ENFORCER -> NONE(0).
    QSignalSpy eraseStroke(view, &RhiViewport::paintPickRequested);
    QTest::mouseMove(window, target);
    QTest::mouseClick(window, Qt::RightButton, {}, target);
    QCOMPARE(eraseStroke.size(), 1);
    QCOMPARE(eraseStroke.first().at(7).toInt(), 0);

    // A stale SmartFill chip from the support panel must not reroute the
    // mask stroke: the click keeps painting ENFORCER through the brush path.
    QSignalSpy smartFill(view, &RhiViewport::smartFillPickRequested);
    QSignalSpy leftStroke(view, &RhiViewport::paintPickRequested);
    editor->setSupportPaintToolType(2);
    QTest::mouseMove(window, target);
    QTest::mouseClick(window, Qt::LeftButton, {}, target);
    QCOMPARE(leftStroke.size(), 1);
    QCOMPARE(leftStroke.first().at(7).toInt(), 1);
    QCOMPARE(smartFill.size(), 0);

    view->setGizmoMode(RhiViewport::GizmoFuzzySkin);
    QTRY_COMPARE(editor->activePaintKind(), 3);
    const auto beforeFuzzy = project->plateGeometrySignature(0);
    leftStroke.clear();
    QTest::mouseClick(window, Qt::LeftButton, {}, target);
    QCOMPARE(leftStroke.size(), 1);
    QCOMPARE(smartFill.size(), 0);
    QVERIFY(project->hasPaintOnModelVolume(0, 0, PaintKind::FuzzySkin));
    QVERIFY(project->plateGeometrySignature(0) != beforeFuzzy);
    QTest::mouseClick(window, Qt::RightButton, Qt::ShiftModifier, target);
    QCOMPARE(leftStroke.size(), 2);
    QCOMPARE(leftStroke.last().at(7).toInt(), 0);

    QVERIFY2(scriptErrors.messages().isEmpty(),
             qPrintable(QStringLiteral("QML script errors: %1")
                            .arg(scriptErrors.messages().join(QStringLiteral("; ")))));
}

void QmlInteractiveUiTests::topbarAccessibilityAndActionTriggering()
{
  QmlScriptErrorCapture scriptErrors;
  dismissInheritedNotifications();

  auto *window = loadMainWindow();
  QVERIFY(window != nullptr);
  auto *editor = qobject_cast<EditorViewModel *>(backend_->editorViewModel());
  auto *settings = qobject_cast<SettingsViewModel *>(backend_->settingsViewModel());
  QVERIFY(editor != nullptr && settings != nullptr);

  const int previousLang = settings->languageIndex();
  const auto translationLink = connect(backend_, &BackendContext::languageChanged,
                                       engine_, &QQmlApplicationEngine::retranslate);
  const auto cleanup = qScopeGuard([&] {
    disconnect(translationLink);
    if (settings->languageIndex() != previousLang) {
      settings->setLanguageIndex(previousLang);
      QCoreApplication::processEvents();
    }
    backend_->setDirtyProjectChoice(2);
    backend_->topbarNewProject();
    dismissInheritedNotifications();
    releaseMainWindow(window);
  });

  if (settings->languageIndex() != 0) {
    settings->setLanguageIndex(0);
    QTRY_COMPARE_WITH_TIMEOUT(settings->languageIndex(), 0, 3000);
  }

  const int home = backend_->property("tpHome").toInt();
  const int prepare = backend_->property("tp3DEditor").toInt();
  backend_->setDirtyProjectChoice(2);
  backend_->topbarNewProject();
  backend_->requestSelectTab(prepare);
  QTRY_COMPARE_WITH_TIMEOUT(backend_->property("currentPage").toInt(), prepare, 3000);

  const auto find = [&](const char *name) {
    return namedVisualChild(window->contentItem(), QString::fromLatin1(name));
  };

  auto *saveBtn = find("topbarSaveButton");
  auto *undoBtn = find("topbarUndoButton");
  auto *redoBtn = find("topbarRedoButton");
  auto *logoBtn = find("topbarLogoButton");
  auto *fileMenuBtn = find("topbarFileMenuButton");
  auto *moreMenuBtn = find("topbarMoreMenuButton");
  auto *calibBtn = find("topbarCalibrationButton");
  auto *bellBtn = find("topbarBellButton");
  auto *themeBtn = find("topbarThemeToggleButton");
  auto *minBtn = find("topbarMinimizeButton");
  auto *maxBtn = find("topbarMaximizeButton");
  auto *closeBtn = find("topbarCloseButton");
  auto *sliceActionBtn = find("prepareSliceActionButton");
  auto *sliceMenuBtn = find("prepareSliceMenuButton");
  auto *exportActionBtn = find("prepareExportActionButton");
  auto *exportMenuBtn = find("prepareExportMenuButton");

  const QList<QQuickItem *> allTopbarButtons = {
      saveBtn, undoBtn, redoBtn, logoBtn, fileMenuBtn, moreMenuBtn,
      calibBtn, bellBtn, themeBtn, minBtn, maxBtn, closeBtn,
      sliceActionBtn, sliceMenuBtn, exportActionBtn, exportMenuBtn};
  for (QQuickItem *btn : allTopbarButtons) {
    QVERIFY2(btn != nullptr && btn->isVisible(),
             qPrintable(btn ? btn->objectName() : QStringLiteral("missing topbar button")));
    auto *iface = QAccessible::queryAccessibleInterface(btn);
    QVERIFY2(iface != nullptr, qPrintable(btn->objectName()));
    QCOMPARE(iface->role(), QAccessible::Button);
    QVERIFY2(!iface->text(QAccessible::Name).trimmed().isEmpty(), qPrintable(btn->objectName()));
    auto *action = iface->actionInterface();
    QVERIFY2(action != nullptr, qPrintable(btn->objectName()));
    QVERIFY2(action->actionNames().contains(QAccessibleActionInterface::pressAction()),
             qPrintable(btn->objectName()));
  }

  auto verifyTranslatedNames = [&]() {
    const auto expectName = [](QQuickItem *item, const char *sourceText) {
      auto *iface = QAccessible::queryAccessibleInterface(item);
      QVERIFY(iface != nullptr);
      const QString expected = QCoreApplication::translate("BBLTopbar", sourceText);
      QTRY_COMPARE_WITH_TIMEOUT(iface->text(QAccessible::Name), expected, 3000);
    };
    expectName(saveBtn, "保存项目");
    expectName(undoBtn, "撤销");
    expectName(redoBtn, "重做");
    expectName(fileMenuBtn, "文件");
    expectName(calibBtn, "校准");
    expectName(sliceActionBtn, "切片单盘");
    expectName(sliceMenuBtn, "切片");
    expectName(exportActionBtn, "导出G-code文件");
    expectName(exportMenuBtn, "导出");
  };
  verifyTranslatedNames();

  // Locale switch must update accessible names through the existing translation catalog.
  settings->setLanguageIndex(1);
  QTRY_COMPARE_WITH_TIMEOUT(settings->languageIndex(), 1, 3000);
  verifyTranslatedNames();
  settings->setLanguageIndex(0);
  QTRY_COMPARE_WITH_TIMEOUT(settings->languageIndex(), 0, 3000);
  verifyTranslatedNames();

  auto *saveIface = QAccessible::queryAccessibleInterface(saveBtn);
  auto *undoIface = QAccessible::queryAccessibleInterface(undoBtn);
  auto *redoIface = QAccessible::queryAccessibleInterface(redoBtn);
  auto *sliceIface = QAccessible::queryAccessibleInterface(sliceActionBtn);
  auto *sliceMenuIface = QAccessible::queryAccessibleInterface(sliceMenuBtn);
  auto *exportIface = QAccessible::queryAccessibleInterface(exportActionBtn);
  auto *exportMenuIface = QAccessible::queryAccessibleInterface(exportMenuBtn);
  QVERIFY(saveIface && undoIface && redoIface && sliceIface
          && sliceMenuIface && exportIface && exportMenuIface);

  // Empty clean plate: save & split chevrons enabled; undo/redo/slice/export disabled.
  QVERIFY(!saveIface->state().disabled);
  QVERIFY(undoIface->state().disabled);
  QVERIFY(redoIface->state().disabled);
  QVERIFY(sliceIface->state().disabled);
  QVERIFY(!sliceMenuIface->state().disabled);
  QVERIFY(exportIface->state().disabled);
  QVERIFY(!exportMenuIface->state().disabled);

  // Triggering disabled actions through accessibility must remain a safe no-op.
  undoIface->actionInterface()->doAction(QAccessibleActionInterface::pressAction());
  redoIface->actionInterface()->doAction(QAccessibleActionInterface::pressAction());
  sliceIface->actionInterface()->doAction(QAccessibleActionInterface::pressAction());
  exportIface->actionInterface()->doAction(QAccessibleActionInterface::pressAction());
  QCoreApplication::processEvents();
  QCOMPARE(editor->modelCount(), 0);
  QVERIFY(!editor->canExportGCode());

  // Menu buttons open their real popups through accessibility pressAction.
  for (const auto &menuPair : {
           QPair<QQuickItem *, const char *>{fileMenuBtn, "topbarFileMenu"},
           QPair<QQuickItem *, const char *>{calibBtn, "calibMenuPopup"},
           QPair<QQuickItem *, const char *>{sliceMenuBtn, "topbarSliceSplitMenu"},
           QPair<QQuickItem *, const char *>{exportMenuBtn, "topbarExportSplitMenu"}}) {
    auto *iface = QAccessible::queryAccessibleInterface(menuPair.first);
    QVERIFY(iface && iface->actionInterface());
    iface->actionInterface()->doAction(QAccessibleActionInterface::pressAction());
    QObject *popup = nullptr;
    QTRY_VERIFY_WITH_TIMEOUT(
        (popup = window->findChild<QObject *>(QString::fromLatin1(menuPair.second))) != nullptr
            && popup->property("visible").toBool(),
        3000);
    QVERIFY(QMetaObject::invokeMethod(popup, "close"));
    QTRY_VERIFY_WITH_TIMEOUT(!popup->property("visible").toBool(), 3000);
  }

  // Load a real model: undo and slice become enabled, redo and export stay disabled.
  QVERIFY(editor->loadFile(fixturePath(QStringLiteral("tests/test_models/Block20XY.stl"))));
  QTRY_COMPARE_WITH_TIMEOUT(editor->modelCount(), 1, 30000);
  QTRY_VERIFY_WITH_TIMEOUT(!undoIface->state().disabled, 5000);
  QVERIFY(redoIface->state().disabled);
  QTRY_VERIFY_WITH_TIMEOUT(!sliceIface->state().disabled, 5000);
  QVERIFY(exportIface->state().disabled);

  // Trigger undo and redo via QAccessibleActionInterface::pressAction().
  undoIface->actionInterface()->doAction(QAccessibleActionInterface::pressAction());
  QTRY_COMPARE_WITH_TIMEOUT(editor->modelCount(), 0, 5000);
  QTRY_VERIFY_WITH_TIMEOUT(undoIface->state().disabled, 3000);
  QTRY_VERIFY_WITH_TIMEOUT(!redoIface->state().disabled, 3000);

  redoIface->actionInterface()->doAction(QAccessibleActionInterface::pressAction());
  QTRY_COMPARE_WITH_TIMEOUT(editor->modelCount(), 1, 5000);
  QTRY_VERIFY_WITH_TIMEOUT(!undoIface->state().disabled, 3000);
  QTRY_VERIFY_WITH_TIMEOUT(redoIface->state().disabled, 3000);

  // Undo/redo respect the Prepare page gate in accessibility state.
  backend_->requestSelectTab(home);
  QTRY_COMPARE_WITH_TIMEOUT(backend_->property("currentPage").toInt(), home, 3000);
  QTRY_VERIFY_WITH_TIMEOUT(undoIface->state().disabled, 3000);
  QVERIFY(redoIface->state().disabled);
  backend_->requestSelectTab(prepare);
  QTRY_COMPARE_WITH_TIMEOUT(backend_->property("currentPage").toInt(), prepare, 3000);
  QTRY_VERIFY_WITH_TIMEOUT(!undoIface->state().disabled, 3000);

  // Trigger Save via accessibility pressAction -> opens Save As dialog for untitled project.
  if (QGuiApplication::platformName() == QStringLiteral("offscreen")) {
    saveIface->actionInterface()->doAction(QAccessibleActionInterface::pressAction());
    QObject *saveDlg = nullptr;
    QTRY_VERIFY_WITH_TIMEOUT(
        (saveDlg = window->findChild<QObject *>(QStringLiteral("saveProjectAsFileDialog"))) != nullptr
            && saveDlg->property("visible").toBool(),
        3000);
    QVERIFY(QMetaObject::invokeMethod(saveDlg, "reject"));
    QTRY_VERIFY_WITH_TIMEOUT(!saveDlg->property("visible").toBool(), 3000);
  }

  // Trigger Slice via accessibility pressAction -> real slice finishes and enables Export.
  QTRY_VERIFY_WITH_TIMEOUT(!sliceIface->state().disabled, 5000);
  sliceIface->actionInterface()->doAction(QAccessibleActionInterface::pressAction());
  QTRY_VERIFY_WITH_TIMEOUT(editor->canExportGCode(), 60000);
  // Export readiness precedes the asynchronous page change. Let PreviewPage
  // claim its initial canvas focus before starting keyboard navigation.
  QTRY_COMPARE_WITH_TIMEOUT(backend_->property("currentPage").toInt(),
                            backend_->property("tpPreview").toInt(), 8000);
  auto *legend = find("previewLegend");
  QVERIFY(legend);
  QTRY_VERIFY_WITH_TIMEOUT(legend->isVisible(), 8000);
  QTRY_VERIFY_WITH_TIMEOUT(!exportIface->state().disabled, 5000);
  QTRY_VERIFY_WITH_TIMEOUT(sliceIface->state().disabled, 5000);

  // Trigger Export via both accessibility pressAction and keyboard Space activation.
  if (QGuiApplication::platformName() == QStringLiteral("offscreen")) {
    // Exercise keyboard navigation before the platform file dialog takes focus.
    window->requestActivate();
    QTRY_VERIFY_WITH_TIMEOUT(window->isActive(), 3000);
    QTRY_VERIFY_WITH_TIMEOUT(window->activeFocusItem()
                                 && window->activeFocusItem()->isAncestorOf(legend), 3000);
    exportMenuBtn->forceActiveFocus(Qt::TabFocusReason);
    QTRY_COMPARE_WITH_TIMEOUT(window->activeFocusItem(), exportMenuBtn, 2000);
    QTest::keyClick(window, Qt::Key_Tab);
    QTRY_COMPARE_WITH_TIMEOUT(window->activeFocusItem(), exportActionBtn, 2000);
    QTest::keyClick(window, Qt::Key_Space);
    QObject *exportDlg = nullptr;
    QTRY_VERIFY_WITH_TIMEOUT(
        (exportDlg = window->findChild<QObject *>(QStringLiteral("exportGCodeDlg"))) != nullptr
            && exportDlg->property("visible").toBool(),
        3000);
    QVERIFY(QMetaObject::invokeMethod(exportDlg, "reject"));
    QTRY_VERIFY_WITH_TIMEOUT(!exportDlg->property("visible").toBool(), 3000);

    exportIface->actionInterface()->doAction(QAccessibleActionInterface::pressAction());
    QTRY_VERIFY_WITH_TIMEOUT(exportDlg->property("visible").toBool(), 3000);
    QVERIFY(QMetaObject::invokeMethod(exportDlg, "reject"));
    QTRY_VERIFY_WITH_TIMEOUT(!exportDlg->property("visible").toBool(), 3000);
  }

  QVERIFY2(scriptErrors.messages().isEmpty(),
           qPrintable(QStringLiteral("QML script errors: %1")
                          .arg(scriptErrors.messages().join(QStringLiteral("; ")))));
}

void QmlInteractiveUiTests::errorToastTitleContrastLightAndDark()
{
  QmlScriptErrorCapture scriptErrors;
  dismissInheritedNotifications();

  auto *settings = qobject_cast<SettingsViewModel *>(backend_->settingsViewModel());
  QVERIFY(settings != nullptr);
  const int previousTheme = settings->themeIndex();

  QQmlComponent comp(engine_, QUrl(QStringLiteral("qrc:/qml/OWzx/components/ErrorToast.qml")));
  QVERIFY2(!comp.isError(), qPrintable(comp.errorString()));

  QQuickWindow *win = new QQuickWindow;
  win->resize(640, 360);
  std::unique_ptr<QObject> obj(comp.createWithInitialProperties(
      {{QStringLiteral("parent"), QVariant::fromValue(win->contentItem())}}));
  QVERIFY2(obj != nullptr, qPrintable(comp.errorString()));
  auto *toastHost = qobject_cast<QQuickItem *>(obj.get());
  QVERIFY(toastHost != nullptr);
  QCOMPARE(toastHost->parentItem(), win->contentItem());
  win->show();

  const auto cleanup = qScopeGuard([&] {
    dismissInheritedNotifications();
    obj.reset();
    if (settings->themeIndex() != previousTheme) {
      settings->setThemeIndex(previousTheme);
      QCoreApplication::processEvents();
    }
    win->hide();
    win->deleteLater();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  });

  const auto relativeLuminance = [](const QColor &c) -> double {
    const auto lin = [](double v) -> double {
      return v <= 0.04045 ? (v / 12.92) : std::pow((v + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * lin(c.redF()) + 0.7152 * lin(c.greenF()) + 0.0722 * lin(c.blueF());
  };
  const auto compositeOver = [](const QColor &fg, const QColor &bg) -> QColor {
    const double a = fg.alphaF();
    if (a >= 0.999)
      return QColor::fromRgbF(fg.redF(), fg.greenF(), fg.blueF(), 1.0);
    return QColor::fromRgbF(fg.redF() * a + bg.redF() * (1.0 - a),
                            fg.greenF() * a + bg.greenF() * (1.0 - a),
                            fg.blueF() * a + bg.blueF() * (1.0 - a), 1.0);
  };
  const auto minContrastRatio = [&](const QColor &fg, const QColor &bg) -> double {
    const auto ratio = [&](const QColor &backdrop) -> double {
      const QColor resolvedBg = compositeOver(bg, backdrop);
      const QColor resolvedFg = compositeOver(fg, resolvedBg);
      const double l1 = relativeLuminance(resolvedFg);
      const double l2 = relativeLuminance(resolvedBg);
      return (qMax(l1, l2) + 0.05) / (qMin(l1, l2) + 0.05);
    };
    return qMin(ratio(QColor(Qt::white)), ratio(QColor(Qt::black)));
  };

  struct ThemeSpec {
    const char *name;
    int index;
    QColor backdrop;
  };
  const ThemeSpec themes[] = {
      {"light", 1, QColor(Qt::white)},
      {"dark", 0, QColor(0x1e, 0x1d, 0x1b)},
  };
  const int severities[] = {
      NotiInfo,
      NotiSuccess,
      NotiWarning,
      NotiError,
      NotiSeriousWarning,
      NotiHint,
      NotiPrintInfo,
      NotiPrintInfoShort,
      NotiProgress,
      NotiSlicingProgress,
  };

  for (const ThemeSpec &theme : themes) {
    win->setColor(theme.backdrop);
    settings->setThemeIndex(theme.index);
    QTRY_COMPARE_WITH_TIMEOUT(backend_->qmlTheme(), QString::fromLatin1(theme.name), 3000);

    for (int sev : severities) {
      dismissInheritedNotifications();
      backend_->postNotification(
          QStringLiteral("切片已完成，可以预览或导出 G-code"),
          QStringLiteral("切片完成"),
          sev);
      QQuickItem *titleItem = nullptr;
      QQuickItem *bodyItem = nullptr;
      QQuickItem *messageItem = nullptr;
      QTRY_VERIFY_WITH_TIMEOUT(
          (titleItem = namedVisualChild(toastHost, QStringLiteral("toastTitle"))) != nullptr
              && (bodyItem = namedVisualChild(toastHost, QStringLiteral("toastBody"))) != nullptr
              && (messageItem = namedVisualChild(toastHost, QStringLiteral("toastMessage"))) != nullptr
              && titleItem->isVisible() && bodyItem->isVisible()
              && titleItem->width() > 0.0 && titleItem->height() > 0.0,
          3000);

      const QColor titleColor = titleItem->property("color").value<QColor>();
      const QColor messageColor = messageItem->property("color").value<QColor>();
      const QColor bodyColor = bodyItem->property("color").value<QColor>();
      const double titleRatio = minContrastRatio(titleColor, bodyColor);
      const double messageRatio = minContrastRatio(messageColor, bodyColor);
      QVERIFY2(titleRatio >= 4.5,
               qPrintable(QStringLiteral("Toast title contrast < 4.5:1 (theme=%1 sev=%2 fg=%3 bg=%4 ratio=%5)")
                              .arg(QString::fromLatin1(theme.name))
                              .arg(sev)
                              .arg(titleColor.name(QColor::HexArgb), bodyColor.name(QColor::HexArgb))
                              .arg(titleRatio, 0, 'f', 2)));
      QVERIFY2(messageRatio >= 4.5,
               qPrintable(QStringLiteral("Toast message contrast < 4.5:1 (theme=%1 sev=%2 fg=%3 bg=%4 ratio=%5)")
                              .arg(QString::fromLatin1(theme.name))
                              .arg(sev)
                              .arg(messageColor.name(QColor::HexArgb), bodyColor.name(QColor::HexArgb))
                              .arg(messageRatio, 0, 'f', 2)));

      if (sev == NotiSuccess) {
        const QImage frame = grabRenderedFrame(
            win, QStringLiteral("toast_contrast_%1.png").arg(QString::fromLatin1(theme.name)));
        const QRect titleRect = titleItem->mapRectToScene(titleItem->boundingRect()).toAlignedRect()
                                    .intersected(frame.rect());
        QVERIFY2(!titleRect.isEmpty(), "Rendered toast title rect must stay inside the window");
        const QImage crop = frame.copy(titleRect).convertToFormat(QImage::Format_RGB32);
        const QColor bgSample = crop.pixelColor(0, 0);
        double maxRenderedContrast = 1.0;
        for (int y = 0; y < crop.height(); ++y) {
          for (int x = 0; x < crop.width(); ++x) {
            const QColor px = crop.pixelColor(x, y);
            const double l1 = relativeLuminance(px);
            const double l2 = relativeLuminance(bgSample);
            const double r = (qMax(l1, l2) + 0.05) / (qMin(l1, l2) + 0.05);
            if (r > maxRenderedContrast)
              maxRenderedContrast = r;
          }
        }
        QVERIFY2(maxRenderedContrast >= 3.0,
                 qPrintable(QStringLiteral("Rendered toast title pixels lack visible contrast in %1 theme: max=%2")
                                .arg(QString::fromLatin1(theme.name))
                                .arg(maxRenderedContrast, 0, 'f', 2)));
      }
    }

    // Long message collapses behind the "More" link, which must also pass >= 4.5:1.
    dismissInheritedNotifications();
    backend_->postNotification(
        QStringLiteral("Line 1\nLine 2\nLine 3\nLine 4\nLine 5\nLine 6\nLine 7"),
        QStringLiteral("提示标题"),
        NotiWarning);
    QQuickItem *moreLink = nullptr;
    QQuickItem *bodyItem = nullptr;
    QTRY_VERIFY_WITH_TIMEOUT(
        (moreLink = namedVisualChild(toastHost, QStringLiteral("toastShowDetails"))) != nullptr
            && (bodyItem = namedVisualChild(toastHost, QStringLiteral("toastBody"))) != nullptr
            && moreLink->isVisible(),
        3000);
    const QColor linkColor = moreLink->property("color").value<QColor>();
    const QColor bodyColor = bodyItem->property("color").value<QColor>();
    const double linkRatio = minContrastRatio(linkColor, bodyColor);
    QVERIFY2(linkRatio >= 4.5,
             qPrintable(QStringLiteral("Toast More-link contrast < 4.5:1 (theme=%1 fg=%2 bg=%3 ratio=%4)")
                            .arg(QString::fromLatin1(theme.name))
                            .arg(linkColor.name(QColor::HexArgb), bodyColor.name(QColor::HexArgb))
                            .arg(linkRatio, 0, 'f', 2)));
  }

  QVERIFY2(scriptErrors.messages().isEmpty(),
           qPrintable(QStringLiteral("QML script errors: %1")
                          .arg(scriptErrors.messages().join(QStringLiteral("; ")))));
}

void QmlInteractiveUiTests::uiAuditFixesBehavioralRegressions()
{
  QmlScriptErrorCapture scriptErrors;
  QQuickWindow *window = loadMainWindow();
  QVERIFY(window != nullptr);
  window->resize(1440, 900);
  QTest::qWait(80);
  QCoreApplication::processEvents();

  auto *editor = qobject_cast<EditorViewModel *>(
      backend_->property("editorViewModel").value<QObject *>());
  auto *config = qobject_cast<ConfigViewModel *>(
      backend_->property("configViewModel").value<QObject *>());
  QVERIFY(editor && config);
  QObject *appSettings = engine_->singletonInstance<QObject *>("OWzx", "AppSettings");
  QVERIFY(appSettings != nullptr);

  // 1) D1: Backend.noti* aliases & ErrorBanner gates strictly on NotiWarning (2).
  QCOMPARE(backend_->property("notiInfo").toInt(), 0);
  QCOMPARE(backend_->property("notiSuccess").toInt(), 1);
  QCOMPARE(backend_->property("notiWarning").toInt(), 2);
  QCOMPARE(backend_->property("notiError").toInt(), 3);
  auto *errorBanner = window->findChild<QQuickItem *>(QStringLiteral("errorBanner"));
  QVERIFY2(errorBanner != nullptr, "ErrorBanner must expose objectName errorBanner");
  backend_->postNotification(QStringLiteral("saved ok"), QStringLiteral("ok"),
                             backend_->property("notiSuccess").toInt());
  QTRY_VERIFY(!errorBanner->isVisible());
  backend_->postError(QStringLiteral("warning banner check"),
                      backend_->property("notiWarning").toInt());
  QTRY_VERIFY(errorBanner->isVisible());
  backend_->postError(QStringLiteral("hard error check"),
                      backend_->property("notiError").toInt());
  QTRY_VERIFY(!errorBanner->isVisible());
  dismissInheritedNotifications();

  // 2) MD5: macOSMenuBarLoader is inert (enabled == false) on macOS.
#ifdef Q_OS_MACOS
  auto *menuBarLoader = window->findChild<QQuickItem *>(QStringLiteral("macOSMenuBarLoader"));
  QVERIFY2(menuBarLoader != nullptr, "macOSMenuBarLoader must exist on macOS");
  QVERIFY2(!menuBarLoader->isEnabled(), "macOSMenuBarLoader must stay disabled so it cannot be hit in-window");
#endif

  // 3) PP2-2: CommandPalette commands filter page-multi reactively via enable_multi_machine.
  QObject *palette = window->findChild<QObject *>(QStringLiteral("commandPalette"));
  QVERIFY(palette != nullptr);
  auto hasPageMulti = [&]() {
    const QVariantList cmds = palette->property("commands").toList();
    for (const QVariant &v : cmds) {
      if (v.toMap().value(QStringLiteral("id")).toString() == QStringLiteral("page-multi"))
        return true;
    }
    return false;
  };
  QMetaObject::invokeMethod(appSettings, "setValue",
                            Q_ARG(QString, QStringLiteral("enable_multi_machine")),
                            Q_ARG(QVariant, QVariant(false)));
  QMetaObject::invokeMethod(appSettings, "sync");
  QTRY_VERIFY(!hasPageMulti());
  QMetaObject::invokeMethod(appSettings, "setValue",
                            Q_ARG(QString, QStringLiteral("enable_multi_machine")),
                            Q_ARG(QVariant, QVariant(true)));
  QMetaObject::invokeMethod(appSettings, "sync");
  QTRY_VERIFY(hasPageMulti());
  QMetaObject::invokeMethod(appSettings, "setValue",
                            Q_ARG(QString, QStringLiteral("enable_multi_machine")),
                            Q_ARG(QVariant, QVariant(false)));
  QMetaObject::invokeMethod(appSettings, "sync");
  QTRY_VERIFY(!hasPageMulti());

  // 4) D4: dailyTipDialog centers in Overlay.overlay with full non-collapsed height.
  QObject *tipHost = window->findChild<QObject *>(QStringLiteral("dailyTipDialogHost"));
  QVERIFY2(tipHost != nullptr, "dailyTipDialogHost must exist");
  QMetaObject::invokeMethod(tipHost, "open");
  QObject *tipDlg = nullptr;
  QTRY_VERIFY_WITH_TIMEOUT(
      (tipDlg = tipHost->property("item").value<QObject *>()) != nullptr
          && tipDlg->property("visible").toBool(),
      3000);
  auto *tipPopupItem = tipDlg->property("background").value<QQuickItem *>();
  QVERIFY(tipPopupItem != nullptr);
  const QRectF tipRect = tipPopupItem->mapRectToScene(tipPopupItem->boundingRect());
  QVERIFY2(tipRect.x() > 100.0 && tipRect.y() > 100.0,
           qPrintable(QStringLiteral("dailyTipDialog stuck near origin: (%1,%2)").arg(tipRect.x()).arg(tipRect.y())));
  QVERIFY2(tipRect.height() >= 140.0,
           qPrintable(QStringLiteral("dailyTipDialog height collapsed: %1").arg(tipRect.height())));
  QMetaObject::invokeMethod(tipDlg, "close");
  QTRY_VERIFY(!tipDlg->property("visible").toBool());

  // 5) PreparePage: PP2-1 viewportRef, MD1 openResolved window-scene mapping, D4b arrangeSettingsPopup, MD2 live gates.
  backend_->requestSelectTab(backend_->property("tp3DEditor").toInt());
  QTRY_COMPARE_WITH_TIMEOUT(backend_->property("currentPage").toInt(),
                            backend_->property("tp3DEditor").toInt(), 5000);
  QTest::qWait(100);
  QCoreApplication::processEvents();

  auto *objTree = window->findChild<QObject *>(QStringLiteral("prepareObjectTree"));
  QVERIFY(objTree != nullptr);
  // Walk up from prepareObjectTree to ObjectListPanel and verify viewportRef is non-null.
  QObject *objPanel = objTree;
  while (objPanel && objPanel->metaObject()->indexOfProperty("viewportRef") < 0)
    objPanel = objPanel->parent();
  QVERIFY2(objPanel != nullptr, "ObjectListPanel ancestor must exist");
  QVERIFY2(objPanel->property("viewportRef").value<QObject *>() != nullptr,
           "PP2-1: LeftSidebar must forward non-null viewportRef to ObjectListPanel");

  auto *arrangePopup = window->findChild<QObject *>(QStringLiteral("arrangeSettingsPopup"));
  QVERIFY2(arrangePopup != nullptr, "arrangeSettingsPopup must exist");
  QMetaObject::invokeMethod(arrangePopup, "open");
  QTRY_VERIFY(arrangePopup->property("visible").toBool());
  auto *arrangeItem = arrangePopup->property("background").value<QQuickItem *>();
  QVERIFY(arrangeItem != nullptr);
  const QRectF arrangeRect = arrangeItem->mapRectToScene(arrangeItem->boundingRect());
  QVERIFY2(arrangeRect.x() > 100.0 && arrangeRect.y() > 50.0,
           qPrintable(QStringLiteral("D4b: arrangeSettingsPopup off-screen at (%1,%2)")
                          .arg(arrangeRect.x()).arg(arrangeRect.y())));
  QMetaObject::invokeMethod(arrangePopup, "close");
  QTRY_VERIFY(!arrangePopup->property("visible").toBool());

  // MD1 + MD2: locate PrepareContextMenus under PreparePage.
  QObject *prepMenus = nullptr;
  for (QObject *o : window->findChildren<QObject *>()) {
    if (o->metaObject()->indexOfMethod("openResolved(QVariant,QVariant,QVariant)") >= 0
        && std::strstr(o->metaObject()->className(), "PrepareContextMenus") != nullptr) {
      prepMenus = o;
      break;
    }
  }
  QVERIFY2(prepMenus != nullptr, "PrepareContextMenus instance must exist");

  // Window-scene (800, 320) must land within 2px of scene (800, 320) (no -392px or +70px drift).
  QMetaObject::invokeMethod(prepMenus, "openResolved",
                            Q_ARG(QVariant, 0), Q_ARG(QVariant, 800.0), Q_ARG(QVariant, 320.0));
  QObject *openedMenu = nullptr;
  QTRY_VERIFY_WITH_TIMEOUT(([&]() {
    for (QObject *c : prepMenus->findChildren<QObject *>()) {
      if (c->property("visible").toBool() && c->metaObject()->indexOfProperty("background") >= 0
          && std::strstr(c->metaObject()->className(), "Menu") != nullptr) {
        openedMenu = c;
        return true;
      }
    }
    return false;
  })(), 3000);
  auto *menuItem = openedMenu->property("background").value<QQuickItem *>();
  QVERIFY(menuItem != nullptr);
  const QPointF menuSceneTopLeft = menuItem->mapToScene(QPointF(0, 0));
  QVERIFY2(qAbs(menuSceneTopLeft.x() - 800.0) <= 3.0 && qAbs(menuSceneTopLeft.y() - 320.0) <= 3.0,
           qPrintable(QStringLiteral("MD1: menu landed at (%1,%2) instead of scene (800,320)")
                          .arg(menuSceneTopLeft.x()).arg(menuSceneTopLeft.y())));
  QMetaObject::invokeMethod(openedMenu, "close");
  QTRY_VERIFY(!openedMenu->property("visible").toBool());

  // MD2: live align/distribute gates follow selection & instance additions.
  backend_->topbarNewProject();
  QTRY_COMPARE(editor->objectCount(), 0);
  QVERIFY(editor->addPrimitiveToPlate(0));
  QTRY_COMPARE(editor->objectCount(), 1);
  editor->selectObject(0);
  QObject *alignAction = prepMenus->findChild<QObject *>(QStringLiteral("alignXMinAction"));
  QObject *alignParentAction = prepMenus->findChild<QObject *>(QStringLiteral("alignToParentXAction"));
  QObject *distAction = prepMenus->findChild<QObject *>(QStringLiteral("distributeXAction"));
  QVERIFY(alignAction && alignParentAction && distAction);
  QTRY_COMPARE(alignAction->property("enabled").toBool(), false);
  QTRY_COMPARE(alignParentAction->property("enabled").toBool(), true);
  QTRY_COMPARE(distAction->property("enabled").toBool(), false);
  QVERIFY(editor->addSelectedInstance());
  QTRY_COMPARE(alignAction->property("enabled").toBool(), true);
  QVERIFY(editor->addSelectedInstance());
  QTRY_COMPARE(distAction->property("enabled").toBool(), true);

  // 6) PP2-6: AssemblePage badge filamentText updates reactively on preset switch.
  auto *presetSvc = qobject_cast<PresetService *>(
      backend_->property("presetService").value<QObject *>());
  QVERIFY(presetSvc != nullptr);
  const QString customPetg = QStringLiteral("AuditTest PETG");
  presetSvc->createCustomPreset(PresetService::FilamentCat, customPetg,
                                {{QStringLiteral("filament_type"), QVariantList{QStringLiteral("PETG")}}});
  backend_->requestChangeViewMode(backend_->property("vmAssembleView").toInt());
  QObject *badgeFilament = nullptr;
  QTRY_VERIFY_WITH_TIMEOUT(
      (badgeFilament = window->findChild<QObject *>(QStringLiteral("assemblyPlateBadgeFilament"))) != nullptr,
      5000);
  QVERIFY(config->requestFilamentPresetForSlot(0, customPetg));
  QTRY_COMPARE(badgeFilament->property("text").toString(), QStringLiteral("PETG"));
  backend_->requestChangeViewMode(backend_->property("vmView3D").toInt());

  // 7) D5b + D7 + PreparePage.qml:150 bonus fix: context-menu requestRenamePlate
  //    opens CxDialog plateRenameDialog without ReferenceError, and Enter commits trimmed rename.
  QCOMPARE(editor->synchronizeViewportContext(2, -1, -1, -1, 0), 4);
  QMetaObject::invokeMethod(prepMenus, "requestRenamePlate");
  QObject *plateRenameDlg = nullptr;
  QTRY_VERIFY_WITH_TIMEOUT(
      (plateRenameDlg = window->findChild<QObject *>(QStringLiteral("plateRenameDialog"))) != nullptr
          && plateRenameDlg->property("visible").toBool(),
      3000);
  auto *plateRenameField = plateRenameDlg->findChild<QQuickItem *>(QStringLiteral("plateRenameField"));
  QVERIFY(plateRenameField != nullptr);
  plateRenameField->setProperty("text", QStringLiteral("  Plate Enter Test  "));
  QTest::keyClick(window, Qt::Key_Return);
  QTRY_VERIFY_WITH_TIMEOUT(editor->plateName(0) == QStringLiteral("Plate Enter Test"), 3000);

  // 8) PP2-5 + D1 manual-add duplicate IP reason + D5 lanRenameDialog draft reset on MonitorPage.
  backend_->requestSelectTab(backend_->property("tpDevice").toInt());
  QTRY_COMPARE_WITH_TIMEOUT(backend_->property("currentPage").toInt(),
                            backend_->property("tpDevice").toInt(), 5000);
  QObject *manualAddDlg = nullptr;
  QTRY_VERIFY_WITH_TIMEOUT(
      (manualAddDlg = window->findChild<QObject *>(QStringLiteral("monitorManualAddDialog"))) != nullptr,
      5000);
  QMetaObject::invokeMethod(manualAddDlg, "manualAddRequested",
                            Q_ARG(QString, QStringLiteral("Lab Printer")),
                            Q_ARG(QString, QStringLiteral("127.0.0.99")),
                            Q_ARG(QString, QString()),
                            Q_ARG(int, 1));
  QCoreApplication::processEvents();
  // Second add with the same IP must fail with NotiWarning and mention the duplicate IP.
  QMetaObject::invokeMethod(manualAddDlg, "manualAddRequested",
                            Q_ARG(QString, QStringLiteral("Dup Printer")),
                            Q_ARG(QString, QStringLiteral("127.0.0.99")),
                            Q_ARG(QString, QString()),
                            Q_ARG(int, 1));
  QTRY_COMPARE(backend_->lastErrorSeverity(), backend_->property("notiWarning").toInt());
  QVERIFY2(backend_->lastErrorMessage().contains(QStringLiteral("127.0.0.99")),
           qPrintable(QStringLiteral("Expected duplicate IP reason, got: %1").arg(backend_->lastErrorMessage())));
  dismissInheritedNotifications();

  // SD card tab on offline Moonraker device shows sdOfflineCard exclusively.
  auto *detailTabBar = window->findChild<QObject *>(QStringLiteral("monitorDetailTabBar"));
  QVERIFY(detailTabBar != nullptr);
  detailTabBar->setProperty("currentIndex", 1);
  auto *sdOfflineCard = window->findChild<QQuickItem *>(QStringLiteral("sdOfflineCard"));
  auto *sdLanFilesPanel = window->findChild<QQuickItem *>(QStringLiteral("sdLanFilesPanel"));
  auto *sdFallbackCard = window->findChild<QQuickItem *>(QStringLiteral("sdFallbackCard"));
  QVERIFY(sdOfflineCard && sdLanFilesPanel && sdFallbackCard);
  QTRY_VERIFY(sdOfflineCard->isVisible());
  QVERIFY(!sdLanFilesPanel->isVisible());
  QVERIFY(!sdFallbackCard->isVisible());

  // D5: lanRenameDialog resets stale draft after Cancel and reopening.
  QObject *monitorVm = backend_->property("monitorViewModel").value<QObject *>();
  QVERIFY(monitorVm != nullptr);
  QMetaObject::invokeMethod(monitorVm, "selectDevice", Q_ARG(int, 0));
  QTRY_COMPARE(monitorVm->property("selectedDeviceName").toString(), QStringLiteral("Lab Printer"));
  QObject *lanRenameDlg = window->findChild<QObject *>(QStringLiteral("lanRenameDialog"));
  QVERIFY(lanRenameDlg != nullptr);
  QMetaObject::invokeMethod(lanRenameDlg, "open");
  QTRY_VERIFY(lanRenameDlg->property("visible").toBool());
  auto *lanRenameInput = lanRenameDlg->findChild<QQuickItem *>(QStringLiteral("lanRenameInput"));
  QVERIFY(lanRenameInput != nullptr);
  QCOMPARE(lanRenameInput->property("text").toString(), QStringLiteral("Lab Printer"));
  lanRenameInput->setProperty("text", QStringLiteral("Unsaved Stale Draft"));
  QMetaObject::invokeMethod(lanRenameDlg, "reject");
  QTRY_VERIFY(!lanRenameDlg->property("visible").toBool());
  QMetaObject::invokeMethod(lanRenameDlg, "open");
  QTRY_VERIFY(lanRenameDlg->property("visible").toBool());
  QCOMPARE(lanRenameInput->property("text").toString(), QStringLiteral("Lab Printer"));
  QMetaObject::invokeMethod(lanRenameDlg, "reject");
  QTRY_VERIFY(!lanRenameDlg->property("visible").toBool());
  // Control the second printer through the actual window. The first one is
  // offline. No command may fall back to row zero or follow a changed selection.
  auto *monitor = qobject_cast<MonitorViewModel *>(monitorVm);
  QVERIFY(monitor);
  GenericKlipperStub printer;
  QVERIFY(printer.start());
  QVERIFY(monitor->addManualDevice("Second", "127.0.0.1", {}, printer.port()));
  monitor->selectDevice(1);
  QTRY_COMPARE(monitor->selectedDeviceStatus(), QStringLiteral("printing"));
  detailTabBar->setProperty("currentIndex", 0);
  auto *pausePrint = window->findChild<QQuickItem *>("monitorPausePrint");
  auto *stopPrint = window->findChild<QQuickItem *>("monitorStopPrint");
  auto *stopConfirm = window->findChild<QObject *>("monitorStopConfirm");
  QVERIFY(pausePrint && stopPrint && stopConfirm);
  pumpWindow(window);
  if (!shotsDir_.isEmpty())
    QVERIFY(window->grabWindow().save(QDir(shotsDir_).filePath("monitor-online.png")));
  // Repeater delegates are visual children of the layout.
  QList<QQuickItem *> monitorItems;
  collectItems(window->contentItem(), monitorItems);
  QQuickItem *statusTab = nullptr;
  for (auto *item : monitorItems)
    if (item->objectName() == QStringLiteral("monitorDetailTab0"))
      statusTab = item;
  auto *transport = window->findChild<QQuickItem *>("monitorTransport");
  auto *legacy = window->findChild<QQuickItem *>("monitorLegacyControls");
  QVERIFY(statusTab);
  QVERIFY2(statusTab->height() >= 30, qPrintable(QString::number(statusTab->height())));
  QVERIFY(transport && transport->isVisible());
  QCOMPARE(transport->property("text").toString(), QStringLiteral("HTTP"));
  QVERIFY(legacy && !legacy->isVisible());
  QVERIFY(clickItemCenter(window, pausePrint));
  QTRY_COMPARE(printer.pauseHits, 1);
  QVERIFY(clickItemCenter(window, stopPrint));
  QTRY_VERIFY(stopConfirm->property("visible").toBool());
  monitor->selectDevice(0);
  QTRY_VERIFY(!stopConfirm->property("visible").toBool());
  QCOMPARE(printer.cancelHits, 0);
  monitor->selectDevice(1);
  monitor->setSearchText("Second");
  QTRY_COMPARE(monitor->selectedDeviceIndex(), 0);
  pumpWindow(window);
  QVERIFY(clickItemCenter(window, stopPrint));
  QTRY_VERIFY(stopConfirm->property("visible").toBool());
  QTest::keyClick(window, Qt::Key_Return);
  QTRY_COMPARE(printer.cancelHits, 1);
  auto *send = window->findChild<QObject *>("printDialogHarness");
  QVERIFY(send);
  QVERIFY(QMetaObject::invokeMethod(send, "rebuildPrinterModel"));
  QTRY_VERIFY(send->property("printerSelected").toBool());
  QVERIFY(!send->property("devicePrintable").toBool());
  monitor->setSearchText({});
  QTRY_COMPARE(monitor->selectedDeviceIndex(), 1);
  QVERIFY(send->property("printerSelected").toBool());
  monitor->setSearchText("Second");
  monitor->removeLanDevice(0);
  QTRY_VERIFY(!send->property("printerSelected").toBool());
  monitor->setSearchText({});
  QCOMPARE(monitor->deviceAt(0).value("name").toString(), QStringLiteral("Lab Printer"));
  QMetaObject::invokeMethod(monitorVm, "removeLanDevice", Q_ARG(int, 0));

  // 9) P3-lang-buttons + D11: importGroupingDialog sizes fluidly in English without clipping.
  auto *settings = backend_->property("settingsViewModel").value<QObject *>();
  QVERIFY(settings != nullptr);
  const int prevLang = settings->property("languageIndex").toInt();
  settings->setProperty("languageIndex", 1); // English
  QMetaObject::invokeMethod(window, "maybeGroupImport",
                            Q_ARG(QVariant, QVariant(QStringList{QStringLiteral("/tmp/a.stl"),
                                                                 QStringLiteral("/tmp/b.stl")})));
  QObject *groupDlg = nullptr;
  QTRY_VERIFY_WITH_TIMEOUT(
      (groupDlg = window->findChild<QObject *>(QStringLiteral("importGroupingDialog"))) != nullptr
          && groupDlg->property("visible").toBool(),
      3000);
  auto *multiBtn = groupDlg->findChild<QQuickItem *>(QStringLiteral("importGroupingMultiButton"));
  auto *singleBtn = groupDlg->findChild<QQuickItem *>(QStringLiteral("importGroupingSingleButton"));
  QVERIFY(multiBtn && singleBtn);
  QVERIFY2(multiBtn->width() >= multiBtn->implicitWidth() - 1.0,
           qPrintable(QStringLiteral("Multi button clipped: w=%1 iw=%2").arg(multiBtn->width()).arg(multiBtn->implicitWidth())));
  QVERIFY2(singleBtn->width() >= singleBtn->implicitWidth() - 1.0,
           qPrintable(QStringLiteral("Single button clipped: w=%1 iw=%2").arg(singleBtn->width()).arg(singleBtn->implicitWidth())));
  QTest::keyClick(window, Qt::Key_Escape);
  QTRY_VERIFY(!groupDlg->property("visible").toBool());
  settings->setProperty("languageIndex", prevLang);

  // 10) OBS-badge / P3-1: NotificationCenter unread badge uses high-contrast tokens (>= 4.5:1).
  auto *notifCenter = window->findChild<QObject *>(QStringLiteral("notificationCenter"));
  if (notifCenter) {
    auto *badgeText = notifCenter->findChild<QQuickItem *>(QStringLiteral("unreadBadgeText"));
    if (badgeText && badgeText->parentItem()) {
      const QColor fg = badgeText->property("color").value<QColor>();
      const QColor bg = badgeText->parentItem()->property("color").value<QColor>();
      auto relLum = [](const QColor &c) {
        auto ch = [](double v) { return v <= 0.03928 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
        return 0.2126 * ch(c.redF()) + 0.7152 * ch(c.greenF()) + 0.0722 * ch(c.blueF());
      };
      const double l1 = relLum(fg), l2 = relLum(bg);
      const double ratio = (qMax(l1, l2) + 0.05) / (qMin(l1, l2) + 0.05);
      QVERIFY2(ratio >= 4.5, qPrintable(QStringLiteral("Unread badge contrast < 4.5:1 (%1)").arg(ratio)));
    }
  }

  releaseMainWindow(window);
  QVERIFY2(scriptErrors.messages().isEmpty(),
           qPrintable(QStringLiteral("QML script errors: %1")
                          .arg(scriptErrors.messages().join(QStringLiteral("; ")))));
}

#include "QmlInteractiveUiTests.moc"

