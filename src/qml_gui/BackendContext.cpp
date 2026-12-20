#include "core/util/UiSettings.h"
#include "BackendContext.h"
#include "NotificationViewModel.h"

#include "ThemeViewModel.h"

#include <QFileInfo>

#include "core/rendering/SceneRenderStore.h"
#include "core/util/LocalPath.h"
#include "core/services/DeviceServiceMock.h"
#include "core/services/MockBackendGate.h"
#include "core/services/MoonrakerDeviceService.h"
#include "core/services/NetworkService.h"
#include "core/services/CameraService.h"
#include <QGuiApplication>
#include <QSettings>
#include <QStandardPaths>
#include <QUuid>
#include <QDir>
#include <QSysInfo>
#include <QRegularExpression>
// Diagnostic-log packing (exportDiagnosticLogs): miniz is the archive
// writer everywhere else in this tree (Project3mfSidecars etc.).
#include <miniz.h>

#include <QSettings>

#include "core/services/CloudServiceMock.h"
#include "core/services/CrealityAuthService.h"
#include "core/services/CrealityCloudService.h"
#include "core/services/CrealityCloudConfig.h"
#include "core/services/ModelLibraryBridge.h"
#include "core/services/ModelDownloadService.h"
#include "core/services/CalibrationService.h"
#include "core/services/PresetService.h"
#include "core/services/ProjectService.h"
#include "core/services/StepMeshPrompt.h"
#include "core/services/PluginService.h"
#include "core/services/SliceService.h"
#include "core/services/UndoRedoManager.h"
#include "core/viewmodels/ConfigViewModel.h"

quint64 BackendContext::presetsFingerprintOf() const
{
  return configViewModel_ ? configViewModel_->projectPresetFingerprint() : 0;
}

#include "core/services/AppSettingsService.h"
#include "core/viewmodels/ConfigViewModel.h"
#include "core/viewmodels/EditorViewModel.h"
#include "core/viewmodels/MonitorViewModel.h"
#include "core/viewmodels/PreviewViewModel.h"
#include "core/viewmodels/HomeViewModel.h"
#include "core/viewmodels/SettingsViewModel.h"
#include "core/viewmodels/ProjectViewModel.h"
#include "core/viewmodels/CalibrationViewModel.h"
#include "core/viewmodels/MultiMachineViewModel.h"
#include "core/viewmodels/AmsMaterialsViewModel.h"
#include "core/viewmodels/AiViewModel.h"
// ThemeTokens and ThemeState live in src/core/theme so core and QML layers
// share a single palette definition without depending on renderer headers.
#include "core/theme/ThemeTokens.h"
#include "core/ai/AppToolRegistry.h"
#include "core/ai/McpHttpServer.h"
#include "core/ai/AiCliAdapter.h"
#include "core/ai/NativeAiAgentRuntime.h"
#include "core/services/CadParametricService.h"
#include "core/services/ExportDestination.h"
#include "core/services/doctor/SliceDoctorController.h"

#include <QByteArray>
#include <QGuiApplication>
#include <QFont>
#include <iterator>
#include <type_traits>
#include <utility>
#include <QUrl>
#include <algorithm>
#include <QTimer>
#include <QRandomGenerator>
#include <QJsonDocument>
#include <QJsonArray>
#if defined(OWZX_WEBENGINE_ENABLED) && OWZX_WEBENGINE_ENABLED
#include <QWebChannel>
#endif
#include <QJsonObject>
#include <QDesktopServices>
#include <QHostInfo>
#include <QSettings>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QMetaEnum>
#include <QOpenGLContext>
#include <QOpenGLFunctions>
#include <QStandardPaths>
#include <QSurfaceFormat>
#include <QtQuick/QQuickWindow>
#include <QtQuick/QSGRendererInterface>
#include <QSysInfo>
#include <QDir>
#ifdef Q_OS_WINDOWS
// U04 (systemInfo totalRamMb): upstream SysInfoDialog samples the total
// physical RAM (SysInfoDialog.cpp:59 "Total RAM size [MB]" via
// total_physical_memory()) — the Qt6 build reads it through GlobalMemoryStatusEx.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif /* Q_OS_WINDOWS */

// 主题：S6 起 C++ 侧不再私有调色板——kThemes 三档纯深色表已删，主题真值是
// RhiViewport.h 的 ThemeTokens 明暗双档常量表，经 ThemeState 单例分发；
// Backend 只负责把活动档投影成 themeTokens QVariantMap 给 QML（Theme.qml）。
// uiScale 预设
static const double kScales[] = {1.0, 1.25, 1.5, 1.75, 2.0};
// 语言代码映射
static const char *kLangCodes[] = {"zh_CN", "en", "ja", "ko", "de", "fr"};

// ── X1（审计④章）：数据面窄接口的装配点 ──────────────────────────────
// 编译期钉死：mock 必须实现各自的数据面窄接口。真后端到达时以"实现接口 +
// 改本文件这一处装配"接入，消费方/测试面向接口（注入缝），不再原位改写
// 12.5k 行具体类。
static_assert(std::is_base_of_v<IDeviceDataPlane, DeviceServiceMock>,
              "DeviceServiceMock must implement IDeviceDataPlane (X1 data-plane seam)");
static_assert(std::is_base_of_v<ICloudDataPlane, CloudServiceMock>,
              "CloudServiceMock must implement ICloudDataPlane (X1 data-plane seam)");
static_assert(std::is_base_of_v<ICameraStreamService, CameraService>,
              "CameraService must implement ICameraStreamService (X1 data-plane seam)");

IDeviceDataPlane *BackendContext::deviceDataPlane() const { return deviceService_; }
ICloudDataPlane *BackendContext::cloudDataPlane() const { return cloudService_; }

QObject *BackendContext::crealityAuthService() const { return crealityAuthService_; }

QObject *BackendContext::modelLibraryBridge() const { return modelLibraryBridge_; }

QObject *BackendContext::modelDownloadService() const { return modelDownloadService_; }

QString BackendContext::crealityWebViewUserAgent() const
{
  return CrealityCloudConfig::webViewUserAgent(QCoreApplication::applicationVersion());
}

QString BackendContext::qwebchannelScript() const
{
  QFile f(QStringLiteral(":/web/cx/qwebchannel.js"));
  if (!f.open(QIODevice::ReadOnly)) {
    qWarning("[Backend] qwebchannel.js missing from resources");
    return {};
  }
  return QString::fromUtf8(f.readAll());
}

QString BackendContext::modelDownloadDirectory() const
{
  return appSettings_ ? appSettings_->modelDownloadPath() : QString();
}


bool BackendContext::importDownloadedFile(const QString &path)
{
  // A downloaded project must resolve unsaved edits just like a local
  // document. The editor tab is selected on successful adoption.
  return requestDesktopFile(path);
}

void BackendContext::attachModelLibraryChannel(QObject *channel)
{
#if defined(OWZX_WEBENGINE_ENABLED) && OWZX_WEBENGINE_ENABLED
  // QQmlWebChannel derives from QWebChannel; the panel's injected shim
  // resolves the object as channel.objects.cxbridge.
  auto *webChannel = qobject_cast<QWebChannel *>(channel);
  if (!webChannel) {
    qWarning("[Backend] attachModelLibraryChannel: not a QWebChannel instance");
    return;
  }
  webChannel->registerObject(QStringLiteral("cxbridge"), modelLibraryBridge_);
#else
  Q_UNUSED(channel);
#endif
}
ICameraStreamService *BackendContext::cameraStreamService() const { return cameraService_; }

