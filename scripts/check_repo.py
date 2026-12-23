#!/usr/bin/env python3
"""Repo rules the compiler and qmllint can't express.

    scripts/check_repo.py              check this checkout; exit 1 on any violation
    scripts/check_repo.py --self-test  prove every rule fails on a planted violation

A rule with existing occurrences is capped per file by scripts/lint-baseline.json.
A file may never go over its cap, and a cap above the current count fails too, so
the baseline only shrinks: lower the cap (or delete the entry at 0) in the same
change that removes an occurrence.
"""
import argparse
import hashlib
import json
import posixpath
import re
import shlex
import subprocess
import sys
import tempfile
import time
from collections import defaultdict
from pathlib import Path

QML = "src/frontend/quick/qml"
PAGES = f"{QML}/Speecher/App/pages"
CONTROLS = f"{QML}/Speecher/Controls"
CPP_EXTS = {".h", ".hpp", ".c", ".cc", ".cpp", ".m", ".mm"}
QML_EXTS = {".qml", ".js"}

# Comments become spaces (newlines kept, so line numbers hold); strings stay.
TOKEN = re.compile(r'"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'|//[^\n]*|/\*.*?\*/', re.S)


def strip_comments(text):
    return TOKEN.sub(lambda m: m[0] if m[0][0] in "\"'" else re.sub(r"[^\n]", " ", m[0]), text)


def files(root, top, exts=None, skip=()):
    base = root / top
    for path in sorted(base.rglob("*")) if base.is_dir() else []:
        rel = path.relative_to(root).as_posix()
        if path.is_file() and (exts is None or path.suffix in exts) and not rel.startswith(skip):
            yield rel, path.read_text(errors="replace")


def lines(root, top, exts, skip=()):
    """Yields (path, line number, raw line, line with comments blanked)."""
    for rel, text in files(root, top, exts, skip):
        for n, (raw, code) in enumerate(zip(text.split("\n"), strip_comments(text).split("\n")), 1):
            yield rel, n, raw, code


def grep(root, top, exts, pattern, skip=()):
    for rel, n, _, code in lines(root, top, exts, skip):
        for m in pattern.finditer(code):
            yield rel, n, m[0].strip(" \t{;")


INCLUDE = re.compile(r'^\s*#\s*(?:include|import)\s*[<"]([^>"]+)[>"]')
CORE_MAY_NOT = {"app", "dictation", "frontend", "helpers", "lips", "output", "platform", "providers",
                "recording", "setup", "transcribe"}
LOWER_LAYERS = {"lips", "platform", "providers", "output", "recording", "transcribe"}


def layer_boundaries(root):
    for rel, n, _, code in lines(root, "src", CPP_EXTS):
        m = INCLUDE.match(code)
        if not m:
            continue
        target = m[1]
        if target.startswith("."):
            target = posixpath.relpath(posixpath.normpath(posixpath.join(posixpath.dirname(rel), target)), "src")
        layer, dep = rel.split("/")[1], target.split("/")[0]
        if (layer == "core" and dep in CORE_MAY_NOT) or (layer in LOWER_LAYERS and dep in {"app", "frontend"}):
            yield rel, n, f"src/{layer} includes {m[1]}"


HEX = re.compile(r'["\']#(?:[0-9a-fA-F]{8}|[0-9a-fA-F]{6}|[0-9a-fA-F]{3,4})["\']')
ANIMATION = re.compile(r"\b(?:NumberAnimation|ColorAnimation)\b")
BACKEND_IMPORT = re.compile(r"^\s*import\s+Speecher\.Backend\b")
FORBIDDEN_IMPORT = re.compile(r"^\s*\.?import\s+(?:QtQuick\.Controls|org\.kde\.kirigami)\b")
FONT_OVERRIDE = re.compile(r"(?:^|[{;])\s*font(?:\.(?:pixelSize|pointSize|weight|bold|family)\s*:|\s*\{)")
SLEEP = re.compile(r"QThread::[mu]?sleep\b|\bsleep_(?:for|until)\b|(?<![\w:])usleep\s*\(")
# The command-line client and the privileged setup helpers: processes with no event loop to block.
BLOCKING_PROCESSES = ("src/app/CliClient.cpp", "src/setup/HelperCommands.h")
SUPPRESSION = re.compile(r"\bQ_UNUSED\s*\(|diagnostic\s+ignored")
NOLINT = re.compile(r"\bNOLINT\w*")
SINGLE_SHOT = re.compile(r"\bQTimer::singleShot\s*\(")
KEYRING_ENV = re.compile(r"SPEECHER_TEST_KEYRING_\w*")


def suppressions(root):
    for rel, n, raw, code in lines(root, "src", CPP_EXTS):
        for m in [*SUPPRESSION.finditer(code), *NOLINT.finditer(raw)]:
            yield rel, n, m[0]


def keyring_env(root):
    for top in ("src", "tests"):
        for rel, n, raw, _ in lines(root, top, None):
            for m in KEYRING_ENV.finditer(raw):
                yield rel, n, m[0]


ICON_BINDING = re.compile(r"\b(?:icon|iconName|typeIcon|leadingIcon|trailingIcon|actionIcon|glyph)\s*:([^,;}\n]*)")
ICON_ITEM = re.compile(r"\bIcon\s*\{")
ICON_NAME = re.compile(r"\bname\s*:([^;}\n]*)")
# A literal after a comparison is the condition, not the icon: tone === "warning" ? "x" : "y".
LITERAL = re.compile(r'((?:[=!]==?)\s*)?"([^"\n]*)"')


def known_icons(root):
    icons = (root / CONTROLS / "icons.js").read_text()
    brands = (root / CONTROLS / "brands.js").read_text()
    return set(re.findall(r'^\s*"([^"]+)"\s*:', icons, re.M)) | set(re.findall(r"^    (\w+)\s*:", brands, re.M))


def top_level(text, start):
    """The object body after the brace at start - 1, with nested braces blanked."""
    out, depth = [], 1
    for i in range(start, len(text)):
        c = text[i]
        depth += {"{": 1, "}": -1}.get(c, 0)
        if depth == 0:
            break
        out.append(c if depth == 1 or c == "\n" else " ")
    return "".join(out)


def icons_exist(root):
    known = known_icons(root)
    for rel, text in files(root, QML, QML_EXTS):
        code = strip_comments(text)
        bindings = [(m.start(1), m[1]) for m in ICON_BINDING.finditer(code)]
        for item in ICON_ITEM.finditer(code):
            body = top_level(code, item.end())
            bindings += [(item.end() + m.start(1), m[1]) for m in ICON_NAME.finditer(body)]
        for pos, rhs in bindings:
            for lit in LITERAL.finditer(rhs):
                if not lit[1] and lit[2] and lit[2] not in known:
                    yield rel, code.count("\n", 0, pos) + 1, f'unknown icon "{lit[2]}"'


def arguments(text, start):
    """The top-level arguments of the call whose parenthesis is at start - 1."""
    args, depth = [""], 1
    for c in text[start:]:
        depth += (c in "([{") - (c in ")]}")
        if depth == 0:
            break
        if c == "," and depth == 1:
            args.append("")
        else:
            args[-1] += c
    return [arg.strip() for arg in args]


def unstoppable_timers(root):
    """Delayed single shots on `this` or on nothing. Zero-delay ones run on the next turn, and one bound to
    another object goes with it."""
    for rel, text in files(root, "src", CPP_EXTS):
        code = strip_comments(text)
        for m in SINGLE_SHOT.finditer(code):
            # (delay, [timer type,] [receiver,] slot)
            args = arguments(code, m.end())
            typed = len(args) == 4 or args[1].startswith("Qt::")
            receiver = "nothing" if len(args) == 2 + typed else args[1 + typed]
            if args[0] != "0" and receiver in ("this", "nullptr", "nothing"):
                yield rel, code.count("\n", 0, m.start()) + 1, f"singleShot({args[0]}, ...) on {receiver}"


MAX_LINES = {"src": 1000, "tests": 1500, "android": 1000, "cmake": 300, "scripts": 500}
SIZED_EXTS = CPP_EXTS | QML_EXTS | {".kt", ".py", ".sh", ".cmake"}


def file_size(root):
    for top, limit in MAX_LINES.items():
        for rel, text in files(root, top, SIZED_EXTS):
            if (n := text.count("\n")) > limit:
                yield rel, 0, f"{n} lines, over the {limit} allowed in {top}/"


def dead_files(root):
    """Sources no target builds, headers nothing includes, QML components nothing names."""
    build = "".join(re.sub(r"#[^\n]*", "", text) for _, text in files(root, "cmake", {".cmake"}))
    built = set(re.findall(r"(?:src|tests)/[\w/.-]+", build.replace("${SPEECHER_QUICK_DIR}", "src/frontend/quick")))
    suites = " ".join(re.findall(r"\((?:APPEND )?SPEECHER_TEST_SUITES\s([^)]*)\)", build)).split()
    built |= {f"tests/test_{suite}.cpp" for suite in suites}
    code = {rel: strip_comments(text) for top in ("src", "tests") for rel, text in files(root, top, CPP_EXTS | QML_EXTS)}
    included = {(rel, Path(m[1]).name) for rel, text in code.items() for m in map(INCLUDE.match, text.split("\n")) if m}
    includers = defaultdict(set)
    for rel, name in included:
        includers[name].add(rel)
    words = defaultdict(set)
    for rel, text in code.items():
        for word in set(re.findall(r"\w+", text)):
            words[word].add(rel)
    for rel in code:
        path = Path(rel)
        if path.suffix in (".h", ".hpp"):
            # Its own source doesn't count; QML may be what uses a QML_ELEMENT.
            own = {path.with_suffix(ext).as_posix() for ext in CPP_EXTS}
            dead = "QML_ELEMENT" not in code[rel] and not includers[path.name] - own
        elif path.suffix == ".qml":
            dead = rel.startswith(QML) and not words[path.stem] - {rel}
        elif path.suffix in CPP_EXTS:
            dead = rel not in built
        else:
            continue
        if dead:
            yield rel, 0, "nothing builds, includes or names this file"


def formal_sync(root):
    manifest = "formal/manifest.json"
    try:
        specs = json.loads((root / manifest).read_bytes())["specs"]
        if not isinstance(specs, list) or not specs:
            raise ValueError("expected a nonempty specs array")
        for spec in specs:
            name = spec["name"]
            covered = spec["covered-files"]
            if not isinstance(name, str) or not name or not isinstance(covered, dict) or not covered:
                raise ValueError("each spec needs a name and a nonempty covered-files object")
            for path, expected in covered.items():
                if Path(path).is_absolute() or ".." in Path(path).parts:
                    raise ValueError(f"{name}: expected a repository-relative path, got {path!r}")
                try:
                    raw = (root / path).read_bytes().replace(b"\r\n", b"\n")
                    actual = hashlib.sha256(raw).hexdigest()
                except OSError as error:
                    yield manifest, 0, f"{name}: cannot read {path}: {error}"
                    continue
                if actual != expected:
                    yield manifest, 0, (
                        f"{path} changed. Update formal/{name}.tla, run ./formal/verify.sh, then set "
                        f'{name} covered-files in {manifest} to include "{path}": "{actual}" '
                        f"(shasum -a 256 {shlex.quote(path)})")
    except (OSError, ValueError, KeyError, TypeError) as error:
        yield manifest, 0, f"invalid or unreadable manifest: {error}"


RULES = {
    "layer-boundaries": (
        layer_boundaries,
        "src/core includes only core/ and third-party headers; platform/, providers/, output/, recording/ "
        "and transcribe/ never include app/ or frontend/. Move the shared type down a layer, or add a port "
        "interface in the lower layer that the higher one implements"),
    "design-no-hex-in-pages": (
        lambda root: grep(root, PAGES, QML_EXTS, HEX),
        "use a Theme.* palette token (DESIGN.md: colours come from Theme only)"),
    "design-no-bare-animations": (
        lambda root: grep(root, QML, QML_EXTS, ANIMATION,
                          skip=(f"{CONTROLS}/Ease.qml", f"{CONTROLS}/EaseColor.qml", f"{QML}/Speecher/Theme/")),
        "use Ease {} for numbers or EaseColor {} for colours, which carry the shared duration and curve"),
    "design-controls-no-backend": (
        lambda root: grep(root, CONTROLS, QML_EXTS, BACKEND_IMPORT),
        "Controls stay backend-free: take the data as a property and let the page bind it"),
    "design-no-forbidden-imports": (
        lambda root: grep(root, QML, QML_EXTS, FORBIDDEN_IMPORT),
        "import Speecher.Controls, or QtQuick.Templates to build a new control"),
    "design-no-font-overrides-in-pages": (
        lambda root: grep(root, PAGES, QML_EXTS, FONT_OVERRIDE),
        "use the Text variant, strong: true, or font: Theme.textFont(...)"),
    "icons-exist": (
        icons_exist,
        f"use a name from {CONTROLS}/icons.js or brands.js, or add the Lucide entry from lucide-static's "
        "font/info.json to icons.js"),
    "no-raw-sleep": (
        lambda root: grep(root, "src", CPP_EXTS, SLEEP, skip=BLOCKING_PROCESSES),
        "wait on an event (signal, QTimer, QEventLoop with a timeout) instead of blocking the thread. To reach a "
        "Speecher that is starting, call sendRequestOnceListening"),
    "no-suppressions": (
        suppressions,
        "fix the warning. Omit unused parameter names. Objective-C methods in .mm files require names, "
        "so use (void)param; instead of Q_UNUSED"),
    "no-unstoppable-timer": (
        unstoppable_timers,
        "a delayed shot on `this` still fires after the state it was started for. Use a QTimer member "
        "(setSingleShot(true)) stopped on state changes, or bind the shot to the object that times out"),
    "file-size": (
        file_size,
        "split it where its parts change for different reasons, or cut what nobody needs"),
    "dead-files": (
        dead_files,
        "delete it, or add it to its target in cmake/ (a test suite's name to SPEECHER_TEST_SUITES)"),
    "no-test-keyring-env": (
        keyring_env,
        "inject a fake keyring with SecretStore::setKeyringBackend"),
    "formal-sync": (
        formal_sync,
        "keep a SHA-256 entry for each covered file in formal/manifest.json"),
}


def check(root):
    baseline_path = root / "scripts/lint-baseline.json"
    baseline = json.loads(baseline_path.read_text()) if baseline_path.is_file() else {}
    failures = 0
    for rule, (find, fix) in RULES.items():
        found = defaultdict(list)
        for path, n, what in find(root):
            found[path].append((n, what))
        allowed = baseline.get(rule, {})
        for path in sorted(found.keys() | allowed.keys()):
            hits, cap = found.get(path, []), allowed.get(path, 0)
            if len(hits) > cap:
                note = f" (baseline allows {cap}, found {len(hits)})" if cap else ""
                for n, what in hits:
                    where = f"{path}:{n}" if n else path
                    print(f"{where}: [{rule}] {what}{note}. Fix: {fix}.")
                failures += len(hits)
            elif len(hits) < cap:
                print(f"{path}: [{rule}] {len(hits)} left but the baseline allows {cap}. Fix: lower "
                      f'scripts/lint-baseline.json "{rule}" "{path}" to {len(hits)} (delete it at 0).')
                failures += 1
    return failures


# Each case plants files (and optionally a baseline) in a clean fixture; the
# checker must fail and name exactly that rule.
CASES = [
    ("layer-boundaries", {"src/core/A.cpp": '#include "app/Thing.h"\n'}, None),
    ("layer-boundaries", {"src/output/A.cpp": '#include "../frontend/Thing.h"\n'}, None),
    ("design-no-hex-in-pages", {f"{PAGES}/A.qml": 'Rectangle { color: "#ff0000" }\n'}, None),
    ("design-no-bare-animations", {f"{QML}/Speecher/App/A.qml": "Item { Behavior on x { NumberAnimation {} } }\n"}, None),
    ("design-controls-no-backend", {f"{CONTROLS}/A.qml": "import Speecher.Backend\nItem {}\n"}, None),
    ("design-no-forbidden-imports", {f"{QML}/Speecher/App/A.qml": "import QtQuick.Controls\nItem {}\n"}, None),
    ("design-no-forbidden-imports", {f"{QML}/Speecher/App/A.qml": "import org.kde.kirigami as K\nItem {}\n"}, None),
    ("design-no-font-overrides-in-pages", {f"{PAGES}/A.qml": "Text { font.pixelSize: 12 }\n"}, None),
    ("icons-exist", {f"{QML}/Speecher/App/A.qml": 'Icon {\n    size: 12\n    name: "no-such-icon"\n}\n'}, None),
    ("icons-exist", {f"{QML}/Speecher/App/A.qml": 'Button { iconName: on ? "check" : "no-such-icon" }\n'}, None),
    ("icons-exist", {f"{QML}/Speecher/Wording/schema/services.js": '({ actionIcon: "no-such-icon" })\n'}, None),
    ("icons-exist", {f"{QML}/Speecher/App/ClientWindow.qml": 'Light { glyph: "no-such-icon" }\n'}, None),
    ("no-raw-sleep", {"src/app/A.cpp": "void f() { QThread::msleep(5); }\n"}, None),
    ("no-raw-sleep", {"src/app/A.cpp": "void f() { std::this_thread::sleep_for(1ms); }\n"}, None),
    ("no-suppressions", {"src/app/A.cpp": "void f(int a) { Q_UNUSED(a); }\n"}, None),
    ("no-suppressions", {"src/app/A.cpp": "int x; // NOLINT\n"}, None),
    ("no-unstoppable-timer", {"src/core/Core.cpp": "void f() { QTimer::singleShot(5, this, [] {}); }\n"}, None),
    ("no-unstoppable-timer", {"src/core/Core.cpp": "void f() { QTimer::singleShot(ms(a, b),\n Qt::PreciseTimer, this, g); }\n"}, None),
    ("no-unstoppable-timer", {"src/core/Core.cpp": "void f() { QTimer::singleShot(5, [] {}); }\n"}, None),
    ("no-unstoppable-timer", {"src/core/Core.cpp": "void f() { QTimer::singleShot(5, doWork); }\n"}, None),
    ("no-unstoppable-timer", {"src/core/Core.cpp": "void f() { QTimer::singleShot (5, nullptr, g); }\n"}, None),
    ("no-unstoppable-timer", {"src/core/Core.cpp": "void f() { QTimer::singleShot(5, type, this, g); }\n"}, None),
    ("no-unstoppable-timer", {"src/core/Core.cpp": "void f() { QTimer::singleShot(5, Qt::PreciseTimer, g); }\n"}, None),
    ("file-size", {"src/core/Core.cpp": "\n" * 1001}, None),
    ("dead-files", {"src/core/Unbuilt.cpp": ""}, None),
    ("dead-files", {"src/core/Targets.cpp": ""}, None),
    ("dead-files", {"tests/test_unbuilt.cpp": ""}, None),
    ("dead-files", {"src/core/Unused.h": "", "src/core/Core.cpp": '/*\n#include "Unused.h"\n*/\n'}, None),
    ("dead-files", {"src/core/A.h": "", "src/core/A.cpp": '#include "core/A.h"\n'}, None),
    ("dead-files", {f"{QML}/Speecher/App/Unused.qml": "Item {}\n", "src/core/Core.cpp": "// Unused\n"}, None),
    ("no-test-keyring-env", {"tests/A.cpp": 'qputenv("SPEECHER_TEST_KEYRING_FAIL", "1");\n'}, None),
    ("formal-sync", {"formal/manifest.json": None}, None),
    ("formal-sync", {"formal/manifest.json": ""}, None),
    ("formal-sync", {"formal/manifest.json": "{"}, None),
    ("formal-sync", {"formal/manifest.json": '{"specs": []}'}, None),
    ("formal-sync", {"src/output/Covered.cpp": None}, None),
    ("formal-sync", {"src/output/Covered.cpp": "int changed;\n"}, None),
    # A cap above the current count must fail, so the baseline only shrinks.
    ("no-raw-sleep", {}, {"no-raw-sleep": {"src/app/Gone.cpp": 1}}),
]

# Everything here is allowed; the clean fixture must pass with it.
CLEAN = {
    "cmake/Targets.cmake": "# src/core/Unbuilt.cpp\nset(SPEECHER_TEST_SUITES built)\nadd_library(Targets src/app/A.cpp src/core/A.cpp src/output/A.cpp tests/A.cpp "
                             "src/core/Core.cpp src/output/Covered.cpp tests/Keyring.cpp)\n",
    f"{QML}/names.js": "[A, Badge, ClientWindow, Ease, EaseColor, Page]\n",
    f"{CONTROLS}/icons.js": 'var codes = {\n    "check": 0xe06c,\n};\n',
    f"{CONTROLS}/brands.js": 'var paths = {\n    openai: ["M0"],\n};\n',
    f"{CONTROLS}/Ease.qml": "NumberAnimation {}\n",
    f"{CONTROLS}/EaseColor.qml": "ColorAnimation {}\n",
    f"{CONTROLS}/Badge.qml": 'import QtQuick\nimport QtQuick.Templates as T\nItem { Icon { name: "openai" } }\n',
    f"{PAGES}/Page.qml": 'Text { id: note; font: Theme.textFont("body"); font.strikeout: true; y: note.font.pixelSize * 2; '
                         'color: Theme.accent; text: "#1 of 3"; icon: on ? "check" : "" }\n'
                         '// "#ff0000" in a comment, NumberAnimation in a comment\n',
    "src/core/Core.cpp": '#include "core/Other.h"\n#include <QTimer>\n// never QThread::msleep\n'
                         'void f() { QTimer::singleShot(0, this, g); QTimer::singleShot(5, reply, [this] {}); }\n',
    "src/output/Covered.cpp": "int original;\n",
    "tests/test_built.cpp": "",
    "tests/Keyring.cpp": "SecretStore::setKeyringBackend(&fake);\n",
}


def make_fixture(root, planted, baseline):
    path = "src/output/Covered.cpp"
    spec = {"name": "Spec", "covered-files": {path: hashlib.sha256(CLEAN[path].encode()).hexdigest()}}
    fixture = {**CLEAN, "formal/manifest.json": json.dumps({"specs": [spec]}), **planted}
    for rel, text in fixture.items():
        if text is not None:
            (root / rel).parent.mkdir(parents=True, exist_ok=True)
            (root / rel).write_bytes(text.encode())
    if baseline:
        (root / "scripts").mkdir()
        (root / "scripts/lint-baseline.json").write_text(json.dumps(baseline))


def self_test():
    ok = True
    for rule, planted, baseline in [(None, {}, None), *CASES]:
        with tempfile.TemporaryDirectory(prefix="check_repo-") as tmp:
            make_fixture(Path(tmp), planted, baseline)
            run = subprocess.run([sys.executable, __file__, "--root", tmp], capture_output=True, text=True)
        tags = set(re.findall(r"\[([a-z-]+)\]", run.stdout))
        if rule is None:
            passed, label = run.returncode == 0, "clean fixture passes"
        else:
            passed, label = run.returncode != 0 and tags == {rule}, f"{rule} caught"
        first = run.stdout.strip().split("\n")[0]
        print(f"{'PASS' if passed else 'FAIL'} {label}: exit {run.returncode}: {first}")
        if not passed:
            print(run.stdout + run.stderr)
        ok &= passed
    missing = RULES.keys() - {rule for rule, _, _ in CASES}
    if missing:
        print(f"FAIL no self-test case for: {', '.join(sorted(missing))}")
    return ok and not missing


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parent.parent)
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        return 0 if self_test() else 1
    start = time.monotonic()
    failures = check(args.root)
    ms = round((time.monotonic() - start) * 1000)
    if failures:
        print(f"check_repo: {failures} violation(s) ({ms} ms)")
        return 1
    print(f"check_repo: {len(RULES)} rules pass ({ms} ms)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
