#!/usr/bin/env bash
# The one verification command for desktop changes, cheapest gate first:
# repo lints, strict-warnings build, ctest (qmllint included), TLA+ models.
#
#   BUILD_DIR=build            build directory, reused across runs
#   CMAKE_BUILD_PARALLEL_LEVEL compile jobs, at up to 1 GB each (default: one per core)
#   CHECK_REQUIRE_FORMAL=1     fail instead of skipping the TLA+ models without java
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
build=${BUILD_DIR:-build}

step() { printf '\n== %s\n' "$*"; }

step "repo lints"
python3 scripts/check_repo.py
python3 scripts/check_repo.py --self-test > /dev/null || python3 scripts/check_repo.py --self-test

step "configure and build $build"
args=(-DSPEECHER_BUILD_TESTS=ON -DSPEECHER_STRICT_WARNINGS=ON)
# An existing build keeps its generator and build type, so reruns stay incremental.
[[ -f $build/CMakeCache.txt ]] || args+=(-G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo)
[[ $(uname -s) == Darwin ]] && args+=("-DCMAKE_PREFIX_PATH=$(brew --prefix qt);$(brew --prefix qtkeychain)")
cmake -S . -B "$build" "${args[@]}" > /dev/null
cmake --build "$build" --parallel "${CMAKE_BUILD_PARALLEL_LEVEL:-$(getconf _NPROCESSORS_ONLN)}"

step "ctest"
QT_QPA_PLATFORM=offscreen ctest --test-dir "$build" --parallel "$(getconf _NPROCESSORS_ONLN)" --output-on-failure

step "formal models"
if command -v java > /dev/null; then
  ./formal/verify.sh --mutation-check
elif [[ ${CHECK_REQUIRE_FORMAL-} == 1 ]]; then
  echo "java is required for ./formal/verify.sh (CHECK_REQUIRE_FORMAL=1)" >&2
  exit 1
else
  echo "SKIPPED: java is not installed, so ./formal/verify.sh did not run"
fi

step "check passed"
