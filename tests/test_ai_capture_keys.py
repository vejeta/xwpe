"""What was typed before a waiting box is kept and given back after it (pass K).

The hooks' box is the first waiting box.  Keys typed with the Enter of the commit message, before the box is
drawn, are kept by the screen owner and read by the editor's next reader once the box is closed, in the order
typed; a key typed while the box is up never arrives; an Esc typed before the box stops the hooks and is
not passed on.
After a commit whose hooks changed nothing, the next reader is the assistant's composer, so "what arrived"
is read from its prompt (the AI trace's "chat prompt=" line once Enter sends it).  The X11 and Wayland rows
are in tests/x11/test_ai_capture_keys.py (the same module runs under Wayland).
"""
import os
import pathlib

import pytest
import gui_owner
from host_tools import needs
from wpe_driver import wait_until, arm_the_open_question
from build_config import requires
from contain_support import steps_budget
from test_ai_changeset import _trace_text
from test_ai_contain_round13 import _hooks, _show, _head
from test_ai_contain_d185_commit import RUN_EDIT, FORMAT_T, _session, _end_of_commit
from test_ai_contain_d185_hooks import ESC, SLOW, _wait_box

pytestmark = [
    requires("enable-ai"),
    needs("git", "fact:namespaces"),
]

HOLD ="keys hold hooks-wait"
RELEASE = "keys release hooks-wait"
PASTE_BEG = "\x1b[200~"
PASTE_END = "\x1b[201~"
CLICK_ON_THE_TEXT = ("\x1b[<0;12;3M", "\x1b[<0;12;3m")      # SGR: the left button on the first text row
CLICK_ON_THE_MENU = ("\x1b[<0;3;1M", "\x1b[<0;3;1m")        # SGR: the left button on the menu bar, made while the box is up


def _ui(tmp_path):
    """The screen owner's trace of the row's editor."""
    return str(tmp_path / "ui.trace")


def _ui_lines(tmp_path, needle):
    p = pathlib.Path(_ui(tmp_path))
    return [l for l in (p.read_text().splitlines() if p.exists() else []) if needle in l]


def _run(tmp_path, ws, steps, command=RUN_EDIT, more=None, from_pane=False):
    """The run, its review and @steps.  A row whose next reader is the composer has @from_pane: he works in the
    pane, and nothing moves him out of the window he is in."""
    env = {"XWPE_UI_TRACE": _ui(tmp_path)}
    env.update(more or {})
    return _session(tmp_path, ws, command, steps, more=env, from_pane=from_pane)


def _prompts(trace):
    return [l for l in trace.splitlines() if l.startswith("chat prompt=")]


def _commit_with(s, trace, typed, *after_box):
    """c, then the Enter of the message together with @typed (before the box), then the box, then what @after_box
    sends while the box is up, and the end of the commit."""
    s.key("c", delay=1.2)
    s.burst("\r", *typed, delay=0.2)
    _wait_box(s, trace)
    for k in after_box:
        s.key(k, delay=0.4)
    _end_of_commit(s, trace)


def _hooks_hold(tmp_path):
    """(the editor's environment, the fifo that lets it go): the editor stops where the hooks' box would take
    the keys typed before it.  An Esc typed before that box meets no other waiting box of the commit (the
    check of git's settings, the staging), which would take it and stop only itself while the commit went on."""
    fifo = tmp_path / "hooks.fifo"
    os.mkfifo(str(fifo))
    return {"XWPE_UI_HOLD": "hooks-wait=%s" % fifo}, fifo


def _commit_typed_at_the_hold(s, trace, tmp_path, fifo, typed):
    """c, the Enter of the message, then @typed while the editor stands where the hooks' box would take its
    keys, then the box and the end of the commit."""
    s.key("c", delay=1.2)
    s.key("\r", delay=0.2)
    held = gui_owner.box_held_line(gui_owner.HOOKS_BOX)
    assert wait_until(s, lambda: _ui_lines(tmp_path, held), 60, what="the editor to stand at the hooks' box")
    s.burst(*typed, delay=0.2)
    keeper = os.open(str(fifo), os.O_RDWR)
    os.write(keeper, b"x")
    os.close(keeper)
    _wait_box(s, trace)
    _end_of_commit(s, trace)


# The hooks flow starts 48 sandboxed steps (counted in the row's trace).
HOOKS_FLOW_STEPS = 48


