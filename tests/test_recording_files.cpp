#include "common/test_suites.h"

#include "core/history/HistoryAudioFile.h"
#include "recording/RecordingAudio.h"
#include "recording/RecordingPresentation.h"
#include "recording/RecordingSession.h"

#include <QAudioBuffer>
#include <QAudioDecoder>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtEndian>

#include <cmath>
#include <utility>

using namespace speecher;

namespace {

QByteArray fileBytes(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

// AAC pads a file's ends, and ADTS doesn't say by how much. Apple's encoder
// adds a quarter of a second, whatever the length.
constexpr qint64 encoderPaddingMs = 300;

struct DecodedAudio {
    qint64 ms = 0;
    int channels = 0;
};

// What a player finds in the file as it is now.
DecodedAudio decodedAudio(const QString &path)
{
    QAudioDecoder decoder;
    decoder.setSource(QUrl::fromLocalFile(path));
    DecodedAudio decoded;
    qint64 us = 0;
    QObject::connect(&decoder, &QAudioDecoder::bufferReady, &decoder, [&] {
        const QAudioBuffer buffer = decoder.read();
        us += buffer.duration();
        decoded.channels = buffer.format().channelCount();
    });
    bool done = false;
    QObject::connect(&decoder, &QAudioDecoder::finished, &decoder, [&done] { done = true; });
    QObject::connect(&decoder, qOverload<QAudioDecoder::Error>(&QAudioDecoder::error), &decoder, [&done] { done = true; });
    decoder.start();
    if (!QTest::qWaitFor([&done] { return done; }, 10000)) {
        return {};
    }
    decoded.ms = us / 1000;
    return decoded;
}

} // namespace

class RecordingFileTests : public QObject {
    Q_OBJECT

private slots:
    // One line per utterance, timed from the start and flushed at once; a file
    // that exists is never written to, the next free name is.
    void aRecordingTranscriptAppendsTimedLinesBesideExistingFiles()
    {
        const QDateTime startedAt(QDate(2026, 10, 7), QTime(9, 5));
        QCOMPARE(recordingPath(QStringLiteral("/calls"), {}, RecordingFormat::Markdown, startedAt),
                 QStringLiteral("/calls/2026-10-07-0905.md"));
        QCOMPARE(recordingPath(QStringLiteral("/calls"), QStringLiteral(" Weekly sync: Q3/Q4! "), RecordingFormat::PlainText,
                               startedAt),
                 QStringLiteral("/calls/weekly-sync-q3-q4-2026-10-07-0905.txt"));
        QCOMPARE(recordingPath(QStringLiteral("/calls"), QStringLiteral("Café über"), RecordingFormat::Markdown, startedAt),
                 QStringLiteral("/calls/café-über-2026-10-07-0905.md"));
        const QString path = m_dir.filePath(QStringLiteral("calls/call.md"));
        RecordingTranscript first;
        QString error;
        QVERIFY2(first.create(path, &error), qPrintable(error));
        QCOMPARE(first.path(), path);
        QVERIFY(first.append(3723456, QStringLiteral("me"), QStringLiteral(" Can you\nlook at it? "), &error));
        // Read while the file is open, as tail -f does.
        QCOMPARE(fileBytes(path), QByteArray("[01:02:03] me: Can you look at it?\n"));
        QVERIFY(first.append(3724000, QStringLiteral("me"), QStringLiteral("Yes."), &error));
        first.close();

        RecordingTranscript second;
        QVERIFY(second.create(path, &error));
        QCOMPARE(second.path(), m_dir.filePath(QStringLiteral("calls/call-2.md")));
        RecordingTranscript third;
        QVERIFY(third.create(path, &error));
        QCOMPARE(third.path(), m_dir.filePath(QStringLiteral("calls/call-3.md")));
        QCOMPARE(fileBytes(path), QByteArray("[01:02:03] me: Can you look at it?\n[01:02:04] me: Yes.\n"));
    }

