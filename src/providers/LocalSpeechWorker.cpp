#include "providers/LocalSpeechWorker.h"

#include <QTimer>

#include <algorithm>
#include <utility>

namespace speecher {

struct LocalSpeechWorker::Model {
    enum class State { Loading, Loaded, Failed };

    QString path;
    LocalRunsOn runsOn;
    std::unique_ptr<LocalSpeechEngine> engine;
    State state = State::Loading;
    // Why it failed to load.
    QString error;
    int holders = 0;
    // A call runs on it.
    bool busy = false;
    // Counts holds and releases, so an idle timer knows whether the model
    // was used since.
    quint64 use = 0;
};

// The right to one call on the client's model, waited for on construction.
class LocalSpeechWorker::Turn {
public:
    explicit Turn(Client &client)
        : m_client(client)
    {
        LocalSpeechWorker &worker = client.m_worker;
        const QMutexLocker lock(&worker.m_mutex);
        client.m_ticket = ++worker.m_lastTicket;
        while (!client.m_shouldAbort() && !worker.mayRun(client)) {
            worker.m_changed.wait(&worker.m_mutex);
        }
        client.m_ticket = 0;
        m_taken = !client.m_shouldAbort();
        if (m_taken) {
            client.m_model->busy = true;
        } else {
            worker.m_changed.wakeAll();
        }
    }
    ~Turn()
    {
        if (m_taken) {
            const QMutexLocker lock(&m_client.m_worker.m_mutex);
            m_client.m_model->busy = false;
            m_client.m_worker.m_changed.wakeAll();
        }
    }
    Turn(const Turn &) = delete;
    Turn &operator=(const Turn &) = delete;

    // False when the client's owner moved on while it waited.
    explicit operator bool() const { return m_taken; }

private:
    Client &m_client;
    bool m_taken = false;
};

// A client's session, each call of which waits for its turn. A call given up
// while it waits answers as one aborted while it runs.
class LocalSpeechWorker::TurnSession final : public LocalSpeechEngine::Session {
public:
    TurnSession(Client &client, std::unique_ptr<LocalSpeechEngine::Session> session)
        : m_client(client)
        , m_session(std::move(session))
    {
    }

    std::optional<QString> transcribe(const QByteArray &pcm16, const QString &spokenLanguage, QString *error) override
    {
        const Turn turn(m_client);
        return turn ? m_session->transcribe(pcm16, spokenLanguage, error) : std::nullopt;
    }
    std::optional<QString> transcribeTimed(const QByteArray &pcm16, const QString &spokenLanguage,
                                           TranscriptTiming timing,
                                           QList<TranscriptSegment> *segments, QString *error) override
    {
        const Turn turn(m_client);
        return turn ? m_session->transcribeTimed(pcm16, spokenLanguage, timing, segments, error) : std::nullopt;
    }
    bool beginStream(const QString &spokenLanguage, QString *error) override
    {
        const Turn turn(m_client);
        return turn && m_session->beginStream(spokenLanguage, error);
    }
    bool feed(const QByteArray &pcm16, LocalSpeechEngine::StreamText *text, QString *error) override
    {
        const Turn turn(m_client);
        return turn && m_session->feed(pcm16, text, error);
    }
    std::optional<QString> finalize(QString *error) override
    {
        const Turn turn(m_client);
        return turn ? m_session->finalize(error) : std::nullopt;
    }

private:
    Client &m_client;
    std::unique_ptr<LocalSpeechEngine::Session> m_session;
};

class LocalSpeechWorker::TurnSpeakerSession final : public LocalSpeechEngine::SpeakerSession {
public:
    TurnSpeakerSession(Client &client, std::unique_ptr<LocalSpeechEngine::SpeakerSession> session)
        : m_client(client)
        , m_session(std::move(session))
    {
    }

