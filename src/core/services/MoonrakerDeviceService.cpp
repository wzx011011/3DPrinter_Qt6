#include "MoonrakerDeviceService.h"

#include "BambuLanClient.h"

#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QHttpMultiPart>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSettings>
#include <QUrl>

namespace {
const char kSettingsGroup[] = "Devices/Lan";
const char kSettingsLastIp[] = "Devices/LanLastIp";
constexpr int kMoonrakerDefaultPort = 7125;
constexpr int kMoonrakerPollMs = 3000;
constexpr int kMoonrakerControlTimeoutMs = 5000;
constexpr int kLegacyWsPort = 9999;
} // namespace

// ── 构造/析构 ─────────────────────────────────────────────────────────────

MoonrakerDeviceService::MoonrakerDeviceService(QObject *parent)
    : IDeviceDataPlane(parent),
      mdns_(new MdnsDiscovery(this)),
      manager_(new QNetworkAccessManager(this)),
      moonrakerPoller_(new QTimer(this))
{
    loadPersisted();

    moonrakerPoller_->setInterval(kMoonrakerPollMs);
    connect(moonrakerPoller_, &QTimer::timeout, this,
            &MoonrakerDeviceService::pollMoonrakerStatus);

    connect(mdns_, &MdnsDiscovery::deviceFound, this,
            &MoonrakerDeviceService::onMdnsDeviceFound);
    connect(mdns_, &MdnsDiscovery::scanningChanged, this, [this]() {
        if (scanning_ != mdns_->scanning()) {
            scanning_ = mdns_->scanning();
            emit scanningChanged();
            emit devicesChanged();
        }
    });

    // ws_ 惰性创建（openStatusChannel 时）——QWebSocket 构造即初始化 TLS，
    // 测试二进制里会触发 paho-mqtt/系统 libcrypto 符号冲突段错误。
}

MoonrakerDeviceService::~MoonrakerDeviceService()
{
    moonrakerPoller_->stop();
    if (ws_)
        ws_->close();
}

// ── 设备记录辅助 ──────────────────────────────────────────────────────────

int MoonrakerDeviceService::matchingIndexByIp(const QString &ip) const
{
    for (int i = 0; i < devices_.size(); ++i)
        if (devices_.at(i).ip == ip)
            return i;
    return -1;
}

int MoonrakerDeviceService::resolveTargetRealIndex(int filteredIndex) const
{
    if (filteredIndex >= 0)
        return filteredToReal(filteredIndex);
    return (selectedIndex_ >= 0 && selectedIndex_ < devices_.size()) ? selectedIndex_ : -1;
}

MoonrakerDeviceService::Device *MoonrakerDeviceService::selected()
{
    if (selectedIndex_ < 0 || selectedIndex_ >= devices_.size())
        return nullptr;
    return &devices_[selectedIndex_];
}

const MoonrakerDeviceService::Device *MoonrakerDeviceService::selected() const
{
    if (selectedIndex_ < 0 || selectedIndex_ >= devices_.size())
        return nullptr;
    return &devices_.at(selectedIndex_);
}

bool MoonrakerDeviceService::matchesFilter(const Device &dev) const
{
    return searchText_.isEmpty() || dev.name.contains(searchText_, Qt::CaseInsensitive)
        || dev.model.contains(searchText_, Qt::CaseInsensitive) || dev.ip.contains(searchText_);
}

int MoonrakerDeviceService::selectedFilteredIndex() const
{
    if (!selected() || !matchesFilter(*selected()))
        return -1;
    int row = 0;
    for (int i = 0; i < selectedIndex_; ++i)
        if (matchesFilter(devices_.at(i)))
            ++row;
    return row;
}

bool MoonrakerDeviceService::selectedDeviceRequiresAccessCode() const
{
    return selected() && selected()->isBambu;
}

int MoonrakerDeviceService::filteredToReal(int filteredIndex) const
{
    if (filteredIndex < 0)
        return -1;
    int seen = -1;
    for (int i = 0; i < devices_.size(); ++i) {
        const Device &dev = devices_.at(i);
        if (!matchesFilter(dev))
            continue;
        ++seen;
        if (seen == filteredIndex)
            return i;
    }
    return -1;
}

QString MoonrakerDeviceService::moonrakerBase(const Device &dev) const
{
    const int port = dev.moonrakerPort > 0 ? dev.moonrakerPort : kMoonrakerDefaultPort;
    return QStringLiteral("http://%1:%2").arg(dev.ip).arg(port);
}

void MoonrakerDeviceService::touch()
{
    emit devicesChanged();
    emit selectedDeviceChanged();
}

// ── 持久化（QSettings Devices/Lan JSON） ──────────────────────────────────

void MoonrakerDeviceService::loadPersisted()
{
    QSettings settings;
    const QString json = settings.value(QLatin1String(kSettingsGroup)).toString();
    if (json.isEmpty())
        return;
    const QJsonArray arr = QJsonDocument::fromJson(json.toUtf8()).array();
    for (const QJsonValue &v : arr) {
        const QJsonObject o = v.toObject();
        Device dev;
        dev.name = o.value(QStringLiteral("name")).toString();
        dev.model = o.value(QStringLiteral("model")).toString();
        dev.ip = o.value(QStringLiteral("ip")).toString();
        dev.mac = o.value(QStringLiteral("mac")).toString();
        dev.httpPort = o.value(QStringLiteral("httpPort")).toInt(80);
        dev.secure = o.value(QStringLiteral("secure")).toBool(false);
        dev.wssPort = o.value(QStringLiteral("wssPort")).toInt();
        dev.isMoonraker = o.value(QStringLiteral("isMoonraker")).toBool(false);
        dev.moonrakerPort = o.value(QStringLiteral("moonrakerPort")).toInt();
        dev.cameraUrl = o.value(QStringLiteral("cameraUrl")).toString();
        dev.oldPrinter = o.value(QStringLiteral("oldPrinter")).toBool(false);
        // Bambu LAN-Only（旧记录缺键 = 向后兼容缺省：非 Bambu / 无凭据）
        dev.isBambu = o.value(QStringLiteral("isBambu")).toBool(false);
        dev.accessCode = o.value(QStringLiteral("accessCode")).toString();
        dev.mqttPort = o.value(QStringLiteral("mqttPort")).toInt(8883);
        dev.serial = o.value(QStringLiteral("serial")).toString();
        if (dev.ip.isEmpty())
            continue;
        devices_.append(dev);
    }
    // 启动时自动重连上次选中设备（连接在 UI 侧触发，避免后台自发建连）。
    const QString lastIp = settings.value(QLatin1String(kSettingsLastIp)).toString();
    if (!lastIp.isEmpty())
        selectedIndex_ = matchingIndexByIp(lastIp);
}

void MoonrakerDeviceService::persist() const
{
    QJsonArray arr;
    for (const Device &dev : devices_) {
        QJsonObject o;
        o.insert(QStringLiteral("name"), dev.name);
        o.insert(QStringLiteral("model"), dev.model);
        o.insert(QStringLiteral("ip"), dev.ip);
        o.insert(QStringLiteral("mac"), dev.mac);
        o.insert(QStringLiteral("httpPort"), dev.httpPort);
        o.insert(QStringLiteral("secure"), dev.secure);
        o.insert(QStringLiteral("wssPort"), dev.wssPort);
        o.insert(QStringLiteral("isMoonraker"), dev.isMoonraker);
        o.insert(QStringLiteral("moonrakerPort"), dev.moonrakerPort);
        o.insert(QStringLiteral("cameraUrl"), dev.cameraUrl);
        o.insert(QStringLiteral("oldPrinter"), dev.oldPrinter);
        o.insert(QStringLiteral("isBambu"), dev.isBambu);
        o.insert(QStringLiteral("accessCode"), dev.accessCode);
        o.insert(QStringLiteral("mqttPort"), dev.mqttPort);
        o.insert(QStringLiteral("serial"), dev.serial);
        arr.append(o);
    }
    QSettings settings;
    settings.setValue(QLatin1String(kSettingsGroup),
                      QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Compact)));
}

// ── 发现 ─────────────────────────────────────────────────────────────────

void MoonrakerDeviceService::scanDevices()
{
    if (scanning_)
        return;
    seenInstances_.clear();
    // mDNS 发现（官方 cxmdns 对齐）：_creality 前缀 + 服务名内编码端口；
    // 每个候选再过 /info 探测补全机型字段。跨网段/老机型由手动添加覆盖。
    mdns_->start(3000);
    // Bambu LAN-Only SSDP 并行发现（BambuLanClient 内部只放行 isBambu 响应）；
    // 找到的设备经 onBambuDeviceFound 入表，凭据录入前诚实离线。
    ensureBambuClient()->startDiscovery(3000);
}

