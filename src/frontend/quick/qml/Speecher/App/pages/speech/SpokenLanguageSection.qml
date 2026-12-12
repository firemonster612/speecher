pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import Speecher.App

// The language you speak, as Models and the setup step show it: the Spoken
// Language, why the first service can't hear it, and while Codex dictation is in the
// order, its second pass for accuracy, unless accuracyShown leaves that to
// the Codex dictation panel, as Models does.
Section {
    id: section
    property bool accuracyShown: true
    readonly property bool _codex: accuracyShown && ModelText.order("speech").includes("codex")

    // "Language and accuracy" only while the accuracy row shows.
    title: _codex ? Schema.row("spokenLanguage").section : Schema.row("spokenLanguage").sectionAlone
    SchemaRow { rowId: "spokenLanguage" }
    Reveal {
        id: languageProblem
        readonly property string text: Models.spokenLanguageProblem
        open: text.length > 0
        Notice { inset: Theme.rowInset; text: languageProblem.text }
    }
    Loader {
        width: parent.width
        active: section.accuracyShown
        sourceComponent: SchemaRow { rowId: "codexFinalRetranscribe"; shown: section._codex }
    }
}
