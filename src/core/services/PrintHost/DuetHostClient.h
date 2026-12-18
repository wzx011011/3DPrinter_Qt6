#pragma once

// 5.2 Print Host batch C: Duet (RepRapFirmware / Duet Software Framework)
// client. Upstream anchor: Utils/Duet.cpp -- connect (:121-162, the
// rr_connect?password probe with the DSF /machine/status fallback and the
// err-code table), upload (:54-119, rr_upload POST vs machine/file PUT with
// the raw file body), start_print (:236-272, rr_gcode M32/M37 vs the DSF
// machine/code POST), disconnect (:164-179).
#include "core/services/PrintHost/PrintHostClient.h"

namespace OWzx
{

class DuetHostClient final : public PrintHostClient
{
public:
  explicit DuetHostClient(const PrintHostConfig &config)
      : PrintHostClient(config)
  {}

  PrintHostType type() const override { return PrintHostType::Duet; }

  PrintHostUploadHandle *upload(QNetworkAccessManager *nam,
                                const PrintHostUploadRequest &req,
                                const PrintHostUploadCallbacks &callbacks) const override;

protected:
  // Duet::test (:34-40) = connect + disconnect.
  void runTest(QNetworkAccessManager *nam, PrintHostUploadHandle *handle,
               std::function<void(const PrintHostTestOutcome &)> onDone) const override;
  // The password rides the rr_connect query (Duet.cpp:27-29 -- m_password
  // is printhost_apikey); no auth headers at all.
  void applyAuth(QNetworkRequest *request, QSslConfiguration *ssl) const override;

private:
  // The upstream ConnectionType split (Duet.hpp:33).
  enum class ConnectionType { Rrf, Dsf, Error };

  void connectToDuet(QNetworkAccessManager *nam, PrintHostUploadHandle *handle,
                     const std::function<void(ConnectionType type,
                                              const QString &error)> &onDone) const;
  void disconnectFromDuet(QNetworkAccessManager *nam, ConnectionType type) const;
  void startPrint(QNetworkAccessManager *nam, const QString &fullPath,
                  ConnectionType type, bool simulationMode,
                  const std::function<void(bool ok, const QString &error)> &onDone) const;
};

} // namespace OWzx
