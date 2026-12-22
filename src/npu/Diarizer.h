#pragma once

#include "Matrices.h"

#include <immintrin.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// One step of Nemotron 3 Diarization, as transcribe.cpp's run_step computes it,
// with the products of its 31 transformer layers handed to the NPU. The rest,
// attention first of all, runs on kThreads of the CPU.
namespace speecher::npu {

constexpr int kWidth = 512;
constexpr int kHeads = 8;
constexpr int kHeadWidth = kWidth / kHeads;
constexpr int kHidden = 2048;
constexpr int kLayers = 31;
constexpr int kStackedMel = 1024;
constexpr int kHeadSize = 192;
constexpr int kUpsampling = 8;
constexpr int kSpeakers = 8;

// y = x * weight + bias for one of a layer's products.
struct Product {
    const char *weight;
    // Null for none.
    const char *bias;
    int in;
    int out;
    bool gelu = false;
};
constexpr Product kProducts[] = {
    {"attn.qkv.weight", nullptr, kWidth, 3 * kWidth},
    {"attn.out.weight", "attn.out.bias", kWidth, kWidth},
    {"ff.in.weight", "ff.in.bias", kWidth, kHidden, true},
    {"ff.out.weight", "ff.out.bias", kHidden, kWidth},
};
enum ProductKind { QueryKeyValue, AttentionOut, HiddenIn, HiddenOut };

// A tensor of the model's file by name; throws where it has none of count floats.
using Tensors = std::function<std::vector<float>(const std::string &name, size_t count)>;
// Computes a layer's product for rows rows of x into y, both without gaps.
using RunProduct = std::function<void(int layer, ProductKind kind, const float *x, int rows, float *y)>;

inline std::string layerTensor(int layer, const char *name)
{
    return "enc.blocks." + std::to_string(layer) + "." + name;
}

class Diarizer {
public:
    Diarizer(const Tensors &tensors, RunProduct product)
        : m_product(std::move(product))
        , m_melIn(tensors("enc.pre_encode.proj.weight", kStackedMel * kWidth))
        , m_embedded(tensors, "enc.embed.norm")
        , m_final(tensors, "enc.final_norm")
        , m_narrow(tensors, "diar.encoder_proj", kWidth, kHeadSize)
        , m_hidden(tensors, "diar.fc1", kHeadSize, kHeadSize)
        , m_speakers(tensors, "diar.single_spk_head", kHeadSize, kSpeakers)
        , m_upsample(tensors("diar.upsample.conv.weight", 3 * kHeadSize * kHeadSize * kUpsampling))
        , m_upsampleBias(tensors("diar.upsample.conv.bias", kHeadSize * kUpsampling))
    {
        for (int layer = 0; layer < kLayers; ++layer) {
            m_beforeAttention.emplace_back(tensors, layerTensor(layer, "norm_1"));
            m_beforeHidden.emplace_back(tensors, layerTensor(layer, "norm_2"));
        }
        // The convolution as a product over three frames side by side.
        std::vector<float> flat(m_upsample.size());
        for (int out = 0; out < kHeadSize * kUpsampling; ++out) {
            for (int in = 0; in < kHeadSize; ++in) {
                for (int frame = 0; frame < 3; ++frame) {
                    flat[size_t(out * 3 + frame) * kHeadSize + in] = m_upsample[size_t(out * kHeadSize + in) * 3 + frame];
                }
            }
        }
        m_upsample = std::move(flat);
    }

