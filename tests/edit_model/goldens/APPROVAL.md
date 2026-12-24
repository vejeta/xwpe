# Four goldens to approve

Each golden is a short key script and what today's `wpe` did with it. Once
approved, the model must agree with it and the editor must keep doing it.
In the pictures `|` is the cursor, `$` ends a line, `~` marks a row that
wraps on into the next one. Every step passed the editor's self-checks.
Approve a golden by adding its line to `APPROVED`; say no and it is
dropped or re-recorded.

## typing_wraps (plain text, Max. Columns 120)

Manual: "After this number of columns a word wrap is performed."

Re-recorded on 2026-11-12, because typing now wraps where the manual
says. The old recording wrapped at the 119th character; this one types
two more characters so that it still reaches the margin.

- A line of 116 characters, cursor at its end. Typing `Z`, `Q`, `R`, `S`:
  they go in, no wrap yet. The line is now 120 characters, as many as
  Max. Columns, and it is still one row.
- Typing `T`, the 121st character: the line wraps at the last blank. The
  first row keeps `w000 ... w021 ` (with its blank) and wraps on;
  `w022xyZQRST` becomes the next row, cursor after the `T`. The file
  still has one line there.
- Home, typing `A` at the start of that second row: `Aw022xyZQRST`.
- On the next line `next`, typing `!` at its end: `next!`.

What changed from the old recording: a row now holds all 120 characters
of Max. Columns, and the wrap comes with the next character typed. Before,
a row took only 118 and the 119th wrapped it.

Decided: as recorded. The blank where the line wrapped stays at the end of
the first row (it is still in the file, between `w021` and `w022`).

## enter_autoindent (C file, auto-indent on)

Manual: "The next (new) line is indented to the beginning of the previous
line." The compatibility chapter says one Ctrl-U takes back a Return and
its indent; this golden does not press Ctrl-U, so it does not show that.

- `    int a = 1;|$` then Return: a new line with four blanks, cursor after
  them: `    |$`. Typing `b` gives `    b|$`.
- Return again: another line `    |$`.
- Home, Return on that line of blanks: an empty line goes in above it and
  the cursor stays at column 0 of the blanks, with no indent added (the
  line above it is now empty).
- Up to the empty line, End (stays at 0), Left, Left: the cursor is in
  `    b` before the `b`. Return: `    $` stays above and `    b` goes down
  with its indent, cursor before the `b`.

Decided: as recorded. A Return leaves the line of blanks it indented as it
was (`    $`), so pressing Return twice leaves trailing blanks in the file.

## backspace_joins (plain text)

Manual: "Backspace: delete a character backwards"; at the start of a line
it joins the line to the one above.

- `one$ two$ $ three four$ five$`. Down to `two`, Backspace: `onetwo$`,
  cursor between `one` and `two`.
- Down to the empty line, Backspace: the empty line goes, cursor at the
  end of `onetwo`. Two more Backspaces: `onet`.
- Down to `three four`, Home, Backspace: `onetthree four$`, cursor after
  `onet`.

## ctrl_y (plain text)

Manual: "Ctrl Y: delete a whole line". The compatibility chapter says the
only line can be taken back by Ctrl-U too; this golden does not press
Ctrl-U, so it does not show that.

- `one$ two two$ three$`, cursor in `two two` at column 2. Ctrl-Y: `two two`
  goes, the cursor stays at column 2 of `three`.
- Ctrl-Y: `three` goes (it was the last line), the cursor goes up to `one`.
- Ctrl-Y on the only line: one empty line with its line break, cursor at
  the start.
- Typing `x`: `x$`.

Decided: the last line of the text always has its line break, so
saving now writes `x` and a newline.

## ctrl_y_only_line (plain text)

- `hello$`. Ctrl-Y: one empty line with its break (`$`), cursor at the
  start. Typing `x`: `x$`.
- Ctrl-U brings back the empty line, a second Ctrl-U brings back `hello$`;
  Ctrl-R deletes it again and leaves the empty line with its break.

## tab_autoindent (settled by the manual)

This is not a golden. The manual (chapter Automatic indentation, and the
same words in help.xwpe_eng) says what Tab does with auto-indent on: blanks
go in at the cursor up to the column where the nearest line above with text
starts; with the cursor already there, up to Auto Ind. Col. columns further
(3 by default, not Tabstops); the blanks behind the cursor are taken off;
between visible characters, or past that column, a tab goes in.

The model follows the manual (a rule from the manual, in screen columns, the
first row of the text counting as a line above), and the editor was made to
do the same: it compared a byte with a column, so a tab in the indent made
Tab put in blanks where a tab belongs, and it never looked at the first row
of the text. tests/test_edit_model_tab_indent.py runs both on the same
text. Nothing is left to decide.

# Goldens of the selection block mode and the trim of an auto-indent

Recorded on the tree with Options > Editor > SelEction blocK (Options2 bit
0x400) or Trim Auto-indent (0x800) on. They are not in `APPROVED`: a CUA
user decides first. `[` and `]` mark the selection in the pictures.

