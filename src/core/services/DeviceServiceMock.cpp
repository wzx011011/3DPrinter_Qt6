#include "DeviceServiceMock.h"
#include "MqttClient.h"
#include "FtpUploader.h"
#include <QFileInfo>


#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>
#include <algorithm>

DeviceServiceMock::DeviceServiceMock(QObject *parent)
    : IDeviceDataPlane(parent)
{
  buildMockDevices();
  rebuildFilteredIndices();

  // SelectMachineDialog send-job defaults (upstream PrintOption keys,
  // SelectMachine.cpp:565-614; ops_auto / ops_no_auto segment sets).
  printOptions_[QStringLiteral("timelapse")] = QStringLiteral("on");
  printOptions_[QStringLiteral("bed_leveling")] = QStringLiteral("auto");
  printOptions_[QStringLiteral("flow_cali")] = QStringLiteral("auto");
  printOptions_[QStringLiteral("nozzle_offset_cali")] = QStringLiteral("auto");
  printOptions_[QStringLiteral("pa_value")] = QStringLiteral("off");

  // Send-job simulation timer: ~2.5s upload, mirrors the upstream send worker
  // progress reported through BBLStatusBarPrint (SelectMachine.cpp:676-678).
  sendJobTimer_ = new QTimer(this);
  sendJobTimer_->setInterval(100);
  connect(sendJobTimer_, &QTimer::timeout, this, [this]() {
    sendJobProgress_ = qMin(100, sendJobProgress_ + 4);
    if (sendJobProgress_ >= 100) {
      sendJobTimer_->stop();
      sendJobState_ = 2; // finish ("Send complete")
      // The mock device starts printing the uploaded file once the send
      // finishes, keeping the monitor-page print simulation consistent.
      if (sendJobDeviceIndex_ >= 0)
        startPrint(sendJobDeviceIndex_, sendJobGcodePath_);
    }
    emit sendJobChanged();
  });

  // 打印进度模拟定时器（对齐上游 PrintJob 1s 刷新间隔）
  printSimTimer_ = new QTimer(this);
  printSimTimer_->setInterval(1000);
  connect(printSimTimer_, &QTimer::timeout, this, [this]() {
    bool anyActive = false;
    for (auto it = printJobs_.begin(); it != printJobs_.end(); ) {
      auto &job = it.value();
      if (!job.active) { ++it; continue; }
      if (job.paused) { anyActive = true; ++it; continue; }

      anyActive = true;
      auto &d = devices_[it.key()];
      job.progress = qMin(100, job.progress + 1);
      job.currentLayer = qMin(job.totalLayers, job.currentLayer + 1);
      job.timeLeft = qMax(0, job.timeLeft - 18); // ~18s per tick in mock

      // Advance stage
      if (job.progress < 5)
        job.stage = "heating";
      else if (job.progress < 10)
        job.stage = "mop_first_layer";
      else if (job.progress >= 98)
        job.stage = "cooling";
      else
        job.stage = "printing";

      d.progress = job.progress;
      d.status = job.progress >= 100 ? "complete" : "printing";
      // Fluctuate temperature slightly during printing
      d.temperature = 200 + (job.progress % 15);

      if (job.progress >= 100) {
        job.active = false;
  if (isMqttConnected()) publishPrintCommand("stop");
        d.taskName.clear();
      }
      ++it;
    }
    // Stop timer when no active jobs remain
    if (!anyActive)
      printSimTimer_->stop();

    emit devicesChanged();
    emit selectedDeviceChanged();
  });
}

void DeviceServiceMock::buildMockDevices()
{
  // Build devices with AMS slots (对齐上游 AMSScreen / AMSModel)
  // X1: 本批种子条目全部是演示数据（demo=true 默认）——编造的 192.168.1.x
  // IP 只用于 UI 演示，真发送链路拒绝把它们当 FTP/MQTT 目标 host。
  MockDevice k1Max;
  k1Max.name = "K1 Max";
  k1Max.model = "K1 Max";
  k1Max.sn = "CP01001A001";
  k1Max.status = "printing";
  k1Max.online = true;
  k1Max.progress = 64;
  k1Max.taskName = "Benchy_3dbenchy.gcode";
  k1Max.ip = "192.168.1.100";
  k1Max.temperature = 218;
  k1Max.signalStrength = 3;
  k1Max.amsSlots = {
    {"PLA",   "#FF5733", 850.0f, true},   // Active: orange PLA
    {"PETG",  "#FFFFFF", 720.0f, false},  // White PETG
    {"ABS",   "#1E90FF", 0.0f, false},    // Empty slot
    {"PLA",   "#228B22", 500.0f, false},  // Green PLA
  };

  MockDevice k1c;
  k1c.name = "K1C";
  k1c.model = "K1C";
  k1c.sn = "CP01002B002";
  k1c.status = "idle";
  k1c.online = true;
  k1c.progress = 0;
  k1c.taskName = "";
  k1c.ip = "192.168.1.101";
  k1c.temperature = 25;
  k1c.signalStrength = 3;
  k1c.amsSlots = {
    {"PLA",   "#00CED1", 1000.0f, true},  // Cyan PLA active
    {"TPU",   "#9370DB", 680.0f, false},  // Purple TPU
    {"",      "",        0.0f, false},    // Empty
    {"PLA+",  "#FFD700", 920.0f, false},  // Gold PLA+
  };

  MockDevice ender3v3;
  ender3v3.name = "Ender-3 V3";
  ender3v3.model = "Ender-3 V3 SE";
  ender3v3.sn = "CP01003C003";
  ender3v3.status = "offline";
  ender3v3.online = false;
  ender3v3.progress = 0;
  ender3v3.taskName = "";
  ender3v3.ip = "192.168.1.102";
  ender3v3.temperature = 22;
  ender3v3.signalStrength = 0;
  // No AMS for Ender-3

  MockDevice cr10se;
  cr10se.name = "CR-10 SE";
  cr10se.model = "CR-10 SE";
  cr10se.sn = "CP01004D004";
  cr10se.status = "printing";
  cr10se.online = true;
  cr10se.progress = 37;
  cr10se.taskName = "Calendar_Cat.gcode";
  cr10se.ip = "192.168.1.103";
  cr10se.temperature = 205;
  cr10se.signalStrength = 2;
  cr10se.amsSlots = {
    {"PLA",   "#FF1493", 780.0f, true},   // Deep pink PLA active
    {"PETG",  "#32CD32", 650.0f, false},  // Lime PETG
    {"",      "",        0.0f, false},    // Empty
    {"",      "",        0.0f, false},    // Empty
  };

  MockDevice k1;
  k1.name = "K1";
  k1.model = "K1";
  k1.sn = "CP01005E005";
  k1.status = "connecting";
  k1.online = false;
  k1.progress = 0;
  k1.taskName = "";
  k1.ip = "192.168.1.104";
  k1.temperature = 0;
  k1.signalStrength = 1;
  k1.amsSlots = {
    {"PLA",   "#8B4513", 420.0f, false},  // Brown PLA
    {"PLA",   "#4169E1", 890.0f, true},   // Royal blue PLA active
    {"PETG",  "#FF6347", 710.0f, false},  // Tomato PETG
    {"",      "",        0.0f, false},    // Empty
  };

  devices_ = {k1Max, k1c, ender3v3, cr10se, k1};

  // Mock HMS data (对齐上游 DeviceManager hms_list)
  hmsLists_[0] = {
    MockHmsItem(0, 1, 0, 3, 1401001, false, QStringLiteral("喷头温度偏高 - 建议检查散热风扇"), ""),
    MockHmsItem(0, 1, 0, 2, 1402001, false, QStringLiteral("热床温度传感器异常 - 请重新校准"), ""),
    MockHmsItem(1, 0, 0, 3, 1203001, true,  QStringLiteral("进料齿轮磨损 - 建议更换"), ""),
  };
  hmsLists_[1] = {};
  hmsLists_[3] = {
    MockHmsItem(0, 0, 0, 3, 1401001, false, QStringLiteral("打印头冷却风扇转速偏低"), ""),
    MockHmsItem(2, 0, 0, 4, 1501001, false, QStringLiteral("固件版本可更新 - 当前 v1.0.0"), ""),
  };
}

