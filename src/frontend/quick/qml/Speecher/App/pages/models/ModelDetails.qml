pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.App

// A Local Model's facts, pros and cons and speed test, under its row.
Column {
    id: details

    required property var entry           // a Models.catalog entry
    readonly property bool downloaded: Models.downloaded.includes(entry.id)
    readonly property var factKeys: ["wordErrors", "speed", "languages", "licence", "file"]
    function fact(key) {
        switch (key) {
        case "wordErrors": return ModelText.wordErrors(entry)
        case "speed": return ModelText.speedLine(entry)
        case "languages": return ModelText.languageCount(entry.languages)
        case "licence": return entry.licence
        case "file": return entry.fileName
        }
        return ""
    }

    width: parent ? parent.width : 0
    spacing: Theme.space4
    topPadding: Theme.space3

    LanguageList { id: languageList }

    // Facts, three columns of label over value.
    Grid {
        id: facts
        width: parent.width
        columns: 3
        rowSpacing: Theme.space3
        columnSpacing: Theme.space4
        Repeater {
            model: details.factKeys
            Column {
                id: fact
                required property string modelData
                width: (facts.width - facts.columnSpacing * (facts.columns - 1)) / facts.columns
                spacing: 2
                Txt { text: ModelText.factLabels[fact.modelData]; variant: "small"; tone: "secondary" }
                LinkedText {
                    id: value
                    width: parent.width
                    plainText: details.fact(fact.modelData)
                    link: fact.modelData === "languages" ? ModelText.languageLink(details.entry.languages) : ""
                    onActivated: languageList.show(value, details.entry.languages)
                    variant: "small"
                    wrapMode: Text.WrapAnywhere
                }
            }
        }
    }

    // Pros and cons.
    Row {
        id: notes
        width: parent.width
        spacing: Theme.space4
        Repeater {
            model: [{ items: details.entry.pros, icon: "plus" }, { items: details.entry.cons, icon: "minus" }]
            Column {
                id: side
                required property var modelData
                width: (notes.width - notes.spacing) / 2
                spacing: Theme.space1
                Repeater {
                    model: side.modelData.items
                    Row {
                        id: note
                        required property string modelData
                        spacing: Theme.space2
                        Icon { id: mark; y: 1; name: side.modelData.icon; size: 13; color: Theme.textTertiary }
                        Txt { width: side.width - mark.width - note.spacing; text: note.modelData; variant: "small"; wrapMode: Text.WordWrap }
                    }
                }
            }
        }
    }

    // Why its last speed test failed; the row says why a download did.
    Reveal {
        open: details.downloaded && details.entry.problem.length > 0
        Notice { text: details.entry.problem; ruled: false }
    }
    Txt { width: parent.width; text: ModelText.compareNote; variant: "small"; tone: "tertiary"; wrapMode: Text.WordWrap }
    Button {
        objectName: "testSpeed"
        visible: details.downloaded
        size: "small"
        iconName: "gauge"
        text: ModelText.testSpeed
        busy: Models.speedTests.includes(details.entry.id)
        enabled: !busy
        onClicked: Models.testSpeed(details.entry.id)
    }
}
