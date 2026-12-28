#pragma once

// 5.2 Print Host batch D: the remaining five async clients, closing the
// 17/17 upstream host parity.
//
// Upstream anchors (pinned OrcaSlicer 40c05129, src/slic3r/Utils/):
//   Ultimaker.cpp    -- HTTP digest auth (:120-124), test (:53-102,
//                       GET api/v1/system/variant + the auth chain), the
//                       RRF/DSF connect (:516-563), the rrf print_job POST
//                       (:475-495) / dsf machine-file PUT, start_print
//                       (:635-664) and the rr_disconnect (:565-580).
//   Flashforge.cpp   -- the local-API branch (serialNumber+checkCode ->
//                       POST :8898/detail test :512-516, POST
//                       :8898/uploadGcode multipart :594-656) and the
//                       serial TCPConsole branch (:347-364 test, connect
//                       :382-409, the M28/chunks/M29 upload :428-510, the
//                       M23 start :411-426).
//   ElegooLink.cpp   -- the OctoPrint-first Other probe with the SDCP
//                       fallback (:465-484 / :655-721), the SDCP chunked
//                       multipart upload (:727-890) with the WebSocket
//                       start print (:1095-1230), and the CC2 token path
//                       (:486-524 test, :892-1030 the PUT chunk upload).
//   SimplyPrint.cpp  -- the Bearer OAuth token (:114), the TokenInfo test
//                       (:282-303), the TempUpload multipart (:305-369) and
//                       the >100MB ChunkReceive chain (:371-502).
//   3DPrinterOS.cpp  -- the session-form posts (:629-658), the
//                       check_session test (:573-590), the projects /
//                       printer-types lookups (:660-673), the apiglobal
//                       upload + file_update chain (:381-524) and the
//                       quickprint browser open (:517-520).
//
// The clients are fully asynchronous (shared PrintHostClient plumbing, no
// nested QEventLoop) and stay byte-anchored to the pinned sources. Where the
// Qt pipeline carries no counterpart for an upstream config field
// (printer_model, flashforge_serial_number, the OAuth refresh token, the
// 3DPrinterOS upload-options dialog) the honest default is used and the
// divergence is cited at the branch.
#include "core/services/PrintHost/PrintHostClient.h"

class QUrl;

namespace OWzx
{

// ── UltiMaker ──────────────────────────────────────────────────────────────

class UltiMakerHostClient final : public PrintHostClient
{
public:
  explicit UltiMakerHostClient(const PrintHostConfig &config)
      : PrintHostClient(config)
  {}

  PrintHostType type() const override { return PrintHostType::UltiMaker; }

  PrintHostUploadHandle *upload(QNetworkAccessManager *nam,
                                const PrintHostUploadRequest &req,
                                const PrintHostUploadCallbacks &callbacks) const override;

protected:
  // test (:53-102): the system-variant GET plus the async auth chain.
  void runTest(QNetworkAccessManager *nam, PrintHostUploadHandle *handle,
               std::function<void(const PrintHostTestOutcome &)> onDone) const override;
  // set_auth (:120-124): HTTP digest over the NAM authenticationRequired
  // signal (the Qt answer to http.auth_digest, same as the PrusaLink
  // digest branch).
  void applyAuth(QNetworkRequest *request, QSslConfiguration *ssl) const override;

private:
  enum class ConnectionType
  {
    Rrf,
    Dsf,
    Error,
  };

