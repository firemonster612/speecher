pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import Speecher.App

// A cloud speech service's rows, in its panel on Models and in its Fix
// sheet: its API key, write-only as the other keys, with a link to where
// one is made; its server address, where it has none of its own, or folded
// away for a regional host; and Test connection. Opened on a service with
// no key once the keyring has answered, the cursor waits in the key field,
// after its host has focused its first control.
Column {
    id: rows

    property bool keyOnly: false
    required property string serviceId
    readonly property var service: ModelText.cloud(serviceId)
    readonly property var t: ModelsCatalog.cloudText

    // Test connection as StatusText shows it, a failure in words.
    function shownCheck(s) {
        const shown = ModelText.endpointCheck(s.check)
        return s.check.failure ? Object.assign(shown, { text: checkFailure(s) }) : shown
    }
    // What a failed check found, and what to try.
    function checkFailure(s) {
        const name = s.label
        const http = " (HTTP " + s.check.httpStatus + ")."
        if (s.check.failure === "keyRefused") return name + " refused the API key. Check the key, or make a new one."
        if (s.check.failure === "unreachable") return "Speecher couldn't reach " + name + ". Check your internet connection and the server address."
        if (s.check.httpStatus === 404) return name + " has nothing at this address" + http + " Check the server address."
        if (s.check.httpStatus === 429) return name + " is getting too many requests" + http + " Try again in a minute."
        if (s.check.httpStatus >= 500) return name + " had a problem on its side" + http + " Try again later."
        return name + " answered with an error" + http + " Try again later."
    }

    width: parent ? parent.width : implicitWidth
    Component.onCompleted: if (!service.keySaved && service.state !== "unknown") Qt.callLater(() => key.forceActiveFocus())

    SettingRow {
        id: keyRow
        readonly property string error: rows.serviceId in Accounts.cloudKeyErrors
                                        ? Words.secretError(Accounts.cloudKeyErrors[rows.serviceId]) : ""
        readonly property bool waiting: Accounts.cloudKeysSaving.includes(rows.serviceId)
        objectName: "cloudKey"
        stacked: rows.keyOnly
        title: rows.serviceId === "gemini" ? "Shared Gemini API key" : rows.t.apiKey
        // Saving, or why the last save failed, in place of the link.
        help: waiting ? rows.t.saving : error || rows.t.getKey
        helpLink: waiting || error ? "" : rows.t.getKey
        onHelpLinkActivated: Qt.openUrlExternally(rows.service.keyUrl)
        TextField {
            id: key
            width: rows.keyOnly ? parent.width : implicitWidth
            objectName: "cloudKeyField"
            readonly property bool saved: rows.service.keySaved
            // Whether the field changed since its key went to Accounts, as
            // SchemaRow's secret field keeps it.
            property bool _editedSinceSubmit: false
            showText: Words.show
            hideText: Words.hide
            secret: true
            placeholderText: saved ? Words.savedSecret : ""
            onTextChanged: _editedSinceSubmit = true
            onEditingFinished: {
                if (!text.trim())
                    return
                _editedSinceSubmit = false
                Accounts.saveCloudKey(rows.serviceId, text.trim())
            }
            Connections {
                target: Accounts
                function onCloudKeySettled(id) {
                    if (id === rows.serviceId && !key._editedSinceSubmit)
                        key.clear()
                }
            }
            trailing: IconButton {
                objectName: "cloudKeyClear"
                visible: key.saved && !key.length
                iconName: "x"
                size: 24
                tooltip: Words.clear
                onClicked: Accounts.clearCloudKey(rows.serviceId)
            }
        }
    }

    // An Azure service has no address of its own; any other may take a
    // regional host's.
    Loader {
        width: parent.width
        active: !rows.keyOnly
        sourceComponent: rows.service.needsAddress ? addressNeeded : addressOptional
    }
    // Why Settings refused the address typed, in place of the help, until
    // the text changes.
    component AddressRow: SettingRow {
        id: addressRow
        property string note
        property string refusal: ""
        property alias placeholder: address.placeholderText
        objectName: "cloudAddress"
        title: rows.t.address
        help: refusal || note
        TextField {
            id: address
            objectName: "cloudAddressField"
            text: rows.service.address
            onTextChanged: addressRow.refusal = ""
            onEditingFinished: {
                if (text.trim() === rows.service.address)
                    return
                addressRow.refusal = Settings.setCloudAddress(rows.serviceId, text.trim())
                if (!addressRow.refusal)
                    text = Qt.binding(() => rows.service.address)
            }
        }
    }
    Component {
        id: addressNeeded
        AddressRow { note: rows.t.addressHelp; placeholder: rows.service.addressExample }
    }
    Component {
        id: addressOptional
        Disclosure {
            objectName: "cloudOtherAddress"
            title: rows.t.otherAddress
            open: rows.service.address.length > 0
            AddressRow { note: rows.t.otherAddressHelp }
        }
    }

    // The last verdict shows beside the button, as Your server's does.
    SettingRow {
        id: test
        readonly property var check: rows.shownCheck(rows.service)
        objectName: "cloudTest"
        // There is nothing to test before a key is saved.
        shown: !rows.keyOnly && rows.service.keySaved
        title: rows.t.connection
        help: rows.service.checkSendsAudio ? rows.t.sendsAudio : ""
        Row {
            spacing: Theme.space3
            // A long verdict, such as a server's error, wraps beside the
            // button rather than running over the row's title.
            StatusText {
                objectName: "cloudTestStatus"
                maximumWidth: Theme.selectWidth
                text: test.check.text
                busy: test.check.busy
                tone: test.check.tone
                indicator: test.check.dot ? "dot" : "none"
                anchors.verticalCenter: parent.verticalCenter
            }
            Button {
                objectName: "cloudTestButton"
                text: rows.t.test
                iconName: "plug-zap"
                size: "small"
                enabled: !test.check.busy && rows.service.keySaved
                onClicked: Models.testCloudService(rows.serviceId)
            }
        }
    }
}
