pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import Speecher.App
import "../services"

// This computer's panel on Models: the hardware speech models run on, how they
// use its memory and disk, and the Local Runner cleanup runs on with the
// Ollama pull. The models themselves are the page's rows.
Column {
    id: panel

    readonly property var library: Schema.row("localModelBrowser")
    width: parent ? parent.width : 0
    spacing: Theme.sectionGap

    // Without the Local Model service, nothing here could run: say so
    // instead of offering downloads, and where to get a build that has it.
    Section {
        visible: !ModelText.localSpeech
        title: panel.library.label
        EmptyState {
            iconName: "cpu"
            title: panel.library.notInBuild
            text: panel.library.notInBuildHelp
            Button { text: panel.library.getBuild; trailingIcon: "external-link"; onClicked: Updates.openAllReleases() }
        }
    }

    component RunsOnRow: SchemaRow {
        id: runsOn
        InheritSelect {
            objectName: runsOn.rowId
            inheritedText: ModelText.sameRunsOn
            choices: runsOn.rowId === "recordingSpeakersRunsOn" ? ModelText.runPlaces : ModelText.speechPlaces(ModelText.runPlaces)
            currentId: Settings.values[runsOn.rowId] || ""
            onChosen: id => Settings.set(runsOn.rowId, id)
        }
    }
    Section {
        visible: ModelText.localSpeech
        title: Schema.row("localAcceleration").section
        SchemaRow {
            id: acceleration
            rowId: "localAcceleration"
            help: acceleration.spec.help + (Models.runningOn ? " " + acceleration.spec.runningHelp.arg(Models.runningOn) : "")
            Select {
                placeholder: Words.choose
                options: ModelText.speechPlaces(ModelText.accelerationOptions)
                currentId: Settings.values.localAcceleration || ""
                onChosen: id => Settings.set("localAcceleration", id)
            }
        }
        // Worth asking only when the backend reaches more than one card, or
        // to show the card an older Automatic choice is pinned to.
        SchemaRow {
            rowId: "localGraphicsCard"
            shown: Models.graphicsCards.length > 1
                   || (Settings.values.localAcceleration === "auto" && !!Settings.values.localGraphicsCard)
            Select {
                placeholder: Words.choose
                options: ModelText.graphicsCards
                currentId: Settings.values.localGraphicsCard || ""
                onChosen: id => Settings.set("localGraphicsCard", id)
            }
        }
        RunsOnRow { rowId: "dictationRunsOn" }
        RunsOnRow { rowId: "recordingFirstRunsOn" }
        RunsOnRow { rowId: "recordingSecondRunsOn" }
        RunsOnRow { rowId: "recordingSpeakersRunsOn" }
    }

    Section {
        visible: ModelText.localSpeech
        title: Schema.row("localIdleUnload").section
        SchemaRow { rowId: "localIdleUnload" }
        SchemaRow {
            id: folder
            rowId: "localModelFolder"
            help: ModelText.modelFolder
            Button {
                text: folder.spec.actionLabel
                iconName: "folder-open"
                size: "small"
                onClicked: Models.openModelFolder()
            }
        }
    }

    Section {
        objectName: "localCleanup"
        title: Schema.row("localRunner").section
        LocalRunnerRows {}
    }
}
