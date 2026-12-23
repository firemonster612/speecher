// planDictation, the one resolver for a run: one row per cell of the layers
// table (Defaults, App Type, App, Writing Profile, this run), each with the
// value the run gets and where the plan says it came from.
#include "common/test_suites.h"
#include "common/apps_fixtures.h"
#include "common/vocabulary_entries.h"

#include "core/OutputFormat.h"
#include "core/ProviderChain.h"
#include "core/ProviderTable.h"
#include "core/settings/SpokenLanguages.h"
#include "dictation/DictationPlan.h"
#include "dictation/TranscriptPipeline.h"

#include <QTest>

#include <functional>
#include <random>

using namespace speecher;
using namespace speecher::test;

namespace {

const QString kThunderbirdId = QStringLiteral("org.mozilla.Thunderbird");

Target thunderbird()
{
    Target target;
    target.applicationId = kThunderbirdId;
    target.applicationName = QStringLiteral("Thunderbird");
    target.processName = QStringLiteral("thunderbird");
    return target;
}

Target slack()
{
    Target target;
    target.applicationId = QStringLiteral("slack");
    target.applicationName = QStringLiteral("Slack");
    target.processName = QStringLiteral("slack");
    return target;
}

Target konsole()
{
    Target target;
    target.applicationId = QStringLiteral("org.kde.konsole");
    target.applicationName = QStringLiteral("Konsole");
    target.processName = QStringLiteral("konsole");
    target.role = QStringLiteral("terminal");
    return target;
}

WritingProfileSettings &profile(AppSettings &settings, const QString &id)
{
    for (WritingProfileSettings &each : settings.refinement.writingProfiles) {
        if (each.profile == id) {
            return each;
        }
    }
    settings.refinement.writingProfiles.append(writingProfileSettingsFor({}, id));
    return settings.refinement.writingProfiles.last();
}

const DeliverySteps kKeepOnly{.insert = false, .press = false, .keep = true};
const DeliverySteps kInsertAndKeep{.insert = true, .press = false, .keep = true};

void setTypePasting(AppSettings &settings, AppCategory type, const PastingChoice &pasting)
{
    for (AppTypeSettings &each : settings.apps.types) {
        if (each.id == appCategoryName(type)) {
            each.pasting = pasting;
        }
    }
}

// Speech and refinement in a known order, so a row that changes nothing
// reads the page's first service.
AppSettings savedSettings()
{
    AppSettings settings;
    settings.speech.language = QStringLiteral("en");
    settings.speech.services.order = {QStringLiteral("claude"), QStringLiteral("codex")};
    settings.refinement.enabled = true;
    settings.refinement.services.order = {QStringLiteral("openai"), QStringLiteral("anthropic")};
    settings.vocabulary = {VocabularyEntry{QStringLiteral("Kubernetes")}};
    return settings;
}

using SetUp = std::function<void(AppSettings &, Target &, RunOverrides &)>;
using Read = std::function<QString(const DictationPlan &, const Target &)>;

const Read writingProfile = [](const DictationPlan &plan, const Target &) { return plan.profile.profile; };
const Read pasting = [](const DictationPlan &plan, const Target &) {
    return plan.app.pasting.steps ? DeliveryPlan{*plan.app.pasting.steps}.route().join(u'+') : QStringLiteral("steps");
};
const Read outputFormat = [](const DictationPlan &plan, const Target &) {
    return outputFormatName(plan.settings.output.format);
};
const Read speech = [](const DictationPlan &plan, const Target &) {
    const QString service = plan.settings.speech.services.main();
    const QString model = plan.settings.speech.services.choice(service).model;
    return model.isEmpty() ? service : service + QLatin1Char('/') + model;
};
const Read refinement = [](const DictationPlan &plan, const Target &) {
    return serviceChain(plan.settings.refinement).value(0, kNoRefinementProvider);
};
const Read spokenLanguage = [](const DictationPlan &plan, const Target &) { return plan.settings.speech.language; };
const Read cleanup = [](const DictationPlan &plan, const Target &) { return plan.settings.refinement.style; };
const Read tone = [](const DictationPlan &plan, const Target &) { return plan.profile.tone; };
const Read outputLanguage = [](const DictationPlan &plan, const Target &) { return plan.profile.outputLanguage; };
// The rules the profile switched, by id.
const Read rules = [](const DictationPlan &plan, const Target &) { return plan.profile.rules.keys().join(u','); };
// The terms the speech request carries.
const Read speechTerms = [](const DictationPlan &plan, const Target &) {
    return plan.settings.speech.vocabulary.join(QLatin1Char(','));
};
// What a Learned Correction for "tee three" makes of it in this app.
const Read corrected = [](const DictationPlan &plan, const Target &target) {
    return TranscriptPipeline::prepare(QStringLiteral("tee three"), plan, target, QStringLiteral("en"))
        .bindingResult.boundText;
};

struct Cell {
    // "<setting>: <layer>", as the table names them.
    const char *name;
    SetUp setUp;
    // The plan's source key.
    QString field;
    Read read;
    QString value;
    QString source;
};

QList<Cell> layerTable()
{
    const SetUp nothing = [](AppSettings &, Target &, RunOverrides &) {};
    const SetUp workRun = [](AppSettings &, Target &, RunOverrides &run) { run.writingProfile = WritingProfile::Work; };
    const QString work = QStringLiteral("profile:") + WritingProfile::Work;
    const QString run = QStringLiteral("run");
    const QString byDefault = QStringLiteral("default");
    return {
        // Writing profile: Other apps, App Type, App, this run.
        {"writing profile: defaults (Other apps)",
         [](AppSettings &settings, Target &, RunOverrides &) { setOtherAppsProfile(settings.apps, WritingProfile::Personal); },
         QStringLiteral("writingProfile"), writingProfile, WritingProfile::Personal, byDefault},
        {"writing profile: app type",
         [](AppSettings &settings, Target &target, RunOverrides &) {
             AppEntry mailer = idApp(QStringLiteral("org.example.Mailer"));
             mailer.type = appCategoryName(AppCategory::Email);
             settings.apps.apps = {mailer};
             target.applicationId = QStringLiteral("org.example.Mailer");
         },
         QStringLiteral("writingProfile"), writingProfile, WritingProfile::Email, QStringLiteral("type:email")},
        // The catalog types and names apps nobody set: its profile, or its
        // type's, comes from it.
        {"writing profile: the catalog's for a known app",
         [](AppSettings &, Target &target, RunOverrides &) { target = slack(); },
         QStringLiteral("writingProfile"), writingProfile, WritingProfile::Work, QStringLiteral("builtin")},
        {"writing profile: app",
         [](AppSettings &settings, Target &target, RunOverrides &) {
             settings.apps.apps = {idApp(kThunderbirdId, WritingProfile::Personal)};
             target = thunderbird();
         },
         QStringLiteral("writingProfile"), writingProfile, WritingProfile::Personal, QStringLiteral("app:") + kThunderbirdId},
        {"writing profile: run",
         [](AppSettings &settings, Target &target, RunOverrides &run) {
             settings.apps.apps = {idApp(kThunderbirdId, WritingProfile::Personal)};
             target = thunderbird();
             run.writingProfile = WritingProfile::Work;
         },
         QStringLiteral("writingProfile"), writingProfile, WritingProfile::Work, run},

        // Pasting: the steps, App Type (Terminals' for a terminal), App;
        // a run changes only the output format.
        {"pasting: defaults (the steps)", nothing, QStringLiteral("pasting"), pasting, QStringLiteral("steps"), byDefault},
        {"pasting: app type",
         [](AppSettings &settings, Target &target, RunOverrides &) {
             setTypePasting(settings, AppCategory::Email, {kKeepOnly, std::nullopt});
             target = thunderbird();
         },
         QStringLiteral("pasting"), pasting, QStringLiteral("keep"), QStringLiteral("type:email")},
        {"pasting: terminals' for a terminal",
         [](AppSettings &settings, Target &target, RunOverrides &) {
             setTypePasting(settings, AppCategory::Terminal, {kInsertAndKeep, std::nullopt});
             target = konsole();
         },
         QStringLiteral("pasting"), pasting, QStringLiteral("insert+keep"), QStringLiteral("type:terminal")},
        {"pasting: app",
         [](AppSettings &settings, Target &target, RunOverrides &) {
             setTypePasting(settings, AppCategory::Email, {kKeepOnly, std::nullopt});
             settings.apps.apps = {idApp(kThunderbirdId, std::nullopt, {kInsertAndKeep, std::nullopt})};
             target = thunderbird();
         },
         QStringLiteral("pasting"), pasting, QStringLiteral("insert+keep"), QStringLiteral("app:") + kThunderbirdId},
        {"output format: defaults", nothing, QStringLiteral("outputFormat"), outputFormat,
         outputFormatName(AppSettings().output.format), byDefault},
        {"output format: run (--format)",
         [](AppSettings &, Target &, RunOverrides &run) { run.outputFormat = OutputFormat::Html; },
         QStringLiteral("outputFormat"), outputFormat, outputFormatName(OutputFormat::Html), run},

        // Speech service: Speech to text, the profile's first, this run.
        {"speech service: defaults (Speech to text)", workRun, QStringLiteral("speech"), speech,
         QStringLiteral("claude"), byDefault},
        {"speech service: profile",
         [](AppSettings &settings, Target &, RunOverrides &run) {
             profile(settings, WritingProfile::Work).speechFirst = ServiceChoice{QStringLiteral("codex")};
             run.writingProfile = WritingProfile::Work;
         },
         QStringLiteral("speech"), speech, QStringLiteral("codex"), work},
        {"speech service: run",
         [](AppSettings &settings, Target &, RunOverrides &run) {
             profile(settings, WritingProfile::Work).speechFirst = ServiceChoice{QStringLiteral("codex")};
             run.writingProfile = WritingProfile::Work;
             run.speech = ServiceChoice{QStringLiteral("endpoint"), QStringLiteral("whisper-1")};
         },
         QStringLiteral("speech"), speech, QStringLiteral("endpoint/whisper-1"), run},
        {"speech service: run naming the profile's keeps its model",
         [](AppSettings &settings, Target &, RunOverrides &run) {
             profile(settings, WritingProfile::Work).speechFirst =
                 ServiceChoice{QStringLiteral("endpoint"), QStringLiteral("whisper-1")};
             run.writingProfile = WritingProfile::Work;
             run.speech = ServiceChoice{QStringLiteral("endpoint")};
         },
         QStringLiteral("speech"), speech, QStringLiteral("endpoint/whisper-1"), run},

        // Refinement service: Refinement, the profile's first, this run.
        {"refinement service: defaults (Refinement)", workRun, QStringLiteral("refinement"), refinement,
         QStringLiteral("openai"), byDefault},
        {"refinement service: defaults with Clean up my words off",
         [](AppSettings &settings, Target &, RunOverrides &) { settings.refinement.enabled = false; },
         QStringLiteral("refinement"), refinement, kNoRefinementProvider, byDefault},
        {"refinement service: profile",
         [](AppSettings &settings, Target &, RunOverrides &run) {
             profile(settings, WritingProfile::Work).refinementFirst = ServiceChoice{QStringLiteral("anthropic")};
             run.writingProfile = WritingProfile::Work;
         },
         QStringLiteral("refinement"), refinement, QStringLiteral("anthropic"), work},
        {"refinement service: profile, with Clean up my words off",
         [](AppSettings &settings, Target &, RunOverrides &run) {
             settings.refinement.enabled = false;
             profile(settings, WritingProfile::Work).refinementFirst = ServiceChoice{QStringLiteral("anthropic")};
             run.writingProfile = WritingProfile::Work;
         },
         QStringLiteral("refinement"), refinement, kNoRefinementProvider, byDefault},
        {"refinement service: run, with Clean up my words off",
         [](AppSettings &settings, Target &, RunOverrides &run) {
             settings.refinement.enabled = false;
             run.refinement = ServiceChoice{QStringLiteral("anthropic")};
         },
         QStringLiteral("refinement"), refinement, QStringLiteral("anthropic"), run},
        {"refinement service: run refining nothing (--refine none)",
         [](AppSettings &, Target &, RunOverrides &run) { run.refinement = ServiceChoice{kNoRefinementProvider}; },
         QStringLiteral("refinement"), refinement, kNoRefinementProvider, run},

        // Spoken language: Speech to text, this run.
        {"spoken language: defaults (Speech to text)", nothing, QStringLiteral("spokenLanguage"), spokenLanguage,
         QStringLiteral("en"), byDefault},
        {"spoken language: run (--language)",
         [](AppSettings &, Target &, RunOverrides &run) { run.spokenLanguage = QStringLiteral("de"); },
         QStringLiteral("spokenLanguage"), spokenLanguage, QStringLiteral("de"), run},

        // Cleanup and tone: the default Cleanup Level, the profile, this run.
        {"cleanup: default",
         [](AppSettings &settings, Target &, RunOverrides &run) {
             settings.refinement.cleanupLevel = QStringLiteral("light_cleanup");
             run.writingProfile = WritingProfile::Work;
         },
         QStringLiteral("cleanup"), cleanup, QStringLiteral("light_cleanup"), byDefault},
        {"cleanup: profile",
         [](AppSettings &settings, Target &, RunOverrides &run) {
             settings.refinement.cleanupLevel = QStringLiteral("light_cleanup");
             profile(settings, WritingProfile::Work).cleanupStrength = QStringLiteral("strong_polish");
             run.writingProfile = WritingProfile::Work;
         },
         QStringLiteral("cleanup"), cleanup, QStringLiteral("strong_polish"), work},
        {"cleanup: run (--cleanup)",
         [](AppSettings &settings, Target &, RunOverrides &run) {
             settings.refinement.cleanupLevel = QStringLiteral("balanced");
             profile(settings, WritingProfile::Work).cleanupStrength = QStringLiteral("strong_polish");
             run.writingProfile = WritingProfile::Work;
             run.cleanupLevel = QStringLiteral("light_cleanup");
         },
         QStringLiteral("cleanup"), cleanup, QStringLiteral("light_cleanup"), run},
        {"tone: profile",
         [](AppSettings &settings, Target &, RunOverrides &run) {
             profile(settings, WritingProfile::Work).tone = QStringLiteral("formal");
             run.writingProfile = WritingProfile::Work;
         },
         QStringLiteral("tone"), tone, QStringLiteral("formal"), work},
        {"tone: run (--tone)",
         [](AppSettings &settings, Target &, RunOverrides &run) {
             profile(settings, WritingProfile::Work).tone = QStringLiteral("formal");
             run.writingProfile = WritingProfile::Work;
             run.tone = QStringLiteral("casual");
         },
         QStringLiteral("tone"), tone, QStringLiteral("casual"), run},

        // Output language and rules: the profile only.
        {"output language: profile",
         [](AppSettings &settings, Target &, RunOverrides &run) {
             profile(settings, WritingProfile::Work).outputLanguage = QStringLiteral("Spanish");
             run.writingProfile = WritingProfile::Work;
         },
         QStringLiteral("outputLanguage"), outputLanguage, QStringLiteral("Spanish"), work},
        {"rules: profile",
         [](AppSettings &settings, Target &, RunOverrides &run) {
             profile(settings, WritingProfile::Work).rules = {{QStringLiteral("custom_rule_bullets"), true},
                                                              {QStringLiteral("fillers"), false}};
             run.writingProfile = WritingProfile::Work;
         },
         QStringLiteral("rules"), rules, QStringLiteral("custom_rule_bullets,fillers"), work},
        // A run's cleanup level drops the profile's changes to built-in
        // rules, as choosing a level in the editor does.
        {"rules: run's cleanup level",
         [](AppSettings &settings, Target &, RunOverrides &run) {
             profile(settings, WritingProfile::Work).rules = {{QStringLiteral("custom_rule_bullets"), true},
                                                              {QStringLiteral("fillers"), false}};
             run.writingProfile = WritingProfile::Work;
             run.cleanupLevel = QStringLiteral("strong_polish");
         },
         QStringLiteral("rules"), rules, QStringLiteral("custom_rule_bullets"), work},

        // Words: the saved list, limited to an App, limited to a profile,
        // and this run's (--vocab-file, --no-vocabulary).
        {"words: defaults (the saved list)", nothing, QStringLiteral("vocabulary"), speechTerms,
         QStringLiteral("Kubernetes"), byDefault},
        {"words: limited to an app, in it",
         [](AppSettings &settings, Target &target, RunOverrides &) {
             settings.vocabulary.append(
                 test::learnedEntry(QStringLiteral("tee three"), QStringLiteral("T3"), kThunderbirdId));
             target = thunderbird();
         },
         QStringLiteral("vocabulary"), corrected, QStringLiteral("T3"), byDefault},
        {"words: limited to an app, elsewhere",
         [](AppSettings &settings, Target &target, RunOverrides &) {
             settings.vocabulary.append(
                 test::learnedEntry(QStringLiteral("tee three"), QStringLiteral("T3"), kThunderbirdId));
             target = slack();
         },
         QStringLiteral("vocabulary"), corrected, QStringLiteral("tee three"), byDefault},
        {"words: limited to a profile, under it",
         [](AppSettings &settings, Target &, RunOverrides &run) {
             settings.vocabulary.first().profiles = {WritingProfile::Email};
             run.writingProfile = WritingProfile::Email;
         },
         QStringLiteral("vocabulary"), speechTerms, QStringLiteral("Kubernetes"), byDefault},
        {"words: limited to a profile, under another",
         [](AppSettings &settings, Target &, RunOverrides &run) {
             settings.vocabulary.first().profiles = {WritingProfile::Email};
             run.writingProfile = WritingProfile::Work;
         },
         QStringLiteral("vocabulary"), speechTerms, QString(), byDefault},
        {"words: run's own first (--vocab-file)",
         [](AppSettings &, Target &, RunOverrides &run) { run.addedVocabulary = {QStringLiteral("Speecher")}; },
         QStringLiteral("vocabulary"), speechTerms, QStringLiteral("Speecher,Kubernetes"), run},
        {"words: run without the saved list (--no-vocabulary)",
         [](AppSettings &, Target &, RunOverrides &run) { run.applyVocabulary = false; },
         QStringLiteral("vocabulary"), speechTerms, QString(), run},
        {"words: run without the saved list replaces nothing",
         [](AppSettings &settings, Target &, RunOverrides &run) {
             settings.vocabulary.append(test::learnedEntry(QStringLiteral("tee three"), QStringLiteral("T3")));
             run.applyVocabulary = false;
         },
         QStringLiteral("vocabulary"), corrected, QStringLiteral("tee three"), run},
    };
}

} // namespace

