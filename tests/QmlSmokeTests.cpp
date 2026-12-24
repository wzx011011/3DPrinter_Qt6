// QmlSmokeTests — Q14 QML behavior smoke suite (audit 2026-10-10 ④ Q14).
//
// First behavioral net over the QML tree (before this suite the only QML
// coverage was QmlUiAuditTests' source-string locks — zero engine
// instantiation). Loads the real qrc resources that ship in OWzxSlicer.exe
// (main.qml + all 10 pages) through a QQmlApplicationEngine and asserts:
//   1. zero QML errors during creation,
//   2. the app's OWzx module singletons (Backend / AppSettings, S8) are
//      present and the backend view-model
//      surface (editorViewModel / previewViewModel / ... ) is non-null,
//   3. main.qml instantiates (root window + 9-slot StackLayout contract,
//      main.qml:928-1046),
//   4. every page instantiates standalone with the same initial required
//      properties main.qml binds (HomePage:929, Plater:966, MonitorPage:976,
//      MultiMachinePage:986, ProjectPage:995, CalibrationPage:1009,
//      PreferencesPage:1030).
// This is the safety net S1 (NOTIFY re-pointing makes missed bindings fail
// silently) and X2 (mass QML rewrite) depend on; S7 locks migrate onto it.
//
// Platform: runs under the minimal QPA platform plugin by default. The suite
// never shows/exposes a window, so the scene graph never renders a frame —
// RhiViewport's render path (D3D-coupled, QQuickRhiItem) is constructor-only
// here and its renderer is never created. That keeps the smoke net
// deterministic and GPU-free while still exercising the full object tree,
// every binding evaluation and every Component.onCompleted handler
// (binding re-evaluation is exactly what S1 needs observed). OWZX_QMLSMOKE_
// PLATFORM overrides (e.g. =offscreen) for future visual work (X4), and an
// externally-set QT_QPA_PLATFORM is respected as-is.
//
// Engine/backend lifetime: BackendContext and the QQmlApplicationEngine are
// intentionally leaked at process exit, mirroring main_qml.cpp:573 ("skip
// late Qt teardown hazards seen in VisualRegressionTests") — the OS reclaims
// everything; teardown of a fully-populated QML window tree is not part of
// the behavior under test.

#include <QtTest>
#include <QCoreApplication>
#include <QEvent>
#include <QFileInfo>
#include <QGuiApplication>
#include <QFontDatabase>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickWindow>
#include "IsolatedTestProfile.h"
#include <QSettings>
#include <QTemporaryDir>
#include <QFile>
#include <QRegularExpression>
#include <QSet>
#include <memory>

#include "core/debug/CrashHandlerWin.h"
#include "core/viewmodels/EditorViewModel.h"
#include "qml_gui/BackendContext.h"
#include "qml_gui/CameraImageProvider.h"
#include "qml_gui/TextureThumbnailProvider.h"
#include "qml_gui/QmlModule.h"
#include "qml_gui/Renderer/RhiViewport.h"
#include "core/model/ConfigOptionFilterProxy.h"
#include "core/model/ConfigOptionModel.h"
#include "core/viewmodels/ConfigViewModel.h"

#include <QSignalSpy>

namespace {

// Depth-first search for the first descendant declaring the given dynamic
// (QML) property. Used to locate the UnsavedChangesDialog instance inside a
// SettingsDialog window ("diffRows" is declared only there) without
// depending on QML object names.
QObject *findDescendantDeclaringProperty(QObject *root, const char *propertyName)
{
  if (!root)
    return nullptr;
  const QList<QObject *> children = root->children();
  for (QObject *child : children)
  {
    if (child->property(propertyName).isValid())
      return child;
    if (QObject *hit = findDescendantDeclaringProperty(child, propertyName))
      return hit;
  }
  return nullptr;
}
// S7: depth-first collection of every `text` string property on the QML
// object tree. Disclosure copy lives on Text/Label items (and any custom
// control exposing text), so a token search over this list is the runtime
// equivalent of the former source-string locks — but at property level.
void collectTextProperties(QObject *object, QStringList &out)
{
  if (!object)
    return;
  const QVariant text = object->property("text");
  if (text.typeId() == QMetaType::QString)
    out.append(text.toString());
  const QList<QObject *> children = object->children();
  for (QObject *child : children)
    collectTextProperties(child, out);
}

} // namespace

class QmlSmokeTests : public QObject
{
  Q_OBJECT

private slots:
  void initTestCase();
  void contextPropertiesReadable();
  void mainQmlLoads();
  void pagesInstantiate();
  void pagesInstantiate_data();
  // ── S1 (audit ④): per-cluster NOTIFY migration checks. Each cluster commit
  // extends s1ClusterNotifyContract with its re-pointed properties; the
  // dynamic re-evaluation slot drives real mutations and counts binding
  // evaluations (the audit's "断言该簇覆盖的页面属性在触发后确实重求值，
  // 或直接固化为 QmlSmokeTests 断言" — the固化 option).
  void s1ClusterNotifyContract();
  void s1TransformClusterReevaluation();
  void cloneKeepsTransformChannelInSync();
  void s1PlateClusterReevaluation();
  void s1SelectionClusterReevaluation();
  void s1TopologyClusterReevaluation();
  void s1BusyPaintClusterReevaluation();
  // ── S7 (audit ④): string-lock downgrade destination. The mock-disclosure
  // copy locks in QmlUiAuditTests::mockSurfacesCarryUserVisibleDisclosure
  // migrate here: instantiate each registry-Mock page surface and assert its
  // runtime text tree carries the 演示 disclosure token family — a
  // property-level behavior assertion that survives rewording within the
  // family (演示模式/演示数据) and any source reformatting.
  void s7MockSurfacesCarryDisclosureToken();
  void s7MockSurfacesCarryDisclosureToken_data();
  // ── X2 (audit ④): component-discipline behavior net. Two layers:
  // (a) the CxNumericEdit min/max error contract (invalid input shows the
  // error state and does NOT commit — the anti-"silent clamp" lock), and
  // (b, added with the page migration batches) per-page Cx* instance floors:
  // the hand-drawn Rectangle+MouseArea pseudo-controls migrated to the Cx*
  // system surface as CxButton / CxSwitch / CxIconButton instances on the
  // object tree, so a regression back to page-private controls drops the
  // counts and goes red. This is the per-site destination
  // QmlUiAuditTests::v53PseudoButtonSwept deferred to the X2 rework
  // ("per-panel behavior form needs stable panel ids").
  void x2NumericEditErrorStateContract();
  void x2PagesCarryCxComponentDiscipline();
  void x2PagesCarryCxComponentDiscipline_data();
  // Phase D: Plater owns ONE shared RhiViewport across Prepare/Preview/Assemble
  // and every GLViewport binding resolves against RhiViewport's metaobject.
  void platerSharesSingleRhiViewportAcrossAllModes();
  // Per-extruder printable-range warning on the REAL PreparePage: the
  // viewport warning banner must appear on filament assignment, clear on
  // reassignment, and clear on move (pin GLCanvas3D.cpp:3758 chain).
  void preparePageExtruderWarningBannerLifecycle();
  // Phase F: pure native QtQuick ChatSidebar instantiates cleanly with zero
  // QtWebEngine/QtWebChannel dependencies and zero QML warnings.
  void chatSidebarInstantiatesWithoutWebEngine();
  // Settings-lifecycle fix (2026-12 user report "全打开就不能关了/不能再打开"):
  // all three preset settings windows open simultaneously through the real
  // BackendContext::forwardSettingsRequest dispatch, close clean and dirty
  // across repeated cycles, never leak the shared beginUnsavedDialog gate,
  // and always reopen afterwards.
  void settingsDialogsLifecycleOpenCloseReopen();
  // feature/monitor-embedded-webui (AJ): the MonitorPage WebUI 控制台 tab —
  // instantiates cleanly with zero QML warnings, the QtWebEngine view stays
  // lazy (Loader inactive, no Chromium) until the tab is selected with a
  // valid http(s):// URL, and the page's scheme gate rejects every
  // non-http(s) URL.
  void monitorWebUiConsole();
  void cleanup();
  void cleanupTestCase();

private:
  QObject *backendProperty(const char *name) const;
  void verifyNoQmlWarnings();
  // Scoped variant for a single test body: fails if any QML message arrived
  // after `before` (the m_qmlMessages size snapshotted at test start), so the
  // blame lands on that test instead of the global cleanup drain. Drains the
  // new messages so cleanup() cannot double-report them.
  void failOnUnexpectedQmlMessages(qsizetype before, const char *context);

  // BackendContext + engine are intentionally leaked (see file header);
  // backend_ is the engine-created OWzx module singleton (S8). tempDir_ keeps
  // the QSettings isolation alive for the whole run (see initTestCase).
  BackendContext *backend_ = nullptr;
  std::unique_ptr<QTemporaryDir> tempDir_;
  QQmlApplicationEngine *engine_ = nullptr;
  QStringList m_qmlMessages;
};

void QmlSmokeTests::initTestCase()
{
  // Q13 convention (AppToolTests:127): install the app's fail-fast crash
  // handler so any crash in this suite leaves build/crash_dumps/ evidence
  // instead of a silent nonzero exit.
#ifdef Q_OS_WIN
  CrashHandlerWin::install(QCoreApplication::applicationDirPath() +
                           QStringLiteral("/crash_dumps"));
#endif

  // Mirror the runtime type registrations main_qml.cpp performs into the OWzx
  // QML module (S8: the former OWzxGL / OWzx.Models URIs are retired).
  // GLViewport is registered as RhiViewport unconditionally instead of
  // replaying selectRhiBackendFromEnvironment(): this suite never renders a
  // frame, so the render-path difference between RhiViewport/SoftwareViewport
  // is not under test, and the unconditional registration keeps the suite
  // independent of GPU probe availability. The app's selector remains the
  // authority in main_qml.cpp.
  qmlRegisterType<RhiViewport>("OWzx", 1, 0, "GLViewport");
  qmlRegisterType<ConfigOptionFilterProxy>("OWzx", 1, 0,
                                           "ConfigOptionFilterProxy");

  // Same bundled-font setup as main_qml.cpp:463-476 so QML text items resolve
  // the same family (missing fonts there silently fall back to YaHei).
  QFontDatabase::addApplicationFont(
      QStringLiteral(":/qml/assets/fonts/HarmonyOS_Sans_SC_Regular.ttf"));
  QFontDatabase::addApplicationFont(
      QStringLiteral(":/qml/assets/fonts/HarmonyOS_Sans_SC_Bold.ttf"));

  // S8 registry isolation: `appSettings` (UiSettingsStore) is now an
  // engine-created module singleton backed by QSettings("OWzx","UI") — the
  // developer's real HKCU store. Redirect QSettings to a temp INI BEFORE the
  // engine (and thus the singleton) exists, so a smoke run can never persist
  // a ui/theme or ui/scaleFactor change into the host registry. (Replaces the
  // old TestUiSettingsStore stand-in, which existed only because the class
  // was cpp-local and un-linkable — it lives in the module now.)
  tempDir_ = std::make_unique<QTemporaryDir>();
  QVERIFY(installIsolatedTestProfile(*tempDir_));

  engine_ = new QQmlApplicationEngine;
  connect(engine_, &QQmlEngine::warnings, this,
          [this](const QList<QQmlError> &warnings)
          {
            for (const QQmlError &error : warnings)
              m_qmlMessages.append(error.toString());
          });

  // A Windows install has no build/OWzx module directory. Keep the Qt
  // imports but require OWzx itself to load from the linked resources.
  auto roots = engine_->importPathList();
  roots.removeIf([](const QString &root) {
    return !root.startsWith("qrc:") && QFileInfo::exists(root + "/OWzx/qmldir");
  });
  engine_->setImportPathList(roots);
  QVERIFY(QFileInfo::exists(":/qml/OWzx/qmldir"));

  OWzx::registerQmlModule(*engine_);

  // S8: `Backend` is the OWzx module's QML_SINGLETON — the engine creates the
  // one shared instance on first access; fetch it BEFORE engine->load like
  // main_qml.cpp does. Phase 241 (PAGE-04) parity: the app applies the
  // persisted startup-page preference before load. startupSkipFirstRun /
  // debugOverlayVisible are BackendContext Q_PROPERTYs now; a fresh
  // BackendContext defaults (false/false) match the app's non-debug,
  // first-run-path values.
  backend_ = engine_->singletonInstance<BackendContext *>("OWzx", "Backend");
  QVERIFY2(backend_ != nullptr,
           "OWzx module must expose the Backend singleton (BackendContext)");
  backend_->applyStartupPagePreference();

  // CAM-03 parity: register the camera image provider so any
  // image://camera/live request resolves exactly like the app
  // (main_qml.cpp:630-632). MonitorPage gates the request on
  // cameraStreamStatus===3 so it never fires without a connected machine,
  // but the provider is registered defensively all the same.
  engine_->addImageProvider(QStringLiteral("camera"),
                            new CameraImageProvider(backend_->cameraService()));
  auto *editor = qobject_cast<EditorViewModel *>(backend_->editorViewModel());
  QVERIFY(editor);
  engine_->addImageProvider(QStringLiteral("texturethumb"), new TextureThumbnailProvider(editor));
  verifyNoQmlWarnings();
}

