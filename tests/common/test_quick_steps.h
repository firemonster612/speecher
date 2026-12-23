#pragma once

// Steps through a window's states, each settled and, with captureDir() set,
// saved as a picture for review.

#include "test_quick_windows.h"

#include <QDir>
#include <QElapsedTimer>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QTest>

#include <algorithm>
#include <cmath>
#include <functional>
#include <utility>

namespace speecher::test {

// Whether the Theme that window draws with is dark.
inline bool themeIsDark(QQuickWindow *window)
{
    QObject *theme = qmlEngine(window)->singletonInstance<QObject *>(QStringLiteral("Speecher.Theme"), QStringLiteral("Theme"));
    return theme && theme->property("dark").toBool();
}

// Where UX review screenshots go, or empty for none.
inline QString captureDir()
{
    return qEnvironmentVariable("SPEECHER_UI_CAPTURE_DIR");
}

// Saves window as <theme>-NN-<step>.png in captureDir(), first making it
// tall enough that its page shows whole. With the Settings dialog open, its
// page is the one captured, as the window shows it: the dialog doesn't grow
// past its size, so its page scrolls instead. A step can set the window's
// "captureWidth" property for its own capture, and "captureHeight" for a
// window at least that tall; the next one is 1100 by 820.
inline void capture(QQuickWindow *window, int index, const QString &step)
{
    const QVariant asked = window->property("captureWidth");
    const int width = asked.isValid() ? asked.toInt() : 1100;
    const QVariant askedHeight = window->property("captureHeight");
    const int height = askedHeight.isValid() ? askedHeight.toInt() : 820;
    window->setProperty("captureWidth", QVariant());
    window->setProperty("captureHeight", QVariant());
    // Searched from the last child first, so the dialog's page, over Main's,
    // is found before it.
    QQuickItem *scroll = nullptr;
    QList<QQuickItem *> items{window->contentItem()};
    while (!items.isEmpty() && !scroll) {
        QQuickItem *item = items.takeLast();
        items += item->childItems();
        if (item->objectName() == QLatin1String("pageScroll") && item->isVisible()) {
            scroll = item;
        }
    }
    QVERIFY(scroll);
    bool inDialog = false;
    for (QQuickItem *item = scroll; item; item = item->parentItem()) {
        inDialog = inDialog || item->objectName() == QLatin1String("settingsDialog");
    }
    const auto overflow = [scroll, inDialog] {
        return inDialog ? 0 : scroll->property("contentHeight").toReal() - scroll->height();
    };
    // Waits until the window and the page hold their heights: a window
    // manager can apply a resize late, and a page can grow a little as it
    // lays out at the new height, easing there (Grow).
    const auto settle = [&overflow] {
        letSettle();
        for (int wait = 0; wait < 20; ++wait) {
            const qreal before = overflow();
            QTest::qWait(50);
            if (overflow() == before) {
                return;
            }
        }
    };
    for (int fit = 0; fit < 5 && (fit == 0 || overflow() > 0); ++fit) {
        window->resize(width, inDialog ? height : std::max(height, int(std::ceil(window->height() + overflow()))));
        settle();
    }
    // Under a pixel is the window's whole-pixel height rounding a
    // fractional page height.
    QVERIFY2(overflow() < 1, qPrintable(QStringLiteral("%1 is cut off by %2 px").arg(step).arg(overflow())));
    const QString slug = step.toLower().replace(QRegularExpression(QStringLiteral("[^a-z0-9]+")), QStringLiteral("-"));
    const QString file = QStringLiteral("%1-%2-%3.png").arg(QLatin1String(QTest::currentDataTag())).arg(index, 2, 10, QLatin1Char('0')).arg(slug);
    QVERIFY(QDir().mkpath(captureDir()));
    QVERIFY(window->grabWindow().save(QDir(captureDir()).filePath(file)));
}

// Runs each step and draws it, so a warning a step causes fails the test
// there; the log names the step. A step that fails stops the rest, which may
// rely on what it found. With captureDir() set, lets the window settle and
// saves it after each step; without, settles once at the end, for a warning
// from something still loading.
inline void runSteps(const QList<std::pair<QString, std::function<void()>>> &steps, QQuickWindow *window = nullptr)
{
    const bool capturing = window && !captureDir().isEmpty();
    for (int i = 0; i < steps.size(); ++i) {
        const auto &[name, step] = steps.at(i);
        qInfo().noquote() << "step:" << name;
        step();
        if (QTest::currentTestFailed()) {
            return;
        }
        if (!capturing) {
            drawFrames();
            continue;
        }
        letSettle();
        capture(window, i, name);
        if (QTest::currentTestFailed()) {
            return;
        }
    }
    if (!capturing) {
        letSettle();
    }
}

} // namespace speecher::test
