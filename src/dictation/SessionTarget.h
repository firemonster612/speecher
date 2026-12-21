#pragma once

#include "dictation/DictationPorts.h"

#include <QObject>
#include <QTimer>

#include <functional>
#include <optional>

namespace speecher {

// A Dictation Session's Target: looked for as the session starts, once the
// popup has painted so that it shows at once, and looked at again before an
// edit replaces the selection it was made from.
class SessionTarget : public QObject {
    Q_OBJECT

public:
    // Without targets every session's Target is unknown.
    SessionTarget(TargetProvider *targets, QObject *parent);

    // How long to wait for the popup to paint before going on without it.
    static void setPopupPaintFallbackMs(int ms);

    // Asks for the popup, then finds the Target, or takes known. found()
    // follows, at once or later, unless cancel() comes first.
    void find(const std::optional<Target> &known);
    // The popup of that popupShowRequested() has painted.
    void popupPresented(quint64 generation);
    void cancel();

    // done hears whether target's selection is still the focused one, as it
    // was; false once current says nobody waits for it.
    void checkSelectionUnchanged(const Target &target, std::function<bool()> current,
                                 std::function<void(bool)> done);

signals:
    void popupShowRequested(quint64 generation);
    void found(const speecher::Target &target);

private:
    void look();

    static int s_popupPaintFallbackMs;

    TargetProvider *m_targets;
    // Moves on as another is looked for or none is.
    quint64 m_generation = 0;
    std::optional<Target> m_known;
    // Runs only while the popup has yet to paint.
    QTimer m_popupWait;
};

} // namespace speecher
