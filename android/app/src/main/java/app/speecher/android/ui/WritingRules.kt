package app.speecher.android.ui

import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyItemScope
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.shape.CornerSize
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.rotate
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.tooling.preview.PreviewLightDark
import androidx.compose.ui.unit.dp
import app.speecher.android.R
import app.speecher.android.settings.SpeecherSettings
import app.speecher.protocol.AppCategory
import app.speecher.protocol.RecognitionRule
import app.speecher.protocol.RefinementRule
import app.speecher.protocol.WritingProfile
import app.speecher.protocol.builtInRules
import app.speecher.protocol.newRuleId
import app.speecher.protocol.ruleOn

// The rules the person writes: which app gets which profile, and what cleanup is told. Each opens
// in a sheet to be edited or deleted.

// The app types, in the order the desktop's rules offer them.
private val appTypeLabels =
    mapOf(
        AppCategory.General to "Other app",
        AppCategory.Terminal to "Terminal",
        AppCategory.Browser to "Browser",
        AppCategory.Email to "Email",
        AppCategory.Office to "Office",
        AppCategory.CodeEditor to "Code editor",
        AppCategory.AiCoding to "AI coding",
    )

/** The person's application rules, then the desktop's built-in ones, folded away. */
@Composable
fun AppRulesPage(
    settings: SpeecherSettings,
    onChange: (SpeecherSettings) -> Unit,
    onBack: () -> Unit,
) {
    val rules = settings.appRules
    val profiles = profileChoices(settings)
    // The place in the list of the rule in the sheet; one past the last is being added.
    var editing by rememberSaveable { mutableStateOf<Int?>(null) }
    var builtInShown by rememberSaveable { mutableStateOf(false) }
    PageFrame("Application rules", onBack) { padding ->
        LazyColumn(Modifier.fillMaxSize(), contentPadding = padding) {
            item("note") {
                Note(
                    "A rule sets the app type, the writing profile, or both. Yours come before " +
                        "the built-in ones.",
                )
            }
            // Two rules may match the same text, so the key also counts the ones before it.
            itemsIndexed(
                rules,
                { index, rule ->
                    "yours ${rule.match} ${rules.take(index).count { it.match == rule.match }}"
                },
            ) { index, rule ->
                CardRow(index, rules.size + 1) {
                    SettingRow(
                        rule.match,
                        ruleSummary(rule, profiles),
                        leading = {
                            RowIcon(rule.profile?.let(::profileIcon) ?: R.drawable.ic_apps)
                        },
                    ) {
                        editing = index
                    }
                }
            }
            item("add") {
                CardRow(rules.size, rules.size + 1) { AddRow("Add rule") { editing = rules.size } }
            }
            val builtInRows = if (builtInShown) builtInRules.size + 1 else 1
            item("built-in") {
                CardRow(0, builtInRows) {
                    BuiltInRulesRow(builtInShown) { builtInShown = !builtInShown }
                }
            }
            if (builtInShown) {
                itemsIndexed(builtInRules, { _, rule -> "built-in ${rule.match}" }) { index, rule ->
                    CardRow(index + 1, builtInRows) {
                        SettingRow(rule.match, ruleSummary(rule, profiles))
                    }
                }
            }
        }
    }
    editing?.let { index ->
        val rule = rules.getOrNull(index)
        AppRuleSheet(
            rule,
            profiles,
            onClosed = { editing = null },
            onDelete = {
                onChange(settings.copy(appRules = rules.filterIndexed { at, _ -> at != index }))
            },
        ) { edited ->
            onChange(
                settings.copy(
                    appRules =
                        if (rule == null) rules + edited
                        else rules.mapIndexed { at, it -> if (at == index) edited else it },
                ),
            )
        }
    }
}

/** The app type and profile a rule sets, as one line. */
private fun ruleSummary(rule: RecognitionRule, profiles: Map<WritingProfile, String>): String =
    listOfNotNull(rule.category?.let { appTypeLabels[it] }, rule.profile?.let { profiles[it] })
        .joinToString(" · ")

