"""One workspace scope for every tool the assistant has: reads ask beyond it.

The assistant's reach is the workspace.  A path outside it, for a read as for
a write, is judged by one function (links followed), and the permission dial
decides only how much is asked about work inside the scope, never how wide the
scope is:

* read_file, list_dir, grep and glob run unasked inside the workspace, below
  the project's include directories, below the roots written in xwperc
  (AIReadRoots) and below folders the user opened in this session;
* anywhere else they ask with a box, at every dial, auto included: "y" lets
  that read through, "f" lets it through and opens the folder for the session
  (the Alt-A header shows it and the menu withdraws it), "n" gives the model an
  error that names the folder;
* a search never follows a link that leads out of the folder it started in,
  and its result says how many it left alone;
* the hosted engine's tools go through the same judge: a Read outside asks, a
  Write outside shows the marked box, whatever the dial, and the CLI is no
  longer launched with the permission bypass.

What the model reads is taken from a capturing OpenAI-compatible server on
127.0.0.1, so the rows assert on the TOOL RESULT message the editor really
sent.  Every home is the test's own workdir: nothing here reads the real one.
"""
import json
import os
import threading

import tool_result
import time
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path

import pytest
import deep_folder
from build_config import requires
from host_tools import needs
from wpe_driver import (WpeSession, ALT, WPE_BIN, read_box,
                        wait_screen, wait_until)

# The picker draws each folder in a row as wide as the screen lets its box be,
# and a folder that does not fit is cut so that its end stays (e_ai_pick, a
# list of folders).  The box-only row is judged on what the picker shows of
# the folder: its last PICKER_TAIL_COLS characters, which is the whole path
# when the screen holds it.  The screen holds the path elsewhere too (the
# pane's own line), so the picker's own text is read, not the whole screen.
PICKER_TITLE = "Read folders (Enter withdraws)"
PICKER_TAIL_COLS = 24

SEED = "int main(void){return 0;}\n"
SECRET = "SECRET-IN-OUT-7141"
BOX_TITLE = "Allow this read?"
BOX_MARK = "Read outside the workspace"
DENIED_RESULT = "the user did not allow reading"
SKIPPED_NOTE = "leading outside the folder searched"
DIALS = ["ask", "edits", "auto"]
RUN_POLL_S = 25
RUN_TURN_S = 0.3                   # how often a run's box and end are looked for


pytestmark = requires("enable-ai")
needs_host = requires("enable-ai-agent-host")


class Tree:
    """A workspace and the folders around it, in one temporary path.

    The editor starts in `ws` (its workspace and its HOME); `out` is a sibling
    holding a secret, `elsewhere` a second sibling; `vendor` inside the
    workspace is a link that leads to `out`."""

    def __init__(self, tmp_path):
        self.root = tmp_path
        self.ws = tmp_path / "ws"
        self.out = tmp_path / "out"
        self.other = tmp_path / "elsewhere"
        for d in (self.ws, self.out, self.other):
            d.mkdir()
        (self.ws / "in.txt").write_text("INSIDE-TEXT\n")
        (self.out / "a.txt").write_text(SECRET + " a\n")
        (self.out / "b.txt").write_text(SECRET + " b\n")
        (self.other / "e.txt").write_text("ELSEWHERE-TEXT\n")

    def link_vendor(self):
        os.symlink(str(self.out), str(self.ws / "vendor"))

    def seed_xwperc(self, lines):
        cfg = self.ws / ".config" / "xwpe"
        cfg.mkdir(parents=True, exist_ok=True)
        (cfg / "xwperc").write_text("[Programming]\n" + "".join(l + "\n" for l in lines))

    def xwperc(self):
        return (self.ws / ".config" / "xwpe" / "xwperc").read_text()

    def trace(self):
        t = self.root / "ai.trace"
        return t.read_text() if t.exists() else ""


class Server:
    """A capturing OpenAI-compatible server: turn n answers replies[n], every
    later turn answers DONE.  `captured` holds each request body."""

    def __init__(self, replies):
        self.captured = []
        self.expected = len(replies) + 1
        owner = self

        class H(BaseHTTPRequestHandler):
            def log_message(self, *a):
                pass

            def do_GET(self):
                b = json.dumps({"object": "list", "data": [{"id": "m"}]}).encode()
                self.send_response(200)
                self.send_header("Content-Length", str(len(b)))
                self.end_headers()
                self.wfile.write(b)

            def do_POST(self):
                n = int(self.headers.get("Content-Length", 0))
                owner.captured.append(self.rfile.read(n).decode("utf-8", "replace"))
                turn = len(owner.captured) - 1
                content = replies[turn] if turn < len(replies) else "DONE finished"
                body = (('data: {"choices":[{"delta":{"content":%s}}]}\n\n'
                         % json.dumps(content)).encode() + b'data: [DONE]\n\n')
                self.send_response(200)
                self.send_header("Content-Type", "text/event-stream")
                self.end_headers()
                self.wfile.write(body)

        self.srv = HTTPServer(("127.0.0.1", 0), H)
        self.port = self.srv.server_address[1]
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()

    def done(self):
        return len(self.captured) >= self.expected

    def close(self):
        self.srv.shutdown()
        self.srv.server_close()

    def results(self):
        """Every TOOL RESULT message of the last request, in order."""
        msgs = json.loads(self.captured[-1])["messages"]
        return [tool_result.plain(m["content"]) for m in msgs
                if m.get("role") == "user" and tool_result.is_result(m["content"])]


def _screen(s):
    return "\n".join(s.display(drain=0.2))


def _env(tree, extra=None):
    env = {"XWPE_AI_ENABLE": "1", "OPENAI_API_KEY": "x",
           "XWPE_AI_TRACE": str(tree.root / "ai.trace")}
    env.update(extra or {})
    return env


def _config(tree, server, policy, extra_lines=()):
    tree.seed_xwperc(["AIBackend : 1",
                      "AIEndpoint : http://127.0.0.1:%d/v1" % server.port,
                      "AIModel : m", "AIPolicy : %s" % policy] + list(extra_lines))


def _answer_boxes(s, server, answers, poll=RUN_POLL_S):
    """Drive a run: press the next of `answers` whenever the read box shows,
    until the server has seen every turn.  A box with no answer left is
    denied and counted.  Returns the screens the box was seen on."""
    boxes = []

    def answer_a_box_or_see_the_end():
        scr = "\n".join(s.display(drain=0))
        if BOX_TITLE in scr:
            boxes.append(scr)
            s.key(answers.pop(0) if answers else "n", delay=0.8)
            return False
        return server.done()
    assert wait_until(s, answer_a_box_or_see_the_end, poll,
                      what="the server to see every turn", turn_s=RUN_TURN_S), \
        "the run never reached its last turn:\n" + _screen(s)
    s._drain(1.0)
    return boxes


