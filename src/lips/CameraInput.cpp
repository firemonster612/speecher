#include "lips/CameraInput.h"

#include "lips/FaceTracker.h"
#include "lips/LipCrops.h"
#include "providers/LocalSpeechEngine.h"

#include <QCamera>
#include <QCameraDevice>
#include <QCoreApplication>
#include <QDebug>
#include <QImage>
#include <QMediaCaptureSession>
#include <QMediaDevices>
#include <QPermissions>
#include <QVideoFrame>
#include <QVideoSink>

#include <atomic>
#include <exception>
#include <optional>
#include <tuple>
#include <utility>

namespace speecher {
namespace {

// How long the camera waits, on, for a start() after a warmUp().
constexpr int kWarmMs = 5000;
// A camera that has shown nothing by then isn't going to.
constexpr int kReadinessMs = 8000;
// The end of the last word is often still on the lips as the key comes up.
constexpr int kPostRollMs = 250;
// Pictures waiting for the tracker, a third of a second of them. Past that the
// computer is too slow, and a picture less costs little.
constexpr int kMostWaiting = 10;
// Lips are read at 25 pictures a second. Of a faster camera's, those sooner
// than this after the last would only take the places of later ones.
constexpr int kLeastApartMs = 25;
// A face that is gone this briefly was only hard to see.
constexpr int kFaceGoneMs = 700;

// Enough of a face at arm's length, at the rate lips are read at, and no more
// to convert than that takes.
QCameraFormat bestFormat(const QCameraDevice &device)
{
    QCameraFormat best;
    const auto rank = [](const QCameraFormat &format) {
        const QSize size = format.resolution();
        const bool fast = format.maxFrameRate() >= float(LipNetwork::kFramesPerSecond) - 1;
        const bool sharp = size.height() >= 480;
        // Past these, the nearest to 720 lines.
        return std::tuple(fast, sharp, -std::abs(size.height() - 720), -std::abs(format.maxFrameRate() - 30));
    };
    for (const QCameraFormat &format : device.videoFormats()) {
        if (best.isNull() || rank(format) > rank(best)) {
            best = format;
        }
    }
    return best;
}

} // namespace

// Finds the face in each picture, on a thread of its own.
class LipWatcher final : public QObject {
    Q_OBJECT

public:
    // Any thread: whether it has fallen behind.
    bool busy() const { return m_waiting >= kMostWaiting; }
    void expect() { ++m_waiting; }

    // Its own thread, from here.
    void begin(quint64 capture, const QString &modelPath)
    {
        m_capture = capture;
        // What the last capture left, if it was aborted.
        m_crops.reset();
        m_lastFace.reset();
        m_faceSeen = true;
        if (m_tracker) {
            return;
        }
        try {
            // Loads ggml's backends, which the tracker takes the CPU's of.
            LocalSpeechEngine::devices();
            m_tracker = FaceTracker::load(modelPath.toStdString());
        } catch (const std::exception &failure) {
            emit failed(capture, QStringLiteral("Silent dictation can't start: %1.").arg(QString::fromUtf8(failure.what())));
        }
    }
    void look(const QVideoFrame &frame, qint64 milliseconds)
    {
        --m_waiting;
        if (!m_tracker) {
            return;
        }
        const QImage image = frame.toImage().convertToFormat(QImage::Format_RGB888);
        if (image.isNull()) {
            return;
        }
        const Picture picture{image.constBits(), image.width(), image.height(), int(image.bytesPerLine())};
        try {
            std::optional<std::vector<Point>> points;
            if (m_crops.wantsPoints(milliseconds)) {
                points = m_tracker->track(picture);
                noteFace(!points->empty(), milliseconds);
            }
            m_crops.add(picture, points, milliseconds);
        } catch (const std::exception &failure) {
            m_tracker.reset();
            emit failed(m_capture, QStringLiteral("Silent dictation stopped: %1.").arg(QString::fromUtf8(failure.what())));
        }
    }
    void finish()
    {
        m_crops.finish();
        emit finished(m_capture);
    }

signals:
    void cropped(quint64 capture, const QByteArray &lipFrame, float level);
    void faceSeen(quint64 capture, bool seen);
    void finished(quint64 capture);
    void failed(quint64 capture, const QString &message);

private:
    void noteFace(bool found, qint64 milliseconds)
    {
        if (found || !m_lastFace) {
            m_lastFace = milliseconds;
        }
        const bool seen = milliseconds - *m_lastFace < kFaceGoneMs;
        if (std::exchange(m_faceSeen, seen) != seen) {
            emit faceSeen(m_capture, seen);
        }
    }

