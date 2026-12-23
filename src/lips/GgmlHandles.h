#pragma once

#include <ggml-alloc.h>
#include <ggml-backend.h>
#include <ggml.h>
#include <gguf.h>

#include <memory>
#include <string>

// What the lip-reading networks share: ggml's objects by unique_ptr, and the
// model file.
namespace speecher {

struct GgmlDeleter {
    void operator()(ggml_context *context) const { ggml_free(context); }
    void operator()(gguf_context *file) const { gguf_free(file); }
    void operator()(ggml_backend *backend) const { ggml_backend_free(backend); }
    void operator()(ggml_backend_buffer *buffer) const { ggml_backend_buffer_free(buffer); }
    void operator()(ggml_backend_sched *scheduler) const { ggml_backend_sched_free(scheduler); }
    void operator()(ggml_gallocr *allocator) const { ggml_gallocr_free(allocator); }
};
using GgmlContext = std::unique_ptr<ggml_context, GgmlDeleter>;
using GgmlBackend = std::unique_ptr<ggml_backend, GgmlDeleter>;
using GgmlBuffer = std::unique_ptr<ggml_backend_buffer, GgmlDeleter>;
using GgmlScheduler = std::unique_ptr<ggml_backend_sched, GgmlDeleter>;
using GgmlAllocator = std::unique_ptr<ggml_gallocr, GgmlDeleter>;

// For a graph of that many nodes, and tensors without their data.
GgmlContext newContext(size_t nodes);

// The functions below throw std::runtime_error with why.
GgmlBackend openBackend(ggml_backend_dev_t device);
GgmlBackend openCpu(ggml_backend_dev_t device, int threads);

// One of the two parts of the lip-reading model's file.
class GgmlFile {
public:
    enum class Part { LipReader, FaceTracker };
    GgmlFile(const std::string &path, Part part);

    const gguf_context *file() const { return m_file.get(); }
    ggml_context *weights() const { return m_weights.get(); }
    GgmlBuffer loadWeights(ggml_backend_buffer_type_t type) const;

private:
    std::string m_path;
    std::unique_ptr<gguf_context, GgmlDeleter> m_file;
    GgmlContext m_weights;
};

} // namespace speecher
