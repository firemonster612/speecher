pragma Singleton
import QtQuick
import Speecher.Backend
import Speecher.Wording

// Whether a settings row can be used now, by the condition its schema entry
// names in usableWhen: one rule its page and search both read. A row that
// can't be used shows off and greyed with its disabledHelp, and its saved
// value comes back when it can.
QtObject {
    // The conditions rows name, each true while this computer and the
    // settings allow it. Asked only for the row that names one, so a window
    // reads only the singletons its rows need.
    readonly property var _conditions: ({
        blur: () => Appearance.canBlur,
        accessibility: () => System.accessibility,
        automaticDownloads: () => Updates.automaticDownloads,
        // A refinement provider a dictation may use reads screenshots.
        screenshotReader: () => ModelText.refinersInUse().some(id => !!ModelText.provider(id).readsScreenshots)
    })

    // Whether the row that turns this one on is on (enabledWhen). A row about
    // what only the figures of the popup's styles do also needs a window that
    // can draw them; api is that window's GraphicsInfo.api.
    function turnedOn(spec, api) {
        return Schema.rowEnabled(spec, Settings.values) && !(spec.needsShaders && api === GraphicsInfo.Software)
    }

    function usable(spec) { return !spec.usableWhen || !!_conditions[spec.usableWhen]() }
}
