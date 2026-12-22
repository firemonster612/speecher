#include "providers/HardwareProbe.h"

#include "providers/NpuSpeechEngine.h"

#include <QThread>

namespace speecher {
namespace {

using Device = LocalSpeechEngine::Device;

} // namespace

HardwareSummary probeHardware()
{
    HardwareSummary summary;
    summary.cpuThreads = QThread::idealThreadCount();
    const Device *dedicated = nullptr;
    bool integrated = false;
    const QList<Device> devices = LocalSpeechEngine::devices();
    for (const Device &device : devices) {
        switch (device.type) {
        case Device::Type::Cpu:
            // Windows pads the processor brand string with spaces.
            summary.profile.chipName = device.description.simplified();
            summary.profile.systemRamBytes = device.memoryTotalBytes;
            summary.profile.availableRamBytes = device.memoryFreeBytes;
            break;
        case Device::Type::Gpu:
            summary.gpus.append(device);
            if (!dedicated || device.memoryTotalBytes > dedicated->memoryTotalBytes) {
                dedicated = &device;
            }
            break;
        case Device::Type::IntegratedGpu:
            summary.gpus.append(device);
            integrated = true;
            break;
        case Device::Type::Accelerator:
            break;
        }
    }
    if (npuRunsSpeech()) {
        summary.gpus.append(npuDevice());
    }
    if (dedicated) {
        // Metal is only built for Apple Silicon, whose GPU shares system RAM.
        summary.profile.accelerator = dedicated->kind == QStringLiteral("metal")
            ? HardwareProfile::Accelerator::AppleSilicon
            : HardwareProfile::Accelerator::DedicatedGpu;
        summary.profile.gpuMemoryBytes = dedicated->memoryTotalBytes;
    } else if (integrated) {
        summary.profile.accelerator = HardwareProfile::Accelerator::IntegratedGpu;
    }
    return summary;
}

} // namespace speecher
