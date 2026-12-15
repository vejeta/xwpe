#!/bin/sh
# check-keymap-docs.sh -- the key reference is the key table's own output.
#
# docs/chapters/keys-generated.texi is what tools/keymap-texi prints;
# docs/chapters/keys-modern-changes.texi is the list of what the Modern style
# did to the keys of the 1.6 CUA style, computed from the frozen dump
# docs/chapters/keys-cua-1.6.txt (never regenerated: it is the record of what
# 1.6 did); docs/chapters/keys-borland-1.6.txt is the Borland dump: it gains
# rows for new actions, and no existing row ever changes, except the ones
# docs/chapters/keys-since-1.6.txt lists as changed in every style.  That is
# what the Borland style must still equal.  This script runs the tool and fails when
# a file differs, so a binding cannot change without the reference changing in
# the same diff.  To update (the tool writes the file itself):
#
#   tools/keymap-texi -o docs/chapters/keys-generated.texi
#   tools/keymap-texi -o docs/chapters/keys-modern-changes.texi \
#       --changes docs/chapters/keys-cua-1.6.txt docs/chapters/keys-since-1.6.txt
#   tools/keymap-texi -o docs/chapters/menus-generated.texi --menus
#
# Environment (set by `make check`): KEYMAP_TEXI, srcdir.
# Exit: 0 equal, 1 different, 77 the tool was not built.

SRCDIR=${srcdir:-.}
TOOL=${KEYMAP_TEXI:-./tools/keymap-texi}
BAD=1
SKIP=77

if [ ! -x "$TOOL" ]; then
  echo "check-keymap-docs: SKIP, $TOOL is not built"
  exit $SKIP
fi

. "$(dirname "$0")/workdir.sh"
work_dir keymap-docs $BAD

status=0

"$TOOL" > "$WORK/keys-generated.texi" || exit $BAD
if ! diff -u "$SRCDIR/docs/chapters/keys-generated.texi" "$WORK/keys-generated.texi" > "$WORK/texi.diff"; then
  echo "check-keymap-docs: FAIL, docs/chapters/keys-generated.texi is not the table's output:"
  cat "$WORK/texi.diff"
  status=$BAD
fi

# The Borland style did not change when the second style became Modern: its
# dump is the frozen 1.6 dump (docs/chapters/keys-borland-1.6.txt) plus the
# control-letter cursor keys, which were code in the editor and are table rows
# now.  A row for a new action may be appended to the dump; any other line
# that appears, and any existing row that goes or changes, fails here.
"$TOOL" --dump borland > "$WORK/borland-all.txt" || exit $BAD
grep -v -e '^Cursor keys | ' -e '^Move mode | ' "$WORK/borland-all.txt" > "$WORK/borland-old.txt"
# The rows every style changed after 1.6 are the one list
# docs/chapters/keys-since-1.6.txt: the frozen dump with that list applied is
# what the table must print.  The canary applies an empty list and must differ,
# so a list that stopped being read cannot pass for a table that did not change.
SINCE="$SRCDIR/docs/chapters/keys-since-1.6.txt"
"$TOOL" --dump-1.6 "$SRCDIR/docs/chapters/keys-borland-1.6.txt" "$SINCE" > "$WORK/borland-expected.txt" || exit $BAD
if ! diff -u "$WORK/borland-expected.txt" "$WORK/borland-old.txt" > "$WORK/borland.diff"; then
  echo "check-keymap-docs: FAIL, the Borland column differs from the frozen 1.6 dump plus keys-since-1.6.txt:"
  cat "$WORK/borland.diff"
  status=$BAD
fi
"$TOOL" --dump-1.6 "$SRCDIR/docs/chapters/keys-borland-1.6.txt" /dev/null > "$WORK/borland-canary.txt" || exit $BAD
if diff -q "$WORK/borland-canary.txt" "$WORK/borland-old.txt" > /dev/null; then
  echo "check-keymap-docs: FAIL, canary: keys-since-1.6.txt changes nothing, so the check does not read it"
  status=$BAD
