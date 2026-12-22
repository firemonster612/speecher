pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Wording

// One speaker's lane: their name, when they spoke between fromMs and toMs,
// and their share of all the speech. What needs saying of them goes over the
// lane's end.
Item {
    id: lane

    property int number
    property string speaker
    property alias guess: name.guess
    property bool talking: false
    property var turns: []
    property real fromMs: 0
    property real toMs: 1
    property real share: 0
    default property alias over: notes.data
    // What keeps clear of the lane, for something beside it.
    readonly property int trackX: track.x
    readonly property int trackWidth: track.width
    signal nameActivated(Item at)
    // A press on the lane, at that time.
    signal picked(real ms)

    height: 34
    SpeakerName {
        id: name
        objectName: "laneName"
        x: Theme.rowInset
        width: 132
        anchors.verticalCenter: parent.verticalCenter
        speaker: lane.speaker
        pencil: true
        onActivated: lane.nameActivated(name)
        strong: lane.talking
        tone: lane.talking ? "primary" : "secondary"
    }
    Item {
        id: track
        readonly property real perMs: width / Math.max(1, lane.toMs - lane.fromMs)
        anchors.left: name.right
        anchors.leftMargin: Theme.space3
        anchors.right: percent.left
        anchors.rightMargin: Theme.space3
        height: parent.height
        clip: true
        TapHandler { onTapped: point => lane.picked(lane.fromMs + point.position.x / track.perMs) }
        Rectangle { width: parent.width; height: 1; anchors.verticalCenter: parent.verticalCenter; color: Theme.rule }
        Repeater {
            model: lane.turns.length
            Rectangle {
                required property int index
                readonly property var turn: lane.turns[index] || ({ startMs: 0, endMs: 0 })
                // Someone still talking reaches now.
                readonly property bool going: lane.talking && index === lane.turns.length - 1
                x: (turn.startMs - lane.fromMs) * track.perMs
                width: Math.max(3, ((going ? lane.toMs : turn.endMs) - turn.startMs) * track.perMs)
                height: 14
                radius: 3
                y: (track.height - height) / 2
                color: Theme.speakerInk(lane.number)
            }
        }
        Item { id: notes; anchors.fill: parent }
    }
    Txt {
        id: percent
        anchors.right: parent.right
        anchors.rightMargin: Theme.rowInset
        anchors.verticalCenter: parent.verticalCenter
        width: 40
        horizontalAlignment: Text.AlignRight
        text: Words.percent(lane.share)
        variant: "small"
        tone: "tertiary"
    }
}
