#pragma once

#include "providers/LocalSpeechEngine.h"

namespace speecher {

// Whether this computer has an NPU this build runs speech on.
bool npuRunsSpeech();
// It, as Runs on lists it.
LocalSpeechEngine::Device npuDevice();
// Whether modelPath is a model's file for the NPU (LocalModel::npuFile).
bool isNpuModel(const QString &modelPath);

// A model on the NPU, by the speecher-npu module (npu/AmdNpu.h).
std::unique_ptr<LocalSpeechEngine> createNpuSpeechEngine();

} // namespace speecher
