#include "frontend/quick/host/QuickHistory.h"

#include "app/ApplicationController.h"
#include "app/MeetingVoices.h"
#include "app/SecondPasses.h"
#include "core/InsightsSummary.h"
#include "core/SettingsStore.h"
#include "core/history/HistoryStore.h"
#include "core/history/NamesSaid.h"
#include "frontend/quick/host/QmlValues.h"
#include "recording/RecordingSession.h"

#include <QAudioOutput>
#include <QClipboard>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMediaPlayer>
#include <QSaveFile>
#include <QUrl>

namespace speecher {
namespace {

// The file Play plays for the entry, while it is on disk, or empty: a File
// entry's source, else the audio History kept.
QString playableAudio(const HistoryStore &history, const HistoryEntry &entry)
{
    const QString audio = entry.kind == HistoryKind::File ? entry.sourcePath : history.audioFile(entry);
    return !audio.isEmpty() && QFile::exists(audio) ? audio : QString();
}

// The entry's text, or with raw what was heard; empty for no entry.
QString textOf(const std::optional<HistoryEntry> &entry, bool raw)
{
    return entry ? (raw ? entry->rawText : entry->text).value_or(QString()) : QString();
}

// The entry's text as rich text: escaped, so dictated markup shows as
// typed, with each match between \x02 and \x03 set in <b>.
QString matchesHtml(const QString &highlighted)
{
    QString html;
    QString run;
    const auto flush = [&] {
        html += run.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>"));
        run.clear();
    };
    for (const QChar c : highlighted) {
        if (c == QChar(0x02) || c == QChar(0x03)) {
            flush();
            html += c == QChar(0x02) ? QStringLiteral("<b>") : QStringLiteral("</b>");
        } else {
            run += c;
        }
    }
    flush();
    return html;
}

// [from, to) of a range by name, as of now; invalid is open.
std::pair<QDateTime, QDateTime> rangeOf(const QString &name, const QDate &today)
{
    const QDateTime startOfToday = today.startOfDay();
    if (name == u"hour") {
        return {QDateTime::currentDateTime().addSecs(-3600), {}};
    }
    if (name == u"today") {
        return {startOfToday, {}};
    }
    if (name == u"yesterday") {
        return {startOfToday.addDays(-1), startOfToday};
    }
    if (name == u"7d") {
        return {startOfToday.addDays(-6), {}};
    }
    if (name == u"30d") {
        return {startOfToday.addDays(-29), {}};
    }
    if (name == u"year") {
        return {QDate(today.year(), 1, 1).startOfDay(), {}};
    }
    return {};
}

// A Recording's lines as its plain text file has them, a line each:
// "[00:00:04] me: Can you see my screen?".
QByteArray linesText(const QList<HistoryLine> &lines)
{
    QByteArray text;
    for (const HistoryLine &line : lines) {
        text += (transcriptLineText(line) + QLatin1Char('\n')).toUtf8();
    }
    return text;
}

} // namespace

QVariant HistoryResults::data(const QModelIndex &index, int role) const
{
    if (!checkIndex(index, CheckIndexOption::IndexIsValid)) {
        return {};
    }
    const QVariant &row = m_rows.at(index.row());
    switch (role) {
    case EntryRole:
        return row;
    case DayRole:
        return row.toMap().value(QStringLiteral("day"));
    default:
        return {};
    }
}

QHash<int, QByteArray> HistoryResults::roleNames() const
{
    return {{EntryRole, "entry"}, {DayRole, "day"}};
}

int HistoryResults::indexOf(qint64 id) const
{
    for (int i = 0; i < count(); ++i) {
        if (m_rows.at(i).toMap().value(QStringLiteral("id")).toLongLong() == id) {
            return i;
        }
    }
    return -1;
}

void HistoryResults::reset(QVariantList rows)
{
    const int before = count();
    beginResetModel();
    m_rows = std::move(rows);
    endResetModel();
    if (count() != before) {
        emit countChanged();
    }
}

void HistoryResults::append(const QVariantList &rows)
{
    if (rows.isEmpty()) {
        return;
    }
    beginInsertRows({}, count(), count() + int(rows.size()) - 1);
    m_rows.append(rows);
    endInsertRows();
    emit countChanged();
}

void HistoryResults::update(QVariantList rows)
{
    // Both newest first, by id, as History finds them: one walk down both
    // removes the rows gone, inserts the new ones and updates the rest.
    const auto idOf = [](const QVariant &row) { return row.toMap().value(QStringLiteral("id")).toLongLong(); };
    const int before = count();
    int i = 0;
    for (const QVariant &row : std::as_const(rows)) {
        const qint64 id = idOf(row);
        int gone = i;
        while (gone < count() && idOf(m_rows.at(gone)) > id) {
            ++gone;
        }
        if (gone > i) {
            beginRemoveRows({}, i, gone - 1);
            m_rows.remove(i, gone - i);
            endRemoveRows();
        }
        if (i < count() && idOf(m_rows.at(i)) == id) {
            if (m_rows.at(i) != row) {
                m_rows[i] = row;
                emit dataChanged(index(i), index(i));
            }
        } else {
            beginInsertRows({}, i, i);
            m_rows.insert(i, row);
            endInsertRows();
        }
        ++i;
    }
    if (i < count()) {
        beginRemoveRows({}, i, count() - 1);
        m_rows.remove(i, count() - i);
        endRemoveRows();
    }
    if (count() != before) {
        emit countChanged();
    }
}

QuickHistory::QuickHistory(ApplicationController *controller, QObject *parent)
    : QObject(parent)
    , m_controller(controller)
    , m_refineAgain(*controller->settings(), *controller->providerRegistry())
    , m_transcribeSaved(*controller->history(), *controller->settings(), *controller->providerRegistry())
{
    connect(&m_refineAgain, &RefineAgain::refined, this, &QuickHistory::refined);
    connect(&m_refineAgain, &RefineAgain::failed, this, &QuickHistory::refineFailed);
    m_searchDelay.setSingleShot(true);
    m_searchDelay.setInterval(searchDelayMs);
    connect(&m_searchDelay, &QTimer::timeout, this, [this] {
        emit searchingChanged();
        m_controller->history()->syncRecordingFiles();
        m_results.reset(search(pageSize));
    });
    m_purge.setSingleShot(true);
    m_purge.setInterval(undoMs);
    connect(&m_purge, &QTimer::timeout, this, [this] { m_controller->history()->purgeDeleted(); });
    // A new entry, a delete or a clear, or a renamed profile the filter and
    // the rows name: the same query, as many entries as were showing.
    const auto refresh = [this] {
        m_results.update(search(std::max(pageSize, m_results.count())));
        readKept();
        emit changed();
    };
    // Once the event loop comes round: a dictation saves its entry before it
    // listens, and at its end removes that entry and adds another.
    m_refresh.setSingleShot(true);
    connect(&m_refresh, &QTimer::timeout, this, refresh);
    connect(controller->history(), &HistoryStore::changed, &m_refresh, qOverload<>(&QTimer::start));
    connect(&m_transcribeSaved, &TranscribeSaved::changed, this, refresh);
    connect(controller->settings(), &SettingsStore::snapshotApplied, this, [this, refresh](const AppSettings &previous) {
        if (m_controller->settings()->dictationSnapshot().refinement.writingProfiles != previous.refinement.writingProfiles) {
            refresh();
        }
    });
    connect(controller->secondPasses(), &SecondPasses::progressChanged, this, &QuickHistory::secondPassChanged);
    m_results.reset(search(pageSize));
    readKept();
}

QuickHistory::~QuickHistory()
{
    m_controller->history()->purgeDeleted();
}

void QuickHistory::setQuery(const QVariantMap &query)
{
    if (query == m_query) {
        return;
    }
    const HistoryQuery listed = currentQuery();
    m_query = query;
    emit queryChanged();
    // A query that picks the entries listed, as the page's first does with
    // every filter at "any", keeps the rows: listing them afresh would put
    // the list back at its first row while the page shows.
    if (!searching() && currentQuery() == listed) {
        return;
    }
    // Each keystroke restarts the wait, so only the last query runs.
    const bool wasSearching = searching();
    m_searchDelay.start();
    if (!wasSearching) {
        emit searchingChanged();
    }
}

HistoryQuery QuickHistory::currentQuery() const
{
    HistoryQuery query;
    query.text = m_query.value(QStringLiteral("text")).toString();
    const QString kind = m_query.value(QStringLiteral("kind")).toString();
    if (kind == u"dictation") {
        query.kinds = {HistoryKind::Dictation, HistoryKind::Edit};
    } else if (const std::optional<HistoryKind> named = historyKindFromName(kind)) {
        query.kinds = {*named};
    }
    query.app = m_query.value(QStringLiteral("app")).toString();
    query.profile = m_query.value(QStringLiteral("profile")).toString();
    std::tie(query.from, query.to) =
        rangeOf(m_query.value(QStringLiteral("when")).toString(), m_controller->insightsToday());
    return query;
}

QVariantList QuickHistory::search(int limit)
{
    HistoryQuery query = currentQuery();
    query.limit = limit;
    QVariantList results = resultPage(query);
    m_matches = m_controller->history()->count(query);
    emit matchesChanged();
    return results;
}

void QuickHistory::fetchMore()
{
    if (!hasMore() || searching()) {
        return;
    }
    HistoryQuery query = currentQuery();
    query.limit = pageSize;
    query.beforeId = results().last().toMap().value(QStringLiteral("id")).toLongLong();
    m_results.append(resultPage(query));
}

QVariantList QuickHistory::recent(const QString &kind, int limit, const QString &text) const
{
    HistoryQuery query;
    query.text = text;
    query.limit = limit;
    if (const std::optional<HistoryKind> named = historyKindFromName(kind)) {
        query.kinds = {*named};
    }
    return resultPage(query);
}

QVariantList QuickHistory::resultPage(const HistoryQuery &query) const
{
    const QList<HistoryHit> hits = m_controller->history()->search(query);
    if (hits.isEmpty()) {
        return {};
    }
    // A snapshot decodes settings including Vocabulary. Read it once per
    // page so each row can resolve its profile name with the same snapshot.
    const QList<WritingProfileSettings> profiles = m_controller->settings()->dictationSnapshot().refinement.writingProfiles;
    const QStringList terms = historySearchTerms(query.text);
    QVariantList results;
    results.reserve(hits.size());
    for (const HistoryHit &hit : hits) {
        results.append(resultOf(hit, profiles, terms));
    }
    return results;
}

QVariantMap QuickHistory::resultOf(const HistoryHit &hit, const QList<WritingProfileSettings> &profiles,
                                   const QStringList &terms) const
{
    const HistoryEntry &entry = hit.entry;
    const bool recording = entry.kind == HistoryKind::Recording;
    QVariantList lines;
    if (recording && !terms.isEmpty()) {
        for (const HistoryLine &line : m_controller->history()->lines(entry.id)) {
            if (lines.size() < 3 && highlightHistoryMatches(line.text, terms) != line.text) {
                lines.append(lineRecord(line));
            }
        }
    }
    const QDateTime when = entry.stats.finishedAt.isValid() ? entry.stats.finishedAt : entry.startedAt;
    const bool savesFile = recording || (entry.kind == HistoryKind::File && !entry.transcriptPath.isEmpty());
    return {
        {QStringLiteral("id"), entry.id},
        {QStringLiteral("kind"), historyKindName(entry.kind)},
        {QStringLiteral("day"), when.date().toString(Qt::ISODate)},
        {QStringLiteral("startedAt"), entry.startedAt},
        {QStringLiteral("finishedAt"), entry.stats.finishedAt},
        {QStringLiteral("text"), entry.text.value_or(QString())},
        {QStringLiteral("html"), matchesHtml(hit.highlighted)},
        {QStringLiteral("app"), entry.stats.appName},
        {QStringLiteral("appId"), entry.stats.applicationId},
        {QStringLiteral("profile"), entry.stats.profile},
        {QStringLiteral("profileName"), entry.stats.profile.isEmpty() ? QString()
                                                                       : dictationProfileName(entry.stats, profiles)},
        {QStringLiteral("durationMs"), entry.stats.audioMs},
        {QStringLiteral("words"), entry.stats.words},
        {QStringLiteral("outcome"), historyOutcomeName(entry.outcome)},
        {QStringLiteral("problem"), entry.problem},
        {QStringLiteral("transcribing"), m_transcribeSaved.has(entry.id)},
        {QStringLiteral("hasAudio"), !playableAudio(*m_controller->history(), entry).isEmpty()},
        {QStringLiteral("hasRaw"), entry.rawText && !entry.rawText->isEmpty() && entry.rawText != entry.text},
        {QStringLiteral("title"), entry.title},
        {QStringLiteral("transcriptPath"), entry.transcriptPath},
        {QStringLiteral("fileMissing"), savesFile && !QFile::exists(entry.transcriptPath)},
        {QStringLiteral("sourceMissing"), entry.kind == HistoryKind::File && !QFile::exists(entry.sourcePath)},
        {QStringLiteral("live"), recording && !entry.stats.finishedAt.isValid()},
        {QStringLiteral("ending"), recording ? recordingEndJson(entry.end).toVariantMap() : QVariantMap()},
        {QStringLiteral("secondPass"), secondPassJson(entry.secondPass).toVariantMap()},
        {QStringLiteral("lines"), lines},
    };
}

void QuickHistory::readKept()
{
    const HistoryStore &history = *m_controller->history();
    m_kept = history.count({});
    HistoryQuery dictationsAndFiles;
    dictationsAndFiles.kinds = {HistoryKind::Dictation, HistoryKind::Edit, HistoryKind::File};
    m_keptText = history.count(dictationsAndFiles);
    m_apps = history.appNames();
    const QList<WritingProfileSettings> settings = m_controller->settings()->dictationSnapshot().refinement.writingProfiles;
    m_profiles.clear();
    for (const QString &id : history.profiles()) {
        DictationRecord record;
        record.profile = id;
        m_profiles.append(QVariantMap{{QStringLiteral("id"), id},
                                      {QStringLiteral("name"), dictationProfileName(record, settings)}});
    }
}

QStringList QuickHistory::searchTerms(const QString &text) const
{
    return historySearchTerms(text);
}

QVariantMap QuickHistory::playing() const
{
    if (m_playingId == 0) {
        return {};
    }
    return {{QStringLiteral("id"), m_playingId},
            {QStringLiteral("positionMs"), m_player->position()},
            {QStringLiteral("durationMs"), m_player->duration()}};
}

std::optional<HistoryEntry> QuickHistory::syncedEntry(qint64 id) const
{
    m_controller->history()->syncRecordingFile(id);
    return m_controller->history()->entry(id);
}

QVariantMap QuickHistory::entry(qint64 id) const
{
    const bool inStep = m_controller->history()->syncRecordingFile(id);
    const std::optional<HistoryEntry> entry = m_controller->history()->entry(id);
    if (!entry) {
        return {};
    }
    const AppSettings settings = m_controller->settings()->dictationSnapshot();
    QVariantMap map = resultOf({*entry, entry->text.value_or(QString())}, settings.refinement.writingProfiles);
    map.insert(QStringLiteral("raw"), entry->rawText.value_or(QString()));
    map.insert(QStringLiteral("speech"), entry->stats.speechProviders);
    map.insert(QStringLiteral("refinement"), entry->stats.refinementProviders);
    map.insert(QStringLiteral("sourcePath"), entry->sourcePath);
    map.insert(QStringLiteral("sourceUrl"), entry->sourcePath.isEmpty() ? QUrl() : QUrl::fromLocalFile(entry->sourcePath));
    if (entry->kind == HistoryKind::Recording) {
        QVariantList lines;
        bool cleanedUp = false;
        for (const HistoryLine &line : m_controller->history()->lines(id)) {
            QVariantMap record = lineRecord(line);
            record.insert(QStringLiteral("startMs"), line.startMs);
            record.insert(QStringLiteral("endMs"), line.endMs);
            record.insert(QStringLiteral("asSpoken"), line.asSpoken);
            cleanedUp = cleanedUp || !line.asSpoken.isEmpty();
            lines.append(record);
        }
        map.insert(QStringLiteral("lines"), lines);
        map.insert(QStringLiteral("hasRaw"), cleanedUp);
        map.insert(QStringLiteral("fileDiverges"), !inStep);
    }
    return map;
}

void QuickHistory::copy(qint64 id, bool raw)
{
    const std::optional<HistoryEntry> found = syncedEntry(id);
    if (found && found->kind == HistoryKind::Recording) {
        QList<HistoryLine> lines = m_controller->history()->lines(id);
        for (HistoryLine &line : lines) {
            line.text = raw && !line.asSpoken.isEmpty() ? line.asSpoken : line.text;
        }
        QGuiApplication::clipboard()->setText(QString::fromUtf8(linesText(lines)));
        return;
    }
    QGuiApplication::clipboard()->setText(textOf(found, raw));
}

void QuickHistory::rename(qint64 id, const QString &title)
{
    const QString name = title.trimmed();
    if (m_controller->history()->setTitle(id, name) && id == m_controller->recordingHistoryId()) {
        m_controller->recording()->setTitle(name);
    }
}

QVariantMap QuickHistory::secondPass() const
{
    const SecondPasses *passes = m_controller->secondPasses();
    return {{QStringLiteral("id"), passes->current()}, {QStringLiteral("progress"), passes->progress()}};
}

void QuickHistory::keepWords(qint64 id)
{
    m_controller->secondPasses()->letGoOf(id);
    m_controller->history()->setSecondPass(id, {});
}

void QuickHistory::goOverAgain(qint64 id, bool onThisComputer)
{
    const std::optional<HistoryEntry> found = m_controller->history()->entry(id);
    if (found) {
        HistorySecondPass again = found->secondPass;
        again.state = HistorySecondPass::State::Waiting;
        again.problem.clear();
        again.onThisComputer = onThisComputer;
        m_controller->history()->setSecondPass(id, again);
    }
}

void QuickHistory::cleanUp(qint64 id)
{
    m_controller->history()->setSecondPass(id, {.state = HistorySecondPass::State::Waiting, .cleaning = true});
}

bool QuickHistory::renameSpeaker(qint64 id, const QString &from, const QString &name, bool remember)
{
    const QString to = speakerNameFit(name);
    return to.isEmpty() || m_controller->voices()->nameSpeaker(id, from, to, remember);
}

bool QuickHistory::giveLine(qint64 id, const QVariantMap &line, const QString &name)
{
    const QString to = speakerNameFit(name);
    if (to.isEmpty()) {
        return true;
    }
    const HistoryLine said{line.value(QStringLiteral("atMs")).toLongLong(), line.value(QStringLiteral("speaker")).toString(),
                           line.value(QStringLiteral("text")).toString()};
    const bool given = m_controller->history()->renameSpeaker(id, said.speaker, to, said);
    m_controller->voices()->linesChanged(id);
    return given;
}

QStringList QuickHistory::namesSaid(qint64 id) const
{
    constexpr int kOffered = 4;
    const QList<HistoryLine> lines = m_controller->history()->lines(id);
    QStringList names = speecher::namesSaid(lines);
    names.removeIf([&lines](const QString &name) {
        return std::ranges::any_of(lines, [&name](const HistoryLine &line) { return line.speaker.startsWith(name); });
    });
    return names.first(std::min<qsizetype>(kOffered, names.size()));
}

void QuickHistory::copyPath(qint64 id) const
{
    if (const std::optional<HistoryEntry> found = m_controller->history()->entry(id)) {
        QGuiApplication::clipboard()->setText(QDir::toNativeSeparators(found->transcriptPath));
    }
}

void QuickHistory::pasteAgain(qint64 id, bool raw)
{
    m_controller->pasteAgain(textOf(syncedEntry(id), raw));
}

int QuickHistory::remove(qint64 id)
{
    if (id == m_playingId) {
        stopPlaying();
    }
    if (!m_controller->history()->markDeleted(id)) {
        return -1;
    }
    m_purge.start();
    return int(id);
}

bool QuickHistory::undo(int token)
{
    return token > 0 && m_controller->history()->restore(token);
}

QStringList QuickHistory::removeRecording(qint64 id, bool withFiles)
{
    HistoryStore *store = m_controller->history();
    const std::optional<HistoryEntry> found = store->entry(id);
    if (!found || found->kind != HistoryKind::Recording) {
        return {};
    }
    if (id == m_playingId) {
        stopPlaying();
    }
    m_controller->secondPasses()->letGoOf(id);
    const QStringList stayed = withFiles ? store->deleteRecordingFiles(*found) : QStringList();
    if (stayed.isEmpty()) {
        store->remove(id);
    }
    return stayed;
}

void QuickHistory::openFile(qint64 id) const
{
    if (const std::optional<HistoryEntry> found = m_controller->history()->entry(id)) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(found->transcriptPath));
    }
}

