"""Hosted engine: a write request is read whole, and one the editor cannot show whole is refused.

The engine asks to write a file through a can_use_tool control request.  The editor reads the
request key by key before anyone is asked: Write, Edit, MultiEdit and NotebookEdit have a table of
the keys they carry and their types.  A request with a key the table does not hold, a key of
another type, a missing required key, a NUL inside a text, or a new text an engine that replaces by
pattern would expand (`$&`, "$`", `$'`, `$$`) is refused at every dial, with the reason in the pane
and the same reason sent to the engine, never "Denied by the user".  A request that fits the table
is passed on as it came: the answer carries the engine's own input.

The engine is a stand-in (XWPE_AI_HOST_CMD) that asks for one tool and records the answer on disk.
Needs a build with --enable-ai-agent-host; skips otherwise.
"""
import json
import pytest
from build_config import requires
from wpe_driver import WpeSession, ALT, wait_screen, wait_question_keys, read_pane, pane_logical_lines
from test_ai_host_dial_and_interrupt import MOCK_PERM, _perm_env

pytestmark = requires("enable-ai-agent-host")

TEXT = "int main(void){return 0;}\n"


def _ask(tmp_path, tool, tool_input, policy):
    """One hosted turn in which the stand-in asks for `tool` with the Python value `tool_input`.
    Returns (trace, screen, the engine's answer as a dict with behavior, message, updatedInput)."""
    mock = tmp_path / "mock_perm.py"
    mock.write_text(MOCK_PERM % {"tool": tool, "input": repr(tool_input)})
    trace = tmp_path / "h.trace"
    with WpeSession(str(tmp_path), TEXT, filename="t.c",
                    env_extra=_perm_env(tmp_path, mock, trace, policy=policy)) as s:
        s._drain(0.5)
        s.key(ALT.AI); s.key("g"); s._drain(0.5)
        s.key("use the tool"); s.key("\r", delay=0.8)
        assert wait_screen(s, "PATH", tmo=8), "the engine never read the editor's answer"
        pane = "\n".join(pane_logical_lines(read_pane(s)))
        screen = "\n".join(s.display())
    resp = (tmp_path / "perm_resp.txt").read_text()
    answer = json.loads(resp)["response"]["response"]
    return trace.read_text(), screen + "\n" + pane, answer


def _refused(answer, screen, trace, sentence):
    """The one contract of a refusal: deny, the sentence to the engine, the sentence in the pane,
    no box, and not the user's own no."""
    assert answer["behavior"] == "deny", answer
    assert sentence in answer["message"], answer
    assert "Denied by the user" not in answer["message"], answer
    assert sentence in screen, "the pane does not say why:\n" + screen
    assert "APPROVE" not in screen, "a question was asked about a request that was refused:\n" + screen
    assert "host act refused" in trace, trace


# @scenario SC-ai-agent-51
@pytest.mark.parametrize("policy", ["edits", "auto"])
def test_a_write_with_no_content_is_refused_with_its_reason(tmp_path, policy):
    """W12: Write names a file and no text.  Nothing can be shown, so nothing is asked or allowed."""
    trace, screen, answer = _ask(tmp_path, "Write", {"file_path": "t.c"}, policy)
    _refused(answer, screen, trace,
             "Write's request is not one the editor can show whole (content); nothing was written")


# @scenario SC-ai-agent-51
def test_an_edit_with_a_key_the_editor_does_not_know_is_refused(tmp_path):
    """W7: an Edit that carries a key the editor has no row for would have it sent back unseen."""
    trace, screen, answer = _ask(
        tmp_path, "Edit",
        {"file_path": "t.c", "old_string": "int", "new_string": "long", "extra": "X"}, "edits")
    _refused(answer, screen, trace, 'Edit carries "extra", which the editor cannot show; nothing was written')


