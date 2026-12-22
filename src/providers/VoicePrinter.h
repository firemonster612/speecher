#pragma once

#include "core/VoicePrint.h"

#include <QByteArray>
#include <QObject>

#include <functional>
#include <optional>

namespace speecher {

// Tells how a voice sounds, always on this computer.
class VoicePrinter : public QObject {
    Q_OBJECT

public:
    using QObject::QObject;

    // Prints the one voice in pcm, 16 kHz mono signed 16-bit PCM. Returns at
    // once: done comes later, on this thread, with nothing where it can't, and
    // never once this is deleted.
    virtual void print(const QByteArray &pcm, std::function<void(const std::optional<VoicePrint> &)> done) = 0;
};

} // namespace speecher
