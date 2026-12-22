import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import "MeetingWords.js" as T

// The meeting Speecher closed during: its files end there until the person
// finishes it, which goes over it again, or goes on into them.
Reveal {
    id: card

    // Its entry, or null.
    property var meeting: null
    // Stays while the card folds away.
    property var _last: ({})
    onMeetingChanged: if (meeting) _last = meeting

    objectName: "interruptedMeeting"
    open: meeting !== null && Recording.state === "off"

    Card {
        width: card.width
        SettingRow {
            title: T.closedDuring(card._last.title || "")
            help: T.savedUpTo(card._last)
            Row {
                spacing: Theme.space2
                Button {
                    objectName: "finishMeeting"
                    text: T.text.finishIt
                    onClicked: History.goOverAgain(card.meeting.id, false)
                }
                Button {
                    objectName: "goOnMeeting"
                    text: T.text.keepRecording
                    variant: "primary"
                    enabled: Recording.refusal === ""
                    tooltip: Recording.refusal
                    onClicked: Recording.goOn(card.meeting.id)
                }
            }
        }
    }
}
