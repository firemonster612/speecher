#include "providers/SpeechStream.h"

#include "core/TranscriptState.h"
#include "core/settings/SpokenLanguages.h"
#include "providers/ProviderRegistry.h"
#include "providers/SpeechAudio.h"

#include <QDebug>

#include <algorithm>
#include <utility>

namespace speecher {
namespace {

using Stage = ProviderAttemptIssue::Stage;

// How many of marks, in order of position, fall before position.
template <typename Marks>
qsizetype marksBefore(const Marks &marks, qsizetype position)
{
    return std::ranges::lower_bound(marks, position, {}, [](const auto &mark) { return mark.position; })
        - marks.begin();
}

} // namespace

SpeechStream::SpeechStream(ProviderRegistry *providers, TranscriptState *transcript, SpeechAttemptOptions options,
                           QObject *parent)
    : QObject(parent)
    , m_providers(providers)
    , m_attempts(new SpeechAttempts(providers, SpeechAttempts::Transcribers::Fresh, transcript, this))
    , m_transcript(transcript)
    , m_options(options)
{
    m_sendTimer.setInterval(kSpeechCatchUpIntervalMs);
    m_sendTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_sendTimer, &QTimer::timeout, this, &SpeechStream::sendNextChunk);
    SpeechChain *chain = m_attempts->chain();
    connect(chain, &SpeechChain::passedOver, this,
            [this](const QString &providerId, Stage stage, const ProviderFailure &failure) {
                m_issues.append({ProviderRole::Speech, providerId, stage, failure.kind, failure.message});
            });
    connect(chain, &SpeechChain::secretsResolved, this, [this](const AppSettings &settings) { m_settings = settings; });
    connect(chain, &SpeechChain::ready, this, &SpeechStream::beginStreaming);
    connect(chain, &SpeechChain::exhausted, this,
            [this] { emit failed(m_attempts->failureText(m_issues.value(0).message, m_issues)); });
    connect(m_attempts, &SpeechAttempts::finalized, this, [this](const QString &text) {
        const Utterance heard = takeAnswered();
        emit finalized(text, heard.start * 1000 / kSpeechBytesPerSecond, heard.end * 1000 / kSpeechBytesPerSecond);
    });
    connect(m_attempts, &SpeechAttempts::utteranceFailed, this, [this] { takeAnswered(); });
    connect(m_attempts, &SpeechAttempts::completed, this, &SpeechStream::handleCompleted);
    connect(m_attempts, &SpeechAttempts::failed, this, &SpeechStream::handleFailure);
}

SpeechAttempts *SpeechStream::attempts() const
{
    return m_attempts;
}

SpeechTranscriber *SpeechStream::transcriber() const
{
    return m_attempts->transcriber();
}

void SpeechStream::renewSignIn()
{
    m_attempts->chain()->renewSignIn(transcriber(), speechSettings(), m_settings.accounts);
}

void SpeechStream::setRecovery(Recovery recovery)
{
    m_recovery = std::move(recovery);
}

void SpeechStream::setRollover(std::function<void()> rollover)
{
    m_rollover = std::move(rollover);
}

void SpeechStream::setMostKeptBytes(qsizetype bytes)
{
    m_mostKeptBytes = bytes;
}

void SpeechStream::startOverOnFailure()
{
    m_startsOver = true;
}

void SpeechStream::reset()
{
    m_pcm.clear();
    m_pcmDropped = 0;
    m_sent = 0;
    m_attemptStart = 0;
    m_utteranceMarks.clear();
    m_nextUtteranceMark = 0;
    forgetUnanswered();
    m_inputEnded = false;
    m_inputFinished = false;
    m_issues.clear();
    // Last: a handler of the cleared transcript may start the stream over,
    // and finish its input, which nothing here may undo.
    m_transcript->clear();
}

void SpeechStream::prepare(const AppSettings &settings)
{
    ++m_generation;
    m_settings = settings;
    SpeechChain *chain = m_attempts->chain();
    chain->begin(serviceChain(m_settings.speech));
    if (const QString problem =
            spokenLanguageProblem(speechSettings(), m_providers->speechProviderLabel(chain->currentId()));
        !problem.isEmpty()) {
        emit failed(problem);
        return;
    }
    chain->prepare(m_settings);
}

const AppSettings &SpeechStream::settings() const
{
    return m_settings;
}

SpeechSettings SpeechStream::speechSettings() const
{
    return chainSpeechSettings(m_settings.speech, m_attempts->chain()->currentId());
}

void SpeechStream::append(const QByteArray &pcm)
{
    m_pcm += pcm;
    keepAudioBounded();
    if (m_streaming && !m_sendTimer.isActive()) {
        m_sendTimer.start();
    }
}

