// The Meetings page's wording: what the Recording singleton carries, in
// words. Core's own messages (a
// refusal, a failed start, echo and write problems) come through as they are.
.pragma library
.import Speecher.Wording 1.0 as Wording

var text = {
    name: "Name",
    namePlaceholder: "Weekly sync",
    start: "Start",
    startCall: "Start meeting recording",
    nameIt: "Name this meeting",
    stop: "Stop",
    pause: "Pause",
    resume: "Resume",
    paused: "Paused",
    nothingHeard: "Nothing is being heard.",
    places: [{ id: "call", label: "On a call" }, { id: "room", label: "In the room" }],
    open: "Open",
    connecting: "Connecting…",
    finishing: "Finishing…",
    saved: "Saved",
    minuteAgo: "A minute ago",
    now: "Now",
    nameSpeaker: "Say who this is",
    theirName: "Their name",
    samePerson: "Same person as",
    namesSaid: "Names said in this meeting",
    onlyThisLine: "Only this line was said by",
    yes: "Yes",
    no: "No",
    rememberVoice: "Remember this voice",
    forget: "Forget",
    notNamed: "Couldn't change the name in the transcript file.",
    keepWords: "Keep this one",
    useThisComputer: "Use this computer",
    tryAgain: "Try again",
    finishIt: "Finish it",
    keepRecording: "Keep recording",
    recording: "Recording",
    openSpeech: "Open Models",
    openMicrophone: "Open Audio",
    cancel: "Cancel",
    models: "Models",
    editProfile: "Edit profile",
    transcript: "Transcript, as it's written",
    jumpToLatest: "Jump to latest",
    openTranscript: "Open transcript",
    subtitleMicOnly: "Record a call to a transcript file from your microphone, as me.",
    settings: "Meeting settings",
    back: "All meetings",
    yours: "Your meetings",
    search: "Search what was said",
    clearSearch: "Clear search",
    none: "Meetings you record show here.",
    noMatch: "No meeting matches.",
    copyPath: "Copy path",
    pathCopied: "Path copied",
    nextRecording: "For the next meeting.",
    callAudioStopped: "Call audio stopped"
}

// "Slack huddle is on", where the name's label stands.
function callOn(name) { return name + " is on" }

// The streams' states, as each row says it.
var streamStates = {
    recording: "Recording",
    paused: "Paused while you dictate",
    reconnecting: "Reconnecting…",
    stopped: "Stopped"
}

// Where the second pass over a finished meeting is.
function passRuns(model) { return "Going over the call again with " + model + ". You can read and copy it now. Fixed words replace these when it's done." }
function passAt(percent) { return "Going over it again, " + percent }
function passNeeds(model, size) { return model + " goes over this call once it's downloaded, " + size + "." }
var cleaning = "Cleaning up the transcript. You can read and copy it now."
function cleaningFailed(problem) { return "The transcript wasn't cleaned up: " + problem.replace(/\.$/, "") + "." }
// Clean up the transcript's help: what it does, and who reads the call for it.
function cleanUpHelp(help, service) { return help + " " + (service ? service + " gets the whole transcript." : "No cleanup service is set up yet.") }
function passFailed(model, problem) { return model + " couldn't go over this call: " + problem.replace(/\.$/, "") + ". The transcript from the call is still here." }

// The meeting Speecher closed during, and what there is of it.
function closedDuring(title) { return title ? "Speecher closed during “" + title + "”" : "Speecher closed during a meeting" }
function savedUpTo(meeting) {
    return (meeting.hasAudio ? "The transcript and audio are" : "The transcript is") + " saved up to "
        + Wording.Words.clock(meeting.durationMs || 0) + "."
}

// Someone told apart, or the call as one, whom nobody has named.
function unnamed(speaker) { return speaker in Wording.Words.sides || speaker === Wording.Words.someone || /^Speaker \d+$/.test(speaker) }
function whoIs(speaker) { return unnamed(speaker) ? "Who is " + (/^Speaker/.test(speaker) ? speaker : "this") + "?" : speaker }

// The button that asks who somebody unnamed is.
function nameThem(speaker) { return "Name " + (speaker in Wording.Words.sides ? "them" : speaker) }
function isThis(guess) { return "Is this " + guess + "?" }

// When a person whose voice is remembered was last heard, on day.
function lastHeard(person, day) {
    day = day.replace(/^(Today|Yesterday)$/, name => name.toLowerCase())
    return (person.learned ? "Last heard " : "Speecher hasn't heard enough of them yet. Named ")
        + (person.meeting ? "in " + person.meeting + ", " + day : day)
}

// A stream's state, with what it lost or why it stopped.
function streamState(stream) {
    let words = streamStates[stream.state] || stream.state
    if (stream.lostAudioMs > 0) words += ", lost " + Wording.Words.clock(stream.lostAudioMs)
    if (stream.state === "stopped" && stream.problem) words += ": " + stream.problem
    return words
}

// "12 lines couldn't be written: disk full"
function writeProblem(count, error) {
    return (count === 1 ? "1 line couldn't be written" : count + " lines couldn't be written") + (error ? ": " + error : "")
}

// The line under a running recording's status: what it started with, which
// changes below leave alone. "Written by Parakeet 0.6B on this computer. Stops
// after 30 minutes of silence."
function runningSummary(running, model, here) {
    const stop = running.autoStopMinutes > 0
        ? " Stops after " + (running.autoStopMinutes === 60 ? "an hour" : running.autoStopMinutes + " minutes") + " of silence."
        : ""
    return "Written by " + model + (here ? " on this computer." : ".") + stop
}

// Stop after silence's help, with what counts as speaking and where that's
// set, which the page makes a link: "… Sound louder than Quiet below, now
// 4%, in Settings › Audio, counts as speaking."
function autoStopHelp(help, threshold) {
    return help + " Sound louder than Quiet below, now " + threshold + ", in Settings › Audio, counts as speaking."
}

// A folder with the home folder as ~.
function shortPath(path, home) {
    return home && path.indexOf(home) === 0 ? "~" + path.slice(home.length) : path
}
