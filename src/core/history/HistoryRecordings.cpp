#include "core/history/HistoryAudioFile.h"
#include "core/history/HistoryStore.h"

// HistoryStore's Recordings: their lines, their files, and how the two stay in
// step.

#include <QDebug>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>

namespace speecher {

using historysql::nonEmpty;

namespace {

// A Recording's text, its lines' words a line each without times or
// speakers, so a search finds what was said, and how many words.
std::pair<QString, qsizetype> textOf(const QList<HistoryLine> &lines)
{
    QStringList said;
    qsizetype words = 0;
    for (const HistoryLine &line : lines) {
        said.append(line.text);
        words += line.text.split(QLatin1Char(' '), Qt::SkipEmptyParts).size();
    }
    return {said.join(QLatin1Char('\n')), words};
}

// A Recording's transcript file as lines ("[00:00:04] me: …"); none where it
// won't open or holds anything else.
std::optional<QList<HistoryLine>> transcriptLines(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return std::nullopt;
    }
    QList<HistoryLine> read;
    while (!file.atEnd()) {
        const QString text = QString::fromUtf8(file.readLine()).trimmed();
        if (text.isEmpty()) {
            continue;
        }
        const std::optional<HistoryLine> line = parseTranscriptLine(text);
        if (!line) {
            return std::nullopt;
        }
        read.append(*line);
    }
    return read;
}

// The lines read from a file, with what only stored knows of those it still has:
// when each was spoken, and its time to the millisecond.
QList<HistoryLine> withTimes(QList<HistoryLine> read, const QList<HistoryLine> &stored)
{
    qsizetype next = 0;
    for (HistoryLine &line : read) {
        for (qsizetype at = next; at < stored.size(); ++at) {
            if (transcriptLineText(stored.at(at)) == transcriptLineText(line)) {
                line = stored.at(at);
                next = at + 1;
                break;
            }
        }
    }
    return read;
}

// When a file last changed, as transcript_mtime keeps it; null without one.
QVariant changedAt(const QString &path)
{
    const QFileInfo file(path);
    return file.exists() ? QVariant(file.lastModified().toMSecsSinceEpoch()) : QVariant(QMetaType(QMetaType::LongLong));
}

} // namespace

bool HistoryStore::appendLine(qint64 entryId, const HistoryLine &line)
{
    QSqlQuery insert(QSqlDatabase::database(m_connection));
    insert.prepare(QStringLiteral("INSERT INTO lines (entry_id, at_ms, speaker, text, start_ms, end_ms, as_spoken)"
                                  " VALUES (?, ?, ?, ?, ?, ?, ?)"));
    for (const QVariant &value : QVariantList{entryId, line.atMs, line.speaker, line.text, line.startMs, line.endMs,
                                              nonEmpty(line.asSpoken)}) {
        insert.addBindValue(value);
    }
    if (!m_index || !insert.exec()) {
        qWarning().noquote() << "history could not keep a recording's line:" << insert.lastError().text();
        return false;
    }
    return true;
}

QList<HistoryLine> HistoryStore::lines(qint64 entryId) const
{
    QList<HistoryLine> found;
    QSqlQuery select(QSqlDatabase::database(m_connection));
    select.prepare(QStringLiteral("SELECT at_ms, speaker, text, ifnull(start_ms, -1), ifnull(end_ms, -1), as_spoken FROM lines WHERE entry_id = ? ORDER BY id"));
    select.addBindValue(entryId);
    if (!m_index || !select.exec()) {
        return found;
    }
    while (select.next()) {
        found.append({select.value(0).toLongLong(), select.value(1).toString(), select.value(2).toString(),
                      select.value(3).toLongLong(), select.value(4).toLongLong(), select.value(5).toString()});
    }
    return found;
}

