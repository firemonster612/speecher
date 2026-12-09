// Scrolling History and Vocabulary, and opening pages, over a long History
// on disk and a long Vocabulary: short guards that fail when rows stop being
// reused or cost more than they did, and a long benchmark that prints its
// timings (SPEECHER_SCROLL_BENCH).
#include "common/test_local_setup.h"
#include "common/test_quick_windows.h"
#include "common/test_suites.h"

#include "app/ApplicationController.h"
#include "app/TrayIcon.h"
#include "core/SettingsStore.h"
#include "core/Target.h"
#include "core/history/HistoryStore.h"
#include "frontend/quick/host/QuickFrontEnd.h"
#include "frontend/quick/host/QuickHistory.h"
#include "frontend/quick/host/QuickNavigation.h"
#include "frontend/quick/host/QuickSettings.h"

#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFontDatabase>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QSGRendererInterface>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalSpy>
#include <QTest>
#include <QWheelEvent>
#ifdef Q_OS_LINUX
#include <QLibrary>
#include <QMutex>
#include <QRandomGenerator>
#include <QSqlDatabase>
#include <QSqlDriver>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimeZone>

#include <sys/resource.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <functional>
#include <optional>

#ifdef Q_OS_LINUX
struct sqlite3;
#endif

using namespace speecher;
using speecher::test::findItem;
using speecher::test::letSettle;
using speecher::test::openWindow;

namespace {

// The page scroll views in window: two while one page replaces another.
QList<QQuickItem *> scrollViews(QQuickWindow *window)
{
    QList<QQuickItem *> found;
    for (QList<QQuickItem *> items{window->contentItem()}; !items.isEmpty();) {
        QQuickItem *item = items.takeLast();
        items += item->childItems();
        if (item->objectName() == u"pageScroll") {
            found.append(item);
        }
    }
    return found;
}

#ifdef Q_OS_LINUX
// Disk-backed, deterministic History with short dictations, long files and
// recordings, and several apps/profiles on each day of a two-year timeline.
bool seedScrollHistory(HistoryStore &store, int count, const QDir &files)
{
    const QDateTime newest(QDate(2026, 11, 8), QTime(9, 0), QTimeZone::UTC);
    const auto words = QStringLiteral(
        "Send the draft to Mira tomorrow morning while the team reviews our notes. "
        "Please check whether the client changed their deadline or moved the planning call. "
        "We could try the smaller version first and ask for feedback before lunch. "
        "The invoice, meeting summary and screenshots are in the shared folder under November. "
        "Look for <draft> & the updated chart before you post it.").split(u' ');
    const QStringList apps{QStringLiteral("Kate"), QStringLiteral("Firefox"), QStringLiteral("Slack"),
                           QStringLiteral("Obsidian"), QStringLiteral("Thunderbird")};
    const QStringList profiles{WritingProfile::Work, WritingProfile::Email, WritingProfile::Personal,
                               WritingProfile::AiCoding, WritingProfile::Other};
    QRandomGenerator random(0x5eed);
    for (int first = 0; first < count; first += 500) {
        QList<HistoryEntry> batch;
        for (int i = first; i < std::min(first + 500, count); ++i) {
            HistoryEntry entry;
            entry.stats.finishedAt = newest.addSecs(-qint64(count - 1 - i) * 730 * 86400 / count);
            entry.stats.appName = apps.at(random.bounded(int(apps.size())));
            entry.stats.profile = profiles.at(random.bounded(int(profiles.size())));
            const int longEntry = i % std::max(3, count / 100);
            entry.stats.words = longEntry < 2 ? random.bounded(1600, 3600) : random.bounded(5, 401);
            entry.stats.audioMs = entry.stats.words * 390;
            entry.kept = HistoryKeep::Text;
            if (longEntry < 2) {
                entry.kind = longEntry == 0 ? HistoryKind::File : HistoryKind::Recording;
                entry.outcome = longEntry == 0 ? HistoryOutcome::Done : HistoryOutcome::Complete;
                entry.title = QStringLiteral("Planning call %1").arg(i);
                entry.startedAt = entry.stats.finishedAt.addMSecs(-entry.stats.audioMs);
                entry.transcriptPath = files.filePath(entry.title + QStringLiteral(".txt"));
            }
            QString transcript;
            QString line;
            for (int w = 0; w < entry.stats.words; ++w) {
                if (!line.isEmpty()) {
                    line += u' ';
                }
                line += i % 5 == 0 && w % 31 == 0 ? QStringLiteral("roadmap") : words.at(random.bounded(int(words.size())));
                if (w % 23 == 22 || w + 1 == entry.stats.words) {
                    if (entry.kind == HistoryKind::Recording) {
                        transcript += transcriptLineText({w * 390, (w / 23) % 2 ? QStringLiteral("me") : QStringLiteral("them"), line});
                        transcript += u'\n';
                    } else {
                        transcript += line;
                        transcript += entry.kind == HistoryKind::File ? QStringLiteral("\n\n") : QStringLiteral(" ");
                    }
                    line.clear();
                }
            }
            if (!entry.transcriptPath.isEmpty()) {
                QFile file(entry.transcriptPath);
                const QByteArray utf8 = transcript.toUtf8();
                if (!file.open(QIODevice::WriteOnly) || file.write(utf8) != utf8.size()) {
                    return false;
                }
            }
            entry.text = transcript.trimmed();
            if (entry.kind != HistoryKind::Recording) {
                entry.rawText = *entry.text + QStringLiteral(" um");
            }
            batch.append(std::move(entry));
        }
        if (!store.addAll(batch)) {
            return false;
        }
    }
    store.syncRecordingFiles();
    return true;
}

struct SqliteProfile {
    // Resolve from Qt's driver so the handle is always passed back to the
    // SQLite library that created it. This benchmark uses the Linux plugin.
    using Callback = int (*)(unsigned, void *, void *, void *);
    using Trace = int (*)(sqlite3 *, unsigned, Callback, void *);
    static constexpr unsigned profile = 0x02; // SQLITE_TRACE_PROFILE