# @scenario SC-ai-capture-wait-k2-keys-kept
@pytest.mark.wpe_row_budget(steps_budget(HOOKS_FLOW_STEPS))
def test_k2_an_esc_typed_before_the_hooks_box_stops_the_hooks_and_the_other_keys_are_kept(tmp_path):
    """abc and an Esc typed with the Enter, before the box: Esc always means stop, so the hooks are stopped and
    nothing is committed; the Esc is not kept (three keys are), and abc is given back."""
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": SLOW})
    before = _head(ws, tmp_path)
    hold, fifo = _hooks_hold(tmp_path)

    def steps(s, trace):
        _commit_typed_at_the_hold(s, trace, tmp_path, fifo, ("abc", ESC))

    shown, trace = _run(tmp_path, ws, steps, more=hold)
    assert "changeset hooks stopped" in trace, trace[-600:]
    assert _head(ws, tmp_path) == before
    assert any("kept=3 refused=0 stop=1" in l for l in _ui_lines(tmp_path, HOLD)), _ui_lines(tmp_path, "keys")
    assert any("dropped=0 back=3" in l for l in _ui_lines(tmp_path, RELEASE)), _ui_lines(tmp_path, "keys")


# @scenario SC-ai-capture-wait-k2-esc-not-passed-on
def test_k2_the_early_esc_is_not_passed_on_to_the_next_reader(tmp_path):
    """abc and an Esc before the box: the hooks stop and the review is asked again, and what it drops as
    type-ahead is the three kept keys, never four (the Esc was not kept, so it was not given on)."""
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": SLOW})
    hold, fifo = _hooks_hold(tmp_path)

    def steps(s, trace):
        _commit_typed_at_the_hold(s, trace, tmp_path, fifo, ("abc", ESC))
        assert wait_until(s, lambda: len(_ui_lines(tmp_path, "ask review dropped=")) >= 2, 60,
                          what="the review asked again")      # before the session's own closing key

    shown, trace = _run(tmp_path, ws, steps, more=hold)
    assert "changeset hooks stopped" in trace, trace[-600:]
    asked = _ui_lines(tmp_path, "ask review dropped=")
    assert asked and asked[-1].startswith("ask review dropped=3 "), asked


# @scenario SC-ai-capture-wait-k2-order
def test_k2_the_kept_keys_reach_the_next_reader_in_order_and_the_x_never_does(tmp_path):
    """abc before the box, x while it is up, Enter after the commit: the composer sends "abcx", in the order typed
    (nothing typed under a box is dropped)."""
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": SLOW})

    def steps(s, trace):
        _commit_with(s, trace, ("abc",), "x")
        s.key("\r", delay=1.2)

    shown, trace = _run(tmp_path, ws, steps, from_pane=True)
    assert any(p.strip() == "chat prompt=abcx" or p.startswith("chat prompt=abcx ") for p in _prompts(trace)), \
        "\n".join(_prompts(trace)) + "\n" + trace[-600:]
    assert not any("xabc" in p for p in _prompts(trace)), _prompts(trace)


# @scenario SC-ai-capture-wait-k3-question-drops
def test_k3_a_question_after_the_hooks_drops_the_kept_keys_and_says_so(tmp_path):
    """The hooks reformat a file, so a question follows the box: the three kept keys are type-ahead to it, the
    question counts them and says so, and none of them answers it."""
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": FORMAT_T})
    seen = {}

    def steps(s, trace):
        s.key("c", delay=1.2)
        s.burst("\r", "abc", delay=0.2)
        assert wait_until(s, lambda: "box review-hook-apply settled" in _trace_text(trace), 60, what="the question"), \
            _trace_text(trace)[-400:]
        s._drain(0.8)
        seen["screen"] = "\n".join(r.rstrip() for r in s.display(drain=0))
        arm_the_open_question(s)          # the text he typed ahead made it wait for his key
        s.key("w", delay=1.0)
        _end_of_commit(s, trace)
        seen["screen"] = " ".join(r.strip(" x│") for r in s.display(drain=0.6))

    shown, trace = _run(tmp_path, ws, steps)
    assert any("kept=3" in l for l in _ui_lines(tmp_path, HOLD)), _ui_lines(tmp_path, "keys")
    assert _ui_lines(tmp_path, "ask review-hook-apply dropped=3"), _ui_lines(tmp_path, "ask")
    # the three wait for his file under the box, so nothing calls them ignored
    assert "keys typed before this" not in " ".join(seen["screen"].split()), seen["screen"]
    assert "changeset hooks stopped" not in trace, trace[-600:]


SHIFT_TAB = "\x1b[Z"


# @scenario SC-ai-capture-wait-k2-keys-kept
def test_k2_a_shift_tab_typed_before_the_hooks_box_is_kept_and_given_back(tmp_path):
    """Shift-Tab is a key the user pressed, though its code lies among the editor's own: typed with the Enter,
    before the box, it is kept (one key) and given back, never taken for a notice and let go."""
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": SLOW})

    def steps(s, trace):
        _commit_with(s, trace, (SHIFT_TAB,))

    shown, trace = _run(tmp_path, ws, steps)
    assert any("kept=1 refused=0" in l for l in _ui_lines(tmp_path, HOLD)), _ui_lines(tmp_path, "keys")
    assert any("dropped=0 back=1" in l for l in _ui_lines(tmp_path, RELEASE)), _ui_lines(tmp_path, "keys")


