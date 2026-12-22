#include "recording/RecordingSession.h"

#include "core/SettingsStore.h"
#include "core/history/HistoryEntry.h"
#include "dictation/DictationPorts.h"
#include "dictation/DictationPlan.h"
#include "platform/audio/AudioPcmConverter.h"
#include "providers/ProviderRegistry.h"
#include "providers/SpeakerTracker.h"
#include "providers/SpeechAudio.h"
#include "providers/SpeechTranscriber.h"
#include "recording/RecordingAudio.h"
#include "recording/RecordingInputs.h"
#include "recording/RecordingPresentation.h"
#include "recording/RecordingStream.h"
#include "recording/SpeakerAudio.h"
#include "recording/SpeakerVoices.h"
#include "recording/SpeechLevel.h"

#include <QDebug>

#include <algorithm>
#include <map>
#include <utility>

namespace speecher {
namespace {

// How much of a stream's latest audio says what its background is: about five
// minutes, in chunks of 100 ms.
constexpr qsizetype kBackgroundChunks = 3000;
// Someone this long quiet has stopped talking, for now.
constexpr qint64 kPausedMs = 300;
// A stream's level is reported at most this often: 20 times a second.
constexpr int kLevelIntervalMs = 50;
int s_autoStopMinuteMs = 60 * 1000;

} // namespace

StreamsFinalText streamsFinalText(ProviderRegistry &providers)
{
    return [&providers](const QString &service, const SpeechSettings &speech) {
        const SpeechTranscriber *provider = providers.speechProvider(service);
        return provider && provider->streamsFinalText(speech);
    };
}

RecordingSession::RecordingSession(SettingsStore *settings,
                                   ProviderRegistry *providers,
                                   InputFactory createMicrophone,
                                   InputFactory createSystemAudio,
                                   EchoCancellerFactory createEchoCanceller,
                                   QObject *parent)
    : QObject(parent)
    , m_settings(settings)
    , m_providers(providers)
    , m_createMicrophone(std::move(createMicrophone))
    , m_createSystemAudio(std::move(createSystemAudio))
    , m_createEchoCanceller(std::move(createEchoCanceller))
{
    qRegisterMetaType<RecordingStatus>();
    m_silence.setSingleShot(true);
    connect(&m_silence, &QTimer::timeout, this, [this] {
        qInfo().noquote() << "recording stops after silence path=" + m_transcript.path();
        m_stoppedAfterSilence = true;
        stop();
    });
    m_stopDeadline.setSingleShot(true);
    connect(&m_stopDeadline, &QTimer::timeout, this, [this] {
        for (Stream *stream : {&m_me, &m_them}) {
            if (stream->speech->isRunning()) {
                stream->status.problem = recordingStopTimedOutText();
                stream->speech->cancel();
            }
        }
    });
    connectStream(m_me);
    connectStream(m_them);
}

// The streams stop the inputs as they go, so they go first, and say
// nothing more to this half-destroyed session.
RecordingSession::~RecordingSession()
{
    for (Stream *stream : {&m_me, &m_them}) {
        disconnect(stream->speech, nullptr, this, nullptr);
        delete stream->speech;
    }
    delete m_microphone;
    delete m_speakers;
    delete m_systemAudio;
}

void RecordingSession::setAutoStopMinuteMs(int ms)
{
    s_autoStopMinuteMs = ms;
}

void RecordingSession::connectStream(Stream &stream)
{
    stream.speech = new RecordingStream(m_providers, this);
    stream.pauseTimer.setSingleShot(true);
    stream.pauseTimer.setInterval(kUtterancePauseMs);
    connect(&stream.pauseTimer, &QTimer::timeout, this, [this, &stream] { endUtterance(stream); });
    connect(stream.speech, &RecordingStream::connected, this,
            [this, &stream] { handleStreamConnected(stream); });
    connect(stream.speech, &RecordingStream::listeningFinished, this, [this, &stream] { listeningFinished(stream); });
    connect(stream.speech, &RecordingStream::reconnecting, this, [this, &stream](const QString &reason) {
        stream.status.state = RecordingStreamStatus::State::Reconnecting;
        stream.status.problem = reason;
        emit problemChanged();
    });
    connect(stream.speech, &RecordingStream::audioLost, this, [this, &stream](qint64 durationMs) {
        const bool firstLoss = stream.status.lostAudioMs == 0;
        stream.status.lostAudioMs += durationMs;
        if (firstLoss) {
            emit problemChanged();
        }
    });
    connect(stream.speech, &RecordingStream::utteranceFailed, this, [this, &stream](const QString &reason) {
        ++stream.status.missedUtterances;
        stream.status.problem = recordingUtteranceFailedText(reason);
        emit problemChanged();
        extendStop();
    });
    connect(stream.speech, &RecordingStream::textFinalized, this, [this, &stream](const QString &text, qint64 startMs, qint64 endMs) {
        const qint64 spokenMs = spokenAt(stream, startMs);
        writeLine(speakerOf(stream, startMs, endMs), text, spokenMs, spokenMs + spokenUntil(stream, startMs, endMs) - startMs);
        extendStop();
    });
    connect(stream.speech, &RecordingStream::finished, this,
            [this, &stream](const QString &error) { handleStreamFinished(stream, error); });
}

qint64 RecordingSession::elapsedMs() const
{
    return m_clock.elapsed() + (m_goesOn ? m_goesOn->atMs : 0);
}

void RecordingSession::removeFiles()
{
    // One that went on has its files from before.
    if (!m_goesOn) {
        QFile::remove(m_transcript.path());
    }
}

bool RecordingSession::isRecording() const
{
    return m_phase == Phase::Recording || m_phase == Phase::Stopping;
}

RecordingSession::Phase RecordingSession::phase() const
{
    return m_phase;
}

void RecordingSession::setPhase(Phase phase)
{
    if (std::exchange(m_phase, phase) != phase) {
        emit phaseChanged();
    }
}

RecordingStatus RecordingSession::status() const
{
    if (!isRecording()) {
        return {};
    }
    QList<RecordingStreamStatus> streams{m_me.status};
    if (m_systemAudio) {
        streams << m_them.status;
    }
    // Speecher's canceller and the system's are never both asked for.
    const QString echoCancellationWarning =
        m_echoCancellationWarning.isEmpty() && m_microphone ? m_microphone->echoCancellationWarning()
                                                            : m_echoCancellationWarning;
    RecordingStatus status{true, m_transcript.path(), elapsedMs(), streams, m_unwrittenLines, m_writeError,
                           echoCancellationWarning};
    status.title = m_title;
    status.room = m_room;
    status.stoppedAfterSilence = m_stoppedAfterSilence;
    return status;
}

QList<RecordingSpeaker> RecordingSession::speakers() const
{
    if (!isRecording()) {
        return {};
    }
    QList<RecordingSpeaker> speakers;
    if (!m_room) {
        speakers.append({m_me.status.speaker, m_me.turns});
    }
    const QList<SpeakerTurn> &heard = (m_room ? m_me : m_them).turns;
    if (!m_speakers || m_speakers->turns().isEmpty()) {
        if (!heard.isEmpty()) {
            speakers.append({m_callName, heard});
        }
        return speakers;
    }
    // By number, the order they were first heard in; one name is one person.
    std::map<int, QList<SpeakerTurn>> turns;
    const qint64 settledMs = m_callStartMs + m_speakers->settledMs();
    const bool settled = heard.isEmpty() || heard.last().endMs <= settledMs;
    for (SpeakerTurn turn : m_speakers->turns()) {
        turn.startMs += m_callStartMs;
        turn.endMs += m_callStartMs;
        turn.open = turn.open && settled;
        turns[turn.speaker].append(turn);
    }
    for (auto &[number, spoken] : turns) {
        std::ranges::sort(spoken, {}, &SpeakerTurn::startMs);
    }
    // Whoever spoke last is taken to go on, until the tracker says who it is.
    QList<SpeakerTurn> &latest =
        std::ranges::max_element(turns, {}, [](const auto &one) { return one.second.last().endMs; })->second;
    for (SpeakerTurn turn : heard) {
        if (turn.endMs <= settledMs) {
            continue;
        }
        turn.startMs = std::max(turn.startMs, settledMs);
        if (turn.startMs - latest.last().endMs < kPausedMs) {
            latest.last().endMs = turn.endMs;
            latest.last().open = turn.open;
        } else {
            latest.append(turn);
        }
    }
    for (const auto &[number, spoken] : turns) {
        const QString name = nameOf(number);
        const auto same = std::ranges::find(speakers, name, &RecordingSpeaker::speaker);
        if (same == speakers.end()) {
            speakers.append({name, spoken});
        } else {
            same->turns += spoken;
            std::ranges::sort(same->turns, {}, &SpeakerTurn::startMs);
        }
    }
    return speakers;
}

void RecordingSession::start(const RecordingRequest &request, StartDone done)
{
    if (m_phase != Phase::Off) {
        done(alreadyRecordingText(m_transcript.path()));
        return;
    }
    const AppSettings settings = m_settings->dictationSnapshot();
    const AppSettings streamSettings = planRecording(settings, request.vocabulary, streamsFinalText(*m_providers));
    if (streamSettings.speech.services.order.isEmpty()) {
        done(recordingNoServiceText());
        return;
    }
    QString error;
    const QString path = request.path.isEmpty()
        ? recordingPath(recordingFolder(settings.recording), request.title, settings.recording.format,
                        QDateTime::currentDateTime())
        : request.path;
    if (request.goesOn ? !m_transcript.goOn(path, &error) : !m_transcript.create(path, &error)) {
        done(error);
        return;
    }
    m_title = request.title;
    m_goesOn = request.goesOn;
    m_room = request.room;
    m_paused = false;
    m_callName = m_room ? recordingRoomSpeaker() : recordingSystemAudioSpeaker();
    m_me.status = {m_room ? m_callName : recordingMicrophoneSpeaker()};
    m_them.status = {recordingSystemAudioSpeaker()};
    for (Stream *stream : {&m_me, &m_them}) {
        stream->turns.clear();
        stream->begins.clear();
        stream->heardBytes = 0;
        stream->levels.clear();
        stream->maybeSpeech = false;
        stream->sourceLevel = 0;
        stream->sourceBytes = 0;
    }
    m_callStartMs = -1;
    m_names.clear();
    m_toldApart = false;
    m_unwrittenLines = 0;
    m_writeError.clear();
    m_echoCancellationWarning.clear();
    m_stoppedAfterSilence = false;
    m_finishing = false;
    const bool microphoneOnly = request.microphoneOnly || m_room || !settings.recording.systemAudio;
    AudioInput *systemAudio = !microphoneOnly && m_createSystemAudio ? m_createSystemAudio(this) : nullptr;
    m_systemAudio = systemAudio ? new RecordingSystemAudio(systemAudio, this) : nullptr;
    if (m_systemAudio) {
        // Before its stream's own connection, which stops the stream.
        connect(m_systemAudio, &AudioInput::failed, this, &RecordingSession::handleSystemAudioFailed);
    }
    std::unique_ptr<EchoCanceller> canceller;
    if (m_systemAudio && m_createEchoCanceller) {
        canceller = m_createEchoCanceller(&m_echoCancellationWarning);
    }
    AudioInput *microphone = m_createMicrophone(this);
    if (m_room) {
        // Its speakers are told apart by the clock of its audio.
        microphone->keepSilence();
    }
    m_microphone = new RecordingMicrophone(microphone, m_systemAudio, std::move(canceller), this);
    silenceInputs();
    m_me.connecting = true;
    m_them.connecting = m_systemAudio != nullptr;
    m_voiceThreshold = settings.audio.vadThresholdPercent;
    m_silence.setInterval(settings.recording.autoStopMinutes * s_autoStopMinuteMs);
    m_audio = settings.recording.keepAudio || secondPassChoice(settings) ? new RecordingAudio(m_transcript.path(), m_goesOn.has_value(), this)
                                                                         : nullptr;
    setPhase(Phase::Starting);
    m_startDone = std::move(done);
    m_clock.start();
    AudioInput *shared = m_room ? static_cast<AudioInput *>(m_microphone) : m_systemAudio;
    SpeakerTracker *tracker =
        shared ? m_providers->createSpeakerTracker(settings.recording.speakersRunsOn.value_or(settings.speech.local.runsOn),
                                                   SpeakerTracker::Mode::Live, this)
               : nullptr;
    m_speakers = tracker ? new SpeakerAudio(shared, tracker, this) : nullptr;
    if (m_speakers) {
        connect(m_speakers, &SpeakerAudio::turnsChanged, this, [this] {
            nameFirstSpeaker();
            emit speakersChanged();
        });
        shared = m_speakers;
        VoicePrinter *printer = settings.recording.rememberVoices ? m_providers->createVoicePrinter(this) : nullptr;
        if (printer) {
            connect(new SpeakerVoices(m_speakers, printer), &SpeakerVoices::heard, this,
                    [this](int speaker, const VoicePrint &print) { emit voiceHeard(nameOf(speaker), print); });
        }
    }
    startStream(m_me, m_microphone, m_room ? shared : m_microphone, streamSettings);
    if (m_systemAudio) {
        startStream(m_them, m_systemAudio, shared, streamSettings);
    }
}

void RecordingSession::startStream(Stream &stream, AudioInput *source, AudioInput *input, const AppSettings &settings)
{
    forgetUtterance(stream);
    stream.speech->start(input, settings);
    // After the stream's own connection, so the audio that ends an
    // utterance is already queued for the provider.
    connect(input, &AudioInput::audioChunk, this, [this, &stream](const QByteArray &pcm) {
        trackUtterance(stream, pcm);
    });
    connect(source, &AudioInput::audioChunk, this, [this, &stream](const QByteArray &pcm) {
        if (isShared(stream) && m_callStartMs < 0) {
            m_callStartMs = elapsedMs();
        }
        stream.sourceLevel = rmsForPcm16(pcm);
        stream.sourceBytes += pcm.size();
        if (isShared(stream)) {
            noteTalking(stream, stream.sourceLevel >= speechLevel(stream.levels, m_voiceThreshold),
                        m_callStartMs + stream.sourceBytes * 1000 / kSpeechBytesPerSecond,
                        pcm.size() * 1000 / kSpeechBytesPerSecond);
        }
        if (m_audio) {
            m_audio->hear(&stream == &m_me ? 0 : 1, elapsedMs(), pcm);
        }
    });
    stream.levelReported.invalidate();
    connect(source, &AudioInput::levelChanged, this, [this, &stream](float level) {
        if (!stream.levelReported.isValid() || stream.levelReported.elapsed() >= kLevelIntervalMs) {
            stream.levelReported.start();
            emit levelChanged(stream.status.speaker, level);
        }
    });
}

void RecordingSession::stop()
{
    if (m_phase == Phase::Starting) {
        abandon(recordingCancelledText());
        return;
    }
    if (m_phase != Phase::Recording) {
        return;
    }
    m_silence.stop();
    setPhase(Phase::Stopping);
    QList<Stream *> running;
    for (Stream *stream : {&m_me, &m_them}) {
        if (stream->speech->isRunning()) {
            running << stream;
        }
    }
    if (running.isEmpty()) {
        finish();
        return;
    }
    m_stopLimit.setRemainingTime(kLongestRecordingStopMs);
    m_utteranceAnswerTimeoutMs = 0;
    for (Stream *stream : running) {
        m_utteranceAnswerTimeoutMs =
            std::max(m_utteranceAnswerTimeoutMs, stream->speech->utteranceAnswerTimeoutMs());
    }
    m_stopDeadline.start(m_utteranceAnswerTimeoutMs);
    // System audio stops after the microphone, as it is the echo canceller's
    // reference: see listeningFinished().
    if (m_me.speech->isRunning()) {
        m_me.speech->finishListening();
    } else {
        stopSystemAudio();
    }
}

// Its stream stops system audio, and takes what it delivers as it stops.
void RecordingSession::stopSystemAudio()
{
    if (m_them.speech->isRunning()) {
        m_them.speech->finishListening();
    } else if (m_systemAudio) {
        m_systemAudio->stopCapture();
    }
}

// What the input delivered as it stopped, its post-roll and what the echo
// canceller held, can begin an utterance too. The one being spoken then ends
// here, as the others did at a pause: a provider that transcribes utterances
// does not take the audio after the last.
void RecordingSession::listeningFinished(Stream &stream)
{
    if (stream.utteranceOpen) {
        endUtterance(stream);
    }
    if (&stream == &m_me && m_phase == Phase::Stopping) {
        stopSystemAudio();
    }
}

void RecordingSession::setTitle(const QString &title)
{
    if (title != m_title) {
        m_title = title;
        emit titleChanged();
    }
}

void RecordingSession::renameSpeaker(const QString &from, const QString &to)
{
    if (!isRecording() || from == to) {
        return;
    }
    if (m_speakers) {
        for (const SpeakerTurn &turn : m_speakers->turns()) {
            if (nameOf(turn.speaker) == from) {
                m_names.insert(turn.speaker, to);
            }
        }
    }
    if (from == m_callName && !m_toldApart) {
        m_callName = to;
    }
    m_transcript.renameSpeaker(from, to);
    emit speakerRenamed(from, to);
    emit speakersChanged();
}

void RecordingSession::discard()
{
    if (m_phase != Phase::Recording) {
        return;
    }
    m_silence.stop();
    if (m_audio) {
        m_audio->discard();
    }
    setPhase(Phase::Stopping);
    forgetUtterance(m_me);
    forgetUtterance(m_them);
    // Cancelling finishes the streams, the last of which finishes the
    // recording.
    if (m_me.speech->isRunning() || m_them.speech->isRunning()) {
        m_me.speech->cancel();
        m_them.speech->cancel();
    } else {
        finish();
    }
    removeFiles();
}

void RecordingSession::setDictating(bool dictating)
{
    if (dictating == m_dictating) {
        return;
    }
    m_dictating = dictating;
    silenceInputs();
    // While starting too: a stream that connected already shows it once the
    // recording runs.
    if (m_me.status.state != RecordingStreamStatus::State::Recording
        && m_me.status.state != RecordingStreamStatus::State::Paused) {
        return;
    }
    m_me.status.state = liveState(m_me);
    if (m_phase == Phase::Recording) {
        emit problemChanged();
    }
}

void RecordingSession::setPaused(bool paused)
{
    if (paused == m_paused || (paused && m_phase != Phase::Recording)) {
        return;
    }
    m_paused = paused;
    silenceInputs();
    // A pause is no silence to stop after.
    if (paused) {
        m_silence.stop();
    } else if (m_phase == Phase::Recording && m_silence.interval() > 0) {
        m_silence.start();
    }
    emit pausedChanged();
}

void RecordingSession::silenceInputs()
{
    if (m_microphone) {
        m_microphone->setSilenced(m_dictating || m_paused);
    }
    if (m_systemAudio) {
        m_systemAudio->setSilenced(m_paused);
    }
}

bool RecordingSession::isShared(const Stream &stream) const
{
    return &stream == (m_room ? &m_me : &m_them);
}

void RecordingSession::setDictationListening(bool listening)
{
    m_dictationListening = listening;
    m_dictationMarked = false;
    markDictation();
}

void RecordingSession::markDictation()
{
    if (m_phase != Phase::Recording || !m_dictationListening || m_dictationMarked) {
        return;
    }
    m_dictationMarked = true;
    writeLine(m_me.status.speaker, recordingDictatingText());
}

// The first connection settles the stream's start; a later one ends a
// reconnect.
void RecordingSession::handleStreamConnected(Stream &stream)
{
    stream.status.state = liveState(stream);
    stream.status.problem.clear();
    if (m_phase != Phase::Starting) {
        emit problemChanged();
        return;
    }
    stream.connecting = false;
    finishStartOnceSettled();
}

void RecordingSession::finishStartOnceSettled()
{
    if (m_phase != Phase::Starting || m_me.connecting || m_them.connecting) {
        return;
    }
    // Before the phase, so whoever follows the phase finds its History
    // Entry there.
    emit started(m_transcript.path(), m_title);
    setPhase(Phase::Recording);
    qInfo().noquote() << "recording started path=" + m_transcript.path();
    if (m_silence.interval() > 0) {
        m_silence.start();
    }
    markDictation();
    emit recordingChanged(true);
    std::exchange(m_startDone, {})({});
}

// Skip silence holds quiet audio back, so a pause is timed by the clock
// rather than by the audio that arrives; system audio skips none. Voice with no utterance open begins
// one.
void RecordingSession::trackUtterance(Stream &stream, const QByteArray &pcm)
{
    if (!stream.speech->isRunning()) {
        return;
    }
    const bool toldApart = isShared(stream) && m_speakers;
    const qint64 chunkStartMs = stream.heardBytes * 1000 / kSpeechBytesPerSecond;
    stream.heardBytes += pcm.size();
    const float level = rmsForPcm16(pcm);
    const bool quietSpeech = hearsQuietSpeech(stream, level);
    const qint64 ms = pcm.size() * 1000 / kSpeechBytesPerSecond;
    // The tracker knows a quiet voice from noise.
    const bool talking = isVoiced(level, m_voiceThreshold) || quietSpeech
        || (toldApart && m_speakers->spokenBetween(chunkStartMs, chunkStartMs + ms));
    if (!isShared(stream)) {
        noteTalking(stream, talking, elapsedMs(), ms);
    }
    if (talking) {
        if (m_silence.isActive()) {
            m_silence.start();
        }
        if (!std::exchange(stream.utteranceOpen, true)) {
            stream.speech->beginUtterance(pcm.size());
            stream.utteranceStartMs = chunkStartMs;
            stream.begins.append({chunkStartMs, toldApart ? m_callStartMs + chunkStartMs : elapsedMs()});
        }
        stream.quietBytes = 0;
        if (!toldApart) {
            stream.pauseTimer.start();
        }
    } else {
        stream.quietBytes += pcm.size();
    }
    if (!stream.utteranceOpen) {
        return;
    }
    stream.utteranceBytes += pcm.size();
    if (stream.utteranceBytes >= speechBytes(kLongestUtteranceMs)
        || (toldApart
            && (stream.quietBytes >= speechBytes(kUtterancePauseMs) || m_speakers->speakerChangedSince(stream.utteranceStartMs)))) {
        endUtterance(stream);
    }
}

void RecordingSession::noteTalking(Stream &stream, bool talking, qint64 endMs, qint64 ms)
{
    const bool before = !stream.turns.isEmpty() && stream.turns.last().open;
    if (talking && before) {
        stream.turns.last().endMs = endMs;
    } else if (talking) {
        stream.turns.append({endMs - ms, endMs, 0, true});
        emit speakersChanged();
    } else if (before && endMs - stream.turns.last().endMs >= kPausedMs) {
        stream.turns.last().open = false;
        emit speakersChanged();
    }
}

// A click is as loud as quiet speech, but over sooner, so an utterance begins
// with the second chunk of it.
bool RecordingSession::hearsQuietSpeech(Stream &stream, float level) const
{
    stream.levels.append(level);
    if (stream.levels.size() > kBackgroundChunks) {
        stream.levels.removeFirst();
    }
    const bool maybe = level >= speechLevel(stream.levels, m_voiceThreshold)
        && (isShared(stream) || overEcho(level, m_them.sourceLevel));
    const bool before = std::exchange(stream.maybeSpeech, maybe);
    return maybe && (before || stream.utteranceOpen);
}

void RecordingSession::endUtterance(Stream &stream)
{
    if (stream.utteranceOpen) {
        stream.begins.last().spokenUntilMs = speechMs(stream.heardBytes - stream.quietBytes);
    }
    forgetUtterance(stream);
    stream.speech->endUtterance();
}

void RecordingSession::forgetUtterance(Stream &stream)
{
    stream.utteranceOpen = false;
    // Where Skip silence holds back the quiet audio that would say so.
    if (!isShared(stream)) {
        noteTalking(stream, false, elapsedMs(), 0);
    }
    stream.pauseTimer.stop();
    stream.quietBytes = 0;
    stream.utteranceBytes = 0;
}

// While a stop waits, each utterance the provider answers gives it time for
// the next, up to kLongestRecordingStopMs in all.
void RecordingSession::extendStop()
{
    if (m_stopDeadline.isActive()) {
        m_stopDeadline.start(int(std::min<qint64>(m_utteranceAnswerTimeoutMs, m_stopLimit.remainingTime())));
    }
}

QString RecordingSession::speakerOf(const Stream &stream, qint64 startMs, qint64 endMs) const
{
    if (!isShared(stream)) {
        return stream.status.speaker;
    }
    if (!m_speakers || m_speakers->turns().isEmpty()) {
        return m_callName;
    }
    std::optional<int> speaker = m_speakers->speakerBetween(startMs, endMs);
    // A word too short to tell whose it is can only be theirs.
    speaker = speaker ? speaker : m_speakers->onlySpeaker();
    return speaker ? nameOf(*speaker) : recordingUnsureSpeaker();
}

QString RecordingSession::nameOf(int speaker) const
{
    return m_names.value(speaker, recordingSpeakerName(speaker + (m_goesOn ? m_goesOn->speakers : 0)));
}

void RecordingSession::nameFirstSpeaker()
{
    if (m_toldApart || m_speakers->turns().isEmpty()) {
        return;
    }
    m_toldApart = true;
    const std::optional<int> only = m_speakers->onlySpeaker();
    if (m_callName == recordingSystemAudioSpeaker() || m_callName == recordingRoomSpeaker()) {
        renameSpeaker(m_callName, only ? nameOf(*only) : recordingUnsureSpeaker());
    } else if (only) {
        m_names.insert(*only, m_callName);
    }
}

qint64 RecordingSession::spokenAt(const Stream &stream, qint64 audioMs)
{
    const auto after = std::ranges::upper_bound(stream.begins, audioMs, {}, &Stream::Begin::audioMs);
    return after == stream.begins.begin() ? audioMs : std::prev(after)->atMs + audioMs - std::prev(after)->audioMs;
}

qint64 RecordingSession::spokenUntil(const Stream &stream, qint64 startMs, qint64 endMs)
{
    const auto after = std::ranges::upper_bound(stream.begins, startMs, {}, &Stream::Begin::audioMs);
    const std::optional<qint64> until = after == stream.begins.begin() ? std::nullopt : std::prev(after)->spokenUntilMs;
    return until && *until > startMs ? std::min(endMs, *until) : endMs;
}

void RecordingSession::writeLine(const QString &speaker, const QString &text, qint64 startMs, qint64 endMs)
{
    if (m_phase == Phase::Off || text.simplified().isEmpty()) {
        return;
    }
    QString error;
    const qint64 atMs = elapsedMs();
    if (!m_transcript.append(atMs, speaker, text, &error)) {
        qWarning().noquote() << "recording could not write a line: " + error;
        if (m_unwrittenLines++ == 0) {
            m_writeError = error;
            emit problemChanged();
        }
        return;
    }
    emit lineWritten({atMs, speaker, text.simplified(), startMs, endMs});
}

// Before a stop, the stream ended on its own: the provider failed in a way a
// reconnect cannot mend, or the input went away. The microphone's failing to
// connect fails the start; otherwise the recording stays open, with the other
// stream if it runs, so status says why, until it is stopped.
void RecordingSession::handleStreamFinished(Stream &stream, const QString &error)
{
    forgetUtterance(stream);
    if (m_phase == Phase::Off) {
        return;
    }
    if (m_phase == Phase::Starting && &stream == &m_me) {
        abandon(error.isEmpty() ? recordingStreamEndedText() : error);
        return;
    }
    stream.status.state = RecordingStreamStatus::State::Stopped;
    if (!stream.turns.isEmpty()) {
        stream.turns.last().open = false;
    }
    if (m_phase != Phase::Stopping) {
        stream.status.endedAtMs = elapsedMs();
    }
    if (m_phase == Phase::Stopping) {
        if (!error.isEmpty()) {
            stream.status.problem = error;
        }
        // Ended before its microphone stopped, as when its stop timed out.
        if (&stream == &m_me) {
            stopSystemAudio();
        }
        if (!m_me.speech->isRunning() && !m_them.speech->isRunning()) {
            finish();
        }
        return;
    }
    stream.status.problem = error.isEmpty() ? recordingStreamEndedText() : error;
    qWarning().noquote() << "recording stream " + stream.status.speaker + " stopped: " + stream.status.problem;
    // System audio that never started; one that failed turned it off already.
    if (&stream == &m_them && !m_systemAudio->isActive()) {
        stopCancellingEcho();
    }
    if (m_phase == Phase::Starting) {
        stream.connecting = false;
        finishStartOnceSettled();
        return;
    }
    emit problemChanged();
}

// Its stream, while it runs, stops with it and says why.
void RecordingSession::handleSystemAudioFailed()
{
    stopCancellingEcho();
    if (m_phase == Phase::Recording && !m_them.speech->isRunning()) {
        emit problemChanged();
    }
}

// The echo canceller would wait for system audio that no longer comes.
void RecordingSession::stopCancellingEcho()
{
    if (m_microphone && m_microphone->cancelsEcho()) {
        m_microphone->stopCancelling();
        m_echoCancellationWarning = echoCancellationWithoutSystemAudioText();
    }
}

RecordingStreamStatus::State RecordingSession::liveState(const Stream &stream) const
{
    return &stream == &m_me && m_dictating ? RecordingStreamStatus::State::Paused
                                           : RecordingStreamStatus::State::Recording;
}

void RecordingSession::releaseInputs()
{
    if (m_microphone) {
        m_microphone->deleteLater();
    }
    if (m_speakers) {
        m_speakers->deleteLater();
    }
    if (m_systemAudio) {
        m_systemAudio->stopCapture();
        m_systemAudio->deleteLater();
    }
}

// The microphone's stream never connected, or the start was cancelled, so
// nothing was recorded and neither is the file.
void RecordingSession::abandon(const QString &error)
{
    setPhase(Phase::Off);
    delete std::exchange(m_audio, nullptr);
    m_me.speech->cancel();
    m_them.speech->cancel();
    m_transcript.close();
    removeFiles();
    releaseInputs();
    qWarning().noquote() << "recording could not start: " + error;
    std::exchange(m_startDone, {})(error);
}

// The stop ends once the audio's file is written too, which an encoder may
// take a moment over, so stopped says whether it was.
void RecordingSession::finish()
{
    if (std::exchange(m_finishing, true)) {
        return;
    }
    m_stopDeadline.stop();
    const RecordingStatus last = status();
    m_transcript.close();
    releaseInputs();
    if (!m_audio) {
        settle(last);
        return;
    }
    connect(m_audio, &RecordingAudio::finished, this, [this, last](const QString &path, const QString &error) {
        RecordingStatus saved = last;
        saved.audioPath = path;
        saved.audioError = error;
        std::exchange(m_audio, nullptr)->deleteLater();
        settle(saved);
    });
    m_audio->finish();
}

void RecordingSession::settle(const RecordingStatus &last)
{
    setPaused(false);
    setPhase(Phase::Off);
    qInfo().noquote() << "recording stopped path=" + last.path;
    emit recordingChanged(false);
    emit stopped(last);
}

} // namespace speecher
