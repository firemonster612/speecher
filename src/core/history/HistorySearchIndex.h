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

private:
    QString m_connection;
    bool m_trigram = false;
    // The index removes deleted text from its segments as it goes (FTS5's
    // secure-delete, SQLite 3.42 and later).
    bool m_secureDelete = false;
};

} // namespace speecher
