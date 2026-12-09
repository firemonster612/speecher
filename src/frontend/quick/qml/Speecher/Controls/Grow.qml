import QtQuick
import Speecher.Theme

// A size that eases to its new value, for things that open, close and
// change height: Grow on implicitHeight {}. It takes the values its item
// loads with at once, up to a Settle just after. A layout after that still
// eases, as of an item made outside a frame, which the window may lay out
// only later; Reveal and Switcher set snapping until their window's first
// frame for that. running says whether it is easing, for clipping while it
// does.
Behavior {
    id: grow

    property int duration: Theme.slow
    // Takes new values at once while true, as a reused row does.
    property bool snapping: false
    readonly property bool running: ease.running
    property Settle _settle: Settle {}

    // The engine can let go of the Settle as it fires, by which time the
    // first layout is behind it.
    enabled: !snapping && (!_settle || _settle.done)
    Ease { id: ease; duration: grow.duration }
}
