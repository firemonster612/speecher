#include "common/test_prelude.h"
#include "common/delivery_doubles.h"
#include "common/delivery_waits.h"
#include "common/test_doubles.h"
#include "output/DeliveryNeeds.h"

#include <QTimer>

#include <optional>

using namespace speecher::test;

namespace {

// Presses the paste keys once the gate clears, counting each press; a
// refused gate presses nothing.
ScriptedBackend::Deliver gatedPress(int &pressed)
{
    return [&pressed](const DeliveryBackend::PasteGate &clearToInject,
                      std::function<void(const DeliveryBackend::Outcome &)> done) {
        const auto press = [&pressed, done](bool clear) {
            pressed += clear ? 1 : 0;
            done({clear, false, clear ? QString() : QStringLiteral("The active window changed or could not be verified")});
        };
        if (clearToInject) {
            clearToInject(press);
        } else {
            press(true);
        }
    };
}

} // namespace

class DeliveryTests : public QObject {
    Q_OBJECT

private slots:
    // The Press step has one backend per platform; Linux has it once the
    // virtual keyboard is set up.
    void pressMethodIsThePlatformsPasteKeys()
    {
        OutputSettings settings;
        settings.ydotoolEnabled = true;
#ifdef Q_OS_MACOS
        QCOMPARE(TextDelivery::pressMethod(settings), QString::fromLatin1(PasteKeys::MacPaste));
        settings.ydotoolEnabled = false;
        QCOMPARE(TextDelivery::pressMethod(settings), QString::fromLatin1(PasteKeys::MacPaste));
#elif defined(Q_OS_WIN)
        QCOMPARE(TextDelivery::pressMethod(settings), QString::fromLatin1(PasteKeys::WinPaste));
        settings.ydotoolEnabled = false;
        QCOMPARE(TextDelivery::pressMethod(settings), QString::fromLatin1(PasteKeys::WinPaste));
#else
        QCOMPARE(TextDelivery::pressMethod(settings), QString::fromLatin1(PasteKeys::Ydotool));
        settings.ydotoolEnabled = false;
        QCOMPARE(TextDelivery::pressMethod(settings), QString());
#endif
    }

    // The last step on stays on.
    void theLastDeliveryStepStaysOn()
    {
        const DeliverySteps keepOnly{.insert = false, .press = false, .keep = true};
        QCOMPARE(keepOnly.withStep(DeliveryStep::Keep, false), keepOnly);
        QCOMPARE(keepOnly.withStep(DeliveryStep::Press, true),
                 (DeliverySteps{.insert = false, .press = true, .keep = true}));
        QCOMPARE(DeliverySteps{}.withStep(DeliveryStep::Insert, false),
                 (DeliverySteps{.insert = false, .press = true, .keep = true}));
    }

    void accessibleTerminalWithoutApplicationIdUsesTerminalPaste()
    {
        std::optional<PasteKeyCombo> attemptedKeys;
        QStringList attempts;
        FakeTargetProvider targetProvider;
        TextDelivery delivery(
            [&](const QString &method, const OutputSettings &settings, PasteKeyCombo keys) {
                attemptedKeys = keys;
                return recorded(attempts)(method, settings, keys);
            },
            &targetProvider);
        Target target;
        target.accessible = true;
        target.role = QStringLiteral("terminal");

        deliverAndWait(delivery, pasteOnly(), helloContent(), target, resolveApp(target, {}).pasting);

        // macOS terminals take Cmd+V like everything else.
        QCOMPARE(attemptedKeys, shiftKeysDiffer ? PasteKeyCombo::WithShift : PasteKeyCombo::Standard);
    }

