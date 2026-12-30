import QtQuick
import QtQuick.Window
import QtQuick.Templates as T
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.App
import "../pages/speech"
import "../pages/text"

// The first-run assistant: the steps down the side, the current one on a
// panel beside them.
ClientWindow {
    id: window
    // Tall enough for the longest step, Refinement, to show whole, and
    // smaller on a screen without the room, as Main is.
    width: Math.min(960, Screen.desktopAvailableWidth)
    height: Math.min(764, Screen.desktopAvailableHeight)
    minimumWidth: 860
    minimumHeight: 600
    visible: true
    title: Setup.text.title

    // The step on show, from 0.
    property int step: 0

    readonly property var steps: choices.steps
    readonly property bool _last: step === steps.length - 1
    // The needed steps that don't pass, by title, which keep setup from
    // counting as done.
    readonly property var _missing: steps.filter(s => s.needed).map(s => s.title)
    readonly property var _steps: ({
        welcome: welcomeStep, transcription: transcriptionStep, microphone: microphoneStep,
        delivery: deliveryStep, refinement: refinementStep, shortcut: shortcutStep, ready: readyStep
    })

    // Speech to text's own sections: the language you speak, then the speech
    // services in order, each with its status and a Fix while it can't run.
    // It checks the sign-ins when it opens.
    Component {
        id: transcriptionStep
        StepPage {
            Component.onCompleted: {
                Models.checkComputer()
                Models.checkSignIns()
                if (ModelText.service("gemini-ai").signsIn) Accounts.recheck("gemini-ai")
            }
            SpokenLanguageSection {}
            ServiceOrderSection { role: "speech" }
        }
    }
    // The Audio page's test and input card. The test runs while the step is
    // on show, so speaking is all the step asks.
    Component {
        id: microphoneStep
        StepPage {
            MicCheck { id: check; Component.onCompleted: Audio.holdTest(check) }
            MicrophoneInput {}
        }
    }
    // Pasting's Steps section: the delivery steps, each with what it relies
    // on here and its fix.
    Component { id: deliveryStep; StepPage { DeliverySteps {} } }
    Component { id: welcomeStep; WelcomeStep {} }
    Component { id: refinementStep; RefinementStep {} }
    Component { id: shortcutStep; ShortcutStep {} }
    Component { id: readyStep; ReadyStep {} }

    // The draft of what the steps choose, and where each stands. Finishing
    // setup saves the draft.
    SetupChoices {
        id: choices
        objectName: "setupChoices"
        onGoTo: stepId => window.go(window.steps.findIndex(s => s.id === stepId))
    }

    function go(index) { step = Math.max(0, Math.min(steps.length - 1, index)) }
    // Finish saves the draft and closes, and says setup is done once every
    // needed step passes; until then it is later, which leaves setup to run
    // again. Closing any other way drops the draft.
    function finish() { choices.save(); if (choices.complete) Settings.completeSetup(); close() }
    onStepChanged: stack.show()

    // Steps ------------------------------------------------------------
    Item {
        id: sideColumn
        width: 248
        height: parent.height

        // In the title strip, which moves the window.
        Brand { id: brand; title: Setup.text.title }

        // The steps' nodes line up under the mark, or on macOS under the
        // close light.
        StepRail {
            x: Theme.titleBarInset
            y: brand.height + Theme.space5
            width: parent.width - x - Theme.space6
            steps: window.steps
            current: window.step
            onPicked: index => window.go(index)
        }

        Txt {
            x: Theme.sideInset
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 26
            width: parent.width - Theme.sideInset * 2
            text: Setup.text.runAgain
            variant: "small"
            tone: "tertiary"
            wrapMode: Text.WordWrap
        }
    }

    // The current step -------------------------------------------------
    Sheet {
        side: sideColumn

        T.StackView {
            id: stack
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.bottom: footer.top
            anchors.margins: 1
            clip: true

            function show() {
                const info = window.steps[window.step]
                const props = { info: info, choices: choices }
                const page = window._steps[info.id]
                if (depth === 0) push(page, props, T.StackView.Immediate)
                else replace(null, page, props, T.StackView.Immediate)
            }
            Component.onCompleted: show()
        }

        Item {
            id: footer
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: 68
            // In line with the step's content above.
            Rectangle { x: Theme.pageInset; width: parent.width - Theme.pageInset * 2; height: 1; color: Theme.rule }

            // Skip setup saves the draft and closes, leaving setup to open
            // again while a needed step is open, else finishing it. On the
            // last step, what still keeps setup from being done.
            Row {
                // A ghost button's words, not its edge, line up with the page.
                x: Theme.pageInset - (window._last ? 0 : 14)
                anchors.verticalCenter: parent.verticalCenter
                spacing: Theme.space4
                Button {
                    visible: !window._last
                    text: Setup.text.skip
                    variant: "ghost"
                    anchors.verticalCenter: parent.verticalCenter
                    onClicked: window.finish()
                }
                Txt {
                    text: Setup.text.stillMissing(window._missing)
                    tone: "secondary"
                    anchors.verticalCenter: parent.verticalCenter
                    visible: window._last && window._missing.length > 0
                }
            }
            Row {
                anchors.right: parent.right
                anchors.rightMargin: Theme.pageInset
                anchors.verticalCenter: parent.verticalCenter
                spacing: Theme.space2
                Button {
                    text: Setup.text.back
                    visible: window.step > 0
                    onClicked: window.go(window.step - 1)
                }
                Button {
                    text: window.step === 0 ? Setup.text.getStarted
                        : !window._last ? Setup.text.continue_
                        : choices.complete ? Setup.text.finish : Setup.text.finishForNow
                    variant: "primary"
                    onClicked: window._last ? window.finish() : window.go(window.step + 1)
                }
            }
        }
    }

    Shortcut { sequences: ["Alt+Right"]; onActivated: window.go(window.step + 1) }
    Shortcut { sequences: ["Alt+Left"]; onActivated: window.go(window.step - 1) }
}
