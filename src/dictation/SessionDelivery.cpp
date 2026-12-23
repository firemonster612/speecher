#include "dictation/SessionDelivery.h"

#include "core/SettingsStore.h"
#include "core/history/HistoryAudioWriter.h"
#include "core/history/HistoryPolicy.h"

#include <QDebug>

#include <algorithm>
#include <utility>

namespace speecher {

SessionDelivery::SessionDelivery(SettingsStore *settings, TextDeliveryAdapter *delivery, QObject *parent)
    : QObject(parent)
    , m_settings(settings)
    , m_delivery(delivery)
{
    connect(m_delivery, &TextDeliveryAdapter::delivered, this, &SessionDelivery::answer);
}

void SessionDelivery::setHistoryAudioFolder(const QString &folder)
{
    m_audioFolder = folder;
}

void SessionDelivery::keepAudio(const DictationPlan &plan, const Target &target)
{
    discardAudio();
    // A Silent Dictation has no audio, only pictures of a face.
    if (!plan.silent && !m_audioFolder.isEmpty() && keepNow(plan, target) == HistoryKeep::Audio) {
        m_audio = new HistoryAudioWriter(m_audioFolder, this);
    }
}

void SessionDelivery::hear(const QByteArray &pcm)
{
    if (m_audio) {
        m_audio->write(pcm);
    }
}

void SessionDelivery::discardAudio()
{
    if (m_audio) {
        std::exchange(m_audio, nullptr)->discard();
    }
}

void SessionDelivery::deliver(const Words &words)
{
    m_awaited = words;
    ++m_unanswered;
    const OutputSettings &output = words.plan.settings.output;
    m_delivery->deliver(output, makeDeliveryContent(words.text, output.format), words.target, words.plan.app.pasting);
}

void SessionDelivery::drop()
{
    m_awaited.reset();
}

void SessionDelivery::answer(const DeliveryResult &result)
{
    // Answers come in order: one for an earlier delivery, which a shutdown
    // left behind, is never this one's.
    if (--m_unanswered > 0) {
        return;
    }
    const std::optional<Words> words = std::exchange(m_awaited, std::nullopt);
    if (!words) {
        qInfo() << "delivery result ignored after the session moved on";
        return;
    }
    const HistoryOutcome outcome = !result.ok           ? HistoryOutcome::Undelivered
        : result.receipt == DeliveryReceipt::Copied ? HistoryOutcome::Copied
                                                    : HistoryOutcome::Delivered;
    const HistoryEntry entry = historyEntry(*words, outcome);
    const AppSettings &settings = words->plan.settings;
    if (outcome == HistoryOutcome::Delivered && result.receipt != DeliveryReceipt::None && !words->target.secure
        && !words->target.hasSelection() && settings.screenLearning.enabled && settings.correctionLearningEnabled) {
        emit pasted(words->target, words->text, words->plan.profile.profile);
    }
    emit answered(result, *words, entry);
}

HistoryKeep SessionDelivery::keepNow(const DictationPlan &plan, const Target &target) const
{
    // The live setting too: lowering it mid-session applies to this one.
    return std::min(historyKeep(plan.settings.history, plan.app, target),
                    m_settings->dictationSnapshot().history.keeps);
}

HistoryEntry SessionDelivery::historyEntry(const Words &words, HistoryOutcome outcome)
{
    const HistoryKeep keep = keepNow(words.plan, words.target);
    HistoryEntry entry;
    if (keep == HistoryKeep::Audio && m_audio) {
        entry.audioPath = std::exchange(m_audio, nullptr)->finish();
    }
    discardAudio();
    entry.outcome = outcome;
    entry.kept = keep;
    if (keep == HistoryKeep::Nothing) {
        return entry;
    }
    const Target &target = words.target;
    const QString &profile = words.plan.profile.profile;
    entry.kind = target.hasSelection() ? HistoryKind::Edit : HistoryKind::Dictation;
    entry.stats.finishedAt = QDateTime::currentDateTime();
    entry.stats.audioMs = words.listeningMs;
    entry.stats.words = words.count;
    entry.stats.appName = !target.applicationName.isEmpty() ? target.applicationName
        : !target.processName.isEmpty()                     ? target.processName
                                                            : QStringLiteral("Unknown app");
    entry.stats.applicationId = target.applicationId.trimmed();
    entry.stats.profile = profile;
    entry.stats.profileName = isBuiltInWritingProfile(profile)
        ? QString()
        : writingProfileLabel(profile, words.plan.settings.refinement.writingProfiles);
    entry.stats.speechProviders = words.providers.speechRan;
    entry.stats.refinementProviders = words.providers.refinementRan;
    if (keep >= HistoryKeep::Text) {
        // A selection edit's raw text is the instruction spoken.
        entry.text = words.text;
        entry.rawText = words.rawTranscript;
    }
    // Text and audio, but the encoder wrote nothing: the entry keeps text.
    if (keep == HistoryKeep::Audio && entry.audioPath.isEmpty()) {
        entry.kept = HistoryKeep::Text;
    }
    return entry;
}

} // namespace speecher