    // A secure field gets neither insertion nor keys: only Keep, and with
    // Keep off nothing at all.
    void secureTargetsOnlyKeepTheWords()
    {
        for (const bool keep : {true, false}) {
            QApplication::clipboard()->setText(QStringLiteral("previous clipboard"));
            QStringList attempts;
            FakeTargetProvider targetProvider;
            targetProvider.directInsertionAvailable = true;
            TextDelivery delivery(recorded(attempts), &targetProvider);
            OutputSettings settings;
            settings.ydotoolEnabled = true;
            settings.steps.keep = keep;
            Target target;
            target.applicationId = QStringLiteral("org.kde.kate");
            target.secure = true;
            const DeliveryResult result = deliverAndWait(
                delivery, settings, makeDeliveryContent(QStringLiteral("hunter2"), OutputFormat::PlainText), target);
            QCOMPARE(targetProvider.insertCalls, 0);
            QVERIFY(attempts.isEmpty());
            QCOMPARE(result.ok, keep);
            QCOMPARE(result.receipt, keep ? DeliveryReceipt::Copied : DeliveryReceipt::None);
            QCOMPARE(QApplication::clipboard()->text(), keep ? QStringLiteral("hunter2") : QStringLiteral("previous clipboard"));
        }
    }

    void outputContentBuildsSafeDualMimeRepresentations()
    {
        const DeliveryContent plain = makeDeliveryContent(QStringLiteral("<b>Hello</b>"), OutputFormat::PlainText);
        QCOMPARE(plain.plainText, QStringLiteral("<b>Hello</b>"));
        QVERIFY(!plain.html);

        const DeliveryContent rich = makeDeliveryContent(
            QStringLiteral("<b>Hello</b>\nline two\n\nnext"),
            OutputFormat::Html);
        QCOMPARE(rich.plainText, QStringLiteral("<b>Hello</b>\nline two\n\nnext"));
        QVERIFY(rich.html);
        QCOMPARE(*rich.html,
                 QStringLiteral("<p>&lt;b&gt;Hello&lt;/b&gt;<br>line two</p>\n<p>next</p>"));
        QVERIFY(!rich.html->contains(QStringLiteral("<b>Hello</b>")));
    }

    // A delivery whose step never answers is answered anyway, once, at the
    // deadline; its step answering late changes nothing, and the delivery
    // asked for after it still runs.
    void aStuckDeliveryIsAnsweredOnceAtTheDeadline()
    {
        FakeTargetProvider targetProvider;
        // The first paste never answers; the next one does at once.
        std::function<void(const DeliveryBackend::Outcome &)> held;
        TextDelivery delivery(scripted([&held](const DeliveryBackend::PasteGate &,
                                               std::function<void(const DeliveryBackend::Outcome &)> done) {
                                  if (!held) {
                                      held = std::move(done);
                                      return;
                                  }
                                  done({true, false, {}});
                              }),
                              &targetProvider);
        delivery.setAnswerDeadlineMs(50);
        QList<DeliveryResult> answers;
        connect(&delivery, &TextDeliveryAdapter::delivered, this,
                [&answers](const DeliveryResult &result) { answers << result; });

        delivery.deliver(pasteOnly(), helloContent(), editorTarget(), {});
        delivery.deliver(pasteOnly(), helloContent(), editorTarget(), {});
        QTRY_COMPARE(answers.size(), 2);
        QVERIFY(!answers.at(0).ok);
        QCOMPARE(answers.at(0).message, QStringLiteral("Delivery did not finish in time"));
        QCOMPARE(answers.at(1).receipt, DeliveryReceipt::InputSent);

        held({true, false, {}});
        QCOMPARE(answers.size(), 2);
    }

    // A delivery going while its backend still waits, as at shutdown once the
    // event loop has ended, takes its run and that backend with it.
    void aDeliveryGoneWhileItsBackendWaitsTakesItsRunWithIt()
    {
        FakeTargetProvider targetProvider;
        bool waiting = false;
        bool backendGone = false;
        auto delivery = std::make_unique<TextDelivery>(
            [&](const QString &, const OutputSettings &, PasteKeyCombo) {
                return std::make_unique<ScriptedBackend>(
                    [&waiting](const DeliveryBackend::PasteGate &, std::function<void(const DeliveryBackend::Outcome &)>) {
                        waiting = true;
                    },
                    [&backendGone] { backendGone = true; });
            },
            &targetProvider);
        delivery->deliver(pasteOnly(), helloContent(), editorTarget(), {});
        QTRY_VERIFY(waiting);

        delivery.reset();
        QVERIFY(backendGone);
    }

