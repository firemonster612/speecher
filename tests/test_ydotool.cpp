#include "common/test_prelude.h"
#include "common/delivery_doubles.h"
#include "common/delivery_waits.h"
#include "common/test_doubles.h"

#include <QTimer>

#include <optional>

using namespace speecher::test;

namespace {

// The only ydotool on PATH for its lifetime, so no real one presses keys on
// the desktop running the tests. It logs each call's arguments, takes
// releaseDelay seconds to let go of the modifiers and pasteDelay to press the
// paste keys, and logs a release or a paste as done only once its delay is
// over.
class FakeYdotool {
public:
    explicit FakeYdotool(const char *releaseDelay, const char *pasteDelay = "0")
        : m_path(qgetenv("PATH"))
    {
        QFile script(m_dir.filePath(QStringLiteral("ydotool")));
        m_ready = m_dir.isValid() && script.open(QIODevice::WriteOnly)
            && script.write("#!/bin/sh\necho \"$*\" >> '" + QFile::encodeName(log(QStringLiteral("calls")))
                            + "'\ncase \"$*\" in\n*'29:0 97:0'*) /bin/sleep " + QByteArray(releaseDelay) + "; echo \"$*\" >> '"
                            + QFile::encodeName(log(QStringLiteral("released"))) + "';;\n"
                            "*'47:1'*) /bin/sleep " + QByteArray(pasteDelay) + "; echo \"$*\" >> '"
                            + QFile::encodeName(log(QStringLiteral("sent"))) + "';;\nesac\n") > 0;
        script.close();
        m_ready = m_ready && script.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
        qputenv("PATH", QFile::encodeName(m_dir.path()));
    }
    ~FakeYdotool() { qputenv("PATH", m_path); }

    bool ready() const { return m_ready; }
    // Each call's arguments, in order.
    QStringList calls() const { return lines(QStringLiteral("calls")); }
    // The paste keystrokes that went out.
    QStringList sentPastes() const { return lines(QStringLiteral("sent")); }
    // The modifier releases that ran to their end.
    QStringList releases() const { return lines(QStringLiteral("released")); }

private:
    QString log(const QString &name) const { return m_dir.filePath(name); }
    QStringList lines(const QString &name) const
    {
        QFile file(log(name));
        return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts)
                                              : QStringList();
    }

    QTemporaryDir m_dir;
    const QByteArray m_path;
    bool m_ready = false;
};

} // namespace

class YdotoolTests : public QObject {
    Q_OBJECT

private slots:
    void ydotoolPastesInTheBackgroundBehindTheGate_data()
    {
        QTest::addColumn<bool>("clear");
        QTest::newRow("gate clears the paste") << true;
        QTest::newRow("gate refuses it") << false;
    }

    // ydotool runs in the background: the event loop keeps turning while it
    // lets go of the modifiers, and the gate is asked after that release and
    // before the paste keys. A refused gate sends no paste keys.
    void ydotoolPastesInTheBackgroundBehindTheGate()
    {
        QFETCH(bool, clear);
        const FakeYdotool ydotool("0.2");
        QVERIFY(ydotool.ready());
        YdotoolDelivery delivery;
        int turns = 0;
        QTimer ticker;
        connect(&ticker, &QTimer::timeout, this, [&turns] { ++turns; });
        ticker.start(10);
        qsizetype callsAtGate = -1;
        std::optional<bool> pasted;
        delivery.pasteFromClipboard(
            QStringLiteral("hello"), PasteKeyCombo::Standard,
            [&](std::function<void(bool)> reply) {
                callsAtGate = ydotool.calls().size();
                reply(clear);
            },
            [&pasted](bool ok, bool, const QString &) { pasted = ok; });
        QTRY_VERIFY(pasted.has_value());
        ticker.stop();

        QVERIFY2(turns >= 5, qPrintable(QString::number(turns)));
        QCOMPARE(*pasted, clear);
        QCOMPARE(callsAtGate, 1);
        const QStringList calls = ydotool.calls();
        QCOMPARE(calls.size(), clear ? 3 : 1);
        QVERIFY(calls.first().contains(QStringLiteral("29:0")));
        if (clear) {
            QVERIFY(calls.at(1).contains(QStringLiteral("47:1")));
            QVERIFY(calls.at(2).contains(QStringLiteral("29:0")));
        }
    }

