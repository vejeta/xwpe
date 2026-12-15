"""The edit model against the graphical editor.

The terminal rows (tests/test_edit_model_lockstep.py) walk the model beside a
``wpe`` on a pty.  These rows walk the SAME model, walk, comparison and
classes beside ``xwpe`` on a headless X server (this directory) and, through
the Wayland twin (tests/wayland/test_edit_model.py), on a headless
compositor.  The editor's own state dump is the oracle on both: the
graphical editor writes it to the same kind of pipe at the same place, so
the only thing the graphical rows add is the keyboard (``gui_key`` turns a
step's keys into key presses) and the owner's reader of the pipe
(``gui_session.GuiEditSession``).  A graphical window has no text screen, so
the fields only the screen says (status row, the box over the window,
visible rows) are the terminal rows' alone.

test_a_walk_on_a_row_lists_its_disagreements_by_class
    Same assertion as the terminal row: the editor answers every step, the
    row got its labels, and each disagreement has a class.
test_the_graphical_editor_disagrees_with_the_model_where_the_terminal_does
    The same row and seed on the terminal: a disagreement the graphical
    editor shows and the terminal editor does not is a finding of the
    display (a key decoded differently, a text path of its own), and fails.
"""
import os

import pytest

import gui_owner as owner_api
from conftest import XWPE_BIN  # noqa: F401  (the layer's binary)

pytest.importorskip("pyte", reason="the terminal walk the twins are compared with needs pyte")

from edit_model import covering, golden, gui_session, lockstep, walk  # noqa: E402
from edit_model.oracle import ESC, HOME, RIGHT, UP, ctrl  # noqa: E402

ROWS = covering.load()
# The graphical short budget: one walk of 40 steps on one row of each key
# style (the terminal short gate runs two walks), because a display step
# costs a key press and a wait for the editor's word.  EDIT_MODEL_BUDGET
# (rows,walks,steps) raises it, as for the terminal rows.
GUI_SHORT_BUDGET = (2, 1, 40)
N_ROWS, N_WALKS, N_STEPS = walk.budget(GUI_SHORT_BUDGET)
# One row per key style first: it is enough to reach the keys a display
# decodes for itself (Shift-arrows, Ctrl-Ins, Shift-Ins, Ctrl-Del, Alt-Ins,
# the function keys).
CASES = [(r, seed) for r in walk.pick_rows(ROWS, N_ROWS) for seed in range(1, N_WALKS + 1)]
CASE_IDS = ["%s-s%d" % (r.name, s) for r, s in CASES]
CLASSES = (lockstep.CLASS_EDITOR, lockstep.CLASS_MODEL, lockstep.CLASS_UNSPECIFIED)
WPE_BIN = os.environ.get("WPE_BIN") or os.path.normpath(
    os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "wpe"))


def _seed_bytes(row):
    text = row.seed_text
    return text.encode("utf-8") if isinstance(text, str) else text


def _params(row):
    return gui_session.row_params(row, _seed_bytes(row))


def _walk_on_the_display(xwpe, row, seed, steps):
    """The lockstep walk of @row, on the graphical editor the fixture started."""
    sessions = []

    def open_session(w):
        sessions.append(gui_session.GuiEditSession(xwpe, row.filename))
        return sessions[0]
    return lockstep.Walk(None, None, seed, steps, row=row, session_factory=open_session).run()


# The uppercase letters the strict row types: the keys the editor holds, one
# in about twenty, so the chance of none in this many is below one in a thousand.
UPPERCASE_KEYS = "ABCDEFGHIJKLMNOPQRSTUVWXYZ" * 6
UPPERCASE_ROW = {"XWPE_KEYS": None, "XWPE_TEST_SOURCE": b"", "XWPE_TEST_FILE": "t.txt",
                 "XWPE_TEST_XWPERC": "[General]\nMaxColumn : 300\n",
                 "XWPE_TEST_STATE_DUMP": True}


# @scenario SC-edit-model-65
@pytest.mark.parametrize("xwpe", [UPPERCASE_ROW], indirect=True)
def test_an_uppercase_letter_is_not_held_by_the_x11_editor(xwpe):
    """Typing uppercase letters one at a time, each is counted and shown by
    the editor with no help: a key the editor holds until another event
    arrives is a ChannelTimeout of the session, and fails the row."""
    ses = gui_session.GuiEditSession(xwpe, "t.txt")
    for key in UPPERCASE_KEYS:
        ses.send([key])
    assert ses.last.win.lines[0][1].decode() == UPPERCASE_KEYS


