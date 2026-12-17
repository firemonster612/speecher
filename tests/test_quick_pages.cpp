// The whole Quick UI as the daemon shows it, over the real Backend, in light
// and dark: every page of Main and a few searches, every setup step and every
// popup state load and draw without a QML warning, and the popup's level
// animation stays inside its bar.
#include "common/service_order_rows.h"
#include "common/test_doubles.h"
#include "common/test_http.h"
#include "common/test_local_setup.h"
#include "common/test_quick_windows.h"
#include "common/test_suites.h"
#include "common/apps_fixtures.h"
#include "common/vocabulary_entries.h"

#include "app/AppFrontEnd.h"
#include "app/ApplicationController.h"
#include "app/PlatformComposition.h"
#include "app/ProviderAvailability.h"
#include "platform/GlobalShortcutBinder.h"
#include "app/TrayIcon.h"
#include "platform/GlobalShortcutBinder.h"
#include "core/SecretStore.h"
#include "core/SettingsStore.h"
#include "core/SeenApps.h"
#include "core/Target.h"
#include "core/settings/SettingsKeys.h"
#include "core/settings/SpokenLanguages.h"
#include "core/history/HistoryStore.h"
#include "dictation/DictationSession.h"
#include "dictation/PopupPresentation.h"
#include "dictation/SelectionEditPresentation.h"
#include "frontend/quick/host/QuickAccounts.h"
#include "frontend/quick/host/QuickApps.h"
#include "frontend/quick/host/QuickFrontEnd.h"
#include "frontend/quick/host/QuickHistory.h"
#include "frontend/quick/host/QuickModels.h"
#include "frontend/quick/host/QuickRecording.h"
#include "frontend/quick/host/QuickSettings.h"
#include "frontend/quick/host/QuickSystem.h"
#include "frontend/quick/host/ReflectedRange.h"
#include "providers/ProviderRegistry.h"
#ifdef SPEECHER_WITH_QUICK_CLEANUP
#include "app/LocalSetup.h"
#include "providers/LocalModelStore.h"
#include "providers/QuickCleanupEngine.h"
#endif
#include "recording/RecordingSession.h"

#include <QAccessible>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QImage>
#include <QJSValue>
#include <QSet>
#include <QClipboard>
#include <QPointer>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSGRendererInterface>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTextDocument>
#include <QWheelEvent>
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
using speecher::test::kSettleMs;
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

// Runs each step and lets the window settle after it, so a warning a step
// causes fails the test there; the log names the step. A step that fails
// stops the rest, which may rely on what it found. With captureDir() set,
// saves window after each step.
void runSteps(const QList<std::pair<QString, std::function<void()>>> &steps, QQuickWindow *window = nullptr)
{
    for (int i = 0; i < steps.size(); ++i) {
        const auto &[name, step] = steps.at(i);
        qInfo().noquote() << "step:" << name;
        step();
        if (QTest::currentTestFailed()) {
            return;
        }
        letSettle();
        if (window && !captureDir().isEmpty()) {
            capture(window, i, name);
            if (QTest::currentTestFailed()) {
                return;
            }
        }
    }
}

// Where a piece of text under box shows outside box, cut by whatever clips
// it, worded for a failure; empty while every piece shows inside.
QString textOutside(QQuickItem *box)
{
    const QRectF bounds = box->mapRectToScene(QRectF(0, 0, box->width(), box->height())).adjusted(-0.5, -0.5, 0.5, 0.5);
    QList<QQuickItem *> items{box};
    while (!items.isEmpty()) {
        QQuickItem *item = items.takeLast();
        items += item->childItems();
        if (!item->isVisible() || item->opacity() == 0 || item->property("text").toString().isEmpty()) {
            continue;
        }
        QRectF shown = item->mapRectToScene(QRectF(0, 0, item->width(), item->height()));
        for (QQuickItem *clip = item->parentItem(); clip; clip = clip->parentItem()) {
            if (clip->clip()) {
                shown &= clip->mapRectToScene(QRectF(0, 0, clip->width(), clip->height()));
            }
        }
        if (!shown.isEmpty() && !bounds.contains(shown)) {
            return QStringLiteral("\"%1\" shows at %2 to %3 in a box from %4 to %5")
                .arg(item->property("text").toString()).arg(shown.left()).arg(shown.right()).arg(bounds.left()).arg(bounds.right());
        }
    }
    return QString();
}

// Scrolls scroll as far as it goes toward putting select's top at viewY in
// main, opens menu with a press on select and checks that it opened up or
// down as up says, inside the window's frame and without covering select.
void openMenuAt(QQuickWindow *main, QQuickItem *scroll, QQuickItem *select, QObject *menu, qreal viewY, bool up)
{
    QMetaObject::invokeMethod(menu, "close");
    QTRY_VERIFY(!menu->property("visible").toBool());
    const qreal start = scroll->property("originY").toReal();
    const qreal end = start + scroll->property("contentHeight").toReal() - scroll->height();
    const qreal to = scroll->property("contentY").toReal() + select->mapToScene(QPointF()).y() - viewY;
    scroll->setProperty("contentY", std::clamp(to, start, end));
    letSettle();
    const QRectF field = select->mapRectToScene(QRectF(0, 0, select->width(), select->height()));
    QVERIFY2(up == field.center().y() > main->height() / 2, qPrintable(QStringLiteral("%1 sits at %2").arg(select->objectName()).arg(field.top())));
    QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, field.center().toPoint());
    QTRY_VERIFY(menu->property("opened").toBool());
    auto *panel = menu->property("background").value<QQuickItem *>();
    const QRectF box = panel->mapRectToScene(QRectF(0, 0, panel->width(), panel->height()));
    const qreal margin = main->property("margin").toReal();
    const QString where = QStringLiteral("%1 at %2 to %3 opened its menu at %4 to %5 in a frame from %6 to %7")
                              .arg(select->objectName()).arg(field.top()).arg(field.bottom()).arg(box.top()).arg(box.bottom())
                              .arg(margin).arg(main->height() - margin);
    QVERIFY2(box.top() >= margin && box.bottom() <= main->height() - margin, qPrintable(where));
    QVERIFY2(up ? box.bottom() <= field.top() : box.top() >= field.bottom(), qPrintable(where));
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

// The help of the first row under root whose help holds part, or empty.
QString rowHelp(QQuickItem *root, const QString &part)
{
    QList<QQuickItem *> items{root};
    while (!items.isEmpty()) {
        QQuickItem *item = items.takeLast();
        items += item->childItems();
        const QString help = item->property("help").toString();
        if (help.contains(part)) {
            return help;
        }
    }
    return {};
}

// The caption of the Section item sits in.
QString sectionCaption(QQuickItem *item)
{
    while (item && !item->property("caption").isValid()) {
        item = item->parentItem();
    }
    return item ? item->property("caption").toString() : QStringLiteral("(no section)");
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

// An item that counts the taps reaching it, over everything under above
// and under above itself, wherever a press lands.
std::unique_ptr<QQuickItem> tapProbe(QQuickItem *above)
{
    QQmlComponent type(qmlEngine(above->window()));
    type.setData("import QtQuick\nItem { property int taps: 0; TapHandler { onTapped: parent.taps++ } }", QUrl());
    std::unique_ptr<QQuickItem> probe(qobject_cast<QQuickItem *>(type.create()));
    if (probe) {
        probe->setParentItem(above->parentItem());
        probe->stackBefore(above);
        probe->setSize(above->parentItem()->size());
    }
    return probe;
}

// Fills History with 300 dictations ("note 0" to "note 299", ten minutes
// apart, the last ten minutes before newest) kept as text, and the
// Vocabulary with 300 spellings ("Term 000" to "Term 299"). Given an
// audioFolder, each dictation keeps its own audio file there, so its row
// offers Play. Given apps, the dictations go into them in no steady turn,
// so rows the list reuses show other apps.
bool seedLongLists(ApplicationController &controller, const QDateTime &newest, const QString &audioFolder = {},
                   const QStringList &apps = {})
{
    controller.history()->clear({}, {}, true);
    QList<HistoryEntry> entries;
    for (int i = 0; i < 300; ++i) {
        HistoryEntry entry;
        entry.stats.finishedAt = newest.addSecs(-600 * (300 - i));
        entry.stats.words = 2;
        entry.kept = HistoryKeep::Text;
        entry.text = QStringLiteral("note %1").arg(i);
        if (!apps.isEmpty()) {
            entry.stats.appName = apps.at((i + i / 4) % apps.size());
        }
        if (!audioFolder.isEmpty()) {
            entry.kept = HistoryKeep::Audio;
            entry.audioPath = QDir(audioFolder).filePath(QStringLiteral("%1.m4a").arg(i));
            QFile audio(entry.audioPath);
            if (!audio.open(QIODevice::WriteOnly) || audio.write("audio") != 5) {
                return false;
            }
        }
        entries.append(entry);
    }
    return controller.history()->addAll(entries) && controller.settings()->edit([](AppSettings &draft) {
        draft.history.keeps = HistoryKeep::Text;
        draft.vocabulary.clear();
        for (int i = 0; i < 300; ++i) {
            draft.vocabulary.append(VocabularyEntry{QStringLiteral("Term %1").arg(i, 3, 10, QLatin1Char('0'))});
        }
        return true;
    });
}

// Drags the first row of the OrderedList under root by its grip, with a
// real mouse, down past the row under it.
void dragFirstRowDown(QQuickWindow *window, QQuickItem *root)
{
    QList<QQuickItem *> grips;
    QList<QQuickItem *> hidden;
    QList<QQuickItem *> items{root};
    while (!items.isEmpty()) {
        QQuickItem *item = items.takeLast();
        items += item->childItems();
        if (item->property("name").toString() == QLatin1String("grip-vertical")) {
            (item->isVisible() ? grips : hidden).append(item);
        }
    }
    // Fewer than two showed on Windows CI only, the list in a Reveal still
    // folded shut: say whether it was told to open and is still easing, and
    // whether the window draws the frames that ease it.
    if (grips.size() < 2) {
        QQuickItem *hider = root;
        while (hider->parentItem() && !hider->parentItem()->isVisible()) {
            hider = hider->parentItem();
        }
        QQuickItem *card = root;
        while (card && !card->property("editing").isValid()) {
            card = card->parentItem();
        }
        qInfo() << "grips shown" << grips.size() << "hidden" << hidden.size() << "list height" << root->height()
                << "hidden under" << (root->isVisible() ? nullptr : hider) << "open" << hider->property("open")
                << "moving" << hider->property("moving") << "implicit height" << hider->implicitHeight() << "editing"
                << (card ? card->property("editing") : QVariant()) << "window" << window->size() << "exposed" << window->isExposed()
                << "platform" << QGuiApplication::platformName() << "drawn by" << QQuickWindow::sceneGraphBackend();
        for (QWindow *other : QGuiApplication::topLevelWindows()) {
            qInfo() << "window" << other << "visible" << other->isVisible() << "exposed" << other->isExposed();
        }
    }
    QVERIFY(grips.size() >= 2);
    std::sort(grips.begin(), grips.end(), [](QQuickItem *a, QQuickItem *b) { return a->mapToScene(QPointF()).y() < b->mapToScene(QPointF()).y(); });
    const QPoint from = grips.first()->mapToScene(QPointF(grips.first()->width() / 2, grips.first()->height() / 2)).toPoint();
    const int distance = int(grips.at(1)->mapToScene(QPointF()).y() - grips.first()->mapToScene(QPointF()).y()) + 20;
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, from);
    for (int dy = 0; dy <= distance; dy += 4) {
        QTest::mouseMove(window, from + QPoint(0, dy));
        QTest::qWait(10);
    }
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, from + QPoint(0, distance));
    letSettle();
}

// Opens pageId, a page that lists its rows, and returns its list once the
// page it left is gone and the list lists rows, or null.
QQuickItem *openListPage(QQuickWindow *window, QuickNavigation *navigation, const QString &pageId)
{
    navigation->go(pageId);
    QQuickItem *view = nullptr;
    const bool listed = QTest::qWaitFor([&] {
        QList<QQuickItem *> views;
        for (QList<QQuickItem *> items{window->contentItem()}; !items.isEmpty();) {
            QQuickItem *item = items.takeLast();
            items += item->childItems();
            if (item->objectName() == u"pageScroll") {
                views.append(item);
            }
        }
        view = views.size() == 1 ? views.first() : nullptr;
        return view && view->property("count").toInt() > 0;
    });
    letSettle();
    return listed ? view : nullptr;
}

// What scrolls view on its own, frame by frame: its WheelScroll's glide
// first, then the ease its page reveals an item with. Empty when view has
// no WheelScroll.
QList<QObject *> scrollers(QQuickItem *view)
{
    QList<QObject *> found;
    for (QObject *object : view->findChildren<QObject *>()) {
        if (object->inherits("QQuickFrameAnimation") && object->parent()
            && object->parent()->property("flickable").value<QQuickItem *>() == view) {
            found.append(object);
        }
    }
    for (QQuickItem *item = view->parentItem(); item && !found.isEmpty(); item = item->parentItem()) {
        if (QObject *reveal = item->findChild<QObject *>(QStringLiteral("revealScroll"), Qt::FindDirectChildrenOnly)) {
            found.append(reveal);
            break;
        }
    }
    return found;
}

// Waits until view is at rest: nothing scrolls it (scrollers) and it held
// still across a frame. A slow machine scrolls it as far, only later.
bool waitForRest(QQuickWindow *window, QQuickItem *view)
{
    const QList<QObject *> movers = scrollers(view);
    const auto moving = [&movers] {
        return std::ranges::any_of(movers, [](QObject *mover) { return mover->property("running").toBool(); });
    };
    return !movers.isEmpty() && QTest::qWaitFor([&] {
        if (moving()) {
            return false;
        }
        const qreal y = view->property("contentY").toReal();
        QSignalSpy drawn(window, &QQuickWindow::frameSwapped);
        window->update();
        return drawn.wait(1000) && !moving() && view->property("contentY").toReal() == y;
    }, 15000);
}

// Waits until item holds still in window across a drawn frame, as a page
// does once it has slid in. False when it is still moving after 15 s.
bool waitForStill(QQuickWindow *window, QQuickItem *item)
{
    return QTest::qWaitFor([&] {
        const QPointF at = item->mapToScene(QPointF());
        QSignalSpy drawn(window, &QQuickWindow::frameSwapped);
        window->update();
        return drawn.wait(1000) && item->mapToScene(QPointF()) == at;
    }, 15000);
}

// Turns the wheel over view, down for a positive distance, until it has
// scrolled that far or can scroll no further, and returns how far it went
// once view is at rest. Each round turns it the notches the distance left
// takes, then waits for the glide, which moves with the frames, to end. NaN
// when view has no WheelScroll or never comes to rest.
qreal wheelBy(QQuickWindow *window, QQuickItem *view, qreal distance)
{
    const QList<QObject *> movers = scrollers(view);
    if (movers.isEmpty()) {
        return qQNaN();
    }
    // A turn here is three notches, each the lines the system scrolls.
    const QObject *wheelScroll = movers.first()->parent();
    const qreal turn = 3 * wheelScroll->property("wheelLines").toReal() * wheelScroll->property("lineHeight").toReal();
    const qreal from = view->property("contentY").toReal();
    // A round that moves nothing is at an end, which History may yet move
    // by loading more rows.
    for (int still = 0; still < 5;) {
        const qreal before = view->property("contentY").toReal();
        const qreal left = std::abs(distance) - std::abs(before - from);
        if (left <= 0) {
            break;
        }
        for (int i = 0; i < std::ceil(left / turn); ++i) {
            const QPointF at = view->mapToScene({view->width() * 0.86, view->height() * 0.55});
            QWheelEvent wheel(at, window->mapToGlobal(at), {}, {0, distance > 0 ? -360 : 360}, Qt::NoButton,
                              Qt::NoModifier, Qt::NoScrollPhase, false);
            QGuiApplication::sendEvent(window, &wheel);
        }
        if (!waitForRest(window, view)) {
            return qQNaN();
        }
        still = view->property("contentY").toReal() == before ? still + 1 : 0;
        if (still > 0) {
            QTest::qWait(100);
        }
    }
    letSettle();
    return view->property("contentY").toReal() - from;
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

// Types text into window a key at a time, as a person does.
void typeKeys(QWindow *window, const char *text)
{
    for (const char *key = text; *key; ++key) {
        QTest::keyClick(window, *key);
    }
}

// Turns a mouse wheel notches at the scene point at in window, down for a
// positive count, then waits for what it moves to settle.
void wheelAt(QQuickWindow *window, QPointF at, int notches)
{
    for (int i = 0; i < std::abs(notches); ++i) {
        QWheelEvent wheel(at, window->mapToGlobal(at), {}, {0, notches > 0 ? -120 : 120}, Qt::NoButton, Qt::NoModifier,
                          Qt::NoScrollPhase, false);
        QGuiApplication::sendEvent(window, &wheel);
    }
    letSettle();
}

// The items under view that show and match, from the top of view down.
template <typename Matches>
QList<QQuickItem *> shownIn(QQuickItem *view, Matches matches)
{
    QList<QQuickItem *> found;
    for (QList<QQuickItem *> items{view}; !items.isEmpty();) {
        QQuickItem *item = items.takeLast();
        items += item->childItems();
        if (item->isVisible() && matches(item)) {
            found.append(item);
        }
    }
    std::ranges::sort(found, {}, [view](QQuickItem *item) { return item->mapToItem(view, QPointF()).y(); });
    return found;
}

// Whether item shows whole in view's height.
bool insideView(QQuickItem *item, QQuickItem *view)
{
    const QRectF at = item->mapRectToItem(view, item->boundingRect());
    return at.top() > -1 && at.bottom() < view->height() + 1;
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

// The cloud speech service id as window's Models lists it.
QVariantMap cloudService(QQuickWindow *window, const QString &id)
{
    auto *models = qmlEngine(window)->singletonInstance<QuickModels *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Models"));
    for (const QVariant &service : models->cloudServices()) {
        if (service.toMap().value(QStringLiteral("id")).toString() == id) {
            return service.toMap();
        }
    }
    return {};
}

// Saves a key for a cloud service through window's Accounts, as its key
// field does, and says whether Models came to have it.
bool saveCloudKey(QQuickWindow *window, const QString &id)
{
    auto *accounts = qmlEngine(window)->singletonInstance<QuickAccounts *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Accounts"));
    accounts->saveCloudKey(id, QStringLiteral("key-") + id);
    return QTest::qWaitFor([&] { return cloudService(window, id).value(QStringLiteral("keySaved")).toBool(); });
}

// A ready Astra speech service and ChatGPT cleanup through a proxy, so
// the cleanup model normally has its own speed choice.
void setAstraSpeechAndCleanup(QQuickWindow *main, QuickSettings &settings)
{
    const QString api = QStringLiteral("openai-api");
    const QString astra = QStringLiteral("gpt-6.3-astra");
    QVERIFY(saveCloudKey(main, api));
    settings.set(QStringLiteral("speechServices"),
                 QVariantList{QVariantMap{{QStringLiteral("service"), api}, {QStringLiteral("model"), astra}}});
    settings.set(QStringLiteral("refinementEnabled"), true);
    settings.set(QStringLiteral("openAiAuthMode"), QStringLiteral("cliproxy"));
    settings.set(QStringLiteral("cliproxyBaseUrl"), QStringLiteral("http://127.0.0.1:8317"));
    settings.set(QStringLiteral("refinementServices"),
                 QVariantList{QVariantMap{{QStringLiteral("service"), QStringLiteral("openai")}, {QStringLiteral("model"), astra}},
                              QVariantMap{{QStringLiteral("service"), QStringLiteral("local")}, {QStringLiteral("model"), QStringLiteral("qwen3:8b")}},
                              QVariantMap{{QStringLiteral("service"), QStringLiteral("endpoint")}}});
}

// A catalog row's visible badges in the order they appear.
QStringList modelBadges(QQuickItem *row)
{
    QStringList result;
    if (!row) return result;
    QList<QQuickItem *> items{row};
    while (!items.isEmpty()) {
        QQuickItem *item = items.takeFirst();
        items += item->childItems();
        if (item->isVisible() && QByteArray(item->metaObject()->className()).startsWith("Badge")) {
            result.append(item->property("text").toString());
        }
    }
    return result;
}

// The ids of a Menu's items.
QStringList menuIds(QObject *menu)
{
    QStringList ids;
    for (const QVariant &item : menu->property("items").value<QJSValue>().toVariant().toList()) {
        ids.append(item.toMap().value(QStringLiteral("id")).toString());
    }
    return ids;
}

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

// A dictation History keeps the text of, finished now.
HistoryEntry keptDictation(const QString &text)
{
    HistoryEntry entry;
    entry.stats = {QDateTime::currentDateTime(), 6000, int(text.split(u' ').size()), QStringLiteral("Kate"), WritingProfile::Other};
    entry.kept = HistoryKeep::Text;
    entry.text = text;
    return entry;
}

// Deletes every Recording in History, which clearing leaves and whose file
// outlives the test.
void forgetRecordings(ApplicationController &controller)
{
    HistoryQuery recordings;
    recordings.kinds = {HistoryKind::Recording};
    recordings.limit = 1000;
    for (const HistoryHit &hit : controller.history()->search(recordings)) {
        controller.history()->remove(hit.entry.id);
    }
}

} // namespace

// From where it starts, a record of the watched properties each time any of
// them changes, and of each frame window draws if given one, with
// milliseconds since the start. A test that has failed by the time it goes
// prints it: for steps that fail only on macOS or Windows CI, where nothing
// else says why.
class PropertyTrace : public QObject {
    Q_OBJECT

public:
    struct Watched {
        QString name;
        QObject *object;
        const char *property;
    };

    explicit PropertyTrace(QList<Watched> watched, QQuickWindow *window = nullptr)
        : m_watched(std::move(watched))
    {
        m_clock.start();
        const QMetaMethod record = metaObject()->method(metaObject()->indexOfSlot("record()"));
        for (const Watched &w : std::as_const(m_watched)) {
            if (w.object) {
                const QMetaObject *meta = w.object->metaObject();
                connect(w.object, meta->property(meta->indexOfProperty(w.property)).notifySignal(), this, record);
            }
        }
        if (window) {
            connect(window, &QQuickWindow::frameSwapped, this, [this] {
                ++m_frames;
                this->record();
            });
        }
        this->record();
    }
    ~PropertyTrace() override
    {
        if (QTest::currentTestFailed()) {
            for (const QString &line : std::as_const(m_lines)) {
                qInfo().noquote() << "trace:" << line;
            }
        }
    }

private slots:
    void record()
    {
        QStringList state;
        if (m_frames >= 0) {
            state << QStringLiteral("frame %1").arg(m_frames);
        }
        for (const Watched &w : std::as_const(m_watched)) {
            state << w.name + QLatin1Char(' ') + (w.object ? w.object->property(w.property).toString() : QStringLiteral("gone"));
        }
        const QString line = state.join(QLatin1Char(' '));
        if (line != m_last) {
            m_lines << QStringLiteral("%1 ms: %2").arg(m_clock.elapsed()).arg(line);
            m_last = line;
        }
    }

private:
    QList<Watched> m_watched;
    int m_frames = -1;
    QElapsedTimer m_clock;
    QString m_last;
    QStringList m_lines;
};

// Where the last mouse move a window received went, in the window, for a
// failure to say where the pointer was: QCursor doesn't follow QTest's moves.
class LastMouseMove : public QObject {
public:
    explicit LastMouseMove(QWindow *window) { window->installEventFilter(this); }
    QPointF at{-1, -1};

protected:
    bool eventFilter(QObject *, QEvent *event) override
    {
        if (event->type() == QEvent::MouseMove) {
            at = static_cast<QMouseEvent *>(event)->position();
        }
        return false;
    }
};

// What a press on a jump bar link does to its page: the link jumped to,
// where the page is scrolled, its content's and its own height, whether it
// is still scrolling to the section, and the link lit.
QList<PropertyTrace::Watched> jumpWatched(QQuickItem *page, QQuickItem *bar)
{
    auto *scroll = page->property("flickable").value<QObject *>();
    return {{QStringLiteral("jumped"), page, "_jumped"},
            {QStringLiteral("contentY"), scroll, "contentY"},
            {QStringLiteral("contentHeight"), scroll, "contentHeight"},
            {QStringLiteral("height"), scroll, "height"},
            {QStringLiteral("scrolling"), page->findChild<QObject *>(QStringLiteral("revealScroll")), "running"},
            {QStringLiteral("lit"), bar, "currentIndex"}};
}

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
        for (const QString query : {QStringLiteral("shortcut"), QStringLiteral("api key"), QStringLiteral("paste"), QStringLiteral("refinement"),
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
            steps.append({QStringLiteral("models cleanup view"), [navigation, modelsPage] {
                              navigation->goToRow(QStringLiteral("models"), QStringLiteral("refinementServices"));
                              QTRY_VERIFY(modelsPage() && modelsPage()->property("view").toString() == QLatin1String("refinement"));
                          }});
            steps.append({QStringLiteral("models edit order"), [main, modelsPage] {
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
            steps.append({QStringLiteral("models speech badges"), [navigation, modelsPage] {
                              navigation->goToRow(QStringLiteral("models"), QStringLiteral("speechServices"));
                              QTRY_VERIFY(modelsPage() && modelsPage()->property("view").toString() == QLatin1String("speech"));
                          }});
            steps.append({QStringLiteral("models astra one request"), [main, navigation, &controller, &settings] {
                              setAstraSpeechAndCleanup(main, settings);
                              navigation->goToRow(QStringLiteral("models"), QStringLiteral("refinementServices"));
                              letSettle();
                              controller.providerAvailability()->noteSignIn(QStringLiteral("openai"), true);
                              QQuickItem *order = findItem(main->contentItem(), QStringLiteral("refinementOrderRow"));
                              QVERIFY(order && order->property("help").toString().contains(QStringLiteral("one request")));
                          }});
            steps.append({QStringLiteral("models astra with luna"), [&settings] {
                              settings.set(QStringLiteral("refinementServices"),
                                           QVariantList{QVariantMap{{QStringLiteral("service"), QStringLiteral("openai")},
                                                                    {QStringLiteral("model"), QStringLiteral("gpt-6-luna")}},
                                                        QVariantMap{{QStringLiteral("service"), QStringLiteral("local")}},
                                                        QVariantMap{{QStringLiteral("service"), QStringLiteral("endpoint")}}});
                          }});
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

    // A later service's picker offers "Same as Spoken language" first and
    // checks it while the service has no language chosen, its button
    // showing the language it listens for; choosing it drops the choice.
    void aLaterServiceLanguageCanFollowTheSpokenOneAgain()
    {
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        settings.set(QStringLiteral("spokenLanguage"), QStringLiteral("de"));
        settings.set(QStringLiteral("speechServices"),
                     QVariantList{QVariantMap{{QStringLiteral("service"), QStringLiteral("codex")}},
                                  QVariantMap{{QStringLiteral("service"), QStringLiteral("claude")},
                                              {QStringLiteral("language"), QStringLiteral("fr")}}});
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        // Claude's own speech choices are in its panel.
        QQuickItem *panel = openServicePanel(main, navigation, QStringLiteral("claude"));
        QVERIFY(panel);
        QQuickItem *picker = nullptr;
        QTRY_VERIFY((picker = findItem(panel, QStringLiteral("serviceLanguage_claude"))));
        const QVariantMap first =
            picker->property("options").value<QJSValue>().toVariant().toList().value(0).toMap();
        QCOMPARE(first.value(QStringLiteral("id")).toString(), QString());
        QCOMPARE(first.value(QStringLiteral("label")).toString(), QStringLiteral("Same as Spoken language"));
        QCOMPARE(picker->property("currentId").toString(), QStringLiteral("fr"));
        QCOMPARE(picker->property("shownId").toString(), QStringLiteral("fr"));

        QVERIFY(QMetaObject::invokeMethod(picker, "chosen", Q_ARG(QString, QString())));
        QTRY_VERIFY(controller.settings()->snapshot().speech.services.choice(QStringLiteral("claude")).language.isEmpty());
        QTRY_COMPARE(picker->property("currentId").toString(), QString());
        QCOMPARE(picker->property("shownId").toString(), QStringLiteral("de"));
    }

    // A later speech service on This computer or Your server shows the
    // language it listens for in its panel, as Codex dictation and Claude do.
    void eachLaterServiceListensForItsLanguageInItsPanel_data()
    {
        QTest::addColumn<QString>("service");
        QTest::addColumn<QString>("group");
        QTest::newRow("your server") << QStringLiteral("endpoint") << QStringLiteral("servers");
#ifdef SPEECHER_WITH_LOCAL_SPEECH
        QTest::newRow("this computer") << QStringLiteral("local") << QStringLiteral("computer");
#endif
    }
    void eachLaterServiceListensForItsLanguageInItsPanel()
    {
        QFETCH(QString, service);
        QFETCH(QString, group);
        ApplicationController controller(true);
        QuickSettings(&controller).set(QStringLiteral("speechServices"),
                                       QVariantList{QVariantMap{{QStringLiteral("service"), QStringLiteral("codex")}},
                                                    QVariantMap{{QStringLiteral("service"), service},
                                                                {QStringLiteral("language"), QStringLiteral("fr")}}});
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        QQuickItem *panel = openServicePanel(main, navigation, group);
        QVERIFY(panel);
        QQuickItem *picker = nullptr;
        QTRY_VERIFY((picker = findItem(panel, QStringLiteral("serviceLanguage_") + service)) && picker->isVisible());
        QCOMPARE(picker->property("currentId").toString(), QStringLiteral("fr"));
    }

    // Your server takes a typed model, so a server that lists none still
    // joins the order, as a backup, and its entry has its row in the
    // catalog even with no model, which runs the server's default.
    void aServerThatListsNoModelsJoinsTheOrder()
    {
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        settings.set(QStringLiteral("speechServices"), test::serviceOrder({QStringLiteral("codex")}));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        QQuickItem *panel = openServicePanel(main, navigation, QStringLiteral("servers"));
        QVERIFY(panel);
        QQuickItem *field = nullptr;
        QTRY_VERIFY((field = findItem(findItem(panel, QStringLiteral("jobChoices_speech")), QStringLiteral("serviceModel")))
                    && field->isVisible());
        QVERIFY(QMetaObject::invokeMethod(field, "chosen", Q_ARG(QString, QStringLiteral("large-v3"))));
        QTRY_COMPARE(controller.settings()->snapshot().speech.services.order,
                     (QStringList{QStringLiteral("codex"), QStringLiteral("endpoint")}));
        QCOMPARE(controller.settings()->snapshot().speech.services.choice(QStringLiteral("endpoint")).model, QStringLiteral("large-v3"));
        QTRY_VERIFY(findItem(main->contentItem(), QStringLiteral("modelRow_model:speech/endpoint/large-v3")));

        settings.set(QStringLiteral("speechServices"),
                     QVariantList{QVariantMap{{QStringLiteral("service"), QStringLiteral("codex")}},
                                  QVariantMap{{QStringLiteral("service"), QStringLiteral("endpoint")}, {QStringLiteral("model"), QString()}}});
        QQuickItem *row = nullptr;
        QTRY_VERIFY((row = findItem(main->contentItem(), QStringLiteral("modelRow_model:speech/endpoint"))));
        QTRY_COMPARE(modelBadges(row), QStringList{QStringLiteral("Backup 1")});
    }

    // The Spoken language's picker opens with every language, narrows as you
    // type by English name, own name or code, closes on Escape and chooses
    // with the arrows and Return. A service card's count of languages opens
    // the same list of only that service's, without choosing the card, and
    // it stays open while Models' changes make the cards again.
    void languagePickerChoosesAndShowsLanguages_data() { themes(); }
    void languagePickerChoosesAndShowsLanguages()
    {
        QFETCH(QString, theme);
        ApplicationController controller(true);
        QuickSettings(&controller).set(QStringLiteral("themeControl"), theme);
        QuickSettings(&controller).set(QStringLiteral("speechServices"),
                                       test::serviceOrder({QStringLiteral("claude"), QStringLiteral("codex")}));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        const auto language = [&controller] { return controller.settings()->snapshot().speech.language; };
        QCOMPARE(language(), QStringLiteral("en"));

        QObject *picker = nullptr;
        QObject *popover = nullptr;
        QObject *search = nullptr;
        QObject *rows = nullptr;
        // The label of each row the popover shows.
        const auto shown = [&rows] {
            QStringList labels;
            for (int i = 0; i < rows->property("count").toInt(); ++i) {
                QQuickItem *row = nullptr;
                QMetaObject::invokeMethod(rows, "itemAtIndex", Q_RETURN_ARG(QQuickItem *, row), Q_ARG(int, i));
                labels.append(row ? row->property("text").toString() : QString());
            }
            return labels;
        };
        const auto type = [main](const char *text) {
            for (const char *key = text; *key; ++key) {
                QTest::keyClick(main, *key);
            }
        };
        int hovered = -1;
        QObject *serviceLanguages = nullptr;

        runSteps({
            {QStringLiteral("models page"), [navigation] { navigation->go(QStringLiteral("models")); }},
            {QStringLiteral("open the picker"), [&] {
                 picker = main->findChild<QObject *>(QStringLiteral("languageSelect_spokenLanguage"));
                 QVERIFY(picker);
                 popover = picker->findChild<QObject *>(QStringLiteral("languagePopover"));
                 QVERIFY(popover);
                 QVERIFY(!popover->property("opened").toBool());
                 QVERIFY(QMetaObject::invokeMethod(picker, "click"));
             }},
            {QStringLiteral("type a language's own name"), [&] {
                 QTRY_VERIFY(popover->property("opened").toBool());
                 search = popover->findChild<QObject *>(QStringLiteral("languageSearch"));
                 rows = popover->findChild<QObject *>(QStringLiteral("languageRows"));
                 QVERIFY(search && rows);
                 QCOMPARE(rows->property("count").toInt(), knownSpokenLanguages().size());
                 type("deutsch");
             }},
            {QStringLiteral("search by English name and code"), [&] {
                 QCOMPARE(search->property("text").toString(), QStringLiteral("deutsch"));
                 QCOMPARE(shown(), QStringList{QStringLiteral("German (Deutsch)")});
                 search->setProperty("text", QStringLiteral("german"));
                 QCOMPARE(shown(), QStringList{QStringLiteral("German (Deutsch)")});
                 search->setProperty("text", QStringLiteral("yue"));
                 QCOMPARE(shown(), QStringList{QStringLiteral("Cantonese (粵語)")});
                 QTest::keyClick(main, Qt::Key_Escape);
             }},
            {QStringLiteral("reopen after Escape"), [&] {
                 QTRY_VERIFY(!popover->property("opened").toBool());
                 QCOMPARE(language(), QStringLiteral("en"));
                 QVERIFY(QMetaObject::invokeMethod(picker, "click"));
             }},
            {QStringLiteral("choose with the keys"), [&] {
                 QTRY_VERIFY(popover->property("opened").toBool());
                 QCOMPARE(search->property("text").toString(), QString());
                 // From English, two down is Faroese.
                 QTest::keyClick(main, Qt::Key_Down);
                 QTest::keyClick(main, Qt::Key_Down);
                 QTest::keyClick(main, Qt::Key_Return);
             }},
            {QStringLiteral("follow Codex's count of languages"), [&] {
                 QTRY_VERIFY(!popover->property("opened").toBool());
                 QCOMPARE(language(), QStringLiteral("fo"));
                 QCOMPARE(picker->property("currentId").toString(), QStringLiteral("fo"));

                 QQuickItem *codexLanguages = findItem(findItem(main->contentItem(), QStringLiteral("modelRow_model:speech/codex")),
                                                       QStringLiteral("modelLanguages"));
                 serviceLanguages = main->findChild<QObject *>(QStringLiteral("speechLanguages"));
                 QVERIFY(codexLanguages);
                 QVERIFY(serviceLanguages);
                 QCOMPARE(codexLanguages->property("link").toString(), QStringLiteral("67 languages"));
                 QVERIFY(QMetaObject::invokeMethod(codexLanguages, "activated"));
             }},
            {QStringLiteral("only Codex's languages"), [&] {
                 QTRY_VERIFY(serviceLanguages->property("opened").toBool());
                 auto *codexRows = serviceLanguages->findChild<QObject *>(QStringLiteral("languageRows"));
                 QVERIFY(codexRows);
                 QCOMPARE(codexRows->property("count").toInt(), 67);
                 // Following it chooses nothing.
                 QCOMPARE(controller.settings()->snapshot().speech.services.order,
                          (QStringList{QStringLiteral("claude"), QStringLiteral("codex")}));
                 // A row drawn wider than the font measures it, as Windows
                 // draws them, widens a popover opened from a link too.
                 QVERIFY(QMetaObject::invokeMethod(serviceLanguages, "measure", Q_ARG(QVariant, 400)));
                 QTRY_VERIFY2(serviceLanguages->property("width").toReal() > 400,
                              qPrintable(serviceLanguages->property("width").toString()));
                 QTest::keyClick(main, Qt::Key_Escape);
             }},
            {QStringLiteral("rest the pointer on a row of the picker"), [&] {
                 QTRY_VERIFY(!serviceLanguages->property("opened").toBool());
                 QVERIFY(QMetaObject::invokeMethod(picker, "click"));
             }},
            {QStringLiteral("arrow down under the still pointer"), [&] {
                 QTRY_VERIFY(popover->property("opened").toBool());
                 // The first row wholly in view, found from the rows rather
                 // than a point, which can fall between two rows.
                 int top = -1;
                 QQuickItem *row = nullptr;
                 const auto findRow = [&] {
                     const qreal contentY = rows->property("contentY").toReal();
                     top = -1;
                     for (int i = 0; top < 0 && i < rows->property("count").toInt(); ++i) {
                         QQuickItem *item = nullptr;
                         QMetaObject::invokeMethod(rows, "itemAtIndex", Q_RETURN_ARG(QQuickItem *, item), Q_ARG(int, i));
                         if (item && item->y() >= contentY) {
                             top = i;
                         }
                     }
                     hovered = top + 2;
                     row = nullptr;
                     QMetaObject::invokeMethod(rows, "itemAtIndex", Q_RETURN_ARG(QQuickItem *, row), Q_ARG(int, hovered));
                     return top >= 0 && row;
                 };
                 QTRY_VERIFY2(findRow(), qPrintable(QStringLiteral("top %1, contentY %2, count %3, height %4")
                                                        .arg(top)
                                                        .arg(rows->property("contentY").toReal())
                                                        .arg(rows->property("count").toInt())
                                                        .arg(rows->property("height").toReal())));
                 // The pointer comes onto the row, then rests there.
                 const QPointF centre = row->mapToScene(QPointF(row->width() / 2, row->height() / 2));
                 QTest::mouseMove(main, (centre - QPointF(0, 3)).toPoint());
                 QTest::mouseMove(main, centre.toPoint());
                 // A frame after each, as on screen, so the list scrolls under
                 // the pointer between presses.
                 for (int i = 0; i < 12; ++i) {
                     QTest::keyClick(main, Qt::Key_Down);
                     QTest::qWait(50);
                 }
                 QTest::keyClick(main, Qt::Key_Return);
             }},
            {QStringLiteral("Return takes the row twelve below the pointer's"), [&] {
                 QTRY_VERIFY(!popover->property("opened").toBool());
                 const QString expected =
                     picker->property("options").value<QJSValue>().property(hovered + 12).property("id").toString();
                 QCOMPARE(picker->property("currentId").toString(), expected);
             }},
        });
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

    // A real press on any control of the Settings dialog, its pages and
    // folds, and on any entry of a menu one opens, reaches only that control:
    // nothing under the dialog sees it, neither Home's rows and the sidebar
    // nor a handler watching the whole window, and the dialog stays open
    // unless the press closed it or followed a link out of it.
    void pressesInTheSettingsDialogReachNothingUnderIt()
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
        auto *schema = qmlEngine(main)->singletonInstance<QObject *>(QStringLiteral("Speecher.Wording"), QStringLiteral("Schema"));
        QQuickItem *dialog = findItem(main->contentItem(), QStringLiteral("settingsDialog"));
        QQuickItem *toastActions = findItem(main->contentItem(), QStringLiteral("toastActions"));
        QVERIFY(navigation && schema && dialog && toastActions);
        QObject *toast = findItem(main->contentItem(), QStringLiteral("toast"));
        QCOMPARE(navigation->current(), QStringLiteral("home"));

        const std::unique_ptr<QQuickItem> probe = tapProbe(dialog);
        QVERIFY(probe);

        // Each page of the dialog, then each fold.
        QList<std::pair<QString, QString>> views;
        for (const QString &page : QuickNavigation::dialogPages()) {
            views.append({page, QString()});
        }
        for (const QVariant &fold : schema->property("folds").value<QJSValue>().toVariant().toList()) {
            views.append({fold.toMap().value(QStringLiteral("page")).toString(), fold.toMap().value(QStringLiteral("id")).toString()});
        }
        const auto open = [&](const QString &page, const QString &fold) {
            if (fold.isEmpty()) {
                navigation->go(page);
            } else {
                navigation->goToRow(page, fold);
            }
            letSettle();
        };
        // The first entry of a menu open in the window, or null.
        const std::function<QQuickItem *(QQuickItem *)> firstEntry = [&](QQuickItem *item) -> QQuickItem * {
            for (QQuickItem *child : item->childItems()) {
                if (!child->isVisible() || child->opacity() == 0) {
                    continue;
                }
                if (child->inherits("QQuickItemDelegate")) {
                    return child;
                }
                if (QQuickItem *found = firstEntry(child)) {
                    return found;
                }
            }
            return nullptr;
        };
        const auto menuEntry = [&]() -> QQuickItem * {
            for (QQuickItem *child : main->contentItem()->childItems()) {
                if (child->inherits("QQuickOverlay")) {
                    return firstEntry(child);
                }
            }
            return nullptr;
        };
        // What a press can reach: Tab's stops, as every control that acts is one.
        const auto controlsIn = [](QQuickItem *root) {
            QList<QPointer<QQuickItem>> controls;
            const std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
                for (QQuickItem *child : item->childItems()) {
                    if (!child->isVisible() || !child->isEnabled() || child->opacity() == 0) {
                        continue;
                    }
                    if (child->activeFocusOnTab() && child->width() > 0 && child->height() > 0) {
                        controls.append(child);
                    }
                    walk(child);
                }
            };
            walk(root);
            return controls;
        };
        // Presses item at its middle, scrolled into the dialog's view.
        const auto press = [&](QQuickItem *item, const QString &what) {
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
            QMetaObject::invokeMethod(toast, "dismiss");
            QTRY_VERIFY(!toastActions->parentItem()->isVisible());
            const QPointF at = item->mapToScene(QPointF(item->width() / 2, item->height() / 2));
            // Folded away out of sight, as in a closed Reveal: nothing to press.
            for (QQuickItem *p = item->parentItem(); p; p = p->parentItem()) {
                if (p->clip() && !p->contains(p->mapFromScene(at))) {
                    return;
                }
            }
            qInfo().noquote() << "press:" << what;
            QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, at.toPoint());
            QTest::qWait(150);
            QVERIFY2(probe->property("taps").toInt() == 0, qPrintable(what + QStringLiteral(" reached under the dialog")));
        };

        for (const auto &[page, fold] : views) {
            const QString view = fold.isEmpty() ? page : page + QStringLiteral(" › ") + fold;
            open(page, fold);
            // The view's heading names the page or the fold showing.
            const auto heading = [dialog] { return findItem(dialog, QStringLiteral("settingsTitle"))->property("text").toString(); };
            const QString shown = heading();
            QList<QPointer<QQuickItem>> controls = controlsIn(dialog);
            QVERIFY2(controls.size() > 3, qPrintable(view));
            for (int i = 0; i < controls.size(); ++i) {
                QQuickItem *control = controls.at(i);
                if (!control || !control->isVisible()) {
                    continue;
                }
                const QString what = view + QStringLiteral(": ") + QString::fromLatin1(control->metaObject()->className()) + QLatin1Char(' ')
                                   + control->objectName() + QLatin1Char(' ') + control->property("text").toString();
                const bool closes = control->objectName() == QLatin1String("settingsClose");
                press(control, what);
                if (QTest::currentTestFailed()) {
                    return;
                }
                if (QQuickItem *entry = menuEntry()) {
                    press(entry, what + QStringLiteral(" › its menu's first entry"));
                    if (QTest::currentTestFailed()) {
                        return;
                    }
                    if (menuEntry()) {
                        QTest::keyClick(main, Qt::Key_Escape);
                        letSettle();
                    }
                }
                QCOMPARE(navigation->current() == QLatin1String("home"), !navigation->dialogPage().isEmpty() || closes);
                if (navigation->dialogPage() != page || heading() != shown) {
                    // It closed the dialog, left it by a link or moved it on:
                    // the rest of the view's controls, from a fresh view.
                    QVERIFY2(navigation->dialogPage().isEmpty() || navigation->dialogPage() == page || isInside(control, QStringLiteral("settingsList")),
                             qPrintable(what + QStringLiteral(" moved the dialog to ") + navigation->dialogPage()));
                    navigation->go(QStringLiteral("home"));
                    open(page, fold);
                    controls = controlsIn(dialog);
                }
            }
        }
    }

    // A real press on the search palette or on a toast's button over the
    // Settings dialog reaches only what was pressed: the dialog and what is
    // under it see none of it.
    void pressesOverTheSettingsDialogReachOnlyWhatWasPressed()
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
        auto *toaster = qmlEngine(main)->singletonInstance<QObject *>(QStringLiteral("Speecher.Controls"), QStringLiteral("Toaster"));
        auto *search = main->findChild<QQuickItem *>(QStringLiteral("searchPalette"));
        QVERIFY(navigation && toaster && search);
        // Over the dialog, under the palette and the toast.
        const std::unique_ptr<QQuickItem> probe = tapProbe(search);
        QVERIFY(probe);
        // The taps that reached under what a press at at on item pressed.
        const auto press = [&](QQuickItem *item, QPointF at) {
            QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, item->mapToScene(at).toPoint());
            QTest::qWait(150);
            return probe->property("taps").toInt();
        };
        const auto middle = [](QQuickItem *item) { return QPointF(item->width() / 2, item->height() / 2); };
        navigation->go(QStringLiteral("general"));
        QTRY_VERIFY(findItem(main->contentItem(), QStringLiteral("generalPage")));
        letSettle();

        // A result's switch, the result, and the palette's scrim.
        QMetaObject::invokeMethod(search, "open");
        search->setProperty("query", QStringLiteral("rounded corners"));
        letSettle();
        QQuickItem *list = nullptr;
        const std::function<void(QQuickItem *)> findList = [&](QQuickItem *item) {
            for (QQuickItem *child : item->childItems()) {
                if (!list && child->inherits("QQuickListView")) {
                    list = child;
                }
                findList(child);
            }
        };
        findList(search);
        QVERIFY(list);
        auto *hit = list->property("currentItem").value<QQuickItem *>();
        QVERIFY(hit);
        QQuickItem *toggle = nullptr;
        const std::function<void(QQuickItem *)> findSwitch = [&](QQuickItem *item) {
            for (QQuickItem *child : item->childItems()) {
                if (!toggle && child->isVisible() && QByteArray(child->metaObject()->className()).startsWith("Switch")) {
                    toggle = child;
                }
                findSwitch(child);
            }
        };
        findSwitch(hit);
        QVERIFY(toggle);
        QCOMPARE(press(toggle, middle(toggle)), 0);
        QVERIFY(search->property("shown").toBool());
        QCOMPARE(press(hit, QPointF(60, hit->height() / 2)), 0);
        QVERIFY(!search->property("shown").toBool());
        QCOMPARE(navigation->dialogPage(), QStringLiteral("general"));
        letSettle();
        QMetaObject::invokeMethod(search, "open");
        letSettle();
        QCOMPARE(press(search, QPointF(search->width() / 2, search->height() - 60)), 0);
        QVERIFY(!search->property("shown").toBool());
        QCOMPARE(navigation->dialogPage(), QStringLiteral("general"));

        // A toast's button.
        const QVariantMap undo{{QStringLiteral("actionText"), QStringLiteral("Undo")}};
        QVERIFY(QMetaObject::invokeMethod(toaster, "show", Q_ARG(QVariant, QStringLiteral("Theme changed")), Q_ARG(QVariant, undo)));
        QQuickItem *actions = findItem(main->contentItem(), QStringLiteral("toastActions"));
        QVERIFY(actions);
        QQuickItem *button = actions->childItems().first();
        // Pressed once the toast has grown around it: until then the toast
        // cuts it off, and a press where it doesn't show goes under.
        QQuickItem *toast = findItem(main->contentItem(), QStringLiteral("toast"));
        QTRY_VERIFY(toast->boundingRect().contains(button->mapRectToItem(toast, button->boundingRect())));
        QCOMPARE(press(button, middle(button)), 0);
        QTRY_VERIFY(!actions->parentItem()->isVisible());
        QCOMPARE(navigation->dialogPage(), QStringLiteral("general"));
    }

    // A real press on a fix sheet's link, or beside the sheet, reaches only
    // the link or the sheet: the page under it sees none of it.
    void aPressOnAFixSheetReachesNothingUnderIt()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        letSettle();
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QPointer<QObject> sheet = main->findChild<QObject *>(QStringLiteral("fixSheet"));
        QVERIFY(navigation && sheet);
        QQuickItem *overlay = nullptr;
        for (QQuickItem *child : main->contentItem()->childItems()) {
            if (child->inherits("QQuickOverlay")) {
                overlay = child;
            }
        }
        QVERIFY(overlay);
        const std::unique_ptr<QQuickItem> probe = tapProbe(overlay);
        QVERIFY(probe);
        const auto open = [&sheet] {
            QMetaObject::invokeMethod(sheet, "openFor", Q_ARG(QVariant, QStringLiteral("speech")), Q_ARG(QVariant, QStringLiteral("codex")));
            letSettle();
        };
        open();
        QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, QPoint(30, main->height() - 30));
        QTRY_VERIFY(!sheet->property("visible").toBool());
        QCOMPARE(probe->property("taps").toInt(), 0);
        open();
        QQuickItem *link = nullptr;
        const std::function<void(QQuickItem *)> findLink = [&](QQuickItem *item) {
            for (QQuickItem *child : item->childItems()) {
                if (!link && child->isVisible() && child->property("text").toString() == QLatin1String("Open Models")) {
                    link = child;
                }
                findLink(child);
            }
        };
        findLink(sheet->property("contentItem").value<QQuickItem *>());
        QVERIFY(link);
        QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, link->mapToScene(QPointF(link->width() / 2, link->height() / 2)).toPoint());
        QTRY_COMPARE(navigation->current(), QStringLiteral("models"));
        QCOMPARE(probe->property("taps").toInt(), 0);
    }

    // In a short window the Settings dialog, a fix sheet of each kind and
    // the search palette's card sit wholly below the title strip, clear of
    // its search field, and inside the window's frame.
    void aShortWindowKeepsDialogsBelowTheTitleStrip()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        main->resize(1100, 600);
        QTRY_COMPARE(main->height(), 600);
        letSettle();
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QObject *sheet = main->findChild<QObject *>(QStringLiteral("fixSheet"));
        QObject *palette = main->findChild<QObject *>(QStringLiteral("searchPalette"));
        QVERIFY(navigation && sheet && palette);
        const qreal margin = main->property("margin").toReal();
        const qreal stripBottom = margin + main->property("titleBarHeight").toReal();
        const auto inPlace = [&](const QRectF &box, const QString &what) {
            return box.top() > stripBottom && box.bottom() < main->height() - margin
                ? QString()
                : QStringLiteral("%1 spans %2 to %3; the strip ends at %4, the frame at %5")
                      .arg(what).arg(box.top()).arg(box.bottom()).arg(stripBottom).arg(main->height() - margin);
        };
        const auto boxOf = [](QQuickItem *item) { return item->mapRectToScene(QRectF(0, 0, item->width(), item->height())); };

        navigation->go(QStringLiteral("general"));
        QQuickItem *panel = nullptr;
        QTRY_VERIFY((panel = findItem(main->contentItem(), QStringLiteral("settingsPanel"))));
        letSettle();
        QString wrong = inPlace(boxOf(panel), QStringLiteral("The Settings dialog"));
        QVERIFY2(wrong.isEmpty(), qPrintable(wrong));
        navigation->closeDialog();
        letSettle();

        for (const QString &service : {QStringLiteral("codex"), QStringLiteral("chatgpt-astra"), QStringLiteral("claude"),
                                       QStringLiteral("local"), QStringLiteral("endpoint")}) {
            QMetaObject::invokeMethod(sheet, "openFor", Q_ARG(QVariant, QStringLiteral("speech")), Q_ARG(QVariant, service));
            letSettle();
            const QRectF box(sheet->property("x").toReal(), sheet->property("y").toReal(), sheet->property("width").toReal(),
                             sheet->property("height").toReal());
            wrong = inPlace(box, QStringLiteral("The fix sheet for ") + service);
            QVERIFY2(wrong.isEmpty(), qPrintable(wrong));
            QMetaObject::invokeMethod(sheet, "close");
            QTRY_VERIFY(!sheet->property("visible").toBool());
        }

        QMetaObject::invokeMethod(palette, "open");
        palette->setProperty("query", QStringLiteral("a"));
        letSettle();
        QQuickItem *card = findItem(main->contentItem(), QStringLiteral("searchCard"));
        QVERIFY(card);
        wrong = inPlace(boxOf(card), QStringLiteral("The search palette"));
        QVERIFY2(wrong.isEmpty(), qPrintable(wrong));
    }

    // A select's menu never leaves the window's frame: in a short window,
    // Colors, with installed schemes too many to fit either side of the
    // middle, opens down near the top of the view, up near the bottom and
    // toward the more room in the middle, no taller than the room there and
    // without covering the select. Captured for review with the dialog at
    // that size.
    void aMenuOpensTowardTheRoomInsideTheWindow_data() { themes(); }
    void aMenuOpensTowardTheRoomInsideTheWindow()
    {
        const QDir schemes(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QStringLiteral("/color-schemes"));
        QVERIFY(schemes.mkpath(QStringLiteral(".")));
        const auto removeSchemes = qScopeGuard([schemes] { QDir(schemes).removeRecursively(); });
        for (const QString &name : {QStringLiteral("Amber"), QStringLiteral("Birch"), QStringLiteral("Cedar")}) {
            QFile file(schemes.filePath(name + QStringLiteral(".colors")));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("[Colors:Selection]\nBackgroundNormal=61,174,233\n[Colors:View]\nBackgroundNormal=255,255,255\n"
                       "ForegroundNegative=218,68,83\n[Colors:Window]\nBackgroundNormal=239,240,241\n"
                       "ForegroundNormal=35,38,41\n[General]\nName=" + name.toUtf8() + "\n");
        }
        QFETCH(QString, theme);
        ApplicationController controller(true);
        QuickSettings(&controller).set(QStringLiteral("themeControl"), theme);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        main->resize(1100, 600);
        QTRY_COMPARE(main->height(), 600);
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        QQuickItem *select = nullptr;
        QQuickItem *scroll = nullptr;
        const auto openAt = [&](qreal viewY, bool up) {
            openMenuAt(main, scroll, select, select->property("popup").value<QObject *>(), viewY, up);
        };
        const auto viewTop = [&] { return scroll->mapToScene(QPointF()).y(); };
        const auto viewMiddle = [&] { return scroll->mapToScene(QPointF(0, scroll->height() / 2)).y(); };
        runSteps({
            {QStringLiteral("general in a short window"), [&] {
                 navigation->go(QStringLiteral("general"));
                 QTRY_VERIFY((select = findItem(main->contentItem(), QStringLiteral("colorScheme"))));
                 QQuickItem *dialog = findItem(main->contentItem(), QStringLiteral("settingsDialog"));
                 QTRY_VERIFY((scroll = findItem(dialog, QStringLiteral("pageScroll"))));
                 main->setProperty("captureHeight", 600);
             }},
            {QStringLiteral("colors near the top of a short window"), [&] {
                 openAt(viewTop(), false);
                 main->setProperty("captureHeight", 600);
             }},
            {QStringLiteral("colors in the middle of a short window"), [&] {
                 openAt(viewMiddle(), true);
                 main->setProperty("captureHeight", 600);
             }},
            {QStringLiteral("colors near the bottom of a short window"), [&] {
                 openAt(main->height(), true);
                 main->setProperty("captureHeight", 600);
             }},
        }, main);
    }

    // A menu builds its rows, and measures them, when it first opens, since
    // a page holds many that nobody opens: Colors' closed menu has no rows,
    // and once open it lists every option, as wide as the widest from its
    // first frame on.
    void aMenuBuildsItsRowsWhenItFirstOpens()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"))
            ->go(QStringLiteral("general"));
        QQuickItem *select = nullptr;
        QTRY_VERIFY((select = findItem(main->contentItem(), QStringLiteral("colorScheme"))));
        letSettle();
        auto *menu = select->property("popup").value<QObject *>();
        auto *list = menu->property("contentItem").value<QQuickItem *>();
        QVERIFY(menu && list);
        QCOMPARE(list->property("count").toInt(), 0);
        qreal firstWidth = -1;
        connect(main, &QQuickWindow::frameSwapped, menu, [&] {
            if (firstWidth < 0 && menu->property("visible").toBool()) {
                firstWidth = menu->property("width").toReal();
            }
        });
        QVERIFY(QMetaObject::invokeMethod(menu, "open"));
        QTRY_VERIFY(menu->property("opened").toBool());
        letSettle();
        QCOMPARE(list->property("count").toInt(), select->property("options").toList().size());
        QCOMPARE(menu->property("width").toReal(), firstWidth);
        const QList<QQuickItem *> rows = list->property("contentItem").value<QQuickItem *>()->childItems();
        QVERIFY(!rows.isEmpty());
        for (QQuickItem *row : rows) {
            QVERIFY2(row->implicitWidth() <= row->width() + 0.5, qPrintable(row->property("text").toString()));
        }
    }

    // The Spoken language select's popover opens as a select's menu does,
    // on Models and on Home's setup card: in a short window it opens toward
    // the more room, inside the window's frame and without covering the
    // select, and keeps its search field in view over a list that scrolls.
    void aLanguagePopoverOpensTowardTheRoomInsideTheWindow()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        main->resize(1100, 600);
        QTRY_COMPARE(main->height(), 600);
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        const std::pair<QString, QString> selects[] = {{QStringLiteral("models"), QStringLiteral("languageSelect_spokenLanguage")},
                                                       {QStringLiteral("home"), QStringLiteral("homeSpokenLanguage")}};
        for (const auto &[pageId, selectName] : selects) {
            navigation->go(pageId);
            QQuickItem *select = nullptr;
            QTRY_VERIFY((select = findItem(main->contentItem(), selectName)) && select->isVisible());
            // In place, once the page has come in.
            letSettle();
            QQuickItem *scroll = select;
            while (scroll && scroll->objectName() != QLatin1String("pageScroll")) {
                scroll = scroll->parentItem();
            }
            QVERIFY(scroll);
            auto *popover = select->findChild<QObject *>(QStringLiteral("languagePopover"));
            auto *search = popover->findChild<QQuickItem *>(QStringLiteral("languageSearch"));
            auto *rows = popover->findChild<QQuickItem *>(QStringLiteral("languageRows"));
            QVERIFY(search && rows);
            const qreal viewTop = scroll->mapToScene(QPointF()).y();
            const qreal viewMiddle = scroll->mapToScene(QPointF(0, scroll->height() / 2)).y();
            const qreal viewBottom = scroll->mapToScene(QPointF(0, scroll->height())).y() - select->height() - 16;
            for (const auto &[viewY, up] : {std::pair{viewTop, false}, {viewMiddle, true}, {viewBottom, true}}) {
                openMenuAt(main, scroll, select, popover, viewY, up);
                if (QTest::currentTestFailed()) {
                    return;
                }
                auto *panel = popover->property("background").value<QQuickItem *>();
                const QRectF box = panel->mapRectToScene(QRectF(0, 0, panel->width(), panel->height()));
                const QRectF field = search->mapRectToScene(QRectF(0, 0, search->width(), search->height()));
                const QRectF list = rows->mapRectToScene(QRectF(0, 0, rows->width(), rows->height()));
                const QString where = QStringLiteral("%1: the popover at %2 to %3 holds its search field at %4 to %5 and its list at %6 to %7")
                                          .arg(selectName).arg(box.top()).arg(box.bottom()).arg(field.top()).arg(field.bottom())
                                          .arg(list.top()).arg(list.bottom());
                QVERIFY2(field.top() >= box.top() && list.top() >= field.bottom() && list.bottom() <= box.bottom() + 0.5 && list.height() > 0,
                         qPrintable(where));
                // The checked language shows in the list it scrolls.
                const int checked = popover->property("_highlighted").toInt();
                QQuickItem *row = nullptr;
                QMetaObject::invokeMethod(rows, "itemAtIndex", Q_RETURN_ARG(QQuickItem *, row), Q_ARG(int, checked));
                QVERIFY(row && row->property("current").toBool());
                const QRectF rowBox = row->mapRectToScene(QRectF(0, 0, row->width(), row->height()));
                QVERIFY2(rowBox.top() >= list.top() - 0.5 && rowBox.bottom() <= list.bottom() + 0.5,
                         qPrintable(where + QStringLiteral(", the checked row at %1 to %2").arg(rowBox.top()).arg(rowBox.bottom())));
            }
        }
    }

    // Dragging a row of a Service Order by its grip with a real mouse
    // moves it, in Models' Edit order as in setup's Speech to text step.
    void aRowDraggedByItsGripMovesInTheOrder()
    {
        ApplicationController controller(true);
        const QStringList reordered{QStringLiteral("claude"), QStringLiteral("codex")};
        const auto useOrder = [&controller] {
            QuickSettings(&controller).set(QStringLiteral("speechServices"), test::serviceOrder({QStringLiteral("codex"), QStringLiteral("claude")}));
        };
        useOrder();
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        navigation->go(QStringLiteral("models"));
        QQuickItem *edit = nullptr;
        QTRY_VERIFY((edit = findItem(main->contentItem(), QStringLiteral("speechEditOrder"))));
        letSettle();
        // On Windows CI the order's Reveal was still shut and easing after
        // Edit order: say frame by frame whether it eased at all, and to what.
        QQuickItem *modelOrder = findItem(main->contentItem(), QStringLiteral("speechModelOrder"));
        QVERIFY(modelOrder);
        QQuickItem *reveal = modelOrder->parentItem()->parentItem();
        QVERIFY(reveal->property("moving").isValid());
        std::optional<PropertyTrace> trace(std::in_place,
                                           QList<PropertyTrace::Watched>{{QStringLiteral("open"), reveal, "open"},
                                                                         {QStringLiteral("moving"), reveal, "moving"},
                                                                         {QStringLiteral("height"), reveal, "implicitHeight"},
                                                                         {QStringLiteral("width"), reveal, "implicitWidth"},
                                                                         {QStringLiteral("content"), modelOrder->parentItem(), "implicitHeight"},
                                                                         {QStringLiteral("list"), modelOrder, "height"}},
                                           main);
        QMetaObject::invokeMethod(edit, "clicked");
        // The order has opened: a slow machine draws its first frames late.
        if (!QTest::qWaitFor([reveal] { return reveal->height() > 0 && !reveal->property("moving").toBool(); })) {
            qInfo() << "the order never opened";
        }
        letSettle();
        dragFirstRowDown(main, modelOrder);
        QCOMPARE(controller.settings()->dictationSnapshot().speech.services.order, reordered);
        trace.reset();

        useOrder();
        ui.showSetupAssistant(SetupAssistantPage::All);
        QQuickWindow *setup = nullptr;
        QTRY_VERIFY((setup = openWindow("SetupAssistant")));
        QVERIFY(QTest::qWaitForWindowExposed(setup));
        const QJSValue steps = setup->property("steps").value<QJSValue>();
        for (int i = 0; i < steps.property(QStringLiteral("length")).toInt(); ++i) {
            if (steps.property(i).property(QStringLiteral("id")).toString() == QLatin1String("transcription")) {
                setup->setProperty("step", i);
            }
        }
        QQuickItem *order = nullptr;
        QTRY_VERIFY((order = findItem(setup->contentItem(), QStringLiteral("speechServiceOrder"))));
        // The step has arrived: setup's StackView drops every press while a
        // step moves, and a slow machine draws that move late.
        QQuickItem *stack = order;
        while (stack && !stack->inherits("QQuickStackView")) {
            stack = stack->parentItem();
        }
        QVERIFY(stack);
        QTRY_VERIFY(!stack->property("busy").toBool());
        letSettle();
        dragFirstRowDown(setup, order);
        auto *settings = qmlEngine(setup)->singletonInstance<QuickSettings *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Settings"));
        QCOMPARE(test::servicesOf(settings->values().value(QStringLiteral("speechServices"))), reordered);
    }

    // An order of one entry has nowhere to move it, so no arrows.
    void anOrderOfOneShowsNoArrows()
    {
        ApplicationController controller(true);
        QuickSettings(&controller).set(QStringLiteral("speechServices"), test::serviceOrder({QStringLiteral("codex")}));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        navigation->go(QStringLiteral("models"));
        QQuickItem *edit = nullptr;
        QTRY_VERIFY((edit = findItem(main->contentItem(), QStringLiteral("speechEditOrder"))));
        QMetaObject::invokeMethod(edit, "clicked");
        QQuickItem *order = nullptr;
        QTRY_VERIFY((order = findItem(main->contentItem(), QStringLiteral("speechModelOrder"))));
        letSettle();
        QStringList icons;
        QList<QQuickItem *> items{order};
        while (!items.isEmpty()) {
            QQuickItem *item = items.takeLast();
            items += item->childItems();
            if (item->isVisible()) {
                icons += item->property("name").toString();
            }
        }
        QVERIFY(icons.contains(QStringLiteral("grip-vertical")));
        QVERIFY(!icons.contains(QStringLiteral("arrow-up")));
        QVERIFY(!icons.contains(QStringLiteral("arrow-down")));
    }

    // In a build that runs no local speech models, This computer's speech
    // group says so and offers no Set up, which couldn't change it (REAL-13).
    void thisComputerOffersNoSetUpItCantDo()
    {
#ifdef SPEECHER_WITH_LOCAL_SPEECH
        QSKIP("This build runs local speech models.");
#endif
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        navigation->go(QStringLiteral("models"));
        QQuickItem *group = nullptr;
        QTRY_VERIFY((group = findItem(main->contentItem(), QStringLiteral("modelGroup_computer"))));
        QCOMPARE(group->property("role").toString(), QStringLiteral("speech"));
        letSettle();
        QStringList shown;
        QList<QQuickItem *> items{group};
        while (!items.isEmpty()) {
            QQuickItem *item = items.takeLast();
            items += item->childItems();
            if (item->isVisible() && item->property("text").isValid()) {
                shown += item->property("text").toString();
            }
        }
        QVERIFY2(shown.contains(QStringLiteral("This build of Speecher can't run local models.")), qPrintable(shown.join(u'|')));
        QQuickItem *setUp = findItem(group, QStringLiteral("groupSetUp_computer"));
        QVERIFY(setUp);
        QVERIFY(!setUp->isVisible());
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

    // Everything a catalog row on Models shows sits inside the row, its
    // ratings too, on both views: a backup with two rating bars beside a
    // one-line name grows the row to hold them.
    void eachModelRowHoldsWhatItShows()
    {
        ApplicationController controller(true);
        QuickSettings(&controller).set(QStringLiteral("refinementServices"),
                                       test::serviceOrder({QStringLiteral("openai"), QStringLiteral("anthropic")}));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        main->resize(1210, 800);
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        navigation->go(QStringLiteral("models"));
        QQuickItem *page = nullptr;
        QTRY_VERIFY((page = findItem(main->contentItem(), QStringLiteral("modelsPage"))));
        int withBars = 0;
        for (const char *view : {"speech", "refinement"}) {
            page->setProperty("view", QLatin1String(view));
            letSettle();
            QList<QQuickItem *> items{page};
            while (!items.isEmpty()) {
                QQuickItem *row = items.takeLast();
                items += row->childItems();
                if (!row->isVisible() || !row->objectName().startsWith(QLatin1String("modelRow_"))) {
                    continue;
                }
                const std::function<void(QQuickItem *)> check = [&](QQuickItem *item) {
                    for (QQuickItem *child : item->childItems()) {
                        if (!child->isVisible() || child->opacity() == 0 || child->height() == 0) {
                            continue;
                        }
                        if (QByteArray(child->metaObject()->className()).startsWith("RatingBars")) {
                            ++withBars;
                        }
                        const qreal bottom = child->mapToItem(row, QPointF(0, child->height())).y();
                        QVERIFY2(bottom <= row->height() + 0.5, qPrintable(QStringLiteral("%1 in %2 ends at %3, past the row's %4")
                                                                            .arg(QString::fromLatin1(child->metaObject()->className()), row->objectName())
                                                                            .arg(bottom).arg(row->height())));
                        check(child);
                    }
                };
                check(row);
                if (QTest::currentTestFailed()) {
                    return;
                }
            }
        }
        QVERIFY(withBars > 0);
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

    // The first Tab in the Settings dialog goes to the showing page's entry,
    // and Escape from a fold gives focus back to the fold's row.
    void keysInTheSettingsDialogStartFromWhatShows()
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

        navigation->go(QStringLiteral("audio"));
        QQuickItem *row = nullptr;
        QTRY_VERIFY((row = findItem(main->contentItem(), QStringLiteral("fold_microphoneTiming"))));
        letSettle();
        QTest::keyClick(main, Qt::Key_Tab);
        QVERIFY(navEntry(main, QStringLiteral("audio"))->hasActiveFocus());

        row->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(main, Qt::Key_Return);
        QTRY_VERIFY(schemaRow(main, QStringLiteral("preRollMs")));
        letSettle();
        QTest::keyClick(main, Qt::Key_Tab);
        QTest::keyClick(main, Qt::Key_Escape);
        QCOMPARE(navigation->dialogPage(), QStringLiteral("audio"));
        QTRY_VERIFY((row = findItem(main->contentItem(), QStringLiteral("fold_microphoneTiming"))) && row->hasActiveFocus());
    }

    // A toast's buttons go under its words only while the words need the
    // room: a short toast after a long one has them beside its words again.
    void aToastsButtonsWrapOnlyWhileTheWordsNeedTheRoom()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *toaster = qmlEngine(main)->singletonInstance<QObject *>(QStringLiteral("Speecher.Controls"), QStringLiteral("Toaster"));
        QVERIFY(toaster);
        const QVariantMap undo{{QStringLiteral("actionText"), QStringLiteral("Undo")}};
        const auto show = [toaster, &undo](const QString &text) {
            QVERIFY(QMetaObject::invokeMethod(toaster, "show", Q_ARG(QVariant, text), Q_ARG(QVariant, undo)));
        };
        QQuickItem *actions = findItem(main->contentItem(), QStringLiteral("toastActions"));
        QVERIFY(actions);
        QQuickItem *body = actions->parentItem();
        const auto beside = [actions, body] { return qAbs(actions->y() + actions->height() / 2 - body->height() / 2) < 1; };

        show(QStringLiteral("Speecher saved the transcript of the interview next to its audio file, in the same folder, with the same name"));
        QTRY_VERIFY(!beside());
        show(QStringLiteral("Copied"));
        QTRY_VERIFY(beside());
    }

    // A toast's words never draw outside its box, also while the box grows
    // for longer words rolled into it, and as it first rises in.
    void aToastsWordsStayInsideItsBox()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *toaster = qmlEngine(main)->singletonInstance<QObject *>(QStringLiteral("Speecher.Controls"), QStringLiteral("Toaster"));
        QQuickItem *actions = findItem(main->contentItem(), QStringLiteral("toastActions"));
        QVERIFY(toaster && actions);
        QQuickItem *body = actions->parentItem();
        const auto watch = [&] {
            for (int frame = 0; frame < 25; ++frame) {
                const QString wrong = textOutside(body);
                QVERIFY2(wrong.isEmpty(), qPrintable(wrong));
                QTest::qWait(16);
            }
        };

        QVERIFY(QMetaObject::invokeMethod(toaster, "show", Q_ARG(QVariant, QStringLiteral("Copied")), Q_ARG(QVariant, QVariantMap())));
        watch();
        if (QTest::currentTestFailed()) {
            return;
        }
        QVERIFY(QMetaObject::invokeMethod(toaster, "show", Q_ARG(QVariant, QStringLiteral("Speecher saved the transcript next to its audio file")),
                                          Q_ARG(QVariant, QVariantMap())));
        watch();
    }

    // A toast's box is around its words and its button from the first frame
    // they show and eases with them: as it comes in, and as longer and then
    // shorter words roll into it. The box once eased against the words'
    // own easing and stayed an empty pill until they stopped.
    void aToastsBoxGrowsWithItsWords()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *toaster = qmlEngine(main)->singletonInstance<QObject *>(QStringLiteral("Speecher.Controls"), QStringLiteral("Toaster"));
        auto *theme = qmlEngine(main)->singletonInstance<QObject *>(QStringLiteral("Speecher.Theme"), QStringLiteral("Theme"));
        QQuickItem *actions = findItem(main->contentItem(), QStringLiteral("toastActions"));
        QVERIFY(toaster && theme && actions);
        QQuickItem *box = actions->parentItem();
        const int slow = theme->property("slow").toInt();
        const QVariantMap undo{{QStringLiteral("actionText"), QStringLiteral("Undo")}};

        // Shows text and watches the box frame by frame until it holds
        // still: what shows stays inside it, and by half of Theme.slow it
        // has gone at least a third of the way to its new width.
        const auto comeIn = [&](const QString &text, const QString &frames) {
            const qreal from = box->width();
            QList<std::pair<qint64, qreal>> widths;
            QList<int> saveAt{0, 100, 200, 400};
            QElapsedTimer clock;
            QVERIFY(QMetaObject::invokeMethod(toaster, "show", Q_ARG(QVariant, text), Q_ARG(QVariant, undo)));
            clock.start();
            int still = 0;
            while (still < 10 || clock.elapsed() < 2 * slow) {
                const QString wrong = textOutside(box);
                QVERIFY2(wrong.isEmpty(), qPrintable(QStringLiteral("%1 at %2 ms").arg(wrong).arg(clock.elapsed())));
                still = !widths.isEmpty() && widths.last().second == box->width() ? still + 1 : 0;
                widths.append({clock.elapsed(), box->width()});
                if (!captureDir().isEmpty() && !saveAt.isEmpty() && clock.elapsed() >= saveAt.first()) {
                    QVERIFY(QDir().mkpath(captureDir()));
                    QVERIFY(main->grabWindow().save(QDir(captureDir()).filePath(QStringLiteral("%1-%2ms.png").arg(frames).arg(saveAt.takeFirst(), 3, 10, QLatin1Char('0')))));
                }
                QVERIFY2(clock.elapsed() < 10 * slow, "the toast's box never held still");
                QTest::qWait(16);
            }
            const qreal to = box->width();
            for (const auto &[at, width] : widths) {
                if (at >= slow / 2) {
                    QVERIFY2(qAbs(width - from) >= qAbs(to - from) / 3,
                             qPrintable(QStringLiteral("\"%1\": the box was %2 px wide at %3 ms, on its way from %4 to %5")
                                            .arg(text).arg(width).arg(at).arg(from).arg(to)));
                    break;
                }
            }
        };

        comeIn(QStringLiteral("Removed"), QStringLiteral("toast-first"));
        if (QTest::currentTestFailed()) {
            return;
        }
        comeIn(QStringLiteral("Speecher saved the transcript next to its audio file"), QStringLiteral("toast-longer"));
        if (QTest::currentTestFailed()) {
            return;
        }
        comeIn(QStringLiteral("Copied"), QStringLiteral("toast-shorter"));
        if (QTest::currentTestFailed()) {
            return;
        }
        // A toast that comes once the last has gone shows its words at
        // rest. They once rolled in from the last one's words, unseen at
        // first, and started outside the box when those were longer.
        comeIn(QStringLiteral("Speecher saved the transcript next to its audio file"), QStringLiteral("toast-long-again"));
        if (QTest::currentTestFailed()) {
            return;
        }
        QQuickItem *toast = findItem(main->contentItem(), QStringLiteral("toast"));
        QVERIFY(toast && QMetaObject::invokeMethod(toast, "dismiss"));
        QTRY_VERIFY(!box->isVisible());
        QVERIFY(QMetaObject::invokeMethod(toaster, "show", Q_ARG(QVariant, QStringLiteral("Saved")), Q_ARG(QVariant, undo)));
        QElapsedTimer clock;
        clock.start();
        // From the first frame drawn: the row of words lays out with it.
        QSignalSpy drawn(main, &QQuickWindow::frameSwapped);
        QVERIFY(drawn.wait());
        while (clock.elapsed() < 2 * slow) {
            QQuickItem *button = actions->childItems().value(0);
            QVERIFY(button);
            const qreal right = button->mapToItem(box, QPointF(button->width(), 0)).x();
            QVERIFY2(right <= box->width() + 0.5,
                     qPrintable(QStringLiteral("Undo ends at %1 in a box %2 wide, %3 ms in").arg(right).arg(box->width()).arg(clock.elapsed())));
            QTest::qWait(16);
        }
    }

    // While the search palette is open, its field in the title strip is
    // hidden, and a click there is one on the strip, which leaves the
    // palette and its query as they are.
    void aClickOnTheHiddenSearchFieldKeepsTheQuery()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *search = main->findChild<QObject *>(QStringLiteral("searchPalette"));
        QQuickItem *trigger = findItem(main->contentItem(), QStringLiteral("searchTrigger"));
        QVERIFY(search && trigger);
        QMetaObject::invokeMethod(search, "open");
        search->setProperty("query", QStringLiteral("theme"));
        QTest::mouseClick(main, Qt::LeftButton, {}, trigger->mapToScene(QPointF(trigger->width() / 2, trigger->height() / 2)).toPoint());
        letSettle();
        QVERIFY(search->property("shown").toBool());
        QCOMPARE(search->property("query").toString(), QStringLiteral("theme"));
    }

    // History's / and Undo keys wait while the Settings dialog is open over
    // it: focus stays in the dialog and no delete is undone behind it.
    void historysKeysWaitUnderTheSettingsDialog()
    {
        ApplicationController controller(true);
        controller.history()->clear({}, {}, true);
        const auto forget = qScopeGuard([&controller] { controller.history()->clear({}, {}, true); });
        controller.settings()->edit([](AppSettings &draft) {
            draft.history.keeps = HistoryKeep::Text;
            return true;
        });
        controller.history()->add(keptDictation(QStringLiteral("Kept words.")));
        const qint64 deleted = controller.history()->add(keptDictation(QStringLiteral("Deleted words.")));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        main->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        auto *history = qmlEngine(main)->singletonInstance<QuickHistory *>(QStringLiteral("Speecher.Backend"), QStringLiteral("History"));
        QVERIFY(navigation && history);
        navigation->go(QStringLiteral("history"));
        QQuickItem *stack = findItem(main->contentItem(), QStringLiteral("mainStack"));
        QVERIFY(stack);
        QTRY_VERIFY(findItem(main->contentItem(), QStringLiteral("historySearch")));
        QObject *page = stack->property("currentItem").value<QObject *>();
        QVERIFY(QMetaObject::invokeMethod(page, "remove", Q_ARG(QVariant, deleted), Q_ARG(QVariant, QVariant())));
        QCOMPARE(history->kept(), 1);

        navigation->openSettings();
        QTRY_VERIFY(isInside(main->activeFocusItem(), QStringLiteral("settingsDialog")));
        QTest::keyClick(main, Qt::Key_Slash);
        QVERIFY(isInside(main->activeFocusItem(), QStringLiteral("settingsDialog")));
        QTest::keySequence(main, QKeySequence::Undo);
        letSettle();
        QCOMPARE(history->kept(), 1);
    }

    // History's / puts the cursor in its search and goes no further: the
    // search stays empty. So does / once the wheel has taken the search out
    // of view while it kept the focus History opened with, and the search
    // comes back into view; in view, a / in the search is a /.
    void historysSlashFocusesTheSearchWithoutTypingIt()
    {
        ApplicationController controller(true);
        QVERIFY(seedLongLists(controller, QDateTime::currentDateTime()));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        main->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"),
                                                                                QStringLiteral("Navigation"));
        QVERIFY(navigation);
        QQuickItem *view = openListPage(main, navigation, QStringLiteral("history"));
        QVERIFY(view);
        QQuickItem *search = findItem(main->contentItem(), QStringLiteral("historySearch"));
        QVERIFY(search);
        // Escape in the empty search gives focus to the page.
        search->forceActiveFocus();
        QTest::keyClick(main, Qt::Key_Escape);
        QTRY_VERIFY(!search->hasActiveFocus());
        QTest::keyClick(main, '/');
        QTRY_VERIFY(search->hasActiveFocus());
        letSettle();
        QCOMPARE(search->property("text").toString(), QString());

        QVERIFY(wheelBy(main, view, view->height() * 3) > view->height() * 2);
        QVERIFY(search->hasActiveFocus());
        QVERIFY(!insideView(search, view));
        QTest::keyClick(main, '/');
        QVERIFY(waitForRest(main, view));
        QCOMPARE(search->property("text").toString(), QString());
        QVERIFY2(insideView(search, view), "the search stayed out of view");
        QVERIFY(search->hasActiveFocus());
        QTest::keyClick(main, '/');
        QCOMPARE(search->property("text").toString(), QStringLiteral("/"));
    }

    // Search opens over the Settings dialog: a result on a dialog page
    // switches the dialog to it, one on another page closes the dialog.
    void searchOpensOverTheSettingsDialog()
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
        auto *search = main->findChild<QObject *>(QStringLiteral("searchPalette"));
        QVERIFY(navigation && search);
        const auto activate = [search](const QString &query, const QString &id) {
            const auto results = searchResults(search, query);
            const auto hit = std::find_if(results.cbegin(), results.cend(), [&id](const auto &result) { return result.first == id; });
            QVERIFY(hit != results.cend());
            QMetaObject::invokeMethod(search, "activate", Q_ARG(QVariant, int(hit - results.cbegin())));
        };

        navigation->go(QStringLiteral("privacy"));
        QTRY_VERIFY(findItem(main->contentItem(), QStringLiteral("privacyPage")));
        QTest::keyClick(main, Qt::Key_K, Qt::ControlModifier);
        QTRY_VERIFY(search->property("shown").toBool());
        activate(QStringLiteral("pasting"), QStringLiteral("pasting"));
        QCOMPARE(navigation->dialogPage(), QStringLiteral("pasting"));
        QVERIFY(!search->property("shown").toBool());

        QMetaObject::invokeMethod(search, "open");
        activate(QStringLiteral("vocabulary"), QStringLiteral("vocabulary"));
        QCOMPARE(navigation->dialogPage(), QString());
        QCOMPARE(navigation->current(), QStringLiteral("vocabulary"));
    }

    // The dialog builds a page only while it shows it.
    void settingsDialogBuildsOnlyThePageItShows()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        navigation->go(QStringLiteral("general"));
        QTRY_VERIFY(findItem(main->contentItem(), QStringLiteral("generalPage")));
        QVERIFY(!findItem(main->contentItem(), QStringLiteral("aboutPage")));
        navigation->go(QStringLiteral("about"));
        QTRY_VERIFY(findItem(main->contentItem(), QStringLiteral("aboutPage")));
        QTRY_VERIFY(!findItem(main->contentItem(), QStringLiteral("generalPage")));
        navigation->closeDialog();
        QTRY_VERIFY(!findItem(main->contentItem(), QStringLiteral("aboutPage")));
    }

    // A fold's row at the foot of its page shows the fold in the page's
    // place, under the way back, which returns to the page, as Escape does;
    // Escape on the page closes the dialog. A row in a fold lands in it, the
    // gear opens the fold the dialog closed on, and the page's own entry in
    // the list or its search result leaves it.
    void aFoldOpensInThePagesPlace()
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
        QQuickItem *dialog = findItem(main->contentItem(), QStringLiteral("settingsDialog"));
        QQuickItem *title = dialog ? findItem(dialog, QStringLiteral("settingsTitle")) : nullptr;
        QVERIFY(navigation && dialog && title);
        // The title names the fold while it shows, else the page.
        const auto titled = [title] { return title->property("text").toString(); };

        navigation->go(QStringLiteral("audio"));
        QQuickItem *row = nullptr;
        QTRY_VERIFY((row = findItem(dialog, QStringLiteral("fold_microphoneTiming"))));
        QVERIFY(!schemaRow(dialog, QStringLiteral("preRollMs")));
        QMetaObject::invokeMethod(row, "clicked");
        QCOMPARE(titled(), QStringLiteral("Microphone timing"));
        QCOMPARE(navigation->dialogPage(), QStringLiteral("audio"));
        QCOMPARE(navigation->pendingRow(), QString());
        QTRY_VERIFY(schemaRow(dialog, QStringLiteral("preRollMs")));

        QQuickItem *back = findItem(dialog, QStringLiteral("foldBack"));
        QVERIFY(back);
        QCOMPARE(back->property("text").toString(), QStringLiteral("Back to Audio"));
        QMetaObject::invokeMethod(back, "activated");
        QCOMPARE(titled(), QStringLiteral("Audio"));

        navigation->goToRow(QStringLiteral("audio"), QStringLiteral("microphoneTiming"));
        QCOMPARE(titled(), QStringLiteral("Microphone timing"));
        QTest::keyClick(main, Qt::Key_Escape);
        QCOMPARE(titled(), QStringLiteral("Audio"));
        QCOMPARE(navigation->dialogPage(), QStringLiteral("audio"));
        QTest::keyClick(main, Qt::Key_Escape);
        QCOMPARE(navigation->dialogPage(), QString());
        QTRY_VERIFY(!dialog->isVisible());

        // Search lands on a row in a fold from anywhere.
        navigation->go(QStringLiteral("history"));
        navigation->goToRow(QStringLiteral("audio"), QStringLiteral("preRollMs"));
        QCOMPARE(navigation->dialogPage(), QStringLiteral("audio"));
        QCOMPARE(titled(), QStringLiteral("Microphone timing"));
        QQuickItem *landed = nullptr;
        QTRY_VERIFY((landed = schemaRow(dialog, QStringLiteral("preRollMs"))) && landed->isVisible());
        QTRY_COMPARE(navigation->pendingRow(), QString());

        navigation->closeDialog();
        QTRY_VERIFY(!dialog->isVisible());
        navigation->openSettings();
        QCOMPARE(navigation->dialogPage(), QStringLiteral("audio"));
        QCOMPARE(titled(), QStringLiteral("Microphone timing"));
        QMetaObject::invokeMethod(navEntry(main, QStringLiteral("audio")), "activated");
        QCOMPARE(titled(), QStringLiteral("Audio"));
        QCOMPARE(navigation->dialogPage(), QStringLiteral("audio"));

        // So does the page's search result.
        navigation->goToRow(QStringLiteral("audio"), QStringLiteral("microphoneTiming"));
        QCOMPARE(titled(), QStringLiteral("Microphone timing"));
        navigation->go(QStringLiteral("audio"));
        QCOMPARE(titled(), QStringLiteral("Audio"));
    }

    // In a short window, coming back from a fold, by Escape or by its way
    // back, shows the fold's row.
    void comingBackFromAFoldShowsItsRow()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        main->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(main));
        main->resize(1100, 600);
        QTRY_COMPARE(main->height(), 600);
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QQuickItem *dialog = findItem(main->contentItem(), QStringLiteral("settingsDialog"));
        QVERIFY(navigation && dialog);
        // Whether item lies wholly in the view of the dialog's page showing.
        const auto inView = [dialog](QQuickItem *item) {
            QQuickItem *view = nullptr;
            for (QQuickItem *at = item; at && !view; at = at->parentItem()) {
                view = at->objectName() == QLatin1String("pageScroll") ? at : nullptr;
            }
            const QRectF box = item->mapRectToScene(QRectF(0, 0, item->width(), item->height()));
            return view && view->mapRectToScene(QRectF(0, 0, view->width(), view->height())).contains(box);
        };
        const auto foldRow = [dialog] { return findItem(dialog, QStringLiteral("fold_microphoneTiming")); };

        navigation->go(QStringLiteral("audio"));
        QTRY_VERIFY(foldRow());
        letSettle();
        QVERIFY2(!inView(foldRow()), "Audio's fold row should start out of view for this test");
        QMetaObject::invokeMethod(foldRow(), "clicked");
        QTRY_VERIFY(schemaRow(dialog, QStringLiteral("preRollMs")));
        QTest::keyClick(main, Qt::Key_Escape);
        QTRY_VERIFY(foldRow() && foldRow()->hasActiveFocus());
        QTRY_VERIFY2(inView(foldRow()), "Escape from the fold left its row out of view");

        QMetaObject::invokeMethod(foldRow(), "clicked");
        QTRY_VERIFY(schemaRow(dialog, QStringLiteral("preRollMs")));
        QQuickItem *back = findItem(dialog, QStringLiteral("foldBack"));
        QTRY_VERIFY(back->isVisible() && back->height() > 0);
        letSettle();
        QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, back->mapToScene(QPointF(back->width() / 2, back->height() / 2)).toPoint());
        QTRY_VERIFY(foldRow());
        QTRY_VERIFY2(inView(foldRow()), "Back to Audio left the fold's row out of view");
    }

    // Where the desktop gives shortcuts, Shortcuts is one card of them, with
    // what the chosen way of pressing does as its help, and the commands
    // wait in its fold; where it gives none, the commands lead the page and
    // a link to one lands on the page. Captured in both themes for review.
    void shortcutsLeadWithTheCommandsOnlyWithoutShortcuts_data() { themes(); }
    void shortcutsLeadWithTheCommandsOnlyWithoutShortcuts()
    {
        QFETCH(QString, theme);
        for (const bool gives : {true, false}) {
            const auto platform = std::make_shared<RecordingPlatform>();
            platform->shortcuts = gives;
            ApplicationController controller(true, platform);
            QuickSettings(&controller).set(QStringLiteral("themeControl"), theme);
            TrayIcon tray(&controller);
            QuickFrontEnd ui(&controller, &tray);
            ui.showMainWindow();
            QQuickWindow *main = openWindow("Main");
            QVERIFY(main && QTest::qWaitForWindowExposed(main));
            auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
            QQuickItem *dialog = findItem(main->contentItem(), QStringLiteral("settingsDialog"));
            QVERIFY(navigation && dialog);
            const auto shows = [dialog](const QString &rowId) {
                QQuickItem *row = schemaRow(dialog, rowId);
                return row && row->isVisible() && row->height() > 0;
            };

            const auto onPage = [navigation, dialog, gives, &shows] {
                navigation->go(QStringLiteral("shortcuts"));
                QTRY_VERIFY(findItem(dialog, QStringLiteral("fold_shortcutCommands")));
                letSettle();
                QCOMPARE(shows(QStringLiteral("globalShortcut")), gives);
                QCOMPARE(shows(QStringLiteral("startCommand")), !gives);
                QQuickItem *fold = findItem(dialog, QStringLiteral("fold_shortcutCommands"));
                QCOMPARE(fold->isVisible() && fold->height() > 0, gives);
                if (gives) {
                    QQuickItem *behavior = schemaRow(dialog, QStringLiteral("shortcutBehavior"));
                    QVERIFY(behavior->property("help").toString().endsWith(QLatin1Char('.')));
                    QVERIFY(!behavior->property("stacked").toBool());
                    // Segments, not the setup step's cards.
                    QList<QQuickItem *> items{behavior};
                    while (!items.isEmpty()) {
                        QQuickItem *item = items.takeLast();
                        items += item->childItems();
                        QVERIFY(!QLatin1String(item->metaObject()->className()).startsWith(QLatin1String("OptionCards")));
                    }
                }
            };
            const auto onCommand = [main, navigation, dialog, gives, &shows] {
                // Search names the fold only where it is there.
                auto *search = main->findChild<QObject *>(QStringLiteral("searchPalette"));
                QMetaObject::invokeMethod(search, "open");
                QVERIFY(searchResults(search, QStringLiteral("keybinding"))
                            .contains(std::pair{QStringLiteral("startCommand"),
                                                gives ? QStringLiteral("Settings › Shortcuts › Commands for your own keybindings")
                                                      : QStringLiteral("Settings › Shortcuts")}));
                QMetaObject::invokeMethod(search, "close");
                navigation->goToRow(QStringLiteral("shortcuts"), QStringLiteral("startCommand"));
                QCOMPARE(findItem(dialog, QStringLiteral("settingsTitle"))->property("text").toString(),
                         gives ? QStringLiteral("Commands for your own keybindings") : QStringLiteral("Shortcuts"));
                QTRY_VERIFY(shows(QStringLiteral("startCommand")));
                // First on the fold's card; under the reach row on the page's.
                QCOMPARE(schemaRow(dialog, QStringLiteral("startCommand"))->property("first").toBool(), gives);
                QTRY_COMPARE(navigation->pendingRow(), QString());
                QCOMPARE(shows(QStringLiteral("controlCommands")), true);
                QCOMPARE(shows(QStringLiteral("recordCommands")), !gives);
            };
            runSteps({{gives ? QStringLiteral("shortcuts given") : QStringLiteral("no shortcuts"), onPage},
                      {gives ? QStringLiteral("shortcut commands fold") : QStringLiteral("no shortcuts command"), onCommand}},
                     main);
            if (QTest::currentTestFailed()) {
                return;
            }
        }
    }

    // General's code for the phone works only while it shows, so closing
    // the dialog stops it.
    void phoneCodeStopsWhenTheDialogCloses()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        QQmlEngine *engine = qmlEngine(main);
        auto *navigation = engine->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        auto *phone = engine->singletonInstance<QObject *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Phone"));
        QVERIFY(navigation && phone);
        navigation->go(QStringLiteral("general"));
        QQuickItem *page = nullptr;
        QTRY_VERIFY((page = findItem(main->contentItem(), QStringLiteral("generalPage"))));
        QVERIFY(QMetaObject::invokeMethod(page, "showPhoneCode", Q_ARG(QVariant, true)));
        QVERIFY(!phone->property("state").toString().isEmpty());
        navigation->closeDialog();
        QTRY_COMPARE(phone->property("state").toString(), QString());
    }

    // Pasting lists every App that pastes differently and Privacy & data
    // every App that keeps less, each one row, with no cap; with none, one
    // line says so.
    void appsGroupsListEveryAppOrSayNone_data()
    {
        QTest::addColumn<int>("count");
        QTest::newRow("none") << 0;
        QTest::newRow("one") << 1;
        QTest::newRow("three") << 3;
    }
    void appsGroupsListEveryAppOrSayNone()
    {
        QFETCH(int, count);
        ApplicationController controller(true);
        controller.settings()->edit([count](AppSettings &draft) {
            draft.apps.apps.clear();
            for (int i = 0; i < count; ++i) {
                AppEntry app = test::idApp(QStringLiteral("org.example.App%1").arg(i), std::nullopt,
                                           {DeliverySteps{.insert = false, .press = false, .keep = true}, std::nullopt});
                app.history = HistoryKeep::Nothing;
                draft.apps.apps.append(app);
            }
            return true;
        });
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        // The rows whose objectName starts with prefix, and whether the
        // group's line for none is open.
        const auto listed = [main](const QString &prefix) {
            int rows = 0;
            QList<QQuickItem *> items{main->contentItem()};
            while (!items.isEmpty()) {
                QQuickItem *item = items.takeLast();
                items += item->childItems();
                rows += item->objectName().startsWith(prefix) ? 1 : 0;
            }
            return rows;
        };
        const auto saysNone = [main](const QString &group) {
            QQuickItem *item = findItem(main->contentItem(), group);
            QQuickItem *none = item ? findItem(item, QStringLiteral("appsNone")) : nullptr;
            return none && none->property("open").toBool();
        };

        navigation->go(QStringLiteral("privacy"));
        QTRY_VERIFY(findItem(main->contentItem(), QStringLiteral("historyExcludedApps")));
        QTRY_COMPARE(listed(QStringLiteral("leftOut_")), count);
        QCOMPARE(saysNone(QStringLiteral("historyExcludedApps")), count == 0);

        navigation->go(QStringLiteral("pasting"));
        QTRY_VERIFY(findItem(main->contentItem(), QStringLiteral("appsPasteDifferently")));
        QTRY_COMPARE(listed(QStringLiteral("differently_appentry:")), count);
        QCOMPARE(saysNone(QStringLiteral("appsPasteDifferently")), listed(QStringLiteral("differently_")) == 0);
    }

    // The sidebar's foot names the speech model dictation uses and says its
    // state, opening the page that fixes it; the Settings entry carries a
    // mark while something set there stops dictation, such as no dictation
    // shortcut where the desktop gives shortcuts.
    void sidebarFootSaysWhatStopsDictation()
    {
        const auto platform = std::make_shared<RecordingPlatform>();
        platform->shortcuts = true;
        ApplicationController controller(true, platform);
        QuickSettings settings(&controller);
        settings.set(QStringLiteral("speechServices"), test::serviceOrder({QStringLiteral("endpoint")}));
        settings.set(QStringLiteral("globalShortcut"), QStringList{QStringLiteral("Ctrl"), QStringLiteral("Alt"), QStringLiteral("F9")});
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        QQuickItem *card = findItem(main->contentItem(), QStringLiteral("dictationStatus"));
        QQuickItem *model = findItem(main->contentItem(), QStringLiteral("dictationModel"));
        QQuickItem *line = findItem(main->contentItem(), QStringLiteral("dictationStatusLine"));
        QQuickItem *mark = findItem(findItem(main->contentItem(), QStringLiteral("settingsEntry")), QStringLiteral("warningMark"));
        QVERIFY(card && model && line && mark);

        QCOMPARE(model->property("text").toString(), QStringLiteral("Your server"));
        QTRY_COMPARE(line->property("text").toString(), QStringLiteral("No server URL is set"));
        letSettle();
        QCOMPARE(mark->opacity(), 0.0);
        // No server URL is set: the foot opens Your server's panel on Models.
        card->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(main, Qt::Key_Return);
        QCOMPARE(navigation->current(), QStringLiteral("models"));
        QQuickItem *panel = nullptr;
        QTRY_VERIFY((panel = findItem(main->contentItem(), QStringLiteral("servicePanel"))) && panel->property("shown").toBool());
        QTRY_VERIFY(schemaRow(panel, QStringLiteral("speechEndpointUrl")));

        settings.set(QStringLiteral("globalShortcut"), QStringList());
        QTRY_VERIFY(mark->opacity() > 0);
    }

    // Home's Your setup card writes each setting it copies, through the
    // control that setting's own page uses: the shortcut and what pressing
    // it does (shown only where the desktop gives global shortcuts), the
    // microphone, the Spoken Language, and Clean up my words as Off or a
    // level, which turns cleanup on and sets the default Cleanup Level.
    void homeSetupWritesItsSettings_data()
    {
        QTest::addColumn<bool>("shortcuts");
        QTest::newRow("shortcuts") << true;
        QTest::newRow("no shortcuts") << false;
    }
    void homeSetupWritesItsSettings()
    {
        QFETCH(bool, shortcuts);
        const auto platform = std::make_shared<RecordingPlatform>();
        platform->shortcuts = shortcuts;
        ApplicationController controller(true, platform);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        QQmlEngine *engine = qmlEngine(main);
        auto *settings = engine->singletonInstance<QuickSettings *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Settings"));
        auto *system = engine->singletonInstance<QObject *>(QStringLiteral("Speecher.Backend"), QStringLiteral("System"));
        QVERIFY(settings && system);
        QQuickItem *card = nullptr;
        QTRY_VERIFY((card = findItem(main->contentItem(), QStringLiteral("homeSetup"))));
        const auto item = [card](const char *name) { return findItem(card, QLatin1String(name)); };
        const auto value = [settings](const char *id) { return settings->values().value(QLatin1String(id)); };
        QQuickItem *recorder = item("homeShortcutRecorder");
        QQuickItem *behavior = item("homeShortcutBehavior");
        QQuickItem *device = item("homeAudioDevice");
        QQuickItem *language = item("homeSpokenLanguage");
        QQuickItem *cleanup = item("homeCleanup");
        QVERIFY(recorder && behavior && device && language && cleanup);

        QCOMPARE(system->property("hasGlobalShortcuts").toBool(), shortcuts);
        letSettle();
        QCOMPARE(recorder->isVisible(), shortcuts);
        QCOMPARE(behavior->isVisible(), shortcuts);
        if (!captureDir().isEmpty()) {
            capture(main, 0, shortcuts ? QStringLiteral("home-with-shortcuts") : QStringLiteral("home-without-shortcuts"));
        }
        if (shortcuts) {
            const QStringList keys{QStringLiteral("Ctrl"), QStringLiteral("Alt"), QStringLiteral("F9")};
            QVERIFY(QMetaObject::invokeMethod(recorder, "recorded", Q_ARG(QVariant, keys)));
            QTRY_COMPARE(controller.globalShortcut(), ShortcutBinding::fromString(keys.join(QLatin1Char('+'))));
            // The row shows the keys as this platform writes them, which on
            // macOS is one run of symbols with no + between the keys.
            QCOMPARE(value("globalShortcut").toStringList(), shortcutKeys(controller.globalShortcutDisplay()));
        }
        for (const QString id : {QStringLiteral("push_to_talk"), QStringLiteral("toggle")}) {
            QVERIFY(QMetaObject::invokeMethod(behavior, "activated", Q_ARG(QString, id)));
            QCOMPARE(value("shortcutBehavior").toString(), id);
        }

        settings->set(QStringLiteral("audioDevice"), QStringLiteral("a-microphone-that-has-gone"));
        QVERIFY(QMetaObject::invokeMethod(device, "chosen", Q_ARG(QString, QString())));
        QCOMPARE(value("audioDevice").toString(), QString());
        QVERIFY(QMetaObject::invokeMethod(language, "chosen", Q_ARG(QString, QStringLiteral("de"))));
        QCOMPARE(value("spokenLanguage").toString(), QStringLiteral("de"));
        QCOMPARE(language->property("currentId").toString(), QStringLiteral("de"));

        QVERIFY(QMetaObject::invokeMethod(cleanup, "activated", Q_ARG(QString, QStringLiteral("off"))));
        QCOMPARE(value("refinementEnabled").toBool(), false);
        QCOMPARE(cleanup->property("currentId").toString(), QStringLiteral("off"));
        for (const QString level : {QStringLiteral("light_cleanup"), QStringLiteral("balanced"), QStringLiteral("strong_polish")}) {
            QVERIFY(QMetaObject::invokeMethod(cleanup, "activated", Q_ARG(QString, QStringLiteral("off"))));
            QVERIFY(QMetaObject::invokeMethod(cleanup, "activated", Q_ARG(QString, level)));
            QCOMPARE(value("refinementEnabled").toBool(), true);
            QCOMPARE(value("cleanupLevel").toString(), level);
            QCOMPARE(cleanup->property("currentId").toString(), level);
        }
    }

    // Your setup's Speech model row names the model dictation uses with its
    // state, in the warning tone while no speech service can run, and opens
    // Models on the panel of the service that can't run.
    void homeSpeechModelWarnsAndOpensModels()
    {
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        // A server with no address can't run.
        settings.set(QStringLiteral("speechServices"), test::serviceOrder({QStringLiteral("endpoint")}));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        QQmlEngine *engine = qmlEngine(main);
        auto *navigation = engine->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        auto *status = engine->singletonInstance<QObject *>(QStringLiteral("Speecher.App"), QStringLiteral("DictationStatus"));
        QVERIFY(navigation && status);
        QQuickItem *row = nullptr;
        QTRY_VERIFY((row = findItem(main->contentItem(), QStringLiteral("homeSpeechModel"))));
        QQuickItem *state = findItem(row, QStringLiteral("homeSpeechModelState"));
        QVERIFY(state);

        QCOMPARE(status->property("speechState").toString(), QStringLiteral("attention"));
        QTRY_COMPARE(state->property("text").toString(), status->property("speechStatus").toString());
        QCOMPARE(state->property("tone").toString(), QStringLiteral("warning"));
        QMetaObject::invokeMethod(row, "clicked");
        QTRY_COMPARE(navigation->current(), QStringLiteral("models"));
        QQuickItem *panel = nullptr;
        QTRY_VERIFY((panel = findItem(main->contentItem(), QStringLiteral("servicePanel"))) && panel->property("shown").toBool());
        QCOMPARE(panel->property("title").toString(), QStringLiteral("Your server"));
    }

    // Set shortcut, in Home's session section, stays on Home and focuses
    // Your setup's recorder rather than opening Shortcuts.
    void homeSetShortcutFocusesTheRecorder()
    {
        const auto platform = std::make_shared<RecordingPlatform>();
        platform->shortcuts = true;
        ApplicationController controller(true, platform);
        QuickSettings settings(&controller);
        settings.set(QStringLiteral("globalShortcut"), QStringList());
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        main->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(main));
        QQmlEngine *engine = qmlEngine(main);
        auto *navigation = engine->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        QQuickItem *button = nullptr;
        QTRY_VERIFY((button = findItem(main->contentItem(), QStringLiteral("homeSetShortcut"))));
        QQuickItem *recorder = findItem(main->contentItem(), QStringLiteral("homeShortcutRecorder"));
        QVERIFY(recorder);
        QVERIFY(!recorder->hasActiveFocus());
        QMetaObject::invokeMethod(button, "clicked");
        QTRY_VERIFY(recorder->hasActiveFocus());
        QCOMPARE(navigation->current(), QStringLiteral("home"));
        QCOMPARE(navigation->dialogPage(), QString());
    }

    // A SidePanel, here ChatGPT's on Models, opens over its page with focus
    // on its first control, keeps Tab inside, and closes on Escape and on a
    // press beside it, giving focus back to what opened it. Changing what it
    // shows leaves it open.
    void sidePanelTrapsFocusAndCloses()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        // Wider than the panel, so there is page beside it.
        main->resize(1240, 820);
        main->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(main));
        qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"))
            ->go(QStringLiteral("models"));
        QQuickItem *opener = nullptr;
        QTRY_VERIFY((opener = findItem(main->contentItem(), QStringLiteral("groupHeading_chatgpt"))));
        QQuickItem *panel = findItem(main->contentItem(), QStringLiteral("servicePanel"));
        QQuickItem *page = findItem(main->contentItem(), QStringLiteral("mainStack"));
        QVERIFY(panel && page);
        const auto inPanel = [main] { return isInside(main->activeFocusItem(), QStringLiteral("servicePanel")); };

        opener->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(main, Qt::Key_Return);
        QVERIFY(panel->property("shown").toBool());
        QTRY_VERIFY(isInside(main->activeFocusItem(), QStringLiteral("sidePanelScroll")));
        for (int i = 0; i < 12; ++i) {
            QTest::keyClick(main, Qt::Key_Tab);
            QVERIFY2(inPanel(), qPrintable(QStringLiteral("Tab %1 left the panel").arg(i + 1)));
        }
        QTest::keyClick(main, Qt::Key_Tab, Qt::ShiftModifier);
        QVERIFY(inPanel());
        panel->setProperty("title", QStringLiteral("Another service"));
        QVERIFY(panel->property("shown").toBool());
        QTest::keyClick(main, Qt::Key_Escape);
        QVERIFY(!panel->property("shown").toBool());
        QTRY_VERIFY(opener->hasActiveFocus());

        QTest::keyClick(main, Qt::Key_Return);
        QVERIFY(panel->property("shown").toBool());
        letSettle();
        QTest::mouseClick(main, Qt::LeftButton, {}, page->mapToScene(QPointF(20, page->height() / 2)).toPoint());
        QVERIFY(!panel->property("shown").toBool());
        QTRY_VERIFY(opener->hasActiveFocus());
    }

    void astraSpeedDependsOnTheJobAndSignIn()
    {
        const QString astra = QStringLiteral("gpt-6.3-astra");
        const QString plan = QStringLiteral("chatgpt-astra");
        const QString speech = QStringLiteral("openai-api");
        const QString cleanup = QStringLiteral("openai");
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        settings.set(QStringLiteral("speechServices"),
                     QVariantList{QVariantMap{{QStringLiteral("service"), plan}},
                                  QVariantMap{{QStringLiteral("service"), speech}, {QStringLiteral("model"), astra}}});
        settings.set(QStringLiteral("refinementServices"),
                     QVariantList{QVariantMap{{QStringLiteral("service"), cleanup}, {QStringLiteral("model"), astra},
                                              {QStringLiteral("effort"), QStringLiteral("none")}, {QStringLiteral("speed"), QStringLiteral("fast")}}});
        settings.set(QStringLiteral("openAiAuthMode"), QStringLiteral("env"));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        const auto options = [](QQuickItem *select) {
            QStringList ids;
            for (const QVariant &option : select->property("options").value<QJSValue>().toVariant().toList()) {
                ids << option.toMap().value(QStringLiteral("id")).toString();
            }
            return ids;
        };
        const QStringList speeds{QStringLiteral("standard"), QStringLiteral("fast")};

        QQuickItem *panel = openServicePanel(main, navigation, QStringLiteral("chatgpt"));
        QVERIFY(panel);
        QCOMPARE(panel->property("title").toString(), QStringLiteral("ChatGPT"));
        QVERIFY(!findItem(main->contentItem(), QStringLiteral("groupHeading_chatgpt-astra")));
        QQuickItem *row = nullptr;
        QTRY_VERIFY((row = findItem(main->contentItem(), QStringLiteral("modelRow_model:speech/chatgpt-astra"))));
        const QJSValue entry = row->property("entry").value<QJSValue>();
        QCOMPARE(entry.property(QStringLiteral("name")).toString(), QStringLiteral("GPT-6.3 Astra"));
        QCOMPARE(entry.property(QStringLiteral("model")).toString(), QString());
        const QString note = entry.property(QStringLiteral("note")).toString();
        QVERIFY(note.contains(QStringLiteral("One sign-in for speech and text cleanup")));
        QVERIFY(note.contains(QStringLiteral("one request")));
        QVERIFY(note.contains(QStringLiteral("another cleanup model")));
        QVERIFY(!note.contains(QStringLiteral("2×")));
        QVERIFY(note.contains(QStringLiteral("after you stop")));
        QCOMPARE(row->property("groupLabel").toString(), QStringLiteral("ChatGPT"));
        QQuickItem *api = nullptr;
        QTRY_VERIFY((api = findItem(main->contentItem(), QStringLiteral("modelRow_model:speech/openai-api/") + astra)));
        QVERIFY(api->property("entry").value<QJSValue>().property(QStringLiteral("note")).toString().contains(QStringLiteral("2×")));
        QTRY_VERIFY(findItem(panel, QStringLiteral("chatGptContinue")));
        QVERIFY(!findItem(panel, QStringLiteral("astraContinue")));
        QVERIFY(schemaRow(panel, QStringLiteral("codexFinalRetranscribe")));
        QVERIFY(findItem(panel, QStringLiteral("serviceEffort_openai")));
        QCOMPARE(settings.values().value(QStringLiteral("openAiAuthMode")).toString(), QStringLiteral("env"));
        QVERIFY(!findItem(panel, QStringLiteral("cloudKeyField")));
        QQuickItem *speed = nullptr;
        QTRY_VERIFY((speed = findItem(panel, QStringLiteral("serviceSpeed_chatgpt-astra"))) && speed->isVisible());
        QQuickItem *speechChoices = findItem(panel, QStringLiteral("jobChoices_speech"));
        QVERIFY(speechChoices);
        QQuickItem *model = findItem(speechChoices, QStringLiteral("serviceModel"));
        QVERIFY(!model || !model->isVisible());
        QCOMPARE(options(speed), speeds);
        QCOMPARE(speed->property("currentId").toString(), QStringLiteral("standard"));
        QVERIFY(QMetaObject::invokeMethod(speed, "chosen", Q_ARG(QString, QStringLiteral("fast"))));
        QTRY_COMPARE(controller.settings()->snapshot().speech.services.choice(plan).speed, QStringLiteral("fast"));
        QVERIFY(controller.settings()->snapshot().speech.services.choice(plan).model.isEmpty());

        panel = openServicePanel(main, navigation, speech);
        QVERIFY(panel);
        QTRY_VERIFY((speed = findItem(panel, QStringLiteral("serviceSpeed_openai-api"))) && speed->isVisible());
        QCOMPARE(options(speed), speeds);
        QCOMPARE(speed->property("currentId").toString(), QStringLiteral("standard"));
        QVERIFY(QMetaObject::invokeMethod(speed, "chosen", Q_ARG(QString, QStringLiteral("fast"))));
        QTRY_COMPARE(controller.settings()->snapshot().speech.services.choice(speech).speed, QStringLiteral("fast"));

        panel = openServicePanel(main, navigation, QStringLiteral("chatgpt"));
        QVERIFY(panel);
        // A public API key runs only Standard, so no speed is offered.
        QTRY_VERIFY((speed = findItem(panel, QStringLiteral("serviceSpeed_openai"))) && !speed->isVisible());
        QQuickItem *effort = findItem(panel, QStringLiteral("serviceEffort_openai"));
        QVERIFY(effort);
        QCOMPARE(effort->property("currentId").toString(), QStringLiteral("low"));
        QVERIFY(!options(effort).contains(QStringLiteral("none")));
        // What is shown is never saved over the stored choice.
        const auto stored = controller.settings()->snapshot().refinement.services.choice(cleanup);
        QCOMPARE(stored.speed, QStringLiteral("fast"));
        QCOMPARE(stored.effort, QStringLiteral("none"));

        // A separate cleanup request restores the plan's speed.
        settings.set(QStringLiteral("speechServices"), test::serviceOrder({QStringLiteral("codex")}));
        settings.set(QStringLiteral("openAiAuthMode"), QStringLiteral("chatgpt"));
        QTRY_VERIFY(speed->isVisible());
        QCOMPARE(options(speed), speeds);
        QCOMPARE(speed->property("currentId").toString(), QStringLiteral("fast"));
        QQuickItem *signIn = findItem(panel, QStringLiteral("chatGptContinue"));
        QVERIFY(signIn);
        QTRY_VERIFY(signIn->isVisible());
        QCOMPARE(signIn->property("text").toString(), QStringLiteral("Continue with ChatGPT"));
    }

    void setupAddsChatGptWithTheSharedSignIn()
    {
        const QString plan = QStringLiteral("chatgpt-astra");
        ApplicationController controller(true);
        QuickSettings(&controller).set(QStringLiteral("speechServices"), test::serviceOrder({QStringLiteral("codex")}));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showSetupAssistant(SetupAssistantPage::All);
        QQuickWindow *setup = openWindow("SetupAssistant");
        QVERIFY(setup && QTest::qWaitForWindowExposed(setup));
        QObject *choices = setup->findChild<QObject *>(QStringLiteral("setupChoices"));
        QVERIFY(choices);
        QVERIFY(QMetaObject::invokeMethod(choices, "goTo", Q_ARG(QString, QStringLiteral("transcription"))));
        QQuickItem *add = nullptr;
        QTRY_VERIFY((add = findItem(setup->contentItem(), QStringLiteral("speechServiceOrderAdd"))) && add->isVisible());
        const QVariantList offered = add->property("options").value<QJSValue>().toVariant().toList();
        QVERIFY(std::any_of(offered.cbegin(), offered.cend(), [&plan](const QVariant &entry) {
            const QVariantMap option = entry.toMap();
            return option.value(QStringLiteral("id")).toString() == plan
                && option.value(QStringLiteral("label")).toString() == QStringLiteral("ChatGPT")
                && option.value(QStringLiteral("help")).toString().contains(QStringLiteral("GPT-6.3 Astra"));
        }));
        QVERIFY(QMetaObject::invokeMethod(add, "chosen", Q_ARG(QString, plan)));
        QQuickItem *order = findItem(setup->contentItem(), QStringLiteral("speechServiceOrder"));
        QVERIFY(order);
        auto *settings = qmlEngine(setup)->singletonInstance<QuickSettings *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Settings"));
        QVERIFY(settings);
        QTRY_COMPARE(test::servicesOf(settings->values().value(QStringLiteral("speechServices"))), (QStringList{QStringLiteral("codex"), plan}));
        QObject *sheet = order->parentItem()->findChild<QObject *>(QStringLiteral("fixSheet"));
        QVERIFY(sheet);
        QTRY_VERIFY(sheet->property("opened").toBool());
        QCOMPARE(sheet->property("serviceId").toString(), plan);
        auto *content = sheet->property("contentItem").value<QQuickItem *>();
        QVERIFY(content);
        QCOMPARE(sheet->property("card").toString(), QStringLiteral("chatgpt"));
        QQuickItem *signIn = findItem(content, QStringLiteral("chatGptContinue"));
        QVERIFY(signIn && signIn->isVisible());
        QTRY_COMPARE(signIn->property("text").toString(), QStringLiteral("Continue with ChatGPT"));
        QVERIFY(!findItem(content, QStringLiteral("astraContinue")));
        QVERIFY(!findItem(content, QStringLiteral("cloudKeyField")));
        QVERIFY(QMetaObject::invokeMethod(order, "edited", Q_ARG(QVariant, QStringList({plan, QStringLiteral("codex")}))));
        const auto first = settings->values().value(QStringLiteral("refinementServices")).toList().first().toMap();
        QCOMPARE(first.value(QStringLiteral("service")).toString(), QStringLiteral("openai"));
        QCOMPARE(first.value(QStringLiteral("model")).toString(), QStringLiteral("gpt-6.3-astra"));
    }

    void chatGptAstraAppliesWritingInOnePass()
    {
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        settings.set(QStringLiteral("speechServices"), test::serviceOrder({QStringLiteral("chatgpt-astra")}));
        settings.set(QStringLiteral("refinementServices"),
                     QVariantList{QVariantMap{{QStringLiteral("service"), QStringLiteral("openai")},
                                              {QStringLiteral("model"), QStringLiteral("gpt-6.3-astra")}}});
        settings.set(QStringLiteral("refinementEnabled"), true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        navigation->goToRow(QStringLiteral("writing"), QStringLiteral("profile:work"));
        QQuickItem *editor = nullptr;
        QTRY_VERIFY((editor = findItem(main->contentItem(), QStringLiteral("profileEditor"))));
        const auto onePass = [editor] { return editor->property("pipeline").toString().contains(QStringLiteral("one request")); };
        QTRY_VERIFY(onePass());
        const auto choose = [editor](const QString &service, const QString &model) {
            const QVariantMap patch{{QStringLiteral("refinement"), service}, {QStringLiteral("refinementModel"), model}};
            QVERIFY(QMetaObject::invokeMethod(editor, "edited", Q_ARG(QVariant, patch)));
        };
        choose(QStringLiteral("endpoint"), QStringLiteral("qwen3:8b"));
        QTRY_VERIFY(editor->property("pipeline").toString().contains(QStringLiteral("cleaned up by qwen3:8b")));
        QVERIFY(!onePass());
        choose(QStringLiteral("openai"), QStringLiteral("gpt-6-luna"));
        QTRY_VERIFY(editor->property("pipeline").toString().contains(QStringLiteral("cleaned up by GPT-6 Luna")));
        choose(QString(), QString());
        QTRY_VERIFY(onePass());
        settings.set(QStringLiteral("refinementEnabled"), false);
        QTRY_VERIFY(!onePass());
        settings.set(QStringLiteral("speechServices"), test::serviceOrder({QStringLiteral("codex")}));
        settings.set(QStringLiteral("refinementEnabled"), true);
        QTRY_VERIFY(!editor->property("astra").toBool());
        QVERIFY(!onePass());

        const QString astra = QStringLiteral("chatgpt-astra");
        settings.set(QStringLiteral("speechServices"), test::serviceOrder({astra}));
        settings.set(QStringLiteral("refinementServices"), test::serviceOrder({QStringLiteral("local")}));
        controller.providerAvailability()->noteSignIn(astra, true);
        choose(QStringLiteral("openai"), QString());
        QTRY_COMPARE(editor->property("pipeline").toString(), QStringLiteral("GPT-6.3 Astra transcribes and cleans up in one request."));
    }

    void astraSpeechCleansWhileTheCleanupAccountIsSignedOut()
    {
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        setAstraSpeechAndCleanup(main, settings);
        settings.set(QStringLiteral("openAiAuthMode"), QStringLiteral("chatgpt"));
        const QString openai = QStringLiteral("openai");
        const QString anthropic = QStringLiteral("anthropic");
        QVERIFY(controller.settings()->edit([&](AppSettings &draft) {
            draft.refinement.services.order = {openai, anthropic};
            return true;
        }));
        controller.providerAvailability()->noteSignIn(openai, false);
        controller.providerAvailability()->noteSignIn(anthropic, true);
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        navigation->goToRow(QStringLiteral("models"), QStringLiteral("refinementServices"));
        QQuickItem *order = nullptr;
        QTRY_VERIFY((order = findItem(main->contentItem(), QStringLiteral("refinementOrderRow"))));
        QTRY_VERIFY(order->property("help").toString().contains(QStringLiteral("one request")));
        QQuickItem *fix = findItem(order, QStringLiteral("refinementOrderFix"));
        QVERIFY(fix);
        QTRY_VERIFY(!fix->isVisible());
        QQuickItem *astra = findItem(main->contentItem(), QStringLiteral("modelRow_model:refinement/openai/gpt-6.3-astra"));
        QVERIFY(astra);
        QTRY_COMPARE(astra->property("action").toString(), QStringLiteral("inUse"));
    }

    void cleanupRowsShowTheirOwnChoices()
    {
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        setAstraSpeechAndCleanup(main, settings);
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        navigation->goToRow(QStringLiteral("models"), QStringLiteral("refinementServices"));
        QQuickItem *view = nullptr;
        QTRY_VERIFY((view = findItem(main->contentItem(), QStringLiteral("refinementView"))));
        letSettle();
        controller.providerAvailability()->noteSignIn(QStringLiteral("openai"), true);
        const auto row = [view](const QString &key) { return findItem(view, QStringLiteral("modelRow_model:refinement/") + key); };
        QQuickItem *order = findItem(view, QStringLiteral("refinementOrderRow"));
        QQuickItem *astra = row(QStringLiteral("openai/gpt-6.3-astra"));
        QQuickItem *luna = row(QStringLiteral("openai/gpt-6-luna"));
        QQuickItem *local = row(QStringLiteral("local/qwen3:8b"));
        QQuickItem *server = row(QStringLiteral("endpoint"));
        QVERIFY(order && astra && luna && local && server);
        QTRY_COMPARE(astra->property("action").toString(), QStringLiteral("inUse"));
        const auto summary = [order] { return order->property("help").toString(); };
        QVERIFY2(summary().contains(QStringLiteral("one request")), qPrintable(summary()));
        QVERIFY(summary().contains(QStringLiteral("qwen3:8b")));
        QQuickItem *thinking = findItem(astra, QStringLiteral("serviceEffort_openai"));
        QQuickItem *speed = findItem(astra, QStringLiteral("serviceSpeed_openai"));
        QVERIFY(thinking && thinking->isVisible());
        QVERIFY(speed && speed->isVisible());
        QCOMPARE(speed->property("currentId").toString(), QStringLiteral("fast"));
        QVERIFY(QMetaObject::invokeMethod(thinking, "chosen", Q_ARG(QString, QStringLiteral("high"))));
        QCOMPARE(controller.settings()->snapshot().refinement.services.choice(QStringLiteral("openai")).effort, QStringLiteral("high"));

        QQuickItem *runner = findItem(local, QStringLiteral("serviceEffort_local"));
        QVERIFY(runner && runner->isVisible());
        QCOMPARE(runner->property("currentId").toString(), QStringLiteral("none"));
        QStringList efforts;
        for (const auto &option : runner->property("options").value<QJSValue>().toVariant().toList()) {
            efforts.append(option.toMap().value(QStringLiteral("id")).toString());
        }
        QCOMPARE(efforts, (QStringList{QStringLiteral("none"), QStringLiteral("low"), QStringLiteral("medium"), QStringLiteral("high")}));
        QVERIFY(QMetaObject::invokeMethod(runner, "chosen", Q_ARG(QString, QStringLiteral("medium"))));
        QCOMPARE(controller.settings()->snapshot().refinement.services.choice(QStringLiteral("local")).effort, QStringLiteral("medium"));
        QQuickItem *endpoint = findItem(server, QStringLiteral("serviceEffort_endpoint"));
        QVERIFY(endpoint && endpoint->isVisible());
        settings.set(QStringLiteral("refinementEndpointFormat"), QStringLiteral("anthropic"));
        QTRY_VERIFY(!endpoint->isVisible());

        QVERIFY(QMetaObject::invokeMethod(findItem(luna, QStringLiteral("modelAction")), "clicked"));
        QTRY_COMPARE(luna->property("action").toString(), QStringLiteral("inUse"));
        QVERIFY(!summary().contains(QStringLiteral("one request")));
        QVERIFY(summary().contains(QStringLiteral("GPT-6 Luna")));
        QTRY_VERIFY(!thinking->isVisible());
        speed = findItem(luna, QStringLiteral("serviceSpeed_openai"));
        QVERIFY(speed && speed->isVisible());
    }

    void chatGptSpeechAndCleanupShareOneSignIn()
    {
        ApplicationController controller(true);
        QuickSettings(&controller).set(QStringLiteral("openAiAuthMode"), QStringLiteral("chatgpt"));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        QObject *sheet = main->findChild<QObject *>(QStringLiteral("fixSheet"));
        QVERIFY(sheet);
        for (const auto &[job, service] : {std::pair{QStringLiteral("speech"), QStringLiteral("chatgpt-astra")},
                                           std::pair{QStringLiteral("refinement"), QStringLiteral("openai")}}) {
            QVERIFY(QMetaObject::invokeMethod(sheet, "openFor", Q_ARG(QVariant, job), Q_ARG(QVariant, service)));
            QTRY_VERIFY(sheet->property("opened").toBool());
            QCOMPARE(sheet->property("card").toString(), QStringLiteral("chatgpt"));
            auto *content = sheet->property("contentItem").value<QQuickItem *>();
            QVERIFY(content);
            QQuickItem *signIn = findItem(content, QStringLiteral("chatGptContinue"));
            QVERIFY(signIn && signIn->isVisible());
            QCOMPARE(signIn->property("text").toString(), QStringLiteral("Continue with ChatGPT"));
            QVERIFY(!findItem(content, QStringLiteral("astraContinue")));
            QVERIFY(!findItem(content, QStringLiteral("codexStatus")));
            QVERIFY(QMetaObject::invokeMethod(sheet, "close"));
            QTRY_VERIFY(!sheet->property("visible").toBool());
        }

        auto *search = main->findChild<QObject *>(QStringLiteral("searchPalette"));
        QVERIFY(search && QMetaObject::invokeMethod(search, "open"));
        const auto results = searchResults(search, QStringLiteral("chatgpt"));
        QVERIFY(results.contains(std::pair{QStringLiteral("service:chatgpt"), QStringLiteral("Models")}));
        QVERIFY(!results.contains(std::pair{QStringLiteral("service:chatgpt-astra"), QStringLiteral("Models")}));
        QVERIFY(!results.contains(std::pair{QStringLiteral("service:codex"), QStringLiteral("Models")}));
        QVERIFY(searchResults(search, QStringLiteral("astra"))
                    .contains(std::pair{QStringLiteral("model:speech/chatgpt-astra"), QStringLiteral("Models, ChatGPT")}));
    }

    // GPT Live Transcribe is one of ChatGPT's speech models, with its second
    // pass in ChatGPT's panel.
    void liveTranscribeIsAChatGptModel()
    {
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        settings.set(QStringLiteral("speechServices"), test::serviceOrder({QStringLiteral("codex")}));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        QQuickItem *panel = openServicePanel(main, navigation, QStringLiteral("chatgpt"));
        QVERIFY(panel);
        QCOMPARE(panel->property("title").toString(), QStringLiteral("ChatGPT"));
        QTRY_VERIFY(schemaRow(panel, QStringLiteral("codexFinalRetranscribe")));
        QVERIFY(findItem(panel, QStringLiteral("panelUsedFor"))->isVisible());
        QQuickItem *row = findItem(findItem(main->contentItem(), QStringLiteral("modelGroup_chatgpt")),
                                   QStringLiteral("modelRow_model:speech/codex"));
        QVERIFY(row);
        QVERIFY(!findItem(main->contentItem(), QStringLiteral("modelGroup_codex")));
        const QJSValue entry = row->property("entry").value<QJSValue>();
        QCOMPARE(entry.property(QStringLiteral("name")).toString(), QStringLiteral("GPT Live Transcribe"));
        QVERIFY(entry.property(QStringLiteral("note")).toString().contains(QStringLiteral("Streams")));

        navigation->go(QStringLiteral("popup"));
        QQuickItem *live = nullptr;
        QTRY_VERIFY((live = schemaRow(main, QStringLiteral("showLiveText"))));
        QVERIFY(live->property("note").toString().contains(QStringLiteral("as they are heard")));
        settings.set(QStringLiteral("speechServices"), test::serviceOrder({QStringLiteral("chatgpt-astra")}));
        QTRY_VERIFY(live->property("note").toString().contains(QStringLiteral("ChatGPT sends its text after you stop")));
    }

    // ChatGPT's panel shows the API key row only while the OpenAI auth mode is the
    // key saved in Speecher.
    void accountsShowsTheApiKeyRowForItsAuthMode()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        QQuickItem *panel = openServicePanel(main, navigation, QStringLiteral("chatgpt"));
        QVERIFY(panel);
        QQuickItem *row = nullptr;
        QTRY_VERIFY((row = findItem(panel, QStringLiteral("openAiApiKeyRow"))));
        QVERIFY(!row->property("shown").toBool());
        navigation->goToRow(QStringLiteral("models"), QStringLiteral("openAiApiKey"));
        QQuickItem *mode = nullptr;
        QTRY_VERIFY((mode = schemaRow(panel, QStringLiteral("openAiAuthMode"))) && mode->isVisible());
        QTRY_COMPARE(navigation->pendingRow(), QString());
        row = findItem(panel, QStringLiteral("openAiApiKeyRow"));
        QVERIFY(row && !row->property("shown").toBool());
        QuickSettings(&controller).set(QStringLiteral("openAiAuthMode"), QStringLiteral("settings"));
        QTRY_VERIFY(row->property("shown").toBool());
        QuickSettings(&controller).set(QStringLiteral("openAiAuthMode"), QStringLiteral("cliproxy"));
        QTRY_VERIFY(!row->property("shown").toBool());
    }

    // ChatGPT's card chooses its one sign-in: a CLI Proxy API account shows
    // its account and the shared rows, and only Speecher's own sign-in signs
    // in from the card.
    void chatGptCardChoosesItsSignIn()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        QQuickItem *panel = openServicePanel(main, navigation, QStringLiteral("chatgpt"));
        QVERIFY(panel);
        QQuickItem *card = nullptr;
        QTRY_VERIFY((card = findItem(panel, QStringLiteral("chatgptSignIn"))));
        QQuickItem *shared = findItem(panel, QStringLiteral("signInCliproxy"));
        QVERIFY(shared);
        QQuickItem *account = nullptr;
        QTRY_VERIFY((account = schemaRow(card, QStringLiteral("openAiCliproxyAccount"))));
        QVERIFY(schemaRow(card, QStringLiteral("chatGptSignIn")));
        QVERIFY(!account->property("shown").toBool());
        QVERIFY(!shared->parentItem()->parentItem()->property("open").toBool());

        QuickSettings settings(&controller);
        settings.set(QStringLiteral("openAiAuthMode"), QStringLiteral("cliproxy"));
        QTRY_VERIFY(shared->parentItem()->parentItem()->property("open").toBool());
        QVERIFY(schemaRow(shared, QStringLiteral("cliproxyOauthDir")));
        QVERIFY(schemaRow(shared, QStringLiteral("cliproxyBaseUrl")));
        QVERIFY(!schemaRow(card, QStringLiteral("cliproxyOauthDir")));
        QVERIFY(!schemaRow(card, QStringLiteral("cliproxyBaseUrl")));

        settings.set(QStringLiteral("openAiAuthMode"), QStringLiteral("chatgpt"));
        QTRY_VERIFY(!shared->parentItem()->parentItem()->property("open").toBool());
        settings.set(QStringLiteral("chatGptSignIn"), QStringLiteral("cliproxy"));
        QTRY_VERIFY(account->property("shown").toBool());
        QTRY_VERIFY(shared->parentItem()->parentItem()->property("open").toBool());
        QVERIFY(!findItem(card, QStringLiteral("chatGptContinue"))->isVisible());
        settings.set(QStringLiteral("chatGptSignIn"), QStringLiteral("speecher"));
        QTRY_VERIFY(!account->property("shown").toBool());

        panel = openServicePanel(main, navigation, QStringLiteral("cliproxy"));
        QVERIFY(panel);
        QTRY_VERIFY(schemaRow(findItem(panel, QStringLiteral("cliproxySection")), QStringLiteral("cliproxyOauthDir")));
        QVERIFY(!findItem(panel, QStringLiteral("chatgptSignIn")));
    }

    // This computer is configured in one place, its panel on Models, which
    // holds the cleanup runner beside the speech models; ChatGPT's leaves it
    // out.
    void thisComputerIsOnePanel()
    {
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        settings.set(QStringLiteral("refinementServices"), test::serviceOrder({QStringLiteral("local")}));
        QVERIFY(controller.settings()->snapshot().refinement.services.choice(QStringLiteral("local")).model.isEmpty());
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);

        QQuickItem *panel = openServicePanel(main, navigation, QStringLiteral("chatgpt"));
        QVERIFY(panel);
        QTRY_VERIFY(schemaRow(panel, QStringLiteral("openAiAuthMode")));
        QVERIFY(!schemaRow(panel, QStringLiteral("localRunner")));

        panel = openServicePanel(main, navigation, QStringLiteral("computer"));
        QVERIFY(panel);
        QTRY_VERIFY(schemaRow(panel, QStringLiteral("localRunner")));
        QVERIFY(schemaRow(panel, QStringLiteral("localRunnerDetect")));
        QQuickItem *choices = findItem(panel, QStringLiteral("jobChoices_refinement"));
        QVERIFY(choices);
        QQuickItem *thinking = findItem(choices, QStringLiteral("serviceEffort_local"));
        QTRY_VERIFY(thinking && thinking->isVisible());
        QVERIFY(!schemaRow(panel, QStringLiteral("openAiAuthMode")));
    }

    // A link to another page, such as Privacy & data's Change on Writing, offers the
    // way back above the page it opens, until the person goes anywhere else.
    // From a page in the Settings dialog it closes the dialog, and the way
    // back opens it again there.
    void aLinkOffersTheWayBack()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        // With no app keeping less, the group links to where apps are set.
        navigation->go(QStringLiteral("privacy"));
        QQuickItem *changeOnWriting = nullptr;
        QTRY_VERIFY((changeOnWriting = findItem(main->contentItem(), QStringLiteral("changeOnWriting"))));
        QCOMPARE(navigation->dialogPage(), QStringLiteral("privacy"));
        QMetaObject::invokeMethod(changeOnWriting, "activated");
        QCOMPARE(navigation->current(), QStringLiteral("writing"));
        QCOMPARE(navigation->dialogPage(), QString());
        QCOMPARE(navigation->returnTo(), QStringLiteral("privacy"));
        const auto backLink = [main] {
            QQuickItem *link = findItem(main->contentItem(), QStringLiteral("backLink"));
            return link && link->isVisible() && link->property("text") == QStringLiteral("Back to Privacy & data") ? link : nullptr;
        };
        QTRY_VERIFY(backLink());
        QMetaObject::invokeMethod(backLink(), "activated");
        QCOMPARE(navigation->dialogPage(), QStringLiteral("privacy"));
        QCOMPARE(navigation->current(), QStringLiteral("writing"));
        QCOMPARE(navigation->returnTo(), QString());

        // Going anywhere else forgets it, and a search jump is not a link.
        navigation->follow(QStringLiteral("models"));
        QCOMPARE(navigation->returnTo(), QStringLiteral("privacy"));
        navigation->goToRow(QStringLiteral("models"), QStringLiteral("refinementServices"));
        QCOMPARE(navigation->returnTo(), QString());
        navigation->follow(QStringLiteral("vocabulary"));
        QCOMPARE(navigation->returnTo(), QStringLiteral("models"));
        navigation->go(QStringLiteral("home"));
        QCOMPARE(navigation->returnTo(), QString());
    }

    void aLinkLandsOnItsRowWhereverItLives_data()
    {
        QTest::addColumn<QString>("page");
        QTest::addColumn<QString>("row");
        QTest::addColumn<QString>("shownIn");
        // A row on a main page, the links Privacy & data and Pasting make
        // to Writing, a row in a dialog page, one in a fold, one in a
        // panel on Models, and the speech order Home's readiness opens.
        QTest::newRow("main page") << QStringLiteral("writing") << QStringLiteral("targetContextControl") << QStringLiteral("main");
        QTest::newRow("app types on writing") << QStringLiteral("writing") << QStringLiteral("appTypes") << QStringLiteral("main");
        QTest::newRow("an app's history on writing") << QStringLiteral("writing") << QStringLiteral("appHistory") << QStringLiteral("main");
        QTest::newRow("dialog page") << QStringLiteral("privacy") << QStringLiteral("historyKeeps") << QStringLiteral("dialog");
        QTest::newRow("fold") << QStringLiteral("audio") << QStringLiteral("preRollMs") << QStringLiteral("dialog");
        QTest::newRow("models panel") << QStringLiteral("models") << QStringLiteral("speechEndpointUrl") << QStringLiteral("main");
        QTest::newRow("models order") << QStringLiteral("models") << QStringLiteral("speechServices") << QStringLiteral("main");
    }

    // A link to a row opens the page the row lives on now, in Main or the
    // Settings dialog, and lands on it, which clears the pending row.
    void aLinkLandsOnItsRowWhereverItLives()
    {
        QFETCH(QString, page);
        QFETCH(QString, row);
        QFETCH(QString, shownIn);
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        navigation->follow(page, row);
        QCOMPARE(shownIn == QStringLiteral("dialog") ? navigation->dialogPage() : navigation->current(), page);
        QTRY_COMPARE(navigation->pendingRow(), QString());
    }

    // While the first speech service can't run, Models' Order row offers
    // Fix, which opens that service's panel over the page.
    void aFixOpensTheServicesPanel()
    {
        ApplicationController controller(true);
        QuickSettings(&controller).set(QStringLiteral("speechServices"), test::serviceOrder({QStringLiteral("endpoint")}));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        navigation->go(QStringLiteral("models"));
        QQuickItem *fix = nullptr;
        // No server URL is set, which its panel fixes.
        QTRY_VERIFY((fix = findItem(main->contentItem(), QStringLiteral("speechOrderFix"))) && fix->isVisible());
        QMetaObject::invokeMethod(fix, "clicked");
        QQuickItem *panel = findItem(main->contentItem(), QStringLiteral("servicePanel"));
        QVERIFY(panel);
        QTRY_VERIFY(panel->property("shown").toBool());
        QCOMPARE(panel->property("title").toString(), QStringLiteral("Your server"));
        QTRY_VERIFY(schemaRow(panel, QStringLiteral("speechEndpointUrl")));
        QCOMPARE(navigation->current(), QStringLiteral("models"));
    }

    // Speech to text offers the cloud services through Add a service: those
    // not added, by name, then Your own server. Choosing one opens its
    // panel, which says a key adds it and waits in the key field; saving a
    // key adds its group among the others, and Test connection says what it
    // found. During setup's draft its panel offers no Remove.
    void cloudServicesAreAddedOnModels_data() { themes(); }
    void cloudServicesAreAddedOnModels()
    {
        QFETCH(QString, theme);
        test::FakeServer server;
        server.route("GET /openai/v1/models", test::httpResponse("200 OK", "application/json",
                                                                 "{\"data\":[{\"id\":\"whisper-large-v3\"}]}"));
        server.route("GET /openai/v1/models", test::httpResponse("401 Unauthorized", "application/json", "{}"));
        server.route("GET /openai/v1/models", test::httpResponse("404 Not Found", "application/json", "{}"));
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        settings.set(QStringLiteral("themeControl"), theme);
        settings.set(QStringLiteral("speechServices"), test::serviceOrder({QStringLiteral("claude")}));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        const QString groq = QStringLiteral("groq");
        const auto item = [main](const QString &name) { return findItem(main->contentItem(), name); };
        // A group in Speech to text's catalog.
        const auto speechGroup = [&item](const QString &id) { return findItem(item(QStringLiteral("speechView")), QStringLiteral("modelGroup_") + id); };
        const auto y = [](QQuickItem *at) { return at->mapToScene(QPointF()).y(); };
        QObject *menu = nullptr;
        QQuickItem *panel = nullptr;
        // Presses Test connection and waits for its verdict, its words and
        // tone.
        const auto check = [&item] {
            QMetaObject::invokeMethod(item(QStringLiteral("cloudTestButton")), "clicked");
            QQuickItem *status = item(QStringLiteral("cloudTestStatus"));
            // It may answer before the busy state is seen.
            std::ignore = QTest::qWaitFor([status] { return status->property("busy").toBool(); }, 1000);
            std::ignore = QTest::qWaitFor([status] { return !status->property("busy").toBool(); });
            return std::pair{status->property("text").toString(), status->property("tone").toString()};
        };

        runSteps({
            {QStringLiteral("cloud none added"), [&] {
                 navigation->go(QStringLiteral("models"));
                 QTRY_VERIFY(item(QStringLiteral("addServiceCard")));
                 QVERIFY(!item(QStringLiteral("modelGroup_groq")));
             }},
            {QStringLiteral("cloud add a service"), [&] {
                 QMetaObject::invokeMethod(item(QStringLiteral("addService")), "clicked");
                 QTRY_VERIFY((menu = item(QStringLiteral("addService"))->findChild<QObject *>(QStringLiteral("addServiceMenu"))) && menu->property("opened").toBool());
                 QCOMPARE(menuIds(menu), (QStringList{"assemblyai", "azure-openai", "azure-speech", "cohere", "deepgram", "deepinfra",
                                                      "elevenlabs", "gemini", "groq", "mistral", "openai-api", "openrouter",
                                                      "speechmatics", "together", "xai", "servers"}));
             }},
            // The menu scrolls, so the rest of the services show too.
            {QStringLiteral("cloud add a service scrolled"), [&] {
                 auto *list = menu->property("contentItem").value<QQuickItem *>();
                 QVERIFY(list);
                 list->setProperty("contentY", (list->property("contentHeight").toReal() - list->height()) / 2);
             }},
            {QStringLiteral("cloud add a service at its end"), [&] {
                 QVERIFY(QMetaObject::invokeMethod(menu->property("contentItem").value<QQuickItem *>(), "positionViewAtEnd"));
             }},
            {QStringLiteral("cloud panel not added"), [&] {
                 QVERIFY(QMetaObject::invokeMethod(menu, "_pick", Q_ARG(QVariant, QVariant(int(menuIds(menu).indexOf(groq))))));
                 QTRY_VERIFY((panel = item(QStringLiteral("servicePanel"))) && panel->property("shown").toBool());
                 QCOMPARE(panel->property("title").toString(), QStringLiteral("Groq"));
                 QTRY_VERIFY(findItem(panel, QStringLiteral("cloudKeyAdds"))->isVisible());
                 QTRY_VERIFY(findItem(panel, QStringLiteral("cloudKeyField"))->hasActiveFocus());
                 QVERIFY(!cloudService(main, groq).value(QStringLiteral("added")).toBool());
             }},
            {QStringLiteral("cloud a key adds it"), [&] {
                 QQuickItem *field = findItem(panel, QStringLiteral("cloudKeyField"));
                 field->setProperty("text", QStringLiteral("gsk_test"));
                 QMetaObject::invokeMethod(field, "editingFinished");
                 QTRY_VERIFY(cloudService(main, groq).value(QStringLiteral("keySaved")).toBool());
                 QTRY_COMPARE(field->property("text").toString(), QString());
                 QTRY_VERIFY(!findItem(panel, QStringLiteral("cloudKeyAdds"))->isVisible());
                 QTRY_VERIFY(item(QStringLiteral("modelGroup_groq")));
             }},
            {QStringLiteral("cloud checked"), [&] {
                 settings.setCloudAddress(groq, server.origin());
                 QTRY_VERIFY(item(QStringLiteral("cloudTestButton"))->property("enabled").toBool());
                 QCOMPARE(check(), (std::pair{QStringLiteral("Connected. Models available: 1."), QStringLiteral("positive")}));
                 // A failure reads in words: one sentence in the Connection
                 // row, a few words in the group's heading and the panel's.
                 const auto heading = [&] {
                     return std::pair{speechGroup(groq)->property("groupState").value<QJSValue>().property(QStringLiteral("text")).toString(),
                                      panel->property("status").toString()};
                 };
                 QCOMPARE(check(), (std::pair{QStringLiteral("Groq refused the API key. Check the key, or make a new one."),
                                              QStringLiteral("negative")}));
                 QCOMPARE(heading(), (std::pair{QStringLiteral("Key refused"), QStringLiteral("Key refused")}));
                 QCOMPARE(check(), (std::pair{QStringLiteral("Groq has nothing at this address (HTTP 404). Check the server address."),
                                              QStringLiteral("negative")}));
                 QCOMPARE(heading(), (std::pair{QStringLiteral("Connection failed"), QStringLiteral("Connection failed")}));
                 // Nothing listens on port 1.
                 settings.setCloudAddress(groq, QStringLiteral("http://127.0.0.1:1"));
                 QTRY_VERIFY(item(QStringLiteral("cloudTestButton"))->property("enabled").toBool());
                 QCOMPARE(check(), (std::pair{QStringLiteral("Speecher couldn't reach Groq. Check your internet connection and the server address."),
                                              QStringLiteral("negative")}));
                 QCOMPARE(heading(), (std::pair{QStringLiteral("Connection failed"), QStringLiteral("Connection failed")}));
             }},
            // Remove's question comes into view in the short window.
            {QStringLiteral("cloud remove asks"), [&] {
                 main->setProperty("captureHeight", 640);
                 main->resize(1100, 640);
                 letSettle();
                 clickInView(main, item(QStringLiteral("cloudRemove")));
                 QTRY_VERIFY(item(QStringLiteral("cloudRemoveConfirm"))->property("open").toBool());
             }},
            {QStringLiteral("cloud three added"), [&] {
                 QMetaObject::invokeMethod(panel, "close");
                 QVERIFY(saveCloudKey(main, QStringLiteral("deepgram")));
                 QVERIFY(saveCloudKey(main, QStringLiteral("elevenlabs")));
                 QQuickItem *deepgram = nullptr;
                 QTRY_VERIFY((deepgram = speechGroup(QStringLiteral("deepgram"))) && speechGroup(QStringLiteral("elevenlabs")));
                 // By name, after This computer and before Your server, once
                 // the catalog has laid the new groups out.
                 QTRY_VERIFY(y(speechGroup(QStringLiteral("computer"))) < y(deepgram));
                 QTRY_VERIFY(y(deepgram) < y(speechGroup(QStringLiteral("elevenlabs"))));
                 QTRY_VERIFY(y(speechGroup(QStringLiteral("elevenlabs"))) < y(speechGroup(groq)));
                 QTRY_VERIFY(y(speechGroup(groq)) < y(speechGroup(QStringLiteral("servers"))));
                 // More speech services sits directly before Your server.
                 QVERIFY(y(speechGroup(groq)) < y(item(QStringLiteral("addServiceCard"))));
                 QVERIFY(y(item(QStringLiteral("addServiceCard"))) < y(speechGroup(QStringLiteral("servers"))));
                 // Cleanup lists none of them: they are speech only. Its
                 // view is built once chosen.
                 item(QStringLiteral("modelsPage"))->setProperty("view", QStringLiteral("refinement"));
                 QVERIFY(!findItem(item(QStringLiteral("refinementView")), QStringLiteral("modelGroup_groq")));
                 QVERIFY(findItem(item(QStringLiteral("refinementView")), QStringLiteral("modelGroup_cliproxy")));
                 item(QStringLiteral("modelsPage"))->setProperty("view", QStringLiteral("speech"));
                 letSettle();
                 // The new group made the card again, and its menu.
                 QMetaObject::invokeMethod(item(QStringLiteral("addService")), "clicked");
                 QTRY_VERIFY((menu = item(QStringLiteral("addService"))->findChild<QObject *>(QStringLiteral("addServiceMenu"))) && menu->property("opened").toBool());
                 QVERIFY(!menuIds(menu).contains(groq) && !menuIds(menu).contains(QStringLiteral("deepgram")));
                 QMetaObject::invokeMethod(menu, "close");
             }},
            // Each group's rows share one layout at a narrow width too.
            {QStringLiteral("cloud three added narrow"), [main] { main->setProperty("captureWidth", 900); }},
            {QStringLiteral("cloud several added"), [&] {
                 for (const char *id : {"xai", "speechmatics", "azure-speech", "openrouter"}) {
                     QVERIFY(saveCloudKey(main, QLatin1String(id)));
                 }
                 QTRY_VERIFY(speechGroup(QStringLiteral("openrouter")));
             }},
            {QStringLiteral("cloud narrow window"), [main] { main->setProperty("captureWidth", 900); }},
            // Your server's error beside Test connection, nothing under it.
            {QStringLiteral("cloud your server unreachable"), [&] {
                 settings.set(QStringLiteral("speechEndpointUrl"), QStringLiteral("http://127.0.0.1:1"));
                 QVERIFY((panel = openServicePanel(main, navigation, QStringLiteral("servers"))));
                 QQuickItem *button = nullptr;
                 QTRY_VERIFY((button = item(QStringLiteral("speechEndpointTestButton"))) && button->isVisible());
                 letSettle();
                 clickInView(main, button);
                 QTRY_VERIFY(item(QStringLiteral("speechEndpointStatus"))->property("text").toString().startsWith(QStringLiteral("Could not reach")));
             }},
            {QStringLiteral("cloud panel during setup"), [&] {
                 auto *shown = qmlEngine(main)->singletonInstance<QuickSettings *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Settings"));
                 shown->startDraft({QStringLiteral("speechServices")});
                 QVERIFY((panel = openServicePanel(main, navigation, groq)));
                 QTRY_VERIFY(findItem(panel, QStringLiteral("cloudRemoveAfterSetup"))->isVisible());
             }},
            // A search for a service by what else people call it, its
            // results with the company's mark.
            {QStringLiteral("cloud search grok"), [&] {
                 QTest::keyClick(main, Qt::Key_K, Qt::ControlModifier);
                 auto *search = main->findChild<QObject *>(QStringLiteral("searchPalette"));
                 QTRY_VERIFY(search->property("shown").toBool());
                 typeKeys(main, "grok");
                 QTRY_COMPARE(search->property("query").toString(), QStringLiteral("grok"));
             }},
        }, main);
    }

    // Add a service's list cuts a company's mark at its edge as it cuts the
    // row's words: once the wheel takes a mark wholly out of view, nothing
    // around the menu shows it.
    void aMarkScrolledOutOfAddAServiceIsCutAtItsEdge()
    {
        ApplicationController controller(true);
        QuickSettings(&controller).set(QStringLiteral("speechServices"), test::serviceOrder({QStringLiteral("claude")}));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        navigation->go(QStringLiteral("models"));
        QQuickItem *add = nullptr;
        QTRY_VERIFY((add = findItem(main->contentItem(), QStringLiteral("addService"))));
        QMetaObject::invokeMethod(add, "clicked");
        QObject *menu = nullptr;
        QTRY_VERIFY((menu = add->findChild<QObject *>(QStringLiteral("addServiceMenu"))) && menu->property("opened").toBool());
        letSettle();
        auto *list = menu->property("contentItem").value<QQuickItem *>();
        auto *surface = menu->property("background").value<QQuickItem *>();
        QVERIFY(list && surface);
        const QRect box = surface->mapRectToScene(surface->boundingRect()).toAlignedRect();
        // Whether a mark lies wholly above the list's top, as none can
        // before it scrolls.
        const auto markAbove = [list] {
            QList<QQuickItem *> items{list->property("contentItem").value<QQuickItem *>()};
            for (int i = 0; i < items.size(); ++i) {
                items += items[i]->childItems();
                if (items[i]->isVisible() && !items[i]->property("_brand").toList().isEmpty()
                    && items[i]->mapRectToItem(list, items[i]->boundingRect()).bottom() < 0) {
                    return true;
                }
            }
            return false;
        };
        QVERIFY(!markAbove());
        const QImage before = main->grabWindow();
        const QPointF over = list->mapToScene({list->width() / 2, list->height() / 2});
        for (int notch = 0; notch < 20 && !markAbove(); ++notch) {
            QWheelEvent wheel(over, main->mapToGlobal(over), {}, {0, -120}, Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
            QGuiApplication::sendEvent(main, &wheel);
            letSettle();
        }
        QVERIFY(markAbove());
        // Around the menu, as far as a row's mark could reach past it, the
        // window shows what it did before the list scrolled.
        const QImage after = main->grabWindow();
        QCOMPARE(after.size(), before.size());
        const qreal ratio = after.devicePixelRatio();
        const QRect around = box.adjusted(0, -80, 0, 80);
        int stray = 0;
        for (int y = std::max(0, int(around.top() * ratio)); y < std::min(after.height(), int(around.bottom() * ratio)); ++y) {
            for (int x = std::max(0, int(around.left() * ratio)); x < std::min(after.width(), int(around.right() * ratio)); ++x) {
                const QPoint at(qRound(x / ratio), qRound(y / ratio));
                stray += !box.contains(at) && after.pixel(x, y) != before.pixel(x, y);
            }
        }
        QCOMPARE(stray, 0);
    }

    // A cloud service in the order with no key reads No API key, warning
    // while it is first, and its Fix opens its panel on the key field; an
    // Azure service with no address says that instead, and why an address
    // typed is refused. Its panel says so from Cleanup too.
    void aCloudServiceWithNoKeyIsFixedInItsPanel()
    {
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        settings.set(QStringLiteral("speechServices"), test::serviceOrder({QStringLiteral("groq"), QStringLiteral("azure-speech")}));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        navigation->go(QStringLiteral("models"));
        // A group's state in words, and its tone.
        const auto state = [main](const QString &group) {
            const QJSValue value = findItem(main->contentItem(), QStringLiteral("modelGroup_") + group)
                                       ->property("groupState").value<QJSValue>();
            return std::pair{value.property(QStringLiteral("text")).toString(), value.property(QStringLiteral("tone")).toString()};
        };
        QTRY_VERIFY(findItem(main->contentItem(), QStringLiteral("modelGroup_azure-speech")));
        QCOMPARE(state(QStringLiteral("groq")), (std::pair{QStringLiteral("No API key"), QStringLiteral("warning")}));
        QCOMPARE(state(QStringLiteral("azure-speech")).first, QStringLiteral("No server address"));

        QQuickItem *fix = nullptr;
        QTRY_VERIFY((fix = findItem(main->contentItem(), QStringLiteral("speechOrderFix"))) && fix->isVisible());
        QMetaObject::invokeMethod(fix, "clicked");
        QQuickItem *panel = findItem(main->contentItem(), QStringLiteral("servicePanel"));
        QTRY_VERIFY(panel->property("shown").toBool());
        QCOMPARE(panel->property("title").toString(), QStringLiteral("Groq"));
        QCOMPARE(panel->property("status").toString(), QStringLiteral("No API key"));
        QTRY_VERIFY(findItem(panel, QStringLiteral("cloudKeyField"))->hasActiveFocus());
        // Not a cloud service of its own, Groq has its address folded away.
        QVERIFY(findItem(panel, QStringLiteral("cloudOtherAddress")));

        QVERIFY(openServicePanel(main, navigation, QStringLiteral("azure-speech")));
        QQuickItem *address = nullptr;
        QTRY_VERIFY((address = findItem(panel, QStringLiteral("cloudAddressField"))) && address->isVisible());
        QCOMPARE(address->property("placeholderText").toString(), QStringLiteral("https://your-resource.cognitiveservices.azure.com"));
        QVERIFY(!findItem(panel, QStringLiteral("cloudOtherAddress")));
        // A refused address says why in place of the help and saves
        // nothing; a bare host is saved with https and shows so.
        QQuickItem *addressRow = findItem(panel, QStringLiteral("cloudAddress"));
        const QString help = addressRow->property("help").toString();
        const auto type = [address](const QString &text) {
            address->setProperty("text", text);
            QMetaObject::invokeMethod(address, "editingFinished");
        };
        type(QStringLiteral("http://mine.cognitiveservices.azure.com"));
        QTRY_VERIFY(addressRow->property("help").toString().startsWith(QStringLiteral("Use an https:// address.")));
        QCOMPARE(cloudService(main, QStringLiteral("azure-speech")).value(QStringLiteral("address")).toString(), QString());
        type(QStringLiteral("mine.cognitiveservices.azure.com"));
        QTRY_COMPARE(address->property("text").toString(), QStringLiteral("https://mine.cognitiveservices.azure.com"));
        QCOMPARE(addressRow->property("help").toString(), help);

        // Reached from Cleanup, a speech-only service's panel opens in
        // Speech to text, with its own state.
        QMetaObject::invokeMethod(panel, "close");
        QQuickItem *page = findItem(main->contentItem(), QStringLiteral("modelsPage"));
        page->setProperty("view", QStringLiteral("refinement"));
        QVERIFY(openServicePanel(main, navigation, QStringLiteral("groq")));
        QCOMPARE(page->property("view").toString(), QStringLiteral("speech"));
        QCOMPARE(panel->property("status").toString(), QStringLiteral("No API key"));
    }

    // A refused address's reason belongs to the text it was about: it goes
    // when the text changes, and when the panel closes.
    void aRefusedAddressSaysWhyOnlyUntilItsTextGoes()
    {
        ApplicationController controller(true);
        QuickSettings(&controller).set(QStringLiteral("speechServices"),
                                       test::serviceOrder({QStringLiteral("azure-speech")}));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        QQuickItem *panel = nullptr;
        QQuickItem *address = nullptr;
        QQuickItem *addressRow = nullptr;
        const auto open = [&] {
            panel = openServicePanel(main, navigation, QStringLiteral("azure-speech"));
            return panel && (address = findItem(panel, QStringLiteral("cloudAddressField"))) && address->isVisible()
                && (addressRow = findItem(panel, QStringLiteral("cloudAddress")));
        };
        const auto type = [&](const QString &text) {
            address->setProperty("text", text);
            QMetaObject::invokeMethod(address, "editingFinished");
        };
        const auto refused = [&] { return addressRow->property("help").toString().startsWith(QStringLiteral("Use an https://")); };
        QTRY_VERIFY(open());
        const QString help = addressRow->property("help").toString();

        type(QStringLiteral("http://mine.cognitiveservices.azure.com"));
        QTRY_VERIFY(refused());
        address->setProperty("text", QStringLiteral("https://mine"));
        QCOMPARE(addressRow->property("help").toString(), help);

        type(QStringLiteral("http://mine.cognitiveservices.azure.com"));
        QTRY_VERIFY(refused());
        QMetaObject::invokeMethod(panel, "close");
        QTRY_VERIFY(!panel->property("shown").toBool());
        QTRY_VERIFY(open());
        QCOMPARE(addressRow->property("help").toString(), help);
    }

    // A real press on a cloud service's panel (its key field, Test
    // connection, the address disclosure, Remove and its Cancel) reaches only
    // what was pressed: Models under the panel sees none of it. A press on an
    // entry of Add a service opens that service's panel and nothing else.
    void pressesOnACloudPanelReachNothingUnderIt()
    {
        const QString groq = QStringLiteral("groq");
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        settings.set(QStringLiteral("speechServices"), test::serviceOrder({groq}));
        // Nothing listens on port 1, so Test connection fails here.
        QCOMPARE(settings.setCloudAddress(groq, QStringLiteral("http://127.0.0.1:1")), QString());
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        QVERIFY(saveCloudKey(main, groq));
        QQuickItem *panel = openServicePanel(main, navigation, groq);
        QVERIFY(panel);
        QQuickItem *page = findItem(main->contentItem(), QStringLiteral("modelsPage"));
        QVERIFY(page);
        const std::unique_ptr<QQuickItem> probe = tapProbe(panel);
        QVERIFY(probe);
        const auto order = [&controller] { return controller.settings()->snapshot().speech.services.order; };
        const QStringList before = order();
        letSettle();
        // Presses item at its middle, scrolled into the panel's view, and
        // checks the page under the panel saw none of it.
        const auto press = [&](QQuickItem *item) {
            clickInView(main, item);
            QTest::qWait(150);
            QCOMPARE(probe->property("taps").toInt(), 0);
            QVERIFY(panel->property("shown").toBool());
            QCOMPARE(page->property("view").toString(), QStringLiteral("speech"));
        };

        QQuickItem *key = findItem(panel, QStringLiteral("cloudKeyField"));
        press(key);
        QTRY_VERIFY(key->hasActiveFocus());

        QQuickItem *status = findItem(panel, QStringLiteral("cloudTestStatus"));
        press(findItem(panel, QStringLiteral("cloudTestButton")));
        QTRY_COMPARE(status->property("tone").toString(), QStringLiteral("negative"));

        auto *disclosure = findItem(panel, QStringLiteral("cloudOtherAddress"));
        QVERIFY(disclosure && disclosure->property("open").toBool());
        press(disclosure->childItems().first());
        QTRY_VERIFY(!disclosure->property("open").toBool());

        press(findItem(panel, QStringLiteral("cloudRemove")));
        QQuickItem *confirm = findItem(panel, QStringLiteral("cloudRemoveConfirm"));
        QTRY_VERIFY(confirm->property("open").toBool());
        letSettle();
        QQuickItem *cancel = nullptr;
        const std::function<void(QQuickItem *)> findCancel = [&](QQuickItem *item) {
            for (QQuickItem *child : item->childItems()) {
                if (!cancel && child->isVisible() && child->property("text").toString() == QLatin1String("Cancel")) {
                    cancel = child;
                }
                findCancel(child);
            }
        };
        findCancel(confirm);
        press(cancel);
        QTRY_VERIFY(!confirm->property("open").toBool());
        QVERIFY(cloudService(main, groq).value(QStringLiteral("keySaved")).toBool());
        QCOMPARE(order(), before);

        QMetaObject::invokeMethod(panel, "close");
        QTRY_VERIFY(!panel->property("shown").toBool());
        QQuickItem *add = findItem(main->contentItem(), QStringLiteral("addService"));
        QVERIFY(add);
        QMetaObject::invokeMethod(add, "clicked");
        QObject *menu = nullptr;
        QTRY_VERIFY((menu = add->findChild<QObject *>(QStringLiteral("addServiceMenu"))) && menu->property("opened").toBool());
        QQuickItem *overlay = nullptr;
        for (QQuickItem *child : main->contentItem()->childItems()) {
            if (child->inherits("QQuickOverlay")) {
                overlay = child;
            }
        }
        QVERIFY(overlay);
        const std::unique_ptr<QQuickItem> underMenu = tapProbe(overlay);
        QVERIFY(underMenu);
        auto *list = menu->property("contentItem").value<QQuickItem *>();
        QVERIFY(list);
        const int deepgram = int(menuIds(menu).indexOf(QStringLiteral("deepgram")));
        QVERIFY(deepgram >= 0);
        QVERIFY(QMetaObject::invokeMethod(list, "positionViewAtIndex", Q_ARG(int, deepgram), Q_ARG(int, 1)));
        letSettle();
        QQuickItem *entry = nullptr;
        QVERIFY(QMetaObject::invokeMethod(list, "itemAtIndex", Q_RETURN_ARG(QQuickItem *, entry), Q_ARG(int, deepgram)));
        QVERIFY(entry && entry->isVisible());
        QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, entry->mapToScene(QPointF(entry->width() / 2, entry->height() / 2)).toPoint());
        QTRY_VERIFY(panel->property("shown").toBool());
        QCOMPARE(panel->property("title").toString(), QStringLiteral("Deepgram"));
        QVERIFY(!menu->property("opened").toBool());
        QCOMPARE(underMenu->property("taps").toInt(), 0);
        QCOMPARE(probe->property("taps").toInt(), 0);
        QCOMPARE(navigation->current(), QStringLiteral("models"));
        QCOMPARE(page->property("view").toString(), QStringLiteral("speech"));
        QVERIFY(!cloudService(main, QStringLiteral("deepgram")).value(QStringLiteral("added")).toBool());
        QCOMPARE(order(), before);
    }

    // Remove service asks in place first, then deletes the key and takes
    // the service out of the order, which keeps a service. While setup's
    // draft is open it is not offered, as the draft would keep only the
    // order's half.
    void removingACloudServiceAsksFirst()
    {
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        settings.set(QStringLiteral("speechServices"), test::serviceOrder({QStringLiteral("groq")}));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        auto *shown = qmlEngine(main)->singletonInstance<QuickSettings *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Settings"));
        QVERIFY(navigation && shown);
        QVERIFY(saveCloudKey(main, QStringLiteral("groq")));
        shown->startDraft({QStringLiteral("speechServices")});
        QQuickItem *panel = openServicePanel(main, navigation, QStringLiteral("groq"));
        QVERIFY(panel);
        QQuickItem *afterSetup = nullptr;
        QTRY_VERIFY((afterSetup = findItem(panel, QStringLiteral("cloudRemoveAfterSetup"))) && afterSetup->isVisible());
        QVERIFY(!findItem(panel, QStringLiteral("cloudRemove"))->isVisible());
        shown->dropDraft();
        QQuickItem *remove = nullptr;
        QTRY_VERIFY((remove = findItem(panel, QStringLiteral("cloudRemove"))) && remove->isVisible());
        QVERIFY(!afterSetup->isVisible());
        QMetaObject::invokeMethod(remove, "clicked");
        QQuickItem *confirm = findItem(panel, QStringLiteral("cloudRemoveConfirm"));
        QTRY_VERIFY(confirm->property("open").toBool());
        QVERIFY(cloudService(main, QStringLiteral("groq")).value(QStringLiteral("keySaved")).toBool());
        QMetaObject::invokeMethod(confirm, "confirmed");
        QTRY_VERIFY(!cloudService(main, QStringLiteral("groq")).value(QStringLiteral("added")).toBool());
        QVERIFY(!cloudService(main, QStringLiteral("groq")).value(QStringLiteral("keySaved")).toBool());
        const QStringList order = controller.settings()->snapshot().speech.services.order;
        QVERIFY(!order.isEmpty() && !order.contains(QStringLiteral("groq")));
        QTRY_VERIFY(!findItem(main->contentItem(), QStringLiteral("modelGroup_groq")));
    }

    // Remove before the keyring has answered for the keys changes nothing,
    // and its confirmation stays open and says why.
    void removingACloudServiceWaitsForItsKeys()
    {
        {
            SettingsStore saved;
            saved.raw().setValue(SettingsKeys::SecretsInKeyring, QStringList{QStringLiteral("cloud-speech-keys")});
            saved.raw().sync();
        }
        ApplicationController controller(true);
        QuickSettings(&controller).set(QStringLiteral("speechServices"), test::serviceOrder({QStringLiteral("groq")}));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        QQuickItem *panel = openServicePanel(main, navigation, QStringLiteral("groq"));
        QVERIFY(panel);
        QQuickItem *remove = nullptr;
        QTRY_VERIFY((remove = findItem(panel, QStringLiteral("cloudRemove"))) && remove->isVisible());
        QVERIFY(!controller.settings()->secrets()->isSecretKnown(SecretStore::Secret::CloudSpeechKeys));
        QMetaObject::invokeMethod(remove, "clicked");
        QQuickItem *confirm = findItem(panel, QStringLiteral("cloudRemoveConfirm"));
        QTRY_VERIFY(confirm->property("open").toBool());
        QMetaObject::invokeMethod(confirm, "confirmed");
        QVERIFY(confirm->property("open").toBool());
        QVERIFY2(confirm->property("detail").toString().startsWith(QStringLiteral("Not cleared")),
                 qPrintable(confirm->property("detail").toString()));
        QCOMPARE(controller.settings()->snapshot().speech.services.order, QStringList{QStringLiteral("groq")});
    }

    // A press on the page right after a panel closes, while the panel still
    // fades, reaches the page: Add a service opens at the first press.
    void aPressAfterAPanelClosesReachesThePage()
    {
        ApplicationController controller(true);
        QuickSettings(&controller).set(QStringLiteral("speechServices"), test::serviceOrder({QStringLiteral("claude")}));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        navigation->go(QStringLiteral("models"));
        QQuickItem *add = nullptr;
        QTRY_VERIFY((add = findItem(main->contentItem(), QStringLiteral("addService"))) && add->isVisible());
        letSettle();
        const auto click = [main](QQuickItem *item) {
            QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, item->mapToScene(QPointF(item->width() / 2, item->height() / 2)).toPoint());
        };
        const auto menuOpened = [add] {
            const auto *menu = add->findChild<QObject *>(QStringLiteral("addServiceMenu"));
            return menu && menu->property("opened").toBool();
        };
        clickInView(main, add);
        QTRY_VERIFY(menuOpened());
        letSettle();
        auto *menu = add->findChild<QObject *>(QStringLiteral("addServiceMenu"));
        auto *list = menu->property("contentItem").value<QQuickItem *>();
        const int groq = int(menuIds(menu).indexOf(QStringLiteral("groq")));
        QVERIFY(QMetaObject::invokeMethod(list, "positionViewAtIndex", Q_ARG(int, groq), Q_ARG(int, 1)));
        letSettle();
        QQuickItem *entry = nullptr;
        QVERIFY(QMetaObject::invokeMethod(list, "itemAtIndex", Q_RETURN_ARG(QQuickItem *, entry), Q_ARG(int, groq)));
        click(entry);
        QQuickItem *panel = findItem(main->contentItem(), QStringLiteral("servicePanel"));
        QTRY_VERIFY(panel->property("shown").toBool());
        letSettle();

        click(findItem(panel, QStringLiteral("sidePanelClose")));
        QVERIFY(!panel->property("shown").toBool());
        QVERIFY2(panel->isVisible(), "the panel has faded before the press");
        click(add);
        QTRY_VERIFY(menuOpened());
    }

    void aPressOnWhatAClosingPanelCoversReachesThePage_data()
    {
        QTest::addColumn<QString>("closeBy");
        QTest::newRow("escape") << QStringLiteral("escape");
        QTest::newRow("close button") << QStringLiteral("close button");
        QTest::newRow("press beside") << QStringLiteral("press beside");
    }

    // A press right after a service's panel closes, on a control of the page
    // that a control of the sliding panel still covers, reaches the page:
    // Use on Groq's model puts it first at the first press.
    void aPressOnWhatAClosingPanelCoversReachesThePage()
    {
        QFETCH(QString, closeBy);
        const QString groq = QStringLiteral("groq");
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        settings.set(QStringLiteral("speechServices"), test::serviceOrder({QStringLiteral("claude")}));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        QVERIFY(saveCloudKey(main, groq));
        // Short enough that the page scrolls Use under the panel.
        main->resize(1100, 600);
        QQuickItem *panel = openServicePanel(main, navigation, groq);
        QVERIFY(panel);
        const auto findUse = [&]() -> QQuickItem * {
            for (QList<QQuickItem *> items{main->contentItem()}; !items.isEmpty();) {
                QQuickItem *item = items.takeLast();
                items += item->childItems();
                if (item->isVisible() && item->objectName().startsWith(QLatin1String("modelRow_model:speech/groq"))) {
                    QQuickItem *action = findItem(item, QStringLiteral("modelAction"));
                    if (action && action->isVisible()) {
                        return action;
                    }
                }
            }
            return nullptr;
        };
        QQuickItem *use = nullptr;
        QTRY_VERIFY((use = findUse()) != nullptr);
        // The page, which lies still under the panel, and the panel are
        // scrolled to put Use under a control of the panel that would take a
        // press there, the first from the top that they can bring together:
        // where each lands differs with the fonts.
        QQuickItem *page = findItem(main->contentItem(), QStringLiteral("modelsPage"));
        QQuickItem *pageScroll = findItem(page, QStringLiteral("pageScroll"));
        QQuickItem *panelView = findItem(panel, QStringLiteral("sidePanelScroll"));
        QVERIFY(pageScroll && panelView);
        letSettle();
        const auto sceneRect = [](QQuickItem *item) { return item->mapRectToScene(item->boundingRect()); };
        // Where a control of the panel shows, cut to the panel's view.
        const auto shownAt = [&](QQuickItem *item) {
            return panelView->isAncestorOf(item) ? sceneRect(item) & sceneRect(panelView) : sceneRect(item);
        };
        // Where view's scroll can go, and how much of by it can scroll.
        const auto range = [](QQuickItem *view) {
            const qreal top = view->property("originY").toReal();
            return std::pair{top, std::max(top, top + view->property("contentHeight").toReal() - view->height())};
        };
        const auto scrollable = [&](QQuickItem *view, qreal by) {
            const auto [top, end] = range(view);
            const qreal from = view->property("contentY").toReal();
            return std::clamp(from + by, top, end) - from;
        };
        // The panel's controls that take a press, once it has laid them out:
        // a slow machine shows the panel before its content has a size.
        const auto pressable = [&] {
            QList<QQuickItem *> found = shownIn(panelView->parentItem(), [](QQuickItem *item) {
                return item->isEnabled() && item->activeFocusOnTab() && (item->acceptedMouseButtons() & Qt::LeftButton);
            });
            found.removeIf([&](QQuickItem *item) { return sceneRect(item).width() < 4 || sceneRect(item).height() < 4; });
            return found;
        };
        QTRY_VERIFY(panelView->property("contentHeight").toReal() > 0 && pressable().size() >= 2);
        letSettle();
        const QList<QQuickItem *> controls = pressable();
        // The page is a list, whose rows above Use can turn out taller or
        // shorter than it guessed as they are built, so Use lands elsewhere
        // than it was scrolled to: it is measured again and brought back.
        QQuickItem *cover = nullptr;
        const auto pressAt = [&] { return (sceneRect(use) & shownAt(cover)).center().toPoint(); };
        const auto covered = [&](QPoint at) { return use->contains(use->mapFromScene(at)) && cover->contains(cover->mapFromScene(at)); };
        for (int round = 0; round < 4; ++round) {
            QTRY_VERIFY((use = findUse()) != nullptr);
            if (cover && covered(pressAt())) {
                break;
            }
            const QRectF useFrom = sceneRect(use);
            cover = nullptr;
            for (QQuickItem *control : controls) {
                const QRectF from = sceneRect(control);
                const qreal pageBy = scrollable(pageScroll, useFrom.center().y() - from.center().y());
                const bool inView = panelView->isAncestorOf(control);
                const qreal panelBy = inView ? scrollable(panelView, from.center().y() - (useFrom.center().y() - pageBy)) : 0;
                const QRectF shown = inView ? from.translated(0, -panelBy) & sceneRect(panelView) : from;
                const QRectF both = useFrom.translated(0, -pageBy) & shown;
                if (both.width() >= 4 && both.height() >= 4) {
                    cover = control;
                    pageScroll->setProperty("contentY", pageScroll->property("contentY").toReal() + pageBy);
                    panelView->setProperty("contentY", panelView->property("contentY").toReal() + panelBy);
                    break;
                }
            }
            QVERIFY2(cover, qPrintable(QStringLiteral("none of the panel's %9 controls can lie over Use at %1,%2 %3x%4, the page scrolling %5 to %6 and the panel %7 to %8")
                                           .arg(useFrom.x()).arg(useFrom.y()).arg(useFrom.width()).arg(useFrom.height())
                                           .arg(range(pageScroll).first).arg(range(pageScroll).second)
                                           .arg(range(panelView).first).arg(range(panelView).second).arg(controls.size())));
            letSettle();
        }
        QTRY_VERIFY((use = findUse()) != nullptr);
        const QPoint at = pressAt();
        QVERIFY2(covered(at),
                 qPrintable(QStringLiteral("Use at %1,%2 %3x%4 is not under %5 at %6,%7 %8x%9")
                                .arg(sceneRect(use).x()).arg(sceneRect(use).y()).arg(sceneRect(use).width()).arg(sceneRect(use).height())
                                .arg(QString::fromLatin1(cover->metaObject()->className()))
                                .arg(shownAt(cover).x()).arg(shownAt(cover).y()).arg(shownAt(cover).width()).arg(shownAt(cover).height())));

        if (closeBy == QLatin1String("escape")) {
            QTest::keyClick(main, Qt::Key_Escape);
        } else if (closeBy == QLatin1String("close button")) {
            QQuickItem *close = findItem(panel, QStringLiteral("sidePanelClose"));
            QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, close->mapToScene(QPointF(close->width() / 2, close->height() / 2)).toPoint());
        } else {
            QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, pageScroll->mapToScene(QPointF(40, pageScroll->height() / 2)).toPoint());
        }
        QVERIFY(!panel->property("shown").toBool());
        QVERIFY2(panel->isVisible() && panel->opacity() > 0, "the panel has faded before the press");
        QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, at);
        QTRY_COMPARE(controller.settings()->snapshot().speech.services.order.value(0), groq);
        QVERIFY(!cover->hasActiveFocus());
    }

    // Remove service's question comes into the panel's view as it opens, in
    // a window too short to show the panel whole.
    void aCloudServicesRemoveQuestionComesIntoView()
    {
        const QString groq = QStringLiteral("groq");
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        settings.set(QStringLiteral("speechServices"), test::serviceOrder({groq}));
        // An address of its own opens the address rows, as the tester's did.
        QCOMPARE(settings.setCloudAddress(groq, QStringLiteral("http://127.0.0.1:1")), QString());
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        main->resize(1100, 640);
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        QVERIFY(saveCloudKey(main, groq));
        QQuickItem *panel = openServicePanel(main, navigation, groq);
        QVERIFY(panel);
        QQuickItem *scroll = findItem(panel, QStringLiteral("sidePanelScroll"));
        QQuickItem *remove = nullptr;
        QTRY_VERIFY((remove = findItem(panel, QStringLiteral("cloudRemove"))) && remove->isVisible());
        letSettle();
        // Scrolled to its end, as the tester's was, Remove sits at the
        // bottom of the view and the question opens below it.
        const qreal end = scroll->property("contentHeight").toReal() - scroll->height();
        QVERIFY(end > 0);
        scroll->setProperty("contentY", end);
        letSettle();
        QVERIFY(insideView(remove, scroll));
        // On a desktop the question, and the Reveals around it that chase
        // it, went on growing after the scroll had ended; here they end
        // first. A scroll quicker than their growing stands in for that.
        QObject *scrollTo = panel->findChild<QObject *>(QStringLiteral("sidePanelRevealScroll"));
        QVERIFY(scrollTo);
        scrollTo->setProperty("duration", 30);
        // On a slow machine the Reveal around the question can go frames
        // without moving while it still grows. One that starts its growing
        // slowly, at each step the question takes, stands in for that.
        QQuickItem *around = remove->parentItem();
        while (around && !QByteArray(around->metaObject()->className()).startsWith("Reveal_QMLTYPE")) {
            around = around->parentItem();
        }
        QVERIFY(around);
        for (QObject *grow : around->findChildren<QObject *>(Qt::FindDirectChildrenOnly)) {
            if (QByteArray(grow->metaObject()->className()).startsWith("Grow_QMLTYPE")) {
                grow->setProperty("duration", 600);
                grow->property("animation").value<QObject *>()->setProperty("curve", QVariantList{1, 0, 1, 0, 1, 1});
            }
        }
        QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, remove->mapToScene(QPointF(remove->width() / 2, remove->height() / 2)).toPoint());
        QQuickItem *confirm = findItem(panel, QStringLiteral("cloudRemoveConfirm"));
        QTRY_VERIFY(confirm->property("open").toBool());
        // The end is judged once nothing moves any more, not at a moment
        // the question passes through the view.
        QVERIFY(QTest::qWaitFor([&] {
            const auto at = [&] { return std::pair{scroll->property("contentY").toReal(), scroll->property("contentHeight").toReal()}; };
            const auto before = at();
            letSettle();
            return at() == before;
        }));
        QVERIFY2(confirm->height() == confirm->implicitHeight() && insideView(confirm, scroll),
                 qPrintable(QStringLiteral("the question at %1 to %2 in a view %3 tall, scrolled to %4 of %5")
                                .arg(confirm->mapToItem(scroll, QPointF()).y())
                                .arg(confirm->mapToItem(scroll, QPointF(0, confirm->height())).y())
                                .arg(scroll->height())
                                .arg(scroll->property("contentY").toReal())
                                .arg(scroll->property("contentHeight").toReal() - scroll->height())));
    }

    // Your server's error wraps beside Test connection, clear of the row's
    // title and help and with room enough that neither is squeezed to a
    // word or two a line, and the group's heading and the panel's say it in a
    // few words, as a cloud service's do; the Connection row says it whole.
    void yourServersErrorWrapsBesideItsButton()
    {
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        // Nothing listens on port 1.
        settings.set(QStringLiteral("speechEndpointUrl"), QStringLiteral("http://127.0.0.1:1"));
        settings.set(QStringLiteral("speechEndpointPath"), QStringLiteral("/v1/audio/transcriptions"));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        QQuickItem *panel = openServicePanel(main, navigation, QStringLiteral("servers"));
        QVERIFY(panel);
        QQuickItem *button = nullptr;
        QTRY_VERIFY((button = findItem(panel, QStringLiteral("speechEndpointTestButton"))) && button->isVisible());
        letSettle();
        clickInView(main, button);
        QQuickItem *status = findItem(panel, QStringLiteral("speechEndpointStatus"));
        QTRY_VERIFY(status->property("text").toString().startsWith(QStringLiteral("Could not reach http://127.0.0.1:1")));
        letSettle();

        // The status's box clears every word of the row's title and help.
        QQuickItem *row = schemaRow(panel, QStringLiteral("speechEndpointTest"));
        QVERIFY(row);
        const QRectF verdict = status->mapRectToScene(status->boundingRect());
        int words = 0;
        for (QList<QQuickItem *> items{row}; !items.isEmpty();) {
            QQuickItem *item = items.takeLast();
            items += item->childItems();
            const QString text = item->property("text").toString();
            if (!item->inherits("QQuickText") || !item->isVisible() || text.isEmpty() || isInside(item, QStringLiteral("speechEndpointStatus"))
                || (text != row->property("title").toString() && text != row->property("help").toString())) {
                continue;
            }
            ++words;
            // Nor is either squeezed to a word or two a line beside it.
            QVERIFY2(item->property("lineCount").toInt() <= 2, qPrintable(QStringLiteral("\"%1\" takes %2 lines").arg(text).arg(item->property("lineCount").toInt())));
            const QRectF drawn = item->mapRectToScene(QRectF(0, 0, item->property("contentWidth").toReal(), item->property("contentHeight").toReal()));
            QVERIFY2(!drawn.intersects(verdict), qPrintable(QStringLiteral("\"%1\" at %2,%3 %4x%5 runs under the verdict at %6,%7 %8x%9")
                                                                .arg(text).arg(drawn.x()).arg(drawn.y()).arg(drawn.width()).arg(drawn.height())
                                                                .arg(verdict.x()).arg(verdict.y()).arg(verdict.width()).arg(verdict.height())));
        }
        QCOMPARE(words, 2);
        // The error has a fair share of the row too.
        QVERIFY2(status->width() >= row->width() / 2, qPrintable(QStringLiteral("the verdict is %1 wide in a row %2 wide").arg(status->width()).arg(row->width())));
        if (!captureDir().isEmpty()) {
            QVERIFY(QDir().mkpath(captureDir()));
            QVERIFY(main->grabWindow().save(QDir(captureDir()).filePath(QStringLiteral("your-server-error.png"))));
        }

        const QJSValue heading = findItem(main->contentItem(), QStringLiteral("modelGroup_servers"))->property("groupState").value<QJSValue>();
        QCOMPARE(heading.property(QStringLiteral("text")).toString(), QStringLiteral("Connection failed"));
        QCOMPARE(panel->property("status").toString(), QStringLiteral("Connection failed"));
    }

    // Your server that answers without a model list reads as plain
    // information, not Connected, beside the model field to type in.
    void yourServerWithNoModelListAsksForTheModel()
    {
        test::FakeServer server;
        server.route("GET /v1/models", test::httpResponse("200 OK", "application/json", "{}"));
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        settings.set(QStringLiteral("speechEndpointUrl"), server.origin());
        settings.set(QStringLiteral("speechEndpointPath"), QStringLiteral("/v1/audio/transcriptions"));
        settings.set(QStringLiteral("speechServices"), test::serviceOrder({QStringLiteral("endpoint")}));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        auto *models = qmlEngine(main)->singletonInstance<QuickModels *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Models"));
        QVERIFY(navigation && models);
        QQuickItem *panel = openServicePanel(main, navigation, QStringLiteral("servers"));
        QVERIFY(panel);
        models->testSpeechEndpoint();
        QQuickItem *status = nullptr;
        QTRY_VERIFY((status = findItem(panel, QStringLiteral("speechEndpointStatus")))
                    && status->property("text").toString().startsWith(QStringLiteral("The server answered, but it lists no models.")));
        QCOMPARE(status->property("tone").toString(), QStringLiteral("neutral"));
        QVERIFY(findItem(panel, QStringLiteral("jobChoices_speech"))->property("open").toBool());
    }

    // A cloud service's rows draw a bar only for a measure it is rated
    // on, and only on its default model's row. Its rows share one layout
    // and one set of columns at every width: a row with no bars leaves the
    // ratings cell empty, so its languages line up with the rated row's.
    void aCloudServiceShowsOnlyTheRatingsItHas()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        QVERIFY(saveCloudKey(main, QStringLiteral("elevenlabs")));
        QVERIFY(saveCloudKey(main, QStringLiteral("groq")));
        navigation->go(QStringLiteral("models"));
        // A row's bars, as labels, or nothing for a row with none.
        const auto bars = [main](const QString &key) {
            QQuickItem *row = findItem(main->contentItem(), QStringLiteral("modelRow_model:speech/") + key);
            if (!row) return QStringList{QStringLiteral("no row")};
            QStringList labels;
            for (const QVariant &bar : row->property("entry").value<QJSValue>().property(QStringLiteral("bars")).toVariant().toList()) {
                labels.append(bar.toMap().value(QStringLiteral("label")).toString());
            }
            return labels;
        };
        QTRY_COMPARE(bars(QStringLiteral("elevenlabs/scribe_v3")), QStringList{QStringLiteral("Accuracy")});
        QCOMPARE(bars(QStringLiteral("elevenlabs/scribe_v2")), QStringList{});
        QCOMPARE(bars(QStringLiteral("groq/whisper-large-v3-turbo")), QStringList{});
        QQuickItem *rated = findItem(main->contentItem(), QStringLiteral("modelRow_model:speech/elevenlabs/scribe_v3"));
        QQuickItem *unrated = findItem(main->contentItem(), QStringLiteral("modelRow_model:speech/elevenlabs/scribe_v2"));
        QVERIFY(rated && unrated);
        const auto languagesX = [](QQuickItem *row) {
            return findItem(row, QStringLiteral("modelLanguages"))->mapToItem(row, QPointF()).x();
        };
        // At each width, once the rows have taken it.
        for (const int width : {1440, 1100, 900}) {
            const qreal before = rated->width();
            main->resize(width, main->height());
            QTRY_VERIFY(rated->width() != before && unrated->width() == rated->width());
            QCOMPARE(unrated->property("narrow").toBool(), rated->property("narrow").toBool());
            QCOMPARE(languagesX(unrated), languagesX(rated));
        }
    }

    // A cloud service sends its text after you stop, AssemblyAI's one
    // unnamed model too, so Popup says live text waits for it.
    void aCloudServiceShowsItsTextAfterYouStop()
    {
        ApplicationController controller(true);
        QuickSettings(&controller).set(QStringLiteral("speechServices"), test::serviceOrder({QStringLiteral("assemblyai")}));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        navigation->go(QStringLiteral("popup"));
        QQuickItem *row = nullptr;
        QTRY_VERIFY((row = schemaRow(main, QStringLiteral("showLiveText"))));
        QCOMPARE(row->property("note").toString(), QStringLiteral("AssemblyAI sends its text after you stop, so the popup shows it then."));
    }

    // Search finds every cloud service by name or what else people call
    // it, added or not, and opens its panel; an added one's models are
    // found under it.
    void searchFindsEachCloudService()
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
        QVERIFY(saveCloudKey(main, QStringLiteral("deepgram")));
        QMetaObject::invokeMethod(search, "open");
        QVERIFY(searchResults(search, QStringLiteral("groq")).contains(std::pair{QStringLiteral("service:groq"), QStringLiteral("Models")}));
        QVERIFY(searchResults(search, QStringLiteral("speechmatics"))
                    .contains(std::pair{QStringLiteral("service:speechmatics"), QStringLiteral("Models")}));
        // By what else people call it, before it is added.
        QVERIFY(searchResults(search, QStringLiteral("grok")).contains(std::pair{QStringLiteral("service:xai"), QStringLiteral("Models")}));
        QVERIFY(searchResults(search, QStringLiteral("microsoft"))
                    .contains(std::pair{QStringLiteral("service:azure-speech"), QStringLiteral("Models")}));
        QVERIFY(searchResults(search, QStringLiteral("nova-3-medical"))
                    .contains(std::pair{QStringLiteral("model:speech/deepgram/nova-3-medical"), QStringLiteral("Models, Deepgram")}));
        // Groq isn't added, so its models are not among Models' yet.
        for (const auto &[id, trail] : searchResults(search, QStringLiteral("whisper"))) {
            QVERIFY2(!id.startsWith(QStringLiteral("model:speech/groq")), qPrintable(id));
        }
        QMetaObject::invokeMethod(search, "close");
        QTRY_VERIFY(!search->property("visible").toBool());

        // A service and its models show its company's mark, typed for as a
        // person types.
        QVERIFY(saveCloudKey(main, QStringLiteral("xai")));
        QTest::keyClick(main, Qt::Key_K, Qt::ControlModifier);
        QTRY_VERIFY(search->property("shown").toBool());
        typeKeys(main, "grok");
        QStringList icons;
        QTRY_VERIFY([&] {
            icons.clear();
            for (const QVariant &result : search->property("results").value<QJSValue>().toVariant().toList()) {
                const QVariantMap r = result.toMap();
                if (r.value(QStringLiteral("id")).toString().contains(QStringLiteral("xai"))) {
                    icons.append(r.value(QStringLiteral("id")).toString() + u'=' + r.value(QStringLiteral("icon")).toString());
                }
            }
            return icons.size() >= 2;
        }());
        for (const QString &icon : icons) {
            QVERIFY2(icon.endsWith(QStringLiteral("=xai")), qPrintable(icons.join(u',')));
        }
        QMetaObject::invokeMethod(search, "close");

        QQuickItem *panel = openServicePanel(main, navigation, QStringLiteral("groq"));
        QVERIFY(panel);
        QCOMPARE(panel->property("title").toString(), QStringLiteral("Groq"));
        QTRY_VERIFY(findItem(panel, QStringLiteral("cloudKeyField")));
    }

    // The setup assistant's Add a service offers every cloud service, as
    // Models' does. Choosing one with no key puts it in setup's order and
    // opens its Fix sheet on the key field, where the key typed saves.
    // Welcome counts a cloud service with a saved key as a sign-in found.
    void setupAddsAnyCloudServiceWithItsKey()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showSetupAssistant(SetupAssistantPage::All);
        QQuickWindow *setup = openWindow("SetupAssistant");
        QVERIFY(setup);
        QVERIFY(QTest::qWaitForWindowExposed(setup));
        QVERIFY(saveCloudKey(setup, QStringLiteral("deepgram")));
        QTRY_VERIFY(findItem(setup->contentItem(), QStringLiteral("signInFound_deepgram")));

        const QJSValue steps = setup->property("steps").value<QJSValue>();
        for (int step = 0; step < steps.property(QStringLiteral("length")).toInt(); ++step) {
            if (steps.property(step).property(QStringLiteral("id")).toString() == QStringLiteral("transcription")) {
                setup->setProperty("step", step);
            }
        }
        QQuickItem *order = nullptr;
        QQuickItem *add = nullptr;
        QTRY_VERIFY((order = findItem(setup->contentItem(), QStringLiteral("speechServiceOrder")))
                    && (add = findItem(order, QStringLiteral("speechServiceOrderAdd"))) && add->isVisible());
        QStringList offered;
        for (const QVariant &option : add->property("options").value<QJSValue>().toVariant().toList()) {
            offered.append(option.toMap().value(QStringLiteral("id")).toString());
        }
        for (const char *id : {"assemblyai", "azure-openai", "azure-speech", "cohere", "deepgram", "deepinfra", "elevenlabs", "gemini",
                               "groq", "mistral", "openai-api", "openrouter", "speechmatics", "together", "xai"}) {
            QVERIFY2(offered.contains(QLatin1String(id)), qPrintable(offered.join(u',')));
        }

        letSettle();
        clickInView(setup, add);
        auto *menu = add->property("popup").value<QObject *>();
        QTRY_VERIFY(menu->property("opened").toBool());
        auto *list = menu->property("contentItem").value<QQuickItem *>();
        const int groq = int(offered.indexOf(QStringLiteral("groq")));
        QVERIFY(QMetaObject::invokeMethod(list, "positionViewAtIndex", Q_ARG(int, groq), Q_ARG(int, 1)));
        letSettle();
        QQuickItem *entry = nullptr;
        QVERIFY(QMetaObject::invokeMethod(list, "itemAtIndex", Q_RETURN_ARG(QQuickItem *, entry), Q_ARG(int, groq)));
        QVERIFY(entry && entry->isVisible());
        QTest::mouseClick(setup, Qt::LeftButton, Qt::NoModifier, entry->mapToScene(QPointF(entry->width() / 2, entry->height() / 2)).toPoint());

        QTRY_VERIFY(order->property("ids").toStringList().contains(QStringLiteral("groq")));
        QObject *sheet = nullptr;
        // The sheet is the order list's, beside it in ServiceOrderList.
        QTRY_VERIFY((sheet = order->parentItem()->findChild<QObject *>(QStringLiteral("fixSheet"))) && sheet->property("opened").toBool());
        QQuickItem *key = nullptr;
        QTRY_VERIFY((key = findItem(sheet->property("contentItem").value<QQuickItem *>(), QStringLiteral("cloudKeyField")))
                    && key->hasActiveFocus());
        typeKeys(setup, "gsk_test");
        QTest::keyClick(setup, Qt::Key_Return);
        QTRY_VERIFY(cloudService(setup, QStringLiteral("groq")).value(QStringLiteral("keySaved")).toBool());
        QVERIFY(order->property("ids").toStringList().contains(QStringLiteral("groq")));
    }

    void setupsServicesLinkReturnsToSetup_data()
    {
        QTest::addColumn<QString>("service");
        QTest::addColumn<QString>("link");
        QTest::addColumn<QString>("page");
        QTest::newRow("server") << QStringLiteral("endpoint") << QStringLiteral("openModels") << QStringLiteral("models");
#ifdef SPEECHER_WITH_LOCAL_SPEECH
        // No model is downloaded, so the card's own button leads there.
        QTest::newRow("this computer") << QStringLiteral("local") << QStringLiteral("openLocalModels") << QStringLiteral("models");
#endif
    }

    // The Fix sheet's way to the whole page, in setup, opens Main on it,
    // whose way back is to setup, as a link to a Settings dialog page offers
    // in the dialog; once setup closes there is nothing to go back to.
    void setupsServicesLinkReturnsToSetup()
    {
        QFETCH(QString, service);
        QFETCH(QString, link);
        QFETCH(QString, page);
        ApplicationController controller(true);
        QuickSettings(&controller).set(QStringLiteral("speechServices"), test::serviceOrder({service}));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showSetupAssistant(SetupAssistantPage::All);
        QQuickWindow *setup = openWindow("SetupAssistant");
        QVERIFY(setup);
        QVERIFY(QTest::qWaitForWindowExposed(setup));
        QVERIFY(!openWindow("Main"));
        const QJSValue steps = setup->property("steps").value<QJSValue>();
        for (int i = 0; i < steps.property(QStringLiteral("length")).toInt(); ++i) {
            if (steps.property(i).property(QStringLiteral("id")).toString() == QLatin1String("transcription")) {
                setup->setProperty("step", i);
            }
        }
        // The service's row in the step's Service Order, which can't run yet.
        QQuickItem *fix = nullptr;
        QTRY_VERIFY((fix = findItem(setup->contentItem(), QStringLiteral("fix_") + service)));
        QMetaObject::invokeMethod(fix, "clicked");
        QQuickItem *open = nullptr;
        QTRY_VERIFY((open = findItem(setup->contentItem(), link)) && open->isVisible());
        QMetaObject::invokeMethod(open, open->metaObject()->indexOfSignal("activated()") >= 0 ? "activated" : "clicked");
        QQuickWindow *main = nullptr;
        QTRY_VERIFY((main = openWindow("Main")));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        QCOMPARE(navigation->current(), page);
        QCOMPARE(navigation->returnTo(), QStringLiteral("setup"));
        QTRY_VERIFY(findItem(main->contentItem(), QStringLiteral("backLink"))
                    && findItem(main->contentItem(), QStringLiteral("backLink"))->property("text") == QStringLiteral("Back to setup"));
        navigation->goBack();
        QCOMPARE(navigation->current(), page);
        QCOMPARE(navigation->returnTo(), QString());
        QVERIFY(setup->isVisible());

        // A link to a dialog page offers the way back in the dialog.
        navigation->follow(QStringLiteral("privacy"), QStringLiteral("historyKeeps"), QStringLiteral("setup"));
        QCOMPARE(navigation->dialogPage(), QStringLiteral("privacy"));
        QCOMPARE(navigation->returnTo(), QStringLiteral("setup"));
        QQuickItem *dialog = findItem(main->contentItem(), QStringLiteral("settingsDialog"));
        QQuickItem *dialogBack = nullptr;
        QTRY_VERIFY(dialog && (dialogBack = findItem(dialog, QStringLiteral("setupBack"))) && dialogBack->isVisible());
        QCOMPARE(dialogBack->property("text").toString(), QStringLiteral("Back to setup"));
        QMetaObject::invokeMethod(dialogBack, "activated");
        QCOMPARE(navigation->returnTo(), QString());

        navigation->follow(QStringLiteral("models"), QStringLiteral("anthropicAuthMode"), QStringLiteral("setup"));
        QCOMPARE(navigation->returnTo(), QStringLiteral("setup"));
        setup->close();
        QTRY_COMPARE(navigation->returnTo(), QString());
    }

    // While text cleanup stays on Automatic, its row says which
    // source Automatic's check found.
    void signInNamesWhatAutomaticFound()
    {
        // Without a ChatGPT profile, Automatic finds the environment's key.
        const QByteArray oldKey = qgetenv("OPENAI_API_KEY");
        const auto restore = qScopeGuard([&] {
            oldKey.isNull() ? qunsetenv("OPENAI_API_KEY") : qputenv("OPENAI_API_KEY", oldKey);
        });
        qputenv("OPENAI_API_KEY", "sk-test");

        ApplicationController controller(true);
        QuickSettings settings(&controller);
        settings.set(QStringLiteral("openAiAuthMode"), QStringLiteral("auto"));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        QQuickItem *panel = openServicePanel(main, navigation, QStringLiteral("chatgpt"));
        QVERIFY(panel);
        QQuickItem *card = nullptr;
        QTRY_VERIFY((card = findItem(panel, QStringLiteral("chatgptSignIn"))));
        QQuickItem *mode = schemaRow(card, QStringLiteral("openAiAuthMode"));
        QVERIFY(mode);
        QTRY_VERIFY(mode->property("note").toString().startsWith(QStringLiteral("Using API key from the environment.")));

        // A source chosen by hand needs no line.
        settings.set(QStringLiteral("openAiAuthMode"), QStringLiteral("env"));
        QTRY_VERIFY(!mode->property("note").toString().startsWith(QStringLiteral("Using")));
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

    // Models' catalog shows each speech service's ratings on its model's
    // row, so they can be compared before one is chosen.
    void theCatalogShowsTheRatings()
    {
        ApplicationController controller(true);
        QuickSettings(&controller).set(QStringLiteral("speechServices"), test::serviceOrder({QStringLiteral("codex")}));
        HardwareProfile hardware;
        hardware.accelerator = HardwareProfile::Accelerator::IntegratedGpu;
        hardware.systemRamBytes = 16'000'000'000;
        hardware.availableRamBytes = 12'000'000'000;
        LocalSetupTestAccess::setHardware(*controller.localSetup(), hardware);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        navigation->go(QStringLiteral("models"));
        QQuickItem *row = nullptr;
        QTRY_VERIFY((row = findItem(main->contentItem(), QStringLiteral("modelRow_model:speech/claude"))));
        const QVariantList bars = row->property("entry").value<QJSValue>().toVariant().toMap().value(QStringLiteral("bars")).toList();
        QCOMPARE(bars.size(), 2);
        QCOMPARE(bars.first().toMap().value(QStringLiteral("label")).toString(), QStringLiteral("Accuracy"));
        QVERIFY(bars.first().toMap().value(QStringLiteral("value")).toDouble() > 0);
#ifdef SPEECHER_WITH_LOCAL_SPEECH
        QTRY_COMPARE(modelBadges(findItem(main->contentItem(), QStringLiteral("modelRow_model:speech/local/parakeet"))),
                     (QStringList{QStringLiteral("Recommended"), QStringLiteral("Suggested for this computer")}));
#endif
        navigation->goToRow(QStringLiteral("models"), QStringLiteral("refinementServices"));
        QTRY_COMPARE(modelBadges(findItem(main->contentItem(), QStringLiteral("modelRow_model:refinement/openai/gpt-6-luna"))),
                     QStringList{QStringLiteral("Recommended")});
    }

    // While Clean up my words is off, Models' Cleanup view says so with a
    // way to turn it on, and still shows the order and every cleanup model.
    void cleanupViewSaysWhenCleanupIsOff()
    {
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        settings.set(QStringLiteral("refinementEnabled"), false);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        navigation->goToRow(QStringLiteral("models"), QStringLiteral("refinementServices"));
        QQuickItem *view = nullptr;
        QTRY_VERIFY((view = findItem(main->contentItem(), QStringLiteral("refinementView"))));
        QQuickItem *off = findItem(view, QStringLiteral("cleanupOff"));
        QQuickItem *notice = findItem(view, QStringLiteral("cleanupOffNotice"));
        QVERIFY(off && notice);
        QTRY_VERIFY(off->property("open").toBool());
        QVERIFY(findItem(view, QStringLiteral("refinementOrderCard")));
        QVERIFY(findItem(view, QStringLiteral("modelRow_model:refinement/openai/") + settings.values()
                                   .value(QStringLiteral("refinementServices")).toList().first().toMap()
                                   .value(QStringLiteral("model")).toString()));

        QMetaObject::invokeMethod(notice, "action");
        QCOMPARE(navigation->pendingRow(), QStringLiteral("refinementEnabled"));
        settings.set(QStringLiteral("refinementEnabled"), true);
        QTRY_VERIFY(!off->property("open").toBool());
    }

    // A choice that waits for its model says so under the Order row and in
    // the sidebar's foot, and Don't switch drops it, leaving the order.
    void aWaitingChoiceSaysWhatComesNext()
    {
        ApplicationController controller(true);
        QuickSettings(&controller).set(QStringLiteral("speechServices"), test::serviceOrder({QStringLiteral("claude")}));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        QQmlEngine *engine = qmlEngine(main);
        auto *navigation = engine->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        auto *choice = engine->singletonInstance<QObject *>(QStringLiteral("Speecher.App"), QStringLiteral("ModelChoice"));
        QVERIFY(navigation && choice);
        navigation->go(QStringLiteral("models"));
        QQuickItem *next = nullptr;
        QTRY_VERIFY((next = findItem(main->contentItem(), QStringLiteral("speechNextLine"))));
        QVERIFY(QMetaObject::invokeMethod(choice, "hold", Q_ARG(QVariant, QStringLiteral("speech")), Q_ARG(QVariant, QStringLiteral("local")),
                                          Q_ARG(QVariant, QStringLiteral("parakeet")), Q_ARG(QVariant, QStringLiteral("download")),
                                          Q_ARG(QVariant, QStringLiteral("use"))));
        QTRY_VERIFY(next->property("text").toString().startsWith(QStringLiteral("Next: Parakeet")));
        QQuickItem *foot = findItem(main->contentItem(), QStringLiteral("dictationNextLine"));
        QVERIFY(foot);
        QTRY_COMPARE(foot->property("text").toString(), next->property("text").toString());

        QMetaObject::invokeMethod(next, "action");
        QTRY_COMPARE(next->property("text").toString(), QString());
        QCOMPARE(controller.settings()->snapshot().speech.services.order, QStringList{QStringLiteral("claude")});
    }

#ifdef SPEECHER_WITH_QUICK_CLEANUP
    void quickCleanupDeletionChecksTheOrderAndProfiles()
    {
        ApplicationController controller(true);
        const QString service = QStringLiteral("quickcleanup");
        const QString openai = QStringLiteral("openai");
        const QString orderRow = QStringLiteral("refinementServices");
        QuickSettings settings(&controller);
        settings.set(orderRow, test::serviceOrder({openai, service}));
        const QString folder = quickCleanupModelDirectory(controller.localModelStore()->directory());
        const auto cleanUp = qScopeGuard([&] { QDir(folder).removeRecursively(); });
        placeQuickCleanupDownload(controller);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        QQuickItem *panel = openServicePanel(main, navigation, service);
        QVERIFY(panel);
        QQuickItem *download = findItem(panel, QStringLiteral("quickCleanupDownload"));
        QQuickItem *remove = findItem(panel, QStringLiteral("quickCleanupDelete"));
        QVERIFY(download && remove);
        QVERIFY(remove->isVisible() && remove->isEnabled());
        QVERIFY(QMetaObject::invokeMethod(remove, "clicked"));
        QQuickItem *confirm = findItem(panel, QStringLiteral("quickCleanupDeleteConfirm"));
        QVERIFY(confirm && confirm->property("open").toBool());

        settings.set(orderRow, test::serviceOrder({service, openai}));
        QVERIFY(QMetaObject::invokeMethod(confirm, "confirmed"));
        QVERIFY(quickCleanupInstalled(folder));
        QVERIFY(remove->isVisible() && !remove->isEnabled());
        QVERIFY(download->property("help").toString().contains(QStringLiteral("first in the cleanup order")));

        settings.set(orderRow, test::serviceOrder({openai, service}));
        QVERIFY(controller.settings()->edit([&](AppSettings &draft) {
            draft.refinement.writingProfiles.first().refinementFirst = ServiceChoice{service};
            return true;
        }));
        QVERIFY(!remove->isEnabled());
        QVERIFY(download->property("help").toString().contains(QStringLiteral("first in a writing profile")));
        QQuickItem *row = findItem(main->contentItem(), QStringLiteral("modelRow_model:refinement/quickcleanup"));
        QVERIFY(row);
        const QVariantList menu = row->property("menuItems").value<QJSValue>().toVariant().toList();
        const auto deletion = std::find_if(menu.cbegin(), menu.cend(), [](const QVariant &entry) {
            return entry.toMap().value(QStringLiteral("id")) == QStringLiteral("delete");
        });
        QVERIFY(deletion != menu.cend());
        QVERIFY(!deletion->toMap().value(QStringLiteral("enabled"), true).toBool());
        QVERIFY(deletion->toMap().value(QStringLiteral("help")).toString().contains(QStringLiteral("first in a writing profile")));
        QVERIFY(!controller.localSetup()->removeQuickCleanup());
        QVERIFY(quickCleanupInstalled(folder));

        QVERIFY(controller.settings()->edit([](AppSettings &draft) {
            draft.refinement.writingProfiles.first().refinementFirst.reset();
            return true;
        }));
        QVERIFY(remove->isEnabled());
        QVERIFY(QMetaObject::invokeMethod(remove, "clicked"));
        QVERIFY(confirm->property("open").toBool());
        QVERIFY(QMetaObject::invokeMethod(confirm, "confirmed"));
        QVERIFY(!quickCleanupInstalled(folder));
        QCOMPARE(controller.settings()->dictationSnapshot().refinement.services.order, QStringList{openai});
    }

    void quickCleanupShowsProgressAndCancelDropsItsChoice()
    {
        ApplicationController controller(true);
        const QString service = QStringLiteral("quickcleanup");
        const QString openai = QStringLiteral("openai");
        const QString orderRow = QStringLiteral("refinementServices");
        const QString folder = quickCleanupModelDirectory(controller.localModelStore()->directory());
        const auto cleanUp = qScopeGuard([&] { QDir(folder).removeRecursively(); });
        QVERIFY(QDir(folder).removeRecursively());
        QuickSettings settings(&controller);
        settings.set(orderRow, test::serviceOrder({service, openai}));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        navigation->goToRow(QStringLiteral("models"), QStringLiteral("model:refinement/quickcleanup"));
        QQuickItem *row = nullptr;
        QTRY_VERIFY((row = findItem(main->contentItem(), QStringLiteral("modelRow_model:refinement/quickcleanup"))));
        QCOMPARE(row->property("action").toString(), QStringLiteral("cantRun"));

        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        LocalModel model = quickCleanupModel();
        model.downloadUrl = QStringLiteral("http://127.0.0.1:%1/cleanup.zip").arg(server.serverPort());
        controller.localSetup()->download(model);
        QCOMPARE(row->property("action").toString(), QStringLiteral("progress"));

        settings.set(orderRow, test::serviceOrder({openai}));
        for (const bool fromPanel : {false, true}) {
            controller.localSetup()->download(model);
            QVERIFY(QMetaObject::invokeMethod(row, "act"));
            QVERIFY(row->property("waiting").toBool());
            QQuickItem *cancel = nullptr;
            if (fromPanel) {
                QQuickItem *panel = openServicePanel(main, navigation, service);
                QVERIFY(panel);
                cancel = findItem(panel, QStringLiteral("quickCleanupCancel"));
                QVERIFY(cancel && cancel->isVisible());
            }
            // The install reaches disk before the main thread handles completion.
            placeQuickCleanupDownload(controller);
            if (cancel) {
                QVERIFY(QMetaObject::invokeMethod(cancel, "clicked"));
            } else {
                QVERIFY(QMetaObject::invokeMethod(row, "picked", Q_ARG(QVariant, QStringLiteral("cancel"))));
            }
            QVERIFY(!row->property("waiting").toBool());
            QVERIFY(!controller.localModelStore()->isDownloading(model.id));
            QCOMPARE(controller.settings()->dictationSnapshot().refinement.services.order, QStringList{openai});
            QVERIFY(QDir(folder).removeRecursively());
        }
    }

    void quickCleanupRulesAreHiddenForATranslationOnlyProfile()
    {
        ApplicationController controller(true);
        QuickSettings(&controller).set(QStringLiteral("refinementServices"), test::serviceOrder({QStringLiteral("quickcleanup")}));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        navigation->goToRow(QStringLiteral("writing"), QStringLiteral("profile:personal"));
        QQuickItem *note = nullptr;
        QTRY_VERIFY((note = findItem(main->contentItem(), QStringLiteral("quickCleanupRules"))) && note->isVisible());
        QVERIFY(controller.settings()->edit([](AppSettings &draft) {
            for (WritingProfileSettings &profile : draft.refinement.writingProfiles) {
                if (profile.profile == WritingProfile::Personal) {
                    profile.cleanupStrength = QStringLiteral("none");
                    profile.outputLanguage = QStringLiteral("Portuguese");
                }
            }
            return true;
        }));
        QTRY_VERIFY(!note->isVisible());
    }
#endif

    // A search for a refinement service's thinking lands on the cleanup
    // order on Models, which opens the Cleanup view for it.
    void searchLandsOnTheServiceOrder()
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
        const auto results = searchResults(search, QStringLiteral("thinking"));
        QVERIFY(std::any_of(results.cbegin(), results.cend(),
                            [](const auto &result) { return result.first == QStringLiteral("refinementServices"); }));
        QMetaObject::invokeMethod(search, "close");

        navigation->goToRow(QStringLiteral("models"), QStringLiteral("refinementServices"));
        QQuickItem *page = nullptr;
        QTRY_VERIFY((page = findItem(main->contentItem(), QStringLiteral("modelsPage"))));
        QTRY_COMPARE(page->property("view").toString(), QStringLiteral("refinement"));
        QQuickItem *order = nullptr;
        QTRY_VERIFY((order = findItem(main->contentItem(), QStringLiteral("refinementOrderCard"))));
        QTRY_VERIFY(order->isVisible() && order->height() > 0);
        QTRY_COMPARE(navigation->pendingRow(), QString());
    }

    // A search for a row whose section is hidden on purpose, such as the
    // Global Shortcut where the desktop gives none, leaves it hidden.
    void searchLeavesHiddenSectionsHidden()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        navigation->goToRow(QStringLiteral("shortcuts"), QStringLiteral("globalShortcut"));
        QQuickItem *row = nullptr;
        QTRY_VERIFY((row = schemaRow(main, QStringLiteral("globalShortcut"))));
        QQuickItem *page = row;
        while (page && !page->property("noShortcuts").isValid()) {
            page = page->parentItem();
        }
        QVERIFY(page);
        if (!page->property("noShortcuts").toBool()) {
            QSKIP("This desktop gives global shortcuts, so the section shows anyway");
        }
        // Past the landing's wait and any Reveal's growth.
        QTRY_COMPARE(navigation->pendingRow(), QString());
        letSettle();
        QVERIFY(!row->isVisible());
    }

    // A search for a row in a page's Advanced group, the system prompt on
    // Writing, opens the group, which is closed otherwise, and lands on
    // the row.
    void searchOpensAnAdvancedGroup_data()
    {
        QTest::addColumn<QString>("pageId");
        QTest::addColumn<QString>("rowId");
        QTest::newRow("writing") << QStringLiteral("writing") << QStringLiteral("customSystemPromptEnabled");
    }
    void searchOpensAnAdvancedGroup()
    {
        QFETCH(QString, pageId);
        QFETCH(QString, rowId);
        ApplicationController controller(true);
        // Writing shows the prompt while a service refines.
        QuickSettings(&controller).set(QStringLiteral("refinementServices"), test::serviceOrder({QStringLiteral("openai")}));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        navigation->go(pageId);
        QQuickItem *row = nullptr;
        QTRY_VERIFY((row = schemaRow(main, rowId)));
        letSettle();
        QVERIFY(!row->isVisible());

        navigation->goToRow(pageId, rowId);
        QTRY_VERIFY(row->isVisible() && row->height() > 0);
        QTRY_COMPARE(navigation->pendingRow(), QString());
    }

    // A proof keeps the text's own spacing, and closes up only the gap a
    // word left out by its mode leaves.
    void proofTextKeepsItsSpacing()
    {
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData("import Speecher.Controls\nDiffText {}\n", QUrl());
        const std::unique_ptr<QObject> diff(component.create());
        QVERIFY2(diff, qPrintable(component.errorString()));
        const auto segment = [](const char *kind, const char *text) {
            return QVariantMap{{QStringLiteral("kind"), QLatin1String(kind)}, {QStringLiteral("text"), QString::fromUtf8(text)}};
        };
        const QVariantList edit{segment("same", "Well"), segment("same", " "), segment("removed", "um"),
                                segment("same", " "), segment("same", "so"), segment("same", " "),
                                segment("removed", "anyway"), segment("same", ","), segment("same", " "),
                                segment("added", "fine"), segment("same", "  done")};
        const auto shown = [&diff, &edit](const char *mode) {
            QVariant html;
            QMetaObject::invokeMethod(diff.get(), "html", Q_RETURN_ARG(QVariant, html), Q_ARG(QVariant, edit),
                                      Q_ARG(QVariant, QLatin1String(mode)));
            QTextDocument document;
            document.setHtml(html.toString());
            return document.toPlainText();
        };
        QCOMPARE(shown("marked"), QStringLiteral("Well um so anyway, fine  done"));
        QCOMPARE(shown("spoken"), QStringLiteral("Well um so anyway, done"));
        QCOMPARE(shown("result"), QStringLiteral("Well so, fine  done"));
    }

    // Under the dictation shortcut's keys in setup's Shortcut step, that
    // clicking them changes it; with no keys, or while it listens for new
    // ones, the field itself says what to do, and what pressing them does is
    // the cards' to say. The test gives the field its keys, as a desktop may
    // pick them itself.
    void dictationShortcutSaysItCanBeChanged()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showSetupAssistant(SetupAssistantPage::All);
        QQuickWindow *setup = openWindow("SetupAssistant");
        QVERIFY(setup);
        const QJSValue info = setup->property("steps").value<QJSValue>();
        int shortcutStep = -1;
        for (int step = 0; step < info.property(QStringLiteral("length")).toInt(); ++step) {
            if (info.property(step).property(QStringLiteral("id")).toString() == QLatin1String("shortcut")) {
                shortcutStep = step;
            }
        }
        QVERIFY(shortcutStep >= 0);
        setup->setProperty("step", shortcutStep);
        QQuickItem *caption = nullptr;
        QQuickItem *recorder = nullptr;
        QTRY_VERIFY((caption = findItem(setup->contentItem(), QStringLiteral("shortcutCaption"))));
        QVERIFY((recorder = findItem(setup->contentItem(), QStringLiteral("dictationShortcut"))));
        recorder->setProperty("keys", QStringList{QStringLiteral("Ctrl"), QStringLiteral("Alt"), QStringLiteral("D")});
        QTRY_COMPARE(caption->property("text").toString(), QStringLiteral("Click to change"));
        recorder->setProperty("listening", true);
        QTRY_COMPARE(caption->property("text").toString(), QString());
        recorder->setProperty("listening", false);
        recorder->setProperty("keys", QStringList{});
        QTRY_COMPARE(caption->property("text").toString(), QString());
    }

    // A profile's card opens it in the side panel over Writing, the card
    // selected; closing the panel, by a press beside it or Escape, saves the
    // edit in progress and leaves no card selected.
    void aProfileOpensInThePanelAndClosingSavesTheEdit()
    {
        QAccessible::setActive(true);
        const auto inactive = qScopeGuard([] { QAccessible::setActive(false); });
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        // Tall enough to show the profile cards.
        main->resize(1100, 1300);
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        navigation->go(QStringLiteral("writing"));
        QQuickItem *work = nullptr;
        QTRY_VERIFY((work = findItem(main->contentItem(), QStringLiteral("profileCard_work"))));
        // Drawn, as a person sees it before pressing.
        QVERIFY(QSignalSpy(main, &QQuickWindow::frameSwapped).wait());
        QQuickItem *panel = findItem(main->contentItem(), QStringLiteral("profilePanel"));
        QVERIFY(panel);
        // No profile is open when the page loads.
        QVERIFY(!panel->property("shown").toBool());
        const auto languageOf = [&controller](const QString &id) {
            for (const WritingProfileSettings &profile : controller.settings()->snapshot().refinement.writingProfiles) {
                if (profile.profile == id) {
                    return profile.outputLanguage;
                }
            }
            return QString();
        };

        QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, work->mapToScene(QPointF(work->width() / 2, work->height() / 2)).toPoint());
        QTRY_VERIFY(panel->property("shown").toBool());
        QCOMPARE(panel->property("title").toString(), QStringLiteral("Work"));
        QVERIFY(work->property("selected").toBool());
        // The editor is built once the panel opens.
        QQuickItem *language = findItem(panel, QStringLiteral("profileLanguage"));
        QVERIFY(language);
        language->forceActiveFocus(Qt::MouseFocusReason);
        for (const char *key = "Klingon"; *key; ++key) {
            QTest::keyClick(main, *key);
        }
        // A press on the scrim, left of the panel.
        QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, panel->mapToScene(QPointF(20, panel->height() / 2)).toPoint());
        QTRY_VERIFY(!panel->property("shown").toBool());
        QCOMPARE(languageOf(QStringLiteral("work")), QStringLiteral("Klingon"));
        QVERIFY(!work->property("selected").toBool());

        QQuickItem *email = findItem(main->contentItem(), QStringLiteral("profileCard_email"));
        QVERIFY(email);
        QAccessible::queryAccessibleInterface(email)->actionInterface()->doAction(QAccessibleActionInterface::pressAction());
        QTRY_VERIFY(panel->property("shown").toBool());
        QCOMPARE(panel->property("title").toString(), QStringLiteral("Email"));
        QTRY_VERIFY(email->property("selected").toBool());
        language->forceActiveFocus(Qt::MouseFocusReason);
        for (const char *key = "Elvish"; *key; ++key) {
            QTest::keyClick(main, *key);
        }
        QTest::keyClick(main, Qt::Key_Escape);
        QTRY_VERIFY(!panel->property("shown").toBool());
        QCOMPARE(languageOf(QStringLiteral("email")), QStringLiteral("Elvish"));
        QCOMPARE(languageOf(QStringLiteral("work")), QStringLiteral("Klingon"));
    }

    // A level card turns cleanup on at that level, the default every
    // profile follows; Off turns cleanup off. A new default resets the rule
    // changes of the profiles that follow it, and the toast's Undo puts the
    // level, Off included, and those changes back.
    void levelCardsSetTheDefaultAndUndoPutsRulesBack()
    {
        ApplicationController controller(true);
        controller.settings()->edit([](AppSettings &draft) {
            for (WritingProfileSettings &profile : draft.refinement.writingProfiles) {
                if (profile.profile == WritingProfile::Work) {
                    profile.rules = {{QStringLiteral("fillers"), false}};
                }
            }
            return true;
        });
        const auto workRules = [&controller] {
            for (const WritingProfileSettings &profile : controller.settings()->snapshot().refinement.writingProfiles) {
                if (profile.profile == WritingProfile::Work) {
                    return profile.rules;
                }
            }
            return QMap<QString, bool>();
        };
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        QQmlEngine *engine = qmlEngine(main);
        auto *navigation = engine->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        auto *toaster = engine->singletonInstance<QObject *>(QStringLiteral("Speecher.Controls"), QStringLiteral("Toaster"));
        QVERIFY(navigation && toaster);
        navigation->go(QStringLiteral("writing"));
        QQuickItem *cards = nullptr;
        QTRY_VERIFY((cards = findItem(main->contentItem(), QStringLiteral("levelCards"))));
        QCOMPARE(cards->property("currentId").toString(), QStringLiteral("balanced"));
        const auto choose = [cards](const QString &id) {
            QQuickItem *card = findItem(cards, QStringLiteral("optionCard_") + id);
            QVERIFY(card);
            QVERIFY(QMetaObject::invokeMethod(card, "activated"));
        };
        QSignalSpy posted(toaster, SIGNAL(posted(QVariant)));

        choose(QStringLiteral("off"));
        QVERIFY(!controller.settings()->snapshot().refinement.enabled);
        QCOMPARE(controller.settings()->snapshot().refinement.cleanupLevel, QStringLiteral("balanced"));
        QTRY_COMPARE(cards->property("currentId").toString(), QStringLiteral("off"));
        QCOMPARE(workRules(), (QMap<QString, bool>{{QStringLiteral("fillers"), false}}));
        QCOMPARE(posted.count(), 0);

        choose(QStringLiteral("strong_polish"));
        QVERIFY(controller.settings()->snapshot().refinement.enabled);
        QCOMPARE(controller.settings()->snapshot().refinement.cleanupLevel, QStringLiteral("strong_polish"));
        QTRY_COMPARE(cards->property("currentId").toString(), QStringLiteral("strong_polish"));
        QCOMPARE(workRules(), (QMap<QString, bool>{}));
        QCOMPARE(posted.count(), 1);
        const QJSValue toast = posted.first().first().value<QJSValue>();
        QCOMPARE(toast.property("text").toString(), QStringLiteral("Cleanup level is High. 1 profile's rule changes went with the old level."));
        QCOMPARE(toast.property("actionText").toString(), QStringLiteral("Undo"));
        QVERIFY(!toast.property("action").call().isError());
        QCOMPARE(controller.settings()->snapshot().refinement.cleanupLevel, QStringLiteral("balanced"));
        QCOMPARE(workRules(), (QMap<QString, bool>{{QStringLiteral("fillers"), false}}));
        QVERIFY(!controller.settings()->snapshot().refinement.enabled);

        // A level that resets nothing says nothing.
        choose(QStringLiteral("balanced"));
        QCOMPARE(posted.count(), 1);
    }

    // A profile's Cleanup starts with "Same as Writing (<level>)", which
    // makes it follow the default again. Duplicate makes a custom copy with
    // the same choices, used by no app, and opens it; deleting it closes
    // the panel.
    void aProfileFollowsWritingOrIsDuplicated()
    {
        ApplicationController controller(true);
        controller.settings()->edit([](AppSettings &draft) {
            draft.refinement.rules = {{QStringLiteral("custom_rule_sign"), QStringLiteral("Sign off"), QStringLiteral("End with Thanks.")}};
            for (WritingProfileSettings &profile : draft.refinement.writingProfiles) {
                if (profile.profile == WritingProfile::Email) {
                    profile.cleanupStrength = QStringLiteral("strong_polish");
                    profile.tone = QStringLiteral("formal");
                    profile.outputLanguage = QStringLiteral("Spanish");
                    profile.rules = {{QStringLiteral("custom_rule_sign"), true}};
                }
            }
            return true;
        });
        const auto profile = [&controller](const QString &id) {
            for (const WritingProfileSettings &candidate : controller.settings()->snapshot().refinement.writingProfiles) {
                if (candidate.profile == id) {
                    return candidate;
                }
            }
            return WritingProfileSettings{};
        };
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        navigation->goToRow(QStringLiteral("writing"), QStringLiteral("profile:email"));
        QQuickItem *panel = nullptr;
        QTRY_VERIFY((panel = findItem(main->contentItem(), QStringLiteral("profilePanel"))) && panel->property("shown").toBool());
        QQuickItem *level = findItem(panel, QStringLiteral("profileCleanupLevel"));
        QVERIFY(level);
        QCOMPARE(level->property("currentId").toString(), QStringLiteral("strong_polish"));
        QCOMPARE(level->property("inheritedText").toString(), QStringLiteral("Same as Writing (Medium)"));
        QVERIFY(QMetaObject::invokeMethod(level, "chosen", Q_ARG(QString, QString())));
        QCOMPARE(profile(WritingProfile::Email).cleanupStrength, QString());
        QTRY_COMPARE(level->property("currentId").toString(), QString());
        QVERIFY(QMetaObject::invokeMethod(level, "chosen", Q_ARG(QString, QStringLiteral("light_cleanup"))));
        QCOMPARE(profile(WritingProfile::Email).cleanupStrength, QStringLiteral("light_cleanup"));

        const qsizetype before = controller.settings()->snapshot().refinement.writingProfiles.size();
        QVERIFY(QMetaObject::invokeMethod(findItem(panel, QStringLiteral("profileDuplicate")), "clicked"));
        const QList<WritingProfileSettings> profiles = controller.settings()->snapshot().refinement.writingProfiles;
        QCOMPARE(profiles.size(), before + 1);
        const WritingProfileSettings copy = profiles.last();
        QCOMPARE(copy.name, QStringLiteral("Email copy"));
        QCOMPARE(copy.cleanupStrength, QStringLiteral("light_cleanup"));
        QCOMPARE(copy.tone, QStringLiteral("formal"));
        QCOMPARE(copy.outputLanguage, QStringLiteral("Spanish"));
        QCOMPARE(copy.rules, (QMap<QString, bool>{{QStringLiteral("custom_rule_sign"), true}}));
        const AppsSettings apps = controller.settings()->snapshot().apps;
        QVERIFY(std::none_of(apps.types.cbegin(), apps.types.cend(), [&](const auto &type) { return type.writingProfile == copy.profile; }));
        QTRY_COMPARE(panel->property("title").toString(), QStringLiteral("Email copy"));
        QVERIFY(panel->property("shown").toBool());
        // A second copy takes the next free name.
        QVERIFY(QMetaObject::invokeMethod(findItem(panel, QStringLiteral("profileDuplicate")), "clicked"));
        QTRY_COMPARE(controller.settings()->snapshot().refinement.writingProfiles.last().name, QStringLiteral("Email copy copy"));

        // Deleting the open copy closes the panel.
        const QString second = controller.settings()->snapshot().refinement.writingProfiles.last().profile;
        QVERIFY(QMetaObject::invokeMethod(findItem(panel, QStringLiteral("profileEditor")), "deleteRequested"));
        QTRY_VERIFY(!panel->property("shown").toBool());
        const QList<WritingProfileSettings> left = controller.settings()->snapshot().refinement.writingProfiles;
        QCOMPARE(left.size(), before + 1);
        QVERIFY(std::none_of(left.cbegin(), left.cend(), [&second](const auto &kept) { return kept.profile == second; }));
    }

    // "Writes with" on an App's row saves its profile without opening the
    // row. The find field narrows the Apps by name and shows the App Types
    // that match, by name or by an app detected in them; with nothing found
    // it offers Other apps, which opens that type and says what it is for.
    // The App Types fold opens and closes on a press. A new type clears the
    // field, so its open row shows.
    void writesWithAndTheFindField()
    {
        ApplicationController controller(true);
        controller.settings()->edit([](AppSettings &draft) {
            AppEntry foo = test::idApp(QStringLiteral("org.example.Foo"));
            foo.name = QStringLiteral("Foo Editor");
            AppEntry bar = test::idApp(QStringLiteral("org.example.Bar"));
            bar.name = QStringLiteral("Bar Mail");
            draft.apps.apps = {foo, bar};
            return true;
        });
        DictationRecord seen;
        seen.appName = QStringLiteral("Wave Browser");
        seen.applicationId = QStringLiteral("org.example.Wave");
        controller.seenApps()->record(seen);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        navigation->go(QStringLiteral("writing"));
        const QString fooRow = QStringLiteral("appentry:app:org.example.Foo");
        const QString barRow = QStringLiteral("appentry:app:org.example.Bar");
        QQuickItem *foo = nullptr;
        QTRY_VERIFY((foo = findItem(main->contentItem(), fooRow)));
        QQuickItem *writesWith = findItem(foo->parentItem(), QStringLiteral("appProfile"));
        QVERIFY(writesWith);
        QVERIFY(QMetaObject::invokeMethod(writesWith, "chosen", Q_ARG(QString, QStringLiteral("email"))));
        QCOMPARE(controller.settings()->snapshot().apps.apps.first().writingProfile, std::optional(QStringLiteral("email")));
        QVERIFY(!foo->parentItem()->property("open").toBool());

        QQuickItem *find = findItem(main->contentItem(), QStringLiteral("appFind"));
        QQuickItem *fold = findItem(main->contentItem(), QStringLiteral("appTypesFold"));
        QVERIFY(find && fold);
        const auto shown = [main](const QString &name) {
            QQuickItem *item = findItem(main->contentItem(), name);
            return item && item->isVisible() && item->opacity() > 0.99 && item->height() > 0;
        };
        QTRY_VERIFY(!shown(QStringLiteral("apptype:browser")));
        find->setProperty("text", QStringLiteral("bar"));
        QTRY_VERIFY(!findItem(main->contentItem(), fooRow));
        QVERIFY(findItem(main->contentItem(), barRow));
        find->setProperty("text", QStringLiteral("brows"));
        QTRY_VERIFY(!findItem(main->contentItem(), barRow));
        QTRY_VERIFY(shown(QStringLiteral("apptype:browser")));
        QVERIFY(!findItem(main->contentItem(), QStringLiteral("apptype:terminal")));
        QQuickItem *openOther = findItem(main->contentItem(), QStringLiteral("openOtherApps"));
        QVERIFY(openOther);
        find->setProperty("text", QStringLiteral("wave"));
        QTRY_VERIFY(shown(QStringLiteral("apptype:browser")));
        letSettle();
        QVERIFY(!openOther->isVisible());

        find->setProperty("text", QStringLiteral("zzz"));
        QTRY_VERIFY(openOther->isVisible());
        QVERIFY(QMetaObject::invokeMethod(openOther, "clicked"));
        QTRY_COMPARE(find->property("text").toString(), QString());
        QQuickItem *other = nullptr;
        QTRY_VERIFY((other = findItem(main->contentItem(), QStringLiteral("apptype:general"))) && other->parentItem()->property("open").toBool());
        QCOMPARE(other->property("summary").toString(), QStringLiteral("The profile for apps Speecher doesn't recognize."));
        QTRY_VERIFY(findItem(main->contentItem(), fooRow));

        // The fold closes and opens again on a press.
        QVERIFY(QMetaObject::invokeMethod(fold, "clicked"));
        QTRY_VERIFY(!shown(QStringLiteral("apptype:general")));
        QVERIFY(QMetaObject::invokeMethod(fold, "clicked"));
        QTRY_VERIFY(shown(QStringLiteral("apptype:general")));

        find->setProperty("text", QStringLiteral("slack"));
        QVERIFY(QMetaObject::invokeMethod(findItem(main->contentItem(), QStringLiteral("newAppType")), "clicked"));
        QQuickItem *form = findItem(main->contentItem(), QStringLiteral("newAppTypeForm"));
        QVERIFY(form);
        findItem(form, QStringLiteral("newAppTypeName"))->setProperty("text", QStringLiteral("Chat"));
        QVERIFY(QMetaObject::invokeMethod(form, "saved"));
        QString chat;
        for (const AppTypeSettings &type : controller.settings()->snapshot().apps.types) {
            if (type.name == QLatin1String("Chat")) {
                chat = QStringLiteral("apptype:") + type.id;
            }
        }
        QVERIFY(!chat.isEmpty());
        QCOMPARE(find->property("text").toString(), QString());
        QTRY_VERIFY(shown(chat) && findItem(main->contentItem(), chat)->parentItem()->property("open").toBool());
    }

    // A real press on an App's or App Type's Writes with, or on its arrow,
    // opens the select and leaves the row as it was, also on a row still
    // easing in after it was added, wherever it shows; a press beside it
    // opens or closes the row.
    void writesWithTakesItsOwnPress()
    {
        ApplicationController controller(true);
        controller.settings()->edit([](AppSettings &draft) {
            AppEntry foo = test::idApp(QStringLiteral("org.example.Foo"));
            foo.name = QStringLiteral("Foo Editor");
            draft.apps.apps = {foo};
            return true;
        });
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        QQmlEngine *engine = qmlEngine(main);
        auto *navigation = engine->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        auto *apps = engine->singletonInstance<QuickApps *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Apps"));
        QVERIFY(navigation && apps);
        navigation->go(QStringLiteral("writing"));
        QQuickItem *page = nullptr;
        QTRY_VERIFY((page = findItem(main->contentItem(), QStringLiteral("writingPage"))));
        auto *scroll = page->property("flickable").value<QQuickItem *>();
        letSettle();
        const auto click = [main](QQuickItem *item, QPointF at) { QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, item->mapToScene(at).toPoint()); };
        // Whether at, in item, shows: inside every item that clips it.
        const auto shows = [](QQuickItem *item, QPointF at) {
            for (QQuickItem *clip = item; clip; clip = clip->parentItem()) {
                if (clip->clip() && !clip->contains(item->mapToItem(clip, at))) {
                    return false;
                }
            }
            return true;
        };
        // Presses rowId's select in the middle and on its arrow, then the row
        // beside it, twice. A row easing in is pressed as soon as its select
        // shows to the middle, as low as it shows; any other is scrolled to
        // first.
        const auto check = [&](const QString &rowId, bool easingIn) {
            QQuickItem *head = findItem(main->contentItem(), rowId);
            QVERIFY2(head, qPrintable(rowId));
            QQuickItem *row = head->parentItem();
            QQuickItem *select = findItem(row, QStringLiteral("appProfile"));
            QVERIFY(select);
            QPointF middle(select->width() / 2, select->height() / 2);
            if (easingIn) {
                const qreal by = head->mapToScene(QPointF()).y() - scroll->mapToScene(QPointF(0, scroll->height() / 2)).y();
                scroll->setProperty("contentY", scroll->property("contentY").toReal() + by);
                QQuickItem *list = row;
                while (list && !list->property("values").isValid()) {
                    list = list->parentItem();
                }
                QVERIFY(list);
                // What follows the list sits under its bottom, as on every
                // frame a person sees; between frames the list can have grown
                // before they move down.
                const auto laidOut = [list] {
                    const QList<QQuickItem *> siblings = list->parentItem()->childItems();
                    for (qsizetype i = siblings.indexOf(list) + 1; i < siblings.size(); ++i) {
                        if (siblings.at(i)->isVisible() && siblings.at(i)->y() < list->y() + list->height() - 0.5) {
                            return false;
                        }
                    }
                    return true;
                };
                // Pressed as soon as a frame draws its select's middle.
                for (int frame = 0; frame < 60 && (frame == 0 || !shows(select, middle) || !laidOut()); ++frame) {
                    QVERIFY(QSignalSpy(main, &QQuickWindow::frameSwapped).wait());
                }
                QVERIFY(shows(select, middle) && laidOut());
                qreal shownTo = select->height();
                for (QQuickItem *clip = select->parentItem(); clip; clip = clip->parentItem()) {
                    if (clip->clip()) {
                        shownTo = std::min(shownTo, clip->mapToItem(select, QPointF(0, clip->height())).y());
                    }
                }
                middle.setY(shownTo - 2);
                QVERIFY2(head->mapToScene(QPointF(0, head->height())).y() > list->mapToScene(QPointF(0, list->height())).y() + 1,
                         "The row added should still be easing in");
            } else {
                QMetaObject::invokeMethod(page, "reveal", Q_ARG(QVariant, QVariant::fromValue(head)));
                // There: a slow machine can take longer over the scroll than
                // any fixed wait.
                QObject *revealing = page->findChild<QObject *>(QStringLiteral("revealScroll"));
                QVERIFY(revealing);
                QTRY_VERIFY(!revealing->property("running").toBool());
                letSettle();
            }
            auto *menu = select->property("popup").value<QObject *>();
            for (const QPointF at : {middle, QPointF(select->width() - 10, select->height() / 2)}) {
                click(select, at);
                QTRY_VERIFY2(menu->property("opened").toBool(), qPrintable(rowId + QStringLiteral(": the select didn't open")));
                QVERIFY2(!row->property("open").toBool(), qPrintable(rowId + QStringLiteral(": the press on the select opened the row")));
                QTest::keyClick(main, Qt::Key_Escape);
                QTRY_VERIFY(!menu->property("visible").toBool());
            }
            letSettle();
            QVERIFY(!row->property("open").toBool());
            click(head, QPointF(head->width() / 3, head->height() / 2));
            QTRY_VERIFY2(row->property("open").toBool(), qPrintable(rowId + QStringLiteral(": a press beside the select didn't open the row")));
            click(head, QPointF(head->width() / 3, head->height() / 2));
            QTRY_VERIFY(!row->property("open").toBool());
        };

        check(QStringLiteral("appentry:app:org.example.Foo"), false);
        if (QTest::currentTestFailed()) {
            return;
        }
        const QVariantMap added = apps->add({{QStringLiteral("name"), QStringLiteral("Gedit")},
                                             {QStringLiteral("matches"), QVariantList{QVariantMap{
                                                  {QStringLiteral("kind"), QStringLiteral("id")},
                                                  {QStringLiteral("value"), QStringLiteral("org.example.Gedit")}}}}});
        const QString gedit = QStringLiteral("appentry:") + added.value(QStringLiteral("id")).toString();
        QTRY_VERIFY(findItem(main->contentItem(), gedit));
        check(gedit, true);
        if (QTest::currentTestFailed()) {
            return;
        }
        QVERIFY(QMetaObject::invokeMethod(findItem(main->contentItem(), QStringLiteral("appTypesFold")), "clicked"));
        QTRY_VERIFY(findItem(main->contentItem(), QStringLiteral("apptype:browser")));
        check(QStringLiteral("apptype:browser"), false);
    }

    // A real press on a clickable setting row's own button, Home's Fix for
    // a speech service that can't run, is the button's alone: the fix sheet
    // opens and the row doesn't follow its link to Models.
    void aButtonOnAClickableRowTakesItsOwnPress()
    {
        ApplicationController controller(true);
        QuickSettings(&controller).set(QStringLiteral("speechServices"), test::serviceOrder({QStringLiteral("codex")}));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        QCOMPARE(navigation->current(), QStringLiteral("home"));
        QQuickItem *row = nullptr;
        QTRY_VERIFY((row = findItem(main->contentItem(), QStringLiteral("readiness_speech"))));
        QQuickItem *fix = nullptr;
        QTRY_VERIFY((fix = [row] {
            QList<QQuickItem *> items{row};
            while (!items.isEmpty()) {
                QQuickItem *item = items.takeLast();
                items += item->childItems();
                if (item->isVisible() && item->property("text").toString() == QLatin1String("Fix") && item->property("size").isValid()) {
                    return item;
                }
            }
            return static_cast<QQuickItem *>(nullptr);
        }()));
        letSettle();
        QObject *sheet = main->findChild<QObject *>(QStringLiteral("fixSheet"));
        QVERIFY(sheet);
        QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, fix->mapToScene(QPointF(fix->width() / 2, fix->height() / 2)).toPoint());
        QTRY_VERIFY(sheet->property("opened").toBool());
        letSettle();
        QCOMPARE(navigation->current(), QStringLiteral("home"));
    }

    // Writing's jump bar scrolls a section up under it on a press and keeps
    // it lit until the person scrolls on; scrolling lights the section in
    // view, the last once the page ends. Scrolled past, the bar stays at the
    // top of the page.
    void writingsJumpBarFollowsTheScroll()
    {
        ApplicationController controller(true);
        // What cleanup sees shows while a service cleans up.
        QuickSettings(&controller).set(QStringLiteral("refinementServices"), test::serviceOrder({QStringLiteral("openai")}));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        navigation->go(QStringLiteral("writing"));
        QQuickItem *page = nullptr;
        QQuickItem *bar = nullptr;
        QTRY_VERIFY((page = findItem(main->contentItem(), QStringLiteral("writingPage"))) && (bar = findItem(page, QStringLiteral("jumpBar"))));
        auto *scroll = page->property("flickable").value<QQuickItem *>();
        QVERIFY(scroll);
        QCOMPARE(bar->property("labels").value<QJSValue>().property("length").toInt(), 5);
        QCOMPARE(bar->property("currentIndex").toInt(), 0);
        const auto barTop = [bar, page] { return bar->mapToItem(page, QPointF()).y(); };
        // Under the heading, once the page has laid out.
        QTRY_VERIFY(barTop() > 40);
        const qreal restingTop = barTop();
        const int width = main->width();
        const auto end = [scroll] { return scroll->property("contentHeight").toReal() - scroll->height() + scroll->property("originY").toReal(); };
        std::optional<PropertyTrace> trace;
        const auto jump = [&](int link) {
            trace.emplace(jumpWatched(page, bar));
            QVERIFY(QMetaObject::invokeMethod(bar, "picked", Q_ARG(int, link)));
        };

        jump(2);
        QCOMPARE(bar->property("currentIndex").toInt(), 2);
        QTRY_VERIFY(scroll->property("contentY").toReal() > 200);
        letSettle();
        QCOMPARE(bar->property("currentIndex").toInt(), 2);
        // Pinned at the top of the page.
        QVERIFY(barTop() < restingTop && barTop() < 20);

        // A jump to Rules leaves the page at its end. A taller window moves
        // that end up, and the page with it, and Rules stays lit: the person
        // scrolled nowhere.
        jump(3);
        letSettle();
        const qreal jumpedTo = scroll->property("contentY").toReal();
        QCOMPARE(jumpedTo, end());
        main->resize(main->width(), main->height() + 200);
        QTRY_VERIFY(scroll->property("contentY").toReal() < jumpedTo - 1);
        letSettle();
        QCOMPARE(bar->property("currentIndex").toInt(), 3);

        // A scroll that isn't a jump, as a profile's New rule makes, lights
        // where it lands. The window is short enough that the page doesn't
        // end before Rules reaches the top.
        main->resize(main->width(), 600);
        QTRY_COMPARE(main->height(), 600);
        QObject *rules = page->property("jumps").value<QJSValue>().property(3).property("target").toQObject();
        QVERIFY(rules);
        QVERIFY(QMetaObject::invokeMethod(page, "reveal", Q_ARG(QVariant, QVariant::fromValue(rules))));
        QTRY_COMPARE(bar->property("currentIndex").toInt(), 3);
        letSettle();
        QCOMPARE(bar->property("currentIndex").toInt(), 3);

        // A jump to Rules in a narrow window leaves the page going on past
        // it. Made wider, the page above Rules gets shorter by more than the
        // page went on, so its end comes up past where the jump left it and
        // the page moves up with it. Rules stays lit: the person scrolled
        // nowhere.
        main->resize(900, 600);
        QTRY_COMPARE(main->contentItem()->size(), QSizeF(900, 600));
        letSettle();
        jump(3);
        letSettle();
        const qreal narrowJump = scroll->property("contentY").toReal();
        QVERIFY2(narrowJump < end() - 1, qPrintable(QStringLiteral("Rules took the page to %1, its end").arg(narrowJump)));
        main->resize(1240, 600);
        QTRY_VERIFY2(scroll->property("contentY").toReal() < narrowJump - 1,
                     qPrintable(QStringLiteral("the page stayed at %1, its end now %2").arg(scroll->property("contentY").toReal()).arg(end())));
        letSettle();
        QCOMPARE(bar->property("currentIndex").toInt(), 3);

        // A turn of the wheel after a jump to Apps unlights it: the page
        // goes back up, Profiles in view.
        jump(2);
        letSettle();
        QCOMPARE(bar->property("currentIndex").toInt(), 2);
        const QPointF middle = page->mapToScene(QPointF(page->width() / 2, page->height() / 2));
        QWheelEvent wheel(middle, main->mapToGlobal(middle.toPoint()), QPoint(), QPoint(0, 120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase,
                          false);
        QCoreApplication::sendEvent(main, &wheel);
        QTRY_COMPARE(bar->property("currentIndex").toInt(), 1);

        // So does a real drag of the page's scroll bar.
        jump(2);
        letSettle();
        QCOMPARE(bar->property("currentIndex").toInt(), 2);
        QQuickItem *scrollBar = nullptr;
        for (QQuickItem *child : scroll->childItems()) {
            if (child->inherits("QQuickScrollBar") && child->isVisible()) {
                scrollBar = child;
            }
        }
        QVERIFY(scrollBar);
        auto *handle = scrollBar->property("contentItem").value<QQuickItem *>();
        QVERIFY(handle);
        const QPoint grip = handle->mapToScene(QPointF(handle->width() / 2, handle->height() / 2)).toPoint();
        QTest::mousePress(main, Qt::LeftButton, Qt::NoModifier, grip);
        for (int dy = 0; dy >= -20; dy -= 4) {
            QTest::mouseMove(main, grip + QPoint(0, dy));
            QTest::qWait(10);
        }
        QTest::mouseRelease(main, Qt::LeftButton, Qt::NoModifier, grip + QPoint(0, -20));
        QTRY_COMPARE(bar->property("currentIndex").toInt(), 1);

        // Back to the width the bar's resting place was measured at.
        main->resize(width, main->height());
        QTRY_COMPARE(main->contentItem()->width(), qreal(width));
        scroll->setProperty("contentY", 0);
        QTRY_COMPARE(bar->property("currentIndex").toInt(), 0);
        QTRY_COMPARE(barTop(), restingTop);
        scroll->setProperty("contentY", end());
        QTRY_COMPARE(bar->property("currentIndex").toInt(), 4);
    }

    // A page longer than the window shows its scroll bar before anything
    // scrolls it: the wheel moves the page without flicking it, which is
    // all that would bring a bar that hides at rest into view.
    void aLongPageShowsItsScrollBarAtRest()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        navigation->go(QStringLiteral("writing"));
        QQuickItem *page = nullptr;
        QTRY_VERIFY((page = findItem(main->contentItem(), QStringLiteral("writingPage"))));
        auto *scroll = page->property("flickable").value<QQuickItem *>();
        QVERIFY(scroll);
        letSettle();
        QVERIFY(scroll->property("contentHeight").toReal() > scroll->height());

        QQuickItem *scrollBar = nullptr;
        for (QQuickItem *child : scroll->childItems()) {
            if (child->inherits("QQuickScrollBar")) scrollBar = child;
        }
        QVERIFY(scrollBar && scrollBar->isVisible());
        QVERIFY(!scrollBar->property("active").toBool());
        const auto *thumb = scrollBar->property("contentItem").value<QQuickItem *>();
        QVERIFY(thumb && thumb->isVisible());
        QCOMPARE(thumb->opacity(), 1.0);
        QVERIFY(thumb->property("color").value<QColor>().alpha() > 0);
        if (qEnvironmentVariableIsSet("SPEECHER_TMP_SHOT")) main->grabWindow().save(qEnvironmentVariable("SPEECHER_TMP_SHOT"));
    }

    // The page leaving Main fades as it was drawn, its controls not dimmed
    // as disabled ones are, while a real press on one of its buttons does
    // nothing and a control focused on it gives up the keys.
    void theLeavingPageKeepsItsLookOutOfReach()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        navigation->go(QStringLiteral("models"));
        QQuickItem *button = nullptr;
        QTRY_VERIFY((button = findItem(main->contentItem(), QStringLiteral("checkAllSignIns"))));
        letSettle();
        button->forceActiveFocus();
        QVERIFY(button->hasActiveFocus());
        QSignalSpy clicked(button, SIGNAL(clicked()));
        const QPoint at = button->mapToScene(QPointF(button->width() / 2, button->height() / 2)).toPoint();

        // How dim the button got on any frame drawn while the page fades. A
        // slow machine may draw none before the page is put away.
        qreal dimmest = 1.0;
        const QMetaObject::Connection onFrame = connect(main, &QQuickWindow::frameSwapped, this, [&] {
            dimmest = qMin(dimmest, button->opacity());
        });
        const auto disconnect = qScopeGuard([&onFrame] { QObject::disconnect(onFrame); });

        // Recordings has nothing where Models' header button was.
        navigation->go(QStringLiteral("recordings"));
        QVERIFY(!button->hasActiveFocus());
        QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, at);
        // Faded, the page is put away, out of the window.
        QTRY_VERIFY(!button->window());
        QCOMPARE(dimmest, 1.0);
        QCOMPARE(clicked.count(), 0);
    }

    // Main builds a page once: going away and back shows the same page,
    // scrolled where the person left it.
    void aPageComesBackAsItWasLeft()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        navigation->go(QStringLiteral("writing"));
        QQuickItem *page = nullptr;
        QTRY_VERIFY((page = findItem(main->contentItem(), QStringLiteral("writingPage"))));
        letSettle();
        auto *scroll = page->property("flickable").value<QQuickItem *>();
        QVERIFY(scroll);
        scroll->setProperty("contentY", 400);
        QCOMPARE(scroll->property("contentY").toReal(), 400.0);

        navigation->go(QStringLiteral("models"));
        QTRY_VERIFY(!page->window());
        navigation->go(QStringLiteral("writing"));
        QCOMPARE(findItem(main->contentItem(), QStringLiteral("writingPage")), page);
        letSettle();
        QCOMPARE(scroll->property("contentY").toReal(), 400.0);
    }

    // A fix sheet or a menu open on a page goes when Main puts the page away,
    // as when the tray takes Main elsewhere, and stays shut when the page
    // comes back.
    void whatIsOpenOverAPageGoesWithIt()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        letSettle();
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QObject *sheet = main->findChild<QObject *>(QStringLiteral("fixSheet"));
        QVERIFY(navigation && sheet);
        QMetaObject::invokeMethod(sheet, "openFor", Q_ARG(QVariant, QStringLiteral("speech")), Q_ARG(QVariant, QStringLiteral("codex")));
        QTRY_VERIFY(sheet->property("opened").toBool());

        navigation->go(QStringLiteral("history"));
        QTRY_VERIFY(!sheet->property("visible").toBool());

        QQuickItem *clear = nullptr;
        QTRY_VERIFY((clear = findItem(main->contentItem(), QStringLiteral("historyClear"))));
        letSettle();
        QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, clear->mapToScene(clear->boundingRect().center()).toPoint());
        QObject *menu = nullptr;
        QTRY_VERIFY([&] {
            for (QObject *object : clear->findChildren<QObject *>()) {
                if (object->inherits("QQuickPopup") && !object->inherits("QQuickToolTip") && object->property("opened").toBool()) menu = object;
            }
            return menu != nullptr;
        }());

        navigation->go(QStringLiteral("home"));
        QTRY_VERIFY(!menu->property("visible").toBool());
        QTRY_VERIFY(!clear->window());
        navigation->go(QStringLiteral("history"));
        QTRY_VERIFY(clear->window());
        letSettle();
        QVERIFY(!menu->property("visible").toBool());
        QVERIFY(!sheet->property("visible").toBool());
    }

    // A page put away is out of the window: tests and Tab find nothing of
    // it, a real press where its button was reaches nothing, and the control
    // that had the keys on it has them no more.
    void aPutAwayPageIsOutOfReach()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        navigation->go(QStringLiteral("models"));
        QQuickItem *button = nullptr;
        QTRY_VERIFY((button = findItem(main->contentItem(), QStringLiteral("checkAllSignIns"))));
        QQuickItem *page = findItem(main->contentItem(), QStringLiteral("modelsPage"));
        QVERIFY(page);
        letSettle();
        button->forceActiveFocus();
        QSignalSpy clicked(button, SIGNAL(clicked()));
        const QPoint at = button->mapToScene(QPointF(button->width() / 2, button->height() / 2)).toPoint();

        // Recordings has nothing where Models' header button was.
        navigation->go(QStringLiteral("recordings"));
        QTRY_VERIFY(!page->window());
        letSettle();
        QVERIFY(!findItem(main->contentItem(), QStringLiteral("modelsPage")));
        QVERIFY(!findItem(main->contentItem(), QStringLiteral("checkAllSignIns")));
        QVERIFY(!button->hasActiveFocus());
        QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, at);
        QCOMPARE(clicked.count(), 0);
        for (int step = 0; step < 40; ++step) {
            QTest::keyClick(main, Qt::Key_Tab);
            QVERIFY(!page->isAncestorOf(main->activeFocusItem()));
        }
    }

    // What a page does as the person opens it comes on each visit: a row
    // asked for lands on a page built before, from the page's own landing
    // and from a SearchLanding, which puts the keys in what it opens.
    void aPendingRowLandsOnAPageAlreadyBuilt()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        const auto buildAndLeave = [navigation, main](const QString &pageId, const QString &name) {
            navigation->go(pageId);
            QQuickItem *page = findItem(main->contentItem(), name);
            letSettle();
            navigation->go(QStringLiteral("home"));
            return page;
        };

        QQuickItem *vocabulary = buildAndLeave(QStringLiteral("vocabulary"), QStringLiteral("vocabularyPage"));
        QVERIFY(vocabulary);
        QTRY_VERIFY(!vocabulary->window());
        navigation->goToRow(QStringLiteral("vocabulary"), QStringLiteral("vocabularyFor:app/app:org.kde.kate"));
        QCOMPARE(findItem(main->contentItem(), QStringLiteral("vocabularyPage")), vocabulary);
        QCOMPARE(vocabulary->property("limit").toString(), QStringLiteral("app/app:org.kde.kate"));

        QQuickItem *writing = buildAndLeave(QStringLiteral("writing"), QStringLiteral("writingPage"));
        QVERIFY(writing);
        QTRY_VERIFY(!writing->window());
        navigation->goToRow(QStringLiteral("writing"), QStringLiteral("newAppType"));
        QCOMPARE(findItem(main->contentItem(), QStringLiteral("writingPage")), writing);
        QQuickItem *form = findItem(writing, QStringLiteral("newAppTypeForm"));
        QVERIFY(form);
        QTRY_VERIFY(form->property("open").toBool());
        QTRY_VERIFY(findItem(form, QStringLiteral("newAppTypeName"))->hasActiveFocus());
    }

    // A real press on a jump bar link on the first frame that shows Writing
    // scrolls its section up under the bar, as a later press does.
    void aJumpRightAfterThePageOpensScrolls()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        letSettle();
        QQuickItem *page = nullptr;
        bool pressed = false;
        const QMetaObject::Connection onFrame = connect(main, &QQuickWindow::frameSwapped, this, [&] {
            QQuickItem *link = nullptr;
            if (pressed || !(page = findItem(main->contentItem(), QStringLiteral("writingPage")))
                || !(link = findItem(page, QStringLiteral("jumpLink_2")))) {
                return;
            }
            pressed = true;
            QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, link->mapToScene(QPointF(link->width() / 2, link->height() / 2)).toPoint());
        });
        const auto disconnect = qScopeGuard([&onFrame] { QObject::disconnect(onFrame); });
        navigation->go(QStringLiteral("writing"));
        QTRY_VERIFY(pressed);
        QQuickItem *bar = findItem(page, QStringLiteral("jumpBar"));
        QVERIFY(bar);
        QCOMPARE(bar->property("labels").value<QJSValue>().property(2).toString(), QStringLiteral("Apps"));
        QCOMPARE(bar->property("currentIndex").toInt(), 2);
        QQuickItem *find = findItem(page, QStringLiteral("appFind"));
        auto *scroll = page->property("flickable").value<QQuickItem *>();
        QVERIFY(find && scroll);
        const auto findTop = [find, page] { return find->mapToScene(QPointF()).y() - page->mapToScene(QPointF()).y(); };
        QObject *reveal = page->findChild<QObject *>(QStringLiteral("revealScroll"));
        QVERIFY(reveal);
        // The scroll there has ended and the page has laid out.
        const auto rested = [reveal] {
            QTRY_VERIFY(!reveal->property("running").toBool());
            letSettle();
            letSettle();
        };
        rested();
        const qreal jumped = findTop();

        // Back to the first section the way a person goes, by its link, and
        // once the page is there, Apps again.
        const auto press = [main, page](const QString &name) {
            QQuickItem *link = findItem(page, name);
            QVERIFY(link);
            QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, link->mapToScene(QPointF(link->width() / 2, link->height() / 2)).toPoint());
        };
        press(QStringLiteral("jumpLink_0"));
        QCOMPARE(bar->property("currentIndex").toInt(), 0);
        QTRY_VERIFY(!reveal->property("running").toBool());
        press(QStringLiteral("jumpLink_2"));
        rested();
        QVERIFY2(std::abs(findTop() - jumped) < 1, qPrintable(QStringLiteral("The first jump put Apps' find field %1 from the page's top, a later one %2")
                                                                  .arg(jumped).arg(findTop())));
    }

    // A real press on a link in the pinned jump bar, on a side panel or on
    // its scrim reaches only what was pressed: a level card scrolled under
    // it stays as it was.
    void pressesOverWritingReachNothingUnderThem()
    {
        ApplicationController controller(true);
        // So the card under each press is one a press would change.
        controller.settings()->edit([](AppSettings &draft) {
            draft.refinement.cleanupLevel = QStringLiteral("strong_polish");
            return true;
        });
        const auto cleanup = [&controller] {
            const RefinementSettings refinement = controller.settings()->snapshot().refinement;
            return std::pair(refinement.enabled, refinement.cleanupLevel);
        };
        const auto before = cleanup();
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        main->resize(1100, 900);
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        navigation->go(QStringLiteral("writing"));
        QQuickItem *page = nullptr;
        QQuickItem *bar = nullptr;
        QTRY_VERIFY((page = findItem(main->contentItem(), QStringLiteral("writingPage"))) && (bar = findItem(page, QStringLiteral("jumpBar"))));
        auto *scroll = page->property("flickable").value<QQuickItem *>();
        QQuickItem *cards = findItem(page, QStringLiteral("levelCards"));
        QQuickItem *link = findItem(bar, QStringLiteral("jumpLink_2"));
        QQuickItem *panel = findItem(page, QStringLiteral("profilePanel"));
        QObject *reveal = page->findChild<QObject *>(QStringLiteral("revealScroll"));
        QVERIFY(scroll && cards && link && panel && reveal);
        // The page at the window's new size, arrived and at rest before the
        // first press: this is about where presses go, not about a page
        // still laying out, which aJumpRightAfterThePageOpensScrolls covers.
        QTRY_COMPARE(main->contentItem()->size(), QSizeF(1100, 900));
        QTRY_VERIFY(page->y() == 0 && page->opacity() == 1);
        QTRY_VERIFY(!scroll->property("moving").toBool() && !reveal->property("running").toBool());
        // The level card under a point in the window, if it is not the
        // chosen one.
        const auto unchosenCardAt = [cards](QPointF scenePoint) -> QQuickItem * {
            for (const char *id : {"off", "light_cleanup", "balanced", "strong_polish"}) {
                QQuickItem *card = findItem(cards, QStringLiteral("optionCard_") + QLatin1String(id));
                if (card && card->contains(card->mapFromScene(scenePoint)) && !card->property("selected").toBool()) {
                    return card;
                }
            }
            return nullptr;
        };
        // The level cards scrolled up to the top, under the pinned bar.
        const auto scrollCardsTo = [&](qreal top) {
            scroll->setProperty("contentY", scroll->property("contentY").toReal() + cards->mapToItem(page, QPointF()).y() - top);
        };

        scrollCardsTo(0);
        const QPointF onLink = link->mapToScene(QPointF(link->width() / 2, link->height() / 2));
        QVERIFY(unchosenCardAt(onLink));
        std::optional<PropertyTrace> trace(std::in_place, jumpWatched(page, bar));
        QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, onLink.toPoint());
        QTRY_COMPARE(bar->property("currentIndex").toInt(), 2);
        QCOMPARE(cleanup(), before);
        // Still lit once the page settles.
        letSettle();
        QCOMPARE(bar->property("currentIndex").toInt(), 2);
        trace.reset();

        // The page still scrolls with the pointer over the pinned bar (up:
        // the jump left it at its end), and the bar leaves the page's scroll
        // bar free.
        const qreal beforeWheel = scroll->property("contentY").toReal();
        QWheelEvent wheel(onLink, main->mapToGlobal(onLink.toPoint()), QPoint(), QPoint(0, 120), Qt::NoButton, Qt::NoModifier,
                          Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(main, &wheel);
        QTRY_VERIFY(scroll->property("contentY").toReal() < beforeWheel);
        letSettle();
        QCOMPARE(cleanup(), before);
        QVERIFY(bar->parentItem()->width() < page->width());

        // On macOS CI the panel once never showed: say whether it opened and
        // closed again, and whether Writing was still the page.
        QSignalSpy panelClosed(panel, SIGNAL(closed()));
        QVERIFY(QMetaObject::invokeMethod(findItem(page, QStringLiteral("profileCard_work")), "clicked"));
        if (!QTest::qWaitFor([panel] { return panel->property("shown").toBool(); })) {
            qInfo() << "the panel never showed: closed" << panelClosed.count() << "times, selected" << page->property("selectedId").toString()
                    << "found" << !page->property("selected").isNull() << "on" << navigation->current() << "page opacity" << page->opacity();
        }
        QVERIFY(panel->property("shown").toBool());
        letSettle();
        scrollCardsTo(bar->parentItem()->height() + 10);
        const qreal cardsMiddle = cards->mapToScene(QPointF(0, cards->height() / 2)).y();
        // The panel's own padding, left of anything in it that takes a press.
        const qreal panelLeft = panel->mapToScene(QPointF(panel->width() - std::min<qreal>(520, panel->width()), 0)).x();
        const QPointF onPanel(panelLeft + 10, cardsMiddle);
        QVERIFY(unchosenCardAt(onPanel));
        QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, onPanel.toPoint());
        letSettle();
        QVERIFY(panel->property("shown").toBool());
        QCOMPARE(cleanup(), before);

        // A control in the panel that grabs its presses.
        QQuickItem *level = findItem(panel, QStringLiteral("profileCleanupLevel"));
        QVERIFY(level);
        const QPointF onLevel = level->mapToScene(QPointF(10, level->height() / 2));
        scrollCardsTo(cards->mapToItem(page, QPointF()).y() + onLevel.y() - cardsMiddle);
        QVERIFY(unchosenCardAt(onLevel));
        QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, onLevel.toPoint());
        QTRY_VERIFY(level->property("popup").value<QObject *>()->property("visible").toBool());
        QCOMPARE(cleanup(), before);
        QTest::keyClick(main, Qt::Key_Escape);
        QTRY_VERIFY(panel->property("shown").toBool());

        // A link in the panel, which only watches its presses.
        QQuickItem *usedIn = nullptr;
        const std::function<void(QQuickItem *)> findLink = [&](QQuickItem *item) {
            for (QQuickItem *child : item->childItems()) {
                if (!usedIn && child->isVisible()) {
                    if (QByteArray(child->metaObject()->className()).startsWith("TextLink")) {
                        usedIn = child;
                    }
                    findLink(child);
                }
            }
        };
        findLink(panel);
        QVERIFY(usedIn);
        const QPointF onUsedIn = usedIn->mapToScene(QPointF(10, usedIn->height() / 2));
        scrollCardsTo(cards->mapToItem(page, QPointF()).y() + onUsedIn.y() - cardsMiddle);
        QVERIFY(unchosenCardAt(onUsedIn));
        QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, onUsedIn.toPoint());
        QTRY_VERIFY(!panel->property("shown").toBool());
        QCOMPARE(cleanup(), before);

        QVERIFY(QMetaObject::invokeMethod(findItem(page, QStringLiteral("profileCard_work")), "clicked"));
        QTRY_VERIFY(panel->property("shown").toBool());
        letSettle();
        scrollCardsTo(bar->parentItem()->height() + 10);
        const QPointF onScrim(panelLeft - 20, cards->mapToScene(QPointF(0, cards->height() / 2)).y());
        QVERIFY(unchosenCardAt(onScrim));
        QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, onScrim.toPoint());
        QTRY_VERIFY(!panel->property("shown").toBool());
        QCOMPARE(cleanup(), before);
    }

    // Pasting lists the App Types and Apps with steps or keys of their own,
    // each with what it does here, and opens one in Apps with its editor
    // open.
    void pastingListsTheAppsThatPasteDifferently()
    {
        ApplicationController controller(true);
        controller.settings()->edit([](AppSettings &draft) {
            draft.apps.apps = {test::idApp(QStringLiteral("org.example.FooEditor"), std::nullopt,
                                           {DeliverySteps{.insert = false, .press = false, .keep = true}, std::nullopt}),
                               test::idApp(QStringLiteral("org.example.Steps"))};
            draft.apps.types[5].pasting.steps = DeliverySteps{.insert = true, .press = false, .keep = true};
            return true;
        });
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        navigation->go(QStringLiteral("pasting"));
        QQuickItem *app = nullptr;
        QTRY_VERIFY((app = findItem(main->contentItem(), QStringLiteral("differently_appentry:app:org.example.FooEditor"))));
        QVERIFY(findItem(main->contentItem(), QStringLiteral("differently_apptype:ai_coding")));
        QVERIFY(findItem(main->contentItem(), QStringLiteral("differently_apptype:terminal")) == nullptr || shiftKeysDiffer);
        // Following them is no different from them.
        QVERIFY(!findItem(main->contentItem(), QStringLiteral("differently_appentry:app:org.example.Steps")));
        QQuickItem *result = findItem(app, QStringLiteral("appLinkDetail"));
        QVERIFY(result);
        QCOMPARE(result->property("text").toString(), QStringLiteral("Clipboard only"));

        QMetaObject::invokeMethod(app, "clicked");
        QTRY_COMPARE(navigation->current(), QStringLiteral("writing"));
        QQuickItem *row = nullptr;
        QTRY_VERIFY((row = findItem(main->contentItem(), QStringLiteral("appentry:app:org.example.FooEditor"))));
        QTRY_COMPARE(navigation->pendingRow(), QString());
        QTRY_VERIFY(row->parentItem()->property("open").toBool());
        QCOMPARE(navigation->returnTo(), QStringLiteral("pasting"));
    }

    // A dropdown's menu is as wide as its options need, so a long "Same as
    // …" shows whole beside its check, and one with no options says why
    // rather than opening as an empty sliver.
    void dropdownsShowTheirOptionsWhole()
    {
        ApplicationController controller(true);
        controller.settings()->edit([](AppSettings &draft) {
            draft.apps.apps = {test::idApp(QStringLiteral("org.example.FooEditor"))};
            return true;
        });
        QuickSettings(&controller).set(QStringLiteral("speechServices"),
                                       test::serviceOrder({QStringLiteral("claude"), QStringLiteral("local")}));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);
        const auto popupOf = [](QQuickItem *select) { return select->property("popup").value<QObject *>(); };
        const auto rows = [](QObject *popup) {
            auto *list = popup->property("contentItem").value<QQuickItem *>();
            auto *content = list ? list->property("contentItem").value<QQuickItem *>() : nullptr;
            return content ? content->childItems() : QList<QQuickItem *>();
        };
        QQuickItem *pasting = nullptr;
        QQuickItem *model = nullptr;
        runSteps({
            {QStringLiteral("an App's Pasting menu"), [&] {
                 navigation->goToRow(QStringLiteral("writing"), QStringLiteral("appentry:app:org.example.FooEditor"));
                 QQuickItem *app = nullptr;
                 QTRY_VERIFY((app = findItem(main->contentItem(), QStringLiteral("appentry:app:org.example.FooEditor"))));
                 QTRY_VERIFY((pasting = findItem(app->parentItem(), QStringLiteral("appPasting"))));
                 QTRY_VERIFY(pasting->isVisible());
                 QVERIFY(QMetaObject::invokeMethod(popupOf(pasting), "open"));
                 QTRY_VERIFY(popupOf(pasting)->property("opened").toBool());
                 const QList<QQuickItem *> items = rows(popupOf(pasting));
                 QVERIFY(!items.isEmpty());
                 for (QQuickItem *item : items) {
                     if (!item->isVisible()) {
                         continue;
                     }
                     QVERIFY2(item->width() >= item->implicitWidth(),
                              qPrintable(QStringLiteral("%1 is cut short: %2 of %3 px")
                                             .arg(item->property("text").toString())
                                             .arg(item->width())
                                             .arg(item->implicitWidth())));
                 }
             }},
            {QStringLiteral("an App's own steps"), [&] {
                 QVERIFY(QMetaObject::invokeMethod(popupOf(pasting), "close"));
                 QMetaObject::invokeMethod(pasting, "chosen", Q_ARG(QString, QStringLiteral("own")));
                 QTRY_VERIFY(findItem(main->contentItem(), QStringLiteral("stepSwitch_press")));
             }},
            {QStringLiteral("a model's menu on Models"), [&] {
                 navigation->go(QStringLiteral("models"));
                 QQuickItem *row = nullptr;
                 QTRY_VERIFY((row = findItem(main->contentItem(), QStringLiteral("modelRow_model:speech/codex"))));
                 QTRY_VERIFY((model = findItem(row, QStringLiteral("modelMenu"))) && model->isVisible());
                 QObject *menu = nullptr;
                 QVERIFY(QMetaObject::invokeMethod(model, "clicked"));
                 QTRY_VERIFY((menu = [model]() -> QObject * {
                     for (QObject *child : model->children()) {
                         if (child->property("opened").toBool()) {
                             return child;
                         }
                     }
                     return nullptr;
                 }()));
                 const QList<QQuickItem *> items = rows(menu);
                 QVERIFY(!items.isEmpty());
                 for (QQuickItem *item : items) {
                     QVERIFY2(!item->isVisible() || item->width() >= item->implicitWidth(),
                              qPrintable(QStringLiteral("%1 is cut short").arg(item->property("text").toString())));
                 }
                 QMetaObject::invokeMethod(menu, "close");
             }},
        }, main);
    }

    // A saved App is found by its name or what it is recognized by, and the
    // result opens it on Writing.
    // Your own writing profiles and rules are found by name: a profile
    // opens in the side panel, a rule in its edit form.
    void searchFindsYourProfilesAndRules()
    {
        ApplicationController controller(true);
        controller.settings()->edit([](AppSettings &draft) {
            WritingProfileSettings lab;
            lab.profile = QStringLiteral("custom_profile_lab");
            lab.name = QStringLiteral("Lab notebook");
            draft.refinement.writingProfiles.append(lab);
            draft.refinement.rules = {{QStringLiteral("custom_rule_sign"), QStringLiteral("Sign off"), QStringLiteral("End with Thanks.")}};
            return true;
        });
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
        QCOMPARE(searchResults(search, QStringLiteral("lab notebook")).first(),
                 std::make_pair(QStringLiteral("profile:custom_profile_lab"), QStringLiteral("Writing, Writing profiles")));
        searchResults(search, QStringLiteral("lab notebook"));
        QMetaObject::invokeMethod(search, "activate", Q_ARG(QVariant, 0));
        QTRY_COMPARE(navigation->current(), QStringLiteral("writing"));
        QQuickItem *page = nullptr;
        QTRY_VERIFY((page = findItem(main->contentItem(), QStringLiteral("writingPage"))));
        QTRY_COMPARE(page->property("selectedId").toString(), QStringLiteral("custom_profile_lab"));
        QQuickItem *panel = findItem(page, QStringLiteral("profilePanel"));
        QVERIFY(panel);
        QTRY_VERIFY(panel->property("shown").toBool());
        QMetaObject::invokeMethod(panel, "close");

        QMetaObject::invokeMethod(search, "open");
        QCOMPARE(searchResults(search, QStringLiteral("sign off")).first(),
                 std::make_pair(QStringLiteral("rule:custom_rule_sign"), QStringLiteral("Writing, Your rules")));
        QMetaObject::invokeMethod(search, "activate", Q_ARG(QVariant, 0));
        QQuickItem *form = nullptr;
        QTRY_VERIFY((form = findItem(page, QStringLiteral("ruleForm"))));
        QTRY_VERIFY(form->property("open").toBool());
        QCOMPARE(form->property("editing").toString(), QStringLiteral("custom_rule_sign"));
    }

    // Deleting one of your rules takes its profiles' switches with it, and
    // the toast names that rule and puts both back where they were.
    void deletingARuleNamesItAndUndoPutsItBack()
    {
        const QList<RefinementRule> rules = {{QStringLiteral("custom_rule_first"), QStringLiteral("First"), QString()},
                                             {QStringLiteral("custom_rule_middle"), QStringLiteral("Middle"), QString()},
                                             {QStringLiteral("custom_rule_last"), QStringLiteral("Last"), QString()}};
        ApplicationController controller(true);
        controller.settings()->edit([&](AppSettings &draft) {
            for (const char *name : {"Lab", "Mail"}) {
                WritingProfileSettings profile;
                profile.profile = QStringLiteral("custom_profile_") + QLatin1String(name);
                profile.name = QLatin1String(name);
                profile.rules = {{QStringLiteral("custom_rule_middle"), true}, {QStringLiteral("custom_rule_last"), true}};
                draft.refinement.writingProfiles.append(profile);
            }
            draft.refinement.rules = rules;
            return true;
        });
        const AppSettings before = controller.settings()->snapshot();
        QCOMPARE(before.refinement.writingProfiles.last().rules.value(QStringLiteral("custom_rule_middle")), true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        QQmlEngine *engine = qmlEngine(main);
        auto *navigation = engine->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        auto *toaster = engine->singletonInstance<QObject *>(QStringLiteral("Speecher.Controls"), QStringLiteral("Toaster"));
        QVERIFY(navigation && toaster);
        navigation->go(QStringLiteral("writing"));
        // The Delete button on the row titled Middle.
        const auto deleteMiddle = [main]() -> QQuickItem * {
            QList<QQuickItem *> items{main->contentItem()};
            while (!items.isEmpty()) {
                QQuickItem *item = items.takeLast();
                items += item->childItems();
                if (item->property("tooltip") != QStringLiteral("Delete")) {
                    continue;
                }
                QQuickItem *row = item;
                while (row && !row->property("actions").isValid()) {
                    row = row->parentItem();
                }
                if (row && row->property("title") == QStringLiteral("Middle")) {
                    return item;
                }
            }
            return nullptr;
        };
        QQuickItem *button = nullptr;
        QTRY_VERIFY((button = deleteMiddle()));

        QSignalSpy posted(toaster, SIGNAL(posted(QVariant)));
        QVERIFY(QMetaObject::invokeMethod(button, "clicked"));
        QCOMPARE(posted.size(), 1);
        const QJSValue toast = posted.first().first().value<QJSValue>();
        QCOMPARE(toast.property("text").toString(), QStringLiteral("Deleted “Middle”"));
        const AppSettings deleted = controller.settings()->snapshot();
        QCOMPARE(deleted.refinement.rules, (QList<RefinementRule>{rules.at(0), rules.at(2)}));
        QCOMPARE(deleted.refinement.writingProfiles.size(), before.refinement.writingProfiles.size());
        for (qsizetype i = 0; i < deleted.refinement.writingProfiles.size(); ++i) {
            QMap<QString, bool> kept = before.refinement.writingProfiles.at(i).rules;
            kept.remove(QStringLiteral("custom_rule_middle"));
            QCOMPARE(deleted.refinement.writingProfiles.at(i).rules, kept);
        }

        QVERIFY(!toast.property("action").call().isError());
        const AppSettings restored = controller.settings()->snapshot();
        QCOMPARE(restored.refinement.rules, rules);
        QCOMPARE(restored.refinement.writingProfiles, before.refinement.writingProfiles);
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

    void searchFindsASavedAppAndOpensIt()
    {
        ApplicationController controller(true);
        controller.settings()->edit([](AppSettings &draft) {
            draft.apps.apps = {test::idApp(QStringLiteral("org.example.FooEditor"))};
            return true;
        });
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        auto *search = main->findChild<QObject *>(QStringLiteral("searchPalette"));
        QVERIFY(navigation && search);
        const QString rowId = QStringLiteral("appentry:app:org.example.FooEditor");
        QMetaObject::invokeMethod(search, "open");
        const auto results = searchResults(search, QStringLiteral("fooeditor"));
        QVERIFY(!results.isEmpty());
        QCOMPARE(results.first(), std::make_pair(rowId, QStringLiteral("Writing, Your apps")));
        // App Types are found by name too.
        QVERIFY(searchResults(search, QStringLiteral("browsers"))
                    .contains(std::pair{QStringLiteral("apptype:browser"), QStringLiteral("Writing, Your apps")}));
        // The old words still find where the settings went.
        const auto defaults = searchResults(search, QStringLiteral("unrecognized"));
        QVERIFY(std::any_of(defaults.cbegin(), defaults.cend(),
                            [](const auto &result) { return result.first == QLatin1String("otherAppsProfile"); }));
        QCOMPARE(searchResults(search, QStringLiteral("fooeditor")).first().first, rowId);
        QTest::keyClick(main, Qt::Key_Return);
        QTRY_COMPARE(navigation->current(), QStringLiteral("writing"));
        QQuickItem *row = nullptr;
        QTRY_VERIFY((row = findItem(main->contentItem(), rowId)));
        QTRY_COMPARE(navigation->pendingRow(), QString());
        QTRY_VERIFY(row->parentItem()->property("open").toBool());
        QTRY_VERIFY(row->mapToScene(QPointF(0, 0)).y() >= 0 && row->mapToScene(QPointF(0, row->height())).y() <= main->height());
    }

    // Matching by window title adds an App and opens its editor, which says
    // what it is recognized by and leaves out the type; removing it offers
    // an undo that works once the page is gone.
    void anAppAddedByTitleOpensAndRemovesWithUndo()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        QQmlEngine *engine = qmlEngine(main);
        auto *navigation = engine->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        auto *apps = engine->singletonInstance<QuickApps *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Apps"));
        auto *toaster = engine->singletonInstance<QObject *>(QStringLiteral("Speecher.Controls"), QStringLiteral("Toaster"));
        QVERIFY(navigation && apps && toaster);
        navigation->go(QStringLiteral("writing"));

        const QVariantMap added = apps->add({{QStringLiteral("name"), QStringLiteral("Gmail")},
                                             {QStringLiteral("matches"), QVariantList{QVariantMap{
                                                  {QStringLiteral("kind"), QStringLiteral("title")},
                                                  {QStringLiteral("value"), QStringLiteral("Gmail")}}}}});
        const QString id = added.value(QStringLiteral("id")).toString();
        QVERIFY2(!id.isEmpty(), qPrintable(added.value(QStringLiteral("refusal")).toString()));
        QCOMPARE(apps->add({{QStringLiteral("name"), QStringLiteral("gmail")},
                            {QStringLiteral("matches"), QVariantList{QVariantMap{{QStringLiteral("kind"), QStringLiteral("title")},
                                                                                 {QStringLiteral("value"), QStringLiteral("GMAIL")}}}}})
                     .value(QStringLiteral("refusal")),
                 QVariant(QStringLiteral("taken")));
        navigation->goToRow(QStringLiteral("writing"), QStringLiteral("appentry:") + id);
        QQuickItem *row = nullptr;
        QTRY_VERIFY((row = findItem(main->contentItem(), QStringLiteral("appentry:") + id)));
        QTRY_VERIFY(row->parentItem()->property("open").toBool());
        // Its own steps start from the ones it follows, the Pasting page's;
        // then each switch is its own, and the last one on stays on.
        QQuickItem *pasting = findItem(row->parentItem(), QStringLiteral("appPasting"));
        QVERIFY(pasting);
        QMetaObject::invokeMethod(pasting, "chosen", Q_ARG(QString, QStringLiteral("own")));
        QCOMPARE(controller.settings()->snapshot().apps.apps.first().pasting.steps, DeliverySteps{});
        for (const char *step : {"insert", "press"}) {
            QQuickItem *toggle = nullptr;
            QTRY_VERIFY((toggle = findItem(row->parentItem(), QStringLiteral("stepSwitch_") + QLatin1String(step))));
            toggle->setProperty("checked", false);
            QMetaObject::invokeMethod(toggle, "toggled");
        }
        QCOMPARE(controller.settings()->snapshot().apps.apps.first().pasting.steps,
                 (DeliverySteps{.insert = false, .press = false, .keep = true}));
        QTRY_VERIFY(!findItem(row->parentItem(), QStringLiteral("stepSwitch_keep"))->property("enabled").toBool());
        // Each of its own steps explains itself as Pasting's does.
        QQuickItem *press = schemaRow(row->parentItem(), QStringLiteral("pressPasteKeys"));
        QVERIFY(press);
        QVERIFY(press->property("help").toString().contains(QStringLiteral("Copies your words and presses")));
        QMetaObject::invokeMethod(pasting, "chosen", Q_ARG(QString, QString()));
        QCOMPARE(controller.settings()->snapshot().apps.apps.first().pasting, PastingChoice{});
        // Name and recognition can change in place, keeping the App.
        QCOMPARE(apps->update(id, {{QStringLiteral("name"), QStringLiteral("Gmail in Firefox")},
                                   {QStringLiteral("matches"), QVariantList{QVariantMap{
                                        {QStringLiteral("kind"), QStringLiteral("title")},
                                        {QStringLiteral("value"), QStringLiteral("Inbox - Gmail")}}}}}),
                 QString());
        QCOMPARE(controller.settings()->snapshot().apps.apps.first().id, id);
        QCOMPARE(controller.settings()->snapshot().apps.apps.first().matches,
                 (QList<AppMatch>{{AppMatchKind::WindowTitle, QStringLiteral("Inbox - Gmail")}}));
        QCOMPARE(apps->update(id, {{QStringLiteral("matches"), QVariantList{}}}), QStringLiteral("blank"));
        QCOMPARE(apps->update(id, {{QStringLiteral("type"), QStringLiteral("email")}}), QString());

        QSignalSpy posted(toaster, SIGNAL(posted(QVariant)));
        const int undo = apps->remove(id);
        QVERIFY(undo >= 0);
        QVERIFY(controller.settings()->snapshot().apps.apps.isEmpty());
        navigation->go(QStringLiteral("home"));
        apps->undo(undo);
        QCOMPARE(controller.settings()->snapshot().apps.apps.size(), 1);
        QCOMPARE(controller.settings()->snapshot().apps.apps.first().type, appCategoryName(AppCategory::Email));
    }

    // An App's History choice can only lower what Privacy & data keeps. Once
    // chosen, Privacy & data lists the App, and its row opens it in Apps.
    void anAppKeptOutOfHistoryShowsInPrivacyAndData()
    {
        ApplicationController controller(true);
        controller.settings()->edit([](AppSettings &draft) {
            draft.apps.apps = {test::idApp(QStringLiteral("org.example.Vault"))};
            return true;
        });
        const QString id = QStringLiteral("app:org.example.Vault");
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        QQmlEngine *engine = qmlEngine(main);
        auto *navigation = engine->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        auto *apps = engine->singletonInstance<QuickApps *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Apps"));
        QVERIFY(navigation && apps);
        QTest::ignoreMessage(QtWarningMsg, "Apps.update takes no History choice text");
        QCOMPARE(apps->update(id, {{QStringLiteral("history"), QStringLiteral("text")}}), QStringLiteral("invalid"));

        navigation->goToRow(QStringLiteral("writing"), QStringLiteral("appentry:") + id);
        QQuickItem *row = nullptr;
        QTRY_VERIFY((row = findItem(main->contentItem(), QStringLiteral("appentry:") + id)));
        QTRY_VERIFY(row->parentItem()->property("open").toBool());
        QQuickItem *history = findItem(row->parentItem(), QStringLiteral("appHistory"));
        QVERIFY(history);
        QVERIFY(QMetaObject::invokeMethod(history, "chosen", Q_ARG(QString, QStringLiteral("nothing"))));
        QCOMPARE(controller.settings()->snapshot().apps.apps.first().history, HistoryKeep::Nothing);

        navigation->go(QStringLiteral("privacy"));
        QQuickItem *listed = nullptr;
        QTRY_VERIFY((listed = findItem(main->contentItem(), QStringLiteral("leftOut_appentry:") + id)));
        QVERIFY(QMetaObject::invokeMethod(listed, "clicked"));
        QTRY_COMPARE(navigation->current(), QStringLiteral("writing"));
        QTRY_VERIFY((row = findItem(main->contentItem(), QStringLiteral("appentry:") + id)));
        QTRY_VERIFY(row->parentItem()->property("open").toBool());
        QCOMPARE(navigation->returnTo(), QStringLiteral("privacy"));
    }

    // Scanning for installed apps says when it ends, even when it finds
    // nothing more to list.
    void anAppScanSaysWhenItEnds()
    {
        ApplicationController controller(true);
        QuickApps apps(&controller);
        QSignalSpy scanning(&apps, &QuickApps::scanningChanged);
        apps.refresh();
        QVERIFY(apps.scanning());
        QTRY_VERIFY_WITH_TIMEOUT(!apps.scanning(), 10000);
        QCOMPARE(scanning.count(), 2);
    }

    // The Apps are listed first, those matched only by window title after
    // the rest, then the App Types folded into one row, which a landing on a
    // type opens. A type lists the apps Speecher puts in it that have
    // nothing of their own, and picking one gives it its own entry, open
    // among the Apps.
    void appsListAboveTheirTypes()
    {
        ApplicationController controller(true);
        controller.settings()->edit([](AppSettings &draft) {
            AppEntry mail = test::idApp(QStringLiteral("org.example.Post"));
            mail.type = appCategoryName(AppCategory::Email);
            const AppEntry gmail{QStringLiteral("app:gmail"), QStringLiteral("Gmail"), {},
                                 {{AppMatchKind::WindowTitle, QStringLiteral("Gmail")}}};
            draft.apps.apps = {gmail, mail};
            return true;
        });
        DictationRecord seen;
        seen.appName = QStringLiteral("Wave Browser");
        seen.applicationId = QStringLiteral("org.example.Wave");
        controller.seenApps()->record(seen);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"),
                                                                                QStringLiteral("Navigation"));
        navigation->goToRow(QStringLiteral("writing"), QStringLiteral("apptype:browser"));
        const auto top = [&](const QString &name) {
            QQuickItem *row = findItem(main->contentItem(), name);
            return row ? row->mapToItem(main->contentItem(), QPointF()).y() : -1.0;
        };
        // Found afresh each time: the list may make a row again as the page
        // scrolls to it.
        const auto rowOf = [&](const QString &name) {
            QQuickItem *head = findItem(main->contentItem(), name);
            return head ? head->parentItem() : nullptr;
        };
        const auto isOpen = [&](const QString &name) { return rowOf(name) && rowOf(name)->property("open").toBool(); };
        QTRY_VERIFY(top(QStringLiteral("appentry:app:org.example.Post")) >= 0);
        QVERIFY(top(QStringLiteral("appentry:app:org.example.Post")) < top(QStringLiteral("appentry:app:gmail")));
        // The fold eases open, which moves the rows after it.
        QTRY_VERIFY(top(QStringLiteral("appentry:app:gmail")) < top(QStringLiteral("appTypesFold"))
                    && top(QStringLiteral("appTypesFold")) < top(QStringLiteral("apptype:terminal"))
                    && top(QStringLiteral("apptype:terminal")) < top(QStringLiteral("apptype:browser")));

        QTRY_VERIFY(isOpen(QStringLiteral("apptype:browser")));
        QQuickItem *wave = nullptr;
        QTRY_VERIFY(rowOf(QStringLiteral("apptype:browser"))
                    && (wave = findItem(rowOf(QStringLiteral("apptype:browser")), QStringLiteral("appDetected_Wave Browser"))));
        QMetaObject::invokeMethod(wave, "clicked");
        const QList<AppEntry> apps = controller.settings()->snapshot().apps.apps;
        QCOMPARE(apps.size(), 3);
        QCOMPARE(apps.last().matches, (QList<AppMatch>{{AppMatchKind::Id, QStringLiteral("org.example.Wave")}}));
        QTRY_VERIFY(isOpen(QStringLiteral("appentry:") + apps.last().id));
        QTRY_VERIFY(top(QStringLiteral("appentry:") + apps.last().id) < top(QStringLiteral("appTypesFold")));
        QTRY_VERIFY(!findItem(main->contentItem(), QStringLiteral("appDetected_Wave Browser")));
    }

    void customAppTypesCanBeCreatedRenamedFilledAndRemoved_data() { themes(); }
    void customAppTypesCanBeCreatedRenamedFilledAndRemoved()
    {
        QFETCH(QString, theme);
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        settings.set(QStringLiteral("themeControl"), theme);
        controller.settings()->edit([](AppSettings &draft) {
            draft.apps.apps = {test::idApp(QStringLiteral("org.example.Notes"))};
            return true;
        });
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *engine = qmlEngine(main);
        auto *navigation = engine->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        auto *toaster = engine->singletonInstance<QObject *>(QStringLiteral("Speecher.Controls"), QStringLiteral("Toaster"));
        const auto rowOf = [&](const QString &name) -> QQuickItem * {
            QQuickItem *head = findItem(main->contentItem(), name);
            return head ? head->parentItem() : nullptr;
        };
        navigation->go(QStringLiteral("writing"));
        QQuickItem *button = nullptr;
        QTRY_VERIFY((button = findItem(main->contentItem(), QStringLiteral("newAppType"))));
        QVERIFY(QMetaObject::invokeMethod(button, "clicked"));
        QQuickItem *form = nullptr;
        QQuickItem *name = nullptr;
        QTRY_VERIFY((form = findItem(main->contentItem(), QStringLiteral("newAppTypeForm"))) && form->property("open").toBool());
        QTRY_VERIFY((name = findItem(form, QStringLiteral("newAppTypeName"))));
        name->setProperty("text", QStringLiteral("Projects"));
        if (!captureDir().isEmpty()) capture(main, 0, QStringLiteral("new-app-type"));
        QVERIFY(QMetaObject::invokeMethod(form, "saved"));
        QCOMPARE(controller.settings()->snapshot().apps.types.size(), 8);
        const QString id = controller.settings()->snapshot().apps.types.at(6).id;
        const QString typeRow = QStringLiteral("apptype:") + id;
        QTRY_VERIFY(rowOf(typeRow) && rowOf(typeRow)->property("open").toBool());
        QVERIFY(!form->property("open").toBool());
        QTRY_VERIFY(rowOf(typeRow) && (name = findItem(rowOf(typeRow), QStringLiteral("appTypeName"))));
        name->setProperty("text", QStringLiteral("My projects"));
        QVERIFY(QMetaObject::invokeMethod(name, "editingFinished"));
        QTRY_COMPARE(appTypeSettings(controller.settings()->snapshot().apps, id).name, QStringLiteral("My projects"));
        const QString appRow = QStringLiteral("appentry:app:org.example.Notes");
        navigation->goToRow(QStringLiteral("writing"), appRow);
        QTRY_VERIFY(rowOf(appRow) && rowOf(appRow)->property("open").toBool());
        QQuickItem *select = nullptr;
        QTRY_VERIFY(rowOf(appRow) && (select = findItem(rowOf(appRow), QStringLiteral("appType"))));
        const QVariantList choices = select->property("choices").value<QJSValue>().toVariant().toList();
        QVERIFY(std::any_of(choices.cbegin(), choices.cend(), [&](const QVariant &value) {
            return value.toMap().value(QStringLiteral("id")) == id
                && value.toMap().value(QStringLiteral("label")) == QStringLiteral("My projects");
        }));
        QVERIFY(QMetaObject::invokeMethod(select, "chosen", Q_ARG(QString, id)));
        QTRY_COMPARE(controller.settings()->snapshot().apps.apps.first().type, id);
        // Its row names its type.
        QTRY_VERIFY(findItem(main->contentItem(), appRow)->property("summary").toString().startsWith(QStringLiteral("My projects")));
        navigation->goToRow(QStringLiteral("writing"), typeRow);
        QTRY_VERIFY(rowOf(typeRow) && rowOf(typeRow)->property("open").toBool());
        const QString terminalNote = QStringLiteral("Apps in a terminal paste like Terminals");
        QVERIFY(rowHelp(rowOf(typeRow), terminalNote).isEmpty());
        // A catalog terminal keeps the note even in a custom type, on
        // platforms where Terminals have no default paste keys too.
        controller.settings()->edit([&id](AppSettings &draft) {
            AppEntry terminal = test::idApp(QStringLiteral("org.kde.konsole"));
            terminal.type = id;
            draft.apps.apps.append(terminal);
            draft.apps.types.first().pasting.steps = DeliverySteps{false, false, true};
            return true;
        });
        QTRY_VERIFY(rowOf(typeRow) && !rowHelp(rowOf(typeRow), terminalNote).isEmpty());
        if (!captureDir().isEmpty()) capture(main, 1, QStringLiteral("custom-app-type"));
        QTRY_VERIFY(rowOf(typeRow) && (button = findItem(rowOf(typeRow), QStringLiteral("appRemove"))));
        QSignalSpy posted(toaster, SIGNAL(posted(QVariant)));
        QVERIFY(QMetaObject::invokeMethod(button, "clicked"));
        QTRY_VERIFY(!controller.settings()->snapshot().apps.apps.first().type);
        QCOMPARE(controller.settings()->snapshot().apps.types.size(), 7);
        QCOMPARE(posted.count(), 1);
        const QJSValue toast = posted.first().first().value<QJSValue>();
        QCOMPARE(toast.property(QStringLiteral("actionText")).toString(), QStringLiteral("Undo"));
        QJSValue undo = toast.property(QStringLiteral("action"));
        QVERIFY(undo.isCallable());
        QVERIFY(!undo.call().isError());
        QTRY_COMPARE(controller.settings()->snapshot().apps.apps.first().type, id);
        QCOMPARE(appTypeSettings(controller.settings()->snapshot().apps, id).name, QStringLiteral("My projects"));
    }

    // Typing in an App's match field keeps every character, the cursor
    // staying in the field.
    void typingAnAppsMatchKeepsEveryCharacter()
    {
        ApplicationController controller(true);
        controller.settings()->edit([](AppSettings &draft) {
            draft.apps.apps = {test::idApp(QStringLiteral("org.example.Vault"))};
            return true;
        });
        const QString id = QStringLiteral("app:org.example.Vault");
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        main->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"),
                                                                                QStringLiteral("Navigation"));
        navigation->goToRow(QStringLiteral("writing"), QStringLiteral("appentry:") + id);
        QQuickItem *row = nullptr;
        QTRY_VERIFY((row = findItem(main->contentItem(), QStringLiteral("appentry:") + id)));
        QTRY_VERIFY(row->parentItem()->property("open").toBool());
        QVERIFY(QMetaObject::invokeMethod(findItem(row->parentItem(), QStringLiteral("appEditMatching")), "clicked"));
        QPointer<QQuickItem> field;
        QTRY_VERIFY((field = findItem(row->parentItem(), QStringLiteral("appMatchValue_0"))));
        field->forceActiveFocus();
        QTRY_VERIFY(field->hasActiveFocus());
        QTest::keyClick(main, Qt::Key_End);
        for (const char key : QByteArrayLiteral(".Beta")) {
            QTest::keyClick(main, key);
        }
        QTest::qWait(50);
        QVERIFY(field);
        QCOMPARE(field->property("text").toString(), QStringLiteral("org.example.Vault.Beta"));
        // Removing the row takes it without a stale read of the list.
        QQuickItem *editor = field;
        while (!editor->property("draftMatches").isValid()) {
            editor = editor->parentItem();
        }
        editor->setProperty("draftMatches", QVariantList{});
        QTRY_VERIFY(!findItem(row->parentItem(), QStringLiteral("appMatchValue_0")));
    }

    // Choosing to keep less asks about the text kept; choosing something
    // else before answering drops the question, so its answer can't save
    // the first choice.
    void aNewKeepChoiceDropsTheQuestion()
    {
        ApplicationController controller(true);
        controller.history()->clear({}, {}, true);
        controller.settings()->edit([](AppSettings &draft) {
            draft.history.keeps = HistoryKeep::Text;
            return true;
        });
        controller.history()->add(keptDictation(QStringLiteral("Kept words.")));
        const auto forget = qScopeGuard([&controller] { controller.history()->clear({}, {}, true); });
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"))
            ->go(QStringLiteral("privacy"));
        QQuickItem *page = nullptr;
        QQuickItem *keeps = nullptr;
        QTRY_VERIFY((page = findItem(main->contentItem(), QStringLiteral("privacyPage"))));
        QTRY_VERIFY((keeps = findItem(page, QStringLiteral("historyKeeps"))));

        QVERIFY(QMetaObject::invokeMethod(keeps, "activated", Q_ARG(QString, QStringLiteral("stats"))));
        QCOMPARE(page->property("_lowerTo").toString(), QStringLiteral("stats"));
        QVERIFY(QMetaObject::invokeMethod(keeps, "activated", Q_ARG(QString, QStringLiteral("audio"))));
        QCOMPARE(page->property("_lowerTo").toString(), QString());
        QCOMPARE(controller.settings()->snapshot().history.keeps, HistoryKeep::Audio);
    }

    // A batch's own Spoken Language shows as chosen, not the one it would
    // inherit.
    void aBatchShowsItsOwnLanguage()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        QQmlEngine *engine = qmlEngine(main);
        engine->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"))
            ->go(QStringLiteral("transcribe"));
        QQuickItem *language = nullptr;
        QTRY_VERIFY((language = findItem(main->contentItem(), QStringLiteral("batchLanguage"))));
        QCOMPARE(language->property("shownId").toString(), QStringLiteral("en"));
        QObject *transcription = engine->singletonInstance<QObject *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Transcription"));
        QVERIFY(QMetaObject::invokeMethod(transcription, "setOption", Q_ARG(QString, QStringLiteral("language")),
                                          Q_ARG(QVariant, QStringLiteral("fr"))));
        QCOMPARE(language->property("shownId").toString(), QStringLiteral("fr"));
    }

    // A batch's services, where it keeps the settings' own, name the view
    // of Models whose order they come from. The run's editor sits in a fold
    // and is built only once the fold opens.
    void aBatchNamesWhereItsServicesComeFrom()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"))
            ->go(QStringLiteral("transcribe"));
        QTRY_VERIFY(findItem(main->contentItem(), QStringLiteral("runProfile")));
        QQuickItem *runWith = nullptr;
        for (QList<QQuickItem *> items{main->contentItem()}; !items.isEmpty();) {
            QQuickItem *item = items.takeLast();
            items += item->childItems();
            runWith = item->property("changesOpen").isValid() ? item : runWith;
        }
        QVERIFY(runWith);
        QVERIFY(!runWith->property("changesOpen").toBool());
        QVERIFY(!findItem(main->contentItem(), QStringLiteral("runEditor")));
        QVERIFY(QMetaObject::invokeMethod(runWith, "openChanges"));
        QQuickItem *editor = nullptr;
        QTRY_VERIFY((editor = findItem(main->contentItem(), QStringLiteral("runEditor"))));
        QCOMPARE(editor->property("speechPlace").toString(), QStringLiteral("Speech to text"));
        QCOMPARE(editor->property("refinementPlace").toString(), QStringLiteral("Cleanup"));
    }

    // Recordings' help names each speech service once: as able to record
    // calls, or not.
    void recordingsNamesEachServiceOnce()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"))
            ->go(QStringLiteral("recordings"));
        QString help;
        QTRY_VERIFY(!(help = rowHelp(main->contentItem(), QStringLiteral(" can record calls."))).isEmpty());
        QVERIFY2(help.count(QLatin1String("GPT Live Transcribe")) == 1, qPrintable(help));
        QVERIFY2(help.count(QLatin1String("ChatGPT")) == 1, qPrintable(help));
    }

    // Ctrl+F has one owner: it goes to History's search, or its reader's
    // Find while a recording is open there, and opens the search palette on
    // a page without one. Search History for … closes the reader.
    void findGoesToThePagesSearchOrThePalette()
    {
        ApplicationController controller(true);
        controller.history()->clear({}, {}, true);
        forgetRecordings(controller);
        const auto forget = qScopeGuard([&controller] {
            controller.history()->clear({}, {}, true);
            forgetRecordings(controller);
        });
        controller.history()->add(keptDictation(QStringLiteral("Book the board room.")));
        HistoryEntry meeting;
        meeting.kind = HistoryKind::Recording;
        meeting.startedAt = QDateTime::currentDateTime().addDays(-1);
        meeting.kept = HistoryKeep::Text;
        meeting.outcome = HistoryOutcome::Complete;
        const qint64 meetingId = controller.history()->add(meeting);
        controller.history()->appendLine(meetingId, {4000, QStringLiteral("me"), QStringLiteral("Can everyone see the board?")});
        controller.history()->finishRecording(meetingId, meeting.startedAt.addSecs(60), 60 * 1000, {}, {});
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        main->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"),
                                                                                QStringLiteral("Navigation"));
        auto *palette = main->findChild<QObject *>(QStringLiteral("searchPalette"));
        QVERIFY(palette);
        const auto find = [main] {
            main->contentItem()->forceActiveFocus();
            QTest::keyClick(main, Qt::Key_F, Qt::ControlModifier);
        };

        navigation->go(QStringLiteral("history"));
        QQuickItem *search = nullptr;
        QTRY_VERIFY((search = findItem(main->contentItem(), QStringLiteral("historySearch"))));
        find();
        QTRY_VERIFY(search->hasActiveFocus());

        navigation->goToRow(QStringLiteral("history"), QStringLiteral("recording:") + QString::number(meetingId));
        QQuickItem *reader = nullptr;
        QTRY_VERIFY((reader = findItem(main->contentItem(), QStringLiteral("transcriptFind"))) && reader->isVisible());
        find();
        QTRY_VERIFY(reader->hasActiveFocus());

        navigation->goToRow(QStringLiteral("history"), QStringLiteral("historyFind:board"));
        QQuickItem *page = search;
        while (!page->property("readingId").isValid()) {
            page = page->parentItem();
        }
        QCOMPARE(page->property("readingId").toInt(), 0);
        QCOMPARE(search->property("text").toString(), QStringLiteral("board"));

        navigation->go(QStringLiteral("general"));
        QVERIFY(!palette->property("shown").toBool());
        find();
        QTRY_VERIFY(palette->property("shown").toBool());
    }

    // Refine again in a reader that moves to another entry starts over, so
    // Keep this can't save one entry's refined text into the next; the same
    // entry read again, as History refreshes, keeps what it has.
    void refineAgainStartsOverForAnotherEntry()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QQmlComponent component(qmlEngine(main), QUrl(QStringLiteral("qrc:/qt/qml/Speecher/App/pages/history/RefineAgain.qml")));
        const auto entry = [](qint64 id) { return QVariantMap{{QStringLiteral("id"), id}, {QStringLiteral("profile"), QString()}}; };
        const std::unique_ptr<QObject> again(component.createWithInitialProperties({{QStringLiteral("entry"), entry(1)}}));
        QVERIFY2(again, qPrintable(component.errorString()));
        again->setProperty("refinedText", QStringLiteral("refined first"));
        again->setProperty("refining", true);
        again->setProperty("failed", true);

        again->setProperty("entry", entry(1));
        QCOMPARE(again->property("refinedText").toString(), QStringLiteral("refined first"));

        again->setProperty("entry", entry(2));
        QVERIFY(again->property("refinedText").toString().isEmpty());
        QVERIFY(!again->property("refining").toBool());
        QVERIFY(!again->property("failed").toBool());
    }

    // While History keeps text, search ends with Search History for the
    // words, which opens History with them searched; keeping only stats, it
    // doesn't offer it.
    void searchOffersHistoryWhileItKeepsText()
    {
        ApplicationController controller(true);
        // Existing text stays searchable even after switching to stats.
        controller.history()->clear({}, {}, true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        QQmlEngine *engine = qmlEngine(main);
        auto *navigation = engine->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        auto *settings = engine->singletonInstance<QuickSettings *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Settings"));
        auto *search = main->findChild<QObject *>(QStringLiteral("searchPalette"));
        QVERIFY(navigation && settings && search);
        const auto offered = [search] {
            const auto results = searchResults(search, QStringLiteral("quarterly deck"));
            return !results.isEmpty() && results.last() == std::pair{QStringLiteral("historyFind:quarterly deck"), QStringLiteral("History")};
        };
        settings->set(QStringLiteral("historyKeeps"), QStringLiteral("stats"));
        QMetaObject::invokeMethod(search, "open");
        QVERIFY(!offered());
        settings->set(QStringLiteral("historyKeeps"), QStringLiteral("text"));
        QVERIFY(offered());

        const int last = int(search->property("results").value<QJSValue>().property(QStringLiteral("length")).toInt()) - 1;
        QMetaObject::invokeMethod(search, "activate", Q_ARG(QVariant, last));
        QTRY_COMPARE(navigation->current(), QStringLiteral("history"));
        QQuickItem *field = nullptr;
        QTRY_VERIFY((field = findItem(main->contentItem(), QStringLiteral("historySearch"))));
        QTRY_COMPARE(field->property("text").toString(), QStringLiteral("quarterly deck"));
        QCOMPARE(navigation->pendingRow(), QString());
    }

    // History and Vocabulary reuse a row that scrolled away for another
    // entry. A real press on such a row, or on its action, acts on the
    // entry it shows now, never on the one it showed before.
    void reusedRowsActOnTheEntryTheyShow()
    {
        qputenv("SPEECHER_INSIGHTS_TODAY", "2026-11-08");
        const auto unpin = qScopeGuard([] { qunsetenv("SPEECHER_INSIGHTS_TODAY"); });
        ApplicationController controller(true);
        QVERIFY(seedLongLists(controller, QDateTime(QDate(2026, 11, 8), QTime(9, 0))));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"),
                                                                                QStringLiteral("Navigation"));
        QVERIFY(navigation);

        // The rows built under the page, by what their objectName starts with.
        const auto rows = [main](const QString &prefix) {
            QList<QQuickItem *> found;
            for (QList<QQuickItem *> items{main->contentItem()}; !items.isEmpty();) {
                QQuickItem *item = items.takeLast();
                items += item->childItems();
                if (item->isVisible() && item->objectName().startsWith(prefix)) {
                    found.append(item);
                }
            }
            return found;
        };
        // Opens the page, scrolls it in steps until a row built for an entry
        // near the top, so reused, shows in the middle of the view, and
        // returns that row. How many steps that takes depends on how many
        // rows the view's height holds. Without one before the list ends,
        // missed says what the page showed.
        QString missed;
        const auto reusedRow = [&](const QString &pageId, const QString &prefix) -> QQuickItem * {
            navigation->go(pageId);
            // Once the page it left, and its scroll view, are gone.
            QQuickItem *view = nullptr;
            if (!QTest::qWaitFor([&] {
                    const QList<QQuickItem *> views = rows(QStringLiteral("pageScroll"));
                    view = views.size() == 1 ? views.first() : nullptr;
                    return view && !rows(prefix).isEmpty();
                })) {
                missed = QStringLiteral("%1 scroll views, %2 rows").arg(rows(QStringLiteral("pageScroll")).size()).arg(rows(prefix).size());
                return nullptr;
            }
            letSettle();
            QHash<QQuickItem *, QString> first;
            for (QQuickItem *row : rows(prefix)) {
                first.insert(row, row->objectName());
            }
            const auto reusedInMiddle = [&]() -> QQuickItem * {
                for (QQuickItem *row : rows(prefix)) {
                    const qreal middle = row->mapToItem(view, QPointF(0, row->height() / 2)).y();
                    if (first.contains(row) && first.value(row) != row->objectName() && middle > 120
                        && middle < view->height() - 120) {
                        return row;
                    }
                }
                return nullptr;
            };
            const auto end = [view] {
                return view->property("originY").toReal() + view->property("contentHeight").toReal() - view->height();
            };
            int step = 0;
            for (; step < 100 && view->property("contentY").toReal() < end(); ++step) {
                view->setProperty("contentY", std::min(end(), view->property("contentY").toReal() + view->height() * 0.8));
                QTest::qWait(50);
                if (reusedInMiddle()) {
                    letSettle();
                    if (QQuickItem *row = reusedInMiddle()) {
                        return row;
                    }
                }
            }
            missed = QStringLiteral("%1 after %2 steps: view height %3, contentY %4, contentHeight %5; rows, as built > now @ middle:")
                         .arg(step < 100 ? QStringLiteral("the list ended") : QStringLiteral("still scrolling"))
                         .arg(step)
                         .arg(view->height())
                         .arg(view->property("contentY").toReal())
                         .arg(view->property("contentHeight").toReal());
            for (QQuickItem *row : rows(prefix)) {
                const qreal middle = row->mapToItem(view, QPointF(0, row->height() / 2)).y();
                missed += QStringLiteral(" %1 > %2 @ %3").arg(first.value(row, QStringLiteral("new")), row->objectName()).arg(middle);
            }
            return nullptr;
        };

        QQuickItem *row = reusedRow(QStringLiteral("history"), QStringLiteral("historyRow_"));
        QVERIFY2(row, qPrintable(missed));
        const qint64 id = row->objectName().sliced(QStringLiteral("historyRow_").size()).toLongLong();
        const QString text = controller.history()->entry(id)->text.value_or(QString());
        QVERIFY(text.startsWith(u"note "));
        // Its Copy copies the words it shows.
        QQuickItem *copy = nullptr;
        for (QList<QQuickItem *> items{row}; !items.isEmpty() && !copy;) {
            QQuickItem *item = items.takeLast();
            items += item->childItems();
            copy = item->property("tooltip") == QStringLiteral("Copy") && item->isVisible() ? item : nullptr;
        }
        QVERIFY(copy);
        QGuiApplication::clipboard()->clear();
        const QPoint onCopy = copy->mapToScene(copy->boundingRect().center()).toPoint();
        QTest::mouseMove(main, onCopy);
        QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, onCopy);
        QTRY_COMPARE(QGuiApplication::clipboard()->text(), text);
        // A press on it opens the entry it shows.
        QQuickItem *page = findItem(main->contentItem(), QStringLiteral("pageScroll"))->parentItem();
        QVERIFY(page);
        const QPoint onRow = row->mapToScene(QPointF(row->width() * 0.3, row->height() / 2)).toPoint();
        QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, onRow);
        QTRY_COMPARE(page->property("openId").toLongLong(), id);

        row = reusedRow(QStringLiteral("vocabulary"), QStringLiteral("vocab:"));
        QVERIFY2(row, qPrintable(missed));
        const QString entryId = row->objectName().sliced(QStringLiteral("vocab:").size());
        // A press on it edits the entry it shows.
        QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier,
                          row->mapToScene(QPointF(row->width() * 0.3, row->height() / 2)).toPoint());
        QQuickItem *editor = findItem(main->contentItem(), QStringLiteral("vocabularyEditor"));
        QVERIFY(editor);
        QTRY_COMPARE(editor->property("entry").toMap().value(QStringLiteral("id")).toString(), entryId);
        QVERIFY(editor->property("entry").toMap().value(QStringLiteral("term")).toString().startsWith(u"Term "));
    }

    // A row's control that holds keyboard focus keeps it while the wheel
    // scrolls the row far out of view, and a key then acts on the entry it
    // focused, again after the next scroll, never on another entry the list
    // shows in that row. When the focused entry goes, focus goes to a row
    // the list holds, or off the rows. After every step no row the list
    // keeps to reuse, or holds for no entry, has focus.
    void aFocusedRowKeepsItsEntryWhileItScrollsAway()
    {
        QTemporaryDir audio;
        QVERIFY(audio.isValid());
        ApplicationController controller(true);
        QVERIFY(seedLongLists(controller, QDateTime::currentDateTime(), audio.path()));
        // Returning from far down the list crosses rows of different heights.
        HistoryQuery nearby;
        nearby.limit = 11;
        const auto entries = controller.history()->search(nearby);
        QCOMPARE(entries.size(), nearby.limit);
        for (const HistoryHit &hit : entries.sliced(2)) {
            const QString longerText = hit.entry.text.value() + QStringLiteral(" a few more words to wrap").repeated(15);
            QVERIFY(controller.history()->setText(hit.entry.id, longerText));
        }
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        QQmlEngine *engine = qmlEngine(main);
        auto *navigation = engine->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        auto *history = engine->singletonInstance<QuickHistory *>(QStringLiteral("Speecher.Backend"), QStringLiteral("History"));
        QVERIFY(navigation && history);

        // The row item is in, by its objectName's prefix.
        const auto rowOf = [](QQuickItem *item, const QString &prefix) {
            while (item && !item->objectName().startsWith(prefix)) {
                item = item->parentItem();
            }
            return item;
        };
        // What breaks the rule for focus on view's rows at step, or nothing:
        // what holds focus is in no row, or in a row the list holds for the
        // entry it shows, its current row or a row in view. A row the list
        // keeps to reuse stays where it was, unseen, with the index it had.
        const auto focusBreak = [main](QQuickItem *view, const QString &step) -> QString {
            QTest::qWait(50);
            QQuickItem *focused = main->activeFocusItem();
            if (!focused) {
                return step + QStringLiteral(": nothing has focus");
            }
            const auto *rows = view->property("contentItem").value<QQuickItem *>();
            QQuickItem *row = focused;
            while (row && row->parentItem() != rows) {
                row = row->parentItem();
            }
            if (!row || row == view->property("headerItem").value<QQuickItem *>()) {
                return {};
            }
            QQuickItem *held = nullptr;
            QMetaObject::invokeMethod(view, "itemAtIndex", Q_RETURN_ARG(QQuickItem *, held), Q_ARG(int, row->property("index").toInt()));
            const bool current = row == view->property("currentItem").value<QQuickItem *>();
            if (!current && row != held) {
                return step + QStringLiteral(": a row the list holds for no entry has focus");
            }
            const QRectF at = row->mapRectToItem(view, row->boundingRect());
            if (!current && (at.bottom() <= 0 || at.top() >= view->height())) {
                return step + QStringLiteral(": a row out of view that is not current has focus");
            }
            return {};
        };
        // Focuses the nth control, in Tab's order, that has tip, with Tab
        // from the page's search field.
        const auto tabTo = [main](QQuickItem *view, const QString &searchName, const QString &tip, int nth) -> QQuickItem * {
            const bool wheeled = !qIsNaN(wheelBy(main, view, -view->property("contentHeight").toReal()));
            QQuickItem *search = findItem(main->contentItem(), searchName);
            if (!wheeled || !search) {
                return nullptr;
            }
            QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, search->mapToScene(search->boundingRect().center()).toPoint());
            for (int i = 0, passed = 0; i < 80; ++i) {
                QTest::keyClick(main, Qt::Key_Tab);
                QQuickItem *focused = main->activeFocusItem();
                if (focused && focused->property("tooltip") == tip && ++passed == nth) {
                    return focused;
                }
            }
            return nullptr;
        };
        const auto scrollAway = [main](QQuickItem *view) { return wheelBy(main, view, view->height() * 4) >= view->height() * 4; };
        // The list brings what took focus to the view's edge, and its rows
        // can settle a pixel or two after: on Windows and macOS runners the
        // row then lay 2 px past the top. What took focus is in view by its
        // middle.
        const auto middleInView = [](QQuickItem *item, QQuickItem *view) {
            if (!item) {
                return false;
            }
            const qreal middle = item->mapRectToItem(view, item->boundingRect()).center().y();
            return middle > 0 && middle < view->height();
        };

        // History. The entry a control's row shows, by its id.
        QQuickItem *view = openListPage(main, navigation, QStringLiteral("history"));
        QVERIFY(view);
        const auto entryOf = [&](QQuickItem *item) {
            QQuickItem *row = rowOf(item, QStringLiteral("historyRow_"));
            return row ? row->objectName().sliced(QStringLiteral("historyRow_").size()).toLongLong() : 0;
        };
        // Focus goes on to a row once the list has laid out without the
        // deleted one. focusPlace says where it is when that fails.
        const auto focusPlace = [&] {
            QQuickItem *focused = main->activeFocusItem();
            QQuickItem *row = rowOf(focused, QStringLiteral("historyRow_"));
            const auto top = [view](QQuickItem *item) { return item ? QString::number(item->mapToItem(view, QPointF()).y()) : QStringLiteral("none"); };
            return QStringLiteral("focus on %1 at %2 (height %3), in row %4 at %5, current index %6, list at %7 of %8, view height %9")
                .arg(focused ? QString::fromLatin1(focused->metaObject()->className()) + QLatin1Char(' ') + focused->objectName() : QStringLiteral("nothing"),
                     top(focused), QString::number(focused ? focused->height() : 0), row ? row->objectName() : QStringLiteral("none"), top(row),
                     view->property("currentIndex").toString(), view->property("contentY").toString(),
                     view->property("contentHeight").toString(), QString::number(view->height()));
        };
        // Copy copies the focused entry's words.
        QQuickItem *focused = tabTo(view, QStringLiteral("historySearch"), QStringLiteral("Copy"), 3);
        QVERIFY(focused);
        qint64 id = entryOf(focused);
        const QString words = controller.history()->entry(id)->text.value_or(QString());
        QVERIFY(words.startsWith(u"note "));
        for (int turn = 1; turn <= 2; ++turn) {
            QVERIFY(scrollAway(view));
            QCOMPARE(focusBreak(view, QStringLiteral("Copy, scrolled %1").arg(turn)), QString());
            QGuiApplication::clipboard()->clear();
            QTest::keyClick(main, Qt::Key_Space);
            QTRY_COMPARE(QGuiApplication::clipboard()->text(), words);
            QCOMPARE(focusBreak(view, QStringLiteral("Copy, pressed %1").arg(turn)), QString());
        }
        // A new entry above the focused row leaves the rows in view where
        // they are: the list grows above them.
        const qreal at = view->property("contentY").toReal();
        HistoryEntry newest;
        newest.stats.finishedAt = QDateTime::currentDateTime();
        newest.stats.words = 2;
        newest.kept = HistoryKeep::Text;
        newest.text = QStringLiteral("the newest note");
        const qint64 newId = controller.history()->add(newest);
        QVERIFY(newId > 0);
        QTRY_COMPARE(history->resultsModel()->indexOf(newId), 0);
        letSettle();
        QVERIFY2(std::abs(view->property("contentY").toReal() - at) < 2,
                 qPrintable(QString::number(view->property("contentY").toReal() - at)));

        // Play plays the focused entry, and then stops it.
        focused = tabTo(view, QStringLiteral("historySearch"), QStringLiteral("Play"), 3);
        QVERIFY(focused);
        id = entryOf(focused);
        QList<qint64> played;
        const QMetaObject::Connection playing = connect(history, &QuickHistory::playingChanged, history, [&] {
            played.append(history->playing().value(QStringLiteral("id")).toLongLong());
        });
        const auto unplug = qScopeGuard([playing] { disconnect(playing); });
        for (int turn = 1; turn <= 2; ++turn) {
            QVERIFY(scrollAway(view));
            QCOMPARE(focusBreak(view, QStringLiteral("Play, scrolled %1").arg(turn)), QString());
            QTest::keyClick(main, Qt::Key_Space);
            QVERIFY(!played.isEmpty());
            QCOMPARE(focusBreak(view, QStringLiteral("Play, pressed %1").arg(turn)), QString());
        }
        letSettle();
        QVERIFY2(std::ranges::all_of(played, [id](qint64 one) { return one == 0 || one == id; }), qPrintable(QString::number(id)));

        // More's Delete deletes the focused entry, and focus goes on to
        // another entry's row, which the Delete key deletes.
        focused = tabTo(view, QStringLiteral("historySearch"), QStringLiteral("More"), 3);
        QVERIFY(focused);
        id = entryOf(focused);
        const int kept = controller.history()->count({});
        QVERIFY(scrollAway(view));
        QCOMPARE(focusBreak(view, QStringLiteral("More, scrolled")), QString());
        QTest::keyClick(main, Qt::Key_Space);
        // Once the menu's choices take the keys.
        QTRY_VERIFY(main->activeFocusItem() && QByteArray(main->activeFocusItem()->metaObject()->className()).startsWith("MenuItem"));
        QTest::keyClick(main, Qt::Key_Down);
        QTest::keyClick(main, Qt::Key_Down);
        // Resizing empties the reuse pool. The next entry can then get the
        // same More button that opened the menu.
        const qreal height = view->height();
        main->setHeight(main->height() + 1);
        QTRY_VERIFY(view->height() > height);
        QTest::keyClick(main, Qt::Key_Return);
        QTRY_VERIFY(!controller.history()->entry(id));
        QCOMPARE(controller.history()->count({}), kept - 1);
        letSettle();
        QCOMPARE(focusBreak(view, QStringLiteral("More, deleted")), QString());
        const qint64 next = entryOf(main->activeFocusItem());
        QVERIFY(next > 0 && next != id);
        QTRY_VERIFY2(middleInView(main->activeFocusItem(), view), qPrintable(focusPlace()));
        QVERIFY(scrollAway(view));
        QCOMPARE(focusBreak(view, QStringLiteral("Delete, scrolled")), QString());
        QCOMPARE(entryOf(main->activeFocusItem()), next);
        QTest::keyClick(main, Qt::Key_Delete);
        QTRY_VERIFY(!controller.history()->entry(next));
        QCOMPARE(controller.history()->count({}), kept - 2);
        letSettle();
        QCOMPARE(focusBreak(view, QStringLiteral("Delete, deleted")), QString());
        QTRY_VERIFY2(entryOf(main->activeFocusItem()) > 0 && middleInView(main->activeFocusItem(), view), qPrintable(focusPlace()));
        // A new search lists other entries, taking the focused row away.
        QVERIFY(scrollAway(view));
        QVERIFY(entryOf(main->activeFocusItem()) > 0);
        history->setQuery({{QStringLiteral("text"), QStringLiteral("the newest")}});
        QTRY_COMPARE(history->resultsModel()->count(), 1);
        letSettle();
        QCOMPARE(focusBreak(view, QStringLiteral("History, searched")), QString());

        // Vocabulary. The term a control's row shows, and the terms kept.
        view = openListPage(main, navigation, QStringLiteral("vocabulary"));
        QVERIFY(view);
        const auto termOf = [&](QQuickItem *item) {
            QQuickItem *row = rowOf(item, QStringLiteral("vocab:"));
            return row ? row->property("entry").toMap().value(QStringLiteral("term")).toString() : QString();
        };
        const auto terms = [&controller] {
            QStringList kept;
            for (const VocabularyEntry &entry : controller.settings()->snapshot().vocabulary) {
                kept.append(entry.term);
            }
            return kept;
        };
        // Delete deletes the focused entry. The next Space, after the next
        // scroll, deletes no more than the entry its row shows.
        focused = tabTo(view, QStringLiteral("vocabularySearch"), QStringLiteral("Delete"), 3);
        QVERIFY(focused);
        QString term = termOf(focused);
        QVERIFY(term.startsWith(u"Term "));
        QVERIFY(scrollAway(view));
        QCOMPARE(focusBreak(view, QStringLiteral("Delete, scrolled")), QString());
        QTest::keyClick(main, Qt::Key_Space);
        QTRY_COMPARE(terms().size(), 299);
        QVERIFY2(!terms().contains(term), qPrintable(term));
        letSettle();
        QCOMPARE(focusBreak(view, QStringLiteral("Delete, deleted")), QString());
        QVERIFY(scrollAway(view));
        QCOMPARE(focusBreak(view, QStringLiteral("Delete, scrolled again")), QString());
        QQuickItem *now = main->activeFocusItem();
        const QString shown = now->property("tooltip") == QStringLiteral("Delete") ? termOf(now) : QString();
        QTest::keyClick(main, Qt::Key_Space);
        letSettle();
        QCOMPARE(terms().size(), shown.isEmpty() ? 299 : 298);
        QVERIFY2(shown.isEmpty() || !terms().contains(shown), qPrintable(shown));
        QCOMPARE(focusBreak(view, QStringLiteral("Delete, pressed again")), QString());
        // Edit edits the focused entry, both times.
        focused = tabTo(view, QStringLiteral("vocabularySearch"), QStringLiteral("Edit"), 3);
        QVERIFY(focused);
        term = termOf(focused);
        QVERIFY(term.startsWith(u"Term "));
        QQuickItem *editor = findItem(main->contentItem(), QStringLiteral("vocabularyEditor"));
        QVERIFY(editor);
        for (int turn = 1; turn <= 2; ++turn) {
            QVERIFY(scrollAway(view));
            QCOMPARE(focusBreak(view, QStringLiteral("Edit, scrolled %1").arg(turn)), QString());
            QTest::keyClick(main, Qt::Key_Space);
            QTRY_COMPARE(editor->property("entry").toMap().value(QStringLiteral("term")).toString(), term);
            letSettle();
            QCOMPARE(focusBreak(view, QStringLiteral("Edit, pressed %1").arg(turn)), QString());
        }
        // A new list of entries takes the focused row away.
        QVERIFY(!termOf(main->activeFocusItem()).isEmpty());
        QVERIFY(controller.settings()->edit([](AppSettings &draft) {
            draft.vocabulary.clear();
            for (int i = 0; i < 300; ++i) {
                draft.vocabulary.append(VocabularyEntry{QStringLiteral("Word %1").arg(i, 3, 10, QLatin1Char('0'))});
            }
            return true;
        }));
        letSettle();
        QCOMPARE(focusBreak(view, QStringLiteral("Vocabulary, replaced")), QString());
    }

    // A History row's More menu acts on the entry it opened on, opened by a
    // click whose press and release come in one pass or by a screen
    // reader's press, while the wheel scrolls the row away and the list
    // reuses it for another entry.
    void aRowsMenuActsOnTheEntryItOpenedOn()
    {
        ApplicationController controller(true);
        QVERIFY(seedLongLists(controller, QDateTime::currentDateTime()));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"),
                                                                                QStringLiteral("Navigation"));
        QVERIFY(navigation);
        QQuickItem *view = openListPage(main, navigation, QStringLiteral("history"));
        QVERIFY(view);

        for (const bool screenReader : {false, true}) {
            const QString how = screenReader ? QStringLiteral("screen reader") : QStringLiteral("click");
            QVERIFY(!qIsNaN(wheelBy(main, view, -view->property("contentY").toReal() - view->height())));
            // The More of the second row in view, and the entry it shows.
            QList<QQuickItem *> mores;
            for (QList<QQuickItem *> items{view}; !items.isEmpty();) {
                QQuickItem *item = items.takeLast();
                items += item->childItems();
                if (item->isVisible() && item->property("tooltip") == QStringLiteral("More") && insideView(item, view)) {
                    mores.append(item);
                }
            }
            std::ranges::sort(mores, {}, [](QQuickItem *item) { return item->mapToScene(QPointF()).y(); });
            QVERIFY(mores.size() > 2);
            QQuickItem *more = mores.at(1);
            QQuickItem *row = more;
            while (row && !row->objectName().startsWith(u"historyRow_")) {
                row = row->parentItem();
            }
            QVERIFY(row);
            const qint64 id = row->objectName().sliced(QStringLiteral("historyRow_").size()).toLongLong();
            const int kept = controller.history()->count({});

            if (screenReader) {
                QAccessible::queryAccessibleInterface(more)->actionInterface()->doAction(QAccessibleActionInterface::pressAction());
            } else {
                const QPoint at = more->mapToScene(more->boundingRect().center()).toPoint();
                QTest::mouseMove(main, at);
                QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, at);
            }
            QTRY_VERIFY(main->activeFocusItem() && QByteArray(main->activeFocusItem()->metaObject()->className()).startsWith("MenuItem"));
            QVERIFY(wheelBy(main, view, view->height() * 5) > view->height() * 4);
            // Delete, if the menu is still there to pick it from.
            QTest::keyClick(main, Qt::Key_Down);
            QTest::keyClick(main, Qt::Key_Down);
            QTest::keyClick(main, Qt::Key_Return);
            letSettle();
            const int now = controller.history()->count({});
            QVERIFY2(now == kept || (now == kept - 1 && !controller.history()->entry(id)),
                     qPrintable(QStringLiteral("%1: another entry than %2 went").arg(how).arg(id)));
        }
    }

    // A menu opened from a scrolling page closes when the wheel scrolls the
    // page under it, rather than ride off with its row and park at the edge
    // of the window. A wheel turned over a menu stays with the menu: a long
    // one's list scrolls and the page under it does not, nor does a short
    // one's.
    void aMenuClosesWhenThePageScrollsUnderIt()
    {
        ApplicationController controller(true);
        QVERIFY(seedLongLists(controller, QDateTime::currentDateTime()));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        main->resize(1100, 600);
        QTRY_COMPARE(main->height(), 600);
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"),
                                                                                QStringLiteral("Navigation"));
        QVERIFY(navigation);
        QQuickItem *view = openListPage(main, navigation, QStringLiteral("history"));
        QVERIFY(view);
        QVERIFY(wheelBy(main, view, view->height() * 3) > view->height() * 2);
        const auto contentY = [](QQuickItem *flickable) { return flickable->property("contentY").toReal(); };
        const auto centre = [](QQuickItem *item) { return item->mapToScene(item->boundingRect().center()); };

        // The More of a row in the middle of the view.
        QQuickItem *more = nullptr;
        for (QList<QQuickItem *> items{view}; !items.isEmpty();) {
            QQuickItem *item = items.takeLast();
            items += item->childItems();
            const qreal y = item->mapToItem(view, QPointF()).y();
            if (item->isVisible() && item->property("tooltip") == QStringLiteral("More") && y > view->height() * 0.4
                && (!more || y < more->mapToItem(view, QPointF()).y())) {
                more = item;
            }
        }
        QVERIFY(more);
        const auto openMenu = [&]() -> QObject * {
            QTest::mouseMove(main, centre(more).toPoint());
            QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, centre(more).toPoint());
            QObject *menu = nullptr;
            const bool opened = QTest::qWaitFor([&] {
                for (QObject *object : more->findChildren<QObject *>()) {
                    if (object->inherits("QQuickPopup") && !object->inherits("QQuickToolTip")) {
                        menu = object;
                    }
                }
                return menu && menu->property("opened").toBool();
            });
            return opened ? menu : nullptr;
        };
        QObject *menu = openMenu();
        QVERIFY(menu);

        // Over the menu, which has nothing to scroll.
        auto *panel = menu->property("background").value<QQuickItem *>();
        qreal before = contentY(view);
        wheelAt(main, centre(panel), 2);
        QCOMPARE(contentY(view), before);
        QVERIFY(menu->property("opened").toBool());

        // Over the page beside it.
        wheelAt(main, view->mapToScene(QPointF(view->width() * 0.3, view->height() * 0.5)), 2);
        QVERIFY(contentY(view) > before);
        QTRY_VERIFY2(!menu->property("opened").toBool(),
                     qPrintable(QStringLiteral("the menu is still open, at %1").arg(panel->mapToScene(QPointF()).y())));

        // A long menu, the Spoken language's on Models.
        navigation->go(QStringLiteral("models"));
        QQuickItem *select = nullptr;
        QTRY_VERIFY((select = findItem(main->contentItem(), QStringLiteral("languageSelect_spokenLanguage"))) && select->isVisible());
        letSettle();
        QQuickItem *page = select;
        while (page && page->objectName() != QLatin1String("pageScroll")) {
            page = page->parentItem();
        }
        QVERIFY(page);
        auto *popover = select->findChild<QObject *>(QStringLiteral("languagePopover"));
        QVERIFY(popover);
        auto *rows = popover->findChild<QQuickItem *>(QStringLiteral("languageRows"));
        QVERIFY(rows);
        QTest::mouseMove(main, centre(select).toPoint());
        QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, centre(select).toPoint());
        QTRY_VERIFY(popover->property("opened").toBool());
        letSettle();
        before = contentY(page);
        const qreal listFrom = contentY(rows);
        wheelAt(main, centre(rows), 2);
        QVERIFY(contentY(rows) > listFrom);
        // Past the list's top.
        wheelAt(main, centre(rows), -6);
        QCOMPARE(contentY(page), before);
        QVERIFY(popover->property("opened").toBool());
        wheelAt(main, page->mapToScene(QPointF(page->width() * 0.1, page->height() * 0.5)), 1);
        QVERIFY(contentY(page) != before);
        QTRY_VERIFY(!popover->property("opened").toBool());
    }

    // A History row's "Copied" tip goes as soon as the wheel scrolls the
    // page under it, while the button still shows its tick, rather than
    // linger at the window's edge.
    void aTipGoesWhenThePageScrollsUnderIt()
    {
        ApplicationController controller(true);
        QVERIFY(seedLongLists(controller, QDateTime::currentDateTime()));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"),
                                                                                QStringLiteral("Navigation"));
        QVERIFY(navigation);
        QQuickItem *view = openListPage(main, navigation, QStringLiteral("history"));
        QVERIFY(view);
        QVERIFY(wheelBy(main, view, view->height() * 2) > view->height());

        // The Copy of the row nearest the top of the view.
        QQuickItem *copy = nullptr;
        for (QList<QQuickItem *> items{view}; !items.isEmpty();) {
            QQuickItem *item = items.takeLast();
            items += item->childItems();
            const qreal y = item->mapToItem(view, QPointF()).y();
            if (item->isVisible() && item->property("copiedText").isValid() && y > 40
                && (!copy || y < copy->mapToItem(view, QPointF()).y())) {
                copy = item;
            }
        }
        QVERIFY(copy);
        const QPoint at = copy->mapToScene(copy->boundingRect().center()).toPoint();
        QTest::mouseMove(main, at);
        QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, at);
        QObject *tip = nullptr;
        QTRY_VERIFY([&] {
            for (QObject *object : copy->findChildren<QObject *>()) {
                if (object->inherits("QQuickToolTip") && object->property("text") == QStringLiteral("Copied")) {
                    tip = object;
                }
            }
            return tip && tip->property("opened").toBool();
        }());

        // Down, so the row goes up out of view.
        for (int i = 0; i < 3; ++i) {
            const QPointF over = view->mapToScene(QPointF(view->width() * 0.3, view->height() * 0.6));
            QWheelEvent wheel(over, main->mapToGlobal(over), {}, {0, -120}, Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
            QGuiApplication::sendEvent(main, &wheel);
        }
        QTRY_VERIFY(!tip->property("opened").toBool() || !copy->property("_done").toBool());
        QVERIFY2(copy->property("_done").toBool(), "the tip went only once the tick ended, not as the page scrolled");
    }

    // A press while the page still glides from a wheel notch stops the page
    // where it is, as a press stops kinetic scrolling on a desktop, and
    // reaches what it pressed: a row's More opens its menu, and Copy shows
    // "Copied".
    void aPressStopsTheGlideAndReachesWhatItPressed()
    {
        ApplicationController controller(true);
        QVERIFY(seedLongLists(controller, QDateTime::currentDateTime()));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        main->resize(1100, 600);
        QTRY_COMPARE(main->height(), 600);
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"),
                                                                                QStringLiteral("Navigation"));
        QVERIFY(navigation);
        QQuickItem *view = openListPage(main, navigation, QStringLiteral("history"));
        QVERIFY(view);
        QVERIFY(wheelBy(main, view, view->height() * 2) > view->height());
        QObject *glide = scrollers(view).value(0);
        QVERIFY(glide);
        const auto contentY = [view] { return view->property("contentY").toReal(); };
        const auto lowerHalf = [view](QQuickItem *item) { return item->mapToItem(view, QPointF()).y() > view->height() * 0.4; };

        // Turns the wheel a notch over the page and, once the glide has moved
        // it, presses control where it then is. Returns where the page was
        // as the press landed, or NaN when the glide had already ended.
        const auto clickWhileGliding = [&](QQuickItem *control) {
            const qreal from = contentY();
            const QPointF over = view->mapToScene(QPointF(view->width() * 0.3, view->height() * 0.5));
            QWheelEvent wheel(over, main->mapToGlobal(over), {}, {0, -120}, Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
            QGuiApplication::sendEvent(main, &wheel);
            if (!QTest::qWaitFor([&] { return contentY() != from; }) || !glide->property("running").toBool()) {
                return qQNaN();
            }
            const QPoint at = control->mapToScene(control->boundingRect().center()).toPoint();
            QTest::mousePress(main, Qt::LeftButton, Qt::NoModifier, at);
            const qreal pressedAt = contentY();
            QTest::mouseRelease(main, Qt::LeftButton, Qt::NoModifier, at);
            return pressedAt;
        };

        const QList<QQuickItem *> mores = shownIn(view, [&](QQuickItem *item) {
            return item->property("tooltip") == QStringLiteral("More") && lowerHalf(item);
        });
        QVERIFY(!mores.isEmpty());
        QQuickItem *more = mores.first();
        qreal pressedAt = clickWhileGliding(more);
        QVERIFY2(!qIsNaN(pressedAt), "the glide ended before the press");
        QVERIFY(waitForRest(main, view));
        QObject *menu = nullptr;
        for (QObject *object : more->findChildren<QObject *>()) {
            if (object->inherits("QQuickPopup") && !object->inherits("QQuickToolTip")) {
                menu = object;
            }
        }
        QVERIFY(menu);
        QTRY_VERIFY2(menu->property("opened").toBool(), "the menu shut as the page glided on");
        // Where the press stopped it, give or take the list's rounding.
        QVERIFY2(std::abs(contentY() - pressedAt) < 1, qPrintable(QStringLiteral("the page went on from %1 to %2").arg(pressedAt).arg(contentY())));
        QTest::keyClick(main, Qt::Key_Escape);
        QTRY_VERIFY(!menu->property("visible").toBool());

        const QList<QQuickItem *> copies = shownIn(view, [&](QQuickItem *item) {
            return item->property("copiedText").isValid() && lowerHalf(item);
        });
        QVERIFY(!copies.isEmpty());
        QQuickItem *copy = copies.first();
        pressedAt = clickWhileGliding(copy);
        QVERIFY2(!qIsNaN(pressedAt), "the glide ended before the press");
        QVERIFY(waitForRest(main, view));
        QVERIFY2(std::abs(contentY() - pressedAt) < 1, qPrintable(QStringLiteral("the page went on from %1 to %2").arg(pressedAt).arg(contentY())));
        QVERIFY(copy->property("_done").toBool());
        QTRY_VERIFY2([&] {
            for (QObject *object : copy->findChildren<QObject *>()) {
                if (object->inherits("QQuickToolTip") && object->property("text") == QStringLiteral("Copied")) {
                    return object->property("opened").toBool();
                }
            }
            return false;
        }(), "no Copied tip shows");
    }

    // A wheel turn that comes while a press is held leaves the page where
    // the press found it, so the menu the press opens stays on its row. On
    // a Wayland desktop a turn and a press can arrive in one frame of input,
    // and Qt hands on the press first and the turn after it, the button
    // still down. A menu the keys open while the page glides goes as the
    // glide moves the page, rather than ride off with its row.
    void aWheelTurnedWhileAPressIsHeldLeavesThePageWhereItIs()
    {
        ApplicationController controller(true);
        QVERIFY(seedLongLists(controller, QDateTime::currentDateTime()));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        main->resize(1100, 600);
        QTRY_COMPARE(main->height(), 600);
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"),
                                                                                QStringLiteral("Navigation"));
        QVERIFY(navigation);
        QQuickItem *view = openListPage(main, navigation, QStringLiteral("history"));
        QVERIFY(view);
        QVERIFY(wheelBy(main, view, view->height() * 2) > view->height());
        const auto contentY = [view] { return view->property("contentY").toReal(); };
        const auto menuOf = [](QQuickItem *opener) {
            for (QObject *object : opener->findChildren<QObject *>()) {
                if (object->inherits("QQuickPopup") && !object->inherits("QQuickToolTip")) {
                    return object;
                }
            }
            return static_cast<QObject *>(nullptr);
        };
        const QList<QQuickItem *> mores = shownIn(view, [view](QQuickItem *item) {
            return item->property("tooltip") == QStringLiteral("More")
                && item->mapToItem(view, QPointF()).y() > view->height() * 0.4;
        });
        QVERIFY(mores.size() >= 2);

        QQuickItem *more = mores.first();
        const QPoint at = more->mapToScene(more->boundingRect().center()).toPoint();
        QTest::mouseMove(main, at);
        letSettle();
        const qreal from = contentY();
        QTest::mousePress(main, Qt::LeftButton, Qt::NoModifier, at);
        QWheelEvent turn(at, main->mapToGlobal(at), {}, {0, -360}, Qt::LeftButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QGuiApplication::sendEvent(main, &turn);
        QTest::mouseRelease(main, Qt::LeftButton, Qt::NoModifier, at);
        QVERIFY(waitForRest(main, view));
        QVERIFY2(std::abs(contentY() - from) < 1, qPrintable(QStringLiteral("the page went from %1 to %2").arg(from).arg(contentY())));
        QObject *menu = menuOf(more);
        QVERIFY(menu);
        QTRY_VERIFY2(menu->property("opened").toBool(), "the press opened no menu");
        QTest::keyClick(main, Qt::Key_Escape);
        QTRY_VERIFY(!menu->property("visible").toBool());

        more = mores.last();
        more->forceActiveFocus(Qt::TabFocusReason);
        QVERIFY(waitForRest(main, view));
        const QPointF over = view->mapToScene(QPointF(view->width() * 0.3, view->height() * 0.5));
        QWheelEvent notch(over, main->mapToGlobal(over), {}, {0, -120}, Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QGuiApplication::sendEvent(main, &notch);
        QTest::keyClick(main, Qt::Key_Space);
        // A row builds its menu as it first opens it.
        menu = menuOf(more);
        QVERIFY2(menu, "Space opened no menu");
        QVERIFY(waitForRest(main, view));
        QVERIFY2(contentY() > from + 1, "the notch did not glide the page");
        QTRY_VERIFY2(!menu->property("visible").toBool(), "the menu rode off with its row as the page glided");
    }

    // A wheel turn while History's header eases shut, as the count of
    // matches goes once the search is cleared and the list has its
    // entries again, scrolls the page as far as any turn does, though the
    // list moves the view with its header.
    void theWheelScrollsWhileAListsHeaderEasesShut()
    {
        ApplicationController controller(true);
        QVERIFY(seedLongLists(controller, QDateTime::currentDateTime()));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"),
                                                                                QStringLiteral("Navigation"));
        QVERIFY(navigation);
        QQuickItem *view = openListPage(main, navigation, QStringLiteral("history"));
        QVERIFY(view);
        QQuickItem *search = findItem(main->contentItem(), QStringLiteral("historySearch"));
        QVERIFY(search);
        search->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(main, Qt::Key_E);
        QVERIFY(waitForRest(main, view));
        letSettle();
        const auto fromTop = [view] { return view->property("contentY").toReal() - view->property("originY").toReal(); };
        auto *results = view->property("model").value<QAbstractItemModel *>();
        QVERIFY(results);
        QSignalSpy listed(results, &QAbstractItemModel::modelReset);

        QTest::keyClick(main, Qt::Key_Escape);
        QVERIFY(listed.wait());
        // The list lays out its new entries from its top in the frame after.
        QSignalSpy drawn(main, &QQuickWindow::frameSwapped);
        QVERIFY(drawn.wait());
        const qreal origin = view->property("originY").toReal();
        const qreal before = fromTop();
        const QPointF over = view->mapToScene(QPointF(view->width() * 0.5, view->height() * 0.6));
        QWheelEvent turn(over, main->mapToGlobal(over), {}, {0, -360}, Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QGuiApplication::sendEvent(main, &turn);
        QVERIFY(waitForRest(main, view));
        QVERIFY2(view->property("originY").toReal() != origin, "the header had stopped easing before the turn");
        const QObject *wheelScroll = scrollers(view).value(0)->parent();
        const qreal turned = 3 * wheelScroll->property("wheelLines").toReal() * wheelScroll->property("lineHeight").toReal();
        QVERIFY2(std::abs(fromTop() - before - turned) < 1,
                 qPrintable(QStringLiteral("the turn scrolled %1 of %2").arg(fromTop() - before).arg(turned)));
    }

    // A menu opened with the keys on a row the page is still bringing into
    // view, as Down brings the next row up under the top, stays open: the
    // page moving by itself is nobody scrolling it.
    void aMenuOpenedByKeysWhileThePageBringsItsRowUpStaysOpen()
    {
        ApplicationController controller(true);
        QVERIFY(seedLongLists(controller, QDateTime::currentDateTime()));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        main->resize(1100, 600);
        QTRY_COMPARE(main->height(), 600);
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"),
                                                                                QStringLiteral("Navigation"));
        QVERIFY(navigation);
        QQuickItem *view = openListPage(main, navigation, QStringLiteral("history"));
        QVERIFY(view);
        QVERIFY(wheelBy(main, view, view->height() * 2) > view->height());
        QObject *reveal = scrollers(view).value(1);
        QVERIFY(reveal);

        // The lowest row that shows whole, so the one after it does not.
        const QList<QQuickItem *> rows = shownIn(view, [view](QQuickItem *item) {
            return item->objectName().startsWith(u"historyRow_") && insideView(item, view);
        });
        QVERIFY(!rows.isEmpty());
        rows.last()->forceActiveFocus(Qt::TabFocusReason);
        QVERIFY(waitForRest(main, view));
        QTest::keyClick(main, Qt::Key_Down);
        QVERIFY(reveal->property("running").toBool());
        for (int i = 0; i < 4 && main->activeFocusItem()->property("tooltip") != QStringLiteral("More"); ++i) {
            QTest::keyClick(main, Qt::Key_Tab);
        }
        QQuickItem *more = main->activeFocusItem();
        QCOMPARE(more->property("tooltip").toString(), QStringLiteral("More"));
        QTest::keyClick(main, Qt::Key_Space);
        QVERIFY2(reveal->property("running").toBool(), "the page brought the row up before the menu opened");

        QVERIFY(waitForRest(main, view));
        QObject *menu = nullptr;
        for (QObject *object : more->findChildren<QObject *>()) {
            if (object->inherits("QQuickPopup") && !object->inherits("QQuickToolTip")) {
                menu = object;
            }
        }
        QVERIFY(menu);
        QTRY_VERIFY2(menu->property("opened").toBool(), "the menu shut as the page brought its row up");
    }

    // A menu open in a list page's header stays open as the header changes
    // height, which moves the list's content though nothing moves on screen:
    // History's When filter, as the count of matches shows under it.
    void aMenuStaysOpenAsAListsHeaderChangesHeight()
    {
        ApplicationController controller(true);
        QVERIFY(seedLongLists(controller, QDateTime::currentDateTime()));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"),
                                                                                QStringLiteral("Navigation"));
        QVERIFY(navigation);
        QQuickItem *view = openListPage(main, navigation, QStringLiteral("history"));
        QVERIFY(view);
        QQuickItem *when = findItem(main->contentItem(), QStringLiteral("historyWhen"));
        QQuickItem *search = findItem(main->contentItem(), QStringLiteral("historySearch"));
        QVERIFY(when && search);
        const QPoint at = when->mapToScene(when->boundingRect().center()).toPoint();
        QTest::mouseMove(main, at);
        QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, at);
        auto *menu = when->property("popup").value<QObject *>();
        QVERIFY(menu);
        QTRY_VERIFY(menu->property("opened").toBool());
        const QPointF shownAt = when->mapToScene(QPointF());
        const qreal before = view->property("contentY").toReal();

        search->setProperty("text", QStringLiteral("a"));
        QTRY_VERIFY(view->property("contentY").toReal() != before);
        QVERIFY(waitForStill(main, view));
        QCOMPARE(when->mapToScene(QPointF()), shownAt);
        QVERIFY2(menu->property("opened").toBool(), "the menu shut as the header grew");
    }

    // A menu closes when the person scrolls the view it lies in, wherever it
    // is declared: a model's menu on Models, whose rows lie in a list that
    // only lays them out, and a choice in a side panel, which goes as the
    // panel scrolls and stays while the page behind it does not move.
    void aMenuClosesWhenTheViewItLiesInScrolls()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        main->resize(1240, 600);
        QTRY_COMPARE(main->height(), 600);
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"),
                                                                                QStringLiteral("Navigation"));
        QVERIFY(navigation);
        navigation->go(QStringLiteral("models"));
        const auto centre = [](QQuickItem *item) { return item->mapToScene(item->boundingRect().center()); };
        const auto contentY = [](QQuickItem *flickable) { return flickable->property("contentY").toReal(); };
        const auto popupIn = [](QQuickItem *opener) -> QObject * {
            for (QObject *object : opener->findChildren<QObject *>()) {
                if (object->inherits("QQuickPopup") && !object->inherits("QQuickToolTip")) {
                    return object;
                }
            }
            return nullptr;
        };

        QQuickItem *row = nullptr;
        QQuickItem *more = nullptr;
        QTRY_VERIFY((row = findItem(main->contentItem(), QStringLiteral("modelRow_model:speech/codex")))
                    && (more = findItem(row, QStringLiteral("modelMenu"))) && more->isVisible());
        letSettle();
        QQuickItem *page = more;
        while (page && page->objectName() != QLatin1String("pageScroll")) {
            page = page->parentItem();
        }
        QVERIFY(page);
        // Bring the Codex menu into view. It can be near the end of the catalog.
        if (centre(more).y() > main->height() * 0.6) {
            page->setProperty("contentY", contentY(page) + centre(more).y() - main->height() * 0.4);
            letSettle();
        }
        QTest::mouseMove(main, centre(more).toPoint());
        QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, centre(more).toPoint());
        QObject *menu = popupIn(more);
        QVERIFY(menu);
        QTRY_VERIFY(menu->property("opened").toBool());
        const qreal before = contentY(page);
        const bool scrollUp = before > page->property("originY").toReal() + 1;
        wheelAt(main, page->mapToScene(QPointF(page->width() * 0.1, page->height() * 0.5)), scrollUp ? -2 : 2);
        QVERIFY(scrollUp ? contentY(page) < before : contentY(page) > before);
        QTRY_VERIFY2(!menu->property("opened").toBool(), "the model's menu rode on with its row");

        // A choice in This computer's panel, in a window short enough that
        // the panel scrolls.
        main->resize(1240, 420);
        QTRY_COMPARE(main->height(), 420);
        letSettle();
        QQuickItem *opener = findItem(main->contentItem(), QStringLiteral("groupHeading_computer"));
        QQuickItem *panel = findItem(main->contentItem(), QStringLiteral("servicePanel"));
        QVERIFY(opener && panel);
        opener->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(main, Qt::Key_Return);
        QTRY_VERIFY(panel->property("shown").toBool());
        QQuickItem *panelScroll = findItem(panel, QStringLiteral("sidePanelScroll"));
        QVERIFY(panelScroll);
        letSettle();
        QVERIFY2(panelScroll->property("contentHeight").toReal() > panelScroll->height(), "the panel has nothing to scroll");
        // The panel's first choice, scrolled up from the foot.
        QQuickItem *select = shownIn(panelScroll, [](QQuickItem *item) { return item->property("popup").isValid(); }).value(0);
        QVERIFY(select);
        panelScroll->setProperty("contentY", contentY(panelScroll) + select->mapToItem(panelScroll, QPointF()).y()
                                                  - panelScroll->height() * 0.4);
        letSettle();
        QVERIFY(contentY(panelScroll) > 0);
        QTest::mouseMove(main, centre(select).toPoint());
        QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, centre(select).toPoint());
        auto *choices = select->property("popup").value<QObject *>();
        QTRY_VERIFY(choices->property("opened").toBool());
        // Over the scrim, where the page behind does not move.
        const qreal pageAt = contentY(page);
        wheelAt(main, page->mapToScene(QPointF(page->width() * 0.05, page->height() * 0.5)), 2);
        QCOMPARE(contentY(page), pageAt);
        QVERIFY2(choices->property("opened").toBool(), "the choices shut though nothing scrolled");
        const qreal panelAt = contentY(panelScroll);
        // Beside the open choices, in the panel's margin.
        wheelAt(main, panelScroll->mapToScene(QPointF(8, panelScroll->height() * 0.2)), -2);
        QVERIFY(contentY(panelScroll) < panelAt);
        QTRY_VERIFY2(!choices->property("opened").toBool(), "the choices rode on with the panel");
    }

    // Focus moving within a long list's header from far down the list, as
    // Tab or / does, brings the header into view with the rows
    // under it, though the list only estimates where its start is from the
    // rows it has built: here the newest entries run to several lines and
    // the rest to one, so the estimate moves as the wheel goes down.
    void focusInAListsHeaderFromFarDownShowsItsRows()
    {
        ApplicationController controller(true);
        controller.history()->clear({}, {}, true);
        const auto forget = qScopeGuard([&controller] { controller.history()->clear({}, {}, true); });
        controller.settings()->edit([](AppSettings &draft) {
            draft.history.keeps = HistoryKeep::Text;
            return true;
        });
        QList<HistoryEntry> entries;
        const QDateTime newest = QDateTime::currentDateTime();
        const QString long_ = QStringLiteral("A long note that wraps over several lines of the row, ").repeated(6);
        for (int i = 0; i < 300; ++i) {
            HistoryEntry entry;
            entry.stats.finishedAt = newest.addSecs(-600 * (300 - i));
            entry.stats.words = 2;
            entry.kept = HistoryKeep::Text;
            entry.text = (i >= 260 ? long_ : QString()) + QStringLiteral("note %1").arg(i);
            entries.append(entry);
        }
        QVERIFY(controller.history()->addAll(entries));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        main->resize(1100, 600);
        main->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"),
                                                                                QStringLiteral("Navigation"));
        QVERIFY(navigation);
        QQuickItem *view = openListPage(main, navigation, QStringLiteral("history"));
        QVERIFY(view);
        const auto firstRow = [view] {
            QQuickItem *row = nullptr;
            QMetaObject::invokeMethod(view, "itemAtIndex", Q_RETURN_ARG(QQuickItem *, row), Q_ARG(int, 0));
            return row;
        };
        const auto contentY = [view] { return view->property("contentY").toReal(); };
        const auto originY = [view] { return view->property("originY").toReal(); };
        QQuickItem *search = findItem(main->contentItem(), QStringLiteral("historySearch"));
        QVERIFY(search);
        search->forceActiveFocus();
        letSettle();

        // Tab from the search to the filters under it, then / from there
        // back to the search.
        for (const QString &key : {QStringLiteral("Tab"), QStringLiteral("/")}) {
            QQuickItem *from = main->activeFocusItem();
            QVERIFY(wheelBy(main, view, view->height() * 30) > view->height() * 20);
            QVERIFY(!firstRow());
            const QString placed = QStringLiteral("the header at %1, the origin at %2")
                                       .arg(view->property("headerItem").value<QQuickItem *>()->y())
                                       .arg(originY());
            if (key == u"Tab") {
                QTest::keyClick(main, Qt::Key_Tab);
            } else {
                QTest::keyClick(main, '/');
            }
            QTRY_VERIFY(main->activeFocusItem() != from);
            QVERIFY(isInside(main->activeFocusItem(), QStringLiteral("pageScroll")));
            QVERIFY(waitForRest(main, view));
            QQuickItem *focused = main->activeFocusItem();
            QVERIFY2(insideView(focused, view), qPrintable(key + u": the focus is out of view, " + placed));
            QQuickItem *first = firstRow();
            QVERIFY2(first && first->isVisible() && first->y() < contentY() + view->height(),
                     qPrintable(key + u": no row shows under the header, " + placed));
            QVERIFY2(contentY() >= originY() - 1, qPrintable(key + u": the view is above the list's start, " + placed));
        }
    }

    // Tab goes from the control above a long list's rows to the first row
    // in view and on down through the rows, in History and Vocabulary, and
    // Shift+Tab goes back the same way, never out of the page between.
    void tabGoesThroughTheRowsInTheOrderShown()
    {
        ApplicationController controller(true);
        QVERIFY(seedLongLists(controller, QDateTime::currentDateTime()));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"),
                                                                                QStringLiteral("Navigation"));
        QVERIFY(navigation);
        for (const auto &[pageId, searchName] : {std::pair{QStringLiteral("history"), QStringLiteral("historySearch")},
                                                 std::pair{QStringLiteral("vocabulary"), QStringLiteral("vocabularySearch")}}) {
            QQuickItem *view = openListPage(main, navigation, pageId);
            QVERIFY(view);
            // Where focus is: the index of the row it is in, -1 above the
            // rows, or -2 anywhere else.
            const auto place = [&] {
                const auto *rows = view->property("contentItem").value<QQuickItem *>();
                QQuickItem *item = main->activeFocusItem();
                while (item && item->parentItem() != rows) {
                    item = item->parentItem();
                }
                if (item && item == view->property("headerItem").value<QQuickItem *>()) {
                    return -1;
                }
                return item && item != view->property("footerItem").value<QQuickItem *>() ? item->property("index").toInt() : -2;
            };
            QQuickItem *search = findItem(main->contentItem(), searchName);
            QVERIFY(search);
            QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, search->mapToScene(search->boundingRect().center()).toPoint());
            QList<int> stops{place()};
            while (stops.size() < 40 && stops.last() < 3) {
                QTest::keyClick(main, Qt::Key_Tab);
                stops.append(place());
            }
            QString seen;
            for (int stop : stops) {
                seen += QString::number(stop) + u' ';
            }
            const auto firstRow = std::ranges::find_if(stops, [](int stop) { return stop >= 0; });
            QVERIFY2(firstRow != stops.end() && *firstRow == 0, qPrintable(pageId + u": " + seen));
            QVERIFY2(!stops.contains(-2) && std::ranges::is_sorted(stops), qPrintable(pageId + u": " + seen));
            for (qsizetype i = stops.size() - 2; i >= 0; --i) {
                QTest::keyClick(main, Qt::Key_Backtab);
                QVERIFY2(place() == stops.at(i), qPrintable(QStringLiteral("%1, Shift+Tab to stop %2 of %3").arg(pageId).arg(i).arg(seen)));
            }
        }
    }

    // Tab, Shift+Tab and History's Down bring what they focus in a row
    // into view, in History and Vocabulary, while a row that only keeps
    // focus as the wheel scrolls it away stays where the wheel leaves it.
    void keysBringWhatTheyFocusIntoView()
    {
        ApplicationController controller(true);
        QVERIFY(seedLongLists(controller, QDateTime::currentDateTime()));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"),
                                                                                QStringLiteral("Navigation"));
        QVERIFY(navigation);
        // The index of the row of view's that item is in, or -1 outside
        // the rows.
        const auto rowOf = [](QQuickItem *view, QQuickItem *item) {
            const auto *rows = view->property("contentItem").value<QQuickItem *>();
            while (item && item->parentItem() != rows) {
                item = item->parentItem();
            }
            return item && item != view->property("headerItem").value<QQuickItem *>()
                           && item != view->property("footerItem").value<QQuickItem *>()
                       ? item->property("index").toInt()
                       : -1;
        };
        for (const auto &[pageId, searchName] : {std::pair{QStringLiteral("history"), QStringLiteral("historySearch")},
                                                 std::pair{QStringLiteral("vocabulary"), QStringLiteral("vocabularySearch")}}) {
            QQuickItem *view = openListPage(main, navigation, pageId);
            QVERIFY(view);
            QQuickItem *search = findItem(main->contentItem(), searchName);
            QVERIFY(search);
            QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, search->mapToScene(search->boundingRect().center()).toPoint());
            // Tab on past the rows the page opened with.
            const qreal top = view->property("contentY").toReal();
            for (int i = 0; i < 150 && view->property("contentY").toReal() - top < view->height(); ++i) {
                QTest::keyClick(main, Qt::Key_Tab);
                QQuickItem *focused = main->activeFocusItem();
                const QString step = QStringLiteral("%1, Tab %2").arg(pageId).arg(i + 1);
                QVERIFY2(waitForRest(main, view), qPrintable(step + QStringLiteral(": the list never came to rest")));
                const QRectF shown = focused->mapRectToItem(view, focused->boundingRect());
                QVERIFY2(rowOf(view, focused) < 0 || insideView(focused, view),
                         qPrintable(step + QStringLiteral(": %1 in row %2 at %3 to %4 in a view %5 high at contentY %6; "
                                                          "focus now on %7 in row %8, the list's current row %9")
                                               .arg(QString::fromLatin1(focused->metaObject()->className()))
                                               .arg(rowOf(view, focused))
                                               .arg(shown.top())
                                               .arg(shown.bottom())
                                               .arg(view->height())
                                               .arg(view->property("contentY").toReal())
                                               .arg(QString::fromLatin1(main->activeFocusItem()
                                                                            ? main->activeFocusItem()->metaObject()->className()
                                                                            : "nothing"))
                                               .arg(rowOf(view, main->activeFocusItem()))
                                               .arg(view->property("currentIndex").toInt())));
            }
            QVERIFY2(view->property("contentY").toReal() - top >= view->height(), qPrintable(pageId));
            // The wheel takes the focused row out of view, and leaves it there.
            QQuickItem *focused = main->activeFocusItem();
            QVERIFY(wheelBy(main, view, view->height() * 2) > view->height());
            QCOMPARE(main->activeFocusItem(), focused);
            QVERIFY2(!insideView(focused, view), qPrintable(pageId));
            // Tab out of its row goes to the row after it, which the list
            // had not built, and shows it; then, the wheel two views on
            // again, Shift+Tab out of that row goes back to the row before.
            const int index = rowOf(view, focused);
            QVERIFY2(index >= 0, qPrintable(pageId));
            for (const auto &[key, to] : {std::pair{Qt::Key_Tab, index + 1}, std::pair{Qt::Key_Backtab, index}}) {
                const int from = rowOf(view, main->activeFocusItem());
                for (int i = 0; i < 10 && rowOf(view, main->activeFocusItem()) == from; ++i) {
                    QTest::keyClick(main, key);
                }
                QVERIFY2(rowOf(view, main->activeFocusItem()) == to,
                         qPrintable(QStringLiteral("%1: to row %2, not %3").arg(pageId).arg(to).arg(rowOf(view, main->activeFocusItem()))));
                QTRY_VERIFY2(insideView(main->activeFocusItem(), view), qPrintable(pageId));
                if (key == Qt::Key_Tab) {
                    QVERIFY(wheelBy(main, view, view->height() * 2) > view->height());
                }
            }
            // History's Down moves from a row to the next row, and shows it.
            if (pageId == u"history") {
                focused = main->activeFocusItem();
                QVERIFY(wheelBy(main, view, view->height() * 2) > view->height());
                QTest::keyClick(main, Qt::Key_Down);
                QVERIFY(main->activeFocusItem() != focused);
                QTRY_VERIFY(insideView(main->activeFocusItem(), view));
            }
        }
    }

    // Focus a popup hands back to a row that scrolled away leaves the list
    // where the wheel left it: Copy clicked, the wheel far on, then the
    // search palette opened and closed.
    void focusHandedBackLeavesTheListWhereItIs()
    {
        ApplicationController controller(true);
        QVERIFY(seedLongLists(controller, QDateTime::currentDateTime()));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"),
                                                                                QStringLiteral("Navigation"));
        QVERIFY(navigation);
        QQuickItem *view = openListPage(main, navigation, QStringLiteral("history"));
        QVERIFY(view);
        QQuickItem *copy = nullptr;
        for (QList<QQuickItem *> items{view}; !items.isEmpty() && !copy;) {
            QQuickItem *item = items.takeLast();
            items += item->childItems();
            copy = item->isVisible() && item->property("tooltip") == QStringLiteral("Copy") && insideView(item, view) ? item : nullptr;
        }
        QVERIFY(copy);
        const QPoint at = copy->mapToScene(copy->boundingRect().center()).toPoint();
        QTest::mouseMove(main, at);
        QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, at);
        QTRY_VERIFY(main->activeFocusItem() && (main->activeFocusItem() == copy || copy->isAncestorOf(main->activeFocusItem())));
        QQuickItem *focused = main->activeFocusItem();
        const qreal wheeled = wheelBy(main, view, view->height() * 4);
        QVERIFY2(wheeled > view->height() * 3,
                 qPrintable(QStringLiteral("the wheel moved History %1 of %2, to contentY %3 of contentHeight %4")
                                .arg(wheeled)
                                .arg(view->height() * 4)
                                .arg(view->property("contentY").toReal())
                                .arg(view->property("contentHeight").toReal())));
        const qreal scrolled = view->property("contentY").toReal();
        QTest::keyClick(main, Qt::Key_K, Qt::ControlModifier);
        QTRY_VERIFY(main->activeFocusItem() != focused);
        letSettle();
        QTest::keyClick(main, Qt::Key_Escape);
        QTRY_COMPARE(main->activeFocusItem(), focused);
        letSettle();
        QVERIFY2(std::abs(view->property("contentY").toReal() - scrolled) < 2,
                 qPrintable(QString::number(view->property("contentY").toReal() - scrolled)));
    }

    // A new search takes focus off History's rows, rather than leave it on
    // whatever entry the new list puts where the focused one was.
    void aNewSearchTakesFocusOffTheRows()
    {
        ApplicationController controller(true);
        QVERIFY(seedLongLists(controller, QDateTime::currentDateTime()));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        QQmlEngine *engine = qmlEngine(main);
        auto *navigation = engine->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        auto *history = engine->singletonInstance<QuickHistory *>(QStringLiteral("Speecher.Backend"), QStringLiteral("History"));
        QVERIFY(navigation && history);
        QQuickItem *view = openListPage(main, navigation, QStringLiteral("history"));
        QVERIFY(view);
        // The entry whose row holds focus, or 0.
        const auto focusedEntry = [main] {
            QQuickItem *item = main->activeFocusItem();
            while (item && !item->objectName().startsWith(u"historyRow_")) {
                item = item->parentItem();
            }
            return item ? item->objectName().sliced(QStringLiteral("historyRow_").size()).toLongLong() : 0;
        };
        QQuickItem *search = findItem(main->contentItem(), QStringLiteral("historySearch"));
        QVERIFY(search);
        QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, search->mapToScene(search->boundingRect().center()).toPoint());
        // Tab to the tenth row or so.
        const auto far = [&] { return focusedEntry() > 0 && focusedEntry() <= 290; };
        for (int i = 0; i < 60 && !far(); ++i) {
            QTest::keyClick(main, Qt::Key_Tab);
        }
        QVERIFY(far());
        history->setQuery({{QStringLiteral("text"), QStringLiteral("note 1")}});
        QTRY_VERIFY(history->resultsModel()->count() > 0 && history->resultsModel()->count() < 200);
        letSettle();
        QCOMPARE(focusedEntry(), 0);
    }

    // History builds, inside the click that opens it, only the rows that
    // fill the view and the buffer past it: each row is laid out as the list
    // builds it, so the list places it at the height it keeps. Placed as a
    // short row, before its Columns had placed what they hold, a row had the
    // list build five times as many.
    void historyRowsHaveTheirOwnHeightAsTheListBuildsThem()
    {
        ApplicationController controller(true);
        QVERIFY(seedLongLists(controller, QDateTime::currentDateTime()));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        letSettle();
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"),
                                                                                QStringLiteral("Navigation"));
        QVERIFY(navigation);
        navigation->go(QStringLiteral("history"));
        // As the page opens, before the window lays anything out.
        QQuickItem *view = nullptr;
        for (QList<QQuickItem *> items{main->contentItem()}; !items.isEmpty();) {
            QQuickItem *item = items.takeLast();
            items += item->childItems();
            if (item->objectName() == u"pageScroll" && item->inherits("QQuickListView") && item->isVisible()) {
                view = item;
            }
        }
        QVERIFY(view);
        QHash<int, qreal> built;
        for (QQuickItem *row : view->property("contentItem").value<QQuickItem *>()->childItems()) {
            if (row->property("entry").isValid()) {
                built.insert(row->property("index").toInt(), row->height());
            }
        }
        QVERIFY(built.size() > 2);
        letSettle();
        // A day's first row takes its heading once the list has placed it.
        int compared = 0;
        for (auto at = built.cbegin(); at != built.cend(); ++at) {
            QQuickItem *row = nullptr;
            QMetaObject::invokeMethod(view, "itemAtIndex", Q_RETURN_ARG(QQuickItem *, row), Q_ARG(int, at.key()));
            if (!row || row->property("firstOfDay").toBool()) {
                continue;
            }
            QVERIFY2(qFuzzyCompare(row->height(), at.value()),
                     qPrintable(QStringLiteral("row %1 was built %2 px tall and is %3").arg(at.key()).arg(at.value()).arg(row->height())));
            ++compared;
        }
        QVERIFY(compared > 2);
    }

    // A History row the list reuses shows nothing of the entry it showed
    // before: no Copy tick from a copy a moment ago, no hover look where the
    // pointer no longer is, and no colour of its app's badge, which eases
    // as the app changes.
    void aReusedRowShowsNothingOfItsLastEntry()
    {
        ApplicationController controller(true);
        QVERIFY(seedLongLists(controller, QDateTime::currentDateTime(), {},
                              {QStringLiteral("Slack"), QStringLiteral("Firefox"), QStringLiteral("Konsole")}));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"),
                                                                                QStringLiteral("Navigation"));
        QVERIFY(navigation);
        navigation->go(QStringLiteral("history"));
        // Once the page it left, and its scroll view, are gone.
        QQuickItem *view = nullptr;
        QTRY_VERIFY([&] {
            QList<QQuickItem *> views;
            for (QList<QQuickItem *> items{main->contentItem()}; !items.isEmpty();) {
                QQuickItem *item = items.takeLast();
                items += item->childItems();
                if (item->objectName() == u"pageScroll") {
                    views.append(item);
                }
            }
            view = views.size() == 1 ? views.first() : nullptr;
            return view && view->property("count").toInt() > 80;
        }());
        letSettle();
        // The rows shown, top first.
        const auto shownRows = [&] {
            QList<QQuickItem *> shown;
            for (QList<QQuickItem *> items{view}; !items.isEmpty();) {
                QQuickItem *item = items.takeLast();
                items += item->childItems();
                const qreal y = item->mapToItem(view, QPointF()).y();
                if (item->objectName().startsWith(u"historyRow_") && item->isVisible() && y > -item->height()
                    && y < view->height()) {
                    shown.append(item);
                }
            }
            std::ranges::sort(shown, {}, [](QQuickItem *item) { return item->mapToScene(QPointF()).y(); });
            return shown;
        };
        // The items under row with property name.
        const auto within = [](QQuickItem *row, const char *name) {
            QList<QQuickItem *> found;
            for (QList<QQuickItem *> items{row}; !items.isEmpty();) {
                QQuickItem *item = items.takeLast();
                items += item->childItems();
                if (item->property(name).isValid()) {
                    found.append(item);
                }
            }
            return found;
        };
        const auto copyOf = [&](QQuickItem *row) { return within(row, "copiedText").value(0); };
        const auto centre = [](QQuickItem *item) { return item->mapToScene(item->boundingRect().center()).toPoint(); };
        QList<QQuickItem *> shown = shownRows();
        QVERIFY(shown.size() > 4);
        // Copies the second row, then the fourth, which takes the focus, so
        // the second's tick shows while the list may reuse its row.
        QStringList copied;
        for (int at : {1, 3}) {
            QQuickItem *copy = copyOf(shown.at(at));
            QVERIFY(copy);
            QTest::mouseMove(main, centre(copy));
            QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, centre(copy));
            QTRY_VERIFY(copy->property("_done").toBool());
            copied.append(shown.at(at)->objectName());
        }
        // The pointer rests on the third row, then wheels the list.
        const QPoint pointer = centre(copyOf(shown.at(2)));
        QTest::mouseMove(main, pointer);
        QTRY_VERIFY(shown.at(2)->property("hovered").toBool());
        // A shown badge that is not its own app's colour, or "": each has
        // that colour from the frame it shows.
        const auto wrongBadge = [&] {
            for (QQuickItem *row : shownRows()) {
                for (QQuickItem *badge : within(row, "_ink")) {
                    const QColor wanted = badge->property("_imaged").toBool() ? QColor(Qt::transparent)
                                                                              : badge->property("_ink").value<QColor>();
                    const QColor shows = badge->property("color").value<QColor>();
                    if (shows != wanted) {
                        return QStringLiteral("%1's badge for %2 shows %3, not %4")
                            .arg(row->objectName(), badge->property("name").toString(), shows.name(), wanted.name());
                    }
                }
            }
            return QString();
        };
        const qreal from = view->property("contentY").toReal();
        for (int i = 0; i < 100 && view->property("contentY").toReal() - from < view->height() * 3; ++i) {
            QWheelEvent wheel(pointer, main->mapToGlobal(QPointF(pointer)), {}, {0, -960}, Qt::NoButton,
                              Qt::NoModifier, Qt::NoScrollPhase, false);
            QGuiApplication::sendEvent(main, &wheel);
            QTest::qWait(16);
            const QString wrong = wrongBadge();
            QVERIFY2(wrong.isEmpty(), qPrintable(wrong));
        }
        // Once the list is at rest and a frame has shown it there: Qt moves
        // hover for a pointer standing still only as it draws a frame after
        // what lies under it moved.
        QVERIFY(waitForRest(main, view));
        letSettle();
        QVERIFY(view->property("contentY").toReal() - from >= view->height() * 3);
        const QString wrong = wrongBadge();
        QVERIFY2(wrong.isEmpty(), qPrintable(wrong));
        for (QQuickItem *row : shownRows()) {
            if (QQuickItem *copy = copyOf(row); copy && !copied.contains(row->objectName())) {
                QVERIFY2(!copy->property("_done").toBool(), qPrintable(row->objectName()));
            }
            for (QQuickItem *item : within(row, "hovered")) {
                const bool under = item->contains(item->mapFromScene(QPointF(pointer)));
                const QRectF box = item->mapRectToScene(item->boundingRect());
                QVERIFY2(!item->property("hovered").toBool() || under,
                         qPrintable(QStringLiteral("%1 %2 says it is hovered at %3,%4 to %5,%6, the pointer at %7,%8; "
                                                   "the row was %9 before the wheel")
                                        .arg(row->objectName(), QString::fromLatin1(item->metaObject()->className()))
                                        .arg(box.left()).arg(box.top()).arg(box.right()).arg(box.bottom())
                                        .arg(pointer.x()).arg(pointer.y())
                                        .arg(row == shown.at(2) ? QStringLiteral("the one under the pointer")
                                             : shown.contains(row) ? QStringLiteral("shown elsewhere")
                                                                   : QStringLiteral("not shown"))));
            }
        }
    }

    // Once the wheel has moved a long list and it is at rest, only the row
    // under the pointer standing still looks hovered, though the rows the
    // list reused take other heights for their entries as it lays them out.
    void onlyTheRowUnderAStillPointerLooksHoveredAtRest()
    {
        ApplicationController controller(true);
        controller.history()->clear({}, {}, true);
        const auto forget = qScopeGuard([&controller] { controller.history()->clear({}, {}, true); });
        controller.settings()->edit([](AppSettings &draft) {
            draft.history.keeps = HistoryKeep::Text;
            return true;
        });
        QList<HistoryEntry> entries;
        const QDateTime newest = QDateTime::currentDateTime();
        const QString long_ = QStringLiteral("A long note that wraps over several lines of the row, ").repeated(4);
        for (int i = 0; i < 300; ++i) {
            HistoryEntry entry;
            entry.stats.finishedAt = newest.addSecs(-60 * (300 - i));
            entry.stats.words = 2;
            entry.kept = HistoryKeep::Text;
            entry.text = (i % 3 == 0 ? long_ : QString()) + QStringLiteral("note %1").arg(i);
            entries.append(entry);
        }
        QVERIFY(controller.history()->addAll(entries));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        main->resize(1100, 600);
        QTRY_COMPARE(main->height(), 600);
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"),
                                                                                QStringLiteral("Navigation"));
        QVERIFY(navigation);
        QQuickItem *view = openListPage(main, navigation, QStringLiteral("history"));
        QVERIFY(view);
        QVERIFY(wheelBy(main, view, view->height()) > 0);
        const QPoint pointer = view->mapToScene(QPointF(view->width() * 0.5, view->height() * 0.5)).toPoint();
        QTest::mouseMove(main, pointer);
        for (int round = 0; round < 6; ++round) {
            // Two to seven notches, so the list stops at many places.
            for (int i = 0; i < 2 + round; ++i) {
                QWheelEvent wheel(pointer, main->mapToGlobal(QPointF(pointer)), {}, {0, -120}, Qt::NoButton, Qt::NoModifier,
                                  Qt::NoScrollPhase, false);
                QGuiApplication::sendEvent(main, &wheel);
            }
            QVERIFY(waitForRest(main, view));
            letSettle();
            const QList<QQuickItem *> hovered = shownIn(view, [](QQuickItem *item) {
                return item->objectName().startsWith(u"historyRow_") && item->property("hovered").toBool();
            });
            for (QQuickItem *row : hovered) {
                const QRectF box = row->mapRectToScene(row->boundingRect());
                QVERIFY2(box.contains(pointer),
                         qPrintable(QStringLiteral("round %1: %2 looks hovered at %3 to %4, the pointer at %5")
                                        .arg(round)
                                        .arg(row->objectName())
                                        .arg(box.top())
                                        .arg(box.bottom())
                                        .arg(pointer.y())));
            }
        }
    }

    // A row the list reuses for the open History entry shows its detail
    // whole as it scrolls back into view, rather than growing it in again,
    // and so does a row the list builds afresh for it, as it does with no
    // row set aside to reuse.
    void aReusedRowShowsTheOpenEntryWhole()
    {
        ApplicationController controller(true);
        QVERIFY(seedLongLists(controller, QDateTime::currentDateTime()));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"),
                                                                                QStringLiteral("Navigation"));
        QVERIFY(navigation);
        navigation->go(QStringLiteral("history"));
        // Once the page it left, and its scroll view, are gone.
        QQuickItem *view = nullptr;
        QTRY_VERIFY([&] {
            QList<QQuickItem *> views;
            for (QList<QQuickItem *> items{main->contentItem()}; !items.isEmpty();) {
                QQuickItem *item = items.takeLast();
                items += item->childItems();
                if (item->objectName() == u"pageScroll") {
                    views.append(item);
                }
            }
            view = views.size() == 1 ? views.first() : nullptr;
            return view && view->property("count").toInt() > 80;
        }());
        letSettle();
        // The list's third row, and its detail once it opens.
        QList<QQuickItem *> listed;
        for (QList<QQuickItem *> items{view}; !items.isEmpty();) {
            QQuickItem *item = items.takeLast();
            items += item->childItems();
            if (item->objectName().startsWith(u"historyRow_") && item->isVisible()) {
                listed.append(item);
            }
        }
        std::ranges::sort(listed, {}, [](QQuickItem *item) { return item->mapToScene(QPointF()).y(); });
        QVERIFY(listed.size() > 3);
        const qint64 id = listed.at(2)->objectName().sliced(QStringLiteral("historyRow_").size()).toLongLong();
        QVERIFY(id > 0);
        const auto detail = [&]() -> QQuickItem * {
            QQuickItem *row = findItem(view, QStringLiteral("historyRow_%1").arg(id));
            if (!row || !row->isVisible()) {
                return nullptr;
            }
            const QList<QQuickItem *> parts = row->parentItem()->childItems();
            return parts.last()->property("moving").isValid() ? parts.last() : nullptr;
        };
        QQuickItem *page = view;
        while (page && !page->property("openId").isValid()) {
            page = page->parentItem();
        }
        QVERIFY(page);
        page->setProperty("openId", id);
        QTRY_VERIFY(detail() && detail()->height() > 0 && !detail()->property("moving").toBool());
        const qreal whole = detail()->height();
        const auto step = [&](qreal by) {
            view->setProperty("contentY", view->property("contentY").toReal() + by);
            QTest::qWait(20);
        };
        for (const bool reuse : {true, false}) {
            view->setProperty("reuseItems", reuse);
            for (int i = 0; i < 15; ++i) {
                step(view->height() * 0.8);
            }
            letSettle();
            QVERIFY(!detail());
            // The rows the list holds now, shown or set aside.
            QSet<QQuickItem *> held;
            for (QQuickItem *item : view->property("contentItem").value<QQuickItem *>()->childItems()) {
                held.insert(item);
            }
            for (int i = 0; i < 40 && view->property("contentY").toReal() > view->property("originY").toReal(); ++i) {
                step(-view->height() * 0.3);
                if (QQuickItem *shown = detail()) {
                    QQuickItem *listed = shown;
                    while (listed->parentItem() != view->property("contentItem").value<QQuickItem *>()) {
                        listed = listed->parentItem();
                    }
                    QVERIFY2(qFuzzyCompare(shown->height(), whole),
                             qPrintable(QStringLiteral("%1, a row %2 for entry %3: its detail %4 of %5 high, open %6, moving %7")
                                            .arg(reuse ? QStringLiteral("reusing") : QStringLiteral("building afresh"),
                                                 held.contains(listed) ? QStringLiteral("held before") : QStringLiteral("built now"))
                                            .arg(listed->property("entry").toMap().value(QStringLiteral("id")).toLongLong())
                                            .arg(shown->height())
                                            .arg(whole)
                                            .arg(shown->property("open").toBool())
                                            .arg(shown->property("moving").toBool())));
                }
            }
            QVERIFY(detail());
        }
    }

    // Vocabulary keeps its place while its entries change under the view:
    // a delete, an entry's new use count and an entry put back move only
    // the rows they touch, and the row deleted fades out. History keeps its
    // place as a new dictation arrives.
    void listsKeepTheirPlaceAsEntriesChange()
    {
        ApplicationController controller(true);
        QVERIFY(seedLongLists(controller, QDateTime::currentDateTime()));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"),
                                                                                QStringLiteral("Navigation"));
        QVERIFY(navigation);
        // Opens pageId and, once the page it left is gone, scrolls its list
        // to its 80th row.
        const auto openScrolled = [&](const QString &pageId) -> QQuickItem * {
            navigation->go(pageId);
            QQuickItem *view = nullptr;
            const bool listed = QTest::qWaitFor([&] {
                QList<QQuickItem *> views;
                for (QList<QQuickItem *> items{main->contentItem()}; !items.isEmpty();) {
                    QQuickItem *item = items.takeLast();
                    items += item->childItems();
                    if (item->objectName() == u"pageScroll") {
                        views.append(item);
                    }
                }
                view = views.size() == 1 ? views.first() : nullptr;
                return view && view->property("count").toInt() > 80;
            });
            if (!listed) {
                return nullptr;
            }
            letSettle();
            QMetaObject::invokeMethod(view, "positionViewAtIndex", Q_ARG(int, 80), Q_ARG(int, 0));
            letSettle();
            return view;
        };
        // The row named prefix… nearest the middle of view, and where it is.
        const auto middleRow = [](QQuickItem *view, const QString &prefix) {
            QQuickItem *found = nullptr;
            qreal best = 1e9;
            for (QList<QQuickItem *> items{view}; !items.isEmpty();) {
                QQuickItem *item = items.takeLast();
                items += item->childItems();
                if (!item->isVisible() || !item->objectName().startsWith(prefix)) {
                    continue;
                }
                const qreal off = std::abs(item->mapToItem(view, QPointF(0, item->height() / 2)).y() - view->height() / 2);
                if (off < best) {
                    best = off;
                    found = item;
                }
            }
            return found;
        };
        const auto sceneY = [](QQuickItem *item) { return item->mapToScene(QPointF()).y(); };
        // Whether item is still where it was, at y.
        const auto stayed = [&sceneY](QQuickItem *item, qreal y) { return std::abs(sceneY(item) - y) < 0.5; };

        QQuickItem *view = openScrolled(QStringLiteral("vocabulary"));
        QVERIFY(view);
        QQuickItem *row = middleRow(view, QStringLiteral("vocab:"));
        QVERIFY(row);
        // The row above the one deleted stays where it was.
        QQuickItem *above = nullptr;
        for (QList<QQuickItem *> items{view}; !items.isEmpty();) {
            QQuickItem *item = items.takeLast();
            items += item->childItems();
            const qreal gap = sceneY(row) - sceneY(item);
            if (item->isVisible() && item->objectName().startsWith(u"vocab:") && gap > 0 && gap < row->height() * 2.5
                && (!above || sceneY(item) > sceneY(above))) {
                above = item;
            }
        }
        QVERIFY(above);
        const QPointer<QQuickItem> kept(above);
        const QString keptName = above->objectName();
        const qreal keptY = sceneY(above);
        QQuickItem *remove = nullptr;
        for (QList<QQuickItem *> items{row}; !items.isEmpty() && !remove;) {
            QQuickItem *item = items.takeLast();
            items += item->childItems();
            remove = item->property("tooltip") == QStringLiteral("Delete") ? item : nullptr;
        }
        QVERIFY(remove);
        // The list's own item for the row, which fades as it goes.
        QQuickItem *listed = row;
        while (listed->parentItem() != view->property("contentItem").value<QQuickItem *>()) {
            listed = listed->parentItem();
        }
        const QPoint onRemove = remove->mapToScene(remove->boundingRect().center()).toPoint();
        QTest::mouseMove(main, onRemove);
        QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, onRemove);
        QTRY_COMPARE(controller.settings()->snapshot().vocabulary.size(), 299);
        QTRY_VERIFY(listed->opacity() < 0.5);
        letSettle();
        QVERIFY(kept);
        QCOMPARE(kept->objectName(), keptName);
        QVERIFY2(stayed(kept, keptY), qPrintable(QString::number(sceneY(kept) - keptY)));
        // A dictation that uses a term changes only its count, and an entry
        // put back, as Undo does, comes in where it was.
        QVERIFY(controller.settings()->edit([](AppSettings &draft) {
            draft.vocabulary.first().frequency += 1;
            return true;
        }));
        letSettle();
        QCOMPARE(kept->objectName(), keptName);
        QVERIFY2(stayed(kept, keptY), qPrintable(QString::number(sceneY(kept) - keptY)));
        QVERIFY(controller.settings()->edit([](AppSettings &draft) {
            draft.vocabulary.insert(100, VocabularyEntry{QStringLiteral("Term put back")});
            return true;
        }));
        QTRY_COMPARE(controller.settings()->snapshot().vocabulary.size(), 300);
        letSettle();
        QCOMPARE(kept->objectName(), keptName);
        QVERIFY2(stayed(kept, keptY), qPrintable(QString::number(sceneY(kept) - keptY)));

        view = openScrolled(QStringLiteral("history"));
        QVERIFY(view);
        row = middleRow(view, QStringLiteral("historyRow_"));
        QVERIFY(row);
        const QPointer<QQuickItem> shown(row);
        const QString shownName = row->objectName();
        const qreal shownY = sceneY(row);
        HistoryEntry newest;
        newest.stats.finishedAt = QDateTime::currentDateTime();
        newest.stats.words = 2;
        newest.kept = HistoryKeep::Text;
        newest.text = QStringLiteral("the newest note");
        auto *history = qmlEngine(main)->singletonInstance<QuickHistory *>(QStringLiteral("Speecher.Backend"),
                                                                          QStringLiteral("History"));
        QVERIFY(history);
        const qint64 newId = controller.history()->add(newest);
        QVERIFY(newId > 0);
        QTRY_COMPARE(history->resultsModel()->indexOf(newId), 0);
        letSettle();
        QVERIFY(shown);
        QCOMPARE(shown->objectName(), shownName);
        QVERIFY2(stayed(shown, shownY), qPrintable(QString::number(sceneY(shown) - shownY)));
    }

    // The Settings dialog opened over History or Vocabulary scrolled far
    // down, and a setting changed in it, leave the list where it was with
    // its rows once Escape closes it. A clear in it that takes the rows in
    // view puts the newest entry left at the top of the view, still
    // scrolling.
    void aSettingChangedOverAListLeavesItWhereItWas()
    {
        ApplicationController controller(true);
        QVERIFY(seedLongLists(controller, QDateTime::currentDateTime()));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        main->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"),
                                                                                QStringLiteral("Navigation"));
        QVERIFY(navigation);
        QQuickItem *settings = findItem(main->contentItem(), QStringLiteral("settingsEntry"));
        QVERIFY(settings);
        const auto press = [main](QQuickItem *item) {
            const QPoint at = item->mapToScene(item->boundingRect().center()).toPoint();
            QTest::mouseMove(main, at);
            QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, at);
        };
        // The rows named prefix… whole in view, top to bottom, each as its
        // name and where it is.
        const auto shownRows = [](QQuickItem *view, const QString &prefix) {
            QList<QQuickItem *> found;
            for (QList<QQuickItem *> items{view}; !items.isEmpty();) {
                QQuickItem *item = items.takeLast();
                items += item->childItems();
                if (item->isVisible() && item->objectName().startsWith(prefix) && insideView(item, view)) {
                    found.append(item);
                }
            }
            std::ranges::sort(found, {}, [](QQuickItem *item) { return item->mapToScene(QPointF()).y(); });
            QStringList shown;
            for (QQuickItem *item : found) {
                shown.append(QStringLiteral("%1@%2").arg(item->objectName()).arg(item->mapToScene(QPointF()).y()));
            }
            return shown;
        };
        const auto where = [](QQuickItem *view) {
            return QStringLiteral("contentY %1, originY %2, contentHeight %3, count %4")
                .arg(view->property("contentY").toReal())
                .arg(view->property("originY").toReal())
                .arg(view->property("contentHeight").toReal())
                .arg(view->property("count").toInt());
        };
        // Opens Settings with a press, flips Rounded corners with
        // changeSetting, runs meanwhile while it shows, and closes it with
        // Escape.
        const auto throughSettings = [&](bool changeSetting, const std::function<void()> &meanwhile = {}) {
            press(settings);
            QTRY_COMPARE(navigation->dialogPage(), QStringLiteral("general"));
            letSettle();
            if (changeSetting) {
                QQuickItem *row = schemaRow(main, QStringLiteral("roundedCorners"));
                QVERIFY(row);
                QQuickItem *control = nullptr;
                for (QList<QQuickItem *> items{row}; !items.isEmpty() && !control;) {
                    QQuickItem *item = items.takeLast();
                    items += item->childItems();
                    control = item->property("checkable").toBool() && item->isVisible() ? item : nullptr;
                }
                QVERIFY(control);
                const bool was = controller.settings()->snapshot().ui.roundedCorners;
                press(control);
                QTRY_COMPARE(controller.settings()->snapshot().ui.roundedCorners, !was);
            }
            if (meanwhile) {
                meanwhile();
            }
            letSettle();
            QTest::keyClick(main, Qt::Key_Escape);
            QTRY_COMPARE(navigation->dialogPage(), QString());
            letSettle();
        };

        for (const auto &[pageId, prefix] : {std::pair{QStringLiteral("history"), QStringLiteral("historyRow_")},
                                            std::pair{QStringLiteral("vocabulary"), QStringLiteral("vocab:")}}) {
            QQuickItem *view = openListPage(main, navigation, pageId);
            QVERIFY(view);
            // Past History's first page of entries.
            QVERIFY(wheelBy(main, view, view->height() * 14) > view->height() * 13);
            const QStringList before = shownRows(view, prefix);
            QVERIFY2(before.size() > 2, qPrintable(before.join(u' ')));
            for (const bool changeSetting : {false, true, true}) {
                throughSettings(changeSetting);
                const QStringList after = shownRows(view, prefix);
                QVERIFY2(after == before, qPrintable(QStringLiteral("%1, %2: before %3; after %4; %5")
                                                         .arg(pageId, changeSetting ? QStringLiteral("changed") : QStringLiteral("unchanged"),
                                                              before.join(u' '), after.join(u' '), where(view))));
            }
        }

        // Every entry from the last in view on is cleared.
        QQuickItem *view = openListPage(main, navigation, QStringLiteral("history"));
        QVERIFY(view);
        // History comes back where the loop left it; this starts at its top.
        QMetaObject::invokeMethod(view, "positionViewAtBeginning");
        letSettle();
        QVERIFY(wheelBy(main, view, view->height() * 14) > view->height() * 13);
        const QStringList before = shownRows(view, QStringLiteral("historyRow_"));
        QVERIFY(before.size() > 2);
        const qint64 last = before.last().section(u'@', 0, 0).sliced(QStringLiteral("historyRow_").size()).toLongLong();
        const QDateTime from = controller.history()->entry(last)->stats.finishedAt;
        throughSettings(false, [&] { QVERIFY(controller.history()->clear(from, QDateTime::currentDateTime().addDays(1), true)); });
        QVERIFY(!controller.history()->entry(last));
        QVERIFY(waitForRest(main, view));
        const QStringList after = shownRows(view, QStringLiteral("historyRow_"));
        // Its row in the list, with its day's heading over it, starts at the
        // top of the view.
        QQuickItem *newest = findItem(view, QStringLiteral("historyRow_%1").arg(last - 1));
        while (newest && newest->parentItem() != view->property("contentItem").value<QQuickItem *>()) {
            newest = newest->parentItem();
        }
        QVERIFY2(!after.isEmpty() && after.first().startsWith(QStringLiteral("historyRow_%1@").arg(last - 1)) && newest
                     && std::abs(newest->mapToItem(view, QPointF()).y()) < 0.5,
                 qPrintable(QStringLiteral("before %1; after %2; %3").arg(before.join(u' '), after.join(u' '), where(view))));
        QVERIFY(wheelBy(main, view, view->height() * 2) > view->height());
    }

    // A long History builds only the rows near the view, however far it
    // scrolls, and scrolling to the end loads every page.
    void historyBuildsOnlyRowsInView()
    {
        qputenv("SPEECHER_INSIGHTS_TODAY", "2026-11-08");
        const auto unpin = qScopeGuard([] { qunsetenv("SPEECHER_INSIGHTS_TODAY"); });
        ApplicationController controller(true);
        controller.history()->clear({}, {}, true);
        constexpr int kept = 1000;
        QList<HistoryEntry> entries;
        for (int i = 0; i < kept; ++i) {
            HistoryEntry entry;
            entry.kind = HistoryKind::Dictation;
            entry.stats.finishedAt = QDateTime(QDate(2026, 11, 8), QTime(9, 0)).addSecs(-600 * (kept - i));
            entry.stats.audioMs = 5000;
            entry.stats.words = 3;
            entry.stats.appName = QStringLiteral("Slack");
            entry.kept = HistoryKeep::Text;
            entry.text = QStringLiteral("note %1").arg(i);
            entry.rawText = entry.text;
            entries.append(entry);
        }
        QVERIFY(controller.history()->addAll(entries));
        QuickSettings settings(&controller);
        settings.set(QStringLiteral("historyKeeps"), QStringLiteral("text"));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"),
                                                                                QStringLiteral("Navigation"));
        auto *history = qmlEngine(main)->singletonInstance<QuickHistory *>(QStringLiteral("Speecher.Backend"),
                                                                          QStringLiteral("History"));
        const auto built = [main] {
            int count = 0;
            QList<QQuickItem *> items{main->contentItem()};
            while (!items.isEmpty()) {
                QQuickItem *item = items.takeLast();
                items += item->childItems();
                count += item->objectName().startsWith(QLatin1String("historyRow_"));
            }
            return count;
        };
        navigation->go(QStringLiteral("history"));
        QTRY_VERIFY(built() > 0);
        QTRY_VERIFY2(built() < 100, qPrintable(QString::number(built())));

        QQuickItem *page = nullptr;
        QTRY_VERIFY((page = findItem(main->contentItem(), QStringLiteral("pageScroll")))
                    && page->property("count").toInt() > 0);
        // To the end, again and again, as each page comes in.
        QTRY_VERIFY_WITH_TIMEOUT(([page, history] {
                                     const qreal end = page->property("originY").toReal()
                                                       + page->property("contentHeight").toReal() - page->height();
                                     page->setProperty("contentY", end);
                                     return history->results().size() == kept;
                                 }()),
                                 20000);
        const qint64 oldest = history->results().last().toMap().value(QStringLiteral("id")).toLongLong();
        QMetaObject::invokeMethod(page, "positionViewAtEnd");
        QTRY_VERIFY(findItem(main->contentItem(), QStringLiteral("historyRow_%1").arg(oldest)));
        QTRY_VERIFY2(built() < 100, qPrintable(QString::number(built())));

        // Down from the search, far below, still reaches the newest row.
        const qint64 newest = history->results().first().toMap().value(QStringLiteral("id")).toLongLong();
        QQuickItem *search = findItem(main->contentItem(), QStringLiteral("historySearch"));
        QVERIFY(search);
        search->forceActiveFocus();
        QTest::keyClick(main, Qt::Key_Down);
        QQuickItem *row = nullptr;
        QTRY_VERIFY((row = findItem(main->contentItem(), QStringLiteral("historyRow_%1").arg(newest))) && row->hasActiveFocus());
        // And Down again steps to the next row.
        QTest::keyClick(main, Qt::Key_Down);
        const qint64 second = history->results().at(1).toMap().value(QStringLiteral("id")).toLongLong();
        QTRY_VERIFY((row = findItem(main->contentItem(), QStringLiteral("historyRow_%1").arg(second))) && row->hasActiveFocus());
    }

    // A History row builds no tooltip or menu until one is wanted, and then
    // shows it: More's tooltip while the pointer rests on it, its menu under
    // it once clicked, and Copy's word that it copied at once.
    void aHistoryRowBuildsItsTipsAndMenuWhenWanted()
    {
        ApplicationController controller(true);
        QVERIFY(seedLongLists(controller, QDateTime::currentDateTime()));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"),
                                                                                QStringLiteral("Navigation"));
        QVERIFY(navigation);
        navigation->go(QStringLiteral("history"));
        // The newest row, once History has loaded and settled. Once drawn,
        // it stays where it is in the page as the page slides in: what
        // lies above it is there from the start, not growing in. Its day's
        // heading comes with the frame after the first.
        QTRY_VERIFY(findItem(main->contentItem(), QStringLiteral("historyRow_300")));
        QSignalSpy drawn(main, &QQuickWindow::frameSwapped);
        QTRY_VERIFY(drawn.size() >= 2);
        QQuickItem *row = findItem(main->contentItem(), QStringLiteral("historyRow_300"));
        QVERIFY(row);
        QQuickItem *page = row;
        while (page && !page->property("listModel").isValid()) {
            page = page->parentItem();
        }
        QVERIFY(page);
        const qreal firstDrawn = row->mapToItem(page, QPointF()).y();
        letSettle();
        QCOMPARE(row->mapToItem(page, QPointF()).y(), firstDrawn);
        QQuickItem *more = nullptr;
        for (QList<QQuickItem *> items{row}; !items.isEmpty() && !more;) {
            QQuickItem *item = items.takeLast();
            items += item->childItems();
            more = item->property("tooltip") == QStringLiteral("More") ? item : nullptr;
        }
        QVERIFY(more);
        const auto tips = [row] {
            const QList<QObject *> objects = row->parentItem()->findChildren<QObject *>();
            return std::ranges::count_if(objects, [](QObject *object) { return object->inherits("QQuickToolTip"); });
        };
        QCOMPARE(tips(), 0);
        const auto shownPopup = [main](const char *property) -> QObject * {
            for (QList<QQuickItem *> items{main->contentItem()}; !items.isEmpty();) {
                QQuickItem *item = items.takeLast();
                items += item->childItems();
                if (item->isVisible() && item->parent() && item->parent()->property(property).isValid()
                    && qstrcmp(item->metaObject()->className(), "QQuickPopupItem") == 0) {
                    return item->parent();
                }
            }
            return nullptr;
        };
        const QPoint at = more->mapToScene(more->boundingRect().center()).toPoint();
        // More's HoverTip, the Loader that builds its Tip.
        QObject *hoverTip = nullptr;
        for (QObject *child : more->children()) {
            hoverTip = child->property("_built").isValid() ? child : hoverTip;
        }
        QVERIFY(hoverTip);
        // The page slides in as it opens, and More with it, which would
        // slide it out from under a pointer that came to rest on it.
        QQuickItem *view = row;
        while (view && view->objectName() != QLatin1String("pageScroll")) {
            view = view->parentItem();
        }
        QVERIFY(view);
        QVERIFY(waitForStill(main, more));
        // On a failure, whether hovering flickered, which restarts the tip's
        // delay each time, and whether the page or its list moved meanwhile,
        // frame by frame.
        const PropertyTrace trace({{QStringLiteral("hovered"), more, "hovered"},
                                   {QStringLiteral("shown"), hoverTip, "shown"},
                                   {QStringLiteral("built"), hoverTip, "_built"},
                                   {QStringLiteral("page y"), view->parentItem(), "y"},
                                   {QStringLiteral("contentY"), view, "contentY"},
                                   {QStringLiteral("originY"), view, "originY"}},
                                  main);
        const LastMouseMove pointer(main);
        // The pointer comes onto the row, then onto More. Qt drops a move to
        // where the pointer already is, which an earlier test may have left
        // it at.
        QTest::mouseMove(main, row->mapToScene(QPointF(row->width() * 0.3, row->height() / 2)).toPoint());
        QTest::mouseMove(main, at);
        QTRY_VERIFY(more->property("hovered").toBool());
        // The Tip itself, which shows once its delay has passed.
        const auto moreTip = [hoverTip] { return hoverTip->property("item").value<QObject *>(); };
        QTRY_VERIFY2_WITH_TIMEOUT(moreTip() && moreTip()->property("visible").toBool()
                                      && moreTip()->property("text") == QStringLiteral("More"),
                                  qPrintable(QStringLiteral("hovered %1, tip %2, visible %3, text \"%4\", pointer at %5,%6 "
                                                            "in the window, More's center at %7,%8")
                                                 .arg(more->property("hovered").toBool())
                                                 .arg(moreTip() ? "built" : "none")
                                                 .arg(moreTip() && moreTip()->property("visible").toBool())
                                                 .arg(moreTip() ? moreTip()->property("text").toString() : QString())
                                                 .arg(pointer.at.x())
                                                 .arg(pointer.at.y())
                                                 .arg(at.x())
                                                 .arg(at.y())),
                                  15000);
        QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, at);
        QObject *menu = nullptr;
        QTRY_VERIFY((menu = shownPopup("items")));
        QCOMPARE(menu->property("parent").value<QQuickItem *>(), more);
        QVERIFY(menu->property("y").toReal() >= more->height());
        QTest::keyClick(main, Qt::Key_Escape);
        QTRY_VERIFY(!shownPopup("items"));

        QQuickItem *copy = nullptr;
        for (QList<QQuickItem *> items{row}; !items.isEmpty() && !copy;) {
            QQuickItem *item = items.takeLast();
            items += item->childItems();
            copy = item->property("tooltip") == QStringLiteral("Copy") ? item : nullptr;
        }
        QVERIFY(copy);
        QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, copy->mapToScene(copy->boundingRect().center()).toPoint());
        QObject *tip = nullptr;
        QTRY_VERIFY((tip = shownPopup("delay")) && tip->property("text") == QStringLiteral("Copied"));
        QCOMPARE(tip->property("delay").toInt(), 0);
    }

    // History in each of its states: off, keeping stats, nothing kept yet,
    // then a seed's entries, a search that matches nothing, and an entry
    // opened in place.
    void historyStatesLoad_data() { themes(); }
    void historyStatesLoad()
    {
        QFETCH(QString, theme);
        qputenv("SPEECHER_INSIGHTS_TODAY", "2026-11-08");
        const auto unpin = qScopeGuard([] {
            qunsetenv("SPEECHER_INSIGHTS_TODAY");
            qunsetenv("SPEECHER_HISTORY_SEED");
        });
        const auto rows = [](QQuickItem *root) {
            QList<QQuickItem *> found;
            QList<QQuickItem *> items{root};
            while (!items.isEmpty()) {
                QQuickItem *item = items.takeLast();
                items += item->childItems();
                if (item->objectName().startsWith(QLatin1String("historyRow_")) && item->isVisible()) {
                    found.append(item);
                }
            }
            return found;
        };
        {
            ApplicationController controller(true);
            controller.history()->clear({}, {}, true);
            QuickSettings settings(&controller);
            settings.set(QStringLiteral("themeControl"), theme);
            TrayIcon tray(&controller);
            QuickFrontEnd ui(&controller, &tray);
            ui.showMainWindow();
            QQuickWindow *main = openWindow("Main");
            QVERIFY(main && QTest::qWaitForWindowExposed(main));
            auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"),
                                                                                    QStringLiteral("Navigation"));
            QList<std::pair<QString, std::function<void()>>> steps;
            for (const QString keeps : {QStringLiteral("nothing"), QStringLiteral("stats"), QStringLiteral("text")}) {
                steps.append({QStringLiteral("history keeps ") + keeps, [&settings, navigation, keeps, main, rows] {
                                  settings.set(QStringLiteral("historyKeeps"), keeps);
                                  navigation->go(QStringLiteral("history"));
                                  QCOMPARE(navigation->current(), QStringLiteral("history"));
                                  QVERIFY(rows(main->contentItem()).isEmpty());
                              }});
            }
            runSteps(steps, main);
        }
        if (QTest::currentTestFailed()) {
            return;
        }

        qputenv("SPEECHER_HISTORY_SEED", QFINDTESTDATA("data/history/seed.json").toUtf8());
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        settings.set(QStringLiteral("themeControl"), theme);
        settings.set(QStringLiteral("historyKeeps"), QStringLiteral("text"));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"),
                                                                                QStringLiteral("Navigation"));
        QQuickItem *search = nullptr;
        runSteps({
            {QStringLiteral("history results"), [navigation, main, rows, &search] {
                 navigation->go(QStringLiteral("history"));
                 QTRY_COMPARE(rows(main->contentItem()).size(), 8);
                 QVERIFY((search = findItem(main->contentItem(), QStringLiteral("historySearch"))));
             }},
            {QStringLiteral("history search"), [main, rows, &search] {
                 search->setProperty("text", QStringLiteral("deck"));
                 QTRY_COMPARE(rows(main->contentItem()).size(), 1);
             }},
            {QStringLiteral("history no match"), [main, rows, &search] {
                 search->setProperty("text", QStringLiteral("zzz no such words"));
                 QTRY_VERIFY(rows(main->contentItem()).isEmpty());
             }},
            {QStringLiteral("history open entry"), [main, rows, &search] {
                 search->setProperty("text", QString());
                 QTRY_COMPARE(rows(main->contentItem()).size(), 8);
                 QQuickItem *newest = findItem(main->contentItem(), QStringLiteral("historyRow_8"));
                 QVERIFY(newest);
                 QMetaObject::invokeMethod(newest, "clicked");
                 QTRY_VERIFY(newest->property("selected").toBool());
             }},
            // Recordings' "All recordings in History" lands filtered to them.
            {QStringLiteral("history of recordings"), [navigation, main, rows] {
                 navigation->goToRow(QStringLiteral("history"), QStringLiteral("historyKind:recording"));
                 QTRY_COMPARE(rows(main->contentItem()).size(), 1);
                 QCOMPARE(findItem(main->contentItem(), QStringLiteral("historyKind"))->property("currentId").toString(),
                          QStringLiteral("recording"));
             }},
            {QStringLiteral("home with history"), [navigation] { navigation->go(QStringLiteral("home")); }},
        },
                 main);
    }

    // Recordings in each state of a real recording, over fake inputs and a
    // fake speech service: idle with a recent one, refused while no speech
    // service can record, starting, recording with call audio reconnecting,
    // and stopping; then the popup's pill while it records and once it is
    // saved.
    void recordingStatesLoad_data() { themes(); }
    void recordingStatesLoad()
    {
        QFETCH(QString, theme);
        const auto platform = std::make_shared<RecordingPlatform>();
        ApplicationController controller(true, platform);
        controller.history()->clear({}, {}, true);
        forgetRecordings(controller);
        const auto forget = qScopeGuard([&controller] { forgetRecordings(controller); });
        QList<QPointer<test::FakeSpeechTranscriber>> streams;
        bool connects = false;
        controller.providerRegistry()->registerSpeechProvider(
            {QStringLiteral("codex"), QStringLiteral("Codex dictation")}, [&streams, &connects](QObject *parent) {
                auto *codex = new test::FakeSpeechTranscriber(parent);
                codex->providerId = QStringLiteral("codex");
                codex->streamsFinals = true;
                codex->autoCompleteOnFinish = false;
                codex->onStartAttempt = [codex, &connects] {
                    if (connects) {
                        codex->emitConnected();
                    }
                };
                streams << codex;
                return codex;
            });
        QTemporaryDir folder;
        controller.settings()->edit([&folder](AppSettings &draft) {
            draft.setupCompleted = true;
            draft.speech.services.order = {QStringLiteral("local")};
            draft.recording.folder = folder.path();
            return true;
        });
        controller.settings()->setRecordingConsentNoticeShown(true);
        // A recording from yesterday, for Recent recordings.
        HistoryEntry past;
        past.kind = HistoryKind::Recording;
        past.startedAt = QDateTime::currentDateTime().addDays(-1);
        past.title = QStringLiteral("Design review");
        past.transcriptPath = folder.filePath(QStringLiteral("design-review.md"));
        past.kept = HistoryKeep::Text;
        past.outcome = HistoryOutcome::Complete;
        const qint64 pastId = controller.history()->add(past);
        controller.history()->appendLine(pastId, {4000, QStringLiteral("me"), QStringLiteral("Can everyone see the board?")});
        controller.history()->finishRecording(pastId, past.startedAt.addSecs(18 * 60), 18 * 60 * 1000, {}, {});
        QuickSettings settings(&controller);
        settings.set(QStringLiteral("themeControl"), theme);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"),
                                                                                QStringLiteral("Navigation"));
        RecordingSession *recording = controller.recording();
        const auto streamsRunning = [&streams] {
            return std::count_if(streams.cbegin(), streams.cend(),
                                 [](const QPointer<test::FakeSpeechTranscriber> &s) { return s && s->startCalls > 0; });
        };
        runSteps({
            {QStringLiteral("recordings refused"), [navigation, main] {
                 navigation->go(QStringLiteral("recordings"));
                 QTRY_VERIFY(findItem(main->contentItem(), QStringLiteral("recordingRefusal")));
             }},
            {QStringLiteral("recordings idle"), [&controller, main] {
                 controller.settings()->edit([](AppSettings &draft) {
                     draft.speech.services.order = {QStringLiteral("codex"), QStringLiteral("local")};
                     return true;
                 });
                 QQuickItem *record = findItem(main->contentItem(), QStringLiteral("recordButton"));
                 QVERIFY(record);
                 QTRY_VERIFY(record->isEnabled());
             }},
            {QStringLiteral("recordings starting"), [main, recording, &streamsRunning] {
                 findItem(main->contentItem(), QStringLiteral("recordingName"))->setProperty("text", QStringLiteral("Weekly sync"));
                 QMetaObject::invokeMethod(findItem(main->contentItem(), QStringLiteral("recordButton")), "clicked");
                 QTRY_COMPARE(recording->phase(), RecordingSession::Phase::Starting);
                 QTRY_COMPARE(streamsRunning(), 2);
             }},
            {QStringLiteral("recordings recording, call audio reconnecting"), [&] {
                 for (const QPointer<test::FakeSpeechTranscriber> &stream : std::as_const(streams)) {
                     if (stream && stream->startCalls > 0) {
                         stream->emitConnected();
                     }
                 }
                 QTRY_COMPARE(recording->phase(), RecordingSession::Phase::Recording);
                 test::FakeSpeechTranscriber *me = streams.at(streams.size() - 2);
                 test::FakeSpeechTranscriber *them = streams.last();
                 me->emitFinalText(QStringLiteral("So the fix is on the branch already."));
                 them->emitFinalText(QStringLiteral("Great, can you link it in the channel?"));
                 me->emitFinalText(QStringLiteral("Sure, give me a second."));
                 emit platform->microphone->levelChanged(0.6f);
                 emit platform->systemAudio->levelChanged(0.3f);
                 connects = false;
                 them->emitFailure(QStringLiteral("Connection reset"), true);
                 QTRY_COMPARE(recording->status().streams.last().state, RecordingStreamStatus::State::Reconnecting);
                 QCOMPARE(recording->status().title, QStringLiteral("Weekly sync"));
             }},
            {QStringLiteral("home while recording"), [navigation, main] {
                 navigation->go(QStringLiteral("home"));
                 QTRY_VERIFY(findItem(main->contentItem(), QStringLiteral("homeRecording")));
             }},
            {QStringLiteral("recordings stopping"), [navigation, main, recording] {
                 navigation->go(QStringLiteral("recordings"));
                 QQuickItem *stop = nullptr;
                 QTRY_VERIFY((stop = findItem(main->contentItem(), QStringLiteral("stopRecording"))));
                 QMetaObject::invokeMethod(stop, "clicked");
                 QTRY_COMPARE(recording->phase(), RecordingSession::Phase::Stopping);
             }},
        },
                 main);
        if (QTest::currentTestFailed()) {
            return;
        }

        // The pill, over a fresh recording, then saved once it stops.
        QQuickWindow *popup = openWindow("PopupWindow");
        QVERIFY(popup);
        const auto grabPopup = [popup, &theme](const QString &step) {
            if (captureDir().isEmpty()) {
                return;
            }
            letSettle();
            QVERIFY(QDir().mkpath(captureDir()));
            QVERIFY(popup->grabWindow().save(QDir(captureDir()).filePath(theme + QStringLiteral("-popup-") + step + QStringLiteral(".png"))));
        };
        for (const QPointer<test::FakeSpeechTranscriber> &stream : std::as_const(streams)) {
            if (stream && stream->startCalls > 0) {
                stream->emitCompletion();
            }
        }
        QTRY_COMPARE(recording->phase(), RecordingSession::Phase::Off);
        QQuickItem *pill = findItem(popup->contentItem(), QStringLiteral("recordingPill"));
        QVERIFY(pill);
        QTRY_VERIFY(popup->isVisible());
        QTRY_COMPARE(findItem(popup->contentItem(), QStringLiteral("recordingPillText"))->property("text").toString(),
                     QStringLiteral("Saved"));
        grabPopup(QStringLiteral("saved"));
        connects = true;
        QuickRecording *quick = qmlEngine(main)->singletonInstance<QuickRecording *>(QStringLiteral("Speecher.Backend"),
                                                                                     QStringLiteral("Recording"));
        quick->start(QString());
        QTRY_COMPARE(recording->phase(), RecordingSession::Phase::Recording);
        QTRY_VERIFY(findItem(popup->contentItem(), QStringLiteral("recordingPillText"))
                        ->property("text").toString().startsWith(QStringLiteral("Recording ")));
        QVERIFY(pill->property("shown").toBool());
        grabPopup(QStringLiteral("recording"));
        // Recent recordings lists both, newest first, in History's rows.
        QTRY_VERIFY(findItem(main->contentItem(), QStringLiteral("historyRow_") + QString::number(pastId)));
        for (const QPointer<test::FakeSpeechTranscriber> &stream : std::as_const(streams)) {
            if (stream) {
                stream->autoCompleteOnFinish = true;
            }
        }
        recording->stop();
        QTRY_COMPARE(recording->phase(), RecordingSession::Phase::Off);

        // In History, a recording is a row; a search lists its lines that
        // match, and opening it reads it.
        QQuickItem *search = nullptr;
        runSteps({
            {QStringLiteral("history with recordings"), [navigation, main, &search, pastId] {
                 navigation->go(QStringLiteral("history"));
                 QTRY_VERIFY(findItem(main->contentItem(), QStringLiteral("historyRow_") + QString::number(pastId)));
                 QVERIFY((search = findItem(main->contentItem(), QStringLiteral("historySearch"))));
                 search->setProperty("text", QStringLiteral("board"));
             }},
            {QStringLiteral("history recording reader"), [navigation, main, pastId] {
                 navigation->goToRow(QStringLiteral("history"), QStringLiteral("recording:") + QString::number(pastId));
                 QTRY_VERIFY(findItem(main->contentItem(), QStringLiteral("deleteEntry")));
             }},
        },
                 main);
    }

    // The session signals only a stream's first lost audio, so Recording
    // reads the count again on its clock. With a result time of 0, the pill
    // goes when the recording stops, with no Saved.
    void aRecordingsLostAudioCountsOnAndAZeroResultTimeSkipsSaved()
    {
        const auto platform = std::make_shared<RecordingPlatform>();
        ApplicationController controller(true, platform);
        forgetRecordings(controller);
        const auto forget = qScopeGuard([&controller] { forgetRecordings(controller); });
        QPointer<test::FakeSpeechTranscriber> stream;
        controller.providerRegistry()->registerSpeechProvider(
            {QStringLiteral("codex"), QStringLiteral("Codex dictation")}, [&stream](QObject *parent) {
                stream = new test::FakeSpeechTranscriber(parent);
                stream->providerId = QStringLiteral("codex");
                stream->streamsFinals = true;
                // Stopping waits this long for the stream that is down.
                stream->utteranceAnswerTimeout = 100;
                return stream.data();
            });
        QTemporaryDir folder;
        controller.settings()->edit([&folder](AppSettings &draft) {
            draft.setupCompleted = true;
            draft.speech.services.order = {QStringLiteral("codex")};
            draft.recording.folder = folder.path();
            draft.recording.systemAudio = false;
            draft.output.completionStatusDurationMs = 0;
            return true;
        });
        controller.settings()->setRecordingConsentNoticeShown(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        RecordingSession *recording = controller.recording();
        QuickRecording quick(&controller);
        quick.start(QString());
        QTRY_VERIFY(stream && stream->startCalls > 0);
        stream->emitConnected();
        QTRY_COMPARE(recording->phase(), RecordingSession::Phase::Recording);
        QQuickWindow *popup = nullptr;
        QTRY_VERIFY((popup = openWindow("PopupWindow")));
        QQuickItem *pill = findItem(popup->contentItem(), QStringLiteral("recordingPill"));
        QVERIFY(pill);

        // Down, with ten minutes waiting and two seconds past them lost.
        stream->emitFailure(QStringLiteral("Connection reset"), true);
        QTRY_COMPARE(recording->status().streams.first().state, RecordingStreamStatus::State::Reconnecting);
        const QByteArray second(32000, '\0');
        for (int i = 0; i < 10 * 60 + 2; ++i) {
            platform->microphone->pushAudio(second);
        }
        const auto lostAudioMs = [&quick] { return quick.streams().first().toMap().value(QStringLiteral("lostAudioMs")).toLongLong(); };
        QTRY_COMPARE(lostAudioMs(), 2000);
        QSignalSpy problems(&quick, &QuickRecording::problemsChanged);
        platform->microphone->pushAudio(second);
        QCOMPARE(recording->status().streams.first().lostAudioMs, 3000);
        QTRY_VERIFY_WITH_TIMEOUT(!problems.isEmpty(), 2000);
        QCOMPARE(lostAudioMs(), 3000);

        recording->stop();
        QTRY_COMPARE(recording->phase(), RecordingSession::Phase::Off);
        QVERIFY(!pill->property("saved").toBool());
        QTRY_VERIFY(!pill->property("shown").toBool());
    }

    void everySetupStepLoads_data() { themes(); }
    // A profile's panel and an App's editor link to the vocabulary limited to
    // them, and Vocabulary then lists only that, a correction learned in
    // the App included, with the way back. A limit reads the same way for a
    // profile and an App.
    void profilesAndAppsShowTheVocabularyLimitedToThem()
    {
        ApplicationController controller(true);
        controller.settings()->edit([](AppSettings &draft) {
            draft.apps.apps = {test::idApp(QStringLiteral("org.kde.kate"))};
            VocabularyEntry anywhere{QStringLiteral("Kubernetes")};
            anywhere.id = QStringLiteral("anywhere");
            VocabularyEntry forWork = test::replacementEntry(QStringLiteral("sig"), QStringLiteral("Regards"));
            forWork.id = QStringLiteral("for-work");
            forWork.profiles = {WritingProfile::Work};
            draft.vocabulary = {anywhere, forWork,
                                test::learnedEntry(QStringLiteral("cute"), QStringLiteral("Qt"), QStringLiteral("ORG.KDE.KATE"),
                                                   QStringLiteral("learned-kate"))};
            return true;
        });
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);

        navigation->goToRow(QStringLiteral("writing"), QStringLiteral("profile:work"));
        QQuickItem *panel = nullptr;
        QTRY_VERIFY((panel = findItem(main->contentItem(), QStringLiteral("profilePanel"))) && panel->property("shown").toBool());
        QQuickItem *link = findItem(panel, QStringLiteral("profileVocabulary"));
        QVERIFY(link);
        QVERIFY(link->property("plainText").toString().startsWith(QLatin1String("1 vocabulary entry is limited to this profile.")));
        QMetaObject::invokeMethod(link, "activated");
        QTRY_COMPARE(navigation->current(), QStringLiteral("vocabulary"));
        QCOMPARE(navigation->returnTo(), QStringLiteral("writing"));
        QTRY_VERIFY(findItem(main->contentItem(), QStringLiteral("vocab:for-work")));
        QVERIFY(!findItem(main->contentItem(), QStringLiteral("vocab:anywhere")));
        QVERIFY(!findItem(main->contentItem(), QStringLiteral("vocab:learned-kate")));
        QCOMPARE(findItem(main->contentItem(), QStringLiteral("vocabularyLimitFilter"))->property("currentId").toString(),
                 QStringLiteral("profile/work"));
        QCOMPARE(findItem(findItem(main->contentItem(), QStringLiteral("vocab:for-work")), QStringLiteral("vocabularyLimits"))
                     ->property("text").toString(),
                 QStringLiteral("Only with Work"));

        navigation->goToRow(QStringLiteral("writing"), QStringLiteral("appentry:app:org.kde.kate"));
        QQuickItem *kate = nullptr;
        QTRY_VERIFY((kate = findItem(main->contentItem(), QStringLiteral("appentry:app:org.kde.kate"))));
        QQuickItem *show = nullptr;
        QTRY_VERIFY((show = findItem(kate->parentItem(), QStringLiteral("appVocabulary"))));
        QMetaObject::invokeMethod(show, "clicked");
        QTRY_COMPARE(navigation->current(), QStringLiteral("vocabulary"));
        QTRY_VERIFY(findItem(main->contentItem(), QStringLiteral("vocab:learned-kate")));
        // Work's row leaves the list; the list keeps rows it put aside to
        // reuse, hidden.
        const auto listed = [main](const QString &name) {
            QQuickItem *row = findItem(main->contentItem(), name);
            return row && row->isVisible();
        };
        QTRY_VERIFY(!listed(QStringLiteral("vocab:for-work")));
        QVERIFY(!listed(QStringLiteral("vocab:anywhere")));
        QCOMPARE(findItem(findItem(main->contentItem(), QStringLiteral("vocab:learned-kate")), QStringLiteral("vocabularyLimits"))
                     ->property("text").toString(),
                 QStringLiteral("Only in org.kde.kate"));
    }

    void learnedSpellingsShowWithoutProofMarksAlongsideLearnedReplacements()
    {
        ApplicationController controller(true);
        QVERIFY(controller.settings()->edit([](AppSettings &draft) {
            VocabularyEntry spelling{QStringLiteral("Kubernetes"), QStringLiteral("learned")};
            spelling.id = QStringLiteral("spelling");
            spelling.evidenceCount = 1;
            draft.vocabulary = {spelling, test::learnedEntry(QStringLiteral("cute"), QStringLiteral("Qt"), {},
                                                             QStringLiteral("learned"))};
            return true;
        }));
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"),
                                                                                QStringLiteral("Navigation"));
        QVERIFY(navigation);
        navigation->goToRow(QStringLiteral("vocabulary"), QStringLiteral("learnedCorrections"));
        QQuickItem *spelling = nullptr;
        QQuickItem *learned = nullptr;
        QTRY_VERIFY((spelling = findItem(main->contentItem(), QStringLiteral("vocab:spelling")))
                    && (learned = findItem(main->contentItem(), QStringLiteral("vocab:learned"))));
        QVERIFY(!findItem(spelling, QStringLiteral("vocabularyProof")));
        QQuickItem *proof = findItem(learned, QStringLiteral("vocabularyProof"));
        QVERIFY(proof && proof->isVisible() && proof->height() > 0);
        QTextDocument document;
        document.setHtml(proof->property("_html").toString());
        QCOMPARE(document.toPlainText(), QStringLiteral("cute Qt"));
    }

    // Add app's picker is built the first time it opens: Vocabulary holds
    // none until then. Each time it opens, its search starts empty and has
    // focus.
    void theAppPickerIsBuiltWhenItFirstOpens()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"),
                                                                                QStringLiteral("Navigation"));
        QVERIFY(navigation);
        navigation->go(QStringLiteral("vocabulary"));
        QQuickItem *editor = nullptr;
        QTRY_VERIFY((editor = findItem(main->contentItem(), QStringLiteral("vocabularyEditor"))));
        QVERIFY(!findItem(main->contentItem(), QStringLiteral("appPickerSearch")));
        QVERIFY(QMetaObject::invokeMethod(editor, "pickApp"));
        QQuickItem *search = findItem(main->contentItem(), QStringLiteral("appPickerSearch"));
        QVERIFY(search);
        QTRY_VERIFY(search->hasActiveFocus());
        QCOMPARE(search->property("text").toString(), QString());
        search->setProperty("text", QStringLiteral("kate"));
        QVERIFY(QMetaObject::invokeMethod(editor, "pickApp"));
        QCOMPARE(search->property("text").toString(), QString());
    }

    // One editor takes every kind: an entry a link opens shows in it, and
    // giving a spelling something to write turns it into a replacement.
    void theEditorTurnsASpellingIntoAReplacement()
    {
        ApplicationController controller(true);
        controller.settings()->edit([](AppSettings &draft) {
            VocabularyEntry entry{QStringLiteral("kay eight s")};
            entry.id = QStringLiteral("k8s");
            draft.vocabulary = {entry};
            return true;
        });
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main);
        QVERIFY(QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Navigation"));
        QVERIFY(navigation);

        navigation->goToRow(QStringLiteral("vocabulary"), QStringLiteral("vocab:k8s"));
        QQuickItem *editor = nullptr;
        QTRY_VERIFY((editor = findItem(main->contentItem(), QStringLiteral("vocabularyEditor"))));
        QTRY_VERIFY(editor->property("open").toBool());
        QCOMPARE(findItem(editor, QStringLiteral("vocabularySay"))->property("text").toString(), QStringLiteral("kay eight s"));
        findItem(editor, QStringLiteral("vocabularyWrite"))->setProperty("text", QStringLiteral("K8s"));
        QMetaObject::invokeMethod(editor, "saved");
        QTRY_VERIFY(!editor->property("open").toBool());
        const QList<VocabularyEntry> saved = controller.settings()->snapshot().vocabulary;
        QCOMPARE(saved.size(), 1);
        QCOMPARE(saved.first().id, QStringLiteral("k8s"));
        QCOMPARE(saved.first().replacement, QStringLiteral("K8s"));
    }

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

    // Refinement passes with None or a service that works; one that can't
    // clean up yet holds the step and says why, so setup can't call it done.
    // A first run's Refinement step shows the services in order, with each
    // one's model, thinking and speed folded away until asked for.
    void setupRefinementFoldsEachServicesChoices()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showSetupAssistant(SetupAssistantPage::All);
        QQuickWindow *setup = openWindow("SetupAssistant");
        QVERIFY(setup);
        QVERIFY(QTest::qWaitForWindowExposed(setup));
        const QJSValue steps = setup->property("steps").value<QJSValue>();
        for (int i = 0; i < steps.property(QStringLiteral("length")).toInt(); ++i) {
            if (steps.property(i).property(QStringLiteral("id")).toString() == QLatin1String("refinement")) {
                setup->setProperty("step", i);
            }
        }
        QQuickItem *show = nullptr;
        QTRY_VERIFY((show = findItem(setup->contentItem(), QStringLiteral("showServiceChoices"))));
        QQuickItem *model = nullptr;
        QTRY_VERIFY((model = findItem(setup->contentItem(), QStringLiteral("serviceModel"))));
        QTRY_VERIFY(!model->isVisible());
        QVERIFY(QMetaObject::invokeMethod(show, "clicked"));
        QTRY_VERIFY(model->isVisible());
    }

    void setupRefinementPassesOnlyWhenCleanupWorks()
    {
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        settings.set(QStringLiteral("refinementServices"), test::serviceOrder({QStringLiteral("endpoint")}));
        settings.set(QStringLiteral("refinementEndpointUrl"), QString());
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showSetupAssistant(SetupAssistantPage::All);
        QQuickWindow *setup = openWindow("SetupAssistant");
        QVERIFY(setup);
        const auto refinement = [setup] {
            const QJSValue steps = setup->property("steps").value<QJSValue>();
            for (int i = 0; i < steps.property(QStringLiteral("length")).toInt(); ++i) {
                if (steps.property(i).property(QStringLiteral("id")).toString() == QLatin1String("refinement")) {
                    return steps.property(i);
                }
            }
            return QJSValue();
        };
        QVERIFY(!refinement().property(QStringLiteral("done")).toBool());
        QVERIFY(refinement().property(QStringLiteral("verdict")).toString() != QLatin1String("Custom Endpoint"));

        settings.set(QStringLiteral("refinementEnabled"), false);
        QTRY_VERIFY(refinement().property(QStringLiteral("done")).toBool());
        QCOMPARE(refinement().property(QStringLiteral("verdict")).toString(), QStringLiteral("None"));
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

    // Ready shows Home's readiness card over setup's draft: a delivery step
    // turned off in setup changes what it says of Pasting at once, as
    // System's outcome does, while the saved step stays on.
    void setupReadyShowsHomesReadinessOverTheDraft()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showSetupAssistant(SetupAssistantPage::All);
        QQuickWindow *setup = openWindow("SetupAssistant");
        QVERIFY(setup);
        QVERIFY(QTest::qWaitForWindowExposed(setup));
        setup->setProperty("step", setup->property("steps").value<QJSValue>().property(QStringLiteral("length")).toInt() - 1);
        QQmlEngine *engine = qmlEngine(setup);
        auto *settings = engine->singletonInstance<QuickSettings *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Settings"));
        auto *system = engine->singletonInstance<QuickSystem *>(QStringLiteral("Speecher.Backend"), QStringLiteral("System"));
        QVERIFY(settings && system);
        QObject *readiness = nullptr;
        QTRY_VERIFY((readiness = findItem(setup->contentItem(), QStringLiteral("readiness"))));
        QVERIFY(readiness->property("inSetup").toBool());
        const auto pastingNeeded = [readiness] { return readiness->property("pastingNeeded").toBool(); };

        QVERIFY(controller.settings()->dictationSnapshot().output.steps.keep);
        settings->set(QStringLiteral("keepOnClipboard"), false);
        QCOMPARE(pastingNeeded(), system->pastingOutcome() == QLatin1String("nothing"));
        settings->set(QStringLiteral("insertThroughAccessibility"), false);
        settings->set(QStringLiteral("pressPasteKeys"), false);
        QCOMPARE(pastingNeeded(), system->pastingOutcome() == QLatin1String("nothing"));
        QVERIFY(controller.settings()->dictationSnapshot().output.steps.keep);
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

    // Listening, the popup shows the reflected range, or in Boring mode the
    // level bars and the record dot, and switches as the setting changes.
    // The bars show only where the range would: listening and paused, not
    // while starting, renewing a sign-in or transcribing.
    void boringModeShowsLevelBars()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        DictationSession *session = controller.session();
        emit session->stateChanged(DictationState::Listening);
        emit session->popupShowRequested(1);
        QQuickWindow *popup = openWindow("PopupWindow");
        QVERIFY(popup);
        QVERIFY(QTest::qWaitForWindowExposed(popup));
        auto *settings = qmlEngine(popup)->singletonInstance<QuickSettings *>(QStringLiteral("Speecher.Backend"), QStringLiteral("Settings"));
        QVERIFY(settings);
        QQuickItem *range = findItem(popup->contentItem(), QStringLiteral("range"));
        QQuickItem *bars = findItem(popup->contentItem(), QStringLiteral("levelBars"));
        QQuickItem *orb = findItem(popup->contentItem(), QStringLiteral("orb"));
        QVERIFY(range && bars && orb);
        const auto showsRange = [&] {
            return range->opacity() == 1 && !bars->isVisible() && orb->property("phase").toString().isEmpty();
        };
        const auto showsBars = [&] {
            return range->opacity() == 0 && bars->opacity() == 1 && orb->property("phase").toString() == QLatin1String("listening");
        };

        QTRY_VERIFY(showsRange());
        settings->set(QStringLiteral("boringMode"), true);
        QTRY_VERIFY(showsBars());

        const struct {
            const char *phase;
            std::function<void()> enter;
            bool barsShown;
        } phases[] = {
            {"paused", [session] { emit session->stateChanged(DictationState::Paused); }, true},
            {"renewing", [session] { emit session->popupOAuthRefreshRequested(); }, false},
            {"transcribing", [session] { emit session->stateChanged(DictationState::Stopping); }, false},
            {"starting", [session] { emit session->stateChanged(DictationState::Starting); }, false},
            {"listening", [session] { emit session->stateChanged(DictationState::Listening); }, true},
        };
        for (const auto &phase : phases) {
            qInfo() << "phase:" << phase.phase;
            phase.enter();
            QTRY_COMPARE(bars->isVisible(), phase.barsShown);
            QCOMPARE(range->isVisible(), false);
        }

        // Live words widen the capsule from 280 to 460; the bars are counted
        // once for the new width, not on every frame as it grows, and on no
        // frame show past their own strip, over the clock and buttons.
        QQuickItem *capsule = findItem(popup->contentItem(), QStringLiteral("capsule"));
        QVERIFY(capsule);
        // How far the bars show past their strip's right end.
        const auto overrun = [bars] {
            const qreal shown = bars->clip() ? bars->width() : bars->childrenRect().right();
            return shown - bars->width();
        };
        QSignalSpy recounted(bars, SIGNAL(barsChanged()));
        emit session->previewDisplayChanged(QStringLiteral("Quick update on the launch"));
        QElapsedTimer widening;
        widening.start();
        qreal worst = 0;
        while (widening.elapsed() < 1000) {
            worst = std::max(worst, overrun());
            QTest::qWait(5);
        }
        QCOMPARE(capsule->width(), 460.0);
        QCOMPARE(recounted.count(), 1);
        QCOMPARE(worst, 0.0);

        // A follow-up listens under the edit it asks more of, in the wider
        // capsule of a review; the bars fill its strip, listening and paused.
        const auto fillsTheStrip = [bars] {
            const int expected = std::max(8, int(std::floor(bars->width() / 5.5)));
            return bars->isVisible() && bars->property("bars").toInt() == expected;
        };
        SelectionEditReview edit = selectionEditReview(
            QStringLiteral("Can you send me the deck when you get a chance?"),
            QStringLiteral("Can you send me the slides when you can?"), {QStringLiteral("make it shorter")},
            reviewKeysFor(true, true, QString(), QStringLiteral("Ctrl+Space")));
        edit.following = true;
        emit session->popupSelectionEditReviewRequested(edit);
        emit session->previewDisplayChanged(QString());
        QTRY_VERIFY(capsule->width() > 460);
        letSettle();
        QTRY_VERIFY(fillsTheStrip());
        emit session->stateChanged(DictationState::Paused);
        letSettle();
        QTRY_VERIFY(fillsTheStrip());

        settings->set(QStringLiteral("boringMode"), false);
        QTRY_VERIFY(showsRange());
    }

    // The range shows while listening and paused and draws frames only
    // while it changes: on through a pause until it has closed and stilled,
    // and not at all once hidden.
    void rangeShowsListeningAndPausedAndStopsHidden()
    {
        ApplicationController controller(true);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        DictationSession *session = controller.session();
        emit session->stateChanged(DictationState::Listening);
        emit session->popupShowRequested(1);
        QQuickWindow *popup = openWindow("PopupWindow");
        QVERIFY(popup);
        QVERIFY(QTest::qWaitForWindowExposed(popup));
        auto *range = qobject_cast<ReflectedRange *>(findItem(popup->contentItem(), QStringLiteral("range")));
        QVERIFY(range);
        // Its FrameAnimation, which calls advance each frame while it runs.
        const QList<QObject *> children = range->children();
        const auto found = std::ranges::find_if(children, [](QObject *child) { return child->inherits("QQuickFrameAnimation"); });
        QVERIFY(found != children.end());
        QObject *frames = *found;
        const auto drawing = [frames] { return frames->property("running").toBool(); };

        emit session->audioLevelChanged(0.8f);
        QTRY_COMPARE(range->opacity(), 1.0);
        QVERIFY(drawing());
        QTRY_VERIFY(range->voice().history()[0] > 0.3f);

        emit session->stateChanged(DictationState::Paused);
        QTRY_VERIFY(!range->listening());
        QCOMPARE(range->opacity(), 1.0);
        QVERIFY(drawing());
        QTRY_VERIFY_WITH_TIMEOUT(!drawing(), 5000);

        emit session->stateChanged(DictationState::Listening);
        QTRY_VERIFY(drawing());
        emit session->stateChanged(DictationState::Stopping);
        QTRY_VERIFY(!range->isVisible());
        QVERIFY(!drawing());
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
