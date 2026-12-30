pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import Speecher.App
import "../services"

// Account panels handle sign-in and per-job settings. Choose Gemini,
// ChatGPT and Claude models in the Models catalog.
Column {
    id: panel

    required property string groupId
    // The page's view, whose server comes first.
    required property string view
    // Asks the side panel to scroll to an item that opens in it.
    signal revealRequested(Item item)

    // Read through groupId where the content is made, so content made for a
    // new group never sees the last group's.
    // An id no group has (a stale link) shows an empty panel.
    readonly property var info: ModelText.group(groupId) || ({ panel: "" })
    readonly property var jobs: ModelText.views.filter(v => !!info[v.id]
        && (groupId !== "chatgpt" || ModelText.groupServices(info, v.id).some(id => ModelText.order(v.id).includes(id))))
    // The cloud service the panel is for, or null.
    readonly property var cloud: ModelText.cloud(groupId)
    readonly property bool notAdded: !!cloud && !cloud.added

    width: parent ? parent.width : 0
    spacing: Theme.sectionGap

    Column {
        objectName: "panelUsedFor"
        visible: panel.jobs.length > 0 && !panel.notAdded
        width: parent.width
        spacing: 2
        Repeater {
            model: panel.jobs.map(job => ModelsCatalog.usedFor(job.id, panel.groupId))
            Txt {
                required property string modelData
                width: parent ? parent.width : 0
                text: modelData
                variant: "small"
                tone: "secondary"
                wrapMode: Text.WordWrap
            }
        }
    }

    Txt {
        objectName: "cloudKeyAdds"
        visible: panel.notAdded
        width: parent.width
        text: ModelsCatalog.cloudText.keyAdds
        variant: "small"
        tone: "secondary"
        wrapMode: Text.WordWrap
    }

    Loader {
        width: parent.width
        sourceComponent: ({ account: account, computer: computer, servers: servers, cloud: cloudService,
                            quickcleanup: quickCleanup, cliproxy: cliproxy })[panel.info.panel] || null
    }

    LanguageList { id: languages; objectName: "panelLanguages" }

    // One job's own choices for a service, as ServiceChoiceRow offers them,
    // under the job's name.
    component JobChoices: Reveal {
        id: job
        required property string role
        required property string serviceId
        property bool compact: false
        readonly property bool hasControls: choices.hasControls
        readonly property int place: ModelText.order(role).indexOf(serviceId)
        objectName: "jobChoices_" + role
        Section {
            // Named by its model where the group has more than one service
            // for the job: "Speech to text: GPT Live Transcribe".
            title: ModelText.viewLabel(job.role) + (ModelText.groupServices(panel.info, job.role).length > 1
                                                    ? ": " + ModelText.entryName(job.role, job.serviceId) : "")
            Item {
                width: parent.width
                implicitHeight: choices.implicitHeight + Theme.space4 * 2
                ServiceChoiceRow {
                    id: choices
                    x: Theme.rowInset
                    y: Theme.space4
                    width: parent.width - Theme.rowInset * 2
                    role: job.role
                    modelData: job.serviceId
                    place: job.place
                    compact: job.compact
                    first: true
                    onEdited: (field, value) => ModelChoice.setField(job.role, job.serviceId, field, value)
                    onLanguagesRequested: (at, codes) => languages.show(at, codes)
                }
            }
        }
    }

    Component {
        id: account
        Column {
            spacing: Theme.sectionGap
            SignInCard {
                id: signIn
                objectName: panel.groupId + "SignIn"
                width: parent.width
                serviceId: panel.info.account
            }
            Reveal {
                open: signIn.cliproxy
                CliproxySection { objectName: "signInCliproxy"; serverOnly: signIn.gemini }
            }
            Repeater {
                model: ["speech", "refinement"].reduce((jobs, role) => jobs.concat(
                    ModelText.groupServices(panel.info, role).map(id => ({ role: role, id: id }))), [])
                JobChoices {
                    required property var modelData
                    role: modelData.role
                    serviceId: modelData.id
                    compact: true
                    open: place >= 0 && hasControls
                }
            }
            // GPT Live Transcribe's second pass.
            Reveal {
                open: panel.groupId === "chatgpt"
                Section { SchemaRow { rowId: "codexFinalRetranscribe" } }
            }
        }
    }
    // The Local Model's own speech choices show while it is a later
    // speech service, for its language; the library and the runner choose
    // its models.
    Component {
        id: computer
        Column {
            spacing: Theme.sectionGap
            ComputerPanel {}
            JobChoices { role: "speech"; serviceId: "local"; open: place > 0 }
            JobChoices { role: "refinement"; serviceId: "local"; open: place >= 0; compact: true }
        }
    }
    Component {
        id: servers
        Column {
            spacing: Theme.sectionGap
            Repeater {
                model: [panel.view, panel.view === "speech" ? "refinement" : "speech"]
                ServerSection {
                    id: server
                    required property string modelData
                    role: server.modelData
                    Item {
                        objectName: "jobChoices_" + server.role
                        width: parent.width
                        implicitHeight: model.implicitHeight + Theme.space4 * 2
                        Rectangle { x: Theme.rowInset; width: parent.width - Theme.rowInset * 2; height: 1; color: Theme.rule }
                        ServiceChoiceRow {
                            id: model
                            x: Theme.rowInset
                            y: Theme.space4
                            width: parent.width - Theme.rowInset * 2
                            role: server.role
                            modelData: "endpoint"
                            place: ModelText.order(server.role).indexOf("endpoint")
                            onEdited: (field, value) => ModelChoice.setField(server.role, "endpoint", field, value)
                            onLanguagesRequested: (at, codes) => languages.show(at, codes)
                        }
                    }
                }
            }
        }
    }
    Component {
        id: cloudService
        Column {
            id: cloudPanel
            property bool confirmingRemove: false
            property string removeRefusal: ""
            spacing: Theme.sectionGap
            Section {
                CloudServiceRows { serviceId: panel.groupId }
            }
            JobChoices { role: "speech"; serviceId: panel.groupId; open: place >= 0 }
            Reveal {
                open: panel.cloud.added
                Column {
                    width: parent.width
                    spacing: Theme.space2
                    Txt {
                        objectName: "cloudRemoveAfterSetup"
                        visible: Settings.drafting
                        width: parent.width
                        text: ModelsCatalog.cloudText.removeAfterSetup
                        variant: "small"
                        tone: "secondary"
                        wrapMode: Text.WordWrap
                    }
                    Button {
                        objectName: "cloudRemove"
                        visible: !Settings.drafting
                        text: ModelsCatalog.cloudText.remove
                        iconName: "trash-2"
                        variant: "danger"
                        size: "small"
                        enabled: !cloudPanel.confirmingRemove
                        onClicked: {
                            cloudPanel.removeRefusal = ""
                            cloudPanel.confirmingRemove = true
                            panel.revealRequested(removeConfirm)
                        }
                    }
                    InlineConfirm {
                        id: removeConfirm
                        objectName: "cloudRemoveConfirm"
                        open: cloudPanel.confirmingRemove && !Settings.drafting
                        inset: 0
                        ruled: false
                        text: ModelsCatalog.cloudText.removeQuestion(panel.cloud.label)
                        detail: cloudPanel.removeRefusal || (panel.groupId === "gemini"
                            ? ModelsCatalog.cloudText.removeGemini : ModelsCatalog.cloudText.removeBody)
                        confirmText: ModelsCatalog.cloudText.remove
                        cancelText: Words.cancel
                        onCancelled: cloudPanel.confirmingRemove = false
                        onConfirmed: {
                            if (Models.removeCloudService(panel.groupId)) {
                                cloudPanel.confirmingRemove = false
                                return
                            }
                            const error = Accounts.cloudKeyErrors[panel.groupId]
                            cloudPanel.removeRefusal = error ? Words.secretError(error) : ""
                        }
                    }
                }
            }
        }
    }
    // What it cleans up and leaves alone, where it runs, its download and
    // whose model it is.
    Component {
        id: quickCleanup
        Column {
            id: quick
            readonly property var t: ModelsCatalog.quickCleanupText
            objectName: "quickCleanupPanel"
            spacing: Theme.sectionGap
            Section {
                title: quick.t.whatItDoes
                SettingRow { title: quick.t.cleansUp; help: quick.t.cleansUpHelp }
                SettingRow { title: quick.t.leavesAlone; help: quick.t.leavesAloneHelp }
                SettingRow { title: quick.t.language; help: ModelText.languageCount(["en"]) }
                SettingRow { title: quick.t.whereItRuns; help: quick.t.whereItRunsHelp }
            }
            Column {
                width: parent.width
                spacing: Theme.space2
                QuickCleanupDownload {}
                Txt {
                    width: parent.width
                    text: quick.t.credit
                    variant: "small"
                    tone: "tertiary"
                    wrapMode: Text.WordWrap
                }
            }
        }
    }
    Component {
        id: cliproxy
        CliproxySection { objectName: "cliproxySection" }
    }
}
