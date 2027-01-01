#include "providers/StreamingRefinement.h"

#include "providers/ProviderFailureClassification.h"
#include "providers/ScreenCorrections.h"
#include "providers/ServerSentEvents.h"

#include <QDebug>
#include <QNetworkInformation>
#include <QNetworkReply>
#include <QPointer>
#include <QScopedValueRollback>

#include <utility>

namespace speecher {

namespace {

constexpr qsizetype maxScreenLearningChunkBytes = 256 * 1024;
const QString screenLearningFailure = QStringLiteral("Screen learning request failed.");

} // namespace

StreamingRefinement::StreamingRefinement(QString provider, DecodeEvent decodeEvent,
                                         DecodeError decodeError, int inactivityMs,
                                         int deadlineMs, QObject *parent, int connectMs)
    : QObject(parent)
    , m_provider(std::move(provider))
    , m_decodeEvent(std::move(decodeEvent))
    , m_decodeError(decodeError)
    , m_inactivityMs(inactivityMs)
    , m_deadlineMs(deadlineMs)
    , m_connectMs(connectMs)
{
    m_connectTimer.setSingleShot(true);
    m_inactivityTimer.setSingleShot(true);
    m_deadlineTimer.setSingleShot(true);
    const auto timeout = [this](const QString &message, Retry retry) {
        if (!m_reply) return;
        const QString detail = m_input == Input::Audio ? QStringLiteral("Astra transcription timed out.")
                                                       : m_provider + message;
        fail({ProviderFailureKind::Timeout, detail}, retry);
    };
    connect(&m_connectTimer, &QTimer::timeout, this, [this, timeout] {
        timeout(QStringLiteral(" refinement could not connect within %1 s").arg(m_connectMs / 1000.0), Retry::Never);
    });
    const QString waiting = QStringLiteral(" refinement timed out waiting for a response");
    connect(&m_inactivityTimer, &QTimer::timeout, this, [timeout, waiting] { timeout(waiting, Retry::AfterStall); });
    connect(&m_deadlineTimer, &QTimer::timeout, this, [timeout, waiting] { timeout(waiting, Retry::Never); });
    if (const QNetworkInformation *system = QNetworkInformation::instance()) {
        const auto changed = [this] { m_networkChanged = true; };
        connect(system, &QNetworkInformation::reachabilityChanged, this, changed);
        connect(system, &QNetworkInformation::transportMediumChanged, this, changed);
    }
}

void StreamingRefinement::start(BuildRequest buildRequest, const QString &fastTier, Input input)
{
    cancel();
    m_input = input;
    m_operationDeadline = QDeadlineTimer(m_deadlineMs);
    if (input == Input::ScreenLearning) {
        auto request = buildRequest(false);
        if (request) request->headers.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        post(request);
        return;
    }
    m_fastTier = fastTier;
    const bool fast = !fastTier.isEmpty() && !m_unavailableFastTiers.contains(fastTier);
    if (fast) {
        m_standardFallback = [buildRequest] { return buildRequest(false); };
    }
    post(buildRequest(fast));
}

void StreamingRefinement::post(const std::optional<Request> &request)
{
    if (!request) {
        m_standardFallback = nullptr;
        emit failed({ProviderFailureKind::Authentication, m_provider + QStringLiteral(" sign-in changed. Please try again.")});
        return;
    }
    m_buffer.clear();
    m_accumulated.clear();
    // A connection kept open from before the network's reachability or
    // medium changed, such as Wi-Fi turning off, may be dead. A request sent
    // on it counts as connected and would wait out the inactivity timeout,
    // where a new connection fails at once.
    if (std::exchange(m_networkChanged, false)) m_network.clearConnectionCache();
    QNetworkReply *reply = m_network.post(request->headers, request->body);
    m_reply = reply;
    m_connectTimer.start(m_connectMs);
    m_inactivityTimer.start(m_inactivityMs);
    // A retry shares the original absolute deadline.
    m_deadlineTimer.start(qMax(1, int(m_operationDeadline.remainingTime())));
    // A sent request, or a TLS session, proves the connection is up.
    const auto connected = [this, reply] {
        if (reply == m_reply) m_connectTimer.stop();
    };
    connect(reply, &QNetworkReply::requestSent, this, connected);
    connect(reply, &QNetworkReply::encrypted, this, connected);
    connect(reply, &QNetworkReply::readyRead, this, [this, reply] {
        if (reply != m_reply) return;
        const QByteArray chunk = reply->readAll();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (m_input != Input::ScreenLearning || (status >= 200 && status < 300)) parseChunk(chunk);
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        if (reply != m_reply) {
            reply->deleteLater();
            return;
        }
        takeReply();
        reply->deleteLater();
        if (m_input == Input::ScreenLearning) {
            m_buffer.clear();
            m_accumulated.clear();
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            emit failed(reply->error() != QNetworkReply::NoError
                            ? replyFailure(*reply, screenLearningFailure)
                            : ProviderFailure{ProviderFailureKind::InvalidResult, screenLearningFailure, status});
            return;
        }
        // An answer that ends without its completion marker is unusable, not
        // a sign the provider is unreachable.
        const ProviderFailure failure = reply->error() != QNetworkReply::NoError
            ? replyFailure(*reply, failureMessage(m_decodeError(m_buffer + reply->readAll(), reply->errorString())))
            : ProviderFailure{ProviderFailureKind::InvalidResult,
                              failureMessage(m_accumulated.isEmpty() ? QStringLiteral("empty response")
                                                                     : QStringLiteral("stream ended before completion")),
                              reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt()};
        const bool rejected = failure.httpStatus == 400 || failure.httpStatus == 422;
        if ((m_input == Input::Audio && !rejected) || !retryAtStandardSpeed(failure.message, true)) {
            m_standardFallback = nullptr;
            emit failed(failure);
        }
    });
}

QNetworkReply *StreamingRefinement::takeReply()
{
    // Stop suspended parsers, and invalidate queued completion even if its
    // reply was already detached when cancel() was called.
    ++m_generation;
    m_connectTimer.stop();
    m_inactivityTimer.stop();
    m_deadlineTimer.stop();
    return std::exchange(m_reply, nullptr);
}

void StreamingRefinement::cancel()
{
    m_standardFallback = nullptr;
    m_latchOnSuccess = false;
    m_buffer.clear();
    m_accumulated.clear();
    if (QNetworkReply *reply = takeReply()) {
        if (m_parsing) {
            QMetaObject::invokeMethod(reply, &QNetworkReply::abort, Qt::QueuedConnection);
        } else {
            reply->abort();
        }
    }
}

void StreamingRefinement::parseChunk(const QByteArray &chunk)
{
    const QScopedValueRollback parsing(m_parsing, true);
    const quint64 generation = m_generation;
    if (m_input == Input::ScreenLearning && m_buffer.size() + chunk.size() > maxScreenLearningChunkBytes) {
        fail({ProviderFailureKind::InvalidResult, screenLearningFailure}, Retry::Never);
        return;
    }
    m_buffer += chunk;
    while (const std::optional<SseFrame> frame = takeSseFrame(m_buffer)) {
        const Event event = m_decodeEvent(frame->name, frame->data);
        switch (event.kind) {
        case Event::Ignore:
            break;
        case Event::Progress:
            m_inactivityTimer.start(m_inactivityMs);
            break;
        case Event::Delta:
            m_inactivityTimer.start(m_inactivityMs);
            if (m_input == Input::ScreenLearning && m_accumulated.size() + event.text.size() > maxScreenCorrectionResponseChars) {
                fail({ProviderFailureKind::InvalidResult, screenLearningFailure}, Retry::Never);
                return;
            }
            m_accumulated += event.text;
            if (m_input != Input::ScreenLearning) emit delta(event.text);
            if (generation != m_generation) return;
            break;
        case Event::Complete:
            if (!event.text.isEmpty()) {
                m_accumulated += event.text;
                emit delta(event.text);
                if (generation != m_generation) return;
            }
            complete();
            return;
        case Event::Rejected:
            fail({event.failureKind, event.text},
                 m_input == Input::Audio && (event.failureKind == ProviderFailureKind::RateLimited
                                            || event.failureKind == ProviderFailureKind::Authentication)
                     ? Retry::Never : Retry::AfterRejection);
            return;
        case Event::Failed:
            fail({event.failureKind, event.text}, Retry::Never);
            return;
        }
    }
}

void StreamingRefinement::fail(ProviderFailure failure, Retry retry)
{
    if (m_input == Input::ScreenLearning) {
        failure.message = screenLearningFailure;
        m_buffer.clear();
        m_accumulated.clear();
        retry = Retry::Never;
    }
    QPointer<QNetworkReply> reply = takeReply();
    const bool queuedAbort = m_parsing;
    if (reply && !queuedAbort) reply->abort();
    if (retry == Retry::Never || !retryAtStandardSpeed(failure.message, retry == Retry::AfterRejection)) {
        m_standardFallback = nullptr;
        failure.httpStatus = reply ? reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() : 0;
        emit failed(failure);
    }
    // A failure listener may drain deferred deletes or start another request.
    if (reply && queuedAbort) {
        QMetaObject::invokeMethod(reply, &QNetworkReply::abort, Qt::QueuedConnection);
    }
}

bool StreamingRefinement::retryAtStandardSpeed(const QString &reason, bool latchOnSuccess)
{
    const auto fallback = std::exchange(m_standardFallback, nullptr);
    // Output already delivered to listeners must never be replayed.
    if (!fallback || !m_accumulated.isEmpty()) return false;
    if (m_input == Input::Audio) {
        // Only resend a recording when the server explicitly rejects Fast.
        const bool tierError = reason.contains(QStringLiteral("service_tier"), Qt::CaseInsensitive)
            || reason.contains(QStringLiteral("service tier"), Qt::CaseInsensitive)
            || reason.contains(QStringLiteral("priority tier"), Qt::CaseInsensitive);
        if (!latchOnSuccess || !tierError) return false;
    }
    qWarning().noquote() << m_provider.toLower()
                        << "fast mode failed, retrying at standard speed:" << reason;
    m_latchOnSuccess = latchOnSuccess;
    post(fallback());
    return true;
}

QString StreamingRefinement::failureMessage(const QString &detail) const
{
    return (m_input == Input::Audio ? QStringLiteral("Astra transcription failed: ")
                                   : m_provider + QStringLiteral(" refinement failed: ")) + detail;
}

void StreamingRefinement::complete()
{
    if (m_input != Input::Audio && m_accumulated.isEmpty()) {
        fail({ProviderFailureKind::InvalidResult, failureMessage(QStringLiteral("empty response"))},
             Retry::AfterRejection);
        return;
    }
    QPointer<QNetworkReply> reply = takeReply();
    m_standardFallback = nullptr;
    if (m_latchOnSuccess) {
        m_latchOnSuccess = false;
        m_unavailableFastTiers.insert(m_fastTier);
        qInfo().noquote() << m_provider.toLower()
                         << m_fastTier << "tier rejected but standard succeeded; skipping that tier until restart";
    }
    const QString result = std::exchange(m_accumulated, {});
    m_buffer.clear();
    const quint64 generation = m_generation;
    QMetaObject::invokeMethod(this, [this, reply, result, generation] {
        if (reply) reply->abort();
        if (generation == m_generation) emit completed(result);
    }, Qt::QueuedConnection);
}

} // namespace speecher
