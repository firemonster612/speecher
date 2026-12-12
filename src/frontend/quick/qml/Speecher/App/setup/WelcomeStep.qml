pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import Speecher.App

// What Speecher does, shown as the shortcut that starts it, then the
// sign-ins it already found on this computer, a cloud service's saved key
// among them.
StepPage {
    id: page
    title: Setup.text.welcomeTitle

    readonly property var _found: Accounts.services.filter(s => s.state === "signedIn" && (s.id !== "openai" || ModelText.openAiKey()))
        .map(s => s.id === "openai" ? { id: "openAiApiKey", name: Schema.row("openAiApiKey").label,
                                        state: "signedIn", detail: s.detail } : s)
        .concat(Accounts.chatGpt.signedIn ? [{ id: "openai", name: ModelText.group("chatgpt").label,
                                              state: "signedIn", detail: Accounts.chatGpt.account }] : [])
        .concat(Models.cloudServices.filter(s => s.keySaved).sort(ModelText.byLabel)
                .map(s => ({ id: s.id, name: s.label, state: "signedIn", stateText: Setup.text.keySaved })))

    // The whole idea in one picture: press the shortcut, talk, and the
    // words land where you were typing. Until there is a shortcut, the
    // line says it; where the desktop gives none, the command follows it.
    Plate {
        id: demo
        readonly property var keys: Settings.values.globalShortcut || []
        readonly property bool command: !keys.length && Health.noShortcuts(System.checks)
        implicitHeight: picture.implicitHeight + (keys.length ? 56 : 44)
        height: implicitHeight
        Grow on implicitHeight {}
        Column {
            id: picture
            anchors.centerIn: parent
            width: parent.width - Theme.space6 * 2
            spacing: Theme.space4
            Reveal {
                open: demo.keys.length > 0
                Item {
                    width: parent.width
                    implicitHeight: caps.height + Theme.space2
                    KeyCombo { id: caps; anchors.horizontalCenter: parent.horizontalCenter; keys: demo.keys; size: "large" }
                }
            }
            Txt {
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                text: demo.keys.length ? Setup.text.welcomeHint
                    : demo.command ? Setup.text.welcomeHintCommand
                    : Setup.text.welcomeHintNoKeys
                tone: "secondary"
            }
            Reveal {
                open: demo.command
                Item {
                    width: parent.width
                    implicitHeight: chip.height
                    CommandChip { id: chip; anchors.horizontalCenter: parent.horizontalCenter; command: Schema.row("startCommand").command }
                }
            }
        }
    }

    Txt {
        text: page._found.length ? Setup.text.signInsFound : Setup.text.noSignIns
        variant: page._found.length ? "heading" : "body"
        tone: page._found.length ? "primary" : "secondary"
    }
    Reveal {
        open: page._found.length > 0
        Card {
            RowList {
                id: found
                values: page._found
                delegate: SettingRow {
                    id: foundRow
                    objectName: "signInFound_" + key
                    required property string key
                    required property int index
                    readonly property var service: found.entry(key)
                    first: index === 0 && found.first
                    title: service.name
                    help: Words.signInDetail(service)
                    StateText { stateId: foundRow.service.state; text: foundRow.service.stateText || Words.signInStates[foundRow.service.state] }
                }
            }
        }
    }
}