bool SpeechStream::hasAudio() const
{
    return m_pcmDropped > 0 || !m_pcm.isEmpty();
}

qsizetype SpeechStream::unsentBytes() const
{
    return m_pcmDropped + m_pcm.size() - m_sent;
}

void SpeechStream::endInput()
{
    m_inputEnded = true;
    if (m_streaming && !m_sendTimer.isActive()) {
        m_sendTimer.start();
    }
}

// A begin never goes before the mark ahead of it, as the lead-in of speech
// that runs on past an end belongs to the utterance that ended.
void SpeechStream::beginUtterance(qsizetype voicedBytes)
{
    qsizetype position = m_pcmDropped + m_pcm.size() - voicedBytes;
    if (!m_utteranceMarks.isEmpty()) {
        position = std::max(position, m_utteranceMarks.last().position);
    }
    m_utteranceMarks.append({position, true});
    markUtterancesOnceSent();
}

void SpeechStream::endUtterance()
{
    if (m_inputFinished) {
        return;
    }
    m_utteranceMarks.append({m_pcmDropped + m_pcm.size(), false});
    markUtterancesOnceSent();
}

qint64 SpeechStream::attemptStartMs() const
{
    return m_attemptStart * 1000 / kSpeechBytesPerSecond;
}

void SpeechStream::hold()
{
    m_sendTimer.stop();
    m_streaming = false;
}

void SpeechStream::dropAttempt()
{
    hold();
    m_attempts->commitPartial();
    m_attempts->cancel();
    forgetUnanswered();
    if (!m_attempts->attemptConnected()) {
        rewindTo(std::max(m_attemptStart, m_pcmDropped));
    }
}

void SpeechStream::resume()
{
    m_streaming = true;
    startNextAttempt();
    // The attempt can fail inside startAttempt() and hold the stream again.
    if (m_streaming && !m_sendTimer.isActive()) {
        m_sendTimer.start();
    }
}

void SpeechStream::release()
{
    ++m_generation;
    hold();
    m_attempts->chain()->cancel();
    m_attempts->release();
    m_pcm.clear();
    m_pcmDropped = 0;
}

// The provider takes the input from the oldest audio kept.
void SpeechStream::beginStreaming()
{
    const quint64 generation = m_generation;
    m_transcript->clear();
    if (generation != m_generation) {
        return;
    }
    emit startedOver();
    if (generation != m_generation) {
        return;
    }
    rewindTo(m_pcmDropped);
    forgetUnanswered();
    m_inputFinished = false;
    m_attemptStart = m_sent;
    // A provider failing inside startAttempt() has made way for the next, or
    // failed the stream: nothing may be sent for this attempt.
    if (!m_attempts->startAttempt(speechSettings(), m_options)) {
        return;
    }
    m_streaming = true;
    m_sendTimer.start();
}

// A fresh stream on the same transcriber while the audio keeps flowing.
//
// Known limitation: audio the old stream received but had not transcribed yet
// is lost, leaving a silent gap in the transcript. The new stream picks up at
// the next unsent chunk because no provider reports how far into the audio its
// transcript reaches, so there is no position to rewind to; resending a guessed
// window would duplicate words instead.
void SpeechStream::startNextAttempt()
{
    m_attemptStart = m_sent;
    // The old stream's partial is finalized as the new one starts.
    m_attempts->startAttempt(speechSettings(), m_options);
    forgetUnanswered();
}

void SpeechStream::sendNextChunk()
{
    markUtterancesOnceSent();
    if (m_sent >= m_pcmDropped + m_pcm.size()) {
        m_sendTimer.stop();
        // The input's next chunk starts the timer again.
        if (!m_inputEnded) {
            return;
        }
        m_inputFinished = true;
        m_attempts->finishInput();
        return;
    }
    // A send stops at the next utterance mark, which follows it at once.
    qsizetype chunkBytes = kSpeechChunkBytes;
    if (m_nextUtteranceMark < m_utteranceMarks.size()) {
        chunkBytes = std::min(chunkBytes, m_utteranceMarks.at(m_nextUtteranceMark).position - m_sent);
    }
    const QByteArray chunk = m_pcm.mid(m_sent - m_pcmDropped, chunkBytes);
    m_sent += chunk.size();
    // A provider can fail the stream from inside sendAudio().
    if (!m_attempts->sendAudio(chunk)) {
        return;
    }
    markUtterancesOnceSent();
    const quint64 generation = m_generation;
    emit progress(m_sent);
    if (generation != m_generation) {
        return;
    }
    // Once a stream has connected, no other provider takes the input from its
    // start (see handleFailure) and its next stream picks up at the next
    // unsent chunk, so what it was sent is never needed again.
    if (m_attempts->attemptConnected() && !m_startsOver) {
        forgetAudioBefore(m_sent);
    }
}

