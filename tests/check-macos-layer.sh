#!/bin/sh
# check-macos-layer.sh -- the macos and macos-gui layers never read a skip as a pass.
#
# tests/harness/run.sh macos-platform macos|macos-gui runs a standalone smoke
# on a Mac and turns its [PASS]/[FAIL]/[SKIP] lines into junit.  This host is
# not a Mac, so the check drives the same code with scratch smokes (the layer
# runs a script named by MACOS_SMOKE or MACOS_GUI_SMOKE on any host) and reads
# the verdict files:
#
#  1. `harness.py files` resolves for both layers (the manifest check,
#     `harness.py check`, runs on its own and needs the suite's pytest).
#  2. Without a named smoke, on a host that is not Darwin, each layer writes
#     only skipped cases, says why on stderr, runs no smoke, and no scenario
#     reads PASS.
#  3. A smoke that prints a FAIL line turns its scenario into FAIL, a smoke
#     line that is absent leaves its scenario MISSING, and the script exits 1.
#  4. A smoke that dies before its totals line fails SC-macos-14 (it ran to
#     completion), whatever its other lines said.
#  5. A graphical run is per variant: a FAIL of the xquartz run does not touch
#     the libx11-compat rows, and a run of one variant reports only the rows of
#     that variant.
#  6. Mutation: the same scratch smoke with its FAIL line made a PASS reads
#     PASS, so rows 3 to 5 are not green for another reason.
#
#   check-macos-layer.sh [--srcdir DIR]
#
# Exit: 0 clean, 1 a finding, 77 no python3 (nothing to check with).

SRCDIR=${srcdir:-$(dirname "$0")/..}
[ "${1:-}" = "--srcdir" ] && SRCDIR=$2
PYTHON=${PYTHON:-python3}
SKIP=77

command -v "$PYTHON" >/dev/null 2>&1 || { echo "check-macos-layer: SKIP, no $PYTHON"; exit $SKIP; }
SRCDIR=$(cd "$SRCDIR" && pwd) || exit 2
RUN="$SRCDIR/tests/harness/run.sh"
HARNESS="$SRCDIR/tests/harness/harness.py"
CAP=macos-platform
FAILED=0

. "$SRCDIR/tests/workdir.sh"
work_dir macos-layer 2
SCRATCH=$WORK

fail() { echo "check-macos-layer: FAIL: $*" >&2; FAILED=1; }

# verdict_of <json> <scenario id>: the verdict word, or "-" when absent.
verdict_of() {
  "$PYTHON" -c 'import json,sys; print(json.load(open(sys.argv[1])).get(sys.argv[2], "-"))' "$1" "$2"
}