void MoonrakerDeviceService::onMdnsDeviceFound(const QVariantMap &device)
{
    const QString ip = device.value(QStringLiteral("ip")).toString();
    if (matchingIndexByIp(ip) != -1)
        return;
    // 记录 mDNS 先行信息：typeCode "00"=Moonraker + 端口 + 协议族（/info 不含
    // 这些字段，探测完成时合并进设备记录）。
    QVariantMap info;
    info.insert(QStringLiteral("isMoonraker"),
                device.value(QStringLiteral("isMoonraker")).toBool());
    info.insert(QStringLiteral("moonrakerPort"),
                device.value(QStringLiteral("moonrakerPort")).toInt());
    info.insert(QStringLiteral("serviceKind"),
                device.value(QStringLiteral("serviceKind")).toString());
    info.insert(QStringLiteral("instanceName"),
                device.value(QStringLiteral("instanceName")).toString());
    pendingMdns_.insert(ip, info);
    probeAndAdd(ip, QString());
}

void MoonrakerDeviceService::probeAndAdd(const QString &ip, const QString &nameHint)
{
    auto *probe = new LanDeviceProbe(this);
    probe->setHttpsDisabled(probeHttpsDisabled_);
    connect(probe, &LanDeviceProbe::probeFinished, this,
            [this, probe, ip, nameHint](const QVariantMap &map) {
                probe->deleteLater();
                const bool probedOk = map.value(QStringLiteral("ok")).toBool();
                // 多品牌回退：Creality /info 失败（Voron/Qidi/Sovol 等
                // MainsailOS/FluiddPi 机器没有 /info），且 mDNS 或手动添加
                // 给了 Moonraker 语义 → 直接走 /server/info 回退探测。
                QVariantMap mdns;
                const bool hasMdnsHint = pendingMdns_.contains(ip);
                if (hasMdnsHint)
                    mdns = pendingMdns_.value(ip);
                if (!probedOk) {
                    const QString kind = mdns.value(QStringLiteral("serviceKind")).toString();
                    const int mdnsPort = mdns.value(QStringLiteral("moonrakerPort")).toInt();
                    const bool moonrakerCandidate =
                        kind == QLatin1String("moonraker") || mdnsPort > 0;
                    if (moonrakerCandidate) {
                        // /server/info 200 才收录（发现列表只保留活设备，
                        // 诚实语义：探测失败不造假在线）。
                        probeMoonrakerDevice(-1, nameHint, ip,
                                             mdnsPort > 0 ? mdnsPort
                                                          : kMoonrakerDefaultPort);
                    }
                    pendingMdns_.remove(ip);
                    return;
                }
                const QString probedIp = map.value(QStringLiteral("address")).toString();
                if (matchingIndexByIp(probedIp) != -1)
                    return;
                Device dev;
                dev.model = map.value(QStringLiteral("model")).toString();
                dev.name = nameHint.isEmpty() ? dev.model : nameHint;
                dev.ip = probedIp;
                dev.mac = map.value(QStringLiteral("mac")).toString();
                dev.secure = map.value(QStringLiteral("secureConnection")).toBool();
                dev.wssPort = map.value(QStringLiteral("wssPort")).toInt();
                dev.httpPort = dev.secure ? 443 : 80;
                dev.oldPrinter = map.value(QStringLiteral("oldPrinter")).toBool();
                // 合并 mDNS 先行信息（Moonraker 标记 + 端口 + 协议族）
                if (pendingMdns_.contains(dev.ip)) {
                    const QVariantMap merged = pendingMdns_.take(dev.ip);
                    dev.isMoonraker = merged.value(QStringLiteral("isMoonraker")).toBool();
                    dev.moonrakerPort = merged.value(QStringLiteral("moonrakerPort")).toInt();
                }
                devices_.append(dev);
                persist();
                touch();
                // K1 族（typeCode "00"）与显式 Moonraker 端口的设备：/info 成功
                // 后再确认 /server/info（真正的 Moonraker 打印机经此补全
                // 状态通道与摄像头发现；纯 4408 机器探测失败则诚实留空）。
                if (dev.isMoonraker || dev.moonrakerPort > 0)
                    probeMoonrakerDevice(devices_.size() - 1, nameHint);
            });
    probe->probe(ip);
}

// ── 多品牌：Moonraker 回退探测 + 摄像头自动发现 ──────────────────────────

void MoonrakerDeviceService::probeMoonrakerDevice(int realIndex,
                                                  const QString &nameHint,
                                                  const QString &ip,
                                                  int moonrakerPort)
{
    // 目标设备：表内 realIndex（探测/手动添加路径）或独立 ip:port
    // （mDNS moonraker 记录但 /info 失败的发现路径——设备尚未入表）。
    QString targetIp;
    int targetPort = 0;
    int knownIndex = realIndex;
    if (realIndex >= 0 && realIndex < devices_.size()) {
        targetIp = devices_.at(realIndex).ip;
        targetPort = moonrakerPort > 0
                         ? moonrakerPort
                         : (devices_.at(realIndex).moonrakerPort > 0
                                ? devices_.at(realIndex).moonrakerPort
                                : kMoonrakerDefaultPort);
    } else {
        knownIndex = matchingIndexByIp(ip);
        targetIp = knownIndex != -1 ? devices_.at(knownIndex).ip : ip.trimmed();
        targetPort = moonrakerPort > 0 ? moonrakerPort : kMoonrakerDefaultPort;
        if (knownIndex != -1
            && devices_.at(knownIndex).moonrakerPort > 0
            && moonrakerPort <= 0)
            targetPort = devices_.at(knownIndex).moonrakerPort;
    }
    if (targetIp.isEmpty())
        return;

    if (knownIndex >= 0) {
        Device &dev = devices_[knownIndex];
        if (dev.disconnected || dev.isBambu || dev.probeReply)
            return;
        dev.lastProbeMs = QDateTime::currentMSecsSinceEpoch();
    }

    QNetworkRequest request{
        QUrl(QStringLiteral("http://%1:%2/server/info").arg(targetIp).arg(targetPort))};
    request.setTransferTimeout(2500);
    QNetworkReply *reply = manager_->get(request);
    if (knownIndex >= 0)
        devices_[knownIndex].probeReply = reply;
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, discovery = knownIndex < 0, targetIp, targetPort, nameHint]() {
                reply->deleteLater();
                int devIndex = matchingIndexByIp(targetIp);
                if (discovery) {
                    if (devIndex >= 0)
                        return; // A different path already registered this address.
                } else {
                    if (devIndex < 0 || devices_.at(devIndex).probeReply != reply)
                        return;
                    devices_[devIndex].probeReply.clear();
                    if (devices_.at(devIndex).isBambu)
                        return;
                }
                auto markConnectingOffline = [&]() {
                    if (devIndex >= 0 && devices_.at(devIndex).status == QLatin1String("connecting")) {
                        devices_[devIndex].online = false;
                        devices_[devIndex].status = QStringLiteral("offline");
                        touch();
                    }
                };
                // 非 200 / 网络错误：非 Moonraker 或不可达——诚实落回离线、
                // 不收录新发现条目（发现列表只保留活设备）。
                if (reply->error() != QNetworkReply::NoError) {
                    markConnectingOffline();
                    return;
                }
                const QJsonObject result = QJsonDocument::fromJson(reply->readAll())
                                               .object()
                                               .value(QStringLiteral("result"))
                                               .toObject();
                // Moonraker 特征字段：klippy_state 或 moonraker_version
                // （缺失即不是 Moonraker——绝不凭空标在线）。
                const bool looksMoonraker =
                    result.contains(QStringLiteral("klippy_state"))
                    || result.contains(QStringLiteral("moonraker_version"));
                if (!looksMoonraker) {
                    markConnectingOffline();
                    return;
                }
                const QString hostname =
                    result.value(QStringLiteral("hostname")).toString();

                if (devIndex == -1) {
                    // 发现路径收录：/server/info 存活 → 入表并直接在线。
                    Device dev;
                    dev.model = hostname.isEmpty() ? QStringLiteral("Klipper / Moonraker")
                                                   : hostname;
                    dev.name = nameHint.isEmpty() ? dev.model : nameHint;
                    dev.ip = targetIp;
                    dev.moonrakerPort = targetPort;
                    dev.isMoonraker = true;
                    dev.online = true;
                    dev.status = QStringLiteral("idle");
                    devices_.append(dev);
                    devIndex = devices_.size() - 1;
                } else {
                    Device &dev = devices_[devIndex];
                    dev.isMoonraker = true;
                    dev.moonrakerPort = targetPort;
                    dev.online = true;
                    if (dev.status == QLatin1String("connecting")
                        || dev.status == QLatin1String("offline")
                        || dev.status.isEmpty())
                        dev.status = QStringLiteral("idle");
                    if (dev.model.isEmpty())
                        dev.model = hostname.isEmpty()
                                        ? QStringLiteral("Klipper / Moonraker")
                                        : hostname;
                }
                persist();
                // 立即接通状态通道：选中设备启动轮询；无论选中与否先拉一轮
                // /printer/objects/query + 摄像头发现。
                if (devIndex == selectedIndex_)
                    moonrakerPoller_->start();
                pollMoonrakerStatusForDevice(devIndex);
                discoverMoonrakerWebcam(devIndex);
                touch();
            });
}

