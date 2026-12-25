#include "common/fake_keyring.h"
#include "common/fake_platform.h"
#include "common/test_suites.h"
#include "common/transcription_fixtures.h"

#include "app/ApplicationController.h"
#include "app/MeetingVoices.h"
#include "app/VoiceStore.h"
#include "core/SettingsStore.h"
#include "core/history/HistoryStore.h"
#include "providers/ProviderRegistry.h"

#include <QSignalSpy>
#include <QTemporaryDir>

using namespace speecher;
using namespace speecher::test;

namespace {

const QString kTomas = QStringLiteral("Tomas");
const QString kPriya = QStringLiteral("Priya");
const QString kSpeaker1 = QStringLiteral("Speaker 1");
const QString kSpeaker2 = QStringLiteral("Speaker 2");
// Listening reads the meeting's audio, which took a busy CI Mac over 8 s.
constexpr int kListening = 30000;

VoicePrint at(double degrees, const QString &model = QStringLiteral("a"))
{
    const double angle = qDegreesToRadians(degrees);
    return {model, {float(std::cos(angle)), float(std::sin(angle))}};
}

QByteArray bytesIn(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

void rememberTomas(VoiceMemory &memory)
{
    memory.people[kTomas] = {{7, QDateTime::fromMSecsSinceEpoch(1000), true, at(20)}};
    memory.guesses = {{8, kSpeaker2, kTomas, true}};
}

// Speecher with voices, and finished meetings whose people sound as loud as
// said: see FakeVoicePrinter.
struct Meetings {
    Meetings()
    {
        controller.providerRegistry()->registerVoicePrinter([](QObject *parent) { return new FakeVoicePrinter(parent); });
        controller.providerRegistry()->registerSpeakerTracker({});
    }

    // Each speaker talks for six seconds, one after another.
    qint64 add(const QList<std::pair<QString, qint16>> &speakers, bool room = false)
    {
        HistoryEntry entry;
        entry.kind = HistoryKind::Recording;
        entry.startedAt = QDateTime::currentDateTime();
        entry.kept = HistoryKeep::Text;
        entry.room = room;
        const qint64 id = controller.history()->add(entry);
        QList<Said> said;
        for (const auto &[speaker, level] : speakers) {
            const int from = int(said.size()) * 7000;
            said.append({room ? 0 : 1, from, from + 6000, level});
            controller.history()->appendLine(id, {from + 6000, speaker, QStringLiteral("Something."), from, from + 6000});
        }
        const QString audio = folder.filePath(QStringLiteral("%1.wav").arg(id));
        writeCall(audio, int(said.size()) * 7000, said);
        controller.history()->finishRecording(id, QDateTime::currentDateTime(), said.size() * 7000, {}, audio);
        ids << id;
        return id;
    }
    ~Meetings()
    {
        for (const QString &name : voices().memory().people.keys()) {
            voices().forget(name);
        }
        for (const qint64 id : std::as_const(ids)) {
            controller.history()->remove(id);
        }
    }

    // What it hears in the meeting, once.
    void listen(qint64 id)
    {
        bool done = false;
        voices().listen(id, &controller, [&done] { done = true; });
        QTRY_VERIFY_WITH_TIMEOUT(done, kListening);
    }
    MeetingVoices &voices() const { return *controller.voices(); }
    QStringList speakers(qint64 id) const
    {
        QStringList names;
        for (const HistoryLine &line : controller.history()->lines(id)) {
            names << line.speaker;
        }
        return names;
    }
    bool knows(const QString &name) const
    {
        const QList<HeardVoice> heard = voices().memory().people.value(name);
        return std::ranges::any_of(heard, [](const HeardVoice &one) { return !one.print.values.isEmpty(); });
    }

    const QTemporaryDir folder;
    QList<qint64> ids;
    ApplicationController controller{true, std::make_shared<FakePlatformComposition>(platformComposition())};
};

} // namespace

class MeetingVoicesTests : public QObject {
    Q_OBJECT

private slots:
    void init() { SettingsStore().raw().clear(); }

