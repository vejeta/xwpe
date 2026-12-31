"""Blocks, the clipboard, Search > Replace and the option dialog, as actions
of the editing model.

This is the second half of ``model.py``: the same ``apply(state, action)``
function, the same rule registry with a source on every rule, the same
rows as the editor keeps them.  A block is read as a span of the window's
text, with soft-wrapped rows joined and a line break after each hard row;
a copy, a move, a delete or a paste changes that text and the lines it
touches are wrapped again as the file reader wraps them (the compatibility
chapter's "Where a moved or pasted block wraps").  The character-level
actions (indent, unindent, the help-file markers, a replacement) use the
same row machine as typing, so a wrap lands where the editor's does.

What is not modelled, and is therefore resynchronised from the editor's
dump after the action: where a breakpoint goes when a block is moved
(``F_BREAKPOINTS``), the file a block is read from or written to (Ctrl-K R
and W belong to the File Manager), and a beautify.
"""
# ---- the actions (named before the model is imported: the model imports this
# module for its action list, and either may be imported first) --------------

BLOCK_MARKS = ("block_begin", "block_end", "block_hide", "block_goto_begin",
               "block_goto_end", "block_line", "block_all")
BLOCK_EDITS = ("block_copy", "block_move", "block_delete", "block_indent",
               "block_unindent", "help_button", "help_highlight", "help_header",
               "help_end", "help_strip")
CLIPBOARD =("edit_copy", "edit_cut", "edit_paste")
MARKERS = ("marker_set", "marker_goto")
DIALOGS = ("replace_all", "option_set")
COMMANDS = ("change_case", "goto_line", "matching_bracket", "select_word")
BLOCK_ACTIONS = BLOCK_MARKS + BLOCK_EDITS + CLIPBOARD + MARKERS + DIALOGS + COMMANDS

import re  # noqa: E402

from . import model  # noqa: E402
from .model import (HARD, SOFT, SPACE, TAB, DASH, SAVE_PER_CHAR, Rows, Row,  # noqa: E402
                    Snapshot)

# What Ctrl-O U, M and H put around a block inside one row (keys.h).
HELP_END = 0x05
HELP_BUTTON = 0x01
HELP_HIGHLIGHT = 0x0F
HELP_HEADER = 0x02
HELP_PAGE_END = 0x06
# every byte Ctrl-O L takes for a help mark; 0x07 starts a button of a man page
HELP_MARKS = frozenset((HELP_END, HELP_BUTTON, HELP_HIGHLIGHT, HELP_HEADER, HELP_PAGE_END, 0x07))

# Where Ctrl-K B puts the block's start when the mode keeps its end.
POINT_AT_START = 0
POINT_AT_END = 1

# The option dialog's fields, by the name an action gives them.
OPTION_FIELDS = ("maxcol", "tabn", "maxchg", "numundo", "autoindent_col")
# Enough Change All replacements to say the editor looped; the real loop
# ends when no occurrence is left.
REPLACE_LIMIT = 5000

MSG_NOT_FOUND = "String NOT found"
MSG_NO_BRACKET = "No Matching Bracket!"
SAY_NOTHING_MARKED = "Nothing is marked: the text is unchanged"

BOX_FOUND = "Found %d Replaced %d"

SPECIFIC = model.SPECIFYING_SOURCES

HELP = model.HELP
EDITOR = model.EDITOR
COMPAT = model.COMPAT
DECIDED = model.DECIDED_ONE_STEP

_r = model._rule

# -- marking
_r("block_marks_keys", model.SOURCE_MANUAL, HELP + ":626-631, 635",
   "Ctrl-K B and K set the beginning and the end mark, A and Z jump to them, "
   "L marks the line, X the whole text, H hides the marks.", (model.F_MARKS, model.F_CURSOR))
_r("block_begin_mode", model.SOURCE_CODE, "we_block.c:1812-1815",
   "Begin Mark starts an empty block at the cursor; in WordStar mode it moves "
   "only the beginning.", (model.F_MARKS,))
_r("block_line_end", model.SOURCE_CODE, "we_edit.c:1493-1505",
   "Mark Line ends at the start of the next line, or at the end of the last "
   "line.", (model.F_MARKS,))
_r("block_hide_resets", model.SOURCE_CODE, "we_block.c:1790-1791",
   "Hide sets both marks to the start of the text.", (model.F_MARKS,))
_r("block_empty", model.SOURCE_CODE, "we_block.c:85-88",
   "A block whose end is not after its beginning holds nothing, so Copy, Move, "
   "Delete and Copy to the clipboard do nothing with it.", (model.F_TEXT,))
# -- copy, move, delete
_r("block_copy_text", model.SOURCE_MANUAL, HELP + ":632,887",
   "Ctrl-K C copies the block to the cursor.", (model.F_TEXT,))
_r("block_move_text", model.SOURCE_MANUAL, HELP + ":633,887",
   "Ctrl-K V moves the block to the cursor.", (model.F_TEXT,))
_r("block_delete_text", model.SOURCE_MANUAL, HELP + ":634,887",
   "Ctrl-K Y kills the block.", (model.F_TEXT,))
_r("block_copy_lands_inside", model.SOURCE_CODE, "we_block.c:1592-1602",
   "A copy that would land inside its own block is refused.", (model.F_TEXT,))
_r("block_move_into_itself", model.SOURCE_CODE, "we_block.c:1239-1269",
   "A move with the cursor inside the block, or a block of several lines "
   "dropped on one of its own lines, is refused.", (model.F_TEXT,))
_r("block_rewrap", model.SOURCE_CHAPTER, COMPAT + ":324-328",
   "A line a block operation makes, with the rows it goes on to, is wrapped "
   "where the file reader wraps a long line.", (model.F_TEXT,))
_r("block_marks_after", model.SOURCE_CODE, "we_block.c:1355-1400",
   "After a copy, a move or a paste the block is marked where it landed and "
   "the cursor is at its end; after a delete both marks and the cursor are "
   "where the block began.", (model.F_MARKS, model.F_CURSOR))
_r("block_in_line_delete", model.SOURCE_CODE, "we_block.c:244-248",
   "A block inside one row is deleted by the character primitive: its marks "
   "close up and the cursor column goes to where the block began.",
   (model.F_TEXT, model.F_MARKS, model.F_CURSOR))
_r("block_save_count", model.SOURCE_CODE, "we_block.c:272, 583, 608, 659",
   "A copy, a move, a paste and a block over several rows set the modified "
   "count to Max. Changes + 1.", (model.F_SAVE,))
_r("block_one_step", model.SOURCE_DESIGN, model.DESIGN_ONE_STEP,
   "A block copy, move, delete or paste is one Ctrl-U.", (model.F_STEPS,))
_r("block_undo_marks", model.SOURCE_MANUAL, EDITOR + ":163-169",
   "Undo of a copy or a paste brings back no run of text, so the block is "
   "the one the user had before the action.", (model.F_MARKS,))
_r("block_move_breakpoints", model.SOURCE_CHAPTER, COMPAT + ":149-158",
   "A move carries the breakpoints of its lines; the model does not follow "
   "them and takes the editor's rows.", (model.F_BREAKPOINTS,))
_r("block_locked", model.SOURCE_CHAPTER, COMPAT + ":276-282; " + EDITOR + ":86-94",
   "In a read-only window Ctrl-K I, U, D, F, Ctrl-O B, L, U, M, H, E and "
   "Replace are refused and the status row says the text is unchanged; the "
   "block Delete, Move and Paste do nothing; Copy still works, so Cut copies "
   "and leaves the text.", (model.F_TEXT, model.F_STATUS))
# -- indent
_r("indent_keys", model.SOURCE_MANUAL, HELP + ":362,638-639",
   "Ctrl-K I shifts the block to the right, Ctrl-K U to the left.",
   (model.F_TEXT,))
_r("indent_width", model.SOURCE_CODE, "we_block.c:2058, 2106",
   "A shift is Tabstops / 2 columns, on every row that starts inside the "
   "block (the first only when the block begins at column 0).",
   (model.F_TEXT, model.F_MARKS, model.F_CURSOR))
