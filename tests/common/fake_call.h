#pragma once

#include "fake_platform.h"
#include "transcription_fixtures.h"

#include "app/ApplicationController.h"
#include "core/SettingsStore.h"
#include "providers/ProviderRegistry.h"

#include <QPointer>
#include <QTemporaryDir>

#include <memory>

namespace speecher::test {

// A call Speecher can record: fake microphone and call audio, a service that
// writes what endUtterance says, and a tracker the test settles.
struct FakeCall {
    explicit FakeCall(bool keepAudio)
        : platform(std::make_shared<FakePlatformComposition>(platformComposition()))
        , controller(true, withAudio(platform, &audio))
    {
        controller.settings()->edit([&](AppSettings &draft) {
            draft.recording.first = ServiceChoice{QStringLiteral("codex")};
            draft.recording.folder = folder.path();
            draft.recording.keepAudio = keepAudio;
            return true;
        });
        controller.providerRegistry()->registerSpeechProvider(
            {QStringLiteral("codex"), QStringLiteral("Codex")}, [this](QObject *parent) {
                auto *codex = new FakeSpeechTranscriber(parent);
                codex->providerId = QStringLiteral("codex");
                codex->streamsFinals = true;
                codex->onStartAttempt = [codex] { codex->emitConnected(); };
                heard << codex;
                return codex;
            });
        controller.providerRegistry()->registerSpeakerTracker([this](const LocalRunsOn &, SpeakerTracker::Mode, QObject *parent) {
            return tracker = new FakeSpeakerTracker(parent);
        });
    }

    static std::shared_ptr<FakePlatformComposition> withAudio(std::shared_ptr<FakePlatformComposition> platform,
                                                                    QPointer<FakeAudioInput> *audio)
    {
        platform->audioInputs = [](QObject *parent) { return new FakeAudioInput(parent); };
        platform->systemAudioInputs = [audio](QObject *parent) { return *audio = new FakeAudioInput(parent); };
        return platform;
    }

    // Someone on the call says words for a second, then stops.
    void say(const QString &words)
    {
        FakeSpeechTranscriber *them = heard.last();
        them->onEndUtterance = [them, words] { them->emitFinalText(words); };
        for (int chunk = 0; chunk < 30; ++chunk) {
            audio->pushAudio(QByteArray(3200, chunk < 10 ? '\x20' : '\0'));
        }
    }

    QTemporaryDir folder;
    QPointer<FakeAudioInput> audio;
    QPointer<FakeSpeakerTracker> tracker;
    QList<QPointer<FakeSpeechTranscriber>> heard;
    std::shared_ptr<FakePlatformComposition> platform;
    ApplicationController controller;
};

} // namespace speecher::test
