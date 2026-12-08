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
// the dialog closes: About marks the news seen when it builds, and General's
// phone code and Audio's microphone test stop when they go.
// Focus moves to the panel when it opens and back where it was when it
// closes; Tab stays inside; Up and Down move through the list; Escape, the close button
// and a press on the scrim close it.
FocusScope {
    id: dialog
    objectName: "settingsDialog"

    // The window's corners, which the scrim follows.
    property real cornerRadius
    readonly property bool shown: Navigation.dialogPage !== ""
    // The page showing, kept while the dialog fades out.
    property string _page
    property Item _returnFocus: null

    visible: shown || opacity > 0
    opacity: shown ? 1 : 0
    Behavior on opacity { Ease { duration: dialog.shown ? Theme.base : Theme.fast } }
    onVisibleChanged: if (!visible) { stack.clear(T.StackView.Immediate); _page = "" }

    onShownChanged: shown ? _open() : _close()
    Component.onCompleted: if (shown) _open()
    Connections {
        target: Navigation
        function onDialogPageChanged() { if (dialog.shown) stack.show(Navigation.dialogPage) }
    }
    function _open() {
        _returnFocus = Window.activeFocusItem
        stack.show(Navigation.dialogPage)
        // On the panel, so Tab goes on to the list without a focus ring on
        // a page that was clicked.
        panel.forceActiveFocus()
    }
    function _close() {
        if (_returnFocus && !trap.inside(_returnFocus)) _returnFocus.forceActiveFocus()
        else focus = false
        _returnFocus = null
    }

    Keys.onEscapePressed: Navigation.closeDialog()
    FocusTrap { id: trap; scope: panel }

    Rectangle {
        anchors.fill: parent
        radius: dialog.cornerRadius
        color: Theme.scrim
        // Takes every press, hover and wheel turn, so nothing under it
        // reacts; a click beside the panel closes, one on it does not.
        MouseArea {
            anchors.fill: parent
            hoverEnabled: true
            onWheel: wheel => wheel.accepted = true
            onClicked: mouse => {
                if (!panel.contains(mapToItem(panel, mouse.x, mouse.y))) Navigation.closeDialog()
            }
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
                onActivated: pageId => Navigation.go(pageId)
            }
        }

        Item {
            id: pane
            x: sideBackground.width + 1
            width: parent.width - x - 1
            height: parent.height

            Item {
                id: header
                width: parent.width
                height: 60
                MorphText {
                    objectName: "settingsTitle"
                    x: Theme.pageInset
                    width: parent.width - x - close.width - Theme.space5
                    anchors.verticalCenter: parent.verticalCenter
                    text: Schema.page(dialog._page).title
                    variant: "display"
                    elide: Text.ElideRight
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

                function show(pageId) {
                    if (pageId === dialog._page && depth > 0) return
                    const pages = Schema.dialogPages
                    const from = pages.findIndex(p => p.id === dialog._page)
                    const to = pages.findIndex(p => p.id === pageId)
                    travel = (to >= from ? 16 : -16) * Theme.movement
                    dialog._page = pageId
                    const url = Qt.resolvedUrl("pages/" + Schema.page(pageId).file)
                    const properties = { inDialog: true }
                    if (depth === 0) push(url, properties, T.StackView.Immediate)
                    else replace(null, url, properties)
                }
            }
        }
    }
}