void MoonrakerDeviceService::discoverMoonrakerWebcam(int realIndex)
{
    if (realIndex < 0 || realIndex >= devices_.size())
        return;
    Device &target = devices_[realIndex];
    if (target.ip.isEmpty() || target.moonrakerPort <= 0 || target.webcamReply || target.disconnected)
        return;
    QNetworkRequest request{
        QUrl(moonrakerBase(target) + QStringLiteral("/server/webcams/list"))};
    request.setTransferTimeout(2500);
    QNetworkReply *reply = manager_->get(request);
    target.webcamReply = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply, devIp = target.ip]() {
        reply->deleteLater();
        const int idx = matchingIndexByIp(devIp);
        if (idx < 0 || devices_.at(idx).webcamReply != reply)
            return;
        devices_[idx].webcamReply.clear();
        // Webcams are optional. Only the printer status channel owns liveness.
        if (reply->error() != QNetworkReply::NoError || devices_.at(idx).isBambu)
            return;
        // {"result": {"webcams": [{name, enabled, stream_url, ...}]}}
        const QJsonArray webcams = QJsonDocument::fromJson(reply->readAll())
                                       .object()
                                       .value(QStringLiteral("result"))
                                       .toObject()
                                       .value(QStringLiteral("webcams"))
                                       .toArray();
        QString streamUrl;
        for (const QJsonValue &v : webcams) {
            const QJsonObject cam = v.toObject();
            if (cam.contains(QStringLiteral("enabled"))
                && !cam.value(QStringLiteral("enabled")).toBool(true))
                continue; // 明确禁用的摄像头跳过
            const QString url = cam.value(QStringLiteral("stream_url")).toString();
            if (!url.isEmpty()) {
                streamUrl = url;
                break;
            }
        }
        if (streamUrl.isEmpty())
            return;
        // 相对地址（/webcam/?action=stream）对 moonrakerBase 解析成绝对
        // URL；绝对地址由 QUrl::resolved 原样保留。
        Device &dev = devices_[idx];
        dev.cameraUrl = QUrl(moonrakerBase(dev))
                            .resolved(QUrl(streamUrl))
                            .toString();
        persist();
        touch();
    });
}

// ── Bambu LAN-Only：BambuLanClient 桥接 ──────────────────────────────────

owzx::BambuLanClient *MoonrakerDeviceService::ensureBambuClient()
{
    if (bambuClient_)
        return bambuClient_;
    // 惰性创建（构造不碰 TLS/paho/QUdpSocket 网络面——ws_ 同款测试二进制纪律）
    bambuClient_ = new owzx::BambuLanClient(this);
    connect(bambuClient_, &owzx::BambuLanClient::deviceFound, this,
            &MoonrakerDeviceService::onBambuDeviceFound);
    connect(bambuClient_, &owzx::BambuLanClient::connectionStateChanged, this,
            &MoonrakerDeviceService::onBambuConnectionStateChanged);
    connect(bambuClient_, &owzx::BambuLanClient::telemetryUpdated, this,
            &MoonrakerDeviceService::onBambuTelemetry);
    // sendPrintViaFtp Bambu 分支：上传进度逐字转发进发送状态机信号面
    connect(bambuClient_, &owzx::BambuLanClient::uploadStarted, this,
            [this] {
                uploadInFlight_ = true;
                bambuUploadInFlight_ = true;
                emit sendPrintUploadStarted();
            });
    connect(bambuClient_, &owzx::BambuLanClient::uploadProgress, this,
            &MoonrakerDeviceService::sendPrintUploadProgress);
    connect(bambuClient_, &owzx::BambuLanClient::uploadFinished, this,
            &MoonrakerDeviceService::onBambuUploadFinished);
    return bambuClient_;
}

void MoonrakerDeviceService::onBambuDeviceFound(const QVariantMap &device)
{
    const QString ip = device.value(QStringLiteral("ip")).toString().trimmed();
    if (ip.isEmpty())
        return;
    const QString serial = device.value(QStringLiteral("serial")).toString();
    const QString model = device.value(QStringLiteral("model")).toString();
    const QString name = device.value(QStringLiteral("name")).toString();
    int port = device.value(QStringLiteral("port")).toInt();
    if (port <= 0)
        port = 8883;

    const int existing = matchingIndexByIp(ip);
    if (existing == -1) {
        // 新发现：Bambu 元数据齐备但无凭据——诚实保持离线，access code 经
        // setSelectedDeviceAccessCode / addManualDevice 录入后才可连接。
        Device dev;
        dev.isBambu = true;
        dev.ip = ip;
        dev.serial = serial;
        dev.model = model;
        dev.name = name.isEmpty() ? (model.isEmpty() ? ip : model) : name;
        dev.mqttPort = port;
        devices_.append(dev);
        persist();
        touch();
        return;
    }
    // 已在表内（手动添加/上轮发现）：只补 Bambu 元数据，不覆盖用户改名与凭据
    Device &dev = devices_[existing];
    dev.isBambu = true;
    if (dev.serial.isEmpty())
        dev.serial = serial;
    if (dev.model.isEmpty())
        dev.model = model;
    if (dev.mqttPort <= 0)
        dev.mqttPort = port;
    persist();
    touch();
}

MoonrakerDeviceService::Device *MoonrakerDeviceService::findBambuTarget()
{
    if (!bambuConnectedSerial_.isEmpty()) {
        for (Device &dev : devices_) {
            if (dev.isBambu && dev.serial == bambuConnectedSerial_)
                return &dev;
        }
    }
    if (!bambuConnectedIp_.isEmpty()) {
        for (Device &dev : devices_) {
            if (dev.isBambu && dev.ip == bambuConnectedIp_)
                return &dev;
        }
    }
    return nullptr;
}

void MoonrakerDeviceService::onBambuConnectionStateChanged(int state)
{
    Device *dev = findBambuTarget();
    if (!dev || !dev->isBambu)
        return;
    switch (owzx::MqttClient::ConnectionState(state)) {
    case owzx::MqttClient::Connected:
        dev->online = true;
        dev->status = QStringLiteral("idle");
        break;
    case owzx::MqttClient::Connecting:
        dev->status = QStringLiteral("connecting");
        break;
    case owzx::MqttClient::Disconnected:
    case owzx::MqttClient::ConnectionFailed:
        dev->online = false;
        dev->status = QStringLiteral("offline");
        break;
    }
    touch();
}

void MoonrakerDeviceService::applyBambuTelemetryMap(Device &dev,
                                                    const QVariantMap &telemetry)
{
    dev.online = true;
    // gcode_state 枚举 → UI 状态词表（idle/printing/paused）；Unknown 不改
    switch (telemetry.value(QStringLiteral("state")).toInt()) {
    case int(owzx::BambuLanTelemetry::PrintState::Running):
    case int(owzx::BambuLanTelemetry::PrintState::Prepare):
        dev.status = QStringLiteral("printing");
        break;
    case int(owzx::BambuLanTelemetry::PrintState::Paused):
        dev.status = QStringLiteral("paused");
        break;
    case int(owzx::BambuLanTelemetry::PrintState::Idle):
    case int(owzx::BambuLanTelemetry::PrintState::Finished):
    case int(owzx::BambuLanTelemetry::PrintState::Failed):
        dev.status = QStringLiteral("idle");
        break;
    default:
        break;
    }
    dev.progress =
        qBound(0, qRound(telemetry.value(QStringLiteral("mcPercent")).toDouble()), 100);
    dev.remainingMin = telemetry.value(QStringLiteral("mcRemainingTimeMin")).toInt();
    dev.currentLayer = telemetry.value(QStringLiteral("layerNum")).toInt();
    dev.totalLayer = telemetry.value(QStringLiteral("totalLayerNum")).toInt();
    // 温度沿用本类长期 int() 截断语义（Moonraker 轮询同款）
    dev.nozzleTemp = int(telemetry.value(QStringLiteral("nozzleTemper")).toDouble());
    dev.nozzleTarget =
        int(telemetry.value(QStringLiteral("nozzleTargetTemper")).toDouble());
    dev.bedTemp = int(telemetry.value(QStringLiteral("bedTemper")).toDouble());
    dev.bedTarget = int(telemetry.value(QStringLiteral("bedTargetTemper")).toDouble());
    const QString subtask = telemetry.value(QStringLiteral("subtaskName")).toString();
    if (!subtask.isEmpty())
        dev.taskName = subtask;
}

void MoonrakerDeviceService::onBambuTelemetry(const QVariantMap &telemetry)
{
    Device *dev = findBambuTarget();
    if (!dev || !dev->isBambu)
        return;
    applyBambuTelemetryMap(*dev, telemetry);
    touch();
}

