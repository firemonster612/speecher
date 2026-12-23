#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

struct ggml_backend_device;

namespace speecher {

// FLARE Large (Zhang et al., arXiv 2610.19559), which reads English from a
// speaker's lips, on ggml: whatever transcribe.cpp runs on, this does too.
// Every call blocks and throws std::runtime_error where the device fails.
class LipNetwork {
public:
    // A crop is this many grey pixels square.
    static constexpr int kCropSide = 96;
    static constexpr int kCropBytes = kCropSide * kCropSide;
    static constexpr int kFramesPerSecond = 25;
    // The frames on either side that a frame's features depend on.
    static constexpr int kContext = 2;
    // The mean and spread of the crops it was trained on, of 1.
    static constexpr float kPixelMean = 0.421f;
    static constexpr float kPixelDeviation = 0.165f;
    // Numbers in one frame's features.
    static constexpr int kFeatures = 2 * 768;

    // device holds the weights and does the work; accelerators has the CPU's
    // helpers, such as an NPU, take what they can.
    static std::unique_ptr<LipNetwork> load(const std::string &path, ggml_backend_device *device, bool accelerators);
    virtual ~LipNetwork() = default;

    // Each frame's features. A frame is its mouth's crop, then its face's.
    // The first and last kContext frames see nothing past the ends. Empty once
    // shouldAbort says so, which it is asked now and then.
    virtual std::vector<float> look(const uint8_t *frames, int count, const std::function<bool()> &shouldAbort) = 0;
    // The words in count frames' features, lower case and unpunctuated. A
    // wider beam makes fewer mistakes and takes longer. Empty once shouldAbort
    // says so, which it is asked between words.
    virtual std::string read(const float *features, int count, int beam, const std::function<bool()> &shouldAbort) = 0;
};

} // namespace speecher
