#pragma once

#include "dictation/DictationPorts.h"
#include "platform/InsertionBaseline.h"

#include <QElapsedTimer>
#include <QHash>
#include <QPointer>
#include <QSet>
#include <QString>

#include <memory>
#include <optional>

namespace speecher {

namespace mac {
class CorrectionObserver;
// Remaining time to the next accessibility retry, or zero once the
// tree has had its full startup budget.
int accessibilityTreeWaitMs(qint64 elapsedMs);
}

// Identifies the frontmost application through NSWorkspace, then reaches for its
// focused control through the system-wide accessibility element. The app
// identity is always available; everything below it needs the Accessibility
// grant, so a capture without it still names the target but cannot edit it.
class MacTargetProvider : public TargetProvider {
    Q_OBJECT

public:
    explicit MacTargetProvider(QObject *parent = nullptr);
    ~MacTargetProvider() override;

    void warmUp();

    // A Chromium app may still be building its accessibility tree. Wait
    // only for the remaining part of its 2.5 s budget while focus holds.
    void capture(QObject *context, std::function<void(const Target &)> done) override;
    bool stillFocused(const Target &target) override;
    bool canInsertText(const Target &target) override;
    bool insertText(const Target &target, const QString &plainText, QString *error = nullptr) override;
    bool preparePaste(const Target &target) override;
    void verifyInsertion(const Target &target,
                         const QString &plainText,
                         QObject *context,
                         std::function<void(bool shown)> done) override;
    void setCorrectionObservationEnabled(bool enabled) override;

private:
    Target captureNow();
    void stopWarmUp();
    void requestAccessibilityTree(qint64 processId);
    // window is the AX window the dictation started in, null when the app
    // had none to give; the looks stay with it.
    void lookAgain(QPointer<QObject> context, const Target &target, int wait,
                   std::shared_ptr<const void> window, std::function<void(const Target &)> done);
    void releaseFocusedElement();
    void observeCorrections(const CorrectionWindow &window);

    // AXUIElementRef, kept opaque so this header stays plain C++ for moc.
    void *m_focusedElement = nullptr;
    quint32 m_windowId = 0;
    // Taken immediately before direct insertion or keyboard paste. Without one,
    // nothing can prove that delivery changed the control.
    std::optional<InsertionBaseline> m_insertionBaseline;
    std::unique_ptr<mac::CorrectionObserver> m_correctionObserver;
    // Counts captures, so a verification can tell that the element it reads
    // now belongs to a later capture, even one of the same control.
    quint64 m_captures = 0;
    bool m_correctionObservationEnabled = true;
    void *m_activationObserver = nullptr;
    // Apps already asked for their accessibility tree, and of those, the ones
    // whose AXEnhancedUserInterface Speecher turned on and turns off again.
    QHash<qint64, QElapsedTimer> m_treeRequested;
    QSet<qint64> m_enhancedInterfaceEnabled;
};

} // namespace speecher
