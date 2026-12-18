#pragma once

#include "FtpUploader.h"
#include "MqttClient.h"
#include "SsdpDiscovery.h"

#include <QList>
#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

// Bambu LAN-Only 开放协议客户端（Worker AL）。
//
// 纪律：零闭源 bambu_networking 插件、零云登录——仅局域网开发者模式。
// 全部复用仓内既有积木：
// - 发现:   owzx::SsdpDiscovery（ST: urn:bambu:device:3dprinter:1，
//            提取 ip/serial/model/name）
// - 遥测/控制: owzx::MqttClient（MQTTS 8883 自签名 LAN TLS；凭据 username
//            "bblp" + 8 位 LAN accessCode；订阅 device/<serial>/report，
//            发布 device/<serial>/request）
// - 上传:   owzx::FtpUploader（隐式 FTPS 990，bblp + accessCode）
//
// 诚实语义（审计纪律）：
// - parseReport / build*Payload / topic 拼接全部是静态纯函数，可离线单测
//   （对齐 MqttClient::buildBrokerUri / FtpUploader::buildFtpUrl 先例）。
// - HMS 错误只携带线上原样 code/attr，不虚构任何未知文案。
// - 未连接时所有控制命令/启动打印诚实拒绝（返回 false + errorOccurred），无副作用。
// - 上传进度/结果信号逐字转发 FtpUploader，不美化。

namespace owzx {

/// 单条 HMS 错误码（线上原样，不做解释性翻译）。
struct BambuHmsError
{
    QString codeHex;      ///< 线上原样 code（如 "HMS_0300_0100_0002" / 纯 hex / 数值派生 hex）
    quint64 code = 0;     ///< 可解析时的数值 code（16 进制分组拼接）
    bool numeric = false; ///< code 是否成功解析为数值
    QString attr;         ///< 线上原样 attr（可空）
};

/// device/<serial>/report 顶层 "print" 对象的结构化遥测。
/// 字段语义 = Bambu 开放协议线上字段直译，不做单位换算/四舍五入以外的加工。
struct BambuLanTelemetry
{
    /// gcode_state 归一化枚举（线上值：IDLE/RUNNING/PAUSE/FINISH/FAILED/PREPARE）。
    enum class PrintState
    {
        Unknown,
        Idle,
        Prepare,
        Running,
        Paused,
        Finished,
        Failed
    };

    PrintState state = PrintState::Unknown;
    QString gcodeState;          ///< 原样 gcode_state（"" = 尚未上报）

    double mcPercent = 0.0;      ///< mc_percent，0–100
    int mcRemainingTimeMin = 0;  ///< mc_remaining_time，分钟
    int layerNum = 0;            ///< layer_num
    int totalLayerNum = 0;       ///< total_layer_num

    double nozzleTemper = 0.0;
    double nozzleTargetTemper = 0.0;
    double bedTemper = 0.0;
    double bedTargetTemper = 0.0;
    double chamberTemper = 0.0;

    QString subtaskName;         ///< subtask_name（当前任务名）
    QString gcodeFile;           ///< gcode_file（当前文件路径）

    QList<BambuHmsError> hms;
};

/// project_file 启动打印参数（字段名对齐线上 payload 键的驼峰映射）。
struct BambuProjectFileOptions
{
    QString param = QStringLiteral("Metadata/plate_1.gcode");
    QString url;          ///< "ftp:///cache/xxx.gcode"（FTPS 上传完成后的设备侧路径）
    QString subtaskName;  ///< 任务名（打印机任务列表显示用）
    bool bedLeveling = true;
    bool flowCali = true;
    bool timelapse = false;
    bool useAms = false;
};

class BambuLanClient : public QObject
{
    Q_OBJECT
    /// MQTT 连接状态（MqttClient::ConnectionState 数值）。
    Q_PROPERTY(bool connected READ isConnectedToPrinter NOTIFY connectionStateChanged)
    Q_PROPERTY(QString connectedSerial READ connectedSerial NOTIFY connectionStateChanged)
    Q_PROPERTY(bool scanning READ isScanning NOTIFY discoveryFinished)
    Q_PROPERTY(bool uploading READ isUploading NOTIFY uploadFinished)

public:
    explicit BambuLanClient(QObject *parent = nullptr);
    ~BambuLanClient() override;

    // ── 协议纯函数面（单测入口，无网络副作用）──
    /// 订阅 topic：device/<serial>/report
    static QString reportTopic(const QString &serial);
    /// 发布 topic：device/<serial>/request
    static QString requestTopic(const QString &serial);
    /// gcode_state 字符串 → 枚举（未知值诚实归 Unknown，不猜）。
    static BambuLanTelemetry::PrintState parsePrintState(const QString &gcodeState);
    /// 解析 device/<serial>/report 帧。delta 语义：JSON 中缺席的字段保留
    /// previous 的值；JSON 解析失败时原样返回 previous（坏包不污染）。
    /// 顶层无 "print" 包裹的裸对象也接受（容错）。
    static BambuLanTelemetry parseReport(const QByteArray &json,
                                         const BambuLanTelemetry &previous = {});
    /// 遥测 → QVariantMap 快照（QML/信号友好；hms 为 {codeHex,code,attr,numeric} 列表）。
    static QVariantMap telemetryToVariantMap(const BambuLanTelemetry &telemetry);