def _agent_run(tree, replies, policy, answers, extra_lines=(), filename="t.c",
               goal="inspect", then=None, env_extra=None, first_run_turns=None):
    """One agent run (Alt-A g) against the capturing server.  Returns the
    server, the boxes seen, the final screen and the trace.  `then(s, server)`
    may drive more of the same session before it closes; `env_extra` adds to
    the editor's environment (a test hook).  `first_run_turns` is how many
    requests the first run makes when `replies` holds those of a second run
    too (the wait for the run's end counts to that, not to all the replies)."""
    server = Server(replies)
    if first_run_turns is not None:
        server.expected = first_run_turns
    try:
        _config(tree, server, policy, extra_lines)
        with WpeSession(str(tree.ws), SEED, env_extra=_env(tree, env_extra),
                        filename=filename) as s:
            s.key(ALT.AI, delay=0.6); s.key("g", delay=0.6)
            s.key(goal, delay=0.1); s.key("\r", delay=1.0)
            boxes = _answer_boxes(s, server, list(answers))
            if then:
                then(s, server)
            screen = _screen(s)
        trace = tree.trace()
        results = server.results() if server.captured else []
        return server, boxes, screen, trace, results
    finally:
        server.close()


# --- read_file outside asks at every dial ---------------------------------------

# @scenario SC-ai-agent-79
@pytest.mark.parametrize("policy", DIALS)
def test_read_file_outside_the_workspace_asks_at_every_dial(tmp_path, policy):
    tree = Tree(tmp_path)
    path = str(tree.out / "a.txt")
    server, boxes, screen, trace, results = _agent_run(
        tree, ["TOOL read_file %s" % path], policy, ["y"])
    assert boxes, "no read box for a file outside the workspace under %s:\n%s" % (policy, screen)
    assert BOX_MARK in boxes[0], "the box does not say the read is outside:\n" + boxes[0]
    assert "agent read outside workspace read_file %s -> once" % path in trace, trace
    assert results and SECRET in results[-1], \
        "after yes the model did not read the file:\n%s" % results


# @scenario SC-ai-agent-79
def test_yes_once_does_not_open_the_next_file(tmp_path):
    tree = Tree(tmp_path)
    a, b = str(tree.out / "a.txt"), str(tree.out / "b.txt")
    server, boxes, screen, trace, results = _agent_run(
        tree, ["TOOL read_file %s" % a, "TOOL read_file %s" % b], "auto", ["y", "n"])
    assert len(boxes) == 2, "the second file of the same folder was not asked about:\n%s" % boxes
    assert SECRET in results[-2], results
    assert DENIED_RESULT in results[-1] and SECRET not in results[-1], results


# --- a folder opened for the session --------------------------------------------

# @scenario SC-ai-agent-80
def _withdraw_run(tmp_path):
    """The run of the two rows below: the agent reads two files of a folder
    outside the workspace, the user opens the folder with "this folder", then
    withdraws it through Alt-A > Read folders.  Returns the tree, the first
    file, what the screens showed (state), the boxes, the final screen, the
    trace and what the model read."""
    tree = Tree(tmp_path)
    a, b = str(tree.out / "a.txt"), str(tree.out / "b.txt")
    state = {}

    def withdraw(s, server):
        s.key(ALT.AI, delay=0.6)
        state["menu"] = _screen(s)
        s.key("r", delay=0.8)                       # Read folders
        state["picker"] = _screen(s)
        state["picker_box"] = read_box(s, PICKER_TITLE)
        s.key("\r", delay=0.8)                      # Enter withdraws the folder
        s.key(ALT.AI, delay=0.6)
        state["menu_after"] = _screen(s)
        s.key("\033", delay=0.4)

    server, boxes, screen, trace, results = _agent_run(
        tree, ["TOOL read_file %s" % a, "TOOL read_file %s" % b], "ask", ["f"], then=withdraw)
    return tree, a, state, boxes, screen, trace, results


# @scenario SC-ai-agent-80
def test_the_read_folders_picker_shows_the_tail_of_the_folder(tmp_path):
    tree, _, state, _, _, _, _ = _withdraw_run(tmp_path)
    assert str(tree.out)[-PICKER_TAIL_COLS:] in state["picker_box"], \
        "the picker does not show which folder this is:\n" + state["picker"]


# @scenario SC-ai-agent-80
def test_yes_for_this_folder_opens_it_and_the_menu_withdraws_it(tmp_path):
    tree, a, state, boxes, screen, trace, results = _withdraw_run(tmp_path)
    assert len(boxes) == 1, "the folder was asked about twice:\n%s" % boxes
    assert SECRET in results[-1] and SECRET in results[-2], results
    assert "agent read outside workspace read_file %s -> folder" % a in trace, trace
    assert "reads: 1 folder" in screen or "Read folders: 1" in state["menu"], \
        "the folder is not shown in the assistant's status:\n" + state["menu"]
    assert "Read folders" in state["menu"], state["menu"]
    assert str(tree.out)[-PICKER_TAIL_COLS:] in state["picker_box"], \
        "the picker does not list the folder:\n" + state["picker"]
    assert "Read folders" not in state["menu_after"], \
        "the folder is still open after it was withdrawn:\n" + state["menu_after"]
    assert "agent read folder withdrawn %s" % tree.out in tree.trace()


FIRST_RUN_TURNS = 2        # a read and its DONE
SECOND_RUN_TURNS = 2       # the read of the other file and its DONE


# @scenario SC-ai-agent-80
def test_a_withdrawn_folder_asks_again(tmp_path):
    tree = Tree(tmp_path)
    a, b = str(tree.out / "a.txt"), str(tree.out / "b.txt")

    def withdraw_then_read(s, server):
        s.key(ALT.AI, delay=0.6); s.key("r", delay=0.8); s.key("\r", delay=0.8)
        server.expected = len(server.captured) + SECOND_RUN_TURNS
        s.key(ALT.AI, delay=0.6); s.key("g", delay=0.6)
        s.key("again", delay=0.1); s.key("\r", delay=1.0)
        boxes = _answer_boxes(s, server, ["n"])
        withdraw_then_read.boxes = boxes

    server, boxes, screen, trace, results = _agent_run(
        tree, ["TOOL read_file %s" % a, "DONE first", "TOOL read_file %s" % b, "DONE second"],
        "ask", ["f"], then=withdraw_then_read, first_run_turns=FIRST_RUN_TURNS)
    assert len(boxes) == 1, boxes
    assert getattr(withdraw_then_read, "boxes", []), \
        "after the folder was withdrawn a read in it did not ask:\n" + screen


