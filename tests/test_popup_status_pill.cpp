// The Show status pill setting: the time, Pause and Cancel under the popup
// styles that have an animation of their own.
#include "common/test_quick_windows.h"
#include "common/test_suites.h"

#include "app/ApplicationController.h"
#include "core/SettingsStore.h"
#include "dictation/DictationSession.h"
#include "frontend/quick/host/PopupWindowBase.h"
#include "frontend/quick/host/QuickDictation.h"
#include "frontend/quick/host/QuickPopupWindow.h"
#include "frontend/quick/host/QuickRecording.h"
#include "frontend/quick/host/QuickSettings.h"
#include "frontend/quick/host/QuickUpdates.h"
#include "platform/PopupPositioner.h"

#include <QQmlEngine>
#include <QSGRendererInterface>
#include <QSignalSpy>

#include <functional>

using namespace speecher;
using namespace speecher::test;

namespace {

class StillPositioner final : public PopupPositioner {
public:
    using PopupPositioner::PopupPositioner;
    void configurePopup(PopupSurface &) override {}
    void positionBottomCenter(PopupSurface &) override {}
};

QQuickItem *findWhere(QQuickItem *root, const std::function<bool(QQuickItem *)> &matches)
{
    for (QQuickItem *child : root->childItems()) {
        if (matches(child)) {
            return child;
        }
        if (QQuickItem *found = findWhere(child, matches)) {
            return found;
        }
    }
    return nullptr;
}

// A person can see it: neither it nor anything it is in is hidden or faded.
bool seen(const QQuickItem *item)
{
    qreal opacity = 1;
    for (const QQuickItem *at = item; at; at = at->parentItem()) {
        opacity *= at->opacity();
    }
    return item->isVisible() && item->width() > 0 && opacity > 0.95;
}

// The live popup while the session it follows is driven through its signals.
struct Popup {
    explicit Popup(const QString &style, bool pill, bool words)
        : dictation(&controller)
        , recording(&controller)
        , updates(&controller, controller.updates())
    {
        settings.set(QStringLiteral("popupStyle"), style);
        // On by default, so only turning it off is set.
        if (!pill) settings.set(QStringLiteral("showStatusPill"), false);
        settings.set(QStringLiteral("showLiveText"), words);
        // Up to three lines, more than the words here fill.
        settings.set(QStringLiteral("previewWords"), 30);
        settings.set(QStringLiteral("showRefinementText"), words);
        window = std::make_unique<QuickPopupWindow>(&engine, new StillPositioner);
        emit session()->stateChanged(DictationState::Starting);
        window->show(1);
        emit session()->stateChanged(DictationState::Listening);
        if (words) emit session()->previewDisplayChanged(QStringLiteral("Quick update on the launch"));
    }

    DictationSession *session() { return controller.session(); }
    PopupWindowBase *view() { return qobject_cast<PopupWindowBase *>(openWindow("PopupWindow")); }
    QQuickItem *root() { return view()->contentItem(); }
    QQuickItem *capsule() { return findItem(root(), QStringLiteral("capsule")); }
    // The capsule has grown or shrunk to its size for now, however slowly the
    // machine draws.
    bool settled()
    {
        // The capsule's slot is the popup's.
        const QSizeF target = capsule()->parentItem()->parentItem()->property("target").toSizeF();
        return capsule()->size() == target;
    }
    QQuickItem *words()
    {
        return findWhere(root(), [](QQuickItem *item) { return QByteArray(item->metaObject()->className()).startsWith("LiveWords"); });
    }
    QQuickItem *button(const QString &tooltip)
    {
        return findWhere(root(), [&tooltip](QQuickItem *item) { return item->property("tooltip").toString() == tooltip; });
    }
    QRectF drawn(QQuickItem *item) { return item->mapRectToScene(item->boundingRect()); }
    void pointAtFigure() { QTest::mouseMove(view(), view()->inputRegion().center().toPoint()); }
    void pointAway() { QTest::mouseMove(view(), QPoint(1, 1)); }

    ApplicationController controller{true};
    QuickSettings settings{&controller};
    QuickDictation dictation;
    QuickRecording recording;
    QuickUpdates updates;
    QQmlEngine engine;
    std::unique_ptr<QuickPopupWindow> window;
};

} // namespace

class PopupStatusPillTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase()
    {
        // Lays out and animates the figures without a GPU, which the software
        // renderer, offscreen's default, never shows.
        QQuickWindow::setSceneGraphBackend(QStringLiteral("rhi"));
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Null);
    }

    void init()
    {
        SettingsStore settings;
        settings.raw().clear();
    }

    void onItStaysWithTheWords_data() { figures(); }
    void onItStaysWithTheWords()
    {
        QFETCH(QString, style);
        QFETCH(bool, words);
        Popup popup(style, true, words);
        QVERIFY(QTest::qWaitForWindowExposed(popup.view()));
        letSettle();
        QVERIFY(seen(findItem(popup.root(), QStringLiteral("figure"))));

        QQuickItem *pause = popup.button(QStringLiteral("Pause"));
        QQuickItem *cancel = popup.button(QStringLiteral("Cancel"));
        QVERIFY(pause && cancel);
        QTRY_VERIFY(seen(pause) && seen(cancel) && popup.settled());
        QCOMPARE(seen(popup.words()), words);
        const QRectF capsule = popup.drawn(popup.capsule());
        QVERIFY(capsule.contains(popup.drawn(cancel)));
        if (words) {
            QVERIFY(capsule.contains(popup.drawn(popup.words())));
            QVERIFY(!popup.drawn(popup.words()).intersects(popup.drawn(cancel)));
        }

        // Pointing at it moves nothing.
        const QRectF button = popup.drawn(pause);
        popup.pointAtFigure();
        letSettle();
        QCOMPARE(popup.drawn(popup.capsule()), capsule);
        QCOMPARE(popup.drawn(pause), button);
        QCOMPARE(seen(popup.words()), words);

        // More words make the pill grow around the buttons.
        if (words) {
            emit popup.session()->previewDisplayChanged(QStringLiteral("Quick update on the launch, the onboarding flow is ready for review now"));
            QTRY_VERIFY(popup.drawn(popup.capsule()).height() > capsule.height() && popup.settled());
            QCOMPARE(popup.drawn(pause), button);
        }

        QSignalSpy paused(&popup.dictation, &QuickDictationState::pauseRequested);
        QTest::mouseClick(popup.view(), Qt::LeftButton, {}, button.center().toPoint());
        QCOMPARE(paused.count(), 1);
    }

    void offItComesOnlyWhenNeeded_data() { figures(); }
    void offItComesOnlyWhenNeeded()
    {
        QFETCH(QString, style);
        QFETCH(bool, words);
        Popup popup(style, false, words);
        QVERIFY(QTest::qWaitForWindowExposed(popup.view()));
        letSettle();
        QVERIFY(seen(findItem(popup.root(), QStringLiteral("figure"))));
        QQuickItem *cancel = popup.button(QStringLiteral("Cancel"));
        QVERIFY(cancel);
        QTRY_COMPARE(seen(popup.words()), words);
        QVERIFY(!seen(cancel));
        QCOMPARE(popup.capsule()->opacity() > 0, words);

        popup.pointAtFigure();
        QTRY_VERIFY(seen(cancel));
        popup.pointAway();
        QTRY_VERIFY(!seen(cancel));
        QTRY_COMPARE(seen(popup.words()), words);

        emit popup.session()->stateChanged(DictationState::Paused);
        QTRY_VERIFY(popup.button(QStringLiteral("Resume")) && seen(popup.button(QStringLiteral("Resume"))));
        emit popup.session()->stateChanged(DictationState::Listening);
        QTRY_VERIFY(!seen(cancel));
    }

private:
    static void figures()
    {
        QTest::addColumn<QString>("style");
        QTest::addColumn<bool>("words");
        for (const char *style : {"cut", "exposure", "hotEcho", "trace"}) {
            QTest::addRow("%s with words", style) << QString::fromLatin1(style) << true;
            QTest::addRow("%s alone", style) << QString::fromLatin1(style) << false;
        }
    }
};

SPEECHER_TEST_SUITE(popup_status_pill, PopupStatusPillTests)
#include "test_popup_status_pill.moc"
