import QtQuick
import Speecher.Controls
import Speecher.Wording
import Speecher.Backend
import Speecher.App

// Shortcuts' fold: the commands to bind keys to yourself, beside the
// desktop's shortcuts. Recording a call has its shortcut, so its commands
// show only where the desktop gives none, and there the page holds them.
Page {
    Section {
        StartCommandRow {}
        CommandsRow {
            rowId: "controlCommands"
            Button { text: Schema.row("controlCommands").historyLabel; size: "small"; onClicked: Navigation.follow("history") }
        }
        CommandsRow { rowId: "recordCommands" }
    }
}
