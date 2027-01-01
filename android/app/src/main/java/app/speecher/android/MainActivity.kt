package app.speecher.android

import android.Manifest
import android.accessibilityservice.AccessibilityServiceInfo
import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.provider.Settings
import android.view.accessibility.AccessibilityManager
import android.view.inputmethod.InputMethodManager
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.contract.ActivityResultContracts
import androidx.activity.viewModels
import androidx.compose.material3.SnackbarDuration
import androidx.compose.material3.SnackbarHost
import androidx.compose.material3.SnackbarHostState
import androidx.compose.material3.SnackbarResult
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.core.content.IntentCompat
import androidx.core.net.toUri
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import androidx.lifecycle.lifecycleScope
import androidx.lifecycle.repeatOnLifecycle
import app.speecher.android.auth.ApiKey
import app.speecher.android.auth.SignInViewModel
import app.speecher.android.auth.TokenStore
import app.speecher.android.dictation.DictationRecord
import app.speecher.android.dictation.Recovery
import app.speecher.android.dictation.latestTranscript
import app.speecher.android.history.HistoryEntry
import app.speecher.android.history.HistoryKeep
import app.speecher.android.history.HistoryQuery
import app.speecher.android.history.HistorySettings
import app.speecher.android.provider.Provider
import app.speecher.android.provider.SpeechProvider
import app.speecher.android.provider.oauth
import app.speecher.android.provider.resolveSpeech
import app.speecher.android.settings.SettingsStore
import app.speecher.android.settings.SpeecherSettings
import app.speecher.android.transfer.ComputerSettings
import app.speecher.android.transfer.ImportFailure
import app.speecher.android.transfer.withImported
import app.speecher.android.ui.AboutPage
import app.speecher.android.ui.AccountsPage
import app.speecher.android.ui.AppFrame
import app.speecher.android.ui.AppRulesPage
import app.speecher.android.ui.AudioPage
import app.speecher.android.ui.ButtonPage
import app.speecher.android.ui.ButtonPositionPage
import app.speecher.android.ui.CleanupContextPage
import app.speecher.android.ui.CleanupPage
import app.speecher.android.ui.ClearRange
import app.speecher.android.ui.ComputerImport
import app.speecher.android.ui.ComputerImportViewModel
import app.speecher.android.ui.CustomPromptPage
import app.speecher.android.ui.EntryActions
import app.speecher.android.ui.HistoryEntryHome
import app.speecher.android.ui.HistoryHome
import app.speecher.android.ui.Home
import app.speecher.android.ui.ImportState
import app.speecher.android.ui.InsightsPage
import app.speecher.android.ui.Onboarding
import app.speecher.android.ui.Page
import app.speecher.android.ui.PanelPage
import app.speecher.android.ui.PrivacyHome
import app.speecher.android.ui.ProfilePage
import app.speecher.android.ui.SettingsHome
import app.speecher.android.ui.SetupStatus
import app.speecher.android.ui.SignInStepsSheet
import app.speecher.android.ui.SpeechPage
import app.speecher.android.ui.SpeechServicePage
import app.speecher.android.ui.SpeecherTheme
import app.speecher.android.ui.VocabularyHome
import app.speecher.android.ui.WhatsNewPage
import app.speecher.android.ui.WritingHome
import app.speecher.android.ui.YourRulesPage
import app.speecher.android.update.INSTALL_STATUS
import app.speecher.android.update.INSTALL_VERSION
import app.speecher.android.update.RELEASES_PAGE
import app.speecher.android.update.UpdateViewModel
import app.speecher.protocol.CloudSpeechService
import app.speecher.protocol.cloudSpeechService
import com.google.mlkit.vision.barcode.common.Barcode
import com.google.mlkit.vision.codescanner.GmsBarcodeScannerOptions
import com.google.mlkit.vision.codescanner.GmsBarcodeScanning
import java.time.LocalDateTime
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeoutOrNull
import kotlinx.serialization.json.Json

class MainActivity : ComponentActivity() {
    private val tokens by lazy { TokenStore(this) }
    private val settingsStore by lazy { SettingsStore(this) }
    private val signIn: SignInViewModel by viewModels()