    // mel: added rows of 8 mel frames each. previous: earlier rows' embeddings.
    // embeddings gets the added rows', probabilities every speaker's for each of
    // the 8 output frames of all rows.
    void step(const float *mel, int added, const float *previous, int earlier, float *embeddings, float *probabilities)
    {
        const int rows = earlier + added;
        multiply(m_melIn.data(), nullptr, kStackedMel, kWidth, mel, added, embeddings);
        m_x.assign(previous, previous + size_t(earlier) * kWidth);
        m_x.insert(m_x.end(), embeddings, embeddings + size_t(added) * kWidth);
        m_embedded.apply(m_x.data(), m_x.data(), rows);

        m_normed.resize(m_x.size());
        m_out.resize(size_t(rows) * kHidden);
        for (int layer = 0; layer < kLayers; ++layer) {
            m_beforeAttention[size_t(layer)].apply(m_x.data(), m_normed.data(), rows);
            m_product(layer, QueryKeyValue, m_normed.data(), rows, m_out.data());
            attend(m_out.data(), rows, m_normed.data());
            m_product(layer, AttentionOut, m_normed.data(), rows, m_out.data());
            add(m_out.data());

            m_beforeHidden[size_t(layer)].apply(m_x.data(), m_normed.data(), rows);
            m_product(layer, HiddenIn, m_normed.data(), rows, m_out.data());
            m_hiddenIn.assign(m_out.begin(), m_out.begin() + ptrdiff_t(rows) * kHidden);
            m_product(layer, HiddenOut, m_hiddenIn.data(), rows, m_out.data());
            add(m_out.data());
        }
        m_final.apply(m_x.data(), m_x.data(), rows);
        speak(rows, probabilities);
    }

private:
    // Of count numbers, a multiple of 16, which part gives 16 at a time. Written
    // out because MSVC ignores omp simd's reductions.
    template<typename Part>
    static float sum(int count, Part part)
    {
        __m512 total = _mm512_setzero_ps();
        for (int i = 0; i < count; i += 16) total = _mm512_add_ps(total, part(i));
        return _mm512_reduce_add_ps(total);
    }

    struct Norm {
        Norm(const Tensors &tensors, const std::string &name)
            : weight(tensors(name + ".weight", kWidth))
            , bias(tensors(name + ".bias", kWidth))
        {
        }
        void apply(const float *in, float *out, int rows) const
        {
#pragma omp parallel for num_threads(kThreads) schedule(static)
            for (int row = 0; row < rows; ++row) {
                const float *x = in + size_t(row) * kWidth;
                float *y = out + size_t(row) * kWidth;
                const float mean = sum(kWidth, [x](int i) { return _mm512_loadu_ps(x + i); }) / kWidth;
                const float squares = sum(kWidth, [x, mean](int i) {
                    const __m512 off = _mm512_sub_ps(_mm512_loadu_ps(x + i), _mm512_set1_ps(mean));
                    return _mm512_mul_ps(off, off);
                });
                const float scale = 1.0f / std::sqrt(squares / kWidth + 1e-5f);
#pragma omp simd
                for (int i = 0; i < kWidth; ++i) y[i] = (x[i] - mean) * scale * weight[size_t(i)] + bias[size_t(i)];
            }
        }
        std::vector<float> weight;
        std::vector<float> bias;
    };

    struct Linear {
        Linear(const Tensors &tensors, const std::string &name, int in, int out)
            : in(in)
            , out(out)
            , weight(tensors(name + ".weight", in * out))
            , bias(tensors(name + ".bias", out))
        {
        }
        void apply(const float *x, int rows, float *y) const { multiply(weight.data(), bias.data(), in, out, x, rows, y); }
        int in;
        int out;
        std::vector<float> weight;
        std::vector<float> bias;
    };

    static float dot(const float *a, const float *b, int count)
    {
        return sum(count, [a, b](int i) { return _mm512_mul_ps(_mm512_loadu_ps(a + i), _mm512_loadu_ps(b + i)); });
    }

    static void multiply(const float *weight, const float *bias, int in, int out, const float *x, int rows, float *y)
    {
#pragma omp parallel for num_threads(kThreads) schedule(static)
        for (int row = 0; row < rows; ++row) {
            for (int o = 0; o < out; ++o) {
                y[size_t(row) * out + o] = dot(weight + size_t(o) * in, x + size_t(row) * in, in) + (bias ? bias[o] : 0);
            }
        }
    }

    void add(const float *change)
    {
#pragma omp simd
        for (int i = 0; i < int(m_x.size()); ++i) m_x[size_t(i)] += change[i];
    }

    // The angles of rotary positions up to rows.
    void rotateUpTo(int rows)
    {
        constexpr int half = kHeadWidth / 2;
        for (int row = int(m_cos.size()) / half; row < rows; ++row) {
            for (int i = 0; i < half; ++i) {
                const double angle = row * std::pow(10000.0, -2.0 * i / kHeadWidth);
                m_cos.push_back(float(std::cos(angle)));
                m_sin.push_back(float(std::sin(angle)));
            }
        }
    }

