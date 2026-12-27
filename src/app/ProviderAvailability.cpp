#include "app/ProviderAvailability.h"

#include "app/NetworkReachability.h"
#include "providers/ChatGptAccount.h"
#include "providers/ProviderProbe.h"
#include "providers/ProviderRegistry.h"

namespace speecher {

ProviderAvailability::ProviderAvailability(const NetworkReachability &reachability, QObject *parent)
    : QObject(parent)
    , m_reachability(reachability)
{
    auto *plan = ChatGptAccount::instance();
    connect(plan, &ChatGptAccount::accountChanged, this, [this, plan] {
        const auto id = providerKey(ProviderId::AstraPlan);
        if (plan->busy()) {
            m_checkingSignIns.insert(id, 0);
        } else {
            m_checkingSignIns.remove(id);
            m_signedIn.insert(id, plan->signedIn());
            m_signInCheckFailures.insert(id, plan->error());
            // GPT Live Transcribe streams with the same sign-in. A failed
            // check may be the helper's alone, which streaming doesn't need;
            // Speecher's own sign-in found missing is checked again.
            const auto codex = providerKey(ProviderId::Codex);
            if (plan->signedIn()) m_signedIn.insert(codex, true);
            else if (plan->error().isEmpty()) {
                m_signedIn.remove(codex);
                // A check that read the sign-in before it went says nothing now.
                m_checkingSignIns.remove(codex);
            }
        }
        emit changed();
    });
    connect(&reachability, &NetworkReachability::changed, this, &ProviderAvailability::changed);
}

void ProviderAvailability::noteSignIn(const QString &providerId, bool signedIn)
{
    if (m_signedIn.value(providerId, !signedIn) == signedIn) {
        return;
    }
    m_signedIn.insert(providerId, signedIn);
    emit changed();
}

void ProviderAvailability::forgetSignIn(const QString &providerId)
{
    if (m_signedIn.remove(providerId)) emit changed();
}

void ProviderAvailability::checkSpeechSignIns(ProviderRegistry &registry, const AppSettings &settings)
{
    for (const ProviderDescriptor &descriptor : registry.speechProviders()) {
        if (!providerSignsIn(descriptor.id) || checkingSignIn(descriptor.id)) {
            continue;
        }
        if (descriptor.id == providerKey(ProviderId::AstraPlan)) {
            ChatGptAccount::instance()->check(settings.accounts);
            continue;
        }
        checkSpeechSignIn(registry, settings, descriptor.id);
    }
}

void ProviderAvailability::recheckChatGptSignIn(ProviderRegistry &registry, const AppSettings &settings)
{
    const QString codex = providerKey(ProviderId::Codex);
    m_signedIn.remove(codex);
    m_signedIn.remove(providerKey(ProviderId::AstraPlan));
    checkSpeechSignIn(registry, settings, codex);
    ChatGptAccount::instance()->check(settings.accounts);
}

void ProviderAvailability::checkSpeechSignIn(ProviderRegistry &registry, const AppSettings &settings, const QString &id)
{
    // An instance of its own, so the check never touches dictation's.
    SpeechTranscriber *provider = registry.createSpeechProvider(id, &registry);
    m_signInCheckFailures.remove(id);
    if (!provider) {
        m_checkingSignIns.remove(id);
        emit changed();
        return;
    }
    const quint64 number = ++m_lastSignInCheck;
    m_checkingSignIns.insert(id, number);
    emit changed();
    const auto note = [this, id, provider, number](const std::optional<ProviderFailure> &failure) {
        provider->deleteLater();
        if (m_checkingSignIns.value(id) != number) {
            return;
        }
        m_checkingSignIns.remove(id);
        const bool unreached = failure
            && (failure->kind == ProviderFailureKind::Network || failure->kind == ProviderFailureKind::Timeout);
        if (unreached) {
            m_signInCheckFailures.insert(id, failure->message);
        } else {
            m_signedIn.insert(id, !failure);
        }
        emit changed();
    };
    std::optional<PreparationJob> job = provider->createPrepareJob(settings.speech, settings.accounts);
    if (!job || !job->run) {
        note(provider->prepare(settings.speech, settings.accounts));
        return;
    }
    runProviderProbe<std::optional<ProviderFailure>>(&registry, this, std::move(job->run), note);
}

void ProviderAvailability::addTo(LiveFacts &facts) const
{
    facts.reachability = m_reachability.reachability();
    facts.signedIn = m_signedIn;
}

} // namespace speecher
