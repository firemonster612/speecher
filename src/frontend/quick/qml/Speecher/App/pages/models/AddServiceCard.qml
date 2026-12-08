pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.App

// The card before Your server's group on Models that adds a cloud service: what they
// are, and Add a service, a menu of those not added yet by name, each with
// its default model where it names one, then Your own server. Choosing one opens its panel;
// nothing is saved until a key is.
Card {
    id: card

    signal panelRequested(string groupId)

    readonly property var t: ModelsCatalog.cloudText
    readonly property var items: ModelsCatalog.otherClouds.map(s => ({
        id: s.id, label: s.label, icon: ModelText.cloudIcon(s.id), help: s.models.length ? ModelsCatalog.cloudModelLabel(s, s.model) : "" }))
        .concat([{ id: "servers", label: t.ownServer, icon: "server", ruled: ModelsCatalog.otherClouds.length > 0 }])

    objectName: "addServiceCard"
    width: parent ? parent.width : 0

    Item {
        width: parent.width
        implicitHeight: Math.max(words.implicitHeight, add.height) + Theme.space3 * 2
        Column {
            id: words
            x: Theme.rowInset
            width: parent.width - x - add.width - Theme.rowInset - Theme.space4
            anchors.verticalCenter: parent.verticalCenter
            spacing: 2
            Txt { width: parent.width; text: card.t.moreTitle; variant: "label"; strong: true; wrapMode: Text.WordWrap }
            Txt { width: parent.width; text: card.t.moreLine; variant: "small"; tone: "secondary"; wrapMode: Text.WordWrap }
        }
        Button {
            id: add
            objectName: "addService"
            anchors.right: parent.right
            anchors.rightMargin: Theme.rowInset
            anchors.verticalCenter: parent.verticalCenter
            size: "small"
            iconName: "plus"
            text: card.t.add
            onClicked: menu.open()
            Menu {
                id: menu
                objectName: "addServiceMenu"
                items: card.items
                onPicked: id => card.panelRequested(id)
            }
        }
    }
}
