#include "common/test_suites.h"
#include "common/fake_platform.h"

#include "app/ApplicationController.h"
#include "core/SettingsStore.h"
#include "dictation/DictationSession.h"
#include "dictation/PopupPresentation.h"
#include "dictation/SelectionEditPresentation.h"
#include "frontend/quick/host/QuickDictation.h"
#include "frontend/quick/host/QuickRecording.h"
#include "frontend/quick/host/QuickPopupWindow.h"
#include "frontend/quick/host/QuickSettings.h"
#include "frontend/quick/host/QuickUpdates.h"
#include "platform/PopupPositioner.h"

#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QSGRendererInterface>
#include <QSignalSpy>

#include <algorithm>
#include <memory>
#include <optional>
#include <utility>

// The UI's QML modules are linked into the tests by QuickFrontEnd.cpp, which
// imports their plugins for the whole binary.

using namespace speecher;

namespace {

// Says where the popup went and leaves it there.
class RecordingPositioner final : public PopupPositioner {
public:
    using PopupPositioner::PopupPositioner;

    void configurePopup(PopupSurface &) override { ++configured; }
    void positionBottomCenter(PopupSurface &) override { ++positioned; }

    int configured = 0;
    int positioned = 0;
};

QQuickWindow *popupWindow()
{
    for (QWindow *window : QGuiApplication::topLevelWindows()) {
        if (QByteArray(window->metaObject()->className()).startsWith("PopupWindow")) {
            return qobject_cast<QQuickWindow *>(window);
        }
    }
    return nullptr;
}

// The text a run of segments reads as, keeping the kinds given.
QString readAs(const QVariantList &segments, const QStringList &kinds)
{
    QString text;
    for (const QVariant &segment : segments) {
        const QVariantMap map = segment.toMap();
        if (kinds.contains(map.value(QStringLiteral("kind")).toString())) {
            text += map.value(QStringLiteral("text")).toString();
        }
    }
    return text;
}

QString withoutSpaces(QString text)
{
    return text.remove(QRegularExpression(QStringLiteral("\\s")));
}

QQuickItem *capsuleOf(QQuickWindow *window)
{
    return window->findChild<QQuickItem *>(QStringLiteral("capsule"));
}

// The size the capsule settles at for the popup's phase; a receipt's hugs
// its words, which each platform's fonts set.
QSizeF settledSize(QQuickItem *capsule)
{
    // The capsule's slot is the popup's.
    return capsule->parentItem()->parentItem()->property("target").toSizeF();
}

// The key a review's Replace names: the Mac keyboard's Return is Enter
// elsewhere.
#ifdef Q_OS_MACOS
const QString replaceKey = QStringLiteral("Return");
#else
const QString replaceKey = QStringLiteral("Enter");
#endif

QPoint centreOf(QQuickItem *item)
{
    return item->mapToScene(QPointF(item->width() / 2, item->height() / 2)).toPoint();
}

} // namespace

