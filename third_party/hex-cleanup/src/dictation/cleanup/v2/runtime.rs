//! Schema-2 scoring helpers kept for decoder tests.

use serde::Deserialize;

use super::bpe::Bpe;
use super::decode::{ACTIONS, CASES, Decode, PUNCTS, SCHEMA, SPANS, WordLogits};

/// `runtime.json`, as the exporter writes it.
#[derive(Deserialize)]
struct RuntimeFile {
    #[serde(default)]
    max_seq_len: Option<usize>,
    #[serde(default)]
    decode: DecodeFile,
    #[serde(default)]
    schema: Option<SchemaFile>,
}

#[derive(Default, Deserialize)]
struct DecodeFile {
    keep_bias: Option<f64>,
    min_edit_prob: Option<f64>,
    delete_openers: Option<bool>,
    use_itn: Option<bool>,
    apply_case_punct: Option<bool>,
}

#[derive(Deserialize)]
struct SchemaFile {
    heads: std::collections::HashMap<String, Vec<String>>,
}

/// How a model folder's answer is read: the decode, and the longest run
/// the model takes.
#[derive(Clone, Copy, Debug, PartialEq)]
pub(super) struct Settings {
    pub(super) decode: Decode,
    pub(super) max_tokens: usize,
}

/// Reads `runtime.json`. A missing file is the shipped calibration; a
/// schema other than the one this decoder knows is refused.
pub(super) fn settings(json: Option<&str>) -> Result<Settings, String> {
    let defaults = Decode::default();
    let Some(json) = json else {
        return Ok(Settings {
            decode: defaults,
            max_tokens: 512,
        });
    };
    let file: RuntimeFile = serde_json::from_str(json)
        .map_err(|error| format!("the cleanup runtime.json is unreadable: {error}"))?;
    if let Some(schema) = &file.schema {
        for (head, labels) in SCHEMA {
            let found = schema
                .heads
                .get(head)
                .map(Vec::as_slice)
                .unwrap_or_default();
            if !found.iter().map(String::as_str).eq(labels.iter().copied()) {
                return Err(format!(
                    "the cleanup model's {head} labels are not this decoder's"
                ));
            }
        }
    }
    let decode = file.decode;
    Ok(Settings {
        decode: Decode {
            keep_bias: decode.keep_bias.unwrap_or(defaults.keep_bias),
            min_edit_prob: decode.min_edit_prob.unwrap_or(defaults.min_edit_prob),
            delete_openers: decode.delete_openers.unwrap_or(defaults.delete_openers),
            use_itn: decode.use_itn.unwrap_or(defaults.use_itn),
            apply_case_punct: decode.apply_case_punct.unwrap_or(defaults.apply_case_punct),
        },
        max_tokens: file.max_seq_len.unwrap_or(512).clamp(3, 512),
    })
}

/// One line's answer: each word's logits, and how to decode them.
#[derive(Clone, Debug, PartialEq)]
pub(in crate::dictation::cleanup) struct Scored {
    pub(super) words: Vec<WordLogits>,
    pub(super) decode: Decode,
}

/// A loaded model, with what it needs to read a line.
pub(in crate::dictation::cleanup) struct Warm<M> {
    pub(super) model: M,
    pub(super) tokenizer: Bpe,
    pub(super) settings: Settings,
}

/// Reads one line of words with `run`, a model run that answers four heads
/// for each token id: windows of whole words, each word read at its first
/// sub-token.
pub(super) fn score<M>(
    warm: &Warm<M>,
    words: &[String],
    run: impl Fn(&M, &[i32]) -> Result<Vec<WordLogits>, String>,
) -> Result<Scored, String> {
    score_before(warm, words, None, run)
}

