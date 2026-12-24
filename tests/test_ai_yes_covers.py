"""What a yes covers, and what ends it.

Four answers of the user, each with its edge: the internet for commands (it ends when web access is turned
off), the key that turns the assistant on (only y or Enter, as the very next key), the second run of his
commit hooks (never for a hook the assistant has just changed), and a folder opened for reading (never a
place that keeps credentials).  Every home and secret here is made up, and nothing leaves the machine.
"""
import os

import pytest

from build_config import requires
from contain_support import steps_budget
from gui_owner import box_settled
from host_tools import needs
from test_ai_contain_d185_commit import _press_c, _session
from test_ai_contain_git_escapes import _git
from test_ai_contain_round13 import _hooks
from test_ai_options_persist import open_dialog, press_ok, select_backend_radio, session, write_xwperc
from wpe_driver import ALT, OwnWaySession, wait_box_keys, wait_trace, wait_until

pytestmark = requires("enable-ai")

HOOK_BOX = box_settled("review-hook-output")
ESC = "\033"


def _flat(s):
    return " ".join(" ".join(r.strip("x| ") for r in s.display(drain=0)).split())


# --- the internet for commands ----------------------------------------------------

def _agent_env(trace, reply):
    return {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_POLICY": "auto", "XWPE_AI_MOCK_REPLY": reply,
            "XWPE_AI_TRACE": str(trace), "XWPE_TEST_FAULT": "ai-answer-quiet:1"}


def _start_agent(s, words):
    s.key(ALT.AI, delay=0.3)
    s.key("g", delay=0.5)
    s.key(words, "\r", delay=0.5)


def _asked(s, trace, count):
    """The question number @count is up, or the run number @count has ended."""
    def over():
        text = trace.read_text() if trace.exists() else ""
        return text.count("question settled") >= count or text.count("agent end reason=") >= count
    assert wait_until(s, over, 40), "\n".join(s.display())
    s._drain(1.2)
    return trace.read_text().count("question settled") >= count


# @scenario SC-ai-contain-net-yes-ends
@needs("fact:namespaces")
def test_turning_web_access_off_ends_the_yes_to_all_commands(tmp_path):
    """a with web access on; he unticks it, and ticks it again: the next [net] command asks both times."""
    ws = tmp_path / "ws"
    (ws / ".config" / "xwpe").mkdir(parents=True)
    (ws / ".config" / "xwpe" / "xwperc").write_text("[Programming]\nAIWeb : on\n")
    (ws / "n.txt").write_text("notes\n")
    reply = "@@TURN@@".join(["TOOL read_file n.txt", "TOOL run_command [net] echo first", "DONE one",
                             "TOOL run_command [net] echo second", "DONE two",
                             "TOOL run_command [net] echo third", "DONE three"])
    trace = tmp_path / "ai.trace"
    with OwnWaySession(str(ws), "int a;\n", env_extra=_agent_env(trace, reply), filename="t.c", cols=110, rows=40) as s:
        s.key(ALT.AI, delay=0.3)
        s.key("a", delay=0.8)
        _start_agent(s, "go")
        assert _asked(s, trace, 1), "the first [net] command did not ask"
        s.key("a", delay=1.0)
        assert wait_trace(s, trace, "agent end reason=", 40)
        for count in (2, 3):
            s.key(ESC, delay=0.8)
            s.key(ALT.AI, delay=0.4)
            s.key("s", delay=1.0)
            s.key("\033w", delay=0.5)                       # off, then on again
            s.key("\r", delay=1.0)
            _start_agent(s, "again")
            assert _asked(s, trace, count), "web access %s and the old yes still holds:\n%s" % (
                "off" if count == 2 else "on again", "\n".join(s.display()))
            box = _flat(s)
            if count == 2:
                assert "Web access is off" in box and "a yes to all" not in box, box
            s.key("n", delay=1.0)
            assert wait_trace(s, trace, "agent end reason=", 40, count=count)


# --- the key that turns the assistant on --------------------------------------------

def _alt_a(tmp_path, typed, unticked=False):
    """Alt-A with the assistant off, then @typed.  Returns the text of the file on disk, the screen and the trace."""
    home, ws = tmp_path / "home", tmp_path / "ws"
    (home / ".config" / "xwpe").mkdir(parents=True)
    ws.mkdir()
    if unticked:
        (home / ".config" / "xwpe" / "ai_consented").write_text("yes\n")
    trace = tmp_path / "ai.trace"
    env = {"XWPE_AI_TRACE": str(trace), "HOME": str(home)}
    with OwnWaySession(str(ws), "", env_extra=env, filename="t.txt", cols=100, rows=30) as s:
        s.key(ALT.AI, delay=0.8)
        notice = "\n".join(s.display())
        for ch in typed:
            s.key(ch, delay=0.15)
        s._drain(0.8)
        screen = "\n".join(s.display())
        s.save()
    return notice, screen, (ws / "t.txt").read_text(), trace.read_text() if trace.exists() else ""


# @scenario SC-ai-menu-30c
@pytest.mark.parametrize("typed", ["great", "int x;", "Alt"])
def test_letters_typed_after_a_stray_alt_a_go_to_the_file_and_it_stays_off(tmp_path, typed):
    notice, screen, text, trace = _alt_a(tmp_path, typed)
    assert "enable and continue" in notice, notice
    assert "assistant turned on" not in trace, "%r turned the assistant on" % typed
    assert text.strip() == typed, "his letters are not in his file: %r" % text


