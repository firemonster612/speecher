#include "recording/RecordingSession.h"

#include "core/EchoCanceller.h"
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
#include "recording/RecordingPresentation.h"
#include "recording/RecordingStream.h"
#include "recording/SpeakerAudio.h"

#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

#include <algorithm>
#include <map>
#include <utility>

namespace speecher {
namespace {

// A pause this long after speech ends the utterance.
constexpr int kUtterancePauseMs = 800;
constexpr qsizetype kUtterancePauseBytes = qsizetype(kUtterancePauseMs) * kSpeechBytesPerSecond / 1000;
// Speech that runs this long without a pause is ended anyway, under Codex's
// 30 s max_utterance_duration_ms. Counted in audio, as the service counts it:
// 16 kHz mono s16.
constexpr qsizetype kLongestUtteranceBytes = qsizetype(25) * 16000 * 2;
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

QString recordingFolder(const RecordingSettings &settings)
{
    return settings.folder.isEmpty()
        ? QDir(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).filePath(QStringLiteral("Speecher"))
        : settings.folder;
}

// Letters and digits of any script stay, lowered; every run of anything else
// is one dash.
QString recordingPath(const QString &folder, const QString &title, RecordingFormat format, const QDateTime &startedAt)
{
    QString name;
    for (const QChar c : title.toLower()) {
        if (c.isLetterOrNumber()) {
            name += c;
        } else if (!name.isEmpty() && !name.endsWith(QLatin1Char('-'))) {
            name += QLatin1Char('-');
        }
    }
    if (!name.isEmpty() && !name.endsWith(QLatin1Char('-'))) {
        name += QLatin1Char('-');
    }
    name += startedAt.toString(QStringLiteral("yyyy-MM-dd-HHmm"));
    return QDir(folder).filePath(name + (format == RecordingFormat::PlainText ? QStringLiteral(".txt")
                                                                               : QStringLiteral(".md")));
}

// Opened NewOnly, so an existing file is never written to, and a name taken
// by the time it opens moves on to the next. Unbuffered, so a line that could
// not be written is not written after all with the next.
bool RecordingTranscript::create(const QString &path, QString *error)
{
    const QFileInfo requested(path);
    if (!QDir().mkpath(requested.absolutePath())) {
        *error = recordingFileError(requested.absolutePath(), QStringLiteral("the folder could not be created"));
        return false;
    }
    const QString stem = requested.completeBaseName();
    const QString suffix = requested.suffix().isEmpty() ? QString() : QLatin1Char('.') + requested.suffix();
    for (int copy = 1;; ++copy) {
        const QString name = copy == 1 ? requested.fileName() : QStringLiteral("%1-%2%3").arg(stem).arg(copy).arg(suffix);
        m_file.setFileName(requested.dir().filePath(name));
        if (m_file.open(QIODevice::WriteOnly | QIODevice::NewOnly | QIODevice::Unbuffered)) {
            return true;
        }
        if (!m_file.exists()) {
            *error = recordingFileError(m_file.fileName(), m_file.errorString());
            return false;
        }
    }
}

QString RecordingTranscript::path() const
{
    return m_file.fileName();
}

bool RecordingTranscript::append(qint64 elapsedMs, const QString &speaker, const QString &text, QString *error)
{
    if (!m_file.isOpen()) {
        *error = recordingFileError(m_file.fileName(), QStringLiteral("part of an earlier line could not be removed"));
        return false;
    }
    const QByteArray line = (transcriptLineText({elapsedMs, speaker, text.simplified()}) + QLatin1Char('\n')).toUtf8();
    const qint64 end = m_file.pos();
    if (m_file.write(line) != line.size() || !m_file.flush()) {
        *error = recordingFileError(m_file.fileName(), m_file.errorString());
        // What part of the line went in is cut off, so the next line does not
        // run on from it; a file that cannot be cut takes no more lines.
        if (!m_file.resize(end)) {
            m_file.close();
        }
        return false;
    }
    return true;
}

// Unbuffered and never shorter than what it replaces for longer than one
// write, so a reader following the file loses nothing.
void RecordingTranscript::renameSpeaker(const QString &from, const QString &to)
{
    QFile written(m_file.fileName());
    if (!m_file.isOpen() || !written.open(QIODevice::ReadOnly)) {
        return;
    }
    const QByteArray before = written.readAll();
    const QByteArray after = withSpeakerRenamed(before, from, to);
    if (!m_file.seek(0) || m_file.write(after) != after.size()) {
        m_file.seek(0);
        m_file.write(before);
    }
    m_file.resize(m_file.pos());
}

void RecordingTranscript::close()
{
    m_file.close();
}

// The microphone as the recording's stream hears it: without what the
// speakers play when there is an echo canceller, and silent while a dictation
// has the microphone. The canceller takes the microphone whole, as Skip
// silence would throw its alignment off. It holds audio back, so it is given
// silence for the dictation rather than nothing: it stays lined up with
// system audio, what it held from before the dictation still comes out, and
// what it holds at the dictation's end is silence.
class RecordingMicrophone final : public AudioInput {
public:
    RecordingMicrophone(AudioInput *microphone,
                        AudioInput *systemAudio,
                        std::unique_ptr<EchoCanceller> canceller,
                        QObject *parent)
        : AudioInput(parent)
        , m_microphone(microphone)
        , m_canceller(std::move(canceller))
    {
        m_microphone->setParent(this);
        if (m_canceller) {
            m_microphone->keepSilence();
        }
        connect(m_microphone, &AudioInput::audioChunk, this, [this](const QByteArray &pcm) {
            const QByteArray heard = m_silenced ? QByteArray(pcm.size(), '\0') : pcm;
            deliver(m_canceller ? m_canceller->process(heard) : heard);
        });
        connect(m_microphone, &AudioInput::levelChanged, this, &AudioInput::levelChanged);
        connect(m_microphone, &AudioInput::started, this, &AudioInput::started);
        connect(m_microphone, &AudioInput::stopped, this, [this] {
            stopCancelling();
            emit stopped();
        });
        // What the canceller held goes first, while the stream still takes it.
        connect(m_microphone, &AudioInput::failed, this, [this](const QString &message) {
            stopCancelling();
            emit failed(message);
        });
        if (m_canceller && systemAudio) {
            connect(systemAudio, &AudioInput::audioChunk, this, [this](const QByteArray &pcm) {
                if (m_canceller) {
                    m_canceller->addReference(pcm);
                }
            });
        }
    }

