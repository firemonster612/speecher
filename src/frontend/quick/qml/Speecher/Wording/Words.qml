pragma Singleton
import QtQuick

// The UI's shared wording: the words many places use, such as the labels and
// tooltips pages hand to shared controls, which have none of their own, the
// shell's words (the window, the sidebar and the search palette), and the
// helpers that word numbers and lists.
QtObject {
    // "1,284"
    function num(n, decimals) { return Number(n).toLocaleString(Qt.locale(), "f", decimals || 0) }
    // "1 term", "128 terms"
    function count(n, one, many) { return num(n) + " " + (n === 1 ? one : many) }
    // A length or a running time, to the second: "4:52", or "1:02:03" past
    // an hour.
    function clock(ms) {
        const s = Math.floor(ms / 1000)
        const mmss = Math.floor(s / 60) % 60 + ":" + String(s % 60).padStart(2, "0")
        return s < 3600 ? mmss : Math.floor(s / 3600) + ":" + mmss.padStart(5, "0")
    }
    // Who said a meeting's line, as people say it: a name, or one of the
    // sides nobody named.
    readonly property var sides: ({ me: "Me", them: "Them", room: "Everyone" })
    // Whoever said a word that could be any of several people.
    readonly property string someone: "Someone"
    // guess is who they sound like, not known for sure.
    function speaker(name, guess) { return guess && guess !== name ? guess + "?" : sides[name] || name }
    // "42%", from 0.42
    function percent(fraction) { return Math.round(fraction * 100) + "%" }
    // "Slack, Linear and Notion"
    function list(names) { return names.length < 2 ? names.join("") : names.slice(0, -1).join(", ") + " and " + names[names.length - 1] }
    // The first option of every control a narrower place may change
    // (InheritSelect): "Same as Email apps (Email)".
    function sameAs(place, value) { return "Same as " + place + " (" + value + ")" }

    readonly property string cancel: "Cancel"
    readonly property string save: "Save"
    readonly property string edit: "Edit"
    readonly property string delete_: "Delete"
    readonly property string remove: "Remove"
    readonly property string undo: "Undo"
    readonly property string moveUp: "Move up"
    readonly property string moveDown: "Move down"
    readonly property string copy: "Copy"
    readonly property string copied: "Copied"
    readonly property string show: "Show"
    readonly property string hide: "Hide"
    readonly property string clear: "Clear"
    readonly property string choose: "Choose…"
    readonly property string suggestions: "Suggestions"
    readonly property string checkAgain: "Check again"
    // A service that can't run, wherever it shows (an order, Run with,
    // Home's readiness): opens its Services card.
    readonly property string fix: "Fix"
    readonly property string use: "Use"
    // The language picker's search, and what it says when nothing matches.
    readonly property string searchLanguages: "Search languages"
    readonly property string noLanguage: "No language matches."
    readonly property string more: "More"
    readonly property string pause: "Pause"
    readonly property string resume: "Resume"
    // A shortcut field: unset, listening for keys, and its clear button.
    readonly property string notSet: "Not set"
    // Where the desktop gives Speecher no shortcut, and why.
    readonly property string noShortcutHere: "Your desktop has no global shortcut service for apps, so start a dictation with the speecher command."
    readonly property string pressShortcut: "Press a shortcut…"
    readonly property string clearShortcut: "Clear shortcut"
    // A secret field: what it shows once a key is saved, and why a save or
    // clear failed (Accounts.secretErrors).
    readonly property string savedSecret: "Saved"
    function secretError(error) {
        const what = error.action === "clear" ? "Not cleared" : "Not saved"
        return error.reason ? what + ": " + error.reason : what
    }
    // A sign-in's state, on Models and in setup.
    readonly property var signInStates: ({
        signedIn: "Signed in", expired: "Expired", missing: "Not signed in", unknown: "Sign-in unknown",
        disabled: "Disabled", unusable: "Unusable", checking: "Checking"
    })
    // A service's line in its panel on Models: what to do when the keyring didn't
    // answer or, signing in through ChatGPT or Claude Code (oauth),
    // a sign-in is missing or expired; else core's own words, else where
    // its last check found the sign-in (Accounts.services).
    function signInDetail(service, oauth) {
        if (service.id === "gemini-ai" && service.state === "unknown")
            return service.detail || "Could not check the Gemini sign-in."
        if (service.id === "anthropic" && oauth && service.detail) return service.detail
        if (service.state === "unknown") return keychainUnreadable(service)
        const fix = oauth && ({
            openai: { missing: "Sign in with ChatGPT or choose an API key for text cleanup.",
                      expired: "Your ChatGPT sign-in has expired. Continue with ChatGPT to sign in again." },
            anthropic: { missing: "Install Claude Code and use /login in the CLI.",
                         expired: "Claude Code's sign-in has expired. Sign in again, or use /login in the claude CLI." }
        }[service.id] || {})[service.state]
        if (fix) return fix
        if (service.detail) return service.detail
        if (service.server) return "Using CLI Proxy API at " + service.server
        if (service.id === "anthropic" && service.found === "signedIn")
            return "Signed in with Claude Code"
        if (service.id !== "cliproxy" || !service.directory) return ""
        const found = { signedIn: "CLI Proxy API accounts found in %1", expired: "Every CLI Proxy API account in %1 is expired",
                        missing: "No CLI Proxy API accounts found in %1" }[service.found]
        return found ? found.arg(service.directory) : ""
    }
    // The keyring didn't answer for the key a sign-in needs: which key and
    // how to get it answering here; a locked keyring is the usual cause. The
    // keyring's own reason (core's detail) goes behind Details.
    function keychainUnreadable(service) {
        const key = service.id === "cliproxy" ? "the CLI Proxy API server key" : "the OpenAI API key"
        const unlock = ({ osx: "Unlock your login keychain", windows: "Check Windows Credential Manager" })[Qt.platform.os]
                       || "Unlock your keyring (GNOME Keyring or KWallet)"
        return "Couldn't read " + key + " from the system keychain. " + unlock + ", then check again or choose another sign-in."
    }
    // The link to a failure's own words, under its plain sentence.
    readonly property string details: "Details"
    readonly property string disabledInCliproxy: "Disabled in CLI Proxy API"
    readonly property string checkAll: "Check all"
    readonly property string signInAgain: "Sign in again"
    readonly property string openModels: "Open Models"
    // When a record editor's changes save, said the same way in each: one
    // that saves each change at once, and a form that saves on its button.
    readonly property string savesAsYouGo: "Changes save as you make them."
    function savesOnPress(button) { return "Saves when you press " + button + "." }
    // What each service on Models is used for, by its id.
    readonly property var serviceUses: ({
        openai: "Speech to text and cleanup.",
        "gemini-ai": "Speech to text and cleanup.",
        anthropic: "Speech to text and cleanup."
    })

    readonly property var shell: ({
        appName: "Speecher",
        searchSettings: "Search settings",
        searchPlaceholder: "Search settings and pages",
        suggested: "Suggested",
        // Over Search History when no page or setting matches the words.
        noSettings: "No settings match",
        page: "Page",
        settings: "Settings",
        searchTip: "Try a setting's name, a service such as Claude, or a word like hotkey.",
        // The search result that looks for the words in History.
        searchHistory: query => "Search History for “" + query + "”",
        moveHint: "Move",
        openHint: "Open",
        closeHint: "Close",
        minimize: "Minimize",
        maximize: "Maximize",
        restore: "Restore",
        zoom: "Zoom",
        close: "Close",
        // Above a page a link opened, the way back.
        backTo: title => "Back to " + title,
        backToSetup: "Back to setup"
    })
    // The updater's states and actions, as About and the popup's
    // update offer both word them. restart and restarting are keyed by what
    // the restart waits for (Updates.restartBlocker).
    readonly property var updates: ({
        available: v => "Speecher " + v + " is available",
        stableReplacement: v => "Switch to Stable Release " + v,
        openReleasePage: "Open release page",
        downloading: v => "Downloading Speecher " + v,
        ready: "Restart to finish updating",
        restart: ({ "": "Restart now", dictation: "Restart after this dictation", recording: "Restart after this recording",
                    transcription: "Restart after this transcription",
                    unsavedTranscripts: "Restart once you save, export or dismiss your transcripts" }),
        restarting: ({ "": "Restarting…", dictation: "Restarting after this dictation…", recording: "Restarting after this recording…",
                       transcription: "Restarting after this transcription…",
                       unsavedTranscripts: "Restarting once you save, export or dismiss your transcripts…" }),
        later: "Later",
        checkFailed: "Update check failed",
        tryAgain: "Try again"
    })
    // The toast after deleting something a person made, which offers Undo.
    function deleted(name) { return "Deleted “" + name + "”" }
    function version(v) { return "Version " + v }
    // A version as the title strip shows it: its number and channel
    // ("Version 0.2.1 nightly"), the build and commit left to the tooltip.
    function shortVersion(v) { return version(versionNumber(v)) }
    // A version's number and channel: "0.2.1 nightly".
    function versionNumber(v) {
        const m = /^(\d+\.\d+\.\d+)(?:-([a-z]+))?/.exec(v)
        return m ? m[1] + (m[2] ? " " + m[2] : "") : v
    }
    function updateReady(v) { return "Restart to update to " + v }
    function noMatches(query) { return "Nothing matches “" + query + "”" }
    function results(n) { return count(n, "result", "results") }
}
