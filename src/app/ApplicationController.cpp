#include "app/ApplicationController.h"

#include "app/AccessibilityMonitor.h"
#include "app/Accounts.h"
#include "app/AppFrontEnd.h"
#include "app/DictationGestures.h"
#include "app/DictationInputs.h"
#include "app/GlobalShortcuts.h"
#include "app/HistoryKeeper.h"
#include "app/MeetingCalls.h"
#include "app/MeetingVoices.h"
#include "app/IpcCommandHandler.h"
#include "app/LocalSetup.h"
#include "app/NetworkReachability.h"
#include "app/PasteAgain.h"
#include "app/ProviderAvailability.h"
#include "app/ScreenLearning.h"
#include "app/SecondPasses.h"
#include "app/ProviderSetup.h"
#include "app/ShortcutSuspendingDelivery.h"
#include "app/UpdateController.h"
#include "app/WhatsNewTracker.h"
#ifdef Q_OS_MACOS
#include "app/MacSparkleUpdater.h"
#include "platform/mac/MacTargetProvider.h"
#elif defined(Q_OS_WIN)
#include "app/WindowsInstallerUpdater.h"
#else
#include "app/AppImageUpdater.h"
#endif
#include "core/history/HistoryImport.h"
#include "core/history/HistoryStore.h"
#include "core/SeenApps.h"
#include "core/ProviderTable.h"
#include "core/SecretStore.h"
#include "core/SettingsStore.h"
#include "core/settings/SettingsKeys.h"
#include "dictation/DictationSession.h"
#include "lips/CameraInput.h"
#include "providers/LocalModelStore.h"
#include "providers/ProviderRegistry.h"
#include "recording/CallDetector.h"
#include "recording/RecordingPresentation.h"
#include "recording/RecordingSession.h"
#include "platform/GlobalShortcutBinder.h"
#include "transcribe/FileTranscriptionSession.h"
#include "transcribe/TranscribeQueue.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QEventLoop>
#include <QGuiApplication>
#include <QStandardPaths>
#ifdef Q_OS_MACOS
#include <QPermissions>
#endif

#include <utility>

namespace speecher {
namespace {

// How long a quit mid-dictation waits for the asynchronous media-resume calls
// to leave the process before the event loop stops for good.
constexpr int mediaResumeGraceMs = 200;
// How long after launch opened files still replace the default main window.
constexpr int defaultMainWindowGraceMs = 3000;
// How long an update restart may take to relaunch. A request to reopen the
// main window older than this was left by a restart that never relaunched.
constexpr qint64 updateRelaunchMaxAgeMs = 120000;

// Where recordings, History and Local Models are kept.
QString dataFolder()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
}

} // namespace

