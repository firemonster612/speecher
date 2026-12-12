// Keeps post-paste frames only while focus checks still show the pasted-into window.
#include "app/FocusedFrames.h"

#include "dictation/DictationPorts.h"

#include <utility>

namespace speecher {

FocusedFrames::FocusedFrames(TargetProvider &targets, QObject *parent)
    : QObject(parent), m_targets(targets)
{
}

void FocusedFrames::start(const Target &target, bool monitor)
{
    stop();
    m_target = target;
    m_monitor = monitor;
    if (!monitor) {
        m_streaming = true;
        emit streamWanted();
        return;
    }
    const quint64 generation = m_generation;
    m_targets.guardObservation(target, this, [this, generation](QRect bounds) {
        if (generation != m_generation) return;
        if (!m_frames.confirmWindow(bounds)) {
            emit lost();
            return;
        }
        m_armed = true;
        check();
    }, [this, generation] {
        if (generation == m_generation) emit lost();
    });
}

void FocusedFrames::add(const QImage &frame, const QRect &source)
{
    if (!m_streaming) return;
    m_pending = frame;
    m_pendingSource = source;
    check();
}

void FocusedFrames::check()
{
    if (m_checking || (!m_streaming && !m_armed)) return;
    m_checking = true;
    const QImage frame = std::exchange(m_pending, {});
    m_targets.observationFocus(m_target, this, [this, generation = m_generation, frame,
                                                source = m_pendingSource](bool same, QRect bounds) {
        if (generation != m_generation) return;
        m_checking = false;
        if (!same || (m_monitor && !m_frames.confirmWindow(bounds))) {
            emit lost();
            return;
        }
        if (!m_streaming) {
            m_streaming = true;
            emit streamWanted();
        }
        if (m_monitor) m_frames.sampleMonitor(frame, source);
        else m_frames.sample(frame);
        if (!m_pending.isNull()) check();
    });
}

QList<QByteArray> FocusedFrames::stop()
{
    ++m_generation;
    if (m_monitor) m_targets.stopObservationGuard();
    m_monitor = m_armed = m_streaming = m_checking = false;
    m_pending = {};
    m_target = {};
    return m_frames.take();
}

} // namespace speecher
