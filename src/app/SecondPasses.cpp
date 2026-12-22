#include "app/SecondPasses.h"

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

// A pass is let go from inside its own signals.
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
    , m_pass(nullptr, [](SecondPass *pass) {
        pass->disconnect();
        pass->deleteLater();
    })
{
    // Queued, as History says changed in the middle of a change.
    connect(&history, &HistoryStore::changed, this, &SecondPasses::followHistory, Qt::QueuedConnection);
    connect(&localModels, &LocalModelStore::downloadFinished, this, &SecondPasses::followHistory, Qt::QueuedConnection);
    connect(&dictation, &DictationSession::stateChanged, this, &SecondPasses::giveWay);
    connect(&recording, &RecordingSession::phaseChanged, this, &SecondPasses::giveWay);
    QMetaObject::invokeMethod(this, &SecondPasses::followHistory, Qt::QueuedConnection);
}

SecondPasses::~SecondPasses() = default;

qint64 SecondPasses::current() const
{
    return m_current;
}

double SecondPasses::progress() const
{
    return m_pass ? m_pass->progress() : 0;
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
        emit progressChanged();
    }
    if (const std::optional<HistoryEntry> next = m_history.entry(m_history.waitingSecondPass())) {
        m_current = next->id;
        m_asked = next->secondPass;
        listenThen([this] { run(); });
    }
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
    const HistoryEntry entry = m_history.entry(m_current).value_or(HistoryEntry{});
    const AppSettings plan = planSecondPass(m_settings.dictationSnapshot(), entry.secondPass.onThisComputer);
    if (plan.speech.services.order.value(0) == providerKey(ProviderId::Local)) {
        const LocalModel *model = findLocalModel(localModelId(plan.speech));
        if (model && !m_localModels.isDownloaded(*model, plan.speech.local.runsOn)) {
            m_current = 0;
            return;
        }
    }
    if (plan.speech.services.order.isEmpty() || entry.audioPath.isEmpty()) {
        end({});
        return;
    }
    m_pass.reset(new SecondPass(m_history.audioFile(entry), m_asked.room, plan, &m_providers));
    connect(m_pass.get(), &SecondPass::progressChanged, this, &SecondPasses::progressChanged);
    // Both queued, so end() can delete the pass that says them.
    const auto failed = [this, pass = m_pass.get()](const QString &message) {
        if (m_pass.get() != pass) {
            return;
        }
        qWarning().noquote() << "second pass failed: " + message;
        HistorySecondPass left = m_asked;
        left.state = HistorySecondPass::State::Failed;
        left.problem = message;
        end(left);
    };
    connect(m_pass.get(), &SecondPass::failed, this, failed, Qt::QueuedConnection);
    const auto finished = [this, pass = m_pass.get()](const QList<HeardPart> &heard) {
        if (m_pass.get() != pass) {
            return;
        }
        const QList<HistoryLine> live = m_history.lines(m_current);
        const bool nothingHeard = std::ranges::all_of(heard, &QString::isEmpty, &HeardPart::text);
        // A file the person changed is theirs, so it stays as it is.
        if (!nothingHeard && !m_history.replaceRecording(m_current, secondPassLines(live, heard))) {
            qInfo() << "second pass left a transcript that was changed as it is";
        }
        // It may tell more people apart than the call did.
        m_voices.linesChanged(m_current);
        listenThen([this] { end({}); });
    };
    connect(m_pass.get(), &SecondPass::finished, this, finished, Qt::QueuedConnection);
    giveWay();
    m_pass->start();
    emit progressChanged();
}

void SecondPasses::end(const HistorySecondPass &left)
{
    const qint64 id = std::exchange(m_current, 0);
    // Now, not later: its change may delete the audio, and Windows won't while
    // the pass has it open.
    delete m_pass.release();
    // Its change brings the next.
    m_history.setSecondPass(id, left);
    emit progressChanged();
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
