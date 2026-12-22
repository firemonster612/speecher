# Models on AMD Ryzen AI NPUs (XDNA 2): FastFlowLM's Parakeet engine, and
# Nemotron 3 Diarization with its matrix program, on AMD's HRX runtime, which needs nothing installed beside the
# kernel's own driver. All MIT or Apache 2.0. Only the files used are fetched, as
# the whole repository is 700 MB.
include(FetchContent)

set(flm_commit f44769b70eb0015ffda8d7da9d61c89c9c2ea253)
set(flm_dir "${CMAKE_BINARY_DIR}/_deps/fastflowlm")
set(flm_files
    "90a65373191a0da56d9e2cf4c55d84687698129a572ab20fba8423b1729aac8e flm-dev-kit/FLM_DLL/include/buffer.hpp"
    "52241f59fde2b10499b95d83247937645eff24caada587174954a29192904fcd flm-dev-kit/FLM_DLL/include/hrx_cpp/hrx_cpp.hpp"
    "970d2c3356050ace9175ebbdb93946fa4416fcd40a82f88aacbcabd75f85902d flm-dev-kit/FLM_DLL/include/models/parakeet_tdt/parakeet_tdt_npu.hpp"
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
    "685958ade7d0c0db26efbe69d5d43df90215680e13499f43baa2a539e26d21b1 src/lib/hrx/libparakeet_tdt_npu.so"
    "1e60c8d848102b7a2baad0a9236d51a0907cead076629590be456c5659d4212a src/xclbins/Parakeet-TDT-0.6B-v3-NPU2/block_fused.xclbin"
    "feb0125a7d30d68ce586ce221e2abd7a7db701d2fc97821066a3084e12e94825 src/xclbins/Parakeet-TDT-0.6B-v3-NPU2/dec_loop_v3.xclbin"
    "4b11dcc34346b7769f5b6a727aa0cd604c8a1dc7634bc487b4048231ad9a9392 src/xclbins/Cohere-Transcribe-2.0-Nano-NPU2/audio_gemm.xclbin"
    "95d96fdae3e10ccea85bffed21e72fbad098ab7a016c67129d2ba7d5d375825a THIRD_PARTY_NOTICES.txt"
)
# The model's small files; its weights are a download of the person's.
set(parakeet_commit 77208f6d44ce1f9bfa2462c52cfd6acaca773785)
set(parakeet_files
    "e747b85e1bdfd300c8b8ac63bac8dd5221f8fe9bc275b48d06c735fcd6971b6e config.json"
    "8346a93a3b987fa1dec57a78f045cd0817d21786589a5a096b41a57a446fd1d7 processor_config.json"
    "bd321b096832a3f270bd3b2a88823957920f1a5c5ada71114a26ea729d0cbe91 tokenizer.json"
)

function(speecher_fetch_pinned url dir)
  foreach(entry IN LISTS ARGN)
    string(REPLACE " " ";" entry "${entry}")
    list(GET entry 0 sha256)
    list(GET entry 1 path)
    file(DOWNLOAD "${url}/${path}" "${dir}/${path}" EXPECTED_HASH "SHA256=${sha256}" TLS_VERIFY ON)
  endforeach()
endfunction()
speecher_fetch_pinned("https://raw.githubusercontent.com/ROCm/FastFlowLM/${flm_commit}" "${flm_dir}" ${flm_files})
speecher_fetch_pinned("https://huggingface.co/FastFlowLM/Parakeet-TDT-0.6B-v3-NPU2/resolve/${parakeet_commit}"
  "${flm_dir}/parakeet-v3" ${parakeet_files})

