#include "dictation/EditReview.h"

#include <utility>

namespace speecher {

bool EditReview::isUp() const
{
    return m_revision.has_value();
}

bool EditReview::followingUp() const
{
    return m_followingUp;
}

const EditReview::Revision &EditReview::revision() const
{
    return *m_revision;
}

void EditReview::revise(Revision revision)
{
    if (m_followingUp && m_revision) {
        const Revision &before = *m_revision;
        revision.instructions = before.instructions + revision.instructions;
        revision.spokenWords += before.spokenWords;
        revision.listeningMs += before.listeningMs;
        // Insights names every provider the edit's instructions ran on.
        revision.receipt.addEarlierServices(before.receipt);
    }
    m_followingUp = false;
    m_shown = false;
    m_revision = std::move(revision);
}

void EditReview::startFollowUp()
{
    m_followingUp = true;
    m_shown = false;
    show();
}

void EditReview::endFollowUp()
{
    m_followingUp = false;
    m_shown = false;
}

void EditReview::end()
{
    m_followingUp = false;
    m_revision.reset();
}

void EditReview::setKeys(const ReviewKeys &keys)
{
    if (std::exchange(m_keys, keys) != keys && isUp()) {
        m_shown = false;
        show();
    }
}

void EditReview::show()
{
    if (std::exchange(m_shown, true)) {
        return;
    }
    SelectionEditReview review =
        selectionEditReview(m_revision->target.selectedText, m_revision->edit, m_revision->instructions, m_keys);
    review.following = m_followingUp;
    emit shown(review);
}

} // namespace speecher