    static __m512 exponential(__m512 x)
    {
        const __m512 scaled = _mm512_mul_ps(_mm512_max_ps(x, _mm512_set1_ps(-87.0f)), _mm512_set1_ps(1.44269504f));
        const __m512 whole = _mm512_roundscale_ps(scaled, 0);
        const __m512 rest = _mm512_mul_ps(_mm512_sub_ps(scaled, whole), _mm512_set1_ps(0.69314718f));
        __m512 sum = _mm512_set1_ps(1.0f / 720);
        for (const float term : {1.0f / 120, 1.0f / 24, 1.0f / 6, 0.5f, 1.0f, 1.0f}) {
            sum = _mm512_fmadd_ps(sum, rest, _mm512_set1_ps(term));
        }
        return _mm512_scalef_ps(sum, whole);
    }

    // Attention of every row to every row, from rows of [q | k | v].
    void attend(const float *qkv, int rows, float *out)
    {
        constexpr int half = kHeadWidth / 2;
        constexpr int block = 64;
        rotateUpTo(rows);
        const int blocks = (rows + block - 1) / block;
        const int padded = (rows + 15) / 16 * 16;
        const size_t each = size_t(kHeads) * size_t(rows) * kHeadWidth;
        m_query.resize(each);
        m_value.resize(each);
        // Keys by column, so one query meets 16 rows at a time.
        m_key.assign(size_t(kHeads) * kHeadWidth * size_t(padded), 0.0f);
#pragma omp parallel num_threads(kThreads)
        {
#pragma omp for schedule(static)
            for (int head = 0; head < kHeads; ++head) {
                for (int row = 0; row < rows; ++row) {
                    const float *q = qkv + size_t(row) * 3 * kWidth + head * kHeadWidth;
                    const float *k = q + kWidth;
                    const float *cosines = &m_cos[size_t(row) * half];
                    const float *sines = &m_sin[size_t(row) * half];
                    float *query = &m_query[(size_t(head) * rows + row) * kHeadWidth];
                    float *key = &m_key[size_t(head) * kHeadWidth * padded + row];
                    for (int i = 0; i < half; ++i) {
                        query[i] = q[i] * cosines[i] - q[i + half] * sines[i];
                        query[i + half] = q[i] * sines[i] + q[i + half] * cosines[i];
                        key[size_t(i) * padded] = k[i] * cosines[i] - k[i + half] * sines[i];
                        key[size_t(i + half) * padded] = k[i] * sines[i] + k[i + half] * cosines[i];
                    }
                    std::copy_n(q + 2 * kWidth, kHeadWidth, &m_value[(size_t(head) * rows + row) * kHeadWidth]);
                }
            }
#pragma omp for schedule(dynamic)
            for (int part = 0; part < kHeads * blocks; ++part) {
                const int first = part % blocks * block;
                attendRows(part / blocks, first, std::min(rows, first + block), rows, padded, out);
            }
        }
    }

