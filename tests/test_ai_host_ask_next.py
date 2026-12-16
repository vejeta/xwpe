"""Hosted engine: the refusals and the boxes that the first rows of the hosted write left open.

A request refused for a reason that is not the user's `n` says its reason to the pane and to the
engine, never "Denied by the user" (a `~` path).  A file that is created is asked about even when
it is empty.  A cell id cannot forge a row of the box.  An unknown tool that names two files is
judged on both.  A box that could not be drawn, or a diff that could not be made, is not read as
an answer.  The file by file question of the hooks stops at a box that was not drawn.  An Edit
that would change too much to show is refused with a sentence.

The engine is a stand-in (XWPE_AI_HOST_CMD) that asks for one tool and records the answer on disk.
Needs a build with --enable-ai-agent-host; skips otherwise.
"""
import pytest
from build_config import requires
from wpe_driver import wait_until
from test_ai_host_ask_box import _ask_box, _yes, _sent, DENIED, FAIL_ENV
from test_ai_contain_d185_box import _hook_session, RUN_EDIT
from test_ai_contain_d185_box_fixes import _each_boxes, _wait_each, _end_of_commit, FORMATTED_T
from test_ai_contain_round13 import _hooks
from test_ai_changeset import _trace_text

pytestmark = requires("enable-ai-agent-host")

OUT_FILE = "../out/f2.txt"
BOX_OPEN = "box diff-box open"
NOT_DRAWN = "ai-write-box-not-drawn"
NO_SEGMENTS = "ai-diff-no-segments"
EACH_NOT_DRAWN = "ai-hook-each-not-shown"
EDIT_CHANGED_MAX = 1024 * 1024


def _not_the_users_no(answer, pane, words):
    """The contract of a refusal the user did not make: deny, `words` to the engine and in the pane."""
    assert answer["behavior"] == "deny", answer
    assert words in answer["message"], answer
    assert answer["message"] != DENIED, answer
    assert words in pane, "the pane does not say why:\n" + pane
    assert "denied: " not in pane, "the pane calls it the user's no:\n" + pane


# @scenario SC-ai-agent-51
@pytest.mark.parametrize("tool,tool_input", [
    ("Write", {"file_path": "~/probe.txt", "content": "x\n"}),
    ("Frob", {"path": "~/probe.txt", "payload": "x"}),
], ids=["write", "frob"])
@pytest.mark.parametrize("policy", ["ask", "edits", "auto"])
def test_n1_a_home_path_is_refused_with_its_reason_not_as_the_users_no(tmp_path, tool, tool_input, policy):
    """N1: the engine reads the sentence and the pane says it; the user pressed nothing."""
    trace, answer, pane, seen, ws = _ask_box(tmp_path, tool, tool_input, policy)
    _not_the_users_no(answer, pane + seen["screen"], "%s names ~/probe.txt" % tool)
    assert BOX_OPEN not in trace, trace


# @scenario SC-ai-agent-51
def test_n2_a_new_empty_file_is_asked_about_at_ask(tmp_path):
    """N2: creating a file is a change, whatever the text: the box opens for an empty Write to a new name."""
    tool_input = {"file_path": "fresh.txt", "content": ""}
    trace, answer, pane, seen, ws = _ask_box(tmp_path, "Write", tool_input, "ask", _yes)
    # The box row shows the whole absolute path, wrapped at the box width,
    # so the name can be split across rows: the trace says the box opened.
    assert BOX_OPEN in trace, trace
    _sent(tool_input, answer)


# @scenario SC-ai-agent-51
def test_n2_an_empty_write_over_an_empty_file_that_is_there_is_not_asked(tmp_path):
    """The guard of the owner's rule: nothing over nothing, in a file that exists, is no change, no box."""
    tool_input = {"file_path": "empty.txt", "content": ""}
    trace, answer, pane, seen, ws = _ask_box(tmp_path, "Write", tool_input, "ask", files={"empty.txt": ""})
    assert BOX_OPEN not in trace, trace
    _sent(tool_input, answer)


# @scenario SC-ai-agent-51
def test_n3_a_newline_in_a_cell_id_cannot_forge_a_row_of_the_box(tmp_path):
    """N3: the id shows as one row with the newline escaped; no row starts with the forged field."""
    tool_input = {"notebook_path": "n.ipynb", "new_source": "x\n", "cell_id": "c1\nmode: replace",
                  "edit_mode": "delete"}
    trace, answer, pane, seen, ws = _ask_box(tmp_path, "NotebookEdit", tool_input, "ask", _yes)
    rows = [line.strip() for line in seen["first"].splitlines()]
    assert not [r for r in rows if r.startswith("mode: replace")], "a forged row is in the box:\n" + seen["first"]
    assert "cell: c1\\nmode: replace" in seen["first"], seen["first"]
    assert "mode: delete" in seen["first"], seen["first"]
    _sent(tool_input, answer)


