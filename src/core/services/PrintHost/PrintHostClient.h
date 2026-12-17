#pragma once

// 5.2 Print Host batch B: async Qt Network print-host clients.
//
// Upstream anchor: Utils/PrintHost.hpp (the polymorphic PrintHost surface)
// with Utils/{OctoPrint,Repetier,Obico}.cpp as the first real clients
// (D1). The upstream clients run curl perform_sync under wxBusyCursor --
// the Qt port is fully asynchronous (caller-provided QNetworkAccessManager,
// callbacks, no nested QEventLoop) per the core-architecture rule that the
// main thread must never block on I/O.
//
// Message semantics stay byte-anchored to upstream:
//   - formatPrintHostError mirrors PrintHost::format_error
//     (PrintHost.cpp:199-217): "HTTP %u: %s" for an HTTP-status failure,
//     dedicated timeout / DNS / connection-reset texts otherwise.
//   - The per-host test/upload validation and form fields mirror the
//     corresponding Utils/<Host>.cpp sections (cited per line in the
//     client implementations).
// D3: this subsystem stays separate from IDeviceDataPlane /
// MoonrakerDeviceService (upstream keeps the device roster and the
// preset-driven print host as two independent stacks).

#include <QByteArray>
#include <QNetworkReply> // QNetworkReply::NetworkError parameter type
#include <QObject>
#include <QPointer>
#include <QString>
#include <atomic>
#include <functional>
#include <memory>

#include "core/services/PrintHost/PrintHostCapabilities.h"

class QNetworkAccessManager;
class QNetworkReply;
class QNetworkRequest;
class QSslConfiguration;
class QHttpMultiPart;

namespace OWzx
{
class SliceOutput;

// ── Shared value types ─────────────────────────────────────────────────────

struct PrintHostConfig
{
  QString url;      // print_host
  QString apiKey;   // printhost_apikey
  QString user;     // printhost_user (digest/basic hosts)
  QString password; // printhost_password
  QString caFile;   // printhost_cafile
  QString port;     // printhost_port (Repetier printer slug / Obico id)
};

struct PrintHostUploadRequest
{
  bool use3mf = false;
  QString sourcePath;   // local file to send
  QString uploadPath;   // target path on the host (recent prefix + filename)
  QString group;        // Repetier model group
  unsigned postAction = PostActionNone; // PrintHostPostAction bitmask
  int plateIndex = 0;   // 1-based, only sent for multi-plate 3mf uploads
  bool removeSource = false; // delete sourcePath when the job settles
  bool switchToDeviceTab = false; // queue bookkeeping (upstream
                                  // switch_to_device_tab)
};

struct PrintHostTestOutcome
{
  bool ok = false;
  QString message; // get_test_ok_msg / get_test_failed_msg text
};

// One queued upload (the PrintHostJob analog of the upstream queue).
struct PrintHostJob
{
  PrintHostType hostType = PrintHostType::OctoPrint;
  PrintHostConfig config;
  PrintHostUploadRequest upload;
  // Only populated when borrowing a file owned by the slicer.
  std::shared_ptr<const SliceOutput> sourceOutput;
};

// Callback bundle for an upload session (upstream ProgressFn / completion /
// ErrorFn / the cancel channel). Exactly one terminal callback fires.
struct PrintHostUploadCallbacks
{
  std::function<void(int percent)> onProgress; // deduplicated 0..100
  std::function<void()> onFinished;            // HTTP-level success
  std::function<void(const QString &error)> onError;
  std::function<void()> onCancelled;
  // Shared with the pre-test and multipart replies until the last reader exits.
  std::shared_ptr<const SliceOutput> sourceOutput = {};
};

// ── Upload session handle ──────────────────────────────────────────────────

// An upload has two async stages (the upstream pre-test GET, then the
// multipart POST), so cancel() must reach whichever stage is in flight.
// The handle owns the abort: the queue (or a test) calls cancel() and the
// client routes the aborted reply to onCancelled -- never to
// finished/error.
class PrintHostUploadHandle : public QObject
{
  Q_OBJECT
public:
  explicit PrintHostUploadHandle(QObject *parent = nullptr);

  void cancel();
  bool isCancelled() const { return m_cancelled.load(); }

