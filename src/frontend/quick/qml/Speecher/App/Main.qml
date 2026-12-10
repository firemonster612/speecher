import QtQuick
import QtQuick.Window
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording

// The main window: sidebar on the window background, the current page on an
// inset panel, the Settings dialog over both while it is open, the search
// palette above that, and toasts above everything. Search's field sits in
// the title strip. The host opens it, hides it on close and opens the setup
// assistant itself.
// Once removing Speecher has deleted the settings, only quitting is left: the
// window shows only the removal's report, and closing it quits, as the
// report's button does, whether removal finishes before the close or after.
ClientWindow {
    id: window
    // Smaller on a screen without the room, such as an 800 pixel high one.
    width: Math.min(1240, Screen.desktopAvailableWidth)
    height: Math.min(820, Screen.desktopAvailableHeight)
    minimumWidth: 900
    minimumHeight: 600
    visible: true
    title: Words.shell.appName
    // Whether the sidebar's pages are built ahead, in the background, once
    // the window has drawn its first. The host turns it off under tests, so
    // a test builds only the pages it opens.
    property bool buildsAhead: true
    readonly property bool settingsDeleted: Removal.report.settingsDeleted === true
    readonly property bool leftToQuit: settingsDeleted && !visible
    // Search and Settings opened while removal ran go with the rest of the
    // window.
    onSettingsDeletedChanged: if (settingsDeleted) { searchPalette.close(); Navigation.closeDialog() }
    onLeftToQuitChanged: if (leftToQuit) System.quit()

    // What the search palette blurs. Clear while translucent, so the
    // window's own paper shows the desktop.
    Rectangle {
        id: content
        anchors.fill: parent
        radius: window.cornerRadius
        color: Theme.translucent ? "transparent" : Theme.paper

        Sidebar {
            id: sidebar
            objectName: "sidebar"
            visible: !window.settingsDeleted
            width: Theme.sidebarWidth
            height: parent.height
        }

        Sheet {
            visible: !window.settingsDeleted
            side: sidebar

            // The page showing. Not a StackView, which drops every press
            // while a page moves (Qt 6.11's QQuickStackView filters its
            // children's presses while busy), so a press on a page right
            // after it appears reaches it.
            Item {
                id: stack
                objectName: "mainStack"
                anchors.fill: parent
                anchors.margins: 1
                clip: true

                property Item currentItem: null
                // Pages move the way the sidebar does: going down the list,
                // the new page rises from below; going up, it drops in.
                property int travel: 24
                property int _index: 0
                function show(pageId) {
                    const index = Schema.sidebarPages.findIndex(p => p.id === pageId)
                    travel = (index >= _index ? 24 : -24) * Theme.movement
                    _index = index
                    const old = currentItem
                    const page = _page(pageId)
                    // One still fading out turns back from where it is.
                    const leaving = page.parent === stack
                    page.parent = stack
                    page.z = 1
                    page.width = Qt.binding(() => stack.width)
                    page.height = Qt.binding(() => stack.height)
                    currentItem = page
                    if (old) {
                        arrive.stop()
                        // A control on it that has the keys gives them up.
                        for (let item = window.activeFocusItem; item; item = item.parent)
                            if (item === old) { stack.forceActiveFocus(); break }
                        old.z = 0
                        old.showing = false
                        leave.createObject(old, { page: old, travel: travel, faded: () => stack._putAway(old) })
                        if (!leaving) { page.opacity = 0; page.y = travel }
                        arrive.page = page
                        arrive.start()
                    }
                    page.showing = true
                }
                ParallelAnimation {
                    id: arrive
                    property Item page
                    Ease { target: arrive.page; property: "opacity"; to: 1; duration: Theme.slow }
                    Ease { target: arrive.page; property: "y"; to: 0; duration: Theme.page }
                }
                // Over the page as it goes, so the page stays as it was drawn
                // while the pointer can't reach it. Then the page is put away,
                // unless it shows again first.
                Component {
                    id: leave
                    PointerShield {
                        id: leaving
                        required property Page page
                        required property real travel
                        // Called once the page has faded out, unless it showed again
                        // first.
                        required property var faded
                        anchors.fill: parent
                        // Over its overlay too.
                        z: 2
                        ParallelAnimation {
                            id: fade
                            running: true
                            Ease { target: leaving.page; property: "opacity"; to: 0; duration: Theme.fast; curve: Theme.easeIn }
                            Ease { target: leaving.page; property: "y"; to: -leaving.travel / 2; curve: Theme.easeIn }
                            onFinished: { leaving.faded(); leaving.destroy() }
                        }
                        Connections {
                            target: leaving.page
                            function onOpened() { fade.stop(); leaving.destroy() }
                        }
                    }
                }

                // Each sidebar page's build, by page id, from when Main
                // starts it. A page is built once and kept.
                property var _builds: ({})
                // The page pageId names, built now, or finished now if it is
                // still being built ahead.
                function _page(pageId) {
                    const build = _builds[pageId] || _build(pageId, Qt.Synchronous)
                    if (build.status !== Component.Ready) build.forceCompletion()
                    return build.object
                }
                // Builds pageId's page put away, out of the window, at the
                // size it shows at, so its content lays out once.
                function _build(pageId, mode) {
                    const build = Qt.createComponent(Qt.resolvedUrl("pages/" + Schema.page(pageId).file))
                                    .incubateObject(stack, { parent: null, showing: false, width: stack.width, height: stack.height }, mode)
                    _builds[pageId] = build
                    return build
                }
                // Out of the window, a page takes no press, hover, wheel,
                // key or focus, Tab and assistive tech pass it by, and it
                // draws nothing. Its size stays as it is until it shows.
                function _putAway(page) {
                    page.parent = null
                    page.width = stack.width
                    page.height = stack.height
                }

                // Once the window has drawn its first page, the other
                // sidebar pages are built ahead, one after another between
                // frames, so a click on one shows it at once.
                property bool _drawn: false
                Connections {
                    target: stack._drawn ? null : window
                    function onFrameSwapped() { stack._drawn = true }
                }
                readonly property bool _buildsAhead: window.buildsAhead && _drawn
                on_BuildsAheadChanged: _buildNext()
                function _buildNext() {
                    const next = Schema.sidebarPages.find(p => !_builds[p.id])
                    if (!_buildsAhead || !next) return
                    _build(next.id, Qt.Asynchronous).onStatusChanged = status => {
                        if (status === Component.Ready) stack._buildNext()
                    }
                }

                Component.onCompleted: show(Navigation.current)
                Connections {
                    target: Navigation
                    function onCurrentChanged() { stack.show(Navigation.current) }
                }
                Connections {
                    target: stack.currentItem as Page
                    function onBackPicked() { Navigation.goBack() }
                }
                // The way back from a page a link opened, to the page or the
                // setup assistant it came from.
                Binding {
                    target: stack.currentItem as Page
                    property: "backText"
                    value: Navigation.returnTo === "" ? ""
                         : Navigation.returnTo === "setup" ? Words.shell.backToSetup
                         : Words.shell.backTo(Schema.page(Navigation.returnTo).title)
                }
            }
        }

        SettingsDialog {
            id: settingsDialog
            anchors.fill: parent
            cornerRadius: window.cornerRadius
        }
    }

    // Search's field, centred over the page area between the sidebar and
    // the window buttons.
    titleContent: SearchTrigger {
        visible: !window.settingsDeleted
        readonly property real _area: content.width - Theme.sidebarWidth
        width: Math.min(implicitWidth, _area - 2 * 120)
        x: Theme.sidebarWidth + (_area - width) / 2
        y: (window.titleBarHeight - height) / 2
        // The palette's own field takes its place while it is open.
        opacity: searchPalette.shown ? 0 : 1
        enabled: !searchPalette.shown
        Behavior on opacity { Ease { duration: Theme.fast } }
        onActivated: searchPalette.open()
    }

    RemovalReport {
        objectName: "removalReport"
        visible: window.settingsDeleted
        anchors.centerIn: content
        width: Math.min(640, content.width - 96)
    }

    SearchPalette {
        id: searchPalette
        objectName: "searchPalette"
        anchors.fill: parent
        backdrop: content
        cornerRadius: window.cornerRadius
    }

    // Notes posted to Toaster rise in at the bottom, over everything.
    Toast {}

    Shortcut { sequence: "Ctrl+K"; enabled: !window.settingsDeleted; onActivated: searchPalette.shown ? searchPalette.close() : searchPalette.open() }
    // Find's one owner, so no page's own shortcut makes it ambiguous.
    Shortcut {
        sequence: "Ctrl+F"
        enabled: !window.settingsDeleted
        onActivated: {
            const field = settingsDialog.shown ? null : (stack.currentItem as Page)?.findField
            if (field && !searchPalette.shown) field.forceActiveFocus()
            else searchPalette.open()
        }
    }
}
