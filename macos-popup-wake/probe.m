// Test-only probe, injected with DYLD_INSERT_LIBRARIES. Every 500 ms it logs
// each window's AppKit state to $PROBE_LOG when that state changes, plus the
// screens and system sleep/wake/screen notifications.
#import <AppKit/AppKit.h>

static NSString *gLast = nil;
static FILE *gOut = NULL;

static void logLine(NSString *line)
{
    if (!gOut) return;
    NSString *ts = [NSDateFormatter localizedStringFromDate:[NSDate date]
                                                  dateStyle:NSDateFormatterNoStyle
                                                  timeStyle:NSDateFormatterMediumStyle];
    fprintf(gOut, "%s %s\n", ts.UTF8String, line.UTF8String);
    fflush(gOut);
}

static NSString *describeScreens(void)
{
    NSMutableString *s = [NSMutableString string];
    for (NSScreen *screen in NSScreen.screens) {
        NSNumber *num = screen.deviceDescription[@"NSScreenNumber"];
        [s appendFormat:@"[id=%@ %@ vis=%@] ", num, NSStringFromRect(screen.frame),
                        NSStringFromRect(screen.visibleFrame)];
    }
    return s;
}

static NSString *describeWindows(void)
{
    NSMutableString *s = [NSMutableString string];
    for (NSWindow *w in NSApp.windows) {
        NSNumber *num = w.screen.deviceDescription[@"NSScreenNumber"];
        [s appendFormat:@"\n  %@ %p num=%ld panel=%d vis=%d level=%ld hidesOnDeact=%d nonact=%d "
                        "behav=0x%lx alpha=%.2f occl=%d frame=%@ screen=%@ onActiveSpace=%d "
                        "contentView=%@ hidden=%d layer=%@",
                        NSStringFromClass(w.class), w, (long)w.windowNumber,
                        [w isKindOfClass:NSPanel.class], w.isVisible, (long)w.level,
                        w.hidesOnDeactivate,
                        (int)((w.styleMask & NSWindowStyleMaskNonactivatingPanel) != 0),
                        (unsigned long)w.collectionBehavior, w.alphaValue,
                        (int)((w.occlusionState & NSWindowOcclusionStateVisible) != 0),
                        NSStringFromRect(w.frame), num, w.isOnActiveSpace,
                        NSStringFromClass(w.contentView.class), w.contentView.hidden,
                        NSStringFromClass(w.contentView.layer.class)];
    }
    return s;
}

static void tick(void)
{
    NSString *state = [NSString stringWithFormat:@"active=%d screens=%@%@", NSApp.isActive,
                                                 describeScreens(), describeWindows()];
    if (![state isEqualToString:gLast]) {
        logLine(state);
        gLast = [state copy];
    }
}

__attribute__((constructor)) static void probeInit(void)
{
    const char *path = getenv("PROBE_LOG");
    // The CLI calls inherit the same environment; probe only the daemon.
    if (!path || ![NSProcessInfo.processInfo.arguments containsObject:@"--daemon"]) return;
    gOut = fopen(path, "a");
    dispatch_async(dispatch_get_main_queue(), ^{
        logLine(@"probe loaded");
        NSNotificationCenter *ws = NSWorkspace.sharedWorkspace.notificationCenter;
        for (NSString *name in @[ NSWorkspaceWillSleepNotification, NSWorkspaceDidWakeNotification,
                                  NSWorkspaceScreensDidSleepNotification,
                                  NSWorkspaceScreensDidWakeNotification,
                                  NSWorkspaceSessionDidResignActiveNotification,
                                  NSWorkspaceSessionDidBecomeActiveNotification,
                                  NSWorkspaceActiveSpaceDidChangeNotification ]) {
            [ws addObserverForName:name object:nil queue:NSOperationQueue.mainQueue
                        usingBlock:^(NSNotification *n) { logLine(n.name); tick(); }];
        }
        [NSNotificationCenter.defaultCenter
            addObserverForName:NSApplicationDidChangeScreenParametersNotification object:nil
                         queue:NSOperationQueue.mainQueue
                    usingBlock:^(NSNotification *n) { logLine(n.name); tick(); }];
        [NSTimer scheduledTimerWithTimeInterval:0.5 repeats:YES
                                          block:^(NSTimer *) { tick(); }];
    });
}