# @scenario SC-ai-agent-51
@pytest.mark.parametrize("policy", ["ask", "edits", "auto"])
def test_n4_a_second_path_beyond_the_workspace_decides_for_an_unknown_tool(tmp_path, policy):
    """N4: file_path inside, path outside: the outside one is judged and marked, at every dial."""
    tool_input = {"file_path": "t.c", "path": OUT_FILE, "payload": "PAYTOKEN"}
    trace, answer, pane, seen, ws = _ask_box(tmp_path, "Frob", tool_input, policy, _yes)
    assert "outside the workspace" in seen["first"], "the outside path is not marked:\n" + seen["first"]
    assert "PAYTOKEN" in seen["first"], seen["first"]
    _sent(tool_input, answer)


# @scenario SC-ai-agent-51
def test_n4_two_paths_inside_the_workspace_pass_at_auto_as_before(tmp_path):
    """The guard against asking too much: both paths inside, at auto, no box."""
    tool_input = {"file_path": "t.c", "path": "u.c", "payload": "x"}
    trace, answer, pane, seen, ws = _ask_box(tmp_path, "Frob", tool_input, "auto")
    assert BOX_OPEN not in trace, trace
    _sent(tool_input, answer)


# @scenario SC-ai-agent-51
@pytest.mark.parametrize("fault,trace_line", [
    (NOT_DRAWN, "agent write box not shown"),
    (NO_SEGMENTS, "agent write box has no diff"),
], ids=["box-not-drawn", "no-diff"])
def test_n5_a_box_that_was_not_shown_is_not_the_users_no(tmp_path, fault, trace_line):
    """N5: the two exits of the write box that no earlier row reached.  Mutations: the not-shown key read as
    the user's no; the branch for two texts that differ and have no diff removed."""
    tool_input = {"file_path": "t.c", "content": "x\n"}
    trace, answer, pane, seen, ws = _ask_box(tmp_path, "Write", tool_input, "ask", env={FAIL_ENV: fault})
    assert answer["behavior"] == "deny", answer
    assert "could not be shown" in answer["message"], answer
    assert answer["message"] != DENIED, answer
    assert trace_line in trace, trace
    assert BOX_OPEN not in trace, trace


HOOK_THREE = ("#!/bin/sh\nprintf 'int  x ;\\n' > t.c\nprintf 'int  s ;\\n' > u.c\nprintf 'int  w ;\\n' > v.c\n"
              "git add t.c u.c v.c\n")
EACH_NOT_SHOWN_TRACE = "changeset hook each box not shown"


# @scenario SC-ai-agent-51
def test_n6_the_file_by_file_question_stops_at_a_box_that_was_not_drawn(tmp_path):
    """N6: the second file's box cannot be drawn: the questions stop there, with their reason, and
    the third file is not asked.  Mutation: the loop goes on after the box that was not drawn."""
    ws = tmp_path / "ws"
    _hooks(ws, {"pre-commit": HOOK_THREE})
    seen = {}

    def steps(s, trace):
        s.key("f", delay=1.0)
        _wait_each(s, trace, 1)
        s.key("y", delay=1.0)
        assert wait_until(s, lambda: EACH_NOT_SHOWN_TRACE in _trace_text(trace), 30, what="the stop"), \
            "the question did not stop with its reason:\n" + _trace_text(trace)[-500:]
        _end_of_commit(s, trace)
        seen["boxes"] = _each_boxes(trace)

    _hook_session(tmp_path, ws, RUN_EDIT, steps, more={FAIL_ENV: EACH_NOT_DRAWN})
    assert seen["boxes"] == 1, "a box was put up after the one that was not drawn: %d boxes" % seen["boxes"]
    assert (ws / "t.c").read_text() == FORMATTED_T, "the file answered yes was not applied"


# @scenario SC-ai-agent-51
def test_n8_an_edit_that_changes_more_than_the_limit_is_refused_with_a_sentence(tmp_path):
    """N8: a one-letter old text replaced everywhere by a long text would make a box of any size."""
    tool_input = {"file_path": "big.txt", "old_string": "a", "new_string": "b" * 300, "replace_all": True}
    trace, answer, pane, seen, ws = _ask_box(tmp_path, "Edit", tool_input, "ask",
                                             files={"big.txt": "a" * 5000 + "\n"})
    assert answer["behavior"] == "deny", answer
    assert "too big to show" in answer["message"], answer
    assert "%d bytes" % EDIT_CHANGED_MAX in answer["message"], answer
    assert answer["message"] != DENIED, answer
    assert BOX_OPEN not in trace, trace
    assert "too big to show" in pane + seen["screen"], pane


# @scenario SC-ai-agent-51
def test_n8_an_edit_inside_the_limit_still_gets_its_box(tmp_path):
    """The guard against refusing too much: a change of a few hundred bytes is shown and asked."""
    tool_input = {"file_path": "big.txt", "old_string": "a", "new_string": "b" * 30, "replace_all": True}
    trace, answer, pane, seen, ws = _ask_box(tmp_path, "Edit", tool_input, "ask", _yes,
                                             files={"big.txt": "a" * 20 + "\n"})
    _sent(tool_input, answer)