ApplicationController::ApplicationController(bool popupOnly,
                                             std::shared_ptr<const PlatformComposition> platform,
                                             std::unique_ptr<SingleInstanceIpc> ipc,
                                             QObject *parent)
    : QObject(parent)
    , m_popupOnly(popupOnly)
    , m_platform(std::move(platform))
    , m_settings(new SettingsStore(this))
    , m_secrets(m_settings->secrets())
    , m_providers(new ProviderRegistry(this))
    , m_localModels(new LocalModelStore(this))
    , m_shortcuts(new GlobalShortcuts(*m_platform, m_settings, this))
    , m_gestures(new DictationGestures(*m_settings, [this] { return sessionActive(); }, this))
    , m_whatsNew(new WhatsNewTracker(*m_settings, this))
{
    // The login item is the person's, which an isolated instance leaves alone.
    if (!SettingsKeys::isolatedInstance()) {
        m_settings->setLaunchAtLoginReconciler(
            [this](bool enabled, QString *error) { return m_platform->setLaunchAtLogin(enabled, error); });
        m_settings->reconcileLaunchAtLogin();
    }
    connect(m_shortcuts, &GlobalShortcuts::pressed, this, &ApplicationController::shortcutPressed);
    connect(m_shortcuts, &GlobalShortcuts::released, m_gestures, &DictationGestures::release);
    connect(m_shortcuts, &GlobalShortcuts::replacePressed, this, [this] { m_session->replaceSelection(); });
    connect(m_gestures, &DictationGestures::toggleRequested, this, &ApplicationController::toggleWith);
    connect(m_gestures, &DictationGestures::startRequested, this, &ApplicationController::startListeningWith);
    connect(m_gestures, &DictationGestures::stopRequested, this, &ApplicationController::stopListening);
    connect(m_shortcuts, &GlobalShortcuts::bindingChanged, this, [this](GlobalShortcutRole role) {
        m_gestures->forget(role);
        emit globalShortcutChanged();
    });
    connect(m_shortcuts, &GlobalShortcuts::supportChanged, this, &ApplicationController::globalShortcutSupportChanged);
    connect(m_shortcuts, &GlobalShortcuts::registrationFinished,
            this, &ApplicationController::globalShortcutRegistrationFinished);
    m_secrets->migrateSettingsFallbacks();
    m_secrets->prefetch();
    registerProviders(*m_providers, m_secrets, m_localModels);
    m_localSetup = new LocalSetup(*m_settings, *m_providers, *m_localModels, this);
    m_reachability = new NetworkReachability(this);
    m_reachability->watchSystem();
    m_availability = new ProviderAvailability(*m_reachability, this);
    m_localSetup->setProviderAvailability(*m_availability);
    m_accounts = new Accounts(*m_settings, *m_availability, *m_providers, this);
    connect(m_localModels, &LocalModelStore::downloadFinished,
            this, &ApplicationController::notifyModelReady);
    TargetProvider *targetProvider = m_targetProvider = m_platform->createTargetProvider(this);
    m_screenLearning = new ScreenLearning(*m_settings, *m_providers, *targetProvider, this);
    connect(targetProvider,
            &TargetProvider::correctionObserved,
            this,
            [this](const QString &original,
                   const QString &corrected,
                   const QString &applicationId,
                   double confidence) {
                // It records nothing while correction learning is off.
                m_settings->recordCorrectionEvidence({original, corrected, confidence}, applicationId);
            });
    m_audio = m_platform->createAudioInput(m_settings, this);
    m_session = new DictationSession(m_settings,
                                     m_audio,
                                     m_platform->createMediaController(this),
                                     targetProvider,
                                     new ShortcutSuspendingDelivery(
                                         m_platform->createTextDelivery(targetProvider, this),
                                         m_shortcuts->binders(), this),
                                     m_providers,
                                     this);
    m_inputs = new DictationInputs(*m_platform, *m_localModels, this);
    m_session->setCamera(m_inputs->camera());
    connect(m_session, &DictationSession::pasted, m_screenLearning, &ScreenLearning::observe);
    // Paste Again delivers through its own adapter, since the session counts
    // the answers of its own.
    m_pasteAgain = new PasteAgain(*m_settings, targetProvider,
                                  new ShortcutSuspendingDelivery(
                                      m_platform->createTextDelivery(targetProvider, this),
                                      m_shortcuts->binders(), this),
                                  this);
    connect(m_pasteAgain, &PasteAgain::finished, this, [this](bool ok, const QString &message) {
        if (!ok && m_frontEnd) {
            m_frontEnd->showDictationError(message);
        }
        emit pasteAgainFinished(ok, message);
    });
    m_session->setScreenshotContextProvider(
        m_platform->createScreenshotContextProvider(this));
    m_session->setAudioMuffler(m_platform->createAudioMuffler(this));
    m_session->setReachability(m_reachability->reachability());
    connect(m_reachability, &NetworkReachability::changed, m_session,
            [this] { m_session->setReachability(m_reachability->reachability()); });
    connect(m_session, &DictationSession::providerSignInObserved, m_availability, &ProviderAvailability::noteSignIn);
    m_fileTranscription = new FileTranscriptionSession(m_settings, m_providers, this);
    m_recording = new RecordingSession(
        m_settings, m_providers,
        [this](QObject *parent) { return m_platform->createRecordingAudioInput(m_settings, parent); },
        m_platform->recordsSystemAudio()
            ? RecordingSession::InputFactory([this](QObject *parent) { return m_platform->createSystemAudioInput(parent); })
            : RecordingSession::InputFactory(),
        [this](QString *warning) { return m_platform->createEchoCanceller(warning); }, this);
    connect(m_recording, &RecordingSession::recordingChanged, this, &ApplicationController::recordingChanged);
    createCalls();
    connect(m_session, &DictationSession::microphoneChanged, m_recording, &RecordingSession::setDictating);
    connect(m_session, &DictationSession::listeningChanged, m_recording, &RecordingSession::setDictationListening);
#ifdef Q_OS_MACOS
    m_updates = new MacSparkleUpdater(m_settings, this);
#elif defined(Q_OS_WIN)
    m_updates = new WindowsInstallerUpdater(m_settings, this);
#else
    m_updates = new AppImageUpdater(m_settings, this);
#endif
    // A restart for an update waits out a dictation, a recording and a file
    // transcription, with the transcripts it made that are only on screen. A
    // recording still starting does not hold it back: a start that fails
    // emits no stop to resume the restart on.
    m_updates->setRestartBlockerProvider([this] {
        using RestartBlocker = UpdateController::RestartBlocker;
        const DictationState state = m_session->state();
        if (state != DictationState::Idle && state != DictationState::Error) {
            return RestartBlocker::Dictation;
        }
        if (m_recording->isRecording()) {
            return RestartBlocker::Recording;
        }
        if (m_fileTranscription->isRunning()) {
            return RestartBlocker::FileTranscription;
        }
        return m_transcribeQueue && m_transcribeQueue->holdsUnsavedResults() ? RestartBlocker::UnsavedTranscripts
                                                                             : RestartBlocker::None;
    });
    connect(m_session, &DictationSession::stateChanged, m_updates, &UpdateController::resumePendingRestart);
    connect(m_fileTranscription, &FileTranscriptionSession::batchFinished, m_updates,
            &UpdateController::resumePendingRestart);

    // Seeds stand in for real history in screenshots and demos: an insights
    // log for Home's stats, a history seed for History's words. They go into
    // a History in memory, so nothing is written; a pinned today makes those
    // screenshots repeatable.
    const QString insightsSeed = qEnvironmentVariable("SPEECHER_INSIGHTS_SEED");
    const QString historySeed = qEnvironmentVariable("SPEECHER_HISTORY_SEED");
    const bool seeded = !insightsSeed.isEmpty() || !historySeed.isEmpty();
    m_history = seeded ? new HistoryStore(QStringLiteral(":memory:"), QString(), this)
                       : new HistoryStore(dataFolder() + QStringLiteral("/history.sqlite3"),
                                          dataFolder() + QStringLiteral("/history/audio"), this);
    if (!seeded) {
        importInsightsLog(*m_history, dataFolder() + QStringLiteral("/insights.jsonl"));
        m_session->setHistoryAudioFolder(dataFolder() + QStringLiteral("/history/audio"));
    }
    if (const std::optional<QList<HistoryEntry>> seed = insightsSeed.isEmpty() ? std::nullopt : readInsightsLog(insightsSeed)) {
        m_history->addAll(*seed);
    }
    if (const std::optional<QList<HistorySeedEntry>> seed = historySeed.isEmpty() ? std::nullopt : readHistorySeed(historySeed)) {
        addHistorySeed(*m_history, *seed);
    }
    m_seenApps = new SeenApps(seeded ? QString() : dataFolder() + QStringLiteral("/seen-apps.json"), this);
    m_insightsToday =
        QDate::fromString(qEnvironmentVariable("SPEECHER_INSIGHTS_TODAY"), Qt::ISODate);
    m_historyKeeper = new HistoryKeeper(*m_history, *m_seenApps, *m_settings, *m_session, *m_fileTranscription,
                                        *m_recording, seeded, this);
    m_voices = new MeetingVoices(*m_history, *m_historyKeeper, *m_settings, *m_providers, *m_recording,
                                 seeded ? QString() : dataFolder() + QStringLiteral("/voices"), this);
    m_secondPasses = new SecondPasses(*m_history, *m_settings, *m_providers, *m_localModels, *m_session,
                                      *m_recording, *m_voices, this);
    connect(m_historyKeeper, &HistoryKeeper::lastRecordChanged, this, &ApplicationController::lastRecordChanged);
    connect(m_session, &DictationSession::stateChanged, this, [this] {
        if (m_session->state() == DictationState::Starting) {
            m_screenLearning->finish();
        }
    });

    m_ipcCommands = new IpcCommandHandler(*this, *m_recording,
                                          ipc ? std::move(ipc) : std::make_unique<SingleInstanceIpc>(m_platform), this);
    // After meetings stop's replies are written: recordingChanged(false) comes
    // before them.
    connect(m_recording, &RecordingSession::stopped, m_updates, &UpdateController::resumePendingRestart);
    connect(m_session, &DictationSession::stateChanged, this, &ApplicationController::stateChanged);
    // Asked of the session, not taken from the signal: an earlier handler may
    // have moved the session on.
    connect(m_session, &DictationSession::stateChanged, this,
            [this] { m_shortcuts->followSession(m_session->state(), m_session->reviewUp()); });
    connect(m_shortcuts, &GlobalShortcuts::reviewKeysChanged, m_session, &DictationSession::setReviewKeys);
#ifdef Q_OS_MACOS
    connect(m_session, &DictationSession::stateChanged, this, [this](DictationState state) {
        if (state != DictationState::Listening) {
            return;
        }
        const std::optional<float> volume = m_platform->inputVolume();
        if (volume) {
            qInfo().noquote() << "macOS default input volume="
                              + QString::number(qRound(*volume * 100.0f)) + "%";
        }
    });
#endif
    connect(m_session, &DictationSession::statusChanged, this, [this] { emit statusChanged(statusLabel()); });
    connect(m_session, &DictationSession::previewChanged, this, &ApplicationController::previewChanged);
    connect(m_session, &DictationSession::transcriptDelivered, this, &ApplicationController::transcriptDelivered);
    // A session start clears the preview; the last transcript stays until
    // the new dictation says something.
    const auto keepTranscript = [this](const QString &text) {
        if (text.isEmpty() || text == m_lastTranscript) {
            return;
        }
        m_lastTranscript = text;
        emit lastTranscriptChanged(text);
    };
    connect(m_session, &DictationSession::previewChanged, this, keepTranscript);
    connect(m_session, &DictationSession::transcriptDelivered, this, keepTranscript);
    connect(m_session, &DictationSession::audioLevelChanged, this, &ApplicationController::audioLevelChanged);
    // Pause and resume make no sound; only starting and stopping do.
    connect(m_session, &DictationSession::stateChanged, this, [this, wasPaused = false]() mutable {
        const DictationState state = m_session->state();
        const bool resumed = std::exchange(wasPaused, state == DictationState::Paused)
            && state == DictationState::Listening;
        // Read last: on Windows a settings read is many registry lookups, and
        // most state changes make no sound anyway.
        if (!resumed && (state == DictationState::Listening || state == DictationState::Stopping)
            && m_settings->dictationSnapshot().ui.soundsEnabled) {
            if (m_frontEnd) {
                m_frontEnd->alert();
            }
        }
    });
    m_accessibility = new AccessibilityMonitor(*m_platform, this);
    // A process that never shows a window still has to warm up, so the wait for
    // the front end is capped rather than open-ended.
    m_frontEndWait.setSingleShot(true);
    connect(&m_frontEndWait, &QTimer::timeout, this, &ApplicationController::runDeferredStartup);
    m_frontEndWait.start(2000);
    m_defaultMainWindow.setSingleShot(true);
}

