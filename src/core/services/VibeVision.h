#pragma once

#include "core/ai/NativeAiAgentRuntime.h"
#include "core/services/VibeSurface.h"
#include <QStringList>
#include <chrono>
#include <optional>

namespace OWzx::VibeVision {
using Images = QList<NativeAiAgentRuntime::VisualAttachment>;
// One tool-free, isolated generation using the installed Codex CLI.
struct CodexAnswer {
  QString text;
  bool timedOut = false;
};
CodexAnswer codexDesign(const NativeAiAgentRuntime::Config &, const QString &text, const Images &,
                        const std::shared_ptr<std::atomic_bool> &cancelled, bool maxReasoning,
                        std::chrono::milliseconds timeout = std::chrono::minutes(15),
                        const QByteArray &schema = {});
Images targetImages(const QStringList &focusViews, const QVector<SurfaceView> &maps,
                    const SurfaceMask &mask);
Images reviewImages(const QStringList &previewImages);
QString reviewSystemPrompt();

struct Review {
  bool accept = false;
  QString reason;
  QString prompt;
  int score = -1; // Legacy one-shot replies lack a visual score.
  QStringList issues;
  bool valid(bool requireScore) const;
};
std::optional<Review> parseReview(const QString &text);
}