_r("indent_one_step", model.SOURCE_DECISION, DECIDED,
   "Ctrl-K I and Ctrl-K U are one Ctrl-U for the whole block.", (model.F_STEPS,))
_r("unindent_puts_back_blanks", model.SOURCE_CODE, "we_block.c:2058-2077, 2122",
   "When the last thing a shift to the left takes is a tab worth more "
   "columns than the shift, the columns beyond it come back as blanks: "
   "the row moves exactly Tabstops / 2 to the left.", (model.F_TEXT,))
_r("indent_blank_row", model.SOURCE_CODE, "we_block.c:2127",
   "The blanks of a shift go after the row's own leading blanks and never "
   "past its end: a row of only blanks gets them after its last one.",
   (model.F_TEXT,))
# -- help-file markers
_r("help_markers", model.SOURCE_MANUAL, HELP + ":817-821",
   "Ctrl-O U, M and H insert a button, a highlight marker or a header around "
   "the text block.", (model.F_TEXT,))
_r("help_markers_detail", model.SOURCE_CODE, "we_edit.c:1717-1746",
   "Only a block inside one row gets them: the marker byte goes in front, "
   "the end byte after, and the cursor ends just past the marker byte.",
   (model.F_TEXT, model.F_CURSOR))
_r("help_end_line", model.SOURCE_CHAPTER, COMPAT + ":284-289",
   "Ctrl-O E puts the end-of-page mark on a line of its own in the file, "
   "above the cursor's line.", (model.F_TEXT, model.F_CURSOR))
_r("help_end_one_step", model.SOURCE_CHAPTER, COMPAT + ":284-289",
   "One Ctrl-U takes that line back.", (model.F_STEPS,))
_r("help_markers_one_step", model.SOURCE_DECISION, DECIDED,
   "Ctrl-O U, M and H are one Ctrl-U each.", (model.F_STEPS,))
# -- clipboard
_r("clip_copy", model.SOURCE_CODE, "we_block.c:494-544",
   "Copy puts the block in the clipboard window (nothing when the block is "
   "empty) and leaves the modified count as it was.", (model.F_CLIP, model.F_SAVE))
_r("clip_paste", model.SOURCE_CODE, "we_block.c:573-610",
   "Paste copies the whole clipboard to the cursor (nothing when it is "
   "empty).", (model.F_TEXT,))
_r("clip_cut", model.SOURCE_MANUAL, HELP + ":320",
   "Cut is Copy followed by deleting the block.", (model.F_TEXT, model.F_CLIP))
# -- markers
_r("marker_keys", model.SOURCE_MANUAL, HELP + ":645-646; " + EDITOR + ":204-211",
   "Ctrl-K n sets marker n and Ctrl-O n jumps to it, n from 0 to 9; each "
   "marker has a place of its own and follows its text.", (model.F_MARKERS,))
_r("marker_place", model.SOURCE_CODE, "we_edit.c:1578-1582, 1768-1770",
   "A marker is the cursor's place when it is set; a jump to a marker never "
   "set goes to the start of the text.", (model.F_MARKERS, model.F_CURSOR))
# -- the letter case, and the keys that go to a line, a bracket or a word
_r("change_case_letters", model.SOURCE_CODE, "we_block.c e_changecase_dialog",
   "Change Case puts the block's letters in the other case in place, as one "
   "Ctrl-U; the block and the cursor stay.",
   (model.F_TEXT, model.F_MARKS, model.F_CURSOR, model.F_STEPS, model.F_SAVE))
_r("go_to_line", model.SOURCE_CODE, "we_edit.c e_goto_line",
   "Go to line goes to a line of the file, the last one when there are fewer.", (model.F_CURSOR,))
_r("matching_bracket", model.SOURCE_CODE, "we_edit.c WPE_ACT_MATCH_BRACKET",
   "The bracket key goes to the partner of the bracket under the cursor, "
   "else to the opener around it.", (model.F_CURSOR, model.F_BOX))
_r("select_word", model.SOURCE_CODE, "we_edit.c e_select_word_at_cursor",
   "Select word makes the letters and digits around the cursor the block.", (model.F_MARKS,))
# -- replace
_r("replace_all_text", model.SOURCE_MANUAL, HELP + ":657, 1213-1219",
   "Change All replaces the string everywhere, from the start of the text.",
   (model.F_TEXT,))
_r("replace_scan", model.SOURCE_CODE, "we_block.c:2152-2241; we_hfkt.c:43-70",
   "The scan goes row by row from the cursor; a match never spans two rows; "
   "case is ignored by default; the next search starts after the replacement.",
   (model.F_TEXT, model.F_CURSOR))
_r("replace_by_primitives", model.SOURCE_CODE, "we_edit.c:2934-2945",
   "Each replacement is a delete and an insert by the character primitives, "
   "so a replacement that makes its row wrap wraps as typing does.",
   (model.F_TEXT, model.F_MARKS))
_r("replace_one_step", model.SOURCE_DECISION, DECIDED,
   "Change All is one Ctrl-U, whatever Num. Undo is.", (model.F_STEPS,))
_r("replace_message", model.SOURCE_CODE, "we_block.c:2447-2453",
   "Change All ends with a box that says how many it found and replaced, or "
   "that the string was not found.", (model.F_BOX,))
# -- options
_r("option_dialog_numbers", model.SOURCE_MANUAL, HELP + ":1570-1595",
   "Max. Columns, Tabstops, Max. Changes, Num. Undo and Auto Ind. Col. take "
   "effect when the dialog is closed with Ok.", (model.F_TEXT,))
_r("option_width_open", model.SOURCE_CODE, "we_edit.c:404; we_opt.c:3381",
   "Max. Columns changes the width of windows opened afterwards, not of the "
   "ones already open.", (model.F_TEXT,))


# ---- the text as one string ------------------------------------------------------

def _point_offset(st, y, x):
    """Where (y, x) falls in the text read as one string; a column past a
    hard row's end is the line break's place, never beyond it."""
    rows = st.rows
    y = max(0, min(y, len(rows) - 1))
    text, starts = model._text_offsets(rows)
    row = rows[y]
    limit = len(row.data) + (1 if row.end == HARD else 0)
    return starts[y] + max(0, min(x, limit))


def _offset_point(st, off, which):
    """The (row, column) of text offset @off; on the boundary between a
    soft row and the next, the block's start is on the next row and its end
    stays at the end of the first (we_block.c, e_blk_point_on_rows)."""
    rows = st.rows
    text, starts = model._text_offsets(rows)
    off = max(0, min(off, len(text)))
    for i in range(len(rows) - 1, -1, -1):
        if starts[i] <= off:
            col = off - starts[i]
            if (which == POINT_AT_END and col == 0 and i > 0
                    and rows[i - 1].end == SOFT):
                return (i - 1, len(rows[i - 1].data))
            return (i, min(col, len(rows[i].data) + (1 if rows[i].end == HARD else 0)))
    return (0, 0)


def _logical_lines(rows):
    """[(first row, last row, bytes, ends with a break)] for each line the
    user wrote: a soft row goes on in the row after it."""
    out = []
    i = 0
    while i < len(rows):
        j = i
        data = bytearray(rows[i].data)
        while rows[j].end == SOFT and j + 1 < len(rows):
            j += 1
            data += rows[j].data
        out.append((i, j, bytes(data), rows[j].end == HARD))
        i = j + 1
    return out


def editor_constant(name, source="we_block.c"):
    """The value of the editor's own ``#define @name`` in @source: the model
    takes a bound from the code, not a copy of the number."""
    import os
    import re
    path = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), source)
    with open(path, encoding="utf-8", errors="replace") as fh:
        for line in fh:
            m = re.match(r"\s*#define\s+%s\s+(\d+)\b" % re.escape(name), line)
            if m:
                return int(m.group(1))
    raise LookupError("%s defines no %s" % (source, name))


# How many soft rows above a deleted block's first row the editor wraps again with it (we_block.c).
SOFT_ABOVE_MAX = editor_constant("WPE_BLK_SOFT_ABOVE_MAX")