void DeviceServiceMock::rebuildFilteredIndices()
{
  filteredIndices_.clear();
  const QString filter = searchText_.trimmed().toLower();
  for (int i = 0; i < devices_.size(); ++i) {
    if (filter.isEmpty()
        || devices_[i].name.toLower().contains(filter)
        || devices_[i].model.toLower().contains(filter)
        || devices_[i].sn.toLower().contains(filter)
        || devices_[i].status.toLower().contains(filter))
    {
      filteredIndices_.append(i);
    }
  }
}

// ── Q_PROPERTY accessors ──────────────────────────────────────────

int DeviceServiceMock::deviceCount() const { return devices_.size(); }

QString DeviceServiceMock::deviceListJson() const
{
  QJsonArray arr;
  for (const auto &d : devices_) {
    QJsonObject obj;
    obj["name"]           = d.name;
    obj["model"]          = d.model;
    obj["sn"]             = d.sn;
    obj["status"]         = d.status;
    obj["online"]         = d.online;
    obj["progress"]       = d.progress;
    obj["taskName"]       = d.taskName;
    obj["ip"]             = d.ip;
    obj["temperature"]    = d.temperature;
    obj["signalStrength"] = d.signalStrength;
    obj["demo"]           = d.demo;   // X1 演示披露
    arr.append(obj);
  }
  return QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Compact));
}

bool DeviceServiceMock::isDemoDevice(int filteredIndex) const
{
  // X1: 演示数据披露 —— 种子假设备条目（编造的 192.168.1.x）返回 true。
  const int idx = filteredIndex >= 0 && filteredIndex < filteredIndices_.size()
                      ? filteredIndices_[filteredIndex] : -1;
  return idx >= 0 && idx < devices_.size() ? devices_[idx].demo : false;
}

int DeviceServiceMock::selectedDeviceIndex() const
{
  if (selectedDeviceIndex_ < 0 || selectedDeviceIndex_ >= filteredIndices_.size())
    return -1;
  return filteredIndices_[selectedDeviceIndex_];
}

QString DeviceServiceMock::selectedDeviceName() const
{
  const int idx = selectedDeviceIndex();
  return (idx >= 0 && idx < devices_.size()) ? devices_[idx].name : QString();
}

QString DeviceServiceMock::selectedDeviceModel() const
{
  const int idx = selectedDeviceIndex();
  return (idx >= 0 && idx < devices_.size()) ? devices_[idx].model : QString();
}

QString DeviceServiceMock::selectedDeviceSerial() const
{
  const int idx = selectedDeviceIndex();
  return (idx >= 0 && idx < devices_.size()) ? devices_[idx].sn : QString();
}

bool DeviceServiceMock::selectedDeviceOnline() const
{
  const int idx = selectedDeviceIndex();
  return (idx >= 0 && idx < devices_.size()) ? devices_[idx].online : false;
}

QString DeviceServiceMock::selectedDeviceStatus() const
{
  const int idx = selectedDeviceIndex();
  return (idx >= 0 && idx < devices_.size()) ? devices_[idx].status : QString();
}

int DeviceServiceMock::selectedDeviceProgress() const
{
  const int idx = selectedDeviceIndex();
  return (idx >= 0 && idx < devices_.size()) ? devices_[idx].progress : 0;
}

QString DeviceServiceMock::selectedDeviceTaskName() const
{
  const int idx = selectedDeviceIndex();
  return (idx >= 0 && idx < devices_.size()) ? devices_[idx].taskName : QString();
}

QString DeviceServiceMock::selectedDeviceIp() const
{
  const int idx = selectedDeviceIndex();
  return (idx >= 0 && idx < devices_.size()) ? devices_[idx].ip : QString();
}

int DeviceServiceMock::selectedDeviceTemperature() const
{
  const int idx = selectedDeviceIndex();
  return (idx >= 0 && idx < devices_.size()) ? devices_[idx].temperature : 0;
}


