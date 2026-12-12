pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Wording
import Speecher.App

// A job's Service Order on Models, as one row: what runs and what comes
// after it, a Fix while the first can't run, and Edit order, which opens the
// entries in place to drag, move and remove (one always stays). A choice
// waiting for its model to be ready says so under it, with a way to drop it.
Card {
    id: card

    // "speech" or "refinement".
    required property string role
    property bool editing: false
    // Fix: the first service's panel.
    signal panelRequested(string service)

    readonly property var t: ModelsCatalog.words
    readonly property var spec: Schema.row(ModelText.orderRow(role))
    readonly property var ids: ModelText.order(role)
    readonly property bool integratedCleanup: role === "refinement" && ModelText.astraCleans
    readonly property string next: ModelChoice.nextLine(role)

    objectName: role + "OrderCard"
    width: parent ? parent.width : 0
    SearchLanding { rowIds: [card.spec.id]; target: card; onLanded: orderRow.highlight() }

    SettingRow {
        id: orderRow
        objectName: card.role + "OrderRow"
        first: true
        title: card.t.orderLabel
        help: card.integratedCleanup ? ModelText.astraCleanup : ModelsCatalog.orderSummary(card.role)
        Row {
            spacing: Theme.space2
            Reveal {
                sideways: true
                open: !card.integratedCleanup && ModelText.firstCantRun(card.role)
                Button {
                    objectName: card.role + "OrderFix"
                    text: Words.fix
                    size: "small"
                    onClicked: card.panelRequested(card.ids[0])
                }
            }
            Button {
                objectName: card.role + "EditOrder"
                text: card.editing ? card.t.done : card.t.editOrder
                size: "small"
                onClicked: card.editing = !card.editing
            }
        }
    }
    Reveal {
        open: card.next.length > 0
        Notice {
            objectName: card.role + "NextLine"
            inset: Theme.rowInset
            tone: "info"
            indicator: "none"
            variant: "small"
            text: card.next
            actionText: ModelChoice.pending[card.role]?.change === "use" ? card.t.cancelNext : Words.cancel
            onAction: ModelChoice.cancel(card.role)
        }
    }
    Reveal {
        open: card.editing
        OrderedList {
            objectName: card.role + "ModelOrder"
            ids: card.ids
            options: card.ids.map(id => ({ id: id, label: ModelText.entryName(card.role, id),
                                           icon: ModelText.serviceOf(card.role, id).icon }))
            // Its service, unless its state names it, and how it stands in
            // its place.
            statusOf: (id, index) => {
                const s = ModelText.orderStatus(ModelText.serviceOf(card.role, id), index)
                const label = ModelText.groupLabel(card.role, id)
                return { text: s.text.includes(label) ? s.text : label + ": " + s.text, tone: States.tone(s.state) }
            }
            minCount: 1
            moveUpText: Words.moveUp
            moveDownText: Words.moveDown
            removeText: Words.remove
            onEdited: ids => ModelChoice.reorder(card.role, ids)
        }
    }
}
