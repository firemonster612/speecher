#pragma once

#include "core/history/HistoryEntry.h"
#include "core/history/HistorySql.h"

#include <QString>

namespace speecher {

// History's FTS5 trigram index, or the scan that stands in for it where
// SQLite has no trigram tokenizer: keeps it in step with the entries, asks it
// what a search asks, and takes deleted words out of it.
class HistorySearchIndex {
public:
    // Makes or catches up the index on a named connection whose entries
    // table exists.
    explicit HistorySearchIndex(const QString &connection);

    bool usesTrigrams() const;
    // What a query asks of the listed entries, on every page.
    historysql::Where matching(const HistoryQuery &query) const;
    // After a permanent delete: the index's segments keep what was deleted
    // until merged, where SQLite can't delete it from them as it goes.
    void eraseDeletedText() const;

    // Taking one entry's words out of the index takes milliseconds, so where
    // many go at once it starts over instead: it is emptied, and what stays is
    // indexed again, a short step at a time. Search scans until it is
    // complete. The file keeps that it isn't, for the next open to start over.
    // False, with the index as it was, when the file refused that.
    bool startOver();
    bool complete() const { return m_complete; }
    // Empties some of it, or indexes some more entries. False when the file
    // refused it, for the caller to try again later.
    bool step();
    // Empties all that is left to empty, so nothing deleted is in it.
    bool empty();

private:
    // Notes in the file that the index lacks entries.
    bool markStale() const;
    // Commits what worked, or rolls back. False when it did.
    bool finish(bool worked) const;

    QString m_connection;
    bool m_trigram = false;
    // The index removes deleted text from its segments as it goes (FTS5's
    // secure-delete, SQLite 3.42 and later).
    bool m_secureDelete = false;
    bool m_complete = true;
    // While not complete: whether what it held is gone.
    bool m_emptied = false;
};

} // namespace speecher
