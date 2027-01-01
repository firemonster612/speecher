package app.speecher.android.ui

import android.icu.text.ListFormatter
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.Button
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.tooling.preview.PreviewLightDark
import androidx.compose.ui.unit.dp
import app.speecher.android.BuildConfig
import app.speecher.android.R
import app.speecher.android.provider.Provider
import app.speecher.android.provider.SpeechProvider
import app.speecher.android.provider.chatGptSpeechModels
import app.speecher.android.provider.label
import app.speecher.android.provider.providerOrder
import app.speecher.android.provider.refinementModels
import app.speecher.android.provider.resolveSignedIn
import app.speecher.android.provider.resolveSpeech
import app.speecher.android.settings.SpeecherSettings
import app.speecher.android.update.UpdateState
import app.speecher.android.update.versionDisplay
import app.speecher.protocol.GeminiModel
import app.speecher.protocol.SpeechEndpoint
import app.speecher.protocol.geminiModelRequest
import java.text.NumberFormat
import java.util.Locale

// The Settings tab: what dictation runs on, how it behaves on the phone, then the app itself. Each
// row shows its current value and opens the page that changes it. And the Accounts page.

@Composable
fun SettingsHome(
    settings: SpeecherSettings,
    status: SetupStatus,
    updateState: UpdateState,
    onOpen: (Page) -> Unit,
    onImportFromComputer: () -> Unit,
    snackbarHost: @Composable () -> Unit = {},
) {
    SpeecherScreen("Settings", onBack = null, snackbarHost = snackbarHost) {
        RowGroup("Services") {
            SettingRow(
                "Accounts",
                accountsSummary(status),
                leading = {
                    RowIcon(
                        R.drawable.ic_account,
                        if (status.needsSignIn) IconTone.Error else IconTone.Primary,
                    )
                },
            ) {
                onOpen(Page.Accounts())
            }
            SettingRow(
                "Speech to text",
                transcriptionSummary(settings, status.signedIn, status.sessionEnded),
                leading = { RowIcon(R.drawable.ic_speech) },
            ) {
                onOpen(Page.Speech)
            }
            SettingRow(
                "Cleanup model",
                refinementSummary(settings, status),
                leading = { RowIcon(R.drawable.ic_cleanup) },
            ) {
                onOpen(Page.Cleanup)
            }
        }
        RowGroup("Dictating") {
            SettingRow(
                "Dictation panel",
                panelSummary(settings),
                leading = { RowIcon(R.drawable.ic_keyboard, IconTone.Tertiary) },
            ) {
                onOpen(Page.Panel)
            }
            SettingRow(
                "Dictation button",
                when {
                    !status.chipEnabled -> "Off"
                    settings.chipDockOnMic -> "On the keyboard's mic key"
                    settings.chipOffsetX == null -> "In its default place"
                    else -> "In a place you chose"
                },
                leading = { RowIcon(R.drawable.ic_button, IconTone.Tertiary) },
            ) {
                onOpen(Page.Button)
            }
            SettingRow(
                "Sound and microphone",
                if (settings.pauseMedia) "Pauses media while you dictate"
                else "Media plays while you dictate",
                leading = { RowIcon(R.drawable.ic_audio, IconTone.Tertiary) },
            ) {
                onOpen(Page.Audio)
            }
        }
        RowGroup("Speecher") {
            SettingRow(
                "Privacy and data",
                keepsSummary(settings.history),
                leading = { RowIcon(R.drawable.ic_privacy, IconTone.Secondary) },
            ) {
                onOpen(Page.Privacy)
            }
            SettingRow(
                "Import from computer",
                "Scan the code Speecher shows under General on your computer.",
                leading = { RowIcon(R.drawable.ic_scan, IconTone.Secondary) },
                onClick = onImportFromComputer,
            )
            SettingRow(
                "Setup assistant",
                "Go through the first-run steps again.",
                leading = { RowIcon(R.drawable.ic_checklist, IconTone.Secondary) },
            ) {
                onOpen(Page.Setup)
            }
            SettingRow(
                "About and updates",
                updateState.update?.let(::availableText)
                    ?: "Speecher ${versionDisplay(BuildConfig.VERSION_NAME)}",
                leading = { RowIcon(R.drawable.ic_info, IconTone.Secondary) },
            ) {
                onOpen(Page.About)
            }
        }
    }
}

/** Dictation has no account to run on, or one whose session ended. */
private val SetupStatus.needsSignIn: Boolean
    get() = sessionEnded.isNotEmpty() || (signedIn.isEmpty() && !ownServer)

private fun accountsSummary(status: SetupStatus): String =
    if (status.signedIn.isEmpty()) "Not signed in"
    else
        ListFormatter.getInstance(Locale.ENGLISH)
            .format(
                providerOrder
                    .filter { it in status.signedIn }
                    .map { it.accountLabel(status.sessionEnded) },
            )

