#include "platform/CorrectionDiff.h"

#include "core/LearnedCorrection.h"

#include <optional>
#include <utility>

namespace speecher {
namespace {

std::optional<QString> editedSpan(const QString &text, const CorrectionWindow &window)
{
    if (text.isEmpty()) {
        return std::nullopt;
    }
    const bool atStart = window.prefix.size() < correctionMinContextChars;
    const bool atEnd = window.suffix.size() < correctionMinContextChars;
    const qsizetype prefixAt = text.indexOf(window.prefix);
    if (prefixAt < 0 || (atStart ? prefixAt != 0 : text.indexOf(window.prefix, prefixAt + 1) >= 0)) {
        return std::nullopt;
    }
    const qsizetype start = prefixAt + window.prefix.size();
    const qsizetype suffixAt = atEnd ? text.size() - window.suffix.size() : text.indexOf(window.suffix, start);
    if (suffixAt < start || (atEnd ? !text.endsWith(window.suffix) : text.indexOf(window.suffix, suffixAt + 1) >= 0)) {
        return std::nullopt;
    }
    const QString span = text.mid(start, suffixAt - start);
    return span.size() <= correctionMaxEditedChars ? std::optional<QString>(span) : std::nullopt;
}

} // namespace

void CorrectionTracker::setEnabled(bool enabled)
{
    m_enabled = enabled;
    if (!enabled) {
        cancel();
    }
}

void CorrectionTracker::cancel()
{
    m_active = false;
    m_observed = {};
    m_lastEdited.clear();
    m_matchingSamples = 0;
}

void CorrectionTracker::begin(CorrectionWindow window, Observed observed)
{
    cancel();
    if (!m_enabled || window.target.secure || window.target.hasSelection()
        || window.original.isEmpty() || !observed) {
        return;
    }
    m_window = std::move(window);
    m_observed = std::move(observed);
    m_active = true;
}

void CorrectionTracker::sample(const QString &windowText)
{
    if (!m_active) {
        return;
    }
    const std::optional<QString> edited = editedSpan(windowText, m_window);
    if (!edited) {
        cancel();
        return;
    }
    const std::optional<CorrectionEvidence> evidence = *edited == m_window.original
        ? std::nullopt
        : analyzeCorrection(m_window.original, *edited);
    if (!evidence) {
        m_lastEdited.clear();
        m_matchingSamples = 0;
        return;
    }
    if (*edited == m_lastEdited) {
        ++m_matchingSamples;
    } else {
        m_lastEdited = *edited;
        m_matchingSamples = 1;
    }
    if (m_matchingSamples < 2) {
        return;
    }

    const Target target = m_window.target;
    const Observed observed = m_observed;
    cancel();
    observed(evidence->original, evidence->corrected,
             target.applicationId, evidence->confidence);
}

bool CorrectionTracker::active() const
{
    return m_active;
}

EventCorrectionObserver::EventCorrectionObserver(QObject *parent)
    : QObject(parent)
{
    m_settle.setSingleShot(true);
    m_deadline.setSingleShot(true);
    connect(&m_settle, &QTimer::timeout, this, &EventCorrectionObserver::sample);
    connect(&m_deadline, &QTimer::timeout, this, &EventCorrectionObserver::cancel);
}

void EventCorrectionObserver::setEnabled(bool enabled)
{
    m_tracker.setEnabled(enabled);
    if (!enabled) {
        stop();
    }
}

void EventCorrectionObserver::stop()
{
    m_settle.stop();
    m_deadline.stop();
    unsubscribe();
}

void EventCorrectionObserver::cancel()
{
    stop();
    m_tracker.cancel();
}

void EventCorrectionObserver::begin(CorrectionWindow window, CorrectionTracker::Observed observed,
                                    const std::function<bool()> &subscribe)
{
    stop();
    m_tracker.begin(std::move(window), std::move(observed));
    if (!m_tracker.active()) {
        return;
    }
    if (!subscribe()) {
        cancel();
        return;
    }
    m_deadline.start(correctionWindowMs);
}

void EventCorrectionObserver::valueChanged()
{
    if (m_tracker.active()) {
        m_settle.start(correctionSettleMs);
    }
}

void EventCorrectionObserver::elementDestroyed()
{
    // Releasing an AX observer inside its callback would tear down the run
    // loop source mid-call. Leave the subscription for the deadline to clear.
    m_settle.stop();
    m_tracker.cancel();
}

void EventCorrectionObserver::sample()
{
    if (!m_tracker.active()) {
        return;
    }
    // A full settle interval without a change establishes the same stability
    // as two matching polls.
    const QString value = readText();
    m_tracker.sample(value);
    m_tracker.sample(value);
}

} // namespace speecher
