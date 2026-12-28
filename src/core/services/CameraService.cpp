#include "CameraService.h"

#include <QDateTime>
#include <QDir>
#include <QStandardPaths>
#include <QUrl>
#include "core/services/CameraStream.h"

CameraService::CameraService(QObject *parent)
    : ICameraStreamService(parent)
{
}

CameraService::~CameraService()
{
  // Stop decoder thread cleanly before QThread teardown
  stopRtspDecoder();
}

int CameraService::streamStatus() const
{
  return static_cast<int>(streamStatus_);
}

int CameraService::recordingStatus() const
{
  return static_cast<int>(recordingStatus_);
}

int CameraService::timelapseStatus() const
{
  return static_cast<int>(timelapseStatus_);
}

int CameraService::resolution() const
{
  return resolution_;
}

void CameraService::setResolution(int res)
{
  if (resolution_ == res)
    return;
  resolution_ = res;
  emit resolutionChanged();
}

QString CameraService::cameraUrl() const
{
  return cameraUrl_;
}

void CameraService::setCameraUrl(const QString &url)
{
  discoveredUrl_ = false;
  if (cameraUrl_ == url)
    return;
  if (stream_) stopStream();
  cameraUrl_ = url;
  emit cameraUrlChanged();
}

void CameraService::setDiscoveredCameraUrl(const QString &url)
{
  if (url.isEmpty() && !discoveredUrl_) return;
  setCameraUrl(url);
  discoveredUrl_ = !url.isEmpty();
}

QString CameraService::errorMessage() const
{
  return errorMessage_;
}

bool CameraService::cameraAvailable() const
{
  return cameraAvailable_;
}

QString CameraService::defaultRtspUrlForDevice(const QString &deviceIp)
{
  if (deviceIp.isEmpty())
    return QString();
  return QStringLiteral("rtsp://%1:8554/streaming/live/1").arg(deviceIp);
}

void CameraService::startStream()
{
  if (stream_) stopStream();
  // Allow user-entered URLs even when the selected device reports no built-in camera
  if (!cameraAvailable_ && cameraUrl_.trimmed().isEmpty()) {
    errorMessage_ = QStringLiteral("设备不在线或无摄像头");
    emit errorMessageChanged();
    return;
  }

  if (cameraUrl_.trimmed().isEmpty()) {
    const QString fallbackUrl = buildRtspUrl(cameraLastDeviceIp_);
    if (!fallbackUrl.isEmpty()) {
      cameraUrl_ = fallbackUrl;
      emit cameraUrlChanged();
    }
  }

  if (cameraUrl_.trimmed().isEmpty()) {
    errorMessage_ = QStringLiteral("无可用摄像头源（RTSP URL 为空）");
    streamStatus_ = CameraStreamStatus::Error;
    emit streamStatusChanged();
    emit errorMessageChanged();
    return;
  }

  streamStatus_ = CameraStreamStatus::Connecting;
  errorMessage_.clear();
  emit streamStatusChanged();
  emit errorMessageChanged();

  if (streamStatus_ == CameraStreamStatus::Connecting && !stream_)
    startRtspDecoder();
}

void CameraService::stopStream()
{
  const bool hadFrame = frameToken_ != 0;
  stopRtspDecoder();
  if (hadFrame) emit frameTokenChanged();
  if (recordingStatus_ != CameraRecordingStatus::None) {
    recordingStatus_ = CameraRecordingStatus::None;
    emit recordingStatusChanged();
  }
  if (timelapseStatus_ != CameraTimelapseStatus::None) {
    timelapseStatus_ = CameraTimelapseStatus::None;
    emit timelapseStatusChanged();
  }
  if (streamStatus_ != CameraStreamStatus::Disconnected) {
    streamStatus_ = CameraStreamStatus::Disconnected;
    emit streamStatusChanged();
  }
}