/** ChatGPT, Claude and Gemini: whether each is signed in, and the buttons that change it. */
@Composable
fun AccountsPage(
    status: SetupStatus,
    onSignIn: (Provider) -> Unit,
    onSignOut: (Provider) -> Unit,
    onBack: () -> Unit,
    signingIn: Provider? = null,
    signInError: String? = null,
    onPasteCode: (String) -> Unit = {},
    onImport: () -> Unit = {},
) {
    SpeecherScreen("Accounts", onBack) {
        Note(
            "Speecher transcribes with your own ChatGPT, Claude or Gemini account. One is enough.",
        )
        signInError?.let {
            Text(
                it,
                Modifier.padding(horizontal = 28.dp, vertical = 8.dp),
                color = MaterialTheme.colorScheme.error,
            )
        }
        RowGroup {
            providerOrder.forEach { provider ->
                val signedIn = provider in status.signedIn
                val ended = signedIn && provider in status.sessionEnded
                SettingRow(
                    provider.label,
                    when {
                        ended -> "Session ended"
                        signedIn -> "Signed in"
                        else -> "Signed out"
                    },
                    leading = {
                        RowIcon(
                            if (signedIn && !ended) R.drawable.ic_check else R.drawable.ic_account,
                            if (ended) IconTone.Error
                            else if (signedIn) IconTone.Primary else IconTone.Secondary,
                        )
                    },
                    trailing = {
                        Row(horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                            if (signedIn) TextButton({ onSignOut(provider) }) { Text("Sign out") }
                            if (!signedIn || ended)
                                Button({ onSignIn(provider) }) { Text("Sign in") }
                        }
                    },
                )
            }
            Reveal(signingIn) { provider ->
                SettingRow(
                    "Waiting for ${provider.label}",
                    supportingContent = { PasteCode(onPasteCode) },
                )
            }
        }
        RowGroup {
            SettingRow(
                "Import CLI Proxy API account",
                leading = { RowIcon(R.drawable.ic_import_file, IconTone.Secondary) },
                onClick = onImport,
            )
        }
    }
}

/** "1 term", "2,300 terms". */
internal fun count(n: Int, one: String, many: String) =
    "${NumberFormat.getIntegerInstance().format(n)} ${if (n == 1) one else many}"

/** The provider dictation will use, as the pickers show it, or null with no account. */
internal fun shownProvider(preferred: Provider, signedIn: Set<Provider>): Provider? =
    resolveSignedIn(preferred, signedIn).takeIf { it in signedIn }

/** The provider's name, marked when its session ended, for the summaries that name an account. */
internal fun Provider.accountLabel(sessionEnded: Set<Provider>): String =
    if (this in sessionEnded) "$label (session ended)" else label

private fun transcriptionSummary(
    settings: SpeecherSettings,
    signedIn: Set<Provider>,
    sessionEnded: Set<Provider>,
): String {
    val provider = settings.transcriptionProvider
    val account = provider.account ?: return provider.label
    val shown = shownProvider(account, signedIn) ?: return "Not signed in"
    val model = chatGptSpeechModels[resolveSpeech(provider, signedIn)]
    return listOfNotNull(shown.accountLabel(sessionEnded), model).joinToString()
}

private fun refinementSummary(settings: SpeecherSettings, status: SetupStatus): String {
    if (!settings.refinementEnabled) return "Off"
    val provider =
        shownProvider(settings.refinementProvider.account, status.signedIn)
            ?: return "Not signed in"
    val model = settings.refinementModel(provider, status.geminiModels)
    val name = provider.refinementModels(status.geminiModels)[model] ?: model
    return "${provider.accountLabel(status.sessionEnded)}, $name"
}

/** The model id [provider] cleans up with, which for Gemini depends on what the account has. */
internal fun SpeecherSettings.refinementModel(
    provider: Provider,
    geminiModels: List<GeminiModel>,
): String {
    val chosen = refinement(provider).model
    return if (provider == Provider.Gemini) geminiModelRequest(chosen, geminiModels).id else chosen
}

private fun panelSummary(settings: SpeecherSettings): String =
    "${settings.panelSize.label} panel" +
        if (settings.refinementEnabled) ", ${settings.buttonLayout.label}" else ""

/**
 * Shown the whole time a sign-in waits, so anyone back from a browser that didn't return them finds
 * the fallback without looking for it.
 */
@Composable
internal fun PasteCode(onPasteCode: (String) -> Unit, modifier: Modifier = Modifier) {
    var code by rememberSaveable { mutableStateOf("") }
    Column(modifier, Arrangement.spacedBy(8.dp)) {
        Text(
            "If the browser didn't bring you back, copy its address bar (it starts with " +
                "http://localhost) and paste it here.",
            style = MaterialTheme.typography.bodyMedium,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
        OutlinedTextField(
            code,
            { code = it },
            Modifier.fillMaxWidth(),
            label = { Text("Pasted link or code") },
            singleLine = true,
        )
        FilledTonalButton(
            { onPasteCode(code) },
            Modifier.align(Alignment.End),
            enabled = code.isNotBlank(),
        ) {
            Text("Continue")
        }
    }
}

@Composable
private fun SettingsPreview(settings: SpeecherSettings, status: SetupStatus) = SpeecherTheme {
    SettingsHome(settings, status, UpdateState.Idle, {}, {})
}

internal val previewReady = SetupStatus(Provider.entries.toSet(), true, true, true)

@PreviewLightDark
@Composable
internal fun SettingsPreview() = SettingsPreview(SpeecherSettings(), previewReady)

@PreviewLightDark
@Composable
internal fun SettingsSignedOutPreview() =
    SettingsPreview(SpeecherSettings(), SetupStatus(emptySet(), true, true, false))

/** Transcribing with a server on the home network, no account. */
internal val previewServerSettings =
    SpeecherSettings(
        transcriptionProvider = SpeechProvider.Endpoint,
        speechEndpoint = SpeechEndpoint("http://192.168.1.20:8080", "/inference", "whisper-1"),
    )

@PreviewLightDark
@Composable
internal fun SettingsServerPreview() =
    SettingsPreview(
        previewServerSettings,
        SetupStatus(emptySet(), true, true, true, ownServer = true),
    )

@PreviewLightDark
@Composable
internal fun AccountsPreview() = SpeecherTheme {
    AccountsPage(
        SetupStatus(setOf(Provider.Claude), true, true, true, setOf(Provider.Claude)),
        {},
        {},
        {},
        signingIn = Provider.Claude,
    )
}