void ApplicationController::setFrontEnd(AppFrontEnd *frontEnd)
{
    m_frontEnd = frontEnd;
}

DictationSession *ApplicationController::session() const
{
    return m_session;
}

FileTranscriptionSession *ApplicationController::fileTranscription() const
{
    return m_fileTranscription;
}

// Made on first use rather than at startup: seeding its choices reads the
// keyring, which a launch that hands its command to the running instance
// never needs.
TranscribeQueue *ApplicationController::transcribeQueue()
{
    if (!m_transcribeQueue) {
        m_transcribeQueue = new TranscribeQueue(m_settings, m_providers, m_fileTranscription,
                                                [this] { return fileTranscriptionRefusal(); }, this);
        m_historyKeeper->setTranscribeQueue(m_transcribeQueue);
        connect(m_transcribeQueue, &TranscribeQueue::unsavedResultsChanged, m_updates,
                &UpdateController::resumePendingRestart);
        connect(m_transcribeQueue, &TranscribeQueue::unsavedResultsChanged, this,
                &ApplicationController::unsavedTranscriptsChanged);
    }
    return m_transcribeQueue;
}

QString ApplicationController::fileTranscriptionRefusal() const
{
    const DictationState state = m_session->state();
    return m_fileTranscription->isRunning()
        ? QStringLiteral("Files are already being transcribed.")
        : (state != DictationState::Idle && state != DictationState::Error) || m_microphoneStartPending
            ? QStringLiteral("Finish the dictation in progress, then transcribe the files.")
            : QString();
}

