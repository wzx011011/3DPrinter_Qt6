#include "NetworkService.h"
#include "SsdpDiscovery.h"

#include <QDebug>
#include <QNetworkAccessManager>
#include <QNetworkRequest>
#include <QNetworkReply>
#include <QElapsedTimer>
#include <QUrl>

NetworkService::NetworkService(QObject *parent)
    : QObject(parent)
{
}

NetworkService::~NetworkService()
{
    if (ssdp_) delete ssdp_;
}

bool NetworkService::online() const { return online_; }
int NetworkService::latencyMs() const { return latencyMs_; }

void NetworkService::probe()
{
    // v2.6 SSDP-02: 真实网络检测（ping 公网 DNS）
    // 简化: 用 QNetworkAccessManager 测连通性 + 测延迟
    tick_++;

    // 尝试连接 8.8.8.8（Google DNS）测连通性
    QElapsedTimer timer;
    timer.start();

    auto *nam = new QNetworkAccessManager(this);
    QNetworkRequest req(QUrl("http://www.baidu.com"));  // 国内可达
    req.setTransferTimeout(probeTimeoutMs_);

    QNetworkReply *reply = nam->head(req);

    connect(reply, &QNetworkReply::finished, this, [this, reply, nam, timer]() {
        latencyMs_ = int(timer.elapsed());
        online_ = (reply->error() == QNetworkReply::NoError);
        reply->deleteLater();
        nam->deleteLater();
        emit networkChanged();
        qDebug("[Network] probe: online=%d latency=%dms error=%s", online_, latencyMs_,
               online_ ? "-" : reply->errorString().toUtf8().constData());
    });
}

void NetworkService::discoverDevices()
{
    // v2.6 SSDP-02: 启动 SSDP 设备发现
    if (!ssdp_) {
        ssdp_ = new owzx::SsdpDiscovery(this);
        connect(ssdp_, &owzx::SsdpDiscovery::deviceFound, this, [this](const QVariantMap &dev) {
            discoveredCount_++;
            emit deviceDiscovered(dev);
            emit networkChanged();
        });
        connect(ssdp_, &owzx::SsdpDiscovery::discoveryFinished, this, [this](int count) {
            qDebug("[Network] SSDP discovery finished: %d devices", count);
            emit discoveryComplete(count);
        });
    }

    discoveredCount_ = 0;
    ssdp_->startDiscovery(5000);
    qDebug("[Network] SSDP discovery started (5s timeout)");
}

QStringList NetworkService::discoveredIps() const
{
    if (!ssdp_) return {};
    return ssdp_->discoveredIps();
}

QVariantMap NetworkService::discoveredDeviceAt(int index) const
{
    if (!ssdp_) return {};
    return ssdp_->deviceAt(index);
}