    // Each side's chunks land where they ended on the recording's clock: a
    // gap is silence, a chunk that arrives a little late closes up, and a
    // side that falls far behind is filled with silence so the other's audio
    // still goes out.
    void aRecordingsAudioLaysBothSidesOnOneClock()
    {
        const auto samples = [](int count, qint16 value) {
            QByteArray pcm(count * 2, Qt::Uninitialized);
            for (int i = 0; i < count; ++i) {
                qToLittleEndian(value, pcm.data() + 2 * i);
            }
            return pcm;
        };
        const auto frame = [](const QByteArray &stereo, qint64 ms) {
            const char *at = stereo.constData() + ms * 16 * 4;
            return std::pair{qFromLittleEndian<qint16>(at), qFromLittleEndian<qint16>(at + 2)};
        };
        StereoTimeline timeline;
        timeline.place(0, 100, samples(1600, 1));
        QVERIFY(timeline.take().isEmpty());
        timeline.place(1, 400, samples(1600, 2));
        timeline.place(0, 400, samples(4800, 3));
        // 50 ms late: no gap.
        timeline.place(0, 550, samples(1600, 4));
        const QByteArray placed = timeline.take();
        QCOMPARE(placed.size(), 400 * 16 * 4);
        QCOMPARE(frame(placed, 50), std::pair(qint16(1), qint16(0)));
        QCOMPARE(frame(placed, 200), std::pair(qint16(3), qint16(0)));
        QCOMPARE(frame(placed, 350), std::pair(qint16(3), qint16(2)));

        timeline.place(0, 3500, samples(16 * 3000, 5));
        QCOMPARE(timeline.take().size(), (3500 - 2000 - 400) * 16 * 4);
        const QByteArray rest = timeline.takeAll();
        QCOMPARE(rest.size(), 2000 * 16 * 4);
        QCOMPARE(frame(rest, 1999), std::pair(qint16(5), qint16(0)));

        // The file holds both sides, as long as the longer.
        RecordingAudio audio(m_dir.filePath(QStringLiteral("call.md")), false);
        for (int chunk = 1; chunk <= 10; ++chunk) {
            audio.hear(0, chunk * 100, samples(1600, 8000));
        }
        audio.hear(1, 1000, samples(1600, 8000));
        QSignalSpy finished(&audio, &RecordingAudio::finished);
        audio.finish();
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);
        const QString path = finished.first().first().toString();
        QCOMPARE(finished.first().last().toString(), QString());
        QVERIFY(path.startsWith(m_dir.filePath(QStringLiteral("call."))));
        QVERIFY(QFile::exists(path));
        const DecodedAudio decoded = decodedAudio(path);
        QCOMPARE(decoded.channels, 2);
        QVERIFY2(std::abs(decoded.ms - 1000) < encoderPaddingMs, qPrintable(QStringLiteral("decoded %1 ms").arg(decoded.ms)));
    }

    // The audio can be opened under its own name while the call runs, and what
    // was heard is still there when nothing ever finishes it, as after a crash.
    void aRecordingsAudioCanBeReadWhileItIsWritten()
    {
        RecordingAudio audio(m_dir.filePath(QStringLiteral("live.md")), false);
        QByteArray chunk(1600 * 2, Qt::Uninitialized);
        int heardMs = 0;
        const auto hearOneSecond = [&] {
            for (int tenth = 0; tenth < 10; ++tenth) {
                for (int i = 0; i < 1600; ++i) {
                    qToLittleEndian(qint16(8000 * std::sin((heardMs * 16 + i) * 0.17)), chunk.data() + 2 * i);
                }
                heardMs += 100;
                audio.hear(0, heardMs, chunk);
                audio.hear(1, heardMs, chunk);
            }
        };
        const auto readableMs = [this] {
            const QStringList files = QDir(m_dir.path()).entryList({QStringLiteral("live.*")}, QDir::Files);
            return files.size() == 1 ? decodedAudio(m_dir.filePath(files.first())).ms : 0;
        };
        for (int second = 0; second < 5; ++second) {
            hearOneSecond();
        }
        QTRY_VERIFY_WITH_TIMEOUT(readableMs() > 4000, 10000);
        hearOneSecond();
        QTRY_VERIFY_WITH_TIMEOUT(readableMs() > 5000, 10000);
        audio.discard();
        QTRY_VERIFY_WITH_TIMEOUT(QDir(m_dir.path()).entryList({QStringLiteral("live.*")}, QDir::Files).isEmpty(), 10000);
    }

