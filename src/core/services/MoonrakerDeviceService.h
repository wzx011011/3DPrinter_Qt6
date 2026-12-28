#pragma once

#include "DeviceServiceMock.h"
#include "LanDeviceProbe.h"
#include "LanErrorCodes.h"
#include "MdnsDiscovery.h"

#include <QJsonObject>
#include <QList>
#include <QPointer>
#include <QTimer>
#include <QWebSocket>

class QNetworkAccessManager;

namespace owzx { class BambuLanClient; }

/// MoonrakerDeviceService (feature/lan-printers, L2).
///
/// LAN-printer IDeviceDataPlane implementation — Qt port of the official
/// open-source CrealityPrint LAN stack (AGPL-3.0):
/// - 发现：MdnsDiscovery（`_creality<类型码><Moonraker端口>`）+ LanDeviceProbe
///   （/info，HTTPS 优先回退 HTTP）
/// - 状态：4408 固件机型 `ws://IP:9999` 推送（JSON method/set|get）；
///   Moonraker 机型 HTTP 轮询 `/printer/objects/query`（3s）
/// - 上传：4408 `POST http://IP:80/upload/<name>`（body 含 OK）；Moonraker
///   `POST http://IP:7125/server/files/upload`（form 字段 file）
/// - 启动：Moonraker `POST /printer/print/start?filename=`；4408 ws
///   `{"method":"set","params":{"opGcodeFile":"printprt:<path>"}}`
/// - 控制：`{pause:1|0}` / `{stop:1}`（4408）；`/printer/print/pause|resume|cancel`
/// - Bambu LAN-Only（多品牌第三族）：SSDP（urn:bambu）发现 + BambuLanClient
///   （MQTTS 8883 遥测/控制、FTPS 990 上传启动；凭据 = 8 位 LAN access code，
///   未录入前诚实离线）
///
/// 诚实语义（审计纪律）：LAN 后端无种子演示设备；未连接时控制命令无副作用；
/// sendPrintViaFtp 名字保留（接口兼容）但实现是 Moonraker/4408 HTTP 上传，
/// 失败必发 sendPrintFailed。
///
/// 范围：仅局域网。不实现创想云设备通道（云 MQTT/绑定/任务）——相关接口
/// 方法返回诚实空值。
class MoonrakerDeviceService final : public IDeviceDataPlane
{
  Q_OBJECT
  Q_PROPERTY(int deviceCount READ deviceCount NOTIFY devicesChanged)
  Q_PROPERTY(int filteredDeviceCount READ filteredDeviceCount NOTIFY devicesChanged)
  Q_PROPERTY(QString deviceListJson READ deviceListJson NOTIFY devicesChanged)
  Q_PROPERTY(bool scanning READ scanning NOTIFY devicesChanged)
  Q_PROPERTY(QString selectedDeviceName READ selectedDeviceName NOTIFY selectedDeviceChanged)
  Q_PROPERTY(QString selectedDeviceModel READ selectedDeviceModel NOTIFY selectedDeviceChanged)
  Q_PROPERTY(QString selectedDeviceSerial READ selectedDeviceSerial NOTIFY selectedDeviceChanged)
  Q_PROPERTY(bool selectedDeviceOnline READ selectedDeviceOnline NOTIFY selectedDeviceChanged)
  Q_PROPERTY(QString selectedDeviceStatus READ selectedDeviceStatus NOTIFY selectedDeviceChanged)
  Q_PROPERTY(int selectedDeviceProgress READ selectedDeviceProgress NOTIFY selectedDeviceChanged)
  Q_PROPERTY(QString selectedDeviceTaskName READ selectedDeviceTaskName NOTIFY selectedDeviceChanged)
  Q_PROPERTY(QString selectedDeviceIp READ selectedDeviceIp NOTIFY selectedDeviceChanged)
  Q_PROPERTY(int selectedDeviceTemperature READ selectedDeviceTemperature NOTIFY selectedDeviceChanged)
  Q_PROPERTY(int selectedDeviceBedTemperature READ selectedDeviceBedTemperature NOTIFY selectedDeviceChanged)
  Q_PROPERTY(int selectedDeviceNozzleTargetTemp READ selectedDeviceNozzleTargetTemp NOTIFY selectedDeviceChanged)
  Q_PROPERTY(int selectedDeviceBedTargetTemp READ selectedDeviceBedTargetTemp NOTIFY selectedDeviceChanged)
  Q_PROPERTY(int selectedDeviceTotalLayerNum READ selectedDeviceTotalLayerNum NOTIFY selectedDeviceChanged)
  Q_PROPERTY(int selectedDeviceCurrentLayerNum READ selectedDeviceCurrentLayerNum NOTIFY selectedDeviceChanged)
  Q_PROPERTY(int selectedDeviceRemainingTime READ selectedDeviceRemainingTime NOTIFY selectedDeviceChanged)
  Q_PROPERTY(bool mqttConnected READ isMqttConnected NOTIFY selectedDeviceChanged)
  /// 收尾#1：设备错误文案（ws err.errcode → LanErrorCodes；空=无错误）。
  Q_PROPERTY(QString selectedDeviceErrorText READ selectedDeviceErrorText NOTIFY selectedDeviceChanged)
  Q_PROPERTY(QString searchText READ searchText WRITE setSearchText NOTIFY devicesChanged)

public:
  explicit MoonrakerDeviceService(QObject *parent = nullptr);
  ~MoonrakerDeviceService() override;