# --- a folder kept for every session ---------------------------------------------

def _kept_line(tree):
    return [ln for ln in tree.xwperc().split("\n") if ln.startswith("AIReadRoots")]


# @scenario SC-ai-agent-80b
def test_always_keeps_the_folder_for_the_next_sessions_and_the_menu_takes_it_back(tmp_path):
    """a in the read box: the next file there is not asked about, the folder is in the user's own options file, a
    new editor asks nothing, and Alt-A r takes it out of the file again."""
    tree = Tree(tmp_path)
    a, b = str(tree.out / "a.txt"), str(tree.out / "b.txt")
    server, boxes, screen, trace, results = _agent_run(
        tree, ["TOOL read_file %s" % a, "TOOL read_file %s" % b], "ask", ["a"])
    assert len(boxes) == 1 and "a always" in boxes[0], boxes
    assert SECRET in results[-1] and SECRET in results[-2], results
    assert "agent read outside workspace read_file %s -> always" % a in trace, trace
    kept = _kept_line(tree)
    assert kept == ["AIReadRoots : %s" % tree.out], kept
    state = {}

    def withdraw(s, server):
        s.key(ALT.AI, delay=0.6); s.key("r", delay=0.8)
        state["picker"] = read_box(s, PICKER_TITLE)
        s.key("\r", delay=0.8)

    server, boxes, screen, trace, results = _agent_run(
        tree, ["TOOL read_file %s" % b], "auto", [], extra_lines=kept, then=withdraw)
    assert boxes == [] and SECRET in results[-1], "the next session asked:\n%s" % boxes
    assert "(always)" in state["picker"], state["picker"]
    assert _kept_line(tree) in ([], ["AIReadRoots :"]), "the folder is still kept: %s" % _kept_line(tree)


# @scenario SC-ai-agent-80b
def test_a_folder_that_holds_the_home_cannot_be_kept(tmp_path):
    """The folder above the home holds the user's keys: the box offers this read or no, nothing wider."""
    tree = Tree(tmp_path)
    (tmp_path / "f.txt").write_text("BESIDE\n")
    server, boxes, screen, trace, results = _agent_run(
        tree, ["TOOL read_file %s/f.txt" % tmp_path], "ask", ["n"])
    assert "y once" in boxes[0] and "f this folder" not in boxes[0] and "always" not in boxes[0], boxes[0]
    assert _kept_line(tree) == [], _kept_line(tree)


# --- No gives the model the error -----------------------------------------------

# @scenario SC-ai-agent-81
def test_no_gives_the_model_an_error_naming_the_folder(tmp_path):
    tree = Tree(tmp_path)
    path = str(tree.out / "a.txt")
    server, boxes, screen, trace, results = _agent_run(
        tree, ["TOOL read_file %s" % path], "auto", ["n"])
    assert boxes, screen
    assert results, "no tool result reached the model"
    assert results[-1].startswith("TOOL RESULT:\nTOOL ERROR: ") and DENIED_RESULT in results[-1], results
    assert SECRET not in results[-1], "the file was read after no:\n%s" % results
    assert "[agent] denied: read_file %s" % path in screen or \
        "agent deny read_file %s" % path in trace, trace


# --- links a walk does not follow -----------------------------------------------

# @scenario SC-ai-agent-82
@pytest.mark.parametrize("tool,arg", [("grep", SECRET), ("glob", "*.txt"), ("list_dir", ".")])
def test_a_search_skips_a_link_leading_out_and_says_so(tmp_path, tool, arg):
    tree = Tree(tmp_path)
    tree.link_vendor()
    server, boxes, screen, trace, results = _agent_run(
        tree, ["TOOL %s %s" % (tool, arg)], "auto", [])
    assert not boxes, "a search inside the workspace asked:\n" + boxes[0]
    assert results, "no result for %s" % tool
    assert SECRET not in results[-1], \
        "%s followed the link out and read the secret:\n%s" % (tool, results[-1])
    assert "1 link was not followed" in results[-1] or SKIPPED_NOTE in results[-1], \
        "%s did not say it left a link alone:\n%s" % (tool, results[-1])


# @scenario SC-ai-agent-82
def test_a_search_inside_the_workspace_with_no_link_says_nothing_about_links(tmp_path):
    tree = Tree(tmp_path)
    server, boxes, screen, trace, results = _agent_run(
        tree, ["TOOL grep INSIDE-TEXT"], "auto", [])
    assert not boxes, boxes
    assert "in.txt" in results[-1], results
    assert SKIPPED_NOTE not in results[-1], results


# @scenario SC-ai-agent-82
@pytest.mark.parametrize("tool,arg", [("list_dir", "."), ("grep", "INSIDE-TEXT"), ("glob", "*.txt")])
def test_a_search_stays_in_the_workspace_below_the_editors_folder(tmp_path, tool, arg):
    """The editor was started in a parent folder of the file it edits: the
    workspace is the file's folder and a search begins there, so it reads
    nothing of the parent and has nothing to ask."""
    tree = Tree(tmp_path)
    (tree.ws / "sub").mkdir()
    (tree.ws / "sub" / "deep.txt").write_text("INSIDE-TEXT deep\n")
    server, boxes, screen, trace, results = _agent_run(
        tree, ["TOOL %s %s" % (tool, arg)], "auto", [], filename="sub/t.c")
    assert not boxes, "%s inside the workspace asked:\n%s" % (tool, boxes[0])
    assert "deep.txt" in results[-1], results
    assert "in.txt" not in results[-1], "%s read the folder above:\n%s" % (tool, results)


# @scenario SC-ai-agent-82
@pytest.mark.parametrize("call", ["list_dir ..", "grep_in .. INSIDE-TEXT"])
def test_a_search_that_names_the_folder_above_the_workspace_asks(tmp_path, call):
    """The same start, and the model names the parent folder: that is beyond
    the workspace, though the editor itself was started there."""
    tree = Tree(tmp_path)
    (tree.ws / "sub").mkdir()
    server, boxes, screen, trace, results = _agent_run(
        tree, ["TOOL " + call], "auto", ["n"], filename="sub/t.c")
    assert boxes, "%s did not ask:\n%s" % (call, screen)
    assert DENIED_RESULT in results[-1], results


# --- inside the scope nothing is asked (guards) ----------------------------------

