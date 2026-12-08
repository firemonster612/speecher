pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import Speecher.App

// What starts, pauses and cancels a dictation, and whether shortcuts reach
// Speecher. The commands to bind keys to yourself wait in a fold, except
// where the desktop gives no shortcut: there they are the way in, so the
// page leads with them.
Page {
    id: page
    readonly property bool noShortcuts: Health.noShortcuts(System.checks)
    title: Schema.page("shortcuts").title
    subtitle: noShortcuts ? Schema.page("shortcuts").subtitleNoShortcuts : Schema.page("shortcuts").subtitle

    // Whether shortcuts reach Speecher. Home lists the same check, and opens
    // it here.
    component ReachRow: HealthRow {
        rowId: "globalShortcuts"
        // Where Speecher knows the desktop's own shortcut settings.
        Button {
            visible: System.canOpenShortcutSettings
            text: "System settings"
            size: "small"
            trailingIcon: "external-link"
            anchors.verticalCenter: parent.verticalCenter
            onClicked: System.openShortcutSettings()
        }
    }

    Reveal {
        open: page.noShortcuts
        Section {
            ReachRow {}
            StartCommandRow {}
            CommandsRow {
                rowId: "controlCommands"
                Button { text: Schema.row("controlCommands").historyLabel; size: "small"; onClicked: Navigation.follow("history") }
            }
            CommandsRow { rowId: "recordCommands" }
        }
    }

    // Keys that act while dictating bind through the desktop too, so they
    // fold away with the shortcut where it gives none.
    Reveal {
        open: !page.noShortcuts
        Section {
            SchemaRow { rowId: "globalShortcut" }
            SchemaRow {
                id: behavior
                rowId: "shortcutBehavior"
                stacked: false
                // What the chosen way does, as the setup step's cards say it.
                note: Schema.valueHelp(spec, value)
                SegmentedControl {
                    options: behavior._options
                    currentId: behavior.value ?? ""
                    onActivated: id => Settings.set("shortcutBehavior", id)
                }
            }
            SchemaRow { rowId: "cancelShortcut" }
            SchemaRow { rowId: "pauseShortcut" }
            SchemaRow { rowId: "pasteAgainShortcut" }
            SchemaRow { rowId: "recordingShortcut" }
            ReachRow {}
        }
    }
    Reveal {
        open: !page.noShortcuts
        FoldRow { foldId: "shortcutCommands" }
    }
}
