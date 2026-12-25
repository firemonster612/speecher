#include "core/history/HistoryStore.h"

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSignalBlocker>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTimeZone>
#include <QUuid>

#include <algorithm>

namespace speecher {

using historysql::Where;
using historysql::listed;
using historysql::nonEmpty;
using historysql::visible;
using historysql::waiting;

namespace {

constexpr int schemaVersion = 13;
constexpr qint64 msPerDay = 24LL * 60 * 60 * 1000;
const QString memoryPath = QStringLiteral(":memory:");

// The schema of version 1. The search index is made apart, at each open,
// only where SQLite has the trigram tokenizer (prepareSearchIndex).
const char *const schemaStatements[] = {
    R"(CREATE TABLE entries (
         id INTEGER PRIMARY KEY,
         kind TEXT NOT NULL,
         started_at INTEGER,
         finished_at INTEGER,
         utc_offset_s INTEGER NOT NULL,
         audio_ms INTEGER NOT NULL DEFAULT 0,
         words INTEGER NOT NULL DEFAULT 0,
         app_name TEXT,
         app_id TEXT,
         profile TEXT,
         profile_name TEXT,
         speech TEXT,
         refinement TEXT,
         outcome TEXT NOT NULL,
         title TEXT,
         text TEXT,
         raw_text TEXT,
         audio_path TEXT,
         source_path TEXT,
         transcript_path TEXT,
         transcript_mtime INTEGER,
         kept TEXT NOT NULL,
         deleted_at INTEGER))",
    "CREATE INDEX entries_time ON entries(finished_at DESC, id DESC)",
    "CREATE INDEX entries_app ON entries(app_name)",
    // A Recording's lines, which Meetings fills.
    R"(CREATE TABLE lines (
         id INTEGER PRIMARY KEY,
         entry_id INTEGER NOT NULL REFERENCES entries(id) ON DELETE CASCADE,
         at_ms INTEGER NOT NULL,
         speaker TEXT NOT NULL,
         text TEXT NOT NULL))",
    "CREATE INDEX lines_entry ON lines(entry_id)",
};
// What takes version n to n + 1, from version 1.
const char *const schemaUpgrades[] = {
    // A Recording's RecordingEnd, as recordingEndJson.
    "ALTER TABLE entries ADD COLUMN ending TEXT",
    // The files imported into History (importAll).
    "CREATE TABLE IF NOT EXISTS imports (source TEXT PRIMARY KEY)",
    // When a line was spoken.
    "ALTER TABLE lines ADD COLUMN start_ms INTEGER",
    "ALTER TABLE lines ADD COLUMN end_ms INTEGER",
    // A Recording's HistorySecondPass, as secondPassJson; null for none.
    "ALTER TABLE entries ADD COLUMN second_pass TEXT",
    // A line's words before they were cleaned up.
    "ALTER TABLE lines ADD COLUMN as_spoken TEXT",
    // Whether one microphone heard everyone in a Recording.
    "ALTER TABLE entries ADD COLUMN room INTEGER NOT NULL DEFAULT 0",
    // Whether a Recording is of the microphone alone.
    "ALTER TABLE entries ADD COLUMN microphone_only INTEGER NOT NULL DEFAULT 0",
    // Why an unfinished dictation has no words.
    "ALTER TABLE entries ADD COLUMN problem TEXT",
    // What retention looks for after each dictation, few among many entries.
    // This one first: it fits the next two's queries as well, and of indexes
    // that fit alike SQLite takes the one made last.
    R"(CREATE INDEX IF NOT EXISTS entries_expirable ON entries(finished_at)
         WHERE text IS NOT NULL OR raw_text IS NOT NULL OR app_id IS NOT NULL OR audio_path IS NOT NULL)",
    "CREATE INDEX IF NOT EXISTS entries_audio ON entries(finished_at) WHERE audio_path IS NOT NULL",
    "CREATE INDEX IF NOT EXISTS entries_unfinished ON entries(finished_at) WHERE outcome = 'unfinished'",
};

// What clearing and text retention apply to. An unfinished dictation has a
// retention of its own, and Clear takes it whole.
const QString clearedKinds =
    QStringLiteral("entries.kind IN ('dictation', 'edit', 'file') AND entries.outcome <> 'unfinished'");