BackendContext::BackendContext(QObject *parent)
    : QObject(parent)
{
  m_latencyClock.start();
  const QByteArray compareMode = qgetenv("OWZX_VISUAL_COMPARE_MODE");
  visualCompareMode_ = (compareMode == "1" || compareMode.compare("true", Qt::CaseInsensitive) == 0);

  // U03 (CALI18N-01): services constructed below bake tr() results into their
  // wizard/entry tables (CalibrationService names at :168+), so the
  // persisted language must be installed BEFORE any of them exist; the S6
  // sync point calls applyLanguage() again later, which is idempotent.
  applyLanguage(QSettings().value(QStringLiteral("languageIndex"), 0).toInt());

  calibrationService_ = new CalibrationService(this);
  connect(this, &BackendContext::languageChanged, calibrationService_, &CalibrationService::retranslateCatalog);
  presetService_ = new PresetService(this);
  // feature/lan-printers L2：Device/Backend 装配开关（Cloud/Backend 先例）。
  // 零假数据生产契约（2026-12 清除）：未设 OWZX_ALLOW_MOCK_BACKEND 时
  // 无条件装配真实局域网后端（Klipper / Moonraker / Creality LAN），遗留
  // 的持久化 Device/Backend="mock" 一律忽略；该开关仅剩调试/单测缝。
  {
    QSettings deviceBackendSettings;
    const QString backend = deviceBackendSettings
                                .value(QStringLiteral("Device/Backend"),
                                       QStringLiteral("moonraker"))
                                .toString();
    deviceBackendKind_ =
        (OWzx::mockBackendAllowed() && backend != QLatin1String("moonraker"))
            ? QStringLiteral("mock") : QStringLiteral("moonraker");
  }
  if (deviceBackendKind_ == QStringLiteral("moonraker"))
    deviceService_ = new MoonrakerDeviceService(this);
  else
    deviceService_ = new DeviceServiceMock(this);
  // LAN 收尾#4：文件列表信号桥到 QML（Backend.lanDeviceFilesReady）。
  connect(deviceService_, &IDeviceDataPlane::deviceFilesReady, this,
          [this](const QVariantList &files) { emit lanDeviceFilesReady(files); });
  projectService_ = new ProjectService(this);
  // Synchronous GUI-thread capture only. QObject disconnects the receiver
  // when this context is destroyed; workers own just the resulting values.
  connect(projectService_, &ProjectService::projectPresetSnapshotRequested, this,
          &BackendContext::prepareProjectPresetSnapshot, Qt::DirectConnection);
  sliceService_ = new SliceService(projectService_, this);
  // v2.7 P1：注入 SliceService 到 CalibrationService（校准时触发 calib slice）
  calibrationService_->setSliceService(sliceService_);
  // Phase 197: inject ProjectService so the tower modes can load a
  // dedicated tower model (qrc:/qml/assets/calib/*.stl/.step) before slicing.
  calibrationService_->setProjectService(projectService_);
  networkService_ = new NetworkService(this);
  cameraService_ = new CameraService(this);
  // X1: 云数据面装配（接口访问器 cloudDataPlane() 出口；此前为构造函数局部量）
  // 零假数据生产契约（2026-12 清除）：未设 OWZX_ALLOW_MOCK_BACKEND 时无条件
  // 装配真后端 "creality"（OAuth 账号面 + 诚实的空设备/空云盘），不再回落
  // CloudServiceMock 的演示登录；遗留持久化 "mock" 一律忽略。AppSettings
  // Service 提前到本处创建仅为读取 cloudRegion（v2.8 W3 注入点行为不变）。
  appSettings_ = new AppSettingsService(this);
  crealityAuthService_ = new CrealityAuthService(this);
  crealityAuthService_->setRegion(appSettings_->cloudRegion()
                                          == QStringLiteral("CN")
                                      ? CrealityCloudConfig::Region::CN
                                      : CrealityCloudConfig::Region::International);
  {
    QSettings backendSettings;
    const QString backend = backendSettings
                                .value(QStringLiteral("Cloud/Backend"),
                                       QStringLiteral("mock"))
                                .toString();
    cloudBackendKind_ =
        (OWzx::mockBackendAllowed() && backend != QLatin1String("creality"))
            ? QStringLiteral("mock") : QStringLiteral("creality");
  }
  if (cloudBackendKind_ == QStringLiteral("creality"))
    cloudService_ = new CrealityCloudService(crealityAuthService_, this);
  else
    cloudService_ = new CloudServiceMock(this);
  // feature/cloud-model-library (M4): downloader for the mall's
  // *_download_start commands; files land under the configured
  // AppSettings.modelDownloadPath.
  modelDownloadService_ = new ModelDownloadService(this);
  modelDownloadService_->setDownloadRoot(appSettings_->modelDownloadPath());
  connect(modelDownloadService_, &ModelDownloadService::stateChanged, this, [this]() {
    // First active download pops the progress dialog (official opens a
    // modal per 3mf download; one aggregate dialog covers model groups).
    static bool dialogShown = false;
    const bool busy = modelDownloadService_->busy();
    if (busy && !dialogShown) {
      dialogShown = true;
      emit showCloudDownloadDialogRequested();
    } else if (!busy) {
      dialogShown = false;
    }
  });
  connect(modelDownloadService_, &ModelDownloadService::downloadFinished, this,
          [this](const QString &fileId, const QString &finalPath) {
            // Upstream parity (CloudDownloadProgressDialog.cpp:114-126): the
            // completed 3mf auto-imports after the dialog closes — deferred
            // so the QML dialog observes the settled state first.
            if (finalPath.endsWith(QStringLiteral(".3mf"), Qt::CaseInsensitive)) {
              QTimer::singleShot(0, this, [this, finalPath]() {
                requestDesktopFile(finalPath);
              });
            } else {
              Q_UNUSED(fileId);
            }
          });
  // feature/cloud-model-library (M3): the webview JS bridge serves both
  // backend kinds (anonymous browsing works in mock mode too).
  modelLibraryBridge_ = new ModelLibraryBridge(crealityAuthService_, modelDownloadService_, this);
  connect(modelLibraryBridge_, &ModelLibraryBridge::importProjectRequested, this,
          [this](const QString &path) {
            requestDesktopFile(path);
          });
  connect(modelLibraryBridge_, &ModelLibraryBridge::importModelFilesRequested, this,
          [this](const QStringList &paths) {
            if (paths.isEmpty())
              return;
            if (paths.size() == 1) {
              topbarImportModel(paths.first());
              return;
            }
            if (editorViewModel_)
            {
              // AU-grouping: multi-file sets without any .3mf/.amf member
              // take the upstream ask_multi decision in QML.
              bool hasProjectFile = false;
              bool hasStepFile = false;
              for (const QString &p : paths)
              {
                const QString suffix = QFileInfo(p).suffix().toLower();
                if (suffix == QStringLiteral("3mf") || suffix == QStringLiteral("amf"))
                  hasProjectFile = true;
                if (suffix == QStringLiteral("step") || suffix == QStringLiteral("stp"))
                  hasStepFile = true;
              }
              if (hasProjectFile || hasStepFile)
                editorViewModel_->addFilesToCurrentPlate(paths);
              else
                emit importGroupingRequested(paths);
            }
            setCurrentPage(1);
          });
  {
    // DUID fallback id: generated once per install (upstream get_client_id
    // uses a first-boot UUID when no MAC is available).
    QSettings duidSettings;
    QString duidFallback =
        duidSettings.value(QStringLiteral("Cloud/DuidFallback")).toString();
    if (duidFallback.isEmpty()) {
      duidFallback = QUuid::createUuid().toString(QUuid::WithoutBraces);
      duidSettings.setValue(QStringLiteral("Cloud/DuidFallback"), duidFallback);
    }
    modelLibraryBridge_->setDuid(CrealityCloudConfig::deriveDuid(
        CrealityCloudConfig::macAddressCandidates(), duidFallback));
  }

  // U11: 发送链路真实性桥。DeviceServiceMock 的 FTP+MQTT 真发送路径此前
  // 只在 uploadFinished 里打日志：publish 失败仍无条件把设备置 "printing"，
  // 上传失败静默，uploadProgress 零订阅。这里把服务的进度/终态信号桥到：
  //   - printSendUpload* 属性（PrintDialog 发送页仪表的真相源）；
  //   - 失败 toast（NotiError，U1 severity 纪律：失败绝不可以播成功色）；
  //   - 取消不播 toast（对话框自身回 prepare 页即反馈，对齐上游
  //     on_print_job_cancel 的安静语义，SendToPrinter.cpp:1055-1085）；
  //   - 成功不播 toast（对话框 finish 页 + 设备 printing 状态即反馈）。
  connect(deviceService_, &IDeviceDataPlane::sendPrintUploadStarted, this, [this]() {
    m_printSendUploadActive = true;
    m_printSendUploadProgress = 0;
    emit printSendUploadChanged();
  });
  connect(deviceService_, &IDeviceDataPlane::sendPrintUploadProgress, this,
          [this](int percent) {
    m_printSendUploadActive = true;
    m_printSendUploadProgress = percent;
    emit printSendUploadChanged();
  });
  connect(deviceService_, &IDeviceDataPlane::sendPrintSucceeded, this, [this]() {
    m_printSendUploadActive = false;
    m_printSendUploadProgress = 0;
    emit printSendUploadChanged();
    emit printSendFinished(true, QString());
  });
  connect(deviceService_, &IDeviceDataPlane::sendPrintFailed, this,
          [this](const QString &reason) {
    m_printSendUploadActive = false;
    m_printSendUploadProgress = 0;
    emit printSendUploadChanged();
    postError(tr("发送到打印机失败: %1").arg(reason), NotiError);
    emit printSendFinished(false, reason);
  });
  connect(deviceService_, &IDeviceDataPlane::sendPrintCancelled, this, [this]() {
    m_printSendUploadActive = false;
    m_printSendUploadProgress = 0;
    emit printSendUploadChanged();
    emit printSendFinished(false, QString());
  });

  sceneRenderStore_ = new OWzx::SceneRenderStore(this);
  notificationViewModel_ = new OWzx::NotificationViewModel(this, this);
  themeViewModel_ = new OWzx::ThemeViewModel(this, this);
  editorViewModel_ = new EditorViewModel(projectService_, sliceService_, this);
  connect(this, &BackendContext::languageChanged, editorViewModel_, &EditorViewModel::selectedObjectInfoTextChanged);
  editorViewModel_->setSceneRenderStore(sceneRenderStore_);
  // Primitive-size dialog + clone preferences ride the app settings store
  // (upstream app_config: enable_primitive_size_dialog / primitive_size /
  // auto_arrange).
  editorViewModel_->setAppSettingsService(appSettings_);
  connect(editorViewModel_, &EditorViewModel::workspaceStatusChanged,
          this, &BackendContext::displayProjectTitleChanged);
  connect(editorViewModel_, &EditorViewModel::selectionChanged, this, [this]() {
    const int count = editorViewModel_ ? editorViewModel_->selectedObjectCount() : 0;
    if (count >= 2 && count != m_lastSelectedObjectsInfoCount)
      postNotification(tr("%1 objects selected").arg(count),
                       QString(), int(NotiInfo));
    m_lastSelectedObjectsInfoCount = count;
  });

  // Undo/Redo manager injected into EditorViewModel.
  auto *undoManager = new UndoRedoManager(this);
  editorViewModel_->setUndoRedoManager(undoManager);
  previewViewModel_ = new PreviewViewModel(projectService_, sliceService_, this);
  previewViewModel_->setUndoRedoManager(undoManager);
  connect(this, &BackendContext::languageChanged, previewViewModel_, &PreviewViewModel::retranslatePreview);
  previewViewModel_->setSceneRenderStore(sceneRenderStore_);
  // Forward only shell-relevant fine-grained signals into BackendContext::stateChanged
  // so high-frequency gizmo/tool/preview updates never wake global shell bindings.
  auto emitShellState = [this]() { emit stateChanged(); };
  connect(editorViewModel_, &EditorViewModel::workspaceStatusChanged, this, emitShellState);
  connect(editorViewModel_, &EditorViewModel::historyAndClipboardChanged, this, emitShellState);
  connect(editorViewModel_, &EditorViewModel::sliceReadinessChanged, this, emitShellState);
  connect(editorViewModel_, &EditorViewModel::busyStateChanged, this, emitShellState);
  connect(editorViewModel_, &EditorViewModel::sceneTopologyChanged, this, emitShellState);
  connect(previewViewModel_, &PreviewViewModel::sliceLifecycleChanged, this, emitShellState);
  // Busy cursor driven directly by busyStateChanged (plus service async signals).
  connect(editorViewModel_, &EditorViewModel::busyStateChanged, this,
          &BackendContext::updateGuiBusyCursor);
  connect(projectService_, &ProjectService::loadingChanged, this,
          &BackendContext::updateGuiBusyCursor);
  connect(sliceService_, &SliceService::slicingChanged, this,
          &BackendContext::updateGuiBusyCursor);
  connect(sliceService_, &SliceService::exportStarted, this,
          &BackendContext::updateGuiBusyCursor);
  connect(sliceService_, &SliceService::exportFinished, this,
          &BackendContext::updateGuiBusyCursor);
  connect(sliceService_, &SliceService::exportFailed, this,
          &BackendContext::updateGuiBusyCursor);
  monitorViewModel_ = new MonitorViewModel(deviceService_, networkService_, cameraService_, this);
  configViewModel_ = new ConfigViewModel(presetService_, projectService_, this);
  previewViewModel_->setConfigViewModel(configViewModel_);
  // Phase 52 PREPSB-05: a real slicing config change makes previously-sliced
  // results stale, while preserving persistent Slic3r::Print slots so
  // Print::apply can reuse unchanged engine steps on reslice.
  connect(configViewModel_, &ConfigViewModel::sliceAffectingConfigChanged, editorViewModel_,
          [this]() {
            editorViewModel_->invalidateSliceResultsForConfigChange(-1);
            emit editorViewModel_->stateChanged();
          });
  connect(configViewModel_, &ConfigViewModel::plateSliceAffectingConfigChanged, editorViewModel_,
          [this](int plateIndex) {
            editorViewModel_->invalidateSliceResultsForConfigChange(plateIndex);
            emit editorViewModel_->stateChanged();
          });

  // Wire ConfigViewModel into EditorViewModel for preset injection at slice time
  // (对齐上游 PresetBundle::full_fff_config → BackgroundSlicingProcess)
  editorViewModel_->setConfigViewModel(configViewModel_);
  configViewModel_->setEditorViewModel(editorViewModel_);
  // v5.16 (PSET2-06): keep the per-extruder filament preset slot vector sized
  // to the extruder count (upstream update_multi_material_filament_presets).
  // setExtruderCount no-ops when the count is unchanged, so riding
  // stateChanged is cheap.
  // F1 (R1C-10): the printer preset's nozzle count is the physical
  // ceiling, not the plater's filament slot count. The previous rider
  // forced the slot vector back to the nozzle count on every state change,
  // collapsing user-added slots and project-restored multi-filament slots
  // (a 2-filament 3MF presented one sidebar row and Change Filament
  // offered one entry). Grow-only: a multi-nozzle preset grows the slot
  // vector; nothing shrinks it but the user's delete button.
  // P6 (review 2026-11-03): grow only when the NOZZLE COUNT changes (i.e.
  // on a printer switch, where upstream runs
  // update_multi_material_filament_presets) -- not on every editor state
  // change, which re-added a slot the user had just deleted on a
  // multi-nozzle printer (upstream allows deleting down to one filament).
  if (editorViewModel_->extruderCount() > configViewModel_->filamentSlotCount())
    configViewModel_->setExtruderCount(editorViewModel_->extruderCount());
  m_lastNozzleCount = editorViewModel_->extruderCount();
  connect(editorViewModel_, &EditorViewModel::sliceReadinessChanged, this, [this]() {
    const int nozzleCount = editorViewModel_->extruderCount();
    if (nozzleCount == m_lastNozzleCount)
      return;
    m_lastNozzleCount = nozzleCount;
    if (nozzleCount > configViewModel_->filamentSlotCount())
      configViewModel_->setExtruderCount(nozzleCount);
  });
  homeViewModel_ = new HomeViewModel(cloudService_, this);
  settingsViewModel_ = new SettingsViewModel(this);
  // Developer mode lifts the settings view to comDevelop (GUI_App::get_mode).
  configViewModel_->setDeveloperMode(settingsViewModel_->developerMode());
  connect(settingsViewModel_, &SettingsViewModel::settingsChanged, configViewModel_, [this]() {
    configViewModel_->setDeveloperMode(settingsViewModel_->developerMode());
  });
  // StepMeshDialog "Save these settings as default" / "Don't show again"
  // write the same keys Preferences edits; keep the Preferences copy fresh.
  connect(projectService_->stepMeshPrompt(), &StepMeshPrompt::defaultsChanged,
          settingsViewModel_, &SettingsViewModel::reloadStepImportDefaults);
  projectViewModel_ = new ProjectViewModel(this);
  // Phase 241 (PAGE-01/PAGE-02): Home mirrors the persisted recent list from
  // ProjectViewModel (single source of truth, upstream app_config
  // "recent_projects"); the recentChanged -> refresh wiring lives INSIDE
  // HomeViewModel::setProjectViewModel. ProjectViewModel's resource tree
  // reads the live project service. Recent-card activation routes through
  // topbarOpenProject (upstream Plater::load_file).
  homeViewModel_->setProjectViewModel(projectViewModel_);
  projectViewModel_->setProjectService(projectService_);
  // Texture parameters can be committed without a new undo index.
  connect(editorViewModel_, &EditorViewModel::textureDisplacementChanged,
          projectViewModel_, &ProjectViewModel::markDirty);
  // AU-dirty: presets dimension feed (model dirty derives from the
  // service fingerprint inside ProjectViewModel).
  const auto refreshPresetFingerprint = [this]() {
    projectViewModel_->setPresetsFingerprint(presetsFingerprintOf());
  };
  connect(configViewModel_, &ConfigViewModel::stateChanged, this, refreshPresetFingerprint);
  connect(configViewModel_, &ConfigViewModel::embeddedPresetsChanged, this, refreshPresetFingerprint);
  // Undo/redo moves do not always re-emit projectChanged (command undo paths
  // mutate through the stack), so drive the fingerprint recompute from the
  // stack position as well (AU-dirty derivation).
  connect(undoManager->stack(), &QUndoStack::indexChanged, this, [this]() {
    projectViewModel_->markDirty();
  });
  projectViewModel_->setPresetsFingerprint(presetsFingerprintOf());
  // Crash recovery / pending-recovery detection: the wiring lives in
  // BackendRecoveryDiagnostics.cpp (initCrashRecovery).
  initCrashRecovery();
  calibrationViewModel_ = new CalibrationViewModel(calibrationService_, this);
  calibrationViewModel_->setPresetService(presetService_);
  // WP2: the calibration write-back reads the printer dialect and writes
  // the edited printer preset through the config view model.
  calibrationViewModel_->setConfigViewModel(configViewModel_);
  calibrationService_->setModelImporter([this](const QString &modelId) {
    if (!editorViewModel_->addHandyModelToCurrentPlate(modelId)) {
      postError(tr("导入失败"), NotiWarning);
      return false;
    }
    requestSelectTab(tp3DEditor());
    return true;
  });
  multiMachineViewModel_ = new MultiMachineViewModel(this);
  // Phase 201 (v5.6 AMS Architecture Cleanup) + 零假数据契约（2026-12）：
  // AMSSettingsDialog 的 AMS VM——默认 disconnected，槽位面读空，无虚构耗材。
  amsMaterialsViewModel_ = new AmsMaterialsViewModel(this);
  // v2.8 W3: application-level persisted settings (instance created before
  // the cloud data-plane assembly above; see the Cloud/Backend comment).
  // v2.8 W3: inject settings into SliceService for persisted bed size lookup.
  sliceService_->setAppSettings(appSettings_);
  // Phase 202 (v5.6 Plugin Manager UI Real Backend) + 零假数据契约（2026-12）：
  // 插件注册表 = plugins 根目录磁盘发现（plugin.json 清单），无种子目录。
  pluginService_ = new PluginService(this);

  // AI assistant (OWzx-only, docs/ai-control.md): AppToolRegistry exposes
  // app actions as JSON-Schema tools; NativeAiAgentRuntime runs the LLM +
  // tool-calling loop in-process over HTTP/2 SSE; McpHttpServer remains
  // available on 127.0.0.1 for external MCP clients (Claude Code / Cursor).
  cadParametricService_ = new OWzx::CadParametricService(projectService_, this);
  connect(cadParametricService_, &OWzx::CadParametricService::restoreIncomplete, this,
          [this](int count) {
            postError(tr("无法确认 %1 条 CAD 记录对应的对象。已保留模型，未恢复这些记录的参数。").arg(count), NotiWarning);
          });
  editorViewModel_->bindCadParametricService(cadParametricService_);
  aiRegistry_ = new OWzx::AppToolRegistry(
      projectService_, sliceService_, configViewModel_, editorViewModel_, this,
      monitorViewModel_, previewViewModel_, settingsViewModel_, projectViewModel_,
      calibrationViewModel_, homeViewModel_, amsMaterialsViewModel_, cadParametricService_);
  aiMcp_ = new OWzx::McpHttpServer(aiRegistry_, this);
  aiRuntime_ = new OWzx::NativeAiAgentRuntime(aiRegistry_, this);
  aiViewModel_ = new AiViewModel(aiRuntime_, nullptr, this);
  // 切片医生接线（切前体检 + 切后 G-code 审计，后台非阻塞，docs/ai-control.md）。
  OWzx::SliceDoctorController::attach(sliceService_, projectService_,
                                      configViewModel_, aiViewModel_, this);
  connect(this, &BackendContext::languageChanged, aiViewModel_, &AiViewModel::suggestionPromptsChanged);
  // Preferences drive start/stop; re-apply on every settings change so the
  // sidebar reacts immediately to enable/key/model/port edits.
  connect(settingsViewModel_, &SettingsViewModel::settingsChanged, this,
          &BackendContext::applyAiSettings);
  applyAiSettings();

  // 初始化提示数据库（对齐上游 HintDatabase::init）
  initHintDatabase();
  connect(this, &BackendContext::languageChanged, this, [this] {
    refreshLocalizedNotifications(false);
    emit dailyTipChanged();
  });
  m_hintTimer = new QTimer(this);
  m_hintTimer->setInterval(60000); // 每 60 秒尝试显示提示（对齐上游 30s 间隔，Mock 模式降低频率）
  connect(m_hintTimer, &QTimer::timeout, this, [this]()
          {
    if (m_hintsEnabled && m_notificationsEnabled &&
        lastErrorMessage_.isEmpty() && m_hints.size() > 0)
      postHint();
  });
  m_hintTimer->start();

  // Phase 241 (PAGE-04): periodic project backup (upstream backup_switch,
  // Preferences.cpp:1179 "Backup your project periodically for restoring
  // from the occasional crash"). Interval follows the autoSaveInterval
  // preference in minutes; each tick backs up only when autoSave is on AND
  // the project has unsaved changes (save-on-change semantics — documented
  // delta from the upstream seconds-level crash backup timer).
  m_backupTimer = new QTimer(this);
  m_backupTimer->setInterval(settingsViewModel_->autoSaveInterval() * 60 * 1000);
  connect(m_backupTimer, &QTimer::timeout, this, [this]()
          {
    if (settingsViewModel_ && settingsViewModel_->autoSave()
        && projectViewModel_ && projectViewModel_->hasUnsavedChanges())
      triggerProjectBackup();
  });
  connect(settingsViewModel_, &SettingsViewModel::settingsChanged, this, [this]()
          {
    if (m_backupTimer && settingsViewModel_)
      m_backupTimer->setInterval(
          qMax(1, settingsViewModel_->autoSaveInterval()) * 60 * 1000);
  });
  m_backupTimer->start();

  connect(projectService_, &ProjectService::loadFinished, this,
          [this](bool success, const QString &message)
          {
            // U3: the import progress toast retires on EVERY terminal state
            // (success / failure / user cancel). Success surfaces through the
            // editor refresh below, failure/cancel through the postError.
            retireNotificationType(NotiTypeProgressBar);
            if (!success)
              postError(message.isEmpty() ? tr("导入失败") : message, NotiWarning);
            // Phase 236 (DLG-03): after a successful load/drop, re-run the
            // outside-bed detection (upstream shows the outside-bed prompt on
            // import). A non-empty result raises the RecenterDialog.
            if (success && editorViewModel_ && editorViewModel_->checkObjectsOutsideBed() > 0)
              emit recenterPromptRequested();
          });
  // The document is now installed. Retire the old scene and adopt its
  // replacement's presets before loadFinished rebuilds the mesh cache.
  connect(projectService_, &ProjectService::projectPresetsLoaded, this, [this]() {
            if (editorViewModel_)
              editorViewModel_->refreshAfterLoad();
            if (presetService_) {
              if (configViewModel_)
                configViewModel_->clearProjectEmbeddedPresets();
              const QVariantList embedded = projectService_->takeProjectEmbeddedPresets();
              projectService_->setProjectEmbeddedPresets(embedded);
              projectService_->setProjectConfigOverlay({});
              for (const QVariant &entryVar : embedded) {
                const QVariantMap entry = entryVar.toMap();
                QHash<QString, QVariant> values;
                const QVariantMap valuesMap = entry.value(QStringLiteral("values")).toMap();
                for (auto it = valuesMap.constBegin(); it != valuesMap.constEnd(); ++it)
                  values.insert(it.key(), it.value());
                presetService_->adoptProjectEmbeddedPreset(
                    entry.value(QStringLiteral("category")).toInt(),
                    entry.value(QStringLiteral("name")).toString(),
                    values,
                    entry.value(QStringLiteral("inherits")).toString());
              }
              if (!embedded.isEmpty() && configViewModel_)
                configViewModel_->refreshPresetLists();
            }
            // C6: restore the project's preset selection, filament slots and
            // slot colours (upstream loads them from the 3MF project config).
            // Previously written on save but never read back.
            if (configViewModel_) {
              const QVariantMap selection = projectService_->takeProjectPresetSelection();
              if (!selection.isEmpty()) {
                QHash<QString, QVariant> config;
                for (auto it = selection.constBegin(); it != selection.constEnd(); ++it)
                  config.insert(it.key(), it.value());
                configViewModel_->applyProjectConfig(config);
                if (editorViewModel_) {
                  editorViewModel_->syncFilamentColours();
                  emit editorViewModel_->paintDataChanged();  // swatches re-read
                }
              }
            }
          });
  // U8: the 3MF write runs on the ProjectService save worker, so the
  // terminal outcomes land here. Project-save success applies the
  // ProjectViewModel bookkeeping that used to run inline in
  // topbarSaveProject(As) (dirty clear + recent projects; SaveAs to a NEW
  // path moves the current project identity), and both outcomes surface with
  // their real reason — a failed write is reported as a failure, never as
  // success (U1 severity discipline).
  connect(projectService_, &ProjectService::saveFinished, this,
          [this](bool success, const QString &filePath, const QString &error)
          {
            if (!projectViewModel_)
              return;
            auto done = std::exchange(pendingSaveDone_, {});
            if (success)
            {
              if (m_hasPendingSaveBaseline)
              {
                // AU-dirty review: baseline is the dispatch-time fingerprint,
                // so edits made while the write was in flight stay dirty.
                projectViewModel_->applySavedBaseline(m_pendingSaveModelFingerprint,
                                                      m_pendingSavePresetsFingerprint);
                projectViewModel_->noteSavedToPath(filePath);
              }
              else if (filePath != projectViewModel_->currentProjectPath())
                projectViewModel_->saveProjectAs(filePath);
              else
                projectViewModel_->saveProject();
              if (autoSaveService_ && !projectViewModel_->isDirty())
                autoSaveService_->removeSession();
              postError(tr("项目已保存到: %1").arg(QFileInfo(filePath).fileName()),
                        NotiSuccess);
            }
            else
            {
              postError(error.isEmpty() ? tr("项目保存失败") : error, NotiError);
            }
            m_hasPendingSaveBaseline = false;
            emit projectSaveFinished(success, filePath, error);
            if (done)
              done(success, success ? filePath : QString{});
          });
  // U8: auto-backup snapshots report here (triggerProjectBackup dispatches
  // and returns; the archive outcome arrives asynchronously). U13: a
  // completion that belongs to an async 3MF model export is consumed by the
  // EditorViewModel first (it owns the dispatch attribution and the export
  // status/report) so an explicit export never surfaces as "Project backup".
  connect(projectService_, &ProjectService::snapshotFinished, this,
          [this](bool success, const QString &filePath, const QString &error)
          {
            if (editorViewModel_
                && editorViewModel_->consumePendingExportSnapshot(success, filePath, error))
              return;
            Q_UNUSED(error)
            if (success)
              postNotification(tr("Project backup saved: %1").arg(filePath),
                               tr("Auto backup"));
            else
              postError(tr("Project backup failed"), NotiError);
          });
  // U13: async model export + zip-archive import sequences report through
  // the EditorViewModel completion signals (the workers own the terminal
  // report, same discipline as the SliceService export family).
  connect(editorViewModel_, &EditorViewModel::importGroupingRequested, this,
          [this](const QStringList &paths) { emit importGroupingRequested(paths); });
  connect(editorViewModel_, &EditorViewModel::modelExportFinished, this,
          [this](bool success, const QString &filePath, const QString &error)
          {
            if (success)
              postNotification(tr("模型已导出到: %1").arg(QFileInfo(filePath).fileName()),
                               tr("导出完成"), NotiSuccess);
            else
              postError(error.isEmpty() ? tr("模型导出失败") : error, NotiError);
          });
  connect(editorViewModel_, &EditorViewModel::archiveImportFinished, this,
          [this](int imported, int requested)
          {
            if (imported > 0)
              postNotification(tr("压缩包导入完成: %1/%2 个模型").arg(imported).arg(requested),
                               tr("导入完成"), NotiSuccess);
            else
              postError(tr("压缩包导入失败（%1 个模型均未加载）").arg(requested), NotiError);
          });
  // Gate Save and Save As while the previous writer owns the document.
  connect(projectService_, &ProjectService::savingChanged, this,
          &BackendContext::stateChanged);

  // Phase 237 (VIEW-04): forward the editor viewmodel's post-import prompts.
  // Zero-volume removal mirrors upstream Model::removed_objects_with_
  // zero_volume + the Plater.cpp:4231-4233 info dialog (OWzx uses a
  // notification); the unit prompt re-emits so main.qml opens the confirm.
  if (editorViewModel_)
  {
    connect(editorViewModel_, &EditorViewModel::zeroVolumeObjectsRemoved, this,
            [this](int removedCount)
            {
              postNotification(tr("%1 object(s) with zero volume were removed.")
                                   .arg(removedCount),
                               tr("Objects with zero volume removed"));
            });
    connect(editorViewModel_, &EditorViewModel::unitConversionPromptRequested, this,
            &BackendContext::unitConversionPromptRequested);
    // "修复模型": the mesh repair view-model reports the open-edge outcome;
    // surface it as the user-facing toast (success vs failure severity).
    connect(editorViewModel_, &EditorViewModel::objectRepairFinished, this,
            [this](bool success, int, int, const QString &message)
            {
              postNotification(message,
                               success ? tr("修复模型") : tr("修复模型失败"),
                               success ? NotiSuccess : NotiError);
            });
  }

  // 切片进度通知（对齐上游 NotificationManager::SlicingProgressNotification）
  if (sliceService_)
  {
    connect(sliceService_, &SliceService::slicingChanged, this, [this] {
      // A new request must not inherit the previous result's actions or ID,
      // even if progress notifications have since been switched off.
      if (sliceService_->slicing())
        retireNotificationType(NotiTypeSlicingProgress);
    });
    connect(sliceService_, &SliceService::progressUpdated, this,
            [this](int percent, const QString &label)
            {
              // Exports share this signal. completePlate also publishes one
              // last progress update after releasing the slice request.
              if (sliceService_->slicing() && sliceService_->sliceState() == SliceService::State::Slicing)
                postSlicingProgress(percent, label);
            });
    const auto finishSlice = [this] {
      // During a batch sliceFinished is a per-plate event. Only the batch
      // terminal signal runs after all plates have settled.
      if (sliceService_->slicing() || sliceService_->sliceState() != SliceService::State::Completed)
        return;
      if (sliceService_->resultPlateIndex() < 0) {
        retireNotificationType(NotiTypeSlicingProgress);
        return;
      }
      const auto generation = sliceService_->sliceGeneration();
      postSlicingComplete();
      if (sliceService_->sliceGeneration() == generation)
        requestSelectTab(static_cast<int>(TabPosition::tpPreview));
    };
    connect(sliceService_, &SliceService::sliceFinished, this, finishSlice);
    connect(sliceService_, &SliceService::sliceAllCompleted, this, finishSlice);
    connect(sliceService_, &SliceService::sliceStateChanged, this, [this] {
      // resetResults invalidates the generation without a terminal signal.
      if (sliceService_->sliceState() == SliceService::State::Idle)
        retireNotificationType(NotiTypeSlicingProgress);
    });
    connect(sliceService_, &SliceService::sliceFailed, this,
            [this](const QString &message)
            {
              if (sliceService_->slicing())
                return; // A direct terminal handler already started the next request.
              // U3: a slice attempt that terminates as failed OR cancelled
              // must retire its live progress toast. The toasts posted below
              // are Custom-type entries, so they never hit the same-type
              // dedup that replaces the progress entry on success
              // (postSlicingComplete) -- without the retirement the
              // persistent "切片中" toast would linger forever.
              retireNotificationType(NotiTypeSlicingProgress);
              // U3: a user cancel arrives here with State::Cancelled (the
              // cancel-flag delivery path sets it, SliceService.cpp:1346).
              // Upstream renders the cancelled state as the plain SP_CANCELLED
              // message that fades (SlicingProgressNotification.hpp:19), not
              // the error block -- posting NotiError would call a deliberate
              // cancel a failure.
              if (sliceService_->sliceState() == SliceService::State::Cancelled)
                postNotification(message, tr("切片已取消"), NotiInfo);
              else
                postNotification(message, tr("切片失败"), NotiError);
            });
    // Phase 239 (ENGN-03): upstream distinguishes non-fatal Print::validate
    // warnings from errors (Plater.cpp:13742-13759 process_validation_warning
    // shows them as a notification while the slice continues). Errors keep
    // flowing through sliceFailed above.
    connect(sliceService_, &SliceService::validateWarning, this,
            [this](const QString &message, const QString &source)
            { postValidateWarning(message, source); });
    // Per-step slicing warnings (upstream push_slicing_warning_notification).
    connect(sliceService_, &SliceService::sliceStepWarning, this,
            [this](const QString &message, bool serious)
            {
              if (serious)
                postNotification(message, tr("切片警告"), NotiSeriousWarning);
              else
                postPlaterWarning(message);
            });

    connect(sliceService_, &SliceService::exportStarted, this,
            [this](const QString &stage)
            { postExportOngoing(stage); });
    connect(sliceService_, &SliceService::exportFinished, this,
            [this](const QString &filePath)
            {
              // Export progress never owns a slicing entry.
              retireNotificationType(NotiTypeExportOngoing);
              if (!sliceService_->slicing())
                retireNotificationType(NotiTypeSlicingProgress);
              postExportFinished(filePath);
            });
    connect(sliceService_, &SliceService::exportFailed, this,
            [this](const QString &message)
            {
              retireNotificationType(NotiTypeExportOngoing);
              if (!sliceService_->slicing())
                retireNotificationType(NotiTypeSlicingProgress);
              // Same cancel-vs-failure split as the slice path above: the
              // cancel-flag delivery sets State::Cancelled before emitting.
              if (sliceService_->sliceState() == SliceService::State::Cancelled)
                postNotification(message, tr("导出已取消"), NotiInfo);
              else
                postNotification(message, tr("Export failed"), NotiError);
            });

    // U3: 3MF 导入进度 toast。项目/模型加载在 QtConcurrent worker 里跑，
    // loadProgressUpdated 是它唯一的 GUI 线程进度通道；此前只喂
    // EditorViewModel::statusText，而 StatusBar 已随 layout-1 移除——大文件
    // 导入因此"白等"（UX 报告 U3 根因）。取消按钮经 cancelNotificationAction
    // 落到 ProjectService::cancelLoad 的取消标志。
    connect(projectService_, &ProjectService::loadProgressUpdated, this,
            [this](int progress, const QString &stage)
            { postImportProgress(progress, stage); });

    connect(configViewModel_, &ConfigViewModel::projectScriptsIgnored, this, [this] {
      postPlaterWarning(tr("Post-processing scripts were disabled for this project. Review and add scripts manually."));
    });
    // Propagate 3MF embedded config to ConfigViewModel on project load
    connect(projectService_, &ProjectService::projectConfigLoaded,
            configViewModel_, &ConfigViewModel::applyProjectConfig);
    // Phase 236 (DLG-03): 3MF generator-version notice (upstream
    // Newer3mfVersion / MsgDataIncompatible warning family). projectVersionInfo
    // is parsed on the load worker, so the check is signal-driven; the notice
    // is a non-modal plater warning + log line rather than upstream's modal
    // (no update server — out of scope).
    connect(projectService_, &ProjectService::projectVersionInfoChanged, this, [this]()
            {
      if (!projectService_)
        return;
      const QString versionInfo = projectService_->projectVersionInfo();
      if (versionInfo.isEmpty() || versionInfo.startsWith(QStringLiteral("OWzx"), Qt::CaseInsensitive))
        return;
      qInfo("[Backend] 3mf generator=%s", versionInfo.toUtf8().constData());
      postPlaterWarning(tr("Project was saved by %1. Some settings may differ from this version.")
                            .arg(versionInfo));
    });
    // v5.16 (PLATE-05): real edits (objects/plates/configs) drive the
    // unsaved-changes indicator. Loads are excluded — ProjectViewModel's
    // openProject/newProject clear the flag after loadFinished anyway.
    // Phase 241 (PAGE-02): the same edits refresh the ProjectPage resource
    // tree so object add/delete/rename show up without a page re-entry.
    connect(projectService_, &ProjectService::projectChanged, this, [this]()
            {
              if (projectService_ && !projectService_->loading() && projectViewModel_)
              {
                projectViewModel_->markDirty();
                projectViewModel_->refreshFileTree();
              }
            });
  }

  // 实时监听偏好设置变化
  connect(settingsViewModel_, &SettingsViewModel::themeIndexChanged, this,
          [this]()
          { applyTheme(settingsViewModel_->themeIndex()); });
  connect(settingsViewModel_, &SettingsViewModel::uiScaleIndexChanged, this,
          [this]()
          { applyUiScale(settingsViewModel_->uiScaleIndex()); });
  connect(settingsViewModel_, &SettingsViewModel::fontSizeChanged, this,
          [this]()
          { applyFontSize(settingsViewModel_->fontSize()); });
  connect(settingsViewModel_, &SettingsViewModel::languageIndexChanged, this,
          [this]()
          { applyLanguage(settingsViewModel_->languageIndex()); });
  // 初始同步：启动时立即加载持久化的语言翻译（默认 zh_CN）。
  // applyLanguage 只连接到 languageIndexChanged 信号，而构造时 m_languageIndex
  // 默认已是 0 不会触发信号，导致程序以英文启动。此处补上初始调用。
  applyLanguage(settingsViewModel_->languageIndex());
  // S6 初始同步：同一道理——构造期不发 themeIndexChanged，而 ThemeState /
  // themeTokens 是 main.qml 加载前必须就位的（Theme.qml 的 token 绑定、
  // RhiViewport 图集变体都从它取值），所以构造尾部先跑一次分发。旧 kThemes
  // 链从未做过这次同步（壳层背景靠成员默认值），合并后这是唯一真值入口。
  applyTheme(settingsViewModel_->themeIndex());
  // Q11-① 初始同步（迁移语义）：仅当 pre-launch 的 ui/scaleFactor 真键尚
  // 不存在时，才把持久化的 uiScaleIndex 镜像进去——旧版本只写过
  // SettingsViewModel 的 index，从未写真键，补一次迁移。绝不能无条件写：
  // 命令面板（main.qml scale-* 项）直接 appSettings.setValue 写真键而不
  // 回写 index，启动时 main() 先读键生效、随后这里的无条件镜像会用陈旧
  // index 把面板直写的值覆写回去（双写者分叉，恰是 Q11 要消灭的双真值）。
  {
    auto uiStore = OWzx::uiSettings();
    if (!uiStore.contains(QStringLiteral("ui/scaleFactor")))
      applyUiScale(settingsViewModel_->uiScaleIndex());
  }

  // 同步撤销栈上限设置到 UndoRedoManager（对齐上游 UndoRedo::UndoRedoStackLimit）
  connect(settingsViewModel_, &SettingsViewModel::settingsChanged, this,
          [this, undoManager]()
          { undoManager->setUndoLimit(settingsViewModel_->undoLimit()); });
  // 初始同步
  undoManager->setUndoLimit(settingsViewModel_->undoLimit());

  // 同步通知偏好设置到 BackendContext（对齐上游 notification_manager preferences）
  connect(settingsViewModel_, &SettingsViewModel::settingsChanged, this,
          [this]()
          {
            m_notificationsEnabled = settingsViewModel_->notificationsEnabled();
            m_hintsEnabled = settingsViewModel_->hintsEnabled();
            m_autoDismissSec = settingsViewModel_->autoDismissSec();
            m_showProgressNotifications = settingsViewModel_->showProgressNotifications();
          });

  // v5.16 (P17.12): 同步“变暗下层”预览偏好到 PreviewViewModel（对齐上游
  // preview_dim_previous_layers，Preferences.cpp:1908-1915；GCodeViewer 在
  // 序贯视图刷层时对下层做 0.60 变暗，ViewerImpl.cpp:1225-1290）。
  connect(settingsViewModel_, &SettingsViewModel::settingsChanged, this,
          [this]()
          {
            if (previewViewModel_)
              previewViewModel_->setDimPreviousLayers(
                  settingsViewModel_->previewDimPreviousLayers());
          });
  if (previewViewModel_)
    previewViewModel_->setDimPreviousLayers(settingsViewModel_->previewDimPreviousLayers());

  // Load config wizard state from QSettings (对齐上游 ConfigWizard 首次运行检测)
  QSettings settings;
  m_configWizardCompleted = settings.value(QStringLiteral("wizard/completed"), false).toBool();

  // U04 (EnableLiteModeDialog): persisted G-code preview lite-mode flag
  // (fork-only QSettings key "gcode_preview_lite_mode" — no upstream counterpart).
  m_gcodePreviewLiteMode =
      settings.value(QStringLiteral("gcode_preview_lite_mode"), false).toBool();

  // Phase 4: Load sidebar dockable state from QSettings
  // 对齐上游 app_config collapsed_sidebar；width/dockArea 为增强（上游无）
  // 命名空间 owzx/sidebar/* 避免与其它 key 冲突
  sidebarCollapsed_ = settings.value(QStringLiteral("owzx/sidebar/collapsed"), false).toBool();
  const QVariant savedSidebarWidthValue = settings.value(QStringLiteral("owzx/sidebar/width"));
  int savedWidth = savedSidebarWidthValue.isValid()
                     ? savedSidebarWidthValue.toInt()
                     : kSidebarDefaultWidth;
  const int sidebarSettingsVersion =
      settings.value(QStringLiteral("owzx/sidebar/settingsVersion"), 1).toInt();
  if (sidebarSettingsVersion < kSidebarSettingsVersion &&
      savedSidebarWidthValue.isValid()) {
    savedWidth = kSidebarDefaultWidth;
    settings.setValue(QStringLiteral("owzx/sidebar/width"), savedWidth);
    settings.setValue(QStringLiteral("owzx/sidebar/settingsVersion"), kSidebarSettingsVersion);
    settings.sync();
  }
  sidebarWidth_ = qBound(kSidebarMinWidth, savedWidth, kSidebarMaxWidth);  // clamp 防御损坏的存储值
  const int savedArea = settings.value(QStringLiteral("owzx/sidebar/dockArea"),
                                       static_cast<int>(SidebarDockArea::Left)).toInt();
  sidebarDockArea_ = (savedArea == static_cast<int>(SidebarDockArea::Right))
                       ? SidebarDockArea::Right
                       : SidebarDockArea::Left;  // 防御：非 Right 一律按 Left

  // Establish the same clean baseline as File > New before the first import.
  // Without it the fingerprint comparison ignores edits until the first save.
  projectViewModel_->newProject();

  // Release update check: shared service, channel wiring, startup probe
  // (upstream check_new_version_sf, GUI_App.cpp:1145-1152). Implemented in
  // BackendContextUpdate.cpp.
  initUpdateChecks();
}

