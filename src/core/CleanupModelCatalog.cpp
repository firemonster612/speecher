#include "core/CleanupModelCatalog.h"

namespace speecher {
namespace {

// ollama.com/library/gemma4:e4b, 2026-12-10: 5.5 GB of Q4_K_M weights with
// the vision projector and draft model Ollama pulls beside them.
const QList<CleanupModel> catalog{
    {QStringLiteral("gemma4:e4b"), QStringLiteral("Gemma 4 E4B"), 6'600'000'000, 81},
};

// Seconds for a 150-word dictation with the model loaded, from
// notes-llm.md's latency table, its 3-4B column. Rows: 8-core Zen 4,
// Radeon 780M, RTX 3060, M1, M3 Pro, M4 Max.
double latencyFor(CleanupHardware hardware)
{
    switch (hardware) {
    case CleanupHardware::Cpu: return 8.4;
    case CleanupHardware::IntegratedGpu: return 5.3;
    case CleanupHardware::DedicatedGpu: return 1.4;
    case CleanupHardware::AppleBase: return 7.8;
    case CleanupHardware::ApplePro: return 3.5;
    case CleanupHardware::AppleMax: break;
    }
    return 1.3;
}

} // namespace

const QList<CleanupModel> &cleanupModelCatalog()
{
    return catalog;
}

CleanupHardware cleanupHardwareFor(const HardwareProfile &hardware)
{
    // Gemma 4 E4B is 6.6 GB before its context, which an 8 GB card still
    // holds; a smaller card spills to system memory and runs at the
    // processor's pace.
    constexpr quint64 largeCleanupModelGpuBytes = quint64(8) << 30;
    switch (hardware.accelerator) {
    case HardwareProfile::Accelerator::Cpu:
        return CleanupHardware::Cpu;
    case HardwareProfile::Accelerator::IntegratedGpu:
        return CleanupHardware::IntegratedGpu;
    case HardwareProfile::Accelerator::DedicatedGpu:
        return hardware.gpuMemoryBytes >= largeCleanupModelGpuBytes ? CleanupHardware::DedicatedGpu
                                                                     : CleanupHardware::Cpu;
    case HardwareProfile::Accelerator::AppleSilicon:
        break;
    }
    if (hardware.chipName.contains(QStringLiteral("Max")) || hardware.chipName.contains(QStringLiteral("Ultra"))) {
        return CleanupHardware::AppleMax;
    }
    return hardware.chipName.contains(QStringLiteral("Pro")) ? CleanupHardware::ApplePro
                                                             : CleanupHardware::AppleBase;
}

double cleanupSeconds(const CleanupModel &model, CleanupHardware hardware)
{
    Q_ASSERT_X(model.ollamaTag == catalog.first().ollamaTag, "cleanupSeconds", qPrintable(model.ollamaTag));
    return latencyFor(hardware);
}

std::optional<CleanupModel> suggestedCleanupModel(CleanupHardware hardware)
{
    const CleanupModel &model = catalog.first();
    return cleanupSeconds(model, hardware) <= 2.0 ? std::optional(model) : std::nullopt;
}

} // namespace speecher
