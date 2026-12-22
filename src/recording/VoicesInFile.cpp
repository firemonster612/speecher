#include "recording/VoicesInFile.h"

#include "providers/SpeechAudio.h"
#include "providers/VoicePrinter.h"
#include "recording/StereoFile.h"

#include <QDebug>

#include <algorithm>

namespace speecher {
namespace {

// A shorter line is a yes or an mm-hm, which others often talk over.
constexpr qint64 kShortestLineMs = 1500;

qsizetype bytesOf(qint64 ms)
{
    return qsizetype(ms * kSpeechBytesPerSecond / 1000) / 2 * 2;
}

} // namespace

VoicesInFile::VoicesInFile(const QString &path, bool room, const QList<HistoryLine> &lines, VoicePrinter *printer,
                           QObject *parent)
    : QObject(parent)
    , m_room(room)
    , m_printer(printer)
    , m_file(new StereoFile(path, this))
    , m_lines(lines)
{
    m_printer->setParent(this);
    m_lines.removeIf([](const HistoryLine &line) { return line.endMs - line.startMs < kShortestLineMs; });
    std::ranges::stable_sort(m_lines, std::greater(), [](const HistoryLine &line) { return line.endMs - line.startMs; });
    QMap<QString, qint64> taken;
    m_lines.removeIf([&taken](const HistoryLine &line) {
        qint64 &ms = taken[line.speaker];
        return ms >= kMostVoiceMs || (ms += line.endMs - line.startMs, false);
    });
    std::ranges::stable_sort(m_lines, {}, &HistoryLine::startMs);
    connect(m_file, &StereoFile::heard, this,
            [this](const QByteArray &left, const QByteArray &right) { hear(m_room ? left : right); });
    connect(m_file, &StereoFile::finished, this, &VoicesInFile::printNext);
    connect(m_file, &StereoFile::failed, this, [this](const QString &message) {
        qWarning().noquote() << "voices could not be heard: " + message;
        m_said.clear();
        printNext();
    });
}

void VoicesInFile::start()
{
    m_file->start();
}

void VoicesInFile::hear(const QByteArray &pcm)
{
    const qsizetype end = m_heardBytes + pcm.size();
    for (const HistoryLine &line : std::as_const(m_lines)) {
        const qsizetype from = std::max(bytesOf(line.startMs), m_heardBytes);
        const qsizetype to = std::min(bytesOf(line.endMs), end);
        if (from < to) {
            m_said[line.speaker] += QByteArrayView(pcm).sliced(from - m_heardBytes, to - from);
        }
    }
    m_heardBytes = end;
}

void VoicesInFile::printNext()
{
    m_said.removeIf([](const auto &said) { return said.value().size() < bytesOf(kLeastVoiceMs); });
    if (m_said.isEmpty()) {
        emit finished(m_voices);
        return;
    }
    const QString name = m_said.firstKey();
    m_printer->print(m_said.take(name), [this, name](const std::optional<VoicePrint> &print) {
        if (print) {
            m_voices.insert(name, *print);
        }
        printNext();
    });
}

} // namespace speecher
