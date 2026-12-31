"""An executable model of editing in ``wpe``: what each key of the key loop
does to the text, the cursor, the block marks, the undo lists, the modified
count and the file on disk.

The model is a function: ``apply(state, action)`` returns a new state and
never changes the one it was given.  A test runs the model beside the editor
(``lockstep.py``) and reads every difference as a finding, so the model has
to say, for each thing it predicts, where that prediction comes from.  Every
rule below carries its source:

``manual``
    the 1990s help text (``help.xwpe_eng``) or the manual's chapters
    (``docs/chapters/editor.texi``): what a user was told the editor does.
``chapter``
    ``docs/chapters/compatibility.texi``: a deliberate change from the
    original, recorded with its reason.
``decision``
    the user's word, recorded in the design before its chapter entry is
    written (one Ctrl-U per user action, 2026-11-12).
``golden``
    an approved golden trace (``goldens/APPROVED``).
``design``
    the edit-model design's own choice where no text above says anything
    (Undo as a snapshot of the cursor): a prediction, not a specification.
``code``
    read from the C source where nothing else says what is right.  An
    agreement on such a rule is regression only, never evidence; a
    disagreement is ``unspecified`` and goes to the user's list.

The rows of a window are kept as the editor keeps them: a row of bytes that
ends either with a line break (``H``, hard) or soft-wrapped into the next row
(``S``).  The primitives that change them (insert, delete, split, the line
owner's insert and delete) are modelled at that level so a wrap or a reflow
lands where the editor's does; the user-level rules are written over them.

Blocks, the clipboard, Search > Replace and the option dialog are in
``blocks.py``, which registers its rules here.  Not modelled: Find and Search
again, Go to Line, a second window, the mouse, and the files Ctrl-K R and W
read and write; those keys are not actions of this model.
"""
import difflib
import unicodedata

HARD = "H"
SOFT = "S"
EOL_LF = "lf"        # the line-ending styles the dump names (eol=)
EOL_CRLF = "crlf"
WR = 0x0A          # the byte that ends a hard row
NUL = 0x00
TAB = 0x09
SPACE = 0x20
DASH = 0x2D
HASH = 0x23
BRACE_OPEN = 0x7B
UTF8_CONT_MASK = 0xC0
UTF8_CONT = 0x80
INVALID_BYTE_COLS = 4     # a byte that is no character shows as \xnn
UTF8_CONTINUATION_MIN = 0x80
UTF8_LEAD_MIN = 0xC0
UTF8_LEAD_END = 0xFE
# The bytes a lead byte announces: (mask, value, length) per kind of lead.
UTF8_LEADS = ((0xE0, 0xC0, 2), (0xF0, 0xE0, 3), (0xF8, 0xF0, 4))
ASCII_MAX = 0x7F
CONTROL_MAX = 0x1F   # bytes below a space show as two columns (^X)

# What a line counts toward the modified count, and a character (we_buffer.h).
SAVE_PER_LINE = 10
SAVE_PER_CHAR = 1

# f->ins: bit 0 is insert mode, bit 1 Alt-J's literal mode; 8 a locked window.
INS_INSERT = 1
INS_LITERAL = 2
INS_READONLY = 8
# f->flg bit 0: auto-indent is on for this window.
FLG_AUTOINDENT = 1

# The option defaults (we_main.c) and the undo list's one extra step.
DEFAULT_TABN = 8
DEFAULT_MAXCOL = 120
# The markers a window has, 0 to 9 (edit.h, E_MARKERS).
MARKER_COUNT = 10
DEFAULT_AUTOINDENT_COL = 3
DEFAULT_NUMUNDO = 10
DEFAULT_MAXCHG = 999
UNDO_EXTRA_STEPS = 1

# ---- sources and rules -------------------------------------------------------

SOURCE_MANUAL = "manual"
SOURCE_CHAPTER = "chapter"
SOURCE_DECISION = "decision"
SOURCE_GOLDEN = "golden"
SOURCE_DESIGN = "design"
SOURCE_CODE = "code"
SOURCES = (SOURCE_MANUAL, SOURCE_CHAPTER, SOURCE_DECISION, SOURCE_GOLDEN,
           SOURCE_DESIGN, SOURCE_CODE)
# Sources that say what is right: a disagreement where only these predicted
# the field is the editor's.  The others predict without specifying.
SPECIFYING_SOURCES = (SOURCE_MANUAL, SOURCE_CHAPTER, SOURCE_DECISION)

# The fields a rule decides, as the lockstep compares them.
F_TEXT = "text"
F_CURSOR = "cursor"
F_MARKS = "marks"
F_ANCHOR = "anchor"
F_MODE = "mode"
F_SAVE = "save"
F_STEPS = "steps"
F_BREAKPOINTS = "breakpoints"
F_DISK = "disk"
F_AUTOSAVE = "autosave"
F_BOX = "box"            # a message box the action opens, by its text
F_CLIP = "clipboard"     # the text of the clipboard window
F_MARKERS = "markers"    # the ten markers Ctrl-K 0..9 set
F_STATUS = "status"      # what the status row says after the key
F_EOL = "eol"            # the file's line-ending style, lf or crlf
F_FIND = "find-mark"     # the find hit's start and end, (row, column) each
FIELDS = (F_TEXT, F_CURSOR, F_MARKS, F_ANCHOR, F_MODE, F_SAVE, F_STEPS,
          F_BREAKPOINTS, F_DISK, F_AUTOSAVE, F_BOX, F_CLIP, F_MARKERS, F_STATUS,
          F_EOL, F_FIND)
# The find hit when none is shown: the editor marks one only while Replace
# asks about it, and a walk puts every question away before it compares.
NO_FIND_MARK = ((-1, -1), (-1, -1))

# What the status row says when Undo or Redo has nothing to take back (edit.h
# E_SAY_NO_UNDO, E_SAY_NO_REDO); it was an Error box before the menus said it.
STATUS_NO_UNDO = "No more Undo"
STATUS_NO_REDO = "No more Redo"
# The box Save raises in a window closed to changes: the write owner
# (we_write.c write_failed_head) names the file and says it is read-only; the
# words after the name are the same for every file name.
BOX_SAVE_FAILED = "is read-only."
# What the status row says when a command meets a window closed to changes.
STATUS_READ_ONLY = "Read-only window: the text is unchanged"
# What the status row says when an action was refused for want of memory.
STATUS_NOMEM = "was not made, the text is unchanged"


class Rule:
    """One thing the model predicts, the fields it decides, and its source."""

    def __init__(self, name, source, ref, says, fields):
        assert source in SOURCES, source
        self.name = name
        self.source = source
        self.ref = ref
        self.says = says
        self.fields = tuple(fields)

    def __repr__(self):
        return "Rule(%s, %s, %s)" % (self.name, self.source, self.ref)


RULES = {}


def _rule(name, source, ref, says, fields):
    RULES[name] = Rule(name, source, ref, says, fields)


HELP = "help.xwpe_eng"
EDITOR = "docs/chapters/editor.texi"
COMPAT = "docs/chapters/compatibility.texi"
DECIDED_ONE_STEP = "user's decision 2026-11-12: one Ctrl-U per user action"
DECIDED_UNDO_CURSOR = ("decision D283: the editor is right, as 1.5.30a does it "
                       "(REVIEW-undo-layout.md R13); the manual's own words, "
                       "editor.texi:121-128, where it speaks")
DESIGN_ONE_STEP ="DESIGN-edit-model.md 1.4 rule 2: one user action is one step"
# The rules that say, each for its own action, how many steps it is: where
# one of them fired the general design rule is not offered beside it.
ONE_STEP_RULES = ("enter_one_step", "tab_one_step", "backspace_indent_one_step",
                  "indent_one_step", "help_markers_one_step", "help_end_one_step",
                  "replace_one_step", "sel_one_step", "trim_one_step")

# -- characters
_rule("type_insert", SOURCE_MANUAL, HELP + ":602-603",
      "In insert mode a typed character goes in at the cursor and the cursor "
      "moves past it.", (F_TEXT, F_CURSOR))
_rule("type_overwrite", SOURCE_MANUAL, HELP + ":602-603",
      "In overwrite mode a typed character replaces the one under the cursor.",
      (F_TEXT, F_CURSOR))
_rule("overwrite_at_end_inserts", SOURCE_CODE, "we_edit.c:2627",
      "Overwrite at the end of a row inserts.", (F_TEXT, F_CURSOR))
_rule("type_multibyte_inserts", SOURCE_CODE, "we_edit.c:942-947",
      "A character past ASCII is inserted, in overwrite mode too.", (F_TEXT, F_CURSOR))
_rule("wrap_at_max_columns", SOURCE_MANUAL, HELP + ":1578-1580",
      "Typing past Max. Columns wraps the line at a word: a row holds Max. "
      "Columns bytes and the next byte typed wraps it.", (F_TEXT,))
_rule("literal_mode_inserts_controls", SOURCE_CODE, "we_edit.c:937-938",
      "In Alt-J's mode a control key goes into the text as its byte.",
      (F_TEXT, F_CURSOR))
# -- Enter
_rule("enter_splits", SOURCE_MANUAL, HELP + ":589",
      "Return inserts a line break at the cursor.", (F_TEXT,))
_rule("enter_cursor_next_row", SOURCE_CODE, "we_edit.c:2157-2161",
      "After Return the cursor is at the start of the new row.", (F_CURSOR,))
_rule("enter_soft_end_hardens", SOURCE_CODE, "we_edit.c:2144-2145",
      "Return at the end of a soft-wrapped row only ends that row; at the end "
      "of a last line with no line break it also opens the line below.", (F_TEXT,))
_rule("enter_autoindent", SOURCE_MANUAL, HELP + ":2041-2043",
      "With auto-indent the new line is indented to the beginning of the "
      "previous line.", (F_TEXT, F_CURSOR))
_rule("enter_indent_quirks", SOURCE_CODE, "we_edit.c:2072-2080",
      "The indent skips lines starting with '#', reads a leading '{' as "
      "indent, and is written as spaces.", (F_TEXT, F_CURSOR))
_rule("enter_one_step", SOURCE_CHAPTER, COMPAT + ":125-130",
      "Return with its auto-indent is one Ctrl-U.", (F_STEPS,))
# -- Tab
_rule("tab_literal", SOURCE_CODE, "we_edit.c:937",
      "Without auto-indent Tab types a tab character (overwriting in "
      "overwrite mode).", (F_TEXT, F_CURSOR))
_rule("tab_autoindent", SOURCE_MANUAL, EDITOR + ":759-767; " + HELP + ":2038-2046",
      "With auto-indent, Tab in front of or behind the visible text puts "
      "blanks in at the cursor up to the screen column where the nearest row "
      "above with text starts (the first row of the text counts); with the "
      "cursor already there, up to Auto Ind. Col. columns further; the "
      "blanks behind the cursor are taken off; between visible characters, "
      "or past that column, a tab goes in.",
      (F_TEXT, F_CURSOR))
_rule("tab_one_step", SOURCE_DECISION, DECIDED_ONE_STEP,
      "Tab with auto-indent is one Ctrl-U.", (F_STEPS,))
# -- Backspace and Delete
_rule("backspace_char", SOURCE_MANUAL, HELP + ":592-593",
      "Backspace deletes the character before the cursor (a whole UTF-8 "
      "character).", (F_TEXT, F_CURSOR))
_rule("backspace_joins", SOURCE_MANUAL, EDITOR + ":68",
      "Backspace at the start of a line joins it to the line above.", (F_TEXT,))
_rule("backspace_cursor_rows", SOURCE_CODE,
      "we_edit.c e_backspace_empty_row:2073-2089, e_backspace_at_row_start:2112-2124",
      "After a join or an empty line's deletion the cursor is at the end of "
      "the row above, one byte before it when that row is soft.", (F_CURSOR,))
_rule("backspace_autoindent", SOURCE_MANUAL, HELP + ":2055-2058",
      "With auto-indent, Backspace in front of the first visible character "
      "re-indents the line like the last line that started before the cursor.",
      (F_TEXT, F_CURSOR))
_rule("backspace_autoindent_detail", SOURCE_CODE, "we_edit.c:2014-2062",
      "Tabs in the indent become spaces; '#' lines are skipped; with no such "
      "line one byte at column 0 is deleted.", (F_TEXT, F_CURSOR))
_rule("backspace_indent_one_step", SOURCE_DECISION, DECIDED_ONE_STEP,
      "Backspace inside an indent is one Ctrl-U.", (F_STEPS,))
_rule("delete_char", SOURCE_MANUAL, HELP + ":596-597",
      "Delete deletes the character the cursor is on (the line break at the "
      "end of a line).", (F_TEXT, F_CURSOR))
_rule("delete_edges", SOURCE_CODE, "we_edit.c:1006-1007",
      "Delete does nothing at the end of the text; at the end of a soft row it takes the first character of the next.",
      (F_TEXT,))
_rule("reflow_after_delete", SOURCE_CODE, "we_edit.c e_del_nchar, e_del_pull_bytes",
      "A row left soft pulls up from the row below the words that fit the room the delete left, cut after the "
      "last blank or dash that fits in Max. Columns as the file reader cuts, so a word that fits comes up whole; "
      "a word an earlier change left split, or that would fit on the row above, stays as it is.",
      (F_TEXT, F_CURSOR, F_MARKS))
_rule("ctrl_t_word", SOURCE_MANUAL, HELP + ":611",
      "Ctrl-T kills the next word after the cursor.", (F_TEXT,))
_rule("end_of_text_stays", SOURCE_CHAPTER, COMPAT + ":247-253; " + EDITOR + ":58-62",
      "At the end of the text there is no word and no line to the right: "
      "Ctrl-T deletes nothing and Ctrl-Right leaves the cursor where it is.",
      (F_TEXT, F_CURSOR))
_rule("ctrl_t_extent", SOURCE_CODE, "we_edit.c:1233-1244, 2640-2651",
      "Ctrl-T deletes to the start of the next word of the line, on whichever "
      "row that is, line break included.", (F_TEXT, F_CURSOR))
_rule("kill_to_eol", SOURCE_MANUAL, HELP + ":615-617",
      "Ctrl-Z and Ctrl-O Y kill from the cursor to the end of the line.", (F_TEXT,))
_rule("ctrl_y_line", SOURCE_MANUAL, HELP + ":614",
      "Ctrl-Y deletes a whole line.", (F_TEXT,))
_rule("ctrl_y_only_line", SOURCE_CHAPTER, COMPAT + ":265-268",
      "Ctrl-Y on the only line is undoable like any other.", (F_STEPS,))
_rule("ctrl_y_cursor", SOURCE_CODE, "we_edit.c:1250-1255",
      "After Ctrl-Y the cursor stays on its row (the one above at the end).",
      (F_CURSOR,))
_rule("only_line_emptied", SOURCE_CODE, "we_buffer.c buffer_canon_new",
      "Deleting the only line leaves one empty line with its break: the last "
      "line of a text always has its line break.", (F_TEXT,))
_rule("open_row_past_text", SOURCE_CODE, "we_buffer.c e_buffer_open_row; we_edit.c e_char_row_missing",
      "Text put at the row just past the text (where a deletion of the last "
      "row left it) goes on a new empty soft last row; nothing put there "
      "changes nothing.", (F_TEXT,))
# -- the line owner
_rule("owner_marks_rows", SOURCE_CHAPTER, COMPAT + ":137-142",
      "A mark on a deleted row goes to the start of the row that took its "
      "place, or to the end of the file.", (F_MARKS,))
_rule("primitive_marks", SOURCE_CODE, "we_edit.c:2360-2363, 2544-2547; we_buffer.c:1210-1225",
      "Marks inside a row move with inserted and deleted bytes and with the "
      "tail of a split.", (F_MARKS,))
_rule("line_identity", SOURCE_CHAPTER, COMPAT + ":149-158",
      "Breakpoints stay on their code when lines move; a deleted or joined "
      "line's breakpoint goes and comes back with Undo.", (F_BREAKPOINTS,))
# -- cursor
_rule("cursor_keys", SOURCE_MANUAL, EDITOR + ":17-33; " + HELP + ":560-583",
      "Arrows, Home/End, Page keys and the file and window ends move the "
      "cursor as named.", (F_CURSOR,))
_rule("cursor_detail", SOURCE_CODE, "we_edit.c:1084-1287",
      "The arrows keep a column across rows, Left/Right cross row ends, the "
      "word keys stop at word starts, the page keys move by the window.",
      (F_CURSOR,))
_rule("cursor_clamped", SOURCE_CODE, "we_edit.c:2250-2252",
      "The cursor is put back inside its row after each key.", (F_CURSOR,))
_rule("position_on_glyph", SOURCE_MANUAL, EDITOR + ":64-66",
      "The cursor and the block marks stand between characters: on the first "
      "byte of a glyph or at the end of a row, never between the bytes of "
      "one.", (F_CURSOR, F_MARKS, F_ANCHOR))
_rule("anchor_after_key", SOURCE_CODE, "we_edit.c:1073",
      "The Shift-marking anchor is the cursor after every key, before the "
      "clamp.", (F_ANCHOR,))
_rule("shift_marks", SOURCE_MANUAL, HELP + ":623-624; " + EDITOR + ":90",
      "Shift with a cursor key marks a block.", (F_MARKS,))
_rule("shift_marks_detail", SOURCE_CODE, "we_edit.c:1269-1285",
      "The block grows from the anchor: an end at the anchor follows the "
      "cursor, else the block is the anchor-to-cursor span.", (F_MARKS,))
# -- modes
_rule("insert_toggle", SOURCE_MANUAL, HELP + ":602-603",
      "Insert and Alt-I switch insert and overwrite mode.", (F_MODE,))
_rule("alt_j_toggle", SOURCE_MANUAL, HELP + ":605",
      "Alt-J switches the special-character insert mode.", (F_MODE,))
_rule("locked_keeps_text", SOURCE_MANUAL, EDITOR + ":86-94",
      "A file opened read-only keeps its text through every command: typing "
      "and the block Delete, Move and Paste say the text is unchanged.",
      (F_TEXT, F_STATUS,))
_rule("locked_refuses_modes", SOURCE_CODE, "we_edit.c:1240-1258",
      "Insert and Alt-J do nothing in a locked window.", (F_MODE,))
# -- save and autosave
_rule("save_writes_file", SOURCE_MANUAL, HELP + ":699",
      "F2 saves the file (Alt-F2 in the CUA key style).", (F_DISK,))
_rule("save_format", SOURCE_CODE, "we_lineend.c e_eol_write",
      "The file is the rows, with the buffer's line break after each hard "
      "row.", (F_DISK,))
# -- line endings: the buffer's style is decided when the file is read and
# kept with it; the compatibility chapter says so
_rule("eol_detect", SOURCE_DESIGN, "this model: the line-ending owner's rule (we_lineend.c)",
      "A file is CRLF only when every line break in it is CR LF and there is "
      "one; any other file is LF, and a carriage return that is not part of "
      "a CR LF break is a byte of the text, shown ^M.", (F_EOL, F_TEXT))
_rule("eol_kept_on_save", SOURCE_CHAPTER, COMPAT + " Line endings and the frame letter",
      "Save writes the buffer's own line break after every hard row: a CRLF "
      "file stays CRLF, an LF file LF, a carriage return of the text where it "
      "was.", (F_DISK,))
_rule("eol_toggle_marks_modified", SOURCE_MANUAL, EDITOR + " Line breaks",
      "File > Line Breaks gives the file the other style and counts as one "
      "changed line, so the window shows the modified star at once; it is one "
      "undo step, and Ctrl-U gives the style back with each CR where it was.", (F_EOL, F_SAVE, F_STEPS))
_rule("eol_fold_break_cr", SOURCE_CODE, "we_buffer.c e_buffer_eol_set",
      "Giving a file CR LF breaks drops the CR a line keeps right before its "
      "break, so Save writes one CR per break and not two; a CR inside a line, "
      "or at the end of a row that wraps into the next, is text and stays.",
      (F_TEXT,))
_rule("find_mark_at_rest", SOURCE_CODE, "we_block.c e_rep_search_past_hit; we_wind.c:4401",
      "The find hit is marked only while Replace asks about it; after a key "
      "the walk has put the question away and no hit is shown.", (F_FIND,))
_rule("eol_toggle_refused_locked", SOURCE_MANUAL, EDITOR + ":167-171,199",
      "A window closed to changes keeps its style: the command is refused and "
      "the status row says the text is unchanged.",
      (F_EOL, F_SAVE, F_STATUS))
_rule("eol_inserted_text_takes_buffer_style", SOURCE_CHAPTER,
      COMPAT + " Line endings and the frame letter",
      "Text put into the window from a file, the clipboard or a tool is rows "
      "with no style of their own: the buffer's style is what Save writes "
      "after them.", (F_DISK,))
_rule("cr_is_content", SOURCE_CHAPTER, COMPAT + " Line endings and the frame letter",
      "A carriage return that is not part of a CR LF break stays in its row "
      "and shows as ^M.", (F_TEXT,))
_rule("save_fails_read_only", SOURCE_CODE, "probe of F2 in a 0444 file, 2026-11-12",
      "Saving a window that is closed to changes writes nothing and shows the "
      "box <name> is read-only, saying the text is still in the window.",
      (F_DISK, F_BOX))
_rule("modified_count", SOURCE_CODE, "we_edit.c:2110-2114; we_buffer.c:1039",
      "Each changed character counts 1, each line 10; Save sets 0.", (F_SAVE,))
_rule("autosave_asv", SOURCE_MANUAL, HELP + ":1547-1553",
      "With Autosave on, after Max. Changes the text goes to <name>.ASV, the "
      "file itself unchanged.", (F_AUTOSAVE,))
_rule("autosave_threshold", SOURCE_CODE, "we_edit.c:847, 2828-2853",
      "Before the next key, a count above Max. Changes autosaves and sets the "
      "count to 1, also with Autosave off.", (F_SAVE, F_AUTOSAVE))
# -- undo
_rule("undo_text", SOURCE_MANUAL, HELP + ":683; " + EDITOR + ":58-71",
      "Ctrl-U undoes the last change: the text as it was.", (F_TEXT, F_BREAKPOINTS))
_rule("redo_text", SOURCE_MANUAL, HELP + ":686",
      "Ctrl-R undoes the last undo.", (F_TEXT, F_BREAKPOINTS))
_rule("undo_line_cursor", SOURCE_MANUAL, EDITOR + ":117-119",
      "Undo of a deleted line puts the cursor and the block back as they "
      "were.", (F_CURSOR, F_MARKS))
