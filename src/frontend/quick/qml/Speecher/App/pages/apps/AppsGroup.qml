pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Controls
import Speecher.Wording
import Speecher.App

// The Apps and App Types a Settings page lists under its row's label, as
// Pasting lists those that paste differently and Privacy & data those that
// keep less: each with what it does here (detailOf), opening its row.
// With none, one quiet line (the row's emptyText) and a link to where apps
// are set (changeLabel).
Section {
    id: group
    required property string rowId
    // Schema.apps.typeLink's and appLink's entries, App Types first.
    property var entries: []
    property var detailOf: entry => ""
    // Each row's objectName is prefix and its entry's id.
    property string prefix
    readonly property var spec: Schema.row(rowId)
    signal changeActivated()

    title: spec.label
    SearchLanding { rowIds: [group.rowId]; target: group }

    RowList {
        id: list
        values: group.entries
        delegate: AppLinkRow {
            required property string key
            required property int index
            objectName: group.prefix + key
            first: index === 0 && list.first
            entry: list.entry(key)
            detail: group.detailOf(entry)
        }
    }
    Reveal {
        objectName: "appsNone"
        open: group.entries.length === 0
        EmptyState {
            compact: true
            text: group.spec.emptyText
            TextLink { objectName: "changeOnWriting"; text: group.spec.changeLabel; onActivated: group.changeActivated() }
        }
    }
}
