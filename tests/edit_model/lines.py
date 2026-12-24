"""The Modern style's line commands as actions of the editing model: comment
(toggle, add, remove), move a line up or down, copy it above or below, and
take one step of indent off.

The model mirrors we_lines.c rule by rule.  A command works on the lines the
block touches (the selection) or on the cursor's line; it is one undo step;
a moved line keeps its identity, so its breakpoint travels with it, and a
copy is new lines with none; a cursor that stands on a block end moves with
that end; a window that cannot change refuses a comment, a copy and an
unindent with the read-only words, and pages for the two move keys, as the
console always paged on Alt-Up and Alt-Down.
"""
# ---- the actions (named before the model is imported, as blocks.py does) ----

COMMENTS = ("comment_toggle", "comment_add", "comment_remove")
MOVES = ("move_line_up", "move_line_down")
COPIES = ("duplicate_line", "duplicate_line_up")
UNINDENT = ("unindent",)
LINE_ACTIONS = COMMENTS + MOVES + COPIES + UNINDENT

from . import blocks, model  # noqa: E402
from .model import HARD, SOFT, Row, Rows, Snapshot  # noqa: E402

SAY_FIRST = "Already on the first line: the text is unchanged"
SAY_LAST = "Already on the last line: the text is unchanged"
SAY_NO_MARK = "No comment mark is known for this kind of file: the text is unchanged"
SAY_CLOSES = "A line holds the comment end: the text is unchanged"
SAY_NO_COMMENT = "No comment mark on these lines: the text is unchanged"

BLANKS = (0x20, 0x09)
GAP = b" "
MARK_LEN_MAX = 16

ADD, REMOVE, TOGGLE = "add", "remove", "toggle"

# The marks of a language: (front, close); close None runs to the line's end.
# What syntax_def says for the extensions the walks and goldens use.
MARKS_BY_EXTENSION = {
    ".c": (b"/*", b"*/"),
    ".h": (b"/*", b"*/"),
    ".cpp": (b"//", None),
    ".java": (b"//", None),
    ".py": (b"#", None),
    ".sh": (b"#", None),
}

model._rule("comment_marks", model.SOURCE_DESIGN, "DESIGN-modern-keymap.md 3.2 row 14",
            "A comment command puts the language's mark (a pair for C) in front "
            "of every line that is not blank, at the column the lines share, or "
            "takes it off; Toggle takes it off when every line has it.",
            (model.F_TEXT,))
model._rule("comment_refused_says", model.SOURCE_DESIGN, "DESIGN-modern-keymap.md 3.2 row 14",
            "A comment command on a file with no known mark, on a line that "
            "holds the pair's end, or on lines with no mark to take off says so "
            "on the status row and leaves the text alone.",
            (model.F_TEXT, model.F_STATUS))
model._rule("comment_cursor_stays", model.SOURCE_DESIGN, "DESIGN-modern-keymap.md 3.2 row 2",
            "After a comment command the cursor stays on the character it was on "
            "(shifted by the mark put in or taken out before it on its line) and "
            "a selection keeps covering the same lines; Ctrl-U puts the cursor "
            "where it was before the command and Ctrl-R where it was after.",
            (model.F_CURSOR, model.F_MARKS))
model._rule("lines_one_step", model.SOURCE_DESIGN, "DESIGN-modern-keymap.md 3.2 rows 2 and 14",
            "A line command is one Ctrl-U.", (model.F_STEPS,))
model._rule("move_line_swaps", model.SOURCE_DESIGN, "DESIGN-modern-keymap.md 3.2 row 2",
            "Move line up or down trades the lines with their neighbour; the "
            "lines keep their breakpoints; at the first or last line the "
            "status row says so.", (model.F_TEXT, model.F_BREAKPOINTS, model.F_STATUS))
model._rule("move_line_cursor", model.SOURCE_DESIGN, "DESIGN-modern-keymap.md 3.2 row 2",
            "The cursor and the block go with the moved lines; a cursor on the "
            "line that traded places goes the other way; a cursor on a block "
            "end moves with that end.", (model.F_CURSOR, model.F_MARKS))
