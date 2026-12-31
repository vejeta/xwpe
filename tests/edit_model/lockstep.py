#!/usr/bin/env python3
"""The model beside the editor, one key at a time.

A walk starts ``wpe`` on a seed file under one key style, draws an action,
asks the model what it does, sends its keys, and compares the editor's dump
with the model's prediction field by field: the rows, the cursor, the block
marks, the Shift anchor, the modes, the modified count, the undo depths,
the breakpoint rows, and after Save or an autosave the file itself.

Every difference is a disagreement, classed by where the model's prediction
came from (``model.classify``): ``editor`` when only the manual, the
compatibility chapter or the user's decision predicted the field,
``unspecified`` when the code or the design did.  A disagreement already
known (being fixed elsewhere, or an open question) carries its tag.  After a
disagreement the model takes the editor's state and the walk goes on, so
one difference does not hide the next.  Nothing is fixed here.

Run as a script::

    tests/.venv/bin/python tests/edit_model/lockstep.py --style old --seed 1 --steps 50
"""
import argparse
import json
import os
import random
import shutil
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
if os.path.dirname(HERE) not in sys.path:
    sys.path.insert(0, os.path.dirname(HERE))

from edit_model import keymap, keytable, model, option_row, selfcheck, walk  # noqa: E402
from edit_model.oracle import (ESC, ChannelMiscount, ChannelTimeout,  # noqa: E402
                               EditSession)
from edit_model.render import render_disk, screen_disagreements  # noqa: E402

FILENAME = "t.c"
# The terminal a session runs on unless the walk is given another (the
# EditSession default), and where the editor reads its keys in the text.
TERMINAL_SIZE = (80, 30)
CTX_EDIT = "edit"
DEFAULT_STEPS = 50
# A row this long (116 bytes) is four bytes short of the default width of
# 120, so the fifth character typed at its end wraps.
NEAR_WIDTH_ROW = option_row.NEAR_WIDTH_ROW
# A row exactly as wide as the default width: typing, Enter and Backspace at
# its end meet a full row and its line break.
FULL_WIDTH_ROW = "x" * 120
SEED = ("#include <stdio.h>\n"
        "int main(void)\n"
        "{\n"
        "    int a = 1;\n"
        "\tif (a) {\n"
        "\t\treturn 0;\n"
        "\t}\n"
        "}\n"
        + NEAR_WIDTH_ROW + "\n"
        + FULL_WIDTH_ROW + "\n"
        "café au lait\n"
        "   \n"
        "one-two three\n"
        "last line")
# What the walk of one key style (no row of the array) draws: the key loop's
# own edits and moves, the modes, Save, Undo and Redo.  Blocks and the rest
# are the array's walks (walk.WEIGHTS).
LEGACY_WEIGHTS = {
    "type": 24, "enter": 7, "tab": 4, "backspace": 9, "delete": 7,
    "delete_word": 3, "kill_to_eol": 2, "delete_line": 2,
    "left": 3, "right": 3, "up": 4, "down": 5, "home": 3, "end": 5,
    "file_start": 1, "file_end": 2, "page_up": 1, "page_down": 1,
    "window_top": 1, "window_bottom": 1, "word_left": 1, "word_right": 1,
    "shift_left": 1, "shift_right": 1, "shift_down": 1, "shift_end": 1,
    "file_end_primary": 1, "window_top_primary": 1,
    "insert_toggle": 1, "literal_toggle": 1,
    "undo": 6, "redo": 3, "save": 2,
}
# The keys of the programming layer that only the breakpoint prelude uses.
PRELUDE_ONLY = {"toggle_breakpoint": option_row.BREAKPOINT_KEYS}

CLASS_EDITOR = "editor"
CLASS_MODEL = "model"
CLASS_UNSPECIFIED = "unspecified"

# How the screen is compared: every this many steps.
SCREEN_EVERY = 10


class Disagreement(dict):
    """One field where the editor and the model differ after one action."""


# The manual's rule a move breaks when its key does nothing at all.
_MOVE_RULE = {model.F_CURSOR: "cursor_keys", model.F_ANCHOR: "cursor_keys",
              model.F_MARKS: "shift_marks"}


def _key_did_nothing(action, field, before, w):
    """A cursor key the manual names that left the cursor and the block
    where they were, where the model moved them: whatever the detail of the
    move, the manual alone says the key moves."""
    base = action.name[len("shift_"):] if action.name.startswith("shift_") else action.name
    if base not in model.MOVES or field not in _MOVE_RULE:
        return False
    if field == model.F_MARKS:
        return (w.mb, w.me) == (before.mb, before.me) and w.cursor == (before.y, before.x)
    return w.cursor == (before.y, before.x)


# No disagreement is excused by a name any more.  Every action is one step
# (Tab and Backspace with auto-indent, Ctrl-K I/U, Ctrl-O U/M/H and Change All
# included): a step count that differs is new.  Backspace with auto-indent
# takes a whole character: a byte it loses is new.  An action refused for
# memory changes nothing: a text that differs after a status row said so is
# new.


