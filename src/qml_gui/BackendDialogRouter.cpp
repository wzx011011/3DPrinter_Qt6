#include "BackendContext.h"

#include <QFileInfo>
#include <QFutureWatcher>
#include <QMetaMethod>
#include <QScopedValueRollback>
#include <QtConcurrentRun>
#include "core/services/PresetImport.h"
#include "core/services/ExportDestination.h"

#include "core/rendering/SceneRenderStore.h"
#include "core/services/DeviceServiceMock.h"
#include "core/services/MoonrakerDeviceService.h"
#include "core/services/NetworkService.h"
#include "core/services/CameraService.h"
#include <QSettings>
#include <QUuid>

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

#include <QByteArray>
#include <QGuiApplication>
#include <QFont>
#include <iterator>
#include <type_traits>
#include <utility>
#include "core/util/LocalPath.h"
#include <algorithm>
#include <QTimer>
#include <QRandomGenerator>
#include <QJsonDocument>
#include <QJsonArray>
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



void BackendContext::showPreferencesDialog()
{
  emit showPreferencesDialogRequested();
}

// ── ConfigWizard first-run trigger ──

bool BackendContext::configWizardCompleted() const
{
  return m_configWizardCompleted;
}

void BackendContext::setConfigWizardCompleted(bool completed)
{
  if (m_configWizardCompleted == completed)
    return;
  m_configWizardCompleted = completed;

  // Persist to QSettings (对齐上游 app_config 首次启动标记)
  QSettings settings;
  settings.setValue(QStringLiteral("wizard/completed"), completed);

  // The first wizard establishes initial presets for an empty document
  // (ProjectDirtyStateManager::update_from_presets). A document already
  // opened, recovered or edited during startup owns its own baseline.
  if (completed && projectViewModel_ && projectViewModel_->currentProjectPath().isEmpty()
      && !projectViewModel_->modelDirty() && projectService_ && !projectService_->loading()
      && !projectService_->isSaving() && projectService_->modelCount() == 0
      && projectService_->plateCount() == 1 && !presetsModified()
      && presetService_ && presetService_->projectPresetNames().isEmpty())
    projectViewModel_->newProject();

  emit configWizardCompletedChanged();
}

// ── U04 (EnableLiteModeDialog): persisted G-code preview lite-mode flag ──

bool BackendContext::gcodePreviewLiteMode() const
{
  return m_gcodePreviewLiteMode;
}

void BackendContext::setGcodePreviewLiteMode(bool enabled)
{
  if (m_gcodePreviewLiteMode == enabled)
    return; // 去重（同 requestSetSidebarCollapsed 模式）
  m_gcodePreviewLiteMode = enabled;

  // Persist to QSettings (fork-only key "gcode_preview_lite_mode").
  QSettings settings;
  settings.setValue(QStringLiteral("gcode_preview_lite_mode"), enabled);
  settings.sync();

  emit gcodePreviewLiteModeChanged();
}

void BackendContext::showConfigWizard()
{
  emit showConfigWizardRequested();
}

void BackendContext::forwardSettingsRequest(const QString &category)
{
  // Phase 56: show/create the correct SettingsDialog for this category.
  // Dialog instances are created once and shown/hidden (not destroyed per open).
  // Step 1: ensure the active preset tier is set before any consumer reads it.
  configViewModel_->setActivePresetTier(category);
  // Step 2: emit signal; QML side connects to create/show the dialog.
  emit settingsRequested(category);
}

void BackendContext::showBedShapeDialog()
{
  emit showBedShapeDialogRequested();
}

void BackendContext::showEditGCodeDialog(const QString &key, const QString &value)
{
  emit showEditGCodeDialogRequested(key, value);
}

void BackendContext::showAMSSettingsDialog()
{
  emit showAMSSettingsDialogRequested();
}

void BackendContext::showFirmwareDialog()
{
  emit showFirmwareDialogRequested();
}

void BackendContext::showWipeTowerDialog()
{
  emit showWipeTowerDialogRequested();
}

void BackendContext::showPrintHostDialog()
{
  emit showPrintHostDialogRequested();
}

void BackendContext::showPluginManagerDialog()
{
  emit showPluginManagerDialogRequested();
}

void BackendContext::showEnableLiteModeDialog()
{
  emit showEnableLiteModeDialogRequested();
}

void BackendContext::showExportPresetBundleDialog()
{
  // Phase 236 (DLG-01): File > Export Preset Bundle entry point (upstream
  // Mainframe menu opens ExportPresetBundleDialog).
  emit showExportPresetBundleDialogRequested();
}

void BackendContext::showSysInfoDialog()
{
  // Phase 236 (DLG-03): Help menu entry for the system-info dump (upstream
  // Help > About > System Information opens a SysInfoDialog).
  emit showSysInfoDialogRequested();
}