model._rule("duplicate_line_copies", model.SOURCE_DESIGN, "DESIGN-modern-keymap.md 3.2 row 2",
            "Duplicate puts a copy of the lines next to them, with no "
            "breakpoint; below, the cursor and block go to the copy; above, they "
            "stay on the upper copy.", (model.F_TEXT, model.F_CURSOR, model.F_MARKS,
                                        model.F_BREAKPOINTS))
model._rule("lines_locked_refuses", model.SOURCE_DESIGN, "DESIGN-modern-keymap.md 3.2 row 2",
            "In a window that cannot change a comment, a copy and an unindent say "
            "the text is unchanged; the two move keys page instead.",
            (model.F_TEXT, model.F_STATUS, model.F_CURSOR))
model._rule("unindent_step", model.SOURCE_DESIGN, "DESIGN-modern-keymap.md 3.2 row 3",
            "Shift-Tab takes one Block > Move to LefT step off the selected lines, "
            "or off the cursor's line; the cursor stays on its character.",
            (model.F_TEXT, model.F_CURSOR, model.F_MARKS))


# ---- the lines a command works on ----------------------------------------------

def _ends_line(st, y):
    return st.rows[y].end == HARD


def first_row(st, y):
    """The first row of the line row @y belongs to."""
    while y > 0 and not _ends_line(st, y - 1):
        y -= 1
    return y


def last_row(st, y):
    """The last row of the line row @y belongs to."""
    while y < len(st.rows) - 1 and not _ends_line(st, y):
        y += 1
    return y


def block_marked(st):
    return st.me > st.mb and st.me[0] >= st.mb[0]


def line_rows(st):
    """(first, last) rows of the lines the command works on."""
    y0 = y1 = st.y
    if block_marked(st):
        y0, y1 = st.mb[0], st.me[0]
        if st.me[1] == 0 and y1 > y0:
            y1 -= 1
    y0 = max(y0, 0)
    y1 = min(y1, len(st.rows) - 1)
    return first_row(st, y0), last_row(st, y1)


def _refuse_locked(st):
    st.fired.append("lines_locked_refuses")
    st.status = model.STATUS_READ_ONLY


def _say(st, text):
    st.status = text


# ---- where the cursor and the block go ---------------------------------------------

class Shift:
    """Where the rows went: the run the command worked on went @run rows, a
    second range (the neighbour, or the rows under a copy) went @other rows."""

    def __init__(self, first, last, run, other_first, other_last, other):
        self.first, self.last, self.run = first, last, run
        self.other_first, self.other_last, self.other = other_first, other_last, other

    def row_after(self, y):
        if self.first <= y <= self.last:
            return y + self.run
        if self.other_first <= y <= self.other_last:
            return y + self.other
        return y


def _place_restore(st, noted, sh):
    """e_lines_place_restore: block with the lines, cursor with them or on
    the block end it stands on, else by row."""
    cursor_y = sh.row_after(noted["cursor"][0])
    if noted["had_block"]:
        if noted["cursor"] == noted["begin"] or noted["cursor"] == noted["end"]:
            cursor_y = noted["cursor"][0] + sh.run
        st.mb = (noted["begin"][0] + sh.run, noted["begin"][1])
        st.me = (noted["end"][0] + sh.run, noted["end"][1])
        st.block_open = st.block_last_line = False      # e_buffer_block_set writes the block's ends
    st.y = min(cursor_y, len(st.rows) - 1)      # the block's end can go past the last row; the cursor cannot
    st.x = noted["cursor"][1]
    if 0 <= st.y < len(st.rows):
        st.x = model.utf8_glyph_floor(st.rows[st.y].data, st.x)
    st.fired.append("move_line_cursor")


def _marks_follow(st, y, n_del, n_ins):
    """The block's two ends as the line owner's splice leaves them: an end
    inside the rows that were replaced goes to the start of the row after
    them, an end below moves with the rows (buffer_marks_move).  The splice
    also counts toward the modified count: SAVE_PER_LINE for every row it
    takes out and every row it puts in."""
    Rows(st)._splice_marks(y, n_del, n_ins, 0, markers=False)
    st.save += model.SAVE_PER_LINE * (n_del + n_ins)


def _note(st):
    return {"had_block": block_marked(st), "begin": st.mb, "end": st.me,
            "cursor": (st.y, st.x)}


