pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import "../meetings/MeetingWords.js" as M

// Who is this? A name for someone in a meeting, typed, or picked where they are
// someone who already has lines, which makes the two one.
MenuPopup {
    id: popover
    objectName: "speakerPopover"

    property real entryId: 0
    property string speaker
    // Everyone else in the meeting.
    property var others: []
    // Names said in the meeting, for someone without one.
    property var said: []
    // The one line it was asked at, which can go to someone else alone; or null.
    property var line: null

    function ask(at, who, everyone, onLine) {
        parent = at
        speaker = who
        line = onLine || null
        said = M.unnamed(who) ? History.namesSaid(entryId) : []
        others = everyone.filter((name, i) => name !== who && everyone.indexOf(name) === i)
        field.text = M.unnamed(who) ? "" : who
        open()
    }
    function give(name) {
        close()
        if (!History.renameSpeaker(entryId, speaker, name)) Toaster.show(M.text.notNamed)
    }
    function giveLine(name) {
        close()
        if (!History.giveLine(entryId, line, name)) Toaster.show(M.text.notNamed)
    }

    // Names to pick one from, under what picking does.
    component Names: Column {
        id: choice
        property string title
        property var names: []
        signal picked(string name)
        visible: names.length > 0
        width: parent.width
        spacing: Theme.space2
        Txt { text: choice.title; variant: "small"; tone: "secondary" }
        Flow {
            width: parent.width
            spacing: Theme.space2
            Repeater {
                model: choice.names
                Chip {
                    required property string modelData
                    text: Words.speaker(modelData)
                    onClicked: choice.picked(modelData)
                }
            }
        }
    }

    align: "left"
    width: 300
    padding: Theme.space4
    focus: true
    onOpened: field.forceActiveFocus()

    contentItem: Column {
        spacing: Theme.space3
        Txt {
            width: parent.width
            text: M.whoIs(popover.speaker)
            variant: "label"
            strong: true
            wrapMode: Text.Wrap
        }
        Row {
            width: parent.width
            spacing: Theme.space2
            TextField {
                id: field
                objectName: "speakerField"
                width: parent.width - save.width - parent.spacing
                placeholderText: M.text.theirName
                Accessible.name: M.text.theirName
                onAccepted: if (save.enabled) popover.give(text)
            }
            Button {
                id: save
                objectName: "speakerSave"
                text: Words.save
                variant: "primary"
                enabled: field.text.trim().length > 0
                onClicked: popover.give(field.text)
            }
        }
        Names { objectName: "namesSaid"; title: M.text.namesSaid; names: popover.said; onPicked: name => popover.give(name) }
        Names { title: M.text.samePerson; names: popover.others; onPicked: name => popover.give(name) }
        Names {
            objectName: "lineSaidBy"
            title: M.text.onlyThisLine
            names: popover.line ? popover.others : []
            onPicked: name => popover.giveLine(name)
        }
    }
}