void MoonrakerDeviceService::onBambuUploadFinished(bool success, const QString &error)
{
    if (!bambuUploadInFlight_)
        return; // 非发送链路（进度/结果信号已逐字转发，状态机不翻）
    bambuUploadInFlight_ = false;
    uploadInFlight_ = false;
    if (bambuCancelRequested_) {
        bambuCancelRequested_ = false;
        emit sendPrintCancelled();
        return;
    }
    if (!success) {
        emit sendPrintFailed(error.isEmpty() ? QStringLiteral("Bambu FTPS 上传失败")
                                             : error);
        return;
    }
    // 上传完成 → BambuLanClient 内部发布 project_file；MQTT 在线才算真启动
    // （离线时其内部诚实报 errorOccurred，这里如实报失败，绝不假成功）
    if (bambuClient_ && bambuClient_->isConnectedToPrinter())
        emit sendPrintSucceeded();
    else
        emit sendPrintFailed(QStringLiteral("Bambu MQTT 未连接，无法启动打印"));
}

// ── 设备清单 ─────────────────────────────────────────────────────────────

int MoonrakerDeviceService::deviceCount() const
{
    if (searchText_.isEmpty())
        return devices_.size();
    int n = 0;
    for (const Device &dev : devices_) {
        if (matchesFilter(dev))
            ++n;
    }
    return n;
}

QVariantMap MoonrakerDeviceService::deviceAt(int filteredIndex) const
{
    const int real = filteredToReal(filteredIndex);
    return real == -1 ? QVariantMap{} : displayData(devices_.at(real));
}

QVariantMap MoonrakerDeviceService::displayData(const Device &dev)
{
    QVariantMap map;
    map.insert(QStringLiteral("name"), dev.name);
    map.insert(QStringLiteral("model"), dev.model);
    map.insert(QStringLiteral("ip"), dev.ip);
    map.insert(QStringLiteral("mac"), dev.mac);
    map.insert(QStringLiteral("status"), dev.status);
    map.insert(QStringLiteral("online"), dev.online);
    map.insert(QStringLiteral("demo"), false); // LAN 后端无演示条目
    map.insert(QStringLiteral("isMoonraker"), dev.isMoonraker);
    map.insert(QStringLiteral("oldPrinter"), dev.oldPrinter);
    map.insert(QStringLiteral("progress"), dev.progress);
    map.insert(QStringLiteral("taskName"), dev.taskName);
    map.insert(QStringLiteral("remainingMin"), dev.remainingMin);
    // 多品牌：Moonraker 自动发现摄像头 URL（空 = 未发现）
    map.insert(QStringLiteral("cameraUrl"), dev.cameraUrl);
    // Bambu LAN-Only 族标记（凭据不进 deviceAt 列表面）
    map.insert(QStringLiteral("isBambu"), dev.isBambu);
    map.insert(QStringLiteral("transport"), dev.isBambu ? QStringLiteral("MQTT")
               : dev.isMoonraker ? QStringLiteral("HTTP") : QStringLiteral("WebSocket"));
    map.insert(QStringLiteral("supportsLegacyControls"), !dev.isBambu && !dev.isMoonraker);
    return map;
}

void MoonrakerDeviceService::selectDevice(int filteredIndex)
{
    const int real = filteredToReal(filteredIndex);
    if (real == -1 || real == selectedIndex_)
        return;
    if (canCancelSendPrint() && uploadTargetIp_ != devices_.at(real).ip)
        cancelSendPrint();
    filesReply_.clear();
    if (ws_ || moonrakerPoller_->isActive())
        closeStatusChannel();
    if (selected() && selected()->isBambu && bambuClient_) {
        bambuConnectedIp_.clear();
        bambuConnectedSerial_.clear();
        bambuClient_->disconnectFromDevice();
    }
    selectedIndex_ = real;
    QSettings settings;
    settings.setValue(QLatin1String(kSettingsLastIp), devices_.at(real).ip);
    emit selectedDeviceChanged();
}

bool MoonrakerDeviceService::addManualDevice(const QString &name, const QString &ip,
                                             const QString &accessCode, int port)
{
    lastAddDeviceError_.clear();
    // 多品牌灵活解析：接受 `http(s)://host:port`、`host:port` 或裸 IP。
    // 旧调用方（Bambu 表单默认 8883）与 <=0 端口统一回退 Moonraker 缺省
    // 7125；显式端口（如 7125 / 17125 / 表单输入）优先。
    QString host = ip.trimmed();
    if (host.isEmpty()) {
        lastAddDeviceError_ = tr("添加设备失败：IP 地址不能为空。");
        return false;
    }
    int effectivePort = port;
    if (host.startsWith(QLatin1String("http://"), Qt::CaseInsensitive))
        host.remove(0, 7);
    else if (host.startsWith(QLatin1String("https://"), Qt::CaseInsensitive))
        host.remove(0, 8);
    host = host.trimmed();
    // 去掉尾部路径（用户粘贴完整 URL 时丢弃 /server/info 之类后缀）
    const int slash = host.indexOf(QLatin1Char('/'));
    if (slash != -1)
        host.truncate(slash);
    const int colon = host.lastIndexOf(QLatin1Char(':'));
    if (colon != -1) {
        const QString tail = host.mid(colon + 1);
        bool ok = false;
        const int parsed = tail.toInt(&ok);
        if (ok && parsed > 0 && parsed <= 65535) {
            effectivePort = parsed;
            host.truncate(colon);
        }
    }
    if (host.isEmpty()) {
        lastAddDeviceError_ = tr("添加设备失败：IP 地址不能为空。");
        return false;
    }
    // Bambu LAN-Only：非空 access code（8 位 LAN 访问码，或显式 8883 端口
    // 携带任意非空码）→ Bambu 设备；mqttPort = port>0 ? port : 8883。
    // 凭据后续可经 setSelectedDeviceAccessCode 修正。
    const bool accessGiven = !accessCode.isEmpty();
    const bool isBambuDevice =
        accessGiven && (accessCode.size() == 8 || port == 8883);
    if (isBambuDevice) {
        if (matchingIndexByIp(host) != -1) {
            lastAddDeviceError_ = tr("添加设备失败：IP %1 已存在。").arg(host);
            return false;
        }
        Device dev;
        dev.name = name.isEmpty() ? host : name;
        dev.ip = host;
        dev.isBambu = true;
        dev.accessCode = accessCode;
        dev.mqttPort = effectivePort > 0 ? effectivePort : 8883;
        dev.status = QStringLiteral("offline"); // 未连接不假在线（连接需 serial+码）
        devices_.append(dev);
        persist();
        touch();
        return true;
    }
    if (effectivePort <= 0 || effectivePort == 8883)
        effectivePort = kMoonrakerDefaultPort; // 8883 = Bambu 旧默认，不是 Moonraker
    if (matchingIndexByIp(host) != -1) {
        lastAddDeviceError_ = tr("添加设备失败：IP %1 已存在。").arg(host);
        return false;
    }
    Device dev;
    dev.name = name.isEmpty() ? host : name;
    dev.ip = host;
    dev.moonrakerPort = effectivePort;
    dev.status = QStringLiteral("connecting");
    devices_.append(dev);
    persist();
    touch();
    // 手动添加先入表（connecting），立即探测 /server/info（多品牌
    // Voron/Qidi/Sovol/MainsailOS 等无 Creality /info；真实局域网打印机的
    // 活性由 HTTP 200 + Moonraker 特征字段确认，探测失败诚实保持离线）。
    probeMoonrakerDevice(devices_.size() - 1, name);
    return true;
}

QString MoonrakerDeviceService::deviceListJson() const
{
    QJsonArray arr;
    // Discovery is independent of the Monitor search filter.
    for (const Device &dev : devices_)
        arr.append(QJsonValue::fromVariant(displayData(dev)));
    return QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Compact));
}

int MoonrakerDeviceService::filteredDeviceCount() const { return deviceCount(); }

QString MoonrakerDeviceService::searchText() const { return searchText_; }

void MoonrakerDeviceService::setSearchText(const QString &text)
{
    if (searchText_ == text)
        return;
    searchText_ = text;
    emit searchTextChanged();
    touch();
}

// ── 状态通道 ─────────────────────────────────────────────────────────────

void MoonrakerDeviceService::refresh()
{
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    for (int i = 0; i < devices_.size(); ++i) {
        const Device &dev = devices_.at(i);
        if (dev.ip.isEmpty() || dev.isBambu || dev.disconnected)
            continue;
        if (dev.isMoonraker) {
            pollMoonrakerStatusForDevice(i);
        } else if (!dev.online && dev.moonrakerPort > 0
                   && (nowMs - dev.lastProbeMs) >= 5000) {
            // Manually added device whose initial /server/info probe failed:
            // re-probe periodically without prematurely setting isMoonraker.
            probeMoonrakerDevice(i, dev.name);
        }
    }
}

