#include "providers/ProviderRegistry.h"

#include "core/CloudSpeechServices.h"

#include <algorithm>

namespace speecher {

namespace {

void sortProviders(QList<ProviderDescriptor> &providers)
{
    std::sort(providers.begin(), providers.end(), [](const ProviderDescriptor &left, const ProviderDescriptor &right) {
        if (left.label == right.label) {
            return left.id < right.id;
        }
        return left.label < right.label;
    });
}

} // namespace

QStringList providerIds(const QList<ProviderDescriptor> &providers)
{
    QStringList ids;
    for (const ProviderDescriptor &provider : providers) {
        ids << provider.id;
    }
    return ids;
}

ProviderRegistry::ProviderRegistry(QObject *parent)
    : QObject(parent)
{
}

void ProviderRegistry::registerSpeechProvider(const ProviderDescriptor &descriptor, SpeechFactory factory)
{
    m_speech.insert(descriptor.id, SpeechEntry{descriptor, std::move(factory), nullptr});
}

void ProviderRegistry::registerRefinementProvider(const ProviderDescriptor &descriptor, RefinementFactory factory)
{
    m_refinement.insert(descriptor.id, RefinementEntry{descriptor, std::move(factory), nullptr});
}

void ProviderRegistry::registerSpeakerTracker(SpeakerTrackerFactory factory)
{
    m_speakerTracker = std::move(factory);
}

SpeakerTracker *ProviderRegistry::createSpeakerTracker(const LocalRunsOn &runsOn, SpeakerTracker::Mode mode, QObject *parent) const
{
    return m_speakerTracker ? m_speakerTracker(runsOn, mode, parent) : nullptr;
}

void ProviderRegistry::registerVoicePrinter(VoicePrinterFactory factory)
{
    m_voicePrinter = std::move(factory);
}

bool ProviderRegistry::printsVoices() const
{
    return bool(m_voicePrinter);
}

VoicePrinter *ProviderRegistry::createVoicePrinter(QObject *parent) const
{
    return m_voicePrinter ? m_voicePrinter(parent) : nullptr;
}

QList<ProviderDescriptor> ProviderRegistry::speechProviders() const
{
    QList<ProviderDescriptor> providers;
    for (const SpeechEntry &entry : m_speech) {
        providers << entry.descriptor;
    }
    sortProviders(providers);
    return providers;
}

QStringList ProviderRegistry::offeredSpeechProviders(const SpeechSettings &speech) const
{
    return withoutUnaddedCloudServices(providerIds(speechProviders()), speech);
}

QList<ProviderDescriptor> ProviderRegistry::refinementProviders() const
{
    QList<ProviderDescriptor> providers;
    for (const RefinementEntry &entry : m_refinement) {
        providers << entry.descriptor;
    }
    sortProviders(providers);
    return providers;
}

QString ProviderRegistry::speechProviderLabel(const QString &id) const
{
    const auto entry = m_speech.constFind(id);
    return entry == m_speech.cend() ? id : entry->descriptor.label;
}

QString ProviderRegistry::refinementProviderLabel(const QString &id) const
{
    const auto entry = m_refinement.constFind(id);
    return entry == m_refinement.cend() ? id : entry->descriptor.label;
}

bool ProviderRegistry::refinementProviderReadsScreenshots(const QString &id) const
{
    const auto entry = m_refinement.constFind(id);
    return entry != m_refinement.cend() && entry->descriptor.supportsScreenshotContext;
}

ProviderLabels ProviderRegistry::labels() const
{
    return [this](ProviderRole role, const QString &id) {
        return role == ProviderRole::Speech ? speechProviderLabel(id) : refinementProviderLabel(id);
    };
}

std::function<bool(const QString &service)> ProviderRegistry::offersSpeech() const
{
    return [this](const QString &service) { return m_speech.contains(service); };
}

SpeechTranscriber *ProviderRegistry::speechProvider(const QString &id)
{
    auto it = m_speech.find(id);
    if (it == m_speech.end()) {
        return nullptr;
    }
    if (!it->instance) {
        it->instance = it->factory(this);
    }
    return it->instance;
}

SpeechTranscriber *ProviderRegistry::createSpeechProvider(const QString &id, QObject *parent)
{
    const auto it = m_speech.constFind(id);
    return it == m_speech.constEnd() ? nullptr : it->factory(parent);
}

TranscriptRefiner *ProviderRegistry::createRefinementProvider(const QString &id, QObject *parent)
{
    const auto it = m_refinement.constFind(id);
    return it == m_refinement.constEnd() ? nullptr : it->factory(parent);
}

TranscriptRefiner *ProviderRegistry::refinementProvider(const QString &id)
{
    auto it = m_refinement.find(id);
    if (it == m_refinement.end()) {
        return nullptr;
    }
    if (!it->instance) {
        it->instance = it->factory(this);
    }
    return it->instance;
}

} // namespace speecher