def expected_tag(action, field, before, pred, editor_w):
    """The known name of a disagreement, or None for a new one.  None are
    known now: where Ctrl-U and Ctrl-R leave the cursor is decided (the
    editor's way, model rule undo_cursor_behind_text), so every
    disagreement is new."""
    return None


def logical_offset(lines, y, x):
    """Where (y, x) falls in the text read as one string."""
    return sum(len(data) + (1 if end == "H" else 0) for end, data in lines[:y]) + x


def records_disagree(before, after, records):
    """Laid over the text before the action, do the records the editor says it
    made give the text the model computes?  The records name rows, not bytes,
    so the check is on rows: the rows they add and take out balance the rows
    that came and went, and no row they do not name differs between the text
    before and after (above the first span, below the last).  Return what
    does not agree, or None.  A record that lies would be believed by every
    Undo and Redo rule written from it."""
    lines = [(kind, nums) for kind, nums in records if kind == "R"]
    if not lines:
        return None
    rows_before = [(r.end, r.data) for r in before.rows]
    rows_after = [(r.end, r.data) for r in after.rows]
    delta = sum(nums[2] - nums[1] for _kind, nums in lines)
    if delta != len(rows_after) - len(rows_before):
        return "rows %+d by the records, %+d by the text" % (
            delta, len(rows_after) - len(rows_before))
    if len(lines) == 1:
        # one record: the rows around its span are the rows before the action,
        # the rows in it are the new ones, taken from the text the model made
        span, n_old, n_new = lines[0][1][:3]
        if (rows_before[:span] == rows_after[:span]
                and rows_before[span + n_old:] == rows_after[span + n_new:]):
            return None
        return "one record, rows %d: %d out, %d in, does not fit the text" % (span, n_old, n_new)
    top = min(nums[0] for _kind, nums in lines)
    least = min(len(rows_before), len(rows_after))
    # A row that equals its neighbour makes the changed rows ambiguous: look
    # at the text from the top first and from the bottom first, and accept the
    # records when either way of reading it puts the change inside their rows.
    p = 0
    while p < least and rows_before[p] == rows_after[p]:
        p += 1
    q2 = 0
    while q2 < least and rows_before[-1 - q2] == rows_after[-1 - q2]:
        q2 += 1
    p2 = 0
    while p2 < least - q2 and rows_before[p2] == rows_after[p2]:
        p2 += 1
    # The spans of several records are each in the rows the record before it
    # left, so they cannot be laid on the text together: only the first row
    # that changed is held against the highest span.
    if p >= top or p2 >= top:
        return None
    return "row %d differs, above the first span %d of the records %r" % (p, top, lines)


def check_typed_bytes_kept(before, action, w):
    """The manual's promise for typing in insert mode, checked on the
    editor's dumps alone: the text after the key is the text before it
    with the typed bytes at the cursor.  A wrap may move bytes between
    rows but never drop one.  [(field, wanted, got)]."""
    if action.name != "type" or not (before.ins & model.INS_INSERT) \
            or before.ins == model.INS_READONLY:
        return []
    if before.options.selection and before.mb != before.me:
        return []          # the typed bytes replace the selection (sel_typing_replaces)
    old = render_disk(before.lines())
    off = logical_offset(before.lines(), before.y, before.x)
    want = old[:off] + action.arg + old[off:]
    got = render_disk(list(w.lines))
    if got != want:
        return [(FIELD_TYPED_KEPT, _around(want, off), _around(got, off))]
    return []


FIELD_TYPED_KEPT = "typed-kept"
AROUND = 30


def _around(text, off):
    return text[max(0, off - AROUND):off + AROUND]


FIELD_UTF8 = "utf8-valid"
FIELD_INSIDE = "inside"
FIELD_ROW_WIDTH = "row-width"

# What the editor's pos= field says (we_testdump.c): -1 when every position
# is a place, else the index of the first one that is not.
POS_NONE = -1
POS_NAMES = ("the cursor", "the block's begin", "the block's end",
             "the find mark's start", "the find mark's end", "the anchor",
             "the pending auto-indent")
# The lines the editor traces when a position was not a place and was put
# right (we_edit.c, we_buffer.c): the defence counts, it does not excuse.
POSITION_TRACES = ("position off a glyph", "position inside")


def position_trace_lines(trace):
    """The lines of one key's trace that say a position was not a place."""
    return [t for t in trace if any(p in t for p in POSITION_TRACES)]


def _same_place(lines, p, q):
    """Do @p and @q, rows and columns of @lines, name one byte of the text?  They do when they are the same, and when one
    is the end of a wrapped row and the other the start of the next."""
    if tuple(p) == tuple(q):
        return True
    (y, x), (y1, x1) = sorted((tuple(p), tuple(q)))
    return (0 <= y and y1 == y + 1 < len(lines) and x1 == 0 and lines[y][0] == "S"
            and x == len(lines[y][1]))


