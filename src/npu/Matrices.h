#pragma once

#include <cstdint>
#include <memory>
#include <string>

// Matrix products on the NPU: y = x * weight + bias.
namespace speecher::npu {

// The CPU threads that move numbers in and out of AMD's NPU.
constexpr int kThreads = 3;

class Matrices {
public:
    // A weight and its bias, in the NPU's memory.
    struct Weights;

    // Throws where the NPU can't be used. kernelPath is AMD's program.
    static std::shared_ptr<Matrices> open(const std::string &kernelPath);
    virtual ~Matrices() = default;

    // The NPU's name.
    static const char *npu();
    // Whether the NPU multiplies rows of in numbers into rows of out.
    static bool takes(int64_t in, int64_t out);

    // weight has out rows of in numbers; a null bias is none. A bias and gelu
    // are for AMD's diarizer: Intel's Matrices has neither.
    virtual std::shared_ptr<Weights> hold(const float *weight, const float *bias, int in, int out) = 0;
    // x and y are rows without gaps. Held under npuLock.
    virtual void multiply(Weights &weights, bool gelu, const float *x, int rows, float *y) = 0;
};

} // namespace speecher::npu
