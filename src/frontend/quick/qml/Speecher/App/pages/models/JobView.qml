pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import Speecher.App
import "../speech"

// One job's view on Models, speech or cleanup: its order, the Spoken
// Language, what knows who is speaking and what reads lips for speech, then every model that can do the job, grouped by
// service, and for speech a way to add a cloud service. While Clean up my words is off the cleanup view says so, and
// still shows the order and the models.
Column {
    id: view

    // "speech" or "refinement".
    required property string role
    // A group's heading, a Fix or a Set up asks for the service's panel.
    signal panelRequested(string groupId)

    readonly property var t: ModelsCatalog.words

    objectName: role + "View"
    width: parent ? parent.width : 0
    spacing: Theme.sectionGap

    Reveal {
        objectName: "cleanupOff"
        open: view.role === "refinement" && Settings.values.refinementEnabled === false
        Card {
            width: parent.width
            Notice {
                objectName: "cleanupOffNotice"
                inset: Theme.rowInset
                text: view.t.cleanupOff
                actionText: view.t.turnOn
                onAction: Navigation.follow(Schema.row("refinementEnabled").page, "refinementEnabled")
            }
        }
    }

    OrderCard {
        role: view.role
        onPanelRequested: service => view.panelRequested(ModelText.cardOf(service))
    }

    Loader {
        width: parent.width
        active: view.role === "speech"
        sourceComponent: Column {
            spacing: Theme.sectionGap
            SpokenLanguageSection { accuracyShown: false }
            // Vocabulary's key terms help the service hear names, so it is a
            // click away from here.
            Section {
                SettingRow {
                    title: Schema.page("vocabulary").title
                    help: Library.speechVocabularyText
                    Button { text: Library.openVocabulary; size: "small"; onClicked: Navigation.follow("vocabulary") }
                }
            }
            HelperModels {
                objectName: "speakerModels"
                visible: models.length > 0
                models: Models.speakerModels
                t: ModelsCatalog.speakerText
                rowFor: ModelsCatalog.speakerRow
            }
            HelperModels {
                objectName: "lipModels"
                visible: models.length > 0
                models: Models.lipModels
                t: ModelsCatalog.lipText
                rowFor: ModelsCatalog.lipRow
            }
        }
    }

    Section {
        title: view.t.catalogTitle[view.role]
        caption: view.t.catalogCaption
        plain: true
        Column {
            width: parent.width
            spacing: Theme.space5
            Repeater {
                model: ModelsCatalog.viewGroups(view.role)
                Column {
                    id: slot
                    required property var modelData
                    width: parent.width
                    spacing: Theme.space5
                    // More cloud services, for speech, directly before Your
                    // server, the other way to add one.
                    Loader {
                        width: parent.width
                        active: view.role === "speech" && slot.modelData.panel === "servers"
                        visible: active
                        sourceComponent: AddServiceCard { onPanelRequested: groupId => view.panelRequested(groupId) }
                    }
                    ServiceGroup {
                        role: view.role
                        groupId: slot.modelData.id
                        onPanelRequested: view.panelRequested(slot.modelData.id)
                        onLanguagesRequested: (at, codes) => languages.show(at, codes)
                    }
                }
            }
        }
    }

    LanguageList { id: languages; objectName: view.role + "Languages" }
}
