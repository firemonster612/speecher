#pragma once

// Audio written to a file as it is heard, a dictation's microphone in
// History's audio folder or a Recording's two sides beside its transcript:
// AAC (about 0.25 MB a minute a channel) where Qt's media backend encodes it,
// else 16 kHz WAV.

#include <QAudioFormat>
#include <QByteArray>
#include <QList>
#include <QObject>
#include <QString>

class QAudioBufferInput;
class QMediaCaptureSession;
class QMediaRecorder;
class QFile;

namespace speecher {

class HistoryAudioWriter : public QObject {
    Q_OBJECT

public:
    // A dictation's: a mono file in folder, which is made the owner's alone,
    // under a name of its own ending in .part until it is finished.
    explicit HistoryAudioWriter(const QString &folder, QObject *parent = nullptr);
    // stem.aac, or stem.wav, in folder, with channels interleaved in each
    // write. It has its name from the start and can be played while it is
    // written, and what was written outlives a crash. A name that is taken is
    // an error, never written over, unless goesOn: then the file goes on where
    // it ends, and stays whatever becomes of this writer.
    HistoryAudioWriter(const QString &folder, const QString &stem, int channels, bool goesOn = false,
                       QObject *parent = nullptr);
    ~HistoryAudioWriter() override;

    // 16 kHz 16-bit PCM, its channels interleaved; mono as the microphone
    // delivers it.
    void write(const QByteArray &pcm);
    // Ends the file and returns the name it takes, relative to the folder;
    // empty when it heard nothing or it couldn't be written. An encoder may
    // still be writing: finished says how that went.
    QString finish();
    // Throws the audio away, and the writer with it, with no finished.
    void discard();

    // The format write() takes.
    static QAudioFormat pcmFormat(int channels = 1);

signals:
    // Once, after finish() or a failure on the way: the file's name once it
    // has it, or empty with why it couldn't be written (empty too when
    // nothing was heard). One that went on has its name whatever happens. The
    // writer deletes itself after.
    void finished(const QString &name, const QString &error);

private:
    HistoryAudioWriter(const QString &folder, const QString &stem, int channels, bool readable, bool goesOn,
                       QObject *parent);
    // Where it is written until it is finished.
    QString writingPath() const;
    bool writeWavHeader();
    void sendPending();
    void finishEncoding(const QString &error);
    void goWhenStopped();

    QString m_folder;
    QString m_name;
    // The first write that failed, or the encoder's error.
    QString m_error;
    int m_channels = 1;
    // Under its own name from the start, and playable as it grows.
    bool m_readable = false;
    bool m_encoded = false;
    bool m_opened = false;
    // Finished, so it stays.
    bool m_kept = false;
    bool m_finishing = false;
    bool m_discarded = false;
    bool m_endSent = false;
    qint64 m_samples = 0;
    qint64 m_samplesSent = 0;
    // What a readable file, or any WAV, is written through.
    QFile *m_file = nullptr;
    QMediaCaptureSession *m_session = nullptr;
    QAudioBufferInput *m_input = nullptr;
    QMediaRecorder *m_recorder = nullptr;
    QList<QByteArray> m_pending;
};

} // namespace speecher
