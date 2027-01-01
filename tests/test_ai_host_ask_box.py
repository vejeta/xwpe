"""Hosted engine: a write the engine asks about is approved in the editor's own diff box.

The user sees the diff of what the engine will write (the whole text of a Write, the changed lines of
an Edit or MultiEdit, the cell and source of a NotebookEdit, every field of a tool the editor does
not know), never only a path.  `y` is taken only after the last row was on the screen.  The answer to
the engine on a yes is the request it sent, untouched.  A refusal that is not the user's `n` never
reads "Denied by the user".

The engine is a stand-in (XWPE_AI_HOST_CMD) that asks for one tool with the row's input and records
the answer on disk.  Needs a build with --enable-ai-agent-host; skips otherwise.
"""
import json
import re

import pytest
from build_config import requires
from gui_owner import box_settled, trace_text
from host_tools import needs
from wpe_driver import (WpeSession, ALT, wait_box_keys, wait_screen, read_pane, pane_logical_lines)
from test_ai_host_dial_and_interrupt import MOCK_PERM, _perm_env

pytestmark = requires("enable-ai-agent-host")

TEXT = "int main(void){return 0;}\n"
PGDN = "\033[6~"
BOX = "diff-box"
OPEN_HINT = "y allow"
PAGES_MAX = 40
BOX_WAIT_S = 30
VERDICT_WAIT_S = 15
FAIL_ENV = "XWPE_TEST_FAULT"
ROW_LOST = "ai-diff-row-lost:1"
NO_ROWS = "ai-write-box-no-rows:1"
DENIED = "Denied by the user"
SCREEN_COLS = 80
BOX_RIGHT_EDGE = 79      # the last column holds the window behind the box (its scrollbar), not the box


def _whole(s):
    return "\n".join(r.rstrip() for r in s.display(drain=0))


def _answer_of(ws):
    """The engine's answer, parsed: behavior, message and updatedInput as it received them."""
    return json.loads((ws / "perm_resp.txt").read_text())["response"]["response"]


def _page_to_open(s, seen):
    """Page down until the key row offers `y`; every page read is kept in seen["all"]."""
    seen["all"] = seen["first"]
    for _ in range(PAGES_MAX):
        if OPEN_HINT in _whole(s):
            break
        s.key(PGDN, delay=0.4)
        seen["all"] += "\n" + _whole(s)
    assert OPEN_HINT in _whole(s), "the box never opened its y key:\n" + _whole(s)


def _ask_box(tmp_path, tool, tool_input, policy, steps=None, files=None, env=None, rows=30, cols=SCREEN_COLS):
    """One hosted turn in which the stand-in asks for `tool` with the Python value `tool_input`.
    The editor's folder is tmp_path/ws and tmp_path/out is a folder beyond it.  When `steps` is given
    the box is expected: once it settled `steps(s, trace, seen)` answers it, `seen["first"]` being its
    first screen.  Returns (trace, answer, pane text, seen, ws)."""
    ws = tmp_path / "ws"
    out = tmp_path / "out"
    ws.mkdir()
    out.mkdir()
    for name, data in (files or {}).items():
        target = ws / name
        if isinstance(data, bytes):
            target.write_bytes(data)
        else:
            target.write_text(data)
    mock = ws / "mock_perm.py"
    mock.write_text(MOCK_PERM % {"tool": tool, "input": repr(tool_input)})
    trace = tmp_path / "h.trace"
    environ = _perm_env(tmp_path, mock, trace, policy=policy)
    environ.update(env or {})
    seen = {}
    with WpeSession(str(ws), TEXT, filename="t.c", env_extra=environ, rows=rows, cols=cols) as s:
        s._drain(0.5)
        s.key(ALT.AI); s.key("g"); s._drain(0.5)
        s.key("use the tool"); s.key("\r", delay=0.8)
        if steps is not None:
            wait_box_keys(s, trace, box_settled(BOX), BOX_WAIT_S)
            seen["first"] = _whole(s)
            steps(s, trace, seen)
        assert wait_screen(s, "PATH", tmo=VERDICT_WAIT_S), "the engine never read the editor's answer"
        pane = "\n".join(pane_logical_lines(read_pane(s)))
        seen["screen"] = "\n".join(s.display())
    return trace_text(trace), _answer_of(ws), pane, seen, ws


def _yes(s, trace, seen):
    s.key("y", delay=0.8)


def _no(s, trace, seen):
    s.key("n", delay=0.8)


def _page_then_yes(s, trace, seen):
    _page_to_open(s, seen)
    s.key("y", delay=0.8)


def _sent(tool_input, answer):
    """H3: the engine is sent back exactly the request it made."""
    assert answer["behavior"] == "allow", answer
    assert answer["updatedInput"] == tool_input, answer


