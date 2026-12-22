#pragma once

#include "core/CallVoices.h"
#include "providers/SpeakerTracker.h"

#include <QMap>

#include <functional>
#include <optional>

namespace speecher {

class VoicePrinter;

// A tracker's turns with each checked against the voices in the call, so more
// people are told apart than the tracker has labels for. What someone says
// between two pauses is checked once it is long enough, and may change speaker
// then. With its labels taken, the tracker gives someone new scraps of
// others' turns or none, so from then on speech counts whether it has a turn or
// not.
class VoiceCheckedTracker final : public SpeakerTracker {
    Q_OBJECT

public:
    // Takes both. labels: how many people the tracker tells apart.
    VoiceCheckedTracker(SpeakerTracker *tracker, int labels, VoicePrinter *printer, QObject *parent = nullptr);

    void sendAudio(const QByteArray &pcm) override;
    void finishInput() override;

private:
    // What one person says without a pause, by when it began.
    struct Piece {
        qint64 endMs = 0;
        // The tracker's, 0 for none.
        int label = 0;
        // Nothing until it is known, if it ever is.
        std::optional<int> speaker{};
    };

    void hearPauses();
    void check();
    // startMs to endMs, which is the end of the speech so far where open.
    void check(qint64 startMs, qint64 endMs, bool open);
    void print(qint64 startMs, const Piece &piece);
    // Whether any piece got its speaker.
    bool nameHeard();
    void report();

    SpeakerTracker *m_tracker;
    const int m_labels;
    VoicePrinter *m_printer;
    CallVoices m_voices;
    QList<SpeakerTurn> m_turns;
    qint64 m_settledMs = 0;
    bool m_ended = false;
    // Whether the tracker has a label left at most, which it may never give.
    bool m_full = false;

    // The audio from m_audioStart, in bytes, on, and how far it is searched
    // for pauses.
    QByteArray m_audio;
    qsizetype m_audioStart = 0;
    qsizetype m_searched = 0;
    // Speech between pauses that is still to be checked, the last one open
    // while nothing ends it.
    struct Speech {
        qint64 startMs = 0;
        qint64 endMs = 0;
        bool open = true;
    };
    QList<Speech> m_speech;
    QMap<qint64, Piece> m_pieces;
    // The pieces being printed, in the order they are given a speaker, which
    // the prints may not come in.
    struct Printing {
        qint64 startMs = 0;
        bool done = false;
        std::optional<VoicePrint> print{};
    };
    QList<Printing> m_printing;
    // The tracker's last signal, once nothing is printed any more.
    std::function<void()> m_end;
};

} // namespace speecher
