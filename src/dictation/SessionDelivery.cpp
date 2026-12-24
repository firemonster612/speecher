#include "dictation/SessionDelivery.h"

#include "core/SettingsStore.h"
#include "core/history/HistoryPolicy.h"
#include "dictation/SessionRecording.h"

#include <QDebug>

#include <algorithm>
#include <utility>

namespace speecher {

SessionDelivery::SessionDelivery(SettingsStore *settings, TextDeliveryAdapter *delivery, SessionRecording *recording,
                                 QObject *parent)
    : QObject(parent)
    , m_settings(settings)
    , m_delivery(delivery)
    , m_recording(recording)
{
    connect(m_delivery, &TextDeliveryAdapter::delivered, this, &SessionDelivery::answer);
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
    const bool undelivered = outcome == HistoryOutcome::Undelivered;
    const bool keepsAudio = keep == HistoryKeep::Audio;
    // Words that aren't in the text, or that reached nobody, may still be only
    // in the recording, which is the session's to let go of.
    const QString audio = words.wordsMissing ? QString()
        : !undelivered                       ? m_recording->take(keepsAudio)
        : keepsAudio                         ? m_recording->finishFile()
                                             : QString();
    HistoryEntry entry;
    if (keep > HistoryKeep::Nothing) {
        entry = dictationEntry(words.plan, words.target);
    }
    entry.outcome = outcome;
    entry.kept = keep;
    if (keep == HistoryKeep::Nothing) {
        return entry;
    }
    entry.audioPath = audio;
    entry.stats.finishedAt = QDateTime::currentDateTime();
    entry.stats.audioMs = words.listeningMs;
    entry.stats.words = words.count;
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