    void attendRows(int head, int first, int last, int rows, int padded, float *out) const
    {
        const float *key = &m_key[size_t(head) * kHeadWidth * padded];
        const float *value = &m_value[size_t(head) * rows * kHeadWidth];
        const __m512 scale = _mm512_set1_ps(1.0f / std::sqrt(float(kHeadWidth)));
        std::vector<float> weights(static_cast<size_t>(padded));
        for (int row = first; row < last; ++row) {
            const float *query = &m_query[(size_t(head) * rows + row) * kHeadWidth];
            __m512 most = _mm512_set1_ps(-1e30f);
            for (int at = 0; at < padded; at += 64) {
                const int lanes = std::min(64, padded - at) / 16;
                __m512 sums[4] = {_mm512_setzero_ps(), _mm512_setzero_ps(), _mm512_setzero_ps(), _mm512_setzero_ps()};
                for (int i = 0; i < kHeadWidth; ++i) {
                    const __m512 q = _mm512_set1_ps(query[i]);
                    for (int lane = 0; lane < lanes; ++lane) {
                        sums[lane] = _mm512_fmadd_ps(q, _mm512_loadu_ps(key + size_t(i) * padded + at + 16 * lane), sums[lane]);
                    }
                }
                for (int lane = 0; lane < lanes; ++lane) {
                    const __m512 score = _mm512_mul_ps(sums[lane], scale);
                    _mm512_storeu_ps(&weights[size_t(at + 16 * lane)], score);
                    most = _mm512_mask_max_ps(most, present(at + 16 * lane, rows), most, score);
                }
            }
            most = _mm512_set1_ps(_mm512_reduce_max_ps(most));
            __m512 total = _mm512_setzero_ps();
            for (int at = 0; at < padded; at += 16) {
                const __m512 score = _mm512_sub_ps(_mm512_loadu_ps(&weights[size_t(at)]), most);
                const __m512 weight = _mm512_maskz_mov_ps(present(at, rows), exponential(score));
                _mm512_storeu_ps(&weights[size_t(at)], weight);
                total = _mm512_add_ps(total, weight);
            }
            const float share = 1.0f / _mm512_reduce_add_ps(total);
            __m512 sums[4] = {_mm512_setzero_ps(), _mm512_setzero_ps(), _mm512_setzero_ps(), _mm512_setzero_ps()};
            for (int other = 0; other < rows; ++other) {
                const __m512 weight = _mm512_set1_ps(weights[size_t(other)] * share);
                for (int lane = 0; lane < 4; ++lane) {
                    sums[lane] = _mm512_fmadd_ps(weight, _mm512_loadu_ps(value + size_t(other) * kHeadWidth + 16 * lane), sums[lane]);
                }
            }
            for (int lane = 0; lane < 4; ++lane) {
                _mm512_storeu_ps(out + size_t(row) * kWidth + head * kHeadWidth + 16 * lane, sums[lane]);
            }
        }
    }

    // The lanes from at that hold rows rather than padding.
    static __mmask16 present(int at, int rows)
    {
        return at + 16 <= rows ? __mmask16(0xffff) : __mmask16((1u << std::max(0, rows - at)) - 1);
    }

    // Who speaks in each output frame, from the last layer.
    void speak(int rows, float *probabilities)
    {
        constexpr int wide = 3 * kHeadSize;
        // A frame of zeros on either side.
        m_narrowed.assign(size_t(rows + 2) * kHeadSize, 0.0f);
        m_narrow.apply(m_x.data(), rows, &m_narrowed[kHeadSize]);
        std::vector<float> around(size_t(rows) * wide);
        for (int row = 0; row < rows; ++row) {
            std::copy_n(&m_narrowed[size_t(row) * kHeadSize], wide, &around[size_t(row) * wide]);
        }
        const int frames = rows * kUpsampling;
        std::vector<float> upsampled(size_t(frames) * kHeadSize);
        std::vector<float> hidden(upsampled.size());
        multiply(m_upsample.data(), m_upsampleBias.data(), wide, kHeadSize * kUpsampling, around.data(), rows, upsampled.data());
        for (float &value : upsampled) value = std::max(0.0f, value);
        m_hidden.apply(upsampled.data(), frames, hidden.data());
        for (float &value : hidden) value = std::max(0.0f, value);
        m_speakers.apply(hidden.data(), frames, probabilities);
        for (int i = 0; i < frames * kSpeakers; ++i) probabilities[i] = 1.0f / (1.0f + std::exp(-probabilities[i]));
    }

    RunProduct m_product;
    std::vector<float> m_melIn;
    Norm m_embedded;
    Norm m_final;
    std::vector<Norm> m_beforeAttention;
    std::vector<Norm> m_beforeHidden;
    Linear m_narrow;
    Linear m_hidden;
    Linear m_speakers;
    std::vector<float> m_upsample;
    std::vector<float> m_upsampleBias;

    std::vector<float> m_x;
    std::vector<float> m_normed;
    std::vector<float> m_out;
    std::vector<float> m_hiddenIn;
    std::vector<float> m_cos;
    std::vector<float> m_sin;
    std::vector<float> m_query;
    std::vector<float> m_key;
    std::vector<float> m_value;
    std::vector<float> m_narrowed;
};

} // namespace speecher::npu
