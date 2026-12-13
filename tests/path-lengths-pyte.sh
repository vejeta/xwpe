#!/bin/sh
# path-lengths-pyte.sh -- the ncurses pyte suite at a long temporary folder.
#
# The pyte half of `make check-path-lengths`.  A row must mean the same
# whatever the folder pytest gives it, so the whole ncurses suite runs once
# with --basetemp and TMPDIR at LENGTH bytes (300 by default: the C side of
# the same lane has a cliff at 246, and every pyte row red at 120 was red at
# 240).  The default lane already covers the short case: pytest's own folder
# is 30 to 40 bytes.
#
#   path-lengths-pyte.sh [--srcdir DIR] [--builddir DIR] [--length N]
#                        [--jobs N] [--sentinels] [--list-expected]
#                        [PYTEST-ARGS...]
#
# --sentinels runs only the rows of tests/path-length-sentinels.txt, one line
# "id|face" each, at the same folder length: the quick leg (make
# check-path-lengths-quick, a few minutes).  The faces are the ways a row
# came to depend on the folder's length: premise, width, pane, title, window,
# gdb-record and farm.  The leg fails when a face has no line, when a line
# names a face that is not in the list, and when a line's id is not collected
# any more ("stale sentinel").  A row found red only at a long folder is
# added to the sentinels in the pass that fixes it.
#
# The python is DIR/tests/.venv/bin/python when it is there, else $PYTHON_BIN,
# else python3 (it needs pyte and pytest).
#
# The folder is made under /var/tmp (or $PATH_LENGTHS_BASE), which is on disk,
# and never inside the build tree: a build that walks up from the test's
# folder finds the tree's own Makefile and sources, and a row then fails for
# where the folder is and not for how long it is (measured: the gdb rows that
# run a program under megabytes of output).  It is padded to exactly LENGTH
# bytes with names of at most 200 bytes (NAME_MAX is 255).  Everything the run
# makes, its output too, is in that one folder and is removed when the script
# ends; a failing run prints the first lines of each failure's assertion.
# HOME and XDG_STATE_HOME stay short: the lane is about the test folder, not
# about where the editor keeps its state.  The harness's own folders (the
# tool farm, the tool home, each editor's TMPDIR <root>/o<N>/edtmp/<n>) are
# in the process's root in TMPDIR, not below the basetemp, so it is TMPDIR="$BASE"
# (suite_env below) that makes them long: the "farm" face of the sentinels
# means the farm at a long path for that reason.  The temporary folder the
# editor makes is below its TMPDIR, so the editor's own files (the
# debugger's pipes, the print copy, a manual page, the assistant's rooms) are
# made at a long path too.  The suites of tests/x11 and tests/wayland run at
# the same length from their own CI step once a display is there
# (tests/run-tests.sh --x11 with PYTEST_ADDOPTS="--basetemp=..." and a long
# TMPDIR as well: --basetemp alone no longer lengthens the editor's TMPDIR).
#
# Live files are left out twice: --ignore-glob='*_live*' drops them from the
# collection, and XWPE_TEST_LIVE is removed from the environment, so the live
# gate of tests/conftest.py (tests/live_gate.py) is in effect for any that
# remain.  The selection is by file name, never -k: a -k "not live" also drops
# every row whose name has "alive" or "outlive" in it.
#
# Rows that are red at a long folder for a reason that is not a test's own
# are named below, by id, with the reason.  They fail here and the lane
# calls them expected: it fails when one of them turns green (remove its
# line), and when any other row fails.  They are never hidden by a shorter
# path.
#
# Where it runs: the whole suite is slow (about an hour at -n 4), so nothing
# runs it on a schedule; start it by hand with `make check-path-lengths-pyte`
# when a reader or an owner of tests/ changes.  The quick leg
# (`make check-path-lengths-quick`) is one step of the build job of
# .github/workflows/linux.yml, which runs when it is dispatched and weekly.
#
# Exit: 0 the suite is green but for the expected rows, 1 a failure, an
# expected row gone green, or no run, 2 a bad call.

SRCDIR=${srcdir:-.}
BUILDDIR=.
LENGTH=300
JOBS=${JOBS:-4}
LIST=0
SENTINELS=0
FACES="premise width pane title window gdb-record farm"
NAME_PART=200
FAILURE_LINES=200
BAD=2