    /// {"pushing":{"sequence_id":"0","command":"pushall"}}（契约固定形态，
    /// 连接建立后主动请求一次全量状态推送）。
    static QByteArray buildPushAllPayload();
    static QByteArray buildPausePayload(quint64 sequenceId);
    static QByteArray buildResumePayload(quint64 sequenceId);
    static QByteArray buildStopPayload(quint64 sequenceId);
    /// {"print":{"sequence_id":"…","command":"project_file","param":…,
    /// "subtask_name":…,"url":"ftp:///…","bed_leveling":…,"flow_cali":…,
    /// "timelapse":…,"use_ams":…}}（布尔为 JSON 布尔）。
    static QByteArray buildProjectFilePayload(quint64 sequenceId,
                                              const BambuProjectFileOptions &options);
    /// {"system":{"sequence_id":"…","command":"ledctrl","led_node":"chamber_light",
    /// "led_mode":"on"|"off"}}。
    static QByteArray buildChamberLightPayload(quint64 sequenceId, bool on);
    /// {"print":{"sequence_id":"…","command":"print_speed","param":"1".."4"}}
    /// （线上 param 为字符串档位；1–4 之外的档位诚实拒绝 → 空字节串）。
    static QByteArray buildPrintSpeedPayload(quint64 sequenceId, int level);

    // ── 发现（SSDP，Bambu-only 过滤）──
    Q_INVOKABLE void startDiscovery(int timeoutMs = 5000);
    Q_INVOKABLE void stopDiscovery();
    bool isScanning() const { return m_scanning; }
    Q_INVOKABLE int bambuDeviceCount() const { return m_bambuDevices.size(); }
    Q_INVOKABLE QVariantMap bambuDeviceAt(int index) const;
    const QList<DiscoveredDevice> &bambuDevices() const { return m_bambuDevices; }

    // ── 连接（MQTTS 8883 自签名 LAN TLS）──
    /// accessCode = 打印机屏幕 LAN Only 页面的 8 位访问码（诚实校验长度）；
    /// port 默认 8883（TLS，对齐上游 LAN 链 m_local_use_ssl{true}）。
    /// 连接成功后自动订阅 report topic 并请求一次 pushall。
    Q_INVOKABLE void connectToDevice(const QString &host, const QString &serial,
                                     const QString &accessCode, int port = 8883);
    Q_INVOKABLE void disconnectFromDevice();
    bool isConnectedToPrinter() const;
    QString connectedSerial() const { return m_serial; }
    BambuLanTelemetry lastTelemetry() const { return m_telemetry; }

    // ── 打印控制（未连接时全部诚实拒绝，无副作用）──
    Q_INVOKABLE bool requestPushAll();
    Q_INVOKABLE bool pausePrint();
    Q_INVOKABLE bool resumePrint();
    Q_INVOKABLE bool stopPrint();
    /// C++ 面：结构化参数启动设备侧文件打印（url 必填）。
    bool startProjectFile(const BambuProjectFileOptions &options);
    /// QML/脚本面：键 = BambuProjectFileOptions 字段名（url/param/subtaskName/
    /// bedLeveling/flowCali/timelapse/useAms）。
    Q_INVOKABLE bool startProjectFileMap(const QVariantMap &options);
    Q_INVOKABLE bool setChamberLight(bool on);
    Q_INVOKABLE bool setPrintSpeedLevel(int level);

    // ── 上传（FTPS 990，委托 FtpUploader）──
    /// 直接上传（host/accessCode 显式给出；remotePath 缺省 /cache/<文件名>，
    /// 公开 LAN 约定的设备侧缓存路径）。
    Q_INVOKABLE bool uploadGcode(const QString &host, const QString &accessCode,
                                 const QString &localPath, const QString &remotePath = QString());
    /// 便捷链：先 FTPS 上传到 /cache/<basename>（用 connectToDevice 的凭据），
    /// 上传成功后自动发布 project_file（url = "ftp:///cache/<basename>"）。
    /// MQTT 未连接时上传照跑，但启动阶段诚实报错。
    Q_INVOKABLE bool printLocalFile(const QString &localPath, const QString &subtaskName,
                                    bool bedLeveling = true, bool flowCali = true,
                                    bool timelapse = false, bool useAms = false);
    Q_INVOKABLE void cancelUpload();
    bool isUploading() const { return m_ftp && m_ftp->isUploading(); }

signals:
    /// 仅 Bambu 设备（isBambu 过滤后）
    void deviceFound(const QVariantMap &device);
    void discoveryFinished(int bambuCount);
    /// MqttClient::ConnectionState 数值转发
    void connectionStateChanged(int state);
    /// 每帧全量遥测快照（telemetryToVariantMap）
    void telemetryUpdated(const QVariantMap &telemetry);
    /// 最新 hms 错误码列表（诚实 code，无虚构文案）
    void hmsErrorsChanged(const QVariantList &codes);
    /// FtpUploader 逐字转发
    void uploadStarted();
    void uploadProgress(int percent);
    void uploadFinished(bool success, const QString &error);
    void errorOccurred(const QString &message);

private:
    bool publishRequestPayload(const QByteArray &payload);
    quint64 nextSequenceId() { return m_sequenceId++; }
    void onMqttMessage(const QString &topic, const QString &payload);
    void onUploadFinished(bool success, const QString &error);

    SsdpDiscovery *m_ssdp = nullptr;
    MqttClient *m_mqtt = nullptr;
    FtpUploader *m_ftp = nullptr;

    QString m_host;
    QString m_serial;
    QString m_accessCode;  ///< LAN 访问码（MQTT + FTPS 共用凭据，连接期存活）
    int m_port = 8883;
    quint64 m_sequenceId = 1;
    BambuLanTelemetry m_telemetry;
    QList<DiscoveredDevice> m_bambuDevices;
    bool m_scanning = false;
    /// printLocalFile 链式启动：上传成功后发布 m_pendingProject。
    bool m_printStartPending = false;
    BambuProjectFileOptions m_pendingProject;
};

} // namespace owzx
