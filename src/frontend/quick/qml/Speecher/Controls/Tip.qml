import QtQuick
import QtQuick.Templates as T
import Speecher.Theme

// A control's tooltip: after the pointer rests a moment it shows above its
// parent. detail adds a second, quieter line. It belongs to its
// parent, so it goes when the page scrolls its parent under it, until shown
// turns on again.
T.ToolTip {
    id: tip

    property bool shown: false
    property string detail
    property bool _scrolledAway: false
    onShownChanged: if (!shown) _scrolledAway = false
    ScrollWatch { item: tip.parent; active: tip.shown; onScrolled: tip._scrolledAway = true }

    visible: shown && text.length > 0 && !_scrolledAway
    delay: Theme.tipDelay
    y: -implicitHeight - 6
    x: parent ? (parent.width - implicitWidth) / 2 : 0
    padding: 0
    implicitWidth: contentItem.implicitWidth
    implicitHeight: contentItem.implicitHeight

    contentItem: TipBody { text: tip.text; detail: tip.detail }
    background: null
}
