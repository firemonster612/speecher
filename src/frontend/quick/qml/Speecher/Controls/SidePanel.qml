pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Window
import QtQuick.Templates as T
import Speecher.Theme

// A panel that slides in over the right side of a page, for something to
// look at or edit beside the page, such as a service's account or a
// profile's editor: a header (an icon, the title, one line of status, the
// header actions and a close button), then its content, which scrolls.
// Put it in Page.overlay, so it lies over the page area while the sidebar and
// the title strip stay usable; a scrim covers the rest of the page.
//
// open() slides it in and moves focus to its first control; changing what it
// shows while open (its title, content) leaves it where it is. Tab stays
// inside; Escape (after an open menu), the close button and a press on the
// scrim close it, giving focus back to what had it, and say closed().
// reveal(item) scrolls the content to an item in it, as Page.reveal does,
// following it until it and what holds it have stopped growing.
// The page hands it every word it shows, closeText (the close button's
// tooltip) included.
//   Page { overlay: SidePanel { id: panel; title: …; closeText: Words.shell.close; SettingRow { … } } }
FocusScope {
    id: panel

    property string title
    property string status
    property string statusTone: "secondary"
    property string iconName
    property string closeText
    property alias headerActions: actions.data
    default property alias content: body.data
    readonly property bool shown: _shown
    signal closed()

    property bool _shown: false
    property Item _returnFocus: null

    function open() {
        if (_shown) return
        _returnFocus = Window.activeFocusItem
        _shown = true
        _focusFirst()
    }
    function close() {
        if (!_shown) return
        _shown = false
        if (_returnFocus && !trap.inside(_returnFocus)) _returnFocus.forceActiveFocus()
        else focus = false
        _returnFocus = null
        closed()
    }
    function reveal(item) {
        _revealed = item
        _revealFrom = scroll.contentY
        if (Theme.movement > 0) scrollTo.restart()
        else { scrollTo.stop(); _revealDone = 1 }
        // A frame comes even with nothing to animate.
        panel.Window.window?.update()
    }
    // Where reveal() is going is read again each frame, once the frame has
    // laid out, until the scroll has ended and no Reveal that holds the item
    // is still growing, so an item still opening, such as a question, and the
    // Reveals around it that grow after it, end whole in view however slowly
    // their growing starts or the frames come. The person's own scroll ends it.
    property Item _revealed: null
    property real _revealFrom
    // How far the scroll has come, 0 to 1.
    property real _revealDone
    function _revealTo() {
        return Math.max(0, Math.min(_revealed.mapToItem(scroll.contentItem, 0, 0).y - Theme.space6,
                                    scroll.contentHeight - scroll.height))
    }
    function _revealGrowing() {
        for (let item = _revealed; item && item !== scroll.contentItem; item = item.parent)
            if ((item as Reveal)?.moving) return true
        return false
    }
    Connections {
        target: panel._revealed ? panel.Window.window : null
        function onAfterAnimating() {
            scroll.contentY = panel._revealFrom + (panel._revealTo() - panel._revealFrom) * panel._revealDone
            if (!scrollTo.running && !panel._revealGrowing()) panel._revealed = null
        }
    }
    // The first control in the content, else the close button.
    function _focusFirst() {
        const first = body.nextItemInFocusChain(true)
        if (first && trap.inside(first)) first.forceActiveFocus(Qt.TabFocusReason)
        else closeButton.forceActiveFocus(Qt.TabFocusReason)
    }

    anchors.fill: parent
    visible: _shown || opacity > 0
    // Once closing, nothing of it, scrim or card, takes a press, hover or
    // wheel turn as it slides out: they go to the page under it.
    enabled: _shown
    opacity: _shown ? 1 : 0
    Behavior on opacity { Ease { duration: panel._shown ? Theme.base : Theme.fast } }
    Keys.onEscapePressed: close()
    FocusTrap { id: trap; scope: card }

    PointerShield { anchors.fill: parent; color: Theme.scrim; around: card; onCloseRequested: panel.close() }

    Item {
        id: card
        width: Math.min(520, panel.width)
        height: panel.height
        x: panel.width - width + (panel._shown ? 0 : 40 * Theme.movement)
        Behavior on x { Ease { duration: panel._shown ? Theme.slow : Theme.base; curve: panel._shown ? Theme.easeOut : Theme.easeIn } }

        Surface { anchors.fill: parent; radius: Theme.radiusPanel; color: Theme.sheet }

        Item {
            id: header
            width: parent.width
            height: Math.max(Theme.controlHeight, headText.implicitHeight) + Theme.space5 * 2
            Row {
                id: headLead
                x: Theme.space6
                width: parent.width - x - tail.width - Theme.space4 * 2
                anchors.verticalCenter: parent.verticalCenter
                spacing: Theme.space3
                Icon {
                    visible: panel.iconName.length > 0
                    name: panel.iconName
                    size: 20
                    color: Theme.text
                    anchors.verticalCenter: parent.verticalCenter
                }
                Column {
                    id: headText
                    width: parent.width - (panel.iconName.length > 0 ? 20 + parent.spacing : 0)
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 2
                    MorphText { width: parent.width; text: panel.title; variant: "heading"; strong: true; elide: Text.ElideRight }
                    MorphText {
                        visible: panel.status.length > 0
                        width: parent.width
                        text: panel.status
                        variant: "small"
                        tone: panel.statusTone
                        wrap: true
                    }
                }
            }
            Row {
                id: tail
                anchors.right: parent.right
                anchors.rightMargin: Theme.space4
                anchors.verticalCenter: parent.verticalCenter
                spacing: Theme.space2
                Row { id: actions; spacing: Theme.space2; anchors.verticalCenter: parent.verticalCenter }
                IconButton {
                    id: closeButton
                    objectName: "sidePanelClose"
                    iconName: "x"
                    tooltip: panel.closeText
                    anchors.verticalCenter: parent.verticalCenter
                    onClicked: panel.close()
                }
            }
            Rectangle { anchors.bottom: parent.bottom; x: 1; width: parent.width - 2; height: 1; color: Theme.rule }
        }

        Ease { id: scrollTo; objectName: "sidePanelRevealScroll"; target: panel; property: "_revealDone"; from: 0; to: 1; duration: Theme.page; curve: Theme.easeInOut }
        Flickable {
            id: scroll
            objectName: "sidePanelScroll"
            anchors.top: header.bottom
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 1
            width: parent.width
            contentWidth: width
            contentHeight: body.implicitHeight + Theme.space6 * 2
            boundsBehavior: Flickable.StopAtBounds
            // A mouse drags nothing on a desktop; touch still does.
            acceptedButtons: Qt.NoButton
            WheelScroll {
                onScrolled: {
                    scrollTo.stop()
                    panel._revealed = null
                }
            }
            clip: true
            T.ScrollBar.vertical: ScrollBar {}

            Column {
                id: body
                x: Theme.space6
                y: Theme.space6
                width: scroll.width - Theme.space6 * 2
                spacing: Theme.sectionGap
            }
        }
    }
}