def compare(pred, d, session, action, check_screen, filename=FILENAME):
    """[(field, model's value, editor's value)] for one action; the fields
    the action says it does not predict are left out."""
    w = d.win
    out = []

    def differ(field, mine, theirs):
        if field in pred.resync_fields:
            return
        if mine != theirs:
            out.append((field, mine, theirs))

    differ(model.F_TEXT, pred.lines(), list(w.lines))
    differ(model.F_CURSOR, (pred.y, pred.x), w.cursor)
    if _same_place(w.lines, pred.mb, w.mb) and _same_place(w.lines, pred.me, w.me):
        pred.mb, pred.me = w.mb, w.me       # which of the two rows a mark is on at a wrap is no difference
    for n, there in enumerate(tuple(p[::-1]) for p in w.pt[:len(pred.pt)]):
        if pred.pt[n][0] >= 0 and _same_place(w.lines, pred.pt[n], there):
            pred.pt[n] = there              # nor for a marker
    differ(model.F_MARKS, (pred.mb, pred.me), (w.mb, w.me))
    # the anchor is the cursor after the key: where the model leaves the cursor to the editor, it is that cursor
    differ(model.F_ANCHOR, w.cursor if model.F_CURSOR in pred.resync_fields else pred.ks, w.ks)
    differ(model.F_MODE, (pred.ins, pred.flg), (w.ins, w.flg))
    if pred.save_known:
        differ(model.F_SAVE, pred.save, w.save)
    differ(model.F_STEPS, (pred.ud, pred.rd), (w.ud, w.rd))
    differ(model.F_EOL, pred.eol, w.eol)
    # the breakpoints are a set of rows: the editor keeps them in the order
    # they were set or given back, which says nothing about where they are
    differ(model.F_BREAKPOINTS, pred.brp_rows(), sorted(w.brp))
    differ(model.F_CLIP, list(pred.clip), model.clipboard_rows(d.windows.get(0)))
    differ(model.F_MARKERS, list(pred.pt), [model._dump_marker(p) for p in w.pt])
    differ(model.F_FIND, pred.fm, w.fm)
    if pred.save_known:         # Undo and Redo add the replayed characters to the count
        differ(model.F_AUTOSAVE, pred.autosaved, bool(d.autosaved))
    if d.autosaved and pred.autosaved:
        differ(model.F_AUTOSAVE, pred.asv, session.disk(filename + ".ASV"))
    if action.name == "save":
        differ(model.F_DISK, pred.disk, session.disk())
    if check_screen:
        bad = screen_disagreements(w.lines, w.view, pred.options.tabn, session.display(),
                                   pred.options.endmark)
        if bad:
            out.append(("screen", "the dump's rows", bad[:2]))
    return out


def status_row(display):
    """The words on the status row, the last row of the screen."""
    return display[-1].strip() if display else ""


def status_disagreements(pred, status, previous):
    """The status row against the model: a refusal says so, and a status row
    that says the text is unchanged after a key the model did not refuse is a
    finding too (unless the previous key left it there, which the next key
    that redraws the row clears).  [(field, wanted, got)]."""
    if pred.status is not None:
        if pred.status not in status:
            return [(model.F_STATUS, pred.status, status)]
        return []
    if previous is None and model.STATUS_READ_ONLY in status:
        return [(model.F_STATUS, "no refusal said", status)]
    if previous is None and model.STATUS_NOMEM in status:
        return [(model.F_STATUS, "no refusal said", status)]
    return []


def screenless_disagreements(pred, ctx, says):
    """What the editor's dump alone says of the box and the status row, for a
    session with no text screen: whether a box is open after the action
    (@ctx is where the editor reads its next key: anything but ``edit`` is a
    box, a menu or a prefix) against the box the model predicts, and whether
    the editor said a status line (@says of them) against the status the
    model predicts.  The words are the screen's; the dump says only that a
    box was opened and how many lines were said.  [(field, wanted, got)]."""
    out = []
    opened = ctx != CTX_EDIT
    if (pred.box is not None) != opened:
        out.append((model.F_BOX, pred.box, ctx))
    if pred.status is not None and says == 0:
        out.append((model.F_STATUS, pred.status, "no status line said"))
    return out


# The keys that may leave a wrapped line on other rows than the file reader makes of it.  None: the settle at the end of
# the key (e_buffer_key_settle) fills them for all, and a key that does not come through there fails the walk.
ROWS_NOT_SETTLED_YET = ()
FIELD_READER_ROWS = "reader_rows"