bool ApplicationController::isRecording() const
{
    return m_recording->isRecording();
}

RecordingSession *ApplicationController::recording() const
{
    return m_recording;
}

void ApplicationController::startRecording(const RecordingRequest &request,
                                           std::function<void(const QString &error)> done)
{
    const auto finished = [this, done = std::move(done)](const QString &error) {
        done(error);
        emit recordingStartFinished(error);
    };
    if (recordingStartPending() || m_recording->phase() != RecordingSession::Phase::Off) {
        finished(recordingAlreadyStartedText());
        return;
    }
    // A recording needs only a microphone and a speech service that can
    // record, not the rest of setup (pasting, a shortcut). While macOS asks
    // for the microphone, the start waits here, cancellable.
    const quint64 generation = ++m_recordingStartGeneration;
    m_pendingRecordingStart = finished;
    emit recordingStartPendingChanged();
    m_platform->requestMicrophoneAccess(this, [this, request, generation, finished](bool granted) {
        if (generation != m_recordingStartGeneration) {
            return;
        }
        m_pendingRecordingStart = {};
        emit recordingStartPendingChanged();
        if (!granted) {
            finished(DictationInputs::microphoneAccessOffText());
            return;
        }
        m_recording->start(request, finished);
    });
}

bool ApplicationController::recordingStartPending() const
{
    return bool(m_pendingRecordingStart);
}