    private var status by mutableStateOf(emptyStatus())
    private var settings by mutableStateOf(SpeecherSettings())
    /** The cloud speech services with a saved key. */
    private var keyedServices by mutableStateOf(emptySet<CloudSpeechService>())
    private var insights by mutableStateOf(emptyList<DictationRecord>())
    /** The newest dictation History has, with words or waiting for them. */
    private var latest by mutableStateOf<HistoryEntry?>(null)
    // Kept here, not on the page, so a clear that fails after the page closed still says so.
    private var clearFailed by mutableStateOf(false)
    private val updates: UpdateViewModel by viewModels()
    /** The pages open, the last one showing. Home is always the first. */
    private val pages = mutableStateListOf<Page>(Page.Home)
    // The provider whose "Before you sign in" steps are up. The browser only opens from there.
    private var signInSteps by mutableStateOf<Provider?>(null)
    private val computerImport: ComputerImportViewModel by viewModels()
    private val snackbar = SnackbarHostState()

    private val microphone =
        registerForActivityResult(ActivityResultContracts.RequestPermission()) { refresh() }

    // The provider waiting on the notification prompt before its browser sign-in opens. Saved with
    // the activity, whose recreation under the prompt would otherwise drop the sign-in.
    private var signInAfterPrompt: Provider? = null

    // Only for the sign-in notification. Refused, it stays hidden and sign-in works the same.
    private val notifications =
        registerForActivityResult(ActivityResultContracts.RequestPermission()) {
            signInAfterPrompt?.let { signIn.start(this, it) }
            signInAfterPrompt = null
        }

