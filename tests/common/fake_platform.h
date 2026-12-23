#pragma once

#include "test_doubles.h"

#include "app/PlatformComposition.h"
#include "core/ShortcutBinding.h"
#include "platform/GlobalShortcutBinder.h"

#include <functional>
#include <memory>
#include <optional>

namespace speecher::test {

class FakeGlobalShortcutBinder : public GlobalShortcutBinder {
public:
    using GlobalShortcutBinder::GlobalShortcutBinder;

    bool supported() const override { return true; }

    bool usesDesktopShortcutChooser() const override { return desktopChooser; }

    QString unsupportedReason() const override { return {}; }

    void bind() override
    {
        bindCount += 1;
    }

    ShortcutBinding shortcut() const override
    {
        return m_shortcut;
    }

    QString shortcutDisplay() const override
    {
        return assignedKeys.isEmpty() ? GlobalShortcutBinder::shortcutDisplay() : assignedKeys;
    }

    bool setShortcut(const ShortcutBinding &shortcut, QString *error) override
    {
        if (!setShortcutError.isEmpty()) {
            if (error) {
                *error = setShortcutError;
            }
            return false;
        }
        if (shortcut.isEmpty()) {
            if (error) {
                *error = QStringLiteral("fake binder rejects an empty sequence");
            }
            return false;
        }
        // Announced, as every real binder announces a new binding.
        publishShortcut(shortcut);
        return true;
    }

    void registerShortcut() override
    {
        registerCount += 1;
    }

    bool removeRegistration(QString *) override
    {
        publishShortcut({});
        return true;
    }

    void setArmed(bool value) override { armed = value; }

    void suspend() override { suspendCount += 1; }

    QString resume() override
    {
        resumeCount += 1;
        return resumeError;
    }

    void publishShortcut(const ShortcutBinding &shortcut)
    {
        m_shortcut = shortcut;
        emit bindingChanged();
    }

    // The keys a desktop that picks them itself (the portal) says it
    // assigned; shortcut() stays whatever stand-in the binder keeps.
    void publishAssignedKeys(const QString &keys)
    {
        assignedKeys = keys;
        emit bindingChanged();
    }

    void publishRegistrationResult(bool bound, const QString &detail)
    {
        emit registrationFinished(bound, detail);
    }

    int bindCount = 0;
    bool armed = false;
    int registerCount = 0;
    int suspendCount = 0;
    int resumeCount = 0;
    bool desktopChooser = false;
    QString setShortcutError;
    QString resumeError;
    QString assignedKeys;

private:
    ShortcutBinding m_shortcut;
};

// Answers for itself everything the seam added, and delegates the ports it does
// not care about to the composition the platform already provides.
class FakePlatformComposition final : public PlatformComposition {
public:
    explicit FakePlatformComposition(std::shared_ptr<const PlatformComposition> delegate)
        : m_delegate(std::move(delegate))
    {
    }

    QString outputSummary() const override
    {
        return QStringLiteral("Fake: nothing is delivered");
    }

    QString ipcListenName() const override
    {
        return ipcName.isEmpty() ? m_delegate->ipcListenName() : ipcName;
    }

    QStringList ipcConnectCandidates() const override
    {
        return ipcName.isEmpty() ? m_delegate->ipcConnectCandidates() : QStringList{ipcName};
    }

    QString detachedExecutablePath() const override
    {
        return m_delegate->detachedExecutablePath();
    }

    QList<AudioInputDeviceInfo> availableAudioInputDevices() const override
    {
        return {{QStringLiteral("fake-device"), QStringLiteral("Fake microphone")}};
    }

    AudioInput *createAudioInput(SettingsStore *settings, QObject *parent) const override
    {
        return audioInputs ? audioInputs(parent) : m_delegate->createAudioInput(settings, parent);
    }

    bool recordsSystemAudio() const override
    {
        return bool(systemAudioInputs);
    }

    AudioInput *createSystemAudioInput(QObject *parent) const override
    {
        return systemAudioInputs ? systemAudioInputs(parent) : nullptr;
    }

    void requestMicrophoneAccess(QObject *, std::function<void(bool)> completed) const override
    {
        microphoneAnswer = std::move(completed);
    }

