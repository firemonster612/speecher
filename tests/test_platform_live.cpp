#include "common/test_prelude.h"
#include "common/audio_input_waits.h"
#include "common/delivery_waits.h"

#include "platform/audio/AudioPcmConverter.h"
#include "providers/PcmWav.h"

#include <QAudioSink>
#include <QBuffer>
#include <QElapsedTimer>
#include <QMediaDevices>
#include <QScopeGuard>
#include <QThread>
#include <QTimer>

#include <cmath>
#include <memory>

#ifdef Q_OS_MACOS
#include "recording/RecordingPresentation.h"

#include <QProcess>
#include <QTemporaryFile>
#endif

#ifdef SPEECHER_WITH_PULSE
#include <QLocalServer>
#include <QProcess>

#include <pulse/pulseaudio.h>

#include <optional>
#endif

#ifdef SPEECHER_WITH_PIPEWIRE
#include "dictation/DictationPorts.h"

#include <pwd.h>
#include <unistd.h>

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSet>
#include <QTemporaryDir>
#endif

#ifdef Q_OS_WIN
#include "platform/win/WinCommunicationsAudioInput.h"

#include <QElapsedTimer>
#include <QProcess>

#include <mmdeviceapi.h>
#include <mmreg.h>
#include <wrl/client.h>
#include <wrl/implements.h>

#include <string>
#endif

using namespace speecher;

namespace {

// Plays a second of 440 Hz at half scale, an RMS of about 0.35 before the
// output's volume, through output.
bool playTone(const QAudioDevice &output)
{
#ifdef Q_OS_MACOS
    // System audio leaves out Speecher's own sounds, so another process plays
    // it, through the default output.
    Q_UNUSED(output);
    QByteArray tone;
    for (int sample = 0; sample < 16000; ++sample) {
        const auto value = qint16(0.5 * 32767 * std::sin(2 * M_PI * 440 * sample / 16000));
        tone.append(reinterpret_cast<const char *>(&value), sizeof(value));
    }
    QTemporaryFile wav(QDir::temp().filePath(QStringLiteral("tone-XXXXXX.wav")));
    if (!wav.open() || wav.write(wavFromPcm16Mono(tone, 16000)) < 0 || !wav.flush()) {
        return false;
    }
    return QProcess::execute(QStringLiteral("/usr/bin/afplay"), {wav.fileName()}) == 0;
#else
    // WASAPI takes only the output's own rate and channels, in float.
    QAudioFormat format = output.preferredFormat();
    format.setSampleFormat(QAudioFormat::Float);
    if (!output.isFormatSupported(format)) {
        return false;
    }
    QByteArray tone;
    for (int frame = 0; frame < format.sampleRate(); ++frame) {
        const auto value = float(0.5 * std::sin(2 * M_PI * 440 * frame / format.sampleRate()));
        for (int channel = 0; channel < format.channelCount(); ++channel) {
            tone.append(reinterpret_cast<const char *>(&value), sizeof(value));
        }
    }
    QBuffer toneBuffer(&tone);
    toneBuffer.open(QIODevice::ReadOnly);
    QAudioSink sink(output, format);
    sink.start(&toneBuffer);
    return QTest::qWaitFor([&] { return sink.state() == QAudio::IdleState; }, 5000);
#endif
}

// The loudest 100 ms of 16 kHz PCM.
float loudestRms(const QByteArray &pcm)
{
    float loudest = 0.0f;
    for (qsizetype at = 0; at < pcm.size(); at += 3200) {
        loudest = qMax(loudest, rmsForPcm16(pcm.mid(at, 3200)));
    }
    return loudest;
}

// An App's Pasting choice in a log line: its route and keys, or "steps".
QString pastingText(const PastingChoice &pasting)
{
    if (!pasting.isSet()) {
        return QStringLiteral("steps");
    }
    return (pasting.steps ? DeliveryPlan{*pasting.steps}.route().join(u'+') : QStringLiteral("steps")) + u'/'
         + pasteKeyComboName(pasting.keys.value_or(PasteKeyCombo::Standard));
}

} // namespace

#ifdef Q_OS_WIN
namespace {

// Windows has no public API to change the default output, so this declares
// the interface its Sound settings use, as far as SetDefaultEndpoint.
struct __declspec(uuid("f8679f50-850a-41cf-9c72-430f290290c8")) IPolicyConfig : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetMixFormat(PCWSTR, WAVEFORMATEX **) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceFormat(PCWSTR, INT, WAVEFORMATEX **) = 0;
    virtual HRESULT STDMETHODCALLTYPE ResetDeviceFormat(PCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDeviceFormat(PCWSTR, WAVEFORMATEX *, WAVEFORMATEX *) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProcessingPeriod(PCWSTR, INT, PINT64, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetProcessingPeriod(PCWSTR, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetShareMode(PCWSTR, void *) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetShareMode(PCWSTR, void *) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPropertyValue(PCWSTR, INT, const PROPERTYKEY &, PROPVARIANT *) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPropertyValue(PCWSTR, INT, const PROPERTYKEY &, PROPVARIANT *) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint(PCWSTR deviceId, ERole role) = 0;
};
class __declspec(uuid("870af99c-171d-4f9e-af0d-e63df40c2bc9")) PolicyConfigClient;

// The test moves only the console role's default output, the one system
// audio captures, so the other roles' defaults are left as they were.
// Outputs are named by their endpoint ids, as Qt names them.
QByteArray defaultOutputId()
{
    const HRESULT apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const auto uninitialize = qScopeGuard([apartment] {
        if (SUCCEEDED(apartment)) {
            CoUninitialize();
        }
    });
    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> enumerator;
    Microsoft::WRL::ComPtr<IMMDevice> device;
    LPWSTR id = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator)))
        || FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device)) || FAILED(device->GetId(&id))) {
        return {};
    }
    const QByteArray result = QString::fromWCharArray(id).toUtf8();
    CoTaskMemFree(id);
    return result;
}

bool setDefaultOutput(const QByteArray &id)
{
    const HRESULT apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const auto uninitialize = qScopeGuard([apartment] {
        if (SUCCEEDED(apartment)) {
            CoUninitialize();
        }
    });
    Microsoft::WRL::ComPtr<IPolicyConfig> policy;
    if (FAILED(CoCreateInstance(__uuidof(PolicyConfigClient), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&policy)))) {
        return false;
    }
    return SUCCEEDED(policy->SetDefaultEndpoint(QString::fromUtf8(id).toStdWString().c_str(), eConsole));
}

// An echo canceller that only notes the outputs it is told to cancel, for
// machines whose microphones have no echo canceller to tell.
class NotedEchoControl final
    : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
                                          IAcousticEchoCancellationControl> {
public:
    STDMETHODIMP SetEchoCancellationRenderEndpoint(LPCWSTR id) override
    {
        outputs.append(QString::fromWCharArray(id).toUtf8());
        return S_OK;
    }

    QList<QByteArray> outputs;
};

} // namespace
#endif

#ifdef SPEECHER_WITH_PULSE
namespace {

// pactl's output, or nothing when it fails, as it does with no sound server.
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

// The name of the source each recording stream reads, by stream index.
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

// pactl cannot end a single stream, so this asks the server itself.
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
        [](pa_context *, int success, void *killed) { *static_cast<bool *>(killed) = success; },
        &killed);
    if (!operation) {
        return false;
    }
    while (pa_operation_get_state(operation) == PA_OPERATION_RUNNING && pa_mainloop_iterate(mainloop, 1, nullptr) >= 0) {
    }
    pa_operation_unref(operation);
    return killed;
}

