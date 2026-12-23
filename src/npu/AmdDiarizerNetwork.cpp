#include "AmdDiarizer.h"
#include "Gguf.h"

#include <iterator>
#include <memory>
#include <string>
#include <vector>

namespace speecher::npu {
namespace {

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

class AmdDiarizerNetwork final : public DiarizerNetwork {
public:
    AmdDiarizerNetwork(const std::string &kernelPath, const Tensors &tensors)
        : m_products(kernelPath, tensors)
        , m_network(tensors, [this](int layer, ProductKind kind, const float *x, int rows, float *y) {
            m_products.run(layer, kind, x, rows, y);
        })
    {
    }

    void step(const float *mel, int added, const float *previous, int earlier, float *embeddings,
              float *probabilities) override
    {
        m_network.step(mel, added, previous, earlier, embeddings, probabilities);
    }

private:
    Products m_products;
    Diarizer m_network;
};

} // namespace

std::unique_ptr<DiarizerNetwork> DiarizerNetwork::open(const std::string &modelPath, const std::string &kernelPath)
{
    Gguf model(modelPath);
    return std::make_unique<AmdDiarizerNetwork>(
        kernelPath, [&model](const std::string &name, size_t count) { return model.tensor(name, count); });
}

} // namespace speecher::npu