BackendContext::~BackendContext()
{
  // Revoke pending tool calls before their service dependencies are torn down.
  aiMcp_->stop();
  aiRuntime_->stop();
  delete aiRegistry_;
  aiRegistry_ = nullptr;
  // U4: release the override cursor if the app tears down mid-long-operation
  // (shutdown during a busy scope or an in-flight worker). The aggregate may
  // legitimately still read busy at destruction (the workers outlive the
  // context's guards), so restore directly instead of going through
  // updateGuiBusyCursor's transition logic.
  if (guiBusyActive_) {
    QGuiApplication::restoreOverrideCursor();
    guiBusyActive_ = false;
  }
  // Review P1-2: Qt deletes children in creation order, so ProjectService
  // (created first) would die before SliceService (created second) -- but
  // ~SliceService joins the slice worker, and that worker dereferences
  // projectService_. Delete the slice service (and its in-flight worker join)
  // while the project service is still alive.
  delete sliceService_;
  sliceService_ = nullptr;
}

bool BackendContext::openExternalGcode(const QString &filePath)
{
  return openGuardedGcode(filePath, {});
}

bool BackendContext::openGuardedGcode(const QString &filePath, OWzx::ToolCallGuard authorized,
                                      ProjectDone done)
{
  const QFileInfo input(OWzx::urlToLocalPath(filePath));
  if (!input.isFile() || !previewViewModel_ || pendingProjectTool_ || !projectCommandReady()
      || (authorized && !authorized()))
    return false;

  // Match the guarded archive path. The old document stays editable during
  // the read, so a change since approval must veto replacement at commit.
  const auto localPath = input.absoluteFilePath();
  const auto version = OWzx::ExportDestination::fileVersion(localPath);
  const auto source = projectViewModel_->currentProjectPath();
  const auto model = projectService_->projectStateFingerprint();
  const auto presets = presetsFingerprintOf();
  changingProject_ = true;
  beginBusyWork();
  previewViewModel_->prepareExternalGcodeAsync(localPath,
      [this, localPath, version, source, model, presets, authorized = std::move(authorized),
       done = std::move(done)](const auto &prepared) {
        // Cursor changes can re-enter project commands. Keep the command
        // gate closed until the busy scope has completely unwound.
        endBusyWork();
        changingProject_ = false;
        const bool loaded = previewViewModel_->packageIsPreviewable(prepared)
            && projectCommandReady() && (!authorized || authorized())
            && OWzx::ExportDestination::fileVersion(localPath) == version
            && projectViewModel_->currentProjectPath() == source
            && model == projectService_->projectStateFingerprint() && presets == presetsFingerprintOf()
            && resetWorkspaceForNewProject(false) && previewViewModel_->applyPreparedExternalGcode(prepared, localPath);
        if (loaded)
          requestSelectTab(tpPreview());
        else if (!done)
          postError(tr("未能打开 G-code 预览，请检查文件和当前工程后重试"), NotiWarning);
        if (done)
          done(loaded, loaded ? localPath : QString{});
      });
  return true;
}

