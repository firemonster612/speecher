// A plain text box for dictation to paste into; `spe target` opens it.
import QtQuick
import QtQuick.Controls

ApplicationWindow {
    visible: true
    width: 700
    height: 260
    title: "Paste target"

    TextArea {
        anchors.fill: parent
        focus: true
        font.pixelSize: 20
        Accessible.name: "Paste target text"
    }
}
