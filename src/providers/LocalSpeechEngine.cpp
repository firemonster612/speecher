#include "providers/LocalSpeechEngine.h"

#include "providers/LocalSpeechDevices.h"
#include "providers/Npu.h"
#include "core/LocalModelCatalog.h"
#include "core/settings/SpokenLanguages.h"
#include "lips/LipReaderEngine.h"
#include "providers/SpeechAudio.h"

#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QtEndian>

#include <transcribe/diarize.h>
#include <transcribe/nemotron3_diar.h>

#include <array>
#include <mutex>
#include <utility>
#include <vector>

namespace speecher {
namespace {

// The speed test clip is LibriSpeech, read in English.
const QString speedTestLanguage = QStringLiteral("en");
constexpr double speedTestReferenceSeconds = 10.0;
constexpr double sampleRateHz = 16000.0;

QString statusMessage(transcribe_status status)
{
    switch (status) {
    case TRANSCRIBE_ERR_FILE_NOT_FOUND:
        return QStringLiteral("The model file is missing. Download it again in Models › This computer.");
    case TRANSCRIBE_ERR_GGUF:
    case TRANSCRIBE_ERR_UNSUPPORTED_ARCH:
    case TRANSCRIBE_ERR_UNSUPPORTED_VARIANT:
        return QStringLiteral("The model file is damaged or not a speech model. Delete it and download it again in "
                              "Models › This computer.");
    case TRANSCRIBE_ERR_OOM:
        return QStringLiteral("This computer ran out of memory for the model. Close other programs or choose a smaller model.");
    case TRANSCRIBE_ERR_INPUT_TOO_LONG:
        return QStringLiteral("The recording is longer than this model can transcribe at once.");
    default:
        return QStringLiteral("The local model failed: %1.")
            .arg(QString::fromUtf8(transcribe_status_string(status)));
    }
}

bool succeeded(transcribe_status status, QString *error)
{
    if (status == TRANSCRIBE_OK) {
        return true;
    }
    *error = statusMessage(status);
    return false;
}

// Linux and Windows builds carry the ggml backends as modules in
// libtranscribe's own directory, which is where this looks; static builds have
// them compiled in and this is a no-op.
void initBackendsOnce()
{
    static std::once_flag once;
    std::call_once(once, [] {
        // First, for the threads' settings it brings.
        const bool npu = hasNpu();
        transcribe_init_backends_default();
        if (npu) {
            registerNpu();
        }
    });
}

LocalSpeechEngine::Device::Type deviceType(transcribe_device_type type)
{
    switch (type) {
    case TRANSCRIBE_DEVICE_TYPE_GPU:
        return LocalSpeechEngine::Device::Type::Gpu;
    case TRANSCRIBE_DEVICE_TYPE_IGPU:
        return LocalSpeechEngine::Device::Type::IntegratedGpu;
    case TRANSCRIBE_DEVICE_TYPE_ACCEL:
        return LocalSpeechEngine::Device::Type::Accelerator;
    case TRANSCRIBE_DEVICE_TYPE_CPU:
        break;
    }
    return LocalSpeechEngine::Device::Type::Cpu;
}

// In localBackends order.
constexpr std::array<transcribe_backend_request, localBackends.size()> backendRequests{
    TRANSCRIBE_BACKEND_AUTO,   TRANSCRIBE_BACKEND_CPU,  TRANSCRIBE_BACKEND_METAL,
    TRANSCRIBE_BACKEND_VULKAN, TRANSCRIBE_BACKEND_CUDA, TRANSCRIBE_BACKEND_ROCM,
#ifdef Q_OS_MACOS
    // The Neural Engine only runs NpuDiarizer. The rest of that model, and any
    // other, runs as on Automatic.
    TRANSCRIBE_BACKEND_AUTO,
#else
    TRANSCRIBE_BACKEND_CPU_ACCEL,
#endif
};

std::optional<transcribe_backend_request> backendRequest(const QString &backend)
{
    for (size_t index = 0; index < localBackends.size(); ++index) {
        if (backend == QLatin1String(localBackends[index].kind)) return backendRequests[index];
    }
    return std::nullopt;
}

// The registered device with that PCI bus id, of that backend unless it is
// "auto".
transcribe_device_t findDevice(const LocalRunsOn &runsOn)
{
    const QByteArray id = runsOn.deviceId.toUtf8();
    const QByteArray kind = runsOn.backend.toUtf8();
    const bool anyKind = runsOn.backend == QStringLiteral("auto");
    for (int index = 0; index < transcribe_device_count(); ++index) {
        transcribe_device_t device = transcribe_device_get(index);
        transcribe_device_info info;
        transcribe_device_info_init(&info);
        if (device && transcribe_device_get_info(device, &info) == TRANSCRIBE_OK
            && info.device_id && id == info.device_id && info.kind && (anyKind || kind == info.kind)) {
            return device;
        }
    }
    return nullptr;
}

#ifdef Q_OS_LINUX
// ggml's CPU device reports free memory as equal to total everywhere but
// Windows, so Linux reads what the kernel says it can hand out.
std::optional<quint64> linuxAvailableRam()
{
    QFile meminfo(QStringLiteral("/proc/meminfo"));
    if (!meminfo.open(QIODevice::ReadOnly)) {
        return std::nullopt;
    }
    for (const QByteArray &line : meminfo.readAll().split('\n')) {
        if (line.startsWith("MemAvailable:")) {
            const QList<QByteArray> fields = line.simplified().split(' ');
            return fields.value(1).toULongLong() * 1024;
        }
    }
    return std::nullopt;
}
#endif

// pcm16 as samples in [-1, 1].
std::vector<float> floatPcm(const QByteArray &pcm16)
{
    std::vector<float> samples(size_t(pcm16.size() / 2));
    for (size_t index = 0; index < samples.size(); ++index) {
        samples[index] = float(qFromLittleEndian<qint16>(pcm16.constData() + 2 * index)) / 32768.0f;
    }
    return samples;
}

} // namespace

QString finalStreamText(const QString &committed, const QString &rawFinal)
{
    // Moonshine may shrink its raw hypothesis even after committing words.
    // Replacing the attempt with that snapshot would discard those words.
    const QString committedText = committed.trimmed();
    const QString finalText = rawFinal.trimmed();
    return finalText.size() < committedText.size() ? committedText : finalText;
}

QList<LocalSpeechEngine::Device> LocalSpeechEngine::devices()
{
    initBackendsOnce();
    QList<Device> result;
    for (int index = 0; index < transcribe_device_count(); ++index) {
        transcribe_device_info info;
        transcribe_device_info_init(&info);
        transcribe_device_t device = transcribe_device_get(index);
        if (!device || transcribe_device_get_info(device, &info) != TRANSCRIBE_OK) {
            continue;
        }
        result.append({QString::fromUtf8(info.device_id),
                       QString::fromUtf8(info.description),
                       QString::fromUtf8(info.kind),
                       deviceType(info.device_type),
                       info.memory_total,
                       info.memory_free});
#ifdef Q_OS_LINUX
        if (result.last().type == Device::Type::Cpu) {
            result.last().memoryFreeBytes = linuxAvailableRam().value_or(info.memory_free);
        }
#endif
    }
    return result;
}

namespace {

class TranscribeEngine;

class TranscribeSession final : public LocalSpeechEngine::Session {
public:
    TranscribeSession(const TranscribeEngine &engine, transcribe_session *session, std::function<bool()> shouldAbort);
    ~TranscribeSession() override;

