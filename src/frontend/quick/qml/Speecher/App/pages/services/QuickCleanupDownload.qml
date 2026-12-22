import QtQuick
import Speecher.Controls
import Speecher.Backend
import Speecher.App

// Quick cleanup's download, in its panel on Models and in a Fix sheet.
Section {
    id: section

    readonly property var t: ModelsCatalog.quickCleanupText
    readonly property var download: Models.quickCleanup

    title: t.downloadTitle

    DownloadRow {
        objectName: "quickCleanupDownload"
        file: section.download.id
        name: section.t.model
        sizeBytes: section.download.sizeBytes
        downloaded: section.download.downloaded
        problem: section.download.problem
        deleteHelp: ModelChoice.quickCleanupDeleteHelp
        onCancelled: ModelChoice.cancelDownload("refinement", file)
        onDeleted: ModelChoice.deleteDownload("refinement", ModelText.group("quickcleanup").refinement, file)
    }
}
