#!/bin/sh
# run.sh -- run the tests mapped to one capability's spec scenarios and write a
# per-scenario verdict file.
#
# Usage:
#   tests/harness/run.sh <capability> [layer [variant]]
#     layer: ncurses (default) | asan | x11 | wayland | console | c-unit
#            | macos | macos-gui
#     variant: macos-gui only, libx11-compat or xquartz (see tests/README.md,
#     "The macos and macos-gui layers", for what these two layers need)
#
# The capability's manifest (tests/harness/<capability>/manifest.json) names
# the test for every scenario; harness.py turns the manifest into the file list
# for the layer and the junit/automake results back into scenario verdicts.
# Output: $HARNESS_OUT/<capability>-<layer>-<timestamp>.{xml,json} (default
# tests/harness/out/).  Exit status is non-zero when any scenario is FAIL or
# MISSING, so the script can gate CI.
#
# Honours WPE_BIN / XWPE_BIN like the rest of the suite; the asan layer builds
# we-asan through tests/run-tests.sh --asan when it is missing, and runs it
# through the name wpe-asan: the editor turns its programming layer (the Run,
# Debug and AI menus, Alt-G) on only when the name it was started under begins
# with "wpe", so a sanitizer binary started as we-asan is a plain text editor
# and every programming-mode scenario fails for a reason that has nothing to
# do with memory.  Sanitizer builds run about twice as slow, so the waits are
# stretched with XWPE_TEST_WAIT_SCALE (2 unless the caller sets it).
set -u

here=$(cd "$(dirname "$0")" && pwd)
top=$(cd "$here/../.." && pwd)
cd "$top"

cap=${1:-}
layer=${2:-ncurses}
variant=${3:-}
[ -n "$cap" ] || { echo "usage: tests/harness/run.sh <capability> [layer [variant]]" >&2; exit 2; }
[ -f "$here/$cap/manifest.json" ] || { echo "run.sh: no manifest for '$cap'" >&2; exit 2; }
# Only macos-gui takes a variant: which graphical build the run is of.
case "$layer:$variant" in
  macos-gui:libx11-compat|macos-gui:xquartz) ;;
  macos-gui:*) echo "run.sh: macos-gui needs a variant: libx11-compat or xquartz" >&2; exit 2 ;;
  *:) ;;
  *) echo "run.sh: layer '$layer' takes no variant" >&2; exit 2 ;;
esac

# Same interpreter choice as tests/run-tests.sh: a system pyte/pytest if
# present, else the venv that run-tests.sh bootstraps under tests/.venv.
pick_python() {
  if python3 -c "import pyte, pytest" 2>/dev/null; then
    echo python3
  elif [ -x "$top/tests/.venv/bin/python" ]; then
    echo "$top/tests/.venv/bin/python"
  else
    echo "run.sh: neither system pyte/pytest nor tests/.venv found; run tests/run-tests.sh once" >&2
    exit 2
  fi
}
PY=${PY:-$(pick_python)}
out=${HARNESS_OUT:-$here/out}
mkdir -p "$out"
stamp=$(date +%Y%m%dT%H%M%S)
base="$out/$cap-$layer${variant:+-$variant}-$stamp"

files=$("$PY" "$here/harness.py" files "$cap" "$layer")

# run_smoke_layer <junit classname> <variant or -> <smoke script> <explicit> <script args...>
#
# The macos layers run a standalone smoke script in a subprocess (the pytest
# and pyte harness has a macOS-only pty race) and turn its [PASS]/[FAIL]/[SKIP]
# lines into the junit file the report reads.  On a host that is not Darwin the
# layer cannot run: it writes one skipped case for every row it would have run,
# each saying so, and runs nothing.  <explicit> is non-empty when the caller
# named the smoke script itself (MACOS_SMOKE, MACOS_GUI_SMOKE); a named script
# runs on any host, which is how a scratch smoke proves a FAIL line becomes a
# failure without a Mac.  The verdicts come from the report afterwards, so
# this function always returns 0.
run_smoke_layer() {
  classname=$1; smoke_variant=$2; smoke=$3; explicit=$4; shift 4
  if [ -z "$explicit" ] && [ "$(uname -s)" != Darwin ]; then
    why="needs a Darwin host, this is $(uname -s): $cap/$layer did not run"
    echo "run.sh: $why" >&2
    "$PY" "$here/macos_junit.py" skipped "$cap" "$layer" "$smoke_variant" "$why" "$base.xml"
    return 0
  fi
  smoke_log="$base.smoke.log"
  "$PY" "$smoke" "$@" > "$smoke_log" 2>&1
  smoke_rc=$?
  cat "$smoke_log"
  "$PY" "$here/macos_junit.py" from-smoke "$classname" "$smoke_variant" \
      "$smoke_log" "$smoke_rc" "$base.xml"
  return 0
}