    // The deadline can come while ydotool still lets go of the modifiers: the
    // delivery is answered as unfinished, and the paste keys never follow.
    void aDeliveryStoppedWhileYdotoolWorksPressesNoKeys()
    {
        const FakeYdotool ydotool("0.3");
        QVERIFY(ydotool.ready());
        FakeTargetProvider targetProvider;
        TextDelivery delivery(&targetProvider);
        delivery.setAnswerDeadlineMs(50);

        const DeliveryResult result = deliverAndWait(delivery, pasteOnly(), helloContent(), editorTarget());
        QCOMPARE(result.message, QStringLiteral("Delivery did not finish in time"));
        QTest::qWait(500);
        const QStringList calls = ydotool.calls();
        QVERIFY(!calls.isEmpty());
        QVERIFY2(std::none_of(calls.cbegin(), calls.cend(),
                              [](const QString &call) { return call.contains(QStringLiteral("47:1")); }),
                 qPrintable(calls.join(QStringLiteral(" | "))));
    }

    // The paste can go while its keys are down with the application ending
    // straight after, as at quit. The release that follows still runs to its
    // end before the application is gone. The application is the child's own.
    void ydotoolReleaseFinishesAsTheApplicationEnds()
    {
        if (QCoreApplication::instance()) {
            QProcess child;
            child.setProcessChannelMode(QProcess::MergedChannels);
            child.start(QCoreApplication::applicationFilePath(),
                        {QStringLiteral("--t4-wayland"), QStringLiteral("ydotool"),
                         QStringLiteral("ydotoolReleaseFinishesAsTheApplicationEnds")});
            QVERIFY(child.waitForFinished(20000));
            QVERIFY2(child.exitStatus() == QProcess::NormalExit && child.exitCode() == 0, child.readAll().constData());
            return;
        }
        int argc = 1;
        char name[] = "speecher_tests";
        char *argv[] = {name, nullptr};
        auto *app = new QCoreApplication(argc, argv);
        const FakeYdotool ydotool("0.1", "5");
        QVERIFY(ydotool.ready());
        auto *delivery = new YdotoolDelivery;
        delivery->pasteFromClipboard(QStringLiteral("hello"), PasteKeyCombo::Standard,
                                     [](std::function<void(bool)> reply) { reply(true); },
                                     [](bool, bool, const QString &) {});
        // The paste keys are going out.
        QTRY_COMPARE(ydotool.calls().size(), 2);
        delete delivery;
        delete app;
        // The first release, and the one after the stopped paste.
        QCOMPARE(ydotool.releases().size(), 2);
        QVERIFY(ydotool.sentPastes().isEmpty());
    }

    // The deadline can come while ydotool presses the paste keys: those keys
    // stop, and the modifiers they may hold down are let go all the same.
    void aDeliveryStoppedMidPasteSendsNoKeysAndStillReleasesTheModifiers()
    {
        const FakeYdotool ydotool("0", "1");
        QVERIFY(ydotool.ready());
        FakeTargetProvider targetProvider;
        TextDelivery delivery(&targetProvider);
        delivery.setAnswerDeadlineMs(300);

        const DeliveryResult result = deliverAndWait(delivery, pasteOnly(), helloContent(), editorTarget());
        QCOMPARE(result.message, QStringLiteral("Delivery did not finish in time"));
        QTRY_COMPARE(ydotool.calls().size(), 3);
        const QStringList calls = ydotool.calls();
        QVERIFY(calls.at(1).contains(QStringLiteral("47:1")));
        QVERIFY(calls.at(2).contains(QStringLiteral("29:0 97:0")));
        // Past the moment the paste would have gone out.
        QTest::qWait(1200);
        QVERIFY2(ydotool.sentPastes().isEmpty(), qPrintable(ydotool.sentPastes().join(QStringLiteral(" | "))));
    }

