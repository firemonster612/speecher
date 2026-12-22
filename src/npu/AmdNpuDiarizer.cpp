#include "AmdNpu.h"

#include "Diarizer.h"
#include "NpuLock.h"

#include <ggml.h>
#include <gguf.h>

#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

namespace speecher::npu {
namespace {

class Gguf {
public:
    explicit Gguf(const std::string &path)
        : m_file(std::filesystem::path(reinterpret_cast<const char8_t *>(path.c_str())), std::ios::binary)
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
        : m_matrices(Matrices::open(kernelPath))
    {
        for (int layer = 0; layer < kLayers; ++layer) {
            for (const Product &product : kProducts) {
                const std::vector<float> weight =
                    tensors(layerTensor(layer, product.weight), size_t(product.in) * product.out);
                const std::vector<float> bias =
                    product.bias ? tensors(layerTensor(layer, product.bias), size_t(product.out)) : std::vector<float>();
                m_weights.push_back(
                    m_matrices->hold(weight.data(), product.bias ? bias.data() : nullptr, product.in, product.out));
            }
        }
    }

    void run(int layer, ProductKind kind, const float *x, int rows, float *y)
    {
        m_matrices->multiply(*m_weights[size_t(layer) * std::size(kProducts) + kind], kProducts[kind].gelu, x, rows, y);
    }

private:
    std::shared_ptr<Matrices> m_matrices;
    // By layer, then product.
    std::vector<std::shared_ptr<Matrices::Weights>> m_weights;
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
