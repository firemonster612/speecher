import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Wording

// A download under way: how far it is, with Cancel beside it.
Row {
    id: download

    property alias value: bar.value
    property alias indeterminate: bar.indeterminate
    property real barWidth: 120
    signal cancelled()

    spacing: Theme.space2
    ProgressBar {
        id: bar
        width: download.barWidth
        anchors.verticalCenter: parent.verticalCenter
    }
    Button {
        objectName: "cancelDownload"
        text: Words.cancel
        size: "small"
        anchors.verticalCenter: parent.verticalCenter
        onClicked: download.cancelled()
    }
}
