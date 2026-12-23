option(SPEECHER_WITH_QUICK_CLEANUP "Build Quick cleanup and remembering voices (need a Rust toolchain)" ${SPEECHER_RELEASE_BUILD})
if(SPEECHER_WITH_QUICK_CLEANUP)
  set(hex_cleanup_dir "${CMAKE_CURRENT_SOURCE_DIR}/third_party/hex-cleanup")
  set(SPEECHER_QUICK_CLEANUP_NOTICES "${CMAKE_CURRENT_BINARY_DIR}/quick-cleanup-licenses.md")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${hex_cleanup_dir}/LICENSE" "${hex_cleanup_dir}/RUST-LICENSES.md")
  file(READ "${hex_cleanup_dir}/LICENSE" _hex_cleanup_license)
  file(READ "${hex_cleanup_dir}/RUST-LICENSES.md" _hex_cleanup_rust_licenses)
  file(WRITE "${SPEECHER_QUICK_CLEANUP_NOTICES}"
    "# Hex cleanup\n\n${_hex_cleanup_license}\n\n${_hex_cleanup_rust_licenses}")

  function(speecher_add_quick_cleanup)
    set(CMAKE_AUTOMOC OFF)
    set(CMAKE_AUTORCC OFF)
    set(CMAKE_AUTOUIC OFF)
    file(STRINGS "${hex_cleanup_dir}/rust-toolchain.toml" rust_channel REGEX "^channel = ")
    string(REGEX REPLACE "^channel = \"([^\"]+)\"$" "\\1" Rust_TOOLCHAIN "${rust_channel}")
    FetchContent_Declare(corrosion
      URL https://codeload.github.com/corrosion-rs/corrosion/tar.gz/refs/tags/v0.6.1
      URL_HASH SHA256=e9e95b1ee2bad52681f347993fb1a5af5cce458c5ce8a2636c9e476e4babf8e3
      DOWNLOAD_EXTRACT_TIMESTAMP TRUE
      SOURCE_SUBDIR speecher-adds-this-itself
    )
    FetchContent_MakeAvailable(corrosion)
    add_subdirectory("${corrosion_SOURCE_DIR}" "${corrosion_BINARY_DIR}" EXCLUDE_FROM_ALL)
    corrosion_import_crate(MANIFEST_PATH "${hex_cleanup_dir}/Cargo.toml" LOCKED PROFILE release)
    target_include_directories(speecher_providers PRIVATE "${hex_cleanup_dir}/include")
  endfunction()
  speecher_add_quick_cleanup()
  target_sources(speecher_providers PRIVATE
    src/providers/QuickCleanupEngine.cpp
    src/providers/QuickCleanupEngine.h
    src/providers/LocalVoicePrinter.cpp
    src/providers/LocalVoicePrinter.h
  )
  target_link_libraries(speecher_providers PRIVATE hex_cleanup)
  target_compile_definitions(speecher_providers PUBLIC SPEECHER_WITH_QUICK_CLEANUP=1)
  # The default refinement order names Quick cleanup only where it is built.
  target_compile_definitions(speecher_domain PUBLIC SPEECHER_WITH_QUICK_CLEANUP=1)
endif()
