pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import Speecher.App
import "app"

Page {
    id: page
    objectName: "generalPage"
    title: Schema.page("general").title
    subtitle: Schema.page("general").subtitle

    property bool _phoneOpen: false

    readonly property var t: ({
        showCode: "Show code",
        hideCode: "Hide code"
    })
    // "Brings over 7 vocabulary terms, 4 snippets and 6 Writing Profiles."
    function phoneSummary(bundle) {
        return "Brings over " + Words.list([
            Words.count(bundle.terms, "vocabulary term", "vocabulary terms"),
            Words.count(bundle.replacements, "snippet", "snippets"),
            Words.count(bundle.profiles, "writing profile", "writing profiles")]) + ". Never your accounts or API keys."
    }
    function phoneNote(state) {
        switch (state) {
        case "sent": return "Sent. Finish the import on your phone."
        case "interrupted": return "Your phone lost the connection. Hide the code and show it again for a new one."
        case "noNetwork": return "This computer isn't on a network. Connect it to the same Wi-Fi as your phone, then show the code again."
        case "failed": return "Speecher couldn't open a network port for your phone."
        default: return "In Speecher for Android, go to Settings, then Import from computer. The code works once, while it shows, on the same network as " + System.computerName + "."
        }
    }
    // The code works only while it shows: hiding the window or closing the
    // dialog takes it away, and showing it again makes a new one.
    function showPhoneCode(open) {
        _phoneOpen = open
        if (open) Phone.start()
        else Phone.stop()
    }
    Connections {
        target: page.Window.window
        function onVisibleChanged() { if (!page.Window.window.visible) page.showPhoneCode(false) }
    }
    Component.onDestruction: Phone.stop()

    // The switch where Speecher can start at login, else how to do it by hand.
    Section {
        SchemaRow { rowId: "launchAtLogin" }
        SchemaRow { rowId: "launchAtLoginGuide" }
    }

    LookSection {}

    Section {
        SchemaRow {
            rowId: "copyToPhone"
            stacked: true
            Button {
                text: page._phoneOpen ? page.t.hideCode : page.t.showCode
                iconName: page._phoneOpen ? "chevron-up" : "qr-code"
                size: "small"
                onClicked: page.showPhoneCode(!page._phoneOpen)
            }
        }
        Reveal {
            open: page._phoneOpen
            Item {
                width: parent.width
                implicitHeight: qr.height + Theme.space4
                QrCode {
                    id: qr
                    x: Theme.rowInset
                    width: 148
                    height: 148
                    // Empty once sent, as the code works once.
                    text: Phone.link
                }
                Column {
                    objectName: "phoneNotes"
                    anchors.left: qr.right
                    anchors.leftMargin: Theme.space4
                    anchors.right: parent.right
                    anchors.rightMargin: Theme.rowInset
                    anchors.verticalCenter: qr.verticalCenter
                    spacing: Theme.space2
                    // Empty until the first code is shown.
                    Txt {
                        width: parent.width
                        text: Phone.bundle.terms === undefined ? "" : page.phoneSummary(Phone.bundle)
                        variant: "small"
                        wrapMode: Text.WordWrap
                    }
                    Txt {
                        width: parent.width
                        text: page.phoneNote(Phone.state)
                        variant: "small"
                        tone: "secondary"
                        wrapMode: Text.WordWrap
                    }
                }
            }
        }
    }
}
