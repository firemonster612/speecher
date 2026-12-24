set(SPEECHER_WORKFLOW_SOURCES
  src/core/history/HistoryAudioWriter.cpp
  src/dictation/DictationSession.cpp
  src/dictation/DictationSessionEnding.cpp
  src/dictation/DictationPorts.cpp
  src/dictation/DictationRefinement.cpp
  src/dictation/DictationSpeech.cpp
  src/dictation/EditReview.cpp
  src/dictation/ScreenshotContext.cpp
  src/dictation/SessionDelivery.cpp
  src/dictation/SessionReceipt.cpp
  src/dictation/SessionRecording.cpp
  src/dictation/SessionSound.cpp
  src/dictation/SessionTarget.cpp
  src/dictation/TranscriptPipeline.cpp
  src/providers/PreparationRunner.cpp
  src/providers/ProviderRegistry.cpp
  src/providers/RefinementChain.cpp
  src/providers/SpeechAttempts.cpp
  src/providers/SpeechChain.cpp
  src/providers/SpeakerTracker.h
  src/providers/SpeechStream.cpp
  src/providers/VoicePrinter.h
)

set(SPEECHER_WORKFLOW_HEADERS
  src/providers/SpeechTranscriber.h
  src/providers/TranscriptRefiner.h
)

add_library(speecher_workflow STATIC
  ${SPEECHER_WORKFLOW_SOURCES}
  ${SPEECHER_WORKFLOW_HEADERS}
)
target_include_directories(speecher_workflow PUBLIC src)
# Multimedia for History's audio, which a dictation writes as it hears it.
target_link_libraries(speecher_workflow PUBLIC speecher_domain Qt6::Multimedia)