// v2.7 P2-A: new telemetry getters (filled by MQTT messageReceived)
int DeviceServiceMock::selectedDeviceBedTemperature() const
{
  const int idx = selectedDeviceIndex();
  return (idx >= 0 && idx < devices_.size()) ? devices_[idx].bedTemperature : 0;
}
int DeviceServiceMock::selectedDeviceNozzleTargetTemp() const
{
  const int idx = selectedDeviceIndex();
  return (idx >= 0 && idx < devices_.size()) ? devices_[idx].nozzleTargetTemp : 0;
}
int DeviceServiceMock::selectedDeviceBedTargetTemp() const
{
  const int idx = selectedDeviceIndex();
  return (idx >= 0 && idx < devices_.size()) ? devices_[idx].bedTargetTemp : 0;
}
int DeviceServiceMock::selectedDeviceTotalLayerNum() const
{
  const int idx = selectedDeviceIndex();
  return (idx >= 0 && idx < devices_.size()) ? devices_[idx].totalLayerNum : 0;
}
int DeviceServiceMock::selectedDeviceCurrentLayerNum() const
{
  const int idx = selectedDeviceIndex();
  return (idx >= 0 && idx < devices_.size()) ? devices_[idx].currentLayerNum : 0;
}
int DeviceServiceMock::selectedDeviceRemainingTime() const
{
  const int idx = selectedDeviceIndex();
  return (idx >= 0 && idx < devices_.size()) ? devices_[idx].remainingTime : 0;
}
QString DeviceServiceMock::selectedDeviceAccessCode() const
{
  const int idx = selectedDeviceIndex();
  return (idx >= 0 && idx < devices_.size()) ? devices_[idx].accessCode : QString();
}
int DeviceServiceMock::selectedDeviceMqttPort() const
{
  const int idx = selectedDeviceIndex();
  return (idx >= 0 && idx < devices_.size()) ? devices_[idx].mqttPort : 8883;
}
void DeviceServiceMock::setSelectedDeviceAccessCode(const QString &accessCode, int port)
{
  const int idx = selectedDeviceIndex();
  if (idx >= 0 && idx < devices_.size()) {
    devices_[idx].accessCode = accessCode;
    devices_[idx].mqttPort = port;
    // 触发通知让 QML 知道 access code 已设置
    emit selectedDeviceChanged();
    qDebug("[Device] access code set for device idx=%d (port=%d)", idx, port);
  }
}
int DeviceServiceMock::selectedDeviceSignalStrength() const
{
  const int idx = selectedDeviceIndex();
  return (idx >= 0 && idx < devices_.size()) ? devices_[idx].signalStrength : 0;
}

bool DeviceServiceMock::selectedDeviceChamberLightOn() const
{
  const int idx = selectedDeviceIndex();
  return (idx >= 0 && idx < devices_.size()) ? devices_[idx].chamberLightOn : false;
}

bool DeviceServiceMock::selectedDeviceWorkLightOn() const
{
  const int idx = selectedDeviceIndex();
  return (idx >= 0 && idx < devices_.size()) ? devices_[idx].workLightOn : false;
}

bool DeviceServiceMock::selectedDeviceCameraRecording() const
{
  const int idx = selectedDeviceIndex();
  return (idx >= 0 && idx < devices_.size()) ? devices_[idx].cameraRecording : false;
}

bool DeviceServiceMock::selectedDeviceCameraTimelapse() const
{
  const int idx = selectedDeviceIndex();
  return (idx >= 0 && idx < devices_.size()) ? devices_[idx].cameraTimelapse : false;
}

bool DeviceServiceMock::selectedDeviceFilesystemSupported() const
{
  // The current device protocol integration can upload a local print file,
  // but does not implement SD-card listing, import, or deletion.
  return false;
}

QString DeviceServiceMock::searchText() const { return searchText_; }

void DeviceServiceMock::setSearchText(const QString &text)
{
  if (searchText_ == text)
    return;
  searchText_ = text;
  rebuildFilteredIndices();
  // Clamp selection
  if (selectedDeviceIndex_ >= filteredIndices_.size())
    selectedDeviceIndex_ = filteredIndices_.isEmpty() ? -1 : 0;
  emit searchTextChanged();
  emit devicesChanged();
  emit selectedDeviceChanged();
}

int DeviceServiceMock::filteredDeviceCount() const { return filteredIndices_.size(); }

bool DeviceServiceMock::networkOnline() const
{
  // At least one device is online
  for (const auto &d : devices_) {
    if (d.online)
      return true;
  }
  return false;
}

QVariantMap DeviceServiceMock::deviceAt(int filteredIndex) const
{
  QVariantMap map;
  if (filteredIndex < 0 || filteredIndex >= filteredIndices_.size())
    return map;

  const auto &d = devices_[filteredIndices_[filteredIndex]];
  map["name"]           = d.name;
  map["model"]          = d.model;
  map["sn"]             = d.sn;
  map["status"]         = d.status;
  map["online"]         = d.online;
  map["progress"]       = d.progress;
  map["taskName"]       = d.taskName;
  map["ip"]             = d.ip;
  map["temperature"]    = d.temperature;
  map["signalStrength"] = d.signalStrength;
  map["demo"]           = d.demo;   // X1 演示披露（PrintDialog 组合框标注与路由）
  return map;
}

void DeviceServiceMock::selectDevice(int filteredIndex)
{
  if (filteredIndex < 0 || filteredIndex >= filteredIndices_.size())
    return;
  if (selectedDeviceIndex_ == filteredIndex)
    return;
  selectedDeviceIndex_ = filteredIndex;
  emit selectedDeviceChanged();
}

void DeviceServiceMock::refresh()
{
  tick_++;

  // Simulate progress changes for devices that are printing
  for (auto &d : devices_) {
    if (d.status == "printing") {
      d.progress += 1;
      if (d.progress > 100) d.progress = 0;
      // Fluctuate nozzle temperature slightly
      d.temperature = 200 + (tick_ % 20);
    }
  }

  emit devicesChanged();
  emit selectedDeviceChanged();
}

// ── P5.2 Device interaction methods ──────────────────────────────────

void DeviceServiceMock::scanDevices()
{
  // Mock scan: briefly set connecting devices to offline, then rediscover
  for (auto &d : devices_) {
    if (d.status == "connecting") {
      d.status = "idle";
      d.online = true;
    }
  }
  emit devicesChanged();
  emit selectedDeviceChanged();
}

bool DeviceServiceMock::addManualDevice(const QString &name, const QString &ip,
                                        const QString &accessCode, int port)
{
  lastAddDeviceError_.clear();
  if (name.trimmed().isEmpty()) {
    lastAddDeviceError_ = tr("添加设备失败：设备名称不能为空。");
    return false;
  }
  MockDevice d;
  d.name = name.trimmed();
  d.model = QStringLiteral("Custom");
  // Deterministic pseudo-SN so repeat adds stay unique without RNG.
  d.sn = QStringLiteral("CP%1").arg(700000 + devices_.size());
  // Starts in the seeded "connecting" state; the next scanDevices() flips it
  // to idle/online, mirroring the discovery lifecycle of the seeded peers.
  d.status = "connecting";
  d.online = false;
  d.progress = 0;
  d.taskName = "";
  d.ip = ip.trimmed();
  d.temperature = 0;
  d.signalStrength = 2;
  d.accessCode = accessCode.trimmed();
  d.mqttPort = port > 0 ? port : 8883;
  // X1: 手动添加 = 用户录入的真实打印机（IP + access code），非演示条目——
  // 它才允许作为 FTP/MQTT 真发送目标 host。
  d.demo = false;
  d.amsSlots = {
    {"", "", 0.0f, false},
    {"", "", 0.0f, false},
    {"", "", 0.0f, false},
    {"", "", 0.0f, false},
  };
  devices_.append(d);
  rebuildFilteredIndices();
  emit devicesChanged();
  return true;
}

