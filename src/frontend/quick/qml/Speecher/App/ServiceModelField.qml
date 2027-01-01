pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Wording

// One service's model, chosen the same way wherever it is: in a Service
// Order, a Writing Profile and one run. A Local Model is picked from those
// downloaded; any other service's is typed, with the models it lists as
// suggestions (a server's or runner's once checked, ChatGPT's and Claude's),
// so a server that lists none still takes a name. inheritedText is what
// leaving it empty runs, "Same as <place> (<model>)", where a narrower
// place may leave it. chosen asks for a model, "" for the inherited one.
Loader {
    id: field

    property string role
    property string service
    property string value
    property string inheritedText
    signal chosen(string model)

    // Empty is the inherited model where there is one, else the service's own
    // where it lists one without an id.
    readonly property var choices: ModelText.modelChoices(role, service).filter(m => m.id || !inheritedText)
    readonly property string emptyRuns: inheritedText || choices.find(m => !m.id)?.label || ""

    sourceComponent: ModelText.modelSource(role, service) === "localModel" ? downloaded : typed

    Component {
        id: downloaded
        InheritSelect {
            placeholder: Words.choose
            emptyText: Schema.row("speechLocalModel").emptyHelp
            inheritedText: field.inheritedText
            choices: field.choices
            currentId: field.value
            onChosen: id => field.chosen(id)
        }
    }
    Component {
        id: typed
        SuggestField {
            suggestionsText: Words.suggestions
            text: field.value
            suggestions: field.choices
            placeholderText: field.emptyRuns || Words.modelId
            // Empty runs a model too, so at rest that reads as the value, as
            // an InheritSelect's does; editing, a hint.
            placeholderTextColor: activeFocus || !field.emptyRuns ? Theme.textTertiary : Theme.text
            onCommitted: v => { if (v.trim() !== field.value) field.chosen(v.trim()) }
        }
    }
}
