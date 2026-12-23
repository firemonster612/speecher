#pragma once

#include <QStringList>

namespace speecher {

struct HistoryLine;

// The names people in a Recording call each other or themselves by ("Hi
// Priya", "Thanks for that, Tomas.", "I'm Dana"), the most said first: who a
// speaker may be. It misses more than it finds, since a wrong one is only in
// the way.
QStringList namesSaid(const QList<HistoryLine> &lines);

} // namespace speecher
