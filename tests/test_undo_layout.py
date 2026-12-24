"""Ctrl-U gives the lines back as they were, where they wrapped included.

A line wider than Max. Columns is several rows of the buffer.  A change near
the right margin moves text between the rows (a key that makes a row too
wide sends its tail down; Delete pulls the next row up), so undoing the
change must put back the rows of before, not only the bytes, or the next
Ctrl-U finds its text somewhere else.  Each row drives the editor through
the state channel (tests/edit_model/oracle.py) and compares what Ctrl-U and
Ctrl-R give back with the state the editor reported before and after the
key.

Every row asserts what the editor should do.
"""
import random

import pytest

pytest.importorskip("pyte")

from edit_model.oracle import (BACKSPACE, CTRL_HOME, DELETE, DOWN, END, ESC, HOME,  # noqa: E402
                               INSERT, RIGHT, SHIFT_DOWN, UP, EditSession, alt, ctrl)

CTRL_U = ctrl("u")                  # Undo
CTRL_R = ctrl("r")                  # Redo
CTRL_K = ctrl("k")                  # the block prefix
CTRL_Y = ctrl("y")                  # delete the line
CTRL_G = ctrl("g")                  # the debugger prefix; Ctrl-G B toggles a breakpoint
CTRL_SLASH = "\x1f"                 # Ctrl-/ : comment the line
DEFAULT_MAXCOL = 120
RC_FORMAT = "[General]\nMaxColumn : %d\n"
SEARCH, REPLACEMENT = "b", "QQ"      # the replace action: every b becomes QQ

# The keys of every action, one user step each.  A name here is also a word
# of a recorded case, so a red row stays replayable.
OPS = {
    "type": ["x"],
    "wide": ["é"],
    "backspace": [BACKSPACE],
    "delete": [DELETE],
    "enter": ["\r"],
    "tab": ["\t"],
    "ctrl_y": [CTRL_Y],
    "delete_word": [ctrl("t")],     # Ctrl-T: the word to the right of the cursor goes
    "overwrite": [INSERT, "x", INSERT],
    "comment": [CTRL_SLASH],
    "indent": [SHIFT_DOWN, CTRL_K, "i"],
    "unindent": [SHIFT_DOWN, CTRL_K, "u"],
    "replace": ([alt("s"), "r"] + list(SEARCH) + [alt("n")] + list(REPLACEMENT)
                + [alt("p"), alt("g"), alt("a")]),          # leaves the "Replaced N" box open
}
OP_NAMES = sorted(OPS)

# The block actions (the 'c', 'v' and 'd' records), run apart from the rest: a
# block is marked at the cursor, the cursor moves, and the block is copied,
# moved or deleted.  Their rows decide whether those records name rows that an
# earlier undo can move.
BLOCK_OPS = {
    "block_copy": [CTRL_K, "b", RIGHT, RIGHT, RIGHT, CTRL_K, "k", END, CTRL_K, "c"],
    "block_move": [CTRL_K, "b", RIGHT, RIGHT, RIGHT, CTRL_K, "k", DOWN, END, CTRL_K, "v"],
    "block_delete": [CTRL_K, "b", RIGHT, RIGHT, RIGHT, RIGHT, RIGHT, CTRL_K, "k", CTRL_K, "y"],
    "block_delete_rows": [CTRL_K, "b", DOWN, RIGHT, CTRL_K, "k", CTRL_K, "y"],
}
BLOCK_OP_NAMES = sorted(BLOCK_OPS)
COLUMN_HOME, COLUMN_END = "home", "end"


