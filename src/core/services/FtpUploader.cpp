#include "FtpUploader.h"

#include <QFile>
#include <QFileInfo>
#include <QtConcurrentRun>
#include <QUrl>

// libcurl C 头文件（必须先于 Qt 头文件包含以避免宏冲突，但这里 .h 已先 include Qt，
// 所以 undef 可能的冲突宏）
#include <curl/curl.h>

FtpUploader::FtpUploader(QObject *parent)
    : QObject(parent)
{
  // libcurl 全局初始化（线程安全的一次性调用）
  static const auto initialized = curl_global_init(CURL_GLOBAL_DEFAULT);
  Q_UNUSED(initialized);
}

FtpUploader::~FtpUploader()
{
  cancel();
}

namespace {
QString encodeFtpRemotePath(const QString &remotePath)
{
  const QStringList segments = remotePath.split(QLatin1Char('/'), Qt::KeepEmptyParts);
  QStringList encoded;
  encoded.reserve(segments.size());
  for (const QString &segment : segments) {
    if (segment.isEmpty())
      encoded.push_back(QString());
    else
      encoded.push_back(QString::fromLatin1(QUrl::toPercentEncoding(segment.toUtf8())));
  }
  return encoded.join(QLatin1Char('/'));
}
} // namespace

QString FtpUploader::buildFtpUrl(const QString &host, int port,
                                 const QString &accessCode,
                                 const QString &remotePath)
{
  // Legacy URL format kept for existing callers; remotePath is percent-encoded per segment.
  const QString encodedCode = QString::fromUtf8(
      QUrl::toPercentEncoding(accessCode, QByteArray(), QByteArrayLiteral("/")));
  return QStringLiteral("ftp://bblp:") + encodedCode + QStringLiteral("@")
         + host + QStringLiteral(":") + QString::number(port)
         + encodeFtpRemotePath(remotePath);
}

QString FtpUploader::buildCurlUploadUrl(const QString &host, int port,
                                        const QString &remotePath)
{
  // Port 990 uses implicit FTPS (ftps://) so libcurl starts TLS immediately
  // instead of waiting for a plaintext 220 greeting. Credentials are supplied
  // via CURLOPT_USERNAME / CURLOPT_PASSWORD rather than embedded in the URL.
  const QString scheme = (port == 990) ? QStringLiteral("ftps") : QStringLiteral("ftp");
  const QString normalizedPath =
      remotePath.startsWith(QLatin1Char('/')) ? remotePath : (QLatin1Char('/') + remotePath);
  return QStringLiteral("%1://%2:%3%4")
      .arg(scheme, host)
      .arg(port)
      .arg(encodeFtpRemotePath(normalizedPath));
}

namespace {
int progressCallback(void *context, curl_off_t, curl_off_t, curl_off_t total, curl_off_t sent)
{
  auto &promise = *static_cast<QPromise<QString> *>(context);
  if (promise.isCanceled()) return 1;
  if (total > 0)
    promise.setProgressValue(qBound(0, int(100.0 * sent / total), 100));
  return 0;
}

// libcurl 读取回调（从文件读取数据上传）
static size_t readCallback(char *buffer, size_t size, size_t nitems, void *instream)
{
  auto *file = static_cast<QFile *>(instream);
  if (!file) return 0;
  const auto n = file->read(buffer, size * nitems);
  return n < 0 ? CURL_READFUNC_ABORT : static_cast<size_t>(n);
}

// Only value arguments and the future state cross the thread boundary.
void runUpload(QPromise<QString> &promise, QString url, QString username,
               QString password, QString localPath)
{
  promise.setProgressRange(0, 100);
  if (promise.isCanceled()) return;
  QFile file(localPath);
  if (!file.open(QIODevice::ReadOnly)) {
    promise.addResult(QStringLiteral("cannot open local file: %1").arg(localPath));
    return;
  }
  CURL *curl = curl_easy_init();
  if (!curl) {
    promise.addResult(QStringLiteral("curl_easy_init failed"));
    return;
  }

  const qint64 fileSize = file.size();
  const QByteArray urlUtf8 = url.toUtf8();
  const QByteArray userUtf8 = username.toUtf8();
  const QByteArray passUtf8 = password.toUtf8();

  // Configure FTPS upload with credentials passed via dedicated curl options.
  curl_easy_setopt(curl, CURLOPT_URL, urlUtf8.constData());
  curl_easy_setopt(curl, CURLOPT_USERNAME, userUtf8.constData());
  curl_easy_setopt(curl, CURLOPT_PASSWORD, passUtf8.constData());
  curl_easy_setopt(curl, CURLOPT_UPLOAD, 1L);
  curl_easy_setopt(curl, CURLOPT_READFUNCTION, readCallback);
  curl_easy_setopt(curl, CURLOPT_READDATA, &file);
  curl_easy_setopt(curl, CURLOPT_INFILESIZE_LARGE, (curl_off_t)fileSize);

  // Enforce TLS for both control and data connections (implicit TLS when url uses ftps://).
  curl_easy_setopt(curl, CURLOPT_USE_SSL, CURLUSESSL_ALL);
  curl_easy_setopt(curl, CURLOPT_FTPSSLAUTH, CURLFTPAUTH_SSL);

  // 不验证证书（打印机自签名证书）
  curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
  curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);

  // 超时 + 进度回调
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, 300L);       // 5 分钟超时
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L); // 10s 连接超时
  curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
  curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, progressCallback);
  curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &promise);

  CURLcode res = curl_easy_perform(curl);

  file.close();
  curl_easy_cleanup(curl);

  promise.addResult(res == CURLE_OK ? QString() :
      QStringLiteral("curl error %1: %2").arg(res).arg(QString::fromUtf8(curl_easy_strerror(res))));
}
} // namespace

bool FtpUploader::uploadFile(const QString &host, int port, const QString &accessCode,
                             const QString &localPath, const QString &remotePath)
{
  if (isUploading()) return false;
  if (!QFileInfo(localPath).isFile()) {
    emit uploadFinished(false, QStringLiteral("local file not found: %1").arg(localPath));
    return false;
  }

  cancelRequested_ = false;
  auto *watcher = new QFutureWatcher<QString>(this);
  watcher_ = watcher;
  connect(watcher, &QFutureWatcherBase::progressValueChanged, this, [this](int value) {
    if (!cancelRequested_) emit uploadProgress(value);
  });
  connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
    const QString error = cancelRequested_ || watcher->isCanceled()
        ? QStringLiteral("upload canceled") : watcher->result();
    watcher_ = nullptr;
    watcher->deleteLater();
    emit uploadFinished(error.isEmpty(), error);
  });
  watcher->setFuture(QtConcurrent::run(runUpload,
                                       buildCurlUploadUrl(host, port, remotePath),
                                       QStringLiteral("bblp"), accessCode,
                                       localPath));
  emit uploadStarted();
  return true;
}

void FtpUploader::cancel()
{
  if (watcher_) {
    cancelRequested_ = true;
    watcher_->cancel();
  }
}
