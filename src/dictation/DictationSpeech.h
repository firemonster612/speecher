#pragma once

#include "core/AppSettings.h"
#include "core/ProviderAttemptIssue.h"
#include "core/ProviderReadiness.h"
#include "dictation/BetweenAttempts.h"
#include "providers/SpeechAttempts.h"

#include <QObject>
#include <QPointer>
#include <QTimer>

#include <optional>

namespace speecher {

class ProviderRegistry;
class TranscriptRefiner;
class TranscriptState;

// A Dictation Session's speech, from its first speech provider until every
// word heard is in the Raw Transcript: the attempts it opens on the provider,
// through pauses, reconnects and rollovers, the audio held while no attempt
// can take it, and the walk on to the next speech provider when one fails.
// The session keeps the microphone and the states the person sees. Each
// change goes in one order: a command sets the speech's phase, with no word
// to a provider; the session announces its state, so a handler that reacts
// at once finds the speech there too; then proceed() does what the phase asks
// of the provider, whose callbacks find the session settled. The speech tells
// the session when the microphone may start, when the speech has ended and
// when a failure ends it.
class DictationSpeech : public QObject {
    Q_OBJECT

public:
    DictationSpeech(ProviderRegistry *providers, TranscriptState *transcript, QObject *parent = nullptr);

    // A new Dictation Session: nothing the last one's attempt still sends
    // counts, and audio waits for a provider.
    void begin();
    // Takes speech's provider and starts the chain over at it; false when the
    // registry does not offer it.
    bool selectProviders(const SpeechSettings &speech);
    // readyToListen(), then walks the chain on from the provider it is on; the
    // first that prepares gets what was heard meanwhile. refiner's sign-in
    // renews alongside. settings are the session's, which the speech runs
    // with from here on.
    void start(const AppSettings &settings, TranscriptRefiner *refiner,
               std::optional<SpeechCleanup> cleanup = std::nullopt);
    bool cleanedUp() const { return m_attempts->cleanedUp(); }
    // As start(), for a recording whose microphone is long off: the first
    // provider that prepares gets all of it, and ended() follows.
    void transcribe(const AppSettings &settings, const QList<QByteArray> &recording,
                    std::optional<SpeechCleanup> cleanup);
    // The microphone has started for the first attempt; nothing is owed to
    // the provider.
    void listen();
    // Audio from the microphone, which the session took for the speech.
    void hear(const QByteArray &pcm);
    // The person paused, the microphone stopped: the open attempt is to
    // finish the words already spoken, and its end is no rollover.
    void pause();
    // The person resumed: the next attempt is to open, unless the paused one
    // still finishes or a provider prepares.
    void resume();
    // The person stopped. While listening, the open attempt takes the
    // post-roll until proceed(). Nothing once stopping already.
    void stop();
    // Once the session has announced the state the last command stands for,
    // and after a stop while listening its microphone has stopped for good:
    // a paused attempt is told the input ended, a resume's attempt opens, and
    // a stop tells the last attempt the input ended, lets go of one that
    // heard nothing since a resume, or gives audio held meanwhile an attempt
    // of its own; ended() follows once the words are in. Its callbacks may
    // move the session on.
    void proceed();
    // Nothing running reports back, and nothing held is kept.
    void cancel();
    // As cancel(), for a session that ends on what was heard: the words taken
    // back for another attempt are in the transcript again.
    void giveUp();
    // How long a provider may take to prepare before the next is tried. Tests
    // lower it.
    static void setPrepareBudgetMs(int ms);

