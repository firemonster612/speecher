#include "common/test_prelude.h"
#include "common/apps_fixtures.h"
#include "common/vocabulary_entries.h"
#include "core/RefinementRules.h"
#include "dictation/DictationPlan.h"
#include "dictation/TranscriptPipeline.h"

#include <optional>

using namespace speecher::test;

namespace {

// The pipeline for a dictation into target, planned as a session plans it.
TranscriptPipelineResult prepared(const QString &raw,
                                  const AppSettings &settings,
                                  const RunOverrides &run,
                                  const Target &target,
                                  const QString &spokenLanguage)
{
    return TranscriptPipeline::prepare(raw, planDictation(settings, target, run), target, spokenLanguage);
}

// The rule changes the prompt sees for a profile at a level that switches
// one rule.
QStringList changedStepsFor(const QString &level, const QString &rule, bool on)
{
    AppSettings settings;
    settings.refinement.writingProfiles = {
        {WritingProfile::Other, level, QStringLiteral("none"), {{rule, on}}, QString(), QStringLiteral("Spanish")}};
    return prepared(QStringLiteral("hello"), settings, {}, Target{}, settings.speech.language)
        .refinementContext.changedSteps;
}

// The terms the speech request carries for a dictation into target.
QStringList speechTerms(const AppSettings &settings, const RunOverrides &run, const Target &target)
{
    return planDictation(settings, target, run).settings.speech.vocabulary;
}

} // namespace

class TranscriptPipelineTests : public QObject {
    Q_OBJECT

private slots:
    void selectionEditingUsesDictationAsInstructionsAndSelectionAsSource()
    {
        AppSettings settings;
        settings.refinement.useTargetContext = true;
        settings.refinement.includeScreenshotContext = true;
        settings.refinement.writingProfiles = {
            {WritingProfile::Work, QStringLiteral("balanced"), QStringLiteral("formal")},
            {WritingProfile::Email, QStringLiteral("strong_polish"), QStringLiteral("excited"),
             {{QStringLiteral("custom_rule_sign_off"), true}}},
            {WritingProfile::Personal, QStringLiteral("light_cleanup"), QStringLiteral("casual")},
            {WritingProfile::AiCoding, QStringLiteral("balanced"), QStringLiteral("none")},
            {WritingProfile::Other, QStringLiteral("balanced"), QStringLiteral("none")},
        };
        settings.refinement.rules = {
            {QStringLiteral("custom_rule_spelling"), QStringLiteral("Spelling"), QStringLiteral("Spell it Speecher."), true},
            {QStringLiteral("custom_rule_sign_off"), QStringLiteral("Sign off with Best."), QString(), false},
            {QStringLiteral("custom_rule_formal"), QStringLiteral("Formal"), QStringLiteral("Be formal."), false}};
        settings.refinement.customSystemPrompt = QStringLiteral("Clean up my dictation.");

        Target target;
        target.applicationId = QStringLiteral("org.mozilla.Thunderbird");
        target.category = AppCategory::Email;
        target.windowTitle = QStringLiteral("T3 Code — Project update");
        target.nearbyTextBefore = QStringLiteral("Hey Benjamin, how is the project going?");
        target.nearbyTextAfter = QStringLiteral("Could you give me an update?");
        target.nearbyTextRead = true;
        target.selectedText = QStringLiteral("the release is tomorrow");
        target.selectionStart = 4;
        target.selectionEnd = 27;

        const QString instructions = QStringLiteral("Make this more confident and add a greeting");
        const TranscriptPipelineResult pipeline = prepared(
            instructions,
            settings, {},
            target,
            settings.speech.language);

        QVERIFY(pipeline.editsSelection);
        QCOMPARE(pipeline.refinementInput, instructions);
        QCOMPARE(pipeline.deliveryFallback, target.selectedText);
        QVERIFY(!pipeline.allowPostRefinementBindings);
        QVERIFY(pipeline.refinementContext.editSelection);
        QCOMPARE(pipeline.refinementContext.target.selectedText, target.selectedText);
        QCOMPARE(pipeline.refinementContext.writingProfile, WritingProfile::Email);
        QCOMPARE(pipeline.refinementContext.tone, QStringLiteral("excited"));
        // The rules on in the resolved profile, in their order, a rule
        // without an instruction by its name; a custom prompt that is
        // switched off stays out.
        QCOMPARE(pipeline.refinementContext.userRules,
                 (QStringList{QStringLiteral("Spell it Speecher."), QStringLiteral("Sign off with Best.")}));
        QCOMPARE(pipeline.refinementContext.customSystemPrompt, QString());

        TranscriptPipelineResult screenshotPipeline = pipeline;
        TranscriptPipeline::includeScreenshotContext(screenshotPipeline,
                                                     true,
                                                     QByteArrayLiteral("screenshot"),
                                                     QStringLiteral("image/png"));
        QVERIFY(!screenshotPipeline.refinementContext.hasScreenshot());

        const QString message = transcriptRefinementUserMessage(
            pipeline.refinementInput,
            {},
            pipeline.refinementContext);
        QVERIFY(message.contains(QStringLiteral("\"mode\":\"edit_selected_document\"")));
        QVERIFY(message.contains(QStringLiteral("\"selected_document\":\"the release is tomorrow\"")));
        QVERIFY(message.contains(QStringLiteral("\"spoken_editing_instructions\":\"Make this more confident and add a greeting\"")));
        QVERIFY(message.contains(QStringLiteral("return only the complete revised document")));
        QVERIFY(!message.contains(QStringLiteral("\"writing_profile\":\"email\"")));
        QVERIFY(!message.contains(QStringLiteral("\"requested_tone\":\"excited\"")));
        QVERIFY(!message.contains(QStringLiteral("how is the project going")));
        QVERIFY(!message.contains(QStringLiteral("Could you give me an update")));
        QVERIFY(!message.contains(QStringLiteral("T3 Code — Project update")));
    }