def _push(st, before, action, whole_lines=False):
    """Push the one undo step of a line command that changed the text.
    @whole_lines: the command moved or copied whole lines (one splice of the
    line owner): Ctrl-U gives the block back as it was and the cursor where
    it stood before the command; Ctrl-R puts the rows and the block where the
    command left them, with the cursor where the command left it."""
    if [(r.end, r.data) for r in before.rows] != st.lines() or \
            [r.ident for r in before.rows] != [r.ident for r in st.rows]:
        model._push_step(st, before, action, False)
        st.fired.append("lines_one_step")
        if whole_lines:
            st.undo[-1].undo_marks = (before.mb, before.me)
            st.undo[-1].undo_cursor = before.cursor
            st.undo[-1].redo_cursor = (st.y, st.x)


# ---- move and duplicate --------------------------------------------------------------

def _end_the_last(st, last):
    """A line goes below the last line of the text: a line each, so the last one gets the break it may not have."""
    if last == len(st.rows) - 1 and st.rows[last].end != model.HARD:
        r = st.rows[last]
        st.rows = st.rows[:last] + [Row(r.data, model.HARD, r.ident)]


def _move(st, action, direction):
    if model._locked(st):
        # the key pages a window that cannot change, as the console always did
        st.fired.append("lines_locked_refuses")
        model._move(st, "page_up" if direction < 0 else "page_down")
        return
    first, last = line_rows(st)
    n = len(st.rows)
    noted = _note(st)
    before = Snapshot(st)
    if direction < 0:
        if first == 0:
            _say(st, SAY_FIRST)
            return
        prev = first_row(st, first - 1)
        sh = Shift(first, last, prev - first, prev, first - 1, last - first + 1)
        start, mid, end = prev, first, last + 1
    else:
        if last >= n - 1:
            _say(st, SAY_LAST)
            return
        next_last = last_row(st, last + 1)
        sh = Shift(first, last, next_last - last, last + 1, next_last, -(last - first + 1))
        start, mid, end = first, last + 1, next_last + 1
    st.fired.append("move_line_swaps")
    _end_the_last(st, end - 1)
    st.rows =st.rows[:start] + st.rows[mid:end] + st.rows[start:mid] + st.rows[end:]
    _marks_follow(st, start, end - start, end - start)
    _place_restore(st, noted, sh)
    _push(st, before, action, whole_lines=True)


def _duplicate(st, action, down):
    if model._locked(st):
        _refuse_locked(st)
        return
    first, last = line_rows(st)
    n = last - first + 1
    noted = _note(st)
    before = Snapshot(st)
    at = last + 1 if down else first
    _end_the_last(st, last)
    copy = []
    for r in st.rows[first:last + 1]:
        copy.append(Row(r.data, r.end, st.next_ident))
        st.next_ident += 1
    st.rows = st.rows[:at] + copy + st.rows[at:]
    _marks_follow(st, at, 0, n)
    sh = Shift(first, last, n if down else 0, last + 1, len(st.rows) + n, n)
    st.fired.append("duplicate_line_copies")
    _place_restore(st, noted, sh)
    _push(st, before, action, whole_lines=True)


# ---- comments --------------------------------------------------------------------------

def _marks_of(st):
    name = getattr(st, "name", "") or ""
    dot = name.rfind(".")
    return MARKS_BY_EXTENSION.get(name[dot:]) if dot >= 0 else None


def _text_start(rows, y):
    data = rows.content(y)
    x = 0
    while x < len(data) and data[x] in BLANKS:
        x += 1
    return x


def _text_end(rows, y):
    data = rows.content(y)
    x = len(data)
    while x > 0 and data[x - 1] in BLANKS:
        x -= 1
    return x


def _row_has(rows, y, x, text):
    data = rows.content(y)
    return x >= 0 and x + len(text) <= len(data) and data[x:x + len(text)] == text


def _line_blank(rows, y):
    return _text_start(rows, y) == rows.str_len(y) and rows.hard(y)


def _line_first(rows, y):
    return rows.line_first(y)


def _line_last(rows, y):
    return rows.line_last(y)


def _close_marks(rows, ls, le, close):
    n = 0
    for y in range(ls, le + 1):
        for x in range(rows.str_len(y)):
            if _row_has(rows, y, x, close):
                n += 1
    return n


