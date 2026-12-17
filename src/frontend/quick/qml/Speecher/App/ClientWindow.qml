pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Window
import QtQuick.Effects
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording

// A window that draws its own frame, the same on every desktop: rounded
// corners (square with Rounded corners off) and a soft shadow, a strip
// along the top that moves it (a double click maximizes), its buttons at
// the top right, or as traffic lights at the top left on macOS, and a
// resize grip in the shadow margin. Maximized or full screen, the margin
// and corners go. Content goes inside and should leave the top
// titleBarHeight free of controls, since the strip lies over it; controls
// for the strip go in titleContent, which takes the pointer ahead of the
// strip and Tab ahead of the content. While
// Theme is translucent, the frame's paper lets the desktop through, blurred
// by the compositor; on Windows, whose backdrop fills the whole window, DWM
// draws the shadow and corners instead.
Window {
    id: client

    default property alias content: body.data
    property alias titleContent: titleSlot.data
    readonly property bool framed: visibility !== Window.Maximized && visibility !== Window.FullScreen
    readonly property bool _drawsShadow: framed && !(Theme.translucent && Qt.platform.os === "windows")
    readonly property int margin: _drawsShadow ? Theme.windowShadow : 0
    // The window's corner radius, whoever draws it: here, or DWM on Windows.
    readonly property int _windowRadius: framed && Theme.roundedCorners ? Theme.radiusWindow : 0
    // The corner radius drawn here.
    readonly property int cornerRadius: _drawsShadow ? _windowRadius : 0
    readonly property int titleBarHeight: Theme.titleBarHeight

    flags: Qt.Window | Qt.FramelessWindowHint
    color: "transparent"

    function toggleMaximized() { visibility === Window.Maximized ? showNormal() : showMaximized() }

    // What the compositor blurs: the frame, without the shadow margin.
    readonly property var _blur: ({
        area: Theme.translucent ? Qt.rect(margin, margin, width - margin * 2, height - margin * 2) : Qt.rect(0, 0, 0, 0),
        radius: _windowRadius,
        dark: Theme.dark
    })
    on_BlurChanged: Appearance.setBlurBehind(client, _blur.area, _blur.radius, _blur.dark)
    Component.onCompleted: Appearance.setBlurBehind(client, _blur.area, _blur.radius, _blur.dark)

    RectangularShadow {
        visible: client._drawsShadow
        anchors.fill: frame
        radius: frame.radius
        blur: 24
        offset.y: 4
        color: Theme.shadow
    }
    Rectangle {
        id: frame
        anchors.fill: parent
        anchors.margins: client.margin
        radius: client.cornerRadius
        color: Theme.sidePaper

        // Before body, so Tab reaches it first; over the strip, so it
        // takes the pointer first.
        Item {
            id: titleSlot
            z: 1
            width: parent.width
            height: client.titleBarHeight
        }
        Item {
            id: body
            anchors.fill: parent
        }
        // The frame's edge, over the content so nothing paints across it.
        Rectangle {
            anchors.fill: parent
            radius: parent.radius
            color: "transparent"
            border.width: client._drawsShadow ? 1 : 0
            border.color: Theme.sheetBorder
        }

        // The strip that moves the client.
        Item {
            width: parent.width
            height: client.titleBarHeight
            DragHandler {
                target: null
                grabPermissions: PointerHandler.TakeOverForbidden
                onActiveChanged: if (active) client.startSystemMove()
            }
            TapHandler {
                gesturePolicy: TapHandler.DragThreshold
                onDoubleTapped: client.toggleMaximized()
            }
        }

        // macOS's close, minimize and zoom buttons: three lights in macOS's
        // own colours, which show what they do while the pointer is over
        // any of them.
        Row {
            visible: Theme.trafficLights
            x: Theme.trafficLightsInset
            y: (client.titleBarHeight - height) / 2
            spacing: Theme.space2
            HoverHandler { id: lightsHover }
            Light { tint: "#ff5f57"; glyph: "x"; label: Words.shell.close; onClicked: client.close() }
            Light { tint: "#febc2e"; glyph: "minus"; label: Words.shell.minimize; onClicked: client.showMinimized() }
            Light { tint: "#28c840"; glyph: "plus"; label: Words.shell.zoom; onClicked: client.toggleMaximized() }
        }
        // Elsewhere minimize, maximize or restore, and close.
        Row {
            id: windowButtons
            readonly property bool maximized: client.visibility === Window.Maximized
            visible: !Theme.trafficLights
            anchors.right: parent.right
            anchors.rightMargin: Theme.titleBarInset
            y: (client.titleBarHeight - height) / 2
            spacing: 2
            IconButton {
                size: Theme.titleBarButton
                iconName: "minus"
                tooltip: Words.shell.minimize
                focusPolicy: Qt.NoFocus
                onClicked: client.showMinimized()
            }
            IconButton {
                size: Theme.titleBarButton
                iconName: windowButtons.maximized ? "copy" : "square"
                tooltip: windowButtons.maximized ? Words.shell.restore : Words.shell.maximize
                focusPolicy: Qt.NoFocus
                onClicked: client.toggleMaximized()
            }
            IconButton {
                size: Theme.titleBarButton
                iconName: "x"
                tooltip: Words.shell.close
                focusPolicy: Qt.NoFocus
                iconColor: hovered ? Theme.negative : Theme.textSecondary
                onClicked: client.close()
            }
        }
    }

    component Light: Rectangle {
        id: light
        required property color tint
        required property string glyph
        required property string label
        signal clicked()

        width: Theme.trafficLight
        height: width
        radius: width / 2
        color: tap.pressed ? Qt.darker(tint, 1.2) : tint
        border.width: 1
        border.color: Qt.darker(tint, 1.15)
        Accessible.role: Accessible.Button
        Accessible.name: label
        Accessible.onPressAction: clicked()

        Icon {
            anchors.centerIn: parent
            visible: lightsHover.hovered
            name: light.glyph
            size: 8
            color: Qt.rgba(0, 0, 0, 0.55)
        }
        TapHandler { id: tap; onTapped: light.clicked() }
    }

    // The resize grip: the shadow margin along each edge, or without one a
    // strip just inside it, and a little further in at the corners, where
    // the frame is rounded away.
    component Grip: MouseArea {
        property int edges
        acceptedButtons: Qt.LeftButton
        onPressed: Window.window.startSystemResize(edges)
    }
    Item {
        id: grips
        readonly property int edge: client.margin > 0 ? client.margin : Theme.space2
        readonly property int corner: edge + client.cornerRadius
        anchors.fill: parent
        visible: client.framed

        Grip { edges: Qt.TopEdge; cursorShape: Qt.SizeVerCursor
               x: grips.corner; width: grips.width - grips.corner * 2; height: grips.edge }
        Grip { edges: Qt.BottomEdge; cursorShape: Qt.SizeVerCursor
               x: grips.corner; y: grips.height - height; width: grips.width - grips.corner * 2; height: grips.edge }
        Grip { edges: Qt.LeftEdge; cursorShape: Qt.SizeHorCursor
               y: grips.corner; width: grips.edge; height: grips.height - grips.corner * 2 }
        Grip { edges: Qt.RightEdge; cursorShape: Qt.SizeHorCursor
               x: grips.width - width; y: grips.corner; width: grips.edge; height: grips.height - grips.corner * 2 }
        Grip { edges: Qt.TopEdge | Qt.LeftEdge; cursorShape: Qt.SizeFDiagCursor
               width: grips.corner; height: grips.corner }
        Grip { edges: Qt.TopEdge | Qt.RightEdge; cursorShape: Qt.SizeBDiagCursor
               x: grips.width - width; width: grips.corner; height: grips.corner }
        Grip { edges: Qt.BottomEdge | Qt.LeftEdge; cursorShape: Qt.SizeBDiagCursor
               y: grips.height - height; width: grips.corner; height: grips.corner }
        Grip { edges: Qt.BottomEdge | Qt.RightEdge; cursorShape: Qt.SizeFDiagCursor
               x: grips.width - width; y: grips.height - height; width: grips.corner; height: grips.corner }
    }
}
