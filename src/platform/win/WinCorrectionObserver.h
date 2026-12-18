#pragma once

#include "platform/CorrectionDiff.h"

#include <memory>

namespace speecher {

class WinCorrectionObserver final : public EventCorrectionObserver {
public:
    explicit WinCorrectionObserver(QObject *parent = nullptr);
    ~WinCorrectionObserver() override;

    void observe(void *automation,
                 void *element,
                 CorrectionWindow window,
                 CorrectionTracker::Observed observed);

private:
    bool subscribe(void *automation, void *element);
    QString readText() const override;
    void unsubscribe() override;

    struct Native;
    std::unique_ptr<Native> m_native;
};

} // namespace speecher
