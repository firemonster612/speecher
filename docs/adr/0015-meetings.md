# Meetings

Status: accepted, 2026-12-21. Amends
[0012](0012-settings-in-a-dialog-and-three-pages.md): Recordings becomes
Meetings, and Models sets the models meetings use. Amends
[0006](0006-local-models-and-custom-endpoints.md): more than one Local Model
may be loaded at once.

## Context

A Recording wrote a call to a file as `me` and `them`. Its page was mostly
settings, it said little while it ran, it could not tell the people on the
other side apart, and it had to be started by hand.

## Decision

**Meetings replaces Recordings** wherever people see it: the sidebar, the
wording and the CLI (`speecher meetings`). A Recording is still what the code
calls capturing one, and saved settings and History keep their keys, so
nothing needs migrating. The page opens on the meetings, newest first. Older
recordings are listed there as You and Them, and meetings stay in History.
The person names a meeting before, during or after it. Its files keep the
name they started with, so a path handed to an agent keeps working.

**Two passes.** One model writes while people talk; another goes over the
whole call afterwards and replaces the words. Speaker names, corrections and
the file's path stay, and a file the person edited is left alone. The second
pass runs at low priority and waits for dictation and for another meeting.
It can be turned off.

**Local by default.** Both passes start on this computer, whatever dictation
uses, and each can be changed on its own, to a cloud model too. Start asks
for a model that isn't downloaded; it never uses the cloud in its place. The
defaults follow the Spoken language: Parakeet 0.6B during the call for
English and Parakeet v3 for its 25 languages and Automatic, then Cohere
Transcribe 2, with others only for languages those don't take. On Automatic
both detect among their own languages only.

**Models is the only place that sets a model.** A speech model's button
reads "Use for…" once it can run, and offers Dictation, Meetings during the call and Meetings
after the call. Meetings says which models will run and whether audio leaves
the computer, and links there.

**Who is speaking is always worked out on this computer.** Nemotron 3
Diarization runs in transcribe.cpp, on the call's audio, and the microphone
is You. Utterances are cut where the speaker changes, so this works with any
speech service. A room with one microphone runs it on the microphone. There
is no setting that sends this to a service. The words never wait more than 6
seconds for it. A computer that falls 30 seconds behind skips to now and goes
on, lines meanwhile are the only other person's or `Someone`, and the pass
after the call names the speakers, unless it is off.

**Cleaning up the transcript is an option, off until turned on**, since most
people's cleanup service is in the cloud and gets the whole call. It runs
after the second pass, with a prompt of its own: it is told the lines are a
record and never a request, and gets them a few thousand characters at a time,
numbered, with who said each. Every line keeps its speaker and its time. A line
that comes back as something else than its own words cleaned up is left as it
was. The words as spoken stay in History, a switch away. The Meeting writing
profile holds its level, tone, language and service, and only the rules that
make sense for a conversation. Its level is its own, not the default that
dictation follows. A person can pick another profile for meetings. Quick
cleanup can't do this: it rewrites one person's sentence and knows no lines.

**A short word is kept, and named when the model named it at all.** Measured on
seven recorded AMI meetings of four people, 342 lines were said with nobody
else around: 295 of the 297 the model heard for 0.2 s or more had the right
name, and so did 17 of the 21 it heard for less, which had none before. In
13 of the other 24 the model leans to one person without being sure, always
the right one, so a lean of at least twice anyone else's names them too
(`FaintTurns`). What is left is `Someone`, not one more person, and a press on
one names that line. Whoever spoke before had said only 20 of the 45 that had
no name, so that is no guess to make.

**After the call, each word goes to whoever said it.** The second pass writes
a whole utterance and gives each word to who spoke most around it, so a
"yeah" in the middle of a sentence is its speaker's. On 35 minutes of the
same meetings, Parakeet v3 wrote only 71 of the 173 quick replies said over
someone. 53 of the 71 now go to the right person, against 28 when an
utterance was cut where a longer turn began, and 23.8% of all words are wrong
or someone else's, against 26.5%. With Cohere Transcribe 2 that is 20.0%
against 23.3%. A model that doesn't time its words hears one speaker's part
at a time, as before. Parakeet v3 can also stop writing where the speaker
changes. Someone who speaks for a second without a word written is heard
again by themselves: 16 times in those 35 minutes, for 68 more words and
23.4% wrong. With Cohere that is 12 times, and 21.9% wrong against 22.2%. It
is heard again once, and only what lies in the stretch counts. What the pass
hears nothing in for a second or more keeps the words from the call.

**Voices tell more than eight people apart.** Nemotron has eight labels. Past
them it gives someone new another person's label, scraps of several, or none.
So once seven labels are in use, what someone says between two pauses is also
compared with the voices heard in the call so far, by the embeddings below,
kept only in memory: one unlike its label's is someone else, known or new.
Before that the labels are better. In seven AMI meetings of four people, the
labels put 87.4% of the words with the right person and found four people
each time. Comparing voices from the start put 74.8% there and found up to
18. With more people it was measured on read speech. Taking turns, 42 lines
from 14 people, clean, through a phone codec and with noise: 41, 36 and 37
lines went to the right person, against 20, 23 and 23 by the labels alone.
With short replies and people cutting in, 70 lines from 14 people went 45, 36
and 46 right, against 31, 33 and 32: two people without a pause between them
are heard as one voice. DiariZen's weights are for research only, and
pyannote's Community-1 needs the finished recording.

