#include "Matrices.h"

#include "Bfp16.h"

// npu_utils.hpp uses it and leaves it out, which MSVC refuses.
#include <array>

#include "npu_utils/npu_utils.hpp"

#include "bfp16_gemm/host/seq_gen.hpp"

#include <algorithm>
#include <cstring>
#include <map>
#include <stdexcept>
#include <tuple>
#include <vector>

namespace speecher::npu {

struct Matrices::Weights {
    int in;
    int out;
    buffer<uint8_t> packed;
};

namespace {

// The program's units: 128 inputs, 1024 outputs and 256 rows.
constexpr int kChunkIn = 128;
constexpr int kBlockOut = 1024;
constexpr int kRoundRows = 256;
// A half of a weight chunk: 64 outputs by 128 inputs, then their biases.
constexpr size_t kWeightHalfBytes = bfp16_gemm::W_HALF_WORDS * 4;
constexpr size_t kWeightHalfBiases = 9216;
constexpr size_t kRowBlockBytes = bfp16_gemm::X_BLOCK_WORDS * 4;
// Blocks of 8 numbers, and how far apart two neighbours of a row lie.
constexpr size_t kBlockBytes = 9;
constexpr size_t kNextBlock = 16 * kBlockBytes;

int roundedUp(int value, int unit)
{
    return (value + unit - 1) / unit * unit;
}

// The most rows one run takes.
int mostRows(int in)
{
    const int chunks = in / kChunkIn;
    const int rounds = chunks > int(bfp16_gemm::KC_SINGLE) ? int(bfp16_gemm::MAX_QUEUE_REPEAT) / chunks : 31;
    return std::min(rounds, int(bfp16_gemm::MAX_ROUNDS)) * kRoundRows;
}

// The layouts are the program's, see its seq_gen.hpp.
void packWeights(uint8_t *to, const float *weight, const float *bias, int in, int out)
{
    const int chunks = in / kChunkIn;
    const std::vector<float> none(size_t(in), 0.0f);
#pragma omp parallel for num_threads(kThreads) schedule(static)
    for (int column = 0; column < roundedUp(out, kBlockOut); ++column) {
        const float *values = column < out ? weight + size_t(column) * in : none.data();
        const uint16_t start = toBf16(bias && column < out ? bias[column] : 0.0f);
        for (int chunk = 0; chunk < chunks; ++chunk) {
            uint8_t *half = to + ((size_t(column / 128) * chunks + chunk) * 2 + (column / 64) % 2) * kWeightHalfBytes;
            uint8_t *block = half + ((column / 16) % 4) * 16 * kNextBlock + ((column / 8) % 2) * 8 * kBlockBytes
                + (column % 8) * kBlockBytes;
            for (int at = 0; at < kChunkIn; at += 16) {
                encodeBlocks(block, block + kNextBlock, values + chunk * kChunkIn + at);
                block += 2 * kNextBlock;
            }
            std::memcpy(half + kWeightHalfBiases + 2 * (column % 64), &start, sizeof start);
        }
    }
}

void packRows(uint8_t *to, const float *x, int rows, int in)
{
    const int chunks = in / kChunkIn;
#pragma omp parallel for num_threads(kThreads) schedule(static)
    for (int row = 0; row < roundedUp(rows, kRoundRows); ++row) {
        for (int chunk = 0; chunk < chunks; ++chunk) {
            uint8_t *block = to + (size_t(row / 16) * chunks + chunk) * kRowBlockBytes + (row % 16) * kBlockBytes;
            for (int at = 0; at < kChunkIn; at += 16) {
                if (row < rows) {
                    encodeBlocks(block, block + kNextBlock, x + size_t(row) * in + chunk * kChunkIn + at);
                } else {
                    std::memset(block, 0, kBlockBytes);
                    std::memset(block + kNextBlock, 0, kBlockBytes);
                }
                block += 2 * kNextBlock;
            }
        }
    }
}

class NpuMatrices final : public Matrices {
public:
    explicit NpuMatrices(const std::string &kernelPath)
        : m_kernel(m_manager.register_xclbin(kernelPath))
    {
        // Without its driver only this throws.
        m_kernel->create_bo_buffer<uint8_t>(64);
    }

