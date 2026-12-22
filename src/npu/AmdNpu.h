#pragma once

#include <stddef.h>

// Models on an AMD Ryzen AI NPU: a module of its own, because they need AVX-512
// and a runtime only such a computer can use. Speecher loads it where it finds
// that NPU. Every call blocks.
extern "C" {

// Parakeet TDT, by FastFlowLM's engine.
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

// Nemotron 3 Diarization's network, for transcribe.cpp to run its steps with.
typedef struct SpeecherNpuDiarizer SpeecherNpuDiarizer;

// modelPath is the model's GGUF, and kernelPath the NPU's program for matrix
// products. Null, with error saying why, where the model can't run on the NPU.
SpeecherNpuDiarizer *speecher_npu_diarizer_open(const char *modelPath, const char *kernelPath, char *error,
                                                size_t errorSize);

// A transcribe_nemotron3_diar_step.
bool speecher_npu_diarizer_step(void *diarizer, const float *mel, int added, const float *previous, int earlier,
                                float *embeddings, float *probabilities);

void speecher_npu_diarizer_close(SpeecherNpuDiarizer *diarizer);
}
