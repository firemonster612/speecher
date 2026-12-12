// Keeps post-paste frames only while focus checks still show the pasted-into window.
#pragma once

#include <QImage>
#include <QObject>
#include <QRect>

#include "app/LearningFrames.h"
#include "core/Target.h"

namespace speecher {

class TargetProvider;

class FocusedFrames final : public QObject {
    Q_OBJECT

public:
    explicit FocusedFrames(TargetProvider &targets, QObject *parent = nullptr);
    // A window share streams at once. A monitor share streams only after the
    // provider's window guard has armed and a focus check has then passed.
    void start(const Target &target, bool monitor);
    // source is the shared monitor's rectangle in compositor coordinates.
    void add(const QImage &frame, const QRect &source);
    // Checks focus without a new frame; a monitor share also rechecks bounds.
    void check();
    // Ends the watch and returns the frames that passed their own check. The
    // pending frame and any check still in flight are dropped.
    QList<QByteArray> stop();

signals:
    void streamWanted();
    // The window lost focus, moved or resized, or could not be guarded.
    void lost();

private:
    TargetProvider &m_targets;
    Target m_target;
    bool m_monitor = false;
    bool m_armed = false;
    bool m_streaming = false;
    bool m_checking = false;
    quint64 m_generation = 0;
    QImage m_pending;
    QRect m_pendingSource;
    LearningFrames m_frames;
};

} // namespace speecher
