import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import Speecher.App
import "speech"

// Audio's fold: keeping the microphone open, waiting for it, and the audio
// taken around your words, with the strip the last two draw on.
Page {
    Section {
        SchemaRow { rowId: "captureMode" }
        SchemaRow { rowId: "readinessTimeoutMs" }
        Item {
            width: parent.width
            height: timeline.implicitHeight + Theme.space5 * 2
            Rectangle { x: Theme.rowInset; width: parent.width - 2 * Theme.rowInset; height: 1; color: Theme.rule }
            RecordingTimeline {
                id: timeline
                x: Theme.rowInset
                y: Theme.space5
                width: parent.width - Theme.rowInset * 2
                beforeMs: Settings.values.preRollMs
                afterMs: Settings.values.postRollMs
                skipSilence: !!Settings.values.vadEnabled
                beforeLabel: Schema.valueLabel(Schema.row("preRollMs"), beforeMs)
                afterLabel: Schema.valueLabel(Schema.row("postRollMs"), afterMs)
            }
        }
        SchemaRow { rowId: "preRollMs" }
        SchemaRow { rowId: "postRollMs" }
    }
}
