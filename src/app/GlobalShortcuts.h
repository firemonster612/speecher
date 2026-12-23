#pragma once

#include "core/ShortcutBinding.h"
#include "dictation/DictationTypes.h"
#include "dictation/SelectionEditPresentation.h"
#include "platform/GlobalShortcutBinder.h"

#include <QList>
#include <QObject>

namespace speecher {

class PlatformComposition;
class SessionKeyGrab;
class SettingsStore;

// Every Global Shortcut, each on its binder, and the keys a Dictation Session
// takes from the desktop for its length: no two shortcuts share a binding,
// the Cancel and Pause Shortcuts hold their keys only while their action
// applies, and a shortcut recorder has every key let go.
class GlobalShortcuts : public QObject {
    Q_OBJECT

public:
    GlobalShortcuts(const PlatformComposition &platform, SettingsStore *settings, QObject *parent);

    GlobalShortcutBinder *binder(GlobalShortcutRole role = GlobalShortcutRole::Dictation) const;
    // One a role, for a delivery to hold still.
    const QList<GlobalShortcutBinder *> &binders() const { return m_binders; }

    // Refuses another Global Shortcut's binding; an empty one clears it.
    bool setShortcut(GlobalShortcutRole role, const ShortcutBinding &shortcut, QString *error = nullptr);
    // Lets a shortcut recorder see the bound combinations, and Escape, as key
    // events, until as many resumes.
    void suspend();
    // The error of a shortcut that could not be taken back, and in failedRole
    // which one it was.
    QString resume(GlobalShortcutRole *failedRole = nullptr);
    // Takes and lets go of the session's keys for where it is now; reviewUp
    // as DictationSession has it.
    void followSession(DictationState state, bool reviewUp);

signals:
    // A shortcut's key went down. Cancel is also Escape while a session holds
    // it.
    void pressed(GlobalShortcutRole role);
    // The key of a shortcut that dictates came up, held for heldMs, or
    // negative when the desktop cannot tell.
    void released(GlobalShortcutRole role, qint64 heldMs);
    // Enter, while an edit under review holds it.
    void replacePressed();
    void bindingChanged(GlobalShortcutRole role);
    void supportChanged();
    void registrationFinished(bool bound, const QString &detail, GlobalShortcutRole role);
    // The keys that answer a review, each time they may have changed.
    void reviewKeysChanged(const ReviewKeys &keys);

private:
    void holdSessionKeys();

    const PlatformComposition &m_platform;
    // In the order of globalShortcutRoles, which is the enum's.
    QList<GlobalShortcutBinder *> m_binders;
    SessionKeyGrab *m_sessionKeyGrab = nullptr;
    int m_suspensions = 0;
    DictationState m_state = DictationState::Idle;
    bool m_reviewUp = false;
};

} // namespace speecher