# run_layer <out folder> <NAME=value or -> <layer> [variant]: run.sh with
# scratch output and one extra variable (the smoke to run); the last JSON it
# wrote is named in $LAST_JSON, its exit status in $LAST_RC.
run_layer() {
  out=$1; extra=$2; shift 2
  [ "$extra" = - ] && extra=MACOS_LAYER_CHECK=1
  mkdir -p "$out"
  env "$extra" PY="$PYTHON" HARNESS_OUT="$out" HOME="$SCRATCH/home" \
      sh "$RUN" "$CAP" "$@" >"$out/stdout" 2>"$out/stderr"
  LAST_RC=$?
  LAST_JSON=$(ls "$out"/*.json | tail -n 1)
}

expect() {  # expect <json> <id> <verdict> <what>
  got=$(verdict_of "$1" "$2")
  [ "$got" = "$3" ] || fail "$4: $2 reads $got, wanted $3"
}

# 1. The manifest resolves.
for layer in macos macos-gui; do
  "$PYTHON" "$HARNESS" files "$CAP" "$layer" | grep -q . \
    || fail "harness.py files $CAP $layer names no file"
done

# Scratch smokes.  Each prints what the real one prints: a line per check and
# a totals line.
cat_smoke() {  # cat_smoke <path> <emoji status> <exit status> <with totals: 1|0>
  {
    echo '"""scratch smoke"""'
    echo 'import sys'
    echo 'print("  [PASS] binary exists  -- ELF")'
    echo 'print("  [PASS] UTF-8: latin accent (é) visible  ")'
    echo 'print("  [PASS] UTF-8: Cyrillic visible  ")'
    echo "print(\"  [$2] UTF-8: emoji visible  -- planted\")"
    echo "print(\"  [${5:-PASS}] open, edit, save and quit  -- scratch\")"
    [ "$4" = 1 ] && echo 'print("  totals: PASS=4  FAIL=1  SKIP=0")'
    echo "sys.exit($3)"
  } > "$1"
}
cat_smoke "$SCRATCH/fail_smoke.py" FAIL 1 1
cat_smoke "$SCRATCH/pass_smoke.py" PASS 0 1
cat_smoke "$SCRATCH/crash_smoke.py" FAIL 3 0
cat_smoke "$SCRATCH/gui_fail_smoke.py" PASS 1 1 FAIL

# 2. A host that is not Darwin skips, and says so.
if [ "$(uname -s)" != Darwin ]; then
  n=0
  for args in "macos" "macos-gui libx11-compat" "macos-gui xquartz"; do
    n=$((n + 1))
    # shellcheck disable=SC2086
    run_layer "$SCRATCH/skip$n" - $args
    json=$LAST_JSON
    [ "$LAST_RC" -eq 0 ] || fail "skip run of $args exited $LAST_RC"
    grep -q "needs a Darwin host" "$SCRATCH/skip$n/stderr" \
      || fail "skip run of $args does not say why"
    if grep -q '"PASS"' "$json"; then fail "skip run of $args has a PASS verdict"; fi
    xml=$(ls "$SCRATCH/skip$n"/*.xml | tail -n 1)
    if grep -q '<failure' "$xml"; then fail "skip run of $args wrote a failure"; fi
    grep -q '<skipped' "$xml" || fail "skip run of $args wrote no skipped case"
    if ls "$SCRATCH/skip$n"/*.smoke.log >/dev/null 2>&1; then
      fail "skip run of $args ran a smoke"
    fi
    case "$args" in
      macos) expect "$json" SC-macos-15 BLOCKED "skip run of $args" ;;
      *) expect "$json" SC-macos-28 BLOCKED "skip run of $args" ;;
    esac
  done
fi

# 3. A FAIL line is a failure; a check that did not print is MISSING.
run_layer "$SCRATCH/fail" MACOS_SMOKE="$SCRATCH/fail_smoke.py" macos
[ "$LAST_RC" -ne 0 ] || fail "planted FAIL line: run.sh exited 0"
expect "$LAST_JSON" SC-macos-15 FAIL "planted FAIL line"
expect "$LAST_JSON" SC-macos-01 PASS "planted FAIL line"
expect "$LAST_JSON" SC-macos-04 MISSING "planted FAIL line"
# 6. The mutation: no FAIL line, no failure.
run_layer "$SCRATCH/pass" MACOS_SMOKE="$SCRATCH/pass_smoke.py" macos
expect "$LAST_JSON" SC-macos-15 PASS "mutant without the FAIL line"
fail_junit=$(ls "$SCRATCH/fail"/*.xml | tail -n 1)
grep -q '<failure' "$fail_junit" || fail "planted FAIL line: no failure in junit"

# 4. A smoke that dies before its totals line fails SC-macos-14.
run_layer "$SCRATCH/crash" MACOS_SMOKE="$SCRATCH/crash_smoke.py" macos
[ "$LAST_RC" -ne 0 ] || fail "crashed smoke: run.sh exited 0"
expect "$LAST_JSON" SC-macos-14 FAIL "crashed smoke"
run_layer "$SCRATCH/done" MACOS_SMOKE="$SCRATCH/pass_smoke.py" macos
expect "$LAST_JSON" SC-macos-14 PASS "smoke that ran to its totals line"

# 5. Graphical runs are per variant.
run_layer "$SCRATCH/gui-x" MACOS_GUI_SMOKE="$SCRATCH/gui_fail_smoke.py" macos-gui xquartz
[ "$LAST_RC" -ne 0 ] || fail "xquartz run with a FAIL line: run.sh exited 0"
expect "$LAST_JSON" SC-macos-28 FAIL "xquartz run, planted FAIL line"
if grep -q 'SC-macos-17' "$LAST_JSON"; then
  fail "xquartz run reports a libx11-compat row"
fi
gui_x_xml=$(ls "$SCRATCH/gui-x"/*.xml | tail -n 1)
run_layer "$SCRATCH/gui-l" MACOS_GUI_SMOKE="$SCRATCH/pass_smoke.py" macos-gui libx11-compat
expect "$LAST_JSON" SC-macos-28 PASS "libx11-compat run"
expect "$LAST_JSON" SC-macos-17 BLOCKED "libx11-compat run"
# The two variants' junit files read together: the xquartz failure stays the
# xquartz row's, and the libx11-compat run is not read against it.
gui_l_xml=$(ls "$SCRATCH/gui-l"/*.xml | tail -n 1)
"$PYTHON" "$HARNESS" report "$CAP" macos-gui "$gui_x_xml,$gui_l_xml" --variant libx11-compat \
    >"$SCRATCH/both.json" 2>/dev/null
expect "$SCRATCH/both.json" SC-macos-28 PASS "libx11-compat verdict from both junit files"
"$PYTHON" "$HARNESS" report "$CAP" macos-gui "$gui_x_xml,$gui_l_xml" \
    >"$SCRATCH/all.json" 2>/dev/null
expect "$SCRATCH/all.json" SC-macos-28 FAIL "both variants, one failing"
sh "$RUN" "$CAP" macos-gui >/dev/null 2>&1 && fail "macos-gui without a variant was accepted"

[ "$FAILED" -eq 0 ] && echo "check-macos-layer: PASS"
exit $FAILED