void MoonrakerDeviceService::ensureWebSocket()
{
    if (ws_)
        return;
    ws_ = new QWebSocket(QString(), QWebSocketProtocol::VersionLatest, this);
    connect(ws_, &QWebSocket::textMessageReceived,
            this, &MoonrakerDeviceService::onWsTextMessage);
    connect(ws_, &QWebSocket::connected, this, [this]() {
        if (Device *dev = selected()) {
            dev->online = true;
            if (dev->status == QLatin1String("connecting")
                || dev->status == QLatin1String("offline")) {
                dev->status = QStringLiteral("idle");
            }
            touch();
        }
    });
    connect(ws_, &QWebSocket::disconnected, this, [this]() {
        if (Device *dev = selected()) {
            if (!dev->isMoonraker) {
                dev->online = false;
                dev->status = QStringLiteral("offline");
                touch();
            }
        }
    });
    connect(ws_, &QWebSocket::errorOccurred, this, [this](QAbstractSocket::SocketError) {
        if (Device *dev = selected()) {
            if (!dev->isMoonraker) {
                dev->online = false;
                dev->status = QStringLiteral("offline");
                touch();
            }
        }
    });
}

void MoonrakerDeviceService::connectDevice(int filteredIndex)
{
    if (filteredToReal(filteredIndex) < 0)
        return;
    selectDevice(filteredIndex);
    Device *dev = selected();
    if (!dev)
        return;
    dev->disconnected = false;
    if (dev->isBambu) {
        // Bambu LAN-Only：serial（SSDP 发现补全）+ 8 位 access code 齐备才建连
        // （BambuLanClient 同款校验；缺凭据诚实保持离线，等凭据录入）
        if (dev->serial.isEmpty() || dev->accessCode.size() != 8) {
            dev->online = false;
            dev->status = QStringLiteral("offline");
            touch();
            return;
        }
        const QString ip = dev->ip;
        const QString serial = dev->serial;
        const QString code = dev->accessCode;
        const int port = dev->mqttPort > 0 ? dev->mqttPort : 8883;
        dev->status = QStringLiteral("connecting");
        bambuConnectedIp_ = ip;
        bambuConnectedSerial_ = serial;
        touch();
        ensureBambuClient()->connectToDevice(ip, serial, code, port);
        return;
    }
    openStatusChannel();
}

void MoonrakerDeviceService::disconnectDevice(int filteredIndex)
{
    const int real = resolveTargetRealIndex(filteredIndex);
    if (real == -1)
        return;
    if (canCancelSendPrint() && uploadTargetIp_ == devices_.at(real).ip)
        cancelSendPrint();
    if (real == selectedIndex_ && devices_.at(real).isBambu && bambuClient_) {
        bambuConnectedIp_.clear();
        bambuConnectedSerial_.clear();
        bambuClient_->disconnectFromDevice();
    }
    if (real == selectedIndex_) {
        filesReply_.clear();
        closeStatusChannel();
    }
    devices_[real].disconnected = true;
    devices_[real].probeReply.clear();
    devices_[real].statusReply.clear();
    devices_[real].webcamReply.clear();
    devices_[real].online = false;
    devices_[real].status = QStringLiteral("offline");
    touch();
}

void MoonrakerDeviceService::openStatusChannel()
{
    Device *dev = selected();
    if (!dev || dev->ip.isEmpty())
        return;
    closeStatusChannel();
    dev->status = QStringLiteral("connecting");
    touch();

    if (dev->isMoonraker) {
        moonrakerPoller_->start();
        pollMoonrakerStatus();
        // 连接时刷新摄像头自动发现（/server/webcams/list）——URL 可能在
        // 离线期间变更。
        discoverMoonrakerWebcam(selectedIndex_);
        return;
    }
    if (dev->moonrakerPort > 0 && !dev->oldPrinter) {
        probeMoonrakerDevice(selectedIndex_, dev->name);
        return;
    }
    ensureWebSocket();
    const int port = portsOverrideWs_ > 0
                         ? portsOverrideWs_
                         : (dev->secure ? (dev->wssPort > 0 ? dev->wssPort : 443)
                                        : kLegacyWsPort);
    const QString scheme = dev->secure ? QStringLiteral("wss") : QStringLiteral("ws");
    ws_->open(QUrl(QStringLiteral("%1://%2:%3").arg(scheme).arg(dev->ip).arg(port)));
}

void MoonrakerDeviceService::closeStatusChannel()
{
    moonrakerPoller_->stop();
    if (ws_) {
        ws_->disconnect(this);
        ws_->close();
        ws_->deleteLater();
        ws_ = nullptr;
    }
}

void MoonrakerDeviceService::pollMoonrakerStatus()
{
    if (selectedIndex_ >= 0 && selectedIndex_ < devices_.size())
        pollMoonrakerStatusForDevice(selectedIndex_);
}

void MoonrakerDeviceService::pollMoonrakerStatusForDevice(int realIndex)
{
    if (realIndex < 0 || realIndex >= devices_.size())
        return;
    Device &target = devices_[realIndex];
    if (!target.isMoonraker || target.ip.isEmpty() || target.disconnected
        || target.isBambu || target.statusReply)
        return;
    const QString devIp = target.ip;
    QNetworkRequest request{
        QUrl(moonrakerBase(target)
             + QStringLiteral("/printer/objects/query?"
                              "extruder=target,temperature&heater_bed=target,"
                              "temperature&print_stats=filename,state,layer,"
                              "total_layer&display_status=progress"))};
    request.setTransferTimeout(2500);
    QNetworkReply *reply = manager_->get(request);
    target.statusReply = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply, devIp]() {
        reply->deleteLater();
        const int idx = matchingIndexByIp(devIp);
        if (idx < 0 || devices_.at(idx).statusReply != reply)
            return;
        Device &dev = devices_[idx];
        dev.statusReply.clear();
        if (dev.isBambu)
            return;
        const QJsonObject status = reply->error() == QNetworkReply::NoError
            ? QJsonDocument::fromJson(reply->readAll()).object()
                  .value(QStringLiteral("result")).toObject()
                  .value(QStringLiteral("status")).toObject()
            : QJsonObject{};
        const QJsonObject stats = status.value(QStringLiteral("print_stats")).toObject();
        const QString state = stats.value(QStringLiteral("state")).toString();
        if (state.isEmpty()) {
            if (dev.online || dev.status == QLatin1String("connecting")) {
                dev.online = false;
                dev.status = QStringLiteral("offline");
                touch();
            }
            return;
        }
        dev.online = true;
        const QJsonObject extruder = status.value(QStringLiteral("extruder")).toObject();
        dev.nozzleTemp = int(extruder.value(QStringLiteral("temperature")).toDouble());
        dev.nozzleTarget = int(extruder.value(QStringLiteral("target")).toDouble());
        const QJsonObject bed = status.value(QStringLiteral("heater_bed")).toObject();
        dev.bedTemp = int(bed.value(QStringLiteral("temperature")).toDouble());
        dev.bedTarget = int(bed.value(QStringLiteral("target")).toDouble());
        dev.taskName = stats.value(QStringLiteral("filename")).toString();
        dev.status = (state == QLatin1String("printing")) ? QStringLiteral("printing")
                    : (state == QLatin1String("paused"))  ? QStringLiteral("paused")
                                                          : QStringLiteral("idle");
        dev.progress = int(status.value(QStringLiteral("display_status"))
                               .toObject()
                               .value(QStringLiteral("progress"))
                               .toDouble(0)
                           * 100);
        // 多品牌：layer/total_layer 为部分 Moonraker 分支（创想 K1 族等）
        // 提供的可选字段——存在才读，通用 Moonraker 缺失时诚实保持 0。
        dev.currentLayer = stats.value(QStringLiteral("layer")).toInt();
        dev.totalLayer = stats.value(QStringLiteral("total_layer")).toInt();
        touch();
    });
}

