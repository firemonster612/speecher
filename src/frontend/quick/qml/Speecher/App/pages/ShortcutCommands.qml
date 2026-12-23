import QtQuick
import Speecher.Controls
import Speecher.Wording
import Speecher.Backend
import Speecher.App

// The commands to bind keys to yourself, as rows of a card: the one that
// starts a dictation, the ones that control it, the one that reads lips, and
// the ones that record a call. Shortcuts' page and its fold both hold them.
Column {
    id: commands
    width: parent ? parent.width : 0

    // Not a direct child of the card's column, so it says itself whether it
    // comes first.
    StartCommandRow { first: commands.Positioner.isFirstItem }
    CommandsRow {
        rowId: "controlCommands"
        Button { text: Schema.row("controlCommands").historyLabel; size: "small"; onClicked: Navigation.follow("history") }
    }
    CommandsRow { rowId: "silentCommand" }
    CommandsRow { rowId: "recordCommands" }
}
