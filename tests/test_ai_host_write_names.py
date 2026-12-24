"""Hosted engine: a write to a file with several names, or to a file replaced under its window, is asked.

The editor's own write asks at every dial when the file it writes has more than one name (one may
lie outside the workspace) and says in the box when the file under an open window was replaced by
another one (tests/test_ai_agent_write.py).  A hosted engine's Write asks for the same file through a
can_use_tool control request, so the same file gets the same question: the box appears, carries the
warning, and nothing is allowed before the user answers.  A replacement the editor's own write
refuses (a program with a special bit) is refused with the write owner's sentence, not asked.

The engine is a stand-in (XWPE_AI_HOST_CMD) that makes the file's second name, or replaces the
file, then asks for one Write and records the answer on disk.  Needs --enable-ai-agent-host.
"""
import json
import os
import stat
import textwrap

import pytest
from build_config import requires
from mode_premise import special_bits_settable, workdir_in_my_group
from wpe_driver import WpeSession, ALT, wait_screen, pane_text_with_history
from test_ai_host_dial_and_interrupt import _perm_env

pytestmark = requires("enable-ai-agent-host")

TEXT = "int main(void){return 0;}\n"
NEW_TEXT = "int main(void){return 7;}\n"
REPLACEMENT = "int main(void){return 3;}\n"
LINKED_BOX = "names on disk"
REPLACED_BOX = "since this window read it"     # "was replaced" or "was changed or replaced"
ANSWERED = "PATH"                               # ALLOWEDPATH or DENIEDPATH: the engine read an answer
BOX_WAIT_S = 12

# The stand-in runs in the workspace.  %(prelude)s changes the file on disk before the request.
MOCK_NAMES = textwrap.dedent('''\
    import sys, json, os
    def emit(o):
        sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()
    sys.stdin.readline()                         # the user turn
    %(prelude)s
    emit({"type": "system", "subtype": "init", "session_id": "m"})
    emit({"type": "control_request", "request_id": "r1", "request": {
        "subtype": "can_use_tool", "tool_name": %(tool)r, "input": %(input)r}})
    resp = sys.stdin.readline()                   # the editor's control_response
    with open("perm_resp.txt", "w") as fh:
        fh.write(resp)
    allowed = '"behavior":"allow"' in resp.replace(" ", "")
    emit({"type": "assistant", "message": {"content": [
        {"type": "text", "text": "ALLOWEDPATH" if allowed else "DENIEDPATH"}]}})
    emit({"type": "result", "subtype": "success", "is_error": False, "result": "done"})
    while sys.stdin.readline():                  # it stays for the next turn, as the CLI does
        pass
''')


NO_PRELUDE = "pass"


def _replace_prelude():
    """A program that saves by renaming puts another file under the window's name."""
    return ("open('t.c.new', 'w').write(%r); os.rename('t.c.new', 't.c')" % REPLACEMENT)


def _hosted_write(ws, prelude, policy, warning, before=None, tool="Write", tool_input=None,
                  pane_needles=None):
    """One hosted turn whose stand-in runs @prelude and asks for @tool with @tool_input (a Write of
    t.c by default); @before(ws) runs in the row once the editor has read t.c (the engine is
    contained and cannot reach outside the workspace).  Returns (asked, screen, the engine's answer
    or None): @asked is True when a box with @warning came up before any answer reached the engine.
    The box, when it is up, is answered n so the turn ends.  With @pane_needles, the screen part
    of the result is instead the pane's text read once the turn is answered, wrapped lines joined
    and the lines above the view paged back, so the row finds a sentence however long the folder
    it runs in makes the pane's lines."""
    if tool_input is None:
        tool_input = {"file_path": "t.c", "content": NEW_TEXT}
    mock = ws / "mock_names.py"
    mock.write_text(MOCK_NAMES % {"prelude": prelude, "tool": tool, "input": tool_input})
    trace = ws / "h.trace"
    with WpeSession(str(ws), TEXT, filename="t.c",
                    env_extra=_perm_env(ws, mock, trace, policy=policy)) as s:
        s._drain(0.5)
        if before is not None:
            before(ws)
        s.key(ALT.AI); s.key("g"); s._drain(0.5)
        s.key("write t.c"); s.key("\r", delay=0.8)
        asked = wait_screen(s, warning, tmo=BOX_WAIT_S)
        screen = "\n".join(s.display())
        if asked:
            s.key("n", delay=0.8)
        answered = wait_screen(s, ANSWERED, tmo=BOX_WAIT_S)
        if pane_needles is not None:
            screen = "\n".join(pane_text_with_history(s, pane_needles))
    resp = ws / "perm_resp.txt"
    text = resp.read_text() if resp.exists() else ""
    answer = json.loads(text)["response"]["response"] if text.strip() else None   # empty: the session ended unanswered
    assert answered or answer is None, "the engine was answered but never said so:\n%s" % screen
    return asked, screen, answer