    std::optional<QString> transcribe(const QByteArray &pcm16, const QString &spokenLanguage, QString *error) override;
    std::optional<QString> transcribeTimed(const QByteArray &pcm16, const QString &spokenLanguage,
                                           TranscriptTiming timing,
                                           QList<TranscriptSegment> *segments, QString *error) override;
    bool beginStream(const QString &spokenLanguage, QString *error) override;
    bool feed(const QByteArray &pcm16, LocalSpeechEngine::StreamText *text, QString *error) override;
    std::optional<QString> finalize(QString *error) override;

private:
    static bool abortRequested(void *session);
    transcribe_status startStream();
    transcribe_status restartStream();
    std::optional<QString> run(const QByteArray &pcm16, transcribe_timestamp_kind timing, const QString &spokenLanguage, QString *error);
    QByteArray languageHint(const QString &spokenLanguage) const;

    const TranscribeEngine &m_engine;
    transcribe_session *m_session;
    std::function<bool()> m_shouldAbort;
    QString m_streamLanguage;
    // On the NPU: the stream's audio so far, for restartStream().
    std::vector<float> m_streamed;
};

class TranscribeEngine final : public LocalSpeechEngine {
public:
    ~TranscribeEngine() override { transcribe_model_free(m_model); }

    LoadResult load(const QString &modelPath, const LocalRunsOn &runsOn, QString *error) override;
    bool hasRoomFor(const QString &modelPath, const LocalRunsOn &runsOn) const override;
    QString runsOnDescription() const override;
    bool streams() const override { return m_streams; }
    std::unique_ptr<Session> openSession(std::function<bool()> shouldAbort, QString *error) override;
    std::unique_ptr<SpeakerSession> openSpeakerSession(std::function<bool()> shouldAbort, QString *error) override;

