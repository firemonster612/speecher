pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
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

    readonly property int nameWidth: 132
    readonly property int shareWidth: 40
    readonly property int shownMs: 60000
    // Slides between the clock's ticks.
    property real now: Recording.elapsedMs
    Behavior on now { Ease { duration: Theme.ms(1000); curve: [0, 0, 1, 1, 1, 1] } }

    function streamOf(index) { return Recording.streams[Math.min(index, 1)] || ({ state: "recording", lostAudioMs: 0 }) }

    SpeakerPopover { id: who; entryId: Recording.lastEntry }

    topPadding: Theme.space1
    bottomPadding: Theme.space2

    // Counted, so a lane stays the same item as its turns change. The call has
    // one before anyone on it has spoken, for its stream's state.
    Repeater {
        model: Math.max(Recording.speakers.length, Recording.streams.length)
        Item {
            id: lane
            required property int index
            readonly property var speaker: Recording.speakers[index]
                || ({ speaker: Recording.streams[index]?.speaker || "", talking: false, share: 0, turns: [] })
            readonly property var stream: lanes.streamOf(index)
            readonly property bool troubled: index < 2 && (stream.state !== "recording" || stream.lostAudioMs > 0)
            width: lanes.width
            height: 34
            SpeakerName {
                id: name
                objectName: "laneName"
                x: Theme.rowInset
                width: lanes.nameWidth
                anchors.verticalCenter: parent.verticalCenter
                speaker: lane.speaker.speaker
                onActivated: who.ask(name, speaker, Recording.speakers.map(s => s.speaker))
                strong: lane.speaker.talking
                tone: lane.speaker.talking ? "primary" : "secondary"
            }
            Item {
                id: track
                anchors.left: name.right
                anchors.leftMargin: Theme.space3
                anchors.right: share.left
                anchors.rightMargin: Theme.space3
                height: parent.height
                clip: true
                Rectangle { width: parent.width; height: 1; anchors.verticalCenter: parent.verticalCenter; color: Theme.rule }
                Repeater {
                    model: lane.speaker.turns.length
                    Rectangle {
                        required property int index
                        readonly property var turn: lane.speaker.turns[index] || ({ startMs: 0, endMs: 0 })
                        // Someone still talking reaches now.
                        readonly property bool going: lane.speaker.talking && index === lane.speaker.turns.length - 1
                        x: track.width * (1 - (lanes.now - turn.startMs) / lanes.shownMs)
                        width: Math.max(3, track.width * ((going ? lanes.now : turn.endMs) - turn.startMs) / lanes.shownMs)
                        height: 14
                        radius: 3
                        y: (track.height - height) / 2
                        color: Theme.speakerInk(lane.index)
                    }
                }
                Rectangle {
                    visible: lane.troubled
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
            Txt {
                id: share
                anchors.right: parent.right
                anchors.rightMargin: Theme.rowInset
                anchors.verticalCenter: parent.verticalCenter
                width: lanes.shareWidth
                horizontalAlignment: Text.AlignRight
                text: Words.percent(lane.speaker.share)
                variant: "small"
                tone: "tertiary"
            }
        }
    }
    Item {
        x: Theme.rowInset + lanes.nameWidth + Theme.space3
        width: parent.width - x - Theme.space3 - lanes.shareWidth - Theme.rowInset
        height: ago.height
        Txt { id: ago; text: T.text.minuteAgo; variant: "caption"; tone: "tertiary" }
        Txt { anchors.right: parent.right; text: T.text.now; variant: "caption"; tone: "tertiary" }
    }
}
