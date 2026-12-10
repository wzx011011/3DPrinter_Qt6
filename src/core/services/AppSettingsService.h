#pragma once

#include <QObject>
#include <QString>
#include <QSettings>
#include <QSizeF>

/// AppSettingsService - application-level persisted settings service.
///
/// Provides application-scoped settings persistence, including:
/// - Bed dimensions from printer configuration.
/// - User preferences.
/// - UI state.
///
/// Uses QSettings for platform-native storage:
/// - Windows: 注册表 HKEY_CURRENT_USER\Software\OWzx\OWzxSlicer
/// - macOS: ~/Library/Preferences/com.OWzx.OWzxSlicer.plist
/// - Linux: ~/.config/OWzx/OWzxSlicer.conf
class AppSettingsService final : public QObject
{
  Q_OBJECT
  /// Bed width in millimeters.
  Q_PROPERTY(double bedWidth READ bedWidth WRITE setBedWidth NOTIFY bedConfigChanged)
  /// Bed depth in millimeters.
  Q_PROPERTY(double bedDepth READ bedDepth WRITE setBedDepth NOTIFY bedConfigChanged)
  /// Creality Cloud region: "CN" (国内) or "INTL" (国际). Selects the
  /// crealitycloud.cn vs crealitycloud.com endpoint family. Default derives
  /// from the system locale (zh_* → CN) at first launch, then persists.
  Q_PROPERTY(QString cloudRegion READ cloudRegion WRITE setCloudRegion NOTIFY cloudSettingsChanged)
  /// Local directory for downloaded cloud models. Default:
  /// <AppDataLocation>/downloads (QStandardPaths::AppDataLocation).
  Q_PROPERTY(QString modelDownloadPath READ modelDownloadPath WRITE setModelDownloadPath NOTIFY cloudSettingsChanged)

public:
  explicit AppSettingsService(QObject *parent = nullptr);
  ~AppSettingsService() override;

  /// Bed configuration.
  double bedWidth() const { return bedWidth_; }
  double bedDepth() const { return bedDepth_; }
  QSizeF bedSize() const { return QSizeF(bedWidth_, bedDepth_); }

  /// Cloud integration settings.
  QString cloudRegion() const { return cloudRegion_; }
  QString modelDownloadPath() const { return modelDownloadPath_; }
  void setCloudRegion(const QString &region);
  void setModelDownloadPath(const QString &path);

  // ── Primitive size dialog + clone preferences (upstream app_config) ─────
  /// Whether adding a primitive opens the size dialog before the mesh is
  /// built (upstream "enable_primitive_size_dialog", default true --
  /// AppConfig.cpp:708-709; Preferences.cpp:1892 toggle).
  bool primitiveSizeDialogEnabled() const { return primitiveSizeDialogEnabled_; }
  void setPrimitiveSizeDialogEnabled(bool enabled);
  /// Remembered primitive dimensions, space-joined, keyed by the canonical
  /// primitive type name (upstream "primitive_size" section; empty when the
  /// type has no saved size).
  QString primitiveSize(int type) const;
  void setPrimitiveSize(int type, const QString &saved);
  /// 5.2 Print Host batch B: the SendToHostDialog recent filename prefix
  /// (upstream AppConfig "recent/upload_path"; empty = none).
  QString recentUploadPathPrefix() const;
  void setRecentUploadPathPrefix(const QString &prefix);
  /// The "Switch to Device tab after upload." persistence (upstream
  /// AppConfig "open_device_tab_post_upload", default true).
  bool openDeviceTabPostUpload() const;
  void setOpenDeviceTabPostUpload(bool enabled);
  /// Whether cloning auto-arranges the plate afterwards (upstream
  /// "auto_arrange", default true -- AppConfig.cpp:512-513).
  bool cloneAutoArrange() const { return cloneAutoArrange_; }
  void setCloneAutoArrange(bool enabled);

  /// Set bed dimensions.
  void setBedWidth(double width);
  void setBedDepth(double depth);
  void setBedSize(const QSizeF &size);

  /// Remove all persisted settings.
  Q_INVOKABLE void clearAll();

  /// Reset persisted values to defaults.
  Q_INVOKABLE void resetToDefaults();

signals:
  void bedConfigChanged();
  /// Batch notification for the cloud group (region, download path).
  void cloudSettingsChanged();
  /// Primitive-size dialog preference (enabled flag + remembered sizes).
  void primitiveSizeSettingsChanged();
  /// Clone auto-arrange preference.
  void cloneAutoArrangeChanged();

private:
  void loadSettings();
  void saveSettings();
  /// Locale-derived first-launch defaults (not persisted until first save).
  static QString defaultCloudRegion();
  static QString defaultModelDownloadPath();
  /// QSettings key for a remembered primitive size (type name as the key).
  static QString primitiveSizeKey(int type);

  QSettings *settings_;
  double bedWidth_ = 220.0;   // Default 220x220.
  double bedDepth_ = 220.0;
  QString cloudRegion_;
  QString modelDownloadPath_;
  bool primitiveSizeDialogEnabled_ = true;
  bool cloneAutoArrange_ = true;
};