bool ApplicationController::cancelRecordingStart()
{
    const auto finished = std::exchange(m_pendingRecordingStart, {});
    if (!finished) {
        return false;
    }
    ++m_recordingStartGeneration;
    emit recordingStartPendingChanged();
    finished(recordingCancelledText());
    return true;
}

void ApplicationController::stopRecording()
{
    if (!cancelRecordingStart()) {
        m_recording->stop();
    }
}

void ApplicationController::toggleRecording()
{
    if (cancelRecordingStart()) {
        return;
    }
    switch (m_recording->phase()) {
    case RecordingSession::Phase::Starting:
    case RecordingSession::Phase::Recording:
        m_recording->stop();
        return;
    case RecordingSession::Phase::Stopping:
        return;
    case RecordingSession::Phase::Off:
        break;
    }
    startRecordingHere([](bool) {});
}

void ApplicationController::startRecordingHere(std::function<void(bool recording)> done)
{
    startRecording({}, [this, done = std::move(done)](const QString &error) {
        if (!error.isEmpty() && m_frontEnd) {
            m_frontEnd->showDictationError(error);
        }
        done(error.isEmpty());
    });
}

// It watches nothing before runDeferredStartup gives it the settings.
void ApplicationController::createCalls()
{
    const QString meetings = QStringLiteral("meetings");
    m_calls = createCallDetector(
        this, *m_platform,
        {.start = [this](auto started) { startRecordingHere(std::move(started)); },
         .openMeetings =
             [this, meetings] {
                 if (m_frontEnd && ensureSetupCompleted()) {
                     m_defaultMainWindow.stop();
                     m_frontEnd->showPage(meetings);
                 }
             },
         .notify =
             [this, meetings](const Notification &notification) {
                 if (m_frontEnd) {
                     m_frontEnd->notify(notification.title, notification.message, meetings);
                 }
             }});
}

CallDetector *ApplicationController::calls() const
{
    return m_calls;
}

qint64 ApplicationController::recordingHistoryId() const
{
    return m_historyKeeper->recordingHistoryId();
}

HistoryStore *ApplicationController::history() const
{
    return m_history;
}

QString ApplicationController::pasteAgainText() const
{
    return m_historyKeeper->pasteAgainText();
}

void ApplicationController::pasteAgain(const QString &text)
{
    const QString words = text.isEmpty() ? pasteAgainText() : text;
    if (words.trimmed().isEmpty() || sessionActive()) {
        return;
    }
    // From History's page, the app to paste into is the one behind it.
    if (m_frontEnd && QGuiApplication::applicationState() == Qt::ApplicationActive) {
        m_frontEnd->hideMainWindow();
    }
    m_pasteAgain->paste(words);
}

SeenApps *ApplicationController::seenApps() const
{
    return m_seenApps;
}

TargetProvider *ApplicationController::targetProvider() const
{
    return m_targetProvider;
}

QDate ApplicationController::insightsToday() const
{
    return m_insightsToday.isValid() ? m_insightsToday : QDate::currentDate();
}

const std::optional<DictationRecord> &ApplicationController::lastRecord() const
{
    return m_historyKeeper->lastRecord();
}

bool ApplicationController::clearHistory(const QDateTime &from, const QDateTime &to, bool withStats)
{
    return m_historyKeeper->clear(from, to, withStats);
}

bool ApplicationController::popupOnly() const
{
    return m_popupOnly;
}

void ApplicationController::frontEndReady()
{
    if (!m_frontEndWait.isActive()) {
        return;
    }
    m_frontEndWait.stop();
    QTimer::singleShot(0, this, &ApplicationController::runDeferredStartup);
}

