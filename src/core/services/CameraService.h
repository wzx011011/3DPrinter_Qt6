#pragma once

#include <QObject>
#include <QString>
#include <QImage>
#include <QMutex>

// Camera status enums (aligned with upstream StatusPanel CameraRecordingStatus / CameraTimelapseStatus)
enum class CameraStreamStatus {
  Disconnected,
  Connecting,
  Connected,
  Streaming,
  Error
};

namespace owzx { class CameraStream; }

enum class CameraRecordingStatus {
  None,
  OffNormal,
  OffHover,
  OnNormal,
  OnHover
};

enum class CameraTimelapseStatus {
  None,
  OffNormal,
  OffHover,
  OnNormal,
  OnHover
};

// Camera stream data-plane interface consumed by MonitorViewModel and seam tests.
class ICameraStreamService : public QObject
{
  Q_OBJECT

public:
  explicit ICameraStreamService(QObject *parent = nullptr) : QObject(parent) {}
  ~ICameraStreamService() override = default;

  virtual int streamStatus() const = 0;
  virtual bool cameraAvailable() const = 0;
  virtual QString errorMessage() const = 0;
  virtual int frameToken() const = 0;
  virtual QImage currentFrame() const = 0;

  virtual void startStream() = 0;
  virtual void stopStream() = 0;
  virtual void updateForDevice(const QString &deviceIp, bool online) = 0;

signals:
  void streamStatusChanged();
  void errorMessageChanged();
  void cameraAvailableChanged();
  void frameTokenChanged();
  void frameReady(const QImage &frame);
};

// Real event-driven RTSP/RTMP camera service backed by owzx::CameraStream.
class CameraService final : public ICameraStreamService
{
  Q_OBJECT

  Q_PROPERTY(int streamStatus READ streamStatus NOTIFY streamStatusChanged)
  Q_PROPERTY(int recordingStatus READ recordingStatus NOTIFY recordingStatusChanged)
  Q_PROPERTY(int timelapseStatus READ timelapseStatus NOTIFY timelapseStatusChanged)
  Q_PROPERTY(int resolution READ resolution WRITE setResolution NOTIFY resolutionChanged)
  Q_PROPERTY(QString cameraUrl READ cameraUrl WRITE setCameraUrl NOTIFY cameraUrlChanged)
  Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY errorMessageChanged)
  Q_PROPERTY(bool cameraAvailable READ cameraAvailable NOTIFY cameraAvailableChanged)
  Q_PROPERTY(int frameToken READ frameToken NOTIFY frameTokenChanged)

public:
  explicit CameraService(QObject *parent = nullptr);
  ~CameraService() override;

  // ICameraStreamService
  int streamStatus() const override;
  bool cameraAvailable() const override;
  QString errorMessage() const override;
  int frameToken() const override { return frameToken_; }
  QImage currentFrame() const override;
  void startStream() override;
  void stopStream() override;
  void updateForDevice(const QString &deviceIp, bool online) override;

  int recordingStatus() const;
  int timelapseStatus() const;
  int resolution() const;
  void setResolution(int res);
  QString cameraUrl() const;
  void setCameraUrl(const QString &url);
  void setDiscoveredCameraUrl(const QString &url);
  static QString defaultRtspUrlForDevice(const QString &deviceIp);

  Q_INVOKABLE void toggleRecording();
  Q_INVOKABLE void toggleTimelapse();
  Q_INVOKABLE void switchCamera();
  Q_INVOKABLE void retryConnection();
  Q_INVOKABLE void takeScreenshot();
  static QString saveScreenshotImage(const QImage &image, const QString &targetDir = QString());

signals:
  void recordingStatusChanged();
  void timelapseStatusChanged();
  void resolutionChanged();
  void cameraUrlChanged();
  void screenshotTaken(const QString &path);

private:
  void startRtspDecoder();
  void stopRtspDecoder();
  QString buildRtspUrl(const QString &deviceIp) const;

  CameraStreamStatus streamStatus_ = CameraStreamStatus::Disconnected;
  CameraRecordingStatus recordingStatus_ = CameraRecordingStatus::None;
  CameraTimelapseStatus timelapseStatus_ = CameraTimelapseStatus::None;
  int resolution_ = 0; // 0=720P, 1=1080P
  QString cameraUrl_;
  bool discoveredUrl_ = false;
  QString errorMessage_;
  bool cameraAvailable_ = false;
  int currentCameraIndex_ = 0;

  owzx::CameraStream *stream_ = nullptr;
  quint64 streamGeneration_ = 0;
  mutable QMutex frameMutex_;
  QImage frame_;
  int frameToken_ = 0;
  QString cameraLastDeviceIp_;
};
