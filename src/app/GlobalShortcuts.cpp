#include "app/GlobalShortcuts.h"

#include "app/PlatformComposition.h"
#include "platform/SessionKeyGrab.h"

#include <algorithm>

namespace speecher {
namespace {

// Why a Global Shortcut cannot take the binding another one already has.
QString shortcutTakenText(GlobalShortcutRole takenBy)
{
    switch (takenBy) {
    case GlobalShortcutRole::Cancel:
        return QStringLiteral("That is already the Cancel Shortcut.");
    case GlobalShortcutRole::Pause:
        return QStringLiteral("That is already the Pause Shortcut.");
    case GlobalShortcutRole::PasteAgain:
        return QStringLiteral("That is already the Paste again shortcut.");
    case GlobalShortcutRole::Recording:
        return QStringLiteral("That is already the Recording Shortcut.");
    case GlobalShortcutRole::Silent:
        return QStringLiteral("That is already the Silent dictation shortcut.");
    case GlobalShortcutRole::Dictation:
        break;
    }
    return QStringLiteral("That is already the Global Shortcut for dictation.");
}

} // namespace

GlobalShortcuts::GlobalShortcuts(const PlatformComposition &platform, SettingsStore *settings, QObject *parent)
    : QObject(parent)
    , m_platform(platform)
{
    for (const GlobalShortcutRole role : globalShortcutRoles) {
        GlobalShortcutBinder *binder = platform.createGlobalShortcutBinder(role, settings, this);
        m_binders.append(binder);
        connect(binder, &GlobalShortcutBinder::activated, this, [this, role] { emit pressed(role); });
        connect(binder, &GlobalShortcutBinder::bindingChanged, this, [this, role] {
            holdSessionKeys();
            emit bindingChanged(role);
        });
        connect(binder, &GlobalShortcutBinder::supportChanged, this, &GlobalShortcuts::supportChanged);
        connect(binder, &GlobalShortcutBinder::registrationFinished, this,
                [this, role](bool bound, const QString &detail) { emit registrationFinished(bound, detail, role); });
    }
    // The other shortcuts act on press only; their release means nothing.
    for (const GlobalShortcutRole role : {GlobalShortcutRole::Dictation, GlobalShortcutRole::Silent}) {
        connect(binder(role), &GlobalShortcutBinder::deactivated, this, [this, role](qint64 heldMs) { emit released(role, heldMs); });
    }
    m_sessionKeyGrab = platform.createSessionKeyGrab(this);
    if (m_sessionKeyGrab) {
        connect(m_sessionKeyGrab, &SessionKeyGrab::pressed, this, [this](SessionKeyGrab::Key key) {
            if (key == SessionKeyGrab::Key::Enter) {
                emit replacePressed();
            } else {
                emit pressed(GlobalShortcutRole::Cancel);
            }
        });
    }
}

GlobalShortcutBinder *GlobalShortcuts::binder(GlobalShortcutRole role) const
{
    return m_binders.at(int(role));
}

bool GlobalShortcuts::setShortcut(GlobalShortcutRole role, const ShortcutBinding &shortcut, QString *error)
{
#ifdef SPEECHER_E2E_HOOKS
    // E2E-build-only hook: a registration the desktop refuses, so the setup
    // assistant's shortcut gate can be seen holding on any runner.
    if (qEnvironmentVariableIntValue("SPEECHER_E2E_REFUSE_SHORTCUT") == 1) {
        if (error) {
            *error = QStringLiteral("Another application already owns %1").arg(shortcut.displayText());
        }
        return false;
    }
#endif
    for (const GlobalShortcutRole other : globalShortcutRoles) {
        if (other != role && !shortcut.isEmpty() && shortcut.overlaps(binder(other)->shortcut())) {
            if (error) {
                *error = shortcutTakenText(other);
            }
            return false;
        }
    }
    return binder(role)->setShortcut(shortcut, error);
}

void GlobalShortcuts::suspend()
{
    ++m_suspensions;
    for (GlobalShortcutBinder *binder : std::as_const(m_binders)) {
        binder->suspend();
    }
    holdSessionKeys();
}

QString GlobalShortcuts::resume(GlobalShortcutRole *failedRole)
{
    m_suspensions = std::max(0, m_suspensions - 1);
    // A settings page shows one problem at a time: the first role's, in the
    // order the roles are listed, so the dictation shortcut's wins.
    QString firstError;
    for (const GlobalShortcutRole role : globalShortcutRoles) {
        const QString error = binder(role)->resume();
        if (firstError.isEmpty() && !error.isEmpty()) {
            firstError = error;
            if (failedRole) {
                *failedRole = role;
            }
        }
    }
    holdSessionKeys();
    return firstError;
}

void GlobalShortcuts::followSession(DictationState state, bool reviewUp)
{
    m_state = state;
    m_reviewUp = reviewUp;
    holdSessionKeys();
}

// The Cancel and Pause Shortcuts hold their keys only while their action
// applies; sessionKeysWanted decides Escape and Enter.
void GlobalShortcuts::holdSessionKeys()
{
    GlobalShortcutBinder *cancel = binder(GlobalShortcutRole::Cancel);
    GlobalShortcutBinder *pause = binder(GlobalShortcutRole::Pause);
    const SessionKeys wanted = sessionKeysWanted(m_state, m_reviewUp, m_platform.escapeCancelsDictation(),
                                                 cancel->shortcut(), pause->shortcut(), m_suspensions > 0);
    bool escapeHeld = false;
    bool enterHeld = false;
    if (m_sessionKeyGrab) {
        escapeHeld = m_sessionKeyGrab->setGrabbed(SessionKeyGrab::Key::Escape, wanted.escape);
        enterHeld = m_sessionKeyGrab->setGrabbed(SessionKeyGrab::Key::Enter, wanted.enter);
    }
    cancel->setArmed(dictationCancelable(m_state));
    pause->setArmed(dictationPausable(m_state));
    emit reviewKeysChanged(reviewKeysFor(escapeHeld, enterHeld, cancel->shortcutDisplay(),
                                         binder(GlobalShortcutRole::Dictation)->shortcutDisplay()));
}

} // namespace speecher