def same_place_on_other_rows(found, pred, w):
    """Is the difference @found, of the cursor, the block or the markers, one of the rows only: every place on the same
    byte of the text, which the two have wrapped elsewhere?"""
    field, mine, theirs = found
    if field == model.F_BREAKPOINTS:        # one is on the first row of its line
        starts = [[first for first, _last, _rows in model.line_layouts(rows)]
                  for rows in (pred.rows, [model.Row(data, end, 0) for end, data in w.lines])]
        return ([starts[0].index(y) for y in mine if y in starts[0]] ==
                [starts[1].index(y) for y in theirs if y in starts[1]] and len(mine) == len(theirs))
    if field in (model.F_CURSOR, model.F_ANCHOR):
        mine, theirs = [mine], [theirs]
    elif field not in (model.F_MARKS, model.F_MARKERS):
        return False
    rows = pred.lines()
    return all(tuple(a) == tuple(b) or (a[0] >= 0 and b[0] >= 0
                                        and logical_offset(rows, *a) == logical_offset(list(w.lines), *b))
               for a, b in zip(mine, theirs))


def rows_the_reader_does_not_make(before, w, seen):
    """The wrapped lines of the editor's window @w that the file reader would put on other rows, from their bytes alone
    and not from the model's prediction: [(the reader's rows, the editor's)].  A line that stood so before the key, or
    earlier in the walk (@seen, an Undo brings it back), is not the key's."""
    now = [model.Row(data, end, 0) for end, data in w.lines]
    old, left_before, out = set(), set(), []
    for _first, _last, layout in model.line_layouts(before.rows):
        old.add(layout)
        want = model.reader_layout(layout, w.mx, before.options.tabn)
        if want != layout:      # its rows from the first that is not the reader's on: an earlier key left them so
            same = next((k for k, (a, b) in enumerate(zip(want, layout)) if a != b), 0)
            left_before.update(layout[same:])
    for _first, _last, layout in model.line_layouts(now):
        if len(layout) < 2 or layout in old or layout in seen:
            continue
        want = model.reader_layout(layout, w.mx, before.options.tabn)
        if want != layout:
            seen.add(layout)
            first_other = next((b for a, b in zip(want, layout) if a != b), layout[-1])
            if first_other in left_before:
                continue        # the key changed the line further down; that row stood so already
            out.append(([list(r) for r in want], [list(r) for r in layout]))
    return out


def model_free_checks(before, w,seed_stray=frozenset(), clip=None, written=()):
    """What the editor's own dumps alone can say about one step, with no
    model: the cursor and the marks inside the text, and the soft rule that
    text which was valid UTF-8 stays valid, in the text, in the clipboard
    (@clip, the clipboard window's rows after the key) and in a file the key
    wrote (@written: (what, bytes) of a Save or an autosave); the stray
    bytes of the file's own text, @seed_stray, are not a broken character.
    An Undo or a Redo is a step like any other here.  [(field, wanted,
    got)]."""
    out = []
    inside = selfcheck.check_inside(w)
    for cls, detail in inside:
        out.append((FIELD_INSIDE, "inside the text", detail))
    seen_by_model = any(cls in ("cursor", "marks") + tuple(selfcheck.POS_CLASSES.values())
                        for cls, _detail in inside)
    if w.pos != POS_NONE and not seen_by_model:
        # the editor's own check names a position the dump's rows do not
        # show wrong by themselves (the find mark, the anchor)
        out.append((FIELD_INSIDE, "inside the text",
                    "the editor's own check: %s is not a place" % POS_NAMES[w.pos]))
    for cls, detail in selfcheck.check_utf8_stays_valid(before.lines(), list(w.lines),
                                                        seed_stray):
        out.append((FIELD_UTF8, "valid UTF-8", detail))
    if clip is not None:
        for cls, detail in selfcheck.check_clipboard_utf8(before.clip, clip, seed_stray):
            out.append((FIELD_UTF8, "valid UTF-8", detail))
    for what, data in written:
        if data is not None:
            for cls, detail in selfcheck.check_saved_utf8(what, before.lines(), data,
                                                          seed_stray):
                out.append((FIELD_UTF8, "valid UTF-8", detail))
    for cls, detail in selfcheck.check_rows_fit(w):
        out.append((FIELD_ROW_WIDTH, "rows within Max. Columns", detail))
    return out


