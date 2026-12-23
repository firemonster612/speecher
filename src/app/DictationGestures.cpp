#include "app/DictationGestures.h"

namespace speecher {

DictationGestures::DictationGestures(const SettingsStore &settings, const std::function<bool()> &sessionActive, QObject *parent)
    : QObject(parent)
    , m_spoken(new ShortcutGesture(settings, sessionActive, this))
    , m_silent(new ShortcutGesture(settings, sessionActive, this))
{
    for (const ShortcutGesture *gesture : {m_spoken, m_silent}) {
        const RunOverrides overrides{.silent = gesture == m_silent};
        connect(gesture, &ShortcutGesture::toggleRequested, this, [this, overrides] { emit toggleRequested(overrides); });
        connect(gesture, &ShortcutGesture::startRequested, this, [this, overrides] { emit startRequested(overrides); });
        connect(gesture, &ShortcutGesture::stopRequested, this, &DictationGestures::stopRequested);
    }
}

ShortcutGesture *DictationGestures::gestureOf(GlobalShortcutRole role) const
{
    return role == GlobalShortcutRole::Dictation ? m_spoken : role == GlobalShortcutRole::Silent ? m_silent : nullptr;
}

void DictationGestures::press(GlobalShortcutRole role)
{
    if (ShortcutGesture *gesture = gestureOf(role)) {
        gesture->press();
    }
}

void DictationGestures::release(GlobalShortcutRole role, qint64 heldMs)
{
    if (ShortcutGesture *gesture = gestureOf(role)) {
        gesture->release(heldMs);
    }
}

void DictationGestures::forget(GlobalShortcutRole role)
{
    if (ShortcutGesture *gesture = gestureOf(role)) {
        gesture->forget();
    }
}

void DictationGestures::dropDeferredStart()
{
    m_spoken->dropDeferredStart();
    m_silent->dropDeferredStart();
}

void DictationGestures::forgetStartedSession()
{
    m_spoken->forgetStartedSession();
    m_silent->forgetStartedSession();
}

} // namespace speecher
