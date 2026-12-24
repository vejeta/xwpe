#!/bin/sh
# check-program-end.sh -- one place tells that a program ended under the user.
#
# A program he types to in Messages can end at any moment, and what he types
# on must not land in his source (e_told_program_*, we_edit.c).  Each debugger
# says the end in words of its own, in a line or in a box, and a site that had
# to remember to tell the owner was forgotten twice.  So:
#
#   E1  e_told_program_end is called in e_d_session_end (we_debug.c), which
#       every end of a session passes, and in e_run_with_pty (we_prog.c), and
#       nowhere else.
#   E2  e_told_program_forget, which says that the end was his own, is called
#       in e_d_quit_his and nowhere else but its own file.
#   E3  no function of we_debug.c opens a box and then ends the session with
#       the words of a program's end: e_d_end_in_box ends it first.
#
#   check-program-end.sh [--srcdir DIR]
# Exit: 0 clean, 1 an offender or a blind scan.

SRCDIR=${srcdir:-.}
[ "$1" = --srcdir ] && SRCDIR=$2
W=$(mktemp -d "${TMPDIR:-/tmp}/program-end.XXXXXX") || exit 1
trap 'rm -rf "$W"' EXIT HUP INT TERM

# calls FILE: "function name" for each call the rules ask about; a definition
# starts in the first column and is followed by its brace.
calls() {
  awk '
    /^[A-Za-z_].*\(/ && !/;[ \t]*$/ { name = $0; sub(/\(.*/, "", name); sub(/.*[ *]/, "", name); fn = name; next }
    /^}/ { fn = "" }
    fn != "" && !/^[ \t]*\*/ && !/^[ \t]*\/\*/ {
      if ($0 ~ /e_told_program_end[ \t]*\(/)    print fn, "end"
      if ($0 ~ /e_told_program_forget[ \t]*\(/) print fn, "forget"
      if ($0 ~ /(e_error|e_d_error)[ \t]*\(.*(ERR_PROGEXIT|ERR_PROGTERM|E_D_EXIT_)/) print fn, "box"
    }' "$1"
}

# judge DEBUG PROG OTHERS...: the offenders, one a line.
judge() {
  debug=$1; prog=$2; shift 2
  [ "$(calls "$debug" | grep -c '^e_d_session_end end$')" = 1 ] || echo "E1: we_debug.c: e_d_session_end does not call e_told_program_end once"
  [ "$(calls "$prog" | grep -c '^e_run_with_pty end$')" = 1 ] || echo "E1: we_prog.c: e_run_with_pty does not call e_told_program_end once"
  [ "$(calls "$debug" | grep -c '^e_d_quit_his forget$')" = 1 ] || echo "E2: we_debug.c: e_d_quit_his does not call e_told_program_forget once"
  calls "$debug" | grep -vxE 'e_d_session_end end|e_d_quit_his forget' | sed 's/^/E1-E3: we_debug.c: /'
  calls "$prog" | grep -vx 'e_run_with_pty end' | sed 's/^/E1-E3: we_prog.c: /'
  for f in "$@"; do calls "$f" | sed "s|^|E1-E3: $(basename "$f"): |"; done
}

others=$(ls "$SRCDIR"/we_*.c | grep -vE '/we_(debug|prog|edit)\.c$')
judge "$SRCDIR/we_debug.c" "$SRCDIR/we_prog.c" $others > "$W/found"

# The canaries: a site that tells the end by itself, one that opens the box
# itself, and a session's end that forgot the call are each found.
awk '{ print } /^static void e_d_say_program_exited\(/ { d = 1 } d && /^{/ { print " e_told_program_end();"; d = 0 }' "$SRCDIR/we_debug.c" > "$W/one.c"
awk '{ print } /^static void e_d_say_program_exited\(/ { d = 1 } d && /^{/ { print " e_error(e_d_msg[ERR_PROGTERM], 0, f->fb);"; d = 0 }' "$SRCDIR/we_debug.c" > "$W/two.c"
grep -v '^ *e_told_program_end();' "$SRCDIR/we_debug.c" > "$W/three.c"
for canary in one two three; do
  judge "$W/$canary.c" "$SRCDIR/we_prog.c" > "$W/seen"
  [ -s "$W/seen" ] || echo "canary $canary is not found: the scan is blind" >> "$W/found"
done

if [ -s "$W/found" ]; then
  cat "$W/found"
  echo "check-program-end: FAIL"
  exit 1
fi
echo "check-program-end: ok, one place tells a program's end"
