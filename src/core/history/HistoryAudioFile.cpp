#include "core/history/HistoryAudioFile.h"

#include <QDir>
#include <QFile>
#include <QtEndian>

namespace speecher {

QString readableAudioFile(const QString &folder, const QString &stem)
{
    for (const QString &suffix : {QStringLiteral(".aac"), QStringLiteral(".wav")}) {
        if (const QString file = QDir(folder).filePath(stem + suffix); QFile::exists(file)) {
            return file;
        }
    }
    return {};
}

// A WAV's length is its size. ADTS is frames of 1024 samples, each saying how
// long it is.
ReadableAudio readableAudio(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    if (path.endsWith(QLatin1String(".wav"))) {
        constexpr int kHeaderBytes = 44;
        const QByteArray header = file.read(kHeaderBytes);
        const int sampleBytes = header.size() == kHeaderBytes ? qFromLittleEndian<quint16>(header.constData() + 32) : 0;
        if (sampleBytes == 0) {
            return {};
        }
        const qint64 samples = (file.size() - kHeaderBytes) / sampleBytes;
        return {samples, kHeaderBytes + samples * sampleBytes};
    }
    ReadableAudio whole;
    while (file.seek(whole.bytes)) {
        const QByteArray header = file.read(7);
        const auto byte = [&header](int index) { return quint8(header.at(index)); };
        if (header.size() < 7 || byte(0) != 0xff || (byte(1) & 0xf0) != 0xf0) {
            break;
        }
        const qint64 length = (byte(3) & 0x03) << 11 | byte(4) << 3 | byte(5) >> 5;
        if (length < header.size() || whole.bytes + length > file.size()) {
            break;
        }
        whole.bytes += length;
        whole.samples += 1024;
    }
    return whole;
}

} // namespace speecher