  // ── IDeviceDataPlane：设备清单 ──
  int deviceCount() const override;
  QVariantMap deviceAt(int filteredIndex) const override;
  Q_INVOKABLE void selectDevice(int filteredIndex) override;
  Q_INVOKABLE bool addManualDevice(const QString &name, const QString &ip,
                                   const QString &accessCode,
                                   int port = 8883) override;
  QString lastAddDeviceError() const override { return lastAddDeviceError_; }
  Q_INVOKABLE bool isDemoDevice(int) const override { return false; }
  QString deviceListJson() const override;
  int filteredDeviceCount() const override;
  QString searchText() const override;
  void setSearchText(const QString &text) override;
  int selectedDeviceIndex() const override { return selectedIndex_; }
  int selectedFilteredIndex() const override;
  bool managesDeviceConnection() const override { return true; }
  bool selectedDeviceRequiresAccessCode() const override;

  // ── 生命周期（发现/持久化/连接）──
  Q_INVOKABLE void scanDevices() override;
  Q_INVOKABLE void refresh() override;
  Q_INVOKABLE void connectDevice(int filteredIndex) override;
  Q_INVOKABLE void disconnectDevice(int filteredIndex) override;
  bool scanning() const { return scanning_; }

  // ── IDeviceDataPlane：凭据（仅 Bambu 设备携带 LAN 访问码，其余诚实空）──
  QString selectedDeviceAccessCode() const override;
  int selectedDeviceMqttPort() const override;
  void setSelectedDeviceAccessCode(const QString &accessCode, int port = 8883) override;

  // ── IDeviceDataPlane：任务发送（Moonraker/4408 HTTP 上传 + 启动）──
  Q_INVOKABLE bool sendPrintViaFtp(int filteredIndex,
                                   const QString &gcodePath) override;
  Q_INVOKABLE void cancelSendPrint() override;
  bool sendPrintInFlight() const override { return uploadInFlight_; }
  bool canCancelSendPrint() const override {
    return uploadReply_ || (bambuUploadInFlight_ && !bambuCancelRequested_);
  }
  Q_INVOKABLE void startPrint(int filteredIndex,
                              const QString &gcodePath) override;

  // ── IDeviceDataPlane：遥测 ──
  bool selectedDeviceOnline() const override;
  QString selectedDeviceStatus() const override;
  QString selectedDeviceIp() const override;
  bool isMqttConnected() const override;
  int selectedDeviceTemperature() const override;
  int selectedDeviceBedTemperature() const override;
  int selectedDeviceNozzleTargetTemp() const override;
  int selectedDeviceBedTargetTemp() const override;
  int selectedDeviceTotalLayerNum() const override;
  int selectedDeviceCurrentLayerNum() const override;
  int selectedDeviceRemainingTime() const override;
  bool applyMqttReportPayload(const QString &payload,
                              int deviceIndex = -1) override;

  // ── 扩展面覆盖（打印控制/便捷 getter）──
  void pausePrint(int) override;
  void resumePrint(int) override;
  void stopPrint(int) override;
  QString selectedDeviceName() const override;
  QString selectedDeviceModel() const override;
  QString selectedDeviceSerial() const override;
  int selectedDeviceProgress() const override;
  QString selectedDeviceTaskName() const override;
  /// 多品牌：选中设备的 Moonraker 自动发现摄像头 URL（空 = 未发现）。
  QString selectedDeviceCameraUrl() const override;
  QString selectedDeviceErrorText() const override;