class DictationPlanTests : public QObject {
    Q_OBJECT

private slots:
    void propertyLayerResolutionInvariants()
    {
        const auto seed = qEnvironmentVariable("SPEECHER_PROP_SEED", QStringLiteral("0x5AEEC4E1")).toULongLong(nullptr, 0);
        std::mt19937_64 random(seed);
        const auto flip = [&] { return random() % 2 != 0; };
        const QString defaults = QStringLiteral("default");
        const QString overrideSource = QStringLiteral("run");
        for (int i = 0; i < 500; ++i) {
            const auto context = QStringLiteral("SPEECHER_PROP_SEED=%1 iteration=%2").arg(seed).arg(i);
            AppSettings saved = savedSettings();
            saved.refinement.cleanupLevel = flip() ? QStringLiteral("balanced") : QStringLiteral("light_cleanup");
            saved.refinement.enabled = flip();
            const bool custom = flip();
            AppTypeSettings type;
            type.id = custom ? QStringLiteral("custom_mail") : QStringLiteral("email");
            if (flip()) type.writingProfile = WritingProfile::Email;
            if (flip()) type.pasting.steps = kKeepOnly;
            if (flip()) type.pasting.keys = PasteKeyCombo::WithShift;
            const QString fallback = flip() ? WritingProfile::AiCoding : WritingProfile::Other;
            saved.apps.types = {appTypeSettings(saved.apps, AppCategory::Terminal), type, saved.apps.types.last()};
            setOtherAppsProfile(saved.apps, fallback);
            const bool automatic = !custom && flip();
            Target target;
            target.aiCodingToolActive = !automatic && flip();
            target.applicationId = automatic ? kThunderbirdId : QStringLiteral("t3code");
            if (target.aiCodingToolActive) target.applicationId = QStringLiteral("konsole");
            AppEntry app = idApp(target.applicationId);
            if (!automatic) app.type = type.id;
            if (flip()) app.writingProfile = WritingProfile::Personal;
            if (flip()) app.pasting.steps = kInsertAndKeep;
            if (flip()) app.pasting.keys = PasteKeyCombo::Standard;
            saved.apps.apps = {app};

            RunOverrides run;
            if (flip()) run.writingProfile = WritingProfile::Work;
            if (flip()) run.tone = QStringLiteral("casual");
            if (flip()) run.cleanupLevel = QStringLiteral("strong_polish");
            if (flip()) run.spokenLanguage = QStringLiteral("de");
            if (flip()) run.outputFormat = OutputFormat::Html;
            if (flip()) run.speech.emplace().service = QStringLiteral("endpoint");
            if (flip()) run.refinement.emplace().service = QStringLiteral("endpoint");
            if (flip()) run.addedVocabulary = {QStringLiteral("Speecher")};
            run.applyVocabulary = flip();

            const QString wider = app.writingProfile.value_or(type.writingProfile.value_or(fallback));
            const QString id = run.writingProfile.value_or(wider);
            WritingProfileSettings &selected = profile(saved, id);
            selected.tone = flip() ? QStringLiteral("formal") : QStringLiteral("excited");
            if (flip()) selected.cleanupStrength = QStringLiteral("none");
            if (flip()) selected.outputLanguage = QStringLiteral("Spanish");
            if (flip()) selected.rules = {{QStringLiteral("custom_rule_bullets"), true}};
            if (flip()) selected.speechFirst.emplace().service = QStringLiteral("codex");
            if (flip()) selected.refinementFirst.emplace().service = QStringLiteral("anthropic");

            const DictationPlan plan = planDictation(saved, target, run);
            const QString fromType = QStringLiteral("type:") + type.id;
            const QString fromProfile = QStringLiteral("profile:") + id;
            const bool hasCleanup = !selected.cleanupStrength.isEmpty();
            const bool terminalKeys = target.aiCodingToolActive && shiftKeysDiffer;
            const QString typeProfile = automatic ? QStringLiteral("builtin") : fromType;
            const QHash<QString, QString> expected{
                {"writingProfile", run.writingProfile ? overrideSource : app.writingProfile ? app.id
                    : type.writingProfile ? typeProfile : defaults},
                {"pasting", app.pasting.steps ? app.id : type.pasting.steps ? fromType : defaults},
                {"pasteKeys", app.pasting.keys ? app.id : terminalKeys ? QStringLiteral("type:terminal")
                    : type.pasting.keys ? fromType : defaults},
                {"cleanup", run.cleanupLevel ? overrideSource : hasCleanup ? fromProfile : defaults},
                {"tone", run.tone ? overrideSource : fromProfile},
                {"outputLanguage", fromProfile}, {"rules", fromProfile},
                {"spokenLanguage", run.spokenLanguage ? overrideSource : defaults},
                {"outputFormat", run.outputFormat ? overrideSource : defaults},
                {"speech", run.speech ? overrideSource : selected.speechFirst ? fromProfile : defaults},
                {"refinement", run.refinement ? overrideSource
                    : saved.refinement.enabled && selected.refinementFirst ? fromProfile : defaults},
                {"vocabulary", run.applyVocabulary && run.addedVocabulary.isEmpty() ? defaults : overrideSource},
            };
            for (auto it = expected.cbegin(); it != expected.cend(); ++it) {
                QVERIFY2(plan.sources.value(it.key()) == it.value(), qPrintable(context + u' ' + it.key()));
            }
            QVERIFY2(plan.sources.size() == expected.size(), qPrintable(context));
            QVERIFY2(plan.app.writingProfile == wider && plan.profile.profile == id, qPrintable(context));
            const auto steps = app.pasting.steps ? app.pasting.steps : type.pasting.steps;
            const auto widerKeys = terminalKeys ? PasteKeyCombo::WithShift : type.pasting.keys;
            const auto keys = app.pasting.keys ? app.pasting.keys : widerKeys;
            QVERIFY2(plan.app.pasting == (PastingChoice{steps, keys}), qPrintable(context));
            const QString level = hasCleanup ? selected.cleanupStrength : saved.refinement.cleanupLevel;
            QVERIFY2(plan.profile.cleanupStrength == run.cleanupLevel.value_or(level), qPrintable(context));
            QVERIFY2(plan.profile.tone == run.tone.value_or(selected.tone), qPrintable(context));
            QVERIFY2(plan.profile.outputLanguage == selected.outputLanguage && plan.profile.rules == selected.rules,
                     qPrintable(context));
            QVERIFY2(plan.settings.speech.language == run.spokenLanguage.value_or(saved.speech.language), qPrintable(context));
            QVERIFY2(plan.settings.output.format == run.outputFormat.value_or(saved.output.format), qPrintable(context));
            const auto first = run.speech ? run.speech : selected.speechFirst;
            QVERIFY2(plan.settings.speech.services.main() == (first ? first->service : saved.speech.services.main()),
                     qPrintable(context));
            const auto refine = run.refinement ? run.refinement : selected.refinementFirst;
            const QString service = refine ? refine->service : saved.refinement.services.main();
            QVERIFY2(refinement(plan, target) == (run.refinement || saved.refinement.enabled ? service : kNoRefinementProvider),
                     qPrintable(context));
            QStringList terms = run.addedVocabulary;
            if (run.applyVocabulary) terms.append(QStringLiteral("Kubernetes"));
            QVERIFY2(plan.settings.speech.vocabulary == terms, qPrintable(context));
        }
    }

