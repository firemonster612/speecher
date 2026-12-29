import QtQuick
import Speecher.Theme

// An add or edit form that opens in place, usually at the top of a card's
// list, instead of a dialog. The caller opens it, decides what saving does
// and closes it on saved or cancelled. A faint fill sets it apart from the
// rows around it. Fields go in the default slot, one per line, each a
// FormField; put two in a Row with spacing Theme.space4 to set them side by
// side. error says why the last save was refused, beside the buttons; the
// caller sets it and clears it. Escape cancels, unless changed says there is
// something to lose.
Reveal {
    id: root

    property string title
    property string saveText
    property string cancelText
    property bool canSave: true
    property string error
    default property alias fields: fieldColumn.data
    // Whether what is typed would be lost, and what to say then.
    property bool changed: false
    property string unsavedText
    // The keys closed it, so what gets the focus back shows its ring.
    property bool byKeys: false
    signal saved()
    signal cancelled()

    // Whether the form can give way to another; with changes it stays and
    // says why.
    function leave() {
        if (!open || !changed) return true
        error = unsavedText
        return false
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
                    spacing: Theme.space2
                    Button { text: root.cancelText; variant: "ghost"; onClicked: { root.byKeys = visualFocus; root.cancelled() } }
                    Button { text: root.saveText; variant: "primary"; enabled: root.canSave; onClicked: { root.byKeys = visualFocus; root.saved() } }
                }
            }
        }
    }
}
