// Compares successive frames locally and encodes only visible changes.
#include "app/LearningFrames.h"

#include <QBuffer>
#include <QRegularExpression>
#include <QTransform>

#include <cstring>
#include <utility>

namespace speecher {
namespace {

bool changed(const QImage &before, const QImage &after)
{
    if (before.size() != after.size()) return true;
    int count = 0;
    int left = after.width();
    int right = 0;
    for (int y = 0; y < after.height(); ++y) {
        const uchar *a = before.constScanLine(y);
        const uchar *b = after.constScanLine(y);
        if (!std::memcmp(a, b, after.width())) continue;
        for (int x = 0; x < after.width(); ++x) {
            if (qAbs(a[x] - b[x]) < 32) continue;
            left = qMin(left, x);
            right = qMax(right, x);
            if (++count >= 18 && right - left >= 3) return true;
        }
    }
    return false;
}

} // namespace

bool LearningFrames::showsPaste(const QString &visible, const QString &pasted)
{
    const auto words = [](const QString &text) {
        static const QRegularExpression separators(QStringLiteral("[^\\p{L}\\p{M}\\p{N}]+"));
        return text.normalized(QString::NormalizationForm_KC).toCaseFolded()
            .replace(separators, QStringLiteral(" ")).trimmed();
    };
    const QString passage = words(pasted);
    if (passage.isEmpty()) return false;
    const QString page = u' ' + words(visible) + u' ';
    if (page.contains(u' ' + passage + u' ')) return true;

    // A long paste can scroll its beginning out of view. Require a whole
    // run of words near the caret even if OCR missed a word elsewhere.
    constexpr int minRun = 32;
    if (passage.size() < minRun) return false;
    const QStringList tokens = passage.split(u' ');
    for (qsizetype end = tokens.size(); end > 0; --end) {
        QString run = tokens.at(end - 1);
        for (qsizetype i = end - 1; i > 0 && run.size() < minRun; --i) {
            run.prepend(tokens.at(i - 1) + u' ');
        }
        if (run.size() < minRun) break;
        if (page.contains(u' ' + run + u' ')) return true;
    }
    return false;
}

bool LearningFrames::confirmWindow(const QRect &window)
{
    if (!window.isValid()) return false;
    if (m_window.isNull()) m_window = window;
    return window == m_window;
}

void LearningFrames::sampleMonitor(const QImage &image, const QRect &source)
{
    if (image.isNull() || !source.isValid() || !m_window.isValid()) return;
    const QRect visible = source.intersected(m_window).translated(-source.topLeft());
    if (visible.isEmpty()) return;
    const auto scale = QTransform::fromScale(double(image.width()) / source.width(),
                                             double(image.height()) / source.height());
    const QRect crop = scale.mapRect(visible);
    // QImage::copy with a null rectangle copies the entire monitor.
    if (!crop.isEmpty()) sample(image.copy(crop));
}

void LearningFrames::sample(QImage image)
{
    if (image.isNull()) return;
    constexpr int maxEdge = 1920;
    if (qMax(image.width(), image.height()) > maxEdge) {
        image = image.scaled(maxEdge, maxEdge, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    const QImage gray = image.convertToFormat(QImage::Format_Grayscale8);
    if (!changed(m_previous, gray)) return;

    QBuffer jpeg;
    if (!jpeg.open(QIODevice::WriteOnly) || !image.save(&jpeg, "JPEG", 88)) return;
    m_previous = gray;
    constexpr int frameLimit = 8;
    if (m_images.size() == frameLimit) m_images.removeAt(1);
    m_images.append(jpeg.data());
}

QList<QByteArray> LearningFrames::take()
{
    m_window = {};
    m_previous = {};
    auto images = std::exchange(m_images, {});
    if (images.size() < 2) return {};
    return images;
}

} // namespace speecher
