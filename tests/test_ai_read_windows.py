"""The model reads a long file or a long result a window at a time.

A file is read as numbered lines (200 unless the model names a range, with a
note that says how many lines there are and what to ask for next); several
small files come in one turn; a search is capped at 80 lines and can be
pointed at one place; a command's output longer than the bound keeps its head
and its last line, and the whole of it is kept under a number the model can
read back with read_result.  A read or search sent with no argument is
answered, not run.  The same tools answer in the chat's investigation and in
the agent.

Run: WPE_BIN=$PWD/wpe pytest tests/test_ai_read_windows.py (as wpe, never we).
"""
import glob
import os
import stat

import pytest

from build_config import requires
from test_ai_read_scope import (Tree, Server, _agent_run, _config, _env,
                                _screen, SEED, SECRET, BOX_MARK)
from test_ai_changeset import _auto_run, _trace_text, WRITE_REPLY, WORKSPACES
from wpe_driver import WpeSession, ALT, wait_until

pytestmark = requires("enable-ai")

CHAT_POLL_S = 25
LONG_LINES = 500
DEFAULT_WINDOW = 200
GREP_CAP = 80
SEQ_LAST = 9000


def _numbered_file(tree, name="big.txt", lines=LONG_LINES):
    (tree.ws / name).write_text("".join("line %d\n" % n for n in range(1, lines + 1)))


def _chat_run(tree, replies, question="look"):
    """One chat investigation (Alt-A a) against the capturing server; returns
    the TOOL RESULT messages the model was given."""
    server = Server(replies)
    try:
        _config(tree, server, "auto")
        with WpeSession(str(tree.ws), SEED, env_extra=_env(tree), filename="t.c") as s:
            s.key(ALT.AI, delay=0.6); s.key("a", delay=0.6)
            s.key(question, delay=0.1); s.key("\r", delay=1.0)
            assert wait_until(s, lambda: len(server.captured) >= len(replies), CHAT_POLL_S,
                              what="the chat's turns to reach the server"), \
                "%d of %d turns reached the server" % (len(server.captured), len(replies))
            s._drain(0.5)
        return server.results() if server.captured else []
    finally:
        server.close()


def _agent_results(tmp_path, replies, prepare=None):
    tree = Tree(tmp_path)
    if prepare:
        prepare(tree)
    server, boxes, screen, trace, results = _agent_run(tree, replies, "auto", [])
    assert server.done(), "the run did not reach its end:\n" + screen
    return tree, results


# @scenario SC-ai-agent-111
def test_read_file_gives_a_window_of_200_numbered_lines_and_says_what_is_next(tmp_path):
    tree, results = _agent_results(tmp_path, ["TOOL read_file big.txt"], _numbered_file)
    got = results[-1]
    assert "\n1\tline 1\n" in got, got[:200]
    assert "\n200\tline 200\n" in got, got[-300:]
    assert "\n201\t" not in got, "more than the window was given"
    assert "(file has 500 lines; read_file big.txt:201-400 for more)" in got, got[-200:]


# @scenario SC-ai-agent-111
def test_read_file_with_a_range_gives_exactly_those_lines(tmp_path):
    tree, results = _agent_results(tmp_path, ["TOOL read_file big.txt:201-260"], _numbered_file)
    got = results[-1]
    assert "\n201\tline 201\n" in got, got[:200]
    assert "\n260\tline 260" in got, got[-300:]
    assert "\n200\t" not in got and "\n261\t" not in got, "lines outside the range were given"


# @scenario SC-ai-agent-111
def test_read_files_gives_each_file_under_its_own_title(tmp_path):
    def prepare(tree):
        (tree.ws / "a.txt").write_text("AAA-CONTENT\n")
        (tree.ws / "b.txt").write_text("BBB-CONTENT\n")
    tree, results = _agent_results(tmp_path, ["TOOL read_files a.txt b.txt"], prepare)
    got = results[-1]
    assert "==> a.txt <==" in got and "AAA-CONTENT" in got, got
    assert "==> b.txt <==" in got and "BBB-CONTENT" in got, got


# @scenario SC-ai-agent-111
def test_grep_stops_at_80_lines_and_says_so(tmp_path):
    def prepare(tree):
        (tree.ws / "many.txt").write_text("".join("needle %d\n" % n for n in range(300)))
    tree, results = _agent_results(tmp_path, ["TOOL grep needle"], prepare)
    got = results[-1]
    assert got.count("needle ") == GREP_CAP, "%d matching lines:\n%s" % (got.count("needle "), got[-300:])
    assert "more than 80 matching lines" in got and "grep_in" in got, got[-300:]


