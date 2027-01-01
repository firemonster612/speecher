package app.speecher.android.ui

import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.SizeTransform
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.scaleIn
import androidx.compose.animation.slideInVertically
import androidx.compose.animation.slideOutVertically
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Button
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.Icon
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.ModalBottomSheet
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.OutlinedTextFieldDefaults
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.lerp
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.text.lerp
import androidx.compose.ui.tooling.preview.PreviewLightDark
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.IntSize
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.lerp
import app.speecher.android.R
import app.speecher.android.history.HistorySettings
import app.speecher.android.provider.Provider
import app.speecher.android.provider.label
import app.speecher.android.provider.providerOrder
import app.speecher.protocol.GeminiModel

/** The steps dictation needs, in the order setup lists them. */
internal enum class SetupStep {
    Account,
    Microphone,
    Keyboard,
    Button,
}

/**
 * What the setup checklist needs to know. Each flag is one step; the first is done by an account or
 * by [ownServer], a speech server of the person's own or a cloud service they set up.
 * [sessionEnded] holds the signed-in providers whose sign-in was rejected during a dictation; they
 * still count as signed in here.
 */
data class SetupStatus(
    val signedIn: Set<Provider>,
    val microphoneGranted: Boolean,
    val keyboardEnabled: Boolean,
    val chipEnabled: Boolean,
    val sessionEnded: Set<Provider> = emptySet(),
    val ownServer: Boolean = false,
    /** What the Gemini account can clean up with; empty until it has said. */
    val geminiModels: List<GeminiModel> = emptyList(),
) {
    internal val finished: List<SetupStep>
        get() =
            SetupStep.entries.filter {
                when (it) {
                    SetupStep.Account -> signedIn.isNotEmpty() || ownServer
                    SetupStep.Microphone -> microphoneGranted
                    SetupStep.Keyboard -> keyboardEnabled
                    SetupStep.Button -> chipEnabled
                }
            }

    val complete: Boolean
        get() = finished.size == SetupStep.entries.size

    /** The signed-in providers whose sign-in still works. */
    val working: Set<Provider>
        get() = signedIn - sessionEnded
}

/**
 * First-run checklist: the four steps dictation needs, then Done. One step is open at a time, the
 * first unfinished one unless another is tapped. Each reads one [SetupStatus] flag, so the page
 * moves on as the app re-reads the system while it is open. Every other choice lives in Writing and
 * Settings.
 */
@Composable
fun Onboarding(
    status: SetupStatus,
    onSignIn: (Provider) -> Unit,
    onRequestMicrophone: () -> Unit,
    onOpenKeyboardSettings: () -> Unit,
    onOpenChipSettings: () -> Unit,
    onOpenAppInfo: () -> Unit,
    onFinish: () -> Unit,
    history: HistorySettings = HistorySettings(),
    onUseServer: () -> Unit = {},
    signingIn: Provider? = null,
    signInError: String? = null,
    onPasteCode: (String) -> Unit = {},
    onImport: () -> Unit = {},
) {
    val finished = status.finished
    // Forgotten when a step finishes or an account joins, so the page moves on to the next one.
    var chosen by rememberSaveable(finished, status.signedIn) { mutableStateOf<SetupStep?>(null) }
    // A waiting sign-in stays open even when another account already finished the step, since the
    // paste fallback is there.
    val open =
        chosen
            ?: SetupStep.Account.takeIf { signingIn != null }
            ?: SetupStep.entries.firstOrNull { it !in finished }
    SpeecherScreen(
        "Set up Speecher",
        onBack = null,
        bottomBar = { DoneBar(status.complete, onFinish) },
    ) {
        SetupProgress(finished.size)
        Column(
            Modifier.padding(horizontal = 16.dp, vertical = 8.dp),
            Arrangement.spacedBy(8.dp),
        ) {
            AccountStep(
                status,
                open,
                { chosen = it },
                signingIn,
                onSignIn,
                onUseServer,
                onPasteCode,
                onImport,
            )
            // Outside the step, so it shows whichever one is open.
            signInError?.let {
                Text(
                    it,
                    Modifier.padding(horizontal = 12.dp),
                    color = MaterialTheme.colorScheme.error,
                )
            }
            StepCard(
                SetupStep.Microphone,
                "Allow the microphone",
                "The keyboard can't ask for it, so Speecher asks here.",
                finished,
                open,
                { chosen = it },
                more = "Test",
                whenDone = { MicrophoneTestControls() },
            ) {
                StepButton("Allow", onRequestMicrophone)
            }
            StepCard(
                SetupStep.Keyboard,
                "Turn on the Speecher keyboard",
                "It only listens. You keep typing with your usual keyboard.",
                finished,
                open,
                { chosen = it },
            ) {
                StepButton("Open settings", onOpenKeyboardSettings)
            }
            StepCard(
                SetupStep.Button,
                "Turn on the dictation button",
                "Puts a dictation button on your keyboard. Speecher uses accessibility for this " +
                    "alone, unless you turn on Screen text or Screenshot in Writing.",
                finished,
                open,
                { chosen = it },
            ) {
                DictationButtonSteps(onOpenAppInfo, onOpenChipSettings)
            }
        }
        Note(
            "Insert refined sends the text around your cursor to your provider. Change that in " +
                "Writing. ChatGPT cleans up at Fast speed. Change that in Settings.",
        )
        Note(firstRunKeeps(history))
    }
}