void CameraService::toggleRecording()
{
  if (streamStatus_ != CameraStreamStatus::Streaming)
    return;

  if (recordingStatus_ == CameraRecordingStatus::None
      || recordingStatus_ == CameraRecordingStatus::OffNormal
      || recordingStatus_ == CameraRecordingStatus::OffHover)
  {
    recordingStatus_ = CameraRecordingStatus::OnNormal;
  }
  else
  {
    recordingStatus_ = CameraRecordingStatus::OffNormal;
  }
  emit recordingStatusChanged();
}

void CameraService::toggleTimelapse()
{
  if (streamStatus_ != CameraStreamStatus::Streaming)
    return;

  if (timelapseStatus_ == CameraTimelapseStatus::None
      || timelapseStatus_ == CameraTimelapseStatus::OffNormal
      || timelapseStatus_ == CameraTimelapseStatus::OffHover)
  {
    timelapseStatus_ = CameraTimelapseStatus::OnNormal;
  }
  else
  {
    timelapseStatus_ = CameraTimelapseStatus::OffNormal;
  }
  emit timelapseStatusChanged();
}

void CameraService::switchCamera()
{
  currentCameraIndex_ = (currentCameraIndex_ + 1) % 3;
  if (streamStatus_ != CameraStreamStatus::Disconnected) {
    startStream();
  }
}

void CameraService::retryConnection()
{
  if (streamStatus_ == CameraStreamStatus::Error
      || streamStatus_ == CameraStreamStatus::Disconnected)
  {
    startStream();
  }
}

QString CameraService::saveScreenshotImage(const QImage &image, const QString &targetDir)
{
  if (image.isNull())
    return QString();

  QString dirPath = targetDir;
  if (!dirPath.isEmpty()) {
    QDir dir(dirPath);
    if (!dir.exists() && !dir.mkpath(QStringLiteral(".")))
      dirPath.clear();
  }
  if (dirPath.isEmpty()) {
    dirPath = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    if (!dirPath.isEmpty()) {
      dirPath = QDir(dirPath).filePath(QStringLiteral("OWzxSlicer"));
      QDir dir(dirPath);
      if (!dir.exists() && !dir.mkpath(QStringLiteral(".")))
        dirPath.clear();
    }
  }
  if (dirPath.isEmpty())
    dirPath = QDir::tempPath();

  const QString ts = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss_zzz"));
  const QString path = QDir(dirPath).filePath(QStringLiteral("owzx_screenshot_%1.png").arg(ts));
  return image.save(path, "PNG") ? path : QString();
}

void CameraService::takeScreenshot()
{
  if (streamStatus_ != CameraStreamStatus::Streaming) {
    emit screenshotTaken(QString());
    return;
  }

  QImage snapshot;
  {
    QMutexLocker locker(&frameMutex_);
    snapshot = frame_;
  }
  emit screenshotTaken(saveScreenshotImage(snapshot));
}

void CameraService::updateForDevice(const QString &deviceIp, bool online)
{
  const bool deviceChanged = (deviceIp != cameraLastDeviceIp_);
  const QString previousDefaultUrl = buildRtspUrl(cameraLastDeviceIp_);
  const bool nextAvailable = online && !deviceIp.isEmpty();

  cameraLastDeviceIp_ = deviceIp;
  if (cameraAvailable_ != nextAvailable) {
    cameraAvailable_ = nextAvailable;
    emit cameraAvailableChanged();
  }

  // Stop any stale stream from the previous device and update default URL
  if (deviceChanged || (nextAvailable && cameraUrl_.isEmpty())) {
    if (deviceChanged && streamStatus_ != CameraStreamStatus::Disconnected)
      stopStream();
    if (discoveredUrl_ || cameraUrl_.isEmpty() || cameraUrl_ == previousDefaultUrl) {
      discoveredUrl_ = false;
      const QString nextUrl = cameraAvailable_ ? buildRtspUrl(deviceIp) : QString();
      if (cameraUrl_ != nextUrl) {
        cameraUrl_ = nextUrl;
        emit cameraUrlChanged();
      }
    }
  }

  if (!cameraAvailable_ && streamStatus_ != CameraStreamStatus::Disconnected)
    stopStream();
}

