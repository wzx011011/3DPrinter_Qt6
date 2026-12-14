// B5-B: texture-displacement layer thumbnail provider (see the header).
#include "TextureThumbnailProvider.h"

#include "core/viewmodels/EditorViewModel.h"

TextureThumbnailProvider::TextureThumbnailProvider(EditorViewModel *viewModel)
    : QQuickImageProvider(QQuickImageProvider::Image), viewModel_(viewModel)
{}

QImage TextureThumbnailProvider::requestImage(const QString &id, QSize *size,
                                              const QSize &requestedSize)
{
  // id: "<object>_<volume>_<layer>".
  const QStringList parts = id.split(QLatin1Char('_'));
  QImage image;
  if (viewModel_ && parts.size() == 3)
    image = viewModel_->textureLayerThumbnail(parts.at(0).toInt(),
                                              parts.at(1).toInt(),
                                              parts.at(2).toInt());
  if (image.isNull()) {
    // 1x1 transparent placeholder: the dialog draws a "no texture" frame.
    image = QImage(8, 8, QImage::Format_Grayscale8);
    image.fill(64);
  }
  if (requestedSize.isValid() && requestedSize.width() > 0 && requestedSize.height() > 0)
    image = image.scaled(requestedSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
  if (size)
    *size = image.size();
  return image;
}
