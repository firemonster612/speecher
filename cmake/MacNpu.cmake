# Telling speakers apart on Apple's Neural Engine: Nemotron 3 Diarization as a
# Core ML model. Its weights are a download (neuralEngineModel()), and the rest
# of it, 2 MB, is in the program.
set(coreml_url https://huggingface.co/smdesai/Nemotron-3-Diarization-CoreML/resolve/391be0a7229c907aa65ee1c78d3d4b794d067ac8)
set(coreml_dir "${CMAKE_BINARY_DIR}/_deps/nemotron-diarization-coreml")
set(coreml_model offline/models/encoder_head_fp16_bc1s.mlmodelc)
speecher_fetch_pinned("${coreml_url}" "${coreml_dir}"
  "8723b449868111ad51cab201a5464b505d1c05d1f148dd04d388849029289acd ${coreml_model}/analytics/coremldata.bin"
  "90bb53a183730cfb92bd293d7b63b23cf8242c2712089286c9040cfb14ad36b2 ${coreml_model}/coremldata.bin"
  "c0e919722c29c7b94231e3eb22898d1d170df6a63e4c9a147a2ec09b583ad78c ${coreml_model}/metadata.json"
  "b2d37e02762db80eb1689d165257ef33f5837c0bfca43a168b10014f17a2c8b2 ${coreml_model}/model.mil"
  "be21b29b1c69af5b4a4e60a6bd7bc933eec374e52be29d1ebb9e6a17a6588491 LICENSE"
  "559b8a17cf855f1eb7981dfd52b0cdc99f10290bf86930027d44fa48b18a38da NOTICE"
)
set(coreml_graph "${coreml_dir}/${coreml_model}")
qt_add_resources(speecher_providers neural_engine_model
  PREFIX "/neuralengine"
  BASE "${coreml_graph}"
  FILES
    "${coreml_graph}/analytics/coremldata.bin"
    "${coreml_graph}/coremldata.bin"
    "${coreml_graph}/metadata.json"
    "${coreml_graph}/model.mil"
)
file(READ "${coreml_dir}/LICENSE" coreml_license)
file(READ "${coreml_dir}/NOTICE" coreml_notice)
file(APPEND "${SPEECHER_LOCAL_SPEECH_NOTICES}"
  "\n\n# Nemotron 3 Diarization for Core ML\n\n${coreml_notice}\n\n${coreml_license}")

target_sources(speecher_providers PRIVATE src/providers/MacNpu.mm)
set_source_files_properties(src/providers/MacNpu.mm PROPERTIES COMPILE_OPTIONS -fobjc-arc)
target_link_libraries(speecher_providers PRIVATE ggml "-framework Accelerate" "-framework CoreML")