// Two null sinks to move the default output between, the first of them the
// default until they are unloaded and the previous default restored.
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
    // PulseAudio and pipewire-pulse both name a sink's monitor source this way.
    const QString firstMonitor = first + QStringLiteral(".monitor");
    const QString secondMonitor = second + QStringLiteral(".monitor");

private:
    QString m_previousDefault;
    QStringList m_modules;
    bool m_ready = false;
};

} // namespace
#endif


#ifdef SPEECHER_WITH_PIPEWIRE
namespace {

// PipeWire tools can wait for replies from the filter nodes in this process.
bool waitForPipeWireCommand(QProcess &command)
{
    QDeadlineTimer deadline(5000);
    while (command.state() != QProcess::NotRunning && !deadline.hasExpired()) {
        command.waitForFinished(10);
        QCoreApplication::processEvents();
    }
    if (command.state() != QProcess::NotRunning) {
        command.kill();
        command.waitForFinished();
        return false;
    }
    return command.error() != QProcess::FailedToStart && command.exitStatus() == QProcess::NormalExit
        && command.exitCode() == 0;
}

QJsonArray pipeWireObjects()
{
    QProcess dump;
    dump.start(QStringLiteral("pw-dump"), {});
    if (!waitForPipeWireCommand(dump)) {
        return {};
    }
    return QJsonDocument::fromJson(dump.readAllStandardOutput()).array();
}

QJsonObject nodeProps(const QJsonObject &object)
{
    return object.value(QStringLiteral("info")).toObject().value(QStringLiteral("props")).toObject();
}

// The ids of the nodes whose property key holds value.
QList<int> nodesWith(const QString &key, const QString &value)
{
    QList<int> ids;
    for (const QJsonValue &object : pipeWireObjects()) {
        const QJsonValue held = nodeProps(object.toObject()).value(key);
        if ((held.isString() && held.toString() == value) || (held.isDouble() && QString::number(held.toInteger()) == value)) {
            ids << object.toObject().value(QStringLiteral("id")).toInt();
        }
    }
    return ids;
}

QList<int> muffleSinks()
{
    QList<int> ids;
    for (const QJsonValue &object : pipeWireObjects()) {
        const QString name = nodeProps(object.toObject()).value(QStringLiteral("node.name")).toString();
        if (name.startsWith(QStringLiteral("speecher_muffle.")) && !name.endsWith(QStringLiteral(".output"))) {
            ids << object.toObject().value(QStringLiteral("id")).toInt();
        }
    }
    return ids;
}

QSet<int> captureSources(int node)
{
    QSet<int> sources;
    for (const QJsonValue &object : pipeWireObjects()) {
        if (object.toObject().value(QStringLiteral("type")) != QStringLiteral("PipeWire:Interface:Link")) {
            continue;
        }
        const QJsonObject info = object.toObject().value(QStringLiteral("info")).toObject();
        if (info.value(QStringLiteral("input-node-id")).toInt(-1) == node) {
            sources.insert(info.value(QStringLiteral("output-node-id")).toInt());
        }
    }
    return sources;
}

QString metadataTarget(int node, const QString &key = QStringLiteral("target.object"))
{
    for (const QJsonValue &object : pipeWireObjects()) {
        if (object.toObject().value(QStringLiteral("props")).toObject().value(QStringLiteral("metadata.name"))
            != QStringLiteral("default")) {
            continue;
        }
        for (const QJsonValue &entry : object.toObject().value(QStringLiteral("metadata")).toArray()) {
            const QJsonObject e = entry.toObject();
            if (e.value(QStringLiteral("subject")).toInt() == node
                && e.value(QStringLiteral("key")).toString() == key) {
                return e.value(QStringLiteral("value")).toVariant().toString();
            }
        }
    }
    return {};
}

// 30 s of 220 Hz and 4 kHz together, equally loud: a low voice and a high
// one, the second of which a low-pass filter takes away.
bool writeTwoTones(const QString &path)
{
    constexpr int rate = 48000;
    QByteArray pcm;
    pcm.reserve(rate * 30 * 2);
    for (int i = 0; i < rate * 30; ++i) {
        const double t = double(i) / rate;
        const auto sample = qint16(8000 * (std::sin(2 * M_PI * 220 * t) + std::sin(2 * M_PI * 4000 * t)));
        pcm.append(reinterpret_cast<const char *>(&sample), sizeof sample);
    }
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(wavFromPcm16Mono(pcm, rate)) > 0;
}

// 30 s of silence, for a player that must not add to what the speakers hear.
bool writeSilence(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(wavFromPcm16Mono(QByteArray(48000 * 2 * 30, '\0'), 48000)) > 0;
}

// The level of frequency in mono s16 samples, by the Goertzel algorithm.
double toneLevel(const QByteArray &pcm, double frequency)
{
    constexpr int rate = 48000;
    const auto *samples = reinterpret_cast<const qint16 *>(pcm.constData());
    const qsizetype count = pcm.size() / 2;
    const double coefficient = 2 * std::cos(2 * M_PI * frequency / rate);
    double previous = 0;
    double beforeThat = 0;
    for (qsizetype i = 0; i < count; ++i) {
        const double next = samples[i] + coefficient * previous - beforeThat;
        beforeThat = previous;
        previous = next;
    }
    return std::sqrt(std::max(0.0, previous * previous + beforeThat * beforeThat - coefficient * previous * beforeThat))
         / std::max<qsizetype>(1, count);
}

// The two tones as the default output plays them for a second: 4 kHz against
// 220 Hz in dB, and 220 Hz on its own. Events run meanwhile, so the muffler
// keeps answering PipeWire.
struct Heard {
    double highOverLow = 0;
    double low = 0;
};

Heard hearSpeakers(const QString &folder, const QString &name)
{
    const QString path = QDir(folder).filePath(name + QStringLiteral(".wav"));
    QProcess recorder;
    recorder.start(QStringLiteral("pw-record"),
                   {QStringLiteral("-P"), QStringLiteral("{ stream.capture.sink = true }"), QStringLiteral("--format"),
                    QStringLiteral("s16"), QStringLiteral("--rate"), QStringLiteral("48000"), QStringLiteral("--channels"),
                    QStringLiteral("1"), path});
    if (!recorder.waitForStarted(3000)) {
        return {};
    }
    QTest::qWait(1500);
    recorder.terminate();
    recorder.waitForFinished(3000);
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    // After the header, and past the first half second, which can still
    // hold the moment the stream moved.
    const QByteArray wav = file.readAll();
    const qsizetype data = wav.indexOf("data");
    if (data < 0) {
        return {};
    }
    const QByteArray pcm = wav.mid(data + 8 + 48000);
    const double low = toneLevel(pcm, 220);
    return {20 * std::log10(std::max(1e-9, toneLevel(pcm, 4000)) / std::max(1e-9, low)), low};
}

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

#endif // SPEECHER_WITH_WAYLAND

    void liveAudioCaptureUsesDefaultWhenSavedDeviceIsMissing()
    {
        if (qEnvironmentVariable("SPEECHER_TEST_LIVE_AUDIO") != QStringLiteral("1")) {
            QSKIP("Live Plasma audio-capture check is opt-in");
        }

        SettingsStore settings;
        settings.raw().clear();
        AudioCaptureSettings audio = settings.dictationSnapshot().audio;
        audio.deviceId = QStringLiteral("missing-live-test-device");
        audio.mode = QStringLiteral("on_demand");
        audio.vadEnabled = false;
        settings.edit([&](AppSettings &draft) { draft.audio = audio; return true; });

        QtAudioInput capture(audio);
        QSignalSpy chunks(&capture, &AudioInput::audioChunk);
        QSignalSpy failed(&capture, &AudioInput::failed);
        QString error;
        QVERIFY2(test::startAndWait(capture, &error), qPrintable(error));
        QTRY_VERIFY_WITH_TIMEOUT(!chunks.isEmpty(), 2000);
        QCOMPARE(failed.count(), 0);
        const QByteArray pcm = chunks.first().first().toByteArray();
        QVERIFY(!pcm.isEmpty());
        QCOMPARE(pcm.size() % int(sizeof(qint16)), 0);
        QVERIFY(test::stopAndWait(capture));
        QVERIFY(!capture.isActive());
    }

