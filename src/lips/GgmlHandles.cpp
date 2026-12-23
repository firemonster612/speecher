#include "lips/GgmlHandles.h"

#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace speecher {

GgmlContext newContext(size_t nodes)
{
    return GgmlContext(ggml_init({nodes * ggml_tensor_overhead() + ggml_graph_overhead_custom(nodes, false), nullptr, true}));
}

GgmlBackend openBackend(ggml_backend_dev_t device)
{
    GgmlBackend backend(ggml_backend_dev_init(device, nullptr));
    if (!backend) {
        throw std::runtime_error(std::string("can't use ") + ggml_backend_dev_description(device));
    }
    return backend;
}

GgmlBackend openCpu(ggml_backend_dev_t device, int threads)
{
    GgmlBackend cpu = openBackend(device);
    using SetThreads = void (*)(ggml_backend_t, int);
    const auto setThreads = reinterpret_cast<SetThreads>(
        ggml_backend_reg_get_proc_address(ggml_backend_dev_backend_reg(device), "ggml_backend_set_n_threads"));
    setThreads(cpu.get(), threads);
    return cpu;
}

GgmlFile::GgmlFile(const std::string &path, Part part)
    : m_path(path)
{
    ggml_context *every = nullptr;
    m_file.reset(gguf_init_from_file(path.c_str(), {true, &every}));
    const GgmlContext all(every);
    if (!m_file) {
        throw std::runtime_error("the model file can't be read");
    }
    m_weights = newContext(size_t(gguf_get_n_tensors(m_file.get())));
    for (ggml_tensor *tensor = ggml_get_first_tensor(every); tensor; tensor = ggml_get_next_tensor(every, tensor)) {
        const std::string_view name = ggml_get_name(tensor);
        if (name.starts_with("tracker.") == (part == Part::FaceTracker)) {
            ggml_set_name(ggml_dup_tensor(m_weights.get(), tensor), name.data());
        }
    }
}

GgmlBuffer GgmlFile::loadWeights(ggml_backend_buffer_type_t type) const
{
    GgmlBuffer buffer(ggml_backend_alloc_ctx_tensors_from_buft(m_weights.get(), type));
    if (!buffer) {
        throw std::bad_alloc();
    }
    ggml_backend_buffer_set_usage(buffer.get(), GGML_BACKEND_BUFFER_USAGE_WEIGHTS);
    // The path is in UTF-8, which Windows' own strings are not.
    std::ifstream stream(std::filesystem::path(std::u8string(m_path.begin(), m_path.end())), std::ios::binary);
    std::vector<char> bytes;
    for (ggml_tensor *tensor = ggml_get_first_tensor(m_weights.get()); tensor;
         tensor = ggml_get_next_tensor(m_weights.get(), tensor)) {
        const int64_t index = gguf_find_tensor(m_file.get(), ggml_get_name(tensor));
        bytes.resize(ggml_nbytes(tensor));
        stream.seekg(std::streamoff(gguf_get_data_offset(m_file.get()) + gguf_get_tensor_offset(m_file.get(), index)));
        if (!stream.read(bytes.data(), std::streamsize(bytes.size()))) {
            throw std::runtime_error("the model file is cut short");
        }
        ggml_backend_tensor_set(tensor, bytes.data(), 0, bytes.size());
    }
    return buffer;
}

} // namespace speecher