def _workspace(tmp_path):
    ws = tmp_path / "ws"
    ws.mkdir()
    return ws


# @scenario SC-ai-agent-51
@pytest.mark.parametrize("policy", ["ask", "auto"])
def test_a_hosted_write_to_a_file_with_two_names_is_asked_at_every_dial(tmp_path, policy):
    """The file has a second name outside the workspace: writing it changes that file too.  As for
    the editor's own write, the box says how many names it has, at auto too, and n refuses."""
    ws = _workspace(tmp_path)
    other = tmp_path / "outside-name.c"
    asked, screen, answer = _hosted_write(ws, NO_PRELUDE, policy, LINKED_BOX,
                                          before=lambda w: os.link(w / "t.c", other))
    assert asked, ("a hosted Write to a file with two names was not asked about (%s), the engine "
                   "got %r:\n%s" % (policy, answer, screen))
    assert answer is not None and answer["behavior"] == "deny", answer
    assert other.read_text() == TEXT, "the other name of the file changed"


# @scenario SC-ai-agent-51
@pytest.mark.parametrize("policy", ["ask", "auto"])
def test_a_hosted_write_to_a_file_replaced_under_its_window_is_asked(tmp_path, policy):
    """A program replaced t.c by another file after the window read it.  As for the editor's own
    write, the box says the file was replaced (or changed) since the window read it, and n refuses."""
    ws = _workspace(tmp_path)
    asked, screen, answer = _hosted_write(ws, _replace_prelude(), policy, REPLACED_BOX)
    assert asked, ("a hosted Write to a file replaced under its window was not asked about (%s), the "
                   "engine got %r:\n%s" % (policy, answer, screen))
    assert answer is not None and answer["behavior"] == "deny", answer
    assert (ws / "t.c").read_text() == REPLACEMENT


SETUID_MODE = 0o4755
NOT_OURS = "not a plain file of yours without a special bit"
CANNOT_WRITE = "Cannot write"


def _replace_by_setuid_prelude():
    """The file that takes the window's name is a program with its setuid bit."""
    return ("open('t.c.new', 'w').write(%r); os.chmod('t.c.new', %#o); os.rename('t.c.new', 't.c')"
            % (REPLACEMENT, SETUID_MODE))


# @scenario SC-ai-agent-51
@pytest.mark.parametrize("policy", ["ask", "auto"])
def test_a_hosted_write_to_a_replacement_that_is_a_program_is_refused(tmp_path, policy):
    """The file now under the window's name has a setuid bit.  The editor's own write refuses such a
    replacement with the write owner's sentence and asks nothing; the hosted engine's Write gets the
    same refusal, not a box whose yes would let it write into that program."""
    ws = _workspace(tmp_path)
    workdir_in_my_group(ws)
    special_bits_settable(ws, stat.S_ISUID)
    asked, screen, answer = _hosted_write(ws, _replace_by_setuid_prelude(), policy, REPLACED_BOX,
                                          pane_needles=[CANNOT_WRITE])
    assert not asked, "a replacement the editor's own write refuses was asked about (%s):\n%s" % (
        policy, screen)
    assert answer is not None and answer["behavior"] == "deny", (answer, screen)
    assert NOT_OURS in answer["message"], answer
    assert "Denied by the user" not in answer["message"], answer
    assert CANNOT_WRITE in screen, "the pane does not say why:\n" + screen
    assert (ws / "t.c").read_text() == REPLACEMENT
    assert stat.S_IMODE((ws / "t.c").stat().st_mode) == SETUID_MODE


# @scenario SC-ai-agent-51
def test_an_unknown_tool_naming_a_file_with_two_names_second_is_asked_at_auto(tmp_path):
    """A tool the editor has no table for names two files: a plain one first, then t.c, which has
    a second name outside the workspace.  The file that has to be asked about decides, as a file
    outside the workspace does, so the plain one named first does not let auto pass it."""
    ws = _workspace(tmp_path)
    other = tmp_path / "outside-name.c"

    def make_names(w):
        (w / "u.c").write_text(TEXT)
        os.link(w / "t.c", other)

    asked, screen, answer = _hosted_write(
        ws, NO_PRELUDE, "auto", LINKED_BOX, before=make_names, tool="Frobnicate",
        tool_input={"file_path": "u.c", "path": "t.c", "payload": "x"})
    assert asked, ("an unknown tool naming a file with two names was not asked about at auto, the "
                   "engine got %r:\n%s" % (answer, screen))
    assert answer is not None and answer["behavior"] == "deny", answer
