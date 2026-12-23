#include "lips/FaceTracker.h"

#include "lips/GgmlHandles.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <numbers>
#include <stdexcept>

namespace speecher {
namespace {

// One of MediaPipe's networks, as the steps scripts/make-lip-model.py writes
// into the model file: seven numbers each.
class FaceNetwork {
public:
    FaceNetwork(const gguf_context *file, const ggml_context *weights, const std::string &name, int side, ggml_backend_t cpu)
        : m_cpu(cpu)
        , m_context(newContext(kNodes))
    {
        const auto key = [&](const std::string &what) {
            const int64_t index = gguf_find_key(file, ("tracker." + name + "." + what).c_str());
            if (index < 0) {
                throw std::runtime_error("the model file has no face tracker");
            }
            return index;
        };
        ggml_context *g = m_context.get();
        m_input = ggml_new_tensor_3d(g, GGML_TYPE_F32, 3, side, side);
        ggml_set_input(m_input);
        std::map<int32_t, ggml_tensor *> values{{int32_t(gguf_get_val_u32(file, key("input"))), m_input}};
        const auto weight = [&](int32_t number) {
            return ggml_get_tensor(const_cast<ggml_context *>(weights), ("tracker." + name + "." + std::to_string(number)).c_str());
        };
        const int64_t steps = key("steps");
        const auto *step = static_cast<const int32_t *>(gguf_get_arr_data(file, steps));
        for (const int32_t *end = step + gguf_get_arr_n(file, steps); step != end; step += kStepNumbers) {
            values[step[1]] = apply(g, step, values, weight);
        }
        ggml_cgraph *graph = ggml_new_graph_custom(g, kNodes, false);
        const int64_t outputs = key("outputs");
        for (size_t index = 0; index < gguf_get_arr_n(file, outputs); ++index) {
            ggml_tensor *output = values.at(static_cast<const int32_t *>(gguf_get_arr_data(file, outputs))[index]);
            ggml_set_output(output);
            ggml_build_forward_expand(graph, output);
            m_outputs.push_back(output);
        }
        m_graph = graph;
        m_allocator.reset(ggml_gallocr_new(ggml_backend_get_default_buffer_type(cpu)));
        if (!ggml_gallocr_alloc_graph(m_allocator.get(), graph)) {
            throw std::bad_alloc();
        }
    }

    // The picture by row, a pixel's red, green and blue side by side.
    void run(const std::vector<float> &pixels)
    {
        ggml_backend_tensor_set(m_input, pixels.data(), 0, ggml_nbytes(m_input));
        if (ggml_backend_graph_compute(m_cpu, m_graph) != GGML_STATUS_SUCCESS) {
            throw std::runtime_error("the face tracker stopped working");
        }
    }
    // By row, then column, then channel.
    const float *output(size_t index) const { return static_cast<const float *>(m_outputs[index]->data); }

private:
    static constexpr size_t kNodes = 1024;
    static constexpr int kStepNumbers = 7;
    enum Operation { Multiply, Convolve, ConvolveAlone, Prelu, Relu, Add, Widen, Pool };

    // What TensorFlow calls SAME: as many outputs as strides fit, the padding's
    // odd pixel at the end.
    static ggml_tensor *padded(ggml_context *g, ggml_tensor *x, int64_t kernel, int stride)
    {
        const auto padding = [&](int dimension) {
            const int64_t size = x->ne[dimension];
            return int(std::max(((size + stride - 1) / stride - 1) * stride + kernel - size, int64_t(0)));
        };
        const int across = padding(1);
        const int down = padding(2);
        return ggml_pad_ext(g, x, 0, 0, across / 2, across - across / 2, down / 2, down - down / 2, 0, 0);
    }

    // Values have a pixel's channels side by side, which makes the most common
    // step, a kernel of one pixel, a product of matrices.
    static ggml_tensor *channelsLast(ggml_context *g, ggml_tensor *x) { return ggml_cont(g, ggml_permute(g, x, 2, 0, 1, 3)); }
    static ggml_tensor *channelsFirst(ggml_context *g, ggml_tensor *x) { return ggml_cont(g, ggml_permute(g, x, 1, 2, 0, 3)); }

    // A negative number times its channel's slope. ggml has no operation for it,
    // and the several it would take are a quarter of the network's time.
    static void prelu(ggml_tensor *to, const ggml_tensor *x, const ggml_tensor *slopes, int thread, int threads, void *)
    {
        const int64_t channels = x->ne[0];
        const int64_t pixels = ggml_nelements(x) / channels;
        const auto *slope = static_cast<const float *>(slopes->data);
        for (int64_t pixel = pixels * thread / threads; pixel < pixels * (thread + 1) / threads; ++pixel) {
            const float *from = static_cast<const float *>(x->data) + pixel * channels;
            float *into = static_cast<float *>(to->data) + pixel * channels;
            for (int64_t channel = 0; channel < channels; ++channel) {
                into[channel] = from[channel] * (from[channel] < 0 ? slope[channel] : 1.0f);
            }
        }
    }

