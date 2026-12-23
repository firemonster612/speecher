#pragma once

#include "platform/MicrophoneUsers.h"

#include <memory>

namespace speecher {

// The programs recording, from Core Audio's list of the processes that use
// sound (macOS 14.2, older than any macOS Speecher runs on).
class MacMicrophoneUsers final : public MicrophoneUsers {
public:
    explicit MacMicrophoneUsers(QObject *parent = nullptr);
    ~MacMicrophoneUsers() override;

    void setWatching(bool watching) override;
    QList<MicrophoneUser> users() const override;
    // Through Accessibility, which Speecher asks for to type.
    QStringList windowTitles(const MicrophoneUser &user) const override;

private:
    struct Listener;

    void followProcesses();

    // Set while watching.
    std::unique_ptr<Listener> m_listener;
};

} // namespace speecher
