// The whole Quick UI as the daemon shows it, over the real Backend, in light
// and dark: every page of Main and a few searches, every setup step and every
// popup state load and draw without a QML warning. A few checks of what ties
// the pages together follow: navigation, the Settings dialog, search, links,
// toasts, setup's draft and the popup's voice.
#include "common/service_order_rows.h"
#include "common/test_doubles.h"
#include "common/test_quick_windows.h"
#include "common/test_suites.h"
#include "common/apps_fixtures.h"
#include "common/vocabulary_entries.h"

#include "app/AppFrontEnd.h"
#include "app/ApplicationController.h"
#include "app/PlatformComposition.h"
#include "platform/GlobalShortcutBinder.h"
#include "app/TrayIcon.h"
#include "core/SettingsStore.h"
#include "core/SeenApps.h"
#include "core/settings/SpokenLanguages.h"
#include "core/history/HistoryStore.h"
#include "dictation/DictationSession.h"
#include "dictation/PopupPresentation.h"
#include "dictation/SelectionEditPresentation.h"
#include "frontend/quick/host/QuickFrontEnd.h"
#include "frontend/quick/host/QuickSettings.h"
#include "frontend/quick/host/QuickSystem.h"
#include "frontend/quick/host/ReflectedRange.h"
#ifdef SPEECHER_WITH_QUICK_CLEANUP
#include "app/LocalSetup.h"
#include "providers/LocalModelStore.h"
#include "providers/QuickCleanupEngine.h"
#endif

#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QJSValue>
#include <QSet>
#include <QPointer>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSGRendererInterface>
#include <QSignalSpy>
#if defined(Q_OS_MACOS)
#include <rhi/qrhi.h>
#endif

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <optional>
#include <utility>

using namespace speecher;
using speecher::test::findItem;
using speecher::test::drawFrames;
using speecher::test::letSettle;
using speecher::test::openWindow;

namespace {

// Whether the Theme that window draws with is dark.
bool themeIsDark(QQuickWindow *window)
{
    QObject *theme = qmlEngine(window)->singletonInstance<QObject *>(QStringLiteral("Speecher.Theme"), QStringLiteral("Theme"));
    return theme && theme->property("dark").toBool();
}

// Where UX review screenshots go, or empty for none.
QString captureDir()
{
    return qEnvironmentVariable("SPEECHER_UI_CAPTURE_DIR");
}

// Saves window as <theme>-NN-<step>.png in captureDir(), first making it
// tall enough that its page shows whole. With the Settings dialog open, its
// page is the one captured, as the window shows it: the dialog doesn't grow
// past its size, so its page scrolls instead. A step can set the window's
// "captureWidth" property for its own capture, and "captureHeight" for a
// window at least that tall; the next one is 1100 by 820.
void capture(QQuickWindow *window, int index, const QString &step)
{
    const QVariant asked = window->property("captureWidth");
    const int width = asked.isValid() ? asked.toInt() : 1100;
    const QVariant askedHeight = window->property("captureHeight");
    const int height = askedHeight.isValid() ? askedHeight.toInt() : 820;
    window->setProperty("captureWidth", QVariant());
    window->setProperty("captureHeight", QVariant());
    // Searched from the last child first, so the dialog's page, over Main's,
    // is found before it.
    QQuickItem *scroll = nullptr;
    QList<QQuickItem *> items{window->contentItem()};
    while (!items.isEmpty() && !scroll) {
        QQuickItem *item = items.takeLast();
        items += item->childItems();
        if (item->objectName() == QLatin1String("pageScroll") && item->isVisible()) {
            scroll = item;
        }
    }
    QVERIFY(scroll);
    bool inDialog = false;
    for (QQuickItem *item = scroll; item; item = item->parentItem()) {
        inDialog = inDialog || item->objectName() == QLatin1String("settingsDialog");
    }
    const auto overflow = [scroll, inDialog] {
        return inDialog ? 0 : scroll->property("contentHeight").toReal() - scroll->height();
    };
    // Waits until the window and the page hold their heights: a window
    // manager can apply a resize late, and a page can grow a little as it
    // lays out at the new height, easing there (Grow).
    const auto settle = [&overflow] {
        letSettle();
        for (int wait = 0; wait < 20; ++wait) {
            const qreal before = overflow();
            QTest::qWait(50);
            if (overflow() == before) {
                return;
            }
        }
    };
    for (int fit = 0; fit < 5 && (fit == 0 || overflow() > 0); ++fit) {
        window->resize(width, inDialog ? height : std::max(height, int(std::ceil(window->height() + overflow()))));
        settle();
    }
    // Under a pixel is the window's whole-pixel height rounding a
    // fractional page height.
    QVERIFY2(overflow() < 1, qPrintable(QStringLiteral("%1 is cut off by %2 px").arg(step).arg(overflow())));
    const QString slug = step.toLower().replace(QRegularExpression(QStringLiteral("[^a-z0-9]+")), QStringLiteral("-"));
    const QString file = QStringLiteral("%1-%2-%3.png").arg(QLatin1String(QTest::currentDataTag())).arg(index, 2, 10, QLatin1Char('0')).arg(slug);
    QVERIFY(QDir().mkpath(captureDir()));
    QVERIFY(window->grabWindow().save(QDir(captureDir()).filePath(file)));
}

// Runs each step and draws it, so a warning a step causes fails the test
// there; the log names the step. A step that fails stops the rest, which may
// rely on what it found. With captureDir() set, lets the window settle and
// saves it after each step; without, settles once at the end, for a warning
// from something still loading.
void runSteps(const QList<std::pair<QString, std::function<void()>>> &steps, QQuickWindow *window = nullptr)
{
    const bool capturing = window && !captureDir().isEmpty();
    for (int i = 0; i < steps.size(); ++i) {
        const auto &[name, step] = steps.at(i);
        qInfo().noquote() << "step:" << name;
        step();
        if (QTest::currentTestFailed()) {
            return;
        }
        if (!capturing) {
            drawFrames();
            continue;
        }
        letSettle();
        capture(window, i, name);
        if (QTest::currentTestFailed()) {
            return;
        }
    }
    if (!capturing) {
        letSettle();
    }
}

// The search palette's results for query: { id, trail } of each.
QList<std::pair<QString, QString>> searchResults(QObject *search, const QString &query)
{
    search->setProperty("query", query);
    QList<std::pair<QString, QString>> results;
    for (const QVariant &result : search->property("results").value<QJSValue>().toVariant().toList()) {
        const QVariantMap map = result.toMap();
        results.append({map.value(QStringLiteral("id")).toString(), map.value(QStringLiteral("trail")).toString()});
    }
    return results;
}

// The SchemaRow for rowId in window, or null.
QQuickItem *schemaRow(QQuickItem *root, const QString &rowId)
{
    QList<QQuickItem *> items{root};
    while (!items.isEmpty()) {
        QQuickItem *item = items.takeLast();
        items += item->childItems();
        if (item->property("rowId").toString() == rowId) {
            return item;
        }
    }
    return nullptr;
}

QQuickItem *schemaRow(QQuickWindow *window, const QString &rowId)
{
    return schemaRow(window->contentItem(), rowId);
}

// The entry for pageId in the sidebar, or in the Settings dialog's list for
// a dialog page, or null.
QQuickItem *navEntry(QQuickWindow *window, const QString &pageId)
{
    return findItem(window->contentItem(), QStringLiteral("nav_") + pageId);
}

// Whether item is under the item named name.
bool isInside(QQuickItem *item, const QString &name)
{
    for (; item; item = item->parentItem()) {
        if (item->objectName() == name) {
            return true;
        }
    }
    return false;
}

// Scrolls the view item is in so its middle is in the middle of the view,
// as far as the view goes, then clicks there in window as a person does.
void clickInView(QQuickWindow *window, QQuickItem *item)
{
    QVERIFY(item && item->isVisible());
    const auto middle = [item] { return item->mapToScene(QPointF(item->width() / 2, item->height() / 2)); };
    // A page still laying out, as one whose sign-in checks have just come
    // back, can grow above the item after the scroll and carry it out of
    // the window again; the scroll is then made again.
    for (int attempt = 0; attempt < 5; ++attempt) {
        for (QQuickItem *p = item->parentItem(); p; p = p->parentItem()) {
            if (p->inherits("QQuickFlickable")) {
                const auto *content = p->property("contentItem").value<QQuickItem *>();
                const qreal origin = p->property("originY").toReal();
                const qreal end = std::max(origin, origin + p->property("contentHeight").toReal() - p->height());
                const qreal y = item->mapToItem(content, QPointF(0, item->height() / 2)).y();
                p->setProperty("contentY", std::clamp(y - p->height() / 2, origin, end));
                break;
            }
        }
        letSettle();
        if (QRectF(QPointF(), QSizeF(window->size())).contains(middle())) {
            break;
        }
    }
    QVERIFY2(QRectF(QPointF(), QSizeF(window->size())).contains(middle()),
             qPrintable(QStringLiteral("%1 is at %2, %3, outside its window").arg(item->objectName()).arg(middle().x()).arg(middle().y())));
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, middle().toPoint());
}

