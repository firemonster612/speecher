#include "AmdNpu.h"

#include "Bfp16.h"
#include "Diarizer.h"
#include "NpuLock.h"

#include "npu_utils/npu_utils.hpp"

#include "bfp16_gemm/host/seq_gen.hpp"

#include <ggml.h>
#include <gguf.h>

#include <array>
#include <cstdio>
#include <cstring>
#include <exception>
#include <fstream>
#include <map>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

namespace speecher::npu {
namespace {

// The matrix program's units: 128 inputs, 1024 outputs and 256 rows.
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

class Gguf {
public:
    explicit Gguf(const std::string &path)
        : m_file(path, std::ios::binary)
        , m_gguf(gguf_init_from_file(path.c_str(), {.no_alloc = true, .ctx = &m_context}))
    {
        if (!m_gguf || !m_file) {
            throw std::runtime_error("the model file can't be read");
        }
    }
    ~Gguf()
    {
        gguf_free(m_gguf);
        ggml_free(m_context);
    }
    Gguf(const Gguf &) = delete;
    Gguf &operator=(const Gguf &) = delete;

    std::vector<float> tensor(const std::string &name, size_t count)
    {
        const ggml_tensor *tensor = ggml_get_tensor(m_context, name.c_str());
        if (!tensor || size_t(ggml_nelements(tensor)) != count) {
            throw std::runtime_error("the model file has no " + name);
        }
        std::vector<char> raw(ggml_nbytes(tensor));
        m_file.seekg(std::streamoff(gguf_get_data_offset(m_gguf)
                                    + gguf_get_tensor_offset(m_gguf, gguf_find_tensor(m_gguf, name.c_str()))));
        if (!m_file.read(raw.data(), std::streamsize(raw.size()))) {
            throw std::runtime_error("the model file is cut short");
        }
        std::vector<float> values(count);
        if (tensor->type == GGML_TYPE_F32) {
            std::memcpy(values.data(), raw.data(), raw.size());
        } else {
            ggml_get_type_traits(tensor->type)->to_float(raw.data(), values.data(), int64_t(count));
        }
        return values;
    }

private:
    std::ifstream m_file;
    ggml_context *m_context = nullptr;
    gguf_context *m_gguf;
};

// The transformer layers' matrix products on the NPU.
class Products {
public:
    Products(const std::string &kernelPath, const Tensors &tensors)
        : m_kernel(m_manager.register_xclbin(kernelPath))
    {
        for (int layer = 0; layer < kLayers; ++layer) {
            for (const Product &product : kProducts) {
                const std::vector<float> weight =
                    tensors(layerTensor(layer, product.weight), size_t(product.in) * product.out);
                const std::vector<float> bias = product.bias
                    ? tensors(layerTensor(layer, product.bias), size_t(product.out))
                    : std::vector<float>(size_t(product.out));
                const int out = roundedUp(product.out, kBlockOut);
                m_weights.push_back(
                    m_kernel->create_bo_buffer<uint8_t>(bfp16_gemm::w_bytes(uint32_t(out), uint32_t(product.in))));
                packWeights(m_weights.back().data(), weight, bias, product.in, product.out, out);
                m_weights.back().sync_to_device();
            }
        }
    }

    void run(int layer, ProductKind kind, const float *x, int rows, float *y)
    {
        const Product &product = kProducts[kind];
        Call &call = callFor(kind, roundedUp(rows, kRoundRows));
        packRows(call.x.data(), x, rows, call.rows, product.in);
        call.x.sync_to_device();
        auto &weights = m_weights[size_t(layer) * std::size(kProducts) + kind];
        if (const auto state = call.app.safe_run(call.y, call.x, weights); state != ERT_CMD_STATE_COMPLETED) {
            throw std::runtime_error("a run ended in state " + std::to_string(int(state)));
        }
        call.y.sync_from_device();
        const int out = roundedUp(product.out, kBlockOut);
#pragma omp parallel for num_threads(kThreads) schedule(static)
        for (int row = 0; row < rows; ++row) {
            fromBf16(y + size_t(row) * product.out, call.y.data() + size_t(row) * out, size_t(product.out));
        }
    }

private:
    // One product's program for a number of rows, and what goes in and out.
    struct Call {
        npu_app app;
        buffer<uint8_t> x;
        buffer<uint16_t> y;
        int rows;
    };

