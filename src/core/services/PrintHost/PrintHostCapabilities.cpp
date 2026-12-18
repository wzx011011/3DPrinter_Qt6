// 5.2 Print Host batch A: the capability table implementation. Every row is
// annotated with the upstream anchor it was verified against; the unit test
// printHostCapabilitiesMatchUpstreamVirtuals re-checks the strings against
// the live engine print_config_def.
#include "core/services/PrintHost/PrintHostCapabilities.h"

#include <QHash>

namespace OWzx
{
namespace
{

// The 17-row table in upstream Slic3r::PrintHostType order. Field-by-field
// sources:
//   browse  = Utils/<Host>.hpp has_auto_discovery (PrusaLink/PrusaConnect
//             inherit OctoPrint.hpp:32 true).
//   cloud   = is_cloud (Obico.hpp:26, SimplyPrint.hpp:61,
//             3DPrinterOS.hpp:37; base false, PrintHost.hpp:96).
//   login   = is_logged_in supported (SimplyPrint.hpp:72,
//             3DPrinterOS.hpp:39; base false, PrintHost.hpp:97).
//   multi   = PhysicalPrinterDialog.cpp:637 (Repetier | Obico only).
//   canTest = can_test (true for every host; PrintHost.hpp:63 pure virtual,
//             all 17 headers implement true).
//   post    = get_post_upload_actions per header; 3DPrinterOS and FlashAir
//             keep the empty base set (PrintHost.hpp:64 has no base default
//             -- the classes define {}; the bitmask is None).
//   auth    = Utils/<Host>.cpp set_auth.
//   url     = PhysicalPrinterDialog.cpp:639-699 default-address branches
//             (C3DPrinterOS::default_host() = https://cloud.3dprinteros.com,
//             3DPrinterOS.hpp:42).
QVector<PrintHostCapabilities> buildTable()
{
  QVector<PrintHostCapabilities> table;
  table.reserve(17);
  auto row = [&table](PrintHostType type, const char *configValue,
                      const char *label, bool browse, bool cloud, bool login,
                      bool multiPrinter, unsigned postActions,
                      PrintHostAuthKind auth, const char *defaultUrl,
                      bool webuiHidden, bool caDisabled, bool apiKeyHidden,
                      bool userPasswordSupported) {
    PrintHostCapabilities caps;
    caps.type = type;
    caps.configValue = QString::fromLatin1(configValue);
    caps.displayLabel = QString::fromLatin1(label);
    caps.browse = browse;
    caps.cloud = cloud;
    caps.login = login;
    caps.multiPrinter = multiPrinter;
    caps.canTest = true;
    caps.postActions = postActions;
    caps.auth = auth;
    caps.defaultUrl = QString::fromLatin1(defaultUrl);
    caps.webuiHidden = webuiHidden;
    caps.caDisabled = caDisabled;
    caps.apiKeyHidden = apiKeyHidden;
    caps.userPasswordSupported = userPasswordSupported;
    caps.implemented = false; // D4: flipped per-host when real clients land
    table.push_back(caps);
  };

  // PrusaLink: OctoPrint.hpp:32 browse, :71 StartPrint; the only host with
  // the printhost_authorization_type combo (PhysicalPrinterDialog
  // :626-631) -> digest-capable, user/password rows ride the combo.
  row(PrintHostType::PrusaLink, "prusalink", "PrusaLink",
      true, false, false, false,
      PostActionStartPrint, PrintHostAuthKind::BasicDigest, "",
      false, false, false, true);
  // 5.2 batch C: the real async client landed (PrusaLinkHostClient, POST +
  // upload-by-put PUT with the digest/X-Api-Key auth split).
  table.back().implemented = true;
  // PrusaConnect: PrusaLink-derived (OctoPrint.hpp:107-119), :114
  // StartPrint|QueuePrint, default address :639-645.
  row(PrintHostType::PrusaConnect, "prusaconnect", "PrusaConnect",
      true, false, false, false,
      PostActionStartPrint | PostActionQueuePrint,
      PrintHostAuthKind::ApiKeyHeader, "https://connect.prusa3d.com",
      false, false, false, false);
  // 5.2 batch C: the real async client landed (PrusaConnectHostClient,
  // to_print/to_queue form fields).
  table.back().implemented = true;
  // OctoPrint: OctoPrint.hpp:32-34, X-Api-Key (OctoPrint.cpp:510).
  row(PrintHostType::OctoPrint, "octoprint", "Octo/Klipper",
      true, false, false, false,
      PostActionStartPrint, PrintHostAuthKind::ApiKeyHeader, "",
      false, false, false, false);
  // D1 batch B: the real async client landed (OctoPrintHostClient).
  table.back().implemented = true;
  // Duet: Duet.hpp:27-29 StartPrint|StartSimulation.
  row(PrintHostType::Duet, "duet", "Duet",
      false, false, false, false,
      PostActionStartPrint | PostActionStartSimulation,
      PrintHostAuthKind::ApiKeyHeader, "",
      false, false, false, false);
  // 5.2 batch C: the real async client landed (DuetHostClient, RRF + DSF).
  table.back().implemented = true;
  // UltiMaker: Ultimaker.hpp:33-35; dialog branch :710-725 hides apikey +
  // cafile, shows user/password (auth_digest, Ultimaker.cpp:123).
  row(PrintHostType::UltiMaker, "ultimaker", "UltiMaker",
      false, false, false, false,
      PostActionStartPrint, PrintHostAuthKind::BasicDigest, "",
      false, true, true, true);
  // 5.2 batch D: the real async client landed (BatchDPrintHostClients,
  // the digest auth + system-variant test + print_job/machine-file upload).
  table.back().implemented = true;
  // FlashAir: FlashAir.hpp:27-29, empty post actions.
  row(PrintHostType::FlashAir, "flashair", "FlashAir",
      false, false, false, false,
      PostActionNone, PrintHostAuthKind::ApiKeyHeader, "",
      false, false, false, false);
  // 5.2 batch C: the real async client landed (LanRestPrintHostClients).
  table.back().implemented = true;
  // AstroBox: AstroBox.hpp:30-32, X-Api-Key (AstroBox.cpp:156).
  row(PrintHostType::AstroBox, "astrobox", "AstroBox",
      true, false, false, false,
      PostActionStartPrint, PrintHostAuthKind::ApiKeyHeader, "",
      false, false, false, false);
  // 5.2 batch C: the real async client landed (LanRestPrintHostClients).
  table.back().implemented = true;
  // Repetier: Repetier.hpp:29-32 multiple printers, X-Api-Key
  // (Repetier.cpp:187).
  row(PrintHostType::Repetier, "repetier", "Repetier",
      false, false, false, true,
      PostActionStartPrint, PrintHostAuthKind::ApiKeyHeader, "",
      false, false, false, false);
  // D1 batch B: the real async client landed (RepetierHostClient).
  table.back().implemented = true;
  // MKS: MKS.hpp:25-27.
  row(PrintHostType::MKS, "mks", "MKS",
      false, false, false, false,
      PostActionStartPrint, PrintHostAuthKind::ApiKeyHeader, "",
      false, false, false, false);
  // 5.2 batch C: the real async client landed (LanRestPrintHostClients,
  // /upload POST + the port-8080 TCP console).
  table.back().implemented = true;
  // ESP3D: ESP3D.hpp:25-27.
  row(PrintHostType::ESP3D, "esp3d", "ESP3D",
      false, false, false, false,
      PostActionStartPrint, PrintHostAuthKind::ApiKeyHeader, "",
      false, false, false, false);
  // 5.2 batch C: the real async client landed (LanRestPrintHostClients).
  table.back().implemented = true;
  // CrealityPrint: CrealityPrint.hpp:36-38 browse, Bearer
  // (CrealityPrint.cpp:81).
  row(PrintHostType::CrealityPrint, "crealityprint", "CrealityPrint",
      true, false, false, false,
      PostActionStartPrint, PrintHostAuthKind::Bearer, "",
      false, false, false, false);
  // 5.2 batch C: the real async client landed (LanRestPrintHostClients,
  // /info + /upload + the port-9999 WebSocket start).
  table.back().implemented = true;
  // Obico: Obico.hpp:24-26 cloud, :637 multi-printer, Bearer
  // (Obico.cpp:54), default address :646-652.
  row(PrintHostType::Obico, "obico", "Obico",
      false, true, false, true,
      PostActionStartPrint, PrintHostAuthKind::Bearer, "https://app.obico.io",
      false, false, false, false);
  // D1 batch B: the real async client landed (ObicoHostClient).
  table.back().implemented = true;
  // Flashforge: Flashforge.hpp:44-46.
  row(PrintHostType::Flashforge, "flashforge", "Flashforge",
      true, false, false, false,
      PostActionStartPrint, PrintHostAuthKind::ApiKeyHeader, "",
      false, false, false, false);
  // 5.2 batch D: the real async client landed (BatchDPrintHostClients, the
  // local-API detail/uploadGcode pair + the 8899 serial console).
  table.back().implemented = true;
  // SimplyPrint: SimplyPrint.hpp:59-72 cloud + login, :70 QueuePrint,
  // Bearer (SimplyPrint.cpp:114); dialog :653-692 pins the panel URL,
  // hides webui + apikey, disables cafile.
  row(PrintHostType::SimplyPrint, "simplyprint", "SimplyPrint",
      false, true, true, false,
      PostActionQueuePrint, PrintHostAuthKind::Bearer,
      "https://simplyprint.io/panel",
      true, true, true, false);
  // 5.2 batch D: the real async client landed (BatchDPrintHostClients, the
  // TokenInfo test + the TempUpload/ChunkReceive import flow).
  table.back().implemented = true;
  // ElegooLink: ElegooLink.hpp:34-36 (StartPrint for the non-CC2 default,
  // ElegooLink.cpp:412-419).
  row(PrintHostType::ElegooLink, "elegoolink", "Elegoo Link",
      false, false, false, false,
      PostActionStartPrint, PrintHostAuthKind::ApiKeyHeader, "",
      false, false, false, false);
  // 5.2 batch D: the real async client landed (BatchDPrintHostClients, the
  // OctoPrint/SDCP/CC2 probe trio + the chunked uploads + the 3030 start).
  table.back().implemented = true;
  // 3DPrinterOS: 3DPrinterOS.hpp:35-39 cloud + login, :42 default host,
  // token login (Bearer family); dialog :690-698 hides webui + apikey.
  row(PrintHostType::ThreeDPrinterOS, "3dprinteros", "3DPrinterOS",
      false, true, true, false,
      PostActionNone, PrintHostAuthKind::Bearer,
      "https://cloud.3dprinteros.com",
      true, false, true, false);
  // 5.2 batch D: the real async client landed (BatchDPrintHostClients, the
  // check_session test + the upload/file_update chain + quickprint).
  table.back().implemented = true;
  // Moonraker: Moonraker.hpp:46-48, optional X-Api-Key
  // (Moonraker.cpp:53-58).
  row(PrintHostType::Moonraker, "moonraker", "Moonraker (Klipper)",
      false, false, false, false,
      PostActionStartPrint, PrintHostAuthKind::ApiKeyHeader, "",
      false, false, false, false);
  // 5.2 batch C: the real async client landed (MoonrakerHostClient).
  table.back().implemented = true;
  return table;
}

const QVector<PrintHostCapabilities> kTable = buildTable();

} // namespace

const PrintHostCapabilities &capabilities(PrintHostType type)
{
  const int index = int(type);
  if (index < 0 || index >= kTable.size())
  {
    // Asserted total over the enum; the fallback keeps a stray cast honest
    // by pointing at the engine default host type.
    static const PrintHostCapabilities fallback = kTable[int(PrintHostType::OctoPrint)];
    return fallback;
  }
  return kTable.at(index);
}

PrintHostType hostTypeFromConfigValue(const QString &configValue)
{
  // Engine default when nothing matches (PrintConfig.cpp:5800
  // set_default_value htOctoPrint).
  for (const PrintHostCapabilities &caps : kTable)
    if (caps.configValue == configValue)
      return caps.type;
  return PrintHostType::OctoPrint;
}

QString configValueForHostType(PrintHostType type)
{
  return capabilities(type).configValue;
}

const QVector<PrintHostCapabilities> &allCapabilities()
{
  return kTable;
}

QStringList hostTypeConfigValues()
{
  QStringList values;
  values.reserve(kTable.size());
  for (const PrintHostCapabilities &caps : kTable)
    values.push_back(caps.configValue);
  return values;
}

} // namespace OWzx
