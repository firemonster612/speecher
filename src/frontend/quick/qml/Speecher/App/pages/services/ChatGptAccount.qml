pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Backend
import Speecher.Controls
import Speecher.Theme
import Speecher.Wording
import Speecher.App

// The same account signs in for speech and every plan cleanup model.
SettingRow {
    id: row
    readonly property var chat: Accounts.chatGpt
    readonly property var words: Schema.row("openAiAuthMode")

    objectName: "chatGptPlan"
    stacked: true
    title: words.plan
    help: chat.signingIn ? words.waiting
        : chat.signingOut ? words.signingOut
        : chat.busy ? ModelText.checking
        : chat.signedIn ? chat.account || Words.signInStates.signedIn
        : Settings.values.openAiAuthMode === "auto" || ModelText.usesChatGpt("openai") ? words.shared : words.speechOnly

    Column {
        width: parent.width
        spacing: Theme.space2
        Flow {
            width: parent.width
            spacing: Theme.space2
            Button {
                objectName: "chatGptContinue"
                visible: !row.chat.signedIn || row.chat.signingIn
                variant: "primary"
                enabled: row.chat.signingIn || row.chat.available && !row.chat.busy
                text: row.chat.signingIn ? Words.cancel : row.words.continueWith
                onClicked: {
                    if (row.chat.signingIn) Accounts.cancelChatGpt()
                    else Accounts.startChatGpt()
                }
            }
            Button {
                objectName: "chatGptSignOut"
                visible: row.chat.signedIn && !row.chat.signingIn
                enabled: !row.chat.busy
                text: row.words.signOut
                onClicked: Accounts.signOutChatGpt()
            }
            Button {
                visible: !row.chat.signingIn && (!row.chat.available || !!row.chat.error)
                enabled: !row.chat.busy
                text: Words.checkAgain
                onClicked: Accounts.checkChatGptSignIn()
            }
        }
        Reveal {
            open: !!row.chat.error || !row.chat.available && !row.chat.busy
            Txt {
                width: parent.width
                text: row.chat.error || row.words.unavailable
                tone: "negative"
                variant: "small"
                wrapMode: Text.Wrap
            }
        }
    }
}
