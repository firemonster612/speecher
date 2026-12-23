#include "lips/LipCrops.h"

#include <algorithm>
#include <cmath>
#include <span>
#include <utility>

namespace speecher {
namespace {

constexpr int64_t kFrameMs = 1000 / LipNetwork::kFramesPerSecond;
// The frames on either side that steady a crop.
constexpr size_t kSteadying = 6;
// How long the last points stand in for a face the tracker lost.
constexpr int64_t kFaceLostMs = 400;
// From picture to picture, at a little over 20 a second.
constexpr int64_t kSlowCameraMs = 45;
// How far back the mouth's motion looks.
constexpr int64_t kMotionMs = 190;
// The motion of a mouth in full speech, of the distance between the eyes.
constexpr float kFullSpeech = 0.1f;

// The upright face the network was trained on, 256 pixels square: where its
// right eye, left eye, nose and mouth are.
constexpr int kCanvas = 256;
constexpr std::array<Point, 4> kUpright{{{102.074f, 94.272f}, {156.361f, 93.578f}, {129.004f, 135.903f}, {129.313f, 157.823f}}};

// Which of the mesh's points make up each.
constexpr int kRightEye[] = {33, 133, 144, 145, 153, 154, 155, 157, 158, 159, 160, 161, 163, 173, 246, 7};
constexpr int kLeftEye[] = {263, 362, 373, 374, 380, 381, 382, 384, 385, 386, 387, 388, 390, 398, 466, 249};
constexpr int kNose[] = {97, 98, 2, 326, 327};
constexpr int kLips[] = {0,   13,  14,  17,  37,  39,  40,  61,  78,  80,  81,  82,  84,  87,
                         88,  91,  95,  146, 178, 181, 185, 191, 267, 269, 270, 291, 308, 310,
                         311, 312, 314, 317, 318, 321, 324, 375, 402, 405, 409, 415};
constexpr int kUpperLip = 13;
constexpr int kLowerLip = 14;
constexpr int kMouthLeft = 61;
constexpr int kMouthRight = 291;
constexpr int kEyeRight = 33;
constexpr int kEyeLeft = 263;

Point meanOf(const std::vector<Point> &points, std::span<const int> which)
{
    Point sum;
    for (const int index : which) {
        sum.x += points[size_t(index)].x;
        sum.y += points[size_t(index)].y;
    }
    return {sum.x / float(which.size()), sum.y / float(which.size())};
}

Point meanOf(const std::array<Point, 4> &points)
{
    Point sum;
    for (const Point &point : points) {
        sum.x += point.x / 4;
        sum.y += point.y / 4;
    }
    return sum;
}

float distance(Point a, Point b)
{
    return std::hypot(a.x - b.x, a.y - b.y);
}

// The turn, scale and shift that bring one set of points nearest another.
struct Similarity {
    float a = 1;
    float b = 0;
    Point from;
    Point to;

