set(SPEECHER_PROVIDER_SOURCES
  src/providers/StreamingRefinement.cpp
  src/providers/ProviderFailureClassification.cpp
  src/providers/ChatCompletionsRefiner.cpp
  src/providers/CustomEndpoints.cpp
  src/providers/EndpointSpeechTranscriber.cpp
  src/providers/UploadSpeechTranscriber.cpp
  src/providers/CloudSpeechRequest.cpp
  src/providers/GptLiveProtocol.cpp
  src/providers/EndpointTranscriptRefiner.cpp
  src/providers/LocalRunner.cpp
  src/providers/AnthropicApiRefiner.cpp
  src/providers/AnthropicAuthProvider.cpp
  src/providers/AnthropicTranscriptRefiner.cpp
  src/providers/ClaudeCodeRefiner.cpp
  src/providers/CodexCredentialStorage.cpp
  src/providers/NativeCredentialStorage.cpp
  src/providers/ClaudeCredentialStorage.cpp
  src/providers/ClaudeCredentials.cpp
  src/providers/ClaudeSpeechTranscriber.cpp
  src/providers/ClaudeVoiceClient.cpp
  src/providers/ClaudeVoiceProtocol.cpp
  src/providers/CliProxyCredentials.cpp
  src/providers/ProviderSignIn.cpp
  src/providers/SignInCheck.cpp
  src/providers/AudioPieces.cpp
  src/providers/CodexDictationClient.cpp
  src/providers/GeminiProvider.cpp
  src/providers/GeminiTurn.cpp
  src/providers/AstraPlanTranscriber.cpp
  src/providers/CodexAppServer.cpp
  src/providers/ChatGptAccount.cpp
  src/providers/ChatGptTurn.cpp
  src/providers/SignInExpiry.cpp
  src/providers/CodexSpeechTranscriber.cpp
  src/providers/LocalModelStore.cpp
  src/providers/OpenAiAuthProvider.cpp
  src/providers/OpenAiRefiner.cpp
  src/providers/ScreenCorrections.cpp
  src/providers/OpenAiTranscriptRefiner.cpp
  src/providers/TranscriptRefinementPrompt.cpp
)
if(SPEECHER_E2E_HOOKS)
  list(APPEND SPEECHER_PROVIDER_SOURCES src/providers/E2EProviders.cpp)
  add_compile_definitions(SPEECHER_E2E_HOOKS=1)
endif()

set(SPEECHER_PROVIDER_HEADERS
  src/providers/GptLiveSession.h
)

add_library(speecher_providers STATIC
  ${SPEECHER_PROVIDER_SOURCES}
  ${SPEECHER_PROVIDER_HEADERS}
)
target_include_directories(speecher_providers PUBLIC src)
target_link_libraries(speecher_providers PUBLIC speecher_workflow Qt6::Network)
if(APPLE)
  target_link_libraries(speecher_providers PRIVATE "-framework Security")
elseif(WIN32)
  target_link_libraries(speecher_providers PRIVATE Advapi32)
endif()
if(Qt6WebSockets_FOUND)
  target_compile_definitions(speecher_providers PUBLIC SPEECHER_WITH_QT_WEBSOCKETS=1)
  target_link_libraries(speecher_providers PUBLIC Qt6::WebSockets)
endif()
