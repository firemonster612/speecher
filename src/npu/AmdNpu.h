#pragma once

#include <stddef.h>

// Parakeet TDT on an AMD Ryzen AI NPU, by FastFlowLM's engine: a module of its
// own, because the engine needs AVX-512 and a runtime only such a computer can
// use. Speecher loads it where it finds that NPU. Every call blocks.
extern "C" {

typedef struct SpeecherNpu SpeecherNpu;

// modelDir holds model.safetensors, config.json, processor_config.json and
// tokenizer.json, and kernelDir the NPU's programs. Null, with error saying
// why, where the model can't run on the NPU.
SpeecherNpu *speecher_npu_open(const char *modelDir, const char *kernelDir, char *error, size_t errorSize);

// Hears pcm, 16 kHz mono in [-1, 1], and calls text with each part of its
// words in order. aborted is polled. 1 once done, 0 when aborted, -1 with error.
int speecher_npu_transcribe(SpeecherNpu *npu, const float *pcm, size_t samples, int (*aborted)(void *context),
                            void (*text)(void *context, const char *utf8), void *context, char *error,
                            size_t errorSize);

void speecher_npu_close(SpeecherNpu *npu);
}