# The expected-red rows: "id|reason" per line.  The jdb row is a product
# question for the screen owner of a box sentence (editor bug or documented
# behaviour); a shorter folder would bury it.  (The title the editor cuts at its head,
# dropping the file name and cutting by bytes, is the other open product
# question, we_wind.c e_std_rahmen: its row is marked as an incoherence in
# tests/test_compile_and_messages.py.)  The contain rows that the 255 byte cut
# of AIContainPathAllow made red are green since that cut is gone.  One stays:
# the dropped-folder note is cut in a 400 byte line (path-buffers class).  The
# hosted rows that once ended on the farm's deny stub, and the hosted row that
# the farm refused for a missing path, passed in a full run at 300 bytes and
# are off the list.
EXPECTED_RED='tests/test_debugger_integration.py::test_jdb_vm_that_cannot_enter_its_directory_says_why|the box that says jdb cannot enter a folder keeps the path and loses the reason when the path is long
tests/test_ai_contain_credentials.py::test_an_engine_in_a_dropped_workspace_folder_is_named_in_the_pane|CONTAIN_NOTE_CUT'

# The reason the line above names by a word (a line is "id|WORD").
REASON_NOTE_CUT="the note that names a dropped engine folder is written into a 400 byte line (we_ai_ui.c ai_ready_say_failed, AI_MODEL_LINE_MAX) and cut at a long folder, so the pane loses the folder's end and the words that follow it; product, path-buffers class (a sentence that holds a path, cut)"

# expected_with_reasons - EXPECTED_RED, a word standing for its full reason.
expected_with_reasons() {
  printf '%s\n' "$EXPECTED_RED" | sed -e "s#|CONTAIN_NOTE_CUT\$#|$REASON_NOTE_CUT#"
}

while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) shift; SRCDIR=$1 ;;
    --builddir) shift; BUILDDIR=$1 ;;
    --length) shift; LENGTH=$1 ;;
    --jobs) shift; JOBS=$1 ;;
    --sentinels) SENTINELS=1 ;;
    --list-expected) LIST=1 ;;
    --) shift; break ;;
    *) break ;;
  esac
  shift
done

if [ $LIST = 1 ]; then
  expected_with_reasons | sed 's/|/  expected red: /'
  exit 0
fi

# The ids of the sentinel file hold [...], which a shell would expand.
set -f

BUILDDIR=$(cd "$BUILDDIR" && pwd) || exit $BAD
SRCDIR=$(cd "$SRCDIR" && pwd) || exit $BAD
SENTINEL_FILE=$SRCDIR/tests/path-length-sentinels.txt
SELECTED=
WORK_BASE=${PATH_LENGTHS_BASE:-/var/tmp}
. "$SRCDIR/tests/workdir.sh"
work_dir path-lengths-pyte 2

