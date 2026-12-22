#include "common/test_suites.h"

#include "dictation/DictationTypes.h"
#include "dictation/PopupPresentation.h"
#include "dictation/SelectionEditPresentation.h"

using namespace speecher;

class DictationPresentationTests : public QObject {
    Q_OBJECT

private slots:
    // Every status line and Start/Stop control on the three platforms reads
    // these, so each state's words are pinned here once.
    void statusLabelAndToggleSayWhatEachStateMeans()
    {
        QCOMPARE(dictationStatusLabel(DictationState::Idle), QStringLiteral("Idle"));
        QCOMPARE(dictationStatusLabel(DictationState::Starting), QStringLiteral("Listening…"));
        QCOMPARE(dictationStatusLabel(DictationState::Listening), QStringLiteral("Listening…"));
        QCOMPARE(dictationStatusLabel(DictationState::Stopping), QStringLiteral("Transcribing…"));
        QCOMPARE(dictationStatusLabel(DictationState::Refining), QStringLiteral("Refining…"));
        QCOMPARE(dictationStatusLabel(DictationState::Delivering), QStringLiteral("Delivering…"));
        QCOMPARE(dictationStatusLabel(DictationState::Delivering, QStringLiteral("Copied")),
                 QStringLiteral("Copied"));
        QCOMPARE(dictationStatusLabel(DictationState::Error, QStringLiteral("Microphone unavailable")),
                 QStringLiteral("Microphone unavailable"));
        // A message outside delivering and error is the last session's.
        QCOMPARE(dictationStatusLabel(DictationState::Idle, QStringLiteral("Copied")), QStringLiteral("Idle"));

        QCOMPARE(dictationToggleAction(DictationState::Idle).label, QStringLiteral("Start dictation"));
        QCOMPARE(dictationToggleAction(DictationState::Listening).label, QStringLiteral("Stop dictation"));
        QCOMPARE(dictationToggleAction(DictationState::Refining).label, QStringLiteral("Cancel refinement"));
        QVERIFY(dictationToggleAction(DictationState::Refining).enabled);
        QVERIFY(!dictationToggleAction(DictationState::Stopping).enabled);
        QVERIFY(!dictationToggleAction(DictationState::Delivering).enabled);
        QVERIFY(dictationToggleAction(DictationState::Error).enabled);
        QCOMPARE(dictationStatusLabel(DictationState::Reviewing),
                 QStringLiteral("Review the edit in the popup"));
        QCOMPARE(dictationToggleAction(DictationState::Reviewing).label, QStringLiteral("Ask for more changes"));
        QVERIFY(dictationToggleAction(DictationState::Reviewing).enabled);
    }

    // The session shortcuts hold their keys only while their action applies:
    // cancel from Starting through Refining, pause while Listening or Paused.
    void sessionShortcutsApplyOnlyWhileTheirActionDoes()
    {
        for (const DictationState state : {DictationState::Listening, DictationState::Paused}) {
            QVERIFY(dictationPausable(state));
            QVERIFY(dictationCancelable(state));
        }
        for (const DictationState state : {DictationState::Starting, DictationState::Refining}) {
            QVERIFY(!dictationPausable(state));
            QVERIFY(dictationCancelable(state));
        }
        QVERIFY(!dictationPausable(DictationState::Idle));
        QVERIFY(!dictationCancelable(DictationState::Idle));
        // Cancel keeps the original while an edit is reviewed.
        QVERIFY(dictationCancelable(DictationState::Reviewing));
        QVERIFY(!dictationPausable(DictationState::Reviewing));
    }

