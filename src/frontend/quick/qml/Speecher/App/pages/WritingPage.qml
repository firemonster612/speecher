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

    readonly property bool cleansUp: Settings.values.refinementEnabled !== false
    // Every service a dictation may use, profiles' own included.
    readonly property bool refines: ModelText.refinersInUse().length > 0
    // The rows in the custom prompt's group, which opens for a search that
    // lands on one of them.
    readonly property var promptRows: Schema.rows.filter(r => r.page === "writing" && r.section === Schema.row("customSystemPromptEnabled").section)
                                                 .map(r => r.id)

    // The profile open in the panel, by id, or empty.
    property string selectedId: ""
    readonly property var selected: Library.profiles.find(p => p.id === selectedId) || null
    // What the panel shows, kept while it closes so it doesn't empty first.
    property var shownProfile: ({})
    onSelectedChanged: {
        if (selected) shownProfile = selected
        else panel.close()
    }
    readonly property string otherProfile: (Apps.types.find(o => o.id === "general") || { profile: "" }).profile

    function openProfile(id) {
        selectedId = id
        panel.open()
    }
    function profileLine(p) {
        return T.profileLine(p, Library.levelLabel(p.cleanupLevel), Library.toneLabel(p.tone), cleansUp)
    }
    // A new profile follows the default level; it opens with its name to
    // type.
    function addProfile() {
        const id = Library.newId("custom_profile")
        if (!Library.add("profiles", { id: id, name: Library.newProfileName(), cleanup: "", tone: "none", language: "",
                                       speech: "", speechModel: "", refinement: "", refinementModel: "" }))
            openProfile(id)
    }
    // A custom profile with the same level, tone, language, rule switches
    // and first services, used by no app yet. A first service no longer
    // offered can't be copied, so it is left out then.
    function duplicateProfile(p) {
        const id = Library.newId("custom_profile")
        const copy = { id: id, name: T.copyName(p.name, n => Library.profiles.some(o => o.name.toLowerCase() === n.toLowerCase())),
                       cleanup: p.cleanup, tone: p.tone, language: p.language,
                       speech: p.speech, speechModel: p.speechModel, refinement: p.refinement, refinementModel: p.refinementModel }
        let refused = Library.add("profiles", copy)
        if (refused === "missing")
            refused = Library.add("profiles", Object.assign(copy, { speech: "", speechModel: "", refinement: "", refinementModel: "" }))
        if (refused) return
        Object.keys(p.rules).forEach(rule => Library.setProfileRule(id, rule, p.rules[rule]))
        openProfile(id)
    }
    // Off turns cleanup off everywhere; a level turns it on as the default.
    // A new default resets the rule changes of the profiles that follow it,
    // which the toast's Undo puts back with the old level.
    function chooseLevel(id) {
        if (id === "off") {
            Settings.set("refinementEnabled", false)
            return
        }
        const before = Settings.values.cleanupLevel
        const reset = id === before ? [] : Library.profiles.filter(p => !p.cleanup && p.changedRules > 0).map(p => ({
            id: p.id, rules: Library.builtInRules.reduce((on, r) => Object.assign(on, { [r.id]: !!p.rules[r.id] }), {}) }))
        if (!cleansUp) Settings.set("refinementEnabled", true)
        if (id !== before) Settings.set("cleanupLevel", id)
        if (!reset.length) return
        Toaster.show(T.rulesReset(Library.levelLabel(id), reset.length), {
            icon: "rotate-ccw", actionText: Words.undo,
            action: () => {
                Settings.set("cleanupLevel", before)
                reset.forEach(p => Object.keys(p.rules).forEach(rule => Library.setProfileRule(p.id, rule, p.rules[rule])))
            }
        })
    }

    Connections {
        target: Navigation
        function onPendingRowChanged() {
            if (page.promptRows.includes(Navigation.pendingRow)) advanced.open = true
        }
    }
    // Page moves its content into the view as it completes; the jump bar
    // finds its place again after that.
    property int _placed: 0
    Component.onCompleted: {
        Models.checkComputer()
        ModelText.checkUnknownSignIns()
        Qt.callLater(() => _placed++)
    }

    // The jump bar's sections, those showing, and the one in view: the last
    // whose top has reached the bar, or the last of all once the page can
    // scroll no further. One pressed stays lit while the page scrolls to it
    // and until it scrolls on, as a short section at the end may not reach
    // the bar.
    readonly property var jumps: [
        { label: T.text.jump.level, target: levelSection },
        { label: T.text.jump.profiles, target: profilesSection },
        { label: T.text.jump.apps, target: appsSection },
        { label: T.text.jump.rules, target: rulesSection },
        { label: T.text.jump.context, target: contextReveal }
    ].filter(j => j.target !== contextReveal || page.refines)
    readonly property int inView: {
        const flick = flickable
        if (_jumped >= 0) return _jumped
        if (flick.contentY >= flick.originY + flick.contentHeight - flick.height - 1) return jumps.length - 1
        let lit = 0
        jumps.forEach((j, i) => { if (j.target.mapToItem(page, 0, 0).y <= 100) lit = i })
        return lit
    }
    property int _jumped: -1
    property real _jumpedTo
    property bool _arrived
    function jumpTo(i) {
        const flick = flickable
        const y = jumps[i].target.mapToItem(flick.contentItem, 0, 0).y
        // Where reveal() scrolls it.
        _jumpedTo = Math.max(flick.originY, Math.min(y - 90, flick.originY + flick.contentHeight - flick.height))
        _arrived = Math.abs(flick.contentY - _jumpedTo) < 1
        _jumped = i
        reveal(jumps[i].target)
    }
    Connections {
        target: page.flickable
        function onContentYChanged() {
            if (page._jumped < 0) return
            if (Math.abs(page.flickable.contentY - page._jumpedTo) < 1) page._arrived = true
            else if (page._arrived) page._jumped = -1
        }
    }

    // Where the jump bar sits until the page scrolls it up to the top,
    // where it stays.
    Item {
        id: jumpPlace
        width: parent.width
        height: jumpBar.implicitHeight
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
            LevelCards {
                id: levelCards
                objectName: "levelCards"
                width: parent.width
                options: [{ id: "off", label: T.text.off, help: T.text.offHelp, sample: Library.cleanupSamples.none }]
                    .concat(Schema.row("cleanupLevel").options.map(o => ({
                        id: o.id, label: o.label, help: Library.cleanupLevels.find(l => l.id === o.id).help,
                        sample: Library.cleanupSamples[o.id] })))
                currentId: page.cleansUp ? Settings.values.cleanupLevel || "" : "off"
                onActivated: id => page.chooseLevel(id)
            }
            // Who cleans up, or what stands in the way, with the way to the
            // services' order.
            Reveal {
                open: page.cleansUp
                LinkedText {
                    objectName: "cleanedUpBy"
                    readonly property var provider: ModelText.provider(ModelText.mainRefiner)
                    width: parent.width
                    plainText: T.cleanedUpBy(provider, ModelText.refinementModel(provider.id), ModelText.status(provider)) + " " + T.text.change
                    link: T.text.change
                    variant: "small"
                    tone: provider.id !== "none" && provider.state === "ready" ? "secondary" : "warning"
                    wrapMode: Text.WordWrap
                    onActivated: Navigation.follow(Schema.row("refinementServices").page, "refinementServices")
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
            // Without app detection, every dictation takes the profile for
            // apps Speecher doesn't recognize.
            AccessibilityNotice { shown: !System.identifiesAppsWithoutAccessibility; what: Schema.pasting.accessibilityUses.profiles }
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
                        tag: profile.id === page.otherProfile ? T.text.everyOtherApp : ""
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

    YourApps { id: appsSection }

    YourRules { id: rulesSection }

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
                Component.onCompleted: open = page.promptRows.includes(Navigation.pendingRow)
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
            AccessibilityNotice { what: Schema.pasting.accessibilityUses.context }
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
        // The jump bar: in its place under the heading, and kept at the top
        // once the page scrolls past it.
        Rectangle {
            id: jumpStrip
            // Its place in the page, worked out again whenever what moves it
            // changes: the content's move into the view, the scroll, the
            // width, and the heading above it as it lays out.
            readonly property point at: placeOf(page._placed, page.flickable.contentY, page.width,
                                                jumpPlace.parent.y, jumpPlace.parent.parent.y, jumpPlace.parent.parent.x)
            function placeOf() { return jumpPlace.mapToItem(page, 0, 0) }
            readonly property bool pinned: at.y - Theme.space2 < 0
            y: Math.max(0, at.y - Theme.space2)
            width: page.width
            height: jumpBar.implicitHeight + Theme.space2 * 2
            color: Theme.sheet
            JumpBar {
                id: jumpBar
                objectName: "jumpBar"
                x: jumpStrip.at.x
                y: Theme.space2
                labels: page.jumps.map(j => j.label)
                currentIndex: page.inView
                onPicked: i => page.jumpTo(i)
            }
            Rectangle {
                anchors.bottom: parent.bottom
                width: parent.width
                height: 1
                color: Theme.rule
                opacity: jumpStrip.pinned ? 1 : 0
                Behavior on opacity { Ease { duration: Theme.fast } }
            }
        },
        SidePanel {
            id: panel
            objectName: "profilePanel"
            iconName: Library.profileIcon(page.shownProfile.id || "")
            title: page.shownProfile.name || ""
            status: page.shownProfile.id ? page.profileLine(page.shownProfile) : ""
            closeText: Words.shell.close
            onClosed: page.selectedId = ""

            ProfileEditor {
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
                onDuplicateRequested: page.duplicateProfile(page.shownProfile)
                onRuleSwitched: (rule, on) => refusal = Library.refusalText("rules", Library.setProfileRule(page.selectedId, rule, on))
                onRulesReset: refusal = Library.refusalText("profiles", Library.resetRules(page.selectedId))
                onNewRuleRequested: {
                    rulesSection.startAdd(page.selectedId)
                    panel.close()
                    page.reveal(rulesSection)
                }
                onAppPicked: id => {
                    panel.close()
                    Navigation.goToRow("writing", id)
                }
            }
        }
    ]
}
