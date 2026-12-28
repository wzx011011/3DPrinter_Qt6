#include "CrealityAuthService.h"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QSettings>
#include <QUrl>

namespace {
const char kSettingsGroup[] = "Cloud/Creality";
const char kKeyToken[] = "token";
const char kKeyUserId[] = "userId";
const char kKeyNickname[] = "nickname";
const char kKeyAvatar[] = "avatar";

bool matchesExactDomainOrSubdomain(const QString &hostLower, QLatin1String domain)
{
    return hostLower == domain
           || (hostLower.size() > domain.size()
               && hostLower.endsWith(domain)
               && hostLower.at(hostLower.size() - domain.size() - 1) == QLatin1Char('.'));
}
} // namespace

CrealityAuthService::CrealityAuthService(QObject *parent)
    : QObject(parent),
      callbackServer_(new OAuthCallbackServer(this)),
      http_(new CloudHttpClient(this))
{
    restoreIdentity();
    connect(callbackServer_, &OAuthCallbackServer::codeReceived, this,
            &CrealityAuthService::exchangeCode);
    connect(callbackServer_, &OAuthCallbackServer::errorOccurred, this,
            [this](const QString &message) {
                emit loginFailed(QStringLiteral("本地回调服务: ") + message);
            });
}

CrealityAuthService::~CrealityAuthService() = default;

void CrealityAuthService::setRegion(CrealityCloudConfig::Region region)
{
    if (region_ != region && loginInProgress_)
        cancelLogin();
    region_ = region;
}

void CrealityAuthService::setChannel(CrealityCloudConfig::Channel channel)
{
    if (channel_ != channel && loginInProgress_)
        cancelLogin();
    channel_ = channel;
}

int CrealityAuthService::effectiveCallbackPort() const
{
    return callbackPortOverride_ > 0 ? callbackPortOverride_
                                     : CrealityCloudConfig::oauthCallbackPort();
}

QString CrealityAuthService::loginUrl() const
{
    return CrealityCloudConfig::loginPageUrl(region_, channel_);
}

bool CrealityAuthService::isAllowedLoginUrl(const QUrl &url) const
{
    if (!url.isValid() || !url.userInfo().isEmpty())
        return false;
    const QString scheme = url.scheme().toLower();
    if (scheme != QLatin1String("https") && scheme != QLatin1String("http"))
        return false;
    const QString host = url.host().toLower();
    if (host.isEmpty())
        return false;
    if (matchesExactDomainOrSubdomain(host, QLatin1String("creality.com"))
        || matchesExactDomainOrSubdomain(host, QLatin1String("crealitycloud.cn"))
        || matchesExactDomainOrSubdomain(host, QLatin1String("crealitycloud.com"))) {
        return true;
    }
    if ((host == QLatin1String("localhost") || host == QLatin1String("127.0.0.1"))
        && url.path().startsWith(QLatin1String("/login"))) {
        return true;
    }
    return false;
}

bool CrealityAuthService::isThirdPartyOAuthUrl(const QUrl &url) const
{
    if (!url.isValid() || !url.userInfo().isEmpty())
        return false;
    const QString scheme = url.scheme().toLower();
    if (scheme != QLatin1String("https") && scheme != QLatin1String("http"))
        return false;
    const QString host = url.host().toLower();
    if (host.isEmpty())
        return false;
    return matchesExactDomainOrSubdomain(host, QLatin1String("qq.com"))
           || matchesExactDomainOrSubdomain(host, QLatin1String("wechat.com"))
           || matchesExactDomainOrSubdomain(host, QLatin1String("facebook.com"))
           || matchesExactDomainOrSubdomain(host, QLatin1String("google.com"))
           || matchesExactDomainOrSubdomain(host, QLatin1String("apple.com"));
}

void CrealityAuthService::beginLogin()
{
    if (loginInProgress_)
        return;
    ++loginAttempt_;
    if (!callbackServer_->start(effectiveCallbackPort())) {
        // A second instance holding the port is the realistic failure; the
        // flow cannot proceed without the loopback capture.
        setLoginInProgress(false);
        return;
    }
    setLoginInProgress(true);
}

void CrealityAuthService::cancelLogin()
{
    ++loginAttempt_;
    callbackServer_->stop();
    setLoginInProgress(false);
}

void CrealityAuthService::logout()
{
    cancelLogin();
    clearIdentity();
}