QObject *QmlSmokeTests::backendProperty(const char *name) const
{
  return backend_->property(name).value<QObject *>();
}

void QmlSmokeTests::contextPropertiesReadable()
{
  // The module singletons main.qml and the pages consume unguarded at load
  // (main.qml:928-1046, PreferencesPage `backend:` alias) must resolve through
  // the OWzx module registration (S8: former context properties).
  QVERIFY(engine_->singletonInstance<QObject *>("OWzx", "Backend") == backend_);
  QVERIFY(engine_->singletonInstance<QObject *>("OWzx", "AppSettings")
          != nullptr);
  QCOMPARE(backend_->property("startupSkipFirstRun").typeId(), QMetaType::Bool);
  QCOMPARE(backend_->property("debugOverlayVisible").typeId(), QMetaType::Bool);

  // Every view model a page binds as a required property must be non-null
  // (property list: BackendContext.h:94-102).
  const char *vmProperties[] = {
      "editorViewModel",   "previewViewModel", "monitorViewModel",
      "configViewModel",   "homeViewModel",    "settingsViewModel",
      "projectViewModel",  "calibrationViewModel",
      "multiMachineViewModel",
  };
  for (const char *name : vmProperties)
  {
    QVERIFY2(backendProperty(name) != nullptr,
             qPrintable(QStringLiteral("backend.%1 must be non-null").arg(name)));
  }

  // StackLayout slot contract: 9 slots, page indices enum 0..8
  // (main.qml:20, ARCH-01; slot 7 is the structural placeholder).
  QCOMPARE(backend_->property("tpHome").toInt(), 0);
  QCOMPARE(backend_->property("tpPreferences").toInt(), 8);
  const int currentPage = backend_->property("currentPage").toInt();
  QVERIFY2(currentPage >= 0 && currentPage <= 8,
           qPrintable(QStringLiteral("currentPage %1 outside 0..8").arg(currentPage)));
}

void QmlSmokeTests::verifyNoQmlWarnings()
{
  if (m_qmlMessages.isEmpty())
    return;
  QStringList messages;
  messages.swap(m_qmlMessages);
  QFAIL(qPrintable(messages.join(QLatin1Char('\n'))));
}

void QmlSmokeTests::failOnUnexpectedQmlMessages(qsizetype before,
                                                const char *context)
{
  if (m_qmlMessages.size() <= before)
    return;
  QStringList messages = m_qmlMessages.mid(before);
  m_qmlMessages.resize(before);
  QFAIL(qPrintable(QStringLiteral("%1: unexpected QML messages:\n%2")
                       .arg(QLatin1String(context),
                            messages.join(QLatin1Char('\n')))));
}

void QmlSmokeTests::cleanup()
{
  // Check every data row after its local QML objects have been destroyed.
  // Keep messages until this check, including any emitted between tests.
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  verifyNoQmlWarnings();
}

void QmlSmokeTests::cleanupTestCase()
{
  // Catch late warnings after the final row, including deferred destruction.
  cleanup();
}

void QmlSmokeTests::mainQmlLoads()
{
  // Phase 5 (2026-10-23): load the root exactly like the app does
  // (loadFromModule) so the smoke gate covers the production module route.
  engine_->loadFromModule(QStringLiteral("OWzx"), QStringLiteral("Main"));

  QVERIFY2(!engine_->rootObjects().isEmpty(),
           "main.qml must produce a root object (see captured QML messages)");
  auto *rootWindow = qobject_cast<QQuickWindow *>(engine_->rootObjects().value(0));
  QVERIFY2(rootWindow, "main.qml root must be a QQuickWindow (ApplicationWindow)");
  QVERIFY(rootWindow->title().contains(QStringLiteral("Untitled")));

  // The window is visible:true + Maximized in QML; under the minimal QPA
  // plugin that never maps a native window and never exposes → never renders.
  QVERIFY(rootWindow->isVisible());

  // Let deferred/async work (Component.onCompleted chains, Loader callbacks,
  // image async requests) surface any late QML messages before asserting.
  QTest::qWait(250);
}

void QmlSmokeTests::pagesInstantiate_data()
{
  QTest::addColumn<QString>("qmlPath");
  QTest::addColumn<QVariantMap>("initialProps");

  auto vm = [this](const char *prop) {
    QObject *value = backendProperty(prop);
    return QVariant::fromValue(value);
  };

  // Same required-property bindings main.qml:928-1046 (and Plater.qml:33-39,
  // which fans out to PreparePage/PreviewPage/AssemblePage) pass at runtime.
  QTest::newRow("HomePage")
      << "qrc:/qml/OWzx/pages/HomePage.qml"
      << QVariantMap{{"homeVm", vm("homeViewModel")}};
  QTest::newRow("PreparePage")
      << "qrc:/qml/OWzx/pages/PreparePage.qml"
      << QVariantMap{{"editorVm", vm("editorViewModel")},
                     {"configVm", vm("configViewModel")}};
  QTest::newRow("PreviewPage")
      << "qrc:/qml/OWzx/pages/PreviewPage.qml"
      << QVariantMap{{"previewVm", vm("previewViewModel")},
                     {"editorVm", vm("editorViewModel")},
                     {"configVm", vm("configViewModel")}};
  QTest::newRow("AssemblePage")
      << "qrc:/qml/OWzx/pages/AssemblePage.qml"
      << QVariantMap{{"editorVm", vm("editorViewModel")}};
  QTest::newRow("Plater")
      << "qrc:/qml/OWzx/pages/Plater.qml"
      << QVariantMap{{"editorVm", vm("editorViewModel")},
                     {"previewVm", vm("previewViewModel")},
                     {"configVm", vm("configViewModel")},
                     {"viewMode", backend_->property("currentViewMode")}};
  QTest::newRow("MonitorPage")
      << "qrc:/qml/OWzx/pages/MonitorPage.qml"
      << QVariantMap{{"monitorVm", vm("monitorViewModel")}};
  QTest::newRow("MultiMachinePage")
      << "qrc:/qml/OWzx/pages/MultiMachinePage.qml"
      << QVariantMap{{"multiMachineVm", vm("multiMachineViewModel")}};
  QTest::newRow("ProjectPage")
      << "qrc:/qml/OWzx/pages/ProjectPage.qml"
      << QVariantMap{{"projectVm", vm("projectViewModel")},
                     {"editorVm", vm("editorViewModel")}};
  QTest::newRow("CalibrationPage")
      << "qrc:/qml/OWzx/pages/CalibrationPage.qml"
      << QVariantMap{{"calibrationVm", vm("calibrationViewModel")}};
  QTest::newRow("PreferencesDialog")
      << "qrc:/qml/OWzx/dialogs/PreferencesDialog.qml"
      << QVariantMap{{"settingsVm", vm("settingsViewModel")}};
}

void QmlSmokeTests::pagesInstantiate()
{
  QFETCH(QString, qmlPath);
  QFETCH(QVariantMap, initialProps);

  QQmlComponent component(engine_, QUrl(qmlPath));
  QVERIFY2(!component.isError(),
           qPrintable(QStringLiteral("%1 failed to compile: %2")
                          .arg(qmlPath, component.errorString())));

  // createWithInitialProperties is what makes the pages' `required property`
  // declarations a feature here: a page whose required property is not in the
  // map fails creation with an explicit error, so a future page that adds a
  // required property without wiring it in main.qml turns this row red.
  std::unique_ptr<QObject> page(
      component.createWithInitialProperties(initialProps));
  QVERIFY2(page, qPrintable(QStringLiteral("%1 failed to instantiate: %2")
                                .arg(qmlPath, component.errorString())));

  // Give onCompleted handlers / async bindings a beat to surface messages.
  QTest::qWait(50);
}

// ── S7 (audit ④): mock-disclosure behavior net ────────────────────────────
// Destination of the R-P1.E / S5 mock-disclosure copy locks
// (QmlUiAuditTests::mockSurfacesCarryUserVisibleDisclosure). Same pages and
// the same initial required properties as pagesInstantiate_data; the
// contract is asserted on the instantiated object tree instead of the
// source file.

void QmlSmokeTests::s7MockSurfacesCarryDisclosureToken_data()
{
  QTest::addColumn<QString>("qmlPath");
  QTest::addColumn<QVariantMap>("initialProps");

  auto vm = [this](const char *prop) {
    QObject *value = backendProperty(prop);
    return QVariant::fromValue(value);
  };

  QTest::newRow("HomePage")
      << "qrc:/qml/OWzx/pages/HomePage.qml"
      << QVariantMap{{"homeVm", vm("homeViewModel")}};
  QTest::newRow("MonitorPage")
      << "qrc:/qml/OWzx/pages/MonitorPage.qml"
      << QVariantMap{{"monitorVm", vm("monitorViewModel")}};
  QTest::newRow("MultiMachinePage")
      << "qrc:/qml/OWzx/pages/MultiMachinePage.qml"
      << QVariantMap{{"multiMachineVm", vm("multiMachineViewModel")}};
}