    MicrophoneUsers *createMicrophoneUsers(QObject *parent) const override
    {
        return microphoneUsers ? microphoneUsers(parent) : nullptr;
    }

    Notifier *createNotifier(QObject *parent) const override { return notifiers ? notifiers(parent) : nullptr; }

    MediaController *createMediaController(QObject *parent) const override
    {
        return m_delegate->createMediaController(parent);
    }

    TargetProvider *createTargetProvider(QObject *parent) const override
    {
        if (fakeTarget) {
            target = new FakeTargetProvider(parent);
            return target;
        }
        return m_delegate->createTargetProvider(parent);
    }

    ScreenshotContextProvider *createScreenshotContextProvider(QObject *parent) const override
    {
        return m_delegate->createScreenshotContextProvider(parent);
    }

    TextDeliveryAdapter *createTextDelivery(TargetProvider *targetProvider, QObject *parent) const override
    {
        return textDeliveries ? textDeliveries(parent) : m_delegate->createTextDelivery(targetProvider, parent);
    }

    PopupPositioner *createPopupPositioner(QObject *parent) const override
    {
        return m_delegate->createPopupPositioner(parent);
    }

    GlobalShortcutBinder *createGlobalShortcutBinder(GlobalShortcutRole role,
                                                     SettingsStore *,
                                                     QObject *parent) const override
    {
        auto *created = new FakeGlobalShortcutBinder(parent);
        (role == GlobalShortcutRole::Cancel       ? cancelBinder
         : role == GlobalShortcutRole::Pause      ? pauseBinder
         : role == GlobalShortcutRole::PasteAgain ? pasteAgainBinder
         : role == GlobalShortcutRole::Recording  ? recordingBinder
         : role == GlobalShortcutRole::Silent     ? silentBinder
                                                  : binder) = created;
        return created;
    }

    AccessibilityState accessibilityState() const override
    {
        return accessibility;
    }

    std::optional<float> inputVolume() const override
    {
        return volume;
    }

    void watchAccessibilityChanges(QObject *, std::function<void()> refresh) const override
    {
        accessibilityRefresh = std::move(refresh);
    }

    bool requestAccessibility(QString *) const override
    {
        return true;
    }

    bool enableAccessibilityPermanently(QString *) const override
    {
        return true;
    }

    bool setLaunchAtLogin(bool, QString *) const override
    {
        ++launchAtLoginRequests;
        return true;
    }

    std::optional<float> volume;
    mutable int launchAtLoginRequests = 0;
    // Set, the app listens here instead of where the running Speecher does.
    QString ipcName;
    // A fake Target, set before the controller is built, for tests that edit
    // a selection.
    bool fakeTarget = false;
    mutable FakeTargetProvider *target = nullptr;

    mutable std::function<void(bool)> microphoneAnswer;
    // Makes the microphones instead of the platform, when set.
    std::function<AudioInput *(QObject *parent)> audioInputs;
    // Makes a Recording's system audio when set; unset, it records the
    // microphone alone.
    std::function<AudioInput *(QObject *parent)> systemAudioInputs;
    // Make what notices calls and asks about them. Set both, or no calls are
    // noticed.
    std::function<MicrophoneUsers *(QObject *parent)> microphoneUsers;
    std::function<Notifier *(QObject *parent)> notifiers;
    // Makes the deliveries instead of the platform, when set.
    std::function<TextDeliveryAdapter *(QObject *parent)> textDeliveries;
    mutable FakeGlobalShortcutBinder *binder = nullptr;
    mutable FakeGlobalShortcutBinder *cancelBinder = nullptr;
    mutable FakeGlobalShortcutBinder *pauseBinder = nullptr;
    mutable FakeGlobalShortcutBinder *pasteAgainBinder = nullptr;
    mutable FakeGlobalShortcutBinder *recordingBinder = nullptr;
    mutable FakeGlobalShortcutBinder *silentBinder = nullptr;
    mutable AccessibilityState accessibility{true, true, false};
    mutable std::function<void()> accessibilityRefresh;

private:
    std::shared_ptr<const PlatformComposition> m_delegate;
};

} // namespace speecher::test
