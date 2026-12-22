#include "IntelNpu.h"

#include "NpuModule.h"

#include <openvino/opsets/opset13.hpp>
#include <openvino/runtime/intel_npu/properties.hpp>

#include <cstdio>
#include <exception>

namespace speecher::npu {

ov::CompiledModel compiled(const std::shared_ptr<ov::Model> &model)
{
    // Never destroyed, as the driver may be gone by the time the program ends.
    static ov::Core &core = *new ov::Core;
    return core.compile_model(model, "NPU", ov::intel_npu::compiler_type(ov::intel_npu::CompilerType::DRIVER));
}

} // namespace speecher::npu

bool speecher_npu_ready(char *error, size_t errorSize)
{
    namespace op = ov::opset13;
    try {
        // The driver's compiler is a package of its own on Linux.
        const auto x = std::make_shared<op::Parameter>(ov::element::f32, ov::Shape{1, 16});
        speecher::npu::compiled(std::make_shared<ov::Model>(ov::OutputVector{std::make_shared<op::Relu>(x)}, ov::ParameterVector{x}));
        return true;
    } catch (const std::exception &failure) {
        std::snprintf(error, errorSize, "%s", failure.what());
        return false;
    }
}
