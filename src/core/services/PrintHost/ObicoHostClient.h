#pragma once

// 5.2 Print Host batch B (D1): Obico client.
// Upstream anchor: Utils/Obico.cpp -- set_auth (:52-58), test (:73-107 with
// the empty-apikey short-circuit :75-77), get_test_ok/failed_msg
// (:66-71), get_printers (:109-156, "name [id]" rows :142-146), upload
// (:162-206, pre-test :167-171, fields :178-182 including printer_id =
// printhost_port :180).
#include "core/services/PrintHost/PrintHostClient.h"

namespace OWzx
{

class ObicoHostClient final : public PrintHostClient
{
public:
  explicit ObicoHostClient(const PrintHostConfig &config)
      : PrintHostClient(config)
  {}

  PrintHostType type() const override { return PrintHostType::Obico; }

  void fetchPrinters(QNetworkAccessManager *nam,
                     std::function<void(const QStringList &roster,
                                        const QString &error)> onDone) const override;
  PrintHostUploadHandle *upload(QNetworkAccessManager *nam,
                                const PrintHostUploadRequest &req,
                                const PrintHostUploadCallbacks &callbacks) const override;

protected:
  void runTest(QNetworkAccessManager *nam, PrintHostUploadHandle *handle,
               std::function<void(const PrintHostTestOutcome &)> onDone) const override;
  void applyAuth(QNetworkRequest *request, QSslConfiguration *ssl) const override;
};

} // namespace OWzx
