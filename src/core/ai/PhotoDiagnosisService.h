#pragma once

// PhotoDiagnosisService — OWzx-only print-failure photo troubleshoot backend
// (decision record: docs/ai-control.md, "打印失败照片排障" section).
//
// One user-selected photo + a fixed structured-diagnosis prompt -> ONE
// non-agent, non-streaming vision request against the SAME endpoint
// configuration as NativeAiAgentRuntime (Anthropic-compatible or
// OpenAI-compatible; local CLI protocols are honestly refused: their text
// transport cannot carry image data).
//
// Contract boundaries:
//   - The service NEVER mutates scene, config, slicing or device state. The
//     model may only PROPOSE parameter changes; applying them is the user's
//     explicit confirmation-card decision (AiViewModel "slice_doctor" card,
//     routed through the same set_config_value pipeline).
//   - Findings the model cannot confirm from the photo alone must be
//     reported as needs_more_data items (G-code / device data / extra photos
//     / print history) — enforced by the prompt contract and surfaced as a
//     separate card section, never fetched by this service.
//   - Privacy: the photo is decoded, downscaled (longest side <= 1024 px) and
//     re-encoded to JPEG strictly in memory. Nothing is written to disk,
//     nothing leaves the process before the user confirms the consent card,
//     and tests drive the request through the injected RequestSender hook so
//     no real image is ever sent and no external service is contacted.

#include <QByteArray>
#include <QElapsedTimer>
#include <QList>
#include <QObject>
#include <QPair>
#include <QPointer>
#include <QString>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>

#include <functional>

#include "core/ai/AiSseParsers.h"

class QNetworkAccessManager;
class QNetworkReply;

namespace OWzx {

class PhotoDiagnosisService final : public QObject
{
  Q_OBJECT

public:
  // Mirror of NativeAiAgentRuntime::Config restricted to what a single-shot
  // vision request needs. BackendContext applies the exact same settings.
  struct Config
  {
    QString baseUrl;
    QString apiKey;
    QString model;
    AiApiProtocol protocol = AiApiProtocol::Auto;
  };

  // Honest capability classification driving the photo UI entry and the
  // refusals. CLI text-only transports and rejected endpoints surface as
  // first-class states instead of doomed requests.
  enum class Capability
  {
    VisionReady,    // HTTP backend configured; image support assumed until rejected
    CliTextOnly,    // codex/claude/agy CLI protocol: text transport only
    NotConfigured,  // no usable HTTP backend
    VisionRejected, // endpoint answered 400/422 to an image request this session
  };
  Q_ENUM(Capability)

  // Optional transport hook for deterministic tests (bypasses real network;
  // the fixture responses never carry a real image anywhere).
  using ChunkCallback = std::function<void(const QByteArray &chunk)>;
  using FinishedCallback = std::function<void(int httpStatus, const QString &networkError)>;
  using AbortCallback = std::function<void()>;
  using RequestSender = std::function<AbortCallback(
      const QUrl &url,
      const QList<QPair<QByteArray, QByteArray>> &headers,
      const QByteArray &body,
      ChunkCallback onChunk,
      FinishedCallback onFinished)>;

  explicit PhotoDiagnosisService(QObject *parent = nullptr);
  ~PhotoDiagnosisService() override;

  void configure(const Config &config);
  bool configured() const;
  Capability capability() const;
  // Translated, user-facing reason for a non-VisionReady capability.
  QString capabilityMessage() const;
  // Host the consent card discloses as the submission target ("" when unset).
  QString endpointHost() const;

  // Loads `localFilePath`, downscales and re-encodes in memory. Returns a
  // QML-ready disclosure map: ok / error / fileName / widthPx / heightPx /
  // sentWidthPx / sentHeightPx / payloadBytes / previewUrl (small data-URL
  // thumbnail of the actual encoded payload). The full JPEG payload is kept
  // in memory only and submitted by the next submitDiagnosis().
  QVariantMap preparePhoto(const QString &localFilePath);
  bool hasPreparedPhoto() const { return !m_pendingJpeg.isEmpty(); }

  bool busy() const { return m_busy; }

public slots:
  // Submits the prepared photo with the fixed structured-diagnosis prompt.
  // `note` is an optional free-text context line appended to the prompt text
  // block. Emits diagnosisStarted(), then exactly one of diagnosisFinished()
  // or diagnosisFailed(). Returns false immediately (with a diagnosisFailed
  // for refusal causes) when no photo is prepared, the capability gate
  // refuses, or a request is already in flight.
  bool submitDiagnosis(const QString &note);
  void cancelDiagnosis();

  // Test-only transport injection (same idiom as NativeAiAgentRuntime).
  void setRequestSenderForTest(RequestSender sender) { m_testSender = std::move(sender); }

signals:
  void diagnosisStarted();
  // Structured, QML-ready result: structured(bool) / summary / confidence
  // ("low"|"medium"|"high"|"") / imageFindings(QVariantList of {title, detail,
  // severity}) / moreData(QVariantList of {question, dataType, why}) /
  // parameterChanges(QVariantList of {key, current, suggested, reason}) /
  // limits(QVariantList of QString) / rawText (full reply when the model did
  // not return parseable JSON) / model / elapsedMs.
  void diagnosisFinished(const QVariantMap &result);
  // {kind: "capability"|"network"|"http"|"vision_rejected"|"invalid"|
  //       "cancelled", message, httpStatus, retryable}
  void diagnosisFailed(const QVariantMap &failure);

private:
  AiApiProtocol resolvedProtocol() const;
  QUrl resolvedEndpointUrl() const;
  QByteArray buildRequestPayload(const QString &note) const;
  void handleResponse(int httpStatus, const QString &networkError);
  void emitFailure(const QString &kind, const QString &message, int httpStatus,
                   bool retryable);

  Config m_config;
  QNetworkAccessManager *m_nam = nullptr;
  RequestSender m_testSender;
  QPointer<QNetworkReply> m_activeReply;
  AbortCallback m_activeAbort;
  quint64 m_requestToken = 0;
  bool m_busy = false;
  bool m_visionRejected = false;
  AiApiProtocol m_activeProtocol = AiApiProtocol::Anthropic;
  QByteArray m_responseBody;

  // Prepared in-memory submission payload (cleared by the next preparePhoto).
  QString m_pendingFileName;
  QByteArray m_pendingJpeg;
  QString m_pendingBase64;
  QString m_pendingPreviewUrl;
  int m_pendingSentWidth = 0;
  int m_pendingSentHeight = 0;

  QElapsedTimer m_turnTimer;
};

} // namespace OWzx
