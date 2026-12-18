#pragma once

// 5.2 Print Host batch C: the plain-LAN REST host family.
//
// Upstream anchors:
//   AstroBox.cpp       -- test (:37-83, api/version + "api" key +
//                         "AstroBox" text), upload (:98-147, api/files/local
//                         multipart print/path/file), X-Api-Key (:154-161).
//   CrealityPrint.cpp  -- probe_info (:101-143, GET info + Bearer), upload
//                         (:149-205, POST upload/<url-encoded safe name>),
//                         the WebSocket start_print (:672-717, port 9999,
//                         reqGcodeFile listing then the start command).
//   MKS.cpp            -- upload (:64-111, POST /upload?X-Filename=... with
//                         the raw body), test/start_print via the telnet-like
//                         TCPConsole on port 8080 (:39-50 / :120-139).
//   ESP3D.cpp          -- test (:35-51, GET /command?plain=M105), upload
//                         (:60-100, POST /upload_serial with the 8.3 short
//                         name), start_print (:102-142, M23/M24 commands).
//   FlashAir.cpp       -- test (:33-62, command.cgi?op=118), upload
//                         (:77-176, WRITEPROTECT+FTIME prepare, UPDIR dir
//                         select, then the upload.cgi POST; every answer
//                         must contain SUCCESS).
#include "core/services/PrintHost/PrintHostClient.h"

class QWebSocket;

namespace OWzx
{

// ── AstroBox ───────────────────────────────────────────────────────────────

class AstroBoxHostClient final : public PrintHostClient
{
public:
  explicit AstroBoxHostClient(const PrintHostConfig &config)
      : PrintHostClient(config)
  {}

  PrintHostType type() const override { return PrintHostType::AstroBox; }

  PrintHostUploadHandle *upload(QNetworkAccessManager *nam,
                                const PrintHostUploadRequest &req,
                                const PrintHostUploadCallbacks &callbacks) const override;

protected:
  void runTest(QNetworkAccessManager *nam, PrintHostUploadHandle *handle,
               std::function<void(const PrintHostTestOutcome &)> onDone) const override;
  void applyAuth(QNetworkRequest *request, QSslConfiguration *ssl) const override;
};

// ── CrealityPrint ──────────────────────────────────────────────────────────

// Not final: the WebSocket-port seam is virtual so the loopback tests can
// bind a random port (production keeps the upstream 9999).
class CrealityPrintHostClient : public PrintHostClient
{
public:
  explicit CrealityPrintHostClient(const PrintHostConfig &config)
      : PrintHostClient(config)
  {}

  PrintHostType type() const override { return PrintHostType::CrealityPrint; }

  PrintHostUploadHandle *upload(QNetworkAccessManager *nam,
                                const PrintHostUploadRequest &req,
                                const PrintHostUploadCallbacks &callbacks) const override;

protected:
  // probe_info (:101-143): GET info with the Bearer header; the transport
  // answer decides (the JSON "model" read is best-effort, :119-129).
  void runTest(QNetworkAccessManager *nam, PrintHostUploadHandle *handle,
               std::function<void(const PrintHostTestOutcome &)> onDone) const override;
  // set_auth (:81-87): Authorization: Bearer <apikey>.
  void applyAuth(QNetworkRequest *request, QSslConfiguration *ssl) const override;

private:
  // safe_filename (:220-226): spaces become underscores.
  static QString safeFilename(const QString &filename);
  // model_supports_multi_color (:499-502) over the file-local CFS-capable
  // model table; the model comes from the cached /info probe.
  static bool modelSupportsMultiColor(const QString &model);
  // The WebSocket port is hardcoded upstream (WsSettings :68, port 9999);
  // the virtual seam exists for the loopback tests only.
  virtual QString webSocketPort() const { return QStringLiteral("9999"); }
  // start_print (:672-717): the WebSocket chain on port 9999 -- connect,
  // ask reqGcodeFile, locate the upload, send the start command, close.
  void startPrintViaWebSocket(const QString &remotePath,
                              PrintHostUploadHandle *handle,
                              const std::shared_ptr<PrintHostUploadSession> &session) const;