    // What Speecher closed during goes on in the same file, where the clock
    // says, less a piece a crash cut short. One that never started again
    // leaves the file as it was.
    void aRecordingsAudioGoesOnWhereItEnded()
    {
        const QString transcript = m_dir.filePath(QStringLiteral("again.md"));
        const auto hear = [](RecordingAudio &audio, int fromMs, int toMs) {
            for (int ms = fromMs + 100; ms <= toMs; ms += 100) {
                audio.hear(0, ms, QByteArray(3200, '\1'));
                audio.hear(1, ms, QByteArray(3200, '\1'));
            }
        };
        const auto finished = [](RecordingAudio &audio) {
            QSignalSpy finished(&audio, &RecordingAudio::finished);
            audio.finish();
            return QTest::qWaitFor([&] { return finished.count() == 1; }, 10000) ? finished.first().first().toString() : QString();
        };
        RecordingAudio before(transcript, false);
        hear(before, 0, 2000);
        const QString path = finished(before);
        QVERIFY(!path.isEmpty());
        QCOMPARE(readableAudioFile(m_dir.path(), QStringLiteral("again")), path);
        const ReadableAudio whole = readableAudio(path);
        QVERIFY2(std::abs(whole.durationMs() - 2000) < encoderPaddingMs, qPrintable(QString::number(whole.durationMs())));
        QCOMPARE(whole.bytes, QFileInfo(path).size());
        {
            QFile file(path);
            QVERIFY(file.open(QIODevice::Append));
            file.write(fileBytes(path).first(3));
        }
        QCOMPARE(readableAudio(path).bytes, whole.bytes);

        RecordingAudio never(transcript, true);
        never.discard();
        QTest::qWait(50);
        QCOMPARE(readableAudio(path).bytes, whole.bytes);

        // Going on and hearing nothing more keeps what there was.
        RecordingAudio silent(transcript, true);
        QCOMPARE(finished(silent), path);
        QCOMPARE(readableAudio(path).bytes, whole.bytes);

        RecordingAudio after(transcript, true);
        hear(after, 5000, 6000);
        QCOMPARE(finished(after), path);
        const DecodedAudio decoded = decodedAudio(path);
        QCOMPARE(decoded.channels, 2);
        QVERIFY2(std::abs(decoded.ms - 6000) < encoderPaddingMs, qPrintable(QStringLiteral("decoded %1 ms").arg(decoded.ms)));
    }

    // Audio that can't take its name says so, rather than a path with no
    // file there.
    void aRecordingsAudioSaysWhyItWasntSaved()
    {
        for (const QString &taken : {QStringLiteral("taken.aac"), QStringLiteral("taken.wav")}) {
            QFile file(m_dir.filePath(taken));
            QVERIFY(file.open(QIODevice::WriteOnly));
        }
        RecordingAudio audio(m_dir.filePath(QStringLiteral("taken.md")), false);
        audio.hear(0, 1000, QByteArray(32000, '\1'));
        QSignalSpy finished(&audio, &RecordingAudio::finished);
        audio.finish();
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);
        QCOMPARE(finished.first().first().toString(), QString());
        QVERIFY(!finished.first().last().toString().isEmpty());
    }

private:
    QTemporaryDir m_dir;
};

SPEECHER_TEST_SUITE(recording_files, RecordingFileTests)

#include "test_recording_files.moc"
