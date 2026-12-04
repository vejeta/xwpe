#!/bin/sh
# check-editor-tmpdir.sh -- every door that starts an editor gives it a TMPDIR of its own.
#
# The editor makes its temporary folder below $TMPDIR.  A row's editor that
# inherited the machine's $TMPDIR would make its folder, and the debuggers'
# and language servers' folders below it, in a place no row removes.  The
# one way a test starts an editor is a door of tests/gui_owner.py:
# Editor.start (graphical), Terminal.start (a terminal) and Terminal.run
# (a run to completion).  Each door:
#
#   1. asks the owner for a folder of its own (owner.editor_tmp()),
#   2. puts it in the editor's environment (env["TMPDIR"] = ..., or through
#      _terminal_editor_env, which does), and
#   3. hands it to the owner, which removes it at the row's end after the
#      process sweep (note_editor_tmp, or edtmp= given to _run_bounded).
#
# A door is a function that starts a process of the kind "xwpe", "wpe" or
# "wpe-run".  The scan names a door that lacks any of the three, and fails
# when it finds fewer than three doors (a scanner that sees nothing is not a
# check).  tests/test_gui_owner.py runs the doors and shows the value each
# editor really gets.
#
#   check-editor-tmpdir.sh [--file gui_owner.py] [--selftest]
#
# Exit: 0 clean, 1 offenders or a blind scanner.

SRCDIR=${srcdir:-.}
HERE=$(dirname "$0")
FILE=
DOORS_MIN=3

while [ $# -gt 0 ]; do
  case $1 in
    --file) shift; FILE=$1 ;;
    --selftest) ;;
    *) echo "check-editor-tmpdir: unknown argument $1" >&2; exit 1 ;;
  esac
  shift
done

. "$HERE/workdir.sh"
work_dir editor-tmpdir 1

if [ -z "$FILE" ]; then
  FILE=$SRCDIR/tests/gui_owner.py
  [ -f "$FILE" ] || FILE=$HERE/gui_owner.py
fi

# Print "door <name> <n-missing-words>" lines: "offender" for a door that lacks
# a step, "door" for each door seen.
scan() {
  awk '
    function judge(   door, missing) {
      if (name == "") return
      door = (body ~ /(owner\.launch|_run_bounded)\(/) && (body ~ /"(xwpe|wpe|wpe-run)"/)
      if (!door) return
      doors++
      missing = ""
      if (body !~ /editor_tmp\(\)/) missing = missing " editor_tmp()"
      if (body !~ /\["TMPDIR"\][ ]*=/ && body !~ /_terminal_editor_env\(/) missing = missing " TMPDIR-in-env"
      if (body !~ /note_editor_tmp\(/ && body !~ /edtmp=edtmp/) missing = missing " note_editor_tmp"
      if (missing != "") print "offender: " FILENAME ": " name " lacks:" missing
    }
    /^[ ]*def [A-Za-z_0-9]+/ {
      judge()
      name = $2; sub(/\(.*/, "", name)
      body = ""
    }
    /^class / { judge(); name = ""; body = "" }
    { body = body "\n" $0 }
    END { judge(); print "doors " doors + 0 }
  ' "$1"
}

verdict() {
  out=$(scan "$1")
  doors=$(printf '%s\n' "$out" | sed -n 's/^doors //p')
  bad=$(printf '%s\n' "$out" | grep '^offender: ')
  if [ -n "$bad" ]; then
    printf '%s\n' "$bad"
    echo "check-editor-tmpdir: FAIL (a door that starts an editor must give it a TMPDIR of its own)"
    return 1
  fi
  if [ "${doors:-0}" -lt "$DOORS_MIN" ]; then
    echo "check-editor-tmpdir: FAIL (found ${doors:-0} doors in $1, expected at least $DOORS_MIN: the scanner is blind)"
    return 1
  fi
  return 0
}

selftest() {
  GOOD_DOORS='
class Editor:
    def start(owner, binary):
        edtmp = owner.editor_tmp()
        env["TMPDIR"] = edtmp
        owned = owner.launch([binary], env, "xwpe")
        owner.note_editor_tmp(owned, edtmp)

class Terminal:
    def start(owner, binary):
        edtmp = owner.editor_tmp()
        env = _terminal_editor_env(owner, edtmp)
        owned = owner.launch([binary], env, "wpe")
        owner.note_editor_tmp(owned, edtmp)

    def run(owner, binary):
        edtmp = owner.editor_tmp()
        env = _terminal_editor_env(owner, edtmp)
        return _run_bounded(owner, [binary], env, "wpe-run", edtmp=edtmp)
'
  printf '%s\n' "$GOOD_DOORS" > "$WORK/good.py"
  # the same file with one door's TMPDIR override removed (the machine's reaches the editor)
  printf '%s\n' "$GOOD_DOORS" | awk '/env\["TMPDIR"\] = edtmp/ { next } /edtmp = owner.editor_tmp\(\)/ && ++n == 1 { next } { print }' > "$WORK/no_tmp.py"
  printf '%s\n' "$GOOD_DOORS" | awk '/env = _terminal_editor_env/ && ++n == 2 { print "        env = dict(base)"; next } { print }' > "$WORK/no_env.py"
  printf '%s\n' "$GOOD_DOORS" | awk '/note_editor_tmp/ && ++n == 1 { next } { print }' > "$WORK/no_note.py"
  verdict "$WORK/good.py" >/dev/null || { echo "check-editor-tmpdir: FAIL (selftest: a clean file was refused)"; return 1; }
  for planted in no_tmp no_env no_note; do
    if verdict "$WORK/$planted.py" >/dev/null; then
      echo "check-editor-tmpdir: FAIL (selftest: the planted offence $planted was not seen)"
      return 1
    fi
  done
  return 0
}

# The planted offences are always tried first: a scanner that sees nothing
# must not pass the tree (--selftest only names the intent).
selftest || exit 1
verdict "$FILE" || exit 1
echo "check-editor-tmpdir: ok"
exit 0