int BackendContext::dirtyProjectChoice() const
{
  // Upstream Plater::close_with_confirm persists "yes"/"no" in app config.
  // Migrate the legacy Qt6 bool key (discard remembered) to "no" on read.
  QSettings settings;
  const QString choice = settings.value(QStringLiteral("owzx/project/saveProjectChoise"),
                                        QString()).toString();
  if (choice == QStringLiteral("yes"))
    return 1;
  if (choice == QStringLiteral("no"))
    return 2;
  return settings.value(QStringLiteral("owzx/project/discardWarningRemembered"), false).toBool() ? 2 : 0;
}

void BackendContext::setDirtyProjectChoice(int choice)
{
  {
    QSettings settings;
    settings.setValue(QStringLiteral("owzx/project/saveProjectChoise"),
                      choice == 1 ? QStringLiteral("yes")
                                  : choice == 2 ? QStringLiteral("no") : QString());
    settings.remove(QStringLiteral("owzx/project/discardWarningRemembered"));
  }
  emit dirtyProjectDiscardRememberedChanged();
}

int BackendContext::presetGuardChoice() const
{
  if (pendingProjectTool_)
    return 0; // Manual choices never authorize discarding presets from a tool call.
  QSettings settings;
  const QString choice = settings.value(QStringLiteral("owzx/project/presetGuardChoise"),
                                        QString()).toString();
  return choice == QStringLiteral("keep") ? 1 : choice == QStringLiteral("discard") ? 2
       : choice == QStringLiteral("save") ? 3 : 0;
}