    // Trailing whitespace is not typed: a newline there would press Enter.
    void ydotoolDeliveryBuildsTypeAndPasteCommands()
    {
        QCOMPARE(YdotoolDelivery::commandArguments(QStringLiteral(" hello\nworld\n \t")),
                 QStringList({QStringLiteral("type"),
                              QStringLiteral("--key-delay=1"),
                              QStringLiteral("--key-hold=2"),
                              QStringLiteral("--escape=0"),
                              QStringLiteral("--"),
                              QStringLiteral(" hello\nworld")}));
        QCOMPARE(YdotoolDelivery::pasteShortcutArguments(PasteKeyCombo::WithShift),
                 QStringList({QStringLiteral("key"),
                              QStringLiteral("--key-delay=2"),
                              QStringLiteral("29:1"),
                              QStringLiteral("42:1"),
                              QStringLiteral("47:1"),
                              QStringLiteral("47:0"),
                              QStringLiteral("42:0"),
                              QStringLiteral("29:0")}));
        QCOMPARE(YdotoolDelivery::pasteShortcutArguments(PasteKeyCombo::Standard),
                 QStringList({QStringLiteral("key"),
                              QStringLiteral("--key-delay=2"),
                              QStringLiteral("29:1"),
                              QStringLiteral("47:1"),
                              QStringLiteral("47:0"),
                              QStringLiteral("29:0")}));
    }

    void ydotoolDeliversIdenticalTextTwice()
    {
        const FakeYdotool ydotool("0");
        QVERIFY(ydotool.ready());
        QString error;
        QVERIFY2(YdotoolDelivery().type(QStringLiteral("again"), &error), qPrintable(error));
        QVERIFY2(YdotoolDelivery().type(QStringLiteral("again"), &error), qPrintable(error));
        QCOMPARE(ydotool.calls().filter(QRegularExpression(QStringLiteral("^type "))).size(), 2);
    }

    // The ydotool paste presses the keys over the copy deliver() made, rather
    // than copying the words a second time.
    void ydotoolPasteFillsTheClipboardOnce()
    {
        const FakeYdotool ydotool("0");
        QVERIFY(ydotool.ready());
        FakeTargetProvider targetProvider;
        targetProvider.verified = true;
        TextDelivery delivery(&targetProvider);
        QSignalSpy copies(QApplication::clipboard(), &QClipboard::dataChanged);

        const DeliveryResult result = deliverAndWait(delivery, pasteOnly(), helloContent(), editorTarget());

        QCOMPARE(result.receipt, DeliveryReceipt::VerifiedInTarget);
        QCOMPARE(copies.count(), 1);
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("hello"));
    }

    void ydotoolStatusEvaluation()
    {
        YdotoolProbeFacts facts;
        QCOMPARE(YdotoolSetup::evaluate(facts).state, YdotoolSetupState::NotInstalled);

        facts.ydotoolInstalled = true;
        facts.ydotooldInstalled = true;
        facts.uinputExists = true;
        QCOMPARE(YdotoolSetup::evaluate(facts).state, YdotoolSetupState::NeedsUinputPermission);

        facts.userInConfiguredGroup = true;
        facts.currentSessionInConfiguredGroup = false;
        QCOMPARE(YdotoolSetup::evaluate(facts).state, YdotoolSetupState::NeedsSignOut);

        facts.currentSessionInConfiguredGroup = true;
        facts.uinputReadWrite = true;
        QCOMPARE(YdotoolSetup::evaluate(facts).state, YdotoolSetupState::DaemonNotRunning);

        facts.socketExists = true;
        facts.socketWritable = true;
        QCOMPARE(YdotoolSetup::evaluate(facts).state, YdotoolSetupState::Disabled);

        facts.enabledInSpeecher = true;
        const YdotoolSetupStatus ready = YdotoolSetup::evaluate(facts);
        QCOMPARE(ready.state, YdotoolSetupState::Ready);
        QVERIFY(ready.ready());
    }

    // With two accounts set up, one that left the group has no setup left,
    // though the files stay for the other. The last account's files count.
    void ydotoolSetupIsGoneForAnAccountThatLeftTheGroup()
    {
        YdotoolProbeFacts facts;
        facts.speecherSetupFilesInstalled = true;
        facts.otherAccountsInConfiguredGroup = true;
        facts.userInConfiguredGroup = true;
        QVERIFY(YdotoolSetup::evaluate(facts).speecherManagedSetupInstalled);

        facts.userInConfiguredGroup = false;
        QVERIFY(!YdotoolSetup::evaluate(facts).speecherManagedSetupInstalled);

        facts.otherAccountsInConfiguredGroup = false;
        QVERIFY(YdotoolSetup::evaluate(facts).speecherManagedSetupInstalled);
    }
};

SPEECHER_TEST_SUITE(ydotool, YdotoolTests)

#include "test_ydotool.moc"