  // query_model (:468-475): the m_model cache (upstream mutates the member
  // from a const method).
  mutable QString m_model;
};

// ── MKS ────────────────────────────────────────────────────────────────────

// Not final: the console-port seam is virtual so the loopback tests can
// bind a random port (production keeps the upstream 8080).
class MksHostClient : public PrintHostClient
{
public:
  explicit MksHostClient(const PrintHostConfig &config)
      : PrintHostClient(config)
  {}

  PrintHostType type() const override { return PrintHostType::MKS; }

  PrintHostUploadHandle *upload(QNetworkAccessManager *nam,
                                const PrintHostUploadRequest &req,
                                const PrintHostUploadCallbacks &callbacks) const override;

protected:
  // test (:39-50): the M105 probe over the telnet-like console.
  void runTest(QNetworkAccessManager *nam, PrintHostUploadHandle *handle,
               std::function<void(const PrintHostTestOutcome &)> onDone) const override;
  // MKS sends no auth headers or CA configuration (upstream MKS.cpp wires
  // neither).
  void applyAuth(QNetworkRequest *request, QSslConfiguration *ssl) const override;

private:
  // The console port is hardcoded upstream (MKS.cpp:34, m_console_port
  // "8080"); the virtual seam exists for the loopback tests only.
  virtual QString consolePort() const { return QStringLiteral("8080"); }

  // The TCPConsole sequence (:39-50 / :120-139): send each command, wait
  // for the "ok" done line, timeouts from TCPConsole.hpp set_defaults.
  void runConsoleCommands(const QStringList &commands,
                          const std::function<void(bool ok, const QString &error)> &onDone) const;
};

// ── ESP3D ──────────────────────────────────────────────────────────────────

class Esp3dHostClient final : public PrintHostClient
{
public:
  explicit Esp3dHostClient(const PrintHostConfig &config)
      : PrintHostClient(config)
  {}

  PrintHostType type() const override { return PrintHostType::ESP3D; }

  PrintHostUploadHandle *upload(QNetworkAccessManager *nam,
                                const PrintHostUploadRequest &req,
                                const PrintHostUploadCallbacks &callbacks) const override;

protected:
  void runTest(QNetworkAccessManager *nam, PrintHostUploadHandle *handle,
               std::function<void(const PrintHostTestOutcome &)> onDone) const override;
  // ESP3D wires no auth headers (upstream ESP3D.cpp has no set_auth).
  void applyAuth(QNetworkRequest *request, QSslConfiguration *ssl) const override;

private:
  // format_command (:164-167): http://<host><path>?<arg>=<value>.
  QUrl commandUrl(const QString &value) const;
  // get_short_name (:145-162): the 8.3 filename ESP3D requires.
  static QString shortName(const QString &filename);
};

// ── FlashAir ───────────────────────────────────────────────────────────────

class FlashAirHostClient final : public PrintHostClient
{
public:
  explicit FlashAirHostClient(const PrintHostConfig &config)
      : PrintHostClient(config)
  {}

  PrintHostType type() const override { return PrintHostType::FlashAir; }

  PrintHostUploadHandle *upload(QNetworkAccessManager *nam,
                                const PrintHostUploadRequest &req,
                                const PrintHostUploadCallbacks &callbacks) const override;

protected:
  // test (:33-62): GET command.cgi?op=118, the body must start with "1".
  void runTest(QNetworkAccessManager *nam, PrintHostUploadHandle *handle,
               std::function<void(const PrintHostTestOutcome &)> onDone) const override;
  // FlashAir wires no auth headers (upstream FlashAir.cpp has no set_auth).
  void applyAuth(QNetworkRequest *request, QSslConfiguration *ssl) const override;
};

} // namespace OWzx
