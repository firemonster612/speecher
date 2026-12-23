pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import Speecher.Popup

// The popup's styles as a grid of cards, each the real popup in that style
// playing the same made-up dictation over and over, so they show what the
// other popup settings make of them too. The arrow keys move the choice.
FocusScope {
    id: gallery

    // The styles that can draw here: a figure needs shaders.
    readonly property bool canShade: GraphicsInfo.api !== GraphicsInfo.Software
    readonly property var options: Schema.row("popupStyle").options.filter(o => canShade || !o.figure)
    // The first, the ridges, stands in for one that can't.
    readonly property int currentIndex: Math.max(0, options.findIndex(o => o.id === Settings.values.popupStyle))
    readonly property int columns: Math.max(1, Math.min(3, Math.floor((width + Theme.space3) / (180 + Theme.space3))))
    // How much smaller than life the popups are, so every card shows at once.
    readonly property real shrink: 0.72

    function _choose(i) { if (i >= 0 && i < options.length && options[i].id !== Settings.values.popupStyle) Settings.set("popupStyle", options[i].id) }

    implicitHeight: grid.implicitHeight
    activeFocusOnTab: true
    Accessible.role: Accessible.List
    Accessible.name: Schema.row("popupStyle").label
    Keys.onLeftPressed: { focusVisible.keyed(); _choose(currentIndex - 1) }
    Keys.onRightPressed: { focusVisible.keyed(); _choose(currentIndex + 1) }
    Keys.onUpPressed: { focusVisible.keyed(); _choose(currentIndex - columns) }
    Keys.onDownPressed: { focusVisible.keyed(); _choose(currentIndex + columns) }
    FocusVisible { id: focusVisible }

    DictationState {
        id: demo
        receipt: ({ title: "Sent to the app", detail: "", outcome: "inserted", page: "" })
    }
    // A made-up voice level: syllables come in bursts, with short pauses
    // between words and a longer breath now and then.
    property real _voicePhase: 0
    Timer {
        interval: Theme.ms(45)
        repeat: true
        running: demo.state === "listening"
        onRunningChanged: if (!running) demo.level = 0
        onTriggered: {
            const t = gallery._voicePhase += 0.045
            const word = Math.max(0, Math.sin(t * 2.3) + 0.35 * Math.sin(t * 0.7))
            const syllable = 0.55 + 0.45 * Math.abs(Math.sin(t * 9.5))
            const breath = Math.sin(t * 0.37) > 0.82 ? 0.15 : 1
            const noise = 0.006 + Math.random() * 0.01
            demo.level = Math.min(1, noise + 0.42 * word * syllable * breath * (0.75 + Math.random() * 0.5))
        }
    }
    readonly property var _sentence: "Quick update on the launch, the onboarding flow is ready for review and I'd love feedback before Friday".split(" ")
    property int _said: 0
    // As core sends them: the last words of the live text length.
    function _lastWords() { return _sentence.slice(Math.max(0, _said - Settings.values.previewWords), _said).join(" ") }
    Timer {
        interval: Theme.ms(260)
        repeat: true
        running: demo.state === "listening"
        onTriggered: {
            if (gallery._said >= gallery._sentence.length) { loop.restart(); return }
            ++gallery._said
            demo.words = Settings.values.showLiveText ? gallery._lastWords() : ""
            if (gallery._said % 4 === 0) demo.elapsed += 1
        }
    }
    SequentialAnimation {
        id: loop
        ScriptAction { script: { demo.refined = gallery._lastWords() + "."; demo.state = "refining" } }
        PauseAnimation { duration: Theme.ms(1600) }
        ScriptAction { script: demo.state = Settings.values.resultDuration === 0 ? "idle" : "delivered" }
        PauseAnimation { duration: Theme.ms(Settings.values.resultDuration) }
        ScriptAction { script: demo.state = "idle" }
        // Long enough for every ending.
        PauseAnimation { duration: Theme.ms(1300) }
        ScriptAction { script: gallery._listen() }
    }
    // Only while someone can see it: a closed window is hidden, not gone.
    readonly property bool _seen: visible && Window.visibility !== Window.Hidden && Window.visibility !== Window.Minimized
    on_SeenChanged: _play()
    Component.onCompleted: _play()
    function _play() {
        loop.stop()
        demo.state = "idle"
        if (_seen) _listen()
    }
    function _listen() { _said = 0; demo.words = ""; demo.refined = ""; demo.elapsed = 0; demo.state = "listening" }

    Grid {
        id: grid
        width: parent.width
        columns: gallery.columns
        spacing: Theme.space3
        readonly property real cardWidth: (width - spacing * (columns - 1)) / columns
        readonly property var cards: Array.from({ length: repeater.count }, (_, i) => repeater.itemAt(i)).filter(c => !!c)
        // Every card as tall as the tallest popup gets.
        readonly property real stageHeight: Math.max(...cards.map(c => c.tallest)) + Theme.space2 * 2

        Repeater {
            id: repeater
            model: gallery.options
            delegate: ChoiceCard {
                id: card
                required property var modelData
                required property int index
                readonly property real tallest: popup.tallestLive * gallery.shrink

                objectName: "popupStyle_" + modelData.id
                width: grid.cardWidth
                height: grid.stageHeight + name.height + padding * 2
                selected: index === gallery.currentIndex
                focused: focusVisible.shown && selected
                held: press.pressed
                Accessible.name: modelData.label
                onActivated: { focusVisible.pointed(); gallery.forceActiveFocus(); gallery._choose(index) }

                // The whole card, inside its border, which a figure's light
                // stops at.
                Item {
                    x: 1 - card.padding
                    y: 1 - card.padding
                    width: card.width - 2
                    height: card.height - 2
                    clip: true
                    DictationPopup {
                        id: popup
                        x: card.padding - 1
                        y: card.padding - 1 + (grid.stageHeight - card.tallest) / 2
                        width: (card.width - card.padding * 2) / gallery.shrink
                        height: tallestLive
                        scale: gallery.shrink
                        transformOrigin: Item.TopLeft
                        source: demo
                        chosenStyle: card.modelData.id
                        liveWidth: width
                    }
                }
                Txt {
                    id: name
                    anchors.bottom: parent.bottom
                    text: card.modelData.label
                    variant: "label"
                    strong: true
                }
                // The demo's own buttons do nothing, so the card takes every
                // press on it.
                MouseArea {
                    id: press
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: card.activated()
                }
            }
        }
    }
}
