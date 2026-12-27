import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import Speecher.App

// One service on Services as a card: its name and sign-in state at the top,
// what Speecher found and what the service is used for, then the service's
// settings rows. An expired sign-in offers to renew it; any state can be
// checked again. Rows declared inside follow the head and rule themselves off
// from it; without headShown the card is only those rows.
Card {
    id: root

    required property string serviceId
    // The head's height, and the least it takes, so two cards side by side
    // start their rows at the same height.
    readonly property real naturalHeadHeight: head.implicitHeight + Theme.space4 * 2
    property real minimumHeadHeight: 0
    property bool headShown: true
    // Looked up in services, so the card follows every check.
    readonly property var service: Accounts.services.find(s => s.id === serviceId)
    // Signing in through ChatGPT or Claude Code, whose fixes the
    // card can name; an API key or CLI Proxy API keeps core's words.
    readonly property bool oauth: serviceId === "openai"
        ? [Accounts.authModes.openAi.auto, Accounts.authModes.openAi.chatgpt].includes(Settings.values.openAiAuthMode)
          || (Settings.values.openAiAuthMode === Accounts.authModes.openAi.cliproxy && !Settings.values.cliproxyBaseUrl)
        : serviceId === "anthropic" && Settings.values.anthropicAuthMode === Accounts.authModes.anthropic.oauth
    // The line under the name: what Speecher found, or what to do. CLI
    // Proxy API nothing signs in through has nothing to say: where it looked
    // for account files is beside the point.
    readonly property string detail: serviceId === "cliproxy" && !service.inUse ? "" : Words.signInDetail(service, oauth)

    Reveal {
        open: root.headShown
        Item {
            width: parent.width
            implicitHeight: Math.max(root.naturalHeadHeight, root.minimumHeadHeight)

            Column {
                id: head
                x: Theme.rowInset
                y: Theme.space4
                width: parent.width - Theme.rowInset * 2
                spacing: 3

                Item {
                    width: parent.width
                    height: Math.max(name.implicitHeight, recheck.height)
                    Txt { id: name; text: root.service.name; variant: "heading"; anchors.verticalCenter: parent.verticalCenter }
                    Row {
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.space1
                        StateText {
                            stateId: root.service.state
                            text: Words.signInStates[root.service.state]
                            // A sign-in nothing uses stands in no one's way.
                            tone: root.service.inUse ? States.tone(stateId) : "neutral"
                            anchors.verticalCenter: parent.verticalCenter
                        }
                        IconButton {
                            id: recheck
                            iconName: "refresh-cw"
                            tooltip: Words.checkAgain
                            size: 26
                            enabled: !States.busy(root.service.state)
                            onClicked: Accounts.recheck(root.service.id)
                        }
                    }
                }
                Txt { width: parent.width; text: root.detail; visible: text.length > 0; variant: "small"; tone: "secondary"; wrapMode: Text.WordWrap }
                // The keyring's own reason it didn't answer, behind a Details
                // link, so the card says one plain sentence.
                Reveal {
                    id: why
                    property bool expanded: false
                    open: root.service.state === "unknown" && !!root.service.detail && root.detail !== root.service.detail
                    TextLink {
                        text: Words.details
                        iconName: why.expanded ? "chevron-down" : "chevron-right"
                        onActivated: why.expanded = !why.expanded
                    }
                    Reveal {
                        open: why.expanded
                        Txt {
                            topPadding: Theme.space1
                            width: parent.width
                            text: root.service.detail || ""
                            variant: "small"
                            tone: "secondary"
                            wrapMode: Text.Wrap
                        }
                    }
                }
                Txt { width: parent.width; text: Words.serviceUses[root.service.id] || ""; variant: "small"; tone: "tertiary"; wrapMode: Text.WordWrap }
                Reveal {
                    open: root.service.state === "expired" && !(root.serviceId === "openai" && root.oauth)
                    Item {
                        width: parent.width
                        implicitHeight: signIn.height + Theme.space2
                        Button {
                            id: signIn
                            y: Theme.space2
                            text: Words.signInAgain
                            variant: "primary"
                            size: "small"
                            onClicked: Accounts.renew(root.service.id)
                        }
                    }
                }
            }
        }
    }
}
