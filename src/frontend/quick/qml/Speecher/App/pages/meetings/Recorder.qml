pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import Speecher.App
import "../history"
import "MeetingWords.js" as T

// The recorder at the top of Meetings. Idle: a name, Record and what it
// will do, then each thing in its way with its own fix, whether or not
// setup has finished: the microphone, a speech service that can record,
// and setup itself, which Record waits for. The service's sign-in shows
// under Run with, as on Transcribe files. Running: the status line with the
// time and what it started with, a lane for everyone who speaks, the problems core reports, and Cancel while it connects, then
// Stop, which reads Finishing… while the last lines are written. A start
// that failed says why under it.
Section {
    id: recorder
    objectName: "recorder"

    readonly property var t: T.text
    readonly property string phase: Recording.state
    readonly property bool idle: phase === "off"
    // The call going on, { app, name, startedAt }, or empty.
    readonly property var call: Recording.call
    readonly property string missing: MeetingModels.missing(MeetingModels.during)
    readonly property bool canRecord: Recording.refusal.length === 0 && missing === ""
    // Why Record is off, the most specific reason first.
    readonly property string blocker: Recording.refusal
    // The microphone's access, then whether there is one, as Home says it.
    readonly property var access: Health.find(System.checks, "microphoneAccess")
    readonly property string microphoneProblem: !Health.passes(access) ? Health.status(access)
        : !Audio.hasMicrophones ? Schema.row("audioDevice").noneLabel
        : Microphones.deviceMissing ? Schema.row("audioDevice").missingLabel : ""
    // Where the next meeting is: on a call, or one microphone for a room.
    property bool inRoom: false
    // A start the page asked for, so a failure is shown where it was asked.
    property bool starting: false

    function record() {
        Recording.start(name.text, inRoom)
    }

    SearchLanding { rowIds: ["recordingControl"]; target: recorder; onLanded: if (recorder.idle) name.forceActiveFocus() }

    Switcher {
        width: parent.width
        travel: 0
        currentIndex: recorder.idle ? 0 : 1

        // Idle: the name, Record and what it will do.
        Column {
            Item {
                width: parent.width
                implicitHeight: record.implicitHeight + Theme.space4 * 2
                Txt {
                    id: nameLabel
                    x: Theme.rowInset
                    text: recorder.call.name ? T.callOn(recorder.call.name) : recorder.t.name
                    anchors.verticalCenter: parent.verticalCenter
                }
                TextField {
                    id: name
                    objectName: "recordingName"
                    anchors.left: nameLabel.right
                    anchors.leftMargin: Theme.space3
                    width: Math.min(Theme.fieldWidth, place.x - x - Theme.space3)
                    placeholderText: recorder.call.name ? recorder.t.nameIt : recorder.t.namePlaceholder
                    anchors.verticalCenter: parent.verticalCenter
                    onAccepted: if (recorder.canRecord) recorder.record()
                }
                SegmentedControl {
                    id: place
                    objectName: "meetingPlace"
                    anchors.right: record.left
                    anchors.rightMargin: Theme.space3
                    anchors.verticalCenter: parent.verticalCenter
                    options: recorder.t.places
                    currentId: recorder.inRoom ? "room" : "call"
                    onActivated: id => recorder.inRoom = id === "room"
                }
                Button {
                    id: record
                    objectName: "recordButton"
                    anchors.right: parent.right
                    anchors.rightMargin: Theme.rowInset
                    anchors.verticalCenter: parent.verticalCenter
                    text: recorder.call.name ? recorder.t.startCall : recorder.t.start
                    variant: "primary"
                    enabled: recorder.canRecord
                    tooltip: recorder.blocker
                    focus: true
                    trailing: StatusDot { color: Theme.negative; anchors.verticalCenter: parent.verticalCenter }
                    onClicked: recorder.record()
                }
            }
            Reveal {
                open: !!Recording.plan.service
                LinkedText {
                    objectName: "meetingModels"
                    x: Theme.rowInset
                    width: parent.width - Theme.rowInset * 2
                    bottomPadding: Theme.space4
                    readonly property string cleans: Settings.values.recordingCleanUp && MeetingModels.cleanerName
                        ? MeetingModels.t.cleans(MeetingModels.cleanerName) + " " : ""
                    plainText: MeetingModels.summary + " " + cleans + MeetingModels.t.change
                    link: MeetingModels.t.change
                    onActivated: Navigation.follow("models", "recordingService")
                    variant: "small"
                    tone: "secondary"
                    wrapMode: Text.WordWrap
                }
            }
            // The model that writes during the call comes first: nothing stands
            // in for it, least of all a service that would hear the call.
            Reveal {
                open: recorder.missing !== ""
                Notice {
                    objectName: "meetingDownload"
                    readonly property var progress: Models.downloads[recorder.missing]
                    readonly property string model: MeetingModels.nameOf(MeetingModels.during)
                    readonly property string problem: ModelText.downloadProblem(recorder.missing)
                    text: progress !== undefined ? MeetingModels.t.gettingModel(model, Words.percent(progress))
                        : problem ? MeetingModels.t.downloadFailed(model, problem)
                        : MeetingModels.t.needsDownload(model, MeetingModels.sizeOf(recorder.missing))
                    tone: progress !== undefined ? "info" : "warning"
                    inset: Theme.rowInset
                    actionText: progress !== undefined ? Words.cancel : MeetingModels.t.download
                    onAction: progress !== undefined ? MeetingModels.cancelDownload() : MeetingModels.download()
                }
            }
            // A meeting can start without it, and then says "them".
            Reveal {
                open: recorder.missing === "" && MeetingModels.missingSpeakers.length > 0
                      && (recorder.inRoom || Recording.plan.sources === "both")
                Notice {
                    objectName: "speakersDownload"
                    readonly property real progress: MeetingModels.speakersProgress
                    readonly property string problem: progress >= 0 ? "" : MeetingModels.speakersProblem
                    text: progress >= 0 ? MeetingModels.t.gettingSpeakers(Words.percent(progress))
                        : problem ? MeetingModels.t.speakersFailed(problem)
                        : MeetingModels.t.needsSpeakers(ModelText.size(MeetingModels.speakersSize))
                    tone: problem ? "warning" : "info"
                    inset: Theme.rowInset
                    actionText: progress >= 0 ? Words.cancel : MeetingModels.t.download
                    onAction: progress >= 0 ? MeetingModels.cancelDownload() : MeetingModels.download()
                }
            }
            Reveal {
                open: recorder.microphoneProblem.length > 0
                Notice {
                    objectName: "recordingMicrophone"
                    text: recorder.microphoneProblem
                    inset: Theme.rowInset
                    actionText: recorder.t.openMicrophone
                    onAction: Navigation.follow("audio", Health.passes(recorder.access) ? "audioDevice" : "microphoneAccess")
                }
            }
            Reveal {
                open: recorder.blocker.length > 0
                Notice {
                    objectName: "recordingRefusal"
                    text: recorder.blocker
                    inset: Theme.rowInset
                    actionText: recorder.t.openSpeech
                    onAction: Navigation.follow("models", "recordingService")
                }
            }
        }

        // Running: what it records, how each stream is doing, and Stop.
        Column {
            Item {
                width: parent.width
                implicitHeight: stop.implicitHeight + Theme.space4 * 2
                Row {
                    x: Theme.rowInset
                    width: pause.x - x - Theme.space3
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.space3
                    StatusText {
                        id: status
                        text: recorder.phase === "starting" ? recorder.t.connecting
                            : Recording.paused ? recorder.t.paused : recorder.t.recording
                        tone: recorder.phase === "recording" && !Recording.paused ? "live" : "neutral"
                        busy: recorder.phase === "starting"
                        variant: "label"
                        anchors.verticalCenter: parent.verticalCenter
                    }
                    MeetingName {
                        visible: recorder.phase !== "starting"
                        entryId: Recording.lastEntry
                        title: Recording.title
                        standIn: recorder.t.nameIt
                        width: parent.width - status.width - clock.implicitWidth - Theme.space3 * 2
                        anchors.verticalCenter: parent.verticalCenter
                    }
                    MorphText {
                        id: clock
                        text: Words.clock(Recording.elapsedMs)
                        variant: "mono"
                        tone: "secondary"
                        opacity: recorder.phase === "starting" ? 0 : 1
                        Behavior on opacity { Ease {} }
                        anchors.verticalCenter: parent.verticalCenter
                    }
                }
                Button {
                    id: pause
                    objectName: "pauseRecording"
                    anchors.right: stop.left
                    anchors.rightMargin: Theme.space2
                    anchors.verticalCenter: parent.verticalCenter
                    visible: recorder.phase === "recording"
                    text: Recording.paused ? recorder.t.resume : recorder.t.pause
                    iconName: Recording.paused ? "play" : "pause"
                    onClicked: Recording.paused = !Recording.paused
                }
                Button {
                    id: stop
                    objectName: "stopRecording"
                    anchors.right: parent.right
                    anchors.rightMargin: Theme.rowInset
                    anchors.verticalCenter: parent.verticalCenter
                    // Cancel while it connects, which records nothing.
                    text: recorder.phase === "stopping" ? recorder.t.finishing
                        : recorder.phase === "starting" ? recorder.t.cancel : recorder.t.stop
                    iconName: recorder.phase === "starting" ? "x" : "square"
                    busy: recorder.phase === "stopping"
                    enabled: recorder.phase !== "stopping"
                    onClicked: Recording.stop()
                }
            }
            Txt {
                x: Theme.rowInset
                width: parent.width - Theme.rowInset * 2
                bottomPadding: Theme.space3
                visible: !!Recording.running.service
                text: Recording.paused ? recorder.t.nothingHeard : T.runningSummary(Recording.running, MeetingModels.nameOf(Recording.running), MeetingModels.sentTo(Recording.running) === "")
                variant: "small"
                tone: "secondary"
                wrapMode: Text.WordWrap
            }
            SpeakerLanes { width: parent.width }
            Reveal {
                open: Recording.echoWarning.length > 0
                Notice { text: Recording.echoWarning; inset: Theme.rowInset }
            }
            Reveal {
                open: Recording.unwrittenLines > 0
                Notice { text: T.writeProblem(Recording.unwrittenLines, Recording.writeError); tone: "negative"; inset: Theme.rowInset }
            }
        }
    }

    // Why the last start failed, until the next.
    Reveal {
        open: recorder.idle && Recording.problem.length > 0
        Column {
            width: parent.width
            Notice {
                objectName: "recordingProblem"
                text: Recording.problem
                tone: "negative"
                inset: Theme.rowInset
            }
        }
    }
}
