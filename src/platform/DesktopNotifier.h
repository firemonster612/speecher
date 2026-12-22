#pragma once

#include "platform/Notifier.h"

#include <QHash>

namespace speecher {

// Notifications through the desktop's org.freedesktop.Notifications service,
// where that offers buttons (its "actions" capability).
class DesktopNotifier final : public Notifier {
    Q_OBJECT

public:
    explicit DesktopNotifier(QObject *parent = nullptr);

    void show(const Notification &notification) override;
    void withdraw(int id) override;

private slots:
    void actionInvoked(uint serverId, const QString &action);
    void activationToken(uint serverId, const QString &token);
    void notificationClosed(uint serverId);

private:
    void send(const Notification &notification);

    // The service's id for each notification on screen, 0 until it answers.
    QHash<int, uint> m_serverIds;
};

} // namespace speecher