  // Internal: the clients attach the in-flight reply of the active stage.
  void attachReply(QNetworkReply *reply);

private:
  std::atomic_bool m_cancelled { false };
  QPointer<QNetworkReply> m_reply;
};

// ── Shared helpers (upstream Utils/PrintHost.cpp) ──────────────────────────

// OctoPrint::make_url / Repetier::make_url / Obico::make_url
// (OctoPrint.cpp:517-528): an explicit http(s) scheme is kept (a trailing
// slash on the base is tolerated), anything else gets http:// prepended.
QString makeHostUrl(const QString &base, const QString &path);

// PrintHost::format_error (PrintHost.cpp:199-217). A non-zero HTTP status
// formats as "HTTP %u: <body>"; transport failures map Qt's error codes to
// the three dedicated upstream texts (timeout / unresolvable host /
// interrupted transfer) and everything else passes the Qt error string
// through.
QString formatPrintHostError(unsigned httpStatus, const QString &body,
                             QNetworkReply::NetworkError netErr,
                             const QString &netErrString);

// PrintHost::get_err_code_from_body (PrintHost.cpp:188-198): the JSON
// body's integer "err" field, 0 when absent, -1 when the body is not valid
// JSON.
int printHostErrCodeFromBody(const QByteArray &body);

// printhost_cafile handling: loads the PEM/DER certificates from `caFile`
// into the request's QSslConfiguration. Returns false (with `caError` set)
// when the file cannot be read or carries no certificate -- the failure is
// surfaced, never silently ignored.
bool applyPrintHostCaFile(QNetworkRequest *request, const QString &caFile,
                          QString *caError = nullptr);

// ── Client interface + factory ─────────────────────────────────────────────

class PrintHostClient
{
public:
  virtual ~PrintHostClient() = default;

  virtual PrintHostType type() const = 0;

  // Upstream PrintHost::test: the per-host validation (version text /
  // software field) with get_test_ok_msg / get_test_failed_msg composed in
  // `outcome.message`.
  void test(QNetworkAccessManager *nam,
            std::function<void(const PrintHostTestOutcome &)> onDone) const;

  // Upstream PrintHost::get_printers (Repetier printer/list slugs, Obico
  // "name [id]" rows). Default: honestly unsupported.
  virtual void fetchPrinters(QNetworkAccessManager *nam,
                             std::function<void(const QStringList &roster,
                                                const QString &error)> onDone) const;

  // Upstream PrintHost::get_groups (Repetier listModelGroups). Default: an
  // empty list, no error (no group UI for the host).
  virtual void fetchGroups(QNetworkAccessManager *nam,
                           std::function<void(const QStringList &groups,
                                              const QString &error)> onDone) const;

  // Upstream PrintHost::upload with the upstream pre-test stage: the
  // returned handle lets the caller cancel during BOTH stages. The handle
  // is caller-owned (delete after the terminal callback fired); exactly one
  // terminal callback (finished / error / cancelled) ever fires.
  virtual PrintHostUploadHandle *upload(QNetworkAccessManager *nam,
                                        const PrintHostUploadRequest &req,
                                        const PrintHostUploadCallbacks &callbacks) const = 0;

  // D1 rollout gate (mirrors PrintHostCapabilities::implemented).
  bool implemented() const;

protected:
  explicit PrintHostClient(const PrintHostConfig &config) : m_config(config) {}

  const PrintHostConfig &config() const { return m_config; }

  // Upstream PrintHost::test with an optional session handle: `handle`
  // (when non-null) ties the probe reply to an upload session so a cancel
  // during the pre-test stage aborts it (the upload implementations pass
  // their handle; the public test() passes nullptr).
  virtual void runTest(QNetworkAccessManager *nam,
                       PrintHostUploadHandle *handle,
                       std::function<void(const PrintHostTestOutcome &)> onDone) const = 0;

  // Per-host auth (set_auth): headers on the request + the optional CA
  // configuration merged into `ssl` when the caller manages TLS itself.
  virtual void applyAuth(QNetworkRequest *request, QSslConfiguration *ssl) const = 0;

  // Shared async GET: applies auth + the configured CA, splits the outcome
  // the upstream Http layer does (2xx/304 complete vs >=400 error with body
  // vs transport error) and delivers (ok, status, body, formattedError).
  void requestGet(QNetworkAccessManager *nam, const QUrl &url,
                  const std::function<void(bool ok, unsigned status,
                                           const QByteArray &body,
                                           const QString &error)> &onDone,
                  PrintHostUploadHandle *handle) const;

  // Shared multipart POST stage (the upstream on_error/on_progress/
  // on_complete wiring): deduplicated integer progress, cancel routing
  // (aborted reply -> onCancelled, never finished/error), HTTP >= 400 ->
  // onError(formatPrintHostError), 2xx -> onFinished exactly once.
  void requestPostMultiPart(QNetworkAccessManager *nam, const QUrl &url,
                            QHttpMultiPart *multiPart,
                            PrintHostUploadHandle *handle,
                            const PrintHostUploadCallbacks &callbacks) const;

  PrintHostConfig m_config;
};

// Factory (PrintHost::get_print_host shape): the real client for an
// implemented host, nullptr for a host whose client has not landed yet.
// Shared ownership on purpose: an upload session runs TWO async stages on
// the client (pre-test GET then multipart POST), so the queue keeps the
// client alive until the terminal callback fired.
std::shared_ptr<PrintHostClient> createPrintHostClient(PrintHostType type,
                                                       const PrintHostConfig &config);

} // namespace OWzx
