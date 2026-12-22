pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Effects
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording

// The recording pill: while a meeting is recorded and no dictation is up, a
// small pill at the popup's place says who is talking and what was last said,
// with the time and a round Stop. It opens upward to the last lines with Copy
// path, Pause and the way to Meetings. Connecting… while it starts, a warning
// dot while a stream needs attention, the wait for the last words, then Saved
// with Copy path and Open for a few seconds, which wait while the pointer rests
// on it. Hidden, it stays away until the next recording. It words itself (t).
Item {
    id: pill

    // The popup may show it: no dictation is up.
    property bool allowed: false
    readonly property bool wanted: Settings.values.recordingPill !== false
    onWantedChanged: hidden = false
    readonly property string phase: Recording.state
    // For a while after a recording stops.
    property bool saved: false
    // Nothing runs, so it says Saved, also while it fades out.
    readonly property bool over: phase === "off"
    // Opened to the last lines.
    property bool open: false
    property bool hidden: false
    readonly property bool shown: allowed && wanted && !hidden && (!over || saved)
    readonly property bool attention: Recording.streams.some(s => s.state === "reconnecting" || s.state === "stopped")
    // Faded out, so the window carrying it can go.
    readonly property bool empty: !shown && body.opacity === 0
    readonly property alias shadow: shadow

    readonly property var t: ({
        connecting: "Connecting…",
        finishing: "Writing down the last words…",
        saved: "Saved",
        listening: "Listening…",
        paused: "Paused",
        callAudioStopped: "Call audio stopped",
        meeting: "Meeting",
        showLines: "Show the conversation",
        showLess: "Show less",
        copyPath: "Copy path",
        pause: "Pause",
        resume: "Resume",
        stop: "Stop",
        hide: "Hide for this meeting",
        open: "Open"
    })

    // The last lines written, and who is heard: whoever talks now, or else
    // whoever was written last.
    property var _lines: Recording.lines.slice(-3)
    readonly property var _last: _lines[_lines.length - 1]
    function nameOf(speaker) { return Words.speaker(speaker, Voices.guesses[Recording.lastEntry]?.[speaker]) }
    readonly property string who: (Recording.speakers.find(s => s.talking) || _last || {}).speaker || ""
    Connections {
        target: Recording
        function onLineAdded() { pill._lines = Recording.lines.slice(-3) }
        function onSpeakerRenamed() { pill._lines = Recording.lines.slice(-3) }
    }

    property string _phase: phase
    onPhaseChanged: {
        saved = _phase === "stopping" && phase === "off"
        if (_phase === "off") hidden = false
        if (phase === "starting") _lines = Recording.lines.slice(-3)
        if (phase !== "recording") open = false
        _phase = phase
    }
    Timer {
        // Long enough to reach its buttons; real time, so not a Theme duration.
        interval: 8000
        running: pill.saved && !hover.hovered
        onTriggered: pill.saved = false
    }

    readonly property int barHeight: 40
    readonly property real _wanted: phase === "recording" ? (open ? 460 : 400)
                                                          : 16 + state.implicitWidth + (actions.implicitWidth > 0 ? actions.implicitWidth + 24 : 16)
    implicitWidth: _wanted
    implicitHeight: barHeight + conversation.height
    Behavior on implicitWidth { enabled: pill.shown; Ease { duration: Theme.slow } }

    Item {
        id: body
        anchors.fill: parent
        opacity: pill.shown ? 1 : 0
        scale: pill.shown ? 1 : Theme.motionScale(0.9)
        transformOrigin: Item.Bottom
        Behavior on opacity { Ease { duration: Theme.base } }
        Behavior on scale { Ease { duration: pill.shown ? Theme.slow : Theme.base; curve: pill.shown ? Theme.springy : Theme.easeIn } }
        HoverHandler { id: hover }

        RectangularShadow {
            id: shadow
            anchors.fill: shell
            radius: shell.radius
            blur: 24
            spread: -4
            offset.y: 8
            color: Theme.shadow
        }
        Rectangle {
            id: shell
            anchors.fill: parent
            radius: pill.barHeight / 2
            color: Theme.sheet
            border.width: 1
            border.color: Theme.borderStrong
        }

        Reveal {
            id: conversation
            objectName: "pillConversation"
            open: pill.open
            width: parent.width
            Item {
                width: conversation.width
                implicitHeight: 48
                Txt {
                    anchors.left: parent.left
                    anchors.leftMargin: 18
                    anchors.right: toMain.left
                    anchors.rightMargin: Theme.space3
                    anchors.verticalCenter: parent.verticalCenter
                    text: Recording.title || pill.t.meeting
                    variant: "label"
                    strong: true
                    elide: Text.ElideRight
                }
                Button {
                    id: toMain
                    objectName: "pillOpenMeetings"
                    anchors.right: parent.right
                    anchors.rightMargin: 12
                    anchors.verticalCenter: parent.verticalCenter
                    text: pill.t.open
                    iconName: "external-link"
                    size: "small"
                    onClicked: Navigation.openInMain("meetings")
                }
            }
            Column {
                x: 18
                width: conversation.width - 36
                spacing: Theme.space2
                bottomPadding: Theme.space2
                Repeater {
                    model: pill._lines.length
                    Item {
                        id: line
                        required property int index
                        readonly property var said: pill._lines[index] || ({ speaker: "", text: "" })
                        width: parent.width
                        height: words.height
                        Txt {
                            id: speaker
                            width: 84
                            text: pill.nameOf(line.said.speaker)
                            variant: "small"
                            tone: "secondary"
                            elide: Text.ElideRight
                        }
                        Txt {
                            id: words
                            objectName: "pillLine"
                            anchors.left: speaker.right
                            anchors.leftMargin: Theme.space2
                            anchors.right: parent.right
                            text: line.said.text
                            variant: "small"
                            wrapMode: Text.WordWrap
                            maximumLineCount: 2
                            elide: Text.ElideRight
                        }
                    }
                }
                Txt {
                    visible: pill._lines.length === 0
                    text: pill.t.listening
                    variant: "small"
                    tone: "secondary"
                }
            }
        }

        Item {
            id: bar
            width: parent.width
            height: pill.barHeight
            anchors.bottom: parent.bottom

            Row {
                id: state
                x: 16
                spacing: 10
                anchors.verticalCenter: parent.verticalCenter
                Item {
                    width: 12
                    height: 12
                    anchors.verticalCenter: parent.verticalCenter
                    Spinner { anchors.centerIn: parent; size: 12; opacity: pill.phase === "starting" || pill.phase === "stopping" ? 1 : 0 }
                    StatusDot {
                        anchors.centerIn: parent
                        color: pill.attention ? Theme.warning : pill.over ? Theme.positive
                            : Recording.paused ? Theme.textTertiary : Theme.negative
                        pulse: pill.phase === "recording" && !pill.attention && !Recording.paused
                        opacity: pill.phase === "recording" || pill.over ? 1 : 0
                    }
                }
                MorphText {
                    objectName: "recordingPillText"
                    text: pill.over ? pill.t.saved
                        : pill.phase === "starting" ? pill.t.connecting
                        : pill.phase === "stopping" ? pill.t.finishing
                        : Words.clock(Recording.elapsedMs)
                    variant: "label"
                    strong: true
                    anchors.verticalCenter: parent.verticalCenter
                }
            }
            // Who is talking and the end of what was last written of them.
            Item {
                visible: pill.phase === "recording" && !pill.open
                anchors.left: state.right
                anchors.leftMargin: 12
                anchors.right: actions.left
                anchors.rightMargin: 12
                height: parent.height
                Txt {
                    id: name
                    objectName: "pillSpeaker"
                    anchors.verticalCenter: parent.verticalCenter
                    width: Math.min(implicitWidth, parent.width / 2)
                    text: pill.attention ? pill.t.callAudioStopped : Recording.paused ? pill.t.paused
                        : pill.who ? pill.nameOf(pill.who) : pill.t.listening
                    variant: "small"
                    strong: !!pill.who && !Recording.paused && !pill.attention
                    tone: strong ? "primary" : "secondary"
                    elide: Text.ElideRight
                }
                Txt {
                    objectName: "pillWords"
                    visible: name.strong && pill._last?.speaker === pill.who
                    anchors.left: name.right
                    anchors.leftMargin: Theme.space2
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    text: pill._last?.text || ""
                    variant: "small"
                    tone: "secondary"
                    elide: Text.ElideLeft
                }
                TapHandler { onTapped: pill.open = true }
            }
            Row {
                id: actions
                anchors.right: parent.right
                anchors.rightMargin: 8
                anchors.verticalCenter: parent.verticalCenter
                spacing: 6
                CopyButton {
                    objectName: "pillCopyPath"
                    visible: pill.over || pill.open
                    text: pill.t.copyPath
                    copiedText: Words.copied
                    size: "small"
                    anchors.verticalCenter: parent.verticalCenter
                    onCopied: History.copyPath(Recording.lastEntry)
                }
                Button {
                    visible: pill.over
                    text: pill.t.open
                    size: "small"
                    anchors.verticalCenter: parent.verticalCenter
                    onClicked: Navigation.openInMain("meetings", "meeting:" + Recording.lastEntry)
                }
                Button {
                    objectName: "pillPause"
                    visible: pill.open
                    text: Recording.paused ? pill.t.resume : pill.t.pause
                    iconName: Recording.paused ? "play" : "pause"
                    size: "small"
                    anchors.verticalCenter: parent.verticalCenter
                    onClicked: Recording.paused = !Recording.paused
                }
                CircleButton {
                    objectName: "pillExpand"
                    visible: pill.phase === "recording"
                    size: 26
                    iconName: pill.open ? "chevron-down" : "chevron-up"
                    tooltip: pill.open ? pill.t.showLess : pill.t.showLines
                    anchors.verticalCenter: parent.verticalCenter
                    onClicked: pill.open = !pill.open
                }
                CircleButton {
                    objectName: "pillHide"
                    visible: pill.phase === "recording"
                    size: 26
                    iconName: "eye-off"
                    tooltip: pill.t.hide
                    anchors.verticalCenter: parent.verticalCenter
                    onClicked: pill.hidden = true
                }
                CircleButton {
                    objectName: "pillStop"
                    visible: pill.phase === "recording"
                    size: 26
                    iconName: "square"
                    tooltip: pill.t.stop
                    anchors.verticalCenter: parent.verticalCenter
                    onClicked: Recording.stop()
                }
            }
        }
    }
}