    void start() override { m_microphone->start(); }

    void stop() override { m_microphone->stop(); }

    // What the canceller held goes too.
    void abort() override
    {
        m_microphone->abort();
        m_canceller.reset();
    }

    bool isActive() const override { return m_microphone->isActive(); }

    QString echoCancellationWarning() const override { return m_microphone->echoCancellationWarning(); }

    void setSilenced(bool silenced) { m_silenced = silenced; }

    bool cancelsEcho() const { return m_canceller != nullptr; }

    // The canceller gives back what it held, once, as nothing may go in
    // after; the microphone's audio then passes as it comes.
    void stopCancelling()
    {
        if (m_canceller) {
            deliver(std::exchange(m_canceller, nullptr)->flush());
        }
    }

private:
    void deliver(const QByteArray &pcm)
    {
        if (!pcm.isEmpty()) {
            emit audioChunk(pcm);
        }
    }

    AudioInput *m_microphone;
    std::unique_ptr<EchoCanceller> m_canceller;
    bool m_silenced = false;
};

// System audio as the recording's "them" stream hears it. The recording, not
// the stream, stops system audio, as it is also the echo canceller's
// reference: a stream that ends on its own, as when its provider refuses a
// second session, leaves the canceller cancelling.
class RecordingSystemAudio final : public AudioInput {
public:
    RecordingSystemAudio(AudioInput *systemAudio, QObject *parent)
        : AudioInput(parent)
        , m_systemAudio(systemAudio)
    {
        m_systemAudio->setParent(this);
        connect(m_systemAudio, &AudioInput::audioChunk, this, &AudioInput::audioChunk);
        connect(m_systemAudio, &AudioInput::levelChanged, this, &AudioInput::levelChanged);
        connect(m_systemAudio, &AudioInput::started, this, &AudioInput::started);
        connect(m_systemAudio, &AudioInput::stopped, this, &AudioInput::stopped);
        connect(m_systemAudio, &AudioInput::failed, this, [this](const QString &message) {
            m_capturing = false;
            emit failed(message);
        });
    }