    void everyLayerCell()
    {
        for (const Cell &cell : layerTable()) {
            AppSettings settings = savedSettings();
            Target target;
            RunOverrides run;
            cell.setUp(settings, target, run);
            const DictationPlan plan = planDictation(settings, target, run);
            if (cell.field == u"cleanup") {
                QCOMPARE(plan.profile.cleanupStrength, cell.value);
            }
            const QString value = cell.read(plan, target);
            const QString source = plan.sources.value(cell.field);
            QVERIFY2(value == cell.value,
                     qPrintable(QStringLiteral("%1: value %2, expected %3").arg(QLatin1String(cell.name), value, cell.value)));
            QVERIFY2(source == cell.source,
                     qPrintable(QStringLiteral("%1: from %2, expected %3").arg(QLatin1String(cell.name), source, cell.source)));
        }
    }

    // A profile's speech service that can't listen for the run's language,
    // or that this build lacks, is passed over for the page's.
    void aProfilesSpeechServiceThatCantRunIsPassedOver()
    {
        AppSettings settings = savedSettings();
        profile(settings, WritingProfile::Work).speechFirst =
            ServiceChoice{QStringLiteral("local"), QStringLiteral("parakeet")};
        RunOverrides run;
        run.writingProfile = WritingProfile::Work;
        run.spokenLanguage = QStringLiteral("ja");
        DictationPlan plan = planDictation(settings, Target{}, run);
        QCOMPARE(plan.settings.speech.services.main(), QStringLiteral("claude"));
        QCOMPARE(plan.sources.value(QStringLiteral("speech")), QStringLiteral("default"));

        run.spokenLanguage.reset();
        plan = planDictation(settings, Target{}, run, [](const QString &service) { return service != QStringLiteral("local"); });
        QCOMPARE(plan.settings.speech.services.main(), QStringLiteral("claude"));
        plan = planDictation(settings, Target{}, run);
        QCOMPARE(plan.settings.speech.services.main(), QStringLiteral("local"));
    }

