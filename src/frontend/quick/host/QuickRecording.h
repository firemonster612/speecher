#pragma once

#include "frontend/quick/host/HostSingleton.h"

#include <QObject>
#include <QQmlEngine>
#include <QTimer>
#include <QUrl>
#include <QVariant>

#include <optional>
#include <utility>

namespace speecher {

class ApplicationController;

// The UI's Recording singleton: the recording running, started from the
// Meetings page, the tray, the Recording Shortcut or `speecher meetings`
// alike (its phase, name, file, time, streams and their levels, its lines as
// the file takes them, and what went wrong), what Record would run with now
// and why it can't, and starting and stopping one. Data only;
// pages/recordings/RecordingWords.js words it.
class QuickRecording final : public QObject, public HostSingleton<QuickRecording> {
    Q_OBJECT
    QML_NAMED_ELEMENT(Recording)
    QML_SINGLETON
    // off, starting, recording or stopping.
    Q_PROPERTY(QString state READ state NOTIFY stateChanged)
    // Whether the one recording is paused, hearing nothing.
    Q_PROPERTY(bool paused READ paused WRITE setPaused NOTIFY pausedChanged)
    // The running recording's name (empty without one) and file.
    Q_PROPERTY(QString title READ title NOTIFY titleChanged)
    Q_PROPERTY(QUrl fileUrl READ fileUrl NOTIFY stateChanged)
    // How long it has run, ticking each second.
    Q_PROPERTY(qint64 elapsedMs READ elapsedMs NOTIFY elapsedChanged)
    // [{ speaker (me, them), state (recording, paused, reconnecting,
    // stopped), problem, lostAudioMs }], the microphone first.
    Q_PROPERTY(QVariantList streams READ streams NOTIFY problemsChanged)
    // { me, them }: each stream's input level, 0 to 1.
    Q_PROPERTY(QVariantMap levels READ levels NOTIFY levelsChanged)
    // Who has spoken, the microphone first: [{ speaker, talking, share (of all
    // the speech, 0 to 1), turns ([{ startMs, endMs }] of the last minute) }].
    Q_PROPERTY(QVariantList speakers READ speakers NOTIFY speakersChanged)
    // The recording's lines so far, [{ atMs, speaker, text }], as it
    // started; lineAdded brings each one after.
    Q_PROPERTY(QVariantList lines READ lines NOTIFY stateChanged)
    // Core's words for echo that stays in the microphone, and for the lines
    // the file could not take.
    Q_PROPERTY(QString echoWarning READ echoWarning NOTIFY problemsChanged)
    Q_PROPERTY(int unwrittenLines READ unwrittenLines NOTIFY problemsChanged)
    Q_PROPERTY(QString writeError READ writeError NOTIFY problemsChanged)
    // Why the last start failed, in core's words, until the next start. A
    // start cancelled while it connected leaves none.
    Q_PROPERTY(QString problem READ problem NOTIFY problemChanged)
    // Why Record can't start now, in core's words (no service that can
    // record), or empty.
    Q_PROPERTY(QString refusal READ refusal NOTIFY planChanged)
    // What Start would run with: { service and model (what writes as people
    // talk; service empty where it can't), secondService and secondModel (what
    // goes over the call afterwards; empty for nothing), sources (both, mic),
    // profile (the Writing Profile it takes), folder, folderUrl, format (md, txt), autoStopMinutes, canRecord (the
    // speech services that can write as people talk) }.
    Q_PROPERTY(QVariantMap plan READ plan NOTIFY planChanged)
    // The plan the recording running started with, which later changes
    // leave alone; empty while none runs.
    Q_PROPERTY(QVariantMap running READ running NOTIFY stateChanged)
    // Whether this computer captures what it plays, as "them".
    Q_PROPERTY(bool canRecordCallAudio READ canRecordCallAudio CONSTANT)
    // The call going on now, recorded or not: { app (its id in Settings'
    // recordingCallApps), name ("Slack huddle"), startedAt (a date) }, or
    // empty.
    Q_PROPERTY(QVariantMap call READ call NOTIFY callChanged)
    // The History Entry of the recording running or last run; 0 for none.
    Q_PROPERTY(qint64 lastEntry READ lastEntry NOTIFY stateChanged)

public:
    explicit QuickRecording(ApplicationController *controller, QObject *parent = nullptr);

    QString state() const;
    bool paused() const;
    void setPaused(bool paused);
    QString title() const;
    QUrl fileUrl() const;
    qint64 elapsedMs() const;
    QVariantList streams() const;
    QVariantList speakers() const;
    QVariantMap levels() const { return m_levels; }
    QVariantList lines() const { return m_lines; }
    QString echoWarning() const;
    int unwrittenLines() const;
    QString writeError() const;
    QString problem() const { return m_problem; }
    QString refusal() const;
    QVariantMap plan() const;
    QVariantMap running() const { return m_running; }
    bool canRecordCallAudio() const;
    QVariantMap call() const;
    qint64 lastEntry() const;

    // Starts a recording named title (trimmed; empty for none) with the saved
    // settings; problem says why one didn't start. room: one microphone hears
    // everyone.
    Q_INVOKABLE void start(const QString &title, bool room = false);
    // Goes on with the one Speecher closed during, History Entry id.
    Q_INVOKABLE void goOn(qint64 id);
    // Stops the recording running, or cancels one still connecting.
    Q_INVOKABLE void stop();
    // The folder transcripts go in, as the folder chooser gives it.
    Q_INVOKABLE void setFolder(const QUrl &folder);

signals:
    void stateChanged();
    void pausedChanged();
    void titleChanged();
    void elapsedChanged();
    void problemsChanged();
    void levelsChanged();
    void speakersChanged();
    void problemChanged();
    void planChanged();
    void callChanged();
    // { atMs, speaker, text }: a line the file just took.
    void lineAdded(const QVariantMap &line);
    // from's lines, so far and to come, are to's.
    void speakerRenamed(const QString &from, const QString &to);

private:
    QVariantMap planNow() const;
    void refreshPlan();
    // Each stream's lostAudioMs and unwrittenLines, which the clock watches.
    std::pair<QList<qint64>, int> problemCounts() const;

    ApplicationController *m_controller;
    QVariantList m_lines;
    // What the recording starting goes on from.
    QVariantList m_earlierLines;
    QVariantMap m_levels;
    QString m_problem;
    // Working the plan out decodes the settings and plans two passes, so it is
    // kept from its first read, until what it is made of changes.
    mutable std::optional<QVariantMap> m_plan;
    QVariantMap m_running;
    QTimer m_clock;
    std::pair<QList<qint64>, int> m_problemCounts;
};

} // namespace speecher