    transcribe_timestamp_kind finestTiming() const { return m_finestTiming; }
    bool dropsFillers() const { return m_dropsFillers; }
    bool onNpu() const { return m_onNpu; }
    const QStringList &languages() const { return m_languages; }

private:
    transcribe_model *m_model = nullptr;
    // The NPU helps the CPU: where that is chosen, or on Automatic without a
    // graphics card. On a Mac it runs m_npuDiarizer alone, where it is chosen.
    bool m_onNpu = false;
    // Only for the model that tells speakers apart.
    std::unique_ptr<NpuDiarizer> m_npuDiarizer;
    bool m_streams = false;
    transcribe_timestamp_kind m_finestTiming = TRANSCRIBE_TIMESTAMPS_NONE;
    // The model can leave out fillers, repetitions and false starts (Cohere
    // Transcribe 2), which dictation wants.
    bool m_dropsFillers = false;
    // The language codes the loaded model declares.
    QStringList m_languages;
};

class DiarizeSession final : public LocalSpeechEngine::SpeakerSession {
public:
    DiarizeSession(transcribe_diarize_session *session, std::function<bool()> shouldAbort)
        : m_session(session)
        , m_shouldAbort(std::move(shouldAbort))
    {
        transcribe_diarize_set_abort_callback(
            m_session, [](void *self) { return static_cast<DiarizeSession *>(self)->m_shouldAbort(); }, this);
    }
    ~DiarizeSession() override { transcribe_diarize_session_free(m_session); }

    bool begin(bool live, QString *error) override;
    bool feed(const QByteArray &pcm16, LocalSpeechEngine::Speakers *speakers, QString *error) override;
    bool finish(LocalSpeechEngine::Speakers *speakers, QString *error) override;

private:
    // ended: status is the flush's.
    bool read(transcribe_status status, bool ended, LocalSpeechEngine::Speakers *speakers, QString *error);

