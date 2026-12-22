#include "common/audio_input_waits.h"
#include "common/delivery_waits.h"
#include "common/test_prelude.h"

#include <QScopeGuard>
#include <QThread>

#include <memory>

#ifdef SPEECHER_WITH_PULSE
#include <QLocalServer>
#include <QProcess>

#include <pulse/pulseaudio.h>

#include <optional>
#endif

using namespace speecher;

#ifdef SPEECHER_WITH_WAYLAND
namespace {

QString pastingText(const PastingChoice &pasting)
{
    if (!pasting.isSet()) {
        return QStringLiteral("steps");
    }
    return (pasting.steps ? DeliveryPlan{*pasting.steps}.route().join(u'+') : QStringLiteral("steps")) + u'/'
         + pasteKeyComboName(pasting.keys.value_or(PasteKeyCombo::Standard));
}

} // namespace
#endif

#ifdef SPEECHER_WITH_PULSE
namespace {

std::optional<QString> pactl(const QStringList &arguments)
{
    QProcess process;
    process.start(QStringLiteral("pactl"), arguments);
    if (!process.waitForFinished(5000) || process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        return std::nullopt;
    }
    return QString::fromUtf8(process.readAllStandardOutput()).trimmed();
}

QStringList pactlLines(const QStringList &arguments)
{
    return pactl(arguments).value_or(QString()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
}

QHash<QString, QString> recordedSources()
{
    QHash<QString, QString> sourceNames;
    for (const QString &line : pactlLines({QStringLiteral("list"), QStringLiteral("short"), QStringLiteral("sources")})) {
        const QStringList fields = line.split(QLatin1Char('\t'));
        sourceNames.insert(fields.value(0), fields.value(1));
    }
    QHash<QString, QString> sources;
    for (const QString &line :
         pactlLines({QStringLiteral("list"), QStringLiteral("short"), QStringLiteral("source-outputs")})) {
        const QStringList fields = line.split(QLatin1Char('\t'));
        sources.insert(fields.value(0), sourceNames.value(fields.value(1)));
    }
    return sources;
}

bool isRecorded(const QString &source)
{
    return recordedSources().values().contains(source);
}

bool killSourceOutput(uint32_t index)
{
    pa_mainloop *mainloop = pa_mainloop_new();
    pa_context *context = pa_context_new(pa_mainloop_get_api(mainloop), "Speecher test");
    const auto release = qScopeGuard([&] {
        pa_context_disconnect(context);
        pa_context_unref(context);
        pa_mainloop_free(mainloop);
    });
    if (pa_context_connect(context, nullptr, PA_CONTEXT_NOAUTOSPAWN, nullptr) < 0) {
        return false;
    }
    for (pa_context_state_t state; (state = pa_context_get_state(context)) != PA_CONTEXT_READY;) {
        if (!PA_CONTEXT_IS_GOOD(state) || pa_mainloop_iterate(mainloop, 1, nullptr) < 0) {
            return false;
        }
    }
    bool killed = false;
    pa_operation *operation = pa_context_kill_source_output(
        context,
        index,
        [](pa_context *, int success, void *killedFlag) { *static_cast<bool *>(killedFlag) = success; },
        &killed);
    if (!operation) {
        return false;
    }
    while (pa_operation_get_state(operation) == PA_OPERATION_RUNNING && pa_mainloop_iterate(mainloop, 1, nullptr) >= 0) {
    }
    pa_operation_unref(operation);
    return killed;
}

// Another program recording from a source.
class RecordingProgram {
public:
    RecordingProgram(const char *binary, const QString &source, qint64 processId = 1)
        : m_mainloop(pa_mainloop_new())
    {
        pa_proplist *properties = pa_proplist_new();
        pa_proplist_sets(properties, PA_PROP_APPLICATION_PROCESS_BINARY, binary);
        pa_proplist_sets(properties, PA_PROP_APPLICATION_PROCESS_ID, QByteArray::number(processId).constData());
        m_context = pa_context_new_with_proplist(pa_mainloop_get_api(m_mainloop), "Chromium input", properties);
        pa_proplist_free(properties);
        pa_context_connect(m_context, nullptr, PA_CONTEXT_NOAUTOSPAWN, nullptr);
        while (pa_context_get_state(m_context) != PA_CONTEXT_READY && run()) {
        }
        const pa_sample_spec format{PA_SAMPLE_S16LE, 16000, 1};
        m_stream = pa_stream_new(m_context, "call", &format, nullptr);
        pa_stream_connect_record(m_stream, source.toUtf8().constData(), nullptr, PA_STREAM_NOFLAGS);
        while (pa_stream_get_state(m_stream) != PA_STREAM_READY && run()) {
        }
    }
    ~RecordingProgram()
    {
        pa_stream_disconnect(m_stream);
        pa_stream_unref(m_stream);
        pa_context_disconnect(m_context);
        pa_context_unref(m_context);
        pa_mainloop_free(m_mainloop);
    }
    Q_DISABLE_COPY_MOVE(RecordingProgram)

    void pause(bool paused)
    {
        pa_operation *operation = pa_stream_cork(m_stream, paused, nullptr, nullptr);
        while (pa_operation_get_state(operation) == PA_OPERATION_RUNNING && run()) {
        }
        pa_operation_unref(operation);
    }

private:
    bool run()
    {
        return PA_CONTEXT_IS_GOOD(pa_context_get_state(m_context)) && pa_mainloop_iterate(m_mainloop, 1, nullptr) >= 0;
    }

    pa_mainloop *m_mainloop;
    pa_context *m_context;
    pa_stream *m_stream;
};

class NullSinks {
public:
    NullSinks()
        : m_previousDefault(pactl({QStringLiteral("get-default-sink")}).value_or(QString()))
    {
        for (const QString &name : {first, second}) {
            if (const std::optional<QString> module = pactl(
                    {QStringLiteral("load-module"), QStringLiteral("module-null-sink"), QStringLiteral("sink_name=") + name})) {
                m_modules.append(*module);
            }
        }
        m_ready = m_modules.size() == 2 && pactl({QStringLiteral("set-default-sink"), first});
    }
    ~NullSinks()
    {
        if (!m_previousDefault.isEmpty()) {
            pactl({QStringLiteral("set-default-sink"), m_previousDefault});
        }
        for (const QString &module : std::as_const(m_modules)) {
            pactl({QStringLiteral("unload-module"), module});
        }
    }
    Q_DISABLE_COPY_MOVE(NullSinks)

    bool isReady() const { return m_ready; }

    const QString first = QStringLiteral("speecher_test_%1_first").arg(QCoreApplication::applicationPid());
    const QString second = QStringLiteral("speecher_test_%1_second").arg(QCoreApplication::applicationPid());
    const QString firstMonitor = first + QStringLiteral(".monitor");
    const QString secondMonitor = second + QStringLiteral(".monitor");

private:
    QString m_previousDefault;
    QStringList m_modules;
    bool m_ready = false;
};

} // namespace
#endif

class PlatformLiveTests : public QObject {
    Q_OBJECT

private slots:
#ifdef SPEECHER_WITH_WAYLAND
    void liveAtSpiTargetCapture()
    {
        if (qEnvironmentVariable("SPEECHER_TEST_LIVE_ATSPI") != QStringLiteral("1")) {
            QSKIP("Live Plasma AT-SPI check is opt-in");
        }
        AtSpiTargetProvider provider;
        Target target = test::captureAndWait(provider);
        const AppResolution app = resolveApp(target, SettingsStore().snapshot().apps);
        target.category = app.category;
        const QString profile = app.writingProfile;
        const bool directInsert = provider.canInsertText(target);
        qInfo().noquote()
            << QStringLiteral("target appId=%1 appName=%2 process=%3 role=%4 category=%5 profile=%6 accessible=%7 secure=%8 focused=%9 directInsert=%10 titleChars=%11 urlChars=%12 controlChars=%13 caret=%14 selectionStart=%15 selectionEnd=%16 selectedChars=%17 before=%18 after=%19 pasting=%20 correctionEligible=%21")
                   .arg(target.applicationId,
                        target.applicationName,
                        target.processName,
                        target.role,
                        appCategoryName(target.category),
                        profile,
                        target.accessible ? QStringLiteral("yes") : QStringLiteral("no"),
                        target.secure ? QStringLiteral("yes") : QStringLiteral("no"),
                        test::focusMatchAndWait(provider, target) == TargetProvider::FocusMatch::Same ? QStringLiteral("yes") : QStringLiteral("no"))
                   .arg(directInsert ? QStringLiteral("yes") : QStringLiteral("no"),
                        QString::number(target.windowTitle.size()),
                        QString::number(target.documentUrl.size()),
                        QString::number(target.controlName.size()),
                        QString::number(target.caretOffset),
                        QString::number(target.selectionStart),
                        QString::number(target.selectionEnd),
                        QString::number(target.selectedText.size()),
                        QString::number(target.nearbyTextBefore.size()),
                        QString::number(target.nearbyTextAfter.size()),
                        pastingText(app.pasting),
                        target.accessible && !target.secure && directInsert && target.caretOffset >= 0
                            ? QStringLiteral("yes")
                            : QStringLiteral("no"));
        QVERIFY2(target.hasIdentity(), "No focused AT-SPI target was found");
        QVERIFY(!target.applicationName.isEmpty() || !target.processName.isEmpty());
        QVERIFY(target.nearbyTextBefore.size() <= 240);
        QVERIFY(target.nearbyTextAfter.size() <= 240);
        if (target.secure) {
            QVERIFY(target.nearbyTextBefore.isEmpty());
            QVERIFY(target.nearbyTextAfter.isEmpty());
        }
    }

