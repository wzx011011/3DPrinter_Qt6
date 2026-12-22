#pragma once
#include "core/ai/AiSseParsers.h"

namespace OWzx::OllamaAdapter {
// Select from names first, then constrain arguments to just that tool's schema.
// This keeps the catalog within the small local context window.
QByteArray agentRequest(const QString &model, QJsonArray history, const QJsonArray &tools,
                        const QString &selected);
SseTurnParseResult parseAgent(const QByteArray &body, const QJsonArray &tools, QString &selected,
                              const QString &userText);
QByteArray request(const QString &model, const QJsonArray &messages, bool cad);
SseTurnParseResult parse(const QByteArray &body, bool cad);
} // namespace OWzx::OllamaAdapter