void QmlSmokeTests::s7MockSurfacesCarryDisclosureToken()
{
  QFETCH(QString, qmlPath);
  QFETCH(QVariantMap, initialProps);

  QQmlComponent component(engine_, QUrl(qmlPath));
  QVERIFY2(!component.isError(),
           qPrintable(QStringLiteral("%1 failed to compile: %2")
                          .arg(qmlPath, component.errorString())));

  std::unique_ptr<QObject> page(
      component.createWithInitialProperties(initialProps));
  QVERIFY2(page, qPrintable(QStringLiteral("%1 failed to instantiate: %2")
                                .arg(qmlPath, component.errorString())));

  QStringList texts;
  collectTextProperties(page.get(), texts);

  // R-P1.E + S5 behavior: every registry-Mock page discloses its demo data
  // in user-visible copy. Token = the 演示 disclosure family (演示模式 /
  // 演示数据), so rewording inside the family needs no test edit; losing the
  // disclosure entirely (or deferring it behind an un-instantiated branch)
  // goes red.
  int disclosureHits = 0;
  for (const QString &text : texts)
  {
    if (text.contains(QStringLiteral("演示")))
      ++disclosureHits;
  }
  QVERIFY2(disclosureHits > 0,
           qPrintable(QStringLiteral("%1 carries %2 text items but none discloses"
                                    " the local mock (演示 token family) — R-P1.E/S5"
                                    " requires user-visible demo-data disclosure")
                          .arg(qmlPath)
                          .arg(texts.size())));
}

// ── X2 (audit ④): component-discipline behavior net ───────────────────────

void QmlSmokeTests::x2NumericEditErrorStateContract()
{
  QQmlComponent component(
      engine_, QUrl(QStringLiteral("qrc:/qml/OWzx/controls/CxNumericEdit.qml")));
  QVERIFY2(!component.isError(),
           qPrintable(QStringLiteral("CxNumericEdit failed to compile: %1")
                          .arg(component.errorString())));
  std::unique_ptr<QObject> edit(component.create());
  QVERIFY2(edit, qPrintable(QStringLiteral("CxNumericEdit failed to create: %1")
                                .arg(component.errorString())));

  auto *input = edit->findChild<QObject *>(QStringLiteral("numericEditInput"));
  QVERIFY(input);
  QCOMPARE(input->property("horizontalAlignment").toInt(), int(Qt::AlignRight));
  QVERIFY(edit->setProperty("suffix", QStringLiteral("mm")));
  QVERIFY(edit->setProperty("valueAlignment", int(Qt::AlignLeft)));
  QCOMPARE(input->property("horizontalAlignment").toInt(), int(Qt::AlignLeft));

  QSignalSpy commitSpy(edit.get(), SIGNAL(commit(QString)));
  QVERIFY(commitSpy.isValid());

  // Bounded field: [0, 10].
  edit->setProperty("minimumValue", 0.0);
  edit->setProperty("maximumValue", 10.0);

  // 1. Out-of-range entry: visible error, text kept, NO commit (the
  //    anti-"silent clamp" contract — the former path committed anything and
  //    let the caller clamp it back invisibly).
  edit->setProperty("text", QStringLiteral("15"));
  QVERIFY(QMetaObject::invokeMethod(input, "editingFinished"));
  QCOMPARE(edit->property("error").toBool(), true);
  QVERIFY(!edit->property("errorText").toString().isEmpty());
  QCOMPARE(input->property("text").toString(), QStringLiteral("15"));
  QVERIFY(edit->setProperty("valueAlignment", int(Qt::AlignRight)));
  QCOMPARE(input->property("horizontalAlignment").toInt(), int(Qt::AlignRight));
  QVERIFY(edit->property("error").toBool());
  QCOMPARE(commitSpy.count(), 0);

  // Editing clears the error before focus loss commits the new value.
  edit->setProperty("text", QStringLiteral("5"));
  QVERIFY(QMetaObject::invokeMethod(input, "textEdited"));
  QVERIFY(!edit->property("error").toBool());
  QVERIFY(edit->property("errorText").toString().isEmpty());
  QCOMPARE(commitSpy.count(), 0);
  QVERIFY(QMetaObject::invokeMethod(input, "editingFinished"));
  QCOMPARE(edit->property("error").toBool(), false);
  QCOMPARE(commitSpy.count(), 1);
  QCOMPARE(commitSpy.at(0).at(0).toString(), QStringLiteral("5"));

  // 4. Non-numeric entry (empty) is an error too, not a silent commit.
  edit->setProperty("text", QStringLiteral(""));
  QVERIFY(QMetaObject::invokeMethod(edit.get(), "tryCommit"));
  QCOMPARE(edit->property("error").toBool(), true);
  QCOMPARE(commitSpy.count(), 1);

  // 5. Unbounded field (the OptionRow configuration today) keeps the
  //    pre-X2 back-compat behavior: every parseable value commits.
  std::unique_ptr<QObject> unbounded(component.create());
  QVERIFY(unbounded);
  QSignalSpy unboundedSpy(unbounded.get(), SIGNAL(commit(QString)));
  unbounded->setProperty("text", QStringLiteral("1e9"));
  QVERIFY(QMetaObject::invokeMethod(unbounded.get(), "tryCommit"));
  QCOMPARE(unbounded->property("error").toBool(), false);
  QCOMPARE(unboundedSpy.count(), 1);
}

namespace {

// Depth-first count of live instances whose metaobject class name starts
// with `prefix` (QML singletons instantiate as <Type>_QMLTYPE_<n> or
// <Type>_QML_<_n>). This is the runtime per-site presence counter: a control
// migrated to the Cx* system appears here; a regression to a page-private
// Rectangle+MouseArea control does not.
int countInstancesByClassPrefix(QObject *object, const char *prefix)
{
  if (!object)
    return 0;
  int count = QString::fromLatin1(object->metaObject()->className())
                  .startsWith(QLatin1String(prefix))
                  ? 1
                  : 0;
  const QList<QObject *> children = object->children();
  for (QObject *child : children)
    count += countInstancesByClassPrefix(child, prefix);
  return count;
}

} // namespace

void QmlSmokeTests::x2PagesCarryCxComponentDiscipline_data()
{
  QTest::addColumn<QString>("qmlPath");
  QTest::addColumn<QVariantMap>("initialProps");
  QTest::addColumn<int>("minCxButtons");
  QTest::addColumn<int>("minCxSwitches");
  QTest::addColumn<int>("minCxIconButtons");

  auto vm = [this](const char *prop) {
    QObject *value = backendProperty(prop);
    return QVariant::fromValue(value);
  };

  // X2 migrates the ~29 PreparePage and ~21 MonitorPage hand-drawn
  // pseudo-controls onto CxButton/CxSwitch/CxIconButton in batches; each
  // migration batch raises these floors to the post-migration live counts
  // (minus a safety margin). The floors catch a wholesale revert to
  // page-private controls, not exact layout quantities.
  QTest::newRow("PreparePage")
      << "qrc:/qml/OWzx/pages/PreparePage.qml"
      << QVariantMap{{"editorVm", vm("editorViewModel")},
                     {"configVm", vm("configViewModel")}}
      << 30 << 0 << 2;
  QTest::newRow("MonitorPage")
      << "qrc:/qml/OWzx/pages/MonitorPage.qml"
      << QVariantMap{{"monitorVm", vm("monitorViewModel")}}
      << 14 << 4 << 4;
}

void QmlSmokeTests::x2PagesCarryCxComponentDiscipline()
{
  QFETCH(QString, qmlPath);
  QFETCH(QVariantMap, initialProps);
  QFETCH(int, minCxButtons);
  QFETCH(int, minCxSwitches);
  QFETCH(int, minCxIconButtons);

  QQmlComponent component(engine_, QUrl(qmlPath));
  QVERIFY2(!component.isError(),
           qPrintable(QStringLiteral("%1 failed to compile: %2")
                          .arg(qmlPath, component.errorString())));
  std::unique_ptr<QObject> page(
      component.createWithInitialProperties(initialProps));
  QVERIFY2(page, qPrintable(QStringLiteral("%1 failed to instantiate: %2")
                                .arg(qmlPath, component.errorString())));

  const int buttons = countInstancesByClassPrefix(page.get(), "CxButton");
  const int switches = countInstancesByClassPrefix(page.get(), "CxSwitch");
  const int iconButtons = countInstancesByClassPrefix(page.get(), "CxIconButton");
  QVERIFY2(buttons >= minCxButtons,
           qPrintable(QStringLiteral("%1 carries %2 CxButton instances (floor %3)"
                                    " — X2 migrated the hand-drawn pseudo-buttons"
                                    " onto the Cx* system; a drop means a page-"
                                    "private control regression")
                          .arg(qmlPath)
                          .arg(buttons)
                          .arg(minCxButtons)));
  QVERIFY2(switches >= minCxSwitches,
           qPrintable(QStringLiteral("%1 carries %2 CxSwitch instances (floor %3)")
                          .arg(qmlPath)
                          .arg(switches)
                          .arg(minCxSwitches)));
  QVERIFY2(iconButtons >= minCxIconButtons,
           qPrintable(QStringLiteral("%1 carries %2 CxIconButton instances"
                                    " (floor %3)")
                          .arg(qmlPath)
                          .arg(iconButtons)
                          .arg(minCxIconButtons)));
}

// ── S1 (audit ④): cluster NOTIFY migration checks ─────────────────────────

