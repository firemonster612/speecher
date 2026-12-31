#include "common/test_suites.h"
#include "common/fake_platform.h"

#include "app/ApplicationController.h"
#include "app/GlobalShortcuts.h"
#include "app/ShortcutGesture.h"
#include "app/ShortcutSuspendingDelivery.h"
#include "core/SettingsStore.h"
#include "dictation/DictationSession.h"
#ifdef Q_OS_LINUX
#include "platform/KGlobalAccelShortcutBinder.h"
#include "platform/PortalGlobalShortcutBinder.h"
#endif
#include "platform/HotKeyShortcutBinder.h"
#include "platform/RoutingShortcutBinder.h"
#include "platform/SessionShortcutBinder.h"
#include "platform/SingleKeyShortcutBinder.h"

#include <QSignalSpy>

#include <utility>

using namespace speecher;
using namespace speecher::test;

namespace {

// Drives SingleKeyShortcutBinder's down/up bookkeeping directly, the way a
// platform subclass does from its key observer.
class FakeSingleKeyShortcutBinder final : public SingleKeyShortcutBinder {
public:
    using SingleKeyShortcutBinder::SingleKeyShortcutBinder;
    using SingleKeyShortcutBinder::keyDown;
    using SingleKeyShortcutBinder::keyUp;
    using SingleKeyShortcutBinder::keyPressedWithoutRelease;

    bool supported() const override { return true; }

protected:
    QString watch(const PhysicalKey &) override { return {}; }
    void unwatch() override {}
};

// SessionShortcutBinder over keys that are only remembered: take() holds
// whatever no other app owns, and bare keys are allowed.
class FakeSessionShortcutBinder final : public SessionShortcutBinder {
public:
    using SessionShortcutBinder::SessionShortcutBinder;

    bool supported() const override { return true; }
    QString unsupportedReason() const override { return {}; }
    QString unsupportedBindingReason(const ShortcutBinding &) const override { return {}; }

    QKeySequence held;
    QKeySequence ownedElsewhere;

protected:
    bool take(const QKeySequence &keys) override
    {
        if (keys == ownedElsewhere) {
            return false;
        }
        held = keys;
        return true;
    }
    void letGo() override { held = {}; }
};

// The macOS and Windows hot-key bookkeeping over a registration that only
// remembers which keys it holds.
class FakeHotKeyShortcutBinder final : public HotKeyShortcutBinder {
public:
    using HotKeyShortcutBinder::HotKeyShortcutBinder;

    QKeySequence registeredKeys;

protected:
    bool registerKeys(const QKeySequence &keys, QString *) override
    {
        registeredKeys = keys;
        return true;
    }
    void unregisterKeys() override { registeredKeys = {}; }
    bool registered() const override { return !registeredKeys.isEmpty(); }
};

} // namespace

class GlobalShortcutTests : public QObject {
    Q_OBJECT

    enum class NextPress { Tap, Repeat, Hold, Toggle, PushToTalk, Silence, Cancel, Rebind };

private slots:
    void init()
    {
        SettingsStore().raw().clear();
    }

    void shortcutReleaseWhilePermissionPending_data()
    {
        QTest::addColumn<bool>("hold");
        QTest::newRow("tap") << false;
        QTest::newRow("hold") << true;
    }

    void shortcutReleaseWhilePermissionPending()
    {
        QFETCH(bool, hold);
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        ApplicationController controller(true, platform);
        controller.settings()->edit([](AppSettings &draft) { draft.setupCompleted = true; return true; });
        emit platform->binder->activated();
        QVERIFY(platform->microphoneAnswer);
        QCOMPARE(controller.session()->state(), DictationState::Idle);
        // The binder's hold, not the wall clock: a slow runner turns a tap
        // timed from the press into a hold.
        emit platform->binder->deactivated(hold ? 410 : 80);
        platform->microphoneAnswer(true);
        QCOMPARE(controller.session()->state(), hold ? DictationState::Idle : DictationState::Starting);
        controller.stopListening();
    }

    // While a selection edit waits for review, holding the Global Shortcut in
    // push-to-talk mode dictates a follow-up once the hold delay passes.
    // The review names the dictation shortcut as what dictates a follow-up.
    void changingTheDictationShortcutRenamesTheReviewsFollowUpKeys()
    {
        const FakePlatformComposition platform(platformComposition());
        SettingsStore settings;
        GlobalShortcuts shortcuts(platform, &settings, nullptr);
        QString followUp;
        connect(&shortcuts, &GlobalShortcuts::reviewKeysChanged, this,
                [&followUp](const ReviewKeys &keys) { followUp = keys.followUp; });
        const ShortcutBinding keys(QKeySequence(Qt::CTRL | Qt::Key_K));
        QVERIFY(shortcuts.setShortcut(GlobalShortcutRole::Dictation, keys));
        QCOMPARE(followUp, keys.displayText());
    }

