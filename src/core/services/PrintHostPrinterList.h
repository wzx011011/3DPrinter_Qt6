#pragma once

#include <QString>
#include <QStringList>
#include <functional>

// PrintHostPrinterList - core-side candidate source for the
// `printhost_port` printer picker (plan 5.2 WP10, section 3.3.6). Upstream
// PhysicalPrinterDialog::update_printers (PhysicalPrinterDialog.cpp:786-804)
// asks the configured host (Repetier / Obico PrintHost::get_printers) for its
// printer roster; OWzx has no host upload chain yet, so the roster comes
// from an injectable provider. BackendContext owns the provider and exposes
// refreshPrintHostPrinters; the dialog only renders the result -- zero
// roster-fetching logic in QML. The default provider (the local device
// roster) is an explicitly temporary mock until the Print Host upload task
// lands Repetier / Obico.
namespace PrintHostPrinterList
{
/// Everything a host printer query needs (the credential fields mirror the
/// PrintHostDialog form; upstream print-config printhost_* keys).
struct PrintHostPrinterQuery
{
    QString hostType;
    QString hostUrl;
    QString apiKey;
    QString user;
    QString password;
    QString caFile;
};

/// Returns the printer names for a query, or an empty list plus a
/// non-empty `error` text when the host cannot be reached
/// (upstream PrintHost::get_printers, Utils/PrintHost.hpp:82-85).
using Provider = std::function<QStringList(const PrintHostPrinterQuery &, QString *error)>;

/// Upstream Choice::set_values semantics (Field.cpp:1877-1894): the leading
/// empty entry stays first so the combo always offers "no selection", then
/// every roster name in order (deduplicated, whitespace-trimmed, blanks
/// dropped). {"a", "b"} -> {"", "a", "b"}; an empty roster -> {""}.
QStringList normalizePrinterList(const QStringList &raw);
} // namespace PrintHostPrinterList
