#include "providers/NpuSpeechEngine.h"

#include "core/LocalModelCatalog.h"
#include "npu/AmdNpu.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLibrary>

#include <transcribe/nemotron3_diar.h>

#include <algorithm>
#include <array>
#include <vector>

namespace speecher {
namespace {

const QString kNpuFileSuffix = QStringLiteral("safetensors");
const QString kModuleName = QStringLiteral("libspeecher-npu.so");

// The engine's helpers on the CPU, which it runs between the NPU's turns. Its
// own choice, half the threads, keeps five cores busy for little speed.
constexpr auto kThreads = "3";

// Beside the program in a build tree, else where the package installs it.
QString installed(const QStringList &places)
{
    const QDir program(QCoreApplication::applicationDirPath());
    const auto found = std::ranges::find_if(places, [&program](const QString &place) { return program.exists(place); });
    return found == places.end() ? QString() : program.absoluteFilePath(*found);
}

QString modulePath()
{
    return installed({kModuleName, QStringLiteral("../lib/") + kModuleName, QStringLiteral("../lib64/") + kModuleName});
}

// The NPU's programs and the model's small files.
QString kernelFolder()
{
    return installed({QStringLiteral("npu/parakeet-v3"), QStringLiteral("../share/speecher/npu/parakeet-v3")});
}

// The NPU's program for diarization's matrix products.
QString matrixKernel()
{
    return installed({QStringLiteral("npu/diarization/matrix.xclbin"),
                      QStringLiteral("../share/speecher/npu/diarization/matrix.xclbin")});
}

QByteArray fileText(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().trimmed() : QByteArray();
}

// AMD's XDNA 2 (Ryzen AI 300 and later), and this person may use it.
bool hasRyzenAiNpu()
{
    const QDir devices(QStringLiteral("/sys/class/accel"));
    return std::ranges::any_of(devices.entryList({QStringLiteral("accel*")}), [&devices](const QString &name) {
        const QFileInfo node(QStringLiteral("/dev/accel/") + name);
        return fileText(devices.filePath(name + QStringLiteral("/device/vendor"))) == "0x1022"
            && fileText(devices.filePath(name + QStringLiteral("/device/device"))) == "0x17f0" && node.isReadable()
            && node.isWritable();
    });
}

struct Module {
    decltype(&speecher_npu_open) open = nullptr;
    decltype(&speecher_npu_transcribe) transcribe = nullptr;
    decltype(&speecher_npu_close) close = nullptr;
    decltype(&speecher_npu_diarizer_open) openDiarizer = nullptr;
    decltype(&speecher_npu_diarizer_step) diarizerStep = nullptr;
    decltype(&speecher_npu_diarizer_close) closeDiarizer = nullptr;
    QString error;
};

const Module &module()
{
    static const Module loaded = [] {
        // The engine and OpenMP read these as they start. By default OpenMP's
        // threads keep their cores busy while the NPU works.
        qputenv("PARAKEET_ENCODER", "npu");
        qputenv("PARAKEET_THREADS", kThreads);
        qputenv("OMP_WAIT_POLICY", "passive");
        QLibrary library(modulePath());
        Module functions;
        functions.open = reinterpret_cast<decltype(functions.open)>(library.resolve("speecher_npu_open"));
        functions.transcribe =
            reinterpret_cast<decltype(functions.transcribe)>(library.resolve("speecher_npu_transcribe"));
        functions.close = reinterpret_cast<decltype(functions.close)>(library.resolve("speecher_npu_close"));
        functions.openDiarizer =
            reinterpret_cast<decltype(functions.openDiarizer)>(library.resolve("speecher_npu_diarizer_open"));
        functions.diarizerStep =
            reinterpret_cast<decltype(functions.diarizerStep)>(library.resolve("speecher_npu_diarizer_step"));
        functions.closeDiarizer =
            reinterpret_cast<decltype(functions.closeDiarizer)>(library.resolve("speecher_npu_diarizer_close"));
        if (!functions.open || !functions.transcribe || !functions.close || !functions.openDiarizer
            || !functions.diarizerStep || !functions.closeDiarizer) {
            functions.error = library.errorString();
        }
        return functions;
    }();
    return loaded;
}

class NpuSession final : public LocalSpeechEngine::Session {
public:
    NpuSession(SpeecherNpu *npu, std::function<bool()> shouldAbort)
        : m_npu(npu)
        , m_shouldAbort(std::move(shouldAbort))
    {
    }

