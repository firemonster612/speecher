package app.speecher.android.ui

import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.expandVertically
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.shrinkVertically
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.RowScope
import androidx.compose.foundation.layout.calculateEndPadding
import androidx.compose.foundation.layout.calculateStartPadding
import androidx.compose.foundation.layout.consumeWindowInsets
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.selection.selectableGroup
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonGroupDefaults
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LargeFlexibleTopAppBar
import androidx.compose.material3.ListItem
import androidx.compose.material3.ListItemColors
import androidx.compose.material3.ListItemDefaults
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.ModalBottomSheet
import androidx.compose.material3.Scaffold
import androidx.compose.material3.SheetState
import androidx.compose.material3.SheetValue
import androidx.compose.material3.Switch
import androidx.compose.material3.SwitchDefaults
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.TextField
import androidx.compose.material3.TextFieldDefaults
import androidx.compose.material3.ToggleButton
import androidx.compose.material3.ToggleButtonDefaults
import androidx.compose.material3.TopAppBarDefaults
import androidx.compose.material3.rememberBottomSheetState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.input.nestedscroll.nestedScroll
import androidx.compose.ui.platform.LocalLayoutDirection
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.role
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.toggleableState
import androidx.compose.ui.state.ToggleableState
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.IntSize
import androidx.compose.ui.unit.dp
import app.speecher.android.R

// The page frame, cards of rows, choices and sheet parts every page is built from.

/**
 * A page under a large title that shrinks as [content] scrolls. A tab has no [onBack]. [content]
 * takes the padding that keeps it clear of the bars; most pages want [SpeecherScreen], which
 * scrolls a column, and a long list puts a LazyColumn here.
 */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun PageFrame(
    title: String,
    onBack: (() -> Unit)?,
    actions: @Composable RowScope.() -> Unit = {},
    bottomBar: @Composable () -> Unit = {},
    snackbarHost: @Composable () -> Unit = {},
    content: @Composable (PaddingValues) -> Unit,
) {
    val scroll = TopAppBarDefaults.exitUntilCollapsedScrollBehavior()
    val background = MaterialTheme.colorScheme.surfaceContainer
    Scaffold(
        Modifier.nestedScroll(scroll.nestedScrollConnection),
        containerColor = background,
        bottomBar = bottomBar,
        snackbarHost = {
            // Clear of the tab bar, which is drawn over the page.
            Box(Modifier.padding(bottom = LocalTabBarHeight.current)) { snackbarHost() }
        },
        topBar = {
            LargeFlexibleTopAppBar(
                title = {
                    Text(
                        title,
                        Modifier.semantics { heading() },
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                    )
                },
                navigationIcon = {
                    if (onBack != null) {
                        IconButton(onBack) {
                            Icon(
                                painterResource(R.drawable.ic_arrow_back),
                                contentDescription = "Back",
                            )
                        }
                    }
                },
                actions = actions,
                colors =
                    TopAppBarDefaults.topAppBarColors(
                        containerColor = background,
                        scrolledContainerColor = background,
                    ),
                scrollBehavior = scroll,
            )
        },
    ) { padding ->
        // The keyboard shrinks the page rather than panning the window under the status bar.
        Box(Modifier.fillMaxSize().consumeWindowInsets(padding).imePadding()) {
            val direction = LocalLayoutDirection.current
            content(
                PaddingValues(
                    padding.calculateStartPadding(direction),
                    padding.calculateTopPadding(),
                    padding.calculateEndPadding(direction),
                    padding.calculateBottomPadding() + LocalTabBarHeight.current + 24.dp,
                ),
            )
        }
    }
}

/**
 * A [PageFrame] with a scrolling column of [content]. [verticalArrangement] places a body shorter
 * than the page.
 */
@Composable
fun SpeecherScreen(
    title: String,
    onBack: (() -> Unit)?,
    bottomBar: @Composable () -> Unit = {},
    snackbarHost: @Composable () -> Unit = {},
    verticalArrangement: Arrangement.Vertical = Arrangement.Top,
    content: @Composable ColumnScope.() -> Unit,
) {
    PageFrame(title, onBack, bottomBar = bottomBar, snackbarHost = snackbarHost) { padding ->
        Column(
            Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(padding),
            verticalArrangement,
            content = content,
        )
    }
}