def _commented(rows, ls, le, marks):
    front, close = marks
    x = _text_start(rows, ls)
    if not _row_has(rows, ls, x, front):
        return False
    if close is None:
        return True
    e = _text_end(rows, le)
    if ls == le and e - len(close) < x + len(front):
        return False
    if not _row_has(rows, le, e - len(close), close):
        return False
    return _close_marks(rows, ls, le, close) == 1


def _common_blanks(rows, y, shared_y, have):
    n = min(_text_start(rows, y), have)
    for i in range(n):
        if rows.content(y)[i] != rows.content(shared_y)[i]:
            return i
    return n


def _survey(rows, y0, y1, marks):
    """(commented, others, holds_close, indent) over the lines of rows
    @y0..@y1, as e_comment_survey reads them."""
    commented = others = 0
    shared_y, have = -1, 0
    y = y0
    while y <= y1:
        ls = y
        le = _line_last(rows, y)
        y = le + 1
        if _line_blank(rows, ls):
            continue
        is_commented = _commented(rows, ls, le, marks)
        if is_commented:
            commented += 1
        else:
            others += 1
        if marks[1] is not None and _close_marks(rows, ls, le, marks[1]) > 0 \
                and not is_commented:
            return commented, others, True, have
        if shared_y < 0:
            shared_y = ls
            have = _text_start(rows, ls)
        else:
            have = _common_blanks(rows, ls, shared_y, have)
    return commented, others, False, have


def _add_to_line(rows, marks, indent, ls, le):
    """Put the marks on the line, the front mark first and the end mark
    where the line ends then (the front mark can make the line wrap, and
    Ctrl-U takes the changes back from the last to the first, each at the
    place it was made); return where Ctrl-U leaves the cursor when it takes
    the first of the two back: the front mark's."""
    front, close = marks
    rows.ins_nchar(front + GAP, indent, ls)
    if close is not None:
        end = _line_last(rows, ls)
        rows.ins_nchar(GAP + close, rows.str_len(end), end)
    return (ls, indent)


def _gap_at(rows, y, x):
    return 0 <= x < rows.str_len(y) and rows.content(y)[x] == GAP[0]


def _remove_from_line(rows, marks, ls, le):
    """Take the marks off the line; return where Ctrl-U leaves the cursor
    (the end of what the first change put back)."""
    front, close = marks
    undo_at = None
    if close is not None:
        e = _text_end(rows, le) - len(close)
        if _gap_at(rows, le, e - 1) and (le != ls or e - 1 >= _text_start(rows, ls) + len(front)):
            e -= 1
        n = _text_end(rows, le) - e
        undo_at = (le, e + n)
        rows.del_nchar(e, le, n)
    x = _text_start(rows, ls)
    n = len(front) + (1 if _gap_at(rows, ls, x + len(front)) else 0)
    if undo_at is None:
        undo_at = (ls, x + n)
    rows.del_nchar(x, ls, n)
    return undo_at


def _comment(st, action, how):
    if model._locked(st):
        _refuse_locked(st)
        return
    marks = _marks_of(st)
    if marks is None:
        st.fired.append("comment_refused_says")
        _say(st, SAY_NO_MARK)
        return
    y0, y1 = line_rows(st)
    rows = Rows(st)
    commented, others, closes, indent = _survey(rows, y0, y1, marks)
    if closes and how != REMOVE:
        st.fired.append("comment_refused_says")
        _say(st, SAY_CLOSES)
        return
    if how == TOGGLE:
        how = REMOVE if (commented > 0 and others == 0) else ADD
    skip_blank = (commented + others > 0)
    if how == REMOVE and commented == 0:
        st.fired.append("comment_refused_says")
        _say(st, SAY_NO_COMMENT)
        return
    st.fired.append("comment_marks")
    before = Snapshot(st)
    noted = _note(st)
    plan = (marks, how, indent, skip_blank, y0, y1)
    carried = _comment_carry(rows, plan, noted)
    y = y1
    while y >= y0:
        ls = _line_first(rows, y)
        le = y
        y = ls - 1
        if _line_blank(rows, ls) and skip_blank:
            continue
        if how == ADD:
            _add_to_line(rows, marks, indent, ls, le)
        elif _commented(rows, ls, le, marks):
            _remove_from_line(rows, marks, ls, le)
    rows.commit()
    _comment_place(st, noted, carried)
    _push(st, before, action)
    if st.undo and st.undo[-1].action is action:
        st.undo[-1].undo_cursor = noted["cursor"]
        st.undo[-1].undo_marks = (before.mb, before.me)


