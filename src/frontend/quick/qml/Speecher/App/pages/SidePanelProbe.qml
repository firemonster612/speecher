import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Wording

// Only the tests load this: a page with a SidePanel in its overlay and a few
// controls in it, the way Models and Writing hold theirs, on the sheet's
// colour so it covers the page it is laid over.
Rectangle {
    readonly property alias panel: panel
    color: Theme.sheet

    Page {
        anchors.fill: parent
        title: "Side panel"
        subtitle: "A page that opens a side panel."

        Section {
            SettingRow {
                first: true
                title: "A service"
                help: "Opens its panel."
                Button { objectName: "panelOpener"; text: "Open"; size: "small"; onClicked: panel.open() }
            }
        }

        overlay: SidePanel {
            id: panel
            objectName: "sidePanel"
            iconName: "cpu"
            title: "A service"
            status: "Ready"
            statusTone: "positive"
            closeText: Words.shell.close
            headerActions: Button { text: "Check again"; size: "small" }

            Section {
                title: "Account"
                SettingRow {
                    first: true
                    title: "Sign in"
                    help: "How Speecher signs in to the service."
                    Switch { objectName: "panelSwitch" }
                }
                SettingRow {
                    title: "Model"
                    TextField { objectName: "panelField" }
                }
            }
        }
    }
}