# The twin of the terminal row of tests/test_edit_model_lines.py: a trip
# through a blank row ends on the column the user chose.
STICKY_SEED = b"    int a = 1;\n\n    return a;\n"
STICKY_COLUMN = 6
STICKY_ROW = {"XWPE_KEYS": None, "XWPE_TEST_SOURCE": STICKY_SEED, "XWPE_TEST_FILE": "t.c",
              "XWPE_TEST_XWPERC": "[General]\nMaxColumn : 300\n",
              "XWPE_TEST_STATE_DUMP": True}


def _cursor_after(ses, *keys):
    """The cursor (row, column) after the terminal @keys, one press each."""
    ses.send(list(keys))
    return ses.last.win.cursor


# @scenario SC-edit-model-68
@pytest.mark.parametrize("xwpe", [STICKY_ROW], indirect=True)
@pytest.mark.parametrize("down,up", [("\x1b[B", "\x1b[A"), ("\x1b[1;2B", "\x1b[1;2A")])
def test_up_and_down_through_a_blank_row_come_back_to_the_chosen_column_on_the_display(
        xwpe, down, up):
    """Down and Shift-Down over a blank row, then Up and Shift-Up, bring the
    cursor of the graphical editor back to the column chosen before."""
    ses = gui_session.GuiEditSession(xwpe, "t.c")
    assert _cursor_after(ses, *["\x1b[C"] * STICKY_COLUMN) == (0, STICKY_COLUMN)
    assert _cursor_after(ses, down) == (1, 0)
    assert _cursor_after(ses, down) == (2, STICKY_COLUMN)
    assert _cursor_after(ses, up) == (1, 0)
    assert _cursor_after(ses, up) == (0, STICKY_COLUMN)


# The twin of the terminal row of tests/test_edit_model_rows.py: the next row
# comes up under a block end when Ctrl-T joins it to the cursor's row.
JOIN_SEED = b"one-two three\nlast line"
JOIN_ROW = {"XWPE_KEYS": None, "XWPE_TEST_SOURCE": JOIN_SEED, "XWPE_TEST_FILE": "t.txt",
            "XWPE_TEST_XWPERC": "[General]\nMaxColumn : 300\n",
            "XWPE_TEST_STATE_DUMP": True}


# @scenario SC-edit-model-70
@pytest.mark.parametrize("xwpe", [JOIN_ROW], indirect=True)
def test_a_block_end_on_the_row_pulled_up_by_a_deletion_goes_up_with_its_text_on_the_display(xwpe):
    """The same keys as the terminal row: a block that ends at the end of
    the second row ends at the end of the joined row after Ctrl-T, not where
    the cursor is."""
    ses = gui_session.GuiEditSession(xwpe, "t.txt")
    ses.send([ESC + ctrl("e")])
    ses.send([ctrl("k"), "b"])
    ses.send([ctrl("k"), "k"])
    ses.send([UP])
    ses.send([HOME] + [RIGHT] * 9)
    assert ses.last.win.cursor == (0, 9), ses.last.win.cursor
    w = ses.send([ctrl("t")]).win
    assert w.lines == [("H", b"one-two tlast line")], w.lines
    assert (w.mb, w.me) == ((0, 18), (0, 18)), (w.mb, w.me)


# @scenario SC-edit-model-58
@pytest.mark.parametrize("xwpe,row,seed", [(_params(r), r, s) for r, s in CASES],
                         indirect=["xwpe"], ids=CASE_IDS)
def test_a_walk_on_a_row_lists_its_disagreements_by_class(xwpe, row, seed):
    """The graphical editor answers every step of a seeded walk on a row of
    the array; each disagreement of the model with it has a class."""
    w = _walk_on_the_display(xwpe, row, seed, N_STEPS)
    assert not w.new_losses(), (w.new_losses(), "the last steps", w.history[-6:])
    assert w.start_mismatch == [], ("the row did not get its labels", w.start_mismatch)
    for x in w.disagreements:
        assert x["cls"] in CLASSES, x
    assert w.steps_run >= 1


def _signature(w):
    """{(step, field)} of the disagreements of a walk, with the key that made
    each: what two editors are compared by."""
    return {(x["step"], x["field"], x["action"]) for x in w.disagreements}


# @scenario SC-edit-model-60
@pytest.mark.parametrize("xwpe,row,seed", [(_params(r), r, s) for r, s in CASES],
                         indirect=["xwpe"], ids=CASE_IDS)
