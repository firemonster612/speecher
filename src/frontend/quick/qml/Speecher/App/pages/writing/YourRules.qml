pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import Speecher.App
import "WritingWords.js" as T

// Your rules, each saying which profiles it is on in, with Undo on delete.
// The one form adds a rule at the top of the card and edits one in its row's
// place. A profile's editor
// asks for a new rule through startAdd(profile), which switches it on there.
Section {
    id: section

    required property Page page
    // The row being edited, whose place the form takes.
    property Item _editedRow: null
    function startAdd(profile) { ruleForm.startAdd(profile) }
    function startEdit(id) { ruleForm.startEdit(id) }

    title: Schema.row("yourRules").label
    caption: Schema.row("yourRules").help
    actions: [ Button { text: Library.rulesText.addRule; iconName: "plus"; size: "small"; onClicked: ruleForm.startAdd("") } ]
    SearchLanding { rowIds: ["yourRules"]; target: section }
    SearchLanding {
        rowIds: Library.rules.map(r => "rule:" + r.id)
        target: section
        onLanded: rowId => ruleForm.startEdit(rowId.slice("rule:".length))
    }

    // Where the form lies while no rule is being edited.
    Item {
        id: addSlot
        width: parent.width
        visible: ruleForm.parent === addSlot
        height: visible ? ruleForm.height : 0
    }
    InlineForm {
        id: ruleForm
        objectName: "ruleForm"
        parent: section._editedRow ?? addSlot
        cancelText: Words.cancel
        // The rule being edited, by id, or empty while adding.
        property string editing
        // The profile whose editor asked for the form, which a new
        // rule not on in every profile is switched on for; or empty.
        property string forProfile
        readonly property string _held: JSON.stringify([ruleName.text, ruleText.text, everyProfile.checked])
        property string _opened
        changed: _held !== _opened
        unsavedText: Words.saveOrCancelFirst
        function startAdd(profile) {
            if (!leave()) { section.page.bringIntoView(ruleForm); return }
            editing = ""
            forProfile = profile
            ruleName.text = ""
            ruleText.text = ""
            everyProfile.checked = false
            error = ""
            _show()
        }
        function _show() {
            _opened = _held
            open = true
            ruleName.forceActiveFocus()
            section.page.bringIntoView(ruleForm)
        }
        function startEdit(id) {
            const rule = Library.rules.find(r => r.id === id)
            if (!rule) return
            if (!leave()) { section.page.bringIntoView(ruleForm); return }
            editing = id
            forProfile = ""
            ruleName.text = rule.name
            ruleText.text = rule.instruction
            everyProfile.checked = rule.everyProfile
            error = ""
            _show()
        }
        title: editing ? Library.rulesText.editRule : Library.rulesText.newRule
        saveText: editing ? Words.save : Library.rulesText.addRule
        canSave: ruleName.text.trim().length > 0
        onCancelled: open = false
        onSaved: {
            const rule = { name: ruleName.text.trim(), instruction: ruleText.text, everyProfile: everyProfile.checked }
            const id = editing || Library.newId("custom_rule")
            const refused = editing ? Library.update("rules", id, rule) : Library.add("rules", Object.assign({ id: id }, rule))
            error = Library.refusalText("rules", refused)
            if (refused) return
            if (!editing && forProfile && !rule.everyProfile) Library.setProfileRule(forProfile, id, true)
            open = false
        }
        FormField {
            label: Library.profilesText.name
            TextField { id: ruleName; width: parent.width; placeholderText: Library.rulesText.namePlaceholder }
        }
        FormField {
            label: Library.rulesText.instruction
            help: Library.rulesText.instructionHelp
            TextArea { id: ruleText; width: parent.width; minHeight: 60; placeholderText: Library.rulesText.instructionPlaceholder }
        }
        FormField {
            label: Library.rulesText.onEverywhere
            help: ruleForm.forProfile ? Library.rulesText.onlyIn(Library.profileName(ruleForm.forProfile))
                                      : Library.rulesText.onEverywhereHelp
            Switch { id: everyProfile }
        }
    }
    RowList {
        id: rules
        values: Library.rules
        delegate: Item {
            id: slot
            required property string key
            required property int index
            readonly property bool edited: ruleForm.open && ruleForm.editing === key
            onEditedChanged: {
                if (edited) { section._editedRow = slot; return }
                if (section._editedRow === slot) section._editedRow = null
                if (!ruleForm.open) row.takeFocus(ruleForm.byKeys)
            }
            Component.onDestruction: if (section._editedRow === slot) section._editedRow = null
            width: ListView.view.width
            height: edited ? ruleForm.height : row.height
            ListRow {
                id: row
                visible: !slot.edited
                height: implicitHeight
                readonly property var rule: rules.entry(slot.key)
                readonly property var profilesOn: Library.profiles.filter(p => p.rules[rule.id])
                first: slot.index === 0 && rules.first
                title: rule.name
                detail: rule.instruction || ""
                detailLines: 2
                clickable: true
                onClicked: ruleForm.startEdit(slot.key)
                trailing: Txt {
                    text: T.ruleWhere(row.profilesOn.map(p => p.name), row.profilesOn.length === Library.profiles.length)
                    variant: "small"
                    tone: "secondary"
                }
                actions: [
                    IconButton { iconName: "pencil"; size: 28; tooltip: Words.edit; onClicked: ruleForm.startEdit(row.rule.id) },
                    IconButton {
                        iconName: "trash-2"
                        size: 28
                        tooltip: Words.delete_
                        onClicked: {
                            const name = row.rule.name
                            const undo = Library.remove("rules", row.rule.id)
                            if (undo >= 0) Toaster.show(Words.deleted(name), { icon: "trash-2", actionText: Words.undo, action: () => Library.undo(undo) })
                        }
                    }
                ]
            }
        }
    }
    Reveal {
        open: Library.rules.length === 0 && !ruleForm.open
        EmptyState { compact: true; title: Library.rulesText.noRules; text: Library.rulesText.rulesEmpty }
    }
}