# @scenario SC-ai-agent-111
def test_grep_in_searches_only_the_place_it_names(tmp_path):
    def prepare(tree):
        (tree.ws / "sub").mkdir()
        (tree.ws / "sub" / "in.txt").write_text("TARGET inside\n")
        (tree.ws / "other.txt").write_text("TARGET outside\n")
    tree, results = _agent_results(tmp_path, ["TOOL grep_in sub TARGET"], prepare)
    got = results[-1]
    assert "TARGET inside" in got and "TARGET outside" not in got, got


# @scenario SC-ai-agent-111
def test_grep_in_a_folder_outside_the_workspace_asks_and_a_no_reads_nothing(tmp_path):
    tree = Tree(tmp_path)
    server, boxes, screen, trace, results = _agent_run(
        tree, ["TOOL grep_in ../out SECRET"], "auto", ["n"])
    assert boxes, "no read box for a search outside the workspace:\n" + screen
    assert BOX_MARK in boxes[0], "the box does not say the read is outside:\n" + boxes[0]
    assert results and results[-1].startswith("TOOL RESULT:\nTOOL ERROR:"), results
    assert SECRET not in results[-1], "a refused search still showed the file:\n" + results[-1]


# @scenario SC-ai-agent-111
def test_output_after_a_NUL_byte_of_a_long_command_is_kept(tmp_path):
    cmd = "printf 'A\\000B-AFTER-NUL'; seq 1 %d" % SEQ_LAST
    tree, results = _agent_results(tmp_path, ["TOOL run_command " + cmd])
    got = results[-1]
    assert "A?B-AFTER-NUL" in got, "the output after the NUL byte was lost:\n" + got[:200]
    files = _spill_files(tree)
    assert len(files) == 1 and "\0" not in open(files[0], errors="replace").read(), files


# @scenario SC-ai-agent-111
def test_output_after_a_NUL_byte_of_a_short_command_is_kept(tmp_path):
    tree, results = _agent_results(tmp_path, ["TOOL run_command printf 'A\\000B-AFTER-NUL'"])
    assert "A?B-AFTER-NUL" in results[-1], results[-1]


def _spill_files(tree):
    return sorted(glob.glob(str(tree.ws / ".local" / "state" / "xwpe" / "ai-tool-results" / "*" / "*.txt")))


# @scenario SC-ai-agent-111
def test_a_long_command_output_keeps_its_last_line_and_the_whole_is_kept(tmp_path):
    cmd = "seq 1 %d; echo FAILED-LAST-LINE" % SEQ_LAST
    tree, results = _agent_results(tmp_path, ["TOOL run_command " + cmd])
    got = results[-1]
    assert got.rstrip().endswith("FAILED-LAST-LINE"), "the last line was lost:\n" + got[-200:]
    assert "bytes omitted; read_result 1:" in got, got[:200] + "\n...\n" + got[-300:]
    files = _spill_files(tree)
    assert len(files) == 1, files
    body = open(files[0]).read()
    assert body.startswith("1\n") and "\n4500\n" in body and body.rstrip().endswith("FAILED-LAST-LINE"), \
        "the kept file does not hold the whole output"
    assert stat.S_IMODE(os.stat(files[0]).st_mode) == 0o600, "the kept file is not private"
    assert stat.S_IMODE(os.stat(os.path.dirname(files[0])).st_mode) == 0o700, "its folder is not private"


SPILL_BYTES_MAX = 4 * 1024 * 1024
HUGE_SEQ_LAST = 1000000


# @scenario SC-ai-agent-111
def test_a_result_over_4_MiB_keeps_the_first_4_MiB_and_says_so(tmp_path):
    # BSD seq (macOS) prints a number of seven digits in the exponent form (1e+06); -f makes both seqs print it whole.
    cmd = "seq -f %%.0f 1 %d" % HUGE_SEQ_LAST
    tree, results = _agent_results(tmp_path, ["TOOL run_command " + cmd])
    files = _spill_files(tree)
    assert len(files) == 1, files
    assert os.path.getsize(files[0]) == SPILL_BYTES_MAX, os.path.getsize(files[0])
    assert "the first 4 MiB are kept: read_result 1:" in results[-1], results[-1][:300]
    assert results[-1].rstrip().endswith(str(HUGE_SEQ_LAST)), \
        "the tail is the command's own last line, not %r" % results[-1][-200:]