  /// Test/dev hook: override the ws/HTTP ports for loopback stubs (production
  /// derives them from mDNS//info).
  void setPortsOverride(int wsPort, int httpPort)
  {
    portsOverrideWs_ = wsPort;
    portsOverrideHttp_ = httpPort;
  }
  /// Test hook: /info 探测跳过 HTTPS 尝试（测试二进制的 OpenSSL 符号冲突）。
  void setProbeHttpsDisabled(bool disabled) { probeHttpsDisabled_ = disabled; }
  /// Test hook：直接把设备标为 Moonraker（生产路径是 mDNS typeCode "00"
  /// 合并，见 pendingMdns_）。
  void markDeviceMoonraker(int filteredIndex, int moonrakerPort);
  /// 收尾#2：发送时"打印前校准"（官方 enableSelfTest，SelectMachine 同名
  /// 选项）。默认 false；PrintDialog 的选项面经 MonitorViewModel 传入。
  void setEnableSelfTest(bool enabled) override { enableSelfTest_ = enabled; }
  bool enableSelfTest() const { return enableSelfTest_; }
  /// 收尾#4：设备文件列表（ws pFileList / Moonraker /server/files/list）。
  Q_INVOKABLE void requestDeviceFiles() override;
  /// 收尾#4：启动打印设备上的文件（ws printprt / Moonraker print/start）。
  Q_INVOKABLE void printDeviceFile(const QString &fileName) override;
  /// 收尾#4：删除设备上的文件（ws delFile / Moonraker file/delete）。
  Q_INVOKABLE void deleteDeviceFile(const QString &fileName) override;
  /// 收尾#5：打印速度四档（官方 speedMode 0=极速 1=标准 2=平稳 3=静音，
  /// 4408 ws 语义；Moonraker 无此语义为诚实 no-op）。
  Q_INVOKABLE void setPrintSpeedMode(int mode) override;
  /// 收尾#5：舱灯（ws lightSw；接口默认 no-op 的真实现）。
  void setChamberLight(bool on) override;
  /// 收尾#5：喷嘴目标温度（ws setNozzleTemp）。
  Q_INVOKABLE void setNozzleTemp(int celsius) override;
  /// 收尾#7：设备管理（重命名持久化 / 移除并清理状态通道）。
  void renameDevice(int filteredIndex, const QString &newName) override;
  void removeDevice(int filteredIndex) override;
  /// 收尾#8：轴移动（ws setPosition "X100"）与归零（gcodeCmd G28）、
  /// 模型风扇百分比（modelFanPct）。
  void moveAxis(const QString &axis, int offsetMm) override;
  void homeAllAxes() override;
  void setFanSpeed(int percent) override;

signals:
  void scanningChanged();

private:
  struct Device
  {
    QString name;       // 默认 = model，可改名
    QString model;
    QString ip;
    QString mac;
    int httpPort = 80;  // 上传/REST
    bool secure = false;
    int wssPort = 0;    // 4408 加密 ws
    bool isMoonraker = false;
    int moonrakerPort = 0;
    bool oldPrinter = false;
    bool online = false;
    QString status = QStringLiteral("offline");
    int nozzleTemp = 0, nozzleTarget = 0;
    int bedTemp = 0, bedTarget = 0;
    int progress = 0, currentLayer = 0, totalLayer = 0;
    int remainingMin = 0;
    QString taskName;
    int errorCode = 0; // ws err.errcode（0=无错误）
    /// 多品牌：Moonraker /server/webcams/list 自动发现的绝对流 URL
    /// （空 = 未发现 / 非 Moonraker 设备）。
    QString cameraUrl;
    /// Bambu LAN-Only（BambuLanClient 链路）：SSDP 发现或带 access code 的
    /// 手动添加置位；凭据持久化在 Devices/Lan JSON（旧记录缺键 = false/
    /// ""/8883，向后兼容）。
    bool isBambu = false;
    QString accessCode;  ///< LAN 访问码（MQTTS/FTPS 共用，username=bblp）
    int mqttPort = 8883;
    QString serial;      ///< SSDP 发现的序列号（MQTT topic 构成，手动添加先为空）
    // Transient ownership. Removing a row or disconnecting invalidates its requests.
    QPointer<QNetworkReply> probeReply, statusReply, webcamReply;
    bool disconnected = false;
    qint64 lastProbeMs = 0; ///< 最近一次 /server/info 探测时间戳（节流重试）
  };

