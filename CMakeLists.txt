cmake_minimum_required(VERSION 3.24)

# The release job sets its own, MACOS_DEPLOYMENT_TARGET in
# .github/workflows/release.yml, for both Speecher and webrtc-audio-processing;
# keep the two in step.
if(CMAKE_HOST_APPLE AND NOT DEFINED CMAKE_OSX_DEPLOYMENT_TARGET)
  set(CMAKE_OSX_DEPLOYMENT_TARGET "15.0" CACHE STRING
    "Minimum macOS version supported by Speecher")
endif()

project(speecher VERSION 0.1.1 LANGUAGES C CXX)

include(cmake/GitVersion.cmake)
include(FetchContent)
include(cmake/Sparkle.cmake)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)
if(NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

option(SPEECHER_WITH_LAYER_SHELL "Use layer-shell-qt when available" ON)
option(SPEECHER_WITH_QKEYCHAIN "Use QKeychain when available" ON)
option(SPEECHER_BUILD_TESTS "Build tests" ON)
# End-to-end hooks (stub providers, mic-gate skip) exist only for CI/E2E
# builds; distributed builds must not carry env-activated fake providers.
option(SPEECHER_E2E_HOOKS "Compile end-to-end test hooks" OFF)
option(SPEECHER_RELEASE_BUILD "Require every Linux release integration" OFF)
set(SPEECHER_WITH_KDE_DEFAULT OFF)
if(UNIX AND NOT APPLE)
  set(SPEECHER_WITH_KDE_DEFAULT ON)
endif()
option(SPEECHER_WITH_KDE "Require KDE integration on Linux"
  ${SPEECHER_WITH_KDE_DEFAULT})
if(SPEECHER_RELEASE_BUILD AND (NOT UNIX OR APPLE))
  message(FATAL_ERROR "SPEECHER_RELEASE_BUILD is the Linux AppImage release profile.")
endif()
if(SPEECHER_RELEASE_BUILD AND (NOT SPEECHER_WITH_KDE OR NOT SPEECHER_WITH_QKEYCHAIN))
  message(FATAL_ERROR
    "SPEECHER_RELEASE_BUILD requires SPEECHER_WITH_KDE=ON and SPEECHER_WITH_QKEYCHAIN=ON.")
endif()

# Warnings for Speecher's own code. First-party targets link this privately
# (see the end of this file); fetched third-party code never does.
option(SPEECHER_STRICT_WARNINGS "Treat warnings in Speecher's own code as errors" ON)
if(MSVC)
  # Match GCC/Clang's -Wall -Wextra set: MSVC /W4 enables declaration-shadowing
  # warnings (C4456-C4459) that -Wall -Wextra does not, and Qt 6.10's
  # qmetatype.h/qvariant.h templates emit C4702 (unreachable code) under /O2.
  set(_speecher_warnings /W4 /wd4456 /wd4457 /wd4458 /wd4459 /wd4702)
  set(_speecher_werror /WX)
else()
  set(_speecher_warnings -Wall -Wextra)
  set(_speecher_werror -Werror)
endif()
if(SPEECHER_STRICT_WARNINGS)
  list(APPEND _speecher_warnings ${_speecher_werror})
  if(APPLE)
    # The macOS keychain backend calls Apple's deprecated SecKeychain* API.
    list(APPEND _speecher_warnings -Wno-error=deprecated-declarations)
  endif()
endif()
add_library(speecher_warnings INTERFACE)
target_compile_options(speecher_warnings INTERFACE
  "$<$<COMPILE_LANGUAGE:C,CXX,OBJC,OBJCXX>:${_speecher_warnings}>")

include(cmake/Dependencies.cmake)

# The libraries, lowest layer first, then the optional parts each one takes.
include(cmake/Domain.cmake)
include(cmake/Workflow.cmake)
include(cmake/Providers.cmake)
include(cmake/QuickCleanup.cmake)
include(cmake/LocalSpeech.cmake)
include(cmake/Platform.cmake)
include(cmake/App.cmake)
include(cmake/Program.cmake)
include(cmake/LinuxHelpers.cmake)
include(cmake/GptLive.cmake)
include(cmake/LayerShell.cmake)
include(cmake/Keychain.cmake)

message(STATUS "Speecher feature summary:")
message(STATUS "  release profile: ${SPEECHER_RELEASE_BUILD}")
message(STATUS "  Quick cleanup: ${SPEECHER_WITH_QUICK_CLEANUP}")
message(STATUS "  KDE GlobalAccel: ${KF6GlobalAccel_FOUND}")
message(STATUS "  LayerShellQt: ${LayerShellQt_FOUND}")
message(STATUS "  Qt WebSockets: ${Qt6WebSockets_FOUND}")
message(STATUS "  GPT-Live (speecher live): ${SPEECHER_WITH_GPT_LIVE}")
message(STATUS "  QtKeychain: ${Qt6Keychain_FOUND}")
message(STATUS "  AT-SPI: ${ATSPI_FOUND}")
message(STATUS "  PipeWire (screen learning): ${PIPEWIRE_FOUND}")
message(STATUS "  libpulse (system audio): ${PULSE_FOUND}")
message(STATUS "  webrtc-audio-processing-1 (echo cancellation): ${WEBRTC_APM_FOUND}")
message(STATUS "  Wayland helper: ${WAYLAND_CLIENT_FOUND}/${WAYLAND_SCANNER_EXECUTABLE}")
message(STATUS "  KWin blur: ${SPEECHER_KWIN_BLUR_FOUND}")

include(cmake/Install.cmake)

if(SPEECHER_BUILD_TESTS)
  include(cmake/Tests.cmake)
endif()

# Every target built from Speecher's own sources; see speecher_warnings.
set(_speecher_first_party_targets
    speecher_domain speecher_workflow speecher_providers speecher_platform
    speecher_app speecher_tray speecher speecher-console
    speecher_quick_backend
    speecher-ydotool-setup speecher-keywatchd speecher-keywatch-setup
    speecher-wayland-clipboard
    speecher_tests speecher_astra_plan_tests speecher_atspi_peer_test
    speecher_atspi_fixture speecher_x11_injection_test)
# MSVC's /W4 /WX would also hit these two modules' Qt-generated qmlcache sources.
if(NOT MSVC)
  list(APPEND _speecher_first_party_targets speecher_quick_controls speecher_quick_popup)
endif()
foreach(target IN LISTS _speecher_first_party_targets)
  if(TARGET ${target})
    target_link_libraries(${target} PRIVATE speecher_warnings)
  endif()
endforeach()