    void refinementGetsTheWholeVocabularyWhileSpeechGetsTheCappedHints()
    {
        AppSettings settings;
        for (int index = 0; index < 1005; ++index) {
            settings.vocabulary.append({QStringLiteral("term%1").arg(index, 4, 10, QLatin1Char('0'))});
        }
        settings.vocabulary.append({QStringLiteral("Starred"), QStringLiteral("manual"), true});
        settings.speech.vocabulary = {QStringLiteral("only speech")};
        settings.vocabulary.append(test::learnedEntry(QStringLiteral("cute"), QStringLiteral("Qt")));

        const QStringList refinement =
            prepared(QStringLiteral("hello"), settings, {}, Target{}, settings.speech.language).refinementVocabulary;
        // Read from the stored list in priority order, not from the capped speech
        // request, and cut at the refinement ceiling.
        // Corrections lead, so a full list cannot push them out.
        QCOMPARE(refinement.size(), 1000);
        QCOMPARE(refinement.first(), QStringLiteral("Qt"));
        QCOMPARE(refinement.at(1), QStringLiteral("Starred"));
        QCOMPARE(refinement.at(150), QStringLiteral("term0148"));
        QCOMPARE(refinement.last(), QStringLiteral("term0997"));
        QVERIFY(!refinement.contains(QStringLiteral("only speech")));
    }

