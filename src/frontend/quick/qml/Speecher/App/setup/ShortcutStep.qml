import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import Speecher.App

// Dictation's shortcut and what pressing it does. Where the desktop gives
// no shortcut, the command that runs one dictation instead, and those that
// finish and cancel it.
StepPage {
    id: page
    // The desktop gives Speecher no shortcut, so the command starts dictation.
    readonly property bool unsupported: Health.noShortcuts(System.checks)
    subtitle: unsupported ? Words.noShortcutHere : info.description || ""

    Reveal {
        open: !page.unsupported
        // The dictation shortcut, big: where the shortcut is set. Clicking the
        // keys records new ones. Under them, that they can be clicked, or why the
        // last keys were refused.
        Plate {
            id: hero

            readonly property var spec: Schema.row("globalShortcut")
            readonly property string refused: Settings.errors.globalShortcut || ""

            height: 132
            SearchLanding { rowIds: ["globalShortcut"]; target: hero; onLanded: recorder.forceActiveFocus() }

            ShortcutRecorder {
                id: recorder
                objectName: "dictationShortcut"
                rowId: "globalShortcut"
                size: "large"
                emptyText: "Click to choose a shortcut"
                width: Math.min(parent.width - Theme.space6 * 2, 480)
                height: 72
                anchors.horizontalCenter: parent.horizontalCenter
                y: caption.shown ? Theme.space4 : (parent.height - height) / 2
                Accessible.name: hero.spec.label
            }
            Txt {
                id: caption
                objectName: "shortcutCaption"
                // Keeps its place while the keys are being changed.
                readonly property bool shown: hero.refused.length > 0 || recorder.keys.length > 0
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.top: recorder.bottom
                anchors.topMargin: Theme.space3
                width: Math.min(implicitWidth, parent.width - Theme.space6 * 2)
                elide: Text.ElideRight
                text: hero.refused || (recorder.keys.length > 0 && !recorder.listening ? "Click to change" : "")
                tone: hero.refused ? "negative" : "secondary"
            }
        }
    }
    Reveal {
        open: !page.unsupported
        // Untitled: the step's own title already names the shortcut.
        Section {
            SchemaRow { rowId: "shortcutBehavior" }
        }
    }
    Reveal {
        open: page.unsupported
        Section {
            StartCommandRow {}
            CommandsRow { rowId: "controlCommands" }
        }
    }
}