def wrap_fit(piece, cols, tabn=model.DEFAULT_TABN):
    """The bytes of the whole characters at the start of @piece drawn within
    @cols cells; one character wider than that stays whole."""
    at = col = 0
    while at < len(piece):
        cells, size = model.unit_cells(piece, at, col, tabn)
        col += cells
        if col > cols and at > 0:
            return at
        at += size
    return at


def wrap_cut(piece, cols, tabn=model.DEFAULT_TABN):
    """Where the file reader breaks a piece: nowhere when it is drawn within
    @cols cells, else just after a blank or a dash, else behind the last
    character that fits (editor chapter, Max. Columns)."""
    piece = bytes(piece)
    fit = wrap_fit(piece, cols, tabn)
    if fit == len(piece):
        return fit
    return max(piece.rfind(b" ", 0, fit), piece.rfind(b"-", 0, fit)) + 1 or fit


def wrap_reader(piece, width, terminated, tabn=model.DEFAULT_TABN):
    """The rows the file reader makes of one logical line: every row but the
    last soft, the last hard when the line ends with a break.  A row is drawn
    in up to Max. Columns cells, so a line exactly that wide is one row."""
    maxc = max(1, width)
    out = []
    start = 0
    while True:
        seg = wrap_cut(piece[start:], maxc, tabn)
        hard = start + seg == len(piece)
        end = HARD if (hard and terminated) else SOFT
        out.append((piece[start:start + seg], end))
        start += seg
        if start >= len(piece):
            return out


def _pieces(segment):
    """[(bytes, ends with a break)] for a stretch of text; a final piece
    with no break is the last line of a file with no final newline."""
    parts = segment.split(b"\n")
    out = [(p, True) for p in parts[:-1]]
    if parts[-1]:
        out.append((parts[-1], False))
    return out


def splice_text(st, a, b, ins, first_row=None):
    """Replace the text between offsets @a and @b by @ins.  The lines it
    touches, with the rows they go on to, are made again by the file
    reader's wrap; every other row stays as it is.  With @first_row (a row
    of the line @a is on), the rows of that line above it keep their
    breaks and the wrap starts there.  The first row of the stretch keeps
    its line's identity, except that bytes put in at column 0 leave the old
    line, with its identity, below them."""
    rows = st.rows
    text, starts = model._text_offsets(rows)
    lines = _logical_lines(rows)

    def line_of(off):
        for k, (fr, lr, data, term) in enumerate(lines):
            end = starts[fr] + len(data) + (1 if term else 0)
            if off < end:
                return k
        return len(lines) - 1

    la, lb = line_of(a), line_of(b)
    fr, lr = lines[la][0], lines[lb][1]
    if first_row is not None and fr <= first_row <= lines[la][1]:
        fr = first_row
    last = lines[lb]
    s0 = starts[fr]
    e0 = starts[last[0]] + len(last[2]) + (1 if last[3] else 0)
    seg = text[s0:e0]
    new_seg = seg[:a - s0] + ins + seg[b - s0:]
    new_rows = []
    counts = []
    for data, term in _pieces(new_seg):
        made = wrap_reader(data, st.width, term, st.options.tabn)
        counts.append(len(made))
        new_rows.extend(made)
    if not new_rows:
        new_rows = [(b"", SOFT)]
        counts = [1]
    old_ident = rows[fr].ident
    if a == s0 and b > a and not ins and b < e0:
        old_ident = rows[last[0]].ident     # the lines above went whole: what is left is the last one, its breakpoint with it
    first_owner = 0
    at_line_start = (a == s0 and a == b and ins.endswith(b"\n"))
    if at_line_start:
        first_owner = sum(counts[:ins.count(b"\n")])
        first_owner = min(first_owner, len(new_rows) - 1)
    built = []
    for k, (data, end) in enumerate(new_rows):
        if k == first_owner:
            ident = old_ident
        else:
            ident = st.next_ident
            st.next_ident += 1
        built.append(Row(data, end, ident))
    st.rows = rows[:fr] + built + rows[lr + 1:]
    st.fired.append("block_rewrap")


# ---- the block -----------------------------------------------------------------

def _marks_in_text(st):
    """Are both marks on rows the text has?  An editor whose marks left the
    text (a finding of its own, filed by the inside check) leaves the model
    no block to work on."""
    return 0 <= st.mb[0] < len(st.rows) and 0 <= st.me[0] < len(st.rows)


def _block_empty(st):
    if st.me <= st.mb or not _marks_in_text(st):
        return True
    a, b = _block_span(st)
    return a == b           # from the end of a wrapped row to the start of the next: one place


def _block_span(st):
    return (_point_offset(st, st.mb[0], st.mb[1]), _point_offset(st, st.me[0], st.me[1]))


def _set_marks(st, mb, me):
    st.mb, st.me = mb, me


def _ends_at_a_row_start(begin, end):
    """Does the block over several rows end at the first column of its last one?"""
    return end[0] > begin[0] and end[1] == 0


def _land(st, start, length, at_row_start=False):
    """Mark the text that now stands at offsets [start, start + length) as
    the block and put the cursor at its end: the start of a row when the
    block it was ended at one (@at_row_start)."""
    st.mb = _offset_point(st, start, POINT_AT_START)
    st.me = _offset_point(st, start + length, POINT_AT_START if at_row_start else POINT_AT_END)
    st.y, st.x = st.me
    st.fired.append("block_marks_after")


def _commit(st, before, action, undo_marks=None, always=False):
    """Push the one undo step of an action that changed the text, or, with
    @always, only what stands on it."""
    if always or [(r.end, r.data) for r in before.rows] != st.lines():
        model._push_step(st, before, action, False)
        st.undo[-1].undo_marks = undo_marks
        if not any(r in st.fired for r in model.ONE_STEP_RULES):
            st.fired.append("block_one_step")


def _made_a_step(st, before):
    """Is the newest step the one of the action that began at @before?  An action that changed no text made none, and
    the newest step is then an older action's."""
    return bool(st.undo) and st.undo[-1].before is before


def _mark_actions(st, name):
    st.fired.append("block_marks_keys")
    rows = st.rows
    if name == "block_begin":
        st.fired.append("block_begin_mode")
        if st.options.wordstar:
            st.mb = (st.y, st.x)
        else:
            st.mb = st.me = (st.y, st.x)
            st.block_open = st.options.selection
    elif name == "block_end":
        st.me = (st.y, st.x)
    elif name == "block_hide":
        st.fired.append("block_hide_resets")
        st.mb = st.me = (0, 0)
    elif name == "block_goto_begin":
        st.y, st.x = st.mb
    elif name == "block_goto_end":
        st.y, st.x = st.me
    elif name == "block_line":
        st.fired.append("block_line_end")
        line = Rows(st)                 # the whole line, on however many rows it stands
        st.mb = (line.line_first(st.y), 0)
        last = line.line_last(st.y)
        if last < len(rows) - 1:
            st.me = (last + 1, 0)
        else:
            st.me = (last, len(rows[last].data))
            st.block_last_line = True
    elif name == "block_all":
        st.mb = (0, 0)
        st.me = (len(rows) - 1, len(rows[-1].data))


# -- copying rows: the owner's way ------------------------------------------------------

def _part(row, a, b=None):
    """Bytes @a..@b of a row with its line break (when hard) as the last
    byte, as e_blk_part reads them."""
    full = row.data + (b"\n" if row.end == HARD else b"")
    return full[a:b] if b is not None else full[a:]


def _line_rows(text, width):
    """The rows one line of @text makes: wrapped as the file reader wraps,
    ended by a break when @text ends with one (e_buffer_lines_from_parts)."""
    term = text.endswith(b"\n")
    body = text[:-1] if term else text
    return wrap_reader(body, width, term)


def _continuation(rows, y, exclude):
    """How many rows after row @y go on from it (a soft-wrapped line), not
    counting rows of @exclude."""
    n = 0
    r = y
    while rows[r].end == SOFT and r + 1 < len(rows) and (r + 1) not in exclude:
        n += 1
        r += 1
    return n


