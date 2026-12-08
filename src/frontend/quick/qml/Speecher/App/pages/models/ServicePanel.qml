pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.App
import "../services"

// What a service's panel on Models holds, under which of its models each job
// uses: ChatGPT's and Claude's sign-in card, then each job's own choices for
// it while that job's order holds it (a later speech service's language,
// cleanup's model, thinking and speed, and ChatGPT's second pass for
// accuracy); This computer's library, runner and performance; Your
// server's two servers, the view's first; CLI Proxy API's shared rows.
Column {
    id: panel

    required property string groupId
    // The page's view, whose server comes first.
    required property string view

    // Read through groupId where the content is made, so content made for a
    // new group never sees the last group's.
    readonly property var jobs: ModelText.views.filter(v => !!ModelText.group(groupId)[v.id])

    width: parent ? parent.width : 0
    spacing: Theme.sectionGap

    // Saves one field of one service's entry in a job's order, the rest as
    // they are.
    function setField(role, id, field, value) {
        Settings.set(role === "speech" ? "speechServices" : "refinementServices", ModelText.entries(role).map(e => {
            if (e.service !== id) return e
            const changed = Object.assign({}, e)
            changed[field] = value
            return changed
        }))
    }

    Column {
        objectName: "panelUsedFor"
        visible: panel.jobs.length > 0
        width: parent.width
        spacing: 2
        Repeater {
            model: panel.jobs
            Txt {
                required property var modelData
                width: parent ? parent.width : 0
                text: ModelText.usedFor(modelData.id, panel.groupId)
                variant: "small"
                tone: "secondary"
                wrapMode: Text.WordWrap
            }
        }
    }

    Loader {
        width: parent.width
        sourceComponent: panel.groupId === "chatgpt" || panel.groupId === "claude" ? account
                       : panel.groupId === "computer" ? computer
                       : panel.groupId === "servers" ? servers : cliproxy
    }

    LanguageList { id: languages; objectName: "panelLanguages" }

    Component {
        id: account
        Column {
            spacing: Theme.sectionGap
            SignInCard {
                id: signIn
                objectName: panel.groupId + "SignIn"
                width: parent.width
                serviceId: ModelText.group(panel.groupId).account
            }
            Reveal {
                open: signIn.cliproxy
                CliproxySection { objectName: "signInCliproxy" }
            }
            // Each job's own choices for the service, while its order
            // holds it.
            Repeater {
                model: ["speech", "refinement"]
                Reveal {
                    id: job
                    required property string modelData
                    readonly property string serviceId: ModelText.group(panel.groupId)[modelData]
                    readonly property int place: ModelText.order(modelData).indexOf(serviceId)
                    open: place >= 0
                    Section {
                        title: ModelText.views.find(v => v.id === job.modelData).label
                        Item {
                            width: parent.width
                            implicitHeight: choices.implicitHeight + Theme.space4 * 2
                            ServiceChoiceRow {
                                id: choices
                                x: Theme.rowInset
                                y: Theme.space4
                                width: parent.width - Theme.rowInset * 2
                                role: job.modelData
                                modelData: job.serviceId
                                place: Math.max(0, job.place)
                                onEdited: (field, value) => panel.setField(job.modelData, job.serviceId, field, value)
                                onLanguagesRequested: (at, codes) => languages.show(at, codes)
                            }
                        }
                        // ChatGPT's second pass, among its speech choices.
                        Loader {
                            width: parent.width
                            active: job.modelData === "speech" && job.serviceId === "codex"
                            sourceComponent: SchemaRow { rowId: "codexFinalRetranscribe" }
                        }
                    }
                }
            }
        }
    }
    Component {
        id: computer
        ComputerPanel {}
    }
    Component {
        id: servers
        Column {
            spacing: Theme.sectionGap
            ServerSection { role: panel.view }
            ServerSection { role: panel.view === "speech" ? "refinement" : "speech" }
        }
    }
    Component {
        id: cliproxy
        CliproxySection { objectName: "cliproxySection" }
    }
}
