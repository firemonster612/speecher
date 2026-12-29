pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Templates as T
import Speecher.Theme

// A dropdown. options: [{ id, label, help?, icon?, badge?, enabled? }]. The menu
// grows open from the button's corner and each option can carry a line of
// help; its entries are the same MenuItem a Menu shows, greyed out and not
// chosen when enabled is false. It shows currentId and only asks for a
// change through chosen: the caller sets currentId. With wrap, a label too
// long for the button takes a second line rather than being cut off. With no
// options, the menu says emptyText.
T.ComboBox {
    id: control

    property var options: []
    property string currentId: options.length ? options[0].id : ""
    property string placeholder
    property string emptyText
    // At least as wide as the button, and wide enough for the options.
    property int menuWidth: menu.fitWidth(options.length ? options : [{ help: emptyText }], width)
    property bool wrap: false
    signal chosen(string id)

    model: options
    textRole: "label"
    valueRole: "id"
    readonly property int _index: options.findIndex(o => o.id === currentId)
    currentIndex: _index
    // The template moves currentIndex itself, to the pick and to the first
    // entry when the options are replaced; tie it back to currentId, which
    // only the caller changes.
    onActivated: index => {
        if (options[index].enabled !== false) chosen(options[index].id)
        currentIndex = Qt.binding(() => _index)
    }
    onModelChanged: currentIndex = Qt.binding(() => _index)
    onOptionsChanged: menu.measured = 0

    implicitHeight: Math.max(Theme.controlHeight, label.implicitHeight + 12)
    implicitWidth: Theme.selectWidth
    hoverEnabled: true
    focusPolicy: Qt.StrongFocus
    leftPadding: 11
    rightPadding: 30
    opacity: enabled ? 1 : Theme.disabledOpacity

    readonly property var _current: currentIndex >= 0 ? options[currentIndex] : null

    background: Rectangle {
        id: bg
        radius: Theme.radius
        color: control.pressed ? Theme.surfacePressed : control.hovered || control.popup.visible ? Theme.surfaceHover : Theme.surface
        border.width: 1
        border.color: control.hovered || control.popup.visible ? Theme.borderStrong : Theme.border
        FocusRing { target: bg; shown: control.visualFocus }
    }
    contentItem: Row {
        spacing: 7
        Icon {
            visible: !!(control._current && control._current.icon)
            name: control._current && control._current.icon ? control._current.icon : ""
            size: 14
            anchors.verticalCenter: parent.verticalCenter
        }
        Txt {
            id: label
            text: control._current ? control._current.label : control.placeholder
            // A placeholder asks for a choice, so it reads more strongly
            // than a field's hint, apart from a disabled Select.
            tone: control._current ? "primary" : "secondary"
            variant: "label"
            elide: Text.ElideRight
            wrapMode: control.wrap ? Text.Wrap : Text.NoWrap
            maximumLineCount: 2
            width: Math.min(implicitWidth, control.availableWidth - 22)
            anchors.verticalCenter: parent.verticalCenter
        }
    }
    indicator: Icon {
        x: control.width - width - 10
        anchors.verticalCenter: parent.verticalCenter
        name: "chevrons-up-down"
        size: 14
        color: Theme.textTertiary
    }

    delegate: MenuItem {
        required property var modelData
        required property int index
        width: ListView.view ? ListView.view.width - bar.gutter : implicitWidth
        text: modelData.label
        iconName: modelData.icon || ""
        help: modelData.help || ""
        badge: modelData.badge || ""
        enabled: modelData.enabled !== false
        current: index === control.currentIndex
        highlighted: control.highlightedIndex === index
        onImplicitWidthChanged: menu.measure(implicitWidth)
        Component.onCompleted: menu.measure(implicitWidth)
    }

    popup: MenuPopup {
        id: menu
        width: control.menuWidth
        // From the top, as far down as the choice needs.
        onOpened: {
            list.positionViewAtBeginning()
            if (control.currentIndex >= 0) list.positionViewAtIndex(control.currentIndex, ListView.Contain)
        }

        contentItem: ListView {
            id: list
            clip: true
            implicitHeight: control.options.length ? contentHeight : emptyLine.implicitHeight
            model: menu.shownOnce ? control.delegateModel : null
            currentIndex: control.highlightedIndex
            spacing: 1
            boundsBehavior: Flickable.StopAtBounds
            // A mouse drags nothing on a desktop; touch still does.
            acceptedButtons: Qt.NoButton
            WheelScroll {}
            T.ScrollBar.vertical: ScrollBar { id: bar }
            Txt {
                id: emptyLine
                visible: !control.options.length
                width: list.width
                padding: Theme.space2
                leftPadding: 10
                rightPadding: 10
                text: control.emptyText
                variant: "small"
                tone: "secondary"
                wrapMode: Text.WordWrap
            }
        }
    }
}
