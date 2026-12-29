import QtQuick
import Speecher.Theme

// The list for rows on a card: it does not scroll on its own and is as tall
// as its rows. Give it the data as values, an array; its KeyedRows moves
// rows instead of rebuilding them, so a row keeps its state. Rows come and go
// at once; one that changes place slides there, so the eye can follow it.
// keyOf picks an entry's key: its id by default, or the value itself for an
// array of strings. Each delegate gets its key, and entry(key) gives its
// entry back.
//   RowList {
//       id: terms
//       values: Library.vocabulary
//       keyOf: t => t.term
//       delegate: ListRow {
//           required property string key
//           required property int index
//           readonly property var term: terms.entry(key)
//           first: index === 0 && terms.first
//       }
//   }
// first says whether the list starts its card, so its first row leaves out
// the divider as the first row on a card does.
ListView {
    id: list

    property var values: []
    property var keyOf: value => typeof value === "object" ? String(value.id) : String(value)
    property bool first: Positioner.isFirstItem

    function entry(key) { return rows.entry(key) }
    // Moves a row without touching values, for a drag in progress; keys()
    // reads the new order back.
    function moveRow(from, to) { rows.moveRow(from, to) }
    function keys() { return rows.keys() }

    model: KeyedRows {
        id: rows
        values: list.values
        keyOf: list.keyOf
    }
    width: parent ? parent.width : implicitWidth
    implicitHeight: contentHeight
    height: implicitHeight
    interactive: false

    move: Transition { Ease { property: "y"; duration: Theme.base * Theme.movement } }
    moveDisplaced: Transition { Ease { property: "y"; duration: Theme.base * Theme.movement } }
}
