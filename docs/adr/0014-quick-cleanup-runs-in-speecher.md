# Quick cleanup runs in Speecher

Status: accepted, 2026-12-10.

## Context

Local refinement has required a Local Runner and a language model. People
have to install the runner, choose a model and keep it available. Hex's
Cleanup Tagger can remove filler and false starts, punctuate and capitalize
text, and format spoken numbers in a single pass. Its 25 MB download needs
no separate setup. On the 15 shared refinement benchmark samples, it took
about 8 ms per warm call and tied Gemma 4 E4B at 81 of 123 checks over
three runs with the Parakeet policy.

## Decision

**Run one tagger in Speecher.** Quick cleanup is an English refinement
service. A shared worker loads the ONNX model when first used and
unloads it after the same idle timeout as local speech. This amends
[ADR 0006](0006-local-models-and-custom-endpoints.md). Language models
still run through a Local Runner, a cloud service or Your server.

**Vendor Hex's Rust decoder and link it statically.** Tract is pure Rust,
so the build has no ONNX Runtime dependency. A C++ port would reimplement
about 9,000 lines of tokenization, decoding and rendering. A helper process
would add another binary to package and sign.

**Follow the fillers and digits rules.** The tagger keeps every word when
fillers is off, and leaves spoken numbers and times as words when digits
is off. It uses Hex's prose style and protects Vocabulary spellings and
replacement placeholders. Punctuated input uses the Qwen3 policy and
unpunctuated input uses the Parakeet policy.

## Limits

Quick cleanup passes over non-English speech, translation and selection
editing. It uses a fixed prose style with no tone, custom prompt, other
Writing Profile rules, nearby text or screenshot input.

## Consequences

- Release builds require the pinned Rust toolchain.
- Speecher fetches the model from Hex's GitHub release. The download's
  SHA-256 is pinned, and the bundle is checked before it is installed.
- The model downloads when Clean up my words is on and Quick cleanup is in
  the refinement Service Order or a Writing Profile chooses it first.