    void liveWaylandClipboardFallbackCopiesPlainText()
    {
        if (qEnvironmentVariable("SPEECHER_TEST_LIVE_CLIPBOARD_FALLBACK")
            != QStringLiteral("1")) {
            QSKIP("Live Wayland clipboard fallback check is opt-in");
        }

        WlClipboardDelivery clipboard;
        const ClipboardCopied copy = test::copyAndWait(
            clipboard, makeDeliveryContent(QStringLiteral("Speecher clipboard probe"), OutputFormat::PlainText));
        QVERIFY2(copy.ok, qPrintable(copy.error));
        QVERIFY(!copy.htmlAvailable);

        const ClipboardCaptured copied = test::captureWaylandAndWait();
        QVERIFY2(copied.ok, qPrintable(copied.error));
        QCOMPARE(QString::fromUtf8(copied.snapshot.data), QStringLiteral("Speecher clipboard probe"));
    }
#endif // SPEECHER_WITH_WAYLAND

#ifdef SPEECHER_WITH_PULSE
    void systemAudioCaptureFailsWithoutSoundServer()
    {
        QTemporaryDir dir;
        const QByteArray previousServer = qgetenv("PULSE_SERVER");
        qputenv("PULSE_SERVER", "unix:" + QFile::encodeName(dir.filePath(QStringLiteral("missing"))));
        const auto restoreServer = qScopeGuard([&] {
            previousServer.isNull() ? qunsetenv("PULSE_SERVER") : qputenv("PULSE_SERVER", previousServer);
        });

        std::unique_ptr<AudioInput> capture(platformComposition()->createSystemAudioInput(nullptr));
        QVERIFY(capture);
        QSignalSpy failed(capture.get(), &AudioInput::failed);
        QString error;
        QVERIFY(!test::startAndWait(*capture, &error));
        QVERIFY(error.startsWith(QStringLiteral("Could not connect to the sound server")));
        QVERIFY(!capture->isActive());
        QTest::qWait(100);
        QCOMPARE(failed.count(), 1);
    }

