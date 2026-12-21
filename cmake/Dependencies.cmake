# Sql is History, through its SQLite driver plugin, which packaging ships.
find_package(Qt6 6.5 REQUIRED COMPONENTS Core Widgets Network Multimedia Sql)

function(speecher_assert_single_qt_prefix context)
  get_filename_component(qt6_dir_real "${Qt6_DIR}" REALPATH)
  get_filename_component(qt6_core_dir_real "${Qt6Core_DIR}" REALPATH)
  get_filename_component(qt6_cmake_prefix "${qt6_dir_real}" DIRECTORY)
  get_filename_component(qt6_core_cmake_prefix "${qt6_core_dir_real}" DIRECTORY)
  if(NOT qt6_cmake_prefix STREQUAL qt6_core_cmake_prefix)
    message(FATAL_ERROR
      "${context} mixed Qt installations: Qt6_DIR is '${Qt6_DIR}', but "
      "Qt6Core_DIR is '${Qt6Core_DIR}'. Pass -DCMAKE_PREFIX_PATH to a single "
      "Qt installation, or install KF6 and LayerShellQt packages built for "
      "Qt ${Qt6_VERSION_MAJOR}.${Qt6_VERSION_MINOR}.")
  endif()
  if(NOT Qt6Core_VERSION_MAJOR EQUAL Qt6_VERSION_MAJOR OR
     NOT Qt6Core_VERSION_MINOR EQUAL Qt6_VERSION_MINOR)
    message(FATAL_ERROR
      "${context} mixed Qt ${Qt6_VERSION_MAJOR}.${Qt6_VERSION_MINOR} with "
      "QtCore ${Qt6Core_VERSION_MAJOR}.${Qt6Core_VERSION_MINOR}. Pass "
      "-DCMAKE_PREFIX_PATH to a single Qt installation, or install matching "
      "KF6 and LayerShellQt packages.")
  endif()
endfunction()

# Qt 6 runs libraries built for its own or an older minor version, never a
# newer one. A package that imports Qt's private API (EXACT) needs its own
# minor; Debian ties those packages to one qt6-base-private-abi.
function(speecher_assert_package_qt_version package_name target_name)
  cmake_parse_arguments(PARSE_ARGV 2 arg "EXACT" "" "")
  if(arg_UNPARSED_ARGUMENTS)
    message(FATAL_ERROR "Unknown arguments: ${arg_UNPARSED_ARGUMENTS}")
  endif()
  get_target_property(imported_configs "${target_name}" IMPORTED_CONFIGURATIONS)
  foreach(config IN LISTS imported_configs)
    get_target_property(package_library "${target_name}" "IMPORTED_LOCATION_${config}")
    if(EXISTS "${package_library}")
      break()
    endif()
  endforeach()
  if(NOT EXISTS "${package_library}" OR NOT CMAKE_READELF)
    message(FATAL_ERROR
      "Could not inspect ${package_name}'s Qt build version. Pass "
      "-DCMAKE_PREFIX_PATH to a single Qt installation, or install matching "
      "KF6 and LayerShellQt packages.")
  endif()

  execute_process(
    COMMAND "${CMAKE_READELF}" --hex-dump=.qtversion "${package_library}"
    RESULT_VARIABLE readelf_result
    OUTPUT_VARIABLE qt_version_section
    ERROR_QUIET
  )
  # Qt stores QT_VERSION as patch, minor, major bytes in each Qt-linked ELF.
  string(REGEX MATCH
    "00000000[ \t]+00000000[ \t]+([0-9a-fA-F][0-9a-fA-F])([0-9a-fA-F][0-9a-fA-F])([0-9a-fA-F][0-9a-fA-F])[0-9a-fA-F][0-9a-fA-F]"
    qt_version_match "${qt_version_section}")
  if(NOT readelf_result EQUAL 0 OR NOT qt_version_match)
    message(FATAL_ERROR
      "Could not read ${package_name}'s Qt build version from "
      "'${package_library}'. Install a ${package_name} package built for Qt "
      "${Qt6_VERSION_MAJOR}.${Qt6_VERSION_MINOR}.")
  endif()

  set(package_qt_minor_hex "${CMAKE_MATCH_2}")
  set(package_qt_major_hex "${CMAKE_MATCH_3}")
  math(EXPR package_qt_minor "0x${package_qt_minor_hex}")
  math(EXPR package_qt_major "0x${package_qt_major_hex}")
  if(NOT package_qt_major EQUAL Qt6_VERSION_MAJOR
     OR package_qt_minor GREATER Qt6_VERSION_MINOR
     OR (arg_EXACT AND NOT package_qt_minor EQUAL Qt6_VERSION_MINOR))
    message(FATAL_ERROR
      "${package_name} was built for Qt ${package_qt_major}.${package_qt_minor}, "
      "but CMake found Qt ${Qt6_VERSION_MAJOR}.${Qt6_VERSION_MINOR}. Pass "
      "-DCMAKE_PREFIX_PATH to a single Qt installation, or install matching "
      "KF6 and LayerShellQt packages.")
  endif()