  // ── 发现 ──
  void startScan();
  void onMdnsDeviceFound(const QVariantMap &device);
  void probeAndAdd(const QString &ip, const QString &nameHint);
  /// 多品牌：Moonraker 回退探测 —— GET /server/info，200 且 result 含
  /// klippy_state / moonraker_version 时确认设备为 Moonraker：置
  /// isMoonraker/online、补机型、持久化，并立即拉一轮状态 + 摄像头发现。
  /// realIndex < 0 时为独立探测 ip:port（mDNS 记录但 /info 失败的发现
  /// 路径——确认存活后才入表）。
  void probeMoonrakerDevice(int realIndex, const QString &nameHint = {},
                            const QString &ip = {}, int moonrakerPort = 0);
  /// 多品牌：GET /server/webcams/list，取首个 enabled != false 且
  /// stream_url 非空的摄像头，相对地址对 moonrakerBase 解析成绝对 URL。
  void discoverMoonrakerWebcam(int realIndex);

  // ── Bambu LAN-Only（BambuLanClient 桥接）──
  /// 惰性创建（构造不碰 TLS/paho——ws_ 同款测试二进制纪律）并接好信号桥。
  owzx::BambuLanClient *ensureBambuClient();
  /// SSDP 发现的 Bambu 设备入表/合并（isBambu 元数据补全，不覆盖用户名与凭据）。
  void onBambuDeviceFound(const QVariantMap &device);
  /// MqttClient 状态转发 → 选中 Bambu 设备 online/status 诚实翻转。
  void onBambuConnectionStateChanged(int state);
  /// report 遥测快照 → 选中 Bambu 设备遥测字段（progress/温度/层/任务名）。
  void onBambuTelemetry(const QVariantMap &telemetry);
  /// sendPrintViaFtp Bambu 分支：FTPS 上传终态 → 发送状态机
  /// （sendPrintSucceeded/Failed/Cancelled，取消单独识别）。
  void onBambuUploadFinished(bool success, const QString &error);
  /// telemetryToVariantMap 快照 → Device 遥测字段（live 信号与
  /// applyMqttReportPayload 测试驱动共用）。
  static void applyBambuTelemetryMap(Device &dev, const QVariantMap &telemetry);

  // Status channel
  void ensureWebSocket();
  void openStatusChannel();
  void closeStatusChannel();
  void onWsTextMessage(const QString &message);
  void pollMoonrakerStatus();
  void pollMoonrakerStatusForDevice(int realIndex);
  void applyStatusFields(Device &dev, const QJsonObject &params);
  bool wsSet(const QJsonObject &params);

  // Upload / start
  bool uploadAndStart(int filteredIndex, const QString &gcodePath);

  // Device records
  int matchingIndexByIp(const QString &ip) const;
  int resolveTargetRealIndex(int filteredIndex) const;
  Device *selected();
  const Device *selected() const;
  Device *findBambuTarget();
  static QVariantMap displayData(const Device &dev);
  bool matchesFilter(const Device &dev) const;
  int filteredToReal(int filteredIndex) const;
  void loadPersisted();
  void persist() const;
  void touch();
  QString moonrakerBase(const Device &dev) const;

  MdnsDiscovery *mdns_ = nullptr;
  QNetworkAccessManager *manager_ = nullptr;
  QWebSocket *ws_ = nullptr;          // 4408 状态通道（选中设备）
  QTimer *moonrakerPoller_ = nullptr; // Moonraker 轮询（选中设备）
  QList<Device> devices_;
  QStringList seenInstances_;
  int selectedIndex_ = -1;
  QString searchText_;
  QString lastAddDeviceError_;
  bool scanning_ = false;
  bool uploadInFlight_ = false;
  int portsOverrideWs_ = 0;
  int portsOverrideHttp_ = 0;
  bool probeHttpsDisabled_ = false;
  bool enableSelfTest_ = false;
  QPointer<QNetworkReply> filesReply_;
  QString uploadTargetIp_;
  QNetworkReply *uploadReply_ = nullptr; // 收尾#3：取消句柄
  /// mDNS 先行信息（ip → {isMoonraker, moonrakerPort}）：探测完成时合并
  /// （mDNS 服务名编码了 Moonraker 标记与端口，/info 不含）。
  QHash<QString, QVariantMap> pendingMdns_;
  /// Bambu LAN-Only 通道（惰性创建，见 ensureBambuClient）。
  owzx::BambuLanClient *bambuClient_ = nullptr;
  QString bambuConnectedIp_;
  QString bambuConnectedSerial_;
  bool bambuUploadInFlight_ = false;
  bool bambuCancelRequested_ = false;
};