# @scenario SC-ai-agent-111
def test_clear_conversation_removes_the_kept_results(tmp_path):
    tree = Tree(tmp_path)
    seen = []

    def then(s, server):
        s._drain(1.5)
        seen.append(list(_spill_files(tree)))
        s.key(ALT.AI, delay=0.6); s.key("n", delay=1.0)
        s._drain(1.0)

    _agent_run(tree, ["TOOL run_command seq 1 %d" % SEQ_LAST], "auto", [], then=then)
    assert seen and seen[0], "the long output was not kept before the clear"
    assert not _spill_files(tree), "Clear conversation left the kept results: %s" % _spill_files(tree)
    leftover = glob.glob(str(tree.ws / ".local" / "state" / "xwpe" / "ai-tool-results" / "*"))
    assert not leftover, "Clear conversation left the run's folder: %s" % leftover


# @scenario SC-ai-agent-111
def test_read_result_gives_the_part_that_was_left_out(tmp_path):
    cmd = "seq 1 %d" % SEQ_LAST
    tree, results = _agent_results(tmp_path, ["TOOL run_command " + cmd, "TOOL read_result 1:4500-4502"])
    got = results[-1]
    assert "4500\t4500\n4501\t4501\n4502\t4502" in got, got


# @scenario SC-ai-agent-111
def test_read_result_reads_only_what_this_run_kept(tmp_path):
    tree, results = _agent_results(tmp_path, ["TOOL read_result 7"])
    assert results[-1].startswith("TOOL RESULT:\nTOOL ERROR:") and "no kept result number 7" in results[-1], results


EMPTY_ARGUMENT_TOOLS = ["read_file", "read_files", "read_result", "grep", "grep_in", "glob"]


# @scenario SC-ai-agent-111
@pytest.mark.parametrize("tool", EMPTY_ARGUMENT_TOOLS)
def test_a_read_or_search_with_no_argument_is_answered_in_the_agent(tmp_path, tool):
    tree, results = _agent_results(tmp_path, ["TOOL " + tool])
    assert "TOOL ERROR: %s needs" % tool in results[-1], results


# @scenario SC-ai-chat-67
@pytest.mark.parametrize("tool", EMPTY_ARGUMENT_TOOLS)
def test_a_read_or_search_with_no_argument_is_answered_in_the_chat(tmp_path, tool):
    results = _chat_run(Tree(tmp_path), ["TOOL " + tool, "the answer"])
    assert results and "TOOL ERROR: %s needs" % tool in results[-1], results


# @scenario SC-ai-chat-67
def test_the_chat_reads_a_window_of_a_file(tmp_path):
    tree = Tree(tmp_path)
    _numbered_file(tree)
    results = _chat_run(tree, ["TOOL read_file big.txt:201-203", "the answer"])
    assert results and "201\tline 201\n202\tline 202\n203\tline 203" in results[-1], results


# @scenario SC-ai-chat-67
def test_the_chat_greps_in_one_place(tmp_path):
    tree = Tree(tmp_path)
    (tree.ws / "sub").mkdir()
    (tree.ws / "sub" / "in.txt").write_text("TARGET inside\n")
    (tree.ws / "other.txt").write_text("TARGET outside\n")
    results = _chat_run(tree, ["TOOL grep_in sub TARGET", "the answer"])
    assert results and "TARGET inside" in results[-1] and "TARGET outside" not in results[-1], results


SPILL_STATES = [("hidden", ".st"), ("visible", "st")]


# @scenario SC-ai-agent-111
@pytest.mark.parametrize("workspace", WORKSPACES)
@pytest.mark.parametrize("state_name", [name for _, name in SPILL_STATES])
def test_the_review_does_not_list_the_kept_results(tmp_path, workspace, state_name):
    """The kept results live in the editor's state folder; when that folder
    is inside the workspace, in a git tree or a plain folder, hidden or not, the
    review still lists only the file the run wrote."""
    reply = (WRITE_REPLY.split("@@TURN@@")[0] % (tmp_path / "t.c")
             + "@@TURN@@TOOL run_command seq 1 %d@@TURN@@DONE rewrote it" % SEQ_LAST)
    env = {"XDG_STATE_HOME": str(tmp_path / state_name)}
    with _auto_run(tmp_path, workspace, reply, env_extra=env) as (s, t, trace):
        screen = "\n".join(s.display())
        text = _trace_text(trace)
    assert os.path.isdir(str(tmp_path / state_name / "xwpe" / "ai-tool-results")), \
        "the long output was not kept:\n" + text[-800:]
    assert "ai-tool-results" not in screen, "the review lists the kept results:\n" + screen
    assert "changeset n=1" in text, "the review does not hold only the written file:\n" + text[-800:]