    // A meeting writes with a Local Model that takes the Spoken Language,
    // whatever dictation uses, or with what was chosen for meetings and nothing
    // in its place: a call never goes to a service nobody chose for calls.
    void meetingsRunOnThisComputerUnlessChosen()
    {
        const StreamsFinalText anyService = [](const QString &, const SpeechSettings &) { return true; };
        AppSettings settings = savedSettings();
        settings.speech.services.order = {QStringLiteral("claude"), QStringLiteral("codex")};
        settings.speech.language = QStringLiteral("en");
        AppSettings meeting = planRecording(settings, {}, anyService);
        QCOMPARE(meeting.speech.services.order, QStringList{QStringLiteral("local")});
        QCOMPARE(localModelId(meeting.speech), QStringLiteral("parakeet"));
        QCOMPARE(secondPassChoice(settings), std::optional(ServiceChoice{QStringLiteral("local"), QStringLiteral("cohere-2")}));

        settings.speech.language = QStringLiteral("de");
        QCOMPARE(recordingChoice(settings).model, QStringLiteral("parakeet-v3"));
        settings.speech.language = QStringLiteral("th");
        QCOMPARE(recordingChoice(settings).model, QStringLiteral("whisper-turbo"));

        // Automatic runs the same models, which detect among their own
        // languages; one that can't detect at all listens for English.
        settings.speech.language = QString::fromLatin1(kAutomaticSpokenLanguage);
        const auto listensFor = [](const AppSettings &plan) {
            return localModelId(plan.speech) + QLatin1Char(' ')
                + (spokenLanguageProblem(plan.speech, {}).isEmpty() ? plan.speech.language : QStringLiteral("refused"));
        };
        QCOMPARE(listensFor(planRecording(settings, {}, anyService)), QStringLiteral("parakeet-v3 auto"));
        QCOMPARE(listensFor(planSecondPass(settings, false)), QStringLiteral("cohere-2 auto"));
        settings.recording.first = ServiceChoice{QStringLiteral("local"), QStringLiteral("parakeet")};
        QCOMPARE(listensFor(planRecording(settings, {}, anyService)), QStringLiteral("parakeet en"));

        // Each job runs where it was put, or where Local Models do.
        const LocalRunsOn gpu{QStringLiteral("vulkan"), QStringLiteral("0000:01:00.0")};
        const LocalRunsOn cpu{QStringLiteral("cpu")};
        settings.speech.local.runsOn = gpu;
        settings.recording.firstRunsOn = cpu;
        QCOMPARE(planRecording(settings, {}, anyService).speech.local.runsOn, cpu);
        QCOMPARE(planRecording(settings, {}, anyService).recording.speakersRunsOn, gpu);
        QCOMPARE(planSecondPass(settings, false).speech.local.runsOn, gpu);
        settings.recording.speakersRunsOn = cpu;
        QCOMPARE(planSecondPass(settings, false).recording.speakersRunsOn, cpu);

        // Each half is chosen on its own, and the second can be off.
        settings.recording.first = ServiceChoice{QStringLiteral("codex")};
        meeting = planRecording(settings, {}, anyService);
        QCOMPARE(meeting.speech.services.order, QStringList{QStringLiteral("codex")});
        QCOMPARE(secondPassChoice(settings)->service, QStringLiteral("local"));
        settings.recording.second = ServiceChoice{QStringLiteral("deepgram"), QStringLiteral("nova-3")};
        QCOMPARE(secondPassChoice(settings), settings.recording.second);
        settings.recording.secondPass = false;
        QCOMPARE(secondPassChoice(settings), std::nullopt);

        // One that can't write while people talk leaves nothing to run.
        QVERIFY(planRecording(settings, {}, [](const QString &, const SpeechSettings &) { return false; })
                    .speech.services.order.isEmpty());
    }