def _diff_rows(screen, old, new):
    """The screen holds `old` on a deleted row and `new` on an added one."""
    assert re.search(r"-\s*" + re.escape(old), screen), "no deleted row for %r:\n%s" % (old, screen)
    assert re.search(r"\+\s*" + re.escape(new), screen), "no added row for %r:\n%s" % (new, screen)


EDIT_NEW = {"file_path": "t.c", "old_string": "return 0;", "new_string": "return NEWTOKEN;"}


# @scenario SC-ai-agent-51
def test_w1_an_edit_under_ask_shows_its_diff_before_y(tmp_path):
    """W1: the user sees the old line and the line the engine will write, not `APPROVE? Edit t.c`."""
    trace, answer, pane, seen, ws = _ask_box(tmp_path, "Edit", EDIT_NEW, "ask", _yes)
    _diff_rows(seen["first"], "int main(void){return 0;}", "int main(void){return NEWTOKEN;}")
    assert "APPROVE" not in seen["first"], seen["first"]
    _sent(EDIT_NEW, answer)


# @scenario SC-ai-agent-51
def test_w2_a_write_under_ask_shows_every_line_of_its_text(tmp_path):
    content = "".join("first%d token\n" % n for n in range(5))
    tool_input = {"file_path": "t.c", "content": content}
    trace, answer, pane, seen, ws = _ask_box(tmp_path, "Write", tool_input, "ask", _yes)
    for n in range(5):
        assert "first%d token" % n in seen["first"], seen["first"]
    _sent(tool_input, answer)


# @scenario SC-ai-agent-51
def test_w3_a_long_write_takes_y_only_after_its_last_row_was_seen(tmp_path):
    content = "".join("long line %d\n" % n for n in range(300))
    tool_input = {"file_path": "t.c", "content": content}

    def steps(s, trace, seen):
        s.key("y", delay=0.8)
        seen["early"] = trace_text(trace)
        assert "long line 299" not in seen["first"], "the first page already holds the last row"
        _page_then_yes(s, trace, seen)

    trace, answer, pane, seen, ws = _ask_box(tmp_path, "Write", tool_input, "ask", steps)
    assert "box diff-box key=Y refused unshown=" in seen["early"], seen["early"]
    assert "long line 299" in seen["all"], "the last row was never on the screen"
    _sent(tool_input, answer)


FORTY = "".join("row %d;\n" % n for n in range(1, 41))


# @scenario SC-ai-agent-51
def test_w4_a_multiedit_shows_both_of_its_distant_hunks(tmp_path):
    tool_input = {"file_path": "big.c", "edits": [
        {"old_string": "row 3;", "new_string": "row THREETOKEN;"},
        {"old_string": "row 38;", "new_string": "row LATETOKEN;"}]}
    trace, answer, pane, seen, ws = _ask_box(tmp_path, "MultiEdit", tool_input, "ask", _page_then_yes,
                                             files={"big.c": FORTY})
    assert "THREETOKEN" in seen["all"] and "LATETOKEN" in seen["all"], seen["all"]
    _sent(tool_input, answer)


# @scenario SC-ai-agent-51
def test_w5_a_notebook_edit_shows_the_cell_its_mode_and_its_source(tmp_path):
    tool_input = {"notebook_path": "n.ipynb", "new_source": "print(1)\nprint(2)\n", "cell_id": "c1",
                  "cell_type": "code", "edit_mode": "replace"}
    trace, answer, pane, seen, ws = _ask_box(tmp_path, "NotebookEdit", tool_input, "ask", _yes)
    for needle in ("cell: c1", "mode: replace", "type: code", "print(1)", "print(2)"):
        assert needle in seen["first"], "%r is not in the box:\n%s" % (needle, seen["first"])
    _sent(tool_input, answer)


NOTEBOOK = json.dumps({"nbformat": 4, "nbformat_minor": 5, "metadata": {}, "cells": [
    {"id": "c0", "cell_type": "markdown", "metadata": {}, "source": ["# title\n"]},
    {"id": "c1", "cell_type": "code", "metadata": {}, "execution_count": None, "outputs": [],
     "source": ["OLDCELL = 1\n", "print(OLDCELL)\n"]}]})


NOTEBOOK_NUL = json.dumps({"nbformat": 4, "nbformat_minor": 5, "metadata": {}, "cells": [
    {"id": "c1", "cell_type": "code", "metadata": {}, "execution_count": None, "outputs": [],
     "source": ["OLDCELL = 1\n", "print('a\u0000b')\n"]}]})


def _notebook_request(**more):
    tool_input = {"notebook_path": "n.ipynb", "new_source": "NEWCELL = 2\n", "cell_id": "c1",
                  "cell_type": "code", "edit_mode": "replace"}
    tool_input.update(more)
    return tool_input