    void start() override
    {
        m_capturing = true;
        m_systemAudio->start();
    }

    // The recording stops system audio once the microphone has, and its
    // stream takes what it delivers as it stops.
    void stop() override
    {
        if (std::exchange(m_capturing, false)) {
            m_systemAudio->stop();
        } else {
            reportLater([this] { emit stopped(); });
        }
    }

    // The stream is done with system audio; stopCapture() stops it.
    void abort() override { dropReports(); }

    // From start() until system audio fails or is stopped.
    bool isActive() const override { return m_capturing; }

    // Stops it at once, with nothing more for its stream, a stop under way
    // too.
    void stopCapture()
    {
        m_capturing = false;
        m_systemAudio->abort();
    }

private:
    AudioInput *m_systemAudio;
    bool m_capturing = false;
};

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
        writeLine(speakerOf(stream, startMs, endMs), text);
        extendStop();
    });
    connect(stream.speech, &RecordingStream::finished, this,
            [this, &stream](const QString &error) { handleStreamFinished(stream, error); });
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
    RecordingStatus status{true, m_transcript.path(), m_clock.elapsed(), streams, m_unwrittenLines, m_writeError,
                           echoCancellationWarning};
    status.title = m_title;
    status.stoppedAfterSilence = m_stoppedAfterSilence;
    return status;
}

