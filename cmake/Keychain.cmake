if(SPEECHER_WITH_QKEYCHAIN)
  if(SPEECHER_RELEASE_BUILD)
    find_package(Qt6Keychain REQUIRED)
  else()
    find_package(Qt6Keychain QUIET)
  endif()
  if((WIN32 OR APPLE) AND NOT Qt6Keychain_FOUND)
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    set(BUILD_WITH_QT6 ON CACHE BOOL "" FORCE)
    set(BUILD_TEST_APPLICATION OFF CACHE BOOL "" FORCE)
    set(BUILD_TRANSLATIONS OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(qtkeychain
      GIT_REPOSITORY https://github.com/frankosterfeld/qtkeychain.git
      GIT_TAG v0.14.0
    )
    FetchContent_MakeAvailable(qtkeychain)
    target_include_directories(qt6keychain PUBLIC
      "$<BUILD_INTERFACE:${qtkeychain_SOURCE_DIR}>"
      "$<BUILD_INTERFACE:${qtkeychain_BINARY_DIR}>"
    )
    set(Qt6Keychain_FOUND TRUE)
  endif()
  if(TARGET qt6keychain)
    if(UNIX AND NOT APPLE)
      speecher_assert_package_qt_version("Qt6Keychain" "qt6keychain")
    endif()
    target_compile_definitions(speecher_domain PUBLIC SPEECHER_WITH_QKEYCHAIN=1)
    target_link_libraries(speecher_domain PUBLIC qt6keychain)
  endif()
endif()
