#pragma once

#include <QQuickImageProvider>
#include <QImage>
#include <QPointer>

class CameraService;

// QQuickImageProvider exposing CameraService::currentFrame() at image://camera/live.
class CameraImageProvider final : public QQuickImageProvider
{
public:
  explicit CameraImageProvider(CameraService *service);

  QImage requestImage(const QString &id, QSize *size, const QSize &requestedSize) override;

private:
  QPointer<CameraService> service_;
};
