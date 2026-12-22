#include "core/TranscriptState.h"

#include <QRegularExpression>

#include <utility>

namespace speecher {

TranscriptState::TranscriptState(QObject *parent)
    : QObject(parent)
{
}

QString TranscriptState::text() const
{
    QList<Piece> pieces = m_finals;
    if (const QString partial = m_partial.simplified(); !partial.isEmpty()) {
        pieces.append({partial});
    }
    QString joined;
    bool afterLines = false;
    for (const Piece &piece : std::as_const(pieces)) {
        if (!joined.isEmpty()) {
            joined += QLatin1Char(afterLines || piece.inLines ? '\n' : ' ');
        }
        joined += piece.text;
        afterLines = piece.inLines;
    }
    return joined;
}

QString TranscriptState::partial() const
{
    return m_partial;
}

bool TranscriptState::isEmpty() const
{
    return text().trimmed().isEmpty();
}

QString TranscriptState::heardLanguage() const
{
    // A partial still showing was heard by this attempt; one taken back wasn't.
    return m_partial.trimmed().isEmpty() ? m_heardLanguage : m_attemptLanguage;
}

void TranscriptState::clear()
{
    m_finals.clear();
    m_partial.clear();
    m_attemptBase.clear();
    m_attemptLanguage.clear();
    m_heardLanguage.clear();
    emit changed(text());
}

void TranscriptState::setPartial(const QString &partial)
{
    if (m_partial == partial) {
        return;
    }
    m_partial = partial;
    emit changed(text());
}

void TranscriptState::commitFinal(const QString &finalText)
{
    const QString cleaned = finalText.simplified();
    if (!cleaned.isEmpty()) {
        m_finals.append({cleaned});
        m_heardLanguage = m_attemptLanguage;
    }
    m_partial.clear();
    emit changed(text());
}

void TranscriptState::startAttempt(const QString &spokenLanguage)
{
    m_attemptBase = m_finals;
    m_attemptLanguage = spokenLanguage;
}

void TranscriptState::replaceAttemptFinals(const QString &attemptText, bool cleanedUp)
{
    static const QRegularExpression lineBreakOrListItem(QStringLiteral(R"(\n|^(?:[-*]|\d+[.)])\s)"));
    QList<Piece> finals = m_attemptBase;
    if (const QString attempt = cleanedUp ? attemptText.trimmed() : attemptText.simplified(); !attempt.isEmpty()) {
        finals.append({attempt, cleanedUp && lineBreakOrListItem.match(attempt).hasMatch()});
        m_heardLanguage = m_attemptLanguage;
    }
    if (finals.isEmpty()) {
        return;
    }
    m_finals = finals;
    m_partial.clear();
    emit changed(text());
}

} // namespace speecher
