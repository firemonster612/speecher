//! Pure-Rust CPU ONNX runner for the schema-3 tagger, through tract-onnx.
//!
//! Dynamically quantized exports (`cleanup_tagger_v2.int8.onnx`) store INT8
//! linear weights behind `DynamicQuantizeLinear -> MatMulInteger -> Cast ->
//! Mul`. Standard ONNX `DynamicQuantizeLinear` quantizes activations
//! per-tensor, which lets GeGLU outlier channels crush normal tokens to the
//! zero point. On load we fold those quantized weight projections back to
//! `f32` `MatMul`s (weight-only INT8 dequantization, matching Core ML's
//! weight-only quantization on macOS), eliminating activation-quantization
//! drift while keeping the 32.5 MB on-disk artifact. Single-threaded x64
//! takes 112-138 ms at T=200 (350-365 ms at T=512). A private four-thread
//! executor and 256-token windows bound CPU contention and long-line latency.

mod model;
pub(super) use model::{Loaded, run_heads};
