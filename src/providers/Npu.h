#pragma once

#include "providers/LocalSpeechEngine.h"

struct SpeecherNpuDiarizer;
struct transcribe_diarize_session;

namespace speecher {

// Whether this computer has an NPU this build runs models on, and it hasn't
// failed since Speecher started.
bool hasNpu();
// It, as Runs on lists it.
LocalSpeechEngine::Device npuDevice();
// The memory its own copy of a model's weights takes, in sizes of the model's
// file: about a byte a weight on AMD's, two on Intel's. None on a Mac's, which
// runs a small model of its own.
int npuCopies();
// Has transcribe.cpp use it as a helper of the CPU, by the NPU's module
// (npu/NpuModule.h). Once, after its own backends. A Mac's only runs NpuDiarizer.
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