    // Close enough and closer than anyone else is sure; less is a question,
    // and a stranger nobody. Another model's prints say nothing.
    void aVoiceIsMatchedToWhoeverIsClosest()
    {
        const QMap<QString, QList<VoicePrint>> known{{kTomas, {at(0), at(20)}}, {kPriya, {at(150), at(215, QStringLiteral("b"))}}};
        const auto sure = matchVoice(at(40), known);
        QVERIFY(sure && sure->sure);
        QCOMPARE(sure->name, kTomas);
        const auto likely = matchVoice(at(67), known);
        QVERIFY(likely && !likely->sure);
        QCOMPARE(likely->name, kTomas);
        QVERIFY(!matchVoice(at(85), known));
        QVERIFY(!matchVoice(at(215), known));
        QVERIFY(!matchVoice(at(10, QStringLiteral("b")), known));
        const auto between = matchVoice(at(45), {{kTomas, {at(0)}}, {kPriya, {at(92)}}});
        QVERIFY(between && !between->sure);
    }

    // The file is of no use without its key, which the keyring has, and goes
    // with the last person in it.
    void theFileIsEncrypted()
    {
        FakeKeyring keyring;
        SettingsStore settings;
        const QTemporaryDir folder;
        const QString path = folder.filePath(QStringLiteral("data/voices"));
        {
            VoiceStore store(path, settings.secrets());
            QVERIFY(store.edit(rememberTomas));
        }
        QTRY_VERIFY(!keyring.entries.value(QStringLiteral("voices-key")).isEmpty());
        QVERIFY(!bytesIn(path).isEmpty() && !bytesIn(path).contains("Tomas"));
#ifndef Q_OS_WIN
        QVERIFY(!(QFile::permissions(path) & (QFile::ReadGroup | QFile::ReadOther)));
#endif

        // Read again by the next Speecher, once the keyring answers.
        SettingsStore next;
        keyring.hold = true;
        VoiceStore store(path, next.secrets());
        QSignalSpy changed(&store, &VoiceStore::changed);
        QVERIFY(!store.open());
        QVERIFY(!store.edit([](VoiceMemory &memory) { memory = {}; }));
        QTRY_VERIFY(keyring.requests > 1);
        keyring.release();
        QTRY_COMPARE(changed.count(), 1);
        VoiceMemory expected;
        rememberTomas(expected);
        QCOMPARE(store.memory(), expected);

        // Another key opens nothing.
        next.secrets()->saveSecret(SecretStore::Secret::VoicesKey, QString::fromLatin1(QByteArray(32, 'k').toBase64()));
        VoiceStore locked(path, next.secrets());
        QTest::ignoreMessage(QtWarningMsg, "the voices remembered can't be decrypted, so Speecher starts over");
        QVERIFY(locked.open());
        QCOMPARE(locked.memory(), VoiceMemory{});

        QVERIFY(store.edit([](VoiceMemory &memory) { memory = {}; }));
        QVERIFY(!QFile::exists(path));
    }

    // Whoever the person names is known in the next meeting: named where it is
    // sure, asked about where it isn't, and nobody else is remembered.
    void aNamedPersonIsKnownInTheNextMeeting()
    {
        Meetings meetings;
        const qint64 first = meetings.add({{kSpeaker1, 2000}, {kSpeaker2, 14000}});
        QVERIFY(meetings.voices().nameSpeaker(first, kSpeaker1, kTomas, true));
        QVERIFY(meetings.voices().nameSpeaker(first, kSpeaker2, kPriya, false));
        QTRY_VERIFY_WITH_TIMEOUT(meetings.knows(kTomas), kListening);
        QCOMPARE(meetings.voices().memory().people.keys(), QStringList{kTomas});

        const qint64 second = meetings.add({{kSpeaker1, 14000}, {kSpeaker2, 3000}, {QStringLiteral("Speaker 3"), 9000}});
        // The microphone's owner, whose voice their own side has.
        const QString me = QStringLiteral("me");
        QVERIFY(meetings.voices().nameSpeaker(second, QStringLiteral("Speaker 3"), me, true));
        meetings.listen(second);
        QCOMPARE(meetings.voices().memory().people.keys(), QStringList{kTomas});
        QCOMPARE(meetings.speakers(second), QStringList({kSpeaker1, kTomas, me}));

        const qint64 third = meetings.add({{kSpeaker1, 8200}});
        meetings.listen(third);
        QCOMPARE(meetings.speakers(third), QStringList{kSpeaker1});
        QCOMPARE(meetings.voices().memory().guesses, (QList<VoiceGuess>{{third, kSpeaker1, kTomas, false}}));
        // A no holds when it is listened to again; a yes teaches.
        meetings.voices().decline(third, kSpeaker1);
        meetings.voices().linesChanged(third);
        meetings.listen(third);
        QCOMPARE(meetings.voices().memory().guesses, (QList<VoiceGuess>{{third, kSpeaker1, kTomas, true}}));
        QVERIFY(meetings.voices().nameSpeaker(third, kSpeaker1, kTomas, true));
        QTRY_VERIFY_WITH_TIMEOUT(!meetings.voices().memory().people.value(kTomas).last().print.values.isEmpty(), kListening);

        // Forgotten, and not learned again from what they said before.
        meetings.voices().forget(kTomas);
        meetings.voices().linesChanged(second);
        meetings.listen(second);
        QVERIFY(meetings.voices().memory().people.isEmpty());
    }

