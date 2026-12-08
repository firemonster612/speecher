pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import Speecher.App
import "app"

// The version and where the updater is, with what's new in it; how
// Speecher updates; then the setup assistant and removing Speecher. What's
// new is the page's fold, which marks the news seen.
Page {
    id: page
    objectName: "aboutPage"
    title: Schema.page("about").title
    subtitle: Schema.page("about").subtitle

    readonly property var _channel: Schema.row("updateChannel").options.find(o => o.id === Settings.values.updateChannel)
    readonly property bool _hasNews: (Updates.whatsNew.commits || []).length > 0 || (Updates.whatsNew.releases || []).length > 0
    property bool _confirmRemove: false
    property bool _removeSettings: false
    readonly property bool _removed: Removal.report.steps !== undefined

    readonly property var t: ({
        current: v => "Speecher " + v,
        build: v => "Build " + v + ".",
        channel: label => label + " channel.",
        nightlyOnStable: "A nightly build. The next update comes from the Stable channel.",
        whatsNew: Schema.fold("whatsNew").title,
        releasePage: "release page",
        remove: "Remove…",
        confirmRemove: "Remove Speecher",
        removeQuestion: "Remove Speecher from this computer?",
        removeDetail: "Dictation stops working. Any system helper Speecher installed goes too, and each asks for your password. The helpers are shared by every account on this computer. Your settings stay unless you delete them as well.",
        removeSettings: "Also delete my settings, vocabulary and API keys"
    })

    // The version, the build and the updater's state, then the channel.
    Section {
        SettingRow {
            id: version
            objectName: "versionRow"
            title: page.t.current(Words.versionNumber(Updates.version))
            // A nightly running on the Stable channel says the next update
            // leaves it. The whole build, for a bug report, follows.
            help: [!page._channel ? ""
                   : Settings.values.updateChannel === "stable" && Updates.version.indexOf("nightly") >= 0 ? page.t.nightlyOnStable
                   : page.t.channel(page._channel.label), page.t.build(Updates.version), page._hasNews ? page.t.whatsNew : ""]
                  .filter(s => s).join(" ")
            helpLink: page._hasNews ? page.t.whatsNew : ""
            onHelpLinkActivated: Navigation.goToRow("about", "whatsNew")
        }
        UpdateStatus { channelLabel: page._channel ? page._channel.label : "" }
        SchemaRow { rowId: "updateChannel"; note: page._channel ? page._channel.help : "" }
    }

    Section {
        SchemaRow { rowId: "autoCheckUpdates" }
        SchemaRow { rowId: "updateCheckInterval" }
        SchemaRow {
            id: customInterval
            objectName: "customIntervalRow"
            rowId: "updateCheckCustomInterval"
            shown: Settings.values.autoCheckUpdates && Settings.values.updateCheckInterval === "custom"
            Row {
                spacing: Theme.space2
                TextField {
                    implicitWidth: 64
                    horizontalAlignment: TextInput.AlignHCenter
                    text: customInterval.value.number
                    validator: IntValidator { bottom: 1; top: 999 }
                    onEditingFinished: Settings.set(customInterval.rowId, { number: Number(text), unit: customInterval.value.unit })
                }
                SegmentedControl {
                    options: customInterval.spec.options
                    currentId: customInterval.value.unit
                    anchors.verticalCenter: parent.verticalCenter
                    onActivated: id => Settings.set(customInterval.rowId, { number: customInterval.value.number, unit: id })
                }
            }
        }
        // Only a copy that can replace itself installs in the background.
        SchemaRow {
            rowId: "autoInstallUpdates"
            helpLink: Updates.automaticDownloads ? "" : page.t.releasePage
            onHelpLinkActivated: Updates.openAllReleases()
        }
    }

    // The setup assistant, then removing Speecher where it can remove
    // itself, else how the system does.
    Section {
        SchemaRow { rowId: "runSetup" }
        SchemaRow { rowId: "removeSpeecherGuide" }
        SchemaRow {
            rowId: "removeSpeecher"
            Button {
                text: page.t.remove
                variant: "danger"
                size: "small"
                busy: Removal.running
                enabled: !Removal.running && !page._removed && !page._confirmRemove
                onClicked: page._confirmRemove = true
            }
        }
        InlineConfirm {
            cancelText: Words.cancel
            open: page._confirmRemove
            text: page.t.removeQuestion
            detail: page.t.removeDetail
            confirmText: page.t.confirmRemove
            onCancelled: page._confirmRemove = false
            onConfirmed: {
                Removal.start(!page._removeSettings)
                page._confirmRemove = false
            }
            leading: CheckBox {
                text: page.t.removeSettings
                checked: page._removeSettings
                onToggled: page._removeSettings = checked
            }
        }
        Reveal {
            open: page._removed
            RemovalReport { inset: Theme.rowInset }
        }
    }
}
