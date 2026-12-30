pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import Speecher.App
import "apps"
import "text"

// How words get into apps: where they end up, the delivery steps in the
// order core tries them, each with what it relies on here; then the options,
// and a read-only list of the Apps and App Types with steps or paste keys of
// their own, each opening its row.
Page {
    id: page
    title: Schema.page("pasting").title
    subtitle: Schema.page("pasting").subtitle

    readonly property var _steps: System.deliverySteps
    function _runs(id) { return _steps.some(s => s.id === id && s.on && s.ready) }
    // Where the words end up (System.pastingOutcome): the words reach the
    // app, or stay on a clipboard Keep can use.
    readonly property bool _reachesApp: System.pastingOutcome === "delivers"
    readonly property bool _keeps: _runs("keep")
    readonly property string _outcome: {
        // What the steps that are on but can't run yet wait for, by name.
        const waiting = Schema.pasting.waitingNeeds(_steps).map(n => Schema.pasting.needs[n].label).join(" or ")
        if (!_reachesApp && _keeps)
            return waiting ? "Your words stay on the clipboard until " + waiting + " is ready."
                           : "Your words stay on the clipboard for you to paste."
        if (!_reachesApp)
            return "Nothing delivers your words until " + waiting + " is ready."
        // Insertion writes plain text whatever the format, and so does a
        // paste through wl-copy, without Speecher's clipboard helper.
        const formatted = Settings.values.outputFormat === "html"
        const delivers = !formatted || !_runs("press") ? "Delivers plain text"
                       : !System.copiesFormatted ? "Delivers plain text until Speecher's clipboard helper is available"
                       : _runs("insert") ? "Plain text when inserted, formatted when pasted" : "Delivers formatted text"
        if (_keeps) return delivers + ", and leaves a copy on your clipboard."
        if (!_runs("press")) return delivers + ", and leaves your clipboard alone."
        return delivers + ". After a paste your clipboard goes back as it was."
    }
    // Why a selection edit can't be reviewed now, or "": reading the
    // selection needs accessibility (Windows' needs no permission), then
    // applying an edit needs a step that can replace it, which on Linux,
    // where insertion can't, is Press.
    readonly property string _selectionLimit: {
        const reads = Qt.platform.os === "windows" || System.accessibility
        const applies = Qt.platform.os === "linux" ? _runs("press") : _reachesApp
        return [reads ? "" : "Reading the selection needs " + Schema.pasting.needs.accessibility.label
                             + (Qt.platform.os === "linux" ? ", which Insert above turns on." : "."),
                applies ? "" : Qt.platform.os === "linux" ? "Applying an edit needs Press paste keys, on and ready."
                                                          : "Applying an edit needs Insert or Press to run."]
            .filter(s => s).join(" ")
    }

    // Where the words end up, said once above the steps that decide it.
    Section {
        plain: true
        Txt {
            objectName: "pastingOutcome"
            width: parent.width
            text: page._outcome
            wrapMode: Text.WordWrap
        }
    }

    DeliverySteps {}

    Section {
        SchemaRow { rowId: "outputFormat" }
        SchemaRow {
            rowId: "reviewSelectionEdits"
            // A saved preference this computer can't act on says why.
            note: spec.help + (Settings.values.reviewSelectionEdits && page._selectionLimit ? " " + page._selectionLimit : "")
        }
    }

    // Those with steps or keys of their own, App Types first, with what
    // their steps and keys do here; each opens its row, where it is set.
    AppsGroup {
        objectName: "appsPasteDifferently"
        rowId: "appsPasteDifferently"
        prefix: "differently_"
        entries: Apps.types.filter(o => o.steps || o.keys).map(o => Object.assign(Schema.apps.typeLink(o, id => Library.appType(id)), {
            effective: o.effective,
            terminalWins: Schema.pasting.pastesLikeTerminals(o.id, Apps.types, Apps.entries)
        })).concat(Apps.entries.filter(e => e.steps || e.keys).map(e => Object.assign(Schema.apps.appLink(e), {
            effective: e.effective, terminalWins: false
        })))
        detailOf: entry => Schema.pasting.pastingResult(System.stepsPlan(entry.effective.steps), entry.effective.keys, entry.terminalWins)
        onChangeActivated: Navigation.follow("writing", "appTypes")
    }
}
