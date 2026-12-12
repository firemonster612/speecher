pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Templates as T
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import "pages/services"

// The card that fixes one service, over the page that found it can't run,
// so the person never leaves that page: ChatGPT's or Claude's sign-in, This
// computer's part for the job, the job's server, a cloud service's key,
// address and check, or Quick cleanup's download. Open Models (or Open
// This computer) leads to the service's panel on Models.
// openFor(role, serviceId) opens it.
T.Popup {
    id: sheet

    property string role
    property string serviceId
    // The service's group on Models, whose panel the sheet holds part of.
    readonly property var group: ModelText.groupOf(serviceId)
    readonly property string card: group ? group.id : ""
    readonly property string panel: group ? group.panel : ""

    // The item it is declared in, whose page it lies over: the sheet goes
    // with that page when Main puts it away.
    required property Item over
    PageWatch { item: sheet.over; active: sheet.visible; onPutAway: sheet.close() }

    function openFor(role, serviceId) {
        sheet.role = role
        sheet.serviceId = serviceId
        open()
    }
    // From setup it opens Main beside the assistant, leading back to it.
    function openPage() {
        const fromSetup = sheet.contentItem.Window.window?.objectName === "SetupAssistant"
        sheet.close()
        Navigation.follow("models", "service:" + sheet.card, fromSetup ? "setup" : "")
    }

    objectName: "fixSheet"
    parent: T.Overlay.overlay
    modal: true
    focus: true
    width: Math.min(parent ? parent.width - Theme.space6 * 2 : 640, 640)
    // Templates have no size of their own.
    implicitHeight: implicitContentHeight + topPadding + bottomPadding
    x: parent ? (parent.width - width) / 2 : 0
    // Below the title strip of the window it opens in, whose frame starts
    // the window's margin in, so the search field stays clear.
    readonly property var _window: contentItem.Window.window
    y: parent ? Math.max((_window ? _window.margin : 0) + Theme.titleBarHeight + Theme.space4, (parent.height - height) / 3) : 0
    padding: Theme.space6
    transformOrigin: Item.Center

    enter: Transition {
        Ease { property: "opacity"; from: 0; to: 1; duration: Theme.fast }
        Ease { property: "scale"; from: Theme.motionScale(0.96); to: 1; duration: Theme.slow }
    }
    exit: Transition {
        Ease { property: "opacity"; to: 0; duration: Theme.fast; curve: Theme.easeIn }
        Ease { property: "scale"; to: Theme.motionScale(0.98); duration: Theme.fast; curve: Theme.easeIn }
    }
    // The sheet is a small page: page paper, so the card on it reads as one.
    background: Surface { color: Theme.sheet; radius: Theme.radiusPanel }
    T.Overlay.modal: PointerShield {
        color: Theme.scrim
        takesHover: false
        takesWheel: false
        Behavior on opacity { Ease { duration: Theme.fast } }
    }

    contentItem: Column {
        spacing: Theme.space4
        Item {
            width: parent.width
            height: Math.max(heading.implicitHeight, close.height)
            Txt {
                id: heading
                text: ModelText.serviceOf(sheet.role, sheet.serviceId).label
                variant: "title"
                anchors.verticalCenter: parent.verticalCenter
            }
            IconButton {
                id: close
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                iconName: "x"
                tooltip: Words.shell.close
                onClicked: sheet.close()
            }
        }
        Loader {
            id: card
            width: parent.width
            active: sheet.opened || sheet.visible
            sourceComponent: ({ account: signIn, codex: codex, computer: computer, servers: server, cloud: cloud,
                                quickcleanup: quickCleanup })[sheet.panel] || null
        }
        // Unless the card has its own button there.
        TextLink {
            objectName: "openModels"
            visible: !(card.item as ComputerSection)?.leadsToPage
            text: sheet.panel === "computer" ? Schema.row("speechLocalModel").actionLabel : Words.openModels
            onActivated: sheet.openPage()
        }
    }

    Component {
        id: codex
        CodexStatus {}
    }
    // A sign-in through CLI Proxy API brings the rows both services share.
    Component {
        id: signIn
        Column {
            spacing: Theme.sectionGap
            SignInCard {
                id: signInCard
                width: parent.width
                serviceId: sheet.group.account
                fixRole: sheet.role
            }
            Reveal {
                open: signInCard.cliproxy
                CliproxySection {}
            }
        }
    }
    Component {
        id: computer
        ComputerSection {
            part: sheet.role
            onPageRequested: sheet.openPage()
        }
    }
    Component {
        id: server
        ServerSection { role: sheet.role }
    }
    Component {
        id: cloud
        Section {
            CloudServiceRows { serviceId: sheet.card }
        }
    }
    Component {
        id: quickCleanup
        QuickCleanupDownload {}
    }
}
