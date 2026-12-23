#pragma once

#include "dictation/DictationPorts.h"

#include <QElapsedTimer>
#include <QThread>
#include <QTimer>

#include <functional>
#include <memory>

class QCamera;
class QMediaCaptureSession;
class QVideoFrame;
class QVideoSink;

namespace speecher {

class LipWatcher;

// What a Silent Dictation has for a microphone: the camera, whose audio is a
// LipCrops frame a chunk and whose level is how much the mouth moves. Only
// crops of the mouth and face leave it, never a whole picture. The camera is on
// from warmUp() or start() until stop().
class CameraInput final : public AudioInput {
    Q_OBJECT

public:
    // modelPath answers with the lip-reading model's file, which has the face
    // tracker's networks; empty while it isn't downloaded.
    explicit CameraInput(std::function<QString()> modelPath, QObject *parent = nullptr);
    ~CameraInput() override;

    // Asks the system for the camera, where it wants to be asked.
    static void requestAccess(QObject *context, std::function<void(bool)> completed);

    // Turns the camera on, which takes about a second, for a start() that
    // follows. Off again by itself when none does.
    void warmUp() override;
    void start() override;
    void stop() override;
    void abort() override;
    bool isActive() const override { return m_capture != Capture::Off; }
    int bytesPerSecond() const override;
    // Whether pictures arrive, which takes about a second from start().
    bool seeing() const { return m_capture == Capture::On; }

signals:
    // Whether the camera sees a face, which a capture begins by assuming, each
    // time that changes.
    void faceSeenChanged(bool seen);

private:
    enum class Capture { Off, Starting, On, Stopping };

    bool openCamera();
    void closeCamera();
    void frameArrived(const QVideoFrame &frame);
    void fail(const QString &message);
    void watched(quint64 capture, const QByteArray &lipFrame, float level);
    void finished(quint64 capture);

    std::function<QString()> m_modelPath;
    std::unique_ptr<QMediaCaptureSession> m_session;
    std::unique_ptr<QCamera> m_camera;
    std::unique_ptr<QVideoSink> m_sink;
    Capture m_capture = Capture::Off;
    // Moves on with each capture, so what a thread still sends of an earlier
    // one counts for nothing.
    quint64 m_captureId = 0;
    QTimer m_warmth;
    QTimer m_readiness;
    QTimer m_postRoll;
    // Since the capture's first picture.
    QElapsedTimer m_clock;
    // When the last picture taken was, in milliseconds.
    qint64 m_lastAt = 0;
    // Of this capture, and how many of them the watcher was too far behind for.
    int m_pictures = 0;
    int m_skipped = 0;
    QThread m_thread;
    LipWatcher *m_watcher;
};

} // namespace speecher
