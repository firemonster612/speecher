import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Wording
import "../meetings/MeetingWords.js" as M

// Who said something in a meeting. Anyone but the microphone's owner can be
// named: pressing the name asks for it.
Item {
    id: name

    property string speaker
    // Who they sound like, not known for sure; empty for nobody.
    property string guess
    property alias strong: label.strong
    property alias tone: label.tone
    readonly property alias text: label.text
    // Shows a pencil, where the name stands alone.
    property bool pencil: false
    readonly property bool nameable: speaker.length > 0 && speaker !== "me"
    signal activated()

    implicitWidth: label.implicitWidth
    implicitHeight: label.implicitHeight
    activeFocusOnTab: nameable
    Accessible.role: nameable ? Accessible.Button : Accessible.StaticText
    Accessible.name: text
    Accessible.description: nameable ? M.text.nameSpeaker : ""
    Accessible.onPressAction: if (nameable) activated()
    Keys.onReturnPressed: if (nameable) { focusVisible.keyed(); activated() }
    Keys.onSpacePressed: if (nameable) { focusVisible.keyed(); activated() }
    FocusVisible { id: focusVisible }
    HoverHandler { id: hover; enabled: name.nameable; cursorShape: Qt.PointingHandCursor }
    TapHandler { enabled: name.nameable; onTapped: { focusVisible.pointed(); name.activated() } }
    Txt {
        id: label
        width: Math.min(implicitWidth, parent.width - (edit.visible ? edit.width + Theme.space1 : 0))
        elide: Text.ElideRight
        text: Words.speaker(name.speaker, name.guess)
        font.underline: hover.hovered
        FocusRing { target: label; shown: focusVisible.shown }
    }
    Icon {
        id: edit
        visible: name.pencil && name.nameable
        anchors.left: label.right
        anchors.leftMargin: Theme.space1
        anchors.verticalCenter: label.verticalCenter
        name: "pencil"
        size: 12
        color: hover.hovered ? Theme.text : Theme.textTertiary
    }
}
