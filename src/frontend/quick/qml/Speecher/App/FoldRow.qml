import QtQuick
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording

// A fold's row at the foot of its Settings dialog page: its title, a line
// of what it holds, and a chevron. Pressing it shows the fold in the page's
// place, as landing on a row in it does. Coming back from the fold lands on
// it, by its objectName.
Section {
    id: root
    required property string foldId
    readonly property var fold: Schema.fold(foldId)

    SettingRow {
        id: row
        objectName: "fold_" + root.foldId
        title: root.fold.title
        help: root.fold.summary
        clickable: true
        trailingIcon: "chevron-right"
        onClicked: Navigation.goToRow(root.fold.page, root.foldId)
        SearchLanding { rowIds: [row.objectName]; target: row }
    }
}
