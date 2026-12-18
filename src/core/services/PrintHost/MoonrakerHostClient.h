#pragma once

// 5.2 Print Host batch C: Moonraker (Klipper API gateway) client.
// Upstream anchor: Utils/Moonraker.cpp -- test (:61-112, /server/info with
// the result.klippy_state gate), upload (:214-334, POST /server/files/upload
// with root/plateindex/print + the item.path / print_started / print_queued
// reply, then the fallback POST /printer/print/start JSON :175-212),
// set_auth (:53-59, optional X-Api-Key).
#include "core/services/PrintHost/PrintHostClient.h"

namespace OWzx
{

class MoonrakerHostClient final : public PrintHostClient
{
public:
  explicit MoonrakerHostClient(const PrintHostConfig &config)
      : PrintHostClient(config)
  {}

  PrintHostType type() const override { return PrintHostType::Moonraker; }

  PrintHostUploadHandle *upload(QNetworkAccessManager *nam,
                                const PrintHostUploadRequest &req,
                                const PrintHostUploadCallbacks &callbacks) const override;

protected:
  void runTest(QNetworkAccessManager *nam, PrintHostUploadHandle *handle,
               std::function<void(const PrintHostTestOutcome &)> onDone) const override;
  void applyAuth(QNetworkRequest *request, QSslConfiguration *ssl) const override;

private:
  // Moonraker::start_print (:175-212): POST printer/print/start with the
  // JSON body {"filename": ...}; onDone(false, formatted failure) on error.
  void startPrint(QNetworkAccessManager *nam, const QString &filename,
                  const std::function<void(bool ok, const QString &error)> &onDone) const;
};

} // namespace OWzx
