#include "frontend/quick/host/QuickFrontEnd.h"

#include "app/ApplicationController.h"
#include "app/PhoneTransfer.h"
#include "app/PlatformComposition.h"
#include "app/TrayIcon.h"
#include "app/UpdateController.h"
#include "core/SettingsStore.h"
#include "dictation/DictationSession.h"
#include "frontend/quick/host/QuickPopupWindow.h"
#include "platform/InstalledApps.h"

#include <QApplication>
#include <QDebug>
#include <QDirIterator>
#include <QEvent>
#include <QFontDatabase>
#include <QQmlComponent>
#include <QQmlError>
#include <QQmlExtensionPlugin>
#include <QQuickImageProvider>
#include <QQuickItem>
#include <QQuickWindow>
#include <QStandardPaths>
#include <QTimer>

#include <utility>

// The UI's QML modules are linked in statically (cmake/QuickUi.cmake).
Q_IMPORT_QML_PLUGIN(Speecher_ThemePlugin)
Q_IMPORT_QML_PLUGIN(Speecher_DemoPlugin)
Q_IMPORT_QML_PLUGIN(Speecher_WordingPlugin)
Q_IMPORT_QML_PLUGIN(Speecher_ControlsPlugin)
Q_IMPORT_QML_PLUGIN(Speecher_BackendPlugin)
Q_IMPORT_QML_PLUGIN(Speecher_AppPlugin)
Q_IMPORT_QML_PLUGIN(Speecher_PopupPlugin)

namespace speecher {

namespace {

const QString appModule = QStringLiteral("Speecher.App");
// Long enough for a page that has just loaded to settle.
constexpr int grabDelayMs = 2000;

// Atkinson Hyperlegible Next and the Lucide icon font, which Theme names.
void registerFonts()
{
    QDirIterator fonts(QStringLiteral(":/speecher/assets"), {QStringLiteral("*.ttf")}, QDir::Files,
                       QDirIterator::Subdirectories);
    while (fonts.hasNext()) {
        const QString path = fonts.next();
        if (QFontDatabase::addApplicationFont(path) < 0) {
            qWarning().noquote() << "Could not load the UI font" << path;
        }
    }
}

// A test hook: SPEECHER_GRAB_MAIN_WINDOW=<file.png> saves the main window a
// moment after each time it is shown. A headless compositor lets no other
// client take a screenshot, so this is how the real window is checked.
void grabWhenAsked(QQuickWindow *window)
{
    const QString path = qEnvironmentVariable("SPEECHER_GRAB_MAIN_WINDOW");
    if (path.isEmpty()) {
        return;
    }
    QTimer::singleShot(grabDelayMs, window, [window, path] {
        if (!window->isVisible()) {
            return;
        }
        if (!window->grabWindow().save(path)) {
            qWarning().noquote() << "Could not save the main window to" << path;
        }
    });
}

// image://qr/<text in base64>: the text as a QR code from core's
// qrCodeImage, at most as large as asked for, for QrCode.qml.
class QrCodeImageProvider final : public QQuickImageProvider {
public:
    QrCodeImageProvider()
        : QQuickImageProvider(QQuickImageProvider::Image)
    {
    }

    QImage requestImage(const QString &id, QSize *size, const QSize &requestedSize) override
    {
        // Big enough to scan when nothing asks for a size.
        constexpr int defaultSide = 512;
        const QString text = QString::fromUtf8(QByteArray::fromBase64(id.toLatin1()));
        const QImage image = qrCodeImage(text, requestedSize.width() > 0 ? requestedSize.width() : defaultSide);
        if (size) {
            *size = image.size();
        }
        return image;
    }
};

// image://appicon/<key>: an installed app's icon by the key InstalledApps
// gave it, for AppIcon.qml. Where there is none it answers a 1×1 transparent
// image, since a null one makes QML warn, and AppIcon draws the app's
// initial for that. Loaded on the GUI thread: theme icons load nowhere else.
class AppIconProvider final : public QQuickImageProvider {
public:
    AppIconProvider()
        : QQuickImageProvider(QQuickImageProvider::Image)
    {
    }