void QuickHistory::showInFolder(qint64 id) const
{
    if (const std::optional<HistoryEntry> found = m_controller->history()->entry(id)) {
        const QString shown = found->transcriptPath.isEmpty() ? found->sourcePath : found->transcriptPath;
        QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(shown).absolutePath()));
    }
}

QUrl QuickHistory::exportFile(qint64 id, const QString &format) const
{
    const std::optional<HistoryEntry> found = m_controller->history()->entry(id);
    if (!found) {
        return {};
    }
    const QFileInfo transcript(found->transcriptPath);
    return QUrl::fromLocalFile(transcript.dir().filePath(transcript.completeBaseName() + QLatin1Char('.') + format));
}

bool QuickHistory::exportEntry(qint64 id, const QString &format, const QUrl &file) const
{
    QByteArray written;
    m_controller->history()->syncRecordingFile(id);
    const QList<HistoryLine> lines = m_controller->history()->lines(id);
    if (format == u"json") {
        QVariantList records;
        for (const HistoryLine &line : lines) {
            records.append(lineRecord(line));
        }
        written = QJsonDocument(QJsonArray::fromVariantList(records)).toJson();
    } else {
        written = linesText(lines);
    }
    QSaveFile out(file.toLocalFile());
    return out.open(QIODevice::WriteOnly) && out.write(written) == written.size() && out.commit();
}

