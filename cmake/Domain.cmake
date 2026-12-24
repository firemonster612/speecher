set(SPEECHER_DOMAIN_SOURCES
  src/core/BindingProcessor.cpp
  src/core/bindings/BindingMatcher.cpp
  src/core/bindings/NoBindDirectiveParser.cpp
  src/core/CleanupModelCatalog.cpp
  src/core/CliToolDiscovery.cpp
  src/core/ColorSchemes.cpp
  src/core/DictationRecord.cpp
  src/core/InsightsExport.cpp
  src/core/history/HistoryAudioFile.cpp
  src/core/history/HistoryEntry.cpp
  src/core/history/HistoryImport.cpp
  src/core/history/HistoryPolicy.cpp
  src/core/history/HistoryRecordings.cpp
  src/core/history/HistorySearchIndex.cpp
  src/core/history/HistorySql.cpp
  src/core/history/HistoryStore.cpp
  src/core/history/HistoryUnfinished.cpp
  src/core/history/NamesSaid.cpp
  src/core/InsightsSummary.cpp
  src/core/LearnedCorrection.cpp
  src/core/EndpointSettings.cpp
  src/core/LocalModelCatalog.cpp
  src/core/ProviderChain.cpp
  src/core/ServiceOrder.cpp
  src/core/ProviderTable.cpp
  src/core/CloudSpeechServices.cpp
  src/core/OutputFormat.cpp
  src/core/DeliverySteps.cpp
  src/core/ProviderAttemptIssueText.cpp
  src/core/ProviderReadiness.cpp
  src/core/ProviderRatings.cpp
  src/core/QuickCleanupUse.cpp
  src/core/RefinementRules.cpp
  src/core/ReleaseNotes.cpp
  src/core/SeenApps.cpp
  src/core/SettingsStore.cpp
  src/core/ShortcutBinding.cpp
  src/core/settings/CleanupLevelMigration.cpp
  src/core/settings/CorrectionSettingsCodec.cpp
  src/core/settings/AppsMigration.cpp
  src/core/settings/AppsSettingsCodec.cpp
  src/core/settings/ServiceOrderMigration.cpp
  src/core/settings/ServiceOrderSettingsCodec.cpp
  src/core/settings/SettingsCodecs.cpp
  src/core/settings/SettingsFields.cpp
  src/core/settings/RulesMigration.cpp
  src/core/settings/SettingsFile.cpp
  src/core/settings/SpokenLanguages.cpp
  src/core/settings/VocabularyMigration.cpp
  src/core/settings/VocabularySettingsCodec.cpp
  src/core/CallVoices.cpp
  src/core/SpeakerTurns.cpp
  src/core/SecretStore.cpp
  src/core/TranscriptState.cpp
  src/core/Target.cpp
  src/core/Apps.cpp
  src/core/CallApps.cpp
  src/core/VocabularyLimit.cpp
  src/core/Vocabulary.cpp
  src/core/VocabularyEdits.cpp
  src/core/VocabularyScope.cpp
  src/core/VoicePrint.cpp
  src/core/WordPreview.cpp
  src/core/AppEdits.cpp
  src/core/WritingProfileEdits.cpp
  src/dictation/DictationPlan.cpp
  src/dictation/DictationTypes.cpp
  src/dictation/PopupPresentation.cpp
  src/dictation/SelectionEditPresentation.cpp
  src/recording/SystemAudioPresentation.cpp
)

add_library(speecher_domain STATIC
  ${SPEECHER_DOMAIN_SOURCES}
)
if(APPLE)
  target_sources(speecher_domain PRIVATE src/core/NeuralEngine.mm)
  target_link_libraries(speecher_domain PRIVATE "-framework CoreML")
endif()
file(GLOB SPEECHER_RELEASE_NOTES CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/docs/releases/[0-9]*.md"
)
qt_add_resources(speecher_domain release_notes
  PREFIX "/releases"
  BASE "${CMAKE_CURRENT_SOURCE_DIR}/docs/releases"
  FILES ${SPEECHER_RELEASE_NOTES}
)
qt_add_resources(speecher_domain release_history
  PREFIX "/releases"
  BASE "${SPEECHER_RELEASE_HISTORY_DIR}"
  FILES "${SPEECHER_RELEASE_HISTORY_DIR}/history.log"
)
target_include_directories(speecher_domain PUBLIC src)
# Gui for QKeySequence, which ShortcutBinding carries for key combinations.
target_link_libraries(speecher_domain PUBLIC Qt6::Core Qt6::Gui Qt6::Sql)