class Walk:
    """One seeded lockstep walk: under one key style, or on one row of the
    option array (``row``), which fixes the options, the file and the
    prelude that brings the session to the row's state."""

    def __init__(self, base, style, seed, n_steps=DEFAULT_STEPS, seed_text=SEED,
                 binary=None, row=None, weights=None, coverage=None,
                 session_factory=None, size=TERMINAL_SIZE):
        self.base = base
        # (columns, rows) of the terminal; the twins' comparison gives the
        # grid whose window is the graphical window's size
        self.size = size
        self.start_view = None
        # None: the terminal (an EditSession on a pty in a folder of its
        # own).  A function of the walk that returns an open session of the
        # same interface: the graphical twins (gui_session.GuiEditSession).
        self.session_factory = session_factory
        self.row = row
        self.style = row.style if row is not None else style
        self.seed = seed
        self.n_steps = n_steps
        self.seed_text = row.seed_text if row is not None else seed_text
        self.filename = row.filename if row is not None else FILENAME
        seed_bytes = self.seed_text
        if isinstance(seed_bytes, str):
            seed_bytes = seed_bytes.encode("utf-8")
        self.seed_stray = selfcheck.stray_bytes(seed_bytes)
        self.binary = binary
        if row is None:
            # the walk of one key style keeps the draws it had before the
            # array: the same seed is the same walk
            self.rng = random.Random("%s-%d" % (self.style, seed))
            weights = weights or LEGACY_WEIGHTS
        else:
            self.rng = random.Random("%s-%s-%d" % (row.name, self.style, seed))
        # a style draws only what it has keys for
        weights = {k: v for k, v in (weights or walk.WEIGHTS).items()
                   if keymap.available(self.style, k)}
        self.drawer = walk.Drawer(self.rng, weights)
        self.key_rng = random.Random("keys-%s-%d" % (row.name if row is not None else self.style, seed))
        self.key_choices = {}       # action -> the other keys the editor's table has for it (second_key)
        self.coverage = coverage if coverage is not None else walk.Coverage()
        self.levels = row.levels() if row is not None else {}
        self.disagreements = []
        # (step, action, trace line): a position the editor found off a glyph
        # and put right; counted by action, and 0 once every writer is the owner
        self.position_traces = []
        # (step, action, the reader's rows, the editor's): a line a key left wrapped otherwise than the file reader does
        self.not_as_the_reader = []
        self.other_rows = set()
        self.reader_rule_wrong = []     # the lines of the walk's last text a real opening puts on other rows
        self.filled_more = 0        # steps where the editor filled a row an earlier key had left short
        self.lost = []
        self.history = []
        self.steps_run = 0
        self.state = None
        self.key_name = None
        self.prev_status = None
        # the levels the session had when its prelude was done; None until
        # then (a row whose prelude broke off never got there)
        self.start_observed = None
        self.start_mismatch = None

    def keys_of(self, name, arg, locked=False):
        if name == "toggle_breakpoint" and self.style == keymap.STYLE_MODERN:
            return list(option_row.BREAKPOINT_KEYS_MODERN)
        if name in PRELUDE_ONLY:
            return list(PRELUDE_ONLY[name])
        if name == "goto_line":     # the number typed into the box follows whichever key opened it
            keys = keymap.keys_for(self.style, name, arg, locked)
            return (self.second_key(name, keys[:1]) or keys[:1]) + keys[1:]
        return self.second_key(name) or keymap.keys_for(self.style, name, arg, locked)

    def second_key(self, name, first=None):
        """Another key the editor's table has for the action @name, half of the times one of them is there, else None.
        The draw is not the drawer's, so a seed gives the same actions as before these keys; which key was pressed
        stands in the history."""
        if self.row is None or self.session_factory is not None or not os.access(keytable.TOOL, os.X_OK):
            # the walks of one key style and the graphical twins press the keys they always did, and so does every walk
            # where the table's tool is not built (the tests of an installed package)
            return None
        if name not in self.key_choices:
            if first is None and name in keytable.ACTIONS_WALKED:
                first = keymap.keys_for(self.style, name)
            self.key_choices[name] = [k for k in keytable.keys_of(self.style, name) if k != first] if first else []
        choices = self.key_choices[name]
        if not choices or self.key_rng.random() < 0.5:
            return None
        return list(self.key_rng.choice(choices))

    def run(self):
        rc = self.row.xwperc() if self.row is not None else keymap.xwperc_for(self.style)
        mode = self.row.file_mode if self.row is not None else None
        wd = None if self.session_factory else tempfile.mkdtemp(dir=self.base)
        try:
            with self.open_session(wd, rc, mode) as s:
                self.start_view = s.last.win.view
                st = model.state_from_window(s.last.win, model.Options.from_xwperc(rc),
                                             clip=s.last.windows.get(0))
                self.state = st
                prelude = self.row.prelude() if self.row is not None else []
                i = 0
                for name, arg in prelude:
                    if not self.step(s, self.state, i, (name, arg)):
                        return self
                    i += 1
                if self.row is not None:
                    self.check_row_start(s)
                for _ in range(self.n_steps):
                    if not self.step(s, self.state, i):
                        break
                    i += 1
            if self.row is not None and self.session_factory is None:
                self.open_the_text_again(rc)
        finally:
            if wd is not None:
                shutil.rmtree(wd, ignore_errors=True)
        return self

    def open_the_text_again(self, rc):
        """The steps are held against the reader's rule as the model has it (model.reader_layout); here the rule is held
        against the reader: the text the walk ended with, written to a file and opened by the editor."""
        text = b"".join(r.data + (b"\n" if r.end == model.HARD else b"") for r in self.state.rows)
        if b"\r" in text or not text:
            return              # the reader would take the bytes for line breaks of another style
        wd = tempfile.mkdtemp(dir=self.base)
        try:
            with EditSession(wd, text, filename=self.filename, xwperc=rc, binary=self.binary) as s:
                w = s.last.win
                now = [model.Row(data, end, 0) for end, data in w.lines]
                self.reader_rule_wrong = [layout for _a, _b, layout in model.line_layouts(now)
                                          if model.reader_layout(layout, w.mx,
                                                                 model.Options.from_xwperc(rc).tabn) != layout]
        finally:
            shutil.rmtree(wd, ignore_errors=True)

    def open_session(self, wd, rc, mode):
        """The session this walk runs on: the factory's, or a terminal's."""
        if self.session_factory:
            return self.session_factory(self)
        cols, rows = self.size
        return EditSession(wd, self.seed_text, filename=self.filename, xwperc=rc,
                           binary=self.binary, file_mode=mode, cols=cols, rows=rows)

    def is_file_window(self, w):
        """Is @w the window of the file the row edits?  The editor names a
        window as it was given the file (a terminal row gives the bare name,
        a graphical row the path), so the file's own name decides."""
        return w is not None and os.path.basename(w.name) == self.filename

    def check_row_start(self, s):
        """Read the levels the session really has now that the prelude is done
        (from the editor's dump and screen) and keep what differs from the
        row's labels: a row that did not get its label tests another state
        than the array says it does."""
        d = s.last
        if d.win is None:
            self.start_mismatch = [("window", "the file's window", d.ctx)]
            return
        self.start_observed = option_row.observed_levels(d.win, d.windows.get(0), s.display())
        self.start_mismatch = option_row.start_mismatches(
            self.row, self.start_observed, getattr(s, "has_screen", True))

    def step(self, s, st, i, forced=None):
        name, arg = forced if forced is not None else self.drawer.next(st)
        action = model.Action(keymap.model_action(name) if name not in PRELUDE_ONLY
                              else "toggle_breakpoint", arg)
        keys = self.keys_of(name, arg, st.ins == model.INS_READONLY)
        st.view = s.last.win.view
        pred = model.apply(st, action)
        self.history.append(name if arg is None else "%s %r" % (name, arg))
        if (keys[:1] if name == "goto_line" else keys) in self.key_choices.get(name, ()):
            self.history[-1] += " by %r" % "".join(keys)
        self.coverage.add(name, self.levels)
        try:
            d = s.send(keys)
        except (ChannelTimeout, ChannelMiscount) as e:
            self.lose(i, name, str(e), st, s)
            return False
        self.steps_run += 1
        for line in position_trace_lines(s.trace_since_last()):
            self.position_traces.append((i, name, line))
        box = None
        screen = getattr(s, "has_screen", True)
        status = status_row(s.display())
        opened_ctx, says = d.ctx, getattr(s, "says", 0)
        if d.ctx != "edit" or not self.is_file_window(d.win):
            box = box_over_file_text(s.display())
            ctx = d.ctx
            d = self.back_to_text(s)
            if d is None:
                self.lose(i, name, "ctx=%s after the action: %s" % (ctx, box), st, s)
                return False
        if screen and pred.box != _box_named(box, pred.box):
            self.note(i, action, model.F_BOX, pred.box, box, st, pred, d.win)
        found = check_typed_bytes_kept(st, action, d.win)
        found += compare(pred, d, s, action, screen and i % SCREEN_EVERY == 0,
                         self.filename)
        found += model_free_checks(st, d.win, self.seed_stray,
                                   model.clipboard_rows(d.windows.get(0)),
                                   self.written_files(s, action, d))
        other = rows_the_reader_does_not_make(st, d.win, self.other_rows)
        self.not_as_the_reader.extend((i, action.name, want, rows) for want, rows in other)
        if not other and model.only_the_wrap_differs(st, pred, d.win, action.name):
            # no line the key made stands otherwise than the reader has it: the editor filled a row that an earlier
            # key had left short, and the model leaves such a line alone.  What stands on the text is still compared
            wrap_only = [x for x in found if x[0] == model.F_TEXT]
            found = [x for x in found if x[0] != model.F_TEXT
                     and not (wrap_only and same_place_on_other_rows(x, pred, d.win))]
            if wrap_only:
                self.filled_more += 1
                pred.resync_fields.update((model.F_TEXT, model.F_CURSOR, model.F_MARKS, model.F_MARKERS))
        if screen:
            found += status_disagreements(pred, status, self.prev_status)
            self.prev_status = pred.status
        else:
            found += screenless_disagreements(pred, opened_ctx, says)
        for field, mine, theirs in found:
            self.note(i, action, field, mine, theirs, st, pred, d.win)
        here = [x["field"] for x in self.disagreements if x["step"] == i]
        if pred.resync_fields or here:
            base = action.name.replace("shift_", "")
            wrap = model.only_the_wrap_differs(st, pred, d.win, action.name)
            rebase = not wrap and (model.F_TEXT in pred.resync_fields or model.F_TEXT in here
                                   or model.F_STEPS in here)
            known = set(pred.brp)
            model.resync(pred, d.win, vertical=base in model.VERTICAL_MOVES,
                         clip=d.windows.get(0), rebase_steps=rebase)
            if wrap and model.F_TEXT in here + sorted(pred.resync_fields):
                model.take_the_wrap(st, pred, action.name, known)
        if (action.name not in ("undo", "redo") and pred.undo and d.win is not None
                and pred.undo[-1] is not (st.undo[-1] if st.undo else None)):
            # how the editor cut the action in records: the newest step of its list
            pred.undo[-1].pieces = list(d.win.recs_ud)
            wrong = records_disagree(st, pred, d.win.recs_ud) if not here else None
            if wrong:
                self.lose(i, name, "the record is wrong: " + wrong, st, s)
                return False
        if (action.name == "undo" and pred.redo and d.win is not None and not here
                and pred.redo[-1] is not (st.redo[-1] if st.redo else None)):
            # what the Redo will replay: the record the Undo pushed, as it stands now
            pred.redo[-1].redo_pieces = list(d.win.recs_rd)
        self.state = pred
        return True

    def written_files(self, s, action, d):
        """[(what, bytes)] of the files this key made the editor write: the
        file a Save wrote, the .ASV an autosave wrote."""
        out = []
        if action.name == "save":
            out.append(("Save", s.disk()))
        if d.autosaved:
            out.append(("autosave", s.disk(self.filename + ".ASV")))
        return out

    def lose(self, i, name, message, st, s):
        """Record that the editor stopped answering at step @i.  No crash is
        known: every loss is the walk's to report as new."""
        self.lost.append((i, name, message))

    def new_losses(self):
        """The losses no known bug explains: all of them, since none is
        known."""
        return list(self.lost)

    def back_to_text(self, s):
        """Esc until the editor reads keys in the file's window again; the
        dump of that moment, or None."""
        for _ in range(LEAVE_ESC_MAX):
            d = s.send([ESC])
            if d.ctx == "edit" and self.is_file_window(d.win):
                return d
        return None

    def note(self, i, action, field, mine, theirs, before, pred, w):
        if field == "screen":
            cls, rules = CLASS_EDITOR, []
        elif field == FIELD_TYPED_KEPT:
            cls, rules = CLASS_EDITOR, [model.RULES["type_insert"]]
        elif field == FIELD_INSIDE:
            cls, rules = CLASS_EDITOR, [model.RULES["position_on_glyph"]]
        elif field == FIELD_UTF8:
            cls, rules = CLASS_UNSPECIFIED, []
        elif field == FIELD_ROW_WIDTH:
            cls, rules = CLASS_EDITOR, [model.RULES["wrap_at_max_columns"]]
        elif field == "context":
            cls, rules = model.classify(pred.fired, model.F_TEXT)
        elif _key_did_nothing(action, field, before, w):
            cls, rules = CLASS_EDITOR, [model.RULES[_MOVE_RULE[field]]]
        else:
            cls, rules = model.classify(pred.fired, field)
        self.disagreements.append(Disagreement(
            style=self.style, seed=self.seed, step=i, action=repr(action),
            field=field, model=mine, editor=theirs, cls=cls,
            rules=["%s (%s, %s)" % (r.name, r.source, r.ref) for r in rules],
            expected=expected_tag(action, field, before, pred, w),
            cursor_before=(before.y, before.x),
            row=self.row.name if self.row is not None else "-",
            keys=list(self.history[-8:])))

    def result(self):
        """The walk as plain data, for a run's report file."""
        return {"row": self.row.name if self.row is not None else "-",
                "levels": self.levels,
                "start": {"checked": self.start_mismatch is not None,
                          "mismatch": _jsonable(self.start_mismatch or []),
                          "observed": _jsonable(self.start_observed or {})},
                "style": self.style, "seed": self.seed, "steps": self.steps_run,
                "lost": [list(x) for x in self.lost],
                "position_traces": [list(x) for x in self.position_traces],
                "not_as_the_reader": [_jsonable(list(x)) for x in self.not_as_the_reader],
                "disagreements": [dict((k, _jsonable(v)) for k, v in x.items())
                                  for x in self.disagreements]}


