import QtQuick
import Speecher.Theme

// Text in one of the type styles. variant picks size and weight, tone picks
// colour, strong sets it a weight heavier for emphasis inside a line.
Text {
    // display, title, heading, body, label, labelSmall (a label in small
    // type, for buttons and chips), small, caption, overline (a small bold
    // label), mono (tabular figures), code (a monospace face),
    // transcript (dictated words), lead (a large sample sentence).
    property string variant: "body"
    // primary, secondary, tertiary, disabled, accent, positive, warning,
    // negative, onAccent.
    property string tone: "primary"
    property bool strong: false

    color: Theme.tone(tone)
    font.family: variant === "code" ? Theme.monoFamily : Theme.fontFamily
    font.pixelSize: Theme.variantSizes[variant] || Theme.fontBody
    font.weight: Math.max(strong ? Font.DemiBold : Font.Normal, Theme.variantWeights[variant] || Font.Normal)
    font.features: variant === "mono" ? { "tnum": 1 } : ({})
    // Between lines only: Qt puts it under the last one too, which would set a
    // single line too high beside anything it is centred with.
    lineHeight: wrapMode === Text.NoWrap ? 1 : variant === "transcript" || variant === "lead" ? 1.25 : variant === "body" || variant === "small" ? 1.15 : 1
    textFormat: Text.PlainText

    Behavior on color { EaseColor {} }
}