    void pushToTalkDictatesAFollowUpToAReview()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        platform->fakeTarget = true;
        platform->audioInputs = [](QObject *parent) { return new FakeAudioInput(parent); };
        ApplicationController controller(true, platform);
        SettingsStore *settings = controller.settings();
        settings->edit([](AppSettings &draft) {
            draft.setupCompleted = true;
            draft.shortcutActivationMode = ShortcutActivationMode::PushToTalk;
            draft.refinement.services.order = {QStringLiteral("openai")};
            return true;
        });
        FakeSpeechTranscriber *speech = nullptr;
        FakeRefiner *refiner = nullptr;
        registerFakeSpeechProvider(*controller.providerRegistry(), &speech);
        registerFakeRefiner(*controller.providerRegistry(), &refiner);
        platform->target->target.applicationId = QStringLiteral("org.kde.kate");
        platform->target->target.selectedText = QStringLiteral("Wednesday");
        platform->target->target.selectionStart = 0;
        platform->target->target.selectionEnd = 9;
        DictationSession *session = controller.session();
        session->startListening();
        QTRY_COMPARE(session->state(), DictationState::Listening);
        speech->emitFinalText(QStringLiteral("make it Thursday"));
        session->stopListening();
        QTRY_COMPARE(refiner->refineCalls, 1);
        refiner->emitCompletedText(QStringLiteral("Thursday"));
        QCOMPARE(session->state(), DictationState::Reviewing);