    // A term limited to other Writing Profiles stays out of both requests, and
    // a term's context goes to refinement beside it.
    void vocabularyFollowsTheDictationsWritingProfile()
    {
        AppSettings settings;
        setOtherAppsProfile(settings.apps, WritingProfile::Work);
        VocabularyEntry kubernetes{QStringLiteral("Kubernetes")};
        kubernetes.context = QStringLiteral("The container platform.");
        kubernetes.profiles = {WritingProfile::Work, WritingProfile::AiCoding};
        VocabularyEntry lucia{QStringLiteral("Lúcia")};
        lucia.profiles = {WritingProfile::Personal};
        settings.vocabulary = {kubernetes, lucia, {QStringLiteral("Speecher")}};
        settings.vocabulary.append(test::learnedEntry(QStringLiteral("cute"), QStringLiteral("Qt")));

        const TranscriptPipelineResult work =
            prepared(QStringLiteral("hello"), settings, {}, Target{}, settings.speech.language);
        QCOMPARE(work.refinementVocabulary,
                 (QStringList{QStringLiteral("Qt"), QStringLiteral("Kubernetes"), QStringLiteral("Speecher")}));
        QCOMPARE(work.refinementContext.vocabularyContext,
                 (QHash<QString, QString>{{QStringLiteral("Kubernetes"), QStringLiteral("The container platform.")}}));
        QCOMPARE(speechTerms(settings, {}, Target{}),
                 (QStringList{QStringLiteral("Kubernetes"), QStringLiteral("Speecher"), QStringLiteral("Qt")}));

        // A correction that writes a term limited elsewhere stays out with it,
        // from the requests and the transcript, and one that only differs in
        // case keeps the term's context.
        VocabularyEntry pr{QStringLiteral("PR")};
        pr.context = QStringLiteral("Pull request.");
        pr.profiles = {WritingProfile::AiCoding};
        settings.vocabulary.append(pr);
        settings.vocabulary.append(
            test::learnedEntry(QStringLiteral("pee are"), QStringLiteral("pr")));
        QVERIFY(!prepared(QStringLiteral("hello"), settings, {}, Target{}, settings.speech.language)
                     .refinementVocabulary.contains(QStringLiteral("pr")));
        QVERIFY(!speechTerms(settings, {}, Target{}).contains(QStringLiteral("pr")));
        const RunOverrides aiCoding{WritingProfile::AiCoding};
        QCOMPARE(prepared(QStringLiteral("pee are"), settings, {}, Target{}, settings.speech.language)
                     .bindingResult.boundText,
                 QStringLiteral("pee are"));
        QCOMPARE(prepared(QStringLiteral("pee are"), settings, aiCoding, Target{}, settings.speech.language)
                     .bindingResult.boundText,
                 QStringLiteral("pr"));
        QCOMPARE(prepared(QStringLiteral("hello"), settings, aiCoding, Target{}, settings.speech.language)
                     .refinementContext.vocabularyContext.value(QStringLiteral("pr")),
                 QStringLiteral("Pull request."));
        settings.vocabulary.removeLast();
        settings.vocabulary.removeLast();

        // A term that is not a key term goes to refinement only, even when a
        // correction writes it.
        settings.vocabulary = normalizeVocabularyEntries(settings.vocabulary);
        settings.vocabulary[2].keyTerm = false;
        settings.vocabulary.append(
            test::learnedEntry(QStringLiteral("speaker"), QStringLiteral("speecher")));
        QVERIFY(prepared(QStringLiteral("hello"), settings, {}, Target{}, settings.speech.language)
                    .refinementVocabulary.contains(QStringLiteral("Speecher"), Qt::CaseInsensitive));
        QVERIFY(!speechTerms(settings, {}, Target{}).contains(QStringLiteral("Speecher"),
                                                                                   Qt::CaseInsensitive));
        settings.vocabulary[2].keyTerm = true;
        settings.vocabulary.removeLast();

        const RunOverrides personalProfile{WritingProfile::Personal};
        const TranscriptPipelineResult personal =
            prepared(QStringLiteral("hello"), settings, personalProfile, Target{}, settings.speech.language);
        QCOMPARE(personal.refinementVocabulary,
                 (QStringList{QStringLiteral("Qt"), QStringLiteral("Lúcia"), QStringLiteral("Speecher")}));
        QVERIFY(personal.refinementContext.vocabularyContext.isEmpty());
        QCOMPARE(speechTerms(settings, personalProfile, Target{}),
                 (QStringList{QStringLiteral("Lúcia"), QStringLiteral("Speecher"), QStringLiteral("Qt")}));
    }

    // A built-in rule the profile switched away from its level's default
    // adds its sentence: switched on at Light, where no rule with an
    // on-sentence starts on, or off at High, where every rule with an
    // off-sentence starts on.
    void changedBuiltInRulesBecomeChangedSteps()
    {
        for (const BuiltInRule &rule : builtInRules()) {
            if (!rule.onSentence.isEmpty()) {
                QCOMPARE(changedStepsFor(QStringLiteral("light_cleanup"), rule.id, true), QStringList{rule.onSentence});
            }
            if (!rule.offSentence.isEmpty()) {
                QCOMPARE(changedStepsFor(QStringLiteral("strong_polish"), rule.id, false),
                         QStringList{rule.offSentence});
            }
        }
    }