    Similarity(const std::array<Point, 4> &source, const std::array<Point, 4> &target)
        : from(meanOf(source))
        , to(meanOf(target))
    {
        float along = 0;
        float across = 0;
        float size = 0;
        for (size_t index = 0; index < source.size(); ++index) {
            const Point s{source[index].x - from.x, source[index].y - from.y};
            const Point t{target[index].x - to.x, target[index].y - to.y};
            along += s.x * t.x + s.y * t.y;
            across += s.x * t.y - s.y * t.x;
            size += s.x * s.x + s.y * s.y;
        }
        if (size > 0) {
            a = along / size;
            b = across / size;
        }
    }
    Point operator()(Point p) const
    {
        const Point s{p.x - from.x, p.y - from.y};
        return {a * s.x - b * s.y + to.x, b * s.x + a * s.y + to.y};
    }
};

// side pixels square, each the mean of what it covers of the canvas.
void shrink(const std::vector<float> &canvas, int side, uint8_t *to)
{
    const float scale = float(kCanvas) / float(side);
    // How much of canvas pixel `pixel` the output's pixel `index` covers.
    const auto covered = [scale](int index, int pixel) {
        return std::max(0.0f, std::min(float(index + 1) * scale, float(pixel + 1)) - std::max(float(index) * scale, float(pixel)));
    };
    const auto first = [scale](int index) { return int(float(index) * scale); };
    const auto past = [scale](int index) { return std::min(int(std::ceil(float(index + 1) * scale)), kCanvas); };
    std::vector<float> narrow(size_t(kCanvas * side));
    for (int y = 0; y < kCanvas; ++y) {
        for (int x = 0; x < side; ++x) {
            for (int from = first(x); from < past(x); ++from) {
                narrow[size_t(y * side + x)] += canvas[size_t(y * kCanvas + from)] * covered(x, from) / scale;
            }
        }
    }
    for (int y = 0; y < side; ++y) {
        for (int x = 0; x < side; ++x) {
            float sum = 0;
            for (int from = first(y); from < past(y); ++from) {
                sum += narrow[size_t(from * side + x)] * covered(y, from) / scale;
            }
            to[y * side + x] = uint8_t(std::lround(sum));
        }
    }
}

// A dim crop's grain smoothed out, and its brightness and contrast brought to
// what the network was trained on. In simulated poor light that takes the words
// it gets wrong from 40% to 26%; a crop in good light is left as it is, and one
// between gets some of it, so the light doesn't flicker from frame to frame.
void relight(uint8_t *crop)
{
    constexpr int kSide = LipNetwork::kCropSide;
    constexpr float kDimContrast = 0.08f * 255;
    constexpr float kLitContrast = 0.1f * 255;
    constexpr float kBrightness = LipNetwork::kPixelMean * 255;
    constexpr float kContrast = LipNetwork::kPixelDeviation * 255;
    float sum = 0;
    float squares = 0;
    for (int at = 0; at < LipNetwork::kCropBytes; ++at) {
        sum += float(crop[at]);
        squares += float(crop[at]) * float(crop[at]);
    }
    const float mean = sum / float(LipNetwork::kCropBytes);
    const float contrast = std::sqrt(std::max(0.0f, squares / float(LipNetwork::kCropBytes) - mean * mean));
    if (contrast >= kLitContrast || contrast < 1) {
        return;
    }
    const float share = std::min(1.0f, (kLitContrast - contrast) / (kLitContrast - kDimContrast));
    const std::vector<uint8_t> dim(crop, crop + LipNetwork::kCropBytes);
    const auto at = [&dim](int x, int y) {
        return float(dim[size_t(std::clamp(y, 0, kSide - 1) * kSide + std::clamp(x, 0, kSide - 1))]);
    };
    for (int y = 0; y < kSide; ++y) {
        for (int x = 0; x < kSide; ++x) {
            const float smooth = (4 * at(x, y) + 2 * (at(x - 1, y) + at(x + 1, y) + at(x, y - 1) + at(x, y + 1)) + at(x - 1, y - 1)
                                  + at(x + 1, y - 1) + at(x - 1, y + 1) + at(x + 1, y + 1)) / 16;
            const float lit = (smooth - mean) / contrast * kContrast + kBrightness;
            crop[y * kSide + x] = uint8_t(std::lround(std::lerp(at(x, y), std::clamp(lit, 0.0f, 255.0f), share)));
        }
    }
}

} // namespace

bool LipCrops::wantsPoints(int64_t milliseconds) const
{
    return !m_last || !m_between.empty() || m_last->time > m_faceTime || milliseconds - m_last->time > kSlowCameraMs;
}

// How far the lips opened, closed or stretched over the last few frames.
void LipCrops::noteMotion(const std::vector<Point> &points, int64_t milliseconds)
{
    const float eyes = std::max(1.0f, distance(points[kEyeRight], points[kEyeLeft]));
    m_mouths.push_back({milliseconds, distance(points[kUpperLip], points[kLowerLip]) / eyes,
                        distance(points[kMouthLeft], points[kMouthRight]) / eyes});
    // Three at least, as a slow camera has no more in that time.
    while (m_mouths.size() > 3 && m_mouths.front().time < milliseconds - kMotionMs) {
        m_mouths.pop_front();
    }
    const auto spread = [this](float Mouth::*measure) {
        const auto [least, most] = std::ranges::minmax(m_mouths, {}, measure);
        return most.*measure - least.*measure;
    };
    m_motion = m_mouths.size() < 3
        ? 0
        : std::min(1.0f, std::max(spread(&Mouth::open), 0.58f * spread(&Mouth::wide)) / kFullSpeech);
}

void LipCrops::add(const Picture &rgb, const std::optional<std::vector<Point>> &points, int64_t milliseconds)
{
    if (m_time && milliseconds <= *m_time) {
        return;
    }
    const bool face = points && !points->empty();
    // A camera that stood still that long lost it as well.
    if (m_last && milliseconds - (face ? m_last->time : m_faceTime) > kFaceLostMs) {
        finish();
        std::vector<uint8_t> lost(kLipFrameBytes);
        lost.back() = kFaceLost;
        m_take(lost);
    }
    m_time = milliseconds;
    if (face) {
        m_faceTime = milliseconds;
        noteMotion(*points, milliseconds);
    } else if (!m_last) {
        return;
    }
    Frame frame{std::vector<uint8_t>(size_t(rgb.width) * size_t(rgb.height)), rgb.width, rgb.height, milliseconds, {},
                uint8_t(std::lround(m_motion * kMostMotion))};
    for (int y = 0; y < rgb.height; ++y) {
        const uint8_t *row = rgb.pixels + size_t(y) * size_t(rgb.stride);
        for (int x = 0; x < rgb.width; ++x) {
            const uint8_t *pixel = row + 3 * x;
            frame.grey[size_t(y) * size_t(rgb.width) + size_t(x)] = uint8_t((299 * pixel[0] + 587 * pixel[1] + 114 * pixel[2] + 500) / 1000);
        }
    }
    if (!points) {
        m_between.push_back(std::move(frame));
        return;
    }
    frame.anchors = points->empty() ? m_last->anchors
                                    : Anchors{meanOf(*points, kRightEye), meanOf(*points, kLeftEye), meanOf(*points, kNose), meanOf(*points, kLips)};
    for (Frame &between : std::exchange(m_between, {})) {
        const float along = float(between.time - m_last->time) / float(milliseconds - m_last->time);
        for (size_t anchor = 0; anchor < frame.anchors.size(); ++anchor) {
            between.anchors[anchor] = {std::lerp(m_last->anchors[anchor].x, frame.anchors[anchor].x, along),
                                       std::lerp(m_last->anchors[anchor].y, frame.anchors[anchor].y, along)};
        }
        addPlaced(std::move(between));
    }
    addPlaced(std::move(frame));
}

void LipCrops::addPlaced(Frame frame)
{
    if (!m_due) {
        m_due = frame.time;
    }
    // Each of our frames is the camera's nearest in time.
    for (; *m_due <= frame.time; *m_due += kFrameMs) {
        place(m_last && *m_due - m_last->time < frame.time - *m_due ? *m_last : frame);
    }
    m_last = std::move(frame);
}

void LipCrops::place(const Frame &frame)
{
    m_frames.push_back(frame);
    if (m_frames.size() > m_sent + kSteadying) {
        crop(m_sent++);
    }
    // Only its points steady the frames after, but they are few.
    if (m_sent > kSteadying) {
        m_frames.pop_front();
        --m_sent;
    }
}

void LipCrops::finish()
{
    while (m_sent < m_frames.size()) {
        crop(m_sent++);
    }
    reset();
}

void LipCrops::reset()
{
    m_frames.clear();
    m_sent = 0;
    m_due.reset();
    m_last.reset();
    m_time.reset();
    m_between.clear();
    m_mouths.clear();
    m_motion = 0;
}

void LipCrops::crop(size_t index)
{
    const Frame &frame = m_frames[index];
    // As many frames before as after, so a moving head isn't left behind.
    const size_t around = std::min({kSteadying, index, m_frames.size() - 1 - index});
    Anchors steady{};
    for (size_t other = index - around; other <= index + around; ++other) {
        for (size_t anchor = 0; anchor < steady.size(); ++anchor) {
            steady[anchor].x += m_frames[other].anchors[anchor].x / float(2 * around + 1);
            steady[anchor].y += m_frames[other].anchors[anchor].y / float(2 * around + 1);
        }
    }
    // Only the face's shape is steadied; it stays where this frame has it.
    const Point here = meanOf(frame.anchors);
    const Point there = meanOf(steady);
    for (Point &anchor : steady) {
        anchor = {anchor.x + here.x - there.x, anchor.y + here.y - there.y};
    }

    const Similarity toFrame(kUpright, steady);
    std::vector<float> canvas(size_t(kCanvas * kCanvas));
    for (int y = 0; y < kCanvas; ++y) {
        for (int x = 0; x < kCanvas; ++x) {
            const Point from = toFrame({float(x), float(y)});
            const float left = std::floor(from.x);
            const float top = std::floor(from.y);
            const float right = from.x - left;
            const float below = from.y - top;
            const auto pixel = [&](int column, int row) {
                const bool inside = column >= 0 && row >= 0 && column < frame.width && row < frame.height;
                return inside ? float(frame.grey[size_t(row) * size_t(frame.width) + size_t(column)]) : 0.0f;
            };
            const float upper = pixel(int(left), int(top)) * (1 - right) + pixel(int(left) + 1, int(top)) * right;
            const float lower = pixel(int(left), int(top) + 1) * (1 - right) + pixel(int(left) + 1, int(top) + 1) * right;
            canvas[size_t(y * kCanvas + x)] = upper * (1 - below) + lower * below;
        }
    }

    constexpr int kSide = LipNetwork::kCropSide;
    std::vector<uint8_t> lipFrame(kLipFrameBytes);
    const Point mouth = Similarity(steady, kUpright)(steady[3]);
    const auto start = [](float middle) {
        return int(std::lround(std::clamp(middle, float(kSide) / 2, float(kCanvas - kSide / 2)))) - kSide / 2;
    };
    for (int y = 0; y < kSide; ++y) {
        for (int x = 0; x < kSide; ++x) {
            lipFrame[size_t(y * kSide + x)] =
                uint8_t(std::lround(canvas[size_t((start(mouth.y) + y) * kCanvas + start(mouth.x) + x)]));
        }
    }
    shrink(canvas, kSide, lipFrame.data() + LipNetwork::kCropBytes);
    relight(lipFrame.data());
    relight(lipFrame.data() + LipNetwork::kCropBytes);
    lipFrame.back() = frame.motion;
    m_take(lipFrame);
}

} // namespace speecher