fi
# The control-letter rows themselves are what the editor did in 1.6 with
# these letters, one by one, so they are held to that list too, and so are the
# cursor block's rows (the arrows, Home, End, the page and word moves, Insert,
# Alt-I and Alt-J, each also with Shift), which were a switch in the editor.
grep '^Cursor keys | ' "$WORK/borland-all.txt" > "$WORK/borland-cursor.txt"
printf '%s\n' \
  'Cursor keys | 16 | Ctrl-P | Cursor up' \
  'Cursor keys | 14 | Ctrl-N | Cursor down' \
  'Cursor keys | 2 | Ctrl-B | Cursor left' \
  'Cursor keys | 6 | Ctrl-F | Cursor right' \
  'Cursor keys | 1 | Ctrl-A | Start of line' \
  'Cursor keys | 5 | Ctrl-E | End of line' \
  'Cursor keys | 20 | Ctrl-T | Delete word right' \
  'Cursor keys | 26 | Ctrl-Z | Delete to end of line' \
  'Cursor keys | 25 | Ctrl-Y | Delete line' \
  'Cursor keys | 4 | Ctrl-D | Delete character' \
  'Cursor keys | 327 | Up | Cursor up' \
  'Cursor keys | 839 | Shift-Up | Cursor up' \
  'Cursor keys | 335 | Down | Cursor down' \
  'Cursor keys | 847 | Shift-Down | Cursor down' \
  'Cursor keys | 330 | Left | Cursor left' \
  'Cursor keys | 842 | Shift-Left | Cursor left' \
  'Cursor keys | 332 | Right | Cursor right' \
  'Cursor keys | 844 | Shift-Right | Cursor right' \
  'Cursor keys | 370 | Ctrl-Left | Word left' \
  'Cursor keys | 882 | Ctrl-Shift-Left | Word left' \
  'Cursor keys | 371 | Ctrl-Right | Word right' \
  'Cursor keys | 883 | Ctrl-Shift-Right | Word right' \
  'Cursor keys | 336 | PgDn | Page down' \
  'Cursor keys | 848 | Shift-PgDn | Page down' \
  'Cursor keys | 328 | PgUp | Page up' \
  'Cursor keys | 840 | Shift-PgUp | Page up' \
  'Cursor keys | 373 | Ctrl-PgDn | End of file' \
  'Cursor keys | 885 | Ctrl-Shift-PgDn | End of file' \
  'Cursor keys | 387 | Ctrl-PgUp | Start of file' \
  'Cursor keys | 899 | Ctrl-Shift-PgUp | Start of file' \
  'Cursor keys | 326 | Home | Start of line' \
  'Cursor keys | 838 | Shift-Home | Start of line' \
  'Cursor keys | 334 | End | End of line' \
  'Cursor keys | 846 | Shift-End | End of line' \
  'Cursor keys | 337 | Ins | Insert/Overwrite' \
  'Cursor keys | 278 | Alt-I | Insert/Overwrite' \
  'Cursor keys | 291 | Alt-J | Special characters' \
  'Cursor keys | 374 | Ctrl-Home | Top of window' \
  'Cursor keys | 886 | Ctrl-Shift-Home | Top of window' \
  'Cursor keys | 372 | Ctrl-End | Bottom of window' \
  'Cursor keys | 884 | Ctrl-Shift-End | Bottom of window' > "$WORK/borland-cursor-1.6.txt"
if ! diff -u "$WORK/borland-cursor-1.6.txt" "$WORK/borland-cursor.txt" > "$WORK/cursor.diff"; then
  echo "check-keymap-docs: FAIL, the Borland control-letter rows differ from what 1.6 did:"
  cat "$WORK/cursor.diff"
  status=$BAD
fi
# The keys of the Size/Move mode were a switch in the window code; each does
# what it did in 1.6 (the cursor keys move the window, Shift or Ctrl with them
# and the page keys resize it, Enter and Esc end the mode).
grep '^Move mode | ' "$WORK/borland-all.txt" > "$WORK/borland-move.txt"
printf '%s\n' \
  'Move mode | 330 | Left | Move window left' \
  'Move mode | 332 | Right | Move window right' \
  'Move mode | 327 | Up | Move window up' \
  'Move mode | 335 | Down | Move window down' \
  'Move mode | 842 | Shift-Left | Narrower' \
  'Move mode | 370 | Ctrl-Left | Narrower' \
  'Move mode | 844 | Shift-Right | Wider' \
  'Move mode | 371 | Ctrl-Right | Wider' \
  'Move mode | 839 | Shift-Up | Shorter' \
  'Move mode | 328 | PgUp | Shorter' \
  'Move mode | 847 | Shift-Down | Taller' \
  'Move mode | 336 | PgDn | Taller' \
  'Move mode | 13 | Enter | Done' \
  'Move mode | 27 | Esc | Leave' > "$WORK/borland-move-1.6.txt"
if ! diff -u "$WORK/borland-move-1.6.txt" "$WORK/borland-move.txt" > "$WORK/move.diff"; then
  echo "check-keymap-docs: FAIL, the Borland move-mode rows differ from what 1.6 did:"
  cat "$WORK/move.diff"
  status=$BAD
fi

# The lists of what Modern did to the 1.6 CUA keys are computed from the frozen
# CUA dump (docs/chapters/keys-cua-1.6.txt, never regenerated) and the table.
"$TOOL" --changes "$SRCDIR/docs/chapters/keys-cua-1.6.txt" "$SINCE" >"$WORK/keys-modern-changes.texi" || exit $BAD
if ! diff -u "$SRCDIR/docs/chapters/keys-modern-changes.texi" "$WORK/keys-modern-changes.texi" > "$WORK/changes.diff"; then
  echo "check-keymap-docs: FAIL, docs/chapters/keys-modern-changes.texi is not the table's output:"
  cat "$WORK/changes.diff"
  status=$BAD
fi

# The menu item tables are the menu table's own output
# (tools/keymap-texi -o docs/chapters/menus-generated.texi --menus).
"$TOOL" --menus > "$WORK/menus-generated.texi" || exit $BAD
if ! diff -u "$SRCDIR/docs/chapters/menus-generated.texi" "$WORK/menus-generated.texi" > "$WORK/menus.diff"; then
  echo "check-keymap-docs: FAIL, docs/chapters/menus-generated.texi is not the menu table's output:"
  cat "$WORK/menus.diff"
  status=$BAD
fi

[ $status = 0 ] && echo "check-keymap-docs: ok"
exit $status