// Up to this many entries' words, of this many characters together, go from
// the search index one entry at a time: about a third of a second at most for
// ordinary text.
constexpr int fewEntries = 20;
constexpr qint64 fewCharacters = 200000;
const QString columns = QStringLiteral(
    "entries.id, entries.kind, entries.started_at, entries.finished_at, entries.utc_offset_s, entries.audio_ms,"
    " entries.words, entries.app_name, entries.app_id, entries.profile, entries.profile_name, entries.speech,"
    " entries.refinement, entries.outcome, entries.title, entries.text, entries.raw_text, entries.audio_path,"
    " entries.source_path, entries.transcript_path, entries.kept, entries.ending,"
    " entries.second_pass, entries.room, entries.microphone_only, entries.problem");

QVariant optionalText(const std::optional<QString> &text)
{
    return text ? QVariant(*text) : QVariant(QMetaType(QMetaType::QString));
}

QVariant listJson(const QStringList &list)
{
    return list.isEmpty() ? QVariant(QMetaType(QMetaType::QString))
                          : QVariant(QString::fromUtf8(
                                QJsonDocument(QJsonArray::fromStringList(list)).toJson(QJsonDocument::Compact)));
}

QStringList listFromJson(const QVariant &json)
{
    return QJsonDocument::fromJson(json.toString().toUtf8()).toVariant().toStringList();
}

// " AND entries.id NOT IN (…)" for entries a change must leave alone; empty
// for none.
QString except(const QList<qint64> &ids)
{
    QStringList numbers;
    for (const qint64 id : ids) {
        numbers.append(QString::number(id));
    }
    return ids.isEmpty() ? QString() : QStringLiteral(" AND entries.id NOT IN (%1)").arg(numbers.join(QLatin1Char(',')));
}

QVariant msOf(const QDateTime &time)
{
    return time.isValid() ? QVariant(time.toMSecsSinceEpoch()) : QVariant(QMetaType(QMetaType::LongLong));
}

// The local wall-clock time an entry was made at, wherever this computer is
// now, as the insights log kept it.
QDateTime localTime(const QVariant &ms, int offsetSeconds)
{
    if (ms.isNull()) {
        return {};
    }
    const QDateTime wall = QDateTime::fromMSecsSinceEpoch(ms.toLongLong() + offsetSeconds * 1000LL, QTimeZone::UTC);
    return QDateTime(wall.date(), wall.time());
}

// The entry as kept may hold no more than `kept` allows.
HistoryEntry withinKept(HistoryEntry entry)
{
    if (entry.kept < HistoryKeep::Text) {
        entry.text.reset();
        entry.rawText.reset();
        entry.stats.applicationId.clear();
    }
    if (entry.kept < HistoryKeep::Audio) {
        entry.audioPath.clear();
    }
    return entry;
}

HistoryEntry entryFrom(const QSqlQuery &row)
{
    HistoryEntry entry;
    const int offset = row.value(4).toInt();
    entry.id = row.value(0).toLongLong();
    entry.kind = historyKindFromName(row.value(1).toString()).value_or(HistoryKind::Dictation);
    entry.startedAt = localTime(row.value(2), offset);
    entry.stats.finishedAt = localTime(row.value(3), offset);
    entry.stats.audioMs = row.value(5).toInt();
    entry.stats.words = row.value(6).toInt();
    entry.stats.appName = row.value(7).toString();
    entry.stats.applicationId = row.value(8).toString();
    entry.stats.profile = row.value(9).toString();
    entry.stats.profileName = row.value(10).toString();
    entry.stats.speechProviders = listFromJson(row.value(11));
    entry.stats.refinementProviders = listFromJson(row.value(12));
    entry.outcome = historyOutcomeFromName(row.value(13).toString()).value_or(HistoryOutcome::Delivered);
    entry.title = row.value(14).toString();
    if (!row.value(15).isNull()) {
        entry.text = row.value(15).toString();
    }
    if (!row.value(16).isNull()) {
        entry.rawText = row.value(16).toString();
    }
    entry.audioPath = row.value(17).toString();
    entry.sourcePath = row.value(18).toString();
    entry.transcriptPath = row.value(19).toString();
    entry.kept = historyKeepFromName(row.value(20).toString()).value_or(HistoryKeep::Stats);
    entry.end = recordingEndFromJson(QJsonDocument::fromJson(row.value(21).toString().toUtf8()).object());
    entry.secondPass = secondPassFromJson(QJsonDocument::fromJson(row.value(22).toString().toUtf8()).object());
    entry.room = row.value(23).toBool();
    entry.microphoneOnly = row.value(24).toBool();
    entry.problem = row.value(25).toString();
    return entry;
}

} // namespace