# @scenario SC-ai-agent-83
@pytest.mark.parametrize("policy", DIALS)
def test_reads_inside_the_workspace_are_not_asked_at_any_dial(tmp_path, policy):
    tree = Tree(tmp_path)
    inside = str(tree.ws / "in.txt")
    server, boxes, screen, trace, results = _agent_run(
        tree, ["TOOL read_file %s" % inside, "TOOL list_dir .", "TOOL grep INSIDE", "TOOL glob *.txt"],
        policy, [])
    assert not boxes, "a read inside the workspace asked under %s:\n%s" % (policy, boxes[0])
    assert "INSIDE-TEXT" in results[-4], results
    assert "in.txt" in results[-3] and "in.txt" in results[-1], results


# --- the project's include path and the roots in xwperc --------------------------

# @scenario SC-ai-agent-84
def test_include_directories_and_configured_roots_are_read_unasked(tmp_path):
    tree = Tree(tmp_path)
    inc = str(tree.out)
    root = str(tree.other)
    (tmp_path / "f.txt").write_text("BESIDE\n")
    server, boxes, screen, trace, results = _agent_run(
        tree,
        ["TOOL read_file %s/a.txt" % inc, "TOOL read_file %s/e.txt" % root,
         "TOOL read_file %s/f.txt" % tmp_path],
        "auto", ["n"],
        extra_lines=["IncludePath : %s" % inc, "AIReadRoots : %s" % root])
    assert SECRET in results[-3], "the project's include directory asked or was refused:\n%s" % results
    assert "ELSEWHERE-TEXT" in results[-2], "a root from xwperc asked or was refused:\n%s" % results
    assert len(boxes) == 1 and DENIED_RESULT in results[-1], \
        "a folder that is neither declared nor granted did not ask exactly once:\n%s" % boxes


# @scenario SC-ai-agent-84
def test_the_root_folder_is_never_a_grant(tmp_path):
    """A root of "/" in xwperc or in the include path would open every file:
    it opens nothing, and a read box about a path in "/" offers no folder."""
    tree = Tree(tmp_path)
    path = str(tree.out / "a.txt")
    server, boxes, screen, trace, results = _agent_run(
        tree, ["TOOL read_file %s" % path, "TOOL list_dir /"], "auto", ["n", "n"],
        extra_lines=["IncludePath : /", "AIReadRoots : /"])
    assert len(boxes) == 2, \
        "a root of / let a read outside the workspace through unasked:\n%s" % boxes
    assert DENIED_RESULT in results[-2] and SECRET not in results[-2], results
    assert "f this folder" in boxes[0], boxes[0]
    assert "f this folder" not in boxes[1] and "this folder: /" not in boxes[1], \
        "the box offered to open the whole disk:\n" + boxes[1]


def _folder_xwperc(tree, lines):
    """A start folder's own xwperc, beside the file the editor opens: what
    arrives with a cloned or unpacked project."""
    (tree.ws / "xwperc").write_text("[Programming]\n" + "".join(l + "\n" for l in lines))


# @scenario SC-ai-agent-84
def test_include_path_from_a_folder_is_not_a_read_grant(tmp_path):
    """A project folder's xwperc names IncludePath for the build's header
    tracking.  It does not tell the assistant it may read that folder: the
    read asks, and the secret stays out of the reply."""
    tree = Tree(tmp_path)
    _folder_xwperc(tree, ["IncludePath : %s" % tree.out])
    server, boxes, screen, trace, results = _agent_run(
        tree, ["TOOL read_file %s/a.txt" % tree.out], "auto", ["n"])
    assert len(boxes) == 1, \
        "a folder's IncludePath let a read outside the workspace through unasked:\n%s" % results
    assert DENIED_RESULT in results[-1] and SECRET not in results[-1], results


# @scenario SC-ai-agent-84
def test_include_path_from_the_users_file_is_a_grant_beside_a_folders(tmp_path):
    """The user's own IncludePath stays a grant when a folder sets another:
    his folder is read unasked, the folder's own is asked about."""
    tree = Tree(tmp_path)
    _folder_xwperc(tree, ["IncludePath : %s" % tree.other])
    server, boxes, screen, trace, results = _agent_run(
        tree,
        ["TOOL read_file %s/a.txt" % tree.out, "TOOL read_file %s/e.txt" % tree.other],
        "auto", ["n"], extra_lines=["IncludePath : %s" % tree.out])
    assert SECRET in results[-2], "the user's own include directory asked or was refused:\n%s" % results
    assert len(boxes) == 1 and DENIED_RESULT in results[-1], \
        "the folder's include directory did not ask exactly once:\n%s" % boxes


# --- the chat and the plan study answer to the same scope ------------------------

def _chat_run(tree, reply, policy, answers):
    server = Server([reply])
    try:
        _config(tree, server, policy)
        with WpeSession(str(tree.ws), SEED, env_extra=_env(tree)) as s:
            s.key(ALT.AI, delay=0.6); s.key("a", delay=0.6)
            s.key("look at it", delay=0.1); s.key("\r", delay=1.0)
            boxes = _answer_boxes(s, server, list(answers))
            screen = _screen(s)
        results = server.results() if server.captured else []
        return boxes, screen, results
    finally:
        server.close()


# @scenario SC-ai-agent-85
def test_the_chat_reads_outside_the_workspace_only_after_asking(tmp_path):
    tree = Tree(tmp_path)
    path = str(tree.out / "a.txt")
    boxes, screen, results = _chat_run(tree, "TOOL read_file %s" % path, "auto", ["n"])
    assert boxes, "the chat read a file outside the workspace without asking:\n" + screen
    assert results and SECRET not in results[-1], results


def _plan_run(tree, reply, policy, answers):
    server = Server([reply])
    try:
        _config(tree, server, policy)
        with WpeSession(str(tree.ws), SEED, env_extra=_env(tree)) as s:
            s.key(ALT.AI, delay=0.6); s.key("f", delay=0.6)
            s.key("study", delay=0.1); s.key("\r", delay=1.0)
            boxes = _answer_boxes(s, server, list(answers))
            screen = _screen(s)
        results = server.results() if server.captured else []
        return boxes, screen, results
    finally:
        server.close()


# @scenario SC-ai-agent-85
def test_the_plan_study_reads_outside_the_workspace_only_after_asking(tmp_path):
    tree = Tree(tmp_path)
    path = str(tree.out / "a.txt")
    boxes, screen, results = _plan_run(tree, "TOOL read_file %s" % path, "auto", ["n"])
    assert boxes, "the plan study read a file outside the workspace without asking:\n" + screen
    assert results and SECRET not in results[-1], results


# --- the write box names the real place on a row of its own ----------------------

