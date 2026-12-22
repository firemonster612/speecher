include(GNUInstallDirs)
if(NOT DEFINED SPEECHER_DESKTOP_EXEC)
  set(SPEECHER_DESKTOP_EXEC "${CMAKE_INSTALL_FULL_BINDIR}/speecher")
endif()
set(SPEECHER_YDOTOOL_HELPER_PATH "${CMAKE_INSTALL_FULL_LIBEXECDIR}/speecher/speecher-ydotool-setup")
set(SPEECHER_KEYWATCH_HELPER_PATH "${CMAKE_INSTALL_FULL_LIBEXECDIR}/speecher/speecher-keywatch-setup")
target_compile_definitions(speecher_platform PUBLIC
  SPEECHER_YDOTOOL_HELPER_PATH="${SPEECHER_YDOTOOL_HELPER_PATH}"
  SPEECHER_KEYWATCH_HELPER_PATH="${SPEECHER_KEYWATCH_HELPER_PATH}"
)
if(TARGET speecher-wayland-clipboard)
  set(SPEECHER_WAYLAND_CLIPBOARD_HELPER_PATH
    "${CMAKE_INSTALL_FULL_LIBEXECDIR}/speecher/speecher-wayland-clipboard"
  )
  target_compile_definitions(speecher_platform PUBLIC
    SPEECHER_WAYLAND_CLIPBOARD_HELPER_PATH="${SPEECHER_WAYLAND_CLIPBOARD_HELPER_PATH}"
  )
endif()
configure_file(
  packaging/io.github.firemonster612.speecher.desktop
  "${CMAKE_CURRENT_BINARY_DIR}/io.github.firemonster612.speecher.desktop"
  @ONLY
)
set(SPEECHER_INSTALL_APPLICATIONS_DIR "${CMAKE_INSTALL_DATADIR}/applications")
set(SPEECHER_INSTALL_HICOLOR_DIR "${CMAKE_INSTALL_DATADIR}/icons/hicolor")
configure_file(
  packaging/post-install.cmake.in
  "${CMAKE_CURRENT_BINARY_DIR}/post-install.cmake"
  @ONLY
)
install(TARGETS speecher
  RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
  BUNDLE DESTINATION .
)
option(SPEECHER_BUNDLE_CODEX_APP_SERVER "Bundle the standalone Codex app server" OFF)
if(SPEECHER_BUNDLE_CODEX_APP_SERVER)
  include(cmake/CodexAppServer.cmake)
  speecher_fetch_codex_app_server(SPEECHER_CODEX_APP_SERVER)

  set(codex_program_dir "${CMAKE_INSTALL_BINDIR}")
  if(APPLE)
    set(codex_program_dir "$<TARGET_BUNDLE_DIR_NAME:speecher>/Contents/MacOS")
    set(codex_notice_dir "$<TARGET_BUNDLE_DIR_NAME:speecher>/Contents/Resources")
  elseif(WIN32)
    set(codex_notice_dir "${codex_program_dir}")
  else()
    set(codex_notice_dir "${CMAKE_INSTALL_DATADIR}/doc/speecher")
  endif()
  install(PROGRAMS "${SPEECHER_CODEX_APP_SERVER}"
    DESTINATION "${codex_program_dir}"
    RENAME "codex-app-server${CMAKE_EXECUTABLE_SUFFIX}"
    COMPONENT codex-app-server)
  install(FILES
    packaging/LICENSE-codex-app-server.txt
    packaging/NOTICE-codex-app-server.txt
    DESTINATION "${codex_notice_dir}"
    COMPONENT codex-app-server)
endif()
if(TARGET speecher-ydotool-setup)
  install(TARGETS speecher-ydotool-setup RUNTIME DESTINATION ${CMAKE_INSTALL_LIBEXECDIR}/speecher)
endif()
if(TARGET speecher-keywatch-setup)
  install(TARGETS speecher-keywatch-setup
    RUNTIME DESTINATION ${CMAKE_INSTALL_LIBEXECDIR}/speecher)
  # The installer checks the daemon against the digest of this build's file,
  # so it is installed as built: PROGRAMS, unlike TARGETS, is left alone by
  # cmake --install --strip. Packaging must not strip or patch it either
  # (README, packaging/verify-appimage.sh).
  install(PROGRAMS $<TARGET_FILE:speecher-keywatchd>
    DESTINATION ${CMAKE_INSTALL_LIBEXECDIR}/speecher)
  # The daemon's SELinux module rides beside the installer, which loads it.
  install(FILES src/setup/speecher_keywatchd.cil DESTINATION ${CMAKE_INSTALL_LIBEXECDIR}/speecher)
endif()
if(TARGET speecher-wayland-clipboard)
  install(TARGETS speecher-wayland-clipboard
    RUNTIME DESTINATION ${CMAKE_INSTALL_LIBEXECDIR}/speecher)
endif()
# The .desktop entry, hicolor icon and post-install hooks that refresh the
# desktop caches are all freedesktop-only.
if(UNIX AND NOT APPLE)
  install(FILES "${CMAKE_CURRENT_BINARY_DIR}/io.github.firemonster612.speecher.desktop" DESTINATION ${SPEECHER_INSTALL_APPLICATIONS_DIR})
  install(FILES packaging/io.github.firemonster612.speecher.svg DESTINATION ${SPEECHER_INSTALL_HICOLOR_DIR}/scalable/apps)
  if(SPEECHER_WITH_LOCAL_SPEECH)
    install(FILES "${SPEECHER_LOCAL_SPEECH_NOTICES}" DESTINATION "${CMAKE_INSTALL_DATADIR}/doc/speecher")
  endif()
  if(SPEECHER_WITH_QUICK_CLEANUP)
    install(FILES "${SPEECHER_QUICK_CLEANUP_NOTICES}" DESTINATION "${CMAKE_INSTALL_DATADIR}/doc/speecher")
  endif()
  # webrtc-audio-processing is BSD-3-Clause with permissive third-party
  # parts; its Debian copyright file ships beside the binaries it links into.
  if(WEBRTC_APM_FOUND)
    install(FILES packaging/webrtc-audio-processing-licenses.txt DESTINATION "${CMAKE_INSTALL_DATADIR}/doc/speecher")
  endif()
  install(FILES ${SPEECHER_QUICK_FONT_LICENSES} DESTINATION "${CMAKE_INSTALL_DATADIR}/doc/speecher")
  install(SCRIPT "${CMAKE_CURRENT_BINARY_DIR}/post-install.cmake")
endif()
