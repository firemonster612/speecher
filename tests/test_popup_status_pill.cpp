// The Show status pill setting: the time, Pause and Cancel under the popup
// styles that have an animation of their own.
#include "common/test_popup.h"
#include "common/test_quick_windows.h"
#include "common/test_suites.h"

#include "app/ApplicationController.h"
#include "core/SettingsStore.h"
#include "dictation/DictationSession.h"
#include "dictation/PopupPresentation.h"
#include "frontend/quick/host/PopupWindowBase.h"
#include "frontend/quick/host/QuickDictation.h"
#include "frontend/quick/host/QuickPopupWindow.h"
#include "frontend/quick/host/QuickRecording.h"
#include "frontend/quick/host/QuickSettings.h"
#include "frontend/quick/host/QuickUpdates.h"

#include <QQmlEngine>
#include <QSet>
#include <QSGRendererInterface>
#include <QSignalSpy>

#include <algorithm>
#include <memory>
#include <utility>

using namespace speecher;
using namespace speecher::test;

namespace {

// How much of it shows, with all it is in: 0 to 1.
qreal shownOpacity(const QQuickItem *item)
{
    qreal opacity = item->isVisible() && item->width() > 0 ? 1 : 0;
    for (const QQuickItem *at = item; at; at = at->parentItem()) {
        opacity *= at->opacity();
    }
    return opacity;
}

bool seen(const QQuickItem *item)
{
    return shownOpacity(item) > 0.95;
}

// The live popup while the session it follows is driven through its signals.
struct Popup {
    // wordCount is the Live text length: 30 leaves room for three lines, more
    // than the words here fill.
    explicit Popup(const QString &style, bool pill, bool words, int wordCount = 30)
        : dictation(&controller)
        , recording(&controller)
        , updates(&controller, controller.updates())
    {
        settings.set(QStringLiteral("popupStyle"), style);
        // On by default, so only turning it off is set.
        if (!pill) settings.set(QStringLiteral("showStatusPill"), false);
        settings.set(QStringLiteral("showLiveText"), words);
        settings.set(QStringLiteral("previewWords"), wordCount);
        settings.set(QStringLiteral("showRefinementText"), words);
        window = std::make_unique<QuickPopupWindow>(&engine, new RecordingPositioner);
        emit session()->stateChanged(DictationState::Starting);
        window->show(1);
        emit session()->stateChanged(DictationState::Listening);
        if (words) emit session()->previewDisplayChanged(QStringLiteral("Quick update on the launch"));
    }

    DictationSession *session() { return controller.session(); }
    PopupWindowBase *view() { return qobject_cast<PopupWindowBase *>(openWindow("PopupWindow")); }
    QQuickItem *root() { return view()->contentItem(); }
    QQuickItem *capsule() { return capsuleOf(view()); }
    // The capsule has grown or shrunk to its size for now, however slowly the
    // machine draws.
    bool settled() { return capsule()->size() == settledSize(capsule()); }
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
        // Each frame moves the animations on by the same step, so a slow machine
        // draws every part of a fade too.
        qputenv("QSG_RENDER_LOOP", "threaded");
        qputenv("QSG_FIXED_ANIMATION_STEP", "1");
        // Lays out and animates the figures without a GPU, which the software
        // renderer, offscreen's default, never shows.
        QQuickWindow::setSceneGraphBackend(QStringLiteral("rhi"));
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Null);
        QVERIFY(loadFonts());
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

        // A follow-up leaves the figure for the capsule, in the same window.
        const int height = popup.view()->height();
        showReview(popup.session(), true);
        emit popup.session()->stateChanged(DictationState::Listening);
        QTRY_VERIFY(seen(cancel) && popup.settled());
        QCOMPARE(popup.view()->height(), height);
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

