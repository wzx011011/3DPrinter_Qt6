#pragma once

// 5.2 Print Host batch C: PrusaLink / PrusaConnect clients.
// Upstream anchor: Utils/OctoPrint.cpp -- the PrusaLink override block
// (:563-1145, test_with_method_check :796-863, upload_inner_with_host
// :978-1032, put_inner :1034-1082, post_inner :1083-1140, set_auth
// :590-604) and the PrusaConnect block (:1147-1175, to_print/to_queue
// :1152-1165).
#include "core/services/PrintHost/PrintHostClient.h"

namespace OWzx
{

class PrusaLinkHostClient : public PrintHostClient
{
public:
  explicit PrusaLinkHostClient(const PrintHostConfig &config)
      : PrintHostClient(config)
  {}

  PrintHostType type() const override { return PrintHostType::PrusaLink; }

  PrintHostUploadHandle *upload(QNetworkAccessManager *nam,
                                const PrintHostUploadRequest &req,
                                const PrintHostUploadCallbacks &callbacks) const override;

protected:
  // PrusaLink::test (:634-687): the plain variant of the probe below.
  void runTest(QNetworkAccessManager *nam, PrintHostUploadHandle *handle,
               std::function<void(const PrintHostTestOutcome &)> onDone) const override;
  void applyAuth(QNetworkRequest *request, QSslConfiguration *ssl) const override;

  // validate_version_text (:585-588): "PrusaLink*" or "OctoPrint*".
  virtual bool validateVersionText(const QString &versionText) const;

  // set_http_post_header_args (:1142-1145 PrusaLink / :1152-1165
  // PrusaConnect): the post-action fields appended to the multipart form.
  virtual void appendPostActionFields(QHttpMultiPart *multiPart,
                                      unsigned postAction) const;

  // Extra REQUEST headers of the upload POST (PrusaConnect's
  // Accept-Language, :1154-1157); PrusaLink keeps none.
  virtual QList<std::pair<QByteArray, QByteArray>> uploadRequestHeaders() const;

  // get_test_ok_msg (:575-578) / get_test_failed_msg (:580-583).
  virtual QString testOkMessage() const;
  virtual QString testFailedMessage(const QString &msg) const;

private:
  // test_with_method_check (:796-863): GET api/version with the auth of the
  // configured mode, the "api" key gate, the version-text validation, and
  // the capabilities.upload-by-put probe (`usePut` is only meaningful when
  // ok).
  void testWithMethodCheck(
      QNetworkAccessManager *nam, PrintHostUploadHandle *handle,
      const std::function<void(bool ok, const QString &message, bool usePut)> &onDone) const;
};

class PrusaConnectHostClient final : public PrusaLinkHostClient
{
public:
  explicit PrusaConnectHostClient(const PrintHostConfig &config)
      : PrusaLinkHostClient(config)
  {}

  PrintHostType type() const override { return PrintHostType::PrusaConnect; }

protected:
  // Upstream PrusaConnect overrides only the post-upload form fields
  // (:1152-1165), the request language hint (:1154-1157) and the test
  // messages (:1167-1175); the version-text validation stays PrusaLink's
  // (:585-588, inherited upstream too).
  void appendPostActionFields(QHttpMultiPart *multiPart,
                              unsigned postAction) const override;
  QList<std::pair<QByteArray, QByteArray>> uploadRequestHeaders() const override;
  QString testOkMessage() const override;
  QString testFailedMessage(const QString &msg) const override;
};

} // namespace OWzx