    template <typename Weight>
    static ggml_tensor *apply(ggml_context *g, const int32_t *step, const std::map<int32_t, ggml_tensor *> &values, const Weight &weight)
    {
        ggml_tensor *x = values.at(step[2]);
        const int stride = step[5];
        switch (Operation(step[0])) {
        case Multiply:
            return ggml_add(g, ggml_mul_mat(g, weight(step[3]), x), weight(step[4]));
        case Convolve: {
            ggml_tensor *kernel = weight(step[3]);
            x = channelsLast(g, step[6] != 0 ? padded(g, x, kernel->ne[0], stride) : x);
            return ggml_add(g, channelsFirst(g, ggml_conv_2d_direct(g, kernel, x, stride, stride, 0, 0, 1, 1)), weight(step[4]));
        }
        case ConvolveAlone: {
            ggml_tensor *kernel = weight(step[3]);
            x = ggml_permute(g, padded(g, x, kernel->ne[2], stride), 2, 0, 1, 3);
            x = ggml_conv_2d_dw_direct(g, ggml_permute(g, kernel, 2, 3, 0, 1), x, stride, stride, 0, 0, 1, 1);
            return ggml_add(g, channelsFirst(g, x), weight(step[4]));
        }
        case Prelu:
            return ggml_map_custom2(g, x, weight(step[3]), prelu, GGML_N_TASKS_MAX, nullptr);
        case Relu:
            return ggml_relu(g, x);
        case Add:
            return ggml_add(g, x, values.at(step[3]));
        case Widen:
            return ggml_pad(g, x, step[3], 0, 0, 0);
        case Pool:
            return channelsFirst(g, ggml_pool_2d(g, channelsLast(g, x), GGML_OP_POOL_MAX, 2, 2, 2, 2, 0, 0));
        }
        throw std::runtime_error("the model file is for a newer Speecher");
    }

    ggml_backend_t m_cpu;
    GgmlContext m_context;
    ggml_tensor *m_input = nullptr;
    std::vector<ggml_tensor *> m_outputs;
    ggml_cgraph *m_graph = nullptr;
    GgmlAllocator m_allocator;
};

// A square of the picture, turned by angle about its middle.
struct Square {
    Point middle;
    float side = 0;
    float angle = 0;

    // Where a point of the square is in the picture, from 0 to 1 across it.
    Point at(float x, float y) const
    {
        const float across = (x - 0.5f) * side;
        const float down = (y - 0.5f) * side;
        return {middle.x + across * std::cos(angle) - down * std::sin(angle),
                middle.y + across * std::sin(angle) + down * std::cos(angle)};
    }
};

constexpr int kDetectorSide = 128;
constexpr int kMeshSide = 256;
constexpr int kMeshPoints = 478;
// The mesh's outer corners of the right and the left eye.
constexpr int kRightEye = 33;
constexpr int kLeftEye = 263;
// A face with half its size around it, as the mesh was trained.
constexpr float kRoom = 1.5f;
// Both networks' scores before the sigmoid: 0 is as likely a face as not.
constexpr float kLeastScore = 0.0f;

// The square's pixels as the network takes them, from low to low + range.
std::vector<float> sampled(const Picture &rgb, const Square &square, int side, float low, float range)
{
    std::vector<float> pixels(size_t(3 * side * side));
    for (int y = 0; y < side; ++y) {
        for (int x = 0; x < side; ++x) {
            const Point from = square.at((float(x) + 0.5f) / float(side), (float(y) + 0.5f) / float(side));
            const float left = std::floor(from.x - 0.5f);
            const float top = std::floor(from.y - 0.5f);
            const float right = from.x - 0.5f - left;
            const float below = from.y - 0.5f - top;
            for (int channel = 0; channel < 3; ++channel) {
                const auto pixel = [&](int column, int row) {
                    const bool inside = column >= 0 && row >= 0 && column < rgb.width && row < rgb.height;
                    return inside ? float(rgb.pixels[size_t(row) * size_t(rgb.stride) + size_t(3 * column + channel)]) : 0.0f;
                };
                const float upper = pixel(int(left), int(top)) * (1 - right) + pixel(int(left) + 1, int(top)) * right;
                const float lower = pixel(int(left), int(top) + 1) * (1 - right) + pixel(int(left) + 1, int(top) + 1) * right;
                pixels[size_t((y * side + x) * 3 + channel)] = low + (upper * (1 - below) + lower * below) / 255.0f * range;
            }
        }
    }
    return pixels;
}

float angleBetween(Point rightEye, Point leftEye)
{
    return std::atan2(leftEye.y - rightEye.y, leftEye.x - rightEye.x);
}

class MediaPipeTracker final : public FaceTracker {
public:
    explicit MediaPipeTracker(const std::string &modelPath)
        : m_file(modelPath, GgmlFile::Part::FaceTracker)
        , m_cpu(openCpu(ggml_backend_dev_by_type(GGML_BACKEND_DEVICE_TYPE_CPU), 2))
        , m_buffer(m_file.loadWeights(ggml_backend_get_default_buffer_type(m_cpu.get())))
        , m_detector(m_file.file(), m_file.weights(), "detector", kDetectorSide, m_cpu.get())
        , m_mesh(m_file.file(), m_file.weights(), "mesh", kMeshSide, m_cpu.get())
    {
    }

