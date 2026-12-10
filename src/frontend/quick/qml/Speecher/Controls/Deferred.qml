import QtQuick

// Content hidden at rest, such as a folded editor or a view not chosen,
// built the first time `when` holds and kept from then on, so a page
// doesn't build what nobody has opened. As wide as what holds it, as tall
// as its content.
//   Reveal { open: root.open; Deferred { when: root.open; sourceComponent: Editor {} } }
Loader {
    property bool when: false
    property bool _built: false

    width: parent ? parent.width : 0
    active: when || _built
    onLoaded: _built = true
}
