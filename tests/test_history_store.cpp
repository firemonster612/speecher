// History's store and what a dictation keeps: search, deletes, retention and
// clearing through HistoryStore's interface, and historyKeep's table.

#include "common/locked_folder.h"
#include "common/test_suites.h"
#include "common/test_doubles.h"
#include "core/OwnerOnly.h"
#include "core/history/HistoryAudioWriter.h"
#include "core/history/HistoryPolicy.h"
#include "core/history/HistoryStore.h"
#include "core/history/NamesSaid.h"

#include <QAudioDecoder>
#include <QScopeGuard>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QSignalSpy>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QTest>

#include <functional>
#include <memory>

#include <algorithm>
#include <cmath>
#include <limits>

using namespace speecher;

Q_DECLARE_METATYPE(std::optional<speecher::HistoryKeep>)

namespace {

const QDateTime kNow(QDate(2026, 11, 8), QTime(12, 0));

HistoryEntry dictation(const QString &text, const QString &app = QStringLiteral("Slack"), int minutesAgo = 0,
                       HistoryKeep kept = HistoryKeep::Text)
{
    HistoryEntry entry;
    entry.stats.finishedAt = kNow.addSecs(-60 * minutesAgo);
    entry.stats.audioMs = 4000;
    entry.stats.words = countWords(text);
    entry.stats.appName = app;
    entry.stats.applicationId = app.toLower();
    entry.stats.profile = WritingProfile::Work;
    entry.text = text;
    entry.rawText = text;
    entry.kept = kept;
    return entry;
}

QStringList textsOf(const QList<HistoryHit> &hits)
{
    QStringList texts;
    for (const HistoryHit &hit : hits) {
        texts.append(hit.entry.text.value_or(QString()));
    }
    return texts;
}

HistoryQuery searchFor(const QString &text)
{
    HistoryQuery query;
    query.text = text;
    return query;
}

// Dictations of forty words: many too old to keep a month, each with a word
// only they have, and a few recent ones.
constexpr int kOldEntries = 2500;
constexpr int kRecentEntries = 300;
// More than one step takes on a slow test machine, by far, and less than
// erasing those, one at a time, takes on a fast one.
constexpr qint64 kOneStepMs = 3000;
const HistorySettings kKeepsAMonth{HistoryKeep::Text, 30, -1};

QList<HistoryEntry> manyEntries(int oldEntries = kOldEntries)
{
    QList<HistoryEntry> entries;
    for (int i = 0; i < oldEntries + kRecentEntries; ++i) {
        const bool old = i < oldEntries;
        QStringList words{old ? QStringLiteral("zqx") : QStringLiteral("keepsake")};
        for (int word = 0; word < 40; ++word) {
            words.append(QString::number((i * 7919 + word * 104729) % 61440 + 4096, 16));
        }
        entries.append(dictation(words.join(QLatin1Char(' ')), old ? QStringLiteral("Kate") : QStringLiteral("Slack"),
                                 (old ? 40 * 24 * 60 : 60) + (oldEntries + kRecentEntries - i)));
    }
    return entries;
}

// What is in the database's file and its write-ahead log.
QByteArray bytesOf(const QString &path)
{
    QByteArray bytes;
    for (const QString &file : {path, path + QStringLiteral("-wal")}) {
        QFile stored(file);
        if (stored.open(QIODevice::ReadOnly)) {
            bytes += stored.readAll();
        }
    }
    return bytes;
}

// The search index's pages, read as FTS5 lays them out, for what no search
// would find: each trigram they still file under an entry that doesn't have
// it, "trigram of id", deleted or not.
QStringList leftInIndex(const QString &path)
{
    const QString connection = QStringLiteral("left-in-index");
    QStringList left;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        db.setDatabaseName(path);
        [[maybe_unused]] const bool opened = db.open();
        QHash<qint64, QByteArray> said;
        QSqlQuery query(db);
        query.exec(QStringLiteral("SELECT id, lower(concat_ws(char(10), text, raw_text, app_name, title)) FROM entries"));
        while (query.next()) {
            said.insert(query.value(0).toLongLong(), query.value(1).toByteArray());
        }
        QByteArray page;
        qsizetype at = 0;
        const auto varint = [&page, &at] {
            quint64 value = 0;
            for (int i = 0; i < 9 && at < page.size(); ++i) {
                const uchar byte = uchar(page.at(at++));
                value = i == 8 ? (value << 8) | byte : (value << 7) | (byte & 0x7f);
                if (i < 8 && byte < 0x80) {
                    break;
                }
            }
            return qint64(value);
        };
        const auto number = [&page](qsizetype from) { return (uchar(page.at(from)) << 8) | uchar(page.at(from + 1)); };
        QByteArray term;
        qint64 id = 0;
        qint64 positions = 0;
        // Ids 1 and 10 are its totals and structure; bits 31 to 36 mark pages
        // that only point at others.
        query.exec(QStringLiteral("SELECT block FROM entries_fts_data WHERE id > 10 AND (id >> 31) & 63 = 0 ORDER BY id"));
        while (query.next()) {
            page = query.value(0).toByteArray();
            const qsizetype firstId = number(0);
            const qsizetype end = number(2);
            QList<qsizetype> terms;
            for (at = end; at < page.size();) {
                terms.append(varint() + (terms.isEmpty() ? 0 : terms.last()));
            }
            bool anew = false;
            qsizetype nextTerm = 0;
            for (at = 4; at < end;) {
                if (nextTerm < terms.size() && at == terms.at(nextTerm)) {
                    const qint64 shared = nextTerm++ == 0 ? 0 : varint();
                    const qint64 size = varint();
                    term = term.left(shared) + page.mid(at, size);
                    at += size;
                    anew = true;
                    positions = 0;
                } else if (positions > 0) {
                    const qint64 here = std::min<qint64>(positions, end - at);
                    at += here;
                    positions -= here;
                } else {
                    const bool whole = anew || at == firstId;
                    id = varint() + (whole ? 0 : id);
                    anew = false;
                    positions = varint() / 2;
                    // A term's first byte says which index it is of.
                    if (!said.value(id).contains(term.mid(1))) {
                        left.append(QStringLiteral("%1 of %2").arg(QString::fromUtf8(term.mid(1))).arg(id));
                    }
                }
            }
        }
        query.finish();
        db.close();
    }
    QSqlDatabase::removeDatabase(connection);
    return left;
}

// What statement answers, over a connection of its own.
QVariant onTheSide(const QString &path, const QString &statement)
{
    QVariant answer;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("on-the-side"));
        db.setDatabaseName(path);
        QSqlQuery query(db);
        if (!db.open() || !query.exec(statement)) {
            qWarning() << "refused on the side:" << statement << query.lastError().text();
        } else if (!query.isSelect()) {
            answer = true;
        } else if (query.next()) {
            answer = query.value(0);
        }
        query.finish();
        db.close();
    }
    QSqlDatabase::removeDatabase(QStringLiteral("on-the-side"));
    return answer;
}

bool indexStartsOver(const QString &path)
{
    return onTheSide(path, QStringLiteral("SELECT count(*) FROM sqlite_master WHERE name = 'search_state'")).toInt() != 0;
}

// Processes events until the index is done starting over, which fails the test
// after a minute. Returns how long the longest step took. What processEvents
// returns doesn't say whether more is to come: Qt's Unix and macOS dispatchers
// leave out timers of no interval, though they run them.
qint64 letItFinish(const QString &path, const std::function<void()> &betweenSteps = {})
{
    QElapsedTimer waited;
    waited.start();
    QElapsedTimer step;
    qint64 longest = 0;
    while (indexStartsOver(path)) {
        if (waited.elapsed() > 60000) {
            QTest::qFail("the index was not done starting over", __FILE__, __LINE__);
            break;
        }
        if (betweenSteps) {
            betweenSteps();
        }
        step.start();
        QCoreApplication::processEvents();
        longest = std::max(longest, step.elapsed());
    }
    return longest;
}

// Whether the index is done starting over, and has every word of every entry,
// as FTS5 finds comparing the two.
bool indexIsWhole(const QString &path)
{
    return !indexStartsOver(path)
        && onTheSide(path, QStringLiteral("INSERT INTO entries_fts(entries_fts, rank) VALUES ('integrity-check', 1)")).toBool();
}

} // namespace

class HistoryStoreTests : public QObject {
    Q_OBJECT

private:
    QTemporaryDir m_dir;

    QString databasePath(const QString &name = QStringLiteral("history.sqlite3")) const
    {
        return m_dir.filePath(name);
    }

private slots:
    void cleanup()
    {
        qunsetenv("SPEECHER_HISTORY_WITHOUT_TRIGRAM");
    }

