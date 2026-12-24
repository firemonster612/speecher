#pragma once

#include "core/history/HistoryEntry.h"
#include "dictation/DictationPlan.h"
#include "dictation/DictationPorts.h"

#include <QObject>
#include <QString>

#include <optional>

namespace speecher {

class SessionRecording;
class SettingsStore;

// What a Dictation Session leaves behind: its words, handed to the platform's
// delivery, and with the answer the entry History may keep of it.
class SessionDelivery : public QObject {
    Q_OBJECT

public:
    // The words that go out, and what History records of them.
    struct Words {
        QString text;
        // Spoken words, as Insights counts them.
        int count = 0;
        int listeningMs = 0;
        // Nothing when speech cleaned the words up as it heard them.
        std::optional<QString> rawTranscript;
        ProviderHistory providers;
        Target target;
        DictationPlan plan;
        // Some of what was said isn't in the text.
        bool wordsMissing = false;
    };

    // recording is the session's, whose audio goes into the entry or goes.
    SessionDelivery(SettingsStore *settings, TextDeliveryAdapter *delivery, SessionRecording *recording,
                    QObject *parent);

    // answered() follows, never from inside, unless drop() comes first.
    void deliver(const Words &words);
    // A delivery under way finishes, and its answer is dropped.
    void drop();

signals:
    // Words went into a Target whose corrections may be learned from; before
    // answered().
    void pasted(const speecher::Target &target, const QString &text, const QString &profile);
    // What became of the words, and what History may keep of them: the least
    // of What Speecher Keeps (as the session started and as it is now), the
    // app's choice and a password field's Stats.
    void answered(const speecher::DeliveryResult &result, const speecher::SessionDelivery::Words &words,
                  const speecher::HistoryEntry &entry);

private:
    void answer(const DeliveryResult &result);
    HistoryKeep keepNow(const DictationPlan &plan, const Target &target) const;
    HistoryEntry historyEntry(const Words &words, HistoryOutcome outcome);

    SettingsStore *m_settings;
    TextDeliveryAdapter *m_delivery;
    SessionRecording *m_recording;
    std::optional<Words> m_awaited;
    // Deliveries asked for and not yet answered, a dropped one's included.
    int m_unanswered = 0;
};

} // namespace speecher
