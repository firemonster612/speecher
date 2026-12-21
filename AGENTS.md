## Agent skills

### Issue tracker

Issues and PRDs are tracked in this repository's GitHub Issues. See `docs/agents/issue-tracker.md`.

### Triage labels

Triage uses the five default labels. See `docs/agents/triage-labels.md`.

### Domain docs

Domain documentation uses the single-context layout. See `docs/agents/domain.md`.

## Verification

- Run `make check` before pushing a desktop change: repo lints, a strict build, `ctest` (with `qmllint`) and the TLA+ models. CI runs these on every desktop change, plus packaging and release checks. For `android/`, run `./gradlew check` there.
- `scripts/check_repo.py` holds the repo rules, and each error names the fix. Don't add to `scripts/lint-baseline.json`.
- `formal/` model-checks text delivery and the dictation session. When a file in `formal/manifest.json` changes, update its spec to match, run `./formal/verify.sh --mutation-check`, then update the hash. Property or unit tests don't replace it.
- For a runtime or UI change, drive the real app with `.agents/skills/verify-speecher/SKILL.md`, and update its `features/` in the same PR when a user flow changes.
- A new test suite is `tests/test_<name>.cpp` ending in `SPEECHER_TEST_SUITE`, plus its name in `cmake/Tests.cmake`.

## Architecture and UI changes

Speecher is a daemon, a CLI and a UI that share state through the daemon. The
CLI talks to the running daemon over the local socket
(`src/app/SingleInstanceIpc`); the Qt Quick UI runs inside the daemon process.
See `docs/adr/0009-one-quick-ui-inside-the-daemon.md`. The Android client under
`android/` follows `android/AGENTS.md` instead.

Before changing the desktop UI, read `src/frontend/quick/DESIGN.md`. Change
only what was asked: adding, removing or moving a page is the user's decision.