    // The schema is made once; what was added is there after a reopen, in a
    // file only its owner can read.
    void entriesOutliveTheStore()
    {
        const QString path = databasePath(QStringLiteral("reopen.sqlite3"));
        {
            HistoryStore store(path, m_dir.filePath(QStringLiteral("audio")));
            QVERIFY(store.isOpen());
            QVERIFY(store.searchesByTrigram());
            QVERIFY(store.add(dictation(QStringLiteral("hello there"))) > 0);
        }
#ifdef Q_OS_UNIX
        QVERIFY(isOwnerOnly(path));
#endif
        HistoryStore reopened(path, QString());
        const QList<HistoryHit> hits = reopened.search({});
        QCOMPARE(hits.size(), 1);
        const HistoryEntry &entry = hits.first().entry;
        QCOMPARE(entry.text, std::optional<QString>(QStringLiteral("hello there")));
        QCOMPARE(entry.stats.finishedAt, kNow);
        QCOMPARE(entry.stats.appName, QStringLiteral("Slack"));
        QCOMPARE(entry.stats.applicationId, QStringLiteral("slack"));
        QCOMPARE(entry.stats.profile, WritingProfile::Work);
        QCOMPARE(entry.kept, HistoryKeep::Text);
    }

    // A meeting can be named while it runs and after, and search finds it by
    // its new name; its files, and entries of any other kind, are left alone.
    void aRecordingIsRenamed()
    {
        HistoryStore store(QStringLiteral(":memory:"), m_dir.path());
        HistoryEntry meeting;
        meeting.kind = HistoryKind::Recording;
        meeting.startedAt = QDateTime::currentDateTime();
        meeting.title = QStringLiteral("Slack huddle");
        meeting.transcriptPath = m_dir.filePath(QStringLiteral("slack-huddle.md"));
        meeting.kept = HistoryKeep::Text;
        const qint64 id = store.add(meeting);
        QSignalSpy changed(&store, &HistoryStore::changed);
        QVERIFY(store.setTitle(id, QStringLiteral("Checkout redesign")));
        QCOMPARE(changed.count(), 1);
        QCOMPARE(store.entry(id)->title, QStringLiteral("Checkout redesign"));
        QCOMPARE(store.entry(id)->transcriptPath, meeting.transcriptPath);
        QVERIFY(store.finishRecording(id, QDateTime::currentDateTime(), 1000, {}, {}));
        QCOMPARE(store.count({.text = QStringLiteral("checkout")}), 1);
        QCOMPARE(store.count({.text = QStringLiteral("huddle")}), 0);

        HistoryEntry file;
        file.kind = HistoryKind::File;
        file.startedAt = file.stats.finishedAt = QDateTime::currentDateTime();
        file.title = QStringLiteral("memo.wav");
        file.text = QStringLiteral("Words.");
        file.kept = HistoryKeep::Text;
        const qint64 fileId = store.add(file);
        QVERIFY(!store.setTitle(fileId, QStringLiteral("Other")));
        QCOMPARE(store.entry(fileId)->title, QStringLiteral("memo.wav"));
    }