pub(super) fn score_before<M>(
    warm: &Warm<M>,
    words: &[String],
    deadline: Option<std::time::Instant>,
    run: impl Fn(&M, &[i32]) -> Result<Vec<WordLogits>, String>,
) -> Result<Scored, String> {
    let mut scored = vec![None; words.len()];
    let mut context = vec![0; words.len()];
    for window in warm
        .tokenizer
        .overlapping(words, warm.settings.max_tokens, &[], 16)
    {
        if deadline.is_some_and(|d| std::time::Instant::now() >= d) {
            return Err("cleanup deadline expired".into());
        }
        let heads = run(&warm.model, &window.input_ids)?;
        if deadline.is_some_and(|d| std::time::Instant::now() >= d) {
            return Err("cleanup deadline expired".into());
        }
        if heads.iter().any(|h| {
            h.action
                .iter()
                .chain(&h.punct)
                .chain(&h.case)
                .chain(&h.span)
                .any(|v| !v.is_finite())
        }) {
            return Err("cleanup model returned non-finite logits".into());
        }
        if heads.len() != window.input_ids.len() {
            return Err("the cleanup model answered fewer tokens than it was given".into());
        }
        for (local, &at) in window.first.iter().enumerate() {
            let index = window.words.start + local;
            let margin = local.min(window.first.len() - 1 - local) + 1;
            if margin > context[index] {
                scored[index] = Some(heads[at]);
                context[index] = margin;
            }
        }
    }
    if scored.iter().any(Option::is_none) {
        return Err("the cleanup model answered fewer words than it was given".into());
    }
    Ok(Scored {
        words: scored.into_iter().flatten().collect(),
        decode: warm.settings.decode,
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn runtime_json_sets_the_decode_and_a_missing_one_is_the_calibration() {
        let shipped = settings(None).unwrap();
        assert_eq!(shipped.decode, Decode::default());
        assert_eq!(shipped.max_tokens, 512);
        let json = r#"{"max_seq_len": 256, "decode": {"keep_bias": 0.3, "min_edit_prob": 0.6, "delete_openers": true, "apply_case_punct": true}}"#;
        let tuned = settings(Some(json)).unwrap();
        assert_eq!(tuned.max_tokens, 256);
        assert_eq!(
            tuned.decode,
            Decode {
                keep_bias: 0.3,
                min_edit_prob: 0.6,
                delete_openers: true,
                use_itn: true,
                apply_case_punct: true,
            }
        );
        let exported = include_str!("fixtures/runtime.json");
        assert_eq!(settings(Some(exported)).unwrap().decode.min_edit_prob, 0.5);
        let renamed = exported.replace("DELETE_OPENER", "DELETE_INTRO");
        assert!(
            settings(Some(&renamed))
                .unwrap_err()
                .contains("action labels")
        );
        assert!(settings(Some(r#"{"decode": 3}"#)).is_err());
    }

    #[test]
    fn a_line_is_read_at_each_words_first_sub_token() {
        let tokenizer = super::super::bpe::tests::tiny();
        let warm = Warm {
            model: (),
            tokenizer,
            settings: Settings {
                decode: Decode::default(),
                max_tokens: 5,
            },
        };
        // Each token's action logits name its id.
        let echo = |_: &(), ids: &[i32]| -> Result<Vec<WordLogits>, String> {
            Ok(ids
                .iter()
                .map(|&id| WordLogits {
                    action: [id as f32; ACTIONS],
                    punct: [0.0; PUNCTS],
                    case: [0.0; CASES],
                    span: [0.0; SPANS],
                })
                .collect())
        };
        let words: Vec<String> = ["hello", "helo", "hello", "lo"].map(String::from).into();
        let scored = score(&warm, &words, echo).unwrap();
        let firsts: Vec<f32> = scored.words.iter().map(|word| word.action[0]).collect();
        assert_eq!(firsts, [259.0, 257.0, 259.0, 258.0]);
        let short = |_: &(), _: &[i32]| -> Result<Vec<WordLogits>, String> { Ok(Vec::new()) };
        assert!(score(&warm, &words, short).is_err());
    }
    #[test]
    fn overlapping_windows_choose_central_emissions_and_refuse_expired_or_nan_runs() {
        use std::cell::Cell;
        let warm = Warm {
            model: (),
            tokenizer: super::super::bpe::tests::tiny(),
            settings: Settings {
                decode: Decode::default(),
                max_tokens: 34,
            },
        };
        let words = vec!["hello".to_owned(); 64];
        let runs = Cell::new(0);
        let echo = |_: &(), ids: &[i32]| {
            runs.set(runs.get() + 1);
            Ok(ids
                .iter()
                .enumerate()
                .map(|(i, _)| WordLogits {
                    action: [i as f32; ACTIONS],
                    punct: [0.; PUNCTS],
                    case: [0.; CASES],
                    span: [0.; SPANS],
                })
                .collect())
        };
        let scored = score(&warm, &words, echo).unwrap();
        assert_eq!(runs.get(), 3);
        assert_eq!(scored.words.len(), 64);
        assert_eq!(scored.words[23].action[0], 24.);
        assert_eq!(scored.words[24].action[0], 9.);
        assert_eq!(scored.words[40].action[0], 9.);
        assert!(
            score_before(
                &warm,
                &words,
                Some(std::time::Instant::now()),
                |_, _| panic!("expired work ran")
            )
            .is_err()
        );
        assert!(
            score(&warm, &words, |_, ids| Ok(vec![
                WordLogits {
                    action: [f32::NAN; ACTIONS],
                    punct: [0.; PUNCTS],
                    case: [0.; CASES],
                    span: [0.; SPANS],
                };
                ids.len()
            ]))
            .unwrap_err()
            .contains("non-finite")
        );
    }
}
