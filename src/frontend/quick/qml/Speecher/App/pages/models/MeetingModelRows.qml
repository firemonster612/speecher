pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import Speecher.App

// What meetings run with, under dictation's order on Models: the model during
// the call and the one after it, which can be turned off. Each says where the
// audio goes, and gets a Local Model that isn't here yet. "Use for…" in the
// list below chooses them.
Column {
    id: rows

    signal panelRequested(string service)

    readonly property var t: MeetingModels.t
    width: parent ? parent.width : 0

    component PassRow: SettingRow {
        id: row
        required property string rowId
        required property var choice
        required property string note
        required property string offNote
        readonly property string file: MeetingModels.missing(choice)
        readonly property var progress: file ? Models.downloads[file] : undefined
        // A service to sign in to or set up; a Local Model has its download.
        readonly property bool stuck: !file && choice.service !== "" && choice.service !== "local"
                                      && !["ready", "unknown"].includes(ModelText.service(choice.service).state)
        readonly property bool off: choice.service === ""
        default property alias extra: slot.data
        first: false
        title: off ? rows.t.off : MeetingModels.nameOf(choice)
        help: off ? offNote
            : progress !== undefined ? rows.t.downloading(Words.percent(progress))
            : file ? ModelText.downloadProblem(file) || rows.t.notDownloaded(MeetingModels.sizeOf(file))
            : stuck ? ModelText.status(ModelText.service(choice.service))
            : MeetingModels.sentTo(choice) ? rows.t.sends(MeetingModels.sentTo(choice)) : note
        SearchLanding { rowIds: [row.rowId]; target: row; onLanded: row.highlight() }
        Row {
            id: slot
            spacing: 8
            Button { visible: row.file !== "" && row.progress === undefined; text: rows.t.download; size: "small"; onClicked: Models.download(row.file) }
            DownloadProgress {
                visible: row.progress !== undefined
                value: row.progress || 0
                onCancelled: ModelChoice.cancelDownload("speech", row.file)
            }
            Button { visible: row.stuck; text: Words.fix; size: "small"; onClicked: rows.panelRequested(row.choice.service) }
        }
    }

    PassRow {
        objectName: "meetingDuring"
        rowId: "recordingService"
        label: rows.t.during
        choice: MeetingModels.during
        note: rows.t.duringNote
        offNote: rows.t.pickDuring
    }
    PassRow {
        id: after
        objectName: "meetingAfter"
        rowId: "recordingSecond"
        label: rows.t.after
        choice: MeetingModels.after
        note: rows.t.afterNote
        offNote: rows.t.offAfter
        Button {
            objectName: "secondPassSwitch"
            text: after.off ? rows.t.turnOn : rows.t.turnOff
            size: "small"
            onClicked: Settings.set("recordingSecondPass", after.off)
        }
    }
}
