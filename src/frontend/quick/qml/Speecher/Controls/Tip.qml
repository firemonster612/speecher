import QtQuick
import QtQuick.Templates as T
import Speecher.Theme

// A control's tooltip: after the pointer rests a moment it fades and grows
// in above its parent. detail adds a second, quieter line. It belongs to its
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
    transformOrigin: Item.Bottom

    contentItem: TipBody { text: tip.text; detail: tip.detail }
    background: null
    enter: Transition {
        Ease { property: "opacity"; from: 0; to: 1; duration: Theme.fast }
        Ease { property: "scale"; from: Theme.motionScale(0.94); to: 1 }
    }
    exit: Transition { Ease { property: "opacity"; to: 0; duration: Theme.fast; curve: Theme.easeIn } }
}