void CrealityAuthService::invalidate()
{
    cancelLogin();
    if (token_.isEmpty())
        return;
    token_.clear();
    persistIdentity();
    emit identityChanged();
}

void CrealityAuthService::exchangeCode(const QString &code)
{
    // C12: only a login the user started may consume a code.
    if (!loginInProgress_)
        return;
    const int port = effectiveCallbackPort();
    QJsonObject body;
    body.insert(QStringLiteral("code"), code);
    body.insert(QStringLiteral("clientId"), CrealityCloudConfig::oauthClientId(region_, channel_));
    body.insert(QStringLiteral("redirecturi"),
                CrealityCloudConfig::oauthRedirectUri(region_, channel_, port));

    const auto headers = CloudHttpClient::toHeaderMap(CrealityCloudConfig::extraHeaders(
        /*token*/ {}, /*userId*/ {}, QLocale::system().name(),
        QCoreApplication::applicationVersion(), /*duid*/ {}, 0));

    const QString tokenUrl = tokenUrlOverride_.isEmpty()
                                 ? CrealityCloudConfig::oauthTokenUrl(region_, channel_)
                                 : tokenUrlOverride_;
    http_->postJson(tokenUrl, headers, body,
                    [this, attempt = loginAttempt_](const CloudHttpClient::HttpResponse &response) {
                        if (attempt != loginAttempt_ || !loginInProgress_)
                            return;
                        const auto fail = [this, attempt](const QString &message) {
                            setLoginInProgress(false);
                            if (attempt == loginAttempt_)
                                emit loginFailed(message);
                        };
                        if (!response.ok) {
                            fail(response.errorCategory == QStringLiteral("timeout")
                                     ? tr("登录超时，请重试")
                                     : tr("网络错误：%1").arg(response.errorString));
                            return;
                        }
                        const QJsonDocument doc = QJsonDocument::fromJson(response.body);
                        const QJsonObject root = doc.object();
                        // Upstream envelope: {code:0, result:{token, user_info:{nickName,
                        // avatar}, userId}} — userId lives inside result (HttpServer.cpp
                        // r["userId"] = data_node["userId"]); a top-level userId is
                        // accepted as a defensive fallback.
                        if (root.value(QStringLiteral("code")).toInt() != 0) {
                            fail(tr("登录被拒绝（code=%1）")
                                     .arg(root.value(QStringLiteral("code")).toInt()));
                            return;
                        }
                        const QJsonObject result =
                            root.value(QStringLiteral("result")).toObject();
                        const auto token = result.value(QStringLiteral("token")).toString();
                        if (token.isEmpty()) {
                            fail(tr("登录响应缺少 token"));
                            return;
                        }
                        token_ = token;
                        userId_ = result.value(QStringLiteral("userId")).toString(
                            root.value(QStringLiteral("userId")).toString());
                        const QJsonObject userInfo =
                            result.value(QStringLiteral("user_info")).toObject();
                        nickname_ = userInfo.value(QStringLiteral("nickName")).toString();
                        avatar_ = userInfo.value(QStringLiteral("avatar")).toString();
                        persistIdentity();
                        callbackServer_->stop();
                        setLoginInProgress(false);
                        emit identityChanged();
                        if (attempt == loginAttempt_)
                            emit loginSucceeded();
                    });
}

void CrealityAuthService::restoreIdentity()
{
    QSettings settings;
    settings.beginGroup(kSettingsGroup);
    token_ = settings.value(kKeyToken).toString();
    userId_ = settings.value(kKeyUserId).toString();
    nickname_ = settings.value(kKeyNickname).toString();
    avatar_ = settings.value(kKeyAvatar).toString();
    settings.endGroup();
}

void CrealityAuthService::persistIdentity() const
{
    QSettings settings;
    settings.beginGroup(kSettingsGroup);
    settings.setValue(kKeyToken, token_);
    settings.setValue(kKeyUserId, userId_);
    settings.setValue(kKeyNickname, nickname_);
    settings.setValue(kKeyAvatar, avatar_);
    settings.endGroup();
    settings.sync();
}

void CrealityAuthService::clearIdentity()
{
    token_.clear();
    userId_.clear();
    nickname_.clear();
    avatar_.clear();
    persistIdentity();
    emit identityChanged();
}

void CrealityAuthService::setLoginInProgress(bool inProgress)
{
    if (loginInProgress_ == inProgress)
        return;
    loginInProgress_ = inProgress;
    emit loginInProgressChanged();
}
