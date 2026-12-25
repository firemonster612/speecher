#include "core/history/HistorySearchIndex.h"

#include <QDebug>
#include <QSet>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>

namespace speecher {

using historysql::Where;
using historysql::listed;
using historysql::run;

namespace {

// Search terms shorter than a trigram can't use the index; alone, they scan
// only this many of the newest entries.
constexpr int shortSearchWindow = 2000;

const QString fields = QStringLiteral("text, raw_text, app_name, title");
// SQLite's largest id.
const QString everyEntry = QStringLiteral("9223372036854775807");

// A term as an FTS5 string, which the trigram tokenizer matches as a substring.
QString ftsString(const QString &term)
{
    return QLatin1Char('"') + QString(term).replace(QLatin1Char('"'), QStringLiteral("\"\"")) + QLatin1Char('"');
}

QString kindList(const QList<HistoryKind> &kinds)
{
    QStringList names;
    for (const HistoryKind kind : kinds) {
        names.append(QLatin1Char('\'') + historyKindName(kind) + QLatin1Char('\''));
    }
    return names.join(QStringLiteral(", "));
}

// What an entry says, in lower case as the index has it, for instr to look for
// term in. lower() knows only ASCII's capitals, so those of term's other
// letters are replaced one by one.
QString textFoldedFor(const QString &term)
{
    QString text = QStringLiteral("lower(coalesce(entries.text, '') || char(10) || coalesce(entries.raw_text, '')"
                                  " || char(10) || coalesce(entries.app_name, '') || char(10)"
                                  " || coalesce(entries.title, ''))");
    const QList<uint> letters = term.toUcs4();
    for (const uint letter : QSet<uint>(letters.begin(), letters.end())) {
        const uint capital = QChar::toUpper(letter);
        if (letter > 0x7f && capital != letter) {
            text = QStringLiteral("replace(%1, char(%2), char(%3))").arg(text, QString::number(capital), QString::number(letter));
        }
    }
    return text;
}

} // namespace

// The index lives in the file, but the triggers that keep it in step are made
// for this connection only. An SQLite without the trigram tokenizer then
// never touches the index, which it couldn't open, and marks it stale for the
// next open that can.
HistorySearchIndex::HistorySearchIndex(const QString &connection)
    : m_connection(connection)
{
    const auto exec = [this](const QString &statement) { run(m_connection, statement); };
    QSqlQuery probe(QSqlDatabase::database(m_connection));
    // SPEECHER_HISTORY_WITHOUT_TRIGRAM=1 stands in for an SQLite without it,
    // for tests of the scan.
    m_trigram = qEnvironmentVariableIntValue("SPEECHER_HISTORY_WITHOUT_TRIGRAM") != 1
        && probe.exec(QStringLiteral("CREATE VIRTUAL TABLE temp.trigram_probe USING fts5(x, tokenize = 'trigram')"));
    if (!m_trigram) {
        qInfo().noquote() << "history search scans without an index: SQLite has no FTS5 trigram tokenizer,"
                          << probe.lastError().text();
        markStale();
        // An index an earlier open wrote would go on holding the words of
        // entries deleted from here, so its segments and their terms go. The
        // averages (1) and structure (10) records stay: without them the next
        // open that can read the index finds it corrupt instead of rebuilding.
        QSqlQuery index(QSqlDatabase::database(m_connection));
        if (index.exec(QStringLiteral("SELECT 1 FROM sqlite_master WHERE name = 'entries_fts_idx'")) && index.next()) {
            exec(QStringLiteral("DELETE FROM entries_fts_data WHERE id NOT IN (1, 10)"));
            exec(QStringLiteral("DELETE FROM entries_fts_idx"));
        }
        return;
    }
    exec(QStringLiteral("DROP TABLE temp.trigram_probe"));
    bool created = false;
    {
        QSqlQuery existing(QSqlDatabase::database(m_connection));
        created = existing.exec(QStringLiteral("SELECT 1 FROM sqlite_master WHERE name = 'entries_fts'"))
            && !existing.next();
    }
    exec(QStringLiteral("CREATE VIRTUAL TABLE IF NOT EXISTS entries_fts USING fts5(text, raw_text, app_name, title,"
                        " content = 'entries', content_rowid = 'id', tokenize = 'trigram')"));
    {
        // Kept in the index's own config, so set again at each open in case
        // an older SQLite wrote the index.
        QSqlQuery secure(QSqlDatabase::database(m_connection));
        m_secureDelete =
            secure.exec(QStringLiteral("INSERT INTO entries_fts(entries_fts, rank) VALUES ('secure-delete', 1)"));
    }
    {
        QSqlQuery stale(QSqlDatabase::database(m_connection));
        m_complete = !(stale.exec(QStringLiteral("SELECT stale FROM search_state")) && stale.next());
    }
    // The last entry step has indexed: the triggers leave the later ones to it.
    exec(QStringLiteral("CREATE TEMP TABLE entries_indexed AS SELECT %1 AS id")
             .arg(m_complete ? everyEntry : QStringLiteral("0")));
    exec(QStringLiteral("CREATE TEMP TRIGGER entries_fts_insert AFTER INSERT ON main.entries"
                        " WHEN new.id <= (SELECT id FROM entries_indexed) BEGIN"
                        " INSERT INTO entries_fts(rowid, %1) VALUES (new.id, new.text, new.raw_text, new.app_name, new.title);"
                        " END")
             .arg(fields));
    exec(QStringLiteral("CREATE TEMP TRIGGER entries_fts_delete AFTER DELETE ON main.entries"
                        " WHEN old.id <= (SELECT id FROM entries_indexed) BEGIN"
                        " INSERT INTO entries_fts(entries_fts, rowid, %1)"
                        " VALUES ('delete', old.id, old.text, old.raw_text, old.app_name, old.title);"
                        " END")
             .arg(fields));
    exec(QStringLiteral("CREATE TEMP TRIGGER entries_fts_update AFTER UPDATE OF %1 ON main.entries"
                        " WHEN old.id <= (SELECT id FROM entries_indexed) BEGIN"
                        " INSERT INTO entries_fts(entries_fts, rowid, %1)"
                        " VALUES ('delete', old.id, old.text, old.raw_text, old.app_name, old.title);"
                        " INSERT INTO entries_fts(rowid, %1) VALUES (new.id, new.text, new.raw_text, new.app_name, new.title);"
                        " END")
             .arg(fields));
    if (created && m_complete) {
        exec(QStringLiteral("INSERT INTO entries_fts(entries_fts) VALUES ('rebuild')"));
    }
}

bool HistorySearchIndex::usesTrigrams() const
{
    return m_trigram;
}

Where HistorySearchIndex::matching(const HistoryQuery &query) const
{
    Where where;
    const QStringList terms = historySearchTerms(query.text);
    QStringList indexed;
    QStringList scanned;
    bool onlyShort = !terms.isEmpty();
    for (const QString &term : terms) {
        // The tokenizer counts characters, which a QString's size doesn't
        // where one takes two UTF-16 units, as an emoji does.
        const bool isShort = term.toUcs4().size() < 3;
        onlyShort = onlyShort && isShort;
        (m_trigram && m_complete && !isShort ? indexed : scanned).append(term);
    }
    if (!indexed.isEmpty()) {
        for (QString &term : indexed) {
            term = ftsString(term);
        }
        where.joinsIndex = true;
        where.add(QStringLiteral("entries_fts MATCH ?"), {indexed.join(QLatin1Char(' '))});
    } else if (m_trigram && onlyShort) {
        where.add(QStringLiteral("entries.id >= (SELECT min(id) FROM (SELECT entries.id FROM entries WHERE %1"
                                 " ORDER BY entries.id DESC LIMIT %2))")
                      .arg(listed, QString::number(shortSearchWindow)));
    }
    where.add(listed);
    for (const QString &term : std::as_const(scanned)) {
        where.add(QStringLiteral("instr(%1, ?) > 0").arg(textFoldedFor(term)), {term});
    }
    if (!query.kinds.isEmpty()) {
        where.add(QStringLiteral("entries.kind IN (%1)").arg(kindList(query.kinds)));
    }
    if (!query.app.isEmpty()) {
        where.add(QStringLiteral("entries.app_name = ?"), {query.app});
    }
    if (!query.profile.isEmpty()) {
        where.add(QStringLiteral("entries.profile = ?"), {query.profile});
    }
    where.addRange(query.from, query.to);
    if (query.withText) {
        where.add(QStringLiteral("entries.text IS NOT NULL"));
    }
    return where;
}

void HistorySearchIndex::eraseDeletedText() const
{
    if (m_trigram && !m_secureDelete && (m_complete || m_emptied)) {
        run(m_connection, QStringLiteral("INSERT INTO entries_fts(entries_fts) VALUES ('optimize')"));
    }
}

bool HistorySearchIndex::markStale() const
{
    return run(m_connection, QStringLiteral("CREATE TABLE IF NOT EXISTS search_state (stale INTEGER)"))
        && run(m_connection, QStringLiteral("DELETE FROM search_state"))
        && run(m_connection, QStringLiteral("INSERT INTO search_state VALUES (1)"));
}

bool HistorySearchIndex::finish(bool worked) const
{
    QSqlDatabase db = QSqlDatabase::database(m_connection);
    if (worked && db.commit()) {
        return true;
    }
    if (worked) {
        qWarning().noquote() << "history index could not be written:" << db.lastError().text();
    }
    db.rollback();
    return false;
}

bool HistorySearchIndex::startOver()
{
    if (!m_trigram) {
        return false;
    }
    QSqlDatabase::database(m_connection).transaction();
    if (!finish(markStale() && run(m_connection, QStringLiteral("UPDATE entries_indexed SET id = 0")))) {
        return false;
    }
    m_complete = false;
    m_emptied = false;
    return true;
}

bool HistorySearchIndex::empty()
{
    m_emptied = m_emptied
        || (run(m_connection, QStringLiteral("INSERT INTO entries_fts(entries_fts) VALUES ('delete-all')"))
            && run(m_connection, historysql::checkpoint));
    return m_emptied;
}

bool HistorySearchIndex::step()
{
    // Each about ten milliseconds' worth.
    constexpr int stepPages = 1000;
    constexpr int stepEntries = 500;
    constexpr qint64 stepCharacters = 40000;
    QSqlDatabase db = QSqlDatabase::database(m_connection);
    QSqlQuery query(db);
    const auto refused = [&query] {
        qWarning().noquote() << "history index step failed:" << query.lastError().text();
        return false;
    };
    if (!m_emptied) {
        // Its pages first, as 'delete-all' takes them all in one go. Rows 1
        // and 10 are its totals and structure, which that resets.
        if (!query.exec(QStringLiteral("DELETE FROM entries_fts_data WHERE id IN"
                                       " (SELECT id FROM entries_fts_data WHERE id > 10 LIMIT %1)")
                            .arg(stepPages))) {
            return refused();
        }
        return query.numRowsAffected() > 0 || empty();
    }
    query.exec(QStringLiteral("SELECT id, ifnull(length(text), 0) + ifnull(length(raw_text), 0) FROM entries"
                              " WHERE id > (SELECT id FROM entries_indexed) ORDER BY id LIMIT %1")
                   .arg(stepEntries));
    QString last;
    for (qint64 characters = 0; characters < stepCharacters && query.next();) {
        last = query.value(0).toString();
        characters += query.value(1).toLongLong();
    }
    if (query.lastError().isValid()) {
        return refused();
    }
    query.finish();
    db.transaction();
    const bool worked =
        (last.isEmpty() ? run(m_connection, QStringLiteral("DROP TABLE search_state"))
                        : run(m_connection, QStringLiteral("INSERT INTO entries_fts(rowid, %1) SELECT id, %1 FROM entries"
                                                           " WHERE id > (SELECT id FROM entries_indexed) AND id <= %2")
                                                .arg(fields, last)))
        && run(m_connection, QStringLiteral("UPDATE entries_indexed SET id = ") + (last.isEmpty() ? everyEntry : last));
    if (!finish(worked)) {
        return false;
    }
    m_complete = last.isEmpty();
    return true;
}

} // namespace speecher
