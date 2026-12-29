pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import Speecher.App

// One service's models for a job in Models' catalog: a heading that opens
// the service's panel (its mark, its name, its state in words and a
// chevron), then a card of its ModelRows. A group with no models says what
// it is and offers Set up.
Column {
    id: group

    required property string role
    required property string groupId
    signal panelRequested()
    signal languagesRequested(Item at, var codes)

    readonly property var t: ModelsCatalog.words
    readonly property var info: ModelText.group(groupId)
    readonly property var rows: ModelsCatalog.catalogRows(role, groupId)
    readonly property var groupState: ModelsCatalog.groupState(role, groupId)
    // This build runs no local speech models, which Set up can't change.
    readonly property bool notInBuild: computerSpeech && !ModelText.localSpeech
    // Why a group lists nothing, and whether Set up fixes it.
    readonly property string emptyText: notInBuild ? Schema.row("localModelBrowser").notInBuild + "." : t[info.empty]
    // The cells every row shows, any row having a value for it, so the
    // group's columns line up; a row leaves a cell empty where it has none.
    readonly property var columns: ({ ratings: rows.some(r => !!r.bars),
                                      languages: rows.some(r => r.languages.length > 0 || !!r.languagesText),
                                      size: rows.some(r => r.sizeBytes > 0) })
    // The widest name or badge among the rows, from which every row takes
    // the narrow layout once it would not fit beside the columns. Badges
    // wrap under a name, so each counts alone. Measured
    // from the rows' values, set as ModelRow sets them, not from the rows
    // the list has built, which follow the list's height and so the rows'
    // own.
    readonly property real widestName: rows.reduce((widest, r) => {
        const badges = ModelsCatalog.rowTags(role, r).map(tag => emptyBadge.implicitWidth + tagFont.advanceWidth(tag.text))
        return Math.max(widest, nameFont.advanceWidth(r.name), ...badges)
    }, 0)
    // This computer's speech, whose models this build may not run.
    readonly property bool computerSpeech: info.panel === "computer" && role === "speech"

    objectName: "modelGroup_" + groupId
    width: parent ? parent.width : 0
    spacing: Theme.space2

    // The first model that only the service's sign-in holds back, or null.
    readonly property var held: rows.find(r => ModelChoice.heldBySignIn(role, r.service, r.model)) ?? null
    readonly property bool _browserLogin: !!held && ModelChoice.browserLogin(role, held.service, held.model)
    // Signed out, the panel says how to sign in; otherwise a check may find
    // it signed in.
    readonly property bool _signsInPanel: _browserLogin || !!held && ModelText.serviceOf(role, held.service).state === "signedOut"
    // Until then models with nothing to say but their names share a line.
    readonly property bool namesOnly: rows.length > 1 && rows.every(r => !r.note && !r.bars && !r.languages.length
                                                                         && ModelChoice.heldBySignIn(role, r.service, r.model))
    function signInOrCheck() {
        if (!_signsInPanel) { ModelText.checkSignIn(role, held.service); return }
        panelRequested()
        if (_browserLogin) Accounts.startChatGpt()
    }
    Item {
        width: parent.width
        height: heading.height
        // The heading, a button for the panel.
        Item {
            id: heading
            objectName: "groupHeading_" + group.groupId
            width: headRow.width
            height: Theme.controlHeight + Theme.space1 * 2
            activeFocusOnTab: true
            Accessible.role: Accessible.Button
            Accessible.name: group.info.label
            Accessible.description: group.groupState.text
            Accessible.onPressAction: group.panelRequested()
            Keys.onReturnPressed: { focusVisible.keyed(); group.panelRequested() }
            Keys.onSpacePressed: { focusVisible.keyed(); group.panelRequested() }
            FocusVisible { id: focusVisible }

            Rectangle {
                id: wash
                anchors.fill: parent
                anchors.leftMargin: -Theme.space2
                anchors.rightMargin: -Theme.space2
                radius: Theme.radius
                color: tap.pressed ? Theme.fillStrong : hover.hovered ? Theme.fill : "transparent"
                FocusRing { target: wash; shown: focusVisible.shown }
            }
            HoverHandler { id: hover; cursorShape: Qt.PointingHandCursor }
            TapHandler { id: tap; onTapped: { focusVisible.pointed(); group.panelRequested() } }

            Row {
                id: headRow
                anchors.verticalCenter: parent.verticalCenter
                spacing: Theme.space2
                Icon { name: group.info.icon; size: 18; color: Theme.text; anchors.verticalCenter: parent.verticalCenter }
                Txt { id: name; text: group.info.label; variant: "heading"; strong: true; anchors.verticalCenter: parent.verticalCenter }
                // A long state, such as a server's error, ends in an ellipsis
                // before the chevron; the panel says it whole.
                Txt { id: stateWords; visible: false; text: group.groupState.text; variant: "small" }
                StatusText {
                    // Room for the spinner while busy; the heading draws no dot.
                    width: Math.min(Math.ceil(stateWords.implicitWidth) + (group.groupState.busy ? 19 : 0),
                                    group.width - (signIn.visible ? signIn.width + Theme.space4 : 0) - 18 - name.width - 15 - headRow.spacing * 3)
                    wrap: true
                    maximumLineCount: 1
                    elide: Text.ElideRight
                    text: group.groupState.text
                    tone: group.groupState.tone
                    busy: group.groupState.busy
                    indicator: "none"
                    anchors.verticalCenter: parent.verticalCenter
                }
                Icon { name: "chevron-right"; size: 15; color: Theme.textTertiary; anchors.verticalCenter: parent.verticalCenter }
            }
        }
        Button {
            id: signIn
            objectName: "groupSignIn_" + group.groupId
            visible: group.held !== null
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            size: "small"
            text: group._signsInPanel ? group.t.signIn : group.t.checkSignIn
            busy: group.groupState.busy
            enabled: !busy && !(group._browserLogin && Accounts.chatGpt.busy)
            onClicked: group.signInOrCheck()
        }
    }

    // The name and badge fonts, and the padding of a badge without text.
    Txt { id: nameStyle; visible: false; variant: "label"; strong: true }
    Badge { id: emptyBadge; visible: false }
    Txt { id: tagStyle; visible: false; variant: "caption" }
    FontMetrics { id: nameFont; font: nameStyle.font }
    FontMetrics { id: tagFont; font: tagStyle.font }

    SearchLanding { rowIds: group.computerSpeech ? ["localModelBrowser", "speechLocalModel"] : []; target: heading }
    // What This computer's ratings, speeds and fits are measured against.
    Txt {
        objectName: "computerRatedFor"
        visible: group.computerSpeech && ModelText.localSpeech
        width: parent.width
        text: ModelText.ratedForLine
        variant: "small"
        tone: "secondary"
        wrapMode: Text.WordWrap
    }

    Card {
        width: parent.width
        RowList {
            id: list
            values: group.namesOnly ? [] : group.rows
            keyOf: r => r.key
            delegate: ModelRow {
                required property string key
                required property int index
                entry: list.entry(key)
                role: group.role
                columns: group.columns
                widestName: group.widestName
                first: index === 0
                onPanelRequested: group.panelRequested()
                onLanguagesRequested: (at, codes) => group.languagesRequested(at, codes)
            }
        }
        SettingRow {
            id: names
            objectName: "modelNames_" + group.groupId
            first: true
            shown: group.namesOnly
            title: group.rows.map(r => r.name).join(", ")
            SearchLanding { rowIds: group.namesOnly ? group.rows.map(r => r.key) : []; target: names; onLanded: names.highlight() }
        }
        Reveal {
            open: group.rows.length === 0
            Item {
                width: parent.width
                implicitHeight: Math.max(empty.implicitHeight, setUp.height) + Theme.space3 * 2
                Txt {
                    id: empty
                    x: Theme.rowInset
                    width: parent.width - x - (setUp.visible ? setUp.width + Theme.space4 : 0) - Theme.rowInset
                    anchors.verticalCenter: parent.verticalCenter
                    text: group.emptyText
                    variant: "small"
                    tone: "secondary"
                    wrapMode: Text.WordWrap
                }
                Button {
                    id: setUp
                    objectName: "groupSetUp_" + group.groupId
                    anchors.right: parent.right
                    anchors.rightMargin: Theme.rowInset
                    anchors.verticalCenter: parent.verticalCenter
                    size: "small"
                    visible: !group.notInBuild
                    text: group.t.setUp
                    onClicked: group.panelRequested()
                }
            }
        }
    }
}