    bool attach(const QSqlDatabase &database)
    {
        const QVariant handle = database.driver()->handle();
        if (qstrcmp(handle.typeName(), "sqlite3*") != 0) {
            return false;
        }
        connection = *static_cast<sqlite3 *const *>(handle.constData());
        for (const QString &path : QCoreApplication::libraryPaths()) {
            trace = reinterpret_cast<Trace>(QLibrary::resolve(QDir(path).filePath(QStringLiteral("sqldrivers/libqsqlite.so")),
                                                              "sqlite3_trace_v2"));
            if (trace) {
                return trace(connection, profile, &SqliteProfile::record, this) == 0;
            }
        }
        return false;
    }

    ~SqliteProfile()
    {
        if (trace) {
            trace(connection, 0, nullptr, nullptr);
        }
    }

    static int record(unsigned, void *context, void *, void *data)
    {
        auto &self = *static_cast<SqliteProfile *>(context);
        ++self.count;
        self.ns += *static_cast<const qint64 *>(data);
        return 0;
    }

    Trace trace = nullptr;
    sqlite3 *connection = nullptr;
    int count = 0;
    qint64 ns = 0;
};

qint64 scrollRssKiB()
{
    QFile statm(QStringLiteral("/proc/self/statm"));
    if (!statm.open(QIODevice::ReadOnly)) {
        return -1;
    }
    return statm.readLine().simplified().split(' ').value(1).toLongLong() * sysconf(_SC_PAGESIZE) / 1024;
}

qint64 scrollCpuUs()
{
    rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    return qint64(usage.ru_utime.tv_sec + usage.ru_stime.tv_sec) * 1000000
           + usage.ru_utime.tv_usec + usage.ru_stime.tv_usec;
}

struct ScrollSample {
    qint64 ms = 0;
    qint64 rssKiB = 0;
    qint64 cpuUs = 0;
    int items = 0;
    int built = 0;
    int rows = 0;
    int fetches = 0;
    int created = 0;
    int queries = 0;
    qint64 sqlNs = 0;
    qsizetype frames = 0;
    qreal y = 0;
};

class ScrollRun {
public:
    ScrollRun(QQuickWindow *window, QQuickItem *view, QuickHistory *history, const SqliteProfile &sqlite)
        : window(window), history(history), sqlite(sqlite), firstQueries(sqlite.count), firstSqlNs(sqlite.ns)
    {
        elapsed.start();
        cpuStart = scrollCpuUs();
        // A fetched page arrives as rows appended to the model.
        QObject::connect(history->resultsModel(), &QAbstractItemModel::rowsInserted, &connections,
                         [this](const QModelIndex &, int first, int last) {
                             fetches += first > 0 && last + 1 == this->history->resultsModel()->count();
                         });
        // A delegate the view builds becomes a child of its content item;
        // one it reuses stays there.
        auto *content = view->property("contentItem").value<QQuickItem *>();
        childCount = int(content->childItems().size());
        QObject::connect(content, &QQuickItem::childrenChanged, &connections, [this, content] {
            const int now = int(content->childItems().size());
            created += std::max(0, now - childCount);
            childCount = now;
        });
        QObject::connect(window, &QQuickWindow::beforeRendering, &connections, [this] {
            QMutexLocker lock(&frameLock);
            beganFrame = elapsed.nsecsElapsed();
        }, Qt::DirectConnection);
        QObject::connect(window, &QQuickWindow::frameSwapped, &connections, [this] {
            QMutexLocker lock(&frameLock);
            const qint64 now = elapsed.nsecsElapsed();
            if (beganFrame >= 0) {
                frameDurations.append(now - beganFrame);
                beganFrame = -1;
            }
            if (lastFrame >= 0) {
                frameIntervals.append(now - lastFrame);
            }
            lastFrame = now;
        }, Qt::DirectConnection);
    }