QVariantMap BackendContext::systemInfo() const
{
  // Phase 236 (DLG-03): runtime environment dump for SysInfoDialog —
  // compile-time constants, graphics-API/GL strings (when an OpenGL context
  // is current), and the key config paths.
  QVariantMap info;
  info.insert(QStringLiteral("appName"), QStringLiteral("EmberSlice"));
  info.insert(QStringLiteral("appVersion"), appVersion());
  info.insert(QStringLiteral("qtVersion"), QString::fromLatin1(qVersion()));
  info.insert(QStringLiteral("buildDate"), QString::fromLatin1(__DATE__));
  info.insert(QStringLiteral("platform"),
              QSysInfo::prettyProductName() + QStringLiteral(" [") + QSysInfo::buildCpuArchitecture() +
                  QStringLiteral("]"));
  // U04: total physical RAM in MB — upstream SysInfoDialog "Total RAM size
  // [MB]" (SysInfoDialog.cpp:59 via total_physical_memory()); the Qt6 build
  // samples it with GlobalMemoryStatusEx on Windows.
#ifdef Q_OS_WINDOWS
  {
    MEMORYSTATUSEX memInfo;
    memInfo.dwLength = sizeof(MEMORYSTATUSEX);
    if (GlobalMemoryStatusEx(&memInfo))
      info.insert(QStringLiteral("totalRamMb"),
                  static_cast<qint64>(memInfo.ullTotalPhys / (1024 * 1024)));
  }
#endif
  // U04: build commit injected by the build system (consumed by the
  // AboutDialog "Build" line, upstream SysInfoDialog.cpp:47 SLIC3R_BUILD_ID);
  // degrades to an empty string when the macro is absent.
#ifdef OWZX_BUILD_COMMIT
  info.insert(QStringLiteral("buildCommit"), QString::fromLatin1(OWZX_BUILD_COMMIT));
#else
  info.insert(QStringLiteral("buildCommit"), QString());
#endif
  // Graphics API selected by the QML runtime (OpenGL is forced at startup).
  // Qt6: QSGRendererInterface::GraphicsApi is not a Q_ENUM, so QMetaEnum
  // cannot stringify it — map manually (main_qml.cpp forces OpenGL).
  const QSGRendererInterface::GraphicsApi api = QQuickWindow::graphicsApi();
  const QString graphicsApi =
      api == QSGRendererInterface::OpenGL ? QStringLiteral("OpenGL") :
      api == QSGRendererInterface::Vulkan ? QStringLiteral("Vulkan") :
      api == QSGRendererInterface::Direct3D11 ? QStringLiteral("Direct3D11") :
      api == QSGRendererInterface::Direct3D12 ? QStringLiteral("Direct3D12") :
      api == QSGRendererInterface::Metal ? QStringLiteral("Metal") :
      api == QSGRendererInterface::Software ? QStringLiteral("Software") :
      api == QSGRendererInterface::Null ? QStringLiteral("Null") :
      QStringLiteral("Unknown");
  info.insert(QStringLiteral("graphicsApi"), graphicsApi);
  // Surface format actually used by the render loop.
  const QSurfaceFormat format = QSurfaceFormat::defaultFormat();
  info.insert(QStringLiteral("surfaceFormat"),
              QStringLiteral("OpenGL %1.%2 %3")
                  .arg(format.majorVersion())
                  .arg(format.minorVersion())
                  .arg(format.profile() == QSurfaceFormat::CoreProfile
                           ? QStringLiteral("Core")
                           : QStringLiteral("Compatibility")));
  // GL vendor/renderer: only readable with a current context; the QML scene
  // thread usually owns one. Missing values degrade to "n/a".
  QString glVendor = QStringLiteral("n/a");
  QString glRenderer = QStringLiteral("n/a");
  QString glVersion = QStringLiteral("n/a");
  QString glslVersion = QStringLiteral("n/a");
  if (QOpenGLContext *context = QOpenGLContext::currentContext())
  {
    QOpenGLFunctions functions(context);
    functions.initializeOpenGLFunctions();
    const unsigned char *vendor = functions.glGetString(GL_VENDOR);
    const unsigned char *renderer = functions.glGetString(GL_RENDERER);
    const unsigned char *version = functions.glGetString(GL_VERSION);
    const unsigned char *glsl = functions.glGetString(GL_SHADING_LANGUAGE_VERSION);
    if (vendor)
      glVendor = QString::fromLatin1(reinterpret_cast<const char *>(vendor));
    if (renderer)
      glRenderer = QString::fromLatin1(reinterpret_cast<const char *>(renderer));
    if (version)
      glVersion = QString::fromLatin1(reinterpret_cast<const char *>(version));
    if (glsl)
      glslVersion = QString::fromLatin1(reinterpret_cast<const char *>(glsl));
  }
  info.insert(QStringLiteral("glVendor"), glVendor);
  info.insert(QStringLiteral("glRenderer"), glRenderer);
  info.insert(QStringLiteral("glVersion"), glVersion);
  // U04: GLSL version (upstream get_gl_info reports it in the OpenGL info
  // block, SysInfoDialog.cpp:186).
  info.insert(QStringLiteral("glslVersion"), glslVersion);
  // Key configuration paths.
  info.insert(QStringLiteral("appDataLocation"),
              QStandardPaths::writableLocation(QStandardPaths::AppDataLocation));
  if (presetService_)
    info.insert(QStringLiteral("userPresetDir"), presetService_->userPresetDir());
  return info;
}

