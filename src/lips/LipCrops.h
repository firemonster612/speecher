#pragma once

#include "lips/FaceTracker.h"
#include "lips/LipNetwork.h"

#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <vector>

namespace speecher {

// A frame as the camera input sends it on: the mouth's crop, the face's, then
// how much the mouth moves, or kFaceLost, whose crops show nothing.
constexpr int kLipFrameBytes = 2 * LipNetwork::kCropBytes + 1;
constexpr uint8_t kMostMotion = 254;
// The face went out of view, which ends what it was saying.
constexpr uint8_t kFaceLost = 255;
// Speech moves a mouth at least this much.
constexpr uint8_t kSpeakingMotion = 60;

// Turns a face's points in a camera's frames, however often they come, into
// the crops the lip reader was trained on: 25 a second, upright and always the
// same size, steadied over the frames around each.
class LipCrops {
public:
    using Take = std::function<void(const std::vector<uint8_t> &lipFrame)>;
    // take gets each frame about a quarter of a second after its time.
    explicit LipCrops(Take take)
        : m_take(std::move(take))
    {
    }

    // Whether the next frame's points are wanted. Every other frame gets points
    // between its neighbours', which costs no accuracy and half the tracking,
    // but not of a camera too slow for that to show the mouth moving.
    bool wantsPoints() const { return !m_last || !m_between.empty() || m_slowCamera; }
    // The next frame, taken at milliseconds; one no later than the last is
    // left out. Empty points are a frame that
    // shows no face, for which the last ones stand in for a moment; nullopt is
    // one whose points weren't wanted.
    void add(const Picture &rgb, const std::optional<std::vector<Point>> &points, int64_t milliseconds);
    // Sends on what still waits for frames after it, and starts over.
    void finish();
    // Starts over without.
    void reset();
    // How much the mouth moved over the last frames, 0 to 1.
    float motion() const { return m_motion; }

private:
    // Both eyes, the nose's base and the mouth: each the mean of its points.
    using Anchors = std::array<Point, 4>;
    struct Frame {
        std::vector<uint8_t> grey;
        int width = 0;
        int height = 0;
        int64_t time = 0;
        Anchors anchors{};
        uint8_t motion = 0;
    };

    void noteMotion(const std::vector<Point> &points, int64_t milliseconds);
    void addPlaced(Frame frame);
    void place(const Frame &frame);
    void crop(size_t index);

    Take m_take;
    // The camera's last frame, and when the next of ours is due.
    std::optional<Frame> m_last;
    bool m_slowCamera = false;
    // The camera's frame after it, waiting for the points of the next.
    std::vector<Frame> m_between;
    std::optional<int64_t> m_time;
    int64_t m_faceTime = 0;
    std::optional<int64_t> m_due;
    // Ours: those not sent yet with as many before them as they need.
    std::deque<Frame> m_frames;
    size_t m_sent = 0;

    struct Mouth {
        int64_t time;
        float open;
        float wide;
    };
    std::deque<Mouth> m_mouths;
    float m_motion = 0;
};

} // namespace speecher