def seed_text(kind, m):
    """The text of a seed that sits on the margin @m: a short line above and
    below, and in the middle one line of the shape @kind names.  Every seed
    has a few b, for the replace action."""
    if kind == "margin":            # a full row with no blank in it
        mid = "a" * m + "bbbb"
    elif kind == "words":           # a full row of words, wrapped by the reader
        mid = " ".join("w%03d" % i for i in range(m // 5 + 6))
    elif kind == "three":           # rows [3][m]: the line of m + 3 bytes
        mid = "a" * (m + 3)
    elif kind == "long":            # a line of three rows
        mid = "ab" * (m + m // 2)
    elif kind == "utf8":            # a character that straddles the margin
        mid = "a" * (m - 1) + "é" * 6 + "bb"
    else:
        raise ValueError(kind)
    return "up\n" + mid + "\ndown bb\n"


def seed_bytes(kind, m):
    if kind == "nofinal":           # the last line has no line break
        return ("up\n" + "a" * (m + 3) + "bb").encode("utf-8")
    if kind == "lastb":             # the last row is the one byte the replace action changes
        return b"up\nb"
    if kind == "lastb_nl":
        return b"up\nb\n"
    if kind == "onlyb":
        return b"b"
    if kind == "onlyword":          # a file of one word: Ctrl-T on it empties the only row
        return b"word"
    if kind == "lastword":          # the last row is one word: Ctrl-T on it empties the row
        return b"up\nword"
    if kind == "lastword_nl":       # the same, the last line ends in a line break
        return b"up\nword\n"
    return seed_text(kind, m).encode("utf-8")


def nav_keys(nav):
    """The keys that put the cursor at @nav = (row, column): the row counted
    from the top, the column "home", "end" or a number of Right keys; None
    for no key at all."""
    if nav is None:                 # the cursor stays where the last action left it
        return []
    row, col = nav
    keys = [CTRL_HOME] + [DOWN] * row
    if col == COLUMN_END:
        return keys + [END]
    keys.append(HOME)
    if col != COLUMN_HOME:
        keys += [RIGHT] * col
    return keys


def snapshot(dump):
    """What a Ctrl-U or Ctrl-R must give back: the rows with their ends, and
    the breakpoints.  The bytes are the rows put together."""
    w = dump.win
    return (tuple(w.lines), tuple(w.brp))


def difference(want, got):
    """The first thing that differs between two snapshots, in the words the
    row reports, or None.  "text" when the file's bytes differ, "rows" when
    the same bytes stand in other rows, "breakpoints" when only those moved."""
    if want == got:
        return None
    (wl, wb), (gl, gb) = want, got
    if _disk(wl) != _disk(gl):
        return "text"
    if wl != gl:
        return "rows"
    return "breakpoints"


def _disk(lines):
    out = b""
    for end, data in lines:
        out += data + (b"\n" if end == "H" else b"")
    return out


def shape(snap):
    """The rows of a snapshot as a short word: each row's length and end
    (S soft, H hard), and the breakpoints."""
    lines, brp = snap
    word = "[" + " ".join("%d%s" % (len(data), end) for end, data in lines) + "]"
    return word + (" brp=%s" % (list(brp),) if brp else "")


def leave_box(session, dump):
    """The dump of the editor reading keys in the text again: a box the action
    left open (the replace's "Replaced N") is closed with Esc, sent on its
    own as the editor reads a lone Esc."""
    if dump.ctx != "edit":
        return session.send([ESC])
    return dump


def run_actions(session, case):
    """Set the breakpoints, make every action of @case and keep, for each that
    made an Undo step, the snapshot before and after.  Return the list of
    (action, before, after)."""
    for row in case.get("bp", []):
        here = session.send(nav_keys((row, COLUMN_HOME)))
        if row > 0 and here.win.lines[row - 1][0] == "S":
            continue            # a breakpoint is on a line, never on a row that goes on
        session.send([CTRL_G, "b"])
    steps = []
    for nav, name in case["acts"]:
        before_nav = session.send(nav_keys(nav))
        undo_before = before_nav.win.ud
        before = snapshot(before_nav)
        after_dump = leave_box(session, session.send(OPS[name] if name in OPS else BLOCK_OPS[name]))
        if after_dump.win.ud > undo_before:
            steps.append(((nav, name), before, snapshot(after_dump),
                          (before_nav.win.cursor, after_dump.win.cursor)))
    return steps


# The keys whose Ctrl-U puts the cursor where it stood before the key (the
# change starts at the cursor or ends on it), and whose Ctrl-R puts it where it
# stood after the key.  A forward deletion's Ctrl-U leaves the cursor behind
# the text that came back, an overwrite's Ctrl-R behind the byte it wrote: the
# explicit rows below name those.
CURSOR_UNDO_OPS = {"type", "wide", "backspace", "enter", "overwrite"}
CURSOR_REDO_OPS = {"type", "wide", "backspace", "enter", "delete", "delete_word"}


def same_place(want, win):
    """Does the window's cursor stand on @want?  The end of a soft row and
    the start of the row below it are one byte, so either stands for it."""
    if win.cursor == want:
        return True
    y, x = win.cursor
    if want[1] != 0 or want[0] != y + 1 or y + 1 >= len(win.lines):
        return False
    end, data = win.lines[y]
    return end == "S" and x == len(data)


def cursor_failure(want, win, key, k, action):
    """The sentence for a cursor that is not where the key before it left it,
    or None."""
    if same_place(want, win):
        return None
    return "%s of step %d %s: cursor differs, want %s got %s" % (key, k, action, want, win.cursor)


SEVERITY = {"text": 4, "breakpoints": 3, "rows": 2, "cursor": 1}


def all_failures(workdir, case):
    """Run @case, then Ctrl-U once per step and Ctrl-R once per step, and
    return every disagreement as (what, sentence): what is "text", "rows" or
    "breakpoints", the sentence names the step, the key (Ctrl-U or Ctrl-R) and
    the rows wanted and got.  Every key is sent even after a disagreement, so
    a later Ctrl-U that takes a wrong byte is seen."""
    seed = seed_bytes(case["seed"], case["m"])
    rc = None if case["m"] == DEFAULT_MAXCOL else RC_FORMAT % case["m"]
    found = []
    with EditSession(workdir, seed, filename="t.c", xwperc=rc) as s:
        steps = run_actions(s, case)
        for k in range(len(steps) - 1, -1, -1):
            action, before, _after, cursors = steps[k]
            dump = s.send([CTRL_U], replay="undo")
            got = snapshot(dump)
            what = difference(before, got)
            if what:
                found.append((what, "Ctrl-U of step %d %s: %s differs, want %s got %s" % (
                    k, action, what, shape(before), shape(got))))
            elif action[1] in CURSOR_UNDO_OPS:
                said = cursor_failure(cursors[0], dump.win, "Ctrl-U", k, action)
                if said:
                    found.append(("cursor", said))
        for k, (action, _before, after, cursors) in enumerate(steps):
            dump = s.send([CTRL_R], replay="redo")
            got = snapshot(dump)
            what = difference(after, got)
            if what:
                found.append((what, "Ctrl-R of step %d %s: %s differs, want %s got %s" % (
                    k, action, what, shape(after), shape(got))))
            elif action[1] in CURSOR_REDO_OPS:
                said = cursor_failure(cursors[1], dump.win, "Ctrl-R", k, action)
                if said:
                    found.append(("cursor", said))
    return found


def first_failure(workdir, case):
    """The worst disagreement of @case (text before breakpoints before rows,
    the first of its kind), as a sentence, or None when Ctrl-U and Ctrl-R
    gave back every state."""
    found = all_failures(workdir, case)
    if not found:
        return None
    worst = max(found, key=lambda item: SEVERITY[item[0]])
    return worst[1]


# ---- the keys of the finding, as plain rows --------------------------------

TYPING_SEED = "a" * 120 + "bbbb\nnext\n"


# @scenario SC-edit-model-17
def test_two_ctrl_u_after_typing_that_wraps_give_the_seed_back(tmp_path):
    """Seed of a 120 byte row and a line behind it.  Down, End, Q; Up, Home,
    X (one byte of the first row goes down).  Two Ctrl-U give the seed, two
    Ctrl-R give the text with Q and X."""
    with EditSession(str(tmp_path), TYPING_SEED, filename="t.c") as s:
        s.send([DOWN, END, "Q"])
        s.send([UP, HOME, "X"])
        s.send([CTRL_U])
        w = s.send([CTRL_U]).win
        undone = w.disk()
        s.send([CTRL_R])
        redone = s.send([CTRL_R]).win.disk()
    assert undone == TYPING_SEED.encode(), undone
    assert redone == b"X" + b"a" * 120 + b"bbbbQ\nnext\n", redone


# @scenario SC-edit-model-17
def test_ctrl_u_after_typing_that_wraps_gives_the_rows_back(tmp_path):
    """The keys of the row above; after the first Ctrl-U the rows are the
    ones the window had before the X, not the rows the text happens to wrap
    into."""
    with EditSession(str(tmp_path), TYPING_SEED, filename="t.c") as s:
        s.send([DOWN, END, "Q"])
        before = snapshot(s.send([UP, HOME]))
        s.send(["X"])
        got = snapshot(s.send([CTRL_U]))
    assert got == before, (before[0], got[0])


# ---- the shortest cases the search found, one row each ---------------------

def case(seed, m, *acts):
    """A case of @seed at Max. Columns @m with the actions @acts, each
    (nav, name)."""
    return {"seed": seed, "m": m, "bp": [], "acts": list(acts)}


END1, HOME1, END2, HOME2 = (1, COLUMN_END), (1, COLUMN_HOME), (2, COLUMN_END), (2, COLUMN_HOME)

# id -> (case, what the keys do).  Every one is a case whose Ctrl-U or Ctrl-R
# gives back other rows (the same bytes in other rows, "rows") or other bytes
# ("text") on the editor at the time of writing; each was shrunk by dropping
# actions until no shorter one still failed.
SHRUNK_REDS = {
    # two keys, the second near the margin of the line the first one wrapped:
    # the first Ctrl-U gives other rows and the next gives other bytes
    "text-type-type-margin-120": case("margin", 120, (END1, "type"), (HOME1, "type")),
    "text-type-type-long-40": case("long", 40, (END1, "type"), (HOME1, "type")),
    "text-wide-tab-words-40": case("words", 40, (END1, "wide"), (HOME1, "tab")),
    "text-backspace-wide-margin-120": case("margin", 120, (END1, "backspace"), (HOME1, "wide")),
    "text-enter-type-margin-120": case("margin", 120, (END1, "enter"), (END1, "type")),
    "text-tab-type-redo-margin-120": case("margin", 120, (HOME1, "tab"), (END1, "type")),
    "text-delete-type-long-40": case("long", 40, (HOME2, "delete"), (HOME1, "type")),
    # one key: the bytes come back, the rows do not
    "rows-tab-margin-120": case("margin", 120, (HOME1, "tab")),
    "rows-wide-three-120": case("three", 120, ((0, 30), "wide")),
    "rows-type-long-120": case("long", 120, (HOME1, "type")),
    "rows-tab-words-40": case("words", 40, (HOME1, "tab")),
    "rows-replace-long-40": case("long", 40, (HOME1, "replace")),
    "rows-indent-long-120": case("long", 120, (HOME1, "indent")),
    "rows-overwrite-then-tab-utf8-120": case("utf8", 120, (END1, "overwrite"), (HOME1, "tab")),
    # a deletion that empties the only row of the file: the text comes back on
    # an extra row (the owner opens a row the text does not need)
    "text-ctrl-t-only-word": case("onlyword", DEFAULT_MAXCOL, ((0, COLUMN_HOME), "delete_word")),
}


def check_every_state_back(workdir, name):
    """Run the actions of the case @name, Ctrl-U once per step and Ctrl-R
    once per step: the bytes, the rows and the breakpoints of the state
    before the step come back with Ctrl-U, those of after with Ctrl-R."""
    found = all_failures(workdir, SHRUNK_REDS[name])
    assert not found, "; ".join(sentence for _what, sentence in found)


# @scenario SC-edit-model-17
@pytest.mark.parametrize("name", sorted(SHRUNK_REDS))
def test_ctrl_u_and_ctrl_r_give_every_state_back(tmp_path, name):
    """Typing, Backspace, Delete, Enter, Tab, Ctrl-T, wide characters and a
    replacement at the margin: each Ctrl-U and Ctrl-R gives the state of its
    step back."""
    check_every_state_back(str(tmp_path), name)


# ---- Ctrl-T on the last word, then keys ------------------------------------

# @scenario SC-edit-model-17
@pytest.mark.parametrize("second", ["type", "enter", "wide", "tab", "overwrite", "backspace", "ctrl_y"])
@pytest.mark.parametrize("seed", ["lastword", "lastword_nl"])
def test_a_deletion_that_empties_the_last_row_comes_back_whole_with_a_key_after_it(tmp_path, seed, second):
    """Ctrl-T on the one word of the last row takes the row with it and the
    cursor goes to the row above; Ctrl-U gives the row back.  Green today:
    it guards the row the owner opens again."""
    found = all_failures(str(tmp_path), case(seed, DEFAULT_MAXCOL, (HOME1, "delete_word"), (None, second)))
    assert not found, "; ".join(sentence for _what, sentence in found)


# ---- where the cursor and the block stand after Ctrl-U and Ctrl-R ----------

def view(dump):
    """The cursor and the block of the top window as (cursor, begin, end);
    the block is None while its two ends are one place (no block)."""
    w = dump.win
    block = None if w.mb == w.me else (w.mb, w.me)
    return (w.cursor, block)


def undo_redo_views(workdir, seed, keys, xwperc=None):
    """Make @keys on @seed, then Ctrl-U and Ctrl-R once: the view after each."""
    with EditSession(workdir, seed, filename="t.c", xwperc=xwperc) as s:
        s.send(keys)
        undone = view(s.send([CTRL_U]))
        redone = view(s.send([CTRL_R]))
    return undone, redone


# @scenario SC-edit-model-17
def test_enter_at_a_line_end_leaves_the_cursor_where_the_key_left_it(tmp_path):
    """Enter at the end of a line: Ctrl-U puts the cursor back at the end of
    the line, Ctrl-R behind the break, on the text it put back."""
    undone, redone = undo_redo_views(str(tmp_path), b"abc\ndef\n", [CTRL_HOME, END, "\r"])
    assert undone == ((0, 3), None), undone
    assert redone == ((1, 0), ((0, 3), (1, 0))), redone


# @scenario SC-edit-model-17
def test_delete_of_a_break_before_an_empty_line_gives_the_break_back_marked(tmp_path):
    """Delete at the end of a line that an empty line follows: the head row is
    the same before and after, yet Ctrl-U still marks the break it brought
    back, with the cursor in front of it where it was, and Ctrl-R puts the
    cursor where the key left it."""
    undone, redone = undo_redo_views(str(tmp_path), b"abc\n\ndef\n", [CTRL_HOME, END, DELETE])
    assert undone == ((0, 3), ((0, 3), (1, 0))), undone
    assert redone[0] == (0, 3), redone


SOFT_ROW = "a" * 38 + " " + "b" * 10      # at 40 columns: a soft row of 39 bytes, then 10


# @scenario SC-edit-model-17
def test_a_key_that_fills_a_soft_row_leaves_the_cursor_at_its_end_after_ctrl_r(tmp_path):
    """A blank typed at the end of a soft row of 39 bytes fills it to 40: Ctrl-R
    puts the cursor at the end of that row, not at the start of the next."""
    seed = ("up\n" + SOFT_ROW + "\nz\n").encode()
    keys = [CTRL_HOME, DOWN, END, " "]
    undone, redone = undo_redo_views(str(tmp_path), seed, keys, RC_FORMAT % 40)
    assert undone == ((1, 39), None), undone
    assert redone == ((1, 40), ((1, 39), (1, 40))), redone


# @scenario SC-edit-model-17
def test_a_letter_that_begins_the_next_rows_word_is_marked_there_after_ctrl_r(tmp_path):
    """A letter typed at the end of a soft row belongs to the word below and stands on its row: Ctrl-U goes back to the
    end of the soft row, Ctrl-R marks the letter where it is, with the cursor behind it."""
    seed = ("up\n" + SOFT_ROW + "\nz\n").encode()
    undone, redone = undo_redo_views(str(tmp_path), seed, [CTRL_HOME, DOWN, END, "x"], RC_FORMAT % 40)
    assert undone == ((1, 39), None), undone
    assert redone == ((2, 1), ((2, 0), (2, 1))), redone


# @scenario SC-edit-model-17
def test_backspace_in_a_soft_row_gives_the_byte_back_marked_where_it_stood(tmp_path):
    """Backspace at the start of the row below a soft row takes the last byte
    of that row: Ctrl-U brings it back marked with the cursor where it was, at
    the start of the row below, which is the place behind the byte; Ctrl-R puts the cursor on the place it left."""
    seed = (SOFT_ROW + "\nz\n").encode()
    keys = [CTRL_HOME, DOWN, HOME, BACKSPACE]
    undone, redone = undo_redo_views(str(tmp_path), seed, keys, RC_FORMAT % 40)
    assert undone == ((1, 0), ((0, 38), (0, 39))), undone
    assert redone == ((0, 38), None), redone


# @scenario SC-edit-model-17
def test_ctrl_r_of_backspace_on_an_empty_row_puts_the_cursor_at_the_end_of_the_row_above(tmp_path):
    _undone, redone = undo_redo_views(str(tmp_path), b"abc\ndef\n",
                                      [CTRL_HOME, DOWN, END, "\r", BACKSPACE])
    assert redone[0] == (1, 3), redone


# @scenario SC-edit-model-17
def test_a_key_over_a_wide_character_is_one_undo_that_gives_the_character_back(tmp_path):
    """Overwrite mode, a byte typed over an accented letter: one Ctrl-U gives
    the letter back whole, the next Ctrl-U has nothing of that key left to
    take, and Ctrl-R types over it again."""
    seed = "aéb\n".encode()
    with EditSession(str(tmp_path), seed, filename="t.c") as s:
        s.send([CTRL_HOME, RIGHT, INSERT, "x", INSERT])
        typed = s.send([]).win.disk()
        undone = s.send([CTRL_U]).win
        again = s.send([CTRL_U]).win.disk()
        redone = s.send([CTRL_R]).win.disk()
    assert typed == b"axb\n", typed
    assert undone.disk() == seed, undone.disk()
    assert again == seed, again
    assert redone == b"axb\n", redone


# @scenario SC-edit-model-17
def test_a_key_over_a_wide_character_leaves_the_cursor_like_one_over_a_byte(tmp_path):
    """Ctrl-U of a byte typed over an accented letter puts the cursor on the
    letter with no block, as it does for a byte typed over a plain byte."""
    (tmp_path / "w").mkdir()
    (tmp_path / "p").mkdir()
    wide = undo_redo_views(str(tmp_path / "w"), "éa\n".encode(), [CTRL_HOME, INSERT, "x", INSERT])
    plain = undo_redo_views(str(tmp_path / "p"), b"ba\n", [CTRL_HOME, INSERT, "x", INSERT])
    assert wide[0] == ((0, 0), None), wide
    assert wide[0] == plain[0], (wide, plain)
    assert wide[1] == plain[1], (wide, plain)       # Ctrl-R too


# @scenario SC-edit-model-17
@pytest.mark.parametrize("marks", [
    [CTRL_K, "b", CTRL_K, "k"],                        # an empty block on the row
    [CTRL_K, "b", DOWN, END, CTRL_K, "k", UP, HOME],   # a block from the row down
    [UP, END, CTRL_K, "b", DOWN, CTRL_K, "k"],         # a block from the row above
    [UP, CTRL_K, "b", DOWN, CTRL_K, "k"],              # a block ending on the row
    [UP, END, CTRL_K, "b", DOWN, DOWN, END, CTRL_K, "k", UP],  # a block across the row
    [DOWN, RIGHT, CTRL_K, "b", END, CTRL_K, "k", UP, HOME],    # a block on the row below
    [CTRL_K, "b", DOWN, CTRL_K, "k", UP],              # a block from the row to the start below
    [UP, END, CTRL_K, "b", DOWN, CTRL_K, "k", UP],     # from the row above, cursor above
])
def test_ctrl_r_of_backspace_on_an_empty_row_leaves_the_marks_the_key_left(tmp_path, marks):
    """Backspace on an empty row with a block on it: Ctrl-U and Ctrl-R give
    the marks and the cursor the key left (green on a4b4988f; guards Ctrl-R
    giving back the marks the key left)."""
    seed = b"abc\n\ndef\n"
    with EditSession(str(tmp_path), seed, filename="t.c") as s:
        s.send([CTRL_HOME, DOWN] + marks + [BACKSPACE])
        kept = s.send([]).win
        s.send([CTRL_U])
        redone = s.send([CTRL_R]).win
    assert (redone.mb, redone.me, redone.cursor) == (kept.mb, kept.me, kept.cursor), (
        (kept.mb, kept.me, kept.cursor), (redone.mb, redone.me, redone.cursor))
    assert redone.mb <= redone.me, (redone.mb, redone.me)


@pytest.mark.parametrize("marks", [
    [CTRL_K, "b", CTRL_K, "k"],                        # an empty block on the row
    [CTRL_K, "b", DOWN, END, CTRL_K, "k", UP, HOME],   # a block from the row down
    [UP, END, CTRL_K, "b", DOWN, CTRL_K, "k"],         # a block from the row above to it
    [DOWN, RIGHT, CTRL_K, "b", END, CTRL_K, "k", UP, HOME],  # a block below the row only
])
def test_ctrl_u_of_backspace_on_an_empty_row_gives_the_marks_back_where_they_stood(tmp_path, marks):
    """Backspace on an empty row, then Ctrl-U: the row is back and the block
    ends stand where they stood before the key, a mark that was on the empty
    row on it and a mark that was on the row below on that row."""
    seed = b"abc\n\ndef\n"
    with EditSession(str(tmp_path), seed, filename="t.c") as s:
        s.send([CTRL_HOME, DOWN] + marks)
        before = s.send([]).win
        s.send([BACKSPACE])
        undone = s.send([CTRL_U]).win
    assert (undone.mb, undone.me) == (before.mb, before.me), (
        (before.mb, before.me), (undone.mb, undone.me))


# @scenario SC-edit-model-17
def test_a_key_over_the_same_byte_changes_nothing_and_leaves_no_step(tmp_path):
    """Overwrite mode, the byte that is already there typed over itself: the
    text is the same, the window is not marked as modified and Undo has no
    step for it."""
    with EditSession(str(tmp_path), b"abc\n", filename="t.c") as s:
        before = s.send([CTRL_HOME]).win
        after = s.send([INSERT, "a", INSERT]).win
    assert after.ud == before.ud, (before.ud, after.ud)
    assert after.disk() == b"abc\n", after.disk()


# ---- block kinds, run apart ------------------------------------------------

# One block action per case, and the pairs that took text: the block records
# 'c', 'v' and 'd' name rows too.  "rows" cases keep the bytes, "text" cases
# do not.
BLOCK_REDS = {
    "c-copy-at-the-end-of-a-full-row-rows": case("margin", 120, (END1, "block_copy")),
    "v-move-at-the-end-of-a-full-row-rows": case("margin", 120, (END1, "block_move")),
    "v-move-in-a-file-without-final-break-text": case("nofinal", 120, (END1, "block_move")),
    "d-delete-redo-rows": case("margin", 120, (END1, "block_delete")),
    "d-delete-rows-redo-rows": case("nofinal", 120, (END1, "block_delete_rows")),
    "c-copy-pair-text": case("margin", 120, (END1, "block_copy"), (HOME1, "block_copy")),
    "v-move-pair-text": case("margin", 120, (HOME1, "block_move"), (END1, "block_move")),
    "d-delete-then-copy-text": case("margin", 120, ((3, COLUMN_HOME), "block_delete"), (END1, "block_copy")),
}


# @scenario SC-edit-model-17
@pytest.mark.parametrize("name", sorted(BLOCK_REDS))
def test_ctrl_u_and_ctrl_r_give_a_block_action_back(tmp_path, name):
    found = all_failures(str(tmp_path), BLOCK_REDS[name])
    assert not found, "; ".join(sentence for _what, sentence in found)


# ---- the property row ------------------------------------------------------

PROPERTY_KINDS = ["margin", "words", "three", "long", "utf8", "nofinal"]
PROPERTY_WIDTHS = [120, 40]
PROPERTY_CASES = 14             # random cases per kind and width
PROPERTY_ACTIONS = (2, 5)       # fewest and most actions of a case: Num. Undo keeps 11 steps
PROPERTY_COLUMNS = [COLUMN_HOME, COLUMN_END, 1, 2, 3, 5]


def random_case(kind, m, rng):
    """One case drawn from @rng: actions from OPS at a random row (the
    seed's rows and the row after the text) and a random column."""
    rows = seed_bytes(kind, m).count(b"\n") + 2
    acts = []
    for _ in range(rng.randint(*PROPERTY_ACTIONS)):
        nav = (rng.randrange(rows), rng.choice(PROPERTY_COLUMNS))
        acts.append((nav, rng.choice(OP_NAMES)))
    return {"seed": kind, "m": m, "bp": [rng.randrange(1, 3)] if rng.random() < 0.3 else [], "acts": acts}


# @scenario SC-edit-model-17
@pytest.mark.parametrize("m", PROPERTY_WIDTHS)
@pytest.mark.parametrize("kind", PROPERTY_KINDS)
def test_random_actions_at_the_margin_are_undone_and_redone_exactly(tmp_path, kind, m):
    """Typing, wide characters, Backspace, Delete, Enter, Tab, Ctrl-Y,
    overwrite, Ctrl-/, indent and replace at random places of a wrapped line,
    at Max. Columns 120 and 40; each Ctrl-U compared with the state before
    (bytes, rows, breakpoints), each Ctrl-R with the state after."""
    check_random_cases(tmp_path, kind, m)


def check_random_cases(tmp_path, kind, m):
    """The random cases of @kind at Max. Columns @m, drawn from one seed."""
    rng = random.Random("%s-%d-11" % (kind, m))
    failures = []
    for k in range(PROPERTY_CASES):
        work = tmp_path / ("case%d" % k)
        work.mkdir()
        drawn = random_case(kind, m, rng)
        found = all_failures(str(work), drawn)
        failures += ["%s: %s" % (drawn["acts"], sentence) for _what, sentence in found]
    assert not failures, "\n".join(failures)
