set(SPEECHER_PLATFORM_SOURCES
  src/output/ClipboardDelivery.cpp
  src/output/DeliveryNeeds.cpp
  src/output/QtClipboardDelivery.cpp
  src/output/TextDelivery.cpp
  src/platform/CorrectionDiff.cpp
  src/platform/LearningCapture.cpp
  src/platform/InsertionBaseline.cpp
  src/platform/HotKeyShortcutBinder.cpp
  src/platform/RoutingShortcutBinder.cpp
  src/platform/SessionShortcutBinder.cpp
  src/platform/ScreenshotImage.cpp
  src/platform/SingleKeyShortcutBinder.cpp
  src/platform/audio/AudioPcmConverter.cpp
  src/platform/audio/LoopbackPcm.cpp
  src/platform/audio/LoopbackReopen.cpp
  src/platform/audio/QtAudioInput.cpp
  src/platform/audio/SilenceGate.cpp
  src/platform/audio/WavFileAudioInput.cpp
  src/platform/FallbackPopupPositioner.cpp
  src/platform/PopupInputRegion.cpp
)

set(SPEECHER_PLATFORM_HEADERS
  src/platform/DesktopColors.h
  src/platform/SessionKeyGrab.h
  src/platform/GlobalShortcutBinder.h
  src/platform/MicrophoneUsers.h
  src/platform/Notifier.h
  src/platform/PopupPositioner.h
  src/platform/WindowBackdrop.h
)

set(SPEECHER_PLATFORM_LINUX_SOURCES
  src/output/HelperInstall.cpp
  src/output/ProcessRunner.cpp
  src/output/WaylandClipboardOwner.cpp
  src/output/WaylandClipboardProcess.cpp
  src/output/WlClipboardDelivery.cpp
  src/output/YdotoolDelivery.cpp
  src/output/YdotoolSetup.cpp
  src/platform/AtSpiTargetProvider.cpp
  src/platform/DesktopNotifier.cpp
  src/platform/KGlobalAccelShortcutBinder.cpp
  src/platform/KWinActiveWindow.cpp
  src/platform/LinuxInstalledApps.cpp
  src/platform/LinuxSessionKeyGrab.cpp
  src/platform/KeywatchSetup.cpp
  src/platform/KeywatchShortcutBinder.cpp
  src/platform/ChromiumLaunchers.cpp
  src/platform/LinuxDesktopIntegration.cpp
  src/platform/MediaPauseController.cpp
  src/platform/PlasmaDesktopColors.cpp
  src/platform/PortalRequest.cpp
  src/platform/PortalScreenshotContextProvider.cpp
  src/platform/PortalGlobalShortcutBinder.cpp
  src/platform/KWinBlurBackdrop.cpp
  src/platform/TargetProcess.cpp
  src/platform/WaylandLayerShell.cpp
  src/platform/X11KeyGrabShortcutBinder.cpp
  src/platform/XInput2ShortcutBinder.cpp
  src/platform/atspi/AtSpiAccess.cpp
  src/platform/atspi/AtSpiCorrectionObserver.cpp
  src/platform/atspi/AtSpiFocus.cpp
  src/platform/atspi/AtSpiTargetSnapshot.cpp
)

set(SPEECHER_PLATFORM_LINUX_HEADERS
  src/platform/KeyHold.h
)

set(SPEECHER_PLATFORM_MAC_SOURCES
  src/output/mac/MacPasteDelivery.mm
  src/platform/mac/MacAudioDevice.mm
  src/platform/mac/MacSessionKeyGrab.mm
  src/platform/mac/MacCorrectionObserver.mm
  src/platform/mac/MacGlobalShortcutBinder.mm
  src/platform/mac/MacKeyCode.mm
  src/platform/mac/MacMediaController.cpp
  src/platform/mac/MacClickThrough.mm
  src/platform/mac/MacMediaController.mm
  src/platform/mac/MacMicrophoneUsers.mm
  src/platform/mac/MacNotifier.mm
  src/platform/mac/MacPopupPositioner.mm
  src/platform/mac/MacOpenRequests.mm
  src/platform/mac/MacWindowBackdrop.mm
  src/platform/mac/MacScreenshotContextProvider.mm
  src/platform/mac/MacSingleKeyShortcutBinder.mm
  src/platform/mac/MacSystemAudioInput.mm
  src/platform/mac/MacTargetProvider.mm
  src/platform/mac/MacInstalledApps.mm
)

