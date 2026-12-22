#include "providers/Npu.h"

#include "npu/AmdNpu.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLibrary>

#include <transcribe/nemotron3_diar.h>

#include <algorithm>
#include <array>

#ifdef Q_OS_WIN
#include <windows.h>
#include <cfgmgr32.h>
#endif

namespace speecher {
namespace {

#ifdef SPEECHER_WITH_NPU
constexpr bool kBuiltWithNpu = true;
#else
constexpr bool kBuiltWithNpu = false;
#endif
#ifdef Q_OS_WIN
const QString kModuleName = QStringLiteral("speecher-npu.dll");
#else
const QString kModuleName = QStringLiteral("libspeecher-npu.so");
#endif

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

// The NPU's program for matrix products.
QString matrixKernel()
{
    return installed({QStringLiteral("npu/matrix.xclbin"), QStringLiteral("../share/speecher/npu/matrix.xclbin")});
}

#ifdef Q_OS_WIN

// AMD's XDNA 2 (Ryzen AI 300 and later), with its driver.
bool hasRyzenAiNpu()
{
    constexpr ULONG present = CM_GETIDLIST_FILTER_ENUMERATOR | CM_GETIDLIST_FILTER_PRESENT;
    ULONG length = 0;
    if (CM_Get_Device_ID_List_SizeW(&length, L"PCI", present) != CR_SUCCESS) {
        return false;
    }
    QString devices(qsizetype(length), QChar());
    return CM_Get_Device_ID_ListW(L"PCI", reinterpret_cast<wchar_t *>(devices.data()), length, present) == CR_SUCCESS
        && devices.contains(QStringLiteral("VEN_1022&DEV_17F0"), Qt::CaseInsensitive);
}

#else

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

#endif

struct Module {
    decltype(&speecher_npu_register) registerDevice = nullptr;
    decltype(&speecher_npu_diarizer_open) openDiarizer = nullptr;
    decltype(&speecher_npu_diarizer_step) diarizerStep = nullptr;
    decltype(&speecher_npu_diarizer_close) closeDiarizer = nullptr;
    QString error;
};

const Module &module()
{
    static const Module loaded = [] {
        // OpenMP reads it as it starts. By default its threads keep their cores
        // busy while the NPU works.
        qputenv("OMP_WAIT_POLICY", "passive");
        QLibrary library(modulePath());
        Module functions;
        functions.registerDevice =
            reinterpret_cast<decltype(functions.registerDevice)>(library.resolve("speecher_npu_register"));
        functions.openDiarizer =
            reinterpret_cast<decltype(functions.openDiarizer)>(library.resolve("speecher_npu_diarizer_open"));
        functions.diarizerStep =
            reinterpret_cast<decltype(functions.diarizerStep)>(library.resolve("speecher_npu_diarizer_step"));
        functions.closeDiarizer =
            reinterpret_cast<decltype(functions.closeDiarizer)>(library.resolve("speecher_npu_diarizer_close"));
        if (!functions.registerDevice || !functions.openDiarizer || !functions.diarizerStep || !functions.closeDiarizer) {
            functions.error = library.errorString();
        }
        return functions;
    }();
    return loaded;
}

} // namespace

bool hasNpu()
{
    static const bool has = [] {
        if (!kBuiltWithNpu || !hasRyzenAiNpu() || modulePath().isEmpty() || matrixKernel().isEmpty()) {
            return false;
        }
        if (!module().error.isEmpty()) {
            qWarning().noquote() << QStringLiteral("The NPU can't be used: %1.").arg(module().error);
        }
        return module().error.isEmpty();
    }();
    return has;
}

LocalSpeechEngine::Device npuDevice()
{
    return {{}, QStringLiteral("AMD Ryzen AI NPU"), QStringLiteral("npu"), LocalSpeechEngine::Device::Type::Accelerator};
}

void registerNpu()
{
    module().registerDevice(QFile::encodeName(matrixKernel()).constData());
}

NpuDiarizer::~NpuDiarizer()
{
    if (m_diarizer) {
        module().closeDiarizer(m_diarizer);
    }
}

bool NpuDiarizer::load(const QString &modelPath, QString *error)
{
    std::array<char, 512> message{};
    m_diarizer = module().openDiarizer(modelPath.toUtf8().constData(),
                                       QFile::encodeName(matrixKernel()).constData(), message.data(), message.size());
    if (!m_diarizer) {
        *error = QStringLiteral("The NPU can't tell speakers apart: %1.").arg(QString::fromUtf8(message.data()));
    }
    return m_diarizer;
}

void NpuDiarizer::attachTo(transcribe_diarize_session *session) const
{
    transcribe_nemotron3_diar_set_step(session, module().diarizerStep, m_diarizer);
}

} // namespace speecher