    // A cancel, an error or an edit's review takes the capsule while the
    // words and the buttons fade out of it: they go from where they were.
    void whatFadesOutHoldsItsPlace_data()
    {
        QTest::addColumn<DictationState>("from");
        QTest::addColumn<QString>("ending");
        for (const char *ending : {"cancel", "error", "review"}) {
            QTest::addRow("%s from listening", ending) << DictationState::Listening << QString::fromLatin1(ending);
            QTest::addRow("%s from paused", ending) << DictationState::Paused << QString::fromLatin1(ending);
            QTest::addRow("%s from refining", ending) << DictationState::Refining << QString::fromLatin1(ending);
        }
    }
    void whatFadesOutHoldsItsPlace()
    {
        QFETCH(DictationState, from);
        QFETCH(QString, ending);
        Popup popup(QStringLiteral("trace"), true, true);
        QVERIFY(QTest::qWaitForWindowExposed(popup.view()));
        emit popup.session()->stateChanged(from);
        letSettle();
        QTRY_VERIFY(popup.settled());
        QQuickItem *cancel = popup.button(QStringLiteral("Cancel"));
        QVERIFY(cancel && seen(cancel) && seen(popup.words()));

        // Where each is from the capsule's top centre, frame by frame.
        struct Place {
            QPointF cancel;
            QPointF words;
            qreal opacity;
            // As far out as Cancel fits, 8 px inside the capsule's end.
            qreal room;
        };
        const auto place = [cancel, words = popup.words(), capsule = popup.capsule()] {
            const QPointF middle(capsule->width() / 2, 0);
            return Place{cancel->mapToItem(capsule, QPointF()) - middle, words->mapToItem(capsule, QPointF()) - middle,
                         std::max(shownOpacity(cancel), shownOpacity(words)), middle.x() - cancel->width() - 8};
        };
        const Place before = place();
        QList<Place> frames;
        const auto watch = connect(popup.view(), &QQuickWindow::afterAnimating, this, [&] { frames.append(place()); });
        DictationSession *session = popup.session();
        if (ending == QLatin1String("cancel")) {
            emit session->stateChanged(DictationState::Idle);
            emit session->popupMessageRequested(cancelledOutcomeText(), PopupOutcome::Cancelled, {ErrorFix::Undo});
        } else if (ending == QLatin1String("error")) {
            emit session->stateChanged(DictationState::Error);
            emit session->popupErrorRequested(QStringLiteral("Couldn't reach Claude • Check your connection."), {ErrorFix::TryAgain});
        } else {
            showReview(session, false);
        }
        QTRY_VERIFY(!frames.isEmpty() && frames.last().opacity < 0.01);
        disconnect(watch);
        int faded = 0;
        for (const Place &frame : std::as_const(frames)) {
            if (frame.opacity < 0.05) continue;
            ++faded;
            // A capsule closing on Cancel takes it along.
            const QPointF cancelMoved = frame.cancel - QPointF(std::min(before.cancel.x(), frame.room), before.cancel.y());
            const QPointF wordsMoved = frame.words - before.words;
            QVERIFY2(cancelMoved.manhattanLength() < 1 && wordsMoved.manhattanLength() < 1,
                     qPrintable(QStringLiteral("frame %1 at opacity %2: Cancel %3, %4 from its place, the words %5, %6")
                                    .arg(faded).arg(frame.opacity).arg(cancelMoved.x()).arg(cancelMoved.y())
                                    .arg(wordsMoved.x()).arg(wordsMoved.y())));
        }
        QVERIFY(faded > 0);

        // A follow-up is dictated in the bar under the edit, its buttons at
        // the capsule's foot.
        if (ending == QLatin1String("review")) {
            showReview(session, true);
            emit session->stateChanged(DictationState::Listening);
            QTRY_VERIFY(seen(cancel) && popup.settled());
            const qreal foot = popup.capsule()->height() - cancel->mapToItem(popup.capsule(), QPointF(0, cancel->height())).y();
            QCOMPARE(foot, 8.0);
        }
    }

    // A dictation has one box, which becomes what it says as it ends and what
    // Undo or Try again goes on with: it never goes and comes back, and keeps
    // its colour. Live text alone, with the status pill off, leaves the box
    // nothing to say as the words are refined.
    void theBoxStaysAsItChanges_data()
    {
        QTest::addColumn<bool>("pill");
        QTest::newRow("status pill") << true;
        QTest::newRow("live text alone") << false;
    }
    void theBoxStaysAsItChanges()
    {
        QFETCH(bool, pill);
        Popup popup(QStringLiteral("cut"), pill, true);
        popup.settings.set(QStringLiteral("showRefinementText"), pill);
        QVERIFY(QTest::qWaitForWindowExposed(popup.view()));
        QQuickItem *box = popup.capsule();
        QTRY_VERIFY(seen(box));
        QQuickItem *sheet = findWhere(box, [](QQuickItem *item) {
            return item->clip() && QByteArray(item->metaObject()->className()).startsWith("QQuickRectangle");
        });
        QVERIFY(sheet);
        qreal faintest = 1;
        QSet<QString> colors;
        connect(popup.view(), &QQuickWindow::afterAnimating, this, [&] {
            faintest = std::min(faintest, shownOpacity(box));
            colors.insert(sheet->property("color").value<QColor>().name());
        });
        DictationSession *session = popup.session();
        emit session->stateChanged(DictationState::Refining);
        letSettle();
        emit session->stateChanged(DictationState::Error);
        emit session->popupErrorRequested(QStringLiteral("Couldn't reach Claude"), {ErrorFix::TryAgain});
        letSettle();
        emit session->stateChanged(DictationState::Refining);
        letSettle();
        emit session->stateChanged(DictationState::Idle);
        emit session->popupMessageRequested(cancelledOutcomeText(), PopupOutcome::Cancelled, {ErrorFix::Undo});
        letSettle();
        QVERIFY2(faintest > 0.95, qPrintable(QString::number(faintest)));
        QVERIFY2(colors.size() == 1, qPrintable(QStringList(colors.cbegin(), colors.cend()).join(u' ')));
    }

    // Words that fill the last line the Live text length allows stay: none
    // drop out, and the pill doesn't shrink again.
    void aFullLastLineKeepsTheFirst()
    {
        Popup popup(QStringLiteral("trace"), true, true, 12);
        QVERIFY(QTest::qWaitForWindowExposed(popup.view()));
        letSettle();
        emit popup.session()->previewDisplayChanged(QStringLiteral("update on the launch, the onboarding flow is ready for review now"));
        QTRY_VERIFY(popup.settled());
        letSettle();
        // Longer than the words wait to be trimmed once the pill has grown.
        QTest::qWait(600);
        QVERIFY(popup.settled());
        QStringList placed;
        QQuickItem *first = findWhere(popup.words(), [&placed](QQuickItem *item) {
            const QString word = item->property("word").toString();
            if (!word.isEmpty()) {
                placed.append(QStringLiteral("%1 at %2,%3 %4x%5").arg(word).arg(item->x()).arg(item->y()).arg(item->width()).arg(item->height()));
            }
            return word == QLatin1String("update");
        });
        QVERIFY2(first, qPrintable(QStringLiteral("in %1 px, wanting %2: %3").arg(popup.words()->width())
                                       .arg(popup.words()->property("naturalWidth").toReal()).arg(placed.join(QStringLiteral("; ")))));
        QCOMPARE(popup.words()->height(), 44.0);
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
