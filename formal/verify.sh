#!/bin/sh
# Model-checks every spec in manifest.json with TLC.
#
#   ./formal/verify.sh                   check each spec; all must pass
#   ./formal/verify.sh --mutation-check  also break one guard per property
#                                        and require TLC to catch each break
#
# TLC comes from $TLA2TOOLS_JAR, else ~/.cache/tla2tools/tla2tools.jar, which
# is downloaded (v1.8.0) when missing unless FORMAL_NO_DOWNLOAD=1.
# TLC runs in a temporary copy, so formal/ gets no states/ or trace files.
# Deadlock checking stays on: each .cfg sets CHECK_DEADLOCK TRUE, and a spec
# that may legitimately stop says so with an explicit Terminated step.
set -eu

here=$(cd "$(dirname "$0")" && pwd)

case "${1-}" in
  "") mutation=false ;;
  --mutation-check) mutation=true ;;
  *) echo "usage: $0 [--mutation-check]" >&2; exit 2 ;;
esac

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

python3 - "$here/manifest.json" > "$work/specs" <<'PYTHON'
import json
import re
import sys
from pathlib import Path

path = Path(sys.argv[1])
try:
    specs = json.loads(path.read_bytes())["specs"]
    if not isinstance(specs, list) or not specs:
        raise ValueError("expected a nonempty specs array")
    for spec in specs:
        name = spec["name"]
        if not re.fullmatch(r"[A-Za-z][A-Za-z0-9_]*", name):
            raise ValueError(f"invalid spec name {name!r}")
        if spec["spec"] != f"{name}.tla" or spec["cfg"] != f"{name}.cfg":
            raise ValueError(f"expected {name}.tla and {name}.cfg")
        covered = spec["covered-files"]
        if not isinstance(covered, dict) or not covered:
            raise ValueError(f"{name}: expected a nonempty covered-files object")
        for file, digest in covered.items():
            if not re.fullmatch("[0-9a-f]{64}", digest):
                raise ValueError(f"{name}: invalid SHA-256 for {file}")
        print(name)
except (OSError, ValueError, KeyError, TypeError) as error:
    sys.exit(f"{path}: {error}")
PYTHON

jar=${TLA2TOOLS_JAR:-$HOME/.cache/tla2tools/tla2tools.jar}
if [ ! -f "$jar" ]; then
  if [ -n "${TLA2TOOLS_JAR-}" ] || [ "${FORMAL_NO_DOWNLOAD-}" = 1 ]; then
    echo "tla2tools.jar not found at $jar" >&2
    exit 2
  fi
  echo "downloading tla2tools.jar v1.8.0 to $jar" >&2
  mkdir -p "$(dirname "$jar")"
  curl -fsSL -o "$jar.part" https://github.com/tlaplus/tlaplus/releases/download/v1.8.0/tla2tools.jar
  mv "$jar.part" "$jar"
fi

# tlc <dir> <spec> returns TLC's exit code and saves its output in tlc.out.
tlc() (
  cd "$1" || exit 1
  java -XX:+UseParallelGC -cp "$jar" tlc2.TLC -workers auto -lncheck final \
    -metadir "$1/states" -config "$2.cfg" "$2" < /dev/null > tlc.out 2>&1
)

now_ms() { python3 -c 'import time; print(time.monotonic_ns() // 1000000)'; }

failed=0
while IFS= read -r spec; do
  dir=$work/$spec
  mkdir -p "$dir"
  cp "$here/$spec.tla" "$here/$spec.cfg" "$dir/"
  start=$(now_ms)
  if tlc "$dir" "$spec" && grep -q 'No error has been found' "$dir/tlc.out"; then
    counts=$(grep -E '^[0-9]+ states generated' "$dir/tlc.out")
    depth=$(grep -oE 'depth of the complete state graph search is [0-9]+' "$dir/tlc.out" | grep -oE '[0-9]+$')
    echo "PASS $spec: $counts depth $depth, $(( $(now_ms) - start )) ms"
  else
    echo "FAIL $spec ($(( $(now_ms) - start )) ms):"
    grep -E 'Error|violated|^State [0-9]+:' "$dir/tlc.out" | head -20 | sed 's/^/  /'
    failed=1
  fi
done < "$work/specs"

