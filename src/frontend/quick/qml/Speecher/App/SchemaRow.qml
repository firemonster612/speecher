pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording

// A settings row built from its schema entry: label, help and the control its
// kind calls for, bound to the row's value in Settings. A secret is
// write-only: Accounts saves and clears it and says only whether one is saved.
SettingRow {
    id: root

    required property string rowId
    readonly property var spec: Schema.row(rowId)
    // A row that can't be used now (usableWhen) shows off, greyed and with
    // why; the saved value comes back when it can.
    readonly property bool _usable: Usable.usable(spec)
    // What the control shows: the saved value, unless a page shows what is
    // in effect instead.
    property var value: _usable ? Settings.values[rowId] : false

    // Whether the row that turns this one on is on (enabledWhen).
    readonly property bool _turnedOn: Usable.turnedOn(spec, GraphicsInfo.api)
    // The row's help; a page may give its own. Why the row's last save was
    // refused shows in its place.
    property string note: (!_usable || !_turnedOn ? spec.disabledHelp : spec.kind === "toggle" && !value ? spec.offHelp : "") || spec.help || ""
    readonly property string _secretError: spec.kind === "secret" && rowId in Accounts.secretErrors
                                           ? Words.secretError(Accounts.secretErrors[rowId]) : ""

    title: spec.label
    help: Settings.errors[rowId] || _secretError || note
    iconName: spec.icon || ""
    // _turnedOn reads Settings.values in its binding, so the row
    // follows that value.
    enabled: _usable && _turnedOn
    // The options this computer has; a row it doesn't have, or one whose
    // schema entry says hiddenWhen, folds away rather than greying.
    readonly property var _options: Schema.options(spec, need => System[need])
    // How a choice shows, as the schema's control says; a page may show it
    // another way, as Shortcuts shows the setup step's cards as segments.
    property string shownAs: spec.control || ""
    shown: Schema.available(spec, need => System[need])
           && !Schema.rowHidden(spec, Settings.values)
    // A field takes a line of its own where beside its help it would crush
    // both, as in a side panel.
    stacked: spec.kind === "choice" && shownAs === "cards" || ["text", "secret"].includes(spec.kind) && width < 520

    Loader {
        sourceComponent: {
            switch (root.spec.kind) {
            case "toggle": return toggle
            // Segments for two to four options, a Select for more.
            case "choice": return root.shownAs === "cards" ? cards
                                : root.shownAs === "language" ? language
                                : root.shownAs === "select" || root._options.length > 4 ? select : segmented
            case "multi": return multi
            case "slider": return slider
            case "text": return textField
            case "secret": return secretField
            case "shortcut": return shortcut
            case "action": return action
            default: return null
            }
        }
        width: root.stacked ? parent.width : implicitWidth
    }

    Component { id: toggle; Switch { checked: !!root.value; onToggled: Settings.set(root.rowId, checked) } }
    Component {
        id: segmented
        SegmentedControl { options: root._options; currentId: root.value ?? ""; onActivated: id => Settings.set(root.rowId, id) }
    }
    Component {
        id: select
        Select { placeholder: Words.choose; options: root._options; currentId: root.value ?? ""; onChosen: id => Settings.set(root.rowId, id) }
    }
    Component {
        id: language
        LanguageSelect {
            objectName: "languageSelect_" + root.rowId
            placeholder: Words.choose; searchText: Words.searchLanguages; clearText: Words.clear; emptyText: Words.noLanguage
            options: root._options; currentId: root.value ?? ""; onChosen: id => Settings.set(root.rowId, id)
        }
    }
    Component {
        id: cards
        OptionCards { options: root._options; currentId: root.value ?? ""; onActivated: id => Settings.set(root.rowId, id) }
    }
    // A chip per option, each on or off: the value is the ids that are on.
    Component {
        id: multi
        Row {
            spacing: 6
            Repeater {
                model: root._options
                Chip {
                    required property var modelData
                    objectName: "multi_" + root.rowId + "_" + modelData.id
                    text: modelData.label
                    checkable: true
                    checked: (root.value || []).includes(modelData.id)
                    onClicked: Settings.set(root.rowId, checked ? (root.value || []).concat(modelData.id)
                                                                : (root.value || []).filter(id => id !== modelData.id))
                }
            }
        }
    }
    Component {
        id: slider
        Row {
            spacing: 12
            Txt {
                text: Schema.valueLabel(root.spec, knob.value)
                variant: "mono"
                tone: "secondary"
                width: 64
                horizontalAlignment: Text.AlignRight
                anchors.verticalCenter: parent.verticalCenter
            }
            Slider {
                id: knob
                from: root.spec.min; to: root.spec.max; stepSize: root.spec.step || 1
                value: root.value
                format: v => Schema.valueLabel(root.spec, v)
                // A drag saves once, when it lets go; each key press saves.
                onMoved: if (!pressed) Settings.set(root.rowId, value)
                onPressedChanged: if (!pressed && value !== root.value) Settings.set(root.rowId, value)
                anchors.verticalCenter: parent.verticalCenter
            }
        }
    }
    Component {
        id: textField
        TextField {
            text: root.value || ""
            placeholderText: root.spec.placeholder || ""
            onEditingFinished: Settings.set(root.rowId, text)
        }
    }
    Component {
        id: secretField
        TextField {
            id: field
            readonly property bool saved: Accounts.savedSecrets[root.rowId] === true
            // The key a refused clear left behind is still there to clear.
            readonly property bool clearable: saved || Accounts.pendingClears[root.rowId] === true
            // Whether the field changed since its draft went to Accounts:
            // a flag, so no copy of the key outlives the field's own text.
            property bool _editedSinceSubmit: false
            showText: Words.show
            hideText: Words.hide
            secret: true
            placeholderText: saved ? Words.savedSecret : root.spec.placeholder || ""
            // Once saved, the key leaves the field; a refused one stays to
            // retry. Typing goes on while the keyring answers, and a save
            // asked for meanwhile waits its turn, so the field lets go only
            // when Accounts says the draft submitted last was kept, or was
            // dropped for a server it no longer belongs to, and only if
            // nothing was typed since.
            onTextChanged: _editedSinceSubmit = true
            onEditingFinished: {
                if (!text.trim())
                    return
                _editedSinceSubmit = false
                Accounts.saveSecret(root.rowId, text)
            }
            Connections {
                target: Accounts
                function onDraftSettled(rowId) {
                    if (rowId === root.rowId && !field._editedSinceSubmit)
                        field.clear()
                }
            }
            trailing: IconButton {
                visible: field.clearable && !field.length
                iconName: "x"
                size: 24
                tooltip: Words.clear
                onClicked: Accounts.clearSecret(root.rowId)
            }
        }
    }
    Component {
        id: shortcut
        ShortcutRecorder { rowId: root.rowId; keys: root.value || [] }
    }
    Component {
        id: action
        Button {
            text: root.spec.actionLabel || ""
            iconName: root.spec.actionIcon || ""
            variant: root.spec.variant || "secondary"
            // Small, as every fix and action inside a row is.
            size: "small"
            onClicked: Settings.act(root.rowId)
        }
    }

    // Folded away by another row's choice, it lands on that row instead.
    SearchLanding {
        rowIds: [root.rowId]
        target: root
        onLanded: Schema.rowHidden(root.spec, Settings.values) ? Navigation.goToRow(root.spec.page, root.spec.hiddenWhen.id)
                                                                : root.highlight()
    }
}