/** The heading over a card of rows. */
@Composable
internal fun Section(title: String) {
    Text(
        title,
        Modifier.padding(start = 28.dp, end = 28.dp, top = 24.dp, bottom = 8.dp).semantics {
            heading()
        },
        style = MaterialTheme.typography.titleSmall,
        color = MaterialTheme.colorScheme.primary,
    )
}

/** Grey text under a page's title or a card, for what its rows can't say themselves. */
@Composable
internal fun Note(text: String, modifier: Modifier = Modifier) {
    Text(
        text,
        modifier.padding(horizontal = 28.dp, vertical = 8.dp),
        style = MaterialTheme.typography.bodyMedium,
        color = MaterialTheme.colorScheme.onSurfaceVariant,
    )
}

/** The space between the rows of one card. */
internal val RowGap = 2.dp

/** Rows that belong together, as one card under [title]. */
@Composable
internal fun RowGroup(
    title: String? = null,
    rows: @Composable ColumnScope.() -> Unit,
) {
    if (title != null) Section(title)
    Column(
        Modifier.fillMaxWidth()
            .padding(start = 16.dp, end = 16.dp, top = if (title == null) 16.dp else 0.dp)
            .clip(MaterialTheme.shapes.large),
        Arrangement.spacedBy(RowGap),
        content = rows,
    )
}

/** Rows that come and go with a choice above them, unfolding in place. */
@Composable
internal fun ColumnScope.Reveal(visible: Boolean, content: @Composable ColumnScope.() -> Unit) {
    val size = MaterialTheme.motionScheme.defaultEffectsSpec<IntSize>()
    val fade = MaterialTheme.motionScheme.defaultEffectsSpec<Float>()
    AnimatedVisibility(
        visible,
        enter = expandVertically(size, Alignment.Top) + fadeIn(fade),
        exit = shrinkVertically(size, Alignment.Top) + fadeOut(fade),
    ) {
        Column(verticalArrangement = Arrangement.spacedBy(RowGap), content = content)
    }
}

/** As the other [Reveal], for a [value] that [content] still shows while it folds away. */
@Composable
internal fun <T : Any> ColumnScope.Reveal(
    value: T?,
    content: @Composable ColumnScope.(T) -> Unit,
) {
    var last by remember { mutableStateOf(value) }
    if (value != null) last = value
    Reveal(value != null) { last?.let { content(it) } }
}

@Composable
internal fun rowColors(): ListItemColors =
    ListItemDefaults.colors(containerColor = MaterialTheme.colorScheme.surfaceBright)

/**
 * One row of a [RowGroup]: [title], what it is set to or does, and, when it opens something, a
 * chevron. [supporting] text that needs more than a string goes in [supportingContent].
 */
@Composable
internal fun SettingRow(
    title: String,
    supporting: String? = null,
    leading: (@Composable () -> Unit)? = null,
    supportingContent: (@Composable () -> Unit)? = supporting?.let { { Text(it) } },
    trailing: (@Composable () -> Unit)? = null,
    onClick: (() -> Unit)? = null,
) {
    if (onClick == null) {
        ListItem(
            leadingContent = leading,
            trailingContent = trailing,
            supportingContent = supportingContent,
            verticalAlignment = Alignment.CenterVertically,
            colors = rowColors(),
        ) {
            Text(title)
        }
        return
    }
    ListItem(
        onClick,
        leadingContent = leading,
        trailingContent = trailing ?: { Chevron() },
        supportingContent = supportingContent,
        verticalAlignment = Alignment.CenterVertically,
        colors = rowColors(),
    ) {
        Text(title)
    }
}

/** Fields and buttons as one row of a [RowGroup]. */
@Composable
internal fun FormRow(content: @Composable ColumnScope.() -> Unit) {
    Column(
        Modifier.fillMaxWidth().background(MaterialTheme.colorScheme.surfaceBright).padding(16.dp),
        Arrangement.spacedBy(8.dp),
        content = content,
    )
}

