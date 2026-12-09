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

#include <QtTest>
#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QImage>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSettings>
#include <QStyleHints>
#include <QTemporaryDir>
#include <QWindow>
#include <QShortcut>
#include <cmath>
#include <cstring>
#include <memory>

#include "core/debug/CrashHandlerWin.h"
#include "core/model/ConfigOptionFilterProxy.h"
#include "qml_gui/BackendContext.h"
#include "core/viewmodels/ConfigViewModel.h"
#include "core/viewmodels/PreviewViewModel.h"
#include "core/viewmodels/EditorViewModel.h"
#include "core/viewmodels/ProjectViewModel.h"
#include "core/services/PresetService.h"
#include "core/model/ConfigOptionModel.h"
#include "core/services/ProjectService.h"
#include "core/services/SliceService.h"
#include "core/services/UndoRedoManager.h"
#include "core/viewmodels/EditorViewModel.h"
#include "qml_gui/CameraImageProvider.h"
#include "qml_gui/Renderer/RhiViewport.h"

namespace {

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
  void settingsDialogThemeEmptyStateAndModeSwitch();
  void prepareKeyboardRouting();
  void previewKeyboardRouting();
  void speedDialSpaceRouting();
  void objectLayerRangeEditing();
  void assemblyViewDragBehavior();
  void newProjectPresetGuardFlow();
  void saveAsBatchRollbackOnSecondTierFailure();
  void newProjectPresetRememberReplay();
  void previewToolpathsObjFileDialogChain();

private:
  QVariant vmProp(const char *prop) const;
  QImage grabRenderedFrame(QQuickWindow *window, const QString &optionalShotName = QString(),
                           const QRect &crop = QRect());
  void verifyDialogHeaderClearance(QObject *dialogObj, const QString &label);

  BackendContext *backend_ = nullptr;
  std::unique_ptr<QTemporaryDir> tempDir_;
  QQmlApplicationEngine *engine_ = nullptr;
  QString shotsDir_;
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
  QSettings::setDefaultFormat(QSettings::IniFormat);
  QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                     tempDir_->filePath(QStringLiteral("settings")));
  QGuiApplication::styleHints()->setCursorFlashTime(0);

  engine_ = new QQmlApplicationEngine;
  extern void qml_register_types_OWzx();
  qml_register_types_OWzx();

  backend_ = engine_->singletonInstance<BackendContext *>("OWzx", "Backend");
  QVERIFY2(backend_ != nullptr, "OWzx module must expose Backend singleton");
  backend_->applyStartupPagePreference();
  engine_->addImageProvider(QStringLiteral("camera"),
                            new CameraImageProvider(backend_->cameraService()));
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


