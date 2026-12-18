#pragma once

#include "providers/ProviderFailureClassification.h"

#include <optional>

namespace speecher {

// StopPending still waits for the handshake, but takes no more audio.
// Completion, cancellation and failure all leave the stream Ended.
enum class SpeechSocketState { Idle, Connecting, StopPending, Streaming, Finalizing, Ended };

inline bool canQueueAudio(SpeechSocketState state)
{
    return state == SpeechSocketState::Idle || state == SpeechSocketState::Connecting;
}

inline bool awaitingConnection(SpeechSocketState state)
{
    return state == SpeechSocketState::Connecting || state == SpeechSocketState::StopPending;
}

inline SpeechPhase socketPhase(SpeechSocketState state)
{
    if (state == SpeechSocketState::Finalizing) return SpeechPhase::Finalize;
    if (state == SpeechSocketState::Streaming) return SpeechPhase::Streaming;
    return SpeechPhase::Connect;
}

inline bool isAuthenticationError(const QString &message)
{
    return message.contains(QStringLiteral("401"))
        || message.contains(QStringLiteral("403"))
        || message.contains(QStringLiteral("unauthorized"), Qt::CaseInsensitive)
        || message.contains(QStringLiteral("forbidden"), Qt::CaseInsensitive);
}

// Whether a socket error only reports that the server's side of a live stream
// went away. Qt cannot tell a server ending the stream from a dropped
// connection at this point: a clean close (the server sends a Close frame,
// then shuts TCP while the client's data is unread) resets the connection, and
// Qt reports RemoteHostClosedError, in ConnectedState, before the Close frame
// is visible through any public API; closeCode() reads 1000 either way. So a
// live stream the client has not asked to finish treats every remote end as
// the server ending it and rolls over; Qt always emits disconnected() after
// this error, and the disconnected handler does that. A stream that keeps
// ending straight away still fails: the Dictation Session treats an attempt
// that ends within its stable window as a failure.
inline bool isRemoteClose(QAbstractSocket::SocketError error)
{
    return error == QAbstractSocket::RemoteHostClosedError;
}

struct SpeechSocketFailure {
    SpeechPhase phase;
    ProviderFailureKind kind;
};

inline std::optional<SpeechSocketFailure> speechSocketFailure(SpeechSocketState state,
                                                              QAbstractSocket::SocketError error,
                                                              const QString &detail)
{
    if (state == SpeechSocketState::Ended || (state == SpeechSocketState::Streaming && isRemoteClose(error))) {
        return std::nullopt;
    }
    if (isAuthenticationError(detail)) {
        return SpeechSocketFailure{SpeechPhase::Authentication, ProviderFailureKind::Authentication};
    }
    return SpeechSocketFailure{socketPhase(state), webSocketFailureKind(error, detail)};
}

} // namespace speecher