def _rows_text(rows, a, b):
    return b"".join(_part(rows[r], 0) for r in range(a, b))


def copy_rows(dest, width, y, x, src, block, exclude=()):
    """Copy the block ``(kay, kax), (key, kex)`` of the rows @src to column
    @x of row @y of the rows @dest, the way e_blk_plan_copy does it: the
    lines where the block's two ends meet the text are made again and
    wrapped as the file reader wraps; the rows between the block's first
    and last stay as they are.  Returns ``(y0, y1, built, length)``: rows
    @y0 up to @y1 of @dest are replaced by @built, a list of
    ``(bytes, end, keeps_identity)``, and the block's text has @length bytes."""
    (kay, kax), (key, kex) = block
    if kay < key and src[kay].end == SOFT and kax >= len(src[kay].data):
        kay, kax = kay + 1, 0       # the end of a wrapped row is the start of the next (e_blk_begin_on_its_row)
    x = max(0, min(x, len(dest[y].data)))
    n = _continuation(dest, y, exclude)
    cont = _rows_text(dest, y + 1, y + 1 + n)
    row = dest[y]
    if kay == key:
        chars = _part(src[kay], kax, kex)
        line = _part(row, 0, x) + chars + _part(row, x) + cont
        built = [(d, e, k == 0) for k, (d, e) in enumerate(_line_rows(line, width))]
        return y, y + 1 + n, built, len(chars)
    first = _part(src[kay], kax)
    mid = [(src[r].data, src[r].end, False) for r in range(kay + 1, key)]
    last = _part(src[key], 0, kex)
    length = len(first) + sum(len(d) + (1 if e == HARD else 0) for d, e, _k in mid) + len(last)
    if x == 0 and any(src[r].end == HARD for r in range(kay, key)):     # else letters of one line, which go into this one
        built = [(d, e, False) for d, e in _line_rows(first, width)] + mid
        if kex == 0:
            return y, y, built, length
        tail = _line_rows(last + _part(row, 0) + cont, width)
        built += [(d, e, k == 0) for k, (d, e) in enumerate(tail)]
        return y, y + 1 + n, built, length
    head = _line_rows(_part(row, 0, x) + first, width)
    tail = _line_rows(last + _part(row, x) + cont, width)
    built = ([(d, e, k == 0) for k, (d, e) in enumerate(head)] + mid
             + [(d, e, False) for d, e in tail])
    return y, y + 1 + n, built, length


def _apply_built(st, y0, y1, built):
    """Put the rows @built in place of rows @y0 .. @y1 of the state: a row
    flagged as keeping identity takes the first replaced row's."""
    keep = st.rows[y0].ident if y0 < len(st.rows) and y1 > y0 else None
    rows = []
    for data, end, keeps in built:
        if keeps and keep is not None:
            ident = keep
            keep = None
        else:
            ident = st.next_ident
            st.next_ident += 1
        rows.append(Row(data, end, ident))
    st.rows = st.rows[:y0] + rows + st.rows[y1:]
    st.fired.append("block_rewrap")


def _model_rows(pairs):
    return [Row(d, e, 0) for e, d in pairs]


def _clip_block(st):
    """The block a paste copies: the whole clipboard window."""
    last = len(st.clip) - 1
    return ((0, 0), (last, len(st.clip[last][1])))


def _clip_copy(st):
    """Edit > Copy: the block into the clipboard window, copied to the
    start of an empty clipboard as a block is copied anywhere; nothing for
    an empty block."""
    st.fired.append("clip_copy")
    if _block_empty(st):
        st.fired.append("block_empty")
        return False
    dest = [Row(b"", HARD, 0)]
    y0, y1, built, _length = copy_rows(dest, st.clip_width, 0, 0, st.rows,
                                       (st.mb, st.me))
    st.clip = [(e, d) for d, e, _k in built] + [(r.end, r.data) for r in dest[y1:]]
    st.clip_last_line = None
    if _is_last_line(st):
        st.clip.append((HARD, b""))     # its line break goes along, as with every other line
        st.clip_last_line = list(st.clip)
    return True


def _last_line_back(st):
    """e_paste_ends_the_text: the clipboard holds a last line and the cursor is at the end of the text, so the line comes
    in below, or is the text when that is one empty line, and no empty line behind it.  The block of the clipboard to
    paste, or None."""
    last = len(st.rows) - 1
    if st.clip != st.clip_last_line or (st.y, st.x) != (last, len(st.rows[last].data)):
        return None
    if last > 0 or st.rows[last].data:
        end = st.rows[last].end
        st.rows[last].end = HARD
        st.rows.append(Row(b"", end, st.next_ident))
        st.next_ident += 1
        st.y, st.x = last + 1, 0
    return ((0, 0), (len(st.clip) - 2, len(st.clip[-2][1])))


def _paste(st, action):
    if model._locked(st):
        _say_read_only(st)
        return
    st.fired.append("clip_paste")
    block = _clip_block(st)
    if block[1] <= block[0]:
        st.fired.append("block_empty")
        return
    before = Snapshot(st)
    sel = model._selection_for(st, "delete")
    if sel is not None:
        st.fired.extend(["sel_one_step", "sel_undo_marks"])
        rows = Rows(st)
        markers = list(st.pt)
        model.delete_selection_bytes(st, rows, sel)
        rows.commit()
        st.pt = markers         # they go with their text from the rows before the key to those after it (step)
    else:
        block = _last_line_back(st) or block
    p = _point_offset(st, st.y, st.x)
    src = _model_rows(st.clip)
    y0, y1, built, length = copy_rows(st.rows, st.width, st.y, st.x, src, block)
    _apply_built(st, y0, y1, built)
    _land(st, p, length, _ends_at_a_row_start(*block))
    st.save = st.options.maxchg + 1
    st.fired.append("block_save_count")
    if st.options.selection:
        # the pasted text is not selected, and a Redo leaves it so
        st.fired.append("sel_paste_replaces")
        st.mb = st.me = (st.y, st.x)
    if sel is not None:
        _commit(st, before, action, undo_marks=sel)
        if _made_a_step(st, before):
            st.undo[-1].undo_cursor = before.cursor     # at the end of the selection the user made, either one
    else:
        _commit(st, before, action, undo_marks=None)
        _undo_marks_before(st, before)


def _undo_marks_before(st, before):
    """Undo of a copy or a paste brings back no run of text: the block is the
    one the user had before the action (editor chapter)."""
    if _made_a_step(st, before):
        st.undo[-1].undo_marks = (before.mb, before.me)
        st.fired.append("block_undo_marks")


# -- copy, move, delete in the window ------------------------------------------------

def _copy_place(st):
    """Where a copy goes in: the cursor, or the block's end when the cursor
    stands at the end of a wrapped row and the block ends at the start of the
    next (e_blk_copy_place_at_end)."""
    (kay, _kax), (key, kex) = st.mb, st.me
    if key > kay and kex == 0 and st.y == key - 1 and st.rows[st.y].end == SOFT and st.x >= len(st.rows[st.y].data):
        return key, 0
    return st.y, st.x


def _lands_inside(st):
    """e_blk_copy_lands_inside: the cursor, as a copy's destination, falls
    in the block."""
    (kay, kax), (key, kex) = st.mb, st.me
    y, x = _copy_place(st)
    if kay == key:
        return y == kay and kax <= x < kex
    return ((kay < y < key) or (y == kay and x >= kax) or (y == key and x < kex))


def _block_copy(st, action):
    if model._locked(st):
        st.fired.append("block_locked")
        _clip_copy(st)
        return
    if _block_empty(st):
        st.fired.append("block_empty")
        return
    if _lands_inside(st):
        st.fired.append("block_copy_lands_inside")
        return
    st.fired.append("block_copy_text")
    before = Snapshot(st)
    y, x = _copy_place(st)
    p = _point_offset(st, y, x)
    exclude = set(range(st.mb[0], st.me[0] + 1))
    y0, y1, built, length = copy_rows(st.rows, st.width, y, x, list(st.rows),
                                      (st.mb, st.me), exclude)
    _apply_built(st, y0, y1, built)
    _land(st, p, length, _ends_at_a_row_start(before.mb, before.me))
    st.save = st.options.maxchg + 1
    st.fired.append("block_save_count")
    _commit(st, before, action)
    if (y, x) != before.cursor and _made_a_step(st, before):
        st.undo[-1].undo_cursor = (y, x)        # the same byte, on the row the copy went in at
    _undo_marks_before(st, before)