    // A blind paste has no focus check to stop it, so once the deadline has
    // answered the delivery, the gate alone keeps its keys from going out.
    void aBlindPasteAnsweredAtTheDeadlinePressesNoKeys()
    {
        DeliveryBackend::PasteGate heldGate;
        TextDelivery delivery(scripted([&heldGate](const DeliveryBackend::PasteGate &clearToInject,
                                                   std::function<void(const DeliveryBackend::Outcome &)>) {
            heldGate = clearToInject;
        }));
        delivery.setAnswerDeadlineMs(20);
        std::optional<bool> clear;
        connect(&delivery, &TextDeliveryAdapter::delivered, this, [&] {
            QVERIFY(heldGate);
            heldGate([&clear](bool given) { clear = given; });
        });

        delivery.deliver(pasteOnly(), helloContent(), {}, {});
        QTRY_VERIFY(clear.has_value());
        QVERIFY(!*clear);
    }

    void aDeadlineWhileAFocusCheckWaitsPressesNoKeys_data()
    {
        QTest::addColumn<int>("waitingCheck");
        QTest::newRow("first focus check") << 1;
        QTest::newRow("check before the keys") << 2;
        QTest::newRow("last-moment gate") << 3;
    }

    // The deadline can come while a focus check waits for the compositor.
    // The delivery is answered once, as unfinished, and when the check then
    // answers, no paste is readied and no keys go out.
    void aDeadlineWhileAFocusCheckWaitsPressesNoKeys()
    {
        QFETCH(int, waitingCheck);
        FakeTargetProvider targetProvider;
        targetProvider.holdsFocusMatchCall = waitingCheck;
        int pressed = 0;
        TextDelivery delivery(scripted(gatedPress(pressed)), &targetProvider);
        delivery.setAnswerDeadlineMs(20);
        QList<DeliveryResult> answers;
        connect(&delivery, &TextDeliveryAdapter::delivered, this,
                [&answers](const DeliveryResult &result) { answers << result; });

        delivery.deliver(pasteOnly(), helloContent(), editorTarget(), {});
        QTRY_COMPARE(answers.size(), 1);
        QCOMPARE(answers.first().message, QStringLiteral("Delivery did not finish in time"));
        QCOMPARE(targetProvider.focusMatchCalls, waitingCheck);
        targetProvider.answerFocusMatch();
        QTest::qWait(20);
        QCOMPARE(answers.size(), 1);
        QCOMPARE(pressed, 0);
        // The last-moment gate comes after the paste was readied.
        QCOMPARE(targetProvider.preparePasteCalls, waitingCheck == 3 ? 1 : 0);
    }

    // The delivery can go while its run is still on the stack: from inside a
    // provider's own call (here a nested event loop in the first focus
    // check, which no real provider runs any more), or from the handler of
    // its answer, which comes from inside the run.
    // The run unwinds without touching it, and nothing is pressed or
    // answered after. A run going too early shows only under AddressSanitizer.
    void aDeliveryCanGoWhileItsRunIsOnTheStack_data()
    {
        QTest::addColumn<bool>("goesMidCheck");
        QTest::newRow("during the first focus check") << true;
        QTest::newRow("from the answer's handler") << false;
    }

