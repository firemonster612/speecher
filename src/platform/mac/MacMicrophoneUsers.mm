#include "platform/mac/MacMicrophoneUsers.h"

#include <QCoreApplication>
#include <QPointer>
#include <QSet>

#include <optional>
#include <utility>
#include <vector>

#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
#import <CoreAudio/CoreAudio.h>
#include <libproc.h>
#include <sys/param.h>

namespace speecher {
namespace {

// A window server client that hangs may hold Speecher up for this long.
constexpr float titleTimeoutSeconds = 0.25f;

constexpr AudioObjectPropertyAddress global(AudioObjectPropertySelector selector)
{
    return {selector, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
}

constexpr AudioObjectPropertyAddress processList = global(kAudioHardwarePropertyProcessObjectList);
// The microphones a process records from. Core Audio tells of a change here,
// but never of one to kAudioProcessPropertyIsRunningInput.
constexpr AudioObjectPropertyAddress microphonesInUse{kAudioProcessPropertyDevices, kAudioObjectPropertyScopeInput,
                                                      kAudioObjectPropertyElementMain};

template<typename T>
std::optional<T> processProperty(AudioObjectID object, AudioObjectPropertySelector selector)
{
    const AudioObjectPropertyAddress address = global(selector);
    T value{};
    UInt32 size = sizeof(value);
    return AudioObjectGetPropertyData(object, &address, 0, nullptr, &size, &value) == noErr ? std::optional(value)
                                                                                           : std::nullopt;
}

std::vector<AudioObjectID> soundProcesses()
{
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &processList, 0, nullptr, &size) != noErr) {
        return {};
    }
    std::vector<AudioObjectID> processes(size / sizeof(AudioObjectID));
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &processList, 0, nullptr, &size, processes.data()) != noErr) {
        return {};
    }
    processes.resize(size / sizeof(AudioObjectID));
    return processes;
}

QString bundleId(AudioObjectID process)
{
    const auto value = processProperty<CFStringRef>(process, kAudioProcessPropertyBundleID);
    if (!value || !*value) {
        return {};
    }
    const QString id = QString::fromCFString(*value);
    CFRelease(*value);
    return id;
}

// The app a sound process belongs to: Chromium and Electron apps record from
// a helper ("com.google.Chrome.helper"), and Safari from WebKit's.
QString appBundleId(const QString &processBundleId)
{
    if (processBundleId == u"com.apple.WebKit.GPU") {
        return QStringLiteral("com.apple.Safari");
    }
    return processBundleId.left(processBundleId.indexOf(QLatin1String(".helper")));
}

} // namespace

struct MacMicrophoneUsers::Listener {
    AudioObjectPropertyListenerBlock block;
    QSet<AudioObjectID> processes;
};

MacMicrophoneUsers::MacMicrophoneUsers(QObject *parent)
    : MicrophoneUsers(parent)
{
}

MacMicrophoneUsers::~MacMicrophoneUsers()
{
    setWatching(false);
}

void MacMicrophoneUsers::setWatching(bool watching)
{
    if (watching == bool(m_listener)) {
        return;
    }
    if (watching) {
        // Core Audio may still have a call queued when the listener is removed.
        const QPointer<MacMicrophoneUsers> self(this);
        m_listener = std::make_unique<Listener>();
        m_listener->block = ^(UInt32, const AudioObjectPropertyAddress *) {
            if (self && self->m_listener) {
                self->followProcesses();
                emit self->changed();
            }
        };
        AudioObjectAddPropertyListenerBlock(kAudioObjectSystemObject, &processList, dispatch_get_main_queue(),
                                            m_listener->block);
        followProcesses();
        return;
    }
    AudioObjectRemovePropertyListenerBlock(kAudioObjectSystemObject, &processList, dispatch_get_main_queue(),
                                           m_listener->block);
    for (const AudioObjectID process : std::as_const(m_listener->processes)) {
        AudioObjectRemovePropertyListenerBlock(process, &microphonesInUse, dispatch_get_main_queue(), m_listener->block);
    }
    m_listener.reset();
}

// Listens to each process for starting and stopping to record. One that quit
// took its listener with it.
void MacMicrophoneUsers::followProcesses()
{
    QSet<AudioObjectID> now;
    for (const AudioObjectID process : soundProcesses()) {
        now.insert(process);
        if (!m_listener->processes.contains(process)) {
            AudioObjectAddPropertyListenerBlock(process, &microphonesInUse, dispatch_get_main_queue(), m_listener->block);
        }
    }
    m_listener->processes = now;
}

QList<MicrophoneUser> MacMicrophoneUsers::users() const
{
    QList<MicrophoneUser> users;
    if (!m_listener) {
        return users;
    }
    for (const AudioObjectID process : soundProcesses()) {
        if (!processProperty<UInt32>(process, kAudioProcessPropertyIsRunningInput).value_or(0)) {
            continue;
        }
        const pid_t processId = processProperty<pid_t>(process, kAudioProcessPropertyPID).value_or(0);
        if (processId == QCoreApplication::applicationPid()) {
            continue;
        }
        // A program that isn't in a bundle has only a name.
        char name[2 * MAXCOMLEN] = {};
        proc_name(processId, name, sizeof(name));
        const QString id = appBundleId(bundleId(process));
        users.append({id.isEmpty() ? QString::fromUtf8(name) : id, QString::fromUtf8(name), processId});
    }
    return users;
}

QStringList MacMicrophoneUsers::windowTitles(const MicrophoneUser &user) const
{
    QStringList titles;
    for (NSRunningApplication *app in [NSRunningApplication runningApplicationsWithBundleIdentifier:user.id.toNSString()]) {
        AXUIElementRef application = AXUIElementCreateApplication(app.processIdentifier);
        AXUIElementSetMessagingTimeout(application, titleTimeoutSeconds);
        CFTypeRef windows = nullptr;
        if (AXUIElementCopyAttributeValue(application, kAXWindowsAttribute, &windows) == kAXErrorSuccess) {
            for (id window in (__bridge_transfer NSArray *)windows) {
                CFTypeRef title = nullptr;
                if (AXUIElementCopyAttributeValue((__bridge AXUIElementRef)window, kAXTitleAttribute, &title)
                    == kAXErrorSuccess) {
                    titles.append(QString::fromNSString((__bridge_transfer NSString *)title));
                }
            }
        }
        CFRelease(application);
    }
    return titles;
}

} // namespace speecher