bool BackendContext::presetsModified() const
{
  return configViewModel_ && (configViewModel_->isPrintPresetDirty()
      || configViewModel_->isFilamentPresetDirty() || configViewModel_->isPrinterPresetDirty());
}

QString BackendContext::applyNewProjectPresetChoice(const QString &choice, const QVariantMap &keysByTier)
{
  if (pendingProjectTool_ && !projectToolAuthorized(pendingProjectTool_->id))
    return QStringLiteral("failed");
  if (!presetsModified())
    return QStringLiteral("none");
  if (choice != QStringLiteral("keep") && choice != QStringLiteral("discard"))
    return choice == QStringLiteral("save") ? QStringLiteral("failed") : QStringLiteral("cancel");
  using Action = ConfigViewModel::NewProjectPresetAction;
  const auto action = choice == QStringLiteral("keep") ? Action::Keep : Action::Discard;
  return configViewModel_->applyNewProjectPresets(action, keysByTier) ? choice : QStringLiteral("failed");
}

QStringList BackendContext::modifiedPresetTiers() const
{
  QStringList out;
  if (!configViewModel_)
    return out;
  for (const QString &tier : {QStringLiteral("print"), QStringLiteral("filament"), QStringLiteral("printer")})
    if (configViewModel_->tierModifiedCount(tier) > 0)
      out.append(tier);
  return out;
}

QString BackendContext::applyNewProjectPresetSaveAsSelected(const QVariantMap &namesByTier,
                                                             const QVariantMap &keysByTier,
                                                             const QStringList &overwriteTiers)
{
  if (pendingProjectTool_ && !projectToolAuthorized(pendingProjectTool_->id))
    return QStringLiteral("failed");
  if (!presetsModified())
    return QStringLiteral("none");
  return configViewModel_->applyNewProjectPresets(ConfigViewModel::NewProjectPresetAction::Save,
                                                  keysByTier, namesByTier, overwriteTiers)
      ? QStringLiteral("save") : QStringLiteral("failed");
}

bool BackendContext::projectCommandReady() const
{
  // loadingChanged/savingChanged can re-enter synchronously before the
  // identity, history and dirty baseline have finished changing together.
  return projectService_ && projectViewModel_ && editorViewModel_
      && !changingProject_ && !m_hasPendingSaveBaseline && !projectService_->loadInFlight()
      && !projectService_->isExportingProject3mf() && !projectService_->isExportingGcode3mf()
      && canSave() && !guiBusyNow();
}

bool BackendContext::topbarNewProject()
{
  return resetWorkspaceForNewProject(true);
}

bool BackendContext::resetWorkspaceForNewProject(bool showEditor)
{
  if (pendingProjectTool_ || !projectCommandReady()) {
    postError(tr("请等待当前任务完成后再新建项目"), NotiWarning);
    return false;
  }
  QScopedValueRollback<bool> changing(changingProject_, true);
  const qint64 start = m_latencyClock.elapsed();
  // clearWorkspace BEFORE newProject: clearProject() emits projectChanged and
  // the blanket markDirty() handler below would re-dirty the fresh empty
  // project, making the very next open/quit prompt a bogus unsaved-changes
  // guard. newProject() runs last so isDirty=false is the final state.
  if (editorViewModel_)
    editorViewModel_->clearWorkspace();
  if (configViewModel_)
    configViewModel_->clearProjectEmbeddedPresets();
  if (projectService_) {
    projectService_->setProjectEmbeddedPresets({});
    projectService_->setProjectConfigOverlay({});
  }
  if (projectViewModel_)
  {
    if (presetsModified())
      projectViewModel_->newProjectKeepingPresets();
    else
      projectViewModel_->newProject();
  }
  if (autoSaveService_)
    autoSaveService_->removeSession();
  if (showEditor)
    requestSelectTab(tp3DEditor());
  pushLatencySample(QStringLiteral("topbar-new-project"), int(m_latencyClock.elapsed() - start), QString());
  return true;
}

void BackendContext::applyStartupPagePreference()
{
  // Phase 241 (PAGE-04): the persisted startup-page preference now actually
  // drives the initial page. showHomePage=false + defaultPage=0 (Home) still
  // lands on Home — only showHomePage=false + defaultPage=1 (Prepare) starts
  // on the editor, matching the two upstream app_config keys
  // "show_home_page" / "default_page" consumed at MainFrame startup.
  if (!settingsViewModel_)
    return;
  const int target = (settingsViewModel_->showHomePage()
                          || settingsViewModel_->defaultPage() == 0)
                         ? static_cast<int>(TabPosition::tpHome)
                         : static_cast<int>(TabPosition::tp3DEditor);
  setCurrentPage(target);
}