HistoryStore::HistoryStore(const QString &databasePath, const QString &audioFolder, QObject *parent)
    : QObject(parent)
    , m_connection(QStringLiteral("history-") + QUuid::createUuid().toString(QUuid::WithoutBraces))
    , m_audioFolder(audioFolder)
{
    const bool inMemory = databasePath == memoryPath;
    if (!inMemory && !QFile::exists(databasePath)) {
        // Created closed to other users before SQLite writes a byte; its
        // journal files take the same permissions.
        QDir().mkpath(QFileInfo(databasePath).absolutePath());
        QFile file(databasePath);
        if (file.open(QIODevice::WriteOnly)) {
            file.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
        }
    }
    QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_connection);
    db.setDatabaseName(databasePath);
    if (!db.isValid() || !db.open()) {
        qWarning().noquote() << "history store could not open path=" + databasePath
                             << "error=" + db.lastError().text();
        return;
    }
    if (!inMemory) {
        historysql::run(m_connection, QStringLiteral("PRAGMA journal_mode = WAL"));
        historysql::run(m_connection, QStringLiteral("PRAGMA synchronous = NORMAL"));
    }
    // Deleted text is overwritten in the file, not left in free pages.
    historysql::run(m_connection, QStringLiteral("PRAGMA secure_delete = ON"));
    historysql::run(m_connection, QStringLiteral("PRAGMA foreign_keys = ON"));
    connect(&m_indexing, &QTimer::timeout, this, &HistoryStore::indexStep);
    if (createSchema()) {
        m_index.emplace(m_connection);
        if (!m_index->complete()) {
            m_indexing.start();
        }
    }
    purgeDeleted();
    qInfo().noquote() << "history store opened path=" + databasePath
                      << "search=" + QString(searchesByTrigram() ? QStringLiteral("trigram") : QStringLiteral("instr"));
}

HistoryStore::~HistoryStore()
{
    purgeDeleted();
    {
        QSqlDatabase db = QSqlDatabase::database(m_connection, false);
        db.close();
    }
    QSqlDatabase::removeDatabase(m_connection);
}

bool HistoryStore::isOpen() const
{
    return m_index.has_value();
}

bool HistoryStore::searchesByTrigram() const
{
    return m_index && m_index->usesTrigrams();
}

QString HistoryStore::audioFile(const HistoryEntry &entry) const
{
    if (entry.audioPath.isEmpty()) {
        return {};
    }
    return QDir::isAbsolutePath(entry.audioPath) ? entry.audioPath : QDir(m_audioFolder).filePath(entry.audioPath);
}

bool HistoryStore::createSchema()
{
    QSqlQuery version(QSqlDatabase::database(m_connection));
    version.exec(QStringLiteral("PRAGMA user_version"));
    const int stored = version.next() ? version.value(0).toInt() : 0;
    if (stored >= schemaVersion) {
        if (stored > schemaVersion) {
            qWarning().noquote() << "history store was written by a newer Speecher, version" << stored;
        }
        return true;
    }
    QStringList statements;
    if (stored == 0) {
        for (const char *statement : schemaStatements) {
            statements.append(QString::fromUtf8(statement));
        }
    }
    for (int upgrade = std::max(stored, 1); upgrade < schemaVersion; ++upgrade) {
        statements.append(QString::fromUtf8(schemaUpgrades[upgrade - 1]));
    }
    QSqlDatabase db = QSqlDatabase::database(m_connection);
    db.transaction();
    for (const QString &statement : std::as_const(statements)) {
        if (!historysql::run(m_connection, statement)) {
            db.rollback();
            return false;
        }
    }
    historysql::run(m_connection, QStringLiteral("PRAGMA user_version = %1").arg(schemaVersion));
    db.commit();
    return true;
}

