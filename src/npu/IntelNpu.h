#pragma once

#include <openvino/openvino.hpp>

#include <memory>

namespace speecher::npu {

// The network for the NPU, by the compiler in its driver, which keeps what it
// compiled, so only the first time takes long. Every shape in model is fixed,
// as the NPU needs.
ov::CompiledModel compiled(const std::shared_ptr<ov::Model> &model);

} // namespace speecher::npu