    void systemAudioCaptureGivesUpOnASilentSoundServer()
    {
        QTemporaryDir dir;
        QLocalServer silent;
        QVERIFY(silent.listen(dir.filePath(QStringLiteral("silent"))));
        const QByteArray previousServer = qgetenv("PULSE_SERVER");
        qputenv("PULSE_SERVER", "unix:" + QFile::encodeName(silent.fullServerName()));
        const auto restoreServer = qScopeGuard([&] {
            previousServer.isNull() ? qunsetenv("PULSE_SERVER") : qputenv("PULSE_SERVER", previousServer);
        });

        std::unique_ptr<AudioInput> capture(platformComposition()->createSystemAudioInput(nullptr));
        QString error;
        QVERIFY(!test::startAndWait(*capture, &error));
        QCOMPARE(error, QStringLiteral("The sound server did not answer within 3 seconds."));
        QVERIFY(!capture->isActive());
    }

    void microphoneUsersAreWhoRecordsFromAMicrophone()
    {
        if (qEnvironmentVariable("SPEECHER_TEST_LIVE_PULSE") != QStringLiteral("1")) {
            QSKIP("Live sound server check is opt-in");
        }
        NullSinks sinks;
        QVERIFY(sinks.isReady());
        // A microphone, as the sound server sees one: a source that is no
        // output's monitor.
        const QString microphone = QStringLiteral("speecher_test_%1_microphone").arg(QCoreApplication::applicationPid());
        const std::optional<QString> module =
            pactl({QStringLiteral("load-module"), QStringLiteral("module-remap-source"),
                   QStringLiteral("source_name=") + microphone, QStringLiteral("master=") + sinks.firstMonitor});
        QVERIFY(module);
        const auto unload = qScopeGuard([&module] { pactl({QStringLiteral("unload-module"), *module}); });

        const std::unique_ptr<MicrophoneUsers> watched(platformComposition()->createMicrophoneUsers(nullptr));
        QSignalSpy changed(watched.get(), &MicrophoneUsers::changed);
        const auto programs = [&watched] {
            QStringList programs;
            for (const MicrophoneUser &user : watched->users()) {
                programs.append(user.id);
            }
            return programs;
        };
        watched->setWatching(true);
        const RecordingProgram screenRecorder("obs", sinks.firstMonitor);
        const RecordingProgram speecher("speecher", microphone, QCoreApplication::applicationPid());
        const QStringList slack{QStringLiteral("slack")};
        {
            RecordingProgram call("slack", microphone);
            QTRY_COMPARE(programs(), slack);
            call.pause(true);
            QTRY_COMPARE(programs(), QStringList());
            call.pause(false);
            QTRY_COMPARE(programs(), slack);
        }
        QTRY_COMPARE(programs(), QStringList());
        QCOMPARE(changed.count(), 4);
    }

