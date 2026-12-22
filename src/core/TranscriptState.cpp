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
    return parts.join(' ');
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

void TranscriptState::replaceFinals(const QString &text)
{
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty()) {
        return;
    }
    m_finals = {trimmed};
    m_partial.clear();
    emit changed(this->text());
}

void TranscriptState::startAttempt(const QString &spokenLanguage)
{
    m_attemptBase = text();
    m_attemptLanguage = spokenLanguage;
}

void TranscriptState::replaceAttemptFinals(const QString &attemptText)
{
    if (!attemptText.trimmed().isEmpty()) {
        m_heardLanguage = m_attemptLanguage;
    }
    // Beside text laid out in lines, such as a list, a space would run the
    // last line into the next.
    const bool inLines = m_attemptBase.contains(QLatin1Char('\n')) || attemptText.contains(QLatin1Char('\n'));
    replaceFinals(m_attemptBase + QLatin1Char(inLines ? '\n' : ' ') + attemptText);
}

} // namespace speecher