**Voices are remembered** for people the person named or confirmed, as
embeddings encrypted on this computer, each with the model that made it. A
sure match is named; a likely one is a question until it is answered. Every
meeting someone is in makes their voice better known: one the person
confirmed always, and one Speecher only recognized while it is at least 0.65
from the confirmed ones and 0.20 closer than to anyone else. A recognized one
is never what another is compared with for that, so a wrong guess can't
spread, and taking a name back takes back what rested on it. All of what
someone says counts, up to a minute. In 13 AMI meetings of 20 people, each
known from one meeting, 10 seconds of speech named 97 in 100 in another and
20 seconds everyone, with nobody named wrongly. In a call their voice is
compared after 5, 10, 20 and 40 seconds of speech. The model is 3D-Speaker's
CAM++, on the processor. A stranger never came closer than 0.58 there, nor
than 0.53 among 26 people heard through call codecs and noise, so 0.60 names
someone and 0.48 asks. The key is in the keyring with the API keys. What a
meeting taught stays when the meeting is deleted. A person can be forgotten,
and the whole feature turned off.

**The files can be read while they are written.** The transcript takes each
line as it ends. The audio is one stereo file, You on the left and the call
on the right, as AAC in ADTS (`.aac`), which has no index to write at the
end. M4A cannot be opened until it is finished, and is lost in a crash.
Qt's backend has no Opus encoder, and buffers a file it opens itself by
256 KB, so Speecher hands it an unbuffered file of its own.

**Calls are noticed by which app holds the microphone**, never by listening.
Each app is Ask, Record by itself or Ignore, and starts on Ask.

**Left out:** the notice about telling people they are recorded, summaries,
notes, and titles taken from a calendar.

## Consequences

- `me` and `them` in a transcript become `me` and names. Scripts that look
  for `them:` need updating.
- Keeping the audio is now on unless the person turned it off.
- Dictation and a meeting may use different Local Models at the same time,
  which takes the memory of both.
- NPUs are reached differently on each system and vendor, and transcribe.cpp
  uses none of them, so each needs a module of its own, on Linux, macOS and
  Windows. AMD's and Intel's, on Linux and Windows, come first. The NPU is a
  helper of the CPU in transcribe.cpp, as BLAS is: it takes the large products
  with a model's weights, on AMD's by FastFlowLM's matrix program, and the CPU
  does the rest. So every Local Model can use it from the file that is already
  there, live words and word times too. FastFlowLM's own engines were the other
  way: each runs one model, from a second download, without live words, and
  none of them runs Parakeet 0.6B. With the number format of AMD's NPU imitated
  on the CPU, over a few lines of a meeting, Parakeet 0.6B, both Cohere
  Transcribe 2, Whisper Turbo and Qwen3-ASR wrote the same words as without it,
  and Parakeet v3 and Nemotron all but one or two. The weights are in memory
  twice.
- Diarization has its network written out for the NPU, with attention on the
  processor. Automatic uses the NPU before a graphics card here, unlike for
  speech: on the same laptop in power saver, the graphics chip fell 30
  seconds behind a video call within three minutes. Measured on a Ryzen AI
  laptop at a call's pace, on battery and in power saver, diarization and
  speech together on the NPU took about one processor core and stayed within
  0.8 s of the call, and under 0.3% of the speech went to someone else than
  on the processor. The speech there was FastFlowLM's Parakeet v3.
- Intel's NPUs, of Core Ultra processors, take whole networks, compiled by
  OpenVINO. So all of the diarization network runs there, attention too, built
  in code from the model's file: ggml's own OpenVINO backend is made for
  language models that write. The NPU needs fixed shapes, so the network has
  two sizes, for a live call and for afterwards, and rows that aren't there yet
  are masked. The compiler is the one in the NPU's driver, which keeps what it
  compiled. OpenVINO's own would add 100 MB on Windows. OpenVINO comes from its
  Python package, as Intel's archives have a license that isn't open source.
  Checked on OpenVINO's CPU device only, not on an Intel NPU: over parts of four
  AMI meetings, with the same weights, under 0.01% of the speech went to someone
  else than in transcribe.cpp.
- On a Mac only diarization runs on the NPU, Apple's Neural Engine. Core ML
  gives it whole models and no single products, so nothing helps the CPU
  there, and each model needs a conversion of its own: 199 MB more for
  diarization, whose Core ML model has one size, 685 rows, for both during and
  after a call. transcribe.cpp still keeps the speakers and reads the sound,
  from the file every computer has. Speech stays on the graphics card. A Mac
  with no Neural Engine, as Core ML tells, sees and downloads none of it.
  Checked on Core ML's CPU only, not on a Neural Engine.