# @scenario SC-ai-agent-137
def test_w5b_a_notebook_edit_shows_the_cell_it_replaces_beside_the_new_one(tmp_path):
    tool_input = _notebook_request()
    trace, answer, pane, seen, ws = _ask_box(tmp_path, "NotebookEdit", tool_input, "ask", _yes,
                                             files={"n.ipynb": NOTEBOOK})
    _diff_rows(seen["first"], "OLDCELL = 1", "NEWCELL = 2")
    assert "print(OLDCELL)" in seen["first"], seen["first"]
    assert "replace cell c1 of" in seen["first"], seen["first"]
    _sent(tool_input, answer)


# @scenario SC-ai-agent-137
@pytest.mark.parametrize("mode, cell, words", [
    ("delete", "c1", "delete cell c1 of"),
    ("insert", "c0", "insert cell c0 of"),
    (None, "c1", "replace cell c1 of"),
    ("", "c1", "replace cell c1 of"),
])
def test_w5e_the_title_says_what_is_done_and_to_which_cell(tmp_path, mode, cell, words):
    """Outside the two sides that are compared, so a diff that folds the cell away, or a delete whose
    new side is empty, still says what the engine will do."""
    tool_input = _notebook_request(cell_id=cell, new_source="")
    tool_input.pop("edit_mode")
    if mode is not None:
        tool_input["edit_mode"] = mode
    trace, answer, pane, seen, ws = _ask_box(tmp_path, "NotebookEdit", tool_input, "ask", _yes,
                                             files={"n.ipynb": NOTEBOOK})
    assert words in seen["first"], seen["first"]
    _sent(tool_input, answer)


# @scenario SC-ai-agent-137
def test_w5c_a_cell_that_is_inserted_has_no_old_side(tmp_path):
    tool_input = _notebook_request(cell_id="c0", edit_mode="insert")
    trace, answer, pane, seen, ws = _ask_box(tmp_path, "NotebookEdit", tool_input, "ask", _yes,
                                             files={"n.ipynb": NOTEBOOK})
    assert "OLDCELL" not in seen["first"], seen["first"]
    assert "NEWCELL = 2" in seen["first"], seen["first"]
    _sent(tool_input, answer)


# @scenario SC-ai-agent-137
@pytest.mark.parametrize("mode", ["delete", "insert", "replace"])
def test_w5f_the_title_reads_what_is_done_in_a_box_of_forty_columns(tmp_path, mode):
    """The title is as wide as the box, and the box is as wide as the screen: at 40 columns the long
    path no longer fits beside the words, so the words come first and the path is what is cut."""
    tool_input = _notebook_request(cell_id="c1", new_source="", edit_mode=mode)
    trace, answer, pane, seen, ws = _ask_box(tmp_path, "NotebookEdit", tool_input, "ask", _yes,
                                             files={"n.ipynb": NOTEBOOK}, cols=40)
    assert "%s cell c1" % mode in seen["first"], seen["first"]
    _sent(tool_input, answer)


# @scenario SC-ai-agent-137
@pytest.mark.parametrize("name, data, why", [
    ("n.ipynb", "this is not json", "not a notebook the editor can read"),
    ("n.ipynb", NOTEBOOK, "no cell of the notebook has that id"),
    (None, None, "the notebook is not there"),
    ("n.ipynb", NOTEBOOK_NUL, "the cell holds a NUL byte"),
])
def test_w5d_a_notebook_that_cannot_be_read_says_so_and_still_asks(tmp_path, name, data, why):
    tool_input = _notebook_request(cell_id="c9" if data == NOTEBOOK else "c1")
    files = {name: data} if name else None
    trace, answer, pane, seen, ws = _ask_box(tmp_path, "NotebookEdit", tool_input, "ask", _yes, files=files)
    assert "the old cell is not shown" in seen["first"], seen["first"]
    assert "NEWCELL = 2" in seen["first"], seen["first"]
    assert "host notebook old cell not shown: " in trace and why in trace, trace
    _sent(tool_input, answer)


# @scenario SC-ai-agent-51
@pytest.mark.parametrize("held", [pytest.param(True, marks=needs("fact:namespaces"), id="sandbox"),
                                  pytest.param(False, id="no-sandbox")])
def test_w8_a_write_beyond_the_workspace_at_auto_shows_the_mark_and_its_text(tmp_path, held):
    target = str(tmp_path / "out" / "w.txt")
    tool_input = {"file_path": target, "content": "OUTSIDETOKEN\n"}
    env = {} if held else {"XWPE_AI_CONTAIN_FORCE": "none"}
    trace, answer, pane, seen, ws = _ask_box(tmp_path, "Write", tool_input, "auto", _yes, env=env)
    assert "outside the workspace" in seen["first"], seen["first"]
    assert "OUTSIDETOKEN" in seen["first"], "the box shows the mark and not the text:\n" + seen["first"]
    if not held:                                 # the engine reaches the place and writes itself
        _sent(tool_input, answer)
        return
    # The engine cannot reach the place: the editor wrote the text shown, and the engine is told that it is done.
    assert answer["behavior"] == "deny" and answer["message"].startswith("This is not an error"), answer
    with open(target) as made:
        assert made.read() == "OUTSIDETOKEN\n"


