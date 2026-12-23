pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Controls
import Speecher.Backend
import Speecher.App

// Models Speecher runs by itself, such as those that know who is speaking in
// a meeting, so they have no Use, only their downloads.
Section {
    id: section

    // As Models.speakerModels has them.
    required property var models
    // title, caption, and notes by model id.
    required property var t
    // The search result's id for a model's row.
    required property var rowFor

    title: t.title
    caption: t.caption
    Repeater {
        model: section.models.map(model => model.id)
        DownloadRow {
            id: row
            required property string modelData
            required property int index
            readonly property var entry: section.models.find(model => model.id === modelData)
            objectName: "helperModel_" + modelData
            first: index === 0
            file: modelData
            name: entry.name
            note: section.t.notes[modelData]
            sizeBytes: entry.sizeBytes
            downloaded: Models.downloaded.includes(modelData)
            problem: entry.problem
            onCancelled: Models.cancel(modelData)
            onDeleted: if (!Models.remove(modelData)) Toaster.show(ModelsCatalog.words.notDeleted(name), { tone: "warning" })
            SearchLanding { rowIds: [section.rowFor(row.modelData)]; target: row; onLanded: row.highlight() }
        }
    }
}
