#pragma once

#include "platform/CorrectionDiff.h"

namespace speecher::mac {

class CorrectionObserver final : public EventCorrectionObserver {
public:
    ~CorrectionObserver() override;

    // element is the AXUIElementRef the text was inserted into, kept opaque so
    // this header stays plain C++; it is retained for as long as it is watched.
    void observe(void *element,
                 qint64 processId,
                 CorrectionWindow window,
                 CorrectionTracker::Observed observed);

private:
    bool subscribe(void *element, qint64 processId);
    QString readText() const override;
    void unsubscribe() override;

    void *m_element = nullptr;  // retained AXUIElementRef
    void *m_observer = nullptr; // AXObserverRef, released in unsubscribe()
};

} // namespace speecher::mac