def _comment_edits(rows, plan, ls, le):
    """e_comment_line_edits: (row, column, bytes out, bytes in, is the front
    mark) for each change the command makes to the line, in the order it
    makes them."""
    marks, how, indent = plan[0], plan[1], plan[2]
    front, close = marks
    out = []
    if how == ADD:
        out.append((ls, indent, 0, len(front) + 1, True))
        if close is not None:
            out.append((le, rows.str_len(le), 0, 1 + len(close), False))
        return out
    e = 0
    if close is not None:
        e = _text_end(rows, le) - len(close)
        if _gap_at(rows, le, e - 1) and (le != ls or e - 1 >= _text_start(rows, ls) + len(front)):
            e -= 1
        out.append((le, e, _text_end(rows, le) - e, 0, False))
    x = _text_start(rows, ls)
    gap = 1 if _gap_at(rows, ls, x + len(front)) else 0
    if close is not None and le == ls and x + len(front) >= e:
        gap = 0
    out.append((ls, x, len(front) + gap, 0, True))
    return out


def _comment_edit_carry(edit, at, flat, is_cursor):
    """e_comment_edit_carry: where a place, counted in bytes from the first
    byte of its line (@at: where the edit is, counted the same way), stands
    after one edit."""
    _y, _x, deleted, inserted, front = edit
    if inserted > 0:
        if flat > at or (flat == at and (is_cursor or not front)):
            return flat + inserted
        return flat
    if flat >= at + deleted:
        return flat - deleted
    if flat > at:
        return at
    return flat


def _flat_in_line(rows, ls, y, x):
    """e_lines_flat_in_line: the offset of (y, x) from the line's first byte."""
    return x + sum(rows.str_len(r) for r in range(ls, y))


def _point_note(rows, p):
    """e_lines_point_note: a place as (line number, offset in the line); a
    place below the last row has the numbers after the last line."""
    line = flat = 0
    for y in range(min(p[0], rows.nlines)):
        if rows.hard(y):
            line += 1
            flat = 0
        else:
            flat += rows.str_len(y)
    if p[0] > rows.nlines:
        line += p[0] - rows.nlines
    return (line, p[1] if p[0] >= rows.nlines else flat + p[1])


def _point_place(st, lp):
    """e_lines_point_place: the row and column of (line, offset) in the rows
    as they are; an offset at the end of a row that goes on is the next
    row's first byte."""
    line, left = lp
    n = len(st.rows)
    y = seen = 0
    while y < n and seen < line:
        if st.rows[y].end == HARD:
            seen += 1
        y += 1
    if y >= n:
        return (n + (line - seen), left)
    while left >= len(st.rows[y].data) and st.rows[y].end != HARD and y < n - 1:
        left -= len(st.rows[y].data)
        y += 1
    return (y, min(left, len(st.rows[y].data)))


def _comment_carry_point(rows, plan, p, is_cursor):
    """e_comment_carry_point: a place on a line the command changes follows
    the marks put in or taken out before it, on whichever row of the line it
    is; any other stays on its line.  Returns (line, offset)."""
    marks, how, _indent, skip_blank, y0, y1 = plan
    lp = _point_note(rows, p)
    if not y0 <= p[0] <= y1 or p[0] >= rows.nlines:
        return lp
    ls = _line_first(rows, p[0])
    le = _line_last(rows, p[0])
    if how == ADD:
        if _line_blank(rows, ls) and skip_blank:
            return lp
    elif not _commented(rows, ls, le, marks):
        return lp
    line, flat = lp
    edits = _comment_edits(rows, plan, ls, le)
    pre = [_flat_in_line(rows, ls, edit[0], edit[1]) for edit in edits]
    for i, edit in enumerate(edits):
        at = pre[i] + sum(e[3] - e[2] for j, e in enumerate(edits[:i]) if pre[j] <= pre[i])
        flat = _comment_edit_carry(edit, at, flat, is_cursor)
    return (line, flat)


