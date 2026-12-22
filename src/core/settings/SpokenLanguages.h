#pragma once

#include "core/AppSettings.h"

#include <QString>
#include <QStringList>

namespace speecher {

// The Spoken Languages the first speech service, or its Local Model,
// listens for, as language codes in no particular order, with
// kAutomaticSpokenLanguage among them where it detects the language itself.
// docs/research/0007-speech-languages.md has where each list comes from.
// Empty for a service with no list, such as the test stub, which takes any.
QStringList spokenLanguages(const SpeechSettings &speech);

// The language code a speech request names, or empty for Automatic, which
// names none.
QString requestedSpokenLanguage(const QString &language);

bool quickCleanupSupportsSpokenLanguage(QStringView language);

// Whether the first service, or its Local Model, listens for the
// stored Spoken Language, by its own list. A service with no list, or a
// Local Model not in the catalog, takes any.
bool listensForSpokenLanguage(const SpeechSettings &speech);

// Empty while the first service listens for the stored Spoken Language;
// otherwise the sentence that says it does not, naming the language in
// English and the service by serviceLabel, or a Local Model by its own name.
// Speecher never switches the language itself.
QString spokenLanguageProblem(const SpeechSettings &speech, const QString &serviceLabel);

// speech as providerId runs it once the walk reaches it, providerId first
// in its order: the first service keeps the Spoken Language, and a later one
// gets its own. A later one with none chosen listens for the Spoken Language
// where it can, otherwise, while that is Automatic, for English where it
// can; otherwise it keeps the Spoken Language, which
// listensForSpokenLanguage() then turns down.
SpeechSettings chainSpeechSettings(const SpeechSettings &speech, const QString &providerId);

// speech, listening for English where its first service can't take Automatic.
SpeechSettings withEnglishForAutomatic(const SpeechSettings &speech);

// Every code some service or Local Model lists, and kAutomaticSpokenLanguage,
// sorted: what `--language` accepts.
QStringList knownSpokenLanguages();
bool isKnownSpokenLanguage(const QString &language);

} // namespace speecher