QList<RecordingSpeaker> RecordingSession::speakers() const
{
    if (!isRecording()) {
        return {};
    }
    QList<RecordingSpeaker> speakers{{m_me.status.speaker, m_me.turns}};
    if (!m_speakers || m_speakers->turns().isEmpty()) {
        if (!m_them.turns.isEmpty()) {
            speakers.append({m_callName, m_them.turns});
        }
        return speakers;
    }
    // By number, the order they were first heard in; one name is one person.
    std::map<int, QList<SpeakerTurn>> turns;
    for (SpeakerTurn turn : m_speakers->turns()) {
        turn.startMs += m_callStartMs;
        turn.endMs += m_callStartMs;
        turns[turn.speaker].append(turn);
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
    if (!m_transcript.create(path, &error)) {
        done(error);
        return;
    }
    m_title = request.title;
    m_me.status = {recordingMicrophoneSpeaker()};
    m_them.status = {recordingSystemAudioSpeaker()};
    m_me.turns.clear();
    m_them.turns.clear();
    m_callStartMs = -1;
    m_names.clear();
    m_callName = recordingSystemAudioSpeaker();
    m_unwrittenLines = 0;
    m_writeError.clear();
    m_echoCancellationWarning.clear();
    m_stoppedAfterSilence = false;
    m_finishing = false;
    const bool microphoneOnly = request.microphoneOnly || !settings.recording.systemAudio;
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
    m_microphone = new RecordingMicrophone(m_createMicrophone(this), m_systemAudio, std::move(canceller), this);
    m_microphone->setSilenced(m_dictating);
    m_me.connecting = true;
    m_them.connecting = m_systemAudio != nullptr;
    m_voiceThreshold = settings.audio.vadThresholdPercent;
    m_silence.setInterval(settings.recording.autoStopMinutes * s_autoStopMinuteMs);
    m_audio = settings.recording.keepAudio ? new RecordingAudio(m_transcript.path(), this) : nullptr;
    setPhase(Phase::Starting);
    m_startDone = std::move(done);
    m_clock.start();
    startStream(m_me, m_microphone, m_microphone, streamSettings);
    if (m_systemAudio) {
        SpeakerTracker *tracker = m_providers->createSpeakerTracker(settings.speech.local.runsOn, this);
        m_speakers = tracker ? new SpeakerAudio(m_systemAudio, tracker, this) : nullptr;
        if (m_speakers) {
            connect(m_speakers, &SpeakerAudio::turnsChanged, this, &RecordingSession::speakersChanged);
        }
        startStream(m_them, m_systemAudio, m_speakers ? static_cast<AudioInput *>(m_speakers) : m_systemAudio, streamSettings);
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
        if (&stream == &m_them && m_callStartMs < 0) {
            m_callStartMs = m_clock.elapsed();
        }
        if (m_audio) {
            m_audio->hear(&stream == &m_me ? 0 : 1, m_clock.elapsed(), pcm);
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
    } else if (from == m_callName) {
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
    const QString path = m_transcript.path();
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
    QFile::remove(path);
}

void RecordingSession::setDictating(bool dictating)
{
    if (dictating == m_dictating) {
        return;
    }
    m_dictating = dictating;
    if (m_microphone) {
        m_microphone->setSilenced(dictating);
    }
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
    const bool toldApart = &stream == &m_them && m_speakers;
    if (isVoiced(rmsForPcm16(pcm), m_voiceThreshold)) {
        if (m_silence.isActive()) {
            m_silence.start();
        }
        const qint64 nowMs = m_clock.elapsed();
        if (stream.utteranceOpen) {
            stream.turns.last().endMs = nowMs;
        } else {
            stream.turns.append({nowMs, nowMs, 0, true});
            emit speakersChanged();
        }
        if (!std::exchange(stream.utteranceOpen, true)) {
            stream.speech->beginUtterance(pcm.size());
            stream.utteranceStartMs = toldApart ? m_speakers->deliveredMs() - pcm.size() * 1000 / kSpeechBytesPerSecond : 0;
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
    if (stream.utteranceBytes >= kLongestUtteranceBytes
        || (toldApart
            && (stream.quietBytes >= kUtterancePauseBytes || m_speakers->speakerChangedSince(stream.utteranceStartMs)))) {
        endUtterance(stream);
    }
}

void RecordingSession::endUtterance(Stream &stream)
{
    forgetUtterance(stream);
    stream.speech->endUtterance();
}

void RecordingSession::forgetUtterance(Stream &stream)
{
    if (std::exchange(stream.utteranceOpen, false)) {
        stream.turns.last().open = false;
        emit speakersChanged();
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
    const std::optional<int> speaker =
        &stream == &m_them && m_speakers ? m_speakers->speakerBetween(startMs, endMs) : std::nullopt;
    return speaker ? nameOf(*speaker) : &stream == &m_them ? m_callName : stream.status.speaker;
}

QString RecordingSession::nameOf(int speaker) const
{
    return m_names.value(speaker, recordingSpeakerName(speaker));
}

void RecordingSession::writeLine(const QString &speaker, const QString &text)
{
    if (m_phase == Phase::Off || text.simplified().isEmpty()) {
        return;
    }
    QString error;
    const qint64 atMs = m_clock.elapsed();
    if (!m_transcript.append(atMs, speaker, text, &error)) {
        qWarning().noquote() << "recording could not write a line: " + error;
        if (m_unwrittenLines++ == 0) {
            m_writeError = error;
            emit problemChanged();
        }
        return;
    }
    emit lineWritten(atMs, speaker, text.simplified());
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
    if (m_phase != Phase::Stopping) {
        stream.status.endedAtMs = m_clock.elapsed();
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
    QFile::remove(m_transcript.path());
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
    setPhase(Phase::Off);
    qInfo().noquote() << "recording stopped path=" + last.path;
    emit recordingChanged(false);
    emit stopped(last);
}

} // namespace speecher
