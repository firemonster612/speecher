import QtQuick
import Speecher.Theme

// How a list's rows move as its KeyedRows inserts, removes and moves them,
// for the list's add, remove, displaced, move and moveDisplaced: new rows
// fade and grow in, removed ones fade and shrink out, and the rest glide
// into their new places. Rows that arrive before ready, such as the ones a
// list loads with, are simply there.
QtObject {
    id: motion

    property bool ready: true

    readonly property Transition add: Transition {
        enabled: motion.ready
        Ease { property: "opacity"; from: 0; to: 1; duration: Theme.slow }
        Ease { property: "scale"; from: Theme.motionScale(0.96); to: 1; duration: Theme.slow }
    }
    readonly property Transition remove: Transition {
        Ease { property: "opacity"; to: 0; duration: Theme.base; curve: Theme.easeIn }
        Ease { property: "scale"; to: Theme.motionScale(0.96); duration: Theme.base; curve: Theme.easeIn }
    }
    // A row displaced while it was still arriving finishes arriving; under
    // reduced motion it takes its new place at once.
    readonly property Transition displaced: Transition {
        Ease { property: "y"; duration: Theme.slow * Theme.movement; curve: Theme.springy }
        Ease { property: "opacity"; to: 1; duration: Theme.slow }
        Ease { property: "scale"; to: 1; duration: Theme.slow }
    }
    readonly property Transition move: Transition {
        enabled: Theme.movement > 0
        Ease { property: "y"; duration: Theme.slow; curve: Theme.springy }
    }
    readonly property Transition moveDisplaced: Transition {
        enabled: Theme.movement > 0
        Ease { property: "y"; duration: Theme.slow; curve: Theme.springy }
    }
}
