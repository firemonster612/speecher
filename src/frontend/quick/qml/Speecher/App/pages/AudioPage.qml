import QtQuick
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import Speecher.App
import "speech"

// The microphone: which one, a test that it hears you and whether Speecher
// may use it; the sounds around a dictation; and leaving silence out. Its
// timing, which few people change, is in a fold.
Page {
    title: Schema.page("audio").title
    subtitle: Schema.page("audio").subtitle

    MicrophoneInput {}

    Section {
        id: testSection
        plain: true
        MicCheck {}
        SearchLanding { rowIds: ["microphoneTest"]; target: testSection }
    }

    Section {
        SchemaRow { rowId: "playSounds" }
        SchemaRow { rowId: "whileDictating" }
    }

    Section {
        SchemaRow { rowId: "vadEnabled" }
        SchemaRow { rowId: "vadThresholdPercent" }
    }

    FoldRow { foldId: "microphoneTiming" }
}