set(SPEECHER_PLATFORM_MAC_HEADERS
  src/platform/mac/MacGlobalShortcutBinder.h
  src/platform/mac/MacPopupPositioner.h
  src/platform/mac/MacWindowBackdrop.h
  src/platform/mac/MacScreenshotContextProvider.h
  src/platform/mac/MacSingleKeyShortcutBinder.h
  src/platform/mac/MacTargetProvider.h
)

set(SPEECHER_PLATFORM_WIN_SOURCES
  src/output/win/WinPasteDelivery.cpp
  src/platform/win/WinSessionKeyGrab.cpp
  src/platform/win/WinCaptureInput.cpp
  src/platform/win/WinCommunicationsAudioInput.cpp
  src/platform/win/WinCorrectionObserver.cpp
  src/platform/win/WinGlobalShortcutBinder.cpp
  src/platform/win/WinMediaController.cpp
  src/platform/win/WinMicrophoneUsers.cpp
  src/platform/win/WinRawKeyboard.cpp
  src/platform/win/WinScreenshotContextProvider.cpp
  src/platform/win/WinBroadcasts.cpp
  src/platform/win/WinSingleKeyShortcutBinder.cpp
  src/platform/win/WinSystemAudioInput.cpp
  src/platform/win/WinTargetProvider.cpp
  src/platform/win/WinToastNotifier.cpp
  src/platform/win/WinInstalledApps.cpp
  src/platform/win/WinWindowBackdrop.cpp
)

