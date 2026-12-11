import QtQuick
import Speecher.Theme
import "flags.js" as Flags

// A language's flag, round, from the circle-flags set bundled under
// assets/flags, so it looks the same on every platform (Windows has no
// colour flag emoji). Each language code has one flag, in flags.js; a
// code without one shows an empty circle.
Item {
    id: flag

    property string code
    property int size: 18

    width: size
    height: size
    Accessible.ignored: true

    Image {
        anchors.fill: parent
        source: Flags.files[flag.code] ? "qrc:/speecher/assets/flags/" + Flags.files[flag.code] + ".svg" : ""
        sourceSize: Qt.size(flag.size, flag.size)
        smooth: true
    }
    // A hairline keeps white and pale flags round on light paper.
    Rectangle {
        anchors.fill: parent
        radius: width / 2
        color: "transparent"
        border.width: 1
        border.color: Theme.border
    }
}