void BackendContext::setPresetGuardChoice(int choice)
{
  QSettings settings;
  settings.setValue(QStringLiteral("owzx/project/presetGuardChoise"),
                    choice == 1 ? QStringLiteral("keep") : choice == 2 ? QStringLiteral("discard")
                                : choice == 3 ? QStringLiteral("save") : QString());
}

bool BackendContext::dirtyProjectDiscardRemembered() const
{
  return dirtyProjectChoice() == 2;
}

void BackendContext::setDirtyProjectDiscardRemembered(bool remembered)
{
  setDirtyProjectChoice(remembered ? 2 : 0);
}

QObject *BackendContext::editorViewModel() const { return editorViewModel_; }
QObject *BackendContext::sceneRenderStore() const { return sceneRenderStore_; }
QObject *BackendContext::sliceService() const { return sliceService_; }

QObject *BackendContext::aiViewModel() const { return aiViewModel_; }
QObject *BackendContext::cadParametricService() const { return cadParametricService_; }

bool BackendContext::webEngineEnabled() const
{
#if defined(OWZX_WEBENGINE_ENABLED) && OWZX_WEBENGINE_ENABLED
  return !qEnvironmentVariableIsSet("OWZX_DISABLE_WEBENGINE");
#else
  return false;
#endif
}

