const LEAD_OPENERS_BEFORE_ABBREV: &[char] =
    &['(', '[', '{', '"', '\'', '\u{201c}', '\u{2018}', '\u{00ab}'];
const PROSE_SENTENCE_CLOSERS: &[char] = &[',', '?', '!', ';', ':', '"', '\u{201d}', ')', ']'];
/// Sorted, deduplicated CLI-only command names that stay lowercase even after a
/// sentence period.
const CLI_ONLY_COMMANDS: &[&str] = &[
    "bunx",
    "chmod",
    "chown",
    "journalctl",
    "kubectl",
    "mkdir",
    "npm",
    "npx",
    "pnpm",
    "podman",
    "pytest",
    "rustc",
    "rustup",
    "sudo",
    "systemctl",
];

/// Sorted, deduplicated git/cargo subcommands that confirm a CLI invocation
/// when immediately following `git` or `cargo` at a sentence start.
const CLI_SUBCOMMANDS: &[&str] = &[
    "branch", "build", "check", "checkout", "clippy", "clone", "commit", "diff", "fetch", "fmt",
    "install", "log", "merge", "nextest", "pull", "push", "rebase", "run", "stash", "status",
    "test",
];

pub(crate) fn preserves_lowercase_sentence_start(word: &str, next: Option<&str>) -> bool {
    let rest = word.trim_start_matches(LEAD_OPENERS_BEFORE_ABBREV);
    let rest_no_close = rest.trim_end_matches(PROSE_SENTENCE_CLOSERS);
    let core = match rest_no_close.strip_suffix('.') {
        Some(stem) if !stem.contains('.') => stem,
        _ => rest_no_close,
    };
    if matches!(core, "etc" | "vs") || CLI_ONLY_COMMANDS.binary_search(&core).is_ok() {
        return true;
    }
    if matches!(core, "git" | "cargo")
        && let Some(arg) = next
    {
        let arg_core = arg
            .trim_end_matches(PROSE_SENTENCE_CLOSERS)
            .trim_end_matches('.');
        if arg_core.starts_with('-') || CLI_SUBCOMMANDS.binary_search(&arg_core).is_ok() {
            return true;
        }
    }
    false
}