    // Warm, the microphone standing in for a missing one stays open from one
    // capture to the next instead of reopening at every start.
    void liveWarmAudioKeepsTheStandInForAMissingDevice()
    {
        if (qEnvironmentVariable("SPEECHER_TEST_LIVE_AUDIO") != QStringLiteral("1")) {
            QSKIP("Live audio-capture check is opt-in");
        }
        static int opens = 0;
        opens = 0;
        const QtMessageHandler previous = qInstallMessageHandler(
            [](QtMsgType, const QMessageLogContext &, const QString &message) {
                if (message.startsWith(QLatin1String("audio capture source started"))) {
                    ++opens;
                }
            });
        const auto restore = qScopeGuard([previous] { qInstallMessageHandler(previous); });

        AudioCaptureSettings audio;
        audio.deviceId = QStringLiteral("missing-live-test-device");
        audio.mode = QStringLiteral("warm");
        audio.vadEnabled = false;
        QtAudioInput capture(audio);
        capture.warmUp();
        for (int run = 0; run < 2; ++run) {
            QString error;
            QVERIFY2(test::startAndWait(capture, &error), qPrintable(error));
            QVERIFY(test::stopAndWait(capture));
        }
        QCOMPARE(opens, 1);
    }

    // The microphone's audio keeps pace with the clock: nothing repeated by a
    // sample-rate conversion (QTBUG-151918 on macOS) and nothing dropped
    // while the GUI thread stalls for longer than a short buffer would hold.
    void liveAudioCaptureKeepsPaceThroughAStall()
    {
        if (qEnvironmentVariable("SPEECHER_TEST_LIVE_AUDIO") != QStringLiteral("1")) {
            QSKIP("Live audio-capture check is opt-in");
        }
        AudioCaptureSettings audio;
        audio.mode = QStringLiteral("on_demand");
        audio.vadEnabled = false;
        audio.preRollMs = 0;
        audio.postRollMs = 0;
        QtAudioInput capture(audio);
        qsizetype bytes = 0;
        connect(&capture, &AudioInput::audioChunk, this, [&bytes](const QByteArray &pcm) { bytes += pcm.size(); });

        QString error;
        QVERIFY2(test::startAndWait(capture, &error), qPrintable(error));
        QElapsedTimer clock;
        clock.start();
        QTest::qWait(1000);
        QThread::msleep(1500);
        QTest::qWait(1000);
        QVERIFY(test::stopAndWait(capture));

        const double heard = double(bytes) / (16000 * sizeof(qint16));
        const double elapsed = clock.elapsed() / 1000.0;
        QVERIFY2(std::abs(heard - elapsed) < elapsed * 0.15,
                 qPrintable(QStringLiteral("%1 s of audio in %2 s").arg(heard).arg(elapsed)));
    }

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
        // The failed start is reported once, by failed().
        QTest::qWait(100);
        QCOMPARE(failed.count(), 1);
    }

    // A sound server that takes the connection and never answers fails the
    // start within open()'s deadline instead of holding the main thread.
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

    void systemAudioCaptureFollowsDefaultOutput()
    {
        // It moves the real default output, so it never runs on a desktop by accident.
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
        // It moves the real default output, so it never runs on a desktop by accident.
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

        // Nothing here handles events, so the killed stream's failure reaches
        // the input only after the new default output's stream replaced it.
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

#ifdef SPEECHER_WITH_PIPEWIRE
    // Another app's music goes under water while muffled and comes back clear:
    // the speakers lose its 4 kHz tone and keep its 220 Hz one, a little
    // quieter. Capture streams and this process's own sound are never moved.
    void otherAudioIsMuffledAndRestored()
    {
        // It plays sound and reroutes it, so it never runs on a desktop by accident.
        if (qEnvironmentVariable("SPEECHER_TEST_LIVE_PIPEWIRE") != QStringLiteral("1")) {
            QSKIP("Live PipeWire muffle check is opt-in");
        }
        QTemporaryDir dir;
        const QString tones = dir.filePath(QStringLiteral("tones.wav"));
        QVERIFY(writeTwoTones(tones));
        QProcess player;
        player.start(QStringLiteral("pw-play"),
                     {QStringLiteral("-P"), QStringLiteral("{ application.name = SpeecherTestMusic }"), tones});
        QVERIFY2(player.waitForStarted(3000), "No pw-play to stand in for another app");
        const auto stopPlayer = qScopeGuard([&player] { player.kill(); player.waitForFinished(); });
        QTRY_COMPARE(nodesWith(QStringLiteral("application.name"), QStringLiteral("SpeecherTestMusic")).size(), 1);
        const int music = nodesWith(QStringLiteral("application.name"), QStringLiteral("SpeecherTestMusic")).first();
        // An app a person sent to headphones that are unplugged now: the
        // muffle leaves its choice alone, so it comes back with them.
        // Silent, so the speakers it falls back to still hear only the music.
        const QString quiet = dir.filePath(QStringLiteral("quiet.wav"));
        QVERIFY(writeSilence(quiet));
        QProcess pinnedPlayer;
        pinnedPlayer.start(QStringLiteral("pw-play"),
                           {QStringLiteral("-P"), QStringLiteral("{ application.name = SpeecherTestPinned }"), quiet});
        QVERIFY(pinnedPlayer.waitForStarted(3000));
        const auto stopPinned = qScopeGuard([&pinnedPlayer] { pinnedPlayer.kill(); pinnedPlayer.waitForFinished(); });
        QTRY_COMPARE(nodesWith(QStringLiteral("application.name"), QStringLiteral("SpeecherTestPinned")).size(), 1);
        const int pinned = nodesWith(QStringLiteral("application.name"), QStringLiteral("SpeecherTestPinned")).first();
        QProcess pin;
        pin.start(QStringLiteral("pw-metadata"), {QString::number(pinned), QStringLiteral("target.object"),
                                                  QStringLiteral("unplugged_headphones")});
        QVERIFY(waitForPipeWireCommand(pin));
        QTRY_COMPARE(metadataTarget(pinned), QStringLiteral("unplugged_headphones"));
        // This process's own sound, as Speecher's chimes are.
        QAudioFormat format;
        format.setSampleRate(48000);
        format.setChannelCount(1);
        format.setSampleFormat(QAudioFormat::Int16);
        QBuffer silence;
        silence.setData(QByteArray(48000 * 2 * 30, '\0'));
        silence.open(QIODevice::ReadOnly);
        QAudioSink own(format);
        own.start(&silence);
        QTRY_VERIFY(!nodesWith(QStringLiteral("application.process.id"), QString::number(QCoreApplication::applicationPid())).isEmpty());
        const QList<int> ownNodes = nodesWith(QStringLiteral("application.process.id"), QString::number(QCoreApplication::applicationPid()));

        const Heard clear = hearSpeakers(dir.path(), QStringLiteral("clear"));
        QVERIFY2(clear.low > 0 && std::abs(clear.highOverLow) < 3, qPrintable(QString::number(clear.highOverLow)));

        QProcess capture;
        capture.start(QStringLiteral("pw-record"),
                      {QStringLiteral("-P"), QStringLiteral("{ application.name = SpeecherTestCapture }"),
                       dir.filePath(QStringLiteral("capture.wav"))});
        QVERIFY2(capture.waitForStarted(3000), "No pw-record to capture the default source");
        auto stopCapture = qScopeGuard([&capture] { capture.kill(); capture.waitForFinished(); });
        QList<int> captureNodes;
        QTRY_COMPARE((captureNodes = nodesWith(QStringLiteral("application.name"), QStringLiteral("SpeecherTestCapture"))).size(), 1);
        const int captureNode = captureNodes.first();
        QSet<int> sources;
        QTRY_COMPARE((sources = captureSources(captureNode)).size(), 1);

        std::unique_ptr<AudioMuffler> muffler(platformComposition()->createAudioMuffler(nullptr));
        QVERIFY(muffler);
        muffler->muffle();
        QTRY_VERIFY(!metadataTarget(music).isEmpty());
        QTRY_COMPARE(muffleSinks().size(), 1);
        QTRY_COMPARE(nodesWith(QStringLiteral("node.name"), metadataTarget(music)), muffleSinks());
        const Heard muffled = hearSpeakers(dir.path(), QStringLiteral("muffled"));
        qInfo() << "4 kHz against 220 Hz, clear:" << clear.highOverLow << "dB, muffled:" << muffled.highOverLow
                << "dB; 220 Hz muffled against clear:" << 20 * std::log10(muffled.low / clear.low) << "dB";
        QVERIFY2(muffled.highOverLow < clear.highOverLow - 40, qPrintable(QString::number(muffled.highOverLow)));
        QVERIFY(muffled.low < clear.low * 0.6 && muffled.low > clear.low * 0.2);
        for (const int node : ownNodes) {
            QVERIFY(metadataTarget(node).isEmpty());
        }
        QCOMPARE(metadataTarget(pinned), QStringLiteral("unplugged_headphones"));
        QCOMPARE(captureSources(captureNode), sources);
        QVERIFY(metadataTarget(captureNode).isEmpty());
        QVERIFY(metadataTarget(captureNode, QStringLiteral("target.node")).isEmpty());

        // The sink goes only once the music has moved off it: a sink that
        // vanishes under a stream reads to an app as its output unplugged.
        // pactl numbers objects by their serial.
        const auto serial = [](int node) {
            for (const QJsonValue &object : pipeWireObjects()) {
                if (object.toObject().value(QStringLiteral("id")).toInt() == node) {
                    return nodeProps(object.toObject()).value(QStringLiteral("object.serial")).toInteger();
                }
            }
            return qint64(-1);
        };
        const qint64 muffleSink = serial(muffleSinks().first());
        const qint64 musicSerial = serial(music);
        QProcess events;
        events.start(QStringLiteral("pactl"), {QStringLiteral("subscribe")});
        QVERIFY2(events.waitForStarted(3000), "No pactl to watch the sound server's events");
        QTest::qWait(200);
        muffler->unmuffle();
        QTRY_VERIFY(metadataTarget(music).isEmpty());
        QTRY_VERIFY(muffleSinks().isEmpty());
        QTest::qWait(300);
        events.terminate();
        QVERIFY(events.waitForFinished(3000));
        const QString eventLog = QString::fromUtf8(events.readAllStandardOutput());
        const qsizetype sinkRemoved = eventLog.indexOf(QStringLiteral("'remove' on sink #%1").arg(muffleSink));
        // Its first change once unmuffled is the move back.
        const qsizetype musicMoved = eventLog.indexOf(QStringLiteral("on sink-input #%1").arg(musicSerial));
        QVERIFY2(sinkRemoved >= 0 && musicMoved >= 0 && musicMoved < sinkRemoved, qPrintable(eventLog));
        QCOMPARE(metadataTarget(pinned), QStringLiteral("unplugged_headphones"));
        const Heard restored = hearSpeakers(dir.path(), QStringLiteral("restored"));
        QVERIFY2(std::abs(restored.highOverLow - clear.highOverLow) < 3, qPrintable(QString::number(restored.highOverLow)));
        const double restoredLowDb = 20 * std::log10(restored.low / clear.low);
        QVERIFY2(std::abs(restoredLowDb) <= 3, qPrintable(QString::number(restoredLowDb)));
        QCOMPARE(captureSources(captureNode), sources);
        capture.terminate();
        QVERIFY(capture.waitForFinished(3000));
        stopCapture.dismiss();

        // A dictation straight after another, before the sound server has
        // answered the first one's end: nothing is left pointing at the filter.
        muffler->muffle();
        QTRY_VERIFY(!metadataTarget(music).isEmpty());
        muffler->unmuffle();
        muffler->muffle();
        muffler->unmuffle();
        muffler->muffle();
        QTRY_VERIFY(!metadataTarget(music).isEmpty());
        QTest::qWait(500);
        QVERIFY(!metadataTarget(music).isEmpty());
        muffler->unmuffle();
        QTRY_VERIFY(metadataTarget(music).isEmpty());
        QTRY_VERIFY(muffleSinks().isEmpty());

        muffler->muffle();
        QList<int> sinks;
        QTRY_COMPARE((sinks = muffleSinks()).size(), 1);
        QTRY_COMPARE(nodesWith(QStringLiteral("node.name"), metadataTarget(music)), sinks);
        QProcess destroy;
        destroy.start(QStringLiteral("pw-cli"), {QStringLiteral("destroy"), QString::number(sinks.first())});
        QVERIFY2(waitForPipeWireCommand(destroy), destroy.readAllStandardError().constData());
        QTest::qWait(500);
        QVERIFY(muffleSinks().isEmpty());
        muffler->unmuffle();
        muffler.reset();
        QTRY_VERIFY(metadataTarget(music).isEmpty());
        QVERIFY(metadataTarget(music, QStringLiteral("target.node")).isEmpty());
        QVERIFY(nodesWith(QStringLiteral("application.name"), QStringLiteral("SpeecherTestMusic")).contains(music));
        own.stop();
    }
    // An app whose saved output is unplugged plays on the default output,
    // but the muffle leaves it there: moving it would make WirePlumber
    // forget the output for every app filed under the same key.
    void aSavedOutputSurvivesMuffling()
    {
        if (qEnvironmentVariable("SPEECHER_TEST_LIVE_PIPEWIRE") != QStringLiteral("1")) {
            QSKIP("Live PipeWire muffle check is opt-in");
        }
        // WirePlumber's state, under the real home, which the test run's
        // own HOME is not.
        const QString realHome = QString::fromLocal8Bit(getpwuid(getuid())->pw_dir);
        const QByteArray stateHome = qgetenv("XDG_STATE_HOME");
        qputenv("XDG_STATE_HOME", (realHome + QStringLiteral("/.local/state")).toLocal8Bit());
        const auto restoreStateHome = qScopeGuard([&stateHome] {
            if (stateHome.isEmpty()) {
                qunsetenv("XDG_STATE_HOME");
            } else {
                qputenv("XDG_STATE_HOME", stateHome);
            }
        });
        const QString role = QStringLiteral("SpeecherTest%1").arg(QCoreApplication::applicationPid());
        const QString stateFile = realHome + QStringLiteral("/.local/state/wireplumber/stream-properties");
        const auto savedTarget = [&stateFile, &role] {
            QFile file(stateFile);
            if (!file.open(QIODevice::ReadOnly)) {
                return QString();
            }
            const QByteArray key = "Output/Audio:media.role:" + role.toUtf8() + '=';
            for (const QByteArray &line : file.readAll().split('\n')) {
                if (line.startsWith(key)) {
                    return QJsonDocument::fromJson(line.mid(key.size())).object().value(QStringLiteral("target")).toString();
                }
            }
            return QString();
        };

        QTemporaryDir dir;
        const QString quiet = dir.filePath(QStringLiteral("quiet.wav"));
        QVERIFY(writeSilence(quiet));
        const auto play = [&quiet, &role](QProcess &player) {
            player.start(QStringLiteral("pw-play"),
                         {QStringLiteral("-P"), QStringLiteral("{ media.role = %1 }").arg(role), quiet});
            return player.waitForStarted(3000);
        };
        const auto playing = [&role] { return nodesWith(QStringLiteral("media.role"), role); };
        // WirePlumber's state is the real one: the test's role leaves with
        // no output saved, as a "-1" target saves.
        const auto forget = qScopeGuard([&play, &playing] {
            QProcess player;
            if (!play(player)) {
                return;
            }
            QDeadlineTimer deadline(5000);
            QList<int> nodes;
            while ((nodes = playing()).isEmpty() && !deadline.hasExpired()) {
                QTest::qWait(50);
            }
            if (!nodes.isEmpty()) {
                QProcess unset;
                unset.start(QStringLiteral("pw-metadata"), {QStringLiteral("--"), QString::number(nodes.first()),
                                                            QStringLiteral("target.object"), QStringLiteral("-1")});
                waitForPipeWireCommand(unset);
                QTest::qWait(1500);
            }
            player.kill();
            player.waitForFinished();
        });

        // Headphones, chosen for the app, then unplugged.
        QProcess load;
        load.start(QStringLiteral("pactl"), {QStringLiteral("load-module"), QStringLiteral("module-null-sink"),
                                             QStringLiteral("sink_name=speecher_test_headphones")});
        QVERIFY(waitForPipeWireCommand(load));
        const QString module = QString::fromUtf8(load.readAllStandardOutput()).trimmed();
        const auto unplugHeadphones = [&module] {
            QProcess unload;
            unload.start(QStringLiteral("pactl"), {QStringLiteral("unload-module"), module});
            return waitForPipeWireCommand(unload);
        };
        auto unplugOnFailure = qScopeGuard(unplugHeadphones);
        QList<int> headphones;
        QTRY_COMPARE((headphones = nodesWith(QStringLiteral("node.name"), QStringLiteral("speecher_test_headphones"))).size(), 1);
        QString serial;
        for (const QJsonValue &object : pipeWireObjects()) {
            if (object.toObject().value(QStringLiteral("id")).toInt() == headphones.first()) {
                serial = QString::number(nodeProps(object.toObject()).value(QStringLiteral("object.serial")).toInteger());
            }
        }
        {
            QProcess first;
            QVERIFY(play(first));
            QTRY_COMPARE(playing().size(), 1);
            QProcess choose;
            choose.start(QStringLiteral("pw-metadata"), {QString::number(playing().first()), QStringLiteral("target.object"),
                                                         serial, QStringLiteral("Spa:Id")});
            QVERIFY(waitForPipeWireCommand(choose));
            QTRY_COMPARE_WITH_TIMEOUT(savedTarget(), QStringLiteral("speecher_test_headphones"), 10000);
            first.kill();
            first.waitForFinished();
        }
        unplugOnFailure.dismiss();
        QVERIFY(unplugHeadphones());
        QTRY_VERIFY(nodesWith(QStringLiteral("node.name"), QStringLiteral("speecher_test_headphones")).isEmpty());

        // Opened again while they are unplugged: no target to restore.
        QProcess again;
        QVERIFY(play(again));
        const auto stopAgain = qScopeGuard([&again] { again.kill(); again.waitForFinished(); });
        QTRY_COMPARE(playing().size(), 1);
        const int app = playing().first();
        QVERIFY(metadataTarget(app).isEmpty());

        std::unique_ptr<AudioMuffler> muffler(platformComposition()->createAudioMuffler(nullptr));
        muffler->muffle();
        QTRY_COMPARE(muffleSinks().size(), 1);
        QTest::qWait(500);
        QVERIFY(metadataTarget(app).isEmpty());
        muffler->unmuffle();
        QTRY_VERIFY(muffleSinks().isEmpty());
        QTest::qWait(1500);
        QCOMPARE(savedTarget(), QStringLiteral("speecher_test_headphones"));
    }
#endif

    // Records SPEECHER_TEST_LIVE_SYSTEM_AUDIO_SECONDS (default 5) of what the
    // speakers play to the WAV that SPEECHER_TEST_LIVE_SYSTEM_AUDIO names.
    void liveSystemAudioCapture()
    {
        const QString wavPath = qEnvironmentVariable("SPEECHER_TEST_LIVE_SYSTEM_AUDIO");
        if (wavPath.isEmpty()) {
            QSKIP("Live system audio capture is opt-in");
        }
        bool secondsSet = false;
        int seconds = qEnvironmentVariableIntValue("SPEECHER_TEST_LIVE_SYSTEM_AUDIO_SECONDS", &secondsSet);
        if (!secondsSet) {
            seconds = 5;
        }

        std::unique_ptr<AudioInput> capture(platformComposition()->createSystemAudioInput(nullptr));
        QVERIFY2(capture, "This platform has no system audio capture");
        QByteArray pcm;
        connect(capture.get(), &AudioInput::audioChunk, capture.get(), [&](const QByteArray &chunk) { pcm += chunk; });
        QSignalSpy failed(capture.get(), &AudioInput::failed);
        QString error;
        QVERIFY2(test::startAndWait(*capture, &error), qPrintable(error));
        QTest::qWait(seconds * 1000);
        QVERIFY(test::stopAndWait(*capture));

        QCOMPARE(failed.count(), 0);
        QFile wav(wavPath);
        QVERIFY(wav.open(QIODevice::WriteOnly));
        wav.write(wavFromPcm16Mono(pcm, 16000));
        // Allow for the server's buffering at either end.
        QVERIFY2(pcm.size() >= (seconds - 1) * 16000 * 2, qPrintable(QString::number(pcm.size())));
    }

    // Plays a second of 440 Hz at half scale through the default output and
    // checks system audio heard it.
    void liveSystemAudioHearsTone()
    {
        if (qEnvironmentVariable("SPEECHER_TEST_LIVE_SYSTEM_AUDIO_TONE") != QStringLiteral("1")) {
            QSKIP("Live system audio tone check is opt-in");
        }
        const QAudioDevice output = QMediaDevices::defaultAudioOutput();
        QVERIFY2(!output.isNull(), "There is no sound output to play the tone through");

        std::unique_ptr<AudioInput> capture(platformComposition()->createSystemAudioInput(nullptr));
        QVERIFY2(capture, "This platform has no system audio capture");
        QByteArray pcm;
        connect(capture.get(), &AudioInput::audioChunk, capture.get(), [&](const QByteArray &chunk) { pcm += chunk; });
        QSignalSpy failed(capture.get(), &AudioInput::failed);
        QString error;
        QVERIFY2(test::startAndWait(*capture, &error), qPrintable(error));
        QVERIFY(playTone(output));
        // Allow for the capture's poll and the output's latency.
        QTest::qWait(500);
        QVERIFY(test::stopAndWait(*capture));

        QCOMPARE(failed.count(), 0);
        QVERIFY2(loudestRms(pcm) > 0.05f, qPrintable(QString::number(loudestRms(pcm))));
    }

#ifdef Q_OS_MACOS
    // For a Mac where the test binary has no Screen & System Audio Recording:
    // the first run raises macOS's prompt, and the start fails without
    // waiting for it.
    void liveSystemAudioSaysWhenNotAllowed()
    {
        if (qEnvironmentVariable("SPEECHER_TEST_LIVE_SYSTEM_AUDIO_DENIED") != QStringLiteral("1")) {
            QSKIP("Live system audio permission check is opt-in");
        }
        std::unique_ptr<AudioInput> capture(platformComposition()->createSystemAudioInput(nullptr));
        QSignalSpy failed(capture.get(), &AudioInput::failed);
        QString error;
        QVERIFY(!test::startAndWait(*capture, &error));
        QCOMPARE(error, systemAudioPermissionText());
        QVERIFY(!capture->isActive());
        // A failed start is reported once, by failed().
        QTest::qWait(300);
        QCOMPARE(failed.count(), 1);
    }
#endif

#ifdef Q_OS_WIN
    // Needs a second output on a separate device: endpoints of one device,
    // such as VB-CABLE's two, can share a loopback, so each hears the other.
    void liveSystemAudioFollowsDefaultOutput()
    {
        // It moves the real default output, so it never runs on a desktop by accident.
        if (qEnvironmentVariable("SPEECHER_TEST_LIVE_SYSTEM_AUDIO_SWITCH") != QStringLiteral("1")) {
            QSKIP("Live default-output switching check is opt-in");
        }
        const QByteArray first = defaultOutputId();
        QAudioDevice second;
        for (const QAudioDevice &output : QMediaDevices::audioOutputs()) {
            if (output.id() != first) {
                second = output;
            }
        }
        QVERIFY2(!first.isEmpty() && !second.isNull(), "Switching needs two sound outputs");
        const auto restore = qScopeGuard([&] { setDefaultOutput(first); });

        std::unique_ptr<AudioInput> capture(platformComposition()->createSystemAudioInput(nullptr));
        QByteArray pcm;
        connect(capture.get(), &AudioInput::audioChunk, capture.get(), [&](const QByteArray &chunk) { pcm += chunk; });
        QSignalSpy failed(capture.get(), &AudioInput::failed);
        QString error;
        QVERIFY2(test::startAndWait(*capture, &error), qPrintable(error));

        // Only the default output is captured.
        QVERIFY(playTone(second));
        QTest::qWait(500);
        QVERIFY2(loudestRms(pcm) < 0.01f, qPrintable(QString::number(loudestRms(pcm))));

        QVERIFY(setDefaultOutput(second.id()));
        QTest::qWait(500);
        pcm.clear();
        QVERIFY(playTone(second));
        QTest::qWait(500);
        QVERIFY2(loudestRms(pcm) > 0.05f, qPrintable(QString::number(loudestRms(pcm))));
        QVERIFY(capture->isActive());
        QCOMPARE(failed.count(), 0);
    }

    // Windows can turn other apps down while a call's stream is open. Plays
    // a tone from another process, as a call app would, and checks system
    // audio hears it as loud with the recording's microphone open. Run it in
    // the signed-in user's session: ducking is their setting.
    void liveRecordingMicrophoneKeepsOtherAudioLevel()
    {
        if (qEnvironmentVariable("SPEECHER_TEST_LIVE_RECORDING_MICROPHONE") != QStringLiteral("1")) {
            QSKIP("Live recording microphone check is opt-in");
        }
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString tonePath = directory.filePath(QStringLiteral("tone.wav"));
        {
            QByteArray tone;
            for (int sample = 0; sample < 16000 * 10; ++sample) {
                const auto value = qint16(0.5 * 32767 * std::sin(2 * M_PI * 440 * sample / 16000));
                tone.append(reinterpret_cast<const char *>(&value), sizeof(value));
            }
            QFile file(tonePath);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(wavFromPcm16Mono(tone, 16000));
        }

        std::unique_ptr<AudioInput> system(platformComposition()->createSystemAudioInput(nullptr));
        QByteArray heard;
        connect(system.get(), &AudioInput::audioChunk, system.get(), [&](const QByteArray &chunk) { heard += chunk; });
        QString error;
        QVERIFY2(test::startAndWait(*system, &error), qPrintable(error));
        QProcess player;
        player.start(QStringLiteral("powershell.exe"),
                     {QStringLiteral("-NoProfile"),
                      QStringLiteral("-Command"),
                      QStringLiteral("(New-Object Media.SoundPlayer '%1').PlaySync()")
                          .arg(QDir::toNativeSeparators(tonePath))});
        const auto stopPlayer = qScopeGuard([&] {
            player.kill();
            player.waitForFinished();
        });
        QTRY_VERIFY_WITH_TIMEOUT(loudestRms(heard) > 0.05f, 5000);
        heard.clear();
        QTest::qWait(1000);
        const float before = rmsForPcm16(heard);

        SettingsStore settings;
        std::unique_ptr<AudioInput> microphone(platformComposition()->createRecordingAudioInput(&settings, nullptr));
        QByteArray recorded;
        connect(microphone.get(), &AudioInput::audioChunk, microphone.get(), [&](const QByteArray &chunk) {
            recorded += chunk;
        });
        QVERIFY2(test::startAndWait(*microphone, &error), qPrintable(error));
        qInfo().noquote() << "echo cancellation:"
                          << (microphone->echoCancellationWarning().isEmpty() ? QStringLiteral("on")
                                                                              : microphone->echoCancellationWarning());
        // Ducking fades in over a second.
        QTest::qWait(1200);
        heard.clear();
        QTest::qWait(1000);
        const float during = rmsForPcm16(heard);
        QVERIFY(test::stopAndWait(*microphone));
        qInfo().noquote() << "tone before" << before << "with the microphone open" << during << "microphone heard"
                          << loudestRms(recorded) << "over" << recorded.size() / 32 << "ms";

        QVERIFY2(recorded.size() >= 2000 * 32, "The microphone delivered too little audio");
        QVERIFY2(during > before * 0.8f, "Other audio was turned down while the microphone was open");
    }

    // record stop ends the last utterance on what the microphone heard up to
    // the stop and its post-roll.
    void liveRecordingMicrophoneKeepsItsPostRoll()
    {
        if (qEnvironmentVariable("SPEECHER_TEST_LIVE_RECORDING_MICROPHONE") != QStringLiteral("1")) {
            QSKIP("Live recording microphone check is opt-in");
        }
        SettingsStore settings;
        const int postRollMs = settings.dictationSnapshot().audio.postRollMs;
        std::unique_ptr<AudioInput> microphone(platformComposition()->createRecordingAudioInput(&settings, nullptr));
        QByteArray recorded;
        connect(microphone.get(), &AudioInput::audioChunk, microphone.get(), [&](const QByteArray &chunk) {
            recorded += chunk;
        });
        QString error;
        QElapsedTimer running;
        QVERIFY2(test::startAndWait(*microphone, &error), qPrintable(error));
        running.start();
        QTest::qWait(1000);
        const qint64 untilStopMs = running.elapsed();
        QVERIFY(test::stopAndWait(*microphone));
        const qint64 recordedMs = recorded.size() / 32;
        qInfo().noquote() << "recorded" << recordedMs << "ms for a stop after" << untilStopMs
                          << "ms with a post-roll of" << postRollMs << "ms";

        // Allow for the audio engine's latency.
        QVERIFY(recordedMs >= untilStopMs + postRollMs / 2);
    }

    // Needs two sound outputs. The echo canceller is a stand-in, as virtual
    // machines' microphones have none, and the recording's microphone runs
    // beside it to show the switch leaves capture alone.
    void liveRecordingMicrophoneFollowsDefaultOutput()
    {
        if (qEnvironmentVariable("SPEECHER_TEST_LIVE_SYSTEM_AUDIO_SWITCH") != QStringLiteral("1")) {
            QSKIP("Live default-output switching check is opt-in");
        }
        const QByteArray first = defaultOutputId();
        QAudioDevice second;
        for (const QAudioDevice &output : QMediaDevices::audioOutputs()) {
            if (output.id() != first) {
                second = output;
            }
        }
        QVERIFY2(!first.isEmpty() && !second.isNull(), "Switching needs two sound outputs");
        const auto restore = qScopeGuard([&] { setDefaultOutput(first); });

        SettingsStore settings;
        std::unique_ptr<AudioInput> microphone(platformComposition()->createRecordingAudioInput(&settings, nullptr));
        QByteArray recorded;
        connect(microphone.get(), &AudioInput::audioChunk, microphone.get(), [&](const QByteArray &chunk) {
            recorded += chunk;
        });
        QSignalSpy failed(microphone.get(), &AudioInput::failed);
        QString error;
        QVERIFY2(test::startAndWait(*microphone, &error), qPrintable(error));

        const HRESULT apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        const auto uninitialize = qScopeGuard([apartment] {
            if (SUCCEEDED(apartment)) {
                CoUninitialize();
            }
        });
        Microsoft::WRL::ComPtr<IMMDeviceEnumerator> enumerator;
        QVERIFY(SUCCEEDED(
            CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator))));
        const auto control = Microsoft::WRL::Make<NotedEchoControl>();
        EchoReferenceFollower follower(enumerator.Get(), control.Get());
        QCOMPARE(control->outputs, QList<QByteArray>{first});

        QVERIFY(setDefaultOutput(second.id()));
        QTRY_VERIFY([&] {
            follower.update();
            return control->outputs.size() == 2;
        }());
        QCOMPARE(control->outputs.last(), second.id());

        const qsizetype heardBefore = recorded.size();
        QTest::qWait(500);
        QVERIFY(recorded.size() > heardBefore);
        QVERIFY(microphone->isActive());
        QCOMPARE(failed.count(), 0);
        QVERIFY(test::stopAndWait(*microphone));
    }