def _jsonable(v):
    if isinstance(v, bytes):
        return v.decode("latin-1")
    if isinstance(v, (list, tuple)):
        return [_jsonable(x) for x in v]
    if isinstance(v, dict):
        return dict((str(k), _jsonable(x)) for k, x in v.items())
    if isinstance(v, (int, float, str, bool)) or v is None:
        return v
    return repr(v)


def summarize(walks):
    """The disagreements of some walks, grouped by class, action and field,
    with the first example of each, as text."""
    groups = {}
    for w in walks:
        for x in w.disagreements:
            act = x["action"].split("(")[0]
            groups.setdefault((x["cls"], act, x["field"], x["expected"]), []).append(x)
    out = []
    for key in sorted(groups, key=lambda k: (k[0], k[1], k[2], str(k[3]))):
        xs = groups[key]
        first = xs[0]
        cls, act, field, exp = key
        out.append("%-11s %-16s %-11s x%-3d %s" % (cls, act, field, len(xs),
                                                  ("expected: " + exp) if exp else "NEW"))
        out.append("    model  %s" % _short(first["model"]))
        out.append("    editor %s" % _short(first["editor"]))
        out.append("    keys   %s  (cursor before %s; row %s %s seed %d step %d)"
                   % (" ; ".join(first["keys"]), first["cursor_before"],
                      first.get("row", "-"), first["style"], first["seed"], first["step"]))
        if first["rules"]:
            out.append("    rules  %s" % "; ".join(first["rules"]))
    for w in walks:
        for lost in w.lost:
            out.append("LOST %s seed %d step %d %s: %s" % ((w.style, w.seed) + lost))
    return "\n".join(out)


