pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording

// What one service in an order runs with, under its name: a line saying
// the model it names and how many languages it listens for, then its
// choices side by side: its model, chosen where the service lets you
// (ServiceModelField); a later speech service's Spoken Language; ChatGPT's
// and Claude's thinking and speed. edited asks for one field of the entry to
// change; a Local Model is chosen through its own row, which marks it chosen.
Column {
    id: choice

    property string role
    // The service, and its place in the order, set by OrderedList.
    property string modelData
    property int place
    signal edited(string field, string value)
    // The count of languages a speech service listens for was followed, at
    // the link, for the list of them.
    signal languagesRequested(Item at, var codes)

    readonly property var entry: ModelText.entry(role, modelData)
    readonly property bool speech: role === "speech"
    readonly property var service: ModelText.serviceOf(role, modelData)
    readonly property var speechSpec: Schema.row("speechServices")
    readonly property var refineSpec: Schema.row("refinementServices")
    // ChatGPT and Claude refinement, which think and run at a speed.
    readonly property bool tuned: !speech && (modelData === "openai" || modelData === "anthropic")
    readonly property bool astraSpeech: speech && ModelText.astraSpeech(modelData, entry.model)
    readonly property bool astraText: modelData === "openai" && Models.isAstraModel(entry.model || "")
    readonly property bool keyBilling: modelData === "openai" && ModelText.openAiKey()
    // The Local Model speech runs, which choosing marks chosen.
    readonly property bool localSpeech: ModelText.modelSource(role, modelData) === "localModel"
    readonly property bool choosesModel: ModelText.choosesModel(role, modelData)
    // A later speech service listens for its own Spoken Language.
    readonly property bool choosesLanguage: speech && place > 0
    // The Codex panel describes when each phrase appears.
    readonly property string namedModels: modelData === "codex" ? service.textShows
        : speech && !choosesModel ? (service.models || []).map(m => m.name).join(", ") : ""
    readonly property var languages: speech ? service.languages || [] : []

    width: parent ? parent.width : implicitWidth

    // A label and its control, side by side.
    component Labelled: Row {
        id: pair
        property string label
        default property alias control: holder.data
        spacing: Theme.space2
        Txt { text: pair.label; variant: "small"; tone: "secondary"; anchors.verticalCenter: parent.verticalCenter }
        Item {
            id: holder
            width: childrenRect.width
            height: childrenRect.height
            anchors.verticalCenter: parent.verticalCenter
        }
    }

    // The model it names and how many languages it listens for, linking to
    // them.
    LinkedText {
        id: facts
        visible: plainText.length > 0
        objectName: "languages_" + choice.modelData
        plainText: [choice.namedModels, choice.languages.length ? ModelText.languageCount(choice.languages) : ""]
                   .filter(part => part.length > 0).join(", ")
        link: ModelText.languageLink(choice.languages)
        width: parent.width
        wrapMode: Text.WordWrap
        variant: "small"
        tone: "secondary"
        onActivated: choice.languagesRequested(this, choice.languages)
    }
    Flow {
        visible: choice.choosesModel || choice.tuned || choice.astraSpeech || choice.choosesLanguage
        width: parent.width
        topPadding: facts.visible ? Theme.space2 : 0
        spacing: Theme.space3
        Labelled {
            visible: choice.choosesModel
            label: choice.refineSpec.modelLabel
            ServiceModelField {
                objectName: "serviceModel"
                role: choice.role
                service: choice.modelData
                // What the entry runs, a cloud service's default while it names none.
                value: ModelText.entryModel(choice.role, choice.modelData)
                onChosen: model => {
                    if (choice.localSpeech) Settings.set("speechLocalModel", model)
                    else choice.edited("model", model)
                }
            }
        }
        // Thinking and speed wrap as one, so every service's row breaks
        // the same way.
        Row {
            visible: choice.tuned || choice.astraSpeech
            spacing: Theme.space3
            Labelled {
                visible: choice.tuned
                label: choice.refineSpec.effortLabel
                Select {
                    width: 130
                    objectName: "serviceEffort_" + choice.modelData
                    options: choice.astraText ? choice.refineSpec.effortOptions.openai.filter(o => o.id !== "none")
                             : choice.tuned ? choice.refineSpec.effortOptions[choice.modelData] : []
                    currentId: choice.astraText && (!choice.entry.effort || choice.entry.effort === "none")
                               ? "low" : choice.entry.effort || ""
                    onChosen: id => choice.edited("effort", id)
                }
            }
            // An API key has only Standard, which the note under the row says.
            Labelled {
                visible: !choice.keyBilling && (choice.modelData !== "anthropic"
                         || Settings.values.anthropicAuthMode === Accounts.authModes.anthropic.cliproxy)
                label: choice.refineSpec.speedLabel
                Select {
                    width: 130
                    objectName: "serviceSpeed_" + choice.modelData
                    options: {
                        const speeds = choice.refineSpec.speedOptions
                        if (choice.astraSpeech || choice.astraText) return speeds.openai.filter(o => o.id !== "ultrafast")
                        return choice.tuned ? speeds[choice.modelData] : []
                    }
                    // Show the tier this route actually uses. Keep the saved
                    // preference for when the model or sign-in changes back.
                    currentId: {
                        const speed = choice.entry.speed
                        if (choice.astraSpeech) return speed === "fast" ? "fast" : "standard"
                        if (choice.astraText && speed === "ultrafast") return "fast"
                        return speed || "standard"
                    }
                    onChosen: id => choice.edited("speed", id)
                }
            }
        }
        // A later speech service listens for its own Spoken Language, or, with
        // none chosen ("Same as Spoken language", id ""), the one core resolves.
        Labelled {
            visible: choice.choosesLanguage
            label: choice.speechSpec.listensFor
            LanguageSelect {
                objectName: "serviceLanguage_" + choice.modelData
                placeholder: Words.choose; searchText: Words.searchLanguages; clearText: Words.clear; emptyText: Words.noLanguage
                // Only a speech service has languages to offer.
                options: choice.speech ? [{ id: "", label: choice.speechSpec.sameAsMain, icon: "link" }]
                                         .concat(ModelText.spokenLanguageOptions(choice.service)) : []
                currentId: choice.entry.language || ""
                shownId: choice.service.spokenLanguage || ""
                onChosen: id => choice.edited("language", id)
            }
        }
    }
    Reveal {
        width: parent.width
        open: choice.astraSpeech || choice.keyBilling
        Txt {
            width: parent.width
            topPadding: Theme.space2
            variant: "small"
            tone: "secondary"
            wrapMode: Text.WordWrap
            text: choice.speech ? ModelText.astraSpeechHelp(choice.modelData) : choice.refineSpec.apiSpeed
        }
    }
    Reveal {
        width: parent.width
        open: choice.modelData === "openai" && !choice.astraText && !choice.keyBilling && choice.entry.speed === "ultrafast"
        Notice {
            indicator: "icon"
            variant: "small"
            text: Models.supportsUltrafast(choice.entry.model || "") ? choice.refineSpec.ultrafastPlans : choice.refineSpec.ultrafastModels
        }
    }
}
