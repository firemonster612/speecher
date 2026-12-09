pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Shapes
import Speecher.Theme
import "icons.js" as Icons
import "brands.js" as Brands

// A Lucide icon by name, drawn from the bundled icon font, or a company's
// mark (brands.js: openai, claude, the cloud speech services' companies)
// drawn as shapes, or painted on a Canvas under Qt's software renderer, so
// either takes any colour and animates like text.
Item {
    id: icon
    property string name
    property int size: 16
    property color color: Theme.textSecondary

    readonly property var _brand: Brands.paths[name] || []

    width: size
    height: size
    Accessible.ignored: true

    Behavior on color { EaseColor {} }

    Text {
        visible: !icon._brand.length
        anchors.fill: parent
        color: icon.color
        text: Icons.codes[icon.name] !== undefined ? String.fromCodePoint(Icons.codes[icon.name]) : ""
        font.family: Theme.iconFamily
        font.pixelSize: icon.size
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
    }
    // A mark fills its whole box where a Lucide glyph keeps a margin, so it
    // is drawn a little smaller to sit at the same weight. Each of its parts
    // is a shape of its own, so where parts overlap they draw as one.
    Loader {
        active: icon._brand.length > 0
        anchors.centerIn: parent
        // Qt's software renderer draws a Shape that lies wholly outside a
        // clip as if nothing clipped it, so a mark scrolled out of a list
        // would show past the list's edge. There a mark is painted instead,
        // which clips as text does.
        sourceComponent: icon.GraphicsInfo.api === GraphicsInfo.Software ? painted : shapes
    }
    Component {
        id: shapes
        Item {
            width: 24
            height: 24
            scale: icon.size * 0.86 / 24
            Repeater {
                model: icon._brand
                Shape {
                    id: part
                    required property string modelData
                    anchors.fill: parent
                    preferredRendererType: Shape.CurveRenderer
                    ShapePath {
                        fillColor: icon.color
                        strokeColor: "transparent"
                        fillRule: ShapePath.WindingFill
                        PathSvg { path: part.modelData }
                    }
                }
            }
        }
    }
    Component {
        id: painted
        Canvas {
            width: icon.size
            height: icon.size
            readonly property color fill: icon.color
            readonly property var parts: icon._brand
            onFillChanged: requestPaint()
            onPartsChanged: requestPaint()
            onPaint: {
                const ctx = getContext("2d")
                ctx.reset()
                ctx.fillStyle = fill
                ctx.translate(icon.size * 0.07, icon.size * 0.07)
                ctx.scale(icon.size * 0.86 / 24, icon.size * 0.86 / 24)
                for (const part of parts) {
                    ctx.path = part
                    ctx.fill()
                }
            }
        }
    }
}
