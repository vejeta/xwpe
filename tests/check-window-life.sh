#!/bin/sh
# check-window-life.sh -- who frees a window that ended.
#
# A window the user closes is not freed at once: it is parked, marked and
# poisoned, until e_window_reap frees it at a place where no action that could
# still hold the window is on the C stack.  There are exactly two such places:
# the top of the editor's main loop (main in we_main.c) and the last step
# before the editor exits (e_quit in we_fl_fkt.c).  A reap from anywhere else,
# a key loop or a dialog above all, would free a window a caller up the stack
# still holds.
#
#   check-window-life.sh [--srcdir DIR] [--selftest]
#
# It lists every call of e_window_reap outside its owner (we_winkind.c) with
# the function that makes it, and fails unless the list is exactly
# we_fl_fkt.c:e_quit and we_main.c:main.  --selftest feeds fixtures with the
# reap moved into a key loop, with a third reap added and with no reap at
# all, and files that must pass.

SRCDIR=${srcdir:-.}
HERE=$(dirname "$0")
SELFTEST=0

while [ $# -gt 0 ]; do
  case $1 in
    --srcdir) shift; SRCDIR=$1 ;;
    --selftest) SELFTEST=1 ;;
    *) echo "check-window-life: unknown argument $1" >&2; exit 1 ;;
  esac
  shift
done

. "$HERE/workdir.sh"
work_dir window-life 1

# The one blanker of comments and literals (tests/blank-c.awk).
BLANK_C=$(cat "$HERE/blank-c.awk")

EXPECTED="we_fl_fkt.c:e_quit
we_main.c:main"

# A function starts at a line that begins in column 0 with a name and an open
# parenthesis and does not end the statement there; the reap is attributed to
# the last such name before it.
SCAN_AWK='
FNR == 1 { blank_incom = 0; fn = "" }
{
  line = blank_c($0, 0)
  if (line ~ /^[A-Za-z_]/ && line ~ /[(]/ && line !~ /;[ \t]*$/) {
    head = line
    sub(/[(].*/, "", head)
    n = split(head, words, /[^A-Za-z0-9_]+/)
    while (n > 0 && words[n] == "") n--
    if (n > 0) fn = words[n]
  }
  if (line ~ /(^|[^A-Za-z0-9_])e_window_reap[ \t]*[(]/)
    print file ":" fn
}
'

# scan_dir DIR: "file:function" of every reap in the .c files of DIR outside
# the owner, sorted; the number of files read goes to $WORK/count.
scan_dir() {
  for f in "$1"/*.c; do
    [ -f "$f" ] || continue
    case ${f##*/} in we_winkind.c) continue ;; esac
    awk -v file="${f##*/}" "$BLANK_C""$SCAN_AWK" "$f"
  done | sort > "$WORK/found"
  ls "$1"/*.c | wc -l | tr -d ' ' > "$WORK/count"
}

selftest_failed=0
selftest_case() {
  what=$1 dir=$2 want=$3
  scan_dir "$dir"
  got=$(cat "$WORK/found")
  if [ "$got" = "$want" ]; then
    echo "ok: $what"
  else
    echo "FAIL: $what: got [$got] want [$want]"
    selftest_failed=1
  fi
}

selftest() {
  good=$WORK/fx-good
  moved=$WORK/fx-moved
  extra=$WORK/fx-extra
  none=$WORK/fx-none
  mkdir -p "$good" "$moved" "$extra" "$none"
  printf '%s\n' 'int main(int argc, char **argv)' '{' ' do {' '  e_window_reap(cn);' ' } while (1);' '}' > "$good/we_main.c"
  printf '%s\n' 'int e_quit(FENSTER *f)' '{' ' e_window_reap(cn);' ' WpeExit(0);' '}' > "$good/we_fl_fkt.c"
  printf '%s\n' '/* e_window_reap( in a comment */' 'int e_eingabe(ECNT *e)' '{' ' return 0;' '}' > "$good/we_edit.c"
  printf '%s\n' 'int e_eingabe(ECNT *e)' '{' ' e_window_reap(e);' ' return 0;' '}' > "$moved/we_edit.c"
  printf '%s\n' 'int main(int argc, char **argv)' '{' '}' > "$moved/we_main.c"
  printf '%s\n' 'int e_quit(FENSTER *f)' '{' ' e_window_reap(cn);' '}' > "$moved/we_fl_fkt.c"
  cp "$good/we_main.c" "$extra/we_main.c"
  cp "$good/we_fl_fkt.c" "$extra/we_fl_fkt.c"
  printf '%s\n' 'static void box(FENSTER *f)' '{' ' e_window_reap(f->ed);' '}' > "$extra/we_box.c"
  printf '%s\n' 'int main(int argc, char **argv)' '{' '}' > "$none/we_main.c"
  selftest_case "the two places pass" "$good" "$EXPECTED"
  selftest_case "a reap in a key loop is named" "$moved" "we_edit.c:e_eingabe
we_fl_fkt.c:e_quit"
  selftest_case "a third reap is named" "$extra" "we_box.c:box
we_fl_fkt.c:e_quit
we_main.c:main"
  selftest_case "no reap in the main loop is seen" "$none" ""
  if [ $selftest_failed = 0 ]; then
    echo "check-window-life: selftest ok"
    return 0
  fi
  echo "check-window-life: FAIL (selftest)"
  return 1
}

if [ $SELFTEST = 1 ]; then
  selftest
  exit $?
fi

scan_dir "$SRCDIR"
scanned=$(cat "$WORK/count")
found=$(cat "$WORK/found")
status=0
if [ "${scanned:-0}" -eq 0 ]; then
  echo "check-window-life: FAIL: no source file was read under $SRCDIR (the scan is blind)"
  status=1
fi
if [ "$found" != "$EXPECTED" ]; then
  echo "check-window-life: FAIL: e_window_reap must be called in exactly two places, main's loop (we_main.c) and e_quit (we_fl_fkt.c); found:"
  printf '%s\n' "$found" | sed 's/^/  /'
  status=1
fi
selftest_out=$(sh "$0" --selftest 2>&1) \
  || { echo "check-window-life: FAIL: canary: the scan is blind (run $0 --selftest)"; printf '%s\n' "$selftest_out" | sed 's/^/  | /'; status=1; }
[ $status = 0 ] && echo "check-window-life: ok ($scanned files)"
exit $status
