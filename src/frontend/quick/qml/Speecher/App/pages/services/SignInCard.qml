pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Backend
import Speecher.Controls
import Speecher.Wording
import Speecher.App

// Models and Fix share each service's account controls. A speech Fix for
// ChatGPT needs only the plan, regardless of how text cleanup is billed.
Loader {
    id: card

    required property string serviceId
    property string fixRole
    readonly property bool openAi: serviceId === "openai"
    readonly property bool cliproxy: openAi ? fixRole !== "speech" && ModelText.openAiProxy
                                            : Settings.values.anthropicAuthMode === Accounts.authModes.anthropic.cliproxy
    sourceComponent: openAi ? chatGpt : claude

    Component {
        id: chatGpt
        Card {
            ChatGptAccount {}
            Disclosure {
                id: billing
                objectName: "cleanupBilling"
                visible: card.fixRole !== "speech"
                readonly property var service: Accounts.services.find(s => s.id === card.serviceId)
                readonly property bool keyHidden: Settings.values.openAiAuthMode !== Accounts.authModes.openAi.settings
                readonly property bool automatic: Settings.values.openAiAuthMode === Accounts.authModes.openAi.auto
                readonly property var source: mode.spec.options.find(o => o.id === ModelText.openAiSource())
                readonly property bool searching: [mode.rowId, key.rowId, account.rowId].includes(Navigation.pendingRow)
                onSearchingChanged: if (searching) open = true
                Component.onCompleted: open = searching || card.cliproxy || ModelText.openAiKey()
                title: mode.spec.billing
                help: source ? source.label : mode.spec.autoHelp

                SchemaRow {
                    id: mode
                    rowId: "openAiAuthMode"
                    stacked: true
                    property bool keySearched: false
                    note: (keySearched && billing.keyHidden ? spec.keyHint + " " : "")
                        + (billing.automatic ? (billing.source ? spec.autoFound.arg(billing.source.label) + " " : "") + spec.autoHelp
                           : card.cliproxy && !Settings.values.cliproxyBaseUrl ? spec.proxyNoUrl : spec.help)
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
                SchemaRow {
                    id: account
                    rowId: "openAiCliproxyAccount"
                    stacked: true
                    shown: card.cliproxy
                    AccountSelect { rowId: account.rowId; type: "codex"; width: parent.width }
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
                title: "Claude Voice, " + ModelText.status(speech)
                help: card.cliproxy ? "Speech uses your local CLI Proxy API account." : "Speech uses your Claude Voice sign-in."
                Button {
                    text: Words.checkAgain
                    size: "small"
                    busy: !!speechRow.speech.signInChecking
                    onClicked: Models.checkSignIns()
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