QString BackendContext::triggerProjectBackup()
{
  // Phase 241 (PAGE-04): write one project snapshot into the app-data backup
  // directory. Upstream backup_switch copies the live project on a
  // seconds-level crash timer (Preferences.cpp:1179); the OWzx delta is a
  // periodic save-on-change backup (minute granularity, driven by the
  // autoSave/autoSaveInterval preferences) — the setting label says exactly
  // that. Returns the backup path, or an empty string when there is no
  // project content to back up or the write failed.
  if (!projectService_ || (projectService_->modelCount() <= 0
      && (!projectViewModel_ || !projectViewModel_->hasUnsavedChanges() || !projectViewModel_->modelDirty())))
    return QString();
  const QString backupDir = QStandardPaths::writableLocation(
                                QStandardPaths::AppDataLocation)
                            + QStringLiteral("/backup");
  if (!QDir().mkpath(backupDir))
    return QString();
  const QString stamp = QDateTime::currentDateTime().toString(
      QStringLiteral("yyyyMMdd-HHmmss"));
  const QString base = projectService_->projectName().isEmpty()
                           ? QStringLiteral("project")
                           : projectService_->projectName();
  // ASCII-safe file-stem sanitize (keep CJK letters, drop path separators).
  QString safeBase;
  for (const QChar &c : base)
    safeBase += (c.isLetterOrNumber() || c == QLatin1Char('-')
                 || c == QLatin1Char('_'))
                    ? c
                    : QLatin1Char('_');
  if (safeBase.isEmpty())
    safeBase = QStringLiteral("project");
  const QString backupPath = backupDir + QStringLiteral("/") + safeBase
                             + QStringLiteral("-") + stamp + QStringLiteral(".3mf");
  // writeProjectSnapshot keeps currentProjectPath_ intact (a backup must not
  // hijack the user's current project file). U8: the snapshot write runs on
  // the save worker (writeProjectSnapshotAsync) so the autoSave tick never
  // stalls the GUI thread mid-frame; the archive outcome lands via
  // snapshotFinished (saved/failed notifications moved there). Returning the
  // path now means "a backup was issued for this path". A busy save engine
  // defers silently — the next autoSave tick retries — instead of raising a
  // false failure for a merely postponed backup.
  if (!projectService_->writeProjectSnapshotAsync(backupPath))
  {
    if (projectService_->isSaving())
      return QString();
    postError(tr("Project backup failed"), NotiError);
    return QString();
  }
  return backupPath;
}

QString BackendContext::urlToLocalPath(const QUrl &url) const
{
  return OWzx::urlToLocalPath(url);
}

void BackendContext::applyIsolatedDialogFolder(QObject *dialog) const
{
  const QString profile = qEnvironmentVariable("OWZX_ISOLATED_HOME");
  if (profile.isEmpty() || !dialog
      || dialog->metaObject()->indexOfProperty("currentFolder") < 0)
    return;

  const QFileInfo profileInfo(profile);
  if (!profileInfo.isAbsolute() || !profileInfo.isDir()
      || profileInfo.canonicalFilePath() != profile)
    return;
  const auto relativeToProfile = [&profile](const QString &directory) {
    const QString path = QFileInfo(directory).canonicalFilePath();
    return path == profile || path.startsWith(profile + QLatin1Char('/'));
  };

  const QDir profileDir(profile);
  const QString jobs = profileDir.filePath(QStringLiteral("jobs"));
  const QDir destination(QFileInfo(jobs).isDir() && relativeToProfile(jobs) ? jobs : profile);
  const QUrl folder = QUrl::fromLocalFile(destination.absolutePath());
  const QUrl file = dialog->property("selectedFile").toUrl();
  if (file.isLocalFile()) {
    const QFileInfo selected(file.toLocalFile());
    if (relativeToProfile(selected.absolutePath())) {
      dialog->setProperty("currentFolder", QUrl::fromLocalFile(selected.absolutePath()));
      return;
    }
    dialog->setProperty("currentFolder", folder);
    // Keep the suggested file name for save dialogs, without letting it
    // change the panel's initial directory to a location outside the profile.
    dialog->setProperty("selectedFile",
                        QUrl::fromLocalFile(destination.filePath(selected.fileName())));
    return;
  }
  const QUrl current = dialog->property("currentFolder").toUrl();
  if (!current.isLocalFile() || !relativeToProfile(current.toLocalFile()))
    dialog->setProperty("currentFolder", folder);
}

bool BackendContext::requestDesktopFile(const QString &filePath)
{
  const QString path = OWzx::urlToLocalPath(filePath);
  if (!QFileInfo(path).isFile() || pendingProjectTool_ || !projectCommandReady())
    return false;
  const bool gcode = path.endsWith(QStringLiteral(".gcode"), Qt::CaseInsensitive);
  if (!gcode && !ProjectService::hasProjectSettings(path))
    return importGeometry(path);
  // The shell owns the unsaved-changes decision, including cancellation.
  if (!isSignalConnected(QMetaMethod::fromSignal(&BackendContext::desktopDocumentRequested)))
    return false;
  emit desktopDocumentRequested(path, gcode);
  return true;
}

