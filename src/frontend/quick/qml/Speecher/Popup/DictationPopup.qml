import QtQuick
import QtQuick.Effects
import QtQuick.Templates as T
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording

// The dictation popup: one pill that grows, shrinks and changes its content
// as a dictation moves from listening to delivered, with its state mark (the
// orb) in its left end and its round buttons in its right. Four of the popup
// styles have an animation of their own (VoiceFigure) instead: the pill then
// hangs under it, black, with the time and the buttons over the words. With
// the status pill setting off it has only the words, and the time and the
// buttons take their place while the pointer rests on the popup or the
// dictation is paused. It reads the dictation from source (the live one by
// default; the settings page passes a demo) and the popup rows from Settings,
// and words it itself (t). The live one carries the update and What's New
// offers over the capsule (OfferChips), and while a call is recording, the
// recording pill in the capsule's place when no dictation is up
// (RecordingPill), or a chip over it during one.
Item {
    id: popup

    property DictationState source: Dictation
    // The Popup style setting; the gallery passes each in turn. Without
    // shaders the figures can't draw, and the ridges stand in.
    property string chosenStyle: Settings.values.popupStyle || "ridges"
    readonly property string style: Schema.popupFigure(chosenStyle) && GraphicsInfo.api === GraphicsInfo.Software
                                    ? "ridges" : chosenStyle
    readonly property bool figured: Schema.popupFigure(style)
    // The most the live words may take, and so the capsule under them.
    property int liveWidth: 460
    readonly property string phase: source.state
    readonly property bool shown: phase !== "idle"
    // Faded out, so the window carrying it can go.
    readonly property bool empty: !shown && holder.opacity === 0 && figure.gone && recordingPill.empty
    // A call is recording, which the live popup shows unless the pill
    // setting is off. Not recording, which is this dictation's listening.
    readonly property bool callRecording: source === Dictation && Recording.state !== "off"
                                          && Settings.values.recordingPill !== false
    readonly property bool live: _isLive(phase)
    function _isLive(phase) { return ["starting", "listening", "paused", "transcribing", "refining", "delivering"].includes(phase) }
    readonly property bool recording: phase === "starting" || phase === "listening" || phase === "paused"
    // The refined words show from refining until the text is out.
    readonly property bool refinedPhase: phase === "refining" || phase === "delivering" && source.refined.length > 0
    readonly property string liveText: refinedPhase && popup.source.refined.length ? popup.source.refined : popup.source.words
    readonly property bool textOn: refinedPhase ? Settings.values.showRefinementText !== false
                                                : Settings.values.showLiveText !== false
    readonly property bool showText: live && textOn && liveText.length > 0
    // A sign-in renews before the dictation goes on; the bar says so in
    // place of the sound.
    readonly property bool renewing: recording && source.renewing
    // The voice shows while listening and paused: as the reflected range, or
    // in the Level bars style as level bars beside the record dot.
    readonly property bool voiceShown: (phase === "listening" || phase === "paused") && !renewing
    readonly property bool barred: style === "bars"
    readonly property bool rangeShown: !barred && voiceShown && !figureUp
    // The figure is up and follows the dictation, except under an edit being
    // followed up, whose bar shows the voice itself, and when Replace delivers
    // an edit, which the capsule has had since its review.
    readonly property bool figureUp: figured && live && !followingUp && (phase !== "delivering" || figureLed)
    // It was up for this dictation, so its ending says that the text is out,
    // until an error or a receipt with more to say takes the capsule back.
    property bool figureLed: false
    readonly property bool plainReceipt: receiptMark === "delivered" && !notice.detail && !noticeFix
    readonly property bool endsWithFigure: figureLed && (phase === "idle" && !figure.gone || phase === "delivered" && plainReceipt)
    // The pill under a figure keeps the time and the buttons, over the words.
    readonly property bool statusPill: Settings.values.showStatusPill !== false
    // Whether that pill shows them: without the setting, in place of the words.
    readonly property bool controlsShown: figureUp && (statusPill || reach.within || renewing || phase === "paused")
    readonly property bool wordsShown: showText && (statusPill || !controlsShown)
    // The pill is out, under the figure.
    readonly property bool pillOut: figureUp && (controlsShown || wordsShown)
    // Whether it was as the dictation ended. By phase: live may not have
    // followed it yet, here and in onPhaseChanged.
    property bool pillLeftOut: false
    onPillOutChanged: if (_isLive(phase)) pillLeftOut = pillOut
    // How far, 0 to 1. The Cut takes it back in only once it is narrow
    // enough for the cut.
    readonly property bool cutting: figured && style === "cut"
    property real pill: pillOut || cutting && endsWithFigure && pillLeftOut && holder.width > 130 ? 1 : 0
    // Over a message still up it doesn't ease: the capsule only changes.
    Behavior on pill {
        enabled: popup.pill > 0 || holder.opacity < 0.5
        Ease { duration: popup.pillOut ? Theme.slow : Theme.base; curve: popup.pillOut ? Theme.easeOut : Theme.easeIn }
    }
    readonly property int pillGap: 44
    // The pill at its tallest, whose room the figure stands over, so it holds
    // still while lines come in. A demo that never shows it needs none.
    readonly property int pillMost: {
        const lines = Settings.values.showLiveText !== false || Settings.values.showRefinementText !== false ? words.maxLines : 0
        if (statusPill) return lines ? underBar(lines * words.lineHeight) : barHeight
        return lines ? Math.max(barHeight, lines * words.lineHeight + 18) : source === Dictation ? barHeight : 0
    }
    // The pill's height with the time and the buttons over words this tall.
    function underBar(wordsHeight) { return barHeight + wordsHeight + 10 }
    readonly property real figureMiddle: height - pillGap - pillMost
    // The pill's width with the time and the buttons, or what it is doing.
    readonly property int controlsWidth: recording && !renewing ? 136 : 220
    // What takes the pointer around the figure and its pill, as wide as the
    // widest of the figure, the words and the buttons, whichever show, and,
    // where the words and the buttons swap, as tall as the pill gets, so it
    // holds still while they do.
    readonly property rect figureReach: {
        const wide = Math.max(figure.reach.width, controlsWidth, showText ? wordsWidth : 0), top = figureMiddle - figure.reach.height
        return Qt.rect((width - wide) / 2, top, wide, figure.reach.height + pillGap + (statusPill ? target.height : pillMost))
    }
    readonly property real wordsWidth: Math.min(liveWidth, Math.max(refinedPhase ? spokenWidth : 0, words.naturalWidth + 32))
    // The refined words come in from the first again: the pill stays as wide
    // as the spoken ones left it.
    property real spokenWidth: 0
    // All that the figure draws on, for Windows, whose mask clips drawing.
    readonly property rect figureArea: figure.gone ? Qt.rect(0, 0, 0, 0) : Qt.rect(figure.x, figure.y, figure.width, figure.height)
    // The last working phase, so its label holds while the bar fades out
    // and while the text is delivered.
    property string workPhase: "transcribing"
    // The last of delivered and error, so its words hold while it fades out.
    property string noticePhase: "delivered"
    // A new review opens folded; one followed up keeps its view.
    property bool wholeEdit: false
    // Where the words and the buttons lie follows the dictation only while it
    // goes on, so they fade out from where they were. By phase, as pillLeftOut.
    function _layLive() {
        if (!_isLive(phase)) return
        liveLayer.hung = holder.hangs
        liveLayer.barWidth = controlsWidth
    }
    onControlsWidthChanged: _layLive()
    onPhaseChanged: {
        _layLive()
        if (phase === "transcribing" || phase === "refining") workPhase = phase
        if (phase === "delivered" || phase === "error") noticePhase = phase
        if (phase === "idle") wholeEdit = false
        if (phase === "transcribing") spokenWidth = wordsWidth
        if (phase === "error" || phase === "delivered" && !plainReceipt) figureLed = false
        else if (phase !== "idle" && phase !== "delivered" && phase !== "delivering") _leadWithFigure()
        if (phase === "starting") pillLeftOut = pillOut
        // An error may show under a pointer that is already resting there.
        if (phase === "error") source.errorHoldRequested(hover.hovered)
        // Each dictation starts as a new popup, even while the last one's is up.
        if (phase === "starting") offers.newPopup()
    }
    function _leadWithFigure() { figureLed = figured && _isLive(phase) && selectionEdit.following !== true }
    // The style changed while a dictation goes on.
    onFiguredChanged: if (!figured || phase !== "delivering") _leadWithFigure()
    readonly property var selectionEdit: source.review
    readonly property bool canFold: (selectionEdit.folded || []).length > 0
    // A follow-up is dictated under the edit it asks more of, which stays up
    // dimmed and without its buttons.
    readonly property bool followingUp: live && selectionEdit.following === true
    readonly property bool reviewShown: phase === "review" || followingUp
    readonly property real followUpDim: 0.5
    // The receipt's mark: what happened to the text, when it is not plainly
    // delivered.
    readonly property string receiptMark: noticePhase === "error" ? noticeSaved ? "saved" : "error"
        : ["copied", "fallback", "cancelled"].includes(source.receipt.outcome) ? source.receipt.outcome : "delivered"
    readonly property var notice: noticePhase === "error" ? source.error : source.receipt
    // A saved dictation's Try again and a cancel's Undo, or the settings page
    // that fixes it.
    readonly property string noticeAction: notice.action || ""
    readonly property bool noticeFix: (notice.page || "").length > 0 || noticeAction.length > 0
    readonly property bool noticeSaved: noticePhase === "error" && notice.saved === true

    readonly property var t: ({
        transcribing: "Transcribing…",
        refining: "Refining…",
        reviewTitle: "Edit to your selection",
        youSaid: said => "You said " + said,
        askForMore: "Ask for more changes",
        replace: "Replace",
        wholeEdit: "Show whole edit",
        changesOnly: "Show changes only",
        renewing: "Renewing sign-in…",
        notHearing: "Not hearing you. Check that your microphone isn't muted.",
        dismiss: "Dismiss",
        tryAgain: "Try again",
        later: "Later",
        undo: "Undo",
        open: pageId => "Open " + Schema.page(pageId).title
    })

    // The capsule's size for the current phase. Width and height animate to
    // it, so the shape morphs between phases.
    readonly property size target: {
        // On its way back in under a figure.
        if (endsWithFigure) return Qt.size(84, 40)
        if (phase === "review") return Qt.size(widest, review.y * 2 + review.implicitHeight)
        if (followingUp) return Qt.size(widest, review.y + review.implicitHeight + liveHeight)
        if (phase === "delivered" || phase === "error") return Qt.size(Math.min(widest, Math.max(160, receipt.x + receipt.implicitWidth + receiptEnd)),
                                                                      Math.max(barHeight, receipt.implicitHeight + 20))
        if (controlsShown) return Qt.size(Math.max(controlsWidth, wordsShown ? wordsWidth : 0),
                                          wordsShown ? underBar(words.implicitHeight) : barHeight)
        if (figureUp) return Qt.size(wordsShown ? Math.max(72, wordsWidth) : 84, wordsShown ? words.implicitHeight + 18 : 40)
        return Qt.size(showText ? liveWidth : Math.min(liveWidth, recording ? 280 : 220), liveHeight)
    }
    // The live bar, and the words above it when they show.
    readonly property real liveHeight: showText ? barHeight + wordsTop + words.implicitHeight - 4 : barHeight
    // The tallest it gets while words come in: every line of live text
    // shown, for a stage that holds it.
    readonly property real tallestLive: figured ? figure.middle - 16 + pillGap + pillMost
                                                : barHeight + wordsTop + words.maxLines * words.lineHeight - 4
    readonly property int barHeight: 44
    // Over the words in the capsule; a figure's pill lays them out its own way.
    readonly property int wordsTop: 12

    // The orb sits in the pill's round left end, and words and sound start
    // after it.
    readonly property int orbX: 10
    readonly property int orbSize: 24
    readonly property int contentX: orbX + orbSize + 10
    // The room after the receipt's words, or after its buttons: about the
    // gap above and below a small button, so it sits inside the pill's
    // round end rather than against it.
    readonly property int receiptEnd: receiptButtons.visible ? 14 : 18
    // A long edit or message scrolls past this height rather than growing
    // the capsule.
    readonly property int textMax: 180
    // The capsule's width in review, the widest phase: 500, or wider when
    // the review's buttons, with their keys, need it to stay on one row.
    // From the buttons, which keep their size while hidden, unlike the row.
    // The live Dictation names their keys before a review comes, so this is
    // settled before its window shows.
    readonly property int widest: Math.max(500, Math.ceil(contentX + 16 + replaceButton.implicitWidth + askButton.implicitWidth
                                                          + cancelButton.implicitWidth + reviewActions.spacing * 2))
    // The most the capsule ever grows to: the review with its edit at the
    // scroll limit, with its buttons or, during a follow-up, with the live
    // bar and the most lines of words under it. A window this size resizes
    // only when the keys, the style or the live text settings do. It adds up the review's fixed parts rather than
    // subtracting the edit from the column, which lags the edit by a frame
    // while it lays out.
    readonly property size largest: Qt.size(widest, Math.max(reviewHeading.height + review.spacing + textMax
        + Math.max(review.spacing + reviewActions.height + review.y * 2,
                   review.y + barHeight + wordsTop + words.maxLines * words.lineHeight - 4),
        figured ? figure.middle + pillGap + pillMost + offerRoom : 0))

    // Where the capsule is drawn, in the popup's coordinates, frame by frame
    // as it grows and shrinks between phases and with the scale (about its
    // bottom centre) and lift it arrives and leaves with.
    // While the pill shows in its place, the pill.
    readonly property rect capsule: recordingPill.shown && !shown
        ? Qt.rect(recordingPill.x, recordingPill.y, recordingPill.width, recordingPill.height)
        : Qt.rect(holder.x + holder.width * (1 - holder.scale) / 2,
                  slot.y + holder.y + holder.height * (1 - holder.scale) + lift.y,
                  holder.width * holder.scale, holder.height * holder.scale)
    // Room over the capsule for both offers (OfferChips), the update's and
    // What's New's.
    readonly property int offerGap: 10
    readonly property int offerRoom: offers.fullHeight + offerGap
    // What takes the pointer: the capsule, or the figure and its pill, and
    // while an offer shows, the room for them all over it.
    readonly property rect touchable: {
        const ending = endsWithFigure && !recordingPill.shown
        const solid = figureUp ? figureReach : capsule
        if (offers.offering) {
            const foot = offers.y + offers.height
            const top = foot - offers.fullHeight
            return Qt.rect((width - widest) / 2, top, widest, (ending ? foot : solid.y + solid.height) - top)
        }
        // Nothing does while a figure's ending plays: a pixel past the
        // window, since an empty region would mean all of it.
        return ending ? Qt.rect(-64, -64, 1, 1) : solid
    }
    // The capsule's shadow, which reaches past it.
    readonly property alias shadow: shadow

    // As big as the capsule, or as it is while it grows or shrinks to the
    // target, so a scene that sizes to the popup never cuts it off.
    implicitWidth: Math.max(holder.width, target.width)
    implicitHeight: Math.max(holder.height, target.height)

    // Only the live dictation's popup carries them, not a page's demo, and
    // not over a review (a follow-up's too), the tallest phase.
    OfferChips {
        id: offers
        width: popup.widest
        anchors.horizontalCenter: parent.horizontalCenter
        y: (popup.figureLed ? figure.y + 16 : popup.capsule.y) - popup.offerGap - height
        active: popup.source === Dictation && popup.shown && !popup.reviewShown
        callRecording: popup.callRecording
        // A receipt or an error says it itself.
        notice: popup.phase === "listening" && popup.source.notHearing ? popup.t.notHearing
              : popup.live ? popup.source.notice : ""
    }

    RecordingPill {
        id: recordingPill
        objectName: "recordingPill"
        allowed: popup.source === Dictation && !popup.shown
        width: implicitWidth
        height: implicitHeight
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: (popup.barHeight - barHeight) / 2
    }

    VoiceFigure {
        id: figure
        objectName: "figure"
        anchors.horizontalCenter: parent.horizontalCenter
        y: popup.figureMiddle - middle
        style: popup.figured ? popup.style : ""
        shown: popup.figureUp
        working: !popup.recording
        level: popup.phase === "listening" ? popup.source.level : 0
        pill: popup.pill
        movement: Theme.movement
        FrameAnimation {
            running: figure.visible && !figure.gone
            onTriggered: figure.advance(frameTime)
        }
    }
    // The pointer on the figure or its pill. On the popup itself: an item
    // beside the buttons would lose the pointer to them. A demo has no
    // buttons to show.
    HoverHandler {
        id: reach
        enabled: popup.figureUp && popup.source === Dictation
        readonly property bool within: {
            const at = point.position, area = popup.figureReach
            return hovered && at.x >= area.x && at.x < area.x + area.width && at.y >= area.y && at.y < area.y + area.height
        }
    }

    // The Cut's pill comes out of the cut, so it shows only below it, with
    // room under it for its shadow.
    Item {
        id: slot
        y: popup.cutting && holder.hangs ? popup.figureMiddle : 0
        width: parent.width
        readonly property int under: clip ? shadow.blur + shadow.offset.y : 0
        height: parent.height - y + under
        clip: y > 0
        Item {
            id: holder
            objectName: "capsule"
            width: popup.target.width
            height: popup.target.height
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            // In a figure's style its top holds still while it is no taller
            // than the pill gets, and lines are added below.
            anchors.bottomMargin: slot.under + (popup.figured ? Math.max(0, popup.pillMost - height) : 0)
            Behavior on width { Ease { duration: Theme.page; curve: Theme.springy } }
            Behavior on height { Ease { duration: Theme.page; curve: Theme.springy } }

            // Arrives from below with a small overshoot, leaves quickly.
            // Under a figure it comes and goes with pill instead, The Cut's
            // out of the cut and back in, whole.
            readonly property bool hangs: popup.figureUp || popup.endsWithFigure
            onHangsChanged: popup._layLive()
            readonly property bool slides: popup.cutting && Theme.movement > 0
            readonly property real hangOpacity: Math.min(1, popup.pill * (slides ? 8 : 1))
            readonly property real hangScale: slides ? 1 : Theme.motionScale(0.85 + 0.15 * popup.pill)
            readonly property real hangLift: (popup.pill - 1) * (slides ? popup.pillGap + height + 2 : 9) * Theme.movement
            // pill eases it while it hangs. Before the pill is out, a message
            // still up fades as the figure takes over from it.
            readonly property bool eases: !hangs || popup.pill === 0
            // The eases come before what they ease: as a figure gives way to
            // the capsule they are back on by the time it changes. And each
            // reads the phase itself: a property made of it, as shown is,
            // follows a moment after hangs, and the capsule would blink.
            Behavior on opacity { enabled: holder.eases; Ease { duration: Theme.base } }
            Behavior on scale { enabled: holder.eases; Ease { duration: popup.shown ? Theme.page : Theme.base; curve: popup.shown ? Theme.springy : Theme.easeIn } }
            opacity: hangs ? hangOpacity : popup.phase !== "idle" ? 1 : 0
            scale: hangs ? hangScale : popup.phase !== "idle" ? 1 : Theme.motionScale(0.86)
            transform: Translate {
                id: lift
                Behavior on y {
                    enabled: holder.eases
                    Ease { duration: popup.shown ? Theme.page : Theme.base; curve: popup.shown ? Theme.springy : Theme.easeIn }
                }
                y: holder.hangs ? holder.hangLift : popup.phase !== "idle" ? 0 : 18 * Theme.movement
            }
            transformOrigin: Item.Bottom

            // An error's countdown waits while the pointer rests on it.
            HoverHandler {
                id: hover
                onHoveredChanged: popup.source.errorHoldRequested(hovered)
            }

            RectangularShadow {
                id: shadow
                anchors.fill: shell
                radius: shell.radius
                blur: 24
                spread: -4
                offset.y: 8
                color: Theme.shadow
            }
            // A pill while it is one bar; taller, it keeps the bar's round
            // corners, so it stays one shape as it grows.
            Rectangle {
                id: shell
                anchors.fill: parent
                radius: popup.barHeight / 2
                readonly property bool black: holder.hangs
                color: black ? Theme.pill : Theme.sheet
                border.width: 1
                border.color: black ? Theme.soft(Theme.pillText, 0.11) : Theme.borderStrong
                Behavior on color { EaseColor {} }
                clip: true

                // Live: words above, the control bar below ----------------------
                Item {
                    id: liveLayer
                    // Laid out for a figure's pill, and that pill's bar (_layLive).
                    property bool hung: false
                    property real barWidth: popup.controlsWidth
                    width: parent.width
                    // Under the edit during a follow-up.
                    height: popup.followingUp ? popup.liveHeight : parent.height
                    anchors.bottom: parent.bottom
                    opacity: popup.live ? 1 : 0
                    visible: opacity > 0
                    Behavior on opacity { Ease { duration: popup.live ? Theme.base : Theme.fast } }

                    LiveWords {
                        id: words
                        // Under a figure, as wide as the pill is to be, so they
                        // don't wrap while it gets there.
                        x: liveLayer.hung ? (parent.width - width) / 2 : popup.contentX
                        y: !liveLayer.hung ? popup.wordsTop : popup.statusPill ? popup.barHeight : 9
                        width: liveLayer.hung ? popup.wordsWidth - 28 : parent.width - popup.contentX - 18
                        ink: holder.hangs ? Theme.pillText : Theme.text
                        text: popup.liveText
                        maxWords: Settings.values.previewWords || 12
                        shimmer: popup.phase === "refining" && popup.source.refined.length === 0
                        opacity: popup.wordsShown ? 1 : 0
                        Behavior on opacity { Ease {} }
                    }

                    Item {
                        id: bar
                        // Under a figure it holds still over the words,
                        // however wide and tall they make the pill.
                        property real ownWidth: liveLayer.barWidth
                        Behavior on ownWidth { Ease { duration: Theme.page; curve: Theme.springy } }
                        width: liveLayer.hung ? Math.min(parent.width, ownWidth) : parent.width
                        height: popup.barHeight
                        anchors.horizontalCenter: parent.horizontalCenter
                        y: liveLayer.hung ? 0 : parent.height - height
                        opacity: popup.controlsShown || !liveLayer.hung ? 1 : 0
                        visible: opacity > 0
                        Behavior on opacity { Ease { duration: Theme.fast } }

                        // The range takes the orb's place, so the orb shows nothing then.
                        VoiceOrb {
                            id: orb
                            objectName: "orb"
                            x: popup.orbX
                            size: popup.orbSize
                            anchors.verticalCenter: parent.verticalCenter
                            phase: popup.rangeShown || holder.hangs ? "" : popup.phase === "delivering" ? popup.workPhase : popup.phase
                            level: popup.source.level
                        }

                        Waveform {
                            id: levelBars
                            objectName: "levelBars"
                            x: popup.contentX
                            width: clock.x - x - 10
                            anchors.verticalCenter: parent.verticalCenter
                            height: 22
                            // From the width once the capsule has settled, so
                            // the bars aren't rebuilt each frame as it grows,
                            // and clipped while it gets there. Delayed, since
                            // this width and the capsule's change together.
                            Binding on bars {
                                value: Math.max(8, Math.floor((levelBars.width + popup.target.width - bar.width) / 5.5))
                                delayed: true
                            }
                            clip: true
                            level: popup.source.level
                            active: popup.barred && popup.phase === "listening"
                            opacity: popup.barred && popup.voiceShown ? 1 : 0
                            visible: opacity > 0
                            Behavior on opacity { Ease {} }
                        }

                        // From the orb's place to the clock, the bar's full
                        // height: the range folds about the bar's centre line,
                        // and its outer lines reach past its 28 px band. Its
                        // light takes the accent's hue: white-hot on a dark
                        // sheet, ink on a light one.
                        ReflectedRange {
                            id: range
                            objectName: "range"
                            readonly property real hue: Theme.accent.hslHue
                            x: 14
                            width: clock.x - 10 - x
                            height: parent.height
                            level: popup.source.level
                            listening: popup.phase === "listening"
                            movement: Theme.movement
                            dark: Theme.dark
                            color: Theme.dark ? Qt.hsla(hue, 1, 0.97, 1) : Qt.hsla(hue, 0.7, 0.36, 1)
                            farColor: Theme.dark ? Qt.hsla(hue, 0.67, 0.54, 1) : Qt.hsla(hue, 0.6, 0.66, 1)
                            glowColor: Theme.dark ? Qt.hsla(hue, 0.85, 0.66, 1) : Qt.hsla(hue, 0.7, 0.8, 1)
                            pausedColor: Theme.textTertiary
                            opacity: popup.rangeShown ? 1 : 0
                            visible: opacity > 0
                            Behavior on opacity { Ease { duration: Theme.fast } }
                            FrameAnimation {
                                running: range.visible && range.moving
                                onTriggered: range.advance(frameTime)
                            }
                        }

                        MorphText {
                            x: liveLayer.hung ? 18 : popup.contentX
                            color: holder.hangs ? Theme.pillText : Theme.text
                            anchors.verticalCenter: parent.verticalCenter
                            // While recording only a renewal shows here, and holds
                            // as it fades out.
                            text: popup.recording ? popup.t.renewing : popup.workPhase === "refining" ? popup.t.refining : popup.t.transcribing
                            variant: "label"
                            strong: true
                            opacity: popup.renewing || popup.phase === "transcribing" || popup.phase === "refining" || popup.phase === "delivering" ? 1 : 0
                            Behavior on opacity { Ease {} }
                        }

                        MorphText {
                            id: clock
                            anchors.right: buttons.left
                            anchors.rightMargin: 10
                            anchors.verticalCenter: parent.verticalCenter
                            text: Math.floor(popup.source.elapsed / 60) + ":" + String(popup.source.elapsed % 60).padStart(2, "0")
                            variant: "mono"
                            color: holder.hangs ? Theme.pillText : Theme.tone(popup.phase === "paused" ? "warning" : "secondary")
                            opacity: popup.phase === "listening" || popup.phase === "paused" ? 1 : 0
                            Behavior on opacity { Ease {} }
                        }

                        // Each button's centre on the round right end's.
                        Row {
                            id: buttons
                            anchors.right: parent.right
                            anchors.rightMargin: (popup.barHeight - 28) / 2
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: 6
                            Reveal {
                                sideways: true
                                open: popup.phase === "listening" || popup.phase === "paused"
                                anchors.verticalCenter: parent.verticalCenter
                                CircleButton {
                                    size: 28
                                    onPill: holder.hangs
                                    iconName: popup.phase === "paused" ? "play" : "pause"
                                    tooltip: popup.phase === "paused" ? Words.resume : Words.pause
                                    onClicked: popup.source.pauseRequested()
                                }
                            }
                            // Delivering is past cancelling.
                            Reveal {
                                sideways: true
                                open: popup.phase !== "delivering"
                                anchors.verticalCenter: parent.verticalCenter
                                CircleButton {
                                    size: 28
                                    onPill: holder.hangs
                                    iconName: "x"
                                    tooltip: Words.cancel
                                    onClicked: popup.source.cancelRequested()
                                }
                            }
                        }
                    }
                }

                // Delivered or failed: one line of outcome ----------------------
                Row {
                    id: receipt
                    x: popup.orbX
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: popup.contentX - popup.orbX - popup.orbSize
                    opacity: (popup.phase === "delivered" || popup.phase === "error") && !popup.endsWithFigure ? 1 : 0
                    visible: opacity > 0
                    Behavior on opacity { Ease { duration: Theme.slow } }

                    VoiceOrb { id: receiptOrb; phase: popup.receiptMark; size: popup.orbSize; anchors.verticalCenter: parent.verticalCenter }
                    Flickable {
                        id: receiptScroll
                        objectName: "noticeScroll"
                        // The words take what the widest capsule has left once the
                        // orb, the buttons and the spacing are in, and wrap past
                        // it, so a long error never pushes its buttons out. The
                        // capsule grows taller for them up to textMax, and they
                        // scroll past it.
                        readonly property real room: popup.widest - receipt.x - popup.receiptEnd - receiptOrb.width - receipt.spacing
                                                     - (receiptButtons.visible ? receiptButtons.implicitWidth + receipt.spacing : 0)
                        width: Math.min(Math.max(receiptTitle.implicitWidth, receiptDetail.implicitWidth), room)
                        height: Math.min(receiptText.implicitHeight, popup.textMax)
                        contentHeight: receiptText.implicitHeight
                        interactive: contentHeight > height
                        boundsBehavior: Flickable.StopAtBounds
                        // A mouse drags nothing on a desktop; touch still does.
                        acceptedButtons: Qt.NoButton
                        WheelScroll {}
                        clip: true
                        T.ScrollBar.vertical: ScrollBar {}
                        anchors.verticalCenter: parent.verticalCenter
                        // A new notice starts at its first line.
                        Connections {
                            target: popup
                            function onNoticeChanged() { receiptScroll.cancelFlick(); receiptScroll.contentY = 0 }
                        }
                        Column {
                            id: receiptText
                            width: parent.width
                            spacing: 2
                            Txt {
                                id: receiptTitle
                                width: parent.width
                                text: popup.notice.title || ""
                                variant: "label"
                                strong: true
                                wrapMode: Text.Wrap
                            }
                            Txt {
                                id: receiptDetail
                                width: parent.width
                                text: popup.notice.detail || ""
                                // No room kept for a detail there isn't.
                                visible: text.length > 0
                                variant: "small"
                                tone: "secondary"
                                wrapMode: Text.Wrap
                            }
                        }
                    }
                    Row {
                        id: receiptButtons
                        visible: popup.noticeFix || popup.noticePhase === "error"
                        spacing: 8
                        anchors.verticalCenter: parent.verticalCenter
                        Button {
                            id: receiptAction
                            visible: popup.noticeFix
                            text: !visible ? "" : popup.noticeAction ? popup.t[popup.noticeAction] : popup.t.open(popup.notice.page)
                            size: "small"
                            variant: popup.noticeAction === "undo" ? "secondary" : "primary"
                            onClicked: popup.source.errorActionRequested()
                        }
                        Button {
                            id: receiptDismiss
                            visible: popup.noticePhase === "error"
                            text: popup.noticeSaved ? popup.t.later : popup.t.dismiss
                            size: "small"
                            onClicked: popup.source.cancelRequested()
                        }
                    }
                }

                // An error's countdown to dismissing itself, draining under it
                // and waiting while the pointer rests on the capsule.
                Rectangle {
                    id: countdown
                    property real remaining: 1
                    x: popup.contentX
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: 4
                    width: (parent.width - x - popup.barHeight / 2) * remaining
                    height: 2
                    radius: height / 2
                    color: popup.noticeSaved ? Theme.textTertiary : Theme.soft(Theme.negative, 0.55)
                    opacity: popup.phase === "error" && popup.source.error.dismissMs > 0 ? 1 : 0
                    visible: opacity > 0
                    Behavior on opacity { Ease { duration: Theme.slow } }
                    // Core's real dismiss time, so not a Theme duration.
                    Ease on remaining {
                        id: drain
                        from: 1
                        to: 0
                        duration: popup.source.error.dismissMs || 0
                        curve: Theme.steady
                        running: popup.phase === "error"
                        paused: running && hover.hovered
                    }
                    // Another error over this one counts down from the start, as
                    // Dictation's own countdown does.
                    Connections {
                        target: popup.source
                        function onErrorChanged() { if (popup.phase === "error") drain.restart() }
                    }
                }

                // Review: the edit to a selection, waiting for Replace -----------
                VoiceOrb {
                    x: popup.orbX
                    y: review.y - 2
                    size: popup.orbSize
                    phase: "review"
                    opacity: popup.reviewShown ? popup.followingUp ? popup.followUpDim : 1 : 0
                    visible: opacity > 0
                    Behavior on opacity { Ease { duration: Theme.slow } }
                }
                Column {
                    id: review
                    x: popup.contentX
                    y: 12
                    width: parent.width - x - 16
                    spacing: 10
                    opacity: popup.reviewShown ? popup.followingUp ? popup.followUpDim : 1 : 0
                    visible: opacity > 0
                    enabled: !popup.followingUp
                    Behavior on opacity { Ease { duration: Theme.slow } }

                    Item {
                        id: reviewHeading
                        width: parent.width
                        // From its lines, not the column, which lays out only
                        // once the window shows; the window's size counts this.
                        height: reviewTitleLine.implicitHeight + reviewTitle.spacing + reviewSaid.implicitHeight
                        Column {
                            id: reviewTitle
                            width: parent.width - reviewSummary.width - 12
                            spacing: 2
                            Txt { id: reviewTitleLine; text: popup.t.reviewTitle; variant: "label"; strong: true }
                            Txt {
                                id: reviewSaid
                                width: parent.width
                                text: popup.t.youSaid(popup.selectionEdit.instruction || "")
                                variant: "small"
                                tone: "secondary"
                                elide: Text.ElideRight
                            }
                        }
                        // How much changed, and the whole edit or only its changes.
                        Column {
                            id: reviewSummary
                            anchors.right: parent.right
                            spacing: 2
                            Txt { anchors.right: parent.right; text: popup.selectionEdit.summary || ""; variant: "small"; tone: "secondary" }
                            TextLink {
                                anchors.right: parent.right
                                visible: popup.canFold
                                text: popup.wholeEdit ? popup.t.changesOnly : popup.t.wholeEdit
                                onActivated: popup.wholeEdit = !popup.wholeEdit
                            }
                        }
                    }

                    Flickable {
                        width: parent.width
                        height: Math.min(edit.implicitHeight, popup.textMax)
                        contentHeight: edit.implicitHeight
                        interactive: contentHeight > height
                        boundsBehavior: Flickable.StopAtBounds
                        // A mouse drags nothing on a desktop; touch still does.
                        acceptedButtons: Qt.NoButton
                        WheelScroll {}
                        clip: true
                        T.ScrollBar.vertical: ScrollBar {}
                        DiffText {
                            id: edit
                            segments: popup.canFold && !popup.wholeEdit ? popup.selectionEdit.folded : popup.selectionEdit.whole || []
                            variant: "transcript"
                        }
                    }

                    // Each button names its key, so the edit can be answered
                    // without the pointer. One row, right-aligned, last button
                    // first; the capsule widens for long shortcuts.
                    Row {
                        id: reviewActions
                        visible: !popup.followingUp
                        // The review's width, not the capsule's now: the window's
                        // size counts this row's height, and must not change
                        // between phases.
                        width: popup.widest - review.x - 16
                        layoutDirection: Qt.RightToLeft
                        spacing: 8
                        Button {
                            id: replaceButton
                            text: popup.t.replace
                            size: "small"
                            variant: "primary"
                            trailing: KeyCombo { keys: popup.selectionEdit.replaceKeys || []; size: "small" }
                            onClicked: popup.source.replaceRequested()
                        }
                        Button {
                            id: askButton
                            text: popup.t.askForMore
                            size: "small"
                            trailing: KeyCombo { keys: popup.selectionEdit.followUpKeys || []; size: "small" }
                            onClicked: popup.source.followUpRequested()
                        }
                        Button {
                            id: cancelButton
                            text: Words.cancel
                            size: "small"
                            trailing: KeyCombo { keys: popup.selectionEdit.keepKeys || []; size: "small" }
                            onClicked: popup.source.cancelRequested()
                        }
                    }
                }
            }
        }
    }
}