    void sample(QQuickItem *view, bool force = false)
    {
        const qint64 now = elapsed.elapsed();
        if (!force && !samples.isEmpty() && now - samples.last().ms < 1000) {
            return;
        }
        ScrollSample sample;
        sample.ms = now;
        sample.rssKiB = scrollRssKiB();
        sample.cpuUs = scrollCpuUs() - cpuStart;
        sample.rows = history->resultsModel()->count();
        sample.fetches = fetches;
        sample.created = created;
        sample.queries = sqlite.count - firstQueries;
        sample.sqlNs = sqlite.ns - firstSqlNs;
        sample.y = scrollY(view);
        {
            QMutexLocker lock(&frameLock);
            sample.frames = frameDurations.size();
        }
        QList<QQuickItem *> items{window->contentItem()};
        while (!items.isEmpty()) {
            QQuickItem *item = items.takeLast();
            items += item->childItems();
            ++sample.items;
            sample.built += item->objectName().startsWith(QLatin1String("historyRow_"));
        }
        samples.append(sample);
    }

    static qreal scrollY(QQuickItem *view)
    {
        return view->property("contentY").toReal() - view->property("originY").toReal();
    }

    // The most each measure reached, and the rest as they ended.
    ScrollSample peaks() const
    {
        ScrollSample peak = samples.last();
        for (const ScrollSample &s : samples) {
            peak.rssKiB = std::max(peak.rssKiB, s.rssKiB);
            peak.items = std::max(peak.items, s.items);
            peak.built = std::max(peak.built, s.built);
        }
        return peak;
    }

    // One row per second and a total with percentiles over individual frames.
    void report(const char *phase)
    {
        qInfo().noquote() << phase
                          << "ms y rssKiB cpuMs items built created rows fetches queries sqliteMs frames";
        for (const ScrollSample &s : std::as_const(samples)) {
            qInfo().noquote() << s.ms << qRound(s.y) << s.rssKiB << s.cpuUs / 1000
                              << s.items << s.built << s.created << s.rows << s.fetches
                              << s.queries << s.sqlNs / 1e6 << s.frames;
        }
        const ScrollSample &last = samples.last();
        const auto peak = [this](auto field) {
            return std::ranges::max(samples | std::views::transform(field));
        };
        QMutexLocker lock(&frameLock);
        qInfo().noquote() << "TOTAL" << phase << "ms" << last.ms << "RSS start/peak MiB"
                          << samples.first().rssKiB / 1024.0 << peak(&ScrollSample::rssKiB) / 1024.0
                          << "CPU ms" << last.cpuUs / 1000 << "peak items/rows built"
                          << peak(&ScrollSample::items) << peak(&ScrollSample::built)
                          << "delegates created" << last.created << "loaded" << peak(&ScrollSample::rows)
                          << "fetches" << last.fetches
                          << "SQL count/ms" << last.queries << last.sqlNs / 1e6
                          << "frames" << last.frames
                          << "software frame ms p50/p95/p99/max" << percentiles(frameDurations)
                          << "swap interval ms p50/p95/p99/max" << percentiles(frameIntervals);
    }

    static QString percentiles(QList<qint64> values)
    {
        if (values.isEmpty()) {
            return QStringLiteral("-");
        }
        std::ranges::sort(values);
        QStringList result;
        for (qreal percentile : {0.5, 0.95, 0.99, 1.0}) {
            const auto at = qsizetype(std::ceil(percentile * values.size())) - 1;
            result.append(QString::number(values.at(at) / 1e6, 'f', 2));
        }
        return result.join(u'/');
    }

