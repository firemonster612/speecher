pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import Speecher.App
import "text"
import "writing"
import "writing/WritingWords.js" as T

// How Speecher writes: the cleanup level every Writing Profile follows (or
// Off, for every app), the profiles as cards, each opening in a side panel,
// the Apps and App Types with the profile each writes with, your rules, the
// custom system prompt, and what cleanup can see. A bar under the heading
// jumps to each section and lights the one in view. The services that clean
// up, in order, are on Models.
Page {
    id: page
    objectName: "writingPage"
    title: Schema.page("writing").title
    subtitle: Schema.page("writing").subtitle

    readonly property bool cleansUp: !CleanupLevel.off
    // Every service a dictation may use, profiles' own included.
    readonly property bool refines: ModelText.refinersInUse().length > 0
    // The rows in the custom prompt's group, which opens for a search that
    // lands on one of them.
    readonly property var promptRows: Schema.rows.filter(r => r.page === "writing" && r.section === Schema.row("customSystemPromptEnabled").section)
                                                 .map(r => r.id)

    // The profile the panel opened last, by id. Closing the panel keeps it:
    // a profile deleted while open closes the panel, and clearing the id
    // then would change selected while it changes.
    property string selectedId: ""
    readonly property var selected: Library.profiles.find(p => p.id === selectedId) || null
    // What the panel shows, kept while it closes so it doesn't empty first.
    property var shownProfile: ({})
    onSelectedChanged: {
        if (selected) shownProfile = selected
        else panel.close()
    }

    function openProfile(id) {
        selectedId = id
        panel.open()
    }
    function profileLine(p) {
        return T.profileLine(p, Library.levelLabel(p.cleanupLevel), Library.toneLabel(p.tone), cleansUp || p.id === "meeting")
    }
    // A new profile follows the default level; it opens with its name to
    // type.
    function addProfile() {
        const id = Library.newId("custom_profile")
        if (!Library.add("profiles", { id: id, name: Library.newProfileName(), cleanup: "", tone: "none", language: "",
                                       speech: "", speechModel: "", refinement: "", refinementModel: "" }))
            openProfile(id)
    }
    // A search for the system prompt opens its fold.
    function _land() {
        if (promptRows.includes(Navigation.pendingRow)) advanced.open = true
    }
    Connections {
        target: page.showing ? Navigation : null
        function onPendingRowChanged() { page._land() }
    }
    onOpened: {
        Models.checkComputer()
        ModelText.checkUnknownSignIns()
        _land()
    }

    jumps: [
        { label: T.text.jump.level, target: levelSection },
        { label: T.text.jump.profiles, target: profilesSection },
        { label: T.text.jump.apps, target: appsSection },
        { label: T.text.jump.rules, target: rulesSection },
        { label: T.text.jump.context, target: contextReveal }
    ].filter(j => j.target !== contextReveal || page.refines)

    // Once for the page: what of it needs desktop accessibility. Without
    // app detection every dictation takes the profile for apps Speecher
    // doesn't recognize.
    AccessibilityNotice {
        inset: 0
        shown: page.refines || !System.identifiesAppsWithoutAccessibility
        what: Schema.pasting.accessibilityUses[System.identifiesAppsWithoutAccessibility ? "context" : page.refines ? "both" : "profiles"]
    }

    Section {
        id: levelSection
        title: T.text.cleanupLevel
        caption: page.cleansUp ? T.text.levelCaption : T.text.offCaption
        plain: true
        SearchLanding { rowIds: ["refinementEnabled", "cleanupLevel"]; target: levelSection }
        Column {
            width: parent.width
            spacing: Theme.space3
            Txt {
                width: parent.width
                text: T.text.youSay + " " + Library.cleanupSamples.none
                variant: "small"
                tone: "secondary"
                wrapMode: Text.WordWrap
            }
            OptionCards {
                objectName: "levelCards"
                width: parent.width
                // Off's sample is the words as spoken.
                options: CleanupLevel.options.map(o => o.id === "off" ? Object.assign({ sample: Library.cleanupSamples.none, sampleTone: "secondary" }, o)
                                                                       : Object.assign({ sample: Library.cleanupSamples[o.id] }, o))
                currentId: CleanupLevel.current
                onActivated: id => CleanupLevel.choose(id)
            }
            // Who cleans up, or what stands in the way, with the way to the
            // services' order, and at High, that Quick cleanup can't rewrite.
            Reveal {
                open: page.cleansUp
                Column {
                    width: parent.width
                    spacing: Theme.space1
                    LinkedText {
                        objectName: "cleanedUpBy"
                        readonly property var provider: ModelText.provider(ModelText.mainRefiner)
                        width: parent.width
                        plainText: (ModelText.cleansInSpeech ? ModelText.cleanupSummary
                                    : T.cleanedUpBy(provider, ModelText.refinementModel(provider.id), ModelText.status(provider))) + " " + T.text.change
                        link: T.text.change
                        variant: "small"
                        tone: ModelText.cleansInSpeech || provider.id !== "none" && provider.state === "ready" ? "secondary" : "warning"
                        wrapMode: Text.WordWrap
                        onActivated: Navigation.follow("models", "refinementServices")
                    }
                    Reveal {
                        open: !ModelText.cleansInSpeech && CleanupLevel.current === "strong_polish" && ModelText.isQuickCleanup(ModelText.mainRefiner)
                        Txt {
                            objectName: "quickCleanupHigh"
                            width: parent.width
                            text: T.text.quickCleanupHigh
                            variant: "small"
                            tone: "secondary"
                            wrapMode: Text.WordWrap
                        }
                    }
                }
            }
        }
    }

    Section {
        id: profilesSection
        title: T.text.profiles
        caption: Schema.row("writingProfileBehavior").help
        plain: true
        SearchLanding { rowIds: ["writingProfileBehavior", "profileApps"]; target: profilesSection }
        SearchLanding {
            rowIds: Library.profiles.map(p => "profile:" + p.id)
            target: profilesSection
            onLanded: rowId => page.openProfile(rowId.slice("profile:".length))
        }
        // The editor's rows, found by search, land on the profiles; the
        // profile to open is the person's choice.
        SearchLanding {
            rowIds: ["profileCleanup", "profileTone", "profileLanguage", "profileRules", "profileServices"]
            target: profilesSection
        }
        Column {
            width: parent.width
            spacing: Theme.space3
            Grid {
                id: cards
                width: parent.width
                columns: 3
                spacing: Theme.space3
                readonly property real cardWidth: (width - spacing * (columns - 1)) / columns
                // By count, so an edit that keeps the count keeps the cards,
                // and the focus on one.
                Repeater {
                    model: Library.profiles.length
                    ProfileCard {
                        required property int index
                        readonly property var profile: Library.profiles[index] || ({})
                        objectName: "profileCard_" + profile.id
                        width: cards.cardWidth
                        name: profile.name || ""
                        tag: profile.id === Library.otherAppsProfile() ? T.text.everyOtherApp : ""
                        line: profile.id ? page.profileLine(profile) : ""
                        users: Library.profileUsers(profile.id || "").map(u => u.name)
                        selected: panel.shown && profile.id === page.selectedId
                        onClicked: page.openProfile(profile.id)
                    }
                }
                ProfileCard {
                    objectName: "newProfile"
                    width: cards.cardWidth
                    adds: true
                    name: T.text.newProfile
                    line: T.text.newProfileHelp
                    onClicked: page.addProfile()
                }
            }
        }
    }

    YourApps { id: appsSection; page: page }

    YourRules { id: rulesSection; page: page }

    // The system prompt, which few people change, folded away until opened
    // or searched for.
    Reveal {
        open: page.refines
        Section {
            Disclosure {
                id: advanced
                title: Schema.row("customSystemPromptEnabled").section
                help: T.text.promptCaption
                trailingText: Settings.values.customSystemPromptEnabled ? T.text.customPrompt : ""
                SchemaRow { rowId: "customSystemPromptEnabled" }
                Reveal {
                    open: !!Settings.values.customSystemPromptEnabled
                    SchemaRow {
                        rowId: "customSystemPrompt"
                        stacked: true
                        TextArea {
                            width: parent.width
                            mono: true
                            minHeight: 150
                            text: Settings.values.customSystemPrompt || Models.builtInSystemPrompt
                            onEditingFinished: Settings.set("customSystemPrompt", text)
                        }
                    }
                    SchemaRow {
                        id: resetPromptRow
                        rowId: "resetCustomSystemPrompt"
                        Button {
                            text: resetPromptRow.spec.actionLabel
                            iconName: "rotate-ccw"
                            size: "small"
                            enabled: !!Settings.values.customSystemPrompt && Settings.values.customSystemPrompt !== Models.builtInSystemPrompt
                            onClicked: Settings.set("customSystemPrompt", "")
                        }
                    }
                }
            }
        }
    }

    // What cleanup can see besides your words, while a service cleans up.
    Reveal {
        id: contextReveal
        open: page.refines
        Section {
            title: Schema.row("targetContextControl").section
            caption: T.text.contextCaption
            SchemaRow { rowId: "targetContextControl" }
            SchemaRow { id: screenshotRow; rowId: "includeScreenshotContext" }
            // macOS asks before Speecher captures the screen, a check only
            // while screenshots are on there.
            HealthRow {
                rowId: "screenRecording"
                shown: !!check.id && screenshotRow.enabled
            }
        }
    }

    overlay: [
        SidePanel {
            id: panel
            objectName: "profilePanel"
            iconName: Library.profileIcon(page.shownProfile.id || "")
            title: page.shownProfile.name || ""
            status: page.shownProfile.id ? page.profileLine(page.shownProfile) : ""
            closeText: Words.shell.close

            // Built the first time the panel opens.
            Deferred {
                when: panel.shown
                sourceComponent: ProfileEditor {
                    id: editor
                    objectName: "profileEditor"
                    width: parent.width
                    searchLands: false
                    showsName: false
                    profile: page.shownProfile
                    apps: Library.profileUsers(page.shownProfile.id || "")
                    onEdited: patch => refusal = Library.refusalText("profiles", Library.update("profiles", page.selectedId, patch))
                    onDeleteRequested: {
                        Library.removeProfile(page.selectedId)
                        panel.close()
                    }
                    onDuplicateRequested: {
                        const id = Library.duplicateProfile(page.shownProfile)
                        if (id) page.openProfile(id)
                    }
                    onRuleSwitched: (rule, on) => refusal = Library.refusalText("rules", Library.setProfileRule(page.selectedId, rule, on))
                    onRulesReset: refusal = Library.refusalText("profiles", Library.resetRules(page.selectedId))
                    onNewRuleRequested: {
                        rulesSection.startAdd(page.selectedId)
                        panel.close()
                        page.reveal(rulesSection)
                    }
                    onAppPicked: id => {
                        panel.close()
                        Navigation.goToRow(id === "recordingProfile" ? "meetings" : "writing", id)
                    }
                }
            }
        }
    ]
}