// The recovery writer owns this name even between snapshots. Compare
// directories too, since the destination file may not exist yet.
static bool isRecoverySnapshot(const AutoSaveService *service, const QString &path)
{
  if (!service)
    return false;
  const QFileInfo target(path);
  const QFileInfo reserved(service->recoveryFilePath());
  if (target.exists() && reserved.exists() && target == reserved)
    return true;
  return service->isRecoveryPath(path);
}

void BackendContext::newProject(ProjectDone done, OWzx::ToolCallGuard guard)
{
  requestProjectTool(QStringLiteral("new"), {}, std::move(done), std::move(guard));
}

void BackendContext::openProject(const QString &path, ProjectDone done, OWzx::ToolCallGuard guard)
{
  requestProjectTool(QStringLiteral("open"), path, std::move(done), std::move(guard));
}

void BackendContext::openGcodePreview(const QString &path, ProjectDone done, OWzx::ToolCallGuard guard)
{
  requestProjectTool(QStringLiteral("gcode"), path, std::move(done), std::move(guard));
}

void BackendContext::saveProject(const QString &path, ProjectDone done, OWzx::ToolCallGuard guard)
{
  requestProjectTool(QStringLiteral("save"), path, std::move(done), std::move(guard));
}

void BackendContext::requestProjectTool(const QString &action, const QString &path,
                                        ProjectDone done, OWzx::ToolCallGuard guard)
{
  if (!done)
    return;
  if (!guard || !guard() || pendingProjectTool_ || !projectCommandReady()) {
    done(false, {});
    return;
  }

  const bool save = action == QStringLiteral("save");
  const bool current = save && path.isEmpty();
  const QString target = current ? projectViewModel_->currentProjectPath() : path;
  const QFileInfo file(target);
  const bool replace = save && file.exists();
  const bool gcode = action == QStringLiteral("gcode");
  const bool validType = gcode ? file.suffix().compare(QStringLiteral("gcode"), Qt::CaseInsensitive) == 0
                               : OWzx::isProjectArchivePath(target);
  if (action != QStringLiteral("new")
      && (!file.isAbsolute() || !validType
          || isRecoverySnapshot(autoSaveService_, target)
          || (current && !projectViewModel_->hasWritableProjectPath())
          || (!save && !file.isFile())
          || (save && (file.isSymLink() || (replace && (!file.isFile() || !file.isWritable())))))) {
    done(false, {});
    return;
  }

  const QString source = projectViewModel_->currentProjectPath();
  if (gcode || action == QStringLiteral("open")) {
    // The input selected for opening must remain the same while the
    // operator decides whether to save the current document.
    const auto version = OWzx::ExportDestination::fileVersion(target);
    guard = [this, guard = std::move(guard), source, target, version] {
      return guard() && projectViewModel_->currentProjectPath() == source
          && OWzx::ExportDestination::fileVersion(target) == version;
    };
  } else if (action == QStringLiteral("new")) {
    guard = [this, guard = std::move(guard), source] {
      return guard() && projectViewModel_->currentProjectPath() == source;
    };
  } else if (save) {
    // Bind approval to this document and destination. A newly created
    // destination is protected again at publication by publishNewFile.
    const QString parent = file.absoluteDir().canonicalPath();
    const auto version = OWzx::ExportDestination::fileVersion(target);
    guard = [this, guard = std::move(guard), source, target, current, parent, version] {
      return guard() && projectViewModel_->currentProjectPath() == source
          && (!current || projectViewModel_->hasWritableProjectPath())
          && QFileInfo(target).absoluteDir().canonicalPath() == parent
          && OWzx::ExportDestination::fileVersion(target) == version;
    };
  }

  const QString id = QUuid::createUuid().toString(QUuid::WithoutBraces);
  pendingProjectTool_ = std::make_unique<PendingProjectTool>(
      PendingProjectTool{id, action, target, replace, std::move(done), std::move(guard), {}});
  // The active shell must claim this request synchronously. A hidden or
  // absent shell cannot bypass the unsaved-changes or overwrite dialog.
  emit projectToolRequested(id, action, target, replace);
  if (pendingProjectTool_ && pendingProjectTool_->id == id && !pendingProjectTool_->owner)
    resolveProjectTool(id, false);
}

bool BackendContext::claimProjectTool(const QString &id, QObject *owner)
{
  if (!owner || !pendingProjectTool_ || pendingProjectTool_->id != id || pendingProjectTool_->owner)
    return false;
  pendingProjectTool_->owner = connect(owner, &QObject::destroyed, this, [this, id] {
    resolveProjectTool(id, false);
  });
  return true;
}

bool BackendContext::projectToolAuthorized(const QString &id) const
{
  return pendingProjectTool_ && pendingProjectTool_->id == id && pendingProjectTool_->owner
      && pendingProjectTool_->authorized() && projectCommandReady();
}