    // Its own first service's model runs; the words are those that apply to
    // its profile and no app, led by the recording's own.
    void planRecordingTakesItsFirstModelAndItsProfilesWords()
    {
        AppSettings settings = savedSettings();
        settings.speech.services.order = {QStringLiteral("endpoint")};
        settings.speech.services.choice(QStringLiteral("endpoint")).model = QStringLiteral("whisper-1");
        settings.recording.first = ServiceChoice{QStringLiteral("endpoint"), QStringLiteral("gpt-realtime")};
        VocabularyEntry everywhere{QStringLiteral("Speecher")};
        VocabularyEntry inEmail{QStringLiteral("Regards")};
        inEmail.profiles = {WritingProfile::Email};
        settings.vocabulary = {everywhere, inEmail};
        const StreamsFinalText streams = [](const QString &, const SpeechSettings &) { return true; };
        const AppSettings recording = planRecording(settings, {QStringLiteral("kwin")}, streams);
        QCOMPARE(recording.speech.services.choice(QStringLiteral("endpoint")).model, QStringLiteral("gpt-realtime"));
        QCOMPARE(recording.speech.vocabulary, (QStringList{QStringLiteral("kwin"), QStringLiteral("Speecher")}));

        // The profile chosen for meetings, and the Meeting one while none is,
        // whatever Other apps use.
        settings.recording.writingProfile = WritingProfile::Email;
        QCOMPARE(planRecording(settings, {}, streams).speech.vocabulary,
                 (QStringList{QStringLiteral("Regards"), QStringLiteral("Speecher")}));
        settings.recording.writingProfile.clear();
        settings.apps.types.last().writingProfile = WritingProfile::Email;
        QCOMPARE(planRecording(settings, {}, streams).speech.vocabulary, QStringList{QStringLiteral("Speecher")});
    }
};

SPEECHER_TEST_SUITE(dictation_plan, DictationPlanTests)

#include "test_dictation_plan.moc"
