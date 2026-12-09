// For a list's row reused for another entry.
.pragma library

// Puts everything under item straight to its state for the entry it shows
// now, with no animation: each item with a snap() function, such as a
// Reveal, snaps.
function snapWithin(item) {
    for (const child of item.children) {
        if (typeof child.snap === "function") child.snap()
        snapWithin(child)
    }
}