void ApplicationController::runDeferredStartup()
{
    // Opening the input device is what makes macOS raise the microphone prompt,
    // and a prompt nobody asked for at launch reads as an ambush. Warm up only
    // once the grant already exists; the first dictation asks for it properly.
#ifdef Q_OS_MACOS
    if (qApp->checkPermission(QMicrophonePermission{}) == Qt::PermissionStatus::Granted) {
        m_audio->warmUp();
    }
#else
    m_audio->warmUp();
#endif
    for (const GlobalShortcutRole role : globalShortcutRoles) {
        m_shortcuts->binder(role)->bind();
    }
    m_accessibility->checkAtStartup();
    // Before the warm-ups below, which not every start reaches.
    if (m_calls) {
        followCallSettings(m_calls, m_settings);
    }
    const AppSettings settings = m_settings->dictationSnapshot();
    if (!settings.setupCompleted || m_session->state() != DictationState::Idle) return;

    // Astra checks the account and audio model before the mic can open.
    // Start the shared helper now. The normal preparation job joins an
    // in-flight warm-up or retries a failed one at dictation time.
    const QString service = settings.speech.services.main();
    if (service == providerKey(ProviderId::AstraPlan) && m_reachability->reachability() != Reachability::Offline) {
        if (auto *astra = m_providers->speechProvider(service)) {
            astra->prepare(settings.speech, settings.accounts);
        }
    }
#ifdef Q_OS_MACOS
    if (auto *targets = qobject_cast<MacTargetProvider *>(m_targetProvider)) {
        targets->warmUp();
    }
#endif
}

SettingsStore *ApplicationController::settings() const
{
    return m_settings;
}

UpdateController *ApplicationController::updates() const
{
    return m_updates;
}

WhatsNewTracker *ApplicationController::whatsNew() const
{
    return m_whatsNew;
}

SecretStore *ApplicationController::secretStore() const
{
    return m_secrets;
}

LocalModelStore *ApplicationController::localModelStore() const
{
    return m_localModels;
}

LocalSetup *ApplicationController::localSetup() const
{
    return m_localSetup;
}

NetworkReachability *ApplicationController::networkReachability() const
{
    return m_reachability;
}

ProviderAvailability *ApplicationController::providerAvailability() const
{
    return m_availability;
}

Accounts *ApplicationController::accounts() const
{
    return m_accounts;
}

// A download the setup assistant left running finishes long after its window
// closed; nothing on screen would say dictation now works.
void ApplicationController::notifyModelReady(const QString &modelId)
{
    const LocalModel *model = findLocalModel(modelId);
    if (!m_frontEnd || !model) {
        return;
    }
    const SpeechSettings speech = m_settings->dictationSnapshot().speech;
    const bool inUse = parseProviderId(speech.services.main()) == ProviderId::Local && localModelId(speech) == modelId;
    m_frontEnd->notifyIfNoWindowShown(
        QStringLiteral("%1 is ready").arg(model->name),
        inUse ? QStringLiteral("You can start dictating. Speech stays on this computer.")
              : QStringLiteral("Choose it in Models › This computer to dictate with it."),
        QStringLiteral("models"));
}

ProviderRegistry *ApplicationController::providerRegistry() const
{
    return m_providers;
}

const PlatformComposition *ApplicationController::platform() const
{
    return m_platform.get();
}

DictationState ApplicationController::dictationState() const
{
    return m_session->state();
}

QString ApplicationController::statusLabel() const
{
    return dictationStatusLabel(m_session->state(), m_session->lastMessage());
}

QString ApplicationController::lastTranscript() const
{
    return m_lastTranscript;
}

QString ApplicationController::outputSummary() const
{
    return m_platform->outputSummary();
}

AccessibilityMonitor *ApplicationController::accessibility() const
{
    return m_accessibility;
}

GlobalShortcuts *ApplicationController::shortcuts() const
{
    return m_shortcuts;
}

IpcCommandHandler *ApplicationController::ipcCommands() const
{
    return m_ipcCommands;
}

void ApplicationController::showMainWindow()
{
    m_defaultMainWindow.stop();
    if (m_frontEnd) {
        m_frontEnd->showMainWindow();
    }
}

void ApplicationController::showDefaultMainWindow()
{
    showMainWindow();
    // Finder's open event lands within moments of launch; after this long a
    // file opened is a new request, and the window someone may be using stays.
    m_defaultMainWindow.start(defaultMainWindowGraceMs);
}