# @scenario SC-ai-agent-51
def test_a_text_with_a_nul_inside_is_refused(tmp_path):
    """W7, second half: a NUL ends a C string, so the editor would show less than the engine writes."""
    trace, screen, answer = _ask(
        tmp_path, "Write", {"file_path": "t.c", "content": "a\x00b\n"}, "edits")
    _refused(answer, screen, trace,
             "Write's request is not one the editor can show whole (content); nothing was written")


# @scenario SC-ai-agent-51
@pytest.mark.parametrize("flag", ["true", None, 1, ["x"]], ids=["string", "null", "number", "array"])
def test_a_replace_all_that_is_not_a_boolean_is_refused(tmp_path, flag):
    """A value is tested by its type, never coerced: the string "true" is not a boolean."""
    trace, screen, answer = _ask(
        tmp_path, "Edit",
        {"file_path": "t.c", "old_string": "int", "new_string": "long", "replace_all": flag}, "edits")
    _refused(answer, screen, trace,
             "Edit's request is not one the editor can show whole (replace_all); nothing was written")


# @scenario SC-ai-agent-51
def test_a_multiedit_with_no_edits_or_a_bad_element_is_refused(tmp_path):
    trace, screen, answer = _ask(tmp_path, "MultiEdit", {"file_path": "t.c", "edits": []}, "edits")
    _refused(answer, screen, trace,
             "MultiEdit's request is not one the editor can show whole (edits); nothing was written")
    other = tmp_path / "second"
    other.mkdir()
    trace, screen, answer = _ask(
        other, "MultiEdit",
        {"file_path": "t.c", "edits": [{"old_string": "int", "new_string": "long"},
                                       {"old_string": "main", "new_string": "go", "why": "x"}]}, "edits")
    _refused(answer, screen, trace, 'MultiEdit carries "why", which the editor cannot show; nothing was written')


# @scenario SC-ai-agent-51
@pytest.mark.parametrize("tool", ["Edit", "MultiEdit"])
@pytest.mark.parametrize("new_text", ["a$&b", "a$`b", "a$'b", "a$$b"], ids=["amp", "backquote", "quote", "dollar"])
def test_a_new_text_an_engine_may_expand_is_refused(tmp_path, tool, new_text):
    """The engine's Edit may replace by pattern: `$&` would write the old text, `$$` one dollar.
    The box could not show that text, so the request is refused until the engine is known literal."""
    if tool == "Edit":
        tool_input = {"file_path": "t.c", "old_string": "int", "new_string": new_text}
    else:
        tool_input = {"file_path": "t.c", "edits": [{"old_string": "int", "new_string": new_text}]}
    trace, screen, answer = _ask(tmp_path, tool, tool_input, "edits")
    _refused(answer, screen, trace, "new text holds $&, $`, $' or $$, which the engine may expand; nothing was written")


NO_PATH = [
    ("Write", {"file_path": "", "content": "x\n"}, "file_path"),
    ("Write", {"content": "x\n"}, "file_path"),
    ("Write", {"file_path": 7, "content": "x\n"}, "file_path"),
    ("Edit", {"file_path": "", "old_string": "int", "new_string": "long"}, "file_path"),
    ("MultiEdit", {"file_path": "", "edits": [{"old_string": "int", "new_string": "long"}]}, "file_path"),
    ("NotebookEdit", {"notebook_path": "", "new_source": "x"}, "notebook_path"),
    ("NotebookEdit", {"new_source": "x"}, "notebook_path"),
    ("NotebookEdit", {"notebook_path": ["n.ipynb"], "new_source": "x"}, "notebook_path"),
    ("Write", ["t.c"], "input"),
]


# @scenario SC-ai-agent-51
@pytest.mark.parametrize("tool,tool_input,key", NO_PATH,
                         ids=["write-empty", "write-missing", "write-number", "edit-empty", "multiedit-empty",
                              "notebook-empty", "notebook-missing", "notebook-array", "input-array"])
