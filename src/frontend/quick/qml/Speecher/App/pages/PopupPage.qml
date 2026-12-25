import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import Speecher.App
import "popup"

// How the popup looks, as a gallery of its styles at work, then what it shows
// while you dictate, which the gallery follows. Its sounds are on Audio.
Page {
    id: page
    title: Schema.page("popup").title
    subtitle: Schema.page("popup").subtitle

    // The speech service and refinement provider in use, whose text the
    // live rows show; each row says when its service sends none.
    readonly property string speech: ModelText.mainSpeech
    readonly property bool refines: ModelText.refinersInUse().length > 0
    // The popup's style has an animation of its own, and can draw it.
    readonly property bool figured: gallery.canShade && Schema.popupFigure(Settings.values.popupStyle)

    Section {
        id: styles
        title: Schema.row("popupStyle").section
        plain: true
        SearchLanding { rowIds: ["popupStyle"]; target: styles }
        Column {
            width: parent.width
            spacing: Theme.space3
            StyleGallery { id: gallery; width: parent.width }
            Notice {
                visible: !gallery.canShade
                width: parent.width
                ruled: false
                tone: "info"
                text: Schema.row("popupStyle").noShadersHelp
            }
        }
    }

    Section {
        title: Schema.row("showLiveText").section
        SchemaRow {
            rowId: "showStatusPill"
            enabled: page.figured
            note: !page.figured ? spec.disabledHelp : value ? spec.help : spec.offHelp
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
        SchemaRow {
            rowId: "resultDuration"
            note: page.figured ? spec.figureHelp : spec.help
        }
    }
}