    transcribe_diarize_session *m_session;
    FaintTurns m_faint;
    std::function<bool()> m_shouldAbort;
};

// The NPU asked for on a computer without one is Automatic.
LocalRunsOn onThisComputer(const LocalRunsOn &chosen)
{
    return chosen.backend == QStringLiteral("npu") && !hasNpu() ? LocalRunsOn{} : chosen;
}

// The backend and card runsOn names; false with why where this computer lacks them.
bool placeFor(const LocalRunsOn &runsOn, transcribe_model_load_params *params, QString *error)
{
    initBackendsOnce();
    const QString backendName = localBackendName(runsOn.backend);
    const std::optional<transcribe_backend_request> backend = backendRequest(runsOn.backend);
    if (!backend || !transcribe_backend_available(*backend)) {
        *error = QStringLiteral("%1 is not available on this computer. Choose where the model runs "
                                "in Models › This computer.")
                     .arg(backendName);
        return false;
    }
    params->backend = *backend;
    if (!runsOn.deviceId.isEmpty()) {
        params->device = findDevice(runsOn);
        if (!params->device) {
            *error = *backend == TRANSCRIBE_BACKEND_AUTO
                ? QStringLiteral("The chosen graphics card is missing. Choose where the model runs "
                                 "in Models › This computer.")
                : QStringLiteral("The graphics card chosen for %1 is missing. Choose where the "
                                 "model runs in Models › This computer.")
                      .arg(backendName);
            return false;
        }
    }
    return true;
}

LocalSpeechEngine::LoadResult TranscribeEngine::load(const QString &modelPath, const LocalRunsOn &chosen,
                                                     QString *error)
{
    const LocalRunsOn runsOn = onThisComputer(chosen);
    const QString backendName = localBackendName(runsOn.backend);
    transcribe_model_load_params params;
    transcribe_model_load_params_init(&params);
    if (!placeFor(runsOn, &params, error)) {
        return LoadResult::Failed;
    }
    const QByteArray path = modelPath.toUtf8();
    const transcribe_status status = transcribe_model_load_file(path.constData(), &params, &m_model);
    if (status == TRANSCRIBE_ERR_BACKEND && params.backend != TRANSCRIBE_BACKEND_AUTO) {
        *error = QStringLiteral("%1 could not load the model. Choose where the model runs in "
                                "Models › This computer.")
                     .arg(backendName);
        return LoadResult::Failed;
    }
    if (!succeeded(status, error)) {
        return status == TRANSCRIBE_ERR_OOM ? LoadResult::OutOfMemory : LoadResult::Failed;
    }
    transcribe_capabilities capabilities;
    transcribe_capabilities_init(&capabilities);
    const bool knowsCapabilities = transcribe_model_get_capabilities(m_model, &capabilities) == TRANSCRIBE_OK;
    m_streams = knowsCapabilities && capabilities.supports_streaming;
    m_finestTiming = knowsCapabilities ? capabilities.max_timestamp_kind : TRANSCRIBE_TIMESTAMPS_NONE;
    m_dropsFillers = transcribe_model_supports(m_model, TRANSCRIBE_FEATURE_TRANSCRIPT_STYLE);
    m_languages.clear();
    for (int index = 0; knowsCapabilities && index < capabilities.n_languages; ++index) {
        m_languages.append(QString::fromUtf8(capabilities.languages[index]));
    }
    const bool tellsSpeakersApart = transcribe_model_accepts_ext_kind(m_model, TRANSCRIBE_EXT_SLOT_DIARIZE_RUN,
                                                                      TRANSCRIBE_EXT_KIND_NEMOTRON3_DIAR_DIARIZE);
    const bool npuChosen = runsOn.backend == QStringLiteral("npu");
    transcribe_device_info device;
    transcribe_device_info_init(&device);
    const bool onCpu = transcribe_device_get_info(transcribe_model_device(m_model), &device) == TRANSCRIBE_OK
        && device.device_type == TRANSCRIBE_DEVICE_TYPE_CPU;
#ifdef Q_OS_MACOS
    m_onNpu = npuChosen && tellsSpeakersApart;
#else
    m_onNpu = hasNpu() && runsOn.backend != QStringLiteral("cpu") && onCpu;
#endif
    if (!m_onNpu) {
        return LoadResult::Loaded;
    }
    if (tellsSpeakersApart) {
        m_npuDiarizer = std::make_unique<NpuDiarizer>();
        if (QString why; !m_npuDiarizer->load(modelPath, &why)) {
            qWarning().noquote() << why;
            m_npuDiarizer.reset();
            m_onNpu = false;
            if (npuChosen && onCpu) {
                // There may be a graphics card.
                transcribe_model_free(std::exchange(m_model, nullptr));
                return load(modelPath, {}, error);
            }
        }
        return LoadResult::Loaded;
    }
    // The NPU takes a copy of the weights as it first meets them, before
    // anyone waits for it.
    const std::unique_ptr<Session> session = openSession([] { return false; }, error);
    if (!session || !session->transcribe(QByteArray(4 * kSpeechBytesPerSecond, 0), {}, error)) {
        *error = QStringLiteral("The NPU can't run this model. Choose where the model runs in Models › This computer.");
        return LoadResult::Failed;
    }
    return LoadResult::Loaded;
}

bool TranscribeEngine::hasRoomFor(const QString &modelPath, const LocalRunsOn &chosen) const
{
    return hasRoomForLocalModel(modelPath, chosen);
}

} // namespace

bool hasRoomForLocalModel(const QString &modelPath, const LocalRunsOn &chosen)
{
    const LocalRunsOn runsOn = onThisComputer(chosen);
    const std::optional<transcribe_backend_request> backend = backendRequest(runsOn.backend);
    const bool inRam = backend == TRANSCRIBE_BACKEND_CPU || backend == TRANSCRIBE_BACKEND_CPU_ACCEL;
    // The NPU has a copy of its own.
    const int copies = runsOn.backend == QStringLiteral("npu") ? 1 + npuCopies() : 1;
    const quint64 need = localModelMemoryBytes(QFileInfo(modelPath).size()) * copies;
    quint64 ram = 0;
    using Type = LocalSpeechEngine::Device::Type;
    for (const LocalSpeechEngine::Device &device : LocalSpeechEngine::devices()) {
        if (device.type == Type::Cpu) {
            ram = device.memoryFreeBytes;
        } else if (device.type == Type::Gpu && !inRam
                   && (runsOn.deviceId.isEmpty() || runsOn.deviceId == device.id)) {
            // A backend that doesn't say reports 0, and the load finds out.
            return device.memoryTotalBytes == 0 || need <= device.memoryFreeBytes;
        }
    }
    // An integrated GPU's memory is system RAM.
    return need <= ram;
}

namespace {

QString TranscribeEngine::runsOnDescription() const
{
    if (m_onNpu && hasNpu()) {
        return npuDevice().description;
    }
    transcribe_device_info info;
    transcribe_device_info_init(&info);
    const transcribe_device_t device = transcribe_model_device(m_model);
    if (!device || transcribe_device_get_info(device, &info) != TRANSCRIBE_OK) {
        return {};
    }
    return QStringLiteral("%1 (%2)").arg(QString::fromUtf8(info.description).simplified(),
                                         localBackendName(QString::fromUtf8(info.kind)));
}

std::unique_ptr<LocalSpeechEngine::Session> TranscribeEngine::openSession(std::function<bool()> shouldAbort,
                                                                          QString *error)
{
    transcribe_session *session = nullptr;
    if (!succeeded(transcribe_session_init(m_model, nullptr, &session), error)) {
        return nullptr;
    }
    return std::make_unique<TranscribeSession>(*this, session, std::move(shouldAbort));
}

std::unique_ptr<LocalSpeechEngine::SpeakerSession>
TranscribeEngine::openSpeakerSession(std::function<bool()> shouldAbort, QString *error)
{
    transcribe_diarize_session *session = nullptr;
    if (!succeeded(transcribe_diarize_session_init(m_model, nullptr, &session), error)) {
        return nullptr;
    }
    if (m_npuDiarizer && hasNpu()) {
        m_npuDiarizer->attachTo(session);
    }
    return std::make_unique<DiarizeSession>(session, std::move(shouldAbort));
}

bool DiarizeSession::begin(bool live, QString *error)
{
    transcribe_nemotron3_diar_diarize_ext preset;
    transcribe_nemotron3_diar_diarize_ext_init(&preset);
    preset.preset = live ? TRANSCRIBE_NEMOTRON3_DIAR_PRESET_LOW_LATENCY
                         : TRANSCRIBE_NEMOTRON3_DIAR_PRESET_VERY_HIGH_LATENCY;
    transcribe_diarize_params params;
    transcribe_diarize_params_init(&params);
    params.family = &preset.ext;
    m_faint = {};
    return succeeded(transcribe_diarize_stream_begin(m_session, &params), error);
}

bool DiarizeSession::feed(const QByteArray &pcm16, LocalSpeechEngine::Speakers *speakers, QString *error)
{
    const std::vector<float> pcm = floatPcm(pcm16);
    return pcm.empty() || read(transcribe_diarize_stream_feed(m_session, pcm.data(), int(pcm.size())), false, speakers, error);
}

bool DiarizeSession::finish(LocalSpeechEngine::Speakers *speakers, QString *error)
{
    return read(transcribe_diarize_stream_flush(m_session), true, speakers, error);
}

bool DiarizeSession::read(transcribe_status status, bool ended, LocalSpeechEngine::Speakers *speakers, QString *error)
{
    if (status == TRANSCRIBE_ERR_ABORTED || !succeeded(status, error)) {
        return false;
    }
    transcribe_diarize_result result;
    transcribe_diarize_result_init(&result);
    if (!succeeded(transcribe_diarize_get_result(m_session, &result), error)) {
        return false;
    }
    const float *likely = nullptr;
    int people = 0;
    double frameMs = 0;
    const int frames = transcribe_diarize_latest_probabilities(m_session, &likely, &people, &frameMs);
    m_faint.add(likely, frames, people, frameMs);
    if (ended) {
        m_faint.finish();
    }
    speakers->settledMs = ended ? result.processed_ms : std::min<qint64>(result.processed_ms, m_faint.settledMs());
    speakers->turns = m_faint.turns();
    for (int index = 0; index < result.n_segments; ++index) {
        transcribe_speaker_segment segment;
        transcribe_speaker_segment_init(&segment);
        transcribe_diarize_get_segment(m_session, index, &segment);
        speakers->turns.append(
            {segment.t0_ms, segment.t1_ms, segment.speaker_id, !ended && segment.t1_ms == result.processed_ms});
    }
    return true;
}

TranscribeSession::TranscribeSession(const TranscribeEngine &engine, transcribe_session *session,
                                     std::function<bool()> shouldAbort)
    : m_engine(engine)
    , m_session(session)
    , m_shouldAbort(std::move(shouldAbort))
{
    transcribe_set_abort_callback(m_session, &TranscribeSession::abortRequested, this);
}

TranscribeSession::~TranscribeSession()
{
    transcribe_session_free(m_session);
}

bool TranscribeSession::abortRequested(void *session)
{
    return static_cast<TranscribeSession *>(session)->m_shouldAbort();
}

QByteArray TranscribeSession::languageHint(const QString &spokenLanguage) const
{
    return localModelLanguageHint(requestedSpokenLanguage(spokenLanguage), m_engine.languages()).toUtf8();
}

std::optional<QString> TranscribeSession::transcribe(const QByteArray &pcm16, const QString &spokenLanguage,
                                                     QString *error)
{
    return run(pcm16, TRANSCRIBE_TIMESTAMPS_NONE, spokenLanguage, error);
}

std::optional<QString> TranscribeSession::transcribeTimed(const QByteArray &pcm16,
                                                          const QString &spokenLanguage,
                                                          TranscriptTiming timing,
                                                          QList<TranscriptSegment> *segments,
                                                          QString *error)
{
    const transcribe_timestamp_kind finest = m_engine.finestTiming();
    const bool words = timing == TranscriptTiming::Words
        && (finest == TRANSCRIBE_TIMESTAMPS_WORD || finest == TRANSCRIBE_TIMESTAMPS_TOKEN);
    const bool parts = timing == TranscriptTiming::Segments && finest == TRANSCRIBE_TIMESTAMPS_SEGMENT;
    const transcribe_timestamp_kind asked = words ? TRANSCRIBE_TIMESTAMPS_WORD
        : parts                                   ? TRANSCRIBE_TIMESTAMPS_SEGMENT
                                                  : TRANSCRIBE_TIMESTAMPS_NONE;
    const std::optional<QString> text = run(pcm16, asked, spokenLanguage, error);
    if (!text || transcribe_returned_timestamp_kind(m_session) != asked) {
        return text;
    }
    const auto append = [segments](const auto &row) {
        segments->append({row.t0_ms, row.t1_ms, QString::fromUtf8(row.text)});
    };
    for (int index = 0; words && index < transcribe_n_words(m_session); ++index) {
        transcribe_word word;
        transcribe_word_init(&word);
        transcribe_get_word(m_session, index, &word);
        append(word);
    }
    for (int index = 0; parts && index < transcribe_n_segments(m_session); ++index) {
        transcribe_segment segment;
        transcribe_segment_init(&segment);
        transcribe_get_segment(m_session, index, &segment);
        append(segment);
    }
    return text;
}

std::optional<QString> TranscribeSession::run(const QByteArray &pcm16,
                                              transcribe_timestamp_kind timing,
                                              const QString &spokenLanguage,
                                              QString *error)
{
    const std::vector<float> pcm = floatPcm(pcm16);
    if (pcm.empty()) {
        return QString();
    }
    // A cancelled attempt can leave a stream active, which blocks a run.
    transcribe_stream_reset(m_session);
    transcribe_run_params params;
    transcribe_run_params_init(&params);
    params.timestamps = timing;
    if (m_engine.dropsFillers()) {
        params.transcript_style = TRANSCRIBE_TRANSCRIPT_STYLE_CLEAN;
    }
    const QByteArray language = languageHint(spokenLanguage);
    params.language = language.isEmpty() ? nullptr : language.constData();
    transcribe_status status = transcribe_run(m_session, pcm.data(), int(pcm.size()), &params);
    if (status == TRANSCRIBE_ERR_BACKEND && m_engine.onNpu()) {
        // An NPU that failed gets no more, so the CPU does it all now.
        status = transcribe_run(m_session, pcm.data(), int(pcm.size()), &params);
    }
    if (status == TRANSCRIBE_ERR_ABORTED) {
        return std::nullopt;
    }
    if (!succeeded(status, error)) {
        return std::nullopt;
    }
    return QString::fromUtf8(transcribe_full_text(m_session)).trimmed();
}

bool TranscribeSession::beginStream(const QString &spokenLanguage, QString *error)
{
    m_streamLanguage = spokenLanguage;
    m_streamed.clear();
    return succeeded(startStream(), error);
}

transcribe_status TranscribeSession::startStream()
{
    // A cancelled attempt can leave the previous stream active.
    transcribe_stream_reset(m_session);
    transcribe_run_params params;
    transcribe_run_params_init(&params);
    params.timestamps = TRANSCRIBE_TIMESTAMPS_NONE;
    const QByteArray language = languageHint(m_streamLanguage);
    params.language = language.isEmpty() ? nullptr : language.constData();
    return transcribe_stream_begin(m_session, &params, nullptr);
}

// After the NPU failed, which leaves the CPU to do it all.
transcribe_status TranscribeSession::restartStream()
{
    const transcribe_status status = startStream();
    return status == TRANSCRIBE_OK
        ? transcribe_stream_feed(m_session, m_streamed.data(), int(m_streamed.size()), nullptr)
        : status;
}

bool TranscribeSession::feed(const QByteArray &pcm16, LocalSpeechEngine::StreamText *text, QString *error)
{
    const std::vector<float> pcm = floatPcm(pcm16);
    if (pcm.empty()) {
        return true;
    }
    transcribe_status status = transcribe_stream_feed(m_session, pcm.data(), int(pcm.size()), nullptr);
    if (m_engine.onNpu()) {
        m_streamed.insert(m_streamed.end(), pcm.begin(), pcm.end());
        if (status == TRANSCRIBE_ERR_BACKEND) {
            status = restartStream();
        }
    }
    if (status == TRANSCRIBE_ERR_ABORTED || !succeeded(status, error)) {
        return false;
    }
    transcribe_stream_text snapshot;
    transcribe_stream_text_init(&snapshot);
    if (!succeeded(transcribe_stream_get_text(m_session, &snapshot), error)) {
        return false;
    }
    text->committed = QString::fromUtf8(snapshot.committed_text, qsizetype(snapshot.committed_text_bytes));
    text->tentative = QString::fromUtf8(snapshot.tentative_text, qsizetype(snapshot.tentative_text_bytes));
    return true;
}

std::optional<QString> TranscribeSession::finalize(QString *error)
{
    transcribe_status status = transcribe_stream_finalize(m_session, nullptr);
    if (status == TRANSCRIBE_ERR_BACKEND && m_engine.onNpu() && restartStream() == TRANSCRIBE_OK) {
        status = transcribe_stream_finalize(m_session, nullptr);
    }
    if (status == TRANSCRIBE_ERR_ABORTED || !succeeded(status, error)) {
        return std::nullopt;
    }
    transcribe_stream_text snapshot;
    transcribe_stream_text_init(&snapshot);
    if (!succeeded(transcribe_stream_get_text(m_session, &snapshot), error)) {
        return std::nullopt;
    }
    return finalStreamText(
        QString::fromUtf8(snapshot.committed_text, qsizetype(snapshot.committed_text_bytes)),
        QString::fromUtf8(snapshot.full_text, qsizetype(snapshot.full_text_bytes)));
}

} // namespace

std::optional<LocalSpeechPlace> localSpeechPlace(const LocalRunsOn &chosen, QString *error)
{
    const LocalRunsOn runsOn = onThisComputer(chosen);
    transcribe_model_load_params params;
    transcribe_model_load_params_init(&params);
    if (!placeFor(runsOn, &params, error)) {
        return std::nullopt;
    }
#ifdef Q_OS_MACOS
    // The Neural Engine only runs NpuDiarizer.
    const bool npu = false;
#else
    const bool npu = hasNpu();
#endif
    const bool automatic = params.backend == TRANSCRIBE_BACKEND_AUTO;
    // The first choice of those there are. An NPU reads lips a quarter faster
    // than the graphics built into the same processor.
    const auto rank = [&](transcribe_device_type type) {
        switch (type) {
        case TRANSCRIBE_DEVICE_TYPE_GPU:
            return 0;
        case TRANSCRIBE_DEVICE_TYPE_CPU:
            return npu ? 1 : 3;
        default:
            return 2;
        }
    };
    transcribe_device_t device = params.device;
    transcribe_device_info info;
    transcribe_device_info_init(&info);
    if (device) {
        transcribe_device_get_info(device, &info);
    }
    const QByteArray kind = runsOn.backend == QStringLiteral("npu") ? QByteArrayLiteral("cpu") : runsOn.backend.toUtf8();
    for (int index = 0; !params.device && index < transcribe_device_count(); ++index) {
        transcribe_device_info other;
        transcribe_device_info_init(&other);
        const transcribe_device_t candidate = transcribe_device_get(index);
        if (transcribe_device_get_info(candidate, &other) == TRANSCRIBE_OK && other.device_type != TRANSCRIBE_DEVICE_TYPE_ACCEL
            && (automatic || kind == other.kind) && (!device || rank(other.device_type) < rank(info.device_type))) {
            device = candidate;
            info = other;
        }
    }
    const bool helped = npu && info.device_type == TRANSCRIBE_DEVICE_TYPE_CPU && runsOn.backend != QStringLiteral("cpu");
    // A transcribe_device_t is the ggml device itself.
    return LocalSpeechPlace{reinterpret_cast<ggml_backend_device *>(device), helped,
                            helped ? npuDevice().description
                                   : QStringLiteral("%1 (%2)").arg(QString::fromUtf8(info.description).simplified(),
                                                                   localBackendName(QString::fromUtf8(info.kind)))};
}

std::unique_ptr<LocalSpeechEngine> LocalSpeechEngine::create(const QString &modelPath)
{
    if (QFileInfo(modelPath).fileName() == lipReadingModel().fileName) {
        return createLipReaderEngine();
    }
    return std::make_unique<TranscribeEngine>();
}

std::optional<double> speedTestSeconds(LocalSpeechEngine::Session &session, QString *error)
{
    QFile clip(QStringLiteral(":/speedtest/librispeech-6930-75918-0018.s16le"));
    if (!clip.open(QIODevice::ReadOnly)) {
        *error = QStringLiteral("The speed test clip is missing from this build.");
        return std::nullopt;
    }
    const QByteArray pcm16 = clip.readAll();
    // Untimed: a backend's first run pays one-off costs, such as Vulkan
    // compiling its shaders, that dictation after it never sees.
    if (!session.transcribe(pcm16, speedTestLanguage, error)) {
        return std::nullopt;
    }
    QElapsedTimer timer;
    timer.start();
    if (!session.transcribe(pcm16, speedTestLanguage, error)) {
        return std::nullopt;
    }
    const double clipSeconds = double(pcm16.size() / 2) / sampleRateHz;
    return double(timer.elapsed()) / 1000.0 * speedTestReferenceSeconds / clipSeconds;
}

} // namespace speecher
