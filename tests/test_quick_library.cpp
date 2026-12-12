#include "common/test_suites.h"
#include "common/vocabulary_entries.h"
#include "common/apps_fixtures.h"
#include "common/test_system_singletons.h"

#include "app/ApplicationController.h"
#include "core/RefinementRules.h"
#include "core/SettingsStore.h"
#include "frontend/quick/host/QuickLibrary.h"
#include "frontend/quick/host/QuickModels.h"
#include "frontend/quick/host/QuickNavigation.h"
#include "frontend/quick/host/QuickSettings.h"
#include "frontend/quick/host/QuickTranscription.h"

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QUrl>

#include <algorithm>
#include <memory>

using namespace speecher;

namespace {

QVariantMap profileItem(const QString &id, const QString &name)
{
    return {{QStringLiteral("id"), id}, {QStringLiteral("name"), name}, {QStringLiteral("cleanup"), QStringLiteral("balanced")},
            {QStringLiteral("tone"), QStringLiteral("none")}};
}

QString writeFile(const QTemporaryDir &dir, const char *name, const QByteArray &contents)
{
    const QString path = dir.filePath(QLatin1String(name));
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(contents) != contents.size()) {
        qFatal("could not write %s", qPrintable(path));
    }
    return path;
}

// What add and update return when they save.
const QString saved;

VocabularyEntry termEntry(const QString &term, const QString &context = {})
{
    VocabularyEntry entry{term};
    entry.context = context;
    return entry;
}

// The id of the entry the page lists with this term or phrase.
QString idOf(const QuickLibrary &library, const QString &term)
{
    for (const QVariant &record : library.vocabulary()) {
        if (record.toMap().value(QStringLiteral("term")).toString() == term) {
            return record.toMap().value(QStringLiteral("id")).toString();
        }
    }
    return {};
}

const VocabularyEntry *findTerm(const QList<VocabularyEntry> &terms, const QString &term)
{
    const auto found = std::find_if(terms.cbegin(), terms.cend(), [&term](const VocabularyEntry &entry) { return entry.term == term; });
    return found == terms.cend() ? nullptr : &*found;
}

} // namespace

// The UI's LibraryLists: the profiles, tones, levels, vocabulary and app
// matches, read from and saved through the daemon's store, as another store
// (the CLI's) reads them.
class QuickLibraryTests : public QObject {
    Q_OBJECT

private slots:
    void init()
    {
        SettingsStore().raw().clear();
        failOnUnexpectedWarnings();
    }

    void addedProfilesFollowTheBuiltInsAndNeedAFreeName()
    {
        ApplicationController controller(true);
        QuickLibrary library(&controller);
        QCOMPARE(library.profiles().size(), 5);
        QCOMPARE(library.profiles().first().toMap().value(QStringLiteral("name")).toString(), QStringLiteral("Work"));

        const QString id = library.newId(QStringLiteral("custom_profile"));
        QCOMPARE(library.add(QStringLiteral("profiles"), profileItem(id, QStringLiteral("Spanish replies"))), saved);
        QCOMPARE(library.update(QStringLiteral("profiles"), id, {{QStringLiteral("language"), QStringLiteral(" Spanish ")}}), saved);

        const WritingProfileSettings stored = writingProfileSettingsFor(SettingsStore().dictationSnapshot().refinement.writingProfiles, id);
        QCOMPARE(stored.name, QStringLiteral("Spanish replies"));
        QCOMPARE(stored.outputLanguage, QStringLiteral("Spanish"));
        const QVariantMap shown = library.profiles().last().toMap();
        QCOMPARE(shown.value(QStringLiteral("id")).toString(), id);
        QVERIFY(!shown.value(QStringLiteral("builtIn")).toBool());
        QCOMPARE(SettingsStore().dictationSnapshot().refinement.writingProfiles.size(), 6);
    }

