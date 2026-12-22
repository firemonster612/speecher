#include "dictation/SessionReceipt.h"

#include <QDebug>

namespace speecher {
namespace {

void addMissing(QStringList &ids, const QStringList &added)
{
    for (const QString &id : added) {
        if (!ids.contains(id)) {
            ids.append(id);
        }
    }
}

QString partMissing(const QString &reason)
{
    return QStringLiteral("Part of the dictation may be missing. ") + reason;
}

} // namespace

void SessionReceipt::noteIssue(const ProviderAttemptIssue &issue)
{
    qWarning().noquote() << "provider unavailable role=" << int(issue.role) << "provider=" + issue.providerId
                         << "stage=" << int(issue.stage) << "message=" + issue.message;
    m_providers.issues.append(issue);
}

void SessionReceipt::noteRan(ProviderRole role, const QString &providerId)
{
    addMissing(role == ProviderRole::Speech ? m_providers.speechRan : m_providers.refinementRan, {providerId});
}

// A failure while finishing says what went wrong; a service that never took
// the audio in time took too long to start; any other dropped the stream.
void SessionReceipt::noteWordsMissing(const SpeechFailure &failure)
{
    if (failure.phase == SpeechPhase::Finalize) {
        m_speechWarning = partMissing(failure.message);
    } else if (failure.phase == SpeechPhase::Connect && failure.kind == ProviderFailureKind::Timeout) {
        m_speechWarning = partMissing(QStringLiteral("A speech service took too long to start."));
    } else {
        m_speechWarning = partMissing(QStringLiteral("The connection dropped."));
    }
}

void SessionReceipt::noteAudioDropped()
{
    if (m_speechWarning.isEmpty()) {
        m_speechWarning = partMissing(QStringLiteral("Too much was said while earlier words were still transcribed."));
    }
}

void SessionReceipt::setUsedRawTranscript(bool used)
{
    m_usedRawTranscript = used;
}

void SessionReceipt::addEarlierServices(const SessionReceipt &before)
{
    ProviderHistory merged = before.m_providers;
    addMissing(merged.speechRan, m_providers.speechRan);
    addMissing(merged.refinementRan, m_providers.refinementRan);
    m_providers.speechRan = merged.speechRan;
    m_providers.refinementRan = merged.refinementRan;
}

DictationOutcome SessionReceipt::outcome(const DeliveryResult &result, const QStringList &speechChain,
                                         const QStringList &refinementChain, const ProviderLabels &labels) const
{
    ProviderHistory providers = m_providers;
    providers.issues.removeIf([&](const ProviderAttemptIssue &issue) {
        return (issue.role == ProviderRole::Speech ? speechChain : refinementChain).size() < 2;
    });
    return dictationOutcome(result.message, result.receipt == DeliveryReceipt::Copied, providers, m_usedRawTranscript,
                            m_speechWarning, labels);
}

QString SessionReceipt::failureText(const QString &message) const
{
    return m_speechWarning.isEmpty() ? message : message + popupMessageSeparator() + m_speechWarning;
}

} // namespace speecher