    QImage requestImage(const QString &id, QSize *size, const QSize &requestedSize) override
    {
        constexpr int defaultSide = 64;
        QImage image = installedAppIcon(id, requestedSize.width() > 0 ? requestedSize.width() : defaultSide);
        if (image.isNull()) {
            image = QImage(1, 1, QImage::Format_ARGB32);
            image.fill(Qt::transparent);
        }
        if (size) {
            *size = image.size();
        }
        return image;
    }
};

// Lets go of the microphone test for the pages in the window, which has
// hidden or closed; a hidden window keeps its pages, so they can't.
void releaseTestIn(QuickAudio &audio, const QQuickWindow *window)
{
    for (QObject *holder : audio.testHolders()) {
        const auto *item = qobject_cast<const QQuickItem *>(holder);
        if (item && item->window() == window) {
            audio.releaseTest(holder);
        }
    }
}

} // namespace

void QuickFrontEnd::configureQmlEngine()
{
    // The engine's incremental garbage collector, with compiled QML, now and
    // then wipes objects the window is still building: on Windows (Qt 6.10)
    // and macOS (Qt 6.11) a page's controls lose their properties, and the
    // process can crash. A time limit of 0 collects in one pass instead,
    // which never did that in our tests. A setting already made wins.
    if (!qEnvironmentVariableIsSet("QV4_GC_TIMELIMIT")) {
        qputenv("QV4_GC_TIMELIMIT", "0");
    }
}

QuickFrontEnd::QuickFrontEnd(ApplicationController *controller, TrayIcon *tray, QObject *parent)
    : QObject(parent)
    , m_controller(controller)
    , m_tray(tray)
    , m_settings(controller)
    , m_appearance(controller)
    , m_audio(controller)
    , m_dictation(controller)
    , m_updates(controller, controller->updates())
    , m_transcription(controller)
    , m_virtualKeyboard(controller->settings())
    , m_removal(&m_virtualKeyboard, SpeecherRemoval::onThisComputer(controller))
    , m_system(controller, &m_settings, &m_virtualKeyboard, &m_removal)
    , m_phone(controller)
    , m_models(controller, &m_settings)
    , m_insights(controller)
    , m_history(controller)
    , m_recording(controller)
    , m_accounts(controller)
    , m_library(controller)
    , m_apps(controller)
    , m_navigation(nullptr)
{
    registerFonts();
    m_engine.addImageProvider(QStringLiteral("qr"), new QrCodeImageProvider);
    m_engine.addImageProvider(QStringLiteral("appicon"), new AppIconProvider);
    // Into the log with the rest, marked so a load's warnings are easy to find.
    m_engine.setOutputWarningsToStandardError(false);
    connect(&m_engine, &QQmlEngine::warnings, this, [](const QList<QQmlError> &warnings) {
        for (const QQmlError &warning : warnings) {
            qWarning().noquote() << "QML:" << warning.toString();
        }
    });
    QQmlComponent themeSetting(&m_engine, appModule, QStringLiteral("ThemeSetting"));
    m_themeSetting = themeSetting.create();
    if (!m_themeSetting) {
        qWarning().noquote() << "QML: could not follow the Theme setting:" << themeSetting.errorString();
    }
    m_popup = new QuickPopupWindow(&m_engine, controller->platform()->createPopupPositioner(nullptr), this);
    DictationSession *session = controller->session();
    connect(session, &DictationSession::popupShowRequested, m_popup, &QuickPopupWindow::show);
    connect(m_popup, &QuickPopupWindow::presented, session, &DictationSession::popupPresented);
    connect(&m_dictation, &QuickDictation::pageRequested, this, &QuickFrontEnd::showPage);
    // The popup's recording pill shows while a recording runs, when the
    // setting has it; the window hides once the pill has faded out.
    connect(&m_recording, &QuickRecording::stateChanged, this, [this, controller] {
        if (m_recording.state() != u"off" && controller->settings()->dictationSnapshot().recording.showPill) {
            m_popup->show(0);
        }
    });
    // The first recording ever, asked for from the tray or its shortcut,
    // waits for the consent notice on Recordings.
    connect(controller, &ApplicationController::recordingConsentNeeded, this,
            [this] { showPage(QStringLiteral("recordings")); });
    // A link in the setup assistant, or the popup's pill, opens its page in
    // Main, and the way back brings the assistant up again.
    connect(&m_navigation, &QuickNavigation::mainRequested, this, [this] { showPage({}); });
    connect(&m_navigation, &QuickNavigation::setupRequested, this, [this] {
        if (m_setup) {
            m_setup->raise();
            m_setup->requestActivate();
        }
    });
    connect(&m_updates, &QuickUpdates::whatsNewRequested, this, &QuickFrontEnd::showWhatsNew);
    // An update restart brings back the windows that were on screen, never
    // the microphone: the new process has no dictation gesture behind it.
    controller->updates()->setReopenMainWindowProvider([this] { return m_main && m_main->isVisible(); });
    controller->setFrontEnd(this);
}

QuickFrontEnd::~QuickFrontEnd()
{
    m_controller->setFrontEnd(nullptr);
    // The updater outlives this object and its windows.
    m_controller->updates()->setReopenMainWindowProvider({});
    // Going away is not the person closing setup.
    if (m_setup) {
        m_setup->disconnect(this);
    }
    // Before the engine their bindings run in.
    delete m_main;
    delete m_setup;
    delete m_popup;
    delete m_themeSetting;
}

void QuickFrontEnd::showMainWindow()
{
    // After an update, Main first opens on its news.
    if (!m_main && m_updates.whatsNewPending()) {
        showWhatsNew();
    } else {
        showPage({});
    }
}

void QuickFrontEnd::showWhatsNew()
{
    // whatsNew is the id of About's fold (schema/pages.js), which the
    // Settings dialog shows for it as for a row in it.
    m_navigation.goToRow(QStringLiteral("about"), QStringLiteral("whatsNew"));
    showPage({});
}

void QuickFrontEnd::showPage(const QString &pageId)
{
    // Before a first Main is made, so it builds only the page asked for:
    // building What's new on the way to another page would mark the news
    // seen.
    // Through go(), so asking for the page already showing lands on it again.
    if (!pageId.isEmpty()) {
        m_navigation.go(pageId);
    }
    if (!m_main) {
        m_main = createWindow(QStringLiteral("Main"));
        if (!m_main) {
            return;
        }
        // Main builds its other pages ahead between its frames. A test
        // builds only the pages it opens, unless it asks.
        m_engine.setIncubationController(m_main->incubationController());
        if (QStandardPaths::isTestModeEnabled()) {
            m_main->setProperty("buildsAhead", false);
        }
        // Startup work that would compete with the first paint waits for it.
        connect(m_main, &QQuickWindow::frameSwapped, m_controller, &ApplicationController::frontEndReady,
                Qt::SingleShotConnection);
        connect(m_main, &QWindow::visibleChanged, &m_audio, [this](bool visible) {
            if (!visible) {
                releaseTestIn(m_audio, m_main);
            }
        });
    }
    m_main->show();
    m_main->raise();
    m_main->requestActivate();
    grabWhenAsked(m_main);
}

void QuickFrontEnd::hideMainWindow()
{
    if (m_main) {
        m_main->hide();
    }
}

void QuickFrontEnd::showSettingsWindow()
{
    showMainWindow();
}

void QuickFrontEnd::showSetupAssistant(SetupAssistantPage)
{
    // Nothing asks for one page yet, so the assistant always starts at its
    // first step.
    if (!m_setup) {
        m_setup = createWindow(QStringLiteral("SetupAssistant"));
        if (!m_setup) {
            return;
        }
        connect(m_setup, &QWindow::visibleChanged, this, [this](bool visible) {
            if (!visible) {
                setupClosed();
            }
        });
    }
    m_setup->show();
    m_setup->raise();
    m_setup->requestActivate();
}

void QuickFrontEnd::showTranscribeFiles(const QStringList &paths)
{
    m_transcription.addFiles(paths);
    showPage(QStringLiteral("transcribe"));
}

void QuickFrontEnd::showDictationError(const QString &message, const PopupErrorAction &fix)
{
    m_dictation.showError(message, fix);
    m_popup->show(0);
}

void QuickFrontEnd::alert()
{
    QApplication::beep();
}

void QuickFrontEnd::notifyIfNoWindowShown(const QString &title, const QString &message, const QString &pageId)
{
    if ((m_main && m_main->isVisible()) || (m_setup && m_setup->isVisible())) {
        return;
    }
    m_tray->showMessage(title, message, [this, pageId] { showPage(pageId); });
}

QQuickWindow *QuickFrontEnd::createWindow(const QString &typeName)
{
    QQmlComponent component(&m_engine, appModule, typeName);
    QObject *object = component.create();
    auto *window = qobject_cast<QQuickWindow *>(object);
    if (!window) {
        qWarning().noquote() << "QML: could not open" << typeName + ":" << component.errorString();
        delete object;
        return nullptr;
    }
    // By its type, so a part inside can tell which window it is in
    // (FixSheet).
    window->setObjectName(typeName);
    window->installEventFilter(this);
    return window;
}

bool QuickFrontEnd::eventFilter(QObject *watched, QEvent *event)
{
    // Closing hides rather than destroys the native window: Qt's Wayland
    // window can be freed under a frame the render thread is still ending.
    if (event->type() == QEvent::Close) {
        event->ignore();
        static_cast<QQuickWindow *>(watched)->hide();
        return true;
    }
    return QObject::eventFilter(watched, event);
}

void QuickFrontEnd::setupClosed()
{
    // Finish and Skip setup saved what setup chose; closing it any other
    // way leaves it unsaved.
    m_settings.dropDraft();
    releaseTestIn(m_audio, m_setup);
    m_navigation.forgetReturnTo(QuickNavigation::setupOrigin);
    std::exchange(m_setup, nullptr)->deleteLater();
    m_controller->setupAssistantClosed();
}

} // namespace speecher
