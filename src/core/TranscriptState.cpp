#include "core/TranscriptState.h"

namespace speecher {

TranscriptState::TranscriptState(QObject *parent)
    : QObject(parent)
{
}

QString TranscriptState::text() const
{
    QStringList parts = m_finals;
    if (const QString partial = m_partial.simplified(); !partial.isEmpty()) {
        parts << partial;
    }
    QString joined = parts.value(0);
    for (qsizetype i = 1; i < parts.size(); ++i) {
        // Beside text laid out in lines, such as a list, a space would run
        // one line into the next.
        const bool inLines = parts.at(i - 1).contains(QLatin1Char('\n')) || parts.at(i).contains(QLatin1Char('\n'));
        joined += QLatin1Char(inLines ? '\n' : ' ') + parts.at(i);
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
        m_finals << cleaned;
        m_heardLanguage = m_attemptLanguage;
    }
    m_partial.clear();
    emit changed(text());
}

void TranscriptState::startAttempt(const QString &spokenLanguage)
{
    m_attemptBase = text();
    m_attemptLanguage = spokenLanguage;
}

void TranscriptState::replaceAttemptFinals(const QString &attemptText)
{
    const QString attempt = attemptText.trimmed();
    if (!attempt.isEmpty()) {
        m_heardLanguage = m_attemptLanguage;
    }
    QStringList finals{m_attemptBase, attempt};
    finals.removeAll(QString());
    if (finals.isEmpty()) {
        return;
    }
    m_finals = finals;
    m_partial.clear();
    emit changed(text());
}

} // namespace speecher
