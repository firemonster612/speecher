import QtQuick

// A layer that takes every press, hover and wheel turn over it, so nothing
// under it reacts, while a press a control on it has grabbed stays with that
// control: a scrim under a dialog or panel, or a pinned strip. Qt 6 still
// shows a press an item accepted to the pointer handlers under it, so the
// presses go to a handler's exclusive grab, and hover and wheel to a
// MouseArea.
//
// It draws color (none by default). With around set to the card it lies
// around, a left tap on the shield beside that card says closeRequested().
// takesWheel: false lets a wheel turn through, for a strip pinned over a
// page that should still scroll under the pointer. takesHover: false with it
// leaves both to a popup's own modal handling.
//   PointerShield { anchors.fill: parent; color: Theme.scrim; around: card; onCloseRequested: close() }
Rectangle {
    id: shield

    property Item around: null
    property bool takesHover: true
    property bool takesWheel: true
    signal closeRequested()

    color: "transparent"

    TapHandler {
        acceptedButtons: Qt.AllButtons
        gesturePolicy: TapHandler.WithinBounds
        grabPermissions: PointerHandler.TakeOverForbidden
        onTapped: (point, button) => {
            const card = shield.around
            if (button === Qt.LeftButton && card && !card.contains(card.mapFromItem(null, point.scenePosition)))
                shield.closeRequested()
        }
    }
    MouseArea {
        anchors.fill: parent
        enabled: shield.takesHover || shield.takesWheel
        acceptedButtons: Qt.NoButton
        hoverEnabled: shield.takesHover
        onWheel: wheel => wheel.accepted = shield.takesWheel
    }
}
