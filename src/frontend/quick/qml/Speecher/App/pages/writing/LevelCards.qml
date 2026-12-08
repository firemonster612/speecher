pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme
import Speecher.Controls

// The cleanup level as one choice of cards side by side, each with its help
// and what the sample sentence becomes at that level. options are
// [{ id, label, help, sample }]; it shows currentId and asks for a change
// through activated, as OptionCards does. Left and right arrows move the
// choice.
FocusScope {
    id: root

    property var options: []
    property string currentId
    signal activated(string id)

    readonly property int currentIndex: options.findIndex(o => o.id === currentId)

    implicitHeight: row.height
    activeFocusOnTab: true
    Accessible.role: Accessible.List
    Keys.onLeftPressed: { focusVisible.keyed(); _choose(Math.max(0, currentIndex - 1)) }
    Keys.onRightPressed: { focusVisible.keyed(); _choose(Math.min(options.length - 1, currentIndex + 1)) }
    function _choose(i) { if (i !== currentIndex) activated(options[i].id) }
    FocusVisible { id: focusVisible }

    Row {
        id: row
        width: parent.width
        // Every card as tall as the tallest.
        height: Math.max(...cards.map(c => c.contentHeight)) + 28
        readonly property var cards: Array.from({ length: repeater.count }, (_, i) => repeater.itemAt(i)).filter(c => !!c)
        spacing: Theme.space3
        Repeater {
            id: repeater
            model: root.options
            delegate: ChoiceCard {
                id: card
                required property var modelData
                required property int index
                readonly property real contentHeight: body.implicitHeight

                objectName: "levelCard_" + modelData.id
                width: (row.width - row.spacing * (root.options.length - 1)) / root.options.length
                height: row.height
                selected: index === root.currentIndex
                focused: focusVisible.shown && selected
                Accessible.name: modelData.label
                onActivated: { focusVisible.pointed(); root.forceActiveFocus(); root._choose(index) }

                Column {
                    id: body
                    width: parent.width
                    spacing: Theme.space3
                    Column {
                        width: parent.width
                        spacing: 3
                        Txt { text: card.modelData.label; variant: "heading" }
                        Txt { width: parent.width; text: card.modelData.help; variant: "small"; tone: "secondary"; wrapMode: Text.WordWrap }
                    }
                    Rectangle { width: parent.width; height: 1; color: Theme.rule }
                    Txt {
                        width: parent.width
                        text: card.modelData.sample
                        variant: "transcript"
                        tone: card.modelData.id === "off" ? "secondary" : "primary"
                        wrapMode: Text.WordWrap
                    }
                }
            }
        }
    }
}
