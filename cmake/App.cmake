set(SPEECHER_APP_SOURCES
  src/app/AccessibilityMonitor.cpp
  src/app/Accounts.cpp
  src/app/ApplicationController.cpp
  src/app/LocalSetup.cpp
  src/app/NetworkReachability.cpp
  src/app/GlobalShortcuts.cpp
  src/app/HistoryKeeper.cpp
  src/app/SecondPasses.cpp
  src/app/PasteAgain.cpp
  src/app/RefineAgain.cpp
  src/app/FocusedFrames.cpp
  src/app/LearningFrames.cpp
  src/app/ScreenLearning.cpp
  src/app/ProviderAvailability.cpp
  src/app/CliClient.cpp
  src/app/CliCommands.cpp
  src/app/CliNames.cpp
  src/app/CommandLine.cpp
  src/app/CompositionEchoCanceller.cpp
  src/app/CompositionSockets.cpp
  src/app/HeadlessTranscribe.cpp
  src/app/LiveCommand.cpp
  src/app/IpcCommandHandler.cpp
  src/app/IpcMessages.cpp
  src/app/LogFile.cpp
  src/app/MeetingCalls.cpp
  src/app/MeetingCleanup.cpp
  src/app/MeetingVoices.cpp
  src/app/ManifestUpdater.cpp
  src/app/MicrophoneTest.cpp
  src/app/PlatformSelection.cpp
  src/app/PhoneTransfer.cpp
  src/app/ProviderSetup.cpp
  src/app/ProvidersCommand.cpp
  src/app/ShellCompletions.cpp
  src/app/DictationGestures.cpp
  src/app/DictationInputs.cpp
  src/app/ShortcutGesture.cpp
  src/app/SingleInstanceIpc.cpp
  src/app/SpeecherRemoval.cpp
  src/app/VirtualKeyboardSetup.cpp
  src/app/VoiceStore.cpp
  src/app/WhatsNewTracker.cpp
  src/recording/CallDetector.cpp
  src/recording/RecordingAudio.cpp
  src/recording/RecordingPresentation.cpp
  src/recording/RecordingSession.cpp
  src/recording/RecordingStatus.cpp
  src/recording/RecordingStream.cpp
  src/recording/RecordingTranscript.cpp
  src/recording/SecondPass.cpp
  src/recording/SpeechLevel.cpp
  src/recording/StereoFile.cpp
  src/recording/SpeakerAudio.cpp
  src/recording/SpeakerVoices.cpp
  src/recording/VoiceCheckedTracker.cpp
  src/recording/VoicesInFile.cpp
  src/transcribe/FileTranscriptionSession.cpp
  src/transcribe/Subtitles.cpp
  src/transcribe/TranscribePresentation.cpp
  src/transcribe/TranscribeQueue.cpp
)

set(SPEECHER_APP_HEADERS
  src/app/ShortcutSuspendingDelivery.h
  src/app/UpdateController.h
)

set(SPEECHER_APP_LINUX_SOURCES
  src/app/LinuxComposition.cpp
)

set(SPEECHER_APP_WIN_SOURCES
  src/app/WindowsComposition.cpp
  src/app/WindowsInstallerUpdater.cpp
)

set(SPEECHER_APP_MAC_SOURCES
  src/app/MacComposition.mm
  src/app/MacSparkleUpdater.mm
)

set(SPEECHER_APP_MAC_HEADERS
  src/app/MacSparkleUpdater.h
)

# The phone transfer's QR code and cipher (docs/adr/0008-phone-transfer-over-the-lan.md).
# Both are single files; Qt has neither.
FetchContent_Declare(qrcodegen
  URL https://github.com/nayuki/QR-Code-generator/archive/refs/tags/v1.8.0.tar.gz
  URL_HASH SHA256=2ec0a4d33d6f521c942eeaf473d42d5fe139abcfa57d2beffe10c5cf7d34ae60
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
  SOURCE_SUBDIR speecher-adds-this-itself
)
FetchContent_Declare(monocypher
  URL https://github.com/LoupVaillant/Monocypher/archive/refs/tags/4.0.3.tar.gz
  URL_HASH SHA256=a7cbae546fbdc489bca632c3747e1ceb8ca3d4bd39e2706a0916f28ccd280e50
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
  SOURCE_SUBDIR speecher-adds-this-itself
)
FetchContent_MakeAvailable(qrcodegen monocypher)
add_library(speecher_qrcodegen STATIC "${qrcodegen_SOURCE_DIR}/cpp/qrcodegen.cpp")
target_include_directories(speecher_qrcodegen SYSTEM PUBLIC "${qrcodegen_SOURCE_DIR}/cpp")
# Ed25519 (SHA-512) lives in the optional file; the update manifest's
# signature is one.
add_library(speecher_monocypher STATIC
  "${monocypher_SOURCE_DIR}/src/monocypher.c"
  "${monocypher_SOURCE_DIR}/src/optional/monocypher-ed25519.c")
target_include_directories(speecher_monocypher SYSTEM PUBLIC
  "${monocypher_SOURCE_DIR}/src" "${monocypher_SOURCE_DIR}/src/optional")

# The application: sessions, permissions and single-instance IPC, with no user
# interface of its own; see docs/adr/0009-one-quick-ui-inside-the-daemon.md.
add_library(speecher_app STATIC
  ${SPEECHER_APP_SOURCES}
  ${SPEECHER_APP_HEADERS}
)
target_include_directories(speecher_app PUBLIC src)
target_compile_definitions(speecher_app PUBLIC
  SPEECHER_VERSION="${SPEECHER_VERSION}"
  SPEECHER_BUILD_NUMBER=${SPEECHER_BUILD_NUMBER}
)
target_link_libraries(speecher_app PUBLIC
  speecher_domain speecher_workflow speecher_providers speecher_platform Qt6::Network
)
target_link_libraries(speecher_app PRIVATE speecher_qrcodegen speecher_monocypher)
set_property(SOURCE src/app/ManifestUpdater.cpp APPEND PROPERTY COMPILE_DEFINITIONS
  SPEECHER_UPDATE_PUBLIC_KEY="${SPEECHER_SPARKLE_ED_PUBLIC_KEY}")
if(UNIX)
  target_sources(speecher_app PRIVATE
    src/app/AppImageUpdater.cpp
    src/app/AppImageUpdater.h
  )
endif()
if(UNIX AND NOT APPLE)
  target_sources(speecher_app PRIVATE
    ${SPEECHER_APP_LINUX_SOURCES}
  )
endif()
if(APPLE)
  target_sources(speecher_app PRIVATE
    ${SPEECHER_APP_MAC_SOURCES}
    ${SPEECHER_APP_MAC_HEADERS}
  )
  set_source_files_properties(src/app/MacSparkleUpdater.mm PROPERTIES
    COMPILE_OPTIONS -fobjc-arc
  )
  target_link_libraries(speecher_app PRIVATE
    Sparkle::Sparkle
    "-framework AVFoundation"
    "-framework CoreAudio"
    "-framework Security"
    "-framework ServiceManagement"
  )
endif()
if(WIN32)
  target_sources(speecher_app PRIVATE
    ${SPEECHER_APP_WIN_SOURCES}
  )
endif()
