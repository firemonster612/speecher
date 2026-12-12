// Keeps a bounded sequence of distinct post-paste images for one model request.
#pragma once

#include <QImage>

namespace speecher {

class LearningFrames {
public:
    void sample(QImage window);
    // Pin the window before enabling the monitor stream. Check the same
    // bounds after each frame so a move cannot expose the old background.
    bool confirmWindow(const QRect &window);
    void sampleMonitor(const QImage &image, const QRect &source);
    static bool showsPaste(const QString &visible, const QString &pasted);
    QList<QByteArray> take();

private:
    QRect m_window;
    QImage m_previous;
    QList<QByteArray> m_images;
};

} // namespace speecher
