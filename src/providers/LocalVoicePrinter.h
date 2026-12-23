#pragma once

#include "providers/VoicePrinter.h"

#include <memory>

namespace speecher {

// 3D-Speaker's CAM++ in the Rust library Quick cleanup runs in, on the
// processor: about 50 ms for a few seconds of speech.
class LocalVoicePrinter final : public VoicePrinter {
public:
    // The loaded model, which every printer alive shares.
    class Model;
    static std::shared_ptr<Model> openModel(const QString &path);

    explicit LocalVoicePrinter(std::shared_ptr<Model> model, QObject *parent = nullptr);

    void print(const QByteArray &pcm, std::function<void(const std::optional<VoicePrint> &)> done) override;

private:
    std::shared_ptr<Model> m_model;
};

} // namespace speecher