    // A switch that matches the level's default adds nothing.
    void unchangedBuiltInRulesAddNoStep_data()
    {
        QTest::addColumn<QString>("level");
        QTest::addColumn<QString>("rule");
        QTest::addColumn<bool>("on");
        // None starts the rules Light does, the level it translates at.
        QTest::newRow("digits on at None") << QStringLiteral("none") << QStringLiteral("digits") << true;
        QTest::newRow("fillers off at Light") << QStringLiteral("light_cleanup") << QStringLiteral("fillers") << false;
        QTest::newRow("lowercase off") << QStringLiteral("strong_polish") << QStringLiteral("lowercase") << false;
    }

    void unchangedBuiltInRulesAddNoStep()
    {
        QFETCH(QString, level);
        QFETCH(QString, rule);
        QFETCH(bool, on);
        QCOMPARE(changedStepsFor(level, rule, on), QStringList());
    }

    // The built-in rules on for the profile at its level reach refinement by
    // id, the profile's switches included.
    void builtInRulesOnFollowTheLevelAndTheProfile_data()
    {
        QTest::addColumn<QString>("level");
        QTest::addColumn<bool>("fillersSwitchedOff");
        QTest::addColumn<bool>("fillers");
        QTest::addColumn<bool>("digits");
        QTest::newRow("Light") << QStringLiteral("light_cleanup") << false << false << true;
        QTest::newRow("Medium") << QStringLiteral("balanced") << false << true << true;
        QTest::newRow("Medium without fillers") << QStringLiteral("balanced") << true << false << true;
    }

    void builtInRulesOnFollowTheLevelAndTheProfile()
    {
        QFETCH(QString, level);
        QFETCH(bool, fillersSwitchedOff);
        QFETCH(bool, fillers);
        QFETCH(bool, digits);
        AppSettings settings;
        WritingProfileSettings profile{WritingProfile::Other, level};
        if (fillersSwitchedOff) {
            profile.rules.insert(QStringLiteral("fillers"), false);
        }
        settings.refinement.writingProfiles = {profile};
        const QStringList on = prepared(QStringLiteral("hello"), settings, {}, Target{}, settings.speech.language)
                                   .refinementContext.builtInRulesOn;
        QCOMPARE(on.contains(QStringLiteral("fillers")), fillers);
        QCOMPARE(on.contains(QStringLiteral("digits")), digits);
    }

    // codingAgent starts on in the AI coding profile alone, and either way
    // a profile can switch it.
    void theCodingAgentRuleFollowsTheProfile()
    {
        AppSettings settings;
        RunOverrides aiCoding;
        aiCoding.writingProfile = WritingProfile::AiCoding;
        const auto codingAgent = [&settings](const RunOverrides &run) {
            const TranscriptPipelineResult pipeline =
                prepared(QStringLiteral("hello"), settings, run, Target{}, settings.speech.language);
            return pipeline.refinementContext.codingAgent;
        };
        QVERIFY(codingAgent(aiCoding));
        QVERIFY(!codingAgent({}));
        for (WritingProfileSettings &profile : settings.refinement.writingProfiles) {
            profile.rules = {{QStringLiteral("codingAgent"), profile.profile != WritingProfile::AiCoding}};
        }
        QVERIFY(!codingAgent(aiCoding));
        QVERIFY(codingAgent({}));
    }

    // Translating needs refinement, so a profile set to None that has an
    // output language refines at Light, a selection edit too.
    void aProfileThatTranslatesRefinesEvenAtNone()
    {
        AppSettings settings;
        settings.refinement.writingProfiles = {
            {WritingProfile::Other, QStringLiteral("none"), QStringLiteral("none"), {}, QString(),
             QStringLiteral("Spanish")},
        };
        const TranscriptPipelineResult dictation =
            prepared(QStringLiteral("hello"), settings, {}, Target{}, settings.speech.language);
        QCOMPARE(dictation.refinementContext.outputLanguage, QStringLiteral("Spanish"));
        QCOMPARE(dictation.refinementSettings.style, QStringLiteral("light_cleanup"));

        Target selection;
        selection.selectedText = QStringLiteral("hola");
        selection.selectionStart = 0;
        selection.selectionEnd = 4;
        QCOMPARE(prepared(QStringLiteral("shorter"), settings, {}, selection, settings.speech.language).refinementSettings.style,
                 QStringLiteral("light_cleanup"));
    }

