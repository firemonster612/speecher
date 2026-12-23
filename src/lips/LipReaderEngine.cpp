#include "lips/LipReaderEngine.h"

#include "lips/LipCrops.h"
#include "lips/LipNetwork.h"
#include "providers/LocalSpeechDevices.h"
#include "providers/Npu.h"

#include <QElapsedTimer>

#include <algorithm>
#include <exception>
#include <limits>
#include <new>
#include <stdexcept>
#include <utility>
#include <vector>

namespace speecher {
namespace {

constexpr int kSecond = LipNetwork::kFramesPerSecond;
// Kept from before the mouth moves, so the first sound isn't cut.
constexpr int kLeadIn = kSecond / 2;
// A mouth at rest this long has ended its phrase, whose last third of a second
// of rest stays with it.
constexpr int kRest = kSecond;
constexpr int kTail = kSecond / 3;
// The network was trained on clips no longer. A longer phrase is cut where the
// mouth moves least in its last seconds.
constexpr int kLongest = 17 * kSecond;
constexpr int kCutWithin = 5 * kSecond;
// Less moving than this is a swallow or a smile, which it would read words into.
constexpr int kLeastMoving = kSecond / 5;
// The words so far are read again after this much more, if it doesn't take
// longer to read them.
constexpr int kPreviewEvery = kSecond / 2;
constexpr int kPreviewBeam = 2;
constexpr int kFinalBeam = 10;

QString outOfMemoryText()
{
    return QStringLiteral("This computer ran out of memory for Silent dictation. Close other programs and try again.");
}

class LipSession final : public LocalSpeechEngine::Session {
public:
    LipSession(LipNetwork &network, std::function<bool()> shouldAbort)
        : m_network(network)
        , m_shouldAbort(std::move(shouldAbort))
    {
    }

    std::optional<QString> transcribe(const QByteArray &frames, const QString &spokenLanguage, QString *error) override
    {
        LocalSpeechEngine::StreamText text;
        return beginStream(spokenLanguage, error) && feed(frames, &text, error) ? finalize(error) : std::nullopt;
    }
    std::optional<QString> transcribeTimed(const QByteArray &frames, const QString &spokenLanguage, TranscriptTiming,
                                           QList<TranscriptSegment> *, QString *error) override
    {
        return transcribe(frames, spokenLanguage, error);
    }

    // English is all it reads.
    bool beginStream(const QString &, QString *) override
    {
        m_committed.clear();
        m_tentative.clear();
        startPhrase();
        return true;
    }

    bool feed(const QByteArray &frames, LocalSpeechEngine::StreamText *text, QString *error) override
    {
        const bool fed = guarded(error, [&] {
            for (qsizetype at = 0; at + kLipFrameBytes <= frames.size() && !m_shouldAbort(); at += kLipFrameBytes) {
                take(reinterpret_cast<const uint8_t *>(frames.constData()) + at);
            }
            preview();
        });
        *text = {m_committed, m_tentative};
        return fed && !m_shouldAbort();
    }

    std::optional<QString> finalize(QString *error) override
    {
        const bool read = guarded(error, [this] { endPhrase(m_motion.size()); });
        return read && !m_shouldAbort() ? std::optional(m_committed) : std::nullopt;
    }

private:
    template <typename Work>
    static bool guarded(QString *error, const Work &work)
    {
        try {
            work();
            return true;
        } catch (const std::bad_alloc &) {
            *error = outOfMemoryText();
        } catch (const std::exception &failure) {
            *error = QStringLiteral("Reading lips failed: %1.").arg(QString::fromUtf8(failure.what()));
        }
        return false;
    }

    void startPhrase()
    {
        m_pixels.clear();
        m_motion.clear();
        m_features.clear();
        m_moving = 0;
        m_lastMoved = 0;
        m_previewed = 0;
        m_previewCost = 0;
    }

    void take(const uint8_t *frame)
    {
        if (frame[kLipFrameBytes - 1] == kFaceLost) {
            endPhrase(m_motion.size());
            return;
        }
        m_pixels.insert(m_pixels.end(), frame, frame + kLipFrameBytes - 1);
        const uint8_t motion = frame[kLipFrameBytes - 1];
        m_motion.push_back(motion);
        if (motion >= kSpeakingMotion) {
            ++m_moving;
            m_lastMoved = m_motion.size();
        }
        if (m_moving == 0) {
            if (m_motion.size() > kLeadIn) {
                dropFrames(1);
            }
        } else if (m_motion.size() - m_lastMoved >= kRest) {
            endPhrase(m_lastMoved + kTail);
        } else if (m_motion.size() >= kLongest) {
            cutLongPhrase();
        }
    }

    void dropFrames(size_t count)
    {
        m_pixels.erase(m_pixels.begin(), m_pixels.begin() + std::ptrdiff_t(count * kPixels));
        m_motion.erase(m_motion.begin(), m_motion.begin() + std::ptrdiff_t(count));
    }

    // Reads the phrase's first `count` frames for good. The ones after are the
    // next phrase's start, or the rest before it.
    void endPhrase(size_t count)
    {
        const std::vector<uint8_t> pixels(m_pixels.begin() + std::ptrdiff_t(count * kPixels), m_pixels.end());
        const std::vector<uint8_t> motion(m_motion.begin() + std::ptrdiff_t(count), m_motion.end());
        if (m_moving >= kLeastMoving) {
            const QString words = read(count, kFinalBeam);
            if (!words.isEmpty()) {
                m_committed += (m_committed.isEmpty() ? QString() : QStringLiteral(" ")) + words;
            }
        }
        m_tentative.clear();
        startPhrase();
        std::vector<uint8_t> frame(kLipFrameBytes);
        for (size_t index = 0; index < motion.size(); ++index) {
            std::copy_n(pixels.begin() + std::ptrdiff_t(index * kPixels), kPixels, frame.begin());
            frame.back() = motion[index];
            take(frame.data());
        }
    }

