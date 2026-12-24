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
    return joined(pieces);
}

QString TranscriptState::joined(const QList<Piece> &pieces)
{
    QString joined;
    bool afterLines = false;
    for (const Piece &piece : pieces) {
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
    m_answered.clear();
    m_attemptLanguage.clear();
    m_heardLanguage.clear();
    m_takenBack.clear();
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
    m_answered = m_finals;
    m_attemptLanguage = spokenLanguage;
}

bool TranscriptState::keepAttempt()
{
    const QString partial = m_partial.simplified();
    const bool wordless = m_finals.size() <= m_attemptBase.size() && partial.isEmpty();
    const bool restored = wordless && restoreTakenBack();
    m_takenBack.clear();
    m_attemptBase = m_finals;
    if (!partial.isEmpty()) {
        m_attemptBase.append({partial});
    }
    return restored;
}

void TranscriptState::markAnswered(bool coversTakenBack)
{
    m_answered = m_finals;
    if (coversTakenBack) {
        m_takenBack.clear();
    }
}

void TranscriptState::keepAnswered()
{
    takeBackTo(m_answered);
}

void TranscriptState::takeBackAttempt()
{
    takeBackTo(m_attemptBase);
}

void TranscriptState::takeBackTo(const QList<Piece> &stays)
{
    commitFinal(m_partial);
    if (m_finals.size() > stays.size() && joined(m_finals).size() > joined(m_takenBack).size()) {
        m_takenBack = m_finals;
        m_takenBackLanguage = m_heardLanguage;
    }
    m_finals = stays;
    emit changed(text());
}

bool TranscriptState::restoreTakenBack()
{
    if (joined(m_takenBack).size() <= text().size()) {
        return false;
    }
    m_finals = m_takenBack;
    m_partial.clear();
    m_heardLanguage = m_takenBackLanguage;
    emit changed(text());
    return true;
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