    private val accountFile =
        registerForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
            if (uri != null) signIn.importAccount(uri)
        }

    override fun onCreate(savedInstanceState: Bundle?) {
        enableEdgeToEdge()
        super.onCreate(savedInstanceState)
        signInAfterPrompt =
            savedInstanceState?.getString(SIGN_IN_AFTER_PROMPT)?.let(Provider::valueOf)
        settings = settingsStore.load()
        // A dictation into another app, beside this one, stores use counts meanwhile.
        settingsStore.observe(lifecycle) { settings = settingsStore.load() }
        refresh()
        signIn.restore(status.working)
        updates.showSavedOffer(settings.updateChannel)
        val saved = savedInstanceState?.getString(PAGES)
        if (saved != null) {
            pages.clear()
            pages += Json.decodeFromString<List<Page>>(saved)
            // Its import went with the process, if that ended.
            if (computerImport.state == null) pages.remove(Page.ComputerImport)
        } else if (!status.complete || signIn.activeProvider != null) open(Page.Setup)
        if (savedInstanceState == null) handleIntent(intent)
        setContent {
            SpeecherTheme {
                signInSteps?.let { provider ->
                    SignInStepsSheet(
                        provider,
                        onOpen = { openSignIn(provider) },
                        onDismiss = {
                            signInSteps = null
                            returnFromSignIn()
                        },
                    )
                }
                // A failed attempt leaves Accounts up, since it shows the error.
                LaunchedEffect(signIn.activeProvider) {
                    if (signIn.activeProvider != null) return@LaunchedEffect
                    // Not over yet, only about to open the browser.
                    if (signInSteps != null || signInAfterPrompt != null) return@LaunchedEffect
                    if (signIn.error == null) returnFromSignIn()
                }
                // The import outlives the activity, so a recreated one, or one a scan finished
                // behind, shows it too.
                LaunchedEffect(computerImport.state != null) {
                    if (computerImport.state != null) open(Page.ComputerImport)
                }
                AppFrame(pages, ::showTab, ::back) { PageContent(it) }
            }
        }
        // The keyboard and accessibility toggles change outside the app, so poll while visible.
        lifecycleScope.launch {
            repeatOnLifecycle(Lifecycle.State.RESUMED) {
                // The chip's save offer writes settings too, so never edit a stale copy.
                settings = settingsStore.load()
                while (true) {
                    refresh()
                    delay(1_000)
                }
            }
        }
        lifecycleScope.launch {
            repeatOnLifecycle(Lifecycle.State.STARTED) {
                launch {
                    speecher.history.observe(emptyList()) { records() }.collect { insights = it }
                }
                speecher.history
                    .observe(null) { entries(HistoryQuery(limit = 1)).firstOrNull() }
                    .collect { latest = it }
            }
        }
        // Automatic update checks run only while the app is in the foreground.
        lifecycleScope.launch {
            repeatOnLifecycle(Lifecycle.State.STARTED) { updates.checkPeriodically { settings } }
        }
    }

    @Composable
    private fun PageContent(page: Page) {
        // Its own page and no other, as one sliding away can still be tapped.
        val close = { close(page) }
        val snackbarHost = @Composable { SnackbarHost(snackbar) }
        val trying by speecher.transcribeSaved.running.collectAsStateWithLifecycle()
        val entryActions =
            EntryActions(
                trying,
                resolveSpeech(settings.transcriptionProvider, status.signedIn).name,
                { open(Page.Entry(it)) },
                speecher.transcribeSaved::transcribe,
                { open(Page.Speech) },
            )
        when (page) {
            Page.Home ->
                Home(
                    status,
                    settings,
                    insights,
                    latest,
                    latestTranscript,
                    onOpen = ::open,
                    onSignIn = ::signInFrom,
                    entryActions,
                    snackbarHost = snackbarHost,
                    update = updates.homeCard,
                    onUpdate = ::proceedWithUpdate,
                    onDismissUpdate = updates::dismissOffer,
                    whatsNewVersion =
                        BuildConfig.VERSION_NAME.takeIf { updates.whatsNewPending != null },
                    onOpenWhatsNew = ::openWhatsNew,
                    onDismissWhatsNew = updates::dismissWhatsNew,
                )
            Page.History ->
                HistoryHome(
                    speecher.history,
                    settings,
                    entryActions,
                    onKeepText = {
                        changeHistory(settings.history.copy(keeps = HistoryKeep.Text))
                    },
                    onOpenPrivacy = { open(Page.Privacy) },
                    ::clearHistory,
                    clearFailed,
                    snackbarHost,
                )
            is Page.Entry ->
                HistoryEntryHome(
                    page.id,
                    speecher.history,
                    settings,
                    entryActions,
                    ::deleteEntry,
                    close,
                )
            Page.Writing -> WritingHome(settings, ::changeSettings, ::open)
            Page.Vocabulary ->
                VocabularyHome(
                    settings,
                    ::changeSettings,
                    status.chipEnabled,
                    ::openAccessibilitySettings,
                )
            Page.Settings ->
                SettingsHome(
                    settings,
                    status,
                    updates.state,
                    ::open,
                    onImportFromComputer = ::scanComputerCode,
                    snackbarHost = snackbarHost,
                )
            Page.Setup ->
                Onboarding(
                    status,
                    { signInSteps = it },
                    { microphone.launch(Manifest.permission.RECORD_AUDIO) },
                    { startActivity(Intent(Settings.ACTION_INPUT_METHOD_SETTINGS)) },
                    ::openAccessibilitySettings,
                    ::openAppSettings,
                    onFinish = close,
                    history = settings.history,
                    onUseServer = {
                        changeSettings(
                            settingsStore
                                .load()
                                .copy(transcriptionProvider = SpeechProvider.Endpoint),
                        )
                        open(Page.Speech)
                    },
                    signingIn = signIn.activeProvider,
                    signInError = signIn.error,
                    onPasteCode = signIn::paste,
                    onImport = ::chooseAccountFile,
                )
            Page.Insights -> InsightsPage(insights, settings, { open(Page.Privacy) }, close)
            Page.WhatsNew -> {
                // For a page restored without them; opening it loads them already.
                LaunchedEffect(Unit) { if (updates.whatsNewNotes == null) updates.loadWhatsNew() }
                WhatsNewPage(
                    updates.whatsNewNotes,
                    updates::loadWhatsNew,
                    close,
                    // A Nightly Build has no notes of its own, as on the desktop.
                    onViewReleases =
                        { openPage(RELEASES_PAGE) }.takeIf {
                            "-nightly." in BuildConfig.VERSION_NAME
                        },
                )
            }
            Page.ComputerImport -> {
                // Leaving the page by any route ends the import; recreating the activity doesn't.
                DisposableEffect(Unit) {
                    onDispose { if (Page.ComputerImport !in pages) computerImport.dismiss() }
                }
                computerImport.state?.let {
                    ComputerImport(it, settings, close, ::scanComputerCode, ::import, ::merge)
                }
            }
            is Page.Accounts ->
                AccountsPage(
                    status,
                    { signInSteps = it },
                    ::signOut,
                    close,
                    signingIn = signIn.activeProvider,
                    signInError = signIn.error,
                    onPasteCode = signIn::paste,
                    onImport = ::chooseAccountFile,
                )
            Page.Speech ->
                SpeechPage(
                    settings,
                    status.signedIn,
                    keyedServices,
                    ::changeSettings,
                    ::signInFrom,
                    { open(Page.SpeechService(it.id)) },
                    close,
                )
            is Page.SpeechService -> {
                val service = cloudSpeechService(page.id)!!
                SpeechServicePage(
                    service,
                    settings,
                    remember { tokens.apiKey(ApiKey.CloudSpeech(service)) },
                    ::changeSettings,
                    onKeyChange = ::refresh,
                    onOpenLink = ::openPage,
                    onRemove = {
                        removeService(service)
                        close()
                    },
                    close,
                )
            }
            Page.Cleanup -> {
                LaunchedEffect(Provider.Gemini in status.signedIn) { refreshGeminiModels() }
                CleanupPage(
                    settings,
                    status.signedIn,
                    ::changeSettings,
                    ::signInFrom,
                    close,
                    status.geminiModels,
                )
            }
            Page.Panel -> PanelPage(settings, ::changeSettings, close)
            Page.Button ->
                ButtonPage(
                    settings,
                    status.chipEnabled,
                    ::changeSettings,
                    { open(Page.ButtonPosition) },
                    ::openAccessibilitySettings,
                    close,
                )
            Page.ButtonPosition ->
                ButtonPositionPage(
                    settings.chipOffsetX,
                    settings.chipOffsetY,
                    onSave = { x, y ->
                        changeSettings(settingsStore.load().copy(chipOffsetX = x, chipOffsetY = y))
                        close()
                    },
                    onDock = {
                        changeSettings(settingsStore.load().copy(chipDockOnMic = true))
                        close()
                    },
                    onBack = close,
                )
            Page.Audio -> AudioPage(settings, ::changeSettings, close)
            Page.Privacy ->
                PrivacyHome(
                    speecher.history,
                    settings.history,
                    ::changeHistory,
                    ::clearHistory,
                    clearFailed,
                    close,
                )
            Page.About ->
                AboutPage(
                    settings,
                    ::changeSettings,
                    updates.state,
                    ::proceedWithUpdate,
                    ::openWhatsNew,
                    close,
                )
            is Page.Profile -> ProfilePage(page.profile, settings, ::changeSettings, close)
            Page.AppRules -> AppRulesPage(settings, ::changeSettings, close)
            Page.YourRules -> YourRulesPage(settings, ::changeSettings, close)
            Page.CleanupContext -> CleanupContextPage(settings, ::changeSettings, close)
            Page.CustomPrompt -> CustomPromptPage(settings, ::changeSettings, close)
        }
    }

    override fun onStart() {
        super.onStart()
        updates.onScreen = true
    }

    override fun onStop() {
        updates.onScreen = false
        super.onStop()
    }

    override fun onSaveInstanceState(outState: Bundle) {
        super.onSaveInstanceState(outState)
        outState.putString(SIGN_IN_AFTER_PROMPT, signInAfterPrompt?.name)
        // So a file picked from a page, such as a vocabulary import, reaches it.
        outState.putString(PAGES, Json.encodeToString(pages.toList()))
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        setIntent(intent)
        handleIntent(intent)
    }

    /**
     * Opens what a panel failure's recovery asks for: a provider's sign-in or a settings page. Or
     * shows why Android refused an update.
     */
    private fun handleIntent(intent: Intent) {
        if (intent.hasExtra(INSTALL_STATUS)) {
            updates.installRefused(
                intent.getStringExtra(INSTALL_VERSION),
                intent.getIntExtra(INSTALL_STATUS, 0),
            )
            return
        }
        when (
            val recovery = IntentCompat.getSerializableExtra(intent, RECOVERY, Recovery::class.java)
        ) {
            is Recovery.SignIn -> signInFrom(recovery.account)
            Recovery.ChooseSpokenLanguage,
            Recovery.ChooseSpeechService -> open(Page.Speech)
            Recovery.CheckSpeechServer -> {
                open(Page.Speech)
                (settings.transcriptionProvider as? SpeechProvider.Cloud)?.let {
                    open(Page.SpeechService(it.service.id))
                }
            }
            Recovery.ChooseCleanup -> showTab(Page.Writing)
            // Speecher opens as it was; a fresh start lands on Setup, whose microphone step asks.
            Recovery.AllowMicrophone,
            Recovery.Retry,
            null -> {}
        }
    }

    /** Opens [page] over the one showing, or goes back to it when it is already open. */
    private fun open(page: Page) {
        val at = pages.indexOf(page)
        if (at < 0) pages += page else pages.removeRange(at + 1, pages.size)
    }

    /** Switches to the tab [page], whose Back is Home. */
    private fun showTab(page: Page) {
        pages.removeRange(1, pages.size)
        if (page != Page.Home) pages += page
    }

    /** Signs in from Accounts, which shows the paste fallback, and comes back to this page. */
    private fun signInFrom(provider: Provider) {
        if (pages.last() !is Page.Accounts) {
            pages.removeAll { it is Page.Accounts }
            pages += Page.Accounts(closesAfterSignIn = true)
        }
        signInSteps = provider
    }

    // Only from the Accounts page the sign-in left the user on; anywhere else they have moved on.
    private fun returnFromSignIn() = close(Page.Accounts(closesAfterSignIn = true))

    /** Closes [page] if it is the one showing. */
    private fun close(page: Page) {
        if (pages.last() == page) back()
    }

    private fun back() {
        if (pages.size > 1) pages.removeAt(pages.lastIndex)
    }

    // From Android 17 a socket to the computer's private address fails until the app holds this.
    private val localNetwork =
        registerForActivityResult(ActivityResultContracts.RequestPermission()) { granted ->
            if (granted) startScanner() else computerImport.fail(ImportFailure.NoLocalNetwork)
        }

    private fun scanComputerCode() {
        val refused = computerImport.state == ImportState.Failed(ImportFailure.NoLocalNetwork)
        if (mayUseLocalNetwork(localNetwork, refused)) startScanner()
    }

    /** Starts Google's code scanner, which needs no camera permission, for the computer's code. */
    private fun startScanner() {
        val options =
            GmsBarcodeScannerOptions.Builder().setBarcodeFormats(Barcode.FORMAT_QR_CODE).build()
        // The activity may be recreated before the scan ends, so its result goes to the import,
        // which outlives it, never to this activity.
        val retained = computerImport
        GmsBarcodeScanning.getClient(this, options)
            .startScan()
            .addOnSuccessListener { retained.importFrom(it.rawValue.orEmpty()) }
            .addOnFailureListener { retained.fail(ImportFailure.ScannerUnavailable) }
    }

    private fun import(computer: ComputerSettings) {
        if (pages.last() != Page.ComputerImport) return
        merge(computer)
        lifecycleScope.launch { snackbar.showSnackbar("Imported from ${computer.computer}") }
    }

    /**
     * Merges [computer]'s settings into those stored now, not the copy the preview showed, since a
     * dictation may have stored use counts meanwhile.
     */
    private fun merge(computer: ComputerSettings) {
        changeSettings(settingsStore.load().withImported(computer))
        close(Page.ComputerImport)
    }

    private fun proceedWithUpdate() {
        updates.proceed(settings.updateChannel, ::openPage)
    }

    private fun openWhatsNew() {
        // A second tap, while the page slides in, changes nothing.
        if (pages.last() == Page.WhatsNew) return
        open(Page.WhatsNew)
        updates.openWhatsNew()
    }

    private fun changeHistory(changed: HistorySettings) {
        changeSettings(settings.copy(history = changed))
        speecher.history.applyRetention()
    }

    /** Queued, so it happens though the activity goes away. */
    private fun clearHistory(range: ClearRange, withStats: Boolean) {
        clearFailed = false
        val dates = range.dates(LocalDateTime.now())
        speecher.history.post({ runOnUiThread { clearFailed = true } }) { clear(dates, withStats) }
    }

    /**
     * Hides entry [id], which closes its page, and deletes it once its Undo is gone, with the
     * activity at the latest.
     */
    private fun deleteEntry(id: Long) {
        speecher.history.post { delete(id) }
        // The last one's Undo makes way for this one's.
        snackbar.currentSnackbarData?.dismiss()
        lifecycleScope.launch {
            var undone = false
            try {
                // A page without snackbars would never time it out.
                withTimeoutOrNull(MOST_UNDO_MILLIS) {
                    undone =
                        snackbar.showSnackbar(
                            "Deleted",
                            "Undo",
                            duration = SnackbarDuration.Long,
                        ) == SnackbarResult.ActionPerformed
                }
            } finally {
                speecher.history.post { if (undone) restore(id) else remove(id) }
            }
        }
    }

    private fun openPage(url: String) {
        startActivity(Intent(Intent.ACTION_VIEW, url.toUri()))
    }

    private fun openAccessibilitySettings() {
        startActivity(Intent(Settings.ACTION_ACCESSIBILITY_SETTINGS))
    }

    private fun chooseAccountFile() {
        // Any type, as a JSON file often comes labelled as something else.
        accountFile.launch(arrayOf("*/*"))
    }

    private fun refresh() {
        keyedServices = tokens.keyedCloudSpeech()
        status =
            SetupStatus(
                signedIn = tokens.signedIn(),
                sessionEnded = tokens.sessionEnded(),
                microphoneGranted = granted(Manifest.permission.RECORD_AUDIO),
                keyboardEnabled = keyboardEnabled(),
                chipEnabled = chipEnabled(),
                ownServer = settings.transcribesWithoutAccount(keyedServices),
                geminiModels = tokens.geminiModels(),
            )
    }

    /** Asks the Gemini account for its models; without an answer the last ones stay. */
    private suspend fun refreshGeminiModels() {
        if (Provider.Gemini !in status.signedIn) return
        withContext(Dispatchers.IO) {
            val _ = runCatching { tokens.refreshGeminiModels(sharedHttp) }
        }
        refresh()
    }

    private fun removeService(service: CloudSpeechService) {
        tokens.saveApiKey(ApiKey.CloudSpeech(service), "")
        changeSettings(
            settingsStore.load().withoutCloudSpeech(service, status.signedIn, keyedServices),
        )
        refresh()
    }

    private fun changeSettings(changed: SpeecherSettings) {
        if (changed.updateChannel != settings.updateChannel) updates.changeChannel()
        settingsStore.save(changed)
        settings = changed
    }

    /**
     * The sheet explained the notification, so ask for it now, and open the browser once the prompt
     * is answered either way; opening it at once would bury the prompt under the browser.
     */
    private fun openSignIn(provider: Provider) {
        signInSteps = null
        if (
            Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU &&
                !granted(Manifest.permission.POST_NOTIFICATIONS)
        ) {
            signInAfterPrompt = provider
            notifications.launch(Manifest.permission.POST_NOTIFICATIONS)
        } else signIn.start(this, provider)
    }

    private fun signOut(provider: Provider) {
        tokens.signOut(provider.oauth)
        refresh()
    }

    private fun granted(permission: String) =
        checkSelfPermission(permission) == PackageManager.PERMISSION_GRANTED

    private fun keyboardEnabled(): Boolean {
        val ownId = speecherImeId(this)
        return getSystemService(InputMethodManager::class.java).enabledInputMethodList.any {
            it.id == ownId
        }
    }

    private fun chipEnabled(): Boolean {
        val own = ComponentName(this, SpeecherChipService::class.java)
        return getSystemService(AccessibilityManager::class.java)
            .getEnabledAccessibilityServiceList(AccessibilityServiceInfo.FEEDBACK_ALL_MASK)
            .any {
                it.resolveInfo.serviceInfo.let { s -> ComponentName(s.packageName, s.name) == own }
            }
    }
}

/** Opens Speecher's page in Android's settings, where its permissions are. */
fun Context.openAppSettings() {
    startActivity(
        Intent(
            Settings.ACTION_APPLICATION_DETAILS_SETTINGS,
            Uri.fromParts("package", packageName, null),
        ),
    )
}

/** The longest a deleted entry waits for its Undo. */
private const val MOST_UNDO_MILLIS = 60_000L

/** The extra carrying the [Recovery] a panel failure opens Speecher for. */
const val RECOVERY = "recovery"

private const val SIGN_IN_AFTER_PROMPT = "sign-in-after-prompt"
private const val PAGES = "pages"

private fun emptyStatus() = SetupStatus(emptySet(), false, false, false)