// Its file's last change is kept too, so a later edit to it can be taken in
// (syncRecordingFile).
bool HistoryStore::finishRecording(qint64 id, const QDateTime &finishedAt, qint64 audioMs, const RecordingEnd &end,
                                   const QString &audioPath)
{
    const auto [said, words] = textOf(lines(id));
    const std::optional<HistoryEntry> found = entry(id);
    QSqlQuery update(QSqlDatabase::database(m_connection));
    update.prepare(QStringLiteral("UPDATE entries SET finished_at = ?, audio_ms = ?, words = ?, outcome = ?, text = ?,"
                                  " audio_path = ?, kept = ?, ending = ?, transcript_mtime = ?"
                                  " WHERE id = ? AND kind = 'recording'"));
    const HistoryOutcome outcome = end.missedSpeech() ? HistoryOutcome::Missed : HistoryOutcome::Complete;
    for (const QVariant &value :
         QVariantList{finishedAt.toMSecsSinceEpoch(), audioMs, words, historyOutcomeName(outcome), said,
                      nonEmpty(audioPath), historyKeepName(audioPath.isEmpty() ? HistoryKeep::Text : HistoryKeep::Audio),
                      QString::fromUtf8(QJsonDocument(recordingEndJson(end)).toJson(QJsonDocument::Compact)),
                      changedAt(found ? found->transcriptPath : QString()), id}) {
        update.addBindValue(value);
    }
    if (!m_index || !update.exec() || update.numRowsAffected() == 0) {
        qWarning().noquote() << "history could not finish a recording:" << update.lastError().text();
        return false;
    }
    emit changed();
    return true;
}

bool HistoryStore::syncRecordingFile(qint64 id)
{
    QString path;
    QVariant stored;
    {
        QSqlQuery select(QSqlDatabase::database(m_connection));
        select.prepare(QStringLiteral("SELECT transcript_path, transcript_mtime FROM entries"
                                      " WHERE id = ? AND kind = 'recording' AND finished_at IS NOT NULL"));
        select.addBindValue(id);
        if (!m_index || !select.exec() || !select.next()) {
            return true;
        }
        path = select.value(0).toString();
        stored = select.value(1);
    }
    const QVariant now = changedAt(path);
    if (now.isNull() || stored == now) {
        return true;
    }
    // Finished before the store kept it: in step as far as anyone knows.
    if (stored.isNull()) {
        return keepFileTime(id, now);
    }
    const std::optional<QList<HistoryLine>> read = transcriptLines(path);
    if (!read) {
        return false;
    }
    QSqlDatabase db = QSqlDatabase::database(m_connection);
    db.transaction();
    if (!replaceLines(id, withTimes(*read, lines(id))) || !keepFileTime(id, now) || !db.commit()) {
        db.rollback();
        return false;
    }
    // The words are the person's now, for good.
    setSecondPass(id, {});
    emit changed();
    return true;
}

void HistoryStore::syncRecordingFiles()
{
    QList<qint64> changed;
    {
        QSqlQuery select(QSqlDatabase::database(m_connection));
        if (!m_index
            || !select.exec(QStringLiteral("SELECT id, transcript_path, transcript_mtime FROM entries"
                                           " WHERE kind = 'recording' AND finished_at IS NOT NULL"))) {
            return;
        }
        while (select.next()) {
            const QVariant now = changedAt(select.value(1).toString());
            if (!now.isNull() && select.value(2) != now) {
                changed.append(select.value(0).toLongLong());
            }
        }
    }
    for (const qint64 id : changed) {
        syncRecordingFile(id);
    }
}