_rule("undo_cursor_where_it_was", SOURCE_DECISION, DECIDED_UNDO_CURSOR,
      "After one Undo the cursor stands where it was before the key that made "
      "the step, whatever the key did.",
      (F_CURSOR,))
_rule("undo_cursor_behind_text", SOURCE_DECISION, DECIDED_UNDO_CURSOR,
      "After the Redo that puts text in (a typed run, a replaced selection, an "
      "action of several pieces) the cursor stands behind that text and the "
      "block lies on it; when it takes text out, the cursor stands where it "
      "began.  The block lies on the text an Undo brings back, too.",
      (F_CURSOR,))
_rule("undo_marks_live", SOURCE_CODE,
      "we_edit.c wpe_buffer_replay_on_shell, 'a' and 'p' records "
      "(1.5.30a we_edit.c:2260-2263)",
      "Undo of a typed character, inserted or written over one byte, keeps "
      "the block where it is, moved only by the bytes the replay takes out; "
      "the manual (editor.texi:120-124) names the block of an action of "
      "several pieces, and :117-119 the one of a deleted line, and a typed "
      "character is neither.", (F_MARKS,))
_rule("undo_marks_span", SOURCE_CODE, "we_buffer.c replay of 'a' and 'r' records",
      "Undo of a deletion marks the text it brings back (a line break it "
      "brings back ends the block at the start of the next row, never past "
      "a row's end); Redo of an insertion marks it; Redo of a deletion keeps the "
      "block where it is, moved by the bytes taken out (e_del_nchar, "
      "e_buffer_text_removed in we_buffer.c); a run among equal bytes is "
      "the one at the cursor the key acted at; else the marks from before.",
      (F_MARKS,))
_rule("replay_cursor_from_records", SOURCE_CODE,
      "we_buffer.c buffer_change_view_back, replay of each record of a step",
      "After Ctrl-U or Ctrl-R of a step of change records the cursor stands "
      "where the last record replayed puts it: at the start of its change when it "
      "was typed or written over, behind the text it brought back when it was "
      "deleted or replaced (the replay's own place stays, as decided for "
      "undo_cursor_behind_text).",
      (F_CURSOR,))
_rule("replay_view_from_record", SOURCE_CODE,
      "we_buffer.c buffer_replay_view_back",
      "The replay of a plain line record sets the block and the cursor the record "
      "kept: the editor says them in the record's place in its dump.",
      (F_MARKS, F_CURSOR))
_rule("redo_line_record_block", SOURCE_CODE,
      "we_buffer.c buffer_splice_commit, buffer_replay_view_back",
      "A line record that a replay pushes keeps the block the window had when "
      "Ctrl-U was pressed, and the Ctrl-R that replays it gives that block back.",
      (F_MARKS,))
_rule("redo_rows_record_block", SOURCE_MANUAL, "docs/chapters/editor.texi, Pasting with nothing selected",
      "Redo of a copy, a paste, a delete, a cut or a move gives back the block the command left: a paste in the "
      "Selection mode marks nothing, a delete or a cut leaves nothing marked where the text began, and a copy or "
      "a move marks what the command marked.", (F_MARKS,))
_rule("one_step_per_action", SOURCE_DESIGN, DESIGN_ONE_STEP,
      "One user action is one undo step, where no text says otherwise.", (F_STEPS,))
_rule("undo_bound", SOURCE_MANUAL, HELP + ":1589-1591",
      "Num. Undo steps are kept for Undo.", (F_STEPS,))
_rule("undo_bound_extra", SOURCE_CODE, "we_buffer.c:608",
      "The list keeps Num. Undo + 1 steps.", (F_STEPS,))
_rule("fresh_change_clears_redo", SOURCE_CODE, "we_buffer.c record push",
      "A fresh change empties the redo list.", (F_STEPS,))
_rule("undo_count_unpredicted", SOURCE_CODE, "we_undo replay",
      "The modified count after Undo/Redo is read back, not predicted.", (F_SAVE,))
_rule("undo_unmodelled_step", SOURCE_DESIGN, "this model: steps it cannot replay",
      "Undo or Redo of a step the model holds no snapshot of: the editor's "
      "answer is taken, not predicted.",
      (F_TEXT, F_CURSOR, F_MARKS, F_BREAKPOINTS, F_SAVE))
_rule("undo_empty_says_so", SOURCE_CODE, "we_edit.c e_make_rudo, edit.h E_SAY_NO_UNDO / E_SAY_NO_REDO",
      "Undo or Redo with nothing left says No more Undo / No more Redo on "
      "the status row, no box.", (F_STATUS,))

# -- the selection block mode, the trim of an auto-indent, the file's ending
# (DESIGN-modern-keymap.md 4.2 and 7; decision D94)
KEYMAP_DESIGN = "DESIGN-modern-keymap.md 4.2"
_rule("sel_collapse_on_move", SOURCE_DESIGN, KEYMAP_DESIGN + " sel_collapse_on_move",
      "In the selection block mode a move without Shift ends a selection made "
      "with Shift or the mouse: the block is empty at the cursor.  A block "
      "Ctrl-K B started stays open until Ctrl-K K.", (F_MARKS,))
_rule("sel_typing_replaces", SOURCE_DESIGN, KEYMAP_DESIGN + " sel_typing_replaces",
      "With a selection, a typed character, Return or Tab inside one line "
      "first deletes the selection and then acts, at the place it began; the "
      "block is then empty at the cursor.", (F_TEXT, F_CURSOR, F_MARKS))
_rule("sel_delete_keys", SOURCE_DESIGN, KEYMAP_DESIGN + " sel_delete_keys",
      "Delete and Backspace with a selection delete the selection only.",
      (F_TEXT, F_CURSOR, F_MARKS))
_rule("sel_paste_replaces", SOURCE_DESIGN, KEYMAP_DESIGN + " sel_paste_replaces",
      "In the selection block mode Paste with a selection replaces it, in one "
      "step, and the pasted text is not selected afterwards (also without a "
      "selection): the next typed key goes after it.", (F_TEXT, F_CURSOR, F_MARKS))
_rule("sel_overwrite", SOURCE_DESIGN, KEYMAP_DESIGN + " sel_overwrite",
      "In overwrite mode a typed character still replaces the selection and is "
      "inserted, not written over the character after it.", (F_TEXT, F_CURSOR))
_rule("sel_one_step", SOURCE_DESIGN, KEYMAP_DESIGN + " sel_typing_replaces",
      "Replacing a selection is one Ctrl-U: the deletion and the new text are "
      "one step.", (F_STEPS,))
_rule("sel_undo_marks", SOURCE_DESIGN, KEYMAP_DESIGN + " sel_undo_marks",
      "Undo of a replacement gives back the text and the selection that was "
      "replaced; Redo leaves the block empty at the cursor.", (F_MARKS,))
_rule("trim_auto_indent", SOURCE_DESIGN, "DESIGN-modern-keymap.md 7.1; decision D94 (3)",
      "With Trim Auto-indent on, the indent Return put on a line goes when the "
      "cursor leaves the line with nothing typed on it; a line whose blanks "
      "were typed or read is never touched.", (F_TEXT, F_CURSOR))
_rule("trim_one_step", SOURCE_DESIGN, "DESIGN-modern-keymap.md 7.1; decision D94 (3)",
      "The key that leaves the line and the removal of its indent are one "
      "Ctrl-U.", (F_STEPS, F_SAVE))
_rule("save_keeps_final_break", SOURCE_DESIGN, "DESIGN-modern-keymap.md 7.2; decision D94 (2)",
      "With Keep Final newline on, a file read without a final line break, an "
      "empty file and a new file are saved without one; any other is saved as "
      "it always was.", (F_DISK,))


def rule_counts():
    """How many rules each source backs, for the report."""
    out = dict((s, 0) for s in SOURCES)
    for r in RULES.values():
        out[r.source] += 1
    return out


# ---- options -------------------------------------------------------------------

# The range of each xwperc key that holds a number the editor divides by, sizes
# a row with or counts with (we_number.c's table).  A value outside it is not
# used: the editor keeps its default, so the model does the same.
NUMBER_RANGES = {
    "MaxColumn": (4, 9999),
    "Tab": (1, 99),
    "MaxChanges": (0, 999),
    "NumUndo": (0, 99),
    "AutoIndent": (0, 99),
}


def number_in_range(key, value):
    """True when @value is usable for @key; every key without a range is."""
    low, high = NUMBER_RANGES.get(key, (value, value))
    return low <= value <= high


class Options:
    """The options the key loop reads, as an xwperc's [General] sets them."""

    def __init__(self, tabn=DEFAULT_TABN, autoindent_col=DEFAULT_AUTOINDENT_COL,
                 numundo=DEFAULT_NUMUNDO, maxchg=DEFAULT_MAXCHG, autosave=False,
                 cua=False, maxcol=DEFAULT_MAXCOL, wordstar=False, endmark=False,
                 selection=False, trim_auto_indent=False, keep_ending=False):
        self.tabn = tabn
        self.autoindent_col = autoindent_col
        self.numundo = numundo
        self.maxchg = maxchg
        self.autosave = autosave
        self.cua = cua
        self.maxcol = maxcol          # the width a window opened now gets
        self.wordstar = wordstar      # Ctrl-K B keeps the block's end
        self.endmark = endmark        # a hard row shows $ after its text
        self.selection = selection    # the block is a selection (ED_BLOCK_SELECTION)
        self.trim_auto_indent = trim_auto_indent   # ED_TRIM_AUTO_INDENT
        self.keep_ending = keep_ending             # ED_KEEP_FILE_ENDING

    @classmethod
    def from_xwperc(cls, text):
        """Options from the text of an xwperc (None: the defaults)."""
        o = cls()
        if not text:
            return o
        for line in text.splitlines():
            if ":" not in line:
                continue
            key, value = [p.strip() for p in line.split(":", 1)]
            if not value.lstrip("-").isdigit():
                continue
            v = int(value)
            if not number_in_range(key, v):
                continue      # the editor keeps the default of a refused number
            if key == "Tab":
                o.tabn = v
            elif key == "AutoIndent":
                o.autoindent_col = v
            elif key == "NumUndo":
                o.numundo = v
            elif key == "MaxChanges":
                o.maxchg = v
            elif key == "Autosave":
                o.autosave = (v & 2) != 0
            elif key == "Options2":
                o.cua = (v & CUA_STYLE_BIT) != 0
                o.selection = (v & SELECTION_BIT) != 0
                # e_opt_block_wordstar: the selection mode wins over the WordStar bit
                o.wordstar = (v & WORDSTAR_BIT) != 0 and not o.selection
                o.endmark = (v & ENDMARK_BIT) != 0
                o.trim_auto_indent = (v & TRIM_AUTO_INDENT_BIT) != 0
                o.keep_ending = (v & KEEP_ENDING_BIT) != 0
            elif key == "MaxColumn":
                o.maxcol = v
        return o


# Options2's bits for the CUA key style and the WordStar block mode (options.h).
CUA_STYLE_BIT = 1
ENDMARK_BIT = 2
WORDSTAR_BIT = 4
# The selection block mode, the trim of the indent auto-indent left, and the
# final line break Save keeps as read.
SELECTION_BIT = 0x400
TRIM_AUTO_INDENT_BIT = 0x800
KEEP_ENDING_BIT = 0x1000


# ---- state ---------------------------------------------------------------------

class Row:
    """One row: its bytes, whether it ends hard, and the line it belongs to."""

    __slots__ = ("data", "end", "ident")

    def __init__(self, data, end, ident):
        self.data = bytes(data)
        self.end = end
        self.ident = ident

    def __eq__(self, other):
        return (self.data, self.end, self.ident) == (other.data, other.end, other.ident)

    def __repr__(self):
        return "Row(%r, %s, #%d)" % (self.data, self.end, self.ident)


class Step:
    """One undo step: the state before an action and after it."""

    def __init__(self, before, after, action, line_record=False, ins=INS_INSERT):
        self.before = before
        self.after = after
        self.action = action
        self.line_record = line_record
        self.ins = ins          # the mode the action was typed in
        self.eol = None         # (before, after) a change of the line break style
        self.sign = False       # the block it began with was only the mark of an Undo
        self.last_line = False  # that block was the last line, marked as a line
        self.undo_marks = None  # (begin, end) Undo leaves, when the action says
        self.undo_cursor = None  # where Undo leaves the cursor, when the action says
        self.redo_cursor = None  # where Redo leaves the cursor, when the action says
        self.keeps_block = False # Undo and Redo give the block of the action itself, not of the moment of the replay
        self.marks_what_went = False # Undo marks the text the key took out of several rows, Redo leaves nothing marked
        self.trims = False       # the key also took an unused auto-indent off (_ai_take_off)
        self.marks_at_undo = None  # the block the window had when Ctrl-U took the step back
        self.marks_at_redo = None  # and when Ctrl-R put it again
        self.redo_pieces = None  # the records the Undo pushed for the Redo, once it ran
        self.pieces = None     # the records the editor says the action made, as
        #                         [(kind, numbers)] (oracle.Window.recs_ud), once it did
        self.pt_before = [None] * MARKER_COUNT  # where each marker stood before the step and where it left it; None:
        self.pt_after = [None] * MARKER_COUNT   # not set then, or set again by the user since
        self.places = None      # the places its command named (_named_places), for a marker set since
        self.mk_undo = {}       # the markers that stood on text the action took out:
        #                         marker number -> (byte offset in the text before it,
        #                         byte offset where the action left it); Undo brings a
        #                         marker back to the first only while it still stands on
        #                         the second, so a marker set since is the user's
        self.mk_redo = {}       # the same for the text Undo took out, for Redo


class Snapshot:
    """What Undo and Redo give back: rows with their identities, the cursor
    and the marks."""

    def __init__(self, st):
        self.rows = [Row(r.data, r.end, r.ident) for r in st.rows]
        self.cursor = (st.y, st.x)
        self.mb = st.mb
        self.me = st.me


class State:
    """Everything the model knows about one window."""

    def __init__(self):
        self.rows = []
        self.name = ""          # the file's name: its extension names the comment marks
        self.y = 0
        self.x = 0
        self.mb = (0, 0)
        self.me = (0, 0)
        self.ks = (0, 0)
        self.block_open = False   # Ctrl-K B started the block, nothing has ended it
        self.block_sign = False  # no block of the user's: the mark an Undo or Redo put on the text it brought back
        self.sign_was = self.last_line_was = False      # as this key began
        self.replay_run = None    # the text the replay of this key brought back and marked
        self.block_last_line = False    # Ctrl-K L marked the last line, whose line break the block means too
        self.ins = INS_INSERT
        self.flg = 0
        self.save = 0
        self.width = 0
        self.clsv = 0           # the column Up and Down keep
        self.undo = []          # [Step]
        self.redo = []
        self.opaque_undo = 0    # steps the editor holds that the model cannot replay
        self.opaque_redo = 0
        self.brp = set()        # identities with a breakpoint
        self.next_ident = 0
        self.disk = None        # the file as last saved by the model, or None
        self.asv = None
        self.autosaved = False
        self.save_known = True  # False after Undo/Redo: the count is read back
        self.view = (0, 0, 1, 0, 20, 79)
        self.options = Options()
        self.box = None         # the message box the last action opened
        self.status = None      # what the last action left on the status row
        self.fired = []         # rule names the last action used
        self.clip = [(HARD, b"")]   # the clipboard window's rows, (end, bytes)
        self.clip_last_line = None  # the clipboard's rows when a copy of the last line, marked as a line, left them
        self.clip_width = DEFAULT_MAXCOL   # the clipboard window's width
        self.pt = [(-1, -1)] * MARKER_COUNT   # the markers, (row, column); (-1, -1) unset
        self.resync_fields = set()  # fields the last action does not predict
        self.ai = None          # (row identity, indent width): the indent auto-indent
        #                         put on a line that nothing was typed on yet
        self.final_break = True  # the file on disk ended on a line break (False: it did not)
        self.eol = EOL_LF        # the line-ending style Save writes after a hard row
        self.fm = NO_FIND_MARK   # the find hit shown (no walk key leaves one)

    # -- reading ---------------------------------------------------------------
    @property
    def ud(self):
        return len(self.undo) + self.opaque_undo

    @property
    def rd(self):
        return len(self.redo) + self.opaque_redo

    def lines(self):
        """The rows as (end, bytes), as the dump reports them."""
        return [(r.end, r.data) for r in self.rows]

    def brp_rows(self):
        """Rows with a breakpoint.  A row that goes on the row above (a line
        that a join left wrapped) is no line and shows none; the identity
        stays, so the Undo that parts the lines gives it back."""
        return sorted(i for i, r in enumerate(self.rows)
                      if r.ident in self.brp and (i == 0 or self.rows[i - 1].end != SOFT))

    def copy(self):
        s = State.__new__(State)
        s.__dict__.update(self.__dict__)
        s.rows = [Row(r.data, r.end, r.ident) for r in self.rows]
        s.undo = list(self.undo)
        s.redo = list(self.redo)
        s.brp = set(self.brp)
        s.pt = list(self.pt)
        s.options = Options.__new__(Options)
        s.options.__dict__.update(self.options.__dict__)
        s.fired = []
        s.resync_fields = set()
        return s


def clipboard_rows(w0):
    """The rows the clipboard window (dump window 0) holds, as (end, bytes)."""
    if w0 is None:
        return [(HARD, b"")]
    return list(w0.lines)


def _dump_marker(p):
    """A dump's marker ``(x, y)`` as the model's (row, column)."""
    return (p[1], p[0]) if p[0] >= 0 else (-1, -1)


def state_from_window(w, options=None, clip=None):
    """The model's state for a dump window (oracle.Window), as at start;
    @clip is the clipboard window of the same dump, if any."""
    st = State()
    st.options = options or Options()
    st.clip = clipboard_rows(clip)
    if clip is not None:
        st.clip_width = clip.mx
    st.pt = [_dump_marker(p) for p in w.pt]
    st.rows = []
    for end, data in w.lines:
        st.rows.append(Row(data, end, st.next_ident))
        st.next_ident += 1
    st.y, st.x = w.y, w.x
    st.mb, st.me, st.ks = w.mb, w.me, w.ks
    st.ins, st.flg, st.save = w.ins, w.flg, w.save
    st.width = w.mx
    st.view = w.view
    st.brp = set(st.rows[r].ident for r in w.brp if 0 <= r < len(st.rows))
    st.opaque_undo = w.ud
    st.opaque_redo = w.rd
    st.final_break = (w.final == 1)
    st.eol = w.eol
    st.name = w.name
    return st


def resync(st, w, vertical=False, clip=None, rebase_steps=False):
    """Take the editor's word for the fields the model got wrong, keeping
    line identities where the rows still match (common head and tail) and
    the undo steps the model holds (they were agreed when pushed).  Unless
    the key only changed the row (@vertical: Up, Down, Page Up, Page Down,
    VERTICAL_MOVES), the column those keys keep is the
    editor's cursor column, as the key loop sets it after every other key.
    When the text or the steps disagreed (@rebase_steps) the steps the model
    holds were recorded from its own wrong prediction, so every step becomes
    one the model cannot replay and the depths are the editor's.
    @clip is the clipboard window of the same dump."""
    if clip is not None:
        st.clip = clipboard_rows(clip)
    if rebase_steps:
        st.undo, st.redo = [], []
        st.opaque_undo, st.opaque_redo = w.ud, w.rd
    st.pt = [_dump_marker(p) for p in w.pt]
    old = st.rows
    new = list(w.lines)
    head = 0
    while head < len(old) and head < len(new) and (old[head].end, old[head].data) == new[head]:
        head += 1
    tail = 0
    while (tail < len(old) - head and tail < len(new) - head
           and (old[-1 - tail].end, old[-1 - tail].data) == new[-1 - tail]):
        tail += 1
    rows = [Row(d, e, old[i].ident) for i, (e, d) in enumerate(new[:head])]
    for e, d in new[head:len(new) - tail]:
        rows.append(Row(d, e, st.next_ident))
        st.next_ident += 1
    for k in range(tail):
        i_old = len(old) - tail + k
        e, d = new[len(new) - tail + k]
        rows.append(Row(d, e, old[i_old].ident))
    st.rows = rows
    st.y, st.x = w.y, w.x
    st.mb, st.me, st.ks = w.mb, w.me, w.ks
    st.ins, st.flg, st.save = w.ins, w.flg, w.save
    st.view = w.view
    st.eol = w.eol
    st.brp = set(st.rows[r].ident for r in w.brp if 0 <= r < len(st.rows))
    _align_steps(st, w.ud, w.rd)
    st.save_known = True
    if not vertical and 0 <= st.y < len(st.rows):
        st.clsv = visual_col(st.rows[st.y].data, st.x, st.options.tabn)


def _joined(lines):
    """The text of (end, bytes) rows, whatever rows it is wrapped over."""
    return b"".join(data + (b"\n" if end == HARD else b"") for end, data in lines)


def step_of_the_key(was, st, name):
    """The step the action @name made or replayed, between the states @was and @st: (the step, the side of it that is
    the text now), or None when it touched none that the model knows."""
    if name == "undo":
        return (st.redo[-1], "before") if st.redo and st.redo[-1] is not (was.redo[-1] if was.redo else None) else None
    if st.undo and st.undo[-1] is not (was.undo[-1] if was.undo else None):
        return st.undo[-1], "after"
    return None


def only_the_wrap_differs(was, st, w, name):
    """The editor has the bytes and the number of steps the model says, and only wraps a line elsewhere: the steps the
    model holds are still those of the editor.  An Undo or Redo of a step the model does not know is not one of these."""
    return ((st.ud, st.rd) == (w.ud, w.rd) and _joined(st.lines()) == _joined(w.lines)
            and (name not in ("undo", "redo") or step_of_the_key(was, st, name) is not None))


def take_the_wrap(was, st, name, known):
    """After a resync over a wrap alone: the step of the key @name ends in the rows, the cursor, the block and the
    markers of the editor, and the older steps stay as they were agreed.  @known: the breakpoints before the resync;
    one on a row that is not in the text now comes back with it."""
    here = set(r.ident for r in st.rows)
    st.brp |= set(i for i in known if i not in here)
    touched = step_of_the_key(was, st, name)
    if touched is None:
        return
    step, side = touched
    setattr(step, side, Snapshot(st))
    if side == "after" and name == "enter" and step.undo_marks is None:
        _step_keeps_its_places(st, was, step)
    if side == "after":
        step.pt_after = [None if p is None else st.pt[n] for n, p in enumerate(step.pt_after)]
        if step.redo_cursor is not None:
            step.redo_cursor = (st.y, st.x)