    void profilesShowTheirStoredAndResolvedCleanupLevels()
    {
        ApplicationController controller(true);
        QVERIFY(controller.settings()->edit([](AppSettings &draft) {
            draft.refinement.cleanupLevel = QStringLiteral("strong_polish");
            return true;
        }));
        QuickLibrary library(&controller);
        const QString cleanup = QStringLiteral("cleanup");
        const QString level = QStringLiteral("cleanupLevel");
        const QString profiles = QStringLiteral("profiles");
        const QString headings = QStringLiteral("headings");
        const auto work = [&library] { return library.profiles().first().toMap(); };

        QCOMPARE(work().value(cleanup).toString(), QString());
        QCOMPARE(work().value(level).toString(), QStringLiteral("strong_polish"));
        QVERIFY(work().value(QStringLiteral("rules")).toMap().value(headings).toBool());

        QCOMPARE(library.update(profiles, WritingProfile::Work, {{cleanup, QStringLiteral("light_cleanup")}}), saved);
        QCOMPARE(work().value(cleanup).toString(), QStringLiteral("light_cleanup"));
        QCOMPARE(work().value(level).toString(), QStringLiteral("light_cleanup"));
        QVERIFY(!work().value(QStringLiteral("rules")).toMap().value(headings).toBool());

        QCOMPARE(library.update(profiles, WritingProfile::Work, {{cleanup, QString()}}), saved);
        QCOMPARE(work().value(cleanup).toString(), QString());
        QCOMPARE(work().value(level).toString(), QStringLiteral("strong_polish"));
    }

    // A profile's own speech service shows as skipped while a dictation with
    // the profile passes it over, as core's resolver does: here Claude
    // Voice, which can't listen for Afrikaans, while ChatGPT can.
    void aProfileSaysWhenADictationSkipsItsSpeechService()
    {
        ApplicationController controller(true);
        controller.settings()->edit([](AppSettings &draft) {
            draft.speech.services.order = {QStringLiteral("codex")};
            draft.speech.language = QStringLiteral("af");
            for (WritingProfileSettings &profile : draft.refinement.writingProfiles) {
                if (profile.profile == WritingProfile::Work) {
                    profile.speechFirst = ServiceChoice{QStringLiteral("claude")};
                }
            }
            return true;
        });
        QuickLibrary library(&controller);
        const auto skipped = [&library](const QString &id) {
            for (const QVariant &profile : library.profiles()) {
                if (profile.toMap().value(QStringLiteral("id")).toString() == id) {
                    return profile.toMap().value(QStringLiteral("speechSkipped")).toString();
                }
            }
            return QStringLiteral("(no profile)");
        };
        QCOMPARE(skipped(WritingProfile::Work), QStringLiteral("language"));
        QCOMPARE(skipped(WritingProfile::Email), QString());

        controller.settings()->edit([](AppSettings &draft) {
            draft.speech.language = QStringLiteral("en");
            return true;
        });
        QTRY_COMPARE(skipped(WritingProfile::Work), QString());
    }