/** The row that unfolds the built-in rules under it. */
@Composable
private fun BuiltInRulesRow(shown: Boolean, onClick: () -> Unit) {
    val turn by
        animateFloatAsState(
            if (shown) 180f else 0f,
            MaterialTheme.motionScheme.defaultSpatialSpec(),
        )
    SettingRow(
        "Built-in rules",
        "${builtInRules.size} rules, read-only",
        trailing = {
            Icon(
                painterResource(R.drawable.ic_arrow_drop_down),
                contentDescription = if (shown) "Hide" else "Show",
                Modifier.rotate(turn),
            )
        },
        onClick = onClick,
    )
}

/**
 * [rule], or a new one, saved once it has a match text and sets an app type or a profile. Only a
 * rule that exists can be deleted.
 */
@Composable
private fun AppRuleSheet(
    rule: RecognitionRule?,
    profiles: Map<WritingProfile, String>,
    onClosed: () -> Unit,
    onDelete: () -> Unit,
    onSave: (RecognitionRule) -> Unit,
) {
    FormSheet(
        if (rule == null) "Add rule" else "Edit rule",
        onClosed,
        onDelete.takeIf { rule != null },
    ) { close ->
        var match by rememberSaveable { mutableStateOf(rule?.match.orEmpty()) }
        var category by rememberSaveable { mutableStateOf(rule?.category) }
        var profileId by rememberSaveable { mutableStateOf(rule?.profile?.id) }
        val profile = profileId?.let(::WritingProfile)
        OutlinedTextField(
            match,
            { match = it },
            Modifier.fillMaxWidth().padding(horizontal = 16.dp),
            label = { Text("App name or ID contains") },
            singleLine = true,
        )
        RowGroup {
            DropdownRow(
                "App type",
                mapOf<AppCategory?, String>(null to "Automatic") + appTypeLabels,
                category,
            ) {
                category = it
            }
            DropdownRow(
                "Profile",
                mapOf<WritingProfile?, String>(null to "Automatic") + profiles,
                profile,
            ) {
                profileId = it?.id
            }
        }
        SheetActions(
            match.isNotBlank() && (category != null || profile != null),
            { close {} },
            if (rule == null) "Add" else "Save",
        ) {
            // An untouched type keeps what an old rule's profile comes from.
            val saved =
                if (rule != null && category == rule.category)
                    rule.copy(match = match.trim(), profile = profile)
                else RecognitionRule(match.trim(), category, profile)
            close { onSave(saved) }
        }
    }
}

/**
 * The person's cleanup rules: each with its instruction and where it is on. A profile's page
 * switches them for that profile.
 */
@Composable
fun YourRulesPage(
    settings: SpeecherSettings,
    onChange: (SpeecherSettings) -> Unit,
    onBack: () -> Unit,
) {
    val rules = settings.refinementRules
    // The id of the rule in the sheet, empty for one being added.
    var editing by rememberSaveable { mutableStateOf<String?>(null) }
    val about =
        "A rule tells cleanup what you want, such as \"Sign off with Best, Sam\". Turn it on for " +
            "every profile here, or for some on their own pages."
    PageFrame("Your rules", onBack) { padding ->
        LazyColumn(Modifier.fillMaxSize(), contentPadding = padding) {
            if (rules.isEmpty()) {
                item("empty") {
                    EmptyState(R.drawable.ic_rule, "No rules", about, Modifier.animateItem())
                }
            } else item("about") { Note(about, Modifier.animateItem()) }
            itemsIndexed(rules, { _, rule -> rule.id }) { index, rule ->
                CardRow(index, rules.size + 1) {
                    SettingRow(
                        rule.name,
                        listOf(rule.instruction.trim(), ruleReach(settings, rule))
                            .filter(String::isNotEmpty)
                            .joinToString("\n"),
                        leading = { RowIcon(R.drawable.ic_rule) },
                    ) {
                        editing = rule.id
                    }
                }
            }
            item("add") {
                CardRow(rules.size, rules.size + 1) { AddRow("Add rule") { editing = "" } }
            }
        }
    }
    editing?.let { id ->
        val rule = rules.firstOrNull { it.id == id }
        YourRuleSheet(
            rule,
            rules.filter { it.id != id }.map { it.name },
            onClosed = { editing = null },
            onDelete = { onChange(settings.withRefinementRules(rules.filter { it.id != id })) },
        ) { edited ->
            onChange(
                settings.copy(
                    refinementRules =
                        if (rule == null) rules + edited.copy(id = newRuleId(rules.map { it.id }))
                        else rules.map { if (it.id == id) edited else it },
                ),
            )
        }
    }
}

