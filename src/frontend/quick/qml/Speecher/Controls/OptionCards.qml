pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme

// A choice laid out as cards side by side, each as tall as the tallest,
// with a title and a line of help, under an icon when the option has one.
// An option with a sample shows it under a rule, as a transcript: what the
// choice makes of the same words, in its sampleTone ("primary" unless
// given). options are [{ id, label, help, icon, sample, sampleTone }]. The
// chosen card gets the pencil outline and a check. Left and right arrows
// move the choice. It shows currentId and only asks for a change through
// activated: the caller sets currentId.
FocusScope {
    id: root

    property var options: []
    property string currentId: options.length ? options[0].id : ""
    signal activated(string id)

    readonly property int currentIndex: Math.max(0, options.findIndex(o => o.id === currentId))

    implicitWidth: 520
    implicitHeight: row.height
    opacity: enabled ? 1 : Theme.disabledOpacity
    Behavior on opacity { Ease {} }
    activeFocusOnTab: true
    Accessible.role: Accessible.List
    Keys.onLeftPressed: { focusVisible.keyed(); _choose(Math.max(0, currentIndex - 1)) }
    Keys.onRightPressed: { focusVisible.keyed(); _choose(Math.min(options.length - 1, currentIndex + 1)) }
    function _choose(i) { if (i !== currentIndex) activated(options[i].id) }
    FocusVisible { id: focusVisible }

    Row {
        id: row
        width: parent.width
        readonly property var cards: Array.from({ length: repeater.count }, (_, i) => repeater.itemAt(i)).filter(c => !!c)
        height: Math.max(100, ...cards.map(c => c.contentHeight + c.padding * 2))
        spacing: Theme.space3
        Repeater {
            id: repeater
            model: root.options
            delegate: ChoiceCard {
                id: card
                required property var modelData
                required property int index
                readonly property real contentHeight: body.implicitHeight

                objectName: "optionCard_" + modelData.id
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
                        spacing: 10
                        Icon {
                            visible: !!card.modelData.icon
                            name: card.modelData.icon || ""
                            size: 18
                            color: card.selected ? Theme.accent : Theme.textSecondary
                        }
                        Column {
                            width: parent.width
                            spacing: 3
                            Txt { text: card.modelData.label; variant: card.modelData.icon ? "label" : "heading" }
                            Txt { text: card.modelData.help || ""; variant: "small"; tone: "secondary"; width: parent.width; wrapMode: Text.WordWrap }
                        }
                    }
                    Rectangle { visible: card.modelData.sample !== undefined; width: parent.width; height: 1; color: Theme.rule }
                    Txt {
                        visible: card.modelData.sample !== undefined
                        width: parent.width
                        text: card.modelData.sample || ""
                        variant: "transcript"
                        tone: card.modelData.sampleTone || "primary"
                        wrapMode: Text.WordWrap
                    }
                }
            }
        }
    }
}
