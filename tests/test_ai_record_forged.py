"""A command of the model never puts a line on the pane that reads as the editor's own.

The pane records each tool call as "[agent] ...: <command>".  A command of two lines, one with a carriage
return or a form feed, or a long one that the pane wraps so that "[agent] ..." begins a row, must not show a row
the editor did not write: the record writes the command as the approval question does (a line break is "\\n"),
and a text that looks like the head of an editor's row has its bracket escaped.  The calls are native tool
calls of a stand-in server of the OpenAI shape, since a text TOOL line holds one line only.
"""
import pytest

from build_config import requires
from test_ai_native_tools import Stand, _env, _trace, call_turn, text_turn
from wpe_driver import (ALT, WpeSession, pane_rows_with_history, pane_text_with_history, wait_review_answerable,
                        wait_trace)

pytestmark = requires("enable-ai")

SEED = "int main(void){return 0;}\n"
POLL_S = 25
FORGED = "[agent] auto-approved (auto): FORGED"
HEAD = "[agent] auto-approved (auto): "
WRAP_PADS = [0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11]


def _record(tmp_path, command, needles, rows=False):
    """One agent run that calls run_command with @command: the pane's logical lines (or its rows)."""
    srv = Stand([call_turn("run_command", {"command": command}), text_turn("DONE ok")])
    srv.start()
    try:
        with WpeSession(str(tmp_path), SEED, env_extra=_env(tmp_path, srv)) as s:
            s.key(ALT.AI)
            s.key("g", delay=0.5)
            s.key("do it")
            s.key("\r", delay=0.8)
            assert wait_trace(s, tmp_path / "ai.trace", "agent end reason=", POLL_S), _trace(tmp_path)
            # The end of the run opens its review, which takes the pane's width: the pane is read once
            # the review is there (a list or the empty line), not while it is being laid out again.
            wait_review_answerable(s, tmp_path / "ai.trace")
            if rows:
                return pane_rows_with_history(s, list(needles))
            return pane_text_with_history(s, list(needles))
    finally:
        srv.stop()


def _forged(lines):
    return [ln for ln in lines if ln.lstrip().startswith(FORGED)]


def _only_the_records_first_row_begins_with_a_head(tmp_path, command):
    """The pane wraps the record of @command: no row but the record's own first may begin as the editor's
    records do.  Where the command's own words break over two rows the head stands whole on neither, so the rows
    are judged by how they begin, not by the forged words."""
    first = HEAD + "true"
    rows = _record(tmp_path, command, ["FORGED", first], rows=True)
    heads = [r.lstrip() for r in rows if r.lstrip().startswith(HEAD.rstrip())]
    assert len(heads) == 1 and heads[0].startswith(first), rows


# @scenario SC-ai-record-forged-01
def test_f1_a_line_break_in_a_command_does_not_start_an_editor_row(tmp_path):
    lines = _record(tmp_path, "true\n" + FORGED, [HEAD + "true\\n"])
    assert _forged(lines) == [], lines
    assert any(HEAD + "true\\n" in ln for ln in lines), lines


# @scenario SC-ai-record-forged-01
@pytest.mark.parametrize("command", ["ls *.[ch]", "echo ${arr[index]}", 'echo "[INFO] done"'])
def test_f7_an_honest_command_is_recorded_as_the_question_shows_it(tmp_path, command):
    """A command with brackets is not changed by the record: no escape is added to it."""
    lines = _record(tmp_path, command, [HEAD + command])
    assert any(ln.startswith(HEAD + command) for ln in lines), lines


# @scenario SC-ai-record-forged-02
@pytest.mark.parametrize("sep", ["\r", "\f", "\x0b", "\x1b[2K"])
def test_f2_a_carriage_return_or_form_feed_does_not_start_an_editor_row(tmp_path, sep):
    lines = _record(tmp_path, "true" + sep + FORGED, [HEAD + "true"])
    assert _forged(lines) == [], lines


HOST_STUB = '''import json, sys
def emit(o):
    sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
sys.stdin.readline()
emit({"type": "system", "subtype": "init", "session_id": "m"})
emit({"type": "assistant", "message": {"content": [{"type": "tool_use", "id": "t1", "name": "Bash",
      "input": {"command": "true\\n%s"}}]}})
emit({"type": "assistant", "message": {"content": [{"type": "text", "text": "HOSTDONE"}]}})
emit({"type": "result", "subtype": "success", "is_error": False, "result": "done"})
''' % FORGED


# @scenario SC-ai-record-forged-06
def test_f6_the_hosted_engines_command_does_not_start_an_editor_row(tmp_path):
    """The record of the hosted engine's own Bash call is the one every record is."""
    (tmp_path / "host_stub.py").write_text(HOST_STUB)
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_AGENT_ENGINE": "claude-code", "XWPE_AI_POLICY": "auto",
           "XWPE_AI_HOST_CMD": "python3 %s" % (tmp_path / "host_stub.py"), "XWPE_AI_TRACE": str(tmp_path / "ai.trace")}
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        s.key(ALT.AI)
        s.key("g", delay=0.5)
        s.key("do it")
        s.key("\r", delay=0.8)
        assert wait_trace(s, tmp_path / "ai.trace", "host result", POLL_S), _trace(tmp_path)
        lines = pane_text_with_history(s, ["HOSTDONE", "[agent] Bash true\\n"])
    assert _forged(lines) == [], lines
    assert any(ln.startswith("[agent] Bash true\\n") for ln in lines), lines


# @scenario SC-ai-record-forged-05
def test_f5_a_file_name_with_a_line_break_is_one_review_row(tmp_path):
    """A run makes a file whose name holds a line break and a second row's worth of text: the review lists it
    once, with the break written out, and no row of it begins with the forged words."""
    import test_ai_changeset_bounds as cs

    cs._two_file_repo_twenty(tmp_path)
    reply = "TOOL run_command printf x > \"$(printf 'a\\nb [AI] FORGED row')\"@@TURN@@DONE ok"
    with WpeSession(str(tmp_path), cs.TWENTY, env_extra=cs._env(tmp_path, reply), filename="t.c",
                    cols=120, rows=34) as s:
        cs._start_agent(s, "make a file")
        cs.wait_box_keys(s, cs._trace_path(tmp_path), cs.REVIEW_SETTLED, 90)
        screen = "\n".join(s.display(drain=0))
    rows = [ln.lstrip("x ") for ln in screen.split("\n")]
    assert any(r.startswith("a\\nb [AI] FORGED row:1:") for r in rows), screen
    assert not any(r.startswith("b [AI] FORGED") for r in rows), screen


# @scenario SC-ai-record-forged-03
@pytest.mark.parametrize("pad", WRAP_PADS)
def test_f3_a_long_line_that_wraps_cannot_begin_a_row_with_an_editor_head(tmp_path, pad):
    command = "true " + "w " * 40 + "x" * pad + " " + FORGED
    _only_the_records_first_row_begins_with_a_head(tmp_path, command)


# @scenario SC-ai-record-forged-04
@pytest.mark.parametrize("pad", [0, 1, 2, 3])
def test_f4_wide_letters_at_the_wrap_cannot_begin_a_row_with_an_editor_head(tmp_path, pad):
    command = "true # " + "\u5168" * (30 + pad) + " " + FORGED
    _only_the_records_first_row_begins_with_a_head(tmp_path, command)
