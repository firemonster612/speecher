#include "lips/LipNetwork.h"

#include "lips/GgmlHandles.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <thread>

namespace speecher {
namespace {

using Tensor = ggml_tensor *;

constexpr int kWidth = 768;
constexpr int kEncoderLayers = 18;
constexpr int kEncoderHeads = 12;
constexpr int kKeyHeads = 2;
constexpr int kDecoderLayers = 6;
constexpr int kDecoderHeads = 4;
constexpr float kRopeBase = 1e6f;
constexpr float kVisualEpsilon = 1e-6f;
constexpr float kDecoderEpsilon = 1e-5f;

// The network sees the middle of a crop, in patches of 4 by 4 pixels over
// 5 frames.
constexpr int kInputSide = 88;
constexpr int kInputMargin = (LipNetwork::kCropSide - kInputSide) / 2;
constexpr int kPatch = 4;
constexpr int kPatchesAcross = kInputSide / kPatch;
constexpr int kPatchFrames = 2 * LipNetwork::kContext + 1;
constexpr int kPatchValues = kPatchFrames * kPatch * kPatch;
constexpr float kPixelMean = 0.421f;
constexpr float kPixelDeviation = 0.165f;
// Frames looked at in one go, which bounds the memory it takes.
constexpr int kLookBatch = 32;

constexpr int kStageChannels[] = {96, 192, 384, 768};
constexpr int kStageKernels[] = {7, 7, 5, 3};
constexpr int kStageBlocks = 2;

constexpr int kPaddingToken = 1;
// Starts a sentence too, as fairseq has it.
constexpr int kEndToken = 2;
constexpr int kSpecialTokens = 4;
constexpr int kMostTokens = 110;

constexpr size_t kGraphNodes = 4096;

// A sentence the search may still go on with.
struct Beam {
    std::vector<int32_t> tokens;
    // Where each earlier word's keys and values are in the decoder's memory.
    std::vector<int32_t> slots;
    float score = 0;
};

// fairseq's sinusoids for the word at step, whose positions start past the padding's.
std::vector<float> wordPosition(int step)
{
    constexpr int kHalf = kWidth / 2;
    std::vector<float> position(kWidth);
    for (int index = 0; index < kHalf; ++index) {
        const float angle = float(step + kPaddingToken + 1) * std::exp(-std::log(10000.0f) / float(kHalf - 1) * float(index));
        position[size_t(index)] = std::sin(angle);
        position[size_t(kHalf + index)] = std::cos(angle);
    }
    return position;
}

class GgmlLipNetwork final : public LipNetwork {
public:
    GgmlLipNetwork(const std::string &path, ggml_backend_dev_t device, bool accelerators)
        : m_device(device)
        , m_file(path, GgmlFile::Part::LipReader)
    {
        openBackends(accelerators);
        m_weights = m_file.loadWeights(ggml_backend_dev_buffer_type(device));
        const int64_t words = gguf_find_key(m_file.file(), "tokenizer.ggml.tokens");
        if (words < 0) {
            throw std::runtime_error("the model file isn't a lip-reading model");
        }
        for (size_t index = 0; index < gguf_get_arr_n(m_file.file(), words); ++index) {
            m_words.emplace_back(gguf_get_arr_str(m_file.file(), words, index));
        }
    }

    std::vector<float> look(const uint8_t *frames, int count) override;
    std::string read(const float *features, int count, int beam, const std::function<bool()> &shouldAbort) override;
    ggml_backend_dev_t device() const override { return m_device; }

private:
    // A graph being built, what it reads and how it is run.
    struct Graph {
        GgmlContext context = newContext(kGraphNodes);
        ggml_cgraph *nodes = ggml_new_graph_custom(context.get(), kGraphNodes, false);
        ggml_context *get() const { return context.get(); }
    };
    // The decoder's keys and values, by layer: the video's, then the words'.
    struct Memory {
        GgmlContext context = newContext(4 * kDecoderLayers);
        // Beams a word's row of keys and values has room for.
        int beams = 0;
        std::array<Tensor, kDecoderLayers> videoKeys{}, videoValues{}, keys{}, values{};
        GgmlBuffer buffer;
    };

