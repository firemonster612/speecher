#pragma once

#include <QString>

namespace speecher {

struct RecordingStatus;
struct RecordingStreamStatus;

// "12:03", or "1:02:03" past an hour: how long a recording has run, as the
// tray says it.
QString recordingElapsedText(qint64 elapsedMs);
// The tray's recording item: "Start recording", "Cancel recording" while one
// connects, or while one runs "Stop recording (12:03)".
QString trayRecordingActionText(bool starting, bool recording, qint64 elapsedMs);

// Who a recording's lines name: the microphone's speaker, and system audio's,
// everyone else on the call.
QString recordingMicrophoneSpeaker();
QString recordingSystemAudioSpeaker();
// Everyone one microphone hears, until they are told apart.
QString recordingRoomSpeaker();
// One of the people on the call told apart, from 1, until they have a name.
QString recordingSpeakerName(int speaker);
// Whoever said a word that could be any of them.
QString recordingUnsureSpeaker();
// The number in such a name; 0 for any other.
int recordingSpeakerNumber(const QString &name);
// The microphone's line when a dictation takes it during a recording.
QString recordingDictatingText();


// What `meetings status` prints: the file, how long it has run, each stream
// and the echo cancellation warning.
QString recordingStatusText(const RecordingStatus &status);
// What went wrong with a stream, a line each, for stderr: why it stopped or
// reconnects, and audio it lost. Empty when nothing did.
QString recordingStreamProblemText(const RecordingStreamStatus &stream);
// The lines the file is missing and why, for stderr. Empty when it has them
// all.
QString recordingWriteProblemText(const RecordingStatus &status);
// A line of `status --watch`: the dictation state, or while recording its
// duration, each stream that is not recording and whether echo cancellation
// is off, after the dictation state unless that is idle.
QString statusWatchText(const QString &dictationState, const RecordingStatus &recording);

QString notRecordingText();
QString alreadyRecordingText(const QString &path);
// Why nothing can record: no model was chosen for meetings, or the one that was
// doesn't send text as it hears.
QString recordingNoServiceText();
// Why a start stopped while it was connecting ended without a recording.
QString recordingCancelledText();
QString recordingAlreadyStartedText();
QString recordingStreamEndedText();
// A stream's problem once an utterance was not transcribed, for reason.
QString recordingUtteranceFailedText(const QString &reason);
QString recordingStopTimedOutText();
QString recordingFileError(const QString &path, const QString &reason);
// Why a Recording runs without echo cancellation, for `meetings start` and
// `meetings status`: a build without webrtc-audio-processing, one whose
// audio processing failed to start with error, or system audio that stopped.
QString echoCancellationNotBuiltText();
QString echoCancellationFailedText(int error);
QString echoCancellationWithoutSystemAudioText();
// Why system audio could not be recorded on macOS while Screen & System Audio
// Recording is off for Speecher, and where to turn it on.
QString systemAudioPermissionText();

} // namespace speecher
