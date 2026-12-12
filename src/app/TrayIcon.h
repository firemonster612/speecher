#pragma once

#include <QMenu>
#include <QObject>
#include <QTimer>

#include <functional>

class QAction;
class QSystemTrayIcon;

namespace speecher {

class ApplicationController;
enum class DictationState;

// The daemon's visible presence: a status icon in the system tray on Linux
// and Windows, and in the menu bar on macOS, for as long as the process runs.
// A click opens Speecher (on macOS a click opens the menu, which offers Open
// Speecher; Windows offers it too), a middle click toggles dictation and the
// menu offers Start/Stop, Paste last dictation, Start/Stop recording,
// Settings and Quit. The global shortcut only reaches a running process, so
// the icon doubles as the "the shortcut works right now" indicator.
class TrayIcon final : public QObject {
    Q_OBJECT

public:
    explicit TrayIcon(ApplicationController *controller, QObject *parent = nullptr);

    // A system notification from the icon. Clicking it runs clicked, which
    // replaces the previous notification's.
    void showMessage(const QString &title, const QString &message, std::function<void()> clicked);

private:
    void applyState(DictationState state);

    ApplicationController *m_controller;
    QMenu m_menu;
    QSystemTrayIcon *m_tray;
    QAction *m_toggleAction;
    QAction *m_recordingAction;
    QAction *m_cancelLearning;
    // Ticks each second while a recording runs, for its time in the
    // tooltip and the recording item.
    QTimer m_recordingClock;
    std::function<void()> m_messageClicked;
};

} // namespace speecher
