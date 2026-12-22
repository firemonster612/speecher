#include "frontend/quick/host/QuickVoices.h"

#include "app/ApplicationController.h"
#include "app/MeetingVoices.h"
#include "core/history/HistoryStore.h"

#include <algorithm>

namespace speecher {

QuickVoices::QuickVoices(ApplicationController *controller, QObject *parent)
    : QObject(parent)
    , m_controller(controller)
{
    connect(controller->voices(), &MeetingVoices::changed, this, &QuickVoices::changed);
}

bool QuickVoices::available() const
{
    return m_controller->voices()->available();
}

bool QuickVoices::on() const
{
    return m_controller->voices()->on();
}

QVariantList QuickVoices::people() const
{
    QVariantList people;
    const auto &known = m_controller->voices()->memory().people;
    for (auto person = known.cbegin(); person != known.cend(); ++person) {
        const HeardVoice &last = *std::ranges::max_element(person.value(), {}, &HeardVoice::at);
        const auto entry = m_controller->history()->entry(last.meeting);
        people.append(QVariantMap{
            {QStringLiteral("name"), person.key()},
            {QStringLiteral("learned"), std::ranges::any_of(person.value(), [](const HeardVoice &heard) {
                 return !heard.print.values.isEmpty();
             })},
            {QStringLiteral("meeting"), entry ? entry->title : QString()},
            {QStringLiteral("at"), last.at},
        });
    }
    return people;
}

QVariantMap QuickVoices::guesses() const
{
    QVariantMap guesses;
    if (!on()) {
        return guesses;
    }
    for (const VoiceGuess &guess : m_controller->voices()->memory().guesses) {
        if (!guess.declined) {
            const QString entry = QString::number(guess.meeting);
            QVariantMap there = guesses.value(entry).toMap();
            there.insert(guess.speaker, guess.name);
            guesses.insert(entry, there);
        }
    }
    return guesses;
}

void QuickVoices::decline(qint64 entry, const QString &speaker)
{
    m_controller->voices()->decline(entry, speaker);
}

void QuickVoices::forget(const QString &name)
{
    m_controller->voices()->forget(name);
}

} // namespace speecher