## sel_typing_replaces (plain text, selection mode)

- `[hello] world$ second line$`, cursor after `hello` (Shift-Right five
  times). Typing `J`: `J| world$`; the selection is gone, one Ctrl-U step.
- Ctrl-U: `hello world`, the selection `[hello]` marked again, cursor after
  it. Ctrl-R: `J| world` again.

## sel_move_collapses

- Shift-Right three times marks `[hel]lo`. Right (no Shift): the mark goes,
  the cursor is after `hell`. Shift-Down marks from there to the same column
  of the next line; Left (no Shift) collapses it again.

## sel_shift_extends_both_ways

- Right, Right, then Shift-Right twice marks `he[ll]o`. Shift-Left twice
  gets back to the start; a third Shift-Left turns the selection round
  (`h[e]llo`, cursor now before it) and a fourth makes it `[he]llo`.

## sel_block_all_then_type

- Ctrl-K X marks the whole text. Typing `x` leaves `x|$`. Ctrl-U brings all
  three lines back and the whole text marked.

Decided: as recorded again. The modified count after that Ctrl-U was
`save=116` in the first recording and is `save=56` (after the typed `x` it
is 38 in both). Since 9b76f6f2 (9 December, "Undo typing by the rows it
changed") an Undo adds only the bytes it brings back: 38 plus the 18 bytes
of the text. The window shows its modified mark for either count; only the
number of changes before an autosave differs. The golden was recorded again
with the tree's generator.

Decided 2026-12-24, by the coordinator: Undo of a replaced selection puts the
cursor back where it was before the key. Ctrl-K X had left it at the start of
the text, so it is there after Ctrl-U (`y=0 x=0`). The recording approved on
2026-12-22 had it at the start of the second line (`y=1 x=0`), behind the first
piece of the text that came back. Only that cursor changed.

## sel_block_line_then_type

- Down, then Ctrl-K L marks the line `two two` with its line break. Typing
  `L` replaces it: `one$ L|three$`, so `L` joins the line below.

## sel_delete_backspace

- `[hel]lo world`: Delete leaves `lo world`, cursor at the start; Shift-Right
  twice and Backspace leave ` world`. Neither key takes a character beside
  the selection.

## sel_ctrl_k_b_in_selection_mode

- Ctrl-K B at `he|llo`, Right three times, Ctrl-K K: the block
  `he[llo]`. Typing `!` leaves `he!| world`.

Decided (D98): only a selection made with Shift or the mouse collapses on a
plain move. A block Ctrl-K B started stays open until Ctrl-K K, as in Turbo
Pascal.

## sel_undo_restores_selection

- Shift-Down, Shift-Right twice marks `[hello world$ se]cond line$` (two
  lines). Return replaces it by one line break: `$ cond line$ third$`, cursor
  at the start of the second line, one step. Ctrl-U brings back both lines
  and the selection; Ctrl-R breaks the line again.

Decided: as recorded again, for the reason given under
sel_block_all_then_type: the modified count after Ctrl-U is `save=50` (it
was 90) and after Ctrl-R `save=65` (it was 137).

Decided 2026-12-24, by the coordinator: after Ctrl-U the cursor is at the end
of the selection it was at (`y=1 x=2`), so a Shift key goes on from there. The
recording approved on 2026-12-22 had it inside the selection (`y=1 x=0`). Only
that cursor changed.

## sel_tab_one_line_replaces

- `h[el]lo`: Tab replaces the two letters by a tab. Home, Shift-Down marks
  two lines (the second only at its column 0); Tab then indents the first
  line as Ctrl-K I does, in one step, and the selection stays. Nothing is
  typed over it. The cursor stays at the end of the selection (`y=1 x=0`), so
  the next Shift-Down goes on from there.

Decided 2026-12-24, by the coordinator: the cursor stays on its character. The
recording approved on 2026-12-22 had the cursor behind the new blanks (`y=0
x=4`), inside the selection, because Ctrl-K I took it to the last line it
shifted wherever it had been. Only the cursor of the last step changed.

## sel_overwrite_replaces

- Overwrite mode (Ins off), `[hel]lo`: typing `Z` gives `Z|lo world`. The
  `l` after the selection is not overwritten.

## enter_autoindent_trim (C file, auto-indent on, Trim Auto-indent on)

- `    int a = 1;|$`, Return: a line of four blanks. Typing `b` keeps them
  (`    b`). Return: a new line of four blanks. Return again: the line of
  four blanks is emptied and a new one of four blanks stands below. Up: the
  last line of blanks is emptied, in the same step as the key. Down.
  Result: `    int a = 1;$ $     b$ $ $` with the indent kept only on the line
  typed on; every empty line is empty.

Decided: as recorded. Ctrl-U after Up brings the four blanks back with the
cursor move (one step). After it the blanks are no longer taken off when
the cursor leaves again.

## Save and the final line break (tests/test_selection_mode.py)

These are not traces: the file on disk is what they show.

- save_keeps_no_final_newline (Keep Final newline on): a file `a\nb` with no
  final line break is saved as `a\nb`. With it off (Borland), as `a\nb\n`.
- save_empty_stays_empty (on): an empty file is saved empty. Off: `\n`.
  Decided: as recorded. The second is the one odd case the editor has
  always had.
- save_new_file_as_typed (on): a new file in which `q` was typed is saved
  as `q`. Off: `q\n`.

## ctrl_y, and the only line

Done: the line owner keeps the break of the last line (see ctrl_y and
ctrl_y_only_line above).

## Line endings: four goldens offered

Not in `APPROVED`: they are offered. A trace shows the rows, the cursor,
the modified count and, when it is not LF, the file's line-ending style
(`eol=crlf`); the bytes written are not in a trace, so each golden names the
row of `tests/test_line_endings.py` that reads them from the disk. The model
agrees with all four.

## save_crlf_roundtrip (plain text)

- `a CR LF b CR LF`. The file is CRLF (`eol=crlf`), its rows hold no
  carriage return. `x` typed on the first row, then Save: the disk is
  `xa CR LF b CR LF`.

Decided: as recorded. The file stays CRLF as read; the original did the
same (it read any file with a carriage return as DOS).

## save_mixed_untouched (plain text)

- `a CR LF b LF c CR LF`. One break is not CR LF, so the file is LF and
  every carriage return is a byte of its row (the trace writes it `\x0d`,
  the screen `^M`). `x` typed, then Save: only the first row changes on disk
  (`xa CR LF b LF c CR LF`).

Decided: as recorded. The original made this whole file CRLF on its first
Save; this keeps each line as it was, so Save changes only the lines you
changed.

## save_lone_cr_kept (plain text)

- `a CR b LF`. The carriage return is not before a line break, so it stays
  in the row (`a^Mb`). `x` typed, then Save: `xa CR b LF` on disk.

Decided: as recorded. The original dropped the carriage return; this writes
it back where it was.

## eol_toggle_to_lf (plain text)

- File > Line Breaks on the CRLF file `a CR LF b CR LF`: the style is LF at
  once, the window counts one changed line (`save=10`) and the change is one
  undo step (`ud=1`). Save writes `a LF b LF` and clears the count.

Decided 2026-12-24: one Undo step. The recording approved on 2026-12-22
made no undo step (`ud=0`), and in a file with mixed line breaks Ctrl-U
after the command then dropped the whole Undo list. Now Ctrl-U gives
the style back, with each `^M` where it was, and goes on to the changes
before it.

## Line commands, Modern style: two goldens offered

Both are recorded with the Modern keys (`style modern` in the script). The
manual is docs/chapters/editor.texi, "Comment, move and copy lines".

## comment_toggle_c_lines (C file, Modern style)

- `int main(void) / { / "    int a = 1;" / (blank) / "    return a;" / }`.
  Down twice, Ctrl-/ on the third line: `    /* int a = 1; */`, the
  language's pair. Ctrl-/ again takes it off. Each is one undo step.
- Shift-Down three times, selecting from the third line to the start of
  the `}` line (`}` is touched by one character). Ctrl-/ marks the three
  lines that are not blank at the column they share, which is column 0
  because `}` has no indent: `/*     int a = 1; */`, the blank line is left
  alone, `/*     return a; */`, `/* } */`. Ctrl-/ again takes all three off.
  Ctrl-Z puts the marks back in one step.
- The cursor stays on its character and the selection on its lines. The
  first Ctrl-/ with the cursor at the start of the indented line leaves it
  at `x=0`. Then the cursor goes six columns right and Shift-Down selects
  from `y=2 x=6`. Ctrl-/ keeps the selection on the same text: it begins at
  `x=9` (the three bytes of `/* ` went in before it) and ends at `y=5 x=7`,
  the cursor with it, so a Shift key goes on extending the same selection.
  The second Ctrl-/ gives `x=6` and `x=1` back. Ctrl-Z leaves the cursor
  and the selection as they were before the command, the commented text
  (`y=5 x=7`, `mb=2,9`), and Ctrl-Y as they were after it (`y=5 x=1`,
  `mb=2,6`). Shift-Up then shortens the same selection to `y=4`.

Decided: as recorded. This follows the decision that a line command keeps
the cursor on its text and the block on its lines (the design's row 2).

## move_line_down_with_breakpoint (C file, Modern style)

- `int a; / int b; / int c; / int d;`, a breakpoint on `a` (row 0) and on
  `c` (row 2), cursor on `a`.
- Alt-Down: `b a c d`, the cursor on `a` (row 1), the breakpoints go with
  their lines (rows 1 and 2, the dump lists them as `2,1`). Alt-Down again:
  `b c a d`, breakpoints on rows 1 and 2. Ctrl-Z puts back the first move
  only. One key, one undo step.
- Ctrl-Shift-Alt-Down on the line `a`: a copy of it below, cursor on the
  copy, and the copy has no breakpoint (the breakpoints stay on the first
  `a`, row 1, and on `c`, now row 3).

Decided: as recorded. A breakpoint travels with its line (the design's
rule `line_identity`) and a copy carries none.