# @scenario SC-ai-capture-wait-k3-question-drops
def test_k3_a_shift_tab_kept_for_a_question_is_counted_among_the_keys_it_drops(tmp_path):
    """The hooks reformat a file, so a question follows the box: the Shift-Tab typed before the box is one of
    the keys the question ignores, and it counts it."""
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": FORMAT_T})

    def steps(s, trace):
        s.key("c", delay=1.2)
        s.burst("\r", SHIFT_TAB, delay=0.2)
        assert wait_until(s, lambda: "box review-hook-apply settled" in _trace_text(trace), 60, what="the question"), \
            _trace_text(trace)[-400:]
        s._drain(0.8)
        arm_the_open_question(s)          # the keys he typed ahead count as typing: it waits for his key
        s.key("w", delay=1.0)
        _end_of_commit(s, trace)

    shown, trace = _run(tmp_path, ws, steps)
    assert _ui_lines(tmp_path, "ask review-hook-apply dropped=1"), _ui_lines(tmp_path, "ask")


def _paste_before_the_box(tmp_path, steps_after):
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": SLOW})

    def steps(s, trace):
        _commit_with(s, trace, (PASTE_BEG + "  one\ntwo" + PASTE_END,))
        steps_after(s, trace)

    return _run(tmp_path, ws, steps, from_pane=True)


# @scenario SC-ai-capture-wait-k5-paste-stays-pasted
def test_k5_a_paste_typed_before_the_box_is_still_pasted_text_after_it(tmp_path):
    """Two lines pasted before the box and Enter after the commit: the composer holds both lines, Enter is the
    send of the whole text and not of its first line (a pasted line break is part of the paste)."""
    def after(s, trace):
        s.key("\r", delay=1.2)

    shown, trace = _paste_before_the_box(tmp_path, after)
    assert trace.count("chat prompt=") == 1, trace[-800:]
    assert "chat prompt=  one\ntwo" in trace, trace[-800:]


# @scenario SC-ai-capture-wait-r2-4-paste-end
def test_r2_4_the_end_of_a_kept_paste_runs_where_it_is_given_back(tmp_path):
    """The composer paints its row once, when the paste ends (the hook the paste's end runs); a paste kept and
    given back key by key must still end once, after its last key."""
    def after(s, trace):
        s.key("z", delay=0.8)

    shown, trace = _paste_before_the_box(tmp_path, after)
    assert trace.count("input paste painted once") == 1, trace[-800:]
    assert any("keys release" in l and "back=" in l for l in _ui_lines(tmp_path, RELEASE))


# @scenario SC-ai-capture-wait-k6-click
def test_k6_a_click_the_box_then_covered_is_acted_on_when_the_box_is_gone(tmp_path):
    """The click was made on the text, and the box of the wait opened over that very cell and went by
    itself: the click is still the text's.  It is below the last line, so the cursor goes to that line."""
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": SLOW})
    seen = {}
    col, row = 80, 3                    # where the box of the wait stands, off the commit message's own box

    def steps(s, trace):
        s.key("c", delay=1.2)
        s.burst("\r", "\x1b[<0;%d;%dM" % (col + 1, row + 1), "\x1b[<0;%d;%dm" % (col + 1, row + 1), delay=0.2)
        _wait_box(s, trace)
        seen["box"] = s.display()
        said = "your hooks are running"
        left = seen["box"][row].find(said)
        seen["covered"] = 0 <= left <= col < left + len(said)
        _end_of_commit(s, trace)
        s.key("zz", delay=0.6)
        seen["rows"] = s.display()

    _run(tmp_path, ws, steps, from_pane=True)
    assert seen["covered"], "the box did not stand over the click:\n" + "\n".join(seen["box"])
    assert any("int main" in r and "zz" in r for r in seen["rows"]), "\n".join(seen["rows"])


# @scenario SC-ai-capture-wait-k6-click
def test_k6_a_click_typed_before_the_box_is_acted_on_where_it_was_made(tmp_path):
    """A click on the text window before the box is acted on after it, where it was made, so the focus is
    the text window's and a key typed then lands in the text.  (What is clicked or typed while the box is up
    is kept for his window as well, like every key.)"""
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": SLOW})
    seen = {}

    def steps(s, trace):
        _commit_with(s, trace, CLICK_ON_THE_TEXT)
        s.key("zz", delay=0.6)
        # The window's own text, read where it is shown: the commit changed the file on disk, so a Save
        # would (rightly) ask first whether to write over what the window has not read.
        seen["rows"] = s.display()

    shown, trace = _run(tmp_path, ws, steps, from_pane=True)
    first = [r for r in seen["rows"] if "int main" in r]
    assert first and "zzint main" in first[0], seen["rows"]
