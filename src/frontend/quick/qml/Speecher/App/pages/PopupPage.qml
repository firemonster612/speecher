import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import Speecher.App
import Speecher.Popup

// What the popup shows while you dictate, under the real popup playing a
// demo dictation that follows the choices. Its sounds are on Audio.
Page {
    id: page
    title: Schema.page("popup").title
    subtitle: Schema.page("popup").subtitle

    // The speech service and refinement provider in use, whose text the
    // live rows show; each row says when its service sends none.
    readonly property string speech: ModelText.mainSpeech
    readonly property bool refines: ModelText.refinersInUse().length > 0

    // A small stage with the real popup on it, fed by a demo dictation that
    // loops, so each change below shows up straight away.
    Section {
        plain: true
        // As tall as the popup gets at the Live text length, with the same
        // room above it as below.
        Plate {
            id: stage
            implicitHeight: preview.tallestLive + 36
            height: implicitHeight
            Grow on implicitHeight {}
            clip: true

            DictationPopup {
                id: preview
                width: parent.width
                height: parent.height - 18
                source: demo
            }

            DictationState {
                id: demo
                elapsed: 4
                receipt: ({ title: "Sent to the app", detail: "", outcome: "inserted", page: "" })
            }
            // A made-up voice level: syllables come in bursts, with short
            // pauses between words and a longer breath now and then.
            property real voicePhase: 0
            Timer {
                interval: Theme.ms(45)
                repeat: true
                running: demo.state === "listening"
                onRunningChanged: if (!running) demo.level = 0
                onTriggered: {
                    const t = stage.voicePhase += 0.045
                    const word = Math.max(0, Math.sin(t * 2.3) + 0.35 * Math.sin(t * 0.7))
                    const syllable = 0.55 + 0.45 * Math.abs(Math.sin(t * 9.5))
                    const breath = Math.sin(t * 0.37) > 0.82 ? 0.15 : 1
                    const noise = 0.006 + Math.random() * 0.01
                    demo.level = Math.min(1, noise + 0.42 * word * syllable * breath * (0.75 + Math.random() * 0.5))
                }
            }

            readonly property var sentence: "Quick update on the launch, the onboarding flow is ready for review and I'd love feedback before Friday".split(" ")
            property int fed: 0
            Timer {
                interval: Theme.ms(260)
                repeat: true
                running: demo.state === "listening"
                onTriggered: {
                    if (stage.fed >= stage.sentence.length) { stop(); stage.finish(); return }
                    demo.words = stage.sentence.slice(0, ++stage.fed).join(" ")
                    if (stage.fed % 4 === 0) demo.elapsed += 1
                }
            }
            function finish() { loop.restart() }
            SequentialAnimation {
                id: loop
                ScriptAction { script: demo.state = "refining" }
                PauseAnimation { duration: Theme.ms(1600) }
                ScriptAction { script: demo.state = Settings.values.resultDuration === 0 ? "idle" : "delivered" }
                PauseAnimation { duration: Theme.ms(Settings.values.resultDuration) }
                ScriptAction { script: demo.state = "idle" }
                PauseAnimation { duration: Theme.ms(700) }
                ScriptAction { script: { stage.fed = 0; demo.words = ""; demo.elapsed = 0; demo.state = "listening" } }
            }
            Component.onCompleted: { demo.state = "listening" }
        }
    }

    Section {
        title: Schema.row("boringMode").section
        SchemaRow {
            id: voiceDisplay
            rowId: "boringMode"
            SegmentedControl {
                options: voiceDisplay.spec.options
                currentId: Settings.values.boringMode ? "bars" : "ridges"
                onActivated: id => Settings.set("boringMode", id === "bars")
            }
        }
        SchemaRow {
            rowId: "showLiveText"
            note: ModelText.streams(page.speech) ? spec.help : spec.afterStopHelp.arg(ModelText.service(page.speech).label)
        }
        SchemaRow { rowId: "previewWords" }
        SchemaRow {
            rowId: "showRefinementText"
            note: page.refines ? spec.help : spec.noRefinerHelp
        }
        SchemaRow { rowId: "resultDuration" }
        // While a recording runs, the popup shows its pill.
        SchemaRow { rowId: "recordingPill" }
    }
}
