#include "platform/AtSpiTargetProvider.h"

#include "core/Apps.h"

#include "platform/InsertionBaseline.h"
#include "platform/KWinActiveWindow.h"
#include "platform/atspi/AtSpiAccess.h"
#include "platform/atspi/AtSpiCorrectionObserver.h"
#include "platform/atspi/AtSpiTargetSnapshot.h"

#include <QFile>
#include <QPointer>

namespace speecher {

namespace {

QString processNameForPid(qint64 pid)
{
    if (pid <= 0) {
        return {};
    }
    QFile comm(QStringLiteral("/proc/%1/comm").arg(pid));
    if (!comm.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QString::fromUtf8(comm.readAll()).trimmed();
}

} // namespace

AtSpiTargetProvider::AtSpiTargetProvider(QObject *parent)
    : TargetProvider(parent)
{
}

AtSpiTargetProvider::~AtSpiTargetProvider()
{
    clearAccessible();
}

void AtSpiTargetProvider::clearAccessible()
{
    if (m_correctionObserver) m_correctionObserver->cancel();
    m_snapshot.reset();
}

void AtSpiTargetProvider::capture(QObject *context, std::function<void(const Target &)> done)
{
    clearAccessible();
    ++m_captures;
    m_snapshot = std::make_unique<atspi::TargetSnapshot>(atspi::TargetSnapshot::capture());
    const Target target = m_snapshot->target();
    if (target.hasIdentity()) {
        done(target);
        return;
    }
    compositorFallbackTarget([context = QPointer<QObject>(context), done, target](const Target &fromCompositor) {
        if (context) {
            done(fromCompositor.hasIdentity() ? fromCompositor : target);
        }
    });
}

// Accessibility found no focus target. Ask the compositor which window is
// active so a terminal that never reached the a11y bus still pastes the way
// Terminals do, not with the usual paste keys.
void AtSpiTargetProvider::compositorFallbackTarget(std::function<void(const Target &)> done)
{
    if (!m_activeWindow) {
        m_activeWindow = std::make_unique<KWinActiveWindow>();
    }
    m_activeWindow->activeWindow([done](const std::optional<KWinWindowInfo> &window) {
        if (!window) {
            done({});
            return;
        }
        Target target;
        // The desktop file id is what the installed-app picker knows an app
        // by; the class is often only the program's name.
        target.applicationId = !window->desktopFileName.isEmpty() ? window->desktopFileName
                                                                  : window->resourceClass.toCaseFolded();
        target.applicationName = window->resourceClass;
        target.windowTitle = window->caption;
        target.processName = !window->resourceName.isEmpty()
            ? window->resourceName
            : processNameForPid(window->processId);
        target.processId = window->processId;
        target.compositorWindowId = window->internalId;
        target.compositorActive = true;
        target.terminalHost = isTerminalTarget(target);
        target.aiCodingToolActive = target.terminalHost && terminalTitleNamesAiCodingTool(target);
        done(target);
    });
}

// KWin's window handle answers this outright where it exists: it survives the
// retitles that terminals and browsers do mid-dictation, and it tells two
// windows of one program apart, which the process and class cannot.
//
// Without it, the process and class alone would accept the second window of
// the same program, and the caption alone would reject a retitled one. Both
// have to match, and a caption-only mismatch is reported as its own answer so
// delivery can stay quiet about which of the two it was.
TargetProvider::FocusMatch AtSpiTargetProvider::compositorWindowMatch(const Target &a,
                                                                      const Target &b)
{
    if (!a.compositorWindowId.isEmpty() && !b.compositorWindowId.isEmpty()) {
        return a.compositorWindowId == b.compositorWindowId ? FocusMatch::Same
                                                            : FocusMatch::Different;
    }
    if (a.applicationId != b.applicationId || a.processId != b.processId) {
        return FocusMatch::Different;
    }
    return a.windowTitle == b.windowTitle ? FocusMatch::Same : FocusMatch::TitleChanged;
}

void AtSpiTargetProvider::focusMatch(const Target &target, QObject *context, std::function<void(FocusMatch)> done)
{
    if (!target.compositorActive) {
        done(m_snapshot && m_snapshot->matches(target, true) ? FocusMatch::Same : FocusMatch::Different);
        return;
    }
    compositorFallbackTarget([context = QPointer<QObject>(context), done, target](const Target &active) {
        if (!context) {
            return;
        }
        done(active.compositorActive ? compositorWindowMatch(active, target) : FocusMatch::Different);
    });
}

void AtSpiTargetProvider::observationFocus(const Target &target, QObject *context,
                                            std::function<void(bool, QRect)> done)
{
    if (!target.compositorActive && (!m_snapshot || target.fingerprint != m_snapshot->target().fingerprint
                                      || !m_snapshot->isFocusedText())) {
        done(false, {});
        return;
    }
    if (!m_activeWindow) m_activeWindow = std::make_unique<KWinActiveWindow>();
    m_activeWindow->activeWindowAfterPending([context = QPointer<QObject>(context), target, done](const auto &window) {
        if (!context) return;
        if (!window) {
            done(!target.compositorActive, {});
            return;
        }
        const bool same = !target.compositorWindowId.isEmpty()
            ? target.compositorWindowId == window->internalId
            : target.processId == window->processId;
        done(same, window->geometry);
    });
}

void AtSpiTargetProvider::guardObservation(const Target &target, QObject *context,
                                           std::function<void(QRect)> armed, std::function<void()> invalidated)
{
    stopObservationGuard();
    if (!m_observationGuard) m_observationGuard = std::make_unique<KWinWindowGuard>();
    auto *guard = m_observationGuard.get();
    connect(guard, &KWinWindowGuard::armed, context, std::move(armed));
    connect(guard, &KWinWindowGuard::invalidated, context, std::move(invalidated));
    guard->start(target.compositorWindowId, target.processId);
}

void AtSpiTargetProvider::stopObservationGuard()
{
    if (!m_observationGuard) return;
    disconnect(m_observationGuard.get(), &KWinWindowGuard::armed, nullptr, nullptr);
    disconnect(m_observationGuard.get(), &KWinWindowGuard::invalidated, nullptr, nullptr);
    m_observationGuard->stop();
}

bool AtSpiTargetProvider::canInsertText(const Target &target)
{
    return m_snapshot && m_snapshot->canInsert(target);
}

bool AtSpiTargetProvider::insertText(const Target &target, const QString &plainText, QString *error)
{
    if (!m_snapshot) {
#ifdef SPEECHER_WITH_ATSPI
        if (error) *error = QStringLiteral("The saved accessible target is no longer safe to edit");
#else
        if (error) *error = QStringLiteral("AT-SPI support is not available in this build");
#endif
        return false;
    }
    return m_snapshot->insert(target, plainText, error);
}

void AtSpiTargetProvider::verifyInsertion(const Target &target,
                                          const QString &plainText,
                                          QObject *context,
                                          std::function<void(bool)> done)
{
    if (!m_snapshot || !m_snapshot->valid() || target.secure
        || target.fingerprint != m_snapshot->target().fingerprint
        || plainText.isEmpty()) {
        done(false);
        return;
    }
    const quint64 capture = m_captures;
    const auto window = std::make_shared<std::optional<CorrectionWindow>>();
    const auto check = [this, capture, plainText, window]() -> std::optional<bool> {
        // A capture between checks replaces the snapshot being verified.
        if (m_captures != capture) {
            return std::nullopt;
        }
        *window = m_snapshot->verifiedInsertion(plainText);
        return window->has_value();
    };
    awaitInsertion(check, this, [this, window, context = QPointer<QObject>(context), done](bool shown) {
        if (!context) {
            return;
        }
        if (shown) {
            observeCorrections(**window);
        }
        done(shown);
    });
}

// Watches the inserted span for the person's own edits, which become
// corrections, including in an initially empty field.
void AtSpiTargetProvider::observeCorrections(const CorrectionWindow &window)
{
    if (!m_correctionObservationEnabled) {
        return;
    }
    if (!m_correctionObserver) {
        m_correctionObserver = std::make_unique<atspi::CorrectionObserver>();
    }
    m_correctionObserver->schedule(
        this, m_snapshot.get(), window,
        [this](const QString &original, const QString &corrected,
               const QString &applicationId, double confidence) {
            emit correctionObserved(original, corrected, applicationId, confidence);
        });
}

void AtSpiTargetProvider::setCorrectionObservationEnabled(bool enabled)
{
    m_correctionObservationEnabled = enabled;
    if (m_correctionObserver) {
        m_correctionObserver->setEnabled(enabled);
    }
}

} // namespace speecher
