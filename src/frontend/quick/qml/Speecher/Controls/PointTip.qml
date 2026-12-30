import QtQuick
import Speecher.Theme

// A tooltip for a point on a chart: it sits above pointX, pointY (in its
// parent's coordinates) and stays inside its parent's width.
TipBody {
    id: tip

    property bool shown: false
    property real pointX
    property real pointY

    z: 10
    x: Math.max(0, Math.min(parent.width - width, pointX - width / 2))
    y: pointY - height - 8
    visible: shown
    enabled: false

}
