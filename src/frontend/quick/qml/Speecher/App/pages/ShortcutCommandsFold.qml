import QtQuick
import Speecher.Controls

// Shortcuts' fold: the commands to bind keys to yourself, beside the
// desktop's shortcuts. Recording a call has its shortcut, so its commands
// show only where the desktop gives none, and there the page holds them.
Page {
    Section { ShortcutCommands {} }
}
