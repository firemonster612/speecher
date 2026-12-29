pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme
import Speecher.Backend
import Speecher.Controls
import Speecher.Wording
import Speecher.App

// Models and Fix share each service's account controls. ChatGPT's one
// sign-in serves all its models; a speech Fix for ChatGPT needs only that,
// regardless of how text cleanup is billed.
Loader {
    id: card

    required property string serviceId
    property string fixRole
    readonly property bool openAi: serviceId === "openai"
    readonly property bool gemini: serviceId === "gemini-ai"
    readonly property bool cliproxy: {
        if (gemini) return Settings.values.geminiAuthMode === "cliproxy"
        if (openAi) return Settings.values.chatGptSignIn === "cliproxy" || fixRole !== "speech" && ModelText.openAiProxy
        return Settings.values.anthropicAuthMode === Accounts.authModes.anthropic.cliproxy
    }
    sourceComponent: gemini ? google : openAi ? chatGpt : claude

    Component {
        id: google
        ServiceCard {
            serviceId: card.serviceId
            SchemaRow {
                rowId: "geminiAuthMode"
                stacked: true
                note: value === "antigravity" ? "Helium needs access to the Gemini API through agy."
                    : value === "apiKey" ? "Shares the API key and server address with Google Gemini transcription." : spec.help
            }
            Loader {
                width: parent.width
                active: Settings.values.geminiAuthMode === "apiKey"
                sourceComponent: CloudServiceRows { serviceId: "gemini"; keyOnly: true }
            }
        }
    }

    Component {
        id: chatGpt
        Card {
            SchemaRow { rowId: "chatGptSignIn"; stacked: true }
            ChatGptAccount {}
            SchemaRow {
                id: chatGptAccount
                rowId: "openAiCliproxyAccount"
                stacked: true
                AccountSelect { rowId: chatGptAccount.rowId; type: "codex"; width: parent.width }
            }
            Disclosure {
                id: billing
                objectName: "cleanupBilling"
                visible: card.fixRole !== "speech"
                readonly property var service: Accounts.services.find(s => s.id === card.serviceId)
                readonly property bool keyHidden: Settings.values.openAiAuthMode !== Accounts.authModes.openAi.settings
                readonly property bool automatic: Settings.values.openAiAuthMode === Accounts.authModes.openAi.auto
                readonly property var source: mode.spec.options.find(o => o.id === ModelText.openAiSource())
                readonly property bool searching: [mode.rowId, key.rowId].includes(Navigation.pendingRow)
                onSearchingChanged: if (searching) open = true
                Component.onCompleted: open = searching || ModelText.openAiProxy || ModelText.openAiKey()
                title: mode.spec.billing
                help: source ? source.label : mode.spec.autoHelp

                SchemaRow {
                    id: mode
                    rowId: "openAiAuthMode"
                    stacked: true
                    property bool keySearched: false
                    note: (keySearched && billing.keyHidden ? spec.keyHint + " " : "")
                        + (billing.automatic ? (billing.source ? spec.autoFound.arg(billing.source.label) + " " : "") + spec.autoHelp
                           : ModelText.openAiProxy && !Settings.values.cliproxyBaseUrl ? spec.proxyNoUrl : spec.help)
                    SearchLanding {
                        rowIds: billing.keyHidden ? ["openAiApiKey"] : []
                        target: mode
                        onLanded: { mode.keySearched = true; mode.highlight() }
                    }
                }
                SchemaRow {
                    id: key
                    objectName: "openAiApiKeyRow"
                    rowId: "openAiApiKey"
                    stacked: true
                    shown: !billing.keyHidden
                }
                SettingRow {
                    shown: !ModelText.usesChatGpt(card.serviceId) || billing.service.state === "unknown"
                    title: Words.signInDetail(billing.service) || Words.signInStates[billing.service.state]
                    Button {
                        text: Words.checkAgain
                        size: "small"
                        busy: States.busy(billing.service.state)
                        onClicked: Accounts.recheck(card.serviceId)
                    }
                }
            }
        }
    }

    Component {
        id: claude
        ServiceCard {
            serviceId: card.serviceId
            SettingRow {
                id: speechRow
                objectName: "claudeSpeech"
                shown: card.fixRole !== "refinement"
                readonly property var speech: ModelText.service("claude")
                title: "Claude Voice"
                help: card.cliproxy ? "Speech uses your local CLI Proxy API account." : "Speech uses your Claude Voice sign-in."
                Row {
                    spacing: Theme.space1
                    StateText { stateId: speechRow.speech.state; text: ModelText.status(speechRow.speech); anchors.verticalCenter: parent.verticalCenter }
                    IconButton {
                        iconName: "refresh-cw"
                        tooltip: Words.checkAgain
                        size: 26
                        enabled: !speechRow.speech.signInChecking
                        onClicked: Models.checkSignIns()
                    }
                }
            }
            SchemaRow { rowId: "anthropicAuthMode"; stacked: true }
            SchemaRow {
                id: claudeAccount
                rowId: "anthropicCliproxyAccount"
                stacked: true
                shown: card.cliproxy
                AccountSelect { rowId: claudeAccount.rowId; type: "claude"; width: parent.width }
            }
        }
    }
}