    std::optional<QString> transcribe(const QByteArray &pcm16, const QString &, QString *error) override
    {
        const std::vector<float> pcm = floatPcm(pcm16);
        std::array<char, 512> message{};
        m_text.clear();
        const int result = module().transcribe(
            m_npu, pcm.data(), pcm.size(),
            [](void *self) { return int(static_cast<NpuSession *>(self)->m_shouldAbort()); },
            [](void *self, const char *text) {
                QStringList &parts = static_cast<NpuSession *>(self)->m_text;
                if (*text) {
                    parts.append(QString::fromUtf8(text));
                }
            },
            this, message.data(), message.size());
        if (result < 0) {
            *error = QStringLiteral("The NPU failed: %1.").arg(QString::fromUtf8(message.data()));
        }
        return result > 0 ? std::optional(m_text.join(QLatin1Char(' '))) : std::nullopt;
    }
    std::optional<QString> transcribeTimed(const QByteArray &pcm16, const QString &spokenLanguage,
                                           TranscriptTiming, QList<TranscriptSegment> *, QString *error) override
    {
        return transcribe(pcm16, spokenLanguage, error);
    }
    // It hears whole utterances only.
    bool beginStream(const QString &, QString *) override { return false; }
    bool feed(const QByteArray &, LocalSpeechEngine::StreamText *, QString *) override { return false; }
    std::optional<QString> finalize(QString *) override { return std::nullopt; }

private:
    SpeecherNpu *m_npu;
    std::function<bool()> m_shouldAbort;
    QStringList m_text;
};

class NpuSpeechEngine final : public LocalSpeechEngine {
public:
    ~NpuSpeechEngine() override
    {
        if (m_npu) {
            module().close(m_npu);
        }
    }

    LoadResult load(const QString &modelPath, const LocalRunsOn &, QString *error) override
    {
        if (!module().error.isEmpty()) {
            *error = QStringLiteral("The NPU can't be used: %1.").arg(module().error);
            return LoadResult::Failed;
        }
        // The engine wants the model's small files beside its weights.
        const QDir folder = QFileInfo(modelPath).dir();
        const QDir kernels(kernelFolder());
        for (const QString &name : kernels.entryList({QStringLiteral("*.json")}, QDir::Files)) {
            QFile::remove(folder.filePath(name));
            if (!QFile::copy(kernels.filePath(name), folder.filePath(name))) {
                *error = QStringLiteral("Speecher could not write to %1.").arg(folder.path());
                return LoadResult::Failed;
            }
        }
        std::array<char, 512> message{};
        m_npu = module().open(QFile::encodeName(folder.path()).constData(),
                              QFile::encodeName(kernels.path()).constData(), message.data(), message.size());
        if (!m_npu) {
            *error = QStringLiteral("The NPU can't run this model: %1.").arg(QString::fromUtf8(message.data()));
            return LoadResult::Failed;
        }
        return LoadResult::Loaded;
    }
    bool hasRoomFor(const QString &modelPath, const LocalRunsOn &) const override
    {
        const QList<Device> all = devices();
        const auto cpu = std::ranges::find(all, Device::Type::Cpu, &Device::type);
        return cpu == all.end() || localModelMemoryBytes(QFileInfo(modelPath).size()) <= cpu->memoryFreeBytes;
    }
    QString runsOnDescription() const override { return m_npu ? npuDevice().description : QString(); }
    bool streams() const override { return false; }
    std::unique_ptr<Session> openSession(std::function<bool()> shouldAbort, QString *) override
    {
        return std::make_unique<NpuSession>(m_npu, std::move(shouldAbort));
    }
    std::unique_ptr<SpeakerSession> openSpeakerSession(std::function<bool()>, QString *error) override
    {
        *error = QStringLiteral("This model can't tell speakers apart.");
        return nullptr;
    }

private:
    SpeecherNpu *m_npu = nullptr;
};

} // namespace

bool npuRunsSpeech()
{
#ifdef SPEECHER_WITH_NPU
    static const bool runs = hasRyzenAiNpu() && !modulePath().isEmpty() && !kernelFolder().isEmpty();
    return runs;
#else
    return false;
#endif
}

LocalSpeechEngine::Device npuDevice()
{
    return {{}, QStringLiteral("AMD Ryzen AI NPU"), QStringLiteral("npu"), LocalSpeechEngine::Device::Type::Accelerator};
}

bool isNpuModel(const QString &modelPath)
{
    return QFileInfo(modelPath).suffix() == kNpuFileSuffix;
}

std::unique_ptr<LocalSpeechEngine> createNpuSpeechEngine()
{
    return std::make_unique<NpuSpeechEngine>();
}

NpuDiarizer::~NpuDiarizer()
{
    if (m_diarizer) {
        module().closeDiarizer(m_diarizer);
    }
}

bool NpuDiarizer::load(const QString &modelPath, QString *error)
{
    QString why = module().error;
    if (why.isEmpty()) {
        std::array<char, 512> message{};
        m_diarizer = module().openDiarizer(QFile::encodeName(modelPath).constData(),
                                           QFile::encodeName(matrixKernel()).constData(), message.data(), message.size());
        why = QString::fromUtf8(message.data());
    }
    if (!m_diarizer) {
        *error = QStringLiteral("The NPU can't tell speakers apart: %1.").arg(why);
    }
    return m_diarizer;
}

void NpuDiarizer::attachTo(transcribe_diarize_session *session) const
{
    transcribe_nemotron3_diar_set_step(session, module().diarizerStep, m_diarizer);
}

} // namespace speecher
