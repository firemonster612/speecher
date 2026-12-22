#pragma once

#include <stddef.h>

// Models on an NPU: a module for each vendor's, because they need a runtime
// and processor instructions only such a computer can use. Speecher loads the
// one whose NPU it finds. Every call blocks.
#ifdef _WIN32
#define SPEECHER_NPU_API __declspec(dllexport)
#else
#define SPEECHER_NPU_API
#endif

extern "C" {

// Whether the NPU's driver is installed and works. False with error saying why
// not. kernelPath is AMD's program for matrix products; Intel's module has no
// use for it.
SPEECHER_NPU_API bool speecher_npu_ready(const char *kernelPath, char *error, size_t errorSize);

// Whether it has failed since. Then it gets no more work.
SPEECHER_NPU_API bool speecher_npu_failed();

// Has ggml give the NPU a model's large matrix products, wherever a model may
// use helpers of the CPU.
SPEECHER_NPU_API void speecher_npu_register(const char *kernelPath);

// Nemotron 3 Diarization's network, for transcribe.cpp to run its steps with.
typedef struct SpeecherNpuDiarizer SpeecherNpuDiarizer;

// modelPath is the model's GGUF, in UTF-8, and kernelPath as above. Null, with
// error saying why, where the model can't run on the NPU.
SPEECHER_NPU_API SpeecherNpuDiarizer *speecher_npu_diarizer_open(const char *modelPath, const char *kernelPath,
                                                                 char *error, size_t errorSize);

// A transcribe_nemotron3_diar_step.
SPEECHER_NPU_API bool speecher_npu_diarizer_step(void *diarizer, const float *mel, int added, const float *previous,
                                                 int earlier, float *embeddings, float *probabilities);

SPEECHER_NPU_API void speecher_npu_diarizer_close(SpeecherNpuDiarizer *diarizer);
}