@Composable
private fun SetupProgress(done: Int) {
    val total = SetupStep.entries.size
    val progress by
        animateFloatAsState(
            done / total.toFloat(),
            MaterialTheme.motionScheme.slowSpatialSpec(),
        )
    Row(
        Modifier.padding(horizontal = 28.dp, vertical = 8.dp),
        Arrangement.spacedBy(16.dp),
        Alignment.CenterVertically,
    ) {
        LinearProgressIndicator({ progress }, Modifier.weight(1f))
        Text("$done of $total done", style = MaterialTheme.typography.labelLarge)
    }
}

/** Done, which slides in once every step is. */
@Composable
private fun DoneBar(complete: Boolean, onFinish: () -> Unit) {
    val slide = MaterialTheme.motionScheme.defaultSpatialSpec<IntOffset>()
    val fade = MaterialTheme.motionScheme.defaultEffectsSpec<Float>()
    AnimatedVisibility(
        complete,
        enter = slideInVertically(slide) { it } + fadeIn(fade),
        exit = slideOutVertically(slide) { it } + fadeOut(fade),
    ) {
        BottomActions { Button(onFinish, Modifier.weight(1f)) { Text("Done") } }
    }
}

/**
 * Sign-in is one step, not one per provider: any account is enough to finish setup, so the step is
 * done the moment one connects and the other is offered as an optional extra. A speech server of
 * the person's own does without an account, so it is done by that too.
 */
@Composable
private fun AccountStep(
    status: SetupStatus,
    open: SetupStep?,
    onOpen: (SetupStep?) -> Unit,
    signingIn: Provider?,
    onSignIn: (Provider) -> Unit,
    onUseServer: () -> Unit,
    onPasteCode: (String) -> Unit,
    onImport: () -> Unit,
) {
    val serverOnly = status.ownServer && status.signedIn.isEmpty()
    val remaining = providerOrder.filter { it !in status.signedIn }
    val importAccount: @Composable () -> Unit = {
        TextButton(onImport, Modifier.fillMaxWidth()) { Text("Import CLI Proxy API account") }
    }
    val waiting: @Composable ColumnScope.() -> Unit = {
        Reveal(signingIn) {
            Text(
                "Waiting for ${it.label}",
                Modifier.padding(vertical = 8.dp),
                style = MaterialTheme.typography.titleSmall,
            )
            PasteCode(onPasteCode)
        }
    }
    StepCard(
        SetupStep.Account,
        if (serverOnly) "Transcribe without an account" else "Sign in to one account",
        if (serverOnly) "Speecher transcribes with the speech service you set up."
        else "Speecher transcribes with your own ChatGPT, Claude or Gemini account. One is enough.",
        status.finished,
        open,
        onOpen,
        more = if (remaining.isEmpty()) null else "Add account",
        whenDone = {
            remaining.forEach { provider ->
                FilledTonalButton({ onSignIn(provider) }, Modifier.fillMaxWidth()) {
                    Text("Add ${provider.label} for a choice of provider")
                }
            }
            importAccount()
            waiting()
        },
    ) {
        remaining.forEach { provider ->
            StepButton("Sign in to ${provider.label}") { onSignIn(provider) }
        }
        importAccount()
        TextButton(onUseServer, Modifier.fillMaxWidth()) { Text("Or use your own speech server") }
        waiting()
    }
}

/**
 * Android blocks accessibility for sideloaded apps until the user allows restricted settings on the
 * app's info page, and that menu item only appears after Android has refused to turn the service on
 * once, so the steps start in Accessibility. They stay folded until asked for, since a Play Store
 * install never needs them. Success shows up through the chipEnabled poll; nothing here reads the
 * state.
 */
