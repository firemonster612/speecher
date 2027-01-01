enable_testing()
add_executable(speecher_astra_plan_tests tests/test_astra_plan.cpp)
target_link_libraries(speecher_astra_plan_tests PRIVATE speecher_providers Qt6::Gui Qt6::Test)
add_test(NAME speecher_astra_plan COMMAND speecher_astra_plan_tests)

# One name per suite: tests/test_<name>.cpp, which registers itself with
# SPEECHER_TEST_SUITE, run by CTest as speecher_<name>.
set(SPEECHER_TEST_SUITES
  transcript_state
  bindings
  apps
  dictation_plan
  settings
  provider_registry
  app_startup
  app_windows
  capture_start
  command_line
  correction_learning
  global_shortcuts
  ipc_commands
  mac_media_controller
  update_restart
  tray
  quick_settings
  quick_appearance
  quick_dictation
  quick_updates
  quick_transcription
  quick_system
  quick_apps
  quick_models
  quick_insights
  quick_history
  quick_meetings
  meeting_voices
  quick_accounts
  quick_audio
  quick_library
  quick_pages
  popup_animations
  popup_status_pill
  migration
  platform_live
  single_instance_ipc
  delivery
  delivery_clipboard
  transcript_pipeline
  screenshot_image
  dictation_presentation
  preparation_runner
  dictation_session_lifecycle
  dictation_session_pause
  dictation_session_history
  dictation_session_saved
  dictation_session_ending
  dictation_session_refinement
  dictation_session_fallbacks
  refinement_prompt
  streaming_refinement
  screen_learning
  openai_refiner
  anthropic_refiner
  vocabulary
  phone_transfer
  insights
  history_store
  history_import
  claude_credentials
  cliproxy_credentials
  antigravity
  openai_auth
  provider_sign_in
  claude_voice
  codex_dictation
  audio_pcm_converter
  silence_gate
  speaker_turns
  insertion_baseline
  echo_canceller
  local_models
  speech_endpoint
  refinement_endpoint
  local_runner
  endpoint_settings
  secret_store
  secret_removal
  cloud_speech
  file_transcription
  file_transcription_fallbacks
  transcribe_queue
  headless_transcribe
  subtitles
  recording_session
  recording_speakers
  second_pass
  recording_files
  call_detector
  gpt_live
)
if(SPEECHER_WITH_QUICK_CLEANUP)
  list(APPEND SPEECHER_TEST_SUITES quick_cleanup)
endif()
if(SPEECHER_WITH_LOCAL_SPEECH)
  list(APPEND SPEECHER_TEST_SUITES local_speech)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  list(APPEND SPEECHER_TEST_SUITES keywatch helper_install ydotool desktop_integration quick_shortcuts)
endif()
if(NOT APPLE)
  list(APPEND SPEECHER_TEST_SUITES completions log_file)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND TARGET Qt6::GuiPrivate)
  list(APPEND SPEECHER_TEST_SUITES paste_again)
endif()
if(UNIX)
  list(APPEND SPEECHER_TEST_SUITES update_controller chatgpt_plan)
endif()
if(WIN32)
  list(APPEND SPEECHER_TEST_SUITES win_platform)
endif()
list(TRANSFORM SPEECHER_TEST_SUITES REPLACE "(.+)" "tests/test_\\1.cpp" OUTPUT_VARIABLE suite_sources)

qt_add_executable(speecher_tests
  tests/test_main.cpp
  ${suite_sources}
  src/frontend/quick/host/QuickFrontEnd.cpp
  src/frontend/quick/host/QuickPopupWindow.cpp
)
if(APPLE)
  list(APPEND SPEECHER_TEST_SUITES mac_platform)
  target_sources(speecher_tests PRIVATE tests/test_mac_platform.mm)
  set_source_files_properties(tests/test_mac_platform.mm PROPERTIES
    COMPILE_OPTIONS -fobjc-arc
  )
  qt_import_plugins(speecher_tests INCLUDE Qt6::QDarwinMicrophonePermissionPlugin)
  # QRhi, to build the popup's shaders for Metal.
  find_package(Qt6 REQUIRED COMPONENTS GuiPrivate)
  target_link_libraries(speecher_tests PRIVATE Qt6::GuiPrivate)
endif()
if(NOT APPLE)
  target_sources(speecher_tests PRIVATE src/platform/mac/MacMediaController.cpp)
