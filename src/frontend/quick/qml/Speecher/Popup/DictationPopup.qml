import QtQuick
import QtQuick.Templates as T
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording

// The dictation popup: one box that grows, shrinks and changes its content as
// a dictation moves from listening to delivered, with its state mark (the
// orb) in its left end and its round buttons in its right. Four of the popup
// styles have an animation of their own (VoiceFigure) instead, which the box
// hangs under, with the time and the buttons over the words. With the status
// pill setting off it has only the words there, and the time and the buttons
// take their place while the pointer rests on the popup or the dictation is
// paused. A message or a review comes in the same box as the figure closes.
// It reads the dictation from source (the live one by default; the settings
// page passes a demo) and the popup rows from Settings, and words it itself
// (t). The live one carries the update and What's New offers over the box
// (OfferChips), and while a call is recording, the recording pill in it when
// no dictation is up (RecordingPill), or a chip over it during one.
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
    readonly property bool empty: !shown && !boxUp && out === 0 && figure.gone
    // A call is recording, which the live popup shows unless the pill
    // setting is off. Not recording, which is this dictation's listening.
    readonly property bool callRecording: source === Dictation && Recording.state !== "off"
                                          && Settings.values.recordingPill !== false
    readonly property bool live: _isLive(phase)
    function _isLive(phase) { return ["starting", "listening", "paused", "transcribing", "refining", "delivering"].includes(phase) }
    readonly property bool recording: phase === "starting" || phase === "listening" || phase === "paused"
    // The refined words show from refining until the text is out.
    readonly property bool refinedPhase: phase === "refining" || phase === "delivering" && workPhase === "refining"
    readonly property string liveText: refinedPhase && popup.source.refined.length ? popup.source.refined : popup.source.words
    readonly property bool textOn: refinedPhase ? Settings.values.showRefinementText !== false
                                                : Settings.values.showLiveText !== false
    readonly property bool showText: live && textOn && liveText.length > 0
    // A sign-in renews before the dictation goes on; the bar says so in
    // place of the sound.
    readonly property bool renewing: recording && source.renewing
    // The time and Pause show.
    readonly property bool timed: phase === "listening" || phase === "paused"
    // The voice shows while listening and paused: as the reflected range, or
    // in the Level bars style as level bars beside the record dot.
    readonly property bool voiceShown: timed && !renewing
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
    // The box under a figure keeps the time and the buttons, over the words.
    readonly property bool statusPill: Settings.values.showStatusPill !== false
    // Whether it has words at some point.
    readonly property bool hasText: Settings.values.showLiveText !== false || Settings.values.showRefinementText !== false
    // The words it showed went while they are worked on, as when only the live
    // text is on, so it stays with what is being done.
    property bool wordsLeft: false
    onShowTextChanged: wordsLeft = !showText && ["transcribing", "refining", "delivering"].includes(phase)
    // Whether it shows the time and the buttons: without the setting, in
    // place of the words.
    readonly property bool controlsShown: figureUp && (statusPill || reach.within || renewing || phase === "paused" || wordsLeft)
    readonly property bool wordsShown: showText && (statusPill || !controlsShown)
    // The box is up. Under a figure only for the words and the buttons, and
    // it goes with a figure whose ending says it all.
    readonly property bool boxUp: recordingPill.shown || (figureUp ? controlsShown || wordsShown : shown && !endsWithFigure)
    // How far it has come, 0 to 1.
    property real out: boxUp ? 1 : 0
    // By where it is going: boxUp may not have been read again as it sets off.
    Behavior on out {
        id: coming
        Ease { duration: coming.targetValue ? Theme.page : Theme.base; curve: coming.targetValue ? Theme.springy : Theme.easeIn }
    }
    readonly property int boxGap: 44
    // The box at its tallest under a figure, which stands over the room for
    // it, so it holds still while lines come in. A demo that never shows it
    // needs none.
    readonly property int boxMost: {
        const lines = hasText ? words.maxLines : 0
        if (statusPill) return lines ? underBar(lines * words.lineHeight) : barHeight
        return lines ? Math.max(barHeight, lines * words.lineHeight + 18) : source === Dictation ? barHeight : 0
    }
    // The box's height with the time and the buttons over words this tall.
    function underBar(wordsHeight) { return barHeight + wordsHeight + 10 }
    readonly property real figureMiddle: height - boxGap - boxMost
    // The box's width with the time and the buttons, or what it is doing
    // beside the buttons there are.
    readonly property int controlsWidth: recording && !renewing ? 136
        : Math.ceil(labelX + doing.restingWidth) + 12 + (timed ? 108 : 36)
    readonly property int labelX: 18
    // What takes the pointer around the figure and its box, as wide as the
    // widest of the figure, the words and the buttons, whichever show, and,
    // where the words and the buttons swap, as tall as the box gets, so it
    // holds still while they do.
    readonly property rect figureReach: {
        const wide = Math.max(figure.reach.width, controlsWidth, showText ? wordsWidth : 0), top = figureMiddle - figure.reach.height
        return Qt.rect((width - wide) / 2, top, wide, figure.reach.height + boxGap + (statusPill ? target.height : boxMost))
    }
    readonly property real wordsWidth: Math.min(liveWidth, Math.max(refinedPhase ? spokenWidth : 0, words.naturalWidth + 32))
    // The refined words come in from the first again: the box stays as wide
    // as the spoken ones left it.
    property real spokenWidth: 0
    // All that the figure draws on, for Windows, whose mask clips drawing.
    readonly property rect figureArea: figure.gone ? Qt.rect(0, 0, 0, 0) : Qt.rect(figure.x, figure.y, figure.width, figure.height)
    // The last working phase, so its label holds while the bar fades out
    // and while the text is delivered.
    property string workPhase: "transcribing"
    // The last of delivered and error and what it said, held while it fades
    // out.
    property string noticePhase: "delivered"
    property var notice: ({})
    function _takeNotice() {
        if (phase !== "delivered" && phase !== "error") return
        noticePhase = phase
        notice = phase === "error" ? source.error : source.receipt
    }
    Connections {
        target: popup.source
        function onReceiptChanged() { popup._takeNotice() }
        function onErrorChanged() { popup._takeNotice() }
    }
    // A new review opens folded; one followed up keeps its view.
    property bool wholeEdit: false
    // Where the words and the buttons lie follows the dictation only while it
    // goes on, so they fade out from where they were. By phase: live may not
    // have followed it yet.
    function _layLive() {
        if (!_isLive(phase)) return
        liveLayer.hung = figureUp
        liveLayer.barWidth = controlsWidth
    }
    onControlsWidthChanged: _layLive()
    onFigureUpChanged: _layLive()
    onPhaseChanged: {
        _layLive()
        if (phase === "transcribing" || phase === "refining") workPhase = phase
        _takeNotice()
        if (phase === "idle") wholeEdit = false
        if (phase === "transcribing" || phase === "refining") spokenWidth = wordsWidth
        if (phase === "error" || phase === "delivered" && !plainReceipt) figureLed = false
        else if (phase !== "idle" && phase !== "delivered" && phase !== "delivering") _leadWithFigure()
        // An error may show under a pointer that is already resting there.
        if (phase === "error") source.errorHoldRequested(hover.hovered)
        // Each dictation starts as a new popup, even while the last one's is up.
        if (phase === "starting") {
            wordsLeft = false
            offers.newPopup()
        }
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
        : ["copied", "fallback", "cancelled"].includes(notice.outcome) ? notice.outcome : "delivered"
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

    // The box's size, which its width and height animate to, so the shape
    // morphs between phases: what the phase needs, held while the box leaves.
    property size target: Qt.size(0, 0)
    // Under a figure a recorded call's pill opens up from its row, and all
    // else grows down from there. Held as the size is.
    property bool opensUp: false
    onNeededChanged: {
        if (needed.width === 0) return
        target = needed
        opensUp = recordingPill.shown
    }
    // Nothing while there is nothing to show.
    readonly property size needed: {
        if (recordingPill.shown) return Qt.size(recordingPill.implicitWidth, recordingPill.implicitHeight)
        // It closes with the figure.
        if (endsWithFigure) return Qt.size(84, 40)
        if (!shown) return Qt.size(0, 0)
        if (phase === "review") return Qt.size(widest, review.y * 2 + review.implicitHeight)
        if (followingUp) return Qt.size(widest, review.y + review.implicitHeight + liveHeight)
        if (phase === "delivered" || phase === "error") return Qt.size(Math.min(widest, Math.max(160, receipt.x + receipt.implicitWidth + receiptEnd)),
                                                                      Math.max(barHeight, receipt.implicitHeight + 20))
        if (controlsShown) return Qt.size(Math.max(controlsWidth, wordsShown ? wordsWidth : 0),
                                          wordsShown ? underBar(words.implicitHeight) : barHeight)
        if (figureUp) return wordsShown ? Qt.size(Math.max(72, wordsWidth), words.implicitHeight + 18) : Qt.size(0, 0)
        return Qt.size(showText ? liveWidth : Math.min(liveWidth, recording ? 280 : 220), liveHeight)
    }
    // The live bar, and the words above it when they show.
    readonly property real liveHeight: showText ? barHeight + wordsTop + words.implicitHeight - 4 : barHeight
    // The tallest it gets while words come in: every line of live text
    // shown, for a stage that holds it.
    readonly property real tallestLive: figured ? figure.middle - 16 + boxGap + boxMost
                                                : barHeight + wordsTop + words.maxLines * words.lineHeight - 4
    readonly property int barHeight: 44
    // Over the words in the capsule; under a figure they lie their own way.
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
        figured ? figure.middle + boxGap + boxMost + offerRoom : 0))

    // Where the capsule is drawn, in the popup's coordinates, frame by frame
    // as it grows and shrinks between phases and with the scale (about its
    // bottom centre) and lift it arrives and leaves with.
    readonly property rect capsule: Qt.rect(holder.x + holder.width * (1 - holder.scale) / 2,
                                            holder.y + holder.height * (1 - holder.scale) + lift.y,
                                            holder.width * holder.scale, holder.height * holder.scale)
    // Room over the capsule for both offers (OfferChips), the update's and
    // What's New's.
    readonly property int offerGap: 10
    readonly property int offerRoom: offers.fullHeight + offerGap
    // What takes the pointer: the capsule, or the figure and its box, and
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
    readonly property alias shadow: holder.shadow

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
        // Over the figure until it is gone. A chip that is up fades out and
        // in again there, rather than cross it; the others open there.
        property real overFigure: popup.figureLed || !figure.gone ? 1 : 0
        Behavior on overFigure { enabled: offers.height > 0; Ease { curve: Theme.easeInOut } }
        y: (overFigure > 0.5 ? figure.y + 16 : popup.capsule.y) - popup.offerGap - height
        opacity: Math.abs(overFigure * 3 - 1.5) - 0.5
        active: popup.source === Dictation && popup.shown && !popup.reviewShown
        // Once a figure's ending has the call's pill back, that says it.
        callRecording: popup.callRecording && !recordingPill.shown
        // A receipt or an error says it itself.
        notice: popup.phase === "listening" && popup.source.notHearing ? popup.t.notHearing
              : popup.live ? popup.source.notice : ""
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
        movement: Theme.movement
        // What grows up over its ending would cut it in half.
        opacity: popup.figureUp || popup.target.height <= Math.max(popup.barHeight, popup.boxMost) ? 1 : 0
        Behavior on opacity { Ease { duration: Theme.fast } }
        FrameAnimation {
            running: figure.visible && !figure.gone
            onTriggered: figure.advance(frameTime)
        }
    }
    // The pointer on the figure or its box. On the popup itself: an item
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

    PopupBox {
        id: holder
        objectName: "capsule"
        width: popup.target.width
        height: popup.target.height
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        // In a figure's style its top holds still while it is no taller
        // than it gets under the figure, and lines are added below: this
        // eases as the height does.
        anchors.bottomMargin: popup.figured ? Math.max(0, popup.boxMost - (popup.opensUp ? popup.barHeight : popup.target.height)) : 0
        Behavior on anchors.bottomMargin { enabled: popup.out > 0; Ease { duration: Theme.page; curve: Theme.springy } }
        // Closing past its size would squeeze what it holds.
        Behavior on width {
            id: widening
            enabled: popup.out > 0
            Ease { duration: Theme.page; curve: widening.targetValue > holder.width ? Theme.springy : Theme.easeOut }
        }
        Behavior on height { enabled: popup.out > 0; Ease { duration: Theme.page; curve: Theme.springy } }

        // Arrives from below with a small overshoot, leaves quickly.
        opacity: Math.min(1, popup.out)
        scale: Theme.motionScale(0.86 + 0.14 * popup.out)
        transform: Translate { id: lift; y: 18 * (1 - popup.out) * Theme.movement }
        transformOrigin: Item.Bottom

        // An error's countdown waits while the pointer rests on it.
        HoverHandler {
            id: hover
            onHoveredChanged: popup.source.errorHoldRequested(hovered)
        }

        RecordingPill {
            id: recordingPill
            objectName: "recordingPill"
            anchors.fill: parent
            allowed: popup.source === Dictation && (!popup.shown || popup.endsWithFigure)
            barHeight: popup.barHeight
        }

        // Live: words above, the control bar below ----------------------
        Item {
            id: liveLayer
            // Laid out under a figure, and how wide the bar is there (_layLive).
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
                // Under a figure, as wide as the box is to be, so they
                // don't wrap while it gets there, from their first word.
                readonly property real middle: (parent.width - width) / 2
                x: !liveLayer.hung ? popup.contentX : popup.live ? Math.max(14, middle) : middle
                y: !liveLayer.hung ? popup.wordsTop : popup.statusPill ? popup.barHeight : 9
                width: liveLayer.hung ? popup.wordsWidth - 28 : parent.width - popup.contentX - 18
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
                    phase: popup.rangeShown || liveLayer.hung ? "" : popup.phase === "delivering" ? popup.workPhase : popup.phase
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
                    id: doing
                    x: liveLayer.hung ? popup.labelX : popup.contentX
                    color: Theme.text
                    anchors.verticalCenter: parent.verticalCenter
                    // While recording only a renewal shows here, and holds
                    // as it fades out.
                    text: popup.recording ? popup.t.renewing : popup.workPhase === "refining" ? popup.t.refining : popup.t.transcribing
                    variant: "label"
                    strong: true
                    opacity: popup.renewing || popup.phase === "transcribing" || popup.phase === "refining" || popup.phase === "delivering" ? 1 : 0
                    // Hidden, it takes its next words at once.
                    visible: opacity > 0
                    Behavior on opacity { Ease {} }
                }

                MorphText {
                    id: clock
                    anchors.right: buttons.left
                    anchors.rightMargin: 10
                    anchors.verticalCenter: parent.verticalCenter
                    text: Math.floor(popup.source.elapsed / 60) + ":" + String(popup.source.elapsed % 60).padStart(2, "0")
                    variant: "mono"
                    color: Theme.tone(popup.phase === "paused" ? "warning" : "secondary")
                    opacity: popup.timed ? 1 : 0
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
                        open: popup.timed
                        anchors.verticalCenter: parent.verticalCenter
                        CircleButton {
                            size: 28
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
