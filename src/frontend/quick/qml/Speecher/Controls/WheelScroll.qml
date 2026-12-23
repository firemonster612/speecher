import QtQuick
import Speecher.Theme

// Wheel and touchpad scrolling for a Flickable, the way the desktop does it.
// Declare it inside the Flickable; it takes the wheel before the Flickable does,
// and after any view in its content, so clicks still pass through.
//
// A touchpad moves the content by exactly the distance the fingers move,
// and when they lift the content coasts on and slows to a stop. A mouse
// wheel moves by the system's lines-per-notch and glides there. Scrolling
// past either end of the view is left to whatever is behind it, so a list
// inside a page hands the page the scroll once it reaches its end.
Item {
    id: scroll

    // The Flickable this was declared in, found once it is complete.
    property Flickable flickable: null
    // The person scrolled the view: the wheel or a touchpad, its scroll bar
    // or a touch drag, as opposed to something else placing it, such as a
    // page bringing what has focus into view. Its glide or coast says it
    // again with each frame it moves the view, so a menu the keys open as
    // the view glides goes too.
    signal scrolled()

    // How long momentum takes to fade to about a third of its speed, in
    // seconds, and the speed below which it stops, in pixels a second.
    readonly property real friction: 0.45
    readonly property real stopSpeed: 20
    readonly property real maxSpeed: 12000
    // Pixels one line of a mouse wheel moves, and the system's lines per
    // notch.
    readonly property real lineHeight: 24
    readonly property int wheelLines: Application.styleHints.wheelScrollLines || 3
    // A touchpad's move. On Linux the angle is the one measure that keeps
    // the desktop's touchpad speed (pixelDelta is rounded to whole pixels
    // and is a sixth or so of what other apps scroll), so it scrolls as
    // the desktop's own Qt apps do: 120 to the lines a wheel notch moves.
    // macOS's pixelDelta is already the system's own scroll.
    readonly property bool _anglesAreTouchpadSpeed: Qt.platform.os === "linux"
    function _touchpadMove(event) {
        if (_anglesAreTouchpadSpeed || event.pixelDelta.y === 0)
            return -event.angleDelta.y / 120 * wheelLines * lineHeight
        return -event.pixelDelta.y
    }

    anchors.fill: parent
    z: 1
    Component.onCompleted: {
        flickable = _owner(parent)
        parent = flickable
        _bar = Array.from(flickable.children).find(child => child instanceof ScrollBar) ?? null
    }
    property ScrollBar _bar: null
    Connections {
        target: scroll.flickable
        function onMovementStarted() { scroll.scrolled() }
    }
    Connections {
        target: scroll._bar
        function onPressedChanged() { if (scroll._bar.pressed) scroll.scrolled() }
    }

    // A press anywhere in the view stops a glide or a coast where it is, as
    // on every desktop, and goes on to what it pressed. While it is held the
    // wheel leaves the view there: Wayland can send a turn and a press in
    // one frame of input, which Qt hands on press first, and the turn would
    // glide the page off from under the press and carry off the menu it
    // opens. The handler that watches presses also takes a turn while the
    // button is held, and leaves it unaccepted, which would hand it on to
    // the Flickable's own scrolling; on an item over this one it sees the
    // turn first, and the wheel's handler here has the last word.
    Item {
        anchors.fill: parent
        PointHandler {
            id: held
            acceptedButtons: Qt.AllButtons
            onActiveChanged: if (active) scroll._stop()
        }
    }

    property real _velocity: 0          // px/s, positive scrolls down
    property real _glideTo: NaN         // where a wheel step is heading
    property real _placedY: NaN         // where this last put contentY
    property real _placedOrigin: NaN    // the view's originY then
    property var _samples: []           // recent touchpad moves: { at, dy }

    function _owner(item) {
        while (item && !(item instanceof Flickable)) item = item.parent
        return item
    }
    function _top() { return flickable.originY }
    function _bottom() { return flickable.originY + Math.max(0, flickable.contentHeight - flickable.height) }
    function _canScroll(dy) {
        return dy < 0 ? flickable.contentY > _top() + 0.5 : flickable.contentY < _bottom() - 0.5
    }
    function _place(y) {
        const clamped = Math.max(_top(), Math.min(_bottom(), y))
        const moved = clamped !== flickable.contentY
        flickable.contentY = clamped
        _placedY = clamped
        _placedOrigin = flickable.originY
        if (moved) scrolled()
        return clamped === y
    }
    function _stop() {
        _velocity = 0
        _glideTo = NaN
        _samples = []
    }

    // At the back of the content: over it this would take the wheel from a view
    // in it, and behind the Flickable's own handling it would get nothing.
    Item {
        parent: scroll.flickable ? scroll.flickable.contentItem : scroll
        x: scroll.flickable ? scroll.flickable.contentX : 0
        y: scroll.flickable ? scroll.flickable.contentY : 0
        z: -1
        width: scroll.width
        height: scroll.height
        WheelHandler {
            id: wheel
            target: null
            // A WheelHandler takes only mice unless told; a touchpad's scrolls
            // would go to the Flickable's own slow, coastless handling.
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            orientation: Qt.Vertical
            acceptedModifiers: Qt.NoModifier
            enabled: scroll.flickable !== null
            onWheel: event => {
                if (held.active) {
                    scroll._stop()
                    event.accepted = true
                    return
                }
                // Only a touchpad reports scroll phases; a wheel, even one that
                // also reports pixels, steps by lines.
                const precise = event.phase !== Qt.NoScrollPhase
                const dy = precise ? scroll._touchpadMove(event)
                                   : -event.angleDelta.y / 120 * scroll.wheelLines * scroll.lineHeight

                // Fingers down: stop any coast, and keep the gesture from the
                // Flickable, which would otherwise start its own drag.
                if (event.phase === Qt.ScrollBegin) {
                    scroll._stop()
                    event.accepted = true
                    return
                }
                if (event.phase === Qt.ScrollEnd) {
                    scroll._coast()
                    event.accepted = true
                    return
                }
                if (event.phase === Qt.ScrollMomentum) {
                    // The system already coasts (macOS): follow it as it is.
                    if (scroll._canScroll(dy)) scroll._place(scroll.flickable.contentY + dy)
                    event.accepted = true
                    return
                }
                if (dy === 0 || !scroll._canScroll(dy)) {
                    scroll._stop()
                    event.accepted = false
                    return
                }
                event.accepted = true
                scroll.scrolled()
                if (precise) {
                    scroll._velocity = 0
                    scroll._glideTo = NaN
                    scroll._place(scroll.flickable.contentY + dy)
                    const now = Date.now()
                    scroll._samples = scroll._samples.filter(s => now - s.at < 100).concat([{ at: now, dy: dy }])
                } else {
                    scroll._velocity = 0
                    // A new glide starts where the view is now, which something
                    // else may have moved since this last placed it.
                    if (isNaN(scroll._glideTo)) {
                        scroll._glideTo = scroll.flickable.contentY
                        scroll._placedY = scroll.flickable.contentY
                        scroll._placedOrigin = scroll.flickable.originY
                    }
                    scroll._glideTo = Math.max(scroll._top(), Math.min(scroll._bottom(), scroll._glideTo + dy))
                    if (Theme.movement === 0) {
                        scroll._place(scroll._glideTo)
                        scroll._glideTo = NaN
                    }
                }
            }
        }
    }

    // Starts the coast from how fast the fingers were moving as they lifted.
    function _coast() {
        const now = Date.now()
        const recent = _samples.filter(s => now - s.at < 60)
        _samples = []
        if (recent.length < 2) return
        const span = Math.max(16, now - recent[0].at) / 1000
        const moved = recent.reduce((sum, s) => sum + s.dy, 0)
        _velocity = Math.max(-maxSpeed, Math.min(maxSpeed, moved / span))
    }

    FrameAnimation {
        running: scroll._velocity !== 0 || !isNaN(scroll._glideTo)
        onTriggered: {
            const dt = frameTime / Theme.timeScale
            // What lies above the view changed height, as a list's header
            // does as it eases open or shut, and the list moved the view
            // with it: go on from there, as far as the step had left.
            const shift = scroll.flickable.originY - scroll._placedOrigin
            if (shift !== 0 && Math.abs(scroll.flickable.contentY - scroll._placedY - shift) <= 0.5) {
                scroll._placedY += shift
                scroll._glideTo += shift
            }
            scroll._placedOrigin = scroll.flickable.originY
            // Something else moved the view (a scroll bar drag, a jump to a
            // search result): let it.
            if (!isNaN(scroll._placedY) && Math.abs(scroll.flickable.contentY - scroll._placedY) > 0.5) {
                scroll._stop()
                return
            }
            if (!isNaN(scroll._glideTo)) {
                const left = scroll._glideTo - scroll.flickable.contentY
                // An end the list has moved since the step, as a ListView's
                // does while it builds rows, also ends the glide: the step
                // can never reach its target there.
                if (Math.abs(left) < 0.5
                        || !scroll._place(scroll.flickable.contentY + left * (1 - Math.exp(-dt / 0.06)))) {
                    scroll._place(scroll._glideTo)
                    scroll._glideTo = NaN
                }
                return
            }
            if (!scroll._place(scroll.flickable.contentY + scroll._velocity * dt)) {
                scroll._velocity = 0
                return
            }
            scroll._velocity *= Math.exp(-dt / scroll.friction)
            if (Math.abs(scroll._velocity) < scroll.stopSpeed) scroll._velocity = 0
        }
    }
}
