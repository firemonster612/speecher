#pragma once

#include "core/AppSettings.h"

#include <QString>

#include <optional>

struct ggml_backend_device;

namespace speecher {

// Where a Local Model that isn't transcribe.cpp's runs.
struct LocalSpeechPlace {
    ggml_backend_device *device = nullptr;
    // The NPU takes the products it can from the CPU.
    bool npu = false;
    // As LocalSpeechEngine::runsOnDescription() says it.
    QString description;
};
// Automatic is a graphics card, else the NPU, built-in graphics or the CPU, in
// that order. Nothing, with why in error, where this computer lacks what runsOn
// names.
std::optional<LocalSpeechPlace> localSpeechPlace(const LocalRunsOn &runsOn, QString *error);

// LocalSpeechEngine::hasRoomFor(), for either engine.
bool hasRoomForLocalModel(const QString &modelPath, const LocalRunsOn &runsOn);

} // namespace speecher