        emit platform->binder->activated();
        QTRY_VERIFY(platform->microphoneAnswer);
        platform->microphoneAnswer(true);
        QTRY_COMPARE(session->state(), DictationState::Listening);
        // Released with nothing said, the follow-up leaves the review as it was.
        emit platform->binder->deactivated();
        QTRY_COMPARE(session->state(), DictationState::Reviewing);
        controller.cancel();
        QCOMPARE(session->state(), DictationState::Idle);
    }

    void shortcutWhileStopping_data()
    {
        QTest::addColumn<NextPress>("gesture");
        QTest::addColumn<bool>("restart");
        QTest::newRow("tap") << NextPress::Tap << true;
        QTest::newRow("repeated taps") << NextPress::Repeat << true;
        QTest::newRow("silence") << NextPress::Silence << true;
        QTest::newRow("released hold") << NextPress::Hold << false;
        QTest::newRow("toggle ignores hold") << NextPress::Toggle << true;
        QTest::newRow("released push-to-talk") << NextPress::PushToTalk << false;
        QTest::newRow("cancel") << NextPress::Cancel << false;
        QTest::newRow("rebind") << NextPress::Rebind << false;
    }

    void shortcutWhileStopping()
    {
        QFETCH(NextPress, gesture);
        QFETCH(bool, restart);
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        platform->fakeTarget = true;
        platform->audioInputs = [](QObject *parent) { return new FakeAudioInput(parent); };
        platform->textDeliveries = [](QObject *parent) { return new FakeDelivery(parent); };
        ApplicationController controller(true, platform);
        controller.settings()->edit([gesture](AppSettings &draft) {
            draft.setupCompleted = true;
            if (gesture == NextPress::Toggle) {
                draft.shortcutActivationMode = ShortcutActivationMode::Toggle;
            } else if (gesture == NextPress::PushToTalk) {
                draft.shortcutActivationMode = ShortcutActivationMode::PushToTalk;
            } else {
                draft.shortcutActivationMode = ShortcutActivationMode::Hybrid;
            }
            draft.refinement.enabled = false;
            return true;
        });
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(*controller.providerRegistry(), &speech);
        DictationSession *session = controller.session();
        QSignalSpy delivered(session, &DictationSession::transcriptDelivered);
        session->startListening();
        QTRY_COMPARE(session->state(), DictationState::Listening);
        speech->autoCompleteOnFinish = false;
        session->stopListening();
        QTRY_COMPARE(speech->stopCalls, 1);
        QCOMPARE(session->state(), DictationState::Stopping);

        const int presses = gesture == NextPress::Repeat ? 4 : 1;
        for (int i = 0; i < presses; ++i) {
            emit platform->binder->activated();
            if (gesture == NextPress::PushToTalk) {
                QTest::qWait(300);
            }
            // As on a desktop where microphone permission is already granted.
            if (platform->microphoneAnswer) {
                std::exchange(platform->microphoneAnswer, {})(true);
            }
            const bool held = gesture == NextPress::Hold || gesture == NextPress::Toggle;
            emit platform->binder->deactivated(held ? 410 : 80);
        }
        if (gesture == NextPress::Cancel) {
            controller.cancel();
            QCOMPARE(session->state(), DictationState::Idle);
        } else if (gesture == NextPress::Silence) {
            speech->emitCompletion();
            QTRY_COMPARE(session->state(), DictationState::Error);
        } else {
            if (gesture == NextPress::Rebind) {
                emit platform->binder->bindingChanged();
            }
            speech->emitFinalText(QStringLiteral("First sentence"));
            speech->emitCompletion();
            QTRY_COMPARE(delivered.size(), 1);
            QCOMPARE(delivered.first().first().toString(), QStringLiteral("First sentence"));
        }
        QCoreApplication::processEvents();
        if (restart) {
            QTRY_VERIFY(platform->microphoneAnswer);
            platform->microphoneAnswer(true);
            QTRY_COMPARE(session->state(), DictationState::Listening);
            controller.cancel();
        } else {
            QVERIFY(!platform->microphoneAnswer);
        }
    }

    void shortcutReleasePreservesRecordingError()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        platform->audioInputs = [](QObject *parent) { return new test::FakeAudioInput(parent); };
        ApplicationController controller(true, platform);
        controller.settings()->edit([](AppSettings &draft) {
            draft.setupCompleted = true;
            draft.speech.services.order = {QStringLiteral("codex")};
            return true;
        });
        // A speech provider that prepares, so the session asks the
        // microphone to start.
        controller.providerRegistry()->registerSpeechProvider(
            {QStringLiteral("codex"), QStringLiteral("ChatGPT Codex")},
            [](QObject *parent) { return new test::FakeSpeechTranscriber(parent); });
        emit platform->binder->activated();
        QVERIFY(platform->microphoneAnswer);
        platform->microphoneAnswer(true);
        QCOMPARE(controller.session()->state(), DictationState::Starting);
        auto *audio = static_cast<test::FakeAudioInput *>(controller.findChild<AudioInput *>());
        QVERIFY(audio);
        // Only a microphone the session asked to start can fail its start.
        QTRY_VERIFY(audio->started);
        // Nor does any come back.
        audio->startResult = false;
        audio->emitFailure(QStringLiteral("Test microphone disconnected"));
        QTRY_COMPARE(controller.session()->state(), DictationState::Error);
        QSignalSpy hidden(controller.session(), &DictationSession::popupHideRequested);
        emit platform->binder->deactivated(410);
        QCOMPARE(controller.session()->state(), DictationState::Error);
        QVERIFY(hidden.isEmpty());
    }

    void hybridTimesTheHoldByTheKeyNotByWhenTheReleaseIsHandled_data()
    {
        QTest::addColumn<qint64>("heldMs");
        QTest::addColumn<bool>("keepsDictating");
        QTest::newRow("tap") << qint64(80) << true;
        QTest::newRow("hold") << qint64(410) << false;
    }

    // The first dictation after a launch opens the microphone cold, and the
    // main thread only gets to a tap's release once that is done. The binder's
    // physical hold, not the delay, decides whether it was push-to-talk.
    void hybridTimesTheHoldByTheKeyNotByWhenTheReleaseIsHandled()
    {
        QFETCH(qint64, heldMs);
        QFETCH(bool, keepsDictating);
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        ApplicationController controller(true, platform);
        controller.settings()->edit([](AppSettings &draft) {
            draft.setupCompleted = true;
            draft.shortcutActivationMode = ShortcutActivationMode::Hybrid;
            return true;
        });

        emit platform->binder->activated();
        QVERIFY(platform->microphoneAnswer);
        platform->microphoneAnswer(true);
        QCOMPARE(controller.session()->state(), DictationState::Starting);
        QTest::qSleep(410);
        emit platform->binder->deactivated(heldMs);
        QCOMPARE(controller.session()->state(),
                 keepsDictating ? DictationState::Starting : DictationState::Idle);
        controller.stopListening();
    }

    // A single-key backend that timestamps its events reports the hold between
    // them; one that cannot leaves the controller to time it.
    void singleKeyBinderReportsThePhysicalHold()
    {
        SettingsStore settings;
        FakeSingleKeyShortcutBinder binder(&settings, GlobalShortcutBinder::actionFor(GlobalShortcutRole::Dictation));
        QSignalSpy released(&binder, &GlobalShortcutBinder::deactivated);

        binder.keyDown(1000);
        binder.keyUp(1080);
        QCOMPARE(released.count(), 1);
        QCOMPARE(released.takeFirst().at(0).toLongLong(), 80);

        binder.keyDown();
        binder.keyUp();
        QCOMPARE(released.count(), 1);
        QCOMPARE(released.takeFirst().at(0).toLongLong(), -1);

        // A press without a timestamp leaves nothing to measure a timed
        // release against.
        binder.keyDown();
        binder.keyUp(2000);
        QCOMPARE(released.takeFirst().at(0).toLongLong(), -1);
    }

    // A binding changed while its key is down no longer watches that key, so
    // the change is its release: push-to-talk must not stay held.
    void rebindingAHeldKeyReleasesIt()
    {
        SettingsStore settings;
        FakeSingleKeyShortcutBinder binder(&settings, GlobalShortcutBinder::actionFor(GlobalShortcutRole::Dictation));
        QVERIFY(binder.setShortcut(ShortcutBinding::singleKey(QStringLiteral("F13"))));
        QSignalSpy released(&binder, &GlobalShortcutBinder::deactivated);

        binder.keyDown();
        QVERIFY(binder.setShortcut(ShortcutBinding::singleKey(QStringLiteral("F14"))));
        QCOMPARE(released.count(), 1);
        binder.keyDown();
        QVERIFY(binder.setShortcut({}));
        QCOMPARE(released.count(), 2);
    }

    // macOS reports Caps Lock's presses but never a release. Under
    // push-to-talk one press starts dictation and the next ends it.
    void pushToTalkOnAKeyWithoutReleaseToggles()
    {
        SettingsStore settings;
        settings.edit([](AppSettings &draft) {
            draft.shortcutActivationMode = ShortcutActivationMode::PushToTalk;
            return true;
        });
        FakeSingleKeyShortcutBinder binder(&settings, GlobalShortcutBinder::actionFor(GlobalShortcutRole::Dictation));
        bool dictating = false;
        ShortcutGesture gesture(settings, [&dictating] { return dictating; });
        connect(&binder, &GlobalShortcutBinder::activated, &gesture, &ShortcutGesture::press);
        connect(&binder, &GlobalShortcutBinder::deactivated, &gesture, &ShortcutGesture::release);
        QSignalSpy started(&gesture, &ShortcutGesture::startRequested);
        QSignalSpy toggled(&gesture, &ShortcutGesture::toggleRequested);

        binder.keyPressedWithoutRelease();
        QTRY_COMPARE(started.count(), 1);
        dictating = true;
        binder.keyPressedWithoutRelease();
        QCOMPARE(toggled.count(), 1);
    }

    // A held key's auto-repeat presses arrive as extra activated() signals on
    // some Linux desktops. Once the platform has proven it reports releases,
    // repeats between a press and its release must not toggle the session off.
    void shortcutAutoRepeatDoesNotToggle()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        ApplicationController controller(true, platform);
        controller.settings()->edit([](AppSettings &draft) { draft.setupCompleted = true; return true; });

        // A completed tap teaches the controller that releases arrive here.
        emit platform->binder->activated();
        QVERIFY(platform->microphoneAnswer);
        platform->microphoneAnswer(true);
        emit platform->binder->deactivated();
        controller.stopListening();
        QCOMPARE(controller.session()->state(), DictationState::Idle);

        platform->microphoneAnswer = nullptr;
        emit platform->binder->activated();
        QVERIFY(platform->microphoneAnswer);
        platform->microphoneAnswer(true);
        QCOMPARE(controller.session()->state(), DictationState::Starting);
        emit platform->binder->activated();
        QCOMPARE(controller.session()->state(), DictationState::Starting);
        // This binder cannot tell how long the key was held, so the hold is
        // timed from the first press.
        QTest::qSleep(410);
        emit platform->binder->deactivated();
        QCOMPARE(controller.session()->state(), DictationState::Idle);
    }

    // Before any release is seen the guard is intentionally inert, so this same
    // input (two presses, no release) also stands in for the first-ever hold on
    // a backend that streams auto-repeat: it toggles off, the irreducible cost
    // of the toggle bias. Every hold after the first release is covered by
    // shortcutAutoRepeatDoesNotToggle. The assertion here guards the
    // m_shortcutReleaseSeen condition against being broadened away: a bare
    // m_shortcutDown guard would swallow this press forever on a no-release
    // desktop, stranding the session.
    void secondPressWithoutReleaseStillToggles()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        ApplicationController controller(true, platform);
        controller.settings()->edit([](AppSettings &draft) { draft.setupCompleted = true; return true; });
        emit platform->binder->activated();
        QVERIFY(platform->microphoneAnswer);
        platform->microphoneAnswer(true);
        QCOMPARE(controller.session()->state(), DictationState::Starting);
        emit platform->binder->activated();
        QCOMPARE(controller.session()->state(), DictationState::Idle);
    }

    // Push-to-talk starts nothing for a brush of the key, and a real hold
    // dictates until the key comes up.
    void pushToTalkIgnoresABrushAndEndsWithTheKey()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        ApplicationController controller(true, platform);
        controller.settings()->edit([](AppSettings &draft) {
            draft.setupCompleted = true;
            draft.shortcutActivationMode = ShortcutActivationMode::PushToTalk;
            return true;
        });

        emit platform->binder->activated();
        emit platform->binder->deactivated();
        QTest::qWait(300);
        QVERIFY(!platform->microphoneAnswer);
        QCOMPARE(controller.session()->state(), DictationState::Idle);

        emit platform->binder->activated();
        QTRY_VERIFY(platform->microphoneAnswer);
        platform->microphoneAnswer(true);
        QCOMPARE(controller.session()->state(), DictationState::Starting);
        emit platform->binder->deactivated();
        QCOMPARE(controller.session()->state(), DictationState::Idle);
    }

    void toggleModeIgnoresReleaseAndTogglesOnEveryPress()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        ApplicationController controller(true, platform);
        controller.settings()->edit([](AppSettings &draft) {
            draft.setupCompleted = true;
            draft.shortcutActivationMode = ShortcutActivationMode::Toggle;
            return true;
        });

        emit platform->binder->activated();
        QVERIFY(platform->microphoneAnswer);
        platform->microphoneAnswer(true);
        QCOMPARE(controller.session()->state(), DictationState::Starting);
        // A hold that hybrid would treat as push-to-talk changes nothing here.
        emit platform->binder->deactivated(410);
        QCOMPARE(controller.session()->state(), DictationState::Starting);
        emit platform->binder->activated();
        QCOMPARE(controller.session()->state(), DictationState::Idle);
    }

    // The Cancel Shortcut's press throws away a start still waiting on the
    // microphone grant.
    void cancelShortcutDropsAPendingMicrophoneStart()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        ApplicationController controller(true, platform);
        controller.settings()->edit([](AppSettings &draft) { draft.setupCompleted = true; return true; });
        controller.startListening();
        QVERIFY(platform->microphoneAnswer);
        emit platform->cancelBinder->activated();
        platform->microphoneAnswer(true);
        QCOMPARE(controller.session()->state(), DictationState::Idle);
    }

    // Cancel drops push-to-talk's deferred start, and the key's release after
    // a cancel leaves the next dictation alone.
    void cancelDropsADeferredPushToTalkStartAndItsRelease()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        ApplicationController controller(true, platform);
        controller.settings()->edit([](AppSettings &draft) {
            draft.setupCompleted = true;
            draft.shortcutActivationMode = ShortcutActivationMode::PushToTalk;
            return true;
        });

        emit platform->binder->activated();
        controller.cancel();
        QTest::qWait(300);
        QVERIFY(!platform->microphoneAnswer);
        emit platform->binder->deactivated();

        emit platform->binder->activated();
        QTRY_VERIFY(platform->microphoneAnswer);
        platform->microphoneAnswer(true);
        QCOMPARE(controller.session()->state(), DictationState::Starting);
        controller.cancel();
        QCOMPARE(controller.session()->state(), DictationState::Idle);
        platform->microphoneAnswer = nullptr;
        controller.startListening();
        platform->microphoneAnswer(true);
        emit platform->binder->deactivated();
        QCOMPARE(controller.session()->state(), DictationState::Starting);
        controller.cancel();
    }

    // No two Global Shortcuts share a binding.
    void cancelShortcutRefusesTheDictationShortcut()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        ApplicationController controller(true, platform);
        const ShortcutBinding keys(QKeySequence(Qt::META | Qt::ALT | Qt::Key_C));
        QVERIFY(controller.shortcuts()->setShortcut(GlobalShortcutRole::Dictation, keys));
        QString error;
        QVERIFY(!controller.shortcuts()->setShortcut(GlobalShortcutRole::Cancel, keys, &error));
        QCOMPARE(error, QStringLiteral("That is already the Global Shortcut for dictation."));
        QVERIFY(controller.shortcuts()->binder(GlobalShortcutRole::Cancel)->shortcut().isEmpty());

        const ShortcutBinding c{QKeySequence(Qt::Key_C)};
        QVERIFY(controller.shortcuts()->setShortcut(GlobalShortcutRole::Cancel, c));
        QVERIFY(!controller.shortcuts()->setShortcut(GlobalShortcutRole::Pause, c, &error));
        QCOMPARE(error, QStringLiteral("That is already the Cancel Shortcut."));
        QVERIFY(controller.shortcuts()->binder(GlobalShortcutRole::Pause)->shortcut().isEmpty());
    }

    // The Cancel and Pause Shortcuts hold their keys only while a Dictation
    // Session can use them, so a bare key types normally the rest of the time.
    void sessionShortcutsAreArmedOnlyDuringASession()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        ApplicationController controller(true, platform);
        controller.settings()->edit([](AppSettings &draft) { draft.setupCompleted = true; return true; });
        QVERIFY(!platform->cancelBinder->armed);
        QVERIFY(!platform->pauseBinder->armed);

        controller.startListening();
        platform->microphoneAnswer(true);
        QCOMPARE(controller.session()->state(), DictationState::Starting);
        QVERIFY(platform->cancelBinder->armed);
        // Pause applies from Listening on.
        QVERIFY(!platform->pauseBinder->armed);

        controller.cancel();
        QCOMPARE(controller.session()->state(), DictationState::Idle);
        QVERIFY(!platform->cancelBinder->armed);
        QVERIFY(!platform->pauseBinder->armed);
    }

    // A Cancel Shortcut that could not be taken back after recording is
    // reported as the Cancel Shortcut's, so its row shows it. The dictation
    // shortcut's error wins when both fail.
    void resumingTheShortcutsReportsWhichShortcutFailed()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        ApplicationController controller(true, platform);
        GlobalShortcutRole failed = GlobalShortcutRole::Dictation;
        platform->cancelBinder->resumeError = QStringLiteral("cancel taken");
        controller.shortcuts()->suspend();
        QCOMPARE(controller.shortcuts()->resume(&failed), QStringLiteral("cancel taken"));
        QCOMPARE(int(failed), int(GlobalShortcutRole::Cancel));

        platform->binder->resumeError = QStringLiteral("dictation taken");
        controller.shortcuts()->suspend();
        QCOMPARE(controller.shortcuts()->resume(&failed), QStringLiteral("dictation taken"));
        QCOMPARE(int(failed), int(GlobalShortcutRole::Dictation));

        platform->binder->resumeError.clear();
        platform->cancelBinder->resumeError.clear();
        platform->pauseBinder->resumeError = QStringLiteral("pause taken");
        controller.shortcuts()->suspend();
        QCOMPARE(controller.shortcuts()->resume(&failed), QStringLiteral("pause taken"));
        QCOMPARE(int(failed), int(GlobalShortcutRole::Pause));
    }

    // A watcher cannot stop a key, so it refuses a session shortcut on a key
    // that types; the dictation shortcut may still take one.
    void watchersRefuseTypingKeysForSessionShortcuts()
    {
        const ShortcutBinding c = ShortcutBinding::singleKey(QStringLiteral("KeyC"));
        const ShortcutBinding f13 = ShortcutBinding::singleKey(QStringLiteral("F13"));
        SettingsStore settings;
        for (const GlobalShortcutRole role : {GlobalShortcutRole::Cancel, GlobalShortcutRole::Pause}) {
            FakeSingleKeyShortcutBinder session(&settings, GlobalShortcutBinder::actionFor(role));
            QCOMPARE(session.unsupportedBindingReason(c),
                     QStringLiteral("Speecher can only watch %1, not take it from other apps, so it would "
                                    "still type while you dictate. Use another key or a key combination.")
                         .arg(c.displayText()));
            QVERIFY(session.unsupportedBindingReason(f13).isEmpty());
        }
        FakeSingleKeyShortcutBinder dictation(&settings, GlobalShortcutBinder::actionFor(GlobalShortcutRole::Dictation));
        QVERIFY(dictation.unsupportedBindingReason(c).isEmpty());
    }

    // The Cancel Shortcut keeps its binding under its own key, next to the
    // dictation shortcut's, and a new binder reads it back.
    void cancelShortcutPersistsUnderItsOwnKey()
    {
        SettingsStore settings;
        const GlobalShortcutAction cancel = GlobalShortcutBinder::actionFor(GlobalShortcutRole::Cancel);
        const ShortcutBinding f13 = ShortcutBinding::singleKey(QStringLiteral("F13"));

        FakeSingleKeyShortcutBinder binder(&settings, cancel);
        QVERIFY(binder.setShortcut(f13));
        QCOMPARE(settings.raw().value(QStringLiteral("shortcuts/cancelDictation")).toString(), QStringLiteral("key:F13"));
        QVERIFY(!settings.raw().contains(QStringLiteral("shortcuts/toggleDictation")));

        FakeSingleKeyShortcutBinder restored(&settings, cancel);
        restored.bind();
        QCOMPARE(restored.shortcut(), f13);
        QVERIFY(restored.setShortcut({}));
        QVERIFY(!settings.raw().contains(QStringLiteral("shortcuts/cancelDictation")));
    }

    // A session shortcut holds its keys only while armed and not suspended,
    // so a bare key types as usual between sessions. Keys another app owns
    // are refused while they are chosen, suspended or not, and the binding
    // stays as it was.
    void sessionShortcutHoldsItsKeysOnlyWhileArmed()
    {
        SettingsStore settings;
        FakeSessionShortcutBinder binder(&settings, GlobalShortcutBinder::actionFor(GlobalShortcutRole::Cancel));
        const QKeySequence bare(Qt::Key_C);
        QVERIFY(binder.setShortcut(ShortcutBinding(bare)));
        QVERIFY(binder.held.isEmpty());
        binder.setArmed(true);
        QCOMPARE(binder.held, bare);
        binder.suspend();
        QVERIFY(binder.held.isEmpty());
        QCOMPARE(binder.resume(), QString());
        QCOMPARE(binder.held, bare);
        binder.setArmed(false);
        QVERIFY(binder.held.isEmpty());

        binder.ownedElsewhere = QKeySequence(Qt::Key_X);
        const ShortcutBinding owned{binder.ownedElsewhere};
        QString error;
        QVERIFY(!binder.setShortcut(owned, &error));
        QCOMPARE(error, QStringLiteral("%1 is already a shortcut in another app.").arg(owned.displayText()));
        binder.suspend();
        QVERIFY(!binder.setShortcut(owned));
        QCOMPARE(binder.resume(), QString());
        QCOMPARE(binder.shortcut().combination(), bare);

        // Arming takes the stored binding after a restart, and nothing once
        // the binding is removed.
        FakeSessionShortcutBinder restored(&settings, GlobalShortcutBinder::actionFor(GlobalShortcutRole::Cancel));
        restored.bind();
        restored.setArmed(true);
        QCOMPARE(restored.held, bare);
        QVERIFY(restored.removeRegistration());
        QVERIFY(restored.held.isEmpty());
        QVERIFY(restored.shortcut().isEmpty());
    }

    // On macOS and Windows the Dictation shortcut lives in settings. One never
    // set binds the default; one the person cleared stays cleared at the next
    // launch instead of coming back as the default.
    void clearedHotKeyStaysClearedAfterRestart()
    {
        SettingsStore settings;
        const GlobalShortcutAction dictation = GlobalShortcutBinder::actionFor(GlobalShortcutRole::Dictation);

        FakeHotKeyShortcutBinder first(&settings, dictation);
        first.bind();
        QCOMPARE(first.registeredKeys, GlobalShortcutBinder::defaultShortcut());
        QVERIFY(first.setShortcut({}));
        QVERIFY(first.registeredKeys.isEmpty());

        FakeHotKeyShortcutBinder relaunched(&settings, dictation);
        relaunched.bind();
        QVERIFY(relaunched.shortcut().isEmpty());
        QVERIFY(relaunched.registeredKeys.isEmpty());
    }

    // Delivery injects keystrokes, so both shortcuts must look away from the
    // deliver() call until its delivered(): a single-key binding on an
    // injected key would otherwise take the paste for the user's finger.
    void deliverySuspendsBothShortcutsUntilItIsDelivered()
    {
        FakeGlobalShortcutBinder dictation;
        FakeGlobalShortcutBinder cancel;
        struct ProbingDelivery final : TextDeliveryAdapter {
            FakeGlobalShortcutBinder *dictation = nullptr;
            FakeGlobalShortcutBinder *cancel = nullptr;
            int dictationSuspensions = -1;
            int cancelSuspensions = -1;
            void deliver(const OutputSettings &, const DeliveryContent &, const Target &, const PastingChoice &) override
            {
                dictationSuspensions = dictation->suspendCount - dictation->resumeCount;
                cancelSuspensions = cancel->suspendCount - cancel->resumeCount;
            }
        };
        ProbingDelivery inner;
        inner.dictation = &dictation;
        inner.cancel = &cancel;
        ShortcutSuspendingDelivery delivery(&inner, {&dictation, &cancel});
        std::optional<bool> deliveredOk;
        connect(&delivery, &TextDeliveryAdapter::delivered, this,
                [&deliveredOk](const DeliveryResult &result) { deliveredOk = result.ok; });

        delivery.deliver({}, {}, {}, {});
        QCOMPARE(inner.dictationSuspensions, 1);
        QCOMPARE(inner.cancelSuspensions, 1);
        QCOMPARE(dictation.resumeCount, 0);
        QCOMPARE(cancel.resumeCount, 0);

        emit inner.delivered(DeliveryResult{true});
        QCOMPARE(dictation.resumeCount, 1);
        QCOMPARE(cancel.resumeCount, 1);
        QCOMPARE(deliveredOk, std::optional<bool>(true));
    }

    // Dictation and Paste Again both inject the paste keys, so every shortcut
    // looks away while either delivers, the Recording Shortcut as well: bound
    // to Ctrl+V, it would otherwise take the paste.
    void everyDeliverySuspendsEveryShortcut()
    {
        const auto platform = std::make_shared<FakePlatformComposition>(platformComposition());
        QList<FakeDelivery *> deliveries;
        platform->textDeliveries = [&deliveries](QObject *parent) {
            deliveries.append(new FakeDelivery(parent));
            deliveries.last()->holdsAnswer = true;
            return deliveries.last();
        };
        ApplicationController controller(true, platform);
        const QList<FakeGlobalShortcutBinder *> binders{platform->binder, platform->cancelBinder, platform->pauseBinder,
                                                       platform->pasteAgainBinder, platform->recordingBinder};
        const QList<ShortcutSuspendingDelivery *> suspending =
            controller.findChildren<ShortcutSuspendingDelivery *>(Qt::FindDirectChildrenOnly);
        QCOMPARE(suspending.size(), 2);
        QCOMPARE(deliveries.size(), 2);

        for (qsizetype each = 0; each < suspending.size(); ++each) {
            suspending[each]->deliver({}, {}, {}, {});
            for (FakeGlobalShortcutBinder *binder : binders) {
                QCOMPARE(binder->suspendCount - binder->resumeCount, 1);
            }
            for (FakeDelivery *delivery : deliveries) {
                if (delivery->calls > delivery->answers) {
                    delivery->answer();
                }
            }
            for (FakeGlobalShortcutBinder *binder : binders) {
                QCOMPARE(binder->suspendCount - binder->resumeCount, 0);
            }
        }
    }

    // Deliveries that overlap share one suspension, which lifts with the last
    // answer: the binders do not count theirs.
    void overlappingDeliveriesKeepShortcutsSuspendedUntilTheLastAnswer()
    {
        FakeGlobalShortcutBinder dictation;
        FakeDelivery inner;
        inner.holdsAnswer = true;
        ShortcutSuspendingDelivery delivery(&inner, {&dictation});

        delivery.deliver({}, {}, {}, {});
        delivery.deliver({}, {}, {}, {});
        QCOMPARE(dictation.suspendCount, 1);
        inner.answer();
        QCOMPARE(dictation.resumeCount, 0);
        inner.answer();
        QCOMPARE(dictation.resumeCount, 1);
    }

    // A binder that keeps its registration through delivery, as Plasma's
    // combination binder does, is neither suspended nor resumed by it; the
    // single key routed beside it still is, and recording suspends both.
    void deliveryLeavesARegistrationKeepingBinderAlone()
    {
        struct RegistrationKeepingBinder final : FakeGlobalShortcutBinder {
            void suspendForDelivery() override {}
            void resumeAfterDelivery() override {}
        };
        auto *combination = new RegistrationKeepingBinder;
        auto *singleKey = new FakeGlobalShortcutBinder;
        RoutingShortcutBinder router(combination, singleKey);
        FakeDelivery inner;
        inner.holdsAnswer = true;
        ShortcutSuspendingDelivery delivery(&inner, {&router});

        delivery.deliver({}, {}, {}, {});
        inner.answer();
        QCOMPARE(combination->suspendCount, 0);
        QCOMPARE(combination->resumeCount, 0);
        QCOMPARE(singleKey->suspendCount, 1);
        QCOMPARE(singleKey->resumeCount, 1);

        router.suspend();
        QCOMPARE(combination->suspendCount, 1);
    }

