import QtQuick
import Speecher.Theme
import Speecher.Controls

// The mark and the window's name in the top left of the title strip, for the
// main window and setup alike. Put it at the window frame's top left: the
// mark sits titleBarInset from both edges, so its top and side margins are
// equal, and the words beside it are centred in the strip. On macOS it
// starts after the traffic lights. Given a width, such as its column's, the
// words end titleBarInset inside it; a detail too long for that gives way to
// compactDetail, and one that still doesn't fit loses its middle, showing in
// full under the pointer.
Item {
    id: brand

    property string title
    // A quieter line under the title, such as the version, and the whole of
    // it for its tooltip where the line is a short form.
    property string detail
    property string detailTip
    // A shorter detail for when detail doesn't fit, such as the version
    // number without "Version".
    property string compactDetail

    readonly property real _wordsWidth: Math.max(titleLine.implicitWidth, fullDetail.advanceWidth)
    readonly property bool _compact: compactDetail.length > 0
                                     && fullDetail.advanceWidth > brand.width - words.x - Theme.titleBarInset
    implicitWidth: words.x + _wordsWidth + Theme.titleBarInset
    implicitHeight: Theme.titleBarHeight

    // Speecher's mark: the sound-lines glyph in paper on an ink tile.
    Rectangle {
        id: mark
        x: Theme.titleBarLead + Theme.titleBarInset
        y: Theme.titleBarInset
        width: Theme.titleBarButton
        height: Theme.titleBarButton
        radius: 7
        color: Theme.text
        Icon { anchors.centerIn: parent; name: "audio-lines"; size: 16; color: Theme.paper }
    }
    Column {
        id: words
        x: mark.x + mark.width + 10
        width: Math.min(brand._wordsWidth, brand.width - x - Theme.titleBarInset)
        anchors.verticalCenter: parent.verticalCenter
        Txt { id: titleLine; text: brand.title; variant: "heading"; width: parent.width; elide: Text.ElideRight }
        TextMetrics { id: fullDetail; font: detailLine.font; text: brand.detail }
        Txt {
            id: detailLine
            visible: text.length > 0
            text: brand._compact ? brand.compactDetail : brand.detail
            variant: "caption"
            tone: "tertiary"
            width: parent.width
            elide: Text.ElideMiddle
            HoverHandler { id: detailHover; enabled: detailLine.truncated || brand.detailTip.length > 0 && brand.detailTip !== detailLine.text }
            // Below, since the strip is at the window's top.
            Tip { text: brand.detailTip || brand.detail; shown: detailHover.hovered; y: detailLine.height + 6; transformOrigin: Item.Top }
        }
    }
}