qint64 HistoryStore::add(const HistoryEntry &given)
{
    if (!m_index) {
        return 0;
    }
    const HistoryEntry entry = withinKept(given);
    QSqlQuery insert(QSqlDatabase::database(m_connection));
    insert.prepare(QStringLiteral(
        "INSERT INTO entries (kind, started_at, finished_at, utc_offset_s, audio_ms, words, app_name, app_id, profile,"
        " profile_name, speech, refinement, outcome, title, text, raw_text, audio_path, source_path, transcript_path,"
        " kept, room, microphone_only) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"));
    const DictationRecord &stats = entry.stats;
    for (const QVariant &value : QVariantList{
             historyKindName(entry.kind), msOf(entry.startedAt), msOf(stats.finishedAt),
             stats.finishedAt.isValid()   ? stats.finishedAt.offsetFromUtc()
             : entry.startedAt.isValid() ? entry.startedAt.offsetFromUtc()
                                         : 0,
             stats.audioMs, stats.words,
             nonEmpty(stats.appName), nonEmpty(stats.applicationId), nonEmpty(stats.profile), nonEmpty(stats.profileName),
             listJson(stats.speechProviders), listJson(stats.refinementProviders), historyOutcomeName(entry.outcome),
             nonEmpty(entry.title), optionalText(entry.text), optionalText(entry.rawText), nonEmpty(entry.audioPath),
             nonEmpty(entry.sourcePath), nonEmpty(entry.transcriptPath), historyKeepName(entry.kept), entry.room,
             entry.microphoneOnly}) {
        insert.addBindValue(value);
    }
    if (!insert.exec()) {
        qWarning().noquote() << "history store could not add an entry:" << insert.lastError().text();
        return 0;
    }
    const bool counted = (entry.kind == HistoryKind::Dictation || entry.kind == HistoryKind::Edit)
        && (entry.outcome == HistoryOutcome::Delivered || entry.outcome == HistoryOutcome::Copied);
    if (counted && m_records) {
        m_records->append(stats);
        m_records->last().applicationId.clear();
    }
    emit changed();
    return insert.lastInsertId().toLongLong();
}

bool HistoryStore::addAll(const QList<HistoryEntry> &entries)
{
    return addAllMarking(entries, {});
}

bool HistoryStore::importAll(const QString &source, const QList<HistoryEntry> &entries)
{
    return addAllMarking(entries, source);
}

bool HistoryStore::imported(const QString &source) const
{
    QSqlQuery select(QSqlDatabase::database(m_connection));
    select.prepare(QStringLiteral("SELECT 1 FROM imports WHERE source = ?"));
    select.addBindValue(source);
    return m_index && select.exec() && select.next();
}

bool HistoryStore::addAllMarking(const QList<HistoryEntry> &entries, const QString &source)
{
    if (!m_index) {
        return false;
    }
    // Oldest first, so the timeline's order, which is the order entries came
    // in, is also the order they finished in.
    QList<HistoryEntry> oldestFirst = entries;
    std::stable_sort(oldestFirst.begin(), oldestFirst.end(), [](const HistoryEntry &a, const HistoryEntry &b) {
        return a.stats.finishedAt < b.stats.finishedAt;
    });
    QSqlDatabase db = QSqlDatabase::database(m_connection);
    QSignalBlocker quiet(this);
    db.transaction();
    // Refused by the key once source is marked.
    const auto markImported = [&db, &source] {
        QSqlQuery mark(db);
        mark.prepare(QStringLiteral("INSERT INTO imports (source) VALUES (?)"));
        mark.addBindValue(source);
        return mark.exec();
    };
    bool added = source.isEmpty() || markImported();
    for (const HistoryEntry &entry : std::as_const(oldestFirst)) {
        added = added && add(entry) != 0;
    }
    if (!added) {
        db.rollback();
        forgetRecords();
        return false;
    }
    const bool committed = db.commit();
    forgetRecords();
    quiet.unblock();
    emit changed();
    return committed;
}

QList<HistoryHit> HistoryStore::search(const HistoryQuery &query) const
{
    QList<HistoryHit> hits;
    if (!m_index) {
        return hits;
    }
    Where where = m_index->matching(query);
    if (query.beforeId > 0) {
        where.add(QStringLiteral("entries.id < ?"), {query.beforeId});
    }
    QSqlQuery select(QSqlDatabase::database(m_connection));
    select.prepare(QStringLiteral("SELECT %1 FROM %2 WHERE %3 ORDER BY %4 LIMIT %5")
                       .arg(columns, where.from(), where.sql(), where.newestFirst(),
                            QString::number(qMax(0, query.limit))));
    for (const QVariant &value : std::as_const(where.values)) {
        select.addBindValue(value);
    }
    if (!select.exec()) {
        qWarning().noquote() << "history search failed:" << select.lastError().text();
        return hits;
    }
    const QStringList terms = historySearchTerms(query.text);
    while (select.next()) {
        HistoryEntry entry = entryFrom(select);
        const QString highlighted = highlightHistoryMatches(entry.text.value_or(QString()), terms);
        hits.append({std::move(entry), highlighted});
    }
    return hits;
}