def test_a_request_with_no_usable_path_is_refused_with_the_sentence(tmp_path, tool, tool_input, key):
    """An empty, missing or wrong-type path is refused by the reader, so the engine reads the table's
    sentence and not the user's own no.  The scope never has to judge a path that is not there."""
    trace, screen, answer = _ask(tmp_path, tool, tool_input, "edits")
    _refused(answer, screen, trace,
             "%s's request is not one the editor can show whole (%s); nothing was written" % (tool, key))


# @scenario SC-ai-agent-51
def test_a_refusal_at_the_ask_dial_is_the_same_sentence_and_no_box(tmp_path):
    """The dial is not asked about a request that was refused: ask says the same as edits and auto."""
    trace, screen, answer = _ask(tmp_path, "Write", {"file_path": "t.c"}, "ask")
    _refused(answer, screen, trace,
             "Write's request is not one the editor can show whole (content); nothing was written")


GOOD = [
    ("Write", {"file_path": "t.c", "content": "x\n"}),
    ("Edit", {"file_path": "t.c", "old_string": "int", "new_string": "long"}),
    ("Edit", {"file_path": "t.c", "old_string": "int", "new_string": "$x ${y} $1 $", "replace_all": True}),
    ("MultiEdit", {"file_path": "t.c", "edits": [{"old_string": "int", "new_string": "long"},
                                                 {"old_string": "main", "new_string": "go", "replace_all": False}]}),
    ("NotebookEdit", {"notebook_path": "n.ipynb", "new_source": "print(1)\n"}),
    ("NotebookEdit", {"notebook_path": "n.ipynb", "new_source": "x", "cell_id": "c1",
                      "cell_type": "code", "edit_mode": "replace"}),
]


# @scenario SC-ai-agent-51
@pytest.mark.parametrize("tool,tool_input", GOOD,
                         ids=["write", "edit", "edit-dollars", "multiedit", "notebook", "notebook-all-keys"])
def test_a_request_that_fits_its_table_is_passed_on_as_it_came(tmp_path, tool, tool_input):
    """The guard against refusing too much: what the table holds is allowed under edits, and the
    answer carries the engine's own input, key for key."""
    trace, screen, answer = _ask(tmp_path, tool, tool_input, "edits")
    assert answer["behavior"] == "allow", (answer, screen)
    assert answer["updatedInput"] == tool_input, answer
    assert "host act refused" not in trace, trace


LARGEST_ASKED_BYTES = 610      # the most the 80x30 pane asks about when nothing is written under the question
NARROW_COLS = 60
SMALL_COMMAND_BYTES = 300       # asked in the pane, not in a box
TOO_NARROW_COLS = 30            # the pane cannot show a 300-byte question in this width (40 still can)
ASKED_NAME_ROOM = 40           # the tool's name and the words round the command in the hosted question


