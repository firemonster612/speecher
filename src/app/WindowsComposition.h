#pragma once

#include "app/PlatformComposition.h"

#include <memory>

namespace speecher {

class WindowsComposition final : public PlatformComposition {
public:
    QString outputSummary() const override;
    QString ipcListenName() const override;
    QStringList ipcConnectCandidates() const override;
    QString detachedExecutablePath() const override;

    QList<AudioInputDeviceInfo> availableAudioInputDevices() const override;
    AudioInput *createAudioInput(SettingsStore *settings, QObject *parent) const override;
    AudioInput *createRecordingAudioInput(SettingsStore *settings, QObject *parent) const override;
    bool recordsSystemAudio() const override;
    AudioInput *createSystemAudioInput(QObject *parent) const override;
    MicrophoneAccess microphoneAccess() const override;
    void openMicrophoneSettings() const override;
    MediaController *createMediaController(QObject *parent) const override;
    MicrophoneUsers *createMicrophoneUsers(QObject *parent) const override;
    Notifier *createNotifier(QObject *parent) const override;
    TargetProvider *createTargetProvider(QObject *parent) const override;
    ScreenshotContextProvider *createScreenshotContextProvider(QObject *parent) const override;
    TextDeliveryAdapter *createTextDelivery(TargetProvider *targetProvider, QObject *parent) const override;
    PopupPositioner *createPopupPositioner(QObject *parent) const override;
    WindowBackdrop *createWindowBackdrop(QObject *parent) const override;
    GlobalShortcutBinder *createGlobalShortcutBinder(GlobalShortcutRole role,
                                                     SettingsStore *settings,
                                                     QObject *parent) const override;
    SessionKeyGrab *createSessionKeyGrab(QObject *parent) const override;
    bool escapeCancelsDictation() const override { return true; }

    AccessibilityState accessibilityState() const override;
    bool requestAccessibility(QString *error = nullptr) const override;
    bool enableAccessibilityPermanently(QString *error = nullptr) const override;
    bool canLaunchAtLogin() const override { return true; }
    bool setLaunchAtLogin(bool enabled, QString *error = nullptr) const override;
    bool launchAtLoginEnabled() const override;
    std::optional<float> inputVolume() const override;
};

std::shared_ptr<const WindowsComposition> windowsComposition();

} // namespace speecher