namespace {

struct S1NotifyExpectation
{
  const char *property;
  const char *notifySignal;
};

// The properties re-pointed onto the S1 semantic clusters so far. One row per
// migrated property: the test asserts the NOTIFY signal name through the
// metaobject, which is the exact contract QML binding re-evaluation depends
// on (a binding re-evaluates when ITS property's NOTIFY fires). The umbrella
// (stateChanged) stays as the transition carrier for unmigrated families.
const S1NotifyExpectation kS1NotifyExpectations[] = {
    // Commit 1 — transform cluster: everything that moves per drag frame.
    {"objectPosX", "transformChanged"},
    {"objectPosY", "transformChanged"},
    {"objectPosZ", "transformChanged"},
    {"objectRotX", "transformChanged"},
    {"objectRotY", "transformChanged"},
    {"objectRotZ", "transformChanged"},
    {"objectScaleX", "transformChanged"},
    {"objectScaleY", "transformChanged"},
    {"objectScaleZ", "transformChanged"},
    {"uniformScale", "transformChanged"},
    {"explosionRatio", "transformChanged"},
    {"meshBatchInstanceTransforms", "transformChanged"},
    {"measureDimensions", "transformChanged"},
    {"selectedHintLocalRotation", "transformChanged"},
    // Commit 2 — plate cluster: plate-scoped list/count/index + the
    // property-ized probes (the audit's 板级探针属性化).
    {"plateCount", "plateChanged"},
    {"canAddPlate", "plateChanged"},
    {"activePlateObjectIndices", "plateChanged"},
    {"currentPlateBedType", "plateChanged"},
    {"currentPlateIndex", "currentPlateIndexChanged"},
    {"plateIconStates", "plateChanged"},
    {"currentPlateThumbnailBase64", "plateChanged"},
    // Commit 3 — selection cluster: the selected set, the context probes,
    // and the selection-derived gates.
    {"hasSelection", "selectionChanged"},
    {"hasSelectedVolume", "selectionChanged"},
    {"selectedVolumeCount", "selectionChanged"},
    {"selectedVolumeIndex", "selectionChanged"},
    {"selectedObjectIndex", "selectionChanged"},
    {"selectedSourceObjectIndex", "selectionChanged"},
    {"selectedSourceObjectIndices", "selectionChanged"},
    {"selectedObjectCount", "selectionChanged"},
    {"canOpenSelectionSettings", "selectionChanged"},
    {"canRenameSelectedObject", "selectionChanged"},
    {"canDuplicateSelectedObjects", "selectionChanged"},
    {"canDeleteSelection", "selectionChanged"},
    {"canSetSelectionPrintable", "selectionChanged"},
    {"canTransformSelection", "selectionChanged"},
    {"selectedObjectInfoText", "selectedObjectInfoTextChanged"},
    {"selectedObjectTriangles", "selectionChanged"},
    {"selectedObjectOpenEdges", "selectionChanged"},
    {"selectedObjectRepairedErrors", "selectionChanged"},
    {"selectedObjectIsManifold", "selectionChanged"},
    {"hasObjectManipSelection", "selectionChanged"},
    {"showAllObjects", "selectionChanged"},
    {"objectOrganizeMode", "selectionChanged"},
    {"showLabels", "selectionChanged"},
    {"measureSelectionMode", "selectionChanged"},
    {"settingsTargetType", "selectionChanged"},
    {"settingsTargetName", "selectionChanged"},
    {"settingsTargetObjectIndex", "selectionChanged"},
    {"settingsTargetVolumeIndex", "selectionChanged"},
    {"contextMenuFamily", "selectionChanged"},
    {"contextSourceObjectIndex", "selectionChanged"},
    {"contextVolumeIndex", "selectionChanged"},
    {"contextInstanceIndex", "selectionChanged"},
    {"contextPlateIndex", "selectionChanged"},
    // Commit 4 — scene topology cluster: the batch tables,
    // the object/plate counts and the fit hint (mesh geometry rides SceneRenderStore).
    {"modelCount", "sceneTopologyChanged"},
    {"objectCount", "sceneTopologyChanged"},
    {"meshBatchSourceObjectIndices", "sceneTopologyChanged"},
    {"meshBatchVolumeIndices", "sceneTopologyChanged"},
    {"meshBatchInstanceIndices", "sceneTopologyChanged"},
    {"meshBatchExtruderIds", "sceneTopologyChanged"},
    {"meshBatchPrintableFlags", "sceneTopologyChanged"},
    {"meshBatchVolumeTypes", "sceneTopologyChanged"},
    {"fitHint", "sceneTopologyChanged"},
    {"canArrangeObjects", "sceneTopologyChanged"},
    {"pendingObjColors", "pendingObjColorsChanged"},
    {"pendingObjObjectIndex", "pendingObjColorsChanged"},
    {"objColorChoices", "pendingObjColorsChanged"},
    {"objColorMapping", "objColorMappingChanged"},
    // modelSizeText derives from measureDimensions -- it moves on scale
    // drags, so it rides the transform cluster (topology fan-out includes
    // transformChanged; the reverse does not hold).
    {"modelSizeText", "transformChanged"},
    // Commit 5 — busy cluster: the U4 synchronous flags.
    {"importing", "busyStateChanged"},
    {"arranging", "busyStateChanged"},
    {"exporting", "busyStateChanged"},
    {"loading", "busyStateChanged"},
    {"loadProgress", "loadProgressChanged"},
    {"loadStage", "loadStageChanged"},
    {"arrangeProgress", "arrangeProgressChanged"},
    // Commit 5 — paint/flatten cluster: brush config, MMU pick, flatten
    // probes (the pre-existing paintDataChanged carrier).
    {"activePaintKind", "paintDataChanged"},
    {"supportEnable", "paintDataChanged"},
    {"supportType", "paintDataChanged"},
    {"supportPaintTool", "paintDataChanged"},
    {"supportPaintToolType", "paintDataChanged"},
    {"supportPaintCursorType", "paintDataChanged"},
    {"supportPaintCursorRadius", "paintDataChanged"},
    {"supportPaintAngleThreshold", "paintDataChanged"},
    {"supportPaintSmartFillAngle", "paintDataChanged"},
    {"supportPaintGapArea", "paintDataChanged"},
    {"supportPaintOnOverhangsOnly", "paintDataChanged"},
    {"supportPaintOverhangAngle", "paintDataChanged"},
    {"seamPaintTool", "paintDataChanged"},
    {"seamPaintCursorRadius", "paintDataChanged"},
    {"seamPaintOnOverhangsOnly", "paintDataChanged"},
    {"mmuPaintTool", "paintDataChanged"},
    {"mmuBucketEdgeDetection", "paintDataChanged"},
    {"mmuSelectedExtruder", "paintDataChanged"},
    {"paintHeightRange", "paintDataChanged"},
    {"paintClippingPosition", "paintClippingPositionChanged"},
    {"paintLockAxis", "paintDataChanged"},
    {"flattenHoverData", "flattenHoverChanged"},
    {"measureFeatureCount", "measureReadoutChanged"},
    {"flattenFaceCount", "paintDataChanged"},
    {"faceDetectorAngle", "paintDataChanged"},
    {"faceDetectorResultCount", "paintDataChanged"},
    {"assemblyMeasureGizmoActive", "assemblyMeasureGizmoActiveChanged"},
    {"assemblyMeasureDistanceText", "measureReadoutChanged"},
    {"assemblyMeasureDistanceXyz", "measureReadoutChanged"},
    {"assemblyMeasureAngleText", "measureReadoutChanged"},
    {"assemblyMeasurePlaneText", "measureReadoutChanged"},
};

} // namespace

void QmlSmokeTests::s1ClusterNotifyContract()
{
  QObject *vm = backendProperty("editorViewModel");
  QVERIFY2(vm != nullptr, "editorViewModel must be non-null");
  const QMetaObject *mo = vm->metaObject();

  // Heavy paint geometry and assembly transforms stay in the C++ store.
  for (const auto *name : {"paintOverlayData", "assembleOffsets", "assembleRotations", "assembleScales"})
    QCOMPARE(mo->indexOfProperty(name), -1);

  for (const S1NotifyExpectation &expectation : kS1NotifyExpectations)
  {
    const int propIndex = mo->indexOfProperty(expectation.property);
    QVERIFY2(propIndex >= 0,
             qPrintable(QStringLiteral("property %1 must exist")
                            .arg(expectation.property)));
    const QMetaProperty prop = mo->property(propIndex);
    QVERIFY2(prop.hasNotifySignal(),
             qPrintable(QStringLiteral("property %1 must have a NOTIFY signal")
                            .arg(expectation.property)));
    const QString actual = prop.notifySignal().name();
    QVERIFY2(actual == QString::fromLatin1(expectation.notifySignal),
             qPrintable(QStringLiteral("property %1 NOTIFY drifted: expected %2, got %3")
                            .arg(expectation.property, expectation.notifySignal, actual)));
  }
}

// Regression (R2 feature pass): Ctrl+K / paste re-produce the mesh blob and the
// per-batch tables AFTER ProjectService::projectChanged already fanned the S1
// clusters, so the last sceneTopologyChanged / transformChanged the QML-bound
// batch tables and meshBatchInstanceTransforms saw still paired with the
// previous (1-batch) blob and the viewport drew nothing. The final emission of
// each cluster of a topology edit must observe tables index-aligned with the
// new blob.
void QmlSmokeTests::cloneKeepsTransformChannelInSync()
{
  auto *vm = qobject_cast<EditorViewModel *>(backendProperty("editorViewModel"));
  QVERIFY2(vm != nullptr, "editorViewModel must be an EditorViewModel");
  QVERIFY(vm->addPrimitiveToPlate(0)); // 0 = cube
  vm->selectObject(0);
  QCOMPARE(vm->property("hasSelection").toBool(), true);
  int lastTopoBatches = -1;
  int lastChannel = -1;
  int lastChannelBatches = -1;
  const QMetaObject::Connection topoConn =
      connect(vm, &EditorViewModel::sceneTopologyChanged, this, [&]() {
        lastTopoBatches = vm->meshBatchSourceObjectIndices().size();
      });
  const QMetaObject::Connection transformConn =
      connect(vm, &EditorViewModel::transformChanged, this, [&]() {
        lastChannel = vm->meshBatchInstanceTransforms().size();
        lastChannelBatches = vm->meshBatchSourceObjectIndices().size();
      });
  const int batchesBefore = vm->meshBatchSourceObjectIndices().size();
  vm->duplicateSelectedObjects();
  disconnect(topoConn);
  disconnect(transformConn);
  const int batchesAfter = vm->meshBatchSourceObjectIndices().size();
  QVERIFY(batchesAfter > batchesBefore);
  QCOMPARE(lastTopoBatches, batchesAfter);
  QCOMPARE(lastChannelBatches, batchesAfter);
  QCOMPARE(lastChannel, batchesAfter);
}
void QmlSmokeTests::s1TransformClusterReevaluation()
{
  auto *vm = qobject_cast<EditorViewModel *>(backendProperty("editorViewModel"));
  QVERIFY2(vm != nullptr, "editorViewModel must be an EditorViewModel");

  // Content on the plate so the transform setters have a selection target.
  QVERIFY(vm->addPrimitiveToPlate(0)); // 0 = cube
  vm->selectObject(0);
  QCOMPARE(vm->property("hasSelection").toBool(), true);

  QSignalSpy transformSpy(vm, &EditorViewModel::transformChanged);
  QSignalSpy umbrellaSpy(vm, &EditorViewModel::stateChanged);
  QVERIFY(transformSpy.isValid());
  QVERIFY(umbrellaSpy.isValid());

  // Inline QML mirrors the page bindings: one counter per tracked property.
  // Counters live in a var map (deep mutation does not re-trigger the
  // binding engine, unlike dedicated property writes which read as binding
  // loops). posX mirrors the ObjectManipulation readout (transform cluster);
  // status is an umbrella-carrier property (statusText) whose re-evaluation
  // must be MERGED AWAY during drag frames -- the S1 drag coalescing proof.
  QQmlComponent component(engine_);
  component.setData(QByteArrayLiteral(R"QML(
    import QtQuick
    Item {
        required property var editorVm
        property var counts: ({ posX: 0, channel: 0, status: 0 })
        readonly property real posX:
            { counts.posX++; return editorVm.objectPosX }
        readonly property int channelLen:
            { counts.channel++; return editorVm.meshBatchInstanceTransforms.length }
        readonly property string status:
            { counts.status++; return editorVm.statusText }
    }
    )QML"),
                       QUrl(QStringLiteral("qrc:/qml/OWzx/tests/S1InlineProbe.qml")));
  QVERIFY2(!component.isError(),
           qPrintable(QStringLiteral("inline probe failed to compile: %1")
                          .arg(component.errorString())));
  std::unique_ptr<QObject> probeHolder(
      component.createWithInitialProperties(
          QVariantMap{{"editorVm", QVariant::fromValue(vm)}}));
  QVERIFY2(probeHolder, qPrintable(component.errorString()));
  const auto evals = [&](const char *name) {
    return probeHolder->property("counts").toMap().value(QString::fromLatin1(name)).toInt();
  };

  const int posXEvalsBefore = evals("posX");
  const int statusEvalsBefore = evals("status");
  const int transformBefore = transformSpy.count();
  const int umbrellaBefore = umbrellaSpy.count();

  // 1) Drag frame merge: gizmo move frames emit the transform cluster ONLY
  //    (umbrella merged away), so the transform bindings re-evaluate while
  //    the whole-page carriers stay quiet.
  vm->beginGizmoMoveDrag();
  vm->applyGizmoMoveDelta(5.0f, 0.0f, 0.0f);
  vm->applyGizmoMoveDelta(3.0f, 1.0f, 0.0f);
  QVERIFY(transformSpy.count() - transformBefore >= 2);
  QCOMPARE(umbrellaSpy.count(), umbrellaBefore);
  QVERIFY(evals("posX") > posXEvalsBefore);
  QVERIFY(evals("channel") > 0); // S3 channel re-eval per frame
  QCOMPARE(evals("status"), statusEvalsBefore);

  // 2) Move end: the coalesced close re-emits the umbrella exactly for the
  //    whole-page consumers (file tree / status / persistence).
  vm->endGizmoMoveDrag();
  QVERIFY(umbrellaSpy.count() > umbrellaBefore);
  QVERIFY(transformSpy.count() > transformBefore);

  // 3) Discrete panel write (ObjectManipulation spinbox path): property write
  //    fans the transform cluster AND the umbrella.
  const int transformMid = transformSpy.count();
  const int umbrellaMid = umbrellaSpy.count();
  const int posXMid = evals("posX");
  QVERIFY(vm->setProperty("objectPosX", vm->property("objectPosX").toFloat() + 2.0f));
  QVERIFY(transformSpy.count() > transformMid);
  QVERIFY(umbrellaSpy.count() > umbrellaMid);
  QVERIFY(evals("posX") > posXMid);
  QVERIFY2(!component.isError(), "no late QML errors on the inline probe");
}

