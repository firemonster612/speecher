import QtQuick
import Speecher.Backend
import Speecher.Controls
import Speecher.Theme
import Speecher.Wording

// Signs Speecher in to Google or Claude and out, while that service signs in
// with the browser.
SettingRow {
    id: row
    // The service in Accounts, and its Sign in with row.
    required property string serviceId
    required property string signInRow
    readonly property var words: Schema.row(signInRow)
    readonly property var signIn: Accounts.browserSignIns[serviceId]
    readonly property bool signingIn: signIn.signingIn
    readonly property bool signedIn: (Accounts.services.find(s => s.id === serviceId) || {}).found === "signedIn"

    objectName: "browserAccount_" + serviceId
    shown: Settings.values[signInRow] === "speecher"
    stacked: true
    title: words.account
    help: signingIn ? words.waiting : ""

    Column {
        width: parent.width
        spacing: Theme.space2
        Button {
            objectName: "browserSignInButton_" + row.serviceId
            variant: row.signedIn || row.signingIn ? "secondary" : "primary"
            text: row.signingIn ? Words.cancel : row.signedIn ? row.words.signOut : row.words.continueWith
            onClicked: {
                if (row.signingIn) Accounts.cancelBrowserSignIn(row.serviceId)
                else if (row.signedIn) Accounts.signOutBrowser(row.serviceId)
                else Accounts.startBrowserSignIn(row.serviceId)
            }
        }
        Reveal {
            open: !!row.signIn.error
            Txt {
                width: parent.width
                text: row.signIn.error
                tone: "negative"
                variant: "small"
                wrapMode: Text.Wrap
            }
        }
    }
}
