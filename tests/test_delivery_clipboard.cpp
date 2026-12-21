#include "common/test_prelude.h"
#include "common/delivery_doubles.h"
#include "common/delivery_waits.h"
#include "common/test_doubles.h"
#ifdef SPEECHER_WITH_WAYLAND
#include "output/WaylandClipboardOwner.h"
#include "output/WaylandClipboardProcess.h"
#endif

#include <QScopeGuard>
#include <QTimer>

#include <optional>

#ifdef Q_OS_UNIX
#include <unistd.h>
#endif

using namespace speecher::test;

class DeliveryClipboardTests : public QObject {
    Q_OBJECT

private slots:
#ifdef SPEECHER_WITH_WAYLAND
    void waylandClipboardFailures_data()
    {
        QTest::addColumn<QString>("scenario");
        for (const char *scenario : {"new copy", "snapshot failure", "copy failure", "both fail", "slow snapshot", "clipboard gone",
                                     "several formats"}) {
            QTest::newRow(scenario) << QString::fromLatin1(scenario);
        }
    }

    void waylandClipboardFailures()
    {
        QFETCH(QString, scenario);
        if (QCoreApplication::instance()) {
            // Speecher's clipboard helper is found beside the program, so a
            // run without it is a hard link to this one in a folder of its
            // own, on the same file system.
            std::optional<QTemporaryDir> helperless;
            QString program = QCoreApplication::applicationFilePath();
            if (scenario == "several formats") {
                helperless.emplace(QCoreApplication::applicationDirPath() + QStringLiteral("/t4-helperless-XXXXXX"));
                QVERIFY(helperless->isValid());
                const QString linked = helperless->filePath(QStringLiteral("speecher_tests"));
                QVERIFY(::link(QFile::encodeName(program).constData(), QFile::encodeName(linked).constData()) == 0);
                program = linked;
            }
            QProcess child;
            child.setProcessChannelMode(QProcess::MergedChannels);
            child.start(program,
                        {QStringLiteral("--t4-wayland"), QStringLiteral("delivery_clipboard"),
                         QStringLiteral("waylandClipboardFailures:") + scenario});
            QVERIFY(child.waitForFinished(10000));
            QVERIFY2(child.exitStatus() == QProcess::NormalExit && child.exitCode() == 0,
                     child.readAll().constData());
            return;
        }
        // A delivery answers through the event loop, and a QCoreApplication
        // runs one without bringing Qt's own clipboard.
        int argc = 1;
        char name[] = "speecher_tests";
        char *argv[] = {name, nullptr};
        QCoreApplication app(argc, argv);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QList<QByteArray> names{"PATH", "XDG_SESSION_TYPE", "WAYLAND_DISPLAY", "T4_CLIPBOARD", "T4_SCENARIO"};
        QList<QByteArray> values;
        for (const auto &name : names) values.append(qgetenv(name));
        const auto restoreEnvironment = qScopeGuard([&] {
            for (qsizetype i = 0; i < names.size(); ++i) {
                if (values[i].isNull()) qunsetenv(names[i]);
                else qputenv(names[i], values[i]);
            }
        });
        qputenv("PATH", QFile::encodeName(dir.path()));
        qputenv("XDG_SESSION_TYPE", "wayland");
        qputenv("WAYLAND_DISPLAY", "/nonexistent/speecher-t4-wayland");
        qputenv("T4_CLIPBOARD", QFile::encodeName(dir.filePath("clipboard")));
        qputenv("T4_SCENARIO", scenario.toUtf8());
        const auto script = [&](const QString &name, const QByteArray &body) {
            QFile file(dir.filePath(name));
            if (!file.open(QIODevice::WriteOnly)) return false;
            file.write("#!/bin/sh\n" + body);
            file.close();
            return file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
        };
        QVERIFY(script("wl-copy", R"(
case "$T4_SCENARIO" in "copy failure"|"both fail"|"slow snapshot"|"clipboard gone") exit 1;; esac
/bin/cat > "$T4_CLIPBOARD"
)"));
        QVERIFY(script("wl-paste", R"(
if [ "$T4_SCENARIO" = "slow snapshot" ]; then /bin/sleep 0.3; fi
if [ "$T4_SCENARIO" = "snapshot failure" ]; then
    echo 'snapshot read failed' >&2
    exit 1
fi
if [ "$1" = "--list-types" ]; then
    echo text/plain
    if [ "$T4_SCENARIO" = "several formats" ]; then echo text/html; fi
else
    /bin/cat "$T4_CLIPBOARD"
fi
)"));
        const auto writeClipboard = [&](const QByteArray &text) {
            QFile file(dir.filePath("clipboard"));
            if (!file.open(QIODevice::WriteOnly)) return false;
            return file.write(text) == text.size();
        };
        QVERIFY(writeClipboard("previous"));
        if (scenario == "new copy") {
            ClipboardDelivery clipboard;
            const ClipboardCaptured previous = captureAndWait(clipboard);
            QVERIFY(previous.ok);
            QVERIFY(copyAndWait(clipboard, makeDeliveryContent("dictation", OutputFormat::PlainText)).ok);
            QVERIFY(writeClipboard("someone else's copy"));
            QVERIFY(restoreAndWait(clipboard, previous.snapshot, true).ok);
        } else if (scenario == "clipboard gone") {
            // The helpers answer once the clipboard object is gone and its
            // context is not: nothing answers, and nothing reaches the
            // freed object.
            QObject context;
            bool answered = false;
            auto *wayland = new WlClipboardDelivery;
            wayland->copy(makeDeliveryContent("dictation", OutputFormat::PlainText), &context,
                          [&answered](const ClipboardCopied &) { answered = true; });
            delete wayland;
            QTest::qWait(300);
            QVERIFY(!answered);
        } else {
            // The snapshot scenarios press the keys, which borrow the
            // clipboard; the copy scenarios insert, with Keep copying first.
            const bool presses = scenario == "snapshot failure" || scenario == "slow snapshot" || scenario == "several formats";
            if (scenario == "several formats" && !WaylandClipboardProcess::helperExecutable().isEmpty()) {
                QSKIP("Speecher's clipboard helper is installed on this computer");
            }
            FakeTargetProvider provider;
            provider.directInsertionAvailable = !presses;
            provider.inserted = scenario != "both fail";
            provider.verified = true;
            QStringList attempts;
            TextDelivery delivery(recorded(attempts), &provider);
            OutputSettings settings;
            settings.ydotoolEnabled = true;
            settings.steps = presses ? DeliverySteps{.insert = false, .press = true, .keep = false} : DeliverySteps{};
            Target target;
            target.applicationId = "test.editor";
            // The helpers run in the background: the event loop keeps turning
            // while wl-paste takes its time.
            int turns = 0;
            QTimer ticker;
            connect(&ticker, &QTimer::timeout, &ticker, [&turns] { ++turns; });
            ticker.start(10);
            const auto result = deliverAndWait(delivery, settings, makeDeliveryContent("dictation", OutputFormat::PlainText), target);
            ticker.stop();
            if (scenario == "slow snapshot") {
                QVERIFY2(turns >= 5, qPrintable(QString::number(turns)));
            }
            QCOMPARE(provider.insertCalls, presses ? 0 : 1);
            // A failed copy stops the keys, which would paste something else,
            // and so does a clipboard Speecher could not save to put back.
            QCOMPARE(result.ok, !presses && scenario != "both fail");
            if (scenario == "snapshot failure") {
                QVERIFY2(result.message.startsWith("Not delivered: your clipboard could not be saved first"),
                         qPrintable(result.message));
                QVERIFY(attempts.isEmpty());
            }
            // wl-copy could put back only one of the two formats, so the
            // words never go on the clipboard and no keys follow.
            if (scenario == "several formats") {
                QVERIFY2(result.message.contains("putting them back needs Speecher's clipboard helper"),
                         qPrintable(result.message));
                QVERIFY(attempts.isEmpty());
            }
        }
        QFile clipboard(dir.filePath("clipboard"));
        QVERIFY(clipboard.open(QIODevice::ReadOnly));
        QCOMPARE(clipboard.readAll(), scenario == "new copy" ? QByteArray("someone else's copy") : QByteArray("previous"));
    }
#endif

    void aDeadlineWhileTheInsertionCheckWaitsLeavesTheClipboard_data()
    {
        QTest::addColumn<bool>("insertsDirectly");
        QTest::newRow("direct insertion") << true;
        QTest::newRow("paste keys") << false;
    }

    // The deadline can come while the insertion check waits for the app to
    // show the words. When the check then confirms a paste, the words stay on
    // the clipboard: the previous clipboard comes back only for a delivery
    // still waiting for its answer, and nothing is answered twice.
    void aDeadlineWhileTheInsertionCheckWaitsLeavesTheClipboard()
    {
        QFETCH(bool, insertsDirectly);
        FakeTargetProvider targetProvider;
        targetProvider.directInsertionAvailable = insertsDirectly;
        targetProvider.inserted = true;
        targetProvider.verified = true;
        targetProvider.holdsVerification = true;
        QStringList attempts;
        TextDelivery delivery(recorded(attempts), &targetProvider);
        delivery.setAnswerDeadlineMs(20);
        QApplication::clipboard()->setText(QStringLiteral("previous clipboard"));
        OutputSettings settings = pasteOnly();
        settings.steps = {.insert = insertsDirectly, .press = !insertsDirectly, .keep = false};
        QStringList answers;
        connect(&delivery, &TextDeliveryAdapter::delivered, this,
                [&answers](const DeliveryResult &result) { answers << result.message; });

        delivery.deliver(settings, makeDeliveryContent(QStringLiteral("dictation"), OutputFormat::PlainText),
                         editorTarget(), {});
        QTRY_COMPARE(answers.size(), 1);
        QCOMPARE(answers.first(), QStringLiteral("Delivery did not finish in time"));
        targetProvider.answerVerification();
        QTest::qWait(20);
        QCOMPARE(answers.size(), 1);
        // Inserting never borrows the clipboard.
        QCOMPARE(QApplication::clipboard()->text(),
                 insertsDirectly ? QStringLiteral("previous clipboard") : QStringLiteral("dictation"));
    }

#ifdef SPEECHER_WITH_WAYLAND
    // Publishing replaces the helper serving the selection without waiting
    // for it: the new one's answer comes while the old one still runs, and
    // the old one is stopped soon after.
    void aReplacedClipboardHelperIsNotWaitedFor()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString pids = dir.filePath(QStringLiteral("pids"));
        const QString helper = dir.filePath(QStringLiteral("helper"));
        QFile script(helper);
        QVERIFY(script.open(QIODevice::WriteOnly));
        // Serves until it is stopped, as a helper the compositor never tells
        // to let go would.
        script.write("#!/bin/sh\n/bin/cat > /dev/null\necho $$ >> '" + QFile::encodeName(pids)
                     + "'\necho READY\nexec /bin/sleep 30\n");
        script.close();
        QVERIFY(script.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
        const auto running = [](qint64 pid) { return QFileInfo::exists(QStringLiteral("/proc/%1").arg(pid)); };
        const auto helperPids = [&pids] {
            QFile file(pids);
            QList<qint64> found;
            if (file.open(QIODevice::ReadOnly)) {
                for (const QByteArray &line : file.readAll().split('\n')) {
                    if (!line.isEmpty()) found << line.toLongLong();
                }
            }
            return found;
        };
        // Ends with the test, so no late answer reaches published.
        QObject context;
        int published = 0;
        const auto publish = [&](const QList<ClipboardMimePart> &parts) {
            WaylandClipboardOwner::start(helper, parts, &context, [&published](bool ok, const QString &) {
                published += ok ? 1 : 0;
            });
        };

        publish({{QStringLiteral("text/plain"), QByteArrayLiteral("first")}});
        QTRY_COMPARE(published, 1);
        publish({{QStringLiteral("text/plain"), QByteArrayLiteral("second")}});
        QTRY_COMPARE(published, 2);
        const QList<qint64> helpers = helperPids();
        QCOMPARE(helpers.size(), 2);
        QVERIFY(running(helpers.at(0)));
        QTRY_VERIFY_WITH_TIMEOUT(!running(helpers.at(0)), 5000);

        // Clearing lets the second go too, so no helper outlives the test.
        publish({});
        QTRY_COMPARE(published, 3);
        QTRY_VERIFY_WITH_TIMEOUT(!running(helpers.at(1)), 5000);
    }
#endif

    // With Keep off, a paste that fails gives the borrowed clipboard back
    // when the backend never got as far as the keys; once they may have
    // gone out, the words stay where the paste can find them.
    void aFailedPasteGivesTheClipboardBackOnlyWhenNoKeysWentOut_data()
    {
        QTest::addColumn<bool>("askGate");
        QTest::addColumn<bool>("noInputSent");
        QTest::addColumn<bool>("keysMayHaveGone");
        QTest::newRow("before the gate") << false << false << false;
        QTest::newRow("after the gate, none sent") << true << true << false;
        QTest::newRow("after the gate, some may have gone") << true << false << true;
    }

    void aFailedPasteGivesTheClipboardBackOnlyWhenNoKeysWentOut()
    {
        QFETCH(bool, askGate);
        QFETCH(bool, noInputSent);
        QFETCH(bool, keysMayHaveGone);
        QApplication::clipboard()->setText(QStringLiteral("previous clipboard"));
        FakeTargetProvider targetProvider;
        TextDelivery delivery(scripted([askGate, noInputSent](const DeliveryBackend::PasteGate &clearToInject,
                                                              std::function<void(const DeliveryBackend::Outcome &)> done) {
                                  if (!askGate) {
                                      done({false, false, QStringLiteral("Release the held keys before pasting")});
                                      return;
                                  }
                                  clearToInject([noInputSent, done](bool) {
                                      done({false, noInputSent,
                                            noInputSent ? QStringLiteral("Could not create the paste keystroke")
                                                        : QStringLiteral("SendInput failed")});
                                  });
                              }),
                              &targetProvider);
        OutputSettings settings = pasteOnly();
        settings.steps = {.insert = false, .press = true, .keep = false};
        Target target;
        target.applicationId = QStringLiteral("org.kde.kate");

        const DeliveryResult result = deliverAndWait(delivery, settings, helloContent(), target);

        QCOMPARE(result.ok, keysMayHaveGone);
        QCOMPARE(QApplication::clipboard()->text(),
                 keysMayHaveGone ? QStringLiteral("hello") : QStringLiteral("previous clipboard"));
        if (!keysMayHaveGone) {
            QCOMPARE(result.message, askGate ? QStringLiteral("Not delivered: could not create the paste keystroke")
                                             : QStringLiteral("Not delivered: release the held keys before pasting"));
        }
    }

    // The owner's "only press Ctrl+V": no insertion is tried, the words are
    // copied just for the paste, and the previous clipboard comes back once
    // the paste is confirmed.
    void pressOnlyBorrowsTheClipboardForThePaste()
    {
        QApplication::clipboard()->setText(QStringLiteral("previous clipboard"));
        QStringList attempts;
        FakeTargetProvider targetProvider;
        targetProvider.directInsertionAvailable = true;
        targetProvider.verified = true;
        TextDelivery delivery(recorded(attempts), &targetProvider);
        OutputSettings settings;
        settings.ydotoolEnabled = true;
        settings.steps = {.insert = false, .press = true, .keep = false};
        Target target;
        target.applicationId = QStringLiteral("org.kde.kate");

        const DeliveryResult result = deliverAndWait(
            delivery, settings, makeDeliveryContent(QStringLiteral("hello"), OutputFormat::PlainText), target);

        QCOMPARE(targetProvider.insertCalls, 0);
        QCOMPARE(attempts, QStringList{virtualKeyboardMethod()});
        QCOMPARE(result.receipt, DeliveryReceipt::VerifiedInTarget);
        QCOMPARE(result.message, QStringLiteral("Sent to the app"));
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("previous clipboard"));
    }

