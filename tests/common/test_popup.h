#pragma once

#include "dictation/DictationSession.h"
#include "dictation/SelectionEditPresentation.h"
#include "platform/PopupPositioner.h"

#include <QQuickItem>
#include <QQuickWindow>

namespace speecher::test {

// Says where the popup went and leaves it there.
class RecordingPositioner final : public PopupPositioner {
public:
    using PopupPositioner::PopupPositioner;

    void configurePopup(PopupSurface &) override { ++configured; }
    void positionBottomCenter(PopupSurface &) override { ++positioned; }

    int configured = 0;
    int positioned = 0;
};

inline QQuickItem *capsuleOf(QQuickWindow *window)
{
    return window->findChild<QQuickItem *>(QStringLiteral("capsule"));
}

// The size the capsule settles at for the popup's phase; a receipt's hugs
// its words, which each platform's fonts set.
inline QSizeF settledSize(QQuickItem *capsule)
{
    // The capsule's slot is the popup's.
    return capsule->parentItem()->parentItem()->property("target").toSizeF();
}

// An edit to the selection up for review, or with a follow-up to it starting.
inline void showReview(DictationSession *session, bool following)
{
    SelectionEditReview edit = selectionEditReview(
        QStringLiteral("Can you send me the deck when you get a chance?"),
        QStringLiteral("Can you send me the slides when you can?"), {QStringLiteral("make it shorter")},
        reviewKeysFor(true, true, QString(), QStringLiteral("Ctrl+Space")));
    edit.following = following;
    emit session->stateChanged(DictationState::Reviewing);
    emit session->popupSelectionEditReviewRequested(edit);
}

} // namespace speecher::test
