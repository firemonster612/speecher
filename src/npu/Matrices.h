#pragma once

#include <memory>
#include <string>

// Matrix products on the NPU: y = x * weight + bias.
namespace speecher::npu {

// The helpers on the CPU that move numbers in and out.
constexpr int kThreads = 3;

class Matrices {
public:
    // A weight and its bias, in the NPU's memory.
    struct Weights;

    // Throws where the NPU can't run the program at kernelPath.
    static std::shared_ptr<Matrices> open(const std::string &kernelPath);
    virtual ~Matrices() = default;

    // Whether the program multiplies rows of in numbers.
    static bool takes(int64_t in) { return in % 128 == 0 && (in <= 3072 || in % 512 == 0); }

    // weight has out rows of in numbers; a null bias is none.
    virtual std::shared_ptr<Weights> hold(const float *weight, const float *bias, int in, int out) = 0;
    // x and y are rows without gaps. Held under npuLock.
    virtual void multiply(Weights &weights, bool gelu, const float *x, int rows, float *y) = 0;
};

} // namespace speecher::npu