QImage CameraService::currentFrame() const
{
  QMutexLocker locker(&frameMutex_);
  return frame_;
}

void CameraService::startRtspDecoder()
{
  const QString url = cameraUrl_.trimmed();
  if (!url.startsWith(QStringLiteral("rtsp://"), Qt::CaseInsensitive) &&
      !url.startsWith(QStringLiteral("rtmp://"), Qt::CaseInsensitive) &&
      !url.startsWith(QStringLiteral("http://"), Qt::CaseInsensitive) &&
      !url.startsWith(QStringLiteral("https://"), Qt::CaseInsensitive))
  {
    errorMessage_ = QStringLiteral("非 RTSP 摄像头源，视频流不可用（%1）").arg(url);
    streamStatus_ = CameraStreamStatus::Error;
    emit streamStatusChanged();
    emit errorMessageChanged();
    return;
  }

  const auto generation = ++streamGeneration_;
  stream_ = new owzx::CameraStream(this);
  stream_->setUrl(url);

  // Decode thread emits queued frames; first frame transitions Connected -> Streaming
  connect(stream_, &owzx::CameraStream::frameReady,
          this, [this, generation](const QImage &frame) {
            if (generation != streamGeneration_) return;
            if (frame.isNull())
              return;
            {
              QMutexLocker locker(&frameMutex_);
              frame_ = frame;
              ++frameToken_;
            }
            if (streamStatus_ == CameraStreamStatus::Connected) {
              streamStatus_ = CameraStreamStatus::Streaming;
              emit streamStatusChanged();
            }
            if (generation != streamGeneration_) return;
            emit frameReady(frame);
            emit frameTokenChanged();
          },
          Qt::QueuedConnection);

  connect(stream_, &owzx::CameraStream::streamStarted,
          this, [this, generation]() {
            if (generation != streamGeneration_) return;
            if (streamStatus_ == CameraStreamStatus::Connecting) {
              streamStatus_ = CameraStreamStatus::Connected;
              emit streamStatusChanged();
            }
          },
          Qt::QueuedConnection);

  connect(stream_, &owzx::CameraStream::errorOccurred,
          this, [this, generation](const QString &err) {
            if (generation != streamGeneration_) return;
            errorMessage_ = err;
            if (streamStatus_ == CameraStreamStatus::Connecting
                || streamStatus_ == CameraStreamStatus::Connected
                || streamStatus_ == CameraStreamStatus::Streaming) {
              streamStatus_ = CameraStreamStatus::Error;
              emit streamStatusChanged();
            }
            emit errorMessageChanged();
          },
          Qt::QueuedConnection);

  connect(stream_, &owzx::CameraStream::streamStopped,
          this, [this, generation]() {
            if (generation != streamGeneration_) return;
            if (streamStatus_ == CameraStreamStatus::Connecting
                || streamStatus_ == CameraStreamStatus::Connected
                || streamStatus_ == CameraStreamStatus::Streaming) {
              streamStatus_ = CameraStreamStatus::Disconnected;
              emit streamStatusChanged();
            }
          },
          Qt::QueuedConnection);

  stream_->startStream();
}

void CameraService::stopRtspDecoder()
{
  ++streamGeneration_; // disconnect does not retract already queued deliveries
  if (stream_) {
    auto *retired = stream_;
    stream_ = nullptr;
    retired->disconnect(this);
    // Keep the service as parent for shutdown, but never join from a UI action.
    connect(retired, &QThread::finished, retired, &QObject::deleteLater, Qt::QueuedConnection);
    retired->requestStop();
    if (retired->isFinished()) retired->deleteLater();
  }
  QMutexLocker locker(&frameMutex_);
  frame_ = QImage();
  frameToken_ = 0;
}

QString CameraService::buildRtspUrl(const QString &deviceIp) const
{
  return defaultRtspUrlForDevice(deviceIp);
}
