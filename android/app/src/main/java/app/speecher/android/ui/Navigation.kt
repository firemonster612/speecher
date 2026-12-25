package app.speecher.android.ui

import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.ContentTransform
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.slideInHorizontally
import androidx.compose.animation.slideInVertically
import androidx.compose.animation.slideOutHorizontally
import androidx.compose.animation.slideOutVertically
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.ShortNavigationBar
import androidx.compose.material3.ShortNavigationBarItem
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.compositionLocalOf
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.tooling.preview.PreviewLightDark
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.dp
import androidx.navigation3.runtime.NavEntry
import androidx.navigation3.scene.Scene
import androidx.navigation3.ui.NavDisplay
import app.speecher.android.R
import app.speecher.protocol.WritingProfile
import kotlinx.serialization.Serializable

/** Every page of the app. The first ones are [Tab]s; the rest open over a tab. */
@Serializable
sealed interface Page {
    @Serializable data object Home : Page

    @Serializable data object History : Page

    @Serializable data object Writing : Page

    @Serializable data object Vocabulary : Page

    @Serializable data object Settings : Page

    @Serializable data object Setup : Page

    @Serializable data class Entry(val id: Long) : Page

    @Serializable data object Insights : Page

    @Serializable data object WhatsNew : Page

    @Serializable data object ComputerImport : Page

    /** [closesAfterSignIn] when a sign-in opened it over the page it was asked from. */
    @Serializable data class Accounts(val closesAfterSignIn: Boolean = false) : Page

    @Serializable data object Speech : Page

    /** The cloud speech service with this [id]. */
    @Serializable data class SpeechService(val id: String) : Page

    @Serializable data object Cleanup : Page

    @Serializable data object Panel : Page

    @Serializable data object Button : Page

    @Serializable data object ButtonPosition : Page

    @Serializable data object Audio : Page

    @Serializable data object Privacy : Page

    @Serializable data object About : Page

    @Serializable data class Profile(val profile: WritingProfile) : Page

    @Serializable data object AppRules : Page

    @Serializable data object YourRules : Page

    @Serializable data object CleanupContext : Page

    @Serializable data object CustomPrompt : Page
}

/** The pages the bottom bar switches between. */
enum class Tab(val page: Page, val label: String, val icon: Int, val selectedIcon: Int) {
    Home(Page.Home, "Home", R.drawable.ic_home, R.drawable.ic_home_filled),
    History(Page.History, "History", R.drawable.ic_history, R.drawable.ic_history),
    Writing(Page.Writing, "Writing", R.drawable.ic_writing, R.drawable.ic_writing_filled),
    Vocabulary(
        Page.Vocabulary,
        "Vocabulary",
        R.drawable.ic_vocabulary,
        R.drawable.ic_vocabulary_filled,
    ),
    Settings(Page.Settings, "Settings", R.drawable.ic_settings, R.drawable.ic_settings_filled),
}

private val Page.isTab: Boolean
    get() = Tab.entries.any { it.page == this }

/** The room a tab's page leaves at its bottom for the bar drawn over it; 0 on other pages. */
internal val LocalTabBarHeight = compositionLocalOf { 0.dp }

private val TabBarHeight: Dp = 64.dp

private const val FADE_OUT_MILLIS = 90
private const val FADE_IN_MILLIS = 210

/**
 * Shows the last of [pages], sliding between them, over a bottom bar that leaves with the tabs.
 * Switching tabs fades instead, since neither is deeper than the other.
 */
@Composable
fun AppFrame(
    pages: List<Page>,
    onTab: (Page) -> Unit,
    onBack: () -> Unit,
    content: @Composable (Page) -> Unit,
) {
    val slide = MaterialTheme.motionScheme.defaultSpatialSpec<IntOffset>()
    // The page leaving is gone before the next one shows, so their text never overlaps.
    val enter = fadeIn(tween(FADE_IN_MILLIS, delayMillis = FADE_OUT_MILLIS))
    val exit = fadeOut(tween(FADE_OUT_MILLIS))
    fun open(from: Scene<Page>, to: Scene<Page>): ContentTransform =
        if (from.isTab && to.isTab) enter togetherWith exit
        else
            slideInHorizontally(slide) { it / 4 } + enter togetherWith
                slideOutHorizontally(slide) { -it / 8 } + exit
    fun close(from: Scene<Page>, to: Scene<Page>): ContentTransform =
        if (from.isTab && to.isTab) enter togetherWith exit
        else
            slideInHorizontally(slide) { -it / 8 } + enter togetherWith
                slideOutHorizontally(slide) { it / 4 } + exit
    Box(Modifier.fillMaxSize().background(MaterialTheme.colorScheme.surfaceContainer)) {
        NavDisplay(
            pages,
            onBack = onBack,
            transitionSpec = { open(initialState, targetState) },
            popTransitionSpec = { close(initialState, targetState) },
            predictivePopTransitionSpec = { close(initialState, targetState) },
        ) { page ->
            NavEntry(page, metadata = mapOf(IS_TAB to page.isTab)) {
                CompositionLocalProvider(
                    LocalTabBarHeight provides if (page.isTab) TabBarHeight else 0.dp,
                ) {
                    content(page)
                }
            }
        }
        AnimatedVisibility(
            pages.last().isTab,
            Modifier.align(Alignment.BottomCenter),
            enter = slideInVertically(slide) { it } + fadeIn(),
            exit = slideOutVertically(slide) { it } + fadeOut(),
        ) {
            ShortNavigationBar {
                Tab.entries.forEach { tab ->
                    val selected = tab.page == pages.last()
                    ShortNavigationBarItem(
                        selected,
                        { onTab(tab.page) },
                        icon = {
                            Icon(
                                painterResource(if (selected) tab.selectedIcon else tab.icon),
                                contentDescription = null,
                            )
                        },
                        label = { Text(tab.label) },
                    )
                }
            }
        }
    }
}

private const val IS_TAB = "isTab"

private val Scene<Page>.isTab: Boolean
    get() = entries.last().metadata[IS_TAB] == true

@PreviewLightDark
@Composable
internal fun TabsPreview() = SpeecherTheme {
    AppFrame(listOf(Page.Home, Page.History), {}, {}) { HistoryDeletedPreview() }
}
