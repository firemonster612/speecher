pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import Speecher.App
import "words.js" as T

// Your setup: the choices people change most, each a quick copy of a
// setting whose page is elsewhere, written through the same control that
// page uses. A search for one of them lands on its page, so these are plain
// SettingRows with no SearchLanding of their own.
Section {
    id: setup
    objectName: "homeSetup"

    readonly property var t: T.setup
    readonly property var shortcutSpec: Schema.row("globalShortcut")
    readonly property var behaviorSpec: Schema.row("shortcutBehavior")
    readonly property var deviceSpec: Schema.row("audioDevice")
    readonly property var languageSpec: Schema.row("spokenLanguage")
    // Where the desktop gives no global shortcuts, the session section above
    // says how to start instead.
    readonly property bool hasShortcuts: Schema.available(shortcutSpec, need => System[need])
    // The profiles that set their own level rather than follow the default.
    readonly property var ownLevels: Library.profiles.filter(p => p.cleanup).map(p => p.name)
    readonly property string cleanupHelp: !Settings.values.refinementEnabled ? t.cleanupOff
        : ownLevels.length ? t.cleanupDefault + " " + t.setTheirOwn(ownLevels) : t.cleanupEveryProfile

    // Clean up my words as one choice: off, or on at the default level.
    // Writing's level cards make the same write, so a shared place can take
    // this over.
    function setCleanup(id) {
        if (id === "off") {
            Settings.set("refinementEnabled", false)
            return
        }
        Settings.set("cleanupLevel", id)
        Settings.set("refinementEnabled", true)
    }

    // Set shortcut, in the session section: scroll here and focus the recorder.
    function focusShortcut(page) {
        page.reveal(shortcutRow)
        shortcutRow.highlight()
        recorder.forceActiveFocus(Qt.TabFocusReason)
    }

    title: t.title
    caption: t.caption

    SettingRow {
        id: shortcutRow
        objectName: "homeShortcut"
        shown: setup.hasShortcuts
        title: setup.shortcutSpec.label
        // Why a shortcut was refused, in place of the help.
        help: Settings.errors.globalShortcut || setup.shortcutSpec.help
        ShortcutRecorder { id: recorder; objectName: "homeShortcutRecorder"; rowId: "globalShortcut" }
    }
    SettingRow {
        readonly property var option: setup.behaviorSpec.options.find(o => o.id === Settings.values.shortcutBehavior)
        shown: setup.hasShortcuts
        title: setup.behaviorSpec.label
        help: option ? option.help : ""
        SegmentedControl {
            objectName: "homeShortcutBehavior"
            options: setup.behaviorSpec.options.map(o => ({ id: o.id, label: o.label }))
            currentId: Settings.values.shortcutBehavior || ""
            onActivated: id => Settings.set("shortcutBehavior", id)
        }
    }
    SettingRow {
        title: setup.deviceSpec.label
        // The system default says which microphone it is now.
        help: !Settings.values.audioDevice && Audio.hasMicrophones
              ? setup.deviceSpec.defaultLabel + ": " + setup.deviceSpec.defaultHelp.arg(Microphones.deviceName) + "." : setup.deviceSpec.help
        Select {
            objectName: "homeAudioDevice"
            placeholder: Words.choose
            enabled: Audio.hasMicrophones
            options: Microphones.deviceOptions
            currentId: Settings.values.audioDevice || ""
            onChosen: id => Settings.set("audioDevice", id)
        }
    }
    Reveal {
        open: Microphones.deviceMissing
        Notice {
            inset: Theme.rowInset
            text: setup.deviceSpec.missingHelp
            actionText: setup.deviceSpec.missingActionLabel
            onAction: Settings.set("audioDevice", "")
        }
    }
    SettingRow {
        title: setup.languageSpec.label
        help: setup.languageSpec.help || ""
        LanguageSelect {
            objectName: "homeSpokenLanguage"
            placeholder: Words.choose; searchText: Words.searchLanguages; clearText: Words.clear; emptyText: Words.noLanguage
            options: Schema.options(setup.languageSpec, need => System[need])
            currentId: Settings.values.spokenLanguage ?? ""
            onChosen: id => Settings.set("spokenLanguage", id)
        }
    }
    // The model dictation uses and its state, opening Models.
    SettingRow {
        id: modelRow
        objectName: "homeSpeechModel"
        // Its state warns while no speech service can run, or a later one
        // runs because the first can't.
        readonly property bool warns: DictationStatus.problems.speech || DictationStatus.takesOver
        readonly property bool downloading: DictationStatus.downloadProgress >= 0
                                            && DictationStatus.chain.some(s => s.id === "local")
        title: setup.t.speechModel
        help: setup.t.speechModelHelp
        clickable: true
        onClicked: Navigation.follow("models", "")
        Accessible.description: DictationStatus.model + ", " + DictationStatus.speechStatus
        Column {
            spacing: 2
            Txt {
                anchors.right: parent.right
                text: DictationStatus.model
                variant: "label"
                strong: true
            }
            Row {
                anchors.right: parent.right
                spacing: Theme.space2
                Reveal {
                    sideways: true
                    open: modelRow.downloading
                    anchors.verticalCenter: parent.verticalCenter
                    ProgressBar { width: 64; value: Math.max(0, DictationStatus.downloadProgress) }
                }
                MorphText {
                    objectName: "homeSpeechModelState"
                    text: modelRow.downloading ? setup.t.downloading(DictationStatus.downloadProgress) : DictationStatus.speechStatus
                    variant: "small"
                    tone: modelRow.warns ? "warning" : "secondary"
                    anchors.verticalCenter: parent.verticalCenter
                }
            }
        }
    }
    SettingRow {
        title: Schema.row("refinementEnabled").label
        help: setup.cleanupHelp
        helpLink: Settings.values.refinementEnabled && setup.ownLevels.length ? Words.list(setup.ownLevels) : ""
        onHelpLinkActivated: Navigation.follow("profiles", "")
        SegmentedControl {
            objectName: "homeCleanup"
            options: [{ id: "off", label: setup.t.off }].concat(Schema.row("cleanupLevel").options)
            currentId: Settings.values.refinementEnabled ? Settings.values.cleanupLevel || "" : "off"
            onActivated: id => setup.setCleanup(id)
        }
    }
}