/** Where [rule] is on: "Every profile", "2 profiles" or "Off". */
private fun ruleReach(settings: SpeecherSettings, rule: RefinementRule): String {
    val on =
        settings.writingProfiles.count { (profile, behavior) ->
            ruleOn(
                rule.id,
                profile,
                behavior,
                settings.cleanupLevel(profile),
                settings.refinementRules,
            )
        }
    return when (on) {
        0 -> "Off"
        settings.writingProfiles.size -> "Every profile"
        else -> count(on, "profile", "profiles")
    }
}

/**
 * [rule]'s name, instruction and whether it is on in every profile, or a new rule's, saved once the
 * name is set and not [taken]. Only a rule that exists can be deleted.
 */
@Composable
private fun YourRuleSheet(
    rule: RefinementRule?,
    taken: List<String>,
    onClosed: () -> Unit,
    onDelete: () -> Unit,
    onSave: (RefinementRule) -> Unit,
) {
    FormSheet(
        if (rule == null) "Add rule" else "Edit rule",
        onClosed,
        onDelete.takeIf { rule != null },
    ) { close ->
        var name by rememberSaveable { mutableStateOf(rule?.name.orEmpty()) }
        var instruction by rememberSaveable { mutableStateOf(rule?.instruction.orEmpty()) }
        var everyProfile by rememberSaveable { mutableStateOf(rule?.everyProfile == true) }
        NameField(name, taken) { name = it }
        OutlinedTextField(
            instruction,
            { instruction = it },
            Modifier.fillMaxWidth().padding(horizontal = 16.dp),
            label = { Text("Instruction") },
            supportingText = { Text("Optional. Without one, cleanup is told the name.") },
            minLines = 2,
            maxLines = 6,
        )
        RowGroup { SwitchRow("On in every profile", everyProfile) { everyProfile = it } }
        SheetActions(
            nameFree(name, taken),
            { close {} },
            if (rule == null) "Add" else "Save",
        ) {
            close {
                onSave(
                    RefinementRule(
                        rule?.id.orEmpty(),
                        name.trim(),
                        instruction.trim(),
                        everyProfile,
                    ),
                )
            }
        }
    }
}

/** The [row] at [index] of a card of [count] rows, for a lazy list, where no RowGroup can clip. */
@Composable
private fun LazyItemScope.CardRow(index: Int, count: Int, row: @Composable () -> Unit) {
    val card = MaterialTheme.shapes.large
    val square = CornerSize(0.dp)
    val first = index == 0
    val last = index == count - 1
    Box(
        Modifier.animateItem()
            .padding(start = 16.dp, end = 16.dp, top = if (first) 16.dp else RowGap)
            .clip(
                card.copy(
                    topStart = if (first) card.topStart else square,
                    topEnd = if (first) card.topEnd else square,
                    bottomEnd = if (last) card.bottomEnd else square,
                    bottomStart = if (last) card.bottomStart else square,
                ),
            ),
    ) {
        row()
    }
}

@PreviewLightDark
@Composable
internal fun AppRulesPreview() = SpeecherTheme {
    var settings by remember {
        mutableStateOf(
            SpeecherSettings(
                appRules =
                    listOf(
                        RecognitionRule("obsidian", null, WritingProfile.Personal),
                        RecognitionRule("termux", AppCategory.Terminal, WritingProfile.AiCoding),
                        RecognitionRule("vivaldi", AppCategory.Browser, null),
                    ),
            ),
        )
    }
    AppRulesPage(settings, { settings = it }, {})
}

@Composable
private fun YourRulesPreview(rules: List<RefinementRule>) = SpeecherTheme {
    var settings by remember { mutableStateOf(SpeecherSettings(refinementRules = rules)) }
    YourRulesPage(settings, { settings = it }, {})
}

@PreviewLightDark
@Composable
internal fun YourRulesPreview() =
    YourRulesPreview(
        listOf(
            RefinementRule("sign", "Sign off", "Sign off with Best, Sam", everyProfile = true),
            RefinementRule("names", "Keep product names in English"),
        ),
    )

@PreviewLightDark @Composable internal fun YourRulesEmptyPreview() = YourRulesPreview(emptyList())