def _align_steps(st, ud, rd):
    """Make the undo and redo depths the editor's: steps the model lacks
    are opaque, steps it has beyond the editor's are dropped (oldest first
    for undo)."""
    while st.ud > ud:
        if st.opaque_undo:
            st.opaque_undo -= 1
        else:
            st.undo.pop(0)
    while st.ud < ud:
        st.opaque_undo += 1
    while st.rd > rd:
        if st.opaque_redo:
            st.opaque_redo -= 1
        else:
            st.redo.pop(0)
    while st.rd < rd:
        st.opaque_redo += 1


# ---- the row machine (the C primitives at byte level) ---------------------------

def _isspace(c):
    return c in (SPACE, TAB, WR, 0x0B, 0x0C, 0x0D)


def _word_at(s, x):
    """Is the character at byte @x of @s one of a word: a letter or a digit of any script, `_`, a mark or a joiner that
    goes with them, or a stray byte that is a letter in Latin-1 (wpe_word_at)."""
    text = bytes(s[x:x + utf8_seq_len(s, x)])
    try:
        char = text.decode("utf-8")
    except UnicodeDecodeError:
        if len(text) > 1:
            return False
        char = text.decode("latin-1")
        return char.isalpha()
    return char in "_\u200c\u200d" or unicodedata.category(char)[0] in "LMN"


class Rows:
    """A working copy of the rows as C buffers: content, then the line
    break of a hard row, then NUL, in a buffer with room for the bytes that
    Max. Columns columns may take."""

    def __init__(self, st):
        self.st = st
        self.mx = st.width
        self.most = 4 * self.mx + 256       # the bytes a row of @mx columns may hold
        self.bufs = [self._buf(r.data, r.end == HARD) for r in st.rows]
        self.ids = [r.ident for r in st.rows]

    def _buf(self, data, hard):
        b = bytearray(self.most + 2)
        n = min(len(data), self.most)
        b[:n] = data[:n]
        if hard:
            b[n] = WR
        return b

    @property
    def nlines(self):
        return len(self.bufs)

    def str_len(self, y):
        b = self.bufs[y]
        for i, c in enumerate(b):
            if c == WR or c == NUL:
                return i
        return len(b)

    def cstr(self, y):
        """The row as strlen sees it: content plus its line break."""
        b = self.bufs[y]
        i = b.index(NUL) if NUL in b else len(b)
        return bytes(b[:i])

    def hard(self, y):
        return self.bufs[y][self.str_len(y)] == WR

    def goes_on(self, y):
        """Row @y is the rest of the line the row above begins: what stands
        at its start is the middle of a line, never an indent."""
        return 0 < y < self.nlines and not self.hard(y - 1)

    def cursor_off_wrap(self):
        """e_cursor_off_wrap: the end of a row that goes on is the start of the next."""
        while self.st.x >= self.str_len(self.st.y) and self.goes_on(self.st.y + 1):
            self.st.y, self.st.x = self.st.y + 1, 0

    def content(self, y):
        return bytes(self.bufs[y][:self.str_len(y)])

    def line_content(self, y):
        """The bytes of the line that starts at row @y, on however many rows: a line whose first row holds only its
        blanks is no blank line."""
        return b"".join(self.content(r) for r in range(y, self.line_last(y) + 1))

    def commit(self):
        """Write the buffers back into the state's rows."""
        self.st.rows = [Row(self.content(y), HARD if self.hard(y) else SOFT, self.ids[y])
                        for y in range(self.nlines)]

    def new_ident(self):
        i = self.st.next_ident
        self.st.next_ident += 1
        return i

    # -- marks ----------------------------------------------------------------
    def marks(self):
        """The block's two ends, then the ten markers: the places the owner
        carries through every change of the rows (buffer_marks)."""
        return [list(self.st.mb), list(self.st.me)] + [list(p) for p in self.st.pt]

    def set_marks(self, m):
        self.st.mb, self.st.me = tuple(m[0]), tuple(m[1])
        self.st.pt = [tuple(p) for p in m[2:]]

    def clamp_point(self, p):
        """buffer_point_settle: a set position goes into the text and back
        onto the start of the glyph it falls in."""
        if p[1] < 0:
            return
        if p[0] >= self.nlines:
            p[0] = self.nlines - 1
        if p[1] > self.str_len(p[0]):
            p[1] = self.str_len(p[0])
        p[1] = utf8_glyph_floor(self.content(p[0]), p[1])

    def snap_row(self, y):
        """e_buffer_row_positions_snap: the cursor and the block marks that
        stand on row @y go back onto a glyph of the row as it is now."""
        if not 0 <= y < self.nlines:
            return
        data = self.content(y)
        m = self.marks()
        for p in m:
            if p[0] == y and p[1] >= 0:
                p[1] = utf8_glyph_floor(data, p[1])
        self.set_marks(m)
        if self.st.y == y:
            self.st.x = utf8_glyph_floor(data, self.st.x)
        for n, (py, px) in enumerate(self.st.pt):
            if py == y and px >= 0:
                self.st.pt[n] = (py, utf8_glyph_floor(data, px))

    def clamp_all(self):
        m = self.marks()
        for p in m:
            self.clamp_point(p)
        self.set_marks(m)
        c = [self.st.y, self.st.x]
        self.clamp_point(c)
        self.st.y, self.st.x = c

    def count(self, n):
        self.st.save += n

    # -- the line owner ---------------------------------------------------------
    def _splice_marks(self, y, n_del, n_ins, changed, markers=True):
        """buffer_marks_move.  @markers False: the caller moved whole lines
        (a line command) and the markers go with their lines afterwards (the
        step's follow of the markers), not to the end of the rows replaced."""
        kept_pt = self.st.pt
        m = self.marks()
        for p in m:
            if p[0] < y or p[0] < y + changed:
                continue
            if p[0] < y + n_del:
                if y + n_ins < self.nlines:
                    p[0], p[1] = y + n_ins, 0
                else:
                    p[0] = self.nlines - 1
                    p[1] = self.str_len(p[0])
                continue
            p[0] += n_ins - n_del
        self.set_marks(m)
        self.clamp_all()
        for k in range(changed):        # buffer_marks_move: the rows rewritten in place
            self.snap_row(y + k)
        if not markers:
            self.st.pt = kept_pt

    def insert_blank(self, y):
        """e_buffer_insert_blank: an empty row at y."""
        self.bufs.insert(y, self._buf(b"", False))
        self.ids.insert(y, self.new_ident())
        self._splice_marks(y, 0, 1, 0)
        self.count(SAVE_PER_LINE)

    def line_first(self, y):
        """The first row of the line row @y belongs to."""
        while self.goes_on(y):
            y -= 1
        return y

    def line_last(self, y):
        """The last row of the line row @y belongs to."""
        while y < self.nlines - 1 and not self.hard(y):
            y += 1
        return y

    def delete_line(self, y, n=1):
        """e_buffer_delete_lines(y, n), @n rows: when no row is left the text
        is one empty line with its break."""
        self.st.fired.append("owner_marks_rows")
        if self.nlines == n:
            self.bufs[:] = [self._buf(b"", True)]
            self.ids[:] = [self.new_ident()]
            self.st.fired.append("only_line_emptied")
            self._splice_marks(0, n, 1, 0)
            self.count((n + 1) * SAVE_PER_LINE)
            return
        del self.bufs[y:y + n]
        del self.ids[y:y + n]
        self._splice_marks(y, n, 0, 0)
        self.count(n * SAVE_PER_LINE)

    def split_line(self, y, x):
        """e_buffer_split_line(y, x, HEAD_WR)."""
        n = self.str_len(y)
        if x > n:
            x = n
        if x == n and not self.hard(y):
            # buffer_split_soft_end: the row takes its break, no row is added
            self.bufs[y] = self._buf(self.content(y), True)
            self._splice_marks(y, 1, 1, 1)
            self.count(2 * SAVE_PER_LINE)
            return
        if x == 0:
            self.bufs.insert(y, self._buf(b"", True))
            self.ids.insert(y, self.new_ident())
            self._splice_marks(y, 0, 1, 0)
            self.count(SAVE_PER_LINE)
            return
        src = self.cstr(y)
        head = self._buf(src[:x], True)
        tail = bytearray(self.most + 2)
        t = src[x:]                         # the row's text and its break
        tail[:len(t)] = t
        m = self.marks()
        moved = [None] * len(m)
        for k, p in enumerate(m):
            # the block's marks behind the column go down with the tail; a
            # marker standing at the column goes too: the character it stands
            # on (or the line break at the end of the row) is in the tail now
            if p[0] == y and (p[1] > x or (k >= 2 and p[1] == x >= 0)):
                moved[k] = [y + 1, p[1] - x]
        self.bufs[y:y + 1] = [head, tail]
        self.ids[y:y + 1] = [self.ids[y], self.new_ident()]
        self._splice_marks(y, 1, 2, 1)
        m = self.marks()
        for k in range(len(m)):
            if moved[k] is not None:
                m[k] = moved[k]
        self.set_marks(m)
        self.count(3 * SAVE_PER_LINE)

    def fits(self, data):
        """Is @data one row, drawn within Max. Columns cells?"""
        return blocks.wrap_cut(data, self.mx, self.st.options.tabn) == len(data)

    # -- the character primitives -------------------------------------------------
    def ins_nchar(self, s, xa, ya):
        """e_ins_nchar: insert the bytes @s at (ya, xa), wrapping the row at
        Max. Columns.  The run is never split; a run wider than a row, or a
        row already wider than one, is refused and nothing changes."""
        s = bytes(s)
        n = len(s)
        if ya >= self.nlines:
            if n == 0 or ya > self.nlines:
                return
            self.st.fired.append("open_row_past_text")
            self.insert_blank(ya)
        if self.str_len(ya) > self.most:
            return
        if not self.fits(s):
            self._ins_long(s, xa, ya)
            return self.st.x
        self.count(n)
        row = self.content(ya)
        if not self.fits(row[:xa] + s + row[xa:]):
            self.st.fired.append("wrap_at_max_columns")
            self._ins_wrapped(s, xa, ya)
        else:
            self._ins_here(s, xa, ya)
        return self.st.x

    def _point_at(self, y, off):
        """e_ins_point_at: (row, col) @off bytes into the line from row @y."""
        while y < self.nlines - 1 and off > self.str_len(y) and not self.hard(y):
            off -= self.str_len(y)
            y += 1
        return [y, utf8_glyph_floor(self.content(y), min(off, self.str_len(y)))]

    def _ins_long(self, s, xa, ya):
        """e_ins_long_run: a run longer than a row; the row is built again
        from the text around it, wrapped by the owner, as one line record
        (the modified count of that record is the owner's, not predicted)."""
        self.st.fired.append("wrap_at_max_columns")
        hard = self.hard(ya)
        data = self.content(ya)
        text = data[:xa] + s + data[xa:]
        rows = blocks.wrap_reader(text, self.mx, hard, self.st.options.tabn)
        m = self.marks()
        behind = [p[1] if (p[0] == ya and p[1] >= xa) else None for p in m]
        self.bufs[ya:ya + 1] = [self._buf(d, e == HARD) for d, e in rows]
        self.ids[ya:ya + 1] = [self.ids[ya]] + [self.new_ident() for _ in rows[1:]]
        self._splice_marks(ya, 1, len(rows), 1)
        m = self.marks()
        for k in range(len(m)):
            if behind[k] is not None:
                m[k] = self._point_at(ya, behind[k] + len(s))
        self.set_marks(m)
        self.st.y, self.st.x = self._point_at(ya, xa + len(s))
        self.st.save_known = False

    def _ins_here(self, s, xa, ya):
        """e_ins_run_here: the run into a row with room for it."""
        n = len(s)
        m = self.marks()
        for p in m:
            if p[0] == ya and p[1] >= xa:
                p[1] += n
        self.set_marks(m)
        self.st.fired.append("primitive_marks")
        buf = self.bufs[ya]
        ln = self.str_len(ya)
        end = ln + 1 if buf[ln] == WR else ln
        for j in range(end, xa - 1, -1):
            buf[j + n] = buf[j]
        buf[xa:xa + n] = s
        self.st.x = xa + n
        self.st.y = ya
        self.snap_row(ya)

    def _wrap_point(self, xa, ya, s):
        """e_ins_wrap_point: after the last blank or dash that leaves room for
        the run @s, else the owner's cut, but never before the cursor."""
        row, tabn = self.content(ya), self.st.options.tabn
        room = self.mx
        at = self._end_col(row[:xa], 0, tabn)
        room -= self._end_col(s, at, tabn) - at
        if room < 1:
            return xa
        c = blocks.wrap_cut(row, room, tabn)
        if not (c > 0 and row[c - 1] in (SPACE, DASH)) and c <= xa:
            return xa
        if xa < c and not self.fits(row[:xa] + s + row[xa:c]):
            return xa
        return c

    @staticmethod
    def _end_col(data, col, tabn):
        """The column @data ends at when it is drawn from column @col."""
        at = 0
        while at < len(data):
            cells, size = unit_cells(data, at, col, tabn)
            col += cells
            at += size
        return col

    def _ins_wrapped(self, s, xa, ya):
        """e_ins_wrapped_run: cut the row, move its tail down, then put the
        run in on this row or, at or after the cut, on the row below."""
        c = self._wrap_point(xa, ya, s)
        self._cut_row(ya, c)
        if xa < c or c == 0:
            self._ins_here(s, xa, ya)
        else:
            self.ins_nchar(s, xa - c, ya + 1)

    def _cut_row(self, ya, c):
        """e_ins_cut_row: the bytes behind @c go below, to a new row when the
        row ends its line or the text or moves whole, else into the start of
        the next row; their marks go with them, and the row ends soft at @c."""
        ln = self.str_len(ya)
        buf = self.bufs[ya]
        if c == 0 or ya + 1 >= self.nlines or buf[ln] == WR:
            self._wrap_tail_down(ya, c)
        elif ln > c:
            self.ins_nchar(bytes(buf[c:ln]), 0, ya + 1)
        m = self.marks()
        for p in m:
            if p[0] == ya and p[1] >= c:
                p[0] += 1
                p[1] -= c
        self.set_marks(m)
        buf = self.bufs[ya]
        buf[c:] = bytes(len(buf) - c)
        self.snap_row(ya)
        self.snap_row(ya + 1)

    def _wrap_tail_down(self, ya, c):
        """e_ins_wrap_tail_down: the bytes behind @c to a new row below, which
        ends as the wrapped row did."""
        self.insert_blank(ya + 1)
        src = self.bufs[ya]
        ln = self.str_len(ya)
        dst = self.bufs[ya + 1]
        tail = bytes(src[c:ln])
        dst[:len(tail)] = tail
        if src[ln] == WR:
            dst[len(tail)] = WR

    def del_nchar(self, x, y, n):
        """e_del_nchar: delete @n bytes at (y, x), reflowing a soft row."""
        self.count(n)
        buf = self.bufs[y]
        ln = self.str_len(y)
        if buf[ln] == WR:
            ln += 1
        for j in range(x, ln - n + 1):
            buf[j] = buf[j + n] if j + n < len(buf) else NUL
        m = self.marks()
        for p in m:
            if p[0] == y and p[1] > x:
                p[1] = p[1] - n if p[1] - n > x else x
        self.set_marks(m)
        self.st.fired.append("primitive_marks")
        if ln > n:
            self.snap_row(y)
        if ln <= n:
            self.delete_line(y)
        elif y < self.nlines - 1 and buf[ln - n - 1] != WR:
            nxt = self.bufs[y + 1]
            nlen = self.str_len(y + 1)
            # e_del_pull_bytes: the line is cut as the file reader cuts it, after the last blank or dash
            # that fits in Max. Columns, so a word is pulled up whole or stays down whole
            kept = ln - n
            cut = blocks.wrap_cut(bytes(buf[:kept]) + bytes(nxt[:nlen]), self.mx, self.st.options.tabn)
            i = cut - kept if cut > kept else 0
            if nxt[i] == WR:
                i += 1
            if i > 0:
                self.st.fired.append("reflow_after_delete")
                for j in range(i):
                    buf[ln - n + j] = nxt[j]
                buf[ln - n + i] = NUL
                for j in range(ln - n + i + 1, len(buf)):
                    buf[j] = NUL
                m = self.marks()
                for p in m:
                    if p[0] == y + 1 and p[1] <= i:
                        p[0] -= 1
                        p[1] += ln - n
                self.set_marks(m)
                self.del_nchar(0, y + 1, i)
        self.snap_row(y)
        return x + n

    def _char_bytes_at(self, x, y):
        """e_char_bytes_at: the bytes of the glyph at (y, x)."""
        data = self.content(y)
        if x >= len(data):
            return 1                  # the line break, or nothing
        return utf8_seq_len(data, x)

    def put_char(self, c):
        """e_put_char: overwrite the character at the cursor, whole (insert
        at the end, the cursor then behind what went in)."""
        self.cursor_off_wrap()
        y, x = self.st.y, self.st.x
        if x == self.str_len(y):
            self.st.fired.append("overwrite_at_end_inserts")
            self.ins_nchar(bytes([c]), x, y)
            return
        if self._char_bytes_at(x, y) > 1:
            # e_put_char_over_wide: the whole character goes, as a replace, and
            # a marker on it stands on the one that took its place
            on_it = [n for n, p in enumerate(self.st.pt) if tuple(p) == (y, x)]
            self.del_nchar(x, y, self._char_bytes_at(x, y))
            self.ins_nchar(bytes([c]), x, y)
            self.st.pt = [(y, x) if n in on_it else p for n, p in enumerate(self.st.pt)]
            self.st.x -= 1
        elif self.bufs[y][x] != c:
            # a byte typed over itself changes nothing and is not counted
            # (compatibility chapter: it does not mark the window modified)
            self.count(SAVE_PER_CHAR)
            self.bufs[y][x] = c
        self.st.x += 1


def su_lblk(xa, s):
    """e_su_lblk: from @xa past the word and the non-word after it."""
    ln = len(s)
    if ln == 0:
        return 0
    if xa >= ln:
        xa = utf8_char_before(s, ln)
    while xa < ln and _word_at(s, xa):
        xa += utf8_seq_len(s, xa)
    while xa < ln and not _word_at(s, xa):
        xa += utf8_seq_len(s, xa)
    return xa


def su_rblk(xa, s):
    """e_su_rblk: from @xa back to the start of the word before it."""
    ln = len(s)
    if xa <= 0:
        return xa
    if xa > ln:
        xa = ln
    xa = utf8_char_before(s, xa)
    while xa > 0 and not _word_at(s, xa):
        xa = utf8_char_before(s, xa)
    if xa == 0:
        return 0
    while xa > 0 and _word_at(s, xa):
        xa = utf8_char_before(s, xa)
    if xa == 0 and (_word_at(s, 0) or utf8_seq_len(s, 0) == 1):
        return 0
    return xa + utf8_seq_len(s, xa)


# ---- characters --------------------------------------------------------------------

def utf8_seq_len(data, x):
    """The bytes of the glyph at data[x]: a whole UTF-8 character, or one
    byte for anything else (a lead byte without all its continuation bytes
    before the row ends, a stray continuation byte, a Latin-1 letter)."""
    lead = data[x]
    n = 1
    for mask, value, length in UTF8_LEADS:
        if (lead & mask) == value:
            n = length
    if n > len(data) - x:
        return 1
    if any((data[x + i] & UTF8_CONT_MASK) != UTF8_CONT for i in range(1, n)):
        return 1
    return n


def utf8_glyph_start(data, x):
    """Does column @x of the row bytes @data start a glyph, or end the row?
    The row is read glyph by glyph (utf8_seq_len) from byte 0, as the editor
    reads it: a whole UTF-8 character is one glyph, and so is a stray byte (a
    Latin-1 letter, a lone continuation byte), which is a place of its own."""
    pos = 0
    while pos < x and pos < len(data):
        pos += utf8_seq_len(data, pos)
    return pos == x or x >= len(data)


def utf8_glyph_floor(data, x):
    """Where column @x of the row bytes @data goes when it falls between the
    bytes of one glyph: back to the start of that glyph, never forward
    (e_buffer_pos_set).  A column at or past the row's end stays at the end."""
    x = max(0, min(x, len(data)))
    pos = 0
    while pos < len(data):
        nxt = pos + utf8_seq_len(data, pos)
        if nxt > x:
            return pos
        pos = nxt
    return x


def utf8_char_before(data, x):
    """Where the glyph that ends at @x (1 or more) starts: the row read
    forward glyph by glyph (utf8_seq_len) from its start, so Left and
    Backspace take exactly what Right and Delete take."""
    start = pos = 0
    while pos < x:
        start = pos
        pos += utf8_seq_len(data, pos)
    return start


# ---- columns -----------------------------------------------------------------------

def _char_width(data, i):
    """(columns, bytes) of the UTF-8 character at data[i]; a byte that is no
    character is one byte and shows as \\xnn, four columns (compatibility
    chapter, a byte that is no character)."""
    c = data[i]
    if c < UTF8_LEAD_MIN or c >= UTF8_LEAD_END:
        return INVALID_BYTE_COLS, 1
    for nb in (4, 3, 2):
        try:
            piece = data[i:i + nb]
            ch = piece.decode("utf-8")
        except UnicodeDecodeError:
            continue
        if len(ch) == 1:
            w = 2 if unicodedata.east_asian_width(ch) in ("W", "F") else 1
            # a character at the end of a row has fewer bytes than the
            # slice tried: the byte count is the real length
            return w, len(piece)
    return INVALID_BYTE_COLS, 1


def unit_cells(data, i, col, tabn):
    """(columns, bytes) of the character at data[i] drawn at column @col."""
    if data[i] == TAB:
        return tabn - col % tabn, 1
    if data[i] <= CONTROL_MAX:
        return 2, 1
    if data[i] >= UTF8_CONTINUATION_MIN:
        return _char_width(data, i)
    return 1, 1


def visual_col(data, x, tabn):
    """The screen column of byte @x of a row (e_cursor's arithmetic)."""
    i = j = 0
    while i < x and i < len(data):
        c = data[i]
        if c == TAB:
            j += tabn - ((j + i) % tabn) - 1
        elif c <= CONTROL_MAX:
            j += 1
        elif c >= UTF8_CONTINUATION_MIN:
            w, nb = _char_width(data, i)
            j += w - nb
            i += nb - 1
        i += 1
    return x + j


def byte_at_col(data, col, tabn):
    """The byte index Up and Down land on for column @col (e_chr_sp)."""
    i = j = 0
    while i + j < col and i < len(data):
        c = data[i]
        if c == TAB:
            j += tabn - ((j + i) % tabn) - 1
        elif c <= CONTROL_MAX:
            j += 1
        elif c >= UTF8_CONTINUATION_MIN:
            w, nb = _char_width(data, i)
            j += w - nb
            i += nb - 1
        i += 1
    return i