// S1 commit 2 — plate cluster re-evaluation: the property-ized probes must
// re-evaluate their bindings from the plateChanged emissions that replaced
// the deleted PreparePage compensation layers (Connections-onStateChanged
// full re-query + per-dialog dialog.closed refresh).
void QmlSmokeTests::s1PlateClusterReevaluation()
{
  auto *vm = qobject_cast<EditorViewModel *>(backendProperty("editorViewModel"));
  QVERIFY2(vm != nullptr, "editorViewModel must be an EditorViewModel");

  QQmlComponent component(engine_);
  component.setData(QByteArrayLiteral(R"QML(
    import QtQuick
    Item {
        required property var editorVm
        property var counts: ({ iconStates: 0, thumb: 0 })
        readonly property var iconStates:
            { counts.iconStates++; return editorVm.plateIconStates }
        readonly property string thumb:
            { counts.thumb++; return editorVm.currentPlateThumbnailBase64 }
    }
    )QML"),
                       QUrl(QStringLiteral("qrc:/qml/OWzx/tests/S1PlateProbe.qml")));
  QVERIFY2(!component.isError(),
           qPrintable(QStringLiteral("inline plate probe failed to compile: %1")
                          .arg(component.errorString())));
  std::unique_ptr<QObject> probeHolder(
      component.createWithInitialProperties(
          QVariantMap{{"editorVm", QVariant::fromValue(vm)}}));
  QVERIFY2(probeHolder, qPrintable(component.errorString()));
  const auto evals = [&](const char *name) {
    return probeHolder->property("counts").toMap().value(QString::fromLatin1(name)).toInt();
  };

  const int plate = vm->property("currentPlateIndex").toInt();
  QVariantList states = vm->property("plateIconStates").value<QVariantList>();
  QVERIFY(plate >= 0 && plate < states.size());
  const bool lockedBefore = states.at(plate).toMap().value(QStringLiteral("locked")).toBool();

  const int iconEvalsBefore = evals("iconStates");
  const int thumbEvalsBefore = evals("thumb");

  // Lock flip (the PlateIconLock GL route): one plateChanged emission must
  // re-evaluate the icon-states binding and flip the entry -- no manual
  // rebuild call, no dialog.closed hook.
  vm->togglePlateLocked(plate);
  states = vm->property("plateIconStates").value<QVariantList>();
  const bool lockedAfter = states.at(plate).toMap().value(QStringLiteral("locked")).toBool();
  QCOMPARE(lockedAfter, !lockedBefore);
  QVERIFY(evals("iconStates") > iconEvalsBefore);

  // Rename (the PlateIconNameEdit GL route): same single-emission contract.
  const QString oldName = states.at(plate).toMap().value(QStringLiteral("name")).toString();
  const QString newName = oldName + QStringLiteral("-S1");
  QVERIFY(vm->renamePlate(plate, newName));
  states = vm->property("plateIconStates").value<QVariantList>();
  QCOMPARE(states.at(plate).toMap().value(QStringLiteral("name")).toString(), newName);
  QVERIFY(evals("iconStates") > iconEvalsBefore + 1);

  // Thumbnail write path (the capture-delivery route): must refresh the
  // property-ized thumbnail binding via plateChanged. Payload is a real
  // 1x1 PNG -- the service validates the bytes.
  QVERIFY(vm->setPlateThumbnailFromBase64(
      plate,
      QStringLiteral("data:image/png;base64,"
                     "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mP8z8BQDwAEhQGAhKmMIQAAAABJRU5ErkJggg==")));
  QVERIFY(evals("thumb") > thumbEvalsBefore);

  // Restore the pre-test plate state (lock flag + name).
  vm->togglePlateLocked(plate);
  vm->renamePlate(plate, oldName);
  states = vm->property("plateIconStates").value<QVariantList>();
  QCOMPARE(states.at(plate).toMap().value(QStringLiteral("locked")).toBool(), lockedBefore);
  QCOMPARE(states.at(plate).toMap().value(QStringLiteral("name")).toString(), oldName);
  QVERIFY2(!component.isError(), "no late QML errors on the plate probe");
}

// S1 commit 3 — selection cluster re-evaluation: selection mutations must
// re-evaluate the panel readouts AND the transform readouts (the cluster
// fans transformChanged so the manipulation panel re-reads the new
// selection's transform).
void QmlSmokeTests::s1SelectionClusterReevaluation()
{
  auto *vm = qobject_cast<EditorViewModel *>(backendProperty("editorViewModel"));
  QVERIFY2(vm != nullptr, "editorViewModel must be an EditorViewModel");

  QVERIFY(vm->addPrimitiveToPlate(0)); // 0 = cube (a second primitive)
  vm->clearObjectSelection();
  QCOMPARE(vm->property("hasSelection").toBool(), false);

  QQmlComponent component(engine_);
  component.setData(QByteArrayLiteral(R"QML(
    import QtQuick
    Item {
        required property var editorVm
        property var counts: ({ hasSel: 0, selIdx: 0, posX: 0 })
        readonly property bool hasSel:
            { counts.hasSel++; return editorVm.hasSelection }
        readonly property int selIdx:
            { counts.selIdx++; return editorVm.selectedSourceObjectIndex }
        readonly property real posX:
            { counts.posX++; return editorVm.objectPosX }
    }
    )QML"),
                       QUrl(QStringLiteral("qrc:/qml/OWzx/tests/S1SelectionProbe.qml")));
  QVERIFY2(!component.isError(),
           qPrintable(QStringLiteral("inline selection probe failed: %1")
                          .arg(component.errorString())));
  std::unique_ptr<QObject> probeHolder(
      component.createWithInitialProperties(
          QVariantMap{{"editorVm", QVariant::fromValue(vm)}}));
  QVERIFY2(probeHolder, qPrintable(component.errorString()));
  const auto evals = [&](const char *name) {
    return probeHolder->property("counts").toMap().value(QString::fromLatin1(name)).toInt();
  };

  const int hasSelBefore = evals("hasSel");
  const int posXBefore = evals("posX");

  vm->selectObject(0);
  QCOMPARE(vm->property("hasSelection").toBool(), true);
  QVERIFY(evals("hasSel") > hasSelBefore);
  // The transform readout re-evaluates too -- the selection cluster fans
  // transformChanged (the manipulation panel must show the NEW selection).
  QVERIFY(evals("posX") > posXBefore);

  vm->clearObjectSelection();
  QCOMPARE(vm->property("hasSelection").toBool(), false);
  QVERIFY(evals("hasSel") > hasSelBefore + 1);
  QVERIFY2(!component.isError(), "no late QML errors on the selection probe");
}

// S1 commit 4 — scene topology cluster re-evaluation: object add/remove must
// re-evaluate the counts AND the mesh blob binding (the RhiViewport
// setMeshData feed), while a pure transform edit must NOT re-push the blob
// (the S1+S3 combined win -- meshData re-parses are topology-only).
void QmlSmokeTests::s1TopologyClusterReevaluation()
{
  auto *vm = qobject_cast<EditorViewModel *>(backendProperty("editorViewModel"));
  QVERIFY2(vm != nullptr, "editorViewModel must be an EditorViewModel");

  QQmlComponent component(engine_);
  component.setData(QByteArrayLiteral(R"QML(
    import QtQuick
    Item {
        required property var editorVm
        property var counts: ({ modelCount: 0, batchIdx: 0 })
        readonly property int modelCount:
            { counts.modelCount++; return editorVm.modelCount }
        readonly property int batchIdx:
            { counts.batchIdx++; return editorVm.meshBatchInstanceIndices.length }
    }
    )QML"),
                       QUrl(QStringLiteral("qrc:/qml/OWzx/tests/S1TopologyProbe.qml")));
  QVERIFY2(!component.isError(),
           qPrintable(QStringLiteral("inline topology probe failed: %1")
                          .arg(component.errorString())));
  std::unique_ptr<QObject> probeHolder(
      component.createWithInitialProperties(
          QVariantMap{{"editorVm", QVariant::fromValue(vm)}}));
  QVERIFY2(probeHolder, qPrintable(component.errorString()));
  const auto evals = [&](const char *name) {
    return probeHolder->property("counts").toMap().value(QString::fromLatin1(name)).toInt();
  };

  const int countBefore = vm->property("modelCount").toInt();
  const int batchEvalsBefore = evals("batchIdx");

  // Add: topology fan-out re-evaluates counts and the batch-table binding.
  QVERIFY(vm->addPrimitiveToPlate(0)); // 0 = cube
  const int countAfterAdd = vm->property("modelCount").toInt();
  QCOMPARE(countAfterAdd, countBefore + 1);
  QVERIFY(evals("batchIdx") > batchEvalsBefore);

  // Transform-only edit: during DRAG FRAMES the batch-table binding must NOT
  // re-evaluate -- the S1 drag merge emits transformChanged only (the relay
  // is signal-blocked), so the viewport's mesh-data channels stay quiet
  // mid-drag (the S1+S3 combined win; the discrete close re-evaluates once
  // through the relay fan-out, guarded viewport-side by content compares).
  vm->selectObject(countAfterAdd - 1);
  const int batchEvalsMid = evals("batchIdx");
  vm->beginGizmoMoveDrag();
  vm->applyGizmoMoveDelta(2.0f, 0.0f, 0.0f);
  vm->applyGizmoMoveDelta(1.0f, 1.0f, 0.0f);
  QVERIFY(evals("batchIdx") == batchEvalsMid);
  vm->endGizmoMoveDrag();

  // Remove: back to the pre-test count, batch binding re-evaluates.
  vm->deleteObject(countAfterAdd - 1);
  QCOMPARE(vm->property("modelCount").toInt(), countBefore);
  QVERIFY(evals("batchIdx") > batchEvalsMid);
  QVERIFY2(!component.isError(), "no late QML errors on the topology probe");
}

