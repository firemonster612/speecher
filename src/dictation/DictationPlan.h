#pragma once

// The one resolver for a run: what a Dictation Session, a Transcribe batch or
// a headless run writes with, settled layer by layer (Defaults → App Type →
// App → Writing Profile → this run), with where each value came from.

#include "core/AppSettings.h"
#include "core/Apps.h"
#include "core/Target.h"
#include "dictation/RunOverrides.h"

#include <QHash>
#include <QString>
#include <QStringList>

#include <functional>

namespace speecher {

struct DictationPlan {
    // The Target's App Type, Writing Profile and Pasting choice before the
    // run's own.
    AppResolution app;
    // The Writing Profile the run writes with, its id even when no saved
    // profile holds it, with the run's tone and cleanup level over its own;
    // a run's level drops the profile's switches for built-in rules.
    WritingProfileSettings profile;
    // The saved settings with every layer applied: the speech and refinement
    // Service Orders as the run walks them (refinement's chain empty when it
    // does not refine), the Spoken Language, the refinement style for the
    // profile's cleanup level, the output format, the vocabulary the run
    // keeps and speech.vocabulary, the terms the speech request carries.
    AppSettings settings;
    // The words are read from the lips: RunOverrides::silent.
    bool silent = false;
    // The run's own terms, which lead the saved ones.
    QStringList addedVocabulary;
    // Where each value came from, by field: writingProfile, pasting (the
    // steps), pasteKeys, outputFormat, speech, refinement, spokenLanguage, cleanup, tone,
    // outputLanguage, rules, vocabulary. A source is "run",
    // "profile:<id>", an App's id ("app:<uuid>"), "builtin" (the catalog's
    // profile for a known app), "type:<App Type id>" or "default" (the
    // field's own page: Other apps for the profile, the Pasting page's steps,
    // the usual paste keys).
    QHash<QString, QString> sources;
};

// Whether this build offers a speech service. A Writing Profile's first
// speech service it lacks is passed over; null offers every one.
using OffersSpeech = std::function<bool(const QString &service)>;

// The plan for a run into target with these overrides. A Writing Profile's
// first services lead its Service Orders; its speech service is passed over
// when it can't listen for the run's Spoken Language or isn't offered. A run
// naming a service leads with it, keeping the profile's choice for it when
// the profile leads with the same service. With Clean up my words off nothing
// refines unless the run names a service.
DictationPlan planDictation(const AppSettings &settings,
                            const Target &target,
                            const RunOverrides &overrides,
                            const OffersSpeech &offersSpeech = {});

// The plan of an edit to a selection for a follow-up to it, spoken or silent
// as run says; the rest stays as the edit had it.
DictationPlan planFollowUp(DictationPlan edit, const AppSettings &settings, const Target &target, const RunOverrides &run,
                           const OffersSpeech &offersSpeech);

// The plan for refining into no app with a Writing Profile because the person
// asked: with Clean up my words off, with what a dictation would refine with if
// it were on.
DictationPlan planRefinement(const AppSettings &settings, const QString &writingProfile);

// Whether a speech service, with what an entry asks of it, sends final text
// as it hears (SpeechTranscriber::streamsFinalText), as a Recording needs.
using StreamsFinalText = std::function<bool(const QString &service, const SpeechSettings &speech)>;

// The Writing Profile a Recording writes with: the one chosen for meetings, else
// Meeting.
QString recordingWritingProfile(const AppSettings &settings);

// What writes while a Recording runs, and what goes over the whole call once it
// ends, none where that is off or no Local Model for it takes the Spoken
// Language. Both are on this computer unless the person chose otherwise,
// whatever dictation uses.
ServiceChoice recordingChoice(const AppSettings &settings);
std::optional<ServiceChoice> secondPassChoice(const AppSettings &settings);

// What a Recording runs with: the saved settings, with the vocabulary that
// applies to its Writing Profile (recordingWritingProfile) and no app, led by
// addedVocabulary, and recordingChoice() as its one speech service. Nothing
// stands in for it: a call isn't sent to a service nobody chose for calls. The
// order is empty where it can't stream final text, and the recording can't run.
AppSettings planRecording(const AppSettings &settings, const QStringList &addedVocabulary,
                          const StreamsFinalText &streamsFinalText);
// The same for the pass that goes over it, with secondPassChoice() or, for one
// kept onThisComputer, the Local Model it would be. The order is empty where
// there is none.
AppSettings planSecondPass(const AppSettings &settings, bool onThisComputer);

} // namespace speecher
