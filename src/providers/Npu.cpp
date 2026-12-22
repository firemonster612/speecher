#include "providers/Npu.h"

#include "npu/NpuModule.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLibrary>

#include <transcribe/nemotron3_diar.h>

#include <algorithm>
#include <array>
#include <iterator>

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

// An NPU this build has a module for.
struct Npu {
    QString name;
    QString module;
    // As in a PCI id.
    QString vendor;
    QStringList devices;
    // As npuCopies has it.
    int copies;
    // The module runs matrixKernel().
    bool runsKernel;
};
const Npu kNpus[] = {
    // XDNA 2, of Ryzen AI 300 and later.
    {QStringLiteral("AMD Ryzen AI NPU"), QStringLiteral("speecher-npu"), QStringLiteral("1022"), {QStringLiteral("17f0")}, 1,
     true},
    // Meteor Lake, Arrow Lake, Lunar Lake, Panther Lake, Wildcat Lake and Nova Lake.
    {QStringLiteral("Intel Core Ultra NPU"), QStringLiteral("speecher-npu-intel"), QStringLiteral("8086"),
     {QStringLiteral("7d1d"), QStringLiteral("ad1d"), QStringLiteral("643e"), QStringLiteral("b03e"), QStringLiteral("fd3e"),
      QStringLiteral("d71d")}, 2, false},
};

#ifdef Q_OS_WIN

// With a driver or without.
bool isHere(const Npu &npu)
{
    constexpr ULONG present = CM_GETIDLIST_FILTER_ENUMERATOR | CM_GETIDLIST_FILTER_PRESENT;
    ULONG length = 0;
    if (CM_Get_Device_ID_List_SizeW(&length, L"PCI", present) != CR_SUCCESS) {
        return false;
    }
    QString found(static_cast<qsizetype>(length), u'\0');
    return CM_Get_Device_ID_ListW(L"PCI", reinterpret_cast<wchar_t *>(found.data()), length, present) == CR_SUCCESS
        && std::ranges::any_of(npu.devices, [&](const QString &device) {
               return found.contains(QStringLiteral("VEN_%1&DEV_%2").arg(npu.vendor, device), Qt::CaseInsensitive);
           });
}

#else

QString fileText(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QString::fromLatin1(file.readAll().trimmed()) : QString();
}

// And this person may use it.
bool isHere(const Npu &npu)
{
    const QDir accelerators(QStringLiteral("/sys/class/accel"));
    return std::ranges::any_of(accelerators.entryList({QStringLiteral("accel*")}), [&](const QString &name) {
        const QFileInfo node(QStringLiteral("/dev/accel/") + name);
        return fileText(accelerators.filePath(name + QStringLiteral("/device/vendor"))) == QStringLiteral("0x") + npu.vendor
            && npu.devices.contains(fileText(accelerators.filePath(name + QStringLiteral("/device/device"))).mid(2))
            && node.isReadable() && node.isWritable();
    });
}

#endif

// This computer's, or null.
const Npu *presentNpu()
{
    static const Npu *present = [] {
        const auto found = std::ranges::find_if(kNpus, isHere);
        return found == std::end(kNpus) ? nullptr : &*found;
    }();
    return present;
}

// Beside the program in a build tree, else where the package installs it.
QString installed(const QStringList &places)
{
    const QDir program(QCoreApplication::applicationDirPath());
    const auto found = std::ranges::find_if(places, [&program](const QString &place) { return program.exists(place); });
    return found == places.end() ? QString() : program.absoluteFilePath(*found);
}

QString modulePath(const Npu &npu)
{
#ifdef Q_OS_WIN
    const QString file = npu.module + QStringLiteral(".dll");
#else
    const QString file = QStringLiteral("lib%1.so").arg(npu.module);
#endif
    return installed({file, QStringLiteral("../lib/speecher/") + file, QStringLiteral("../lib64/speecher/") + file});
}

// AMD's program for matrix products.
QString matrixKernel()
{
    return installed({QStringLiteral("npu/matrix.xclbin"), QStringLiteral("../share/speecher/npu/matrix.xclbin")});
}

struct Module {
    decltype(&speecher_npu_failed) failed = nullptr;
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
        QLibrary library(modulePath(*presentNpu()));
        Module functions;
        functions.failed = reinterpret_cast<decltype(functions.failed)>(library.resolve("speecher_npu_failed"));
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
            return functions;
        }
        // The driver may be missing or too old.
        const auto ready = reinterpret_cast<decltype(&speecher_npu_ready)>(library.resolve("speecher_npu_ready"));
        if (std::array<char, 512> why{}; !ready(QFile::encodeName(matrixKernel()).constData(), why.data(), why.size())) {
            functions.error = QString::fromUtf8(why.data());
        }
        return functions;
    }();
    return loaded;
}

} // namespace

bool hasNpu()
{
    static const bool has = [] {
        const Npu *npu = presentNpu();
        if (!kBuiltWithNpu || !npu || modulePath(*npu).isEmpty() || (npu->runsKernel && matrixKernel().isEmpty())) {
            return false;
        }
        if (!module().error.isEmpty()) {
            qWarning().noquote() << QStringLiteral("The NPU can't be used: %1.").arg(module().error);
        }
        return module().error.isEmpty();
    }();
    return has && !module().failed();
}

LocalSpeechEngine::Device npuDevice()
{
    return {{}, presentNpu()->name, QStringLiteral("npu"), LocalSpeechEngine::Device::Type::Accelerator};
}

int npuCopies()
{
    return presentNpu()->copies;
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