    void snippetDateAndTimeAreFilledAndSurviveRefinement()
    {
        AppSettings settings;
        settings.vocabulary = {
            test::replacementEntry(QStringLiteral("sign off"), QStringLiteral("Sent {date} at {time} {clipboard} {date")),
        };
        const auto expansionAt = [](const QDateTime &now) {
            return QStringLiteral("Sent %1 at %2 {clipboard} {date")
                .arg(QLocale().toString(now.date(), QLocale::ShortFormat),
                     QLocale().toString(now.time(), QLocale::ShortFormat));
        };

        const QString before = expansionAt(QDateTime::currentDateTime());
        const TranscriptPipelineResult pipeline = prepared(
            QStringLiteral("thanks sign off"), settings, {}, Target{}, settings.speech.language);
        const QString after = expansionAt(QDateTime::currentDateTime());
        const QString bound = pipeline.bindingResult.boundText;
        QVERIFY2(bound == QStringLiteral("thanks ") + before
                     || bound == QStringLiteral("thanks ") + after,
                 qPrintable(bound));

        // Refinement sees only the placeholder; the filled-in text comes back
        // through it, and through a phrase the model wrote out again.
        QCOMPARE(pipeline.refinementInput, QStringLiteral("thanks SPEECHER_BINDING_0"));
        const QString expansion = bound.mid(QStringLiteral("thanks ").size());
        QCOMPARE(TranscriptPipeline::restoreRefinedResult(pipeline,
                                                          QStringLiteral("Thanks. SPEECHER_BINDING_0")),
                 std::optional<QString>(QStringLiteral("Thanks. ") + expansion));
        QCOMPARE(TranscriptPipeline::restoreRefinedResult(pipeline, QStringLiteral("Sign off.")),
                 std::optional<QString>(expansion + QStringLiteral(".")));

        // A Learned Correction is not a Snippet: its braces stay as typed.
        settings.vocabulary = {test::learnedEntry(QStringLiteral("stamp"), QStringLiteral("{date}"))};
        QCOMPARE(prepared(QStringLiteral("stamp"), settings, {}, Target{}, settings.speech.language)
                     .bindingResult.boundText,
                 QStringLiteral("{date}"));
    }

    void selectionEditKeepsFirstLineIndentation()
    {
        const AppSettings settings;
        Target selection;
        selection.selectedText = QStringLiteral("return x;");
        selection.selectionStart = 0;
        selection.selectionEnd = 9;
        const TranscriptPipelineResult edit = prepared(
            QStringLiteral("rename x to value"), settings, {}, selection, settings.speech.language);
        QCOMPARE(TranscriptPipeline::restoreRefinedResult(edit, QStringLiteral("\n \n\t    return value;\n  \n")),
                 std::optional<QString>(QStringLiteral("\t    return value;")));

        const TranscriptPipelineResult dictation = prepared(
            QStringLiteral("hello"), settings, {}, Target{}, settings.speech.language);
        QCOMPARE(TranscriptPipeline::restoreRefinedResult(dictation, QStringLiteral("\n    Hello.\n")),
                 std::optional<QString>(QStringLiteral("Hello.")));
    }

