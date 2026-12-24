#include "BambuLanClient.h"

#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>

namespace owzx {

namespace {

QByteArray jsonObjectBytes(const QJsonObject &object)
{
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

QString sequenceToString(quint64 sequenceId)
{
    return QString::number(sequenceId);
}

/// {"print":{"sequence_id":"…","command":"…"}}（pause/resume/stop 契约形态）。
QByteArray printCommandPayload(quint64 sequenceId, const char *command)
{
    QJsonObject print;
    print.insert(QLatin1String("sequence_id"), sequenceToString(sequenceId));
    print.insert(QLatin1String("command"), QLatin1String(command));
    QJsonObject root;
    root.insert(QLatin1String("print"), print);
    return jsonObjectBytes(root);
}

/// 读取数值字段；线上温度/进度偶发字符串形态，两种都诚实接受。
double numberValue(const QJsonObject &object, const char *key, bool *present)
{
    *present = false;
    const QJsonValue value = object.value(QLatin1String(key));
    if (value.isDouble())
    {
        *present = true;
        return value.toDouble();
    }
    if (value.isString())
    {
        bool ok = false;
        const double parsed = value.toString().toDouble(&ok);
        if (ok)
        {
            *present = true;
            return parsed;
        }
    }
    return 0.0;
}

/// 十六进制分组 code 解析："HMS_0300_0100_0002" / "0300_0100_0002" / 纯 hex。
quint64 parseHmsCodeHex(const QString &codeHex, bool *ok)
{
    *ok = false;
    QString hex = codeHex;
    hex.remove(QStringLiteral("HMS_"), Qt::CaseInsensitive);
    hex.remove(QLatin1Char('_'));
    if (hex.isEmpty())
        return 0;
    const quint64 parsed = hex.toULongLong(ok, 16);
    return *ok ? parsed : 0;
}

QVariantList hmsToVariantList(const QList<BambuHmsError> &hms)
{
    QVariantList list;
    list.reserve(hms.size());
    for (const BambuHmsError &entry : hms)
    {
        QVariantMap item;
        item.insert(QLatin1String("codeHex"), entry.codeHex);
        item.insert(QLatin1String("numeric"), entry.numeric);
        item.insert(QLatin1String("code"),
                    entry.numeric ? QVariant::fromValue<qulonglong>(entry.code) : QVariant(0));
        item.insert(QLatin1String("attr"), entry.attr);
        list.append(item);
    }
    return list;
}

} // namespace

// ── 协议纯函数面 ─────────────────────────────────────────────

QString BambuLanClient::reportTopic(const QString &serial)
{
    return QStringLiteral("device/%1/report").arg(serial);
}

QString BambuLanClient::requestTopic(const QString &serial)
{
    return QStringLiteral("device/%1/request").arg(serial);
}

BambuLanTelemetry::PrintState BambuLanClient::parsePrintState(const QString &gcodeState)
{
    if (gcodeState == QLatin1String("IDLE"))
        return BambuLanTelemetry::PrintState::Idle;
    if (gcodeState == QLatin1String("RUNNING"))
        return BambuLanTelemetry::PrintState::Running;
    if (gcodeState == QLatin1String("PAUSE"))
        return BambuLanTelemetry::PrintState::Paused;
    if (gcodeState == QLatin1String("FINISH"))
        return BambuLanTelemetry::PrintState::Finished;
    if (gcodeState == QLatin1String("FAILED"))
        return BambuLanTelemetry::PrintState::Failed;
    if (gcodeState == QLatin1String("PREPARE"))
        return BambuLanTelemetry::PrintState::Prepare;
    return BambuLanTelemetry::PrintState::Unknown;
}

BambuLanTelemetry BambuLanClient::parseReport(const QByteArray &json,
                                              const BambuLanTelemetry &previous)
{
    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(json, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject())
        return previous; // 坏包：原样保留上一帧，不污染

    const QJsonObject root = doc.object();
    const QJsonValue printValue = root.value(QLatin1String("print"));
    const QJsonObject print = printValue.isObject() ? printValue.toObject() : root;

    // delta 合并基线：缺席字段保留 previous
    BambuLanTelemetry t = previous;

    if (print.contains(QLatin1String("gcode_state")))
    {
        const QJsonValue value = print.value(QLatin1String("gcode_state"));
        if (value.isString())
        {
            t.gcodeState = value.toString();
            t.state = parsePrintState(t.gcodeState);
        }
    }

    bool present = false;
    const double percent = numberValue(print, "mc_percent", &present);
    if (present)
        t.mcPercent = percent;

    const double remaining = numberValue(print, "mc_remaining_time", &present);
    if (present)
        t.mcRemainingTimeMin = static_cast<int>(qRound(remaining));

    const double layer = numberValue(print, "layer_num", &present);
    if (present)
        t.layerNum = static_cast<int>(qRound(layer));

    const double totalLayer = numberValue(print, "total_layer_num", &present);
    if (present)
        t.totalLayerNum = static_cast<int>(qRound(totalLayer));

    const double nozzle = numberValue(print, "nozzle_temper", &present);
    if (present)
        t.nozzleTemper = nozzle;

    const double nozzleTarget = numberValue(print, "nozzle_target_temper", &present);
    if (present)
        t.nozzleTargetTemper = nozzleTarget;

    const double bed = numberValue(print, "bed_temper", &present);
    if (present)
        t.bedTemper = bed;

    const double bedTarget = numberValue(print, "bed_target_temper", &present);
    if (present)
        t.bedTargetTemper = bedTarget;

    const double chamber = numberValue(print, "chamber_temper", &present);
    if (present)
        t.chamberTemper = chamber;

    const QJsonValue subtask = print.value(QLatin1String("subtask_name"));
    if (subtask.isString())
        t.subtaskName = subtask.toString();

    const QJsonValue gcodeFile = print.value(QLatin1String("gcode_file"));
    if (gcodeFile.isString())
        t.gcodeFile = gcodeFile.toString();

    const QJsonValue hmsValue = print.value(QLatin1String("hms"));
    if (hmsValue.isArray())
    {
        QList<BambuHmsError> list;
        const QJsonArray hmsArray = hmsValue.toArray();
        list.reserve(hmsArray.size());
        for (const QJsonValue &entry : hmsArray)
        {
            BambuHmsError item;
            if (entry.isObject())
            {
                const QJsonObject obj = entry.toObject();
                item.codeHex = obj.value(QLatin1String("code")).toString();
                item.attr = obj.value(QLatin1String("attr")).toString();
            }
            else if (entry.isString())
            {
                item.codeHex = entry.toString();
            }
            else if (entry.isDouble())
            {
                // 数值形态：数值直取，hex 为派生表示（诚实标注 numeric）
                item.code = static_cast<quint64>(entry.toDouble());
                item.codeHex = QString::number(item.code, 16);
                item.numeric = true;
            }
            if (!item.numeric && !item.codeHex.isEmpty())
            {
                bool ok = false;
                const quint64 parsed = parseHmsCodeHex(item.codeHex, &ok);
                if (ok)
                {
                    item.code = parsed;
                    item.numeric = true;
                }
            }
            list.append(item);
        }
        t.hms = list;
    }

    return t;
}

QVariantMap BambuLanClient::telemetryToVariantMap(const BambuLanTelemetry &t)
{
    QVariantMap m;
    m.insert(QLatin1String("state"), static_cast<int>(t.state));
    m.insert(QLatin1String("gcodeState"), t.gcodeState);
    m.insert(QLatin1String("mcPercent"), t.mcPercent);
    m.insert(QLatin1String("mcRemainingTimeMin"), t.mcRemainingTimeMin);
    m.insert(QLatin1String("layerNum"), t.layerNum);
    m.insert(QLatin1String("totalLayerNum"), t.totalLayerNum);
    m.insert(QLatin1String("nozzleTemper"), t.nozzleTemper);
    m.insert(QLatin1String("nozzleTargetTemper"), t.nozzleTargetTemper);
    m.insert(QLatin1String("bedTemper"), t.bedTemper);
    m.insert(QLatin1String("bedTargetTemper"), t.bedTargetTemper);
    m.insert(QLatin1String("chamberTemper"), t.chamberTemper);
    m.insert(QLatin1String("subtaskName"), t.subtaskName);
    m.insert(QLatin1String("gcodeFile"), t.gcodeFile);
    m.insert(QLatin1String("hms"), hmsToVariantList(t.hms));
    return m;
}

// ── 命令 payload 构造（契约精确形态）─────────────────────────

QByteArray BambuLanClient::buildPushAllPayload()
{
    QJsonObject pushing;
    pushing.insert(QLatin1String("sequence_id"), QLatin1String("0"));
    pushing.insert(QLatin1String("command"), QLatin1String("pushall"));
    QJsonObject root;
    root.insert(QLatin1String("pushing"), pushing);
    return jsonObjectBytes(root);
}

QByteArray BambuLanClient::buildPausePayload(quint64 sequenceId)
{
    return printCommandPayload(sequenceId, "pause");
}

QByteArray BambuLanClient::buildResumePayload(quint64 sequenceId)
{
    return printCommandPayload(sequenceId, "resume");
}

QByteArray BambuLanClient::buildStopPayload(quint64 sequenceId)
{
    return printCommandPayload(sequenceId, "stop");
}

QByteArray BambuLanClient::buildProjectFilePayload(quint64 sequenceId,
                                                   const BambuProjectFileOptions &options)
{
    QJsonObject print;
    print.insert(QLatin1String("sequence_id"), sequenceToString(sequenceId));
    print.insert(QLatin1String("command"), QLatin1String("project_file"));
    print.insert(QLatin1String("param"), options.param);
    print.insert(QLatin1String("subtask_name"), options.subtaskName);
    print.insert(QLatin1String("url"), options.url);
    print.insert(QLatin1String("bed_leveling"), options.bedLeveling);
    print.insert(QLatin1String("flow_cali"), options.flowCali);
    print.insert(QLatin1String("timelapse"), options.timelapse);
    print.insert(QLatin1String("use_ams"), options.useAms);
    QJsonObject root;
    root.insert(QLatin1String("print"), print);
    return jsonObjectBytes(root);
}

QByteArray BambuLanClient::buildChamberLightPayload(quint64 sequenceId, bool on)
{
    QJsonObject system;
    system.insert(QLatin1String("sequence_id"), sequenceToString(sequenceId));
    system.insert(QLatin1String("command"), QLatin1String("ledctrl"));
    system.insert(QLatin1String("led_node"), QLatin1String("chamber_light"));
    system.insert(QLatin1String("led_mode"), QLatin1String(on ? "on" : "off"));
    QJsonObject root;
    root.insert(QLatin1String("system"), system);
    return jsonObjectBytes(root);
}

QByteArray BambuLanClient::buildPrintSpeedPayload(quint64 sequenceId, int level)
{
    if (level < 1 || level > 4)
        return {}; // 诚实拒绝越界档位（publish 侧同样拒绝）
    QJsonObject print;
    print.insert(QLatin1String("sequence_id"), sequenceToString(sequenceId));
    print.insert(QLatin1String("command"), QLatin1String("print_speed"));
    print.insert(QLatin1String("param"), QString::number(level));
    QJsonObject root;
    root.insert(QLatin1String("print"), print);
    return jsonObjectBytes(root);
}

// ── 实例生命周期 ─────────────────────────────────────────────

BambuLanClient::BambuLanClient(QObject *parent)
    : QObject(parent)
    , m_ssdp(new SsdpDiscovery(this))
    , m_mqtt(new MqttClient(this))
    , m_ftp(new FtpUploader(this))
{
    // SSDP → 只放行 Bambu 设备（本类是 LAN-Only Bambu 客户端）
    connect(m_ssdp, &SsdpDiscovery::deviceFound, this,
            [this](const QVariantMap &device) {
                if (!device.value(QLatin1String("isBambu")).toBool())
                    return;
                DiscoveredDevice dev;
                dev.ip = device.value(QLatin1String("ip")).toString();
                dev.serial = device.value(QLatin1String("serial")).toString();
                dev.model = device.value(QLatin1String("model")).toString();
                dev.name = device.value(QLatin1String("name")).toString();
                dev.port = device.value(QLatin1String("port")).toInt();
                dev.isBambu = true;
                m_bambuDevices.append(dev);
                emit deviceFound(device);
            });
    connect(m_ssdp, &SsdpDiscovery::discoveryFinished, this,
            [this](int) {
                m_scanning = false;
                emit discoveryFinished(m_bambuDevices.size());
            });
    connect(m_ssdp, &SsdpDiscovery::errorOccurred, this, &BambuLanClient::errorOccurred);

    // MQTT → 连接建立即订阅 report 并请求全量推送；状态变化转发
    connect(m_mqtt, &MqttClient::stateChanged, this,
            [this](MqttClient::ConnectionState state) {
                if (state == MqttClient::Connected)
                {
                    m_mqtt->subscribe(reportTopic(m_serial));
                    requestPushAll();
                }
                emit connectionStateChanged(static_cast<int>(state));
            });
    connect(m_mqtt, &MqttClient::messageReceived, this, &BambuLanClient::onMqttMessage);
    connect(m_mqtt, &MqttClient::errorOccurred, this, &BambuLanClient::errorOccurred);

    // FTPS → 进度/结果逐字转发（诚实转发，不美化）
    connect(m_ftp, &FtpUploader::uploadProgress, this, &BambuLanClient::uploadProgress);
    connect(m_ftp, &FtpUploader::uploadStarted, this, &BambuLanClient::uploadStarted);
    connect(m_ftp, &FtpUploader::uploadFinished, this, &BambuLanClient::onUploadFinished);
}

BambuLanClient::~BambuLanClient() = default;

// ── 发现 ─────────────────────────────────────────────────────

void BambuLanClient::startDiscovery(int timeoutMs)
{
    m_bambuDevices.clear();
    m_scanning = true;
    m_ssdp->startDiscovery(timeoutMs);
}

void BambuLanClient::stopDiscovery()
{
    m_scanning = false;
    m_ssdp->stopDiscovery();
}

QVariantMap BambuLanClient::bambuDeviceAt(int index) const
{
    QVariantMap vm;
    if (index < 0 || index >= m_bambuDevices.size())
        return vm;
    const DiscoveredDevice &dev = m_bambuDevices.at(index);
    vm.insert(QLatin1String("ip"), dev.ip);
    vm.insert(QLatin1String("serial"), dev.serial);
    vm.insert(QLatin1String("model"), dev.model);
    vm.insert(QLatin1String("name"), dev.name);
    vm.insert(QLatin1String("port"), dev.port);
    vm.insert(QLatin1String("isBambu"), dev.isBambu);
    return vm;
}

// ── 连接 ─────────────────────────────────────────────────────

void BambuLanClient::connectToDevice(const QString &host, const QString &serial,
                                     const QString &accessCode, int port)
{
    if (host.isEmpty() || serial.isEmpty())
    {
        emit errorOccurred(tr("Bambu LAN connect: host and serial must not be empty"));
        return;
    }
    if (accessCode.size() != 8)
    {
        // 契约：8 位 LAN 访问码。诚实拒绝，不猜测。
        emit errorOccurred(tr("Bambu LAN connect: access code must be 8 characters"));
        return;
    }

    cancelUpload();
    m_host = host;
    m_serial = serial;
    m_accessCode = accessCode;
    m_port = port;
    m_telemetry = {}; // 新设备新帧
    // MqttClient 语义：username 固定 "bblp"，password = accessCode，
    // 端口 != 1883 → ssl://（自签名 LAN TLS 直连）。
    m_mqtt->connectToHost(host, port, accessCode);
}

void BambuLanClient::disconnectFromDevice()
{
    cancelUpload();
    m_mqtt->disconnectFromHost();
    m_host.clear();
    m_serial.clear();
    m_accessCode.clear();
    m_telemetry = {}; // 无连接无数据（诚实语义）
}

bool BambuLanClient::isConnectedToPrinter() const
{
    return m_mqtt && m_mqtt->isConnected() && !m_serial.isEmpty();
}

void BambuLanClient::onMqttMessage(const QString &topic, const QString &payload)
{
    if (m_serial.isEmpty() || topic != reportTopic(m_serial))
        return;
    m_telemetry = parseReport(payload.toUtf8(), m_telemetry);
    emit telemetryUpdated(telemetryToVariantMap(m_telemetry));
    emit hmsErrorsChanged(hmsToVariantList(m_telemetry.hms));
}

// ── 打印控制 ─────────────────────────────────────────────────

bool BambuLanClient::publishRequestPayload(const QByteArray &payload)
{
    if (!isConnectedToPrinter())
    {
        emit errorOccurred(tr("Bambu LAN command skipped: not connected"));
        return false;
    }
    return m_mqtt->publish(requestTopic(m_serial), QString::fromUtf8(payload));
}

bool BambuLanClient::requestPushAll()
{
    return publishRequestPayload(buildPushAllPayload());
}

bool BambuLanClient::pausePrint()
{
    return publishRequestPayload(buildPausePayload(nextSequenceId()));
}

bool BambuLanClient::resumePrint()
{
    return publishRequestPayload(buildResumePayload(nextSequenceId()));
}

bool BambuLanClient::stopPrint()
{
    return publishRequestPayload(buildStopPayload(nextSequenceId()));
}

bool BambuLanClient::startProjectFile(const BambuProjectFileOptions &options)
{
    if (options.url.isEmpty())
    {
        emit errorOccurred(tr("project_file start requires a device-side url"));
        return false;
    }
    return publishRequestPayload(buildProjectFilePayload(nextSequenceId(), options));
}

bool BambuLanClient::startProjectFileMap(const QVariantMap &options)
{
    BambuProjectFileOptions parsed;
    if (options.contains(QLatin1String("param")))
        parsed.param = options.value(QLatin1String("param")).toString();
    if (options.contains(QLatin1String("url")))
        parsed.url = options.value(QLatin1String("url")).toString();
    if (options.contains(QLatin1String("subtaskName")))
        parsed.subtaskName = options.value(QLatin1String("subtaskName")).toString();
    parsed.bedLeveling =
        options.value(QLatin1String("bedLeveling"), parsed.bedLeveling).toBool();
    parsed.flowCali = options.value(QLatin1String("flowCali"), parsed.flowCali).toBool();
    parsed.timelapse = options.value(QLatin1String("timelapse"), parsed.timelapse).toBool();
    parsed.useAms = options.value(QLatin1String("useAms"), parsed.useAms).toBool();
    return startProjectFile(parsed);
}

bool BambuLanClient::setChamberLight(bool on)
{
    return publishRequestPayload(buildChamberLightPayload(nextSequenceId(), on));
}

bool BambuLanClient::setPrintSpeedLevel(int level)
{
    if (level < 1 || level > 4)
    {
        emit errorOccurred(tr("print_speed level must be 1..4"));
        return false;
    }
    return publishRequestPayload(buildPrintSpeedPayload(nextSequenceId(), level));
}

// ── 上传 ─────────────────────────────────────────────────────

bool BambuLanClient::uploadGcode(const QString &host, const QString &accessCode,
                                 const QString &localPath, const QString &remotePath)
{
    if (!m_ftp || m_ftp->isUploading())
    {
        emit errorOccurred(tr("FTP upload already in flight"));
        return false;
    }
    const QString remote = remotePath.isEmpty()
        ? QStringLiteral("/cache/") + QFileInfo(localPath).fileName()
        : remotePath;
    // FtpUploader 内部用户名固定 bblp，隐式 FTPS 990
    return m_ftp->uploadFile(host, 990, accessCode, localPath, remote);
}

bool BambuLanClient::printLocalFile(const QString &localPath, const QString &subtaskName,
                                    bool bedLeveling, bool flowCali,
                                    bool timelapse, bool useAms)
{
    if (m_host.isEmpty())
    {
        emit errorOccurred(tr("printLocalFile: connect to a device first"));
        return false;
    }
    if (!m_ftp || m_ftp->isUploading())
    {
        emit errorOccurred(tr("FTP upload already in flight"));
        return false;
    }

    const QString fileName = QFileInfo(localPath).fileName();
    BambuProjectFileOptions options;
    options.param = QStringLiteral("Metadata/plate_1.gcode");
    options.subtaskName = subtaskName.isEmpty() ? QFileInfo(localPath).completeBaseName()
                                                : subtaskName;
    options.url = QStringLiteral("ftp:///cache/") + fileName;
    options.bedLeveling = bedLeveling;
    options.flowCali = flowCali;
    options.timelapse = timelapse;
    options.useAms = useAms;

    m_pendingProject = options;
    m_printStartPending = true;
    const bool started = m_ftp->uploadFile(m_host, 990, m_accessCode, localPath,
                                           QStringLiteral("/cache/") + fileName);
    if (!started)
        m_printStartPending = false;
    return started;
}

void BambuLanClient::onUploadFinished(bool success, const QString &error)
{
    // Finish the original request before a listener can initiate a new job.
    const bool startPending = m_printStartPending;
    m_printStartPending = false;
    if (success && startPending && !startProjectFile(m_pendingProject)) {
        emit uploadFinished(false, tr("无法通过 MQTT 发送启动命令"));
        return;
    }
    emit uploadFinished(success, error);
}

void BambuLanClient::cancelUpload()
{
    m_printStartPending = false;
    if (m_ftp)
        m_ftp->cancel();
}

} // namespace owzx
