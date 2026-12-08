pragma ComponentBehavior: Bound
import QtQuick
import Speecher.Theme
import Speecher.Controls
import Speecher.Backend
import Speecher.Wording
import Speecher.App
import "WritingWords.js" as T

// Your rules, each saying which profiles it is on in, with the form that
// adds or edits one (Save and Cancel) and Undo on delete. A profile's editor
// asks for a new rule through startAdd(profile), which switches it on there.
Section {
    id: section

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

    EditableList {
        editText: Words.edit
        removeText: Words.delete_
        items: Library.rules.map(r => {
            const on = Library.profiles.filter(p => p.rules[r.id])
            return { id: r.id, title: r.name, detail: r.instruction,
                     trailing: T.ruleWhere(on.map(p => p.name), on.length === Library.profiles.length) }
        })
        formOpen: ruleForm.open
        emptyTitle: Library.rulesText.noRules
        emptyText: Library.rulesText.rulesEmpty
        onEditClicked: i => ruleForm.startEdit(Library.rules[i].id)
        onRemoveClicked: i => {
            // Copied before removing: Library.rules[i] reads the list as
            // it is when used, which the removal changes.
            const name = Library.rules[i].name
            const undo = Library.remove("rules", Library.rules[i].id)
            if (undo >= 0) Toaster.show(Words.deleted(name), { icon: "trash-2", actionText: Words.undo, action: () => Library.undo(undo) })
        }

        InlineForm {
            id: ruleForm
            objectName: "ruleForm"
            cancelText: Words.cancel
            // The rule being edited, by id, or empty while adding.
            property string editing
            // The profile whose editor asked for the form, which a new
            // rule not on in every profile is switched on for; or empty.
            property string forProfile
            function startAdd(profile) {
                editing = ""
                forProfile = profile
                ruleName.text = ""
                ruleText.text = ""
                everyProfile.checked = false
                error = ""
                open = true
            }
            function startEdit(id) {
                const rule = Library.rules.find(r => r.id === id)
                if (!rule) return
                editing = id
                forProfile = ""
                ruleName.text = rule.name
                ruleText.text = rule.instruction
                everyProfile.checked = rule.everyProfile
                error = ""
                open = true
            }
            title: editing ? Library.rulesText.editRule : Library.rulesText.newRule
            saveText: editing ? Words.save : Library.rulesText.addRule
            note: Words.savesOnPress(saveText)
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
    }
}