def summarize_position_traces(walks):
    """The position lines the editor traced over some walks, counted by the
    action that left the position off a glyph, as text: the number of a pass
    that has not yet made every writer the owner, 0 for the one that has."""
    by_action = {}
    for w in walks:
        for _step, name, line in w.position_traces:
            key = (name, line.split(" y=")[0])
            by_action[key] = by_action.get(key, 0) + 1
    total = sum(by_action.values())
    out = ["position trace lines: %d" % total]
    for (name, what), n in sorted(by_action.items()):
        out.append("    %-16s %-32s x%d" % (name, what, n))
    return "\n".join(out)


def summary_counts(walks):
    """{class: n} over the disagreements of @walks that are not expected,
    and {tag: n} of the expected ones, for a report's header."""
    new, known = {}, {}
    for w in walks:
        for x in w.disagreements:
            if x["expected"]:
                known[x["expected"]] = known.get(x["expected"], 0) + 1
            else:
                new[x["cls"]] = new.get(x["cls"], 0) + 1
    return new, known


def box_over_file_text(disp):
    """The words of the box drawn over the file's window: the rows inside
    the first frame that starts below the window's own top border, joined
    (the terminal draws frames with the line-drawing set, which the screen
    reads as ``lqq...k`` and ``mqq...j``)."""
    top = None
    for y in range(BOX_SEARCH_FROM, len(disp) - 1):
        c0 = disp[y].find(BOX_TOP, 1)
        if c0 > 0:
            c1 = disp[y].find("k", c0)
            top = (y, c0, c1)
            break
    if top is None:
        return ""
    y0, c0, c1 = top
    words = [disp[y0][c0:c1].strip("lqk ✕")]
    for y in range(y0 + 1, len(disp) - 1):
        if disp[y][c0:c0 + len(BOX_BOTTOM)] == BOX_BOTTOM:
            break
        words.append(disp[y][c0 + 1:c1].strip())
    return " ".join(w for w in words if w)[:160]


