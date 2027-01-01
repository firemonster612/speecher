pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme
import Speecher.Backend
import Speecher.Controls
import Speecher.Wording
import Speecher.App

// Models and Fix share each service's account controls: one Sign in with
// choice, and what the chosen method needs.
Loader {
    id: card

    required property string serviceId
    readonly property string signInRow: ({ openai: "chatGptSignIn", "gemini-ai": "geminiSignIn", anthropic: "claudeSignIn" })[serviceId]
    readonly property bool cliproxy: Settings.values[signInRow] === "cliproxy"
    sourceComponent: ({ openai: chatGpt, "gemini-ai": google, anthropic: claude })[serviceId]

    Component {
        id: google
        ServiceCard {
            serviceId: card.serviceId
            SchemaRow { rowId: card.signInRow; stacked: true }
            BrowserAccount { serviceId: card.serviceId; signInRow: card.signInRow }
            SchemaRow {
                id: geminiAccount
                rowId: "geminiCliproxyAccount"
                stacked: true
                AccountSelect { rowId: geminiAccount.rowId; type: "antigravity"; width: parent.width }
            }
        }
    }

    Component {
        id: chatGpt
        Card {
            SchemaRow { rowId: card.signInRow; stacked: true }
            ChatGptAccount {}
            SchemaRow {
                id: chatGptAccount
                rowId: "openAiCliproxyAccount"
                stacked: true
                AccountSelect { rowId: chatGptAccount.rowId; type: "codex"; width: parent.width }
            }
        }
    }

    Component {
        id: claude
        ServiceCard {
            serviceId: card.serviceId
            SchemaRow { rowId: card.signInRow; stacked: true }
            BrowserAccount { serviceId: card.serviceId; signInRow: card.signInRow }
            SchemaRow {
                id: claudeAccount
                rowId: "anthropicCliproxyAccount"
                stacked: true
                AccountSelect { rowId: claudeAccount.rowId; type: "claude"; width: parent.width }
            }
        }
    }
}