void QuickHistory::refineAgain(qint64 id, const QString &profile)
{
    const std::optional<HistoryEntry> found = m_controller->history()->entry(id);
    if (!found || !found->rawText) {
        emit refineFailed(id, {});
        return;
    }
    m_refineAgain.refine(id, *found->rawText, profile);
}

void QuickHistory::tryAgain(qint64 id)
{
    m_transcribeSaved.transcribe(id);
}

bool QuickHistory::keepRefined(qint64 id, const QString &text)
{
    return m_controller->history()->setText(id, text);
}

void QuickHistory::play(qint64 id, qint64 atMs)
{
    const std::optional<HistoryEntry> stored = syncedEntry(id);
    const QString file = stored ? playableAudio(*m_controller->history(), *stored) : QString();
    if (file.isEmpty()) {
        return;
    }
    if (!m_player) {
        m_player = new QMediaPlayer(this);
        m_output = new QAudioOutput(this);
        m_player->setAudioOutput(m_output);
        connect(m_player, &QMediaPlayer::positionChanged, this, &QuickHistory::playingChanged);
        connect(m_player, &QMediaPlayer::durationChanged, this, &QuickHistory::playingChanged);
        connect(m_player, &QMediaPlayer::playbackStateChanged, this, [this](QMediaPlayer::PlaybackState state) {
            if (state == QMediaPlayer::StoppedState && m_playingId != 0) {
                m_playingId = 0;
                emit playingChanged();
            }
        });
    }
    m_player->stop();
    m_playingId = id;
    m_player->setSource(QUrl::fromLocalFile(file));
    m_player->setPosition(atMs);
    m_player->play();
    emit playingChanged();
}

