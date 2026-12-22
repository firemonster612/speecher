//! Pure-Rust `tract-onnx` speaker embedding runner for 3D-Speaker CAM++.
//!
//! Compiles a single concrete `[1, 200, 80]` (2.0 s) `tract-onnx` plan so
//! constant-folding eliminates dynamic shape workspaces (~35 MB total RSS and
//! ~12 ms per window on CPU). Clips shorter than 2.0 s mirror-reflect their
//! CMN-normalized frames without boundary jumps; longer turns average up to
//! three evenly spaced 2.0 s crops.

use std::path::Path;
use std::sync::Arc;

use tract_onnx::prelude::*;

use super::fbank::{FbankExtractor, MEL_BINS};

const MIN_FRAMES: usize = 40;
const WINDOW_FRAMES: usize = 200;
const CROP_HOP_FRAMES: usize = 150;
const MAX_CROPS: usize = 3;

type Runnable = Arc<TypedRunnableModel>;

/// The unit vector along `values`; none for silence or a broken output.
fn unit(mut values: Vec<f32>) -> Option<Vec<f32>> {
    let norm_sq: f32 = values.iter().map(|v| v * v).sum();
    if !norm_sq.is_finite() || norm_sq <= 1e-12 {
        return None;
    }
    let inv = 1.0 / norm_sq.sqrt();
    values.iter_mut().for_each(|v| *v *= inv);
    Some(values)
}

pub struct CampPlus {
    plan: Runnable,
    fbank: FbankExtractor,
    dim: usize,
}

impl CampPlus {
    pub fn from_path(path: &Path) -> Result<Self, String> {
        let plan = tract_onnx::onnx()
            .with_ignore_output_shapes(true)
            .model_for_path(path)
            .map_err(|e| format!("could not load speaker ONNX model: {e}"))?
            .with_input_fact(
                0,
                InferenceFact::dt_shape(f32::datum_type(), tvec![1, WINDOW_FRAMES, MEL_BINS]),
            )
            .map_err(|e| format!("could not set speaker ONNX input shape: {e}"))?
            .into_optimized()
            .map_err(|e| format!("could not optimize speaker ONNX model: {e}"))?
            .into_runnable()
            .map_err(|e| format!("could not build speaker ONNX plan: {e}"))?;

        let probe_in =
            tract_ndarray::Array3::<f32>::zeros((1, WINDOW_FRAMES, MEL_BINS)).into_tensor();
        let probe_out = plan
            .run(tvec![probe_in.into()])
            .map_err(|e| format!("speaker ONNX warmup failed: {e}"))?;
        let view = probe_out[0]
            .to_plain_array_view::<f32>()
            .map_err(|e| format!("speaker ONNX output was not f32: {e}"))?;
        let dim = view.len();
        if dim == 0 {
            return Err("speaker ONNX output dimension was zero".into());
        }

        Ok(Self {
            plan,
            fbank: FbankExtractor::new(),
            dim,
        })
    }

    /// How many numbers an embedding has.
    pub fn dim(&self) -> usize {
        self.dim
    }

    /// The voice in 16 kHz `samples` as a unit vector; none under 0.4 s.
    pub fn embed(&self, samples: &[f32]) -> Option<Vec<f32>> {
        let (num_frames, features) = self.fbank.extract(samples)?;
        if num_frames < MIN_FRAMES {
            return None;
        }
        if num_frames <= WINDOW_FRAMES {
            return self.mirror_and_run(&features, num_frames);
        }

        let max_start = num_frames - WINDOW_FRAMES;
        let crops = (1 + max_start / CROP_HOP_FRAMES).min(MAX_CROPS);
        let mut sum = vec![0.0_f32; self.dim];
        for c in 0..crops {
            let start_frame = if crops == 1 {
                max_start / 2
            } else {
                max_start * c / (crops - 1)
            };
            let slice =
                features[start_frame * MEL_BINS..(start_frame + WINDOW_FRAMES) * MEL_BINS].to_vec();
            if let Some(emb) = self.run_window(slice) {
                for (acc, &v) in sum.iter_mut().zip(&emb) {
                    *acc += v;
                }
            }
        }
        unit(sum)
    }

    fn mirror_and_run(&self, features: &[f32], num_frames: usize) -> Option<Vec<f32>> {
        let mut window = vec![0.0_f32; WINDOW_FRAMES * MEL_BINS];
        let period = (2 * num_frames - 2).max(1);
        for t in 0..WINDOW_FRAMES {
            let rem = t % period;
            let src = if rem < num_frames { rem } else { period - rem };
            window[t * MEL_BINS..(t + 1) * MEL_BINS]
                .copy_from_slice(&features[src * MEL_BINS..(src + 1) * MEL_BINS]);
        }
        self.run_window(window)
    }

    fn run_window(&self, window: Vec<f32>) -> Option<Vec<f32>> {
        let tensor = tract_ndarray::Array3::from_shape_vec((1, WINDOW_FRAMES, MEL_BINS), window)
            .ok()?
            .into_tensor();
        let outputs = self.plan.run(tvec![tensor.into()]).ok()?;
        let view = outputs[0].to_plain_array_view::<f32>().ok()?;
        unit(view.iter().copied().collect())
    }
}
