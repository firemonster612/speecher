#pragma once

// The SQL History's store and its search index share.

#include <QDateTime>
#include <QString>
#include <QStringList>
#include <QVariant>

namespace speecher::historysql {

// Columns are named with their table, since a search joins the index, whose
// columns share their names.
// What every question leaves out: entries waiting on an Undo.
inline const QString visible = QStringLiteral("entries.deleted_at IS NULL");
// Dictations without words yet, and those whose dictation is over.
inline const QString unfinished = QStringLiteral("entries.outcome = 'unfinished'");
inline const QString waiting = QStringLiteral("(entries.outcome = 'unfinished' AND entries.finished_at IS NOT NULL)");
// What the list shows: entries with words to find, and those waiting for
// theirs. Recordings keep theirs.
inline const QString listed =
    visible + QStringLiteral(" AND (entries.text IS NOT NULL OR entries.kind = 'recording' OR ") + waiting
    + QStringLiteral(")");

// Takes what was deleted out of the write-ahead log too.
inline const QString checkpoint = QStringLiteral("PRAGMA wal_checkpoint(TRUNCATE)");

// Runs one statement on a named connection, logging why it failed.
bool run(const QString &connection, const QString &statement);

// text as a value, null when empty.
inline QVariant nonEmpty(const QString &text)
{
    return text.isEmpty() ? QVariant(QMetaType(QMetaType::QString)) : QVariant(text);
}

// A WHERE clause and its values, built up a condition at a time, over the
// entries alone or, for a search the index answers, joined to it.
struct Where {
    QStringList conditions;
    QVariantList values;
    bool joinsIndex = false;

    void add(const QString &condition, const QVariantList &conditionValues = {});
    // Finished in [from, to); an invalid bound is open.
    void addRange(const QDateTime &from, const QDateTime &to);
    QString sql() const;
    QString from() const;
    // Newest first. Ordered by the index's rowid where it is joined, so it
    // hands over its matches newest first and stops at the page's end.
    QString newestFirst() const;
};

} // namespace speecher::historysql