// S1 commit 5 — busy + paint clusters: the U4 busy flags fire through the
// SyncBusyScope pair (enter + exit), and the paint/flatten plane re-evaluates
// off the paintDataChanged carrier.
void QmlSmokeTests::s1BusyPaintClusterReevaluation()
{
  auto *vm = qobject_cast<EditorViewModel *>(backendProperty("editorViewModel"));
  QVERIFY2(vm != nullptr, "editorViewModel must be an EditorViewModel");

  // Busy: arrangeAllObjects wraps its synchronous run in a SyncBusyScope --
  // enter and exit each emit busyStateChanged (with the stateChanged umbrella
  // retained), so the busy-cursor consumers see both flips.
  QSignalSpy busySpy(vm, &EditorViewModel::busyStateChanged);
  QSignalSpy umbrellaSpy(vm, &EditorViewModel::stateChanged);
  QVERIFY(busySpy.isValid());
  vm->arrangeAllObjects();
  QTest::qWait(50);
  QVERIFY2(busySpy.count() >= 2,
           qPrintable(QStringLiteral("SyncBusyScope must emit busyStateChanged on"
                                     " enter and exit, got %1").arg(busySpy.count())));
  QVERIFY(umbrellaSpy.count() >= 2);

  // Paint: a brush-parameter write re-evaluates a paintDataChanged binding.
  QQmlComponent component(engine_);
  component.setData(QByteArrayLiteral(R"QML(
    import QtQuick
    Item {
        required property var editorVm
        property var counts: ({ radius: 0 })
        readonly property real radius:
            { counts.radius++; return editorVm.supportPaintCursorRadius }
    }
    )QML"),
                       QUrl(QStringLiteral("qrc:/qml/OWzx/tests/S1PaintProbe.qml")));
  QVERIFY2(!component.isError(),
           qPrintable(QStringLiteral("inline paint probe failed: %1")
                          .arg(component.errorString())));
  std::unique_ptr<QObject> probeHolder(
      component.createWithInitialProperties(
          QVariantMap{{"editorVm", QVariant::fromValue(vm)}}));
  QVERIFY2(probeHolder, qPrintable(component.errorString()));
  const int radiusBefore = probeHolder->property("counts").toMap()
                               .value(QStringLiteral("radius")).toInt();

  const float oldRadius = vm->property("supportPaintCursorRadius").toFloat();
  QVERIFY(vm->setProperty("supportPaintCursorRadius", oldRadius + 1.5f));
  QVERIFY(probeHolder->property("counts").toMap()
              .value(QStringLiteral("radius")).toInt() > radiusBefore);
  // Restore.
  vm->setProperty("supportPaintCursorRadius", oldRadius);
  QVERIFY2(!component.isError(), "no late QML errors on the paint probe");
}

void QmlSmokeTests::platerSharesSingleRhiViewportAcrossAllModes()
{
  // Phase D: verify Plater instantiates a single shared RhiViewport and all
  // GLViewport bindings across Plater/Prepare/Preview/Assemble resolve cleanly.
  const QStringList pagePaths = {
      QStringLiteral(":/qml/OWzx/pages/Plater.qml"),
      QStringLiteral(":/qml/OWzx/panels/prepare/PrepareViewportBridge.qml"),
      QStringLiteral(":/qml/OWzx/pages/PreviewPage.qml"),
      QStringLiteral(":/qml/OWzx/pages/AssemblePage.qml")};
  const QMetaObject &mo = RhiViewport::staticMetaObject;
  static const QSet<QString> builtins = {
      QStringLiteral("id"),      QStringLiteral("z"),
      QStringLiteral("parent"),  QStringLiteral("visible"),
      QStringLiteral("anchors"), QStringLiteral("x"),
      QStringLiteral("y"),       QStringLiteral("width"),
      QStringLiteral("height")};
  const QRegularExpression binding(
      QStringLiteral("^([A-Za-z_][A-Za-z0-9_]*): "));
  QStringList missing;

  for (const QString &pagePath : pagePaths) {
    QFile page(pagePath);
    QVERIFY2(page.open(QIODevice::ReadOnly),
             qPrintable(pagePath + QStringLiteral(" not readable")));
    const QStringList lines =
        QString::fromUtf8(page.readAll()).split(QLatin1Char('\n'));
    page.close();

    int opener = -1;
    for (int i = 0; i < lines.size(); ++i) {
      if (lines.at(i).contains(QStringLiteral("GLViewport {"))) {
        opener = i;
        break;
      }
    }
    QVERIFY2(opener >= 0,
             qPrintable(QStringLiteral("GLViewport instance not found in ")
                            + pagePath));
    const int blockIndent = lines.at(opener).indexOf(QLatin1Char('G'));
    const QString childIndent(blockIndent + 4, QLatin1Char(' '));

    int depth = 1;
    for (int i = opener + 1; i < lines.size() && depth > 0; ++i) {
      const QString &line = lines.at(i);
      depth += line.count(QLatin1Char('{')) - line.count(QLatin1Char('}'));
      if (!line.startsWith(childIndent) ||
          line.mid(childIndent.size(), 1) == QLatin1String(" "))
        continue;
      const QRegularExpressionMatch match =
          binding.match(line.mid(childIndent.size()));
      if (!match.hasMatch())
        continue;
      QString name = match.captured(1);
      if (name.startsWith(QStringLiteral("on")) && name.size() > 2 &&
          name.at(2).isUpper())
        name = name.mid(2, 1).toLower() + name.mid(3);
      if (builtins.contains(name))
        continue;
      const QByteArray member = name.toUtf8();
      bool resolved = mo.indexOfProperty(member.constData()) >= 0;
      if (!resolved) {
        for (int m = 0; m < mo.methodCount() && !resolved; ++m)
          resolved = mo.method(m).name() == name;
      }
      if (!resolved)
        missing << (pagePath.section(QLatin1Char('/'), -1) + QLatin1Char(':')
                    + name);
    }
  }
  QVERIFY2(missing.isEmpty(),
           qPrintable(QStringLiteral(
                          "RhiViewport lacks properties for GLViewport bindings: %1")
                          .arg(missing.join(QStringLiteral(", ")))));

  // Runtime check: instantiate Plater and assert exactly ONE RhiViewport child
  // exists and reparents across all three view modes.
  QQmlComponent comp(engine_, QUrl(QStringLiteral("qrc:/qml/OWzx/pages/Plater.qml")));
  QVERIFY2(!comp.isError(), qPrintable(comp.errorString()));
  QVariantMap initialProps;
  initialProps.insert(QStringLiteral("editorVm"), QVariant::fromValue(backendProperty("editorViewModel")));
  initialProps.insert(QStringLiteral("previewVm"), QVariant::fromValue(backendProperty("previewViewModel")));
  initialProps.insert(QStringLiteral("configVm"), QVariant::fromValue(backendProperty("configViewModel")));
  initialProps.insert(QStringLiteral("viewMode"), 0);
  std::unique_ptr<QObject> plater(comp.createWithInitialProperties(initialProps));
  QVERIFY2(plater != nullptr, qPrintable(comp.errorString()));

  const QList<RhiViewport *> viewports = plater->findChildren<RhiViewport *>();
  QCOMPARE(viewports.size(), 1);
  RhiViewport *sharedVp = viewports.first();
  QCOMPARE(sharedVp->canvasType(), int(RhiViewport::CanvasView3D));

  plater->setProperty("viewMode", 1);
  QCOMPARE(plater->findChildren<RhiViewport *>().size(), 1);
  QCOMPARE(sharedVp->canvasType(), int(RhiViewport::CanvasPreview));

  plater->setProperty("viewMode", 2);
  QCOMPARE(plater->findChildren<RhiViewport *>().size(), 1);
  QCOMPARE(sharedVp->canvasType(), int(RhiViewport::CanvasAssembleView));

  plater->setProperty("viewMode", 0);
  QCOMPARE(sharedVp->canvasType(), int(RhiViewport::CanvasView3D));
}

void QmlSmokeTests::preparePageExtruderWarningBannerLifecycle()
{
  auto *vm = qobject_cast<EditorViewModel *>(backendProperty("editorViewModel"));
  auto *config = qobject_cast<ConfigViewModel *>(backendProperty("configViewModel"));
  QVERIFY2(vm && config, "real backend editor/config VMs required");
  auto *machineModel = qobject_cast<ConfigOptionModel *>(config->machineOptions());
  QVERIFY(machineModel);
  const int extAreaRow = machineModel->indexOfKey(QStringLiteral("extruder_printable_area"));
  const int extHeightRow = machineModel->indexOfKey(QStringLiteral("extruder_printable_height"));
  QVERIFY(extAreaRow >= 0 && extHeightRow >= 0);
  const QVariant savedAreas = config->mergedConfigValues().value(QStringLiteral("extruder_printable_area"));
  const QVariant savedHeights = config->mergedConfigValues().value(QStringLiteral("extruder_printable_height"));

  const int objectIndex = vm->property("modelCount").toInt();
  QVERIFY(vm->addPrimitiveToPlate(0));
  QVERIFY(vm->renameObject(objectIndex, QStringLiteral("BannerObj")));
  // E0 covers the whole 300mm bed; E1 only x>=150. The primitive spawns near
  // the plate center, so it fits E0 but not E1.
  machineModel->setValue(extAreaRow, QVariantList{QStringLiteral("0x0,300x0,300x300,0x300"),
                                                  QStringLiteral("150x0,300x0,300x300,150x300")});
  machineModel->setValue(extHeightRow, QVariantList{300.0, 300.0});
  QCoreApplication::processEvents();

  QQmlComponent component(engine_, QUrl(QStringLiteral("qrc:/qml/OWzx/pages/PreparePage.qml")));
  QVERIFY2(!component.isError(), qPrintable(component.errorString()));
  std::unique_ptr<QObject> page(component.createWithInitialProperties(
      QVariantMap{{"editorVm", QVariant::fromValue(vm)}, {"configVm", QVariant::fromValue(config)}}));
  QVERIFY2(page, qPrintable(component.errorString()));
  auto *banner = page->findChild<QQuickItem *>(QStringLiteral("viewportWarningBanner"));
  QVERIFY2(banner, "PreparePage must expose the viewport warning banner");
  const auto bannerText = [&banner]() {
    QStringList texts;
    collectTextProperties(banner, texts);
    return texts.join(QStringLiteral(" "));
  };
  QVERIFY2(!bannerText().contains(QStringLiteral("BannerObj")),
           "no extruder warning naming the object before the E1 assignment");

  // Assign the LAST extruder (1-based 2): outside E1 -> banner shows.
  QVERIFY(vm->setVolumeExtruderId(objectIndex, 0, 2));
  QCoreApplication::processEvents();
  QVERIFY(vm->property("hasViewportWarning").toBool());
  QVERIFY2(banner->isVisible(), "banner must show while extruder-limited");
  QVERIFY2(bannerText().contains(QStringLiteral("BannerObj")),
           qPrintable(QStringLiteral("banner must name the limited object: %1").arg(bannerText())));

  // Reassign to E0: fits -> banner clears.
  QVERIFY(vm->setVolumeExtruderId(objectIndex, 0, 1));
  QCoreApplication::processEvents();
  QVERIFY2(!bannerText().contains(QStringLiteral("BannerObj")),
           "banner must stop naming the object once the assignment fits E0");

  // Back to E1, then move into E1 territory: banner clears on the move.
  QVERIFY(vm->setVolumeExtruderId(objectIndex, 0, 2));
  QCoreApplication::processEvents();
  QVERIFY2(banner->isVisible(), "banner must show again under the E1 assignment");
  QVERIFY(vm->selectSourceObject(objectIndex));
  vm->applyRelativeMove(120.0f, 0.0f, 0.0f);
  QCoreApplication::processEvents();
  QVERIFY2(vm->property("extruderRangeWarning").toString().isEmpty(),
           qPrintable(vm->property("extruderRangeWarning").toString()));
  QVERIFY2(!bannerText().contains(QStringLiteral("BannerObj")),
           "banner must stop naming the object after the move into E1");

  vm->deleteObject(objectIndex);
  machineModel->setValue(extAreaRow, savedAreas);
  machineModel->setValue(extHeightRow, savedHeights);
  QCoreApplication::processEvents();
}

