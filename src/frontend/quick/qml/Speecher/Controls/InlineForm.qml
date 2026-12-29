import QtQuick
import Speecher.Theme

// An add or edit form that opens in place, usually at the top of a card's
// list, instead of a dialog. The caller opens it, decides what saving does
// and closes it on saved or cancelled. A faint fill sets it apart from the
// rows around it. Fields go in the default slot, one per line, each a
// FormField; put two in a Row with spacing Theme.space4 to set them side by
// side. error says why the last save was refused, beside the buttons; the
// caller sets it.
// Opening, it takes the keys and comes into view. Given holds, what its
// fields hold as one string, it knows when there is something to lose: then
// Escape, and leave(), which a page asks before anything takes the form's
// place, keep it open and say unsavedText. show() opens it, or starts it
// over for another entry.
Reveal {
    id: root

    property string title
    property string saveText
    property string cancelText
    property bool canSave: true
    property string error
    default property alias fields: fieldColumn.data
    property string holds
    property string unsavedText
    property string _opened
    readonly property bool changed: holds !== _opened
    onChangedChanged: if (!changed && error === unsavedText) error = ""
    // Closing, what had the keys as it opened gets them back; off where the
    // form stood in for a row, which takes them itself.
    property bool returnsFocus: true
    property Item _opener: null
    // The keys closed it, so what gets the focus back shows its ring.
    property bool byKeys: false
    signal saved()
    signal cancelled()

    onOpenChanged: {
        if (open) {
            _opener = Window.activeFocusItem
            _start()
        } else if (returnsFocus && _opener) {
            _opener.forceActiveFocus(byKeys ? Qt.TabFocusReason : Qt.MouseFocusReason)
        }
    }
    function show() { open ? _start() : open = true }
    function _start() {
        _opened = holds
        error = ""
        _bringIntoView()
        // Once it shows: the focus chain passes by what doesn't yet.
        Qt.callLater(_focusFirst)
    }
    function _focusFirst() { if (open) fieldColumn.nextItemInFocusChain(true).forceActiveFocus(Qt.TabFocusReason) }
    function leave() {
        if (!open || !changed) return true
        error = unsavedText
        _bringIntoView()
        let item = Window.activeFocusItem
        while (item && item !== root) item = item.parent
        if (!item) Qt.callLater(_focusFirst)
        return false
    }
    function _bringIntoView() {
        let item = parent
        while (item && !(item as Page) && !(item as SidePanel)) item = item.parent
        if (item as Page) (item as Page).bringIntoView(root)
        else if (item) (item as SidePanel).reveal(root)
    }
    Keys.onEscapePressed: { byKeys = true; if (leave()) cancelled() }

    Item {
        width: parent.width
        implicitHeight: form.implicitHeight + Theme.space5 * 2

        Rectangle {
            anchors.fill: parent
            anchors.margins: Theme.washInset
            radius: Theme.washRadius
            color: Theme.fill
        }
        Column {
            id: form
            x: Theme.rowInset
            y: Theme.space5
            width: parent.width - Theme.rowInset * 2
            spacing: Theme.space4

            Txt { visible: text.length > 0; text: root.title; variant: "heading" }
            Column {
                id: fieldColumn
                width: parent.width
                spacing: Theme.space4
            }
            // The error sits beside the buttons, so it never moves them.
            Item {
                width: parent.width
                implicitHeight: Math.max(why.implicitHeight, buttons.implicitHeight)
                Txt {
                    id: why
                    width: parent.width - buttons.width - Theme.space4
                    anchors.verticalCenter: parent.verticalCenter
                    text: root.error
                    variant: "small"
                    tone: "negative"
                    wrapMode: Text.WordWrap
                }
                Row {
                    id: buttons
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.space2
                    Button { text: root.cancelText; variant: "ghost"; onClicked: { root.byKeys = visualFocus; root.cancelled() } }
                    Button { text: root.saveText; variant: "primary"; enabled: root.canSave; onClicked: { root.byKeys = visualFocus; root.saved() } }
                }
            }
        }
    }
}
