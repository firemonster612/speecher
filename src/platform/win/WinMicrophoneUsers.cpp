#include "platform/win/WinMicrophoneUsers.h"

#include <windows.h>

#include <audiopolicy.h>
#include <mmdeviceapi.h>
#include <tlhelp32.h>
#include <wrl/client.h>

#include <iterator>
#include <utility>

namespace speecher {
namespace {

using Microsoft::WRL::ComPtr;

constexpr int lookMs = 2000;

// Its program's path, or empty for one Windows doesn't let Speecher ask about.
QString programPath(DWORD processId)
{
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
    if (!process) {
        return {};
    }
    wchar_t path[32768];
    DWORD length = DWORD(std::size(path));
    const bool ok = QueryFullProcessImageNameW(process, 0, path, &length);
    CloseHandle(process);
    return ok ? QString::fromWCharArray(path, int(length)) : QString();
}

// The processes with an active session on device.
QList<DWORD> activeProcesses(IMMDevice *device)
{
    QList<DWORD> processes;
    ComPtr<IAudioSessionManager2> manager;
    ComPtr<IAudioSessionEnumerator> sessions;
    int count = 0;
    if (FAILED(device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_INPROC_SERVER, nullptr,
                                reinterpret_cast<void **>(manager.GetAddressOf())))
        || FAILED(manager->GetSessionEnumerator(&sessions)) || FAILED(sessions->GetCount(&count))) {
        return processes;
    }
    for (int i = 0; i < count; ++i) {
        ComPtr<IAudioSessionControl> session;
        ComPtr<IAudioSessionControl2> details;
        AudioSessionState state = AudioSessionStateInactive;
        DWORD processId = 0;
        if (SUCCEEDED(sessions->GetSession(i, &session)) && SUCCEEDED(session->GetState(&state))
            && state == AudioSessionStateActive && SUCCEEDED(session.As(&details))
            && SUCCEEDED(details->GetProcessId(&processId))) {
            processes.append(processId);
        }
    }
    return processes;
}

struct WindowSearch {
    QList<DWORD> processIds;
    QStringList titles;
};

BOOL CALLBACK collectTitle(HWND window, LPARAM parameter)
{
    auto *search = reinterpret_cast<WindowSearch *>(parameter);
    DWORD processId = 0;
    GetWindowThreadProcessId(window, &processId);
    if (IsWindowVisible(window) && search->processIds.contains(processId)) {
        // Another program's title comes from Windows, so one that hangs
        // doesn't hold this up.
        wchar_t title[512];
        if (const int length = GetWindowTextW(window, title, int(std::size(title)))) {
            search->titles.append(QString::fromWCharArray(title, length));
        }
    }
    return TRUE;
}

} // namespace

WinMicrophoneUsers::WinMicrophoneUsers(QObject *parent)
    : MicrophoneUsers(parent)
{
    m_look.setInterval(lookMs);
    connect(&m_look, &QTimer::timeout, this, &WinMicrophoneUsers::look);
}

void WinMicrophoneUsers::setWatching(bool watching)
{
    if (watching == m_look.isActive()) {
        return;
    }
    if (watching) {
        m_look.start();
        look();
        return;
    }
    m_look.stop();
    if (!std::exchange(m_users, {}).isEmpty()) {
        emit changed();
    }
}

void WinMicrophoneUsers::look()
{
    QList<MicrophoneUser> users;
    ComPtr<IMMDeviceEnumerator> enumerator;
    ComPtr<IMMDeviceCollection> microphones;
    UINT count = 0;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
                                   IID_PPV_ARGS(&enumerator)))
        && SUCCEEDED(enumerator->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &microphones))) {
        microphones->GetCount(&count);
    }
    for (UINT i = 0; i < count; ++i) {
        ComPtr<IMMDevice> microphone;
        if (FAILED(microphones->Item(i, &microphone))) {
            continue;
        }
        for (const DWORD processId : activeProcesses(microphone.Get())) {
            const QString path = processId == GetCurrentProcessId() ? QString() : programPath(processId);
            if (!path.isEmpty()) {
                users.append({.id = path.sliced(path.lastIndexOf(QLatin1Char('\\')) + 1), .processId = processId});
            }
        }
    }
    if (users != m_users) {
        m_users = users;
        emit changed();
    }
}

// Of every process of the program: a browser records from one without windows.
QStringList WinMicrophoneUsers::windowTitles(const MicrophoneUser &user) const
{
    const QString path = programPath(DWORD(user.processId));
    if (path.isEmpty()) {
        return {};
    }
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        return {};
    }
    WindowSearch search;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry)) {
        if (user.id.compare(QString::fromWCharArray(entry.szExeFile), Qt::CaseInsensitive) == 0
            && programPath(entry.th32ProcessID) == path) {
            search.processIds.append(entry.th32ProcessID);
        }
    }
    CloseHandle(snapshot);
    EnumWindows(collectTitle, reinterpret_cast<LPARAM>(&search));
    return search.titles;
}

} // namespace speecher