if [ "$mutation" = true ]; then
  n=0
  # mutant <spec> <property> <exact text> <replacement>: TLC, checking
  # only <property>, must find it violated.
  mutant() {
    spec=$1 property=$2
    n=$((n + 1))
    dir=$work/mutant-$n
    mkdir -p "$dir"
    python3 - "$here/$spec.tla" "$3" "$4" > "$dir/$spec.tla" <<'PYTHON'
import sys
from pathlib import Path

path, old, new = sys.argv[1:]
text = Path(path).read_text()
if text.count(old) != 1:
    sys.exit(f"{path}: expected exactly one occurrence of {old!r}")
print(text.replace(old, new), end="")
PYTHON
    # Only the property under test, so another one can't catch the break first.
    awk -v keep="$property" '
      /^[A-Z_]+$/ { section = $1 }
      (section == "INVARIANTS" || section == "PROPERTIES") && /^    [A-Za-z]+$/ && $1 != keep { next }
      { print }' "$here/$spec.cfg" > "$dir/$spec.cfg"
    code=0
    start=$(now_ms)
    tlc "$dir" "$spec" || code=$?
    if [ "$code" -ne 0 ] && grep -qE "Error: .* $property .*is violated" "$dir/tlc.out"; then
      printf '%s\n' "CAUGHT mutant $n ($spec) -> $property violated, exit $code, $(( $(now_ms) - start )) ms: $4"
    else
      printf '%s\n' "MISSED mutant $n ($spec), expected $property, exit $code: $4"
      grep -E 'Error|violated' "$dir/tlc.out" | head -5 | sed 's/^/  /'
      failed=1
    fi
  }

  # A snapshot it can't put back whole is still taken as saved.
  mutant TextDeliveryClipboard NoClipboardDataLoss \
    'LET savedWhole == ok /\ canRestore IN' \
    'LET savedWhole == ok IN'
  # An insertion the Target accepted but did not confirm goes on to press.
  mutant TextDeliveryClipboard NoDoublePaste \
    'Goto(r, "done") \* insertedDirectly' \
    'Goto(r, IF verified THEN "done" ELSE "gate") \* insertedDirectly'
  # Restore stops asking whether the clipboard still holds our copy.
  mutant TextDeliveryClipboard NoClobberUserNewCopy \
    'Goto(r, IF clip = r THEN "restoreWrite" ELSE "done")' \
    'Goto(r, "restoreWrite")'
  # ~PreviousClipboard forgets to give the turn back.
  mutant TextDeliveryClipboard ClipboardTurnExclusive \
    '/\ IF hasTurn[r] THEN GiveTurn ELSE UNCHANGED turnVars' \
    '/\ UNCHANGED turnVars'
  # An unconfirmed paste never puts the previous clipboard back.
  mutant TextDeliveryClipboard WordsNeverLingerUnexcused \
    'ELSE IF verified THEN "restoreCheck" ELSE "grace")' \
    'ELSE IF verified THEN "restoreCheck" ELSE "done")'

  # discard() leaves other apps' audio muffled and paused.
  mutant DictationSession IdleOrErrorReleasesResources \
    'IN RestoreOtherAudio(d)' \
    'IN d'
  # A Silent Dictation muffles other apps' audio as a spoken one does.
  mutant DictationSession SilentLeavesSoundAlone \
    '(a.settings /\ ~a.silent)' \
    'a.settings'
  # A failure while stopping leaves the input to stop by itself, and the next
  # dictation may use the other one.
  mutant DictationSession OpenInputNeverAbandoned \
    'IF t.mic # "Off" THEN RestoreOtherAudio(AbortMicrophone(t)) ELSE t' \
    'RestoreOtherAudio(t)'
  # SessionDelivery::answer drops its m_awaited check.
  mutant DictationSession CancelNeverDelivers \
    'IN IF ~t.awaiting' \
    'IN IF FALSE'
  # SessionTarget::popupPresented drops its generation check.
  mutant DictationSession StaleCallbackIgnored \
    'IF g # t.gen \/ ~t.popupWait' \
    'IF ~t.popupWait'
  # Cancelling a follow-up goes back to the review without discarding it.
  mutant DictationSession FollowUpRecovery \
    'IN ReturnToReview(d)' \
    'IN ReturnToReview([t EXCEPT !.cancelled = t.cancelled \cup {t.run}])'
fi

exit $failed
