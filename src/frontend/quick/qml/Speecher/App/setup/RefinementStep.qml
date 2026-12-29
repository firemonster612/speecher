import QtQuick
import Speecher.Backend
import Speecher.Theme
import Speecher.Controls
import Speecher.App

// Refinement's own sections: the sample, Clean up my words, and while it is
// on the services that clean up, in order, each with its status and a Fix.
// Each service's model, thinking and speed wait behind a link: a first run
// needs only the services. While nothing in the order is signed in, Quick
// cleanup is offered under it.
StepPage {
    id: step

    readonly property string quickCleanup: ModelText.hasQuickCleanup ? ModelText.group("quickcleanup").refinement : ""
    readonly property var order: ModelText.order("refinement")
    readonly property bool offerQuickCleanup: !!quickCleanup && order.length > 0 && !order.includes(quickCleanup)
        && order.every(id => ModelText.provider(id).state === "signedOut")

    // What refinement does to a sentence, marked like a proof. With no
    // service it has no marks and reads as it will be pasted; under it, who
    // would clean it up, or that nothing does.
    Section {
        id: sample

        readonly property string primary: ModelText.mainRefiner
        readonly property string sampleCaption: {
            if (primary === "none") return "An example, pasted as spoken. Turn on Clean up my words to clean it up."
            if (ModelText.cleansInSpeech) return ModelText.cleanupSummary
            const model = ModelText.refinementModel(primary)
            return "An example of cleanup by " + ModelText.provider(primary).label + (model ? " with " + model : "") + "."
        }

        plain: true
        Plate {
            height: sampleText.implicitHeight + Theme.space4 * 2
            Column {
                id: sampleText
                x: Theme.space6
                y: Theme.space4
                width: parent.width - Theme.space6 * 2
                spacing: Theme.space3
                DiffText {
                    segments: ModelText.refinementSample
                    mode: sample.primary === "none" ? "spoken" : "marked"
                    variant: "lead"
                }
                Txt {
                    width: parent.width
                    wrapMode: Text.WordWrap
                    text: sample.sampleCaption
                    variant: "small"
                    tone: "secondary"
                }
            }
        }
    }
    Section {
        SchemaRow { rowId: "refinementEnabled" }
    }
    Reveal {
        open: Settings.values.refinementEnabled !== false
        Column {
            width: parent.width
            spacing: Theme.sectionGap
            ServiceOrderSection { role: "refinement"; brief: true }
            Reveal {
                open: step.offerQuickCleanup
                Card {
                    width: parent.width
                    Notice {
                        objectName: "quickCleanupOffer"
                        inset: Theme.rowInset
                        tone: "info"
                        indicator: "none"
                        text: Setup.text.quickCleanupOffer(ModelText.size(Models.quickCleanup.sizeBytes))
                        actionText: Setup.text.useQuickCleanup
                        // Finish and Skip save the draft. Back keeps it.
                        // Closing discards it while the download continues.
                        onAction: {
                            Settings.set("refinementServices", [{ service: step.quickCleanup }].concat(ModelText.entries("refinement")))
                            Models.download(Models.quickCleanup.id)
                        }
                    }
                }
            }
        }
    }

    // Refinement services' sign-ins come from Accounts' checks, which
    // start the first time anything asks for Accounts.
    Component.onCompleted: { Models.checkComputer(); ModelText.checkUnknownSignIns(); Accounts.services }
}
