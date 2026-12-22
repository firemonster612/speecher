#pragma once

#include "platform/Notifier.h"

#include <QSet>

#include <memory>

namespace speecher {

// Notifications through UNUserNotificationCenter, which asks the person to
// allow them at the first one. macOS sets how long they stay on screen.
class MacNotifier final : public Notifier {
    Q_OBJECT

public:
    explicit MacNotifier(QObject *parent = nullptr);
    ~MacNotifier() override;

    void show(const Notification &notification) override;
    void withdraw(int id) override;

private:
    struct Native;

    void send(const Notification &notification);
    void fail(const Notification &notification);

    // Null outside an app bundle, where macOS has no notification center for
    // Speecher.
    std::unique_ptr<Native> m_native;
    // Shown or about to be, and not withdrawn.
    QSet<int> m_wanted;
};

} // namespace speecher