    QQuickWindow *window;
    QuickHistory *history;
    const SqliteProfile &sqlite;
    int firstQueries;
    qint64 firstSqlNs;
    QElapsedTimer elapsed;
    qint64 cpuStart;
    QList<ScrollSample> samples;
    int fetches = 0;
    int created = 0;
    int childCount = 0;
    QMutex frameLock;
    qint64 beganFrame = -1;
    qint64 lastFrame = -1;
    QList<qint64> frameDurations;
    QList<qint64> frameIntervals;
    QObject connections;
};

void sendScrollWheel(QQuickWindow *window, QQuickItem *view, int angle, Qt::ScrollPhase phase = Qt::NoScrollPhase)
{
    // Stay clear of row actions, menus and other controls with a wheel handler.
    const QPointF at = view->mapToScene({view->width() * 0.86, view->height() * 0.55});
    QWheelEvent event(at, window->mapToGlobal(at), {}, {0, angle}, Qt::NoButton, Qt::NoModifier, phase, false);
    QGuiApplication::sendEvent(window, &event);
}

bool atScrollEdge(QQuickItem *view, int direction)
{
    const qreal bottom = view->property("contentHeight").toReal() - view->height();
    return direction > 0 ? ScrollRun::scrollY(view) >= bottom - 1 : ScrollRun::scrollY(view) <= 1;
}

void scrollLeg(ScrollRun &run, QQuickItem *view, int direction, int ms, int notches, bool touchpad = false)
{
    QElapsedTimer leg;
    leg.start();
    int step = 0;
    while (leg.elapsed() < ms) {
        const int angle = -direction * notches * 120;
        if (!touchpad) {
            sendScrollWheel(run.window, view, angle);
        } else if (step % 12 == 0) {
            sendScrollWheel(run.window, view, 0, Qt::ScrollBegin);
        } else if (step % 12 <= 4) {
            sendScrollWheel(run.window, view, angle, Qt::ScrollUpdate);
        } else if (step % 12 == 5) {
            sendScrollWheel(run.window, view, 0, Qt::ScrollEnd);
        }
        ++step;
        QTest::qWait(25);
        run.sample(view);
        if (atScrollEdge(view, direction) && (direction < 0 || !run.history->hasMore())) {
            break;
        }
    }
}

// A long History on disk, a Vocabulary of terms, and the main window,
// 1024 by 640, open on History, with SQLite's statements counted.
struct ScrollSession {
    ApplicationController &controller;
    HistoryStore &store;
    SqliteProfile &sqlite;
    QQuickWindow *main;
    QuickNavigation *navigation;
    QuickHistory *history;
    QQuickItem *view;
};

// Opens a ScrollSession with entries in History and terms in the
// Vocabulary, runs body on it, and closes it.
void inScrollSession(int entries, int terms, const std::function<void(ScrollSession &)> &body)
{
    // ApplicationController uses AppLocalDataLocation. Give this run its
    // own disk database and take it away after the UI and store close.
    const QString appName = QCoreApplication::applicationName();
    const QDir dataParent = QFileInfo(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).absoluteDir();
    QVERIFY(dataParent.mkpath(QStringLiteral(".")));
    QTemporaryDir directory(dataParent.filePath(QStringLiteral("scroll-XXXXXX")));
    QVERIFY(directory.isValid());
    QCoreApplication::setApplicationName(QFileInfo(directory.path()).fileName());
    qputenv("SPEECHER_INSIGHTS_TODAY", "2026-11-08");
    const auto restore = qScopeGuard([&] {
        QCoreApplication::setApplicationName(appName);
        qunsetenv("SPEECHER_INSIGHTS_TODAY");
    });
    ApplicationController controller(true);
    HistoryStore &store = *controller.history();
    QVERIFY(store.isOpen());
    QVERIFY(seedScrollHistory(store, entries, QDir(directory.path())));
    QuickSettings settings(&controller);
    settings.set(QStringLiteral("historyKeeps"), QStringLiteral("text"));
    // Every settings read decodes the Vocabulary, so a read too many
    // shows in time.
    controller.settings()->edit([terms](AppSettings &draft) {
        for (int i = 0; i < terms; ++i) {
            draft.vocabulary.append(VocabularyEntry{QStringLiteral("Project term %1").arg(i, 4, 10, QLatin1Char('0'))});
        }
        return true;
    });

    const QString dbPath = QDir(directory.path()).filePath(QStringLiteral("history.sqlite3"));
    SqliteProfile sqlite;
    for (const QString &name : QSqlDatabase::connectionNames()) {
        const QSqlDatabase database = QSqlDatabase::database(name);
        if (database.databaseName() == dbPath) {
            QVERIFY(sqlite.attach(database));
            break;
        }
    }
    QVERIFY(sqlite.trace);
    TrayIcon tray(&controller);
    QuickFrontEnd ui(&controller, &tray);
    ui.showMainWindow();
    QQuickWindow *main = openWindow("Main");
    QVERIFY(main && QTest::qWaitForWindowExposed(main));
    main->resize(1024, 640);
    auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"),
                                                                            QStringLiteral("Navigation"));
    auto *history = qmlEngine(main)->singletonInstance<QuickHistory *>(QStringLiteral("Speecher.Backend"),
                                                                      QStringLiteral("History"));
    QVERIFY(navigation && history);
    navigation->go(QStringLiteral("history"));
    QQuickItem *view = nullptr;
    QTRY_VERIFY((view = findItem(main->contentItem(), QStringLiteral("pageScroll"))) && view->property("count").toInt() > 0);
    letSettle();
    QCOMPARE(history->matches(), entries);
    ScrollSession session{controller, store, sqlite, main, navigation, history, view};
    body(session);
}

// Loads History's next pages as the page asks for them, to rows rows,
// each page's time in fetchNs, then adds a dictation while they are
// loaded: queries is how many statements that ran.
void loadThenAdd(ScrollSession &s, int rows, QList<qint64> &fetchNs, int &queries)
{
    while (s.history->hasMore() && s.history->resultsModel()->count() < rows) {
        QElapsedTimer timer;
        timer.start();
        s.history->fetchMore();
        fetchNs.append(timer.nsecsElapsed());
    }
    HistoryEntry arriving;
    arriving.stats.finishedAt = QDateTime::currentDateTimeUtc();
    arriving.stats.words = 3;
    arriving.text = QStringLiteral("A new dictation");
    const int loaded = s.history->resultsModel()->count();
    const int queriesBefore = s.sqlite.count;
    QElapsedTimer arrival;
    arrival.start();
    QVERIFY(s.store.add(arriving) > 0);
    const qint64 arrivalNs = arrival.nsecsElapsed();
    queries = s.sqlite.count - queriesBefore;
    qInfo().noquote() << "TOTAL History fetchMore to" << s.history->resultsModel()->count()
                      << "rows ms p50/p95/p99/max" << ScrollRun::percentiles(fetchNs)
                      << "| new entry with" << loaded << "loaded: ms" << arrivalNs / 1e6 << "queries" << queries;
}
#endif

} // namespace

class QuickScrollTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase()
    {
        // Frames without a GPU, so a shown window really renders one.
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
        // The UI's own fonts, which only the app carries, so text measures
        // as the app draws it.
        QDirIterator fonts(QStringLiteral(SPEECHER_SOURCE_DIR "/src/frontend/quick/assets"), {QStringLiteral("*.ttf")}, QDir::Files,
                           QDirIterator::Subdirectories);
        while (fonts.hasNext()) {
            QVERIFY(QFontDatabase::addApplicationFont(fonts.next()) >= 0);
        }
    }

    void init()
    {
        SettingsStore settings;
        settings.raw().clear();
        // QuickFrontEnd logs every warning the engine reports as "QML: …".
        QTest::failOnWarning(QRegularExpression(QStringLiteral("^QML:")));
    }

    // A short scroll through History that fails if its rows stop being
    // reused, build more than they show, grow memory per row loaded, fetch
    // a page more than once or read settings for every row, or a new entry
    // reads History's totals for every binding.
    void historyScrollStaysCheap()
    {
#ifndef Q_OS_LINUX
        QSKIP("The scroll guard uses Linux process and SQLite profiling.");
#else
        inScrollSession(3000, 500, [](ScrollSession &s) {
            ScrollRun run(s.main, s.view, s.history, s.sqlite);
            run.sample(s.view, true);
            const ScrollSample start = run.samples.first();
            scrollLeg(run, s.view, 1, 6000, 13);
            QVERIFY2(ScrollRun::scrollY(s.view) > 400, "Wheel events did not scroll History");
            run.sample(s.view, true);
            run.report("History guard");
            // Bounds several times what History measured once its rows were
            // reused, built only what they show and read settings once a
            // page.
            const ScrollSample reached = run.peaks();
            const int loadedRows = reached.rows - start.rows;
            QVERIFY2(loadedRows >= 500, qPrintable(QString::number(loadedRows)));
            QVERIFY2(reached.created <= 150, qPrintable(QString::number(reached.created)));
            QVERIFY2(reached.built <= 120, qPrintable(QString::number(reached.built)));
            QVERIFY2(reached.items <= 15000, qPrintable(QString::number(reached.items)));
            const qint64 kibPerThousandRows = (reached.rssKiB - start.rssKiB) * 1000 / loadedRows;
            QVERIFY2(kibPerThousandRows <= 40 * 1024, qPrintable(QString::number(kibPerThousandRows)));
            QVERIFY2(reached.fetches <= loadedRows / QuickHistory::pageSize + 1, qPrintable(QString::number(reached.fetches)));

            QList<qint64> fetchNs;
            int queries = 0;
            loadThenAdd(s, 1500, fetchNs, queries);
            std::ranges::sort(fetchNs);
            QVERIFY2(fetchNs.value(fetchNs.size() / 2) < 200'000'000, qPrintable(ScrollRun::percentiles(fetchNs)));
            QVERIFY2(queries <= 12, qPrintable(QString::number(queries)));
        });
#endif
    }

    // With a long Vocabulary, opening a page reads the settings a few
    // times, not once for every binding that shows one, since each read
    // decodes all of them; and Vocabulary builds only the rows near the view.
    void pagesStayCheapWithALongVocabulary()
    {
        ApplicationController controller(true);
        QVERIFY(controller.settings()->edit([](AppSettings &draft) {
            draft.vocabulary.clear();
            for (int i = 0; i < 2000; ++i) {
                draft.vocabulary.append(VocabularyEntry{QStringLiteral("Project term %1").arg(i, 4, 10, QLatin1Char('0'))});
            }
            return true;
        }));
        // Writing and Models probe the hardware once. The answer saves the
        // suggested model, which every page's backend then reads: about 19
        // reads, counted against whichever page is open when it lands. Metal
        // takes about 45 s to answer on a macOS runner, so the answer is known
        // here and the probe never runs.
        HardwareProfile hardware;
        hardware.systemRamBytes = hardware.availableRamBytes = 16ULL << 30;
        LocalSetupTestAccess::setHardware(*controller.localSetup(), hardware);
        TrayIcon tray(&controller);
        QuickFrontEnd ui(&controller, &tray);
        ui.showMainWindow();
        QQuickWindow *main = openWindow("Main");
        QVERIFY(main && QTest::qWaitForWindowExposed(main));
        auto *navigation = qmlEngine(main)->singletonInstance<QuickNavigation *>(QStringLiteral("Speecher.Backend"),
                                                                                QStringLiteral("Navigation"));
        QVERIFY(navigation);
        const auto count = [main](const QString &prefix) {
            int found = 0;
            int items = 0;
            for (QList<QQuickItem *> walk{main->contentItem()}; !walk.isEmpty(); ++items) {
                QQuickItem *item = walk.takeLast();
                walk += item->childItems();
                found += item->objectName().startsWith(prefix);
            }
            return std::pair{found, items};
        };
        const auto open = [&](const QString &page) {
            navigation->go(page);
            QTRY_COMPARE(count(QStringLiteral("pageScroll")).first, 1);
            letSettle();
        };
        // Every stored setting by key, to name what a save changed.
        const auto stored = [&controller] {
            QSettings &file = controller.settings()->raw();
            QMap<QString, QVariant> values;
            for (const QString &key : file.allKeys()) {
                values.insert(key, file.value(key));
            }
            return values;
        };
        for (const char *name : {"home", "history", "writing", "models", "vocabulary"}) {
            const QString page = QString::fromLatin1(name);
            open(page == u"home" ? QStringLiteral("writing") : QStringLiteral("home"));
            const quint64 before = controller.settings()->snapshotsRead();
            const QMap<QString, QVariant> storedBefore = stored();
            QSignalSpy saves(controller.settings(), &SettingsStore::snapshotApplied);
            // The reads by the time the first frame with the page in it starts.
            std::optional<quint64> byFirstFrame;
            const QMetaObject::Connection firstFrame = connect(main, &QQuickWindow::afterAnimating, this, [&] {
                if (!byFirstFrame && count(QStringLiteral("pageScroll")).first == 1) {
                    byFirstFrame = controller.settings()->snapshotsRead() - before;
                }
            });
            open(page);
            disconnect(firstFrame);
            const quint64 reads = controller.settings()->snapshotsRead() - before;
            const QMap<QString, QVariant> storedAfter = stored();
            QStringList changedGroups;
            QSet<QString> keys(storedBefore.keyBegin(), storedBefore.keyEnd());
            keys.unite(QSet<QString>(storedAfter.keyBegin(), storedAfter.keyEnd()));
            for (const QString &key : std::as_const(keys)) {
                const QString group = key.section(u'/', 0, 0);
                if (storedBefore.value(key) != storedAfter.value(key) && !changedGroups.contains(group)) {
                    changedGroups.append(group);
                }
            }
            // On Linux Models measured 7 and the others none. The message
            // says when the reads came and whether anything saved, for a
            // count only a macOS or Windows runner reaches.
            QVERIFY2(reads <= 20,
                     qPrintable(QStringLiteral("%1: %2 reads, %3 by its first frame and the rest while it settled; "
                                               "%4 saves, changing [%5]")
                                    .arg(page)
                                    .arg(reads)
                                    .arg(byFirstFrame ? QString::number(*byFirstFrame) : QStringLiteral("no frame"))
                                    .arg(saves.count())
                                    .arg(changedGroups.join(u", "))));
        }
        // The benchmark measured 22 rows and 4,800 items in a 640 px view.
        const auto [rows, items] = count(QStringLiteral("vocab:"));
        QVERIFY2(rows > 0 && rows <= 100, qPrintable(QString::number(rows)));
        QVERIFY2(items <= 15000, qPrintable(QString::number(items)));
    }

    // The long benchmark, which prints its timings: History scrolled, then
    // searched, then with an entry open, a minute each way; History's
    // pages loaded and a new entry; each page opening; the other pages
    // scrolled; and keys typed in Vocabulary's search.
    // SPEECHER_SCROLL_BENCH=history stops after History, =switch only times
    // opening pages, and =pages only scrolls the other pages. _ENTRIES,
    // _VOCABULARY and _NOTCHES set the entries and terms it seeds and the
    // wheel notches per event.
    void scrollBenchmark()
    {
#ifndef Q_OS_LINUX
        QSKIP("The scroll benchmark uses Linux process and SQLite profiling.");
#else
        if (!qEnvironmentVariableIsSet("SPEECHER_SCROLL_BENCH")) {
            QSKIP("Set SPEECHER_SCROLL_BENCH=1 to run the scroll benchmark.");
        }
        const int requested = qEnvironmentVariableIntValue("SPEECHER_SCROLL_BENCH_ENTRIES");
        const int entries = requested > 0 ? requested : 20000;
        const int terms = qEnvironmentVariableIsSet("SPEECHER_SCROLL_BENCH_VOCABULARY")
                              ? qEnvironmentVariableIntValue("SPEECHER_SCROLL_BENCH_VOCABULARY")
                              : 2000;
        inScrollSession(entries, terms, [entries](ScrollSession &s) { benchmark(s, entries); });
#endif
    }

