import QtQuick
import QtQuick.Templates as T
import Speecher.Theme

// The floating panel menus open in: it drops under the item that opened it,
// or rises over it where there is more room, lined up with its right or left
// edge, and grows from that corner, kept inside the window's frame.
T.Popup {
    id: popup

    property string align: "right"   // right or left

    // As wide as the widest of entries ([{ label, icon?, help? }]) shows its
    // label whole with its icon (or, with flags, every entry's flag) and
    // check, as MenuItem lays them out, and the scroll bar's gutter: at
    // least atLeast, 280 where an entry has help to wrap, and at most
    // Theme.menuMaxWidth, past which a label elides. The labels are measured
    // ahead, and once laid out the entries say how wide they really are
    // (measure), which a platform's text can make wider. Until it first
    // opens it measures nothing.
    function fitWidth(entries, atLeast, flags) {
        if (!shownOnce) return atLeast
        const label = entries.reduce((w, e) => Math.max(w, labelFont.advanceWidth(e.label || "") + (e.icon || flags ? 24 : 0)), 0)
        const item = Math.max(10 + Math.ceil(label) + 24 + 10, measured)
        const least = Math.max(atLeast, entries.some(e => e.help) ? 280 : 0)
        return Math.max(least, Math.min(Theme.menuMaxWidth, item + 10 + leftPadding + rightPadding))
    }
    // The widest entry as laid out; an entry's delegate reports its
    // implicitWidth here. Reset it when the entries change.
    property real measured: 0
    function measure(entryWidth) { if (entryWidth > measured) measured = entryWidth }
    FontMetrics {
        id: labelFont
        font.family: Theme.fontFamily
        font.pixelSize: Theme.fontBody
        font.weight: Font.Medium
    }

    // Where what opened it lies in the popup's parent: the parent itself,
    // unless set to another item's place.
    property rect openerRect: parent ? Qt.rect(0, 0, parent.width, parent.height) : Qt.rect(0, 0, 0, 0)

    // It opens under what opened it, or over it when it doesn't fit below
    // and there is more room above, as tall as its entries up to maxHeight
    // and no taller than the room inside the window's frame on that side,
    // measured as it opens; its list scrolls.
    property real maxHeight: 360
    readonly property real _wanted: Math.min(implicitContentHeight + topPadding + bottomPadding, maxHeight)
    implicitHeight: Math.min(_wanted, _up ? _roomAbove : _roomBelow)
    property real _roomBelow: Infinity
    property real _roomAbove: 0
    readonly property bool _up: _wanted > _roomBelow && _roomAbove > _roomBelow
    readonly property int _gap: 6
    // The window's frame, which a window that draws its own shadow starts
    // margin in.
    readonly property var _window: parent ? parent.Window.window : null
    // Whether it has opened once. A page holds many menus nobody opens, so
    // a menu builds its entries' rows, and measures them, from when it first
    // opens: its list's model is empty until then.
    property bool shownOnce: false
    onAboutToShow: {
        shownOnce = true
        const top = parent.mapToItem(null, 0, openerRect.y).y
        _roomBelow = _window.height - bottomMargin - top - openerRect.height - _gap
        _roomAbove = top - _gap - topMargin
    }

    y: _up ? openerRect.y - height - _gap : openerRect.y + openerRect.height + _gap
    x: align === "right" ? openerRect.x + openerRect.width - width : openerRect.x
    padding: Theme.menuInset
    margins: (_window && _window.margin ? _window.margin : 0) + Theme.space2
    transformOrigin: _up ? (align === "right" ? Item.BottomRight : Item.BottomLeft)
                         : (align === "right" ? Item.TopRight : Item.TopLeft)

    enter: Transition {
        Ease { property: "opacity"; from: 0; to: 1; duration: Theme.fast }
        Ease { property: "scale"; from: Theme.motionScale(0.94); to: 1; duration: Theme.slow }
    }
    exit: Transition {
        Ease { property: "opacity"; to: 0; duration: Theme.fast; curve: Theme.easeIn }
        Ease { property: "scale"; to: Theme.motionScale(0.97); duration: Theme.fast; curve: Theme.easeIn }
    }
    background: Surface {}

    // It goes when the item it is declared in is hidden, as a list's row is
    // when the list sets it aside to show another entry, which a menu still
    // open would act on, when Main puts away the page that item lies on,
    // and when that page scrolls under it, as desktop menus do, rather than
    // ride off with what opened it. A wheel turned over the menu stays with
    // it: its list scrolls, and the page doesn't.
    Connections {
        target: popup.parent
        function onVisibleChanged() { if (!popup.parent.visible) popup.close() }
    }
    PageWatch { item: popup.parent; active: popup.visible; onPutAway: popup.close() }
    ScrollWatch { item: popup.parent; active: popup.visible; onScrolled: popup.close() }
}
