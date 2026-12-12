// Keeps a bounded sequence of distinct post-paste images for one model request.
#pragma once

#include <QImage>

namespace speecher {

class LearningFrames {
public:
    void sample(QImage window);
    void sampleMonitor(const QImage &image, const QRect &source, const QRect &window);
    static bool showsPaste(const QString &visible, const QString &pasted);
    QList<QByteArray> take();

private:
    QImage m_previous;
    QList<QByteArray> m_images;
};

} // namespace speecher
