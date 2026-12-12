// Vision settings and consent for sharing a window or monitor after dictation.
pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import Speecher.App
import "../apps"

Column {
    id: screen
    width: parent.width

    signal pickingApp()
    function closePicker() { if (picker.open) picker.close() }

    readonly property var t: Schema.vocabulary.t
    readonly property string provider: Settings.values.screenLearningProvider
    readonly property string modelId: Settings.values.screenLearningModel
    readonly property var excluded: Settings.values.screenLearningExcludedApps
    readonly property var efforts: {
        const options = Schema.row("refinementServices").effortOptions[provider] || []
        return provider === "openai" && modelId.toLowerCase().startsWith("gpt-6.1-sol")
             ? options.filter(o => o.id !== "none") : options
    }
    readonly property string destination: {
        const values = Settings.values
        if (provider === "local") return t.local
        if (provider === "endpoint") return t.endpoint(values.refinementEndpointUrl)
        const mode = provider === "openai" ? values.openAiAuthMode : values.anthropicAuthMode
        const name = ModelText.groupLabel("refinement", provider)
        return mode === "cliproxy" && values.cliproxyBaseUrl ? t.proxy(name, values.cliproxyBaseUrl) : t.cloud(name)
    }

    SchemaRow {
        rowId: "screenLearningProvider"
        first: false
        Select {
            options: ModelText.groups.filter(g => ["openai", "anthropic", "local", "endpoint"].includes(g.refinement))
                             .map(g => ({ id: g.refinement, label: g.label, icon: g.icon }))
            currentId: screen.provider
            onChosen: id => Settings.set("screenLearningProvider", id)
        }
    }
    SchemaRow {
        rowId: "screenLearningModel"
        ServiceModelField {
            role: "refinement"
            service: screen.provider
            value: screen.modelId
            onChosen: model => Settings.set("screenLearningModel", model)
        }
    }
    SchemaRow {
        rowId: "screenLearningEffort"
        shown: System.hasScreenLearning && !Schema.rowHidden(spec, Settings.values) && screen.efforts.length > 0
        Select {
            options: screen.efforts
            currentId: Settings.values.screenLearningEffort
            onChosen: id => Settings.set("screenLearningEffort", id)
        }
    }
    SchemaRow { rowId: "screenLearningSeconds" }
    SchemaRow {
        id: apps
        rowId: "screenLearningExcludedApps"
        onShownChanged: if (!shown) screen.closePicker()
        Button {
            text: screen.t.addApp
            iconName: "plus"
            size: "small"
            onClicked: { screen.pickingApp(); picker.start() }
        }
    }
    AppPicker {
        id: picker
        onPicked: id => {
            if (!screen.excluded.includes(id))
                Settings.set("screenLearningExcludedApps", screen.excluded.concat([id]))
        }
    }
    RowList {
        values: apps.shown ? screen.excluded : []
        delegate: ListRow {
            id: excludedApp
            required property string key
            first: false
            title: Library.appName(key)
            trailing: IconButton {
                iconName: "x"
                tooltip: screen.t.removeApp(excludedApp.title)
                onClicked: Settings.set("screenLearningExcludedApps", screen.excluded.filter(id => id !== excludedApp.key))
            }
        }
    }
    SchemaRow {
        rowId: "screenLearningSource"
        stacked: !System.screenConnected
        note: System.screenConnected ? screen.t.connected : screen.t.consent(screen.destination) + " "
              + (System.hasWindowReader ? screen.t.chooseSource : screen.t.installReader)
              + (System.identifiesAppsWithoutAccessibility ? " " + screen.t.monitorPrivacy : "")
        Row {
            spacing: Theme.space2
            Button {
                visible: !System.screenConnected
                enabled: System.hasWindowReader && screen.modelId.length > 0
                text: screen.t.shareWindow
                onClicked: System.shareScreen(false)
            }
            Button {
                visible: System.identifiesAppsWithoutAccessibility && !System.screenConnected
                enabled: screen.modelId.length > 0
                text: screen.t.shareMonitor
                variant: "ghost"
                onClicked: System.shareScreen(true)
            }
            Button {
                visible: System.screenConnected
                text: screen.t.disconnect
                onClicked: System.disconnectScreen()
            }
        }
    }
}
