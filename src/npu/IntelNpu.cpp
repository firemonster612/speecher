#include "IntelNpu.h"

#include <openvino/runtime/intel_npu/properties.hpp>

namespace speecher::npu {

ov::CompiledModel compiled(const std::shared_ptr<ov::Model> &model)
{
    // Never destroyed, as the driver may be gone by the time the program ends.
    static ov::Core &core = *new ov::Core;
    return core.compile_model(model, "NPU", ov::intel_npu::compiler_type(ov::intel_npu::CompilerType::DRIVER));
}

} // namespace speecher::npu
