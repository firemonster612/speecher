#include "DiarizerNetwork.h"

#include "Gguf.h"
#include "IntelNpu.h"

#include <openvino/opsets/opset13.hpp>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

namespace speecher::npu {
namespace {

namespace op = ov::opset13;
using Value = ov::Output<ov::Node>;

// The rows one compiled network takes.
struct Size {
    int earlier;
    int added;
};
// transcribe.cpp's presets for a live call and for afterwards: the most of the
// speaker cache and the FIFO, then a chunk with what follows it.
constexpr Size kSizes[] = {{264 + 264, 9 + 4}, {264 + 40, 340 + 40}};

// One step as transcribe.cpp's build_step_graph has it, at a fixed size. The
// earlier rows end where the added ones start, as attention only knows how far
// apart two rows are, and `present` is 0 for the rows on either side of them.
class Graph {
public:
    Graph(Gguf &file, Size size)
        : m_file(file)
        , m_rows(size.earlier + size.added)
    {
        const auto mel = input({1, size_t(size.added), kStackedMel});
        const auto previous = input({1, size_t(size.earlier), kWidth});
        const auto present = input({1, size_t(m_rows), 1});
        rotary();
        // Added to a row's scores: nothing, or so little that it gets no attention.
        m_hidden = multiply(subtract(shaped(present, {1, 1, 1, m_rows}), number(1)), number(10000));

        const Value embeddings = product(mel, "enc.pre_encode.proj", kStackedMel, kWidth, false);
        Value x = norm(join({previous, embeddings}, 1), "enc.embed.norm");
        for (int layer = 0; layer < kLayers; ++layer) {
            x = add(x, attention(norm(x, layerTensor(layer, "norm_1")), layer));
            const Value wide = product(norm(x, layerTensor(layer, "norm_2")), layerTensor(layer, "ff.in"), kWidth, kHidden);
            x = add(x, product(std::make_shared<op::Gelu>(wide), layerTensor(layer, "ff.out"), kHidden, kWidth));
        }
        // The convolution below looks at a row's neighbours, and past the ends at zeros.
        const Value narrow =
            multiply(product(norm(x, "enc.final_norm"), "diar.encoder_proj", kWidth, kHeadSize), present);
        const Value probabilities = std::make_shared<op::Sigmoid>(speakers(narrow));
        m_model = std::make_shared<ov::Model>(ov::OutputVector{embeddings, probabilities}, m_inputs);
    }

    const std::shared_ptr<ov::Model> &model() const { return m_model; }

private:
    std::shared_ptr<op::Parameter> input(const ov::Shape &shape)
    {
        return m_inputs.emplace_back(std::make_shared<op::Parameter>(ov::element::f32, shape));
    }

    static Value number(float value) { return op::Constant::create(ov::element::f32, {}, {value}); }
    static Value add(const Value &a, const Value &b) { return std::make_shared<op::Add>(a, b); }
    static Value subtract(const Value &a, const Value &b) { return std::make_shared<op::Subtract>(a, b); }
    static Value multiply(const Value &a, const Value &b) { return std::make_shared<op::Multiply>(a, b); }
    static Value join(const ov::OutputVector &parts, int axis) { return std::make_shared<op::Concat>(parts, axis); }
    static Value shaped(const Value &x, const std::vector<int> &shape)
    {
        return std::make_shared<op::Reshape>(x, op::Constant::create(ov::element::i32, {shape.size()}, shape), false);
    }
    static Value ordered(const Value &x, const std::vector<int> &order)
    {
        return std::make_shared<op::Transpose>(x, op::Constant::create(ov::element::i32, {order.size()}, order));
    }
    static ov::OutputVector split(const Value &x, int axis, size_t parts)
    {
        return std::make_shared<op::Split>(x, op::Constant::create(ov::element::i32, {}, {axis}), parts)->outputs();
    }

    // In the NPU's own precision, which halves what the driver keeps.
    Value tensor(const std::string &name, const ov::Shape &shape)
    {
        const std::vector<float> values = m_file.tensor(name, ov::shape_size(shape));
        return std::make_shared<op::Convert>(op::Constant::create(ov::element::f16, shape, values), ov::element::f32);
    }

    Value product(const Value &x, const std::string &name, int in, int out, bool bias = true)
    {
        const Value y = std::make_shared<op::MatMul>(x, tensor(name + ".weight", {size_t(out), size_t(in)}), false, true);
        return bias ? add(y, tensor(name + ".bias", {size_t(out)})) : y;
    }

    Value norm(const Value &x, const std::string &name)
    {
        const auto normal = std::make_shared<op::MVN>(x, op::Constant::create(ov::element::i32, {1}, {-1}), true, 1e-5f,
                                                      ov::op::MVNEpsMode::INSIDE_SQRT);
        return add(multiply(normal, tensor(name + ".weight", {kWidth})), tensor(name + ".bias", {kWidth}));
    }

    void rotary()
    {
        constexpr int half = kHeadWidth / 2;
        std::vector<float> cosines;
        std::vector<float> sines;
        for (int row = 0; row < m_rows; ++row) {
            for (int i = 0; i < half; ++i) {
                const double angle = row * std::pow(10000.0, -2.0 * i / kHeadWidth);
                cosines.push_back(float(std::cos(angle)));
                sines.push_back(float(std::sin(angle)));
            }
        }
        const ov::Shape shape{1, 1, size_t(m_rows), half};
        m_cosines = op::Constant::create(ov::element::f32, shape, cosines);
        m_sines = op::Constant::create(ov::element::f32, shape, sines);
    }

