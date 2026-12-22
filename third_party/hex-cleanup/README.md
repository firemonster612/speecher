# Hex cleanup tagger and voices

Vendored from [Hex](https://github.com/anomalyco/hex), commit
`96a7298b5739e6c8a2c1f38ee235d333c00f0aba`, under the MIT license.

`src/dictation/` contains the cleanup decoder, tokenizer, ONNX loader,
vocabulary and casing helpers, and their standalone Rust tests. Speecher
uses the schema-3 ONNX export on every desktop platform. The desktop app,
CLI, Core ML bridge and schema-2 model loading were dropped. Schema-2
decoder tests remain. Speecher adds a C interface, ZIP installer, and
decode switches for keeping words and leaving numbers as spoken.

`src/speakers/` runs 3D-Speaker's CAM++ voice embeddings, from Hex's
`src/meeting/speakers/` at commit `d36b0d6`, under the same license. Its
diarization was left out: Speecher tells speakers apart with another model.
Hex hears at most three 2 s windows of a voice; Speecher hears all of it.

To update, copy the corresponding upstream modules at the new revision,
reapply the changes described above, and update the pins and Cargo.lock.
Run `cargo test` with `HEX_CLEANUP_MODEL_DIR` pointing to an unpacked
schema-3 model. Check the bundle hash and licenses before changing them.