private:
#ifdef Q_OS_LINUX
    static void benchmark(ScrollSession &s, int entries)
    {
        QQuickWindow *main = s.main;
        QuickNavigation *navigation = s.navigation;
        QuickHistory *history = s.history;
        QQuickItem *view = s.view;
        // Wheel notches per event, an event every 25 ms: 13 spins the wheel
        // far faster than a hand can, which loads the most pages.
        const int notches = qEnvironmentVariableIsSet("SPEECHER_SCROLL_BENCH_NOTCHES")
                                ? qEnvironmentVariableIntValue("SPEECHER_SCROLL_BENCH_NOTCHES")
                                : 13;
        // History scrolled down for a minute and back, after opening a
        // dictation's row partway down if openRow.
        const auto scrollHistory = [&](const char *name, bool openRow) {
            ScrollRun run(main, view, history, s.sqlite);
            run.sample(view, true);
            if (openRow) {
                scrollLeg(run, view, 1, 7000, 5, true);
                QQuickItem *row = nullptr;
                QList<QQuickItem *> items{view};
                while (!items.isEmpty() && !row) {
                    QQuickItem *item = items.takeLast();
                    items += item->childItems();
                    if (item->objectName().startsWith(QLatin1String("historyRow_"))) {
                        const qreal y = item->mapToItem(view, {0, item->height() / 2}).y();
                        if (y > 100 && y < view->height() - 100) {
                            const qint64 id = item->objectName().sliced(11).toLongLong();
                            const int index = history->resultsModel()->indexOf(id);
                            if (index >= 0 && history->results().at(index).toMap().value(QStringLiteral("kind")).toString() == u"dictation") {
                                row = item;
                            }
                        }
                    }
                }
                QVERIFY(row);
                const qint64 id = row->objectName().sliced(11).toLongLong();
                const QPointF at = row->mapToScene({row->width() * 0.4, row->height() * 0.5});
                QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, at.toPoint());
                QQuickItem *page = view->parentItem();
                QVERIFY(page);
                QTRY_COMPARE(page->property("openId").toLongLong(), id);
            }
            scrollLeg(run, view, 1, 60000 - (openRow ? 7000 : 0), notches);
            QVERIFY2(ScrollRun::scrollY(view) > 400, "Wheel events did not scroll History");
            scrollLeg(run, view, -1, 60000, notches);
            run.sample(view, true);
            run.report(name);
        };

        const QString mode = qEnvironmentVariable("SPEECHER_SCROLL_BENCH");
        if (mode != u"pages" && mode != u"switch") {
            scrollHistory("History", false);
            if (QTest::currentTestFailed()) {
                return;
            }
            QList<qint64> fetchNs;
            int queries = 0;
            loadThenAdd(s, 5000, fetchNs, queries);
            if (mode == u"history") {
                return;
            }
            QQuickItem *search = findItem(main->contentItem(), QStringLiteral("historySearch"));
            QVERIFY(search);
            search->forceActiveFocus();
            for (const char key : QByteArray("roadmap")) {
                QTest::keyClick(main, key);
            }
            QTRY_COMPARE(history->query().value(QStringLiteral("text")).toString(), QStringLiteral("roadmap"));
            QTRY_VERIFY(!history->searching() && history->matches() > 0 && history->matches() < entries);
            scrollHistory("History search", false);
            if (QTest::currentTestFailed()) {
                return;
            }

            search->forceActiveFocus();
            QTest::keyClick(main, Qt::Key_A, Qt::ControlModifier);
            QTest::keyClick(main, Qt::Key_Backspace);
            QTRY_VERIFY(!history->searching() && history->matches() == entries);
            scrollHistory("History open row", true);
            if (QTest::currentTestFailed()) {
                return;
            }
        }

        // Each page, a Models service's panel and the Settings dialog
        // opening, three times: the time inside the call that opens it
        // (building the page), to the next frame, and until it is done
        // (the page it left is gone, the panel or dialog has shown).
        if (mode != u"pages") {
            qint64 swapped = 0;
            QElapsedTimer clock;
            clock.start();
            QObject frames;
            QObject::connect(main, &QQuickWindow::frameSwapped, &frames, [&] { swapped = clock.nsecsElapsed(); },
                             Qt::DirectConnection);
            const auto alone = [&] { return scrollViews(main).size() == 1; };
            const auto goSettled = [&](const QString &page) {
                navigation->go(page);
                QVERIFY(QTest::qWaitFor(alone, 5000));
                letSettle();
            };
            const auto timeOpening = [&](const QString &name, const std::function<void()> &prepare,
                                         const std::function<void()> &open, const std::function<bool()> &done) {
                QList<qint64> call, frame, settled, cpu, reads;
                for (int round = 0; round < 3; ++round) {
                    prepare();
                    const quint64 readsBefore = s.controller.settings()->snapshotsRead();
                    const qint64 cpuStart = scrollCpuUs();
                    const qint64 start = clock.nsecsElapsed();
                    open();
                    call.append(clock.nsecsElapsed() - start);
                    QVERIFY(QTest::qWaitFor([&] { return swapped > start + call.last(); }, 10000));
                    frame.append(swapped - start);
                    QVERIFY2(QTest::qWaitFor(done, 10000), qPrintable(name));
                    settled.append(clock.nsecsElapsed() - start);
                    cpu.append((scrollCpuUs() - cpuStart) * 1000);
                    reads.append(qint64(s.controller.settings()->snapshotsRead() - readsBefore) * 1'000'000);
                }
                qInfo().noquote() << "TOTAL open" << name << "ms p50/max: in call" << ScrollRun::percentiles(call).section(u'/', 0, 0)
                                  << ScrollRun::percentiles(call).section(u'/', 3) << "first frame"
                                  << ScrollRun::percentiles(frame).section(u'/', 0, 0) << ScrollRun::percentiles(frame).section(u'/', 3)
                                  << "done" << ScrollRun::percentiles(settled).section(u'/', 0, 0)
                                  << ScrollRun::percentiles(settled).section(u'/', 3) << "CPU"
                                  << ScrollRun::percentiles(cpu).section(u'/', 0, 0) << "settings reads"
                                  << ScrollRun::percentiles(reads).section(u'/', 3).toDouble();
            };
            for (const char *name : {"home", "history", "writing", "models", "vocabulary"}) {
                // From another page each time.
                const QString page = QString::fromLatin1(name);
                timeOpening(page, [&] { goSettled(page == u"home" ? QStringLiteral("writing") : QStringLiteral("home")); },
                            [&] { navigation->go(page); }, alone);
                if (QTest::currentTestFailed()) {
                    return;
                }
            }
            timeOpening(QStringLiteral("models service panel"), [&] { goSettled(QStringLiteral("home")); goSettled(QStringLiteral("models")); },
                        [&] { navigation->goToRow(QStringLiteral("models"), QStringLiteral("service:claude")); },
                        [&] {
                            QQuickItem *panel = findItem(main->contentItem(), QStringLiteral("servicePanel"));
                            return panel && panel->property("shown").toBool();
                        });
            const auto dialogShown = [&] {
                QQuickItem *dialog = findItem(main->contentItem(), QStringLiteral("settingsDialog"));
                return dialog && dialog->isVisible() && dialog->opacity() == 1;
            };
            timeOpening(QStringLiteral("settings dialog"),
                        [&] {
                            navigation->closeDialog();
                            QVERIFY(QTest::qWaitFor([&] {
                                QQuickItem *dialog = findItem(main->contentItem(), QStringLiteral("settingsDialog"));
                                return !dialog || !dialog->isVisible();
                            }, 5000));
                            goSettled(QStringLiteral("home"));
                        },
                        [&] { navigation->openSettings(); }, dialogShown);
            navigation->closeDialog();
        }
        if (mode == u"switch") {
            return;
        }

        for (const char *name : {"home", "writing", "models", "vocabulary"}) {
            navigation->go(QString::fromLatin1(name));
            // The page left behind keeps its scroll view until its
            // transition ends; take the new page's only once it is alone.
            QTRY_COMPARE(scrollViews(main).size(), 1);
            letSettle();
            view = scrollViews(main).value(0);
            QVERIFY(view);
            QVERIFY2(view->property("contentHeight").toReal() > view->height(), name);
            ScrollRun run(main, view, history, s.sqlite);
            run.sample(view, true);
            int direction = 1;
            while (run.elapsed.elapsed() < 20000) {
                sendScrollWheel(main, view, -direction * 3 * 120);
                QTest::qWait(25);
                run.sample(view);
                if (atScrollEdge(view, direction)) {
                    direction = -direction;
                }
            }
            run.sample(view, true);
            run.report(name);
        }

        // Typing in Vocabulary's search, which filters every entry again on
        // each key: each key's time to the next frame. The search is clicked
        // at the top of the page with the list at rest, as each key's time
        // depends on the rows in view, and frames a moving list draws anyway
        // come sooner than the key's own.
        for (int i = 0; i < 4000 && !atScrollEdge(view, -1); ++i) {
            sendScrollWheel(main, view, 13 * 120);
            QTest::qWait(25);
        }
        QTRY_VERIFY(atScrollEdge(view, -1) && !view->property("moving").toBool());
        letSettle();
        QQuickItem *search = findItem(main->contentItem(), QStringLiteral("vocabularySearch"));
        QVERIFY(search);
        QTest::mouseClick(main, Qt::LeftButton, Qt::NoModifier, search->mapToScene(search->boundingRect().center()).toPoint());
        QTRY_VERIFY(main->activeFocusItem() == search || search->isAncestorOf(main->activeFocusItem()));
        qint64 swapped = 0;
        QElapsedTimer clock;
        clock.start();
        QObject frames;
        QObject::connect(main, &QQuickWindow::frameSwapped, &frames, [&] { swapped = clock.nsecsElapsed(); },
                         Qt::DirectConnection);
        QList<qint64> keys;
        for (const char key : QByteArray("term 19")) {
            const qint64 start = clock.nsecsElapsed();
            QTest::keyClick(main, key);
            QVERIFY(QTest::qWaitFor([&] { return swapped > start; }, 10000));
            keys.append(swapped - start);
            QTest::qWait(100);
        }
        qInfo().noquote() << "TOTAL vocabulary search key to frame ms p50/p95/p99/max" << ScrollRun::percentiles(keys);
    }
#endif
};

int runQuickScrollTests(int argc, char **argv)
{
    QuickScrollTests suite;
    return runTestSuite(&suite, argc, argv);
}

#include "test_quick_scroll.moc"
