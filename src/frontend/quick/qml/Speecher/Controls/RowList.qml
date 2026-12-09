import QtQuick

// The list for rows on a card, and the add, remove and move motion for every
// list: it does not scroll on its own and is as tall as its rows, easing to
// a new height. Give it the data as values, an array; its KeyedRows moves
// rows instead of rebuilding them, so new rows fade and grow in, removed
// ones fade and shrink out, and the rest glide into their new places. keyOf
// picks an entry's key: its id by default, or the value itself for an array
// of strings. Each delegate gets its key, and entry(key) gives its entry
// back, even while the row is fading out.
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

    Settle { id: settle }

    model: KeyedRows {
        id: rows
        values: list.values
        keyOf: list.keyOf
    }
    width: parent ? parent.width : implicitWidth
    implicitHeight: contentHeight
    height: implicitHeight
    interactive: false
    Grow on implicitHeight { id: grow }
    // A row added shows, and takes presses, only as far as the list has
    // grown, rather than over what follows the list.
    clip: grow.running

    // The rows there on load are simply there.
    RowMotion { id: motion; ready: settle.done }
    add: motion.add
    remove: motion.remove
    displaced: motion.displaced
    move: motion.move
    moveDisplaced: motion.moveDisplaced
}
