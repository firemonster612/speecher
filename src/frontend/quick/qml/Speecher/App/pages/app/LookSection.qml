pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import Speecher.App

// How Speecher's windows look: theme, colours, layout, the translucent
// sidebar and rounded corners. General's Look card, in the Settings dialog.
Section {
    id: look
    title: Schema.row("themeControl").section

    readonly property var t: ({
        systemColors: "System",
        systemHelp: "Your desktop's colors",
        // Desktop schemes follow the theme too, so a dark one shows light
        // in the Light theme.
        installed: "Installed"
    })
    // The desktop's colours, Speecher's own, then the schemes installed on
    // the desktop.
    readonly property var colorOptions: [{ id: ColorSchemes.system.id, label: t.systemColors, help: t.systemHelp }]
        .concat(ColorSchemes.presets.map(o => ({ id: o.id, label: o.label })))
        .concat(ColorSchemes.installed.map(o => ({ id: o.id, label: o.label, badge: t.installed })))

    SchemaRow {
        id: theme
        rowId: "themeControl"
        // The window applies it, following the desktop on System.
        SegmentedControl {
            options: theme.spec.options
            currentId: Settings.values.themeControl || "system"
            onActivated: id => Settings.set("themeControl", id)
        }
    }
    SchemaRow {
        rowId: "colorScheme"
        Select {
            objectName: "colorScheme"
            options: look.colorOptions
            // A scheme that has gone shows as Speecher's first, as the
            // window draws it.
            currentId: look.colorOptions.some(o => o.id === Settings.values.colorScheme) ? Settings.values.colorScheme : ColorSchemes.presets[0].id
            onChosen: id => Settings.set("colorScheme", id)
        }
    }
    SchemaRow {
        id: layout
        rowId: "windowLayout"
        SegmentedControl {
            options: layout.spec.options
            currentId: Settings.values.windowLayout || "framed"
            onActivated: id => Settings.set("windowLayout", id)
        }
    }
    SchemaRow { rowId: "translucency" }
    SchemaRow { rowId: "roundedCorners" }
}