    quint64 m_capture = 0;
    std::atomic_int m_waiting = 0;
    std::unique_ptr<FaceTracker> m_tracker;
    bool m_faceSeen = true;
    // When it last saw one, or began to look.
    std::optional<qint64> m_lastFace;
    LipCrops m_crops{[this](const std::vector<uint8_t> &frame) {
        emit cropped(m_capture, QByteArray(reinterpret_cast<const char *>(frame.data()), qsizetype(frame.size())), m_crops.motion());
    }};
};

CameraInput::CameraInput(std::function<QString()> modelPath, QObject *parent)
    : AudioInput(parent)
    , m_modelPath(std::move(modelPath))
    , m_watcher(new LipWatcher)
{
    m_warmth.setSingleShot(true);
    m_warmth.setInterval(kWarmMs);
    connect(&m_warmth, &QTimer::timeout, this, &CameraInput::closeCamera);
    m_readiness.setSingleShot(true);
    m_readiness.setInterval(kReadinessMs);
    connect(&m_readiness, &QTimer::timeout, this, [this] {
        fail(QStringLiteral("The camera didn't start. Another app may be using it. Close that app and try again."));
    });
    m_postRoll.setSingleShot(true);
    m_postRoll.setInterval(kPostRollMs);
    connect(&m_postRoll, &QTimer::timeout, this, [this] {
        closeCamera();
        QMetaObject::invokeMethod(m_watcher, &LipWatcher::finish);
    });
    m_watcher->moveToThread(&m_thread);
    connect(&m_thread, &QThread::finished, m_watcher, &QObject::deleteLater);
    connect(m_watcher, &LipWatcher::cropped, this, &CameraInput::watched);
    connect(m_watcher, &LipWatcher::finished, this, &CameraInput::finished);
    connect(m_watcher, &LipWatcher::faceSeen, this, [this](quint64 capture, bool seen) {
        if (capture == m_captureId && isActive()) {
            emit faceSeenChanged(seen);
        }
    });
    connect(m_watcher, &LipWatcher::failed, this, [this](quint64 capture, const QString &message) {
        if (capture == m_captureId) {
            fail(message);
        }
    });
    m_thread.setObjectName(QStringLiteral("lips"));
    // Ahead of the model's threads, which could starve it on Windows until it
    // skipped pictures and the words came out wrong. Linux ignores it.
    m_thread.start(QThread::HighestPriority);
}

CameraInput::~CameraInput()
{
    closeCamera();
    m_thread.quit();
    m_thread.wait();
}

void CameraInput::requestAccess(QObject *context, std::function<void(bool)> completed)
{
    const QCameraPermission camera;
    if (const Qt::PermissionStatus status = qApp->checkPermission(camera); status != Qt::PermissionStatus::Undetermined) {
        completed(status == Qt::PermissionStatus::Granted);
        return;
    }
    qApp->requestPermission(camera, context, [completed = std::move(completed)](const QPermission &permission) {
        completed(permission.status() == Qt::PermissionStatus::Granted);
    });
}

int CameraInput::bytesPerSecond() const
{
    return kLipFrameBytes * LipNetwork::kFramesPerSecond;
}

void CameraInput::warmUp()
{
    if (m_capture == Capture::Off && !m_camera && openCamera()) {
        m_warmth.start();
    }
}

void CameraInput::start()
{
    if (m_postRoll.isActive()) {
        // A pause taken back before it took: the camera is still on.
        m_postRoll.stop();
        m_capture = Capture::On;
        reportLater([this] { emit started(); });
        return;
    }
    const bool warm = m_capture == Capture::Off && m_camera;
    if (!warm) {
        abort();
    }
    m_warmth.stop();
    m_capture = Capture::Starting;
    ++m_captureId;
    if (!warm && !openCamera()) {
        reportLater([this] { fail(QStringLiteral("No camera was found. Connect one to use Silent dictation.")); });
        return;
    }
    QMetaObject::invokeMethod(m_watcher, [watcher = m_watcher, capture = m_captureId, path = m_modelPath()] {
        watcher->begin(capture, path);
    });
    m_readiness.start();
}

// False without one.
bool CameraInput::openCamera()
{
    const QCameraDevice device = QMediaDevices::defaultVideoInput();
    if (device.isNull()) {
        return false;
    }
    m_session = std::make_unique<QMediaCaptureSession>();
    m_camera = std::make_unique<QCamera>(device);
    m_sink = std::make_unique<QVideoSink>();
    if (const QCameraFormat format = bestFormat(device); !format.isNull()) {
        m_camera->setCameraFormat(format);
        qInfo().noquote() << "camera format" << format.resolution() << format.maxFrameRate();
    }
    m_session->setCamera(m_camera.get());
    m_session->setVideoSink(m_sink.get());
    connect(m_sink.get(), &QVideoSink::videoFrameChanged, this, &CameraInput::frameArrived);
    // Later, as the camera is still being called.
    connect(m_camera.get(), &QCamera::errorOccurred, this, [this](QCamera::Error, const QString &message) {
        qWarning().noquote() << "camera failed message=" + message;
        if (m_capture == Capture::Off) {
            // start() tries once more, and says why if that fails too.
            closeCamera();
            return;
        }
        fail(QStringLiteral("The camera can't be used. Another app may be using it, or privacy settings may block it."));
    }, Qt::QueuedConnection);
    m_camera->start();
    return true;
}

void CameraInput::frameArrived(const QVideoFrame &frame)
{
    if (m_capture == Capture::Off || !frame.isValid()) {
        return;
    }
    if (m_capture == Capture::Starting) {
        m_readiness.stop();
        m_capture = Capture::On;
        m_clock.start();
        emit started();
        // A handler may have ended it.
        if (m_capture != Capture::On) {
            return;
        }
    }
    // By the camera's clock where it says, as pictures arrive in bunches while
    // the app is busy.
    const qint64 at = frame.startTime() >= 0 ? frame.startTime() / 1000 : m_clock.elapsed();
    if (m_pictures > 0 && at - m_lastAt < kLeastApartMs) {
        return;
    }
    m_lastAt = at;
    ++m_pictures;
    if (m_watcher->busy()) {
        ++m_skipped;
        return;
    }
    m_watcher->expect();
    QMetaObject::invokeMethod(m_watcher, [watcher = m_watcher, frame, at] { watcher->look(frame, at); });
}

void CameraInput::watched(quint64 capture, const QByteArray &lipFrame, float level)
{
    if (capture != m_captureId || m_capture == Capture::Off) {
        return;
    }
    emit audioChunk(lipFrame);
    if (capture == m_captureId && m_capture == Capture::On) {
        emit levelChanged(level);
    }
}

void CameraInput::stop()
{
    if (m_capture == Capture::Starting) {
        abort();
        reportLater([this] { emit stopped(); });
    } else if (m_capture == Capture::On) {
        m_capture = Capture::Stopping;
        m_postRoll.start();
    }
}

void CameraInput::finished(quint64 capture)
{
    if (capture == m_captureId && m_capture == Capture::Stopping) {
        m_capture = Capture::Off;
        emit stopped();
    }
}

void CameraInput::abort()
{
    dropReports();
    ++m_captureId;
    m_capture = Capture::Off;
    closeCamera();
}

void CameraInput::fail(const QString &message)
{
    if (m_capture == Capture::Off) {
        return;
    }
    // The words up to here can still be read.
    if (m_capture == Capture::Stopping) {
        closeCamera();
        QMetaObject::invokeMethod(m_watcher, &LipWatcher::finish);
        return;
    }
    abort();
    emit failed(message);
}

void CameraInput::closeCamera()
{
    m_warmth.stop();
    m_readiness.stop();
    m_postRoll.stop();
    if (m_camera) {
        if (m_pictures > 0) {
            qInfo() << "camera pictures=" << m_pictures << "skipped=" << m_skipped;
        }
        m_pictures = 0;
        m_skipped = 0;
        m_camera->disconnect(this);
        m_sink->disconnect(this);
        m_camera->stop();
    }
    m_session.reset();
    m_camera.reset();
    m_sink.reset();
}

} // namespace speecher

#include "CameraInput.moc"