void DeviceServiceMock::connectDevice(int filteredIndex)
{
  if (filteredIndex < 0 || filteredIndex >= filteredIndices_.size())
    return;
  const int realIdx = filteredIndices_[filteredIndex];
  auto &d = devices_[realIdx];

  if (d.online) return;

  // Simulate async connection
  d.status = "connecting";
  d.online = false;
  emit devicesChanged();
  emit selectedDeviceChanged();

  // Mock: complete connection after a short delay via single-shot timer
  QTimer::singleShot(1500, this, [this, realIdx]() {
    if (realIdx >= devices_.size()) return;
    devices_[realIdx].status = "idle";
    devices_[realIdx].online = true;
    devices_[realIdx].signalStrength = 3;
    emit devicesChanged();
    emit selectedDeviceChanged();
  });
}

// v2.5 DEV-02: MQTT 真实连接（替代 mock 模拟）
void DeviceServiceMock::connectViaMqtt(const QString &host, int port, const QString &accessCode)
{
    // v2.7 P2-A: 记录正在连接的设备 index（修 BUG #1：原代码从不设此值，
    // 导致 messageReceived handler 的 idx=-1 → 整个 telemetry 解析是死代码）。
    // 调用方（MonitorViewModel::connectDevice）传入要连接的设备 filteredIndex。
    // 注意：连接是异步的，这里先记录 index，连接成功后 stateChanged/messageReceived
    // 用此 index 更新 devices_[idx]。
    const int connectingIndex = selectedDeviceIndex();
    mqttConnectedDeviceIndex_ = connectingIndex;
    pendingMqttHost_ = host;
    pendingMqttPort_ = port;

    // 创建 MqttClient（如果还没有）
    if (!mqttClient_) {
        mqttClient_ = new owzx::MqttClient(this);
        connect(mqttClient_, &owzx::MqttClient::stateChanged, this, [this](int state) {
            if (state == owzx::MqttClient::Connected) {
                qDebug("[Device] MQTT connected (device idx=%d), subscribing to device status...",
                       mqttConnectedDeviceIndex_);
                // 订阅 Bambu 协议: device/<serial>/report（通配 topic 匹配所有序列号）
                mqttClient_->subscribe("device/+/report");
                // 更新设备为 online
                if (mqttConnectedDeviceIndex_ >= 0 && mqttConnectedDeviceIndex_ < devices_.size()) {
                    devices_[mqttConnectedDeviceIndex_].online = true;
                    devices_[mqttConnectedDeviceIndex_].status = "idle";
                    emit devicesChanged();
                    emit selectedDeviceChanged();
                }
            } else if (state == owzx::MqttClient::Disconnected ||
                       state == owzx::MqttClient::ConnectionFailed) {
                qDebug("[Device] MQTT disconnected/failed (state=%d)", state);
                if (mqttConnectedDeviceIndex_ >= 0 && mqttConnectedDeviceIndex_ < devices_.size()) {
                    devices_[mqttConnectedDeviceIndex_].online = false;
                    devices_[mqttConnectedDeviceIndex_].status = "offline";
                    emit devicesChanged();
                    emit selectedDeviceChanged();
                }
            }
        });
        connect(mqttClient_, &owzx::MqttClient::messageReceived, this, [this](const QString &topic, const QString &payload) {
            Q_UNUSED(topic);
            applyMqttReportPayload(payload, mqttConnectedDeviceIndex_);
        });
    }

    // 发起连接
    mqttClient_->connectToHost(host, port, accessCode);
    qDebug("[Device] connecting MQTT to %s:%d (device idx=%d)",
           host.toUtf8().constData(), port, connectingIndex);
}

void DeviceServiceMock::disconnectMqtt()
{
    if (mqttClient_) {
        mqttClient_->disconnectFromHost();
    }
    // v2.7 P2-A: 清除连接设备 index + 标记离线
    if (mqttConnectedDeviceIndex_ >= 0 && mqttConnectedDeviceIndex_ < devices_.size()) {
        devices_[mqttConnectedDeviceIndex_].online = false;
        if (devices_[mqttConnectedDeviceIndex_].status != "printing")
            devices_[mqttConnectedDeviceIndex_].status = "offline";
        emit devicesChanged();
        emit selectedDeviceChanged();
    }
    mqttConnectedDeviceIndex_ = -1;
}

bool DeviceServiceMock::isMqttConnected() const
{
    return mqttClient_ && mqttClient_->isConnected();
}

bool DeviceServiceMock::applyMqttReportPayload(const QString &payload, int deviceIndex)
{
    QJsonDocument doc = QJsonDocument::fromJson(payload.toUtf8());
    if (!doc.isObject()) return false;
    QJsonObject obj = doc.object();

    QJsonObject printObj = obj.value(QStringLiteral("print")).toObject();
    if (printObj.isEmpty()) return false;

    QJsonObject msgObj = printObj.value(QStringLiteral("msg")).toObject();
    if (msgObj.isEmpty())
        msgObj = printObj;

    int idx = deviceIndex >= 0 ? deviceIndex : mqttConnectedDeviceIndex_;
    if (idx < 0 || idx >= devices_.size()) return false;
    auto &d = devices_[idx];

    bool changed = false;

    const QString gstate = msgObj.value(QStringLiteral("gcode_state")).toString();
    if (!gstate.isEmpty()) {
        d.online = true;
        const QString s = gstate.toLower();
        if (s == QStringLiteral("running")) {
            d.status = QStringLiteral("printing");
            d.taskName = d.taskName.isEmpty() ? QStringLiteral("Print") : d.taskName;
        }
        else if (s == QStringLiteral("pause")) d.status = QStringLiteral("paused");
        else if (s == QStringLiteral("finish")) d.status = QStringLiteral("idle");
        else if (s == QStringLiteral("fail")) d.status = QStringLiteral("error");
        else d.status = s;
        changed = true;
    }

    const int pct = msgObj.value(QStringLiteral("mc_percent")).toInt(-1);
    if (pct >= 0) { d.progress = pct; changed = true; }
    const int nozzleTemp = msgObj.value(QStringLiteral("nozzle_temper")).toInt(-1);
    if (nozzleTemp >= 0) { d.temperature = nozzleTemp; changed = true; }
    const int nozzleTarget = msgObj.value(QStringLiteral("nozzle_target_temper")).toInt(-1);
    if (nozzleTarget >= 0) { d.nozzleTargetTemp = nozzleTarget; changed = true; }
    const int bedTemp = msgObj.value(QStringLiteral("bed_temper")).toInt(-1);
    if (bedTemp >= 0) { d.bedTemperature = bedTemp; changed = true; }
    const int bedTarget = msgObj.value(QStringLiteral("bed_target_temper")).toInt(-1);
    if (bedTarget >= 0) { d.bedTargetTemp = bedTarget; changed = true; }
    const int layerNum = msgObj.value(QStringLiteral("layer_num")).toInt(-1);
    if (layerNum >= 0) { d.currentLayerNum = layerNum; changed = true; }
    const int totalLayers = msgObj.value(QStringLiteral("total_layer_num")).toInt(-1);
    if (totalLayers >= 0) { d.totalLayerNum = totalLayers; changed = true; }
    const int remaining = msgObj.value(QStringLiteral("mc_remaining_time")).toInt(-1);
    if (remaining >= 0) { d.remainingTime = remaining; changed = true; }

    if (changed) {
        emit devicesChanged();
        emit selectedDeviceChanged();
    }
    return changed;
}