    // Every meeting they are plainly recognized in teaches more of their voice,
    // one they are only just recognized in once the person says it is them, and
    // a no undoes it. All of it goes with the name it rests on.
    void aVoiceIsKnownBetterWithEveryMeeting()
    {
        Meetings meetings;
        const auto hear = [&meetings](qint16 level) {
            const qint64 id = meetings.add({{kSpeaker1, level}});
            meetings.listen(id);
            return id;
        };
        const auto who = [&meetings](qint64 id) { return meetings.speakers(id).first(); };
        const qint64 first = meetings.add({{kSpeaker1, 2000}});
        QVERIFY(meetings.voices().nameSpeaker(first, kSpeaker1, kTomas, true));
        QTRY_VERIFY_WITH_TIMEOUT(meetings.knows(kTomas), kListening);
        QCOMPARE(who(hear(7600)), kSpeaker1);
        const qint64 plain = hear(5500);
        QCOMPARE(who(plain), kTomas);
        const qint64 barely = hear(7600);
        QCOMPARE(who(barely), kTomas);
        QCOMPARE(who(hear(9200)), kSpeaker1);
        QVERIFY(meetings.voices().nameSpeaker(barely, kTomas, kTomas, true));
        meetings.listen(barely);
        const qint64 far = hear(9200);
        QCOMPARE(who(far), kTomas);

        QCOMPARE(meetings.voices().decline(far, kTomas), kSpeaker1);
        meetings.listen(far);
        QCOMPARE(who(far), kSpeaker1);
        QVERIFY(meetings.voices().nameSpeaker(first, kTomas, kSpeaker1, true));
        QVERIFY(meetings.voices().nameSpeaker(barely, kTomas, kSpeaker1, true));
        QVERIFY(meetings.voices().memory().people.isEmpty());
        QCOMPARE(who(hear(5500)), kSpeaker1);
    }

    // A name taken back takes back what it taught, and one given wrongly by
    // Speecher isn't given again.
    void aCorrectedNameIsLearnedAgain()
    {
        Meetings meetings;
        const qint64 first = meetings.add({{kSpeaker1, 2000}});
        QVERIFY(meetings.voices().nameSpeaker(first, kSpeaker1, kTomas, true));
        QTRY_VERIFY_WITH_TIMEOUT(meetings.knows(kTomas), kListening);
        const qint64 second = meetings.add({{kSpeaker1, 2000}});
        meetings.listen(second);
        QCOMPARE(meetings.speakers(second), QStringList{kTomas});
        QVERIFY(meetings.voices().nameSpeaker(second, kTomas, kSpeaker1, true));
        meetings.listen(second);
        QCOMPARE(meetings.speakers(second), QStringList{kSpeaker1});

        QVERIFY(meetings.voices().nameSpeaker(first, kTomas, kPriya, true));
        QTRY_VERIFY_WITH_TIMEOUT(meetings.knows(kPriya), kListening);
        QCOMPARE(meetings.voices().memory().people.keys(), QStringList{kPriya});
    }

    // In a room one microphone hears everyone, also once the meeting is over.
    void peopleInARoomAreTheirOwn()
    {
        Meetings meetings;
        const qint64 id = meetings.add({{kSpeaker1, 2000}, {kSpeaker2, 9000}}, true);
        QVERIFY(meetings.voices().nameSpeaker(id, kSpeaker1, kTomas, true));
        QTRY_VERIFY_WITH_TIMEOUT(meetings.knows(kTomas), kListening);
        meetings.listen(id);
        QCOMPARE(meetings.speakers(id), QStringList({kTomas, kSpeaker2}));
    }

