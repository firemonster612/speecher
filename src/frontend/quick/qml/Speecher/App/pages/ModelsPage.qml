pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import Speecher.App
import "models"

// Models: every model Speecher can use, in two views, speech to text and
// cleanup. Each view puts its job's order first, then the models grouped by
// the service behind them; choosing one writes the order (ModelChoice). A
// service's name opens its panel: its sign-in, the job's own choices for
// it, This computer's library and runner, or the servers. A search for a row
// in a panel opens the panel (and its view) first, then lands on the row.
Page {
    id: page
    objectName: "modelsPage"
    title: Schema.page("models").title
    subtitle: Schema.page("models").subtitle
    headerActions: [
        Button {
            objectName: "checkAllSignIns"
            text: Words.checkAll
            iconName: "refresh-cw"
            onClicked: {
                Accounts.services.forEach(s => Accounts.recheck(s.id))
                // Speech checks include the shared ChatGPT account.
                Models.checkSignIns()
            }
        }
    ]

    // "speech" or "refinement".
    property string view: "speech"
    // The group whose panel shows, or the last one shown while it closes.
    property string panelGroup: ""

    // A group with no job in the view (a cloud service, from Cleanup) opens
    // in the view of the job it has.
    function openPanel(groupId) {
        const g = ModelText.group(groupId)
        if (!g) return
        if (!g[view] && !g.account) view = ModelText.views.find(v => !!g[v.id]).id
        panelGroup = groupId
        panel.open()
    }
    // Where a link or search lands: a service's panel, a model's row, or a
    // schema row, which opens its view and panel first. The rows land
    // themselves (SearchLanding).
    function land(rowId) {
        if (!rowId) return
        if (rowId.startsWith("service:")) {
            Navigation.pendingRow = ""
            openPanel(rowId.slice("service:".length))
            return
        }
        if (rowId.startsWith("model:")) {
            view = rowId.slice("model:".length).split("/")[0]
            panel.close()
            return
        }
        const spec = Schema.row(rowId)
        if (spec.page !== "models") return
        if (spec.view) view = spec.view
        if (spec.panel) openPanel(spec.panel)
        else panel.close()
    }

    onOpened: {
        Models.checkComputer()
        Models.detectRunners()
        ModelText.checkUnknownSignIns()
        land(Navigation.pendingRow)
    }
    Connections {
        target: page.showing ? Navigation : null
        function onPendingRowChanged() { page.land(Navigation.pendingRow) }
    }

    SegmentedControl {
        objectName: "modelsView"
        options: ModelText.views
        currentId: page.view
        onActivated: id => page.view = id
    }
    Switcher {
        width: parent.width
        currentIndex: page.view === "speech" ? 0 : 1
        JobView { role: "speech"; onPanelRequested: groupId => page.openPanel(groupId) }
        // Built the first time it is chosen.
        Deferred {
            when: page.view === "refinement"
            sourceComponent: JobView { role: "refinement"; onPanelRequested: groupId => page.openPanel(groupId) }
        }
    }

    overlay: SidePanel {
        id: panel
        objectName: "servicePanel"
        // Before any panel opens, there is no group.
        readonly property var info: ModelText.group(page.panelGroup) || ({ label: "", icon: "" })
        readonly property var groupState: ModelsCatalog.groupState(page.view, page.panelGroup)
        title: info.label
        iconName: info.icon
        status: groupState.text
        statusTone: groupState.tone === "neutral" ? "secondary" : groupState.tone
        closeText: Words.shell.close

        // Made again for each group, so nothing made for one ever reads
        // another's.
        Repeater {
            model: panel.visible && page.panelGroup.length > 0 ? [page.panelGroup] : []
            ServicePanel {
                required property string modelData
                groupId: modelData
                view: page.view
                onRevealRequested: item => panel.reveal(item)
            }
        }
    }
}
