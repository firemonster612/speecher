pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import Speecher.App
import "meetings"
import "history"
import "transcripts"
import "history/HistoryWords.js" as H
import "meetings/MeetingWords.js" as T

// Meetings: the recorder, while one runs its transcript as it is written,
// then every meeting, newest first, a card a day, with a search over what was
// said. A meeting opens in EntryReader and Meeting settings in the list's
// place, each with the way back; "meeting:<id>" opens one from a link, and a
// link to a setting opens the settings first. While one runs, the settings
// are for the next.
Page {
    id: page
    // The reader and the settings have headings of their own.
    title: readingId > 0 || inSettings ? "" : Schema.page("meetings").title

    readonly property var t: T.text
    readonly property bool running: Recording.state !== "off"
    // The meetings the search finds, a day each, read again as History changes.
    readonly property int listed: 200
    readonly property var days: _days(search.text, _changes)
    // Taken as an argument, as the compiler drops a read that goes unused, and
    // the binding would no longer follow it.
    property int _changes: 0
    function _days(text, changes) {
        const days = []
        for (const entry of History.recent("recording", listed, text)) {
            if (!days.length || days[days.length - 1].id !== entry.day) days.push({ id: entry.day, entries: [] })
            days[days.length - 1].entries.push(entry)
        }
        return days
    }
    Connections { target: History; function onChanged() { ++page._changes } }
    // The newest meeting, where Speecher closed during it and nobody has said
    // yet whether it goes on; or null.
    readonly property var interrupted: _interrupted(_changes)
    function _interrupted(changes) {
        const newest = History.recent("recording", 1)[0]
        return newest && newest.secondPass.state === "interrupted" ? newest : null
    }
    // The meeting open in the reader, 0 for none, and the line it opened at.
    property real readingId: 0
    property real readAt: -1
    property bool inSettings: false
    // The page showed the meeting that is being stopped.
    property bool _watched: false

    // Where item is on the page; its y, so a binding follows it.
    function _topOf(item, y) { return item.mapToItem(page.flickable.contentItem, 0, 0).y }
    function read(id, atMs) {
        inSettings = false
        readAt = atMs
        readingId = id
    }
    function _land(rowId) {
        if (rowId.startsWith("meeting:")) {
            read(Number(rowId.slice("meeting:".length)), -1)
            Navigation.pendingRow = ""
        } else if (Schema.row(rowId)?.page === "meetings") {
            readingId = 0
            inSettings = !["recordingControl", "meetingList"].includes(rowId)
        }
    }
    Connections { target: page.showing ? Navigation : null; function onPendingRowChanged() { page._land(Navigation.pendingRow) } }
    readonly property string nextRecording: running ? T.text.nextRecording : ""
    // Call audio is recorded only where both sources are chosen and this
    // computer can capture them; the page's words follow.
    readonly property bool micOnly: Recording.plan.sources !== "both"
    findField: readingId ? (readerSlot.item as EntryReader)?.findField ?? null : inSettings ? null : transcript.open ? liveLines.findField : search
    objectName: "meetingsPage"
    subtitle: !title ? "" : micOnly ? page.t.subtitleMicOnly : Schema.page("meetings").subtitle

    // The service's status under Run with says whether it is signed in.
    onOpened: { _land(Navigation.pendingRow); ModelText.checkUnknownSignIns() }
    function _fill() {
        lines.clear()
        Recording.lines.slice().sort((a, b) => H.saidAt(a) - H.saidAt(b)).forEach(line => lines.append(line))
    }
    Component.onCompleted: _fill()
    Connections {
        target: Recording
        // By when it was said: the two sides' words don't come in that order.
        function onLineAdded(line) {
            let at = lines.count
            while (at > 0 && H.saidAt(lines.get(at - 1)) > H.saidAt(line)) --at
            lines.insert(at, line)
        }
        function onSpeakerRenamed(from, to) {
            for (let i = 0; i < lines.count; ++i)
                if (lines.get(i).speaker === from) lines.setProperty(i, "speaker", to)
        }
        function onStateChanged() {
            if (Recording.state === "starting") page._fill()
            // Whoever watched it goes on to what became of it.
            const ended = page._watched && Recording.state === "off"
            page._watched = Recording.state === "stopping" && page.showing && !page.inSettings && page.readingId === 0
            if (ended && History.entry(Recording.lastEntry).id) page.read(Recording.lastEntry, -1)
        }
    }
    ListModel { id: lines }

    headerActions: Button {
        objectName: "meetingSettings"
        text: page.t.settings
        iconName: "settings-2"
        visible: !page.inSettings
        onClicked: { page.readingId = 0; page.inSettings = true }
    }

    Switcher {
        width: parent.width
        currentIndex: page.inSettings ? 1 : page.readingId > 0 ? 2 : 0

        Column {
            spacing: Theme.sectionGap
            Interrupted { width: parent.width; meeting: page.interrupted }
            Recorder { width: parent.width }

            // The transcript as it is written, following the newest line.
            Reveal {
                id: transcript
                open: Recording.state === "recording" || Recording.state === "stopping"
                Section {
                    width: parent.width
                    title: page.t.transcript
                    actions: [
                        Button {
                            objectName: "liveCopyPath"
                            text: page.t.copyPath
                            iconName: "copy"
                            size: "small"
                            onClicked: { History.copyPath(Recording.lastEntry); Toaster.show(page.t.pathCopied, { icon: "copy" }) }
                        },
                        Button { text: page.t.openTranscript; iconName: "external-link"; size: "small"; onClicked: Qt.openUrlExternally(Recording.fileUrl) }
                    ]
                    TranscriptReader {
                        id: liveLines
                        topPadding: Theme.space3
                        bottomPadding: Theme.space3
                        model: lines
                        entryId: Recording.lastEntry
                        live: true
                        // As much as the window shows without scrolling the page,
                        // so the newest line is in view.
                        maxHeight: Math.max(160, page.flickable.height - page._topOf(transcript, transcript.y) - 140)
                    }
                }
            }

            Column {
                id: meetings
                width: parent.width
                spacing: Theme.space3
                SearchLanding { rowIds: ["meetingList"]; target: meetings; onLanded: search.forceActiveFocus() }
                Item {
                    width: parent.width
                    implicitHeight: search.implicitHeight
                    Txt { text: page.t.yours; variant: "heading"; anchors.verticalCenter: parent.verticalCenter }
                    SearchField {
                        id: search
                        objectName: "meetingSearch"
                        anchors.right: parent.right
                        width: Math.min(Theme.fieldWidth, parent.width / 2)
                        placeholderText: page.t.search
                        clearText: page.t.clearSearch
                    }
                }
                RowList {
                    id: dayList
                    values: page.days
                    spacing: Theme.space4
                    delegate: Section {
                        id: day
                        required property string key
                        readonly property var of: dayList.entry(key)
                        width: dayList.width
                        caption: H.dayHeading(key, Insights.today)
                        RowList {
                            id: dayRows
                            values: day.of ? day.of.entries : []
                            delegate: HistoryRow {
                                required property string key
                                required property int index
                                entry: dayRows.entry(key)
                                first: index === 0
                                // The one running is on this page already.
                                onReadRequested: atMs => { if (!entry.live) page.read(entry.id, atMs) }
                                onDeleteRequested: { if (!entry.live) { page.read(entry.id, -1); (readerSlot.item as EntryReader).askDelete = true } }
                            }
                        }
                    }
                }
                Reveal {
                    open: page.days.length === 0
                    Card { width: parent.width; EmptyState { width: parent.width; compact: true; text: search.text ? page.t.noMatch : page.t.none } }
                }
            }
        }

        // Built the first time it is opened, by hand or for a row in it.
        Deferred {
            when: page.inSettings
            sourceComponent: Column {
                spacing: Theme.sectionGap
                Column {
                    width: parent.width
                    spacing: Theme.space2
                    TextLink { objectName: "settingsBack"; text: page.t.back; iconName: "arrow-left"; onActivated: page.inSettings = false }
                    Txt { text: page.t.settings; variant: "display" }
                }
                Section {
                    caption: page.nextRecording
                    SettingRow {
                        title: page.t.models
                        help: MeetingModels.summary
                        Button { objectName: "openMeetingModels"; text: page.t.openSpeech; size: "small"; onClicked: Navigation.follow("models", "recordingService") }
                    }
                    ServiceStatus { role: "speech"; serviceId: MeetingModels.sentTo(MeetingModels.during) ? MeetingModels.during.service : "" }
                    SettingRow {
                        id: profileRow
                        title: Schema.row("recordingProfile").label
                        help: Schema.row("recordingProfile").help
                        SearchLanding { rowIds: ["recordingProfile"]; target: profileRow; onLanded: profileRow.highlight() }
                        Row {
                            spacing: Theme.space2
                            Button {
                                text: page.t.editProfile
                                size: "small"
                                anchors.verticalCenter: parent.verticalCenter
                                onClicked: Navigation.follow("writing", "profile:" + Recording.plan.profile)
                            }
                            Select {
                                objectName: "meetingProfile"
                                options: Library.profileOptions
                                currentId: Recording.plan.profile || ""
                                onChosen: id => Settings.set("recordingProfile", id)
                            }
                        }
                    }
                    SchemaRow {
                        rowId: "recordingCleanUp"
                        note: T.cleanUpHelp(spec.help, MeetingModels.cleanerName)
                    }
                    ServiceStatus { role: "refinement"; serviceId: Settings.values.recordingCleanUp ? MeetingModels.cleaner : "" }
                }

                Section {
                    id: calls
                    readonly property var appsSpec: Schema.row("recordingCallApps")
                    title: Schema.row("recordingDetectCalls").section
                    SchemaRow { rowId: "recordingDetectCalls" }
                    Reveal {
                        open: !!Settings.values.recordingDetectCalls
                        Column {
                            id: callApps
                            width: parent.width
                            SearchLanding { rowIds: ["recordingCallApps"]; target: callApps }
                            Repeater {
                                model: Settings.values.recordingCallApps || []
                                SettingRow {
                                    id: callApp
                                    required property var modelData
                                    first: false
                                    title: modelData.name
                                    Select {
                                        objectName: "callApp_" + callApp.modelData.app
                                        options: calls.appsSpec.options
                                        currentId: callApp.modelData.choice
                                        onChosen: id => Settings.set("recordingCallApps", [{ app: callApp.modelData.app, choice: id }])
                                    }
                                }
                            }
                            SchemaRow { rowId: "recordingCallEnd"; first: false }
                        }
                    }
                }

                Section {
                    visible: Voices.available
                    title: Schema.row("recordingVoices").section
                    SchemaRow { rowId: "recordingVoices" }
                    // Still here while it is off, to be forgotten.
                    RowList {
                        id: people
                        values: Voices.people
                        keyOf: person => person.name
                        delegate: SettingRow {
                            id: person
                            required property string key
                            readonly property var of: people.entry(key) || ({ name: key, at: new Date() })
                            objectName: "voiceOf_" + key
                            first: false
                            title: of.name
                            help: T.lastHeard(of, H.dayHeading(Qt.formatDate(of.at, "yyyy-MM-dd"), Insights.today))
                            Button { objectName: "forgetVoice"; text: page.t.forget; size: "small"; onClicked: Voices.forget(person.key) }
                        }
                    }
                }

                SaveTranscripts {
                    caption: page.nextRecording
                    folder: Recording.plan.folder
                    folderUrl: Recording.plan.folderUrl
                    folderRowId: "recordingFolder"
                    formats: Schema.row("recordingFormat").options
                    format: Settings.values.recordingFormat
                    formatHelp: Schema.row("recordingFormat").help
                    formatRowId: "recordingFormat"
                    onFolderChosen: folder => Recording.setFolder(folder)
                    onFormatChosen: id => Settings.set("recordingFormat", id)
                    SchemaRow {
                        rowId: "recordingKeepAudio"
                        note: page.micOnly ? spec.micOnlyHelp : spec.help
                    }
                }

                Section {
                    title: Schema.row("recordingSources").section
                    caption: page.nextRecording
                    SchemaRow {
                        rowId: "recordingSources"
                        // Where this computer can't capture what it plays, the row
                        // stays at Microphone only and says why.
                        enabled: Recording.canRecordCallAudio
                        value: Recording.canRecordCallAudio ? Settings.values.recordingSources : "mic"
                        note: Recording.canRecordCallAudio ? spec.help : spec.fixedHelp
                    }
                    SchemaRow { rowId: "recordingPill" }
                    // Its help says what counts as speaking, with a link to where that
                    // is set, which stays usable while this is on.
                    SchemaRow {
                        rowId: "recordingAutoStop"
                        note: T.autoStopHelp(spec.help, Schema.valueLabel(Schema.row("vadThresholdPercent"), Settings.values.vadThresholdPercent))
                        helpLink: Schema.row("vadThresholdPercent").label
                        onHelpLinkActivated: Navigation.follow("audio", "vadThresholdPercent")
                    }
                    // The shortcut is set in Settings › Shortcuts with the others; this says
                    // which it is.
                    SettingRow {
                        id: shortcutLine
                        readonly property var spec: Schema.row("recordingShortcut")
                        readonly property var keys: Settings.values.recordingShortcut || []
                        shown: !!System.hasGlobalShortcuts
                        title: spec.label
                        help: keys.length ? spec.setOn : spec.notSet
                        Row {
                            spacing: Theme.space3
                            KeyCombo { visible: shortcutLine.keys.length > 0; keys: shortcutLine.keys; anchors.verticalCenter: parent.verticalCenter }
                            Button { text: shortcutLine.spec.change; size: "small"; onClicked: Navigation.follow("shortcuts", "recordingShortcut") }
                        }
                    }
                }
            }
        }

        Deferred {
            id: readerSlot
            when: page.readingId > 0
            sourceComponent: EntryReader {
                objectName: "meetingReader"
                entryId: page.readingId
                startAt: page.readAt
                find: search.text
                backText: page.t.back
                onClosed: page.readingId = 0
            }
        }
    }
}
