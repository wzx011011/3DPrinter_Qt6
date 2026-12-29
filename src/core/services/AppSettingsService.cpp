#include "AppSettingsService.h"

#include "core/services/project/PrimitiveGeometry.h"

#include <QDebug>
#include <QLocale>
#include <QStandardPaths>

static const char kGroupBed[] = "Bed";
static const char kKeyBedWidth[] = "Width";
static const char kKeyBedDepth[] = "Depth";
static constexpr double kDefaultBedWidth = 220.0;
static constexpr double kDefaultBedDepth = 220.0;

static const char kGroupCloud[] = "Cloud";
static const char kKeyCloudRegion[] = "Region";
static const char kKeyDownloadPath[] = "ModelDownloadPath";

// Primitive size dialog + clone preferences (upstream app_config keys).
static const char kGroupPrimitiveSize[] = "primitive_size";
static const char kKeyEnablePrimitiveSizeDialog[] = "enable_primitive_size_dialog";
static const char kKeyAutoArrange[] = "auto_arrange";

AppSettingsService::AppSettingsService(QObject *parent)
    : QObject(parent)
{
    // QSettings uses QApplication organization/domain for the key location.
    // These are set in main_qml.cpp; QSettings falls back to QCoreApplication::organizationName().
    settings_ = new QSettings(this);
    loadSettings();
    qDebug("[AppSettings] loaded: bed=%.1fx%.1f", bedWidth_, bedDepth_);
}

AppSettingsService::~AppSettingsService() = default;

void AppSettingsService::loadSettings()
{
    settings_->beginGroup(kGroupBed);
    bedWidth_ = settings_->value(kKeyBedWidth, kDefaultBedWidth).toDouble();
    bedDepth_ = settings_->value(kKeyBedDepth, kDefaultBedDepth).toDouble();
    settings_->endGroup();

    settings_->beginGroup(kGroupCloud);
    cloudRegion_ = settings_->value(kKeyCloudRegion, defaultCloudRegion()).toString();
    modelDownloadPath_ = settings_->value(
        kKeyDownloadPath, defaultModelDownloadPath()).toString();
    settings_->endGroup();

    // Upstream AppConfig.cpp:708-709 seeds enable_primitive_size_dialog=true;
    // AppConfig.cpp:512-513 seeds auto_arrange=true.
    primitiveSizeDialogEnabled_ =
        settings_->value(kKeyEnablePrimitiveSizeDialog, true).toBool();
    cloneAutoArrange_ = settings_->value(kKeyAutoArrange, true).toBool();
    qDebug("[AppSettings] loaded: bed=%.1fx%.1f, cloudRegion=%s",
           bedWidth_, bedDepth_, qPrintable(cloudRegion_));
}

void AppSettingsService::saveSettings()
{
    settings_->beginGroup(kGroupBed);
    settings_->setValue(kKeyBedWidth, bedWidth_);
    settings_->setValue(kKeyBedDepth, bedDepth_);
    settings_->endGroup();

    settings_->beginGroup(kGroupCloud);
    settings_->setValue(kKeyCloudRegion, cloudRegion_);
    settings_->setValue(kKeyDownloadPath, modelDownloadPath_);
    settings_->endGroup();

    settings_->setValue(kKeyEnablePrimitiveSizeDialog, primitiveSizeDialogEnabled_);
    settings_->setValue(kKeyAutoArrange, cloneAutoArrange_);
    settings_->sync();
    qDebug("[AppSettings] saved: bed=%.1fx%.1f", bedWidth_, bedDepth_);
}

void AppSettingsService::setBedWidth(double width)
{
    if (qFuzzyCompare(bedWidth_, width))
        return;
    bedWidth_ = qBound(50.0, width, 2000.0); // Clamp to a practical printer-bed range.
    saveSettings();
    emit bedConfigChanged();
}

void AppSettingsService::setBedDepth(double depth)
{
    if (qFuzzyCompare(bedDepth_, depth))
        return;
    bedDepth_ = qBound(50.0, depth, 2000.0);
    saveSettings();
    emit bedConfigChanged();
}

void AppSettingsService::setBedSize(const QSizeF &size)
{
    setBedWidth(size.width());
    setBedDepth(size.height());
}

void AppSettingsService::clearAll()
{
    settings_->clear();
    settings_->sync();
    loadSettings();
    emit bedConfigChanged();
    emit cloudSettingsChanged();
    emit primitiveSizeSettingsChanged();
    emit cloneAutoArrangeChanged();
}

