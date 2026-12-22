#pragma once

#include "providers/LocalSpeechEngine.h"

struct SpeecherNpuDiarizer;
struct transcribe_diarize_session;

namespace speecher {

// Whether this computer has an NPU this build runs models on.
bool hasNpu();
// It, as Runs on lists it.
LocalSpeechEngine::Device npuDevice();
// Has transcribe.cpp use it as a helper of the CPU, by the speecher-npu module
// (npu/AmdNpu.h). Once, after its own backends.
void registerNpu();

// The diarization model's network on the NPU, for the sessions of the model
// that transcribe.cpp loaded from the same file.
class NpuDiarizer {
public:
    NpuDiarizer() = default;
    ~NpuDiarizer();
    NpuDiarizer(const NpuDiarizer &) = delete;
    NpuDiarizer &operator=(const NpuDiarizer &) = delete;

    bool load(const QString &modelPath, QString *error);
    void attachTo(transcribe_diarize_session *session) const;

private:
    SpeecherNpuDiarizer *m_diarizer = nullptr;
};

} // namespace speecher
