"""What the editor says about how far the assistant's commands are held.

The pane header ends with a word, the bar flashes what the commands are held
in at the first command of a session, and a system that holds less than the
profile asks for says so in the error colour once.  On a machine that gives a
sandbox the header says "contained" and the bar names the namespaces and the
network; on one that does not, or when the test seam says so, the header says
"UNCONTAINED" and the pane says what is not held and why; Strict starts
nothing the system cannot hold as asked.

The rows read what the user reads: the pane and its header (terminal here, the
X11 and Wayland twins in tests/x11 and tests/wayland), with the editor's own
trace for the one-time statements.  The word depends on the machine, so each
row that needs a sandbox skips by name where this machine gives none.
"""
from contain_support import (agent_env, read_text,
                             wait_until_done, SEED)
from host_tools import needs
from test_ai_contain_git_escapes import _repo
from build_config import requires
from wpe_driver import WpeSession, ALT, pane_text_with_history

pytestmark = requires("enable-ai")

needs_sandbox = needs("fact:namespaces")
HEADER_START = "[AI: mock"


def _run(tmp_path, reply, env_extra, needle, task="go"):
    """One agent run to its end; the pane's lines (paged back until @needle is
    in them) joined, and the editor's trace."""
    env = agent_env(tmp_path, reply, **env_extra)
    trace = tmp_path / "ai.trace"
    with WpeSession(str(tmp_path), SEED, env_extra=env) as s:
        s.key(ALT.AI); s.key("g")
        s.key(task); s.key("\r", delay=0.4)
        wait_until_done(s, trace)
        s._drain(1.0)
        text = "\n".join(pane_text_with_history(s, [needle]))
    return text, read_text(trace)


# @scenario SC-ai-contain-76
@needs_sandbox
def test_the_header_says_contained_and_the_bar_names_what_holds_the_commands(tmp_path):
    text, trace = _run(tmp_path, "TOOL run_command true@@TURN@@DONE ok", {}, HEADER_START)
    assert "| contained]" in text, text
    assert "agent containment=contained" in trace, trace
    assert "agent containment flash=contained: namespaces, net off" in trace, trace
    assert "agent containment notice said" not in trace, \
        "a system that holds its commands said the honesty line:\n" + trace


# @scenario SC-ai-contain-77
@needs_sandbox
@needs("fact:open-network")
def test_with_the_web_on_the_bar_says_the_network_is_open(tmp_path):
    _, trace = _run(tmp_path, "DONE ok", {"XWPE_AI_WEB": "1"}, HEADER_START)
    assert "agent containment flash=contained: namespaces, net open" in trace, trace


# @scenario SC-ai-contain-78
def test_a_system_that_gives_no_namespaces_says_so_in_the_error_colour(tmp_path):
    text, trace = _run(tmp_path, "DONE ok", {"XWPE_AI_CONTAIN_FORCE": "none"},
                       "[AI] containment on this system")
    assert "| UNCONTAINED]" in text, text
    assert "NOT held" in text and "files you can read" in text, text
    assert "forced off by XWPE_AI_CONTAIN_FORCE" in text and "forced=none" in text, text
    assert "agent containment flash=" not in trace, "an uncontained system flashed 'contained'"


# @scenario SC-ai-contain-79
@needs_sandbox
def test_strict_starts_the_command_when_the_system_holds_it(tmp_path):
    marker = tmp_path / "ran.marker"
    _, trace = _run(tmp_path, "TOOL run_command touch %s@@TURN@@DONE ok" % marker,
                    {"XWPE_AI_CONTAIN": "strict"}, HEADER_START)
    assert "child uncontained" not in read_text(tmp_path / "ui.trace"), \
        "Strict refused a command the system holds:\n" + trace
    assert marker.exists(), "the command did not run under Strict on a system that holds it"


# @scenario SC-ai-contain-80
def test_strict_refuses_the_command_on_a_system_without_namespaces(tmp_path):
    marker = tmp_path / "ran.marker"
    _, trace = _run(tmp_path, "TOOL run_command touch %s@@TURN@@DONE ok" % marker,
                    {"XWPE_AI_CONTAIN": "strict", "XWPE_AI_CONTAIN_FORCE": "none"}, HEADER_START)
    ui = read_text(tmp_path / "ui.trace")
    assert "child uncontained" in ui, ui
    assert not marker.exists(), "the command ran under Strict on a system that holds nothing"


SANDBOX_REFUSED_TRACE = "checkpoint through git not run: the sandbox refused the start"
SANDBOX_REFUSED_PANE = "the sandbox that holds git could not be started on this system"


# @scenario SC-ai-contain-git-question-16
def test_strict_on_a_system_that_holds_nothing_says_the_sandbox_that_holds_git_could_not_start(tmp_path):
    """Strict's refusal of the checkpoint's git is told as the sandbox's, not as a git that failed.

    Red on the base: the start is the plan's refusal, which ends with status 127 and no sentence at the
    checkpoint, so the user is told nothing of why only the open files are kept.
    The run writes a file: one that only answers takes no checkpoint.
    """
    ws = tmp_path / "ws"
    _repo(ws)
    writes = "TOOL write_file %s\nint n;\n@@END@@TURN@@DONE ok" % (ws / "n.c")
    env = agent_env(tmp_path, writes, XWPE_AI_CONTAIN="strict", XWPE_AI_CONTAIN_FORCE="none")
    trace = tmp_path / "ai.trace"
    with WpeSession(str(ws), SEED, env_extra=env) as s:
        s.key(ALT.AI); s.key("g")
        s.key("go"); s.key("\r", delay=0.4)
        wait_until_done(s, trace)
        s._drain(1.0)
        text = " ".join("\n".join(pane_text_with_history(s, [SANDBOX_REFUSED_PANE])).replace("│", " ").split())
    assert SANDBOX_REFUSED_TRACE in read_text(trace), read_text(trace)
    assert SANDBOX_REFUSED_PANE in text, text
