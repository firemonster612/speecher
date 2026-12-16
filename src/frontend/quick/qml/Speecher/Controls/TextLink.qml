import QtQuick
import Speecher.Theme

// A pencil link in or beside a line of text, with an optional icon before
// it: underlined under the pointer, darker while pressed, and a link to the
// keyboard too (Tab reaches it, Return or Space follows it). A quiet link
// is in secondary ink that darkens under the pointer, for a page's path in
// its title, where a heading would read as one word in pencil. It is as
// wide as its text up to maximumWidth; past it the text wraps beside the
// icon.
Item {
    id: link

    property string text
    property string iconName
    property string variant: "small"
    property bool quiet: false
    // 0 for no limit.
    property real maximumWidth: 0
    signal activated()

    readonly property color _ink: quiet ? (hover.hovered || tap.pressed ? Theme.text : Theme.textSecondary)
                                        : tap.pressed ? Theme.accentHover : Theme.accent

    implicitWidth: row.implicitWidth
    implicitHeight: row.implicitHeight
    opacity: enabled ? 1 : Theme.disabledOpacity
    Behavior on opacity { Ease {} }
    activeFocusOnTab: true
    Accessible.role: Accessible.Link
    Accessible.name: text
    Accessible.onPressAction: activated()
    Keys.onReturnPressed: { focusVisible.keyed(); activated() }
    Keys.onSpacePressed: { focusVisible.keyed(); activated() }
    FocusVisible { id: focusVisible }

    Row {
        id: row
        spacing: Theme.space2
        // Both centred on the first line.
        readonly property real _lineHeight: label.contentHeight / Math.max(1, label.lineCount)
        Icon {
            id: icon
            visible: link.iconName.length > 0
            name: link.iconName
            size: 15
            color: link._ink
            y: Math.max(0, (row._lineHeight - height) / 2)
        }
        Txt {
            id: label
            width: link.maximumWidth > 0 ? Math.min(implicitWidth, link.maximumWidth - x) : implicitWidth
            text: link.text
            variant: link.variant
            color: link._ink
            font.underline: hover.hovered
            wrapMode: Text.Wrap
            y: icon.visible ? Math.max(0, (icon.height - row._lineHeight) / 2) : 0
        }
    }
    FocusRing { target: link; shown: focusVisible.shown; targetRadius: Theme.radiusSmall }

    HoverHandler { id: hover; cursorShape: Qt.PointingHandCursor }
    TapHandler { id: tap; onTapped: { focusVisible.pointed(); link.activated() } }
}