def _is_last_line(st):
    """Is the block the whole last line of the text, as Ctrl-K L marked it?"""
    last = len(st.rows) - 1
    return (st.block_last_line and st.mb[1] == 0 and st.me == (last, len(st.rows[last].data)) and st.mb < st.me
            and (st.mb[0] == 0 or st.rows[st.mb[0] - 1].end == HARD))


def _last_line(st, action, run):
    """A copy or move of the last line marked as a line: its line break belongs to it, so it goes as any other line
    does, which has a row below it to end at.  On the line itself nothing happens."""
    if st.y >= st.mb[0]:
        st.fired.append("block_copy_lands_inside" if run is _block_copy else "block_move_into_itself")
        return
    before, n, held = Snapshot(st), len(st.undo), st.undo[-1] if st.undo else None
    last = st.rows[-1]
    st.rows[-1] = Row(last.data, HARD, last.ident)
    st.rows.append(Row(b"", SOFT, st.next_ident))
    st.next_ident += 1
    st.me = (len(st.rows) - 1, 0)
    run(st, action)
    if not st.rows[-1].data:
        st.rows.pop()
    if st.undo and (len(st.undo) != n or st.undo[-1] is not held):
        step = st.undo[-1]
        step.before = before
        step.after.rows = [Row(r.data, r.end, r.ident) for r in st.rows]
        step.undo_marks = (before.mb, before.me)


def _cursor_inside(st):
    (kay, kax), (key, kex) = st.mb, st.me
    return kay <= st.y <= key and kax <= st.x <= kex


def _move_refused(st):
    """The reasons e_blk_plan_move gives for not moving."""
    (kay, kax), (key, kex) = st.mb, st.me
    if _block_empty(st) or _cursor_inside(st):
        return True
    if kax == 0 and st.y == kay - 1 and st.rows[st.y].end == SOFT and st.x >= len(st.rows[st.y].data):
        return True         # the end of a wrapped row is the start of the next: the block is there already
    if kay == key:
        return False
    if st.y == kay and st.x < kax:
        return False
    if st.y == key and st.x > kex:
        return False
    return kay <= st.y <= key


def _block_move(st, action):
    if model._locked(st):
        _say_read_only(st)
        return
    if _move_refused(st):
        st.fired.append("block_move_into_itself")
        return
    a, b = _block_span(st)
    p = _point_offset(st, st.y, st.x)
    if p in (a, b):             # it is there already, whichever of the two names a wrap has the cursor stands on
        st.fired.append("block_move_into_itself")
        return
    st.fired.append("block_move_text")
    st.resync_fields.add(model.F_BREAKPOINTS)
    st.fired.append("block_move_breakpoints")
    before = Snapshot(st)
    one_row = st.mb[0] == st.me[0]
    exclude = set(range(st.mb[0], st.me[0] + 1))
    # put a copy in where the cursor is (the rows between the block's ends
    # stay as they are), then take the block out of its old place
    y0, y1, built, length = copy_rows(st.rows, st.width, st.y, st.x, list(st.rows),
                                      (st.mb, st.me), exclude)
    _apply_built(st, y0, y1, built)
    if p <= a:
        _take_out_old_block(st, a + length, b + length, one_row)
        dest = p
    else:
        _take_out_old_block(st, a, b, one_row)
        dest = p - length
    _land(st, dest, length, _ends_at_a_row_start(before.mb, before.me))
    in_its_row = before.cursor[0] == before.me[0] and (
        one_row or (before.mb[0] == before.me[0] - 1 and before.rows[before.mb[0]].end == SOFT
                    and before.mb[1] >= len(before.rows[before.mb[0]].data)))
    carries = p not in (a, b) and _something_on_the_way(st, before, min(a, p), max(b, p), in_its_row)
    if not carries and model._text_offsets(before.rows)[0] == model._text_offsets(st.rows)[0]:
        # a line moved among lines that read the same: no change and no step, so the rows stay as they were cut
        st.rows = [Row(r.data, r.end, r.ident) for r in before.rows]
        _land(st, dest, length, _ends_at_a_row_start(before.mb, before.me))
    if carries or [(r.end, r.data) for r in before.rows] != st.lines():
        st.save = st.options.maxchg + 1     # not for a move that leaves everything as it is
    st.fired.append("block_save_count")
    _commit(st, before, action, always=carries)


def _something_on_the_way(st, before, first, last, in_its_row):
    """Does a marker or a breakpoint stand on the text a move changes the
    places of, the bytes [@first, @last)?  A marker goes with its character
    and a breakpoint with its line (not inside one row, @in_its_row), so the
    move is a change though the text reads the same."""
    _text, starts = model._text_offsets(before.rows)
    for y, x in st.pt:                  # the markers are carried after the action: these are the old places
        if 0 <= y < len(before.rows) and first <= starts[y] + min(x, len(before.rows[y].data)) < last:
            return True
    return not in_its_row and any(row.ident in st.brp and starts[y] <= last and starts[y] + len(row.data) >= first
               for y, row in enumerate(before.rows))


def _take_out_old_block(st, a, b, one_row):
    """Remove the moved block's old text, offsets @a to @b.  A block of one
    row goes out of that row alone (we_block.c e_blk_plan_chars_move): the
    rows above it in a soft-wrapped line keep their breaks, and the block's
    row with the rows its line goes on to is wrapped where the file reader
    wraps, as for every block operation; a block of several rows wraps the
    lines it touches."""
    if one_row:
        start = _offset_point(st, a, POINT_AT_START)
        stop = _offset_point(st, b, POINT_AT_END)
        if start[0] == stop[0]:
            first = start[0]
            if first > 0 and start[1] == 0 and stop[1] == len(st.rows[first].data) and st.rows[first - 1].end == SOFT:
                first -= 1      # the whole row goes: its line is made again from the row above (e_blk_empties_wrapped_row)
            splice_text(st, a, b, b"", first_row=first)
            return
    splice_text(st, a, b, b"")


def _block_delete(st, action):
    if model._locked(st):
        _say_read_only(st)
        return False
    if _block_empty(st):
        st.fired.append("block_empty")
        return False
    st.fired.append("block_delete_text")
    before = Snapshot(st)
    (kay, kax), (key, kex) = st.mb, st.me
    if kay > 0 and _is_last_line(st):
        st.rows = st.rows[:kay]         # the line goes with its break: no empty line stays
        st.y, st.x = len(st.rows) - 1, len(st.rows[-1].data)
        st.mb = st.me = (st.y, st.x)
        st.save = st.options.maxchg + 1
        st.fired.extend(["block_save_count", "block_marks_after"])
    elif kay == key:
        st.fired.append("block_in_line_delete")
        rows = Rows(st)
        rows.del_nchar(kax, kay, kex - kax)
        rows.commit()
        # the cursor goes where the block began, on that row (e_blk_delete_in_line_now);
        # a last row with no line break goes with its text: the text ends at the row above
        st.y, st.x = kay, kax
        if kay >= len(st.rows):
            st.y, st.x = len(st.rows) - 1, len(st.rows[-1].data)
        st.me = (st.y, st.x)
    else:
        a, b = _block_span(st)
        # the editor wraps again the rows the delete changes: from the block's first row when it starts inside
        # it, and from at most WPE_BLK_SOFT_ABOVE_MAX soft rows above when it starts at column 0
        # (e_blk_cut_source, e_blk_soft_rows_above); rows a typed letter left as they are, further up, stay
        # until something rewrites them
        if (kax == 0 and kex == 0 and (kay == 0 or st.rows[kay - 1].end == model.HARD)
                and st.rows[key - 1].end == model.HARD):
            st.rows = st.rows[:kay] + st.rows[key:]     # whole lines go, and no other one is wrapped again
        else:
            splice_text(st, a, b, b"", first_row=kay - SOFT_ABOVE_MAX if kax == 0 else kay)
        st.mb = st.me = _offset_point(st, a, POINT_AT_START)
        st.y, st.x = st.mb
        st.save = st.options.maxchg + 1
        st.fired.append("block_save_count")
        st.fired.append("block_marks_after")
    _commit(st, before, action)
    return True


