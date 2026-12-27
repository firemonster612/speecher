#include "dictation/DictationSpeech.h"

#include "core/settings/SpokenLanguages.h"
#include "providers/SpeechAudio.h"

#include <QDebug>

#include <algorithm>
#include <utility>

namespace speecher {
namespace {
// How much a live stream may get at once, as after a slow connect.
constexpr qsizetype kMostAtOnceBytes = qsizetype(10) * kSpeechBytesPerSecond;
int s_prepareBudgetMs = 10000;
}

DictationSpeech::DictationSpeech(ProviderRegistry *providers, TranscriptState *transcript, QObject *parent)
    : QObject(parent)
    , m_attempts(new SpeechAttempts(providers, SpeechAttempts::Transcribers::Shared, transcript, this))
{
    m_prepareBudget.setSingleShot(true);
    connect(&m_prepareBudget, &QTimer::timeout, this, &DictationSpeech::passOverSlowProvider);
    m_catchUp.setInterval(kSpeechCatchUpIntervalMs);
    m_catchUp.setTimerType(Qt::PreciseTimer);
    connect(&m_catchUp, &QTimer::timeout, this, &DictationSpeech::catchUp);
    // A late word never repaints the preview once refinement has it.
    m_attempts->setAcceptsText([this] { return m_phase != Phase::Idle; });
    connect(m_attempts, &SpeechAttempts::completed, this, &DictationSpeech::handleCompleted);
    connect(m_attempts, &SpeechAttempts::failed, this, &DictationSpeech::handleFailure);
    connect(m_attempts, &SpeechAttempts::finalized, this, [this] {
        if (m_between.noteAnswered(m_attempts->transcriber()->answeredBytes())) {
            m_attempts->markAnswered(m_between.answeredWhatIsHeardAgain());
        }
    });
    SpeechChain *chain = m_attempts->chain();
    connect(chain, &SpeechChain::passedOver, this, &DictationSpeech::passedOver);
    connect(chain, &SpeechChain::passedOver, this, [this] { m_prepareBudget.start(s_prepareBudgetMs); });
    connect(chain, &SpeechChain::renewingSignIn, this, &DictationSpeech::renewingSignIn);
    connect(chain, &SpeechChain::secretsResolved, this, [this](const AppSettings &settings) {
        if (m_between.awaitingProvider && m_settings) {
            m_settings = settings;
            emit secretsResolved(settings);
        }
    });
    connect(chain, &SpeechChain::ready, this, &DictationSpeech::takeReadyProvider);
    connect(chain, &SpeechChain::exhausted, this, &DictationSpeech::exhaust);
}

void DictationSpeech::begin()
{
    // The last session's attempt has ended; nothing it still sends counts.
    m_attempts->forgetAttempt();
    m_settings.reset();
    m_between = {};
    m_between.awaitingProvider = true;
    m_unserved = false;
    m_furthestSent = 0;
    m_emptyResumedAttempt = 0;
    m_retiredAttempt = 0;
    m_finishOwed = false;
    m_openOwed = false;
    // A failure that switched the last session's provider says nothing of this one.
    m_switchFailure = {};
    m_phase = Phase::Starting;
}

bool DictationSpeech::selectProviders(const SpeechSettings &speech)
{
    if (!m_attempts->acquire(speech.services.main())) {
        return false;
    }
    m_attempts->chain()->begin(serviceChain(speech));
    return true;
}

void DictationSpeech::start(const AppSettings &settings, TranscriptRefiner *refiner,
                            std::optional<SpeechCleanup> cleanup)
{
    m_settings = settings;
    // Don't wait on an unrelated account before starting one-pass dictation.
    const auto &speech = settings.speech.services;
    m_refiner = cleanup && cleanup->services.contains(speech.main()) ? nullptr : refiner;
    m_attempts->setCleanup(std::move(cleanup));
    // The microphone waits for no provider: what it hears is held for the
    // first that prepares.
    if (m_phase == Phase::Starting) {
        emit readyToListen();
    }
    m_prepareBudget.start(s_prepareBudgetMs);
    m_attempts->chain()->prepare(settings, refinerToRenew());
}

void DictationSpeech::setPrepareBudgetMs(int ms)
{
    s_prepareBudgetMs = ms;
}

void DictationSpeech::transcribe(const AppSettings &settings, const QList<QByteArray> &recording,
                                 std::optional<SpeechCleanup> cleanup)
{
    m_phase = Phase::Stopping;
    m_microphoneStopped = true;
    for (const QByteArray &pcm : recording) {
        m_between.hold(pcm);
    }
    // Asked for again, so every service gets its try.
    m_attempts->chain()->forgetOutOfUsage();
    start(settings, nullptr, std::move(cleanup));
}

// While starting, the refiner's sign-in renews alongside the speech
// provider's, so refinement need not wait for it later.
TranscriptRefiner *DictationSpeech::refinerToRenew() const
{
    return m_phase == Phase::Starting ? m_refiner.data() : nullptr;
}

void DictationSpeech::setReachability(Reachability reachability)
{
    m_attempts->chain()->setReachability(reachability);
}

const QStringList &DictationSpeech::providerIds() const
{
    return m_attempts->chain()->providerIds();
}

bool DictationSpeech::triedFallbacks(const QList<ProviderAttemptIssue> &issues) const
{
    return m_attempts->triedFallbacks(issues);
}

QString DictationSpeech::failureText(const QString &providerMessage, const QList<ProviderAttemptIssue> &issues) const
{
    return m_attempts->failureText(providerMessage, issues);
}

void DictationSpeech::hear(const QByteArray &pcm)
{
    if (m_between.holdsAudio()) {
        m_between.hold(pcm);
        return;
    }
    // None once no provider is left: the speech is ending.
    if (m_attempts->transcriber()) {
        m_emptyResumedAttempt = 0;
        m_between.noteSent(pcm);
        m_attempts->sendAudio(pcm);
    }
}

// The prepared provider takes over where the session is: it opens the attempt
// for what was heard so far.
void DictationSpeech::takeReadyProvider()
{
    if (!m_between.awaitingProvider || !m_settings) {
        qInfo() << "speech preparation result ignored";
        return;
    }
    m_prepareBudget.stop();
    emit signInObserved(m_attempts->chain()->currentId(), true);
    m_between.awaitingProvider = false;
    openWhereItStands();
}

void DictationSpeech::openWhereItStands()
{
    switch (m_phase) {
    case Phase::Starting:
    case Phase::Listening:
        resumeAttempt();
        break;
    case Phase::Paused:
        // What was heard before the pause goes to it now, as a pause would
        // send it; otherwise resume opens its first attempt.
        if (m_between.hasHeldAudio()) {
            if (resumeAttempt()) {
                m_between.finishingPausedAttempt = true;
                endInput();
            }
        }
        break;
    case Phase::Stopping:
        endedWhileStopping();
        break;
    case Phase::Idle:
        break;
    }
}

void DictationSpeech::passOverSlowProvider()
{
    if (!m_between.awaitingProvider) {
        return;
    }
    qWarning() << "speech provider still preparing past its budget";
    SpeechChain *chain = m_attempts->chain();
    chain->cancel();
    m_switchFailure = {0, QStringLiteral("It took too long to start"), false, SpeechPhase::Connect,
                       ProviderFailureKind::Timeout};
    emit passedOver(chain->currentId(), Stage::Prepare, {m_switchFailure.kind, m_switchFailure.message});
    prepareNext();
}

void DictationSpeech::prepareNext()
{
    if (!m_attempts->chain()->nextRemains()) {
        exhaust();
        return;
    }
    m_prepareBudget.start(s_prepareBudgetMs);
    m_attempts->chain()->prepareNext(*m_settings, refinerToRenew());
}

// No provider is left. While the person may still talk, what they say waits
// for the stop, which tries them all once more; after that, the session gives
// up, unless one was only skipped so far.
void DictationSpeech::exhaust()
{
    m_prepareBudget.stop();
    const bool ends = m_phase == Phase::Stopping && m_microphoneStopped;
    if (ends && m_attempts->chain()->skippedOutOfUsage()) {
        startOver();
        return;
    }
    m_unserved = !ends;
    if (ends || m_phase != Phase::Stopping) {
        emit exhausted(m_switchFailure);
    }
}

void DictationSpeech::startOver()
{
    m_unserved = false;
    SpeechChain *chain = m_attempts->chain();
    chain->forgetOutOfUsage();
    chain->begin(QStringList(chain->providerIds()));
    emit startedOver();
    m_prepareBudget.start(s_prepareBudgetMs);
    chain->prepare(*m_settings);
}

// Retires the current attempt's provider and walks on to the next. Nothing it
// sends from here on counts.
void DictationSpeech::switchProvider(const SpeechFailure &failure)
{
    m_switchFailure = failure;
    m_between.awaitingProvider = true;
    m_attempts->release();
    prepareNext();
}

// The current speech provider is done with this dictation, whether another
// takes over or none is left. One that never connected couldn't be reached,
// one that turned the audio away says why, and any other dropped.
void DictationSpeech::noteFailure(const SpeechFailure &failure)
{
    const bool turnedAway = failure.kind == ProviderFailureKind::RateLimited
        || failure.kind == ProviderFailureKind::Authentication || failure.kind == ProviderFailureKind::Unavailable;
    if (failure.kind == ProviderFailureKind::RateLimited) {
        m_attempts->chain()->noteOutOfUsage();
    }
    emit passedOver(m_attempts->chain()->currentId(),
                    failure.phase == SpeechPhase::Connect || turnedAway ? Stage::Connect : Stage::Interrupted,
                    {failure.kind, failure.message, failure.httpStatus});
}

bool DictationSpeech::offline() const
{
    return m_settings
        && m_attempts->chain()->offlineFor(ProviderRole::Speech, m_attempts->chain()->currentId(), *m_settings);
}

void DictationSpeech::pause()
{
    if (m_phase != Phase::Listening) {
        return;
    }
    m_phase = Phase::Paused;
    // Nothing is owed to the provider when no attempt is open to finish: a
    // resume's attempt has not opened yet, or, between providers, the next
    // one's readiness sends the words. Nor when paused again before the last
    // pause's attempt finished: it is still finishing, and what was heard
    // since waits in m_between.
    const bool attemptOpen = !std::exchange(m_openOwed, false);
    if (!attemptOpen || m_between.finishingPausedAttempt || m_between.awaitingProvider) {
        return;
    }
    // Its end is no rollover, whenever it comes.
    m_between.finishingPausedAttempt = true;
    m_finishOwed = true;
}

void DictationSpeech::resume()
{
    if (m_phase != Phase::Paused) {
        return;
    }
    m_phase = Phase::Listening;
    qInfo() << "speech resumes pausedAttemptFinished=" << !m_between.finishingPausedAttempt;
    // A paused attempt still finishing opens the next one as it ends; between
    // providers, the next one's readiness does.
    m_openOwed = !m_between.finishingPausedAttempt && !m_between.awaitingProvider;
}

void DictationSpeech::stop()
{
    if (m_phase != Phase::Listening && m_phase != Phase::Paused) {
        return;
    }
    m_noAttemptToFinish = m_phase == Phase::Paused || std::exchange(m_openOwed, false);
    // Nothing reached the attempt a resume opened, as when the microphone
    // would not restart: it is let go before the session shows Stopping, so
    // nothing it sends counts, and is told at proceed(). Post-roll, if the
    // microphone ran, waits for an attempt of its own.
    if (m_phase == Phase::Listening && m_emptyResumedAttempt == m_attempts->currentId()) {
        m_retiredAttempt = std::exchange(m_emptyResumedAttempt, 0);
        m_attempts->forgetAttempt();
        m_between.endedDuringStop = true;
    }
    m_phase = Phase::Stopping;
    m_microphoneStopped = false;
}

void DictationSpeech::proceed()
{
    const Phase phase = m_phase;
    // A pause owes the open attempt the end of its input, unless the attempt
    // ended meanwhile. The provider may report its end from inside
    // finishInput() and move the session on, which ends this call.
    if (std::exchange(m_finishOwed, false) && m_between.finishingPausedAttempt) {
        endInput();
        if (m_phase != phase) {
            return;
        }
    }
    switch (m_phase) {
    case Phase::Listening:
        if (std::exchange(m_openOwed, false) && !m_between.finishingPausedAttempt
            && !m_between.awaitingProvider) {
            const bool nothingHeld = !m_between.hasHeldAudio();
            if (resumeAttempt() && nothingHeld) {
                m_emptyResumedAttempt = m_attempts->currentId();
            }
        }
        break;
    case Phase::Stopping:
        finishStop();
        break;
    case Phase::Idle:
    case Phase::Starting:
    case Phase::Paused:
        break;
    }
}

void DictationSpeech::finishStop()
{
    if (std::exchange(m_microphoneStopped, true)) {
        return;
    }
    cancelRetiredAttempt();
    if (m_unserved) {
        startOver();
        return;
    }
    // The last attempt ended during the stop and the post-roll since waits:
    // it gets an attempt of its own before the speech ends.
    if (std::exchange(m_between.endedDuringStop, false)) {
        end();
        return;
    }
    // A paused attempt still finishing was already told; its end, or the next
    // attempt's, ends the speech. Between providers, the next one's
    // readiness does.
    if (m_between.finishingPausedAttempt || m_between.awaitingProvider) {
        return;
    }
    // The paused attempt's words are in.
    if (m_noAttemptToFinish) {
        end();
        return;
    }
    if (m_attempts->transcriber()) {
        endInput();
    }
}

void DictationSpeech::cancelRetiredAttempt()
{
    const quint64 retired = std::exchange(m_retiredAttempt, 0);
    if (retired && m_attempts->transcriber()) {
        m_attempts->transcriber()->cancelAttempt(retired);
    }
}

// Audio heard after a resume reaches an attempt of its own before the speech
// ends: open it, finish it, and end once it has finished.
void DictationSpeech::end()
{
    // Between providers, the next one's readiness comes back here.
    if (m_between.awaitingProvider) {
        return;
    }
    if (m_between.hasHeldAudio()) {
        if (resumeAttempt()) {
            endInput();
        }
        return;
    }
    m_phase = Phase::Idle;
    emit ended();
}

void DictationSpeech::giveUp()
{
    cancel();
    m_attempts->restoreTakenBack();
}

void DictationSpeech::cancel()
{
    // The next provider may be preparing.
    m_attempts->chain()->cancel();
    cancelRetiredAttempt();
    m_attempts->cancel();
    m_settings.reset();
    endSending();
    m_between = {};
    m_prepareBudget.stop();
    m_unserved = false;
    m_emptyResumedAttempt = 0;
    m_finishOwed = false;
    m_openOwed = false;
    m_phase = Phase::Idle;
}

// Opens a fresh attempt on the same transcriber while the microphone keeps
// running; the transcriber buffers audio until the new stream is ready.
bool DictationSpeech::resumeAttempt()
{
    const QString providerId = m_attempts->chain()->currentId();
    emit ran(providerId);
    m_between.inputEnded = false;
    if (!m_attempts->startAttempt(chainSpeechSettings(m_settings->speech, providerId), {})) {
        return false;
    }
    const quint64 attemptId = m_attempts->currentId();
    sendHeldAudio();
    return attemptId == m_attempts->currentId();
}

// A provider that fails on the way makes way for the next, which gets what the
// failed one took and what is still waiting. Nothing goes
// to an attempt told its input ended, as a handler may have told the attempt
// that just opened.
void DictationSpeech::sendHeldAudio()
{
    const auto waiting = [this] {
        return !m_between.awaitingProvider && !m_between.inputEnded && m_between.hasHeldAudio();
    };
    if (waiting() && m_between.heldBytes() > kMostAtOnceBytes
        && !m_attempts->transcriber()->takesRecordingAtOnce()) {
        m_catchUp.start();
    }
    while (waiting() && !m_catchUp.isActive()) {
        m_attempts->sendAudio(m_between.sendOldestHeld());
    }
}

// The attempt is over, however it ended: nothing more goes to it.
void DictationSpeech::endSending()
{
    m_catchUp.stop();
    m_between.endOwed = false;
}

void DictationSpeech::catchUp()
{
    for (qsizetype sent = 0; sent < kSpeechChunkBytes; ) {
        if (m_between.awaitingProvider || m_between.inputEnded || !m_between.hasHeldAudio()) {
            m_catchUp.stop();
            break;
        }
        const QByteArray pcm = m_between.sendOldestHeld();
        sent += pcm.size();
        m_attempts->sendAudio(pcm);
    }
    if (!m_catchUp.isActive() && m_between.endOwed) {
        endInput();
    }
}

// What is held reaches the attempt first, when it may take it; then the
// attempt is told the input ended.
void DictationSpeech::endInput()
{
    const quint64 attemptId = m_attempts->currentId();
    sendHeldAudio();
    if (attemptId != m_attempts->currentId() || m_between.awaitingProvider || m_between.inputEnded) {
        return;
    }
    if (m_catchUp.isActive()) {
        m_between.endOwed = true;
        return;
    }
    m_between.endOwed = false;
    m_between.inputEnded = true;
    m_attempts->finishInput();
}

// In Stopping, the last attempt before the speech ends ended. While the
// microphone is still stopping its post-roll keeps arriving, so the stop
// takes over once it returns.
void DictationSpeech::endedWhileStopping()
{
    if (!m_microphoneStopped) {
        m_between.endedDuringStop = true;
        return;
    }
    end();
}

void DictationSpeech::listen()
{
    if (m_phase == Phase::Starting) {
        m_phase = Phase::Listening;
    }
}

// What the attempt sent stays, and nobody needs its audio again.
void DictationSpeech::keepAttempt()
{
    endSending();
    m_between.attemptEndedWell();
    m_furthestSent = 0;
    if (m_attempts->keepAttempt()) {
        emit wordsMissing({0, QStringLiteral("The service that took over heard no words."), false,
                           SpeechPhase::Finalize});
    }
}

void DictationSpeech::keepAnswered()
{
    // With nothing to hear again, every word stays.
    if (!m_between.hasUnanswered()) {
        keepAttempt();
        return;
    }
    endSending();
    m_between.holdUnansweredAgain();
    m_furthestSent = 0;
    m_attempts->keepAnswered();
}

void DictationSpeech::rollOver()
{
    // The provider ended a healthy stream on its own while the person is
    // still talking: a clean server close, or a drop, which looks the same.
    // That is routine: no warning, and the healthy stream refills the error
    // budget.
    if (!m_attempts->takeRollover()) {
        handleFailure(m_attempts->endedTooSoon());
        return;
    }
    keepAnswered();
    qInfo() << "speech stream ended by the provider; rolling over to attempt" << m_attempts->currentId() + 1;
    resumeAttempt();
}

void DictationSpeech::handleCompleted()
{
    // Held audio goes faster than it is heard: one that ends before it has it
    // all had words yet to send for what it got.
    if (m_catchUp.isActive()) {
        handleFailure(m_attempts->endedTooSoon());
        return;
    }
    const bool pausedAttempt = std::exchange(m_between.finishingPausedAttempt, false);
    if (m_phase == Phase::Listening && !pausedAttempt) {
        rollOver();
        return;
    }
    if (m_between.inputEnded) {
        keepAttempt();
    } else {
        keepAnswered();
    }
    if (m_phase == Phase::Stopping) {
        endedWhileStopping();
    } else if (m_phase == Phase::Listening) {
        resumeAttempt();
    }
    // While still paused the words are in; resume opens the next attempt.
}

// Another attempt hears again what the failed one heard since its last clean
// start, on the same provider for a stream that dropped, else on the next.
void DictationSpeech::handleFailure(const SpeechFailure &failure)
{
    if (failure.kind == ProviderFailureKind::Authentication) {
        emit signInObserved(m_attempts->chain()->currentId(), false);
    }
    if (m_phase == Phase::Idle) {
        return;
    }
    m_between.finishingPausedAttempt = false;
    endSending();
    const qsizetype sent = m_between.sentBytes();
    const bool gotFurther = sent > m_furthestSent + kMostAtOnceBytes;
    m_furthestSent = std::max(m_furthestSent, sent);
    if (sent > 0) {
        m_between.holdSentAgain();
        m_attempts->takeBackAttempt();
    } else {
        m_attempts->commitPartial();
    }
    if (!m_between.hasHeldAudio() && (m_phase == Phase::Paused || m_phase == Phase::Stopping)) {
        // It had heard nothing, and nothing waits for another.
        if (m_phase == Phase::Stopping) {
            endedWhileStopping();
        }
        return;
    }
    // Once stopped, another provider's try beats waiting for this one again.
    // Offline, a reconnect could only fail again.
    const bool next = m_attempts->chain()->nextRemains();
    if ((m_phase != Phase::Stopping || !next) && !offline() && m_attempts->takeReconnect(failure, gotFurther)) {
        qInfo().noquote() << "speech stream reconnecting attempt=" << m_attempts->currentId() + 1
                          << "reason=" + failure.message;
        openWhereItStands();
        return;
    }
    noteFailure(failure);
    switchProvider(failure);
}

} // namespace speecher
