pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme

// An ordered list, first to last: drag a row by its grip or use its arrows
// to reorder, remove one, or add one of the options left. Rows slide out of
// each other's way as the order changes, and fold in and out as they come
// and go. The page owns the data and adapts it:
//   options: every option that may be listed, [{ id, label, icon?, help?, status?, tone? }];
//            help shows under it in the choices that add one
//            (a tone of negative or warning marks a row that can't run)
//   statusOf: optional (id, index) => ({ text, tone }), for a status that
//            depends on the row's place in the order
//   rowControl: optional Component made at each row's end, before its
//            buttons, with the row's id as its required modelData
//   rowDetail: optional Component made under each row's name and status,
//            as wide as they are, with the row's id and index as its
//            required modelData and place, such as its own choices
// minCount rows always stay: their remove button goes. emptyText and
// addLabel give the list its own empty and add rows; leave them empty to
// put those elsewhere. Once every option is listed the add row stays, saying
// allAddedText instead of offering a choice. edited fires with the new order.
Column {
    id: root

    property var ids: []
    property var options: []
    property var statusOf: null
    property Component rowControl: null
    property Component rowDetail: null
    property int minCount: 0
    // A row's height, without its detail.
    property int rowHeight: 60
    property string emptyText
    property string addLabel
    property string addHelp
    property string allAddedText
    property string addPlaceholder
    property string moveUpText
    property string moveDownText
    property string removeText
    signal edited(var ids)

    readonly property var available: options.filter(o => ids.indexOf(o.id) < 0)
    // Where the row being dragged sits now.
    property int _dragIndex: -1

    function _option(id) { return options.find(o => o.id === id) || ({ id: id, label: id }) }
    function _status(id, index) {
        if (statusOf) return statusOf(id, index)
        const o = _option(id)
        return { text: o.status || "", tone: o.tone || "neutral" }
    }
    function _commit() { edited(list.keys()) }
    function _move(from, to) { list.moveRow(from, to); _commit() }

    width: parent ? parent.width : implicitWidth

    Reveal {
        open: root.emptyText.length > 0 && root.ids.length === 0
        EmptyState { compact: true; text: root.emptyText }
    }

    RowList {
        id: list
        values: root.ids

        delegate: Item {
            id: slot
            required property int index
            required property string key
            readonly property var option: root._option(key)
            readonly property var status: root._status(key, index)

            width: ListView.view.width
            readonly property real detailHeight: detail.item ? (detail.item as Item).implicitHeight : 0
            height: root.rowHeight + (detailHeight > 0 ? detailHeight + Theme.space3 : 0)
            onIndexChanged: if (grip.active) root._dragIndex = index

            // Another row dragged over this one takes its place.
            DropArea {
                anchors.fill: parent
                keys: ["orderedRow"]
                onEntered: if (root._dragIndex >= 0 && root._dragIndex !== slot.index) list.moveRow(root._dragIndex, slot.index)
            }

            // What a drag moves. It stays unscaled and the row in it lifts:
            // once the item a Drag rides on is scaled, the drag reaches no
            // DropArea (Qt 6.11), and no row would take another's place.
            Item {
                id: dragged
                width: slot.width
                height: slot.height
                anchors.verticalCenter: parent.verticalCenter
                Drag.active: grip.active
                Drag.source: dragged
                Drag.keys: ["orderedRow"]
                Drag.hotSpot.y: height / 2

                states: State {
                    when: grip.active
                    ParentChange { target: dragged; parent: list }
                    AnchorChanges { target: dragged; anchors.verticalCenter: undefined }
                    PropertyChanges { dragged.z: 10; row.scale: Theme.motionScale(1.02); lift.opacity: 1 }
                }
                transitions: Transition {
                    from: "*"; to: ""
                    ParentAnimation { AnchorAnimation { duration: Theme.base; easing.type: Easing.BezierSpline; easing.bezierCurve: Theme.easeOut } }
                    Ease { property: "scale"; duration: Theme.base; curve: Theme.springy }
                }

                ListRow {
                    id: row
                    anchors.fill: parent
                    first: slot.index === 0 && list.first || grip.active

                    // The card it lifts onto while dragged.
                    Rectangle {
                        id: lift
                        anchors.fill: parent
                        anchors.topMargin: 2
                        anchors.bottomMargin: 2
                        anchors.leftMargin: -row.inset + 3
                        anchors.rightMargin: -row.inset + 3
                        radius: Theme.radius
                        color: Theme.raised
                        border.width: 1
                        border.color: Theme.borderStrong
                        opacity: 0
                        Behavior on opacity { Ease { duration: Theme.fast } }
                    }

                    Item {
                        id: handle
                        x: -4
                        width: 24
                        height: parent.height
                        Icon {
                            anchors.centerIn: parent
                            name: "grip-vertical"
                            size: 16
                            color: grip.active || row.hovered ? Theme.textSecondary : Theme.textTertiary
                        }
                        HoverHandler { cursorShape: grip.active ? Qt.ClosedHandCursor : Qt.OpenHandCursor }
                        DragHandler {
                            id: grip
                            target: dragged
                            xAxis.enabled: false
                            onActiveChanged: {
                                root._dragIndex = active ? slot.index : -1
                                if (!active) root._commit()
                            }
                        }
                    }
                    Txt {
                        x: 26
                        width: 14
                        anchors.verticalCenter: parent.verticalCenter
                        text: slot.index + 1
                        variant: "mono"
                        tone: "tertiary"
                    }
                    Icon {
                        id: glyph
                        visible: !!slot.option.icon
                        x: 46
                        anchors.verticalCenter: parent.verticalCenter
                        name: slot.option.icon || ""
                        size: 16
                        color: Theme.textSecondary
                    }
                    Column {
                        x: glyph.visible ? 74 : 48
                        width: parent.width - x
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 3
                        Txt { text: slot.option.label; variant: "label"; width: parent.width; elide: Text.ElideRight }
                        StatusText {
                            visible: slot.status.text.length > 0
                            text: slot.status.text
                            tone: slot.status.tone
                        }
                        Loader {
                            id: detail
                            active: !!root.rowDetail
                            width: parent.width
                            sourceComponent: root.rowDetail
                            onLoaded: {
                                item.modelData = Qt.binding(() => slot.key)
                                item.place = Qt.binding(() => slot.index)
                            }
                        }
                    }

                    trailing: [
                        Repeater {
                            model: root.rowControl ? [slot.key] : []
                            delegate: root.rowControl
                        },
                        IconButton {
                            iconName: "arrow-up"
                            visible: list.count > 1
                            tooltip: root.moveUpText
                            enabled: slot.index > 0
                            onClicked: root._move(slot.index, slot.index - 1)
                        },
                        IconButton {
                            iconName: "arrow-down"
                            visible: list.count > 1
                            tooltip: root.moveDownText
                            enabled: slot.index < list.count - 1
                            onClicked: root._move(slot.index, slot.index + 1)
                        },
                        IconButton {
                            iconName: "x"
                            tooltip: root.removeText
                            visible: root.ids.length > root.minCount
                            onClicked: root.edited(root.ids.filter(id => id !== slot.key))
                        }
                    ]
                }
            }
        }
    }

    // One more, from the options not in the list yet. Its help speaks of
    // the ones above, so it waits for there to be some.
    SettingRow {
        shown: root.addLabel.length > 0
        title: root.addLabel
        help: !root.available.length ? root.allAddedText : root.ids.length ? root.addHelp : ""
        iconName: "plus"
        Select {
            objectName: root.objectName + "Add"
            visible: root.available.length > 0
            options: root.available
            currentId: ""
            placeholder: root.addPlaceholder
            onChosen: id => root.edited(root.ids.concat([id]))
        }
    }
}
