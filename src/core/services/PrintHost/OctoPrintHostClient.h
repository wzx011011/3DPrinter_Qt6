#pragma once

// 5.2 Print Host batch B (D1): OctoPrint / Klipper client.
// Upstream anchor: Utils/OctoPrint.cpp -- set_auth (:508-515), test
// (:207-260, validate_version_text :503-506), get_test_ok/failed_msg
// (:262-273), upload_inner_with_host (:409-501, pre-test :418-422,
// form fields :471-478), make_url (:517-528).
#include "core/services/PrintHost/PrintHostClient.h"

namespace OWzx
{

class OctoPrintHostClient final : public PrintHostClient
{
public:
  explicit OctoPrintHostClient(const PrintHostConfig &config)
      : PrintHostClient(config)
  {}

  PrintHostType type() const override { return PrintHostType::OctoPrint; }

  PrintHostUploadHandle *upload(QNetworkAccessManager *nam,
                                const PrintHostUploadRequest &req,
                                const PrintHostUploadCallbacks &callbacks) const override;

protected:
  void runTest(QNetworkAccessManager *nam, PrintHostUploadHandle *handle,
               std::function<void(const PrintHostTestOutcome &)> onDone) const override;
  void applyAuth(QNetworkRequest *request, QSslConfiguration *ssl) const override;
};

} // namespace OWzx