bool BackendContext::saveBeforeProjectTool(const QString &id, const QString &filePath)
{
  if (!projectToolAuthorized(id) || pendingProjectTool_->action == QStringLiteral("save"))
    return false;
  const bool current = filePath.isEmpty();
  const QString target = current ? projectViewModel_->currentProjectPath() : OWzx::dialogOutputPath(filePath);
  if ((pendingProjectTool_->action == QStringLiteral("open") || pendingProjectTool_->action == QStringLiteral("gcode"))
      && QFileInfo(target) == QFileInfo(pendingProjectTool_->path))
    return false; // Do not replace the requested input while saving the previous document.
  if (current && !projectViewModel_->hasWritableProjectPath())
    return false;
  // Rejecting the parent dialog also withdraws its outstanding save. The
  // writer itself owns the busy flag, so only check the live request here.
  return dispatchProjectSave(target, QFileInfo::exists(target) ? SaveMode::Replace : SaveMode::Create,
                             {}, [this, id] {
    return pendingProjectTool_ && pendingProjectTool_->id == id && pendingProjectTool_->authorized();
  });
}

void BackendContext::resolveProjectTool(const QString &id, bool approved)
{
  if (!pendingProjectTool_ || pendingProjectTool_->id != id)
    return;
  const bool proceed = approved && projectToolAuthorized(id);
  auto request = std::move(pendingProjectTool_);
  disconnect(request->owner);
  if (proceed) {
    if (request->action == QStringLiteral("new")) {
      request->done(topbarNewProject(), {});
      return;
    }
    if (request->action == QStringLiteral("gcode")) {
      if (openGuardedGcode(request->path, request->authorized, request->done))
        return;
    } else if (request->action == QStringLiteral("open")) {
      if (openProjectDocument(request->path, {}, request->done, request->authorized))
        return;
    } else if (dispatchProjectSave(request->path, request->replace ? SaveMode::Replace : SaveMode::Create,
                                   request->done, request->authorized)) {
      return;
    }
  }
  request->done(false, {});
}

bool BackendContext::topbarOpenProject(const QString &filePath)
{
  return openProjectDocument(filePath, {});
}

bool BackendContext::openProjectDocument(const QString &filePath,
                                         const AutoSaveService::RestoreDone &recoveryDone,
                                         ProjectDone done, OWzx::ToolCallGuard guard)
{
  const qint64 start = m_latencyClock.elapsed();
  const QString path = OWzx::urlToLocalPath(filePath);
  if (path.isEmpty() || pendingProjectTool_ || !projectCommandReady())
    return false;
  const QString localPath = QFileInfo(path).absoluteFilePath();
  const bool archive = OWzx::isProjectArchivePath(localPath);
  if (!archive && !localPath.endsWith(QStringLiteral(".json"), Qt::CaseInsensitive))
    return !recoveryDone && !done && importGeometry(localPath);

  const bool recovered = recoveryDone || isRecoverySnapshot(autoSaveService_, localPath);
  const auto finish = [this, localPath, recoveryDone, recovered, done](bool success) {
    if (success) {
      if (!recovered && autoSaveService_)
        autoSaveService_->removeSession();
      editorViewModel_->clearUndoStack();
      if (recovered)
        projectViewModel_->adoptRecoveredProject(localPath);
      else
        projectViewModel_->openProject(localPath);
      requestSelectTab(tp3DEditor());
    } else {
      // Model changes are coalesced while loading. If an intervening edit
      // invalidated this open, publish that edit against the old baseline.
      projectViewModel_->markDirty();
      projectViewModel_->refreshFileTree();
    }
    changingProject_ = false;
    if (recoveryDone)
      recoveryDone(success);
    if (done)
      done(success, success ? localPath : QString{});
  };

  // An asynchronous read can finish after a new edit or a revoked tool
  // approval. Check both at the service's last pre-adoption boundary.
  changingProject_ = true;
  bool loaded;
  if (archive) {
    const auto model = projectService_->projectStateFingerprint();
    const auto presets = presetsFingerprintOf();
    const auto version = OWzx::ExportDestination::fileVersion(localPath);
    auto canCommit = [this, model, presets, localPath, version, guard = std::move(guard)] {
      return (!guard || guard()) && !sliceService_->blocksEditing()
          && OWzx::ExportDestination::fileVersion(localPath) == version
          && model == projectService_->projectStateFingerprint() && presets == presetsFingerprintOf();
    };
    loaded = projectService_->loadProjectGuarded(localPath, recovered, std::move(canCommit), finish);
  } else {
    loaded = projectService_->loadProject(localPath);
    if (loaded)
      finish(true);
  }
  if (!loaded)
    changingProject_ = false;
  pushLatencySample(QStringLiteral("topbar-open-project"), int(m_latencyClock.elapsed() - start), localPath);
  return loaded;
}