    void aDeliveryCanGoWhileItsRunIsOnTheStack()
    {
        QFETCH(bool, goesMidCheck);
        class Focus final : public TargetProvider {
        public:
            void capture(QObject *, std::function<void(const Target &)> done) override { done({}); }
            bool stillFocused(const Target &) override
            {
                if (const auto go = std::exchange(duringFirstCheck, {})) {
                    QEventLoop wait;
                    QTimer::singleShot(0, &wait, go);
                    QTimer::singleShot(50, &wait, &QEventLoop::quit);
                    wait.exec();
                }
                return true;
            }
            std::function<void()> duringFirstCheck;
        } targetProvider;
        int pressed = 0;
        auto *delivery = new TextDelivery(scripted(gatedPress(pressed)), &targetProvider);
        int answers = 0;
        connect(delivery, &TextDeliveryAdapter::delivered, this, [&answers, &delivery] {
            ++answers;
            delete std::exchange(delivery, nullptr);
        });
        if (goesMidCheck) {
            targetProvider.duringFirstCheck = [&delivery] { delete std::exchange(delivery, nullptr); };
        }

        delivery->deliver(pasteOnly(), helloContent(), editorTarget(), {});
        QTRY_VERIFY(!delivery);
        QTest::qWait(100);
        QCOMPARE(answers, goesMidCheck ? 0 : 1);
        QCOMPARE(pressed, goesMidCheck ? 0 : 1);
    }

    void pasteKeysWaitForAFocusAnswerThatComesLater_data()
    {
        QTest::addColumn<bool>("stillFocused");
        QTest::newRow("focus held") << true;
        QTest::newRow("focus moved at the last moment") << false;
    }

    // Focus checks that ask the compositor answer on a later turn of the
    // event loop: the paste is readied and the keys go out only from the
    // answers, and not at all when the last one says focus moved.
    void pasteKeysWaitForAFocusAnswerThatComesLater()
    {
        QFETCH(bool, stillFocused);
        class LaterFocus final : public TargetProvider {
        public:
            void capture(QObject *, std::function<void(const Target &)> done) override { done({}); }
            void focusMatch(const Target &, QObject *context, std::function<void(FocusMatch)> done) override
            {
                const bool same = ++checks < 3 || lastCheckFocused;
                QTimer::singleShot(10, context, [done, same] { done(same ? FocusMatch::Same : FocusMatch::Different); });
            }
            bool preparePaste(const Target &) override
            {
                ++prepared;
                return true;
            }
            int checks = 0;
            int prepared = 0;
            bool lastCheckFocused = true;
        } targetProvider;
        targetProvider.lastCheckFocused = stillFocused;
        int pressed = 0;
        TextDelivery delivery(scripted(gatedPress(pressed)), &targetProvider);

        const DeliveryResult result = deliverAndWait(delivery, pasteOnly(), helloContent(), editorTarget());
        QCOMPARE(targetProvider.checks, 3);
        QCOMPARE(targetProvider.prepared, 1);
        QCOMPARE(pressed, stillFocused ? 1 : 0);
        QCOMPARE(result.receipt, stillFocused ? DeliveryReceipt::InputSent : DeliveryReceipt::Copied);
    }

    // A delivery asked for while another is under way, here from inside its
    // insertion check, waits its turn: the answers keep the order the
    // deliveries were asked in, and neither arrives inside the first call.
    void aDeliveryAskedForMidDeliveryIsAnsweredAfterIt()
    {
        class ReenteringProvider final : public TargetProvider {
        public:
            void capture(QObject *, std::function<void(const Target &)> done) override { done({}); }
            bool canInsertText(const Target &) override { return true; }
            bool insertText(const Target &, const QString &, QString *) override { return true; }
            void verifyInsertion(const Target &, const QString &, QObject *, std::function<void(bool)> done) override
            {
                if (const auto deliverNext = std::exchange(duringVerification, {})) {
                    deliverNext();
                    done(false);
                    return;
                }
                done(true);
            }
            std::function<void()> duringVerification;
        } provider;
        TextDelivery delivery(&provider);
        QList<DeliveryReceipt> receipts;
        connect(&delivery, &TextDeliveryAdapter::delivered, this,
                [&receipts](const DeliveryResult &result) { receipts << result.receipt; });
        OutputSettings settings;
        settings.steps.press = false;
        Target editor;
        editor.applicationId = QStringLiteral("editor");
        const DeliveryContent content = makeDeliveryContent(QStringLiteral("hello"), OutputFormat::PlainText);
        provider.duringVerification = [&] { delivery.deliver(settings, content, editor, {}); };

        delivery.deliver(settings, content, editor, {});
        QVERIFY(receipts.isEmpty());
        QTRY_COMPARE(receipts.size(), 2);
        QCOMPARE(receipts, (QList<DeliveryReceipt>{DeliveryReceipt::AcceptedByTarget, DeliveryReceipt::VerifiedInTarget}));
    }

