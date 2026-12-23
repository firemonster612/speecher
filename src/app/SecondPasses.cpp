#include "app/SecondPasses.h"

#include "app/MeetingCleanup.h"
#include "app/MeetingVoices.h"
#include "core/SettingsStore.h"
#include "core/history/HistoryStore.h"
#include "dictation/DictationPlan.h"
#include "dictation/DictationSession.h"
#include "providers/LocalModelStore.h"
#include "recording/RecordingSession.h"
#include "recording/SecondPass.h"

#include <QDebug>

#include <algorithm>
#include <utility>

namespace speecher {

namespace {

// Lets go of what may be in the middle of its own signal.
void letGo(QObject *done)
{
    done->disconnect();
    done->deleteLater();
}

} // namespace

SecondPasses::SecondPasses(HistoryStore &history, SettingsStore &settings, ProviderRegistry &providers,
                           LocalModelStore &localModels, DictationSession &dictation, RecordingSession &recording,
                           MeetingVoices &voices, QObject *parent)
    : QObject(parent)
    , m_history(history)
    , m_settings(settings)
    , m_providers(providers)
    , m_localModels(localModels)
    , m_dictation(dictation)
    , m_recording(recording)
    , m_voices(voices)
    , m_pass(nullptr, letGo)
    , m_cleanup(nullptr, letGo)
{
    // Queued, as History says changed in the middle of a change.
    connect(&history, &HistoryStore::changed, this, &SecondPasses::followHistory, Qt::QueuedConnection);
    connect(&localModels, &LocalModelStore::downloadFinished, this, &SecondPasses::followHistory, Qt::QueuedConnection);
    // The person may choose another model than the one it waits for, or none.
    connect(&settings, &SettingsStore::snapshotApplied, this, &SecondPasses::followHistory, Qt::QueuedConnection);
    connect(&dictation, &DictationSession::stateChanged, this, &SecondPasses::giveWay);
    connect(&recording, &RecordingSession::phaseChanged, this, &SecondPasses::giveWay);
    QMetaObject::invokeMethod(this, &SecondPasses::followHistory, Qt::QueuedConnection);
}

SecondPasses::~SecondPasses()
{
    // Now, not later: Speecher is closing, so no later comes.
    delete m_pass.release();
    delete m_cleanup.release();
}

qint64 SecondPasses::current() const
{
    return m_current;
}

double SecondPasses::progress() const
{
    return m_cleanup ? m_cleanup->progress() : m_pass ? m_pass->progress() : 0;
}

void SecondPasses::followHistory()
{
    if (m_current) {
        const std::optional<HistoryEntry> entry = m_history.entry(m_current);
        if (entry && entry->secondPass == m_asked && entry->stats.finishedAt.isValid()) {
            return;
        }
        // Deleted, or the person keeps the words from the call.
        m_current = 0;
        m_pass.reset();
        m_cleanup.reset();
        emit progressChanged();
    }
    for (const qint64 id : m_history.waitingSecondPasses()) {
        const HistorySecondPass pass = m_history.entry(id).value_or(HistoryEntry{}).secondPass;
        if (!canGoOn(pass)) {
            continue;
        }
        m_current = id;
        m_asked = pass;
        if (m_asked.cleaning) {
            cleanUp();
        } else {
            listenThen([this] { run(); });
        }
        return;
    }
}

bool SecondPasses::canGoOn(const HistorySecondPass &pass) const
{
    if (pass.cleaning) {
        return true;
    }
    const AppSettings plan = planSecondPass(m_settings.dictationSnapshot(), pass.onThisComputer);
    const LocalModel *model = plan.speech.services.order.value(0) == providerKey(ProviderId::Local)
        ? findLocalModel(localModelId(plan.speech))
        : nullptr;
    return !model || m_localModels.isDownloaded(*model);
}

void SecondPasses::listenThen(std::function<void()> next)
{
    m_voices.listen(m_current, this, [this, id = m_current, asked = m_asked, next = std::move(next)] {
        if (m_current == id && m_asked == asked) {
            next();
        }
    });
}

void SecondPasses::run()
{
    // The person may have chosen another model meanwhile.
    if (!canGoOn(m_asked)) {
        m_current = 0;
        followHistory();
        return;
    }
    const HistoryEntry entry = m_history.entry(m_current).value_or(HistoryEntry{});
    const AppSettings plan = planSecondPass(m_settings.dictationSnapshot(), entry.secondPass.onThisComputer);
    if (plan.speech.services.order.isEmpty() || entry.audioPath.isEmpty()) {
        endWords();
        return;
    }
    m_pass.reset(new SecondPass(m_history.audioFile(entry), entry.room, plan, &m_providers));
    connect(m_pass.get(), &SecondPass::progressChanged, this, &SecondPasses::progressChanged);
    // Both queued, so end() can delete the pass that says them.
    const auto failed = [this, pass = m_pass.get()](const QString &message) {
        if (m_pass.get() != pass) {
            return;
        }
        fail(message);
    };
    connect(m_pass.get(), &SecondPass::failed, this, failed, Qt::QueuedConnection);
    const auto finished = [this, pass = m_pass.get()](const QList<HeardPart> &heard) {
        if (m_pass.get() != pass) {
            return;
        }
        const QList<HistoryLine> live = m_history.lines(m_current);
        const bool nothingHeard = std::ranges::all_of(heard, &QString::isEmpty, &HeardPart::text);
        if (!nothingHeard && !replaceLines(secondPassLines(live, heard))) {
            return;
        }
        // It may tell more people apart than the call did.
        m_voices.linesChanged(m_current);
        listenThen([this] { endWords(); });
    };
    connect(m_pass.get(), &SecondPass::finished, this, finished, Qt::QueuedConnection);
    giveWay();
    m_pass->start();
    emit progressChanged();
}

bool SecondPasses::replaceLines(const QList<HistoryLine> &lines)
{
    switch (m_history.replaceRecording(m_current, lines)) {
    case HistoryStore::Replaced::Failed:
        fail(QStringLiteral("The transcript couldn't be saved."));
        return false;
    case HistoryStore::Replaced::Edited:
        qInfo() << "second pass left a transcript that was changed as it is";
        return true;
    case HistoryStore::Replaced::Done:
        return true;
    }
    Q_UNREACHABLE_RETURN(false);
}

void SecondPasses::cleanUp()
{
    const QList<HistoryLine> said = m_history.lines(m_current);
    m_cleanup.reset(new MeetingCleanup(m_settings, m_providers));
    connect(m_cleanup.get(), &MeetingCleanup::progressChanged, this, &SecondPasses::progressChanged);
    connect(m_cleanup.get(), &MeetingCleanup::failed, this, &SecondPasses::fail);
    connect(m_cleanup.get(), &MeetingCleanup::finished, this, [this, said](const QStringList &texts) {
        // Who said a line may have changed meanwhile.
        QList<HistoryLine> lines = m_history.lines(m_current);
        if (std::ranges::equal(lines, said, {}, &HistoryLine::text, &HistoryLine::text)) {
            for (qsizetype i = 0; i < lines.size(); ++i) {
                if (HistoryLine &line = lines[i]; line.text != texts.at(i)) {
                    line.asSpoken = line.asSpoken.isEmpty() ? line.text : line.asSpoken;
                    line.text = texts.at(i);
                }
            }
            if (!replaceLines(lines)) {
                return;
            }
        }
        end({});
    });
    m_cleanup->start(said);
}

void SecondPasses::fail(const QString &message)
{
    qWarning().noquote() << (m_asked.cleaning ? "meeting cleanup failed: " : "second pass failed: ") + message;
    HistorySecondPass left = m_asked;
    left.state = HistorySecondPass::State::Failed;
    left.problem = message;
    end(left);
}

void SecondPasses::endWords()
{
    end(m_settings.dictationSnapshot().recording.cleanUp
            ? HistorySecondPass{.state = HistorySecondPass::State::Waiting, .cleaning = true}
            : HistorySecondPass{});
}

void SecondPasses::end(const HistorySecondPass &left)
{
    const qint64 id = std::exchange(m_current, 0);
    // Now, not later: its change may delete the audio, and Windows won't while
    // the pass has it open.
    delete m_pass.release();
    m_cleanup.reset();
    // Its change brings the next.
    m_history.setSecondPass(id, left);
    emit progressChanged();
}

void SecondPasses::letGoOf(qint64 id)
{
    if (id != m_current) {
        return;
    }
    m_current = 0;
    delete m_pass.release();
    m_cleanup.reset();
    emit progressChanged();
    QMetaObject::invokeMethod(this, &SecondPasses::followHistory, Qt::QueuedConnection);
}

void SecondPasses::giveWay()
{
    // Not one that is done, whose voices are listened to.
    if (m_pass && m_pass->progress() < 1) {
        const DictationState state = m_dictation.state();
        m_pass->setWaiting((state != DictationState::Idle && state != DictationState::Error)
                           || m_recording.phase() != RecordingSession::Phase::Off);
    }
}

} // namespace speecher
