mod atoms;
mod bpe;
mod clock;
mod crf;
mod decode;
mod itn;
mod onnx;
mod pipeline;
mod post;
#[cfg(test)]
mod render;
#[cfg(test)]
mod runtime;
mod safety;
mod v3;

use super::guard::ProtectedTerms;
use atoms::Atoms;
use std::{path::Path, time::Instant};
use v3::config::Asr;

pub(crate) struct Model(v3::runtime::Runtime);

impl Model {
    pub(crate) fn load(dir: &Path) -> Result<Self, String> {
        v3::runtime::Runtime::load(dir).map(Self)
    }

    pub(crate) fn run(
        &self,
        text: &str,
        punctuated: bool,
        remove_fillers: bool,
        write_digits: bool,
        terms: &[&str],
        deadline: Instant,
    ) -> Result<String, String> {
        let asr = if punctuated {
            Asr::Qwen3
        } else {
            Asr::Parakeet
        };
        let protected = ProtectedTerms::strict(terms);
        let compounds = post::CompoundVocabulary::new(terms.iter().copied());
        let rendered = clean_lines(text, |line| {
            let atoms = Atoms::new(line);
            let logits = self
                .0
                .score(&atoms.model_words(), asr, false, Some(deadline))?;
            let (rendered, _, _) = v3::decode_with_rules(
                &atoms,
                &logits,
                &self.0.config,
                asr,
                &protected,
                remove_fillers,
                write_digits,
            )?;
            Ok(edit_unprotected(&rendered, &protected, |text| {
                compounds.join(text)
            }))
        })?;
        let rendered = if write_digits {
            preserve_protected(&rendered, &protected, pipeline::finish)
        } else {
            rendered
        };
        if Instant::now() >= deadline {
            return Err("cleanup deadline expired".into());
        }
        Ok(rendered)
    }
}

fn clean_lines(
    text: &str,
    mut clean_line: impl FnMut(&str) -> Result<String, String>,
) -> Result<String, String> {
    text.split('\n')
        .map(|line| {
            if line.trim().is_empty() {
                Ok(line.to_owned())
            } else {
                clean_line(line)
            }
        })
        .collect::<Result<Vec<_>, _>>()
        .map(|lines| lines.join("\n"))
}

fn edit_unprotected(text: &str, terms: &ProtectedTerms, edit: impl Fn(&str) -> String) -> String {
    let atoms = Atoms::new(text);
    let mut position = atoms.leading.len();
    let mut from = 0;
    let mut result = String::new();
    for atom in atoms.items {
        let end = position + atom.core.len();
        if terms.must_keep(atom.core) {
            result.push_str(&edit(&text[from..position]));
            result.push_str(atom.core);
            from = end;
        }
        position = end + atom.trailing_sep.len();
    }
    result.push_str(&edit(&text[from..]));
    result
}

fn preserve_protected(
    text: &str,
    terms: &ProtectedTerms,
    edit: impl FnOnce(&str) -> String,
) -> String {
    let edited = edit(text);
    if edited == text || protected_atoms(text, terms).eq(protected_atoms(&edited, terms)) {
        edited
    } else {
        text.to_owned()
    }
}

fn protected_atoms<'a>(text: &'a str, terms: &ProtectedTerms) -> impl Iterator<Item = &'a str> {
    Atoms::new(text)
        .items
        .into_iter()
        .map(|atom| atom.core)
        .filter(|core| terms.must_keep(core))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn clock_formatting_keeps_protected_atoms_byte_identical() {
        let text = "Meet at 2.30 today.";
        let format =
            |terms| preserve_protected(text, &ProtectedTerms::strict(terms), clock::format_text);
        assert_eq!(format(&["at"]), "Meet at 2:30 today.");
        assert_eq!(format(&["2.30"]), text);
    }
}
