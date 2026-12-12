pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import Speecher.App
import "apps"
import "history"
import "history/HistoryWords.js" as HistoryText

// Privacy & data, in the Settings dialog: every choice about what Speecher
// keeps or shares, each in one place. It edits What Speecher Keeps, its days
// and Clear history itself, lists the Apps and App Types that keep less, and
// says what is kept whatever that choice: how long Recordings stay, the last
// dictation, and what learning from edits and refinement see, each linking
// to where it is set.
Page {
    id: page
    objectName: "privacyPage"
    title: Schema.page("privacy").title
    subtitle: Schema.page("privacy").subtitle

    // The level What Speecher Keeps is lowered to while it asks about the
    // text already kept.
    property string _lowerTo: ""

    readonly property var t: ({
        deleteKeptQuestion: "Delete the text you've kept?",
        deleteKeptDetail: n => Words.count(n, "dictation or file holds", "dictations and files hold") + " text. Keep it and it goes when its days are up.",
        keepKept: "Keep it",
        // What refinement is sent besides the words, by what is on and usable.
        sees: (text, screenshot) => text && screenshot ? "Text around your cursor and a screenshot"
                                  : text ? "Text around your cursor, no screenshot"
                                  : screenshot ? "A screenshot, not the text around your cursor"
                                  : "Only your words",
        cleanupOff: "Nothing: Clean up my words is off",
        learning: (mode, count) => Schema.valueLabel(Schema.row("correctionLearningControl"), mode)
                                   + ", " + Words.count(count, "correction", "corrections") + " kept",
        // Home's count and History's are of different entries, so each
        // says what it counts.
        counted: (count, since) => "Home counts " + Words.count(count, "dictation", "dictations") + " since " + Qt.formatDate(since, "MMMM yyyy") + ". ",
        holdsText: count => "History holds the text of " + Words.count(count, "dictation or file", "dictations and files") + "."
    })
    // The Apps and App Types that keep less than What Speecher Keeps, App
    // Types first, each with its choice, as Pasting lists those that paste
    // differently.
    readonly property var _leftOut: Apps.types.filter(o => o.history).map(o => Object.assign(Schema.apps.typeLink(o, id => Library.appType(id)), { history: o.history }))
        .concat(Apps.entries.filter(e => e.history).map(e => Object.assign(Schema.apps.appLink(e), { history: e.history })))
    readonly property string _refinementSees: {
        if (!Settings.values.refinementEnabled) return t.cleanupOff
        const sends = id => !!Settings.values[id] && Usable.usable(Schema.row(id))
        return t.sees(sends("targetContextControl"), sends("includeScreenshotContext"))
    }
    // Keeping less than text asks about the text already kept. Any other
    // choice drops a question still open, so its answer can't save it.
    function chooseKeeps(id) {
        const below = id === "nothing" || id === "stats"
        _lowerTo = below && History.keptText > 0 && Schema.keepsText(Settings.values.historyKeeps) ? id : ""
        if (_lowerTo === "") Settings.set("historyKeeps", id)
    }

    // What Speecher keeps of each dictation and file, for how long, and
    // clearing it.
    Section {
        id: historySection
        objectName: "privacySection"
        SchemaRow {
            id: keepsRow
            rowId: "historyKeeps"
            stacked: true
            note: (spec.options.find(o => o.id === value) || { help: "" }).help + " " + spec.help
            SegmentedControl {
                objectName: "historyKeeps"
                options: keepsRow.spec.options
                currentId: keepsRow.value ?? ""
                onActivated: id => page.chooseKeeps(id)
            }
        }
        // Keeping less than text: what is kept goes now, or when its days are up.
        InlineConfirm {
            open: page._lowerTo !== ""
            text: page.t.deleteKeptQuestion
            detail: page.t.deleteKeptDetail(History.keptText)
            confirmText: Words.delete_
            cancelText: page.t.keepKept
            onConfirmed: {
                Settings.set("historyKeeps", page._lowerTo)
                clearConfirm.clearNow("all", false)
                page._lowerTo = ""
            }
            onCancelled: {
                Settings.set("historyKeeps", page._lowerTo)
                page._lowerTo = ""
            }
        }
        SchemaRow { rowId: "historyTextDays" }
        SchemaRow { rowId: "historyAudioDays" }
        SchemaRow {
            rowId: "clearHistory"
            note: Insights.kept > 0 || History.keptText > 0
                  ? (Insights.kept > 0 ? page.t.counted(Insights.kept, Insights.firstDictation) : "") + page.t.holdsText(History.keptText)
                  : spec.help
            MenuButton {
                objectName: "clearHistory"
                label: HistoryText.text.clear
                items: HistoryText.text.clearRanges
                onPicked: id => { if (!clearConfirm.ask(id)) confirm(HistoryText.text.nothingToClear) }
            }
        }
        ClearConfirm { id: clearConfirm }
    }

    AppsGroup {
        objectName: "historyExcludedApps"
        rowId: "historyExcludedApps"
        prefix: "leftOut_"
        entries: page._leftOut
        detailOf: entry => Schema.apps.historyLabel(entry.history)
        onChangeActivated: Navigation.follow("writing", "appHistory")
    }

    // What is kept or sent besides History. Links, not copies: each setting
    // has one home, and this says how it is set there.
    Section {
        title: Schema.row("privacyLastText").section
        SchemaRow {
            rowId: "historyRecordings"
            trailingText: Settings.values.recordingKeepAudio ? spec.withAudio : spec.until
            clickable: true
            onClicked: Navigation.follow("recordings", "recordingKeepAudio")
        }
        SchemaRow { rowId: "privacyLastText" }
        SchemaRow {
            rowId: "privacyLearnedCorrections"
            trailingText: page.t.learning(Settings.values.correctionLearningControl, Library.vocabulary.filter(e => e.learned).length)
            clickable: true
            onClicked: Navigation.follow("vocabulary", "correctionLearningControl")
        }
        SchemaRow {
            rowId: "privacyRefinementSees"
            trailingText: page._refinementSees
            clickable: true
            onClicked: Navigation.follow("writing", "targetContextControl")
        }
    }
}