@Composable
private fun ColumnScope.DictationButtonSteps(
    onOpenAppInfo: () -> Unit,
    onOpenChipSettings: () -> Unit,
) {
    var shown by rememberSaveable { mutableStateOf(false) }
    StepButton("Open accessibility settings", onOpenChipSettings)
    TextButton({ shown = !shown }, Modifier.fillMaxWidth()) {
        Text(if (shown) "Hide steps" else "Android blocked it? Show steps")
    }
    Reveal(shown) {
        BlockedStep(
            "a",
            "In Accessibility, find Speecher dictation button. Android marks it as restricted.",
        )
        BlockedStep(
            "b",
            "Tap its greyed-out row. Android says it's blocked. Close that message.",
        ) {
            BlockedRowIllustration()
        }
        BlockedStep(
            "c",
            "Open App info, tap the three-dot menu, then Allow restricted settings.",
        ) {
            AllowRestrictedIllustration()
            FilledTonalButton(onOpenAppInfo) { Text("Open app info") }
        }
        BlockedStep("d", "Go back to Accessibility and turn Speecher dictation button on.")
    }
}

/** One of the steps past Android's block, with what helps to do it below its [text]. */
@Composable
private fun BlockedStep(
    letter: String,
    text: String,
    content: @Composable ColumnScope.() -> Unit = {},
) {
    Row(Modifier.padding(vertical = 6.dp), Arrangement.spacedBy(12.dp)) {
        Text(
            letter,
            style = MaterialTheme.typography.titleSmall,
            color = MaterialTheme.colorScheme.primary,
        )
        Column(Modifier.weight(1f), Arrangement.spacedBy(8.dp)) {
            Text(text, style = MaterialTheme.typography.bodyMedium)
            content()
        }
    }
}

/**
 * What a browser sign-in will look like, shown before the browser opens so the paste fallback is on
 * screen before anyone needs it.
 */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun SignInStepsSheet(provider: Provider, onOpen: () -> Unit, onDismiss: () -> Unit) {
    ModalBottomSheet(onDismiss, sheetState = rememberFullSheetState()) {
        SignInSteps(provider, onOpen, onDismiss)
    }
}