void QmlSmokeTests::chatSidebarInstantiatesWithoutWebEngine()
{
  QQmlComponent comp(engine_, QUrl(QStringLiteral("qrc:/qml/OWzx/panels/ChatSidebar.qml")));
  QVERIFY2(!comp.isError(), qPrintable(comp.errorString()));
  std::unique_ptr<QObject> sidebar(comp.create());
  QVERIFY2(sidebar != nullptr, qPrintable(comp.errorString()));
  QVERIFY(sidebar->property("aiVm").value<QObject *>() != nullptr);
}

// ── Settings-lifecycle regression (2026-12 "全打开就不能关了/不能再打开") ──
//
// Drives the three real SettingsDialog hosts through main.qml's production
// dispatch (BackendContext::forwardSettingsRequest → settingsRequested →
// CxDialogHost.show → SettingsDialog.present) under the minimal QPA plugin
// and locks:
//   1. all three windows open simultaneously, staggered by the first-show
//      cascade (+0/+28/+56) instead of stacking pixel-for-pixel,
//   2. repeated opens are idempotent raises (visible stays true, position
//      stays put — no re-cascade on every sidebar click),
//   3. repeated clean close/reopen cycles never leak the shared gate,
//   4. the dirty close routes through the single-modal gate, the window
//      owns it (unsavedDialogOwner), discard releases it and closes, and
//      the window reopens afterwards (the "不能再打开" core),
//   5. a guard attempt from a second dirty window while the gate is held is
//      refused without tearing the refused window down or stealing the gate
//      (surfaced instead), and succeeds once the gate is free,
//   6. host teardown with the popup open releases the gate via
//      Component.onDestruction — the leak that permanently wedged every
//      dirty guard shut,
//   7. tierDirty is reactive (per-tier Q_PROPERTYs): an edit made through
//      the real setValue path actually arms the guard.
void QmlSmokeTests::settingsDialogsLifecycleOpenCloseReopen()
{
  const qsizetype messagesBefore = m_qmlMessages.size();

  auto *config =
      qobject_cast<ConfigViewModel *>(backendProperty("configViewModel"));
  QVERIFY2(config != nullptr,
           "Backend.configViewModel must be a ConfigViewModel");

  auto *rootWindow =
      qobject_cast<QQuickWindow *>(engine_->rootObjects().value(0));
  QVERIFY2(rootWindow,
           "settingsDialogsLifecycleOpenCloseReopen needs main.qml loaded "
           "(slot order: runs after mainQmlLoads)");

  const QString categories[] = {QStringLiteral("printer"),
                                QStringLiteral("filament"),
                                QStringLiteral("process")};
  const char *hostNames[] = {"printerSettingsDialogHost",
                             "materialSettingsDialogHost",
                             "processSettingsDialogHost"};
  QObject *hosts[3] = {nullptr, nullptr, nullptr};
  for (int i = 0; i < 3; ++i)
  {
    hosts[i] = rootWindow->findChild<QObject *>(QLatin1String(hostNames[i]));
    QVERIFY2(hosts[i] != nullptr,
             qPrintable(QStringLiteral("main.qml must expose %1 for the "
                                      "settings dispatch")
                            .arg(hostNames[i])));
  }

  // Known start: no gate held, every tier clean.
  QCOMPARE(config->unsavedDialogActive(), false);
  for (const QString &tier : categories)
    config->revertPresetForTier(tier);

  auto dialogOf = [](QObject *host) {
    return host ? host->property("item").value<QObject *>() : nullptr;
  };
  auto popupOf = [](QObject *dlg) {
    return findDescendantDeclaringProperty(dlg, "diffRows");
  };
  auto invokeOn = [](QObject *obj, const char *method) {
    return obj != nullptr && QMetaObject::invokeMethod(obj, method);
  };

  // ── 1. Open all three through the production dispatch; the first-show
  //      cascade must stagger them (+0/+28/+56) instead of stacking them
  //      pixel-for-pixel (closing the front window of a stack reveals an
  //      identical one — the "cannot close" illusion).
  backend_->forwardSettingsRequest(QStringLiteral("printer"));
  backend_->forwardSettingsRequest(QStringLiteral("filament"));
  backend_->forwardSettingsRequest(QStringLiteral("process"));

  QObject *dialogs[3] = {dialogOf(hosts[0]), dialogOf(hosts[1]),
                         dialogOf(hosts[2])};
  for (int i = 0; i < 3; ++i)
  {
    QVERIFY2(dialogs[i] != nullptr,
             qPrintable(QStringLiteral("%1 must build its SettingsDialog on "
                                      "demand")
                            .arg(hostNames[i])));
    QCOMPARE(dialogs[i]->property("visible").toBool(), true);
  }
  // Same-value QWindow::setX writes are elided (only positionAutomatic is
  // cleared), so the printer tier's +0 cascade leaves its base position
  // platform-managed: the macOS/Windows WMs place unpositioned windows
  // themselves, and the offscreen QPA clamps them by its 2px synthetic
  // frame margins (windowFrameMargins, QMargins(2,2,2,2)). Only the +28/+56
  // writes on the filament/process windows are app-controlled geometry.
  // Assert the platform-independent contract — the exact +28 stagger
  // between the two explicitly-positioned windows, and no pixel-identical
  // stacking of the trio — and capture all three positions so the reopen
  // cycles below can assert "cascade applied exactly once" verbatim.
  double shownX[3] = {};
  for (int i = 0; i < 3; ++i)
    shownX[i] = dialogs[i]->property("x").toDouble();
  QCOMPARE(shownX[2], shownX[1] + 28.0);
  QVERIFY2(!(shownX[0] == shownX[1] && shownX[1] == shownX[2]),
           "the three settings windows must not stack pixel-for-pixel "
           "(the cascade's anti-stacking contract)");

  // ── 2. Repeated opens are idempotent raises: still visible, still in
  //      place (no re-cascade on every sidebar click).
  backend_->forwardSettingsRequest(QStringLiteral("printer"));
  QCOMPARE(dialogs[0]->property("visible").toBool(), true);
  QCOMPARE(dialogs[0]->property("x").toDouble(), shownX[0]);
  QCOMPARE(dialogs[1]->property("visible").toBool(), true);

  // ── 3. Repeated clean close/reopen cycles; the gate never leaks.
  for (int cycle = 0; cycle < 3; ++cycle)
  {
    for (int i = 0; i < 3; ++i)
      QCOMPARE(QMetaObject::invokeMethod(dialogs[i], "attemptClose"), true);
    for (int i = 0; i < 3; ++i)
    {
      QCOMPARE(dialogs[i]->property("visible").toBool(), false);
      QCOMPARE(config->unsavedDialogActive(), false);
    }
    for (const QString &category : categories)
      backend_->forwardSettingsRequest(category);
    for (int i = 0; i < 3; ++i)
    {
      QCOMPARE(dialogs[i]->property("visible").toBool(), true);
      // Cascade applied exactly once, not per open.
      QCOMPARE(dialogs[i]->property("x").toDouble(), shownX[i]);
    }
  }

  // ── 4. Dirty close: the guard owns the gate, discard releases it and
  //      closes, and the window reopens (the "不能再打开" core).
  QVERIFY(config->setValue(QStringLiteral("layer_height"), QVariant(0.31)));
  QVERIFY(config->isPresetDirtyForTier(QStringLiteral("print")));
  QVERIFY(invokeOn(dialogs[2], "attemptClose"));
  // Close refused: the unsaved-changes guard owns the shared gate now —
  // which also proves tierDirty went reactive (7).
  QCOMPARE(dialogs[2]->property("visible").toBool(), true);
  QCOMPARE(config->unsavedDialogActive(), true);
  QCOMPARE(config->unsavedDialogOwner(), dialogs[2]);
  QObject *processPopup = popupOf(dialogs[2]);
  QVERIFY2(processPopup != nullptr,
           "SettingsDialog must carry its scoped UnsavedChangesDialog");
  QCOMPARE(processPopup->property("opened").toBool(), true);

  processPopup->setProperty("action", QStringLiteral("discard"));
  QVERIFY(invokeOn(processPopup, "accept"));
  QTest::qWait(60); // let the popup close transition deliver onClosed
  QCOMPARE(dialogs[2]->property("visible").toBool(), false);
  QCOMPARE(config->unsavedDialogActive(), false);
  QCOMPARE(config->isPresetDirtyForTier(QStringLiteral("print")), false);

  backend_->forwardSettingsRequest(QStringLiteral("process"));
  QCOMPARE(dialogs[2]->property("visible").toBool(), true);

  // ── 5. Reject (Esc-equivalent) keeps the edits, releases the gate and
  //      keeps the window; the next attempt re-arms the guard.
  QVERIFY(config->setValue(QStringLiteral("layer_height"), QVariant(0.32)));
  QVERIFY(invokeOn(dialogs[2], "attemptClose"));
  QCOMPARE(dialogs[2]->property("visible").toBool(), true);
  QCOMPARE(config->unsavedDialogActive(), true);
  processPopup = popupOf(dialogs[2]);
  QVERIFY(processPopup != nullptr);
  QVERIFY(invokeOn(processPopup, "reject"));
  QTest::qWait(60);
  QCOMPARE(config->unsavedDialogActive(), false);
  QCOMPARE(config->isPresetDirtyForTier(QStringLiteral("print")), true);
  QCOMPARE(dialogs[2]->property("visible").toBool(), true);

  QVERIFY(invokeOn(dialogs[2], "attemptClose"));
  QCOMPARE(config->unsavedDialogActive(), true);
  processPopup = popupOf(dialogs[2]);
  QVERIFY(processPopup != nullptr);
  processPopup->setProperty("action", QStringLiteral("discard"));
  QVERIFY(invokeOn(processPopup, "accept"));
  QTest::qWait(60);
  QCOMPARE(dialogs[2]->property("visible").toBool(), false);
  QCOMPARE(config->unsavedDialogActive(), false);

  // ── 6. Two dirty windows race for the gate: the loser keeps its window
  //      open (surfaced, not silently closed) and cannot steal the gate;
  //      its own guard goes through once the gate is free.
  QVERIFY(config->setValue(QStringLiteral("machine_start_gcode"),
                           QVariant(QStringLiteral("M117 lifecycle"))));
  QVERIFY(config->isPresetDirtyForTier(QStringLiteral("printer")));
  QVERIFY(config->setValue(QStringLiteral("filament_flow_ratio"),
                           QVariant(1.02)));
  // 1.02 (not the Orca default-preset baseline 0.98 nor the schema default
  // 1.0): setting the CURRENT baseline value correctly leaves the tier clean,
  // and the dirty-guard race below needs the filament tier actually armed.
  QVERIFY(config->isPresetDirtyForTier(QStringLiteral("filament")));

  QVERIFY(invokeOn(dialogs[0], "attemptClose")); // printer wins the gate
  QCOMPARE(config->unsavedDialogActive(), true);
  QCOMPARE(config->unsavedDialogOwner(), dialogs[0]);
  QObject *printerPopup = popupOf(dialogs[0]);
  QVERIFY(printerPopup != nullptr);

  QVERIFY(invokeOn(dialogs[1], "attemptClose")); // filament refused
  QCOMPARE(dialogs[1]->property("visible").toBool(), true);
  QCOMPARE(config->unsavedDialogOwner(), dialogs[0]);
  QCOMPARE(popupOf(dialogs[1])->property("opened").toBool(), false);

  QVERIFY(invokeOn(printerPopup, "reject"));
  QTest::qWait(60);
  QCOMPARE(config->unsavedDialogActive(), false);

  QVERIFY(invokeOn(dialogs[1], "attemptClose"));
  QCOMPARE(config->unsavedDialogActive(), true);
  QCOMPARE(config->unsavedDialogOwner(), dialogs[1]);
  QObject *filamentPopup = popupOf(dialogs[1]);
  QVERIFY(filamentPopup != nullptr);
  filamentPopup->setProperty("action", QStringLiteral("discard"));
  QVERIFY(invokeOn(filamentPopup, "accept"));
  QTest::qWait(60);
  QCOMPARE(dialogs[1]->property("visible").toBool(), false);
  QCOMPARE(config->unsavedDialogActive(), false);

  backend_->forwardSettingsRequest(QStringLiteral("filament"));
  QCOMPARE(dialogs[1]->property("visible").toBool(), true);

  // ── 7. Teardown with the popup open must release the gate through
  //      Component.onDestruction (the old leak permanently wedged every
  //      dirty guard shut for all three windows).
  QVERIFY(config->setValue(QStringLiteral("filament_flow_ratio"),
                           QVariant(0.97)));
  QVERIFY(invokeOn(dialogs[1], "attemptClose"));
  QCOMPARE(config->unsavedDialogActive(), true);
  hosts[1]->setProperty("active", false); // Loader deactivates: dialog dies
  QCOMPARE(config->unsavedDialogActive(), false);

  backend_->forwardSettingsRequest(QStringLiteral("filament"));
  dialogs[1] = dialogOf(hosts[1]);
  QVERIFY(dialogs[1] != nullptr);
  QCOMPARE(dialogs[1]->property("visible").toBool(), true);

  // ── 8. Final clean closes and state reset for the rest of the suite.
  QVERIFY(config->revertPresetForTier(QStringLiteral("printer")));
  QVERIFY(config->revertPresetForTier(QStringLiteral("filament")));
  QVERIFY(invokeOn(dialogs[0], "attemptClose"));
  QCOMPARE(dialogs[0]->property("visible").toBool(), false);
  QVERIFY(invokeOn(dialogs[1], "attemptClose"));
  QCOMPARE(dialogs[1]->property("visible").toBool(), false);
  QVERIFY(invokeOn(dialogs[2], "attemptClose"));
  QCOMPARE(dialogs[2]->property("visible").toBool(), false);
  QCOMPARE(config->unsavedDialogActive(), false);

  failOnUnexpectedQmlMessages(messagesBefore,
                              "settingsDialogsLifecycleOpenCloseReopen");
}

