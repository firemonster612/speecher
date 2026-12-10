const MAX_CHARS: usize = 32;

const KEBAB_PREFIX_STOPLIST: &[&str] = &[
    "re", "pre", "post", "non", "sub", "co", "de", "un", "anti", "auto", "bi", "inter", "intra",
    "macro", "micro", "mid", "mini", "multi", "over", "under", "out", "self", "cross", "semi",
    "super", "ultra", "hyper", "meta", "pseudo", "quasi", "vice", "ex", "pro", "all", "well",
    "ill", "high", "low", "long", "short", "full", "part", "real", "end", "one", "two", "three",
    "four", "five", "six", "seven", "eight", "nine", "ten", "twenty", "thirty", "forty", "fifty",
    "sixty", "seventy", "eighty", "ninety", "first", "second", "third", "next", "last", "old",
    "new", "good", "bad", "hard", "soft", "fast", "slow", "open", "closed", "free", "read",
    "write", "opt", "log", "sign", "check", "set", "follow", "stand", "start", "break", "roll",
    "drop", "pick", "pop", "pull", "push", "put", "cut", "run", "hand", "hands", "side", "step",
    "day", "year", "time", "user", "client", "server", "fine", "top", "bottom", "left", "right",
    "front", "back", "in", "on", "up", "off", "by", "to", "for", "of", "at", "no", "so", "as",
];

const KEBAB_SUFFIX_STOPLIST: &[&str] = &[
    "in", "out", "up", "down", "on", "off", "by", "to", "for", "of", "at", "into", "onto", "over",
    "under", "away", "back", "through", "around", "along", "apart", "aside", "ahead", "only",
    "free", "safe", "wise", "like", "wide", "based", "driven", "oriented", "aware", "friendly",
    "ready", "specific", "related", "bound", "first", "last", "most", "less", "more", "known",
    "made", "built", "born", "grown", "held", "kept", "left", "sent", "seen", "done", "gone",
    "run", "set", "cut", "put", "led", "fed", "paid", "said", "read", "time", "term", "scale",
    "level", "grade", "style", "type", "kind", "side", "hand", "way", "day", "days", "week",
    "weeks", "month", "months", "year", "years", "hour", "hours", "minute", "minutes", "second",
    "seconds", "old", "new", "offs", "ups", "ins", "outs", "ons",
];

const KEBAB_NUMBER_WORDS: &[&str] = &[
    "zero",
    "one",
    "two",
    "three",
    "four",
    "five",
    "six",
    "seven",
    "eight",
    "nine",
    "ten",
    "eleven",
    "twelve",
    "thirteen",
    "fourteen",
    "fifteen",
    "sixteen",
    "seventeen",
    "eighteen",
    "nineteen",
    "twenty",
    "thirty",
    "forty",
    "fifty",
    "sixty",
    "seventy",
    "eighty",
    "ninety",
    "hundred",
    "thousand",
    "half",
    "quarter",
    "first",
    "second",
    "third",
    "fourth",
    "fifth",
];

/// Whether text is a lowercase kebab-case technical identifier (react-query,
/// date-fns, cargo-nextest, tree-sitter) rather than an ordinary English
/// hyphenated modifier (well-known, up-to-date, real-time, set-up).
pub(crate) fn is_technical_kebab(text: &str) -> bool {
    if !(5..=MAX_CHARS).contains(&text.len()) || !text.contains('-') {
        return false;
    }
    let parts: Vec<&str> = text.split('-').collect();
    if !(2..=3).contains(&parts.len()) {
        return false;
    }
    if !parts
        .iter()
        .all(|part| part.len() >= 2 && part.bytes().all(|b| b.is_ascii_lowercase()))
    {
        return false;
    }
    if !parts.iter().any(|part| part.len() >= 3) {
        return false;
    }
    if parts.iter().any(|part| KEBAB_NUMBER_WORDS.contains(part)) {
        return false;
    }
    if KEBAB_PREFIX_STOPLIST.contains(&parts[0])
        || KEBAB_SUFFIX_STOPLIST.contains(parts.last().expect("2..=3 parts"))
    {
        return false;
    }
    if parts.len() == 3
        && matches!(
            parts[1],
            "to" | "by"
                | "of"
                | "in"
                | "on"
                | "or"
                | "and"
                | "for"
                | "the"
                | "a"
                | "an"
                | "as"
                | "at"
        )
    {
        return false;
    }
    true
}