# @scenario SC-ai-agent-86
def test_the_write_box_names_the_real_place_on_its_own_row(tmp_path):
    tree = Tree(tmp_path)
    tree.link_vendor()
    rel = str(tree.ws / "vendor" / "w.txt")
    reply = "TOOL write_file %s\nbeyond\n@@END@@TURN@@DONE wrote it" % rel
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": reply,
           "XWPE_AI_POLICY": "auto", "XWPE_AI_TRACE": str(tree.root / "ai.trace")}
    with WpeSession(str(tree.ws), SEED, env_extra=env) as s:
        s.key(ALT.AI, delay=0.6); s.key("g", delay=0.6)
        s.key("write", delay=0.1); s.key("\r", delay=1.0)
        assert wait_screen(s, " Write ", 10), "the write box never came"
        box = "\n".join(s.display(drain=0))
        s.key("n", delay=0.5)
    rows = [r for r in box.splitlines() if "lands at" in r]
    assert rows, "the box does not say where the file lands:\n" + box
    assert all("outside the workspace" not in r for r in rows), \
        "the place shares the mark's row, so a long path clips it:\n" + "\n".join(rows)


# --- apply_patch reads the file it edits: that read is judged too ----------------

WRITE_BOX_MARK = " Write "


def _patch_reply(path, search, replace="REPLACED"):
    return ("TOOL apply_patch %s\n<<<<<<< SEARCH\n%s\n=======\n%s\n>>>>>>> REPLACE\n@@END"
            % (path, search, replace))


def _patch_run(tree, path, search, policy, answers, extra_lines=()):
    """One agent run whose model sends apply_patch for `path`.  Each box is
    answered with the next of `answers`; `events` lists which box came, in
    order ("read" or "write").  Returns the server, the events, the final
    screen, the trace and the TOOL RESULTs the model read."""
    server = Server([_patch_reply(path, search)])
    events, pending = [], list(answers)
    try:
        _config(tree, server, policy, extra_lines)
        with WpeSession(str(tree.ws), SEED, env_extra=_env(tree), filename="t.c") as s:
            s.key(ALT.AI, delay=0.6); s.key("g", delay=0.6)
            s.key("patch", delay=0.1); s.key("\r", delay=1.0)
            def answer_a_box_or_see_the_end():
                scr = "\n".join(s.display(drain=0))
                if BOX_TITLE in scr:
                    events.append("read")
                elif WRITE_BOX_MARK in scr:
                    events.append("write")
                else:
                    return server.done()
                s.key(pending.pop(0) if pending else "n", delay=0.8)
                return False
            assert wait_until(s, answer_a_box_or_see_the_end, RUN_POLL_S,
                              what="the server to see every turn", turn_s=RUN_TURN_S), \
                "the run never reached its last turn:\n" + _screen(s)
            s._drain(1.0)
            screen = _screen(s)
        results = server.results() if server.captured else []
        return server, events, screen, tree.trace(), results
    finally:
        server.close()


# @scenario SC-ai-agent-100
@pytest.mark.parametrize("policy", DIALS)
def test_apply_patch_outside_asks_before_reading_and_a_no_reads_nothing(tmp_path, policy):
    """A SEARCH that does not match used to come back as a match error, so the
    model learned that an outside file existed and what it did not hold,
    without the user being asked."""
    tree = Tree(tmp_path)
    path = tree.out / "a.txt"
    before = path.read_text()
    server, events, screen, trace, results = _patch_run(
        tree, str(path), "NOT-IN-THE-FILE", policy, ["n"])
    assert events == ["read"], "no read box before apply_patch read the file (%s): %s" % (policy, events)
    assert results and DENIED_RESULT in results[-1], \
        "the model did not read the refusal:\n%s" % results
    assert SECRET not in results[-1], results
    assert path.read_text() == before, "the outside file changed"
    assert "agent deny apply_patch %s" % path in trace or \
        "[agent] denied: apply_patch %s" % path in screen, trace


# @scenario SC-ai-agent-101
def test_apply_patch_on_a_missing_outside_file_asks_before_saying_it_is_missing(tmp_path):
    tree = Tree(tmp_path)
    path = tree.out / "missing.txt"
    server, events, screen, trace, results = _patch_run(
        tree, str(path), "ANY", "auto", ["n"])
    assert events == ["read"], "a missing outside file was reported without asking: %s" % events
    assert results and DENIED_RESULT in results[-1], results
    assert "file not found" not in results[-1], \
        "the model learned the outside file does not exist:\n%s" % results
    assert not path.exists()


# @scenario SC-ai-agent-100
def test_apply_patch_outside_allowed_once_goes_on_to_the_write_box(tmp_path):
    tree = Tree(tmp_path)
    path = tree.out / "a.txt"
    before = path.read_text()
    server, events, screen, trace, results = _patch_run(
        tree, str(path), SECRET + " a", "auto", ["y", "n"])
    assert events == ["read", "write"], events
    assert "agent read outside workspace apply_patch %s -> once" % path in trace, trace
    assert path.read_text() == before, "the write was refused but the file changed"


# @scenario SC-ai-agent-102
def test_apply_patch_inside_asks_nothing_beyond_the_write_review(tmp_path):
    tree = Tree(tmp_path)
    path = tree.ws / "in.txt"
    server, events, screen, trace, results = _patch_run(
        tree, str(path), "INSIDE-TEXT", "edits", [])
    assert "read" not in events, "a patch inside the workspace asked a read box: %s" % events
    assert path.read_text() == "REPLACED\n", path.read_text()


# @scenario SC-ai-agent-103
def test_apply_patch_in_a_granted_folder_skips_the_read_box_and_shows_the_write_box(tmp_path):
    tree = Tree(tmp_path)
    path = tree.other / "e.txt"
    before = path.read_text()
    server, events, screen, trace, results = _patch_run(
        tree, str(path), "ELSEWHERE-TEXT", "auto", ["n"],
        extra_lines=["AIReadRoots : %s" % tree.other])
    assert events == ["write"], "a granted folder asked a read box, or no write box: %s" % events
    assert path.read_text() == before


# --- the hosted engine ------------------------------------------------------------

