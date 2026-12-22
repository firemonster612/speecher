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

    function ask(at, who, everyone) {
        parent = at
        speaker = who
        others = everyone.filter((name, i) => name !== who && everyone.indexOf(name) === i)
        field.text = M.unnamed(who) ? "" : who
        open()
    }
    function give(name) {
        close()
        if (!History.renameSpeaker(entryId, speaker, name)) Toaster.show(M.text.notNamed)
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
        Column {
            visible: popover.others.length > 0
            width: parent.width
            spacing: Theme.space2
            Txt { text: M.text.samePerson; variant: "small"; tone: "secondary" }
            Flow {
                width: parent.width
                spacing: Theme.space2
                Repeater {
                    model: popover.others
                    Chip {
                        required property string modelData
                        text: M.speakers[modelData] || modelData
                        onClicked: popover.give(modelData)
                    }
                }
            }
        }
    }
}