  // Wires the digest credentials on the NAM for the session (no-op without
  // a user; the request itself never carries an auth header). Returns the
  // auth context object so handle-less test() calls can dispose of it on
  // completion.
  QObject *wireDigestAuth(QNetworkAccessManager *nam, PrintHostUploadHandle *handle) const;
  // connect (:516-563): GET api/v1/printer/status, the body err code
  // decides (0 -> rrf, 1 -> wrong password, 2 -> no resources); a transport
  // failure retries once for the DSF probe.
  void connectToPrinter(QNetworkAccessManager *nam, PrintHostUploadHandle *handle,
                        const std::function<void(ConnectionType, const QString &)> &onDone) const;
  // disconnect (:565-580): rr_disconnect, rrf only, errors ignored.
  void disconnectFromPrinter(QNetworkAccessManager *nam, ConnectionType type) const;
  // start_print (:635-664): dsf POST machine/code with the M32 body, rrf
  // GET rr_gcode with the M32 query.
  void startPrint(QNetworkAccessManager *nam, const QString &filename,
                  ConnectionType type,
                  const std::function<void(bool, const QString &)> &onDone) const;
  // test_auth (:315-349): the auth/check -> auth/verify probe chain.
  void runAuthChain(QNetworkAccessManager *nam,
                    const std::function<void(bool, const QString &)> &onDone) const;
};

// ── Flashforge ─────────────────────────────────────────────────────────────

// Not final: the serial-number / console-port / local-API-port seams are
// virtual so the loopback tests can exercise both branches (production keeps
// the upstream ports 8899/8898 and the config-driven serial number).
class FlashforgeHostClient : public PrintHostClient
{
public:
  explicit FlashforgeHostClient(const PrintHostConfig &config)
      : PrintHostClient(config)
  {}

  PrintHostType type() const override { return PrintHostType::Flashforge; }

  PrintHostUploadHandle *upload(QNetworkAccessManager *nam,
                                const PrintHostUploadRequest &req,
                                const PrintHostUploadCallbacks &callbacks) const override;

protected:
  // test (:347-364): the local-API detail POST, or the ~M601 S1 console
  // probe when no serial/checkCode pair is configured.
  void runTest(QNetworkAccessManager *nam, PrintHostUploadHandle *handle,
               std::function<void(const PrintHostTestOutcome &)> onDone) const override;
  // The local API wires header-based auth per request (serialNumber /
  // checkCode); the serial console wires none.
  void applyAuth(QNetworkRequest *request, QSslConfiguration *ssl) const override;

private:
  // flashforge_serial_number (Flashforge.cpp:233): empty in the Qt pipeline
  // -> the serial console branch is the default (upstream takes the same
  // branch when the serial number is empty).
  virtual QString serialNumber() const { return QString(); }
  // m_console_port "8899" (:228).
  virtual QString consolePort() const { return QStringLiteral("8899"); }
  // make_http_url port "8898" (:678-681).
  virtual QString localApiPort() const { return QStringLiteral("8898"); }

  bool localApiMode() const;
  // upload_local_api (:594-656): the header-annotated uploadGcode POST.
  void uploadLocalApi(QNetworkAccessManager *nam, const PrintHostUploadRequest &req,
                      PrintHostUploadHandle *handle,
                      const PrintHostUploadCallbacks &callbacks,
                      const std::shared_ptr<PrintHostUploadSession> &session) const;
  // upload (:428-510) serial branch: connect, M28, the 4096-byte data
  // chunks, M29, then the M23 start.
  void uploadSerial(QNetworkAccessManager *nam, const PrintHostUploadRequest &req,
                    PrintHostUploadHandle *handle,
                    const std::shared_ptr<PrintHostUploadSession> &session) const;
  // connect (:382-409): the M601/M115/M650|M640/M119 console sequence.
  void consoleConnect(const QString &consoleHost, const QString &port,
                      const std::function<void(bool, const QString &)> &onDone) const;
  // The telnet-like TCPConsole run (Flashforge commands carry their own
  // \r\n; Data entries stream without waiting for the ok line). The wait
  // and delay lists run parallel to `commands` (the per-entry pre-send
  // delay stands in for the upstream set_tcp_queue_delay pause).
  void runConsole(const QString &consoleHost, const QString &port,
                  const QStringList &commands, const QList<bool> &waitForOk,
                  const QList<int> &delayBeforeEntryMs,
                  const std::function<void(bool, const QString &)> &onDone) const;
  void runConsoleBytes(const QString &consoleHost, const QString &port,
                       const QVector<QByteArray> &payloads,
                       const QList<bool> &waitForOk,
                       const QList<bool> &appendNewline,
                       const QList<int> &delayBeforeEntryMs,
                       const std::function<void(bool, const QString &)> &onDone) const;
};

// ── ElegooLink ─────────────────────────────────────────────────────────────

// Not final: the printer-model and WebSocket-port seams are virtual so the
// loopback tests can drive the CC / CC2 branches (production keeps port
// 3030 and the preset-driven model, which the Qt pipeline does not carry).
class ElegooLinkHostClient : public PrintHostClient
{
public:
  explicit ElegooLinkHostClient(const PrintHostConfig &config)
      : PrintHostClient(config)
  {}