// A desktop that gives global shortcuts, or one that gives none, whatever
// this desktop does. One that gives them binds any keys it is asked to.
class FakeShortcutBinder final : public GlobalShortcutBinder {
public:
    FakeShortcutBinder(bool supported, GlobalShortcutRole role, QObject *parent)
        : GlobalShortcutBinder(actionFor(role), parent)
        , m_supported(supported)
    {
    }
    bool supported() const override { return m_supported; }
    QString unsupportedReason() const override { return m_supported ? QString() : QStringLiteral("No shortcuts here."); }
    void bind() override {}
    ShortcutBinding shortcut() const override { return m_shortcut; }
    bool setShortcut(const ShortcutBinding &shortcut, QString *) override
    {
        m_shortcut = shortcut;
        emit bindingChanged();
        return true;
    }

private:
    bool m_supported;
    ShortcutBinding m_shortcut;
};

// Opens Models on a service's panel (chatgpt, claude, computer, servers,
// cliproxy), as its name in the catalog does, and returns the panel once it
// shows, or null.
QQuickItem *openServicePanel(QQuickWindow *main, QuickNavigation *navigation, const QString &group)
{
    navigation->goToRow(QStringLiteral("models"), QStringLiteral("service:") + group);
    QQuickItem *panel = nullptr;
    const bool shown = QTest::qWaitFor([&] {
        panel = findItem(main->contentItem(), QStringLiteral("servicePanel"));
        return panel && panel->property("shown").toBool();
    });
    return shown ? panel : nullptr;
}

#ifdef SPEECHER_WITH_QUICK_CLEANUP
void placeQuickCleanupDownload(const ApplicationController &controller)
{
    const QDir folder(quickCleanupModelDirectory(controller.localModelStore()->directory()));
    QVERIFY(folder.mkpath(QStringLiteral(".")));
    for (const char *name : {"cleanup_tagger_v3.int8.onnx", "runtime.json", "tokenizer.json"}) {
        QFile file(folder.filePath(QLatin1String(name)));
        QVERIFY(file.open(QIODevice::WriteOnly));
    }
}
#endif

// This platform, but a Recording's microphone and system audio are fakes
// the test drives, so the Recordings page and the pill can be seen in each
// state of a real recording. With shortcuts set, its desktop gives global
// shortcuts or none, as FakeShortcutBinder does.
class RecordingPlatform final : public PlatformComposition {
public:
    QString ipcListenName() const override { return m_platform->ipcListenName(); }
    QStringList ipcConnectCandidates() const override { return m_platform->ipcConnectCandidates(); }
    QString detachedExecutablePath() const override { return m_platform->detachedExecutablePath(); }
    QString outputSummary() const override { return m_platform->outputSummary(); }
    QList<AudioInputDeviceInfo> availableAudioInputDevices() const override { return m_platform->availableAudioInputDevices(); }
    AudioInput *createAudioInput(SettingsStore *settings, QObject *parent) const override
    {
        return m_platform->createAudioInput(settings, parent);
    }
    AudioInput *createRecordingAudioInput(SettingsStore *, QObject *parent) const override
    {
        return microphone = new test::FakeAudioInput(parent);
    }
    bool recordsSystemAudio() const override { return true; }
    AudioInput *createSystemAudioInput(QObject *parent) const override { return systemAudio = new test::FakeAudioInput(parent); }
    MediaController *createMediaController(QObject *parent) const override { return m_platform->createMediaController(parent); }
    AudioMuffler *createAudioMuffler(QObject *parent) const override { return m_platform->createAudioMuffler(parent); }
    TargetProvider *createTargetProvider(QObject *parent) const override { return m_platform->createTargetProvider(parent); }
    ScreenshotContextProvider *createScreenshotContextProvider(QObject *parent) const override
    {
        return m_platform->createScreenshotContextProvider(parent);
    }
    TextDeliveryAdapter *createTextDelivery(TargetProvider *targetProvider, QObject *parent) const override
    {
        return m_platform->createTextDelivery(targetProvider, parent);
    }
    PopupPositioner *createPopupPositioner(QObject *parent) const override { return m_platform->createPopupPositioner(parent); }
    GlobalShortcutBinder *createGlobalShortcutBinder(GlobalShortcutRole role, SettingsStore *settings,
                                                     QObject *parent) const override
    {
        return shortcuts ? new FakeShortcutBinder(*shortcuts, role, parent)
                         : m_platform->createGlobalShortcutBinder(role, settings, parent);
    }
    AccessibilityState accessibilityState() const override { return m_platform->accessibilityState(); }
    bool requestAccessibility(QString *error) const override { return m_platform->requestAccessibility(error); }
    bool enableAccessibilityPermanently(QString *error) const override
    {
        return m_platform->enableAccessibilityPermanently(error);
    }

    mutable QPointer<test::FakeAudioInput> microphone;
    mutable QPointer<test::FakeAudioInput> systemAudio;
    std::optional<bool> shortcuts;

private:
    std::shared_ptr<const PlatformComposition> m_platform = platformComposition();
};

} // namespace

class QuickPagesTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase()
    {
        // Frames without a GPU, so a shown window really renders one.
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
        // The UI's own fonts, which only the app carries. Without them the
        // offscreen platform on Windows has no font at all, and text
        // measures nothing like what the app draws.
        QDirIterator fonts(QStringLiteral(SPEECHER_SOURCE_DIR "/src/frontend/quick/assets"), {QStringLiteral("*.ttf")}, QDir::Files,
                           QDirIterator::Subdirectories);
        while (fonts.hasNext()) {
            QVERIFY(QFontDatabase::addApplicationFont(fonts.next()) >= 0);
        }
    }

    void init()
    {
        SettingsStore settings;
        settings.raw().clear();
        // QuickFrontEnd logs every warning the engine reports as "QML: …".
        // The rest are what the offscreen platform lacks: a tray, layer shell
        // and window masks.
        QTest::failOnWarning(QRegularExpression(QStringLiteral("^QML:")));
    }

    void everyPageAndSearchLoads_data() { themes(); }
    void everyPageAndSearchLoads()
    {
        QFETCH(QString, theme);
        // History, Recordings and Home show real entries: dictations, a
        // file and a recording that missed some of the call, in a History
        // in memory, on a pinned today.
        qputenv("SPEECHER_HISTORY_SEED", QFINDTESTDATA("data/history/seed.json").toUtf8());
        qputenv("SPEECHER_INSIGHTS_TODAY", "2026-11-08");
        const auto unseed = qScopeGuard([] {
            qunsetenv("SPEECHER_HISTORY_SEED");
            qunsetenv("SPEECHER_INSIGHTS_TODAY");
        });
        // A desktop that gives no shortcuts, so Shortcuts leads with the
        // commands.
        const auto platform = std::make_shared<RecordingPlatform>();
        platform->shortcuts = false;
        ApplicationController controller(true, platform);
        QuickSettings settings(&controller);
        settings.set(QStringLiteral("themeControl"), theme);
        // Orders whose rows show every kind of choice: a named model, a
        // server's, a later service's language, thinking and speed.
        settings.set(QStringLiteral("speechServices"),
                     test::serviceOrder({QStringLiteral("claude"), QStringLiteral("codex"), QStringLiteral("endpoint")}));
        settings.set(QStringLiteral("refinementServices"),
                     test::serviceOrder({QStringLiteral("openai"), QStringLiteral("anthropic"), QStringLiteral("local")}));
        // Apps, Pasting and Writing profiles show what an App and an App
        // Type set, and Add app the apps dictated into.
        controller.settings()->edit([](AppSettings &draft) {
            AppEntry gmail = test::textApp(QStringLiteral("Gmail"), std::nullopt, WritingProfile::Email);
            gmail.matches = {{AppMatchKind::WindowTitle, QStringLiteral("Gmail")}};
            gmail.pasting.steps = DeliverySteps{.insert = false, .press = false, .keep = true};
            draft.apps.apps = {test::idApp(QStringLiteral("org.kde.kate"), WritingProfile::Personal,
                                           {DeliverySteps{.insert = true, .press = true, .keep = false}, PasteKeyCombo::WithShift}),
                               gmail};
            draft.apps.apps.first().name = QStringLiteral("Kate");
            // Privacy & data lists an app kept out of History.
            draft.apps.apps.first().history = HistoryKeep::Stats;
            draft.apps.types[1].writingProfile = WritingProfile::Work;
            // Writing profiles shows Work with services of its own, a
            // refinement server's model typed, a built-in rule switched off
            // and a rule of yours switched on.
            draft.refinement.rules = {{QStringLiteral("custom_rule_sign"), QStringLiteral("Sign off"),
                                       QStringLiteral("End with Thanks and my first name.")}};
            for (WritingProfileSettings &profile : draft.refinement.writingProfiles) {
                if (profile.profile == WritingProfile::Work) {
                    profile.speechFirst = ServiceChoice{QStringLiteral("codex")};
                    profile.refinementFirst = ServiceChoice{QStringLiteral("endpoint"), QStringLiteral("qwen3:8b")};
                    profile.rules = {{QStringLiteral("fillers"), false}, {QStringLiteral("custom_rule_sign"), true}};
                }
            }
            // Vocabulary shows each kind: a key term with a context, one
            // limited to a profile, a snippet over several lines, one
            // limited to an App, and a Learned Correction with its evidence.
            VocabularyEntry kubernetes{QStringLiteral("Kubernetes")};
            kubernetes.context = QStringLiteral("The container platform");
            kubernetes.frequency = 12;
            VocabularyEntry lucia{QStringLiteral("Lúcia")};
            lucia.profiles = {WritingProfile::Personal};
            lucia.keyTerm = false;
            VocabularyEntry signature = test::replacementEntry(QStringLiteral("sign off"),
                                                               QStringLiteral("Best,\nEnzo\nSent {date}"));
            signature.profiles = {WritingProfile::Email};
            VocabularyEntry inKate = test::replacementEntry(QStringLiteral("todo"), QStringLiteral("// TODO(enzo):"));
            inKate.id = QStringLiteral("snippet-kate");
            inKate.apps = {draft.apps.apps.first().id};
            VocabularyEntry learned = test::learnedEntry(QStringLiteral("cute"), QStringLiteral("Qt"),
                                                         QStringLiteral("org.kde.kate"), QStringLiteral("learned-qt"));
            learned.evidenceCount = 3;
            draft.vocabulary = {kubernetes, lucia, signature, inKate, learned};
            return true;
        });
        DictationRecord seen{QDateTime::currentDateTime(), 1000, 3, QStringLiteral("Slack")};
        seen.applicationId = QStringLiteral("slack");
        controller.seenApps()->record(seen);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        QCOMPARE(themeIsDark(main), theme == QLatin1String("dark"));
        QQmlEngine *engine = qmlEngine(main);
        auto *navigation = engine->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        auto *schema = engine->singletonInstance<QObject *>(QStringLiteral("Speecher.Wording"), QStringLiteral("Schema"));
        auto *search = main->findChild<QObject *>(QStringLiteral("searchPalette"));
        QVERIFY(navigation && schema && search);
        const QVariantList pages = schema->property("pages").value<QJSValue>().toVariant().toList();
        QVERIFY(pages.size() > 10);

        QList<std::pair<QString, std::function<void()>>> steps;
        // A page of the Settings dialog opens in the dialog over the page
        // Main shows.
        for (const QVariant &page : pages) {
            const QString id = page.toMap().value(QStringLiteral("id")).toString();
            const bool dialog = page.toMap().value(QStringLiteral("dialog")).toBool();
            steps.append({QStringLiteral("page ") + id, [navigation, id, dialog] {
                              navigation->go(id);
                              QCOMPARE(dialog ? navigation->dialogPage() : navigation->current(), id);
                          }});
        }
        // Rows land on their pages, a dialog page's in the dialog.
        for (const auto &[row, page] : {std::pair{QStringLiteral("themeControl"), QStringLiteral("general")},
                                        std::pair{QStringLiteral("microphoneAccess"), QStringLiteral("audio")},
                                        std::pair{QStringLiteral("otherAppsProfile"), QStringLiteral("writing")},
                                        std::pair{QStringLiteral("appsPasteDifferently"), QStringLiteral("pasting")},
                                        std::pair{QStringLiteral("speechEndpointUrl"), QStringLiteral("models")},
                                        std::pair{QStringLiteral("pressPasteKeys"), QStringLiteral("pasting")},
                                        std::pair{QStringLiteral("recordingFolder"), QStringLiteral("recordings")},
                                        std::pair{QStringLiteral("recordingAutoStop"), QStringLiteral("recordings")},
                                        std::pair{QStringLiteral("historyKeeps"), QStringLiteral("privacy")}}) {
            steps.append({QStringLiteral("row ") + row, [navigation, row, page] {
                              navigation->goToRow(page, row);
                              QCOMPARE(QuickNavigation::isDialogPage(page) ? navigation->dialogPage() : navigation->current(), page);
                              QTRY_COMPARE(navigation->pendingRow(), QString());
                          }});
        }
        for (const QString &query : {QStringLiteral("shortcut"), QStringLiteral("api key"), QStringLiteral("paste"), QStringLiteral("refinement"),
                                    QStringLiteral("app type"), QStringLiteral("quarterly deck"), QStringLiteral("zzz no match")}) {
            steps.append({QStringLiteral("search ") + query, [search, query] {
                              QMetaObject::invokeMethod(search, "open");
                              search->setProperty("query", query);
                          }});
        }
        // The search above ran over the Settings dialog, still open on the
        // last row's page. "Settings" finds the dialog's pages, and they
        // and their rows show the path to them.
        steps.append({QStringLiteral("search paths"), [search, navigation] {
                          QCOMPARE(navigation->dialogPage(), QStringLiteral("privacy"));
                          QMetaObject::invokeMethod(search, "open");
                          const auto settings = searchResults(search, QStringLiteral("settings"));
                          QVERIFY(settings.contains(std::pair{QStringLiteral("pasting"), QStringLiteral("Settings › Pasting")}));
                          // A page in the sidebar has no path, and Writing
                          // is found by the pages it took the place of.
                          QVERIFY(searchResults(search, QStringLiteral("refinement"))
                                      .contains(std::pair{QStringLiteral("writing"), QString()}));
                          const auto child = searchResults(search, QStringLiteral("spelling"));
                          QVERIFY(std::any_of(child.cbegin(), child.cend(), [](const auto &result) {
                              return result.second == QStringLiteral("Vocabulary, Your vocabulary");
                          }));
                          // Vocabulary is a page of its own, and its entries
                          // are found by what they write.
                          QVERIFY(searchResults(search, QStringLiteral("vocabulary"))
                                      .contains(std::pair{QStringLiteral("vocabulary"), QString()}));
                          QVERIFY(searchResults(search, QStringLiteral("TODO(enzo)"))
                                      .contains(std::pair{QStringLiteral("vocab:snippet-kate"),
                                                          QStringLiteral("Vocabulary, Your vocabulary")}));
                          // This desktop gives no shortcuts, so the
                          // commands are on the page, not in its fold.
                          QVERIFY(searchResults(search, QStringLiteral("keybinding"))
                                      .contains(std::pair{QStringLiteral("startCommand"), QStringLiteral("Settings › Shortcuts")}));
                          // Recordings is a page of its own, and its settings
                          // are found by what they do.
                          QVERIFY(searchResults(search, QStringLiteral("recordings"))
                                      .contains(std::pair{QStringLiteral("recordings"), QString()}));
                          QVERIFY(searchResults(search, QStringLiteral("silence"))
                                      .contains(std::pair{QStringLiteral("recordingAutoStop"),
                                                          QStringLiteral("Recordings, Recording settings")}));
                          // Privacy & data is in Settings, and holds what
                          // Speecher keeps.
                          QVERIFY(searchResults(search, QStringLiteral("privacy"))
                                      .contains(std::pair{QStringLiteral("privacy"), QStringLiteral("Settings › Privacy & data")}));
                          QVERIFY(searchResults(search, QStringLiteral("what speecher keeps"))
                                      .contains(std::pair{QStringLiteral("historyKeeps"),
                                                          QStringLiteral("Settings › Privacy & data")}));
                          // A fold is found by its title, with its page's
                          // path, and a row in it with the fold's.
                          QVERIFY(searchResults(search, QStringLiteral("microphone timing"))
                                      .contains(std::pair{QStringLiteral("microphoneTiming"), QStringLiteral("Settings › Audio")}));
                          QVERIFY(searchResults(search, QStringLiteral("audio before you speak"))
                                      .contains(std::pair{QStringLiteral("preRollMs"), QStringLiteral("Settings › Audio › Microphone timing")}));
                          // Models is a page of its own, with no path; it finds
                          // each service, which opens its panel, and each model,
                          // under its service.
                          QVERIFY(searchResults(search, QStringLiteral("models"))
                                      .contains(std::pair{QStringLiteral("models"), QString()}));
                          QVERIFY(searchResults(search, QStringLiteral("claude"))
                                      .contains(std::pair{QStringLiteral("service:claude"), QStringLiteral("Models")}));
                          QVERIFY(searchResults(search, QStringLiteral("deepgram"))
                                      .contains(std::pair{QStringLiteral("model:speech/claude"), QStringLiteral("Models, Claude")}));
                      }});
        steps.append({QStringLiteral("close search"), [search] { QMetaObject::invokeMethod(search, "close"); }});
        // History with a dictation open, then a file's entry, then the
        // recording's reader.
        const auto openRow = [main](qint64 id) {
            QQuickItem *row = nullptr;
            QTRY_VERIFY((row = findItem(main->contentItem(), QStringLiteral("historyRow_%1").arg(id))));
            QMetaObject::invokeMethod(row, "clicked");
        };
        const auto newest = [&controller](HistoryKind kind) {
            HistoryQuery query;
            query.kinds = {kind};
            query.limit = 1;
            return controller.history()->search(query).first().entry.id;
        };
        steps.append({QStringLiteral("history with an entry open"), [navigation, &openRow, &newest] {
                          navigation->go(QStringLiteral("history"));
                          openRow(newest(HistoryKind::Dictation));
                      }});
        // A file opens in the reader, as a recording does.
        steps.append({QStringLiteral("history with a file open"), [&openRow, &newest, main] {
                          const qint64 file = newest(HistoryKind::File);
                          openRow(file);
                          QQuickItem *reader = nullptr;
                          QTRY_VERIFY((reader = findItem(main->contentItem(), QStringLiteral("entryReader"))));
                          QTRY_COMPARE(reader->property("entryId").toLongLong(), file);
                          QVERIFY(findItem(reader, QStringLiteral("transcribeAgain")));
                      }});
        steps.append({QStringLiteral("history with a recording open"), [navigation, main, &newest] {
                          navigation->goToRow(QStringLiteral("history"), QStringLiteral("recording:%1").arg(newest(HistoryKind::Recording)));
                          QQuickItem *ending = nullptr;
                          QTRY_VERIFY((ending = findItem(main->contentItem(), QStringLiteral("recordingEnding"))));
                          QTRY_VERIFY(ending->isVisible());
                      }});
        auto *system = engine->singletonInstance<QuickSystem *>(QStringLiteral("Speecher.Backend"), QStringLiteral("System"));
        QVERIFY(system);
        steps.append({QStringLiteral("vocabulary screen sharing"), [navigation, main, system, &settings] {
                          settings.set(QStringLiteral("correctionLearningControl"), QStringLiteral("screen"));
                          navigation->goToRow(QStringLiteral("vocabulary"), QStringLiteral("correctionLearningControl"));
                          QTRY_COMPARE(navigation->pendingRow(), QString());
                          QQuickItem *source = schemaRow(main, QStringLiteral("screenLearningSource"));
                          QVERIFY(source);
                          QCOMPARE(source->isVisible(), system->hasScreenLearning());
                          QVERIFY(!system->screenConnected());
                          if (source->isVisible()) {
                              const QString help = source->property("help").toString();
                              QVERIFY(help.contains(QStringLiteral("cloud")));
                              QVERIFY(help.contains(QStringLiteral("transcript")));
                              QVERIFY(help.contains(QStringLiteral("images")));
                          }
                      }});
        // For review, a speech service's Fix sheet over Speech to text, then
        // Apps with an app's editor open, then with Add app's picker open.
        if (!captureDir().isEmpty()) {
            // Models: both views, Edit order open, a model's menu, each
            // service's panel, and a row as a narrow window lays it out.
            const auto modelsPage = [main] { return findItem(main->contentItem(), QStringLiteral("modelsPage")); };
            steps.append({QStringLiteral("models cleanup view"), [navigation, &modelsPage] {
                              navigation->go(QStringLiteral("models"));
                              QTRY_VERIFY(modelsPage());
                              modelsPage()->setProperty("view", QStringLiteral("refinement"));
                          }});
            steps.append({QStringLiteral("models edit order"), [main, &modelsPage] {
                              modelsPage()->setProperty("view", QStringLiteral("speech"));
                              QQuickItem *edit = findItem(main->contentItem(), QStringLiteral("speechEditOrder"));
                              QVERIFY(edit);
                              QMetaObject::invokeMethod(edit, "clicked");
                          }});
            steps.append({QStringLiteral("models menu"), [main] {
                              QQuickItem *edit = findItem(main->contentItem(), QStringLiteral("speechEditOrder"));
                              QMetaObject::invokeMethod(edit, "clicked");
                              QQuickItem *row = findItem(main->contentItem(), QStringLiteral("modelRow_model:speech/codex"));
                              QVERIFY(row);
                              QMetaObject::invokeMethod(findItem(row, QStringLiteral("modelMenu")), "clicked");
                          }});
            // A wide window keeps each row's action beside its facts; a
            // narrow one moves it under the note.
            steps.append({QStringLiteral("models wide window"), [main] {
                              // The menu above closes, as a click elsewhere closes it.
                              QTest::keyClick(main, Qt::Key_Escape);
                              main->setProperty("captureWidth", 1440);
                          }});
            steps.append({QStringLiteral("models narrow window"), [main] { main->setProperty("captureWidth", 900); }});
            for (const char *group : {"chatgpt", "claude", "computer", "codex", "servers", "cliproxy"}) {
                steps.append({QStringLiteral("models panel ") + QLatin1String(group), [main, navigation, group] {
                                  QVERIFY(openServicePanel(main, navigation, QLatin1String(group)));
                              }});
            }
            steps.append({QStringLiteral("close models panel"), [main] {
                              QMetaObject::invokeMethod(findItem(main->contentItem(), QStringLiteral("servicePanel")), "close");
                          }});
            // Writing: each section as its jump bar scrolls to it, a
            // profile in the side panel, an app's editor, the App Types
            // open, a rule's form and Add app's picker.
            for (int section = 0; section < 5; ++section) {
                steps.append({QStringLiteral("writing jump %1").arg(section), [navigation, main, section] {
                                  navigation->go(QStringLiteral("writing"));
                                  QQuickItem *bar = nullptr;
                                  QTRY_VERIFY((bar = findItem(main->contentItem(), QStringLiteral("jumpBar"))));
                                  QMetaObject::invokeMethod(bar, "picked", Q_ARG(int, section));
                              }});
            }
            steps.append({QStringLiteral("writing profile panel"), [main] {
                              QQuickItem *card = findItem(main->contentItem(), QStringLiteral("profileCard_work"));
                              QVERIFY(card);
                              QMetaObject::invokeMethod(card, "clicked");
                          }});
            steps.append({QStringLiteral("writing panel closed"), [main] {
                              QMetaObject::invokeMethod(findItem(main->contentItem(), QStringLiteral("profilePanel")), "close");
                          }});
            steps.append({QStringLiteral("writing with an app's editor open"), [navigation, main] {
                              navigation->goToRow(QStringLiteral("writing"), QStringLiteral("appentry:app:org.kde.kate"));
                              QTRY_VERIFY(findItem(main->contentItem(), QStringLiteral("appentry:app:org.kde.kate")));
                          }});
            steps.append({QStringLiteral("writing with the app types open"), [navigation] {
                              navigation->goToRow(QStringLiteral("writing"), QStringLiteral("apptype:terminal"));
                          }});
            steps.append({QStringLiteral("writing with a rule's form"), [navigation] {
                              navigation->goToRow(QStringLiteral("writing"), QStringLiteral("rule:custom_rule_sign"));
                          }});
            steps.append({QStringLiteral("writing with the picker open"), [navigation] {
                              navigation->goToRow(QStringLiteral("writing"), QStringLiteral("addApp"));
                          }});
            steps.append({QStringLiteral("vocabulary with an entry open"), [navigation, main] {
                              navigation->goToRow(QStringLiteral("vocabulary"), QStringLiteral("vocab:learned-qt"));
                              QTRY_VERIFY(findItem(main->contentItem(), QStringLiteral("vocab:learned-qt")));
                          }});
            steps.append({QStringLiteral("vocabulary limited to Kate"), [navigation] {
                              navigation->goToRow(QStringLiteral("vocabulary"), QStringLiteral("vocabularyFor:app/app:org.kde.kate"));
                          }});
#ifdef SPEECHER_WITH_QUICK_CLEANUP
            // Quick cleanup: its group still to download and its panel, then
            // downloaded and first at High, with its panel, Writing's note
            // and a profile's rules note; the order and level go back after.
            steps.append({QStringLiteral("models quick cleanup to download"), [navigation, main] {
                              navigation->goToRow(QStringLiteral("models"), QStringLiteral("model:refinement/quickcleanup"));
                              QTRY_VERIFY(findItem(main->contentItem(), QStringLiteral("modelGroup_quickcleanup")));
                          }});
            steps.append({QStringLiteral("models panel quickcleanup"), [main, navigation] {
                              QVERIFY(openServicePanel(main, navigation, QStringLiteral("quickcleanup")));
                          }});
            steps.append({QStringLiteral("models quick cleanup in use"), [main, navigation, &controller, &settings] {
                              QMetaObject::invokeMethod(findItem(main->contentItem(), QStringLiteral("servicePanel")), "close");
                              placeQuickCleanupDownload(controller);
                              settings.set(QStringLiteral("refinementServices"),
                                           test::serviceOrder({QStringLiteral("quickcleanup"), QStringLiteral("openai")}));
                              settings.set(QStringLiteral("cleanupLevel"), QStringLiteral("strong_polish"));
                              navigation->goToRow(QStringLiteral("models"), QStringLiteral("model:refinement/quickcleanup"));
                          }});
            steps.append({QStringLiteral("models panel quickcleanup in use"), [main, navigation] {
                              QVERIFY(openServicePanel(main, navigation, QStringLiteral("quickcleanup")));
                          }});
            steps.append({QStringLiteral("writing with quick cleanup at high"), [main, navigation] {
                              QMetaObject::invokeMethod(findItem(main->contentItem(), QStringLiteral("servicePanel")), "close");
                              navigation->go(QStringLiteral("writing"));
                              QQuickItem *note = nullptr;
                              QTRY_VERIFY((note = findItem(main->contentItem(), QStringLiteral("quickCleanupHigh"))) && note->isVisible());
                          }});
            steps.append({QStringLiteral("writing profile rules with quick cleanup"), [main, navigation] {
                              navigation->goToRow(QStringLiteral("writing"), QStringLiteral("profile:personal"));
                              QQuickItem *note = nullptr;
                              QTRY_VERIFY((note = findItem(main->contentItem(), QStringLiteral("quickCleanupRules"))) && note->isVisible());
                          }});
            steps.append({QStringLiteral("writing profile closed after quick cleanup"), [main, &settings] {
                              QMetaObject::invokeMethod(findItem(main->contentItem(), QStringLiteral("profilePanel")), "close");
                              settings.set(QStringLiteral("refinementServices"),
                                           test::serviceOrder({QStringLiteral("openai"), QStringLiteral("anthropic"), QStringLiteral("local")}));
                              settings.set(QStringLiteral("cleanupLevel"), QStringLiteral("balanced"));
                          }});
#endif
            // The sidebar's foot while no speech service can run and
            // nothing can deliver the words, over Home.
            steps.append({QStringLiteral("sidebar foot warning"), [navigation, &settings] {
                              navigation->go(QStringLiteral("home"));
                              settings.set(QStringLiteral("speechServices"), test::serviceOrder({QStringLiteral("endpoint")}));
                              for (const char *step : {"insertThroughAccessibility", "pressPasteKeys", "keepOnClipboard"}) {
                                  settings.set(QLatin1String(step), false);
                              }
                          }});
            steps.append({QStringLiteral("split layout"), [&settings] {
                              settings.set(QStringLiteral("windowLayout"), QStringLiteral("split"));
                          }});
            steps.append({QStringLiteral("framed layout"), [&settings] {
                              settings.set(QStringLiteral("windowLayout"), QStringLiteral("framed"));
                          }});
            // Each fold, and each dialog page's end, which the dialog's
            // height leaves out of the page's own capture.
            for (const auto &[page, fold] : {std::pair{QStringLiteral("shortcuts"), QStringLiteral("shortcutCommands")},
                                             std::pair{QStringLiteral("audio"), QStringLiteral("microphoneTiming")},
                                             std::pair{QStringLiteral("about"), QStringLiteral("whatsNew")}}) {
                steps.append({QStringLiteral("fold ") + fold, [navigation, page, fold] { navigation->goToRow(page, fold); }});
            }
            for (const QString &page : QuickNavigation::dialogPages()) {
                steps.append({QStringLiteral("end of ") + page, [navigation, main, page] {
                                  navigation->go(page);
                                  letSettle();
                                  QQuickItem *dialog = findItem(main->contentItem(), QStringLiteral("settingsDialog"));
                                  QQuickItem *scroll = dialog ? findItem(dialog, QStringLiteral("pageScroll")) : nullptr;
                                  QVERIFY(scroll);
                                  scroll->setProperty("contentY", std::max(0.0, scroll->property("contentHeight").toReal() - scroll->height()));
                              }});
            }
            steps.append({QStringLiteral("close settings"), [navigation] { navigation->closeDialog(); }});
        }
        runSteps(steps, main);
    }

    // The Spoken language row names every language core knows, which the
    // picker and the lists of a service's languages show.
    void everyKnownLanguageHasAName()
    {
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            import Speecher.Wording
            QtObject { readonly property var ids: Schema.row("spokenLanguage").options.map(o => o.id) }
        )", QUrl());
        const std::unique_ptr<QObject> probe(component.create());
        QVERIFY2(probe, qPrintable(component.errorString()));
        QStringList named = probe->property("ids").value<QJSValue>().toVariant().toStringList();
        named.sort();
        QCOMPARE(named, knownSpokenLanguages());
    }

    // Navigation shows a dialog page in the Settings dialog over the page
    // Main shows, maps old page ids to the pages that took their place and
    // an id no page has to Home, and remembers a way back only where the
    // page it opens can offer one.
    void navigationOpensTheDialogAndMapsOldIds()
    {
        QuickNavigation navigation(nullptr);
        QSignalSpy landings(&navigation, &QuickNavigation::pendingRowChanged);
        navigation.go(QStringLiteral("history"));
        navigation.go(QStringLiteral("privacy"));
        QCOMPARE(navigation.current(), QStringLiteral("history"));
        QCOMPARE(navigation.dialogPage(), QStringLiteral("privacy"));

        // A row on the dialog page showing lands again.
        navigation.goToRow(QStringLiteral("privacy"), QStringLiteral("historyKeeps"));
        navigation.setPendingRow({});
        landings.clear();
        navigation.goToRow(QStringLiteral("privacy"), QStringLiteral("historyKeeps"));
        QCOMPARE(landings.count(), 1);
        QCOMPARE(navigation.pendingRow(), QStringLiteral("historyKeeps"));

        // A main page closes the dialog; Settings opens it on its last page.
        navigation.go(QStringLiteral("vocabulary"));
        QCOMPARE(navigation.dialogPage(), QString());
        QCOMPARE(navigation.current(), QStringLiteral("vocabulary"));
        navigation.openSettings();
        QCOMPARE(navigation.dialogPage(), QStringLiteral("privacy"));
        navigation.closeDialog();
        QCOMPARE(navigation.dialogPage(), QString());
        QCOMPARE(navigation.current(), QStringLiteral("vocabulary"));

        // Speech to text, Services and This computer are Models now.
        for (const char *old : {"speech", "services", "models"}) {
            navigation.go(QStringLiteral("home"));
            navigation.go(QLatin1String(old));
            QCOMPARE(navigation.current(), QStringLiteral("models"));
            QCOMPARE(navigation.dialogPage(), QString());
        }
        navigation.go(QStringLiteral("nowhere"));
        QCOMPARE(navigation.current(), QStringLiteral("home"));
        QCOMPARE(navigation.dialogPage(), QString());

        // Into the dialog from a page under it: closing it is the way back.
        navigation.follow(QStringLiteral("pasting"));
        QCOMPARE(navigation.returnTo(), QString());
        // Out of the dialog to a page: back opens the dialog there again.
        navigation.follow(QStringLiteral("writing"), QStringLiteral("appTypes"));
        QCOMPARE(navigation.dialogPage(), QString());
        QCOMPARE(navigation.returnTo(), QStringLiteral("pasting"));
        navigation.goBack();
        QCOMPARE(navigation.dialogPage(), QStringLiteral("pasting"));
        QCOMPARE(navigation.current(), QStringLiteral("writing"));
        // From setup into the dialog, the way back is to setup.
        navigation.follow(QStringLiteral("privacy"), QStringLiteral("historyKeeps"), QuickNavigation::setupOrigin);
        QCOMPARE(navigation.returnTo(), QuickNavigation::setupOrigin);
    }

    // Up and Down move through the sidebar's pages, past the gap between its
    // groups, and Return opens one.
    void sidebarArrowsMoveThroughThePages()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        main->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        QQuickItem *home = navEntry(main, QStringLiteral("home"));
        QQuickItem *recordings = navEntry(main, QStringLiteral("recordings"));
        QQuickItem *writing = navEntry(main, QStringLiteral("writing"));
        QVERIFY(home && recordings && writing);

        recordings->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(main, Qt::Key_Down);
        QVERIFY(writing->hasActiveFocus());
        QTest::keyClick(main, Qt::Key_Up);
        QVERIFY(recordings->hasActiveFocus());
        QTest::keyClick(main, Qt::Key_Return);
        QCOMPARE(navigation->current(), QStringLiteral("recordings"));
        home->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(main, Qt::Key_Up);
        QVERIFY(home->hasActiveFocus());
        // No dialog page is in the sidebar.
        QVERIFY(!isInside(navEntry(main, QStringLiteral("general")), QStringLiteral("sidebar")));
    }

    // Settings, at the sidebar's foot, opens the Settings dialog over the
    // page, on General at first and then on the page it showed last. Focus
    // moves in and Tab stays in; Up and Down move through its list; Escape,
    // a press on the scrim and the close button close it, giving focus back,
    // while a press on the panel does not. A row on a dialog page lands
    // there.
    void settingsDialogOpensOverThePage()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        main->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        QQuickItem *settings = findItem(main->contentItem(), QStringLiteral("settingsEntry"));
        QVERIFY(settings);
        const auto inDialog = [main] { return isInside(main->activeFocusItem(), QStringLiteral("settingsDialog")); };

        navigation->go(QStringLiteral("history"));
        settings->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(main, Qt::Key_Return);
        QCOMPARE(navigation->dialogPage(), QStringLiteral("general"));
        QCOMPARE(navigation->current(), QStringLiteral("history"));
        QTRY_VERIFY(findItem(main->contentItem(), QStringLiteral("generalPage")));
        QVERIFY(inDialog());
        letSettle();

        for (int i = 0; i < 30; ++i) {
            QTest::keyClick(main, Qt::Key_Tab);
            QVERIFY2(inDialog(), qPrintable(QStringLiteral("Tab %1 left the dialog").arg(i + 1)));
        }
        for (int i = 0; i < 5; ++i) {
            QTest::keyClick(main, Qt::Key_Tab, Qt::ShiftModifier);
            QVERIFY2(inDialog(), qPrintable(QStringLiteral("Shift+Tab %1 left the dialog").arg(i + 1)));
        }

        navEntry(main, QStringLiteral("general"))->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(main, Qt::Key_Down);
        QVERIFY(navEntry(main, QStringLiteral("shortcuts"))->hasActiveFocus());
        QTest::keyClick(main, Qt::Key_Return);
        QCOMPARE(navigation->dialogPage(), QStringLiteral("shortcuts"));

        QTest::keyClick(main, Qt::Key_Escape);
        QCOMPARE(navigation->dialogPage(), QString());
        QTRY_VERIFY(settings->hasActiveFocus());

        QMetaObject::invokeMethod(settings, "activated");
        QCOMPARE(navigation->dialogPage(), QStringLiteral("shortcuts"));
        letSettle();
        QQuickItem *list = findItem(main->contentItem(), QStringLiteral("settingsList"));
        QVERIFY(list);
        QTest::mouseClick(main, Qt::LeftButton, {}, list->mapToScene(QPointF(list->width() / 2, list->height() + 40)).toPoint());
        QCOMPARE(navigation->dialogPage(), QStringLiteral("shortcuts"));
        // On the scrim, halfway from the window's edge to the panel. Where
        // the window draws no shadow margin, as on Windows, an 800 pixel
        // window's panel starts 32 pixels in.
        QQuickItem *panel = findItem(main->contentItem(), QStringLiteral("settingsPanel"));
        QVERIFY(panel);
        QTest::mouseClick(main, Qt::LeftButton, {}, QPoint(int(panel->mapToScene(QPointF()).x() / 2), main->height() / 2));
        QCOMPARE(navigation->dialogPage(), QString());

        navigation->goToRow(QStringLiteral("privacy"), QStringLiteral("historyKeeps"));
        QCOMPARE(navigation->current(), QStringLiteral("history"));
        QQuickItem *row = nullptr;
        QTRY_VERIFY((row = schemaRow(main, QStringLiteral("historyKeeps"))));
        QVERIFY(isInside(row, QStringLiteral("settingsDialog")));
        QTRY_COMPARE(navigation->pendingRow(), QString());
        QQuickItem *close = findItem(main->contentItem(), QStringLiteral("settingsClose"));
        QVERIFY(close);
        QMetaObject::invokeMethod(close, "clicked");
        QCOMPARE(navigation->dialogPage(), QString());
    }

    // A toast with a button stays twice as long as a plain one, so there is
    // time to press it.
    void aToastWithAButtonStaysLonger()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *toaster = qmlEngine(main)->singletonInstance<QObject *>(QStringLiteral("Speecher.Controls"), QStringLiteral("Toaster"));
        QObject *toast = findItem(main->contentItem(), QStringLiteral("toast"));
        QVERIFY(toaster && toast);
        QElapsedTimer shown;

        QVERIFY(QMetaObject::invokeMethod(toaster, "show", Q_ARG(QVariant, QStringLiteral("Copied")), Q_ARG(QVariant, QVariantMap())));
        shown.start();
        QTRY_VERIFY_WITH_TIMEOUT(!toast->property("shown").toBool(), 5000);
        QVERIFY2(shown.elapsed() < 4500, qPrintable(QString::number(shown.elapsed())));

        const QVariantMap undo{{QStringLiteral("actionText"), QStringLiteral("Undo")}};
        QVERIFY(QMetaObject::invokeMethod(toaster, "show", Q_ARG(QVariant, QStringLiteral("Removed")), Q_ARG(QVariant, undo)));
        shown.start();
        QTest::qWait(7000);
        QVERIFY(toast->property("shown").toBool());
        QTRY_VERIFY_WITH_TIMEOUT(!toast->property("shown").toBool(), 2000);
        QVERIFY2(shown.elapsed() < 8600, qPrintable(QString::number(shown.elapsed())));
    }

    // A search result for a row another row's choice folds away lands on
    // the row that makes that choice, and flashes it, as Keep audio for
    // does on What Speecher keeps while History keeps no audio.
    void searchForAHiddenRowLandsOnTheRowThatHidesIt()
    {
        ApplicationController controller(true);
        controller.settings()->edit([](AppSettings &draft) {
            draft.history.keeps = HistoryKeep::Text;
            return true;
        });
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        auto *search = main->findChild<QObject *>(QStringLiteral("searchPalette"));
        QVERIFY(navigation && search);
        QMetaObject::invokeMethod(search, "open");
        const auto results = searchResults(search, QStringLiteral("keep audio for"));
        const auto hit = std::find_if(results.cbegin(), results.cend(), [](const auto &r) { return r.first == QLatin1String("historyAudioDays"); });
        QVERIFY(hit != results.cend());
        QMetaObject::invokeMethod(search, "activate", Q_ARG(QVariant, int(hit - results.cbegin())));
        QCOMPARE(navigation->dialogPage(), QStringLiteral("privacy"));
        QQuickItem *keeps = nullptr;
        QTRY_VERIFY((keeps = schemaRow(main, QStringLiteral("historyKeeps"))));
        QTRY_VERIFY_WITH_TIMEOUT(keeps->property("_lit").toBool(), 3000);
        QVERIFY(!schemaRow(main, QStringLiteral("historyAudioDays"))->isVisible());
    }

    // Every id a link, a search landing or the schema names is a page or a
    // schema row that exists, so nothing lands nowhere after a row or page
    // moves or goes. Ids a page makes up for its own entries (appentry:,
    // vocab:, historyFind: and the like) are the pages' own business.
    void everyIdALinkNamesExists()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        auto *schema = qmlEngine(main)->singletonInstance<QObject *>(QStringLiteral("Speecher.Wording"), QStringLiteral("Schema"));
        QVERIFY(schema);
        QSet<QString> pages;
        QStringList mainPages;
        QStringList dialogPages;
        for (const QVariant &page : schema->property("pages").value<QJSValue>().toVariant().toList()) {
            const QString id = page.toMap().value(QStringLiteral("id")).toString();
            pages.insert(id);
            (page.toMap().value(QStringLiteral("dialog")).toBool() ? dialogPages : mainPages).append(id);
        }
        // Navigation knows the schema's pages and which of them the Settings
        // dialog shows. Its old ids are no page's, and each names a page
        // that exists; an id no page has goes Home. Old ids are for links
        // that arrive from core and saved settings; the UI's own QML names
        // real pages.
        QCOMPARE(mainPages, QuickNavigation::mainPages());
        QCOMPARE(dialogPages, QuickNavigation::dialogPages());
        const auto &aliases = QuickNavigation::aliases();
        for (auto it = aliases.cbegin(); it != aliases.cend(); ++it) {
            QVERIFY2(!pages.contains(it.key()), qPrintable(it.key()));
            QVERIFY2(pages.contains(it.value()), qPrintable(it.value()));
            QCOMPARE(QuickNavigation::canonicalPage(it.key()), it.value());
        }
        QCOMPARE(QuickNavigation::canonicalPage(QStringLiteral("nowhere")), QStringLiteral("home"));
        QSet<QString> rows;
        const QVariantList rowList = schema->property("rows").value<QJSValue>().toVariant().toList();
        for (const QVariant &row : rowList) {
            rows.insert(row.toMap().value(QStringLiteral("id")).toString());
        }
        // A fold is landed on as a row of its page is, so its id is one, and
        // never a row's; a row in a fold is on the fold's page.
        QHash<QString, QString> foldPages;
        for (const QVariant &fold : schema->property("folds").value<QJSValue>().toVariant().toList()) {
            const QString id = fold.toMap().value(QStringLiteral("id")).toString();
            QVERIFY2(!rows.contains(id), qPrintable(id));
            QVERIFY2(QuickNavigation::isDialogPage(fold.toMap().value(QStringLiteral("page")).toString()), qPrintable(id));
            foldPages.insert(id, fold.toMap().value(QStringLiteral("page")).toString());
        }
        for (const QVariant &value : rowList) {
            const QVariantMap row = value.toMap();
            if (row.contains(QStringLiteral("fold"))) {
                QCOMPARE(foldPages.value(row.value(QStringLiteral("fold")).toString(), QStringLiteral("(no fold)")),
                         row.value(QStringLiteral("page")).toString());
            }
        }
        for (auto it = foldPages.cbegin(); it != foldPages.cend(); ++it) {
            rows.insert(it.key());
        }
        QStringList stale;
        const auto check = [&](const QString &where, const QString &id, const QSet<QString> &known) {
            if (!id.isEmpty() && !id.contains(u':') && !known.contains(id)) {
                stale.append(where + QStringLiteral(": ") + id);
            }
        };
        for (const QVariant &value : rowList) {
            const QVariantMap row = value.toMap();
            const QString id = row.value(QStringLiteral("id")).toString();
            check(id + QStringLiteral(" page"), row.value(QStringLiteral("page")).toString(), pages);
            check(id + QStringLiteral(" opens"), row.value(QStringLiteral("opens")).toString(), rows);
            for (const char *when : {"hiddenWhen", "enabledWhen"}) {
                // One condition, or a list of them.
                const QVariant conditions = row.value(QLatin1String(when));
                for (const QVariant &condition : conditions.typeId() == QMetaType::QVariantList ? conditions.toList()
                                                                                                : QVariantList{conditions}) {
                    check(id + QLatin1Char(' ') + QLatin1String(when), condition.toMap().value(QStringLiteral("id")).toString(), rows);
                }
            }
        }
        for (const QString &id : schema->property("suggestions").value<QJSValue>().toVariant().toStringList()) {
            check(QStringLiteral("suggestions"), id, rows);
        }
        for (const QString &id : schema->property("since").value<QJSValue>().toVariant().toMap().keys()) {
            check(QStringLiteral("since"), id, rows);
        }
        // Links and landings written into the QML: Navigation.go("page"),
        // goToRow, follow and openInMain("page", "row"), Schema.page and
        // trail("page"), page: "page", rowId: "row" and rowIds: [...].
        static const QRegularExpression link(QStringLiteral("Navigation\\.(?:go|goToRow|follow|openInMain)\\(\\s*\"([^\"]+)\"(?:\\s*,\\s*\"([^\"]*)\")?"));
        static const QRegularExpression pageId(QStringLiteral("(?:Schema\\.(?:page|trail)\\(|\\bpage:\\s*)\"([^\"]+)\""));
        static const QRegularExpression rowId(QStringLiteral("\\browId:\\s*\"([^\"]+)\""));
        static const QRegularExpression rowIds(QStringLiteral("\\browIds:\\s*\\[([^\\]]*)\\]"));
        static const QRegularExpression quoted(QStringLiteral("\"([^\"]+)\""));
        QDirIterator files(QStringLiteral(SPEECHER_SOURCE_DIR "/src/frontend/quick/qml"), {QStringLiteral("*.qml"), QStringLiteral("*.js")},
                           QDir::Files, QDirIterator::Subdirectories);
        int scanned = 0;
        while (files.hasNext()) {
            QFile file(files.next());
            QVERIFY(file.open(QIODevice::ReadOnly));
            // Comments' examples are not links.
            QStringList lines = QString::fromUtf8(file.readAll()).split(u'\n');
            lines.removeIf([](const QString &line) { return line.trimmed().startsWith(QLatin1String("//")); });
            const QString text = lines.join(u'\n');
            const QString where = files.fileName();
            ++scanned;
            for (auto it = link.globalMatch(text); it.hasNext();) {
                const QRegularExpressionMatch match = it.next();
                check(where, match.captured(1), pages);
                check(where, match.captured(2), rows);
            }
            for (auto it = rowId.globalMatch(text); it.hasNext();) {
                check(where, it.next().captured(1), rows);
            }
            // Wording's schema rows are checked above, and its words are words.
            for (auto it = pageId.globalMatch(text); it.hasNext() && !files.filePath().contains(QLatin1String("/Wording/"));) {
                check(where, it.next().captured(1), pages);
            }
            for (auto it = rowIds.globalMatch(text); it.hasNext();) {
                const QString list = it.next().captured(1);
                for (auto ids = quoted.globalMatch(list); ids.hasNext();) {
                    check(where, ids.next().captured(1), rows);
                }
            }
        }
        QVERIFY(scanned > 50);
        QVERIFY2(stale.isEmpty(), qPrintable(stale.join(QStringLiteral("\n"))));
    }

    // A search result for a row on another page, such as the speech
    // server's URL in Your server's panel on Models, lands on the row; keypad Enter picks
    // a result as Return does.
    void searchLandsOnARowOfAnotherPage()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        auto *search = main->findChild<QObject *>(QStringLiteral("searchPalette"));
        QVERIFY(navigation && search);

        QMetaObject::invokeMethod(search, "open");
        const auto results = searchResults(search, QStringLiteral("server url whisper"));
        const auto at = std::find_if(results.cbegin(), results.cend(),
                                     [](const auto &result) { return result.first == QStringLiteral("speechEndpointUrl"); });
        QVERIFY(at != results.cend());
        for (auto i = results.cbegin(); i != at; ++i) {
            QTest::keyClick(main, Qt::Key_Down);
        }
        QTest::keyClick(main, Qt::Key_Enter, Qt::KeypadModifier);

        // In Your server's panel on Models, which opens for it.
        QTRY_COMPARE(navigation->current(), QStringLiteral("models"));
        QQuickItem *panel = nullptr;
        QTRY_VERIFY((panel = findItem(main->contentItem(), QStringLiteral("servicePanel"))) && panel->property("shown").toBool());
        QQuickItem *row = nullptr;
        QTRY_VERIFY((row = schemaRow(panel, QStringLiteral("speechEndpointUrl"))));
        QTRY_VERIFY(row->isVisible() && row->height() > 0);
        // Landed, which clears the pending row, then scrolled into the window.
        QTRY_COMPARE(navigation->pendingRow(), QString());
        QTRY_VERIFY(row->mapToScene(QPointF(0, 0)).y() >= 0 && row->mapToScene(QPointF(0, row->height())).y() <= main->height());
    }

    // Search History is an offer, not a match: words no setting has say so,
    // and the count leaves it out.
    void searchSaysWhenNoSettingMatches()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        auto *settings = qmlEngine(main)->singletonInstance<QuickSettings *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Settings"));
        auto *search = main->findChild<QObject *>(QStringLiteral("searchPalette"));
        QVERIFY(settings && search);
        settings->set(QStringLiteral("historyKeeps"), QStringLiteral("text"));
        QMetaObject::invokeMethod(search, "open");
        QCOMPARE(searchResults(search, QStringLiteral("zzz no match")).size(), 1);
        QCOMPARE(search->property("_matches").toInt(), 0);
        searchResults(search, QStringLiteral("theme"));
        QVERIFY(search->property("_matches").toInt() > 0);
    }

    void everySetupStepLoads_data() { themes(); }
    void everySetupStepLoads()
    {
        QFETCH(QString, theme);
        ApplicationController controller(true);
        QuickSettings(&controller).set(QStringLiteral("themeControl"), theme);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showSetupAssistant(SetupAssistantPage::All);
        QQuickWindow *setup = openWindow("SetupAssistant");
        QVERIFY(setup);
        QVERIFY(QTest::qWaitForWindowExposed(setup));
        QCOMPARE(themeIsDark(setup), theme == QLatin1String("dark"));
        const QJSValue info = setup->property("steps").value<QJSValue>();
        const int count = info.property(QStringLiteral("length")).toInt();
        QVERIFY(count > 3);

        QList<std::pair<QString, std::function<void()>>> steps;
        for (int step = 0; step < count; ++step) {
            const QString id = info.property(step).property(QStringLiteral("id")).toString();
            steps.append({QStringLiteral("setup step %1 %2").arg(step).arg(id), [setup, step] { setup->setProperty("step", step); }});
#ifdef SPEECHER_WITH_QUICK_CLEANUP
            // Quick cleanup offered while nothing in the order is signed in.
            if (id == QLatin1String("refinement")) {
                steps.append({QStringLiteral("setup step %1 quick cleanup offered").arg(step), [setup] {
                                  auto *settings = qmlEngine(setup)->singletonInstance<QuickSettings *>(QStringLiteral("Speecher.Backend"),
                                                                                                       QStringLiteral("Settings"));
                                  // Claude, which isn't signed in here; ChatGPT's sign-in is unknown.
                                  settings->set(QStringLiteral("refinementServices"), test::serviceOrder({QStringLiteral("anthropic")}));
                                  QQuickItem *offer = nullptr;
                                  QTRY_VERIFY((offer = findItem(setup->contentItem(), QStringLiteral("quickCleanupOffer"))) && offer->isVisible());
                              }});
            }
#endif
            // Add a service open, every cloud service among its choices.
            if (id == QLatin1String("transcription")) {
                steps.append({QStringLiteral("setup step %1 add a service").arg(step), [setup] {
                                  QQuickItem *add = findItem(setup->contentItem(), QStringLiteral("speechServiceOrderAdd"));
                                  clickInView(setup, add);
                                  QTRY_VERIFY(add->property("popup").value<QObject *>()->property("opened").toBool());
                              }});
            }
        }
        runSteps(steps, setup);
    }

    // Finish is there on every step's way; while a step dictation needs is
    // open, finishing saves the choices but leaves setup to run again, and
    // the footer says what is missing. No step's check holds back the next.
    void finishingSetupRecordsItDoneOnlyOnceNothingNeededIsOpen()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showSetupAssistant(SetupAssistantPage::All);
        QQuickWindow *setup = openWindow("SetupAssistant");
        QVERIFY(setup);
        auto *choices = setup->findChild<QObject *>(QStringLiteral("setupChoices"));
        QVERIFY(choices);
        // Here no microphone has heard anything.
        QVERIFY(!choices->property("complete").toBool());
        const int last = setup->property("steps").value<QJSValue>().property(QStringLiteral("length")).toInt() - 1;
        for (int step = 1; step <= last; ++step) {
            QVERIFY(QMetaObject::invokeMethod(setup, "go", Q_ARG(QVariant, step)));
            QCOMPARE(setup->property("step").toInt(), step);
        }
        const auto shows = [setup](const QString &text) {
            QList<QQuickItem *> items{setup->contentItem()};
            while (!items.isEmpty()) {
                QQuickItem *item = items.takeLast();
                items += item->childItems();
                if (item->property("text").toString() == text) {
                    return true;
                }
            }
            return false;
        };
        QTRY_VERIFY(shows(QStringLiteral("Finish for now")));
        auto *settings = qmlEngine(setup)->singletonInstance<QuickSettings *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Settings"));
        QVERIFY(settings);
        settings->set(QStringLiteral("keepOnClipboard"), false);
        QVERIFY(controller.settings()->dictationSnapshot().output.steps.keep);
        QVERIFY(QMetaObject::invokeMethod(setup, "finish"));
        QVERIFY(!controller.settings()->dictationSnapshot().setupCompleted);
        QVERIFY(!controller.settings()->dictationSnapshot().output.steps.keep);
    }

    // Setup's Speech to text step is the page's own Service Order, and what
    // it changes waits in setup's draft, which Settings shows to every page:
    // closing setup drops it, and Skip setup saves it.
    void setupDraftsWhatItsStepsChange()
    {
        ApplicationController controller(true);
        QuickSettings(&controller).set(QStringLiteral("speechServices"),
                                       test::serviceOrder({QStringLiteral("codex"), QStringLiteral("claude")}));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        const QStringList saved{QStringLiteral("codex"), QStringLiteral("claude")};
        const QStringList reordered{QStringLiteral("claude"), QStringLiteral("codex")};
        const auto savedOrder = [&controller] { return controller.settings()->dictationSnapshot().speech.services.order; };
        // Opens setup on its Speech to text step and moves Claude first
        // there, as dragging it does.
        const auto reorderInSetup = [&]() -> QQuickWindow * {
            ui.showSetupAssistant(SetupAssistantPage::All);
            QQuickWindow *setup = nullptr;
            [&] { QTRY_VERIFY((setup = openWindow("SetupAssistant"))); }();
            if (!setup) {
                return nullptr;
            }
            const QJSValue steps = setup->property("steps").value<QJSValue>();
            for (int i = 0; i < steps.property(QStringLiteral("length")).toInt(); ++i) {
                if (steps.property(i).property(QStringLiteral("id")).toString() == QLatin1String("transcription")) {
                    setup->setProperty("step", i);
                }
            }
            QQuickItem *order = nullptr;
            [&] { QTRY_VERIFY((order = findItem(setup->contentItem(), QStringLiteral("speechServiceOrder")))); }();
            if (!order || !QMetaObject::invokeMethod(order, "edited", Q_ARG(QVariant, QVariant(reordered)))) {
                return nullptr;
            }
            return setup;
        };

        QQuickWindow *setup = reorderInSetup();
        QVERIFY(setup);
        auto *settings = qmlEngine(setup)->singletonInstance<QuickSettings *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Settings"));
        QVERIFY(settings);
        QCOMPARE(test::servicesOf(settings->values().value(QStringLiteral("speechServices"))), reordered);
        QCOMPARE(savedOrder(), saved);
        setup->close();
        QTRY_VERIFY(!openWindow("SetupAssistant"));
        QCOMPARE(test::servicesOf(settings->values().value(QStringLiteral("speechServices"))), saved);
        QCOMPARE(savedOrder(), saved);

        setup = reorderInSetup();
        QVERIFY(setup);
        QVERIFY(QMetaObject::invokeMethod(setup, "finish"));
        QCOMPARE(savedOrder(), reordered);
        QVERIFY(!controller.settings()->dictationSnapshot().setupCompleted);
    }

    void everyPopupStateLoads_data() { themes(); }
    void everyPopupStateLoads()
    {
        QFETCH(QString, theme);
        ApplicationController controller(true);
        QuickSettings(&controller).set(QStringLiteral("themeControl"), theme);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        DictationSession *session = controller.session();
        emit session->stateChanged(DictationState::Starting);
        emit session->popupShowRequested(1);
        QQuickWindow *popup = openWindow("PopupWindow");
        QVERIFY(popup);
        QVERIFY(QTest::qWaitForWindowExposed(popup));
        QCOMPARE(themeIsDark(popup), theme == QLatin1String("dark"));

        const auto review = [session](bool following) {
            SelectionEditReview edit = selectionEditReview(
                QStringLiteral("Can you send me the deck when you get a chance?"),
                QStringLiteral("Can you send me the slides when you can?"), {QStringLiteral("make it shorter")},
                reviewKeysFor(true, true, QString(), QStringLiteral("Ctrl+Space")));
            edit.following = following;
            emit session->stateChanged(DictationState::Reviewing);
            emit session->popupSelectionEditReviewRequested(edit);
        };
        runSteps({
            {QStringLiteral("starting"), [] {}},
            {QStringLiteral("renewing"), [session] { emit session->popupOAuthRefreshRequested(); }},
            {QStringLiteral("listening"),
             [session] {
                 emit session->stateChanged(DictationState::Listening);
                 emit session->audioLevelChanged(0.6f);
                 emit session->previewDisplayChanged(QStringLiteral("Quick update on the launch"));
             }},
            {QStringLiteral("paused"), [session] { emit session->stateChanged(DictationState::Paused); }},
            {QStringLiteral("transcribing"), [session] { emit session->stateChanged(DictationState::Stopping); }},
            {QStringLiteral("refining"),
             [session] {
                 emit session->stateChanged(DictationState::Refining);
                 emit session->popupRefinementPreviewChanged(QStringLiteral("Quick update on the launch."));
             }},
            {QStringLiteral("delivering"), [session] { emit session->stateChanged(DictationState::Delivering); }},
            {QStringLiteral("delivered"),
             [session] { emit session->popupMessageRequested(QStringLiteral("Sent to the app"), PopupOutcome::Inserted); }},
            {QStringLiteral("review"), [review] { review(false); }},
            {QStringLiteral("following"), [review] { review(true); }},
            {QStringLiteral("error"),
             [session] {
                 emit session->stateChanged(DictationState::Error);
                 emit session->popupErrorRequested(QStringLiteral("Couldn't reach Claude • Check your connection."),
                                                   PopupErrorAction{});
             }},
        });
    }

    // Listening, the voice opens the range and moves its clock; paused, the
    // range closes and stills, and further frames change nothing. With
    // reduced motion its clock never moves and every ridge holds one level.
    void rangeFollowsTheVoice()
    {
        ReflectedRange range;
        range.setListening(true);
        range.setLevel(0.9);
        for (int frame = 0; frame < 60; ++frame) {
            range.advance(1.0 / 60);
        }
        QVERIFY(range.voice().history()[0] > 0.5f);
        QVERIFY(range.voice().time() > 0.9);

        range.setListening(false);
        int frames = 0;
        while (range.moving() && frames < 600) {
            range.advance(1.0 / 60);
            ++frames;
        }
        QVERIFY2(frames < 300, qPrintable(QString::number(frames)));
        const qreal time = range.voice().time();
        const auto history = range.voice().history();
        range.advance(1.0 / 60);
        QCOMPARE(range.voice().time(), time);
        QVERIFY(range.voice().history() == history);

        ReflectedRange calm;
        calm.setProperty("movement", 0);
        calm.setListening(true);
        calm.setLevel(0.9);
        for (int frame = 0; frame < 120; ++frame) {
            calm.advance(1.0 / 60);
        }
        const auto &held = calm.voice().history();
        QCOMPARE(calm.voice().time(), 0.0);
        QVERIFY(held[0] > 0.2f);
        QVERIFY(std::ranges::all_of(held, [&held](float sample) { return sample == held[0]; }));
    }

    // The popup's voice is a shader, which Qt translates to Metal's language
    // on macOS. Every frame of it needs this pipeline.
    void reflectedRangeBuildsAMetalPipeline()
    {
#if !defined(Q_OS_MACOS)
        QSKIP("Metal is macOS only");
#else
        QRhiMetalInitParams params;
        std::unique_ptr<QRhi> rhi(QRhi::create(QRhi::Metal, &params));
        if (!rhi) {
            QSKIP("No Metal device");
        }
        const auto shader = [](const QString &name) {
            QFile file(QStringLiteral(":/speecher/shaders/") + name);
            return file.open(QIODevice::ReadOnly) ? QShader::fromSerialized(file.readAll()) : QShader();
        };
        const QShader vertex = shader(QStringLiteral("reflectedrange.vert.qsb"));
        const QShader fragment = shader(QStringLiteral("reflectedrange.frag.qsb"));
        QVERIFY(vertex.isValid() && fragment.isValid());

        std::unique_ptr<QRhiTexture> texture(rhi->newTexture(QRhiTexture::RGBA8, {8, 8}, 1, QRhiTexture::RenderTarget));
        QVERIFY(texture->create());
        std::unique_ptr<QRhiTextureRenderTarget> target(rhi->newTextureRenderTarget({texture.get()}));
        std::unique_ptr<QRhiRenderPassDescriptor> pass(target->newCompatibleRenderPassDescriptor());
        std::unique_ptr<QRhiBuffer> uniforms(rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer,
                                                            fragment.description().uniformBlocks().first().size));
        QVERIFY(uniforms->create());
        std::unique_ptr<QRhiShaderResourceBindings> bindings(rhi->newShaderResourceBindings());
        bindings->setBindings({QRhiShaderResourceBinding::uniformBuffer(
            0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage, uniforms.get())});
        QVERIFY(bindings->create());

        std::unique_ptr<QRhiGraphicsPipeline> pipeline(rhi->newGraphicsPipeline());
        pipeline->setShaderStages({{QRhiShaderStage::Vertex, vertex}, {QRhiShaderStage::Fragment, fragment}});
        QRhiVertexInputLayout layout;
        // QSGGeometry::defaultAttributes_TexturedPoint2D: position, then the item's pixels.
        layout.setBindings({{16}});
        layout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float2, 0}, {0, 1, QRhiVertexInputAttribute::Float2, 8}});
        pipeline->setVertexInputLayout(layout);
        pipeline->setShaderResourceBindings(bindings.get());
        pipeline->setRenderPassDescriptor(pass.get());
        QVERIFY(pipeline->create());
#endif
    }

private:
    static void themes()
    {
        QTest::addColumn<QString>("theme");
        QTest::newRow("light") << QStringLiteral("light");
        QTest::newRow("dark") << QStringLiteral("dark");
    }
};

int runQuickPagesTests(int argc, char **argv)
{
    QuickPagesTests suite;
    return runTestSuite(&suite, argc, argv);
}

#include "test_quick_pages.moc"
