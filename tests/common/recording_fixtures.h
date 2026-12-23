#pragma once

#include "transcription_fixtures.h"

#include "recording/RecordingSession.h"

#include <QPointer>
#include <QRegularExpression>

namespace speecher::test {

inline qsizetype byteCount(const QList<QByteArray> &chunks)
{
    qsizetype bytes = 0;
    for (const QByteArray &chunk : chunks) {
        bytes += chunk.size();
    }
    return bytes;
}

// Each line of a recording as "speaker: text", without its time.
inline QStringList recordedLines(const QString &path)
{
    QStringList lines = readFile(path).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (QString &line : lines) {
        line.remove(QRegularExpression(QStringLiteral("^\\[\\d\\d:\\d\\d:\\d\\d\\] ")));
    }
    return lines;
}

// A suite that records with codex, a service that writes each text the test has
// it finalise.
class RecordingSuite : public TranscriptionSuite {
protected:
    // A provider that streams finals as Codex does and, with connects,
    // connects each attempt at once; m_codex is the latest instance, the one
    // a session's attempts go to.
    void registerStreamingCodex(bool connects = true)
    {
        m_registry->registerSpeechProvider({QStringLiteral("codex"), QStringLiteral("ChatGPT Codex")},
                                           [this, connects](QObject *parent) {
                                               auto *codex = new FakeSpeechTranscriber(parent);
                                               codex->providerId = QStringLiteral("codex");
                                               codex->streamsFinals = true;
                                               if (connects) {
                                                   codex->onStartAttempt = [codex] { codex->emitConnected(); };
                                               }
                                               m_codex = codex;
                                               m_codexes << codex;
                                               return codex;
                                           });
    }

    // The providers that streamed, oldest first: a two-stream recording's
    // microphone, then its system audio.
    QList<FakeSpeechTranscriber *> streamingCodexes() const
    {
        QList<FakeSpeechTranscriber *> streaming;
        for (const QPointer<FakeSpeechTranscriber> &codex : m_codexes) {
            if (codex && codex->startCalls > 0) {
                streaming << codex;
            }
        }
        return streaming;
    }

    // Starts recording into path, or the default file in m_dir, and waits for
    // the start's outcome. Returns the file, or empty with error set.
    QString startRecording(RecordingSession &recording,
                           const QString &path,
                           QString *error,
                           const QStringList &vocabulary = {},
                           bool microphoneOnly = false)
    {
        std::optional<QString> outcome;
        const QString file = path.isEmpty() ? recordingPath(m_dir.filePath(QStringLiteral("recordings")), {},
                                                            RecordingFormat::Markdown, QDateTime::currentDateTime())
                                            : path;
        recording.start({file, {}, vocabulary, microphoneOnly}, [&outcome](const QString &failure) { outcome = failure; });
        if (!QTest::qWaitFor([&outcome] { return outcome.has_value(); }, 10000)) {
            *error = QStringLiteral("the start never finished");
            return {};
        }
        *error = *outcome;
        return error->isEmpty() ? recording.status().path : QString();
    }

    QPointer<FakeSpeechTranscriber> m_codex;
    // Every provider registerStreamingCodex made, oldest first.
    QList<QPointer<FakeSpeechTranscriber>> m_codexes;
};

} // namespace speecher::test