bool BackendContext::mockBackendAllowed() const { return OWzx::mockBackendAllowed(); }

// applyAiSettings lives in BackendContextAi.cpp (AI product wiring; keeps
// this file under its 1500-line cap).

bool BackendContext::switchPage(int position)
{
  if (position < 0 || position > 8)
    return false;
  requestSelectTab(position);
  return true;
}

bool BackendContext::toggleSidebar()
{
  requestToggleSidebar();
  return true;
}

// WYSIWYG provider extension: the registry exposes the action under the
// neutral name; the app-side entry point is checkForUpdates().
void BackendContext::checkUpdates()
{
  checkForUpdates();
}

QObject *BackendContext::previewViewModel() const { return previewViewModel_; }
QObject *BackendContext::monitorViewModel() const { return monitorViewModel_; }
QObject *BackendContext::configViewModel() const { return configViewModel_; }
QObject *BackendContext::homeViewModel() const { return homeViewModel_; }
QObject *BackendContext::settingsViewModel() const { return settingsViewModel_; }
QObject *BackendContext::projectViewModel() const { return projectViewModel_; }
QObject *BackendContext::calibrationViewModel() const { return calibrationViewModel_; }
QObject *BackendContext::multiMachineViewModel() const { return multiMachineViewModel_; }
QObject *BackendContext::amsMaterialsViewModel() const { return amsMaterialsViewModel_; }
QObject *BackendContext::appSettings() const { return appSettings_; }

