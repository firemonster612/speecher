#pragma once

#include "dictation/DictationTypes.h"

#include <QMetaType>
#include <QString>

#include <functional>

namespace speecher {

// How a dictation ended, as the popup presents it. Each front end maps a kind
// to its own symbol; a clipboard-only receipt never shows a "sent" icon.
enum class PopupOutcome {
    // The text went into the Target.
    Inserted,
    // The text is on the clipboard only.
    Copied,
    // A fallback did the work: another provider stood in for an unavailable
    // one, or refinement failed and the raw transcript was delivered.
    Fallback,
    Error,
    // The person cancelled the session; nothing was delivered.
    Cancelled,
};

// Between the parts of a receipt or an error: what happened first, then each
// note on it ("Copied • Your selection changed").
QString popupMessageSeparator();

// What a cancelled session's popup says. It stays up as long as a delivered
// result does.
QString cancelledOutcomeText();

// An error dismisses itself after popupErrorDismissMs, with a countdown bar
// beneath it: never sooner than this, and longer for a longer message so it
// can be read, up to 30 seconds.
inline constexpr int kPopupErrorMinimumMs = 8000;
int popupErrorDismissMs(const QString &message);

// problem with a full stop, for more to follow.
QString asSentence(const QString &problem);

// What the popup says while the person talks: standIn takes the dictation in
// place of the speech services that issues say couldn't, none can and it is
// only being recorded, or the microphone was lost and is back, or another is.
QString standInNotice(const QList<ProviderAttemptIssue> &issues, const QString &standIn, const ProviderLabels &labels);
QString onlyRecordingNotice();
QString microphoneCutOutNotice();

// What a failed dictation whose recording History has says: title, then why and
// how much is saved ("ChatGPT reached a usage limit. Your 4 min 12 s are safe
// in History.").
QString savedDictationText(const QString &title, const QString &problem, int audioMs);

// The one thing an error or a receipt can offer: a settings page, the system's
// permission panel for what was refused, or the recording transcribed after
// all.
enum class ErrorFix {
    None,
    SettingsPage,
    MicrophonePermission,
    AccessibilityPermission,
    TryAgain,
    // A cancel's.
    Undo,
};
struct PopupErrorAction {
    ErrorFix fix = ErrorFix::None;
    // The settings page to open, for SettingsPage.
    QString pageId{};
    // History has all that was said, so nothing is lost by not taking it.
    bool saved = false;
};
// The fix for a speech service that cannot start or a sign-in that was
// turned down: each is set up on Models.
inline PopupErrorAction modelsPageFix()
{
    return {ErrorFix::SettingsPage, QStringLiteral("models")};
}

// What the popup says once a Dictation Session delivered: the receipt
// ("Sent to the app"), then a note on the fallbacks that did the work and why, in
// one line. Exactly the receipt and speech warning of a session without a
// fallback. The fix opens Models when a sign-in was turned down.
struct DictationOutcome {
    QString message;
    PopupOutcome outcome = PopupOutcome::Inserted;
    PopupErrorAction fix;
};
DictationOutcome dictationOutcome(const QString &receipt,
                                  bool copiedOnly,
                                  const ProviderHistory &history,
                                  bool usedRawTranscript,
                                  const QString &speechWarning,
                                  const ProviderLabels &labels);
} // namespace speecher

Q_DECLARE_METATYPE(speecher::PopupErrorAction)
