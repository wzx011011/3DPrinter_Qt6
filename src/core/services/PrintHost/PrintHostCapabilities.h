#pragma once

// 5.2 Print Host batch A: the dialog behavior capability table.
//
// Upstream anchor: the per-host virtual surface of Utils/PrintHost.hpp
// (:56-104) answered polymorphically by Utils/{OctoPrint,PrusaLink(inside
// OctoPrint.hpp),Duet,FlashAir,AstroBox,Repetier,MKS,ESP3D,CrealityPrint,
// Obico,Flashforge,SimplyPrint,ElegooLink,3DPrinterOS,Ultimaker,Moonraker}
// and consumed by PhysicalPrinterDialog::update / update_printhost_buttons
// (PhysicalPrinterDialog.cpp:594-754). The upstream GUI asks a live
// PrintHost instance; the Qt side keeps a static per-type capability row so
// the dialog stays a pure presentation shell (the values ARE the virtual
// overrides, verified per header -- see the table in PrintHostCapabilities.cpp).
//
// Keying contract: rows are keyed by the exact engine `host_type`
// enum_values strings (PrintConfig.cpp:5759-5799), never by array index --
// the previous QML table lost the UltiMaker row and shifted every index
// >= 4 by one against the engine enum.

#include <QString>
#include <QStringList>
#include <QVector>

namespace OWzx
{

// Value order == upstream Slic3r::PrintHostType (PrintConfig.hpp:120).
enum class PrintHostType
{
  PrusaLink,
  PrusaConnect,
  OctoPrint,
  Duet,
  UltiMaker,
  FlashAir,
  AstroBox,
  Repetier,
  MKS,
  ESP3D,
  CrealityPrint,
  Obico,
  Flashforge,
  SimplyPrint,
  ElegooLink,
  ThreeDPrinterOS,
  Moonraker,
};

// How the host authenticates (mirrors the set_auth implementations).
enum class PrintHostAuthKind
{
  ApiKeyHeader, // X-Api-Key header (OctoPrint family et al.)
  Bearer,       // Authorization: Bearer <token>
  BasicDigest,  // HTTP basic/digest user+password (PrusaLink auth-type
                // combo, UltiMaker auth_digest)
  None,
};

// Bitmask positions mirror the upstream
// PrintHostPostUploadAction declaration order (PrintHost.hpp:23-28):
// None=0, StartPrint=1, StartSimulation=2, QueuePrint=4.
enum PrintHostPostAction : unsigned
{
  PostActionNone = 0u,
  PostActionStartPrint = 1u << 0,
  PostActionStartSimulation = 1u << 1,
  PostActionQueuePrint = 1u << 2,
};

struct PrintHostCapabilities
{
  PrintHostType type = PrintHostType::OctoPrint;
  // Exact engine host_type enum_values key (PrintConfig.cpp:5763-5799).
  QString configValue;
  // Upstream enum_labels display name (English).
  QString displayLabel;
  bool browse = false;   // has_auto_discovery (Browse button)
  bool cloud = false;    // is_cloud ("Login/Test" relabel)
  bool login = false;    // is_logged_in supported (Log Out button)
  // supports_multiple_printers (printhost_port row + Refresh) -- upstream
  // keeps this false in the base and true ONLY for Repetier and Obico
  // (PhysicalPrinterDialog.cpp:637).
  bool multiPrinter = false;
  bool canTest = false;  // can_test
  unsigned postActions = PostActionNone; // get_post_upload_actions bitmask
  PrintHostAuthKind auth = PrintHostAuthKind::ApiKeyHeader;
  // Pre-filled address when the user switches host type with an empty host
  // field (PhysicalPrinterDialog.cpp:639-699).
  QString defaultUrl;
  bool webuiHidden = false;          // SimplyPrint :684 / 3DPrinterOS :697
  bool caDisabled = false;           // SimplyPrint :686-692 / UltiMaker :714,719-721
  bool apiKeyHidden = false;         // SimplyPrint :685 / 3DPrinterOS :698 / UltiMaker :711
  // HTTP digest user/password supported: PrusaLink (auth-type combo
  // :626-631) and UltiMaker (:715-716).
  bool userPasswordSupported = false;
  // Graduated rollout gate (D1/D4): false until the real HTTP client for
  // this host lands. Batch A ships every row with false.
  bool implemented = false;
};

// Row lookup by enum value (asserted total over the 17 upstream values).
const PrintHostCapabilities &capabilities(PrintHostType type);
// Config-string -> enum; an unknown token falls back to the engine default
// host_type value htOctoPrint (PrintConfig.cpp:5800), exactly like
// ConfigOptionEnum<PrintHostType> coercion of a stray string.
PrintHostType hostTypeFromConfigValue(const QString &configValue);
QString configValueForHostType(PrintHostType type);
// All 17 rows in upstream enum order.
const QVector<PrintHostCapabilities> &allCapabilities();
// The engine enum_values list, same order (a stable cross-check against
// Slic3r::print_config_def.get("host_type")).
QStringList hostTypeConfigValues();

} // namespace OWzx
