#include "NpuModule.h"

#include "DiarizerNetwork.h"
#include "NpuLock.h"

#include <cstdio>
#include <exception>
#include <memory>
#include <mutex>

struct SpeecherNpuDiarizer {
    std::unique_ptr<speecher::npu::DiarizerNetwork> network;
};

SpeecherNpuDiarizer *speecher_npu_diarizer_open(const char *modelPath, const char *kernelPath, char *error,
                                                size_t errorSize)
{
    const std::lock_guard lock(speecher::npu::npuLock());
    try {
        return new SpeecherNpuDiarizer{speecher::npu::DiarizerNetwork::open(modelPath, kernelPath)};
    } catch (const std::exception &failure) {
        speecher::npu::npuFailed = true;
        std::snprintf(error, errorSize, "%s", failure.what());
        return nullptr;
    }
}

bool speecher_npu_diarizer_step(void *diarizer, const float *mel, int added, const float *previous, int earlier,
                                float *embeddings, float *probabilities)
{
    auto *self = static_cast<SpeecherNpuDiarizer *>(diarizer);
    // For the whole step, as each of its products would otherwise wait for speech.
    const std::lock_guard lock(speecher::npu::npuLock());
    try {
        self->network->step(mel, added, previous, earlier, embeddings, probabilities);
        return true;
    } catch (const std::exception &failure) {
        speecher::npu::npuFailed = true;
        std::fprintf(stderr, "telling speakers apart left the NPU: %s\n", failure.what());
        return false;
    }
}

void speecher_npu_diarizer_close(SpeecherNpuDiarizer *diarizer)
{
    const std::lock_guard lock(speecher::npu::npuLock());
    delete diarizer;
}
