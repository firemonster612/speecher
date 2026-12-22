#include "NpuModule.h"

#include "Matrices.h"
#include "NpuLock.h"

#include <ggml-backend-impl.h>

#include <cstdio>
#include <exception>
#include <map>
#include <mutex>
#include <string>
#include <tuple>
#include <vector>

// The NPU as a helper of ggml's CPU backend, as BLAS is one: it takes the large
// products with a model's weights, and the CPU does the rest.
// The weights are held twice, as the CPU needs them for the smaller ones.
namespace speecher::npu {
namespace {

// A smaller product is done on the CPU by the time the NPU has it.
constexpr int64_t kLeastRows = 16;
constexpr int64_t kLeastWork = 16 << 20;
// An output layer as wide as a vocabulary is for a row at a time.
constexpr int64_t kMostOut = 8192;

std::string kernelPath;

struct Context {
    // Opened by the first product, as a model on a graphics card has none.
    std::shared_ptr<Matrices> matrices;
    // By where the model has them, for as long as it is loaded.
    std::map<std::tuple<const void *, int64_t, int64_t>, std::shared_ptr<Matrices::Weights>> weights;
};

bool isWeight(const ggml_tensor *tensor)
{
    const ggml_tensor *owner = tensor->view_src ? tensor->view_src : tensor;
    return owner->buffer && ggml_backend_buffer_get_usage(owner->buffer) == GGML_BACKEND_BUFFER_USAGE_WEIGHTS;
}

bool canMultiply(const ggml_tensor *op)
{
    const ggml_tensor *weight = op->src[0];
    const ggml_tensor *x = op->src[1];
    const int64_t rows = ggml_nrows(x);
    return isWeight(weight) && ggml_is_matrix(weight) && ggml_is_contiguous(weight)
        && (weight->type == GGML_TYPE_F32 || ggml_get_type_traits(weight->type)->to_float)
        && x->type == GGML_TYPE_F32 && ggml_is_contiguous(x)
        && Matrices::takes(weight->ne[0], weight->ne[1]) && weight->ne[1] <= kMostOut
        && rows >= kLeastRows && rows * ggml_nelements(weight) >= kLeastWork;
}

Matrices::Weights &held(Context &context, const ggml_tensor *weight)
{
    auto &known = context.weights[{weight->data, weight->ne[0], weight->ne[1]}];
    if (!known) {
        const auto *values = static_cast<const float *>(weight->data);
        std::vector<float> floats;
        if (weight->type != GGML_TYPE_F32) {
            floats.resize(size_t(ggml_nelements(weight)));
            ggml_get_type_traits(weight->type)->to_float(weight->data, floats.data(), ggml_nelements(weight));
            values = floats.data();
        }
        known = context.matrices->hold(values, nullptr, int(weight->ne[0]), int(weight->ne[1]));
    }
    return *known;
}

ggml_status compute(ggml_backend_t backend, ggml_cgraph *graph)
{
    auto &context = *static_cast<Context *>(backend->context);
    try {
        for (int i = 0; i < ggml_graph_n_nodes(graph); ++i) {
            const ggml_tensor *node = ggml_graph_node(graph, i);
            if (node->op == GGML_OP_MUL_MAT) {
                const std::lock_guard lock(npuLock());
                if (!context.matrices) {
                    context.matrices = Matrices::open(kernelPath);
                }
                context.matrices->multiply(held(context, node->src[0]), false, static_cast<const float *>(node->src[1]->data),
                                           int(ggml_nrows(node->src[1])), static_cast<float *>(node->data));
            }
        }
        return GGML_STATUS_SUCCESS;
    } catch (const std::exception &failure) {
        npuFailed = true;
        std::fprintf(stderr, "the NPU failed: %s\n", failure.what());
        return GGML_STATUS_FAILED;
    }
}

const char *name(ggml_backend_dev_t)
{
    return "NPU";
}

const char *description(ggml_backend_dev_t)
{
    return Matrices::npu();
}

void memory(ggml_backend_dev_t, size_t *free, size_t *total)
{
    *free = *total = 0;
}

enum ggml_backend_dev_type type(ggml_backend_dev_t)
{
    return GGML_BACKEND_DEVICE_TYPE_ACCEL;
}

void properties(ggml_backend_dev_t device, ggml_backend_dev_props *properties)
{
    *properties = {.name = name(device), .description = description(device), .type = type(device)};
}

ggml_backend_t initBackend(ggml_backend_dev_t device, const char *)
{
    static ggml_guid guid{0x5b, 0x1e, 0x9c, 0x42, 0x77, 0xd0, 0x4a, 0x3f, 0x8e, 0x21, 0x60, 0xb9, 0x0d, 0xf4, 0xc8, 0x13};
    return new ggml_backend{
        .guid = &guid,
        .iface = {.get_name = [](ggml_backend_t) { return "NPU"; },
                  .free =
                      [](ggml_backend_t backend) {
                          const std::lock_guard lock(npuLock());
                          delete static_cast<Context *>(backend->context);
                          delete backend;
                      },
                  .graph_compute = compute},
        .device = device,
        .context = new Context,
    };
}

// It works in the CPU's memory.
ggml_backend_buffer_type_t bufferType(ggml_backend_dev_t)
{
    return ggml_backend_cpu_buffer_type();
}

bool supportsBuffer(ggml_backend_dev_t, ggml_backend_buffer_type_t type)
{
    return ggml_backend_buft_is_host(type);
}

bool supportsOp(ggml_backend_dev_t, const ggml_tensor *op)
{
    switch (op->op) {
    case GGML_OP_NONE:
    case GGML_OP_RESHAPE:
    case GGML_OP_VIEW:
    case GGML_OP_PERMUTE:
    case GGML_OP_TRANSPOSE:
        return true;
    case GGML_OP_MUL_MAT:
        return !npuFailed && canMultiply(op);
    default:
        return false;
    }
}

ggml_backend_dev_t device(ggml_backend_reg_t registry, size_t)
{
    static ggml_backend_device npu{
        .iface = {.get_name = name,
                  .get_description = description,
                  .get_memory = memory,
                  .get_type = type,
                  .get_props = properties,
                  .init_backend = initBackend,
                  .get_buffer_type = bufferType,
                  .supports_op = supportsOp,
                  .supports_buft = supportsBuffer},
        .reg = registry,
        .context = nullptr,
    };
    return &npu;
}

} // namespace
} // namespace speecher::npu

bool speecher_npu_ready(const char *kernelPath, char *error, size_t errorSize)
{
    const std::lock_guard lock(speecher::npu::npuLock());
    try {
        speecher::npu::Matrices::open(kernelPath);
        return true;
    } catch (const std::exception &failure) {
        std::snprintf(error, errorSize, "%s", failure.what());
        return false;
    }
}

bool speecher_npu_failed()
{
    return speecher::npu::npuFailed;
}

void speecher_npu_register(const char *kernelPath)
{
    static ggml_backend_reg registry{
        .api_version = GGML_BACKEND_API_VERSION,
        .iface = {.get_name = [](ggml_backend_reg_t) { return "NPU"; },
                  .get_device_count = [](ggml_backend_reg_t) { return size_t(1); },
                  .get_device = speecher::npu::device,
                  .get_proc_address = [](ggml_backend_reg_t, const char *) -> void * { return nullptr; }},
        .context = nullptr,
    };
    speecher::npu::kernelPath = kernelPath;
    ggml_backend_register(&registry);
}