QString DeviceServiceMock::buildPrintCommandEnvelope(const QString &command,
                                                     const QString &param,
                                                     int sequenceId)
{
    QJsonObject cmdObj;
    cmdObj[QStringLiteral("sequence_id")] = QString::number(sequenceId);
    cmdObj[QStringLiteral("command")] = command;
    if (!param.isEmpty())
        cmdObj[QStringLiteral("param")] = param;

    QJsonObject envelope;
    envelope[QStringLiteral("print")] = cmdObj;
    return QString::fromUtf8(QJsonDocument(envelope).toJson(QJsonDocument::Compact));
}

QString DeviceServiceMock::buildPrintCommandTopic(const QString &serial)
{
    return QStringLiteral("device/%1/request").arg(serial);
}

QString DeviceServiceMock::buildPrintRemotePath(const QString &gcodePath)
{
    const QString baseName = QFileInfo(gcodePath).completeBaseName();
    return QStringLiteral("/mnt/sdcard/%1.gcode").arg(baseName);
}

void DeviceServiceMock::disconnectDevice(int filteredIndex)
{
  if (filteredIndex < 0 || filteredIndex >= filteredIndices_.size())
    return;
  const int realIdx = filteredIndices_[filteredIndex];
  auto &d = devices_[realIdx];

  if (!d.online) return;

  // Stop any active print job on this device
  if (printJobs_.contains(realIdx)) {
    printJobs_[realIdx].active = false;
    printJobs_[realIdx].paused = false;
  }

  d.status = "offline";
  d.online = false;
  d.signalStrength = 0;
  d.progress = 0;
  d.taskName.clear();
  d.temperature = 0;
  emit devicesChanged();
  emit selectedDeviceChanged();
}

// v2.8 P2-C: Send print job via FTP upload + MQTT print command.
// Uploads .gcode to the printer via FTPS (port 990, TLS), then publishes
// {"print":{"command":"gcode_file","param":"<remote_path>"}} to start printing.
//
// U11 contract: every `return false` below is paired with sendPrintFailed so
// the GUI can surface the reason; a false return must never degrade into the
// mock print path — the printer that never received anything must never be
// shown as "printing".
// X1 contract: 目标设备在一切链路检查之前解析——种子假设备条目（demo）绝不
// 作为 FTP/MQTT 目标 host；FTP/MQTT host 必须就是对话框所选且 MQTT 已连接
// 的那台设备（跨设备上传会把任务发给用户没选的打印机）。
bool DeviceServiceMock::sendPrintViaFtp(int filteredIndex, const QString &gcodePath)
{
    // 1) 目标解析 + 演示披露：假设备条目不进入任何真实链路检查，直接拒绝
    if (filteredIndex < 0 || filteredIndex >= filteredIndices_.size()) {
        qDebug("[Device] sendPrintViaFtp: invalid printer selection %d", filteredIndex);
        emit sendPrintFailed(QStringLiteral("invalid printer selection"));
        return false;
    }
    const int selIdx = filteredIndices_[filteredIndex];
    if (devices_[selIdx].demo) {
        qDebug("[Device] sendPrintViaFtp: refusing demo device entry "
               "(idx=%d, ip=%s) as FTP/MQTT target",
               selIdx, devices_[selIdx].ip.toUtf8().constData());
        emit sendPrintFailed(QStringLiteral(
            "演示设备条目不是真实打印机，不接收真实发送任务"));
        return false;
    }

    // 2) MQTT 链路必须在（FTP 目标可达性依赖它）
    if (!isMqttConnected()) {
        qDebug("[Device] sendPrintViaFtp: MQTT not connected, cannot send print");
        emit sendPrintFailed(QStringLiteral("MQTT not connected"));
        return false;
    }

    // 3) U11 防重入：已有发送在途时直接拒绝（uploadFile 的 busy 拒绝不产信号，
    // 在这里补上失败通知，且绝不 fall-through 到 mock 打印任务）。
    if (ftpSendInProgress_ || (ftpUploader_ && ftpUploader_->isUploading())) {
        qDebug("[Device] sendPrintViaFtp: another send is already in progress");
        emit sendPrintFailed(QStringLiteral("another send is already in progress"));
        return false;
    }

    // 4) gcode 文件必须在本地存在
    if (gcodePath.isEmpty() || !QFileInfo::exists(gcodePath)) {
        qDebug("[Device] sendPrintViaFtp: invalid gcode path: %s", gcodePath.toUtf8().constData());
        emit sendPrintFailed(gcodePath.isEmpty()
            ? QStringLiteral("gcode path is empty")
            : QStringLiteral("local gcode file not found: %1").arg(gcodePath));
        return false;
    }

    // 5) 发送目标 = 所选设备，且必须是 MQTT 已连接的那台（host 一致性）。
    // 此前 host 取自 mqttConnectedDeviceIndex_，与对话框所选条目解耦——
    // 连着 A 机却往对话框选的 B 条目上显示发送。这里锁死二者一致。
    if (selIdx != mqttConnectedDeviceIndex_) {
        qDebug("[Device] sendPrintViaFtp: selected printer (idx=%d) is not the "
               "MQTT-connected device (idx=%d)", selIdx, mqttConnectedDeviceIndex_);
        emit sendPrintFailed(QStringLiteral("所选打印机与已连接的 MQTT 设备不一致"));
        return false;
    }

    const QString host = devices_[selIdx].ip;
    const QString accessCode = devices_[selIdx].accessCode;
    // Bambu 打印机 FTP 目录：/mnt/sdcard/（或 /userdata/）
    const QString remotePath = buildPrintRemotePath(gcodePath);
    lastPrintRemotePath_ = remotePath;
    ftpSendCancelRequested_ = false;

    // 创建 FtpUploader（惰性）。U11：uploadStarted/uploadProgress 此前零订阅，
    // 大 gcode 上传全程无进度；uploadFinished 的终态在这里分流为
    // succeeded / failed / cancelled 并交由 BackendContext 桥成 toast。
    if (!ftpUploader_) {
        ftpUploader_ = new FtpUploader(this);
        connect(ftpUploader_, &FtpUploader::uploadStarted, this, [this]() {
            ftpSendInProgress_ = true;
            emit sendPrintUploadStarted();
        });
        connect(ftpUploader_, &FtpUploader::uploadProgress, this,
                [this](int percent) { emit sendPrintUploadProgress(percent); });
        connect(ftpUploader_, &FtpUploader::uploadFinished, this,
                [this](bool success, const QString &error) {
            ftpSendInProgress_ = false;
            if (success) {
                qDebug("[Device] FTP upload complete, sending print command...");
                // U11 根治点：打印机只有在命令确实送达后才允许显示
                // "printing"。publish 返回 false（未连接/无序列号/broker
                // 拒绝）意味着打印机什么都没收到——此前这里无视返回值
                // 无条件置 printing，把假状态推给用户。
                if (!publishPrintCommand("gcode_file", lastPrintRemotePath_)) {
                    qDebug("[Device] MQTT print command not accepted - keeping"
                           " device out of printing");
                    emit sendPrintFailed(
                        QStringLiteral("MQTT publish failed (print command not"
                                       " delivered)"));
                    return;
                }
                const int devIdx = mqttConnectedDeviceIndex_;
                if (devIdx >= 0 && devIdx < devices_.size()) {
                    devices_[devIdx].status = "printing";
                    devices_[devIdx].taskName = QFileInfo(lastPrintRemotePath_).completeBaseName();
                    emit devicesChanged();
                    emit selectedDeviceChanged();
                }
                emit sendPrintSucceeded();
            } else if (ftpSendCancelRequested_) {
                // U11: 用户取消在途上传——归为取消而非失败，设备状态不动。
                ftpSendCancelRequested_ = false;
                qDebug("[Device] FTP upload cancelled by user");
                emit sendPrintCancelled();
            } else {
                // U11: 上传失败此前只有一行 qDebug，用户侧毫无感知；现在
                // 失败原因上抛（BackendContext 桥成 NotiError toast）。
                qDebug("[Device] FTP upload failed: %s", error.toUtf8().constData());
                emit sendPrintFailed(error);
            }
        });
    }

    // 启动 FTP 上传（Bambu FTPS 端口 990）
    qDebug("[Device] starting FTP upload to %s:990 (file=%s)", host.toUtf8().constData(),
           gcodePath.toUtf8().constData());
    return ftpUploader_->uploadFile(host, 990, accessCode, gcodePath, remotePath);
}

