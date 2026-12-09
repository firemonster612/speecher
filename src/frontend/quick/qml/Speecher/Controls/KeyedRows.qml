import QtQuick

// A list's rows by key, as a ListView's model: give it the data as values,
// an array, and a new array inserts, removes and moves rows rather than
// resetting them, so the view keeps its place and can animate the change.
// keyOf picks an entry's key: its id by default, or the value itself for an
// array of strings. Each row holds its key, and entry(key) gives its entry
// back, even while the row is fading out. scopeOf gives what the rows
// answer, such as a page's filter and search, read as values change: a new
// scope lists the rows afresh, as a new search starts over, and
// restarted() tells the list so, to show them without motion.
ListModel {
    id: rows

    property var values: []
    property var keyOf: value => typeof value === "object" ? String(value.id) : String(value)
    property var scopeOf: () => ""
    signal restarted()

    function entry(key) { return _entries[key] }
    // Moves a row without touching values, for a drag in progress; keys()
    // reads the new order back.
    function moveRow(from, to) {
        _keys.splice(to, 0, _keys.splice(from, 1)[0])
        move(from, to, 1)
    }
    function keys() { return _keys.slice() }

    // The entries by key. A removed key's entry stays, so a row fading out,
    // or one a list keeps to reuse, still reads it; an entry that comes
    // back replaces its old one.
    property var _entries: ({})
    // The rows' keys in the model's order.
    property var _keys: []

    // The scope the rows were listed for.
    property string _listedScope

    // Reads each property once: a property read in a loop costs more than
    // the loop's own work.
    function _sync() {
        const values = rows.values
        const next = values.map(rows.keyOf)
        const entries = Object.assign({}, _entries)
        for (let i = 0; i < values.length; ++i) entries[next[i]] = values[i]
        _entries = entries
        const scope = rows.scopeOf()
        if (scope !== _listedScope) {
            _listedScope = scope
            restarted()
            _keys = next
            clear()
            append(next.map(key => ({ key })))
            return
        }
        const order = _keys
        if (next.length === order.length && next.every((key, i) => key === order[i])) return
        // Each run of rows gone goes in one change, from the end.
        const kept = new Set(next)
        for (let end = order.length; end > 0;) {
            if (kept.has(order[end - 1])) { --end; continue }
            let start = end - 1
            while (start > 0 && !kept.has(order[start - 1])) --start
            order.splice(start, end - start)
            remove(start, end - start)
            end = start
        }
        // Then each row there moves to its place, and each run of new rows
        // goes in as one change.
        const had = new Set(order)
        for (let i = 0; i < next.length; ++i) {
            if (order[i] === next[i]) continue
            if (had.has(next[i])) {
                moveRow(order.indexOf(next[i], i + 1), i)
                continue
            }
            let end = i + 1
            while (end < next.length && !had.has(next[end])) ++end
            const added = next.slice(i, end)
            order.splice(i, 0, ...added)
            insert(i, added.map(key => ({ key })))
            i = end - 1
        }
    }
    onValuesChanged: _sync()
    Component.onCompleted: {
        _listedScope = scopeOf()
        _sync()
    }
}