add_library(speecher_platform STATIC
  ${SPEECHER_PLATFORM_SOURCES}
  ${SPEECHER_PLATFORM_HEADERS}
)
target_include_directories(speecher_platform PUBLIC src)
# Gui, not Widgets: the popup port speaks PopupSurface, so the Qt Quick popup
# can be positioned through it.
target_link_libraries(speecher_platform PUBLIC speecher_workflow Qt6::Gui Qt6::Multimedia)
if(UNIX AND NOT APPLE)
  target_sources(speecher_platform PRIVATE
    ${SPEECHER_PLATFORM_LINUX_SOURCES}
    ${SPEECHER_PLATFORM_LINUX_HEADERS}
  )
  # Public: ClipboardDelivery's members and TextDelivery's method order differ
  # with the Wayland and ydotool backends compiled in.
  target_compile_definitions(speecher_platform PUBLIC SPEECHER_WITH_WAYLAND=1)
  # Network: the Wayland key-watch binder talks to the daemon over QLocalSocket.
  # util: forkpty for the pkexec authentication conversation (in libc since
  # glibc 2.34; the stub keeps older links working).
  target_link_libraries(speecher_platform PUBLIC Qt6::DBus Qt6::Network util)
  # X11/Xi/Xext: the XInput2 single-key watcher and the popup's input shape,
  # only where the dev files exist.
  if(X11_FOUND AND XI_FOUND AND XEXT_FOUND)
    target_compile_definitions(speecher_platform PUBLIC SPEECHER_WITH_X11=1)
    target_link_libraries(speecher_platform PUBLIC PkgConfig::X11 PkgConfig::XI PkgConfig::XEXT)
  endif()
  if(PIPEWIRE_FOUND)
    target_sources(speecher_platform PRIVATE
      src/platform/audio/PipeWireAudioMuffler.cpp
      src/platform/audio/PipeWireAudioMuffler.h
    )
    target_compile_definitions(speecher_platform PUBLIC SPEECHER_WITH_PIPEWIRE=1)
    target_link_libraries(speecher_platform PRIVATE PkgConfig::PIPEWIRE)
  endif()
  # libpulse: system audio capture and noticing calls, only where the dev
  # files exist.
  if(PULSE_FOUND)
    target_sources(speecher_platform PRIVATE
      src/platform/audio/PulseMicrophoneUsers.cpp
      src/platform/audio/PulseMicrophoneUsers.h
      src/platform/audio/PulseSystemAudioInput.cpp
      src/platform/audio/PulseSystemAudioInput.h
    )
    target_compile_definitions(speecher_platform PUBLIC SPEECHER_WITH_PULSE=1)
    target_link_libraries(speecher_platform PUBLIC PkgConfig::PULSE)
  endif()
  # The compositor's blur behind the translucent sidebar: the
  # ext_background_effect and older org_kde_kwin_blur protocols, made from the
  # vendored descriptions, on the window's wl_surface, which only Qt's
  # private platform interface hands out.
  if(SPEECHER_RELEASE_BUILD)
    find_package(Qt6 REQUIRED COMPONENTS GuiPrivate)
  else()
    find_package(Qt6 QUIET COMPONENTS GuiPrivate)
  endif()
  if(WAYLAND_CLIENT_FOUND AND WAYLAND_SCANNER_EXECUTABLE AND TARGET Qt6::GuiPrivate)
    foreach(protocol IN ITEMS ext-background-effect-v1 kde-blur)
      set(protocol_xml "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/protocols/${protocol}.xml")
      set(protocol_header "${CMAKE_CURRENT_BINARY_DIR}/${protocol}-client-protocol.h")
      set(protocol_code "${CMAKE_CURRENT_BINARY_DIR}/${protocol}-protocol.c")
      add_custom_command(
        OUTPUT "${protocol_header}" "${protocol_code}"
        COMMAND "${WAYLAND_SCANNER_EXECUTABLE}" client-header "${protocol_xml}" "${protocol_header}"
        COMMAND "${WAYLAND_SCANNER_EXECUTABLE}" private-code "${protocol_xml}" "${protocol_code}"
        DEPENDS "${protocol_xml}"
        VERBATIM
      )
      target_sources(speecher_platform PRIVATE "${protocol_header}" "${protocol_code}")
    endforeach()
    target_include_directories(speecher_platform PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    target_compile_definitions(speecher_platform PRIVATE SPEECHER_WITH_KWIN_BLUR=1)
    target_link_libraries(speecher_platform PRIVATE Qt6::GuiPrivate PkgConfig::WAYLAND_CLIENT)
    set(SPEECHER_KWIN_BLUR_FOUND TRUE)
  elseif(SPEECHER_RELEASE_BUILD)
    message(FATAL_ERROR "SPEECHER_RELEASE_BUILD requires wayland-client and wayland-scanner for the compositor's blur.")
  endif()
endif()
# webrtc-audio-processing 1.x: echo cancellation on Linux and macOS, only
# where the dev files exist.
if(WEBRTC_APM_FOUND AND NOT WIN32)
  target_sources(speecher_platform PRIVATE
    src/platform/audio/WebRtcEchoCanceller.cpp
    src/platform/audio/WebRtcEchoCanceller.h
  )
  target_compile_definitions(speecher_platform PUBLIC SPEECHER_WITH_WEBRTC_AEC=1)
  target_link_libraries(speecher_platform PUBLIC PkgConfig::WEBRTC_APM)
endif()
if(APPLE)
  target_sources(speecher_platform PRIVATE
    ${SPEECHER_PLATFORM_MAC_SOURCES}
    ${SPEECHER_PLATFORM_MAC_HEADERS}
  )
  # Public: TextDelivery's method order and backend set differ with the macOS
  # keyboard-paste backend compiled in.
  target_compile_definitions(speecher_platform PUBLIC SPEECHER_WITH_MAC=1)
  # ARC: these hold Objective-C objects in C++ members and hand out blocks.
  set_source_files_properties(src/platform/mac/MacSystemAudioInput.mm src/platform/mac/MacWindowBackdrop.mm
    src/platform/mac/MacMicrophoneUsers.mm src/platform/mac/MacNotifier.mm PROPERTIES
    COMPILE_OPTIONS -fobjc-arc
  )
  target_link_libraries(speecher_platform PUBLIC
    "-framework AppKit"
    "-framework Carbon"
    "-framework ApplicationServices"
    "-framework CoreAudio"
    "-framework CoreMedia"
    "-framework ScreenCaptureKit"
    "-framework UserNotifications"
  )
endif()
if(WIN32)
  target_sources(speecher_platform PRIVATE
    ${SPEECHER_PLATFORM_WIN_SOURCES}
  )
  target_compile_definitions(speecher_platform PUBLIC SPEECHER_WITH_WIN=1)
  target_compile_definitions(speecher_platform PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
  target_link_libraries(speecher_platform PUBLIC
    uiautomationcore user32 ole32 shell32 gdi32 windowsapp dwmapi
  )
endif()
if(ATSPI_FOUND)
  target_compile_definitions(speecher_platform PUBLIC SPEECHER_WITH_ATSPI=1)
  target_link_libraries(speecher_platform PUBLIC PkgConfig::ATSPI)
endif()
if(KF6GlobalAccel_FOUND)
  target_compile_definitions(speecher_platform PRIVATE SPEECHER_WITH_KGLOBALACCEL=1)
  target_link_libraries(speecher_platform PRIVATE KF6::GlobalAccel)
endif()