QObject *BackendContext::pluginService() const { return pluginService_; }

// Phase 199 (WIZ-01): expose the preset data service so the ConfigWizard can
// enumerate vendors / printer models / materials / bed surfaces.
QObject *BackendContext::presetService() const { return presetService_; }

bool BackendContext::visualCompareMode() const
{
  return visualCompareMode_;
}

int BackendContext::currentPage() const
{
  return currentPage_;
}

// ── Phase 51: shell action gates (forward to EditorViewModel/PreviewViewModel) ──
// These gates aggregate upstream-aligned viewmodel state so the shell binds a
// single property per action (SHELL-03: action states live in C++, not QML-only).

bool BackendContext::isSlicing() const
{
  // Aggregate slice state across both viewmodels (editor prepares, preview renders).
  return (editorViewModel_ && editorViewModel_->isSlicing())
      || (previewViewModel_ && previewViewModel_->slicing());
}

bool BackendContext::isBusy() const
{
  // Any blocking operation in flight: slicing or mid-load.
  return isSlicing() || (editorViewModel_ && editorViewModel_->loading());
}

// ── U4: central busy-cursor manager ──────────────────────────────────────────
// Upstream marks long operations with wxBusyCursor / progress notifications
// (Plater::on_action_arrange...); this codebase had no busy signal at all
// (UX scan 2026-10-11 finding 4). One aggregate + one transition point here
// cover all four long-operation families; EditorViewModel exposes the state
// for its synchronous GUI-blocking runs (arrangement / export writes /
// drag-drop file parse) because the cursor must be applied BEFORE the GUI
// thread blocks -- a post-hoc state flip after the blocking call would never
// be observed until the work is already done.

/// U4: the long-operation aggregate. Any true term applies the busy cursor.
bool BackendContext::guiBusyNow() const
{
  return busyWorkDepth_ > 0
      || isSlicing()
      || (editorViewModel_ && editorViewModel_->loading())
      || (editorViewModel_ && editorViewModel_->importing())
      || (editorViewModel_ && editorViewModel_->arranging())
      || (editorViewModel_ && editorViewModel_->exporting())
      || (sliceService_ && sliceService_->exportBusy());
}

/// U4: apply/remove the override cursor exactly on an aggregate transition.
/// All state drivers (worker signals, viewmodel stateChanged umbrellas, busy
/// scopes) funnel through here, so success, failure, cancel and early-return
/// paths all restore the cursor by construction.
void BackendContext::updateGuiBusyCursor()
{
  const bool busy = guiBusyNow();
  if (busy == guiBusyActive_)
    return;
  guiBusyActive_ = busy;
  if (busy)
    QGuiApplication::setOverrideCursor(Qt::BusyCursor);
  else
    QGuiApplication::restoreOverrideCursor();
  emit stateChanged();
}