// U11: 中止在途的 send-print 上传。仅置取消标记并请求 libcurl 中止；真正的
// 终态（uploadFinished(false)）到达后由 uploadFinished 分支归类为 cancelled。
void DeviceServiceMock::cancelSendPrint()
{
    if (!ftpUploader_ || !ftpSendInProgress_)
        return;
    ftpSendCancelRequested_ = true;
    ftpUploader_->cancel();
    qDebug("[Device] send-print cancel requested");
}

// ── SelectMachineDialog send-job state machine ────────────────────────────
// Mirrors the upstream bottom wxSimplebook (SelectMachine.cpp:651-705):
// prepare (Send button) -> sending (progress bar) -> finish ("Send complete").

void DeviceServiceMock::startSendJob(int filteredIndex, const QString &gcodePath)
{
  if (sendJobState_ == 1)
    return; // already sending
  if (filteredIndex < 0 || filteredIndex >= filteredIndices_.size())
    return;
  if (gcodePath.isEmpty())
    return;
  // Guard mirrored from the QML side: only online devices accept a job.
  const int realIdx = filteredIndices_[filteredIndex];
  if (realIdx < 0 || realIdx >= devices_.size() || !devices_[realIdx].online)
    return;

  sendJobDeviceIndex_ = filteredIndex;
  sendJobGcodePath_ = gcodePath;
  sendJobErrorCode_.clear();
  sendJobErrorDesc_.clear();
  sendJobErrorExtra_.clear();
  sendJobProgress_ = 0;
  sendJobState_ = 1; // sending
  emit sendJobChanged();
  sendJobTimer_->start();
}

void DeviceServiceMock::cancelSendJob()
{
  const bool wasSending = sendJobState_ != 0;
  sendJobTimer_->stop();
  sendJobState_ = 0; // prepare
  sendJobProgress_ = 0;
  sendJobDeviceIndex_ = -1;
  sendJobGcodePath_.clear();
  if (wasSending)
    emit sendJobChanged();
}

QVariantMap DeviceServiceMock::printOptions() const
{
  QVariantMap map;
  for (auto it = printOptions_.constBegin(); it != printOptions_.constEnd(); ++it)
    map.insert(it.key(), it.value());
  return map;
}

QString DeviceServiceMock::printOptionValue(const QString &key) const
{
  return printOptions_.value(key);
}

void DeviceServiceMock::setPrintOptionValue(const QString &key, const QString &value)
{
  if (!printOptions_.contains(key) || printOptions_.value(key) == value)
    return;
  printOptions_[key] = value;
  // NOTIFY so QML bindings reading the printOptions map re-evaluate.
  emit printOptionsChanged();
}

bool DeviceServiceMock::printOptionSupported(const QString &key) const
{
  // Upstream creates all five options but initially shows only Timelapse
  // (SelectMachine.cpp:646-649 Hide). The mock has no per-device capability
  // table yet, so the upstream initial state is kept for every device.
  return key == QStringLiteral("timelapse");
}