int HistoryStore::count(const HistoryQuery &query) const
{
    if (!m_index) {
        return 0;
    }
    const Where where = m_index->matching(query);
    QSqlQuery select(QSqlDatabase::database(m_connection));
    select.prepare(QStringLiteral("SELECT count(*) FROM %1 WHERE %2").arg(where.from(), where.sql()));
    for (const QVariant &value : where.values) {
        select.addBindValue(value);
    }
    return select.exec() && select.next() ? select.value(0).toInt() : 0;
}

std::optional<HistoryEntry> HistoryStore::entry(qint64 id) const
{
    QSqlQuery select(QSqlDatabase::database(m_connection));
    select.prepare(QStringLiteral("SELECT %1 FROM entries WHERE id = ? AND %2").arg(columns, visible));
    select.addBindValue(id);
    if (!m_index || !select.exec() || !select.next()) {
        return std::nullopt;
    }
    return entryFrom(select);
}

QStringList HistoryStore::appNames() const
{
    QStringList names;
    QSqlQuery select(QSqlDatabase::database(m_connection));
    if (m_index
        // Every entry is read either way, and in entries_app's order that takes
        // three times as long.
        && select.exec(QStringLiteral("SELECT app_name FROM entries NOT INDEXED"
                                      " WHERE %1 AND entries.app_name IS NOT NULL"
                                      " GROUP BY app_name ORDER BY count(*) DESC, app_name")
                           .arg(listed))) {
        while (select.next()) {
            names.append(select.value(0).toString());
        }
    }
    return names;
}

QStringList HistoryStore::profiles() const
{
    QStringList ids;
    QSqlQuery select(QSqlDatabase::database(m_connection));
    if (m_index
        && select.exec(QStringLiteral("SELECT profile FROM entries WHERE %1 AND entries.profile IS NOT NULL"
                                      " GROUP BY profile ORDER BY count(*) DESC, profile")
                           .arg(listed))) {
        while (select.next()) {
            ids.append(select.value(0).toString());
        }
    }
    return ids;
}

bool HistoryStore::setText(qint64 id, const QString &text)
{
    QSqlQuery update(QSqlDatabase::database(m_connection));
    update.prepare(QStringLiteral("UPDATE entries SET text = ? WHERE id = ? AND text IS NOT NULL AND ")
                   + clearedKinds);
    update.addBindValue(text);
    update.addBindValue(id);
    if (!m_index || !update.exec() || update.numRowsAffected() == 0) {
        return false;
    }
    emit changed();
    return true;
}

bool HistoryStore::remove(qint64 id)
{
    QSqlQuery remove(QSqlDatabase::database(m_connection));
    remove.prepare(QStringLiteral("DELETE FROM entries WHERE id = ?"));
    remove.addBindValue(id);
    if (!m_index || !remove.exec() || remove.numRowsAffected() == 0) {
        return false;
    }
    eraseDeletedText();
    forgetRecords();
    emit removed(id);
    emit changed();
    return true;
}

bool HistoryStore::markDeleted(qint64 id)
{
    QSqlQuery update(QSqlDatabase::database(m_connection));
    update.prepare(QStringLiteral("UPDATE entries SET deleted_at = ? WHERE id = ? AND deleted_at IS NULL"));
    update.addBindValue(QDateTime::currentMSecsSinceEpoch());
    update.addBindValue(id);
    if (!m_index || !update.exec() || update.numRowsAffected() == 0) {
        return false;
    }
    forgetRecords();
    emit changed();
    return true;
}

bool HistoryStore::restore(qint64 id)
{
    QSqlQuery update(QSqlDatabase::database(m_connection));
    update.prepare(QStringLiteral("UPDATE entries SET deleted_at = NULL WHERE id = ? AND deleted_at IS NOT NULL"));
    update.addBindValue(id);
    if (!m_index || !update.exec() || update.numRowsAffected() == 0) {
        return false;
    }
    forgetRecords();
    emit changed();
    return true;
}