    Value rotated(const Value &x) const
    {
        const ov::OutputVector halves = split(x, 3, 2);
        return join({subtract(multiply(halves[0], m_cosines), multiply(halves[1], m_sines)),
                     add(multiply(halves[0], m_sines), multiply(halves[1], m_cosines))},
                    3);
    }

    // Every row to every row, by 8 heads.
    Value attention(const Value &x, int layer)
    {
        const Value all = product(x, layerTensor(layer, "attn.qkv"), kWidth, 3 * kWidth, false);
        const ov::OutputVector parts = split(ordered(shaped(all, {1, m_rows, 3 * kHeads, kHeadWidth}), {0, 2, 1, 3}), 1, 3);
        const Value scores =
            multiply(std::make_shared<op::MatMul>(rotated(parts[0]), rotated(parts[1]), false, true),
                     number(1.0f / std::sqrt(float(kHeadWidth))));
        const Value weights = std::make_shared<op::Softmax>(add(scores, m_hidden), 3);
        const Value heads = ordered(std::make_shared<op::MatMul>(weights, parts[2]), {0, 2, 1, 3});
        return product(shaped(heads, {1, m_rows, kWidth}), layerTensor(layer, "attn.out"), kWidth, kWidth);
    }

    // Each speaker in each of a row's 8 output frames, before the sigmoid.
    Value speakers(const Value &narrow)
    {
        const Value sideways = shaped(ordered(narrow, {0, 2, 1}), {1, kHeadSize, 1, m_rows});
        const Value kernel = tensor("diar.upsample.conv.weight", {kHeadSize * kUpsampling, kHeadSize, 1, 3});
        const auto convolved = std::make_shared<op::Convolution>(sideways, kernel, ov::Strides{1, 1}, ov::CoordinateDiff{0, 1},
                                                                 ov::CoordinateDiff{0, 1}, ov::Strides{1, 1});
        const Value frames = add(ordered(shaped(convolved, {1, kHeadSize * kUpsampling, m_rows}), {0, 2, 1}),
                                 tensor("diar.upsample.conv.bias", {kHeadSize * kUpsampling}));
        const Value upsampled = std::make_shared<op::Relu>(shaped(frames, {1, m_rows * kUpsampling, kHeadSize}));
        const Value hidden = std::make_shared<op::Relu>(product(upsampled, "diar.fc1", kHeadSize, kHeadSize));
        return product(hidden, "diar.single_spk_head", kHeadSize, kSpeakers);
    }

    Gguf &m_file;
    int m_rows;
    ov::ParameterVector m_inputs;
    Value m_cosines;
    Value m_sines;
    Value m_hidden;
    std::shared_ptr<ov::Model> m_model;
};

class IntelDiarizerNetwork final : public DiarizerNetwork {
public:
    explicit IntelDiarizerNetwork(const std::string &modelPath)
        : m_modelPath(modelPath)
    {
        // Before a meeting needs it, and a driver that can't is found out here.
        runFor(0);
    }

    void step(const float *mel, int added, const float *previous, int earlier, float *embeddings,
              float *probabilities) override
    {
        const auto size = std::ranges::find_if(
            kSizes, [added, earlier](Size size) { return added <= size.added && earlier <= size.earlier; });
        if (size == std::end(kSizes)) {
            throw std::runtime_error("a step is larger than the network");
        }
        ov::InferRequest &run = runFor(size_t(size - std::begin(kSizes)));
        const int before = size->earlier - earlier;
        fill(run.get_input_tensor(0), 0, mel, size_t(added) * kStackedMel);
        fill(run.get_input_tensor(1), size_t(before) * kWidth, previous, size_t(earlier) * kWidth);
        const std::vector<float> ones(size_t(earlier + added), 1.0f);
        fill(run.get_input_tensor(2), size_t(before), ones.data(), ones.size());
        run.infer();
        std::copy_n(run.get_output_tensor(0).data<const float>(), size_t(added) * kWidth, embeddings);
        constexpr size_t each = kUpsampling * kSpeakers;
        std::copy_n(run.get_output_tensor(1).data<const float>() + size_t(before) * each, ones.size() * each, probabilities);
    }

private:
    // The values from at on, and zeros around them.
    static void fill(ov::Tensor tensor, size_t at, const float *values, size_t count)
    {
        auto *data = tensor.data<float>();
        std::fill_n(data, tensor.get_size(), 0.0f);
        std::copy_n(values, count, data + at);
    }

    // The larger size is compiled by its first step, as only a second pass needs it.
    ov::InferRequest &runFor(size_t size)
    {
        std::optional<ov::InferRequest> &run = m_runs[size];
        if (!run) {
            Gguf file(m_modelPath);
            run = compiled(Graph(file, kSizes[size]).model()).create_infer_request();
        }
        return *run;
    }

    std::string m_modelPath;
    std::optional<ov::InferRequest> m_runs[std::size(kSizes)];
};

} // namespace

std::unique_ptr<DiarizerNetwork> DiarizerNetwork::open(const std::string &modelPath, const std::string &)
{
    return std::make_unique<IntelDiarizerNetwork>(modelPath);
}

} // namespace speecher::npu
