#include "app/TranscribeSaved.h"

#include "core/SettingsStore.h"
#include "core/history/HistoryPolicy.h"
#include "core/history/HistoryStore.h"
#include "transcribe/FileTranscriptionSession.h"

namespace speecher {

TranscribeSaved::TranscribeSaved(HistoryStore &history, SettingsStore &settings, ProviderRegistry &providers,
                                 QObject *parent)
    : QObject(parent)
    , m_history(history)
    , m_settings(settings)
    , m_session(new FileTranscriptionSession(&settings, &providers, this))
{
    m_session->startOverOnFailure();
    connect(m_session, &FileTranscriptionSession::batchFinished, this,
            [this](const QList<TranscribeFileResult> &results) {
                const TranscribeFileResult &result = results.first();
                const qint64 id = m_ids.takeFirst();
                const std::optional<HistoryEntry> found = m_history.entry(id);
                if (found && found->audioPath == m_audio && result.failed()) {
                    m_history.setProblem(id, result.error);
                } else if (found && found->audioPath == m_audio) {
                    HistoryEntry words;
                    words.text = result.refined;
                    words.rawText = result.raw;
                    words.stats.words = countWords(result.refined);
                    const AppSettings settings = m_settings.dictationSnapshot();
                    const Target target{.applicationId = found->stats.applicationId,
                                        .applicationName = found->stats.appName};
                    words.kept = historyKeep(settings.history, resolveApp(target, settings.apps), target);
                    m_history.transcribed(id, words);
                }
                emit changed();
                next();
            });
}

void TranscribeSaved::transcribe(qint64 id)
{
    if (has(id)) {
        return;
    }
    m_ids.append(id);
    emit changed();
    if (m_ids.size() == 1) {
        next();
    }
}

void TranscribeSaved::next()
{
    while (!m_ids.isEmpty()) {
        const std::optional<HistoryEntry> found = m_history.entry(m_ids.first());
        if (found && found->outcome == HistoryOutcome::Unfinished && found->stats.finishedAt.isValid()) {
            m_audio = found->audioPath;
            m_session->start({m_history.audioFile(*found)}, {.writingProfile = found->stats.profile},
                             {TranscriptDestination::None});
            return;
        }
        // Deleted while it waited.
        m_ids.removeFirst();
    }
}

} // namespace speecher