FetchContent_Declare(hrx
  URL https://github.com/ROCm/FastFlow-SDK/releases/download/fastflow-sdk-v0.1.0.dev202611100004/fastflow-sdk-linux-x86_64.tar.zst
  URL_HASH SHA256=fce3f98af6ac8cabea3bb1da712b8ede8507d48f5585124bbf5436a7aa7e2c80
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
FetchContent_MakeAvailable(hrx)
# FastFlowLM names the kernel's header as libdrm installs it.
file(WRITE "${flm_dir}/include/libdrm/drm.h" "#include <drm/drm.h>\n")

# Beside libtranscribe, in the build tree and once installed.
set(npu_libraries "${CMAKE_BINARY_DIR}/libparakeet_tdt_npu.so" "${CMAKE_BINARY_DIR}/libhrx.so.0")
file(COPY_FILE "${flm_dir}/src/lib/hrx/libparakeet_tdt_npu.so" "${CMAKE_BINARY_DIR}/libparakeet_tdt_npu.so" ONLY_IF_DIFFERENT)
file(COPY_FILE "${hrx_SOURCE_DIR}/lib/libhrx.so.0.1.0" "${CMAKE_BINARY_DIR}/libhrx.so.0" ONLY_IF_DIFFERENT)
set(npu_data "${CMAKE_BINARY_DIR}/npu/parakeet-v3")
file(MAKE_DIRECTORY "${npu_data}")
foreach(path src/xclbins/Parakeet-TDT-0.6B-v3-NPU2/block_fused.xclbin src/xclbins/Parakeet-TDT-0.6B-v3-NPU2/dec_loop_v3.xclbin
    parakeet-v3/config.json parakeet-v3/processor_config.json parakeet-v3/tokenizer.json)
  get_filename_component(name "${path}" NAME)
  file(COPY_FILE "${flm_dir}/${path}" "${npu_data}/${name}" ONLY_IF_DIFFERENT)
endforeach()

set(npu_diarization "${CMAKE_BINARY_DIR}/npu/diarization")
file(MAKE_DIRECTORY "${npu_diarization}")
file(COPY_FILE "${flm_dir}/src/xclbins/Cohere-Transcribe-2.0-Nano-NPU2/audio_gemm.xclbin" "${npu_diarization}/matrix.xclbin"
  ONLY_IF_DIFFERENT)

find_package(OpenMP REQUIRED COMPONENTS CXX)
add_library(speecher-npu MODULE
  src/npu/AmdNpu.cpp src/npu/AmdNpu.h src/npu/AmdNpuDiarizer.cpp src/npu/Bfp16.h src/npu/Diarizer.h
  src/npu/NpuLock.h)
set_target_properties(speecher-npu PROPERTIES
  AUTOMOC OFF AUTORCC OFF AUTOUIC OFF
  LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
  BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN")
target_compile_definitions(speecher-npu PRIVATE FLM_USE_HRX=1)
# Every computer with this NPU has these, and only they load the module.
target_compile_options(speecher-npu PRIVATE -mavx512f -mavx512bw -mavx512vl -mavx512dq -mavx512bf16 -mfma)
target_include_directories(speecher-npu SYSTEM PRIVATE
  "${flm_dir}/flm-dev-kit/FLM_DLL/include" "${flm_dir}/flm-dev-kit/FLM_Xclbin" "${flm_dir}/include" "${hrx_SOURCE_DIR}/include" "${hrx_SOURCE_DIR}/include/hrx")
target_link_libraries(speecher-npu PRIVATE ${npu_libraries} ggml-base OpenMP::OpenMP_CXX)

install(TARGETS speecher-npu LIBRARY DESTINATION "${SPEECHER_LOCAL_SPEECH_INSTALL_DIR}")
install(PROGRAMS ${npu_libraries} DESTINATION "${SPEECHER_LOCAL_SPEECH_INSTALL_DIR}")
install(DIRECTORY "${CMAKE_BINARY_DIR}/npu/" DESTINATION "${CMAKE_INSTALL_DATADIR}/speecher/npu")
install(FILES "${flm_dir}/THIRD_PARTY_NOTICES.txt" DESTINATION "${CMAKE_INSTALL_DATADIR}/doc/speecher" RENAME npu-licenses.txt)