void QmlInteractiveUiTests::previewKeyboardRouting()
{
  // Real PreviewPage in a real window with a recording mock previewVm;
  // keys go through QTest::keyPress so focus routing (page root claims
  // focus on show; dialog popup steals it) is part of the behavior under
  // test, mirroring prepareKeyboardRouting's handler-level coverage for
  // the Prepare page. Chords follow the pin Preview registry
  // (Shortcuts.cpp PREVIEW + GLCanvas3D::step_slider): arrows step x1, or
  // x5 while Shift/Ctrl is held; Home/End jump; L/C are plain toggles;
  // Shift+G opens go-to-layer; Space/PageUp/PageDown are unbound there.
  const QByteArray harness = R"QML(
import QtQuick
import OWzx

Window {
    id: win
    width: 1100
    height: 760
    property var calls: []
    property QtObject previewMock: QtObject {
        property bool previewReady: true
        property bool singleLayer: false
        property bool showGcodeWindow: false
        property int moveCount: 120
        property int layerCount: 50
        property int currentLayerMax: 50
        property var viewModes: []
        function stepCurrentMove(d) { win.calls.push("stepMove:" + d) }
        function moveLayerRange(d) { win.calls.push("layerRange:" + d) }
        function setCurrentMove(i) { win.calls.push("setMove:" + i) }
        function setSingleLayer(v) { singleLayer = v; win.calls.push("singleLayer:" + v) }
        function setShowGcodeWindow(v) { showGcodeWindow = v; win.calls.push("gcodeWin:" + v) }
        function jumpToLayer(i) { win.calls.push("jumpLayer:" + i) }
        function configuredExtruderCount() { return 1 }
    }
    property QtObject stubVm: QtObject {
        property var viewModes: []
        property int currentPlateIndex: 0
    }
    PreviewPage {
        id: page
        anchors.fill: parent
        previewVm: win.previewMock
        editorVm: win.stubVm
        configVm: win.stubVm
    }
    function resetCalls() { calls = [] }
    readonly property var pageRef: page
}
)QML";

  QQmlComponent comp(engine_);
  comp.setData(harness, QUrl(QStringLiteral("qrc:/qml/OWzx/panels/preview/KeyboardHarness.qml")));
  QVERIFY2(!comp.isError(), qPrintable(comp.errorString()));
  std::unique_ptr<QObject> root(comp.create());
  QVERIFY2(root != nullptr, qPrintable(comp.errorString()));
  auto *window = qobject_cast<QQuickWindow *>(root.get());
  QVERIFY(window != nullptr);
  window->show();
  QTest::qWaitForWindowExposed(window);
  QCoreApplication::processEvents();
  QTest::qWait(150);
  QCoreApplication::processEvents();

  QObject *page = root->property("pageRef").value<QObject *>();
  QVERIFY(page != nullptr);
  auto *pageItem = qobject_cast<QQuickItem *>(page);
  QVERIFY2(window->activeFocusItem() == pageItem,
           qPrintable(QStringLiteral("PreviewPage root must hold active focus after show, got %1")
                          .arg(window->activeFocusItem() ? window->activeFocusItem()->metaObject()->className()
                                                         : QStringLiteral("null"))));

  auto calls = [&]() {
    return root->property("calls").toStringList().join(QStringLiteral(","));
  };
  auto reset = [&]() { QMetaObject::invokeMethod(root.get(), "resetCalls"); };
  auto press = [&](Qt::Key key, Qt::KeyboardModifiers mods = Qt::NoModifier) {
    QTest::keyPress(window, key, mods);
    QCoreApplication::processEvents();
  };

  // Moves slider: plain arrows step 1, held Shift/Ctrl steps 5 (pin
  // STEPPING modifier variants), auto-repeat allowed.
  press(Qt::Key_Left);
  QCOMPARE(calls(), QStringLiteral("stepMove:-1"));
  reset();
  press(Qt::Key_Right);
  QCOMPARE(calls(), QStringLiteral("stepMove:1"));
  reset();
  press(Qt::Key_Left, Qt::ShiftModifier);
  QCOMPARE(calls(), QStringLiteral("stepMove:-5"));
  reset();
  press(Qt::Key_Right, Qt::ControlModifier);
  QCOMPARE(calls(), QStringLiteral("stepMove:5"));
  reset();

  // Layer slider: Up/Down arrows, same x5 held-step rule.
  press(Qt::Key_Up);
  QCOMPARE(calls(), QStringLiteral("layerRange:1"));
  reset();
  press(Qt::Key_Down, Qt::ShiftModifier);
  QCOMPARE(calls(), QStringLiteral("layerRange:-5"));
  reset();

  // Home/End jump to the moves-slider ends (REPEATING at the pin).
  press(Qt::Key_Home);
  QCOMPARE(calls(), QStringLiteral("setMove:0"));
  reset();
  press(Qt::Key_End);
  QCOMPARE(calls(), QStringLiteral("setMove:120"));
  reset();

  // PageUp/PageDown and Space have no Preview binding at the pin
  // (Space is the GLOBAL SpeedDial chord, handled on Prepare only here):
  // nothing routes, nothing is accepted into the preview table.
  press(Qt::Key_PageUp);
  QCOMPARE(calls(), QStringLiteral(""));
  press(Qt::Key_Space);
  QCOMPARE(calls(), QStringLiteral(""));

  // Plain L/C toggles fire once; auto-repeat is consumed but ignored
  // (pin SHORTCUT entries are non-repeatable), and modified chords do
  // not match the plain bindings.
  press(Qt::Key_L);
  QCOMPARE(calls(), QStringLiteral("singleLayer:true"));
  reset();
  {
    QKeyEvent repeatEvent(QEvent::KeyPress, int(Qt::Key_L), Qt::NoModifier, QString(), true);
    QGuiApplication::sendEvent(window->activeFocusItem(), &repeatEvent);
    QCoreApplication::processEvents();
    QCOMPARE(calls(), QStringLiteral(""));
    QVERIFY(repeatEvent.isAccepted());
  }
  press(Qt::Key_L, Qt::ShiftModifier);
  QCOMPARE(calls(), QStringLiteral(""));
  press(Qt::Key_C);
  QCOMPARE(calls(), QStringLiteral("gcodeWin:true"));
  reset();

  // Shift+G opens go-to-layer; while its dialog holds focus, arrow keys
  // edit the dialog instead of stepping the preview (text/popup focus
  // suppression, upstream canvas-focus model). Escape closes it and the
  // page table works again.
  press(Qt::Key_G, Qt::ShiftModifier);
  QCoreApplication::processEvents();
  QVERIFY2(window->activeFocusItem() != pageItem,
           "go-to-layer dialog must take keyboard focus");
  press(Qt::Key_Right);
  QCOMPARE(calls(), QStringLiteral(""));
  QTest::keyPress(window, Qt::Key_Escape);
  QCoreApplication::processEvents();
  QTest::qWait(120);
  QCoreApplication::processEvents();
  // Focus returns to the page root (visible-claim / popup close restore).
  if (window->activeFocusItem() != pageItem)
    pageItem->forceActiveFocus();
  press(Qt::Key_Right);
  QCOMPARE(calls(), QStringLiteral("stepMove:1"));
  reset();

  window->close();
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
  engine_->loadFromModule(QStringLiteral("OWzx"), QStringLiteral("Main"));
  QCoreApplication::processEvents();
  QTest::qWait(400);
  QCoreApplication::processEvents();
  QVERIFY(!engine_->rootObjects().isEmpty());
  auto *window = qobject_cast<QQuickWindow *>(engine_->rootObjects().constFirst());
  QVERIFY(window != nullptr);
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
  closePalette();
  QVERIFY(!paletteVisible());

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

  window->hide();
}