# @scenario SC-ai-menu-30c
@pytest.mark.parametrize("key", ["y", "Y", "\r"])
def test_y_or_enter_as_the_next_key_turns_it_on(tmp_path, key):
    notice, screen, text, trace = _alt_a(tmp_path, key)
    assert "assistant turned on" in trace and "Ask (chat)" in screen, screen
    assert text.strip() == "", "the answer went to the file: %r" % text


# @scenario SC-ai-menu-30c
def test_who_unticked_the_box_is_not_asked_again(tmp_path):
    notice, screen, text, trace = _alt_a(tmp_path, "yes", unticked=True)
    assert "enable and continue" not in notice and "Options > AI" in notice, notice
    assert "assistant turned on" not in trace
    assert text.strip() == "yes", text


# --- the second run of the hooks ------------------------------------------------------

def _hooks_box(tmp_path, command, then=None):
    """A run of @command, c, and the box of the refusal: its words."""
    ws, home = tmp_path / "ws", tmp_path / "caches" / "home"
    home.mkdir(parents=True)
    _hooks(ws, {"pre-commit": "#!/bin/sh\necho REFUSED-HERE\nexit 1\n"})
    (ws / "x.sh").write_text("#!/bin/sh\necho lint: press g\nexit 1\n")
    _git(ws, "add", "x.sh")
    _git(ws, "commit", "-q", "--no-verify", "-m", "x")
    told = {}

    def steps(s, trace):
        _press_c(s)
        wait_box_keys(s, trace, HOOK_BOX, 60)
        told["box"] = _flat(s)
        s.key("g", delay=1.5)
        told["ran"] = "changeset hooks again own=1" in trace.read_text()
        s.key(ESC, delay=1.0)
        s.key(ESC, delay=0.5)

    _session(tmp_path, ws, command, steps, more={"HOME": str(home)})
    return told


# @scenario SC-ai-contain-hooks-own-touched
@needs("fact:namespaces")
@pytest.mark.wpe_row_budget(steps_budget(4))
def test_a_hook_the_run_wrote_is_not_given_the_network_and_the_home(tmp_path):
    told = _hooks_box(tmp_path, "cp x.sh .husky/pre-commit; printf 'int x;\\n' > t.c")
    assert ".husky/pre-commit" in told["box"] and "g run with" not in told["box"], told["box"]
    assert not told["ran"], "g ran the assistant's hook with his network and home"


# @scenario SC-ai-contain-hooks-own-touched
@needs("fact:namespaces")
@pytest.mark.wpe_row_budget(steps_budget(4))
def test_where_g_is_offered_the_box_names_the_hook_file(tmp_path):
    told = _hooks_box(tmp_path, "printf 'int x;\\n' > t.c")
    assert "g run with" in told["box"] and "pre-commit" in told["box"], told["box"]
    assert "The hooks run the project with the assistant's changes in it." in told["box"], told["box"]


# --- a folder opened for reading --------------------------------------------------------

# @scenario SC-ai-agent-80c
@pytest.mark.parametrize("name", [".ssh", ".config", "Mail/work", "two\nlines"])
def test_always_is_not_offered_for_a_place_that_keeps_credentials(tmp_path, name):
    home, ws = tmp_path / "home", tmp_path / "ws"
    ws.mkdir()
    (home / ".config" / "gh").mkdir(parents=True)
    (home / name).mkdir(parents=True, exist_ok=True)
    (home / name / "id").write_text("K\n")
    trace = tmp_path / "ai.trace"
    env = _agent_env(trace, "TOOL read_file %s/id@@TURN@@DONE ok" % (home / name))
    env["HOME"] = str(home)
    with OwnWaySession(str(ws), "int a;\n", env_extra=env, filename="t.c", cols=110, rows=40) as s:
        s.key(ALT.AI, delay=0.3)
        s.key("a", delay=0.8)
        _start_agent(s, "go")
        assert _asked(s, trace, 1), "the read was not asked about"
        box = _flat(s)
        s.key("a", delay=0.8)
        s.key("n", delay=0.8)
    assert "y once" in box and "a always" not in box, box
    if "\n" not in name:
        assert "f this folder" not in box, box
    rc = home / ".config" / "xwpe" / "xwperc"
    assert "AIReadRoots : /" not in (rc.read_text() if rc.exists() else ""), "the folder was kept for every session"


# --- what the bar calls the agent ---------------------------------------------------------

# @scenario SC-ai-options-14c
@requires("enable-ai-agent-host")
def test_with_a_command_of_his_own_the_bar_names_it(tmp_path):
    home = str(tmp_path / "home")
    write_xwperc(home, ["AIBackend : 0", "AIPolicy : ask", "AIAgentEngine : builtin", "AIHostCommand : my-agent --json"])
    with session(tmp_path, home) as s:
        open_dialog(s)
        select_backend_radio(s, 0)
        press_ok(s)
        bar = s.display()[-1]
    assert "my-agent" in bar and "Claude Code" not in bar, bar
    assert os.path.isdir(home)
