pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import "../meetings/MeetingWords.js" as M

// Who is this? A name for someone in a meeting, typed, or picked where they are
// someone who already has lines, which makes the two one. Someone who sounds
// like a person Speecher knows, or was named for it, is asked about first.
MenuPopup {
    id: popover
    objectName: "speakerPopover"

    property real entryId: 0
    property string speaker
    readonly property string guess: Voices.guesses[entryId]?.[speaker] ?? ""
    // Someone is no one person, so only the line they said gets a name.
    readonly property bool unsure: speaker === Words.someone
    // Everyone else in the meeting.
    property var others: []
    // Names said in the meeting, for someone without one.
    property var said: []
    // The one line it was asked at, which can go to someone else alone; or null.
    property var line: null

    function ask(at, who, everyone, onLine) {
        parent = at
        line = onLine || null
        askOf(who)
        others = everyone.filter((name, i) => name !== who && name !== Words.someone && everyone.indexOf(name) === i)
        remember.checked = Voices.on
        open()
    }
    function askOf(who) {
        speaker = who
        said = M.unnamed(who) ? History.namesSaid(entryId) : []
        field.text = M.unnamed(who) ? "" : who
    }
    function decline() {
        line = null
        askOf(Voices.decline(entryId, speaker))
    }
    function give(name) {
        if (unsure) return giveLine(name)
        close()
        if (!History.renameSpeaker(entryId, speaker, name, remember.checked)) Toaster.show(M.text.notNamed)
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
            text: popover.guess ? M.isThis(popover.guess) : M.whoIs(popover.speaker)
            variant: "label"
            strong: true
            wrapMode: Text.Wrap
        }
        Row {
            visible: popover.guess.length > 0
            spacing: Theme.space2
            Button { objectName: "guessYes"; text: M.text.yes; variant: "primary"; onClicked: popover.give(popover.guess) }
            Button { objectName: "guessNo"; text: M.text.no; onClicked: popover.decline() }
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
                variant: popover.guess ? "secondary" : "primary"
                enabled: field.text.trim().length > 0
                onClicked: popover.give(field.text)
            }
        }
        CheckBox { id: remember; objectName: "rememberVoice"; visible: Voices.on && !popover.unsure; text: M.text.rememberVoice }
        Names { objectName: "namesSaid"; title: M.text.namesSaid; names: popover.said; onPicked: name => popover.give(name) }
        Names { title: M.text.samePerson; names: popover.unsure ? [] : popover.others; onPicked: name => popover.give(name) }
        Names {
            objectName: "lineSaidBy"
            title: M.text.onlyThisLine
            names: popover.line ? popover.others : []
            onPicked: name => popover.giveLine(name)
        }
    }
}