    void clipboardRestorePreservesNewCopyDuringDelivery()
    {
        ClipboardDelivery clipboard;
        QApplication::clipboard()->setText(QStringLiteral("previous clipboard"));
        const ClipboardCaptured previous = captureAndWait(clipboard);
        QVERIFY(previous.ok);
        QVERIFY(copyAndWait(clipboard, makeDeliveryContent(QStringLiteral("dictated text"), OutputFormat::PlainText)).ok);
        QApplication::clipboard()->setText(QStringLiteral("new user copy"));
        QVERIFY(restoreAndWait(clipboard, previous.snapshot, true).ok);
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("new user copy"));
    }

    void anUnconfirmedPasteGivesTheClipboardBackAfterAWhile_data()
    {
        QTest::addColumn<bool>("copyMeanwhile");
        QTest::newRow("nothing copied meanwhile") << false;
        QTest::newRow("a newer copy meanwhile") << true;
    }

    // With Keep off, a paste the target can't confirm still borrows the
    // clipboard only for the paste: the words are there for the keys, and
    // the previous clipboard, every format of it, comes back once the target
    // has had time to read them. A copy the person made meanwhile stays.
    void anUnconfirmedPasteGivesTheClipboardBackAfterAWhile()
    {
        QFETCH(bool, copyMeanwhile);
        auto *previous = new QMimeData;
        previous->setText(QStringLiteral("previous clipboard"));
        previous->setHtml(QStringLiteral("<b>previous clipboard</b>"));
        previous->setData(QStringLiteral("application/x-speecher-test"), QByteArrayLiteral("custom-data"));
        QApplication::clipboard()->setMimeData(previous);

        QStringList attempts;
        FakeTargetProvider targetProvider;
        targetProvider.verified = false;
        TextDelivery delivery(recorded(attempts), &targetProvider);

        OutputSettings settings;
        settings.ydotoolEnabled = true;
        settings.steps = {.insert = false, .press = true, .keep = false};
        Target target;
        target.applicationId = QStringLiteral("org.kde.kate");
        target.category = AppCategory::CodeEditor;

        QStringList seen;
        connect(QApplication::clipboard(), &QClipboard::dataChanged, this, [&seen, copyMeanwhile] {
            seen.append(QApplication::clipboard()->text());
            if (copyMeanwhile && seen.last() == QStringLiteral("new text")) {
                QTimer::singleShot(100, [] { QApplication::clipboard()->setText(QStringLiteral("new user copy")); });
            }
        });
        const DeliveryResult result = deliverAndWait(
            delivery, settings,
            makeDeliveryContent(QStringLiteral("new text"), OutputFormat::Html),
            target);
        disconnect(QApplication::clipboard(), nullptr, this, nullptr);

        QCOMPARE(attempts, QStringList{virtualKeyboardMethod()});
        QCOMPARE(result.receipt, DeliveryReceipt::InputSent);
        QVERIFY(seen.contains(QStringLiteral("new text")));
        if (copyMeanwhile) {
            QCOMPARE(result.message, QStringLiteral("Could not confirm the paste. Previous clipboard kept as-is."));
            QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("new user copy"));
            return;
        }
        QCOMPARE(result.message, QStringLiteral("Could not confirm the paste."));
        const QMimeData *restored = QApplication::clipboard()->mimeData();
        QCOMPARE(restored->text(), QStringLiteral("previous clipboard"));
        QCOMPARE(restored->html(), QStringLiteral("<b>previous clipboard</b>"));
        QCOMPARE(restored->data(QStringLiteral("application/x-speecher-test")), QByteArrayLiteral("custom-data"));
    }

    // Two pastes that overlap, a dictation's and Paste Again's say, each
    // borrow the clipboard in turn: the second saves only once the first has
    // put the clipboard back, so what the person had copied is what stays.
    void overlappingPastesGiveBackTheOriginalClipboard()
    {
        QApplication::clipboard()->setText(QStringLiteral("original user clipboard"));
        QStringList attempts;
        const auto backend = recorded(attempts);
        FakeTargetProvider targetProvider;
        targetProvider.verified = false;
        TextDelivery first(backend, &targetProvider);
        TextDelivery second(backend, &targetProvider);
        OutputSettings settings;
        settings.ydotoolEnabled = true;
        settings.steps = {.insert = false, .press = true, .keep = false};
        Target target;
        target.applicationId = QStringLiteral("org.kde.kate");

        QSignalSpy firstDone(&first, &TextDelivery::delivered);
        QSignalSpy secondDone(&second, &TextDelivery::delivered);
        first.deliver(settings, makeDeliveryContent(QStringLiteral("dictation A"), OutputFormat::PlainText), target, {});
        QTimer::singleShot(100, &second, [&] {
            second.deliver(settings, makeDeliveryContent(QStringLiteral("paste again B"), OutputFormat::PlainText), target, {});
        });
        QTRY_COMPARE_WITH_TIMEOUT(secondDone.count(), 1, 5000);
        QCOMPARE(firstDone.count(), 1);
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("original user clipboard"));
    }

    // A paste waiting for the clipboard that goes before its turn comes
    // passes the turn on, so the pastes after it still run.
    void aWaitingPasteThatGoesPassesTheClipboardOn()
    {
        QApplication::clipboard()->setText(QStringLiteral("original"));
        QStringList attempts;
        const auto backend = recorded(attempts);
        FakeTargetProvider targetProvider;
        OutputSettings settings;
        settings.ydotoolEnabled = true;
        settings.steps = {.insert = false, .press = true, .keep = false};
        Target target;
        target.applicationId = QStringLiteral("org.kde.kate");

        auto first = std::make_unique<TextDelivery>(backend, &targetProvider);
        auto second = std::make_unique<TextDelivery>(backend, &targetProvider);
        first->deliver(settings, makeDeliveryContent(QStringLiteral("A"), OutputFormat::PlainText), target, {});
        second->deliver(settings, makeDeliveryContent(QStringLiteral("B"), OutputFormat::PlainText), target, {});
        QCoreApplication::processEvents();
        // The first goes, handing the turn to the second, which goes too
        // before it takes it.
        first.reset();
        second.reset();

        TextDelivery third(backend, &targetProvider);
        third.setAnswerDeadlineMs(2000);
        const DeliveryResult result = deliverAndWait(
            third, settings, makeDeliveryContent(QStringLiteral("C"), OutputFormat::PlainText), target);
        QVERIFY2(result.ok, qPrintable(result.message));
    }

    void clipboardSnapshotCapturesAndRestoresEveryMimeType()
    {
        auto *original = new QMimeData;
        original->setText(QStringLiteral("old clipboard"));
        original->setHtml(QStringLiteral("<i>old clipboard</i>"));
        original->setData(QStringLiteral("image/png"), QByteArrayLiteral("png-bytes"));
        QApplication::clipboard()->setMimeData(original);

        ClipboardDelivery clipboard;
        const ClipboardCaptured captured = captureAndWait(clipboard);
        QVERIFY2(captured.ok, qPrintable(captured.error));
        QVERIFY(captured.snapshot.hasData);
        QVERIFY(captured.snapshot.parts.size() >= 3);

        QApplication::clipboard()->setText(QStringLiteral("replacement"));
        const ClipboardRestored restoredAnswer = restoreAndWait(clipboard, captured.snapshot);
        QVERIFY2(restoredAnswer.ok, qPrintable(restoredAnswer.error));
        const QMimeData *restored = QApplication::clipboard()->mimeData();
        QCOMPARE(restored->text(), QStringLiteral("old clipboard"));
        QCOMPARE(restored->html(), QStringLiteral("<i>old clipboard</i>"));
        QCOMPARE(restored->data(QStringLiteral("image/png")), QByteArrayLiteral("png-bytes"));
    }

    void clipboardSnapshotRestoresEmptyClipboard()
    {
        QApplication::clipboard()->setMimeData(new QMimeData);
        QCoreApplication::processEvents();

        ClipboardDelivery clipboard;
        const ClipboardCaptured captured = captureAndWait(clipboard);
        QVERIFY2(captured.ok, qPrintable(captured.error));
        QVERIFY(!captured.snapshot.hasData);

        QApplication::clipboard()->setText(QStringLiteral("replacement"));
        const ClipboardRestored restored = restoreAndWait(clipboard, captured.snapshot);
        QVERIFY2(restored.ok, qPrintable(restored.error));
        QVERIFY(QApplication::clipboard()->text().isEmpty());
    }

