#include "dictation/SessionTarget.h"

namespace speecher {

int SessionTarget::s_popupPaintFallbackMs = 50;

SessionTarget::SessionTarget(TargetProvider *targets, QObject *parent)
    : QObject(parent)
    , m_targets(targets)
{
    m_popupWait.setSingleShot(true);
    m_popupWait.setTimerType(Qt::PreciseTimer);
    connect(&m_popupWait, &QTimer::timeout, this, &SessionTarget::look);
}

void SessionTarget::setPopupPaintFallbackMs(int ms)
{
    s_popupPaintFallbackMs = ms;
}

void SessionTarget::find(const std::optional<Target> &known)
{
    const quint64 generation = ++m_generation;
    m_known = known;
    // Started before the popup is asked for, which may say at once that it
    // painted, and again after, so that asking takes none of the wait.
    m_popupWait.start(s_popupPaintFallbackMs);
    emit popupShowRequested(generation);
    if (m_popupWait.isActive()) {
        m_popupWait.start(s_popupPaintFallbackMs);
    }
}

void SessionTarget::popupPresented(quint64 generation)
{
    if (generation == m_generation && m_popupWait.isActive()) {
        look();
    }
}

void SessionTarget::look()
{
    m_popupWait.stop();
    if (m_known || !m_targets) {
        emit found(m_known.value_or(Target{}));
        return;
    }
    // The answer can come later, from the compositor.
    m_targets->capture(this, [this, generation = m_generation](const Target &target) {
        if (generation == m_generation) {
            emit found(target);
        }
    });
}

void SessionTarget::cancel()
{
    ++m_generation;
    m_popupWait.stop();
}

// Without a way to read the Target, the selection is taken as it was.
void SessionTarget::checkSelectionUnchanged(const Target &target, std::function<bool()> current,
                                            std::function<void(bool)> done)
{
    if (!m_targets) {
        done(true);
        return;
    }
    // Checked first: capturing again replaces the control the provider tracks
    // with whichever is focused now, which a session moved on must not.
    m_targets->focusMatch(target, this, [this, target, current, done](TargetProvider::FocusMatch focus) {
        if (focus != TargetProvider::FocusMatch::Same || !current()) {
            done(false);
            return;
        }
        m_targets->capture(this, [target, done](const Target &now) {
            done(now.selectedText == target.selectedText && now.selectionStart == target.selectionStart
                 && now.selectionEnd == target.selectionEnd);
        });
    });
}

} // namespace speecher