  PrintHostType type() const override { return PrintHostType::ElegooLink; }

  PrintHostUploadHandle *upload(QNetworkAccessManager *nam,
                                const PrintHostUploadRequest &req,
                                const PrintHostUploadCallbacks &callbacks) const override;

  // classify_printer_model (:136-146): the branch key shared with the
  // file-local probes.
  enum class PrinterKind
  {
    Other,
    Cc,
    Cc2,
  };

protected:
  // test (:465-484): the OctoPrint probe with the SDCP fallback for the
  // Other class, the SDCP root probe for CC, the CC2 token info for CC2.
  void runTest(QNetworkAccessManager *nam, PrintHostUploadHandle *handle,
               std::function<void(const PrintHostTestOutcome &)> onDone) const override;
  // set_auth (inherited OctoPrint X-Api-Key); the CC2 branch sends only the
  // X-Token header (elegoo_cc2_test wires no set_auth upstream).
  void applyAuth(QNetworkRequest *request, QSslConfiguration *ssl) const override;

private:
  // printer_model (ElegooLink.cpp:334): the Qt pipeline carries no model ->
  // Other (the OctoPrint-first probe with the SDCP fallback).
  virtual QString printerModel() const { return QString(); }
  // The SDCP WebSocket port 3030 (loopUpload :856-859).
  virtual QString webSocketPort() const { return QStringLiteral("3030"); }

  PrinterKind printerKind() const;
  QString cc2Token() const;
  // elegoo_test (:428-464): the root GET must mention ELEGOO.
  void runSdcpProbe(QNetworkAccessManager *nam, PrintHostUploadHandle *handle,
                    const std::function<void(bool, const QString &)> &onDone) const;
  // elegoo_cc2_test (:486-524): the system/info token probe.
  void runCc2Probe(QNetworkAccessManager *nam, PrintHostUploadHandle *handle,
                   const std::function<void(bool, const QString &)> &onDone) const;
  // The OctoPrint api/version probe (validate_version_text always passes
  // for ElegooLink, :723-726).
  void runOctoProbe(QNetworkAccessManager *nam, PrintHostUploadHandle *handle,
                    const std::function<void(bool, const QString &)> &onDone) const;
  // The OctoPrint upload stage (:660-662 -> upload_after_test_with_host):
  // POST api/files/local with the print / path / file fields.
  void octoUpload(QNetworkAccessManager *nam, const PrintHostUploadRequest &req,
                  PrintHostUploadHandle *handle,
                  const PrintHostUploadCallbacks &callbacks,
                  const std::shared_ptr<PrintHostUploadSession> &session) const;
  // loopUpload (:797-890): the 1MB chunked multipart + the WebSocket start.
  void sdcpUpload(QNetworkAccessManager *nam, const PrintHostUploadRequest &req,
                  PrintHostUploadHandle *handle,
                  const PrintHostUploadCallbacks &callbacks,
                  const std::shared_ptr<PrintHostUploadSession> &session) const;
  // loopUploadCC2 (:967-1030): the PUT chunk upload (no start print).
  void cc2Upload(QNetworkAccessManager *nam, const PrintHostUploadRequest &req,
                 PrintHostUploadHandle *handle,
                 const PrintHostUploadCallbacks &callbacks,
                 const std::shared_ptr<PrintHostUploadSession> &session) const;
  // print (:1095-1230) + checkResult (:1232-1308): the SDCP WebSocket chain.
  void startPrintViaWebSocket(const QString &filename,
                              PrintHostUploadHandle *handle,
                              const std::shared_ptr<PrintHostUploadSession> &session) const;
};

// ── SimplyPrint ────────────────────────────────────────────────────────────

// Not final: the cloud base URLs and the panel-open seam are virtual so the
// loopback tests can drive them (production keeps the upstream constants).
class SimplyPrintHostClient : public PrintHostClient
{
public:
  explicit SimplyPrintHostClient(const PrintHostConfig &config)
      : PrintHostClient(config)
  {}