    void selectionEditKeepsADocumentsPlaceholderText()
    {
        const AppSettings settings;
        Target selection;
        selection.selectedText = QStringLiteral("const auto token = \"SPEECHER_BINDING_0\";");
        selection.selectionStart = 0;
        selection.selectionEnd = selection.selectedText.size();
        const TranscriptPipelineResult edit = prepared(
            QStringLiteral("make it constexpr"), settings, {}, selection, settings.speech.language);
        QCOMPARE(TranscriptPipeline::restoreRefinedResult(
                     edit, QStringLiteral("constexpr auto token = \"SPEECHER_BINDING_0\";")),
                 std::optional<QString>(QStringLiteral("constexpr auto token = \"SPEECHER_BINDING_0\";")));
        QCOMPARE(TranscriptPipeline::restoreRefinedResult(
                     edit, QStringLiteral("constexpr auto token = \"SPEECHER_BINDING_1\";")),
                 std::nullopt);
        // A glued or cut-off copy of the document's placeholder is not it.
        for (const QString &mangled : {QStringLiteral("xSPEECHER_BINDING_0"), QStringLiteral("SPEECHER_BINDING_"),
                                       QStringLiteral("speecherbinding0y")}) {
            QCOMPARE(TranscriptPipeline::restoreRefinedResult(
                         edit, QStringLiteral("constexpr auto token = \"%1\";").arg(mangled)),
                     std::nullopt);
        }

        // A binding's placeholder that is also the document's text could be
        // restored over the document's literal, so the edit is refused.
        AppSettings withBinding;
        withBinding.vocabulary = {test::replacementEntry(QStringLiteral("my email"), QStringLiteral("efox@example.com"))};
        selection.selectedText = QStringLiteral("\"SPEECHER_BINDING_0 SPEECHER_BINDING_1\"");
        selection.selectionEnd = selection.selectedText.size();
        const TranscriptPipelineResult colliding = prepared(
            QStringLiteral("add my email above it"), withBinding, {}, selection, withBinding.speech.language);
        QCOMPARE(colliding.refinementInput, QStringLiteral("add SPEECHER_BINDING_0 above it"));
        QCOMPARE(TranscriptPipeline::restoreRefinedResult(
                     colliding, QStringLiteral("SPEECHER_BINDING_0\n\"SPEECHER_BINDING_0 SPEECHER_BINDING_1\"")),
                 std::nullopt);
    }

    void dictationAboutPlaceholdersKeepsThem()
    {
        const AppSettings settings;
        const TranscriptPipelineResult dictation = prepared(
            QStringLiteral("rename the speecher binding zero placeholder"), settings, {}, Target{},
            settings.speech.language);
        QCOMPARE(TranscriptPipeline::restoreRefinedResult(
                     dictation, QStringLiteral("Rename the speecher binding zero placeholder.")),
                 std::optional<QString>(QStringLiteral("Rename the speecher binding zero placeholder.")));
        QCOMPARE(TranscriptPipeline::restoreRefinedResult(
                     dictation, QStringLiteral("Rename the SPEECHER_BINDING_0 placeholder.")),
                 std::nullopt);
    }

    void audioCleanupPreservesNoBindForLocalBinding()
    {
        const auto style = QStringLiteral("strong_polish");
        RefinementContext context;
        context.bindingVocabulary = {QStringLiteral("my email"), QStringLiteral("my phone")};
        context.outputLanguage = QStringLiteral("Portuguese");
        const auto directive = QStringLiteral("don't bind that");
        const auto dropRequest = QStringLiteral("drop that request and keep the phrase as ordinary text");

        const auto audio = audioTranscriptionSystemPrompt(style, context, true);
        QVERIFY(audio.contains(QStringLiteral("put \"%1\" immediately after it").arg(directive)));
        QVERIFY(audio.contains(QStringLiteral("Keep those words in English")));
        QVERIFY(!audio.contains(dropRequest));
        const auto text = dictationRefinementSystemPrompt(style, context);
        QVERIFY(text.contains(dropRequest));
        QVERIFY(!text.contains(directive));
        QVERIFY(!audioTranscriptionSystemPrompt(style, context, false).contains(directive));

        context.customSystemPrompt = QStringLiteral("Keep it brief.");
        QVERIFY(audioTranscriptionSystemPrompt(style, context, true).contains(directive));

        DictationPlan plan;
        plan.settings.vocabulary = {
            replacementEntry(QStringLiteral("my email"), QStringLiteral("person@example.invalid")),
            replacementEntry(QStringLiteral("my phone"), QStringLiteral("555-0100")),
        };
        // A pause can break the line before or inside the request.
        for (const auto &request : {QStringLiteral(", don't bind that"), QStringLiteral("\ndon't bind that"),
                                    QStringLiteral(", don't\nbind that")}) {
            const auto result = TranscriptPipeline::prepare(
                QStringLiteral("Escreva my email%1, e depois escreva my phone.").arg(request),
                plan, {}, QStringLiteral("pt"), true);
            QCOMPARE(result.deliveryFallback, QStringLiteral("Escreva my email, e depois escreva 555-0100."));
            QCOMPARE(result.noBindPhrases, QStringList{QStringLiteral("my email")});
        }
    }
};

SPEECHER_TEST_SUITE(transcript_pipeline, TranscriptPipelineTests)

#include "test_transcript_pipeline.moc"