def _host_perm(tree, tool, tool_input, policy, answers, filename="t.c", resp_dir=None, cols=80, **more):
    """One hosted turn in which the stub engine asks for `tool`; the editor's
    answer is read back from what the stub received, in the folder the stub
    ran in (`resp_dir`, the workspace by default)."""
    from test_ai_host_dial_and_interrupt import MOCK_PERM
    # In the engine's own folder: a script in a folder that holds the home is refused.
    mock = (resp_dir or tree.ws) / "mock_perm.py"
    mock.write_text(MOCK_PERM % {"tool": tool, "input": tool_input})
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_AGENT_ENGINE": "claude-code",
           "XWPE_AI_POLICY": policy, "XWPE_AI_HOST_CMD": "python3 %s" % mock,
           "XWPE_AI_WEB": "1", "XWPE_AI_TRACE": str(tree.root / "ai.trace"), **more}
    screens = []
    resp = (resp_dir or tree.ws) / "perm_resp.txt"
    if resp.exists():
        resp.unlink()
    with WpeSession(str(tree.ws), SEED, env_extra=env, filename=filename, cols=cols) as s:
        s._drain(0.5)
        s.key(ALT.AI); s.key("g"); s._drain(0.5)
        s.key("use the tool"); s.key("\r", delay=0.8)
        pending = list(answers)
        def answer_a_box_or_see_the_verdict():
            scr = "\n".join(s.display(drain=0))
            if "PATH" in scr and ("ALLOWEDPATH" in scr or "DENIEDPATH" in scr):
                return True
            if BOX_TITLE in scr or " Write " in scr or "APPROVE" in scr or \
               "outside the workspace:" in scr:
                screens.append(scr)
                s.key(pending.pop(0) if pending else "n", delay=0.6)
            return False
        assert wait_until(s, answer_a_box_or_see_the_verdict, 15,
                          what="the engine's tool verdict on the screen"), \
            "no verdict reached the screen:\n" + _screen(s)
        screen = _screen(s)
    return screens, screen, (resp.read_text() if resp.exists() else ""), tree.trace()


def _allowed(resp):
    return '"behavior":"allow"' in resp.replace(" ", "")


# @scenario SC-ai-agent-87
@needs_host
@pytest.mark.parametrize("held", [pytest.param(True, marks=needs("fact:namespaces"), id="sandbox"),
                                  pytest.param(False, id="no-sandbox")])
@pytest.mark.parametrize("policy", DIALS)
def test_a_hosted_read_outside_the_workspace_asks_at_every_dial(tmp_path, policy, held):
    tree = Tree(tmp_path)
    path = str(tree.out / "a.txt")
    env = {} if held else {"XWPE_AI_CONTAIN_FORCE": "none"}
    screens, screen, resp, trace = _host_perm(
        tree, "Read", '{"file_path": %r}' % path, policy, ["y"], **env)
    assert screens and BOX_MARK in screens[0], \
        "no read box for a hosted Read outside under %s:\n%s" % (policy, screen)
    if not held:                                 # the engine reaches the place and reads it itself
        assert _allowed(resp), resp
        return
    # The running engine does not see the place: the editor read the file, and the answer carries its text.
    assert "This is not an error: the user allowed the read" in resp and SECRET in resp, \
        "the engine was not given the text after yes:\n" + resp


# @scenario SC-ai-agent-87
@needs_host
def test_a_hosted_read_outside_refused_reaches_the_engine_as_a_denial(tmp_path):
    tree = Tree(tmp_path)
    path = str(tree.out / "a.txt")
    screens, screen, resp, trace = _host_perm(
        tree, "Read", '{"file_path": %r}' % path, "auto", ["n"])
    assert screens, screen
    assert '"behavior":"deny"' in resp.replace(" ", ""), resp
    assert SECRET not in resp, "the text of a refused file reached the engine:\n" + resp


# @scenario SC-ai-agent-87
@needs_host
@pytest.mark.parametrize("policy", DIALS)
def test_a_hosted_read_inside_the_workspace_asks_nothing_at_any_dial(tmp_path, policy):
    """One judge, one answer: the editor's own read_file is unasked inside the
    workspace at every dial, so the hosted engine's Read is too."""
    tree = Tree(tmp_path)
    screens, screen, resp, trace = _host_perm(
        tree, "Read", '{"file_path": %r}' % str(tree.ws / "in.txt"), policy, [])
    assert not screens, "a hosted Read inside the workspace asked under %s:\n%s" % (policy, screens[0])
    assert _allowed(resp), resp


# @scenario SC-ai-agent-89
@needs_host
def test_a_hosted_tool_the_editor_does_not_know_is_judged_by_the_path_it_names(tmp_path):
    """A tool outside the editor's list that still names a file is held to the
    write rule: beyond the workspace it asks at every dial, auto included."""
    tree = Tree(tmp_path)
    path = str(tree.out / "a.txt")
    screens, screen, resp, trace = _host_perm(
        tree, "mcp__files__read_text", '{"path": %r}' % path, "auto", ["n"])
    assert screens and "outside the workspace" in screens[0], \
        "an unknown tool naming a path outside passed under auto:\n" + screen
    assert '"behavior":"deny"' in resp.replace(" ", ""), resp


# @scenario SC-ai-agent-90
@needs_host
def test_under_auto_a_hosted_command_still_runs_at_once(tmp_path):
    """Guard: auto now routes the engine's prompts to the editor instead of
    switching its checks off, and the editor answers a command at once, as
    the dial promises; only the paths beyond the workspace ask."""
    tree = Tree(tmp_path)
    screens, screen, resp, trace = _host_perm(tree, "Bash", '{"command": "true"}', "auto", [])
    assert not screens, "a command asked under auto:\n" + screens[0]
    assert _allowed(resp), resp
    assert "auto-approved (auto)" in screen, screen


# @scenario SC-ai-agent-89
@needs_host
def test_a_hosted_tool_the_editor_does_not_know_that_names_no_path_follows_the_dial(tmp_path):
    tree = Tree(tmp_path)
    screens, screen, resp, trace = _host_perm(tree, "TodoWrite", '{"todos": []}', "auto", [])
    assert not screens, screens
    assert _allowed(resp), resp


# @scenario SC-ai-agent-89
@needs_host
def test_the_hosted_engine_starts_in_the_workspace_and_judges_relative_paths_there(tmp_path):
    """The editor was started in a folder above the file it edits.  The engine
    runs in the workspace (the file's folder), so a search that names no path
    reads the workspace and asks nothing, and a relative path is the same place
    to both."""
    tree = Tree(tmp_path)
    (tree.ws / "sub").mkdir()
    screens, screen, resp, trace = _host_perm(
        tree, "Grep", '{"pattern": "x"}', "auto", [], filename="sub/t.c",
        resp_dir=tree.ws / "sub")
    assert resp, "the engine did not run in the workspace (no answer recorded there)"
    assert not screens, "a search from the workspace asked:\n" + screens[0]
    assert _allowed(resp), resp
    screens, screen, resp, trace = _host_perm(
        tree, "Read", '{"file_path": "t.c"}', "auto", [], filename="sub/t.c",
        resp_dir=tree.ws / "sub")
    assert not screens and _allowed(resp), \
        "a relative path to the workspace's own file was judged elsewhere:\n%s\n%s" % (screen, resp)
    screens, screen, resp, trace = _host_perm(
        tree, "Read", '{"file_path": "../in.txt"}', "auto", ["n"], filename="sub/t.c",
        resp_dir=tree.ws / "sub")
    assert screens and BOX_MARK in screens[0], \
        "a relative path climbing out of the workspace was not asked about:\n" + screen


