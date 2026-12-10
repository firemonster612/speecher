// Exercises Quick cleanup's rule mapping, preparation, and model-backed refinement.
#include "common/test_suites.h"
#include "core/RefinementRules.h"
#include "providers/QuickCleanupEngine.h"

#include <QRegularExpression>
#include <QSignalSpy>
#include <QtTest>

using namespace speecher;

namespace {

class FakeCleanupRunner final : public QuickCleanupRunner {
public:
    bool isInstalled() const override { return installed; }
    void run(const QString &, const Options &options, Reply reply) override
    {
        lastOptions = options;
        pending = std::move(reply);
    }

    bool installed = true;
    Options lastOptions;
    Reply pending;
};

class QuickCleanupTests : public QObject {
    Q_OBJECT

private slots:
    void mapsTheResolvedRules_data()
    {
        QTest::addColumn<QString>("level");
        QTest::addColumn<QString>("disabledRule");
        QTest::addColumn<bool>("removeFillers");
        QTest::addColumn<bool>("writeDigits");
        QTest::newRow("Light") << QString("light_cleanup") << QString() << false << true;
        QTest::newRow("Medium") << QString("balanced") << QString() << true << true;
        QTest::newRow("Medium without fillers") << QString("balanced") << QString("fillers") << false << true;
        QTest::newRow("Medium without digits") << QString("balanced") << QString("digits") << true << false;
    }

    void mapsTheResolvedRules()
    {
        QFETCH(QString, level);
        QFETCH(QString, disabledRule);
        QFETCH(bool, removeFillers);
        QFETCH(bool, writeDigits);
        auto engine = std::make_shared<FakeCleanupRunner>();
        QuickCleanupRefiner refiner(engine);
        AppSettings settings;
        settings.refinement.style = level;
        settings.speech.local.idleUnloadMinutes = 7;
        RefinementContext context;
        context.spokenLanguage = QStringLiteral("en-GB");
        WritingProfileSettings profile;
        if (!disabledRule.isEmpty()) {
            profile.rules.insert(disabledRule, false);
        }
        context.changedSteps = changedSteps(profile, level, {});
        QVERIFY(!refiner.prepareForContext(settings, settings.refinement, context));
        refiner.refine(QStringLiteral("Use SPEECHER_BINDING_0 and SPEECHER_BINDING_42."),
                       {QStringLiteral("CloudSync")}, context, settings.refinement, {});
        QCOMPARE(engine->lastOptions.removeFillers, removeFillers);
        QCOMPARE(engine->lastOptions.writeDigits, writeDigits);
        QVERIFY(engine->lastOptions.punctuated);
        QCOMPARE(engine->lastOptions.idleUnloadMinutes, 7);
        QCOMPARE(engine->lastOptions.protectedTerms,
                 QStringList({"CloudSync", "SPEECHER_BINDING_0", "SPEECHER_BINDING_42"}));
    }

    void preparationPassesOverUnsupportedWork()
    {
        auto engine = std::make_shared<FakeCleanupRunner>();
        QuickCleanupRefiner refiner(engine);
        const AppSettings settings;
        RefinementContext context;
        const auto passOver = [&](const QString &message) {
            const auto failure = refiner.prepareForContext(settings, settings.refinement, context);
            QVERIFY(failure);
            QVERIFY(permitsProviderFallback(failure->kind));
            QCOMPARE(failure->message, message);
        };
        engine->installed = false;
        passOver(QStringLiteral("Quick cleanup isn't downloaded yet."));
        engine->installed = true;
        for (const QString &language : {QStringLiteral("de"), QStringLiteral("auto")}) {
            context.spokenLanguage = language;
            passOver(QStringLiteral("Quick cleanup only cleans up English."));
        }
        context.spokenLanguage = QStringLiteral("en");
        context.outputLanguage = QStringLiteral("Portuguese");
        passOver(QStringLiteral("Quick cleanup can't translate."));
        context.outputLanguage.clear();
        context.editSelection = true;
        passOver(QStringLiteral("Quick cleanup can't edit a selection."));
        context.editSelection = false;
        context.customSystemPrompt = QStringLiteral("Use markdown");
        QVERIFY(!refiner.prepareForContext(settings, settings.refinement, context));
    }

    void reportsFailuresAndDropsCanceledReplies()
    {
        auto engine = std::make_shared<FakeCleanupRunner>();
        QuickCleanupRefiner refiner(engine);
        QSignalSpy failure(&refiner, &TranscriptRefiner::failed);
        QSignalSpy completed(&refiner, &TranscriptRefiner::completed);
        QSignalSpy delta(&refiner, &TranscriptRefiner::delta);

        refiner.refine(QStringLiteral("plain words"), {}, {}, {}, {});
        QVERIFY(!engine->lastOptions.punctuated);
        engine->pending(ProviderFailure{ProviderFailureKind::Other, QStringLiteral("Cannot score text")});
        QCOMPARE(failure.size(), 1);
        const auto reported = failure.first().first().value<ProviderFailure>();
        QVERIFY(permitsProviderFallback(reported.kind));
        QCOMPARE(reported.message, QStringLiteral("Cannot score text"));

        refiner.refine(QStringLiteral("plain words"), {}, {}, {}, {});
        refiner.cancel();
        engine->pending(QStringLiteral("Plain words."));
        QVERIFY(completed.isEmpty());
        QVERIFY(delta.isEmpty());
    }

    void realModelCleansEnglishAndKeepsPlaceholders()
    {
        const QString path = qEnvironmentVariable("SPEECHER_QUICK_CLEANUP_MODEL_DIR");
        if (path.isEmpty()) {
            QSKIP("Set SPEECHER_QUICK_CLEANUP_MODEL_DIR to the unpacked schema-3 model");
        }
        QuickCleanupRefiner refiner(std::make_shared<QuickCleanupEngine>(path));
        AppSettings settings;
        settings.refinement.style = QStringLiteral("balanced");
        QSignalSpy completed(&refiner, &TranscriptRefiner::completed);
        QSignalSpy failed(&refiner, &TranscriptRefiner::failed);
        QVERIFY(!refiner.prepareForContext(settings, settings.refinement, {}));
        refiner.refine(QStringLiteral("so um can you send me the the numbers from last quarter "
                                       "before thursday no wait friday thanks\nSPEECHER_BINDING_0"),
                       {}, {}, settings.refinement, {});
        QTRY_VERIFY_WITH_TIMEOUT(!completed.isEmpty() || !failed.isEmpty(), 10000);
        const QString error = failed.isEmpty() ? QString() : failed.first().first().value<ProviderFailure>().message;
        QVERIFY2(failed.isEmpty(), qPrintable(error));
        const QString text = completed.first().first().toString();
        QVERIFY2(!text.contains(QRegularExpression(QStringLiteral("\\bum\\b"),
                                                    QRegularExpression::CaseInsensitiveOption)), qPrintable(text));
        QVERIFY2(text.contains(QStringLiteral("SPEECHER_BINDING_0")), qPrintable(text));
    }
};

} // namespace

int runQuickCleanupTests(int argc, char **argv)
{
    QuickCleanupTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "test_quick_cleanup.moc"