    void openBackends(bool accelerators);
    Tensor weight(const std::string &name) const;
    Tensor input(ggml_context *g, ggml_type type, int64_t a, int64_t b = 1, int64_t c = 1) const;
    void compute(Graph &graph, const std::function<void()> &setInputs);

    Tensor linear(ggml_context *g, Tensor x, const std::string &name) const;
    Tensor layerNorm(ggml_context *g, Tensor x, const std::string &name, float epsilon) const;
    Tensor rmsNorm(ggml_context *g, Tensor x, const std::string &name) const;
    Tensor convolvedAlone(ggml_context *g, Tensor x, Tensor kernel, Tensor bias) const;
    Tensor halved(ggml_context *g, Tensor x) const;
    Tensor watched(ggml_context *g, Tensor patches, const std::string &stream) const;
    Tensor feedForward(ggml_context *g, Tensor x, const std::string &name) const;
    Tensor encoderLayer(ggml_context *g, Tensor x, Tensor positions, int layer) const;
    Tensor attention(ggml_context *g, Tensor query, Tensor keys, Tensor values, const std::string &name) const;

    Memory encode(const float *features, int count, int beams);
    std::vector<float> nextWords(Memory &memory, const std::vector<Beam> &beams, int step);

    ggml_backend_dev_t m_device;
    // The device's first, the CPU's last.
    std::vector<GgmlBackend> m_backends;
    GgmlFile m_file;
    GgmlBuffer m_weights;
    GgmlScheduler m_scheduler;
    std::vector<std::string> m_words;
};

void GgmlLipNetwork::openBackends(bool accelerators)
{
    const bool onCpu = ggml_backend_dev_type(m_device) == GGML_BACKEND_DEVICE_TYPE_CPU;
    if (!onCpu) {
        m_backends.push_back(openBackend(m_device));
    }
    for (size_t index = 0; accelerators && index < ggml_backend_dev_count(); ++index) {
        if (ggml_backend_dev_t device = ggml_backend_dev_get(index);
            ggml_backend_dev_type(device) == GGML_BACKEND_DEVICE_TYPE_ACCEL) {
            m_backends.push_back(openBackend(device));
        }
    }
    // Half the threads is the cores; past eight they wait for each other.
    m_backends.push_back(openCpu(onCpu ? m_device : ggml_backend_dev_by_type(GGML_BACKEND_DEVICE_TYPE_CPU),
                                 std::clamp(int(std::thread::hardware_concurrency()) / 2, 1, 8)));
    std::vector<ggml_backend_t> backends;
    for (const GgmlBackend &backend : m_backends) {
        backends.push_back(backend.get());
    }
    m_scheduler.reset(ggml_backend_sched_new(backends.data(), nullptr, int(backends.size()), kGraphNodes, false, true));
}

Tensor GgmlLipNetwork::weight(const std::string &name) const
{
    if (Tensor tensor = ggml_get_tensor(m_file.weights(), name.c_str())) {
        return tensor;
    }
    throw std::runtime_error("the model file has no " + name);
}

Tensor GgmlLipNetwork::input(ggml_context *g, ggml_type type, int64_t a, int64_t b, int64_t c) const
{
    Tensor tensor = ggml_new_tensor_3d(g, type, a, b, c);
    ggml_set_input(tensor);
    return tensor;
}

void GgmlLipNetwork::compute(Graph &graph, const std::function<void()> &setInputs)
{
    ggml_backend_sched_reset(m_scheduler.get());
    if (!ggml_backend_sched_alloc_graph(m_scheduler.get(), graph.nodes)) {
        throw std::bad_alloc();
    }
    setInputs();
    if (ggml_backend_sched_graph_compute(m_scheduler.get(), graph.nodes) != GGML_STATUS_SUCCESS) {
        throw std::runtime_error("the device stopped working");
    }
}

Tensor GgmlLipNetwork::linear(ggml_context *g, Tensor x, const std::string &name) const
{
    x = ggml_mul_mat(g, weight(name + ".weight"), x);
    Tensor bias = ggml_get_tensor(m_file.weights(), (name + ".bias").c_str());
    return bias ? ggml_add(g, x, bias) : x;
}

Tensor GgmlLipNetwork::layerNorm(ggml_context *g, Tensor x, const std::string &name, float epsilon) const
{
    return ggml_add(g, ggml_mul(g, ggml_norm(g, x, epsilon), weight(name + ".weight")), weight(name + ".bias"));
}

Tensor GgmlLipNetwork::rmsNorm(ggml_context *g, Tensor x, const std::string &name) const
{
    return ggml_mul(g, ggml_rms_norm(g, x, kVisualEpsilon), weight(name + ".weight"));
}

// Each channel convolved with a kernel of its own, the size kept. x and the
// kernel have their channels first: (channels, width, height, count).
Tensor GgmlLipNetwork::convolvedAlone(ggml_context *g, Tensor x, Tensor kernel, Tensor bias) const
{
    const auto across = int(kernel->ne[1]) / 2;
    const auto down = int(kernel->ne[2]) / 2;
    // ggml wants to be told width, height, channels, with the memory as it is.
    kernel = ggml_reshape_4d(g, kernel, 1, kernel->ne[0], kernel->ne[1], kernel->ne[2]);
    Tensor y = ggml_conv_2d_dw_direct(g, ggml_permute(g, kernel, 2, 3, 0, 1), ggml_permute(g, x, 2, 0, 1, 3), 1, 1,
                                      across, down, 1, 1);
    return ggml_add(g, ggml_cont(g, ggml_permute(g, y, 1, 2, 0, 3)), bias);
}

// Squares of 2 by 2 as one each: (channels, width, height, count) to
// (4 channels, width / 2, height / 2, count). An odd side is padded at its start.
Tensor GgmlLipNetwork::halved(ggml_context *g, Tensor x) const
{
    if (x->ne[1] % 2 != 0) {
        x = ggml_pad_ext(g, x, 0, 0, 1, 0, 1, 0, 0, 0);
    }
    const int64_t channels = x->ne[0];
    const int64_t width = x->ne[1] / 2;
    const int64_t height = x->ne[2] / 2;
    const int64_t count = x->ne[3];
    x = ggml_reshape_4d(g, x, 2 * channels, width, 2, height * count);
    x = ggml_cont(g, ggml_permute(g, x, 0, 2, 1, 3));
    return ggml_reshape_4d(g, x, 4 * channels, width, height, count);
}

// A ConvNeXt over each frame of one stream, the mouth's or the face's.
Tensor GgmlLipNetwork::watched(ggml_context *g, Tensor patches, const std::string &stream) const
{
    Tensor x = layerNorm(g, ggml_mul_mat(g, weight(stream + ".stem.weight"), patches), stream + ".stem_norm", kVisualEpsilon);
    x = ggml_reshape_4d(g, x, kStageChannels[0], kPatchesAcross, kPatchesAcross, patches->ne[2]);
    for (int stage = 0; stage < int(std::size(kStageChannels)); ++stage) {
        if (stage > 0) {
            const std::string down = stream + ".down." + std::to_string(stage);
            x = linear(g, halved(g, layerNorm(g, x, down + ".0", kVisualEpsilon)), down + ".1");
        }
        for (int block = 0; block < kStageBlocks; ++block) {
            const std::string name = stream + ".stages." + std::to_string(stage) + "." + std::to_string(block);
            Tensor y = convolvedAlone(g, x, weight(name + ".dwconv.weight"), weight(name + ".dwconv.bias"));
            y = linear(g, layerNorm(g, y, name + ".norm", kVisualEpsilon), name + ".pwconv1");
            y = linear(g, ggml_gelu_erf(g, y), name + ".pwconv2");
            x = ggml_add(g, x, ggml_mul(g, y, weight(name + ".gamma")));
        }
    }
    // The mean over a frame's squares.
    x = ggml_reshape_3d(g, x, x->ne[0], x->ne[1] * x->ne[2], x->ne[3]);
    x = ggml_mean(g, ggml_cont(g, ggml_permute(g, x, 1, 0, 2, 3)));
    x = ggml_reshape_2d(g, x, x->ne[1], x->ne[2]);
    return linear(g, layerNorm(g, x, stream + ".norm", kVisualEpsilon), stream + ".proj");
}

std::vector<float> GgmlLipNetwork::look(const uint8_t *frames, int count)
{
    std::vector<float> features(size_t(count) * kFeatures);
    // One frame's pixels, by where its stream's crop starts.
    const auto pixel = [&](int frame, int stream, int y, int x) {
        if (frame < 0 || frame >= count) {
            return 0.0f;
        }
        const uint8_t *crop = frames + (size_t(frame) * 2 + size_t(stream)) * kCropBytes;
        const float value = float(crop[(y + kInputMargin) * kCropSide + x + kInputMargin]) / 255.0f;
        return (value - kPixelMean) / kPixelDeviation;
    };
    std::vector<float> patches;
    for (int from = 0; from < count; from += kLookBatch) {
        const int batch = std::min(kLookBatch, count - from);
        Graph graph;
        ggml_context *g = graph.get();
        const std::array<Tensor, 2> inputs{input(g, GGML_TYPE_F32, kPatchValues, kPatchesAcross * kPatchesAcross, batch),
                                           input(g, GGML_TYPE_F32, kPatchValues, kPatchesAcross * kPatchesAcross, batch)};
        // The encoder has the face's features first.
        Tensor seen = ggml_concat(g, watched(g, inputs[1], "face"), watched(g, inputs[0], "lip"), 0);
        ggml_set_output(seen);
        ggml_build_forward_expand(graph.nodes, seen);
        compute(graph, [&] {
            for (int stream = 0; stream < 2; ++stream) {
                patches.clear();
                for (int frame = from; frame < from + batch; ++frame) {
                    for (int patch = 0; patch < kPatchesAcross * kPatchesAcross; ++patch) {
                        const int top = patch / kPatchesAcross * kPatch;
                        const int left = patch % kPatchesAcross * kPatch;
                        for (int value = 0; value < kPatchValues; ++value) {
                            patches.push_back(pixel(frame + value / (kPatch * kPatch) - kContext, stream,
                                                    top + value / kPatch % kPatch, left + value % kPatch));
                        }
                    }
                }
                ggml_backend_tensor_set(inputs[size_t(stream)], patches.data(), 0, patches.size() * sizeof(float));
            }
        });
        ggml_backend_tensor_get(seen, features.data() + size_t(from) * kFeatures, 0, ggml_nbytes(seen));
    }
    return features;
}

Tensor GgmlLipNetwork::feedForward(ggml_context *g, Tensor x, const std::string &name) const
{
    Tensor gate = ggml_silu(g, linear(g, x, name + ".gate_proj"));
    return linear(g, ggml_mul(g, gate, linear(g, x, name + ".up_proj")), name + ".down_proj");
}

Tensor GgmlLipNetwork::encoderLayer(ggml_context *g, Tensor x, Tensor positions, int layer) const
{
    const std::string name = "enc." + std::to_string(layer);
    const int64_t count = x->ne[1];
    constexpr int kHeadWidth = kWidth / kEncoderHeads;
    x = ggml_add(g, x, ggml_scale(g, feedForward(g, rmsNorm(g, x, name + ".norm1"), name + ".mlp1"), 0.5f));

    Tensor y = rmsNorm(g, x, name + ".norm2");
    const auto heads = [&](const char *projection, int number, bool turned) {
        Tensor part = ggml_reshape_3d(g, linear(g, y, name + projection), kHeadWidth, number, count);
        if (turned) {
            part = ggml_rope_ext(g, part, positions, nullptr, kHeadWidth, GGML_ROPE_TYPE_NEOX, 0, kRopeBase, 1, 0, 1, 0, 0);
        }
        return ggml_permute(g, part, 0, 2, 1, 3);
    };
    y = ggml_flash_attn_ext(g, heads(".attn.q_proj", kEncoderHeads, true), heads(".attn.k_proj", kKeyHeads, true),
                            heads(".attn.v_proj", kKeyHeads, false), nullptr, 1.0f / std::sqrt(float(kHeadWidth)), 0, 0);
    x = ggml_add(g, x, linear(g, ggml_reshape_2d(g, y, kWidth, count), name + ".attn.o_proj"));

    // Convolved over time: half of what comes in decides how much of the other passes.
    y = linear(g, rmsNorm(g, x, name + ".conv.norm1"), name + ".conv.in");
    const auto half = [&](size_t which) {
        return ggml_cont(g, ggml_view_2d(g, y, kWidth, count, y->nb[1], which * kWidth * sizeof(float)));
    };
    y = ggml_mul(g, half(0), ggml_sigmoid(g, half(1)));
    y = convolvedAlone(g, y, weight(name + ".conv.depthwise.kernel"), weight(name + ".conv.depthwise.bias"));
    y = linear(g, ggml_silu(g, rmsNorm(g, y, name + ".conv.norm2")), name + ".conv.out");
    x = ggml_add(g, x, y);

    x = ggml_add(g, x, ggml_scale(g, feedForward(g, rmsNorm(g, x, name + ".norm3"), name + ".mlp2"), 0.5f));
    return rmsNorm(g, x, name + ".norm_out");
}

// What the decoder attends to while it writes.
GgmlLipNetwork::Memory GgmlLipNetwork::encode(const float *features, int count, int beams)
{
    Memory memory;
    memory.beams = beams;
    for (int layer = 0; layer < kDecoderLayers; ++layer) {
        const auto kept = [&](int64_t rows) { return ggml_new_tensor_2d(memory.context.get(), GGML_TYPE_F32, kWidth, rows); };
        memory.videoKeys[size_t(layer)] = kept(count);
        memory.videoValues[size_t(layer)] = kept(count);
        memory.keys[size_t(layer)] = kept(kMostTokens * beams);
        memory.values[size_t(layer)] = kept(kMostTokens * beams);
    }
    memory.buffer.reset(ggml_backend_alloc_ctx_tensors_from_buft(memory.context.get(), ggml_backend_dev_buffer_type(m_device)));
    if (!memory.buffer) {
        throw std::bad_alloc();
    }
    Graph graph;
    ggml_context *g = graph.get();
    Tensor seen = input(g, GGML_TYPE_F32, kFeatures, count);
    Tensor positions = input(g, GGML_TYPE_I32, count);
    // Trained with sound beside the video, which is silence here.
    Tensor x = ggml_pad_ext(g, seen, kWidth, 0, 0, 0, 0, 0, 0, 0);
    x = linear(g, layerNorm(g, x, "layer_norm", kDecoderEpsilon), "post_extract_proj");
    for (int layer = 0; layer < kEncoderLayers; ++layer) {
        x = encoderLayer(g, x, positions, layer);
    }
    for (int layer = 0; layer < kDecoderLayers; ++layer) {
        const std::string name = "dec." + std::to_string(layer) + ".cross";
        ggml_build_forward_expand(graph.nodes, ggml_cpy(g, linear(g, x, name + ".k_proj"), memory.videoKeys[size_t(layer)]));
        ggml_build_forward_expand(graph.nodes, ggml_cpy(g, linear(g, x, name + ".v_proj"), memory.videoValues[size_t(layer)]));
    }
    compute(graph, [&] {
        ggml_backend_tensor_set(seen, features, 0, ggml_nbytes(seen));
        std::vector<int32_t> order(static_cast<size_t>(count));
        std::iota(order.begin(), order.end(), 0);
        ggml_backend_tensor_set(positions, order.data(), 0, ggml_nbytes(positions));
    });
    return memory;
}

// query is (width, 1, beams), the rest (width, rows, beams or 1).
Tensor GgmlLipNetwork::attention(ggml_context *g, Tensor query, Tensor keys, Tensor values, const std::string &name) const
{
    constexpr int kHeadWidth = kWidth / kDecoderHeads;
    const int64_t beams = query->ne[2];
    const auto heads = [&](Tensor x) {
        return ggml_permute(g, ggml_reshape_4d(g, x, kHeadWidth, kDecoderHeads, x->ne[1], x->ne[2]), 0, 2, 1, 3);
    };
    Tensor scores = ggml_mul_mat(g, heads(keys), heads(query));
    scores = ggml_soft_max(g, ggml_scale(g, scores, 1.0f / std::sqrt(float(kHeadWidth))));
    Tensor y = ggml_mul_mat(g, ggml_cont(g, ggml_transpose(g, heads(values))), scores);
    y = ggml_cont_3d(g, ggml_permute(g, y, 0, 2, 1, 3), kWidth, 1, beams);
    return linear(g, y, name + ".out_proj");
}

// How likely each word is to follow each beam, as logarithms.
std::vector<float> GgmlLipNetwork::nextWords(Memory &memory, const std::vector<Beam> &beams, int step)
{
    const auto count = int64_t(beams.size());
    Graph graph;
    ggml_context *g = graph.get();
    Tensor tokens = input(g, GGML_TYPE_I32, count);
    Tensor position = input(g, GGML_TYPE_F32, kWidth);
    Tensor slots = step > 0 ? input(g, GGML_TYPE_I32, step * count) : nullptr;
    Tensor x = ggml_add(g, ggml_get_rows(g, weight("dec.embed_tokens.weight"), tokens), position);
    x = ggml_reshape_3d(g, x, kWidth, 1, count);
    for (int layer = 0; layer < kDecoderLayers; ++layer) {
        const std::string name = "dec." + std::to_string(layer);
        Tensor y = layerNorm(g, x, name + ".norm1", kDecoderEpsilon);
        // This word's go into memory, and after its beam's earlier ones.
        const auto remembered = [&](const char *projection, Tensor kept) {
            Tensor latest = linear(g, y, name + projection);
            Tensor place = ggml_view_2d(g, kept, kWidth, count, kept->nb[1], size_t(step * memory.beams) * kept->nb[1]);
            Tensor all = latest;
            if (slots) {
                Tensor earlier = ggml_reshape_3d(g, ggml_get_rows(g, kept, slots), kWidth, step, count);
                all = ggml_concat(g, earlier, latest, 1);
            }
            ggml_build_forward_expand(graph.nodes, all);
            ggml_build_forward_expand(graph.nodes, ggml_cpy(g, ggml_reshape_2d(g, latest, kWidth, count), place));
            return all;
        };
        Tensor keys = remembered(".attn.k_proj", memory.keys[size_t(layer)]);
        Tensor values = remembered(".attn.v_proj", memory.values[size_t(layer)]);
        x = ggml_add(g, x, attention(g, linear(g, y, name + ".attn.q_proj"), keys, values, name + ".attn"));
        y = linear(g, layerNorm(g, x, name + ".norm2", kDecoderEpsilon), name + ".cross.q_proj");
        x = ggml_add(g, x, attention(g, y, memory.videoKeys[size_t(layer)], memory.videoValues[size_t(layer)], name + ".cross"));
        y = linear(g, layerNorm(g, x, name + ".norm3", kDecoderEpsilon), name + ".fc1");
        x = ggml_add(g, x, linear(g, ggml_relu(g, y), name + ".fc2"));
    }
    x = ggml_mul_mat(g, weight("dec.embed_tokens.weight"), layerNorm(g, x, "dec.layer_norm", kDecoderEpsilon));
    x = ggml_log(g, ggml_soft_max(g, x));
    ggml_set_output(x);
    ggml_build_forward_expand(graph.nodes, x);
    compute(graph, [&] {
        std::vector<int32_t> latest;
        std::vector<int32_t> earlier;
        for (const Beam &beam : beams) {
            latest.push_back(beam.tokens.back());
            earlier.insert(earlier.end(), beam.slots.begin(), beam.slots.end());
        }
        ggml_backend_tensor_set(tokens, latest.data(), 0, ggml_nbytes(tokens));
        if (slots) {
            ggml_backend_tensor_set(slots, earlier.data(), 0, ggml_nbytes(slots));
        }
        const std::vector<float> where = wordPosition(step);
        ggml_backend_tensor_set(position, where.data(), 0, ggml_nbytes(position));
    });
    std::vector<float> likely(size_t(ggml_nelements(x)));
    ggml_backend_tensor_get(x, likely.data(), 0, ggml_nbytes(x));
    return likely;
}

std::string GgmlLipNetwork::read(const float *features, int count, int beam, const std::function<bool()> &shouldAbort)
{
    if (count == 0 || shouldAbort()) {
        return {};
    }
    Memory memory = encode(features, count, beam);
    std::vector<Beam> beams{{{kEndToken}, {}, 0}};
    // The best sentence finished so far, by its mean over its words.
    std::vector<int32_t> best;
    float bestScore = -std::numeric_limits<float>::infinity();
    int finished = 0;
    const int most = std::min(kMostTokens, count / 3 + 8);
    for (int step = 0; step < most && !beams.empty() && finished < beam; ++step) {
        if (shouldAbort()) {
            return {};
        }
        const std::vector<float> likely = nextWords(memory, beams, step);
        const int words = int(m_words.size());
        std::vector<std::pair<float, int>> candidates;
        for (int from = 0; from < int(beams.size()); ++from) {
            // Only the end may follow the last word there is room for.
            for (int word = kEndToken; word < (step + 1 < most ? words : kEndToken + 1); ++word) {
                if (word == kEndToken || word >= kSpecialTokens) {
                    const int candidate = from * words + word;
                    candidates.emplace_back(beams[size_t(from)].score + likely[size_t(candidate)], candidate);
                }
            }
        }
        const auto kept = std::min(candidates.size(), size_t(2 * beam));
        std::partial_sort(candidates.begin(), candidates.begin() + std::ptrdiff_t(kept), candidates.end(), std::greater<>());
        candidates.resize(kept);
        std::vector<Beam> next;
        for (const auto &[score, candidate] : candidates) {
            const int from = candidate / words;
            const int word = candidate % words;
            if (word == kEndToken) {
                ++finished;
                if (score / float(step + 1) > bestScore) {
                    bestScore = score / float(step + 1);
                    best = beams[size_t(from)].tokens;
                }
                continue;
            }
            Beam longer = beams[size_t(from)];
            longer.tokens.push_back(word);
            longer.slots.push_back(step * memory.beams + from);
            longer.score = score;
            next.push_back(std::move(longer));
            if (int(next.size()) == beam) {
                break;
            }
        }
        beams = std::move(next);
    }
    std::string text;
    for (size_t index = 1; index < best.size(); ++index) {
        text += m_words[size_t(best[index])];
    }
    // SentencePiece marks a word's start with U+2581.
    static const std::string start = "\xe2\x96\x81";
    for (size_t at = text.find(start); at != std::string::npos; at = text.find(start, at)) {
        text.replace(at, start.size(), at == 0 ? "" : " ");
    }
    return text;
}

} // namespace

std::unique_ptr<LipNetwork> LipNetwork::load(const std::string &path, ggml_backend_dev_t device, bool accelerators)
{
    return std::make_unique<GgmlLipNetwork>(path, device, accelerators);
}

} // namespace speecher
