#pragma once

#include "platform/Notifier.h"

#include <memory>

namespace speecher {

// Toast notifications. Windows shows them for an app with an id, which
// Speecher's Start menu shortcut carries; a build without one, such as one
// that wasn't installed, fails to show any.
class WinToastNotifier final : public Notifier {
    Q_OBJECT

public:
    // Gives the process its id, so make it before any window.
    explicit WinToastNotifier(QObject *parent = nullptr);
    ~WinToastNotifier() override;

    void show(const Notification &notification) override;
    void withdraw(int id) override;

private:
    struct Native;

    std::unique_ptr<Native> m_native;
};

} // namespace speecher