bool BackendContext::guiBusy() const
{
  return guiBusyActive_;
}

void BackendContext::beginBusyWork()
{
  ++busyWorkDepth_;
  updateGuiBusyCursor();
}

void BackendContext::endBusyWork()
{
  if (busyWorkDepth_ > 0)
    --busyWorkDepth_;
  updateGuiBusyCursor();
}

bool BackendContext::canImport() const
{
  // Import available whenever no blocking op is in flight (mirrors upstream File menu).
  return !isBusy();
}

bool BackendContext::canSlice() const
{
  return editorViewModel_ && editorViewModel_->canRequestSlice() && !isSlicing();
}

bool BackendContext::canExport() const
{
  return editorViewModel_ && editorViewModel_->canExportGCode() && !isSlicing();
}

bool BackendContext::canSave() const
{
  // Mutating the project mid-slice is unsafe (CONTEXT safety decision).
  // The service also rejects a second writer while the first is in flight.
  return !isSlicing() && !isBusy()
         && !(projectService_ && projectService_->isSaving());
}

bool BackendContext::canUndo() const
{
  // Raw undo-stack availability; the page gate (currentPage === tp3DEditor)
  // is applied in QML in Plan 51-02.
  // Phase 90 (ASMROUTE-01): the UndoRedoManager is a single shared stack
  // (90-CONTEXT.md decision 8), so undo/redo operates on the active canvas
  // regardless of view mode — mirroring upstream Plater.cpp:11744 (undo entry
  // routing) and Plater.cpp:11823 (selection passed to undo/redo). When
  // currentViewMode_ == ViewMode::AssembleView (CanvasAssembleView=2) the
  // stack still routes through the same editorViewModel_; no isolated
  // per-canvas stack is created.
  return editorViewModel_ && editorViewModel_->canUndo();
}

bool BackendContext::canRedo() const
{
  // Phase 90 (ASMROUTE-01): see canUndo() — shared single undo stack applies
  // to the AssembleView canvas host the same as Prepare/Preview.
  return editorViewModel_ && editorViewModel_->canRedo();
}

QString BackendContext::exportActionLabel() const
{
  // Stable label; exportActionHint() carries the blocked reason.
  return tr("Export G-code");
}

QString BackendContext::exportActionHint() const
{
  // No hint once a slice result exists; otherwise forward the viewmodel reason.
  if (editorViewModel_ && editorViewModel_->hasSliceResult())
    return {};
  return editorViewModel_ ? editorViewModel_->exportActionHint() : QString{};
}

QString BackendContext::saveActionLabel() const
{
  return tr("Save Project");
}

QString BackendContext::saveActionHint() const
{
  return (isSlicing() || isBusy()) ? tr("busy") : QString{};
}

void BackendContext::setCurrentPage(int page)
{
  if (currentPage_ == page)
    return;
  currentPage_ = page;
  emit currentPageChanged();
}

void BackendContext::requestSelectTab(int position)
{
  // 越界拒绝（对齐 Pitfall A3 — 防止 StackLayout currentIndex 越界破坏绑定）
  // Use the final semantic tab value instead of a numeric bound.
  constexpr int kLastTab = static_cast<int>(TabPosition::tpPreferences);
  if (position < 0 || position > kLastTab) {
    qWarning("[Backend] requestSelectTab: invalid position %d (valid 0..%d)", position, kLastTab);
    return;
  }
  // 先广播信号（对齐上游 wxQueueEvent 语义：消费者在 tab 实际切换前看到事件）
  emit tabSelectRequested(position);
  // 再切换页面（setCurrentPage 已含去重 + emit currentPageChanged）
  setCurrentPage(position);
  // Phase 3: tab 联动 viewMode（对齐上游 Plater 在 Notebook 切 tab 时自动切 view3D/preview）
  // tp3DEditor → View3D；tpPreview → Preview；其他 tab 不改 viewMode（切回 Plater 时维持上次视图）
  if (position == static_cast<int>(TabPosition::tp3DEditor))
    setCurrentViewMode(static_cast<int>(ViewMode::View3D));
  else if (position == static_cast<int>(TabPosition::tpPreview))
    setCurrentViewMode(static_cast<int>(ViewMode::Preview));
}

void BackendContext::setCurrentViewMode(int mode)
{
  // 内联 setter：供 requestSelectTab 联动 + requestChangeViewMode 复用
  // 越界拒绝（对齐 Pitfall A3）
  constexpr int kLastVm = static_cast<int>(ViewMode::AssembleView);
  if (mode < 0 || mode > kLastVm) {
    qWarning("[Backend] setCurrentViewMode: invalid mode %d (valid 0..%d)", mode, kLastVm);
    return;
  }
  if (static_cast<int>(currentViewMode_) == mode)
    return;
  currentViewMode_ = static_cast<ViewMode>(mode);
  emit currentViewModeChanged();
  // Phase 90 (ASMROUTE-01): push the active canvas type to EditorViewModel so
  // selection / gizmo / undo-redo routing branches on the active canvas,
  // mirroring upstream Plater.cpp:7322 (CanvasAssembleView render branch on
  // selection change) and Plater.cpp:11744/11823 (undo/redo routing). The
  // ViewMode value equals the RhiViewport::CanvasType value
  // (View3D=0/CanvasView3D, Preview=1/CanvasPreview, AssembleView=2/
  // CanvasAssembleView). When AssembleView is active the shared UndoRedoManager
  // (single stack) routes to the AssembleView canvas host.
  if (editorViewModel_)
    editorViewModel_->setActiveCanvasType(static_cast<int>(currentViewMode_));
}

void BackendContext::requestChangeViewMode(int mode)
{
  // 越界拒绝
  constexpr int kLastVm = static_cast<int>(ViewMode::AssembleView);
  if (mode < 0 || mode > kLastVm) {
    qWarning("[Backend] requestChangeViewMode: invalid mode %d (valid 0..%d)", mode, kLastVm);
    return;
  }
  // 先广播（对齐 tabSelectRequested 语义）
  emit viewModeChangeRequested(mode);
  setCurrentViewMode(mode);
}

// ── Phase 4: Sidebar Dockable 操作（对齐上游 collapse_sidebar + 持久化增强）──
// 设计：所有 request 方法去重 + emit NOTIFY + 持久化到 QSettings owzx/sidebar/*。
// 对齐上游 Plater.cpp:4452 collapse_sidebar(bool) 的显隐语义。

void BackendContext::requestToggleSidebar()
{
  // 对齐上游 EVT_GLCANVAS_COLLAPSE_SIDEBAR 触发的 toggle 语义
  requestSetSidebarCollapsed(!sidebarCollapsed_);
}

void BackendContext::requestSetSidebarCollapsed(bool c)
{
  if (sidebarCollapsed_ == c)
    return;  // 去重
  sidebarCollapsed_ = c;
  QSettings settings;
  settings.setValue(QStringLiteral("owzx/sidebar/collapsed"), c);  // 持久化（对齐上游 app_config）
  settings.sync();
  emit sidebarCollapsedChanged();
}

void BackendContext::requestSetSidebarWidth(int w)
{
  // clamp 到 [min, max]，防御 QML 传入越界值
  const int clamped = qBound(kSidebarMinWidth, w, kSidebarMaxWidth);
  if (sidebarWidth_ == clamped)
    return;  // 去重（含 clamp 后相等）
  sidebarWidth_ = clamped;
  QSettings settings;
  settings.setValue(QStringLiteral("owzx/sidebar/width"), clamped);  // 持久化
  settings.setValue(QStringLiteral("owzx/sidebar/settingsVersion"), kSidebarSettingsVersion);
  settings.sync();
  emit sidebarWidthChanged();
}

void BackendContext::requestSetSidebarDockArea(int area)
{
  // 防御：非 Right 一律按 Left（避免越界枚举值破坏 QML 绑定）
  const SidebarDockArea newArea = (area == static_cast<int>(SidebarDockArea::Right))
                                    ? SidebarDockArea::Right
                                    : SidebarDockArea::Left;
  if (sidebarDockArea_ == newArea)
    return;  // 去重
  sidebarDockArea_ = newArea;
  QSettings settings;
  settings.setValue(QStringLiteral("owzx/sidebar/dockArea"), static_cast<int>(newArea));  // 持久化
  settings.sync();
  emit sidebarDockAreaChanged();
}
void BackendContext::resetWindowLayout()
{
  requestSetSidebarCollapsed(false);
  requestSetSidebarWidth(kSidebarDefaultWidth);
  requestSetSidebarDockArea(static_cast<int>(SidebarDockArea::Left));
}

QObject *BackendContext::notificationViewModel() const { return notificationViewModel_; }
QObject *BackendContext::themeViewModel() const { return themeViewModel_; }
