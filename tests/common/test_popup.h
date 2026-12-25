#pragma once

#include "dictation/DictationSession.h"
#include "dictation/SelectionEditPresentation.h"
#include "platform/PopupPositioner.h"

#include <QQuickItem>
#include <QQuickWindow>
#include <QTest>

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
    return capsule->parentItem()->property("target").toSizeF();
}

// Draws as many frames as the popup's longest changes take, however long the
// machine needs for them, for a suite whose frames each move the animations on
// by the same step. False if the window stops drawing, as when it hides.
inline bool playThrough(QQuickWindow *window, int frames = 60)
{
    int drawn = 0;
    const auto counting = QObject::connect(window, &QQuickWindow::afterAnimating, window, [&drawn] { ++drawn; });
    for (int before = -1; drawn < frames && drawn > before;) {
        before = drawn;
        window->update();
        (void)QTest::qWaitFor([&] { return drawn > before || !window->isVisible(); }, 5000);
    }
    QObject::disconnect(counting);
    return drawn >= frames;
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
