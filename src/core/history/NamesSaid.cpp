#include "core/history/NamesSaid.h"

#include "core/history/HistoryEntry.h"

#include <QHash>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>

namespace speecher {

QStringList namesSaid(const QList<HistoryLine> &lines)
{
    // After a greeting or "I'm", or last in a sentence after a comma.
    static const QRegularExpression address(
        QStringLiteral(R"((?:\b(?i:hi|hey|hello|thanks|thank you|morning|welcome|bye|i'm|i am|this is|my name is),? )"
                       R"((?<name>\p{Lu}[\p{L}'’-]*\p{Ll})|, (?<last>\p{Lu}[\p{L}'’-]*\p{Ll})(?=[.?!])))"),
        QRegularExpression::UseUnicodePropertiesOption);
    // What people greet or end on that is nobody.
    static const QSet<QString> nobody{
        QStringLiteral("All"),      QStringLiteral("Everyone"), QStringLiteral("Everybody"), QStringLiteral("God"),
        QStringLiteral("Guys"),     QStringLiteral("Team"),     QStringLiteral("There"),     QStringLiteral("You"),
        QStringLiteral("Monday"),   QStringLiteral("Tuesday"),  QStringLiteral("Wednesday"), QStringLiteral("Thursday"),
        QStringLiteral("Friday"),   QStringLiteral("Saturday"), QStringLiteral("Sunday"),    QStringLiteral("January"),
        QStringLiteral("February"), QStringLiteral("March"),    QStringLiteral("April"),     QStringLiteral("June"),
        QStringLiteral("July"),     QStringLiteral("August"),   QStringLiteral("September"), QStringLiteral("October"),
        QStringLiteral("November"), QStringLiteral("December")};
    QStringList names;
    QHash<QString, int> times;
    for (const HistoryLine &line : lines) {
        for (const QRegularExpressionMatch &match : address.globalMatch(line.text)) {
            const QString name = match.captured(match.hasCaptured(u"name") ? u"name" : u"last");
            if (!nobody.contains(name) && times[name]++ == 0) {
                names.append(name);
            }
        }
    }
    std::ranges::stable_sort(names, std::ranges::greater{}, [&times](const QString &name) { return times.value(name); });
    return names;
}

} // namespace speecher
