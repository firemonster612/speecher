pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording

// The window's sidebar: the app mark, the pages in one flat list with a
// selection that glides between them, and at its foot the update note, the
// speech model in use with its state, and Settings, which opens the Settings
// dialog on the page it showed last.
// Tab reaches the pages and the foot; up and down arrows move between the
// pages, and Return or Space opens one.
Item {
    id: sidebar

    // Scrolls the page list just enough to show item, which has focus.
    function _keepInView(item) { navFlick.contentY = _viewY(item) }
    // Where the page list scrolls to show item, moving as little as it can.
    function _viewY(item) {
        const top = item.mapToItem(nav, 0, 0).y
        const y = Math.min(navFlick.contentY, top)
        return Math.max(0, Math.max(y, top + item.height - navFlick.height))
    }

    // App mark ------------------------------------------------------------
    // In the window's title strip, which lies over it.
    Brand {
        id: brand
        width: parent.width
        title: Words.shell.appName
        detail: Words.shortVersion(Updates.version)
        compactDetail: Words.versionNumber(Updates.version)
        detailTip: Words.version(Updates.version)
    }

    // Pages ---------------------------------------------------------------
    Flickable {
        id: navFlick
        anchors.top: brand.bottom
        anchors.topMargin: Theme.space2
        anchors.bottom: foot.top
        anchors.bottomMargin: Theme.space2
        width: parent.width
        contentHeight: nav.implicitHeight
        boundsBehavior: Flickable.StopAtBounds
        // A mouse drags nothing on a desktop; touch still does.
        acceptedButtons: Qt.NoButton
        WheelScroll {}
        clip: true

        NavList {
            id: nav
            x: 12
            width: parent.width - 24
            pages: Schema.sidebarPages
            currentId: Navigation.current
            gapAfter: "recordings"
            onActivated: pageId => Navigation.go(pageId)
            onEntryFocused: entry => sidebar._keepInView(entry)
            // A page opened from search or a link can be out of view.
            onEntryMarked: entry => { showTarget.entry = entry; showTarget.restart() }
        }
        Timer {
            id: showTarget
            property Item entry
            interval: Theme.slow
            onTriggered: {
                if (!entry) return
                if (Theme.movement === 0) { sidebar._keepInView(entry); return }
                scrollNav.to = sidebar._viewY(entry)
                scrollNav.restart()
            }
        }
        Ease { id: scrollNav; target: navFlick; property: "contentY"; duration: Theme.base }
    }

    // Foot ----------------------------------------------------------------
    // Bottom up: Settings, the speech model in use with its state, and the
    // update note while an update waits for a restart.
    Column {
        id: foot
        anchors.bottom: parent.bottom
        anchors.bottomMargin: Theme.space3
        x: 12
        width: parent.width - 24
        spacing: Theme.space2

        Reveal {
            open: Updates.state === "ready" && Updates.attention
            Item {
                width: parent.width
                height: updateLink.height + Theme.space1
                TextLink {
                    id: updateLink
                    objectName: "updateNote"
                    x: 10
                    maximumWidth: parent.width - x
                    iconName: "arrow-down-to-line"
                    text: Words.updateReady(Updates.availableVersion)
                    variant: "labelSmall"
                    onActivated: Navigation.go("about")
                }
            }
        }

        // The speech model and its state, opening the page that fixes what
        // the state says.
        Rectangle {
            id: statusCard
            objectName: "dictationStatus"
            width: parent.width
            height: statusText.height + Theme.space3 * 2
            radius: Theme.radiusLarge
            color: statusTap.pressed ? Theme.fillStrong : statusHover.hovered ? Theme.fill : "transparent"
            border.width: 1
            border.color: statusHover.hovered ? Theme.borderStrong : Theme.border
            Behavior on color { EaseColor {} }
            Behavior on border.color { EaseColor {} }

            Column {
                id: statusText
                x: Theme.space3
                y: Theme.space3
                width: parent.width - Theme.space3 * 2
                spacing: 2
                Txt {
                    objectName: "dictationModel"
                    width: parent.width
                    text: DictationStatus.model
                    variant: "label"
                    strong: true
                    elide: Text.ElideRight
                }
                MorphText {
                    objectName: "dictationStatusLine"
                    width: parent.width
                    text: DictationStatus.stateLine
                    wrap: true
                    variant: "small"
                    tone: DictationStatus.warns ? "warning" : "secondary"
                }
                // A model chosen on Models that waits for its download or
                // sign-in check.
                Reveal {
                    open: DictationStatus.next.length > 0
                    Txt {
                        objectName: "dictationNextLine"
                        width: parent.width
                        text: DictationStatus.next
                        variant: "small"
                        tone: "secondary"
                        elide: Text.ElideRight
                    }
                }
            }
            HoverHandler { id: statusHover; cursorShape: Qt.PointingHandCursor }
            TapHandler { id: statusTap; onTapped: sidebar._openStatus() }
            activeFocusOnTab: true
            Keys.onReturnPressed: { statusFocus.keyed(); sidebar._openStatus() }
            Keys.onSpacePressed: { statusFocus.keyed(); sidebar._openStatus() }
            FocusVisible { id: statusFocus }
            FocusRing { target: statusCard; shown: statusFocus.shown }
            Accessible.role: Accessible.Button
            Accessible.name: DictationStatus.model
            Accessible.description: DictationStatus.stateLine
            Accessible.onPressAction: sidebar._openStatus()
        }

        NavEntry {
            objectName: "settingsEntry"
            width: parent.width
            iconName: "settings"
            text: Words.shell.settings
            warning: DictationStatus.settingsProblem
            warningText: DictationStatus.t.settingsStop
            Accessible.role: Accessible.Button
            onActivated: Navigation.openSettings()
        }
    }

    function _openStatus() {
        if (DictationStatus.fixRow) Navigation.goToRow(DictationStatus.fixPage, DictationStatus.fixRow)
        else Navigation.go(DictationStatus.fixPage)
    }
}