void HistoryStore::purgeDeleted()
{
    if (!m_index) {
        return;
    }
    // An entry whose audio wouldn't go stays hidden, for the next purge.
    const QList<qint64> stayed = deleteAudioWhere(QStringLiteral("deleted_at IS NOT NULL"), {});
    QSqlQuery purge(QSqlDatabase::database(m_connection));
    if (!purge.exec(QStringLiteral("DELETE FROM entries WHERE deleted_at IS NOT NULL") + except(stayed))) {
        qWarning().noquote() << "history could not purge deleted entries:" << purge.lastError().text();
        return;
    }
    if (purge.numRowsAffected() > 0) {
        eraseDeletedText();
    }
}

int HistoryStore::countIn(const QDateTime &from, const QDateTime &to) const
{
    Where where;
    where.add(visible);
    where.add(QStringLiteral("(%1 OR %2)").arg(clearedKinds, waiting));
    where.addRange(from, to);
    QSqlQuery select(QSqlDatabase::database(m_connection));
    select.prepare(QStringLiteral("SELECT count(*) FROM entries WHERE %1").arg(where.sql()));
    for (const QVariant &value : std::as_const(where.values)) {
        select.addBindValue(value);
    }
    return m_index && select.exec() && select.next() ? select.value(0).toInt() : 0;
}

bool HistoryStore::clear(const QDateTime &from, const QDateTime &to, bool withStats)
{
    if (!m_index) {
        return false;
    }
    const bool clearedUnfinished = removeUnfinished(from, to);
    Where where;
    where.add(clearedKinds);
    where.addRange(from, to);
    const QList<qint64> stayed = deleteAudioWhere(where.sql(), where.values);
    startIndexOverForMany(where.sql() + except(stayed), where.values);
    QSqlQuery change(QSqlDatabase::database(m_connection));
    change.prepare(withStats ? QStringLiteral("DELETE FROM entries WHERE %1%2").arg(where.sql(), except(stayed))
                             : QStringLiteral("UPDATE entries SET text = NULL, raw_text = NULL, app_id = NULL,"
                                              " audio_path = NULL, kept = 'stats' WHERE %1%2")
                                   .arg(where.sql(), except(stayed)));
    for (const QVariant &value : std::as_const(where.values)) {
        change.addBindValue(value);
    }
    if (!change.exec()) {
        qWarning().noquote() << "history could not be cleared:" << change.lastError().text();
        return false;
    }
    // The words are gone when this returns; only indexing the rest again waits.
    const bool emptied = m_index->complete() || m_index->empty();
    if (!from.isValid() && !to.isValid()) {
        historysql::run(m_connection, QStringLiteral("VACUUM"));
    }
    eraseDeletedText();
    forgetRecords();
    emit changed();
    return emptied && stayed.isEmpty() && clearedUnfinished;
}

void HistoryStore::prune(const QDateTime &now, const HistorySettings &settings)
{
    if (!m_index) {
        return;
    }
    removeUnfinished({}, now.addDays(-unfinishedDays));
    int changedRows = 0;
    const auto run = [this, &changedRows](const QString &sql, const QVariantList &values) {
        QSqlQuery change(QSqlDatabase::database(m_connection));
        change.prepare(sql);
        for (const QVariant &value : values) {
            change.addBindValue(value);
        }
        if (change.exec()) {
            changedRows += change.numRowsAffected();
        } else {
            qWarning().noquote() << "history retention failed:" << change.lastError().text();
        }
    };
    const qint64 nowMs = now.toMSecsSinceEpoch();
    if (settings.textDays > 0) {
        const QString expired = clearedKinds
            + QStringLiteral(" AND finished_at < ? AND (text IS NOT NULL OR raw_text IS NOT NULL"
                             " OR app_id IS NOT NULL OR audio_path IS NOT NULL)");
        const QVariantList cutoff{nowMs - settings.textDays * msPerDay};
        const QList<qint64> stayed = deleteAudioWhere(expired, cutoff);
        startIndexOverForMany(expired + except(stayed), cutoff);
        run(QStringLiteral("UPDATE entries SET text = NULL, raw_text = NULL, app_id = NULL, audio_path = NULL,"
                           " kept = 'stats' WHERE ")
                + expired + except(stayed),
            cutoff);
    }
    const int audioDays = settings.audioDays < 0 ? settings.textDays
        : settings.textDays > 0                  ? qMin(settings.audioDays, settings.textDays)
                                                 : settings.audioDays;
    if (audioDays > 0) {
        const QString expired = clearedKinds + QStringLiteral(" AND audio_path IS NOT NULL AND finished_at < ?");
        const QVariantList cutoff{nowMs - audioDays * msPerDay};
        const QList<qint64> stayed = deleteAudioWhere(expired, cutoff);
        run(QStringLiteral("UPDATE entries SET audio_path = NULL,"
                           " kept = CASE kept WHEN 'audio' THEN 'text' ELSE kept END WHERE ")
                + expired + except(stayed),
            cutoff);
    }
    if (changedRows > 0) {
        eraseDeletedText();
        emit changed();
    }
    // Also what a step that failed left.
    if (!m_index->complete()) {
        m_indexing.start();
    }
}