void ApplicationController::reopenMainWindowAfterUpdate()
{
    const bool reopen = m_settings->updatesReopenMainWindow();
    const qint64 age = QDateTime::currentMSecsSinceEpoch() - m_settings->updatesReopenMainWindowTime();
    m_settings->setUpdatesReopenMainWindow(false);
    if (reopen && age >= 0 && age < updateRelaunchMaxAgeMs) {
        QTimer::singleShot(0, this, &ApplicationController::showMain);
    }
}

void ApplicationController::showSettingsWindow()
{
    m_defaultMainWindow.stop();
    if (m_frontEnd) {
        m_frontEnd->showSettingsWindow();
    }
}

void ApplicationController::showSetupAssistant()
{
    showSetupAssistant(SetupAssistantPage::All);
}

void ApplicationController::showSetupAssistant(SetupAssistantPage page)
{
    if (m_frontEnd) {
        m_frontEnd->showSetupAssistant(page);
    }
}

void ApplicationController::showTranscribeFiles(const QStringList &paths)
{
    m_filesOpened = true;
    if (setupPending()) {
        m_pendingTranscribeFiles += paths;
        showSetupAssistant();
        return;
    }
    if (!m_frontEnd) {
        return;
    }
    if (m_defaultMainWindow.isActive()) {
        m_defaultMainWindow.stop();
        m_frontEnd->hideMainWindow();
    }
    m_frontEnd->showTranscribeFiles(paths);
}

bool ApplicationController::filesOpened() const
{
    return m_filesOpened;
}

bool ApplicationController::heldFilesOpening() const
{
    return m_settings->dictationSnapshot().setupCompleted && !m_pendingTranscribeFiles.isEmpty();
}

// macOS answers the microphone grant asynchronously the first time, so a
// session start has to wait for the answer instead of capturing silence.
void ApplicationController::startDictation(const RunOverrides &overrides, std::function<void()> start)
{
    // Every session start funnels through here; a start dispatched during the
    // quit pump would re-pause the media quitApplication just resumed. One the
    // session won't take must not put a refusal over what it shows.
    if (m_quitting || !m_session->acceptsStart()) {
        return;
    }
    if (m_fileTranscription->isRunning()) {
        if (m_frontEnd) {
            m_frontEnd->showDictationError(QStringLiteral(
                "Dictation is unavailable while files are being transcribed."));
        }
        return;
    }
#ifdef SPEECHER_E2E_HOOKS
    // E2E-build-only hook: stub runs have no microphone to ask about.
    if (qEnvironmentVariableIntValue("SPEECHER_E2E_SKIP_MIC_GATE") == 1) {
        start();
        return;
    }
#endif
    if (m_microphoneStartPending) {
        return;
    }
    const quint64 generation = ++m_microphoneStartGeneration;
    m_microphoneStartPending = true;
    m_inputs->request(overrides.silent, this, [this, generation, start = std::move(start)](const QString &refusal, const PopupErrorAction &fix) {
        if (generation != m_microphoneStartGeneration) {
            return;
        }
        m_microphoneStartPending = false;
        if (refusal.isEmpty()) {
            start();
        } else if (m_frontEnd) {
            m_frontEnd->showDictationError(refusal, fix);
        }
    });
}

void ApplicationController::shortcutPressed(GlobalShortcutRole role)
{
    switch (role) {
    case GlobalShortcutRole::Dictation:
    case GlobalShortcutRole::Silent:
        m_gestures->press(role);
        break;
    case GlobalShortcutRole::Cancel:
        cancel();
        break;
    case GlobalShortcutRole::Pause:
        m_session->togglePause();
        break;
    case GlobalShortcutRole::PasteAgain:
        pasteAgain();
        break;
    case GlobalShortcutRole::Recording:
        toggleRecording();
        break;
    }
}

bool ApplicationController::sessionActive() const
{
    const DictationState state = m_session->state();
    return state == DictationState::Starting || state == DictationState::Listening
        || state == DictationState::Paused || m_microphoneStartPending;
}

void ApplicationController::toggle()
{
    toggleWith({});
}

void ApplicationController::toggleWith(const RunOverrides &overrides)
{
    // Stop before the setup check: a session already under way always ends.
    if (sessionActive() || m_session->state() == DictationState::Refining) {
        stopListening();
        return;
    }
    if (!ensureSetupCompleted()) {
        return;
    }
    startDictation(overrides, [this, overrides] { m_session->toggleWith(overrides); });
}