    // What the system says about the internet; providers that need it are
    // passed over while offline.
    void setReachability(Reachability reachability);
    // No provider has the dictation until the stop tries them again.
    bool unserved() const { return m_unserved; }
    // The speech providers selected, primary first.
    const QStringList &providerIds() const;
    // Whether the chain has fallbacks and issues says why any provider it
    // tried could not help.
    bool triedFallbacks(const QList<ProviderAttemptIssue> &issues) const;
    // Why no speech provider could take the audio: once triedFallbacks(),
    // each provider tried and why; otherwise providerMessage.
    QString failureText(const QString &providerMessage, const QList<ProviderAttemptIssue> &issues) const;

signals:
    // The session starts the microphone, then listen() once it has.
    void readyToListen();
    // Whether providerId's sign-in held: it prepared and takes the dictation
    // from here, or the service turned the sign-in down.
    void signInObserved(const QString &providerId, bool signedIn);
    // An attempt opened on providerId.
    void ran(const QString &providerId);
    // A provider the speech passed over, and why.
    void passedOver(const QString &providerId, speecher::ProviderAttemptIssue::Stage stage,
                    const speecher::ProviderFailure &failure);
    // A provider's sign-in renews before it can take the dictation.
    void renewingSignIn();
    // The keys a provider's preparation read, in the session's settings.
    void secretsResolved(const speecher::AppSettings &settings);
    // Every provider gets another try, whatever went wrong before.
    void startedOver();
    // The transcript holds a failed attempt's words, the most anyone had.
    void wordsMissing(const speecher::SpeechFailure &reason);
    // Every word heard is in the transcript.
    void ended();
    // No provider is left to take the dictation, for failure where one had
    // started. While the session still listens the speech goes on without
    // one, and tries them all again once it stops; after that, the session is
    // to give up.
    void exhausted(const speecher::SpeechFailure &failure);

private:
    using Stage = ProviderAttemptIssue::Stage;
    // Where the speech is in the session, as its own commands set it.
    enum class Phase {
        // No session, or its speech has ended.
        Idle,
        // Before the session listens: the first provider prepares, its
        // attempt opens and the microphone starts.
        Starting,
        Listening,
        Paused,
        Stopping,
    };

    void takeReadyProvider();
    // The current provider's next attempt, as the phase has it.
    void openWhereItStands();
    void passOverSlowProvider();
    void prepareNext();
    void exhaust();
    void startOver();
    TranscriptRefiner *refinerToRenew() const;
    void handleFailure(const SpeechFailure &failure);
    void handleCompleted();
    void noteFailure(const SpeechFailure &failure);
    void switchProvider(const SpeechFailure &failure);
    void rollOver();
    void keepAttempt();
    // What the attempt has answered stays; the next hears the rest again.
    void keepAnswered();
    // Opens the next attempt, after a pause, a rollover or a reconnect, and
    // sends it the audio held for it. False when it failed meanwhile, and what
    // comes of that is under way.
    bool resumeAttempt();
    // Sends the open attempt the audio that waited for one, in order: at
    // once, or, past the connect budget's worth on a live stream, a chunk at
    // a time.
    void sendHeldAudio();
    void catchUp();
    void endSending();
    void endedWhileStopping();
    // The speech ends on what the attempts heard: audio still held gets an
    // attempt of its own first, then ended().
    void end();
    void endInput();
    void finishStop();
    void cancelRetiredAttempt();
    bool offline() const;

    SpeechAttempts *m_attempts;
    Phase m_phase = Phase::Idle;
    // What the speech runs with, from start() until it is cancelled.
    std::optional<AppSettings> m_settings;
    // The refiner whose sign-in renews while starting; the registry owns it.
    QPointer<TranscriptRefiner> m_refiner;
    BetweenAttempts m_between;
    // The most of what is held or sent now that a failed attempt got. One that
    // got no further isn't worth more reconnects, however long it lasted.
    qsizetype m_furthestSent = 0;
    // Runs while a live stream gets held audio a chunk at a time.
    QTimer m_catchUp;
    // The failure that sent the speech on to the next provider, which ends
    // it if none takes over.
    SpeechFailure m_switchFailure;
    // No provider is left while the session listens on.
    bool m_unserved = false;
    // How long one may take to prepare.
    QTimer m_prepareBudget;
    // While stopping: the microphone has stopped, and nothing more is heard.
    bool m_microphoneStopped = false;
    // The stop came while paused, or before a resume's attempt opened: no
    // attempt is open to be told the input ended.
    bool m_noAttemptToFinish = false;
    // Owed to the provider at proceed(): pause() left the open attempt to be
    // told the input ended, resume() the next attempt to open.
    bool m_finishOwed = false;
    bool m_openOwed = false;
    // The attempt a resume opened with nothing held for it, until it hears
    // audio; 0 for none.
    quint64 m_emptyResumedAttempt = 0;
    // That attempt, let go by a stop; its provider is told at proceed().
    quint64 m_retiredAttempt = 0;
};

} // namespace speecher