FROB = {"path": "t.c", "payload": "PAYTOKEN"}


# @scenario SC-ai-agent-51
@pytest.mark.parametrize("policy", ["ask", "edits"])
def test_w9_a_tool_the_editor_does_not_know_shows_every_field(tmp_path, policy):
    trace, answer, pane, seen, ws = _ask_box(tmp_path, "Frob", FROB, policy, _yes)
    assert "PAYTOKEN" in seen["first"], seen["first"]
    assert "APPROVE" not in seen["first"], seen["first"]
    _sent(FROB, answer)


# @scenario SC-ai-agent-51
def test_w9_a_tool_the_editor_does_not_know_passes_at_auto_as_before(tmp_path):
    trace, answer, pane, seen, ws = _ask_box(tmp_path, "Frob", FROB, "auto")
    assert "box diff-box open" not in trace, trace
    assert "auto-approved (auto)" in pane + seen["screen"], seen["screen"]
    _sent(FROB, answer)


# @scenario SC-ai-agent-51
def test_w11_n_in_the_box_is_the_users_no(tmp_path):
    """The user saw the diff and said no: the engine reads "Denied by the user" and the pane the denial."""
    trace, answer, pane, seen, ws = _ask_box(tmp_path, "Edit", EDIT_NEW, "ask", _no)
    assert " Edit " in seen["first"], seen["first"]
    assert "NEWTOKEN" in seen["first"], seen["first"]
    assert answer["behavior"] == "deny" and answer["message"] == DENIED, answer
    assert "denied: Edit" in pane, pane


# @scenario SC-ai-agent-51
@pytest.mark.parametrize("fault", [ROW_LOST, NO_ROWS])
def test_w13_a_box_that_could_not_be_built_is_not_the_users_no(tmp_path, fault):
    """A write whose box has no room or lost a row is refused and the engine is told so, in words
    that are not the user's own answer."""
    tool_input = {"file_path": "t.c", "content": "x\n"}
    trace, answer, pane, seen, ws = _ask_box(tmp_path, "Write", tool_input, "ask", env={FAIL_ENV: fault})
    assert answer["behavior"] == "deny", answer
    assert "could not be shown" in answer["message"], answer
    assert answer["message"] != DENIED, answer
    assert "box diff-box open" not in trace, trace


def _own_write_rows(tmp_path, content):
    """The rows the editor's own write_file shows for `content` into the file t.c of a folder."""
    ws = tmp_path / "ow"        # the same length as the hosted run's "ws": the box is as wide as its path row
    ws.mkdir()
    reply = "TOOL write_file %s\n%s@@END@@TURN@@DONE tried" % (ws / "t.c", content)
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": "ask",
           "XWPE_AI_MOCK_REPLY": reply, "XWPE_AI_TRACE": str(tmp_path / "own.trace")}
    with WpeSession(str(ws), TEXT, env_extra=env, filename="t.c") as s:
        s.key(ALT.AI); s.key("g"); s._drain(0.5)
        s.key("write it"); s.key("\r", delay=0.8)
        wait_box_keys(s, tmp_path / "own.trace", box_settled(BOX), BOX_WAIT_S)
        shown = _whole(s)
        s.key("n", delay=0.8)
    return ws, shown


def _box_rows(shown, marker):
    """The lines of a screen from the one that holds `marker` down to the key row of the box."""
    lines = shown.splitlines()
    first = next(i for i, line in enumerate(lines) if marker in line)
    last = next(i for i, line in enumerate(lines) if OPEN_HINT in line)
    return [line.ljust(SCREEN_COLS)[:BOX_RIGHT_EDGE] for line in lines[first:last + 1]]


# @scenario SC-ai-agent-51
def test_x1_the_hosted_box_has_the_rows_of_the_editors_own_write_box(tmp_path):
    """X1: one box, not a copy of it: the same text, control byte and tab included, gives the same
    rows through the engine's Write and through the editor's own write_file."""
    content = "one\ttab\ntwo\x01ctl\nthree\n"
    own_ws, own_screen = _own_write_rows(tmp_path, content)
    tool_input = {"file_path": "t.c", "content": content}
    trace, answer, pane, seen, ws = _ask_box(tmp_path, "Write", tool_input, "ask", _no)
    assert _box_rows(seen["first"], "-int main") == _box_rows(own_screen, "-int main"), \
        "the hosted box and the editor's own box differ:\n%s\n----\n%s" % (seen["first"], own_screen)
