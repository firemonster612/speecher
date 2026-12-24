#include "core/history/HistoryAudioWriter.h"

#include "core/history/HistoryAudioFile.h"

#include <QAudioBuffer>
#include <QAudioBufferInput>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMediaCaptureSession>
#include <QMediaFormat>
#include <QMediaRecorder>
#include <QUuid>
#include <QtEndian>

#include <atomic>

namespace speecher {

// Remembers a write the disk didn't take, which the encoder, writing on a
// thread of its own, says nothing of.
class AudioOutputFile : public QFile {
public:
    using QFile::QFile;

    bool failed() const { return m_failed; }

protected:
    qint64 writeData(const char *data, qint64 size) override
    {
        const qint64 written = QFile::writeData(data, size);
        if (written != size) {
            m_failed = true;
        }
        return written;
    }

private:
    std::atomic_bool m_failed = false;
};

namespace {

constexpr int sampleRate = 16000;
constexpr int bytesPerSample = 2;
constexpr int aacBitRate = 32000;
constexpr int kWavHeaderBytes = 44;

// Whether Qt's media backend here encodes AAC into MP4; asked once, since the
// answer can't change while Speecher runs.
bool encodesAac()
{
    static const bool encodes = [] {
        QMediaFormat format(QMediaFormat::MPEG4);
        format.setAudioCodec(QMediaFormat::AudioCodec::AAC);
        return format.isSupported(QMediaFormat::Encode);
    }();
    return encodes;
}

// A canonical 44-byte header for dataBytes of 16 kHz 16-bit PCM.
QByteArray wavHeader(quint32 dataBytes, quint16 channels)
{
    QByteArray header(44, '\0');
    char *at = header.data();
    const auto put32 = [&at](quint32 value, int offset) { qToLittleEndian(value, at + offset); };
    const auto put16 = [&at](quint16 value, int offset) { qToLittleEndian(value, at + offset); };
    memcpy(at, "RIFF", 4);
    put32(36 + dataBytes, 4);
    memcpy(at + 8, "WAVEfmt ", 8);
    put32(16, 16);
    put16(1, 20);
    put16(channels, 22);
    put32(sampleRate, 24);
    put32(sampleRate * bytesPerSample * channels, 28);
    put16(bytesPerSample * channels, 32);
    put16(16, 34);
    memcpy(at + 36, "data", 4);
    put32(dataBytes, 40);
    return header;
}

// A voice is as private as the words: the folder, made where it is
// missing, is the owner's alone.
QString ownersOnly(const QString &folder)
{
    QDir().mkpath(folder);
    QFile::setPermissions(folder, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return folder;
}

} // namespace

QAudioFormat HistoryAudioWriter::pcmFormat(int channels)
{
    QAudioFormat format;
    format.setSampleRate(sampleRate);
    format.setChannelCount(channels);
    format.setSampleFormat(QAudioFormat::Int16);
    return format;
}

HistoryAudioWriter::HistoryAudioWriter(const QString &folder, QObject *parent)
    : HistoryAudioWriter(ownersOnly(folder), QUuid::createUuid().toString(QUuid::WithoutBraces), 1, false, parent)
{
}

HistoryAudioWriter::HistoryAudioWriter(const QString &folder, const QString &stem, int channels, bool goesOn,
                                       QObject *parent)
    : QObject(parent)
    , m_folder(folder)
    , m_channels(channels)
    , m_encoded(encodesAac())
{
    QDir().mkpath(folder);
    // ADTS has no index to write at the end, so it plays as it grows; M4A
    // doesn't open until it is finished.
    m_name = stem + (m_encoded ? QStringLiteral(".aac") : QStringLiteral(".wav"));
    if (const QString before = goesOn ? readableAudioFile(folder, stem) : QString(); !before.isEmpty()) {
        m_name = QFileInfo(before).fileName();
        m_encoded = before.endsWith(QLatin1String(".aac"));
        m_kept = true;
    }
    // Unbuffered: the media backend holds 256 KB back from a file it opens
    // itself, half a minute of a call.
    m_file = new AudioOutputFile(QDir(m_folder).filePath(m_name), this);
    const ReadableAudio before = m_kept ? readableAudio(m_file->fileName()) : ReadableAudio{};
    m_samples = m_encoded ? 0 : before.samples;
    const QIODevice::OpenMode mode = m_kept ? QIODevice::ReadWrite : QIODevice::WriteOnly | QIODevice::NewOnly;
    // Less what a crash left half written.
    m_opened = m_file->open(mode | QIODevice::Unbuffered) && (!m_kept || m_file->resize(before.bytes))
        && m_file->seek(before.bytes);
    if (!m_opened || (!m_encoded && !writeWavHeader())) {
        m_error = m_file->errorString();
        qWarning().noquote() << "history audio could not be written path=" + m_file->fileName() << m_error;
        return;
    }
    m_file->setPermissions(QFile::ReadOwner | QFile::WriteOwner);
    if (!m_encoded) {
        return;
    }
    m_session = new QMediaCaptureSession(this);
    m_input = new QAudioBufferInput(pcmFormat(m_channels), this);
    m_recorder = new QMediaRecorder(this);
    m_session->setAudioBufferInput(m_input);
    m_session->setRecorder(m_recorder);
    QMediaFormat format(QMediaFormat::AAC);
    format.setAudioCodec(QMediaFormat::AudioCodec::AAC);
    m_recorder->setMediaFormat(format);
    m_recorder->setAudioBitRate(aacBitRate);
    m_recorder->setAudioChannelCount(m_channels);
    m_recorder->setAudioSampleRate(sampleRate);
    m_recorder->setOutputDevice(m_file);
    // The empty buffer finish() sends ends the recording.
    m_recorder->setAutoStop(true);
    connect(m_input, &QAudioBufferInput::readyToSendAudioBuffer, this, &HistoryAudioWriter::sendPending);
    connect(m_recorder, &QMediaRecorder::recorderStateChanged, this, [this](QMediaRecorder::RecorderState state) {
        if (state == QMediaRecorder::StoppedState && m_finishing) {
            finishEncoding(m_file->failed() ? m_file->errorString() : QString());
        }
    });
    connect(m_recorder, &QMediaRecorder::errorOccurred, this, [this](QMediaRecorder::Error, const QString &message) {
        qWarning().noquote() << "history audio could not be encoded:" << message;
        finishEncoding(message.isEmpty() ? QStringLiteral("the encoder failed") : message);
    });
    m_recorder->record();
}

HistoryAudioWriter::~HistoryAudioWriter()
{
    if (m_recorder) {
        // Nothing it says now reaches a writer that is going.
        m_recorder->disconnect(this);
        m_recorder->stop();
    }
    // The encoder and the file let go of it first: Windows won't delete a
    // file still open. Whatever wasn't told to finish goes; what was keeps
    // all that is written, though Speecher quits before the encoder is done.
    delete m_session;
    delete m_recorder;
    delete m_input;
    m_file->close();
    const bool finishing = m_finishing && !m_discarded && m_samples > 0;
    if (m_opened && !m_kept && !finishing) {
        m_file->remove();
    }
}

bool HistoryAudioWriter::holdsAudio() const
{
    return QFileInfo(*m_file).size() > (m_encoded ? 0 : kWavHeaderBytes);
}

bool HistoryAudioWriter::opened() const
{
    return m_opened;
}

bool HistoryAudioWriter::failed() const
{
    return m_file->failed();
}

QString HistoryAudioWriter::fileName() const
{
    return m_name;
}

// Leaves the file at its end.
bool HistoryAudioWriter::writeWavHeader()
{
    const quint32 bytes = quint32(m_samples * bytesPerSample * m_channels);
    return m_file->seek(0) && m_file->write(wavHeader(bytes, quint16(m_channels))) == 44 && m_file->seek(44 + bytes);
}

void HistoryAudioWriter::write(const QByteArray &pcm)
{
    if (m_finishing || m_discarded || pcm.isEmpty()) {
        return;
    }
    m_samples += pcm.size() / (bytesPerSample * m_channels);
    if (!m_encoded) {
        // The header follows the file's length, as a player goes by it.
        if (m_error.isEmpty() && (m_file->write(pcm) != pcm.size() || !writeWavHeader())) {
            m_error = m_file->errorString();
        }
        return;
    }
    if (!m_recorder) {
        return;
    }
    m_pending.append(pcm);
    sendPending();
}

// Hands the encoder what it can take now; the rest waits for it to be ready.
void HistoryAudioWriter::sendPending()
{
    while (!m_pending.isEmpty()) {
        const QAudioBuffer buffer(m_pending.first(), pcmFormat(m_channels), m_samplesSent * 1000000 / sampleRate);
        if (!m_input->sendAudioBuffer(buffer)) {
            return;
        }
        m_samplesSent += m_pending.takeFirst().size() / (bytesPerSample * m_channels);
    }
    if (m_finishing && !m_endSent) {
        m_endSent = m_input->sendAudioBuffer({});
    }
}

QString HistoryAudioWriter::finish()
{
    if (m_finishing || m_discarded) {
        return {};
    }
    m_finishing = true;
    if (m_samples == 0) {
        finishEncoding({});
        return {};
    }
    if (m_recorder) {
        sendPending();
        return m_name;
    }
    if (m_error.isEmpty() && !writeWavHeader()) {
        m_error = m_file->errorString();
    }
    m_file->close();
    finishEncoding(m_error);
    return m_error.isEmpty() ? m_name : QString();
}

// Names the file, unless nothing of it was written, then says so once, with
// what went wrong, and goes. Nothing heard is no file and no error, but one
// that went on is there either way.
void HistoryAudioWriter::finishEncoding(const QString &error)
{
    if (m_discarded) {
        return;
    }
    m_discarded = true;
    // What was written before an error still plays.
    m_kept = m_kept || (m_samples > 0 && holdsAudio());
    if (!m_recorder || m_recorder->recorderState() == QMediaRecorder::StoppedState) {
        m_file->close();
    }
    emit finished(m_kept ? m_name : QString(), m_samples > 0 ? error : QString());
    goWhenStopped();
}

void HistoryAudioWriter::discard()
{
    m_discarded = true;
    goWhenStopped();
}

// The encoder lets go of its file only once it has stopped, and Windows
// won't delete a file still open, so the writer goes after that.
void HistoryAudioWriter::goWhenStopped()
{
    if (!m_recorder || m_recorder->recorderState() == QMediaRecorder::StoppedState) {
        deleteLater();
        return;
    }
    connect(m_recorder, &QMediaRecorder::recorderStateChanged, this, [this](QMediaRecorder::RecorderState state) {
        if (state == QMediaRecorder::StoppedState) {
            deleteLater();
        }
    });
    connect(m_recorder, &QMediaRecorder::errorOccurred, this, &QObject::deleteLater);
    m_recorder->stop();
}

} // namespace speecher
