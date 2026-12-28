#!/bin/sh
# check-rows-side-by-side.sh -- the BSD job's runner of test files
# (contrib/bsd-test/rows-side-by-side.sh) names each file's own verdict.
#
# An interpreter of its own stands in for Python: it is asked for pytest on
# one file and does what the file's name says.  Rows:
#
#   1. Every file passes: exit 0, one "ROWS ok" line each, in the order given.
#   2. One fails, one hangs to its deadline, one prints no summary: exit 1,
#      each is named with its own reason, and the file beside them is "ok".
#   3. Files run side by side, and never more than JOBS of them: two that
#      each wait for the other to have started both end well with JOBS=2, and
#      with JOBS=1 the first reaches its deadline.
#   4. Wrong use: exit 2.
#   5. The parts of a file run apart, each with its own log and verdict, and
#      pytest is told which part it is.
#   6. A list that lacks a part of a file, or names one that is none: exit 2,
#      the part is named and nothing runs.
#
# Exit: 0 every row good, 1 one is not.

# @scenario SC-child-wait-16

HERE=$(cd "$(dirname "$0")" && pwd)
RUNNER=$HERE/../contrib/bsd-test/rows-side-by-side.sh
. "$HERE/workdir.sh"
work_dir check-rows 2
bad=0

say_bad() {
  echo "FAIL: $*"
  bad=1
}

cat > "$WORK/python" <<'EOF'
#!/bin/sh
# python -m pytest ... FILE
for file in "$@"; do :; done
name=$(basename "$file" .py)
echo "$file::test_a "
: > "$MEET/$name"
case $name in
  test_parts) echo "== ${XWPE_TEST_ROWS_PART%/*} passed in 0.10s ==" ;;
  test_good*) [ -z "$XWPE_TEST_ROWS_PART" ] || exit 1; echo "== 3 passed in 0.10s ==" ;;
  test_red) echo "$file::test_b FAILED [ 50%]"; echo "FAILED $file::test_b"; echo "== 1 failed, 1 passed in 0.20s =="; exit 1 ;;
  test_mute) echo "no such module"; exit 4 ;;
  test_hangs) while :; do sleep 1; done ;;
  test_meets_a) until [ -e "$MEET/test_meets_b" ]; do sleep 1; done; echo "== 1 passed in 1.00s ==" ;;
  test_meets_b) until [ -e "$MEET/test_meets_a" ]; do sleep 1; done; echo "== 1 passed in 1.00s ==" ;;
esac
EOF
chmod +x "$WORK/python"
PY=$WORK/python
export PY

# run NAME JOBS SECS FILE... - one run in a folder of its own; $said, $rc.
run() {
  OUT=$WORK/$1
  MEET=$OUT/meet
  export MEET
  mkdir -p "$MEET"
  jobs=$2
  secs=$3
  shift 3
  said=$(sh "$RUNNER" "$OUT" "$jobs" "$secs" "$@" 2>&1)
  rc=$?
}

# has TEXT - the verdict holds TEXT.
has() {
  case $said in
    *"$1"*) ;;
    *) say_bad "$row: no \"$1\" in:"; echo "$said" ;;
  esac
}

row="1 all good"
run good 2 60 tests/test_good_b.py tests/test_good_a.py
[ "$rc" -eq 0 ] || say_bad "$row: exit $rc"
[ "$said" = "ROWS ok: tests/test_good_b.py: == 3 passed in 0.10s ==
ROWS ok: tests/test_good_a.py: == 3 passed in 0.10s ==" ] || say_bad "$row: $said"

row="2 each its own reason"
run mixed 4 3 tests/test_red.py tests/test_hangs.py tests/test_mute.py tests/test_good.py
[ "$rc" -eq 1 ] || say_bad "$row: exit $rc"
has "ROWS FAILED: tests/test_red.py: exit 1: == 1 failed, 1 passed in 0.20s =="
has "FAILED tests/test_red.py::test_b"
has "ROWS TIMEOUT: tests/test_hangs.py reached its 3 s in: tests/test_hangs.py::test_a"
has "ROWS FAILED: tests/test_mute.py: exit 4: no summary"
has "no such module"
has "ROWS ok: tests/test_good.py"

row="3 side by side"
run two 2 60 tests/test_meets_a.py tests/test_meets_b.py
[ "$rc" -eq 0 ] || { say_bad "$row: exit $rc"; echo "$said"; }
run one 1 3 tests/test_meets_a.py tests/test_meets_b.py
[ "$rc" -eq 1 ] || say_bad "$row, one at a time: exit $rc"
has "ROWS TIMEOUT: tests/test_meets_a.py"

row="4 wrong use"
run use 2 60
[ "$rc" -eq 2 ] || say_bad "$row: exit $rc"

row="5 parts of a file"
run parts 3 60 tests/test_parts.py:1/2 tests/test_parts.py:2/2 tests/test_good.py
[ "$rc" -eq 0 ] || say_bad "$row: exit $rc"
[ "$said" = "ROWS ok: tests/test_parts.py:1/2: == 1 passed in 0.10s ==
ROWS ok: tests/test_parts.py:2/2: == 2 passed in 0.10s ==
ROWS ok: tests/test_good.py: == 3 passed in 0.10s ==" ] || say_bad "$row: $said"
[ -s "$OUT/rows-test_parts-1-2.log" ] && [ -s "$OUT/rows-test_parts-2-2.log" ] || say_bad "$row: no log each"

# refused NAMED FILE... - the list is wrong use, NAMED is said, nothing ran.
refused() {
  named=$1
  shift
  run "lacks$#" 3 60 "$@"
  [ "$rc" -eq 2 ] || say_bad "$row: exit $rc for $*"
  has "$named"
  [ -z "$(ls "$MEET")" ] || say_bad "$row: rows ran for $*"
}

row="6 a part is missing"
refused "tests/test_parts.py:3/3" tests/test_parts.py:1/3 tests/test_parts.py:2/3
refused "tests/test_parts.py:1/2" tests/test_good.py tests/test_parts.py:2/2 tests/test_red.py
refused "tests/test_parts.py:3/2" tests/test_parts.py:1/2 tests/test_parts.py:2/2 tests/test_parts.py:3/2 tests/test_good.py

[ "$bad" -eq 0 ] && echo "check-rows-side-by-side: 6 rows good"
exit $bad
