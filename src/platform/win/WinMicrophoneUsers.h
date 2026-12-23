#pragma once

#include "platform/MicrophoneUsers.h"

#include <QTimer>

namespace speecher {

// The programs with an active audio session on a microphone. The registry's
// own notes (ConsentStore\microphone) won't do: Windows 11 24H2 doesn't write
// there when one stops.
class WinMicrophoneUsers final : public MicrophoneUsers {
public:
    explicit WinMicrophoneUsers(QObject *parent = nullptr);

    void setWatching(bool watching) override;
    QList<MicrophoneUser> users() const override { return m_users; }
    QStringList windowTitles(const MicrophoneUser &user) const override;

private:
    void look();

    // Looks every other second. Being told instead takes three kinds of COM
    // callbacks, for devices, new sessions and each session's state, on
    // threads of Windows' own, to save a look that opens no microphone.
    QTimer m_look;
    QList<MicrophoneUser> m_users;
};

} // namespace speecher
