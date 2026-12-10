//! Opt-in parity smoke through real exports and the live renderer.
use super::super::{atoms::Atoms, bpe::Bpe, onnx, pipeline, post};
use super::{Logits, config, runtime};
use crate::dictation::cleanup::guard::ProtectedTerms;
use std::time::{Duration, Instant};

#[test]
fn real_v3_bundle_renders_through_the_decoder() {
    let Some(folder) = std::env::var_os("HEX_CLEANUP_MODEL_DIR") else {
        return;
    };
    let folder = std::path::PathBuf::from(folder);
    let native = runtime::Runtime::load(&folder).unwrap();
    let onnx = onnx::Loaded::with_heads(
        &folder.join("cleanup_tagger_v3.int8.onnx"),
        &config::OUTPUTS,
        Some(native.config.expected_folded_matmuls),
    )
    .unwrap();
    let tokenizer =
        Bpe::from_json(&std::fs::read_to_string(folder.join("tokenizer.json")).unwrap()).unwrap();
    let terms = ProtectedTerms::new(["useState", "CloudSync"]);
    let compounds = post::CompoundVocabulary::new(["useState", "CloudSync"]);
    let mut changed = 0;
    for asr in [
        config::Asr::Qwen3,
        config::Asr::Parakeet,
        config::Asr::Apple,
    ] {
        for casual in [false, true] {
            for text in [
                "We can, uh, ship today.",
                "Keep useState and --no-verify unchanged.",
                "Let's meet at 1830.",
                "Send the report on Tuesday, no wait, Wednesday.",
                "Switch the Cloud sync client.",
            ] {
                let atoms = Atoms::new(text);
                let words = atoms.model_words();
                let prefix = if native.config.prefix_tokens {
                    vec![
                        tokenizer
                            .prefix_id(&format!("<asr:{}>", asr.name()))
                            .unwrap(),
                        tokenizer
                            .prefix_id(if casual {
                                "<style:casual>"
                            } else {
                                "<style:prose>"
                            })
                            .unwrap(),
                    ]
                } else {
                    vec![]
                };
                let windows = tokenizer.overlapping(&words, 256, &prefix, 16);
                assert_eq!(windows.len(), 1, "smoke cases must fit one window");
                let window = &windows[0];
                let heads = onnx::run_heads(&onnx, &window.input_ids, &config::WIDTHS).unwrap();
                let tokens = Logits::from_heads(&heads, window.input_ids.len()).unwrap();
                let onnx_logits: Vec<_> = window.first.iter().map(|&i| tokens[i].clone()).collect();
                let native_logits = native
                    .score(
                        &words,
                        asr,
                        casual,
                        Some(Instant::now() + Duration::from_secs(1)),
                    )
                    .unwrap();
                let render = |logits: &[Logits]| {
                    let (text, actions, _) =
                        super::decode(&atoms, logits, &native.config, asr, &terms).unwrap();
                    (
                        pipeline::finish(&compounds.join(&text), &ProtectedTerms::default()),
                        actions,
                    )
                };
                let expected = render(&native_logits);
                assert_eq!(
                    render(&onnx_logits),
                    expected,
                    "{} casual={casual}: {text}",
                    asr.name()
                );
                assert!(!expected.0.is_empty());
                if text.contains("useState") {
                    assert_eq!(expected.0, text);
                }
                changed += usize::from(expected.0 != text);
                println!(
                    "{} casual={casual}: {text:?} -> {:?}",
                    asr.name(),
                    expected.0
                );
            }
        }
    }
    assert!(
        changed > 0,
        "the real model must exercise edits, not only KEEP"
    );
}