def _cut(st, action):
    if model._locked(st):
        _say_read_only(st)
        return
    st.fired.append("clip_cut")
    _clip_copy(st)
    _block_delete(st, action)


# -- indent and the help markers ---------------------------------------------------------

def _is_blank(c):
    return c in (SPACE, TAB, 0x0A, 0x0B, 0x0C, 0x0D)


def _first_visible_c(rows, i):
    """Where a shift puts the blanks in row @i: after the row's own leading
    blanks, and never past the row's end (a row of only blanks gets them
    after its last blank, an empty row at column 0)."""
    buf = rows.bufs[i]
    ln = rows.str_len(i)
    j = 0
    while j < ln and _is_blank(buf[j]):
        j += 1
    return j


def _block_rows(st):
    """The rows the block shifts: from the first row that starts in it up to
    the one holding its end (not a row the end begins)."""
    (kay, kax), (key, kex) = st.mb, st.me
    i = kay if kax == 0 else kay + 1
    out = []
    while i < key or (i == key and kex > 0):
        if i >= len(st.rows):
            break
        out.append(i)
        i += 1
    return out


def _block_rows_as_they_go(st, rows):
    """The first row of every line a shift of the block visits: the lines
    that start in the block, up to the row holding its end read again after
    every line.  A line that takes more or fewer rows after its shift moves
    the block's end with it, so the rows are never counted in advance.  A
    row that goes on with the line above has no indent of its own."""
    (kay, kax) = st.mb
    i = kay if kax == 0 else kay + 1
    while i < rows.nlines and (i < st.me[0] or (i == st.me[0] and st.me[1] > 0)):
        if not rows.goes_on(i):
            yield i
        i += 1


def _say_read_only(st):
    """A command that tried to change a locked window was refused: the status
    row says the text is unchanged."""
    st.fired.append("block_locked")
    st.status = model.STATUS_READ_ONLY


def _block_indent(st, action):
    if model._locked(st):
        _say_read_only(st)
        return
    st.fired.extend(["indent_keys", "indent_width", "indent_blank_row", "indent_one_step"])
    if _block_empty(st):
        st.fired.append("block_empty")      # no block to shift: nothing changes, and a block Ctrl-K B began stays open
        return
    before = Snapshot(st)
    n = st.options.tabn // 2
    rows = Rows(st)
    markers = list(st.pt)     # the shift works on a copy of the rows: the markers wait
    cursor = _shift_cursor_note(st)
    tstr = b" " * n
    for i in _block_rows_as_they_go(st, rows):     # a row the indent wraps pushes the end down
        j = _first_visible_c(rows, i)
        if n > 0:
            rows.ins_nchar(tstr, j, i)
        if i == st.mb[0]:
            st.mb = (st.mb[0], 0)
    rows.commit()
    _shift_cursor_back(st, cursor)
    st.pt = markers
    _commit(st, before, action)
    _shift_places(st, action, before)


def _shift_places(st, action, before):
    """Ctrl-K I and Ctrl-K U are one command on lines for the user, so Undo gives the cursor and the block back as they
    were and Redo as the command left them, as after the other line commands.  Decision D283 (the cursor behind the
    text that came back) is for actions whose pieces the user sees as text put in."""
    if not st.undo or st.undo[-1].action is not action:
        return
    step = st.undo[-1]
    step.undo_cursor, step.redo_cursor = before.cursor, (st.y, st.x)
    step.undo_marks = (before.mb, before.me)
    step.after.mb, step.after.me = st.mb, st.me
    step.keeps_block = True


def _tab_stops_before(rows, i, l, tabn):
    """The columns the characters before position @l of row @i take up."""
    nn = 0
    s = rows.bufs[i]
    for m in range(l):
        if s[m] == SPACE:
            nn += 1
        elif s[m] == TAB:
            nn += tabn - (nn % tabn)
    return nn


def _put_back_columns(st, rows, want, x, y):
    """The columns a tab took beyond what the shift removes are put back as
    blanks, @want of them (at most one tab's width less one)."""
    st.fired.append("unindent_puts_back_blanks")
    rows.ins_nchar(b" " * want, x, y)


def _unindent_scan(rows, i, tabn, n):
    """How a shift to the left reads row @i: the width of its leading blanks
    ``j``, the columns ``k`` taken from their end back to Tabstops / 2, and
    the number of bytes ``l`` that come out."""
    ln = rows.str_len(i)
    j = 0
    buf = rows.bufs[i]
    while j < ln and _is_blank(buf[j]):
        j += 1
    k = 0
    l = j - 1
    while l >= 0 and k < n:
        if buf[l] == SPACE:
            k += 1
        elif buf[l] == TAB:
            nn = _tab_stops_before(rows, i, l, tabn)
            k += tabn - (nn % tabn)
        l -= 1
    return j, k, j - l - 1


def _block_unindent(st, action):
    tabn = st.options.tabn
    n = tabn // 2
    if model._locked(st):
        _say_read_only(st)
        return
    st.fired.extend(["indent_keys", "indent_width", "indent_one_step"])
    if _block_empty(st):
        st.fired.append("block_empty")
        return
    before = Snapshot(st)
    cursor = _shift_cursor_note(st)
    rows = Rows(st)
    markers = list(st.pt)     # the shift works on a copy of the rows: the markers wait
    for i in _block_rows_as_they_go(st, rows):
        j, k, l = _unindent_scan(rows, i, tabn, n)
        if l > 0:
            keep = st.mb[1]
            rows.del_nchar(j - l, i, l)
            put_back = k - n if k > n else 0
            if put_back:
                _put_back_columns(st, rows, put_back, j - l, i)
            st.mb = (st.mb[0], keep)
    rows.commit()
    _shift_cursor_back(st, cursor)
    st.pt = markers
    _commit(st, before, action)
    _shift_places(st, action, before)


def _first_and_last_row(st, y):
    """The rows of the line row @y belongs to: the first and the last."""
    first = last = y
    while first > 0 and st.rows[first - 1].end == SOFT:
        first -= 1
    while last < len(st.rows) - 1 and st.rows[last].end == SOFT:
        last += 1
    return first, last


def cursor_in_line(st):
    """The cursor before the indent of its line changes: the line's number, the byte in it, the line's bytes and the
    blanks it begins with (its first row's)."""
    first, last = _first_and_last_row(st, st.y)
    line = sum(1 for r in st.rows[:first] if r.end == HARD)
    data = st.rows[first].data
    indent = 0
    while indent < len(data) and _is_blank(data[indent]):
        indent += 1
    return (line, sum(len(r.data) for r in st.rows[first:st.y]) + st.x, sum(len(r.data) for r in st.rows[first:last + 1]),
            indent)


def cursor_kept_in_line(st, note):
    """Shift-Tab, Ctrl-K I and Ctrl-K U leave the cursor on its character.  In the blanks it stays where it is, and
    where they went it stands on the first character behind them."""
    line, byte, length, indent = note
    first = seen = 0
    while first < len(st.rows) and seen < line:
        seen += st.rows[first].end == HARD
        first += 1
    if first >= len(st.rows):       # a last row with no line break went with its last blank
        return len(st.rows) - 1, len(st.rows[-1].data)
    last = _first_and_last_row(st, first)[1]
    more = sum(len(r.data) for r in st.rows[first:last + 1]) - length
    left = max(0, byte + more if byte >= indent else min(byte, indent + more))
    y = first
    while left >= len(st.rows[y].data) and y < last:
        left -= len(st.rows[y].data)
        y += 1
    return y, model.utf8_glyph_floor(st.rows[y].data, min(left, len(st.rows[y].data)))