void HistoryStore::finishUnfinishedRecordings()
{
    struct Unfinished {
        qint64 id;
        QString transcriptPath;
        QDateTime finishedAt;
    };
    QList<Unfinished> unfinished;
    {
        QSqlQuery select(QSqlDatabase::database(m_connection));
        if (!m_index
            || !select.exec(QStringLiteral("SELECT id, started_at, transcript_path FROM entries"
                                           " WHERE kind = 'recording' AND finished_at IS NULL ORDER BY id"))) {
            return;
        }
        while (select.next()) {
            const QFileInfo file(select.value(2).toString());
            unfinished.append({select.value(0).toLongLong(), file.filePath(),
                               file.exists() ? file.lastModified()
                                             : QDateTime::fromMSecsSinceEpoch(select.value(1).toLongLong())});
        }
    }
    for (const auto &[id, transcriptPath, finishedAt] : std::as_const(unfinished)) {
        // Lines can reach the file and not History before a crash. Taken in
        // now, since finishing keeps the file's last change as in step; a
        // file that's gone or can't be read leaves the lines History has.
        const std::optional<QList<HistoryLine>> read = transcriptLines(transcriptPath);
        const QList<HistoryLine> recovered = read ? withTimes(*read, lines(id)) : lines(id);
        const std::optional<HistoryEntry> found = entry(id);
        if (!found) {
            continue;
        }
        const QFileInfo transcript(transcriptPath);
        const QString audio = readableAudioFile(transcript.absolutePath(), transcript.completeBaseName());
        const bool asks = found->secondPass.state != HistorySecondPass::State::None;
        // Time Speecher was closed isn't in the audio.
        const qint64 audioMs = !audio.isEmpty()   ? readableAudio(audio).durationMs()
            : found->startedAt.isValid() ? found->startedAt.msecsTo(finishedAt)
                                         : 0;
        RecordingEnd end;
        end.reason = RecordingEnd::Reason::Interrupted;
        QSqlDatabase db = QSqlDatabase::database(m_connection);
        if (!db.transaction()) {
            continue;
        }
        bool written = replaceLines(id, recovered);
        QSqlQuery finish(db);
        finish.prepare(QStringLiteral("UPDATE entries SET finished_at = ?, audio_ms = ?, outcome = ?,"
                                      " audio_path = ?, kept = ?, ending = ?, transcript_mtime = ?"
                                      " WHERE id = ? AND kind = 'recording' AND finished_at IS NULL"));
        for (const QVariant &value : QVariantList{finishedAt.toMSecsSinceEpoch(), qMax<qint64>(0, audioMs),
                                                   historyOutcomeName(HistoryOutcome::Complete),
                                                   nonEmpty(asks ? audio : QString()),
                                                   historyKeepName(asks && !audio.isEmpty() ? HistoryKeep::Audio
                                                                                            : HistoryKeep::Text),
                                                   QString::fromUtf8(QJsonDocument(recordingEndJson(end)).toJson(
                                                       QJsonDocument::Compact)),
                                                   // With no file read, a time no file has, so a
                                                   // sync takes it in once it can be read again.
                                                   read ? changedAt(transcriptPath) : QVariant(qint64(0)), id}) {
            finish.addBindValue(value);
        }
        written = written && finish.exec() && finish.numRowsAffected() == 1;
        if (!written || !db.commit()) {
            db.rollback();
            continue;
        }
        // Only the newest may go on; the others are over.
        if (asks) {
            HistorySecondPass pass = found->secondPass;
            pass.state = id == unfinished.last().id ? HistorySecondPass::State::Interrupted
                                                    : HistorySecondPass::State::Waiting;
            setSecondPass(id, pass);
        }
        emit changed();
    }
}

bool HistoryStore::reopenRecording(qint64 id)
{
    QSqlQuery update(QSqlDatabase::database(m_connection));
    update.prepare(QStringLiteral("UPDATE entries SET finished_at = NULL, transcript_mtime = NULL, ending = NULL"
                                  " WHERE id = ? AND kind = 'recording'"));
    update.addBindValue(id);
    if (!m_index || !update.exec() || update.numRowsAffected() == 0) {
        return false;
    }
    emit changed();
    return true;
}

bool HistoryStore::replaceLines(qint64 id, const QList<HistoryLine> &lines)
{
    QSqlQuery change(QSqlDatabase::database(m_connection));
    change.prepare(QStringLiteral("DELETE FROM lines WHERE entry_id = ?"));
    change.addBindValue(id);
    if (!change.exec()) {
        return false;
    }
    for (const HistoryLine &line : lines) {
        if (!appendLine(id, line)) {
            return false;
        }
    }
    const auto [said, words] = textOf(lines);
    change.prepare(QStringLiteral("UPDATE entries SET text = ?, words = ? WHERE id = ?"));
    for (const QVariant &value : QVariantList{said, words, id}) {
        change.addBindValue(value);
    }
    return change.exec();
}

bool HistoryStore::setTitle(qint64 id, const QString &title)
{
    QSqlQuery update(QSqlDatabase::database(m_connection));
    update.prepare(QStringLiteral("UPDATE entries SET title = ? WHERE id = ? AND kind = ?"));
    update.addBindValue(nonEmpty(title));
    update.addBindValue(id);
    update.addBindValue(historyKindName(HistoryKind::Recording));
    if (!m_index || !update.exec() || update.numRowsAffected() == 0) {
        return false;
    }
    emit changed();
    return true;
}