endfunction()

speecher_assert_single_qt_prefix("Qt discovery")
# The release profile requires every Linux integration; other builds take
# what this host has.
if(SPEECHER_RELEASE_BUILD)
  set(_pkg_req REQUIRED)
else()
  set(_pkg_req QUIET)
endif()
find_package(PkgConfig ${_pkg_req})
if(PkgConfig_FOUND)
  pkg_check_modules(ATSPI ${_pkg_req} IMPORTED_TARGET atspi-2 gobject-2.0)
  pkg_check_modules(WAYLAND_CLIENT ${_pkg_req} IMPORTED_TARGET wayland-client)
  # The X11 single-key watcher reads raw key events through XInput2. A
  # Wayland-only host without libxi dev files still builds, minus that backend.
  pkg_check_modules(X11 ${_pkg_req} IMPORTED_TARGET x11)
  pkg_check_modules(XI ${_pkg_req} IMPORTED_TARGET xi)
  # The popup's input shape on X11.
  pkg_check_modules(XEXT ${_pkg_req} IMPORTED_TARGET xext)
  # System audio capture reads the default output's monitor source.
  pkg_check_modules(PULSE ${_pkg_req} IMPORTED_TARGET libpulse)
  pkg_check_modules(PIPEWIRE ${_pkg_req} IMPORTED_TARGET libpipewire-0.3)
  # Echo cancellation takes system audio out of a Recording's microphone.
  pkg_check_modules(WEBRTC_APM ${_pkg_req} IMPORTED_TARGET webrtc-audio-processing-1)
  pkg_get_variable(WAYLAND_PROTOCOLS_DATA_DIR wayland-protocols pkgdatadir)
endif()
find_program(WAYLAND_SCANNER_EXECUTABLE wayland-scanner)
# The Linux release profile requires echo cancellation above; the macOS
# release job, which has no profile, asks for it with this.
option(SPEECHER_REQUIRE_WEBRTC_AEC "Fail without webrtc-audio-processing" OFF)
if(SPEECHER_REQUIRE_WEBRTC_AEC AND NOT WEBRTC_APM_FOUND)
  message(FATAL_ERROR
    "SPEECHER_REQUIRE_WEBRTC_AEC needs webrtc-audio-processing-1 through pkg-config. "
    "On macOS, build it with packaging/macos/build-webrtc-audio-processing.sh.")
endif()
if(SPEECHER_RELEASE_BUILD)
  find_package(Qt6 6.5 REQUIRED COMPONENTS WebSockets)
else()
  find_package(Qt6 6.5 QUIET COMPONENTS WebSockets)
endif()
# The Qt Quick UI (cmake/QuickUi.cmake). Its QML needs 6.9, for
# QtQuick.Effects' RectangularShadow, and Shader Tools compiles the popup's
# voice shader for every graphics API.
find_package(Qt6 6.9 REQUIRED COMPONENTS Qml Quick QuickTemplates2 ShaderTools)
if(UNIX AND NOT APPLE)
  find_package(Qt6 6.5 REQUIRED COMPONENTS DBus)
  if(SPEECHER_WITH_KDE)
    set(_kde_req REQUIRED)
  else()
    set(_kde_req QUIET)
  endif()
  find_package(KF6GlobalAccel ${_kde_req})
  if(SPEECHER_WITH_LAYER_SHELL OR SPEECHER_RELEASE_BUILD)
    find_package(LayerShellQt ${_kde_req})
  endif()

  speecher_assert_single_qt_prefix("KDE package discovery")
  if(KF6GlobalAccel_FOUND)
    speecher_assert_package_qt_version("KF6GlobalAccel" "KF6::GlobalAccel" EXACT)
  endif()
  if(LayerShellQt_FOUND)
    speecher_assert_package_qt_version("LayerShellQt" "LayerShellQt::Interface" EXACT)
  endif()
elseif(SPEECHER_WITH_LAYER_SHELL)
  find_package(LayerShellQt QUIET)
endif()
if(SPEECHER_BUILD_TESTS)
  find_package(Qt6 6.5 REQUIRED COMPONENTS Test)
endif()