void HistoryStore::startIndexOverForMany(const QString &condition, const QVariantList &values)
{
    QSqlQuery going(QSqlDatabase::database(m_connection));
    going.prepare(QStringLiteral("SELECT count(*), sum(size) FROM (SELECT ifnull(length(text), 0) + ifnull(length(raw_text), 0)"
                                 " AS size FROM entries WHERE %1 LIMIT %2)")
                      .arg(condition, QString::number(fewEntries + 1)));
    for (const QVariant &value : values) {
        going.addBindValue(value);
    }
    const bool many = going.exec() && going.next()
        && (going.value(0).toInt() > fewEntries || going.value(1).toLongLong() > fewCharacters);
    going.finish();
    if (many && m_index->startOver()) {
        m_indexing.start();
    }
}

void HistoryStore::indexStep()
{
    const bool worked = m_index->step();
    if (!worked || m_index->complete()) {
        m_indexing.stop();
    }
    // A search may find what the scan standing in for the index missed.
    if (m_index->complete()) {
        emit changed();
    }
}

const QList<DictationRecord> &HistoryStore::records() const
{
    if (m_records) {
        return *m_records;
    }
    m_records.emplace();
    QSqlQuery select(QSqlDatabase::database(m_connection));
    const QString sql = QStringLiteral(
        "SELECT finished_at, utc_offset_s, audio_ms, words, app_name, profile, profile_name, speech, refinement"
        " FROM entries WHERE %1 AND kind IN ('dictation', 'edit') AND outcome IN ('delivered', 'copied')"
        " ORDER BY id");
    if (!m_index || !select.exec(sql.arg(visible))) {
        return *m_records;
    }
    while (select.next()) {
        DictationRecord record;
        record.finishedAt = localTime(select.value(0), select.value(1).toInt());
        record.audioMs = select.value(2).toInt();
        record.words = select.value(3).toInt();
        record.appName = select.value(4).toString();
        record.profile = select.value(5).toString();
        record.profileName = select.value(6).toString();
        record.speechProviders = listFromJson(select.value(7));
        record.refinementProviders = listFromJson(select.value(8));
        m_records->append(record);
    }
    return *m_records;
}

QList<qint64> HistoryStore::deleteAudioWhere(const QString &condition, const QVariantList &values)
{
    QList<qint64> stayed;
    QSqlQuery select(QSqlDatabase::database(m_connection));
    select.prepare(QStringLiteral("SELECT id, audio_path FROM entries WHERE audio_path IS NOT NULL AND ") + condition);
    for (const QVariant &value : values) {
        select.addBindValue(value);
    }
    if (!select.exec()) {
        return stayed;
    }
    while (select.next()) {
        HistoryEntry entry;
        entry.audioPath = select.value(1).toString();
        if (!deleteFile(audioFile(entry))) {
            stayed.append(select.value(0).toLongLong());
        }
    }
    return stayed;
}

void HistoryStore::eraseDeletedText()
{
    m_index->eraseDeletedText();
    historysql::run(m_connection, historysql::checkpoint);
}

QStringList HistoryStore::deleteRecordingFiles(const HistoryEntry &entry) const
{
    QStringList stayed;
    for (const QString &file : {entry.transcriptPath, audioFile(entry)}) {
        if (!deleteFile(file)) {
            stayed.append(file);
        }
    }
    return stayed;
}

bool HistoryStore::deleteFile(const QString &file)
{
    if (file.isEmpty() || !QFile::exists(file) || QFile::remove(file)) {
        return true;
    }
    qWarning().noquote() << "history could not delete file=" + file;
    return false;
}

void HistoryStore::forgetRecords()
{
    m_records.reset();
}

} // namespace speecher