def _shift_cursor_note(st):
    """The cursor before the lines of the block are shifted: ("rows", from which end, rows, column) for one on no line
    of them, else ("line", cursor_in_line)."""
    first = st.mb[0] + (1 if st.mb[1] > 0 else 0)
    last = st.me[0] if st.me[1] > 0 else st.me[0] - 1
    if last < first or st.y < _first_and_last_row(st, first)[0]:
        return ("above", st.y, st.x)
    if st.y > _first_and_last_row(st, last)[1]:
        return ("below", len(st.rows) - st.y, st.x)
    return ("line", cursor_in_line(st), None)


def _shift_cursor_back(st, note):
    kind, place, x = note
    if kind == "line":
        st.y, st.x = cursor_kept_in_line(st, place)
    else:
        st.y, st.x = (place if kind == "above" else len(st.rows) - place), x


def _help_marker(st, action, marker):
    if model._locked(st):
        _say_read_only(st)
        return
    (kay, kax), (key, kex) = st.mb, st.me
    if not (kay == key and kay >= 0 and kax < kex) or not _marks_in_text(st):
        return
    st.fired.extend(["help_markers", "help_markers_detail", "help_markers_one_step"])
    before = Snapshot(st)
    rows = Rows(st)
    at, end = _point_offset(st, kay, kax), _point_offset(st, key, kex)
    # a marker keeps its letter: each of the two marks that goes in at it or before it pushes it on
    markers = list(st.pt)
    offs = [_point_offset(st, y, min(x, len(st.rows[y].data))) if 0 <= y < len(st.rows) else None for y, x in markers]
    rows.ins_nchar(bytes([HELP_END]), kex, key)
    rows.commit()
    y, x = _offset_point(st, at, POINT_AT_START)       # the end mark can wrap the row, the block's first word with it
    rows = Rows(st)
    rows.ins_nchar(bytes([marker]), x, y)
    rows.commit()
    st.pt = [_offset_point(st, off + (off >= at) + (off >= end), POINT_AT_START) if off is not None else p
             for off, p in zip(offs, markers)]
    _commit(st, before, action)


def _help_end(st, action):
    """Ctrl-O E: the end-of-page mark on a new line of its own above the
    cursor's line, however many rows show it, the cursor just after the mark."""
    if model._locked(st):
        _say_read_only(st)
        return
    st.fired.extend(["help_end_line", "help_end_one_step"])
    before = Snapshot(st)
    rows = Rows(st)
    y = st.y = rows.line_first(st.y)
    rows.insert_blank(y)
    rows.bufs[y] = rows._buf(bytes([HELP_PAGE_END]), True)
    rows.commit()
    st.x = 1
    _commit(st, before, action)
    st.undo[-1].redo_cursor = (st.y, st.x)      # Ctrl-R leaves the cursor behind the mark, as the key did


def _help_strip(st, action):
    """Ctrl-O L: the help file's marks go from the cursor's line, on however many rows it stands; the cursor stays on
    its character."""
    if model._locked(st):
        _say_read_only(st)
        return
    first, last = _first_and_last_row(st, st.y)
    before = Snapshot(st)
    off = _point_offset(st, st.y, st.x)
    start = _point_offset(st, first, 0)
    gone = sum(c in HELP_MARKS for c in b"".join(r.data for r in st.rows[first:last + 1])[:off - start])
    if not any(c in HELP_MARKS for r in st.rows[first:last + 1] for c in r.data):
        return
    while True:         # the line can come to stand on fewer rows as its marks go
        mark = next(((y, x) for y in range(first, _first_and_last_row(st, first)[1] + 1)
                     for x, c in enumerate(st.rows[y].data) if c in HELP_MARKS), None)
        if mark is None:
            break
        rows = Rows(st)
        rows.del_nchar(mark[1], mark[0], 1)
        rows.commit()
    st.y, st.x = _offset_point(st, off - gone, POINT_AT_END)    # at a wrap the editor keeps to the upper row
    _commit(st, before, action, undo_marks=(before.mb, before.me))
    if _made_a_step(st, before):
        st.undo[-1].keeps_block = True      # Ctrl-U gives the block it found, Ctrl-R the one it left
        st.undo[-1].redo_cursor = (st.y, st.x)


# -- Search > Replace > Change All---------------------------------------------------------

def _upper(c):
    if 0x61 <= c <= 0x7A:
        return c - 0x20
    if 0xE0 <= c <= 0xFE:
        return c - 0x20
    return c


def ustrstr(x, n, s, f):
    """e_ustrstr: the first match of @f in @s between @x and @n ignoring
    case, or -1; from @x past @n it looks backwards, as the C code does."""
    nf = len(f)
    if x > n:
        i = x - nf
        while i >= n:
            if all(_upper(s[i + j] if i + j < len(s) else 0) == _upper(f[j]) for j in range(nf)):
                return i
            i -= 1
        return -1
    i = 0 if x < 0 else x
    while i <= n - nf:
        if all(_upper(s[i + j] if i + j < len(s) else 0) == _upper(f[j]) for j in range(nf)):
            return i
        i += 1
    return -1


def _rep_search(st, rows, search):
    """e_rep_search, forward over the whole text with the dialog's defaults
    (case ignored, no whole words, no regular expression): the match as
    (x, y), or None."""
    ret = st.x
    j = st.y
    jend = rows.nlines - 1
    iend = rows.str_len(jend)
    while True:
        if j > jend:
            return None
        while True:
            end = iend if j == jend else rows.str_len(j)
            ret = ustrstr(ret, end, rows.cstr(j), search)
            if j == jend and ret > iend:
                break
            if ret >= 0:
                st.y = j
                return (ret, j)
            break
        j += 1
        ret = -1


def _replace_all(st, action):
    search, repl = action.arg
    if model._locked(st):
        _say_read_only(st)      # Replace asks first: no dialog, no box
        return
    st.fired.extend(["replace_all_text", "replace_scan", "replace_by_primitives",
                     "replace_one_step", "replace_message"])
    before = Snapshot(st)
    rows = Rows(st)
    markers = list(st.pt)     # Change All works on a copy of the rows: the markers wait
    counted = st.save
    st.y = st.x = 0
    found = 0
    sn = len(search)
    while found < REPLACE_LIMIT:
        hit = _rep_search(st, rows, search)
        if hit is None:
            break
        found += 1
        x, y = hit
        rows.del_nchar(x, y, sn)
        rows.ins_nchar(repl, x, y)   # the search goes on behind it, where it ends
    rows.commit()
    st.pt = markers
    if found:
        st.box = BOX_FOUND % (found, found)
    else:
        st.box = MSG_NOT_FOUND
    st.save = counted           # it counts as one block command, not by its hits; the same text again counts nothing
    _commit(st, before, action, undo_marks=(before.mb, before.me))
    if _made_a_step(st, before):
        st.undo[-1].keeps_block = True      # Ctrl-U gives the block it found, Ctrl-R the one it left
        st.save = st.options.maxchg + 1


# -- the option dialog and the markers ------------------------------------------------------

def _option_set(st, action):
    name, value = action.arg
    assert name in OPTION_FIELDS, name
    st.fired.append("option_dialog_numbers")
    if name == "maxcol":
        st.fired.append("option_width_open")
        st.options.maxcol = value
    elif name == "tabn":
        st.options.tabn = value
    elif name == "maxchg":
        st.options.maxchg = value
    elif name == "numundo":
        st.options.numundo = value
    elif name == "autoindent_col":
        st.options.autoindent_col = value


def _marker(st, name, n):
    if n >= model.MARKER_COUNT:
        return                      # a marker the editor does not have: no key names it
    st.fired.extend(["marker_keys", "marker_place"])
    if name == "marker_set":
        st.pt[n] = (st.y, st.x)
        model.marker_is_the_users(st, n)
    else:
        # an unset marker is (-1, -1); the cursor is put back inside the text
        st.y, st.x = max(st.pt[n][0], 0), max(st.pt[n][1], 0)
        if st.y < len(st.rows):
            # on the glyph that stands there now (the next paint puts it so)
            st.x = model.utf8_glyph_floor(st.rows[st.y].data, st.x)