#ifdef SPEECHER_WITH_WAYLAND
    void wlClipboardRecognisesItsOwnCopyUnderADifferentOfferSet()
    {
        const QByteArray marker = QByteArrayLiteral("{copy-id}");
        // What the owner helper publishes.
        const QList<ClipboardMimePart> copied{
            {QStringLiteral("text/plain;charset=utf-8"), QByteArrayLiteral("dictated text")},
            {QStringLiteral("text/plain"), QByteArrayLiteral("dictated text")},
            {QStringLiteral("UTF8_STRING"), QByteArrayLiteral("dictated text")},
            {QStringLiteral("application/x-speecher-copy-id"), marker},
        };

        // A clipboard manager re-offers the same selection with its own formats
        // and drops our marker; restore must still recognise it as ours.
        const QList<ClipboardMimePart> viaManager{
            {QStringLiteral("text/plain"), QByteArrayLiteral("dictated text")},
            {QStringLiteral("SAVE_TARGETS"), QByteArray()},
        };
        QVERIFY(WlClipboardDelivery::copyStillOnClipboard(copied, viaManager));

        // The marker alone is enough when the manager rewrites the text formats.
        const QList<ClipboardMimePart> markerOnly{
            {QStringLiteral("application/x-speecher-copy-id"), marker},
        };
        QVERIFY(WlClipboardDelivery::copyStillOnClipboard(copied, markerOnly));

        // Someone else copied since: leave their selection alone.
        const QList<ClipboardMimePart> otherCopy{
            {QStringLiteral("text/plain"), QByteArrayLiteral("something else")},
        };
        QVERIFY(!WlClipboardDelivery::copyStillOnClipboard(copied, otherCopy));

        // The wl-copy fallback publishes text/plain only; it is still ours.
        const QList<ClipboardMimePart> fallbackCopy{
            {QStringLiteral("text/plain"), QByteArrayLiteral("dictated text")},
        };
        QVERIFY(WlClipboardDelivery::copyStillOnClipboard(fallbackCopy, viaManager));
        QVERIFY(!WlClipboardDelivery::copyStillOnClipboard(fallbackCopy, otherCopy));

        // A different marker can only be another Speecher copy: definitive
        // non-ownership even when the plain text matches.
        const QList<ClipboardMimePart> otherSpeecherCopy{
            {QStringLiteral("text/plain"), QByteArrayLiteral("dictated text")},
            {QStringLiteral("application/x-speecher-copy-id"), QByteArrayLiteral("{other-id}")},
        };
        QVERIFY(!WlClipboardDelivery::copyStillOnClipboard(copied, otherSpeecherCopy));
        QVERIFY(!WlClipboardDelivery::copyStillOnClipboard(fallbackCopy, otherSpeecherCopy));
    }
#endif
};

SPEECHER_TEST_SUITE(delivery_clipboard, DeliveryClipboardTests)

#include "test_delivery_clipboard.moc"