    bool begin(bool live, QString *error) override
    {
        const Turn turn(m_client);
        return turn && m_session->begin(live, error);
    }
    bool feed(const QByteArray &pcm16, LocalSpeechEngine::Speakers *speakers, QString *error) override
    {
        const Turn turn(m_client);
        return turn && m_session->feed(pcm16, speakers, error);
    }
    bool finish(LocalSpeechEngine::Speakers *speakers, QString *error) override
    {
        const Turn turn(m_client);
        return turn && m_session->finish(speakers, error);
    }

private:
    Client &m_client;
    std::unique_ptr<LocalSpeechEngine::SpeakerSession> m_session;
};

LocalSpeechWorker::LocalSpeechWorker(EngineFactory createEngine, QObject *parent)
    : QObject(parent)
    , m_createEngine(std::move(createEngine))
    // Until an attempt brings the person's setting.
    , m_idleUnloadMs(idleUnloadMs(LocalSpeechSettings().idleUnloadMinutes))
{
    m_idleThread.setObjectName(QStringLiteral("LocalSpeechIdle"));
    m_idleContext.moveToThread(&m_idleThread);
    m_idleThread.start();
}

LocalSpeechWorker::~LocalSpeechWorker()
{
    for (QThread *thread : std::as_const(m_threads)) {
        thread->quit();
    }
    for (QThread *thread : std::as_const(m_threads)) {
        thread->wait();
        delete thread;
    }
    m_idleThread.quit();
    m_idleThread.wait();
    // Sessions go before their models.
    Q_ASSERT(m_clients.isEmpty());
}

void LocalSpeechWorker::adopt(QObject *object)
{
    auto *thread = new QThread;
    thread->setObjectName(QStringLiteral("LocalSpeech"));
    m_threads.append(thread);
    object->moveToThread(thread);
    connect(object, &QObject::destroyed, thread, &QThread::quit, Qt::DirectConnection);
    connect(thread, &QThread::finished, this, [this, thread] {
        m_threads.removeOne(thread);
        thread->wait();
        delete thread;
    });
    thread->start();
}

void LocalSpeechWorker::attemptStarted(int idleUnloadMinutes)
{
    m_idleUnloadMs = idleUnloadMs(idleUnloadMinutes);
    ++m_attempts;
    // A Speed Test stops for it.
    recheckAborts();
}

void LocalSpeechWorker::attemptEnded()
{
    --m_attempts;
}

bool LocalSpeechWorker::attemptRunning() const
{
    return m_attempts.load() > 0;
}

void LocalSpeechWorker::recheckAborts()
{
    const QMutexLocker lock(&m_mutex);
    m_changed.wakeAll();
}

bool LocalSpeechWorker::foregroundHolds() const
{
    return std::any_of(m_clients.cbegin(), m_clients.cend(), [](const Client *client) {
        return client->m_held && client->m_priority != Priority::Background;
    });
}

bool LocalSpeechWorker::mayRun(const Client &client) const
{
    if (client.m_model->busy || (client.m_priority == Priority::Background && foregroundHolds())) {
        return false;
    }
    return std::none_of(m_clients.cbegin(), m_clients.cend(), [&client](const Client *other) {
        return other->m_ticket != 0 && other->m_model == client.m_model
            && std::pair(other->m_priority, other->m_ticket) < std::pair(client.m_priority, client.m_ticket);
    });
}

void LocalSpeechWorker::releaseLocked(Client &client)
{
    if (!std::exchange(client.m_held, false)) {
        return;
    }
    Model &model = *client.m_model;
    const quint64 use = ++model.use;
    const int idleMs = m_idleUnloadMs;
    if (--model.holders == 0 && idleMs > 0) {
        QTimer::singleShot(idleMs, &m_idleContext,
                           [this, idle = std::weak_ptr(client.m_model), use] { unloadIdle(idle, use); });
    }
    m_changed.wakeAll();
}

// The models nobody holds, of those which() picks, with the sessions left on
// them closed.
LocalSpeechWorker::Models LocalSpeechWorker::takeUnheld(const std::function<bool(const Model &)> &which)
{
    Models taken;
    for (const std::shared_ptr<Model> &model : std::as_const(m_models)) {
        if (model->holders == 0 && which(*model)) {
            taken.append(model);
        }
    }
    for (Client *client : std::as_const(m_clients)) {
        if (taken.contains(client->m_model)) {
            client->m_session.reset();
            client->m_speakerSession.reset();
            client->m_model.reset();
        }
    }
    m_models.removeIf([&taken](const std::shared_ptr<Model> &model) { return taken.contains(model); });
    return taken;
}

bool LocalSpeechWorker::unload(Models models)
{
    if (models.isEmpty()) {
        return false;
    }
    models.clear();
    announceRunsOn();
    return true;
}

void LocalSpeechWorker::unloadIdle(const std::weak_ptr<Model> &model, quint64 use)
{
    Models idle;
    {
        const QMutexLocker lock(&m_mutex);
        idle = takeUnheld([idle = model.lock(), use](const Model &loaded) {
            return idle.get() == &loaded && loaded.use == use;
        });
    }
    unload(std::move(idle));
}

void LocalSpeechWorker::announceRunsOn()
{
    QString description;
    {
        const QMutexLocker lock(&m_mutex);
        const auto last = std::find_if(m_models.crbegin(), m_models.crend(), [](const std::shared_ptr<Model> &model) {
            return model->state == Model::State::Loaded;
        });
        if (last != m_models.crend()) {
            description = (*last)->engine->runsOnDescription();
        }
    }
    emit runsOnChanged(description);
}

// Loads the model beside those already loaded. The ones nobody holds make
// room for it when memory runs out.
bool LocalSpeechWorker::load(Model &model, QString *error)
{
    const auto othersLoaded = [this] {
        const QMutexLocker lock(&m_mutex);
        return m_models.size() > 1;
    };
    // The system hands out more memory than it has and then stalls or kills,
    // so a model that joins others is measured first.
    const auto tryLoad = [&] {
        return othersLoaded() && !model.engine->hasRoomFor(model.path, model.runsOn)
            ? LocalSpeechEngine::LoadResult::OutOfMemory
            : model.engine->load(model.path, model.runsOn, error);
    };
    LocalSpeechEngine::LoadResult result = tryLoad();
    if (result == LocalSpeechEngine::LoadResult::OutOfMemory) {
        Models unheld;
        {
            const QMutexLocker lock(&m_mutex);
            unheld = takeUnheld([](const Model &) { return true; });
        }
        if (unload(std::move(unheld))) {
            result = tryLoad();
        }
        if (result == LocalSpeechEngine::LoadResult::OutOfMemory && othersLoaded()) {
            *error = QStringLiteral("This computer doesn't have enough free memory to run a second model beside the "
                                    "one in use. Close other programs, or choose the same model for both or a "
                                    "smaller one.");
        }
    }
    return result == LocalSpeechEngine::LoadResult::Loaded;
}

LocalSpeechWorker::Client::Client(LocalSpeechWorker &worker, std::function<bool()> shouldAbort)
    : m_worker(worker)
    , m_shouldAbort(std::move(shouldAbort))
{
    const QMutexLocker lock(&m_worker.m_mutex);
    m_worker.m_clients.append(this);
}

LocalSpeechWorker::Client::~Client()
{
    const QMutexLocker lock(&m_worker.m_mutex);
    m_session.reset();
    m_speakerSession.reset();
    m_worker.releaseLocked(*this);
    m_worker.m_clients.removeOne(this);
}

bool LocalSpeechWorker::Client::hold(const QString &modelPath, const LocalRunsOn &runsOn, Priority priority,
                                     QString *error)
{
    if (!holdModel(modelPath, runsOn, priority, error)) {
        return false;
    }
    if (!m_session) {
        // The hold keeps the model, so its sessions open without the mutex.
        std::unique_ptr<LocalSpeechEngine::Session> session = m_model->engine->openSession(m_shouldAbort, error);
        if (!session) {
            release();
            return false;
        }
        m_session = std::make_unique<TurnSession>(*this, std::move(session));
    }
    return true;
}

bool LocalSpeechWorker::Client::holdForSpeakers(const QString &modelPath, const LocalRunsOn &runsOn,
                                                Priority priority, QString *error)
{
    if (!holdModel(modelPath, runsOn, priority, error)) {
        return false;
    }
    if (!m_speakerSession) {
        std::unique_ptr<LocalSpeechEngine::SpeakerSession> session =
            m_model->engine->openSpeakerSession(m_shouldAbort, error);
        if (!session) {
            release();
            return false;
        }
        m_speakerSession = std::make_unique<TurnSpeakerSession>(*this, std::move(session));
    }
    return true;
}

bool LocalSpeechWorker::Client::holdModel(const QString &modelPath, const LocalRunsOn &runsOn, Priority priority,
                                          QString *error)
{
    QMutexLocker lock(&m_worker.m_mutex);
    m_worker.releaseLocked(*this);
    m_priority = priority;
    while (priority == Priority::Background && m_worker.foregroundHolds()) {
        if (m_shouldAbort()) {
            return false;
        }
        m_worker.m_changed.wait(&m_worker.m_mutex);
    }

    const auto wanted = [&](const std::shared_ptr<Model> &model) {
        return model && model->path == modelPath && model->runsOn == runsOn;
    };
    if (m_model && !wanted(m_model)) {
        // The model a user moves on from goes at once unless someone else
        // has a session on it, so trying models one by one doesn't gather
        // them all in memory.
        m_session.reset();
        m_speakerSession.reset();
        const std::shared_ptr<Model> before = std::exchange(m_model, nullptr);
        const bool shared = std::any_of(m_worker.m_clients.cbegin(), m_worker.m_clients.cend(),
                                        [&before](const Client *client) { return client->m_model == before; });
        Models left = m_worker.takeUnheld([&](const Model &model) { return !shared && &model == before.get(); });
        lock.unlock();
        m_worker.unload(std::move(left));
        lock.relock();
    }
    const auto loaded = std::find_if(m_worker.m_models.cbegin(), m_worker.m_models.cend(), wanted);
    const bool loads = loaded == m_worker.m_models.cend();
    if (loads) {
        m_model = std::make_shared<Model>();
        m_model->path = modelPath;
        m_model->runsOn = runsOn;
        m_worker.m_models.append(m_model);
    } else {
        m_model = *loaded;
    }
    ++m_model->holders;
    ++m_model->use;
    m_held = true;

    if (loads) {
        lock.unlock();
        m_model->engine = m_worker.m_createEngine(modelPath);
        const bool ok = m_worker.load(*m_model, error);
        lock.relock();
        m_model->state = ok ? Model::State::Loaded : Model::State::Failed;
        if (!ok) {
            m_model->error = *error;
            m_worker.m_models.removeOne(m_model);
        }
        m_worker.m_changed.wakeAll();
        lock.unlock();
        m_worker.announceRunsOn();
        lock.relock();
    }
    while (m_model->state == Model::State::Loading) {
        m_worker.m_changed.wait(&m_worker.m_mutex);
    }
    if (m_model->state == Model::State::Failed) {
        *error = m_model->error;
        m_worker.releaseLocked(*this);
        m_model.reset();
        return false;
    }
    return true;
}

void LocalSpeechWorker::Client::release()
{
    const QMutexLocker lock(&m_worker.m_mutex);
    m_worker.releaseLocked(*this);
}

bool LocalSpeechWorker::Client::streams() const
{
    return m_model->engine->streams();
}

LocalSpeechEngine::Session &LocalSpeechWorker::Client::session()
{
    return *m_session;
}

LocalSpeechEngine::SpeakerSession &LocalSpeechWorker::Client::speakerSession()
{
    return *m_speakerSession;
}

} // namespace speecher