def _cased(data, up):
    """@data in the other case, letter by letter; a letter whose other case takes other bytes stays.  A byte that is no
    UTF-8 is a letter when it is one in Latin-1, and stays one byte."""
    out = []
    for c in data.decode("utf-8", "surrogateescape"):
        if "\udc80" <= c <= "\udcff":
            letter = chr(ord(c) - 0xdc00)
            other = letter.upper() if up else letter.lower()
            out.append(chr(0xdc00 + ord(other)) if len(other) == 1 and ord(other) <= 0xff else c)
            continue
        other = c.upper() if up else c.lower()
        same = len(other) == 1 and len(other.encode("utf-8", "surrogateescape")) == len(
            c.encode("utf-8", "surrogateescape"))
        out.append(other if same else c)
    return "".join(out).encode("utf-8", "surrogateescape")


def _change_case(st, action):
    """Block > ChAnge Case, Downcase or Upcase: the block's letters change in place, one Undo step."""
    if model._locked(st):
        _say_read_only(st)
        return
    if _block_empty(st):
        st.status = SAY_NOTHING_MARKED
        st.fired.append("block_empty")      # nothing was written: an open block is still open
        return
    st.fired.append("change_case_letters")
    before = Snapshot(st)
    (by, bx), (ey, ex) = st.mb, st.me
    for y in range(by, min(ey, len(st.rows) - 1) + 1):
        row = st.rows[y]
        a = bx if y == by else 0
        b = min(ex, len(row.data)) if y == ey else len(row.data)
        data = row.data[:a] + _cased(row.data[a:b], action.arg == "u") + row.data[max(a, b):]
        st.rows = st.rows[:y] + [Row(data, row.end, row.ident)] + st.rows[y + 1:]
    _commit(st, before, action, undo_marks=(before.mb, before.me))
    if _made_a_step(st, before):
        step = st.undo[-1]
        step.keeps_block = True
        step.undo_cursor = step.redo_cursor = before.cursor
        st.save = st.options.maxchg + 1


def _go_to_line(st, line):
    """Go to line: the first row of the file's line @line (the last line when there are fewer), in the column Up and
    Down keep."""
    st.fired.append("go_to_line")
    starts = [0] + [y + 1 for y, row in enumerate(st.rows[:-1]) if row.end == HARD]
    st.y = starts[min(max(line, 1), len(starts)) - 1]
    st.x = model.byte_at_col(st.rows[st.y].data, st.clsv, st.options.tabn)


OPENERS, CLOSERS = b"({[", b")}]"
# What the matcher reads as quoted text, a comment or an unused #else side: the model does not say where the cursor
# goes in such a text, so the walks do not press the key there.
_NOT_PLAIN = re.compile(rb"[\"']|/\*|\*/|//|^\s*#\s*el", re.MULTILINE)


def brackets_are_plain(st):
    """Does every bracket of the text count for the bracket key?"""
    return not _NOT_PLAIN.search(b"\n".join(r.data for r in st.rows))


def _partner(st):
    """(row, column) of the bracket that goes with the one under the cursor; from any other character the enclosing
    opener or the start of the text; None when there is none."""
    under = st.rows[st.y].data[st.x:st.x + 1]
    if under and under in OPENERS:
        closer = CLOSERS[OPENERS.index(under)]
        depth = 1
        for y in range(st.y, len(st.rows)):
            for x in range(st.x + 1 if y == st.y else 0, len(st.rows[y].data)):
                depth += 1 if st.rows[y].data[x] == under[0] else -1 if st.rows[y].data[x] == closer else 0
                if not depth:
                    return y, x
        return None
    pair = OPENERS[CLOSERS.index(under)] if under and under in CLOSERS else None
    depth = -1
    for y in range(st.y, -1, -1):
        data = st.rows[y].data
        for x in range(min(st.x, len(data)) - 1 if y == st.y else len(data) - 1, -1, -1):
            c = data[x]
            if pair is None:
                opens, closes = c in OPENERS, c in CLOSERS
            else:
                opens, closes = c == pair, c == under[0]
            if opens:
                depth += 1
                if not depth:
                    return y, x
            elif closes:
                depth -= 1
            elif pair is None and y == 0 and x == 0:
                return y, x
    return None


def _matching_bracket(st):
    st.fired.append("matching_bracket")
    there = _partner(st)
    if there is None:
        st.box = MSG_NO_BRACKET
    else:
        st.y, st.x = there


def _of_a_word(c):
    if "\udc80" <= c <= "\udcff":
        c = chr(ord(c) - 0xdc00)        # a byte that is no UTF-8: a letter when it is one in Latin-1
    return c == "_" or c.isalnum()


def _select_word(st):
    """Select word: the letters and digits around the cursor, on however many rows of its line, become the block."""
    st.fired.append("select_word")
    first, last = st.y, st.y
    while first > 0 and st.rows[first - 1].end != HARD:
        first -= 1
    while last < len(st.rows) - 1 and st.rows[last].end != HARD:
        last += 1
    line = b"".join(r.data for r in st.rows[first:last + 1])
    at = sum(len(r.data) for r in st.rows[first:st.y]) + min(st.x, len(st.rows[st.y].data))
    before, behind = (part.decode("utf-8", "surrogateescape") for part in (line[:at], line[at:]))
    a, b = len(before), 0
    while a > 0 and _of_a_word(before[a - 1]):
        a -= 1
    while b < len(behind) and _of_a_word(behind[b]):
        b += 1
    start = len(before[:a].encode("utf-8", "surrogateescape"))
    end = at + len(behind[:b].encode("utf-8", "surrogateescape"))

    def point(off, is_end):
        y = first
        while y < last and (off > len(st.rows[y].data) or (off == len(st.rows[y].data) and not is_end)):
            off -= len(st.rows[y].data)
            y += 1
        return y, off

    st.mb, st.me = point(start, False), point(end, end > start)


def apply_action(st, action):
    """Run one block, clipboard, replace or option action on the state @st
    (already a copy the caller owns)."""
    name = action.name
    if name in BLOCK_MARKS:
        _mark_actions(st, name)
    elif name in ("block_copy", "block_move"):
        run = _block_copy if name == "block_copy" else _block_move
        if _is_last_line(st) and not model._locked(st):
            _last_line(st, action, run)
        else:
            run(st, action)
    elif name == "block_delete":
        _block_delete(st, action)
    elif name == "block_indent":
        _block_indent(st, action)
    elif name == "block_unindent":
        _block_unindent(st, action)
    elif name == "help_button":
        _help_marker(st, action, HELP_BUTTON)
    elif name == "help_highlight":
        _help_marker(st, action, HELP_HIGHLIGHT)
    elif name == "help_header":
        _help_marker(st, action, HELP_HEADER)
    elif name == "help_end":
        _help_end(st, action)
    elif name == "help_strip":
        _help_strip(st, action)
    elif name == "edit_copy":
        _clip_copy(st)
    elif name == "edit_cut":
        _cut(st, action)
    elif name == "edit_paste":
        _paste(st, action)
    elif name in MARKERS:
        _marker(st, name, action.arg)
    elif name == "replace_all":
        _replace_all(st, action)
    elif name == "option_set":
        _option_set(st, action)
    elif name == "change_case":
        _change_case(st, action)
    elif name == "goto_line":
        _go_to_line(st, action.arg)
    elif name == "matching_bracket":
        _matching_bracket(st)
    elif name == "select_word":
        _select_word(st)
    if name not in model.POSITION_NEUTRAL:
        _land_on_glyphs(st)


def _land_on_glyphs(st):
    """The editor lands the cursor and the block of a block command through
    the owner (e_buffer_cursor_set, e_buffer_block_set), which puts each back
    to the start of the glyph it falls in; so does the model."""
    if st.rows and 0 <= st.y < len(st.rows):
        st.x = model.utf8_glyph_floor(st.rows[st.y].data, st.x)
    st.mb = model._mark_inside(st.rows, st.mb)
    st.me = model._mark_inside(st.rows, st.me)
