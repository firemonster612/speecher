#pragma once

// Cleans up a finished meeting's words with the refinement services: its lines
// go in numbered, some at a time, and come back under the same numbers, so
// every line stays its speaker's and keeps its time.

#include "core/history/HistoryEntry.h"
#include "dictation/TranscriptPipeline.h"

#include <QObject>
#include <QStringList>

namespace speecher {

class ProviderRegistry;
class RefinementChain;
class SettingsStore;

class MeetingCleanup : public QObject {
    Q_OBJECT

public:
    MeetingCleanup(SettingsStore &settings, ProviderRegistry &providers, QObject *parent = nullptr);

    // Ends in finished or failed, at once or later. It runs with the meetings'
    // Writing Profile and its refinement Service Order, also with Clean up my
    // words off, which is about dictation.
    void start(const QList<HistoryLine> &lines);
    // How much is cleaned up, 0 to 1.
    double progress() const;

signals:
    void progressChanged();
    // Each line's words, in order. One that came back missing, or as something
    // else than what was said, has the words it had.
    void finished(const QStringList &texts);
    void failed(const QString &message);

private:
    void next();
    void take(const QString &reply);

    SettingsStore &m_settings;
    ProviderRegistry &m_providers;
    RefinementChain *m_chain;
    AppSettings m_plan;
    TranscriptPipelineResult m_pipeline;
    QList<HistoryLine> m_lines;
    QStringList m_texts;
    // The lines a service has now are those from m_from up to m_to.
    qsizetype m_from = 0;
    qsizetype m_to = 0;
    bool m_asked = false;
    bool m_anyCame = false;
    // Why the last service tried could not do it.
    QString m_lastFailure;
};

} // namespace speecher
