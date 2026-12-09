pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme

// The window's toast: it rises in at the bottom centre when something posts
// to Toaster, leaves on its own after a while, longer with a button (not
// while the pointer is on it), and a new toast rolls its words into the one
// already showing rather than stacking. Its buttons (up to two) sit after
// its words, or under them when the toast would grow wider than the window
// allows. Put one in the window, over everything else.
Item {
    id: toast
    objectName: "toast"

    property bool shown: false
    property var current: ({ text: "", icon: "", tone: "neutral", actionText: "", action: null, actions: [] })
    // The buttons: actions, or the one actionText names.
    readonly property var _actions: (current.actions && current.actions.length ? current.actions
        : current.actionText ? [{ text: current.actionText, action: current.action }] : []).slice(0, 2)
    readonly property real _maxWidth: Math.min(560, (parent ? parent.width : 600) - Theme.space6 * 2)
    // The toast's width with its words on one line once they have rolled
    // in, and whether the buttons go under them instead. The box eases to
    // it alongside the words, on the same curve.
    readonly property real _oneLineWidth: (icon.visible ? icon.width + lead.spacing : 0) + words.restingWidth
        + (buttons.width > 0 ? Theme.space2 + buttons.width : 0) + Theme.space4 * 2
    readonly property bool _wraps: _oneLineWidth > _maxWidth

    function dismiss() { shown = false }

    anchors.horizontalCenter: parent ? parent.horizontalCenter : undefined
    anchors.bottom: parent ? parent.bottom : undefined
    anchors.bottomMargin: Theme.space6
    width: body.width
    height: body.height
    z: 100

    Connections {
        target: Toaster
        function onPosted(next) {
            toast.current = next
            toast.shown = true
            hold.restart()
        }
    }
    Timer {
        id: hold
        interval: toast._actions.length ? Theme.toastActionTime : Theme.toastTime
        running: toast.shown && !hover.hovered
        onTriggered: toast.dismiss()
    }

    Item {
        id: body
        width: toast._wraps ? toast._maxWidth : toast._oneLineWidth
        height: toast._wraps ? lead.height + Theme.space2 + buttons.height + Theme.space3 * 2 : 44
        opacity: toast.shown ? 1 : 0
        visible: opacity > 0
        scale: toast.shown ? 1 : Theme.motionScale(0.96)
        transform: Translate { y: toast.shown ? 0 : 14 * Theme.movement; Behavior on y { Ease { duration: toast.shown ? Theme.slow : Theme.base; curve: toast.shown ? Theme.easeOut : Theme.easeIn } } }
        Behavior on opacity { Ease { duration: toast.shown ? Theme.base : Theme.fast } }
        Behavior on scale { Ease { duration: Theme.slow } }
        // A toast coming in is already the size of its words.
        Behavior on width { enabled: body.visible; Ease { duration: Theme.slow } }
        Behavior on height { enabled: body.visible; Ease { duration: Theme.slow } }

        Surface { anchors.fill: parent; radius: Theme.radiusLarge }
        // The words and buttons, cut at the box while it eases to a new
        // size, so they never show outside it.
        Item {
            anchors.fill: parent
            clip: true
            Row {
                id: lead
                x: Theme.space4
                y: toast._wraps ? Theme.space3 : (parent.height - height) / 2
                spacing: Theme.space2
                Icon {
                    id: icon
                    visible: toast.current.icon.length > 0
                    name: toast.current.icon
                    size: 16
                    color: toast.current.tone === "neutral" ? Theme.textSecondary : Theme.tone(toast.current.tone)
                    anchors.verticalCenter: toast._wraps ? undefined : parent.verticalCenter
                }
                MorphText {
                    id: words
                    text: toast.current.text
                    variant: "label"
                    wrap: toast._wraps
                    width: toast._wraps ? toast._maxWidth - Theme.space4 * 2 - (icon.visible ? icon.width + lead.spacing : 0) : implicitWidth
                    anchors.verticalCenter: toast._wraps ? undefined : parent.verticalCenter
                }
            }
            Row {
                id: buttons
                objectName: "toastActions"
                x: toast._wraps ? parent.width - width - Theme.space3 : lead.x + lead.implicitWidth + Theme.space2
                y: toast._wraps ? lead.y + lead.height + Theme.space2 : (parent.height - height) / 2
                spacing: Theme.space1
                Repeater {
                    model: toast._actions
                    Button {
                        id: actionButton
                        required property var modelData
                        text: actionButton.modelData.text
                        variant: "ghost"
                        size: "small"
                        onClicked: { if (actionButton.modelData.action) actionButton.modelData.action(); toast.dismiss() }
                    }
                }
            }
        }
        HoverHandler { id: hover }
    }
}
