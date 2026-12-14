#pragma once

// B5-B: QQuickImageProvider serving texture-displacement layer thumbnails at
// image://texturethumb/<object>_<volume>_<layer>. The grayscale PNG lives in
// the ModelVolume layer stack (C++); this provider decodes it to a QImage on
// demand so the UV editor / panel thumbnails never bind raw bytes through
// QML (the CameraImageProvider pattern).

#include <QQuickImageProvider>
#include <QPointer>

class EditorViewModel;

class TextureThumbnailProvider final : public QQuickImageProvider
{
public:
  explicit TextureThumbnailProvider(EditorViewModel *viewModel);

  QImage requestImage(const QString &id, QSize *size,
                      const QSize &requestedSize) override;

private:
  QPointer<EditorViewModel> viewModel_;
};
