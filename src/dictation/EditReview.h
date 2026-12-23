#pragma once

#include "core/Target.h"
#include "dictation/DictationPlan.h"
#include "dictation/RunOverrides.h"
#include "dictation/SelectionEditPresentation.h"
#include "dictation/SessionReceipt.h"

#include <QObject>

#include <optional>

namespace speecher {

// The selection edit a Dictation Session holds for review, and whether a
// follow-up instruction for it is being dictated. A follow-up dictates on top
// of the revision under review and goes back to it when it comes to nothing.
class EditReview : public QObject {
    Q_OBJECT

public:
    // A revision of the selection: the edit, what was said for it, and the
    // session it came from.
    struct Revision {
        QString edit;
        QStringList instructions;
        Target target;
        AppSettings settings;
        DictationPlan plan;
        RunOverrides overrides;
        SessionReceipt receipt;
        // What Insights records for it, across every instruction.
        int spokenWords = 0;
        int listeningMs = 0;
    };

    // A revision is under review, a follow-up to it dictated or not.
    bool isUp() const;
    bool followingUp() const;
    // The revision under review; only while one is up.
    const Revision &revision() const;

    // Puts revision under review. A follow-up's adds to the revision before
    // it: its instructions, words and listening time follow those before, and
    // the providers it ran on follow theirs.
    void revise(Revision revision);
    // Shows the review again, as one being followed up.
    void startFollowUp();
    // The follow-up came to nothing: the revision before stays.
    void endFollowUp();
    void end();

    // The keys the review names. A review that is up shows again when they
    // change.
    void setKeys(const ReviewKeys &keys);
    // Shows the revision under review, unless setKeys() has since it came up.
    void show();

signals:
    void shown(const speecher::SelectionEditReview &review);

private:
    std::optional<Revision> m_revision;
    bool m_followingUp = false;
    // The review on screen is as it is now.
    bool m_shown = false;
    ReviewKeys m_keys;
};

} // namespace speecher
