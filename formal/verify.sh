#!/usr/bin/env bash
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
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)

case "${1-}" in
  "") mutation=false ;;
  --mutation-check) mutation=true ;;
  *) echo "usage: $0 [--mutation-check]" >&2; exit 2 ;;
esac

jar=${TLA2TOOLS_JAR:-$HOME/.cache/tla2tools/tla2tools.jar}
if [[ ! -f $jar ]]; then
  if [[ -n ${TLA2TOOLS_JAR-} || ${FORMAL_NO_DOWNLOAD-} == 1 ]]; then
    echo "tla2tools.jar not found at $jar" >&2
    exit 2
  fi
  echo "downloading tla2tools.jar v1.8.0 to $jar" >&2
  mkdir -p "$(dirname "$jar")"
  curl -fsSL -o "$jar.part" https://github.com/tlaplus/tlaplus/releases/download/v1.8.0/tla2tools.jar
  mv "$jar.part" "$jar"
fi

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

mapfile -t specs < <(grep -o '"name": *"[^"]*"' "$here/manifest.json" | sed 's/.*"\([^"]*\)"$/\1/')

# tlc <dir> <spec>: runs TLC on <dir>/<spec>.tla with <spec>.cfg, output in
# <dir>/tlc.out. Returns TLC's exit code.
tlc() {
  local dir=$1 spec=$2
  (cd "$dir" && java -XX:+UseParallelGC -cp "$jar" tlc2.TLC -workers auto -lncheck final \
    -metadir "$dir/states" -config "$spec.cfg" "$spec" > "$dir/tlc.out" 2>&1)
}

ms_since() { echo $(( ($(date +%s%N) - $1) / 1000000 )); }

failed=0
for spec in "${specs[@]}"; do
  dir=$work/$spec
  mkdir -p "$dir"
  cp "$here/$spec.tla" "$here/$spec.cfg" "$dir/"
  start=$(date +%s%N)
  if tlc "$dir" "$spec" && grep -q 'No error has been found' "$dir/tlc.out"; then
    counts=$(grep -E '^[0-9]+ states generated' "$dir/tlc.out")
    depth=$(grep -oE 'depth of the complete state graph search is [0-9]+' "$dir/tlc.out" | grep -oE '[0-9]+$')
    echo "PASS $spec: $counts depth $depth, $(ms_since "$start") ms"
  else
    echo "FAIL $spec ($(ms_since "$start") ms):"
    grep -E 'Error|violated|^State [0-9]+:' "$dir/tlc.out" | head -20 | sed 's/^/  /'
    failed=1
  fi
done

if [[ $mutation == true ]]; then
  n=0
  # mutant <spec> <property> <exact text> <replacement>: TLC, checking
  # only <property>, must find it violated.
  mutant() {
    local spec=$1 property=$2 from=$3 to=$4
    n=$((n + 1))
    local dir=$work/mutant-$n
    mkdir -p "$dir"
    cp "$here/$spec.tla" "$here/$spec.cfg" "$dir/"
    local text rest
    text=$(<"$dir/$spec.tla")
    rest=${text//"$from"/}
    if (( (${#text} - ${#rest}) != ${#from} )); then
      echo "FAIL mutant $n ($spec): the text to replace must occur exactly once: $from"
      failed=1
      return
    fi
    printf '%s\n' "${text/"$from"/"$to"}" > "$dir/$spec.tla"
    # Only the property under test, so another one can't catch the break first.
    awk -v keep="$property" '
      /^[A-Z_]+$/ { section = $1 }
      (section == "INVARIANTS" || section == "PROPERTIES") && /^    [A-Za-z]+$/ && $1 != keep { next }
      { print }' "$here/$spec.cfg" > "$dir/$spec.cfg"
    local start code=0
    start=$(date +%s%N)
    tlc "$dir" "$spec" || code=$?
    if (( code != 0 )) && grep -qE "Error: .*\\b$property\\b.* is violated" "$dir/tlc.out"; then
      echo "CAUGHT mutant $n ($spec) -> $property violated, exit $code, $(ms_since "$start") ms: $to"
    else
      echo "MISSED mutant $n ($spec), expected $property, exit $code: $to"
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
  # finishDelivery drops its m_step check.
  mutant DictationSession CancelNeverDelivers \
    'IN IF ~t.awaitFresh' \
    'IN IF FALSE'
  # continueStartupAfterPopup drops its generation check.
  mutant DictationSession StaleCallbackIgnored \
    'IF g # t.gen \/ g = t.contGen' \
    'IF g = t.contGen'
  # Cancelling a follow-up goes back to the review without discarding it.
  mutant DictationSession FollowUpRecovery \
    'IN ReturnToReview(d)' \
    'IN ReturnToReview([t EXCEPT !.cancelled = t.cancelled \cup {t.run}])'
fi

exit $failed
