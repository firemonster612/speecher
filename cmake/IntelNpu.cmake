# Local models on Intel Core Ultra NPUs, by OpenVINO, Apache 2.0. From its
# Python package, as the archives of the same release are under a license of
# Intel's own. The NPU's compiler is left out: its driver has one.
include(FetchContent)

if(WIN32)
  set(openvino_package 07/45/5d3717a5400f50923584d3ee2c4a18bc637965d2ce535e71f9e29cce94b2/openvino-2026.5.1-23908-cp313-cp313-win_amd64.whl)
  set(openvino_sha256 1640e3b5c5c9b43c74ad75b6bd04da657b1302f3bab6cdb46372b3a362bb6b6d)
  set(openvino_library openvino.dll)
  set(openvino_libraries openvino.dll openvino_intel_npu_plugin.dll tbb12.dll)
else()
  set(openvino_package 96/64/af9e527e236ab98e420230743bded3dcb059e6d11f244e928982a4b1689a/openvino-2026.5.1-23908-cp313-cp313-manylinux_2_28_x86_64.whl)
  set(openvino_sha256 8a237a208e312063189f97240c7f706382c6e5044ea5d30a0fc1c0ffe7df2d06)
  set(openvino_library libopenvino.so.2651)
  set(openvino_libraries libopenvino.so.2651 libopenvino_intel_npu_plugin.so libtbb.so.12)
endif()
FetchContent_Declare(openvino
  URL "https://files.pythonhosted.org/packages/${openvino_package}"
  URL_HASH SHA256=${openvino_sha256}
  DOWNLOAD_NAME openvino.zip
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
FetchContent_MakeAvailable(openvino)

# Beside libtranscribe, in the build tree and once installed.
foreach(library IN LISTS openvino_libraries)
  file(COPY_FILE "${openvino_SOURCE_DIR}/openvino/libs/${library}" "${CMAKE_BINARY_DIR}/${library}" ONLY_IF_DIFFERENT)
endforeach()
add_library(openvino SHARED IMPORTED)
set_target_properties(openvino PROPERTIES
  IMPORTED_LOCATION "${CMAKE_BINARY_DIR}/${openvino_library}"
  IMPORTED_IMPLIB "${openvino_SOURCE_DIR}/openvino/libs/openvino.lib"
  INTERFACE_INCLUDE_DIRECTORIES "${openvino_SOURCE_DIR}/openvino/include")

add_library(speecher-npu-intel MODULE
  src/npu/DiarizerNetwork.h src/npu/Gguf.h src/npu/IntelDiarizerNetwork.cpp src/npu/IntelMatrices.cpp
  src/npu/IntelNpu.cpp src/npu/IntelNpu.h src/npu/Matrices.h src/npu/NpuBackend.cpp src/npu/NpuDiarizer.cpp
  src/npu/NpuLock.h src/npu/NpuModule.h)
set_target_properties(speecher-npu-intel PROPERTIES
  AUTOMOC OFF AUTORCC OFF AUTOUIC OFF
  LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
  BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN")
if(MSVC)
  target_compile_definitions(speecher-npu-intel PRIVATE NOMINMAX)
endif()
target_include_directories(speecher-npu-intel SYSTEM PRIVATE "${transcribe_SOURCE_DIR}/ggml/src")
target_link_libraries(speecher-npu-intel PRIVATE openvino ggml ggml-base)

install(TARGETS speecher-npu-intel LIBRARY DESTINATION "${SPEECHER_LOCAL_SPEECH_INSTALL_DIR}")
foreach(library IN LISTS openvino_libraries)
  install(PROGRAMS "${CMAKE_BINARY_DIR}/${library}" DESTINATION "${SPEECHER_LOCAL_SPEECH_INSTALL_DIR}")
endforeach()
# OpenVINO's license and those of what is in its libraries, one after another.
set(openvino_licenses "${CMAKE_BINARY_DIR}/openvino-licenses.txt")
file(WRITE "${openvino_licenses}" "")
foreach(license LICENSE licensing/runtime-third-party-programs.txt licensing/onetbb_third-party-programs.txt)
  file(READ "${openvino_SOURCE_DIR}/openvino-2026.5.1.dist-info/licenses/${license}" text)
  file(APPEND "${openvino_licenses}" "${text}\n")
endforeach()
install(FILES "${openvino_licenses}" DESTINATION "${CMAKE_INSTALL_DATADIR}/doc/speecher")
