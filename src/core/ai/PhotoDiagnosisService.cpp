#include "core/ai/PhotoDiagnosisService.h"

#include "core/ai/AiCliAdapter.h"
#include "core/ai/AiEndpoint.h"

#include <QBuffer>
#include <QFileInfo>
#include <QHostAddress>
#include <QImage>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPainter>

namespace OWzx
{
namespace
{

// Submission pipeline constants. 1024 px / JPEG q85 keeps a phone photo at a
// size vision endpoints handle well (~100-400 KB) while staying honest about
// what is disclosed on the consent card.
constexpr int kMaxEdgePx = 1024;
constexpr int kPreviewEdgePx = 256;
constexpr int kJpegQuality = 85;
constexpr qint64 kMaxSourceFileBytes = 64 * 1024 * 1024;
constexpr int kMaxSourceEdgePx = 12000;
constexpr int kDiagnosisMaxTokens = 4096;
constexpr int kRequestTimeoutMs = 120000;

// Fixed analysis contract. The model must separate what the photo itself can
// confirm from what needs G-code / device data, and may only PROPOSE config
// changes (never apply anything — application is the user's doctor-card
// decision in AiViewModel, routed through set_config_value).
const char kDiagnosisSystemPrompt[] =
    "你是 3D 打印切片医生的照片分析助手。用户提交一张打印失败或打印缺陷的照片。\n"
    "你只能确认照片中肉眼可见的现象；任何需要切片参数、G-code、设备状态或传感器读数"
    "才能得出的结论，必须归入 needs_more_data，不得臆测。\n"
    "只输出一个 JSON 对象，不要 markdown 代码围栏，不要其他文字，结构：\n"
    "{\"summary\":\"一句话结论\","
    "\"confidence\":\"low|medium|high\","
    "\"image_findings\":[{\"title\":\"缺陷名\",\"detail\":\"照片可见证据\",\"severity\":\"info|warning|critical\"}],"
    "\"needs_more_data\":[{\"question\":\"还需要什么信息\",\"data_type\":\"gcode|device|photo|history\",\"why\":\"为什么需要\"}],"
    "\"parameter_changes\":[{\"key\":\"配置键名\",\"current\":\"当前值（未知填空串）\",\"suggested\":\"建议值\",\"reason\":\"理由\"}],"
    "\"limits\":[\"本次分析的能力边界说明\"]}\n"
    "规则：\n"
    "- image_findings 只描述照片可见证据（如翘边、层纹、拉丝、斑点、粘床失败、支撑塌陷、欠挤出、喷头刮擦、错层）。\n"
    "- needs_more_data 指出确认根因还缺什么：出问题的 G-code 片段、喷嘴/热床温度记录、设备日志或状态、更多角度的照片、同 filaments 的历史打印对比。\n"
    "- parameter_changes 只给保守、可逆的切片参数建议，key 使用常见键名（如 wall_loops、sparse_infill_density、"
    "support_threshold_angle、nozzle_temperature、bed_temperature、layer_height、outer_wall_speed）；"
    "照片无法支撑判断时留空数组，不要编造。\n"
    "- 若照片与 3D 打印无关或无法判断，在 image_findings 说明原因，其余数组为空，confidence 用 low。";

// Display caps keep one model reply from flooding a transcript card.
constexpr int kCapSummary = 400;
constexpr int kCapTitle = 120;
constexpr int kCapDetail = 500;
constexpr int kCapQuestion = 200;
constexpr int kCapReason = 400;
constexpr int kCapValue = 60;
constexpr int kCapLimit = 300;
constexpr int kCapRawText = 8000;
constexpr int kCapNote = 500;
constexpr int kMaxFindings = 12;
constexpr int kMaxMoreData = 12;
constexpr int kMaxParamChanges = 8;
constexpr int kMaxLimits = 6;

QString capped(const QString &text, int cap)
{
  QString t = text.trimmed();
  return t.size() > cap ? t.left(cap) : t;
}

// Pulls the first balanced JSON object out of a model reply, tolerating
// markdown code fences and stray prose around it. String-aware brace
// counting; returns an empty string when no complete object exists.
QString extractBalancedJsonObject(const QString &text)
{
  const qsizetype start = text.indexOf(QLatin1Char('{'));
  if (start < 0)
    return {};
  bool inString = false;
  bool escaped = false;
  int depth = 0;
  for (qsizetype i = start; i < text.size(); ++i) {
    const QChar c = text.at(i);
    if (inString) {
      if (escaped)
        escaped = false;
      else if (c == QLatin1Char('\\'))
        escaped = true;
      else if (c == QLatin1Char('"'))
        inString = false;
      continue;
    }
    if (c == QLatin1Char('"'))
      inString = true;
    else if (c == QLatin1Char('{'))
      ++depth;
    else if (c == QLatin1Char('}')) {
      --depth;
      if (depth == 0)
        return text.mid(start, i - start + 1);
    }
  }
  return {};
}

QVariantList normalizeFindings(const QJsonValue &value)
{
  QVariantList out;
  const QJsonArray arr = value.toArray();
  for (const auto &item : arr) {
    if (!item.isObject() || out.size() >= kMaxFindings)
      continue;
    const QJsonObject obj = item.toObject();
    QString severity = obj.value(QLatin1String("severity")).toString().trimmed().toLower();
    if (severity != QLatin1String("warning") && severity != QLatin1String("critical"))
      severity = QStringLiteral("info");
    QVariantMap finding;
    finding.insert(QStringLiteral("title"),
                   capped(obj.value(QLatin1String("title")).toString(), kCapTitle));
    finding.insert(QStringLiteral("detail"),
                   capped(obj.value(QLatin1String("detail")).toString(), kCapDetail));
    finding.insert(QStringLiteral("severity"), severity);
    // A finding without either a title or an explanation is noise.
    if (finding.value(QStringLiteral("title")).toString().isEmpty()
        && finding.value(QStringLiteral("detail")).toString().isEmpty())
      continue;
    out.append(finding);
  }
  return out;
}

QVariantList normalizeMoreData(const QJsonValue &value)
{
  QVariantList out;
  const QJsonArray arr = value.toArray();
  for (const auto &item : arr) {
    if (!item.isObject() || out.size() >= kMaxMoreData)
      continue;
    const QJsonObject obj = item.toObject();
    QString dataType = obj.value(QLatin1String("data_type")).toString().trimmed().toLower();
    if (dataType != QLatin1String("gcode") && dataType != QLatin1String("device")
        && dataType != QLatin1String("photo") && dataType != QLatin1String("history"))
      dataType = QStringLiteral("other");
    QVariantMap entry;
    entry.insert(QStringLiteral("question"),
                 capped(obj.value(QLatin1String("question")).toString(), kCapQuestion));
    entry.insert(QStringLiteral("dataType"), dataType);
    entry.insert(QStringLiteral("why"),
                 capped(obj.value(QLatin1String("why")).toString(), kCapReason));
    if (entry.value(QStringLiteral("question")).toString().isEmpty())
      continue;
    out.append(entry);
  }
  return out;
}

QVariantList normalizeParameterChanges(const QJsonValue &value)
{
  QVariantList out;
  const QJsonArray arr = value.toArray();
  for (const auto &item : arr) {
    if (!item.isObject() || out.size() >= kMaxParamChanges)
      continue;
    const QJsonObject obj = item.toObject();
    QVariantMap change;
    change.insert(QStringLiteral("key"),
                  capped(obj.value(QLatin1String("key")).toString(), kCapValue));
    change.insert(QStringLiteral("current"),
                  capped(obj.value(QLatin1String("current")).toString(), kCapValue));
    change.insert(QStringLiteral("suggested"),
                  capped(obj.value(QLatin1String("suggested")).toString(), kCapValue));
    change.insert(QStringLiteral("reason"),
                  capped(obj.value(QLatin1String("reason")).toString(), kCapReason));
    // Without a key and a suggested value there is nothing to review on the
    // confirmation card; honest omission beats a dead row.
    if (change.value(QStringLiteral("key")).toString().isEmpty()
        || change.value(QStringLiteral("suggested")).toString().isEmpty())
      continue;
    out.append(change);
  }
  return out;
}

} // namespace

PhotoDiagnosisService::PhotoDiagnosisService(QObject *parent)
    : QObject(parent), m_nam(new QNetworkAccessManager(this))
{
  m_nam->setRedirectPolicy(QNetworkRequest::SameOriginRedirectPolicy);
}

PhotoDiagnosisService::~PhotoDiagnosisService()
{
  ++m_requestToken;
  if (m_activeReply) {
    QNetworkReply *reply = m_activeReply.data();
    m_activeReply.clear();
    reply->disconnect(this);
    reply->abort();
    reply->deleteLater();
  }
}

void PhotoDiagnosisService::configure(const Config &config)
{
  Config next = config;
  next.baseUrl = next.baseUrl.trimmed();
  next.apiKey = next.apiKey.trimmed();
  if (next.model.trimmed().isEmpty())
    next.model = QStringLiteral("glm-5.3-flash");
  m_config = next;
  // A backend (re)configuration is a new session: a previously rejected
  // endpoint may have been swapped for a vision-capable one.
  m_visionRejected = false;
}

bool PhotoDiagnosisService::configured() const
{
  if (isCliProtocol(m_config.protocol))
    return false;
  const QUrl url = aiEndpoint(m_config.baseUrl);
  if (!url.isValid())
    return false;
  if (!m_config.apiKey.isEmpty())
    return true;
  const QString host = url.host();
  return host.compare(QStringLiteral("localhost"), Qt::CaseInsensitive) == 0 ||
         QHostAddress(host).isLoopback();
}

AiApiProtocol PhotoDiagnosisService::resolvedProtocol() const
{
  if (m_config.protocol != AiApiProtocol::Auto)
    return m_config.protocol;
  const QString lower =
      QUrl(m_config.baseUrl, QUrl::StrictMode).toString(QUrl::FullyEncoded).toLower();
  if (lower.contains(QStringLiteral("anthropic"))
      || lower.endsWith(QStringLiteral("/v1/messages")))
    return AiApiProtocol::Anthropic;
  return AiApiProtocol::OpenAi;
}

QUrl PhotoDiagnosisService::resolvedEndpointUrl() const
{
  QUrl url = aiEndpoint(m_config.baseUrl);
  if (!url.isValid())
    return {};
  QString path = url.path(QUrl::FullyEncoded);
  while (path.endsWith(QLatin1Char('/')))
    path.chop(1);
  const bool anthropic = resolvedProtocol() == AiApiProtocol::Anthropic;
  const QString suffix = anthropic ? QStringLiteral("/messages") : QStringLiteral("/chat/completions");
  const QString fullSuffix = QStringLiteral("/v1") + suffix;
  if (!path.endsWith(anthropic ? fullSuffix : suffix, Qt::CaseInsensitive))
    path += path.endsWith(QStringLiteral("/v1"), Qt::CaseInsensitive) ? suffix : fullSuffix;
  url.setPath(path, QUrl::StrictMode);
  return url;
}

PhotoDiagnosisService::Capability PhotoDiagnosisService::capability() const
{
  if (isCliProtocol(m_config.protocol))
    return Capability::CliTextOnly;
  if (!configured())
    return Capability::NotConfigured;
  if (m_visionRejected)
    return Capability::VisionRejected;
  return Capability::VisionReady;
}

QString PhotoDiagnosisService::capabilityMessage() const
{
  switch (capability()) {
  case Capability::CliTextOnly:
    return tr("当前 AI 后端为本机命令行模式（纯文本传输），无法提交照片。"
              "请在偏好设置中改用 HTTP(S) 端点后再试。");
  case Capability::NotConfigured:
    return tr("AI 助手尚未配置可用的 HTTP(S) 端点，无法进行照片分析。");
  case Capability::VisionRejected:
    return tr("该模型端点此前拒绝了图像输入（HTTP 400/422），本次会话内无法进行照片分析。"
              "可在偏好设置中更换模型或端点后重试。");
  case Capability::VisionReady:
    break;
  }
  return {};
}

QString PhotoDiagnosisService::endpointHost() const
{
  const QUrl url = aiEndpoint(m_config.baseUrl);
  return url.isValid() ? url.host() : QString();
}

QVariantMap PhotoDiagnosisService::preparePhoto(const QString &localFilePath)
{
  QVariantMap out;
  out.insert(QStringLiteral("ok"), false);
  out.insert(QStringLiteral("fileName"), QFileInfo(localFilePath).fileName());

  const QFileInfo info(localFilePath);
  if (!info.isFile() || !info.isReadable()) {
    out.insert(QStringLiteral("error"), tr("无法读取所选文件，请重新选择图片。"));
    return out;
  }
  if (info.size() > kMaxSourceFileBytes) {
    out.insert(QStringLiteral("error"), tr("图片文件过大（超过 64 MB），请压缩后重试。"));
    return out;
  }

  QImageReader reader(localFilePath);
  reader.setAutoTransform(true);
  // Check header dimensions before decoding to prevent decompression bombs.
  const QSize declaredSize = reader.size();
  if (declaredSize.isValid()
      && (declaredSize.width() > kMaxSourceEdgePx
          || declaredSize.height() > kMaxSourceEdgePx)) {
    out.insert(QStringLiteral("error"),
               tr("图片尺寸过大（%1×%2 像素），请缩小后重试。")
                   .arg(declaredSize.width())
                   .arg(declaredSize.height()));
    return out;
  }
  const QImage source = reader.read();
  if (source.isNull()) {
    out.insert(QStringLiteral("error"),
               tr("无法解码该图片（%1）。请改用 JPG/PNG 等常见格式。")
                   .arg(reader.errorString()));
    return out;
  }
  if (source.width() > kMaxSourceEdgePx || source.height() > kMaxSourceEdgePx) {
    out.insert(QStringLiteral("error"),
               tr("图片尺寸过大（%1×%2 像素），请缩小后重试。")
                   .arg(source.width())
                   .arg(source.height()));
    return out;
  }

  // Downscale to the submission size (longest side <= 1024 px), flattening
  // any alpha channel over white first so JPEG encoding cannot turn a
  // transparent background into a black plate.
  QImage working = source;
  if (working.hasAlphaChannel()) {
    QImage flattened(working.size(), QImage::Format_RGB32);
    flattened.fill(Qt::white);
    QPainter painter(&flattened);
    painter.drawImage(0, 0, working);
    painter.end();
    working = flattened;
  }
  const int longest = qMax(working.width(), working.height());
  if (longest > kMaxEdgePx) {
    const qreal ratio = static_cast<qreal>(kMaxEdgePx) / static_cast<qreal>(longest);
    working = working.scaled(qRound(working.width() * ratio),
                             qRound(working.height() * ratio),
                             Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
  }

  QByteArray jpeg;
  QBuffer buffer(&jpeg);
  buffer.open(QIODevice::WriteOnly);
  if (!working.save(&buffer, "JPEG", kJpegQuality) || jpeg.isEmpty()) {
    out.insert(QStringLiteral("error"), tr("图片编码失败，请换一张图片重试。"));
    return out;
  }

  QImage preview = working;
  const int previewLongest = qMax(preview.width(), preview.height());
  if (previewLongest > kPreviewEdgePx) {
    const qreal ratio = static_cast<qreal>(kPreviewEdgePx) / static_cast<qreal>(previewLongest);
    preview = preview.scaled(qRound(preview.width() * ratio),
                             qRound(preview.height() * ratio),
                             Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
  }
  QByteArray previewJpeg;
  QBuffer previewBuffer(&previewJpeg);
  previewBuffer.open(QIODevice::WriteOnly);
  preview.save(&previewBuffer, "JPEG", 70);

  m_pendingFileName = info.fileName();
  m_pendingJpeg = jpeg;
  m_pendingBase64 = QString::fromLatin1(jpeg.toBase64());
  m_pendingPreviewUrl = previewJpeg.isEmpty()
      ? QString()
      : QStringLiteral("data:image/jpeg;base64,") + QString::fromLatin1(previewJpeg.toBase64());
  m_pendingSentWidth = working.width();
  m_pendingSentHeight = working.height();

  out.insert(QStringLiteral("ok"), true);
  out.insert(QStringLiteral("fileName"), m_pendingFileName);
  out.insert(QStringLiteral("widthPx"), source.width());
  out.insert(QStringLiteral("heightPx"), source.height());
  out.insert(QStringLiteral("sentWidthPx"), m_pendingSentWidth);
  out.insert(QStringLiteral("sentHeightPx"), m_pendingSentHeight);
  out.insert(QStringLiteral("payloadBytes"), jpeg.size());
  out.insert(QStringLiteral("previewUrl"), m_pendingPreviewUrl);
  return out;
}

QByteArray PhotoDiagnosisService::buildRequestPayload(const QString &note) const
{
  const QString promptText =
      capped(note, kCapNote).isEmpty()
          ? QStringLiteral("打印失败照片排障。请严格按系统约定输出 JSON 诊断。")
          : QStringLiteral("打印失败照片排障。请严格按系统约定输出 JSON 诊断。\n用户备注：")
                + capped(note, kCapNote);

  QJsonArray userContent;
  if (resolvedProtocol() == AiApiProtocol::Anthropic) {
    QJsonObject src;
    src.insert(QStringLiteral("type"), QStringLiteral("base64"));
    src.insert(QStringLiteral("media_type"), QStringLiteral("image/jpeg"));
    src.insert(QStringLiteral("data"), m_pendingBase64);
    QJsonObject image;
    image.insert(QStringLiteral("type"), QStringLiteral("image"));
    image.insert(QStringLiteral("source"), src);
    userContent.append(image);
  } else {
    QJsonObject imageUrl;
    imageUrl.insert(QStringLiteral("url"),
                    QStringLiteral("data:image/jpeg;base64,") + m_pendingBase64);
    QJsonObject image;
    image.insert(QStringLiteral("type"), QStringLiteral("image_url"));
    image.insert(QStringLiteral("image_url"), imageUrl);
    userContent.append(image);
  }
  {
    QJsonObject text;
    text.insert(QStringLiteral("type"), QStringLiteral("text"));
    text.insert(QStringLiteral("text"), promptText);
    userContent.append(text);
  }

  QJsonArray messages;
  if (resolvedProtocol() == AiApiProtocol::OpenAi) {
    QJsonObject sys;
    sys.insert(QStringLiteral("role"), QStringLiteral("system"));
    sys.insert(QStringLiteral("content"), QString::fromUtf8(kDiagnosisSystemPrompt));
    messages.append(sys);
  }
  QJsonObject user;
  user.insert(QStringLiteral("role"), QStringLiteral("user"));
  user.insert(QStringLiteral("content"), userContent);
  messages.append(user);

  QJsonObject root;
  root.insert(QStringLiteral("model"), m_config.model);
  root.insert(QStringLiteral("stream"), false);
  root.insert(QStringLiteral("max_tokens"), kDiagnosisMaxTokens);
  if (resolvedProtocol() == AiApiProtocol::Anthropic)
    root.insert(QStringLiteral("system"), QString::fromUtf8(kDiagnosisSystemPrompt));
  root.insert(QStringLiteral("messages"), messages);
  return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

bool PhotoDiagnosisService::submitDiagnosis(const QString &note)
{
  if (m_busy)
    return false;
  // Capability is checked BEFORE the pending photo: a CLI text-only or
  // rejected backend must refuse with its real reason even when no photo is
  // prepared, so the UI can classify the entry as unsupported.
  if (capability() != Capability::VisionReady) {
    // Honest refusal: the consent flow cannot proceed on this backend, and
    // the failure class tells the UI to disable the entry instead of retrying.
    emitFailure(QStringLiteral("capability"), capabilityMessage(), 0, false);
    return false;
  }
  if (m_pendingJpeg.isEmpty()) {
    emitFailure(QStringLiteral("invalid"), tr("没有待提交的照片，请重新选择图片。"), 0, false);
    return false;
  }

  m_activeProtocol = resolvedProtocol();
  m_responseBody.clear();

  const QUrl url = resolvedEndpointUrl();
  QList<QPair<QByteArray, QByteArray>> headers;
  headers.emplace_back(QByteArrayLiteral("Content-Type"), QByteArrayLiteral("application/json"));
  headers.emplace_back(QByteArrayLiteral("Accept"), QByteArrayLiteral("application/json"));
  if (m_activeProtocol == AiApiProtocol::Anthropic) {
    if (!m_config.apiKey.isEmpty())
      headers.emplace_back(QByteArrayLiteral("x-api-key"), m_config.apiKey.toUtf8());
    headers.emplace_back(QByteArrayLiteral("anthropic-version"), QByteArrayLiteral("2023-06-01"));
  } else if (!m_config.apiKey.isEmpty()) {
    headers.emplace_back(QByteArrayLiteral("Authorization"),
                         QByteArrayLiteral("Bearer ") + m_config.apiKey.toUtf8());
  }

  const QByteArray body = buildRequestPayload(note);
  m_turnTimer.restart();
  m_busy = true;
  emit diagnosisStarted();

  const quint64 token = ++m_requestToken;
  auto onChunk = [this, token](const QByteArray &chunk) {
    if (token != m_requestToken || !m_busy)
      return;
    m_responseBody.append(chunk);
  };
  auto onFinished = [this, token](int httpStatus, const QString &networkError) {
    if (token != m_requestToken || !m_busy)
      return;
    handleResponse(httpStatus, networkError);
  };

  if (m_testSender) {
    m_activeAbort = m_testSender(url, headers, body, std::move(onChunk), std::move(onFinished));
    return true;
  }

  QNetworkRequest request(url);
  for (const auto &kv : headers)
    request.setRawHeader(kv.first, kv.second);
  request.setTransferTimeout(kRequestTimeoutMs);

  QNetworkReply *reply = m_nam->post(request, body);
  m_activeReply = reply;
  connect(reply, &QNetworkReply::readyRead, this, [reply, onChunk]() {
    const QByteArray bytes = reply->readAll();
    if (!bytes.isEmpty())
      onChunk(bytes);
  });
  connect(reply, &QNetworkReply::finished, this, [this, reply, token, onChunk, onFinished]() {
    if (m_activeReply == reply)
      m_activeReply.clear();
    const QByteArray tail = reply->readAll();
    if (!tail.isEmpty() && token == m_requestToken)
      onChunk(tail);
    const int httpStatus =
        reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QString netErr =
        reply->error() != QNetworkReply::NoError ? reply->errorString() : QString();
    reply->deleteLater();
    onFinished(httpStatus, netErr);
  });
  return true;
}

void PhotoDiagnosisService::cancelDiagnosis()
{
  if (!m_busy)
    return;
  ++m_requestToken;
  if (m_activeAbort) {
    auto fn = std::move(m_activeAbort);
    m_activeAbort = nullptr;
    fn();
  }
  if (m_activeReply) {
    QNetworkReply *reply = m_activeReply.data();
    m_activeReply.clear();
    reply->disconnect(this);
    reply->abort();
    reply->deleteLater();
  }
  m_busy = false;
  emitFailure(QStringLiteral("cancelled"), tr("已取消本次照片分析。"), 0, false);
}

void PhotoDiagnosisService::emitFailure(const QString &kind, const QString &message,
                                        int httpStatus, bool retryable)
{
  m_busy = false;
  QVariantMap failure;
  failure.insert(QStringLiteral("kind"), kind);
  failure.insert(QStringLiteral("message"), message);
  failure.insert(QStringLiteral("httpStatus"), httpStatus);
  failure.insert(QStringLiteral("retryable"), retryable);
  emit diagnosisFailed(failure);
}

void PhotoDiagnosisService::handleResponse(int httpStatus, const QString &networkError)
{
  m_busy = false;
  const bool visionRejected = httpStatus == 400 || httpStatus == 422;
  if (!networkError.isEmpty() || (httpStatus > 0 && httpStatus >= 400)) {
    if (visionRejected) {
      // A text-only endpoint answering our image request: remember it for the
      // session so the entry honestly reports "unsupported" instead of
      // repeating a doomed upload.
      m_visionRejected = true;
      emitFailure(QStringLiteral("vision_rejected"),
                  tr("该模型端点拒绝了图像输入（HTTP %1），本次分析未完成。"
                     "可在偏好设置中更换支持视觉的模型后重试。")
                      .arg(httpStatus),
                  httpStatus, false);
      return;
    }
    const QString kind = networkError.isEmpty() ? QStringLiteral("http")
                                                : QStringLiteral("network");
    emitFailure(kind,
                extractHttpErrorMessage(m_responseBody, httpStatus, networkError),
                httpStatus,
                /*retryable=*/true);
    return;
  }

  const SseTurnParseResult parsed = parseJsonResponse(m_responseBody, m_activeProtocol);
  m_responseBody.clear();
  if (parsed.hasError) {
    emitFailure(QStringLiteral("http"),
                parsed.errorMessage.trimmed().isEmpty()
                    ? tr("AI 服务返回了错误响应。")
                    : parsed.errorMessage.trimmed(),
                httpStatus, true);
    return;
  }
  const QString text = parsed.assistantText.trimmed();
  if (text.isEmpty()) {
    emitFailure(QStringLiteral("invalid"),
                tr("AI 服务返回了空白响应，未包含任何诊断内容。"), httpStatus, true);
    return;
  }

  QVariantMap result;
  result.insert(QStringLiteral("model"), m_config.model);
  result.insert(QStringLiteral("elapsedMs"), m_turnTimer.elapsed());
  result.insert(QStringLiteral("rawText"), capped(text, kCapRawText));

  const QString jsonText = extractBalancedJsonObject(text);
  const QJsonObject root =
      QJsonDocument::fromJson(jsonText.toUtf8()).object();
  const bool structured = !jsonText.isEmpty() && !root.isEmpty();
  result.insert(QStringLiteral("structured"), structured);
  if (!structured) {
    // Honest degrade: show the raw reply, clearly flagged as unstructured.
    emit diagnosisFinished(result);
    return;
  }

  QString confidence = root.value(QLatin1String("confidence")).toString().trimmed().toLower();
  if (confidence != QLatin1String("low") && confidence != QLatin1String("medium")
      && confidence != QLatin1String("high"))
    confidence.clear();
  result.insert(QStringLiteral("summary"),
                capped(root.value(QLatin1String("summary")).toString(), kCapSummary));
  result.insert(QStringLiteral("confidence"), confidence);
  result.insert(QStringLiteral("imageFindings"),
                normalizeFindings(root.value(QLatin1String("image_findings"))));
  result.insert(QStringLiteral("moreData"),
                normalizeMoreData(root.value(QLatin1String("needs_more_data"))));
  result.insert(QStringLiteral("parameterChanges"),
                normalizeParameterChanges(root.value(QLatin1String("parameter_changes"))));
  QVariantList limits;
  const QJsonArray limitArray = root.value(QLatin1String("limits")).toArray();
  for (const auto &limit : limitArray) {
    const QString line = capped(limit.toString(), kCapLimit);
    if (!line.isEmpty())
      limits.append(line);
    if (limits.size() >= kMaxLimits)
      break;
  }
  result.insert(QStringLiteral("limits"), limits);
  emit diagnosisFinished(result);
}

} // namespace OWzx
