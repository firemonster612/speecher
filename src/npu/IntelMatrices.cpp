#include "Matrices.h"

#include "IntelNpu.h"

#include <openvino/opsets/opset13.hpp>

#include <algorithm>
#include <map>
#include <utility>

namespace speecher::npu {

struct Matrices::Weights {
    int in;
    int out;
    ov::Tensor values;
};

namespace {

// The rows of one run, as the NPU's networks have fixed shapes.
constexpr int kRunRows = 128;

// A network for each shape of weight, which goes in beside the rows: compiled
// into the network, every one of a model's hundreds would compile on its own.
class IntelMatrices final : public Matrices {
public:
    // Compiles the least there is, as the driver's compiler is a package of its
    // own on Linux.
    IntelMatrices()
    {
        const auto x = std::make_shared<ov::opset13::Parameter>(ov::element::f32, ov::Shape{1, 16});
        compiled(std::make_shared<ov::Model>(ov::OutputVector{std::make_shared<ov::opset13::Relu>(x)}, ov::ParameterVector{x}));
    }

    std::shared_ptr<Weights> hold(const float *weight, const float *, int in, int out) override
    {
        // A run's own tensors are in the NPU's memory.
        ov::Tensor values = callFor(in, out).network.create_infer_request().get_input_tensor(1);
        std::copy_n(weight, values.get_size(), values.data<ov::float16>());
        return std::make_shared<Weights>(in, out, values);
    }

    void multiply(Weights &weights, bool, const float *x, int rows, float *y) override
    {
        ov::InferRequest &run = callFor(weights.in, weights.out).run;
        run.set_input_tensor(1, weights.values);
        for (int from = 0; from < rows; from += kRunRows) {
            const size_t now = size_t(std::min(kRunRows, rows - from));
            std::copy_n(x + size_t(from) * weights.in, now * weights.in, run.get_input_tensor(0).data<float>());
            run.infer();
            std::copy_n(run.get_output_tensor().data<const float>(), now * weights.out, y + size_t(from) * weights.out);
        }
    }

private:
    struct Call {
        ov::CompiledModel network;
        ov::InferRequest run;
    };

    Call &callFor(int in, int out)
    {
        const auto known = m_calls.find({in, out});
        if (known != m_calls.end()) {
            return known->second;
        }
        namespace op = ov::opset13;
        const auto x = std::make_shared<op::Parameter>(ov::element::f32, ov::Shape{kRunRows, size_t(in)});
        const auto weight = std::make_shared<op::Parameter>(ov::element::f16, ov::Shape{size_t(out), size_t(in)});
        const auto product = std::make_shared<op::MatMul>(
            x, std::make_shared<op::Convert>(weight, ov::element::f32), false, true);
        ov::CompiledModel network =
            compiled(std::make_shared<ov::Model>(ov::OutputVector{product}, ov::ParameterVector{x, weight}));
        ov::InferRequest run = network.create_infer_request();
        return m_calls.emplace(std::pair(in, out), Call{std::move(network), std::move(run)}).first->second;
    }

    std::map<std::pair<int, int>, Call> m_calls;
};

} // namespace

const char *Matrices::npu()
{
    return "Intel Core Ultra NPU";
}

bool Matrices::takes(int64_t, int64_t)
{
    return true;
}

std::shared_ptr<Matrices> Matrices::open(const std::string &)
{
    static std::weak_ptr<Matrices> opened;
    std::shared_ptr<Matrices> matrices = opened.lock();
    if (!matrices) {
        opened = matrices = std::make_shared<IntelMatrices>();
    }
    return matrices;
}

} // namespace speecher::npu