#endif

#ifdef SPEECHER_WITH_WAYLAND
    void liveAtSpiVerificationRequiresActualInsertion()
    {
        if (qEnvironmentVariable("SPEECHER_TEST_LIVE_ATSPI_VERIFY") != QStringLiteral("1")) {
            QSKIP("Live AT-SPI verification fixture is opt-in");
        }
        AtSpiTargetProvider provider;
        provider.setCorrectionObservationEnabled(false);
        const Target target = test::captureAndWait(provider);
        QVERIFY(target.hasIdentity());
        QVERIFY(provider.canInsertText(target));
        QVERIFY(!test::verifyInsertionAndWait(provider, target, QStringLiteral("text")));
        const QString inserted = QString::fromUtf8("🌍 text ");
        QString error;
        QVERIFY2(provider.insertText(target, inserted, &error), qPrintable(error));
        QVERIFY(test::verifyInsertionAndWait(provider, target, inserted));
        // Another matching occurrence and a different value at the anchor
        // cannot stand in for the requested insertion.
        QVERIFY(!test::verifyInsertionAndWait(provider, target, QStringLiteral("suffix text")));
        QVERIFY(!test::verifyInsertionAndWait(provider, target, QStringLiteral("text")));
    }

    // A capture while verification waits starts the next dictation's
    // target: the earlier insertion can no longer be verified, even when the
    // control then shows the text it waited for.
    void liveAtSpiCaptureDuringVerificationEndsIt()
    {
        if (qEnvironmentVariable("SPEECHER_TEST_LIVE_ATSPI_RECAPTURE") != QStringLiteral("1")) {
            QSKIP("Live AT-SPI recapture fixture is opt-in");
        }
        AtSpiTargetProvider provider;
        provider.setCorrectionObservationEnabled(false);
        const Target target = test::captureAndWait(provider);
        QVERIFY(provider.canInsertText(target));
        const QString inserted = QStringLiteral("late text ");
        QTimer::singleShot(0, &provider, [&provider, &inserted] {
            const Target next = test::captureAndWait(provider);
            provider.insertText(next, inserted);
        });
        QVERIFY(!test::verifyInsertionAndWait(provider, target, inserted));
    }

    void liveAtSpiDirectInsertionIntoSavedUnfocusedControl()
    {
        if (qEnvironmentVariable("SPEECHER_TEST_LIVE_ATSPI_EDIT") != QStringLiteral("1")) {
            QSKIP("Live Plasma AT-SPI direct-edit check is opt-in");
        }

        AtSpiTargetProvider provider;
        const Target target = test::captureAndWait(provider);
        QVERIFY2(target.hasIdentity(), "No focused external AT-SPI target was found");
        QVERIFY2(target.role.contains(QStringLiteral("text"), Qt::CaseInsensitive),
                 qPrintable(QStringLiteral("Unexpected focused target: %1 / %2 / %3")
                                .arg(target.applicationName, target.processName, target.role)));
        QVERIFY2(provider.canInsertText(target), "The focused external target is not directly editable");

        qInfo().noquote() << "captured external edit target; change focus now";
        QTest::qWait(2500);
        QVERIFY(test::focusMatchAndWait(provider, target) != TargetProvider::FocusMatch::Same);

        QString error;
        QVERIFY2(provider.insertText(target, QStringLiteral("inserted"), &error), qPrintable(error));
        QVERIFY(test::verifyInsertionAndWait(provider, target, QStringLiteral("inserted")));
    }

    void livePlasmaDeliveryToFocusedControl()
    {
        if (qEnvironmentVariable("SPEECHER_TEST_LIVE_DELIVERY") != QStringLiteral("1")) {
            QSKIP("Live Plasma delivery check is opt-in");
        }

        AtSpiTargetProvider provider;
        Target target = test::captureAndWait(provider);
        const AppResolution app = resolveApp(target, {});
        target.category = app.category;
        QVERIFY2(target.hasIdentity(), "No focused Plasma target was found");
        QVERIFY2(!target.secure, "Live delivery refuses secure targets");

        OutputSettings output = SettingsStore().snapshot().output;
        output.steps = {.insert = true, .press = true, .keep = false};
        output.ydotoolEnabled = true;

        const ClipboardCaptured capturedBefore = test::captureWaylandAndWait();
        const ClipboardSnapshot &before = capturedBefore.snapshot;
        TextDelivery delivery(&provider);
        const DeliveryResult result = test::deliverAndWait(
            delivery, output,
            makeDeliveryContent(QStringLiteral(" Speecher matrix insertion "), OutputFormat::Html),
            target, app.pasting);
        QVERIFY2(result.ok, qPrintable(result.message));
        QVERIFY(result.receipt != DeliveryReceipt::None);

        const ClipboardCaptured capturedAfter = test::captureWaylandAndWait();
        const ClipboardSnapshot &after = capturedAfter.snapshot;
        const bool restored = capturedBefore.ok
            && capturedAfter.ok
            && result.receipt == DeliveryReceipt::VerifiedInTarget
            && before.hasData == after.hasData
            && std::all_of(
                before.parts.cbegin(),
                before.parts.cend(),
                [&after](const ClipboardMimePart &expected) {
                    return std::any_of(
                        after.parts.cbegin(),
                        after.parts.cend(),
                        [&expected](const ClipboardMimePart &actual) {
                            return actual.mimeType == expected.mimeType
                                && actual.data == expected.data;
                        });
                });
        const bool plainAvailable = std::any_of(
            after.parts.cbegin(),
            after.parts.cend(),
            [](const ClipboardMimePart &part) {
                return part.mimeType.startsWith(QStringLiteral("text/plain"));
            });
        const bool htmlAvailable = std::any_of(
            after.parts.cbegin(),
            after.parts.cend(),
            [](const ClipboardMimePart &part) {
                return part.mimeType == QStringLiteral("text/html");
            });
        qInfo().noquote()
            << QStringLiteral("delivery appId=%1 category=%2 pasting=%3 receipt=%4 downgraded=%5 clipboardRestored=%6 clipboardPlain=%7 clipboardHtml=%8")
                   .arg(target.applicationId,
                        appCategoryName(target.category),
                        pastingText(app.pasting),
                        result.message,
                        result.formatDowngraded ? QStringLiteral("yes") : QStringLiteral("no"),
                        restored ? QStringLiteral("yes") : QStringLiteral("no"),
                        plainAvailable ? QStringLiteral("yes") : QStringLiteral("no"),
                        htmlAvailable ? QStringLiteral("yes") : QStringLiteral("no"));
    }

    void liveWaylandClipboardOffersDistinctFormatsAndRestores()
    {
        if (qEnvironmentVariable("SPEECHER_TEST_LIVE_CLIPBOARD") != QStringLiteral("1")) {
            QSKIP("Live Wayland clipboard check is opt-in");
        }

        const ClipboardCaptured captured = test::captureWaylandAndWait();
        QVERIFY2(captured.ok, qPrintable(captured.error));
        const ClipboardSnapshot &original = captured.snapshot;
        struct OriginalClipboardRestorer {
            ClipboardSnapshot snapshot;
            ~OriginalClipboardRestorer() { test::restoreWaylandAndWait(snapshot); }
        } restorer{original};

        const DeliveryContent content{
            QStringLiteral("Speecher plain clipboard probe"),
            QStringLiteral("<p><strong>Speecher HTML clipboard probe</strong></p>"),
        };
        WlClipboardDelivery clipboard;
        const ClipboardCopied copied = test::copyAndWait(clipboard, content);
        QVERIFY2(copied.ok, qPrintable(copied.error));
        QVERIFY(copied.htmlAvailable);

        const ClipboardCaptured capturedPublished = test::captureWaylandAndWait();
        QVERIFY2(capturedPublished.ok, qPrintable(capturedPublished.error));
        const ClipboardSnapshot &published = capturedPublished.snapshot;
        const auto part = [&published](const QString &mimeType) {
            return std::find_if(
                published.parts.cbegin(),
                published.parts.cend(),
                [&mimeType](const ClipboardMimePart &candidate) {
                    return candidate.mimeType == mimeType;
                });
        };
        const auto plain = part(QStringLiteral("text/plain;charset=utf-8"));
        const auto html = part(QStringLiteral("text/html"));
        QVERIFY(plain != published.parts.cend());
        QVERIFY(html != published.parts.cend());
        QCOMPARE(plain->data, content.plainText.toUtf8());
        QCOMPARE(html->data, content.html->toUtf8());
        QVERIFY(plain->data != html->data);

        const ClipboardRestored putBack = test::restoreWaylandAndWait(original);
        QVERIFY2(putBack.ok, qPrintable(putBack.error));
        const ClipboardCaptured capturedRestored = test::captureWaylandAndWait();
        QVERIFY2(capturedRestored.ok, qPrintable(capturedRestored.error));
        const ClipboardSnapshot &restored = capturedRestored.snapshot;
        QCOMPARE(restored.hasData, original.hasData);
        for (const ClipboardMimePart &expected : std::as_const(original.parts)) {
            const bool matched = std::any_of(
                restored.parts.cbegin(),
                restored.parts.cend(),
                [&expected](const ClipboardMimePart &actual) {
                    return actual.mimeType == expected.mimeType
                        && actual.data == expected.data;
                });
            if (!matched) {
                QStringList actualParts;
                for (const ClipboardMimePart &actual : std::as_const(restored.parts)) {
                    actualParts.append(QStringLiteral("%1:%2")
                                           .arg(actual.mimeType)
                                           .arg(actual.data.size()));
                }
                qWarning().noquote()
                    << QStringLiteral("clipboard restore mismatch expected=%1:%2 actual=%3")
                           .arg(expected.mimeType)
                           .arg(expected.data.size())
                           .arg(actualParts.join(QLatin1Char(',')));
            }
            QVERIFY(matched);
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

    // The nearby text lies either side of the selection, not of the caret at
    // one end of it.
    void liveAtSpiNearbyTextSkipsTheSelection()
    {
        if (qEnvironmentVariable("SPEECHER_TEST_LIVE_ATSPI_SELECTION") != QStringLiteral("1")) {
            QSKIP("Live AT-SPI selection fixture is opt-in");
        }
        AtSpiTargetProvider provider;
        const Target target = test::captureAndWait(provider);
        QCOMPARE(target.selectedText, QStringLiteral("text"));
        QCOMPARE(target.nearbyTextBefore, QStringLiteral("prefix "));
        QCOMPARE(target.nearbyTextAfter, QStringLiteral(" suffix text"));
    }

    // A read-only field still offers AT-SPI's editable-text interface.
    void liveAtSpiReadOnlyTargetTakesNoInsertion()
    {
        if (qEnvironmentVariable("SPEECHER_TEST_LIVE_ATSPI_READONLY") != QStringLiteral("1")) {
            QSKIP("Live AT-SPI read-only fixture is opt-in");
        }

        AtSpiTargetProvider provider;
        const Target target = test::captureAndWait(provider);
        QVERIFY2(target.hasIdentity(), "No focused read-only target was found");
        QVERIFY(!target.editable);
        QVERIFY(!provider.canInsertText(target));
        QString error;
        QVERIFY(!provider.insertText(target, QStringLiteral("inserted"), &error));
    }

    void liveAtSpiPasswordTargetIsPrivate()
    {
        if (qEnvironmentVariable("SPEECHER_TEST_LIVE_ATSPI_PASSWORD") != QStringLiteral("1")) {
            QSKIP("Live Plasma AT-SPI password check is opt-in");
        }

        AtSpiTargetProvider provider;
        const Target target = test::captureAndWait(provider);
        QVERIFY2(target.hasIdentity(), "No focused password target was found");
        QVERIFY(target.secure);
        QVERIFY(target.nearbyTextBefore.isEmpty());
        QVERIFY(target.nearbyTextAfter.isEmpty());
        QVERIFY(!provider.canInsertText(target));
    }

    void liveSecureTargetUsesClipboardOnly()
    {
        if (qEnvironmentVariable("SPEECHER_TEST_LIVE_ATSPI_PASSWORD") != QStringLiteral("1")) {
            QSKIP("Live Plasma secure-delivery check is opt-in");
        }

        AtSpiTargetProvider provider;
        const Target target = test::captureAndWait(provider);
        QVERIFY2(target.hasIdentity(), "No focused password target was found");
        QVERIFY(target.secure);

        OutputSettings output;
        output.steps = {.insert = true, .press = true, .keep = false};
        output.ydotoolEnabled = true;
        QSignalSpy corrections(&provider, &TargetProvider::correctionObserved);
        TextDelivery delivery(&provider);
        const DeliveryResult result = test::deliverAndWait(
            delivery, output,
            makeDeliveryContent(QStringLiteral("Speecher secure-target probe"),
                                OutputFormat::Html),
            target);

        QVERIFY2(result.ok, qPrintable(result.message));
        QCOMPARE(result.receipt, DeliveryReceipt::Copied);
        QCOMPARE(result.message, QStringLiteral("Copied"));
        QCOMPARE(corrections.count(), 0);
        QVERIFY(!provider.canInsertText(target));
    }
#endif // SPEECHER_WITH_WAYLAND
};

int runPlatformLiveTests(int argc, char **argv)
{
    PlatformLiveTests tests;
    return runTestSuite(&tests, argc, argv);
}

#include "test_platform_live.moc"