/** A row the whole of which is a switch. */
@Composable
internal fun SwitchRow(
    title: String,
    checked: Boolean,
    description: String? = null,
    leading: (@Composable () -> Unit)? = null,
    enabled: Boolean = true,
    onCheckedChange: (Boolean) -> Unit,
) {
    ListItem(
        { onCheckedChange(!checked) },
        Modifier.semantics {
            role = Role.Switch
            toggleableState = ToggleableState(checked)
        },
        enabled = enabled,
        leadingContent = leading,
        trailingContent = { TickSwitch(checked, null, enabled = enabled) },
        supportingContent = description?.let { { Text(it) } },
        verticalAlignment = Alignment.CenterVertically,
        colors = rowColors(),
    ) {
        Text(title)
    }
}

/** A switch with a tick on its thumb while on. A null [onCheckedChange] leaves taps to its row. */
@Composable
internal fun TickSwitch(
    checked: Boolean,
    onCheckedChange: ((Boolean) -> Unit)?,
    modifier: Modifier = Modifier,
    enabled: Boolean = true,
) {
    Switch(
        checked,
        onCheckedChange,
        modifier,
        thumbContent = {
            if (checked) {
                Icon(
                    painterResource(R.drawable.ic_check),
                    contentDescription = null,
                    Modifier.size(SwitchDefaults.IconSize),
                )
            }
        },
        enabled = enabled,
    )
}

/** The colours a [RowIcon] can have, one per group of rows. */
internal enum class IconTone {
    Primary,
    Secondary,
    Tertiary,
    Error,
}

/** [icon] in a tinted circle, at the start of a row. */
@Composable
internal fun RowIcon(icon: Int, tone: IconTone = IconTone.Primary) {
    val colors = MaterialTheme.colorScheme
    val (container, content) =
        when (tone) {
            IconTone.Primary -> colors.primaryContainer to colors.onPrimaryContainer
            IconTone.Secondary -> colors.secondaryContainer to colors.onSecondaryContainer
            IconTone.Tertiary -> colors.tertiaryContainer to colors.onTertiaryContainer
            IconTone.Error -> colors.errorContainer to colors.onErrorContainer
        }
    Box(Modifier.size(40.dp).background(container, CircleShape), Alignment.Center) {
        Icon(painterResource(icon), contentDescription = null, Modifier.size(22.dp), content)
    }
}

@Composable
internal fun Chevron() {
    Icon(painterResource(R.drawable.ic_chevron_right), contentDescription = null)
}

/** A few exclusive [options] side by side, the chosen one filled. */
@Composable
internal fun <T> ConnectedChoice(
    options: Map<T, String>,
    selected: T,
    modifier: Modifier = Modifier,
    enabled: (T) -> Boolean = { true },
    onSelect: (T) -> Unit,
) {
    Row(
        modifier.fillMaxWidth().selectableGroup(),
        Arrangement.spacedBy(ButtonGroupDefaults.ConnectedSpaceBetween),
    ) {
        options.entries.forEachIndexed { index, (option, label) ->
            ToggleButton(
                option == selected,
                { onSelect(option) },
                Modifier.weight(1f).semantics { role = Role.RadioButton },
                enabled = enabled(option),
                shapes =
                    when (index) {
                        0 -> ButtonGroupDefaults.connectedLeadingButtonShapes()
                        options.size - 1 -> ButtonGroupDefaults.connectedTrailingButtonShapes()
                        else -> ButtonGroupDefaults.connectedMiddleButtonShapes()
                    },
                // The default matches the page behind it.
                colors =
                    ToggleButtonDefaults.colors(
                        containerColor = MaterialTheme.colorScheme.surfaceContainerHighest,
                    ),
                contentPadding = PaddingValues(horizontal = 8.dp),
            ) {
                Text(label, maxLines = 1, overflow = TextOverflow.Ellipsis)
            }
        }
    }
}

