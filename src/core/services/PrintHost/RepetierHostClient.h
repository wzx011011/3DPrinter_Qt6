#pragma once

// 5.2 Print Host batch B (D1): Repetier-Server client.
// Upstream anchor: Utils/Repetier.cpp -- validate_repetier (:46-58), test
// (:62-105), get_test_ok/failed_msg (:107-118), upload (:120-181,
// pre-test :127-131, job/model URL :135-137, group :151-153, StartPrint
// fields :155-158, "filename" file part :160-161), set_auth (:185-192),
// get_groups (:207-247), get_printers (:249-295 with the three
// HostNetworkError texts :269/:276/:289).
#include "core/services/PrintHost/PrintHostClient.h"

namespace OWzx
{

class RepetierHostClient final : public PrintHostClient
{
public:
  explicit RepetierHostClient(const PrintHostConfig &config)
      : PrintHostClient(config)
  {}

  PrintHostType type() const override { return PrintHostType::Repetier; }

  void fetchPrinters(QNetworkAccessManager *nam,
                     std::function<void(const QStringList &roster,
                                        const QString &error)> onDone) const override;
  void fetchGroups(QNetworkAccessManager *nam,
                   std::function<void(const QStringList &groups,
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
