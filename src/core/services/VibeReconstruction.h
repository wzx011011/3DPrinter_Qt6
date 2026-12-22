#pragma once
#include <QString>
#include <atomic>
#include <memory>

namespace OWzx {
QString reconstructionScripts();
bool reconstructionAvailable();
// Worker thread only. The caller owns the previously unused destination path.
QString reconstructPart(const QString &input, const QString &outputStl, double fitMm,
                        const std::shared_ptr<std::atomic_bool> &cancelled);
}
