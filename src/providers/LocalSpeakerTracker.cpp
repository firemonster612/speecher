#include "providers/LocalSpeakerTracker.h"

#include "providers/LocalSpeechWorker.h"
#include "providers/SpeechAudio.h"

#include <QMutex>

#include <atomic>
#include <utility>

namespace speecher {
namespace {

// The most audio one call takes, so a background pass gives way in between and
// a call that fell behind can be stopped.
constexpr qsizetype kLongestCallBytes = qsizetype(30) * kSpeechBytesPerSecond;

} // namespace

// The tracker's audio and session, on a thread the worker gives them.
class LocalSpeakerTrackerWork final : public QObject {
    Q_OBJECT

public:
    LocalSpeakerTrackerWork(LocalSpeechWorker &worker, const QString &modelPath, const LocalRunsOn &runsOn,
                            LocalSpeakerTracker::Mode mode)
        : m_worker(worker)
        , m_modelPath(modelPath)
        , m_runsOn(runsOn)
        , m_live(mode == LocalSpeakerTracker::Mode::Live)
        , m_client(worker, [this] { return m_stopped.load(); })
    {
    }

    // Any thread.
    void stop()
    {
        m_stopped = true;
        m_worker.recheckAborts();
    }
    // Audio that piles up while the model is busy goes in together.
    void queueAudio(const QByteArray &pcm)
    {
        const QMutexLocker lock(&m_pendingMutex);
        m_pending.append(pcm);
        if (!std::exchange(m_takeQueued, true)) {
            QMetaObject::invokeMethod(this, [this] { takePending(); }, Qt::QueuedConnection);
        }
    }

    // Its own thread.
    void begin()
    {
        const LocalSpeechWorker::Priority priority =
            m_live ? LocalSpeechWorker::Priority::Recording : LocalSpeechWorker::Priority::Background;
        QString error;
        m_running = m_client.holdForSpeakers(m_modelPath, m_runsOn, priority, &error)
            && m_client.speakerSession().begin(m_live, &error);
        if (!m_running) {
            fail(error);
        }
    }
    void finish()
    {
        takePending();
        if (!m_running) {
            return;
        }
        LocalSpeechEngine::Speakers speakers;
        QString error;
        if (!m_client.speakerSession().finish(&speakers, &error)) {
            fail(error);
            return;
        }
        m_running = false;
        m_client.release();
        emit turnsChanged(speakers.turns, speakers.settledMs);
        emit finished();
    }

signals:
    void turnsChanged(const QList<speecher::SpeakerTurn> &turns, qint64 settledMs);
    void finished();
    void failed(const QString &message);

private:
    void takePending()
    {
        QByteArray pcm;
        {
            const QMutexLocker lock(&m_pendingMutex);
            m_takeQueued = false;
            pcm.swap(m_pending);
        }
        for (qsizetype at = 0; at < pcm.size() && m_running; at += kLongestCallBytes) {
            LocalSpeechEngine::Speakers speakers;
            QString error;
            if (!m_client.speakerSession().feed(pcm.mid(at, kLongestCallBytes), &speakers, &error)) {
                fail(error);
                return;
            }
            // Most audio only fills the model's next chunk and settles nothing.
            if (speakers.settledMs > m_settledMs) {
                m_settledMs = speakers.settledMs;
                emit turnsChanged(speakers.turns, speakers.settledMs);
            }
        }
    }
    void fail(const QString &error)
    {
        m_running = false;
        m_client.release();
        // Without an error it was stopped, and no one listens.
        if (!error.isEmpty()) {
            emit failed(error);
        }
    }

    LocalSpeechWorker &m_worker;
    const QString m_modelPath;
    const LocalRunsOn m_runsOn;
    const bool m_live;
    std::atomic_bool m_stopped = false;
    QMutex m_pendingMutex;
    QByteArray m_pending;
    bool m_takeQueued = false;

    // Everything below belongs to its own thread.
    LocalSpeechWorker::Client m_client;
    bool m_running = false;
    qint64 m_settledMs = 0;
};

LocalSpeakerTracker::LocalSpeakerTracker(std::shared_ptr<LocalSpeechWorker> worker, const QString &modelPath,
                                         const LocalRunsOn &runsOn, Mode mode, QObject *parent)
    : SpeakerTracker(parent)
    , m_worker(std::move(worker))
    , m_work(new LocalSpeakerTrackerWork(*m_worker, modelPath, runsOn, mode))
{
    connect(m_work, &LocalSpeakerTrackerWork::turnsChanged, this, &LocalSpeakerTracker::turnsChanged);
    connect(m_work, &LocalSpeakerTrackerWork::finished, this, &LocalSpeakerTracker::finished);
    connect(m_work, &LocalSpeakerTrackerWork::failed, this, &LocalSpeakerTracker::failed);
    m_worker->adopt(m_work);
    QMetaObject::invokeMethod(m_work, [work = m_work] { work->begin(); }, Qt::QueuedConnection);
}

LocalSpeakerTracker::~LocalSpeakerTracker()
{
    m_work->stop();
    m_work->deleteLater();
}

void LocalSpeakerTracker::sendAudio(const QByteArray &pcm)
{
    m_work->queueAudio(pcm);
}

void LocalSpeakerTracker::finishInput()
{
    QMetaObject::invokeMethod(m_work, [work = m_work] { work->finish(); }, Qt::QueuedConnection);
}

} // namespace speecher

#include "LocalSpeakerTracker.moc"
