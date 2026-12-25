# Local models on AMD Ryzen AI NPUs (XDNA 2): FastFlowLM's matrix program, on
# AMD's HRX runtime, which needs nothing installed beside the NPU's driver. All
# MIT or Apache 2.0. Only the files used are fetched, as the whole repository is
# 700 MB.
include(FetchContent)

set(flm_commit f44769b70eb0015ffda8d7da9d61c89c9c2ea253)
set(flm_dir "${CMAKE_BINARY_DIR}/_deps/fastflowlm-${flm_commit}")
set(flm_files
    "90a65373191a0da56d9e2cf4c55d84687698129a572ab20fba8423b1729aac8e flm-dev-kit/FLM_DLL/include/buffer.hpp"
    "52241f59fde2b10499b95d83247937645eff24caada587174954a29192904fcd flm-dev-kit/FLM_DLL/include/hrx_cpp/hrx_cpp.hpp"
    "d969a358e1fe3445e11ef934584f32d4a75ea819ba671ce5c0dd0a57ebf18716 flm-dev-kit/FLM_DLL/include/npu_utils/amdxdna_accel.h"
    "f61d22b88b1632852a4b29c480b584e02d3f31838b2b4a7e0b2f5d3d353ab32a flm-dev-kit/FLM_DLL/include/npu_utils/flm_runtime.hpp"
    "59d8d40445cb245b71d2c314cca28fe5da831695669cb1920f8d117f3f4d4c99 flm-dev-kit/FLM_DLL/include/npu_utils/instr_utils/npu_cmd_ddr.hpp"
    "4f27773cd8dcad0e9b7e25a37695b54e0fb5342b470c2645e3666992b8d9299b flm-dev-kit/FLM_DLL/include/npu_utils/instr_utils/npu_cmd.hpp"
    "135b4af074085462f853bf73b8f4c8c126ecaefe66d9e7403e65634c250450c2 flm-dev-kit/FLM_DLL/include/npu_utils/instr_utils/npu_cmd_issue_token.hpp"
    "2c7cce389752f7b1cc04cc67b861b13bab95121f681027221ab4156bdbc33e87 flm-dev-kit/FLM_DLL/include/npu_utils/instr_utils/npu_cmd_maskwrite.hpp"
    "104f5ca7bf6f15276027d999bb29353bd001c0d9ca2031f157d4b302f4408549 flm-dev-kit/FLM_DLL/include/npu_utils/instr_utils/npu_cmd_preemption.hpp"
    "faf565ff0455a6810003626048556305c327ac3647f0470ce3ab840af60fee65 flm-dev-kit/FLM_DLL/include/npu_utils/instr_utils/npu_cmd_wait.hpp"
    "6f75b12e7b174a0d35d4cac6054eb7841652e1d6cd1b05bff93a4a9785b9518a flm-dev-kit/FLM_DLL/include/npu_utils/instr_utils/npu_cmd_write_dma.hpp"
    "f5ed3e94c095dd48735532c359ffc59ea5d9ae3992d9b9dcf6324b807a4d5709 flm-dev-kit/FLM_DLL/include/npu_utils/instr_utils/npu_cmd_write.hpp"
    "40b81ce16905ad8b2e1f05bad7f2a9c30511f293c1b09b37c4aa2e11725533ed flm-dev-kit/FLM_DLL/include/npu_utils/npu_instr_utils.hpp"
    "875bfc6508bfbdb8774ac32041e146d3263277fcf845206f214144a03275ee5c flm-dev-kit/FLM_DLL/include/npu_utils/npu_utils.hpp"
    "8dee6d2eb0c05223b119e66c6674ddd2e1e18d96a19d65077b86d1e932059988 flm-dev-kit/FLM_DLL/include/npu_utils/runtime_wait.hpp"
    "1bb5895d3f7b19af472694640adf2270ac39829a5305d16e6efb626bc97682d6 flm-dev-kit/FLM_DLL/include/utils/debug_utils.hpp"
    "f8f6696948a582eea7a1452f29dcdfe913cbc7ff6f16656028bb6646d779f08c flm-dev-kit/FLM_Xclbin/bfp16_gemm/host/seq_gen.hpp"
    "4b11dcc34346b7769f5b6a727aa0cd604c8a1dc7634bc487b4048231ad9a9392 src/xclbins/Cohere-Transcribe-2.0-Nano-NPU2/audio_gemm.xclbin"
    "95d96fdae3e10ccea85bffed21e72fbad098ab7a016c67129d2ba7d5d375825a THIRD_PARTY_NOTICES.txt"
)
# All at once with git: GitHub refuses some of them to a CI machine that asks
# for each by itself, which is left for what git didn't bring.
find_package(Git QUIET)
if(GIT_FOUND AND NOT EXISTS "${flm_dir}/.git")
  list(TRANSFORM flm_files REPLACE "^[^ ]+ " "/" OUTPUT_VARIABLE flm_paths)
  execute_process(COMMAND "${GIT_EXECUTABLE}" init --quiet "${flm_dir}")
  set(flm_git "${GIT_EXECUTABLE}" -C "${flm_dir}" -c core.autocrlf=false)
  execute_process(
    COMMAND ${flm_git} remote add origin https://github.com/ROCm/FastFlowLM.git
    COMMAND_ERROR_IS_FATAL ANY)
  execute_process(COMMAND ${flm_git} fetch --quiet --depth 1 --filter=blob:none origin ${flm_commit})
  execute_process(COMMAND ${flm_git} sparse-checkout set --no-cone ${flm_paths})
  execute_process(COMMAND ${flm_git} checkout --quiet FETCH_HEAD)
