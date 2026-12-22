#pragma once

#include "core/AppSettings.h"
#include "core/ProviderChain.h"
#include "providers/SpeakerTracker.h"
#include "providers/VoicePrinter.h"
#include "providers/SpeechTranscriber.h"
#include "providers/TranscriptRefiner.h"

#include <QHash>
#include <QVector>

#include <functional>

namespace speecher {

// A provider as the registry offers it. What the UI says about one is the
// UI's wording.
struct ProviderDescriptor {
    QString id;
    QString label;
    // Refinement providers only: this one can read a screenshot of the target
    // as context, which is what the setting offering that is gated on.
    bool supportsScreenshotContext = false;
};
// The descriptors' ids, in their order.
QStringList providerIds(const QList<ProviderDescriptor> &providers);

class ProviderRegistry : public QObject {
    Q_OBJECT

public:
    using SpeechFactory = std::function<SpeechTranscriber *(QObject *)>;
    using RefinementFactory = std::function<TranscriptRefiner *(QObject *)>;

    // Null while its model isn't downloaded.
    using SpeakerTrackerFactory = std::function<SpeakerTracker *(const LocalRunsOn &runsOn, SpeakerTracker::Mode mode, QObject *parent)>;
    using VoicePrinterFactory = std::function<VoicePrinter *(QObject *parent)>;

    explicit ProviderRegistry(QObject *parent = nullptr);

    void registerSpeechProvider(const ProviderDescriptor &descriptor, SpeechFactory factory);
    void registerRefinementProvider(const ProviderDescriptor &descriptor, RefinementFactory factory);
    // Tells a call's speakers apart, always on this computer.
    void registerSpeakerTracker(SpeakerTrackerFactory factory);
    // Tells how a voice sounds, always on this computer too.
    void registerVoicePrinter(VoicePrinterFactory factory);

    QList<ProviderDescriptor> speechProviders() const;
    // The ids of the speech providers the person can use: every one but the
    // cloud services they have not added (cloudServiceAdded).
    QStringList offeredSpeechProviders(const SpeechSettings &speech) const;
    // The id itself for one this registry does not offer.
    QString speechProviderLabel(const QString &id) const;
    QList<ProviderDescriptor> refinementProviders() const;
    // The id itself for one this registry does not offer.
    QString refinementProviderLabel(const QString &id) const;
    // ProviderDescriptor::supportsScreenshotContext; false for one this
    // registry does not offer.
    bool refinementProviderReadsScreenshots(const QString &id) const;
    // Both, by role, for as long as the registry lives.
    ProviderLabels labels() const;
    // Whether this registry has the speech service, for planDictation, which
    // passes over a profile's speech service it lacks.
    std::function<bool(const QString &service)> offersSpeech() const;

    SpeechTranscriber *speechProvider(const QString &id);
    TranscriptRefiner *refinementProvider(const QString &id);

    // Fresh, caller-owned instances for work that must not share the cached
    // ones with live dictation (a transcriber holds one attempt at a time).
    // Null for an unknown id.
    SpeechTranscriber *createSpeechProvider(const QString &id, QObject *parent);
    TranscriptRefiner *createRefinementProvider(const QString &id, QObject *parent);
    // For a call as it runs; null where this computer can't.
    SpeakerTracker *createSpeakerTracker(const LocalRunsOn &runsOn, SpeakerTracker::Mode mode, QObject *parent) const;
    // Whether this Speecher can tell voices apart, once it has the model.
    bool printsVoices() const;
    // Null where this computer can't.
    VoicePrinter *createVoicePrinter(QObject *parent) const;

private:
    struct SpeechEntry {
        ProviderDescriptor descriptor;
        SpeechFactory factory;
        SpeechTranscriber *instance = nullptr;
    };

    struct RefinementEntry {
        ProviderDescriptor descriptor;
        RefinementFactory factory;
        TranscriptRefiner *instance = nullptr;
    };

    QHash<QString, SpeechEntry> m_speech;
    QHash<QString, RefinementEntry> m_refinement;
    SpeakerTrackerFactory m_speakerTracker;
    VoicePrinterFactory m_voicePrinter;
};

} // namespace speecher