def _box_named(box, want):
    """@want when the box shown names it, else what was shown (None: no box)."""
    if box is not None and want is not None and want in box:
        return want
    return box


# A box's frame as the screen reads it, and the first row below the
# window's own top border.
BOX_TOP = "lqq"
BOX_BOTTOM = "mqq"
BOX_SEARCH_FROM = 2
LEAVE_ESC_MAX = 4


def _short(v, limit=150):
    text = repr(v)
    return text if len(text) <= limit else text[:limit] + "..."


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--style", action="append", choices=keymap.STYLES, default=None)
    ap.add_argument("--seed", type=int, action="append", default=None)
    ap.add_argument("--steps", type=int, default=DEFAULT_STEPS)
    ap.add_argument("--row", action="append", default=None,
                    help="a row of option_rows.tsv by name; with it --style is ignored")
    ap.add_argument("--tmp", default=None,
                    help="where the sessions live; they are removed when the run ends")
    ap.add_argument("--coverage-out", default=None,
                    help="write the coverage of the run as JSON to this path")
    args = ap.parse_args(argv)
    from edit_model import covering
    cov = walk.Coverage()
    walks = []
    with tempfile.TemporaryDirectory(dir=args.tmp) as base:
        if args.row:
            table = dict((r.name, r) for r in covering.load())
            for name in args.row:
                for seed in args.seed or [1]:
                    walks.append(Walk(base, None, seed, args.steps, row=table[name],
                                      coverage=cov).run())
        else:
            for style in args.style or list(keymap.STYLES):
                for seed in args.seed or [1]:
                    walks.append(Walk(base, style, seed, args.steps, coverage=cov).run())
    print(summarize(walks))
    print(summarize_position_traces(walks))
    print("steps %d, disagreements %d" % (sum(w.steps_run for w in walks),
                                          sum(len(w.disagreements) for w in walks)))
    if args.coverage_out:
        with open(args.coverage_out, "w", encoding="utf-8") as fh:
            json.dump(cov.to_json(), fh)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
