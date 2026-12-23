#pragma once

#include "app/ShortcutGesture.h"
#include "core/ShortcutBinding.h"
#include "dictation/RunOverrides.h"

namespace speecher {

// The gestures of the two shortcuts that dictate, the Global Shortcut and the
// Silent Dictation Shortcut, each with keys and a history of its own.
class DictationGestures : public QObject {
    Q_OBJECT

public:
    // As ShortcutGesture's.
    DictationGestures(const SettingsStore &settings, const std::function<bool()> &sessionActive, QObject *parent);

    // role is one of the two; any other is ignored.
    void press(GlobalShortcutRole role);
    void release(GlobalShortcutRole role, qint64 heldMs);
    void forget(GlobalShortcutRole role);
    void dropDeferredStart();
    void forgetStartedSession();

signals:
    void toggleRequested(const speecher::RunOverrides &overrides);
    void startRequested(const speecher::RunOverrides &overrides);
    void stopRequested();

private:
    ShortcutGesture *gestureOf(GlobalShortcutRole role) const;

    ShortcutGesture *m_spoken;
    ShortcutGesture *m_silent;
};

} // namespace speecher