void ApplicationController::startListening()
{
    startListeningWith({});
}

void ApplicationController::startListeningWith(const RunOverrides &overrides)
{
    if (!ensureSetupCompleted()) {
        return;
    }
    startDictation(overrides, [this, overrides] { m_session->startListeningWith(overrides); });
}

// A start still waiting for the push-to-talk delay or the microphone grant
// must not begin after the session it belongs to was stopped or cancelled.
void ApplicationController::dropPendingStart()
{
    m_gestures->dropDeferredStart();
    ++m_microphoneStartGeneration;
    m_microphoneStartPending = false;
}

void ApplicationController::stopListening()
{
    dropPendingStart();
    m_session->stopListening();
}

void ApplicationController::cancel()
{
    dropPendingStart();
    // The push-to-talk key that started the session may still be down; its
    // release must not act on a session that is already gone.
    m_gestures->forgetStartedSession();
    m_session->cancel();
}

void ApplicationController::showMain()
{
    if (!ensureSetupCompleted()) {
        return;
    }
    showMainWindow();
}

void ApplicationController::showSettings()
{
    if (!ensureSetupCompleted()) {
        return;
    }
    showSettingsWindow();
}

void ApplicationController::showSetup()
{
    showSetupAssistant();
}

void ApplicationController::quitApplication()
{
    // The bounded pump below dispatches timers and socket notifiers, so an
    // IPC "quit" arriving inside it re-enters here; once is enough.
    if (m_quitting) {
        return;
    }
    m_quitting = true;
    // Session teardown never resumes the media the session paused, so a quit
    // mid-dictation would leave the user's music paused. Cancel through
    // cancelForShutdown() — never stopListening(), whose Refining branch
    // delivers the fallback transcript into whatever window has focus — then
    // pump the event loop briefly: the media controllers resume players over
    // async D-Bus calls that would otherwise still be queued when the process
    // exits.
    dropPendingStart();
    if (m_session->state() != DictationState::Idle) {
        m_session->cancelForShutdown();
        QEventLoop resumeWindow;
        QTimer::singleShot(mediaResumeGraceMs, &resumeWindow, &QEventLoop::quit);
        resumeWindow.exec(QEventLoop::ExcludeUserInputEvents);
    }
    // A key save the keyring hasn't answered yet would go with the event loop.
    m_secrets->afterWrites([this] { emit quitRequested(); });
}

// Children are otherwise deleted in creation order, which puts the provider
// registry (owner of the transcriber and refiner) before the session that still
// points at them. Tear the dependents down first.
ApplicationController::~ApplicationController()
{
    // Status watchers are written each change, and deleting the recording and
    // the session below makes some; cut the IPC off from them first.
    disconnect(m_session, nullptr, m_ipcCommands, nullptr);
    disconnect(m_recording, nullptr, m_ipcCommands, nullptr);
    // The gestures ask the session whether one is active, and the other
    // shortcuts act on it; none may reach either once the session is gone.
    disconnect(m_shortcuts, nullptr, m_gestures, nullptr);
    disconnect(m_shortcuts, nullptr, this, nullptr);
    // It asks the recording whether one runs.
    if (m_calls) {
        disconnect(m_recording, nullptr, m_calls, nullptr);
    }
    delete m_updates;
    m_updates = nullptr;
    // Its models stop before the providers go.
    delete m_secondPasses;
    m_secondPasses = nullptr;
    delete m_recording;
    m_recording = nullptr;
    delete m_fileTranscription;
    m_fileTranscription = nullptr;
    delete m_session;
    m_session = nullptr;
}

void ApplicationController::completeSetup()
{
    m_settings->edit([](AppSettings &settings) {
        settings.setupCompleted = true;
        return true;
    });
    if (m_pendingTranscribeFiles.isEmpty()) {
        return;
    }
    // Queued, so the front end has closed its assistant and shown its window
    // before the Transcribe surface comes up over it.
    QTimer::singleShot(0, this, [this] {
        showTranscribeFiles(std::exchange(m_pendingTranscribeFiles, {}));
    });
}

void ApplicationController::setupAssistantClosed()
{
    if (!m_popupOnly && !heldFilesOpening()) {
        showMainWindow();
    }
}

bool ApplicationController::setupPending() const
{
    return m_frontEnd && !m_settings->dictationSnapshot().setupCompleted;
}

bool ApplicationController::ensureSetupCompleted()
{
    if (!setupPending()) {
        return true;
    }
    showSetupAssistant();
    return false;
}

} // namespace speecher