void DeviceServiceMock::startPrint(int filteredIndex, const QString &gcodePath){
  if (filteredIndex < 0 || filteredIndex >= filteredIndices_.size())
    return;
  const int realIdx = filteredIndices_[filteredIndex];
  auto &d = devices_[realIdx];

  if (!d.online || d.status == "printing")
    return;

  // X1: 真实（手动添加、非 demo）设备只走真链路——打印机没收到任务就绝不
  // 显示 "printing"。此前 MQTT 未连接时 fall-through 到 mock 任务，对手动
  // 添加的真实打印机构造假打印态；demo 种子设备保留显式演示兜底（披露见
  // PrintDialog/MonitorPage 的演示标注），U11 演示语义不变。
  if (!d.demo) {
    if (gcodePath.isEmpty() || !QFileInfo::exists(gcodePath)) {
      emit sendPrintFailed(gcodePath.isEmpty()
          ? QStringLiteral("gcode path is empty")
          : QStringLiteral("local gcode file not found: %1").arg(gcodePath));
      return;
    }
    if (!isMqttConnected()) {
      emit sendPrintFailed(QStringLiteral("MQTT not connected"));
      return;
    }
    // U11 防重入：FTP 上传在途时设备状态还不是 "printing"（终态才置位），
    // 上面的 status 守卫拦不住二次点击；在途即直接吞掉这次点击。
    if (ftpSendInProgress_ || (ftpUploader_ && ftpUploader_->isUploading()))
      return;
    // 真链路：成败均经 sendPrint* 信号交付（BackendContext 桥 toast/对话框）。
    sendPrintViaFtp(filteredIndex, gcodePath);
    return;
  }

  // ── demo 设备：显式演示任务（mock 模拟，披露见 UI 侧演示标注） ──

  // Create print job state
  PrintJobState job;
  job.gcodePath = gcodePath.isEmpty() ? "MockPrint.gcode" : gcodePath;
  job.progress = 0;
  job.totalLayers = 200;
  job.currentLayer = 0;
  job.timeLeft = 3600; // 1 hour mock
  job.active = true;
  job.paused = false;
  job.stage = "heating";
  printJobs_[realIdx] = job;

  d.status = "printing";
  d.progress = 0;
  d.taskName = job.gcodePath;
  d.temperature = 200;

  // Start simulation timer if not already running
  if (printSimTimer_ && !printSimTimer_->isActive())
    printSimTimer_->start();

  emit devicesChanged();
  emit selectedDeviceChanged();
}

// v2.7 P2-B: MQTT print control command publish.
// Constructs Bambu JSON envelope {"print":{"sequence_id":N,"command":"<cmd>",...}}
// and publishes to device/<serial>/request. Serial from connected device's sn.
bool DeviceServiceMock::publishPrintCommand(const QString &command, const QString &param)
{
    if (!isMqttConnected()) {
        qDebug("[Device] publishPrintCommand('%s') skipped - MQTT not connected", command.toUtf8().constData());
        return false;
    }
    const int idx = mqttConnectedDeviceIndex_;
    if (idx < 0 || idx >= devices_.size()) return false;
    const QString serial = devices_[idx].sn;
    if (serial.isEmpty()) {
        qDebug("[Device] publishPrintCommand('%s') - no serial for device idx=%d", command.toUtf8().constData(), idx);
        return false;
    }

    const QString payload = buildPrintCommandEnvelope(command, param, ++mqttSequenceId_);
    const QString topic = buildPrintCommandTopic(serial);

    lastPublishPayload_ = payload;
    lastPublishTopic_ = topic;

    const bool ok = mqttClient_->publish(topic, payload);
    qDebug("[Device] MQTT publish: %s => %s (ok=%d)", topic.toUtf8().constData(),
           payload.toUtf8().constData(), ok);
    return ok;
}

void DeviceServiceMock::pausePrint(int filteredIndex)
{
  if (filteredIndex < 0 || filteredIndex >= filteredIndices_.size())
    return;
  const int realIdx = filteredIndices_[filteredIndex];
  if (isMqttConnected()) publishPrintCommand("pause");

  auto it = printJobs_.find(realIdx);
  if (it == printJobs_.end()) return;

  auto &job = it.value();
  if (!job.active || job.paused) return;

  job.paused = true;
  devices_[realIdx].status = "paused";

  emit devicesChanged();
  emit selectedDeviceChanged();
}

void DeviceServiceMock::resumePrint(int filteredIndex)
{
  if (filteredIndex < 0 || filteredIndex >= filteredIndices_.size())
    return;
  const int realIdx = filteredIndices_[filteredIndex];
  if (isMqttConnected()) publishPrintCommand("resume");

  auto it = printJobs_.find(realIdx);
  if (it == printJobs_.end()) return;

  auto &job = it.value();
  if (!job.active || !job.paused) return;

  job.paused = false;
  devices_[realIdx].status = "printing";

  emit devicesChanged();
  emit selectedDeviceChanged();
}

void DeviceServiceMock::stopPrint(int filteredIndex)
{
  if (filteredIndex < 0 || filteredIndex >= filteredIndices_.size())
    return;
  const int realIdx = filteredIndices_[filteredIndex];
  if (isMqttConnected()) publishPrintCommand("stop");

  auto it = printJobs_.find(realIdx);
  if (it == printJobs_.end()) return;

  auto &job = it.value();
  job.active = false;
  job.paused = false;

  auto &d = devices_[realIdx];
  d.status = "idle";
  d.progress = 0;
  d.taskName.clear();
  d.temperature = 0;

  emit devicesChanged();
  emit selectedDeviceChanged();
}

QString DeviceServiceMock::devicePrintStage(int filteredIndex) const
{
  if (filteredIndex < 0 || filteredIndex >= filteredIndices_.size())
    return QString();
  const int realIdx = filteredIndices_[filteredIndex];
  auto it = printJobs_.constFind(realIdx);
  if (it == printJobs_.constEnd()) return QString();
  return it->stage;
}

int DeviceServiceMock::devicePrintLayer(int filteredIndex) const
{
  if (filteredIndex < 0 || filteredIndex >= filteredIndices_.size())
    return 0;
  const int realIdx = filteredIndices_[filteredIndex];
  auto it = printJobs_.constFind(realIdx);
  if (it == printJobs_.constEnd()) return 0;
  return it->currentLayer;
}

int DeviceServiceMock::devicePrintTimeLeft(int filteredIndex) const
{
  if (filteredIndex < 0 || filteredIndex >= filteredIndices_.size())
    return 0;
  const int realIdx = filteredIndices_[filteredIndex];
  auto it = printJobs_.constFind(realIdx);
  if (it == printJobs_.constEnd()) return 0;
  return it->timeLeft;
}

