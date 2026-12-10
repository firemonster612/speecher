//! Vocabulary protection shared by the schema-2 and schema-3 safety kernels.
use super::v2::atoms::Atoms;
use std::{collections::HashSet, ops::Range};
use unicode_normalization::UnicodeNormalization;

/// Custom vocabulary and learned terms, held word by word the way the guard
/// compares words. Only a correction or a repeat removes one.
#[derive(Clone, Debug, Default)]
pub(crate) struct ProtectedTerms {
    words: HashSet<String>,
    placeholders: Vec<String>,
    strict: bool,
}

impl ProtectedTerms {
    pub(crate) fn contains(&self, word: &str) -> bool {
        self.words.contains(&bare(word))
    }

    pub(crate) fn must_keep(&self, word: &str) -> bool {
        self.strict
            && (self.contains(word) || self.placeholders.iter().any(|term| word.contains(term)))
    }

    pub(super) fn allows_edit(&self, text: &str, span: Range<usize>, replacement: &str) -> bool {
        if !self.strict || self.words.is_empty() && self.placeholders.is_empty() {
            return true;
        }
        let prefix = text[..span.start]
            .rsplit(char::is_whitespace)
            .next()
            .unwrap();
        let suffix = text[span.end..].split(char::is_whitespace).next().unwrap();
        let before = &text[span.start - prefix.len()..span.end + suffix.len()];
        let mut protected = Atoms::new(before)
            .items
            .into_iter()
            .filter(|atom| self.must_keep(atom.core))
            .peekable();
        if protected.peek().is_none() {
            return true;
        }
        let after = [prefix, replacement, suffix].concat();
        let mut written = Atoms::new(&after).items.into_iter();
        protected.all(|old| written.any(|new| new.core == old.core))
    }

    pub(crate) fn strict(terms: &[&str]) -> Self {
        let mut protected = Self::new(terms.iter().copied());
        protected.words.extend(
            terms
                .iter()
                .flat_map(|term| term_words(term))
                .filter(|word| word.chars().count() == 1),
        );
        protected.placeholders = terms
            .iter()
            .filter(|term| term.starts_with("SPEECHER_BINDING_"))
            .map(|term| (*term).to_owned())
            .collect();
        protected.strict = true;
        protected
    }

    /// Terms as the person wrote them. A term of several words protects
    /// each of them, and a single letter protects nothing.
    pub(crate) fn new<'a>(terms: impl IntoIterator<Item = &'a str>) -> Self {
        Self {
            words: terms
                .into_iter()
                .flat_map(term_words)
                .filter(|word| word.chars().count() >= 2)
                .collect(),
            ..Self::default()
        }
    }
}

fn term_words(term: &str) -> impl Iterator<Item = String> {
    Atoms::new(term)
        .items
        .into_iter()
        .map(|atom| bare(atom.core))
}

/// A word as it is compared: lowercased and composed, without leading
/// punctuation (but "$", "#") or trailing punctuation (but "%").
fn bare(word: &str) -> String {
    let lowered: String = word.to_lowercase().nfc().collect();
    lowered
        .trim_start_matches(|ch| !(is_word_character(ch) || ch == '$' || ch == '#'))
        .trim_end_matches(|ch| !(is_word_character(ch) || ch == '%'))
        .to_owned()
}

fn is_word_character(ch: char) -> bool {
    ch.is_alphabetic() || ch.is_numeric() || ch == '_'
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn vocabulary_uses_decoder_atom_boundaries() {
        for spelling in ["um—can", "um–can", "um--can"] {
            let terms = ProtectedTerms::new([spelling]);
            assert!(terms.contains("um") && terms.contains("can"), "{spelling}");
        }
        assert!(ProtectedTerms::new(["--no-verify"]).contains("--no-verify"));
        assert!(ProtectedTerms::strict(&["x—can"]).must_keep("x"));
    }
}