#ifdef Q_OS_LINUX
    // The desktop-service binders take combinations only, so each turns a
    // single-key binding away with a reason the UI can show, while
    // combinations pass the per-binding check as before. The watching binders
    // have their own coverage in the keywatch and x11 suites.
    void bindersRefuseASingleKeyWithAReason()
    {
        const ShortcutBinding rightAlt = ShortcutBinding::singleKey(QStringLiteral("AltRight"));
        const ShortcutBinding combo(QKeySequence(Qt::META | Qt::ALT | Qt::Key_D));
        SettingsStore settings;
        QList<GlobalShortcutBinder *> binders{new KGlobalAccelShortcutBinder(),
                                              new PortalGlobalShortcutBinder(&settings)};
        for (GlobalShortcutBinder *binder : binders) {
            const std::unique_ptr<GlobalShortcutBinder> owned(binder);
            QVERIFY(binder->unsupportedBindingReason(combo).isEmpty());
            QVERIFY(!binder->unsupportedBindingReason(rightAlt).isEmpty());
            QString error;
            QVERIFY(!binder->setShortcut(rightAlt, &error));
            QVERIFY(!error.isEmpty());
        }
    }
#endif
};

SPEECHER_TEST_SUITE(global_shortcuts, GlobalShortcutTests)

#include "test_global_shortcuts.moc"
