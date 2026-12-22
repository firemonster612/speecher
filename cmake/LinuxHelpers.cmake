if(UNIX AND NOT APPLE)
  add_executable(speecher-ydotool-setup
    src/setup/YdotoolSetupHelper.cpp
  )
  # The privileged key-watch helpers: the pkexec'd installer and the daemon.
  # Plain C++, no Qt; the daemon needs libsystemd for its activated socket.
  add_executable(speecher-keywatchd
    src/setup/KeywatchDaemon.cpp
  )
  target_include_directories(speecher-keywatchd PRIVATE src/setup)
  # The installer looks for the daemon's SELinux module beside itself, so a
  # build-tree helper needs it there too.
  configure_file(src/setup/speecher_keywatchd.cil speecher_keywatchd.cil COPYONLY)
  set(SPEECHER_KEYWATCH_DIGESTS_HEADER
    "${CMAKE_CURRENT_BINARY_DIR}/generated/KeywatchPayloadDigests.h")
  add_custom_command(
    OUTPUT "${SPEECHER_KEYWATCH_DIGESTS_HEADER}"
    COMMAND "${CMAKE_COMMAND}"
      "-DDAEMON=$<TARGET_FILE:speecher-keywatchd>"
      "-DPOLICY=${CMAKE_CURRENT_BINARY_DIR}/speecher_keywatchd.cil"
      "-DOUTPUT=${SPEECHER_KEYWATCH_DIGESTS_HEADER}"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/GenerateKeywatchDigests.cmake"
    DEPENDS speecher-keywatchd src/setup/speecher_keywatchd.cil
      cmake/GenerateKeywatchDigests.cmake
    VERBATIM
  )
  add_executable(speecher-keywatch-setup
    src/setup/KeywatchSetupHelper.cpp
    "${SPEECHER_KEYWATCH_DIGESTS_HEADER}"
  )
  target_include_directories(speecher-keywatch-setup PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}/generated")
  pkg_check_modules(SYSTEMD REQUIRED IMPORTED_TARGET libsystemd)
  target_link_libraries(speecher-keywatchd PRIVATE PkgConfig::SYSTEMD)
  # AppImage assembly applies this RUNPATH to libexec files. Link the daemon
  # with it now so that packaging cannot change the payload after its digest
  # has been compiled into the installer.
  set_target_properties(speecher-keywatchd PROPERTIES
    BUILD_WITH_INSTALL_RPATH TRUE
    INSTALL_RPATH "$ORIGIN/../../lib"
  )
  set_target_properties(
    speecher-ydotool-setup speecher-keywatch-setup speecher-keywatchd
    PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
  )
endif()

set(SPEECHER_EXT_DATA_CONTROL_XML
  "${WAYLAND_PROTOCOLS_DATA_DIR}/staging/ext-data-control/ext-data-control-v1.xml"
)
if(SPEECHER_RELEASE_BUILD AND (NOT WAYLAND_SCANNER_EXECUTABLE
   OR NOT EXISTS "${SPEECHER_EXT_DATA_CONTROL_XML}"))
  message(FATAL_ERROR
    "SPEECHER_RELEASE_BUILD requires wayland-scanner and ext-data-control-v1.xml.")
endif()
if(UNIX AND NOT APPLE AND WAYLAND_CLIENT_FOUND AND WAYLAND_SCANNER_EXECUTABLE
   AND EXISTS "${SPEECHER_EXT_DATA_CONTROL_XML}")
  set(SPEECHER_EXT_DATA_CONTROL_HEADER
    "${CMAKE_CURRENT_BINARY_DIR}/ext-data-control-v1-client-protocol.h"
  )
  set(SPEECHER_EXT_DATA_CONTROL_CODE
    "${CMAKE_CURRENT_BINARY_DIR}/ext-data-control-v1-protocol.c"
  )
  add_custom_command(
    OUTPUT "${SPEECHER_EXT_DATA_CONTROL_HEADER}" "${SPEECHER_EXT_DATA_CONTROL_CODE}"
    COMMAND "${WAYLAND_SCANNER_EXECUTABLE}" client-header
      "${SPEECHER_EXT_DATA_CONTROL_XML}" "${SPEECHER_EXT_DATA_CONTROL_HEADER}"
    COMMAND "${WAYLAND_SCANNER_EXECUTABLE}" private-code
      "${SPEECHER_EXT_DATA_CONTROL_XML}" "${SPEECHER_EXT_DATA_CONTROL_CODE}"
    DEPENDS "${SPEECHER_EXT_DATA_CONTROL_XML}"
    VERBATIM
  )
  qt_add_executable(speecher-wayland-clipboard
    src/helpers/WaylandClipboardHelper.cpp
    "${SPEECHER_EXT_DATA_CONTROL_CODE}"
    "${SPEECHER_EXT_DATA_CONTROL_HEADER}"
  )
  target_include_directories(speecher-wayland-clipboard PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}"
  )
  target_link_libraries(speecher-wayland-clipboard PRIVATE
    Qt6::Core PkgConfig::WAYLAND_CLIENT
  )
endif()