    void sessionKeysAreTakenOnlyWhileTheyAct_data()
    {
        QTest::addColumn<DictationState>("state");
        QTest::addColumn<bool>("reviewUp");
        QTest::addColumn<bool>("escapeCancelsDictation");
        QTest::addColumn<QString>("cancelShortcut");
        QTest::addColumn<QString>("pauseShortcut");
        QTest::addColumn<bool>("suspended");
        QTest::addColumn<bool>("escape");
        QTest::addColumn<bool>("enter");
        const QString none;
        const QString escape = QStringLiteral("Esc");
        // Windows and macOS: Escape cancels from Starting through Refining.
        QTest::newRow("listening, Windows and macOS") << DictationState::Listening << false << true << none << none << false << true << false;
        QTest::newRow("idle") << DictationState::Idle << false << true << none << none << false << false << false;
        QTest::newRow("delivering") << DictationState::Delivering << false << true << none << none << false << false << false;
        QTest::newRow("Cancel Shortcut is Escape") << DictationState::Listening << false << true << escape << none << false << false << false;
        QTest::newRow("Pause Shortcut is Escape") << DictationState::Listening << false << true << none << escape << false << false << false;
        // Linux takes nothing while dictating.
        QTest::newRow("listening, Linux") << DictationState::Listening << false << false << none << none << false << false << false;
        // Waiting for review, every platform: Escape keeps and Enter replaces.
        QTest::newRow("reviewing, Linux") << DictationState::Reviewing << true << false << none << none << false << true << true;
        QTest::newRow("reviewing, Pause Shortcut is Escape") << DictationState::Reviewing << true << true << none << escape << false << true << true;
        QTest::newRow("reviewing, Cancel Shortcut is Escape") << DictationState::Reviewing << true << false << escape << none << false << false << true;
        QTest::newRow("reviewing, suspended") << DictationState::Reviewing << true << true << none << none << true << false << false;
        // Dictating a follow-up, every platform: Escape keeps the review
        // rather than reaching the Target; Enter is free for the dictation.
        QTest::newRow("following up, Linux") << DictationState::Listening << true << false << none << none << false << true << false;
        QTest::newRow("following up, Pause Shortcut is Escape") << DictationState::Listening << true << false << none << escape << false << false << false;
        QTest::newRow("following up, refining, Pause Shortcut is Escape") << DictationState::Refining << true << false << none << escape << false << true << false;
    }

    void sessionKeysAreTakenOnlyWhileTheyAct()
    {
        QFETCH(DictationState, state);
        QFETCH(bool, reviewUp);
        QFETCH(bool, escapeCancelsDictation);
        QFETCH(QString, cancelShortcut);
        QFETCH(QString, pauseShortcut);
        QFETCH(bool, suspended);
        QFETCH(bool, escape);
        QFETCH(bool, enter);
        const auto binding = [](const QString &keys) {
            return keys.isEmpty() ? ShortcutBinding() : ShortcutBinding(QKeySequence(keys));
        };
        QCOMPARE(sessionKeysWanted(state, reviewUp, escapeCancelsDictation, binding(cancelShortcut),
                                   binding(pauseShortcut), suspended),
                 (SessionKeys{escape, enter}));
    }

    // The review names only the keys that work: Escape where it is held, or
    // else the Cancel Shortcut; Enter where it is held.
    void reviewNamesTheKeysHeld()
    {
        QCOMPARE(reviewKeysFor(true, true, QString(), QStringLiteral("Meta+Space")),
                 (ReviewKeys{escapeKeyName(), enterKeyName(), QStringLiteral("Meta+Space")}));
        QCOMPARE(reviewKeysFor(false, false, QStringLiteral("Meta+C"), QString()),
                 (ReviewKeys{QStringLiteral("Meta+C"), QString(), QString()}));
        QCOMPARE(reviewKeysFor(false, false, QString(), QString()), ReviewKeys());
    }

    void popupErrorsStayLongEnoughToRead()
    {
        QCOMPARE(popupErrorDismissMs(QStringLiteral("Microphone unavailable")), 8000);
        QCOMPARE(popupErrorDismissMs(QString(200, u'a')), 12000);
        QCOMPARE(popupErrorDismissMs(QString(2000, u'a')), 30000);
    }
};

SPEECHER_TEST_SUITE(dictation_presentation, DictationPresentationTests)

#include "test_dictation_presentation.moc"