void QmlSmokeTests::monitorWebUiConsole()
{
  // Same instantiation route as pagesInstantiate's MonitorPage row, plus
  // the feature/monitor-embedded-webui (AJ) console contract:
  //   1. the page instantiates with zero QML messages (the 控制台 tab is a
  //      plain Item — no QtWebEngine import on this file),
  //   2. the console Loader exists and stays INACTIVE on a fresh page (tab
  //      not selected + no valid URL), so Chromium is never touched offscreen,
  //   3. sanitizeWebUiUrl only lets http(s):// with a host through,
  //   4. the effective URL follows the address-bar draft and falls back to
  //      the device default when the draft is cleared.
  const qsizetype messagesBefore = m_qmlMessages.size();

  QQmlComponent component(engine_, QUrl("qrc:/qml/OWzx/pages/MonitorPage.qml"));
  QVERIFY2(!component.isError(),
           qPrintable(QStringLiteral("MonitorPage failed to compile: %1")
                          .arg(component.errorString())));

  std::unique_ptr<QObject> page(component.createWithInitialProperties(
      QVariantMap{{"monitorVm",
                   QVariant::fromValue(backendProperty("monitorViewModel"))}}));
  QVERIFY2(page,
           qPrintable(QStringLiteral("MonitorPage failed to instantiate: %1")
                          .arg(component.errorString())));

  auto *webUiTab = page->findChild<QObject *>(QStringLiteral("monitorWebUiTab"));
  QVERIFY2(webUiTab,
           "MonitorPage must carry the monitorWebUiTab console tab (Tab 5)");
  QCOMPARE(webUiTab->property("visible").toBool(), false);

  auto *loader = page->findChild<QObject *>(QStringLiteral("monitorWebUiLoader"));
  QVERIFY2(loader, "the console WebEngine Loader must exist");
  QCOMPARE(loader->property("active").toBool(), false);
  QVERIFY2(page->findChild<QObject *>(QStringLiteral("monitorWebUiAddressField")),
           "the editable console address bar must exist");

  // Scheme gate: strict http(s)-only. Bare host[:port][/path] completes to
  // http://; every other explicit scheme (and authority-less/whitespace
  // hosts) is rejected outright.
  auto sanitize = [](QObject *pageObj, const QString &raw) {
    QVariant out;
    QMetaObject::invokeMethod(pageObj, "sanitizeWebUiUrl",
                              Q_RETURN_ARG(QVariant, out), Q_ARG(QVariant, raw));
    return out.toString();
  };
  QCOMPARE(sanitize(page.get(), QStringLiteral("192.168.1.50")),
           QStringLiteral("http://192.168.1.50"));
  QCOMPARE(sanitize(page.get(), QStringLiteral("192.168.1.50:4408")),
           QStringLiteral("http://192.168.1.50:4408"));
  QCOMPARE(sanitize(page.get(), QStringLiteral("printer.local/fluidd")),
           QStringLiteral("http://printer.local/fluidd"));
  QCOMPARE(sanitize(page.get(), QStringLiteral("http://192.168.1.50/fluidd")),
           QStringLiteral("http://192.168.1.50/fluidd"));
  QCOMPARE(sanitize(page.get(), QStringLiteral("https://192.168.1.50:7125")),
           QStringLiteral("https://192.168.1.50:7125"));
  QCOMPARE(sanitize(page.get(), QStringLiteral("[::1]:5000")),
           QStringLiteral("http://[::1]:5000"));
  QCOMPARE(sanitize(page.get(), QStringLiteral("[::1]")),
           QStringLiteral("http://[::1]"));
  // Non-http(s) schemes — the XSS/file-read gate.
  QCOMPARE(sanitize(page.get(), QStringLiteral("javascript:alert(1)")),
           QString());
  QCOMPARE(sanitize(page.get(), QStringLiteral("file:///etc/passwd")),
           QString());
  QCOMPARE(sanitize(page.get(), QStringLiteral("data:text/html,hi")),
           QString());
  QCOMPARE(sanitize(page.get(), QStringLiteral("ftp://192.168.1.50")),
           QString());
  // Malformed http(s) forms.
  QCOMPARE(sanitize(page.get(), QStringLiteral("http://")), QString());
  QCOMPARE(sanitize(page.get(), QStringLiteral("http://bad host")), QString());
  QCOMPARE(sanitize(page.get(), QStringLiteral("http://user@host")), QString());
  QCOMPARE(sanitize(page.get(), QStringLiteral("http://host:notaport")),
           QString());
  QCOMPARE(sanitize(page.get(), QStringLiteral("http://[::1]:")),
           QString());
  QCOMPARE(sanitize(page.get(), QString()), QString());

  // Draft flow: a valid committed edit drives the effective URL; an invalid
  // draft invalidates it (fallback card state, no silent fallback to a stale
  // URL); clearing returns to the device default. The test backend has no
  // devices, so the default is empty (nothing valid) here.
  page->setProperty("webUiAddressDraft", QStringLiteral("192.168.1.50:4408"));
  QCOMPARE(page->property("webUiUrl").toString(),
           QStringLiteral("http://192.168.1.50:4408"));
  QCOMPARE(page->property("webUiUrlValid").toBool(), true);

  page->setProperty("webUiAddressDraft", QStringLiteral("javascript:x"));
  QCOMPARE(page->property("webUiUrl").toString(), QString());
  QCOMPARE(page->property("webUiUrlValid").toBool(), false);

  page->setProperty("webUiAddressDraft", QString());
  QCOMPARE(page->property("webUiUrl").toString(), QString());
  QCOMPARE(page->property("webUiUrlValid").toBool(), false);

  failOnUnexpectedQmlMessages(messagesBefore, "monitorWebUiConsole");
}

int main(int argc, char *argv[])
{  // Platform selection (see file header): default to the minimal QPA plugin
  // so no window is ever exposed and no frame is ever rendered. An explicit
  // OWZX_QMLSMOKE_PLATFORM wins; an externally-set QT_QPA_PLATFORM is
  // respected untouched. Must run before QGuiApplication construction.
  const QByteArray overridePlatform = qgetenv("OWZX_QMLSMOKE_PLATFORM");
  if (!overridePlatform.isEmpty())
    qputenv("QT_QPA_PLATFORM", overridePlatform);
  else if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
    qputenv("QT_QPA_PLATFORM", "minimal");

  // The platform plugin itself must be findable: this exe runs beside the
  // DEPLOYED Qt6Core.dll in build/, whose relocated QLibraryInfo prefix is
  // build/ — windeployqt only deployed qwindows.dll there. Point the QPA
  // plugin search at the Qt install's plugins/platforms (path injected by
  // CMake, see the OWZX_QT_PLATFORM_PLUGIN_DIR target definition).
  if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM_PLUGIN_PATH"))
    qputenv("QT_QPA_PLATFORM_PLUGIN_PATH",
            OWZX_QT_PLATFORM_PLUGIN_DIR);

  QGuiApplication app(argc, argv);

  QmlSmokeTests tc;
  return QTest::qExec(&tc, argc, argv);
}

#include "QmlSmokeTests.moc"