    // A form's save is refused with the reason it shows.
    void eachRefusalSaysWhy()
    {
        ApplicationController controller(true);
        QuickLibrary library(&controller);
        const QString profiles = QStringLiteral("profiles");
        const QString id = library.newId(QStringLiteral("custom_profile"));
        QCOMPARE(library.add(profiles, profileItem(id, QStringLiteral("Notes"))), saved);
        QCOMPARE(library.add(profiles, profileItem(library.newId(QStringLiteral("custom_profile")), QStringLiteral(" notes "))),
                 QStringLiteral("taken"));
        QCOMPARE(library.update(profiles, id, {{QStringLiteral("name"), QStringLiteral("work")}}), QStringLiteral("taken"));
        QCOMPARE(library.update(profiles, id, {{QStringLiteral("name"), QStringLiteral("  ")}}), QStringLiteral("blank"));
        QCOMPARE(library.update(profiles, WritingProfile::Work, {{QStringLiteral("name"), QStringLiteral("Job")}}),
                 QStringLiteral("builtIn"));
        QCOMPARE(library.update(profiles, id, {{QStringLiteral("tone"), QStringLiteral("custom_tone_gone")}}),
                 QStringLiteral("missing"));
        QCOMPARE(library.update(profiles, QStringLiteral("custom_profile_gone"), {{QStringLiteral("language"), QString()}}),
                 QStringLiteral("missing"));

        const QString vocabulary = QStringLiteral("vocabulary");
        QCOMPARE(library.add(vocabulary, {{QStringLiteral("term"), QStringLiteral("sign off")},
                                          {QStringLiteral("replacement"), QStringLiteral("Thanks")}}),
                 saved);
        QCOMPARE(library.add(vocabulary, {{QStringLiteral("term"), QStringLiteral("Sign-off!")},
                                          {QStringLiteral("replacement"), QStringLiteral("Bye")}}),
                 QStringLiteral("taken"));
        // The same phrase under other limits is another entry.
        QCOMPARE(library.add(vocabulary, {{QStringLiteral("term"), QStringLiteral("Sign-off!")},
                                          {QStringLiteral("replacement"), QStringLiteral("Bye")},
                                          {QStringLiteral("profiles"), QStringList{WritingProfile::Personal}}}),
                 saved);
        QCOMPARE(library.add(vocabulary, {{QStringLiteral("term"), QStringLiteral("?!")},
                                          {QStringLiteral("replacement"), QStringLiteral("Bye")}}),
                 QStringLiteral("blank"));
        QCOMPARE(library.add(vocabulary, {{QStringLiteral("term"), QStringLiteral("sign off")},
                                          {QStringLiteral("apps"), QStringList{QStringLiteral("app:gone")}}}),
                 QStringLiteral("missing"));
        QCOMPARE(library.add(vocabulary, {{QStringLiteral("term"), QStringLiteral(" ")}}), QStringLiteral("blank"));

        // A field no record has is the page's mistake, not the person's.
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("^Library\\.update\\(vocabulary\\)")));
        QCOMPARE(library.update(vocabulary, idOf(library, QStringLiteral("sign off")), {{QStringLiteral("uses"), 99}}),
                 QStringLiteral("invalid"));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("^Library\\.remove\\(profiles\\)")));
        QCOMPARE(library.remove(QStringLiteral("profiles"), QStringLiteral("work")), -1);
        QCOMPARE(SettingsStore().dictationSnapshot().refinement.writingProfiles.size(), 6);
        QCOMPARE(test::replacementEntries(SettingsStore().dictationSnapshot().vocabulary).size(), 2);
    }

    // A profile's rule switches save with it, each kept only where it
    // differs from its level's default. A refused switch saves none of the
    // add or update, so no half-made profile is left.
    void aProfileTakesItsRuleSwitchesInTheSameSave()
    {
        ApplicationController controller(true);
        QuickLibrary library(&controller);
        const QString profiles = QStringLiteral("profiles");
        const QString rules = QStringLiteral("rules");
        const QString fillers = QStringLiteral("fillers");
        const QString lowercase = QStringLiteral("lowercase");
        // Sorts after the others, so it is refused after they switch.
        const QString gone = QStringLiteral("vanished");
        const auto rulesOf = [](const QString &id) {
            return writingProfileSettingsFor(SettingsStore().dictationSnapshot().refinement.writingProfiles, id).rules;
        };

        const QString id = library.newId(QStringLiteral("custom_profile"));
        QVariantMap item = profileItem(id, QStringLiteral("Notes"));
        item.insert(rules, QVariantMap{{fillers, true}, {lowercase, true}});
        QCOMPARE(library.add(profiles, item), saved);
        QCOMPARE(rulesOf(id), (QMap<QString, bool>{{lowercase, true}}));
        QCOMPARE(library.update(profiles, id, {{rules, QVariantMap{{fillers, false}, {lowercase, false}}}}), saved);
        QCOMPARE(rulesOf(id), (QMap<QString, bool>{{fillers, false}}));

        QCOMPARE(library.update(profiles, id, {{QStringLiteral("tone"), QStringLiteral("formal")},
                                               {rules, QVariantMap{{lowercase, true}, {gone, true}}}}),
                 QStringLiteral("missing"));
        const WritingProfileSettings kept = writingProfileSettingsFor(SettingsStore().dictationSnapshot().refinement.writingProfiles, id);
        QCOMPARE(kept.tone, QStringLiteral("none"));
        QCOMPARE(kept.rules, (QMap<QString, bool>{{fillers, false}}));
        QVariantMap refused = profileItem(library.newId(QStringLiteral("custom_profile")), QStringLiteral("Drafts"));
        refused.insert(rules, QVariantMap{{fillers, false}, {gone, true}});
        QCOMPARE(library.add(profiles, refused), QStringLiteral("missing"));
        QCOMPARE(SettingsStore().dictationSnapshot().refinement.writingProfiles.size(), 6);
    }

    // Removing a profile leaves the Apps and Other apps that picked it
    // following their wider place.
    void removingAProfileResetsTheAppsThatPickedIt()
    {
        ApplicationController controller(true);
        QuickLibrary library(&controller);
        const QString id = library.newId(QStringLiteral("custom_profile"));
        QCOMPARE(library.add(QStringLiteral("profiles"), profileItem(id, QStringLiteral("Notes"))), saved);
        controller.settings()->edit([&id](AppSettings &draft) {
            draft.apps.apps = {test::textApp(QStringLiteral("obsidian"), std::nullopt, id)};
            test::setOtherAppsProfile(draft.apps, id);
            return true;
        });
        QCOMPARE(fallbackWritingProfile(SettingsStore().dictationSnapshot().apps), id);

        library.removeProfile(id);
        QCOMPARE(fallbackWritingProfile(SettingsStore().dictationSnapshot().apps), WritingProfile::Other);
        QCOMPARE(SettingsStore().dictationSnapshot().apps.apps.first().writingProfile, std::nullopt);
        QCOMPARE(library.profiles().size(), 5);
    }

    // Transcribe keeps a profile only while the Library offers it: deleting
    // one here gives way to Other apps' there, as it would for dictation.
    void transcribeGivesUpWhatTheLibraryDeletes()
    {
        ApplicationController controller(true);
        QuickLibrary library(&controller);
        QuickTranscription transcription(&controller);
        const QString profile = library.newId(QStringLiteral("custom_profile"));
        QCOMPARE(library.add(QStringLiteral("profiles"), profileItem(profile, QStringLiteral("Notes"))), saved);
        transcription.setOption(QStringLiteral("profile"), profile);
        const auto option = [&transcription](const char *id) {
            return transcription.options().value(QLatin1String(id)).toString();
        };
        const auto planned = [&transcription](const char *id) {
            return transcription.plan().value(QLatin1String(id)).toString();
        };
        QCOMPARE(option("profile"), profile);

        library.removeProfile(profile);
        QCOMPARE(option("profile"), QString());
        QCOMPARE(planned("profile"), WritingProfile::Other);
    }

    void editingATermKeepsWhatTheListDoesNotShow()
    {
        {
            SettingsStore store;
            VocabularyEntry learned{QStringLiteral("Ngozi"), QStringLiteral("learned")};
            learned.frequency = 17;
            learned.lastUsedMs = 1700000000000;
            store.edit([&](AppSettings &draft) { draft.vocabulary = {learned}; return true; });
        }
        ApplicationController controller(true);
        QuickLibrary library(&controller);
        QCOMPARE(library.vocabulary().first().toMap().value(QStringLiteral("uses")).toInt(), 17);
        const QString ngozi = idOf(library, QStringLiteral("Ngozi"));

        QCOMPARE(library.update(QStringLiteral("vocabulary"), ngozi,
                                {{QStringLiteral("keyTerm"), false}, {QStringLiteral("context"), QStringLiteral("A name.")},
                                 {QStringLiteral("profiles"), QStringList{QStringLiteral("work"), QStringLiteral("gone")}}}),
                 saved);
        const VocabularyEntry stored = SettingsStore().dictationSnapshot().vocabulary.first();
        QCOMPARE(stored.frequency, 17);
        QCOMPARE(stored.lastUsedMs, qint64(1700000000000));
        QCOMPARE(stored.source, QStringLiteral("learned"));
        QVERIFY(!stored.keyTerm);
        QCOMPARE(stored.context, QStringLiteral("A name."));
        QCOMPARE(stored.profiles, QStringList{QStringLiteral("work")});
        QCOMPARE(library.add(QStringLiteral("vocabulary"), {{QStringLiteral("term"), QStringLiteral(" ngozi ")}}),
                 QStringLiteral("taken"));

        const int undo = library.remove(QStringLiteral("vocabulary"), ngozi);
        QVERIFY(SettingsStore().dictationSnapshot().vocabulary.isEmpty());
        QCOMPARE(library.remove(QStringLiteral("vocabulary"), ngozi), -1);
        library.undo(undo);
        QCOMPARE(SettingsStore().dictationSnapshot().vocabulary.first().frequency, 17);
    }

    // A form names the entry it opened on. Dictation counting a use reorders
    // the list meanwhile, and the save still changes that entry alone.
    void anEditAfterDictationReordersChangesOnlyItsTerm()
    {
        SettingsStore().edit([](AppSettings &draft) {
            draft.vocabulary = {termEntry(QStringLiteral("Alpha")), termEntry(QStringLiteral("Zulu"))};
            return true;
        });
        ApplicationController controller(true);
        QuickLibrary library(&controller);
        QCOMPARE(library.vocabulary().first().toMap().value(QStringLiteral("term")).toString(), QStringLiteral("Alpha"));
        const QString alpha = idOf(library, QStringLiteral("Alpha"));

        QVERIFY(controller.settings()->recordVocabularyUsage(QStringLiteral("ship it to Zulu")));
        QCOMPARE(library.vocabulary().first().toMap().value(QStringLiteral("term")).toString(), QStringLiteral("Zulu"));

        QCOMPARE(library.update(QStringLiteral("vocabulary"), alpha,
                                {{QStringLiteral("term"), QStringLiteral("Alpha")}, {QStringLiteral("context"), QStringLiteral("The first.")}}),
                 saved);
        const QList<VocabularyEntry> stored = SettingsStore().dictationSnapshot().vocabulary;
        QCOMPARE(stored.size(), 2);
        QCOMPARE(findTerm(stored, QStringLiteral("Alpha"))->context, QStringLiteral("The first."));
        QVERIFY(findTerm(stored, QStringLiteral("Zulu")));
        QCOMPARE(findTerm(stored, QStringLiteral("Zulu"))->context, QString());
        QCOMPARE(findTerm(stored, QStringLiteral("Zulu"))->frequency, 1);

        // One deleted while its form was open is gone, not another's.
        QVERIFY(library.remove(QStringLiteral("vocabulary"), alpha) >= 0);
        QCOMPARE(library.update(QStringLiteral("vocabulary"), alpha, {{QStringLiteral("context"), QStringLiteral("x")}}),
                 QStringLiteral("missing"));
        QCOMPARE(SettingsStore().dictationSnapshot().vocabulary.first().context, QString());
    }

    // Undo puts back what was deleted only while nothing by its name has
    // come back: a term added again keeps its new values, and a correction
    // learned again is not listed twice.
    void undoKeepsWhatCameBackMeanwhile()
    {
        SettingsStore().edit([](AppSettings &draft) {
            draft.vocabulary = {termEntry(QStringLiteral("Grafana"), QStringLiteral("Old."))};
            return true;
        });
        ApplicationController controller(true);
        QuickLibrary library(&controller);

        const int termUndo = library.remove(QStringLiteral("vocabulary"), idOf(library, QStringLiteral("Grafana")));
        QCOMPARE(library.add(QStringLiteral("vocabulary"),
                             {{QStringLiteral("term"), QStringLiteral("grafana")}, {QStringLiteral("context"), QStringLiteral("New.")}}),
                 saved);
        library.undo(termUndo);
        QCOMPARE(SettingsStore().dictationSnapshot().vocabulary.size(), 1);
        QCOMPARE(SettingsStore().dictationSnapshot().vocabulary.first().context, QStringLiteral("New."));

        const CorrectionEvidence evidence{QStringLiteral("speaker"), QStringLiteral("Speecher"), 0.95};
        QVERIFY(controller.settings()->recordCorrectionEvidence(evidence, QStringLiteral("slack")));
        const int correctionUndo = library.undoLastCorrection();
        QVERIFY(correctionUndo >= 0);
        QVERIFY(controller.settings()->recordCorrectionEvidence(evidence, QStringLiteral("slack")));
        library.undo(correctionUndo);
        QCOMPARE(test::learnedEntries(SettingsStore().dictationSnapshot().vocabulary).size(), 1);
    }

    // Only the newest removal can be undone, as the window's one toast offers.
    void aNewerRemovalRetiresTheOlderUndo()
    {
        SettingsStore().edit([](AppSettings &draft) {
            draft.vocabulary = {termEntry(QStringLiteral("Grafana")), termEntry(QStringLiteral("Kafka"))};
            return true;
        });
        ApplicationController controller(true);
        QuickLibrary library(&controller);

        const int older = library.remove(QStringLiteral("vocabulary"), idOf(library, QStringLiteral("Grafana")));
        const int newer = library.remove(QStringLiteral("vocabulary"), idOf(library, QStringLiteral("Kafka")));
        library.undo(older);
        QVERIFY(SettingsStore().dictationSnapshot().vocabulary.isEmpty());
        library.undo(newer);
        QCOMPARE(SettingsStore().dictationSnapshot().vocabulary.size(), 1);
        QCOMPARE(SettingsStore().dictationSnapshot().vocabulary.first().term, QStringLiteral("Kafka"));
    }

    // CSV terms merge into the list as the old editor merged them: a term
    // listed already keeps its own settings, takes a context it lacked and
    // the higher use count.
    void importsMergeTermsAndSayWhyAFileFailed()
    {
        QTemporaryDir dir;
        {
            VocabularyEntry grafana = termEntry(QStringLiteral("Grafana"));
            grafana.keyTerm = false;
            grafana.frequency = 2;
            SettingsStore().edit([&](AppSettings &draft) { draft.vocabulary = {grafana}; return true; });
        }
        ApplicationController controller(true);
        QuickLibrary library(&controller);

        const QUrl csv = QUrl::fromLocalFile(writeFile(dir, "terms.csv",
                                                       "term,frequency,context\n"
                                                       "grafana,9,Our dashboards\n"
                                                       "Priya Raman,0,\n"));
        const QVariantMap terms = library.importVocabulary(csv);
        QCOMPARE(terms.value(QStringLiteral("added")).toInt(), 1);
        QCOMPARE(terms.value(QStringLiteral("error")).toString(), QString());
        const QList<VocabularyEntry> stored = SettingsStore().dictationSnapshot().vocabulary;
        QCOMPARE(stored.size(), 2);
        const VocabularyEntry *grafana = findTerm(stored, QStringLiteral("Grafana"));
        QVERIFY(grafana);
        QVERIFY(!grafana->keyTerm);
        QCOMPARE(grafana->context, QStringLiteral("Our dashboards"));
        QCOMPARE(grafana->frequency, 9);
        QCOMPARE(findTerm(stored, QStringLiteral("Priya Raman"))->source, QStringLiteral("csv"));
        // The same file again changes nothing, so nothing is saved.
        QSignalSpy saves(controller.settings(), &SettingsStore::snapshotApplied);
        QCOMPARE(library.importVocabulary(csv).value(QStringLiteral("added")).toInt(), 0);
        QCOMPARE(saves.count(), 0);

        const QVariantMap broken = library.importVocabulary(QUrl::fromLocalFile(writeFile(dir, "broken.csv", "term\n\"Unclosed\n")));
        QVERIFY(!broken.value(QStringLiteral("error")).toString().isEmpty());
        QVERIFY(!library.importVocabulary(QUrl::fromLocalFile(dir.filePath(QStringLiteral("missing.csv"))))
                     .value(QStringLiteral("error")).toString().isEmpty());

        const QUrl json = QUrl::fromLocalFile(writeFile(dir, "snippets.json", R"([{"phrase": "sign off", "replacement": "Thanks"}])"));
        QCOMPARE(library.importVocabulary(json).value(QStringLiteral("added")).toInt(), 1);
        QCOMPARE(library.importVocabulary(json).value(QStringLiteral("added")).toInt(), 0);
        const QList<VocabularyEntry> replacements = test::replacementEntries(SettingsStore().dictationSnapshot().vocabulary);
        QCOMPARE(replacements.size(), 1);
        QCOMPARE(replacements.first().replacement, QStringLiteral("Thanks"));
        QCOMPARE(replacements.first().source, QStringLiteral("import"));
    }

    void learnedCorrectionsShowAsTheyAreLearnedAndCanBeTakenBack()
    {
        ApplicationController controller(true);
        QuickLibrary library(&controller);
        QSignalSpy changed(&library, &QuickLibrary::listsChanged);
        QVERIFY(controller.settings()->recordCorrectionEvidence({QStringLiteral("speaker"), QStringLiteral("Speecher"), 0.95},
                                                                QStringLiteral("slack")));
        QCOMPARE(changed.count(), 1);
        const QVariantMap learned = library.vocabulary().first().toMap();
        QCOMPARE(learned.value(QStringLiteral("kind")).toString(), QStringLiteral("spelling"));
        QCOMPARE(learned.value(QStringLiteral("term")).toString(), QStringLiteral("Speecher"));
        QVERIFY(learned.value(QStringLiteral("replacement")).toString().isEmpty());
        QVERIFY(learned.value(QStringLiteral("learned")).toBool());
        QVERIFY(learned.value(QStringLiteral("apps")).toStringList().isEmpty());
        QCOMPARE(learned.value(QStringLiteral("evidence")).toInt(), 1);

        const QString id = learned.value(QStringLiteral("id")).toString();
        QCOMPARE(library.update(QStringLiteral("vocabulary"), id,
                                {{QStringLiteral("term"), QStringLiteral("Speecher CLI")},
                                 {QStringLiteral("replacement"), QString()}, {QStringLiteral("enabled"), false}}),
                 saved);
        QVERIFY(!SettingsStore().dictationSnapshot().vocabulary.first().enabled);

        const int undo = library.undoLastCorrection();
        QVERIFY(SettingsStore().dictationSnapshot().vocabulary.isEmpty());
        QCOMPARE(library.undoLastCorrection(), -1);
        library.undo(undo);
        QCOMPARE(SettingsStore().dictationSnapshot().vocabulary.first().term, QStringLiteral("Speecher CLI"));
    }

    // A correction's words, and how widely it applies, can be changed by
    // hand, keeping what it was learned from, and any one of them deleted
    // with an Undo.
    void aCorrectionCanBeEditedAndDeleted()
    {
        const QString konsole = QStringLiteral("org.kde.konsole");
        VocabularyEntry learned = test::learnedEntry(QStringLiteral("cube control"), QStringLiteral("kubectl"), konsole,
                                                     QStringLiteral("c1"));
        learned.confidence = 0.88;
        learned.evidenceCount = 3;
        const VocabularyEntry other = test::learnedEntry(QStringLiteral("get hub"), QStringLiteral("GitHub"), konsole,
                                                         QStringLiteral("c2"));
        SettingsStore().edit([&](AppSettings &draft) { draft.vocabulary = {other, learned}; return true; });
        ApplicationController controller(true);
        QuickLibrary library(&controller);

        QCOMPARE(library.update(QStringLiteral("vocabulary"), QStringLiteral("c1"),
                                {{QStringLiteral("term"), QStringLiteral(" cube CTL ")},
                                 {QStringLiteral("replacement"), QStringLiteral("kubectl")}}),
                 saved);
        const VocabularyEntry edited = SettingsStore().dictationSnapshot().vocabulary.last();
        QCOMPARE(edited.term, QStringLiteral("cube CTL"));
        QCOMPARE(edited.evidenceCount, 3);
        QCOMPARE(edited.confidence, 0.88);
        QCOMPARE(edited.apps, QStringList{konsole});
        QVERIFY(edited.isLearned());
        QCOMPARE(library.update(QStringLiteral("vocabulary"), QStringLiteral("c1"), {{QStringLiteral("term"), QStringLiteral("Get Hub")}}),
                 QStringLiteral("taken"));
        QCOMPARE(library.update(QStringLiteral("vocabulary"), QStringLiteral("c1"), {{QStringLiteral("replacement"), QString()}}),
                 QStringLiteral("incomplete"));
        // Widened to every app, it no longer competes with the one in Konsole.
        QCOMPARE(library.update(QStringLiteral("vocabulary"), QStringLiteral("c1"),
                                {{QStringLiteral("term"), QStringLiteral("Get Hub")}, {QStringLiteral("apps"), QStringList{}}}),
                 saved);
        QCOMPARE(library.update(QStringLiteral("vocabulary"), QStringLiteral("c1"),
                                {{QStringLiteral("term"), QStringLiteral("cube CTL")}, {QStringLiteral("apps"), QStringList{konsole}}}),
                 saved);

        const int undo = library.remove(QStringLiteral("vocabulary"), QStringLiteral("c1"));
        QCOMPARE(SettingsStore().dictationSnapshot().vocabulary.size(), 1);
        QCOMPARE(SettingsStore().dictationSnapshot().vocabulary.first().id, QStringLiteral("c2"));
        library.undo(undo);
        QCOMPARE(SettingsStore().dictationSnapshot().vocabulary.last(), edited);
    }

    // The app's Library is Library.qml over this type: its wording reads the
    // real lists.
    void libraryInTheUiReadsTheRealLists()
    {
        ApplicationController controller(true);
        QuickSettings settings(&controller);
        const QuickLibrary::ControllerScope scope(&controller);
        // Library's key-term line names Models' speech service, and the host
        // always has Models.
        QuickModels models(&controller, &settings);
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData("import QtQuick\nimport Speecher.Backend\nQtObject {\n"
                          "    property int profiles: Library.profiles.length\n"
                          "    property string summary: Library.profileSummary(Library.profiles[1])\n"
                          "    property string invalid: Library.refusalText(\"vocabulary\", \"invalid\")\n"
                          "    function addTerm() { return Library.add(\"vocabulary\", { term: \"Wayland\" }) }\n"
                          "    property int builtInRules: Library.builtInRules.length\n"
                          "    property var unlabelled: Library.builtInRules.filter(r => !(Library.ruleWords[r.id] || {}).label).map(r => r.id)\n"
                          "}\n",
                          QUrl());
        const std::unique_ptr<QObject> probe(component.create());
        QVERIFY2(probe, qPrintable(component.errorString()));
        QCOMPARE(probe->property("profiles").toInt(), 5);
        QCOMPARE(probe->property("summary").toString(), QStringLiteral("Medium cleanup"));
        // The page's own mistake still keeps the form from closing silently.
        QCOMPARE(probe->property("invalid").toString(), QStringLiteral("Speecher couldn't save this."));
        // Every built-in rule core has is labelled by its id in the UI.
        QCOMPARE(probe->property("builtInRules").toInt(), int(builtInRules().size()));
        QCOMPARE(probe->property("unlabelled").toStringList(), QStringList());

        QVariant refused;
        QMetaObject::invokeMethod(probe.get(), "addTerm", Q_RETURN_ARG(QVariant, refused));
        QCOMPARE(refused.toString(), saved);
        QCOMPARE(SettingsStore().dictationSnapshot().vocabulary.first().term, QStringLiteral("Wayland"));
    }
};

int runQuickLibraryTests(int argc, char **argv)
{
    QuickLibraryTests tests;
    return runTestSuite(&tests, argc, argv);
}

#include "test_quick_library.moc"
