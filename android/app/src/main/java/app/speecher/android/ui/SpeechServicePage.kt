package app.speecher.android.ui

import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.tooling.preview.PreviewLightDark
import app.speecher.android.R
import app.speecher.android.auth.ApiKey
import app.speecher.android.provider.SpeechProvider
import app.speecher.android.settings.SpeecherSettings
import app.speecher.android.sharedHttp
import app.speecher.protocol.CloudSpeechChoice
import app.speecher.protocol.CloudSpeechService
import app.speecher.protocol.EndpointCheck
import app.speecher.protocol.checkCloudSpeechService
import app.speecher.protocol.cloudAddressRefusal
import app.speecher.protocol.cloudSpeechProblem
import app.speecher.protocol.cloudSpeechService
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

/**
 * One cloud speech [service]: its key, address and model, a test of its connection, and whether
 * dictation uses it. [savedKey] is the key as the page opens; a change to it is saved as it is
 * typed, then [onKeyChange] is told. [tested] is a verdict to open with, for previews.
 */
@Composable
fun SpeechServicePage(
    service: CloudSpeechService,
    settings: SpeecherSettings,
    savedKey: String,
    onChange: (SpeecherSettings) -> Unit,
    onKeyChange: () -> Unit,
    onOpenLink: (url: String) -> Unit,
    onRemove: () -> Unit,
    onBack: () -> Unit,
    tested: EndpointCheck? = null,
) {
    val provider = SpeechProvider.Cloud(service)
    val choice = settings.cloudSpeech(service)
    var key by remember { mutableStateOf(savedKey) }
    // The verdict on this key and address; changing either makes it stale.
    var check by remember(key, choice.address) { mutableStateOf(tested) }
    var removing by rememberSaveable { mutableStateOf(false) }
    val inUse = settings.transcriptionProvider == provider

    SpeecherScreen(
        service.label,
        onBack,
        bottomBar = {
            BottomActions {
                Button(
                    {
                        onChange(settings.copy(transcriptionProvider = provider))
                        onBack()
                    },
                    Modifier.weight(1f),
                    enabled = !inUse && cloudSpeechProblem(service, choice, key) == null,
                ) {
                    Text(if (inUse) "Used for dictation" else "Use for dictation")
                }
            }
        },
    ) {
        RowGroup {
            FormRow {
                ApiKeyField(ApiKey.CloudSpeech(service), key, optional = false) {
                    key = it
                    onKeyChange()
                }
                TextButton({ onOpenLink(service.keyUrl) }) { Text("Get a key") }
                val refusal = choice.address.takeIf(String::isNotBlank)?.let(::cloudAddressRefusal)
                EndpointField(
                    "Address",
                    refusal
                        ?: if (service.needsAddress) "Such as ${service.addressExample}"
                        else
                            "For a regional host. Leave empty to use " +
                                "${service.baseUrl.removePrefix("https://")}.",
                    choice.address,
                    isError = refusal != null,
                ) {
                    onChange(settings.withCloudSpeech(service, choice.copy(address = it)))
                }
            }
            if (service.models.isNotEmpty()) {
                // What the service itself lists, once a test asked it, as on the desktop.
                val listed = check?.models.orEmpty().associateWith { service.models[it] ?: it }
                FormRow {
                    ModelField(
                        listed.ifEmpty { service.models },
                        choice.model.ifEmpty { service.defaultModel },
                        service.defaultModel,
                    ) {
                        val model = if (it == service.defaultModel) "" else it
                        onChange(settings.withCloudSpeech(service, choice.copy(model = model)))
                    }
                }
            }
            FormRow { ConnectionTest(service, choice, key, check) { check = it } }
        }
        if (inUse || key.isNotEmpty()) {
            RowGroup {
                SettingRow(
                    "Remove service",
                    leading = { RowIcon(R.drawable.ic_delete, IconTone.Error) },
                    trailing = {},
                ) {
                    removing = true
                }
            }
        }
    }

    if (removing) {
        AlertDialog(
            { removing = false },
            confirmButton = {
                TextButton({
                    removing = false
                    onRemove()
                }) {
                    Text("Remove")
                }
            },
            dismissButton = { TextButton({ removing = false }) { Text("Cancel") } },
            title = { Text("Remove ${service.label}?") },
            text = { Text("Its API key is deleted from this phone.") },
        )
    }
}

/** Tests the connection and shows the last [check], which a finished test reports to [onCheck]. */
@Composable
private fun ColumnScope.ConnectionTest(
    service: CloudSpeechService,
    choice: CloudSpeechChoice,
    key: String,
    check: EndpointCheck?,
    onCheck: (EndpointCheck) -> Unit,
) {
    // A test of another key or address no longer counts, whenever it ends.
    var checking by remember(key, choice.address) { mutableStateOf(false) }
    val scope = rememberCoroutineScope()
    val colors = MaterialTheme.colorScheme
    FilledTonalButton(
        {
            checking = true
            scope.launch {
                val result =
                    withContext(Dispatchers.IO) {
                        checkCloudSpeechService(sharedHttp, service, choice, key)
                    }
                checking = false
                onCheck(result)
            }
        },
        enabled = !checking,
    ) {
        Text("Test connection")
    }
    val status =
        when {
            checking -> "Checking…"
            check != null -> check.message
            service.checkPath == null -> "Sends a moment of silence to check the key."
            else -> null
        }
    val failed = !checking && check?.ok == false
    Reveal(status) { StatusText(it, if (failed) colors.error else colors.onSurfaceVariant) }
}

@Composable
private fun SpeechServicePreview(
    id: String,
    key: String = "",
    choice: CloudSpeechChoice = CloudSpeechChoice(),
    inUse: Boolean = false,
    tested: EndpointCheck? = null,
) = SpeecherTheme {
    val service = cloudSpeechService(id)!!
    var settings by remember {
        mutableStateOf(
            SpeecherSettings().withCloudSpeech(service, choice).let {
                if (inUse) it.copy(transcriptionProvider = SpeechProvider.Cloud(service)) else it
            },
        )
    }
    SpeechServicePage(service, settings, key, { settings = it }, {}, {}, {}, {}, tested)
}

@PreviewLightDark @Composable internal fun SpeechServiceNewPreview() = SpeechServicePreview("groq")

@PreviewLightDark
@Composable
internal fun SpeechServiceInUsePreview() =
    SpeechServicePreview(
        "groq",
        "gsk_preview",
        inUse = true,
        tested =
            EndpointCheck(
                true,
                "Connected. Models available: 2.",
                listOf("whisper-large-v3", "whisper-large-v3-turbo"),
            ),
    )

@PreviewLightDark
@Composable
internal fun SpeechServiceKeyRefusedPreview() =
    SpeechServicePreview(
        "elevenlabs",
        "preview",
        tested = EndpointCheck(false, "ElevenLabs refused the API key (HTTP 401)."),
    )

/** An Azure service, whose address can't be used. */
@PreviewLightDark
@Composable
internal fun SpeechServiceAddressPreview() =
    SpeechServicePreview(
        "azure-speech",
        "preview",
        CloudSpeechChoice("http://mine.cognitiveservices.azure.com"),
    )