    // Nor because the meeting they were named in is deleted, whose number the
    // next one gets.
    void aVoiceOutlivesItsMeeting()
    {
        Meetings meetings;
        const qint64 first = meetings.add({{kSpeaker1, 2000}});
        QVERIFY(meetings.voices().nameSpeaker(first, kSpeaker1, kTomas, true));
        QTRY_VERIFY_WITH_TIMEOUT(meetings.knows(kTomas), kListening);
        QVERIFY(meetings.controller.history()->remove(first));
        const qint64 next = meetings.add({{kSpeaker1, 9000}});
        QCOMPARE(next, first);
        // As its second pass does.
        meetings.voices().linesChanged(next);
        meetings.listen(next);
        QVERIFY(meetings.knows(kTomas));
        QCOMPARE(meetings.speakers(next), QStringList{kSpeaker1});
    }

    // One deleted while it is listened to asks nothing of the next, which gets
    // its number and is listened to itself.
    void aDeletedMeetingIsListenedToNoMore()
    {
        Meetings meetings;
        const qint64 known = meetings.add({{kSpeaker1, 2000}});
        QVERIFY(meetings.voices().nameSpeaker(known, kSpeaker1, kTomas, true));
        QTRY_VERIFY_WITH_TIMEOUT(meetings.knows(kTomas), kListening);
        const qint64 deleted = meetings.add({{kSpeaker1, 8200}});
        bool done = false;
        meetings.voices().listen(deleted, &meetings.controller, [&done] { done = true; });
        QVERIFY(!done);
        QVERIFY(meetings.controller.history()->remove(deleted));
        QTRY_VERIFY_WITH_TIMEOUT(done, kListening);
        const qint64 next = meetings.add({{kSpeaker1, 3000}});
        QCOMPARE(next, deleted);
        QVERIFY(meetings.voices().memory().guesses.isEmpty());
        meetings.listen(next);
        QCOMPARE(meetings.speakers(next), QStringList{kTomas});
    }

    // Nobody is forgotten because a meeting's audio is gone.
    void aVoiceOutlivesItsAudio()
    {
        Meetings meetings;
        const qint64 id = meetings.add({{kSpeaker1, 2000}, {kSpeaker2, 9000}});
        QVERIFY(meetings.voices().nameSpeaker(id, kSpeaker1, kTomas, true));
        QTRY_VERIFY_WITH_TIMEOUT(meetings.knows(kTomas), kListening);
        QVERIFY(QFile::remove(meetings.folder.filePath(QStringLiteral("%1.wav").arg(id))));
        QVERIFY(meetings.voices().nameSpeaker(id, kSpeaker2, kPriya, true));
        meetings.listen(id);
        QVERIFY(meetings.knows(kTomas));
    }

    // Audio the person doesn't keep teaches the voice before it goes.
    void aVoiceIsLearnedBeforeItsAudioGoes()
    {
        Meetings meetings;
        meetings.controller.settings()->edit([](AppSettings &draft) { draft.recording.secondPass = false; return true; });
        const qint64 known = meetings.add({{kSpeaker1, 14000}});
        QVERIFY(meetings.voices().nameSpeaker(known, kSpeaker1, kPriya, true));
        QTRY_VERIFY_WITH_TIMEOUT(meetings.knows(kPriya), kListening);
        const qint64 id = meetings.add({{kSpeaker1, 14000}});
        HistoryStore &history = *meetings.controller.history();
        const QString audio = history.audioFile(*history.entry(id));
        QVERIFY(history.setSecondPass(id, {.state = HistorySecondPass::State::Waiting, .deletesAudio = true}));
        QTRY_COMPARE(history.entry(id)->audioPath, QString());
        QVERIFY(!QFile::exists(audio));
        QCOMPARE(meetings.speakers(id), QStringList{kPriya});
    }

    // Turned off, it neither learns nor recognizes, and forgets nobody.
    void turnedOffItListensToNobody()
    {
        Meetings meetings;
        const qint64 first = meetings.add({{kSpeaker1, 2000}});
        QVERIFY(meetings.voices().nameSpeaker(first, kSpeaker1, kTomas, true));
        QTRY_VERIFY_WITH_TIMEOUT(meetings.knows(kTomas), kListening);
        meetings.controller.settings()->edit([](AppSettings &draft) { draft.recording.rememberVoices = false; return true; });
        const qint64 second = meetings.add({{kSpeaker1, 2000}, {kSpeaker2, 14000}});
        QVERIFY(meetings.voices().nameSpeaker(second, kSpeaker2, kPriya, true));
        meetings.listen(second);
        QCOMPARE(meetings.speakers(second), QStringList({kSpeaker1, kPriya}));
        QCOMPARE(meetings.voices().memory().people.keys(), QStringList{kTomas});
    }
};

SPEECHER_TEST_SUITE(meeting_voices, MeetingVoicesTests)

#include "test_meeting_voices.moc"