    Call &callFor(ProductKind kind, int rows)
    {
        const auto known = m_calls.find({kind, rows});
        if (known != m_calls.end()) {
            return known->second;
        }
        const Product &product = kProducts[kind];
        const uint32_t out = uint32_t(roundedUp(product.out, kBlockOut));
        npu_app app = m_kernel->create_app();
        bfp16_gemm::gen_gemm(app.seq(), {.rounds = uint32_t(rows / kRoundRows),
                                         .kc = uint32_t(product.in / kChunkIn),
                                         .nb = out / kBlockOut,
                                         .ldy = out,
                                         .act = product.gelu ? 1u : 0u});
        auto x = app.create_bo_buffer<uint8_t>(bfp16_gemm::x_bytes(uint32_t(rows), uint32_t(product.in)));
        auto y = app.create_bo_buffer<uint16_t>(size_t(rows) * out);
        return m_calls.emplace(std::pair(kind, rows), Call{std::move(app), std::move(x), std::move(y), rows}).first->second;
    }

    // The layouts are the matrix program's, see its seq_gen.hpp.
    static void packWeights(uint8_t *to, const std::vector<float> &weight, const std::vector<float> &bias, int in,
                            int out, int paddedOut)
    {
        const int chunks = in / kChunkIn;
#pragma omp parallel for num_threads(kThreads) schedule(static)
        for (int column = 0; column < paddedOut; ++column) {
            const std::vector<float> none(size_t(in), 0.0f);
            const float *values = column < out ? &weight[size_t(column) * in] : none.data();
            const uint16_t start = toBf16(column < out ? bias[size_t(column)] : 0.0f);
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

    static void packRows(uint8_t *to, const float *x, int rows, int paddedRows, int in)
    {
        const int chunks = in / kChunkIn;
#pragma omp parallel for num_threads(kThreads) schedule(static)
        for (int row = 0; row < paddedRows; ++row) {
            for (int chunk = 0; chunk < chunks; ++chunk) {
                uint8_t *block =
                    to + (size_t(row / 16) * chunks + chunk) * kRowBlockBytes + (row % 16) * kBlockBytes;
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

    hrx::device m_device{0};
    npu_xclbin_manager m_manager{device_npu2, &m_device};
    npu_app_manager *m_kernel;
    // By layer, then product.
    std::vector<buffer<uint8_t>> m_weights;
    std::map<std::pair<ProductKind, int>, Call> m_calls;
};

} // namespace
} // namespace speecher::npu

struct SpeecherNpuDiarizer {
    SpeecherNpuDiarizer(const char *kernelPath, const speecher::npu::Tensors &tensors)
        : products(kernelPath, tensors)
        , network(tensors, [this](int layer, speecher::npu::ProductKind kind, const float *x, int rows, float *y) {
            products.run(layer, kind, x, rows, y);
        })
    {
    }

    speecher::npu::Products products;
    speecher::npu::Diarizer network;
};

SpeecherNpuDiarizer *speecher_npu_diarizer_open(const char *modelPath, const char *kernelPath, char *error,
                                                size_t errorSize)
{
    const std::lock_guard lock(speecher::npu::npuLock());
    try {
        speecher::npu::Gguf model(modelPath);
        return new SpeecherNpuDiarizer(
            kernelPath, [&model](const std::string &name, size_t count) { return model.tensor(name, count); });
    } catch (const std::exception &failure) {
        std::snprintf(error, errorSize, "%s", failure.what());
        return nullptr;
    }
}

bool speecher_npu_diarizer_step(void *diarizer, const float *mel, int added, const float *previous, int earlier,
                                float *embeddings, float *probabilities)
{
    auto *self = static_cast<SpeecherNpuDiarizer *>(diarizer);
    // For the whole step, as each of its products would otherwise wait for speech.
    const std::lock_guard lock(speecher::npu::npuLock());
    try {
        self->network.step(mel, added, previous, earlier, embeddings, probabilities);
        return true;
    } catch (const std::exception &failure) {
        std::fprintf(stderr, "telling speakers apart left the NPU: %s\n", failure.what());
        return false;
    }
}

void speecher_npu_diarizer_close(SpeecherNpuDiarizer *diarizer)
{
    const std::lock_guard lock(speecher::npu::npuLock());
    delete diarizer;
}