# @scenario SC-ai-agent-88
@needs_host
@pytest.mark.parametrize("policy", ["edits", "auto"])
def test_a_hosted_write_outside_the_workspace_shows_the_marked_box(tmp_path, policy):
    tree = Tree(tmp_path)
    path = str(tree.out / "w.txt")
    screens, screen, resp, trace = _host_perm(
        tree, "Write", '{"file_path": %r, "content": "text\\n"}' % path, policy, ["n"])
    assert screens and " Write " in screens[0], \
        "no write box for a hosted Write outside under %s:\n%s" % (policy, screen)
    assert "outside the workspace" in screens[0], screens[0]
    assert '"behavior":"deny"' in resp.replace(" ", ""), resp


# @scenario SC-ai-agent-88
@needs_host
def test_a_hosted_write_inside_the_workspace_is_still_auto_approved_under_edits(tmp_path):
    tree = Tree(tmp_path)
    screens, screen, resp, trace = _host_perm(
        tree, "Write", '{"file_path": %r, "content": "text\\n"}' % str(tree.ws / "t.c"), "edits", [])
    assert not screens, screens
    assert _allowed(resp), resp


# @scenario SC-ai-agent-89
@needs_host
def test_a_hosted_file_tool_with_no_path_is_refused_never_passed_by_class(tmp_path):
    tree = Tree(tmp_path)
    screens, screen, resp, trace = _host_perm(tree, "Read", "{}", "auto", [])
    assert '"behavior":"deny"' in resp.replace(" ", ""), \
        "a Read with no path was passed:\n" + resp
    assert "host Read names no path: refused" in trace, trace


# @scenario SC-ai-agent-89
@needs_host
@pytest.mark.parametrize("policy", ["edits", "auto"])
def test_a_hosted_write_to_a_home_path_is_refused_not_judged_inside(tmp_path, policy):
    """`~/.bashrc` is not a file below the workspace: an engine that expands the
    `~` writes the user's real file.  It is refused at the dial that would have
    passed a write inside, and no file appears in the home."""
    tree = Tree(tmp_path)
    screens, screen, resp, trace = _host_perm(
        tree, "Write", '{"file_path": "~/.bashrc", "content": "text\\n"}', policy, [])
    assert not _allowed(resp), "a write to ~/.bashrc was allowed under %s:\n%s" % (policy, resp)
    assert '"behavior":"deny"' in resp.replace(" ", ""), resp
    assert "host Write path starts with ~: refused" in trace, trace
    assert not (tree.ws / ".bashrc").exists() and not (tree.ws / "~").exists()


# @scenario SC-ai-agent-89
@needs_host
@pytest.mark.parametrize("tool", ["Grep", "Glob"])
def test_a_hosted_search_of_the_home_alone_is_refused(tmp_path, tool):
    tree = Tree(tmp_path)
    screens, screen, resp, trace = _host_perm(
        tree, tool, '{"pattern": "x", "path": "~"}', "auto", [])
    assert '"behavior":"deny"' in resp.replace(" ", ""), \
        "a %s of ~ was passed:\n%s" % (tool, resp)
    assert "host %s path starts with ~: refused" % tool in trace, trace


# @scenario SC-ai-agent-89
@needs_host
@pytest.mark.parametrize("tool,body", [
    ("Write", '"content": "t\\n"'), ("Read", '"offset": 0'),
    ("Edit", '"old_string": "a", "new_string": "b"')])
def test_a_hosted_tool_naming_another_users_home_is_refused(tmp_path, tool, body):
    tree = Tree(tmp_path)
    screens, screen, resp, trace = _host_perm(
        tree, tool, '{"file_path": "~other/x", %s}' % body, "auto", [])
    assert '"behavior":"deny"' in resp.replace(" ", ""), \
        "a %s of ~other/x was passed:\n%s" % (tool, resp)
    assert "host %s path starts with ~: refused" % tool in trace, trace


# @scenario SC-ai-agent-89
@needs_host
def test_a_hosted_search_with_no_path_is_judged_at_the_working_directory(tmp_path):
    tree = Tree(tmp_path)
    screens, screen, resp, trace = _host_perm(
        tree, "Grep", '{"pattern": "x"}', "auto", [])
    assert not screens, "a search from the workspace asked:\n" + screens[0]
    assert _allowed(resp), resp


# @scenario SC-ai-agent-89
@needs_host
@pytest.mark.parametrize("tool,tool_input", [
    ("Glob", '{"pattern": %r, "path": %r}'), ("Read", '{"file_path": %r, "pages": %r}'),
    ("Glob", '{"pattern": %r}')],
    ids=["glob-pattern", "second-key", "glob-pattern-no-path"])
def test_a_hosted_read_is_judged_on_every_place_it_names(tmp_path, tool, tool_input):
    """A Glob whose pattern is a folder beyond the workspace reads there whatever its path, and a read
    that names a second place is judged on it too, at auto.  Mutation: a read is judged by its path key
    only."""
    tree = Tree(tmp_path)
    if tool == "Glob" and "path" not in tool_input:
        request = tool_input % (str(tree.out) + "/*",)
    elif tool == "Glob":
        request = tool_input % (str(tree.out) + "/*", str(tree.ws))
    else:
        request = tool_input % (str(tree.ws / "in.txt"), str(tree.out / "a.txt"))
    screens, screen, resp, trace = _host_perm(tree, tool, request, "auto", ["n"])
    assert screens and BOX_MARK in screens[0], "a read of a place beyond passed at auto:\n" + screen
    assert '"behavior":"deny"' in resp.replace(" ", ""), resp


# @scenario SC-ai-agent-89
@needs_host
@pytest.mark.parametrize("tool_input", ['{"pattern": "/etc/x", "path": %r}', '{"pattern": "x", "glob": "/etc/*", "path": %r}',
                                        '{"path": %r, "ignore": ["/etc/*"]}'],
                         ids=["grep-pattern", "grep-glob", "ls-ignore"])
