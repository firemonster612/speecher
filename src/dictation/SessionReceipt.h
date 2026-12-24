#pragma once

#include "dictation/DictationPorts.h"
#include "dictation/DictationTypes.h"
#include "dictation/PopupPresentation.h"
#include "providers/SpeechTranscriber.h"

#include <QString>
#include <QStringList>

namespace speecher {

// What a Dictation Session has to say for itself once it ends, beside where
// the words went: which services ran and which let it down, whether words may
// be missing and whether they went out as spoken.
class SessionReceipt {
public:
    void noteIssue(const ProviderAttemptIssue &issue);
    void forgetSpeechIssues();
    void noteRan(ProviderRole role, const QString &providerId);
    // Part of the dictation may be missing, for this reason; the last one is
    // told.
    void noteWordsMissing(const SpeechFailure &failure);
    bool wordsMissing() const { return !m_speechWarning.isEmpty(); }
    // The Raw Transcript goes out in place of a refinement asked for.
    void setUsedRawTranscript(bool used);
    // A follow-up's receipt counts the services before it too, earliest first.
    void addEarlierServices(const SessionReceipt &before);

    const ProviderHistory &providers() const { return m_providers; }
    // Why each speech service that couldn't take the dictation couldn't.
    QList<ProviderAttemptIssue> speechIssues() const;
    // What the popup says of a delivery that went out. The chains are the
    // services the session could walk, by role: one without a fallback ends
    // as it always has, its failures unnamed.
    DictationOutcome outcome(const DeliveryResult &result, const QStringList &speechChain,
                             const QStringList &refinementChain, const ProviderLabels &labels) const;
    // What it says of one that failed with message.
    QString failureText(const QString &message) const;

private:
    ProviderHistory m_providers;
    QString m_speechWarning;
    bool m_usedRawTranscript = false;
};

} // namespace speecher