void QuickHistory::stopPlaying()
{
    if (m_player) {
        m_player->stop();
    }
    if (m_playingId != 0) {
        m_playingId = 0;
        emit playingChanged();
    }
}

int QuickHistory::countIn(const QString &range) const
{
    const auto [from, to] = rangeOf(range, QDate::currentDate());
    return m_controller->history()->countIn(from, to);
}

QVariantMap QuickHistory::clear(const QString &range, bool withStats)
{
    HistoryQuery holdingText;
    holdingText.kinds = {HistoryKind::Dictation, HistoryKind::Edit, HistoryKind::File};
    std::tie(holdingText.from, holdingText.to) = rangeOf(range, QDate::currentDate());
    const HistoryStore *history = m_controller->history();
    const int before = history->count(holdingText);
    const bool succeeded = m_controller->clearHistory(holdingText.from, holdingText.to, withStats);
    // An entry whose audio wouldn't go stays as it was, text and all.
    const int left = history->count(holdingText);
    QStringList files;
    if (left > 0) {
        holdingText.limit = left;
        for (const HistoryHit &hit : history->search(holdingText)) {
            if (const QString audio = history->audioFile(hit.entry); !audio.isEmpty() && QFile::exists(audio)) {
                files.append(audio);
            }
        }
    }
    return {{QStringLiteral("succeeded"), succeeded},
            {QStringLiteral("cleared"), std::max(0, before - left)},
            {QStringLiteral("left"), left},
            {QStringLiteral("files"), files}};
}

} // namespace speecher