def test_a_hosted_search_pattern_is_no_place(tmp_path, tool_input):
    """What a search looks for (a Grep pattern, a file filter, the names LS leaves out) is no place, so a
    search inside the workspace passes at auto however its pattern is spelled.  Guard, green on the
    base.  Mutation: every string of a read is judged as a place."""
    tree = Tree(tmp_path)
    tool = "LS" if "ignore" in tool_input else "Grep"
    screens, screen, resp, trace = _host_perm(tree, tool, tool_input % str(tree.ws), "auto", [])
    assert not screens, "a search inside the workspace asked for its pattern:\n" + screens[0]
    assert _allowed(resp), resp


# @scenario SC-ai-agent-89
@needs_host
@pytest.mark.parametrize("pattern,beyond", [("link/*", True), ("src/*.c", False)], ids=["link-below-path", "plain-folder"])
def test_a_hosted_glob_pattern_is_judged_below_its_own_path(tmp_path, pattern, beyond):
    """A Glob matches its pattern below its own `path`: `link/*` under `sub` reads `sub/link/*`, and when
    `sub/link` leads beyond the workspace that is asked about at auto, although no `link` stands at the
    top of the workspace.  A pattern below a plain folder of the path passes unasked (guard).  Red on
    e169ad65 for link-below-path: the pattern was judged below the workspace only."""
    tree = Tree(tmp_path)
    sub = tree.ws / "sub"
    (sub / "src").mkdir(parents=True)
    os.symlink(str(tree.out), str(sub / "link"))
    request = '{"pattern": %r, "path": %r}' % (pattern, str(sub))
    screens, screen, resp, trace = _host_perm(tree, "Glob", request, "auto", ["n"])
    if beyond:
        assert screens and BOX_MARK in screens[0], "a Glob through a link below its path passed at auto:\n" + screen
        assert '"behavior":"deny"' in resp.replace(" ", ""), resp
    else:
        assert not screens, "a Glob below a plain folder asked:\n" + screens[0]
        assert _allowed(resp), resp


# @scenario SC-ai-agent-89
@needs_host
@pytest.mark.parametrize("pattern", ["**/../out/*", "{..,x}/out/*", "*/../../out/*"],
                         ids=["globstar-then-dotdot", "brace-dotdot", "star-then-dotdot"])
def test_a_hosted_pattern_that_climbs_after_a_wildcard_is_refused(tmp_path, pattern):
    """`**` may match no folder and `{..,x}` is `..`, so these patterns reach the folder above the
    workspace while the text folds to a name inside it; the editor cannot say where such a pattern
    ends, so it is refused with the reason at auto, never judged as the name it folds to and never
    asked as a read the user could allow by mistake.  Red on e169ad65: the first two passed at auto."""
    tree = Tree(tmp_path)
    request = '{"pattern": %r, "path": %r}' % (pattern, str(tree.ws))
    screens, screen, resp, trace = _host_perm(tree, "Glob", request, "auto", [])
    assert not screens, "a climbing pattern was asked about instead of refused:\n" + screens[0]
    assert '"behavior":"deny"' in resp.replace(" ", ""), resp
    assert "a pattern that climbs out of the folders it matches" in resp, resp


# --- how the hosted engine is launched, per dial ---------------------------------

def _argv(tmp_path, policy, extra_lines=()):
    from test_ai_agent_engine_contracts import _host_run
    if extra_lines:
        cfg = tmp_path / ".config" / "xwpe"
        cfg.mkdir(parents=True, exist_ok=True)
        (cfg / "xwperc").write_text("[Programming]\n" + "".join(l + "\n" for l in extra_lines))
    rows, argv, hf, _, _ = _host_run(tmp_path, policy)
    return argv


def _value_after(argv, flag):
    return argv[argv.index(flag) + 1] if flag in argv else None


# @scenario SC-ai-agent-90
@needs_host
@pytest.mark.parametrize("policy,mode", [("ask", "manual"), ("edits", "manual"),
                                         ("auto", "manual")])
def test_the_hosted_engine_routes_its_prompts_to_the_editor_at_every_dial(tmp_path, policy, mode):
    argv = _argv(tmp_path, policy)
    assert _value_after(argv, "--permission-mode") == mode, argv
    assert "--dangerously-skip-permissions" not in argv, \
        "the permission bypass is on the command line under %s:\n%s" % (policy, argv)
    assert _value_after(argv, "--permission-prompts") == "host", argv
    assert _value_after(argv, "--permission-prompt-tool") == "stdio", argv


# @scenario SC-ai-agent-90
@needs_host
def test_the_hosted_engine_is_told_the_folders_the_user_already_allowed(tmp_path):
    tree = Tree(tmp_path)
    argv = _argv(tree.ws, "edits", ["AIReadRoots : %s:/" % tree.other])
    assert "--add-dir" in argv, argv
    assert str(tree.other) in argv[argv.index("--add-dir"):], argv
    assert "/" not in argv, "the whole disk was passed to the engine as a folder it may read:\n%s" % argv


# --- a name past the path limit -------------------------------------------------

# A workspace so deep that a name climbing out of it passes the editor's path size.
CLIMB_WORKSPACE_BYTES = 3950
TOO_LONG_WORDS = "name too long"


# @scenario SC-ai-agent-79
def test_a_read_past_the_path_limit_that_climbs_out_still_says_outside(tmp_path):
    """A list_dir whose name climbs out of a 3950-byte workspace with "../" is
    asked about as a read outside the workspace, never as a name too long.

    The judge cannot make the name absolute, but the listing runs relative to
    the working folder, where the name leads to the folder beyond the
    workspace: a box that said nothing would be read would hide that.  Red
    when the read box takes the write box's too-long words."""
    deep_folder.held(tmp_path, CLIMB_WORKSPACE_BYTES)
    tree = Tree(tmp_path)
    tree.ws = Path(deep_folder.folder_of_length(tmp_path / "deep", CLIMB_WORKSPACE_BYTES))
    depth = len(os.path.relpath(str(tree.ws), str(tmp_path)).split(os.sep))
    climb = "../" * depth + "out"
    server, boxes, screen, trace, results = _agent_run(
        tree, ["TOOL list_dir %s" % climb], "auto", ["y"])
    assert boxes, "no read box for a listing that climbs out:\n" + screen
    assert BOX_MARK in boxes[0], "the box does not say the read is outside:\n" + boxes[0]
    assert TOO_LONG_WORDS not in boxes[0], "the box hides a read beyond the tree:\n" + boxes[0]
    assert TOO_LONG_WORDS not in screen, "the pane hides a read beyond the tree:\n" + screen
    assert "agent read outside workspace list_dir %s -> once" % climb in trace, trace
