import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import Speecher.App

// Quick cleanup's download, in its panel on Models and in a Fix sheet: its
// size and Download, how far it has come with Cancel, or once it is here,
// Delete download, which asks first.
Section {
    id: section

    readonly property var t: ModelsCatalog.quickCleanupText
    readonly property var download: Models.quickCleanup
    readonly property string service: ModelText.group("quickcleanup").refinement
    readonly property var progress: Models.downloads[download.id]
    readonly property bool downloading: progress !== undefined
    readonly property string deleteHelp: ModelChoice.quickCleanupDeleteHelp
    property bool confirmingDelete: false

    title: t.downloadTitle

    SettingRow {
        objectName: "quickCleanupDownload"
        title: section.t.model
        help: section.download.downloaded ? section.deleteHelp || section.t.downloaded(section.download.sizeBytes)
            : section.downloading ? section.t.downloading(section.progress)
            : [section.t.downloadSize(section.download.sizeBytes), section.download.problem].filter(s => !!s).join(" ")
        Switcher {
            width: implicitWidth
            currentIndex: section.downloading ? 1 : section.download.downloaded ? 2 : 0
            Item {
                implicitWidth: get.width
                implicitHeight: get.height
                Button {
                    id: get
                    objectName: "quickCleanupGet"
                    x: parent.width - width
                    text: ModelsCatalog.words.download
                    iconName: "download"
                    size: "small"
                    onClicked: Models.download(section.download.id)
                }
            }
            Item {
                implicitWidth: progressRow.width
                implicitHeight: get.height
                Row {
                    id: progressRow
                    x: parent.width - width
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: Theme.space2
                    ProgressBar {
                        width: 120
                        value: section.progress || 0
                        anchors.verticalCenter: parent.verticalCenter
                    }
                    IconButton {
                        objectName: "quickCleanupCancel"
                        size: 22
                        iconName: "x"
                        tooltip: ModelsCatalog.words.cancelDownload
                        anchors.verticalCenter: parent.verticalCenter
                        onClicked: ModelChoice.cancelDownload("refinement", section.download.id)
                    }
                }
            }
            Item {
                implicitWidth: remove.width
                implicitHeight: remove.height
                Button {
                    id: remove
                    objectName: "quickCleanupDelete"
                    x: parent.width - width
                    enabled: section.download.downloaded && !section.confirmingDelete && !section.deleteHelp
                    text: ModelsCatalog.words.deleteDownload
                    iconName: "trash-2"
                    variant: "danger"
                    size: "small"
                    onClicked: section.confirmingDelete = true
                }
            }
        }
    }
    InlineConfirm {
        objectName: "quickCleanupDeleteConfirm"
        open: section.confirmingDelete && section.download.downloaded
        text: ModelText.deleteQuestion(section.t.model)
        detail: ModelText.deleteBody
        confirmText: ModelText.deleteModel
        cancelText: Words.cancel
        onCancelled: section.confirmingDelete = false
        onConfirmed: {
            section.confirmingDelete = false
            ModelChoice.deleteDownload("refinement", section.service, section.download.id)
        }
    }
}