// MainFrame::load_config_file. Read the selection off the GUI thread.
void BackendContext::beginPresetImport(const QVariantList &urls)
{
  if (presetImportActive_ || !presetService_ || urls.isEmpty())
    return;
  presetImportActive_ = true;
  QStringList paths;
  for (const auto &url : urls) {
    const auto path = OWzx::urlToLocalPath(url.toString());
    if (path.isEmpty()) {
      finishPresetImport(-1);
      return;
    }
    paths.append(path);
    importLabel_ = paths.size() == 1 ? QFileInfo(path).fileName() : importLabel_ + ", " + QFileInfo(path).fileName();
  }

  auto *watcher = new QFutureWatcher<std::shared_ptr<OWzx::PresetImport>>(this);
  connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
    watcher->deleteLater();
    presetImport_ = watcher->result();
    if (!presetImport_ || !presetService_->checkPresetImport(*presetImport_)) {
      finishPresetImport(-1);
      return;
    }
    presetConflicts_ = presetImport_->conflicts.keys();
    advancePresetImport();
  });
  watcher->setFuture(QtConcurrent::run(&PresetService::readPresetImport, paths, presetService_->userPresetDir()));
}

void BackendContext::advancePresetImport()
{
  if (!presetConflicts_.isEmpty()) {
    awaitingPreset_ = presetConflicts_.takeFirst();
    emit presetImportConflict(awaitingPreset_);
    return;
  }
  finishPresetImport(presetService_->applyPresetImport(*presetImport_, approvedPresetNames_));
}

void BackendContext::resolvePresetImport(const QString &decision)
{
  if (!presetImport_ || awaitingPreset_.isEmpty())
    return;
  const bool replaceAll = decision == QStringLiteral("replaceAll");
  if (replaceAll || decision == QStringLiteral("replace"))
    approvedPresetNames_.insert(awaitingPreset_);
  else if (decision != QStringLiteral("skip") && decision != QStringLiteral("skipAll")) {
    finishPresetImport(0);
    return;
  }
  if (replaceAll)
    for (const auto &name : std::as_const(presetConflicts_))
      approvedPresetNames_.insert(name);
  if (replaceAll || decision == QStringLiteral("skipAll"))
    presetConflicts_.clear();
  awaitingPreset_.clear();
  QTimer::singleShot(0, this, &BackendContext::advancePresetImport);
}

void BackendContext::finishPresetImport(int count)
{
  const bool scriptsRemoved = presetImport_ && presetImport_->scriptsRemoved;
  presetImport_.reset();
  presetConflicts_.clear();
  awaitingPreset_.clear();
  approvedPresetNames_.clear();
  if (count > 0)
    postNotification((scriptsRemoved ? tr("Imported %1 presets without post-processing scripts. Review and add scripts manually.")
                                     : tr("Imported presets (%1)")).arg(count), tr("Import result"));
  else if (count < 0)
    postError(tr("Could not import presets from %1").arg(importLabel_), NotiError);
  importLabel_.clear();
  presetImportActive_ = false;
  emit presetImportFinished(count);
}

// Synchronous local tool entry. Never authorizes replacing an existing preset.
bool BackendContext::topbarImportConfigs(const QString &filePath)
{
  const qint64 start = m_latencyClock.elapsed();
  const QString localPath = OWzx::urlToLocalPath(filePath);
  if (localPath.isEmpty() || !presetService_)
    return false;

  const int imported = presetService_->importBundleFile(localPath);
  if (imported > 0)
    postNotification(tr("Imported presets (%1)").arg(imported), tr("Import result"));
  else
    postError(tr("Could not import presets from %1").arg(QFileInfo(localPath).fileName()), NotiError);
  pushLatencySample(QStringLiteral("topbar-import-configs"),
                    int(m_latencyClock.elapsed() - start), localPath);
  return imported > 0;
}

bool BackendContext::topbarImportModel(const QString &filePath)
{
  const QString path = OWzx::urlToLocalPath(filePath);
  if (!QFileInfo(path).isFile() || pendingProjectTool_ || !projectCommandReady())
    return false;
  // Plater::open_3mf_file, default ask_when_relevant. The project choice
  // goes through the same document guard as desktop open, never loadFile.
  if (projectService_->modelCount() > 0 && OWzx::isProjectArchivePath(path)
      && path.endsWith(QStringLiteral(".3mf"), Qt::CaseInsensitive)) {
    if (!isSignalConnected(QMetaMethod::fromSignal(&BackendContext::projectImportChoiceRequested)))
      return false;
    emit projectImportChoiceRequested(path);
    return true;
  }
  return requestDesktopFile(path);
}

bool BackendContext::importGeometry(const QString &filePath)
{
  if (filePath.isEmpty() || pendingProjectTool_ || !projectCommandReady())
    return false;
  const qint64 start = m_latencyClock.elapsed();
  const bool loaded = editorViewModel_->loadFile(filePath);
  // projectChanged and the import undo command publish the actual edit.
  // A rejected or cancelled dispatch cannot dirty or rename the document.
  if (loaded)
    requestSelectTab(tp3DEditor());
  pushLatencySample(QStringLiteral("topbar-import-model"), int(m_latencyClock.elapsed() - start), filePath);
  return loaded;
}

void BackendContext::prepareProjectPresetSnapshot()
{
  if (!projectService_ || !configViewModel_)
    return;
  projectService_->setProjectConfigOverlay(configViewModel_->projectPresetConfigOverlay());
  projectService_->setProjectEmbeddedPresets(configViewModel_->projectEmbeddedPresets());
}