// ── HMS 健康管理（对齐上游 HMSPanel / DeviceManager hms_list） ──

int DeviceServiceMock::selectedDeviceHmsCount() const
{
  if (selectedDeviceIndex_ < 0 || selectedDeviceIndex_ >= filteredIndices_.size())
    return 0;
  const int realIdx = filteredIndices_[selectedDeviceIndex_];
  return hmsLists_.value(realIdx).size();
}

int DeviceServiceMock::selectedDeviceUnreadHmsCount() const
{
  if (selectedDeviceIndex_ < 0 || selectedDeviceIndex_ >= filteredIndices_.size())
    return 0;
  const int realIdx = filteredIndices_[selectedDeviceIndex_];
  int count = 0;
  for (const auto &item : hmsLists_.value(realIdx)) {
    if (!item.alreadyRead) ++count;
  }
  return count;
}

QVariantMap DeviceServiceMock::selectedDeviceHmsAt(int hmsIndex) const
{
  QVariantMap map;
  if (selectedDeviceIndex_ < 0 || selectedDeviceIndex_ >= filteredIndices_.size())
    return map;
  const int realIdx = filteredIndices_[selectedDeviceIndex_];
  const auto &items = hmsLists_.value(realIdx);
  if (hmsIndex < 0 || hmsIndex >= items.size())
    return map;
  const auto &h = items[hmsIndex];
  map[QStringLiteral("moduleId")] = h.moduleId;
  map[QStringLiteral("moduleNum")] = h.moduleNum;
  map[QStringLiteral("partId")] = h.partId;
  map[QStringLiteral("msgLevel")] = h.msgLevel;
  map[QStringLiteral("msgCode")] = h.msgCode;
  map[QStringLiteral("alreadyRead")] = h.alreadyRead;
  map[QStringLiteral("message")] = h.message;
  map[QStringLiteral("wikiUrl")] = h.wikiUrl;
  return map;
}

void DeviceServiceMock::markHmsRead(int hmsIndex)
{
  if (selectedDeviceIndex_ < 0 || selectedDeviceIndex_ >= filteredIndices_.size())
    return;
  const int realIdx = filteredIndices_[selectedDeviceIndex_];
  auto &items = hmsLists_[realIdx];
  if (hmsIndex < 0 || hmsIndex >= items.size())
    return;
  items[hmsIndex].alreadyRead = true;
  emit hmsChanged();
}

// ── 灯光和录制控制（对齐上游 MachineObject lights / camera） ──

void DeviceServiceMock::setChamberLight(bool on)
{
  if (selectedDeviceIndex_ < 0 || selectedDeviceIndex_ >= filteredIndices_.size())
    return;
  const int realIdx = filteredIndices_[selectedDeviceIndex_];
  if (realIdx < 0 || realIdx >= devices_.size())
    return;
  auto &d = devices_[realIdx];
  if (d.chamberLightOn == on)
    return;
  d.chamberLightOn = on;
  emit selectedDeviceChanged();
}

void DeviceServiceMock::setWorkLight(bool on)
{
  if (selectedDeviceIndex_ < 0 || selectedDeviceIndex_ >= filteredIndices_.size())
    return;
  const int realIdx = filteredIndices_[selectedDeviceIndex_];
  if (realIdx < 0 || realIdx >= devices_.size())
    return;
  auto &d = devices_[realIdx];
  if (d.workLightOn == on)
    return;
  d.workLightOn = on;
  emit selectedDeviceChanged();
}

void DeviceServiceMock::toggleRecording()
{
  if (selectedDeviceIndex_ < 0 || selectedDeviceIndex_ >= filteredIndices_.size())
    return;
  const int realIdx = filteredIndices_[selectedDeviceIndex_];
  if (realIdx < 0 || realIdx >= devices_.size())
    return;
  auto &d = devices_[realIdx];
  d.cameraRecording = !d.cameraRecording;
  emit selectedDeviceChanged();
}

void DeviceServiceMock::toggleTimelapse()
{
  if (selectedDeviceIndex_ < 0 || selectedDeviceIndex_ >= filteredIndices_.size())
    return;
  const int realIdx = filteredIndices_[selectedDeviceIndex_];
  if (realIdx < 0 || realIdx >= devices_.size())
    return;
  auto &d = devices_[realIdx];
  d.cameraTimelapse = !d.cameraTimelapse;
  emit selectedDeviceChanged();
}

// ── AMS 多耗材管理（对齐上游 AMSScreen / AMSModel） ──

int DeviceServiceMock::selectedDeviceAmsSlotCount() const
{
  if (selectedDeviceIndex_ < 0 || selectedDeviceIndex_ >= filteredIndices_.size())
    return 0;
  const int realIdx = filteredIndices_[selectedDeviceIndex_];
  if (realIdx < 0 || realIdx >= devices_.size())
    return 0;
  return devices_[realIdx].amsSlots.size();
}

QVariantMap DeviceServiceMock::selectedDeviceAmsSlotAt(int slotIndex) const
{
  QVariantMap map;
  if (selectedDeviceIndex_ < 0 || selectedDeviceIndex_ >= filteredIndices_.size())
    return map;
  const int realIdx = filteredIndices_[selectedDeviceIndex_];
  if (realIdx < 0 || realIdx >= devices_.size())
    return map;
  const auto &amsSlots = devices_[realIdx].amsSlots;
  if (slotIndex < 0 || slotIndex >= amsSlots.size())
    return map;
  const auto &amsSlot = amsSlots[slotIndex];
  map[QStringLiteral("filamentType")] = amsSlot.filamentType;
  map[QStringLiteral("color")] = amsSlot.color;
  map[QStringLiteral("remainingWeight")] = amsSlot.remainingWeight;
  map[QStringLiteral("active")] = amsSlot.active;
  map[QStringLiteral("slotIndex")] = slotIndex;
  return map;
}

void DeviceServiceMock::setSelectedDeviceAmsSlot(int slotIndex)
{
  if (selectedDeviceIndex_ < 0 || selectedDeviceIndex_ >= filteredIndices_.size())
    return;
  const int realIdx = filteredIndices_[selectedDeviceIndex_];
  if (realIdx < 0 || realIdx >= devices_.size())
    return;
  auto &amsSlots = devices_[realIdx].amsSlots;
  if (slotIndex < 0 || slotIndex >= amsSlots.size())
    return;
  // Deactivate all amsSlots, then activate the selected one
  for (int i = 0; i < amsSlots.size(); ++i) {
    amsSlots[i].active = (i == slotIndex);
  }
  emit selectedDeviceChanged();
}
