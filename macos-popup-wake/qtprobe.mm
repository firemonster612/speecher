// Test-only, injected alongside probe.dylib. Reads one command from
// /tmp/probe-cmd every 500 ms and appends results to $PROBE_LOG:
//   qt        log Qt's screens and each window's screen, exposure and NSScreen
//   remove    remove every QScreen the way QCocoaScreen::remove() does when a
//             display goes offline (QWindowSystemInterface::handleScreenRemoved)
//   params    post NSApplicationDidChangeScreenParametersNotification, which
//             makes Qt run QCocoaScreen::updateScreens() and re-add displays
#import <AppKit/AppKit.h>
#include <QGuiApplication>
#include <QScreen>
#include <QWindow>
#include <QtGui/qpa/qplatformscreen.h>
#include <QtGui/qpa/qwindowsysteminterface.h>

static FILE *gOut = NULL;

static void say(const QString &line)
{
    if (!gOut) return;
    fprintf(gOut, "%s qtprobe %s\n",
            [NSDateFormatter localizedStringFromDate:[NSDate date] dateStyle:NSDateFormatterNoStyle
                                           timeStyle:NSDateFormatterMediumStyle].UTF8String,
            line.toUtf8().constData());
    fflush(gOut);
}

static QString describe(QScreen *s)
{
    if (!s) return QStringLiteral("null");
    auto *cocoa = s->nativeInterface<QNativeInterface::QCocoaScreen>();
    NSScreen *ns = cocoa ? cocoa->nativeScreen() : nil;
    return QStringLiteral("%1 %2 nativeScreen=%3")
        .arg(s->name())
        .arg(QStringLiteral("%1,%2 %3x%4").arg(s->geometry().x()).arg(s->geometry().y())
                 .arg(s->geometry().width()).arg(s->geometry().height()))
        .arg(ns ? QString::number([ns.deviceDescription[@"NSScreenNumber"] unsignedIntValue])
                : QStringLiteral("nil"));
}

static void run(NSString *cmd)
{
    if ([cmd isEqualToString:@"qt"]) {
        for (QScreen *s : QGuiApplication::screens())
            say(QStringLiteral("screen ") + describe(s));
        for (QWindow *w : QGuiApplication::topLevelWindows())
            say(QStringLiteral("window %1 visible=%2 exposed=%3 handle=%4 screen=%5")
                    .arg(QString::fromLatin1(w->metaObject()->className()))
                    .arg(w->isVisible()).arg(w->isExposed()).arg(w->handle() != nullptr)
                    .arg(describe(w->screen())));
    } else if ([cmd isEqualToString:@"remove"]) {
        const auto screens = QGuiApplication::screens();
        for (auto it = screens.rbegin(); it != screens.rend(); ++it) {
            say(QStringLiteral("removing ") + describe(*it));
            QWindowSystemInterface::handleScreenRemoved((*it)->handle());
        }
        say(QStringLiteral("screens left: %1").arg(QGuiApplication::screens().size()));
    } else if ([cmd isEqualToString:@"stale"]) {
        // Leave Qt holding a QCocoaScreen whose display is gone, the state a
        // Mac is in when the temporary display macOS shows during sleep goes
        // offline at wake and Qt's screen list misses it: overwrite the
        // screen's CGDirectDisplayID (m_displayId) with one that is offline.
        QScreen *s = QGuiApplication::primaryScreen();
        auto *cocoa = s->nativeInterface<QNativeInterface::QCocoaScreen>();
        const uint32_t id = [cocoa->nativeScreen().deviceDescription[@"NSScreenNumber"] unsignedIntValue];
        auto *words = reinterpret_cast<uint32_t *>(s->handle());
        int hits = 0;
        for (int i = 0; i < 128; ++i) {
            if (words[i] == id) {
                words[i] = 4; // the ID the Telegram report saw for the sleep display
                ++hits;
            }
        }
        say(QStringLiteral("stale: replaced display id %1 in %2 place(s); now ").arg(id).arg(hits)
            + describe(s));
    } else if ([cmd isEqualToString:@"params"]) {
        say(QStringLiteral("posting NSApplicationDidChangeScreenParametersNotification"));
        [NSNotificationCenter.defaultCenter
            postNotificationName:NSApplicationDidChangeScreenParametersNotification object:NSApp];
        say(QStringLiteral("screens now: %1").arg(QGuiApplication::screens().size()));
    }
}

__attribute__((constructor)) static void qtprobeInit(void)
{
    const char *path = getenv("PROBE_LOG");
    if (!path || ![NSProcessInfo.processInfo.arguments containsObject:@"--daemon"]) return;
    gOut = fopen(path, "a");
    dispatch_async(dispatch_get_main_queue(), ^{
        [NSTimer scheduledTimerWithTimeInterval:0.5 repeats:YES block:^(NSTimer *t) {
            NSString *cmd = [NSString stringWithContentsOfFile:@"/tmp/probe-cmd"
                                                      encoding:NSUTF8StringEncoding error:nil];
            if (!cmd) return;
            [NSFileManager.defaultManager removeItemAtPath:@"/tmp/probe-cmd" error:nil];
            for (NSString *c in [cmd componentsSeparatedByString:@"\n"])
                if (c.length) run(c);
        }];
    });
}