    // A file from before Recordings kept how they ended opens, and keeps it
    // from then on.
    void aVersionOneFileUpgrades()
    {
        const QString path = databasePath(QStringLiteral("version-1.sqlite3"));
        HistoryEntry call;
        call.kind = HistoryKind::Recording;
        call.startedAt = kNow;
        call.kept = HistoryKeep::Text;
        qint64 id = 0;
        {
            HistoryStore store(path, QString());
            id = store.add(call);
        }
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("version-1"));
            db.setDatabaseName(path);
            QVERIFY(db.open());
            QSqlQuery downgrade(db);
            QVERIFY(downgrade.exec(QStringLiteral("ALTER TABLE entries DROP COLUMN ending")));
            QVERIFY(downgrade.exec(QStringLiteral("ALTER TABLE lines DROP COLUMN start_ms")));
            QVERIFY(downgrade.exec(QStringLiteral("ALTER TABLE lines DROP COLUMN end_ms")));
            QVERIFY(downgrade.exec(QStringLiteral("ALTER TABLE lines DROP COLUMN as_spoken")));
            QVERIFY(downgrade.exec(QStringLiteral("ALTER TABLE entries DROP COLUMN second_pass")));
            QVERIFY(downgrade.exec(QStringLiteral("ALTER TABLE entries DROP COLUMN room")));
            QVERIFY(downgrade.exec(QStringLiteral("ALTER TABLE entries DROP COLUMN microphone_only")));
            QVERIFY(downgrade.exec(QStringLiteral("ALTER TABLE entries DROP COLUMN problem")));
            QVERIFY(downgrade.exec(QStringLiteral("PRAGMA user_version = 1")));
            db.close();
        }
        QSqlDatabase::removeDatabase(QStringLiteral("version-1"));
        HistoryStore store(path, QString());
        RecordingEnd end;
        end.reason = RecordingEnd::Reason::Silence;
        QVERIFY(store.finishRecording(id, kNow.addSecs(60), 60000, end, {}));
        QCOMPARE(store.entry(id)->end, end);
        const HistoryLine line{2000, QStringLiteral("me"), QStringLiteral("Hello."), 500, 1200};
        QVERIFY(store.appendLine(id, line));
        QCOMPARE(store.lines(id), QList<HistoryLine>{line});
    }

    // An entry never holds more than it was allowed to keep.
    void anEntryKeepsOnlyWhatItsLevelAllows()
    {
        HistoryStore store(QStringLiteral(":memory:"), QString());
        HistoryEntry stats = dictation(QStringLiteral("a secret"), QStringLiteral("KeePassXC"), 0, HistoryKeep::Stats);
        stats.audioPath = QStringLiteral("1.m4a");
        const qint64 id = store.add(stats);
        const std::optional<HistoryEntry> kept = store.entry(id);
        QVERIFY(kept);
        QVERIFY(!kept->text);
        QVERIFY(!kept->rawText);
        QVERIFY(kept->stats.applicationId.isEmpty());
        QVERIFY(kept->audioPath.isEmpty());
        QCOMPARE(kept->stats.appName, QStringLiteral("KeePassXC"));
        // Stats only: counted on Home, never listed.
        QCOMPARE(store.records().size(), 1);
        QVERIFY(store.search({}).isEmpty());
    }

    void searchMatchesAnyPartOfTheWords_data()
    {
        QTest::addColumn<bool>("trigram");
        QTest::newRow("trigram index") << true;
        QTest::newRow("instr scan") << false;
    }

    // Any substring, either case, of the text, the app's name or the title;
    // words in any order, a quoted phrase as written.
    void searchMatchesAnyPartOfTheWords()
    {
        QFETCH(bool, trigram);
        if (!trigram) {
            qputenv("SPEECHER_HISTORY_WITHOUT_TRIGRAM", "1");
        }
        HistoryStore store(QStringLiteral(":memory:"), QString());
        QCOMPARE(store.searchesByTrigram(), trigram);
        const QString deck = QStringLiteral("Can you send me the Q3 deck before the call tomorrow?");
        const QString commit = QStringLiteral("git commit -m \"fix the retry loop in the uploader\"");
        const QString tokyo = QStringLiteral("東京駅に行きます");
        const QString party = QStringLiteral("party 😀😀 time");
        HistoryEntry file = dictation(QStringLiteral("We spoke about the budget."), QString(), 3);
        file.kind = HistoryKind::File;
        file.title = QStringLiteral("interview-03.m4a");
        store.add(dictation(deck, QStringLiteral("Slack"), 2));
        store.add(dictation(commit, QStringLiteral("Ghostty"), 1));
        store.add(dictation(tokyo, QStringLiteral("Kate"), 0));
        store.add(dictation(party, QStringLiteral("Signal"), 0));
        store.add(file);

        QCOMPARE(textsOf(store.search(searchFor(QStringLiteral("DECK")))), QStringList{deck});
        QCOMPARE(textsOf(store.search(searchFor(QStringLiteral("loop retry")))), QStringList{commit});
        QCOMPARE(textsOf(store.search(searchFor(QStringLiteral("\"retry loop\"")))), QStringList{commit});
        QVERIFY(store.search(searchFor(QStringLiteral("\"loop retry\""))).isEmpty());
        QCOMPARE(textsOf(store.search(searchFor(QStringLiteral("ghost")))), QStringList{commit});
        QCOMPARE(textsOf(store.search(searchFor(QStringLiteral("interview")))), QStringList{file.text.value()});
        QCOMPARE(textsOf(store.search(searchFor(QStringLiteral("東京駅")))), QStringList{tokyo});
        // Under three characters the trigrams can't help; it scans.
        QCOMPARE(textsOf(store.search(searchFor(QStringLiteral("q3")))), QStringList{deck});
        // Two characters, though four UTF-16 units.
        QCOMPARE(textsOf(store.search(searchFor(QStringLiteral("😀😀")))), QStringList{party});
        QCOMPARE(store.count(searchFor(QStringLiteral("the"))), 3);
        QVERIFY(store.search(searchFor(QStringLiteral("nowhere"))).isEmpty());

        const HistoryHit hit = store.search(searchFor(QStringLiteral("the deck"))).first();
        QCOMPARE(hit.highlighted,
                 QStringLiteral("Can you send me \x02the\x03 Q3 \x02" "deck\x03 before \x02the\x03 call tomorrow?"));
    }

    // Kind, app, profile and time narrow together, newest first, a page at a
    // time.
    void filtersAndPagesNarrowTheTimeline()
    {
        HistoryStore store(QStringLiteral(":memory:"), QString());
        HistoryEntry email = dictation(QStringLiteral("dear team"), QStringLiteral("Thunderbird"), 60 * 30);
        email.stats.profile = WritingProfile::Email;
        store.add(email);
        for (int i = 4; i >= 0; --i) {
            store.add(dictation(QStringLiteral("slack note %1").arg(i), QStringLiteral("Slack"), 10 * i));
        }

        HistoryQuery firstPage;
        firstPage.limit = 2;
        const QList<HistoryHit> first = store.search(firstPage);
        QCOMPARE(textsOf(first), (QStringList{QStringLiteral("slack note 0"), QStringLiteral("slack note 1")}));
        HistoryQuery nextPage = firstPage;
        nextPage.beforeId = first.last().entry.id;
        QCOMPARE(textsOf(store.search(nextPage)), (QStringList{QStringLiteral("slack note 2"), QStringLiteral("slack note 3")}));

        HistoryQuery byApp;
        byApp.app = QStringLiteral("Thunderbird");
        QCOMPARE(textsOf(store.search(byApp)), QStringList{QStringLiteral("dear team")});
        HistoryQuery byProfile;
        byProfile.profile = WritingProfile::Work;
        QCOMPARE(store.count(byProfile), 5);
        HistoryQuery lastHalfHour;
        lastHalfHour.from = kNow.addSecs(-30 * 60);
        QCOMPARE(store.count(lastHalfHour), 4);
        HistoryQuery files;
        files.kinds = {HistoryKind::File};
        QCOMPARE(store.count(files), 0);
        QCOMPARE(store.appNames(), (QStringList{QStringLiteral("Slack"), QStringLiteral("Thunderbird")}));
        QCOMPARE(store.profiles(), (QStringList{WritingProfile::Work, WritingProfile::Email}));
    }

    // A delete hides the entry until it is restored, or purged with its audio.
    void aDeleteWaitsForItsUndo()
    {
        QTemporaryDir audio;
        HistoryStore store(databasePath(QStringLiteral("undo.sqlite3")), audio.path());
        HistoryEntry entry = dictation(QStringLiteral("delete me"), QStringLiteral("Slack"), 0, HistoryKeep::Audio);
        entry.audioPath = QStringLiteral("delete-me.m4a");
        QFile file(audio.filePath(entry.audioPath));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        const qint64 id = store.add(entry);
        QSignalSpy changed(&store, &HistoryStore::changed);

        QVERIFY(store.markDeleted(id));
        QVERIFY(store.search({}).isEmpty());
        QVERIFY(!store.entry(id));
        QVERIFY(store.records().isEmpty());
        QVERIFY(store.restore(id));
        QCOMPARE(store.search({}).size(), 1);
        QCOMPARE(store.records().size(), 1);
        QCOMPARE(changed.count(), 2);

        QVERIFY(store.markDeleted(id));
        store.purgeDeleted();
        QVERIFY(!store.restore(id));
        QVERIFY(!QFile::exists(file.fileName()));
    }

    // Past their days, dictations and files keep their stats, so Home's
    // numbers stay; audio goes sooner; a recording's text stays.
    void retentionLeavesTheStats()
    {
        QTemporaryDir audio;
        HistoryStore store(QStringLiteral(":memory:"), audio.path());
        const auto withAudio = [&audio](HistoryEntry entry, const QString &name) {
            entry.kept = HistoryKeep::Audio;
            entry.audioPath = name;
            QFile file(audio.filePath(name));
            [[maybe_unused]] const bool made = file.open(QIODevice::WriteOnly);
            return entry;
        };
        const int day = 24 * 60;
        // A recording keeps its text and audio until it is deleted.
        HistoryEntry call = withAudio(dictation(QStringLiteral("[00:00:04] me: hello"), QString(), 200 * day),
                                      QStringLiteral("call.m4a"));
        call.kind = HistoryKind::Recording;
        store.add(call);
        store.add(withAudio(dictation(QStringLiteral("last week"), QStringLiteral("Slack"), 10 * day), QStringLiteral("week.m4a")));
        store.add(withAudio(dictation(QStringLiteral("today"), QStringLiteral("Slack"), 60), QStringLiteral("today.m4a")));
        store.add(withAudio(dictation(QStringLiteral("old")), QStringLiteral("old.m4a")));

        // 100 days later for "old", which was added at kNow.
        HistorySettings settings;
        settings.textDays = 90;
        settings.audioDays = 7;
        store.prune(kNow.addDays(1), settings);
        QCOMPARE(textsOf(store.search({})), (QStringList{QStringLiteral("old"), QStringLiteral("today"),
                                                         QStringLiteral("last week"), call.text.value()}));
        QVERIFY(QFile::exists(audio.filePath(QStringLiteral("old.m4a"))));
        QVERIFY(!QFile::exists(audio.filePath(QStringLiteral("week.m4a"))));

        store.prune(kNow.addDays(100), settings);
        QCOMPARE(textsOf(store.search({})), QStringList{call.text.value()});
        QVERIFY(!QFile::exists(audio.filePath(QStringLiteral("old.m4a"))));
        QVERIFY(!QFile::exists(audio.filePath(QStringLiteral("today.m4a"))));
        QVERIFY(QFile::exists(audio.filePath(QStringLiteral("call.m4a"))));
        QCOMPARE(store.search({}).first().entry.audioPath, QStringLiteral("call.m4a"));
        QCOMPARE(store.records().size(), 3);
    }

    // An audio or transcript file that won't go keeps its entry, so nothing
    // claims it was deleted and a later try can take it: retention, a clear,
    // a delete's purge and a Recording's own delete alike.
    void filesThatWontGoKeepTheirEntries()
    {
        QTemporaryDir audio;
        HistoryStore store(QStringLiteral(":memory:"), audio.path());
        const auto withAudio = [&audio](HistoryEntry entry, const QString &name) {
            entry.kept = HistoryKeep::Audio;
            entry.audioPath = name;
            QFile file(audio.filePath(name));
            [[maybe_unused]] const bool made = file.open(QIODevice::WriteOnly);
            return entry;
        };
        const qint64 old = store.add(withAudio(dictation(QStringLiteral("old"), QStringLiteral("Slack"), 10 * 24 * 60),
                                               QStringLiteral("old.m4a")));
        const qint64 newer = store.add(withAudio(dictation(QStringLiteral("newer")), QStringLiteral("newer.m4a")));
        HistoryEntry call;
        call.kind = HistoryKind::Recording;
        call.transcriptPath = audio.filePath(QStringLiteral("call.md"));
        QFile transcript(call.transcriptPath);
        QVERIFY(transcript.open(QIODevice::WriteOnly));
        transcript.close();
        {
            test::LockedFolder locked(audio.path());
            if (!locked.holds()) {
                QSKIP("files here can be deleted anyway");
            }
            store.prune(kNow, HistorySettings{HistoryKeep::Audio, 90, 7});
            QCOMPARE(store.entry(old)->audioPath, QStringLiteral("old.m4a"));
            QVERIFY(!store.clear({}, {}, true));
            QCOMPARE(textsOf(store.search({})), (QStringList{QStringLiteral("newer"), QStringLiteral("old")}));
            QVERIFY(store.markDeleted(newer));
            store.purgeDeleted();
            QVERIFY(store.restore(newer));
            QCOMPARE(store.deleteRecordingFiles(call), QStringList{call.transcriptPath});
        }
        store.prune(kNow, HistorySettings{HistoryKeep::Audio, 90, 7});
        QVERIFY(store.entry(old)->audioPath.isEmpty());
        QVERIFY(!QFile::exists(audio.filePath(QStringLiteral("old.m4a"))));
        QVERIFY(store.clear({}, {}, true));
        QVERIFY(store.search({}).isEmpty());
        QVERIFY(store.deleteRecordingFiles(call).isEmpty());
        QVERIFY(!QFile::exists(call.transcriptPath));
    }

    // Deleted for good, by purge, remove, clear or retention, an entry's words
    // are nowhere in the database's files: not in the search index's
    // segments, not in the write-ahead log. Also when the entries were
    // indexed by trigram and are deleted by an open that can only scan.
    void permanentDeletesLeaveNoTextBehind_data()
    {
        QTest::addColumn<bool>("scanAfterTrigram");
        QTest::newRow("trigram") << false;
        QTest::newRow("scan after trigram") << true;
    }
    void permanentDeletesLeaveNoTextBehind()
    {
        QFETCH(bool, scanAfterTrigram);
        const QString path = databasePath(scanAfterTrigram ? QStringLiteral("erased-scan.sqlite3")
                                                           : QStringLiteral("erased.sqlite3"));
        auto store = std::make_unique<HistoryStore>(path, QString());
        QVERIFY(store->searchesByTrigram());
        store->add(dictation(QStringLiteral("keepsake")));
        const qint64 purged = store->add(dictation(QStringLiteral("zqx")));
        const qint64 removed = store->add(dictation(QStringLiteral("jvq")));
        store->add(dictation(QStringLiteral("kxw"), QStringLiteral("Slack"), 3 * 24 * 60));
        store->add(dictation(QStringLiteral("wqj"), QStringLiteral("Slack"), 40 * 24 * 60));
        const auto scanOnly = qScopeGuard([] { qunsetenv("SPEECHER_HISTORY_WITHOUT_TRIGRAM"); });
        if (scanAfterTrigram) {
            store.reset();
            qputenv("SPEECHER_HISTORY_WITHOUT_TRIGRAM", "1");
            store = std::make_unique<HistoryStore>(path, QString());
            QVERIFY(!store->searchesByTrigram());
        }

        QVERIFY(store->markDeleted(purged));
        store->purgeDeleted();
        QVERIFY(store->remove(removed));
        QVERIFY(store->clear(kNow.addDays(-4), kNow.addDays(-2), true));
        store->prune(kNow, HistorySettings{HistoryKeep::Text, 30, -1});

        const QByteArray bytes = bytesOf(path);
        // What stays is there to find, so the words gone are gone.
        QVERIFY(bytes.contains("keepsake"));
        for (const char *word : {"zqx", "jvq", "kxw", "wqj"}) {
            QVERIFY2(!bytes.contains(word), word);
        }
    }

    // Shortening how long text is kept can expire years of entries at once. No
    // step of that takes long, and nothing shows them from the start.
    void expiringManyEntriesLeavesTheAppResponsive()
    {
        const QString path = databasePath(QStringLiteral("many-expire.sqlite3"));
        HistoryStore store(path, QString());
        QVERIFY(store.addAll(manyEntries()));
        const qint64 oldest = store.search({.limit = kOldEntries + kRecentEntries}).last().entry.id;
        QCOMPARE(store.count(searchFor(QStringLiteral("zqx"))), kOldEntries);
        QSignalSpy changed(&store, &HistoryStore::changed);

        QElapsedTimer step;
        step.start();
        store.prune(kNow, kKeepsAMonth);
        qint64 longest = step.elapsed();
        QCOMPARE(changed.count(), 1);
        QCOMPARE(store.count({}), kRecentEntries);
        QVERIFY(store.search(searchFor(QStringLiteral("zqx"))).isEmpty());
        QCOMPARE(store.appNames(), QStringList{QStringLiteral("Slack")});
        QVERIFY(!store.entry(oldest)->text && !store.entry(oldest)->rawText);
        QCOMPARE(store.entry(oldest)->kept, HistoryKeep::Stats);
        QVERIFY(store.entry(oldest)->stats.applicationId.isEmpty());
        QVERIFY(!store.setText(oldest, QStringLiteral("back again")));

        // While the index starts over, search finds what stays without it.
        QCOMPARE(store.count(searchFor(QStringLiteral("keepsake"))), kRecentEntries);
        longest = std::max(longest, letItFinish(path));
        // It takes a few hundredths of a second; one entry at a time, all of
        // them take several seconds.
        QVERIFY2(longest < kOneStepMs, qPrintable(QStringLiteral("one step took %1 ms").arg(longest)));
        // Then what shows is asked for again, as the index may find more.
        QCOMPARE(changed.count(), 2);
        QVERIFY(!bytesOf(path).contains("zqx"));
        QCOMPARE(leftInIndex(path), QStringList());
        QVERIFY(indexIsWhole(path));
        QCOMPARE(store.count(searchFor(QStringLiteral("keepsake"))), kRecentEntries);
        QCOMPARE(store.records().size(), kOldEntries + kRecentEntries);
    }

    // Stopped at any step of that, the next start goes on: search finds what
    // stays from the first moment, and the words are gone from the file.
    void expiringManyEntriesGoesOnAfterACrash()
    {
        const QString path = databasePath(QStringLiteral("many-crash.sqlite3"));
        HistoryStore store(path, QString());
        QVERIFY(store.addAll(manyEntries(400)));
        store.prune(kNow, kKeepsAMonth);
        QStringList crashed;
        letItFinish(path, [&] {
            crashed.append(databasePath(QStringLiteral("many-crash-%1.sqlite3").arg(crashed.size())));
            for (const char *file : {"", "-wal"}) {
                QFile::copy(path + QLatin1String(file), crashed.last() + QLatin1String(file));
            }
        });
        QVERIFY(crashed.size() > 5);
        QVERIFY(!leftInIndex(crashed.first()).isEmpty());
        for (const QString &copy : std::as_const(crashed)) {
            HistoryStore next(copy, QString());
            QCOMPARE(next.count({}), kRecentEntries);
            QCOMPARE(next.records().size(), 400 + kRecentEntries);
            QCOMPARE(next.count(searchFor(QStringLiteral("keepsake"))), kRecentEntries);
            // Used before it is done, as by a dictation right after the start.
            const qint64 added = next.add(dictation(QStringLiteral("jvq said meanwhile")));
            QCoreApplication::processEvents();
            QVERIFY(next.remove(next.search(searchFor(QStringLiteral("keepsake"))).last().entry.id));
            letItFinish(copy);
            QCOMPARE(leftInIndex(copy), QStringList());
            QVERIFY(indexIsWhole(copy));
            QVERIFY(!bytesOf(copy).contains("zqx"));
            QCOMPARE(next.count(searchFor(QStringLiteral("keepsake"))), kRecentEntries - 1);
            QCOMPARE(next.search(searchFor(QStringLiteral("jvq"))).first().entry.id, added);
        }
    }

    // A clear of as many is over before it returns, words and all, and is not
    // much slower than a clear of a few.
    void clearingManyEntriesTakesNoLonger()
    {
        const QString path = databasePath(QStringLiteral("many-clear.sqlite3"));
        HistoryStore store(path, QString());
        QVERIFY(store.addAll(manyEntries()));
        QElapsedTimer clearing;
        clearing.start();
        QVERIFY(store.clear({}, kNow.addDays(-30), false));
        QVERIFY2(clearing.elapsed() < kOneStepMs, qPrintable(QStringLiteral("it took %1 ms").arg(clearing.elapsed())));
        QVERIFY(!bytesOf(path).contains("zqx"));
        QCOMPARE(leftInIndex(path), QStringList());
        QCOMPARE(store.count({}), kRecentEntries);
        QCOMPARE(store.count(searchFor(QStringLiteral("keepsake"))), kRecentEntries);
        letItFinish(path);
        QVERIFY(indexIsWhole(path));
        QCOMPARE(store.count(searchFor(QStringLiteral("keepsake"))), kRecentEntries);
    }

    // A few entries can hold as many words as thousands do, as transcripts of
    // files do.
    void expiringAFewLongEntriesLeavesTheAppResponsive()
    {
        const QString path = databasePath(QStringLiteral("long-expire.sqlite3"));
        HistoryStore store(path, QString());
        QList<HistoryEntry> entries = manyEntries(20);
        for (int i = 0; i < 20; ++i) {
            QStringList words;
            for (qint64 word = 0; word < 12000; ++word) {
                words.append(QString::number((i * 7919 + word * 104729) % 1999993 + 4096, 36));
            }
            entries[i].text = words.join(QLatin1Char(' '));
            entries[i].rawText = entries[i].text;
        }
        QVERIFY(store.addAll(entries));
        QElapsedTimer step;
        step.start();
        store.prune(kNow, kKeepsAMonth);
        qint64 longest = step.elapsed();
        longest = std::max(longest, letItFinish(path));
        QVERIFY2(longest < kOneStepMs, qPrintable(QStringLiteral("one step took %1 ms").arg(longest)));
        QCOMPARE(leftInIndex(path), QStringList());
        QVERIFY(indexIsWhole(path));
    }

    // While the index starts over, a search finds what it finds after.
    void searchFindsTheSameWhileTheIndexStartsOver()
    {
        const QString path = databasePath(QStringLiteral("same.sqlite3"));
        HistoryStore store(path, QString());
        QList<HistoryEntry> entries = manyEntries(25).mid(0, 25);
        // One more of these than a search for so short a word looks at.
        for (int i = 0; i < 2001; ++i) {
            entries.append(dictation(i < 5 ? QStringLiteral("\u00dcber den Flu\u00df") : QStringLiteral("ok"), QStringLiteral("Slack"), 60));
        }
        QVERIFY(store.addAll(entries));
        store.prune(kNow, kKeepsAMonth);
        for (const bool over : {false, true}) {
            QCOMPARE(indexIsWhole(path), over);
            QCOMPARE(store.count(searchFor(QStringLiteral("\u00fcber"))), 5);
            QCOMPARE(store.count(searchFor(QStringLiteral("\u00dcBER flu\u00df"))), 5);
            QCOMPARE(store.count(searchFor(QStringLiteral("\u00fcb"))), 4);
            QCOMPARE(store.count(searchFor(QStringLiteral("ok"))), 1996);
            letItFinish(path);
        }
    }

    // Started again after a crash with the file busy, as another program's
    // write holds it, a half emptied index is still not taken for a whole one.
    void aStartWhileTheFileIsBusyGoesOnAfterACrash()
    {
        const QString path = databasePath(QStringLiteral("busy.sqlite3"));
        const QString copy = databasePath(QStringLiteral("busy-crash.sqlite3"));
        HistoryStore store(path, QString());
        QVERIFY(store.addAll(manyEntries(400)));
        store.prune(kNow, kKeepsAMonth);
        QCoreApplication::processEvents();
        for (const char *file : {"", "-wal"}) {
            QFile::copy(path + QLatin1String(file), copy + QLatin1String(file));
        }
        letItFinish(path);
        std::unique_ptr<HistoryStore> next;
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("holds"));
            db.setDatabaseName(copy);
            QVERIFY(db.open());
            QVERIFY(QSqlQuery(db).exec(QStringLiteral("BEGIN IMMEDIATE")));
            next = std::make_unique<HistoryStore>(copy, QString());
            db.close();
        }
        QSqlDatabase::removeDatabase(QStringLiteral("holds"));
        QCOMPARE(next->count(searchFor(QStringLiteral("keepsake"))), kRecentEntries);
        QVERIFY(next->remove(next->search({}).first().entry.id));
        letItFinish(copy);
        QCOMPARE(leftInIndex(copy), QStringList());
        QVERIFY(indexIsWhole(copy));
        QCOMPARE(next->count(searchFor(QStringLiteral("keepsake"))), kRecentEntries - 1);
    }

    // Erased one time after another, with a few dictations in between, no
    // entry's words are left in the index, whatever they leave it looking
    // like: not even filed as deleted, where no search finds them.
    void erasingAgainLeavesNothingInTheIndex_data()
    {
        QTest::addColumn<int>("kept");
        QTest::addColumn<bool>("clears");
        QTest::addColumn<bool>("clearsAgain");
        QTest::addColumn<bool>("withStats");
        QTest::newRow("clear, clear with stats") << 0 << true << true << true;
        QTest::newRow("clear, clear") << 0 << true << true << false;
        QTest::newRow("clear, expire") << 0 << true << false << false;
        QTest::newRow("expire, clear with stats") << 10 << false << true << true;
        QTest::newRow("expire, expire") << 10 << false << false << false;
        QTest::newRow("expire, expire, more kept") << 100 << false << false << false;
    }
    void erasingAgainLeavesNothingInTheIndex()
    {
        QFETCH(int, kept);
        QFETCH(bool, clears);
        QFETCH(bool, clearsAgain);
        QFETCH(bool, withStats);
        const QList<HistoryEntry> many = manyEntries(300);
        for (const int since : {1, 25, 41}) {
            const QString path = databasePath(QStringLiteral("again-%1-%2.sqlite3").arg(QLatin1String(QTest::currentDataTag())).arg(since));
            HistoryStore store(path, QString());
            QVERIFY(store.addAll(many.mid(0, 300) + many.mid(300, kept)));
            QCOMPARE(leftInIndex(path), QStringList());
            const auto erase = [&store, &path](bool clear, bool stats) {
                if (clear) {
                    QVERIFY(store.clear({}, {}, stats));
                } else {
                    store.prune(kNow, kKeepsAMonth);
                }
                letItFinish(path);
            };
            erase(clears, true);
            for (int i = 0; i < since; ++i) {
                store.add(many.at(i));
            }
            store.add(dictation(QStringLiteral("keepsake of today")));
            erase(clearsAgain, withStats);
            QCOMPARE(leftInIndex(path), QStringList());
            QVERIFY(indexIsWhole(path));
            QCOMPARE(store.count(searchFor(QStringLiteral("keepsake"))), clearsAgain ? 0 : kept + 1);
        }
    }

    // Clear everything gives the space back.
    void clearingEverythingShrinksTheFile()
    {
        const QString path = databasePath(QStringLiteral("shrinks.sqlite3"));
        HistoryStore store(path, QString());
        QVERIFY(store.addAll(manyEntries(500)));
        QVERIFY(store.clear({}, {}, true));
        const qsizetype left = bytesOf(path).size();
        QVERIFY2(left < 200 * 1024, qPrintable(QStringLiteral("%1 KB left").arg(left / 1024)));
    }

    // A write the disk refuses stops the erasing until the next retention,
    // which finishes it.
    void anEraseThatFailsIsTriedAgain_data()
    {
        QTest::addColumn<bool>("whenEmptied");
        QTest::addColumn<QString>("refuses");
        QTest::newRow("emptying the index") << false << QStringLiteral("DELETE ON entries_fts_data");
        QTest::newRow("filling it again") << true << QStringLiteral("INSERT ON entries_fts_docsize");
        // Its pages are written as the transaction commits.
        QTest::newRow("committing that") << true << QStringLiteral("INSERT ON entries_fts_data");
    }
    void anEraseThatFailsIsTriedAgain()
    {
        QFETCH(bool, whenEmptied);
        QFETCH(QString, refuses);
        const QString path = databasePath(QStringLiteral("refused-%1.sqlite3").arg(QLatin1String(QTest::currentDataTag())));
        HistoryStore store(path, QString());
        QVERIFY(store.addAll(manyEntries(300)));
        store.prune(kNow, kKeepsAMonth);
        while (whenEmptied && onTheSide(path, QStringLiteral("SELECT count(*) FROM entries_fts_docsize")).toInt() > 0) {
            QCoreApplication::processEvents();
        }
        onTheSide(path, QStringLiteral("CREATE TRIGGER refuses BEFORE %1 BEGIN SELECT RAISE(ABORT, 'refused'); END").arg(refuses));
        static int warnings = 0;
        warnings = 0;
        const auto before = qInstallMessageHandler([](QtMsgType type, const QMessageLogContext &, const QString &) {
            warnings += type == QtWarningMsg;
        });
        QElapsedTimer waited;
        waited.start();
        while (warnings == 0 && waited.elapsed() < 60000) {
            QCoreApplication::processEvents();
        }
        // It would come again if it went on.
        QTest::qWait(50);
        qInstallMessageHandler(before);
        QCOMPARE(warnings, 1);
        QCOMPARE(store.count(searchFor(QStringLiteral("zqx"))), 0);
        QCOMPARE(store.count(searchFor(QStringLiteral("keepsake"))), kRecentEntries);

        onTheSide(path, QStringLiteral("DROP TRIGGER refuses"));
        store.prune(kNow, kKeepsAMonth);
        letItFinish(path);
        QCOMPARE(leftInIndex(path), QStringList());
        QVERIFY(indexIsWhole(path));
        QVERIFY(!bytesOf(path).contains("zqx"));
        QCOMPARE(store.count(searchFor(QStringLiteral("keepsake"))), kRecentEntries);
    }

    // Clearing deletes the words of a range; with the stats, the entries too.
    void clearingARange()
    {
        HistoryStore store(QStringLiteral(":memory:"), QString());
        store.add(dictation(QStringLiteral("yesterday"), QStringLiteral("Slack"), 24 * 60));
        store.add(dictation(QStringLiteral("this morning"), QStringLiteral("Slack"), 3 * 60));
        store.add(dictation(QStringLiteral("just now"), QStringLiteral("Slack"), 5));
        const QDateTime lastHour = kNow.addSecs(-3600);
        QCOMPARE(store.countIn(lastHour, {}), 1);

        QVERIFY(store.clear(lastHour, {}, false));
        QCOMPARE(textsOf(store.search({})), (QStringList{QStringLiteral("this morning"), QStringLiteral("yesterday")}));
        QCOMPARE(store.records().size(), 3);

        QVERIFY(store.clear(QDateTime(kNow.date(), QTime()), {}, true));
        QCOMPARE(store.records().size(), 1);
        QVERIFY(store.clear({}, {}, true));
        QVERIFY(store.records().isEmpty());
        QCOMPARE(store.countIn({}, {}), 0);
    }

    // A file written where SQLite had no trigram tokenizer is indexed again
    // the next time one is there.
    void theIndexCatchesUpWithEntriesAddedWithoutIt()
    {
        const QString path = databasePath(QStringLiteral("catch-up.sqlite3"));
        {
            HistoryStore store(path, QString());
            store.add(dictation(QStringLiteral("indexed first")));
        }
        qputenv("SPEECHER_HISTORY_WITHOUT_TRIGRAM", "1");
        {
            HistoryStore store(path, QString());
            QVERIFY(!store.searchesByTrigram());
            store.add(dictation(QStringLiteral("added without the index")));
            QCOMPARE(store.count(searchFor(QStringLiteral("without"))), 1);
        }
        qunsetenv("SPEECHER_HISTORY_WITHOUT_TRIGRAM");
        HistoryStore store(path, QString());
        QVERIFY(store.searchesByTrigram());
        letItFinish(path);
        QVERIFY(indexIsWhole(path));
        QCOMPARE(store.count(searchFor(QStringLiteral("without"))), 1);
        QCOMPARE(store.count(searchFor(QStringLiteral("index"))), 2);
    }

    // A page of results is ready within a frame, over a long history.
    void aSearchPageIsFastOverAHundredThousandEntries()
    {
        HistoryStore store(databasePath(QStringLiteral("large.sqlite3")), QString());
        const QStringList apps{QStringLiteral("Slack"), QStringLiteral("Ghostty"), QStringLiteral("Kate"),
                               QStringLiteral("Firefox")};
        QList<HistoryEntry> entries;
        entries.reserve(100000);
        for (int i = 0; i < 100000; ++i) {
            entries.append(dictation(QStringLiteral("Dictation number %1 about the %2 and the retry loop %3")
                                         .arg(i)
                                         .arg(i % 7 == 0 ? QStringLiteral("uploader") : QStringLiteral("deck"))
                                         .arg(i % 13),
                                     apps.at(i % apps.size()), i));
        }
        QVERIFY(store.addAll(entries));
        const auto fastest = [&store](const HistoryQuery &query) {
            qint64 best = std::numeric_limits<qint64>::max();
            for (int run = 0; run < 5; ++run) {
                QElapsedTimer timer;
                timer.start();
                const QList<HistoryHit> hits = store.search(query);
                best = std::min(best, timer.elapsed());
                if (hits.size() != query.limit) {
                    return std::numeric_limits<qint64>::max();
                }
            }
            return best;
        };
        QVERIFY2(fastest(searchFor(QStringLiteral("uploader"))) < 16, "a word's page took a frame or longer");
        QVERIFY2(fastest(searchFor(QStringLiteral("retry loop 12"))) < 16, "several words' page took a frame or longer");
        QVERIFY2(fastest({}) < 16, "the first page took a frame or longer");
    }

    // A Recording is listed while it runs, its lines kept as they come; once
    // finished, its words are its text, which search finds, and retention
    // and clearing leave it. One a crash left running finishes at its
    // file's last change. Removing it takes its lines and leaves its files.
    void aRecordingKeepsItsLines()
    {
        HistoryStore store(databasePath(QStringLiteral("recording.sqlite3")), m_dir.filePath(QStringLiteral("audio")));
        HistoryEntry running;
        running.kind = HistoryKind::Recording;
        running.startedAt = kNow.addDays(-400);
        running.title = QStringLiteral("Weekly sync");
        running.transcriptPath = m_dir.filePath(QStringLiteral("weekly-sync.md"));
        running.outcome = HistoryOutcome::Complete;
        running.kept = HistoryKeep::Text;
        const qint64 id = store.add(running);
        QVERIFY(id > 0);
        QCOMPARE(store.search({}).size(), 1);
        QVERIFY(!store.search({}).first().entry.stats.finishedAt.isValid());
        QVERIFY(store.appendLine(id, {4000, QStringLiteral("me"), QStringLiteral("Can you see my screen?")}));
        QVERIFY(store.appendLine(id, {9000, QStringLiteral("them"), QStringLiteral("The uploader retries after a 403")}));
        QCOMPARE(store.lines(id), (QList<HistoryLine>{{4000, QStringLiteral("me"), QStringLiteral("Can you see my screen?")},
                                                     {9000, QStringLiteral("them"),
                                                      QStringLiteral("The uploader retries after a 403")}}));

        // It keeps how it ended: one side stopped and an utterance missed.
        RecordingEnd end;
        end.reason = RecordingEnd::Reason::Silence;
        end.missedUtterances = 1;
        end.streamStops = {{QStringLiteral("them"), 1200000, QStringLiteral("Connection reset")}};
        QVERIFY(store.finishRecording(id, kNow.addDays(-400).addSecs(42 * 60), 42 * 60 * 1000, end, {}));
        const HistoryEntry finished = *store.entry(id);
        QCOMPARE(finished.outcome, HistoryOutcome::Missed);
        QCOMPARE(finished.end, end);
        QCOMPARE(finished.stats.words, 11);
        QCOMPARE(finished.stats.audioMs, 42 * 60 * 1000);
        QCOMPARE(textsOf(store.search(searchFor(QStringLiteral("uploader")))),
                 QStringList{QStringLiteral("Can you see my screen?\nThe uploader retries after a 403")});
        store.prune(kNow, HistorySettings{HistoryKeep::Text, 7, 1});
        QVERIFY(store.clear({}, {}, false));
        QVERIFY(store.entry(id)->text.has_value());
        QCOMPARE(store.countIn({}, {}), 0);

        // The file got a line History didn't before the crash.
        QFile file(m_dir.filePath(QStringLiteral("crashed.md")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("[00:00:01] me: Hello\n[00:00:05] them: Are you there?\n");
        file.close();
        HistoryEntry crashed = running;
        crashed.startedAt = QDateTime::currentDateTime().addSecs(-60);
        crashed.transcriptPath = file.fileName();
        const qint64 crashedId = store.add(crashed);
        QVERIFY(store.appendLine(crashedId, {1000, QStringLiteral("me"), QStringLiteral("Hello")}));
        store.finishUnfinishedRecordings();
        const HistoryEntry recovered = *store.entry(crashedId);
        QCOMPARE(recovered.stats.finishedAt, QFileInfo(file).lastModified());
        QCOMPARE(recovered.text, std::optional(QStringLiteral("Hello\nAre you there?")));
        QCOMPARE(recovered.stats.words, 4);
        QCOMPARE(store.lines(crashedId).last(), (HistoryLine{5000, QStringLiteral("them"), QStringLiteral("Are you there?")}));
        QCOMPARE(recovered.outcome, HistoryOutcome::Complete);
        QCOMPARE(recovered.end.reason, RecordingEnd::Reason::Interrupted);

        QVERIFY(store.remove(id));
        QVERIFY(!store.entry(id));
        QVERIFY(store.lines(id).isEmpty());
        QVERIFY(QFile::exists(file.fileName()));
    }

    // Speecher closed during two: both have their audio, the newest waits for
    // the person and the other for its second pass. Going on, it runs again.
    void theNewestUnfinishedRecordingMayGoOn()
    {
        HistoryStore store(databasePath(QStringLiteral("goes-on.sqlite3")), QString());
        const auto closedDuring = [&](const QString &name) {
            QFile transcript(m_dir.filePath(name + QStringLiteral(".md")));
            QFile audio(m_dir.filePath(name + QStringLiteral(".wav")));
            if (!transcript.open(QIODevice::WriteOnly) || !audio.open(QIODevice::WriteOnly)) {
                return qint64(0);
            }
            transcript.write("[00:00:01] Speaker 2: Hello\n");
            audio.write(test::wavBytes(QByteArray(75000 * 64, '\0'), 16000, 2));
            HistoryEntry running;
            running.kind = HistoryKind::Recording;
            running.kept = HistoryKeep::Text;
            running.startedAt = kNow;
            running.transcriptPath = transcript.fileName();
            running.room = true;
            running.microphoneOnly = true;
            const qint64 id = store.add(running);
            store.appendLine(id, {1234, QStringLiteral("Speaker 2"), QStringLiteral("Hello"), 700, 1200});
            store.setSecondPass(id, {.state = HistorySecondPass::State::Waiting});
            return id;
        };
        const qint64 older = closedDuring(QStringLiteral("older"));
        const qint64 newest = closedDuring(QStringLiteral("newest"));
        QCOMPARE(store.waitingSecondPasses(), QList<qint64>());

        store.finishUnfinishedRecordings();

        QCOMPARE(store.waitingSecondPasses(), QList<qint64>{older});
        const HistoryEntry closed = *store.entry(newest);
        QCOMPARE(closed.secondPass, (HistorySecondPass{.state = HistorySecondPass::State::Interrupted}));
        QVERIFY(closed.room);
        QVERIFY(closed.microphoneOnly);
        QCOMPARE(closed.audioPath, m_dir.filePath(QStringLiteral("newest.wav")));
        QCOMPARE(closed.stats.audioMs, 75000);
        QCOMPARE(store.lines(newest), (QList<HistoryLine>{{1234, QStringLiteral("Speaker 2"), QStringLiteral("Hello"), 700, 1200}}));

        QVERIFY(store.reopenRecording(newest));
        QVERIFY(!store.entry(newest)->stats.finishedAt.isValid());
        QVERIFY(store.finishRecording(newest, kNow, 90000, {}, closed.audioPath));
        QCOMPARE(store.entry(newest)->stats.audioMs, 90000);
    }

    // A recording whose transcript file is gone still finishes on the lines
    // History has, so it doesn't look live for ever and stays searchable.
    void recoveryWithoutItsFileFinishesOnHistorysLines()
    {
        HistoryStore store(QStringLiteral(":memory:"), QString());
        HistoryEntry recording;
        recording.kind = HistoryKind::Recording;
        recording.kept = HistoryKeep::Text;
        recording.startedAt = kNow.addSecs(-60);
        recording.transcriptPath = m_dir.filePath(QStringLiteral("missing.md"));
        const qint64 id = store.add(recording);
        QVERIFY(store.appendLine(id, {1000, QStringLiteral("me"), QStringLiteral("known words")}));

        store.finishUnfinishedRecordings();

        const HistoryEntry recovered = *store.entry(id);
        QVERIFY(recovered.stats.finishedAt.isValid());
        QCOMPARE(recovered.text, std::optional(QStringLiteral("known words")));
        HistoryQuery query;
        query.text = QStringLiteral("known");
        QCOMPARE(store.search(query).size(), 1);

        // The file coming back is taken in at the next sync.
        QFile file(recording.transcriptPath);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("[00:00:01] me: known words\n[00:00:02] me: found later\n");
        file.close();
        QVERIFY(store.syncRecordingFile(id));
        query.text = QStringLiteral("found later");
        QCOMPARE(store.search(query).size(), 1);
    }

    void recoveryReconcilesEveryTranscriptLine()
    {
        HistoryStore store(databasePath(QStringLiteral("reconcile.sqlite3")), QString());
        const QString path = m_dir.filePath(QStringLiteral("reconcile.md"));
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("[00:00:01] me: first\n[00:00:02] me: second\n[00:00:03] me: third\n");
        file.close();

        HistoryEntry recording;
        recording.kind = HistoryKind::Recording;
        recording.startedAt = kNow.addSecs(-60);
        recording.transcriptPath = path;
        recording.kept = HistoryKeep::Text;
        const qint64 id = store.add(recording);
        QVERIFY(id > 0);
        QVERIFY(store.appendLine(id, {1000, QStringLiteral("me"), QStringLiteral("first")}));
        QVERIFY(store.appendLine(id, {3000, QStringLiteral("me"), QStringLiteral("third")}));

        store.finishUnfinishedRecordings();

        QCOMPARE(store.lines(id), (QList<HistoryLine>{{1000, QStringLiteral("me"), QStringLiteral("first")},
                                                       {2000, QStringLiteral("me"), QStringLiteral("second")},
                                                       {3000, QStringLiteral("me"), QStringLiteral("third")}}));
        const HistoryEntry recovered = *store.entry(id);
        QCOMPARE(recovered.text, std::optional(QStringLiteral("first\nsecond\nthird")));
        QCOMPARE(recovered.stats.finishedAt, QFileInfo(file).lastModified());
    }

    void namesPeopleCallEachOtherAreFound()
    {
        const auto names = [](const QStringList &said) {
            QList<HistoryLine> lines;
            for (const QString &text : said) {
                lines.append({0, QStringLiteral("me"), text});
            }
            return namesSaid(lines);
        };
        QCOMPARE(names({QStringLiteral("Hi Priya, can you hear me?"), QStringLiteral("Yes. Thanks for that, Tomás."),
                        QStringLiteral("I'm Dana. What do you think, Tomás?")}),
                 QStringList({QStringLiteral("Tomás"), QStringLiteral("Priya"), QStringLiteral("Dana")}));
        QCOMPARE(names({QStringLiteral("Hey everyone. Hi Everyone, welcome Back."), QStringLiteral("However, due to Slack, we moved it to Friday."),
                        QStringLiteral("See you then, Monday. I'm sorry."), QStringLiteral("I THINK SO, OK.")}),
                 QStringList({QStringLiteral("Back")}));
    }

    // One line goes to someone else, the first of two alike, and the rest of
    // its speaker's stay.
    void oneLineGoesToSomeoneElse()
    {
        HistoryStore store(QStringLiteral(":memory:"), QString());
        QFile file(m_dir.filePath(QStringLiteral("one-line.md")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("[00:00:04] Dana: Yes.\n[00:00:04] Dana: Yes.\n[00:00:09] Dana: No.\n");
        file.close();
        HistoryEntry recording;
        recording.kind = HistoryKind::Recording;
        recording.startedAt = kNow;
        recording.transcriptPath = file.fileName();
        recording.kept = HistoryKeep::Text;
        const qint64 id = store.add(recording);
        const HistoryLine yes{4100, QStringLiteral("Dana"), QStringLiteral("Yes.")};
        store.appendLine(id, yes);
        store.appendLine(id, yes);
        store.appendLine(id, {9000, QStringLiteral("Dana"), QStringLiteral("No.")});
        QVERIFY(store.finishRecording(id, kNow, 10000, {}, {}));
        QVERIFY(store.renameSpeaker(id, yes.speaker, QStringLiteral("Priya"), yes));
        QStringList speakers;
        for (const HistoryLine &line : store.lines(id)) {
            speakers << line.speaker;
        }
        QCOMPARE(speakers, QStringList({QStringLiteral("Priya"), QStringLiteral("Dana"), QStringLiteral("Dana")}));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), QByteArray("[00:00:04] Priya: Yes.\n[00:00:04] Dana: Yes.\n[00:00:09] Dana: No.\n"));
    }

    // Naming someone in a finished Recording changes who said their lines, here
    // and in its file, and nothing else in either; the same name again makes
    // two people one.
    void aSpeakerIsNamedInTheLinesAndTheFile()
    {
        HistoryStore store(QStringLiteral(":memory:"), QString());
        const QString path = m_dir.filePath(QStringLiteral("named.md"));
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("[00:00:04] Speaker 1: Is Speaker 1: there?\n[00:00:06] Speaker 10: No.\n[00:00:09] Speaker 2: Yes.\n");
        file.close();
        HistoryEntry recording;
        recording.kind = HistoryKind::Recording;
        recording.startedAt = kNow;
        recording.transcriptPath = path;
        recording.kept = HistoryKeep::Text;
        const qint64 id = store.add(recording);
        store.appendLine(id, {4321, QStringLiteral("Speaker 1"), QStringLiteral("Is Speaker 1: there?")});
        store.appendLine(id, {6000, QStringLiteral("Speaker 10"), QStringLiteral("No.")});
        store.appendLine(id, {9000, QStringLiteral("Speaker 2"), QStringLiteral("Yes.")});
        QVERIFY(store.finishRecording(id, kNow, 10000, {}, {}));

        QVERIFY(store.renameSpeaker(id, QStringLiteral("Speaker 1"), QStringLiteral("Zoë")));
        QVERIFY(store.renameSpeaker(id, QStringLiteral("Speaker 2"), QStringLiteral("Zoë")));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(QString::fromUtf8(file.readAll()),
                 QStringLiteral("[00:00:04] Zoë: Is Speaker 1: there?\n[00:00:06] Speaker 10: No.\n[00:00:09] Zoë: Yes.\n"));
        // Its own change is no edit to take back in, which would lose the time.
        store.syncRecordingFiles();
        QCOMPARE(store.lines(id), (QList<HistoryLine>{{4321, QStringLiteral("Zoë"), QStringLiteral("Is Speaker 1: there?")},
                                                       {6000, QStringLiteral("Speaker 10"), QStringLiteral("No.")},
                                                       {9000, QStringLiteral("Zoë"), QStringLiteral("Yes.")}}));
    }

    // An edit to a Recording's file, from Open file, comes back into its
    // lines and search; a file that isn't lines any more leaves them be.
    void anEditedRecordingFileIsTakenBackIn()
    {
        HistoryStore store(QStringLiteral(":memory:"), QString());
        const QString path = m_dir.filePath(QStringLiteral("edited.md"));
        const auto write = [&path](const QByteArray &text, int laterSecs) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
            file.write(text);
            QVERIFY(file.flush());
            QVERIFY(file.setFileTime(QDateTime::currentDateTime().addSecs(laterSecs), QFileDevice::FileModificationTime));
        };
        write("[00:00:04] me: The uploader retires after a 403\n", 0);
        HistoryEntry recording;
        recording.kind = HistoryKind::Recording;
        recording.startedAt = kNow;
        recording.transcriptPath = path;
        recording.kept = HistoryKeep::Text;
        const qint64 id = store.add(recording);
        store.appendLine(id, {4000, QStringLiteral("me"), QStringLiteral("The uploader retires after a 403")});
        QVERIFY(store.finishRecording(id, kNow.addSecs(60), 60000, {}, {}));
        QVERIFY(store.syncRecordingFile(id));

        write("[00:00:04] me: The uploader retries after a 403\n\n[00:01:02] them: Since Tuesday: every time.\n", 60);
        QVERIFY(store.syncRecordingFile(id));
        QCOMPARE(store.lines(id), (QList<HistoryLine>{{4000, QStringLiteral("me"), QStringLiteral("The uploader retries after a 403")},
                                                     {62000, QStringLiteral("them"), QStringLiteral("Since Tuesday: every time.")}}));
        QCOMPARE(textsOf(store.search(searchFor(QStringLiteral("retries")))),
                 QStringList{QStringLiteral("The uploader retries after a 403\nSince Tuesday: every time.")});
        QCOMPARE(store.entry(id)->stats.words, 10);

        write("# Notes\nSee the board.\n", 120);
        QVERIFY(!store.syncRecordingFile(id));
        QCOMPARE(store.lines(id).size(), 2);
    }

    // A second of tone goes in as it is heard and all of it comes out.
    void audioRoundTrips()
    {
        QTemporaryDir folder;
        auto *writer = new HistoryAudioWriter(folder.path());
        constexpr int rate = 16000;
        for (int chunk = 0; chunk < 10; ++chunk) {
            QByteArray pcm;
            for (int i = 0; i < rate / 10; ++i) {
                const auto sample = qint16(8000 * std::sin(2 * M_PI * 440 * (chunk * rate / 10 + i) / rate));
                pcm.append(reinterpret_cast<const char *>(&sample), 2);
            }
            writer->write(pcm);
        }
        QSignalSpy finished(writer, &HistoryAudioWriter::finished);
        const QString name = writer->finish();
        QVERIFY(!name.isEmpty());
        const QString path = QDir(folder.path()).filePath(name);
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);
#ifdef Q_OS_UNIX
        QVERIFY(isOwnerOnly(folder.path()));
#endif

        QAudioDecoder decoder;
        decoder.setSource(QUrl::fromLocalFile(path));
        qint64 decodedUs = 0;
        connect(&decoder, &QAudioDecoder::bufferReady, &decoder, [&] { decodedUs += decoder.read().duration(); });
        bool done = false;
        connect(&decoder, &QAudioDecoder::finished, &decoder, [&done] { done = true; });
        connect(&decoder, qOverload<QAudioDecoder::Error>(&QAudioDecoder::error), &decoder, [&done] { done = true; });
        decoder.start();
        QTRY_VERIFY_WITH_TIMEOUT(done, 10000);
        // ADTS has nowhere to say how much of it is the encoder's own silence:
        // Apple's leads with 132 ms, and the last 64 ms frame is filled up.
        const qint64 extraMs = decodedUs / 1000 - 1000;
        QVERIFY2(extraMs > -150 && extraMs < 250, qPrintable(QStringLiteral("decoded %1 ms").arg(decodedUs / 1000)));
    }

    // A dictation is listed once it is over without words, whatever ended it,
    // and stays out of Paste Again's reach. Its audio goes when it gets its
    // words, when its days are over, and with a Clear, but not with a prune
    // of what History keeps.
    void anUnfinishedDictationWaitsForItsWords()
    {
        QTemporaryDir folder;
        HistoryStore store(QStringLiteral(":memory:"), folder.path());
        const auto start = [&](const QString &name, bool heard = true) {
            QFile file(folder.filePath(name));
            if (file.open(QIODevice::WriteOnly)) {
                file.write(speecher::test::wavBytes(QByteArray(heard ? 32000 : 0, '\0'), 16000, 1));
            }
            HistoryEntry entry;
            entry.outcome = HistoryOutcome::Unfinished;
            entry.startedAt = kNow;
            entry.audioPath = name;
            entry.kept = HistoryKeep::Audio;
            return store.add(entry);
        };
        const qint64 failed = start(QStringLiteral("failed.wav"));
        QCOMPARE(store.count({}), 0);
        QVERIFY(store.finishUnfinished(failed, kNow, 1000, QStringLiteral("Out of usage")));
        const qint64 crashed = start(QStringLiteral("crashed.wav"));
        const qint64 silent = start(QStringLiteral("silent.wav"), false);
        store.recoverUnfinished();
        QCOMPARE(store.count({}), 2);
        QCOMPARE(store.count({.withText = true}), 0);
        QCOMPARE(store.entry(failed)->problem, QStringLiteral("Out of usage"));
        QCOMPARE(store.entry(crashed)->stats.audioMs, 1000);
        QVERIFY(store.entry(crashed)->problem.isEmpty());
        QVERIFY(!store.entry(silent));

        HistoryEntry words;
        words.text = QStringLiteral("Hello there.");
        words.rawText = QStringLiteral("hello there");
        words.stats.words = 2;
        words.kept = HistoryKeep::Text;
        QVERIFY(store.transcribed(crashed, words));
        QCOMPARE(store.count({.text = QStringLiteral("hello"), .withText = true}), 1);
        QVERIFY(!QFile::exists(folder.filePath(QStringLiteral("crashed.wav"))));

        HistorySettings oneDay;
        oneDay.textDays = 1;
        oneDay.audioDays = 1;
        store.prune(kNow.addDays(6), oneDay);
        QVERIFY(store.entry(failed));
        QVERIFY(QFile::exists(folder.filePath(QStringLiteral("failed.wav"))));
        store.prune(kNow.addDays(8), oneDay);
        QVERIFY(!store.entry(failed));
        QVERIFY(!QFile::exists(folder.filePath(QStringLiteral("failed.wav"))));

        const qint64 running = start(QStringLiteral("running.wav"));
        const qint64 cleared = start(QStringLiteral("cleared.wav"));
        QVERIFY(store.finishUnfinished(cleared, kNow, 1000, {}));
        QCOMPARE(store.countIn({}, {}), 2);
        QVERIFY(store.clear({}, {}, false));
        QVERIFY(!QFile::exists(folder.filePath(QStringLiteral("cleared.wav"))));
        QVERIFY(store.entry(running));
    }

    // Nothing heard, nothing written; thrown away, nothing left.
    void audioThatIsntKeptLeavesNoFile()
    {
        QTemporaryDir folder;
        QVERIFY((new HistoryAudioWriter(folder.path()))->finish().isEmpty());
        auto *discarded = new HistoryAudioWriter(folder.path());
        discarded->write(QByteArray(3200, '\0'));
        discarded->discard();
        QTRY_VERIFY2(QDir(folder.path()).entryList(QDir::Files).isEmpty(),
                     qPrintable(QDir(folder.path()).entryList(QDir::Files).join(u", ")));
    }

    void historyKeepTakesTheLeast_data()
    {
        QTest::addColumn<HistoryKeep>("global");
        QTest::addColumn<std::optional<HistoryKeep>>("app");
        QTest::addColumn<std::optional<HistoryKeep>>("type");
        QTest::addColumn<bool>("secure");
        QTest::addColumn<HistoryKeep>("expected");
        const std::optional<HistoryKeep> unset;
        QTest::newRow("global text") << HistoryKeep::Text << unset << unset << false << HistoryKeep::Text;
        QTest::newRow("global audio") << HistoryKeep::Audio << unset << unset << false << HistoryKeep::Audio;
        QTest::newRow("global nothing") << HistoryKeep::Nothing << unset << unset << false << HistoryKeep::Nothing;
        QTest::newRow("app stats") << HistoryKeep::Audio << std::optional(HistoryKeep::Stats) << unset << false
                                   << HistoryKeep::Stats;
        QTest::newRow("type nothing") << HistoryKeep::Text << unset << std::optional(HistoryKeep::Nothing) << false
                                      << HistoryKeep::Nothing;
        QTest::newRow("app over type") << HistoryKeep::Text << std::optional(HistoryKeep::Stats)
                                       << std::optional(HistoryKeep::Nothing) << false << HistoryKeep::Stats;
        QTest::newRow("app never raises") << HistoryKeep::Nothing << std::optional(HistoryKeep::Stats) << unset << false
                                          << HistoryKeep::Nothing;
        QTest::newRow("password field") << HistoryKeep::Audio << unset << unset << true << HistoryKeep::Stats;
        QTest::newRow("password field, nothing") << HistoryKeep::Nothing << unset << unset << true << HistoryKeep::Nothing;
    }

    // What Speecher Keeps, lowered by the App, else its App Type, and a
    // password field, through the same resolver dictation uses.
    void historyKeepTakesTheLeast()
    {
        QFETCH(HistoryKeep, global);
        QFETCH(std::optional<HistoryKeep>, app);
        QFETCH(std::optional<HistoryKeep>, type);
        QFETCH(bool, secure);
        QFETCH(HistoryKeep, expected);
        AppsSettings apps;
        AppEntry thunderbird{QStringLiteral("app:1"), QStringLiteral("Thunderbird"), {},
                             {{AppMatchKind::Id, QStringLiteral("org.mozilla.thunderbird")}}};
        thunderbird.history = app;
        apps.apps.append(thunderbird);
        for (AppTypeSettings &each : apps.types) {
            if (each.id == appCategoryName(AppCategory::Email)) {
                each.history = type;
            }
        }
        Target target;
        target.applicationId = QStringLiteral("org.mozilla.thunderbird");
        target.applicationName = QStringLiteral("Thunderbird");
        target.secure = secure;
        HistorySettings settings;
        settings.keeps = global;
        QCOMPARE(historyKeep(settings, resolveApp(target, apps), target), expected);
    }
};

SPEECHER_TEST_SUITE(history_store, HistoryStoreTests)

#include "test_history_store.moc"
