# Silent Dictation reads lips on this computer

Status: accepted, 2026-12-23. Amends
[0006](0006-local-models-and-custom-endpoints.md): one Local Model is
Speecher's own code on ggml rather than transcribe.cpp's.

## Context

People want to dictate where they can't talk. A camera sees their lips, and a
network can read words from them. The words could become sound first and go
through the speech services, or be read straight into text.

## Decision

**Lips become text, not sound.** Making speech from video and then recognizing
it makes mistakes twice, and the second model never sees the lips. What is
worth keeping of the dictation pipeline starts at the Raw Transcript: cleanup,
vocabulary, replacements, pasting, History. So the camera is an `AudioInput`
whose chunks are crops of the mouth and face, the model is a Local Model, and
the Dictation Session between them is the same one.

**FLARE Large reads them** (Zhang et al., NeurIPS 2026, MIT), with MediaPipe's
face mesh (Apache 2.0) finding the mouth. On 68 phrases of 9 people in public
domain videos, 494 seconds in all, it got 14.4% of the words wrong before any
cleanup. A plain face detector in the mesh's place made that 24.2%. Auto-AVSR,
which most lip-reading apps use, is for research only. Speechless, a Mac app,
uses FLARE too, through Python and PyTorch; its way of cropping and cutting
phrases is where ours began. On nine whole videos through the live path, 7
minutes and 1,076 words, 12.3% are wrong; Parakeet Unified, with the sound, got
1.5% wrong. Many sounds look alike, so lips won't reach that. Light decides the
rest: the same videos made dim and grainy went to 39.7%, and to 26.2% once a
dim crop is smoothed and brought to the brightness the network was trained on,
which leaves crops in good light alone. Training took that to 21.7%. The
network was trained on people speaking aloud, so mouthing without any voice may
read worse than these numbers, which nobody has measured.

**Its encoder is trained on for poor cameras.** For 25 minutes on a GeForce RTX
3060, it learned to make of a spoiled crop what the original makes of the clean
one: darker, blurred, noisy, lit from one side, blocky, or with pictures
missing. That needs no transcripts, and a quarter of the crops stayed clean so
that good light wouldn't suffer. The crops are from about 140 public domain
videos, none of them the nine tested on. The words wrong, through the live path:

| | FLARE's weights | Trained on |
|---|---|---|
| Good light | 12.5% | 12.3% |
| Dim and grainy | 26.2% | 21.7% |
| Soft, with the lips' motion blurred | 13.3% | 12.7% |
| Lit from one side, and darker | 13.2% | 12.8% |

All of it is simulated from the same nine videos; nobody has measured real
webcams in poor light.

**What cleanup fixes depends on its model**, more than on anything we could
tell it. All of this was measured with FLARE's own weights, where the test
harness got 12.5% and 26.6% wrong before cleanup. Haiku 5.5 left 11.2% wrong in
good light and 26.1% in poor light; Sonnet 5.6 left 8.0% and 23.8%. Some of
these are well-known speeches, which a model may know. So the prompt says
nothing about lips, and the reader hands over one text. These were tried and
left out:

| | Good light | Poor light |
|---|---|---|
| Which sounds look alike, in the cleanup prompt | 13.7% and 19.2%, from 14.1% on the 68 phrases | |
| The reader's top 8 guesses at each phrase, to Haiku 5.5 | 10.5%, from 11.2% | 24.4%, from 26.1% |
| The same, to Sonnet 5.6 | 8.2%, from 8.0% | 23.4%, from 23.8% |
| Names in the videos and 100 others favored while reading, gently | 12.3% | 26.4% |
| The same, twice as strongly | 12.7% | 25.8% |
| The same, four times as strongly | 62.0% | 38.1% |
| The picture and its mirror image read together, for twice the work | 12.8% | 25.7% |
| SmolLM2 360M choosing among the top 10 guesses, before cleanup | 11.8% | 24.7% |

Ten words are about one point, so most of these are noise. The last is the one
that may help without cleanup, for another model to download and run after the
stop; always choosing the best of the ten would only get to 9.9% and 22.6%.

**It runs on ggml**, which Speecher ships already, in `src/lips`. That gives it
every graphics card and NPU the speech models have, by the same Runs on
setting, and no second runtime. ONNX Runtime would have been less code, with
neither. A 6 second phrase, in seconds, all of it and then what is left to do
once the person stops:

| | All | After the stop |
|---|---|---|
| Ryzen AI 5 340, NPU | 1.9 | 0.6 |
| Ryzen AI 5 340, Radeon 840M | 2.6 | 1.0 |
| Ryzen AI 5 340, CPU | 2.9 | 0.9 |
| GeForce RTX 3060 | 0.4 | 0.2 |
| Ryzen 5 5500, CPU | 1.9 | 0.6 |

So Automatic is a graphics card, then an NPU, then built-in graphics, then the
CPU. For speech models, built-in graphics come before the NPU. Intel's NPU and
Apple's graphics are unmeasured. The Neural Engine isn't used: it needs a Core
ML model.

**It has a shortcut of its own**, unbound until set, and `--silent` for the
command line. Whether to speak or mouth depends on the room at that moment, so
a setting that changes every dictation would always be wrong for the next one.

**Nothing of the video leaves the process.** The camera is on only while a
Silent Dictation runs. Only crops go from the camera to the model, in memory,
and History keeps no audio for them. The session never takes the microphone
and leaves other apps' sound alone, which `formal/DictationSession.tla` checks;
a microphone kept warm between dictations stays as it is.

**English only**, as FLARE is. Android isn't covered: its client has no local
models.