    void outputAutomaticFallbackOrder()
    {
        QApplication::clipboard()->setText(QStringLiteral("previous clipboard"));

        QStringList attempts;

        FakeTargetProvider targetProvider;
        targetProvider.directInsertionAvailable = true;
        targetProvider.inserted = false;
        TextDelivery delivery(recorded(attempts, false), &targetProvider);

        OutputSettings settings;
        settings.ydotoolEnabled = true;
        settings.steps.keep = false;
        Target target;
        target.applicationId = QStringLiteral("org.kde.kate");
        target.category = AppCategory::CodeEditor;
        const DeliveryResult result = deliverAndWait(
            delivery, settings,
            makeDeliveryContent(QStringLiteral("hello"), OutputFormat::PlainText),
            target);
        // The keys failed before the backend asked to send them, so the
        // borrowed clipboard goes back.
        QVERIFY(!result.ok);
        QCOMPARE(result.receipt, DeliveryReceipt::None);
        QCOMPARE(targetProvider.insertCalls, 1);
        QCOMPARE(attempts, QStringList{virtualKeyboardMethod()});
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("previous clipboard"));
    }

    void aConfirmedInsertionPressesNoKeys()
    {
        QStringList attempts;
        FakeTargetProvider targetProvider;
        targetProvider.directInsertionAvailable = true;
        targetProvider.inserted = true;
        targetProvider.verified = true;
        TextDelivery delivery(recorded(attempts), &targetProvider);
        OutputSettings settings;
        settings.ydotoolEnabled = true;

        const DeliveryResult result = deliverAndWait(delivery, settings, helloContent(), editorTarget());

        QCOMPARE(result.receipt, DeliveryReceipt::VerifiedInTarget);
        QCOMPARE(targetProvider.insertCalls, 1);
        QCOMPARE(targetProvider.insertedText, QStringLiteral("hello"));
        QVERIFY(attempts.isEmpty());
    }

    // With no Target known, the steps alone paste into whatever is in front;
    // an app's or app type's own choice needs its app known.
    void anUnknownTargetIsPastedIntoOnlyByTheStepsAlone()
    {
        QStringList attempts;
        FakeTargetProvider targetProvider;
        targetProvider.focused = false;
        TextDelivery delivery(recorded(attempts), &targetProvider);
        OutputSettings settings;
        settings.ydotoolEnabled = true;

        const DeliveryResult blind = deliverAndWait(delivery, settings, helloContent(), {});
        QCOMPARE(attempts, QStringList{virtualKeyboardMethod()});
        QCOMPARE(blind.receipt, DeliveryReceipt::InputSent);
        QCOMPARE(blind.message, QStringLiteral("Could not confirm the paste. Your dictation is on the clipboard."));

        const DeliveryResult chosen =
            deliverAndWait(delivery, settings, helloContent(), {}, {std::nullopt, PasteKeyCombo::Standard});
        QCOMPARE(chosen.receipt, DeliveryReceipt::Copied);
        QCOMPARE(attempts.size(), 1);
    }

    // With Keep off, a step that can't run leaves nothing behind: no copy,
    // and an answer that says nothing was delivered.
    void withKeepOffAStepThatCantRunDeliversNothing()
    {
        QApplication::clipboard()->setText(QStringLiteral("previous clipboard"));
        FakeTargetProvider targetProvider;
        targetProvider.directInsertionAvailable = false;
        TextDelivery delivery([](const QString &, const OutputSettings &, PasteKeyCombo) {
            return std::unique_ptr<DeliveryBackend>();
        }, &targetProvider);
        OutputSettings settings;
        settings.steps = {.insert = true, .press = true, .keep = false};
        Target target;
        target.applicationId = QStringLiteral("org.kde.kate");

        const DeliveryResult result = deliverAndWait(
            delivery, settings, makeDeliveryContent(QStringLiteral("hello"), OutputFormat::PlainText), target);

        QVERIFY(!result.ok);
        QCOMPARE(result.receipt, DeliveryReceipt::None);
        QVERIFY2(result.message.startsWith(QStringLiteral("Not delivered")), qPrintable(result.message));
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("previous clipboard"));
    }

    // An App's own keys leave it the Pasting page's steps, here Keep alone;
    // steps of its own are its steps, even one the page has off.
    void anAppsOwnStepsReplaceThePagesAndItsKeysAloneDont()
    {
        QStringList attempts;
        FakeTargetProvider targetProvider;
        targetProvider.directInsertionAvailable = true;
        targetProvider.inserted = true;
        TextDelivery delivery(recorded(attempts), &targetProvider);
        OutputSettings settings;
        settings.ydotoolEnabled = true;
        settings.steps = {.insert = false, .press = false, .keep = true};
        Target kate;
        kate.applicationId = QStringLiteral("org.kde.kate");
        Target konsole;
        konsole.applicationId = QStringLiteral("org.kde.konsole");
        const DeliveryResult copied = deliverAndWait(
            delivery, settings, makeDeliveryContent(QStringLiteral("hello"), OutputFormat::PlainText), konsole,
            {std::nullopt, PasteKeyCombo::WithShift});
        QCOMPARE(copied.receipt, DeliveryReceipt::Copied);
        QCOMPARE(targetProvider.insertCalls, 0);
        const DeliveryResult inserted = deliverAndWait(
            delivery, settings, makeDeliveryContent(QStringLiteral("hello"), OutputFormat::PlainText), kate,
            {DeliverySteps{.insert = true, .press = false, .keep = true}, std::nullopt});
        QCOMPARE(inserted.receipt, DeliveryReceipt::AcceptedByTarget);
        QCOMPARE(targetProvider.insertCalls, 1);
        QVERIFY(attempts.isEmpty());
    }

    // What each step needs on this OS, and where the clipboard needs
    // helpers, what it needs of them: Keep off borrows the clipboard, so
    // Press saves it and Keep has only the saved one to put back.
    void eachStepNeedsWhatThisComputerDeliversWith()
    {
        using namespace speecher::DeliveryNeed;
        const DeliverySteps all;
        const DeliverySteps keepOff{.insert = true, .press = true, .keep = false};
        for (const bool wayland : {false, true}) {
            QStringList clipboardPress;
            QStringList clipboardPressKeepOff;
            if (wayland) {
                clipboardPress = {Clipboard};
                clipboardPressKeepOff = {Clipboard, ClipboardSave};
            }
#if defined(Q_OS_MACOS)
            const QStringList insert{Accessibility};
            const QStringList press{Accessibility};
#elif defined(Q_OS_WIN)
            const QStringList insert;
            const QStringList press;
#else
            const QStringList insert{Accessibility};
            const QStringList press{VirtualKeyboard};
#endif
            QCOMPARE(deliveryNeeds(DeliveryStep::Insert, all, wayland), insert);
            QCOMPARE(deliveryNeeds(DeliveryStep::Press, all, wayland), press + clipboardPress);
            QCOMPARE(deliveryNeeds(DeliveryStep::Press, keepOff, wayland), press + clipboardPressKeepOff);
            QCOMPARE(deliveryNeeds(DeliveryStep::Keep, all, wayland), wayland ? QStringList{Clipboard} : QStringList());
            QCOMPARE(deliveryNeeds(DeliveryStep::Keep, keepOff, wayland),
                     wayland ? QStringList{ClipboardSave} : QStringList());
        }
        // Outside a Wayland session Qt's clipboard does it all.
        if (!clipboardNeedsHelpers()) {
            QCOMPARE(deliveryNeeds(DeliveryStep::Keep, all), QStringList());
            QVERIFY(clipboardCopiesFormatted());
        }
    }

    void aVerifiedPasteWithKeepOnLeavesTheWordsCopied()
    {
        QStringList attempts;
        FakeTargetProvider targetProvider;
        targetProvider.verified = true;
        TextDelivery delivery(recorded(attempts), &targetProvider);

        const DeliveryResult result = deliverAndWait(delivery, pasteOnly(), helloContent(), editorTarget());

        QCOMPARE(result.receipt, DeliveryReceipt::VerifiedInTarget);
        QCOMPARE(result.message, QStringLiteral("Copied • Sent to the app"));
        QCOMPARE(attempts, QStringList{virtualKeyboardMethod()});
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("hello"));
    }

