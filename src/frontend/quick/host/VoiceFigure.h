#pragma once

#include "AutoLevel.h"

#include <QQmlEngine>
#include <QQuickItem>

namespace speecher {

// One frame of a figure: its shader's uniform block after the matrix and
// opacity (shaders/voicefigure.glsl), std140, member for member.
struct FigureFrame {
    static constexpr int kHeld = 64;

    // What the voice did lately, newest first: how far it pulled the cut, 60
    // a second; how loud each of Hot Echo's ridges was; or how loud it was,
    // 90 a second, for Exposure and Trace.
    float history[kHeld];
    // Where the line starts and ends, from the middle, and a bulge running
    // along it: its place and its size.
    float line[2];
    float bulge[2];
    float size[2];
    float middle;
    float px;
    float time;
    float loud;
    float glint;
    float sealed;
    float sub;
    float depth;
    float first;
    float age;
    float ending;
    float travel;
    float spin;
    float pulse;
    float alpha;
};

// How a figure moves: a popup style's own animation, from its arrival, as it
// follows the voice, for as long as the work after it takes, to its ending.
// Lengths are in pixels and times in seconds.
class FigureMotion {
public:
    enum class Style { Cut, Exposure, HotEcho, Trace };

    void setStyle(Style style);
    Style style() const { return m_style; }

    // The dictation as the figure follows it.
    struct Now {
        // Up, from the start of a dictation until its text is out.
        bool shown = false;
        // No longer listening: the words are being worked on.
        bool working = false;
        qreal level = 0;
        // How far the pill of words has come out, 0 to 1. The Cut and Hot
        // Echo wait for it to be back in before they close.
        qreal pill = 0;
        // Reduced motion: it fades in and out, and only swells slowly.
        bool calm = false;
    };
    void step(qreal dt, const Now &now);

    // Not up, and its ending is over.
    bool gone() const { return m_phase == Phase::Gone; }
    // size and middle and px are the item's.
    const FigureFrame &frame() const { return m_frame; }

private:
    enum class Phase { Gone, Listening, Working, Leaving };

    void enter(Phase phase);
    void stepCut(qreal dt, const Now &now);
    void stepEcho(qreal dt, const Now &now);
    void stepHeat(qreal dt, const Now &now);

    Style m_style = Style::Cut;
    Phase m_phase = Phase::Gone;
    FigureFrame m_frame{};
    AutoLevel m_loudness;
    // Since it arrived, since its phase began, and when in Leaving the pill
    // was back in.
    qreal m_age = 0;
    qreal m_since = 0;
    qreal m_pillIn = 0;
    qreal m_loud = 0;
    qreal m_slow = 0;
    // The spring the voice pulls on: the cut's opening or Hot Echo's depth.
    qreal m_pull = 0;
    qreal m_pullSpeed = 0;
    // Samples since the newest in the history, and Hot Echo's ridges so far.
    qreal m_sub = 0;
    int m_first = 0;
    // Exposure's and Trace's clock from the end of listening; less than 0
    // before it.
    qreal m_ending = -1;
};

// The animation of the popup styles that have one of their own: The Cut,
// Exposure, Hot Echo and Trace. A fragment shader draws each from
// FigureMotion's frame. The software renderer runs no shaders, and draws
// nothing. Call advance once a frame while it is not gone.
class VoiceFigure : public QQuickItem {
    Q_OBJECT
    QML_ELEMENT
    // "cut", "exposure", "hotEcho" or "trace". A change ends what it plays.
    Q_PROPERTY(QString style MEMBER m_styleName WRITE setStyle NOTIFY styleChanged)
    Q_PROPERTY(bool shown MEMBER m_shown WRITE setShown)
    Q_PROPERTY(bool working MEMBER m_working)
    // The voice level, 0 to 1.
    Q_PROPERTY(qreal level MEMBER m_level)
    Q_PROPERTY(qreal pill MEMBER m_pill)
    // Theme.movement: 0 is reduced motion.
    Q_PROPERTY(qreal movement MEMBER m_movement)
    Q_PROPERTY(bool gone READ gone NOTIFY goneChanged)
    // How far below the item's top the figure's middle is.
    Q_PROPERTY(qreal middle READ middle CONSTANT)
    // How far the figure reaches as it listens: its width, about its middle,
    // and its height above it.
    Q_PROPERTY(QSizeF reach READ reach NOTIFY styleChanged)

public:
    explicit VoiceFigure(QQuickItem *parent = nullptr);

    void setStyle(const QString &style);
    void setShown(bool shown);
    bool gone() const { return !m_shown && m_motion.gone(); }
    qreal middle() const { return kMiddle; }
    QSizeF reach() const;

    // Moves on by seconds and draws the next frame.
    Q_INVOKABLE void advance(qreal seconds);

protected:
    QSGNode *updatePaintNode(QSGNode *old, UpdatePaintNodeData *) override;

signals:
    void goneChanged();
    void styleChanged();

private:
    static constexpr qreal kMiddle = 100;

    FigureMotion m_motion;
    QString m_styleName;
    bool m_shown = false;
    bool m_working = false;
    qreal m_level = 0;
    qreal m_pill = 0;
    qreal m_movement = 1;
};

} // namespace speecher