run_pytest() {
  # $1 = binary env assignment, remaining = files
  bin_env=$1; shift
  [ -n "$*" ] || { echo "run.sh: no tests mapped for $cap/$layer" >&2; return 0; }
  env "$bin_env" "$PY" -m pytest -q "$@" -rxX --junitxml="$base.xml"
}

case "$layer" in
  ncurses)
    run_pytest "WPE_BIN=${WPE_BIN:-$top/wpe}" $files
    ;;
  asan)
    # Build the sanitizer binary when it is missing or older than a source
    # or build file: a stale we-asan tests the tree as it was, not as it is,
    # and its verdicts then contradict the ncurses layer's for no real
    # reason.  A build that fails ends the layer instead of running on the
    # old binary.
    stale=""
    if [ -x "$top/we-asan" ]; then
      stale=$(find "$top" -maxdepth 1 \( -name '*.c' -o -name '*.h' \
                -o -name 'Makefile.am' -o -name 'configure.ac' \) \
                -newer "$top/we-asan" | head -n 1)
    fi
    if [ ! -x "$top/we-asan" ] || [ -n "$stale" ]; then
      tests/run-tests.sh --asan-build >/dev/null || exit 1
    fi
    # The name decides the mode (see the header): expose the sanitizer binary
    # as wpe-asan and start it under that name.
    ln -sfn we-asan "$top/wpe-asan"
    export ASAN_OPTIONS="detect_leaks=0:abort_on_error=1:log_path=$out/asan-$cap"
    export XWPE_TEST_WAIT_SCALE="${XWPE_TEST_WAIT_SCALE:-2}"
    run_pytest "WPE_BIN=$top/wpe-asan" $files
    ;;
  x11|wayland)
    run_pytest "XWPE_BIN=${XWPE_BIN:-$top/xwpe}" $files
    ;;
  console)
    # A real Linux VT, via the micro-VM that tests/console/conftest.py boots.
    # No editor binary takes part: the layer runs the shipped console predicate
    # inside the VM and asserts on what it prints to the serial port.
    run_pytest "WPE_BIN=${WPE_BIN:-$top/wpe}" $files
    ;;
  macos)
    # tests/test_macos_smoke.py on a Mac, as a subprocess; see run_smoke_layer.
    WPE_BIN=${WPE_BIN:-$top/wpe}; export WPE_BIN
    run_smoke_layer tests.test_macos_smoke - \
        "${MACOS_SMOKE:-$top/tests/test_macos_smoke.py}" "${MACOS_SMOKE:-}"
    ;;
  macos-gui)
    # tests/macos_gui_smoke.py against the xwpe of the variant's build: one
    # run, one junit, per variant (libx11-compat, xquartz).  XWPE_BIN names
    # that build's xwpe.
    XWPE_BIN=${XWPE_BIN:-$top/xwpe}; export XWPE_BIN
    run_smoke_layer tests.macos_gui_smoke "$variant" \
        "${MACOS_GUI_SMOKE:-$top/tests/macos_gui_smoke.py}" "${MACOS_GUI_SMOKE:-}" "$variant"
    ;;
  c-unit)
    make check TESTS="$(echo "$files" | tr '\n' ' ')"
    ;;
  *)
    echo "run.sh: unknown layer '$layer'" >&2; exit 2
    ;;
esac
rc=$?

if [ "$layer" = c-unit ]; then
  "$PY" "$here/harness.py" report "$cap" "$layer" "$top" > "$base.json"
else
  [ -f "$base.xml" ] || { echo "run.sh: pytest wrote no junit file" >&2; exit "${rc:-1}"; }
  "$PY" "$here/harness.py" report "$cap" "$layer" "$base.xml" ${variant:+--variant "$variant"} > "$base.json"
fi
report_rc=$?

echo "scenario verdicts: $base.json"
cat "$base.json"
[ "$rc" -eq 0 ] && [ "$report_rc" -eq 0 ]
