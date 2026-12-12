pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Backend
import Speecher.Controls
import Speecher.Wording
import Speecher.App

// Streaming uses an existing Codex or CLI Proxy API account.
Card {
    SettingRow {
        id: row
        objectName: "codexStatus"
        readonly property var speech: ModelText.service("codex")
        title: ModelText.status(speech)
        help: speech.state === "ready" ? speech.models[0].note : speech.signIn
        Button {
            text: Words.checkAgain
            size: "small"
            busy: !!row.speech.signInChecking
            onClicked: Models.checkSignIns()
        }
    }
    SchemaRow { rowId: "codexSpeechAuthMode"; stacked: true }
    SchemaRow {
        id: account
        rowId: "openAiCliproxyAccount"
        stacked: true
        AccountSelect { rowId: account.rowId; type: "codex"; width: parent.width }
    }
}
