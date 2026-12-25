#include "frontend/quick/host/QuickRecording.h"

#include "app/Accounts.h"
#include "app/ApplicationController.h"
#include "app/HistoryKeeper.h"
#include "app/PlatformComposition.h"
#include "core/Apps.h"
#include "core/SecretStore.h"
#include "core/SettingsStore.h"
#include "core/history/HistoryStore.h"
#include "core/settings/SpokenLanguages.h"
#include "dictation/DictationPlan.h"
#include "frontend/quick/host/QmlValues.h"
#include "providers/ProviderRegistry.h"
#include "recording/CallDetector.h"
#include "recording/RecordingPresentation.h"
#include "recording/RecordingSession.h"

#include <QUrl>

#include <numeric>

namespace speecher {
namespace {

// With when they began to say it, as the lines come in the order they end.
QVariantMap runningLine(const HistoryLine &line)
{
    QVariantMap record = lineRecord(line);
    record.insert(QStringLiteral("startMs"), line.startMs);
    return record;
}

} // namespace

QuickRecording::QuickRecording(ApplicationController *controller, QObject *parent)
    : QObject(parent)
    , m_controller(controller)
{
    RecordingSession *recording = controller->recording();
    m_clock.setInterval(1000);
    connect(&m_clock, &QTimer::timeout, this, [this] {
        emit elapsedChanged();
        emit speakersChanged();
        // The session signals only a stream's first lost audio and the first
        // unwritten line; the counts after that grow quietly.
        const auto counts = problemCounts();
        if (counts != m_problemCounts) {
            m_problemCounts = counts;
            emit problemsChanged();
        }
    });
    const auto phaseChanged = [this] {
        const QString now = state();
        if (now == u"starting") {
            m_lines = m_earlierLines;
            m_running = plan();
        } else if (now == u"off") {
            m_running.clear();
        }
        if (now == u"off") {
            m_levels.clear();
            emit levelsChanged();
        }
        (now == u"recording" || now == u"stopping") ? m_clock.start() : m_clock.stop();
        emit stateChanged();
        emit titleChanged();
        emit elapsedChanged();
        emit problemsChanged();
        emit speakersChanged();
    };
    connect(recording, &RecordingSession::phaseChanged, this, phaseChanged);
    connect(controller, &ApplicationController::recordingStartPendingChanged, this, phaseChanged);
    connect(recording, &RecordingSession::pausedChanged, this, &QuickRecording::pausedChanged);
    connect(recording, &RecordingSession::titleChanged, this, &QuickRecording::titleChanged);
    connect(recording, &RecordingSession::problemChanged, this, &QuickRecording::problemsChanged);
    connect(recording, &RecordingSession::lineWritten, this,
            [this](const HistoryLine &said) {
                const QVariantMap line = runningLine(said);
                m_lines.append(line);
                emit lineAdded(line);
            });
    connect(recording, &RecordingSession::speakerRenamed, this, [this](const QString &from, const QString &to) {
        for (QVariant &line : m_lines) {
            QVariantMap said = line.toMap();
            if (said.value(QStringLiteral("speaker")) == from) {
                said.insert(QStringLiteral("speaker"), to);
                line = said;
            }
        }
        emit speakerRenamed(from, to);
    });
    connect(recording, &RecordingSession::speakersChanged, this, &QuickRecording::speakersChanged);
    connect(recording, &RecordingSession::levelChanged, this, [this](const QString &speaker, float level) {
        m_levels.insert(speaker, level);
        emit levelsChanged();
    });
    connect(controller, &ApplicationController::recordingStartFinished, this, [this](const QString &error) {
        m_earlierLines.clear();
        const QString problem = error == recordingCancelledText() ? QString() : error;
        if (problem != m_problem) {
            m_problem = problem;
            emit problemChanged();
        }
    });
    connect(controller->settings(), &SettingsStore::snapshotApplied, this, &QuickRecording::refreshPlan);
    // A cloud service can record once its key is known.
    connect(controller->settings()->secrets(), &SecretStore::readFinished, this, &QuickRecording::refreshPlan);
    connect(controller->accounts(), &Accounts::secretsChanged, this, &QuickRecording::refreshPlan);
    if (controller->calls()) {
        connect(controller->calls(), &CallDetector::callChanged, this, &QuickRecording::callChanged);
    }
}

QString QuickRecording::state() const
{
    using Phase = RecordingSession::Phase;
    static constexpr IdPair<Phase> phaseIds[]{
        {Phase::Off, "off"}, {Phase::Starting, "starting"}, {Phase::Recording, "recording"}, {Phase::Stopping, "stopping"}};
    return m_controller->recordingStartPending() ? QStringLiteral("starting")
                                                  : idOf(phaseIds, m_controller->recording()->phase());
}

QString QuickRecording::title() const
{
    return m_controller->recording()->status().title;
}

QUrl QuickRecording::fileUrl() const
{
    return QUrl::fromLocalFile(m_controller->recording()->status().path);
}

qint64 QuickRecording::elapsedMs() const
{
    return m_controller->recording()->status().durationMs;
}

QVariantList QuickRecording::streams() const
{
    QVariantList streams;
    for (const RecordingStreamStatus &stream : m_controller->recording()->status().streams) {
        streams.append(QVariantMap{{QStringLiteral("speaker"), stream.speaker},
                                   {QStringLiteral("state"), recordingStreamStateName(stream.state)},
                                   {QStringLiteral("problem"), stream.problem},
                                   {QStringLiteral("lostAudioMs"), stream.lostAudioMs}});
    }
    return streams;
}

QVariantList QuickRecording::speakers() const
{
    constexpr qint64 kShownMs = 60000;
    const QList<RecordingSpeaker> speakers = m_controller->recording()->speakers();
    const auto spokenMs = [](const RecordingSpeaker &speaker) {
        return std::accumulate(speaker.turns.cbegin(), speaker.turns.cend(), qint64(0),
                               [](qint64 sum, const SpeakerTurn &turn) { return sum + turn.endMs - turn.startMs; });
    };
    qint64 allMs = 0;
    for (const RecordingSpeaker &speaker : speakers) {
        allMs += spokenMs(speaker);
    }
    const qint64 since = elapsedMs() - kShownMs;
    QVariantList found;
    for (const RecordingSpeaker &speaker : speakers) {
        QVariantList turns;
        for (const SpeakerTurn &turn : speaker.turns) {
            if (turn.endMs > since) {
                turns.append(QVariantMap{{QStringLiteral("startMs"), turn.startMs}, {QStringLiteral("endMs"), turn.endMs}});
            }
        }
        found.append(QVariantMap{
            {QStringLiteral("speaker"), speaker.speaker},
            {QStringLiteral("talking"), !speaker.turns.isEmpty() && speaker.turns.last().open},
            {QStringLiteral("share"), allMs > 0 ? double(spokenMs(speaker)) / double(allMs) : 0.0},
            {QStringLiteral("turns"), turns},
        });
    }
    return found;
}

QString QuickRecording::echoWarning() const
{
    return m_controller->recording()->status().echoCancellationWarning;
}

std::pair<QList<qint64>, int> QuickRecording::problemCounts() const
{
    const RecordingStatus status = m_controller->recording()->status();
    QList<qint64> lostAudio;
    for (const RecordingStreamStatus &stream : status.streams) {
        lostAudio.append(stream.lostAudioMs);
    }
    return {lostAudio, status.unwrittenLines};
}

int QuickRecording::unwrittenLines() const
{
    return m_controller->recording()->status().unwrittenLines;
}

QString QuickRecording::writeError() const
{
    return m_controller->recording()->status().writeError;
}

QString QuickRecording::refusal() const
{
    return plan().value(QStringLiteral("service")).toString().isEmpty() ? recordingNoServiceText() : QString();
}

QVariantMap QuickRecording::plan() const
{
    if (!m_plan) {
        m_plan = planNow();
    }
    return *m_plan;
}

void QuickRecording::refreshPlan()
{
    if (m_plan && assignIfChanged(*m_plan, planNow())) {
        emit planChanged();
    }
}

QVariantMap QuickRecording::planNow() const
{
    const AppSettings settings = m_controller->settings()->dictationSnapshot();
    const StreamsFinalText streams = streamsFinalText(*m_controller->providerRegistry());
    const ServiceChoice during = recordingChoice(settings);
    const std::optional<ServiceChoice> after = secondPassChoice(settings);
    const RecordingSettings &recording = settings.recording;
    const QString folder = recordingFolder(recording);
    QStringList canRecord;
    for (const QString &service : m_controller->providerRegistry()->offeredSpeechProviders(settings.speech)) {
        if (streams(service, chainSpeechSettings(settings.speech, service))) {
            canRecord << service;
        }
    }
    return {
        {QStringLiteral("canRecord"), canRecord},
        {QStringLiteral("service"), planRecording(settings, {}, streams).speech.services.main()},
        {QStringLiteral("model"), during.model},
        {QStringLiteral("secondService"), after ? after->service : QString()},
        {QStringLiteral("secondModel"), after ? after->model : QString()},
        {QStringLiteral("secondModelHere"), localModelId(planSecondPass(settings, true).speech)},
        {QStringLiteral("sources"),
         recording.systemAudio && canRecordCallAudio() ? QStringLiteral("both") : QStringLiteral("mic")},
        {QStringLiteral("profile"), recordingWritingProfile(settings)},
        {QStringLiteral("folder"), folder},
        {QStringLiteral("folderUrl"), QUrl::fromLocalFile(folder)},
        {QStringLiteral("format"),
         recording.format == RecordingFormat::PlainText ? QStringLiteral("txt") : QStringLiteral("md")},
        {QStringLiteral("autoStopMinutes"), recording.autoStopMinutes},
    };
}

bool QuickRecording::canRecordCallAudio() const
{
    return m_controller->platform()->recordsSystemAudio();
}

QVariantMap QuickRecording::call() const
{
    const CallDetector *calls = m_controller->calls();
    const std::optional<CallDetector::Call> call = calls ? calls->call() : std::nullopt;
    return call ? QVariantMap{{QStringLiteral("app"), call->app},
                              {QStringLiteral("name"), call->name},
                              {QStringLiteral("startedAt"), call->startedAt}}
                : QVariantMap();
}

qint64 QuickRecording::lastEntry() const
{
    return m_controller->recordingHistoryId();
}

bool QuickRecording::paused() const
{
    return m_controller->recording()->isPaused();
}

void QuickRecording::setPaused(bool paused)
{
    m_controller->recording()->setPaused(paused);
}

void QuickRecording::start(const QString &title, bool room)
{
    m_controller->startRecording({.title = title.trimmed(), .room = room}, [](const QString &) {});
}

void QuickRecording::goOn(qint64 id)
{
    const HistoryStore &history = *m_controller->history();
    const std::optional<RecordingRequest> request = goOnRequest(history, id);
    if (!request) {
        return;
    }
    for (const HistoryLine &line : history.lines(id)) {
        m_earlierLines.append(runningLine(line));
    }
    m_controller->startRecording(*request, [](const QString &) {});
}

void QuickRecording::stop()
{
    m_controller->stopRecording();
}

void QuickRecording::setFolder(const QUrl &folder)
{
    if (!folder.isLocalFile()) {
        return;
    }
    m_controller->settings()->edit([&folder](AppSettings &draft) {
        draft.recording.folder = folder.toLocalFile();
        return true;
    });
}

} // namespace speecher