void AppSettingsService::resetToDefaults()
{
    bedWidth_ = kDefaultBedWidth;
    bedDepth_ = kDefaultBedDepth;
    cloudRegion_ = defaultCloudRegion();
    modelDownloadPath_ = defaultModelDownloadPath();
    primitiveSizeDialogEnabled_ = true;
    cloneAutoArrange_ = true;
    saveSettings();
    emit bedConfigChanged();
    emit cloudSettingsChanged();
    emit primitiveSizeSettingsChanged();
    emit cloneAutoArrangeChanged();
}

void AppSettingsService::setCloudRegion(const QString &region)
{
    const QString normalized = (region == QStringLiteral("INTL")) ? QStringLiteral("INTL")
                                                                 : QStringLiteral("CN");
    if (cloudRegion_ == normalized)
        return;
    cloudRegion_ = normalized;
    saveSettings();
    emit cloudSettingsChanged();
}

void AppSettingsService::setModelDownloadPath(const QString &path)
{
    if (modelDownloadPath_ == path || path.isEmpty())
        return;
    modelDownloadPath_ = path;
    saveSettings();
    emit cloudSettingsChanged();
}

QString AppSettingsService::primitiveSizeKey(int type)
{
    // Keyed by the canonical primitive type name (upstream stores the
    // remembered size under the primitive's type name).
    const char *name = OWzx::Primitives::displayName(type);
    return name ? QString::fromLatin1(name) : QString();
}

void AppSettingsService::setPrimitiveSizeDialogEnabled(bool enabled)
{
    if (primitiveSizeDialogEnabled_ == enabled)
        return;
    primitiveSizeDialogEnabled_ = enabled;
    saveSettings();
    emit primitiveSizeSettingsChanged();
}

QString AppSettingsService::primitiveSize(int type) const
{
    const QString key = primitiveSizeKey(type);
    if (key.isEmpty())
        return QString();
    return settings_->value(QString::fromLatin1(kGroupPrimitiveSize) +
                            QLatin1Char('/') + key).toString();
}

QString AppSettingsService::recentUploadPathPrefix() const
{
    // Upstream AppConfig "recent/upload_path" (PrintHostSendDialog).
    return settings_->value(QStringLiteral("recent/upload_path")).toString();
}

void AppSettingsService::setRecentUploadPathPrefix(const QString &prefix)
{
    const QString trimmed = prefix.trimmed();
    if (settings_->value(QStringLiteral("recent/upload_path")).toString() == trimmed)
        return;
    settings_->setValue(QStringLiteral("recent/upload_path"), trimmed);
    settings_->sync();
}

bool AppSettingsService::openDeviceTabPostUpload() const
{
    // Upstream AppConfig "open_device_tab_post_upload" (default true,
    // PrintHostDialogs.cpp).
    return settings_->value(QStringLiteral("open_device_tab_post_upload"), true).toBool();
}

void AppSettingsService::setOpenDeviceTabPostUpload(bool enabled)
{
    if (settings_->value(QStringLiteral("open_device_tab_post_upload"), true).toBool() == enabled)
        return;
    settings_->setValue(QStringLiteral("open_device_tab_post_upload"), enabled);
    settings_->sync();
}

void AppSettingsService::setPrimitiveSize(int type, const QString &saved)
{
    const QString key = primitiveSizeKey(type);
    if (key.isEmpty())
        return;
    const QString fullKey = QString::fromLatin1(kGroupPrimitiveSize) +
                            QLatin1Char('/') + key;
    if (settings_->value(fullKey).toString() == saved)
        return;
    settings_->setValue(fullKey, saved);
    settings_->sync();
    emit primitiveSizeSettingsChanged();
}

void AppSettingsService::setCloneAutoArrange(bool enabled)
{
    if (cloneAutoArrange_ == enabled)
        return;
    cloneAutoArrange_ = enabled;
    saveSettings();
    emit cloneAutoArrangeChanged();
}

QString AppSettingsService::defaultCloudRegion()
{
    // First-launch default: a zh locale starts on the CN endpoint family,
    // everything else on the international family (mirrors the upstream
    // country_code heuristic).
    return QLocale::system().name().startsWith(QStringLiteral("zh"))
               ? QStringLiteral("CN") : QStringLiteral("INTL");
}

QString AppSettingsService::defaultModelDownloadPath()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
           + QStringLiteral("/downloads");
}
