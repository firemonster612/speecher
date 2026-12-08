pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Window
import QtQuick.Templates as T
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording

// The Settings dialog: a scrim over the window's content and a panel with
// the dialog's pages listed on the left and the one Navigation.dialogPage
// names on the right, under its title. It is an item in the window rather
// than a popup, so search and toasts draw over it.
// Each page is built while it shows and destroyed when another is chosen or
// the dialog closes: General's phone code and Audio's microphone test stop
// when they go.
// A page's fold (Schema.folds) shows in the page's place, under its title
// and a way back to the page, as a page change moves. Its row on the page
// opens it, and so does landing on a row in it; Escape and the way back
// return to the page, and Settings opens the dialog on the fold it showed
// last. What's new is About's fold, and marks the news seen when it builds.
// A page the setup assistant's link opened offers the way back to setup.
// Focus moves to the panel when it opens and back where it was when it
// closes; the first Tab goes to the showing page's entry and Tab stays
// inside; Up and Down move through the list; Escape from a fold gives focus
// to the fold's row; Escape on a page, the close button and a press on the
// scrim close it.
FocusScope {
    id: dialog
    objectName: "settingsDialog"

    // The window's corners, which the scrim follows.
    property real cornerRadius
    readonly property bool shown: Navigation.dialogPage !== ""
    // The page showing and its fold, or "" for the page itself, kept while
    // the dialog fades out.
    property string _page
    property string _fold
    // The page and fold showing when the dialog last closed.
    property var _last: ({ page: "", fold: "" })
    property Item _returnFocus: null

    visible: shown || opacity > 0
    opacity: shown ? 1 : 0
    Behavior on opacity { Ease { duration: dialog.shown ? Theme.base : Theme.fast } }
    onVisibleChanged: if (!visible) { stack.clear(T.StackView.Immediate); _page = ""; _fold = "" }

    onShownChanged: shown ? _open() : _close()
    Component.onCompleted: if (shown) { _open(); _sync() }
    Connections {
        target: Navigation
        // After every go, goToRow and follow, once the page and the row are set.
        function onRequested() { if (dialog.shown) dialog._sync() }
    }
    function _open() {
        _returnFocus = Window.activeFocusItem
        // On the panel, so Tab goes on to the list without a focus ring on
        // a page that was clicked.
        panel.forceActiveFocus()
    }
    function _close() {
        _last = { page: _page, fold: _fold }
        if (_returnFocus && !trap.inside(_returnFocus)) _returnFocus.forceActiveFocus()
        else focus = false
        _returnFocus = null
    }
    // Shows the page Navigation asks for, in the fold the row it lands on is
    // in, or the fold asked for by its id, which has no row to land on.
    // Asked for without a row, the page shows without a fold, except the
    // page the dialog closed on, which opens again in the fold it showed.
    function _sync() {
        const page = Navigation.dialogPage
        const row = Navigation.pendingRow
        const asked = Schema.fold(row)
        const holding = Schema.fold(Schema.row(row).fold)
        let fold = null
        if (asked && asked.page === page) {
            fold = asked
            Navigation.pendingRow = ""
        } else if (holding && holding.page === page) {
            fold = holding
        } else if (!row) {
            fold = Schema.fold(_page === "" && page === _last.page ? _last.fold : "")
        }
        // Where the computer lacks what a fold needs, its rows are the page's.
        stack.show(page, fold && Schema.available(fold, need => System[need]) ? fold.id : "")
    }
    function _closeFold() { stack.show(_page, "") }
    function _find(item, name) {
        if (item.objectName === name) return item
        for (const child of item.children) {
            const found = _find(child, name)
            if (found) return found
        }
        return null
    }

    Keys.onEscapePressed: {
        if (!_fold) { Navigation.closeDialog(); return }
        const row = "fold_" + _fold
        _closeFold()
        _find(stack.currentItem, row)?.forceActiveFocus(Qt.OtherFocusReason)
    }
    FocusTrap { id: trap; scope: panel; first: list.markedEntry }

    Rectangle {
        anchors.fill: parent
        radius: dialog.cornerRadius
        color: Theme.scrim
        // Takes every press, hover and wheel turn, so nothing under it
        // reacts; a click beside the panel closes, one on it does not. Qt 6
        // still shows a press an item accepted to the pointer handlers
        // under it, so a handler's exclusive grab takes the presses,
        // leaving those the panel's controls grab to them.
        TapHandler {
            acceptedButtons: Qt.AllButtons
            gesturePolicy: TapHandler.WithinBounds
            grabPermissions: PointerHandler.TakeOverForbidden
            onTapped: (point, button) => {
                if (button === Qt.LeftButton && !panel.contains(panel.mapFromItem(null, point.scenePosition))) Navigation.closeDialog()
            }
        }
        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.NoButton
            hoverEnabled: true
            onWheel: wheel => wheel.accepted = true
        }
    }

    Item {
        id: panel
        // Never larger than the window less a margin, nor smaller than the
        // list needs.
        width: Math.max(list.width + 320, Math.min(880, dialog.width - Theme.space8 * 2))
        height: Math.max(side.needs, Math.min(640, dialog.height - Theme.space8 * 2))
        x: (dialog.width - width) / 2
        y: (dialog.height - height) / 2 + (dialog.shown ? 0 : 12 * Theme.movement)
        scale: dialog.shown ? 1 : Theme.motionScale(0.97)
        Behavior on y { Ease { duration: Theme.slow } }
        Behavior on scale { Ease { duration: Theme.slow } }

        Surface { anchors.fill: parent; radius: Theme.radiusPanel; color: Theme.sheet }

        // The list of pages, on the window's paper.
        Rectangle {
            id: sideBackground
            x: 1
            y: 1
            width: list.width + Theme.space3 * 2
            height: parent.height - 2
            color: Theme.paper
            topLeftRadius: Theme.radiusPanel - 1
            bottomLeftRadius: Theme.radiusPanel - 1
            Rectangle { anchors.right: parent.right; width: 1; height: parent.height; color: Theme.rule }
        }
        Column {
            id: side
            x: Theme.space3 + 1
            y: Theme.space5
            spacing: Theme.space3
            // The panel's least height, to show the whole list.
            readonly property real needs: y + height + Theme.space5
            Txt { id: heading; x: 10; text: Words.shell.settings; variant: "heading" }
            NavList {
                id: list
                objectName: "settingsList"
                width: 176
                pages: Schema.dialogPages
                currentId: dialog._page
                icons: false
                // The page showing, chosen again, leaves its fold.
                onActivated: pageId => pageId === dialog._page ? dialog._closeFold() : Navigation.go(pageId)
            }
        }

        Item {
            id: pane
            x: sideBackground.width + 1
            width: parent.width - x - 1
            height: parent.height

            // The page's title, or a fold's under the way back to its page.
            Item {
                id: header
                width: parent.width
                height: Math.max(60, titles.height + Theme.space4 * 2)
                Column {
                    id: titles
                    x: Theme.pageInset
                    width: parent.width - x - close.width - Theme.space5
                    anchors.verticalCenter: parent.verticalCenter
                    Reveal {
                        open: dialog._fold !== ""
                        TextLink {
                            objectName: "foldBack"
                            text: Words.shell.backTo(Schema.page(dialog._page).title)
                            iconName: "arrow-left"
                            onActivated: dialog._closeFold()
                        }
                        Item { width: 1; height: Theme.space2 }
                    }
                    // The setup assistant's link to this page, once out of
                    // any fold it landed in.
                    Reveal {
                        open: dialog._fold === "" && Navigation.returnTo === "setup"
                        TextLink {
                            objectName: "setupBack"
                            text: Words.shell.backToSetup
                            iconName: "arrow-left"
                            onActivated: Navigation.goBack()
                        }
                        Item { width: 1; height: Theme.space2 }
                    }
                    MorphText {
                        objectName: "settingsTitle"
                        width: parent.width
                        text: dialog._fold ? Schema.fold(dialog._fold).title : Schema.page(dialog._page).title
                        variant: "display"
                        elide: Text.ElideRight
                    }
                }
                IconButton {
                    id: close
                    objectName: "settingsClose"
                    anchors.right: parent.right
                    anchors.rightMargin: Theme.space4
                    anchors.verticalCenter: parent.verticalCenter
                    iconName: "x"
                    tooltip: Words.shell.close
                    onClicked: Navigation.closeDialog()
                }
            }

            T.StackView {
                id: stack
                anchors.top: header.bottom
                anchors.bottom: parent.bottom
                anchors.bottomMargin: 1
                width: parent.width
                clip: true

                // Pages move the way the list does, as Main's do.
                property int travel: 16
                replaceEnter: Transition {
                    ParallelAnimation {
                        Ease { property: "opacity"; from: 0; to: 1; duration: Theme.base }
                        Ease { property: "y"; from: stack.travel; to: 0; duration: Theme.slow }
                    }
                }
                replaceExit: Transition {
                    Ease { property: "opacity"; to: 0; duration: Theme.fast; curve: Theme.easeIn }
                }

                // Into a fold and down the list move one way, out of a fold
                // and up the list the other.
                function show(pageId, foldId) {
                    if (pageId === dialog._page && foldId === dialog._fold && depth > 0) return
                    const pages = Schema.dialogPages
                    const from = pages.findIndex(p => p.id === dialog._page)
                    const to = pages.findIndex(p => p.id === pageId)
                    travel = ((to === from ? foldId !== "" : to > from) ? 16 : -16) * Theme.movement
                    dialog._page = pageId
                    dialog._fold = foldId
                    const url = Qt.resolvedUrl("pages/" + (foldId ? Schema.fold(foldId) : Schema.page(pageId)).file)
                    const properties = { inDialog: true }
                    if (depth === 0) push(url, properties, T.StackView.Immediate)
                    else replace(null, url, properties)
                }
            }
        }
    }
}