def _comment_carry(rows, plan, noted):
    """e_comment_place_carry: the cursor and the block on the text they were
    on, as (line, offset); a cursor on an end of the block is that end."""
    cursor = _comment_carry_point(rows, plan, noted["cursor"], True)
    begin = _comment_carry_point(rows, plan, noted["begin"], False)
    end = _comment_carry_point(rows, plan, noted["end"], False)
    if noted["had_block"]:
        if noted["cursor"] == noted["begin"]:
            cursor = begin
        elif noted["cursor"] == noted["end"]:
            cursor = end
    return {"cursor": cursor, "begin": begin, "end": end}


def _comment_place(st, noted, carried):
    """e_comment_place_put: put the cursor and the block where the carry
    says, in the rows the command left."""
    if noted["had_block"]:
        st.mb = _point_place(st, carried["begin"])
        st.me = _point_place(st, carried["end"])
        st.block_open = st.block_last_line = False
    st.y, st.x = _point_place(st, carried["cursor"])
    if 0 <= st.y < len(st.rows):
        st.x = model.utf8_glyph_floor(st.rows[st.y].data, st.x)
    st.fired.append("comment_cursor_stays")


# ---- unindent ---------------------------------------------------------------------------

def _unindent(st, action):
    if model._locked(st):
        _refuse_locked(st)
        return
    noted = _note(st)
    rows = Rows(st)
    places = {name: _point_note(rows, noted[name]) for name in ("cursor", "begin", "end")}
    line = places["cursor"][0]
    length = _line_length(st, line)
    newest = st.undo[-1] if st.undo else None
    st.fired.append("unindent_step")
    if block_marked(st) and places["begin"][0] != places["end"][0]:
        blocks.apply_action(st, model.Action("block_unindent"))
        _unindent_cursor_keep(st, places["cursor"], length)
        _unindent_step_places(st, noted, newest)
        return
    if length == 0:
        return
    blocks.apply_action(st, model.Action("block_line"))
    blocks.apply_action(st, model.Action("block_unindent"))
    _unindent_cursor_keep(st, places["cursor"], length)
    if not noted["had_block"] or places["begin"][0] <= line <= places["end"][0]:
        st.mb = st.me = (st.y, st.x)
    else:
        st.mb, st.me = _point_place(st, places["begin"]), _point_place(st, places["end"])
    st.block_open = st.block_last_line = False      # e_buffer_block_between and _set write the ends
    _unindent_step_places(st, noted, newest)


def _unindent_step_places(st, noted, newest):
    """As after every line command: Ctrl-U gives the cursor and the block back as they were before the key, the redo
    key as the key left them.  Nothing when the key made no step (@newest is still the last one)."""
    if not st.undo or st.undo[-1] is newest:
        return
    step = st.undo[-1]
    step.undo_cursor, step.redo_cursor = noted["cursor"], (st.y, st.x)
    step.undo_marks = (noted["begin"], noted["end"])
    step.after.mb, step.after.me = st.mb, st.me
    step.keeps_block = True


def _line_length(st, line):
    """The bytes of line @line of the text, its break not counted."""
    n = seen = 0
    for row in st.rows:
        if seen == line:
            n += len(row.data)
        if row.end == HARD:
            seen += 1
    return n


def _unindent_cursor_keep(st, place, length):
    """The cursor on the character it was on: it keeps its distance to the
    end of its line, which lost @length less what it has now."""
    line, flat = place
    y, x = _point_place(st, (line, max(0, flat - (length - _line_length(st, line)))))
    if y >= len(st.rows):           # a last row with no line break went with its last blank
        st.y, st.x = len(st.rows) - 1, len(st.rows[-1].data)
        return
    st.y, st.x = y, model.utf8_glyph_floor(st.rows[y].data, x)


def apply_action(st, action):
    """Run one line command on the state @st (a copy the caller owns)."""
    name = action.name
    if name == "comment_toggle":
        _comment(st, action, TOGGLE)
    elif name == "comment_add":
        _comment(st, action, ADD)
    elif name == "comment_remove":
        _comment(st, action, REMOVE)
    elif name == "move_line_up":
        _move(st, action, -1)
    elif name == "move_line_down":
        _move(st, action, 1)
    elif name == "duplicate_line":
        _duplicate(st, action, True)
    elif name == "duplicate_line_up":
        _duplicate(st, action, False)
    elif name == "unindent":
        _unindent(st, action)