# pad_base BASE LENGTH - BASE grown to exactly LENGTH bytes by names of at
# most NAME_PART bytes, made and printed.
pad_base() {
  path=$1
  want=$2
  while [ $((${#path} + 1 + NAME_PART)) -lt "$want" ]; do
    path=$path/$(printf '%*s' "$NAME_PART" '' | tr ' ' a)
  done
  rest=$((want - ${#path} - 1))
  if [ "$rest" -gt 0 ]; then
    path=$path/$(printf '%*s' "$rest" '' | tr ' ' b)
  fi
  mkdir -p "$path" || exit 2
  printf '%s\n' "$path"
}

# finish STATUS - leave the folder removable and end.  Tests of the Go tools
# leave a module cache of read-only folders, which rm -rf cannot remove.
finish() {
  chmod -R u+w "$WORK" 2> /dev/null
  exit "$1"
}

if [ $((${#WORK} + 2)) -gt "$LENGTH" ]; then
  echo "path-lengths-pyte: the work folder $WORK is longer than $LENGTH bytes" >&2
  finish $BAD
fi
BASE=$(pad_base "$WORK/long" "$LENGTH") || finish 2
mkdir -p "$WORK/home" "$WORK/state"

PYTHON=$SRCDIR/tests/.venv/bin/python
[ -x "$PYTHON" ] || PYTHON=${PYTHON_BIN:-python3}
PARALLEL=
if "$PYTHON" -c "import xdist" >/dev/null 2>&1; then
  PARALLEL="-n $JOBS"
fi
WPE=$BUILDDIR/wpe
if [ ! -x "$WPE" ]; then
  echo "path-lengths-pyte: no $WPE; build first" >&2
  finish $BAD
fi

# suite_env COMMAND... - COMMAND in the suite's environment: no keys, no
# display, no live gate, HOME and the state folder short, TMPDIR the long
# base, the editor this build made.
suite_env() {
  env -u OPENAI_API_KEY -u ANTHROPIC_API_KEY -u DISPLAY -u WAYLAND_DISPLAY \
    -u XWPE_TEST_LIVE \
    HOME="$WORK/home" XDG_STATE_HOME="$WORK/state" TMPDIR="$BASE" \
    WPE_BIN="$WPE" "$@"
}

# sentinel_ids - the row ids of the sentinel file, one per line.
sentinel_ids() {
  cut -d'|' -f1 "$SENTINEL_FILE"
}

# check_sentinel_faces - 0 when every face of FACES has a line in the sentinel
# file and every line names a face of FACES; else says which and returns 1.
check_sentinel_faces() {
  faces_status=0
  for face in $FACES; do
    if ! cut -d'|' -f2 "$SENTINEL_FILE" | grep -qxF -- "$face"; then
      echo "path-lengths-pyte: FAIL: no sentinel for the face $face"
      faces_status=1
    fi
  done
  for face in $(cut -d'|' -f2 "$SENTINEL_FILE" | sort -u); do
    case " $FACES " in
      *" $face "*) ;;
      *) echo "path-lengths-pyte: FAIL: the face $face is not one of: $FACES"
         faces_status=1 ;;
    esac
  done
  return $faces_status
}

# check_sentinels_collected - 0 when pytest collects every sentinel id; else
# prints "stale sentinel: ID" for each it does not and returns 1.
check_sentinels_collected() {
  stale_status=0
  files=$(sentinel_ids | cut -d: -f1 | sort -u)
  collected=$WORK/collected.txt
  (
    cd "$SRCDIR" || exit 2
    suite_env "$PYTHON" -m pytest --collect-only -q -p no:cacheprovider $files
  ) > "$collected" 2>&1
  for id in $(sentinel_ids); do
    if ! grep -qxF -- "$id" "$collected"; then
      echo "path-lengths-pyte: FAIL: stale sentinel: $id"
      stale_status=1
    fi
  done
  if [ $stale_status != 0 ]; then
    echo "path-lengths-pyte: what pytest collected:"
    head -n "$FAILURE_LINES" "$collected" | cut -c1-220
  fi
  return $stale_status
}

# expected_ids - the EXPECTED_RED ids this run judges: all of them, or, with
# --sentinels, those the sentinels select (a row that was not run cannot have
# failed).
expected_ids() {
  for id in $(printf '%s\n' "$EXPECTED_RED" | cut -d'|' -f1); do
    if [ $SENTINELS = 0 ] || printf '%s\n' "$SELECTED" | grep -qxF -- "$id"; then
      printf '%s\n' "$id"
    fi
  done
}

TARGETS=tests
if [ $SENTINELS = 1 ]; then
  if [ ! -r "$SENTINEL_FILE" ]; then
    echo "path-lengths-pyte: no $SENTINEL_FILE" >&2
    finish $BAD
  fi
  check_sentinel_faces || finish 1
  check_sentinels_collected || finish 1
  SELECTED=$(sentinel_ids)
  TARGETS=$SELECTED
fi

echo "path-lengths-pyte: the ncurses suite at a $(printf '%s' "$BASE" | wc -c | tr -d ' ') byte folder"
expected_with_reasons | sed 's/^/path-lengths-pyte: expected red: /; s/|/ -- /'

OUT=$WORK/pytest.out
(
  cd "$SRCDIR" || exit 2
  suite_env "$PYTHON" -m pytest -q -rf -p no:cacheprovider $PARALLEL \
      --basetemp="$BASE/pt" \
      --ignore=tests/x11 --ignore=tests/wayland --ignore=tests/eval \
      --ignore=tests/harness --ignore-glob='*_live*' "$@" $TARGETS
) > "$OUT" 2>&1
PYTEST_STATUS=$?
tail -n 5 "$OUT"

if ! grep -qE '^[0-9]+ (passed|failed)|(passed|failed).* in ' "$OUT"; then
  echo "path-lengths-pyte: FAIL: pytest did not finish a run (status $PYTEST_STATUS)"
  finish 1
fi

STATUS=0
# Every FAILED id, with the " - reason" pytest appends cut off.
FAILED=$(sed -n 's/^FAILED \([^ ]*\).*/\1/p' "$OUT")
for id in $FAILED; do
  if printf '%s\n' "$EXPECTED_RED" | cut -d'|' -f1 | grep -qxF -- "$id"; then
    echo "path-lengths-pyte: expected red: $id"
  else
    echo "path-lengths-pyte: FAIL: $id"
    STATUS=1
  fi
done
for id in $(expected_ids); do
  if ! printf '%s\n' "$FAILED" | grep -qxF -- "$id"; then
    echo "path-lengths-pyte: FAIL: $id is expected red and did not fail; remove it from EXPECTED_RED"
    STATUS=1
  fi
done
if [ $STATUS != 0 ]; then
  echo "path-lengths-pyte: the first lines of the assertions that failed:"
  grep -E '^(E  |_____)' "$OUT" | cut -c1-220 | head -n "$FAILURE_LINES"
else
  echo "path-lengths-pyte: ok"
fi
finish $STATUS