#ifdef SPEECHER_WITH_WAYLAND
    void compositorFocusPrefersTheCompositorWindowId()
    {
        using FocusMatch = TargetProvider::FocusMatch;
        Target saved;
        saved.applicationId = QStringLiteral("com.mitchellh.ghostty");
        saved.processId = 4242;
        saved.windowTitle = QStringLiteral("nvim — speecher");
        saved.processName = QStringLiteral("ghostty");
        saved.compositorWindowId = QStringLiteral("{9c6f-1}");

        // The terminal retitled itself while we were transcribing; KWin's
        // window handle did not move, so the paste must still go through.
        Target retitled = saved;
        retitled.windowTitle = QStringLiteral("zsh — ~/code");
        QCOMPARE(AtSpiTargetProvider::compositorWindowMatch(retitled, saved), FocusMatch::Same);

        // A second window of the same terminal: same process, same class, and
        // only the handle tells it apart.
        Target secondWindow = saved;
        secondWindow.compositorWindowId = QStringLiteral("{9c6f-2}");
        QCOMPARE(AtSpiTargetProvider::compositorWindowMatch(secondWindow, saved),
                 FocusMatch::Different);

    }

    void compositorFocusWithoutAWindowIdReportsATitleChange()
    {
        using FocusMatch = TargetProvider::FocusMatch;
        Target saved;
        saved.applicationId = QStringLiteral("com.mitchellh.ghostty");
        saved.processId = 4242;
        saved.windowTitle = QStringLiteral("nvim — speecher");
        saved.processName = QStringLiteral("ghostty");

        QCOMPARE(AtSpiTargetProvider::compositorWindowMatch(saved, saved), FocusMatch::Same);

        // A compositor with no per-window handle cannot say whether this is the
        // retitled window or its sibling, so it says neither.
        Target retitled = saved;
        retitled.windowTitle = QStringLiteral("zsh — ~/code");
        QCOMPARE(AtSpiTargetProvider::compositorWindowMatch(retitled, saved),
                 FocusMatch::TitleChanged);

        Target otherWindow = saved;
        otherWindow.applicationId = QStringLiteral("org.kde.konsole");
        QCOMPARE(AtSpiTargetProvider::compositorWindowMatch(otherWindow, saved),
                 FocusMatch::Different);

        Target otherProcess = saved;
        otherProcess.processId = 99;
        QCOMPARE(AtSpiTargetProvider::compositorWindowMatch(otherProcess, saved),
                 FocusMatch::Different);
    }