// The UI's Dictation, over the controller's session, and the popup's window.
// The session is driven through the signals it sends the UI.
class QuickDictationTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase()
    {
        // Frames without a GPU, so a shown popup really renders one.
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
    }

    void init()
    {
        SettingsStore settings;
        settings.raw().clear();
    }

    void cleanup()
    {
        QuickDictation::setErrorDismissMs(0);
    }

    void phasesFollowTheSession_data()
    {
        QTest::addColumn<DictationState>("sessionState");
        QTest::addColumn<QString>("phase");
        QTest::newRow("starting") << DictationState::Starting << "starting";
        QTest::newRow("listening") << DictationState::Listening << "listening";
        QTest::newRow("paused") << DictationState::Paused << "paused";
        QTest::newRow("stopping") << DictationState::Stopping << "transcribing";
        QTest::newRow("refining") << DictationState::Refining << "refining";
        QTest::newRow("delivering") << DictationState::Delivering << "delivering";
        QTest::newRow("reviewing") << DictationState::Reviewing << "review";
        QTest::newRow("error") << DictationState::Error << "error";
    }

    void phasesFollowTheSession()
    {
        QFETCH(DictationState, sessionState);
        QFETCH(QString, phase);
        ApplicationController controller(true);
        QuickDictation dictation(&controller);
        QuickRecording recording(&controller);
        DictationSession *session = controller.session();

        emit session->stateChanged(sessionState);
        QCOMPARE(dictation.property("state").toString(), phase);
        emit session->popupHideRequested();
        QCOMPARE(dictation.property("state").toString(), QStringLiteral("idle"));
    }

    // A page's demo plays phases by name; a name that is no phase, such as
    // the session's own "stopping", changes nothing.
    void aDemoSetsPhasesByName()
    {
        QuickDictationState demo;
        demo.setProperty("state", QStringLiteral("delivered"));
        QCOMPARE(demo.property("state").toString(), QStringLiteral("delivered"));
        QTest::ignoreMessage(QtWarningMsg, "DictationState: no popup phase is called stopping");
        demo.setProperty("state", QStringLiteral("stopping"));
        QCOMPARE(demo.property("state").toString(), QStringLiteral("delivered"));
    }

    void liveWordsLevelAndRefinementPassThrough()
    {
        ApplicationController controller(true);
        QuickDictation dictation(&controller);
        QuickRecording recording(&controller);
        DictationSession *session = controller.session();

        emit session->stateChanged(DictationState::Listening);
        emit session->audioLevelChanged(0.5f);
        emit session->previewDisplayChanged(QStringLiteral("brown fox jumps"));
        emit session->popupRefinementPreviewChanged(QStringLiteral("Brown fox"));
        QCOMPARE(dictation.property("level").toReal(), 0.5);
        QCOMPARE(dictation.property("words").toString(), QStringLiteral("brown fox jumps"));
        QCOMPARE(dictation.property("refined").toString(), QStringLiteral("Brown fox"));

        // The next dictation starts with none of this one's refinement, and
        // a hidden popup hears nothing.
        emit session->popupHideRequested();
        QCOMPARE(dictation.property("level").toReal(), 0.0);
        emit session->stateChanged(DictationState::Starting);
        QCOMPARE(dictation.property("refined").toString(), QString());
    }

    void receiptsSayWhatHappened_data()
    {
        QTest::addColumn<QString>("message");
        QTest::addColumn<int>("outcome");
        QTest::addColumn<QString>("fixPage");
        QTest::addColumn<QString>("title");
        QTest::addColumn<QString>("detail");
        QTest::addColumn<QString>("outcomeName");
        QTest::newRow("inserted") << "Sent to the app" << int(PopupOutcome::Inserted) << "" << "Sent to the app" << "" << "inserted";
        QTest::newRow("copied, with why") << "Copied • Your selection changed" << int(PopupOutcome::Copied) << ""
                                          << "Copied" << "Your selection changed" << "copied";
        QTest::newRow("fallback, with its fix")
            << "Used raw transcript • Sent to the app • Your Claude sign-in has expired." << int(PopupOutcome::Fallback)
            << "models" << "Used raw transcript" << "Sent to the app • Your Claude sign-in has expired." << "fallback";
    }

    void receiptsSayWhatHappened()
    {
        QFETCH(QString, message);
        QFETCH(int, outcome);
        QFETCH(QString, fixPage);
        QFETCH(QString, title);
        QFETCH(QString, detail);
        QFETCH(QString, outcomeName);
        ApplicationController controller(true);
        QuickDictation dictation(&controller);
        QuickRecording recording(&controller);
        DictationSession *session = controller.session();
        const PopupErrorAction fix = fixPage.isEmpty() ? PopupErrorAction{} : PopupErrorAction{ErrorFix::SettingsPage, fixPage};

        emit session->stateChanged(DictationState::Delivering);
        emit session->popupMessageRequested(message, PopupOutcome(outcome), fix);

        QCOMPARE(dictation.property("state").toString(), QStringLiteral("delivered"));
        const QVariantMap receipt = dictation.property("receipt").toMap();
        QCOMPARE(receipt.value(QStringLiteral("title")).toString(), title);
        QCOMPARE(receipt.value(QStringLiteral("detail")).toString(), detail);
        QCOMPARE(receipt.value(QStringLiteral("outcome")).toString(), outcomeName);
        QCOMPARE(receipt.value(QStringLiteral("page")).toString(), fixPage);
    }

    // The session goes idle before it says "Canceled", and the popup keeps
    // saying it until the session hides it.
    void aCancelsReceiptOutlivesTheIdleSession()
    {
        ApplicationController controller(true);
        QuickDictation dictation(&controller);
        QuickRecording recording(&controller);
        DictationSession *session = controller.session();

        emit session->stateChanged(DictationState::Listening);
        emit session->stateChanged(DictationState::Idle);
        emit session->popupMessageRequested(cancelledOutcomeText(), PopupOutcome::Cancelled);
        QCOMPARE(dictation.property("state").toString(), QStringLiteral("delivered"));
        QCOMPARE(dictation.property("receipt").toMap().value(QStringLiteral("outcome")).toString(),
                 QStringLiteral("cancelled"));

        emit session->stateChanged(DictationState::Idle);
        QCOMPARE(dictation.property("state").toString(), QStringLiteral("delivered"));
        emit session->popupHideRequested();
        QCOMPARE(dictation.property("state").toString(), QStringLiteral("idle"));
    }

    void anErrorOffersItsFixAndGoesWhenUsed()
    {
        ApplicationController controller(true);
        QuickDictation dictation(&controller);
        QuickRecording recording(&controller);
        QSignalSpy pages(&dictation, &QuickDictation::pageRequested);

        dictation.showError(QStringLiteral("No speech service is available. OpenAI couldn't be reached."),
                            {ErrorFix::SettingsPage, QStringLiteral("speech")});
        // The old page's id leads to the page that holds its rows now.
        QCOMPARE(dictation.property("state").toString(), QStringLiteral("error"));
        const QVariantMap error = dictation.property("error").toMap();
        QCOMPARE(error.value(QStringLiteral("title")).toString(),
                 QStringLiteral("No speech service is available. OpenAI couldn't be reached."));
        QCOMPARE(error.value(QStringLiteral("page")).toString(), QStringLiteral("models"));

        emit dictation.errorActionRequested();
        QCOMPARE(pages.count(), 1);
        QCOMPARE(pages.first().first().toString(), QStringLiteral("models"));
        QCOMPARE(dictation.property("state").toString(), QStringLiteral("idle"));
    }

    // A refused microphone's fix is the Audio page, whose first row is
    // microphone access, on every platform.
    void aMicrophonePermissionErrorOpensTheAudioPage()
    {
        ApplicationController controller(true);
        QuickDictation dictation(&controller);
        QuickRecording recording(&controller);
        QSignalSpy pages(&dictation, &QuickDictation::pageRequested);

        dictation.showError(QStringLiteral("Microphone access is off"), {ErrorFix::MicrophonePermission});
        QCOMPARE(dictation.property("error").toMap().value(QStringLiteral("page")).toString(),
                 QStringLiteral("audio"));
        emit dictation.errorActionRequested();
        QCOMPARE(pages.count(), 1);
        QCOMPARE(pages.first().first().toString(), QStringLiteral("audio"));
        QCOMPARE(dictation.property("state").toString(), QStringLiteral("idle"));
    }

    // An error without a fix has no button; cancel dismisses it.
    void anErrorWithoutAFixHasNoButtonAndCancelDismissesIt()
    {
        ApplicationController controller(true);
        QuickDictation dictation(&controller);
        QuickRecording recording(&controller);
        QSignalSpy pages(&dictation, &QuickDictation::pageRequested);

        dictation.showError(QStringLiteral("Couldn't start"));
        QCOMPARE(dictation.property("error").toMap().value(QStringLiteral("page")).toString(), QString());
        emit dictation.errorActionRequested();
        QCOMPARE(pages.count(), 0);
        QCOMPARE(dictation.property("state").toString(), QStringLiteral("error"));

        emit dictation.cancelRequested();
        QCOMPARE(dictation.property("state").toString(), QStringLiteral("idle"));
    }

    // The session's own error ends through the session, which hides the
    // popup, as its cancel would.
    void aSessionsErrorDismissesItselfThroughTheSession()
    {
        QuickDictation::setErrorDismissMs(50);
        // Not built in here, so the dictation cannot start.
        SettingsStore().edit([](AppSettings &draft) {
            draft.speech.services.order = {QStringLiteral("local")};
            return true;
        });
        ApplicationController controller(true);
        QuickDictation dictation(&controller);
        QuickRecording recording(&controller);
        DictationSession *session = controller.session();
        QSignalSpy hidden(session, &DictationSession::popupHideRequested);
        // Taken as the error shows, which is up for only 50 ms: polling can
        // miss it on a busy machine.
        std::optional<DictationState> sessionWhenShown;
        connect(&dictation, &QuickDictation::stateChanged, &dictation, [&] {
            if (dictation.property("state").toString() == QLatin1String("error")) {
                sessionWhenShown = session->state();
            }
        });

        // Straight to the session: the controller on macOS first asks for
        // the microphone, which a bare test binary can't be given.
        session->startListening();
        QTRY_COMPARE(hidden.count(), 1);
        QVERIFY(sessionWhenShown == DictationState::Error);
        QCOMPARE(dictation.property("state").toString(), QStringLiteral("idle"));
    }

    // A session error with no words still shows as an error, with nothing
    // of the last one, and still goes.
    void anErrorWithoutWordsShowsNothingOfTheLastAndGoes()
    {
        QuickDictation::setErrorDismissMs(50);
        ApplicationController controller(true);
        QuickDictation dictation(&controller);
        QuickRecording recording(&controller);
        DictationSession *session = controller.session();
        dictation.showError(QStringLiteral("Your Claude sign-in has expired."), {ErrorFix::SettingsPage, QStringLiteral("services")});
        emit dictation.cancelRequested();

        emit session->stateChanged(DictationState::Starting);
        emit session->stateChanged(DictationState::Error);
        QCOMPARE(dictation.property("state").toString(), QStringLiteral("error"));
        const QVariantMap error = dictation.property("error").toMap();
        QCOMPARE(error.value(QStringLiteral("title")).toString(), QString());
        QCOMPARE(error.value(QStringLiteral("page")).toString(), QString());
        QTRY_COMPARE(dictation.property("state").toString(), QStringLiteral("idle"));
    }

    void anErrorsCountdownWaitsUnderThePointerAndDismissCancels()
    {
        // No runner outlasts this countdown while the popup first shows.
        QuickDictation::setErrorDismissMs(60000);
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        QuickDictation dictation(&controller);
        QuickRecording recording(&controller);
        // The popup's offers read Updates, as the host always has it.
        QuickUpdates updates(&controller, controller.updates());
        QQmlEngine engine;
        QuickPopupWindow popup(&engine, new RecordingPositioner);
        const auto state = [&dictation] { return dictation.property("state").toString(); };
        dictation.showError(QStringLiteral("OpenAI couldn't be reached."));
        popup.show(0);
        QQuickWindow *window = popupWindow();
        QVERIFY(window);
        QQuickItem *capsule = capsuleOf(window);
        QVERIFY(capsule);
        QTRY_COMPARE(capsule->opacity(), 1.0);
        // Shown again once the capsule is up: the countdown restarts, short.
        QuickDictation::setErrorDismissMs(300);
        dictation.showError(QStringLiteral("OpenAI couldn't be reached."));

        QTest::mouseMove(window, centreOf(capsule));
        QTest::qWait(600);
        QCOMPARE(state(), QStringLiteral("error"));
        QTest::mouseMove(window, QPoint(1, 1));
        QTRY_COMPARE(state(), QStringLiteral("idle"));

        // The pointer is already there when the next one shows, and holds
        // it. Long, so the hold, however late the popup's first frame, is
        // what this waits for rather than a race with the countdown.
        QuickDictation::setErrorDismissMs(60000);
        QSignalSpy holds(&dictation, &QuickDictation::errorHoldRequested);
        QTest::mouseMove(window, centreOf(capsule));
        dictation.showError(QStringLiteral("OpenAI couldn't be reached."));
        popup.show(0);
        QTRY_VERIFY(!holds.isEmpty() && holds.last().first().toBool());
        QCOMPARE(state(), QStringLiteral("error"));
        // Held already, a short countdown for the same error waits too.
        QuickDictation::setErrorDismissMs(300);
        dictation.showError(QStringLiteral("OpenAI couldn't be reached."));
        QTest::qWait(600);
        QCOMPARE(state(), QStringLiteral("error"));

        QQuickItem *dismiss = nullptr;
        for (QList<QQuickItem *> items{capsule}; !items.isEmpty() && !dismiss;) {
            QQuickItem *item = items.takeFirst();
            if (item->isVisible() && item->property("text").toString() == QStringLiteral("Dismiss")) {
                dismiss = item;
            }
            items += item->childItems();
        }
        QVERIFY(dismiss);
        QMetaObject::invokeMethod(dismiss, "clicked");
        QCOMPARE(state(), QStringLiteral("idle"));
    }

    // An error from outside the session gives way to the dictation or the
    // review it covered. One over a receipt just goes, as its text is pasted
    // already.
    void anErrorGivesWayToWhatItCovered()
    {
        const auto platform = std::make_shared<test::FakePlatformComposition>(platformComposition());
        platform->fakeTarget = true;
        platform->audioInputs = [](QObject *parent) { return new test::FakeAudioInput(parent); };
        platform->textDeliveries = [](QObject *parent) { return new test::FakeDelivery(parent); };
        ApplicationController controller(true, platform);
        controller.settings()->edit([](AppSettings &draft) {
            draft.setupCompleted = true;
            draft.refinement.services.order = {QStringLiteral("openai")};
            return true;
        });
        test::FakeSpeechTranscriber *speech = nullptr;
        test::FakeRefiner *refiner = nullptr;
        test::registerFakeSpeechProvider(*controller.providerRegistry(), &speech);
        test::registerFakeRefiner(*controller.providerRegistry(), &refiner);
        platform->target->target.applicationId = QStringLiteral("org.kde.kate");
        platform->target->target.selectedText = QStringLiteral("Wednesday");
        platform->target->target.selectionStart = 0;
        platform->target->target.selectionEnd = 9;
        QuickDictation dictation(&controller);
        DictationSession *session = controller.session();
        session->startListening();
        QTRY_COMPARE(session->state(), DictationState::Listening);
        dictation.showError(QStringLiteral("The recording couldn't start"));
        QCOMPARE(dictation.property("state").toString(), QStringLiteral("error"));
        emit dictation.cancelRequested();
        QCOMPARE(dictation.property("state").toString(), QStringLiteral("listening"));

        speech->emitFinalText(QStringLiteral("make it Thursday"));
        session->stopListening();
        QTRY_COMPARE(refiner->refineCalls, 1);
        refiner->emitCompletedText(QStringLiteral("Thursday"));
        QCOMPARE(dictation.property("state").toString(), QStringLiteral("review"));

        dictation.showError(QStringLiteral("Camera access is off"));
        QCOMPARE(dictation.property("state").toString(), QStringLiteral("error"));
        emit dictation.cancelRequested();
        QCOMPARE(dictation.property("state").toString(), QStringLiteral("review"));

        emit dictation.replaceRequested();
        QTRY_COMPARE(dictation.property("state").toString(), QStringLiteral("delivered"));
        dictation.showError(QStringLiteral("Camera access is off"));
        emit dictation.cancelRequested();
        QCOMPARE(dictation.property("state").toString(), QStringLiteral("idle"));
    }

    void aReviewCarriesTheEditAndTheKeysThatAnswerIt()
    {
        ApplicationController controller(true);
        QuickDictation dictation(&controller);
        QuickRecording recording(&controller);
        DictationSession *session = controller.session();
        const QString original = QStringLiteral("Can you send me the deck when you get a chance?");
        const QString revised = QStringLiteral("Can you send me the slides when you can?");

        emit session->stateChanged(DictationState::Reviewing);
        emit session->popupSelectionEditReviewRequested(selectionEditReview(
            original, revised, {QStringLiteral("make it shorter")},
            reviewKeysFor(true, true, QString(), QStringLiteral("Ctrl+Space"))));

        QCOMPARE(dictation.property("state").toString(), QStringLiteral("review"));
        const QVariantMap review = dictation.property("review").toMap();
        QCOMPARE(review.value(QStringLiteral("instruction")).toString(), QStringLiteral("“make it shorter”"));
        // Core spaces the marks apart and the popup closes the spaces up
        // again, so the words, not the spacing, must read as each side.
        const QVariantList whole = review.value(QStringLiteral("whole")).toList();
        QCOMPARE(withoutSpaces(readAs(whole, {QStringLiteral("same"), QStringLiteral("added")})), withoutSpaces(revised));
        QCOMPARE(withoutSpaces(readAs(whole, {QStringLiteral("same"), QStringLiteral("removed")})), withoutSpaces(original));
        QVERIFY(readAs(whole, {QStringLiteral("removed")}).contains(QStringLiteral("deck")));
        QVERIFY(readAs(whole, {QStringLiteral("added")}).contains(QStringLiteral("slides")));
        QVERIFY(!review.value(QStringLiteral("summary")).toString().isEmpty());
        QCOMPARE(review.value(QStringLiteral("keepKeys")).toStringList(), QStringList{QStringLiteral("Esc")});
        QCOMPARE(review.value(QStringLiteral("replaceKeys")).toStringList(), QStringList{replaceKey});
        QCOMPARE(review.value(QStringLiteral("followUpKeys")).toStringList(),
                 (QStringList{QStringLiteral("Ctrl"), QStringLiteral("Space")}));
        QCOMPARE(review.value(QStringLiteral("following")).toBool(), false);
    }

    // Core sends the last few words heard; the popup's words carry on as the
    // first of them drop off, rather than starting over each time.
    void liveWordsCarryOnAsTheFirstWordsDropOff()
    {
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData("import Speecher.Popup\nLiveWords { width: 4000; maxWords: 40 }", QUrl());
        std::unique_ptr<QObject> live(component.create());
        QVERIFY2(live, qPrintable(component.errorString()));
        const auto shown = [&live] {
            // The words are the Repeater's items, which are visual children only.
            QList<QQuickItem *> words;
            QList<QQuickItem *> items{qobject_cast<QQuickItem *>(live.get())};
            while (!items.isEmpty()) {
                QQuickItem *item = items.takeFirst();
                if (item->property("word").isValid()) {
                    words.append(item);
                }
                items += item->childItems();
            }
            std::sort(words.begin(), words.end(), [](QQuickItem *a, QQuickItem *b) {
                return a->property("index").toInt() < b->property("index").toInt();
            });
            QStringList text;
            for (QQuickItem *word : words) {
                text.append(word->property("word").toString());
            }
            return text.join(u' ');
        };

        live->setProperty("text", QStringLiteral("the quick brown fox"));
        live->setProperty("text", QStringLiteral("quick brown fox jumps"));
        QCOMPARE(shown(), QStringLiteral("the quick brown fox jumps"));
        // The last word heard in part gives way to the whole of it.
        live->setProperty("text", QStringLiteral("brown fox jumps ov"));
        live->setProperty("text", QStringLiteral("fox jumps over the"));
        QCOMPARE(shown(), QStringLiteral("the quick brown fox jumps over the"));
        // Something else altogether starts over.
        live->setProperty("text", QStringLiteral("hello there"));
        QCOMPARE(shown(), QStringLiteral("hello there"));
        // A window whose first word is the text's first word by chance.
        live->setProperty("text", QStringLiteral("the quick the"));
        live->setProperty("text", QStringLiteral("quick the lazy"));
        live->setProperty("text", QStringLiteral("the lazy dog"));
        QCOMPARE(shown(), QStringLiteral("the quick the lazy dog"));
    }

    // The window is configured once, before it first shows, and placed each
    // time; the session hears of the latest dictation's first frame only.
    void onlyTheLatestShownDictationIsPresented()
    {
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        QuickDictation dictation(&controller);
        QuickRecording recording(&controller);
        // The popup's offers read Updates, as the host always has it.
        QuickUpdates updates(&controller, controller.updates());
        QQmlEngine engine;
        auto *positioner = new RecordingPositioner;
        QuickPopupWindow popup(&engine, positioner);
        QSignalSpy presented(&popup, &QuickPopupWindow::presented);
        QCOMPARE(positioner->configured, 1);

        emit controller.session()->stateChanged(DictationState::Starting);
        popup.show(1);
        popup.show(2);
        QTRY_COMPARE(presented.count(), 1);
        QCOMPARE(presented.first().first().toULongLong(), 2ull);
        QCOMPARE(positioner->positioned, 2);
        QTest::qWait(200);
        QCOMPARE(presented.count(), 1);
    }

    // The window is as big as the popup ever grows; its mask follows the
    // capsule, at the bottom centre inside the shadow's 32 px, so clicks
    // beside it go through.
    void theMaskFollowsTheCapsule()
    {
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        QuickDictation dictation(&controller);
        QuickRecording recording(&controller);
        // The popup's offers read Updates, as the host always has it.
        QuickUpdates updates(&controller, controller.updates());
        QQmlEngine engine;
        QuickPopupWindow popup(&engine, new RecordingPositioner);
        DictationSession *session = controller.session();
        emit session->stateChanged(DictationState::Listening);
        popup.show(1);
        QQuickWindow *window = popupWindow();
        QVERIFY(window);

        const auto capsuleIs = [window](int width, int height) {
            const QRegion mask = window->mask();
            const QRect capsule(QPoint((window->width() - width) / 2, window->height() - 32 - height), QSize(width, height));
#if defined(Q_OS_MACOS)
            // Cocoa's mask would clip the shadow; the window follows the
            // pointer instead.
            Q_UNUSED(capsule);
            return mask.isEmpty();
#elif defined(Q_OS_WIN)
            // Windows' mask clips drawing too, so it takes in the shadow: 20
            // px at the sides, 12 above and 28 below.
            return mask == QRegion(capsule.adjusted(-20, -12, 20, 28));
#else
            return mask == QRegion(capsule);
#endif
        };
        // Listening with no words yet: the bare bar.
        QTRY_VERIFY(capsuleIs(280, 44));
        // The receipt's capsule hugs a short line, narrower than the bar.
        emit session->popupMessageRequested(QStringLiteral("Sent to the app"), PopupOutcome::Inserted);
        auto *capsule = window->findChild<QQuickItem *>(QStringLiteral("capsule"));
        QVERIFY(capsule);
        QTRY_VERIFY(settledSize(capsule).width() < 280);
        QTRY_COMPARE(capsule->width(), settledSize(capsule).width());
        // Its width is fractional, so the mask rounds out to within a pixel.
        const auto masksCapsule = [window, capsule] {
#if defined(Q_OS_MACOS)
            Q_UNUSED(capsule);
            return window->mask().isEmpty();
#else
            QRectF drawn = capsule->mapRectToScene(QRectF(0, 0, capsule->width(), capsule->height()));
#if defined(Q_OS_WIN)
            drawn.adjust(-20, -12, 20, 28);
#endif
            const QRect mask = window->mask().boundingRect();
            return qAbs(mask.left() - drawn.left()) <= 1 && qAbs(mask.top() - drawn.top()) <= 1
                && qAbs(mask.right() + 1 - drawn.right()) <= 1 && qAbs(mask.bottom() + 1 - drawn.bottom()) <= 1;
#endif
        };
        QTRY_VERIFY(masksCapsule());

        // Faded out, the window goes.
        emit session->popupHideRequested();
        QTRY_VERIFY(!window->isVisible());
    }
};

SPEECHER_TEST_SUITE(quick_dictation, QuickDictationTests)

#include "test_quick_dictation.moc"
