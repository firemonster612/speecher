pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import "../history"
import "MeetingWords.js" as T

// A lane for everyone who has spoken in the recording running, the microphone
// first: their name, when they spoke in the last minute, which slides by, and
// their share of all the speech. Whoever talks now is named in stronger ink. A
// side that needs saying (paused, reconnecting, stopped, lost audio) says so in
// its first lane.
Column {
    id: lanes
    objectName: "speakerLanes"

    readonly property int shownMs: 60000
    // The recording's time, read anew for each frame, so the lanes slide evenly.
    property real now: Recording.elapsedMs
    FrameAnimation {
        running: lanes.visible && Theme.movement > 0
        onTriggered: lanes.now = Recording.elapsedMs
    }

    function streamOf(index) { return Recording.streams[Math.min(index, 1)] || ({ state: "recording", lostAudioMs: 0 }) }

    SpeakerPopover { id: who; entryId: Recording.lastEntry }

    topPadding: Theme.space1
    bottomPadding: Theme.space2

    // Counted, so a lane stays the same item as its turns change. The call has
    // one before anyone on it has spoken, for its stream's state.
    Repeater {
        id: all
        model: Math.max(Recording.speakers.length, Recording.streams.length)
        SpeakerLane {
            id: lane
            required property int index
            readonly property var of: Recording.speakers[index]
                || ({ speaker: Recording.streams[index]?.speaker || "", talking: false, share: 0, turns: [] })
            readonly property var stream: lanes.streamOf(index)
            width: lanes.width
            number: index
            speaker: of.speaker
            guess: Voices.guesses[Recording.lastEntry]?.[speaker] ?? ""
            talking: of.talking
            turns: of.turns
            share: of.share
            fromMs: lanes.now - lanes.shownMs
            toMs: lanes.now
            onNameActivated: at => who.ask(at, speaker, Recording.speakers.map(s => s.speaker))
            Rectangle {
                visible: lane.index < 2 && (lane.stream.state !== "recording" || lane.stream.lostAudioMs > 0)
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                width: trouble.width + Theme.space2
                height: parent.height
                color: Theme.raised
                StatusText {
                    id: trouble
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    text: T.streamState(lane.stream)
                    tone: lane.stream.state === "paused" ? "tertiary" : "warning"
                }
            }
        }
    }
    Item {
        readonly property SpeakerLane beside: all.count ? all.itemAt(0) as SpeakerLane : null
        x: beside ? beside.trackX : 0
        width: beside ? beside.trackWidth : 0
        height: ago.height
        Txt { id: ago; text: T.text.minuteAgo; variant: "caption"; tone: "tertiary" }
        Txt { anchors.right: parent.right; text: T.text.now; variant: "caption"; tone: "tertiary" }
    }
}