def _narrowed_question(tmp_path, size, cols, asked=True):
    """A hosted Bash question of @size bytes, asked at 80x30, the terminal made @cols wide while it waits,
    then y.  Returns (the screen after the narrowing, the engine's answer).  With @asked false the size
    is one the question cannot show even at 80x30: nothing is asked, and the engine's answer is read."""
    head, end = "printf A > seen;", " printf ZQXTAIL > tail"
    filler = size - ASKED_NAME_ROOM - len(head) - len(end)
    command = head + " true;" * (filler // 6) + " " * (filler % 6) + end
    mock = tmp_path / "mock_perm.py"
    mock.write_text(MOCK_PERM % {"tool": "Bash", "input": repr({"command": command})})
    trace = tmp_path / "h.trace"
    with WpeSession(str(tmp_path), TEXT, filename="t.c",
                    env_extra=_perm_env(tmp_path, mock, trace, policy="ask")) as s:
        s._drain(0.5)
        s.key(ALT.AI); s.key("g"); s._drain(0.5)
        s.key("use the tool"); s.key("\r", delay=0.8)
        if asked:
            assert wait_question_keys(s, tmo=8), "the question was never asked:\n" + "\n".join(s.display(drain=0))
            s.resize(cols, 30)
            screen = "\n".join(s.display(drain=0))
            s.key("y", delay=0.8)
        else:
            screen = ""
        assert wait_screen(s, "PATH", tmo=8), "the engine never read the editor's answer"
    answer = json.loads((tmp_path / "perm_resp.txt").read_text())["response"]["response"]
    return screen, answer


# @scenario SC-ai-agent-51
def test_d1_a_command_shown_whole_after_the_pane_narrows_is_allowed_by_y(tmp_path):
    """D1: a command asked in a box that takes the narrower terminal is shown whole, first and last
    rows, so y allows it."""
    screen, answer = _narrowed_question(tmp_path, LARGEST_ASKED_BYTES, NARROW_COLS)
    assert "printf A > seen" in screen and "ZQXTAIL" in screen, \
        "the command's first or last rows are off the screen:\n" + screen
    assert answer["behavior"] == "allow", answer


# @scenario SC-ai-agent-51
def test_d1_a_question_refused_as_too_long_is_not_the_users_no(tmp_path):
    """D1: the terminal was made so narrow while the question waited that it can no longer show the
    request, so it is refused unanswered.  The engine reads the refusal's sentence, not "Denied by the
    user", which would say the user refused."""
    screen, answer = _narrowed_question(tmp_path, SMALL_COMMAND_BYTES, TOO_NARROW_COLS)
    assert answer["behavior"] == "deny", (answer, screen)
    assert "more than the question can show" in answer["message"], answer
    assert "Denied by the user" not in answer["message"], answer
    assert not (tmp_path / "seen").exists(), "the command ran"


TWICE = "x x\n"


# @scenario SC-ai-agent-51
@pytest.mark.parametrize("policy", ["ask", "edits", "auto"])
def test_w6_an_edit_whose_text_is_not_in_the_file_is_refused_at_every_dial(tmp_path, policy):
    """W6: the box would show a change the file cannot take, so nothing is asked and nothing is allowed."""
    trace, screen, answer = _ask(
        tmp_path, "Edit", {"file_path": "t.c", "old_string": "ABSENTTEXT", "new_string": "y"}, policy)
    _refused(answer, screen, trace, "the text to replace is not in t.c; nothing was written")
    assert "box diff-box open" not in trace, trace


# @scenario SC-ai-agent-51
@pytest.mark.parametrize("policy", ["ask", "edits", "auto"])
def test_w6_an_edit_of_a_text_found_twice_without_replace_all_is_refused(tmp_path, policy):
    (tmp_path / "two.txt").write_text(TWICE)
    trace, screen, answer = _ask(
        tmp_path, "Edit", {"file_path": "two.txt", "old_string": "x", "new_string": "y"}, policy)
    _refused(answer, screen, trace,
             "the text to replace is in two.txt 2 times and the request does not say all; nothing was written")


# @scenario SC-ai-agent-51
def test_w6_an_edit_of_a_file_holding_a_nul_is_refused(tmp_path):
    """The file's text would be cut at the NUL in the box while the engine replaces after it too."""
    (tmp_path / "bin.dat").write_bytes(b"a\x00a\n")
    trace, screen, answer = _ask(
        tmp_path, "Edit", {"file_path": "bin.dat", "old_string": "a", "new_string": "b", "replace_all": True},
        "ask")
    _refused(answer, screen, trace, "bin.dat holds a NUL byte, so the change cannot be shown whole; nothing was written")


# @scenario SC-ai-agent-51
def test_w6_a_write_over_a_file_the_editor_cannot_read_is_refused_not_shown_as_new(tmp_path):
    """A folder (or a pipe) under the name is not a new file: the box must not show an empty old text."""
    (tmp_path / "sub").mkdir()
    trace, screen, answer = _ask(tmp_path, "Write", {"file_path": "sub", "content": "x\n"}, "ask")
    _refused(answer, screen, trace, "sub could not be read to show the change; nothing was written")
