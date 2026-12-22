import QtQuick
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording

// A model Speecher runs by itself, with no job to choose it for: what it is,
// its size and Download, how far that is with Cancel, or once it is here,
// Delete download, which asks first.
Column {
    id: row

    // The download's id, in Models.downloads.
    required property string file
    required property string name
    required property real sizeBytes
    required property bool downloaded
    property string note
    // Why the last download failed.
    property string problem
    // Why it can't be deleted.
    property string deleteHelp
    property alias first: setting.first
    signal cancelled()
    signal deleted()

    readonly property var t: ModelsCatalog.words
    readonly property var progress: Models.downloads[file]
    readonly property bool downloading: progress !== undefined
    property bool confirmingDelete: false

    function highlight() { setting.highlight() }

    width: parent ? parent.width : 0

    SettingRow {
        id: setting
        title: row.name
        help: [row.note, row.downloaded ? row.deleteHelp || row.t.downloaded(row.sizeBytes)
                       : row.downloading ? row.t.downloading(row.progress)
                       : row.t.downloadSize(row.sizeBytes), row.downloaded || row.downloading ? "" : row.problem].filter(s => !!s).join(" ")
        Switcher {
            width: implicitWidth
            currentIndex: row.downloading ? 1 : row.downloaded ? 2 : 0
            Item {
                implicitWidth: get.width
                implicitHeight: get.height
                Button {
                    id: get
                    objectName: "downloadGet"
                    x: parent.width - width
                    text: row.t.download
                    iconName: "download"
                    size: "small"
                    onClicked: Models.download(row.file)
                }
            }
            Item {
                implicitWidth: progressRow.width
                implicitHeight: get.height
                DownloadProgress {
                    id: progressRow
                    x: parent.width - width
                    anchors.verticalCenter: parent.verticalCenter
                    value: row.progress || 0
                    onCancelled: row.cancelled()
                }
            }
            Item {
                implicitWidth: remove.width
                implicitHeight: remove.height
                Button {
                    id: remove
                    objectName: "downloadDelete"
                    x: parent.width - width
                    enabled: row.downloaded && !row.confirmingDelete && !row.deleteHelp
                    text: row.t.deleteDownload
                    iconName: "trash-2"
                    variant: "danger"
                    size: "small"
                    onClicked: row.confirmingDelete = true
                }
            }
        }
    }
    InlineConfirm {
        objectName: "downloadDeleteConfirm"
        open: row.confirmingDelete && row.downloaded
        text: ModelText.deleteQuestion(row.name)
        detail: ModelText.deleteBody
        confirmText: ModelText.deleteModel
        cancelText: Words.cancel
        onCancelled: row.confirmingDelete = false
        onConfirmed: {
            row.confirmingDelete = false
            row.deleted()
        }
    }
}