def test_the_graphical_editor_disagrees_with_the_model_where_the_terminal_does(
        xwpe, row, seed, tmp_path_factory):
    """Two editors, one model: the steps of a walk that the graphical editor
    does not do as the model says and the terminal editor does are listed,
    each with the keys of the step."""
    if not os.path.exists(WPE_BIN):
        pytest.skip("no wpe at %s to compare the display with (set WPE_BIN)" % WPE_BIN)
    here = _walk_on_the_display(xwpe, row, seed, N_STEPS)
    base = str(tmp_path_factory.mktemp("terminal"))
    # the terminal's grid is the one whose window is the graphical window's
    # size: a window of another size moves a Shift-PgUp or a Ctrl-Home to
    # another row, and the walks would differ for that and nothing else
    size = gui_session.terminal_size_of_view(here.start_view)
    there = lockstep.Walk(base, None, seed, N_STEPS, row=row, binary=WPE_BIN, size=size).run()
    assert there.start_view == here.start_view, (
        "the terminal at %dx%d holds the window at %s, the display at %s"
        % (size[0], size[1], there.start_view, here.start_view))
    assert not here.new_losses(), (here.new_losses(), "the last steps", here.history[-6:])
    assert not there.new_losses(), (there.new_losses(), "the last steps", there.history[-6:])
    only_here = sorted(_signature(here) - _signature(there))
    assert only_here == [], ("%d disagreement(s) only on the display:\n%s"
                             % (len(only_here), _describe(here, only_here)))


def _describe(w, signatures):
    """One line for each disagreement of @w named by @signatures: the step,
    the field, what the model said, what the editor holds, and the keys of
    the step."""
    lines = []
    for x in w.disagreements:
        if (x["step"], x["field"], x["action"]) in signatures:
            lines.append("  step %d %s %s: model %s, editor %s (after %s)"
                         % (x["step"], x["action"], x["field"],
                            lockstep._short(x["model"]), lockstep._short(x["editor"]),
                            x["keys"]))
    return "\n".join(lines)


def _golden_scripts(approved):
    """[param]: the golden scripts the user has approved (@approved True) or
    has not (False).  An unread recording is never a reference."""
    out = []
    for path in golden.scripts():
        script = golden.Script(path)
        if (script.name in golden.approved()) == approved:
            out.append(pytest.param(gui_session.golden_params(script), script,
                                    id=script.name))
    return out


def test_goldens_waiting_for_approval_are_named_and_not_replayed():
    """A golden the user has not approved is not replayed here: the skip
    names each one, so it is never read as a golden that passed."""
    waiting = [p.id for p in _golden_scripts(False)]
    if waiting:
        pytest.skip("goldens waiting for the user's approval (goldens/APPROVAL.md): %s"
                    % ", ".join(waiting))


# @scenario SC-edit-model-63
@pytest.mark.parametrize("xwpe,script", _golden_scripts(True), indirect=["xwpe"])
def test_the_graphical_editor_replays_each_approved_golden_and_the_model_agrees(xwpe, script):
    """An approved golden's keys, pressed on the graphical editor, give the
    approved text, cursor, marks, modes, modified count and undo depths after
    every key (what only the window's place on the display changes is left
    out), and the model predicts each step from the graphical editor's own
    state, with no second model."""
    want = golden.read_trace(script.trace_path)
    got = gui_session.replay_golden(xwpe, script)
    assert len(got) == len(want), (len(got), len(want))
    for i, ((label, lines), (_l, approved)) in enumerate(zip(got, want)):
        assert (gui_session.without_display_fields(lines, script.filename)
                == gui_session.without_display_fields(approved, script.filename)), \
            "step %d (%s) differs from the approved golden" % (i, label)
    rows = golden.model_against_trace(script, got)
    assert rows == [], rows


def test_the_state_dump_pipe_keeps_whole_dumps_for_the_reader():
    """The owner's reader hands a whole dump, every line of it, to the
    reader that asks for them, and keeps none for one that does not."""
    dump = [b"S 3 ctx=edit top=1 autosaved=0\n", b"L 1 H ab\n", b"E 3\n"]
    r, w = os.pipe()
    try:
        plain = owner_api.StateDump(r)
        kept = owner_api.StateDump(r)
        kept.keep_whole()
        for state in (plain, kept):
            state.feed(b"".join(dump))
        assert plain.whole is None
        assert kept.whole == [[line.decode().rstrip("\n") for line in dump]]
    finally:
        os.close(r)
        os.close(w)
