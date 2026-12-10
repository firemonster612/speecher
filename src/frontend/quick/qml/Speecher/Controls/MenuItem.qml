import QtQuick
import QtQuick.Templates as T
import Speecher.Theme

// One entry in a menu, a Select or a LanguagePopover: an optional icon, or a
// language's flag (flagCode), the label with an optional badge, a line of
// help, and a check when it is the current one. ruled draws a rule above it,
// parting it from the entries before.
T.ItemDelegate {
    id: item

    property string iconName
    property string flagCode
    property string help
    property string badge
    property bool current: false
    property bool ruled: false
    readonly property int _ruleGap: ruled ? 9 : 0

    readonly property bool _leads: iconName.length > 0 || flagCode.length > 0
    implicitWidth: leftPadding + rightPadding + (_leads ? 24 : 0) + labelText.implicitWidth + (badgeTag.visible ? badgeTag.implicitWidth + 6 : 0) + 24
    implicitHeight: Math.max(34, textColumn.implicitHeight + 14) + _ruleGap
    topInset: _ruleGap
    topPadding: _ruleGap
    leftPadding: 10
    rightPadding: 10
    hoverEnabled: true
    opacity: enabled ? 1 : Theme.disabledOpacity
    Behavior on opacity { Ease {} }
    Accessible.role: Accessible.MenuItem
    Accessible.checked: current

    background: Rectangle {
        radius: Theme.radiusLarge - Theme.menuInset
        color: item.down ? Theme.fillStrong : item.highlighted || item.hovered ? Theme.fill : "transparent"
        Behavior on color { EaseColor {} }
    }
    Rectangle {
        visible: item.ruled
        y: 4
        x: 6
        width: item.width - 12
        height: 1
        color: Theme.rule
    }
    contentItem: Item {
        Icon {
            id: glyph
            visible: item.iconName.length > 0
            anchors.verticalCenter: parent.verticalCenter
            name: item.iconName
            size: 15
        }
        Flag {
            visible: !glyph.visible && item.flagCode.length > 0
            anchors.verticalCenter: parent.verticalCenter
            code: item.flagCode
            size: 16
        }
        Column {
            id: textColumn
            x: item._leads ? 24 : 0
            width: parent.width - x - 24
            anchors.verticalCenter: parent.verticalCenter
            spacing: 2
            // A label longer than the menu ends in an ellipsis before the
            // badge and the check rather than running under them.
            Row {
                id: labelRow
                spacing: 6
                Txt {
                    id: labelText
                    text: item.text
                    variant: "label"
                    width: Math.min(implicitWidth, textColumn.width - (badgeTag.visible ? badgeTag.width + labelRow.spacing : 0))
                    elide: Text.ElideRight
                }
                Badge { id: badgeTag; visible: item.badge.length > 0; text: item.badge; anchors.verticalCenter: parent.verticalCenter }
            }
            Txt {
                visible: item.help.length > 0
                text: item.help
                variant: "small"
                tone: "secondary"
                width: Math.min(implicitWidth, parent.width)
                wrapMode: Text.WordWrap
            }
        }
        Icon {
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            name: "check"
            size: 15
            color: Theme.accent
            opacity: item.current ? 1 : 0
            scale: item.current ? 1 : Theme.motionScale(0.4)
            Behavior on opacity { Ease { duration: Theme.fast } }
            Behavior on scale { Ease { duration: Theme.slow; curve: Theme.springy } }
        }
    }
}