bool HistoryStore::renameSpeaker(qint64 id, const QString &from, const QString &to,
                                 const std::optional<HistoryLine> &only)
{
    const std::optional<HistoryEntry> found = entry(id);
    if (!found) {
        return false;
    }
    if (QFile file(found->transcriptPath); found->stats.finishedAt.isValid() && syncRecordingFile(id) && file.exists()) {
        if (!file.open(QIODevice::ReadOnly)) {
            return false;
        }
        const QByteArray lines = withSpeakerRenamed(file.readAll(), from, to, only);
        // Windows won't replace a file still open.
        file.close();
        QSaveFile renamed(file.fileName());
        if (!renamed.open(QIODevice::WriteOnly) || renamed.write(lines) < 0 || !renamed.commit()) {
            return false;
        }
    }
    QSqlQuery update(QSqlDatabase::database(m_connection));
    QVariantList values{to, id, from};
    QString which;
    if (only) {
        which = QStringLiteral(" AND id = (SELECT id FROM lines WHERE entry_id = ? AND speaker = ? AND at_ms = ? AND text = ? LIMIT 1)");
        values << id << from << only->atMs << only->text;
    }
    update.prepare(QStringLiteral("UPDATE lines SET speaker = ? WHERE entry_id = ? AND speaker = ?") + which);
    for (const QVariant &value : std::as_const(values)) {
        update.addBindValue(value);
    }
    if (!m_index || !update.exec()) {
        return false;
    }
    // The file, just changed, is in step with them; a running one's is kept
    // once it finishes.
    if (found->stats.finishedAt.isValid()) {
        keepFileTime(id, changedAt(found->transcriptPath));
    }
    emit changed();
    return true;
}

bool HistoryStore::keepFileTime(qint64 id, const QVariant &time)
{
    QSqlQuery update(QSqlDatabase::database(m_connection));
    update.prepare(QStringLiteral("UPDATE entries SET transcript_mtime = ? WHERE id = ?"));
    update.addBindValue(time);
    update.addBindValue(id);
    return update.exec();
}

bool HistoryStore::setSecondPass(qint64 id, const HistorySecondPass &pass)
{
    const std::optional<HistoryEntry> found = entry(id);
    if (!found || found->secondPass == pass) {
        return false;
    }
    const bool wordsAreDone = pass.state == HistorySecondPass::State::None || pass.cleaning;
    const bool audioGoes = wordsAreDone && found->secondPass.deletesAudio
        && deleteFile(audioFile(*found));
    QSqlQuery update(QSqlDatabase::database(m_connection));
    update.prepare(QStringLiteral("UPDATE entries SET second_pass = ?, audio_path = ?, kept = ? WHERE id = ?"));
    const QJsonObject json = secondPassJson(pass);
    for (const QVariant &value :
         QVariantList{nonEmpty(json.isEmpty() ? QString()
                                              : QString::fromUtf8(QJsonDocument(json).toJson(QJsonDocument::Compact))),
                      nonEmpty(audioGoes ? QString() : found->audioPath),
                      historyKeepName(audioGoes ? HistoryKeep::Text : found->kept), id}) {
        update.addBindValue(value);
    }
    if (!m_index || !update.exec()) {
        return false;
    }
    emit changed();
    return true;
}

QList<qint64> HistoryStore::waitingSecondPasses() const
{
    QList<qint64> waiting;
    QSqlQuery select(QSqlDatabase::database(m_connection));
    if (m_index
        && select.exec(QStringLiteral("SELECT id, second_pass FROM entries"
                                      " WHERE second_pass IS NOT NULL AND finished_at IS NOT NULL AND ")
                       + historysql::visible + QStringLiteral(" ORDER BY id"))) {
        while (select.next()) {
            if (secondPassFromJson(QJsonDocument::fromJson(select.value(1).toString().toUtf8()).object()).state
                == HistorySecondPass::State::Waiting) {
                waiting.append(select.value(0).toLongLong());
            }
        }
    }
    return waiting;
}

HistoryStore::Replaced HistoryStore::replaceRecording(qint64 id, const QList<HistoryLine> &lines)
{
    const std::optional<HistoryEntry> found = entry(id);
    QSqlQuery stored(QSqlDatabase::database(m_connection));
    stored.prepare(QStringLiteral("SELECT transcript_mtime FROM entries WHERE id = ? AND finished_at IS NOT NULL"));
    stored.addBindValue(id);
    if (!found || !stored.exec() || !stored.next()) {
        return Replaced::Failed;
    }
    const QString path = found->transcriptPath;
    if (QFile::exists(path)) {
        QSaveFile file(path);
        if (stored.value(0) != changedAt(path)) {
            return Replaced::Edited;
        }
        if (!file.open(QIODevice::WriteOnly)) {
            return Replaced::Failed;
        }
        for (const HistoryLine &line : lines) {
            file.write(transcriptLineText(line).toUtf8() + '\n');
        }
        if (!file.commit()) {
            return Replaced::Failed;
        }
    }
    QSqlDatabase db = QSqlDatabase::database(m_connection);
    db.transaction();
    if (!replaceLines(id, lines) || !keepFileTime(id, changedAt(path)) || !db.commit()) {
        db.rollback();
        return Replaced::Failed;
    }
    emit changed();
    return Replaced::Done;
}

} // namespace speecher
