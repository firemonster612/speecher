# Local speech runs in-process on transcribe.cpp; see
# docs/adr/0006-local-models-and-custom-endpoints.md. Linux and Windows x64
# build the ggml backends as modules shipped beside libtranscribe (one module
# per CPU instruction set, plus Vulkan), so one package runs on any x86-64
# machine and falls back to the CPU where no Vulkan driver loads. Elsewhere
# (macOS, ARM) everything is static, with Metal compiled in on Apple Silicon.
#
# Off by default so an everyday build stays fast: transcribe.cpp more than
# doubles a clean build. Release builds turn it on. A local build with it on
# compiles one CPU backend tuned for this machine unless
# SPEECHER_LOCAL_SPEECH_ALL_CPUS asks for every instruction set, as packages do.
option(SPEECHER_WITH_LOCAL_SPEECH "Run speech models on this computer with transcribe.cpp"
  ${SPEECHER_RELEASE_BUILD})
if(SPEECHER_WITH_LOCAL_SPEECH)
  set(SPEECHER_LOCAL_SPEECH_MODULES OFF)
  if(NOT APPLE AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
    set(SPEECHER_LOCAL_SPEECH_MODULES ON)
  endif()

  set(SPEECHER_LOCAL_SPEECH_VULKAN_FOUND OFF)
  if(SPEECHER_LOCAL_SPEECH_MODULES)
    # Where the LunarG SDK installs, as ggml looks too.
    if(DEFINED ENV{VULKAN_SDK})
      list(APPEND CMAKE_PREFIX_PATH "$ENV{VULKAN_SDK}")
    endif()
    find_package(Vulkan QUIET COMPONENTS glslc)
    find_package(SPIRV-Headers CONFIG QUIET)
    if(Vulkan_FOUND AND Vulkan_glslc_FOUND AND SPIRV-Headers_FOUND)
      set(SPEECHER_LOCAL_SPEECH_VULKAN_FOUND ON)
    endif()
  endif()
  # Release builds must not quietly drop to the CPU: the Linux release profile
  # always wants Vulkan, and the Windows release job asks for it explicitly.
  set(SPEECHER_LOCAL_SPEECH_VULKAN_DEFAULT ${SPEECHER_LOCAL_SPEECH_VULKAN_FOUND})
  if(SPEECHER_RELEASE_BUILD)
    set(SPEECHER_LOCAL_SPEECH_VULKAN_DEFAULT ON)
  endif()
  option(SPEECHER_LOCAL_SPEECH_VULKAN "Build transcribe.cpp's Vulkan backend"
    ${SPEECHER_LOCAL_SPEECH_VULKAN_DEFAULT})
  if(SPEECHER_LOCAL_SPEECH_VULKAN AND NOT SPEECHER_LOCAL_SPEECH_VULKAN_FOUND)
    message(FATAL_ERROR "SPEECHER_LOCAL_SPEECH_VULKAN needs the Vulkan headers, glslc and "
      "SPIRV-Headers (Debian: libvulkan-dev glslc spirv-headers; Windows: the LunarG "
      "Vulkan SDK plus SPIRV-Headers on CMAKE_PREFIX_PATH).")
  endif()
  if(NOT SPEECHER_LOCAL_SPEECH_VULKAN)
    message(STATUS "Local speech: Vulkan is off; models will run on the CPU.")
  endif()
  # CUDA and ROCm are extra modules beside Vulkan for a machine that has the
  # toolkit. Packages leave them off: they would need the CUDA or ROCm runtime
  # libraries, which Speecher does not ship, and the module fails to load
  # without them, leaving Vulkan and the CPU.
  option(SPEECHER_LOCAL_SPEECH_CUDA "Build transcribe.cpp's CUDA backend (needs the CUDA toolkit)" OFF)
  option(SPEECHER_LOCAL_SPEECH_ROCM "Build transcribe.cpp's ROCm backend (needs ROCm 6.1 or newer)" OFF)
  if((SPEECHER_LOCAL_SPEECH_CUDA OR SPEECHER_LOCAL_SPEECH_ROCM) AND NOT SPEECHER_LOCAL_SPEECH_MODULES)
    message(FATAL_ERROR "SPEECHER_LOCAL_SPEECH_CUDA and SPEECHER_LOCAL_SPEECH_ROCM build loadable "
      "modules, which only x86-64 Linux and Windows builds use.")
  endif()

  set(TRANSCRIBE_BUILD_TESTS OFF CACHE BOOL "" FORCE)
  set(TRANSCRIBE_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(TRANSCRIBE_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
  # A package must not depend on whichever BLAS the build host has installed.
  set(TRANSCRIBE_USE_SYSTEM_BLAS OFF CACHE BOOL "" FORCE)
  set(TRANSCRIBE_VULKAN ${SPEECHER_LOCAL_SPEECH_VULKAN} CACHE BOOL "" FORCE)
  set(TRANSCRIBE_CUDA ${SPEECHER_LOCAL_SPEECH_CUDA} CACHE BOOL "" FORCE)
  set(TRANSCRIBE_HIP ${SPEECHER_LOCAL_SPEECH_ROCM} CACHE BOOL "" FORCE)
  set(TRANSCRIBE_BUILD_SHARED ${SPEECHER_LOCAL_SPEECH_MODULES} CACHE BOOL "" FORCE)
  set(TRANSCRIBE_GGML_BACKEND_DL ${SPEECHER_LOCAL_SPEECH_MODULES} CACHE BOOL "" FORCE)
  # Packages carry every CPU backend so they run on any x86-64 machine; a
  # local build compiles only the one tuned for the machine it runs on.
  option(SPEECHER_LOCAL_SPEECH_ALL_CPUS
    "Build a CPU backend for every x86-64 instruction set, as release packages need"
    ${SPEECHER_RELEASE_BUILD})
  if(SPEECHER_LOCAL_SPEECH_MODULES AND SPEECHER_LOCAL_SPEECH_ALL_CPUS)
    set(GGML_CPU_ALL_VARIANTS ON CACHE BOOL "" FORCE)
    set(GGML_NATIVE OFF CACHE BOOL "" FORCE)
  else()
    set(GGML_CPU_ALL_VARIANTS OFF CACHE BOOL "" FORCE)
    set(GGML_NATIVE ${SPEECHER_LOCAL_SPEECH_MODULES} CACHE BOOL "" FORCE)
  endif()

  find_package(Git REQUIRED)
  # v0.6.0's release commit. The first patch has ggml destroy its Vulkan
  # devices before the driver's exit handlers run; left to them, a finished
  # `speecher transcribe` can crash on its way out. The second lets the NPU
  # compute the diarization model's steps, and the third hands over how likely
  # it finds each speaker, for FaintTurns.
  FetchContent_Declare(transcribe
    URL https://github.com/handy-computer/transcribe.cpp/archive/fcdf11ce393741db1bf7a84c9d3b6d74c6684866.tar.gz
    URL_HASH SHA256=2549f11a50447b95db742844b0c1f7c9eb4a9fa9408aa23ff800e34aa7a1a8a2
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    PATCH_COMMAND "${CMAKE_COMMAND}" "-DGIT=${GIT_EXECUTABLE}"
      "-DPATCH=${CMAKE_CURRENT_SOURCE_DIR}/cmake/patches/transcribe-vulkan-destroy-devices-at-exit.patch"
      "-DCEILING=${FETCHCONTENT_BASE_DIR}" -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/ApplyPatch.cmake"
    COMMAND "${CMAKE_COMMAND}" "-DGIT=${GIT_EXECUTABLE}"
      "-DPATCH=${CMAKE_CURRENT_SOURCE_DIR}/cmake/patches/transcribe-diarization-step.patch"
      "-DCEILING=${FETCHCONTENT_BASE_DIR}" -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/ApplyPatch.cmake"
    COMMAND "${CMAKE_COMMAND}" "-DGIT=${GIT_EXECUTABLE}"
      "-DPATCH=${CMAKE_CURRENT_SOURCE_DIR}/cmake/patches/transcribe-diarization-scores.patch"
      "-DCEILING=${FETCHCONTENT_BASE_DIR}" -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/ApplyPatch.cmake"
    # Added below with EXCLUDE_FROM_ALL, which keeps ggml's headers and CMake
    # package files out of `cmake --install`.
    SOURCE_SUBDIR speecher-adds-this-itself
  )
  FetchContent_MakeAvailable(transcribe)
  # A function scope so that Qt's automatic code generation, switched on for
  # this project, stays off for transcribe.cpp's plain C and C++ targets.
  function(speecher_add_transcribe)
    set(CMAKE_AUTOMOC OFF)
    set(CMAKE_AUTORCC OFF)
    set(CMAKE_AUTOUIC OFF)
    add_subdirectory("${transcribe_SOURCE_DIR}" "${transcribe_BINARY_DIR}" EXCLUDE_FROM_ALL)
  endfunction()
  speecher_add_transcribe()
  # transcribe.cpp names its headers from CMAKE_SOURCE_DIR, which is Speecher's
  # tree when it is built as a subproject.
  target_include_directories(transcribe PUBLIC "$<BUILD_INTERFACE:${transcribe_SOURCE_DIR}/include>")
  # transcribe.cpp and the ggml and miniz code it vendors are MIT licensed;
  # their notices ship beside the binaries on every platform.
  set(SPEECHER_LOCAL_SPEECH_NOTICES "${CMAKE_CURRENT_BINARY_DIR}/transcribe.cpp-licenses.md")
  file(READ "${transcribe_SOURCE_DIR}/LICENSE" _transcribe_license)
  file(READ "${transcribe_SOURCE_DIR}/THIRD-PARTY-LICENSES.md" _transcribe_third_party)
  file(WRITE "${SPEECHER_LOCAL_SPEECH_NOTICES}"
    "# transcribe.cpp\n\n${_transcribe_license}\n\n${_transcribe_third_party}")

  if(SPEECHER_LOCAL_SPEECH_MODULES)
    # libtranscribe finds its backend modules in its own directory, so keep
    # every piece beside the executables in the build tree and beside
    # libtranscribe once installed.
    set(SPEECHER_LOCAL_SPEECH_LIBRARIES transcribe ggml ggml-base)
    # ggml only ever adds to this list, so a backend switched off since the
    # last configure can still be named in it.
    foreach(backend IN LISTS GGML_AVAILABLE_BACKENDS)
      if(TARGET ${backend})
        list(APPEND SPEECHER_LOCAL_SPEECH_LIBRARIES ${backend})
      endif()
    endforeach()
    # The package carries the libraries, not the headers to build against them.
    set_target_properties(ggml PROPERTIES PUBLIC_HEADER "")
    set_target_properties(${SPEECHER_LOCAL_SPEECH_LIBRARIES} PROPERTIES
      LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
    )
    include(GNUInstallDirs)
    if(WIN32)
      set(SPEECHER_LOCAL_SPEECH_INSTALL_DIR "${CMAKE_INSTALL_BINDIR}")
    else()
      set(SPEECHER_LOCAL_SPEECH_INSTALL_DIR "${CMAKE_INSTALL_LIBDIR}")
    endif()
    install(TARGETS ${SPEECHER_LOCAL_SPEECH_LIBRARIES}
      LIBRARY DESTINATION "${SPEECHER_LOCAL_SPEECH_INSTALL_DIR}" NAMELINK_SKIP
      RUNTIME DESTINATION "${SPEECHER_LOCAL_SPEECH_INSTALL_DIR}"
    )
  endif()

  # Each entry is a file's SHA-256 and its path under url.
  function(speecher_fetch_pinned url dir)
    foreach(entry IN LISTS ARGN)
      string(REPLACE " " ";" entry "${entry}")
      list(GET entry 0 sha256)
      list(GET entry 1 path)
      # GitHub turns some of them away when a CI machine asks for many at once.
      foreach(wait 5 15 30)
        set(have "")
        if(EXISTS "${dir}/${path}")
          file(SHA256 "${dir}/${path}" have)
        endif()
        if(have STREQUAL sha256)
          break()
        endif()
        file(DOWNLOAD "${url}/${path}" "${dir}/${path}" STATUS status TLS_VERIFY ON)
        list(GET status 0 failed)
        if(failed)
          execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep ${wait})
        endif()
      endforeach()
      file(DOWNLOAD "${url}/${path}" "${dir}/${path}" EXPECTED_HASH "SHA256=${sha256}" TLS_VERIFY ON)
    endforeach()
  endfunction()
  if(APPLE)
    include(cmake/MacNpu.cmake)
  else()
    set(npu_default OFF)
    if(SPEECHER_LOCAL_SPEECH_MODULES)
      set(npu_default ON)
    endif()
    option(SPEECHER_LOCAL_SPEECH_NPU "Run speech on AMD Ryzen AI and Intel Core Ultra NPUs" ${npu_default})
    if(SPEECHER_LOCAL_SPEECH_NPU)
      # A folder of their own, as a distribution may have the same libraries.
      set(SPEECHER_NPU_INSTALL_DIR "${CMAKE_INSTALL_LIBDIR}/speecher")
      if(WIN32)
        set(SPEECHER_NPU_INSTALL_DIR "${CMAKE_INSTALL_BINDIR}")
      endif()
      include(cmake/AmdNpu.cmake)
      include(cmake/IntelNpu.cmake)
      target_compile_definitions(speecher_providers PRIVATE SPEECHER_WITH_NPU=1)
    endif()
    target_sources(speecher_providers PRIVATE src/providers/Npu.cpp)
    if(WIN32)
      target_link_libraries(speecher_providers PRIVATE Cfgmgr32)
    endif()
  endif()

  target_sources(speecher_providers PRIVATE
    src/providers/HardwareProbe.cpp
    src/providers/HardwareProbe.h
    src/providers/LocalSpeakerTracker.cpp
    src/providers/LocalSpeakerTracker.h
    src/providers/LocalSpeechEngine.cpp
    src/providers/LocalSpeechEngine.h
    src/providers/LocalSpeechTranscriber.cpp
    src/providers/LocalSpeechTranscriber.h
    src/providers/LocalSpeechWorker.cpp
    src/providers/LocalSpeechWorker.h
    src/providers/Npu.h
  )
  target_compile_definitions(speecher_providers PUBLIC SPEECHER_WITH_LOCAL_SPEECH=1)
  target_link_libraries(speecher_providers PRIVATE transcribe)
  # LibriSpeech test-clean utterance 6930-75918-0018 (CC BY 4.0, Panayotov et
  # al., openslr.org/12), 16 kHz mono signed 16-bit little-endian PCM.
  qt_add_resources(speecher_providers speed_test_clip
    PREFIX "/speedtest"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/assets/speedtest"
    FILES "${CMAKE_CURRENT_SOURCE_DIR}/assets/speedtest/librispeech-6930-75918-0018.s16le"
  )
endif()