endif()
target_include_directories(speecher_tests PRIVATE src)
target_compile_definitions(speecher_tests PRIVATE
  SPEECHER_VERSION="${SPEECHER_VERSION}"
  SPEECHER_BUILD_NUMBER=${SPEECHER_BUILD_NUMBER}
  SPEECHER_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
)
target_link_libraries(speecher_tests PRIVATE
  speecher_app speecher_tray Qt6::Widgets Qt6::Test speecher_monocypher
)
if(MSVC)
  # Unoptimized page tests exceed the standard COFF section limit.
  set_source_files_properties(tests/test_quick_pages.cpp PROPERTIES COMPILE_OPTIONS /bigobj)
endif()
# The Quick suites load the UI's QML over the C++ Backend; Qt's own
# QML modules load from the shared Qt, as in the app.
target_link_libraries(speecher_tests PRIVATE Qt6::Quick ${SPEECHER_QUICK_PLUGINS})
set_target_properties(speecher_tests PROPERTIES QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
if(UNIX AND NOT APPLE)
  # Run below on a private session bus, whose names they take.
  target_sources(speecher_tests PRIVATE tests/test_portal.cpp tests/test_desktop_services.cpp)
  if(TARGET Qt6::GuiPrivate)
    target_link_libraries(speecher_tests PRIVATE Qt6::GuiPrivate)
  endif()
  # The KWin blur test runs a compositor of its own.
  pkg_check_modules(WAYLAND_SERVER QUIET IMPORTED_TARGET wayland-server)
  if(SPEECHER_KWIN_BLUR_FOUND AND WAYLAND_SERVER_FOUND)
    target_compile_definitions(speecher_tests PRIVATE SPEECHER_TEST_KWIN_BLUR=1)
    target_link_libraries(speecher_tests PRIVATE PkgConfig::WAYLAND_SERVER PkgConfig::WAYLAND_CLIENT)
  endif()
endif()
# The Models test drives the same offline browser and stdio login as the
# provider test, and the Accounts test checks the ChatGPT sign-in with it.
add_dependencies(speecher_tests speecher_astra_plan_tests)
set_property(SOURCE tests/test_quick_models.cpp tests/test_quick_accounts.cpp APPEND PROPERTY COMPILE_DEFINITIONS
  SPEECHER_TEST_PLAN_HELPER="$<TARGET_FILE:speecher_astra_plan_tests>")
set(SPEECHER_TEST_ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
if(UNIX AND NOT APPLE)
  # No session bus, so no suite reaches the developer's desktop services.
  # SecretStore itself keeps tests off any keyring unless the run brings a
  # private one, as the keyring suites below do.
  list(APPEND SPEECHER_TEST_ENVIRONMENT "DBUS_SESSION_BUS_ADDRESS=unix:path=/nonexistent/speecher-tests-bus")
endif()
foreach(suite IN LISTS SPEECHER_TEST_SUITES)
  add_test(NAME speecher_${suite} COMMAND speecher_tests --suite ${suite})
  set_tests_properties(speecher_${suite} PROPERTIES
    ENVIRONMENT "${SPEECHER_TEST_ENVIRONMENT}" TIMEOUT 240)
endforeach()
# Every page in both themes, setup and popup smoke checks.
if(TEST speecher_quick_pages)
  set_tests_properties(speecher_quick_pages PROPERTIES TIMEOUT 300)
endif()
# Suites run in parallel: test_main.cpp gives each process its own settings
# and sign-in homes, and each suite its own data folders. These share what
# the computer has one of.
# The live checks play through the sound server and switch its default
# output, and use the session's clipboard and accessibility bus.
set_tests_properties(speecher_platform_live PROPERTIES RUN_SERIAL TRUE)
# A timing check that needs the computer to itself: speech_endpoint's
# 300 ms inactivity limit fed every 150 ms.
set_tests_properties(speecher_speech_endpoint PROPERTIES RUN_SERIAL TRUE)
if(APPLE OR WIN32)
  # A dictation through the real platform takes Escape and Enter, and
  # Windows' own suite more keys, as hot keys only one process at a time
  # can hold. Linux tests reach no shortcut service.
  set(SPEECHER_HOT_KEY_SUITES capture_start global_shortcuts ipc_commands update_restart
    quick_dictation quick_meetings quick_pages quick_updates)
  if(WIN32)
    list(APPEND SPEECHER_HOT_KEY_SUITES win_platform)
  endif()
  list(TRANSFORM SPEECHER_HOT_KEY_SUITES PREPEND speecher_)
  set_tests_properties(${SPEECHER_HOT_KEY_SUITES} PROPERTIES RESOURCE_LOCK hot_keys)
endif()
set_tests_properties(speecher_echo_canceller PROPERTIES TIMEOUT 120)
# qmllint over the UI's QML modules. .qmllint.ini makes any warning fail it.
# Before 6.11 qmllint mistypes list<T> properties (UpdateStatus's lines).
if(TARGET Qt6::qmllint AND Qt6_VERSION VERSION_GREATER_EQUAL 6.11)
  add_test(NAME speecher_qmllint
    COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR} --target all_qmllint --config $<CONFIG>)
endif()

if(ATSPI_FOUND AND UNIX AND NOT APPLE)
  qt_add_executable(speecher_atspi_peer_test tests/atspi_peer_test.cpp)
  target_link_libraries(speecher_atspi_peer_test PRIVATE speecher_platform)
  add_test(NAME speecher_atspi_unavailable_peer
    COMMAND dbus-run-session -- $<TARGET_FILE:speecher_atspi_peer_test>)
  set_tests_properties(speecher_atspi_unavailable_peer PROPERTIES TIMEOUT 10)
endif()

# The migration suite also runs against a working keyring, which the
# developer's own session may not offer (a locked collection falls back to
# the settings file). Skipped where gnome-keyring is not installed. It
# brings its own bus, keyring and home, so runs beside the plain suite.
if(UNIX AND NOT APPLE)
  find_program(SPEECHER_DBUS_RUN_SESSION dbus-run-session)
  # The portal suite plays the desktop portal on a bus of its own.
  if(SPEECHER_DBUS_RUN_SESSION)
    add_test(NAME speecher_portal
      COMMAND ${SPEECHER_DBUS_RUN_SESSION} -- $<TARGET_FILE:speecher_tests> --suite portal)
    set_tests_properties(speecher_portal PROPERTIES
      ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)
    # So does the desktop services suite, with KWin and a media player.
    add_test(NAME speecher_desktop_services
      COMMAND ${SPEECHER_DBUS_RUN_SESSION} -- $<TARGET_FILE:speecher_tests> --suite desktop_services)
    set_tests_properties(speecher_desktop_services PROPERTIES
      ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)
  endif()
  find_program(SPEECHER_GNOME_KEYRING gnome-keyring-daemon)
  if(SPEECHER_DBUS_RUN_SESSION AND SPEECHER_GNOME_KEYRING)
    add_test(NAME speecher_migration_keyring
      COMMAND ${SPEECHER_DBUS_RUN_SESSION} -- ${CMAKE_CURRENT_SOURCE_DIR}/tests/keyring/with_session_keyring.sh
              $<TARGET_FILE:speecher_tests> --suite migration)
    # So does the ChatGPT sign-in suite, for a Codex login kept there.
    add_test(NAME speecher_openai_auth_keyring
      COMMAND ${SPEECHER_DBUS_RUN_SESSION} -- ${CMAKE_CURRENT_SOURCE_DIR}/tests/keyring/with_session_keyring.sh
              $<TARGET_FILE:speecher_tests> --suite openai_auth)
    set_tests_properties(speecher_migration_keyring speecher_openai_auth_keyring PROPERTIES
      ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)
  endif()
endif()

qt_add_executable(speecher_atspi_fixture
  tests/atspi_fixture.cpp
)
target_link_libraries(speecher_atspi_fixture PRIVATE Qt6::Widgets)

# End-to-end proof for the XInput2 single-key backend. XTEST needs a real X
# server, so this only runs where Xvfb is installed (CI's container), never
# against the developer's live :0 session. xvfb-run -a picks a private
# display number, well away from :0.
if(UNIX AND NOT APPLE AND XI_FOUND)
  find_program(SPEECHER_XVFB_RUN xvfb-run)
  pkg_check_modules(XTST QUIET IMPORTED_TARGET xtst)
  if(SPEECHER_XVFB_RUN AND XTST_FOUND)
    qt_add_executable(speecher_x11_injection_test tests/x11_injection_test.cpp)
    target_include_directories(speecher_x11_injection_test PRIVATE src)
    target_link_libraries(speecher_x11_injection_test PRIVATE
      speecher_platform Qt6::Test PkgConfig::XTST PkgConfig::X11)
    add_test(NAME speecher_x11_injection
      COMMAND "${SPEECHER_XVFB_RUN}" -a $<TARGET_FILE:speecher_x11_injection_test>)
    set_tests_properties(speecher_x11_injection PROPERTIES TIMEOUT 30)
  endif()
endif()
