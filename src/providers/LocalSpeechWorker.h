#pragma once

#include "providers/LocalSpeechEngine.h"

#include <QList>
#include <QMutex>
#include <QObject>
#include <QThread>
#include <QWaitCondition>

#include <atomic>
#include <functional>
#include <memory>

namespace speecher {

// The Local Models in memory and whose turn it is on each. A model is loaded
// once however many dictations, recordings and Speed Tests use it, and models
// that differ are loaded side by side, each until nobody has used it for the
// idle time.
//
// Every user has a thread and a session of its own. transcribe.cpp runs one
// call at a time on a model and calls on different models at once, so a call
// waits for its turn on its model alone. One thread for each device would
// have dictation wait out a recording's utterance on another model: seconds,
// where side by side the two only share the processor.
class LocalSpeechWorker final : public QObject {
    Q_OBJECT

public:
    using EngineFactory = std::function<std::unique_ptr<LocalSpeechEngine>(const QString &modelPath)>;
    // Whose call goes first when several wait for a model.
    enum class Priority {
        Dictation,
        Recording,
        // A pass over a call that has ended. It starts a call only while
        // nobody else holds a model, any model.
        Background,
    };

    explicit LocalSpeechWorker(EngineFactory createEngine = &LocalSpeechEngine::createFor, QObject *parent = nullptr);
    // Waits for the calls running to stop. The objects adopted that are
    // waiting to be deleted go with their threads, before the models.
    ~LocalSpeechWorker() override;

    // Moves object onto a thread of its own, which ends once it is deleted.
    void adopt(QObject *object);

    // GUI thread: an attempt of any transcriber starts or ends. A model
    // unloads idleUnloadMinutes after its last use, by the latest attempt's
    // setting; 0 keeps it loaded.
    void attemptStarted(int idleUnloadMinutes);
    void attemptEnded();
    // Any thread.
    bool attemptRunning() const;
    // Has the calls waiting for their turn ask shouldAbort again.
    void recheckAborts();

private:
    struct Model;
    class Turn;
    class TurnSession;
    class TurnSpeakerSession;

public:
    // One user's session on a model, one for speech or one that tells
    // speakers apart. Its thread alone uses it.
    class Client {
    public:
        // shouldAbort is polled during the session's calls, and while they
        // wait for their turn.
        Client(LocalSpeechWorker &worker, std::function<bool()> shouldAbort);
        ~Client();
        Client(const Client &) = delete;
        Client &operator=(const Client &) = delete;

        // Loads modelPath unless it is loaded, and keeps it so until
        // release(). False without error set when it was aborted.
        bool hold(const QString &modelPath, const LocalRunsOn &runsOn, Priority priority, QString *error);
        // The same for a diarization model.
        bool holdForSpeakers(const QString &modelPath, const LocalRunsOn &runsOn, Priority priority, QString *error);
        void release();
        // While held.
        bool streams() const;
        LocalSpeechEngine::Session &session();
        // While held for speakers.
        LocalSpeechEngine::SpeakerSession &speakerSession();

    private:
        friend class LocalSpeechWorker;

        bool holdModel(const QString &modelPath, const LocalRunsOn &runsOn, Priority priority, QString *error);

        LocalSpeechWorker &m_worker;
        const std::function<bool()> m_shouldAbort;
        // Guarded by the worker's mutex, but for the session's calls, which
        // its owner makes only while it holds the model.
        std::shared_ptr<Model> m_model;
        std::unique_ptr<TurnSession> m_session;
        std::unique_ptr<TurnSpeakerSession> m_speakerSession;
        Priority m_priority = Priority::Dictation;
        bool m_held = false;
        // Its place among the calls waiting for a model, 0 for none.
        quint64 m_ticket = 0;
    };

signals:
    // After every load and unload: where the model loaded last runs, empty
    // when none is loaded. Emitted on any thread.
    void runsOnChanged(const QString &description);

private:
    using Models = QList<std::shared_ptr<Model>>;

    // With m_mutex locked.
    bool foregroundHolds() const;
    bool mayRun(const Client &client) const;
    void releaseLocked(Client &client);
    Models takeUnheld(const std::function<bool(const Model &)> &which);

    bool load(Model &model, QString *error);
    // Unloads what takeUnheld() took. False when that was nothing.
    bool unload(Models models);
    void unloadIdle(const std::weak_ptr<Model> &model, quint64 use);
    void announceRunsOn();

    const EngineFactory m_createEngine;
    std::atomic<int> m_attempts = 0;
    std::atomic<int> m_idleUnloadMs;

    // GUI thread.
    QList<QThread *> m_threads;
    // Where idle models unload.
    QThread m_idleThread;
    QObject m_idleContext;

    // Never held during a load, an unload or a call.
    mutable QMutex m_mutex;
    // A turn ended, a model loaded or was let go, or an attempt moved on.
    QWaitCondition m_changed;
    Models m_models;
    QList<Client *> m_clients;
    quint64 m_lastTicket = 0;
};

} // namespace speecher
