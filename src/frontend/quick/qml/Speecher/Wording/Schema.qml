pragma Singleton
import QtQuick
import "schema/pages.js" as Pages
import "schema/shortcuts.js" as Shortcuts
import "schema/microphone.js" as Microphone
import "schema/speech.js" as Speech
import "schema/feedback.js" as Feedback
import "schema/refinement.js" as Refinement
import "schema/profiles.js" as Profiles
import "schema/vocabulary.js" as Vocabulary
import "schema/apps.js" as Apps
import "schema/pasting.js" as Pasting
import "schema/services.js" as Services
import "schema/models.js" as Models
import "schema/general.js" as General
import "schema/history.js" as History
import "schema/meetings.js" as Meetings
import "schema/updates.js" as Updates

// The settings layout and its wording, which belong to the UI: pages, and
// rows with their label, help, control kind and options. Every settings page
// and the search palette read rows from here by id; Settings holds their
// values under the same ids, and option ids are the values core stores.
//
// Row fields: id, page, section, kind (toggle, choice, slider, text, secret,
// shortcut, action, custom), label, help, options
// [{ id, label, help?, icon? }], control (segmented, select, cards, or
// language for the Spoken language's LanguageSelect) for choices, min/max/step/unit for sliders, placeholder for text, actionLabel
// and actionIcon for actions, keywords for search, fold for a row in one of
// its page's folds (pages.js), and enabledWhen
// { id, equals } to grey a row out until another row has a value (a list
// of them: until any has), and hiddenWhen { id, equals } to fold it away
// while another row has a value (equals is one value, or a list of them;
// notEquals in its place is any other value).
// usableWhen names the condition a row needs to be used now (blur,
// accessibility, automaticDownloads, screenshotReader; Usable in
// Speecher.App holds them): without it the row is off and greyed on its page
// and in search, showing its disabledHelp, and its saved value stays.
// needsShaders greys a row out too where the window can't run the shaders
// that what it sets needs (Usable.turnedOn); its saved value still shows.
// needs names what a row or an option needs of the computer, a System
// property such as hasVirtualKeyboard, or "!" and one for a row only a
// computer without it has; without it, its page and search leave it out,
// and a choice left with one option leaves its row out (available,
// options).
// On Models, view names the job's view a row is in (speech or refinement),
// and panel the service panel that holds it (chatgpt, claude, computer,
// servers, cliproxy); a search for the row opens both first.
// disabledHelp is help shown while the row is greyed out, and offHelp while
// its switch is off. Custom rows may also carry wording for their own
// controls: emptyText and addLabel for lists.
QtObject {
    readonly property var pages: Pages.pages
    // The sidebar's pages and the Settings dialog's, each in order.
    readonly property var sidebarPages: pages.filter(p => !p.dialog)
    readonly property var dialogPages: pages.filter(p => p.dialog)
    // The dialog pages' folds, each with its page: { id, page, title,
    // summary, file, keywords, needs }.
    readonly property var folds: pages.reduce((all, p) => all.concat((p.folds || []).map(f => Object.assign({ page: p.id }, f))), [])
    // Rows the search palette offers before anything is typed.
    readonly property var suggestions: ["globalShortcut", "shortcutBehavior", "showLiveText", "whileDictating"]
    readonly property var rows: [].concat(Shortcuts.rows, Microphone.rows, Speech.rows, Feedback.rows,
                                          Refinement.rows, Profiles.rows, Vocabulary.rows, Apps.rows, Pasting.rows,
                                          Services.rows, Models.rows, General.rows, History.rows, Meetings.rows,
                                          Updates.rows)
    // The Apps page's wording beyond its rows: the App Types, the Pasting
    // choices and the editor's and picker's words (schema/apps.js).
    readonly property var apps: Apps
    // The Vocabulary page's wording beyond its rows: its filters, editor and
    // import (schema/vocabulary.js).
    readonly property var vocabulary: Vocabulary
    // Delivery's wording beyond its rows: the paste keys, what a Pasting
    // choice leaves of the steps, and a step's needs (schema/pasting.js).
    readonly property var pasting: Pasting
    // Each row's Since Version, by row id: { rowId: "0.2.1" }.
    readonly property var since: Updates.since

    readonly property var _rowsById: {
        const map = {}
        for (const r of rows) map[r.id] = r
        return map
    }
    readonly property var _pagesById: {
        const map = {}
        for (const p of pages) map[p.id] = p
        return map
    }

    function row(id) {
        return _rowsById[id] || { id: id, page: "", label: id, help: "This row is not in the schema yet.", kind: "missing" }
    }
    // Whether a popup style, by its id, has an animation of its own.
    function popupFigure(style) { return row("popupStyle").options.some(o => o.id === style && o.figure === true) }
    // Whether What Speecher Keeps (the historyKeeps row's option id) keeps
    // the words of new dictations and files: text, or text and audio.
    function keepsText(keeps) { return keeps === "text" || keeps === "audio" }
    // A fold by its id, or null.
    function fold(id) { return folds.find(f => f.id === id) || null }
    // A page by its id.
    function page(id) { return _pagesById[id] || { id: id, title: id, icon: "circle" } }
    // Where a page is, as words: "Settings › Pasting" for a page in the
    // Settings dialog, or its title.
    function trail(id) {
        const p = page(id)
        return p.dialog ? Words.shell.settings + " › " + p.title : p.title
    }
    // Where a row is: its page's trail, the fold it is in where this
    // computer has it (has(need) answers), and its section, if it has them:
    // "Settings › Audio › Microphone timing".
    function rowTrail(spec, has) {
        const f = fold(spec.fold)
        return trail(spec.page) + (f && available(f, has) ? " › " + f.title : "") + (spec.section ? ", " + spec.section : "")
    }

    // Whether this computer has the row; has(need) answers for a needs.
    function available(spec, has) {
        if (!_met(spec.needs, has)) return false
        return spec.kind !== "choice" || options(spec, has).length > 1
    }
    function _met(need, has) { return !need || (need[0] === "!" ? !has(need.slice(1)) : !!has(need)) }
    // Whether the row that turns this one on (enabledWhen) is on, by the
    // values Settings holds.
    function rowEnabled(spec, values) {
        return !spec.enabledWhen || [].concat(spec.enabledWhen).some(when => _holds(when, values))
    }
    // Whether hiddenWhen folds the row away now.
    function rowHidden(spec, values) {
        return !!spec.hiddenWhen && _holds(spec.hiddenWhen, values)
    }
    // Whether a row's value meets { id, equals } or { id, notEquals }.
    function _holds(when, values) {
        const value = values[when.id]
        if ("notEquals" in when) return value !== when.notEquals
        return Array.isArray(when.equals) ? when.equals.indexOf(value) >= 0 : value === when.equals
    }
    // The row's options this computer has.
    function options(spec, has) {
        return (spec.options || []).filter(o => _met(o.needs, has))
    }

    // Ranks pages and the rows this computer has (available) against query.
    // Every word has to match somewhere; matches in the label count most,
    // then keywords, section and help. A page in the Settings dialog also
    // matches "Settings", so searching for it finds them all; such a page
    // and its rows carry the path to it as their trail, and so does a fold
    // this computer has, found by its title.
    // extra are rows that aren't in the schema, such as saved exceptions,
    // searched the same way; each carries its own type, and may carry its
    // own icon in place of its page's.
    function search(query, limit, has, extra) {
        const words = query.toLowerCase().split(/\s+/).filter(w => w.length > 0)
        if (!words.length) return []
        // Looked for as patterns: lower-casing every row's text at each letter
        // typed leaves enough strings behind to set the garbage collector off.
        // Only in ASCII, as patterns don't know every other letter's cases. A
        // word with such a letter isn't in ASCII text, so it needs none.
        const beyondAscii = /[^\x00-\x7f]/
        const sought = words.map(w => ({ word: w, pattern: beyondAscii.test(w) ? null
                                             : new RegExp(w.replace(/[.*+?^${}()|[\]\\]/g, "\\$&"), "i") }))
        const score = (fields) => {
            let total = 0
            for (const w of sought) {
                let best = 0
                for (const [text, weight] of fields) {
                    if (!text) continue
                    const lowered = beyondAscii.test(text)
                    const t = lowered ? text.toLowerCase() : text
                    const i = lowered ? t.indexOf(w.word) : w.pattern ? t.search(w.pattern) : -1
                    if (i < 0) continue
                    const atWord = i === 0 || /[\s\-&(]/.test(t[i - 1])
                    best = Math.max(best, weight * (atWord ? 1.6 : 1) * (i === 0 ? 1.3 : 1))
                }
                if (best === 0) return 0
                total += best
            }
            return total
        }
        // Ties keep the schema's order, so rows of one page read as they do
        // there.
        const results = []
        for (const p of pages) {
            const parentTitle = p.dialog ? Words.shell.settings : ""
            // A page whose title the query names, give or take its ending
            // ("paste" for Pasting), comes before its own rows.
            const stems = p.title.toLowerCase().split(/\s+/)
            const named = words.every(w => w.length >= 4 && stems.some(t => t.startsWith(w.slice(0, -1))))
            const s = score([[p.title, 12], [parentTitle, 6], [p.keywords, 5]]) + (named ? 30 : 0)
            if (s > 0) results.push({ type: "page", id: p.id, page: p.id, label: p.title, icon: p.icon,
                                      trail: p.dialog ? trail(p.id) : "", score: s + 4 })
        }
        for (const f of folds) {
            const s = score([[f.title, 10], [f.keywords, 6], [f.summary, 2]])
            if (s > 0 && available(f, has)) results.push({ type: "fold", id: f.id, page: f.page, label: f.title, icon: page(f.page).icon,
                                                            trail: trail(f.page), score: s })
        }
        for (const r of rows.concat(extra || [])) {
            const optionText = options(r, has).map(o => o.label).join(" ")
            const s = score([[r.label, 10], [r.keywords, 6], [r.section, 4], [optionText, 3], [r.help, 2]])
            if (s > 0 && !r.opens && available(r, has)) results.push({ type: r.type || "row", id: r.id, page: r.page, label: r.label, icon: r.icon || page(r.page).icon,
                                      trail: rowTrail(r, has), score: s })
        }
        results.forEach((r, i) => r.order = i)
        results.sort((a, b) => b.score - a.score || a.order - b.order)
        return results.slice(0, limit || 12)
    }

    // A row's value as words: an option's label, the labels a multi row
    // holds, or a slider's number with its unit ("40 words", but "40%").
    function valueLabel(spec, value) {
        if (spec.kind === "slider") {
            const unit = spec.unit || ""
            return Math.round(value) + (unit === "%" || unit === "" ? unit : " " + unit)
        }
        if (spec.kind === "multi") {
            return (spec.options || []).filter(o => (value || []).includes(o.id)).map(o => o.label).join(", ")
        }
        const o = (spec.options || []).find(o => o.id === value)
        return o ? o.label : ""
    }
    // The help of the option a choice row holds, such as what pressing the
    // shortcut does for shortcutBehavior.
    function valueHelp(spec, value) {
        const o = (spec.options || []).find(o => o.id === value)
        return o ? o.help || "" : ""
    }
}
