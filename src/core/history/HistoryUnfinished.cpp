#include "core/history/HistoryAudioFile.h"
#include "core/history/HistoryStore.h"

// HistoryStore's dictations without words yet: only their audio was kept,
// until they are transcribed or their days are over.

#include <QDebug>
#include <QFileInfo>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>

#include <utility>

namespace speecher {

using historysql::nonEmpty;

bool HistoryStore::finishUnfinished(qint64 id, const QDateTime &finishedAt, qint64 audioMs, const QString &problem)
{
    QSqlQuery update(QSqlDatabase::database(m_connection));
    update.prepare(QStringLiteral("UPDATE entries SET finished_at = ?, audio_ms = ?, problem = ? WHERE id = ? AND ")
                   + historysql::unfinished);
    for (const QVariant &value : QVariantList{finishedAt.toMSecsSinceEpoch(), audioMs, nonEmpty(problem), id}) {
        update.addBindValue(value);
    }
    if (!m_index || !update.exec() || update.numRowsAffected() == 0) {
        qWarning().noquote() << "history could not keep an unfinished dictation:" << update.lastError().text();
        return false;
    }
    emit changed();
    return true;
}

bool HistoryStore::setProblem(qint64 id, const QString &problem)
{
    QSqlQuery update(QSqlDatabase::database(m_connection));
    update.prepare(QStringLiteral("UPDATE entries SET problem = ? WHERE id = ? AND ") + historysql::unfinished);
    update.addBindValue(nonEmpty(problem));
    update.addBindValue(id);
    if (!m_index || !update.exec() || update.numRowsAffected() == 0) {
        return false;
    }
    emit changed();
    return true;
}

bool HistoryStore::transcribed(qint64 id, const HistoryEntry &words)
{
    const std::optional<HistoryEntry> found = entry(id);
    if (!found) {
        return false;
    }
    QSqlQuery update(QSqlDatabase::database(m_connection));
    update.prepare(QStringLiteral("UPDATE entries SET text = ?, raw_text = ?, words = ?, outcome = ?, problem = NULL"
                                  " WHERE id = ? AND ")
                   + historysql::unfinished);
    for (const QVariant &value :
         QVariantList{words.text.value_or(QString()), nonEmpty(words.rawText.value_or(QString())), words.stats.words,
                      historyOutcomeName(HistoryOutcome::Done), id}) {
        update.addBindValue(value);
    }
    if (!m_index || !update.exec() || update.numRowsAffected() == 0) {
        return false;
    }
    // Only now that the words are in.
    if (words.kept < HistoryKeep::Audio && deleteFile(audioFile(*found))) {
        update.prepare(QStringLiteral("UPDATE entries SET audio_path = NULL, kept = ? WHERE id = ?"));
        update.addBindValue(historyKeepName(HistoryKeep::Text));
        update.addBindValue(id);
        update.exec();
    }
    emit changed();
    return true;
}

void HistoryStore::recoverUnfinished()
{
    QList<qint64> running;
    QSqlQuery select(QSqlDatabase::database(m_connection));
    if (!m_index
        || !select.exec(QStringLiteral("SELECT id FROM entries WHERE finished_at IS NULL AND ")
                        + historysql::unfinished)) {
        return;
    }
    while (select.next()) {
        running.append(select.value(0).toLongLong());
    }
    for (const qint64 id : std::as_const(running)) {
        const std::optional<HistoryEntry> found = entry(id);
        const QString file = found ? audioFile(*found) : QString();
        const qint64 audioMs = readableAudio(file).durationMs();
        if (audioMs > 0) {
            finishUnfinished(id, QFileInfo(file).lastModified(), audioMs, {});
        } else if (deleteFile(file)) {
            remove(id);
        }
    }
}

bool HistoryStore::removeUnfinished(const QDateTime &from, const QDateTime &to)
{
    historysql::Where where;
    where.add(historysql::waiting);
    where.addRange(from, to);
    const QList<qint64> stayed = deleteAudioWhere(where.sql(), where.values);
    QSqlQuery select(QSqlDatabase::database(m_connection));
    select.prepare(QStringLiteral("SELECT id FROM entries WHERE ") + where.sql());
    for (const QVariant &value : std::as_const(where.values)) {
        select.addBindValue(value);
    }
    QList<qint64> gone;
    if (select.exec()) {
        while (select.next()) {
            gone.append(select.value(0).toLongLong());
        }
    }
    for (const qint64 id : std::as_const(gone)) {
        if (!stayed.contains(id)) {
            remove(id);
        }
    }
    return stayed.isEmpty();
}

} // namespace speecher
