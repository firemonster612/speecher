#include "AmdNpu.h"

#include "NpuLock.h"

#include "npu_utils/npu_utils.hpp"

#include "models/parakeet_tdt/parakeet_tdt_npu.hpp"

#include <exception>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>

struct SpeecherNpu {
    hrx::device device{0};
    npu_xclbin_manager manager{device_npu2, &device};
    std::unique_ptr<parakeet_tdt_npu> engine;
};

namespace {

void say(const char *message, char *error, size_t errorSize)
{
    std::snprintf(error, errorSize, "%s", message);
}

} // namespace

SpeecherNpu *speecher_npu_open(const char *modelDir, const char *kernelDir, char *error, size_t errorSize)
{
    const std::lock_guard lock(speecher::npu::npuLock());
    try {
        auto npu = std::make_unique<SpeecherNpu>();
        npu->engine = std::make_unique<parakeet_tdt_npu>(&npu->manager, modelDir, kernelDir);
        std::string why;
        if (npu->engine->encoder(&why) != "npu") {
            throw std::runtime_error(why);
        }
        return npu.release();
    } catch (const std::exception &failure) {
        say(failure.what(), error, errorSize);
        return nullptr;
    }
}

int speecher_npu_transcribe(SpeecherNpu *npu, const float *pcm, size_t samples, int (*aborted)(void *context),
                            void (*text)(void *context, const char *utf8), void *context, char *error, size_t errorSize)
{
    const std::lock_guard lock(speecher::npu::npuLock());
    try {
        bool stopped = false;
        npu->engine->transcribe(
            pcm, samples, {.timestamps = false},
            [&](const parakeet_tdt_npu::chunk &chunk) { text(context, chunk.text.c_str()); },
            [&] { return stopped = stopped || aborted(context) != 0; });
        return stopped ? 0 : 1;
    } catch (const std::exception &failure) {
        say(failure.what(), error, errorSize);
        return -1;
    }
}

void speecher_npu_close(SpeecherNpu *npu)
{
    const std::lock_guard lock(speecher::npu::npuLock());
    delete npu;
}