    // Where the mouth is stillest for a moment is likeliest between words.
    void cutLongPhrase()
    {
        constexpr size_t kAround = 2;
        size_t cut = m_motion.size() - 1 - kAround;
        int stillest = std::numeric_limits<int>::max();
        for (size_t at = m_motion.size() - kCutWithin; at + kAround < m_motion.size(); ++at) {
            int moved = 0;
            for (size_t near = at - kAround; near <= at + kAround; ++near) {
                moved += m_motion[near];
            }
            if (moved < stillest) {
                stillest = moved;
                cut = at;
            }
        }
        endPhrase(cut);
    }

    void preview()
    {
        const size_t seen = m_motion.size();
        if (m_moving < kLeastMoving || seen < m_previewed + std::max(kPreviewEvery, m_previewCost)) {
            return;
        }
        QElapsedTimer clock;
        clock.start();
        const QString words = read(seen, kPreviewBeam);
        m_tentative = (m_committed.isEmpty() || words.isEmpty() ? QString() : QStringLiteral(" ")) + words;
        m_previewed = seen;
        m_previewCost = int(clock.elapsed() * kSecond / 1000);
    }

    QString read(size_t count, int beam)
    {
        const auto words = [&] {
            return look(count) ? QString::fromStdString(m_network.read(m_features.data(), int(count), beam, m_shouldAbort)) : QString();
        };
        try {
            return words();
        } catch (const std::runtime_error &) {
            // Once more, as an NPU that failed gets no more and leaves it to
            // the CPU.
            return words();
        }
    }

    // Has every frame's features up to count. The last frames' change once the
    // ones after them are there, so they are looked at again. False when aborted.
    bool look(size_t count)
    {
        constexpr size_t kContext = LipNetwork::kContext;
        const size_t done = m_features.size() / LipNetwork::kFeatures;
        const size_t settled = done > kContext ? done - kContext : 0;
        if (done >= count) {
            return true;
        }
        const size_t from = settled > kContext ? settled - kContext : 0;
        const std::vector<float> features = m_network.look(m_pixels.data() + from * kPixels, int(count - from), m_shouldAbort);
        if (features.empty()) {
            return false;
        }
        m_features.resize(settled * LipNetwork::kFeatures);
        m_features.insert(m_features.end(), features.begin() + std::ptrdiff_t((settled - from) * LipNetwork::kFeatures), features.end());
        return true;
    }

    static constexpr size_t kPixels = kLipFrameBytes - 1;

    LipNetwork &m_network;
    std::function<bool()> m_shouldAbort;
    QString m_committed;
    QString m_tentative;
    // The phrase so far, or what comes before the next one.
    std::vector<uint8_t> m_pixels;
    std::vector<uint8_t> m_motion;
    std::vector<float> m_features;
    // How many of its frames the mouth moved in, and past the last of them.
    int m_moving = 0;
    size_t m_lastMoved = 0;
    size_t m_previewed = 0;
    // How many frames went by while the last preview was read.
    int m_previewCost = 0;
};

class LipReaderEngine final : public LocalSpeechEngine {
public:
    LoadResult load(const QString &modelPath, const LocalRunsOn &runsOn, QString *error) override
    {
        const std::optional<LocalSpeechPlace> place = localSpeechPlace(runsOn, error);
        if (!place) {
            return LoadResult::Failed;
        }
        try {
            m_network = LipNetwork::load(modelPath.toStdString(), place->device, place->npu);
        } catch (const std::bad_alloc &) {
            *error = outOfMemoryText();
            return LoadResult::OutOfMemory;
        } catch (const std::exception &failure) {
            *error = QStringLiteral("Silent dictation can't start: %1.").arg(QString::fromUtf8(failure.what()));
            return LoadResult::Failed;
        }
        m_runsOn = place->description;
        m_onNpu = place->npu;
        return LoadResult::Loaded;
    }
    bool hasRoomFor(const QString &modelPath, const LocalRunsOn &runsOn) const override
    {
        return hasRoomForLocalModel(modelPath, runsOn);
    }
    QString runsOnDescription() const override
    {
        QString error;
        const std::optional<LocalSpeechPlace> cpu =
            m_onNpu && !hasNpu() ? localSpeechPlace({.backend = QStringLiteral("cpu")}, &error) : std::nullopt;
        return cpu ? cpu->description : m_runsOn;
    }
    bool streams() const override { return true; }
    std::unique_ptr<Session> openSession(std::function<bool()> shouldAbort, QString *) override
    {
        return openLipSession(*m_network, std::move(shouldAbort));
    }
    std::unique_ptr<SpeakerSession> openSpeakerSession(std::function<bool()>, QString *error) override
    {
        *error = QStringLiteral("The model that reads lips can't tell speakers apart.");
        return nullptr;
    }

private:
    std::unique_ptr<LipNetwork> m_network;
    QString m_runsOn;
    bool m_onNpu = false;
};

} // namespace

std::unique_ptr<LocalSpeechEngine::Session> openLipSession(LipNetwork &network, std::function<bool()> shouldAbort)
{
    return std::make_unique<LipSession>(network, std::move(shouldAbort));
}

std::unique_ptr<LocalSpeechEngine> createLipReaderEngine()
{
    return std::make_unique<LipReaderEngine>();
}

} // namespace speecher