void MoonrakerDeviceService::onWsTextMessage(const QString &message)
{
    // 4408 推送：状态字段在顶层 params 风格 JSON 里
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(message.toUtf8(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject())
        return;
    const QJsonObject root = doc.object();
    // 收尾#4：pFileList 推送（requestDeviceFiles 的 get 应答）
    if (root.contains(QStringLiteral("pFileList"))) {
        QVariantList files;
        const QJsonArray arr = root.value(QStringLiteral("pFileList")).toArray();
        for (const QJsonValue &v : arr) {
            const QJsonObject f = v.toObject();
            QVariantMap row;
            row.insert(QStringLiteral("name"), f.value(QStringLiteral("name")).toString());
            row.insert(QStringLiteral("size"), f.value(QStringLiteral("size")).toVariant());
            row.insert(QStringLiteral("path"), f.value(QStringLiteral("path")).toString());
            files.append(row);
        }
        emit deviceFilesReady(files);
    }
    if (Device *dev = selected()) {
        applyStatusFields(*dev, root);
        touch();
    }
}

void MoonrakerDeviceService::applyStatusFields(Device &dev, const QJsonObject &params)
{
    dev.online = true;
    // 收尾#1：err.errcode（0/缺失=无错误；bundle deviceMgr 同款字段）
    const QJsonObject err = params.value(QStringLiteral("err")).toObject();
    if (!err.isEmpty())
        dev.errorCode = err.value(QStringLiteral("errcode")).toInt(0);
    const int state = params.value(QStringLiteral("state")).toInt(-1);
    if (state == 0)
        dev.status = QStringLiteral("idle");
    else if (state == 1)
        dev.status = QStringLiteral("printing");
    const QJsonObject printInfo = params.value(QStringLiteral("printInfo")).toObject();
    if (printInfo.contains(QStringLiteral("gcodeName")))
        dev.taskName = printInfo.value(QStringLiteral("gcodeName")).toString();
    const QJsonArray telemetry = params.value(QStringLiteral("iotTelemetry")).toArray();
    for (const QJsonValue &v : telemetry) {
        const QJsonObject t = v.toObject();
        const QString key = t.value(QStringLiteral("key")).toString();
        const int value = int(t.value(QStringLiteral("value")).toDouble());
        if (key == QLatin1String("printProgress"))
            dev.progress = value;
        else if (key == QLatin1String("printLeftTime"))
            dev.remainingMin = value;
        else if (key == QLatin1String("layer"))
            dev.currentLayer = value;
    }
    const QJsonObject currentTemp = params.value(QStringLiteral("currentTemp")).toObject();
    if (!currentTemp.isEmpty()) {
        dev.nozzleTemp = int(currentTemp.value(QStringLiteral("nozzleTemp")).toDouble());
        dev.bedTemp = int(currentTemp.value(QStringLiteral("bedTemp")).toDouble());
    }
    const QJsonObject targetTemp = params.value(QStringLiteral("targetTemp")).toObject();
    if (!targetTemp.isEmpty()) {
        dev.nozzleTarget = int(targetTemp.value(QStringLiteral("nozzleTemp")).toDouble());
        dev.bedTarget = int(targetTemp.value(QStringLiteral("bedTemp")).toDouble());
    }
}

// ── 控制命令 ─────────────────────────────────────────────────────────────

bool MoonrakerDeviceService::wsSet(const QJsonObject &params)
{
    // 未连接：无副作用（诚实不支持）
    if (!ws_ || ws_->state() != QAbstractSocket::ConnectedState)
        return false;
    QJsonObject msg;
    msg.insert(QStringLiteral("method"), QStringLiteral("set"));
    msg.insert(QStringLiteral("params"), params);
    return ws_->sendTextMessage(QString::fromUtf8(QJsonDocument(msg).toJson(QJsonDocument::Compact))) > 0;
}

void MoonrakerDeviceService::pausePrint(int filteredIndex)
{
    const int real = resolveTargetRealIndex(filteredIndex);
    if (real == -1)
        return;
    const Device &dev = devices_.at(real);
    if (dev.isBambu) {
        // 单 MQTT 通道 = 选中设备：非选中目标不冒领命令；未连接时
        // BambuLanClient 诚实拒绝（false + errorOccurred，无副作用）
        if (real == selectedIndex_ && bambuClient_)
            bambuClient_->pausePrint();
        return;
    }
    if (dev.isMoonraker) {
        QNetworkRequest req{QUrl(moonrakerBase(dev) + QStringLiteral("/printer/print/pause"))};
        req.setTransferTimeout(kMoonrakerControlTimeoutMs);
        QNetworkReply *reply = manager_->post(req, QByteArray());
        connect(reply, &QNetworkReply::finished, reply, &QNetworkReply::deleteLater);
        return;
    }
    if (real != selectedIndex_)
        return;
    QJsonObject params;
    params.insert(QStringLiteral("pause"), 1);
    wsSet(params);
}

void MoonrakerDeviceService::resumePrint(int filteredIndex)
{
    const int real = resolveTargetRealIndex(filteredIndex);
    if (real == -1)
        return;
    const Device &dev = devices_.at(real);
    if (dev.isBambu) {
        if (real == selectedIndex_ && bambuClient_)
            bambuClient_->resumePrint();
        return;
    }
    if (dev.isMoonraker) {
        QNetworkRequest req{QUrl(moonrakerBase(dev) + QStringLiteral("/printer/print/resume"))};
        req.setTransferTimeout(kMoonrakerControlTimeoutMs);
        QNetworkReply *reply = manager_->post(req, QByteArray());
        connect(reply, &QNetworkReply::finished, reply, &QNetworkReply::deleteLater);
        return;
    }
    if (real != selectedIndex_)
        return;
    QJsonObject params;
    params.insert(QStringLiteral("pause"), 0);
    wsSet(params);
}

void MoonrakerDeviceService::stopPrint(int filteredIndex)
{
    const int real = resolveTargetRealIndex(filteredIndex);
    if (real == -1)
        return;
    const Device &dev = devices_.at(real);
    if (dev.isBambu) {
        if (real == selectedIndex_ && bambuClient_)
            bambuClient_->stopPrint();
        return;
    }
    if (dev.isMoonraker) {
        QNetworkRequest req{QUrl(moonrakerBase(dev) + QStringLiteral("/printer/print/cancel"))};
        req.setTransferTimeout(kMoonrakerControlTimeoutMs);
        QNetworkReply *reply = manager_->post(req, QByteArray());
        connect(reply, &QNetworkReply::finished, reply, &QNetworkReply::deleteLater);
        return;
    }
    if (real != selectedIndex_)
        return;
    QJsonObject params;
    params.insert(QStringLiteral("stop"), 1);
    wsSet(params);
}

// ── 上传 + 启动（sendPrintViaFtp 接口名的 Moonraker/4408 实现） ──────────

bool MoonrakerDeviceService::uploadAndStart(int filteredIndex, const QString &gcodePath)
{
    const int real = filteredToReal(filteredIndex);
    if (real == -1) {
        emit sendPrintFailed(QStringLiteral("未选择打印机"));
        return false;
    }
    if (uploadInFlight_) {
        emit sendPrintFailed(QStringLiteral("已有发送任务进行中"));
        return false;
    }
    const Device dev = devices_.at(real);
    uploadTargetIp_ = dev.ip;
    if (dev.isBambu) {
        // Bambu LAN-Only 发送链：FTPS 上传 /cache/<file> + MQTT project_file
        // 启动（BambuLanClient 内部链式执行）。目标 = 已连接的选中设备；
        // 未连接时 printLocalFile 照常上传但启动阶段诚实报错。
        if (real != selectedIndex_ || !bambuClient_) {
            emit sendPrintFailed(
                QStringLiteral("Bambu 设备未连接，请先连接并录入访问码"));
            return false;
        }
        const bool started = bambuClient_->printLocalFile(gcodePath, QString());
        if (!started) {
            // U11 契约：false 必伴随 sendPrintFailed（同步 uploadFinished 若已
            // 触发，其桥接在 bambuUploadInFlight_ 置位前被忽略，不会双发）
            emit sendPrintFailed(QStringLiteral("Bambu 发送任务无法启动"));
            return false;
        }
        return true;
    }
    auto *file = new QFile(gcodePath);
    if (!file->open(QIODevice::ReadOnly)) {
        const QString p = gcodePath;
        delete file;
        emit sendPrintFailed(QStringLiteral("无法读取 G-code 文件：%1").arg(p));
        return false;
    }
    const QString fileName = QFileInfo(gcodePath).fileName();

    uploadInFlight_ = true;
    const QPointer<QWebSocket> channel = real == selectedIndex_ ? ws_ : nullptr;

    // 4408: POST /upload/<urlencode(name)>；Moonraker: POST /server/files/upload
    const int port = portsOverrideHttp_ > 0
                         ? portsOverrideHttp_
                         : (dev.isMoonraker
                                ? (dev.moonrakerPort > 0 ? dev.moonrakerPort
                                                         : kMoonrakerDefaultPort)
                                : dev.httpPort);
    const QString legacyScheme =
        (dev.secure && portsOverrideHttp_ <= 0) ? QStringLiteral("https")
                                                : QStringLiteral("http");
    QUrl url = dev.isMoonraker
                   ? QUrl(moonrakerBase(dev) + QStringLiteral("/server/files/upload"))
                   : QUrl(QStringLiteral("%1://%2:%3/upload/%4")
                              .arg(legacyScheme, dev.ip)
                              .arg(port)
                              .arg(QString::fromUtf8(QUrl::toPercentEncoding(fileName))));

    auto *multi = new QHttpMultiPart(QHttpMultiPart::FormDataType);
    QHttpPart filePart;
    filePart.setHeader(QNetworkRequest::ContentDispositionHeader,
                       QVariant(QStringLiteral(
                                    "form-data; name=\"file\"; filename=\"%1\"")
                                    .arg(fileName)));
    filePart.setBodyDevice(file);
    file->setParent(multi);
    multi->append(filePart);

    QNetworkRequest request{url};
    request.setTransferTimeout();
    if (!dev.isMoonraker && legacyScheme == QLatin1String("https"))
        request.setSslConfiguration(LanDeviceProbe::lenientTlsConfiguration());
    QNetworkReply *reply = manager_->post(request, multi);
    if (!dev.isMoonraker && legacyScheme == QLatin1String("https")) {
        connect(reply, &QNetworkReply::sslErrors, reply,
                [reply](const QList<QSslError> &errors) { reply->ignoreSslErrors(errors); });
    }
    // C4: the multipart (and the G-code QFile it owns) must die with the
    // reply, otherwise every send leaks it and keeps the file handle open.
    multi->setParent(reply);
    uploadReply_ = reply; // 收尾#3：取消句柄

    connect(reply, &QNetworkReply::uploadProgress, this,
            [this](qint64 sent, qint64 total) {
                if (total > 0)
                    emit sendPrintUploadProgress(int(sent * 100 / total));
            });
    connect(reply, &QNetworkReply::finished, this, [this, reply, fileName, dev, channel]() {
        reply->deleteLater();
        uploadReply_ = nullptr;
        uploadInFlight_ = false;
        const bool wasAborted = reply->error() == QNetworkReply::OperationCanceledError;
        if (wasAborted) {
            emit sendPrintCancelled();
            return;
        }
        const QByteArray body = reply->readAll();
        if (reply->error() != QNetworkReply::NoError) {
            emit sendPrintFailed(reply->errorString());
            return;
        }
        if (dev.isMoonraker) {
            // Moonraker 上传成功（{"result":"ok"}）→ 启动打印。
            QNetworkRequest startReq{
                QUrl(moonrakerBase(dev)
                     + QStringLiteral("/printer/print/start?filename=")
                     + QString::fromUtf8(QUrl::toPercentEncoding(fileName)))};
            const auto response = QJsonDocument::fromJson(body).object();
            const auto result = response.value("result");
            const auto item = result.isObject() ? result.toObject().value("item") : response.value("item");
            // A successful transport can still carry an error or a receipt for
            // a different file. Never start a pre-existing file by mistake.
            const bool acknowledged = item.isUndefined() ? result.toString() == "ok"
                : item.toObject().value("path").toString() == fileName;
            if (response.contains("error") || !acknowledged) {
                emit sendPrintFailed(tr("设备上传响应异常"));
                return;
            }
            startReq.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/x-www-form-urlencoded"));
            startReq.setTransferTimeout();
            uploadInFlight_ = true;
            QNetworkReply *startReply = manager_->post(startReq, QByteArray());
            connect(startReply, &QNetworkReply::finished, this,
                    [this, startReply]() {
                        startReply->deleteLater();
                        uploadInFlight_ = false;
                        if (startReply->error() != QNetworkReply::NoError) {
                            emit sendPrintFailed(tr("未收到有效的启动确认，请先检查打印机状态。")
                                                 + QLatin1Char(' ') + startReply->errorString());
                            return;
                        }
                        const auto result = QJsonDocument::fromJson(startReply->readAll()).object();
                        if (result.contains("error") || result.value("result").toString() != "ok")
                            emit sendPrintFailed(tr("未收到有效的启动确认，请先检查打印机状态。"));
                        else
                            emit sendPrintSucceeded();
                    });
            // The command is now on the wire. Keep the UI busy until its reply.
            emit sendPrintUploadProgress(100);
            return;
        }
        // 4408：响应 body 含 "OK" 即成功；启动走 ws opGcodeFile。
        if (!body.contains("OK")) {
            emit sendPrintFailed(tr("设备上传响应异常"));
            return;
        }
        QJsonObject params;
        params.insert(QStringLiteral("opGcodeFile"),
                      QStringLiteral("printprt:/") + fileName);
        if (enableSelfTest_)
            params.insert(QStringLiteral("enableSelfTest"), 1);
        if (!channel || channel != ws_ || !selected() || selected()->ip != dev.ip || !wsSet(params)) {
            emit sendPrintFailed(tr("打印机连接已断开，未发送启动命令"));
            return;
        }
        emit sendPrintSucceeded();
    });
    emit sendPrintUploadStarted();
    return true;
}

bool MoonrakerDeviceService::sendPrintViaFtp(int filteredIndex, const QString &gcodePath)
{
    // 接口名保留（IDeviceDataPlane 兼容），实现为 Moonraker/4408 HTTP 上传。
    return uploadAndStart(filteredIndex, gcodePath);
}

void MoonrakerDeviceService::startPrint(int filteredIndex, const QString &gcodePath)
{
    uploadAndStart(filteredIndex, gcodePath);
}

void MoonrakerDeviceService::cancelSendPrint()
{
    // Bambu 链：取消 FTPS 上传（uploadFinished(false) 到达时经取消标记转
    // sendPrintCancelled）；标记只在在途时置位，终态桥负责清位。
    if (bambuUploadInFlight_ && bambuClient_) {
        bambuCancelRequested_ = true;
        bambuClient_->cancelUpload();
        return;
    }
    // 收尾#3：abort() → OperationCanceledError → finished 分支发
    // sendPrintCancelled（与 mock 后端语义一致）。
    if (uploadReply_ && uploadInFlight_)
        uploadReply_->abort();
}

// ── 遥测（Bambu 设备走 BambuLanClient::parseReport 纯函数面；其余诚实 false）──

bool MoonrakerDeviceService::applyMqttReportPayload(const QString &payload, int deviceIndex)
{
    const int real = deviceIndex >= 0 ? filteredToReal(deviceIndex)
                                      : resolveTargetRealIndex(-1);
    if (real < 0 || real >= devices_.size())
        return false;
    Device &dev = devices_[real];
    if (!dev.isBambu)
        return false; // 非 Bambu 设备无 device/<serial>/report 信封
    const QByteArray json = payload.toUtf8();
    // 坏包判定与 BambuLanClient::parseReport 同款（JSON 对象才接受）——
    // 缺席字段保留 previous（缺省 {}）的 delta 语义也一致
    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(json, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject())
        return false;
    applyBambuTelemetryMap(dev, owzx::BambuLanClient::telemetryToVariantMap(
                                    owzx::BambuLanClient::parseReport(json)));
    touch();
    return true;
}

// ── 便捷 getter（扩展面覆盖） ─────────────────────────────────────────────

QString MoonrakerDeviceService::selectedDeviceName() const
{
    const Device *dev = selected();
    return dev ? dev->name : QString();
}

QString MoonrakerDeviceService::selectedDeviceModel() const
{
    const Device *dev = selected();
    return dev ? dev->model : QString();
}

QString MoonrakerDeviceService::selectedDeviceSerial() const
{
    const Device *dev = selected();
    if (!dev)
        return QString();
    // Bambu LAN-Only：SSDP 序列号即身份（MQTT topic 构成）；其余 LAN 设备
    // 无序列号，mac 即身份
    if (dev->isBambu && !dev->serial.isEmpty())
        return dev->serial;
    return dev->mac;
}

int MoonrakerDeviceService::selectedDeviceProgress() const
{
    const Device *dev = selected();
    return dev ? dev->progress : 0;
}

QString MoonrakerDeviceService::selectedDeviceTaskName() const
{
    const Device *dev = selected();
    return dev ? dev->taskName : QString();
}

QString MoonrakerDeviceService::selectedDeviceCameraUrl() const
{
    const Device *dev = selected();
    return dev ? dev->cameraUrl : QString();
}

// ── 遥测 getter（选中设备） ───────────────────────────────────────────────

bool MoonrakerDeviceService::selectedDeviceOnline() const
{
    const Device *dev = selected();
    return dev ? dev->online : false;
}

QString MoonrakerDeviceService::selectedDeviceStatus() const
{
    const Device *dev = selected();
    return dev ? dev->status : QString();
}

QString MoonrakerDeviceService::selectedDeviceIp() const
{
    const Device *dev = selected();
    return dev ? dev->ip : QString();
}

bool MoonrakerDeviceService::isMqttConnected() const
{
    // 语义映射：LAN 后端"已连接" = 状态通道活着（ws 连接或轮询进行中）；
    // Bambu 设备 = MQTTS 通道真在线（纯状态读，无网络副作用）
    const Device *dev = selected();
    if (dev && dev->isBambu)
        return bambuClient_ && bambuClient_->isConnectedToPrinter();
    return dev ? dev->online : false;
}

int MoonrakerDeviceService::selectedDeviceTemperature() const
{
    const Device *dev = selected();
    return dev ? dev->nozzleTemp : 0;
}

int MoonrakerDeviceService::selectedDeviceBedTemperature() const
{
    const Device *dev = selected();
    return dev ? dev->bedTemp : 0;
}

int MoonrakerDeviceService::selectedDeviceNozzleTargetTemp() const
{
    const Device *dev = selected();
    return dev ? dev->nozzleTarget : 0;
}

int MoonrakerDeviceService::selectedDeviceBedTargetTemp() const
{
    const Device *dev = selected();
    return dev ? dev->bedTarget : 0;
}

int MoonrakerDeviceService::selectedDeviceTotalLayerNum() const
{
    const Device *dev = selected();
    return dev ? dev->totalLayer : 0;
}

int MoonrakerDeviceService::selectedDeviceCurrentLayerNum() const
{
    const Device *dev = selected();
    return dev ? dev->currentLayer : 0;
}

int MoonrakerDeviceService::selectedDeviceRemainingTime() const
{
    const Device *dev = selected();
    return dev ? dev->remainingMin : 0;
}

QString MoonrakerDeviceService::selectedDeviceErrorText() const
{
    const Device *dev = selected();
    return dev ? LanErrorCodes::text(dev->errorCode) : QString();
}

// ── 凭据（仅 Bambu 设备携带 LAN 访问码，其余诚实空/0） ──────────────────

QString MoonrakerDeviceService::selectedDeviceAccessCode() const
{
    const Device *dev = selected();
    return (dev && dev->isBambu) ? dev->accessCode : QString();
}

int MoonrakerDeviceService::selectedDeviceMqttPort() const
{
    const Device *dev = selected();
    return (dev && dev->isBambu && dev->mqttPort > 0) ? dev->mqttPort : 0;
}

void MoonrakerDeviceService::setSelectedDeviceAccessCode(const QString &accessCode,
                                                         int port)
{
    Device *dev = selected();
    if (!dev || !dev->isBambu)
        return; // 非 Bambu 设备无访问码语义（接口诚实缺省）
    dev->accessCode = accessCode;
    if (port > 0)
        dev->mqttPort = port;
    persist();
    touch();
}


// ── 收尾#4：设备文件管理 ──────────────────────────────────────────────────

void MoonrakerDeviceService::requestDeviceFiles()
{
    Device *dev = selected();
    if (!dev)
        return;
    if (dev->isMoonraker) {
        // Moonraker：GET /server/files/list?root=gcodes
        QNetworkRequest req{
            QUrl(moonrakerBase(*dev) + QStringLiteral("/server/files/list?root=gcodes"))};
        req.setTransferTimeout(3000);
        QNetworkReply *reply = manager_->get(req);
        filesReply_ = reply;
        connect(reply, &QNetworkReply::finished, this, [this, reply]() {
            reply->deleteLater();
            if (filesReply_ != reply)
                return;
            filesReply_.clear();
            if (reply->error() != QNetworkReply::NoError)
                return;
            QVariantList files;
            const auto result = QJsonDocument::fromJson(reply->readAll()).object()
                                    .value(QStringLiteral("result"));
            const QJsonArray items = result.isArray() ? result.toArray()
                : result.toObject().value(QStringLiteral("files")).toArray();
            for (const QJsonValue &v : items) {
                const QJsonObject f = v.toObject();
                const QString path = f.value(QStringLiteral("path")).toString();
                const QString name = f.value(QStringLiteral("name")).toString();
                const QString target = result.isArray() ? path : (name.isEmpty() ? path : name);
                if (target.isEmpty())
                    continue;
                QVariantMap row;
                row.insert(QStringLiteral("name"), target);
                row.insert(QStringLiteral("size"), f.value(QStringLiteral("size")).toVariant());
                row.insert(QStringLiteral("path"), f.value(QStringLiteral("path")).toString());
                files.append(row);
            }
            emit deviceFilesReady(files);
        });
        return;
    }
    // 4408：ws get pFileList（结果在后续推送里带 pFileList 键 → onWsTextMessage）
    if (ws_ && ws_->state() == QAbstractSocket::ConnectedState) {
        QJsonObject msg;
        msg.insert(QStringLiteral("method"), QStringLiteral("get"));
        QJsonObject params;
        params.insert(QStringLiteral("pFileList"), 1);
        msg.insert(QStringLiteral("params"), params);
        ws_->sendTextMessage(QString::fromUtf8(
            QJsonDocument(msg).toJson(QJsonDocument::Compact)));
    }
}

void MoonrakerDeviceService::printDeviceFile(const QString &fileName)
{
    Device *dev = selected();
    if (!dev)
        return;
    if (dev->isMoonraker) {
        QNetworkRequest req{
            QUrl(moonrakerBase(*dev) + QStringLiteral("/printer/print/start?filename=")
                 + QString::fromUtf8(QUrl::toPercentEncoding(fileName)))};
        req.setTransferTimeout(kMoonrakerControlTimeoutMs);
        QNetworkReply *reply = manager_->post(req, QByteArray());
        connect(reply, &QNetworkReply::finished, reply, &QNetworkReply::deleteLater);
        return;
    }
    QJsonObject params;
    params.insert(QStringLiteral("opGcodeFile"),
                  QStringLiteral("printprt:/") + fileName);
    if (enableSelfTest_)
        params.insert(QStringLiteral("enableSelfTest"), 1);
    wsSet(params);
}

void MoonrakerDeviceService::deleteDeviceFile(const QString &fileName)
{
    Device *dev = selected();
    if (!dev)
        return;
    if (dev->isMoonraker) {
        QNetworkRequest req{
            QUrl(moonrakerBase(*dev) + QStringLiteral("/server/files/delete?path=gcodes/")
                 + QString::fromUtf8(QUrl::toPercentEncoding(fileName)))};
        req.setTransferTimeout(kMoonrakerControlTimeoutMs);
        QNetworkReply *reply = manager_->deleteResource(req);
        connect(reply, &QNetworkReply::finished, reply, &QNetworkReply::deleteLater);
        return;
    }
    QJsonObject params;
    params.insert(QStringLiteral("delFile"), fileName);
    wsSet(params);
}


// ── 收尾#5：详细控制 ─────────────────────────────────────────────────────

void MoonrakerDeviceService::setPrintSpeedMode(int mode)
{
    // 官方 speedMode：0=极速 1=标准 2=平稳 3=静音（4408 ws 语义）。
    if (mode < 0 || mode > 3)
        return;
    QJsonObject params;
    params.insert(QStringLiteral("speedMode"), mode);
    wsSet(params);
}

void MoonrakerDeviceService::setChamberLight(bool on)
{
    QJsonObject params;
    params.insert(QStringLiteral("lightSw"), on ? 1 : 0);
    wsSet(params);
}

void MoonrakerDeviceService::setNozzleTemp(int celsius)
{
    if (celsius < 0 || celsius > 300)
        return; // 合理性守卫（官方文案：温度范围不合理）
    QJsonObject params;
    params.insert(QStringLiteral("setNozzleTemp"), celsius);
    wsSet(params);
}

void MoonrakerDeviceService::markDeviceMoonraker(int filteredIndex, int moonrakerPort)
{
    const int real = filteredToReal(filteredIndex);
    if (real == -1)
        return;
    devices_[real].isMoonraker = true;
    devices_[real].moonrakerPort = moonrakerPort;
}


// ── 收尾#7：设备管理 ─────────────────────────────────────────────────────

void MoonrakerDeviceService::renameDevice(int filteredIndex, const QString &newName)
{
    const int real = filteredToReal(filteredIndex);
    if (real == -1 || newName.trimmed().isEmpty())
        return;
    devices_[real].name = newName.trimmed();
    persist();
    touch();
}

void MoonrakerDeviceService::removeDevice(int filteredIndex)
{
    const int real = filteredToReal(filteredIndex);
    if (real == -1)
        return;
    if (canCancelSendPrint() && uploadTargetIp_ == devices_.at(real).ip)
        cancelSendPrint();
    if (real == selectedIndex_) {
        // Bambu 选中设备被移除：拆掉共享 MQTTS 通道（诚实断开）
        if (devices_.at(real).isBambu && bambuClient_)
            bambuClient_->disconnectFromDevice();
        closeStatusChannel();
        filesReply_.clear();
        selectedIndex_ = -1;
        QSettings settings;
        settings.remove(QStringLiteral("Devices/LanLastIp"));
    }
    devices_.removeAt(real);
    if (selectedIndex_ > real)
        --selectedIndex_;
    persist();
    touch();
}

// ── 收尾#8：轴/风扇控制 ──────────────────────────────────────────────────

void MoonrakerDeviceService::moveAxis(const QString &axis, int offsetMm)
{
    // 官方语义：{setPosition:"X100"}（绝对）；这里以带符号偏移构造（bundle
    // setPosition:X±n 同款）。打印中由设备侧拒绝（官方文案：打印中，无法
    // 进行该操作）。
    if (axis.isEmpty())
        return;
    QJsonObject params;
    params.insert(QStringLiteral("setPosition"),
                  QStringLiteral("%1%2").arg(axis).arg(offsetMm));
    wsSet(params);
}

void MoonrakerDeviceService::homeAllAxes()
{
    QJsonObject params;
    params.insert(QStringLiteral("gcodeCmd"), QStringLiteral("G28"));
    wsSet(params);
}

void MoonrakerDeviceService::setFanSpeed(int percent)
{
    if (percent < 0 || percent > 100)
        return;
    QJsonObject params;
    params.insert(QStringLiteral("modelFanPct"), percent);
    wsSet(params);
}