endif()
speecher_fetch_pinned("https://raw.githubusercontent.com/ROCm/FastFlowLM/${flm_commit}" "${flm_dir}" ${flm_files})

if(WIN32)
  set(hrx_package fastflow-sdk-windows-x86_64.zip)
  set(hrx_sha256 be11440d94c70b2af133824fe45764ef10122297b8d1f9117d4ed6080ed901c8)
else()
  set(hrx_package fastflow-sdk-linux-x86_64.tar.zst)
  set(hrx_sha256 fce3f98af6ac8cabea3bb1da712b8ede8507d48f5585124bbf5436a7aa7e2c80)
endif()
FetchContent_Declare(hrx
  URL https://github.com/ROCm/FastFlow-SDK/releases/download/fastflow-sdk-v0.1.0.dev202611100004/${hrx_package}
  URL_HASH SHA256=${hrx_sha256}
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
FetchContent_MakeAvailable(hrx)
# FastFlowLM names the kernel's header as libdrm installs it.
file(WRITE "${flm_dir}/include/libdrm/drm.h" "#include <drm/drm.h>\n")

# Beside the program in the build tree.
if(WIN32)
  set(npu_library "${CMAKE_BINARY_DIR}/hrx.dll")
  set(npu_link_library "${hrx_SOURCE_DIR}/lib/hrx.lib")
  file(COPY_FILE "${hrx_SOURCE_DIR}/bin/hrx.dll" "${npu_library}" ONLY_IF_DIFFERENT)
else()
  set(npu_library "${CMAKE_BINARY_DIR}/libhrx.so.0")
  set(npu_link_library "${npu_library}")
  file(COPY_FILE "${hrx_SOURCE_DIR}/lib/libhrx.so.0.1.0" "${npu_library}" ONLY_IF_DIFFERENT)
endif()
file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/npu")
file(COPY_FILE "${flm_dir}/src/xclbins/Cohere-Transcribe-2.0-Nano-NPU2/audio_gemm.xclbin" "${CMAKE_BINARY_DIR}/npu/matrix.xclbin"
  ONLY_IF_DIFFERENT)

if(MSVC)
  # With omp simd, on the OpenMP library that may be shipped, vcomp140.dll.
  set(OpenMP_RUNTIME_MSVC experimental)
endif()
find_package(OpenMP REQUIRED COMPONENTS CXX)
add_library(speecher-npu MODULE
  src/npu/AmdDiarizer.h src/npu/AmdDiarizerNetwork.cpp src/npu/AmdMatrices.cpp src/npu/Bfp16.h
  src/npu/DiarizerNetwork.h src/npu/Gguf.h src/npu/Matrices.h src/npu/NpuBackend.cpp src/npu/NpuDiarizer.cpp
  src/npu/NpuLock.h src/npu/NpuModule.h)
set_target_properties(speecher-npu PROPERTIES
  AUTOMOC OFF AUTORCC OFF AUTOUIC OFF
  LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
  BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN:$ORIGIN/..")
target_compile_definitions(speecher-npu PRIVATE FLM_USE_HRX=1)
# Every computer with this NPU has these, and only they load the module.
if(MSVC)
  target_compile_options(speecher-npu PRIVATE /arch:AVX512)
  # FastFlowLM's name for it.
  target_compile_definitions(speecher-npu PRIVATE __WINDOWS__ NOMINMAX)
else()
  target_compile_options(speecher-npu PRIVATE -mavx512f -mavx512bw -mavx512vl -mavx512dq -mavx512bf16 -mfma)
endif()
target_include_directories(speecher-npu SYSTEM PRIVATE
  "${flm_dir}/flm-dev-kit/FLM_DLL/include" "${flm_dir}/flm-dev-kit/FLM_Xclbin" "${flm_dir}/include" "${transcribe_SOURCE_DIR}/ggml/src" "${hrx_SOURCE_DIR}/include" "${hrx_SOURCE_DIR}/include/hrx")
target_link_libraries(speecher-npu PRIVATE "${npu_link_library}" ggml ggml-base OpenMP::OpenMP_CXX)

install(TARGETS speecher-npu LIBRARY DESTINATION "${SPEECHER_NPU_INSTALL_DIR}")
install(PROGRAMS "${npu_library}" DESTINATION "${SPEECHER_NPU_INSTALL_DIR}")
install(DIRECTORY "${CMAKE_BINARY_DIR}/npu/" DESTINATION "${CMAKE_INSTALL_DATADIR}/speecher/npu")
install(FILES "${flm_dir}/THIRD_PARTY_NOTICES.txt" DESTINATION "${CMAKE_INSTALL_DATADIR}/doc/speecher" RENAME npu-licenses.txt)