#endif

    void compositorActiveTargetChangedKeepsTranscript_data()
    {
        QTest::addColumn<bool>("focused");
        QTest::newRow("changed before delivery") << false;
        QTest::newRow("changed while copying") << true;
    }

    void compositorActiveTargetChangedKeepsTranscript()
    {
        QFETCH(bool, focused);
        QStringList attempts;
        FakeTargetProvider targetProvider;
        targetProvider.focused = focused;
        targetProvider.focusedAtPasteTime = false;
        TextDelivery delivery(recorded(attempts), &targetProvider);

        OutputSettings settings;
        settings.ydotoolEnabled = true;
        Target target;
        target.applicationId = QStringLiteral("com.mitchellh.ghostty");
        target.category = AppCategory::Terminal;
        target.terminalHost = true;
        target.compositorActive = true;

        const DeliveryResult result = deliverAndWait(
            delivery, settings,
            makeDeliveryContent(QStringLiteral("hello"), OutputFormat::PlainText),
            target, {std::nullopt, PasteKeyCombo::WithShift});

        QVERIFY(attempts.isEmpty());
        QCOMPARE(result.receipt, DeliveryReceipt::Copied);
        QVERIFY(result.message.contains(QStringLiteral("active window")));
    }

    void outputUsesSavedAccessibleTargetAfterFocusChanges()
    {
        QStringList attempts;
        FakeTargetProvider targetProvider;
        targetProvider.focused = false;
        targetProvider.directInsertionAvailable = true;
        targetProvider.inserted = true;
        targetProvider.verified = true;
        TextDelivery delivery(recorded(attempts), &targetProvider);

        OutputSettings settings;
        Target target;
        target.applicationId = QStringLiteral("org.kde.kate");
        target.category = AppCategory::CodeEditor;
        const DeliveryResult result = deliverAndWait(
            delivery, settings,
            makeDeliveryContent(QStringLiteral("insert me"), OutputFormat::PlainText),
            target, {DeliverySteps{.insert = true, .press = false, .keep = true}, std::nullopt});

        QCOMPARE(result.receipt, DeliveryReceipt::VerifiedInTarget);
        QCOMPARE(result.message, QStringLiteral("Pasted"));
        QCOMPARE(targetProvider.insertCalls, 1);
        QCOMPARE(targetProvider.insertedText, QStringLiteral("insert me"));
        QVERIFY(attempts.isEmpty());
    }

    void outputKeepsCopiedTextWhenAccessibleTargetRejectsInsertion()
    {
        QStringList attempts;
        FakeTargetProvider targetProvider;
        targetProvider.focused = false;
        targetProvider.directInsertionAvailable = true;
        targetProvider.inserted = false;
        TextDelivery delivery(recorded(attempts), &targetProvider);

        OutputSettings settings;
        Target target;
        target.applicationId = QStringLiteral("org.kde.kate");
        const DeliveryResult result = deliverAndWait(
            delivery, settings,
            makeDeliveryContent(QStringLiteral("keep copied"), OutputFormat::PlainText),
            target, {DeliverySteps{.insert = true, .press = false, .keep = true}, std::nullopt});

        QCOMPARE(result.receipt, DeliveryReceipt::Copied);
        QCOMPARE(targetProvider.insertCalls, 1);
        QVERIFY(attempts.isEmpty());
    }

    // Keys after an accepted insertion could put the words in twice, so one
    // that can't be confirmed leaves them on the clipboard instead.
    void anUnconfirmedInsertionPressesNoKeysAndKeepsTheWords()
    {
        QApplication::clipboard()->setText(QStringLiteral("previous clipboard"));
        QStringList attempts;
        FakeTargetProvider targetProvider;
        targetProvider.directInsertionAvailable = true;
        targetProvider.inserted = true;
        TextDelivery delivery(recorded(attempts), &targetProvider);
        OutputSettings settings;
        settings.ydotoolEnabled = true;

        const DeliveryResult result = deliverAndWait(delivery, settings, helloContent(), editorTarget());

        QCOMPARE(result.receipt, DeliveryReceipt::AcceptedByTarget);
        QVERIFY(result.message.contains(QStringLiteral("Your dictation is on the clipboard")));
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("hello"));
        QVERIFY(attempts.isEmpty());
    }
};

SPEECHER_TEST_SUITE(delivery, DeliveryTests)

#include "test_delivery.moc"
