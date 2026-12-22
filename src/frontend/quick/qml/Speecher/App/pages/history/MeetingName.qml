import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import "HistoryWords.js" as T

// A Recording's name where a title would be, running or finished, and a
// field to change it: its frame shows under the pointer and while it is
// edited. Return or leaving it saves, Escape puts the name back. Without a
// name it shows what stands in for one.
TextField {
    id: field

    property real entryId: 0
    property string title
    property string standIn

    objectName: "meetingName"
    variant: "title"
    placeholderText: standIn
    implicitHeight: 38
    leftPadding: activeFocus || hovered ? 11 : 0
    Behavior on leftPadding { Ease { duration: Theme.fast } }
    Accessible.name: T.text.rename
    background: InputFrame {
        focused: field.activeFocus
        hovered: field.hovered
        opacity: field.activeFocus || field.hovered ? 1 : 0
        Behavior on opacity { Ease { duration: Theme.fast } }
    }
    onTitleChanged: if (!activeFocus) text = title
    Component.onCompleted: text = title
    onEditingFinished: if (text.trim() !== title) History.rename(entryId, text)
    Keys.onReturnPressed: focus = false
    Keys.onEscapePressed: { text = title; focus = false }
}
