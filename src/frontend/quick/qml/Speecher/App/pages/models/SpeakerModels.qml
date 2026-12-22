pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Controls
import Speecher.Backend
import Speecher.App

// The models that know who is speaking in a meeting. Meetings runs them by
// itself, so they have no Use, only their downloads.
Section {
    id: section

    readonly property var t: ModelsCatalog.speakerText

    objectName: "speakerModels"
    title: t.title
    caption: t.caption
    Repeater {
        model: Models.speakerModels.map(model => model.id)
        DownloadRow {
            id: row
            required property string modelData
            required property int index
            readonly property var entry: Models.speakerModels.find(model => model.id === modelData)
            objectName: "speakerModel_" + modelData
            first: index === 0
            file: modelData
            name: entry.name
            note: section.t.notes[modelData]
            sizeBytes: entry.sizeBytes
            downloaded: Models.downloaded.includes(modelData)
            problem: entry.problem
            onCancelled: Models.cancel(modelData)
            onDeleted: if (!Models.remove(modelData)) Toaster.show(ModelsCatalog.words.notDeleted(name), { tone: "warning" })
            SearchLanding { rowIds: [ModelsCatalog.speakerRow(row.modelData)]; target: row; onLanded: row.highlight() }
        }
    }
}
