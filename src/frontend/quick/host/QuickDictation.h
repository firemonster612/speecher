#pragma once

#include "dictation/PopupPresentation.h"
#include "frontend/quick/host/HostSingleton.h"

#include <QObject>
#include <QQmlEngine>
#include <QTimer>
#include <QVariantMap>

namespace speecher {

class ApplicationController;
struct SelectionEditReview;

// What the popup shows of a dictation. Delivered is a receipt on show, a
// cancel's too.
enum class PopupPhase {
    Idle,
    Starting,
    Listening,
    Paused,
    Transcribing,
    Refining,
    Delivering,
    Delivered,
    Review,
    Error,
};

// The UI's DictationState: a dictation as the popup shows it, in plain
// values and with the popup's commands as signals. Dictation, the live one,
// fills it from the session; a page makes its own to play a made-up
// dictation in a preview, and nothing connects that one to the session. The
// UI words every phase itself.
class QuickDictationState : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(DictationState)
    // The PopupPhase by name: idle (no popup), starting, listening, paused,
    // transcribing, refining, delivering, delivered, review or error. A page's
    // demo sets it; an unknown name is refused with a warning in the log.
    Q_PROPERTY(QString state READ state WRITE setState NOTIFY stateChanged)
    // A sign-in renews before the dictation can go on, until the next state.
    Q_PROPERTY(bool renewing MEMBER m_renewing NOTIFY renewingChanged)
    // The input level, 0 to 1.
    Q_PROPERTY(qreal level MEMBER m_level NOTIFY levelChanged)
    // Seconds listened, pauses left out.
    Q_PROPERTY(int elapsed MEMBER m_elapsed NOTIFY elapsedChanged)
    // The last words heard, as many as the Live text length setting keeps;
    // empty while live text is off.
    Q_PROPERTY(QString words MEMBER m_words NOTIFY wordsChanged)
    // What to know while it goes on, such as a backup having taken over;
    // empty for nothing.
    Q_PROPERTY(QString notice MEMBER m_notice NOTIFY noticeChanged)
    // The microphone sends only silence while listening, as a muted one does.
    Q_PROPERTY(bool notHearing MEMBER m_notHearing NOTIFY notHearingChanged)
    // The last words of the refined text as it streams in.
    Q_PROPERTY(QString refined MEMBER m_refined NOTIFY refinedChanged)
    // delivered: { title, detail, outcome, page, action }. outcome is inserted,
    // copied (on the clipboard only), fallback (another provider or the raw
    // transcript stood in) or cancelled; page is the settings page that
    // fixes what a fallback stood in for, or empty; action undo for a cancel
    // that can be, or empty.
    Q_PROPERTY(QVariantMap receipt MEMBER m_receipt NOTIFY receiptChanged)
    // review: the edit to a selection. { instruction (what was said,
    // quoted), whole and folded (the edit as segments, { kind: same|added|
    // removed, text }; folded keeps the changes and a few words around them,
    // and is empty when the edit is short), summary ("2 changes"), keepKeys,
    // replaceKeys and followUpKeys (the keys that answer it, each a list,
    // empty for none), following (a follow-up is being dictated) }. While
    // idle, the keys are those the configured shortcuts would give a review.
    Q_PROPERTY(QVariantMap review MEMBER m_review NOTIFY reviewChanged)
    // error: { title, detail, page, action, saved, dismissMs }, page the
    // settings page that fixes it, or empty; action tryAgain or empty; saved
    // that History has all of it; dismissMs how long it stays up before it dismisses
    // itself, not counting while it is held, 0 for until the person does.
    Q_PROPERTY(QVariantMap error MEMBER m_error NOTIFY errorChanged)

public:
    explicit QuickDictationState(QObject *parent = nullptr);

    QString state() const;
    void setState(const QString &name);

signals:
    void stateChanged();
    void renewingChanged();
    void levelChanged();
    void elapsedChanged();
    void wordsChanged();
    void refinedChanged();
    void noticeChanged();
    void notHearingChanged();
    void receiptChanged();
    void reviewChanged();
    void errorChanged();

    void startRequested();
    void stopRequested();
    // Pauses, or resumes while paused.
    void pauseRequested();
    // Throws the dictation away, keeps the original under review, or
    // dismisses an error.
    void cancelRequested();
    // review: puts the edit in place of the selection.
    void replaceRequested();
    // review: dictates a further instruction for the same selection.
    void followUpRequested();
    // delivered or error: opens the page that fixes it.
    void errorActionRequested();
    // The pointer rests on the popup (held) or has left it. An error's
    // countdown waits while it is held; the popup says so again each time an
    // error shows.
    void errorHoldRequested(bool held);

protected:
    // Moves the popup to phase. The live Dictation also starts and stops an
    // error's countdown here.
    virtual void setPhase(PopupPhase phase);

    PopupPhase m_phase = PopupPhase::Idle;
    bool m_renewing = false;
    qreal m_level = 0;
    int m_elapsed = 0;
    QString m_words;
    QString m_refined;
    QString m_notice;
    bool m_notHearing = false;
    QVariantMap m_receipt;
    QVariantMap m_review;
    QVariantMap m_error;
};

// The UI's Dictation singleton: the controller's Dictation Session as the
// popup shows it, and the popup's commands carried to the controller and the
// session. The popup comes and goes as the session asks; an error waits
// popupErrorDismissMs, and as long again as it is held, before it dismisses
// itself.
class QuickDictation final : public QuickDictationState, public HostSingleton<QuickDictation> {
    Q_OBJECT
    QML_NAMED_ELEMENT(Dictation)
    QML_SINGLETON

public:
    explicit QuickDictation(ApplicationController *controller, QObject *parent = nullptr);

    // An error, the session's or one from outside it, such as a start the
    // microphone was refused for; the host shows the popup for the latter.
    void showError(const QString &message, const PopupErrorAction &fix = {});
    // Tests shorten every error's countdown to ms; 0 goes back to
    // popupErrorDismissMs.
    static void setErrorDismissMs(int ms);

signals:
    // The settings page an error or a receipt offers as its fix.
    void pageRequested(const QString &pageId);

private:
    void followSession(DictationState state);
    void showReceipt(const QString &message, PopupOutcome outcome, const PopupErrorAction &fix);
    void setReview(const SelectionEditReview &review);
    void showConfiguredReviewKeys();
    void startErrorDismissal();
    void holdError(bool held);
    void dismissError();
    void openFix();
    void cancel();
    void updateElapsed();
    void setPhase(PopupPhase phase) override;
    template <typename T>
    void update(T &member, const T &value, void (QuickDictationState::*changed)());

    ApplicationController *m_controller;
    QTimer m_errorDismissal;
    bool m_errorHeld = false;
    // What is left of the countdown while it is held.
    int m_errorRemainingMs = 0;
    // Ticks elapsed on each whole second listened.
    QTimer m_clock;
};

} // namespace speecher