    std::shared_ptr<Weights> hold(const float *weight, const float *bias, int in, int out) override
    {
        const auto bytes = bfp16_gemm::w_bytes(uint32_t(roundedUp(out, kBlockOut)), uint32_t(in));
        auto held = std::make_shared<Weights>(in, out, m_kernel->create_bo_buffer<uint8_t>(bytes));
        packWeights(held->packed.data(), weight, bias, in, out);
        held->packed.sync_to_device();
        return held;
    }

    void multiply(Weights &weights, bool gelu, const float *x, int rows, float *y) override
    {
        const int most = mostRows(weights.in);
        for (int from = 0; from < rows; from += most) {
            run(weights, gelu, x + size_t(from) * weights.in, std::min(most, rows - from), y + size_t(from) * weights.out);
        }
    }

private:
    // The program for one shape, and what goes in and out.
    struct Call {
        npu_app app;
        buffer<uint8_t> x;
        buffer<uint16_t> y;
    };

    void run(Weights &weights, bool gelu, const float *x, int rows, float *y)
    {
        const int out = roundedUp(weights.out, kBlockOut);
        Call &call = callFor(weights.in, out, gelu, roundedUp(rows, kRoundRows));
        packRows(call.x.data(), x, rows, weights.in);
        call.x.sync_to_device();
        if (const auto state = call.app.safe_run(call.y, call.x, weights.packed); state != ERT_CMD_STATE_COMPLETED) {
            throw std::runtime_error("a run ended in state " + std::to_string(int(state)));
        }
        call.y.sync_from_device();
#pragma omp parallel for num_threads(kThreads) schedule(static)
        for (int row = 0; row < rows; ++row) {
            fromBf16(y + size_t(row) * weights.out, call.y.data() + size_t(row) * out, size_t(weights.out));
        }
    }

    Call &callFor(int in, int out, bool gelu, int rows)
    {
        const auto known = m_calls.find({in, out, gelu, rows});
        if (known != m_calls.end()) {
            return known->second;
        }
        npu_app app = m_kernel->create_app();
        bfp16_gemm::gen_gemm(app.seq(), {.rounds = uint32_t(rows / kRoundRows),
                                         .kc = uint32_t(in / kChunkIn),
                                         .nb = uint32_t(out / kBlockOut),
                                         .ldy = uint32_t(out),
                                         .act = gelu ? 1u : 0u});
        auto x = app.create_bo_buffer<uint8_t>(bfp16_gemm::x_bytes(uint32_t(rows), uint32_t(in)));
        auto y = app.create_bo_buffer<uint16_t>(size_t(rows) * size_t(out));
        return m_calls.emplace(std::tuple(in, out, gelu, rows), Call{std::move(app), std::move(x), std::move(y)}).first->second;
    }

    hrx::device m_device{0};
    npu_xclbin_manager m_manager{device_npu2, &m_device};
    npu_app_manager *m_kernel;
    std::map<std::tuple<int, int, bool, int>, Call> m_calls;
};

} // namespace

const char *Matrices::npu()
{
    return "AMD Ryzen AI NPU";
}

bool Matrices::takes(int64_t in, int64_t out)
{
    // Rows are written 16 numbers at a time.
    return in % 128 == 0 && (in <= 3072 || in % 512 == 0) && out % 16 == 0;
}

std::shared_ptr<Matrices> Matrices::open(const std::string &kernelPath)
{
    static std::weak_ptr<Matrices> opened;
    std::shared_ptr<Matrices> matrices = opened.lock();
    if (!matrices) {
        opened = matrices = std::make_shared<NpuMatrices>(kernelPath);
    }
    return matrices;
}

} // namespace speecher::npu
