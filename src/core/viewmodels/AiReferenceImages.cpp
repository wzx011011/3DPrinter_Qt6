// Reference images are a transient composer draft. Only small thumbnails cross QML.
#include "AiViewModel.h"

#include <QBuffer>
#include <QClipboard>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QGuiApplication>
#include <QImageReader>
#include <QMimeData>
#include <QPainter>
#include <QtConcurrentRun>

namespace {
constexpr qint64 maxFileBytes = 20 * 1024 * 1024;
constexpr qsizetype maxEncodedBytes = 12 * 1024 * 1024;

bool validSize(QSize size) {
  return !size.isEmpty() && size.width() <= 12000 && size.height() <= 12000
      && qint64(size.width()) * size.height() <= 40000000;
}

QImage readLocalImage(const QUrl &url) {
  if (!url.isLocalFile() || !url.host().isEmpty())
    return {};
  QFile file(url.toLocalFile());
  const QFileInfo info(file);
  if (!info.isFile() || info.size() > maxFileBytes || !file.open(QIODevice::ReadOnly))
    return {};
  QBuffer buffer;
  buffer.setData(file.read(maxFileBytes + 1));
  if (buffer.size() > maxFileBytes || !buffer.open(QIODevice::ReadOnly))
    return {};
  QImageReader reader(&buffer);
  reader.setDecideFormatFromContent(true);
  static const QList<QByteArray> rasterFormats = {
      "jpeg", "png", "webp", "bmp", "gif", "heic", "heif", "tiff", "avif"};
  if (!rasterFormats.contains(reader.format().toLower()) || !validSize(reader.size()))
    return {};
  reader.setAutoTransform(true);
  if (reader.supportsOption(QImageIOHandler::ScaledSize) && qMax(reader.size().width(), reader.size().height()) > 1536)
    reader.setScaledSize(reader.size().scaled(1536, 1536, Qt::KeepAspectRatio));
  return reader.read();
}

QString encodePng(const QImage &pixels) {
  QBuffer png;
  if (!png.open(QIODevice::WriteOnly) || !pixels.save(&png, "PNG"))
    return {};
  return QString::fromLatin1(png.data().toBase64());
}

struct Batch {
  QList<OWzx::NativeAiAgentRuntime::VisualAttachment> images;
  QStringList thumbnails;
};

Batch decodeReferences(const QList<QUrl> &urls, const QImage &clipboard, qsizetype budget) {
  Batch batch;
  for (qsizetype i = 0; i < (urls.isEmpty() ? 1 : urls.size()); ++i) {
    QImage image = urls.isEmpty() ? clipboard : readLocalImage(urls.at(i));
    if (!validSize(image.size()))
      return {};
    image.setDevicePixelRatio(1);
    // A fresh raster drops file metadata, including EXIF, text and GPS tags.
    QSize size = image.size();
    if (qMax(size.width(), size.height()) > 1536)
      size.scale(1536, 1536, Qt::KeepAspectRatio);
    QImage clean(size, QImage::Format_RGB32);
    clean.fill(Qt::white);
    QPainter painter(&clean);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.drawImage(clean.rect(), image);
    painter.end();
    const QString encoded = encodePng(clean);
    const QString thumb = encodePng(clean.scaled(144, 144, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    budget -= encoded.size();
    if (encoded.isEmpty() || thumb.isEmpty() || budget < 0)
      return {};
    batch.images.append({{}, encoded});
    batch.thumbnails.append(QStringLiteral("data:image/png;base64,") + thumb);
  }
  return batch;
}
} // namespace

QString AiViewModel::referenceDestination() const {
  return service_ ? service_->referenceDestination() : QString();
}

bool AiViewModel::referenceFailure(const QString &message) {
  referenceError_ = message;
  emit referencesChanged();
  return false;
}

bool AiViewModel::addReferenceFiles(const QList<QUrl> &urls) {
  return !urls.isEmpty() && prepareReferences(urls, {});
}

bool AiViewModel::pasteReferenceImage() {
  auto *clipboard = QGuiApplication::clipboard();
  const auto *mime = clipboard ? clipboard->mimeData() : nullptr;
  if (!mime)
    return false;
  if (mime->hasUrls() && !mime->urls().isEmpty() && mime->urls().first().isLocalFile())
    addReferenceFiles(mime->urls());
  else if (mime->hasImage())
    prepareReferences({}, clipboard->image());
  else
    return false;
  return true;
}

bool AiViewModel::prepareReferences(const QList<QUrl> &urls, const QImage &clipboardImage) {
  if (referenceLoading_ || busy() || !enabled_ || !available())
    return false;
  if (!referenceCapable())
    return referenceFailure(tr("请先选择 Codex CLI 或支持图片的 HTTP 模型。"));
  if (referenceAttachments_.size() + qMax<qsizetype>(1, urls.size()) > 4)
    return referenceFailure(tr("一次最多添加 4 张参考图。"));

  qsizetype budget = maxEncodedBytes;
  for (const auto &attachment : std::as_const(referenceAttachments_))
    budget -= attachment.base64Png.size();
  const auto generation = ++referenceGeneration_;
  auto *watcher = new QFutureWatcher<Batch>(this);
  connect(watcher, &QFutureWatcher<Batch>::finished, this, [this, generation, watcher] {
    watcher->deleteLater();
    if (generation != referenceGeneration_)
      return;
    referenceLoading_ = false;
    const auto batch = watcher->result();
    if (batch.images.isEmpty()) {
      referenceFailure(tr("无法读取参考图。请选择较小的本机图片（每张不超过 20 MB）。"));
      return;
    }
    referenceAttachments_.append(batch.images);
    referenceThumbnails_.append(batch.thumbnails);
    emit referencesChanged();
  });
  referenceError_.clear();
  referenceLoading_ = true;
  watcher->setFuture(QtConcurrent::run(decodeReferences, urls, clipboardImage, budget));
  emit referencesChanged();
  return true;
}

void AiViewModel::removeReferenceImage(int index) {
  if (index < 0 || index >= referenceAttachments_.size())
    return;
  referenceAttachments_.removeAt(index);
  referenceThumbnails_.removeAt(index);
  referenceError_.clear();
  emit referencesChanged();
}

void AiViewModel::clearReferenceImages() {
  ++referenceGeneration_;
  referenceLoading_ = false;
  referenceAttachments_.clear();
  referenceThumbnails_.clear();
  referenceError_.clear();
  emit referencesChanged();
}

bool AiViewModel::sendReferenceMessage(const QString &text) {
  const QString prompt = text.trimmed();
  if (!enabled_ || !available() || busy() || !referenceCapable() || prompt.isEmpty()
      || referenceLoading_ || !referenceError_.isEmpty() || referenceAttachments_.isEmpty())
    return false;
  const auto generation = referenceGeneration_;
  const auto images = referenceAttachments_;
  appendEntry({{"kind", "user"}, {"text", tr("%1\n（建模参考图 %2 张）").arg(prompt).arg(images.size())}});
  if (generation != referenceGeneration_ || !service_->sendReferenceMessage(prompt, images))
    return false;
  clearReferenceImages();
  return true;
}