def _tab_col(col, c, tabn):
    if c == TAB:
        return (col // tabn + 1) * tabn
    return col + 1


# ---- the actions -------------------------------------------------------------------

# Actions that change no text and push no step.
MOVES = ("left", "right", "up", "down", "home", "end", "file_start", "file_end",
         "word_left", "word_right", "page_up", "page_down", "window_top",
         "window_bottom")
SHIFT_MOVES = tuple("shift_" + m for m in MOVES)
EDITS = ("type", "enter", "tab", "backspace", "delete", "delete_word",
         "delete_word_left", "kill_to_eol", "delete_line")
# The keys the key loop turns back on a window that cannot change before it
# looks at the cursor again (e_key_edits_text).
REFUSED_BEFORE_COLUMN = ("type", "enter", "tab", "backspace", "delete")
# Rules that say an action did nothing to the text: the open block it found
# is still open after it.
NO_BLOCK_END_WRITTEN = ("block_locked", "locked_keeps_text", "undo_empty_says_so",
                        "block_empty", "block_move_into_itself", "block_copy_lands_inside")
MODES = ("insert_toggle", "literal_toggle")
OTHERS = ("save", "undo", "redo", "toggle_breakpoint", "eol_toggle")
ACTIONS = EDITS + MOVES + SHIFT_MOVES + MODES + OTHERS


class Action:
    """One user action of the model; @arg is the bytes typed for "type"."""

    def __init__(self, name, arg=None):
        assert name in ACTIONS, name
        self.name = name
        self.arg = arg

    def __repr__(self):
        if self.arg is None:
            return self.name
        return "%s(%r)" % (self.name, self.arg)


def _writes_block_ends(st, name):
    """Does action @name write a block end (e_buffer_mark_set), which ends
    the open block Ctrl-K B started?  A plain move, a text edit that
    replaces no selection, the goto of a block end and the toggles do not."""
    if name in SHIFT_MOVES or name in ("undo", "redo"):
        return True
    if name in blocks.BLOCK_ACTIONS:
        # the option dialog, the marker keys, Change All and the end-of-page mark write no block end either, nor do the
        # other help marks with nothing marked
        if name == "replace_all" or (name in HELP_MARK_STEPS and st.mb == st.me):
            return False
        return name not in ("block_goto_begin", "block_goto_end", "edit_copy", "option_set", "help_end",
                            "help_strip", "marker_set", "marker_goto", "goto_line", "matching_bracket")
    if name in lines.LINE_ACTIONS:
        return False            # the line commands end the open block where they set it
    return name in EDITS and _selection_for(st, name) is not None


def apply(state, action):
    """The state after @action; @state itself is not changed."""
    st = state.copy()
    st.autosaved = False
    st.box = None
    st.status = None
    name = action.name
    pre = (st.y, st.x)
    was_open, was_sign, was_last_line = st.block_open, st.block_sign, st.block_last_line
    st.sign_was, st.last_line_was = was_sign, was_last_line and blocks._is_last_line(st)
    st.replay_run = None
    if _writes_block_ends(st, name):
        st.block_open = False
        st.block_last_line = st.block_last_line and name in (
            "block_copy", "block_move", "block_delete", "edit_cut",     # which read it first
            "block_indent", "block_unindent", "tab")                    # and which take the block along
        if name not in HELP_MARK_STEPS + ("tab", "block_indent", "block_unindent"):
            st.block_sign = False           # those take the block along and mark none
    if name in MOVES or name in SHIFT_MOVES:
        _move(st, name)
    elif name in EDITS:
        _edit(st, action)
    elif name == "insert_toggle":
        _toggle_mode(st, INS_INSERT, "insert_toggle")
    elif name == "literal_toggle":
        _toggle_mode(st, INS_LITERAL, "alt_j_toggle")
    elif name == "save":
        _save(st)
    elif name in ("undo", "redo"):
        if name == "undo":
            _undo(st)
        else:
            _redo(st)
        if 0 <= st.y < len(st.rows):        # a place a record names is brought onto a glyph of the text it finds
            st.x = utf8_glyph_floor(st.rows[st.y].data, st.x)
    elif name == "toggle_breakpoint":
        _toggle_breakpoint(st)
    elif name == "eol_toggle":
        _eol_toggle(st)
    elif name in blocks.BLOCK_ACTIONS:
        blocks.apply_action(st, action)
    elif name in lines.LINE_ACTIONS:
        lines.apply_action(st, action)
    if any(r in st.fired for r in NO_BLOCK_END_WRITTEN):
        st.block_open = was_open        # a refused action, or an Undo with nothing to undo, wrote no block end
        st.block_sign = was_sign
        st.block_last_line = was_last_line
    elif name in ("block_copy", "block_move", "block_delete", "edit_cut"):
        st.block_last_line = False
    if (name == "tab" and _ai_pending_row(state) == state.y and st.lines() == state.lines()
            and not _tab_shifts_lines(state)):      # a Tab over lines that are all blank does nothing
        st.ai = None            # the same blanks, but now the user's own
    if name in ("edit_paste", "block_copy", "block_move") and st.ai is not None and (
            st.lines() != state.lines() or (st.mb, st.me) != (state.mb, state.me)):
        if _ai_pending_row(state) >= 0:
            st.ai = None       # text went in on the line: it is no line with only an indent, though its row looks it
    _ai_keep_or_forget(st)
    _ai_take_off(st, state, action)
    if name not in ("undo", "redo"):
        # the keys the owner's primitives modelled above (Rows) carried the
        # markers with every row change; an action that works on a copy of
        # the rows (a block command, a line command, a selection replaced)
        # left them where they were, and they go with their text now.  Either
        # way the markers that stood on text the key took out are kept with
        # its step, for Undo.
        # Tab's own deletion and insertion can leave a marker where it began, which is carried all the same
        carried = st.pt != state.pt or "tab_autoindent" in st.fired
        saved_pt = st.pt
        st.pt = list(state.pt)
        # a line command takes the markers with their lines; every other change pushes only the markers behind it
        # (a Change All, the two help marks round a block and the CRs of a new line break style have many places: each
        # row's marker goes by the row's own bytes)
        if name in lines.LINE_ACTIONS or name in HELP_MARK_STEPS or name in ("replace_all", "eol_toggle"):
            where = BY_PLACE_NONE
        else:
            where = BY_PLACE_BEFORE_IT
        removed = _follow_markers(st, state.rows, st.rows, apply=not carried, by_place=where,
                                  place=_place_of_change(state, st, name, pre),
                                  row_by_row=(name in ("block_indent", "block_unindent") or where == BY_PLACE_NONE
                                              or (name == "tab" and not _tab_replaces_a_selection(state))))
        if name == "block_move" and not carried:
            _markers_go_with_the_block(st, state)
        if name == "replace_all" and not carried:
            _markers_on_lines_with_hits(st, state)
        if (name == "edit_paste" and not carried and st.lines() != state.lines()
                and state.options.selection and (0, 0) <= state.mb < state.me):
            # what replaces the selection is no text put in at a marker: one on the selection is on its first byte
            st.pt = [state.mb if state.mb <= tuple(p) < state.me else q for p, q in zip(state.pt, st.pt)]
        if (name in ("block_indent", "block_unindent") or (name == "tab" and _tab_shifts_lines(state))) and not carried:
            _markers_on_shifted_lines(st, state)
        if carried:
            st.pt = saved_pt
        if (name in ("block_delete", "edit_cut") and st.undo
                and (not state.undo or st.undo[-1] is not state.undo[-1]) and state.mb != state.me):
            _markers_in_the_block_close_up(st, state)
    else:
        removed = {}
    if name not in ("undo", "redo"):       # these give back the rows as they stood
        _fill_the_rows(st, state, name)
    _block_sign_ends(st)
    _after_key(st, name, pre)
    if name in ("block_indent", "block_unindent", "unindent") and st.undo and (not state.undo or st.undo[-1] is not state.undo[-1]):
        st.undo[-1].after.mb, st.undo[-1].after.me = st.mb, st.me      # the block goes back on its rows last
        if name == "unindent":      # the line it marks for the shift is not the user's block
            st.undo[-1].before.mb, st.undo[-1].before.me = state.mb, state.me
    if removed and st.undo and (not state.undo or st.undo[-1] is not state.undo[-1]):
        st.undo[-1].mk_undo = _marker_notes(st, removed)       # a full list drops its oldest step
    if name not in ("undo", "redo") and st.undo and (not state.undo or st.undo[-1] is not state.undo[-1]):
        _joined_breakpoints_stay_gone(state, st)
        st.undo[-1].pt_before, st.undo[-1].pt_after = _places(state.pt), _places(st.pt)
        if not st.undo[-1].trims:
            st.undo[-1].places = _named_places(state, st, name)
    if name not in POSITION_NEUTRAL:
        _assert_positions_on_glyphs(st, name)
    return st


# Actions that write no position at all: the clipboard copy and the option
# dialog.  They keep the places they were given, so a state handed to them
# is not theirs to answer for.
POSITION_NEUTRAL = ("edit_copy", "option_set")


def _assert_positions_on_glyphs(st, name):
    """The model's own fitness: after an action the cursor, the block's marks
    and the anchor stand on a glyph of their rows.  The model raising on its
    own state is a model bug, found before the editor is blamed.  The block
    commands are checked like every other action; only those that write no
    position (POSITION_NEUTRAL) are not."""
    for what, p in (("cursor", (st.y, st.x)), ("mark begin", st.mb),
                    ("mark end", st.me), ("anchor", st.ks)):
        y, x = p
        if y < 0 or y >= len(st.rows):
            continue
        if not utf8_glyph_start(st.rows[y].data, x):
            raise AssertionError("model: %s (%d, %d) inside a character after %s"
                                 % (what, y, x, name))


def _mark_inside(rows, p):
    """e_buffer_marks_inside before each key: a mark is never past its row's
    end; just after a line break is the start of the next row, past the
    last row's end is that end."""
    y, x = p
    if y < 0 or not rows:
        return p
    if y >= len(rows):
        y = len(rows) - 1
        x = len(rows[y].data)
    if x > len(rows[y].data):
        if rows[y].end == HARD and y < len(rows) - 1:
            return (y + 1, 0)
        return (y, len(rows[y].data))
    return (y, utf8_glyph_floor(rows[y].data, max(x, 0)))


# The keys that only change the row and keep the column the user chose
# (e_key_is_vertical_move): the column memory is not rewritten after them.
VERTICAL_MOVES = ("up", "down", "page_up", "page_down")


def _marker_through(a, b, off, stay=False, on_row=False):
    """Where byte @off of text @a stands in text @b, which replaced it by the
    runs of a text diff: a byte of a run both texts share goes with it; a
    byte of text that went stands where that text was; a marker at the place
    text came in goes behind what came in (e_buffer_marks_move: a mark at or
    after the place moves).  Returns (offset, removed): removed is True when
    the byte was in text that went.

    The text both share before the first change and after the last one is
    matched first, by position: a marker before the change stays on its byte
    and one after it moves by the change's growth, however a diff of the
    whole run would line equal bytes up."""
    prefix = 0
    while prefix < len(a) and prefix < len(b) and a[prefix] == b[prefix]:
        prefix += 1
    suffix = 0
    while suffix < len(a) - prefix and suffix < len(b) - prefix and a[len(a) - 1 - suffix] == b[len(b) - 1 - suffix]:
        suffix += 1
    if off < prefix:
        return off, False
    if off >= len(a) - suffix and len(a) - suffix > prefix:
        return len(b) - (len(a) - off), False
    if on_row and len(b) - suffix <= prefix < len(a) - suffix:
        return prefix, True         # one row unindented: text only went, and the marker stood on it
    for tag, i1, i2, j1, j2 in difflib.SequenceMatcher(None, a, b, autojunk=False).get_opcodes():
        if tag == "equal" and i1 <= off < i2:
            return j1 + (off - i1), False
        if tag in ("delete", "replace") and i1 <= off < i2:
            return j1, True
        if tag == "insert" and off == i1:
            # typed text pushes a marker standing there on; a replay of a
            # character record leaves it (buffer_carry_offset: off <= at)
            return (j1 if stay else j2), False
    return len(b), False


def _place_of_change(before, st, name, pre):
    """Where the text of the action @name went out or in, a row and a column of @before: the block's begin for a
    block taken out, the selection's for one deleted or replaced, else the cursor the key acted at (@pre).  Known
    from the action, so no diff of equal bytes has to guess it.  None when the action changes many places."""
    if name in ("block_delete", "edit_cut"):
        return before.mb
    if name in blocks.BLOCK_ACTIONS and name not in ("block_copy", "block_move", "edit_paste"):
        return None                 # a shift or a Change Case: every row of the block, not one place
    pushed = st.undo and (not before.undo or st.undo[-1] is not before.undo[-1])
    if (pushed and st.options.selection and name in SELECTION_REPLACERS
            and st.undo[-1].undo_marks is not None and before.mb != before.me):
        return st.undo[-1].undo_marks[0]
    if name == "replace_all":
        return None                 # every hit of the text
    if name == "edit_paste" and st.options.selection and (0, 0) <= before.mb < before.me:
        return before.mb            # a paste over the selection
    return pre


def _named_places(before, st, name):
    """The places a command names for its step (e_buffer_markers_carry_begin), in bytes of the text: ("moved", from,
    gone, to) for Block > Move, ("replaced", from, gone, in) for text taken out, put in or put in place of other
    text, ("lines",) for lines that trade places.  None for the other keys: their records carry the markers."""
    if name in ("move_line_up", "move_line_down"):
        return ("lines",)
    if name in ("duplicate_line", "duplicate_line_up"):
        first, last = lines.line_rows(before)
        return ("copied", first, last - first + 1)
    text, starts = _text_offsets(before.rows)
    grown = len(_text_offsets(st.rows)[0]) - len(text)

    def byte(p):
        return starts[p[0]] + min(p[1], len(before.rows[p[0]].data))

    begin, end = before.mb, before.me
    marked = 0 <= begin[0] and max(begin[0], end[0]) < len(before.rows) and byte(begin) < byte(end)
    if name == "block_move" and marked:
        return ("moved", byte(begin), byte(end) - byte(begin), byte((before.y, before.x)))
    replaced = name in ("block_delete", "edit_cut") or (
        before.options.selection and name in SELECTION_REPLACERS and st.undo[-1].undo_marks is not None)
    if replaced and marked:
        return ("replaced", byte(begin), byte(end) - byte(begin), grown + byte(end) - byte(begin))
    if name in ("block_copy", "edit_paste"):
        return ("replaced", byte((before.y, before.x)), 0, grown)
    return None


def _by_the_places(places, off, undo):
    """The byte a marker the user set since on byte @off goes to when a replay takes the step back (@undo) or makes it
    again (buffer_place_moved, buffer_place_replaced)."""
    kind, start, gone, other = places
    if kind == "moved":
        landed = other if other < start else other - gone
        at = other
        if undo:
            at = start + gone if other < start else start
            start, landed = landed, start
        if start <= off < start + gone:
            return off - start + landed
        if at <= off < start:
            return off + gone
        if start + gone <= off < at:
            return off - gone
        return off
    out, put_in = (other, gone) if undo else (gone, other)
    if not undo and gone == 0 and off == start:
        return off + put_in             # text put in at a marker pushes it on, the second time too
    if off <= start:
        return off
    if off < start + out:
        return start
    return off - out + put_in


# The keys that delete the selection or put text in its place.
SELECTION_REPLACERS = ("type", "enter", "tab", "edit_paste", "delete", "backspace")


def _markers_in_the_block_close_up(st, before):
    """A block deleted or cut: a marker on its text stands where the block began, also when the key took an unused
    indent elsewhere away with it, which a diff of the texts cannot tell from the block."""
    text, starts = _text_offsets(before.rows)
    _new, new_starts = _text_offsets(st.rows)
    a, b = (starts[y] + x for y, x in (before.mb, before.me))
    for n, (py, px) in enumerate(before.pt):
        if 0 <= py < len(starts) and a <= starts[py] + min(px, len(before.rows[py].data)) < b:
            st.pt[n] = _offset_point(st.rows, new_starts, a)


def line_layouts(rows):
    """[(first row, last row, the (bytes, end) of the rows)] of the lines the rows are wrapped over."""
    out, first = [], 0
    for y, r in enumerate(rows):
        if r.end == HARD or y == len(rows) - 1:
            out.append((first, y, tuple((x.data, x.end) for x in rows[first:y + 1])))
            first = y + 1
    return out


def reader_layout(layout, width, tabn=DEFAULT_TABN):
    """The rows the file reader makes of the line with this layout: from its bytes alone."""
    return tuple(blocks.wrap_reader(b"".join(data for data, _end in layout), width, layout[-1][1] == HARD, tabn))


def _fill_the_rows(st, before, name):
    """A line the key changed stands on the rows the file reader makes of it.  What stands on the text stays on its
    byte: at a wrap that is the start of the row below, but the end of the block, and the cursor on it, stay behind the
    last letter of the row above."""
    old = set(layout for _first, _last, layout in line_layouts(before.rows))
    rows, places, changed = [], {}, False
    points = {"cursor": (st.y, st.x), "mb": st.mb, "me": st.me}
    points.update((n, p) for n, p in enumerate(st.pt))
    for first, last, layout in line_layouts(st.rows):
        want = layout if layout in old else reader_layout(layout, st.width, st.options.tabn)
        made = [Row(data, end, st.rows[first + k].ident if first + k <= last else 0) for k, (data, end) in enumerate(want)]
        for k, row in enumerate(made):
            if first + k > last:
                row.ident = st.next_ident
                st.next_ident += 1
        _text, starts = _text_offsets(made)
        for key, (y, x) in points.items():
            if not first <= y <= last:
                continue
            if want == layout:
                places[key] = (len(rows) + y - first, x)
                continue
            off = sum(len(r.data) for r in st.rows[first:y]) + min(x, len(st.rows[y].data))
            is_end = x > 0 and st.me == (y, x) and key in ("me", "cursor")
            row = len(made) - 1
            while row > 0 and (starts[row] > off or (is_end and starts[row] == off)):
                row -= 1
            places[key] = (len(rows) + row, off - starts[row])
        changed = changed or want != layout
        rows.extend(made)
    if not changed:
        return
    st.fired.append("block_rewrap")
    st.rows = rows
    st.y, st.x = places.get("cursor", (st.y, st.x))
    st.mb, st.me = places.get("mb", st.mb), places.get("me", st.me)
    st.pt = [places.get(n, p) for n, p in enumerate(st.pt)]
    if st.undo and (not before.undo or st.undo[-1] is not before.undo[-1]):
        step = st.undo[-1]
        step.after = Snapshot(st)
        if step.redo_cursor is not None:
            step.redo_cursor = (st.y, st.x)


def _lines_of(rows):
    """[(first row, bytes)] of the lines the rows are wrapped over."""
    out, first = [], 0
    for y, r in enumerate(rows):
        if r.end == HARD or y == len(rows) - 1:
            out.append((first, b"".join(x.data for x in rows[first:y + 1])))
            first = y + 1
    return out


def _markers_on_shifted_lines(st, before):
    """Ctrl-K I puts the blanks in front of the first character of a line that is no blank: a marker on that character
    or behind it goes with it, one on the blanks before it stays.  By lines, so where a line wraps does not matter."""
    old, new = _lines_of(before.rows), _lines_of(st.rows)
    _text, starts = _text_offsets(before.rows)
    _new, new_starts = _text_offsets(st.rows)
    for n, (py, px) in enumerate(before.pt):
        if not 0 <= py < len(starts):
            continue
        at = max(k for k, (first, _data) in enumerate(old) if first <= py)
        if at >= len(new):
            continue
        first, data = old[at]
        byte = starts[py] - starts[first] + min(px, len(before.rows[py].data))
        blanks = len(data) - len(data.lstrip(b" \t\r\v\f"))
        put_in = len(new[at][1]) - len(data)
        if put_in > 0 and byte >= blanks:
            st.pt[n] = _offset_point(st.rows, new_starts, new_starts[new[at][0]] + byte + put_in)
        elif put_in >= 0:
            st.pt[n] = _offset_point(st.rows, new_starts, new_starts[new[at][0]] + byte)
        elif before.rows[first].end == SOFT and len(old) == len(new):
            # Ctrl-K U over a line that wraps: the last blanks go, and what stood on them stands where they were (a line
            # on one row has gone by its row already)
            to = min(byte, blanks + put_in) if byte < blanks else byte + put_in
            st.pt[n] = _offset_point(st.rows, new_starts, new_starts[new[at][0]] + to)


def _markers_on_lines_with_hits(st, before):
    """Change All in a line that wraps: a marker goes by the bytes of its line, whatever row it stands on now."""
    old, new = _lines_of(before.rows), _lines_of(st.rows)
    if len(old) != len(new):        # a hit or its replacement holds a line break
        return
    starts, new_starts = _text_offsets(before.rows)[1], _text_offsets(st.rows)[1]
    for n, (py, px) in enumerate(before.pt):
        if not 0 <= py < len(starts):
            continue
        at = max(k for k, (first, _data) in enumerate(old) if first <= py)
        (first, data), (to, now) = old[at], new[at]
        if before.rows[first].end == SOFT or st.rows[to].end == SOFT:
            byte, _gone = _marker_through(data, now, starts[py] - starts[first] + min(px, len(before.rows[py].data)),
                                          on_row=True)
            st.pt[n] = _offset_point(st.rows, new_starts, new_starts[to] + byte)


def _markers_go_with_the_block(st, before):
    """Block > Move: a marker on the block's text goes with it, one between the block and its new place moves by
    the block's length, any other stays on its byte; a marker at the very place the block goes in is pushed behind
    it.  From the block and the cursor of the state @before, not from the texts."""
    text, starts = _text_offsets(before.rows)
    new_text, new_starts = _text_offsets(st.rows)
    made = st.undo and (not before.undo or st.undo[-1] is not before.undo[-1])
    if before.mb[0] < 0 or (text == new_text and not made):
        return                  # refused, or no change; lines that read the same take their markers along in a step
    a, b = (starts[y] + x for y, x in (before.mb, before.me))
    y, x = before.y, min(before.x, len(before.rows[before.y].data))
    to = starts[y] + x
    if a <= to <= b:
        return
    for n, (py, px) in enumerate(before.pt):
        if not 0 <= py < len(starts):
            continue
        off = starts[py] + min(px, len(before.rows[py].data))
        if a <= off < b:
            off += to - a if to < a else to - b
        elif to <= off < a:
            off += b - a
        elif b <= off < to:
            off -= b - a
        st.pt[n] = _offset_point(st.rows, new_starts, off)


# How _follow_markers matches a marker to the text by position: not at all (a line command takes its lines with it),
# or a marker before the first changed byte stays and one at the place text goes in is pushed behind it.
BY_PLACE_NONE, BY_PLACE_BEFORE_IT = 0, 1


def _follow_markers_of_a_replay(st, step, old_rows):
    """_follow_markers for the Undo or Redo of @step.  Where its key made one change at a place the model knows, the
    markers go by that place: one at or before it stays, as the editor's record says (buffer_carry_offset), one behind
    keeps its letter.  A diff would have to guess it among equal letters."""
    old_text, old_starts = _text_offsets(old_rows)
    new_text, new_starts = _text_offsets(st.rows)
    at, grown = _acted_at(step), len(new_text) - len(old_text)
    there = None
    if at is not None and grown and not step.line_record and step.undo_marks is None and not step.trims:
        shorter, longer = sorted((old_text, new_text), key=len)
        if shorter[:at] == longer[:at] and shorter[at:] == longer[at + abs(grown):]:
            there = lambda off: off if off <= at else max(at, off + grown)      # noqa: E731
    if there is None:
        return _follow_markers(st, old_rows, st.rows, stay=_replay_leaves_markers(step))
    noted = {n: old_starts[y] + min(x, len(old_rows[y].data)) for n, (y, x) in enumerate(st.pt) if 0 <= y < len(old_rows)}
    st.pt = [_offset_point(st.rows, new_starts, there(noted[n])) if n in noted else p for n, p in enumerate(st.pt)]
    return noted


def _follow_markers(st, old_rows, new_rows, stay=False, apply=True, by_place=BY_PLACE_NONE, place=None,
                    row_by_row=False):
    """The markers follow their text from @old_rows to @new_rows (SC-edit-model-28):
    each one that is set goes with the byte it stood on; a marker that was
    never set stays unset.  @stay: the replay of a character record, which
    leaves a marker standing where text comes back (buffer_carry_offset).
    Returns {marker: its byte offset in the old text} for the markers that
    are set, which an Undo or Redo of the step brings back where the step
    moved or took them (_marker_notes)."""
    old_text, old_starts = _text_offsets(old_rows)
    key_old = [(r.ident, r.data, r.end) for r in old_rows]
    key_new = [(r.ident, r.data, r.end) for r in new_rows]
    if key_old == key_new:      # a letter typed over the same one: every marker stays, and Undo is to know it
        return {n: old_starts[py] + min(px, len(old_rows[py].data)) for n, (py, px) in enumerate(st.pt)
                if 0 <= py < len(old_rows)}
    blocks = [op for op in difflib.SequenceMatcher(None, key_old, key_new,
                                                   autojunk=False).get_opcodes()]
    removed = {}
    moved = []
    new_text, new_starts = _text_offsets(new_rows)
    prefix = 0
    while prefix < len(old_text) and prefix < len(new_text) and old_text[prefix] == new_text[prefix]:
        prefix += 1
    if place is not None and 0 <= place[0] < len(old_starts):
        # text that goes in equal to the text that stands there makes a diff run on past the place it went in
        # at: the cursor the key acted at is where it went in
        prefix = min(prefix, old_starts[place[0]] + min(place[1], len(old_rows[place[0]].data)))
    grown = len(new_text) - len(old_text)
    pure_insertion = grown > 0 and old_text[prefix:] == new_text[prefix + grown:]
    common_suffix = 0
    while (common_suffix < len(old_text) - prefix and common_suffix < len(new_text) - prefix
           and old_text[len(old_text) - 1 - common_suffix] == new_text[len(new_text) - 1 - common_suffix]):
        common_suffix += 1
    # @row_by_row: a block of rows indented, or a line command.  A row that is still there, by its identity, takes its
    # marker along by its own bytes, wherever it stands now (not a row that wraps: its bytes can be in the next).
    now_at = {r.ident: y for y, r in enumerate(new_rows)} if row_by_row else {}
    emptied = len(old_rows) == 1 and not old_rows[0].data and stay
    for n, (py, px) in enumerate(st.pt):
        if py < 0 or py >= len(old_rows):
            moved.append((py, px))
            continue
        off = old_starts[py] + min(px, len(old_rows[py].data))
        if emptied:         # Ctrl-U brings the whole text back over the empty line: the marker set there stays
            removed[n] = off
            moved.append((0, 0))
            continue
        there = now_at.get(old_rows[py].ident)
        ended = old_rows[py].end == HARD or (py == len(old_rows) - 1 and (py == 0 or old_rows[py - 1].end == HARD))
        if (there is not None and ended and new_rows[there].end == SOFT and there < len(new_rows) - 1
                and (py == 0 or old_rows[py - 1].end == HARD)):
            # the line wraps now: the marker goes by the bytes of the whole line
            last = there
            while last + 1 < len(new_rows) and new_rows[last].end == SOFT:
                last += 1
            line = b"".join(r.data for r in new_rows[there:last + 1])
            col, _gone = _marker_through(old_rows[py].data, line, min(px, len(old_rows[py].data)))
            removed[n] = off
            moved.append(_offset_point(new_rows, new_starts, new_starts[there] + col))
            continue
        if there is not None and ended and new_rows[there].end == HARD:
            col, _gone = _marker_through(old_rows[py].data, new_rows[there].data, min(px, len(old_rows[py].data)),
                                         on_row=True)
            removed[n] = off
            moved.append((there, col))
            continue
        if by_place and off < prefix:
            # text put in or taken out pushes only the markers behind the place it goes in: one before it keeps
            # its byte, whichever row the rows' identity makes of it
            removed[n] = off
            moved.append(_offset_point(new_rows, new_starts, off))
            continue
        replaced_end = len(old_text) - common_suffix
        if (by_place == BY_PLACE_BEFORE_IT and not pure_insertion and prefix < off < replaced_end
                and prefix + common_suffix < len(old_text)):
            # a marker inside the text a typed or pasted run replaced goes to the first byte of the new text
            removed[n] = off
            moved.append(_offset_point(new_rows, new_starts, min(prefix, len(new_text))))
            continue
        if by_place and off == prefix and not pure_insertion and prefix < len(old_text):
            # a change that starts at the marker's place (a selection replaced, text taken out from there) leaves
            # it on the first byte of what comes in, or at the seam when nothing does
            removed[n] = off
            moved.append(_offset_point(new_rows, new_starts, min(off, len(new_text))))
            continue
        if by_place and place is not None and off >= replaced_end and common_suffix:
            # behind the text that went: the marker's byte is as far from the end of the text as it was
            removed[n] = off
            moved.append(_offset_point(new_rows, new_starts, off + grown))
            continue
        if by_place and off == prefix and pure_insertion:
            # text put in at the very place of a marker pushes it behind the text, however the rows line up
            removed[n] = off
            moved.append(_offset_point(new_rows, new_starts, off + len(new_text) - len(old_text)))
            continue
        point, _gone = _marker_through_rows(blocks, old_rows, new_rows, py, px, stay)
        removed[n] = old_starts[py] + min(px, len(old_rows[py].data))
        moved.append(point)
    if apply:
        st.pt = moved
    return removed


def _marker_through_rows(blocks, old_rows, new_rows, py, px, stay=False):
    """Where the marker at (@py, @px) of @old_rows stands in @new_rows: the rows
    are matched by their identity and bytes (@blocks, a diff of the two row
    lists), so a row that kept its text takes the marker with it; in the run of
    rows that changed, the marker goes with its byte through the text of that
    run alone.  Returns (point, True when its text went)."""
    row = old_rows[py]
    key = (row.ident, row.data, row.end)
    if stay and px == 0:
        for tag, i1, _i2, _j1, _j2 in blocks:
            if tag == "insert" and i1 == py:
                return (py, 0), False      # rows come back at the place the marker stands: it stays there
    where = [k for k, r in enumerate(new_rows) if (r.ident, r.data, r.end) == key]
    if len(where) == 1:                    # the row came back whole, wherever: a line that moved
        return (where[0], min(px, len(row.data))), False
    for tag, i1, i2, j1, j2 in blocks:
        if not i1 <= py < i2:
            continue
        if tag == "equal":
            return (j1 + py - i1, px), False
        same_old = [r for r in old_rows[i1:i2] if (r.data, r.end) == (row.data, row.end)]
        same_new = [k for k in range(j1, j2)
                    if (new_rows[k].data, new_rows[k].end) == (row.data, row.end)]
        if len(same_old) == 1 and len(same_new) == 1 and same_new[0] != py - i1 + j1:
            return (same_new[0], min(px, len(row.data))), False     # a line that moved
        old_run, old_starts = _text_offsets(old_rows[i1:i2])
        new_run, new_starts = _text_offsets(new_rows[j1:j2])
        off = old_starts[py - i1] + min(px, len(old_rows[py].data))
        if j1 == j2:                       # every row of the run went
            if j1 < len(new_rows):
                return (j1, 0), True
            return (len(new_rows) - 1, len(new_rows[-1].data)), True
        to, gone = _marker_through(old_run, new_run, off, stay)
        row, col = _offset_point(new_rows[j1:j2], new_starts, to)
        return (j1 + row, col), gone
    return (py, px), False


def _marker_offset(st, n):
    """The byte of the text marker @n stands on (the place it will be settled
    to), or None when it is not set.  A byte, so the end of a soft row and the
    start of the next are one place."""
    py, px = st.pt[n]
    if py < 0 or not st.rows:
        return None
    _text, starts = _text_offsets(st.rows)
    py = min(py, len(st.rows) - 1)
    return starts[py] + utf8_glyph_floor(st.rows[py].data, px)


def _marker_notes(st, removed):
    """@removed {marker: byte it stood on before}: each the step moved or took,
    with the byte the step left it on, now.  Also a marker left on the same
    byte: other text can stand there (a letter typed over a selected one), and
    the replay must not take the marker for one inside the text that goes."""
    return {n: (before, _marker_offset(st, n)) for n, before in removed.items()}


def _joined_breakpoints_stay_gone(before, st):
    """A line that joined the one above lost its breakpoint; only the Undo of that join gives it back.  When a later
    key makes a line of its row again, the line is a new one."""
    shown = set(before.brp_rows())
    hidden = {r.ident for y, r in enumerate(before.rows) if r.ident in before.brp and y not in shown}
    after = st.undo[-1].after.rows
    for y in st.brp_rows():
        row = st.rows[y]
        if row.ident in hidden:
            old, row.ident = row.ident, st.next_ident
            st.next_ident += 1
            for r in after:
                if r.ident == old:
                    r.ident = row.ident


def _places(pt):
    """The places of the markers that are set, None for the others."""
    return [tuple(p) if p[0] >= 0 else None for p in pt]


def same_place(rows, p, q):
    """Do @p and @q name one byte of the text @rows?  The end of a wrapped row
    is the start of the next."""
    if tuple(p) == tuple(q):
        return True
    (y, x), (y1, x1) = sorted((tuple(p), tuple(q)))
    return 0 <= y and y1 == y + 1 < len(rows) and x1 == 0 and rows[y].end == SOFT and x == len(rows[y].data)


def _markers_as_the_step_left_them(st, left):
    """The markers that stand where the step left them (@left): the replay
    puts those back exactly, whatever equal text stands beside them."""
    return [n for n, (now, p) in enumerate(zip(st.pt, left)) if p is not None and same_place(st.rows, now, p)]


def _marker_since(st, step, live_rows, p, undo):
    """Where the marker the user set since the step at @p of @live_rows goes by the places its command named."""
    y, x = p
    if step.places[0] == "lines":
        now = [r for r, row in enumerate(st.rows) if row.ident == live_rows[y].ident]
        return (now[0], x) if len(now) == 1 else None
    if step.places[0] == "copied":
        _kind, first, n = step.places
        # Undo takes the copy away: from there to the same column of the line that remains
        return (y - n, x) if undo and first + n <= y < first + 2 * n else None
    _text, starts = _text_offsets(live_rows)
    off = _by_the_places(step.places, starts[y] + min(x, len(live_rows[y].data)), undo)
    return _offset_point(st.rows, _text_offsets(st.rows)[1], off)


def _markers_replayed(st, step, standing, live_pt, live_rows, undo):
    """After a replay: the markers of @standing go to the step's places on the
    side it reached; where the others went is written down in the step, so
    the replay the other way takes it back."""
    there, here = (step.pt_before, step.pt_after) if undo else (step.pt_after, step.pt_before)
    for n in range(len(st.pt)):         # a state read from a recording holds none
        if n in standing:
            if there[n] is not None:
                st.pt[n] = there[n]
        else:
            if step.places is not None and 0 <= live_pt[n][0] < len(live_rows):
                st.pt[n] = _marker_since(st, step, live_rows, live_pt[n], undo) or st.pt[n]
            here[n], there[n] = _places([live_pt[n], st.pt[n]])


def marker_is_the_users(st, n):
    """Marker @n was set by the user now: no step has a place for it any more."""
    for step in st.undo + st.redo:
        step.pt_before[n] = step.pt_after[n] = None
        for notes in (step.mk_undo, step.mk_redo):      # shared with the state before this key: changed in a copy
            if notes and n in notes:
                left = {k: v for k, v in notes.items() if k != n}
                if notes is step.mk_undo:
                    step.mk_undo = left
                else:
                    step.mk_redo = left


def _markers_left_standing(st, notes):
    """The markers of @notes that still stand where the step left them."""
    return {n: before for n, (before, left) in notes.items()
            if left is not None and _marker_offset(st, n) == left}


def _bring_markers_back(st, offsets):
    """An Undo or Redo returned text: each marker it held goes back to its byte."""
    if not offsets or not st.rows:
        return
    _text, starts = _text_offsets(st.rows)
    for n, off in offsets.items():
        st.pt[n] = _offset_point(st.rows, starts, off)


def _settle_markers(st):
    """e_buffer_markers_settle: every marker that is set goes onto a place of
    the text as it is now, once per key, wherever in the key the text changed:
    its row into the text, its column back to the start of its glyph."""
    if not st.rows:
        return
    settled = []
    for py, px in st.pt:
        if py >= 0:
            py = min(py, len(st.rows) - 1)
            px = utf8_glyph_floor(st.rows[py].data, px)
        settled.append((py, px))
    st.pt = settled


def _after_key(st, name, pre):
    """What the key loop does after every key: the anchor, the clamp, the
    column memory, and the autosave check before the next key."""
    st.fired.extend(["anchor_after_key", "find_mark_at_rest"])
    st.mb = _mark_inside(st.rows, st.mb)
    st.me = _mark_inside(st.rows, st.me)
    _settle_markers(st)
    if 0 <= st.y < len(st.rows):
        ln = len(st.rows[st.y].data)
        if st.x > ln:
            st.x = ln
            st.fired.append("cursor_clamped")
        if st.x < 0:
            st.x = 0
    st.ks = (st.y, st.x)        # the copy of the cursor the key loop takes: a place of the text
    base = name[len("shift_"):] if name.startswith("shift_") else name
    paging = base in lines.MOVES and _locked(st)     # Alt-Up and Alt-Down page a locked window
    # a key that edits text, in a window that cannot change, ends the key loop's
    # pass before the column memory is read (we_edit.c, e_key_edits_text)
    refused = name in REFUSED_BEFORE_COLUMN and _locked(st)
    if base not in VERTICAL_MOVES and not paging and not refused and 0 <= st.y < len(st.rows):
        st.clsv = visual_col(st.rows[st.y].data, st.x, st.options.tabn)
    if st.save_known and st.save > st.options.maxchg:
        st.fired.append("autosave_threshold")
        st.save = 1
        if st.options.autosave:
            st.fired.append("autosave_asv")
            st.asv = render_disk(st)
            st.autosaved = True


def _locked(st):
    return st.ins == INS_READONLY


def _toggle_mode(st, bit, rule):
    if _locked(st):
        st.fired.append("locked_refuses_modes")
        return
    st.fired.append(rule)
    st.ins ^= bit


# -- moves

def _glyphs(line):
    """The bytes each glyph of @line starts at, and its end behind the last."""
    at = [0]
    while at[-1] < len(line):
        at.append(at[-1] + utf8_seq_len(line, at[-1]))
    return at


def _along_the_text(rows, y, x, base):
    """Left, Right and the word keys.  The rule: they go along the line as the user wrote it, one glyph or one word a
    press, and from an end of the line over its break; where the window wraps the line is no place of the text.  So the
    rows are put together first, and the row of the answer is looked for last."""
    first = y
    while first > 0 and rows[first - 1].end == SOFT:
        first -= 1
    last = y
    while last < len(rows) - 1 and rows[last].end == SOFT:
        last += 1
    line = b"".join(r.data for r in rows[first:last + 1])
    off = sum(len(r.data) for r in rows[first:y]) + x
    back = base in ("left", "word_left")
    if back and off == 0:
        return (first - 1, len(rows[first - 1].data)) if first > 0 else (y, x)
    if not back and off >= len(line):
        return (last + 1, 0) if last < len(rows) - 1 else (y, x)
    at = _glyphs(line)
    if base == "right":
        off = min(g for g in at if g > off)
    elif base == "left":
        off = max(g for g in at if g < off)
    elif base == "word_right":
        off = su_lblk(off, line)
    else:
        off = su_rblk(off, line)
    row = first
    while row < last and off >= len(rows[row].data):
        off -= len(rows[row].data)
        row += 1
    return row, off


def _move(st, name):
    shift = name.startswith("shift_")
    base = name[len("shift_"):] if shift else name
    rows = st.rows
    st.fired.append("cursor_keys")
    st.fired.append("cursor_detail")
    tabn = st.options.tabn
    last = len(rows) - 1
    y, x = st.y, st.x
    data = rows[y].data
    cy, cx, ay, ax, ey, ex = st.view
    height = ey - ay
    if base == "up":
        if y > 0:
            y -= 1
        x = byte_at_col(rows[y].data, st.clsv, tabn)
    elif base == "down":
        if y < last:
            y += 1
        x = byte_at_col(rows[y].data, st.clsv, tabn)
    elif base == "page_down":
        y = min(y + height - 2, last)
        x = byte_at_col(rows[y].data, st.clsv, tabn)
    elif base == "page_up":
        y = max(y - ey + ay + 2, 0)
        x = byte_at_col(rows[y].data, st.clsv, tabn)
    elif base in ("left", "right", "word_left", "word_right"):
        if base == "word_right" and y == last and x >= len(data):
            st.fired.append("end_of_text_stays")
        y, x = _along_the_text(rows, y, x, base)
    elif base == "home":
        x = 0
    elif base == "end":
        x = len(data)
    elif base == "file_start":
        # the start of the text, on the first row too, in both styles
        # (compatibility chapter: Ctrl-Page Up there moves to the first column)
        x = 0
        y = 0
    elif base == "file_end":
        y = last
        x = len(rows[last].data)
    elif base == "window_top":
        x = 0
        y = cy
    elif base == "window_bottom":
        bottom = height + cy - 1
        if bottom < len(rows):
            y = bottom - 1
        else:
            y = last
        if 0 <= y < len(rows):
            x = len(rows[y].data)
    if 0 <= y < len(rows):
        x = utf8_glyph_floor(rows[y].data, x)     # e_buffer_cursor_set
    st.y, st.x = y, x
    if shift:
        _shift_marks(st)
    elif st.options.selection and not st.block_open:
        st.fired.append("sel_collapse_on_move")
        st.mb = st.me = (y, x)


def _shift_marks(st):
    """The block after a Shift-move, from the anchor (the cursor before it)."""
    st.fired.append("shift_marks")
    st.fired.append("shift_marks_detail")
    ks = st.ks
    cur = (st.y, st.x)
    has_block = not same_place(st.rows, st.mb, st.me)
    if has_block and same_place(st.rows, ks, st.mb):
        fixed = st.me
    elif has_block and same_place(st.rows, ks, st.me):
        fixed = st.mb
    else:
        fixed = ks
    # e_buffer_block_set: the two ends, the earlier one first
    st.mb, st.me = min(fixed, cur), max(fixed, cur)


# -- edits

def _edit(st, action):
    if _locked(st):
        st.fired.append("locked_keeps_text")
        st.status = STATUS_READ_ONLY
        return
    name = action.name
    sel = _selection_for(st, name)
    if sel is not None and name == "tab" and not _in_one_line(st, sel):
        # a Tab over several lines indents them, as Ctrl-K I does
        blocks.apply_action(st, Action("block_indent"))
        return
    before = Snapshot(st)
    rows = Rows(st)
    line_record = False
    st.word_cut = None
    recorded = False            # a step even when the text comes out the same
    if sel is not None:
        _replace_selection(st, rows, action, sel)
        # from the end of a wrapped row to the start of the next no byte is selected: a deletion takes nothing
        recorded = name not in ("delete", "backspace") or not same_place(before.rows, *sel)
    elif name == "type":
        _type(st, rows, action.arg)
    elif name == "enter":
        at_wrap = st.x == 0 and rows.goes_on(st.y)
        if at_wrap:             # the end of the row above is the same place: it gets the break, no empty row comes
            wrap = (st.y, st.x)
            st.y, st.x = st.y - 1, rows.str_len(st.y - 1)
            st.mb, st.me = ((st.y, st.x) if p == wrap else p for p in (st.mb, st.me))   # the block's ends go along
        _enter(st, rows)
    elif name == "tab":
        recorded = _tab(st, rows)
    elif name == "backspace":
        line_record = _backspace(st, rows)
    elif name == "delete":
        _delete(st, rows)
    elif name == "delete_word":
        _delete_word(st, rows)
    elif name == "delete_word_left":
        _delete_word_left(st, rows)
    elif name == "kill_to_eol":
        _kill_to_eol(st, rows)
    elif name == "delete_line":
        line_record = True
        _delete_line(st, rows)
    rows.commit()
    if recorded or [(r.end, r.data) for r in before.rows] != st.lines():
        if name in ("delete", "delete_word", "delete_word_left", "kill_to_eol") and _ai_pending_row(st) == st.y:
            st.ai = None        # a change of its line makes the indent the user's, though the blanks be the same
        _push_step(st, before, action, line_record)
        if sel is not None:
            st.undo[-1].undo_marks = sel
            # the cursor at the end of the selection it was at; where the key left it after Redo
            st.undo[-1].undo_cursor, st.undo[-1].redo_cursor = before.cursor, (st.y, st.x)
        elif name == "tab" and getattr(st, "tab_erased_to", None) is not None:
            # the blanks Tab erased are its first piece, so the last one an
            # Undo puts back: the cursor stands behind them, text changed or not
            st.undo[-1].undo_cursor = st.tab_erased_to
        elif name in ("delete_word", "delete_word_left", "kill_to_eol") and st.word_cut is not None:
            # letters of several rows: one step of several pieces, Undo behind the text it gives back
            step = st.undo[-1]
            step.undo_cursor, step.redo_cursor = st.word_cut, (st.y, st.x)
            at = _text_offsets(st.rows)[1][st.y] + st.x         # the text in front of the cursor is as it was
            step.undo_marks = (_offset_point(before.rows, _text_offsets(before.rows)[1], at), st.word_cut)
            step.keeps_block = step.marks_what_went = True
        elif name == "delete_line":
            # the manual: Ctrl-U puts the cursor back where it was, and Ctrl-R where the key left it.  Said here and
            # not read from the editor's record, which would agree with itself whatever it holds
            st.undo[-1].undo_cursor = before.cursor
            st.undo[-1].redo_cursor = (st.y, st.x)
            st.undo[-1].keeps_block = True      # compatibility.texi, Undo of Ctrl-Y: the block goes with it


# The keys that replace a selection (Tab over several lines indents them).
SELECTION_KEYS = ("type", "enter", "tab", "backspace", "delete")


def _selection_for(st, name):
    """The selection (begin, end) a key replaces, or None: the block mode is
    the selection and the block holds a character.  A Tab over several lines
    is returned too: _edit indents them."""
    if not st.options.selection or name not in SELECTION_KEYS:
        return None
    b, e = st.mb, st.me
    if b[0] < 0 or e[0] < 0 or b[0] >= len(st.rows):
        return None
    if e[0] >= len(st.rows):
        e = (len(st.rows) - 1, len(st.rows[-1].data))
    if e <= b:
        return None
    return (b, e)


def _row_bytes(rows, y):
    """The bytes of row @y with its line break (e_sel_row_bytes)."""
    return rows.str_len(y) + (1 if rows.hard(y) else 0)


def _replace_selection(st, rows, action, sel):
    """e_selection_run: delete the selection's bytes at the place it began,
    then act there; one step, the block empty at the cursor afterwards."""
    (by, bx), (ey, ex) = sel
    name = action.name
    st.fired.extend(["sel_typing_replaces" if name in ("type", "enter", "tab")
                     else "sel_delete_keys", "sel_one_step", "sel_undo_marks"])
    markers = list(st.pt)
    below = rows.ids[ey] if name == "enter" and ex == 0 and ey > by and ey < rows.nlines and rows.hard(ey - 1) else None
    delete_selection_bytes(st, rows, sel)
    if by >= rows.nlines and name in ("type", "tab", "enter"):
        # the selection was the whole of a last row with no line break: what
        # comes in stands on a row of its own (e_sel_past_last_row)
        rows.insert_blank(rows.nlines)
        st.y, st.x = rows.nlines - 1, 0
    if name == "type":
        st.ai = None                # what the user typed is no unused indent, though it be a blank over a blank
        if not st.ins & INS_INSERT:
            st.fired.append("sel_overwrite")
        rows.ins_nchar(action.arg, st.x, st.y)
    elif name == "tab":
        rows.ins_nchar(b"\t", st.x, st.y)
    elif name == "enter":
        _enter(st, rows)
        if below is not None and st.y > by and below not in rows.ids[:st.y]:
            if st.ai is not None and st.ai[0] == rows.ids[st.y]:
                st.ai = (below, st.ai[1])       # with the indent this Return put on it
            rows.ids[st.y] = below      # the line the selection ended in front of stands there as before
    # a bookmark goes with its text from the rows the key began with to the
    # rows it ended with (step: _follow_markers); the half-way row with the
    # selection gone is no place for it to be put on
    st.pt = markers
    st.mb = st.me = (st.y, st.x)


def delete_selection_bytes(st, rows, sel):
    """Delete the selection's bytes at the place it began, the line breaks
    inside it included, and put the cursor there (e_sel_replace_pieces)."""
    (by, bx), (ey, ex) = sel
    if by == ey:
        left = ex - bx
    else:
        left = _row_bytes(rows, by) - bx
        for y in range(by + 1, ey):
            left += _row_bytes(rows, y)
        left += ex
    y, x = by, bx
    # text of one line that wraps, from its start: the line stays, and its breakpoint with it
    line = rows.ids[by] if bx == 0 and rows.line_first(by) == by and ey <= rows.line_last(by) else None
    while left > 0 and y < rows.nlines:
        n = min(left, _row_bytes(rows, y) - x)
        if n < 0:
            break
        if n == 0:                      # the end of a soft row: the text goes on in the next one
            y, x = y + 1, 0
            continue
        rows.del_nchar(x, y, n)
        left -= n
    if line is not None and by < rows.nlines:
        rows.ids[by] = line
    if y >= rows.nlines:                # the last row went whole: the text ends at the row above
        y = rows.nlines - 1
        x = rows.str_len(y)
    st.y, st.x = y, x


def _type(st, rows, data):
    """A typed key: its bytes, or in Alt-J's mode a control key's byte."""
    y, x = st.y, st.x
    if len(data) == 1 and data[0] <= CONTROL_MAX and data[0] != TAB:
        st.fired.append("literal_mode_inserts_controls")
    if len(data) > 1 or data[0] > ASCII_MAX:
        st.fired.append("type_multibyte_inserts")
        rows.ins_nchar(data, x, y)
        return
    if st.ins & INS_INSERT:
        st.fired.append("type_insert")
        rows.ins_nchar(data, x, y)
    else:
        st.fired.append("type_overwrite")
        rows.put_char(data[0])


def _enter(st, rows):
    st.fired.extend(["enter_splits", "enter_cursor_next_row", "enter_one_step"])
    y, x = st.y, st.x
    # a selection this Return replaces has gone from @rows already, and its row may hold the text of the line below now
    trimming = _ai_pending_row(st) == y and rows.content(y) == b" " * st.ai[1]
    width = 0
    if trimming:
        # e_car_ret: the new line's indent is read from the text before the
        # indent of this line goes, then this line is emptied and broken
        width = _indent_width_ahead(st, rows)
        st.fired.append("trim_auto_indent")
        if y == rows.nlines - 1 and not rows.hard(y):
            x = st.x = rows.str_len(y)      # emptied, a last row with no break would go: it is broken first
        else:
            if rows.str_len(y) > 0:
                rows.del_nchar(0, y, rows.str_len(y))
            x = st.x = 0
    ln = rows.str_len(y)
    at_text_end = x == ln and not rows.hard(y) and y == rows.nlines - 1
    if x == ln and not rows.hard(y):
        st.fired.append("enter_soft_end_hardens")
    rows.split_line(y, x)
    if trimming and rows.str_len(y) > 0:
        rows.del_nchar(0, y, rows.str_len(y))
    rows.count(SAVE_PER_CHAR)
    if at_text_end:             # a last line with no break: it gets one, and the new line opens below it
        rows.insert_blank(y + 1)
        rows.count(SAVE_PER_CHAR)
    if y < rows.nlines - 1:
        st.y, st.x = y + 1, 0
    if trimming:
        if width > 0:
            rows.ins_nchar(b" " * width, 0, st.y)
            st.x = width
    elif st.flg & FLG_AUTOINDENT:
        _enter_indent(st, rows)
    _ai_remember(st, rows)


def _indent_width_ahead(st, rows):
    """The blanks Return's new line would get if the break were made now at
    the cursor: what e_car_a_ind_width reads from the user's text before
    anything changes."""
    sc = st.copy()
    scr = Rows(sc)
    y, x = sc.y, sc.x
    scr.split_line(y, x)
    if y < scr.nlines - 1:
        sc.y, sc.x = y + 1, 0
    if sc.flg & FLG_AUTOINDENT:
        _enter_indent(sc, scr)
    st.fired.extend(f for f in sc.fired if f.startswith("enter_indent"))
    return sc.x


def _ai_remember(st, rows):
    """e_auto_indent_mark_new_line: Return indented the line the cursor is
    on; the owner remembers that indent (Options: Trim Auto-indent)."""
    if st.options.trim_auto_indent and st.x > 0 and st.y < rows.nlines:
        st.ai = (rows.ids[st.y], st.x)
    else:
        st.ai = None


def _ai_pending_row(st):
    """e_auto_indent_pending_row: the row that still holds only the indent
    Return put on it, or -1."""
    if not st.options.trim_auto_indent or st.ai is None:
        return -1
    ident, x = st.ai
    for y, r in enumerate(st.rows):
        if r.ident == ident:
            if r.data == b" " * x:
                return y
            return -1
    return -1


def _ai_keep_or_forget(st):
    """The owner forgets the pending indent as soon as anything but its own
    taking off changes its row, or the row goes (Undo and Redo too)."""
    if st.ai is None:
        return
    if _ai_pending_row(st) < 0:
        st.ai = None


def _ai_take_off(st, before_state, action):
    """e_auto_indent_take_off, inside the key's own step: the key left the
    line whose indent is pending, so its blanks go.  A key that made a step
    of its own gets the removal in it; a key that made none gets one."""
    y = _ai_pending_row(st)
    if y < 0 or y == st.y:
        return
    # by the step, not by the number of them: a full list drops its oldest for the new one
    pushed = bool(st.undo) and (not before_state.undo or st.undo[-1] is not before_state.undo[-1])
    snap = Snapshot(st)
    snap.cursor = (before_state.y, before_state.x)      # an Undo puts the user back on the line the key left
    st.fired.extend(["trim_auto_indent", "trim_one_step"])
    rows = Rows(st)
    rows.del_nchar(0, y, st.ai[1])
    rows.commit()
    st.ai = None
    if pushed:
        st.undo[-1].after = Snapshot(st)
        st.undo[-1].redo_cursor = (st.y, st.x)      # the indent goes last, and a Redo ends where the key had ended
        st.undo[-1].trims = True
    else:
        st.undo.append(Step(snap, Snapshot(st), action, False, st.ins))
        st.redo = []
        st.opaque_redo = 0
        while st.ud > _undo_limit(st):
            if st.opaque_undo:
                st.opaque_undo -= 1
            else:
                st.undo.pop(0)


def _enter_indent(st, rows):
    """e_car_a_ind: the new row's indent from the line above."""
    st.fired.append("enter_autoindent")
    y = st.y
    if y == 0:
        return
    tabn = st.options.tabn
    j = y
    while True:
        j -= 1
        while rows.goes_on(j):          # the line's indent, not that of the row it wrapped to
            j -= 1
        s = rows.line_content(j)
        i = k = 0
        while k < len(s) and (_isspace(s[k]) or (i < len(s) and s[i] == BRACE_OPEN)):
            if not _isspace(s[k]) or s[k] == TAB:
                st.fired.append("enter_indent_quirks")
            i = _tab_col(i, s[k], tabn)
            k += 1
        nxt = s[k] if k < len(s) else NUL
        if not (j > 0 and nxt == HASH):
            break
        st.fired.append("enter_indent_quirks")
    if k == len(s) and k > 0 and s[k - 1] == BRACE_OPEN:
        st.fired.append("enter_indent_quirks")
        i -= 1
    if i > 0:
        rows.ins_nchar(b" " * i, 0, y)
        st.x = i


def _first_nospace(s):
    for k, c in enumerate(s):
        if not _isspace(c):
            return k
    return -1


def _above_indent_col(rows, line, tabn):
    """The screen column where the nearest line above row @line that has text
    starts it; every line above counts, the first too, and one of blanks
    does not.  0 when no line above has text."""
    for ln in range(line - 1, -1, -1):
        if rows.goes_on(ln):
            continue
        t = rows.line_content(ln)
        k = _first_nospace(t)
        if k > -1:
            return visual_col(t, k, tabn)
    return 0


def _indent_replace(st, rows, x, y, n_out, ins):
    """e_indent_replace: @n_out bytes at column @x go and @ins comes in there.  A last row with no line break goes with
    its last byte, so there the new indent goes in first, behind the old one."""
    if n_out > 0 and x == 0 and n_out >= rows.str_len(y) and y == rows.nlines - 1 and not rows.hard(y):
        st.x = n_out
        rows.ins_nchar(ins, n_out, y)
        cursor_x = st.x - n_out
        rows.del_nchar(0, y, n_out)
        st.y, st.x = y, max(0, cursor_x)
        return
    if n_out > 0:
        rows.del_nchar(x, y, n_out)
    rows.ins_nchar(ins, x, y)


def _tab(st, rows):
    """Tab.  Returns True when it is one step whatever the text becomes:
    with auto-indent the blanks erased and the indent put in are recorded
    even when they leave the row as it was (three blanks for three)."""
    if not st.flg & FLG_AUTOINDENT:
        st.fired.append("tab_literal")
        if st.ins & INS_INSERT:
            rows.ins_nchar(b"\t", st.x, st.y)
        else:
            rows.put_char(TAB)
        return False
    st.fired.extend(["tab_autoindent", "tab_one_step"])
    tabn = st.options.tabn
    line = st.y
    s = rows.content(line)
    fk = _first_nospace(s)
    do_ai = False
    n_out = 0
    st.tab_erased_to = None
    line_ends = rows.hard(line) or line == rows.nlines - 1
    if fk > -1:
        if st.x > fk:
            do_ai = line_ends and all(_isspace(c) for c in s[st.x:])
            if do_ai:
                n_out = len(s) - st.x
                st.tab_erased_to = (line, len(s))
        else:
            do_ai = True
    else:
        do_ai = True
        if len(s) > 0 and line_ends:
            n_out = len(s) - st.x
            st.tab_erased_to = (line, len(s))
    first = rows.line_first(line)
    before = b"".join(rows.content(r) for r in range(first, line)) + s[:st.x]
    if not do_ai or (first != line and before.strip(b" \t\r\v\f")):
        ins = b"\t"
    else:                       # in the line's indent, also right behind it where the line wraps there
        x = _above_indent_col(rows, first, tabn)
        cursor_col = visual_col(before, len(before), tabn)
        col = st.options.autoindent_col
        if cursor_col < x:
            ins = b" " * (x - cursor_col)
        elif cursor_col < x + col:
            ins = b" " * (x + col - cursor_col)
        else:
            ins = b"\t"
    _indent_replace(st, rows, st.x, st.y, n_out, ins)
    return True


def _back_over_char(data, x):
    """The byte where the glyph before @x starts."""
    return utf8_char_before(data, x)


def _cursor_to_row_end_or_last_glyph(st, rows):
    """Backspace joining onto row st.y: the cursor stands at its end, and on
    its last glyph, whole, when the row goes on without a line break."""
    data = rows.content(st.y)
    st.x = len(data)
    if not rows.hard(st.y) and st.x > 0:
        st.x = utf8_char_before(data, st.x)


def _backspace(st, rows):
    """Backspace; returns True when a whole line went (a line record)."""
    st.fired.append("backspace_char")
    y, x = st.y, st.x
    if y == 0 and x == 0:
        return False
    data = rows.content(y)
    if len(data) == 0:
        st.fired.extend(["backspace_joins", "backspace_cursor_rows"])
        rows.delete_line(y)
        st.y = y - 1
        _cursor_to_row_end_or_last_glyph(st, rows)
        return True
    autoindent = (st.flg & FLG_AUTOINDENT) != 0
    if x > 0:
        nx = _back_over_char(data, x)
        st.x = nx
        if autoindent and all(_isspace(c) for c in data[:x]) and y > 0 and not rows.goes_on(y):
            _backspace_reindent(st, rows, x)
        elif not (autoindent and _isspace(data[nx]) and _backspace_line(st, rows)):
            rows.del_nchar(nx, y, x - nx)
            if y >= rows.nlines:        # the last row went whole: the text ends at the row above
                st.y = rows.nlines - 1
                st.x = rows.str_len(st.y)
        return False
    st.fired.extend(["backspace_joins", "backspace_cursor_rows"])
    st.y = y - 1
    _cursor_to_row_end_or_last_glyph(st, rows)
    if autoindent and _indent_through_cursor(st, rows):
        _backspace_reindent(st, rows, st.x)
        return False
    if autoindent and rows.goes_on(st.y) and rows.hard(st.y) and _backspace_line(st, rows):
        return False
    rows.del_nchar(st.x, st.y, rows._char_bytes_at(st.x, st.y))
    return False


def _indent_through_cursor(st, rows):
    """Backspace at a row start with auto-indent: after the cursor went to
    the end of the row above, is that row blank up to and including the
    byte under the cursor (its line break counts as one)?  Then the key is
    a Backspace inside an indent, the line goes back to the indent of the
    last line above, and the join is part of it (e_backspace_at_row_start
    runs e_del_a_ind_plan there: see e_backspace_at_row_start and
    e_del_a_ind_plan in we_edit.c)."""
    if st.y <= 0 or rows.goes_on(st.y):
        return False
    data = rows.content(st.y)
    if not all(_isspace(c) for c in data[:st.x]):
        return False
    return st.x >= len(data) or _isspace(data[st.x])


def _line_spot(rows, first, off):
    """e_line_spot: the place @off bytes into the line that starts at row @first; where a row ends and the line goes on,
    the start of the row below; the end of the text when the line's row is gone, as a last row without a break goes with
    its last byte."""
    if first >= rows.nlines:
        return rows.nlines - 1, rows.str_len(rows.nlines - 1)
    y = first
    while off >= rows.str_len(y) and rows.goes_on(y + 1):
        off -= rows.str_len(y)
        y += 1
    return y, off


def _backspace_line(st, rows, tabs=False):
    """Backspace with auto-indent inside an indent that runs on below the line's first row, or that has tabs to become
    blanks (@tabs), which can carry it there (e_del_a_ind_plan's in_line, e_del_a_ind_line_pieces): the line goes back
    to the indent of the last line above, however it wraps, and the blanks it begins with stay.  The cursor stands on
    the byte to take.  Returns False when this is not such a place."""
    if not tabs and not rows.goes_on(st.y):
        return False
    first = rows.line_first(st.y)
    off = sum(rows.str_len(k) for k in range(first, st.y)) + st.x
    text = rows.line_content(first)
    indent = 0
    while indent < len(text) and _isspace(text[indent]):
        indent += 1
    on_break = indent == len(text) and off == indent and st.x == rows.str_len(st.y) and rows.hard(st.y)
    if first == 0 or (off >= indent and not on_break):
        return False
    st.fired.extend(["backspace_autoindent", "backspace_indent_one_step"])
    tabn = st.options.tabn
    col = 0
    for c in text[:off + 1]:
        col = _tab_col(col, c, tabn)
    col -= 1
    above = None
    for jj in range(first - 1, -1, -1):
        if rows.goes_on(jj):
            continue
        t = rows.line_content(jj)
        i = k = 0
        while k < len(t) and _isspace(t[k]):
            i = _tab_col(i, t[k], tabn)
            k += 1
        if k < len(t) and t[k] != HASH and i <= col:
            above = i
            break
    kept = col if above is None else above
    gone = off + 1
    lead = 0
    while lead < kept and lead < gone and text[lead] == SPACE:
        lead += 1
    if kept > lead:
        y, x = _line_spot(rows, first, lead)
        rows.ins_nchar(b" " * (kept - lead), x, y)
    left = gone - lead
    while left > 0:
        y, x = _line_spot(rows, first, kept)
        take = min(rows.str_len(y) + rows.hard(y) - x, left)
        if take <= 0:
            break
        rows.del_nchar(x, y, take)
        left -= take
    st.y, st.x = _line_spot(rows, first, 0 if above is None else above)
    return True


def _backspace_reindent(st, rows, x0):
    """Backspace in front of the first visible character with auto-indent:
    the line goes back to the indent of the last line above that started
    before the cursor (e_del_a_ind once the branch is taken)."""
    st.fired.extend(["backspace_autoindent", "backspace_indent_one_step"])
    tabn = st.options.tabn
    y = st.y
    bx = st.x
    s = rows.content(y)
    col = 0
    j = 0
    while j <= bx:
        c = s[j] if j < len(s) else NUL
        col = _tab_col(col, c, tabn)
        j += 1
    if col != j:
        st.fired.append("backspace_autoindent_detail")
        if _backspace_line(st, rows, tabs=True):
            return
        _indent_replace(st, rows, 0, y, j, b" " * col)
        bx = col - 1
    found = False
    for jj in range(y - 1, -1, -1):
        if rows.goes_on(jj):
            continue
        t = rows.line_content(jj)
        i = k = 0
        while k < len(t) and _isspace(t[k]):
            i = _tab_col(i, t[k], tabn)
            k += 1
        if k < len(t) and t[k] != HASH and i <= bx:
            n = bx - i + 1
            bx -= n - 1
            found = True
            break
    if not found:
        st.fired.append("backspace_autoindent_detail")
        bx = 0
        n = 1
    st.x = bx
    rows.del_nchar(bx, y, n)
    if y >= rows.nlines:                # the last row went whole: the text ends at the row above
        st.y = rows.nlines - 1
        st.x = rows.str_len(st.y)


def _delete(st, rows):
    st.fired.append("delete_char")
    rows.cursor_off_wrap()
    y, x = st.y, st.x
    buf = rows.bufs[y]
    if buf[x] == NUL or (y >= rows.nlines - 1 and buf[x] == WR):
        st.fired.append("delete_edges")
        return
    data = rows.content(y)
    n = 1
    if x < len(data):
        n = utf8_seq_len(data, x)
    rows.del_nchar(x, y, n)
    if x == 0 and 0 < y and y >= rows.nlines:   # the last row went whole: the text ends at the row above
        st.y, st.x = rows.nlines - 1, rows.str_len(rows.nlines - 1)


def _delete_word(st, rows):
    y, x = st.y, st.x
    data = rows.content(y)
    if y == rows.nlines - 1 and x >= len(data):
        st.fired.append("end_of_text_stays")
        return
    st.fired.extend(["ctrl_t_word", "ctrl_t_extent"])
    while x >= rows.str_len(y) and not rows.hard(y):    # from the end of a wrapped row: the row below starts there
        y, x = y + 1, 0
    st.y, st.x = y, x
    if x >= rows.str_len(y):
        rows.del_nchar(x, y, 1)
        return
    line = b"".join(rows.content(k) for k in range(y, rows.line_last(y) + 1))
    if rows.hard(rows.line_last(y)):
        line += b"\n"                       # the last word of a line goes with the line break
    _delete_in_line(st, rows, y, x, su_lblk(x, line) - x)


def _delete_word_left(st, rows):
    """Ctrl-O T, Ctrl-Backspace and Alt-Backspace: from the start of the word Ctrl-Left goes to, on whichever row of the
    line it is, up to the cursor; at the start of a line only the move to the end of the line above."""
    y, x = st.y, st.x
    first = rows.line_first(y)
    off = sum(rows.str_len(k) for k in range(first, y)) + x
    st.fired.extend(["ctrl_t_word", "ctrl_t_extent"])
    if off == 0:
        if y > 0:
            st.y, st.x = y - 1, rows.str_len(y - 1)
        return
    line = b"".join(rows.content(k) for k in range(first, rows.line_last(y) + 1))
    start = su_rblk(off, line)
    y, x = first, start
    while x >= rows.str_len(y) and not rows.hard(y) and y < rows.nlines - 1:
        x -= rows.str_len(y)
        y += 1
    st.y, st.x = y, x
    _delete_in_line(st, rows, y, x, off - start)


def _delete_in_line(st, rows, y, x, n):
    """Take @n bytes of the line out from (@y, @x), its line break one of them when it is the last: row by row, what is
    left of a row fills up from the one below."""
    def size(k):
        return rows.str_len(k) + (1 if rows.hard(k) else 0)

    here = size(y) - x
    if n > here:
        end_y, end_x = y + 1, n - here
        while end_x >= size(end_y) and end_y < rows.nlines - 1:
            end_x -= size(end_y)
            end_y += 1
        st.word_cut = (end_y, min(end_x, rows.str_len(end_y)))  # several pieces: Undo stands behind what it gives back
    while n > 0 and y < rows.nlines:
        take = min(n, size(y) - x)
        if take == 0:
            y, x = y + 1, 0
            continue
        rows.del_nchar(x, y, take)
        n -= take
    if y >= rows.nlines:                    # the last row went whole: the text ends at the row above
        y = rows.nlines - 1
        x = rows.str_len(y)
    st.y, st.x = y, x


def _kill_to_eol(st, rows):
    st.fired.append("kill_to_eol")
    rows.cursor_off_wrap()
    y, x = st.y, st.x
    n = sum(rows.str_len(k) for k in range(y, rows.line_last(y) + 1)) - x
    if n > 0:                   # else nothing to the right of the cursor
        _delete_in_line(st, rows, y, x, n)


def _delete_line(st, rows):
    st.fired.extend(["ctrl_y_line", "ctrl_y_cursor"])
    first = rows.line_first(st.y)           # the whole line, on however many rows it stands
    n = rows.line_last(st.y) - first + 1
    if rows.nlines == n:
        st.fired.append("ctrl_y_only_line")
    rows.delete_line(first, n)
    st.y = first if first < rows.nlines else rows.line_first(rows.nlines - 1)
    # the key's landing: the line that came up, or the one above the last, on the column the user chose
    st.x = byte_at_col(rows.content(st.y), st.clsv, st.options.tabn)


# -- undo

def _undo_limit(st):
    return st.options.numundo + UNDO_EXTRA_STEPS


def _push_step(st, before, action, line_record):
    if not any(r in st.fired for r in ONE_STEP_RULES):
        st.fired.append("one_step_per_action")
    st.fired.extend(["undo_bound", "undo_bound_extra", "fresh_change_clears_redo",
                     "line_identity"])
    st.undo.append(Step(before, Snapshot(st), action, line_record, st.ins))
    st.undo[-1].sign, st.undo[-1].last_line = st.sign_was, st.last_line_was
    st.redo = []
    st.opaque_redo = 0
    _undo_list_bound(st)


def _undo_list_bound(st):
    """The oldest steps past Num. Undo go, also when Ctrl-R puts one back after the user lowered the number."""
    while st.ud > _undo_limit(st):
        if st.opaque_undo:
            st.opaque_undo -= 1
        else:
            st.undo.pop(0)


def _restore(st, snap):
    st.rows = [Row(r.data, r.end, r.ident) for r in snap.rows]
    st.y, st.x = snap.cursor
    if 0 <= st.y < len(st.rows):
        st.x = utf8_glyph_floor(st.rows[st.y].data, st.x)   # e_buffer_cursor_set


def _marks_after_taking_out(live_rows, live_marks, new_rows, start, end):
    """The block @live_marks on @live_rows after the text from @start to
    @end (as the live rows hold it) is taken out, leaving @new_rows: a mark
    inside goes to where the text began, one after it moves back by its
    length (e_buffer_text_removed)."""
    _text, live_starts = _text_offsets(live_rows)
    new_starts = _text_offsets(new_rows)[1]
    if not (0 <= start[0] < len(live_starts) and 0 <= end[0] < len(live_starts)):
        return live_marks
    first = live_starts[start[0]] + start[1]
    last = live_starts[end[0]] + end[1]
    points = []
    for point in live_marks:
        if not 0 <= point[0] < len(live_starts):
            points.append(point)
            continue
        off = live_starts[point[0]] + point[1]
        if off >= last:
            off -= last - first
        elif off > first:
            off = first
        points.append(_offset_point(new_rows, new_starts, off))
    return tuple(points)


def _inserted_runs(from_rows, to_rows):
    """The runs of text @to_rows holds that @from_rows lacks, as (start, end)
    offsets in the text of @to_rows, in order: what a replay brought back.  A
    block move gives one (where the block stands now); text taken out
    somewhere else is no run."""
    a, _ = _text_offsets(from_rows)
    b, _ = _text_offsets(to_rows)
    runs = []
    for tag, _i1, _i2, j1, j2 in difflib.SequenceMatcher(None, a, b, autojunk=False).get_opcodes():
        if tag in ("insert", "replace") and j2 > j1:
            runs.append((j1, j2))
    return runs


# The line commands put the cursor back with the lines as they were (the
# step's own snapshot, lines.py), so the text a replay brings back is not
# where the cursor goes.
LINE_COMMAND_STEPS = ("comment_toggle", "comment_add", "comment_remove", "move_line_up",
                      "move_line_down", "duplicate_line", "duplicate_line_up", "unindent",
                      # Return and Tab put text in: their Redo stands behind it
                      # where the step's own state says, and the diff of the
                      # text cannot tell where among equal blanks the break went
                      "enter", "tab")


# The help-file marks put the mark that ends the run in first, so the start
# mark in text order is the action's last piece.
HELP_MARK_STEPS = ("help_button", "help_highlight", "help_header")


def _is_overwrite_step(step):
    """Is the step a character typed over another (the editor's 'p' record)?
    A key typed in overwrite mode at the end of a row inserts (an 'a'
    record), so the text decides, not the mode."""
    return (step.action.name in ("type", "tab") and step.undo_marks is None
            and _typed_bytes_taken_back(step) <= 0)


def _tab_replaces_a_selection(st):
    """Does Tab take the place of the selection: one inside a line?  Over several lines it indents them."""
    sel = _selection_for(st, "tab")
    return sel is not None and _in_one_line(st, sel)


def _in_one_line(st, sel):
    """Does the selection begin and end in one line, on however many rows the window wraps it?"""
    return all(r.end != HARD for r in st.rows[sel[0][0]:sel[1][0]])


def _tab_shifts_lines(st):
    """Does Tab indent the lines of the selection, as Ctrl-K I does: one over several lines?"""
    sel = _selection_for(st, "tab")
    return sel is not None and not _in_one_line(st, sel)


def _put_text_in_at_the_cursor(step):
    """Did the action only put text in, from the cursor before it to the cursor after it?"""
    before, before_starts = _text_offsets(step.before.rows)
    after, after_starts = _text_offsets(step.after.rows)
    (y0, x0), (y1, x1) = step.before.cursor, step.after.cursor
    if not (y0 < len(before_starts) and y0 < len(after_starts) and y1 < len(after_starts)):
        return False
    first, last = after_starts[y0] + x0, after_starts[y1] + x1
    return last > first and after[:first] + after[last:] == before


def _brings_its_block(step):
    """Is the text the Undo of @step brings back the block that was marked, a
    block deleted, cut or moved?  The end of that text is then the block's end;
    a diff of the texts can name another place when the bytes beside the block
    are the same as its own."""
    return (step.action.name in ("block_delete", "edit_cut", "block_move")
            and step.before.mb != step.before.me)


def _cursor_follows_returned_text(step):
    """Does the Undo or Redo of @step leave the cursor behind the text it
    brings back?  Not for a deleted line (the manual: cursor and block as
    they were), not for a character written over another (its record puts
    the byte back where the cursor was) and not for the line commands."""
    if step.line_record or step.action.name in LINE_COMMAND_STEPS:
        return False
    return not _is_overwrite_step(step)


def _put_cursor_behind_returned_text(st, from_rows, to_rows, at=None, last_piece=False,
                                     pieces_reversed=False):
    """The cursor after a replay that changed @from_rows into @to_rows (now
    the rows of @st).  The editor's replay goes piece by piece and the cursor
    is where the last piece it replayed leaves it: behind the text that piece
    brought back, or where the text it took out began.  An Undo replays the
    pieces last to first, so its last piece is the action's first one; a Redo
    ends on the action's last piece (@last_piece).  @pieces_reversed: the
    action put its pieces in last to first (the help marks).  A single run
    taken out keeps the cursor where the restored step left it, as @at, the
    offset where the key acted, decides among equal bytes."""
    b, starts = _text_offsets(to_rows)
    sp = _span(from_rows, to_rows, at)
    returned = True
    if sp is not None:
        end = sp[1]
    else:
        ops = [o for o in difflib.SequenceMatcher(
            None, _text_offsets(from_rows)[0], b, autojunk=False).get_opcodes()
            if o[0] != "equal"]
        if not ops or (len(ops) == 1 and ops[0][0] == "delete"):
            return
        use_last = last_piece != pieces_reversed
        tag, _i1, _i2, j1, j2 = ops[-1 if use_last else 0]
        returned = tag in ("insert", "replace")
        end = j2 if returned else j1
    y, x = (_offset_point_behind(to_rows, starts, end) if returned
            else _offset_point(to_rows, starts, end))
    st.y, st.x = y, utf8_glyph_floor(to_rows[y].data, x)
    st.fired.append("undo_cursor_behind_text")


def _text_offsets(rows):
    """The logical text of rows and where each row starts in it."""
    out = bytearray()
    starts = []
    for r in rows:
        starts.append(len(out))
        out += r.data
        if r.end == HARD:
            out += b"\n"
    return bytes(out), starts


def _offset_point(rows, starts, off):
    """(row, col) of a text offset.  A mark is never past its row's end:
    just past a line break is the start of the next row, and past the last
    row's break is that row's end."""
    for i in range(len(rows) - 1, -1, -1):
        if starts[i] <= off:
            return (i, min(off - starts[i], len(rows[i].data)))
    return (0, 0)


def _offset_point_behind(rows, starts, off):
    """(row, col) just behind the byte before text offset @off: the end of
    the row that byte stands in, even where a soft row ends and the next one
    starts at the same offset; after a line break, the start of the next
    row.  Where the cursor and the end of a block stand after a replay that
    brought text back."""
    if off <= 0:
        return (0, 0)
    for i in range(len(rows) - 1, -1, -1):
        if starts[i] < off:
            col = off - starts[i]
            if col <= len(rows[i].data):
                return (i, col)
            return (i + 1, 0) if i + 1 < len(rows) else (i, len(rows[i].data))
    return (0, 0)


def _span(short_rows, long_rows, at=None):
    """Where the longer text holds bytes the shorter one lacks, if it is one
    contiguous insertion: (start, end) offsets in the longer text.

    When the run sits among equal bytes (a second line break after one, a
    space in a run of spaces) it can start anywhere in that run; @at, the
    offset where the key acted, picks the start the editor's record names:
    @at itself (Delete, typing) or the run's length before it (Backspace).
    Without @at, or when neither fits, the latest start."""
    a, _ = _text_offsets(short_rows)
    b, _ = _text_offsets(long_rows)
    if len(b) <= len(a):
        return None
    p = 0
    while p < len(a) and a[p] == b[p]:
        p += 1
    q = 0
    while q < len(a) and a[len(a) - 1 - q] == b[len(b) - 1 - q]:
        q += 1
    first = len(a) - q
    if first > p:
        return None
    run = len(b) - len(a)
    start = p
    if at is not None:
        for cand in (at, at - run):
            if first <= cand <= p:
                start = cand
                break
    return (start, start + run)


# The keys whose change is one character record, which a replay puts back
# or takes out at the place the record names (the cursor the key acted at).
SINGLE_RECORD_KEYS = ("type", "backspace", "delete", "delete_word", "delete_word_left", "kill_to_eol")


def _acted_at(step):
    """The offset in the text before @step where its key acted: the cursor
    it started from, and for Backspace the start of the bytes it took out
    (they stand before the cursor).  None for an action of several pieces
    (Enter or Tab with auto-indent, a block operation): its Undo and Redo
    mark the run from the first byte that differs
    (buffer_step_inserted_span), whatever the cursor was."""
    if step.action.name not in SINGLE_RECORD_KEYS:
        return None
    y, x = step.before.cursor
    before, starts = _text_offsets(step.before.rows)
    if not 0 <= y < len(starts):
        return None
    at = starts[y] + x
    if step.action.name in ("backspace", "delete_word_left"):       # they take what stands before the cursor
        at -= max(0, len(before) - len(_text_offsets(step.after.rows)[0]))
    return at


def _marks_on_inserted(st, short_rows, long_rows, fallback, at=None):
    """The marks after a replay that inserted text: that text; else @fallback."""
    sp = _span(short_rows, long_rows, at)
    if sp is None:
        st.mb, st.me = fallback
        return
    _text, starts = _text_offsets(long_rows)
    st.mb = _offset_point(long_rows, starts, sp[0])
    st.me = _offset_point_behind(long_rows, starts, sp[1])
    st.replay_run = (st.mb, st.me)


def _replay_sign(st, step, his):
    """The block after a replay is only a mark when it is the text the replay brought back and not a block the user had
    there (@his: before the action for an Undo, as it left it for a Redo); a step that says its own places gives the
    user's.  Such a mark ends when the cursor leaves it (_block_sign_ends).  A step that began with only such a mark
    gives one back."""
    marked = (st.replay_run is not None and st.replay_run == (st.mb, st.me)
              and (step.marks_what_went or not step.keeps_block)
              and (st.mb, st.me) != his)
    st.block_sign = (marked or step.sign) and st.mb < st.me


def _earlier_sign_ends(st, step):
    """The mark an earlier Undo or Redo left on its text ends when the next one begins, unless the step began with it."""
    if st.sign_was and not step.sign:
        st.mb = st.me = (st.y, st.x)


def _block_sign_ends(st):
    last = len(st.rows) - 1
    if st.me[0] > last >= 0:
        st.me = (last, len(st.rows[last].data))
    if st.mb == st.me:
        st.block_sign = False       # its text is gone: nothing is marked
    begin, end = st.mb, st.me
    if begin[1] == 0 and begin[0] > 0 and st.rows[begin[0] - 1].end == SOFT:
        begin = (begin[0] - 1, len(st.rows[begin[0] - 1].data))     # the end of a wrapped row and the start of the next
    if 0 <= end[0] < last and st.rows[end[0]].end == SOFT and end[1] >= len(st.rows[end[0]].data):
        end = (end[0] + 1, 0)                                       # are one place
    if st.block_sign and not begin <= (st.y, st.x) <= end:
        st.mb = st.me = (st.y, st.x)
        st.block_sign = False


def _typed_bytes_taken_back(step):
    """How many bytes the Undo of a typed key takes out: the length the key
    added to the text.  Positive for an insert (the editor's 'a' record),
    zero for one byte written over another ('p'), negative when the key
    wrote over a character of several bytes, which the editor records as a
    replacement ('s', e_put_char_over_wide)."""
    before, _ = _text_offsets(step.before.rows)
    after, _ = _text_offsets(step.after.rows)
    return len(after) - len(before)


def _is_char_record(step):
    """Is the step a typed key whose Undo keeps the live block: an insert
    ('a', taken back by e_del_nchar) or a key written over a character
    ('p', the character put back, one byte or several)?  1.5.30a
    e_make_rudo, we_edit.c:2260-2263, touches no mark for either.  A key
    written over a character of several bytes is recorded as one overwrite
    ('p', e_put_char_over_wide opens its own bracket), so its Undo leaves
    the cursor and the block as an overwrite over one byte does."""
    if step.action.name == "tab" and step.undo_cursor is None and not step.line_record:
        # a Tab that took no blanks out is one insertion, one record
        return len(step.before.rows) == len(step.after.rows) and _span(
            step.before.rows, step.after.rows) is not None
    return step.action.name == "type" and not step.line_record


CHAR_RECORD_KINDS = "arsp"
CHANGE_CODES = tuple(ord(c) for c in CHAR_RECORD_KINDS)


INVERSE_CHANGE = {"a": "r", "r": "a", "s": "s", "p": "p"}
# E_UNDO_REDO_VIEW | E_UNDO_CURSOR_VIEW (we_buffer.h): the record's flags
RECORD_OWN_VIEW = 8 | 16
# The line commands and Delete help marks keep a cursor of their own for each side of the step
# (the record is flagged E_UNDO_CURSOR_VIEW): the replay's place does not stand.
CURSOR_VIEW_STEPS = ("comment_toggle", "comment_add", "comment_remove", "move_line_up",
                     "move_line_down", "duplicate_line", "duplicate_line_up", "unindent", "help_strip")


def _replay_cursor(step, redo=False):
    """Where the cursor stands after the Ctrl-U or Ctrl-R of a step of several
    change records, from the pieces the editor says it made: each record, as it
    replays, puts the cursor at the start of its change (typed or written
    over) or behind the text it brought back (deleted or replaced), and the
    last record replayed has the last word.  An Undo replays the newest record
    first, so the oldest ends it; a Redo the other way round, with each record
    the inverse of the one before (the places the change left).  None when the
    editor was not asked, or a record is no change record (a line record of
    its own has the cursor of the moment it was made)."""
    pieces = step.pieces
    if not pieces or step.action.name in CURSOR_VIEW_STEPS:
        return None
    for kind, nums in pieces:
        if kind != "R" or len(nums) < 12 or nums[3] not in CHANGE_CODES:
            return None
    nums = pieces[0][1] if redo else pieces[-1][1]
    change = chr(nums[3])
    if redo:
        change = INVERSE_CHANGE[change]
        start, end = nums[8:10], nums[10:12]
    else:
        start, end = nums[4:6], nums[6:8]
    return start if change == "a" or (change == "p" and not redo) else end


def _block_delete_run(step):
    """The text a block delete's Undo brings back, as (begin, end) in the rows
    it gives back, from the record of the delete ('d': row and column where the
    block began), or None when the step is no one block delete record."""
    if step.pieces is None or len(step.pieces) != 1 or step.pieces[0][0] != "d":
        return None
    row, col = step.pieces[0][1][0], step.pieces[0][1][1]
    before, starts = _text_offsets(step.before.rows)
    after = _text_offsets(step.after.rows)[0]
    if not 0 <= row < len(starts) or len(before) <= len(after):
        return None
    first = starts[row] + col
    return (_offset_point(step.before.rows, starts, first),
            _offset_point(step.before.rows, starts, first + len(before) - len(after)))


def _record_put_in(step):
    """The bytes one typed change record put in, as (start, end) in the rows
    it left, where its Undo takes them out; None when the step is not one such
    record (or put nothing in)."""
    if step.pieces is None or len(step.pieces) != 1:
        return None
    kind, nums = step.pieces[0]
    if kind != "R" or len(nums) < 12 or nums[3] != ord("a"):
        return None          # an overwrite ('p') puts bytes back over bytes: nothing is taken out
    start, end = tuple(nums[8:10]), tuple(nums[10:12])
    return (start, end) if end > start else None


def _record_removed(step):
    """The text one deletion record takes out when its Redo replays it, as
    (start, end) in the text before it: the places the record kept behind the
    change (where the text it deleted stood).  None when the step is not one
    deletion record."""
    if step.pieces is None or len(step.pieces) != 1:
        return None
    kind, nums = step.pieces[0]
    if kind != "R" or len(nums) < 12 or nums[3] != ord("r"):
        return None
    start, end = tuple(nums[4:6]), tuple(nums[6:8])
    return (start, end) if end > start else None


def _record_run(step, redo=False):
    """The run of text one change record marks when its replay brings text
    back (buffer_change_view_back: its start and end behind the replay), or
    None when the step is not one such record or the replay brings none."""
    if step.pieces is None or len(step.pieces) != 1:
        return None
    kind, nums = step.pieces[0]
    if kind != "R" or len(nums) < 12 or nums[3] not in CHANGE_CODES:
        return None
    change = chr(nums[3])
    if redo:
        change = INVERSE_CHANGE[change]
        start, end = tuple(nums[8:10]), tuple(nums[10:12])
    else:
        start, end = tuple(nums[4:6]), tuple(nums[6:8])
    if change not in "rs" or end <= start:
        return None
    return start, end


def _record_view(pieces):
    """What the replay of a plain line record restores (buffer_replay_view_back):
    the block it found and the cursor of the moment it was made, as the
    editor says it keeps them: ((begin, end), cursor), or None when the
    pieces are not one plain line record."""
    if not pieces or len(pieces) != 1:
        return None
    kind, nums = pieces[0]
    if kind != "R" or len(nums) < 23 or nums[3] != 0:
        return None
    if nums[18] & RECORD_OWN_VIEW:
        return None     # the step keeps a cursor and a block of its own for each side
    return ((tuple(nums[12:14]), tuple(nums[14:16])), tuple(nums[16:18]))


def _markers_of_replaced_text_to_its_start(st, step, live_rows, live_pt):
    """Ctrl-U of text typed or pasted over a selection: a marker that stood inside the new text, or at its end, goes to
    the start of the text that comes back (the editor's rule), whatever a diff of the two texts would make of it."""
    if step.undo_marks is None or step.action.name not in ("type", "enter", "tab", "edit_paste"):
        return
    if step.action.name == "edit_paste" and not st.options.selection:
        return          # the block that was marked stays: the paste replaced nothing
    (y0, x0), (y1, x1) = step.undo_marks
    before_text, before_starts = _text_offsets(step.before.rows)
    live_text, live_starts = _text_offsets(live_rows)
    if not (0 <= y0 < len(before_starts) and 0 <= y1 < len(before_starts)):
        return
    a = before_starts[y0] + x0
    b = before_starts[y1] + x1
    new_len = len(live_text) - len(before_text) + (b - a)
    _text, starts = _text_offsets(st.rows)
    for n, (py, px) in enumerate(live_pt):
        if py < 0 or py >= len(live_starts):
            continue
        if a < live_starts[py] + px <= a + new_len:
            st.pt[n] = _offset_point(st.rows, starts, a)


def _markers_behind_text_put_in_go_back(st, step, live_rows, live_pt):
    """Ctrl-U of an Enter takes out the line break it put in, and its indent, and that of a Copy or a Paste its text: a
    marker behind them stays with its character and goes back by those bytes, one inside them goes to where they
    began.  One at the start of the new row of an Enter lands on the end of the row above, not on the start of the row
    behind."""
    if (step.action.name not in ("enter", "block_copy", "edit_paste") or step.after.cursor <= step.before.cursor
            or (step.action.name == "enter" and step.undo_marks is not None and not step.keeps_block)):
        return
    live, live_starts = _text_offsets(live_rows)
    now, _starts = _text_offsets(st.rows)
    (y0, x0), (y1, x1) = step.before.cursor, step.after.cursor
    if not (y0 < len(live_starts) and y1 < len(live_starts)):
        return
    first, last = live_starts[y0] + x0, live_starts[y1] + x1
    if live[:first] + live[last:] != now:
        return          # the Enter took something away too (an unused indent)
    there = _marks_after_taking_out(live_rows, live_pt, st.rows, step.before.cursor, step.after.cursor)
    st.pt = [there[n] if live_pt[n][0] >= 0 else st.pt[n] for n in range(len(st.pt))]


def _replay_leaves_markers(step):
    """Does the Undo or Redo of @step leave a marker standing where text comes back?  It does for a character
    record and for Delete Line: a marker set at the start of the deleted line is still at the start of that line
    when Ctrl-U gives it back, and does not move down behind it.  Other line records move it behind the rows, and so
    does Duplicate Line, whose copy pushes the line below it down."""
    if step.action.name in ("duplicate_line", "duplicate_line_up"):
        return False
    return not step.line_record or step.action.name == "delete_line"


def _is_plain_line_record(step):
    """Did the action make one line record that is no character change (the
    editor says so with change 0), whose replay gives back the block and the
    cursor the window had when the record was made?"""
    if step.pieces is None:
        return step.line_record
    return (len(step.pieces) == 1 and step.pieces[0][0] == "R"
            and step.pieces[0][1][3] == 0)


def _replay_rule(step, redo=False):
    """How the editor's replay sets the block after Ctrl-U or Ctrl-R of
    @step, from the records the editor says the action made (we_buffer.c
    buffer_replay_step): "live" for one character record (the block stays and
    moves as the text it took out or put in moves it), "span" for several
    (the run of text that came back, else the block before the action on an
    Undo and the one it left on a Redo), None when the editor was not asked
    (a model on its own) or the one record is a line record, whose rule is
    the action's own."""
    if step.pieces is None:
        return None
    if len(step.pieces) > 1:
        if step.undo_marks is not None and step.action.name.startswith("comment"):
            return None    # the comment commands keep the block as they found it
        if step.undo_marks is not None and not redo and step.action.name in SELECTION_REPLACERS:
            return None    # a selection deleted or typed over is marked again whole, from its first byte
        return "span"      # the action's own block (undo_marks) is what the run falls back to
    if step.undo_marks is not None or step.line_record:
        return None
    kind, numbers = step.pieces[0]
    change = kind if kind in CHAR_RECORD_KINDS else (
        chr(numbers[3]) if kind == "R" and numbers[3] in CHANGE_CODES else None)
    if len(step.pieces) != 1 or change is None:
        return None
    # A character change is a record of kind a/r/s/p, or the line record a
    # change bracket keeps, tagged with its kind.  The Undo of what was typed
    # (a) or written over (p) takes text out and leaves the block alone; the
    # Undo of what was deleted (r) or replaced (s) puts text back and marks it.
    # A Redo does the change again, so it is the other way round.
    return "live" if change in ("rp" if redo else "ap") else "span"


def _marks_moved_by_replay(st, step, cur_rows, new_rows, to_rows=None):
    """The live marks after the Undo of a typed key: they stay where they
    are on @cur_rows, moved only as e_del_nchar moves them when it takes out
    the bytes the key put in at the cursor of @step (a mark inside them goes
    to their start, one after them moves back by their length).  The marks
    are read from the state before its rows are restored."""
    cur, cur_starts = _text_offsets(cur_rows)
    before, before_starts = _text_offsets(to_rows or step.before.rows)      # @to_rows: a Redo goes the other way
    new_starts = _text_offsets(new_rows)[1]
    y, x = step.before.cursor
    at = before_starts[y] + x if 0 <= y < len(before_starts) else 0
    n = len(cur) - len(before)
    points = []
    for point in (st.mb, st.me):
        if not 0 <= point[0] < len(cur_starts):
            points.append(point)
            continue
        off = cur_starts[point[0]] + point[1]
        if off > at:
            off = off - n if off - n > at else at
        points.append(_offset_point(new_rows, new_starts, off))
    st.mb, st.me = points


def _is_deletion(step):
    """Did the step take one run of bytes out of the text: the replay a Redo
    makes is then the deletion again (e_del_nchar), which moves the live
    block instead of marking anything."""
    return _span(step.after.rows, step.before.rows) is not None


def _marks_moved_by_removal(st, step, live_rows, live_marks):
    """The live block after the Redo of a deletion: moved only by the bytes
    the replay takes out, as e_buffer_text_removed moves it (a mark inside
    them goes to their start, one after them moves back by their length)."""
    start, end = _span(step.after.rows, step.before.rows, _acted_at(step))
    cur, cur_starts = _text_offsets(live_rows)
    new_starts = _text_offsets(step.after.rows)[1]
    points = []
    for point in live_marks:
        if not 0 <= point[0] < len(cur_starts):
            points.append(point)
            continue
        off = cur_starts[point[0]] + point[1]
        if off >= end:
            off -= end - start
        elif off > start:
            off = start
        points.append(_offset_point(step.after.rows, new_starts, off))
    st.mb, st.me = points


def _unmodelled_step(st):
    """Ctrl-U or Ctrl-R on a step the model holds no snapshot of (the editor
    pushed more steps for an action than the user's decision allows, or the
    model's own record was taken from a wrong prediction): what it did is the
    editor's to say."""
    st.fired.append("undo_unmodelled_step")
    st.resync_fields.update((F_TEXT, F_CURSOR, F_MARKS, F_MARKERS, F_BREAKPOINTS, F_SAVE))
    st.save_known = False


def _undo(st):
    if _locked(st):
        st.fired.append("locked_keeps_text")
        st.status = STATUS_READ_ONLY
        return
    st.fired.extend(["undo_text", "undo_count_unpredicted"])
    if st.undo or st.opaque_undo:
        st.ai = None            # a replay is not typing: no claim survives it
    if not st.undo:
        if st.opaque_undo:
            st.opaque_undo -= 1
            st.opaque_redo += 1
            _unmodelled_step(st)
        else:
            st.fired.append("undo_empty_says_so")
            st.status = STATUS_NO_UNDO
        return
    step = st.undo.pop()
    st.redo.append(step)
    _earlier_sign_ends(st, step)
    live_rows = st.rows
    live_marks = (st.mb, st.me)
    step.marks_at_undo = live_marks
    standing = _markers_left_standing(st, step.mk_undo)
    as_left = _markers_as_the_step_left_them(st, step.pt_after)
    live_pt = list(st.pt)
    _restore(st, step.before)
    if step.eol is not None:
        st.eol = step.eol[0]
    removed = _follow_markers_of_a_replay(st, step, live_rows)
    _markers_of_replaced_text_to_its_start(st, step, live_rows, live_pt)
    _markers_behind_text_put_in_go_back(st, step, live_rows, live_pt)
    _bring_markers_back(st, standing)
    _markers_replayed(st, step, as_left, live_pt, live_rows, undo=True)
    step.mk_redo = _marker_notes(st, removed)
    st.save_known = False
    rule = _replay_rule(step)
    deleted = _block_delete_run(step)
    if step.keeps_block and step.undo_marks is not None:
        st.fired.append("block_undo_marks")
        st.mb, st.me = step.undo_marks
        if step.marks_what_went:
            st.replay_run = step.undo_marks
    elif deleted is not None:
        # the Undo of a block delete moves the lines back from the shell: the
        # block marks what came back, from where the record says it was cut
        st.fired.extend(["block_undo_marks"])
        st.mb, st.me = deleted
    elif step.action.name in ("block_delete", "edit_cut") and step.before.mb != step.before.me:
        # a delete or a cut made as rows records: Ctrl-U marks the block again, as it was marked (the text that
        # comes back is the block's own, whichever of two equal bytes a diff of the texts would name)
        st.fired.append("block_undo_marks")
        st.mb, st.me = step.before.mb, step.before.me
    elif rule == "span":
        st.fired.extend(["undo_marks_span"])
        run = _record_run(step)
        if run is not None:
            st.mb, st.me = st.replay_run = tuple(run)
        else:
            _marks_on_inserted(st, step.after.rows, step.before.rows,
                               (step.before.mb, step.before.me), _acted_at(step))
    elif rule == "live" or (rule is None and _is_char_record(step) and step.undo_marks is None):
        st.fired.extend(["undo_marks_live"])
        st.mb, st.me = live_marks
        put_in = _record_put_in(step)
        if _is_overwrite_step(step) and live_marks == (step.after.mb, step.after.me):
            # a character typed over another: the block still stands as the key left it, so the one it found comes
            # back (E_UNDO_BLOCK_KEPT)
            st.mb, st.me = step.before.mb, step.before.me
        elif put_in is not None:
            # the bytes the change put in, where the record says: they are taken out
            st.mb, st.me = _marks_after_taking_out(live_rows, live_marks, step.before.rows,
                                                   *put_in)
        else:
            _marks_moved_by_replay(st, step, live_rows, step.before.rows)
    elif step.undo_marks is not None:
        st.fired.extend(["block_undo_marks"])
        st.mb, st.me = step.undo_marks
    elif step.line_record:
        st.fired.append("undo_line_cursor")
        st.mb, st.me = step.before.mb, step.before.me
    elif step.action.name == "enter" and step.after.cursor[1] > 0:
        # a Return that put an indent in is an action of several pieces: the
        # text it took back brings no run of text, so the block is the one
        # before the action (editor chapter)
        st.fired.extend(["undo_marks_span"])
        st.mb, st.me = step.before.mb, step.before.me
    elif step.action.name == "enter":
        # the break and its indent go: the live block moves as the text taken
        # out moves it, which stands between the cursor before and after
        st.fired.extend(["undo_marks_live"])
        st.mb, st.me = _marks_after_taking_out(live_rows, live_marks, step.before.rows,
                                               step.before.cursor, step.after.cursor)
    else:
        st.fired.extend(["undo_marks_span"])
        _marks_on_inserted(st, step.after.rows, step.before.rows,
                           (step.before.mb, step.before.me), _acted_at(step))
    _view_from_line_record(st, step.pieces, step)
    if (step.marks_at_redo is not None and _is_plain_line_record(step) and not step.keeps_block
            and step.action.name not in ROWS_RECORD_STEPS):
        # the record a Redo pushed keeps the block the window had when Ctrl-R
        # was pressed (buffer_splice_commit), and this Undo gives it back; a
        # command made as rows records keeps the block that stood before the
        # command itself, through any number of Undos and Redos
        st.fired.append("redo_line_record_block")
        st.mb, st.me = step.marks_at_redo
    if step.action.name == "block_move":
        st.resync_fields.add(F_BREAKPOINTS)      # the move did not say where they went
    st.fired.append("undo_cursor_where_it_was")
    st.y, st.x = step.before.cursor
    _replay_sign(st, step, (step.before.mb, step.before.me))
    st.block_last_line = step.last_line


def _view_from_line_record(st, pieces, step):
    """A plain line record's replay sets the block and the cursor the record
    kept (buffer_replay_view_back), whatever the action was; the editor says
    them in its records."""
    view = _record_view(pieces)
    if view is None or step.action.name == "block_move" or step.action.name in CURSOR_VIEW_STEPS:
        return
    st.fired.append("replay_view_from_record")
    (st.mb, st.me), (y, x) = view
    if y >= len(st.rows):       # the row the record names is gone: e_buffer_cursor_set clamps
        y = max(len(st.rows) - 1, 0)
        x = utf8_glyph_floor(st.rows[y].data, x) if st.rows else 0
    st.y, st.x = y, x


# Copy, paste, delete, cut and move put their changes in the Undo list as rows records.
ROWS_RECORD_STEPS = ("edit_paste", "block_copy", "block_delete", "edit_cut", "block_move",
                     "move_line_up", "move_line_down", "duplicate_line", "duplicate_line_up")


def _redo(st):
    if _locked(st):
        st.fired.append("locked_keeps_text")
        st.status = STATUS_READ_ONLY
        return
    st.fired.extend(["redo_text", "undo_count_unpredicted"])
    if st.redo or st.opaque_redo:
        st.ai = None
    if not st.redo:
        if st.opaque_redo:
            st.opaque_redo -= 1
            st.opaque_undo += 1
            _undo_list_bound(st)
            _unmodelled_step(st)
        else:
            st.fired.append("undo_empty_says_so")
            st.status = STATUS_NO_REDO
        return
    step = st.redo.pop()
    st.undo.append(step)
    _earlier_sign_ends(st, step)
    live_rows = st.rows
    live_marks = (st.mb, st.me)
    step.marks_at_redo = live_marks
    standing = _markers_left_standing(st, step.mk_redo)
    as_left = _markers_as_the_step_left_them(st, step.pt_before)
    live_pt = list(st.pt)
    _restore(st, step.after)
    if step.eol is not None:
        st.eol = step.eol[1]
    removed = _follow_markers_of_a_replay(st, step, live_rows)
    _bring_markers_back(st, standing)
    _markers_replayed(st, step, as_left, live_pt, live_rows, undo=False)
    step.mk_undo = _marker_notes(st, removed)
    if step.redo_cursor is not None:
        st.y, st.x = step.redo_cursor
    elif _is_overwrite_step(step):
        st.y, st.x = step.after.cursor       # behind the letter, where the key left it; not read from the record
    elif _replay_cursor(step, redo=True) is not None:
        st.fired.append("replay_cursor_from_records")
        st.y, st.x = _replay_cursor(step, redo=True)
    elif step.action.name == "block_move" and _brings_its_block(step):
        st.fired.append("undo_cursor_behind_text")
        st.y, st.x = step.after.me
    elif step.action.name in ("block_copy", "edit_paste", "block_delete", "edit_cut"):
        st.fired.append("undo_cursor_behind_text")
        st.y, st.x = step.after.cursor      # behind the copy or where the cut was, wherever a diff would name it
    elif _cursor_follows_returned_text(step):
        _put_cursor_behind_returned_text(st, step.before.rows, step.after.rows,
                                         _acted_at(step), last_piece=True,
                                         pieces_reversed=step.action.name in HELP_MARK_STEPS)
    st.save_known = False
    st.fired.extend(["undo_marks_span"])
    if step.marks_what_went:
        st.mb = st.me = (st.y, st.x)
    elif step.keeps_block:
        st.mb, st.me = step.after.mb, step.after.me
    elif _is_overwrite_step(step):
        st.mb, st.me = live_marks             # a byte written over another marks nothing
        if live_marks == (step.before.mb, step.before.me) or len(step.pieces or ()) > 1:
            # the block as the key found it: as the key left it, again; so is that of a Tab made of two pieces
            st.mb, st.me = step.after.mb, step.after.me
        else:
            _marks_moved_by_replay(st, step, live_rows, step.after.rows, step.after.rows)
    elif step.undo_marks is not None and step.action.name in SELECTION_REPLACERS:
        st.mb, st.me = step.after.mb, step.after.me      # a selection goes again as it went: nothing stays marked
    elif step.action.name in ROWS_RECORD_STEPS and _record_removed(step) is None:
        # these commands make rows records, which keep the block the step left: Redo gives that block back, so a
        # paste in the Selection mode marks nothing and a delete or a cut leaves nothing marked (one inside a row is
        # a character change, below)
        st.fired.append("redo_rows_record_block")
        st.mb, st.me = step.after.mb, step.after.me
    elif _replay_rule(step, redo=True) == "span" and step.action.name != "enter":
        run = _record_run(step, redo=True)
        if run is not None:
            st.mb, st.me = st.replay_run = tuple(run)
        else:
            _marks_on_inserted(st, step.before.rows, step.after.rows,
                               (step.after.mb, step.after.me), _acted_at(step))
            if st.mb == st.me:      # no text came back: the block the action left
                st.mb, st.me = step.after.mb, step.after.me
    elif (step.action.name == "enter" and step.undo_marks is None
          and (_put_text_in_at_the_cursor(step) or (len(step.pieces or ()) < 2 and (
              step.after.cursor[1] == 0 or _span(step.before.rows, step.after.rows) is None)))):
        # a break, and its indent, is the text it put in, from the cursor
        # before to the cursor after, wherever among equal breaks or blanks
        # the diff of the text would put it; so is a break the diff cannot
        # name as one run (blanks of a row that went with it)
        begin = step.before.cursor
        if not step.trims:          # the line may be on other rows now
            begin = _offset_point(step.after.rows, _text_offsets(step.after.rows)[1],
                                  _text_offsets(step.before.rows)[1][begin[0]] + begin[1])
        st.mb, st.me = st.replay_run = (begin, step.after.cursor)
    elif step.action.name == "enter" and step.undo_marks is None and len(step.pieces or ()) > 1:
        # it took an unused indent away too: the one run of text that is new, or the block the action left
        _marks_on_inserted(st, step.before.rows, step.after.rows, (step.after.mb, step.after.me))
    elif (_is_plain_line_record(step) and step.action.name != "block_move"
          and step.marks_at_undo is not None):
        # a line record made by a replay keeps the block the window had when
        # Ctrl-U was pressed (buffer_splice_commit reads it before the replay
        # sets its own), and Ctrl-R gives that block back
        st.fired.append("redo_line_record_block")
        st.mb, st.me = step.marks_at_undo
    elif _record_removed(step) is not None and not step.line_record:
        # one deletion record: the replay takes its bytes out and moves the
        # block as e_buffer_text_removed does, whatever block the key had
        st.mb, st.me = _marks_after_taking_out(live_rows, live_marks, step.after.rows,
                                               *_record_removed(step))
    elif step.undo_marks is not None or step.line_record or step.action.name == "block_move":
        # a moved block stands, marked, where it landed: the step's own state
        st.mb, st.me = step.after.mb, step.after.me
        if step.action.name == "block_move":
            st.y, st.x = step.after.cursor
    elif _is_deletion(step):
        _marks_moved_by_removal(st, step, live_rows, live_marks)
    else:
        _marks_on_inserted(st, step.before.rows, step.after.rows,
                           (step.after.mb, step.after.me), _acted_at(step))
    said = (st.y, st.x)
    _view_from_line_record(st, step.redo_pieces, step)
    if step.action.name == "help_end":
        st.y, st.x = said       # its record names where Ctrl-R puts the cursor, over the view it kept
    if step.trims and st.mb == st.me:
        if step.action.name in ROWS_RECORD_STEPS or step.keeps_block:
            st.mb, st.me = step.after.mb, step.after.me     # its records hold the block it left
        else:
            st.mb = st.me = step.redo_cursor
    if step.action.name == "block_move":
        st.resync_fields.add(F_BREAKPOINTS)
    step.redo_marks = (st.mb, st.me)     # the block this Redo left, for the Undo after it
    _replay_sign(st, step, (step.after.mb, step.after.me))
    _undo_list_bound(st)


# -- save and breakpoints

def _save(st):
    if _locked(st):
        st.fired.append("save_fails_read_only")
        st.box = BOX_SAVE_FAILED
        st.resync_fields.add(F_DISK)
        return
    st.fired.extend(["save_writes_file", "save_format", "modified_count"])
    st.disk = render_disk(st)
    if not st.options.keep_ending:
        st.final_break = True       # e_save_final_break_after: the file now ends on a break
    st.save = 0
    st.save_known = True


def _eol_toggle(st):
    """File > Line Breaks: the other style, counted as one changed line.  A
    window closed to changes keeps its style."""
    if _locked(st):
        st.fired.append("eol_toggle_refused_locked")
        st.status = STATUS_READ_ONLY
        return
    st.fired.extend(["eol_toggle_marks_modified", "modified_count"])
    before, was = Snapshot(st), st.eol
    if st.eol == EOL_CRLF:
        st.eol = EOL_LF
    else:
        st.eol = EOL_CRLF
        _fold_break_cr(st)
    st.save += SAVE_PER_LINE
    _push_step(st, before, Action("eol_toggle"), True)
    st.undo[-1].eol = (was, st.eol)


def _fold_break_cr(st):
    """Giving a file CR LF breaks: the CR a line keeps right before its break
    was half of the old CR LF break, and the new break supplies it (we_buffer.c
    e_buffer_eol_set).  A CR inside a line, or at the end of a row that wraps
    into the next, is text and stays."""
    st.fired.append("eol_fold_break_cr")
    for row in st.rows:
        if row.end == HARD and row.data.endswith(b"\r"):
            row.data = row.data[:-1]
            st.mb, st.me = [(y, min(x, len(row.data))) if 0 <= y < len(st.rows) and st.rows[y] is row else (y, x)
                            for y, x in (st.mb, st.me)]     # a mark behind the CR stays on its line
            st.save += 2 * SAVE_PER_LINE      # a replaced line counts as two changes


def _toggle_breakpoint(st):
    st.fired.append("line_identity")
    y = st.y
    while y > 0 and st.rows[y - 1].end == SOFT:      # a breakpoint is on a line, the first row of it
        y -= 1
    ident = st.rows[y].ident
    if ident in st.brp:
        st.brp.discard(ident)
    else:
        st.brp.add(ident)


def render_disk(st):
    """The file a Save writes from the state's rows."""
    from .render import render_disk as _rd
    keep = bool(st.options.keep_ending and not st.final_break and st.rows
                and st.rows[-1].end == HARD)
    if keep:
        st.fired.append("save_keeps_final_break")
    st.fired.append("eol_kept_on_save")
    return _rd(st.lines(), st.eol, keep)


def rules_for(fired, field):
    """The rules among @fired that decide @field, without repeats."""
    out = []
    for name in fired:
        r = RULES[name]
        if field in r.fields and r not in out:
            out.append(r)
    return out


def classify(fired, field):
    """``editor`` when every rule that predicted @field specifies it (a
    manual, the chapter or the user's decision), else ``unspecified``."""
    rules = rules_for(fired, field)
    if rules and all(r.source in SPECIFYING_SOURCES for r in rules):
        return "editor", rules
    return "unspecified", rules


# The blocks, the clipboard, Replace and the option dialog: their rules
# register themselves in RULES, their actions join the model's.
from . import blocks  # noqa: E402
from . import lines  # noqa: E402

ACTIONS = ACTIONS + blocks.BLOCK_ACTIONS + lines.LINE_ACTIONS
