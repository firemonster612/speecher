#pragma once

#include <memory>
#include <string>

namespace speecher::npu {

constexpr int kWidth = 512;
constexpr int kHeads = 8;
constexpr int kHeadWidth = kWidth / kHeads;
constexpr int kHidden = 2048;
constexpr int kLayers = 31;
constexpr int kStackedMel = 1024;
constexpr int kHeadSize = 192;
constexpr int kUpsampling = 8;
constexpr int kSpeakers = 8;

inline std::string layerTensor(int layer, const char *name)
{
    return "enc.blocks." + std::to_string(layer) + "." + name;
}

// Nemotron 3 Diarization's network on the NPU.
class DiarizerNetwork {
public:
    // Throws where the NPU can't run the model, whose path is in UTF-8.
    static std::unique_ptr<DiarizerNetwork> open(const std::string &modelPath, const std::string &kernelPath);
    virtual ~DiarizerNetwork() = default;

    // mel: added rows of 8 mel frames each. previous: earlier rows' embeddings.
    // embeddings gets the added rows', probabilities every speaker's for each of
    // the 8 output frames of all rows. Held under npuLock.
    virtual void step(const float *mel, int added, const float *previous, int earlier, float *embeddings,
                      float *probabilities) = 0;
};

} // namespace speecher::npu
