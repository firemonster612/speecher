import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import Speecher.App
import "../meetings/MeetingWords.js" as M

// Where a meeting's second pass is: waiting for its model, running, or failed;
// and the cleanup after it. The words so far can be read, copied and kept
// meanwhile.
Reveal {
    id: card

    property real entryId: 0
    // { state, problem, onThisComputer, cleaning } as an entry has it.
    property var pass: ({})

    readonly property var choice: pass.onThisComputer ? MeetingModels.afterHere : MeetingModels.after
    readonly property string model: MeetingModels.nameOf(choice)
    readonly property string missing: MeetingModels.missing(choice)
    readonly property var downloading: Models.downloads[missing]
    readonly property bool failed: pass.state === "failed"
    readonly property bool cleaning: !!pass.cleaning
    readonly property bool needsModel: !failed && !cleaning && missing !== ""

    objectName: "secondPass"
    open: failed || pass.state === "waiting"

    Column {
        width: card.width
        Notice {
            width: parent.width
            inset: Theme.rowInset
            tone: card.failed || (card.needsModel && card.downloading === undefined) ? "warning" : "info"
            text: card.cleaning ? (card.failed ? M.cleaningFailed(card.pass.problem) : M.cleaning)
                : card.failed ? M.passFailed(card.model, card.pass.problem)
                : !card.needsModel ? M.passRuns(card.model)
                : card.downloading !== undefined ? MeetingModels.t.gettingModel(card.model, Words.percent(card.downloading))
                : ModelText.downloadProblem(card.missing) ? MeetingModels.t.downloadFailed(card.model, ModelText.downloadProblem(card.missing))
                : M.passNeeds(card.model, MeetingModels.sizeOf(card.missing))
            Button {
                objectName: "keepWords"
                text: M.text.keepWords
                size: "small"
                onClicked: History.keepWords(card.entryId)
            }
            Button {
                visible: card.failed && !card.cleaning && MeetingModels.sentTo(card.choice) !== ""
                text: M.text.useThisComputer
                size: "small"
                onClicked: History.goOverAgain(card.entryId, true)
            }
            Button {
                visible: card.needsModel && card.downloading !== undefined
                text: Words.cancel
                size: "small"
                onClicked: ModelChoice.cancelDownload("speech", card.missing)
            }
            Button {
                objectName: "tryAgain"
                visible: card.failed || (card.needsModel && card.downloading === undefined)
                text: card.failed ? M.text.tryAgain : MeetingModels.t.download
                variant: "primary"
                size: "small"
                onClicked: card.failed ? History.goOverAgain(card.entryId, !!card.pass.onThisComputer) : Models.download(card.missing)
            }
        }
        Item {
            visible: !card.failed && !card.needsModel
            width: parent.width
            implicitHeight: bar.implicitHeight + Theme.space3
            ProgressBar {
                id: bar
                x: Theme.rowInset
                width: parent.width - 2 * Theme.rowInset
                indeterminate: value === 0
                value: History.secondPass.id === card.entryId ? History.secondPass.progress : 0
            }
        }
    }
}