/** For a sheet that is either hidden or fully open, never half. */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
internal fun rememberFullSheetState(): SheetState =
    rememberBottomSheetState(
        SheetValue.Hidden,
        enabledValues = setOf(SheetValue.Hidden, SheetValue.Expanded),
    )

/** More options than this open in a sheet with a search field rather than a menu. */
private const val MENU_OPTIONS = 10

/**
 * A row named [title] whose value opens its [options]; the whole row is the target. The value shows
 * as [selectedLabel], which names a [selected] value the options don't offer.
 */
@Composable
internal fun <T> DropdownRow(
    title: String,
    options: Map<T, String>,
    selected: T,
    description: String? = null,
    leading: (@Composable () -> Unit)? = null,
    selectedLabel: String = options[selected] ?: selected.toString(),
    onSelect: (T) -> Unit,
) {
    var expanded by remember { mutableStateOf(false) }
    fun choose(value: T) {
        expanded = false
        onSelect(value)
    }
    ListItem(
        { expanded = true },
        Modifier.semantics { role = Role.DropdownList },
        leadingContent = leading,
        supportingContent = description?.let { { Text(it) } },
        trailingContent = {
            Box {
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Text(
                        selectedLabel,
                        Modifier.widthIn(max = 160.dp),
                        style = MaterialTheme.typography.labelLarge,
                        color = MaterialTheme.colorScheme.primary,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                    )
                    Icon(painterResource(R.drawable.ic_arrow_drop_down), contentDescription = null)
                }
                DropdownMenu(expanded && options.size <= MENU_OPTIONS, { expanded = false }) {
                    options.forEach { (value, label) ->
                        DropdownMenuItem(
                            text = { Text(label) },
                            onClick = { choose(value) },
                            trailingIcon = { if (value == selected) SelectedCheck() },
                        )
                    }
                }
            }
        },
        verticalAlignment = Alignment.CenterVertically,
        colors = rowColors(),
    ) {
        Text(title)
    }
    if (expanded && options.size > MENU_OPTIONS)
        ChoiceSheet(title, options, selected, { expanded = false }, onSelect = ::choose)
}

@Composable
private fun SelectedCheck() {
    Icon(
        painterResource(R.drawable.ic_check),
        contentDescription = null,
        tint = MaterialTheme.colorScheme.primary,
    )
}

/**
 * A long list of [options] in a sheet, narrowed by what is typed in its search field, which also
 * finds an option by its [searchWords].
 */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
internal fun <T> ChoiceSheet(
    title: String,
    options: Map<T, String>,
    selected: T?,
    onDismiss: () -> Unit,
    searchWords: (T) -> String = { "" },
    onSelect: (T) -> Unit,
) {
    var search by rememberSaveable { mutableStateOf("") }
    val shown =
        options.entries.filter { (value, label) ->
            "$label ${searchWords(value)}".contains(search.trim(), ignoreCase = true)
        }
    ModalBottomSheet(onDismiss, sheetState = rememberFullSheetState()) {
        SheetTitle(title)
        SearchField(search, Modifier.padding(horizontal = 16.dp, vertical = 8.dp)) { search = it }
        LazyColumn(Modifier.fillMaxWidth().fillMaxHeight(0.8f)) {
            items(shown) { (value, label) ->
                ListItem(
                    { onSelect(value) },
                    trailingContent = { if (value == selected) SelectedCheck() },
                    colors = ListItemDefaults.colors(containerColor = Color.Transparent),
                ) {
                    Text(label)
                }
            }
        }
    }
}

@Composable
internal fun SearchField(
    text: String,
    modifier: Modifier = Modifier,
    onChange: (String) -> Unit,
) {
    TextField(
        text,
        onChange,
        modifier.fillMaxWidth(),
        placeholder = { Text("Search") },
        leadingIcon = { Icon(painterResource(R.drawable.ic_search), contentDescription = null) },
        trailingIcon = {
            if (text.isNotEmpty()) {
                IconButton({ onChange("") }) {
                    Icon(painterResource(R.drawable.ic_close), contentDescription = "Clear search")
                }
            }
        },
        singleLine = true,
        shape = CircleShape,
        colors =
            TextFieldDefaults.colors(
                focusedContainerColor = MaterialTheme.colorScheme.surfaceBright,
                unfocusedContainerColor = MaterialTheme.colorScheme.surfaceBright,
                focusedIndicatorColor = Color.Transparent,
                unfocusedIndicatorColor = Color.Transparent,
            ),
    )
}

