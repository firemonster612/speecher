pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import Speecher.App

// An App or App Type on Writing's Your apps: its icon, name and what it
// sets, and the writing profile it writes with, chosen on the row without
// opening it; the row opens in place to its editor. A search or a link from
// another page lands on it by "appentry:<id>" or "apptype:<id>" and opens
// it.
Column {
    id: root

    // An entry of Apps.entries, or of Apps.types for an App Type.
    property var entry: ({})
    property bool isType: false
    // For a type: the apps Speecher puts in it with nothing of their own,
    // [{ name, icon, ids }], which its editor lists for adopted.
    property var detected: []
    property bool open: false
    property bool first: Positioner.isFirstItem
    signal toggled()
    signal adopted(var app)

    readonly property var t: Schema.apps.t
    readonly property var type: isType ? Library.appType(entry.id) : null
    readonly property string landingId: (isType ? "apptype:" : "appentry:") + (entry.id || "")
    readonly property bool isOther: isType && entry.id === "general"
    // The type that decides what an App follows.
    readonly property var appType: Library.appType(isType ? entry.id : (entry.effective || {}).type)
    // "Same as …" for the profile: an App's by where it would come from
    // without its own, an App Type's Other apps' profile. Other apps has
    // none, as every other profile falls back to it.
    readonly property string inheritedProfile: {
        if (isOther) return ""
        if (isType) return Words.sameAs(Schema.apps.otherAppsProfile, Library.profileName(Library.otherAppsProfile()))
        const inherited = entry.inherited || {}
        const name = Library.profileName(inherited.profile || "")
        return inherited.profileFrom === "type" ? Words.sameAs(appType.label, name)
             : inherited.profileFrom === "fallback" ? Words.sameAs(Schema.apps.otherAppsProfile, name)
             : t.automatic(name)
    }
    // Whether it can close without losing what is typed in its editor.
    function leave() { return (editor.item as AppEditor)?.leave() ?? true }
    // Why the last change was refused, shown under the head, or empty.
    property string refusal
    // Saves patch, the editor's changes and Writes with alike.
    function save(patch) {
        const refused = isType ? Apps.updateType(entry.id, patch) : Apps.update(entry.id, patch)
        refusal = isType && entry.custom ? Schema.apps.typeRefusal(refused) : Schema.apps.refusals[refused] || ""
    }

    width: parent ? parent.width : implicitWidth

    ListRow {
        id: head
        readonly property string name: root.isType ? root.type.label : root.entry.name || ""
        readonly property string summary: Schema.apps.rowDetail(root.entry, root.isType, id => Library.appType(id))
        objectName: root.landingId
        first: root.first
        implicitHeight: Math.max(Theme.rowHeight, label.implicitHeight + 22)
        clickable: true
        Accessible.name: name
        Accessible.description: summary
        onClicked: root.toggled()
        Icon {
            id: chevron
            anchors.verticalCenter: parent.verticalCenter
            name: "chevron-right"
            size: 16
            color: Theme.textSecondary
            rotation: root.open ? 90 : 0
        }
        AppIcon {
            id: icon
            x: chevron.width + Theme.space2
            anchors.verticalCenter: parent.verticalCenter
            name: head.name
            iconName: root.isType ? root.type.icon : ""
            source: !root.isType && root.entry.icon ? "image://appicon/" + encodeURIComponent(root.entry.icon) : ""
            size: 28
        }
        Column {
            id: label
            x: icon.x + icon.width + Theme.space3
            width: parent.width - x
            anchors.verticalCenter: parent.verticalCenter
            spacing: 3
            Txt { width: parent.width; text: head.name; variant: "label"; elide: Text.ElideRight }
            Txt { width: parent.width; text: head.summary; variant: "small"; tone: "secondary"; elide: Text.ElideRight }
        }
        trailing: [
            Txt {
                anchors.verticalCenter: parent.verticalCenter
                text: root.t.writesWith
                variant: "small"
                tone: "secondary"
            },
            InheritSelect {
                objectName: "appProfile"
                width: 190
                anchors.verticalCenter: parent.verticalCenter
                inheritedText: root.inheritedProfile
                choices: Library.profileOptions
                currentId: root.entry.profile || ""
                onChosen: id => root.save({ profile: id })
            }
        ]
        SearchLanding { rowIds: [root.landingId]; target: head; onLanded: if (!root.open) root.toggled() }
    }
    Reveal {
        open: root.refusal.length > 0
        Txt { x: Theme.rowInset; width: parent.width - Theme.rowInset * 2; bottomPadding: Theme.space2; text: root.refusal; variant: "small"; tone: "negative"; wrapMode: Text.WordWrap }
    }
    Reveal {
        open: root.open
        Deferred {
            id: editor
            when: root.open
            sourceComponent: AppEditor {
                entry: root.entry
                isType: root.isType
                isOther: root.isOther
                appType: root.appType
                detected: root.detected
                onSaveRequested: patch => root.save(patch)
                onAdopted: app => root.adopted(app)
            }
        }
    }
}
