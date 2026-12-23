#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace speecher {

struct Point {
    float x = 0;
    float y = 0;
};

// A grey picture, by row without gaps, or a colour one of three bytes a pixel.
struct Picture {
    const uint8_t *pixels = nullptr;
    int width = 0;
    int height = 0;
    int stride = 0;
};

// Finds a face in each frame of a video and the 478 points of MediaPipe's face
// mesh on it, with MediaPipe's two networks on the CPU.
class FaceTracker {
public:
    // modelPath is the lip-reading model, which has the networks too. Throws
    // std::runtime_error where they can't be loaded.
    static std::unique_ptr<FaceTracker> load(const std::string &modelPath);
    virtual ~FaceTracker() = default;

    // The points in the frame's pixels; empty where it shows no face. The next
    // frame is looked for near this one's face first.
    virtual std::vector<Point> track(const Picture &rgb) = 0;
};

} // namespace speecher