@Composable
internal fun SignInSteps(provider: Provider, onOpen: () -> Unit, onCancel: () -> Unit) {
    Column(
        Modifier.verticalScroll(rememberScrollState()).padding(bottom = 16.dp),
        Arrangement.spacedBy(16.dp),
    ) {
        SheetTitle("Sign in to ${provider.label}")
        Text(
            "A browser opens to ${provider.label}'s sign-in page and brings you back when you're " +
                "done. If it doesn't, long-press its address bar, copy the link (it starts with " +
                "http://localhost) and paste it in Speecher.",
            Modifier.padding(horizontal = 16.dp),
        )
        // Shown before the button that asks for the notification permission.
        Text(
            "A \"Signing in\" notification keeps Speecher running while the browser is open.",
            Modifier.padding(horizontal = 16.dp),
            style = MaterialTheme.typography.bodyMedium,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
        SheetActions(
            canConfirm = true,
            onCancel,
            confirm = "Open ${provider.label} sign-in",
            onConfirm = onOpen,
        )
    }
}

/**
 * A step of the checklist. The [open] one is a prominent card with its [action]; the rest are
 * compact rows, ticked once [finished]. An unfinished step opens when tapped, and a finished one
 * does if it has [more] to offer, which [whenDone] shows.
 */
@Composable
private fun StepCard(
    step: SetupStep,
    title: String,
    description: String,
    finished: List<SetupStep>,
    open: SetupStep?,
    onOpen: (SetupStep?) -> Unit,
    more: String? = null,
    whenDone: @Composable ColumnScope.() -> Unit = {},
    action: @Composable ColumnScope.() -> Unit,
) {
    val done = step in finished
    val isOpen = step == open
    val colors = MaterialTheme.colorScheme
    val type = MaterialTheme.typography
    val fade = MaterialTheme.motionScheme.defaultEffectsSpec<Float>()
    val size = MaterialTheme.motionScheme.defaultEffectsSpec<IntSize>()
    // The card's colour, corners and title all follow this one value as it opens and closes.
    val openness by animateFloatAsState(if (isOpen) 1f else 0f, fade)
    Surface(
        shape = RoundedCornerShape(lerp(16.dp, 28.dp, openness)),
        color = lerp(colors.surfaceContainerHigh, colors.surfaceBright, openness),
    ) {
        Column {
            val canToggle = if (done) more != null else !isOpen
            Row(
                Modifier.fillMaxWidth()
                    .then(
                        if (canToggle) Modifier.clickable { onOpen(step.takeIf { !isOpen }) }
                        else Modifier,
                    )
                    .padding(16.dp),
                Arrangement.spacedBy(16.dp),
                Alignment.CenterVertically,
            ) {
                StepMarker(step.ordinal + 1, title, done, isOpen)
                Text(
                    title,
                    Modifier.weight(1f),
                    style = lerp(type.titleMedium, type.titleLarge, openness),
                    color = lerp(colors.onSurfaceVariant, colors.onSurface, openness),
                )
                if (done && !isOpen && more != null) {
                    Text(more, style = type.labelLarge, color = colors.primary)
                }
            }
            // Null while closed. A step that finishes closes with its action still in place.
            AnimatedContent(
                if (isOpen) done else null,
                transitionSpec = {
                    fadeIn(fade) togetherWith fadeOut(fade) using SizeTransform { _, _ -> size }
                },
            ) { shown ->
                if (shown == null) Spacer(Modifier.fillMaxWidth())
                else
                    Column(
                        Modifier.fillMaxWidth().padding(start = 16.dp, end = 16.dp, bottom = 16.dp),
                    ) {
                        Text(
                            description,
                            Modifier.padding(bottom = 16.dp),
                            color = colors.onSurfaceVariant,
                        )
                        if (shown) whenDone() else action()
                    }
            }
        }
    }
}

/** A step's number, which a tick springs in over once it is [done]. */
@Composable
private fun StepMarker(number: Int, title: String, done: Boolean, open: Boolean) {
    val colors = MaterialTheme.colorScheme
    val spring = MaterialTheme.motionScheme.defaultSpatialSpec<Float>()
    val fade = MaterialTheme.motionScheme.defaultEffectsSpec<Float>()
    AnimatedContent(
        done,
        transitionSpec = { scaleIn(spring) + fadeIn(fade) togetherWith fadeOut(fade) },
    ) { ticked ->
        val circle = Modifier.size(32.dp)
        Box(
            when {
                ticked -> circle.background(colors.primary, CircleShape)
                open -> circle.background(colors.primaryContainer, CircleShape)
                else -> circle.border(1.5.dp, colors.outline, CircleShape)
            },
            Alignment.Center,
        ) {
            if (ticked) {
                Icon(
                    painterResource(R.drawable.ic_check),
                    contentDescription = "$title done",
                    Modifier.size(20.dp),
                    tint = colors.onPrimary,
                )
            } else {
                Text(
                    "$number",
                    style = MaterialTheme.typography.labelLarge,
                    color = if (open) colors.onPrimaryContainer else colors.onSurfaceVariant,
                )
            }
        }
    }
}

@Composable
private fun StepButton(text: String, onClick: () -> Unit) {
    Button(onClick, Modifier.fillMaxWidth()) { Text(text) }
}

/** A field to try the dictation button on. Its text is thrown away. */
@Composable
internal fun PracticeField(modifier: Modifier = Modifier) {
    var text by rememberSaveable { mutableStateOf("") }
    OutlinedTextField(
        text,
        { text = it },
        modifier.fillMaxWidth(),
        placeholder = { Text("Tap here, then tap the dictation button") },
        minLines = 3,
        shape = MaterialTheme.shapes.large,
        colors =
            OutlinedTextFieldDefaults.colors(
                focusedContainerColor = MaterialTheme.colorScheme.surfaceBright,
                unfocusedContainerColor = MaterialTheme.colorScheme.surfaceBright,
            ),
    )
}

@Composable
private fun OnboardingPreview(status: SetupStatus, signingIn: Provider? = null) = SpeecherTheme {
    Onboarding(status, {}, {}, {}, {}, {}, {}, signingIn = signingIn)
}

@PreviewLightDark
@Composable
internal fun SignInStepsPreview() = SpeecherTheme {
    Surface { SignInSteps(Provider.ChatGpt, {}, {}) }
}

@PreviewLightDark
@Composable
internal fun OnboardingFreshPreview() =
    OnboardingPreview(SetupStatus(emptySet(), false, false, false))

@PreviewLightDark
@Composable
internal fun OnboardingSigningInPreview() =
    OnboardingPreview(SetupStatus(emptySet(), false, false, false), Provider.Claude)

@PreviewLightDark
@Composable
internal fun OnboardingPartwayPreview() =
    OnboardingPreview(SetupStatus(setOf(Provider.Claude), true, true, false))

@PreviewLightDark
@Composable
internal fun OnboardingDonePreview() =
    OnboardingPreview(SetupStatus(Provider.entries.toSet(), true, true, true))

@PreviewLightDark
@Composable
internal fun OnboardingServerPreview() =
    OnboardingPreview(SetupStatus(emptySet(), true, true, true, ownServer = true))