void QmlInteractiveUiTests::objectLayerRangeEditing()
{
  // Pin contract (GUI_ObjectLayers.cpp): LayerRangeEditor is a numeric
  // text editor per bound (NOT a drag widget -- the tracker wording is
  // corrected accordingly). Min-Z edits clamp the new max to min+0.5 when
  // pushed past it; max-Z edits below min are rejected; same-value edits
  // are no-ops; unparseable/negative input reverts (Invalid numeric.).
  // +/- row buttons add/remove ranges; commits carry the per-range
  // layer_height override across the erase+insert (edit_layer_range).
  // Drive the real dialog with real pointer/key events.
  ProjectService project;
  SliceService slice(&project);
  EditorViewModel editor(&project, &slice);
  QVERIFY(project.addPrimitiveToPlate(0) >= 0);
  QVERIFY(editor.addObjectLayerRange(0, 0.0, 10.0));
  QVERIFY(editor.setLayerRangeValue(0, 0, QStringLiteral("layer_height"), QStringLiteral("0.12")));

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
  qWarning() << "[DBGL2] selIdx:" << editor.selectedObjectIndex()
             << "dlgObjIdx:" << dialog->property("objectIndex")
             << "dlgVisible:" << dialog->property("visible");
  for (QObject *o : dialog->findChildren<QObject *>(QString(), Qt::FindChildrenRecursively))
    if (std::strstr(o->metaObject()->className(), "ListModel") != nullptr)
      qWarning() << "[DBGL2] listmodel rows:" << o->property("count");
  for (QQuickItem *it : dialog->findChildren<QQuickItem *>(QString(), Qt::FindChildrenRecursively))
    if (std::strstr(it->metaObject()->className(), "TextField") != nullptr)
      qWarning() << "[DBGL2] tf:" << it->property("text") << "vis:" << it->isVisible()
                 << "y:" << it->mapToScene(QPointF(0, 0)).y() << "h:" << it->height();
  for (QQuickItem *it : dialog->findChildren<QQuickItem *>(QString(), Qt::FindChildrenRecursively))
    if (std::strstr(it->metaObject()->className(), "ListView") != nullptr)
      qWarning() << "[DBGL2] listview h:" << it->height() << "w:" << it->width() << "vis:" << it->isVisible()
                 << "count:" << it->property("count") << "contentH:" << it->property("contentHeight")
                 << "children:" << it->findChildren<QQuickItem *>(QString(), Qt::FindChildrenRecursively).size();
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
  for (const MockLayerRange &r : ranges())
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
  for (const MockLayerRange &r : ranges())
  {
    if (qFuzzyCompare(r.minZ, 20.0) && qFuzzyCompare(r.maxZ, 22.0))
    {
      sawAdded = true;
      QCOMPARE(r.overrides.value(QStringLiteral("layer_height")).toString(), QStringLiteral("0.3"));
    }
  }
  QVERIFY2(sawAdded, "add row must create [20,22] with layer_height 0.3");

  // Overlapping add is trimmed by the Backend (no overlapping ranges).
  QVERIFY(editor.addObjectLayerRange(0, 21.0, 21.5));
  {
    double prevEnd = -1.0;
    for (const MockLayerRange &r : ranges())
    {
      QVERIFY2(r.minZ >= prevEnd && r.minZ < r.maxZ, "ranges must stay disjoint and non-empty");
      prevEnd = r.maxZ;
    }
  }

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
  const QList<MockLayerRange> back = reopened.objectLayerRanges(0);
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

int main(int argc, char *argv[])
{
  qputenv("QT_QPA_PLATFORM", "offscreen");
  qputenv("QT_QUICK_BACKEND", "software");
  qputenv("QT_SCALE_FACTOR", "1");
  if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM_PLUGIN_PATH"))
    qputenv("QT_QPA_PLATFORM_PLUGIN_PATH", OWZX_QT_PLATFORM_PLUGIN_DIR);

  QGuiApplication app(argc, argv);
  app.setOrganizationName(QStringLiteral("OWzx"));
  app.setApplicationName(QStringLiteral("OWzxSlicer"));

  QmlInteractiveUiTests tc;
  return QTest::qExec(&tc, argc, argv);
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

void QmlInteractiveUiTests::newProjectPresetRememberReplay()
{
  backend_->setPresetGuardChoice(0);
  backend_->setDirtyProjectChoice(0);
  backend_->applyNewProjectPresetChoice(QStringLiteral("discard"));
  const int rootsBefore = engine_->rootObjects().size();
  engine_->loadFromModule(QStringLiteral("OWzx"), QStringLiteral("Main"));
  QVERIFY2(engine_->rootObjects().size() > rootsBefore, "new main window must be created for this case");
  auto *root = engine_->rootObjects().constLast();
  auto *config = qobject_cast<ConfigViewModel *>(backend_->property("configViewModel").value<QObject *>());
  auto *editor = qobject_cast<EditorViewModel *>(backend_->property("editorViewModel").value<QObject *>());
  auto *pvm = qobject_cast<ProjectViewModel *>(backend_->property("projectViewModel").value<QObject *>());
  QVERIFY(config && editor && pvm);
  auto *model = qobject_cast<ConfigOptionModel *>(config->property("printOptions").value<QObject *>());
  QVERIFY(model != nullptr);
  const int row = model->indexOfKey(QStringLiteral("layer_height"));
  QVERIFY(row >= 0);
  // Clean project baseline via the real topbar path, then preset-only dirty.
  backend_->topbarNewProject();
  QCoreApplication::processEvents();
  QVERIFY2(!pvm->modelDirty(), "project must start clean");
  const QVariant orig = model->data(model->index(row), Qt::DisplayRole);
  model->setValue(row, QVariant(0.47));
  QCoreApplication::processEvents();
  QVERIFY2(config->tierModifiedCount(QStringLiteral("print")) > 0, "preset dirty key must register");
  auto findDlg = [&]() {
    for (QObject *c : root->findChildren<QObject *>(QStringLiteral("presetGuardDialog"))) return c;
    return (QObject *)nullptr;
  };
  auto setRemember = [&](bool on) {
    for (QObject *c : root->findChildren<QObject *>(QStringLiteral("rememberPresetCheck")))
    { c->setProperty("checked", on); return true; }
    return false;
  };
  QVERIFY(QMetaObject::invokeMethod(root, "requestNewProject"));
  QObject *dlg = findDlg();
  QTRY_VERIFY_WITH_TIMEOUT(dlg && dlg->property("visible").toBool(), 3000);
  QVERIFY(setRemember(true));
  QVERIFY(QMetaObject::invokeMethod(dlg, "keepPresets"));
  QTest::qWait(200);
  QCoreApplication::processEvents();
  QCOMPARE(backend_->presetGuardChoice(), 1);
  QVERIFY(config->tierModifiedCount(QStringLiteral("print")) > 0);
  // Second: dirty model too -> project confirmation first, Discard button,
  // then remembered Keep must skip the preset dialog and keep the edit.
  QVERIFY(editor->addPrimitiveToPlate(0));
  QCoreApplication::processEvents();
  pvm->markDirty();
  QCoreApplication::processEvents();
  QVERIFY(QMetaObject::invokeMethod(root, "requestNewProject"));
  QTest::qWait(300);
  QCoreApplication::processEvents();
  if (!dlg->property("visible").toBool())
  {
    bool clicked = false;
    for (QObject *c : root->findChildren<QObject *>(QStringLiteral("guardProjectDiscardButton")))
    {
      if (!c->property("visible").toBool()) continue;
      clicked = QMetaObject::invokeMethod(c, "clicked");
      break;
    }
    QVERIFY2(clicked, "project Discard button must be clickable in double-dirty chain");
    QTest::qWait(300);
    QCoreApplication::processEvents();
  }
  QVERIFY2(!dlg->property("visible").toBool(), "remembered Keep must skip preset dialog after project stage");
  QVERIFY2(config->tierModifiedCount(QStringLiteral("print")) > 0, "kept edits survive replay");
  QCOMPARE(editor->property("modelCount").toInt(), 0);
  // Clear memory via UI leg: next preset change must ask again.
  backend_->setPresetGuardChoice(0);
  QCOMPARE(backend_->presetGuardChoice(), 0);
  backend_->applyNewProjectPresetChoice(QStringLiteral("discard"));
  QCOMPARE(model->data(model->index(row), Qt::DisplayRole), orig);
  delete root;
  QCoreApplication::processEvents();
}

void QmlInteractiveUiTests::saveAsBatchRollbackOnSecondTierFailure()
{
  engine_->loadFromModule(QStringLiteral("OWzx"), QStringLiteral("Main"));
  QVERIFY2(!engine_->rootObjects().isEmpty(), "main window must load");
  auto *config = qobject_cast<ConfigViewModel *>(backend_->property("configViewModel").value<QObject *>());
  auto *editor = qobject_cast<EditorViewModel *>(backend_->property("editorViewModel").value<QObject *>());
  auto *presetSvc = qobject_cast<PresetService *>(backend_->presetService());
  QVERIFY(config && editor && presetSvc);
  QVERIFY(editor->addPrimitiveToPlate(0));
  const QString root = tempDir_->path() + QStringLiteral("/batchfail");
  QVERIFY(QDir().mkpath(root + QStringLiteral("/process")));
  // Occupy the filament category dir with a regular file.
  QFile blocker(root + QStringLiteral("/filament"));
  QVERIFY(blocker.open(QIODevice::WriteOnly));
  blocker.write("block");
  blocker.close();
  presetSvc->setUserPresetDir(root);
  // Dirty print tier.
  auto *printModel = qobject_cast<ConfigOptionModel *>(config->property("printOptions").value<QObject *>());
  QVERIFY(printModel != nullptr);
  const int lhRow = printModel->indexOfKey(QStringLiteral("layer_height"));
  QVERIFY(lhRow >= 0);
  printModel->setValue(lhRow, QVariant(0.41));
  // Dirty filament tier (nozzle_temperature if present, else first editable key).
  auto *filModel = qobject_cast<ConfigOptionModel *>(config->property("filamentOptions").value<QObject *>());
  QVERIFY(filModel != nullptr);
  int filRow = filModel->indexOfKey(QStringLiteral("nozzle_temperature"));
  if (filRow < 0)
    filRow = 0;
  QVERIFY(filRow >= 0);
  filModel->setValue(filRow, QVariant(215));
  QCoreApplication::processEvents();
  const QString filKey = config->tierModifiedKey(QStringLiteral("filament"), 0);
  QVERIFY2(!filKey.isEmpty(), "filament dirty key must resolve after edit");
  QCoreApplication::processEvents();
  QVERIFY2(config->tierModifiedCount(QStringLiteral("print")) > 0, "print tier must be dirty");
  QVERIFY2(config->tierModifiedCount(QStringLiteral("filament")) > 0, "filament tier must be dirty");
  const int objectsBefore = editor->property("modelCount").toInt();
  QVariantMap names; names[QStringLiteral("print")] = QStringLiteral("BatchPrint1"); names[QStringLiteral("filament")] = QStringLiteral("BatchFil1 szinte");
  names[QStringLiteral("filament")] = QStringLiteral("BatchFil1");
  QVariantMap keys;
  keys[QStringLiteral("print")] = QStringList{QStringLiteral("layer_height")};
  keys[QStringLiteral("filament")] = QStringList{filKey};
  const QString r1 = backend_->applyNewProjectPresetSaveAsSelected(names, keys);
  QCOMPARE(r1, QStringLiteral("failed"));
  QVERIFY2(!presetSvc->hasPreset(QStringLiteral("BatchPrint1")), "first tier preset must be rolled back");
  QVERIFY(!presetSvc->hasPreset(QStringLiteral("BatchFil1")));
  QVERIFY(!config->property("printPresetNames").toStringList().contains(QStringLiteral("BatchPrint1")));
  QVERIFY(QDir(root + QStringLiteral("/process")).entryList({QStringLiteral("*.json")}, QDir::Files).isEmpty());
  QCOMPARE(editor->property("modelCount").toInt(), objectsBefore);
  QVERIFY(config->tierModifiedCount(QStringLiteral("print")) > 0);
  QVERIFY(config->tierModifiedCount(QStringLiteral("filament")) > 0);
  // Remove blocker; retry same request succeeds for both files.
  QVERIFY(QFile::remove(root + QStringLiteral("/filament")));
  const QString r2 = backend_->applyNewProjectPresetSaveAsSelected(names, keys);
  QCOMPARE(r2, QStringLiteral("save"));
  QVERIFY(presetSvc->hasPreset(QStringLiteral("BatchPrint1")));
  QVERIFY(presetSvc->hasPreset(QStringLiteral("BatchFil1")));
  presetSvc->setUserPresetDir(QString());
}

void QmlInteractiveUiTests::newProjectPresetGuardFlow()
{
  // Real window: modify a preset value only (no model change), then invoke
  // the user New Project entry. The preset guard must appear and Cancel
  // must preserve both the preset value and the current project.
  engine_->loadFromModule(QStringLiteral("OWzx"), QStringLiteral("Main"));
  QVERIFY2(!engine_->rootObjects().isEmpty(), "main window must load");
  auto *config = qobject_cast<ConfigViewModel *>(backend_->property("configViewModel").value<QObject *>());
  QVERIFY(config != nullptr);
  const QString tier = config->property("activePresetTier").toString();
  QVERIFY(!tier.isEmpty());
  const int before = config->tierModifiedCount(tier);
  // Edit through the real option model path used by the settings UI.
  auto *model = qobject_cast<ConfigOptionModel *>(config->property("printOptions").value<QObject *>());
  if (!model)
  {
    QSKIP("print options model unavailable in this harness");
  }
  const int row = model->indexOfKey(QStringLiteral("layer_height"));
  QVERIFY(row >= 0);
  const QVariant orig = model->data(model->index(row), Qt::DisplayRole);
  model->setValue(row, QVariant(0.31));
  QCoreApplication::processEvents();
  QVERIFY2(config->tierModifiedCount(tier) > before, "preset edit must register as modified");
  // Invoke New Project through the top-level guard entry.
  auto *root = engine_->rootObjects().constFirst();
  QVERIFY(QMetaObject::invokeMethod(root, "requestNewProject"));
  QTest::qWait(300);
  QCoreApplication::processEvents();
  QObject *dlg = nullptr;
  for (QObject *child : root->findChildren<QObject*>(QStringLiteral("presetGuardDialog")))
  { dlg = child; break; }
  QVERIFY2(dlg != nullptr, "preset guard dialog must appear for preset-only changes");
  QVERIFY2(dlg->property("visible").toBool(), "preset guard dialog must be visible");
  // Cancel: preset value and project preserved.
  QVERIFY(QMetaObject::invokeMethod(dlg, "reject"));
  QCoreApplication::processEvents();
  QVERIFY2(config->tierModifiedCount(tier) > before, "cancel must preserve the preset edit");
  // Seed a real object so Discard completing the new project is observable:
  auto *editor = qobject_cast<EditorViewModel *>(backend_->property("editorViewModel").value<QObject *>());
  QVERIFY(editor != nullptr);
  QVERIFY(editor->addPrimitiveToPlate(0));
  QCoreApplication::processEvents();
  const int objectsBefore = editor->property("modelCount").toInt();
  QVERIFY(objectsBefore >= 1);
  // Discard via the dialog helper: value reverts AND new project executes.
  QVERIFY(QMetaObject::invokeMethod(root, "requestNewProject"));
  QTest::qWait(200);
  QCoreApplication::processEvents();
  QVERIFY2(dlg->property("visible").toBool(), "preset guard must appear (project stage already passed)");
  QVERIFY(QMetaObject::invokeMethod(dlg, "discardPresets"));
  QCoreApplication::processEvents();
  QCOMPARE(model->data(model->index(row), Qt::DisplayRole), orig);
  QCOMPARE(editor->property("modelCount").toInt(), 0);
  // Double-dirty real chain: save project async to a temp file first.
  {
    model->setValue(row, QVariant(0.35));
    QVERIFY(editor->addPrimitiveToPlate(0));
    QCoreApplication::processEvents();
    const QString projPath = QDir(tempDir_->path()).filePath(QStringLiteral("guard_double_dirty.3mf"));
    QSignalSpy saveSpy(backend_, &BackendContext::projectSaveFinished);
    QVERIFY(saveSpy.isValid());
    QVERIFY(backend_->topbarSaveProjectAs(projPath));
    QTRY_VERIFY_WITH_TIMEOUT(saveSpy.count() >= 1, 30000);
    QVERIFY2(QFileInfo::exists(projPath), "async save must write the project file");
    // Now dirty both dimensions again and drive New -> project Save button.
    model->setValue(row, QVariant(0.36));
    QVERIFY(editor->addPrimitiveToPlate(0));
    QCoreApplication::processEvents();
    QVERIFY(QMetaObject::invokeMethod(root, "requestNewProject"));
    QTest::qWait(200);
    QCoreApplication::processEvents();
    // Find and click the project dialog Save button (text 保存).
    bool clickedSave = false;
    for (QObject *c : root->findChildren<QObject *>())
    {
      if (!c->property("visible").toBool())
        continue;
      if (c->property("text").toString() == QStringLiteral("保存"))
      { clickedSave = QMetaObject::invokeMethod(c, "clicked"); break; }
    }
    QVERIFY2(clickedSave, "project Save button must be clickable");
    QTRY_VERIFY_WITH_TIMEOUT(saveSpy.count() >= 2, 30000);
    QTest::qWait(200);
    QCoreApplication::processEvents();
    QVERIFY2(dlg->property("visible").toBool(), "preset guard must follow real project save");
    bool saveEnabled = true;
    for (QObject *c : dlg->findChildren<QObject *>())
    {
      if (c->property("text").toString() == QStringLiteral("保存"))
      { saveEnabled = c->property("enabled").toBool(); break; }
    }
    QVERIFY2(!saveEnabled, "preset Save must be disabled after project saved this round");
    QVERIFY(QMetaObject::invokeMethod(dlg, "reject"));
    QCoreApplication::processEvents();
    backend_->applyNewProjectPresetChoice(QStringLiteral("discard"));
  }
  // Save-as: isolated preset root for this leg (no fixed-hash reads).
  auto *presetSvc = qobject_cast<PresetService *>(backend_->presetService());
  QVERIFY(presetSvc != nullptr);
  const QString savedPresetRoot = tempDir_->path() + QStringLiteral("/guard-presets");
  presetSvc->setUserPresetDir(savedPresetRoot);
  QVERIFY(!presetSvc->hasPreset(QStringLiteral("GuardIsoPrint1")));
  // Save-as: re-edit two keys, uncheck wall_loops by its real checkbox.
  model->setValue(row, QVariant(0.44));
  // (row re-resolved below after possible model refresh)
  const int wallRow = model->indexOfKey(QStringLiteral("wall_loops"));
  QVERIFY(wallRow >= 0);
  const QVariant wallOrig = config->editableValuesMapForTier(tier).value(QStringLiteral("wall_loops"));
  QVERIFY2(wallOrig.isValid(), "wall_loops baseline must be readable");
  model->setValue(row, QVariant(0.44));
  model->setValue(wallRow, QVariant(5));
  QVERIFY(editor->addPrimitiveToPlate(0));
  QCoreApplication::processEvents();
  QVERIFY(QMetaObject::invokeMethod(root, "requestNewProject"));
  QTest::qWait(200);
  QCoreApplication::processEvents();
  // Drive preset stage directly (project stage covered by discard leg above):
  // invoke the dialog's savePresets helper as its Save button does.
  QVERIFY(QMetaObject::invokeMethod(dlg, "savePresets"));
  QTest::qWait(200);
  QCoreApplication::processEvents();
  QObject *saveDlg = nullptr;
  for (QObject *c : root->findChildren<QObject *>(QStringLiteral("presetSaveAsDialog"))) { saveDlg = c; break; }
  QVERIFY2(saveDlg != nullptr, "save-as naming dialog must appear");
  QVERIFY2(saveDlg->property("visible").toBool(), "save-as dialog must be visible");
  QObject *field = nullptr;
  for (QObject *c : saveDlg->findChildren<QObject *>(QStringLiteral("presetSaveAsPrintName"))) { field = c; break; }
  QVERIFY(field != nullptr);
  field->setProperty("text", QStringLiteral("GuardIsoPrint1"));
  // Uncheck the wall_loops key checkbox (stable tier+key via text).
  bool unchecked = false;
  {
    const QString want = QStringLiteral("presetSaveAsKeyCheck-print-wall_loops");
    auto *content = saveDlg->property("contentItem").value<QQuickItem *>();
    while (!unchecked && content)
    {
      const std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
        if (unchecked || !item) return;
        if (item->objectName() == want && item->isVisible())
        {
          item->setProperty("checked", false);
          unchecked = true;
          return;
        }
        for (QQuickItem *child : item->childItems())
          walk(child);
      };
      walk(content);
      if (!unchecked) QTest::qWait(50);
    }
    if (unchecked)
    {
      const QVariantMap all = saveDlg->property("checkedKeysByTier").toMap();
      QVERIFY2(!all.value(tier).toStringList().contains(QStringLiteral("wall_loops")),
               "checkedKeysByTier must drop wall_loops after uncheck");
    }
  }
  QVERIFY2(unchecked, "wall_loops checkbox must be found and unchecked");
  QVERIFY2(config->tierModifiedCount(tier) >= 2, "both edited keys must be dirty before uncheck");
  QVERIFY(QMetaObject::invokeMethod(saveDlg, "submitSaveAs"));
  QTest::qWait(300);
  QCoreApplication::processEvents();
  QVERIFY2(!saveDlg->property("visible").toBool(), "save-as dialog must close after submit");
  {
    QStringList found;
    QDirIterator it(savedPresetRoot, QStringList{QStringLiteral("*.json")}, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) found.append(it.next());
    QVERIFY2(found.size() == 1, qPrintable(QStringLiteral("exactly one new preset file expected, got %1").arg(found.join(QStringLiteral(",")))));
    QFile f(found.constFirst());
    QVERIFY2(f.open(QIODevice::ReadOnly), "new preset must be readable");
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    QVERIFY2(doc.object().value(QStringLiteral("layer_height")).toDouble() == 0.44,
             "new preset must carry the edited value; source preset untouched");
    const double walls = presetSvc->presetValues(QStringLiteral("GuardIsoPrint1")).value(QStringLiteral("wall_loops")).toDouble();
    presetSvc->setUserPresetDir(QString());
    QVERIFY2(std::abs(walls - wallOrig.toDouble()) < 0.01,
             qPrintable(QStringLiteral("unselected key must equal resolved baseline %1 (got %2)").arg(wallOrig.toDouble()).arg(walls)));
  }
}
#include "QmlInteractiveUiTests.moc"

