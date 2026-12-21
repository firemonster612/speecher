#pragma once

#include "core/history/HistoryEntry.h"
#include "dictation/DictationPlan.h"
#include "dictation/DictationPorts.h"

#include <QByteArray>
#include <QObject>
#include <QPointer>
#include <QString>

#include <optional>

namespace speecher {

class HistoryAudioWriter;
class SettingsStore;

// What a Dictation Session leaves behind: its words, handed to the platform's
// delivery, and with the answer the entry History may keep of it, its audio
// written as the session hears it.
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
    };

    SessionDelivery(SettingsStore *settings, TextDeliveryAdapter *delivery, QObject *parent);

    // Where History keeps dictations' audio while What Speecher Keeps is Text
    // and audio; empty keeps none.
    void setHistoryAudioFolder(const QString &folder);
    // Keeps the audio heard from here on where History keeps audio of a
    // session with this plan into target; audio no entry took goes.
    void keepAudio(const DictationPlan &plan, const Target &target);
    void hear(const QByteArray &pcm);
    void discardAudio();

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
    std::optional<Words> m_awaited;
    // Deliveries asked for and not yet answered, a dropped one's included.
    int m_unanswered = 0;
    QString m_audioFolder;
    // Deletes itself once done.
    QPointer<HistoryAudioWriter> m_audio;
};

} // namespace speecher
