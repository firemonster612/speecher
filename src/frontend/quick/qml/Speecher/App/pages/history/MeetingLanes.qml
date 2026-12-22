pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import "../meetings/MeetingWords.js" as M

// Who spoke when in a finished meeting: a lane for everyone, the microphone
// first, over the whole of it, with where its audio is while that plays. A
// press picks a time. Whoever has no name yet, or one the person hasn't said is
// right, has a button that asks. Someone has none: they are no one person. Folded away where no line says when it was spoken.
Reveal {
    id: lanes
    objectName: "meetingLanes"

    property var entry: ({})
    signal picked(real ms)

    readonly property var spoken: (entry.lines || []).filter(line => line.startMs >= 0 && line.speaker !== Words.someone)
    // [{ speaker, turns, ms }]
    readonly property var speakers: {
        const found = new Map()
        for (const line of spoken) {
            if (!found.has(line.speaker)) found.set(line.speaker, { speaker: line.speaker, turns: [], ms: 0 })
            const one = found.get(line.speaker)
            one.turns.push(line)
            one.ms += line.endMs - line.startMs
        }
        const all = [...found.values()]
        return all.filter(s => s.speaker === "me").concat(all.filter(s => s.speaker !== "me"))
    }
    readonly property var guesses: Voices.guesses[entry.id] || ({})
    readonly property var asked: speakers.map(s => s.speaker).filter(s => s !== "me" && (M.unnamed(s) || guesses[s]))
    readonly property real spokenMs: speakers.reduce((sum, s) => sum + s.ms, 0)
    readonly property bool playing: History.playing.id === entry.id

    open: spoken.length > 0

    SpeakerPopover { id: who; entryId: lanes.entry.id || 0 }

    Repeater {
        id: all
        model: lanes.speakers.length
        SpeakerLane {
            id: lane
            required property int index
            readonly property var of: lanes.speakers[index] || ({ speaker: "", turns: [], ms: 0 })
            width: lanes.width
            number: index
            speaker: of.speaker
            guess: lanes.guesses[speaker] ?? ""
            turns: of.turns
            toMs: lanes.entry.durationMs || 1
            share: of.ms / Math.max(1, lanes.spokenMs)
            onNameActivated: at => who.ask(at, speaker, lanes.speakers.map(s => s.speaker))
            onPicked: ms => lanes.picked(ms)
            Rectangle {
                visible: lanes.playing
                x: parent.width * (History.playing.positionMs || 0) / lane.toMs
                width: 1
                height: parent.height
                color: Theme.text
            }
        }
    }
    Item {
        readonly property SpeakerLane beside: all.count ? all.itemAt(0) as SpeakerLane : null
        x: beside ? beside.trackX : 0
        width: beside ? beside.trackWidth : 0
        height: start.height + Theme.space2
        Txt { id: start; text: Words.clock(0); variant: "caption"; tone: "tertiary" }
        Txt { anchors.right: parent.right; text: Words.clock(lanes.entry.durationMs || 0); variant: "caption"; tone: "tertiary" }
    }
    Flow {
        x: Theme.rowInset
        width: parent.width - 2 * Theme.rowInset
        visible: lanes.asked.length > 0
        spacing: Theme.space2
        topPadding: Theme.space1
        bottomPadding: Theme.space2
        Repeater {
            model: lanes.asked
            Button {
                id: ask
                required property string modelData
                objectName: "nameSpeaker"
                text: lanes.guesses[modelData] ? M.isThis(lanes.guesses[modelData]) : M.nameThem(modelData)
                iconName: "pencil"
                size: "small"
                onClicked: who.ask(ask, modelData, lanes.speakers.map(s => s.speaker))
            }
        }
    }
}
