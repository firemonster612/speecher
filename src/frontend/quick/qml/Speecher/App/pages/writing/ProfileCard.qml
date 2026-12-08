pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Shapes
import Speecher.Theme
import Speecher.Controls
import "WritingWords.js" as T

// One Writing Profile as a card on Writing: its name, a tag while every
// other app writes with it, its level and tone, and where it's used, as many
// names as fit on one line and the rest counted. Pressing it opens the
// profile; the open one is selected, as a list's open row is, with no check.
// Without a name it is the dashed card that adds one.
Rectangle {
    id: card

    property string name
    property string tag
    property string line
    // The Apps' and App Types' names that write with it.
    property var users: []
    property bool selected: false
    // The card that adds a profile: dashed, with a plus, its name and line
    // saying what pressing it does.
    property bool adds: false
    signal clicked()

    // As many names as fit beside "Used in", the rest counted.
    readonly property int shownUsers: {
        for (let n = users.length; n > 1; --n)
            if (fit.advanceWidth(T.usedIn(users, n)) <= usedLine.width) return n
        return Math.min(1, users.length)
    }

    implicitHeight: Math.max(84, words.implicitHeight + Theme.space4 * 2)
    radius: Theme.radiusLarge
    color: selected ? Theme.accentSoft : tap.pressed ? Theme.fillStrong : hover.hovered ? Theme.fill
         : adds ? "transparent" : Theme.raised
    border.width: adds ? 0 : 1
    border.color: selected ? Theme.accent : hover.hovered ? Theme.borderStrong : Theme.border
    Behavior on color { EaseColor {} }
    Behavior on border.color { EaseColor {} }
    activeFocusOnTab: true
    Accessible.role: Accessible.Button
    Accessible.name: name
    Accessible.description: [line, usedLine.text].join(". ")
    Accessible.selected: selected
    Accessible.onPressAction: clicked()
    Keys.onReturnPressed: { focusVisible.keyed(); clicked() }
    Keys.onSpacePressed: { focusVisible.keyed(); clicked() }
    FocusVisible { id: focusVisible }
    FocusRing { target: card; shown: focusVisible.shown }

    Shape {
        visible: card.adds
        anchors.fill: parent
        preferredRendererType: Shape.CurveRenderer
        ShapePath {
            strokeColor: hover.hovered ? Theme.borderStrong : Theme.border
            strokeWidth: 1.5
            strokeStyle: ShapePath.DashLine
            dashPattern: [4, 3]
            fillColor: "transparent"
            Behavior on strokeColor { EaseColor {} }
            PathRectangle { x: 0.75; y: 0.75; width: card.width - 1.5; height: card.height - 1.5; radius: Theme.radiusLarge }
        }
    }

    FontMetrics { id: fit; font: usedLine.font }

    Row {
        visible: card.adds
        anchors.verticalCenter: parent.verticalCenter
        x: Theme.space4
        spacing: Theme.space3
        Icon { name: "plus"; size: 18; color: Theme.textSecondary; anchors.verticalCenter: parent.verticalCenter }
        Column {
            spacing: 3
            Txt { text: card.name; variant: "label"; strong: true }
            Txt { text: card.line; variant: "small"; tone: "secondary" }
        }
    }

    Column {
        id: words
        visible: !card.adds
        x: Theme.space4
        y: Theme.space4
        width: parent.width - Theme.space4 * 2
        spacing: 3
        Item {
            width: parent.width
            height: Math.max(title.implicitHeight, badge.height)
            Txt {
                id: title
                width: parent.width - (badge.visible ? badge.width + Theme.space2 : 0)
                anchors.verticalCenter: parent.verticalCenter
                text: card.name
                variant: "label"
                strong: true
                elide: Text.ElideRight
            }
            Badge {
                id: badge
                visible: card.tag.length > 0
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                text: card.tag
            }
        }
        Txt { width: parent.width; text: card.line; variant: "small"; elide: Text.ElideRight }
        Txt {
            id: usedLine
            width: parent.width
            text: T.usedIn(card.users, card.shownUsers)
            variant: "small"
            tone: "secondary"
            elide: Text.ElideRight
        }
    }

    HoverHandler { id: hover; cursorShape: Qt.PointingHandCursor }
    TapHandler { id: tap; onTapped: { focusVisible.pointed(); card.forceActiveFocus(); card.clicked() } }
}