    std::vector<Point> track(const Picture &rgb) override
    {
        const bool known = m_face.has_value();
        std::vector<Point> points = known ? meshIn(rgb, *m_face) : std::vector<Point>{};
        if (points.empty()) {
            m_face = detected(rgb);
            points = m_face ? meshIn(rgb, *m_face) : std::vector<Point>{};
        }
        m_face = points.empty() ? std::nullopt : std::optional(around(points));
        return points;
    }

private:
    std::vector<Point> meshIn(const Picture &rgb, const Square &face)
    {
        m_mesh.run(sampled(rgb, face, kMeshSide, 0, 1));
        if (m_mesh.output(1)[0] < kLeastScore) {
            return {};
        }
        std::vector<Point> points;
        for (int point = 0; point < kMeshPoints; ++point) {
            // Three numbers each, the third how far away.
            const float *at = m_mesh.output(0) + 3 * point;
            points.push_back(face.at(at[0] / float(kMeshSide), at[1] / float(kMeshSide)));
        }
        return points;
    }

    // The likeliest face in the picture.
    std::optional<Square> detected(const Picture &rgb)
    {
        const auto longer = float(std::max(rgb.width, rgb.height));
        const Square whole{{float(rgb.width) / 2, float(rgb.height) / 2}, longer, 0};
        m_detector.run(sampled(rgb, whole, kDetectorSide, -1, 2));
        float best = kLeastScore;
        std::optional<Square> face;
        // It looks from 16 by 16 places with 2 sizes each, then 8 by 8 with 6.
        const std::array<std::array<int, 2>, 2> grids{{{16, 2}, {8, 6}}};
        for (size_t grid = 0; grid < grids.size(); ++grid) {
            const auto [across, sizes] = grids[grid];
            const float *scores = m_detector.output(grid);
            const float *boxes = m_detector.output(grid + 2);
            for (int place = 0; place < across * across; ++place) {
                for (int size = 0; size < sizes; ++size) {
                    const float score = scores[place * sizes + size];
                    if (score <= best) {
                        continue;
                    }
                    best = score;
                    // The box's middle and size, then six points from the right eye and the left.
                    const auto number = [&](int which) {
                        return boxes[(place * sizes + size) * 16 + which] / float(kDetectorSide);
                    };
                    const auto from = [&](int which) {
                        return whole.at((float(place % across) + 0.5f) / float(across) + number(which),
                                        (float(place / across) + 0.5f) / float(across) + number(which + 1));
                    };
                    face = Square{from(0), std::max(number(2), number(3)) * longer * kRoom, angleBetween(from(4), from(6))};
                }
            }
        }
        return face;
    }

    // Where to look for the mesh in the next frame.
    static Square around(const std::vector<Point> &points)
    {
        const float angle = angleBetween(points[kRightEye], points[kLeftEye]);
        // The box around the points once the head is upright.
        Point least{1e9f, 1e9f};
        Point most{-1e9f, -1e9f};
        for (const Point &point : points) {
            const Point upright{point.x * std::cos(angle) + point.y * std::sin(angle),
                                point.y * std::cos(angle) - point.x * std::sin(angle)};
            least = {std::min(least.x, upright.x), std::min(least.y, upright.y)};
            most = {std::max(most.x, upright.x), std::max(most.y, upright.y)};
        }
        const Point middle{(least.x + most.x) / 2, (least.y + most.y) / 2};
        return {{middle.x * std::cos(angle) - middle.y * std::sin(angle), middle.x * std::sin(angle) + middle.y * std::cos(angle)},
                std::max(most.x - least.x, most.y - least.y) * kRoom,
                angle};
    }

    GgmlFile m_file;
    GgmlBackend m_cpu;
    GgmlBuffer m_buffer;
    FaceNetwork m_detector;
    FaceNetwork m_mesh;
    std::optional<Square> m_face;
};

} // namespace

std::unique_ptr<FaceTracker> FaceTracker::load(const std::string &modelPath)
{
    return std::make_unique<MediaPipeTracker>(modelPath);
}

} // namespace speecher
