import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.App

// One permission or health check: its schema row, with the state worded by
// Health and the fix core offers for it. Starting a fix folds the button
// away while the state turns to a spinner, so only one thing says it is
// working; a fix that fails says why in place of the help. A page whose own
// row shows a check names it with checkId; items declared inside follow the
// fix button.
SchemaRow {
    id: row
    property string checkId: rowId
    default property alias extra: controls.data
    readonly property var check: Health.find(System.checks, checkId)
    readonly property string _fix: Health.fix(check)
    readonly property bool _canFix: _fix.length > 0 && check.state !== "working"
    // The state as worded; a page can say more than the check knows.
    property string status: Health.status(check)
    // Nothing to fix here, so plain ink.
    property string statusTone: Health.settledHere(check) ? "neutral" : States.tone(check.state ?? "")

    help: Health.failure(check) || Health.detail(check)

    Row {
        id: controls
        spacing: Theme.space3
        StateText {
            stateId: row.check.state ?? ""
            text: row.status
            tone: row.statusTone
            anchors.verticalCenter: parent.verticalCenter
        }
        Button {
            id: fixButton
            visible: row._canFix
            text: row._fix
            size: "small"
            anchors.verticalCenter: parent.verticalCenter
            onClicked: System.fix(row.checkId)
        }
    }
}