  PrintHostType type() const override { return PrintHostType::SimplyPrint; }

  PrintHostUploadHandle *upload(QNetworkAccessManager *nam,
                                const PrintHostUploadRequest &req,
                                const PrintHostUploadCallbacks &callbacks) const override;

protected:
  // test (:282-303): GET oauth2/TokenInfo with the Bearer token.
  void runTest(QNetworkAccessManager *nam, PrintHostUploadHandle *handle,
               std::function<void(const PrintHostTestOutcome &)> onDone) const override;
  // set_auth (:114): Authorization: Bearer <access token> (the config
  // apiKey carries the linked account token).
  void applyAuth(QNetworkRequest *request, QSslConfiguration *ssl) const override;

private:
  // URL_BASE_API "https://api.simplyprint.io" (:52).
  virtual QString apiBaseUrl() const { return QStringLiteral("https://api.simplyprint.io"); }
  // URL_BASE_HOME "https://simplyprint.io" (:49).
  virtual QString homeBaseUrl() const { return QStringLiteral("https://simplyprint.io"); }
  // The post-upload QueuePrint step (:346-359): open the panel import URL
  // (QDesktopServices in production; the tests record it).
  virtual void openImportUrl(const QUrl &url) const;

  // do_temp_upload (:305-369): the TempUpload multipart + the uuid parse.
  void tempUpload(QNetworkAccessManager *nam, const PrintHostUploadRequest &req,
                  const QString &chunkId, PrintHostUploadHandle *handle,
                  const PrintHostUploadCallbacks &callbacks,
                  const std::shared_ptr<PrintHostUploadSession> &session) const;
  // do_chunk_upload (:371-502): the ChunkReceive chain for >100MB files.
  void chunkUpload(QNetworkAccessManager *nam, const PrintHostUploadRequest &req,
                   const QString &filename, qint64 fileSize,
                   PrintHostUploadHandle *handle,
                   const PrintHostUploadCallbacks &callbacks,
                   const std::shared_ptr<PrintHostUploadSession> &session) const;
};

// ── 3DPrinterOS ────────────────────────────────────────────────────────────

// Not final: the browser-open seam is virtual so the loopback test can
// record the quickprint URL (production opens the default browser).
class ThreeDPrinterOSHostClient : public PrintHostClient
{
public:
  explicit ThreeDPrinterOSHostClient(const PrintHostConfig &config)
      : PrintHostClient(config)
  {}

  PrintHostType type() const override { return PrintHostType::ThreeDPrinterOS; }

  PrintHostUploadHandle *upload(QNetworkAccessManager *nam,
                                const PrintHostUploadRequest &req,
                                const PrintHostUploadCallbacks &callbacks) const override;

protected:
  // test (:328-331): the check_session form post.
  void runTest(QNetworkAccessManager *nam, PrintHostUploadHandle *handle,
               std::function<void(const PrintHostTestOutcome &)> onDone) const override;
  // The session key rides the form bodies; no auth headers (upstream
  // send_form wires none).
  void applyAuth(QNetworkRequest *request, QSslConfiguration *ssl) const override;

private:
  // make_url (:536-547): an explicit scheme is kept, anything else gets
  // https:// (unlike the LAN hosts, which default to http://).
  QUrl makeUrl(const QString &path) const;
  // send_form (:629-658): the raw-body POST with the JSON answer split.
  void postForm(QNetworkAccessManager *nam, const QString &path,
                const QString &body,
                const std::function<void(bool ok, const QByteArray &body,
                                         const QString &error)> &onDone,
                PrintHostUploadHandle *handle) const;
  // check_session (:573-590).
  void checkSession(QNetworkAccessManager *nam, PrintHostUploadHandle *handle,
                    const std::function<void(bool, const QString &)> &onDone) const;
  // The browser open for the StartPrint quickprint step (:517-520).
  virtual void openExternalUrl(const QUrl &url) const;
};

} // namespace OWzx