bool BackendContext::topbarSaveProject()
{
  return !pendingProjectTool_ && projectViewModel_
      && dispatchProjectSave(projectViewModel_->currentProjectPath(), SaveMode::Current);
}

bool BackendContext::topbarExportModel(const QString &filePath)
{
  const auto path = OWzx::dialogOutputPath(filePath);
  if (path.endsWith(QStringLiteral(".json"), Qt::CaseInsensitive)) {
    if (canSave() && projectService_ && projectService_->exportProjectMetadata(path)) {
      postNotification(QFileInfo(path).fileName(), tr("导出完成"), NotiSuccess);
      return true;
    }
    postError(tr("模型导出失败"), NotiError);
    return false;
  }
  if (!path.isEmpty() && editorViewModel_ && editorViewModel_->exportModel(path, QFileInfo(path).suffix()))
    return true; // modelExportFinished delivers the actual outcome.
  postError(tr("模型导出失败"), NotiError);
  return false;
}

bool BackendContext::topbarSaveProjectAs(const QString &filePath)
{
  return !pendingProjectTool_ && dispatchProjectSave(OWzx::dialogOutputPath(filePath), SaveMode::SaveAs);
}

bool BackendContext::dispatchProjectSave(const QString &path, SaveMode mode, ProjectDone done,
                                         OWzx::ToolCallGuard guard)
{
  if (!projectCommandReady()) {
    postError(tr("切片/任务进行中，暂无法保存项目"), NotiWarning);
    return false;
  }
  const bool current = mode == SaveMode::Current;
  if (path.isEmpty() || (current && !projectViewModel_->hasWritableProjectPath()))
    return false;
  if (isRecoverySnapshot(autoSaveService_, path)) {
    postError(tr("此文件用于自动恢复，请另选保存位置。"), NotiWarning);
    return false;
  }

  const qint64 start = m_latencyClock.elapsed();
  // Reserve both the dispatch-time baseline and the terminal callback
  // before snapshot preparation can re-enter through a signal.
  m_hasPendingSaveBaseline = true;
  // Establish an undo merge boundary before dispatch. A later stroke on
  // the same volume must never absorb the state being written. Only the
  // committed fingerprint, not QUndoStack::isClean(), drives the guard.
  if (auto *manager = editorViewModel_->undoRedoManager())
    manager->stack()->setClean();
  m_pendingSaveModelFingerprint = projectService_->projectStateFingerprint();
  m_pendingSavePresetsFingerprint = presetsFingerprintOf();
  pendingSaveDone_ = std::move(done);
  const bool dispatched = current ? projectService_->saveProjectAsync(path)
      : mode == SaveMode::SaveAs ? projectService_->saveProjectAsAsync(path)
      : projectService_->saveProjectAsGuarded(path, mode == SaveMode::Replace, std::move(guard));
  if (!dispatched) {
    m_hasPendingSaveBaseline = false;
    pendingSaveDone_ = {};
    postError(projectService_->lastError(), NotiError);
  }
  pushLatencySample(current ? QStringLiteral("topbar-save-project") : QStringLiteral("topbar-save-project-as"),
                    int(m_latencyClock.elapsed() - start), current ? QString{} : path);
  return dispatched;
}

int BackendContext::beginLatency(const QString &operation, const QString &detail)
{
  if (operation.isEmpty())
    return -1;
  const int token = m_latencyNextToken++;
  m_pendingLatencies.insert(token, PendingLatency{operation, detail, m_latencyClock.elapsed()});
  return token;
}

void BackendContext::endLatency(int token)
{
  const auto it = m_pendingLatencies.find(token);
  if (it == m_pendingLatencies.end())
    return;
  const PendingLatency pending = it.value();
  m_pendingLatencies.erase(it);
  const int elapsedMs = int(m_latencyClock.elapsed() - pending.startMs);
  pushLatencySample(pending.operation, elapsedMs, pending.detail);
}

void BackendContext::recordLatency(const QString &operation, int elapsedMs, const QString &detail)
{
  pushLatencySample(operation, elapsedMs, detail);
}

void BackendContext::resetLatency()
{
  m_pendingLatencies.clear();
  m_latencyStats.clear();
  m_lastLatencyOperation.clear();
  m_lastLatencyMs = 0;
  emit latencyChanged();
}

QString BackendContext::latencyBrief() const
{
  const auto tabIt = m_latencyStats.find(QStringLiteral("tab-switch"));
  if (tabIt == m_latencyStats.end() || tabIt->count == 0)
    return QStringLiteral("Latency: --");

  const auto &s = tabIt.value();
  const int avgMs = s.totalMs / s.count;
  const int p95Ms = percentile95(s.samples);
  return QStringLiteral("Tab %1ms | Avg %2ms | P95 %3ms")
      .arg(s.lastMs)
      .arg(avgMs)
      .arg(p95Ms);
}

QString BackendContext::lastLatencyOperation() const
{
  return m_lastLatencyOperation;
}

