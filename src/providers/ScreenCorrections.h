// The prompt, image payloads and correction evidence for screen learning.
#pragma once

#include "core/LearnedCorrection.h"

#include <QByteArray>
#include <QJsonArray>
#include <QList>
#include <QStringList>

namespace speecher {

enum class ScreenImageFormat { OpenAiResponses, AnthropicMessages, ChatCompletions, CodexAppServer };

inline constexpr qsizetype maxScreenCorrectionResponseChars = 8192;

QString screenCorrectionSystemPrompt();
QJsonArray screenCorrectionContent(const QString &pasted, const QStringList &vocabulary,
                                   const QList<QByteArray> &frames, ScreenImageFormat format);
// Extracts distinct, validated corrections whose originals occur in the pasted text.
QList<CorrectionEvidence> screenCorrections(const QString &response, const QString &pasted);

} // namespace speecher
