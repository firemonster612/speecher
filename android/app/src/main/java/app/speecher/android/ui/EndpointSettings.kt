package app.speecher.android.ui

import androidx.activity.compose.LocalActivity
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.text.input.TextFieldState
import androidx.compose.foundation.text.input.TextObfuscationMode
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.ExposedDropdownMenu
import androidx.compose.material3.ExposedDropdownMenuAnchorType
import androidx.compose.material3.ExposedDropdownMenuBox
import androidx.compose.material3.ExposedDropdownMenuDefaults
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.ListItem
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedSecureTextField
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.runtime.snapshotFlow
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.semantics.editableText
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.unit.dp
import app.speecher.android.KEY_NEEDS_LOCAL_NETWORK
import app.speecher.android.auth.ApiKey
import app.speecher.android.auth.TokenStore
import app.speecher.android.exposesApiKey
import app.speecher.android.keyedEndpointHttp
import app.speecher.android.mayUseLocalNetwork
import app.speecher.android.onLocalNetwork
import app.speecher.android.settings.SpeecherSettings
import app.speecher.android.sharedHttp
import app.speecher.protocol.EndpointCheck
import app.speecher.protocol.checkSpeechEndpoint
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.drop
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

/**
 * The speech Custom Endpoint's server, path, key and model, and a test of its connection that lists
 * the server's models. A test that finds models while none is set picks the first, as on the
 * desktop. Testing a server on the local network first asks Android to let Speecher reach it, and a
 * key goes over plain http only to such a server.
 */
@Composable
internal fun SpeechEndpointSettings(
    settings: SpeecherSettings,
    onChange: (SpeecherSettings) -> Unit,
) {
    val endpoint = settings.speechEndpoint
    val latest by rememberUpdatedState(settings)
    val context = LocalContext.current
    val activity = LocalActivity.current
    val store = remember(context) { TokenStore(context) }
    var key by remember { mutableStateOf(store.apiKey(ApiKey.SpeechEndpoint)) }
    // The verdict on this server and key; changing either makes it stale.
    var check by remember(endpoint.server, key) { mutableStateOf<EndpointCheck?>(null) }
    var checking by remember(endpoint.server, key) { mutableStateOf(false) }
    var localNetworkRefused by remember(endpoint.server) { mutableStateOf(false) }
    val scope = rememberCoroutineScope()
    fun test() {
        checking = true
        localNetworkRefused = false
        scope.launch {
            val result =
                withContext(Dispatchers.IO) {
                    if (exposesApiKey(endpoint.server, key))
                        EndpointCheck(false, KEY_NEEDS_LOCAL_NETWORK)
                    else
                        checkSpeechEndpoint(
                            keyedEndpointHttp(sharedHttp, endpoint.server, key),
                            endpoint,
                            key,
                        )
                }
            check = result
            checking = false
            val now = latest.speechEndpoint
            if (now.server == endpoint.server && now.model.isEmpty() && result.models.isNotEmpty())
                onChange(latest.copy(speechEndpoint = now.copy(model = result.models.first())))
        }
    }
    val localNetwork =
        rememberLauncherForActivityResult(ActivityResultContracts.RequestPermission()) { granted ->
            if (granted) test() else localNetworkRefused = true
        }
    Section("Custom Endpoint")
    EndpointField(
        "Server URL",
        "Any server with an OpenAI-style audio transcriptions API.",
        endpoint.baseUrl,
        KeyboardType.Uri,
    ) {
        onChange(settings.copy(speechEndpoint = endpoint.copy(baseUrl = it)))
    }
    EndpointField("Path", "whisper.cpp uses /inference.", endpoint.path, KeyboardType.Uri) {
        onChange(settings.copy(speechEndpoint = endpoint.copy(path = it)))
    }
    ApiKeyField(ApiKey.SpeechEndpoint, key) { key = it }
    ModelField(endpoint.model, check?.models.orEmpty()) {
        onChange(settings.copy(speechEndpoint = endpoint.copy(model = it)))
    }
    val verdict =
        when {
            checking -> "Checking…"
            localNetworkRefused -> LOCAL_NETWORK_REFUSED
            else -> check?.message ?: "Not tested yet."
        }
    ConnectionTest(verdict) {
        checking = true
        scope.launch {
            val local = withContext(Dispatchers.IO) { onLocalNetwork(endpoint.server) }
            val allowed =
                !local || activity?.mayUseLocalNetwork(localNetwork, localNetworkRefused) ?: true
            if (allowed) test() else checking = false
        }
    }
}