// Audio a provider is still preparing for, or the send timer has yet to
// reach, waits; each mark goes after the audio heard before it.
void SpeechStream::markUtterancesOnceSent()
{
    while (m_streaming && m_nextUtteranceMark < m_utteranceMarks.size()
           && m_sent >= m_utteranceMarks.at(m_nextUtteranceMark).position) {
        const UtteranceMark mark = m_utteranceMarks.at(m_nextUtteranceMark++);
        if (mark.begins) {
            m_utteranceStart = mark.position;
            m_attempts->beginUtterance();
        } else {
            m_unanswered.append({m_utteranceStart, mark.position});
            m_attempts->endUtterance();
        }
    }
}

// The utterance the text just finalized, or its failure, answers. Text before
// any utterance ended is of the one being sent.
SpeechStream::Utterance SpeechStream::takeAnswered()
{
    if (m_unanswered.isEmpty()) {
        return {m_utteranceStart, m_sent};
    }
    return transcriber()->answersEachUtterance() ? m_unanswered.takeFirst() : m_unanswered.last();
}

void SpeechStream::forgetUnanswered()
{
    m_unanswered.clear();
    m_utteranceStart = m_sent;
}

// The current stream takes the input again from position, with the
// utterance marks from there on.
void SpeechStream::rewindTo(qsizetype position)
{
    m_sent = position;
    m_nextUtteranceMark = marksBefore(m_utteranceMarks, position);
}

void SpeechStream::keepAudioBounded()
{
    const qsizetype excess = m_pcm.size() - m_mostKeptBytes;
    if (m_mostKeptBytes == 0 || excess <= 0) {
        return;
    }
    forgetAudioBefore(m_pcmDropped + excess);
    emit audioLost(excess * 1000 / kSpeechBytesPerSecond);
}

// Audio before position is never sent again, nor the utterance marks within
// it.
void SpeechStream::forgetAudioBefore(qsizetype position)
{
    m_pcm.remove(0, position - m_pcmDropped);
    m_pcmDropped = position;
    m_sent = std::max(m_sent, position);
    const qsizetype passed = marksBefore(m_utteranceMarks, position);
    m_utteranceMarks.remove(0, passed);
    m_nextUtteranceMark = std::max<qsizetype>(0, m_nextUtteranceMark - passed);
}

void SpeechStream::handleCompleted()
{
    // The finals were the transcript as they came, and a stream that heard
    // nothing still ended well.
    if (m_inputFinished) {
        emit finished();
        return;
    }
    // The provider ended a stream before the input did (a clean server close).
    // Input that isn't live goes faster than it is heard, so some of what was
    // sent may have no words.
    if (m_startsOver || !m_attempts->takeRollover()) {
        handleFailure(m_attempts->endedTooSoon());
        return;
    }
    qInfo() << "speech stream ended by the provider; rolling over";
    if (m_rollover) {
        m_rollover();
    } else {
        startNextAttempt();
    }
}

void SpeechStream::handleFailure(const SpeechFailure &failure)
{
    if (m_recovery && m_recovery(failure)) {
        return;
    }
    if (m_startsOver && m_attempts->takeReconnect(failure, false)) {
        qInfo().noquote() << "speech stream dropped, starting over: " + failure.message;
        hold();
        beginStreaming();
        return;
    }
    // Nothing reached a service yet. Then the next provider may take the
    // input instead, from the oldest audio kept; after, never: what was sent
    // is not sent again.
    const bool nothingReachedService = m_attempts->nothingReachedService(failure);
    const ProviderAttemptIssue issue{ProviderRole::Speech, m_attempts->chain()->currentId(),
                                     nothingReachedService ? Stage::Connect : Stage::Interrupted, failure.kind,
                                     failure.message};
    if (m_startsOver ? m_attempts->chain()->nextRemains()
                     : nothingReachedService && m_attempts->chain()->fallbackRemains(failure.kind)) {
        hold();
        m_issues.append(issue);
        m_attempts->release();
        m_attempts->chain()->prepareNext(m_settings);
        return;
    }
    if (!m_startsOver && !m_inputFinished && m_attempts->takeReconnect(failure)) {
        qInfo().noquote() << "speech stream dropped, reconnecting: " + failure.message;
        startNextAttempt();
        return;
    }
    m_issues.append(issue);
    // Words the provider did return are the input's result.
    emit failed(m_transcript->isEmpty() ? m_attempts->failureText(failure.message, m_issues) : failure.message);
}

} // namespace speecher