    void systemAudioCaptureFollowsDefaultOutput()
    {
        if (qEnvironmentVariable("SPEECHER_TEST_LIVE_PULSE") != QStringLiteral("1")) {
            QSKIP("Live default-output switching check is opt-in");
        }
        QVERIFY2(pactl({QStringLiteral("info")}), "No sound server, or no pactl to change its default output");
        NullSinks sinks;
        QVERIFY(sinks.isReady());
        std::unique_ptr<AudioInput> capture(platformComposition()->createSystemAudioInput(nullptr));
        QSignalSpy failed(capture.get(), &AudioInput::failed);
        QString error;
        QVERIFY2(test::startAndWait(*capture, &error), qPrintable(error));
        QTRY_VERIFY(isRecorded(sinks.firstMonitor));

        QVERIFY(pactl({QStringLiteral("set-default-sink"), sinks.second}));
        QTRY_VERIFY(isRecorded(sinks.secondMonitor));
        QVERIFY(!isRecorded(sinks.firstMonitor));
        QVERIFY(capture->isActive());
        QCOMPARE(failed.count(), 0);
    }

    void systemAudioCaptureIgnoresFailureOfReplacedStream()
    {
        if (qEnvironmentVariable("SPEECHER_TEST_LIVE_PULSE") != QStringLiteral("1")) {
            QSKIP("Live default-output switching check is opt-in");
        }
        QVERIFY2(pactl({QStringLiteral("info")}), "No sound server, or no pactl to change its default output");
        NullSinks sinks;
        QVERIFY(sinks.isReady());
        std::unique_ptr<AudioInput> capture(platformComposition()->createSystemAudioInput(nullptr));
        QSignalSpy failed(capture.get(), &AudioInput::failed);
        QString error;
        QVERIFY2(test::startAndWait(*capture, &error), qPrintable(error));
        QTRY_VERIFY(isRecorded(sinks.firstMonitor));

        QVERIFY(killSourceOutput(recordedSources().key(sinks.firstMonitor).toUInt()));
        QVERIFY(pactl({QStringLiteral("set-default-sink"), sinks.second}));
        QDeadlineTimer deadline(5000);
        while (!isRecorded(sinks.secondMonitor) && !deadline.hasExpired()) {
            QThread::msleep(50);
        }
        QVERIFY(isRecorded(sinks.secondMonitor));

        QTest::qWait(500);
        QCOMPARE(failed.count(), 0);
        QVERIFY(capture->isActive());
        QVERIFY(isRecorded(sinks.secondMonitor));
    }
#endif
};

SPEECHER_TEST_SUITE(platform_live, PlatformLiveTests)

#include "test_platform_live.moc"