/** What a list says while it has nothing in it. */
@Composable
internal fun EmptyState(icon: Int, title: String, text: String, modifier: Modifier = Modifier) {
    Column(
        modifier.fillMaxWidth().padding(horizontal = 40.dp, vertical = 48.dp),
        Arrangement.spacedBy(8.dp),
        Alignment.CenterHorizontally,
    ) {
        RowIcon(icon, IconTone.Secondary)
        Text(
            title,
            Modifier.padding(top = 8.dp),
            style = MaterialTheme.typography.titleMedium,
            textAlign = TextAlign.Center,
        )
        Text(
            text,
            style = MaterialTheme.typography.bodyMedium,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
            textAlign = TextAlign.Center,
        )
    }
}

@Composable
internal fun SheetTitle(title: String) {
    Text(
        title,
        Modifier.padding(horizontal = 16.dp).semantics { heading() },
        style = MaterialTheme.typography.headlineSmall,
    )
}

/**
 * A bottom sheet titled [title] holding [form], with a delete button when there is [onDelete]. The
 * form's Cancel and Save call its `close`, which slides the sheet away and then does what it was
 * given, so the change shows on the page behind. Only the first call counts.
 */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
internal fun FormSheet(
    title: String,
    onClosed: () -> Unit,
    onDelete: (() -> Unit)? = null,
    form: @Composable ColumnScope.(close: (then: () -> Unit) -> Unit) -> Unit,
) {
    val sheet = rememberFullSheetState()
    var closing by remember { mutableStateOf<(() -> Unit)?>(null) }
    fun close(then: () -> Unit) {
        if (closing == null) closing = then
    }
    LaunchedEffect(closing) {
        val then = closing ?: return@LaunchedEffect
        // A drag on the sheet, or leaving the app's page, cancels the slide but not the change.
        try {
            sheet.hide()
        } finally {
            onClosed()
            then()
        }
    }
    ModalBottomSheet(onClosed, sheetState = sheet) {
        Column(
            Modifier.verticalScroll(rememberScrollState()).padding(bottom = 16.dp),
            Arrangement.spacedBy(8.dp),
        ) {
            Row(
                Modifier.fillMaxWidth().padding(end = 4.dp),
                Arrangement.SpaceBetween,
                Alignment.CenterVertically,
            ) {
                SheetTitle(title)
                if (onDelete != null) {
                    IconButton({ close(onDelete) }) {
                        Icon(painterResource(R.drawable.ic_delete), contentDescription = "Delete")
                    }
                }
            }
            form(::close)
        }
    }
}

/** Cancel and the sheet's [confirm] action, which is enabled once the form [canConfirm]. */
@Composable
internal fun SheetActions(
    canConfirm: Boolean,
    onCancel: () -> Unit,
    confirm: String = "Add",
    onConfirm: () -> Unit,
) {
    Row(
        Modifier.fillMaxWidth().padding(horizontal = 16.dp),
        horizontalArrangement = Arrangement.spacedBy(8.dp, Alignment.End),
    ) {
        TextButton(onCancel) { Text("Cancel") }
        Button(onConfirm, enabled = canConfirm) { Text(confirm) }
    }
}

/** The buttons a page ends with, over whatever scrolls behind them. */
@Composable
internal fun BottomActions(content: @Composable RowScope.() -> Unit) {
    Row(
        Modifier.fillMaxWidth()
            .background(MaterialTheme.colorScheme.surfaceContainer)
            .navigationBarsPadding()
            .padding(16.dp),
        Arrangement.spacedBy(8.dp),
        content = content,
    )
}
