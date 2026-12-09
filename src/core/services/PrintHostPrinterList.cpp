#include "core/services/PrintHostPrinterList.h"

namespace PrintHostPrinterList
{
QStringList normalizePrinterList(const QStringList &raw)
{
    // Upstream Choice::set_values (Field.cpp:1877-1894): the leading empty
    // entry stays first, then every roster entry in order. PhysicalPrinter-
    // Dialog::update_printers (:786-804) feeds set_values with the host
    // roster verbatim. Trim, drop blanks, and deduplicate case-sensitively
    // (printer slugs are case-sensitive server-side), so a stray blank or
    // repeated host entry cannot produce two selectable no-ops.
    QStringList out;
    out.append(QString());
    for (const QString &entry : raw) {
        const QString trimmed = entry.trimmed();
        if (trimmed.isEmpty() || out.contains(trimmed))
            continue;
        out.append(trimmed);
    }
    return out;
}
} // namespace PrintHostPrinterList