private const val LOCAL_NETWORK_REFUSED =
    "Speecher can't reach your network. Test again and allow Speecher to find nearby devices. If " +
        "Android no longer asks, Test connection opens Speecher's settings, where Nearby devices " +
        "is under Permissions."

/** A one-line field under its [title] and what it is for. */
@Composable
private fun EndpointField(
    title: String,
    description: String,
    value: String,
    keyboard: KeyboardType,
    onValueChange: (String) -> Unit,
) {
    Column(Modifier.padding(horizontal = 16.dp, vertical = 8.dp)) {
        FieldHeading(title, description)
        OutlinedTextField(
            value,
            onValueChange,
            Modifier.fillMaxWidth(),
            singleLine = true,
            keyboardOptions = KeyboardOptions(autoCorrectEnabled = false, keyboardType = keyboard),
        )
    }
}

@Composable
private fun FieldHeading(title: String, description: String) {
    Text(title, style = MaterialTheme.typography.bodyLarge)
    Text(
        description,
        style = MaterialTheme.typography.bodyMedium,
        color = MaterialTheme.colorScheme.onSurfaceVariant,
    )
}

/**
 * An optional key for a server or an API, saved encrypted in [slot] as it is typed, or cleared when
 * emptied. A key that could not be saved says so.
 */
@Composable
internal fun ApiKeyField(slot: ApiKey, key: String, onKeyChange: (String) -> Unit) {
    val context = LocalContext.current
    val store = remember(context) { TokenStore(context) }
    var saveFailed by remember { mutableStateOf(false) }
    // Not rememberTextFieldState, which would put the key in the saved instance state.
    val field = remember { TextFieldState(key) }
    val keyChanged by rememberUpdatedState(onKeyChange)
    LaunchedEffect(field, slot) {
        snapshotFlow { field.text.toString() }
            .drop(1)
            .collect {
                saveFailed = runCatching { store.saveApiKey(slot, it) }.isFailure
                keyChanged(it)
            }
    }
    Column(Modifier.padding(horizontal = 16.dp, vertical = 8.dp)) {
        FieldHeading("API key", "Optional. Stored encrypted on this phone.")
        OutlinedSecureTextField(
            field,
            // The field itself hands accessibility services the key; they get what it shows.
            Modifier.fillMaxWidth().semantics {
                editableText = AnnotatedString("•".repeat(field.text.length))
            },
            textObfuscationMode = TextObfuscationMode.Hidden,
        )
    }
    if (saveFailed) {
        Text(
            "Couldn't save the key. Try again.",
            Modifier.padding(horizontal = 16.dp),
            color = MaterialTheme.colorScheme.error,
        )
    }
}

/** The model to ask for: typed, or picked from the [models] the last connection test listed. */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
internal fun ModelField(model: String, models: List<String>, onModelChange: (String) -> Unit) {
    var expanded by remember { mutableStateOf(false) }
    Column(Modifier.padding(horizontal = 16.dp, vertical = 8.dp)) {
        FieldHeading("Model", "Test the connection to list the server's models, or type one.")
        ExposedDropdownMenuBox(expanded && models.isNotEmpty(), { expanded = it }) {
            OutlinedTextField(
                model,
                onModelChange,
                Modifier.fillMaxWidth()
                    .menuAnchor(ExposedDropdownMenuAnchorType.PrimaryEditable, models.isNotEmpty()),
                singleLine = true,
                trailingIcon =
                    if (models.isEmpty()) null
                    else {
                        { ExposedDropdownMenuDefaults.TrailingIcon(expanded) }
                    },
                keyboardOptions = KeyboardOptions(autoCorrectEnabled = false),
            )
            ExposedDropdownMenu(expanded && models.isNotEmpty(), { expanded = false }) {
                models.forEach {
                    DropdownMenuItem(
                        { Text(it) },
                        onClick = {
                            onModelChange(it)
                            expanded = false
                        },
                    )
                }
            }
        }
    }
}

/** The last connection test's [verdict] and the button that runs one. */
@Composable
internal fun ConnectionTest(verdict: String, onTest: () -> Unit) {
    ListItem(
        supportingContent = { Text(verdict) },
        trailingContent = { FilledTonalButton(onTest) { Text("Test connection") } },
        colors = rowColors(),
    ) {
        Text("Connection")
    }
}
