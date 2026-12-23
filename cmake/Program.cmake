qt_add_executable(speecher
  src/app/main.cpp
)

if(APPLE)
  # Darwin permission backends are static opt-in Qt plugins. Without this,
  # QMicrophonePermission and QCameraPermission cannot check or request a grant.
  qt_import_plugins(speecher INCLUDE Qt6::QDarwinMicrophonePermissionPlugin Qt6::QDarwinCameraPermissionPlugin)
endif()

target_include_directories(speecher PRIVATE src)
target_compile_definitions(speecher PRIVATE
  SPEECHER_VERSION="${SPEECHER_VERSION}"
  SPEECHER_BUILD_NUMBER=${SPEECHER_BUILD_NUMBER}
)
target_link_libraries(speecher PRIVATE speecher_app)
# The tray icon (the menu bar item on macOS) is a Qt Widgets QSystemTrayIcon.
# A library of its own so the tests link the same build of it.
add_library(speecher_tray STATIC src/app/TrayIcon.cpp src/app/TrayIcon.h)
target_link_libraries(speecher_tray PUBLIC speecher_app Qt6::Widgets)
# Speecher's own tray icons where the desktop has no icon theme: a template
# image for the menu bar, and one for each taskbar theme.
if(APPLE)
  qt_add_resources(speecher_tray speecher_tray_icons
    PREFIX /speecher/tray
    BASE packaging/macos
    FILES packaging/macos/speecher-menubar.png packaging/macos/speecher-menubar@2x.png
  )
elseif(WIN32)
  qt_add_resources(speecher_tray speecher_tray_icons
    PREFIX /speecher/tray
    BASE packaging/windows
    FILES packaging/windows/tray-dark.ico packaging/windows/tray-light.ico
  )
endif()
target_link_libraries(speecher PRIVATE speecher_tray)
include(cmake/QuickUi.cmake)

if(WIN32)
  target_sources(speecher PRIVATE packaging/windows/speecher.manifest packaging/windows/speecher.rc)
  set_target_properties(speecher PROPERTIES WIN32_EXECUTABLE TRUE)
  # The console launcher for the command line, which cmd and PowerShell wait
  # for. Plain Win32, no Qt. The installer ships it as speecher.com.
  add_executable(speecher-console src/helpers/ConsoleLauncher.cpp)
  target_include_directories(speecher-console PRIVATE src)
  set_target_properties(speecher-console PROPERTIES
    AUTOMOC OFF
    AUTORCC OFF
    AUTOUIC OFF
  )
endif()

# The licenses of the fonts the UI carries in the binary. The Windows
# installer copies the same two files.
set(SPEECHER_QUICK_FONT_LICENSES
  src/frontend/quick/assets/fonts/LICENSE-AtkinsonHyperlegibleNext.txt
  src/frontend/quick/assets/icons/LICENSE-Lucide.txt
)

if(APPLE)
  find_program(SPEECHER_DITTO_EXECUTABLE ditto REQUIRED)
  set(SPEECHER_MACOS_RESOURCES
    packaging/macos/speecher.icns
    ${SPEECHER_QUICK_FONT_LICENSES}
  )
  if(SPEECHER_WITH_LOCAL_SPEECH)
    list(APPEND SPEECHER_MACOS_RESOURCES "${SPEECHER_LOCAL_SPEECH_NOTICES}")
  endif()
  if(SPEECHER_WITH_QUICK_CLEANUP)
    list(APPEND SPEECHER_MACOS_RESOURCES "${SPEECHER_QUICK_CLEANUP_NOTICES}")
  endif()
  # build-webrtc-audio-processing.sh compiles Abseil into the library.
  if(WEBRTC_APM_FOUND)
    list(APPEND SPEECHER_MACOS_RESOURCES
      packaging/webrtc-audio-processing-licenses.txt
      packaging/macos/abseil-cpp-license.txt
    )
  endif()
  target_sources(speecher PRIVATE ${SPEECHER_MACOS_RESOURCES})
  # Qt links its microphone request only when it can read why in this file as
  # it configures, and the Sparkle key's line isn't XML until it is filled in.
  configure_file(packaging/macos/Info.plist.in "${CMAKE_CURRENT_BINARY_DIR}/Info.plist.in" @ONLY)
  set_source_files_properties(${SPEECHER_MACOS_RESOURCES} PROPERTIES
    MACOSX_PACKAGE_LOCATION "Resources"
  )
  set_target_properties(speecher PROPERTIES
    MACOSX_BUNDLE TRUE
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_BINARY_DIR}/Info.plist.in"
    BUILD_WITH_INSTALL_RPATH TRUE
    INSTALL_RPATH "@executable_path/../Frameworks"
  )
  add_custom_command(TARGET speecher POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E make_directory
      "$<TARGET_BUNDLE_CONTENT_DIR:speecher>/Frameworks"
    COMMAND "${SPEECHER_DITTO_EXECUTABLE}"
      "${SPEECHER_SPARKLE_FRAMEWORK}"
      "$<TARGET_BUNDLE_CONTENT_DIR:speecher>/Frameworks/Sparkle.framework"
    COMMENT "Embedding Sparkle.framework"
    VERBATIM
  )
endif()
