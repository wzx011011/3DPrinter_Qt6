#include "BackendContext.h"

#include <QFileInfo>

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
#include <QUrl>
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
  info.insert(QStringLiteral("appName"), QStringLiteral("OWzx Slicer"));
  info.insert(QStringLiteral("appVersion"), QStringLiteral("2.4.0-dev (Qt6 QML)"));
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
  return configViewModel_ && configViewModel_->globalModifiedCount() > 0;
}

QString BackendContext::applyNewProjectPresetChoice(const QString &choice)
{
  if (!configViewModel_)
    return QStringLiteral("none");
  if (!presetsModified())
    return QStringLiteral("none");
  if (choice == QStringLiteral("keep"))
    return QStringLiteral("keep");
  if (choice == QStringLiteral("discard"))
  {
    for (const QString &tier : {QStringLiteral("printer"), QStringLiteral("filament"), QStringLiteral("print")})
      configViewModel_->revertPresetForTier(tier);
    return QStringLiteral("discard");
  }
  if (choice == QStringLiteral("save"))
    return QStringLiteral("failed");
  return QStringLiteral("cancel");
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

QString BackendContext::applyNewProjectPresetSaveAsMap(const QVariantMap &namesByTier)
{
  if (!configViewModel_ || !presetsModified())
    return QStringLiteral("none");
  static const struct { const char *tier; int category; } kTiers[] = {
      {"print", 0}, {"filament", 1}, {"printer", 2}};
  // Prevalidate ALL tiers before writing anything.
  for (const auto &kt : kTiers)
  {
    const QString tier = QString::fromLatin1(kt.tier);
    if (configViewModel_->tierModifiedCount(tier) <= 0)
      continue;
    const QString newName = namesByTier.value(tier).toString().trimmed();
    if (newName.isEmpty())
      return QStringLiteral("failed");
    if (configViewModel_->savePresetNameErrorCode(kt.category, newName) != 0)
      return QStringLiteral("failed");
  }
  for (const auto &kt : kTiers)
  {
    const QString tier = QString::fromLatin1(kt.tier);
    if (configViewModel_->tierModifiedCount(tier) <= 0)
      continue;
    const QString newName = namesByTier.value(tier).toString().trimmed();
    const QString base = tier == QStringLiteral("printer") ? configViewModel_->currentPrinterPreset()
                       : tier == QStringLiteral("filament") ? configViewModel_->currentFilamentPreset()
                                                            : configViewModel_->currentPrintPreset();
    QVariantMap overrides;
    {
      const QVariantMap edited = configViewModel_->editableValuesMapForTier(tier);
      for (int i = 0; i < configViewModel_->tierModifiedCount(tier); ++i)
      {
        const QString key = configViewModel_->tierModifiedKey(tier, i);
        if (!key.isEmpty() && edited.contains(key))
          overrides.insert(key, edited.value(key));
      }
    }
    if (!configViewModel_->createPresetFromBase(kt.category, newName, base, overrides, false))
      return QStringLiteral("failed");
  }
  return QStringLiteral("save");
}

QString BackendContext::applyNewProjectPresetSaveAsSelected(const QVariantMap &namesByTier,
                                                              const QVariantMap &keysByTier)
{
  if (!configViewModel_ || !presetsModified())
    return QStringLiteral("none");
  static const struct { const char *tier; int category; } kTiers[] = {
      {"print", 0}, {"filament", 1}, {"printer", 2}};
  for (const auto &kt : kTiers)
  {
    const QString tier = QString::fromLatin1(kt.tier);
    if (configViewModel_->tierModifiedCount(tier) <= 0)
      continue;
    const QString newName = namesByTier.value(tier).toString().trimmed();
    if (newName.isEmpty() || configViewModel_->savePresetNameErrorCode(kt.category, newName) != 0)
      return QStringLiteral("failed");
  }
  for (const auto &kt : kTiers)
  {
    const QString tier = QString::fromLatin1(kt.tier);
    if (configViewModel_->tierModifiedCount(tier) <= 0)
      continue;
    const QString newName = namesByTier.value(tier).toString().trimmed();
    const QString base = tier == QStringLiteral("printer") ? configViewModel_->currentPrinterPreset()
                       : tier == QStringLiteral("filament") ? configViewModel_->currentFilamentPreset()
                                                            : configViewModel_->currentPrintPreset();
    if (keysByTier.contains(tier) && keysByTier.value(tier).toStringList().isEmpty())
      continue;
    const QStringList selected = keysByTier.value(tier).toStringList();
    const QVariantMap edited = configViewModel_->editableValuesMapForTier(tier);
    QVariantMap overrides;
    for (int i = 0; i < configViewModel_->tierModifiedCount(tier); ++i)
    {
      const QString key = configViewModel_->tierModifiedKey(tier, i);
      if (!key.isEmpty() && edited.contains(key) && selected.contains(key))
        overrides.insert(key, edited.value(key));
    }
    if (overrides.isEmpty())
      continue;
    if (!configViewModel_->createPresetFromBase(kt.category, newName, base, overrides, false))
      return QStringLiteral("failed");
  }
  return QStringLiteral("save");
}

void BackendContext::topbarNewProject()
{
  const qint64 start = m_latencyClock.elapsed();
  // clearWorkspace BEFORE newProject: clearProject() emits projectChanged and
  // the blanket markDirty() handler below would re-dirty the fresh empty
  // project, making the very next open/quit prompt a bogus unsaved-changes
  // guard. newProject() runs last so isDirty=false is the final state.
  if (editorViewModel_)
    editorViewModel_->clearWorkspace();
  if (projectViewModel_)
    projectViewModel_->newProject();
  setCurrentPage(1);
  pushLatencySample(QStringLiteral("topbar-new-project"), int(m_latencyClock.elapsed() - start), QString());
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
  if (!projectService_ || projectService_->modelCount() <= 0)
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

bool BackendContext::topbarOpenProject(const QString &filePath)
{
  const qint64 start = m_latencyClock.elapsed();
  const QUrl url(filePath);
  const QString localPath = url.isLocalFile() ? url.toLocalFile() : filePath;
  if (localPath.isEmpty())
    return false;

  // U8 复核（阻塞 1）: 在飞保存持有工程身份——其交付会把派发时工程的记账
  // 盖到这里的加载结果上。service 层 loadProject/loadFile 已加 saving_ 忙拒；
  // 这里提前拒绝的原因是双重的：省得用户等加载失败，以及防止下方的
  // loadProject→editor 导入回退链把忙拒绝误当坏文件、把工程当模型导入。
  if (projectService_ && projectService_->isSaving())
  {
    postError(tr("保存任务进行中，暂无法打开项目"), NotiWarning);
    pushLatencySample(QStringLiteral("topbar-open-project"), int(m_latencyClock.elapsed() - start), localPath);
    return false;
  }

  // Phase 237 (VIEW-05): .3mf/.cxprj project opens route through
  // ProjectService::loadProject, which loads with LoadModel|LoadConfig
  // and emits projectConfigLoaded so the embedded config/presets apply
  // (upstream Plater::load_project / load_files is_project_file path;
  // the wiring above forwards projectConfigLoaded to
  // ConfigViewModel::applyProjectConfig). Plain model imports keep the
  // loadFile path (LoadModel only).
  const QString suffix = QFileInfo(localPath).suffix().toLower();
  bool loaded = false;
  if ((suffix == QStringLiteral("3mf") || suffix == QStringLiteral("cxprj"))
      && projectService_)
  {
    loaded = projectService_->loadProject(localPath);
    if (loaded && editorViewModel_)
      editorViewModel_->refreshAfterLoad();
  }
  if (!loaded)
    loaded = editorViewModel_ ? editorViewModel_->loadFile(localPath) : false;

  // In Mock mode (no libslic3r), loadFile() fails for 3MF — try JSON project load
  if (!loaded && projectService_)
  {
    loaded = projectService_->loadProject(localPath);
    if (loaded && editorViewModel_)
    {
      editorViewModel_->refreshAfterLoad();
      setCurrentPage(1);
    }
  }

  if (loaded)
  {
    if (projectViewModel_)
      projectViewModel_->openProject(localPath);
    setCurrentPage(1);
    // Phase 236 (DLG-03): the 3MF version notice is emitted by the
    // projectVersionInfoChanged connection above (the parse runs on the
    // load worker thread; this call site would race it).
  }
  pushLatencySample(QStringLiteral("topbar-open-project"), int(m_latencyClock.elapsed() - start), localPath);
  return loaded;
}

// Phase 237 (VIEW-02): Import Configs (upstream MainFrame::load_config_file,
// MainFrame.cpp:3204-3247). The upstream file dialog accepts
// *.json/zip/orca_* files; the OWzx import surface with a real consumer is
// the .json bundle (PresetService::importBundle), so the QML dialog
// filters .json and this entry routes there. The import result surfaces as
// a notification (upstream shows a summary dialog).
bool BackendContext::topbarImportConfigs(const QString &filePath)
{
  const qint64 start = m_latencyClock.elapsed();
  const QUrl url(filePath);
  const QString localPath = url.isLocalFile() ? url.toLocalFile() : filePath;
  if (localPath.isEmpty() || !presetService_)
    return false;

  const bool imported = presetService_->importBundle(localPath);
  if (imported)
    postNotification(tr("There is 1 config imported."),
                     tr("Import result"));
  else
    postError(tr("Config import failed: %1").arg(QFileInfo(localPath).fileName()), NotiError);
  pushLatencySample(QStringLiteral("topbar-import-configs"),
                    int(m_latencyClock.elapsed() - start), localPath);
  return imported;
}

bool BackendContext::topbarImportModel(const QString &filePath)
{
  const qint64 start = m_latencyClock.elapsed();
  const QUrl url(filePath);
  const QString localPath = url.isLocalFile() ? url.toLocalFile() : filePath;
  if (localPath.isEmpty())
    return false;

  const bool loaded = editorViewModel_ ? editorViewModel_->loadFile(localPath) : false;
  if (loaded)
  {
    if (projectViewModel_)
    {
      projectViewModel_->importModel(QStringList{localPath});
      // Phase 241 (PAGE-02): keep the ProjectPage resource tree in sync with
      // the freshly imported objects (import marks dirty, tree re-reads the
      // live service state).
      projectViewModel_->refreshFileTree();
    }
    setCurrentPage(1);
  }
  pushLatencySample(QStringLiteral("topbar-import-model"), int(m_latencyClock.elapsed() - start), localPath);
  return loaded;
}

QVariantList BackendContext::collectProjectEmbeddedPresets() const
{
  // G-13: the current tier selections ride the saved 3MF as project presets
  // (upstream save_project -> project_presets). Values come from the preset
  // service store; names from the tier selections.
  QVariantList embed;
  if (!presetService_ || !configViewModel_)
    return embed;
  struct Tier
  {
    int category;
    QString (ConfigViewModel::*nameFn)() const;
  };
  const Tier tiers[] = {
      {PresetService::PrinterCat, &ConfigViewModel::currentPrinterPreset},
      {PresetService::FilamentCat, &ConfigViewModel::currentFilamentPreset},
      {PresetService::PrintCat, &ConfigViewModel::currentPrintPreset},
  };
  for (const Tier &tier : tiers) {
    const QString name = (configViewModel_->*tier.nameFn)();
    if (name.isEmpty() || !presetService_->hasPreset(name))
      continue;
    QVariantMap entry;
    entry.insert(QStringLiteral("category"), tier.category);
    entry.insert(QStringLiteral("name"), name);
    QVariantMap values;
    const QHash<QString, QVariant> presetValues = presetService_->presetValues(name);
    for (auto it = presetValues.constBegin(); it != presetValues.constEnd(); ++it)
      values.insert(it.key(), it.value());
    entry.insert(QStringLiteral("values"), values);
    entry.insert(QStringLiteral("inherits"), presetService_->presetInherits(name));
    embed.append(entry);
  }
  return embed;
}

bool BackendContext::topbarSaveProject()
{
  const qint64 start = m_latencyClock.elapsed();
  if (!projectViewModel_)
    return false;

  // R-P1.I (CONTEXT safety, canSave()): U8 复核更新依据——保存不再在 GUI 线程
  // 序列化 Model（写盘已移 save worker），但快照构建仍在 GUI 线程读取 live
  // Model/盘列表，且交付会改工程记账，与切片 worker 的模型读仍然互斥，门
  // 保留。The gate lives here (not per-QML-entry) so Ctrl+S and both File
  // menus inherit it.
  if (!canSave())
  {
    // Transient gate: the action is deferred, nothing failed/broken —
    // warning grade, not the red error block (U1 severity sweep).
    postError(tr("切片/任务进行中，暂无法保存项目"), NotiWarning);
    return false;
  }

  if (projectViewModel_->currentProjectPath().isEmpty())
    return false;

  // 实际保存项目数据到磁盘（对齐上游 Plater::save_project）
  // v5.16 (PSET2-06): overlay the preset selection state (tier preset ids +
  // per-extruder filament_presets vector) into the stored project config so
  // a reload restores it (upstream embeds the PresetBundle selections).
  if (projectService_ && configViewModel_) {
    projectService_->setProjectConfigOverlay(configViewModel_->projectPresetConfigOverlay());
    // G-13: embed the current tier selections (upstream save_project carries
    // them as project presets in the archive).
    projectService_->setProjectEmbeddedPresets(collectProjectEmbeddedPresets());
  }
  // U8: dispatch the write to the save worker instead of serializing the 3MF
  // on this (GUI) thread — Ctrl+S no longer freezes for the duration of the
  // archive write. The terminal outcome (success toast + ProjectViewModel
  // bookkeeping + failure reason) lands via saveFinished.
  const QString savePath = projectViewModel_->currentProjectPath();
  const QString saveSuffix = QFileInfo(savePath).suffix().toLower();
  const bool jsonTarget = saveSuffix != QLatin1String("3mf")
                       && saveSuffix != QLatin1String("cxprj");
  // AU-dirty review: capture the baseline fingerprints in the same GUI turn
  // as the snapshot dispatch; edits during the async write stay dirty.
  m_pendingSaveModelFingerprint = projectService_ ? projectService_->projectStateFingerprint() : 0;
  m_pendingSavePresetsFingerprint = presetsFingerprintOf();
  m_hasPendingSaveBaseline = true;
  const bool dispatched = projectService_ && projectService_->saveProjectAsync(savePath);
  if (!dispatched)
  {
    m_hasPendingSaveBaseline = false;
    return handleSaveDispatchRejected(jsonTarget, "topbar-save-project", start, QString());
  }
  // U8: the sample now measures GUI dispatch latency; the write completes on
  // the worker and reports through saveFinished.
  pushLatencySample(QStringLiteral("topbar-save-project"), int(m_latencyClock.elapsed() - start), QString());
  return true;
}

bool BackendContext::topbarSaveProjectAs(const QString &filePath)
{
  const qint64 start = m_latencyClock.elapsed();
  if (!projectViewModel_)
    return false;

  // R-P1.I: same gate as topbarSaveProject (U8 复核依据：快照构建读 live
  // Model、交付改工程记账，与切片 worker 互斥)。
  if (!canSave())
  {
    // Transient gate: the action is deferred, nothing failed/broken —
    // warning grade, not the red error block (U1 severity sweep).
    postError(tr("切片/任务进行中，暂无法保存项目"), NotiWarning);
    return false;
  }

  const QUrl url(filePath);
  const QString localPath = url.isLocalFile() ? url.toLocalFile() : filePath;
  if (localPath.isEmpty())
    return false;

  // 实际保存项目数据到磁盘
  // v5.16 (PSET2-06): same preset-selection overlay as topbarSaveProject.
  if (projectService_ && configViewModel_)
    projectService_->setProjectConfigOverlay(configViewModel_->projectPresetConfigOverlay());
  // G-13: embed the current tier selections as above.
  if (projectService_)
    projectService_->setProjectEmbeddedPresets(collectProjectEmbeddedPresets());
  // U8: same save-worker dispatch as topbarSaveProject; the SaveAs
  // bookkeeping (current project identity + dirty clear + recent projects)
  // and the success toast land via saveFinished.
  const QString asSuffix = QFileInfo(localPath).suffix().toLower();
  const bool jsonTarget = asSuffix != QLatin1String("3mf")
                       && asSuffix != QLatin1String("cxprj");
  m_pendingSaveModelFingerprint = projectService_ ? projectService_->projectStateFingerprint() : 0;
  m_pendingSavePresetsFingerprint = presetsFingerprintOf();
  m_hasPendingSaveBaseline = true;
  const bool dispatched = projectService_
                              && projectService_->saveProjectAsAsync(localPath);
  if (!dispatched)
  {
    m_hasPendingSaveBaseline = false;
    return handleSaveDispatchRejected(jsonTarget, "topbar-save-project-as", start, localPath);
  }
  pushLatencySample(QStringLiteral("topbar-save-project-as"), int(m_latencyClock.elapsed() - start), localPath);
  return true;
}

bool BackendContext::handleSaveDispatchRejected(bool jsonTarget,
                                                const char *latencyName,
                                                qint64 start,
                                                const QString &detail)
{
  // U8 复核（中 3）: the shared rejection tail of topbarSaveProject /
  // topbarSaveProjectAs (the two near-identical isSaving fallback blocks).
  if (projectService_ && projectService_->isSaving())
  {
    // A save job is already writing: treat as accepted so the Ctrl+S
    // fallback (main.qml opens Save-As on false) does not fire; the running
    // job delivers the real result.
    postError(tr("保存任务进行中，已忽略本次保存"), NotiWarning);
    pushLatencySample(QLatin1String(latencyName), int(m_latencyClock.elapsed() - start), detail);
    return true;
  }
  if (!jsonTarget)
    postError(projectService_ ? projectService_->lastError() : tr("项目保存失败"), NotiError);
  // U8 复核（低 5）: the JSON branch completed synchronously and already
  // reported through saveFinished (the handler posted the toast/error) —
  // posting here again produced a double toast. Keep the pre-U8 bool
  // contract only (false → the Ctrl+S fallback opens Save-As, as before U8).
  pushLatencySample(QLatin1String(latencyName), int(m_latencyClock.elapsed() - start), detail);
  return false;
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

