// For a list's row the list keeps to reuse, and reuses for another entry.
.pragma library

// Sets row aside while the list keeps it to reuse: hidden, so Tab passes it
// by. Qt 6.11's ListView only culls a pooled row, which leaves it in the
// Tab order where it was.
function pooled(row) {
    row.visible = false
}

// Shows row again for the entry it shows now, everything under it straight
// to its state for that entry, with no animation.
function reused(row) {
    row.visible = true
    snapWithin(row)
}

// Puts everything under item straight to its state, with no animation:
// each item with a snap() function, such as a Reveal, snaps.
function snapWithin(item) {
    for (const child of item.children) {
        if (typeof child.snap === "function") child.snap()
        snapWithin(child)
    }
}
