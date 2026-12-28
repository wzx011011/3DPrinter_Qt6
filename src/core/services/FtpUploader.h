#pragma once

#include <QObject>
#include <QString>
#include <QFutureWatcher>

// v2.8 P2-C: Bambu FTPS 上传服务（libcurl 封装）。
// 上传 .gcode 文件到打印机（端口 990 隐式 TLS，用户 bblp，密码=access code）。
// 对齐上游 PrintJob::process 的 FTP 上传阶段（bambu_networking.hpp）。
//
class FtpUploader : public QObject
{
  Q_OBJECT
public:
  explicit FtpUploader(QObject *parent = nullptr);
  ~FtpUploader() override;

  /// 上传文件到 Bambu 打印机（异步，在后台线程执行）。
  /// host: 打印机 IP；port: 通常 990（隐式 TLS）
  /// accessCode: Bambu LAN access code（FTP 密码，用户名固定 bblp）
  /// localPath: 本地 .gcode 文件路径
  /// remotePath: 打印机上的目标路径（如 /mnt/sdcard/test.gcode）
  /// 返回 true 表示上传已启动（结果通过 uploadFinished 信号通知）。
  bool uploadFile(const QString &host, int port, const QString &accessCode,
                  const QString &localPath, const QString &remotePath);

  /// 是否正在上传
  bool isUploading() const { return watcher_ != nullptr; }

  /// 取消上传
  void cancel();

  /// 构造 Bambu FTP URL（供测试断言，不实际连接）
  /// 格式：ftp://bblp:<accessCode>@<host>:<port><remotePath>
  static QString buildFtpUrl(const QString &host, int port,
                             const QString &accessCode,
                             const QString &remotePath);
  /// Build the libcurl upload URL (uses ftps:// for implicit TLS on port 990,
  /// percent-encodes remotePath per segment, and omits credentials so they are
  /// passed via CURLOPT_USERNAME / CURLOPT_PASSWORD).
  static QString buildCurlUploadUrl(const QString &host, int port,
                                    const QString &remotePath);

signals:
  void uploadProgress(int percent);
  void uploadFinished(bool success, const QString &error);
  void uploadStarted();

private:
  QFutureWatcher<QString> *watcher_ = nullptr;
  bool cancelRequested_ = false;
};
