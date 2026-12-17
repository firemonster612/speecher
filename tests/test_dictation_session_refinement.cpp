#include "common/test_prelude.h"
#include "common/vocabulary_entries.h"
#include "common/test_doubles.h"
#include "common/apps_fixtures.h"

#include <QScopeGuard>

using namespace speecher::test;

namespace {

// Every Writing Profile cleans up at level.
void setCleanupLevel(SettingsStore &settings, const QString &level)
{
    settings.edit([&level](AppSettings &draft) {
        for (WritingProfileSettings &profile : draft.refinement.writingProfiles) {
            profile.cleanupStrength = level;
        }
        return true;
    });
}

} // namespace

class DictationSessionRefinementTests : public QObject {
    Q_OBJECT

private slots:
    void speechLossWarningSurvivesRefinement_data()
    {
        QTest::addColumn<bool>("exhaustRecovery");
        QTest::addColumn<bool>("deliverySucceeds");
        QTest::newRow("reconnected") << false << true;
        QTest::newRow("exhausted") << true << true;
        QTest::newRow("delivery failed") << false << false;
    }

    void speechLossWarningSurvivesRefinement()
    {
        QFETCH(bool, exhaustRecovery);
        QFETCH(bool, deliverySucceeds);
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.services.order = {QStringLiteral("openai")}; return true; });
        setCleanupLevel(settings, QStringLiteral("light_cleanup"));
        FakeAudioInput audio;
        FakeMediaController media;
        FakeDelivery delivery;
        delivery.result.ok = deliverySucceeds;
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        FakeRefiner *refiner = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        registerFakeRefiner(registry, &refiner);
        DictationSession session(&settings, &audio, &media, &delivery, &registry);
        QSignalSpy status(&session, &DictationSession::statusChanged);
        session.startListening();
        QTRY_COMPARE(session.state(), DictationState::Listening);
        speech->emitPartialText(QStringLiteral("surviving words"));
        speech->emitFailure(QStringLiteral("stream closed"), true, SpeechPhase::Streaming);
        if (exhaustRecovery) {
            speech->emitFailure(QStringLiteral("stream closed"), true, SpeechPhase::Streaming);
            speech->emitFailure(QStringLiteral("stream closed"), true, SpeechPhase::Streaming);
        } else {
            session.stopListening();
        }
        QTRY_COMPARE(refiner->refineCalls, 1);
        refiner->emitCompletedText(QStringLiteral("Surviving words."));
        QCOMPARE(delivery.calls, 1);
        QTRY_COMPARE(delivery.answers, 1);
        QCOMPARE(session.lastTranscript(), QStringLiteral("Surviving words."));
        QVERIFY(session.lastMessage().contains(QStringLiteral("Part of the dictation may be missing")));
        QVERIFY(status.last().first().toString().contains(QStringLiteral("Part of the dictation may be missing")));
        if (deliverySucceeds) QTRY_COMPARE(session.state(), DictationState::Idle);
        session.startListening();
        QTRY_COMPARE(session.state(), DictationState::Listening);
        QVERIFY(session.lastTranscript().isEmpty());
        speech->emitFinalText(QStringLiteral("a complete new session"));
        session.stopListening();
        QTRY_COMPARE(refiner->refineCalls, 2);
        refiner->emitCompletedText(QStringLiteral("A complete new session."));
        QVERIFY(!session.lastMessage().contains(QStringLiteral("may be missing")));
    }

    void dictationSessionRefinesTranscript()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.services.order = {QStringLiteral("openai")}; return true; });
        setCleanupLevel(settings, QStringLiteral("light_cleanup"));
        settings.edit([](AppSettings &draft) { draft.vocabulary = {{QStringLiteral("Qt")}}; return true; });

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        FakeRefiner *refiner = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        registerFakeRefiner(registry, &refiner);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);
        QSignalSpy rawPreviewSpy(&session, &DictationSession::previewDisplayChanged);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFinalText(QStringLiteral("rough text"));
        refiner->autoComplete = true;
        refiner->autoCompleteText = QStringLiteral("Polished text.");
        session.stopListening();

        QTRY_COMPARE_WITH_TIMEOUT(refiner->refineCalls, 1, 1000);
        QCOMPARE(refiner->lastRawTranscript, QStringLiteral("rough text"));
        QCOMPARE(refiner->lastVocabulary, QStringList{QStringLiteral("Qt")});
        QCOMPARE(refiner->lastStyle, QStringLiteral("light_cleanup"));
        QTRY_COMPARE_WITH_TIMEOUT(delivery->calls, 1, 1000);
        QCOMPARE(delivery->lastText, QStringLiteral("Polished text."));
        QCOMPARE(rawPreviewSpy.last().at(0).toString(), QStringLiteral("rough text"));
    }

    void astraSpeechUsesTheFirstCleanupModel_data()
    {
        QTest::addColumn<QString>("provider");
        QTest::addColumn<QString>("model");
        QTest::addColumn<bool>("profileOverride");
        QTest::addColumn<bool>("onePass");
        QTest::addColumn<QString>("delivered");
        QTest::newRow("Astra cleanup") << "openai" << "gpt-6.3-astra" << false << true << "Cleaned in speech.";
        QTest::newRow("Luna cleanup") << "openai" << "gpt-6-luna" << false << false << "Cleaned by the refiner.";
        QTest::newRow("Claude before Astra") << "anthropic" << "gpt-6.3-astra" << false << false << "Cleaned by the refiner.";
        QTest::newRow("Writing Profile chooses Luna") << "openai" << "gpt-6.3-astra" << true << false << "Cleaned by the refiner.";
    }

    void astraSpeechUsesTheFirstCleanupModel()
    {
        QFETCH(QString, provider);
        QFETCH(QString, model);
        QFETCH(bool, profileOverride);
        QFETCH(bool, onePass);
        QFETCH(QString, delivered);
        const QString astra = QStringLiteral("chatgpt-astra");
        const QString openAi = QStringLiteral("openai");
        SettingsStore settings;
        settings.raw().clear();
        QVERIFY(settings.edit([&](AppSettings &draft) {
            draft.speech.services.order = {astra};
            draft.refinement.services = draft.refinement.services.withMain(openAi).withMain(provider);
            draft.refinement.services.choice(openAi).model = model;
            draft.refinement.services.choice(openAi).effort = QStringLiteral("high");
            if (profileOverride) {
                WritingProfileSettings work{WritingProfile::Work};
                work.refinementFirst = ServiceChoice{openAi, QStringLiteral("gpt-6-luna")};
                draft.refinement.writingProfiles = {work};
                draft.apps.apps = {idApp(QStringLiteral("firefox"), WritingProfile::Work)};
            }
            return true;
        }));
        setCleanupLevel(settings, QStringLiteral("light_cleanup"));
        FakeAudioInput audio;
        FakeMediaController media;
        FakeDelivery delivery;
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        FakeRefiner *refiner = nullptr;
        registerFakeSpeechProvider(registry, &speech, astra);
        registerFakeRefiner(registry, &refiner, provider);
        FakeTargetProvider target;
        target.target.applicationId = QStringLiteral("firefox");
        DictationSession session(&settings, &audio, &media, &target, &delivery, &registry);

        session.startListening();
        QTRY_COMPARE(session.state(), DictationState::Listening);
        QCOMPARE(speech->lastCleanup.has_value(), onePass);
        if (onePass) {
            QCOMPARE(speech->lastCleanup->effort, QStringLiteral("high"));
        }
        refiner->autoComplete = true;
        refiner->autoCompleteText = QStringLiteral("Cleaned by the refiner.");
        speech->onFinishInput = [speech, onePass] {
            speech->emitAttemptText(onePass ? QStringLiteral("Cleaned in speech.") : QStringLiteral("rough text"));
        };
        session.stopListening();

        QTRY_COMPARE(delivery.calls, 1);
        QCOMPARE(delivery.lastText, delivered);
        QCOMPARE(refiner->refineCalls, onePass ? 0 : 1);
        if (!onePass) {
            QCOMPARE(refiner->lastRawTranscript, QStringLiteral("rough text"));
        }
    }

    void dictationSessionStreamsRefinementPreviewWhileRefining_data()
    {
        QTest::addColumn<bool>("transcriptionPreview");
        QTest::addColumn<bool>("refinementPreview");
        QTest::newRow("both") << true << true;
        QTest::newRow("transcription only") << true << false;
        QTest::newRow("refinement only") << false << true;
        QTest::newRow("neither") << false << false;
    }

    void dictationSessionStreamsRefinementPreviewWhileRefining()
    {
        QFETCH(bool, transcriptionPreview);
        QFETCH(bool, refinementPreview);
        SettingsStore settings;
        settings.raw().clear();
        settings.raw().setValue("ui/transcriptionPreviewEnabled", transcriptionPreview);
        settings.raw().setValue("ui/refinementPreviewEnabled", refinementPreview);
        settings.edit([](AppSettings &draft) { draft.refinement.services.order = {QStringLiteral("openai")}; return true; });
        setCleanupLevel(settings, QStringLiteral("light_cleanup"));

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        FakeRefiner *refiner = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        registerFakeRefiner(registry, &refiner);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);
        QSignalSpy rawPreviewSpy(&session, &DictationSession::previewDisplayChanged);
        QSignalSpy transcriptSpy(&session, &DictationSession::previewChanged);
        QSignalSpy refinementPreviewSpy(&session,
                                        &DictationSession::popupRefinementPreviewChanged);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFinalText(QStringLiteral("rough text"));
        QCOMPARE(rawPreviewSpy.last().at(0).toString(),
                 transcriptionPreview ? QStringLiteral("rough text") : QString());
        QCOMPARE(transcriptSpy.last().at(0).toString(), QStringLiteral("rough text"));
        session.stopListening();
        QTRY_COMPARE_WITH_TIMEOUT(refiner->refineCalls, 1, 1000);

        refiner->emitDeltaText(QStringLiteral("Polished "));
        refiner->emitDeltaText(QStringLiteral("text arriving now."));
        QCOMPARE(refinementPreviewSpy.count(), 2);
        QCOMPARE(refinementPreviewSpy.last().at(0).toString(),
                 refinementPreview ? QStringLiteral("Polished text arriving now.") : QString());

        refiner->emitCompletedText(QStringLiteral("Polished text arriving now."));
        QTRY_COMPARE_WITH_TIMEOUT(delivery->calls, 1, 1000);
        QCOMPARE(delivery->lastText, QStringLiteral("Polished text arriving now."));
        refiner->emitDeltaText(QStringLiteral("late"));
        QCOMPARE(refinementPreviewSpy.count(), 2);
    }

    void dictationSessionHidesBindingPlaceholdersInRefinementPreview()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.services.order = {QStringLiteral("openai")}; return true; });
        setCleanupLevel(settings, QStringLiteral("light_cleanup"));
        QVERIFY(settings.edit([](AppSettings &draft) {
            draft.vocabulary.append(test::replacementEntry(QStringLiteral("my email"), QStringLiteral("efox@example.com")));
            return true;
        }));

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        FakeRefiner *refiner = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        registerFakeRefiner(registry, &refiner);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);
        QSignalSpy refinementPreviewSpy(&session,
                                        &DictationSession::popupRefinementPreviewChanged);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFinalText(QStringLiteral("please send my email to Alex"));
        session.stopListening();
        QTRY_COMPARE_WITH_TIMEOUT(refiner->refineCalls, 1, 1000);

        // A placeholder still streaming in stays hidden...
        refiner->emitDeltaText(QStringLiteral("Please send SPEECHER_BIN"));
        QCOMPARE(refinementPreviewSpy.last().at(0).toString(),
                 QStringLiteral("Please send"));
        // ...even once it parses, because more digits could follow...
        refiner->emitDeltaText(QStringLiteral("DING_0"));
        QCOMPARE(refinementPreviewSpy.last().at(0).toString(),
                 QStringLiteral("Please send"));
        // ...and is shown restored once the stream moves past it.
        refiner->emitDeltaText(QStringLiteral(" to Alex."));
        QCOMPARE(refinementPreviewSpy.last().at(0).toString(),
                 QStringLiteral("Please send efox@example.com to Alex."));
    }

    void selectionEditReviewFollowsTheLiveSetting_data()
    {
        QTest::addColumn<bool>("followUp");
        QTest::addColumn<QString>("whileReadingTheTarget");
        QTest::newRow("first instruction") << false << QString();
        QTest::newRow("follow-up") << true << QString();
        QTest::newRow("follow-up, stopped while Replace reads the Target") << true << QStringLiteral("stop");
        QTest::newRow("follow-up, cancelled while Replace reads the Target") << true << QStringLiteral("cancel");
    }

    // Like the other UI settings, turning the review off applies to a
    // selection edit already under way. A follow-up's edit then ends the
    // review as Replace would, counting every instruction, and a stop or
    // cancel while it reads the Target acts as it does on a manual Replace.
    void selectionEditReviewFollowsTheLiveSetting()
    {
        QFETCH(bool, followUp);
        QFETCH(QString, whileReadingTheTarget);
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) {
            draft.refinement.services.order = {QStringLiteral("openai")};
            draft.history.keeps = HistoryKeep::Text;
            return true;
        });
        FakeAudioInput audio;
        FakeMediaController media;
        FakeTargetProvider target;
        target.target.applicationId = QStringLiteral("org.kde.kate");
        target.target.selectedText = QStringLiteral("the release is tomorrow");
        target.target.selectionStart = 0;
        target.target.selectionEnd = 23;
        FakeDelivery delivery;
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        FakeRefiner *refiner = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        registerFakeRefiner(registry, &refiner);
        DictationSession session(&settings, &audio, &media, &target, &delivery, &registry);
        QSignalSpy recorded(&session, &DictationSession::dictationFinished);
        bool acted = false;
        const auto turnReviewOff = [&settings] {
            settings.edit([](AppSettings &draft) {
                draft.ui.selectionEditReviewEnabled = false;
                return true;
            });
        };

        session.startListening();
        QTRY_COMPARE(session.state(), DictationState::Listening);
        if (!followUp) {
            turnReviewOff();
        }
        speech->emitFinalText(QStringLiteral("make it louder"));
        session.stopListening();
        QTRY_COMPARE(refiner->refineCalls, 1);
        refiner->emitCompletedText(QStringLiteral("THE RELEASE IS TOMORROW"));
        if (followUp) {
            QCOMPARE(session.state(), DictationState::Reviewing);
            session.toggle();
            QTRY_COMPARE(session.state(), DictationState::Listening);
            speech->emitFinalText(QStringLiteral("and excited"));
            session.stopListening();
            QTRY_COMPARE(refiner->refineCalls, 2);
            turnReviewOff();
            if (!whileReadingTheTarget.isEmpty()) {
                target.onCapture = [&] {
                    if (std::exchange(acted, true)) {
                        return;
                    }
                    if (whileReadingTheTarget == QStringLiteral("stop")) {
                        session.stopListening();
                    } else {
                        session.cancel();
                    }
                };
            }
            refiner->emitCompletedText(QStringLiteral("THE RELEASE IS TOMORROW!"));
        }

        QCOMPARE(acted, !whileReadingTheTarget.isEmpty());
        QVERIFY(!session.reviewUp());
        if (whileReadingTheTarget == QStringLiteral("cancel")) {
            // Keep original, as a cancel during a manual Replace.
            QCOMPARE(session.state(), DictationState::Idle);
            QCOMPARE(delivery.calls, 0);
            QCOMPARE(recorded.count(), 0);
            return;
        }
        QTRY_COMPARE(delivery.calls, 1);
        QTRY_COMPARE(delivery.answers, 1);
        QCOMPARE(delivery.lastText, followUp ? QStringLiteral("THE RELEASE IS TOMORROW!")
                                             : QStringLiteral("THE RELEASE IS TOMORROW"));
        QVERIFY(!session.reviewUp());
        QVERIFY(session.state() != DictationState::Reviewing);
        QCOMPARE(recorded.count(), 1);
        QCOMPARE(recorded.first().first().value<HistoryEntry>().stats.words, followUp ? 5 : 3);
    }

    void dictationSessionEditsSelectedTextFromSpokenInstructions()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) {
            draft.ui.selectionEditReviewEnabled = false;
            draft.refinement.services.order = {QStringLiteral("openai")};
            return true;
        });
        settings.edit([](AppSettings &draft) { draft.vocabulary = {{QStringLiteral("Speecher")}}; return true; });
        settings.edit([](AppSettings &draft) {
            draft.refinement.writingProfiles = {
                {WritingProfile::Work, QStringLiteral("strong_polish"), QStringLiteral("formal")},
                {WritingProfile::Email, QStringLiteral("balanced"), QStringLiteral("excited")},
                {WritingProfile::Personal, QStringLiteral("light_cleanup"), QStringLiteral("casual")},
                {WritingProfile::Other, QStringLiteral("balanced"), QStringLiteral("none")},
            };
            return true;
        });

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto target = std::make_unique<FakeTargetProvider>();
        target->target.applicationId = QStringLiteral("org.mozilla.Thunderbird");
        target->target.category = AppCategory::Email;
        target->target.selectedText = QStringLiteral("the release is tomorrow");
        target->target.selectionStart = 10;
        target->target.selectionEnd = 33;
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        FakeRefiner *refiner = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        registerFakeRefiner(registry, &refiner);
        DictationSession session(&settings,
                                 audio.get(),
                                 media.get(),
                                 target.get(),
                                 delivery.get(),
                                 &registry);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFinalText(QStringLiteral("Make this more confident and add a greeting"));
        refiner->autoComplete = true;
        refiner->autoCompleteText = QStringLiteral("Hello team—the release is tomorrow!");
        session.stopListening();

        QTRY_COMPARE_WITH_TIMEOUT(refiner->refineCalls, 1, 1000);
        QCOMPARE(refiner->lastRawTranscript,
                 QStringLiteral("Make this more confident and add a greeting"));
        QCOMPARE(refiner->lastVocabulary, QStringList{QStringLiteral("Speecher")});
        QVERIFY(refiner->lastContext.editSelection);
        QCOMPARE(refiner->lastContext.target.selectedText,
                 QStringLiteral("the release is tomorrow"));
        QCOMPARE(refiner->lastContext.writingProfile, WritingProfile::Email);
        QCOMPARE(refiner->lastContext.tone, QStringLiteral("excited"));
        QTRY_COMPARE_WITH_TIMEOUT(delivery->calls, 1, 1000);
        QCOMPARE(delivery->lastText,
                 QStringLiteral("Hello team—the release is tomorrow!"));
        QCOMPARE(delivery->lastTarget.selectionStart, 10);
        QCOMPARE(delivery->lastTarget.selectionEnd, 33);
    }

    void selectionEditWaitsForReplace()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.services.order = {QStringLiteral("openai")}; return true; });
        FakeAudioInput audio;
        FakeMediaController media;
        FakeTargetProvider target;
        target.target.applicationId = QStringLiteral("org.kde.kate");
        target.target.selectedText = QStringLiteral("Move the standup to Wednesday.");
        target.target.selectionStart = 4;
        target.target.selectionEnd = 34;
        FakeDelivery delivery;
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        FakeRefiner *refiner = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        registerFakeRefiner(registry, &refiner);
        DictationSession session(&settings, &audio, &media, &target, &delivery, &registry);
        session.setReviewKeys({QStringLiteral("Esc"), QStringLiteral("Enter")});
        QSignalSpy reviews(&session, &DictationSession::popupSelectionEditReviewRequested);

        session.startListening();
        QTRY_COMPARE(session.state(), DictationState::Listening);
        speech->emitFinalText(QStringLiteral("make it Thursday"));
        session.stopListening();
        QTRY_COMPARE(refiner->refineCalls, 1);
        refiner->emitCompletedText(QStringLiteral("Move the standup to Thursday."));

        QCOMPARE(session.state(), DictationState::Reviewing);
        QCOMPARE(delivery.calls, 0);
        QCOMPARE(reviews.count(), 1);
        const auto review = reviews.first().first().value<SelectionEditReview>();
        QCOMPARE(review.instruction, QStringLiteral("“make it Thursday”"));
        QCOMPARE(review.summary, QStringLiteral("1 change"));
        QCOMPARE(review.keys.replace, QStringLiteral("Enter"));
        // Keys the controller lets go of leave the buttons at once.
        session.setReviewKeys({QStringLiteral("Esc"), QString()});
        QCOMPARE(reviews.count(), 2);
        QVERIFY(reviews.last().first().value<SelectionEditReview>().keys.replace.isEmpty());

        session.replaceSelection();
        QCOMPARE(delivery.calls, 1);
        QTRY_COMPARE(delivery.answers, 1);
        QCOMPARE(delivery.lastText, QStringLiteral("Move the standup to Thursday."));
        QCOMPARE(delivery.lastTarget.selectionStart, 4);
        // Kate is a code editor, which sets no steps or keys of its own.
        QCOMPARE(delivery.lastPasting, PastingChoice{});
        QCOMPARE(session.lastMessage(), QStringLiteral("Sent to the app"));
    }

    void replaceWaitsForTheTargetToBeRead_data()
    {
        QTest::addColumn<QString>("meanwhile");
        QTest::newRow("Replace again") << QStringLiteral("replace");
        QTest::newRow("cancel") << QStringLiteral("cancel");
    }

    // Replace reads the Target before it delivers, and the answer can come
    // later. Pressed again meanwhile, it still delivers once; a cancel
    // meanwhile keeps the original, the late answer counting for nothing.
    void replaceWaitsForTheTargetToBeRead()
    {
        QFETCH(QString, meanwhile);
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.services.order = {QStringLiteral("openai")}; return true; });
        FakeAudioInput audio;
        FakeMediaController media;
        FakeTargetProvider target;
        target.target.applicationId = QStringLiteral("org.kde.kate");
        target.target.selectedText = QStringLiteral("Move the standup to Wednesday.");
        target.target.selectionStart = 4;
        target.target.selectionEnd = 34;
        FakeDelivery delivery;
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        FakeRefiner *refiner = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        registerFakeRefiner(registry, &refiner);
        DictationSession session(&settings, &audio, &media, &target, &delivery, &registry);

        session.startListening();
        QTRY_COMPARE(session.state(), DictationState::Listening);
        speech->emitFinalText(QStringLiteral("make it Thursday"));
        session.stopListening();
        QTRY_COMPARE(refiner->refineCalls, 1);
        refiner->emitCompletedText(QStringLiteral("Move the standup to Thursday."));
        QCOMPARE(session.state(), DictationState::Reviewing);

        target.holdsFocusMatch = true;
        session.replaceSelection();
        QCOMPARE(session.state(), DictationState::Reviewing);
        QCOMPARE(delivery.calls, 0);
        if (meanwhile == QLatin1String("replace")) {
            session.replaceSelection();
        } else {
            session.cancel();
            QCOMPARE(session.state(), DictationState::Idle);
        }
        target.answerFocusMatch();
        QTest::qWait(20);
        if (meanwhile == QLatin1String("replace")) {
            QCOMPARE(delivery.calls, 1);
            QCOMPARE(delivery.lastText, QStringLiteral("Move the standup to Thursday."));
        } else {
            QCOMPARE(delivery.calls, 0);
            QCOMPARE(session.state(), DictationState::Idle);
        }
    }

    // A follow-up is dictated as a session of its own, edits the revision
    // under review rather than the selection, and comes back as a review
    // against the original selection.
    void followUpEditsTheRevisionUnderReview()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) {
            draft.refinement.services.order = {QStringLiteral("openai")};
            draft.history.keeps = HistoryKeep::Text;
            return true;
        });
        FakeAudioInput audio;
        FakeMediaController media;
        FakeTargetProvider target;
        target.target.applicationId = QStringLiteral("org.kde.kate");
        target.target.selectedText = QStringLiteral("Move the standup to Wednesday.");
        target.target.selectionStart = 4;
        target.target.selectionEnd = 34;
        FakeDelivery delivery;
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        FakeRefiner *refiner = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        registerFakeRefiner(registry, &refiner);
        DictationSession session(&settings, &audio, &media, &target, &delivery, &registry);
        QSignalSpy reviews(&session, &DictationSession::popupSelectionEditReviewRequested);
        QSignalSpy recorded(&session, &DictationSession::dictationFinished);
        const auto lastReview = [&reviews] { return reviews.last().first().value<SelectionEditReview>(); };

        session.startListening();
        QTRY_COMPARE(session.state(), DictationState::Listening);
        speech->emitFinalText(QStringLiteral("make it Thursday"));
        session.stopListening();
        QTRY_COMPARE(refiner->refineCalls, 1);
        refiner->emitCompletedText(QStringLiteral("Move the standup to Thursday."));
        QCOMPARE(session.state(), DictationState::Reviewing);
        const int capturesBefore = target.captureCalls;

        session.toggle();
        QVERIFY(lastReview().following);
        QTRY_COMPARE(session.state(), DictationState::Listening);
        speech->emitFinalText(QStringLiteral("actually make it Friday"));
        session.stopListening();
        QTRY_COMPARE(refiner->refineCalls, 2);
        // The follow-up edits the revision, and the Target is not read again.
        QCOMPARE(refiner->lastContext.target.selectedText, QStringLiteral("Move the standup to Thursday."));
        QCOMPARE(refiner->lastRawTranscript, QStringLiteral("actually make it Friday"));
        QCOMPARE(target.captureCalls, capturesBefore);
        refiner->emitCompletedText(QStringLiteral("Move the standup to Friday."));

        QCOMPARE(session.state(), DictationState::Reviewing);
        const SelectionEditReview review = lastReview();
        QVERIFY(!review.following);
        QCOMPARE(review.instruction, QStringLiteral("“make it Thursday” then “actually make it Friday”"));
        // Against the original selection: Wednesday became Friday.
        QCOMPARE(review.summary, QStringLiteral("1 change"));
        QVERIFY(session.reviewUp());
        QCOMPARE(delivery.calls, 0);

        session.replaceSelection();
        QVERIFY(!session.reviewUp());
        QCOMPARE(delivery.calls, 1);
        QTRY_COMPARE(delivery.answers, 1);
        QCOMPARE(delivery.lastText, QStringLiteral("Move the standup to Friday."));
        QCOMPARE(delivery.lastTarget.selectionStart, 4);
        // Insights counts every instruction spoken for the edit.
        QCOMPARE(recorded.count(), 1);
        QCOMPARE(recorded.first().first().value<HistoryEntry>().stats.words, 7);
        QCOMPARE(recorded.first().first().value<HistoryEntry>().stats.refinementProviders,
                 QStringList{QStringLiteral("openai")});
    }

    // Replace reads the Target again, and on KDE that can wait in a nested event
    // loop where a cancel, a follow-up press or a second Enter acts on the
    // review first. The edit is delivered at most once.
    void replaceYieldsToWhatEndsTheReviewWhileItReadsTheTarget_data()
    {
        QTest::addColumn<QString>("action");
        QTest::addColumn<int>("state");
        QTest::addColumn<int>("deliveries");
        QTest::newRow("cancel") << QStringLiteral("cancel") << int(DictationState::Idle) << 0;
        QTest::newRow("follow-up") << QStringLiteral("follow-up") << int(DictationState::Starting) << 0;
        QTest::newRow("replace again") << QStringLiteral("replace") << int(DictationState::Delivering) << 1;
    }

    void replaceYieldsToWhatEndsTheReviewWhileItReadsTheTarget()
    {
        QFETCH(QString, action);
        QFETCH(int, state);
        QFETCH(int, deliveries);
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.services.order = {QStringLiteral("openai")}; return true; });
        FakeAudioInput audio;
        FakeMediaController media;
        FakeTargetProvider target;
        target.target.applicationId = QStringLiteral("org.kde.kate");
        target.target.selectedText = QStringLiteral("Move the standup to Wednesday.");
        target.target.selectionStart = 4;
        target.target.selectionEnd = 34;
        FakeDelivery delivery;
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        FakeRefiner *refiner = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        registerFakeRefiner(registry, &refiner);
        DictationSession session(&settings, &audio, &media, &target, &delivery, &registry);

        session.startListening();
        QTRY_COMPARE(session.state(), DictationState::Listening);
        speech->emitFinalText(QStringLiteral("make it Thursday"));
        session.stopListening();
        QTRY_COMPARE(refiner->refineCalls, 1);
        refiner->emitCompletedText(QStringLiteral("Move the standup to Thursday."));
        QCOMPARE(session.state(), DictationState::Reviewing);

        bool acted = false;
        target.onCapture = [&] {
            if (std::exchange(acted, true)) {
                return;
            }
            if (action == QStringLiteral("cancel")) {
                session.cancel();
            } else if (action == QStringLiteral("follow-up")) {
                session.toggle();
            } else {
                session.replaceSelection();
            }
        };
        session.replaceSelection();
        QCOMPARE(int(session.state()), state);
        QCOMPARE(delivery.calls, deliveries);
    }

    void aFollowUpThatComesToNothingLeavesTheReview_data()
    {
        QTest::addColumn<QString>("how");
        QTest::newRow("cancelled while listening") << QStringLiteral("cancel");
        // Push-to-talk starts rather than toggles.
        QTest::newRow("started by push-to-talk, then cancelled") << QStringLiteral("push-to-talk");
        QTest::newRow("refinement failed") << QStringLiteral("refinement");
        QTest::newRow("nothing heard") << QStringLiteral("silence");
        QTest::newRow("stopped while refining") << QStringLiteral("stop refining");
    }

    void aFollowUpThatComesToNothingLeavesTheReview()
    {
        QFETCH(QString, how);
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.services.order = {QStringLiteral("openai")}; return true; });
        FakeAudioInput audio;
        FakeMediaController media;
        FakeTargetProvider target;
        target.target.applicationId = QStringLiteral("org.kde.kate");
        target.target.selectedText = QStringLiteral("Move the standup to Wednesday.");
        target.target.selectionStart = 0;
        target.target.selectionEnd = 30;
        FakeDelivery delivery;
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        FakeRefiner *refiner = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        registerFakeRefiner(registry, &refiner);
        DictationSession session(&settings, &audio, &media, &target, &delivery, &registry);
        QSignalSpy reviews(&session, &DictationSession::popupSelectionEditReviewRequested);
        QSignalSpy errors(&session, &DictationSession::popupErrorRequested);

        session.startListening();
        QTRY_COMPARE(session.state(), DictationState::Listening);
        speech->emitFinalText(QStringLiteral("make it Thursday"));
        session.stopListening();
        QTRY_COMPARE(refiner->refineCalls, 1);
        refiner->emitCompletedText(QStringLiteral("Move the standup to Thursday."));
        const SelectionEditReview before = reviews.last().first().value<SelectionEditReview>();

        if (how == QStringLiteral("push-to-talk")) {
            session.startListening();
        } else {
            session.toggle();
        }
        QTRY_COMPARE(session.state(), DictationState::Listening);
        if (how == QStringLiteral("cancel") || how == QStringLiteral("push-to-talk")) {
            session.cancel();
        } else if (how == QStringLiteral("stop refining")) {
            speech->emitFinalText(QStringLiteral("actually make it Friday"));
            session.stopListening();
            QTRY_COMPARE(refiner->refineCalls, 2);
            session.toggle();
        } else if (how == QStringLiteral("refinement")) {
            speech->emitFinalText(QStringLiteral("actually make it Friday"));
            session.stopListening();
            QTRY_COMPARE(refiner->refineCalls, 2);
            refiner->emitFailure(QStringLiteral("refinement unavailable"));
        } else {
            session.stopListening();
        }

        QTRY_COMPARE(session.state(), DictationState::Reviewing);
        const SelectionEditReview after = reviews.last().first().value<SelectionEditReview>();
        QVERIFY(!after.following);
        QCOMPARE(after.instruction, before.instruction);
        QCOMPARE(after.runs, before.runs);
        QVERIFY(session.reviewUp());
        QCOMPARE(errors.count(), 0);
        session.replaceSelection();
        QCOMPARE(delivery.lastText, QStringLiteral("Move the standup to Thursday."));
    }

    // What a failed follow-up met is not the revision kept: its receipt is
    // the one that revision would have had.
    void aFailedFollowUpLeavesTheKeptRevisionsReceipt()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.services.order = {QStringLiteral("openai")}; return true; });
        FakeAudioInput audio;
        FakeMediaController media;
        FakeTargetProvider target;
        target.target.applicationId = QStringLiteral("org.kde.kate");
        target.target.selectedText = QStringLiteral("Move the standup to Wednesday.");
        target.target.selectionStart = 0;
        target.target.selectionEnd = 30;
        FakeDelivery delivery;
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        FakeRefiner *refiner = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        registerFakeRefiner(registry, &refiner);
        DictationSession session(&settings, &audio, &media, &target, &delivery, &registry);
        session.startListening();
        QTRY_COMPARE(session.state(), DictationState::Listening);
        speech->emitFinalText(QStringLiteral("make it Thursday"));
        session.stopListening();
        QTRY_COMPARE(refiner->refineCalls, 1);
        refiner->emitCompletedText(QStringLiteral("Move the standup to Thursday."));

        session.toggle();
        QTRY_COMPARE(session.state(), DictationState::Listening);
        speech->emitPartialText(QStringLiteral("actually Friday"));
        speech->emitFailure(QStringLiteral("connection lost"));
        QTRY_COMPARE(refiner->refineCalls, 2);
        refiner->emitFailure(QStringLiteral("refinement unavailable"));
        QCOMPARE(session.state(), DictationState::Reviewing);
        session.replaceSelection();
        QTRY_COMPARE(delivery.answers, 1);
        QCOMPARE(delivery.lastText, QStringLiteral("Move the standup to Thursday."));
        QCOMPARE(session.lastMessage(), QStringLiteral("Sent to the app"));
    }

    void selectionEditReviewEndsWithoutReplacing_data()
    {
        QTest::addColumn<bool>("selectionMoved");
        QTest::addColumn<bool>("focusMoved");
        QTest::addColumn<bool>("appHasSteps");
        QTest::newRow("keep original") << false << false << false;
        QTest::newRow("selection changed, then replace") << true << false << false;
        // Another control with the same selection is still not the one the
        // edit was made in.
        QTest::newRow("another control focused, then replace") << false << true << false;
        // Steps of the App's own still give way to the clipboard.
        QTest::newRow("selection changed in an app with its own steps") << true << false << true;
    }

    // Keep original leaves the selection alone and says nothing. Replace after
    // the selection moved must not paste over the new one: the edit goes to
    // the clipboard and the receipt says why.
    void selectionEditReviewEndsWithoutReplacing()
    {
        QFETCH(bool, selectionMoved);
        QFETCH(bool, focusMoved);
        QFETCH(bool, appHasSteps);
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([appHasSteps](AppSettings &draft) {
            draft.refinement.services.order = {QStringLiteral("openai")};
            for (AppTypeSettings &type : draft.apps.types) {
                if (appHasSteps && type.id == appCategoryName(AppCategory::CodeEditor)) {
                    type.pasting.steps = DeliverySteps{.insert = true, .press = true, .keep = false};
                }
            }
            return true;
        });
        FakeAudioInput audio;
        FakeMediaController media;
        FakeTargetProvider target;
        target.target.applicationId = QStringLiteral("org.kde.kate");
        target.target.selectedText = QStringLiteral("Keep this original text");
        target.target.selectionStart = 0;
        target.target.selectionEnd = 23;
        FakeDelivery delivery;
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        FakeRefiner *refiner = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        registerFakeRefiner(registry, &refiner);
        DictationSession session(&settings, &audio, &media, &target, &delivery, &registry);
        QSignalSpy hidden(&session, &DictationSession::popupHideRequested);
        QSignalSpy messages(&session, &DictationSession::popupMessageRequested);

        session.startListening();
        QTRY_COMPARE(session.state(), DictationState::Listening);
        speech->emitFinalText(QStringLiteral("make this shorter"));
        session.stopListening();
        QTRY_COMPARE(refiner->refineCalls, 1);
        refiner->emitCompletedText(QStringLiteral("Keep the original"));
        QCOMPARE(session.state(), DictationState::Reviewing);

        if (!selectionMoved && !focusMoved) {
            session.cancel();
            QCOMPARE(session.state(), DictationState::Idle);
            QCOMPARE(delivery.calls, 0);
            QCOMPARE(hidden.count(), 1);
            QCOMPARE(messages.count(), 0);
            QVERIFY(!session.reviewUp());
            return;
        }
        if (selectionMoved) {
            target.target.selectedText.clear();
            target.target.selectionStart = target.target.selectionEnd = 7;
        }
        target.focused = !focusMoved;
        session.replaceSelection();
        QCOMPARE(delivery.calls, 1);
        QTRY_COMPARE(delivery.answers, 1);
        QCOMPARE(delivery.lastText, QStringLiteral("Keep the original"));
        QCOMPARE(deliveryPlan(delivery.lastSettings.steps, delivery.lastPasting).steps,
                 (DeliverySteps{.insert = false, .press = false, .keep = true}));
        QCOMPARE(session.lastMessage(), QStringLiteral("Sent to the app • Your selection changed"));
    }

    // Speech that dropped after the instruction was heard leaves the session
    // ready to paste the raw words, but a refined edit replaced is no fallback.
    void aReviewedEditAfterSpeechDroppedIsNotTheRawTranscript()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.services.order = {QStringLiteral("openai")}; return true; });
        FakeAudioInput audio;
        FakeMediaController media;
        FakeTargetProvider target;
        target.target.applicationId = QStringLiteral("org.kde.kate");
        target.target.selectedText = QStringLiteral("the release is tomorrow");
        target.target.selectionStart = 0;
        target.target.selectionEnd = 23;
        FakeDelivery delivery;
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        FakeRefiner *refiner = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        registerFakeRefiner(registry, &refiner);
        DictationSession session(&settings, &audio, &media, &target, &delivery, &registry);

        session.startListening();
        QTRY_COMPARE(session.state(), DictationState::Listening);
        speech->emitPartialText(QStringLiteral("make it friday"));
        for (int failure = 0; failure < 3; ++failure) {
            speech->emitFailure(QStringLiteral("stream closed"), true, SpeechPhase::Streaming);
        }
        QTRY_COMPARE(refiner->refineCalls, 1);
        refiner->emitCompletedText(QStringLiteral("The release is Friday."));
        QCOMPARE(session.state(), DictationState::Reviewing);
        session.replaceSelection();
        QCOMPARE(delivery.calls, 1);
        QVERIFY(!session.lastMessage().contains(QStringLiteral("Used raw transcript")));
    }

    // Text selected in a page or a terminal's output can't be replaced, so
    // dictating there is plain dictation, not an edit of it.
    void aSelectionInReadOnlyTextIsNoEdit()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.services.order = {QStringLiteral("openai")}; return true; });
        setCleanupLevel(settings, QStringLiteral("light_cleanup"));
        FakeAudioInput audio;
        FakeMediaController media;
        FakeTargetProvider target;
        target.target.applicationId = QStringLiteral("firefox");
        target.target.selectedText = QStringLiteral("a sentence on a web page");
        target.target.selectionStart = 0;
        target.target.selectionEnd = 24;
        target.target.editable = false;
        FakeDelivery delivery;
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        FakeRefiner *refiner = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        registerFakeRefiner(registry, &refiner);
        DictationSession session(&settings, &audio, &media, &target, &delivery, &registry);
        QSignalSpy reviews(&session, &DictationSession::popupSelectionEditReviewRequested);

        session.startListening();
        QTRY_COMPARE(session.state(), DictationState::Listening);
        speech->emitFinalText(QStringLiteral("hello there"));
        session.stopListening();
        QTRY_COMPARE(refiner->refineCalls, 1);
        QVERIFY(!refiner->lastContext.editSelection);
        refiner->emitCompletedText(QStringLiteral("Hello there."));
        QCOMPARE(reviews.count(), 0);
        QCOMPARE(delivery.calls, 1);
        QCOMPARE(delivery.lastText, QStringLiteral("Hello there."));
    }

    void selectionEditingFailurePreservesTheSelectedText()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.services.order = {QStringLiteral("openai")}; return true; });

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto target = std::make_unique<FakeTargetProvider>();
        target->target.applicationId = QStringLiteral("org.kde.kate");
        target->target.selectedText = QStringLiteral("Keep this original text");
        target->target.selectionStart = 0;
        target->target.selectionEnd = 23;
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        FakeRefiner *refiner = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        registerFakeRefiner(registry, &refiner);
        DictationSession session(&settings,
                                 audio.get(),
                                 media.get(),
                                 target.get(),
                                 delivery.get(),
                                 &registry);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFinalText(QStringLiteral("Make this shorter"));
        session.stopListening();
        QTRY_COMPARE_WITH_TIMEOUT(refiner->refineCalls, 1, 1000);
        refiner->emitFailure(QStringLiteral("refinement unavailable"));

        QCOMPARE(delivery->calls, 0);
        QCOMPARE(int(session.state()), int(DictationState::Error));
        QCOMPARE(session.lastMessage(), QStringLiteral("refinement unavailable"));
    }

    void dictationSessionAppliesDetectedProfileSettingsAndOverrides()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) {
            draft.refinement.services.order = {QStringLiteral("openai")};
            draft.refinement.writingProfiles = {
                {WritingProfile::Work, QStringLiteral("strong_polish"), QStringLiteral("formal")},
                {WritingProfile::Email, QStringLiteral("balanced"), QStringLiteral("none")},
                {WritingProfile::Personal, QStringLiteral("light_cleanup"), QStringLiteral("casual")},
                {WritingProfile::Other, QStringLiteral("none"), QStringLiteral("none")},
            };
            draft.apps.apps = {idApp(QStringLiteral("firefox"), WritingProfile::Work)};
            return true;
        });

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto target = std::make_unique<FakeTargetProvider>();
        target->target.applicationId = QStringLiteral("firefox");
        target->target.category = AppCategory::Browser;
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        FakeRefiner *refiner = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        registerFakeRefiner(registry, &refiner);
        DictationSession session(&settings,
                                 audio.get(),
                                 media.get(),
                                 target.get(),
                                 delivery.get(),
                                 &registry);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFinalText(QStringLiteral("profile text"));
        refiner->autoComplete = true;
        refiner->autoCompleteText = QStringLiteral("Profile text.");
        session.stopListening();

        QTRY_COMPARE_WITH_TIMEOUT(refiner->refineCalls, 1, 1000);
        QCOMPARE(refiner->lastStyle, QStringLiteral("strong_polish"));
        QCOMPARE(refiner->lastTone, QStringLiteral("formal"));
        QCOMPARE(refiner->lastContext.writingProfile, WritingProfile::Work);
        QCOMPARE(refiner->lastContext.tone, QStringLiteral("formal"));
    }

    void dictationSessionAppliesBindingsWhenRefinementDisabled()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.enabled = false; return true; });
        QVERIFY(settings.edit([](AppSettings &draft) {
            draft.vocabulary.append(test::replacementEntry(QStringLiteral("my email"), QStringLiteral("efox@example.com")));
            return true;
        }));

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFinalText(QStringLiteral("My, email!"));
        session.stopListening();

        QTRY_COMPARE_WITH_TIMEOUT(delivery->calls, 1, 1000);
        QCOMPARE(delivery->lastText, QStringLiteral("efox@example.com!"));
    }

    void dictationSessionSkipsRefinementWhenBindingsCoverTranscript()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.services.order = {QStringLiteral("openai")}; return true; });
        QVERIFY(settings.edit([](AppSettings &draft) {
            draft.vocabulary += {
                test::replacementEntry(QStringLiteral("my email"), QStringLiteral("efox@example.com")),
                test::replacementEntry(QStringLiteral("my phone"), QStringLiteral("+1 555 0100")),
            };
            return true;
        }));

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        FakeRefiner *refiner = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        registerFakeRefiner(registry, &refiner);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFinalText(QStringLiteral("my email, my phone"));
        session.stopListening();

        QTRY_COMPARE_WITH_TIMEOUT(delivery->calls, 1, 1000);
        QCOMPARE(delivery->lastText, QStringLiteral("efox@example.com, +1 555 0100"));
        QCOMPARE(refiner->prepareCalls, 0);
        QCOMPARE(refiner->refineCalls, 0);
    }

    void dictationSessionProtectsBindingsDuringRefinement()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.services.order = {QStringLiteral("openai")}; return true; });
        settings.edit([](AppSettings &draft) { draft.vocabulary = {{QStringLiteral("Qt")}}; return true; });
        QVERIFY(settings.edit([](AppSettings &draft) {
            draft.vocabulary.append(test::replacementEntry(QStringLiteral("my email"), QStringLiteral("efox@example.com")));
            return true;
        }));

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        FakeRefiner *refiner = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        registerFakeRefiner(registry, &refiner);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFinalText(QStringLiteral("please send my email to Alex"));
        refiner->autoComplete = true;
        refiner->autoCompleteText = QStringLiteral("Please send SPEECHER_BINDING_0 to Alex.");
        session.stopListening();

        QTRY_COMPARE_WITH_TIMEOUT(refiner->refineCalls, 1, 1000);
        QCOMPARE(refiner->lastRawTranscript, QStringLiteral("please send SPEECHER_BINDING_0 to Alex"));
        QCOMPARE(refiner->lastVocabulary, QStringList({QStringLiteral("Qt")}));
        QCOMPARE(refiner->lastBindingVocabulary, QStringList({QStringLiteral("my email")}));
        QVERIFY(!refiner->lastVocabulary.contains(QStringLiteral("efox@example.com")));
        QVERIFY(!refiner->lastBindingVocabulary.contains(QStringLiteral("efox@example.com")));
        QTRY_COMPARE_WITH_TIMEOUT(delivery->calls, 1, 1000);
        QCOMPARE(delivery->lastText, QStringLiteral("Please send efox@example.com to Alex."));
    }

    void dictationSessionAppliesBindingsCorrectedByRefinement()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.services.order = {QStringLiteral("openai")}; return true; });
        settings.edit([](AppSettings &draft) { draft.vocabulary = {{QStringLiteral("Qt")}}; return true; });
        QVERIFY(settings.edit([](AppSettings &draft) {
            draft.vocabulary.append(test::replacementEntry(QStringLiteral("my email"), QStringLiteral("efox@example.com")));
            return true;
        }));

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        FakeRefiner *refiner = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        registerFakeRefiner(registry, &refiner);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFinalText(QStringLiteral("please send my evil to Alex"));
        refiner->autoComplete = true;
        refiner->autoCompleteText = QStringLiteral("Please send my email to Alex.");
        session.stopListening();

        QTRY_COMPARE_WITH_TIMEOUT(refiner->refineCalls, 1, 1000);
        QCOMPARE(refiner->lastRawTranscript, QStringLiteral("please send my evil to Alex"));
        QCOMPARE(refiner->lastVocabulary, QStringList({QStringLiteral("Qt")}));
        QCOMPARE(refiner->lastBindingVocabulary, QStringList({QStringLiteral("my email")}));
        QVERIFY(!refiner->lastVocabulary.contains(QStringLiteral("efox@example.com")));
        QVERIFY(!refiner->lastBindingVocabulary.contains(QStringLiteral("efox@example.com")));
        QTRY_COMPARE_WITH_TIMEOUT(delivery->calls, 1, 1000);
        QCOMPARE(delivery->lastText, QStringLiteral("Please send efox@example.com to Alex."));
    }

    void dictationSessionPostRefinementBindingsPreserveExistingPlaceholders()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.services.order = {QStringLiteral("openai")}; return true; });
        QVERIFY(settings.edit([](AppSettings &draft) {
            draft.vocabulary += {
                test::replacementEntry(QStringLiteral("my email"), QStringLiteral("efox@example.com")),
                test::replacementEntry(QStringLiteral("speecher binding"), QStringLiteral("bad replacement")),
            };
            return true;
        }));

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        FakeRefiner *refiner = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        registerFakeRefiner(registry, &refiner);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFinalText(QStringLiteral("please send my email and my evil"));
        refiner->autoComplete = true;
        refiner->autoCompleteText = QStringLiteral("Please send SPEECHER_BINDING_0 and my email.");
        session.stopListening();

        QTRY_COMPARE_WITH_TIMEOUT(refiner->refineCalls, 1, 1000);
        QCOMPARE(refiner->lastRawTranscript, QStringLiteral("please send SPEECHER_BINDING_0 and my evil"));
        QCOMPARE(refiner->lastVocabulary, QStringList());
        QCOMPARE(refiner->lastBindingVocabulary,
                 QStringList({QStringLiteral("my email"), QStringLiteral("speecher binding")}));
        QTRY_COMPARE_WITH_TIMEOUT(delivery->calls, 1, 1000);
        QCOMPARE(delivery->lastText, QStringLiteral("Please send efox@example.com and efox@example.com."));
    }

    void dictationSessionHonorsDoNotBindRequest()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.services.order = {QStringLiteral("openai")}; return true; });
        QVERIFY(settings.edit([](AppSettings &draft) {
            draft.vocabulary.append(test::replacementEntry(QStringLiteral("my email"), QStringLiteral("efox@example.com")));
            return true;
        }));

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        FakeRefiner *refiner = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        registerFakeRefiner(registry, &refiner);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFinalText(QStringLiteral("please write my email but don't turn that into a binding"));
        refiner->autoComplete = true;
        refiner->autoCompleteText = QStringLiteral("Please write my email.");
        session.stopListening();

        QTRY_COMPARE_WITH_TIMEOUT(refiner->refineCalls, 1, 1000);
        QCOMPARE(refiner->lastRawTranscript,
                 QStringLiteral("please write my email but don't turn that into a binding"));
        QCOMPARE(refiner->lastBindingVocabulary, QStringList({QStringLiteral("my email")}));
        QTRY_COMPARE_WITH_TIMEOUT(delivery->calls, 1, 1000);
        QCOMPARE(delivery->lastText, QStringLiteral("Please write my email."));
    }

    void dictationSessionDoesNotPostBindAmbiguousDoNotBindRequest()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.services.order = {QStringLiteral("openai")}; return true; });
        QVERIFY(settings.edit([](AppSettings &draft) {
            draft.vocabulary.append(test::replacementEntry(QStringLiteral("my email"), QStringLiteral("efox@example.com")));
            return true;
        }));

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        FakeRefiner *refiner = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        registerFakeRefiner(registry, &refiner);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFinalText(QStringLiteral("please write my evil but don't turn that into a binding"));
        refiner->autoComplete = true;
        refiner->autoCompleteText = QStringLiteral("Please write my email.");
        session.stopListening();

        QTRY_COMPARE_WITH_TIMEOUT(refiner->refineCalls, 1, 1000);
        QCOMPARE(refiner->lastRawTranscript,
                 QStringLiteral("please write my evil but don't turn that into a binding"));
        QCOMPARE(refiner->lastBindingVocabulary, QStringList({QStringLiteral("my email")}));
        QTRY_COMPARE_WITH_TIMEOUT(delivery->calls, 1, 1000);
        QCOMPARE(delivery->lastText, QStringLiteral("Please write my email."));
    }

    void dictationSessionRefinerFailureFallsBackToBoundText()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.services.order = {QStringLiteral("openai")}; return true; });
        QVERIFY(settings.edit([](AppSettings &draft) {
            draft.vocabulary.append(test::replacementEntry(QStringLiteral("my email"), QStringLiteral("efox@example.com")));
            return true;
        }));

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        FakeRefiner *refiner = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        registerFakeRefiner(registry, &refiner);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFinalText(QStringLiteral("please send my email"));
        session.stopListening();

        QTRY_COMPARE_WITH_TIMEOUT(refiner->refineCalls, 1, 1000);
        refiner->emitFailure(QStringLiteral("refinement failed"));

        QTRY_COMPARE_WITH_TIMEOUT(delivery->calls, 1, 1000);
        QCOMPARE(delivery->lastText, QStringLiteral("please send efox@example.com"));
    }

    void dictationSessionCanCancelRefinementWithRawFallback()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.services.order = {QStringLiteral("openai")}; return true; });

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        FakeRefiner *refiner = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        registerFakeRefiner(registry, &refiner);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFinalText(QStringLiteral("raw fallback"));
        session.stopListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Refining), 250);

        session.stopListening();

        QCOMPARE(refiner->cancelCalls, 1);
        QCOMPARE(delivery->calls, 1);
        QCOMPARE(delivery->lastText, QStringLiteral("raw fallback"));
    }

    void dictationSessionCorruptedPlaceholderFallsBackToBoundText()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.services.order = {QStringLiteral("openai")}; return true; });
        QVERIFY(settings.edit([](AppSettings &draft) {
            draft.vocabulary.append(test::replacementEntry(QStringLiteral("my email"), QStringLiteral("efox@example.com")));
            return true;
        }));

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        FakeRefiner *refiner = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        registerFakeRefiner(registry, &refiner);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFinalText(QStringLiteral("please send my email"));
        refiner->autoComplete = true;
        refiner->autoCompleteText = QStringLiteral("Please send SPEECHER_BINDING_ZERO.");
        session.stopListening();

        QTRY_COMPARE_WITH_TIMEOUT(delivery->calls, 1, 1000);
        QCOMPARE(delivery->lastText, QStringLiteral("please send efox@example.com"));
    }

    void dictationSessionFallsBackWhenRefinementUnavailable()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.services.order = {QStringLiteral("openai")}; return true; });

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        FakeRefiner *refiner = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        registerFakeRefiner(registry, &refiner);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFinalText(QStringLiteral("raw fallback"));
        refiner->prepareFailure =
            ProviderFailure{ProviderFailureKind::Unavailable, QStringLiteral("No OpenAI credential found")};
        session.stopListening();

        QTRY_COMPARE_WITH_TIMEOUT(delivery->calls, 1, 1000);
        QCOMPARE(refiner->prepareCalls, 1);
        QCOMPARE(refiner->refineCalls, 0);
        QCOMPARE(delivery->lastText, QStringLiteral("raw fallback"));
    }

    void dictationSessionStopsOnEmptySpeechFailure()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.enabled = false; return true; });

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFailure(QStringLiteral("provider failed"));

        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Error), 200);
        QCOMPARE(audio->isActive(), false);
        QCOMPARE(media->resumeCalls, 1);
        QCOMPARE(delivery->calls, 0);
        QCOMPARE(session.lastMessage(), QStringLiteral("provider failed"));
    }

    void dictationSessionDeliversTranscriptAfterSpeechFailureWhileListening()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.enabled = false; return true; });

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->autoCompleteOnFinish = false;
        speech->emitFinalText(QStringLiteral("keep this transcript"));
        QSignalSpy message(&session, &DictationSession::popupMessageRequested);
        // Non-retryable: the session must not try to reconnect, only deliver.
        speech->emitFailure(QStringLiteral("provider disconnected"), false);

        QTRY_COMPARE_WITH_TIMEOUT(delivery->calls, 1, 250);
        QTRY_COMPARE(delivery->answers, 1);
        QCOMPARE(delivery->lastText, QStringLiteral("keep this transcript"));
        QVERIFY(session.lastMessage().contains(QStringLiteral("Part of the dictation may be missing")));
        QCOMPARE(audio->isActive(), false);
        QCOMPARE(media->resumeCalls, 1);
        QCOMPARE(message.count(), 1);
        QCOMPARE(message.first().first().toString(),
                 QStringLiteral("Used raw transcript • Sent to the app • Part of the dictation may be missing. The connection dropped."));
        QCOMPARE(message.first().at(1).value<PopupOutcome>(), PopupOutcome::Fallback);
    }

    void dictationSessionReconnectsSpeechStreamAfterRetryableFailureWhileListening()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.enabled = false; return true; });

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFinalText(QStringLiteral("keep this"));
        speech->emitPartialText(QStringLiteral("and these words"));
        QSignalSpy states(&session, &DictationSession::stateChanged);
        speech->emitFailure(QStringLiteral("stream closed"), true, SpeechPhase::Streaming);

        QCOMPARE(int(session.state()), int(DictationState::Listening));
        QCOMPARE(audio->isActive(), true);
        QCOMPARE(delivery->calls, 0);
        QCOMPARE(speech->startCalls, 2);
        QCOMPARE(media->resumeCalls, 0);
        QCOMPARE(states.count(), 0);
        // The transcriber replaces its own client inside startAttempt; no separate cancel.
        QVERIFY(speech->cancelledAttempts.isEmpty());

        audio->pushAudio(QByteArrayLiteral("pcm"));
        QCOMPARE(speech->audioChunks, QList<QByteArray>({QByteArrayLiteral("pcm")}));

        speech->emitFinalText(QStringLiteral("after reconnect"));
        session.stopListening();
        QTRY_COMPARE_WITH_TIMEOUT(delivery->calls, 1, 250);
        QTRY_COMPARE(delivery->answers, 1);
        QCOMPARE(delivery->lastText, QStringLiteral("keep this and these words after reconnect"));
        QVERIFY(session.lastMessage().contains(QStringLiteral("Part of the dictation may be missing")));
    }

    void dictationSessionDeliversTranscriptWhenSpeechReconnectsAreExhausted()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.enabled = false; return true; });

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->autoCompleteOnFinish = false;
        speech->emitFinalText(QStringLiteral("keep this transcript"));
        speech->emitFailure(QStringLiteral("stream closed"), true, SpeechPhase::Streaming);
        speech->emitFailure(QStringLiteral("stream closed"), true, SpeechPhase::Streaming);
        QCOMPARE(speech->startCalls, 3);
        QCOMPARE(int(session.state()), int(DictationState::Listening));
        QCOMPARE(delivery->calls, 0);

        speech->emitFailure(QStringLiteral("stream closed"), true, SpeechPhase::Streaming);

        QTRY_COMPARE_WITH_TIMEOUT(delivery->calls, 1, 250);
        QTRY_COMPARE(delivery->answers, 1);
        QCOMPARE(delivery->lastText, QStringLiteral("keep this transcript"));
        QVERIFY(session.lastMessage().contains(QStringLiteral("Part of the dictation may be missing")));
        QCOMPARE(speech->startCalls, 3);
        QCOMPARE(audio->isActive(), false);
        QCOMPARE(media->resumeCalls, 1);

        // The reconnect budget belongs to the session: a new one starts fresh.
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Idle), 2000);
        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFailure(QStringLiteral("stream closed"), true, SpeechPhase::Streaming);
        QCOMPARE(speech->startCalls, 5);
        QCOMPARE(int(session.state()), int(DictationState::Listening));
    }

    void dictationSessionTreatsAStreamEndedAtOnceAsAFailure()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.enabled = false; return true; });
        FakeAudioInput audio;
        FakeMediaController media;
        FakeDelivery delivery;
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        DictationSession session(&settings, &audio, &media, &delivery, &registry);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(session.state(), DictationState::Listening, 250);
        speech->emitFinalText(QStringLiteral("keep this"));
        // A provider that ends every stream as soon as it opens must not make
        // the session reopen streams without bound.
        speech->emitCompletion();
        speech->emitCompletion();
        QCOMPARE(speech->startCalls, 3);
        QCOMPARE(session.state(), DictationState::Listening);
        speech->emitCompletion();

        QTRY_COMPARE_WITH_TIMEOUT(delivery.calls, 1, 250);
        QTRY_COMPARE(delivery.answers, 1);
        QCOMPARE(delivery.lastText, QStringLiteral("keep this"));
        QCOMPARE(speech->startCalls, 3);
        QVERIFY(session.lastMessage().contains(QStringLiteral("Part of the dictation may be missing")));
    }

    void dictationSessionRestoresReconnectBudgetAfterAStableStream()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.enabled = false; return true; });
        FakeAudioInput audio;
        FakeMediaController media;
        FakeDelivery delivery;
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        DictationSession session(&settings, &audio, &media, &delivery, &registry);
        const int stableAttemptMs = SpeechAttemptPolicy::stableAttemptMs();
        SpeechAttemptPolicy::setStableAttemptMs(0);
        const auto restore = qScopeGuard([stableAttemptMs] {
            SpeechAttemptPolicy::setStableAttemptMs(stableAttemptMs);
        });

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(session.state(), DictationState::Listening, 250);
        // Each drop follows a stream that had been healthy, so none of them
        // spends the budget meant for a stream that keeps failing.
        for (int drop = 0; drop < 5; ++drop) {
            speech->emitFailure(QStringLiteral("stream closed"), true, SpeechPhase::Streaming);
        }
        QCOMPARE(speech->startCalls, 6);
        QCOMPARE(session.state(), DictationState::Listening);
    }

    void dictationSessionDoesNotReconnectAfterConnectPhaseFailure()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.enabled = false; return true; });

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        // Retryable, but the stream never came up: the user should see the error now.
        speech->emitFailure(QStringLiteral("connection refused"), true, SpeechPhase::Connect);

        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Error), 200);
        QCOMPARE(speech->startCalls, 1);
    }

    void dictationSessionFreezesTranscriptAfterSpeechFailureWhileRefining()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.services.order = {QStringLiteral("openai")}; return true; });

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        FakeRefiner *refiner = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        registerFakeRefiner(registry, &refiner);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFinalText(QStringLiteral("keep this transcript"));
        QSignalSpy message(&session, &DictationSession::popupMessageRequested);
        speech->emitFailure(QStringLiteral("provider disconnected"));

        QTRY_COMPARE_WITH_TIMEOUT(refiner->refineCalls, 1, 250);
        QCOMPARE(refiner->lastRawTranscript, QStringLiteral("keep this transcript"));
        QCOMPARE(speech->cancelledAttempts,
                 QList<quint64>({speech->currentAttemptId}));
        QCOMPARE(session.state(), DictationState::Refining);

        QSignalSpy preview(&session, &DictationSession::previewChanged);
        speech->emitFinalText(QStringLiteral("late buffered final"));
        QCOMPARE(preview.count(), 0);

        refiner->emitCompletedText(QStringLiteral("Keep this transcript."));
        QTRY_COMPARE_WITH_TIMEOUT(delivery->calls, 1, 250);
        QTRY_COMPARE(delivery->answers, 1);
        QCOMPARE(delivery->lastText, QStringLiteral("Keep this transcript."));
        QCOMPARE(message.count(), 1);
        QCOMPARE(message.first().first().toString(), QStringLiteral("Sent to the app • Part of the dictation may be missing. The connection dropped."));
    }

    void dictationSessionIgnoresRefinerSignalsAfterFailureFallback()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.services.order = {QStringLiteral("openai")}; return true; });

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        FakeRefiner *refiner = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        registerFakeRefiner(registry, &refiner);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        speech->emitFinalText(QStringLiteral("raw transcript"));
        session.stopListening();
        QTRY_COMPARE_WITH_TIMEOUT(refiner->refineCalls, 1, 250);

        refiner->emitFailure(QStringLiteral("refinement failed"));
        refiner->emitCompletedText(QStringLiteral("late completion"));

        QCOMPARE(delivery->calls, 1);
        QCOMPARE(delivery->lastText, QStringLiteral("raw transcript"));
    }

    // A cancel as the session says it refines, or a cancel or stop as it
    // notes the refiner's sign-in, ends refinement there: the refiner, ready
    // at once or after its sign-in renews, is never asked. A stop delivers
    // what was heard.
    void aCancelOrStopAsRefiningBeginsAsksNoRefiner_data()
    {
        QTest::addColumn<bool>("renews");
        QTest::addColumn<bool>("onSignIn");
        QTest::addColumn<bool>("stops");
        QTest::newRow("ready at once") << false << false << false;
        QTest::newRow("renewing") << true << false << false;
        QTest::newRow("as the sign-in is noted") << false << true << false;
        QTest::newRow("stopped as the sign-in is noted") << true << true << true;
    }

    void aCancelOrStopAsRefiningBeginsAsksNoRefiner()
    {
        QFETCH(bool, renews);
        QFETCH(bool, onSignIn);
        QFETCH(bool, stops);
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.services.order = {QStringLiteral("openai")}; return true; });
        setCleanupLevel(settings, QStringLiteral("light_cleanup"));
        FakeAudioInput audio;
        FakeMediaController media;
        FakeDelivery delivery;
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        FakeRefiner *refiner = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        registerFakeRefiner(registry, &refiner);
        DictationSession session(&settings, &audio, &media, &delivery, &registry);
        const auto end = [&session, stops] { stops ? session.stopListening() : session.cancel(); };
        if (onSignIn) {
            // The speech provider's sign-in is noted as the session starts.
            connect(&session, &DictationSession::providerSignInObserved, &session, [&session, end] {
                if (session.state() == DictationState::Stopping || session.state() == DictationState::Refining) {
                    end();
                }
            });
        } else {
            connect(&session, &DictationSession::stateChanged, &session, [end](DictationState state) {
                if (state == DictationState::Refining) {
                    end();
                }
            });
        }
        session.startListening();
        QTRY_COMPARE(session.state(), DictationState::Listening);
        refiner->refreshRequired = renews;
        speech->emitFinalText(QStringLiteral("rough text"));
        session.stopListening();
        // Refinement begins once the microphone has stopped.
        QTRY_VERIFY(!audio.active);
        QTest::qWait(100);

        QCOMPARE(refiner->refineCalls, 0);
        if (stops) {
            QCOMPARE(session.state(), DictationState::Delivering);
            QCOMPARE(delivery.calls, 1);
            QCOMPARE(delivery.lastText, QStringLiteral("rough text"));
        } else {
            QCOMPARE(session.state(), DictationState::Idle);
            QCOMPARE(delivery.calls, 0);
        }
    }

    void dictationSessionStopsOnEmptyAudioFailure()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.enabled = false; return true; });

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        audio->emitFailure(QStringLiteral("microphone blocked"));

        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Error), 200);
        QCOMPARE(audio->isActive(), false);
        QCOMPARE(speech->stopCalls, 0);
        QCOMPARE(speech->cancelledAttempts, QList<quint64>({speech->currentAttemptId}));
        QCOMPARE(media->resumeCalls, 1);
        QCOMPARE(delivery->calls, 0);
        QCOMPARE(session.lastMessage(), QStringLiteral("microphone blocked"));
    }

    void dictationStopClearsAnErrorAndRemainsIdempotent()
    {
        SettingsStore settings;
        settings.raw().clear();
        settings.edit([](AppSettings &draft) { draft.refinement.enabled = false; return true; });

        auto audio = std::make_unique<FakeAudioInput>();
        auto media = std::make_unique<FakeMediaController>();
        auto delivery = std::make_unique<FakeDelivery>();
        ProviderRegistry registry;
        FakeSpeechTranscriber *speech = nullptr;
        registerFakeSpeechProvider(registry, &speech);
        DictationSession session(&settings, audio.get(), media.get(), delivery.get(), &registry);

        session.startListening();
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Listening), 250);
        audio->emitFailure(QStringLiteral("microphone blocked"));
        QTRY_COMPARE_WITH_TIMEOUT(int(session.state()), int(DictationState::Error), 200);

        session.stopListening();
        QCOMPARE(int(session.state()), int(DictationState::Idle));
        session.stopListening();
        QCOMPARE(int(session.state()), int(DictationState::Idle));
    }
};

int runDictationSessionRefinementTests(int argc, char **argv)
{
    DictationSessionRefinementTests tests;
    return runTestSuite(&tests, argc, argv);
}

#include "test_dictation_session_refinement.moc"
