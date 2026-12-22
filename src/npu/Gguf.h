#pragma once

#include <ggml.h>
#include <gguf.h>

#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace speecher::npu {

// A model's file, whose tensors are read one at a time. Throws what is wrong
// with it.
class Gguf {
public:
    // path is in UTF-8.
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

} // namespace speecher::npu
